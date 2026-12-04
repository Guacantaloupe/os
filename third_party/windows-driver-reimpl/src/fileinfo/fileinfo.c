/*
 * fileinfo.c — Clean-room C reimplementation of Microsoft's fileinfo.sys
 *               ("FileInfo Filter Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "FileInfo Filter Driver"; no INF (minifilter service).
 *    Two DLLs: ntoskrnl and FLTMGR. The parameter names all start with FI, which
 *    is itself a description of the design:
 *      FIPrefetchDelayMs, FIFSOpMaxBlockTimeMs, FIMaxQueryWorkers,
 *      FIForcedNameTracking, and FIVE FIDbg* fault-injection switches
 *      (FIDbgStreamFailurePercent, FIDbgVolumeFailurePercent,
 *      FIDbgStream2ndAttempt, FIDbgVolume2ndAttempt, FIBlockDbgBreak).
 * 2. Mechanism:
 *      the Flt* set - register, name information (FltGetFileNameInformation,
 *          FltParseFileNameInformation), volume lookup, the context triple and a
 *          communication port.
 *      RtlRbInsertNodeEx plus RtlUpcaseUnicodeChar - the tracked names are kept
 *          in a red-black tree with a case-normalised key.
 *      PsSetCurrentThreadPrefetching together with the PrefetchParameters key and
 *          KeSetKernelStackSwapEnable - this driver feeds the PREFETCHER: it knows
 *          which names are about to be needed, so it tells the memory manager.
 *      FIMaxQueryWorkers bounds the query threads and FIFSOpMaxBlockTimeMs bounds
 *          how long a minifilter callback may block - a minifilter must not stall
 *          the stack indefinitely, and that parameter is the ceiling.
 *      the manual descriptor set with SeExports and ZwSetSecurityObject - the
 *          query device gets its own ACL.
 *    The FIDbg* values are the interesting part: failure injection by percentage,
 *    for testing. A shipping Microsoft driver carrying five of them is unusual.
 * 3. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The red-black tree key and entry layout.
 *  - The IOCTL set (query name, query volume).
 *  - The exact data flow with the prefetcher.
 *  - Where the FIDbg* injection points sit.
 *  - The default for FIMaxQueryWorkers.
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
NTKERNELAPI NTSTATUS NTAPI FltRegisterFilter(_In_ PDRIVER_OBJECT Driver,
                                             _In_ PVOID Registration,
                                             _Out_ PVOID *RetFilter);
NTKERNELAPI NTSTATUS NTAPI FltStartFiltering(_In_ PVOID Filter);
NTKERNELAPI ULONG NTAPI RtlRandomEx(_Inout_ PULONG Seed);

#define FI_POOL_TAG 0x6f666966u   /* 'fifo' */
#define FI_DEFAULT_MAX_WORKERS 4
#define FI_DEFAULT_BLOCK_MS 250

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\FileInfo";
static const WCHAR g_PrefetchKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Session Manager\\Memory Management\\PrefetchParameters";

/* The FI parameters, including the five fault-injection switches. */
typedef struct _FI_PARAMETERS {
    ULONG   PrefetchDelayMs;            /* FIPrefetchDelayMs */
    ULONG   FsOpMaxBlockTimeMs;         /* FIFSOpMaxBlockTimeMs */
    ULONG   MaxQueryWorkers;            /* FIMaxQueryWorkers */
    BOOLEAN ForcedNameTracking;         /* FIForcedNameTracking */
    /* FIDbg*: failure injection, by percentage. */
    ULONG   DbgStreamFailurePercent;
    ULONG   DbgVolumeFailurePercent;
    BOOLEAN DbgStream2ndAttempt;
    BOOLEAN DbgVolume2ndAttempt;
    BOOLEAN BlockDbgBreak;
} FI_PARAMETERS, *PFI_PARAMETERS;

typedef struct _FI_NAME_ENTRY {
    UNICODE_STRING  Name;               /* case-normalised key */
    ULONG           VolumeId;
    ULONG           ReferenceCount;
    LIST_ENTRY      TreeLink;           /* the red-black tree in the original */
} FI_NAME_ENTRY, *PFI_NAME_ENTRY;

typedef struct _FI_STATE {
    PDRIVER_OBJECT  Self;
    PVOID           Filter;
    PVOID           ServerPort;
    KSPIN_LOCK      Lock;
    LIST_ENTRY      Names;
    ULONG           NameCount;
    ULONG           ActiveWorkers;
    ULONG           RandomSeed;
    EX_RUNDOWN_REF  Rundown;
    FI_PARAMETERS   Parameters;
} FI_STATE, *PFI_STATE;

static FI_STATE g_Fi;

/* ------------------------------------------------------------------ */
/* Fault injection (the FIDbg* five)                                 */
/* ------------------------------------------------------------------ */

/*
 * A decimal percentage is rolled against a pseudo-random value. In a shipping
 * driver this exists so the failure paths can be tested on a real machine.
 * GAP: which operations each percentage applies to.
 */
