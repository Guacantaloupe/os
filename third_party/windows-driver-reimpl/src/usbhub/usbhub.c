/*
 * usbhub.c — Clean-room C reimplementation of Microsoft's usbhub.sys
 *            ("Default Hub Driver for USB" 10.0.26100.1)
 *
 * Methodology: five-step procedure from HANDOFF.md, with one honest limitation:
 * the per-function import names could not be extracted (objdump emits the .pdata
 * flood for 393 KB of .text before the member rows), so the shape is derived from
 * the SIX imported DLLs plus the string table, and each claim cites its evidence.
 *
 * Imports (DLL level, verified): ntoskrnl.exe, HAL.dll, WMILIB.SYS, ksecdd.sys,
 * USBD.SYS, WppRecorder.sys.
 *
 * Reading:
 *   USBD.SYS   - the export library this project analysed in round 109. A hub
 *                driver is its main consumer: descriptor parsing, configuration
 *                requests, hub-number allocation and bandwidth calculation.
 *   WMILIB     - the hub exposes port and connection state to WMI.
 *   ksecdd     - kernel security, used where device or descriptor trust matters.
 *   HAL        - KeStallExecutionProcessor, i.e. microsecond settling after a
 *                port reset.
 *   The string table is a compatibility-rule database under
 *   HKLM\...\Control\usbflags keyed by "USB\VID_nnnn" and
 *   "IgnoreHWSerNum%04x%04x": UxdGlobalDeleteOnDisconnect, ResetOnResume,
 *   DisableOnSoftRemove, RequestConfigDescOnReset, SkipBOSDescriptorQuery,
 *   MSOSDescriptorHang, and the MSFT100 OS-descriptor signature.
 *
 * Documented gaps (marked inline):
 *  - The per-function import list (blocked).
 *  - The port state machine (reset, enable, enumerate, suspend).
 *  - The bandwidth allocation table and periodic scheduling.
 *  - The usbflags evaluation order.
 *  - The WMILIB MOF class.
 *  - What ksecdd is used for.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
#ifndef FILE_DEVICE_USB
#define FILE_DEVICE_USB 0x00000022u
#endif

/* USBD.SYS helpers: the exports this project catalogued in usbd.c. */
NTKERNELAPI ULONG NTAPI USBD_AllocateHubNumber(VOID);
NTKERNELAPI VOID NTAPI USBD_ReleaseHubNumber(_In_ ULONG HubNumber);
NTKERNELAPI ULONG NTAPI USBD_CalculateUsbBandwidth(_In_ ULONG MaxPacketSize,
                                                   _In_ ULONG Period,
                                                   _In_ BOOLEAN Raw);
NTKERNELAPI PVOID NTAPI USBD_ParseConfigurationDescriptorEx(_In_ PVOID ConfigurationDescriptor,
                                                            _In_ PVOID StartPosition,
                                                            _In_ LONG InterfaceNumber,
                                                            _In_ LONG AlternateSetting,
                                                            _In_ LONG InterfaceClass,
                                                            _In_ LONG InterfaceSubClass,
                                                            _In_ LONG InterfaceProtocol);

#define UH_POOL_TAG 0x48625355u   /* 'Usbh' */
#define UH_MAX_PORTS 32

/* Observed strings. */
static const WCHAR g_UsbFlagsKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\usbflags";
static const WCHAR g_ValueIgnoreSerNum[] = L"IgnoreHWSerNum%04x%04x";
static const WCHAR g_ValueResetOnResume[] = L"ResetOnResume";
static const WCHAR g_ValueDisableOnSoftRemove[] = L"DisableOnSoftRemove";
static const WCHAR g_ValueRequestConfigOnReset[] = L"RequestConfigDescOnReset";
static const WCHAR g_ValueSkipBos[] = L"SkipBOSDescriptorQuery";
static const WCHAR g_ValueMsOsHang[] = L"MSOSDescriptorHang";
static const WCHAR g_ValueGlobalDelete[] = L"UxdGlobalDeleteOnDisconnect";

