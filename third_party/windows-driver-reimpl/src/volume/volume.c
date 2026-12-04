/*
 * volume.c — Clean-room C reimplementation of Microsoft's volume.sys
 *            (x64, analyzed from Windows 11 24H2/25H2 shipping binary)
 *
 * Methodology: black-box static analysis only (objdump). No Microsoft source
 * or decompiler output used. Evidence: ../../analysis/volume_analysis.md
 *
 * What the driver is: despite the name, this is NOT the volume class driver
 * (that role moved to volmgr/volmgrx). volume.sys is a tiny upper-filter
 * shim (~0x560 bytes of code) sitting in the volume device stack whose real
 * job is tracking dump/paging-file usage so the stack's power-pagability can
 * be toggled safely.
 *
 * Observed behavior contract:
 *  - DriverEntry: AddDevice + all 28 major functions = pass-down, except
 *    IRP_MJ_PNP which has its own handler; DriverUnload is a no-op.
 *  - AddDevice: IoCreateDevice(ext=0x18, unnamed, type=0x2D,
 *    FILE_DEVICE_SECURE_OPEN), attaches to the stack, extension holds
 *    {Self, LowerDevice, UsageCount}; inherits DeviceType from the lower
 *    device, sets DO_VERIFY_VOLUME(0x10), merges the lower device's
 *    DO_POWER_PAGABLE|DO_POWER_INRUSH (0x6000) and the PDO's
 *    DeviceCharacteristics & 0x5010F, clears DO_DEVICE_INITIALIZING.
 *  - Pass-down default: IoSkipCurrentIrpStackLocation + IofCallDriver.
 *  - IRP_MN_START_DEVICE: IoForwardIrpSynchronously, then completes the IRP
 *    with the status the lower stack left in it.
 *  - IRP_MN_REMOVE_DEVICE: pass down, IoDetachDevice, IoDeleteDevice.
 *  - IRP_MN_SURPRISE_REMOVAL: plain pass-down.
 *  - IRP_MN_DEVICE_USAGE_NOTIFICATION: forward synchronously; on success,
 *    when Parameters.UsageNotification.Type == 1 (dump file):
 *      On= TRUE  -> interlocked increment of UsageCount; on 0->1 transition
 *                   clear DO_POWER_PAGABLE (stack must stay resident)
 *      On=FALSE  -> interlocked decrement; on 1->0 transition set it back
 *  - All other PNP minors: plain pass-down.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_NO_SUCH_DEVICE
#define STATUS_NO_SUCH_DEVICE ((NTSTATUS)0xC000000EL)
#endif
#ifndef DO_VERIFY_VOLUME
#define DO_VERIFY_VOLUME 0x00000010u
#endif

#define VOLUME_FILTER_DEVICE_TYPE 0x0000002Du   /* observed DeviceType 0x2D */
#define VOLUME_EXT_SIZE           0x18
#define USAGE_TYPE_DUMP_FILE      1             /* observed: Type==1 gate */
#define POWER_PAGABLE_BIT         0x0D          /* DO_POWER_PAGABLE = 1<<13 */

typedef struct _VF_EXTENSION {
    PDEVICE_OBJECT Self;          /* +0x00 */
    PDEVICE_OBJECT LowerDevice;   /* +0x08 */
    LONG           UsageCount;    /* +0x10 interlocked dump/paging user count */
    LONG           Pad14;
} VF_EXTENSION, *PVF_EXTENSION;

