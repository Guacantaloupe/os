/*
 * kbdclass.c — Clean-room C reimplementation of Microsoft's kbdclass.sys
 *              ("Keyboard Class Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Keyboard Class Driver"; three DLLs are imported -
 *    ntoskrnl, WMILIB and WppRecorder - so this is a CLASS driver: it sits above
 *    the port/miniport drivers, owns the device interface, the data queue and
 *    the WMI surface, and knows nothing about hardware.
 * 2. Mechanism:
 *      \Device\%wZ%d and \Device\%wZLegacy%d
 *          - the class driver creates one device per attached unit, with a
 *            legacy name variant kept for old clients.
 *      IoRegisterDeviceInterface / IoSetDeviceInterfaceState
 *          - the Keyboard interface is what user mode opens.
 *      IoBuildDeviceIoControlRequest + IoGetDeviceObjectPointer +
 *      IoAttachDeviceToDeviceStack
 *          - it connects DOWN to the port driver and forwards the class
 *            requests.
 *      IoRegisterPlugPlayNotification
 *          - port drivers come and go, so the class driver subscribes instead of
 *            being told.
 *      a data queue with IoAllocateWorkItem + the queue size from the registry
 *          (`KeyboardDataQueueSize`)
 *          - incoming reports are buffered because user mode reads at its own
 *            pace; the string table even carries the ring-buffer-overflow
 *            message that this queue produces.
 *      SeSinglePrivilegeCheck + RtlVerifyVersionInfo
 *          - some class IOCTLs need a privilege, and behaviour is version-gated.
 *      WppRecorder + WMILIB - tracing and management.
 * 3. Skeleton-level: the class request set and the exact report structures are
 *    gaps.
 *
 * Documented gaps (marked inline):
 *  - The internal connect IOCTL and its service callback signature.
 *  - The Keyboard report structure layout.
 *  - The queue drain policy when user mode is slow.
 *  - Which IOCTLs require the privilege check.
 *  - The WMI data block definitions.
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

#define Kbd_POOL_TAG 0x64626b4bu
#define Kbd_MAX_UNITS 8
#define Kbd_DEFAULT_QUEUE 0x64

/* Observed strings. */
static const WCHAR g_DeviceFormat[] = L"\\Device\\%wZ%d";
static const WCHAR g_LegacyFormat[] = L"\\Device\\%wZLegacy%d";
static const WCHAR g_ValueQueueSize[] = L"KeyboardDataQueueSize";
static const WCHAR g_ValueMaxPorts[] = L"MaximumPortsServiced";
static const WCHAR g_ValueMultiplePorts[] = L"ConnectMultiplePorts";

/* One input report; the real layout is a gap. */
typedef struct Kbd_REPORT {
    ULONG   UnitId;
    ULONG   Flags;
    LONG    Data[4];
} Kbd_REPORT, *PKbd_REPORT;

typedef struct Kbd_UNIT {
    PDEVICE_OBJECT      Self;
    PDEVICE_OBJECT      PortDevice;
    PFILE_OBJECT        PortFileObject;
    PVOID               ClassService;       /* service callback from the port */
    PVOID               ClassDeviceObject;
    UNICODE_STRING      DeviceName;
    UNICODE_STRING      InterfaceName;
    ULONG               UnitId;
    ULONG               QueueSize;
    KSPIN_LOCK          QueueLock;
    LIST_ENTRY          PendingReports;
    ULONG               QueueDepth;
    ULONG               OverflowCount;
} Kbd_UNIT, *PKbd_UNIT;

static Kbd_UNIT g_Kbd[Kbd_MAX_UNITS];
static ULONG g_KbdCount;

/* ------------------------------------------------------------------ */
/* Data queue (ring buffer)                                          */
/* ------------------------------------------------------------------ */

/*
 * Reports are queued so user mode can read at its own pace. When the queue is
 * full the oldest entry is dropped and the overflow is counted - the string
 * table carries the message that reports this to the event log.
 * GAP: the drain policy and the real overflow behaviour.
 */
