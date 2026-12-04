/*
 * srv2.c — Clean-room C reimplementation of Microsoft's srv2.sys
 *          ("Smb 2.0 Server driver", 992 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Smb 2.0 Server driver"; six DLLs - ntoskrnl, HAL, TDI, srvnet, ext-ms-win-ntos-werkernel and ksecdd. Strings include the two
 *    Honor*AlgorithmSuiteOrder policies, smb2creditsmax and OplockBreakTimeout.
 * 2. This is the exact mirror of mrxsmb20 analysed one round ago, and the import tables correspond: rdbss becomes srvnet, mrxsmb's legacy base becomes TDI, and
 *    BOTH ends share ksecdd for authentication and werkernel for error reporting. Two drivers pointing in opposite directions, independently coded, relying on
 *    the same underlying services.
 * 3. smb2creditsmax is SMB 2's flow control. Every request and response carries a credit grant, letting the server decide how many requests a client may have in
 *    flight - too many exhausts resources, too few wastes bandwidth - and the maximum grant per response is configurable. SMB 1 had only multiplex ids, a much
 *    blunter instrument. Four layers of flow control exist in this project: TCP congestion control, rasl2tp's retry budget, AHCI's command throttling and this;
 *    SMB 2's credits are the only one granted explicitly by the application layer.
 * 4. OplockBreakTimeout is the timeout on an oplock break, and oplocks are the heart of CIFS performance: the client asks to cache a file, the server grants it
 *    on condition that nobody else wants it, and when someone does, the server BREAKS the oplock and asks for the cache back. A client that will not answer
 *    would block everyone, so the server forces the break. A cache coherence protocol facing the zombie-client problem - and note that CSC's offline files,
 *    analysed last round, depend on oplocks to know whether a cached copy is still valid. A chain from the user's view down to the protocol primitive.
 * 5. The two Honor*AlgorithmSuiteOrder values live under Policies\Microsoft\Windows\LanmanServer: SMB 3.1.1 negotiates algorithm suites with a priority order,
 *    and an enterprise may require a different order for compliance, so these flags say whether to honour the policy rather than the default. The configuration
 *    side of exactly the four AEAD algorithms mrxsmb20 carried.
 * 6. MaxThreadsPerNumaNode shows a NUMA-aware thread pool, and MaxReadWriteSizeForWSK shows Winsock Kernel as the transport - which is what srvnet wraps, with
 *    TDI kept for a legacy path.
 * 7. The size comparison is the cleanest protocol measurement available here: 391 KB client against 992 KB server, 2.5 to one. The server decides everything -
 *    connection acceptance for many clients, credential verification and session creation, file operations with ACL checks, oplock break initiation and timeout,
 *    credit allocation, SMB status mapping - while the client only asks. Almost every network protocol's server is larger than its client, and SMB is the only
 *    pair in this project where both halves live in the kernel and can be compared directly.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full SMB2 command implementation.
 *  - The oplock state machine.
 *  - The credit scheduling algorithm.
 *  - Compression.
 *  - The srvnet interface.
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
#ifndef STATUS_TIMEOUT
#define STATUS_TIMEOUT ((NTSTATUS)0x00000102L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define SV_POOL_TAG 0x32767273u   /* 'srv2' */
#define SV_MAX_SESSIONS 4
#define SV_MAX_OPLOCKS 4

