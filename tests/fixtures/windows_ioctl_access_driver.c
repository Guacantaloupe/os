/*
 * WDM IOCTL access/method verification fixture (OS-authored, not a stock driver).
 * Imports only IoCreateDevice, IoDeleteDevice, IofCompleteRequest from ntoskrnl.exe.
 *
 * CTL_CODE formula (Microsoft WDK winioctl.h / wdm.h):
 *   ((DeviceType) << 16) | ((Access) << 14) | ((Function) << 2) | (Method)
 * Method occupies bits 0..1 (mask 0x03); Access occupies bits 14..15.
 */

#include <ntddk.h>

#define ACC_IOCTL_CODE(dt, fn, method, access) \
    (((dt) << 16) | ((access) << 14) | ((fn) << 2) | (method))

#define IOCTL_ACC_STATS \
    ACC_IOCTL_CODE(FILE_DEVICE_UNKNOWN, 0xB00, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_ACC_XOR_READ \
    ACC_IOCTL_CODE(FILE_DEVICE_UNKNOWN, 0xB01, METHOD_BUFFERED, FILE_READ_ACCESS)
#define IOCTL_ACC_XOR_WRITE \
    ACC_IOCTL_CODE(FILE_DEVICE_UNKNOWN, 0xB01, METHOD_BUFFERED, FILE_WRITE_ACCESS)
#define IOCTL_ACC_XOR_RW \
    ACC_IOCTL_CODE(FILE_DEVICE_UNKNOWN, 0xB01, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)

#define ACC_MAGIC 0x49414343UL

typedef struct _ACC_EXT {
    ULONG Magic;
    ULONG NonStatsCount;
    ULONG LastNonStatsCode;
    ULONG UnexpectedMethodCount;
} ACC_EXT, *PACC_EXT;

static PDEVICE_OBJECT g_acc_device = NULL;

static VOID acc_complete(PIRP Irp, NTSTATUS status, ULONG_PTR info) {
    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = info;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
}

static NTSTATUS acc_create_close(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    (void)DeviceObject;
    if (!Irp) return STATUS_INVALID_PARAMETER;
    acc_complete(Irp, STATUS_SUCCESS, 0);
    return STATUS_SUCCESS;
}

static NTSTATUS acc_ioctl(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    PIO_STACK_LOCATION stack;
    PACC_EXT ext;
    ULONG code, in_bytes, out_bytes;
    volatile ULONG *w;
    volatile UCHAR *buf;
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR info = 0;
    ULONG i;

    if (!DeviceObject || !Irp) return STATUS_INVALID_PARAMETER;
    ext = (PACC_EXT)DeviceObject->DeviceExtension;
    if (!ext || ext->Magic != ACC_MAGIC) return STATUS_INVALID_DEVICE_REQUEST;

    stack = IoGetCurrentIrpStackLocation(Irp);
    code = stack->Parameters.DeviceIoControl.IoControlCode;
    in_bytes = stack->Parameters.DeviceIoControl.InputBufferLength;
    out_bytes = stack->Parameters.DeviceIoControl.OutputBufferLength;
    buf = (volatile UCHAR *)Irp->AssociatedIrp.SystemBuffer;

    if (code == IOCTL_ACC_STATS) {
        if (out_bytes < 32U) {
            status = STATUS_BUFFER_TOO_SMALL;
        } else if (!buf) {
            status = STATUS_INVALID_PARAMETER;
        } else {
            w = (volatile ULONG *)buf;
            w[0] = ACC_MAGIC;
            w[1] = ext->NonStatsCount;
            w[2] = ext->LastNonStatsCode;
            w[3] = ext->UnexpectedMethodCount;
            for (i = 4; i < 8; ++i) w[i] = 0;
            status = STATUS_SUCCESS;
            info = 32;
        }
        acc_complete(Irp, status, info);
        return status;
    }

    /* Non-buffered methods must never treat SystemBuffer as a user buffer. */
    if ((code & 3UL) != METHOD_BUFFERED) {
        ext->UnexpectedMethodCount = ext->UnexpectedMethodCount + 1U;
        acc_complete(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    ext->NonStatsCount = ext->NonStatsCount + 1U;
    ext->LastNonStatsCode = code;

    if (code == IOCTL_ACC_XOR_READ || code == IOCTL_ACC_XOR_WRITE || code == IOCTL_ACC_XOR_RW) {
        ULONG expected_access = (code >> 14U) & 3UL;
        UCHAR mask = (expected_access == 1UL) ? 0x33U : (expected_access == 2UL ? 0x77U : 0x55U);
        if (!buf || in_bytes != 8U || out_bytes < 8U) {
            status = STATUS_INVALID_PARAMETER;
        } else {
            for (i = 0; i < 8U; ++i) buf[i] = (UCHAR)(buf[i] ^ mask);
            status = STATUS_SUCCESS;
            info = 8U;
        }
    } else {
        status = STATUS_INVALID_DEVICE_REQUEST;
        info = 0;
    }
    acc_complete(Irp, status, info);
    return status;
}

static VOID acc_unload(PDRIVER_OBJECT DriverObject) {
    if (DriverObject && DriverObject->DeviceObject)
        IoDeleteDevice(DriverObject->DeviceObject);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath) {
    PDEVICE_OBJECT dev = NULL;
    PACC_EXT ext;
    NTSTATUS status;
    (void)RegistryPath;
    if (!DriverObject) return STATUS_INVALID_PARAMETER;
    status = IoCreateDevice(DriverObject, (ULONG)sizeof(ACC_EXT), NULL,
                            FILE_DEVICE_UNKNOWN, 0, FALSE, &dev);
    if (!NT_SUCCESS(status) || !dev) return status;
    ext = (PACC_EXT)dev->DeviceExtension;
    if (!ext) {
        IoDeleteDevice(dev);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    ext->Magic = ACC_MAGIC;
    ext->NonStatsCount = 0;
    ext->LastNonStatsCode = 0;
    ext->UnexpectedMethodCount = 0;
    DriverObject->DriverUnload = acc_unload;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = acc_create_close;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = acc_create_close;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = acc_ioctl;
    g_acc_device = dev;
    return STATUS_SUCCESS;
}
