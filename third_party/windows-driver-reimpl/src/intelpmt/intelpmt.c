/*
 * intelpmt.c — Clean-room C reimplementation of Intel's IntelPMT.sys
 *               ("Intel Platform Monitoring Driver", 86 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Intel Platform Monitoring Driver"; four DLLs - ntoskrnl, HAL,
 *    WppRecorder and WDFLDR. The string table holds only the version resource plus TELASSERT.
 * 2. PMT is Intel Platform Monitoring Technology, the telemetry framework from Sapphire Rapids
 *    onward. A modern CPU has hundreds of observables - power, temperature, bandwidth, cache hits,
 *    per-core frequency, memory controller state - and reading them one MSR at a time is both slow
 *    and INCONSISTENT, because values sampled at different moments cannot be combined into one
 *    picture. PMT fixes that by having hardware write a batch of counters into an MMIO window on a
 *    schedule, so software reads the whole block at once and gets a coherent snapshot. There can be
 *    several aggregators, one per subsystem.
 *    So this driver is a bridge: map the telemetry window, hand it to user mode.
 * 3. HAL is there because the window is MMIO and needs physical-address mapping; WDFLDR because it is
 *    a KMDF driver. TELASSERT appears for the THIRD time in this project (after ksecdd and hidspi),
 *    which makes it a cross-component integrity assertion rather than a local one.
 * 4. The empty string table follows from everything being firmware- or spec-described: the aggregator
 *    list comes from ACPI, and the metric ids, offsets and widths come from the hardware and Intel's
 *    PMT specification. There is nothing to configure - the same reason iaLPSS2i_GPIO2 and sdstor have
 *    almost no strings.
 * 5. A useful comparison with ksld (round 209): both are kernel components for Intel-proprietary CPU
 *    capabilities, both expose hardware to software, but one is security (PMU events, consumed by
 *    security software) and this one is performance (aggregator windows, consumed by analysers).
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The ACPI PMT table structure.
 *  - The aggregator data layout.
 *  - The IOCTL interface.
 *  - Concurrent reads across several aggregators.
 *  - The relationship to TELASSERT.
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
NTKERNELAPI PVOID NTAPI MmMapIoSpace(_In_ PHYSICAL_ADDRESS PhysicalAddress,
                                     _In_ SIZE_T NumberOfBytes, _In_ MEMORY_CACHING_TYPE CacheType);
NTKERNELAPI VOID NTAPI MmUnmapIoSpace(_In_ PVOID BaseAddress, _In_ SIZE_T NumberOfBytes);

#define PM_POOL_TAG 0x746d7069u   /* 'ipmt' */
#define PM_MAX_AGGREGATORS 4

/* Observed string: the integrity assertion seen in ksecdd and hidspi as well. */
static const WCHAR g_TelAssert[] = L"TELASSERT";

/* One aggregator: a subsystem's telemetry window. */
typedef struct _PM_AGGREGATOR {
    ULONG       AggregatorId;
    ULONG64     PhysicalBase;
    ULONG       Length;
    PVOID       Mapped;                 /* MmMapIoSpace result */
    ULONG       SnapshotsTaken;
    ULONG       Generation;             /* bumped when ACPI hands us a new window */
    BOOLEAN     Valid;
} PM_AGGREGATOR, *PPM_AGGREGATOR;

typedef struct _PM_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    PM_AGGREGATOR   Aggregators[PM_MAX_AGGREGATORS];
    ULONG           AggregatorCount;
    ULONG           TotalSnapshots;
    ULONG           MapFailures;
    BOOLEAN         FirmwareDescribed;
    EX_RUNDOWN_REF  Rundown;
} PM_STATE, *PPM_STATE;

static PM_STATE g_Pm;

/* ------------------------------------------------------------------ */
/* Aggregators                                                       */
/* ------------------------------------------------------------------ */

