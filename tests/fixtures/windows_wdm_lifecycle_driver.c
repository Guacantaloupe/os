/*
 * OS Windows-compatibility WDM lifecycle fixture (OS-authored, not a stock driver).
 *
 * Built with the MinGW-w64 DDK headers against ntoskrnl import library into a
 * real PE32+ AMD64 Native-subsystem image. It imports only:
 *   IoCreateDevice, IoDeleteDevice, IofCompleteRequest.
 *
 * It exercises a named guest-local device with a non-zero DeviceExtension,
 * CREATE/CLEANUP/CLOSE/DEVICE_CONTROL dispatch, buffered IOCTL success and
 * error paths, and DriverUnload -> IoDeleteDevice. DriverUnload fail-stops the
 * guest (null write) unless orderly stop already delivered exactly one CLEANUP
 * and one CLOSE for the held session and unlinked no other device.
 */

#include <ntddk.h>

#define KWDM_DEVICE_EXTENSION_MAGIC 0x4B57444DU
#define KWDM_IOCTL_XOR_MASK 0xA5U

#define IOCTL_KWDM_ECHO \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x901, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_KWDM_INFO \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x902, METHOD_BUFFERED, FILE_ANY_ACCESS)

typedef struct _KWDM_DEVICE_EXTENSION {
    ULONG Magic;
    ULONG CreateCount;
    ULONG CleanupCount;
    ULONG CloseCount;
    ULONG IoctlCount;
    ULONG Reserved;
} KWDM_DEVICE_EXTENSION, *PKWDM_DEVICE_EXTENSION;

static WCHAR g_device_name_buffer[] = L"\\Device\\KimiWdmLife";
static PDEVICE_OBJECT g_device = NULL;

static void kwdm_fail_stop(void) {
    volatile ULONG *bad = (volatile ULONG *)(ULONG_PTR)0;
    *bad = 0xDEADBEEFUL;
    for (;;) {
    }
}

static VOID kwdm_complete(PIRP Irp, NTSTATUS status, ULONG_PTR information) {
    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = information;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
}

static NTSTATUS kwdm_create(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    PKWDM_DEVICE_EXTENSION ext;
    if (!DeviceObject || !Irp) return STATUS_INVALID_PARAMETER;
    ext = (PKWDM_DEVICE_EXTENSION)DeviceObject->DeviceExtension;
    if (!ext || ext->Magic != KWDM_DEVICE_EXTENSION_MAGIC)
        return STATUS_INVALID_DEVICE_REQUEST;
    ext->CreateCount = ext->CreateCount + 1U;
    kwdm_complete(Irp, STATUS_SUCCESS, 0);
    return STATUS_SUCCESS;
}

static NTSTATUS kwdm_cleanup(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    PKWDM_DEVICE_EXTENSION ext;
    if (!DeviceObject || !Irp) return STATUS_INVALID_PARAMETER;
    ext = (PKWDM_DEVICE_EXTENSION)DeviceObject->DeviceExtension;
    if (!ext || ext->Magic != KWDM_DEVICE_EXTENSION_MAGIC)
        return STATUS_INVALID_DEVICE_REQUEST;
    ext->CleanupCount = ext->CleanupCount + 1U;
    kwdm_complete(Irp, STATUS_SUCCESS, 0);
    return STATUS_SUCCESS;
}

static NTSTATUS kwdm_close(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    PKWDM_DEVICE_EXTENSION ext;
    if (!DeviceObject || !Irp) return STATUS_INVALID_PARAMETER;
    ext = (PKWDM_DEVICE_EXTENSION)DeviceObject->DeviceExtension;
    if (!ext || ext->Magic != KWDM_DEVICE_EXTENSION_MAGIC)
        return STATUS_INVALID_DEVICE_REQUEST;
    ext->CloseCount = ext->CloseCount + 1U;
    kwdm_complete(Irp, STATUS_SUCCESS, 0);
    return STATUS_SUCCESS;
}

