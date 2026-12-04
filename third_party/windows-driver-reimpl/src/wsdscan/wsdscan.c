/*
 * wsdscan.c — Clean-room C reimplementation of Microsoft's WSDScan.sys
 *             (x64, analyzed from Windows 11 24H2/25H2 build 10.0.26100.9974)
 *
 * Methodology: black-box static analysis only (objdump). No Microsoft source
 * or decompiler output used. Evidence: ../../analysis/wsdscan_analysis.md
 *
 * What the driver is: the WSD (Web Services for Devices) scan device function
 * driver ("Web Service Based Scan Device Driver"). It attaches to the WSD scan
 * PDO, registers GUID_DEVINTERFACE_STI for the user-mode WSD stack, and
 * implements a reference-counted IRP redirector with a full PNP state machine,
 * a split system/device power state machine with work-item deferral, and
 * WPP/ETW trace provider registration (omitted here, no behavioral effect).
 *
 * Verified behavior contract (all from disassembly):
 *  - AddDevice: IoCreateDevice(ext=0x190, type=0x22 FILE_DEVICE_SCANNER,
 *    SECURE_OPEN), signature 'WsSF'; DO_BUFFERED_IO + DO_POWER_PAGABLE;
 *    PoSetPowerState(D3); attach; register interface
 *    {6bdd1fc6-810f-11d0-bec7-08002be2092f}; clear DO_DEVICE_INITIALIZING.
 *  - Reference counting (ext+0x88, init 1): acquire ++ (1->2 clears idle
 *    event), release -- (->1 sets idle event, ->0 sets drained event).
 *  - CREATE: state==6 (removed) -> STATUS_NO_SUCH_DEVICE, else SUCCESS.
 *  - CLOSE: SUCCESS.
 *  - READ/WRITE share one handler: Accepting==0 -> pend into queue (cancel
 *    routine, tail insert, PENDING); otherwise READ/WRITE complete
 *    SUCCESS/0, state==6 -> NO_SUCH_DEVICE, other majors -> UNSUCCESSFUL.
 *  - DEVICE_CONTROL (own handler, no IOCTL-code check): cancels every queued
 *    IRP whose FileObject matches the caller's, completes SUCCESS.
 *  - Queue engine (observed 0x1c68): dequeues head; canceled IRPs are
 *    completed CANCELLED (or dropped if a cancel routine race was lost);
 *    Accepting==2 -> NO_SUCH_DEVICE; else the IRP is re-processed through
 *    the read/write handler; stops when an IRP pends again.
 *  - PNP: START (forward-sync, then D0 + enable interface + write registry
 *    values + ShutdownIfUnusedDelay=0 + drain), QUERY_REMOVE (state->4),
 *    REMOVE (state->6, drain, disable interface, wait drained, forward,
 *    detach, free, delete), CANCEL_REMOVE (state 4->saved, drain),
 *    STOP (state->3, forward), QUERY_STOP (state->2, wait idle, forward),
 *    CANCEL_STOP (state 2->saved, drain), QUERY_CAPABILITIES (version/size
 *    check, forward-sync, cache 0x40 bytes), QUERY_PNP_DEVICE_STATE
 *    (forward-sync, optional Information|=2), SURPRISE_REMOVAL (state->5,
 *    drain, disable interface, forward), others forward.
 *  - POWER: state==6 -> PoStartNext + NO_SUCH_DEVICE; state==0 -> PoStartNext
 *    + skip + PoCallDriver; minors WAIT_WAKE/POWER_SEQUENCE forward;
 *    SET_POWER splits on Parameters.Power.Type: System -> record state and
 *    forward with completion (completion re-issues via PoRequestPowerIrp);
 *    Device -> D0 completes a pending stored IRP, power-up forwards with
 *    completion, power-down defers to a work item; QUERY_POWER: System ->
 *    same as SET, Device D0 -> finish success, else work item.
 *
 * Documented gaps (marked inline): the capability-bit validation in the
 * system-power reissue path (observed 0x2494) and the writer of the ext+0x8c
 * problem-state flag are only partially recovered; those paths use the
 * standard pattern and are marked "GAP".
 *
 * Debug tracing (WPP helpers + runtime-resolved WmiTraceMessage/WmiQuery-
 * TraceInformation/EtwRegisterClassicProvider/EtwUnregister/PsGetVersion,
 * CFG-dispatched) is omitted; it has no behavioral effect.
 */

#include <ddk/ntddk.h>

/* Not declared by the MinGW DDK headers (project convention, see null.c). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64 Flags, SIZE_T NumberOfBytes, ULONG Tag);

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
#ifndef STATUS_NO_MEMORY
#define STATUS_NO_MEMORY ((NTSTATUS)0xC0000017L)
#endif
#ifndef POOL_FLAG_PAGED
#define POOL_FLAG_PAGED 0x00000100u
#endif
#ifndef PLUGPLAY_REGKEY_DRIVER
#define PLUGPLAY_REGKEY_DRIVER 2
#endif
#ifndef WMIREG_ACTION_DEREGISTER
#define WMIREG_ACTION_DEREGISTER 2
#endif

#define WSD_EXT_SIZE      0x190
#define WSD_EXT_SIGNATURE 0x46537357u   /* 'WsSF' observed */
#define WSD_POOL_TAG      0x53447357u   /* 'WsDS' observed */
#define WSD_DEVICE_TYPE   0x00000022u   /* FILE_DEVICE_SCANNER, observed */
#define WSD_STATE_REMOVED 6

