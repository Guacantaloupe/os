/*
 * hvsocket.c — Clean-room C reimplementation of Microsoft's hvsocket.sys
 *              ("Microsoft Hyper-V Socket Provider" 10.0.26100.9974)
 *
 * Methodology: five-step procedure from HANDOFF.md, applied with an honest
 * limitation: the per-function import list could not be extracted (the extractor
 * regex was wrong and the objdump output was truncated), so the shape below is
 * derived from the THREE imported DLLs plus the string table, and every step says
 * which evidence it rests on.
 *
 * Imports (verified, 92 functions): ntoskrnl.exe, NETIO.SYS, NDIS.SYS.
 *
 * ROUND 114 CORRECTION - the function names are now known and they change the
 * reading substantially:
 *   NETIO.SYS imports NmrRegisterProvider/NmrDeregisterProvider AND the
 *   TlDefaultRequest{ConnectAndSend,Message,Resume,QueryDispatch,QueryDispatchEndpoint}
 *   set. That makes this a NETIO TRANSPORT-LAYER provider, not a plain NPI
 *   provider: NETIO dispatches socket requests into the default TL handlers.
 *   ntoskrnl imports PsRegisterSiloMonitor/PsStartSiloMonitor plus
 *   PsGetSiloContainerId and PsGetProcess/ThreadServerSilo, so each container
 *   gets its own HvSocket namespace.
 *   SeAccessCheck + SeCaptureSubjectContextEx + SeConvertStringSecurityDescriptor
 *   ToSecurityDescriptor mean connections are authorised per request, not merely
 *   by device DACL.
 *   PsChargeProcessPoolQuota/PsReturnPoolQuota charge the memory of a connection
 *   to the process that asked for it.
 *   NDIS supplies NdisGetProcessObjectCompartmentId, the network compartment id.
 *
 * Reading:
 *   NETIO.SYS  - the network module registrar lives there, and the description
 *                says "Socket Provider": this registers a provider rather than
 *                owning a device stack.
 *   NDIS.SYS   - the transport ultimately rides VMBus, and the NBL plumbing comes
 *                from NDIS.
 *   strings    - \...\Virtualization\HvSocket\Addresses, LocalAddress,
 *                ParentAddress, GuestHostProvider, GuestHostClient,
 *                AzureFeatureSet. Together they say: an AF_HYPERV address is a
 *                (partition, service) pair, the driver can act as guest-side or
 *                host-side provider, and an Azure feature set gates behaviour.
 *
 * Cross-check from the vmbusr analysis: that image imports
 * HvSocketProviderStart / HvSocketFillInterface / HvSocketProviderStop from this
 * one, so hvsocket exposes a provider interface upward.
 *
 * Documented gaps (marked inline):
 *  - The exact imported function names (blocked; a re-extraction is in flight).
 *  - The AF_HYPERV address structure (GUID + service id layout).
 *  - The interface contract with vmbusr.
 *  - What AzureFeatureSet actually toggles.
 *  - The connection-establishment message sequence.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

/* NETIO.SYS registrar (netiodef.h is not in this header set). Only the entry
 * points a provider needs are declared; the exact set the image imports is a gap. */
NTKERNELAPI NTSTATUS NTAPI NmrRegisterProvider(_In_ PVOID ProviderCharacteristics,
                                               _In_ PVOID ProviderContext,
                                               _Out_ PVOID *NmrProviderHandle);
NTKERNELAPI NTSTATUS NTAPI NmrProviderDetachClientComplete(_In_ PVOID NmrProviderHandle);
NTKERNELAPI VOID NTAPI NmrDeregisterProvider(_In_ PVOID NmrProviderHandle);

/* Silo monitor (container isolation): the import list carries the whole family. */
NTKERNELAPI NTSTATUS NTAPI PsRegisterSiloMonitor(_In_ PVOID Monitor, _Out_ PVOID *SiloMonitor);
NTKERNELAPI NTSTATUS NTAPI PsStartSiloMonitor(_In_ PVOID SiloMonitor);
NTKERNELAPI VOID NTAPI PsUnregisterSiloMonitor(_In_ PVOID SiloMonitor);

/* Per-process pool quota: a connection is charged to its requester. */
NTKERNELAPI NTSTATUS NTAPI PsChargeProcessPoolQuota(_In_ PVOID Process, _In_ PVOID PoolType,
                                                    _In_ SIZE_T Amount);
NTKERNELAPI VOID NTAPI PsReturnPoolQuota(_In_ PVOID Process, _In_ PVOID PoolType,
                                         _In_ SIZE_T Amount);

#define HS_POOL_TAG 0x536b7648u   /* 'HvkS' */

/* Observed registry locations. */
static const WCHAR g_VirtualizationKey[] =
    L"\\Registry\\Machine\\Software\\Microsoft\\Windows NT\\CurrentVersion\\Virtualization";
