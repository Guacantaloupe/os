/*
 * rdpdr.c — Clean-room C reimplementation of Microsoft's RDPDR.sys
 *            ("Microsoft RDP Device redirector", 204 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft RDP Device redirector"; two DLLs - ntoskrnl and rdbss. Strings include tsclient, \MAILSLOT,
 *    \Device\Mup, the device-manager device with an SDDL granting only SYSTEM, and RdpdrIoTimeOut.
 * 2. rdbss is imported because DISK redirection needs a network redirector: mapping the client's C: to \\tsclient\C on the server is
 *    a redirector's job, and rdbss supplies caching, locking and naming for it. This is the fourth rdbss client here, after the SMB
 *    path through mup, dfsc for DFS and P9Rdr for WSL's 9P - four ways to mount something remote as if it were local.
 * 3. tsclient is the UNC prefix, and \Device\Mup in the strings is the evidence that this driver opens MUP to register it. So the UNC
 *    registration chain has five parts: mup defines the mechanism, rdbss implements, dfsc handles DFS, this registers tsclient, and
 *    P9Rdr registers wsl$ - five components, five prefixes, one chain.
 * 4. The SDDL is as narrow as it gets: D:P(A;;GA;;;SY), SYSTEM and nothing else - no administrators, no user-mode drivers, no Everyone.
 *    That is proportionate, because the device manager channel can CREATE a mount pointing at a client disk, and a hostile client is
 *    exactly what this path has to defend against.
 * 5. \MAILSLOT is a small surprise: mailslots are the broadcast IPC of the NetBIOS era, and this driver still uses one to announce
 *    device-list changes - the simplest way to notify one-to-many, as bowser did for its browse list.
 * 6. RdpdrIoTimeOut admits the fundamental fragility. A redirected read travels application, RDPDR, virtual channel, network, client
 *    rdpdr, client disk - and any link being slow hangs it, with a client on a poor home connection being the common case. Without a
 *    timeout the server application waits forever for a read that will never return. Remote I/O must have timeouts.
 * 7. The security inversion is the real subject. Normally the server is trusted and the client is not; here a trusted application
 *    reads and writes the UNTRUSTED client's disk, over a channel the client controls absolutely. The client may vanish (hence the
 *    timeout), return arbitrary data (which the application consumes), and claim any device it likes - which is why the control
 *    device is SYSTEM-only. It is the same risk TsUsbFlt mitigates for USB by forbidding whole device classes.
 * 8. RDP redirection in this project is now three layers: TsUsbFlt decides policy, tsusbhub and tsusbgd move USB devices, and this
 *    moves everything else including disks.
 * 9. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The RDPDR virtual channel protocol.
 *  - Per-device redirection.
 *  - The rdbss interface.
 *  - How the mailslot is used.
 *  - The timeout values.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_ACCESS_DENIED
#define STATUS_ACCESS_DENIED ((NTSTATUS)0xC0000022L)
#endif
#ifndef STATUS_IO_TIMEOUT
#define STATUS_IO_TIMEOUT ((NTSTATUS)0xC00000B5L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define RD_POOL_TAG 0x72647072u   /* 'rpdr' */
#define RD_MAX_DEVICES 8

/* Observed strings. */
static const WCHAR g_UncPrefix[] = L"tsclient";
static const WCHAR g_DeviceName[] = L"\\Device\\RdpDrDvMgr";
static const WCHAR g_DosName[] = L"\\DosDevices\\RdpDrDvMgr";
static const WCHAR g_MailslotPath[] = L"\\MAILSLOT";
static const WCHAR g_MupDevice[] = L"\\Device\\Mup";
static const WCHAR g_ValueIoTimeout[] = L"RdpdrIoTimeOut";
static const WCHAR g_RdpTcpKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Terminal Server\\WinStations\\RDP-Tcp";
/* Only SYSTEM: this channel can create mounts that point at an untrusted client's disk. */
static const WCHAR g_Sddl[] = L"D:P(A;;GA;;;SY)";

/* The device kinds a session may redirect. */
typedef enum _RD_KIND {
    RdKindDisk = 0,                 /* this is the one that needs rdbss */
    RdKindPrinter,
    RdKindSerial,
    RdKindSmartCard,
    RdKindClipboard
} RD_KIND;

typedef struct _RD_DEVICE {
    ULONG       DeviceId;
    RD_KIND     Kind;
    ULONG       ClientDeviceId;
    ULONG64     BytesRead;
    ULONG64     BytesWritten;
    ULONG       Timeouts;
    BOOLEAN     Redirected;
} RD_DEVICE, *PRD_DEVICE;

typedef struct _RD_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    RD_DEVICE       Devices[RD_MAX_DEVICES];
    ULONG           DeviceCount;
    ULONG           IoTimeoutMs;
    ULONG           PrefixRegistered;
    ULONG           AccessDenials;
    ULONG           MailslotBroadcasts;
    BOOLEAN         MupOpened;
    EX_RUNDOWN_REF  Rundown;
} RD_STATE, *PRD_STATE;

static RD_STATE g_Rd;

/* ------------------------------------------------------------------ */
/* Access                                                            */
/* ------------------------------------------------------------------ */