/* Registry access mask used for the device hardware key and ServerSettings
 * (observed literal 0x20006). */
#define WSD_KEY_ACCESS 0x20006u

/* Device interface GUID (bytes observed at .rdata 0x55e8):
 * {6bdd1fc6-810f-11d0-bec7-08002be2092f} (GUID_DEVINTERFACE_STI). */
static const GUID WsdScanInterfaceGuid =
    { 0x6bdd1fc6, 0x810f, 0x11d0, { 0xbe, 0xc7, 0x08, 0x00, 0x2b, 0xe2, 0x09, 0x2f } };

/* PNP-X device property key (bytes observed at .rdata 0x55f8/0x5610):
 * {656a3bb3-ecc0-43fd-8477-4ae0404a96cd}, pids 0x1005 / 0x3000. */
static const DEVPROPKEY WsdPnpXPropertyKey =
    { { 0x656a3bb3, 0xecc0, 0x43fd, { 0x84, 0x77, 0x4a, 0xe0, 0x40, 0x4a, 0x96, 0xcd } }, 0x1005 };
static const DEVPROPKEY WsdPnpXFriendlyNameKey =
    { { 0x656a3bb3, 0xecc0, 0x43fd, { 0x84, 0x77, 0x4a, 0xe0, 0x40, 0x4a, 0x96, 0xcd } }, 0x3000 };

/* Observed extension layout (0x190 bytes). */
typedef struct _WSD_EXTENSION {
    ULONG            Signature;        /* +0x000 'WsSF' */
    ULONG            Pad004;
    PDEVICE_OBJECT   Self;             /* +0x008 */
    PDEVICE_OBJECT   Pdo;              /* +0x010 */
    PDEVICE_OBJECT   LowerDevice;      /* +0x018 */
    ULONG            State;            /* +0x020 0=init,1=started,2=qstop,3=stopped,
                                          4=qremove,5=surprise-removed,6=removed */
    ULONG            SavedState;       /* +0x024 */
    UNICODE_STRING   InterfaceName;    /* +0x028 */
    ULONG            Accepting;        /* +0x038 0=queue,1=started,2=removing */
    ULONG            Pad03c;
    LIST_ENTRY       Queue;            /* +0x040 */
    KSPIN_LOCK       QueueLock;        /* +0x050 */
    KEVENT           DrainedEvent;     /* +0x058 signaled when refs -> 0 */
    KEVENT           IdleEvent;        /* +0x070 signaled when refs -> 1, cleared on 1->2 */
    LONG             References;       /* +0x088 init 1 */
    UCHAR            ProblemState;     /* +0x08c writer unknown (GAP) */
    UCHAR            Pad08d[3];
    ULONG            SystemPowerState; /* +0x090 init 1 (PowerSystemWorking) */
    ULONG            DevicePowerState; /* +0x094 init 4 (D3); 1 (D0) after START */
    DEVICE_CAPABILITIES Capabilities;  /* +0x0e8 cached by QUERY_CAPABILITIES (0x40 bytes) */
    PIRP             PendedPowerIrp;   /* +0x128 */
    UCHAR            Pad130[0x60];     /* +0x130 unreferenced in observed code */
} WSD_EXTENSION, *PWSD_EXTENSION;

/* The observed queue links IRPs through Tail.Overlay.Thread/AuxiliaryBuffer
 * (offset 0xa8), not through Tail.Overlay.ListEntry. */
#define WsdQueueEntry(Irp) ((PLIST_ENTRY)&(Irp)->Tail.Overlay.Thread)

typedef NTSTATUS (NTAPI *WSD_POWER_WORK_CALLBACK)(
    _In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp, _In_ ULONG MinorType);

typedef struct _WSD_POWER_WORK_CONTEXT {   /* observed 0x28 bytes, tag 'WsDS' */
    PDEVICE_OBJECT DeviceObject;           /* +0x00 */
    PIRP           Irp;                    /* +0x08 */
    ULONG          MinorType;              /* +0x10 */
    ULONG          Pad14;
    WSD_POWER_WORK_CALLBACK Callback;      /* +0x18 */
    PIO_WORKITEM   WorkItem;               /* +0x20 */
} WSD_POWER_WORK_CONTEXT, *PWSD_POWER_WORK_CONTEXT;

