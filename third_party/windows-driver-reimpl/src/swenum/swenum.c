/*
 * swenum.c — Clean-room C reimplementation of Microsoft's swenum.sys
 *            (Software Enumeration Bus driver, x64, analyzed from Windows 11
 *            24H2/25H2 shipping binary)
 *
 * Methodology: black-box static analysis only (objdump). No Microsoft source
 * or decompiler output used. Evidence: ../../analysis/swenum_analysis.md
 *
 * What the driver is: a thin shim over the Kernel Streaming bus-enumeration
 * library (ks.sys). It creates a bus-enumeration object and forwards nearly
 * everything to the Ks* helpers, which do the real work of enumerating
 * software-only devices.
 *
 * Verified behavior contract (all from disassembly):
 *  - DriverEntry: CREATE=0x7110, CLOSE=0x70e0, DEVICE_CONTROL=0x71c0,
 *    SYSTEM_CONTROL=0x1130, POWER=0x1020, PNP=0x7260, AddDevice=0x7010,
 *    Unload=0x11e0 (no-op).
 *  - AddDevice: IoCreateDevice(ext=8, type=0x2A), then
 *    KsCreateBusEnumObject(name, devObj, PDO, NULL, CreateCallback, &iface);
 *    on failure delete the device; on success set DO_POWER_PAGABLE and
 *    clear DO_DEVICE_INITIALIZING.
 *  - CREATE: forwards to KsServiceBusEnumCreateRequest only when the file
 *    object's flag word (+0x58) is set; otherwise succeeds.
 *  - CLOSE: completes STATUS_SUCCESS.
 *  - DEVICE_CONTROL: 0x2A0000 -> KsInstallBusEnumInterface,
 *    0x2A0004 -> KsRemoveBusEnumInterface, 0x2A4007 -> KsGetBusEnumIdentifier,
 *    otherwise STATUS_INVALID_DEVICE_REQUEST.
 *  - PNP/POWER/SYSTEM_CONTROL: query KsIsBusEnumChildDevice (and
 *    KsGetBusEnumPnpDeviceObject) first; REMOVE forwards with a completion
 *    event before KsServiceBusEnumPnpRequest; the Ks result decides between
 *    completing and forwarding down.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INVALID_DEVICE_REQUEST
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010L)
#endif
#ifndef STATUS_OBJECT_NAME_NOT_FOUND
#define STATUS_OBJECT_NAME_NOT_FOUND ((NTSTATUS)0xC0000034L)
#endif
#ifndef STATUS_NOT_SUPPORTED
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)
#endif
#ifndef STATUS_MORE_PROCESSING_REQUIRED
#define STATUS_MORE_PROCESSING_REQUIRED ((NTSTATUS)0xC0000016L)
#endif

#define SWENUM_DEV_TYPE  0x0000002Au   /* observed */
#define SWENUM_EXT_SIZE  8

#define IOCTL_SWENUM_INSTALL_IFACE   0x002A0000u
#define IOCTL_SWENUM_REMOVE_IFACE    0x002A0004u
#define IOCTL_SWENUM_GET_IDENTIFIER  0x002A4007u

/* Kernel Streaming bus-enumeration helpers (ks.sys; declared manually —
 * MinGW ships no ks.h). Signatures per observed call sites. */
NTKERNELAPI BOOLEAN NTAPI KsIsBusEnumChildDevice(PDEVICE_OBJECT DeviceObject, PBOOLEAN IsChild);
NTKERNELAPI NTSTATUS NTAPI KsGetBusEnumPnpDeviceObject(PDEVICE_OBJECT DeviceObject, PDEVICE_OBJECT *PnpDeviceObject);
NTKERNELAPI NTSTATUS NTAPI KsCreateBusEnumObject(PUNICODE_STRING BusName,
                                                 PDEVICE_OBJECT BusDeviceObject,
                                                 PDEVICE_OBJECT PhysicalDeviceObject,
                                                 PVOID BusContext,
                                                 PVOID CreateRequestCallback,
                                                 PVOID Interface);
NTKERNELAPI NTSTATUS NTAPI KsServiceBusEnumCreateRequest(PIRP Irp);
NTKERNELAPI NTSTATUS NTAPI KsServiceBusEnumPnpRequest(PDEVICE_OBJECT DeviceObject, PIRP Irp);
NTKERNELAPI NTSTATUS NTAPI KsInstallBusEnumInterface(PIRP Irp);
NTKERNELAPI NTSTATUS NTAPI KsRemoveBusEnumInterface(PIRP Irp);
NTKERNELAPI NTSTATUS NTAPI KsGetBusEnumIdentifier(PIRP Irp);

