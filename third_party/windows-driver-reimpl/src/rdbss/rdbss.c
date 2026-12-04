/*
 * rdbss.c — Clean-room C reimplementation of Microsoft's rdbss.sys
 *            ("Redirected Drive Buffering SubSystem Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Redirected Drive Buffering SubSystem Driver";
 *    service group Network. Three DLLs: ntoskrnl (331 imports - one of the
 *    largest single-DLL surfaces in this project), MUP (4) and ksecdd (9).
 *    .text is 161078 bytes. Every network redirector (mrxsmb, WebDAV, NFS) is
 *    built on this engine.
 * 2. Mechanism, by family:
 *      the cache manager (CcInitializeCacheMap, CcCopyRead/Write, the MDL
 *          variants, CcCoherencyFlushAndPurgeCache, CcDeferWrite,
 *          CcSetReadAheadGranularityEx) - this is the "Buffering" in the name: a
 *          network file gets local caching.
 *      oplocks (FsRtlInitializeOplock, FsRtlCheckOplockEx, FsRtlOplockBreakH2,
 *          FsRtlUpperOplockFsctrl, FsRtlCheckUpperOplock) - the reason SMB is
 *          fast: a client holding an oplock caches locally and is only
 *          interrupted when someone else wants the file.
 *      byte-range locks (the FsRtl*FileLock set).
 *      share access (IoCheckShareAccess and friends) plus
 *          IoIsFileObjectIgnoringSharing - the "ignore sharing" semantics a
 *          redirector needs.
 *      FsRtlRegisterUncProviderEx2 - THE real API for registering a redirector
 *          with MUP (dfsc uses the MupSurrogate* wrappers instead).
 *      power requests (PoCreatePowerRequest / PoSetPowerRequest) - a long network
 *          file operation must be able to stop the machine from sleeping.
 *      capabilities and restricted tokens (RtlCheckTokenCapability, SeGetLinkedToken,
 *          SspiCompareAuthIdentities) - the client decides whether this caller may
 *          reach the network at all.
 * 3. Strings name the layer objects (RxContext, Fcb, Fobx, SrvOpen) and the policy
 *    knobs: AsyncPrefixClaimThreshold, DisableByteRangeLockingOnReadOnlyFiles,
 *    AllowLowIntegrityNetworkAccess, EnableLinkedConnections. The interesting one
 *    is \VSMB-{dcc079ae-...}\SharedMemory$ - vSMB, the variant that moves SMB data
 *    over a shared-memory section instead of the network stack.
 * 4. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The FCB / FOBX / SRV_OPEN field layouts.
 *  - The oplock state machine (levels and the break flow).
 *  - Cache and writeback timing (the CcDeferWrite policy).
 *  - The vSMB shared-memory protocol.
 *  - Async prefix claiming.
 *  - The mini-redirector registration structure.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_SHARING_VIOLATION
#define STATUS_SHARING_VIOLATION ((NTSTATUS)0xC0000043L)
#endif
#ifndef STATUS_ACCESS_DENIED
#define STATUS_ACCESS_DENIED ((NTSTATUS)0xC0000022L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
NTKERNELAPI NTSTATUS NTAPI FsRtlRegisterUncProviderEx2(_Out_ PULONG ProviderId,
                                                       _In_ PUNICODE_STRING DeviceName,
                                                       _In_ PVOID Registration);
NTKERNELAPI VOID NTAPI FsRtlDeregisterUncProvider(_In_ ULONG ProviderId);
NTKERNELAPI NTSTATUS NTAPI RtlCheckTokenCapability(_In_opt_ PVOID Token,
                                                   _In_ PVOID Capability,
                                                   _In_ BOOLEAN HasCapability);

#define RX_POOL_TAG 0x73626472u   /* 'rdbs' */
#define RX_MAX_FCBS 32

/* Observed strings. */
static const WCHAR g_VsmbSharedMemory[] =
    L"\\VSMB-{dcc079ae-60ba-4d07-847c-3493609c0870}\\SharedMemory$";
static const WCHAR g_LanmanWorkstationKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\LanmanWorkStation\\Parameters";
static const WCHAR g_DeviceMup[] = L"\\Device\\Mup";
static const WCHAR g_DeviceFsWrap[] = L"\\Device\\FsWrap";
static const WCHAR g_ValueAsyncClaim[] = L"AsyncPrefixClaimThreshold";
static const WCHAR g_ValueDisableByteRange[] = L"DisableByteRangeLockingOnReadOnlyFiles";
static const WCHAR g_ValueLowIntegrity[] = L"AllowLowIntegrityNetworkAccess";
static const WCHAR g_ValueLinkedConnections[] = L"EnableLinkedConnections";

