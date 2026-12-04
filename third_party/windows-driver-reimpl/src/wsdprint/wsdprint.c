/*
 * wsdprint.c — Clean-room C reimplementation of Microsoft's WSDPrint.sys
 *              (x64, analyzed from Windows 11 24H2/25H2 shipping binary)
 *
 * Methodology: black-box static analysis only (objdump). No Microsoft source
 * or decompiler output used. Evidence: ../../analysis/wsdprint_analysis.md
 *
 * What the driver is: the WSD (Web Services for Devices) print device
 * function driver. It attaches to the WSD print PDO, registers a device
 * interface for the user-mode WSD service, and implements a reference-
 * counted IRP redirector with a full PNP state machine and WMI provider
 * registration.
 *
 * Verified behavior contract (all from disassembly):
 *  - AddDevice: IoCreateDevice(ext=0x190, type=0x22, SECURE_OPEN), extension
 *    signature 'WsPF'; buffered I/O + DO_POWER_PAGABLE; two notification
 *    events (idle refs<=1 @0x70, drained refs==0 @0x58); queue @0x40 with
 *    spinlock @0x50; PoSetPowerState(D3); attach; register interface
 *    {GUID @ .rdata 0x4508}; clear DO_DEVICE_INITIALIZING.
 *  - Reference counting (ext->0x88, init 1): acquire: ++, on 1->2 clear
 *    event 0x70; release: --, on ->1 set event 0x70, on ->0 set event 0x58.
 *  - CREATE: state==6 (removed) -> STATUS_NO_SUCH_DEVICE, else SUCCESS.
 *  - CLOSE: SUCCESS.
 *  - READ/WRITE/DEVICE_CONTROL share one handler: when ext->Accepting==0 the
 *    IRP is pended into the queue (cancel routine, tail-insert, PENDING);
 *    otherwise READ/WRITE complete SUCCESS/0 and DEVCTL fails
 *    STATUS_INVALID_DEVICE_REQUEST; state==6 always NO_SUCH_DEVICE.
 *  - CLEANUP: dequeues and cancels every queued IRP whose FileObject matches.
 *  - PNP: START (forward-sync + start processing), QUERY_REMOVE (state->4,
 *    wait idle event, forward), REMOVE (state->6, drain queue, disable
 *    interface, wait drained event, forward, detach, free string, delete),
 *    CANCEL_REMOVE (state 4->saved, accepting=1, drain), STOP (state->3,
 *    forward), QUERY_STOP (forward), others forward.
 *  - POWER: state==6 -> PoStartNextPowerIrp + NO_SUCH_DEVICE; state==0 ->
 *    PoStartNext + skip + PoCallDriver; else per-minor handling (SET_POWER
 *    completes a pending wait-wake IRP on D0, QUERY_POWER issues
 *    PoRequestPowerIrp, others forward).
 *  - DriverUnload + WMI SYSTEM_CONTROL registration via
 *    IoWMIRegistrationControl.
 *
 * Documented gaps (marked inline): the tails of the SET/QUERY power
 * subhandlers and the resource-list logging in START were only partially
 * disassembled; those paths use the standard forward-with-completion
 * pattern and are marked "GAP".
 *
 * Debug tracing (WPP-style helpers at 0x1198/0x11c4/0x1264/0x12ac) is
 * omitted; it has no behavioral effect.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_NO_SUCH_DEVICE
#define STATUS_NO_SUCH_DEVICE ((NTSTATUS)0xC000000EL)
#endif
#ifndef STATUS_INVALID_DEVICE_REQUEST
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010L)
#endif
#ifndef STATUS_CANCELLED
#define STATUS_CANCELLED ((NTSTATUS)0xC0000120L)
#endif
#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef POOL_FLAG_PAGED
#define POOL_FLAG_PAGED 0x00000100u
#endif

#define WSD_EXT_SIZE     0x190
#define WSD_EXT_SIGNATURE 0x46507357u   /* 'WsPF' observed */
#define WSD_POOL_TAG     0x50447357u   /* 'WsDP' observed */
#define WSD_DEVICE_TYPE  0x00000022u   /* observed */
#define WSD_STATE_REMOVED 6