static NTSTATUS
Kbd_QueueReport(_Inout_ PKbd_UNIT Unit, _In_ const Kbd_REPORT *Report)
{
    PKbd_REPORT copy;
    KIRQL irql;

    copy = (PKbd_REPORT)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*copy), Kbd_POOL_TAG);
    if (copy == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlCopyMemory(copy, Report, sizeof(*copy));

    KeAcquireSpinLock(&Unit->QueueLock, &irql);
    if (Unit->QueueDepth >= Unit->QueueSize) {
        Unit->OverflowCount++;
        KeReleaseSpinLock(&Unit->QueueLock, irql);
        ExFreePoolWithTag(copy, Kbd_POOL_TAG);
        return STATUS_UNSUCCESSFUL;
    }
    InsertTailList(&Unit->PendingReports, (PLIST_ENTRY)copy);
    Unit->QueueDepth++;
    KeReleaseSpinLock(&Unit->QueueLock, irql);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Class connect / dispatch                                          */
/* ------------------------------------------------------------------ */

/*
 * The port driver hands over a service callback through the internal connect
 * IOCTL; everything after that arrives as reports through it.
 * GAP: the IOCTL value and the callback signature.
 */
static NTSTATUS NTAPI
Kbd_DeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PKbd_UNIT unit = (PKbd_UNIT)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = STATUS_SUCCESS;

    switch (stack->Parameters.DeviceIoControl.IoControlCode) {
    default:
        /* GAP: the class request set. */
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    (VOID)unit;
    return status;
}

static NTSTATUS NTAPI
Kbd_PassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PKbd_UNIT unit = (PKbd_UNIT)DeviceObject->DeviceExtension;

    if (unit->PortDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(unit->PortDevice, Irp);
    }
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
Kbd_PowerDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PKbd_UNIT unit = (PKbd_UNIT)DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    if (unit->PortDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return PoCallDriver(unit->PortDevice, Irp);
    }
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* AddDevice / entry                                                  */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
Kbd_AddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PKbd_UNIT unit;
    UNICODE_STRING name;
    NTSTATUS status;

    if (g_KbdCount >= Kbd_MAX_UNITS) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    unit = &g_Kbd[g_KbdCount];

    /* GAP: the name is built from the port device name plus the unit index. */
    RtlInitUnicodeString(&name, L"\\Device\\Keyboard0");

    status = IoCreateDevice(DriverObject, sizeof(Kbd_UNIT), NULL,
                            FILE_DEVICE_KEYBOARD, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    RtlZeroMemory(unit, sizeof(*unit));
    unit->Self = deviceObject;
    unit->UnitId = g_KbdCount;
    unit->QueueSize = Kbd_DEFAULT_QUEUE;
    InitializeListHead(&unit->PendingReports);
    KeInitializeSpinLock(&unit->QueueLock);
    unit->DeviceName = name;
    deviceObject->DeviceExtension = unit;
    g_KbdCount++;

    unit->PortDevice = IoAttachDeviceToDeviceStack(deviceObject, Pdo);

    /* Publish the class interface; user mode opens this rather than the raw
     * device. */
    (VOID)IoRegisterDeviceInterface(Pdo, NULL, NULL, &unit->InterfaceName);

    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;

    (VOID)&Kbd_QueueReport;
    (VOID)&Kbd_PassThrough;
    (VOID)&Kbd_PowerDispatch;
    (VOID)g_DeviceFormat;
    (VOID)g_LegacyFormat;
    (VOID)g_ValueMaxPorts;
    (VOID)g_ValueMultiplePorts;
    (VOID)g_ValueQueueSize;
    (VOID)IoRegisterPlugPlayNotification;
    (VOID)IoBuildDeviceIoControlRequest;
    (VOID)SeSinglePrivilegeCheck;
    (VOID)RtlVerifyVersionInfo;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(g_Kbd, sizeof(g_Kbd));
    g_KbdCount = 0;

    DriverObject->DriverExtension->AddDevice = Kbd_AddDevice;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = Kbd_PassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = Kbd_PassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = Kbd_DeviceControl;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = Kbd_DeviceControl;
    DriverObject->MajorFunction[IRP_MJ_POWER] = Kbd_PowerDispatch;
    return STATUS_SUCCESS;
}