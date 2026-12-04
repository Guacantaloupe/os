/*
 * rdpbus.c — Clean-room C reimplementation of Microsoft's rdpbus.sys
 *            ("Microsoft RDP Bus Device driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft RDP Bus Device driver", INF class System,
 *    string table carries \Device\RdpDr, \Device\RdpBus and the SYSTEM-only
 *    descriptor D:P(A;;GA;;;SY).
 * 2. Mechanism: IoRegisterDeviceInterface publishes the bus as an interface,
 *    IoDetachDevice tears it down at session end, PoCallDriver forwards power,
 *    and the seven Wil entries gate behaviour plus usage accounting (fifth hit
 *    of methodology item 20: acpidev, msisadrv, devmap, ws2ifsl, rdpbus).
 * Evidence: ../../analysis/rdpbus_analysis.md
 *
 * Documented gaps (marked inline):
 *  - The child hardware ids and enumeration order.
 *  - The split between RdpBus (interface) and RdpDr (redirector endpoint).
 *  - The device interface GUID and the Wil feature ids.
 *  - Session establish/teardown ordering.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

/* Wil feature management: absent from the shipped DDK headers. */
NTKERNELAPI NTSTATUS NTAPI RtlRegisterFeatureUsageProvider(PVOID Provider, PVOID Context);
NTKERNELAPI NTSTATUS NTAPI RtlUnregisterFeatureUsageProvider(PVOID Provider);
NTKERNELAPI NTSTATUS NTAPI RtlArmFeatureUsageProviderFlushNotification(PVOID Provider);
NTKERNELAPI NTSTATUS NTAPI RtlRecordFeatureUsage(PVOID Provider, ULONG FeatureId);
NTKERNELAPI NTSTATUS NTAPI RtlQueryFeatureConfiguration(ULONG FeatureId, PVOID Configuration,
                                                        PVOID State);
NTKERNELAPI NTSTATUS NTAPI RtlRegisterFeatureConfigurationChangeNotification(PVOID Callback,
                                                                             PVOID Context,
                                                                             PVOID Registration);
NTKERNELAPI NTSTATUS NTAPI RtlUnregisterFeatureConfigurationChangeNotification(PVOID Registration);

#define RB_POOL_TAG 0x75426452u   /* 'RdBu' */

/* Observed names and descriptor. */
static const WCHAR g_BusName[] = L"\\Device\\RdpBus";
static const WCHAR g_DrName[] = L"\\Device\\RdpDr";
static const WCHAR g_Sddl[] = L"D:P(A;;GA;;;SY)";

typedef NTSTATUS (NTAPI *PIO_CREATE_DEVICE_SECURE)(_In_ PDRIVER_OBJECT DriverObject,
                                                   _In_ ULONG DeviceExtensionSize,
                                                   _In_opt_ PUNICODE_STRING DeviceName,
                                                   _In_ ULONG DeviceType,
                                                   _In_ ULONG DeviceCharacteristics,
                                                   _In_ BOOLEAN Exclusive,
                                                   _In_ PCUNICODE_STRING DefaultSDDLString,
                                                   _In_opt_ const LPGUID DeviceClassGuid,
                                                   _Out_ PDEVICE_OBJECT *DeviceObject);

static PIO_CREATE_DEVICE_SECURE g_IoCreateDeviceSecure;

typedef struct _RB_DEVICE {
    PDEVICE_OBJECT   Self;
    PDEVICE_OBJECT   LowerDevice;
    UNICODE_STRING   Name;
    UNICODE_STRING   InterfaceName;
    PVOID            FeatureUsageProvider;
    PVOID            FeatureChangeRegistration;
} RB_DEVICE, *PRB_DEVICE;

static PRB_DEVICE g_RdpBusDevice;

/* ------------------------------------------------------------------ */
/* Device creation                                                    */
/* ------------------------------------------------------------------ */