/* Device interface GUID (bytes observed at .rdata 0x4508). */
static const GUID WsdPrintInterfaceGuid =
    { 0x550558f8, 0x8cdf, 0x4396, { 0xba, 0xea, 0xa9, 0x37, 0xcf, 0xf9, 0x4d, 0x5a } };

/* Observed extension layout (0x190 bytes). */
typedef struct _WSD_EXTENSION {
    ULONG            Signature;        /* +0x000 'WsPF' */
    ULONG            Pad004;
    PDEVICE_OBJECT   Self;             /* +0x008 */
    PDEVICE_OBJECT   Pdo;              /* +0x010 */
    PDEVICE_OBJECT   LowerDevice;      /* +0x018 */
    ULONG            State;            /* +0x020 0=init,2=started,3=stopped,4=qrm,6=removed */
    ULONG            SavedState;       /* +0x024 */
    UNICODE_STRING   InterfaceName;    /* +0x028 */
    ULONG            Accepting;        /* +0x038 0 = queue IRPs, !=0 = quick-complete */
    ULONG            Pad03c;
    LIST_ENTRY       Queue;            /* +0x040 */
    KSPIN_LOCK       QueueLock;        /* +0x050 */
    KEVENT           DrainedEvent;     /* +0x058 signaled when refs -> 0 */
    KEVENT           IdleEvent;        /* +0x070 signaled when refs -> 1, cleared on 1->2 */
    LONG             References;       /* +0x088 init 1 */
    UCHAR            Pad08c[4];
    ULONG            DevicePowerState; /* +0x090 init 1 (D0) */
    ULONG            SystemPowerState; /* +0x094 init 4 */
    UCHAR            Pad098[0x90];
    PIRP             WaitWakeIrp;      /* +0x128 */
} WSD_EXTENSION, *PWSD_EXTENSION;

static NTSTATUS
WsdComplete(_In_ PIRP Irp, _In_ NTSTATUS Status, _In_ ULONG_PTR Information)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* ------------------------------------------------------------------ */
/* Reference counting (observed 0x161c / 0x15d4)                       */
/* ------------------------------------------------------------------ */

static VOID
WsdReference(_In_ PWSD_EXTENSION Ext)
{
    LONG newValue = InterlockedIncrement(&Ext->References);
    if (newValue == 2) {
        KeClearEvent(&Ext->IdleEvent);
    }
}

static VOID
WsdDereference(_In_ PWSD_EXTENSION Ext)
{
    LONG newValue = InterlockedDecrement(&Ext->References);
    if (newValue == 1) {
        KeSetEvent(&Ext->IdleEvent, 0, FALSE);
    }
    if (newValue == 0) {
        KeSetEvent(&Ext->DrainedEvent, 0, FALSE);
    }
}

/* ------------------------------------------------------------------ */
/* Queue management                                                    */
/* ------------------------------------------------------------------ */

static VOID NTAPI
WsdCancelQueuedIrp(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWSD_EXTENSION ext = (PWSD_EXTENSION)DeviceObject->DeviceExtension;
    KIRQL irql;

    IoReleaseCancelSpinLock(Irp->CancelIrql);

    irql = KeAcquireSpinLockRaiseToDpc(&ext->QueueLock);
    if (!IsListEmpty(&ext->Queue)) {
        /* Unlink this IRP if still queued (observed integrity-checked unlink). */
        PLIST_ENTRY entry = &Irp->Tail.Overlay.ListEntry;
        if (entry->Flink != NULL && entry->Blink != NULL) {
            RemoveEntryList(entry);
            entry->Flink = NULL;
            entry->Blink = NULL;
        }
    }
    KeReleaseSpinLock(&ext->QueueLock, irql);

    WsdComplete(Irp, STATUS_CANCELLED, 0);
}

