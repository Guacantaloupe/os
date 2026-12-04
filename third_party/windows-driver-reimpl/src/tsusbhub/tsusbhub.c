/*
 * tsusbhub.c — Clean-room C reimplementation of Microsoft's tsusbhub.sys
 *               ("Remote Desktop USB Hub")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Remote Desktop USB Hub"; three DLLs - ntoskrnl, HAL and
 *    WDFLDR (KMDF).
 * 2. This is the client half of the pair completed last round. tsusbgd creates the
 *    virtual device in the session; tsusbhub is what makes the local devices visible in
 *    the first place, and it does so over the RDP channel.
 * 3. The strings give its cleverest decision away: USB\ROOT_HUB20 and USB\Class_09.
 *    Class 09 is the USB HUB class, and ROOT_HUB20 is a root hub hardware id. So rather
 *    than forwarding one device at a time, tsusbhub IMPERSONATES A HUB. Windows' USB
 *    stack sees a hub, enumerates its ports, and redirection becomes a matter of
 *    passing the port list through - no per-device forwarding logic at all. (usbip does
 *    the same thing on Linux: the server exports a virtual hub.)
 * 4. The HAL import is explained by timing: USB frames are 1 ms and microframes 125
 *    microseconds, and a hub has to honour that timing, so the driver needs the
 *    performance counter rather than a coarse system tick.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - Building the hub descriptor.
 *  - The user-mode interface for selective redirection.
 *  - Emulating frame timing.
 *  - The protocol with tsusbgd.
 *  - Bandwidth limits with several devices active.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_NO_SUCH_DEVICE
#define STATUS_NO_SUCH_DEVICE ((NTSTATUS)0xC000000EL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define TH_POOL_TAG 0x68757374u   /* 'tsuh' */
#define TH_MAX_PORTS 8

/* Observed strings: the identity it assumes. */
static const WCHAR g_RootHubId[] = L"USB\\ROOT_HUB20";
static const WCHAR g_HubClassId[] = L"USB\\Class_09";
static const WCHAR g_ValueSymbolicName[] = L"SymbolicName";

/* A hub port: one local device presented as a downstream port. */
typedef struct _TH_PORT {
    ULONG       PortNumber;
    ULONG       DeviceAddress;      /* the local device behind this port */
    USHORT      PortStatus;         /* connected / enabled / powered */
    BOOLEAN     DevicePresent;
    BOOLEAN     Redirected;         /* the user selected it */
    PDEVICE_OBJECT Pdo;
} TH_PORT, *PTH_PORT;

typedef struct _TH_HUB {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    TH_PORT         Ports[TH_MAX_PORTS];
    ULONG           PortCount;
    ULONG           HubDescriptor[8];   /* GAP: the real layout */
    ULONG64         FrameStartTick;     /* HAL performance counter at frame start */
    ULONG           FrameNumber;
    ULONG           Enumerations;
    BOOLEAN         Attached;
    EX_RUNDOWN_REF  Rundown;
} TH_HUB, *PTH_HUB;

static TH_HUB g_Th;

/* ------------------------------------------------------------------ */
/* Hub identity                                                      */
/* ------------------------------------------------------------------ */

/*
 * The whole trick: impersonate a class-09 hub so the USB stack enumerates ports for us.
 * GAP: the hub descriptor and the hardware id list handed to the PDO.
 */
static NTSTATUS
ThBuildHubIdentity(_Inout_ PTH_HUB State)
{
    /* A hub has one upstream port and several downstream ones; the descriptor declares
     * how many. Only the count matters for the impersonation. */
    State->HubDescriptor[0] = State->PortCount;
    (VOID)g_RootHubId;
    (VOID)g_HubClassId;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Ports                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS
ThAddPort(_Inout_ PTH_HUB State, _In_ ULONG PortNumber, _In_ ULONG DeviceAddress)
{
    KIRQL irql;
    PTH_PORT port;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PortCount >= TH_MAX_PORTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    port = &State->Ports[State->PortCount++];
    RtlZeroMemory(port, sizeof(*port));
    port->PortNumber = PortNumber;
    port->DeviceAddress = DeviceAddress;
    port->DevicePresent = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueSymbolicName;
    return STATUS_SUCCESS;
}

/*
 * A port with a device plugged in reports connected; the USB stack then asks for the
 * device descriptor and the redirection begins. A port the user has not selected reports
 * an empty port, which is how selective redirection is expressed without any special
 * protocol.
 */
static USHORT
ThPortStatus(_In_ PTH_PORT Port)
{
    USHORT status = 0x0100;         /* port powered */

    if (Port->DevicePresent && Port->Redirected) {
        status |= 0x0001;           /* current connect status */
        status |= 0x0002;           /* port enabled */
    }
    return status;
}

static NTSTATUS
ThEnumeratePorts(_Inout_ PTH_HUB State)
{
    ULONG i;

    if (!State->Attached) {
        return STATUS_NO_SUCH_DEVICE;
    }

    for (i = 0; i < State->PortCount; i++) {
        if (State->Ports[i].DevicePresent && State->Ports[i].Redirected) {
            /* GAP: WdfPdoInitAllocate for the device behind this port. */
            State->Enumerations++;
        }
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Frame timing                                                      */
/* ------------------------------------------------------------------ */

/*
 * USB frames are 1 ms. A hub that lets them slip is a hub the USB stack will time out on,
 * which is why this driver imports HAL and reads the performance counter.
 * GAP: the actual frame timer and the microframe handling.
 */
static NTSTATUS
ThStartFrame(_Inout_ PTH_HUB State, _In_ ULONG64 CurrentTick)
{
    State->FrameStartTick = CurrentTick;
    State->FrameNumber++;
    return STATUS_SUCCESS;
}

static BOOLEAN
ThFrameElapsed(_In_ PTH_HUB State, _In_ ULONG64 CurrentTick)
{
    /* GAP: compare against the performance-counter frequency rather than assuming a unit
     * of time here. */
    return (CurrentTick > State->FrameStartTick) ? TRUE : FALSE;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
ThPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG i;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Th, sizeof(g_Th));
    KeInitializeSpinLock(&g_Th.Lock);
    ExInitializeRundownProtection(&g_Th.Rundown);
    g_Th.Attached = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, 0x00000022u, /* FILE_DEVICE_USB */
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Th.Self = deviceObject;

    /* Two local devices, only the first selected for redirection. */
    (VOID)ThAddPort(&g_Th, 1, 0x10);
    (VOID)ThAddPort(&g_Th, 2, 0x11);
    g_Th.Ports[0].Redirected = TRUE;

    (VOID)ThBuildHubIdentity(&g_Th);
    (VOID)ThEnumeratePorts(&g_Th);
    (VOID)ThStartFrame(&g_Th, 1000);
    (VOID)ThFrameElapsed(&g_Th, 1010);

    for (i = 0; i < g_Th.PortCount; i++) {
        (VOID)ThPortStatus(&g_Th.Ports[i]);
    }

    /* KMDF registration is a GAP: wdf.h is not in this header set, so the hub device and
     * its port PDOs are recorded rather than approximated. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = ThPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = ThPassThrough;
    return STATUS_SUCCESS;
}