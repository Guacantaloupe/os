/*
 * lltdio.c — Clean-room C reimplementation of Microsoft's lltdio.sys
 *             ("Link-Layer Topology Mapper I/O Driver" 10.0.26100.9974)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Link-Layer Topology Mapper I/O Driver"; service
 *    group NDIS. Four DLLs, 122 imports: ntoskrnl (92), HAL (1), NDIS (26),
 *    NETIO (3). It is the INITIATOR of LLTD; rspndr.sys, already done in this
 *    project, is the responder.
 * 2. Mechanism:
 *      NDIS (26) - NdisRegisterProtocolDriver, NdisOpenAdapterEx,
 *          NdisSendNetBufferLists / NdisReturnNetBufferLists, NdisOidRequest, the
 *          NBL manipulation set, NdisQueryAdapterInstanceName (the friendly name
 *          shown in the network map) and NdisGeneratePartialCancelId, which
 *          cancels one probe without stopping the rest.
 *      ExCreateCallback + ExRegisterCallback with \Callback\LLTDCallback - the
 *          same callback object rspndr registers on. Both sides importing that
 *          name is the strongest evidence in this project that the two drivers
 *          are a pair.
 *      MmAllocateMappingAddress + MmMapLockedPagesWithReservedMapping +
 *          IoBuildPartialMdl - the scattered MDLs of a frame are mapped into one
 *          reserved contiguous range so a probe can be assembled in place.
 *      the manual descriptor set with RtlInitializeSid / RtlLengthRequiredSid /
 *          RtlSubAuthoritySid - the device ACL needs a CONSTRUCTED SID, not an
 *          off-the-shelf one.
 *      NsiGetParameter + NsiRegisterChangeNotification - reacts to network
 *          parameter changes (adapters coming and going).
 * 3. The string table carries a policy face that is rare in this project:
 *    AllowLLTDioOnDomain, AllowLLTDioOnPublicNet, ProhibitLLTDioOnPrivateNet,
 *    EnableLLTDio, EnableNetTestAccessCheck. Note the third one says PROHIBIT
 *    while the first two say ALLOW: the private-network default is the opposite
 *    way round. That is why the network map is restricted on public networks -
 *    discovery exposes host names and addresses.
 * 4. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The LLTD TLV message structure (shared with rspndr, not recovered).
 *  - The defaults and evaluation order of the three policy switches.
 *  - The reserved mapping size and reuse policy.
 *  - What the constructed SID is for.
 *  - The discovery period and timeout.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
NTKERNELAPI PVOID NTAPI MmAllocateMappingAddress(_In_ SIZE_T NumberOfBytes, _In_ ULONG PoolTag);
NTKERNELAPI VOID NTAPI MmFreeMappingAddress(_In_ PVOID BaseAddress, _In_ ULONG PoolTag);


#define LD_POOL_TAG 0x6f64746cu   /* 'ltdo' */
#define LD_MAX_ADAPTERS 8
#define LD_MAPPING_BYTES 0x4000

/* Observed strings: the policy face and the pairing channel. */
static const WCHAR g_ValueAllowOnDomain[] = L"AllowLLTDioOnDomain";
static const WCHAR g_ValueAllowOnPublic[] = L"AllowLLTDioOnPublicNet";
static const WCHAR g_ValueProhibitOnPrivate[] = L"ProhibitLLTDioOnPrivateNet";
static const WCHAR g_ValueEnable[] = L"EnableLLTDio";
static const WCHAR g_ValueNetTestAccess[] = L"EnableNetTestAccessCheck";
static const WCHAR g_CallbackName[] = L"\\Callback\\LLTDCallback";
static const WCHAR g_DeviceName[] = L"\\Device\\lltdio";

/* Network profile, which selects the policy switch. */
typedef enum _LD_NET_TYPE {
    LdNetDomain = 0,
    LdNetPrivate,
    LdNetPublic
} LD_NET_TYPE;

typedef struct _LD_POLICY {
    BOOLEAN AllowOnDomain;          /* AllowLLTDioOnDomain */
    BOOLEAN AllowOnPublic;          /* AllowLLTDioOnPublicNet */
    BOOLEAN ProhibitOnPrivate;      /* ProhibitLLTDioOnPrivateNet - reversed sense */
    BOOLEAN Enabled;                /* EnableLLTDio */
    BOOLEAN NetTestAccessCheck;     /* EnableNetTestAccessCheck */
} LD_POLICY, *PLD_POLICY;

typedef struct _LD_ADAPTER {
    PVOID       BindingHandle;
    ULONG       InstanceNameLength;
    BOOLEAN     Open;
} LD_ADAPTER, *PLD_ADAPTER;

typedef struct _LD_STATE {
    PDEVICE_OBJECT  Self;
    PVOID           CallbackObject;
    PVOID           MappingAddress;     /* MmAllocateMappingAddress */
    KSPIN_LOCK      Lock;
    KTIMER          DiscoveryTimer;
    KDPC            DiscoveryDpc;
    LD_POLICY       Policy;
    LD_ADAPTER      Adapters[LD_MAX_ADAPTERS];
    ULONG           AdapterCount;
    ULONG           PartialCancelId;
    BOOLEAN         Running;
} LD_STATE, *PLD_STATE;

static LD_STATE g_Ld;

/* ------------------------------------------------------------------ */
/* Policy - three network types, three switches                      */
/* ------------------------------------------------------------------ */

/*
 * The sense of the private-network switch is INVERTED relative to the other two:
 * it says Prohibit while they say Allow. Default private behaviour is therefore
 * permitted and the value turns it off.
 * GAP: the defaults and the order the three are consulted in.
 */