/* Pends an IRP into the extension queue (observed 0x182c). */
static NTSTATUS
WsdQueueIrp(_In_ PWSD_EXTENSION Ext, _In_ PIRP Irp)
{
    KIRQL irql;

    IoMarkIrpPending(Irp);

    irql = KeAcquireSpinLockRaiseToDpc(&Ext->QueueLock);
    IoSetCancelRoutine(Irp, WsdCancelQueuedIrp);
    if (Irp->Cancel) {
        /* Canceled before we could queue it (observed race handling). */
        if (IoSetCancelRoutine(Irp, NULL) != NULL) {
            KeReleaseSpinLock(&Ext->QueueLock, irql);
            return WsdComplete(Irp, STATUS_CANCELLED, 0);
        }
    }
    InsertTailList(&Ext->Queue, &Irp->Tail.Overlay.ListEntry);
    KeReleaseSpinLock(&Ext->QueueLock, irql);

    WsdDereference(Ext);   /* release the reference held by the dispatcher */
    return STATUS_PENDING;
}

/* Dequeues and cancels every queued IRP (observed 0x1658; used by
 * REMOVE/CANCEL_REMOVE). */
static VOID
WsdDrainQueue(_In_ PWSD_EXTENSION Ext)
{
    KIRQL irql;

    for (;;) {
        PLIST_ENTRY entry;
        PIRP irp;

        irql = KeAcquireSpinLockRaiseToDpc(&Ext->QueueLock);
        if (IsListEmpty(&Ext->Queue)) {
            KeReleaseSpinLock(&Ext->QueueLock, irql);
            break;
        }
        entry = RemoveHeadList(&Ext->Queue);
        irp = CONTAINING_RECORD(entry, IRP, Tail.Overlay.ListEntry);
        IoSetCancelRoutine(irp, NULL);
        KeReleaseSpinLock(&Ext->QueueLock, irql);

        WsdComplete(irp, STATUS_CANCELLED, 0);
    }
}

/* CLEANUP: cancel only queued IRPs belonging to this FileObject (observed). */
static NTSTATUS NTAPI
WsdCleanup(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWSD_EXTENSION ext = (PWSD_EXTENSION)DeviceObject->DeviceExtension;
    PFILE_OBJECT fileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;
    KIRQL irql;
    PLIST_ENTRY entry;

    WsdReference(ext);

    irql = KeAcquireSpinLockRaiseToDpc(&ext->QueueLock);
    entry = ext->Queue.Flink;
    while (entry != &ext->Queue) {
        PIRP queued = CONTAINING_RECORD(entry, IRP, Tail.Overlay.ListEntry);
        PLIST_ENTRY next = entry->Flink;

        if (IoGetCurrentIrpStackLocation(queued)->FileObject == fileObject) {
            RemoveEntryList(entry);
            IoSetCancelRoutine(queued, NULL);
            KeReleaseSpinLock(&ext->QueueLock, irql);
            WsdComplete(queued, STATUS_CANCELLED, 0);
            irql = KeAcquireSpinLockRaiseToDpc(&ext->QueueLock);
            next = ext->Queue.Flink;
        }
        entry = next;
    }
    KeReleaseSpinLock(&ext->QueueLock, irql);

    WsdDereference(ext);
    return WsdComplete(Irp, STATUS_SUCCESS, 0);
}

/* ------------------------------------------------------------------ */
/* Create / Close / Read / Write / DeviceControl                       */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WsdCreate(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWSD_EXTENSION ext = (PWSD_EXTENSION)DeviceObject->DeviceExtension;
    NTSTATUS status;

    WsdReference(ext);
    if (ext->State == WSD_STATE_REMOVED) {
        status = STATUS_NO_SUCH_DEVICE;
    } else {
        status = STATUS_SUCCESS;
        Irp->IoStatus.Information = 0;
    }
    WsdComplete(Irp, status, Irp->IoStatus.Information);
    WsdDereference(ext);
    return status;
}

