/*
 * rdyboost.c — Clean-room C reimplementation of Microsoft's rdyboost.sys
 *             ("ReadyBoost Driver", 327 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "ReadyBoost Driver"; three DLLs - ntoskrnl, HAL and ksecdd. Strings include ReadyBootVolumeUniqueId, MemoryConstrainedMode, BootPlan and the
 *    two kernel memory-pressure objects.
 * 2. ReadyBoost arrived with Vista in 2006 to use a USB flash drive as a cache for a small-memory machine, because flash random reads were several times faster than a
 *    5400-rpm disk. In 2024 it means nothing, because the system disk IS flash - the prerequisite, not merely the solution, has gone away. A sixth shape of retirement
 *    in this project, and subtly different from tunnel's: there the problem got solved better, here the environment that made the problem exist has ceased.
 * 3. Note ReadyBoot - no 's' - in the string ReadyBootVolumeUniqueId. That is a DIFFERENT feature: recording each boot's I/O pattern into a boot plan and pre-reading
 *    it next time. So this driver carries two features whose lifetimes differ: ReadyBoost needs external hardware and is obsolete, ReadyBoot is pure software and still
 *    useful. That is why the driver survives at all - half of it is dead and half is not, which makes it the cleanest case here of a driver outliving one of its own
 *    functions.
 * 4. LowMemoryCondition and HighCommitCondition are named kernel events, the first appearance of the \KernelObjects\ namespace in this project - a way for a driver to
 *    subscribe to system-wide state. ReadyBoost listens because a cache is only worth having when memory is short, so MemoryConstrainedMode gates the whole feature.
 *    Enabled on demand, like storqosflt escalating only suspicious flows.
 * 5. PendingIoNumThreshold exists because flash has finite write endurance, so ReadyBoost is a READ-ONLY cache and writes go straight to disk. Three reasons stack up:
 *    write wear, write-cache coherence, and the fact that ReadyBoost's value was in random reads all along. The coherence reason is the decisive one - a write cache
 *    would have to reconcile cached new data against stale on-disk data, which is exactly the problem csc and spaceport wrestle with.
 * 6. So read-only is a design choice that buys correctness by giving up function: the same instinct as udfs refusing atomic rename and P9Rdr refusing delayed delete.
 *    Not doing something is better than doing it wrong.
 * 7. The cache hierarchy here now has six layers, from CPU caches through the Cache Manager, this flash cache, csc's network cache, cldflt's cloud placeholders and
 *    AppvStrm's on-demand packages. And their retirement order follows the same rule: the closer to the hardware, the sooner new technology displaces it - ReadyBoost
 *    died first because SSDs removed its premise.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The cache mapping format.
 *  - The BootPlan structure.
 *  - The compression algorithm.
 *  - The memory manager interface.
 *  - What ksecdd is used for here.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_NOT_FOUND
#define STATUS_NOT_FOUND ((NTSTATUS)0xC0000225L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define RB_POOL_TAG 0x6f627264u   /* 'drbo' */
#define RB_MAX_ENTRIES 8
#define RB_MAX_PLAN 4

/* Observed strings. */
static const WCHAR g_ParametersKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\RdyBoost\\Parameters";
static const WCHAR g_ValueBootVolumeId[] = L"ReadyBootVolumeUniqueId";
static const WCHAR g_ValueMemoryConstrained[] = L"MemoryConstrainedMode";
static const WCHAR g_ValueBootPlan[] = L"BootPlan";
static const WCHAR g_ValuePendIoThreshold[] = L"PendIoNumThreshold";
static const WCHAR g_ValueDisableCompression[] = L"DisableCompression";
static const WCHAR g_ValueConfigFlags[] = L"ConfigFlags";
static const WCHAR g_LowMemoryObject[] = L"\\KernelObjects\\LowMemoryCondition";
static const WCHAR g_HighCommitObject[] = L"\\KernelObjects\\HighCommitCondition";
static const WCHAR g_UnknownDevice[] = L"\\Device\\Unknown";
static const WCHAR g_Sddl[] = L"D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GR;;;WD)";

