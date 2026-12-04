/*
 * hidusb.c — Clean-room C reimplementation of Microsoft's hidusb.sys
 *            ("USB Miniport Driver for Input Devices" 10.0.26100.9974)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "USB Miniport Driver for Input Devices".
 * 2. Mechanism, decided by two imports:
 *      HIDCLASS.SYS!HidRegisterMinidriver
 *          - the ONLY HIDCLASS import. This driver is a HID minidriver: report
 *            descriptors, collections and the IOCTL surface all belong to the
 *            class driver; this image only supplies the USB transport.
 *      USBD.SYS!USBD_ParseConfigurationDescriptorEx +
 *      USBD_CreateConfigurationRequestEx
 *          - find the HID interface in the configuration descriptor and build
 *            the select-configuration URB for it.
 *    The rest follows the PnP minidriver pattern:
 *      IoInitialize/Acquire/ReleaseRemoveLockEx + ReleaseRemoveLockAndWaitEx
 *          - removal versus in-flight requests, mandatory for a minidriver.
 *      IoAllocateWorkItem / IoQueueWorkItem - defer work from high IRQL.
 *      MmMapLockedPagesSpecifyCache       - hand a report buffer to a caller.
 *      IoBuildDeviceIoControlRequest / IoSetCompletionRoutineEx / IofCallDriver
 *          - submit URBs and internal control.
 *      IoInvalidateDeviceState            - tell PnP the device state changed.
 *      PoStartNextPowerIrp / PoCallDriver - power path.
 *      ETW + the seven Wil entries        - diagnostics and staged rollout
 *                                          (Wil hit number eight in this project).
 * 3. Skeleton-level: 28 KB of .text is summarised by registration plus transport.
 *
 * Documented gaps (marked inline):
 *  - The HID_MINIDRIVER_REGISTRATION layout and callback set.
 *  - The URB submission branches (interrupt IN, SET_REPORT, ...).
 *  - What the work items carry.
 *  - Wil feature ids, ETW events, WPP control GUID.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

/* HIDCLASS.SYS entry point and the registration block: a RECONSTRUCTION, since
 * hidclass.h is not in this DDK header set. */
typedef struct _HU_MINIDRIVER_REGISTRATION {
    PDRIVER_OBJECT  DriverObject;
    PUNICODE_STRING RegistryPath;
    ULONG           RevisionsCompatible;
    PVOID           DriverExtension;    /* I/O callbacks into the transport */
    PVOID           DeviceExtensionSize;
} HU_MINIDRIVER_REGISTRATION, *PHU_MINIDRIVER_REGISTRATION;

typedef NTSTATUS (NTAPI *PHID_REGISTER_MINIDRIVER)(
    _In_ PHU_MINIDRIVER_REGISTRATION MinidriverRegistration);

/* USBD.SYS helpers (usbdlib.h is not available here). */
NTKERNELAPI PVOID NTAPI USBD_ParseConfigurationDescriptorEx(_In_ PVOID ConfigurationDescriptor,
                                                            _In_ PVOID StartPosition,
                                                            _In_ LONG InterfaceNumber,
                                                            _In_ LONG AlternateSetting,
                                                            _In_ LONG InterfaceClass,
                                                            _In_ LONG InterfaceSubClass,
                                                            _In_ LONG InterfaceProtocol);
NTKERNELAPI PVOID NTAPI USBD_CreateConfigurationRequestEx(_In_ PVOID ConfigurationDescriptor,
                                                          _In_ PVOID InterfaceList);

#define HU_POOL_TAG 0x73626848u   /* 'Hhbs' */

typedef struct _HU_DEVICE {
    PDEVICE_OBJECT          Self;
    PDEVICE_OBJECT          LowerDevice;
    IO_REMOVE_LOCK          RemoveLock;
    PIO_WORKITEM            WorkItem;
    PVOID                   ConfigurationDescriptor;
    PVOID                   HidInterface;
    UNICODE_STRING          InterfaceName;
} HU_DEVICE, *PHU_DEVICE;

static HU_DEVICE g_Hu;
static HU_MINIDRIVER_REGISTRATION g_HuRegistration;

/* ------------------------------------------------------------------ */
/* Deferred work                                                      */
/* ------------------------------------------------------------------ */

/*
 * High-IRQL events are pushed to a work item instead of being handled inline,
 * which is why the three Io*WorkItem imports are present.
 */
static VOID
HuWorkerRoutine(_In_ PDEVICE_OBJECT DeviceObject, _In_opt_ PVOID Context)
{
    PHU_DEVICE device = (PHU_DEVICE)Context;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (device == NULL) {
        return;
    }
    /* GAP: the deferred work itself (report assembly / state refresh). */
}