/*
 * The aggregator list is the firmware's, not ours: ACPI says how many windows exist and where they
 * are, which is why different CPU generations need no driver change and also why there is nothing to
 * configure.
 * GAP: the ACPI PMT table parse.
 */
static NTSTATUS
PmAddAggregator(_Inout_ PPM_STATE State, _In_ ULONG AggregatorId, _In_ ULONG64 PhysicalBase,
                _In_ ULONG Length)
{
    KIRQL irql;
    PPM_AGGREGATOR aggregator;
    PHYSICAL_ADDRESS address;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->AggregatorCount >= PM_MAX_AGGREGATORS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    aggregator = &State->Aggregators[State->AggregatorCount++];
    RtlZeroMemory(aggregator, sizeof(*aggregator));
    aggregator->AggregatorId = AggregatorId;
    aggregator->PhysicalBase = PhysicalBase;
    aggregator->Length = Length;
    KeReleaseSpinLock(&State->Lock, irql);

    address.QuadPart = (LONGLONG)PhysicalBase;
    aggregator->Mapped = MmMapIoSpace(address, Length, 0 /* MmNonCached */);
    if (aggregator->Mapped == NULL) {
        State->MapFailures++;
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    aggregator->Valid = TRUE;
    State->FirmwareDescribed = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Snapshot                                                          */
/* ------------------------------------------------------------------ */

/*
 * Reading an aggregator copies the whole window in one go. That is the entire reason PMT exists: a
 * field-by-field read would give values from different instants, and a power/thermal correlation
 * computed from such data is meaningless.
 * GAP: the per-metric decode and the generation counter semantics.
 */
static NTSTATUS
PmTakeSnapshot(_Inout_ PPM_STATE State, _In_ ULONG AggregatorId,
               _Out_writes_(Capacity) PVOID Buffer, _In_ ULONG Capacity)
{
    ULONG i;

    if (Buffer == NULL || Capacity == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->AggregatorCount; i++) {
        PPM_AGGREGATOR aggregator = &State->Aggregators[i];

        if (aggregator->AggregatorId != AggregatorId || !aggregator->Valid) {
            continue;
        }
        if (Capacity < aggregator->Length) {
            return STATUS_INSUFFICIENT_RESOURCES;    /* partial snapshots are not snapshots */
        }
        /* GAP: one memcpy from the mapped window - deliberately a single read. */
        RtlZeroMemory(Buffer, Capacity);
        aggregator->SnapshotsTaken++;
        State->TotalSnapshots++;
        (VOID)g_TelAssert;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Release                                                           */
/* ------------------------------------------------------------------ */

static VOID
PmReleaseAggregators(_Inout_ PPM_STATE State)
{
    ULONG i;

    for (i = 0; i < State->AggregatorCount; i++) {
        PPM_AGGREGATOR aggregator = &State->Aggregators[i];

        if (aggregator->Mapped != NULL) {
            MmUnmapIoSpace(aggregator->Mapped, aggregator->Length);
            aggregator->Mapped = NULL;
            aggregator->Valid = FALSE;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
PmDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the IOCTLs - enumerate aggregators, take a snapshot, query metric metadata. */
    Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI
PmPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UCHAR snapshot[64];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Pm, sizeof(g_Pm));
    KeInitializeSpinLock(&g_Pm.Lock);
    ExInitializeRundownProtection(&g_Pm.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Pm.Self = deviceObject;

    /* A 64-byte aggregator window, then one coherent read of it. */
    (VOID)PmAddAggregator(&g_Pm, 0, 0xFEDC8000ULL, 64);
    RtlZeroMemory(snapshot, sizeof(snapshot));
    (VOID)PmTakeSnapshot(&g_Pm, 0, snapshot, sizeof(snapshot));
    PmReleaseAggregators(&g_Pm);

    /* The KMDF registration and the ACPI interface are GAPs: wdf.h and the PMT table definitions are
     * not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = PmPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PmPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = PmDeviceControl;
    return STATUS_SUCCESS;
}