/* Observed bus-enumeration name/interface data (0x2150/0x2160 in .rdata). */
static const WCHAR SwenumBusName[] = L"swenum";
static const UCHAR SwenumInterfaceTemplate[0x20] = { 0 };

/* ------------------------------------------------------------------ */
/* Completion routine (observed 0x11f0)                                */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
SwenumCompletionEvent(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp, _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);
    KeSetEvent((PKEVENT)Context, 0, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* ------------------------------------------------------------------ */
/* CREATE (observed 0x7110)                                            */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
SwenumCreate(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    BOOLEAN isChild = FALSE;
    PDEVICE_OBJECT pnpDevice = NULL;
    NTSTATUS status;

    status = KsIsBusEnumChildDevice(DeviceObject, &isChild);
    if (NT_SUCCESS(status) && !isChild) {
        status = KsGetBusEnumPnpDeviceObject(DeviceObject, &pnpDevice);
    }

    if (!NT_SUCCESS(status)) {
        Irp->IoStatus.Status = status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return status;
    }

    /* Observed: forward only when the file object's flag word is set. */
    if (Irp->Tail.Overlay.CurrentStackLocation->FileObject != NULL &&
        Irp->Tail.Overlay.CurrentStackLocation->FileObject->Flags != 0) {
        status = KsServiceBusEnumCreateRequest(Irp);
        if (status == STATUS_PENDING) {
            return status;
        }
    } else {
        status = STATUS_OBJECT_NAME_NOT_FOUND;
    }

    Irp->IoStatus.Status = status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

/* ------------------------------------------------------------------ */
/* CLOSE (observed 0x70e0)                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
SwenumClose(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* DEVICE_CONTROL (observed 0x71c0)                                    */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
SwenumDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    UNREFERENCED_PARAMETER(DeviceObject);

    switch (sp->Parameters.DeviceIoControl.IoControlCode) {
    case IOCTL_SWENUM_INSTALL_IFACE:
        status = KsInstallBusEnumInterface(Irp);
        break;
    case IOCTL_SWENUM_REMOVE_IFACE:
        status = KsRemoveBusEnumInterface(Irp);
        break;
    case IOCTL_SWENUM_GET_IDENTIFIER:
        status = KsGetBusEnumIdentifier(Irp);
        break;
    default:
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    Irp->IoStatus.Status = status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

/* ------------------------------------------------------------------ */
/* PNP (observed 0x7260)                                               */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
SwenumPnp(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    BOOLEAN isChild = FALSE;
    PDEVICE_OBJECT pnpDevice = NULL;
    KEVENT event;
    NTSTATUS status;
    NTSTATUS ksStatus;

    status = KsIsBusEnumChildDevice(DeviceObject, &isChild);
    if (NT_SUCCESS(status) && !isChild) {
        status = KsGetBusEnumPnpDeviceObject(DeviceObject, &pnpDevice);
    }
    if (!NT_SUCCESS(status)) {
        Irp->IoStatus.Status = status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return status;
    }

    /* Observed: REMOVE on a non-child is forwarded with a completion event
     * before the Ks service request runs. */
    if (!isChild && sp->MinorFunction == IRP_MN_REMOVE_DEVICE) {
        KeInitializeEvent(&event, SynchronizationEvent, FALSE);
        IoCopyCurrentIrpStackLocationToNext(Irp);
        IoSetCompletionRoutine(Irp, SwenumCompletionEvent, &event, TRUE, TRUE, TRUE);
        status = IofCallDriver(pnpDevice, Irp);
        if (status == STATUS_PENDING) {
            KeWaitForSingleObject(&event, Executive, KernelMode, FALSE, NULL);
            status = Irp->IoStatus.Status;
        }
    }

    ksStatus = KsServiceBusEnumPnpRequest(DeviceObject, Irp);

    if (!isChild) {
        switch (sp->MinorFunction) {
        case IRP_MN_REMOVE_DEVICE:
            IoDeleteDevice(DeviceObject);
            Irp->IoStatus.Status = status;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return status;
        case IRP_MN_QUERY_PNP_DEVICE_STATE:
            Irp->IoStatus.Information |= 0x20;   /* observed */
            ksStatus = STATUS_SUCCESS;
            break;
        case IRP_MN_QUERY_DEVICE_RELATIONS:
        case IRP_MN_QUERY_INTERFACE:
            Irp->IoStatus.Information = 0;       /* observed */
            ksStatus = STATUS_SUCCESS;
            break;
        default:
            break;
        }

        if (ksStatus == STATUS_NOT_SUPPORTED) {
            /* Observed: forward when the bus library doesn't handle it. */
            IoSkipCurrentIrpStackLocation(Irp);
            return IofCallDriver(pnpDevice, Irp);
        }
    }

    if (ksStatus == STATUS_NOT_SUPPORTED && isChild) {
        ksStatus = Irp->IoStatus.Status;
    }
    Irp->IoStatus.Status = ksStatus;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return ksStatus;
}

/* ------------------------------------------------------------------ */
/* POWER / SYSTEM_CONTROL (observed 0x1020 / 0x1130)                   */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
SwenumPower(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    BOOLEAN isChild = FALSE;
    PDEVICE_OBJECT pnpDevice = NULL;
    NTSTATUS status;

    status = KsIsBusEnumChildDevice(DeviceObject, &isChild);
    if (NT_SUCCESS(status) && !isChild) {
        status = KsGetBusEnumPnpDeviceObject(DeviceObject, &pnpDevice);
    }
    if (!NT_SUCCESS(status)) {
        Irp->IoStatus.Status = status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return status;
    }

    /* Observed: REMOVE/CANCEL_REMOVE with a NULL/1 parameter succeed;
     * everything else is STATUS_NOT_SUPPORTED for the forward decision. */
    if (sp->MinorFunction == IRP_MN_REMOVE_DEVICE ||
        sp->MinorFunction == IRP_MN_CANCEL_REMOVE_DEVICE) {
        if (sp->Parameters.Power.Type == 0 || sp->Parameters.Power.Type == 1) {
            Irp->IoStatus.Status = STATUS_SUCCESS;
        } else {
            Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
        }
    } else {
        Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    }

    if (Irp->IoStatus.Status == STATUS_NOT_SUPPORTED ||
        Irp->IoStatus.Status < 0) {
        PoStartNextPowerIrp(Irp);
        IoSkipCurrentIrpStackLocation(Irp);
        return PoCallDriver(pnpDevice, Irp);
    }

    status = Irp->IoStatus.Status;
    PoStartNextPowerIrp(Irp);
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI
SwenumSystemControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    BOOLEAN isChild = FALSE;
    PDEVICE_OBJECT pnpDevice = NULL;
    NTSTATUS status;

    status = KsIsBusEnumChildDevice(DeviceObject, &isChild);
    if (NT_SUCCESS(status) && !isChild) {
        status = KsGetBusEnumPnpDeviceObject(DeviceObject, &pnpDevice);
    }
    if (!NT_SUCCESS(status)) {
        Irp->IoStatus.Status = status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return status;
    }

    /* Observed: forward when the device isn't a bus-enum child. */
    if (!isChild) {
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(pnpDevice, Irp);
    }

    status = Irp->IoStatus.Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

/* ------------------------------------------------------------------ */
/* AddDevice (observed 0x7010)                                         */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
SwenumAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    PDEVICE_OBJECT dev = NULL;
    UNICODE_STRING busName;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, SWENUM_EXT_SIZE, NULL,
                            SWENUM_DEV_TYPE, 0, FALSE, &dev);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    RtlInitUnicodeString(&busName, SwenumBusName);
    status = KsCreateBusEnumObject(&busName, dev, PhysicalDeviceObject, NULL,
                                   NULL, (PVOID)SwenumInterfaceTemplate);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(dev);
        return status;
    }

    dev->Flags |= DO_POWER_PAGABLE;
    dev->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Unload / DriverEntry                                                */
/* ------------------------------------------------------------------ */

static VOID NTAPI
SwenumUnload(_In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    /* Observed: no-op (0x11e0). */
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    DriverObject->MajorFunction[IRP_MJ_CREATE] = SwenumCreate;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = SwenumClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = SwenumDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = SwenumSystemControl;
    DriverObject->MajorFunction[IRP_MJ_POWER] = SwenumPower;
    DriverObject->MajorFunction[IRP_MJ_PNP] = SwenumPnp;
    DriverObject->DriverExtension->AddDevice = SwenumAddDevice;
    DriverObject->DriverUnload = SwenumUnload;

    return STATUS_SUCCESS;
}