/* ------------------------------------------------------------------ */
/* USB transport                                                      */
/* ------------------------------------------------------------------ */

/*
 * Find the HID interface and select the configuration that contains it.
 * GAP: the interface class triple and the URB submission path.
 */
static NTSTATUS
HuSelectConfiguration(_Inout_ PHU_DEVICE Device)
{
    PVOID interfaceDescriptor;
    PVOID configurationRequest;

    if (Device->ConfigurationDescriptor == NULL) {
        return STATUS_UNSUCCESSFUL;
    }

    /* HID class is 3; subclass 0, protocol 0 for the boot-capable case. */
    interfaceDescriptor = USBD_ParseConfigurationDescriptorEx(
        Device->ConfigurationDescriptor, Device->ConfigurationDescriptor,
        -1, -1, 3 /* bInterfaceClass HID */, -1, -1);
    if (interfaceDescriptor == NULL) {
        return STATUS_UNSUCCESSFUL;
    }
    Device->HidInterface = interfaceDescriptor;

    configurationRequest = USBD_CreateConfigurationRequestEx(Device->ConfigurationDescriptor,
                                                             interfaceDescriptor);
    if (configurationRequest == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    /* GAP: submit the URB through the lower stack and wait for completion. */
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
HuPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PHU_DEVICE device = (PHU_DEVICE)DeviceObject->DeviceExtension;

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
HuPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PHU_DEVICE device = (PHU_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    if (stack->MinorFunction == IRP_MN_REMOVE_DEVICE) {
        IoReleaseRemoveLockAndWaitEx(&device->RemoveLock, Irp, sizeof(IO_REMOVE_LOCK));
        if (device->WorkItem != NULL) {
            IoFreeWorkItem(device->WorkItem);
            device->WorkItem = NULL;
        }
        if (device->LowerDevice != NULL) {
            IoSkipCurrentIrpStackLocation(Irp);
            status = IofCallDriver(device->LowerDevice, Irp);
            IoDetachDevice(device->LowerDevice);
        } else {
            Irp->IoStatus.Status = STATUS_SUCCESS;
            IofCompleteRequest(Irp, IO_NO_INCREMENT);
            status = STATUS_SUCCESS;
        }
        IoDeleteDevice(device->Self);
        return status;
    }

    if (device->LowerDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(device->LowerDevice, Irp);
    }
    Irp->IoStatus.Status = STATUS_SUCCESS;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* AddDevice / entry                                                  */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
HuAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PHU_DEVICE device;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(HU_DEVICE), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    device = (PHU_DEVICE)deviceObject->DeviceExtension;
    RtlZeroMemory(device, sizeof(*device));
    device->Self = deviceObject;

    IoInitializeRemoveLockEx(&device->RemoveLock, HU_POOL_TAG, 0, 1, sizeof(IO_REMOVE_LOCK));
    device->WorkItem = IoAllocateWorkItem(deviceObject);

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
    UNICODE_STRING routine;
    PHID_REGISTER_MINIDRIVER hidRegisterMinidriver;
    NTSTATUS status;

    RtlZeroMemory(&g_Hu, sizeof(g_Hu));
    RtlZeroMemory(&g_HuRegistration, sizeof(g_HuRegistration));

    DriverObject->DriverExtension->AddDevice = HuAddDevice;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = HuPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = HuPassThrough;
    DriverObject->MajorFunction[IRP_MJ_PNP] = HuPnpDispatch;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = HuPassThrough;

    /* Build the registration block. Every field that matters is a GAP: the real
     * HID_MINIDRIVER_REGISTRATION is larger and its callbacks are the transport. */
    g_HuRegistration.DriverObject = DriverObject;
    g_HuRegistration.RegistryPath = RegistryPath;
    g_HuRegistration.RevisionsCompatible = 1;

    RtlInitUnicodeString(&routine, L"HidRegisterMinidriver");
    hidRegisterMinidriver = (PHID_REGISTER_MINIDRIVER)MmGetSystemRoutineAddress(&routine);
    if (hidRegisterMinidriver == NULL) {
        return STATUS_UNSUCCESSFUL;
    }

    status = hidRegisterMinidriver(&g_HuRegistration);

    (VOID)&HuWorkerRoutine;
    (VOID)&HuSelectConfiguration;
    (VOID)IoQueueWorkItem;
    (VOID)IoInvalidateDeviceState;
    (VOID)MmMapLockedPagesSpecifyCache;
    return status;
}