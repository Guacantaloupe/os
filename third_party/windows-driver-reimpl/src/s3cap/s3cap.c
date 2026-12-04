/*
 * s3cap.c — Clean-room C reimplementation of Microsoft's vms3cap.sys
 *           (x64, analyzed from Windows 11 24H2/25H2 build 10.0.26100.1150)
 *
 * Methodology: black-box static analysis only (objdump). No Microsoft source
 * or decompiler output used. Evidence: ../../analysis/s3cap_analysis.md
 *
 * What the driver is: the Microsoft S3 Emulated Device Cap driver — a
 * capability stub. Its entire function is to *be bound* to the emulated S3
 * device: the original contains exactly two business functions —
 *   DriverEntry: WdfDriverCreate(EvtDriverDeviceAdd = 0x7010, pool tag 'vS3W')
 *   EvtDriverDeviceAdd: WdfDeviceCreate(&DeviceInit, NULL attributes, &out)
 * — no device interface, no queues, no IOCTLs, no callbacks, no unload.
 *
 * Reproduced in plain WDM: an unnamed FDO attached to the stack, default
 * forwards. Pool tag 'vS3W' (0x57335376) observed; the WDM translation
 * performs no pool allocations.
 *
 * KMDF/FxStub boilerplate and CRT noise are omitted per project methodology.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_NO_SUCH_DEVICE
#define STATUS_NO_SUCH_DEVICE ((NTSTATUS)0xC000000EL)
#endif

#define S3CAP_POOL_TAG 0x57335376u   /* 'vS3W' observed (no allocations made) */

static NTSTATUS NTAPI
S3capPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PDEVICE_OBJECT lower = (PDEVICE_OBJECT)DeviceObject->DeviceExtension;

    if (IoGetCurrentIrpStackLocation(Irp)->MinorFunction == IRP_MN_REMOVE_DEVICE) {
        NTSTATUS status;
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(lower, Irp);
        IoDetachDevice(lower);
        IoDeleteDevice(DeviceObject);
        return status;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(lower, Irp);
}

static NTSTATUS NTAPI
S3capPowerDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PDEVICE_OBJECT lower = (PDEVICE_OBJECT)DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(lower, Irp);
}

static NTSTATUS NTAPI
S3capCreateClose(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
S3capAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    PDEVICE_OBJECT dev = NULL;
    PDEVICE_OBJECT *lower;
    NTSTATUS status;

    /* Observed: WdfDeviceCreate with NULL attributes (KMDF defaults:
     * FILE_DEVICE_UNKNOWN + FILE_DEVICE_SECURE_OPEN, unnamed). */
    status = IoCreateDevice(DriverObject, sizeof(PDEVICE_OBJECT), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &dev);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    lower = (PDEVICE_OBJECT *)dev->DeviceExtension;
    *lower = IoAttachDeviceToDeviceStack(dev, PhysicalDeviceObject);
    if (*lower == NULL) {
        IoDeleteDevice(dev);
        return STATUS_NO_SUCH_DEVICE;
    }

    dev->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    DriverObject->MajorFunction[IRP_MJ_CREATE] = S3capCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = S3capCreateClose;
    DriverObject->MajorFunction[IRP_MJ_PNP] = S3capPnpDispatch;
    DriverObject->MajorFunction[IRP_MJ_POWER] = S3capPowerDispatch;
    DriverObject->DriverExtension->AddDevice = S3capAddDevice;

    return STATUS_SUCCESS;
}
