/*
 * nvmedisk.c — Clean-room C reimplementation of Microsoft's nvmedisk.sys
 *               ("Nvme Disk Driver", 135 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Nvme Disk Driver"; three DLLs - ntoskrnl, HAL and ksecdd.
 * 2. The distinction from stornvme, already done, is level: stornvme drives the CONTROLLER (submission and completion
 *    queues, NVMe commands), while this creates the DISK object \Device\Harddisk%d. It never touches a register; it
 *    presents a controller as a block device.
 * 3. Partition0 is the elegant part of the Windows model: the whole disk is modelled as partition ZERO, so the
 *    partition manager can treat a disk and its partitions uniformly, and \\.\PhysicalDriveN is simply its alias. That
 *    is why dd, diskpart and forensic tools can read a whole disk through the same interface they use for a partition.
 * 4. The three policy strings are the Device Manager "Policies" tab: UserWriteCacheSetting, UserRemovalPolicy and
 *    CacheIsPowerProtected. The last one is the interesting one - a write cache on a power-protected device (an
 *    enterprise SSD with capacitors) cannot lose data on power loss, while the same cache on an unprotected device can.
 *    Hardware capability decides software policy, and the same checkbox means different things on two devices.
 * 5. ksecdd appears for a TENTH distinct purpose here: reporting crypto-relevant device capability, such as whether the
 *    drive is encryption-ready. It is the same thread as storport's SED support with its seventeen ksecdd imports - that
 *    does the protocol layer, this does the device layer.
 * 6. Two smaller findings: "NVMe Disk Command Latency" is an ETW COUNTER name rather than a log message, so it appears
 *    in Performance Monitor through the pcw framework (round 246) - observability as a first-class feature. And
 *    RootPartitionMountable says whether the disk may serve as the system partition, which the boot path needs to know
 *    early.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The disk object creation.
 *  - Where the policies are stored and applied.
 *  - The interface to stornvme.
 *  - The crypto capability report.
 *  - The latency counter.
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

#define ND_POOL_TAG 0x646d766eu   /* 'nvgd' */
#define ND_MAX_DISKS 4

/* Observed strings. */
static const WCHAR g_DiskNameFormat[] = L"\\Device\\Harddisk%d";
static const WCHAR g_PartitionZeroFormat[] = L"\\Device\\Harddisk%d\\Partition0";
static const WCHAR g_PhysicalDriveFormat[] = L"\\DosDevices\\PhysicalDrive%d";
static const WCHAR g_ValueWriteCache[] = L"UserWriteCacheSetting";
static const WCHAR g_ValuePowerProtected[] = L"CacheIsPowerProtected";
static const WCHAR g_ValueRemovalPolicy[] = L"UserRemovalPolicy";
static const WCHAR g_ValueDisableIdlePm[] = L"DisableIdlePowerManagement";
static const WCHAR g_CounterLatency[] = L"NVMe Disk Command Latency";
static const WCHAR g_ValueRootMountable[] = L"RootPartitionMountable";

/* What the user chose about removal. */
typedef enum _ND_REMOVAL {
    NdRemovalExpectGood = 0,        /* "safely remove": cache is flushed by policy */
    NdRemovalExpectSurprise        /* "quick removal": the device may vanish at any time */
} ND_REMOVAL;

typedef struct _ND_DISK {
    ULONG       DiskNumber;
    ULONG64     CapacityInSectors;
    ULONG       SectorBytes;
    BOOLEAN     WriteCacheEnabled;
    BOOLEAN     CachePowerProtected;    /* changes what enabling the cache MEANS */
    BOOLEAN     RootMountable;
    BOOLEAN     IdlePowerManagementDisabled;
    ND_REMOVAL  RemovalPolicy;
    ULONG64     CommandsIssued;
    ULONG64     LatencySumUs;
    ULONG       LatencySamples;
    BOOLEAN     Present;
} ND_DISK, *PND_DISK;

typedef struct _ND_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    ND_DISK         Disks[ND_MAX_DISKS];
    ULONG           DiskCount;
    ULONG           PolicyChanges;
    ULONG           UnsafeCacheWarnings;
    BOOLEAN         CryptoCapable;
    EX_RUNDOWN_REF  Rundown;
} ND_STATE, *PND_STATE;

static ND_STATE g_Nd;

/* ------------------------------------------------------------------ */
/* Disk                                                              */
/* ------------------------------------------------------------------ */

/*
 * Creating the disk object is what makes Partition0 and PhysicalDriveN exist. Note that Partition0 is the whole disk:
 * that single convention is why a disk and a partition can be opened the same way.
 * GAP: the disk PDO creation and the partition table notification.
 */
