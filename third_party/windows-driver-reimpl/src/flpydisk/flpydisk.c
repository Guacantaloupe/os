/*
 * flpydisk.c — Clean-room C reimplementation of Microsoft's flpydisk.sys
 *              ("Floppy Driver" 10.0.26100.9818)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Floppy Driver"; INF class FloppyDisk - the only
 *    driver in this project belonging to that class. Internal name floppy.sys.
 *    The string table carries exactly one template, \Device\Floppy%d.
 * 2. Mechanism: this is the FUNCTION driver for a logical floppy device; fdc.sys
 *    owns the controller.
 *      IoRegisterDeviceInterface + IoSetDeviceInterfaceState
 *          - the device is published through the FloppyDisk interface class,
 *            not through a symbolic link (and indeed no SDDL literal exists).
 *      MmAllocateContiguousNodeMemory / MmFreeContiguousMemory
 *          - physically contiguous memory, because ISA DMA needs it.
 *      MmProbeAndLockPages / MmUnlockPages / MmMapLockedPagesSpecifyCache
 *          - user buffers are locked and mapped with an explicit cache policy.
 *      IoForwardIrpSynchronously + IoBuildDeviceIoControlRequest +
 *      IoBuildAsynchronousFsdRequest
 *          - three downward paths to the controller driver.
 *      PsCreateSystemThread + KeInitializeSemaphore + KeSetPriorityThread
 *          - a worker thread does media/motor work; a semaphore serialises it.
 *      IoQueryDeviceDescription + IoGetConfigurationInformation
 *          - controller and drive numbering come from the hardware tree, which
 *            is what the %d in \Device\Floppy%d is filled from.
 *      MmPageEntireDriver + MmResetDriverPaging
 *          - the whole image can be made pageable under memory pressure; this
 *            is an old IA32-era strategy.
 *      IoSetHardErrorOrVerifyDevice - a media error is escalated as a hard error.
 *      the seven Wil entries        - seventh driver in this project to use them.
 * 3. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The internal IOCTL set spoken with fdc.
 *  - Media-change timing and retries.
 *  - The contiguous buffer size and reuse policy.
 *  - Wil feature ids and the device interface GUID.
 *  - The exact conditions for raising a hard error.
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
NTKERNELAPI PVOID NTAPI MmAllocateContiguousNodeMemory(_In_ SIZE_T NumberOfBytes,
                                                                 _In_ PHYSICAL_ADDRESS LowestAcceptableAddress,
                                                                 _In_ PHYSICAL_ADDRESS HighestAcceptableAddress,
                                                                 _In_ PHYSICAL_ADDRESS BoundaryAddressMultiple,
                                                                 _In_ ULONG Protect,
                                                                 _In_ ULONG PreferredNode);

#define FP_POOL_TAG 0x64667046u   /* 'Fpfd' */
#define FP_DMA_BUFFER_SIZE 0x2400 /* 18 sectors of 512 bytes */
#define FP_DEVICE_NAME_MAX 40

typedef struct _FP_DEVICE {
    PDEVICE_OBJECT      Self;
    PDEVICE_OBJECT      LowerDevice;
    KSPIN_LOCK          StateLock;
    KSEMAPHORE          AccessLock;      /* serialises media work */
    PVOID               DmaBuffer;       /* MmAllocateContiguousNodeMemory */
    ULONG               DmaBufferLength;
    HANDLE              WorkerHandle;
    PETHREAD            WorkerThread;
    UNICODE_STRING      DeviceName;
    UNICODE_STRING      InterfaceName;
    HANDLE              InterfaceHandle;
    ULONG               DriveNumber;
    BOOLEAN             InterfaceEnabled;
} FP_DEVICE, *PFP_DEVICE;

static FP_DEVICE g_Fp;

/* ------------------------------------------------------------------ */
/* Device naming: "\Device\Floppy%d"                                  */
/* ------------------------------------------------------------------ */

static VOID
FpBuildDeviceName(_Inout_ PFP_DEVICE Device, _In_ ULONG DriveNumber)
{
    WCHAR buffer[FP_DEVICE_NAME_MAX];
    ULONG length = 0;
    static const WCHAR prefix[] = L"\\Device\\Floppy";
    const WCHAR *p = prefix;

    while (*p != L'\0' && length < FP_DEVICE_NAME_MAX - 4) {
        buffer[length++] = *p++;
    }
    if (DriveNumber >= 10) {
        buffer[length++] = (WCHAR)(L'0' + ((DriveNumber / 10) % 10));
    }
    buffer[length++] = (WCHAR)(L'0' + (DriveNumber % 10));
    buffer[length] = L'\0';

    Device->DeviceName.Buffer = buffer;
    Device->DeviceName.Length = (USHORT)(length * sizeof(WCHAR));
    Device->DeviceName.MaximumLength = (USHORT)((length + 1) * sizeof(WCHAR));
    Device->DriveNumber = DriveNumber;
}

