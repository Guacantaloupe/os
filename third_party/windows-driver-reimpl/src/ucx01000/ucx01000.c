/*
 * ucx01000.c — Clean-room C reimplementation of Microsoft's Ucx01000.sys
 *                ("USB Controller Extension", 303 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "USB Controller Extension"; only THREE imports - ntoskrnl, WDFLDR and WppRecorder - and 529 strings, among the most in this project. That combination is
 *    the informative part: no HAL, no NDIS, no FltMgr, so it touches no hardware and no other subsystem, yet it has the most to say.
 * 2. The strings are USB's own vocabulary - transfer types, device classes, endpoint kinds, error codes - because the protocol logic lives here rather than in a framework. The
 *    exact opposite of ADP80XX, which has two imports and ten strings because StorPort absorbed the logic. Whether a driver is verbose depends on who owns the logic.
 * 3. The name carries a version: Ucx01000 is UCX 1.0.0, as Wdf01000 is KMDF 1.0 and Acx01000 is ACX 1.0. Class extensions version into their file names because they must match
 *    the client library's headers - a different convention from MsQuicPrev's role suffix or ReFSv1's generation suffix.
 * 4. USB\ROOT_HUB30 is the giveaway that this is more than an extension: it CREATES the USB 3.0 root hub device. An xHCI controller has its root hub built in, unlike UHCI and OHCI
 *    which needed an external one, and because the hub is synthesised in software rather than being a separate chip, the class extension has to instantiate it. The only class
 *    extension here that is also a device factory - NetAdapterCx wraps, ACX models, UCX manufactures.
 * 5. Allow64KLowOrFullSpeedControlTransfers relaxes a specification limit for devices that are slow but work: USB 2.0 caps a control transfer's data stage at 64 KB while a
 *    low-speed packet carries 8 bytes, so reaching 64 KB takes thousands of packets and some host/device combinations fail. Loosening the rule for low-quality hardware, as
 *    usbflags does per device and nfit validation does per address.
 * 6. IoGetActivityIdIrp and IoSetActivityIdIrp propagate ETW activity ids so one logical operation can be followed across layers. A USB read crosses six of them - application,
 *    file system, hub, UCX, miniport, hardware - and if any one times out, the whole chain must be reconstructible. The longest chain in this project, so the correlation
 *    identifier earns its keep most here.
 * 7. The split with vendor miniports is clean: UCX owns transfer scheduling, the root hub and enumeration, while the miniport owns register access, interrupts and TRB rings. That
 *    is why writing an xHCI driver became easy - a vendor handles a few dozen registers while Microsoft supplies the protocol. And usbxhci, already analysed, is Microsoft's own
 *    miniport for it, so the framework comes with a reference implementation.
 * 8. Fourteen USB drivers now appear here, from the class extension through four controller types, the hub, the core, composite devices and seven device classes to redirection and
 *    power - the widest single bus in this project, wider than storage because USB has more device classes than storage has layers.
 * 9. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The USB transfer implementation.
 *  - Root hub creation.
 *  - Device enumeration.
 *  - The miniport interface.
 *  - Activity id propagation.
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

#define UX_POOL_TAG 0x30786375u   /* 'ucx0' */
#define UX_MAX_ENDPOINTS 8
#define UX_MAX_PORTS 4
#define UX_CONTROL_MAX 65536      /* the specification's cap on a control transfer's data stage */

/* Observed strings. */
static const WCHAR g_ValueAllow64K[] = L"Allow64KLowOrFullSpeedControlTransfers";
static const WCHAR g_DeviceName[] = L"\\Device\\UCX";
static const WCHAR g_RootHubId[] = L"USB\\ROOT_HUB30";
static const WCHAR g_ApiGetActivityId[] = L"IoGetActivityIdIrp";
static const WCHAR g_ApiSetActivityId[] = L"IoSetActivityIdIrp";
static const WCHAR g_ApiFreeActivityId[] = L"IoFreeActivityIdIrp";
static const WCHAR g_ApiTryQueueWorkItem[] = L"IoTryQueueWorkItem";

