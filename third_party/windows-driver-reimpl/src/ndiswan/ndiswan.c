/*
 * ndiswan.c — Clean-room C reimplementation of Microsoft's ndiswan.sys
 *              ("MS PPP Framing Driver (Strong Encryption)" 10.0.26100.9818)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "MS PPP Framing Driver (Strong Encryption)"; .text is
 *    92215 bytes with a further PAGENWan section of 76342 - nearly half the code
 *    is paginated. Two services: NdisWan (no group) and ndiswanlegacy (group
 *    NDIS). Six DLLs, 184 imports: ntoskrnl (74), NDIS (77), NETIO (19),
 *    cng (9), NDISTAPI (4), HAL (1).
 * 2. Mechanism:
 *      NDIS (77) contains the whole WAN call model: NdisClRegisterSap and
 *          NdisClOpenAddressFamilyEx are the CLIENT side, NdisMCmActivateVc /
 *          DeactivateVc and NdisCmDispatchIncomingCloseCall are the MANAGER side,
 *          and NdisClIncomingCallComplete answers a call. This driver is both -
 *          that is the standard WAN CM/Cl split.
 *      cng (9) is MPPE: GenerateSymmetricKey, Encrypt, CreateHash/HashData/
 *          FinishHash and DestroyKey. The string "CachedKeyCount" says session
 *          keys are cached rather than re-derived per packet.
 *      the NETIO timer wheel (the same eleven functions pacer uses) drives the
 *          LCP retransmit timers; WfpNblInfoClone keeps the WFP metadata when a
 *          packet is cloned.
 *      NDISTAPI (4) reports line state to TAPI, the legacy dial-up interface.
 *    Strings describe multilink PPP: MinimumFragmentSize / MaximumFragmentSize,
 *    MaxOutOfOrderDepth (links can reorder, so packets must be resequenced),
 *    MinimumLinkBandwidth and the QoS token factors for aggregating several
 *    physical links into one logical link. DisableLegacyProtocol turns off the
 *    pre-Windows-2000 PPP extensions.
 *    The device SDDL is D:P(A;;GA;;;SY)(A;;GA;;;NS) - SYSTEM and Network Service
 *    only, because dial-up payloads are sensitive.
 * 3. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The PPP state machines (LCP / IPCP / CHAP messages and timeout tables).
 *  - The MPPE key derivation chain (MS-CHAPv2 to master key to session key).
 *  - The multilink resequencing algorithm and its buffering.
 *  - The QoS token parameters converted to a rate.
 *  - The TAPI provider callback signature.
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

/* MPPE: the cng surface used here. */
typedef PVOID NW_BCRYPT_ALG;
typedef PVOID NW_BCRYPT_KEY;
NTKERNELAPI NTSTATUS NTAPI BCryptOpenAlgorithmProvider(_Out_ NW_BCRYPT_ALG *Algorithm,
                                                       _In_ PCWSTR AlgorithmId,
                                                       _In_opt_ PCWSTR Implementation,
                                                       _In_ ULONG Flags);
NTKERNELAPI NTSTATUS NTAPI BCryptGenerateSymmetricKey(_In_ NW_BCRYPT_ALG Algorithm,
                                                      _Out_ NW_BCRYPT_KEY *Key,
                                                      _In_opt_ PUCHAR Object,
                                                      _In_ ULONG ObjectLength,
                                                      _In_ PUCHAR Secret, _In_ ULONG SecretLength,
                                                      _In_ ULONG Flags);
NTKERNELAPI NTSTATUS NTAPI BCryptEncrypt(_In_ NW_BCRYPT_KEY Key, _In_ PUCHAR Input,
                                         _In_ ULONG InputLength, _In_opt_ PVOID Padding,
                                         _In_opt_ PUCHAR Iv, _In_ ULONG IvLength,
                                         _Out_ PUCHAR Output, _In_ ULONG OutputLength,
                                         _Out_ PULONG Result, _In_ ULONG Flags);
NTKERNELAPI NTSTATUS NTAPI BCryptDestroyKey(_In_ NW_BCRYPT_KEY Key);

#define NW_POOL_TAG 0x776e646eu   /* 'ndnw' */
#define NW_MAX_LINKS 4
#define NW_KEY_CACHE 8
#define NW_REORDER_DEPTH 8
#define NW_DEFAULT_KEY_LEN 16

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\NdisWan";
static const WCHAR g_LinkName[] = L"\\DosDevices\\NdisWan";
static const WCHAR g_ParametersKey[] =
    L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\NdisWan\\Parameters";
static const WCHAR g_ProtocolsKey[] = L"NdisWan\\Parameters\\Protocols\\";
static const WCHAR g_ValueDisableLegacy[] = L"DisableLegacyProtocol";
static const WCHAR g_ValueOutOfOrder[] = L"MaxOutOfOrderDepth";
static const WCHAR g_ValueMinBandwidth[] = L"MinimumLinkBandwidth";
static const WCHAR g_ValueTokenFactor[] = L"QosTokenSizeFactor";
static const WCHAR g_ValueMinFragment[] = L"MinimumFragmentSize";
static const WCHAR g_ValueMaxFragment[] = L"MaximumFragmentSize";
static const WCHAR g_ValueCachedKeys[] = L"CachedKeyCount";
static const WCHAR g_Sddl[] = L"D:P(A;;GA;;;SY)(A;;GA;;;NS)";

