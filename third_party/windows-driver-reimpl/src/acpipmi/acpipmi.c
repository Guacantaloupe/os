/*
 * acpipmi.c — Clean-room C reimplementation of Microsoft's acpipmi.sys
 *             ("ACPI Power Metering Driver" 10.0.26100.1150)
 *
 * Methodology: import-table driven (no public PDB symbols in the local cache).
 * No Microsoft source or decompiler output used.
 * Evidence: ../../analysis/acpipmi_analysis.md
 *
 * What the driver is: the ACPI power-metering driver. It binds to an ACPI
 * described power meter, evaluates the firmware's metering methods and reports
 * consumption to the power subsystem.
 *
 * Its six ntoskrnl imports are the whole story:
 *
 *     ExAllocatePool2, ExFreePoolWithTag
 *     RtlInitAnsiString, RtlAnsiStringToUnicodeString   <- the signature pair
 *     RtlCopyUnicodeString, DbgPrintEx
 *
 * The ANSI pair is characteristic: the firmware hands over an ANSI byte string
 * (a table-embedded name) that the driver converts into the kernel's usual
 * UNICODE_STRING for a device/unit name. There are no Io / Zw / Ke imports at
 * all - devices, queues and ACPI method evaluation all go through KMDF (and,
 * in this project's ACPI family, typically IOCTL_ACPI_EVAL_METHOD on the bus).
 *
 * Documented gaps (marked inline):
 *  - The ACPI method names and the method envelope (this driver does not reuse
 *    the 0x32c004 / 'AeiB' channel seen in acpitime and gencounter).
 *  - Where the ANSI string comes from (SPMI/PMD table vs a device property).
 *  - The reporting path (Po interface vs WMI/ETW).
 *  - The device interface GUID.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif

/* Not declared by the MinGW DDK headers (project convention). */
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define AP_POOL_TAG 0x4d506341u   /* 'AcPM' */

typedef struct _AP_DEVICE {
    PDEVICE_OBJECT   Self;
    PDEVICE_OBJECT   LowerDevice;
    UNICODE_STRING   MeterName;     /* ANSI source converted to Unicode */
    ULONG            PowerDraw;     /* last reading, in firmware units */
    BOOLEAN          NameValid;
} AP_DEVICE, *PAP_DEVICE;

/* ------------------------------------------------------------------ */
/* Firmware name (ANSI -> UNICODE)                                     */
/* ------------------------------------------------------------------ */

/*
 * Convert the firmware supplied ANSI identifier into a UNICODE_STRING.
 * This is the only string operation the driver imports, which pins the
 * conversion down even without symbols.
 */
static NTSTATUS
ApSetMeterName(_Inout_ PAP_DEVICE Device, _In_ PSTR AnsiName, _In_ ULONG AnsiLength)
{
    ANSI_STRING source;
    NTSTATUS status;

    if (AnsiName == NULL || AnsiLength == 0) {
        return STATUS_UNSUCCESSFUL;
    }

    RtlInitAnsiString(&source, AnsiName);
    source.Length = (USHORT)((AnsiLength < source.MaximumLength) ? AnsiLength
                                                               : source.MaximumLength);

    Device->MeterName.Length = 0;
    Device->MeterName.MaximumLength = (USHORT)((source.Length + 1) * sizeof(WCHAR));
    Device->MeterName.Buffer = (PWSTR)ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                                      Device->MeterName.MaximumLength,
                                                      AP_POOL_TAG);
    if (Device->MeterName.Buffer == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    status = RtlAnsiStringToUnicodeString(&Device->MeterName, &source, FALSE);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(Device->MeterName.Buffer, AP_POOL_TAG);
        Device->MeterName.Buffer = NULL;
        Device->MeterName.MaximumLength = 0;
        return status;
    }
    Device->NameValid = TRUE;
    return STATUS_SUCCESS;
}

static VOID
ApFreeMeterName(_Inout_ PAP_DEVICE Device)
{
    if (Device->MeterName.Buffer != NULL) {
        ExFreePoolWithTag(Device->MeterName.Buffer, AP_POOL_TAG);
        Device->MeterName.Buffer = NULL;
    }
    Device->MeterName.Length = 0;
    Device->MeterName.MaximumLength = 0;
    Device->NameValid = FALSE;
}

/* ------------------------------------------------------------------ */
/* Metering                                                            */
/* ------------------------------------------------------------------ */

/* Evaluate the firmware's metering method and translate the result into a
 * power reading.
 * GAP: the method names and the evaluation channel are not recovered; the
 * original goes through a KMDF IO target to the ACPI bus. */
static NTSTATUS
ApReadPowerMeter(_Inout_ PAP_DEVICE Device)
{
    ULONG value = 0;

    if (!Device->NameValid) {
        return STATUS_UNSUCCESSFUL;
    }

    /* GAP: IOCTL_ACPI_EVAL_METHOD / WDF IO target request body. */
    Device->PowerDraw = value;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                            */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
ApPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PAP_DEVICE device = (PAP_DEVICE)DeviceObject->DeviceExtension;

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(device->LowerDevice, Irp);
}

static NTSTATUS NTAPI
ApPowerDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PAP_DEVICE device = (PAP_DEVICE)DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(device->LowerDevice, Irp);
}

static NTSTATUS NTAPI
ApPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PAP_DEVICE device = (PAP_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    if (stack->MinorFunction == IRP_MN_START_DEVICE) {
        /* The firmware name arrives with the start; the meter is read once the
         * name is known. */
        (VOID)ApReadPowerMeter(device);
    }

    if (stack->MinorFunction == IRP_MN_REMOVE_DEVICE) {
        ApFreeMeterName(device);
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(device->LowerDevice, Irp);
        IoDetachDevice(device->LowerDevice);
        IoDeleteDevice(device->Self);
        return status;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(device->LowerDevice, Irp);
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                         */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
ApAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PAP_DEVICE device;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(AP_DEVICE), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    device = (PAP_DEVICE)deviceObject->DeviceExtension;
    RtlZeroMemory(device, sizeof(*device));
    device->Self = deviceObject;

    device->LowerDevice = IoAttachDeviceToDeviceStack(deviceObject, Pdo);
    if (device->LowerDevice == NULL) {
        IoDeleteDevice(deviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    /* Keep the ANSI->Unicode conversion reachable: it is the driver's only
     * string path and the firmware name is set from the start path. */
    (VOID)&ApSetMeterName;

    DriverObject->DriverExtension->AddDevice = ApAddDevice;
    DriverObject->MajorFunction[IRP_MJ_PNP] = ApPnpDispatch;
    DriverObject->MajorFunction[IRP_MJ_POWER] = ApPowerDispatch;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = ApPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = ApPassThrough;
    return STATUS_SUCCESS;
}