static NTSTATUS
WsdComplete(_In_ PIRP Irp, _In_ NTSTATUS Status, _In_ ULONG_PTR Information)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* ------------------------------------------------------------------ */
/* Reference counting (observed 0x1c2c / 0x1be4)                       */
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
    RemoveEntryList(WsdQueueEntry(Irp));
    KeReleaseSpinLock(&ext->QueueLock, irql);

    WsdComplete(Irp, STATUS_CANCELLED, 0);
}

/* Pends an IRP into the extension queue (observed 0x1e3c). */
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
    InsertTailList(&Ext->Queue, WsdQueueEntry(Irp));
    KeReleaseSpinLock(&Ext->QueueLock, irql);

    WsdDereference(Ext);   /* release the reference held by the dispatcher */
    return STATUS_PENDING;
}

static NTSTATUS NTAPI WsdReadWriteDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp);

/* Drain/process engine (observed 0x1c68). Dequeues each IRP: canceled ones
 * complete CANCELLED (a lost cancel-race drops the entry silently);
 * Accepting==2 fails with NO_SUCH_DEVICE; anything else is re-processed
 * through the read/write handler. Stops when an IRP pends again. */
static VOID
WsdProcessQueue(_In_ PWSD_EXTENSION Ext)
{
    LIST_ENTRY cancelled;
    KIRQL irql;

    InitializeListHead(&cancelled);

    for (;;) {
        PLIST_ENTRY entry;
        PIRP irp;
        PDRIVER_CANCEL oldCancel;

        irql = KeAcquireSpinLockRaiseToDpc(&Ext->QueueLock);
        if (IsListEmpty(&Ext->Queue)) {
            KeReleaseSpinLock(&Ext->QueueLock, irql);
            break;
        }
        entry = RemoveHeadList(&Ext->Queue);
        irp = CONTAINING_RECORD(entry, IRP, Tail.Overlay.Thread);
        oldCancel = IoSetCancelRoutine(irp, NULL);
        if (irp->Cancel) {
            if (oldCancel != NULL) {
                InsertTailList(&cancelled, entry);
            }
            /* else: lost the cancel race — the entry is already dequeued and
             * owned by the canceller; observed code re-self-links it. */
            KeReleaseSpinLock(&Ext->QueueLock, irql);
            continue;
        }
        KeReleaseSpinLock(&Ext->QueueLock, irql);

        if (Ext->Accepting == 2) {
            WsdComplete(irp, STATUS_NO_SUCH_DEVICE, 0);
            continue;
        }
        if (WsdReadWriteDispatch(Ext->Self, irp) == STATUS_PENDING) {
            break;
        }
    }

    while (!IsListEmpty(&cancelled)) {
        PLIST_ENTRY entry = RemoveHeadList(&cancelled);
        PIRP irp = CONTAINING_RECORD(entry, IRP, Tail.Overlay.Thread);
        WsdComplete(irp, STATUS_CANCELLED, 0);
    }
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
    }
    WsdComplete(Irp, status, 0);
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

/* Shared READ/WRITE handler (observed 0x93a0). */
static NTSTATUS NTAPI
WsdReadWriteDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWSD_EXTENSION ext = (PWSD_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    WsdReference(ext);

    if (ext->Accepting == 0) {
        /* Queue active: pend the IRP; WsdQueueIrp releases the ref. */
        return WsdQueueIrp(ext, Irp);
    }

    if (ext->State == WSD_STATE_REMOVED) {
        status = STATUS_NO_SUCH_DEVICE;
    } else if (sp->MajorFunction == IRP_MJ_READ ||
               sp->MajorFunction == IRP_MJ_WRITE) {
        status = STATUS_SUCCESS;
    } else if (sp->MajorFunction == IRP_MJ_DEVICE_CONTROL) {
        status = STATUS_INVALID_DEVICE_REQUEST;
    } else {
        status = STATUS_UNSUCCESSFUL;
    }
    WsdComplete(Irp, status, 0);
    WsdDereference(ext);
    return status;
}

/* DEVICE_CONTROL (observed 0x1840, non-paged): no IOCTL-code check — every
 * request cancels the queued IRPs belonging to the caller's FileObject. */
static NTSTATUS NTAPI
WsdDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWSD_EXTENSION ext = (PWSD_EXTENSION)DeviceObject->DeviceExtension;
    PFILE_OBJECT fileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;
    LIST_ENTRY cancelled;
    KIRQL irql;
    PLIST_ENTRY entry;

    InitializeListHead(&cancelled);
    WsdReference(ext);

    irql = KeAcquireSpinLockRaiseToDpc(&ext->QueueLock);
    entry = ext->Queue.Flink;
    while (entry != &ext->Queue) {
        PLIST_ENTRY next = entry->Flink;
        PIRP queued = CONTAINING_RECORD(entry, IRP, Tail.Overlay.Thread);

        if (IoGetCurrentIrpStackLocation(queued)->FileObject == fileObject) {
            RemoveEntryList(entry);
            if (IoSetCancelRoutine(queued, NULL) != NULL) {
                InsertTailList(&cancelled, entry);
            }
            /* else: cancel race lost — drop the entry without completing. */
        }
        entry = next;
    }
    KeReleaseSpinLock(&ext->QueueLock, irql);

    while (!IsListEmpty(&cancelled)) {
        PLIST_ENTRY done = RemoveHeadList(&cancelled);
        PIRP queued = CONTAINING_RECORD(done, IRP, Tail.Overlay.Thread);
        WsdComplete(queued, STATUS_CANCELLED, 0);
    }

    WsdComplete(Irp, STATUS_SUCCESS, 0);
    WsdDereference(ext);
    return STATUS_SUCCESS;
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