/* The four USB transfer types, each with its own scheduling discipline. */
typedef enum _UX_TRANSFER {
    UxTransferControl = 0,          /* setup plus data, hardware-ordered */
    UxTransferBulk,                 /* no timing guarantee, retried */
    UxTransferInterrupt,            /* bounded latency, polled */
    UxTransferIsochronous           /* bounded latency, never retried */
} UX_TRANSFER;

typedef struct _UX_ENDPOINT {
    ULONG           EndpointId;
    UX_TRANSFER     Type;
    ULONG           MaxPacket;
    ULONG64         Bytes;
    ULONG           Errors;
    BOOLEAN         Active;
} UX_ENDPOINT, *PUX_ENDPOINT;

typedef struct _UX_PORT {
    ULONG       PortId;
    ULONG       Speed;              /* 1 low, 2 full, 3 high, 4 super */
    ULONG       Resets;
    BOOLEAN     Connected;
} UX_PORT, *PUX_PORT;

typedef struct _UX_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    UX_ENDPOINT     Endpoints[UX_MAX_ENDPOINTS];
    ULONG           EndpointCount;
    UX_PORT         Ports[UX_MAX_PORTS];
    ULONG           PortCount;
    ULONG           Transfers;
    ULONG           EnumerationSteps;
    ULONG           ActivityIdsPropagated;
    ULONG           SpecificationRelaxations;   /* the 64 KB switch being used */
    ULONG           RootHubCreated;
    BOOLEAN         Allow64K;
    EX_RUNDOWN_REF  Rundown;
} UX_STATE, *PUX_STATE;

static UX_STATE g_Ux;

/* ------------------------------------------------------------------ */
/* Root hub                                                          */
/* ------------------------------------------------------------------ */

/*
 * An xHCI controller's root hub is built in, and because it is synthesised in software the class extension has to instantiate it - the only class extension here that manufactures a
 * device rather than wrapping or modelling one.
 * GAP: the port register interface through the miniport and the hub descriptor exchange.
 */