/* A cache block: a flash location standing in for a disk location. Read-only. */
typedef struct _RB_ENTRY {
    ULONG       EntryId;
    ULONG64     DiskOffset;
    ULONG64     FlashOffset;
    ULONG       Hits;
    ULONG       BytesSaved;         /* bytes not read from the slow disk */
    BOOLEAN     Compressed;
    BOOLEAN     Valid;
} RB_ENTRY, *PRB_ENTRY;

/* The boot plan: last boot's I/O order, replayed early next time. */
typedef struct _RB_PLAN_STEP {
    ULONG       StepId;
    ULONG64     Offset;
    ULONG       Length;
    BOOLEAN     Replayed;
} RB_PLAN_STEP, *PRB_PLAN_STEP;

typedef struct _RB_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    RB_ENTRY        Entries[RB_MAX_ENTRIES];
    ULONG           EntryCount;
    RB_PLAN_STEP    Plan[RB_MAX_PLAN];
    ULONG           PlanLength;
    ULONG           CacheHits;
    ULONG           CacheMisses;
    ULONG           WriteRefusals;      /* a read-only cache cannot take writes */
    ULONG           PendIoCount;
    ULONG           PendIoThreshold;
    ULONG           BootPlansRecorded;
    BOOLEAN         MemoryConstrained;  /* the gate: no cache when memory is plentiful */
    BOOLEAN         CompressionEnabled;
    BOOLEAN         BoostActive;        /* ReadyBoost: needs external flash */
    BOOLEAN         BootActive;         /* ReadyBoot: pure software, still useful */
    EX_RUNDOWN_REF  Rundown;
} RB_STATE, *PRB_STATE;

static RB_STATE g_Rb;

/* ------------------------------------------------------------------ */
/* Memory pressure                                                   */
/* ------------------------------------------------------------------ */

/*
 * The cache is only worth having when memory is short, so the whole feature is gated on the kernel's own memory-pressure events. A cache that runs with memory to
 * spare just consumes a flash drive for nothing.
 */
static VOID
RbOnMemoryPressure(_Inout_ PRB_STATE State, _In_ BOOLEAN LowMemory)
{
    State->MemoryConstrained = LowMemory;

    if (LowMemory) {
        /* ReadyBoost becomes worth running. */
        State->BoostActive = TRUE;
        (VOID)g_LowMemoryObject;
        (VOID)g_HighCommitObject;
        (VOID)g_ValueMemoryConstrained;
    } else {
        /* Plenty of memory: quietly stop, as it was never needed. */
        State->BoostActive = FALSE;
    }
}

/* ------------------------------------------------------------------ */
/* Cache                                                             */
/* ------------------------------------------------------------------ */

/*
 * Read-only by design. A write cache would have to reconcile cached new data against stale data on disk - the problem csc and spaceport spend whole state machines on -
 * and ReadyBoost's value was always in random reads, so refusing writes buys correctness for nothing lost.
 * GAP: the flash mapping and the compression codec.
 */
static NTSTATUS
RbRead(_Inout_ PRB_STATE State, _In_ ULONG64 DiskOffset, _In_ ULONG Length, _Out_ PBOOLEAN FromCache)
{
    ULONG i;

    *FromCache = FALSE;

    if (!State->BoostActive) {
        /* Memory is fine: serve from disk and do not pretend otherwise. */
        State->CacheMisses++;
        return STATUS_UNSUCCESSFUL;
    }
    if (State->PendIoCount >= State->PendIoThreshold) {
        /* Too many outstanding reads: bypass the cache rather than queue behind them. */
        State->CacheMisses++;
        (VOID)g_ValuePendIoThreshold;
        return STATUS_UNSUCCESSFUL;
    }

    for (i = 0; i < State->EntryCount; i++) {
        PRB_ENTRY entry = &State->Entries[i];

        if (!entry->Valid || entry->DiskOffset != DiskOffset) {
            continue;
        }
        entry->Hits++;
        entry->BytesSaved += Length;
        State->CacheHits++;
        *FromCache = TRUE;
        (VOID)g_Sddl;
        (VOID)g_UnknownDevice;
        return STATUS_SUCCESS;
    }

    State->CacheMisses++;
    return STATUS_NOT_FOUND;
}

