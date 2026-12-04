/*
 * megasr.c — Clean-room C reimplementation of Microsoft's megasr.sys
 *             ("LSI MegaRAID Software RAID Driver", 563 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "LSI MegaRAID Software RAID Driver"; only two imports, storport and ntoskrnl. The version resource says 15.02.2013.0129, the string table lists RAID
 *    0,1,10,5 with a trailing space, the vendor is described as "LSI Corporation, Inc." and the metadata is a binary MOF.
 * 2. Software RAID provided by a hardware vendor is the counter-intuitive part. Cheap MegaRAID models have no RAID co-processor, so the firmware is LSI's while the arithmetic is
 *    the host's CPU. That keeps the management tools in charge of both modes.
 * 3. Three software RAID implementations now appear here: Storage Spaces and dynamic disks from Microsoft, and this one from LSI - all using the host CPU, all with completely
 *    different interfaces. megasr presents itself to StorPort as though it were real hardware, which is the price of keeping control: the vendor retains its tools, and Microsoft's
 *    two attempts are its bid to take that control back. Three implementations coexisting means nobody won.
 * 4. Three text defects in one file. The trailing space in "RAID 0,1,10,5 " shows the string was hand-concatenated, and would break a comparison though it is probably only
 *    displayed. "LSI Corporation, Inc." doubles the company suffix, likely because the legal name changed from LSI Logic Corporation and two eras got spliced. And the copyright
 *    says 2007 under a 2013 binary.
 * 5. MOFDATA also appears in vsmraid, and it marks WMI's binary MOF - which is why the strings look empty: the class definitions are compiled objects, not text. Both drivers are
 *    RAID, which makes sense: RAID's management surface needs far more description than its data path.
 * 6. The version is eleven years old and the driver still ships, because it is an OEM binary that LSI supplied and Microsoft only packages. Microsoft does not touch OEM drivers,
 *    so the trailing space, the doubled suffix and the stale copyright survive untouched - the same reasoning that keeps SmartSAMD's misspelling and AppvVfs's in place. Nothing
 *    would be gained by fixing them, which is the most rational form technical debt takes.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - LSI's RAID metadata format.
 *  - Parity computation.
 *  - The WMI class definitions.
 *  - The StorCLI interface.
 *  - Degrade and rebuild.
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

#define MS_POOL_TAG 0x7273676du   /* 'mgsr' */
#define MS_MAX_ARRAYS 4
#define MS_MAX_DRIVES 8

/* Observed strings, defects included (sic). */
static const WCHAR g_RaidLevels[] = L"RAID 0,1,10,5 ";            /* sic: trailing space */
static const WCHAR g_VendorName[] = L"LSI Corporation, Inc.";     /* sic: doubled suffix */
static const WCHAR g_Copyright[] = L"Copyright (C) 2007 LSI Corporation.";
static const WCHAR g_ProductName[] = L"LSI MegaRAID Software RAID Driver";
static const WCHAR g_MofData[] = L"MOFDATA";
static const WCHAR g_ImageName[] = L"megasr.sys";
static const WCHAR g_VersionString[] = L"15.02.2013.0129";

/* The levels this driver supports; note that 10 is a nested mirror of stripes, not a primitive. */
typedef enum _MS_RAID_LEVEL {
    MsRaid0 = 0,                    /* stripe, no redundancy */
    MsRaid1,                        /* mirror */
    MsRaid10,                       /* mirror of stripes */
    MsRaid5                         /* distributed parity, computed on the host CPU */
} MS_RAID_LEVEL;

typedef struct _MS_DRIVE {
    ULONG       DriveId;
    ULONG64     Sectors;
    ULONG       Rebuilds;
    BOOLEAN     Present;
    BOOLEAN     Failed;
} MS_DRIVE, *PMS_DRIVE;

typedef struct _MS_ARRAY {
    ULONG           ArrayId;
    MS_RAID_LEVEL   Level;
    ULONG           DriveCount;
    ULONG64         Writes;
    ULONG64         Reads;
    ULONG           ParityComputations;   /* what "software" RAID actually costs */
    ULONG           DegradedEvents;
    BOOLEAN         Degraded;
} MS_ARRAY, *PMS_ARRAY;

typedef struct _MS_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    MS_ARRAY        Arrays[MS_MAX_ARRAYS];
    ULONG           ArrayCount;
    MS_DRIVE        Drives[MS_MAX_DRIVES];
    ULONG           DriveCount;
    ULONG           WmiInstances;         /* the binary MOF's surface */
    ULONG           HostCpuCycles;        /* the cost a hardware co-processor would absorb */
    EX_RUNDOWN_REF  Rundown;
} MS_STATE, *PMS_STATE;

static MS_STATE g_Ms;

/* ------------------------------------------------------------------ */
/* Arrays                                                            */
/* ------------------------------------------------------------------ */

/*
 * Striping needs two drives, mirroring two, parity three - and RAID 10 is not a primitive but a mirror of stripes, which is why it counts as four drives minimum.
 * GAP: LSI's on-disk metadata and the StorPort SRB path.
 */