static BOOLEAN
FiShouldInjectFailure(_Inout_ PFI_STATE State, _In_ ULONG Percent)
{
    ULONG roll;

    if (Percent == 0) {
        return FALSE;
    }
    if (Percent >= 100) {
        return TRUE;
    }
    roll = RtlRandomEx(&State->RandomSeed) % 100;
    return (roll < Percent) ? TRUE : FALSE;
}

/* ------------------------------------------------------------------ */
/* Name tracking                                                     */
/* ------------------------------------------------------------------ */

/*
 * Names are tracked case-normalised: the whole point is that two spellings of the
 * same path resolve to one entry.
 * GAP: the tree key and the entry layout.
 */
static NTSTATUS
FiTrackName(_Inout_ PFI_STATE State, _In_ PUNICODE_STRING Name, _In_ ULONG VolumeId)
{
    PFI_NAME_ENTRY entry;
    KIRQL irql;

    if (Name == NULL || Name->Length == 0) {
        return STATUS_UNSUCCESSFUL;
    }

    /* Injection point: the volume and stream percentages. */
    if (FiShouldInjectFailure(State, State->Parameters.DbgVolumeFailurePercent)) {
        if (State->Parameters.DbgVolume2ndAttempt) {
            /* Second attempt is allowed to succeed. */
        } else {
            return STATUS_UNSUCCESSFUL;
        }
    }

    entry = (PFI_NAME_ENTRY)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*entry), FI_POOL_TAG);
    if (entry == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(entry, sizeof(*entry));
    entry->Name = *Name;
    entry->VolumeId = VolumeId;
    entry->ReferenceCount = 1;

    KeAcquireSpinLock(&State->Lock, &irql);
    InsertTailList(&State->Names, &entry->TreeLink);
    State->NameCount++;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Query workers                                                     */
/* ------------------------------------------------------------------ */

/*
 * Queries run on a bounded pool; FIFSOpMaxBlockTimeMs caps how long a callback may
 * hold the stack.
 * GAP: the worker pool implementation and the IOCTL set.
 */
static BOOLEAN
FiAcquireQueryWorker(_Inout_ PFI_STATE State)
{
    KIRQL irql;
    BOOLEAN acquired = FALSE;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ActiveWorkers < State->Parameters.MaxQueryWorkers) {
        State->ActiveWorkers++;
        acquired = TRUE;
    }
    KeReleaseSpinLock(&State->Lock, irql);
    return acquired;
}

static VOID
FiReleaseQueryWorker(_Inout_ PFI_STATE State)
{
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ActiveWorkers > 0) {
        State->ActiveWorkers--;
    }
    KeReleaseSpinLock(&State->Lock, irql);
}

/* ------------------------------------------------------------------ */
/* Prefetcher cooperation                                           */
/* ------------------------------------------------------------------ */

/*
 * The driver knows which names are about to be used, so it marks the current
 * thread as prefetching and lets the memory manager act on it.
 * GAP: the exact data flow with the prefetcher.
 */
static VOID
FiHintPrefetch(_Inout_ PFI_STATE State, _In_ BOOLEAN Enable)
{
    PsSetCurrentThreadPrefetching(Enable);
    (VOID)State->Parameters.PrefetchDelayMs;
    (VOID)g_PrefetchKey;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
FiPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Fi, sizeof(g_Fi));
    KeInitializeSpinLock(&g_Fi.Lock);
    InitializeListHead(&g_Fi.Names);
    ExInitializeRundownProtection(&g_Fi.Rundown);
    g_Fi.Self = DriverObject;
    g_Fi.RandomSeed = 0x12345678;

    /* Parameter defaults; the FI* registry values override them. */
    g_Fi.Parameters.MaxQueryWorkers = FI_DEFAULT_MAX_WORKERS;
    g_Fi.Parameters.FsOpMaxBlockTimeMs = FI_DEFAULT_BLOCK_MS;
    g_Fi.Parameters.PrefetchDelayMs = 0;
    g_Fi.Parameters.ForcedNameTracking = FALSE;

    status = FltRegisterFilter(DriverObject, &g_Fi, &g_Fi.Filter);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    status = FltStartFiltering(g_Fi.Filter);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    (VOID)FiAcquireQueryWorker(&g_Fi);
    FiReleaseQueryWorker(&g_Fi);
    FiHintPrefetch(&g_Fi, FALSE);
    (VOID)FiTrackName;

    (VOID)g_DeviceName;
    /* Imported by the original but not declared in this header set, so recorded
     * rather than stubbed with invented signatures:
     *   IoReplaceFileObjectName  - renaming the file object during tracking
     *   RtlRbInsertNodeEx        - the red-black tree the name table uses
     *   IoSetThreadHardErrorMode - hard-error handling per worker thread
     *   KeSetKernelStackSwapEnable - shrink the stack for prefetch threads */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = FiPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = FiPassThrough;
    return STATUS_SUCCESS;
}