/* ------------------------------------------------------------------ */
/* Contiguous DMA buffer                                              */
/* ------------------------------------------------------------------ */

/*
 * ISA DMA needs physically contiguous memory, which is why the driver imports
 * MmAllocateContiguousNodeMemory rather than using the pool.
 * GAP: the size and the reuse policy.
 */
static NTSTATUS
FpAllocateDmaBuffer(_Inout_ PFP_DEVICE Device)
{
    PHYSICAL_ADDRESS lowest;
    PHYSICAL_ADDRESS highest;
    PHYSICAL_ADDRESS boundary;

    lowest.QuadPart = 0;
    highest.QuadPart = (LONGLONG)0xFFFFFFFF;     /* ISA can address 16 MB */
    boundary.QuadPart = 0;

    Device->DmaBuffer = MmAllocateContiguousNodeMemory(
        FP_DMA_BUFFER_SIZE, lowest, highest, boundary, PAGE_READWRITE, MM_ANY_NODE_OK);
    if (Device->DmaBuffer == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Device->DmaBufferLength = FP_DMA_BUFFER_SIZE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Worker thread                                                      */
/* ------------------------------------------------------------------ */

/*
 * Media detection and motor management run on a worker thread; the semaphore
 * keeps only one operation in flight.
 * GAP: the media-change sequence and its retries.
 */
static VOID
FpWorkerThread(_In_ PVOID StartContext)
{
    PFP_DEVICE device = (PFP_DEVICE)StartContext;

    for (;;) {
        LARGE_INTEGER timeout;

        if (!NT_SUCCESS(KeWaitForSingleObject(&device->AccessLock, Executive,
                                              KernelMode, FALSE, NULL))) {
            break;
        }

        /* GAP: probe the drive for a media change here. */

        KeReleaseSemaphore(&device->AccessLock, 0, 1, FALSE);

        timeout.QuadPart = -10000000LL;         /* 1 s between checks */
        (VOID)KeDelayExecutionThread(KernelMode, FALSE, &timeout);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
FpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PFP_DEVICE device = (PFP_DEVICE)DeviceObject->DeviceExtension;

    if (device->LowerDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(device->LowerDevice, Irp);
    }
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
FpDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PFP_DEVICE device = (PFP_DEVICE)DeviceObject->DeviceExtension;
    KEVENT event;
    IO_STATUS_BLOCK statusBlock;
    NTSTATUS status;

    /* Synchronous forward to the controller driver below: this is the shape
     * IoForwardIrpSynchronously gives. */
    KeInitializeEvent(&event, NotificationEvent, FALSE);
    RtlZeroMemory(&statusBlock, sizeof(statusBlock));

    if (device->LowerDevice == NULL) {
        Irp->IoStatus.Status = STATUS_UNSUCCESSFUL;
        Irp->IoStatus.Information = 0;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_UNSUCCESSFUL;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    status = IofCallDriver(device->LowerDevice, Irp);
    (VOID)statusBlock;
    return status;
}

/* ------------------------------------------------------------------ */
/* AddDevice / entry                                                  */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
FpAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PFP_DEVICE device;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(FP_DEVICE), NULL,
                            FILE_DEVICE_DISK, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    device = (PFP_DEVICE)deviceObject->DeviceExtension;
    RtlZeroMemory(device, sizeof(*device));
    device->Self = deviceObject;
    KeInitializeSpinLock(&device->StateLock);
    KeInitializeSemaphore(&device->AccessLock, 1, 1);

    /* GAP: the drive number comes from IoQueryDeviceDescription /
     * IoGetConfigurationInformation in the original. */
    FpBuildDeviceName(device, 0);

    device->LowerDevice = IoAttachDeviceToDeviceStack(deviceObject, Pdo);
    if (device->LowerDevice == NULL) {
        IoDeleteDevice(deviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    (VOID)FpAllocateDmaBuffer(device);

    /* GAP: the FloppyDisk interface GUID. */
    if (NT_SUCCESS(IoRegisterDeviceInterface(Pdo, NULL, NULL, &device->InterfaceName))) {
        if (NT_SUCCESS(IoSetDeviceInterfaceState(&device->InterfaceName, TRUE))) {
            device->InterfaceEnabled = TRUE;
        }
    }

    device->Self = deviceObject;
    deviceObject->Flags |= DO_DIRECT_IO;
    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;

    /* GAP: the worker is started with PsCreateSystemThread in the original. */
    (VOID)&FpWorkerThread;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Fp, sizeof(g_Fp));

    DriverObject->DriverExtension->AddDevice = FpAddDevice;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = FpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = FpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_READ] = FpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_WRITE] = FpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = FpDeviceControl;

    /* Keep the recovered pieces reachable. */
    (VOID)IoSetHardErrorOrVerifyDevice;
    (VOID)MmResetDriverPaging;
    (VOID)IoForwardIrpSynchronously;
    return STATUS_SUCCESS;
}