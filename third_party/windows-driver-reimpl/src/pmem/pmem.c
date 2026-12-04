/*
 * pmem.c — Clean-room C reimplementation of Microsoft's pmem.sys
 *           ("Persistent memory driver", 195 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Persistent memory driver"; three DLLs - ntoskrnl, HAL and cng. Strings include \Device\PhysicalMemory,
 *    DefaultAtomicityMode, IgnorePhysicalNvdimms, CheckBttAtStart and a family of "when to go read-only" policies.
 * 2. Persistent memory - NVDIMM-N with DRAM plus flash and a capacitor, NVDIMM-F, or Intel's 3D XPoint - keeps its contents across a
 *    power cut and is addressable with ordinary loads and stores rather than block I/O. So it sits between memory and storage, and
 *    this driver exposes it as \Device\HarddiskN so file systems can use it, at a latency close to memory.
 * 3. The read-only family is the security design and the most interesting thing here. ReadOnlyOnPersistenceLoss is the important one:
 *    if the controller reports that its backup power has failed, later writes may vanish at the next power cut while the application
 *    believes them durable. The honest response is to go read-only at once and fail the writes, rather than let them appear to
 *    succeed. Refuse service, never deceive - the same principle as cdfs refusing writes and storqosflt refusing unreachable latency
 *    targets.
 * 4. DefaultAtomicityMode exposes the other hard problem: persistent memory is atomic only in units of eight or sixteen bytes, while
 *    file systems and databases need sector-sized atomicity. BTT, the block translation table, bridges that by simulating atomic
 *    sectors with shadow writes, and CheckBttAtStart confirms its presence. Hardware atomicity smaller than software demand, the same
 *    shape as UASP's protocol-level checksums over a bus that has no acknowledgements.
 * 5. \Device\PhysicalMemory is used to map the physical range, and it is restricted in modern Windows because raw physical access is
 *    enormous. cng most likely serves namespace encryption, which persistent memory supports, and that is recorded as an inference
 *    rather than a finding.
 * 6. The deep point is that persistent memory breaks an assumption storage relied on: with a disk, a write is in a cache until it is
 *    flushed, while with persistent memory a completed write really is on the medium, which is why absence of flush cost is its
 *    greatest selling point for databases. The price is that DURABILITY becomes a monitored state rather than a constant - a disk does
 *    not need to report that its contents might evaporate, and this driver does.
 * 7. Five entirely different physical media now share one abstraction here: SCSI through storport's miniports, NVMe through nvmedisk,
 *    Apple's SSD through applessd, a fictional disk through vdrvroot, and persistent memory through this driver - all appearing as
 *    \Device\HarddiskN, with the differences expressed explicitly in policies like ReadOnlyOnPersistenceLoss.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The ACPI NFIT description.
 *  - BTT implementation.
 *  - What each atomicity mode does.
 *  - Where health comes from.
 *  - The encryption implementation.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_MEDIA_WRITE_PROTECTED
#define STATUS_MEDIA_WRITE_PROTECTED ((NTSTATUS)0xC00000A2L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define PM_POOL_TAG 0x6d656d70u   /* 'pmem' */
#define PM_MAX_REGIONS 4
#define PM_SECTOR_BYTES 512

/* Observed strings. */
static const WCHAR g_DiskFormat[] = L"\\Device\\Harddisk%d";
static const WCHAR g_PhysicalDriveFormat[] = L"\\DosDevices\\PhysicalDrive%d";
static const WCHAR g_PhysicalMemory[] = L"\\Device\\PhysicalMemory";
static const WCHAR g_ValueAtomicity[] = L"DefaultAtomicityMode";
static const WCHAR g_ValueIgnorePhysical[] = L"IgnorePhysicalNvdimms";
static const WCHAR g_ValueNeverReadOnly[] = L"NeverReadOnly";
static const WCHAR g_ValueRoPersistence[] = L"ReadOnlyOnPersistenceLoss";
static const WCHAR g_ValueRoData[] = L"ReadOnlyOnDataLoss";
static const WCHAR g_ValueRoHealth[] = L"ReadOnlyOnHealthCheckFailure";
static const WCHAR g_ValueCheckBtt[] = L"CheckBttAtStart";
static const WCHAR g_ValueZeroFirst[] = L"ZeroFirstSectors";

