/*
 * OS Windows-compatibility WDM test fixture (not a stock Windows driver).
 *
 * Built by scripts/build-windows-wdm-ioctl-fixture.ps1 from the MinGW-w64
 * Windows DDK headers and linked against that toolchain's ntoskrnl import
 * library, so the result is a genuine PE32+ AMD64 Native-subsystem kernel
 * image rather than a hand-built struct blob. The driver only uses imports
 * that the NT_IO_DEVICE_10_0_26100_9974 profile registers:
 *
 *   ntoskrnl.exe!IoCreateDevice
 *   ntoskrnl.exe!IoDeleteDevice
 *   ntoskrnl.exe!IofCompleteRequest
 *
 * It exists to exercise a complete non-PnP WDM device path through the
 * existing driver_compat_windows_stack: DriverEntry creates one guest-local
 * DEVICE_OBJECT, installs CREATE/CLOSE/DEVICE_CONTROL dispatch and
 * DriverUnload, and the custom buffered IOCTL transforms an 8-byte payload.
 * The compatibility stack, not this fixture, models the NT object layout.
 *
 * Stock WDM/KMDF drivers still need their own imports, AddDevice/PNP/power
 * paths, device and resource stacks, and other contracts; see
 * docs/targets/windows-sys-support-contract.md.
 */

#include <ntddk.h>

/*
 * CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS),
 * expanded here so the fixture depends on only the DDK's NT types and the
 * three ntoskrnl imports. The value is checked by the host and endpoint
 * tests and by the serial marker text below.
 */
#define IOCTL_WDM_IOCTL_XOR 0x00222004UL
#define WDM_IOCTL_XOR_INPUT_BYTES 8U
#define WDM_IOCTL_XOR_MASK 0x5AU

static VOID WdmIoctlUnload(PDRIVER_OBJECT DriverObject) {
    if (DriverObject && DriverObject->DeviceObject)
        IoDeleteDevice(DriverObject->DeviceObject);
}

static NTSTATUS WdmIoctlCreateClose(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    (void)DeviceObject;
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS WdmIoctlDeviceControl(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG control_code = stack->Parameters.DeviceIoControl.IoControlCode;
    ULONG input_bytes = stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG output_bytes = stack->Parameters.DeviceIoControl.OutputBufferLength;
    PUCHAR system_buffer = (PUCHAR)Irp->AssociatedIrp.SystemBuffer;
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;

    (void)DeviceObject;

    if (control_code == IOCTL_WDM_IOCTL_XOR &&
        input_bytes == WDM_IOCTL_XOR_INPUT_BYTES &&
        output_bytes >= input_bytes &&
        input_bytes <= 64U &&
        system_buffer != NULL) {
        ULONG i;
        for (i = 0; i < input_bytes; ++i)
            system_buffer[i] ^= WDM_IOCTL_XOR_MASK;
        Irp->IoStatus.Information = input_bytes;
        status = STATUS_SUCCESS;
    } else {
        Irp->IoStatus.Information = 0;
    }

    Irp->IoStatus.Status = status;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath) {
    PDEVICE_OBJECT device = NULL;
    NTSTATUS status;

    (void)RegistryPath;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN, 0,
                            FALSE, &device);
    if (!NT_SUCCESS(status))
        return status;

    DriverObject->DriverUnload = WdmIoctlUnload;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = WdmIoctlCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WdmIoctlCreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = WdmIoctlDeviceControl;
    return STATUS_SUCCESS;
}