/* The oplock levels a redirector deals with. */
typedef enum _RX_OPLOCK {
    RxOplockNone = 0,
    RxOplockExclusive,
    RxOplockBatch,
    RxOplockHandle,
    RxOplockLevel2          /* read-caching only; the H2 break target */
} RX_OPLOCK;

/* FCB -> SRV_OPEN -> FOBX, the three layers named in the log strings. */
typedef struct _RX_FCB {
    UNICODE_STRING  Name;
    ULONG           ReferenceCount;
    ULONG           OpenCount;
    ULONG           HandleCount;
    RX_OPLOCK       Oplock;
    PVOID           SrvOpenList;        /* per-server opens */
    BOOLEAN         Orphaned;           /* "Orphaning: Fcb ..." */
    BOOLEAN         ReadOnly;
} RX_FCB, *PRX_FCB;

typedef struct _RX_FOBX {
    PRX_FCB     Fcb;
    ULONG       ShareAccess;
    ULONG       HandleCount;
} RX_FOBX, *PRX_FOBX;

typedef struct _RX_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    PRX_FCB         Fcbs[RX_MAX_FCBS];
    ULONG           FcbCount;
    PVOID           PowerRequest;       /* PoCreatePowerRequest */
    ULONG           UncProviderId;
    UNICODE_STRING  VsmbSharedMemory;
    ULONG           AsyncPrefixClaimThreshold;
    BOOLEAN         DisableByteRangeOnReadOnly;
    BOOLEAN         AllowLowIntegrity;
    EX_RUNDOWN_REF  Rundown;
} RX_STATE, *PRX_STATE;

static RX_STATE g_Rx;

/* ------------------------------------------------------------------ */
/* Oplock                                                            */
/* ------------------------------------------------------------------ */

/*
 * An oplock lets the client cache locally. When a second opener appears the lock
 * is BROKEN down to a weaker level - for a read-caching lock that means breaking
 * to Level2 (H2 in the API name).
 * GAP: the break flow and the acknowledgement.
 */
static RX_OPLOCK
RxBreakOplock(_Inout_ PRX_FCB Fcb, _In_ RX_OPLOCK Requested)
{
    RX_OPLOCK granted = RxOplockNone;
    KIRQL irql;

    KeAcquireSpinLock(&g_Rx.Lock, &irql);
    if (Fcb->Oplock > Requested) {
        /* Downgrade: batch/exclusive become Level2, which still allows read
         * caching but no write caching and no local handle. */
        if (Fcb->Oplock == RxOplockExclusive || Fcb->Oplock == RxOplockBatch) {
            Fcb->Oplock = RxOplockLevel2;
        }
        granted = Fcb->Oplock;
    } else {
        granted = Fcb->Oplock;
    }
    KeReleaseSpinLock(&g_Rx.Lock, irql);

    return granted;
}

/* ------------------------------------------------------------------ */
/* Share access                                                      */
/* ------------------------------------------------------------------ */

/*
 * The redirector must reproduce the local share-access rules, including the
 * "ignore sharing" case that SMB needs when it re-opens a file internally.
 * GAP: the interaction with IoCheckShareAccess.
 */
