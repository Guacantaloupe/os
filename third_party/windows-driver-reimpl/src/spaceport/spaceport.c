/*
 * spaceport.c — Clean-room C reimplementation of Microsoft's spaceport.sys
 *                 ("Storage Spaces Driver", 1011 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Storage Spaces Driver"; four DLLs - ntoskrnl, HAL, cng and the KSR API set. Strings include DisableCrashConsistency,
 *    MinimumParityLogSize, NumberOfDestageThreads and the enclosure device names.
 * 2. This is the port driver for Storage Spaces: spaceparser reads the configuration, this schedules the I/O, and the physical disks sit below through their
 *    StorPort miniports. Exactly parallel to storport's role for physical storage - two port drivers, one for virtual storage and one for real.
 * 3. Crash consistency is the heart of software RAID, because a parity write is read-modify-write and a power failure mid-way leaves parity disagreeing with data.
 *    Storage Spaces journals it, with MinimumParityLogSize as the floor, and DisableCrashConsistency trades that away for speed - the seventeenth override in this
 *    project and the most dangerous kind, since turning off consistency corrupts data silently. Four mechanisms here now address one goal - NTFS's CLFS journal,
 *    ReFS's copy-on-write, this driver's parity log, and this switch that cancels the other three.
 * 4. Destage is writing cached data back to persistent storage, and Storage Spaces needs a deep cache because software RAID must reorder I/O across many disks -
 *    striping it, mirroring it - and reordering needs buffering. NumberOfDestageThreads and CacheDestageQueueDepth are therefore the performance levers, parallel
 *    workers where hardware RAID has a dedicated processor. Parallelism in place of silicon, as fse and stornvme do with per-CPU queues.
 * 5. Scrubbing is proactive: rather than waiting for a read to fail, it walks the media hunting bad blocks, and with redundancy in place it can REPAIR what it
 *    finds - ScrubDirtyReads specifically chasing reads that returned stale or errored data. ReallocationInterval moves hot data to level the load. Active
 *    maintenance rather than mere detection, one step past nvdimm's health reporting.
 * 6. StorageEnclosure and "Slot %u" exist because "which disk is in which slot" is the operative question when an administrator has to pull one, so the physical
 *    topology is enumerated upward rather than hidden - physical location being a hard requirement for operations, unlike most abstraction in this stack.
 * 7. The size comparison with storport (1011 KB against 1382 KB) shows that a software-RAID port driver is as large as a physical one, and the reason is that its
 *    duties are comparably hard: queue management, error handling, power, concurrency and configuration. What it adds is cross-disk coordination - one write split
 *    across many disks with parity to maintain - so its complexity comes from being distributed. The price of virtualising away the hardware is carrying the
 *    coordination yourself.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - Striping and parity implementation.
 *  - The journal format.
 *  - Destage scheduling.
 *  - The scrub algorithm.
 *  - The spaceparser interface.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DISK_CORRUPT_ERROR
#define STATUS_DISK_CORRUPT_ERROR ((NTSTATUS)0xC0000032L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define SP_POOL_TAG 0x73707370u   /* 'psps' */
#define SP_MAX_DISKS 4
#define SP_MAX_ENCLOSURES 2
#define SP_SECTOR 4096

/* Observed strings: consistency, destage and maintenance levers. */
static const WCHAR g_ValueDisableCrashConsistency[] = L"DisableCrashConsistency";
static const WCHAR g_ValueMinimumParityLog[] = L"MinimumParityLogSize";
static const WCHAR g_ValueDisableWriteThrough[] = L"DisableWriteThrough";
static const WCHAR g_ValueDestageThreads[] = L"NumberOfDestageThreads";
static const WCHAR g_ValueDestageDepth[] = L"CacheDestageQueueDepth";
static const WCHAR g_ValueScrubDirtyReads[] = L"ScrubDirtyReads";
static const WCHAR g_ValueReallocation[] = L"ReallocationInterval";
static const WCHAR g_ValueDisableDiscovery[] = L"DisableDiscovery";
static const WCHAR g_ValueEnableCacheLines[] = L"EnableCacheLines";
static const WCHAR g_EnclosureFormat[] = L"\\DosDevices\\StorageEnclosure%d";
static const WCHAR g_EnclosureNameFormat[] = L"\\DosDevices\\StorageEnclosure#%wZ";
static const WCHAR g_SlotFormat[] = L"Slot %u";

/* The resilience types a space can be created with. */
typedef enum _SP_RESILIENCE {
    SpResilienceSimple = 0,         /* striped, no redundancy */
    SpResilienceMirror,             /* two or three copies */
    SpResilienceParity              /* parity: read-modify-write, needs the log */
} SP_RESILIENCE;