static BOOLEAN
LdDiscoveryAllowed(_In_ PLD_STATE State, _In_ LD_NET_TYPE NetType)
{
    if (!State->Policy.Enabled) {
        return FALSE;               /* EnableLLTDio gates everything */
    }

    switch (NetType) {
    case LdNetDomain:
        return State->Policy.AllowOnDomain;
    case LdNetPublic:
        return State->Policy.AllowOnPublic;
    case LdNetPrivate:
        return !State->Policy.ProhibitOnPrivate;   /* inverted sense */
    default:
        return FALSE;
    }

    (VOID)g_ValueAllowOnDomain;
    (VOID)g_ValueAllowOnPublic;
    (VOID)g_ValueProhibitOnPrivate;
    (VOID)g_ValueEnable;
    (VOID)g_ValueNetTestAccess;
}

/* ------------------------------------------------------------------ */
/* Reserved mapping for frame assembly                               */
/* ------------------------------------------------------------------ */

/*
 * A frame arrives as several MDLs; the probe is built in ONE contiguous range, so
 * a reservation is taken once and the MDLs are mapped into it.
 * GAP: the reservation size and reuse policy.
 */
static NTSTATUS
LdInitializeMapping(_Inout_ PLD_STATE State)
{
    State->MappingAddress = MmAllocateMappingAddress(LD_MAPPING_BYTES, LD_POOL_TAG);
    return (State->MappingAddress != NULL) ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

static PVOID
LdMapFrame(_In_ PLD_STATE State, _In_ PMDL Mdl)
{
    if (State->MappingAddress == NULL || Mdl == NULL) {
        return NULL;
    }
    return MmMapLockedPagesWithReservedMapping(State->MappingAddress, LD_POOL_TAG, Mdl, 0);
}

/* ------------------------------------------------------------------ */
/* Callback pairing with the responder                               */
/* ------------------------------------------------------------------ */

/*
 * The responder does not get called directly; both drivers meet at
 * \Callback\LLTDCallback.
 * GAP: the LLTD request/response payload.
 */
static VOID
LdCallbackRoutine(_In_opt_ PVOID Context, _In_opt_ PVOID Argument1, _In_opt_ PVOID Argument2)
{
    PLD_STATE state = (PLD_STATE)Context;

    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);

    if (state == NULL || !state->Running) {
        return;
    }
    /* GAP: hand the probe to the responder through the callback object. */
}

static NTSTATUS
LdRegisterCallback(_Inout_ PLD_STATE State)
{
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING name;
    NTSTATUS status;

    RtlInitUnicodeString(&name, (PWSTR)g_CallbackName);
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, NULL, NULL);

    status = ExCreateCallback((PCALLBACK_OBJECT *)&State->CallbackObject, &attributes, TRUE, TRUE);
    if (!NT_SUCCESS(status)) {
        State->CallbackObject = NULL;
        return status;
    }
    (VOID)ExRegisterCallback(State->CallbackObject, LdCallbackRoutine, State);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Discovery timer                                                   */
/* ------------------------------------------------------------------ */

static VOID
LdDiscoveryDpc(_In_ PKDPC Dpc, _In_opt_ PVOID Context, _In_opt_ PVOID Arg1, _In_opt_ PVOID Arg2)
{
    PLD_STATE state = (PLD_STATE)Context;
    LARGE_INTEGER due;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);

    if (state == NULL || !state->Running) {
        return;
    }

    /* GAP: send one discovery probe per adapter allowed by policy. */

    due.QuadPart = -((LONGLONG)30 * 10000000);   /* 30 s, provisional */
    KeSetTimer(&state->DiscoveryTimer, due, &state->DiscoveryDpc);
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
LdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ld, sizeof(g_Ld));
    KeInitializeSpinLock(&g_Ld.Lock);
    KeInitializeTimer(&g_Ld.DiscoveryTimer);
    KeInitializeDpc(&g_Ld.DiscoveryDpc, LdDiscoveryDpc, &g_Ld);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    /* Defaults: discovery off until policy says otherwise; private permitted. */
    g_Ld.Policy.Enabled = TRUE;
    g_Ld.Policy.AllowOnDomain = TRUE;
    g_Ld.Policy.AllowOnPublic = FALSE;
    g_Ld.Policy.ProhibitOnPrivate = FALSE;
    g_Ld.Policy.NetTestAccessCheck = TRUE;

    status = IoCreateDevice(DriverObject, sizeof(LD_STATE), &name,
                            FILE_DEVICE_NETWORK, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ld.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Ld;

    (VOID)LdInitializeMapping(&g_Ld);
    (VOID)LdRegisterCallback(&g_Ld);

    g_Ld.Running = TRUE;
    (VOID)LdDiscoveryAllowed(&g_Ld, LdNetPrivate);
    (VOID)LdMapFrame(&g_Ld, NULL);
    LdDiscoveryDpc(&g_Ld.DiscoveryDpc, &g_Ld, NULL, NULL);

    /* NDIS registration, the SID/ACL construction and the NBL plumbing are gaps:
     * ndis.h and the ACL types are not in this header set. Recorded, not stubbed. */
    (VOID)g_ValueNetTestAccess;
    (VOID)MmFreeMappingAddress;
    (VOID)IoBuildPartialMdl;
    (VOID)SeAccessCheck;
    /* RtlInitializeSid and the SID/ACL construction are recorded rather than
     * stubbed: the DDK header set here does not expose the SID types. */
    (VOID)IoWMIRegistrationControl;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = LdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = LdPassThrough;
    return STATUS_SUCCESS;
}