/* The compatibility overrides that matter per device. */
typedef struct _UH_COMPAT {
    BOOLEAN IgnoreHardwareSerialNumber;
    BOOLEAN ResetOnResume;
    BOOLEAN DisableOnSoftRemove;
    BOOLEAN RequestConfigDescriptorOnReset;
    BOOLEAN SkipBosDescriptorQuery;
    BOOLEAN MsOsDescriptorHang;
    BOOLEAN GlobalDeleteOnDisconnect;
} UH_COMPAT, *PUH_COMPAT;

typedef struct _UH_PORT {
    PDEVICE_OBJECT  Pdo;
    ULONG           PortNumber;
    ULONG           DeviceAddress;
    BOOLEAN         Connected;
    BOOLEAN         Enabled;
} UH_PORT, *PUH_PORT;

typedef struct _UH_HUB {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;
    KSPIN_LOCK      PortLock;
    UH_PORT         Ports[UH_MAX_PORTS];
    ULONG           PortCount;
    ULONG           HubNumber;          /* USBD_AllocateHubNumber */
    ULONG           BandwidthUsed;      /* USBD_CalculateUsbBandwidth */
    UH_COMPAT       Compat;
} UH_HUB, *PUH_HUB;

static UH_HUB g_Uh;

/* ------------------------------------------------------------------ */
/* Compatibility overrides (usbflags)                                  */
/* ------------------------------------------------------------------ */

/*
 * The usbflags key is the hub driver's compatibility database: per VID/PID (and
 * one global set) it says how to work around a misbehaving device.
 * GAP: the evaluation order and which values are per-device vs global.
 */
static VOID
UhLoadCompatibility(_Inout_ PUH_HUB Hub, _In_ USHORT VendorId, _In_ USHORT ProductId)
{
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING keyName;
    HANDLE key = NULL;

    UNREFERENCED_PARAMETER(VendorId);
    UNREFERENCED_PARAMETER(ProductId);

    RtlInitUnicodeString(&keyName, (PWSTR)g_UsbFlagsKey);
    InitializeObjectAttributes(&attributes, &keyName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&key, KEY_READ, &attributes))) {
        /* No overrides: behave standards-compliant. */
        RtlZeroMemory(&Hub->Compat, sizeof(Hub->Compat));
        return;
    }
    /* GAP: ZwQueryValueKey on the "IgnoreHWSerNum%04x%04x" name and the flags. */
    RtlZeroMemory(&Hub->Compat, sizeof(Hub->Compat));
    ZwClose(key);

    (VOID)g_ValueIgnoreSerNum;
    (VOID)g_ValueResetOnResume;
    (VOID)g_ValueDisableOnSoftRemove;
    (VOID)g_ValueRequestConfigOnReset;
    (VOID)g_ValueSkipBos;
    (VOID)g_ValueMsOsHang;
    (VOID)g_ValueGlobalDelete;
}

/* ------------------------------------------------------------------ */
/* Port reset                                                         */
/* ------------------------------------------------------------------ */

/*
 * After a port reset the hub has to wait for the device to settle; that is the
 * HAL import (KeStallExecutionProcessor) and not a timer.
 * GAP: the reset timing table and the retry count.
 */