static NTSTATUS
MsCreateArray(_Inout_ PMS_STATE State, _In_ MS_RAID_LEVEL Level, _In_ ULONG DriveCount,
              _Out_ PULONG ArrayId)
{
    KIRQL irql;
    PMS_ARRAY array;

    if (Level > MsRaid5) {
        return STATUS_INVALID_PARAMETER;
    }
    switch (Level) {
    case MsRaid0:
    case MsRaid1:
        if (DriveCount < 2) {
            return STATUS_INVALID_PARAMETER;
        }
        break;
    case MsRaid10:
        /* Two mirrored pairs at minimum. */
        if (DriveCount < 4) {
            return STATUS_INVALID_PARAMETER;
        }
        break;
    case MsRaid5:
        if (DriveCount < 3) {
            return STATUS_INVALID_PARAMETER;
        }
        break;
    default:
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ArrayCount >= MS_MAX_ARRAYS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    array = &State->Arrays[State->ArrayCount++];
    RtlZeroMemory(array, sizeof(*array));
    array->ArrayId = State->ArrayCount;
    array->Level = Level;
    array->DriveCount = DriveCount;
    *ArrayId = array->ArrayId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_RaidLevels;
    (VOID)g_VendorName;
    (VOID)g_Copyright;
    (VOID)g_ProductName;
    (VOID)g_ImageName;
    (VOID)g_VersionString;
    return STATUS_SUCCESS;
}

/*
 * RAID 5's parity is the case that costs host CPU time - there is no co-processor on the cheap MegaRAID models, which is exactly what makes this "software" RAID while the
 * firmware stays the vendor's.
 */
static NTSTATUS
MsWrite(_Inout_ PMS_STATE State, _In_ ULONG ArrayId, _In_ ULONG64 Sectors)
{
    ULONG i;

    if (Sectors == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->ArrayCount; i++) {
        PMS_ARRAY array = &State->Arrays[i];

        if (array->ArrayId != ArrayId) {
            continue;
        }
        if (array->Degraded && array->Level == MsRaid0) {
            /* A stripe with a missing member is not degraded, it is broken. */
            return STATUS_UNSUCCESSFUL;
        }
        if (array->Level == MsRaid5) {
            /* Read-modify-write: old data, old parity, new data, new parity. */
            array->ParityComputations += 2;
            State->HostCpuCycles += Sectors * 2;
        } else if (array->Level == MsRaid1 || array->Level == MsRaid10) {
            /* Two writes for one - mirroring's cost, no arithmetic. */
            State->HostCpuCycles += Sectors;
        }
        array->Writes++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
MsOnDriveFailed(_Inout_ PMS_STATE State, _In_ ULONG DriveId)
{
    ULONG i;

    for (i = 0; i < State->DriveCount; i++) {
        if (State->Drives[i].DriveId != DriveId) {
            continue;
        }
        State->Drives[i].Failed = TRUE;

        for (ULONG a = 0; a < State->ArrayCount; a++) {
            if (State->Arrays[a].Level == MsRaid0) {
                continue;           /* nothing to say: the data is gone */
            }
            State->Arrays[a].Degraded = TRUE;
            State->Arrays[a].DegradedEvents++;
        }
        return;
    }
}

/* ------------------------------------------------------------------ */
/* WMI                                                               */
/* ------------------------------------------------------------------ */

/*
 * RAID's management surface is far larger than its data path, which is why this - like vsmraid - carries a compiled MOF rather than readable strings: the class definitions are
 * objects, not text.
 */
static NTSTATUS
MsPublishWmi(_Inout_ PMS_STATE State, _In_ ULONG InstanceCount)
{
    if (InstanceCount == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    State->WmiInstances += InstanceCount;
    (VOID)g_MofData;
    return STATUS_SUCCESS;
}

static NTSTATUS
MsRebuild(_Inout_ PMS_STATE State, _In_ ULONG ArrayId, _In_ ULONG64 Sectors)
{
    ULONG i;

    for (i = 0; i < State->ArrayCount; i++) {
        PMS_ARRAY array = &State->Arrays[i];

        if (array->ArrayId != ArrayId) {
            continue;
        }
        if (!array->Degraded) {
            return STATUS_UNSUCCESSFUL;     /* nothing to rebuild */
        }
        /* Rebuilding costs reads and parity arithmetic, on the host. */
        State->HostCpuCycles += Sectors * 3;
        array->ParityComputations += Sectors;
        array->Degraded = FALSE;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
MsAddDrive(_Inout_ PMS_STATE State, _In_ ULONG64 Sectors, _Out_ PULONG DriveId)
{
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DriveCount >= MS_MAX_DRIVES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    State->Drives[State->DriveCount].DriveId = State->DriveCount + 1;
    State->Drives[State->DriveCount].Sectors = Sectors;
    State->Drives[State->DriveCount].Present = TRUE;
    *DriveId = State->Drives[State->DriveCount].DriveId;
    State->DriveCount++;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
MsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG driveId = 0;
    ULONG arrayId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ms, sizeof(g_Ms));
    KeInitializeSpinLock(&g_Ms.Lock);
    ExInitializeRundownProtection(&g_Ms.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ms.Self = deviceObject;

    /* Four drives, a RAID 5 array with parity computed on the host, a drive failure, and a rebuild that costs still more host cycles. */
    (VOID)MsAddDrive(&g_Ms, 1000000, &driveId);
    (VOID)MsAddDrive(&g_Ms, 1000000, &driveId);
    (VOID)MsAddDrive(&g_Ms, 1000000, &driveId);
    (VOID)MsAddDrive(&g_Ms, 1000000, &driveId);
    (VOID)MsCreateArray(&g_Ms, MsRaid5, 3, &arrayId);
    (VOID)MsWrite(&g_Ms, arrayId, 2048);
    MsOnDriveFailed(&g_Ms, 2);
    (VOID)MsPublishWmi(&g_Ms, 4);
    (VOID)MsRebuild(&g_Ms, arrayId, 2048);

    /* LSI's metadata, the parity engine and the StorPort SRB path are GAPs: the MegaRAID interface is not published here, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = MsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = MsPassThrough;
    return STATUS_SUCCESS;
}