/* Forward down and wait (observed 0x9984: copy stack, completion 0x1bb0 with
 * invoke-on-all, event wait, returns final status). */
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
/* START post-processing (observed 0x9a54 / 0x1464 / 0x19ec)           */
/* ------------------------------------------------------------------ */

/* Reads a device property (DEVPROPKEY when Key != NULL, else property 0 via
 * IoGetDeviceProperty) and writes it as REG_SZ under ValueName in the
 * device's hardware key (observed 0x1464). */
static NTSTATUS
WsdWritePropertyToRegistry(_In_ PDEVICE_OBJECT Pdo, _In_opt_ const DEVPROPKEY *Key,
                           _In_ PCWSTR ValueName)
{
    PVOID buffer;
    ULONG required = 0;
    DEVPROPTYPE type = DEVPROP_TYPE_STRING;
    HANDLE keyHandle = NULL;
    UNICODE_STRING valueName;
    UNICODE_STRING valueData;
    NTSTATUS status;

    buffer = ExAllocatePool2(POOL_FLAG_PAGED, 0x400, WSD_POOL_TAG);
    if (buffer == NULL) {
        return STATUS_NO_MEMORY;
    }

    if (Key != NULL) {
        status = IoGetDevicePropertyData(Pdo, Key, 0, 0, 0x3fe, buffer, &required, &type);
    } else {
        ULONG resultLength = 0;
        status = IoGetDeviceProperty(Pdo, DevicePropertyDeviceDescription,
                                     0x3fe, buffer, &resultLength);
    }
    if (!NT_SUCCESS(status)) {
        goto Exit;
    }

    status = IoOpenDeviceRegistryKey(Pdo, PLUGPLAY_REGKEY_DRIVER, WSD_KEY_ACCESS, &keyHandle);
    if (!NT_SUCCESS(status)) {
        goto Exit;
    }

    RtlInitUnicodeString(&valueName, ValueName);
    RtlInitUnicodeString(&valueData, (PCWSTR)buffer);
    status = ZwSetValueKey(keyHandle, &valueName, 0, REG_SZ,
                           valueData.Buffer, valueData.Length + sizeof(WCHAR));
    ZwClose(keyHandle);

Exit:
    ExFreePool(buffer);
    return status;
}

/* Opens the StillImage ServerSettings key and writes ShutdownIfUnusedDelay=0
 * (observed 0x19ec; unconditional at every START). */