static NTSTATUS
RbCreateDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PCWSTR Name, _In_ ULONG Type,
               _Out_ PRB_DEVICE *Out)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PRB_DEVICE device;
    UNICODE_STRING name;
    UNICODE_STRING sddl;
    NTSTATUS status;

    RtlInitUnicodeString(&name, (PWSTR)Name);
    RtlInitUnicodeString(&sddl, (PWSTR)g_Sddl);

    /* GAP: the original applies D:P(A;;GA;;;SY) without importing
     * IoCreateDeviceSecure; the documented path is used here for the same
     * observable result. */
    if (g_IoCreateDeviceSecure != NULL) {
        status = g_IoCreateDeviceSecure(DriverObject, sizeof(RB_DEVICE), &name,
                                        Type, 0, FALSE, &sddl, NULL, &deviceObject);
    } else {
        status = IoCreateDevice(DriverObject, sizeof(RB_DEVICE), &name,
                                Type, 0, FALSE, &deviceObject);
    }
    if (!NT_SUCCESS(status)) {
        return status;
    }

    device = (PRB_DEVICE)deviceObject->DeviceExtension;
    RtlZeroMemory(device, sizeof(*device));
    device->Self = deviceObject;
    device->Name = name;
    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;

    *Out = device;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Wil provider                                                      */
/* ------------------------------------------------------------------ */

static NTSTATUS
RbRegisterFeatures(_Inout_ PRB_DEVICE Device)
{
    NTSTATUS status;

    status = RtlRegisterFeatureUsageProvider(&Device->FeatureUsageProvider, Device);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    (VOID)RtlArmFeatureUsageProviderFlushNotification(&Device->FeatureUsageProvider);
    (VOID)RtlRegisterFeatureConfigurationChangeNotification(NULL, Device,
                                                            &Device->FeatureChangeRegistration);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
RbPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PRB_DEVICE device = (PRB_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = STATUS_SUCCESS;

    if (stack->MinorFunction == IRP_MN_REMOVE_DEVICE) {
        if (device->LowerDevice != NULL) {
            IoSkipCurrentIrpStackLocation(Irp);
            status = IofCallDriver(device->LowerDevice, Irp);
            IoDetachDevice(device->LowerDevice);
        } else {
            Irp->IoStatus.Status = STATUS_SUCCESS;
            IofCompleteRequest(Irp, IO_NO_INCREMENT);
        }
        IoDeleteDevice(device->Self);
        return status;
    }

    if (device->LowerDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(device->LowerDevice, Irp);
    }

    Irp->IoStatus.Status = status;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI
RbPowerDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PRB_DEVICE device = (PRB_DEVICE)DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    if (device->LowerDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return PoCallDriver(device->LowerDevice, Irp);
    }
    Irp->IoStatus.Status = STATUS_SUCCESS;
    PoStartNextPowerIrp(Irp);
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                       */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING routine;
    PRB_DEVICE bus = NULL;
    PRB_DEVICE dr = NULL;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlInitUnicodeString(&routine, L"IoCreateDeviceSecure");
    g_IoCreateDeviceSecure =
        (PIO_CREATE_DEVICE_SECURE)MmGetSystemRoutineAddress(&routine);

    status = RbCreateDevice(DriverObject, g_BusName, FILE_DEVICE_BUS_EXTENDER, &bus);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    status = RbCreateDevice(DriverObject, g_DrName, FILE_DEVICE_UNKNOWN, &dr);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(bus->Self);
        return status;
    }
    g_RdpBusDevice = bus;

    /* The bus publishes itself so the redirector can enumerate children.
     * GAP: the interface GUID. */
    (VOID)IoRegisterDeviceInterface(bus->Self, NULL, NULL, &bus->InterfaceName);
    (VOID)RbRegisterFeatures(bus);
    (VOID)dr;

    DriverObject->MajorFunction[IRP_MJ_PNP] = RbPnpDispatch;
    DriverObject->MajorFunction[IRP_MJ_POWER] = RbPowerDispatch;
    return STATUS_SUCCESS;
}