static NTSTATUS kwdm_device_control(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    PIO_STACK_LOCATION stack;
    PKWDM_DEVICE_EXTENSION ext;
    ULONG control_code;
    ULONG input_bytes;
    ULONG output_bytes;
    volatile ULONG *out_words;
    volatile UCHAR *bytes;
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR information = 0;
    ULONG i;

    if (!DeviceObject || !Irp) return STATUS_INVALID_PARAMETER;
    ext = (PKWDM_DEVICE_EXTENSION)DeviceObject->DeviceExtension;
    if (!ext || ext->Magic != KWDM_DEVICE_EXTENSION_MAGIC)
        return STATUS_INVALID_DEVICE_REQUEST;
    ext->IoctlCount = ext->IoctlCount + 1U;

    stack = IoGetCurrentIrpStackLocation(Irp);
    control_code = stack->Parameters.DeviceIoControl.IoControlCode;
    input_bytes = stack->Parameters.DeviceIoControl.InputBufferLength;
    output_bytes = stack->Parameters.DeviceIoControl.OutputBufferLength;
    bytes = (volatile UCHAR *)Irp->AssociatedIrp.SystemBuffer;

    if (control_code == IOCTL_KWDM_ECHO) {
        if (!bytes || input_bytes != 16U) {
            status = STATUS_INVALID_PARAMETER;
        } else if (output_bytes < 16U) {
            status = STATUS_BUFFER_TOO_SMALL;
        } else {
            for (i = 0; i < 16U; ++i) bytes[i] = (UCHAR)(bytes[i] ^ KWDM_IOCTL_XOR_MASK);
            status = STATUS_SUCCESS;
            information = 16U;
        }
    } else if (control_code == IOCTL_KWDM_INFO) {
        if (output_bytes < 32U) {
            status = STATUS_BUFFER_TOO_SMALL;
        } else if (!bytes) {
            status = STATUS_INVALID_PARAMETER;
        } else {
            out_words = (volatile ULONG *)bytes;
            out_words[0] = KWDM_DEVICE_EXTENSION_MAGIC;
            out_words[1] = 32U;
            out_words[2] = (ULONG)sizeof(KWDM_DEVICE_EXTENSION);
            out_words[3] = ext->CreateCount;
            out_words[4] = ext->CleanupCount;
            out_words[5] = ext->CloseCount;
            out_words[6] = ext->IoctlCount;
            out_words[7] = DeviceObject->DeviceExtension ? 1U : 0U;
            status = STATUS_SUCCESS;
            information = 32U;
        }
    }

    kwdm_complete(Irp, status, information);
    return status;
}

static VOID kwdm_unload(PDRIVER_OBJECT DriverObject) {
    PDEVICE_OBJECT device = g_device;
    PKWDM_DEVICE_EXTENSION ext;

    if (!DriverObject || !device) kwdm_fail_stop();
    if (DriverObject->DeviceObject != device) kwdm_fail_stop();
    if (device->NextDevice != NULL) kwdm_fail_stop();
    ext = (PKWDM_DEVICE_EXTENSION)device->DeviceExtension;
    if (!ext || ext->Magic != KWDM_DEVICE_EXTENSION_MAGIC) kwdm_fail_stop();
    if (ext->CreateCount != 1U || ext->CleanupCount != 1U ||
        ext->CloseCount != 1U)
        kwdm_fail_stop();

    IoDeleteDevice(device);
    if (DriverObject->DeviceObject != NULL) kwdm_fail_stop();
    g_device = NULL;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath) {
    UNICODE_STRING name;
    PDEVICE_OBJECT device = NULL;
    PKWDM_DEVICE_EXTENSION ext;
    NTSTATUS status;

    if (!DriverObject) return STATUS_INVALID_PARAMETER;
    (void)RegistryPath;
    name.Length = (USHORT)((sizeof(g_device_name_buffer) /
                            sizeof(g_device_name_buffer[0]) - 1U) * 2U);
    name.MaximumLength = (USHORT)sizeof(g_device_name_buffer);
    name.Buffer = g_device_name_buffer;

    status = IoCreateDevice(DriverObject, (ULONG)sizeof(KWDM_DEVICE_EXTENSION),
                            &name, FILE_DEVICE_UNKNOWN, 0, FALSE, &device);
    if (!NT_SUCCESS(status) || !device) return status;

    ext = (PKWDM_DEVICE_EXTENSION)device->DeviceExtension;
    if (!ext) {
        IoDeleteDevice(device);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    ext->Magic = KWDM_DEVICE_EXTENSION_MAGIC;
    ext->CreateCount = 0;
    ext->CleanupCount = 0;
    ext->CloseCount = 0;
    ext->IoctlCount = 0;
    ext->Reserved = 0;

    device->Flags |= DO_BUFFERED_IO;
    DriverObject->DriverUnload = kwdm_unload;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = kwdm_create;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = kwdm_cleanup;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = kwdm_close;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = kwdm_device_control;
    g_device = device;
    return STATUS_SUCCESS;
}
