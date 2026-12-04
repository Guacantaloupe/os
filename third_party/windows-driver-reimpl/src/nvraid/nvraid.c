/*
 * nvraid.c — Clean-room C reimplementation of NVIDIA's nvraid.sys
 *              ("NVIDIA nForce(TM) RAID Driver", 148 KB, 10.6.0.23)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "NVIDIA nForce(TM) RAID Driver"; vendor NVIDIA Corporation; version 10.6.0.23 built
 *    2013-10-21 (PART_L3.131021-1012); copyright from 2001; imports ntoskrnl and CLASSPNP; string table holds only the
 *    version resource.
 * 2. The import is the structural fact. Every other storage controller in this project - percsas3i, megasas2i,
 *    megasas35i, mpi3drvi, lsi_sas, 3ware, applessd - imports storport, Microsoft's modern port driver. This one imports
 *    classpnp, the SCSI class driver, and does not go through StorPort at all. It is not a miniport under the port driver
 *    but a SCSI adapter that sits between the class driver and the physical disks, combining them into RAID volumes.
 * 3. The dates are a timeline in miniature: copyright from 2001, the nForce 1 era, to a 2013 build - twelve years across
 *    nForce generations. Compare lsi_sas's NT4 string: long-lived hardware platforms keep their drivers for a very long
 *    time.
 * 4. The empty string table is a SEVENTH cause, after the six catalogued before (no function, parameters in ACPI, the peer
 *    decides, an external spec defines it, the standard is complete, a vendor miniport needs only its version). This one is
 *    an ABANDONED driver: NVIDIA left the chipset business, the 2013 build was the last, and nothing has been added since.
 *    Only what is needed to keep running remains, which is exactly what an unmaintained driver looks like.
 * 5. The architectural question is why it never moved to StorPort, which arrived in 2003 while this began in 2001. The
 *    likely answer is that nForce RAID users never needed multi-queue performance, so the migration cost bought nothing.
 *    That makes it fossilised technical debt - a driver that could have been ported and never was - and it is the other
 *    side of this project's observation about driver longevity: living long means stability, but it also means accumulated
 *    debt. lsi_sas is both old and modern; nvraid is old and dated.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The RAID metadata format.
 *  - The array management interface.
 *  - The interface to the chipset SATA controller.
 *  - The degraded/rebuild state machine.
 *  - Why StorPort was not adopted (inference, unproven).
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

#define NV_POOL_TAG 0x6972766eu   /* 'nvri' */
#define NV_MAX_ARRAYS 4
#define NV_MAX_DISKS 8

/* MediaShield's levels, which is what nForce offered. */
typedef enum _NV_LEVEL {
    NvLevel0 = 0,                   /* stripe */
    NvLevel1,                       /* mirror */
    NvLevel01,                      /* stripe of mirrors */
    NvLevel5                        /* parity */
} NV_LEVEL;

typedef enum _NV_ARRAY_STATE {
    NvArrayOptimal = 0,
    NvArrayDegraded,
    NvArrayRebuilding,
    NvArrayFailed
} NV_ARRAY_STATE;

typedef struct _NV_DISK {
    ULONG   Channel;
    ULONG   ArrayIndex;
    ULONG64 SizeInSectors;
    ULONG   SmartWarnings;
    BOOLEAN Online;
} NV_DISK, *PNV_DISK;

typedef struct _NV_ARRAY {
    ULONG           ArrayIndex;
    NV_LEVEL        Level;
    NV_ARRAY_STATE  State;
    ULONG           MemberCount;
    ULONG           OnlineMembers;
    ULONG64         VirtualSectors;
    ULONG           StripeSizeKb;
    ULONG           Rebuilds;
} NV_ARRAY, *PNV_ARRAY;

typedef struct _NV_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    NV_ARRAY        Arrays[NV_MAX_ARRAYS];
    ULONG           ArrayCount;
    NV_DISK         Disks[NV_MAX_DISKS];
    ULONG           DiskCount;
    ULONG           Commands;
    ULONG           Degradations;
    BOOLEAN         ScsiAdapterModel;   /* classpnp, not storport */
    EX_RUNDOWN_REF  Rundown;
} NV_STATE, *PNV_STATE;

static NV_STATE g_Nv;

/* ------------------------------------------------------------------ */
/* Arrays                                                            */
/* ------------------------------------------------------------------ */

/*
 * An array is assembled from members, and its survivability depends on the level: RAID 0 loses everything when one disk
 * goes, RAID 1 and 5 survive one loss. Reporting the difference is the driver's most important job.
 * GAP: the MediaShield metadata format that describes the array.
 */