/*
 * SYSTEM only, because this device creates mounts. An unprivileged caller could otherwise manufacture a disk that points wherever it
 * liked, and the server would trust it.
 */
static NTSTATUS
RdCheckAccess(_Inout_ PRD_STATE State, _In_ BOOLEAN IsSystem)
{
    if (!IsSystem) {
        State->AccessDenials++;
        return STATUS_ACCESS_DENIED;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Devices                                                           */
/* ------------------------------------------------------------------ */

/*
 * A disk redirection is the interesting case: it needs a redirector, which is why rdbss is imported, and it needs the tsclient prefix
 * registered with MUP so the path \\tsclient\C resolves at all.
 * GAP: the virtual channel exchange and the rdbss mini-redirector registration.
 */
static NTSTATUS
RdRedirectDevice(_Inout_ PRD_STATE State, _In_ RD_KIND Kind, _In_ ULONG ClientDeviceId,
                 _In_ BOOLEAN IsSystem, _Out_ PULONG DeviceId)
{
    KIRQL irql;
    PRD_DEVICE device;

    if (RdCheckAccess(State, IsSystem) != STATUS_SUCCESS) {
        return STATUS_ACCESS_DENIED;
    }
    if (Kind > RdKindClipboard) {
        return STATUS_UNSUCCESSFUL;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DeviceCount >= RD_MAX_DEVICES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    device = &State->Devices[State->DeviceCount++];
    RtlZeroMemory(device, sizeof(*device));
    device->DeviceId = State->DeviceCount;
    device->Kind = Kind;
    device->ClientDeviceId = ClientDeviceId;
    device->Redirected = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *DeviceId = device->DeviceId;

    if (Kind == RdKindDisk) {
        /* Registering the prefix is what makes \\tsclient\C resolvable. */
        State->PrefixRegistered++;
    }
    (VOID)g_UncPrefix;
    (VOID)g_MupDevice;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* I/O                                                               */
/* ------------------------------------------------------------------ */

/*
 * Every redirected operation can hang, because the far end is a client on an unknown network. The timeout is not an optimisation; it
 * is the only thing standing between a slow client and a server application blocked forever.
 * GAP: the virtual channel write and the response wait.
 */
static NTSTATUS
RdRedirectIo(_Inout_ PRD_STATE State, _In_ ULONG DeviceId, _In_ BOOLEAN Read,
             _In_ ULONG Length, _In_ ULONG ElapsedMs)
{
    ULONG i;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->DeviceCount; i++) {
        PRD_DEVICE device = &State->Devices[i];

        if (device->DeviceId != DeviceId || !device->Redirected) {
            continue;
        }
        if (State->IoTimeoutMs != 0 && ElapsedMs > State->IoTimeoutMs) {
            device->Timeouts++;
            (VOID)g_ValueIoTimeout;
            return STATUS_IO_TIMEOUT;       /* the client did not answer in time */
        }
        if (Read) {
            device->BytesRead += Length;
        } else {
            device->BytesWritten += Length;
        }
        (VOID)g_RdpTcpKey;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Notification                                                      */
/* ------------------------------------------------------------------ */

/*
 * A mailslot is the NetBIOS-era broadcast mechanism, and it survives here because announcing "the device list changed" to several
 * listeners at once is exactly what it is good at.
 */
static NTSTATUS
RdBroadcastChange(_Inout_ PRD_STATE State, _In_ ULONG EventKind)
{
    State->MailslotBroadcasts++;
    (VOID)g_MailslotPath;
    (VOID)g_DeviceName;
    (VOID)g_DosName;
    (VOID)g_Sddl;
    (VOID)EventKind;
    return STATUS_SUCCESS;
}

static NTSTATUS
RdOpenMup(_Inout_ PRD_STATE State)
{
    /* GAP: IoGetDeviceObjectPointer on \Device\Mup. */
    State->MupOpened = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
RdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PDEVICE_OBJECT deviceObject = NULL;
    UNICODE_STRING name;
    UNICODE_STRING dos;
    ULONG deviceId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Rd, sizeof(g_Rd));
    KeInitializeSpinLock(&g_Rd.Lock);
    ExInitializeRundownProtection(&g_Rd.Rundown);
    g_Rd.IoTimeoutMs = 30000;
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&dos, (PWSTR)g_DosName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Rd.Self = deviceObject;
    (VOID)IoCreateSymbolicLink(&dos, &name);
    (VOID)RdOpenMup(&g_Rd);

    /* A redirected client disk, one read that answers and one that times out, then the change broadcast. */
    (VOID)RdRedirectDevice(&g_Rd, RdKindDisk, 1, TRUE, &deviceId);
    (VOID)RdRedirectIo(&g_Rd, deviceId, TRUE, 4096, 100);
    (VOID)RdRedirectIo(&g_Rd, deviceId, TRUE, 4096, 45000);   /* slower than the timeout */
    (VOID)RdRedirectDevice(&g_Rd, RdKindDisk, 2, FALSE, &deviceId);   /* refused: not SYSTEM */
    (VOID)RdBroadcastChange(&g_Rd, 1);

    /* The virtual channel, the rdbss mini-redirector and the MUP prefix registration are GAPs: the RDP and rdbss headers are not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = RdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = RdPassThrough;
    return STATUS_SUCCESS;
}