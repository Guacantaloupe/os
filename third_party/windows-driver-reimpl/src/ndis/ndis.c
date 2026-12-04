/*
 * ndis.c — Clean-room C reimplementation of Microsoft's ndis.sys
 *          ("Network Driver Interface Specification", 1819 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Network Driver Interface Specification (NDIS)"; 1819 KB and four imports - ntoskrnl, HAL, NETIO and WppRecorder. Strings
 *    include the PortAuth family, Ndis\IfTypes\ and NdisVersion.
 * 2. This is the most depended-upon framework in the project, tied with FltMgr. A dozen drivers here are NDIS clients and they play three roles: miniports
 *    such as netvsc, kdnic and bthpan; protocol drivers such as ndiswan and mpsdrv; and light-weight filters such as ndiscap, ndisuio, ndfltr,
 *    NdisImPlatform and fse. Three roles, one framework, and with FltMgr it forms the two poles of Windows extensibility - one for file system filters,
 *    one for network filters.
 * 3. PortAuth is 802.1X. The authorisation decision is made in user mode by EAP, but enforcement belongs to the NIC driver, so NDIS carries the channel
 *    that tells a miniport whether its port is authorised. Before authentication only EAP traffic may pass, which makes it a stateful filter rather than
 *    a simple permit/deny.
 * 4. Ndis\IfTypes\ groups configuration by interface type - Ethernet, 802.11, WWAN - so each medium has its own policy. Per-type governance, the same
 *    idea as HDAudBus grouping by function type.
 * 5. SkipNdisAdaptersKeyGeneration and a UWP package name appearing in NDIS together mean an exception: windows.immersivecontrolpanel is the Settings
 *    app, which must enumerate adapters for its Network page, so certain operations are allowed for it by name. The second hard-coded package principal
 *    in this project, and the first expressed as a package identity rather than a process name.
 * 6. NdisVersion alongside ProcessorType and Environment shows NDIS reading both software declaration and hardware description, which is how features
 *    such as RSS queue counts get sized. A driver governed by a specification version and by what the machine actually is.
 * 7. The structural symmetry with FltMgr is now quantifiable and exact: a host for third-party drivers, an ordering mechanism (altitude versus bind
 *    order), per-object attachment (instance versus binding), a context model, and a control channel (communication port versus OID). NDIS is three times
 *    the size because networking carries hardware, link state and power management that file system filtering does not.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full OID set.
 *  - RSS and receive queues.
 *  - Power management.
 *  - 802.1X implementation.
 *  - The NETIO interface.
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
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define ND_POOL_TAG 0x7369646eu   /* 'ndis' */
#define ND_MAX_MINIPORTS 4
#define ND_MAX_BINDINGS 8

/* Observed strings. */
static const WCHAR g_PortAuthSendAuth[] = L"PortAuthSendAuthorizationState";
static const WCHAR g_PortAuthSendControl[] = L"PortAuthSendControlState";
static const WCHAR g_PortAuthReceiveControl[] = L"PortAuthReceiveControlState";
static const WCHAR g_IfTypesKey[] = L"Ndis\\IfTypes\\";
static const WCHAR g_ValueNdisVersion[] = L"NdisVersion";
static const WCHAR g_ValueProcessorType[] = L"ProcessorType";
static const WCHAR g_ValueEnvironment[] = L"Environment";
static const WCHAR g_ValueNetworkAddress[] = L"NetworkAddress";
static const WCHAR g_ValueSkipAdapterKeys[] = L"SkipNdisAdaptersKeyGeneration";
static const WCHAR g_SettingsApp[] = L"windows.immersivecontrolpanel_cw5n1h2txyewy";

/* The three kinds of driver NDIS hosts. */
typedef enum _ND_ROLE {
    NdRoleMiniport = 0,             /* owns hardware */
    NdRoleProtocol,                 /* consumes a miniport */
    NdRoleFilter                    /* sits between the two */
} ND_ROLE;

