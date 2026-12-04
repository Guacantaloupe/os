/*
 * wudfpf.c — Clean-room C reimplementation of Microsoft's wudfpf.sys
 *             ("WDF User-mode Driver Framework Platform Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Windows Driver Foundation - User-mode Driver
 *    Framework Platform Driver"; ONE imported DLL only (ntoskrnl). That single
 *    fact is the judgement: there is no lower driver to depend on, because this
 *    driver's peer is a USER-MODE PROCESS, not a kernel stack.
 * 2. What it is: the UMDF REFLECTOR. A UMDF driver runs in WUDFHost.exe, but the
 *    device stack lives in the kernel. So a shadow device stack exists in the
 *    kernel (PnP loads it as the real function driver) and a shadow file object
 *    exists in user mode; I/O crossing between them becomes LPC messages. The LPC
 *    ports are ntoskrnl objects, which is why no other driver is imported.
 * 3. The string table leaks the architecture - source paths from the build:
 *      minkernel\wdf\framework\umdf\common\lpc\lpcmsg.cpp
 *      minkernel\wdf\framework\umdf\common\inc\clientserver\object.hpp
 *    and four port names that are the complete communication surface:
 *      IoEventPortName               I/O completion
 *      IoCancelPortName              cancellation
 *      SystemEventPortName           PnP and power
 *      NonStateChangingEventPortName state queries that change nothing
 *    Keeping the system events on their own port matters: if a power transition
 *    shared the I/O port it would queue behind outstanding I/O.
 *    LifetimeId plus the "%s%08lx-%04x-..." format means each UMDF instance gets
 *    its ports named by a lifetime GUID, which is how several host processes
 *    coexist without colliding.
 * 4. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The LPC message structure and protocol version.
 *  - The shadow device stack construction.
 *  - Which message types each port carries.
 *  - Lifetime id allocation and recycling.
 *  - The handshake with WUDFHost.exe.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define WF_POOL_TAG 0x66706677u   /* 'wpfp' */
#define WF_MAX_HOSTS 8

/* Observed strings. */
static const WCHAR g_PortIo[] = L"IoEventPortName";
static const WCHAR g_PortCancel[] = L"IoCancelPortName";
static const WCHAR g_PortSystem[] = L"SystemEventPortName";
static const WCHAR g_PortNonState[] = L"NonStateChangingEventPortName";
static const WCHAR g_LifetimeFormat[] = L"%s%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x";
static const WCHAR g_ControlDevicePrefix[] = L"UMDFCtrlDev-";
static const WCHAR g_WdfKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Wdf";
static const WCHAR g_ValueLogsDisabled[] = L"WdfGlobalLogsDisabled";
static const WCHAR g_SourceLpc[] =
    L"minkernel\\wdf\\framework\\umdf\\common\\lpc\\lpcmsg.cpp";
static const WCHAR g_SourceObject[] =
    L"minkernel\\wdf\\framework\\umdf\\common\\inc\\clientserver\\object.hpp";

/* The four ports, which together are the whole communication surface. */
typedef enum _WF_PORT {
    WfPortIo = 0,               /* I/O completion */
    WfPortCancel,               /* cancellation */
    WfPortSystem,               /* PnP and power */
    WfPortNonStateChanging,     /* queries that change nothing */
    WfPortCount
} WF_PORT;

/* One UMDF host instance, identified by its lifetime GUID. */
typedef struct _WF_HOST {
    GUID        LifetimeId;
    ULONG       HostProcessId;
    void       *Ports[WfPortCount];     /* the LPC ports */
    BOOLEAN     PortsCreated;
    BOOLEAN     ShadowStackReady;
    ULONG       PendingIoCount;
    ULONG       SystemEventCount;
} WF_HOST, *PWF_HOST;

typedef struct _WF_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    WF_HOST         Hosts[WF_MAX_HOSTS];
    ULONG           HostCount;
    BOOLEAN         LogsDisabled;
    EX_RUNDOWN_REF  Rundown;
} WF_STATE, *PWF_STATE;