/* Observed strings. */
static const WCHAR g_HonorSigningOrder[] = L"HonorSigningAlgorithmSuiteOrder";
static const WCHAR g_HonorCompressionOrder[] = L"HonorCompressionAlgorithmSuiteOrder";
static const WCHAR g_PolicyKey[] = L"\\Registry\\Machine\\Software\\Policies\\Microsoft\\Windows\\LanmanServer";
static const WCHAR g_ValueCreditsMax[] = L"smb2creditsmax";
static const WCHAR g_ValueOplockTimeout[] = L"OplockBreakTimeout";
static const WCHAR g_ValueMaxThreads[] = L"MaxThreadsPerNumaNode";
static const WCHAR g_ValueWskSize[] = L"MaxReadWriteSizeForWSK";
static const WCHAR g_ValueAsyncCredits[] = L"asynchronouscredits";
static const WCHAR g_ServerName[] = L"SMB Server";
static const WCHAR g_PackageNegotiate[] = L"Negotiate";
static const WCHAR g_ResumeKeyFilter[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\ResumeKeyFilter";

/* Oplock states: granted, breaking, and gone. */
typedef enum _SV_OPLOCK {
    SvOplockNone = 0,
    SvOplockGranted,                /* the client may cache */
    SvOplockBreaking,               /* we have asked for it back */
    SvOplockBroken
} SV_OPLOCK;

typedef struct _SV_OPLOCK_ENTRY {
    ULONG       EntryId;
    SV_OPLOCK   State;
    ULONG64     OwnerSession;
    ULONG       BreakTimeouts;
    BOOLEAN     Active;
} SV_OPLOCK_ENTRY, *PSV_OPLOCK_ENTRY;

typedef struct _SV_SESSION {
    ULONG       SessionId;
    ULONG       CreditsGranted;
    ULONG       CreditsUsed;
    ULONG       Requests;
    ULONG       OplocksHeld;
    BOOLEAN     Authenticated;
    BOOLEAN     Encrypted;
} SV_SESSION, *PSV_SESSION;

typedef struct _SV_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    SV_SESSION      Sessions[SV_MAX_SESSIONS];
    ULONG           SessionCount;
    SV_OPLOCK_ENTRY Oplocks[SV_MAX_OPLOCKS];
    ULONG           OplockCount;
    ULONG           CreditsMax;
    ULONG           OplockTimeoutMs;
    ULONG           MaxThreadsPerNuma;
    ULONG           CreditsGranted;
    ULONG           CreditExhaustions;
    ULONG           OplockBreaks;
    ULONG           ForcedBreaks;   /* the client did not answer in time */
    ULONG           PolicyOverrides;
    BOOLEAN         HonourSigningOrder;
    EX_RUNDOWN_REF  Rundown;
} SV_STATE, *PSV_STATE;

static SV_STATE g_Sv;

/* ------------------------------------------------------------------ */
/* Sessions and credits                                              */
/* ------------------------------------------------------------------ */

/*
 * Credits are SMB 2's flow control: the server grants a client permission for N requests in flight, and the grant adapts. A client that spends its credits must
 * wait, which is the whole point - it protects the server without throttling a well-behaved client.
 * GAP: the srvnet transport and the SMB2 session setup.
 */
static NTSTATUS
SvCreateSession(_Inout_ PSV_STATE State, _In_ BOOLEAN Authenticated, _Out_ PULONG SessionId)
{
    KIRQL irql;
    PSV_SESSION session;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->SessionCount >= SV_MAX_SESSIONS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    session = &State->Sessions[State->SessionCount++];
    RtlZeroMemory(session, sizeof(*session));
    session->SessionId = State->SessionCount;
    session->Authenticated = Authenticated;
    /* Start generous: a well-behaved client should never notice the mechanism. */
    session->CreditsGranted = State->CreditsMax;
    *SessionId = session->SessionId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueCreditsMax;
    (VOID)g_ValueAsyncCredits;
    (VOID)g_ValueMaxThreads;
    (VOID)g_ValueWskSize;
    (VOID)g_ServerName;
    (VOID)g_PackageNegotiate;
    (VOID)g_ResumeKeyFilter;
    return STATUS_SUCCESS;
}