static NTSTATUS
WsdResetShutdownIfUnusedDelay(VOID)
{
    static const WCHAR kServerSettings[] =
        L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\StillImage\\ServerSettings";
    static const WCHAR kValueName[] = L"ShutdownIfUnusedDelay";
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING keyPath;
    UNICODE_STRING valueName;
    HANDLE keyHandle = NULL;
    ULONG zero = 0;
    NTSTATUS status;

    RtlInitUnicodeString(&keyPath, kServerSettings);
    InitializeObjectAttributes(&attributes, &keyPath,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    status = ZwOpenKey(&keyHandle, WSD_KEY_ACCESS, &attributes);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    RtlInitUnicodeString(&valueName, kValueName);
    status = ZwSetValueKey(keyHandle, &valueName, 0, REG_DWORD, &zero, sizeof(zero));
    ZwClose(keyHandle);
    return status;
}

/* START success path (observed 0x9a54): report D0, enable the interface,
 * persist PNP-X properties, reset the WSD shutdown delay, mark started and
 * release the queued IRPs. (The allocated-resource list walk in the original
 * only feeds debug tracing — GAP: omitted.) */
static NTSTATUS
WsdStartDevice(_In_ PWSD_EXTENSION Ext)
{
    NTSTATUS status;

    PoSetPowerState(Ext->Self, DevicePowerState,
                    (POWER_STATE){ .DeviceState = PowerDeviceD0 });

    status = IoSetDeviceInterfaceState(&Ext->InterfaceName, TRUE);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WsdWritePropertyToRegistry(Ext->Pdo, &WsdPnpXPropertyKey, L"CreateFileName");
    WsdWritePropertyToRegistry(Ext->Pdo, &WsdPnpXFriendlyNameKey, L"PNPX_FriendlyName");
    WsdResetShutdownIfUnusedDelay();

    Ext->SavedState = Ext->State;
    Ext->State = 1;
    Ext->Accepting = 1;
    WsdProcessQueue(Ext);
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
            status = WsdStartDevice(ext);
        }
        break;

    case IRP_MN_QUERY_REMOVE_DEVICE:
        ext->Accepting = 0;
        ext->SavedState = ext->State;
        ext->State = 4;
        goto QueryWaitForward;

    case IRP_MN_QUERY_STOP_DEVICE:
        ext->Accepting = 0;
        ext->SavedState = ext->State;
        ext->State = 2;
    QueryWaitForward:
        /* Observed 0x978e: both query minors converge here — drop to idle,
         * wait for the idle event, then forward with SUCCESS preset. */
        WsdDereference(ext);
        KeWaitForSingleObject(&ext->IdleEvent, Executive, KernelMode, FALSE, NULL);
        Irp->IoStatus.Status = STATUS_SUCCESS;
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(ext->LowerDevice, Irp);

    case IRP_MN_REMOVE_DEVICE:
        ext->Accepting = 2;
        WsdProcessQueue(ext);
        IoSetDeviceInterfaceState(&ext->InterfaceName, FALSE);
        ext->SavedState = ext->State;
        ext->State = WSD_STATE_REMOVED;
        WsdDereference(ext);
        WsdDereference(ext);   /* also drop the base reference (observed) */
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
                WsdProcessQueue(ext);
            }
        }
        break;

    case IRP_MN_STOP_DEVICE:
        ext->SavedState = ext->State;
        ext->State = 3;
        Irp->IoStatus.Status = STATUS_SUCCESS;
        goto ForwardDown;

    case IRP_MN_CANCEL_STOP_DEVICE:
        if (ext->State == 2) {
            status = WsdForwardIrpSync(ext->LowerDevice, Irp);
            if (NT_SUCCESS(status)) {
                ext->State = ext->SavedState;
                ext->Accepting = 1;
                WsdProcessQueue(ext);
            }
        }
        break;

    case IRP_MN_QUERY_CAPABILITIES: {
        PDEVICE_CAPABILITIES caps = sp->Parameters.DeviceCapabilities.Capabilities;
        if (caps == NULL || caps->Version != 1 || caps->Size < 0x40) {
            status = STATUS_UNSUCCESSFUL;
            break;
        }
        status = WsdForwardIrpSync(ext->LowerDevice, Irp);
        if (NT_SUCCESS(status)) {
            RtlCopyMemory(&ext->Capabilities, caps, 0x40);
        }
        break;
    }

    case IRP_MN_QUERY_PNP_DEVICE_STATE:
        status = WsdForwardIrpSync(ext->LowerDevice, Irp);
        if (ext->ProblemState) {
            Irp->IoStatus.Information |= 2;   /* observed; writer of the flag GAP */
        }
        break;

    case IRP_MN_SURPRISE_REMOVAL:
        ext->Accepting = 2;
        WsdProcessQueue(ext);
        ext->SavedState = ext->State;
        ext->State = 5;
        IoSetDeviceInterfaceState(&ext->InterfaceName, FALSE);
        Irp->IoStatus.Status = STATUS_SUCCESS;
        goto ForwardDown;

    default:
    ForwardDown:
        /* Observed 0x957e: the reference is held across the forward and
         * released afterwards. */
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(ext->LowerDevice, Irp);
        WsdDereference(ext);
        return status;
    }

Complete:
    WsdComplete(Irp, status, 0);
    WsdDereference(ext);
    return status;
}

/* ------------------------------------------------------------------ */
/* Power                                                               */
/* ------------------------------------------------------------------ */

/* PoStartNext + skip + PoCallDriver (observed 0xa788). Does not dereference;
 * callers balance the reference. */
static NTSTATUS
WsdStartNextAndForward(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWSD_EXTENSION ext = (PWSD_EXTENSION)DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(ext->LowerDevice, Irp);
}

/* Finish a power IRP (observed 0x23c8): for non-device-set-power IRPs that
 * succeeded, forward further down after stamping the status; otherwise
 * complete locally. Releases the dispatch reference. */
static NTSTATUS
WsdFinishPowerIrp(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp,
                  _In_ ULONG MinorType, _In_ NTSTATUS Status)
{
    PWSD_EXTENSION ext = (PWSD_EXTENSION)DeviceObject->DeviceExtension;
    NTSTATUS result;

    if (MinorType != IRP_MN_SET_POWER && NT_SUCCESS(Status)) {
        Irp->IoStatus.Status = Status;
        result = WsdStartNextAndForward(DeviceObject, Irp);
        WsdDereference(ext);
        return result;
    }

    PoStartNextPowerIrp(Irp);
    result = WsdComplete(Irp, Status, 0);
    WsdDereference(ext);
    return result;
}

/* Quiesce device activity (observed 0xa9f0): stop accepting, drop two
 * references, wait for idle, re-acquire them. */
static NTSTATUS
WsdQuiesce(_In_ PWSD_EXTENSION Ext)
{
    Ext->Accepting = 0;
    WsdDereference(Ext);
    WsdDereference(Ext);
    KeWaitForSingleObject(&Ext->IdleEvent, Executive, KernelMode, FALSE, NULL);
    WsdReference(Ext);
    WsdReference(Ext);
    return STATUS_SUCCESS;
}