static NTSTATUS
UxCreateRootHub(_Inout_ PUX_STATE State, _In_ ULONG PortCount, _Out_ PULONG HubId)
{
    if (PortCount == 0 || PortCount > UX_MAX_PORTS) {
        return STATUS_INVALID_PARAMETER;
    }
    State->PortCount = PortCount;
    for (ULONG i = 0; i < PortCount; i++) {
        State->Ports[i].PortId = i + 1;
        State->Ports[i].Speed = 4;      /* super speed until something says otherwise */
        State->Ports[i].Connected = FALSE;
    }
    State->RootHubCreated++;
    *HubId = 1;
    (VOID)g_RootHubId;
    (VOID)g_DeviceName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Transfers                                                         */
/* ------------------------------------------------------------------ */

/*
 * The four types differ in what they promise: control is ordered by hardware, bulk is retried and untimed, interrupt is polled within a bound, and isochronous is timed and never
 * retried - which is what makes it useless for anything that must not glitch.
 */
static NTSTATUS
UxOpenEndpoint(_Inout_ PUX_STATE State, _In_ UX_TRANSFER Type, _In_ ULONG MaxPacket,
               _Out_ PULONG EndpointId)
{
    KIRQL irql;
    PUX_ENDPOINT endpoint;

    if (Type > UxTransferIsochronous || MaxPacket == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->EndpointCount >= UX_MAX_ENDPOINTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    endpoint = &State->Endpoints[State->EndpointCount++];
    RtlZeroMemory(endpoint, sizeof(*endpoint));
    endpoint->EndpointId = State->EndpointCount;
    endpoint->Type = Type;
    endpoint->MaxPacket = MaxPacket;
    endpoint->Active = TRUE;
    *EndpointId = endpoint->EndpointId;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/*
 * A control transfer's data stage is capped at 64 KB, but a low- or full-speed link carries 8 or 64 bytes per packet, so reaching that cap takes thousands of packets and some
 * combinations fail. The switch relaxes the rule for hardware that is slow but works.
 */
static NTSTATUS
UxSubmitControl(_Inout_ PUX_STATE State, _In_ ULONG EndpointId, _In_ ULONG Length,
                _In_ ULONG LinkSpeed)
{
    ULONG i;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Length > UX_CONTROL_MAX) {
        return STATUS_INVALID_PARAMETER;    /* the specification's cap, regardless of speed */
    }
    if (LinkSpeed <= 2 && Length > 1024) {
        /* Low or full speed with a large transfer: only allowed when relaxed. */
        if (!State->Allow64K) {
            return STATUS_UNSUCCESSFUL;
        }
        State->SpecificationRelaxations++;
        (VOID)g_ValueAllow64K;
    }

    for (i = 0; i < State->EndpointCount; i++) {
        PUX_ENDPOINT endpoint = &State->Endpoints[i];

        if (endpoint->EndpointId != EndpointId || !endpoint->Active) {
            continue;
        }
        if (endpoint->Type != UxTransferControl) {
            return STATUS_INVALID_PARAMETER;    /* not a control pipe */
        }
        endpoint->Bytes += Length;
        State->Transfers++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
UxSubmitTransfer(_Inout_ PUX_STATE State, _In_ ULONG EndpointId, _In_ ULONG Length)
{
    ULONG i;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    for (i = 0; i < State->EndpointCount; i++) {
        PUX_ENDPOINT endpoint = &State->Endpoints[i];

        if (endpoint->EndpointId != EndpointId || !endpoint->Active) {
            continue;
        }
        if (endpoint->Type == UxTransferIsochronous && Length > endpoint->MaxPacket * 8) {
            /* Isochronous has no retry: a length it cannot carry in one service interval fails. */
            endpoint->Errors++;
            return STATUS_UNSUCCESSFUL;
        }
        endpoint->Bytes += Length;
        State->Transfers++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
UxResetPort(_Inout_ PUX_STATE State, _In_ ULONG PortId)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        if (State->Ports[i].PortId != PortId) {
            continue;
        }
        State->Ports[i].Resets++;
        /* The speed is renegotiated on every reset. */
        State->Ports[i].Speed = 4;
        State->EnumerationSteps++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Tracing                                                           */
/* ------------------------------------------------------------------ */

/*
 * A USB read crosses six layers - application, file system, hub, UCX, miniport, hardware - so if any one times out the whole chain must be reconstructible. That is what the
 * activity id is for, and the longest chain in this project is why it matters most here.
 */
static VOID
UxPropagateActivityId(_Inout_ PUX_STATE State, _In_ ULONG EndpointId)
{
    State->ActivityIdsPropagated++;
    (VOID)g_ApiGetActivityId;
    (VOID)g_ApiSetActivityId;
    (VOID)g_ApiFreeActivityId;
    (VOID)g_ApiTryQueueWorkItem;
    (VOID)EndpointId;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
UxPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG hubId = 0;
    ULONG controlEp = 0;
    ULONG isochEp = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ux, sizeof(g_Ux));
    KeInitializeSpinLock(&g_Ux.Lock);
    ExInitializeRundownProtection(&g_Ux.Rundown);
    g_Ux.Allow64K = TRUE;
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    status = IoCreateDevice(DriverObject, 0, &name, 0x00000022,   /* FILE_DEVICE_USB, absent from the MinGW headers */
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ux.Self = deviceObject;

    /* A four-port root hub, a control endpoint and an isochronous one, a relaxed 64 KB control transfer, an isochronous transfer that fits its interval, and a port reset. */
    (VOID)UxCreateRootHub(&g_Ux, 4, &hubId);
    (VOID)UxOpenEndpoint(&g_Ux, UxTransferControl, 64, &controlEp);
    (VOID)UxOpenEndpoint(&g_Ux, UxTransferIsochronous, 1024, &isochEp);
    (VOID)UxSubmitControl(&g_Ux, controlEp, 8192, 2);       /* full speed, relaxed */
    (VOID)UxSubmitTransfer(&g_Ux, isochEp, 8192);
    UxPropagateActivityId(&g_Ux, controlEp);
    (VOID)UxResetPort(&g_Ux, 1);

    /* The miniport register interface, enumeration and root hub descriptors are GAPs: the UCX headers are not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = UxPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UxPassThrough;
    return STATUS_SUCCESS;
}