static WF_STATE g_Wf;

/* ------------------------------------------------------------------ */
/* Lifetime naming                                                   */
/* ------------------------------------------------------------------ */

/*
 * Every instance's ports are named from a lifetime GUID plus a prefix, which is
 * how several host processes coexist. The control device uses "UMDFCtrlDev-".
 * GAP: the prefix the real driver passes.
 */
static NTSTATUS
WfCreateHost(_Inout_ PWF_STATE State, _In_ ULONG HostProcessId, _Out_ PWF_HOST *Created)
{
    KIRQL irql;
    PWF_HOST host;
    NTSTATUS status;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->HostCount >= WF_MAX_HOSTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    host = &State->Hosts[State->HostCount++];
    RtlZeroMemory(host, sizeof(*host));
    host->HostProcessId = HostProcessId;
    KeReleaseSpinLock(&State->Lock, irql);

    status = ExUuidCreate(&host->LifetimeId);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    (VOID)g_LifetimeFormat;
    (VOID)g_ControlDevicePrefix;
    *Created = host;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Ports                                                             */
/* ------------------------------------------------------------------ */

/*
 * Four ports, not one, and the separation is deliberate: a power transition on the
 * system port must not queue behind outstanding I/O on the I/O port.
 * GAP: the LPC port creation calls (NtCreatePort and friends are not declared
 * here) and the message types each port carries.
 */
static NTSTATUS
WfCreatePorts(_Inout_ PWF_HOST Host)
{
    ULONG i;

    for (i = 0; i < (ULONG)WfPortCount; i++) {
        Host->Ports[i] = NULL;          /* GAP: created from the lifetime-named name */
    }

    (VOID)g_PortIo;
    (VOID)g_PortCancel;
    (VOID)g_PortSystem;
    (VOID)g_PortNonState;
    Host->PortsCreated = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Message dispatch                                                  */
/* ------------------------------------------------------------------ */

/*
 * Everything crossing the boundary is an LPC message: the kernel-side shadow stack
 * turns an IRP into one, and the user-side driver's reply turns back into an IRP
 * completion.
 * GAP: the LpcMessage structure and the protocol version.
 */
typedef struct _WF_LPC_MESSAGE {
    ULONG   MessageType;
    ULONG   MessageId;
    ULONG   PayloadSize;
    UCHAR   Payload[1];
} WF_LPC_MESSAGE, *PWF_LPC_MESSAGE;

static NTSTATUS
WfDispatchMessage(_In_ PWF_HOST Host, _In_ WF_PORT Port, _In_ PWF_LPC_MESSAGE Message)
{
    if (Host == NULL || Message == NULL || !Host->PortsCreated) {
        return STATUS_INVALID_PARAMETER;
    }

    switch (Port) {
    case WfPortIo:
        Host->PendingIoCount++;
        break;
    case WfPortSystem:
        Host->SystemEventCount++;
        break;
    case WfPortCancel:
    case WfPortNonStateChanging:
    default:
        break;
    }

    (VOID)g_SourceLpc;
    (VOID)g_SourceObject;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WfDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the UMDF control IOCTLs (host registration, lifetime management). */
    Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI
WfPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    PWF_HOST host = NULL;
    WF_LPC_MESSAGE message;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Wf, sizeof(g_Wf));
    KeInitializeSpinLock(&g_Wf.Lock);
    ExInitializeRundownProtection(&g_Wf.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Wf.Self = deviceObject;

    /* One host instance, to exercise the lifetime naming and the port set. */
    if (NT_SUCCESS(WfCreateHost(&g_Wf, 0, &host)) && host != NULL) {
        (VOID)WfCreatePorts(host);
        RtlZeroMemory(&message, sizeof(message));
        message.MessageType = 1;
        (VOID)WfDispatchMessage(host, WfPortSystem, &message);
    }

    (VOID)g_WdfKey;
    (VOID)g_ValueLogsDisabled;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = WfPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WfPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = WfDeviceControl;
    return STATUS_SUCCESS;
}