/* Device power state work item (observed 0xa2f0): record the new device
 * power state, report it to the power manager, release queued IRPs on D0,
 * then finish the original IRP. */
static NTSTATUS NTAPI
WsdDevicePowerWorkItem(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp, _In_ ULONG MinorType)
{
    PWSD_EXTENSION ext = (PWSD_EXTENSION)DeviceObject->DeviceExtension;
    ULONG newState = IoGetCurrentIrpStackLocation(Irp)->Parameters.Power.State.DeviceState;
    ULONG oldState = ext->DevicePowerState;
    NTSTATUS status = STATUS_SUCCESS;

    ext->DevicePowerState = newState;

    if (newState == oldState) {
        if (newState == PowerDeviceD0) {
            ext->Accepting = 1;
            WsdProcessQueue(ext);
        }
    } else {
        if (oldState == PowerDeviceD0) {
            status = WsdQuiesce(ext);
        }
        PoSetPowerState(ext->Self, DevicePowerState, (POWER_STATE){ .DeviceState = newState });
        if (newState == PowerDeviceD0) {
            ext->Accepting = 1;
            WsdProcessQueue(ext);
        }
    }

    return WsdFinishPowerIrp(DeviceObject, Irp, MinorType, status);
}

/* Query-power work item (observed 0xa2a0): quiesce, then finish. */
static NTSTATUS NTAPI
WsdQueryPowerWorkItem(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp, _In_ ULONG MinorType)
{
    PWSD_EXTENSION ext = (PWSD_EXTENSION)DeviceObject->DeviceExtension;
    NTSTATUS status = WsdQuiesce(ext);

    return WsdFinishPowerIrp(DeviceObject, Irp, MinorType, status);
}

/* Work-item trampoline (observed 0xaa60: context arrives as arg2). */
static VOID NTAPI
WsdPowerWorkTrampoline(_In_opt_ PVOID IoObject, _In_opt_ PVOID Context,
                       _In_ PIO_WORKITEM IoWorkItem)
{
    PWSD_POWER_WORK_CONTEXT ctx = (PWSD_POWER_WORK_CONTEXT)Context;

    UNREFERENCED_PARAMETER(IoObject);
    UNREFERENCED_PARAMETER(IoWorkItem);

    ctx->Callback(ctx->DeviceObject, ctx->Irp, ctx->MinorType);
    IoFreeWorkItem(ctx->WorkItem);
    ExFreePool(ctx);
}

/* Queue a power work item (observed 0x2610): 0x28-byte context, mark the
 * current stack pending, queue at CriticalWorkQueue. */