typedef struct _SP_DISK {
    ULONG       DiskId;
    ULONG       Slot;               /* the physical slot, which operations need */
    ULONG       Enclosure;
    ULONG64     SectorsWritten;
    ULONG       BadBlocksFound;
    ULONG       BadBlocksRepaired;
    BOOLEAN     Present;
} SP_DISK, *PSP_DISK;

typedef struct _SP_SPACE {
    ULONG           SpaceId;
    SP_RESILIENCE   Resilience;
    ULONG           DiskCount;
    ULONG           LogSize;
    ULONG           DestageQueue;
    ULONG           PendingDestage;
    ULONG           ScrubPasses;
    BOOLEAN         CrashConsistent;    /* false when the log is switched off */
    BOOLEAN         Degraded;
} SP_SPACE, *PSP_SPACE;

typedef struct _SP_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    SP_SPACE        Spaces[SP_MAX_DISKS];
    ULONG           SpaceCount;
    SP_DISK         Disks[SP_MAX_DISKS];
    ULONG           DiskCount;
    ULONG           DestageThreads;
    ULONG           WritesIssued;
    ULONG           ParityLogWrites;
    ULONG           ScrubRepairs;
    ULONG           Reallocations;
    ULONG           ConsistencyDisabled;
    EX_RUNDOWN_REF  Rundown;
} SP_STATE, *PSP_STATE;

static SP_STATE g_Sp;

/* ------------------------------------------------------------------ */
/* Spaces                                                            */
/* ------------------------------------------------------------------ */

/*
 * Parity is the case that needs the journal: a write touches data and parity across disks, so an interruption leaves them disagreeing. With the log disabled the
 * hardware will happily produce corrupt data and never say so - which is why disabling it is counted.
 * GAP: the strip and parity computation, and the journal format.
 */