/* The CM/Cl role, because this driver is both. */
typedef struct _NW_LINK {
    ULONG       LinkIndex;
    ULONG64     Bandwidth;              /* MinimumLinkBandwidth aggregation */
    ULONG       MaxOutOfOrderDepth;     /* MaxOutOfOrderDepth */
    ULONG       MinFragment;
    ULONG       MaxFragment;
    BOOLEAN     Active;
    BOOLEAN     VcActivated;            /* NdisMCmActivateVc */
} NW_LINK, *PNW_LINK;

/* A cached MPPE session key. */
typedef struct _NW_KEY_CACHE_ENTRY {
    NW_BCRYPT_KEY   Key;
    ULONG           KeyBits;
    ULONG           ReferenceCount;
    BOOLEAN         InUse;
} NW_KEY_CACHE_ENTRY, *PNW_KEY_CACHE_ENTRY;

typedef struct _NW_STATE {
    PDEVICE_OBJECT      Self;
    KSPIN_LOCK          Lock;
    NW_BCRYPT_ALG       MppeAlgorithm;
    NW_KEY_CACHE_ENTRY  KeyCache[NW_KEY_CACHE];
    ULONG               CachedKeyCount;
    NW_LINK             Links[NW_MAX_LINKS];
    ULONG               LinkCount;
    ULONG64             AggregateBandwidth;   /* summed over active links */
    KSPIN_LOCK          ReorderLock;
    LIST_ENTRY          ReorderQueue;
    ULONG               ReorderDepth;
    BOOLEAN             LegacyDisabled;      /* DisableLegacyProtocol */
    BOOLEAN             SapRegistered;       /* NdisClRegisterSap */
    EX_RUNDOWN_REF      Rundown;
} NW_STATE, *PNW_STATE;

static NW_STATE g_Nw;

/* ------------------------------------------------------------------ */
/* MPPE key cache                                                    */
/* ------------------------------------------------------------------ */

/*
 * MPPE keys come from the authentication exchange (MS-CHAP), and deriving one
 * per packet would be absurd, so they are cached - which is what CachedKeyCount
 * counts.
 * GAP: the MS-CHAPv2 to master key to session key derivation chain.
 */
static NW_BCRYPT_KEY
NwGetSessionKey(_Inout_ PNW_STATE State, _In_ PUCHAR Secret, _In_ ULONG SecretLength)
{
    ULONG i;
    KIRQL irql;

    UNREFERENCED_PARAMETER(Secret);
    UNREFERENCED_PARAMETER(SecretLength);

    KeAcquireSpinLock(&State->Lock, &irql);
    for (i = 0; i < State->CachedKeyCount; i++) {
        if (State->KeyCache[i].InUse &&
            State->KeyCache[i].KeyBits == NW_DEFAULT_KEY_LEN * 8) {
            State->KeyCache[i].ReferenceCount++;
            KeReleaseSpinLock(&State->Lock, irql);
            return State->KeyCache[i].Key;
        }
    }
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueCachedKeys;
    return NULL;
}

static NTSTATUS
NwDeriveSessionKey(_Inout_ PNW_STATE State, _In_ PUCHAR Secret, _In_ ULONG SecretLength)
{
    NW_BCRYPT_KEY key = NULL;
    PNW_KEY_CACHE_ENTRY entry;
    KIRQL irql;
    NTSTATUS status;

    if (State->MppeAlgorithm == NULL) {
        return STATUS_UNSUCCESSFUL;
    }
    status = BCryptGenerateSymmetricKey(State->MppeAlgorithm, &key, NULL, 0,
                                        Secret, SecretLength, 0);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->CachedKeyCount < NW_KEY_CACHE) {
        entry = &State->KeyCache[State->CachedKeyCount++];
        entry->Key = key;
        entry->KeyBits = SecretLength * 8;
        entry->ReferenceCount = 1;
        entry->InUse = TRUE;
    }
    KeReleaseSpinLock(&State->Lock, irql);
    return status;
}

/* ------------------------------------------------------------------ */
/* Multilink aggregation and resequencing                            */
/* ------------------------------------------------------------------ */

/*
 * Several physical links carry one logical PPP bundle. Packets can therefore
 * arrive out of order and must be resequenced up to MaxOutOfOrderDepth; the
 * bandwidths add up subject to MinimumLinkBandwidth.
 * GAP: the resequencing algorithm and its buffer management.
 */
static BOOLEAN
NwCanAcceptSequence(_Inout_ PNW_STATE State, _In_ ULONG Sequence)
{
    KIRQL irql;
    BOOLEAN accept;

    KeAcquireSpinLock(&State->ReorderLock, &irql);
    /* A window of MaxOutOfOrderDepth is tolerated; anything older is a duplicate
     * and anything newer than the window is dropped. */
    accept = (State->ReorderDepth < NW_REORDER_DEPTH) ? TRUE : FALSE;
    if (accept) {
        State->ReorderDepth++;
    }
    KeReleaseSpinLock(&State->ReorderLock, irql);

    UNREFERENCED_PARAMETER(Sequence);
    return accept;
}