static NTSTATUS
WsdQueuePowerWorkItem(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp,
                      _In_ ULONG MinorType, _In_ WSD_POWER_WORK_CALLBACK Callback)
{
    PWSD_POWER_WORK_CONTEXT ctx;

    ctx = (PWSD_POWER_WORK_CONTEXT)ExAllocatePool2(POOL_FLAG_PAGED,
                                                   sizeof(*ctx), WSD_POOL_TAG);
    if (ctx == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    ctx->WorkItem = IoAllocateWorkItem(DeviceObject);
    if (ctx->WorkItem == NULL) {
        ExFreePool(ctx);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    ctx->DeviceObject = DeviceObject;
    ctx->Irp = Irp;
    ctx->MinorType = MinorType;
    ctx->Callback = Callback;

    IoMarkIrpPending(Irp);
    IoQueueWorkItemEx(ctx->WorkItem, WsdPowerWorkTrampoline, CriticalWorkQueue, ctx);
    return STATUS_PENDING;
}

/* Completion for a device SET_POWER forwarded down (observed 0x21c0). */
static NTSTATUS NTAPI
WsdDevicePowerCompletion(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp, _In_ PVOID Context)
{
    PWSD_EXTENSION ext = (PWSD_EXTENSION)DeviceObject->DeviceExtension;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(Context);

    if (!NT_SUCCESS(Irp->IoStatus.Status)) {
        PoStartNextPowerIrp(Irp);
        WsdDereference(ext);
        return STATUS_SUCCESS;
    }

    status = WsdQueuePowerWorkItem(DeviceObject, Irp, IRP_MN_SET_POWER,
                                   WsdDevicePowerWorkItem);
    if (status != STATUS_PENDING) {
        WsdFinishPowerIrp(DeviceObject, Irp, IRP_MN_SET_POWER, status);
    }
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* PoRequestPowerIrp completion (observed 0x2290): complete the stored IRP
 * with the re-issued IRP's outcome. The binary matches the legacy callback
 * signature exactly: Context arrives in r9 and the outcome is read through
 * the IoStatusBlock stack argument. */
static VOID NTAPI
WsdPowerRequestComplete(_In_ PDEVICE_OBJECT DeviceObject, _In_ UCHAR MinorFunction,
                        _In_ POWER_STATE PowerState, _In_opt_ PVOID Context,
                        _In_ PIO_STATUS_BLOCK IoStatus)
{
    PWSD_EXTENSION ext = (PWSD_EXTENSION)Context;
    PIRP pended;

    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(MinorFunction);
    UNREFERENCED_PARAMETER(PowerState);

    pended = ext->PendedPowerIrp;
    if (pended != NULL) {
        pended->IoStatus.Status = IoStatus->Status;
        PoStartNextPowerIrp(pended);
        IoCompleteRequest(pended, IO_NO_INCREMENT);
        ext->PendedPowerIrp = NULL;
        WsdDereference(ext);
    }
}

/* Re-issue a system power IRP through the power manager (observed 0x2494).
 * GAP: the original validates the target state against the cached
 * DEVICE_CAPABILITIES (per-state table and wake bits at ext+0xec/0xf8/0x114);
 * only the range check is reproduced. */
static NTSTATUS
WsdReissueSystemPower(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWSD_EXTENSION ext = (PWSD_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    ULONG targetState = sp->Parameters.Power.State.SystemState;
    NTSTATUS status;

    if (targetState < PowerSystemWorking || targetState > PowerSystemMaximum) {
        status = STATUS_UNSUCCESSFUL;
        Irp->IoStatus.Status = status;
        PoStartNextPowerIrp(Irp);
        WsdComplete(Irp, status, 0);
        WsdDereference(ext);
        return status;
    }

    ext->PendedPowerIrp = Irp;
    status = PoRequestPowerIrp(ext->Pdo, sp->MinorFunction,
                               (POWER_STATE){ .SystemState = targetState },
                               WsdPowerRequestComplete, ext, NULL);
    if (!NT_SUCCESS(status)) {
        ext->PendedPowerIrp = NULL;
        Irp->IoStatus.Status = status;
        WsdComplete(Irp, status, 0);
        WsdDereference(ext);
    }
    return status;
}

/* Completion for a system power IRP forwarded down (observed 0x2330). */
static NTSTATUS NTAPI
WsdSystemPowerCompletion(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp, _In_ PVOID Context)
{
    PWSD_EXTENSION ext = (PWSD_EXTENSION)DeviceObject->DeviceExtension;

    UNREFERENCED_PARAMETER(Context);

    if (!NT_SUCCESS(Irp->IoStatus.Status)) {
        PoStartNextPowerIrp(Irp);
        WsdDereference(ext);
        return STATUS_SUCCESS;
    }

    WsdReissueSystemPower(DeviceObject, Irp);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* System power handling (observed 0xa8d8): record the target system state on
 * SET_POWER, then forward down with the re-issuing completion. */
static NTSTATUS
WsdSystemPowerDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWSD_EXTENSION ext = (PWSD_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);

    if (sp->MinorFunction == IRP_MN_SET_POWER) {
        ext->SystemPowerState = sp->Parameters.Power.State.SystemState;
    }

    IoMarkIrpPending(Irp);
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, WsdSystemPowerCompletion, NULL, TRUE, TRUE, TRUE);
    PoCallDriver(ext->LowerDevice, Irp);
    return STATUS_PENDING;
}

/* Device SET_POWER (observed 0xa428). */
static NTSTATUS
WsdDeviceSetPower(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWSD_EXTENSION ext = (PWSD_EXTENSION)DeviceObject->DeviceExtension;
    ULONG newState = IoGetCurrentIrpStackLocation(Irp)->Parameters.Power.State.DeviceState;
    NTSTATUS status;

    /* A pending stored power IRP is completed when D0 arrives (observed). */
    if (ext->PendedPowerIrp != NULL &&
        IoGetCurrentIrpStackLocation(ext->PendedPowerIrp)->MinorFunction == IRP_MN_SET_POWER &&
        newState == PowerDeviceD0) {
        PIRP pended = ext->PendedPowerIrp;
        pended->IoStatus.Status = STATUS_SUCCESS;
        PoStartNextPowerIrp(pended);
        IoCompleteRequest(pended, IO_NO_INCREMENT);
        ext->PendedPowerIrp = NULL;
        WsdDereference(ext);
    }

    if (newState < ext->DevicePowerState) {
        /* Powering up: forward first, update state in the completion. */
        IoMarkIrpPending(Irp);
        IoCopyCurrentIrpStackLocationToNext(Irp);
        IoSetCompletionRoutine(Irp, WsdDevicePowerCompletion, NULL, TRUE, TRUE, TRUE);
        PoCallDriver(ext->LowerDevice, Irp);
        return STATUS_PENDING;
    }

    /* Powering down (or no change): bookkeeping first via work item. */
    status = WsdQueuePowerWorkItem(DeviceObject, Irp, 1, WsdDevicePowerWorkItem);
    if (status != STATUS_PENDING) {
        return WsdFinishPowerIrp(DeviceObject, Irp, 1, status);
    }
    return STATUS_PENDING;
}

/* QUERY_POWER (observed 0xa7dc). */
static NTSTATUS
WsdQueryPower(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    if (sp->Parameters.Power.Type == SystemPowerState) {
        return WsdSystemPowerDispatch(DeviceObject, Irp);
    }

    if (sp->Parameters.Power.State.DeviceState == PowerDeviceD0) {
        return WsdFinishPowerIrp(DeviceObject, Irp, 1, STATUS_SUCCESS);
    }

    status = WsdQueuePowerWorkItem(DeviceObject, Irp, 1, WsdQueryPowerWorkItem);
    if (status != STATUS_PENDING) {
        return WsdFinishPowerIrp(DeviceObject, Irp, 1, status);
    }
    return STATUS_PENDING;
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
        if (sp->Parameters.Power.Type == SystemPowerState) {
            status = WsdSystemPowerDispatch(DeviceObject, Irp);
        } else {
            status = WsdDeviceSetPower(DeviceObject, Irp);
        }
        return status;   /* deferred paths balance the reference themselves */

    case IRP_MN_QUERY_POWER:
        return WsdQueryPower(DeviceObject, Irp);

    case IRP_MN_WAIT_WAKE:
    case IRP_MN_POWER_SEQUENCE:
    default:
        status = WsdStartNextAndForward(DeviceObject, Irp);
        WsdDereference(ext);
        return status;
    }
}

/* ------------------------------------------------------------------ */
/* WMI / SYSTEM_CONTROL                                                */
/* ------------------------------------------------------------------ */

/* Observed 0x9cd0: no reference tracking; removed devices fail, everything
 * else is forwarded down. */
static NTSTATUS NTAPI
WsdSystemControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWSD_EXTENSION ext = (PWSD_EXTENSION)DeviceObject->DeviceExtension;

    if (ext->State == WSD_STATE_REMOVED) {
        Irp->IoStatus.Status = STATUS_NO_SUCH_DEVICE;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_NO_SUCH_DEVICE;
    }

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
    KeInitializeEvent(&ext->IdleEvent, NotificationEvent, FALSE);
    ext->References = 1;
    ext->SystemPowerState = 1;   /* PowerSystemWorking, observed */
    ext->DevicePowerState = 4;   /* PowerDeviceD3, observed */

    dev->Flags |= DO_BUFFERED_IO | DO_POWER_PAGABLE;
    PoSetPowerState(dev, DevicePowerState, (POWER_STATE){ .DeviceState = PowerDeviceD3 });

    ext->LowerDevice = IoAttachDeviceToDeviceStack(dev, PhysicalDeviceObject);
    if (ext->LowerDevice == NULL) {
        IoDeleteDevice(dev);
        return STATUS_NO_SUCH_DEVICE;
    }

    status = IoRegisterDeviceInterface(PhysicalDeviceObject, &WsdScanInterfaceGuid,
                                       NULL, &ext->InterfaceName);
    if (!NT_SUCCESS(status)) {
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(dev);
        RtlFreeUnicodeString(&ext->InterfaceName);
        return status;
    }

    dev->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static UNICODE_STRING g_RegistryPath;

static VOID NTAPI
WsdUnload(_In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    /* Observed: unregisters the trace provider (EtwUnregister loop or
     * IoWMIRegistrationControl DEREGISTER depending on OS version) and frees
     * the pooled registry-path buffer. Trace plumbing omitted; only the
     * buffer free has behavioral effect. */
    if (g_RegistryPath.Buffer != NULL) {
        ExFreePool(g_RegistryPath.Buffer);
        g_RegistryPath.Buffer = NULL;
    }
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    /* Observed: copies the registry path into a paged 'WsDS' pool buffer
     * (length+2), fails with STATUS_INSUFFICIENT_RESOURCES on OOM, then
     * wires the dispatch table. */
    g_RegistryPath.Buffer = (PWSTR)ExAllocatePool2(POOL_FLAG_PAGED,
                                                   RegistryPath->Length + sizeof(WCHAR),
                                                   WSD_POOL_TAG);
    if (g_RegistryPath.Buffer == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    g_RegistryPath.Length = RegistryPath->Length;
    g_RegistryPath.MaximumLength = RegistryPath->Length + sizeof(WCHAR);
    RtlCopyUnicodeString(&g_RegistryPath, RegistryPath);

    DriverObject->MajorFunction[IRP_MJ_CREATE] = WsdCreate;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WsdClose;
    DriverObject->MajorFunction[IRP_MJ_READ] = WsdReadWriteDispatch;
    DriverObject->MajorFunction[IRP_MJ_WRITE] = WsdReadWriteDispatch;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = WsdDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = WsdSystemControl;
    DriverObject->MajorFunction[IRP_MJ_POWER] = WsdPowerDispatch;
    DriverObject->MajorFunction[IRP_MJ_PNP] = WsdPnpDispatch;
    DriverObject->DriverExtension->AddDevice = WsdAddDevice;
    DriverObject->DriverUnload = WsdUnload;

    return STATUS_SUCCESS;
}