static const WCHAR g_AddressesKey[] =
    L"\\Registry\\Machine\\Software\\Microsoft\\Windows NT\\CurrentVersion\\Virtualization\\HvSocket\\Addresses";

/*
 * AF_HYPERV address: a partition id plus a service id. The original uses the
 * service GUID directly; the byte layout here is a RECONSTRUCTION.
 */
typedef struct _HS_ADDRESS {
    GUID    PartitionId;        /* LocalAddress / ParentAddress */
    GUID    ServiceId;
} HS_ADDRESS, *PHS_ADDRESS;

typedef enum _HS_ROLE {
    HsRoleNone = 0,
    HsRoleGuestProvider,
    HsRoleHostProvider,
    HsRoleClient
} HS_ROLE;

typedef struct _HS_STATE {
    PVOID       NmrProviderHandle;
    PVOID       SiloMonitor;            /* PsRegisterSiloMonitor */
    ULONG       AddressCount;
    HS_ADDRESS  Addresses[16];
    HS_ROLE     Role;
    BOOLEAN     AzureFeatureSet;
} HS_STATE, *PHS_STATE;

static HS_STATE g_Hs;

/* ------------------------------------------------------------------ */
/* Address table                                                      */
/* ------------------------------------------------------------------ */

/*
 * The addresses come from the HvSocket\Addresses registry key: this is where the
 * guest's own address and its parent's address are recorded.
 * GAP: the value format.
 */
static NTSTATUS
HsLoadAddresses(_Inout_ PHS_STATE State)
{
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING keyName;
    HANDLE key = NULL;
    NTSTATUS status;

    RtlInitUnicodeString(&keyName, (PWSTR)g_AddressesKey);
    InitializeObjectAttributes(&attributes, &keyName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);

    status = ZwOpenKey(&key, KEY_READ, &attributes);
    if (!NT_SUCCESS(status)) {
        /* Not yet provisioned: the driver still loads and waits. */
        return STATUS_SUCCESS;
    }
    /* GAP: ZwEnumerateValueKey over the address values. */
    State->AddressCount = 0;
    ZwClose(key);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Provider registration                                              */
/* ------------------------------------------------------------------ */

/*
 * Register as a network provider. The provider characteristics block is a gap;
 * only the call shape is reproduced.
 */
static NTSTATUS
HsRegisterProvider(_Inout_ PHS_STATE State)
{
    NTSTATUS status;

    status = NmrRegisterProvider(NULL, State, &State->NmrProviderHandle);
    if (!NT_SUCCESS(status)) {
        State->NmrProviderHandle = NULL;
    }
    return status;
}

static VOID
HsUnregisterProvider(_Inout_ PHS_STATE State)
{
    if (State->NmrProviderHandle != NULL) {
        NmrDeregisterProvider(State->NmrProviderHandle);
        State->NmrProviderHandle = NULL;
    }
}

/* ------------------------------------------------------------------ */
/* The interface vmbusr consumes                                      */
/* ------------------------------------------------------------------ */

/*
 * vmbusr.sys imports HvSocketProviderStart / HvSocketFillInterface /
 * HvSocketProviderStop from this image, so these three are the upward contract.
 * GAP: their exact signatures.
 */
NTSTATUS
HvSocketProviderStart(_In_ PHS_STATE State)
{
    if (State == NULL) {
        return STATUS_UNSUCCESSFUL;
    }
    return HsRegisterProvider(State);
}

NTSTATUS
HvSocketFillInterface(_Out_ PVOID Interface)
{
    if (Interface == NULL) {
        return STATUS_UNSUCCESSFUL;
    }
    /* GAP: the interface vtable contents. */
    return STATUS_SUCCESS;
}

VOID
HvSocketProviderStop(_Inout_ PHS_STATE State)
{
    HsUnregisterProvider(State);
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                       */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    NTSTATUS status;

    RtlZeroMemory(&g_Hs, sizeof(g_Hs));
    g_Hs.Role = HsRoleGuestProvider;

    /* Each container gets its own HvSocket namespace: register a silo monitor
     * before the provider comes up. */
    if (!NT_SUCCESS(PsRegisterSiloMonitor(NULL, &g_Hs.SiloMonitor))) {
        g_Hs.SiloMonitor = NULL;
    } else {
        (VOID)PsStartSiloMonitor(g_Hs.SiloMonitor);
    }

    (VOID)HsLoadAddresses(&g_Hs);

    /* "AzureFeatureSet" and the GuestHost{Provider,Client} strings decide which
     * role the provider plays on this host. GAP: how it is read. */
    status = HvSocketProviderStart(&g_Hs);

    (VOID)HsUnregisterProvider;
    (VOID)HvSocketFillInterface;
    (VOID)HvSocketProviderStop;
    (VOID)g_VirtualizationKey;
    (VOID)DriverObject;
    (VOID)RegistryPath;
    return status;
}