/* How atomic a write is, which is the central trade for a persistent medium. */
typedef enum _PM_ATOMICITY {
    PmAtomicityNone = 0,            /* fastest, and a torn write can corrupt */
    PmAtomicitySector,              /* BTT simulates atomic sectors */
    PmAtomicityMemory               /* only the 8-byte hardware guarantee */
} PM_ATOMICITY;

/* Why a region might have become read-only. */
typedef enum _PM_RO_REASON {
    PmWritable = 0,
    PmRoPersistenceLoss,            /* backup power gone: later writes may evaporate */
    PmRoDataLoss,
    PmRoHealthCheck
} PM_RO_REASON;

typedef struct _PM_REGION {
    ULONG           RegionIndex;
    ULONG64         PhysicalBase;
    ULONG64         LengthBytes;
    PM_ATOMICITY    Atomicity;
    PM_RO_REASON    ReadOnlyReason;
    ULONG64         Writes;
    ULONG64         RejectedWrites;
    ULONG           PersistenceLossEvents;
    ULONG           HealthCheckFailures;
    BOOLEAN         BttEnabled;
    BOOLEAN         NamespaceEncrypted;
} PM_REGION, *PPM_REGION;

typedef struct _PM_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    PM_REGION       Regions[PM_MAX_REGIONS];
    ULONG           RegionCount;
    PM_ATOMICITY    DefaultAtomicity;
    BOOLEAN         NeverReadOnly;
    BOOLEAN         CheckBttAtStart;
    BOOLEAN         ZeroFirstSectors;
    EX_RUNDOWN_REF  Rundown;
} PM_STATE, *PPM_STATE;

static PM_STATE g_Pm;

/* ------------------------------------------------------------------ */
/* Regions                                                           */
/* ------------------------------------------------------------------ */

/*
 * A region is described by ACPI's NFIT, which says where the persistent memory lives and how big it is. It is then mapped through
 * \Device\PhysicalMemory - an interface restricted precisely because raw physical access is such a capability.
 * GAP: the NFIT parse and the Section object creation.
 */
