/*
 * winnat.c — Clean-room C reimplementation of Microsoft's winnat.sys
 *             ("Windows NAT Driver", 333 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Windows NAT Driver"; five DLLs - ntoskrnl, NETIO, NDIS, ksecdd and fwpkclnt. Strings include RSCAware, UROAware, ClampMssEnabled and two TCP
 *    sequence-number options.
 * 2. One NAT serving three fronts: Internet Connection Sharing for ordinary users, the Hyper-V virtual switch and Windows containers. All three need the same thing - many
 *    machines behind one public address - which is why one driver serves them all.
 * 3. The *Aware switches expose NAT's fundamental conflict with hardware offload. RSC and URO coalesce several packets into one inside the NIC, but NAT must rewrite every
 *    packet's addresses, so a coalesced packet has to be split again - undoing the offload's benefit. "Aware" means "I know you merged them and I will split them correctly."
 *    The more aggressive the hardware optimisation, the harder it is for a middle layer to intervene.
 * 4. ClampMssEnabled is NAT's classic problem: a host on a 9000-byte MTU sends through a NAT to a host on 1500, the packets are too large, and because they carry DF the receiver
 *    drops them silently rather than sending an ICMP. So the NAT rewrites the MSS option down to a workable value. It is the only place in this project that fixes an MTU problem
 *    from the middle rather than at an endpoint.
 * 5. TcpSeqValidation and TcpSeqRandomization make the NAT a security component as well as a translator - it validates incoming sequence numbers against injection and
 *    randomises its own so guessing is harder. Being a middleman is both a risk and an opportunity: the NAT is itself a target, and it is also perfectly placed to check.
 * 6. NAT looks like address translation but actually does five things: translation, port translation because addresses are scarce, connection tracking so return packets find
 *    their way, MSS clamping so large-MTU peers can talk, and application-layer gateways that rewrite addresses embedded inside FTP and SIP payloads. The ALG is the fragile
 *    part, because it means parsing other people's protocols.
 * 7. It cannot be user mode in either Linux or Windows, because NAT sits on the path of EVERY packet and user mode would mean a context switch per packet. That also makes it one
 *    of the kernel's most exposed components, since it parses the widest range of untrusted input in the system - the outermost trust boundary here.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The connection tracking table.
 *  - Port allocation.
 *  - The ALGs.
 *  - The fwpkclnt interface.
 *  - Failover logic.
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

#define WN_POOL_TAG 0x74616e77u   /* 'wnat' */
#define WN_MAX_SESSIONS 8
#define WN_MAX_EXTERNAL 2
#define WN_DEFAULT_MSS 1460

/* Observed strings: offload awareness, MSS clamping and sequence hardening. */
static const WCHAR g_ValueRscAware[] = L"RSCAware";
static const WCHAR g_ValueUroAware[] = L"UROAware";
static const WCHAR g_ValueFragmentAware[] = L"FragmentAware";
static const WCHAR g_ValueForceInternalRoute[] = L"ForceInternalRoute";
static const WCHAR g_ValueDisableFailOver[] = L"DisableFailOver";
static const WCHAR g_ValueTcpSeqValidation[] = L"TcpSeqValidation";
static const WCHAR g_ValueTcpSeqRandomization[] = L"TcpSeqRandomization";
static const WCHAR g_ValueClampMss[] = L"ClampMssEnabled";
static const WCHAR g_ValuePortChunk[] = L"PortChunkSize";
static const WCHAR g_ValueUdpTimeout[] = L"UdpSessionTimeout";
static const WCHAR g_ValueWildcard[] = L"Wildcard";
static const WCHAR g_DefaultProfile[] = L"default";

/* A translation entry: what makes a return packet find its way home. */
typedef struct _WN_SESSION {
    ULONG       SessionId;
    ULONG       InternalAddress;
    USHORT      InternalPort;
    USHORT      ExternalPort;
    ULONG       ExternalAddress;
    ULONG       PacketsIn;
    ULONG       PacketsOut;
    ULONG       MssRewrites;
    ULONG       SequenceRejections;
    ULONG       AgeSeconds;
    BOOLEAN     Tcp;
    BOOLEAN     Active;
} WN_SESSION, *PWN_SESSION;