static NTSTATUS
UhResetPort(_Inout_ PUH_HUB Hub, _In_ ULONG PortNumber)
{
    if (PortNumber >= Hub->PortCount) {
        return STATUS_UNSUCCESSFUL;
    }

    /* GAP: write the port reset feature through the USB stack. */
    KeStallExecutionProcessor(10000);   /* 10 ms settling, provisional */

    Hub->Ports[PortNumber].Enabled = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Port enumeration                                                   */
/* ------------------------------------------------------------------ */

/*
 * A newly connected port gets a PDO; the port table is what the PnP relations
 * query walks.
 * GAP: the descriptor read sequence and the device address assignment.
 */
static NTSTATUS
UhEnumeratePort(_Inout_ PUH_HUB Hub, _In_ ULONG PortNumber)
{
    PDEVICE_OBJECT pdo = NULL;
    KIRQL irql;
    NTSTATUS status;

    if (PortNumber >= Hub->PortCount) {
        return STATUS_UNSUCCESSFUL;
    }

    status = IoCreateDevice(Hub->Self->DriverObject, 0, NULL,
                            FILE_DEVICE_USB, 0, FALSE, &pdo);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    KeAcquireSpinLock(&Hub->PortLock, &irql);
    Hub->Ports[PortNumber].Pdo = pdo;
    Hub->Ports[PortNumber].Connected = TRUE;
    Hub->Ports[PortNumber].DeviceAddress = PortNumber + 1;  /* GAP: stack assigns */
    KeReleaseSpinLock(&Hub->PortLock, irql);

    /* Bandwidth is accounted per endpoint with the USBD helper. */
    Hub->BandwidthUsed += USBD_CalculateUsbBandwidth(64, 1, FALSE);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UhPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PUH_HUB hub = (PUH_HUB)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = STATUS_SUCCESS;

    if (stack->MinorFunction == IRP_MN_QUERY_DEVICE_RELATIONS &&
        stack->Parameters.QueryDeviceRelations.Type == BusRelations) {
        PDEVICE_RELATIONS relations;
        ULONG count = 0;
        ULONG i;
        KIRQL irql;

        KeAcquireSpinLock(&hub->PortLock, &irql);
        for (i = 0; i < hub->PortCount; i++) {
            if (hub->Ports[i].Connected && hub->Ports[i].Pdo != NULL) {
                count++;
            }
        }
        KeReleaseSpinLock(&hub->PortLock, irql);

        relations = (PDEVICE_RELATIONS)ExAllocatePool2(
            POOL_FLAG_NON_PAGED,
            FIELD_OFFSET(DEVICE_RELATIONS, Objects) + count * sizeof(PDEVICE_OBJECT),
            UH_POOL_TAG);
        if (relations != NULL) {
            relations->Count = 0;
            KeAcquireSpinLock(&hub->PortLock, &irql);
            for (i = 0; i < hub->PortCount; i++) {
                if (hub->Ports[i].Connected && hub->Ports[i].Pdo != NULL) {
                    relations->Objects[relations->Count++] = hub->Ports[i].Pdo;
                    ObReferenceObject(hub->Ports[i].Pdo);
                }
            }
            KeReleaseSpinLock(&hub->PortLock, irql);
            Irp->IoStatus.Information = (ULONG_PTR)relations;
        } else {
            status = STATUS_INSUFFICIENT_RESOURCES;
        }
    }

    Irp->IoStatus.Status = status;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI
UhPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PUH_HUB hub = (PUH_HUB)DeviceObject->DeviceExtension;

    if (hub->LowerDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(hub->LowerDevice, Irp);
    }
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* AddDevice / entry                                                  */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UhAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PUH_HUB hub;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(UH_HUB), NULL,
                            FILE_DEVICE_USB, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    hub = (PUH_HUB)deviceObject->DeviceExtension;
    RtlZeroMemory(hub, sizeof(*hub));
    hub->Self = deviceObject;
    KeInitializeSpinLock(&hub->PortLock);

    hub->LowerDevice = IoAttachDeviceToDeviceStack(deviceObject, Pdo);
    if (hub->LowerDevice == NULL) {
        IoDeleteDevice(deviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    hub->HubNumber = USBD_AllocateHubNumber();
    hub->PortCount = 1;                 /* GAP: read from the hub descriptor */
    UhLoadCompatibility(hub, 0, 0);
    (VOID)UhResetPort(hub, 0);
    (VOID)UhEnumeratePort(hub, 0);

    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    (VOID)&g_ValueGlobalDelete;
    (VOID)&USBD_ParseConfigurationDescriptorEx;
    (VOID)&USBD_ReleaseHubNumber;
    (VOID)IoWMIRegistrationControl;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Uh, sizeof(g_Uh));

    DriverObject->DriverExtension->AddDevice = UhAddDevice;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = UhPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UhPassThrough;
    DriverObject->MajorFunction[IRP_MJ_PNP] = UhPnpDispatch;
    return STATUS_SUCCESS;
}