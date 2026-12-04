/*
 * afd.c — Clean-room C reimplementation of Microsoft's afd.sys
 *           ("Ancillary Function Driver for WinSock")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Ancillary Function Driver for WinSock"; service
 *    group PNP_TDI. Five DLLs: ntoskrnl, NDIS, TDI.SYS, NETIO, msrpc.
 * 2. What it is: the ONLY bridge between Winsock and the transports. In user mode
 *    ws2_32.dll turns a socket call into an AFD IOCTL; this driver turns that into
 *    a TDI request and hands it to the transport. Every socket operation in the
 *    system passes through here.
 * 3. The string table lists the transports it proxies, one device per family:
 *      \Device\Tcp   \Device\Tcp6
 *      \Device\Udp   \Device\Udp6
 *      \Device\RawIp \Device\RawIp6
 *      \Device\BTHMS_RFCOMM   (Bluetooth RFCOMM)
 *      \Device\IrDA           (infrared)
 *      \Device\Pgm            (pragmatic general multicast)
 *    Six of the nine are just IPv4/IPv6 pairs, which is the point: afd does not
 *    care what protocol a transport speaks, it dispatches by device name.
 * 4. Tuning values in the strings: DefaultReceiveWindow, DefaultSendWindow,
 *    DynamicSendBufferDisable, TcpReceiveWindowMax and HugeBufferSize - the last
 *    one is the path reserved for very large buffers on long fat pipes.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The AFD IOCTL set (one per socket operation).
 *  - How select / event notification is implemented in the kernel.
 *  - I/O completion port association.
 *  - The TDI request construction details.
 *  - How the buffer parameters translate into an actual window.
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
#ifndef STATUS_NOT_FOUND
#define STATUS_NOT_FOUND ((NTSTATUS)0xC0000225L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
/* winsock.h constants are not in this header set. */
#ifndef AF_INET
#define AF_INET 2
#define AF_INET6 23
#define SOCK_STREAM 1
#define SOCK_DGRAM 2
#define SOCK_RAW 3
#define IPPROTO_TCP 6
#define IPPROTO_UDP 17
#endif

#define AF_POOL_TAG 0x64666177u   /* 'wafd' */
#define AF_MAX_ENDPOINTS 32

/* The transports afd proxies, verbatim from the string table. */
typedef struct _AF_TRANSPORT {
    PCWSTR  DeviceName;
    USHORT  AddressFamily;
    USHORT  SocketType;
    USHORT  Protocol;
} AF_TRANSPORT;

static const AF_TRANSPORT g_Transports[] = {
    { L"\\Device\\Tcp",          AF_INET,  SOCK_STREAM, IPPROTO_TCP },
    { L"\\Device\\Tcp6",         AF_INET6, SOCK_STREAM, IPPROTO_TCP },
    { L"\\Device\\Udp",          AF_INET,  SOCK_DGRAM,  IPPROTO_UDP },
    { L"\\Device\\Udp6",         AF_INET6, SOCK_DGRAM,  IPPROTO_UDP },
    { L"\\Device\\RawIp",        AF_INET,  SOCK_RAW,    0 },
    { L"\\Device\\RawIp6",       AF_INET6, SOCK_RAW,    0 },
    { L"\\Device\\BTHMS_RFCOMM", 0,        SOCK_STREAM, 0 },   /* Bluetooth */
    { L"\\Device\\IrDA",         0,        SOCK_STREAM, 0 },   /* infrared */
    { L"\\Device\\Pgm",          AF_INET,  SOCK_DGRAM,  0 }    /* PGM */
};

/* Observed tuning values. */
static const WCHAR g_ValueDefaultReceiveWindow[] = L"DefaultReceiveWindow";
static const WCHAR g_ValueDefaultSendWindow[] = L"DefaultSendWindow";
static const WCHAR g_ValueDynamicSendDisable[] = L"DynamicSendBufferDisable";
static const WCHAR g_ValueTcpReceiveMax[] = L"TcpReceiveWindowMax";
static const WCHAR g_ValueHugeBuffer[] = L"HugeBufferSize";
static const WCHAR g_ProviderName[] = L"Microsoft Winsock BSP";

/* Socket state, which is what AFD actually tracks. */
typedef struct _AF_ENDPOINT {
    ULONG           EndpointId;
    ULONG           TransportIndex;
    KSPIN_LOCK      Lock;
    KEVENT          Event;              /* the select/event object */
    ULONG           StateFlags;         /* bound / listening / connected / closed */
    PVOID           CompletionPort;     /* I/O completion port association */
    ULONG           ReceiveWindow;
    ULONG           SendWindow;
    ULONG           HugeBufferSize;
    BOOLEAN         NonBlocking;
    BOOLEAN         DynamicSendBufferDisabled;
} AF_ENDPOINT, *PAF_ENDPOINT;

typedef struct _AF_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    PAF_ENDPOINT    Endpoints[AF_MAX_ENDPOINTS];
    ULONG           EndpointCount;
    ULONG           NextEndpointId;
    EX_RUNDOWN_REF  Rundown;
} AF_STATE, *PAF_STATE;

static AF_STATE g_Af;

/* ------------------------------------------------------------------ */
/* Transport selection                                               */
/* ------------------------------------------------------------------ */

/*
 * Dispatch is purely by (address family, socket type, protocol) - afd never looks
 * at the transport's internals. This is why one driver can serve TCP, UDP, raw
 * IP, Bluetooth, IrDA and PGM at once.
 */