static NTSTATUS
RxCheckShare(_Inout_ PRX_STATE State, _In_ PRX_FCB Fcb, _In_ ULONG DesiredAccess,
             _In_ ULONG ShareAccess, _In_ BOOLEAN IgnoreSharing)
{
    UNREFERENCED_PARAMETER(State);

    if (IgnoreSharing) {
        return STATUS_SUCCESS;          /* IoIsFileObjectIgnoringSharing */
    }
    if (Fcb->OpenCount > 0 && (ShareAccess & FILE_SHARE_READ) == 0 &&
        (DesiredAccess & FILE_READ_DATA) != 0) {
        return STATUS_SHARING_VIOLATION;
    }
    if (Fcb->OpenCount > 0 && (ShareAccess & FILE_SHARE_WRITE) == 0 &&
        (DesiredAccess & FILE_WRITE_DATA) != 0) {
        return STATUS_SHARING_VIOLATION;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Power request                                                     */
/* ------------------------------------------------------------------ */

/*
 * A long copy over the network must keep the machine awake, which is what the
 * power request is for.
 * GAP: when the request is set and cleared.
 */
static NTSTATUS
RxHoldPower(_Inout_ PRX_STATE State, _In_ BOOLEAN Hold)
{
    UNREFERENCED_PARAMETER(State);
    UNREFERENCED_PARAMETER(Hold);
    /* GAP: PoCreatePowerRequest / PoSetPowerRequest / PoClearPowerRequest. */
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Caller capability                                                 */
/* ------------------------------------------------------------------ */

/*
 * AllowLowIntegrityNetworkAccess defaults off: a low-integrity (sandboxed)
 * process is not allowed onto the network unless policy says so.
 * GAP: which capability is checked.
 */
static BOOLEAN
RxCallerMayUseNetwork(_Inout_ PRX_STATE State, _In_ PVOID Token)
{
    if (State->AllowLowIntegrity) {
        return TRUE;
    }
    if (Token == NULL) {
        return TRUE;                    /* kernel caller */
    }
    /* GAP: RtlCheckTokenCapability against the network capability. */
    (VOID)RtlCheckTokenCapability;
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* vSMB shared memory                                                */
/* ------------------------------------------------------------------ */

/*
 * vSMB moves SMB data over a shared-memory section rather than the network
 * stack, which is how a container talks to its host. The channel name is in the
 * string table.
 * GAP: the shared-memory protocol.
 */
static NTSTATUS
RxAttachVsmb(_Inout_ PRX_STATE State)
{
    RtlInitUnicodeString(&State->VsmbSharedMemory, (PWSTR)g_VsmbSharedMemory);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* FCB lifecycle                                                     */
/* ------------------------------------------------------------------ */

/*
 * When the last handle goes away the FCB is not freed immediately - it is
 * ORPHANED and reclaimed later, which is exactly what the
 * "Orphaning: Fcb %1 SrvOpen %2 Fobx %3" log line reports.
 * GAP: the orphaning delay and the reclaim path.
 */
static VOID
RxOrphanFcb(_Inout_ PRX_STATE State, _Inout_ PRX_FCB Fcb)
{
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (Fcb->HandleCount == 0) {
        if (!Fcb->Orphaned) {
            Fcb->Orphaned = TRUE;
            Fcb->ReferenceCount++;
        }
    }
    KeReleaseSpinLock(&State->Lock, irql);
}

static PRX_FCB
RxCreateFcb(_Inout_ PRX_STATE State, _In_ PCUNICODE_STRING Name)
{
    PRX_FCB fcb;
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->FcbCount >= RX_MAX_FCBS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return NULL;
    }
    fcb = (PRX_FCB)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*fcb), RX_POOL_TAG);
    if (fcb != NULL) {
        RtlZeroMemory(fcb, sizeof(*fcb));
        fcb->Name = *Name;
        fcb->Oplock = RxOplockNone;
        State->Fcbs[State->FcbCount++] = fcb;
    }
    KeReleaseSpinLock(&State->Lock, irql);
    return fcb;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
RxCreate(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PRX_STATE state = (PRX_STATE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    PRX_FCB fcb;
    NTSTATUS status = STATUS_SUCCESS;

    if (stack->FileObject == NULL) {
        status = STATUS_UNSUCCESSFUL;
    } else {
        fcb = RxCreateFcb(state, &stack->FileObject->FileName);
        if (fcb == NULL) {
            status = STATUS_INSUFFICIENT_RESOURCES;
        } else {
            fcb->OpenCount++;
            fcb->HandleCount++;
            (VOID)RxCheckShare(state, fcb, stack->Parameters.Create.SecurityContext ?
                               stack->Parameters.Create.SecurityContext->DesiredAccess : 0,
                               stack->Parameters.Create.ShareAccess, FALSE);
        }
    }

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI
RxPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Rx, sizeof(g_Rx));
    KeInitializeSpinLock(&g_Rx.Lock);
    ExInitializeRundownProtection(&g_Rx.Rundown);
    g_Rx.AsyncPrefixClaimThreshold = 32;
    g_Rx.DisableByteRangeOnReadOnly = FALSE;
    g_Rx.AllowLowIntegrity = FALSE;

    status = IoCreateDevice(DriverObject, sizeof(RX_STATE), NULL,
                            FILE_DEVICE_NETWORK_FILE_SYSTEM, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Rx.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Rx;

    (VOID)RxAttachVsmb(&g_Rx);
    (VOID)RxHoldPower(&g_Rx, FALSE);

    (VOID)&RxBreakOplock;
    (VOID)&RxCallerMayUseNetwork;
    (VOID)&RxOrphanFcb;
    (VOID)g_LanmanWorkstationKey;
    (VOID)g_DeviceMup;
    (VOID)g_DeviceFsWrap;
    (VOID)g_ValueAsyncClaim;
    (VOID)g_ValueDisableByteRange;
    (VOID)g_ValueLowIntegrity;
    (VOID)g_ValueLinkedConnections;
    (VOID)FsRtlRegisterUncProviderEx2;
    (VOID)PoCreatePowerRequest;
    /* SeGetLinkedToken (restricted-token walk) is imported by the original but
     * not declared here; the capability check above is the shape it drives. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = RxCreate;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = RxPassThrough;
    return STATUS_SUCCESS;
}