/*
 * serenum.c — Clean-room C reimplementation of Microsoft's serenum.sys
 *             ("Serial Port Enumerator")
 *
 * Methodology: the five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription reads "Serial Port Enumerator"; the string table
 *    carries Serenum, "Serial Number", PnPRev, \Serial\, PortName, Identifier.
 * 2. Mechanism: from the imports, grouped below.
 * Evidence: ../../analysis/serenum_analysis.md
 *
 * Import groups:
 *
 *   IoCreateDevice / IoAttachDeviceToDeviceStack / IoDeleteDevice
 *       - the enumerator is an upper filter over a serial port device
 *   IoRegisterDeviceInterface
 *       - it also publishes itself as an interface so clients can find it
 *   KeInitializeSemaphore + KeInitializeEvent
 *       - the serial port is an exclusive resource: one probe at a time, and
 *         the probe has to block waiting for the device to answer. A spin lock
 *         cannot express that, which is exactly why the semaphore is here.
 *   KeInitializeSpinLock
 *       - protects the child PDO list
 *
 * Documented gaps (marked inline):
 *  - The Serenum probe sequence (timing, baud rate).
 *  - The Identifier / Serial Number / PnPRev registry value formats.
 *  - The child hardware id composition.
 *  - The device interface GUID.
 *  - Retry/back-off after a failed probe.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define SE_POOL_TAG 0x6e726553u   /* 'Sern' */
#define SE_MAX_CHILDREN 8
#define SE_PROBE_TIMEOUT_MS 250   /* GAP: provisional */

/* Observed registry value names. */
static const WCHAR g_ValueDebugLevel[] = L"DebugLevel";
static const WCHAR g_ValueIdentifier[] = L"Identifier";
static const WCHAR g_ValueSerialNumber[] = L"Serial Number";
static const WCHAR g_ValuePnPRev[] = L"PnPRev";

typedef struct _SE_CHILD {
    PDEVICE_OBJECT  Pdo;
    BOOLEAN         Present;
} SE_CHILD, *PSE_CHILD;

typedef struct _SE_DEVICE {
    PDEVICE_OBJECT      Self;
    PDEVICE_OBJECT      LowerDevice;
    KSEMAPHORE          PortLock;       /* one probe at a time */
    KEVENT              ProbeEvent;     /* wait for the port to answer */
    KSPIN_LOCK          ChildLock;
    SE_CHILD            Children[SE_MAX_CHILDREN];
    ULONG               ChildCount;
    UNICODE_STRING      InterfaceName;
} SE_DEVICE, *PSE_DEVICE;

/* ------------------------------------------------------------------ */
/* Probe (semaphore-serialised)                                        */
/* ------------------------------------------------------------------ */

/*
 * Ask the serial port whether a PnP device is attached.
 * The semaphore is what makes this safe: the port is exclusive, so a second
 * probe must wait rather than race.
 * GAP: the Serenum handshake itself (DTR/RTS toggling, baud, reply framing).
 */
static NTSTATUS
SeProbePort(_Inout_ PSE_DEVICE Device, _Out_ PBOOLEAN Found)
{
    LARGE_INTEGER timeout;
    NTSTATUS status;

    *Found = FALSE;

    status = KeWaitForSingleObject(&Device->PortLock, Executive, KernelMode, FALSE, NULL);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    timeout.QuadPart = -((LONGLONG)SE_PROBE_TIMEOUT_MS * 10000);
    (VOID)KeWaitForSingleObject(&Device->ProbeEvent, Executive, KernelMode, FALSE, &timeout);

    /* GAP: the probe result interpretation. */
    *Found = FALSE;

    KeReleaseSemaphore(&Device->PortLock, 0, 1, FALSE);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Child list                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS
SeQueryBusRelations(_Inout_ PSE_DEVICE Device, _In_ PIRP Irp)
{
    PDEVICE_RELATIONS relations;
    ULONG count = 0;
    ULONG i;
    KIRQL irql;

    KeAcquireSpinLock(&Device->ChildLock, &irql);
    for (i = 0; i < Device->ChildCount; i++) {
        if (Device->Children[i].Present && Device->Children[i].Pdo != NULL) {
            count++;
        }
    }
    KeReleaseSpinLock(&Device->ChildLock, irql);

    relations = (PDEVICE_RELATIONS)ExAllocatePool2(
        POOL_FLAG_NON_PAGED,
        FIELD_OFFSET(DEVICE_RELATIONS, Objects) + count * sizeof(PDEVICE_OBJECT),
        SE_POOL_TAG);
    if (relations == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    relations->Count = 0;

    KeAcquireSpinLock(&Device->ChildLock, &irql);
    for (i = 0; i < Device->ChildCount; i++) {
        if (Device->Children[i].Present && Device->Children[i].Pdo != NULL) {
            relations->Objects[relations->Count++] = Device->Children[i].Pdo;
            ObReferenceObject(Device->Children[i].Pdo);
        }
    }
    KeReleaseSpinLock(&Device->ChildLock, irql);

    Irp->IoStatus.Information = (ULONG_PTR)relations;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
SePnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PSE_DEVICE device = (PSE_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = STATUS_SUCCESS;

    switch (stack->MinorFunction) {
    case IRP_MN_QUERY_DEVICE_RELATIONS:
        if (stack->Parameters.QueryDeviceRelations.Type == BusRelations) {
            status = SeQueryBusRelations(device, Irp);
        }
        break;

    case IRP_MN_START_DEVICE:
    {
        BOOLEAN found = FALSE;

        (VOID)SeProbePort(device, &found);
        break;
    }

    case IRP_MN_REMOVE_DEVICE:
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(device->LowerDevice, Irp);
        IoDetachDevice(device->LowerDevice);
        IoDeleteDevice(device->Self);
        return status;

    default:
        break;
    }

    Irp->IoStatus.Status = status;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                       */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
SeAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PSE_DEVICE device;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(SE_DEVICE), NULL,
                            FILE_DEVICE_SERIAL_PORT, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    device = (PSE_DEVICE)deviceObject->DeviceExtension;
    RtlZeroMemory(device, sizeof(*device));
    device->Self = deviceObject;

    KeInitializeSemaphore(&device->PortLock, 1, 1);   /* one probe at a time */
    KeInitializeEvent(&device->ProbeEvent, NotificationEvent, FALSE);
    KeInitializeSpinLock(&device->ChildLock);

    device->LowerDevice = IoAttachDeviceToDeviceStack(deviceObject, Pdo);
    if (device->LowerDevice == NULL) {
        IoDeleteDevice(deviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Publish ourselves so clients can find the enumerator.
     * GAP: the interface GUID. */
    (VOID)IoRegisterDeviceInterface(Pdo, NULL, NULL, &device->InterfaceName);

    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    (VOID)g_ValueDebugLevel;
    (VOID)g_ValueIdentifier;
    (VOID)g_ValueSerialNumber;
    (VOID)g_ValuePnPRev;

    DriverObject->DriverExtension->AddDevice = SeAddDevice;
    DriverObject->MajorFunction[IRP_MJ_PNP] = SePnpDispatch;
    return STATUS_SUCCESS;
}