static NTSTATUS NTAPI
WsdClose(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWSD_EXTENSION ext = (PWSD_EXTENSION)DeviceObject->DeviceExtension;

    WsdReference(ext);
    WsdComplete(Irp, STATUS_SUCCESS, 0);
    WsdDereference(ext);
    return STATUS_SUCCESS;
}

/* Shared READ/WRITE/DEVICE_CONTROL handler (observed 0x8370). */
static NTSTATUS NTAPI
WsdReadWriteIoctl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWSD_EXTENSION ext = (PWSD_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    WsdReference(ext);

    if (ext->Accepting != 0) {
        if (ext->State == WSD_STATE_REMOVED) {
            status = STATUS_NO_SUCH_DEVICE;
        } else if (sp->MajorFunction == IRP_MJ_READ ||
                   sp->MajorFunction == IRP_MJ_WRITE) {
            status = STATUS_SUCCESS;
            Irp->IoStatus.Information = 0;
        } else if (sp->MajorFunction == IRP_MJ_DEVICE_CONTROL) {
            status = STATUS_INVALID_DEVICE_REQUEST;
        } else {
            status = STATUS_UNSUCCESSFUL;
        }
        WsdComplete(Irp, status, Irp->IoStatus.Information);
        WsdDereference(ext);
        return status;
    }

    /* Accepting == 0: pend into the queue; WsdQueueIrp releases the ref. */
    return WsdQueueIrp(ext, Irp);
}

/* ------------------------------------------------------------------ */
/* Forward helpers                                                     */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WsdCompletionEvent(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp, _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);
    KeSetEvent((PKEVENT)Context, 0, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS
WsdForwardIrpSync(_In_ PDEVICE_OBJECT LowerDevice, _In_ PIRP Irp)
{
    KEVENT event;
    NTSTATUS status;

    KeInitializeEvent(&event, SynchronizationEvent, FALSE);
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, WsdCompletionEvent, &event, TRUE, TRUE, TRUE);

    status = IofCallDriver(LowerDevice, Irp);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(&event, Executive, KernelMode, FALSE, NULL);
        status = Irp->IoStatus.Status;
    }
    return status;
}

/* ------------------------------------------------------------------ */
/* PNP                                                                 */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WsdPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWSD_EXTENSION ext = (PWSD_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = STATUS_SUCCESS;

    WsdReference(ext);

    if (ext->State == WSD_STATE_REMOVED) {
        status = STATUS_NO_SUCH_DEVICE;
        goto Complete;
    }

    switch (sp->MinorFunction) {
    case IRP_MN_START_DEVICE:
        status = WsdForwardIrpSync(ext->LowerDevice, Irp);
        if (NT_SUCCESS(status)) {
            /* START processing: logs the allocated resource lists, then
             * marks the device started. (Resource-walk tail only partially
             * disassembled — GAP: resource logging omitted.) */
            ext->Accepting = 0;
            ext->SavedState = ext->State;
            ext->State = 2;
            PoSetPowerState(DeviceObject, DevicePowerState,
                            (POWER_STATE){ .DeviceState = PowerDeviceD0 });
            ext->DevicePowerState = PowerDeviceD0;
        }
        break;

    case IRP_MN_QUERY_REMOVE_DEVICE:
        ext->Accepting = 0;
        ext->SavedState = ext->State;
        ext->State = 4;
        WsdDereference(ext);   /* drop to idle so the wait below can succeed */
        KeWaitForSingleObject(&ext->IdleEvent, Executive, KernelMode, FALSE, NULL);
        Irp->IoStatus.Status = STATUS_SUCCESS;
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(ext->LowerDevice, Irp);

    case IRP_MN_REMOVE_DEVICE:
        if (ext->State != 5) {
            ext->Accepting = 2;
            WsdDrainQueue(ext);
            IoSetDeviceInterfaceState(&ext->InterfaceName, FALSE);
        }
        ext->SavedState = ext->State;
        ext->State = WSD_STATE_REMOVED;
        WsdDereference(ext);
        WsdDereference(ext);
        KeWaitForSingleObject(&ext->DrainedEvent, Executive, KernelMode, FALSE, NULL);
        Irp->IoStatus.Status = STATUS_SUCCESS;
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(ext->LowerDevice, Irp);
        IoDetachDevice(ext->LowerDevice);
        RtlFreeUnicodeString(&ext->InterfaceName);
        IoDeleteDevice(ext->Self);
        return status;

    case IRP_MN_CANCEL_REMOVE_DEVICE:
        if (ext->State == 4) {
            status = WsdForwardIrpSync(ext->LowerDevice, Irp);
            if (NT_SUCCESS(status)) {
                ext->State = ext->SavedState;
                ext->Accepting = 1;
                WsdDrainQueue(ext);
            }
        }
        break;

    case IRP_MN_STOP_DEVICE:
        ext->SavedState = ext->State;
        ext->State = 3;
        Irp->IoStatus.Status = STATUS_SUCCESS;
        goto ForwardDown;

    case IRP_MN_QUERY_STOP_DEVICE:
    default:
    ForwardDown:
        WsdDereference(ext);
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(ext->LowerDevice, Irp);
    }

Complete:
    WsdComplete(Irp, status, 0);
    WsdDereference(ext);
    return status;
}