static NTSTATUS
SvConsumeCredit(_Inout_ PSV_STATE State, _In_ ULONG SessionId)
{
    ULONG i;

    for (i = 0; i < State->SessionCount; i++) {
        PSV_SESSION session = &State->Sessions[i];

        if (session->SessionId != SessionId) {
            continue;
        }
        if (!session->Authenticated) {
            return STATUS_UNSUCCESSFUL;     /* no session setup, no requests */
        }
        if (session->CreditsUsed >= session->CreditsGranted) {
            /* Out of credits: the client must wait for a grant on a response. */
            State->CreditExhaustions++;
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        session->CreditsUsed++;
        session->Requests++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
SvGrantCredits(_Inout_ PSV_STATE State, _In_ ULONG SessionId, _In_ ULONG Count)
{
    ULONG i;

    for (i = 0; i < State->SessionCount; i++) {
        if (State->Sessions[i].SessionId != SessionId) {
            continue;
        }
        /* Never exceed the configured maximum per response. */
        if (Count > State->CreditsMax) {
            Count = State->CreditsMax;
        }
        State->Sessions[i].CreditsGranted += Count;
        State->CreditsGranted += Count;
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Oplocks                                                           */
/* ------------------------------------------------------------------ */

/*
 * The heart of CIFS performance and its hardest consistency problem. A client may cache a file only while nobody else wants it; when someone does, the server
 * breaks the oplock and asks for the cache back. A client that will not answer would block everyone, so after OplockBreakTimeout the break is forced.
 */
static NTSTATUS
SvGrantOplock(_Inout_ PSV_STATE State, _In_ ULONG SessionId, _Out_ PULONG EntryId)
{
    KIRQL irql;
    PSV_OPLOCK_ENTRY entry;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->OplockCount >= SV_MAX_OPLOCKS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    entry = &State->Oplocks[State->OplockCount++];
    RtlZeroMemory(entry, sizeof(*entry));
    entry->EntryId = State->OplockCount;
    entry->State = SvOplockGranted;
    entry->OwnerSession = SessionId;
    entry->Active = TRUE;
    *EntryId = entry->EntryId;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

static NTSTATUS
SvBreakOplock(_Inout_ PSV_STATE State, _In_ ULONG EntryId, _In_ BOOLEAN ClientResponded,
              _In_ ULONG ElapsedMs)
{
    ULONG i;

    for (i = 0; i < State->OplockCount; i++) {
        PSV_OPLOCK_ENTRY entry = &State->Oplocks[i];

        if (entry->EntryId != EntryId || !entry->Active) {
            continue;
        }

        entry->State = SvOplockBreaking;
        State->OplockBreaks++;

        if (ClientResponded && ElapsedMs <= State->OplockTimeoutMs) {
            entry->State = SvOplockBroken;
            (VOID)g_ValueOplockTimeout;
            return STATUS_SUCCESS;
        }

        /* No answer in time: force it, because one stuck client must not block the rest. */
        State->ForcedBreaks++;
        entry->BreakTimeouts++;
        entry->State = SvOplockBroken;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Algorithm suites                                                  */
/* ------------------------------------------------------------------ */

/*
 * SMB 3.1.1 negotiates algorithm suites in a priority order, and an enterprise may demand a different order for compliance - so these flags say whether to obey
 * the policy rather than the default. The configuration side of the four AEAD algorithms the client carries.
 */
static VOID
SvLoadPolicy(_Inout_ PSV_STATE State, _In_ BOOLEAN HonourSigning, _In_ BOOLEAN HonourCompression)
{
    State->HonourSigningOrder = HonourSigning;
    if (HonourSigning || HonourCompression) {
        State->PolicyOverrides++;
    }
    (VOID)g_HonorSigningOrder;
    (VOID)g_HonorCompressionOrder;
    (VOID)g_PolicyKey;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
SvPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG entryId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Sv, sizeof(g_Sv));
    KeInitializeSpinLock(&g_Sv.Lock);
    ExInitializeRundownProtection(&g_Sv.Rundown);
    g_Sv.CreditsMax = 32;
    g_Sv.OplockTimeoutMs = 35000;
    g_Sv.MaxThreadsPerNuma = 16;
    SvLoadPolicy(&g_Sv, TRUE, FALSE);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Sv.Self = deviceObject;

    /* A session consumes credits until exhausted, then an oplock is granted and broken forcibly because the client did not answer. */
    (VOID)SvCreateSession(&g_Sv, TRUE, &sessionId);
    (VOID)SvConsumeCredit(&g_Sv, sessionId);
    (VOID)SvGrantCredits(&g_Sv, sessionId, 8);
    (VOID)SvGrantOplock(&g_Sv, sessionId, &entryId);
    (VOID)SvBreakOplock(&g_Sv, entryId, FALSE, 40000);   /* forced: past the timeout */

    /* The srvnet transport, the full SMB2 command set and the oplock state machine are GAPs: the SMB headers are not in this header set, so they are recorded
     * rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = SvPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = SvPassThrough;
    return STATUS_SUCCESS;
}