static LONG
AfSelectTransport(_In_ USHORT AddressFamily, _In_ USHORT SocketType, _In_ USHORT Protocol)
{
    ULONG i;

    for (i = 0; i < sizeof(g_Transports) / sizeof(g_Transports[0]); i++) {
        if (g_Transports[i].AddressFamily == AddressFamily &&
            g_Transports[i].SocketType == SocketType &&
            (g_Transports[i].Protocol == 0 || g_Transports[i].Protocol == Protocol)) {
            return (LONG)i;
        }
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* Endpoint lifecycle                                                */
/* ------------------------------------------------------------------ */

static PAF_ENDPOINT
AfCreateEndpoint(_Inout_ PAF_STATE State, _In_ LONG TransportIndex)
{
    PAF_ENDPOINT endpoint = NULL;
    KIRQL irql;

    if (TransportIndex < 0) {
        return NULL;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->EndpointCount < AF_MAX_ENDPOINTS) {
        endpoint = (PAF_ENDPOINT)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*endpoint),
                                                 AF_POOL_TAG);
        if (endpoint != NULL) {
            RtlZeroMemory(endpoint, sizeof(*endpoint));
            endpoint->EndpointId = ++State->NextEndpointId;
            endpoint->TransportIndex = (ULONG)TransportIndex;
            KeInitializeEvent(&endpoint->Event, NotificationEvent, FALSE);
            State->Endpoints[State->EndpointCount++] = endpoint;
        }
    }
    KeReleaseSpinLock(&State->Lock, irql);

    return endpoint;
}

/* ------------------------------------------------------------------ */
/* Event notification (the select path)                              */
/* ------------------------------------------------------------------ */

/*
 * select() and WSAEventSelect both end up here: the endpoint has an event object
 * that the caller waits on, and afd signals it when the requested condition
 * becomes true.
 * GAP: the condition mask and how readiness is computed per operation.
 */
static VOID
AfSignalReadiness(_Inout_ PAF_ENDPOINT Endpoint, _In_ ULONG ConditionMask)
{
    if (Endpoint == NULL || ConditionMask == 0) {
        return;
    }
    KeSetEvent(&Endpoint->Event, IO_NO_INCREMENT, FALSE);
}

/* ------------------------------------------------------------------ */
/* Completion port association                                       */
/* ------------------------------------------------------------------ */

/*
 * Overlapped socket I/O is delivered through an I/O completion port, which is why
 * the endpoint keeps the port association.
 * GAP: how the association is validated and what happens on port teardown.
 */
static NTSTATUS
AfAssociateCompletionPort(_Inout_ PAF_ENDPOINT Endpoint, _In_ PVOID Port)
{
    if (Endpoint == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Endpoint->CompletionPort != NULL) {
        return STATUS_INVALID_PARAMETER;    /* already associated */
    }
    Endpoint->CompletionPort = Port;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Buffer parameters                                                 */
/* ------------------------------------------------------------------ */

/*
 * Windows and buffers come from the registry, and the huge-buffer path is
 * separate because a long fat pipe needs a much larger window than the default.
 */
static VOID
AfLoadBufferParameters(_Inout_ PAF_ENDPOINT Endpoint)
{
    Endpoint->ReceiveWindow = 65536;
    Endpoint->SendWindow = 65536;
    Endpoint->HugeBufferSize = 0x1000000;
    Endpoint->DynamicSendBufferDisabled = FALSE;

    (VOID)g_ValueDefaultReceiveWindow;
    (VOID)g_ValueDefaultSendWindow;
    (VOID)g_ValueDynamicSendDisable;
    (VOID)g_ValueTcpReceiveMax;
    (VOID)g_ValueHugeBuffer;
    (VOID)g_ProviderName;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

/*
 * Everything user mode does with a socket arrives as an IOCTL on \Device\Afd.
 * GAP: the IOCTL set.
 */
static NTSTATUS NTAPI
AfDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PAF_STATE state = (PAF_STATE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = STATUS_SUCCESS;

    UNREFERENCED_PARAMETER(stack);

    if (state == NULL) {
        status = STATUS_INVALID_PARAMETER;
    }

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI
AfPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    PAF_ENDPOINT endpoint;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Af, sizeof(g_Af));
    KeInitializeSpinLock(&g_Af.Lock);
    ExInitializeRundownProtection(&g_Af.Rundown);
    RtlInitUnicodeString(&name, L"\\Device\\Afd");

    status = IoCreateDevice(DriverObject, sizeof(AF_STATE), &name,
                            FILE_DEVICE_NAMED_PIPE, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Af.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Af;

    /* One TCP endpoint, to exercise selection and association. */
    endpoint = AfCreateEndpoint(&g_Af, AfSelectTransport(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    if (endpoint != NULL) {
        AfLoadBufferParameters(endpoint);
        (VOID)AfAssociateCompletionPort(endpoint, NULL);
        AfSignalReadiness(endpoint, 0x1);
    }

    (VOID)&AfSelectTransport;
    (VOID)AfSignalReadiness;
    /* TdiBuildInternalDeviceControlIrp (and the rest of the TDI builder set) is
     * imported by the original but tdi.h is absent here, so it is recorded
     * rather than stubbed with an invented signature. */
    (VOID)IoWMIRegistrationControl;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = AfPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = AfPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = AfDeviceControl;
    return STATUS_SUCCESS;
}