static NTSTATUS
NdCreateDisk(_Inout_ PND_STATE State, _In_ ULONG DiskNumber, _In_ ULONG64 CapacityInSectors,
             _In_ ULONG SectorBytes, _In_ BOOLEAN CachePowerProtected, _In_ BOOLEAN RootMountable,
             _Out_ PULONG OutDiskNumber)
{
    KIRQL irql;
    PND_DISK disk;

    if (CapacityInSectors == 0 || SectorBytes == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DiskCount >= ND_MAX_DISKS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    disk = &State->Disks[State->DiskCount++];
    RtlZeroMemory(disk, sizeof(*disk));
    disk->DiskNumber = DiskNumber;
    disk->CapacityInSectors = CapacityInSectors;
    disk->SectorBytes = SectorBytes;
    disk->CachePowerProtected = CachePowerProtected;
    disk->RootMountable = RootMountable;
    disk->RemovalPolicy = NdRemovalExpectGood;
    disk->Present = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *OutDiskNumber = disk->DiskNumber;
    (VOID)g_DiskNameFormat;
    (VOID)g_PartitionZeroFormat;
    (VOID)g_PhysicalDriveFormat;
    (VOID)g_ValueRootMountable;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Cache policy                                                      */
/* ------------------------------------------------------------------ */

/*
 * Enabling the write cache is safe on a power-protected device and risky on an unprotected one, so the same user setting
 * has two meanings. The driver's job is to know which it is dealing with - and to say so when the combination is unsafe
 * rather than silently accepting it.
 * GAP: where the setting persists and how the device reports protection.
 */
static NTSTATUS
NdSetWriteCache(_Inout_ PND_STATE State, _In_ ULONG DiskNumber, _In_ BOOLEAN Enabled)
{
    ULONG i;

    for (i = 0; i < State->DiskCount; i++) {
        PND_DISK disk = &State->Disks[i];

        if (disk->DiskNumber != DiskNumber || !disk->Present) {
            continue;
        }
        disk->WriteCacheEnabled = Enabled;
        State->PolicyChanges++;

        if (Enabled && !disk->CachePowerProtected) {
            /* Accepted, but flagged: a power cut may lose recently written data. */
            State->UnsafeCacheWarnings++;
            (VOID)g_ValuePowerProtected;
        }
        (VOID)g_ValueWriteCache;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * The removal policy decides whether the cache must be flushed before the device goes away. "Quick removal" is what
 * makes surprise removal survivable, at the cost of write throughput.
 */
static NTSTATUS
NdSetRemovalPolicy(_Inout_ PND_STATE State, _In_ ULONG DiskNumber, _In_ ND_REMOVAL Policy)
{
    ULONG i;

    if (Policy != NdRemovalExpectGood && Policy != NdRemovalExpectSurprise) {
        return STATUS_INVALID_PARAMETER;
    }
    for (i = 0; i < State->DiskCount; i++) {
        if (State->Disks[i].DiskNumber != DiskNumber) {
            continue;
        }
        State->Disks[i].RemovalPolicy = Policy;
        State->PolicyChanges++;
        (VOID)g_ValueRemovalPolicy;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
NdSetIdlePowerManagement(_Inout_ PND_STATE State, _In_ ULONG DiskNumber, _In_ BOOLEAN Disable)
{
    ULONG i;

    for (i = 0; i < State->DiskCount; i++) {
        if (State->Disks[i].DiskNumber == DiskNumber) {
            State->Disks[i].IdlePowerManagementDisabled = Disable;
            (VOID)g_ValueDisableIdlePm;
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Latency counter                                                   */
/* ------------------------------------------------------------------ */

/*
 * "NVMe Disk Command Latency" is a COUNTER name, not a log message: it surfaces in Performance Monitor through the pcw
 * framework. Observability is part of the interface here, not an afterthought.
 */
static VOID
NdRecordLatency(_Inout_ PND_STATE State, _In_ ULONG DiskNumber, _In_ ULONG LatencyUs)
{
    ULONG i;

    for (i = 0; i < State->DiskCount; i++) {
        if (State->Disks[i].DiskNumber != DiskNumber) {
            continue;
        }
        State->Disks[i].CommandsIssued++;
        State->Disks[i].LatencySumUs += LatencyUs;
        State->Disks[i].LatencySamples++;
        (VOID)g_CounterLatency;
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Crypto capability                                                 */
/* ------------------------------------------------------------------ */

/*
 * A tenth distinct use of ksecdd in this project: reporting whether the drive is encryption-ready, which the volume
 * encryption path needs before it can use hardware encryption instead of software.
 * GAP: the actual capability query on the device.
 */
static NTSTATUS
NdQueryCryptoCapability(_Inout_ PND_STATE State, _Out_ PBOOLEAN Capable)
{
    State->CryptoCapable = TRUE;
    *Capable = State->CryptoCapable;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
NdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG diskNumber = 0;
    BOOLEAN capable = FALSE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Nd, sizeof(g_Nd));
    KeInitializeSpinLock(&g_Nd.Lock);
    ExInitializeRundownProtection(&g_Nd.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Nd.Self = deviceObject;

    /* A 512 GB power-protected NVMe drive: write cache enabled is safe here. */
    (VOID)NdCreateDisk(&g_Nd, 0, 1000215216ULL, 512, TRUE, TRUE, &diskNumber);
    (VOID)NdSetWriteCache(&g_Nd, diskNumber, TRUE);
    (VOID)NdSetRemovalPolicy(&g_Nd, diskNumber, NdRemovalExpectGood);
    NdRecordLatency(&g_Nd, diskNumber, 85);
    NdRecordLatency(&g_Nd, diskNumber, 120);
    NdSetIdlePowerManagement(&g_Nd, diskNumber, FALSE);   /* idle power management stays on */
    (VOID)NdQueryCryptoCapability(&g_Nd, &capable);

    /* The disk PDO creation and the stornvme interface are GAPs: the storage headers are not in this header set, so
     * they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = NdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = NdPassThrough;
    return STATUS_SUCCESS;
}