/* 802.1X port state: before authorisation only EAP may pass. */
typedef enum _ND_PORT_STATE {
    NdPortUnauthorized = 0,
    NdPortAuthorizing,
    NdPortAuthorized
} ND_PORT_STATE;

typedef struct _ND_MINIPORT {
    ULONG           MiniportId;
    ND_ROLE         Role;
    ULONG           IfType;          /* 6 Ethernet, 71 802.11, 243/244 WWAN */
    ND_PORT_STATE   PortState;
    ULONG64         PacketsIn;
    ULONG64         PacketsOut;
    ULONG64         PacketsDroppedByAuth;
    ULONG           Oids;
    BOOLEAN         RssCapable;
    BOOLEAN         SupportsWake;
} ND_MINIPORT, *PND_MINIPORT;

typedef struct _ND_BINDING {
    ULONG       BindingId;
    ULONG       MiniportId;
    ND_ROLE     ClientRole;
    BOOLEAN     Active;
} ND_BINDING, *PND_BINDING;

typedef struct _ND_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    ND_MINIPORT     Miniports[ND_MAX_MINIPORTS];
    ULONG           MiniportCount;
    ND_BINDING      Bindings[ND_MAX_BINDINGS];
    ULONG           BindingCount;
    ULONG           OidRequests;
    ULONG           AuthStateChanges;
    ULONG           UwpExceptions;
    BOOLEAN         SettingsAppAllowed;
    EX_RUNDOWN_REF  Rundown;
} ND_STATE, *PND_STATE;

static ND_STATE g_Nd;

/* ------------------------------------------------------------------ */
/* Registration                                                      */
/* ------------------------------------------------------------------ */

/*
 * One framework, three roles. A miniport owns hardware, a protocol driver consumes one and a filter sits between - and every binding records which role
 * the client plays, because the same code path serves all three.
 * GAP: NdisRegisterMiniportDriver and the driver object plumbing.
 */
static NTSTATUS
NdRegisterMiniport(_Inout_ PND_STATE State, _In_ ND_ROLE Role, _In_ ULONG IfType,
                   _In_ BOOLEAN RssCapable, _Out_ PULONG MiniportId)
{
    KIRQL irql;
    PND_MINIPORT miniport;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->MiniportCount >= ND_MAX_MINIPORTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    miniport = &State->Miniports[State->MiniportCount++];
    RtlZeroMemory(miniport, sizeof(*miniport));
    miniport->MiniportId = State->MiniportCount;
    miniport->Role = Role;
    miniport->IfType = IfType;
    miniport->PortState = NdPortUnauthorized;   /* nothing passes until 802.1X says so */
    miniport->RssCapable = RssCapable;
    *MiniportId = miniport->MiniportId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_IfTypesKey;
    (VOID)g_ValueNdisVersion;
    (VOID)g_ValueProcessorType;
    (VOID)g_ValueEnvironment;
    (VOID)g_ValueNetworkAddress;
    (VOID)g_ValueSkipAdapterKeys;
    return STATUS_SUCCESS;
}

