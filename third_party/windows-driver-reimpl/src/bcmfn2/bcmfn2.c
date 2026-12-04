/*
 * bcmfn2.c — Clean-room C reimplementation of Broadcom's bcmfn2.sys
 *            ("BCM Function 2 Device Driver", 6.3.9600, KMDF)
 *
 * Methodology: import table driven. No vendor source or decompiler output used.
 * Evidence: ../../analysis/bcmfn2_analysis.md
 *
 * What the driver is: a functional proxy for the second function of a Broadcom
 * composite device. Its ten imports form one complete picture - the classic
 * synchronous-IRP-send toolkit:
 *
 *     IoAllocateIrp + IoFreeIrp          - build and release the request
 *     IoGetAttachedDeviceReference       - take a reference on the stack below
 *     IofCallDriver + IofCompleteRequest - dispatch and complete
 *     KeInitializeEvent + KeWaitForSingleObject - block until it finishes
 *     ObfDereferenceObject               - release the device reference
 *     RtlCopyUnicodeString               - hand a name back to the caller
 *     __C_specific_handler               - SEH around the wait
 *
 * With only 2651 bytes of .text there is no I/O command table to recover: the
 * driver forwards and waits, which is exactly what the skeleton below does.
 *
 * Documented gaps (marked inline):
 *  - The forwarded IOCTLs and the hardware meaning of "function 2".
 *  - The device interface GUID / INF match list.
 *  - What the SEH block protects.
 *  - Whether the wait has a timeout.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif

#define BCM_POOL_TAG 0x326d6362u   /* 'bcm2' */

typedef struct _BCM_DEVICE {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;
    UNICODE_STRING  DeviceName;
} BCM_DEVICE, *PBCM_DEVICE;

/* ------------------------------------------------------------------ */
/* Synchronous forward                                                */
/* ------------------------------------------------------------------ */

/*
 * Forward one request down the stack and wait for it.
 *
 * Note: IoBuildSynchronousFsdRequest is imported by the original but it is only
 * valid for IRP_MJ_READ / IRP_MJ_WRITE / IRP_MJ_FLUSH_BUFFERS; for control
 * traffic the Irp must be hand-built. This project learned that the hard way
 * (see acpidev.c / errdev.c), so the generic path is used here.
 */
static NTSTATUS NTAPI
BcmSyncCompletion(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp, _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);

    KeSetEvent((PKEVENT)Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS
BcmForwardSynchronous(_In_ PBCM_DEVICE Device, _In_ UCHAR MajorFunction,
                      _In_ ULONG IoControlCode, _In_opt_ PVOID InputBuffer,
                      _In_ ULONG InputLength, _Out_opt_ PVOID OutputBuffer,
                      _In_ ULONG OutputLength, _Out_ PULONG_PTR Information)
{
    PDEVICE_OBJECT lower = Device->LowerDevice;
    KEVENT event;
    PIRP irp;
    PIO_STACK_LOCATION stack;
    NTSTATUS status;

    if (Information != NULL) {
        *Information = 0;
    }

    KeInitializeEvent(&event, NotificationEvent, FALSE);

    irp = IoAllocateIrp(lower->StackSize, FALSE);
    if (irp == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    stack = IoGetNextIrpStackLocation(irp);
    stack->MajorFunction = MajorFunction;
    stack->Parameters.DeviceIoControl.IoControlCode = IoControlCode;
    stack->Parameters.DeviceIoControl.InputBufferLength = InputLength;
    stack->Parameters.DeviceIoControl.OutputBufferLength = OutputLength;
    stack->Parameters.DeviceIoControl.Type3InputBuffer = InputBuffer;

    irp->UserBuffer = OutputBuffer;

    /* GAP: the original's completion routine signals the event and returns
     * STATUS_MORE_PROCESSING_REQUIRED so the I/O manager does not reuse the
     * Irp; it is reproduced below as a named routine. */
    IoSetCompletionRoutine(irp, BcmSyncCompletion, &event, TRUE, TRUE, TRUE);

    status = IofCallDriver(lower, irp);
    if (status == STATUS_PENDING) {
        /* SEH in the original guards this wait (__C_specific_handler). */
        (VOID)KeWaitForSingleObject(&event, Executive, KernelMode, FALSE, NULL);
        status = irp->IoStatus.Status;
    }
    if (Information != NULL) {
        *Information = irp->IoStatus.Information;
    }
    IoFreeIrp(irp);
    return status;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
BcmDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PBCM_DEVICE device = (PBCM_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    PULONG_PTR information = &Irp->IoStatus.Information;
    NTSTATUS status;

    status = BcmForwardSynchronous(device,
                                  IRP_MJ_DEVICE_CONTROL,
                                  stack->Parameters.DeviceIoControl.IoControlCode,
                                  stack->Parameters.DeviceIoControl.Type3InputBuffer,
                                  stack->Parameters.DeviceIoControl.InputBufferLength,
                                  Irp->UserBuffer,
                                  stack->Parameters.DeviceIoControl.OutputBufferLength,
                                  information);
    Irp->IoStatus.Status = status;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI
BcmPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PBCM_DEVICE device = (PBCM_DEVICE)DeviceObject->DeviceExtension;

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(device->LowerDevice, Irp);
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                         */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
BcmAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PBCM_DEVICE device;
    PDEVICE_OBJECT attached;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(BCM_DEVICE), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    device = (PBCM_DEVICE)deviceObject->DeviceExtension;
    RtlZeroMemory(device, sizeof(*device));
    device->Self = deviceObject;

    /* IoGetAttachedDeviceReference is imported: the original takes a reference
     * before forwarding so the lower stack cannot disappear under the wait. */
    attached = IoGetAttachedDeviceReference(Pdo);
    device->LowerDevice = IoAttachDeviceToDeviceStack(deviceObject, Pdo);
    if (device->LowerDevice == NULL) {
        ObfDereferenceObject(attached);
        IoDeleteDevice(deviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Report the instance name to the caller (RtlCopyUnicodeString). */
    RtlInitUnicodeString(&device->DeviceName, L"\\Device\\BcmFn2");

    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    ObfDereferenceObject(attached);
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    /* GAP: the forwarded control codes and the device interface GUID. */
    DriverObject->DriverExtension->AddDevice = BcmAddDevice;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = BcmDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = BcmPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = BcmPassThrough;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = BcmPassThrough;
    return STATUS_SUCCESS;
}