/*
 * The refusal is deliberate and counted: this cache never accepts a write, which is what keeps it from needing a coherence protocol.
 */
static NTSTATUS
RbWrite(_Inout_ PRB_STATE State, _In_ ULONG64 DiskOffset, _In_ ULONG Length)
{
    State->WriteRefusals++;
    (VOID)DiskOffset;
    (VOID)Length;
    return STATUS_UNSUCCESSFUL;
}

static NTSTATUS
RbAddEntry(_Inout_ PRB_STATE State, _In_ ULONG64 DiskOffset, _In_ ULONG64 FlashOffset,
           _In_ BOOLEAN Compressed, _Out_ PULONG EntryId)
{
    KIRQL irql;
    PRB_ENTRY entry;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->EntryCount >= RB_MAX_ENTRIES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    entry = &State->Entries[State->EntryCount++];
    RtlZeroMemory(entry, sizeof(*entry));
    entry->EntryId = State->EntryCount;
    entry->DiskOffset = DiskOffset;
    entry->FlashOffset = FlashOffset;
    entry->Compressed = Compressed && State->CompressionEnabled;
    entry->Valid = TRUE;
    *EntryId = entry->EntryId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ParametersKey;
    (VOID)g_ValueConfigFlags;
    (VOID)g_ValueDisableCompression;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Boot plan                                                         */
/* ------------------------------------------------------------------ */

/*
 * ReadyBoot - no 's' - is a different feature in the same binary: record the order in which blocks were read during boot, then read them in that order next time. No
 * external hardware required, which is why it outlives ReadyBoost.
 */
static NTSTATUS
RbRecordBootPlan(_Inout_ PRB_STATE State, _In_ ULONG Steps, _Out_ PULONG Recorded)
{
    ULONG i;

    if (Steps > RB_MAX_PLAN) {
        Steps = RB_MAX_PLAN;
    }
    for (i = 0; i < Steps; i++) {
        State->Plan[i].StepId = i;
        State->Plan[i].Offset = (ULONG64)i * 65536;
        State->Plan[i].Length = 65536;
        State->Plan[i].Replayed = FALSE;
    }
    State->PlanLength = Steps;
    State->BootPlansRecorded++;
    *Recorded = Steps;
    (VOID)g_ValueBootPlan;
    (VOID)g_ValueBootVolumeId;
    return STATUS_SUCCESS;
}

static NTSTATUS
RbReplayBootPlan(_Inout_ PRB_STATE State, _In_ ULONG Step)
{
    if (Step >= State->PlanLength) {
        return STATUS_INVALID_PARAMETER;
    }
    /* Replaying an old plan only helps if the boot still looks the same. */
    State->Plan[Step].Replayed = TRUE;
    State->BootActive = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
RbPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG entryId = 0;
    ULONG recorded = 0;
    BOOLEAN fromCache = FALSE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Rb, sizeof(g_Rb));
    KeInitializeSpinLock(&g_Rb.Lock);
    ExInitializeRundownProtection(&g_Rb.Rundown);
    g_Rb.PendIoThreshold = 32;
    g_Rb.CompressionEnabled = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Rb.Self = deviceObject;

    /* Memory pressure turns ReadyBoost on, a block is cached, a read hits, a write is refused, and the boot plan records and replays. */
    RbOnMemoryPressure(&g_Rb, TRUE);
    (VOID)RbAddEntry(&g_Rb, 0x10000, 0x4000, TRUE, &entryId);
    (VOID)RbRead(&g_Rb, 0x10000, 4096, &fromCache);
    (VOID)RbWrite(&g_Rb, 0x20000, 4096);          /* refused: read-only cache */
    (VOID)RbRecordBootPlan(&g_Rb, 3, &recorded);
    (VOID)RbReplayBootPlan(&g_Rb, 0);

    /* The flash mapping, the compression codec and the boot-plan file format are GAPs: the ReadyBoost headers are not in this header set, so they are recorded rather
     * than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = RbPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = RbPassThrough;
    return STATUS_SUCCESS;
}