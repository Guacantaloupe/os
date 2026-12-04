/*
 * disk.c — Clean-room C reimplementation of Microsoft's disk.sys
 *            ("PnP Disk Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "PnP Disk Driver"; only TWO DLLs are imported -
 *    ntoskrnl and CLASSPNP.SYS. That is the whole story: this is a thin policy
 *    layer over the disk class driver library.
 * 2. Mechanism:
 *      CLASSPNP.SYS - buffering, SRBs and media-change handling all belong to
 *          the class library. disk.sys supplies only what is specific to a fixed
 *          disk.
 *      \Device\Harddisk%d - one device per physical disk, numbered from
 *          IoGetConfigurationInformation.
 *      CacheIsPowerProtected and UserWriteCacheSetting - the write-cache
 *          decision. If the cache is power protected, a flush is not forced on
 *          every write; this is exactly the FUA policy.
 *      RootPartitionMountable - whether the root partition may be mounted
 *          (WinPE and recovery).
 *      ExUuidCreate + RtlStringFromGUID - a disk signature that survives
 *          reboots and identifies the disk to the partition table.
 *      KeExpandKernelStackAndCalloutEx - the storage stack can get deep, so the
 *          driver grows its stack for callouts.
 *      IoSetHardErrorOrVerifyDevice - where a hard error or verify prompt goes.
 * 3. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The disk signature structure and its MBR/GPT relation.
 *  - The exact FUA / write-cache decision formula.
 *  - Partition table reading and the synthetic partition PDOs.
 *  - Hard-error retry counts and timeouts.
 *  - The CLASSPNP interface contract in detail.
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
NTKERNELAPI NTSTATUS NTAPI KeExpandKernelStackAndCalloutEx(_In_ PVOID Callout,
                                                          _In_opt_ PVOID Parameter,
                                                          _In_ SIZE_T Size,
                                                          _In_ BOOLEAN Wait,
                                                          _In_opt_ PVOID Context);

#define DK_POOL_TAG 0x6b736964u   /* 'disk' */
#define DK_MAX_DISKS 32

/* Observed strings. */
static const WCHAR g_DeviceFormat[] = L"\\Device\\Harddisk%d";
static const WCHAR g_ValueCachePowerProtected[] = L"CacheIsPowerProtected";
static const WCHAR g_ValueUserWriteCache[] = L"UserWriteCacheSetting";
static const WCHAR g_ValueRootPartitionMountable[] = L"RootPartitionMountable";

typedef struct _DK_DEVICE {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;        /* classpnp */
    ULONG           DiskNumber;
    GUID            DiskSignature;      /* ExUuidCreate */
    UNICODE_STRING  DeviceName;
    BOOLEAN         CacheIsPowerProtected;
    BOOLEAN         UserWriteCacheSetting;
    BOOLEAN         RootPartitionMountable;
    BOOLEAN         MediaPresent;
} DK_DEVICE, *PDK_DEVICE;

static DK_DEVICE g_Dk[DK_MAX_DISKS];
static ULONG g_DkCount;

/* ------------------------------------------------------------------ */
/* Device naming                                                      */
/* ------------------------------------------------------------------ */

static VOID
DkBuildName(_Inout_ PDK_DEVICE Device, _In_ ULONG DiskNumber)
{
    static WCHAR buffer[DK_MAX_DISKS][32];
    static const WCHAR prefix[] = L"\\Device\\Harddisk";
    ULONG i;
    ULONG length;

    for (i = 0; i < 31 && prefix[i] != L'\0'; i++) {
        buffer[DiskNumber][i] = prefix[i];
    }
    length = i;
    if (DiskNumber >= 10) {
        buffer[DiskNumber][length++] = (WCHAR)(L'0' + (DiskNumber / 10));
    }
    buffer[DiskNumber][length++] = (WCHAR)(L'0' + (DiskNumber % 10));
    buffer[DiskNumber][length] = L'\0';

    Device->DeviceName.Buffer = buffer[DiskNumber];
    Device->DeviceName.Length = (USHORT)(length * sizeof(WCHAR));
    Device->DeviceName.MaximumLength = (USHORT)((length + 1) * sizeof(WCHAR));

    (VOID)g_DeviceFormat;
}

/* ------------------------------------------------------------------ */
/* Write cache / FUA policy                                           */
/* ------------------------------------------------------------------ */

/*
 * The point of the two registry values: a disk whose write cache is power
 * protected does not need a forced flush on every write, so FUA can be relaxed.
 * GAP: the exact formula and where it is applied to each request.
 */