static NTSTATUS
PmAddRegion(_Inout_ PPM_STATE State, _In_ ULONG64 PhysicalBase, _In_ ULONG64 LengthBytes,
            _In_ PM_ATOMICITY Atomicity, _Out_ PULONG RegionIndex)
{
    KIRQL irql;
    PPM_REGION region;

    if (LengthBytes == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->RegionCount >= PM_MAX_REGIONS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    region = &State->Regions[State->RegionCount++];
    RtlZeroMemory(region, sizeof(*region));
    region->RegionIndex = State->RegionCount;
    region->PhysicalBase = PhysicalBase;
    region->LengthBytes = LengthBytes;
    region->Atomicity = Atomicity;
    region->ReadOnlyReason = PmWritable;
    /* BTT is what turns 8-byte hardware atomicity into atomic sectors. */
    region->BttEnabled = (Atomicity == PmAtomicitySector) ? TRUE : FALSE;
    KeReleaseSpinLock(&State->Lock, irql);

    *RegionIndex = region->RegionIndex;
    (VOID)g_DiskFormat;
    (VOID)g_PhysicalDriveFormat;
    (VOID)g_PhysicalMemory;
    (VOID)g_ValueAtomicity;
    (VOID)g_ValueIgnorePhysical;
    (VOID)g_ValueZeroFirst;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Read-only policy                                                  */
/* ------------------------------------------------------------------ */

/*
 * These three transitions are the driver's most important behaviour. Losing persistence means later writes may not survive a power cut
 * even though the application thinks they did, so the medium goes read-only and the writes FAIL. A medium that lies about durability
 * is worse than one that refuses, because the application cannot tell.
 * GAP: how the controller reports persistence loss and how health checks are performed.
 */
static NTSTATUS
PmEnterReadOnly(_Inout_ PPM_STATE State, _In_ ULONG RegionIndex, _In_ PM_RO_REASON Reason)
{
    ULONG i;

    if (State->NeverReadOnly) {
        return STATUS_UNSUCCESSFUL;         /* configured to ignore the warning: dangerous, and allowed */
    }

    for (i = 0; i < State->RegionCount; i++) {
        PPM_REGION region = &State->Regions[i];

        if (region->RegionIndex != RegionIndex) {
            continue;
        }
        region->ReadOnlyReason = Reason;

        switch (Reason) {
        case PmRoPersistenceLoss:
            region->PersistenceLossEvents++;
            (VOID)g_ValueRoPersistence;
            break;
        case PmRoDataLoss:
            (VOID)g_ValueRoData;
            break;
        case PmRoHealthCheck:
            region->HealthCheckFailures++;
            (VOID)g_ValueRoHealth;
            break;
        case PmWritable:
        default:
            return STATUS_INVALID_PARAMETER;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* I/O                                                               */
/* ------------------------------------------------------------------ */

/*
 * A write to a region that has lost persistence is refused. Note that the caller sees a real error - a write that appeared to succeed
 * and then vanished would be far worse than an honest failure.
 */
static NTSTATUS
PmWrite(_Inout_ PPM_STATE State, _In_ ULONG RegionIndex, _In_ ULONG64 Offset,
        _In_ ULONG Length)
{
    ULONG i;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->RegionCount; i++) {
        PPM_REGION region = &State->Regions[i];

        if (region->RegionIndex != RegionIndex) {
            continue;
        }
        if (region->ReadOnlyReason != PmWritable) {
            region->RejectedWrites++;
            return STATUS_MEDIA_WRITE_PROTECTED;    /* refuse rather than deceive */
        }
        if (Offset + Length > region->LengthBytes) {
            return STATUS_INVALID_PARAMETER;
        }
        /* A non-sector-aligned write on a non-BTT region can tear: that is what the atomicity mode is about. */
        if (region->Atomicity == PmAtomicityNone &&
            (Length % PM_SECTOR_BYTES) != 0) {
            /* Accepted, but it carries the tear risk the user chose. */
        }
        region->Writes++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
PmRead(_Inout_ PPM_STATE State, _In_ ULONG RegionIndex, _In_ ULONG64 Offset,
       _In_ ULONG Length)
{
    ULONG i;

    for (i = 0; i < State->RegionCount; i++) {
        PPM_REGION region = &State->Regions[i];

        if (region->RegionIndex != RegionIndex) {
            continue;
        }
        /* Reading is always allowed: the data that is there is what there is. */
        if (Offset + Length > region->LengthBytes) {
            return STATUS_INVALID_PARAMETER;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* --------------------------------------------------------------- */static NTSTATUS NTAPI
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
    ULONG regionIndex = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Pm, sizeof(g_Pm));
    KeInitializeSpinLock(&g_Pm.Lock);
    ExInitializeRundownProtection(&g_Pm.Rundown);
    g_Pm.DefaultAtomicity = PmAtomicitySector;
    g_Pm.CheckBttAtStart = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Pm.Self = deviceObject;

    /* A 128 GB region with BTT: a write succeeds, persistence is lost, the next write is refused. */
    (VOID)PmAddRegion(&g_Pm, 0x100000000ULL, 128ULL * 1024 * 1024 * 1024,
                      PmAtomicitySector, &regionIndex);
    (VOID)PmWrite(&g_Pm, regionIndex, 0, PM_SECTOR_BYTES);
    (VOID)PmEnterReadOnly(&g_Pm, regionIndex, PmRoPersistenceLoss);
    (VOID)PmWrite(&g_Pm, regionIndex, PM_SECTOR_BYTES, PM_SECTOR_BYTES);   /* refused */
    (VOID)PmRead(&g_Pm, regionIndex, 0, PM_SECTOR_BYTES);                  /* reading still fine */

    (VOID)g_ValueCheckBtt;
    (VOID)g_ValueNeverReadOnly;
    (VOID)g_ValueRoData;
    (VOID)g_ValueRoHealth;

    /* The NFIT parse, the BTT implementation and the health monitoring are GAPs: the ACPI and PMem headers are not in this header set,
     * so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = PmPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PmPassThrough;
    return STATUS_SUCCESS;
}