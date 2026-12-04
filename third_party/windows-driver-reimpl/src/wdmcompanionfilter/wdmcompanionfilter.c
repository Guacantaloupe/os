/*
 * wdmcompanionfilter.c — Clean-room C reimplementation of Microsoft's
 *                        WdmCompanionFilter.sys ("WDM Companion Filter"
 *                        10.0.26100.2454)
 *
 * Methodology: import-table driven (no public PDB symbols in the local cache).
 * No Microsoft source or decompiler output used.
 * Evidence: ../../analysis/wdmcompanionfilter_analysis.md
 *
 * What the driver is: a KMDF **upper filter** that binds a companion device to
 * the device it accompanies. Its import profile is minimal and says it all:
 *
 *     ntoskrnl: DbgPrintEx, RtlInitUnicodeString, IoWMIRegistrationControl,
 *               MmGetSystemRoutineAddress, RtlCopyUnicodeString
 *     WDFLDR  : WdfVersionBind/BindClass/Unbind/UnbindClass
 *
 * There is no Io / Zw / Ke device, registry, interrupt or DMA import: everything
 * happens through the WDF framework. The observable contract is therefore the
 * classic filter skeleton:
 *
 *   1. create a filter device object in AddDevice and attach it to the PDO,
 *   2. inherit the lower device's I/O mode flags (DO_BUFFERED_IO/DO_DIRECT_IO)
 *      and DO_POWER_PAGABLE so buffer conventions stay consistent,
 *   3. forward every IRP (including PNP and POWER) unchanged.
 *
 * Documented gaps (marked inline):
 *  - How the companion pairing is discovered (WDF device interface query vs INF).
 *  - What MmGetSystemRoutineAddress resolves.
 *  - The WDF queue/suspend model.
 *  - Whether an IOCTL surface exists through a WDF queue (none visible in imports).
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif

typedef struct _WC_FILTER {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;
    BOOLEAN         PowerPagable;
} WC_FILTER, *PWC_FILTER;

/* ------------------------------------------------------------------ */
/* Pass-through dispatch                                               */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WcPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWC_FILTER filter = (PWC_FILTER)DeviceObject->DeviceExtension;

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(filter->LowerDevice, Irp);
}

/* WDM 1.0-compatible power path: always let the stack continue. */
static NTSTATUS NTAPI
WcPowerDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWC_FILTER filter = (PWC_FILTER)DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(filter->LowerDevice, Irp);
}

/* ------------------------------------------------------------------ */
/* AddDevice                                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WcAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PWC_FILTER filter;
    NTSTATUS status;

    /* A filter creates its device with zero extension-visible state beyond the
     * filter context; the file system stack decides the I/O mode. */
    status = IoCreateDevice(DriverObject, sizeof(WC_FILTER), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    filter = (PWC_FILTER)deviceObject->DeviceExtension;
    RtlZeroMemory(filter, sizeof(*filter));
    filter->Self = deviceObject;

    filter->LowerDevice = IoAttachDeviceToDeviceStack(deviceObject, Pdo);
    if (filter->LowerDevice == NULL) {
        IoDeleteDevice(deviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Inherit the lower device's buffering and paging conventions - the one
     * thing a filter must get right (observed: the driver imports no buffer
     * glue, so it relies entirely on inheritance). */
    deviceObject->Flags &= ~(DO_BUFFERED_IO | DO_DIRECT_IO | DO_POWER_PAGABLE);
    deviceObject->Flags |= filter->LowerDevice->Flags &
                           (DO_BUFFERED_IO | DO_DIRECT_IO | DO_POWER_PAGABLE);
    filter->PowerPagable = (deviceObject->Flags & DO_POWER_PAGABLE) ? TRUE : FALSE;

    /* GAP: the companion pairing itself (WDF device-interface based) is not
     * recovered; the filter only participates in the stack here. */

    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                         */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    /* GAP: IoWMIRegistrationControl and MmGetSystemRoutineAddress are used by
     * the KMDF/WMI plumbing in the original; no direct call is reproduced. */
    DriverObject->DriverExtension->AddDevice = WcAddDevice;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = WcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = WcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_READ] = WcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_WRITE] = WcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = WcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = WcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = WcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_PNP] = WcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_POWER] = WcPowerDispatch;
    return STATUS_SUCCESS;
}