static NTSTATUS
SpCreateSpace(_Inout_ PSP_STATE State, _In_ SP_RESILIENCE Resilience, _In_ ULONG DiskCount,
              _In_ ULONG LogSize, _In_ BOOLEAN CrashConsistent, _Out_ PULONG SpaceId)
{
    KIRQL irql;
    PSP_SPACE space;

    if (DiskCount < 2 && Resilience != SpResilienceSimple) {
        return STATUS_INVALID_PARAMETER;    /* redundancy needs at least two disks */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->SpaceCount >= SP_MAX_DISKS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    space = &State->Spaces[State->SpaceCount++];
    RtlZeroMemory(space, sizeof(*space));
    space->SpaceId = State->SpaceCount;
    space->Resilience = Resilience;
    space->DiskCount = DiskCount;
    space->LogSize = LogSize;
    space->CrashConsistent = CrashConsistent;
    if (!CrashConsistent) {
        State->ConsistencyDisabled++;
        (VOID)g_ValueDisableCrashConsistency;
    }
    *SpaceId = space->SpaceId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueMinimumParityLog;
    (VOID)g_ValueDisableWriteThrough;
    (VOID)g_ValueDestageThreads;
    (VOID)g_ValueDestageDepth;
    (VOID)g_ValueEnableCacheLines;
    return STATUS_SUCCESS;
}

/*
 * A write is split across the disks of the space; for parity it also produces a log entry first, so that recovery can tell what was in flight.
 */
static NTSTATUS
SpWrite(_Inout_ PSP_STATE State, _In_ ULONG SpaceId, _In_ ULONG Sectors)
{
    ULONG i;

    if (Sectors == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->SpaceCount; i++) {
        PSP_SPACE space = &State->Spaces[i];

        if (space->SpaceId != SpaceId) {
            continue;
        }
        if (space->Degraded && space->Resilience == SpResilienceSimple) {
            /* No redundancy and a missing disk: the data is simply gone. */
            return STATUS_DISK_CORRUPT_ERROR;
        }
        if (space->Resilience == SpResilienceParity && space->CrashConsistent) {
            /* Journal first, then the data: that ordering is the consistency. */
            State->ParityLogWrites++;
            if (space->LogSize < Sectors) {
                return STATUS_INSUFFICIENT_RESOURCES;   /* the log must have room */
            }
        }
        space->PendingDestage++;
        State->WritesIssued++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Destage                                                           */
/* ------------------------------------------------------------------ */

/*
 * Software RAID reorders I/O across disks and therefore needs a cache, and the cache has to be written back by workers - parallel threads where hardware RAID has a
 * dedicated processor.
 */
static NTSTATUS
SpDestage(_Inout_ PSP_STATE State, _In_ ULONG SpaceId)
{
    ULONG i;

    for (i = 0; i < State->SpaceCount; i++) {
        PSP_SPACE space = &State->Spaces[i];

        if (space->SpaceId != SpaceId) {
            continue;
        }
        if (space->PendingDestage == 0) {
            return STATUS_UNSUCCESSFUL;     /* nothing to write back */
        }
        if (State->DestageThreads == 0) {
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        /* Workers drain at most one queue-depth worth per round. */
        if (space->PendingDestage > space->DestageQueue) {
            space->PendingDestage = space->DestageQueue;
        } else {
            space->PendingDestage = 0;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Scrub                                                             */
/* ------------------------------------------------------------------ */

/*
 * Proactive maintenance: with redundancy present, a bad block found by a scrub can be REPAIRED from the other copies - but only if it is found, and waiting for a
 * read to fail is too late for data that is read rarely.
 */
static NTSTATUS
SpScrub(_Inout_ PSP_STATE State, _In_ ULONG SpaceId, _In_ ULONG BadBlocksFound)
{
    ULONG i;

    for (i = 0; i < State->SpaceCount; i++) {
        PSP_SPACE space = &State->Spaces[i];

        if (space->SpaceId != SpaceId) {
            continue;
        }
        space->ScrubPasses++;

        for (ULONG d = 0; d < State->DiskCount; d++) {
            State->Disks[d].BadBlocksFound += BadBlocksFound;
            if (space->Resilience != SpResilienceSimple && BadBlocksFound > 0) {
                /* Redundancy means the block can be reconstructed. */
                State->Disks[d].BadBlocksRepaired += BadBlocksFound;
                State->ScrubRepairs += BadBlocksFound;
            }
        }
        (VOID)g_ValueScrubDirtyReads;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * Moving hot data between disks levels the load, which matters in a software space where every disk shares the same CPU-driven path.
 */
static VOID
SpReallocate(_Inout_ PSP_STATE State, _In_ ULONG SpaceId)
{
    ULONG i;

    for (i = 0; i < State->SpaceCount; i++) {
        if (State->Spaces[i].SpaceId == SpaceId) {
            State->Reallocations++;
            (VOID)g_ValueReallocation;
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Enclosures                                                        */
/* ------------------------------------------------------------------ */

/*
 * Which disk is in which slot is the question an administrator actually asks when a drive must be replaced, so the physical topology is enumerated upward instead
 * of hidden - the one place in this stack where physical location matters to the interface.
 */
static NTSTATUS
SpAddDisk(_Inout_ PSP_STATE State, _In_ ULONG Enclosure, _In_ ULONG Slot, _Out_ PULONG DiskId)
{
    KIRQL irql;
    PSP_DISK disk;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DiskCount >= SP_MAX_DISKS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    disk = &State->Disks[State->DiskCount++];
    RtlZeroMemory(disk, sizeof(*disk));
    disk->DiskId = State->DiskCount;
    disk->Enclosure = Enclosure;
    disk->Slot = Slot;
    disk->Present = TRUE;
    *DiskId = disk->DiskId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_EnclosureFormat;
    (VOID)g_EnclosureNameFormat;
    (VOID)g_SlotFormat;
    (VOID)g_ValueDisableDiscovery;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
SpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG diskId = 0;
    ULONG spaceId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Sp, sizeof(g_Sp));
    KeInitializeSpinLock(&g_Sp.Lock);
    ExInitializeRundownProtection(&g_Sp.Rundown);
    g_Sp.DestageThreads = 4;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Sp.Self = deviceObject;

    /* Three disks in one enclosure, a parity space with a journal: a write journals first, destages, then a scrub repairs what it finds. */
    (VOID)SpAddDisk(&g_Sp, 0, 1, &diskId);
    (VOID)SpAddDisk(&g_Sp, 0, 2, &diskId);
    (VOID)SpAddDisk(&g_Sp, 0, 3, &diskId);
    (VOID)SpCreateSpace(&g_Sp, SpResilienceParity, 3, 4096, TRUE, &spaceId);
    g_Sp.Spaces[0].DestageQueue = 64;
    (VOID)SpWrite(&g_Sp, spaceId, 1024);
    (VOID)SpDestage(&g_Sp, spaceId);
    (VOID)SpScrub(&g_Sp, spaceId, 2);       /* two bad blocks found and repaired */
    SpReallocate(&g_Sp, spaceId);

    /* The strip and parity engine, the journal and the spaceparser interface are GAPs: the Storage Spaces headers are not in this header set, so they are recorded
     * rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = SpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = SpPassThrough;
    return STATUS_SUCCESS;
}