static NTSTATUS
VfComplete(_In_ PIRP Irp, _In_ NTSTATUS Status)
{
    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* Default for every major function: pass down the stack. */
static NTSTATUS NTAPI
VfPassDown(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PVF_EXTENSION ext = (PVF_EXTENSION)DeviceObject->DeviceExtension;

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(ext->LowerDevice, Irp);
}

static VOID NTAPI
VfUnload(_In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
}

/* IRP_MN_REMOVE_DEVICE: pass down, detach, delete. */
static NTSTATUS
VfRemoveDevice(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PVF_EXTENSION ext = (PVF_EXTENSION)DeviceObject->DeviceExtension;
    NTSTATUS status;

    IoSkipCurrentIrpStackLocation(Irp);
    status = IofCallDriver(ext->LowerDevice, Irp);
    IoDetachDevice(ext->LowerDevice);
    IoDeleteDevice(ext->Self);
    return status;
}

/* IRP_MN_DEVICE_USAGE_NOTIFICATION: forward synchronously, then toggle
 * DO_POWER_PAGABLE on the first/last dump-file user (observed 0x6220). */
static NTSTATUS
VfUsageNotification(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PVF_EXTENSION ext = (PVF_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    IoForwardIrpSynchronously(ext->LowerDevice, Irp);
    status = Irp->IoStatus.Status;

    if (NT_SUCCESS(status) &&
        sp->Parameters.UsageNotification.Type == USAGE_TYPE_DUMP_FILE) {
        /* MinGW names the flag byte "InPath" where the WDK calls it "InUse";
         * same byte, same meaning (observed offsets: flag +0x00, Type +0x08). */
        if (sp->Parameters.UsageNotification.InPath) {
            LONG previous = InterlockedIncrement(&ext->UsageCount) - 1;
            if (previous + 1 == 1) {
                /* first user: the stack must no longer be paged out */
                DeviceObject->Flags &= ~DO_POWER_PAGABLE;
            }
        } else {
            LONG previous = InterlockedDecrement(&ext->UsageCount) + 1;
            if (previous == 1) {
                /* last user gone: restore pagability */
                DeviceObject->Flags |= DO_POWER_PAGABLE;
            }
        }
    }

    return VfComplete(Irp, status);
}

static NTSTATUS NTAPI
VfPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PVF_EXTENSION ext = (PVF_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    switch (sp->MinorFunction) {
    case IRP_MN_START_DEVICE:
        /* Forward and wait; complete with whatever the lower stack left. */
        IoForwardIrpSynchronously(ext->LowerDevice, Irp);
        status = Irp->IoStatus.Status;
        return VfComplete(Irp, status);

    case IRP_MN_REMOVE_DEVICE:
        return VfRemoveDevice(DeviceObject, Irp);

    case IRP_MN_DEVICE_USAGE_NOTIFICATION:
        return VfUsageNotification(DeviceObject, Irp);

    case IRP_MN_SURPRISE_REMOVAL:
    default:
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(ext->LowerDevice, Irp);
    }
}

static NTSTATUS NTAPI
VfAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    PDEVICE_OBJECT dev = NULL;
    PVF_EXTENSION ext;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject,
                            VOLUME_EXT_SIZE,
                            NULL,
                            VOLUME_FILTER_DEVICE_TYPE,
                            FILE_DEVICE_SECURE_OPEN,
                            FALSE,
                            &dev);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    ext = (PVF_EXTENSION)dev->DeviceExtension;
    RtlZeroMemory(ext, sizeof(*ext));

    ext->LowerDevice = IoAttachDeviceToDeviceStack(dev, PhysicalDeviceObject);
    if (ext->LowerDevice == NULL) {
        IoDeleteDevice(dev);
        return STATUS_NO_SUCH_DEVICE;
    }
    ext->Self = dev;

    /* Inherit the lower device's type and power flags; mark verify-volume. */
    dev->DeviceType = ext->LowerDevice->DeviceType;
    dev->Flags |= DO_VERIFY_VOLUME;
    dev->Flags |= (ext->LowerDevice->Flags & (DO_POWER_PAGABLE | DO_POWER_INRUSH));
    dev->Characteristics |= (PhysicalDeviceObject->Characteristics & 0x5010F);
    dev->Flags &= ~DO_DEVICE_INITIALIZING;

    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    ULONG i;

    UNREFERENCED_PARAMETER(RegistryPath);

    DriverObject->DriverExtension->AddDevice = VfAddDevice;
    for (i = 0; i < IRP_MJ_MAXIMUM_FUNCTION + 1; i++) {
        DriverObject->MajorFunction[i] = VfPassDown;
    }
    DriverObject->MajorFunction[IRP_MJ_PNP] = VfPnpDispatch;
    DriverObject->DriverUnload = VfUnload;

    return STATUS_SUCCESS;
}