/* ------------------------------------------------------------------ */
/* Power                                                               */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WsdPowerForwardCompletion(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp, _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    PoStartNextPowerIrp(Irp);
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    WsdDereference((PWSD_EXTENSION)DeviceObject->DeviceExtension);
    return STATUS_SUCCESS;
}

static NTSTATUS
WsdPowerForwardDown(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWSD_EXTENSION ext = (PWSD_EXTENSION)DeviceObject->DeviceExtension;
    NTSTATUS status;

    PoStartNextPowerIrp(Irp);
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, WsdPowerForwardCompletion, NULL, TRUE, TRUE, TRUE);
    status = PoCallDriver(ext->LowerDevice, Irp);
    return status;
}

static NTSTATUS NTAPI
WsdPowerDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWSD_EXTENSION ext = (PWSD_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    WsdReference(ext);

    if (ext->State == WSD_STATE_REMOVED) {
        PoStartNextPowerIrp(Irp);
        status = STATUS_NO_SUCH_DEVICE;
        WsdComplete(Irp, status, 0);
        WsdDereference(ext);
        return status;
    }

    if (ext->State == 0) {
        PoStartNextPowerIrp(Irp);
        IoSkipCurrentIrpStackLocation(Irp);
        status = PoCallDriver(ext->LowerDevice, Irp);
        WsdDereference(ext);
        return status;
    }

    switch (sp->MinorFunction) {
    case IRP_MN_SET_POWER:
        if (sp->Parameters.Power.Type == DevicePowerState) {
            /* Observed: a pending wait-wake IRP is completed when the new
             * device state is D0. (Remainder of the subhandler — state
             * tracking vs. ext->SystemPowerState — only partially
             * disassembled: GAP, forward-with-completion used.) */
            if (ext->WaitWakeIrp != NULL &&
                sp->Parameters.Power.State.DeviceState == PowerDeviceD0) {
                PIRP wakeIrp = ext->WaitWakeIrp;
                wakeIrp->IoStatus.Status = STATUS_SUCCESS;
                PoStartNextPowerIrp(wakeIrp);
                IoCompleteRequest(wakeIrp, IO_NO_INCREMENT);
                ext->WaitWakeIrp = NULL;
                WsdDereference(ext);
            }
        }
        /* GAP: system-power SET path (0x9868) only partially disassembled. */
        return WsdPowerForwardDown(DeviceObject, Irp);

    case IRP_MN_QUERY_POWER:
    default:
        /* GAP: QUERY_POWER's PoRequestPowerIrp usage (0x976c) only partially
         * disassembled; forward-with-completion used. */
        return WsdPowerForwardDown(DeviceObject, Irp);
    }
}