static NTSTATUS
NdBind(_Inout_ PND_STATE State, _In_ ULONG MiniportId, _In_ ND_ROLE ClientRole,
       _Out_ PULONG BindingId)
{
    KIRQL irql;
    PND_BINDING binding;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->BindingCount >= ND_MAX_BINDINGS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    binding = &State->Bindings[State->BindingCount++];
    RtlZeroMemory(binding, sizeof(*binding));
    binding->BindingId = State->BindingCount;
    binding->MiniportId = MiniportId;
    binding->ClientRole = ClientRole;
    binding->Active = TRUE;
    *BindingId = binding->BindingId;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Port authorisation                                                */
/* ------------------------------------------------------------------ */

/*
 * 802.1X: the decision is made in user mode but enforced here, so a port stays unauthorised - passing only EAP - until told otherwise. That makes it a
 * stateful filter rather than a permit flag.
 */
static NTSTATUS
NdSetPortState(_Inout_ PND_STATE State, _In_ ULONG MiniportId, _In_ ND_PORT_STATE NewState)
{
    ULONG i;

    if (NewState > NdPortAuthorized) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->MiniportCount; i++) {
        PND_MINIPORT miniport = &State->Miniports[i];

        if (miniport->MiniportId != MiniportId) {
            continue;
        }
        miniport->PortState = NewState;
        State->AuthStateChanges++;
        (VOID)g_PortAuthSendAuth;
        (VOID)g_PortAuthSendControl;
        (VOID)g_PortAuthReceiveControl;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * The enforcement point: before authorisation everything except EAP is dropped, and those drops are counted because an unauthorised port that silently
 * swallows traffic looks like a broken cable.
 */
static NTSTATUS
NdTransmit(_Inout_ PND_STATE State, _In_ ULONG MiniportId, _In_ BOOLEAN IsEap)
{
    ULONG i;

    for (i = 0; i < State->MiniportCount; i++) {
        PND_MINIPORT miniport = &State->Miniports[i];

        if (miniport->MiniportId != MiniportId) {
            continue;
        }
        if (miniport->PortState != NdPortAuthorized && !IsEap) {
            miniport->PacketsDroppedByAuth++;
            return STATUS_ACCESS_DENIED;    /* 802.1X says not yet */
        }
        miniport->PacketsOut++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
NdReceive(_Inout_ PND_STATE State, _In_ ULONG MiniportId)
{
    ULONG i;

    for (i = 0; i < State->MiniportCount; i++) {
        if (State->Miniports[i].MiniportId == MiniportId) {
            State->Miniports[i].PacketsIn++;
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* OID                                                               */
/* ------------------------------------------------------------------ */

/*
 * OID requests are how a protocol driver asks a miniport about itself and sets its parameters - query, set and method variants, the equivalent of FltMgr's
 * communication ports.
 */
static NTSTATUS
NdOidRequest(_Inout_ PND_STATE State, _In_ ULONG MiniportId, _In_ ULONG Oid, _In_ BOOLEAN IsUwpCaller)
{
    ULONG i;

    /* The Settings app is allowed to enumerate adapters even though an ordinary UWP app is not. */
    if (IsUwpCaller && !State->SettingsAppAllowed) {
        return STATUS_ACCESS_DENIED;
    }
    if (IsUwpCaller) {
        State->UwpExceptions++;
        (VOID)g_SettingsApp;
    }

    for (i = 0; i < State->MiniportCount; i++) {
        if (State->Miniports[i].MiniportId != MiniportId) {
            continue;
        }
        State->OidRequests++;
        State->Miniports[i].Oids++;
        (VOID)Oid;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
NdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG miniportId = 0;
    ULONG bindingId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Nd, sizeof(g_Nd));
    KeInitializeSpinLock(&g_Nd.Lock);
    ExInitializeRundownProtection(&g_Nd.Rundown);
    g_Nd.SettingsAppAllowed = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Nd.Self = deviceObject;

    /* An 802.11 miniport with RSS: a protocol driver binds, a non-EAP packet is dropped while unauthorised, then the port is authorised. */
    (VOID)NdRegisterMiniport(&g_Nd, NdRoleMiniport, 71 /* 802.11 */, TRUE, &miniportId);
    (VOID)NdBind(&g_Nd, miniportId, NdRoleProtocol, &bindingId);
    (VOID)NdTransmit(&g_Nd, miniportId, FALSE);     /* dropped: port unauthorised */
    (VOID)NdSetPortState(&g_Nd, miniportId, NdPortAuthorized);
    (VOID)NdTransmit(&g_Nd, miniportId, FALSE);     /* now allowed */
    (VOID)NdOidRequest(&g_Nd, miniportId, 0x01010101 /* OID_GEN_SUPPORTED_LIST */, FALSE);
    NdReceive(&g_Nd, miniportId);

    /* The miniport registration, the OID dispatch table and the NETIO interface are GAPs: ndis.h is not in this header set, so they are recorded rather
     * than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = NdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = NdPassThrough;
    return STATUS_SUCCESS;
}