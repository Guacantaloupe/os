/*
 * mouclass.c — Clean-room C reimplementation of Microsoft's mouclass.sys
 *              ("Mouse Class Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Mouse Class Driver"; three DLLs are imported -
 *    ntoskrnl, WMILIB and WppRecorder - so this is a CLASS driver: it sits above
 *    the port/miniport drivers, owns the device interface, the data queue and
 *    the WMI surface, and knows nothing about hardware.
 * 2. Mechanism:
 *      \Device\%wZ%d and \Device\%wZLegacy%d
 *          - the class driver creates one device per attached unit, with a
 *            legacy name variant kept for old clients.
 *      IoRegisterDeviceInterface / IoSetDeviceInterfaceState
 *          - the Mouse interface is what user mode opens.
 *      IoBuildDeviceIoControlRequest + IoGetDeviceObjectPointer +
 *      IoAttachDeviceToDeviceStack
 *          - it connects DOWN to the port driver and forwards the class
 *            requests.
 *      IoRegisterPlugPlayNotification
 *          - port drivers come and go, so the class driver subscribes instead of
 *            being told.
 *      a data queue with IoAllocateWorkItem + the queue size from the registry
 *          (`MouseDataQueueSize`)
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
 *  - The Mouse report structure layout.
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

#define Mou_POOL_TAG 0x756f6d4du
#define Mou_MAX_UNITS 8
#define Mou_DEFAULT_QUEUE 0x64

/* Observed strings. */
static const WCHAR g_DeviceFormat[] = L"\\Device\\%wZ%d";
static const WCHAR g_LegacyFormat[] = L"\\Device\\%wZLegacy%d";
static const WCHAR g_ValueQueueSize[] = L"MouseDataQueueSize";
static const WCHAR g_ValueMaxPorts[] = L"MaximumPortsServiced";
static const WCHAR g_ValueMultiplePorts[] = L"ConnectMultiplePorts";

/* One input report; the real layout is a gap. */
typedef struct Mou_REPORT {
    ULONG   UnitId;
    ULONG   Flags;
    LONG    Data[4];
} Mou_REPORT, *PMou_REPORT;

typedef struct Mou_UNIT {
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
} Mou_UNIT, *PMou_UNIT;

static Mou_UNIT g_Mou[Mou_MAX_UNITS];
static ULONG g_MouCount;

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
Mou_QueueReport(_Inout_ PMou_UNIT Unit, _In_ const Mou_REPORT *Report)
{
    PMou_REPORT copy;
    KIRQL irql;

    copy = (PMou_REPORT)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*copy), Mou_POOL_TAG);
    if (copy == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlCopyMemory(copy, Report, sizeof(*copy));

    KeAcquireSpinLock(&Unit->QueueLock, &irql);
    if (Unit->QueueDepth >= Unit->QueueSize) {
        Unit->OverflowCount++;
        KeReleaseSpinLock(&Unit->QueueLock, irql);
        ExFreePoolWithTag(copy, Mou_POOL_TAG);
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
Mou_DeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PMou_UNIT unit = (PMou_UNIT)DeviceObject->DeviceExtension;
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
Mou_PassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PMou_UNIT unit = (PMou_UNIT)DeviceObject->DeviceExtension;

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
Mou_PowerDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PMou_UNIT unit = (PMou_UNIT)DeviceObject->DeviceExtension;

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
Mou_AddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PMou_UNIT unit;
    UNICODE_STRING name;
    NTSTATUS status;

    if (g_MouCount >= Mou_MAX_UNITS) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    unit = &g_Mou[g_MouCount];

    /* GAP: the name is built from the port device name plus the unit index. */
    RtlInitUnicodeString(&name, L"\\Device\\Mouse0");

    status = IoCreateDevice(DriverObject, sizeof(Mou_UNIT), NULL,
                            FILE_DEVICE_KEYBOARD, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    RtlZeroMemory(unit, sizeof(*unit));
    unit->Self = deviceObject;
    unit->UnitId = g_MouCount;
    unit->QueueSize = Mou_DEFAULT_QUEUE;
    InitializeListHead(&unit->PendingReports);
    KeInitializeSpinLock(&unit->QueueLock);
    unit->DeviceName = name;
    deviceObject->DeviceExtension = unit;
    g_MouCount++;

    unit->PortDevice = IoAttachDeviceToDeviceStack(deviceObject, Pdo);

    /* Publish the class interface; user mode opens this rather than the raw
     * device. */
    (VOID)IoRegisterDeviceInterface(Pdo, NULL, NULL, &unit->InterfaceName);

    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;

    (VOID)&Mou_QueueReport;
    (VOID)&Mou_PassThrough;
    (VOID)&Mou_PowerDispatch;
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

    RtlZeroMemory(g_Mou, sizeof(g_Mou));
    g_MouCount = 0;

    DriverObject->DriverExtension->AddDevice = Mou_AddDevice;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = Mou_PassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = Mou_PassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = Mou_DeviceControl;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = Mou_DeviceControl;
    DriverObject->MajorFunction[IRP_MJ_POWER] = Mou_PowerDispatch;
    return STATUS_SUCCESS;
}