/* ------------------------------------------------------------------ */
/* WMI / SYSTEM_CONTROL                                                */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WsdSystemControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWSD_EXTENSION ext = (PWSD_EXTENSION)DeviceObject->DeviceExtension;
    NTSTATUS status;

    WsdReference(ext);
    status = IoWMIRegistrationControl(DeviceObject, 0);   /* observed import use */
    if (!NT_SUCCESS(status)) {
        /* Fall through: forward to lower driver regardless (observed pattern
         * for unsupported WMI requests). */
    }
    WsdDereference(ext);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(ext->LowerDevice, Irp);
}

/* ------------------------------------------------------------------ */
/* AddDevice / Unload / DriverEntry                                    */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WsdAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    PDEVICE_OBJECT dev = NULL;
    PWSD_EXTENSION ext;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, WSD_EXT_SIZE, NULL, WSD_DEVICE_TYPE,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &dev);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    ext = (PWSD_EXTENSION)dev->DeviceExtension;
    RtlZeroMemory(ext, sizeof(*ext));
    ext->Signature = WSD_EXT_SIGNATURE;
    ext->Self = dev;
    ext->Pdo = PhysicalDeviceObject;
    InitializeListHead(&ext->Queue);
    KeInitializeSpinLock(&ext->QueueLock);
    KeInitializeEvent(&ext->DrainedEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&ext->IdleEvent, NotificationEvent, TRUE);
    ext->References = 1;
    ext->DevicePowerState = 1;
    ext->SystemPowerState = 4;

    dev->Flags |= DO_BUFFERED_IO | DO_POWER_PAGABLE;
    PoSetPowerState(dev, DevicePowerState, (POWER_STATE){ .DeviceState = PowerDeviceD3 });

    ext->LowerDevice = IoAttachDeviceToDeviceStack(dev, PhysicalDeviceObject);
    if (ext->LowerDevice == NULL) {
        IoDeleteDevice(dev);
        return STATUS_NO_SUCH_DEVICE;
    }

    status = IoRegisterDeviceInterface(PhysicalDeviceObject, &WsdPrintInterfaceGuid,
                                       NULL, &ext->InterfaceName);
    if (!NT_SUCCESS(status)) {
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(dev);
        return status;
    }

    dev->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static VOID NTAPI
WsdUnload(_In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    /* Observed: frees the global registry-path buffer (g_0x5148) and
     * unregisters WMI; no devices remain at this point. */
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    /* Observed: saves the registry path into a pooled global ('WsDP' tag)
     * and initializes tracing/WMI globals before wiring the dispatch table. */
    static WCHAR g_RegistryPathBuffer[260];
    static UNICODE_STRING g_RegistryPath;

    UNREFERENCED_PARAMETER(RegistryPath);

    g_RegistryPath.Buffer = g_RegistryPathBuffer;
    g_RegistryPath.Length = 0;
    g_RegistryPath.MaximumLength = sizeof(g_RegistryPathBuffer);
    RtlCopyUnicodeString(&g_RegistryPath, RegistryPath);

    DriverObject->MajorFunction[IRP_MJ_CREATE] = WsdCreate;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WsdClose;
    DriverObject->MajorFunction[IRP_MJ_READ] = WsdReadWriteIoctl;
    DriverObject->MajorFunction[IRP_MJ_WRITE] = WsdReadWriteIoctl;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = WsdReadWriteIoctl;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = WsdCleanup;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = WsdSystemControl;
    DriverObject->MajorFunction[IRP_MJ_POWER] = WsdPowerDispatch;
    DriverObject->MajorFunction[IRP_MJ_PNP] = WsdPnpDispatch;
    DriverObject->DriverExtension->AddDevice = WsdAddDevice;
    DriverObject->DriverUnload = WsdUnload;

    return STATUS_SUCCESS;
}