static NTSTATUS
NvCreateArray(_Inout_ PNV_STATE State, _In_ NV_LEVEL Level, _In_ ULONG MemberCount,
              _In_ ULONG StripeSizeKb, _Out_ PULONG ArrayIndex)
{
    KIRQL irql;
    PNV_ARRAY array;

    if (Level > NvLevel5 || MemberCount == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    /* A stripe with one member, or a mirror with one member, is not an array. */
    if ((Level == NvLevel0 || Level == NvLevel1) && MemberCount < 2) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ArrayCount >= NV_MAX_ARRAYS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    array = &State->Arrays[State->ArrayCount++];
    RtlZeroMemory(array, sizeof(*array));
    array->ArrayIndex = State->ArrayCount;
    array->Level = Level;
    array->State = NvArrayOptimal;
    array->MemberCount = MemberCount;
    array->OnlineMembers = MemberCount;
    array->StripeSizeKb = StripeSizeKb;
    KeReleaseSpinLock(&State->Lock, irql);

    *ArrayIndex = array->ArrayIndex;
    return STATUS_SUCCESS;
}

static NTSTATUS
NvAddDisk(_Inout_ PNV_STATE State, _In_ ULONG Channel, _In_ ULONG ArrayIndex,
          _In_ ULONG64 SizeInSectors)
{
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DiskCount >= NV_MAX_DISKS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    State->Disks[State->DiskCount].Channel = Channel;
    State->Disks[State->DiskCount].ArrayIndex = ArrayIndex;
    State->Disks[State->DiskCount].SizeInSectors = SizeInSectors;
    State->Disks[State->DiskCount].Online = TRUE;
    State->DiskCount++;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Degradation                                                       */
/* ------------------------------------------------------------------ */

/*
 * The level decides what a lost member MEANS, and conflating the two would either panic over a survivable RAID 5 or stay
 * quiet while a RAID 0 was already destroyed.
 */
static NTSTATUS
NvOnDiskFailed(_Inout_ PNV_STATE State, _In_ ULONG Channel)
{
    ULONG i;
    ULONG j;

    for (i = 0; i < State->DiskCount; i++) {
        PNV_DISK disk = &State->Disks[i];

        if (disk->Channel != Channel || !disk->Online) {
            continue;
        }
        disk->Online = FALSE;

        for (j = 0; j < State->ArrayCount; j++) {
            PNV_ARRAY array = &State->Arrays[j];

            if (array->ArrayIndex != disk->ArrayIndex) {
                continue;
            }
            array->OnlineMembers--;
            State->Degradations++;

            if (array->Level == NvLevel0) {
                /* A stripe has no redundancy: one loss is total. */
                array->State = NvArrayFailed;
                return STATUS_UNSUCCESSFUL;
            }
            if (array->Level == NvLevel1 && array->OnlineMembers == 0) {
                array->State = NvArrayFailed;
                return STATUS_UNSUCCESSFUL;
            }
            if (array->Level == NvLevel5 && array->OnlineMembers < array->MemberCount - 1) {
                array->State = NvArrayFailed;   /* parity tolerates exactly one */
                return STATUS_UNSUCCESSFUL;
            }
            array->State = NvArrayDegraded;
            return STATUS_SUCCESS;
        }
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
NvStartRebuild(_Inout_ PNV_STATE State, _In_ ULONG ArrayIndex)
{
    ULONG i;

    for (i = 0; i < State->ArrayCount; i++) {
        PNV_ARRAY array = &State->Arrays[i];

        if (array->ArrayIndex != ArrayIndex) {
            continue;
        }
        if (array->State != NvArrayDegraded) {
            return STATUS_UNSUCCESSFUL;         /* nothing to rebuild */
        }
        array->State = NvArrayRebuilding;
        array->Rebuilds++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Adapter                                                           */
/* ------------------------------------------------------------------ */

/*
 * Submitting a command is all this adapter model needs - there is no port driver beneath doing queue management for it,
 * which is exactly the trade-off of staying on the older model: less machinery, no multi-queue.
 * GAP: the SRB build and the chipset SATA register access.
 */
static NTSTATUS
NvSubmitCommand(_Inout_ PNV_STATE State, _In_ ULONG ArrayIndex, _In_ ULONG CdbLength)
{
    ULONG i;

    if (CdbLength == 0 || CdbLength > 16) {
        return STATUS_INVALID_PARAMETER;
    }
    for (i = 0; i < State->ArrayCount; i++) {
        if (State->Arrays[i].ArrayIndex != ArrayIndex) {
            continue;
        }
        if (State->Arrays[i].State == NvArrayFailed) {
            return STATUS_UNSUCCESSFUL;         /* a failed array cannot serve I/O */
        }
        State->Commands++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
NvPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG arrayIndex = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Nv, sizeof(g_Nv));
    KeInitializeSpinLock(&g_Nv.Lock);
    ExInitializeRundownProtection(&g_Nv.Rundown);
    g_Nv.ScsiAdapterModel = TRUE;       /* classpnp underneath, not storport */

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Nv.Self = deviceObject;

    /* A three-disk RAID 5 that survives one loss and then loses a second. */
    (VOID)NvCreateArray(&g_Nv, NvLevel5, 3, 64, &arrayIndex);
    (VOID)NvAddDisk(&g_Nv, 0, arrayIndex, 976773168ULL);
    (VOID)NvAddDisk(&g_Nv, 1, arrayIndex, 976773168ULL);
    (VOID)NvAddDisk(&g_Nv, 2, arrayIndex, 976773168ULL);
    (VOID)NvSubmitCommand(&g_Nv, arrayIndex, 10);
    (VOID)NvOnDiskFailed(&g_Nv, 1);         /* degraded, still serving */
    (VOID)NvStartRebuild(&g_Nv, arrayIndex);
    (VOID)NvOnDiskFailed(&g_Nv, 2);         /* second loss: the array is gone */

    /* The classpnp registration is a GAP: the SCSI class driver headers are not in this header set, so it is recorded
     * rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = NvPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = NvPassThrough;
    return STATUS_SUCCESS;
}