typedef struct _WN_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    WN_SESSION      Sessions[WN_MAX_SESSIONS];
    ULONG           SessionCount;
    ULONG           ExternalAddresses[WN_MAX_EXTERNAL];
    ULONG           ExternalCount;
    ULONG           ActiveExternal;
    ULONG           NextPort;           /* allocated in chunks */
    ULONG           PortChunkSize;
    ULONG           UdpTimeoutSeconds;
    ULONG           CoalescedSplits;    /* RSC/URO packets taken apart to rewrite */
    ULONG           SequenceRandoms;
    ULONG           FailOvers;
    BOOLEAN         ClampMss;
    BOOLEAN         SeqValidation;
    BOOLEAN         SeqRandomization;
    BOOLEAN         FailOverEnabled;
    EX_RUNDOWN_REF  Rundown;
} WN_STATE, *PWN_STATE;

static WN_STATE g_Wn;

/* ------------------------------------------------------------------ */
/* Sessions                                                          */
/* ------------------------------------------------------------------ */

/*
 * Connection tracking is what makes NAT possible at all: the return packet arrives with no memory of which inside host asked, so the translation table is the memory. Ports are
 * allocated in chunks to reduce collisions and lock contention.
 * GAP: the hash table and the actual packet rewriting.
 */
static NTSTATUS
WnCreateSession(_Inout_ PWN_STATE State, _In_ ULONG InternalAddress, _In_ USHORT InternalPort,
                _In_ BOOLEAN Tcp, _Out_ PULONG SessionId)
{
    KIRQL irql;
    PWN_SESSION session;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->SessionCount >= WN_MAX_SESSIONS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (State->ExternalCount == 0) {
        /* No external address: nothing to translate onto. */
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_UNSUCCESSFUL;
    }
    session = &State->Sessions[State->SessionCount++];
    RtlZeroMemory(session, sizeof(*session));
    session->SessionId = State->SessionCount;
    session->InternalAddress = InternalAddress;
    session->InternalPort = InternalPort;
    session->ExternalAddress = State->ExternalAddresses[State->ActiveExternal];
    session->ExternalPort = (USHORT)State->NextPort;
    session->Tcp = Tcp;
    session->Active = TRUE;

    /* Ports are handed out in chunks rather than one at a time. */
    State->NextPort += State->PortChunkSize;
    if (State->NextPort > 65535) {
        State->NextPort = 1024;
    }
    *SessionId = session->SessionId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValuePortChunk;
    (VOID)g_ValueUdpTimeout;
    (VOID)g_ValueWildcard;
    (VOID)g_DefaultProfile;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Offload awareness                                                 */
/* ------------------------------------------------------------------ */

/*
 * RSC and URO merge packets inside the NIC, and NAT has to rewrite every one - so a merged packet must be split again. That does not conflict with the offload so much as
 * cancel it for translated traffic, which is why the switches exist rather than the behaviour being automatic.
 */
static NTSTATUS
WnHandleCoalesced(_Inout_ PWN_STATE State, _In_ ULONG SessionId, _In_ ULONG MergedSegments)
{
    ULONG i;

    if (MergedSegments == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->SessionCount; i++) {
        PWN_SESSION session = &State->Sessions[i];

        if (session->SessionId != SessionId || !session->Active) {
            continue;
        }
        /* One coalesced receive becomes several packets to rewrite. */
        if (MergedSegments > 1) {
            State->CoalescedSplits += MergedSegments - 1;
            (VOID)g_ValueRscAware;
            (VOID)g_ValueUroAware;
            (VOID)g_ValueFragmentAware;
        }
        session->PacketsIn += MergedSegments;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* MSS clamping                                                      */
/* ------------------------------------------------------------------ */

/*
 * A peer on a huge MTU sends segments a peer on 1500 cannot take, and with DF set the receiver drops them without an ICMP to say so. Rewriting the MSS option is the only fix
 * available from the middle - the one place in this project where an MTU problem is solved in transit rather than at an endpoint.
 */
static NTSTATUS
WnClampMss(_Inout_ PWN_STATE State, _In_ ULONG SessionId, _In_ ULONG AnnouncedMss,
           _Out_ PULONG AdjustedMss)
{
    ULONG i;

    if (!State->ClampMss) {
        *AdjustedMss = AnnouncedMss;
        return STATUS_SUCCESS;
    }

    for (i = 0; i < State->SessionCount; i++) {
        PWN_SESSION session = &State->Sessions[i];

        if (session->SessionId != SessionId || !session->Active) {
            continue;
        }
        if (AnnouncedMss > WN_DEFAULT_MSS) {
            session->MssRewrites++;
            *AdjustedMss = WN_DEFAULT_MSS;
            (VOID)g_ValueClampMss;
            return STATUS_SUCCESS;
        }
        *AdjustedMss = AnnouncedMss;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Hardening                                                         */
/* ------------------------------------------------------------------ */

/*
 * Being a middleman is both a risk and an opportunity: the NAT is itself a target for injection, and its position lets it validate what arrives and randomise what it sends.
 */
static NTSTATUS
WnValidateSequence(_Inout_ PWN_STATE State, _In_ ULONG SessionId, _In_ BOOLEAN Plausible)
{
    ULONG i;

    for (i = 0; i < State->SessionCount; i++) {
        PWN_SESSION session = &State->Sessions[i];

        if (session->SessionId != SessionId || !session->Active) {
            continue;
        }
        if (State->SeqValidation && !Plausible) {
            /* Not plausible for this connection: refuse rather than pass it up. */
            session->SequenceRejections++;
            (VOID)g_ValueTcpSeqValidation;
            return STATUS_UNSUCCESSFUL;
        }
        if (State->SeqRandomization) {
            State->SequenceRandoms++;
            (VOID)g_ValueTcpSeqRandomization;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* External interfaces                                               */
/* ------------------------------------------------------------------ */

/*
 * More than one external interface means a failover decision: which address a new session is translated onto. Frozen when failover is disabled, because some deployments need
 * traffic to stay where it was put.
 */
static NTSTATUS
WnAddExternalInterface(_Inout_ PWN_STATE State, _In_ ULONG Address)
{
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ExternalCount >= WN_MAX_EXTERNAL) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    State->ExternalAddresses[State->ExternalCount++] = Address;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

static NTSTATUS
WnFailOver(_Inout_ PWN_STATE State, _In_ ULONG NewActive)
{
    if (!State->FailOverEnabled) {
        (VOID)g_ValueDisableFailOver;
        return STATUS_UNSUCCESSFUL;
    }
    if (NewActive >= State->ExternalCount) {
        return STATUS_INVALID_PARAMETER;
    }
    State->ActiveExternal = NewActive;
    State->FailOvers++;
    return STATUS_SUCCESS;
}

static VOID
WnConfigure(_Inout_ PWN_STATE State, _In_ BOOLEAN ClampMss, _In_ BOOLEAN SeqValidation,
            _In_ BOOLEAN SeqRandomization, _In_ ULONG PortChunkSize)
{
    State->ClampMss = ClampMss;
    State->SeqValidation = SeqValidation;
    State->SeqRandomization = SeqRandomization;
    State->PortChunkSize = PortChunkSize == 0 ? 1 : PortChunkSize;
    (VOID)g_ValueForceInternalRoute;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
WnPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG sessionId = 0;
    ULONG mss = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Wn, sizeof(g_Wn));
    KeInitializeSpinLock(&g_Wn.Lock);
    ExInitializeRundownProtection(&g_Wn.Rundown);
    WnConfigure(&g_Wn, TRUE, TRUE, TRUE, 64);
    g_Wn.UdpTimeoutSeconds = 120;
    g_Wn.FailOverEnabled = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Wn.Self = deviceObject;

    /* Two external interfaces, a TCP session translated onto the first, a coalesced receive split, MSS clamped, a bad sequence refused. */
    (VOID)WnAddExternalInterface(&g_Wn, 0x0A000001);
    (VOID)WnAddExternalInterface(&g_Wn, 0x0A000002);
    (VOID)WnCreateSession(&g_Wn, 0xC0A80164, 50000, TRUE, &sessionId);
    (VOID)WnHandleCoalesced(&g_Wn, sessionId, 4);
    (VOID)WnClampMss(&g_Wn, sessionId, 8960, &mss);
    (VOID)WnValidateSequence(&g_Wn, sessionId, FALSE);
    (VOID)WnFailOver(&g_Wn, 1);

    /* Connection tracking, the ALGs and the fwpkclnt integration are GAPs: the NAT headers are not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = WnPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WnPassThrough;
    return STATUS_SUCCESS;
}