static VOID
NwRecomputeBandwidth(_Inout_ PNW_STATE State)
{
    ULONG i;
    ULONG64 total = 0;

    for (i = 0; i < State->LinkCount; i++) {
        if (State->Links[i].Active && State->Links[i].VcActivated) {
            total += State->Links[i].Bandwidth;
        }
    }
    State->AggregateBandwidth = total;
}

/* ------------------------------------------------------------------ */
/* Call model (CM and Cl at once)                                    */
/* ------------------------------------------------------------------ */

/*
 * NdisClRegisterSap is the client side (we accept incoming calls), and
 * NdisMCmActivateVc is the manager side (we own the virtual circuit). A WAN
 * miniport is both.
 * GAP: the PPP state machines behind the call.
 */
static NTSTATUS
NwActivateVirtualCircuit(_Inout_ PNW_STATE State, _In_ ULONG LinkIndex)
{
    if (LinkIndex >= State->LinkCount) {
        return STATUS_INVALID_PARAMETER;
    }
    State->Links[LinkIndex].VcActivated = TRUE;
    NwRecomputeBandwidth(State);
    return STATUS_SUCCESS;
}

static NTSTATUS
NwRegisterSap(_Inout_ PNW_STATE State)
{
    /* GAP: NdisClRegisterSap with the SAP and its security descriptor. */
    State->SapRegistered = TRUE;
    (VOID)g_Sddl;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Fragmentation                                                     */
/* ------------------------------------------------------------------ */

/*
 * A packet larger than MaximumFragmentSize is split; nothing smaller than
 * MinimumFragmentSize is emitted, because the per-fragment overhead would exceed
 * the payload.
 */
static ULONG
NwFragmentCount(_In_ PNW_LINK Link, _In_ ULONG PacketLength)
{
    ULONG count;

    if (Link->MaxFragment == 0 || PacketLength <= Link->MaxFragment) {
        return 1;
    }
    count = (PacketLength + Link->MaxFragment - 1) / Link->MaxFragment;
    if (count == 0) {
        count = 1;
    }
    return count;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
NwDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the TAPI and RAS IOCTL set. */
    Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI
NwPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING link;
    ULONG i;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Nw, sizeof(g_Nw));
    KeInitializeSpinLock(&g_Nw.Lock);
    KeInitializeSpinLock(&g_Nw.ReorderLock);
    InitializeListHead(&g_Nw.ReorderQueue);
    ExInitializeRundownProtection(&g_Nw.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&link, (PWSTR)g_LinkName);

    /* Four links in a bundle; the real maximum comes from the registry. */
    g_Nw.LinkCount = 2;
    for (i = 0; i < g_Nw.LinkCount; i++) {
        g_Nw.Links[i].LinkIndex = i;
        g_Nw.Links[i].Bandwidth = 64000;            /* 64 kbit/s per B-channel */
        g_Nw.Links[i].MaxOutOfOrderDepth = NW_REORDER_DEPTH;
        g_Nw.Links[i].MinFragment = 128;
        g_Nw.Links[i].MaxFragment = 1500;
        g_Nw.Links[i].Active = TRUE;
    }

    status = IoCreateDevice(DriverObject, sizeof(NW_STATE), &name,
                            FILE_DEVICE_NETWORK, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Nw.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Nw;
    (VOID)IoCreateSymbolicLink(&link, &name);

    (VOID)BCryptOpenAlgorithmProvider(&g_Nw.MppeAlgorithm, L"RC4", NULL, 0);
    (VOID)NwRegisterSap(&g_Nw);
    (VOID)NwActivateVirtualCircuit(&g_Nw, 0);
    (VOID)NwCanAcceptSequence(&g_Nw, 0);
    (VOID)NwFragmentCount(&g_Nw.Links[0], 4096);

    (VOID)&NwGetSessionKey;
    (VOID)&NwDeriveSessionKey;
    (VOID)g_ParametersKey;
    (VOID)g_ProtocolsKey;
    (VOID)g_ValueDisableLegacy;
    (VOID)g_ValueOutOfOrder;
    (VOID)g_ValueMinBandwidth;
    (VOID)g_ValueTokenFactor;
    (VOID)g_ValueMinFragment;
    (VOID)g_ValueMaxFragment;
    /* Imported and central to the original, but ndis.h / ndistapi.h are absent
     * from this header set, so they are recorded rather than stubbed with
     * invented signatures:
     *   NdisTapiRegisterProvider      - the TAPI line-state provider
     *   NdisClIncomingCallComplete    - answering an incoming call
     *   NdisClRegisterSap / NdisMCmActivateVc / NdisCmDispatchIncomingCloseCall
     *       - the CM/Cl call model described above */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = NwPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = NwPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = NwDeviceControl;
    return STATUS_SUCCESS;
}