static BOOLEAN
DkShouldForceUnitAccess(_In_ PDK_DEVICE Device)
{
    if (Device->CacheIsPowerProtected) {
        return FALSE;           /* cache survives power loss: no forced flush */
    }
    if (Device->UserWriteCacheSetting) {
        return FALSE;           /* the user accepted the risk */
    }
    return TRUE;
}

static VOID
DkLoadCachePolicy(_Inout_ PDK_DEVICE Device, _In_ PDEVICE_OBJECT Pdo)
{
    HANDLE key = NULL;

    Device->CacheIsPowerProtected = FALSE;
    Device->UserWriteCacheSetting = FALSE;
    Device->RootPartitionMountable = TRUE;

    if (NT_SUCCESS(IoOpenDeviceRegistryKey(Pdo, PLUGPLAY_REGKEY_DEVICE, KEY_READ, &key))) {
        /* GAP: ZwQueryValueKey for the three values. */
        ZwClose(key);
    }

    (VOID)g_ValueCachePowerProtected;
    (VOID)g_ValueUserWriteCache;
    (VOID)g_ValueRootPartitionMountable;
}

/* ------------------------------------------------------------------ */
/* Disk signature                                                     */
/* ------------------------------------------------------------------ */

/*
 * The signature identifies the disk across reboots and is what the partition
 * table references.
 * GAP: its exact on-disk representation and where it is persisted.
 */
static NTSTATUS
DkCreateSignature(_Inout_ PDK_DEVICE Device)
{
    return ExUuidCreate(&Device->DiskSignature);
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
DkPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PDK_DEVICE device = (PDK_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = STATUS_SUCCESS;

    switch (stack->MinorFunction) {
    case IRP_MN_START_DEVICE:
        DkLoadCachePolicy(device, stack->DeviceObject);
        (VOID)DkCreateSignature(device);
        device->MediaPresent = TRUE;
        /* Partitions may have appeared. */
        IoInvalidateDeviceRelations(DeviceObject, BusRelations);
        break;

    case IRP_MN_REMOVE_DEVICE:
        if (device->LowerDevice != NULL) {
            IoSkipCurrentIrpStackLocation(Irp);
            status = IofCallDriver(device->LowerDevice, Irp);
            IoDetachDevice(device->LowerDevice);
        }
        IoDeleteDevice(DeviceObject);
        return status;

    default:
        break;
    }

    Irp->IoStatus.Status = status;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI
DkPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PDK_DEVICE device = (PDK_DEVICE)DeviceObject->DeviceExtension;

    if (device->LowerDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(device->LowerDevice, Irp);
    }
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* AddDevice / entry                                                  */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
DkAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PDK_DEVICE device;
    NTSTATUS status;

    if (g_DkCount >= DK_MAX_DISKS) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    device = &g_Dk[g_DkCount];

    status = IoCreateDevice(DriverObject, sizeof(DK_DEVICE), NULL,
                            FILE_DEVICE_DISK, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    device->Self = deviceObject;
    device->DiskNumber = g_DkCount;
    deviceObject->DeviceExtension = device;

    /* disk.sys attaches BELOW classpnp, which is the reverse of the usual
     * pattern; the class library is already in the stack. */
    device->LowerDevice = IoAttachDeviceToDeviceStack(deviceObject, Pdo);
    if (device->LowerDevice == NULL) {
        IoDeleteDevice(deviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    DkBuildName(device, device->DiskNumber);
    (VOID)IoCreateSymbolicLink(&device->DeviceName, &device->DeviceName);

    /* The storage stack is deep; callouts may need more stack. */
    (VOID)KeExpandKernelStackAndCalloutEx;
    (VOID)IoSetHardErrorOrVerifyDevice;
    (VOID)&DkShouldForceUnitAccess;

    g_DkCount++;
    deviceObject->Flags |= DO_DIRECT_IO;
    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(g_Dk, sizeof(g_Dk));
    g_DkCount = 0;

    DriverObject->DriverExtension->AddDevice = DkAddDevice;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = DkPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = DkPassThrough;
    DriverObject->MajorFunction[IRP_MJ_READ] = DkPassThrough;
    DriverObject->MajorFunction[IRP_MJ_WRITE] = DkPassThrough;
    DriverObject->MajorFunction[IRP_MJ_PNP] = DkPnpDispatch;
    return STATUS_SUCCESS;
}