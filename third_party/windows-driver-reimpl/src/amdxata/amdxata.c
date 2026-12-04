/*
 * amdxata.c — Clean-room C reimplementation of AMD's amdxata.sys filter
 *             (x64, analyzed from Windows 11 24H2/25H2 shipping binary,
 *             Microsoft WHQL countersigned)
 *
 * Methodology: black-box static analysis only (objdump). No vendor/Microsoft
 * source or decompiler output used. Evidence: ../../analysis/amdxata_analysis.md
 *
 * What the driver is: an AMD SATA link power-management filter. It attaches
 * above storage controllers, watches PNP/power state, and intercepts
 * START STOP UNIT SRBs (power-down, immediate) — rewriting them to a private
 * function-7 SRB for the lower driver, then restoring the original SRB in
 * the completion routine so upper layers see an untouched request.
 *
 * Verified behavior contract (all from disassembly):
 *  - Unified dispatch: remove-lock guarded pass-down (tag 'XAta').
 *  - DEVICE_CONTROL: fails NO_SUCH_DEVICE only when ext->Type != 3 and
 *    ext->State == 6; otherwise pass-down.
 *  - INTERNAL_DEVICE_CONTROL: ext->Type==1 -> UNSUCCESSFUL; NULL SRB ->
 *    INVALID_PARAMETER; SRB->Function==7 -> SUCCESS; qualifying START STOP
 *    UNIT SRBs (Function 0, CDB[0]=0x1B, CdbLength 6, CDB[4].START=0,
 *    CDB[1].IMMED=1) are intercepted per the power-state gate, CdbLength
 *    zeroed, Function set to 7, forwarded with a restore-completion.
 *  - Restore completion (observed 0x1720): re-marks pending if needed,
 *    sets CDB[1] IMMED back, Function=0, CdbLength=6.
 *  - PNP state machine (ext->State / ext->SavedState): START (type 3:
 *    pending forward + work-item queue on success; else PoSetPowerState D0,
 *    state=1), QUERY_REMOVE (state 4), REMOVE (work-item teardown, paired
 *    channel unlink, release-and-wait, forward, detach, delete; state 6),
 *    CANCEL_REMOVE/CANCEL_STOP (restore saved state), STOP (state 3),
 *    QUERY_STOP (state 2), SURPRISE_REMOVAL (state 5),
 *    QUERY_DEVICE_TEXT / DEVICE_USAGE_NOTIFICATION (forward with completion).
 *  - POWER: remove-lock guarded; SET_POWER(Device) -> PoSetPowerState.
 *  - Unload: per-device WMI unregister (0x80000002) and power-setting
 *    callback unregister via a runtime-resolved pointer.
 *
 * Documented gaps (marked inline): worker-routine body (0x6d90),
 * QUERY_DEVICE_TEXT compare tail (0x1180), USAGE_NOTIFICATION type switch
 * (0x12d0), power-setting callback body, system-power SET path (0x14ac).
 */

#include <ddk/ntddk.h>

#ifndef STATUS_NO_SUCH_DEVICE
#define STATUS_NO_SUCH_DEVICE ((NTSTATUS)0xC000000EL)
#endif
#ifndef STATUS_MORE_PROCESSING_REQUIRED
#define STATUS_MORE_PROCESSING_REQUIRED ((NTSTATUS)0xC0000016L)
#endif
#ifndef STATUS_NOT_SUPPORTED
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)
#endif
#ifndef DO_POWER_PAGABLE
#define DO_POWER_PAGABLE 0x00002000u
#endif

#define AXTA_POOL_TAG     0x61744158u   /* 'XAta' observed */
#define AXTA_EXT_SIZE     0x2C8         /* fields observed up to +0x2C0 */
#define AXTA_TYPE_FILTER  1
#define AXTA_TYPE_PAIR    3
#define AXTA_SRB_FUNC_PRIVATE 7         /* observed rewrite target */

/* SRB field offsets (observed). */
#define AXTA_SRB_FUNCTION   0x02
#define AXTA_SRB_CDBLENGTH  0x0A
#define AXTA_SRB_CDB        0x48
#define AXTA_SRB_CDB1_IMMED 0x01
#define AXTA_SRB_CDB4_START 0x01
#define AXTA_CDB_START_STOP_UNIT 0x1B

typedef struct _AXTA_EXTENSION {
    ULONG            Type;             /* +0x000 1=filter 3=pair */
    ULONG            Pad004;
    PDEVICE_OBJECT   Pdo;              /* +0x008 (or -1 sentinel) */
    PDEVICE_OBJECT   Self;             /* +0x010 */
    PDEVICE_OBJECT   PairedDevice;     /* +0x018 */
    LIST_ENTRY       WorkList;         /* +0x020 */
    PDEVICE_OBJECT   LowerDevice;      /* +0x030 */
    ULONG            State;            /* +0x038 */
    ULONG            SavedState;       /* +0x03C */
    ULONG            PowerState;       /* +0x040 */
    ULONG            PowerState2;      /* +0x044 */
    ULONG            Started;          /* +0x048 */
    ULONG            Pad04c;
    IO_REMOVE_LOCK   RemoveLock;       /* +0x050 */
    ULONG            Pad070[2];
    ULONG            Flag74;           /* +0x074 */
    ULONG            Pad078[2];
    PVOID            WorkItem1;        /* +0x080 */
    PVOID            WorkItem2;        /* +0x088 */
    FAST_MUTEX       PairLock;         /* +0x090 */
    ULONG            Pad0b8[2];
    ULONG            FlagsA0;          /* +0x0A0 bit1 = power callback registered */
    ULONG            Pad0a4;
    KEVENT           Event;            /* +0x0A8 */
    UCHAR            Pad0c0[0x200];
    PIO_WORKITEM     WorkItem;         /* +0x2C0 */
} AXTA_EXTENSION, *PAXTA_EXTENSION;

static NTSTATUS
AxtaComplete(_In_ PIRP Irp, _In_ NTSTATUS Status)
{
    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* Forward declarations. */
static VOID NTAPI AxtaWorkerRoutine(_In_ PDEVICE_OBJECT DeviceObject, _In_ PVOID Context);
static NTSTATUS AxtaSendPrivateCommand(_In_ struct _AXTA_EXTENSION *Ext);
typedef NTSTATUS (NTAPI *AXTA_PO_UNREGISTER)(PVOID Handle);
static AXTA_PO_UNREGISTER AxtaG_PoUnregister = NULL;
static ULONG AxtaG_WmiMode = 0;

/* ------------------------------------------------------------------ */
/* Unified pass-down (observed 0x10b0)                                 */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
AxtaPassDown(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PAXTA_EXTENSION ext = (PAXTA_EXTENSION)DeviceObject->DeviceExtension;
    NTSTATUS status;

    status = IoAcquireRemoveLockEx(&ext->RemoveLock, Irp, "AmdXata", TRUE,
                                   sizeof(AXTA_EXTENSION));
    if (!NT_SUCCESS(status)) {
        return AxtaComplete(Irp, status);
    }

    IoSkipCurrentIrpStackLocation(Irp);
    status = IofCallDriver(ext->LowerDevice, Irp);
    IoReleaseRemoveLockEx(&ext->RemoveLock, Irp, sizeof(AXTA_EXTENSION));
    return status;
}

/* ------------------------------------------------------------------ */
/* Completions                                                         */
/* ------------------------------------------------------------------ */

/* SRB restore completion (observed 0x1720). */
static NTSTATUS NTAPI
AxtaSrbRestoreCompletion(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp, _In_ PVOID Context)
{
    PUCHAR srb = (PUCHAR)Context;
    UNREFERENCED_PARAMETER(DeviceObject);

    if (Irp->PendingReturned) {
        IoMarkIrpPending(Irp);
    }
    /* Restore the original START STOP UNIT the upper layers issued. */
    ((PUCHAR)srb)[AXTA_SRB_CDB + 1] |= AXTA_SRB_CDB1_IMMED;
    ((PUCHAR)srb)[AXTA_SRB_FUNCTION] = 0;
    ((PUCHAR)srb)[AXTA_SRB_CDBLENGTH] = 6;
    return STATUS_SUCCESS;
}

/* START completion for type-3 devices (observed 0x1270): on success queues
 * the extension work item (worker body 0x6d90 — GAP: not disassembled). */
static NTSTATUS NTAPI
AxtaStartCompletion(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp, _In_ PVOID Context)
{
    PAXTA_EXTENSION ext = (PAXTA_EXTENSION)DeviceObject->DeviceExtension;
    UNREFERENCED_PARAMETER(Context);

    if (Irp->PendingReturned) {
        IoMarkIrpPending(Irp);
    }
    if (NT_SUCCESS(Irp->IoStatus.Status)) {
        if (ext->WorkItem != NULL) {
            IoQueueWorkItem(ext->WorkItem, AxtaWorkerRoutine, DelayedWorkQueue, Irp);
        }
        return STATUS_MORE_PROCESSING_REQUIRED;
    }
    IoReleaseRemoveLockEx(&ext->RemoveLock, Irp, sizeof(AXTA_EXTENSION));
    return STATUS_SUCCESS;
}

/* Worker queued by AxtaStartCompletion (body 0x6d90 — GAP). */
static VOID NTAPI
AxtaWorkerRoutine(_In_ PDEVICE_OBJECT DeviceObject, _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Context);
    /* GAP: worker body (0x6d90) not disassembled. */
}

/* QUERY_DEVICE_TEXT completion (observed 0x1180 head): re-marks pending and
 * inspects the returned text. (Compare tail — GAP.) */
static NTSTATUS NTAPI
AxtaDeviceTextCompletion(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp, _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Context);

    if (Irp->PendingReturned) {
        IoMarkIrpPending(Irp);
    }
    /* GAP: text inspection tail (matches against "SATA"/"SCSI" globals). */
    return STATUS_SUCCESS;
}

/* USAGE_NOTIFICATION completion (observed 0x12d0 head): mirrors the lower
 * device's DO_POWER_PAGABLE onto ours. (Type switch tail — GAP.) */
static NTSTATUS NTAPI
AxtaUsageNotificationCompletion(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp, _In_ PVOID Context)
{
    PAXTA_EXTENSION ext = (PAXTA_EXTENSION)DeviceObject->DeviceExtension;
    UNREFERENCED_PARAMETER(Context);

    if (Irp->PendingReturned) {
        IoMarkIrpPending(Irp);
    }
    if (!(ext->LowerDevice->Flags & DO_POWER_PAGABLE)) {
        DeviceObject->Flags &= ~DO_POWER_PAGABLE;
    }
    /* GAP: dump/paging type switch tail. */
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Forward with completion helper                                      */
/* ------------------------------------------------------------------ */

static VOID
AxtaForwardWithCompletion(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp,
                          _In_ PIO_COMPLETION_ROUTINE Completion, _In_ PVOID Context)
{
    PAXTA_EXTENSION ext = (PAXTA_EXTENSION)DeviceObject->DeviceExtension;

    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, Completion, Context, TRUE, TRUE, TRUE);
    IofCallDriver(ext->LowerDevice, Irp);
}

/* ------------------------------------------------------------------ */
/* DEVICE_CONTROL / INTERNAL_DEVICE_CONTROL                            */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
AxtaDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PAXTA_EXTENSION ext = (PAXTA_EXTENSION)DeviceObject->DeviceExtension;

    if (ext->Type != AXTA_TYPE_PAIR && ext->State == 6) {
        Irp->IoStatus.Information = 0;
        return AxtaComplete(Irp, STATUS_NO_SUCH_DEVICE);
    }
    return AxtaPassDown(DeviceObject, Irp);
}

static NTSTATUS NTAPI
AxtaInternalDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PAXTA_EXTENSION ext = (PAXTA_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    PUCHAR srb = (PUCHAR)sp->Parameters.Others.Argument1;   /* observed: SRB ptr */
    NTSTATUS status;

    if (ext->Type == AXTA_TYPE_FILTER) {
        return AxtaComplete(Irp, STATUS_UNSUCCESSFUL);
    }
    if (srb == NULL) {
        return AxtaComplete(Irp, STATUS_INVALID_PARAMETER);
    }
    if (srb[AXTA_SRB_FUNCTION] == AXTA_SRB_FUNC_PRIVATE) {
        return AxtaComplete(Irp, STATUS_SUCCESS);
    }

    status = IoAcquireRemoveLockEx(&ext->RemoveLock, Irp, "AmdXata", TRUE,
                                   sizeof(AXTA_EXTENSION));
    if (!NT_SUCCESS(status)) {
        return AxtaComplete(Irp, status);
    }

    /* START STOP UNIT interception (all conditions observed). */
    if (ext->PowerState == 1 &&
        srb[AXTA_SRB_FUNCTION] == 0 &&
        srb[AXTA_SRB_CDB] == AXTA_CDB_START_STOP_UNIT &&
        srb[AXTA_SRB_CDBLENGTH] == 6 &&
        !(srb[AXTA_SRB_CDB + 4] & AXTA_SRB_CDB4_START) &&
        (srb[AXTA_SRB_CDB + 1] & AXTA_SRB_CDB1_IMMED)) {

        BOOLEAN intercept = FALSE;
        ULONG ps = ext->PowerState2;

        if (ps == 6) {
            if (ext->Flag74 == 5) {
                srb[AXTA_SRB_CDB + 1] &= (UCHAR)~AXTA_SRB_CDB1_IMMED;
                intercept = TRUE;
            } else {
                intercept = TRUE;
            }
        } else if (!(ps == 5 && ext->Flag74 == 0)) {
            ULONG t = ps - 2;
            if (t <= 2) {
                intercept = TRUE;
            }
        }

        if (intercept) {
            srb[AXTA_SRB_CDBLENGTH] = 0;
            srb[AXTA_SRB_FUNCTION] = AXTA_SRB_FUNC_PRIVATE;
            AxtaForwardWithCompletion(DeviceObject, Irp,
                                      AxtaSrbRestoreCompletion, srb);
            IoReleaseRemoveLockEx(&ext->RemoveLock, Irp, sizeof(AXTA_EXTENSION));
            return STATUS_SUCCESS;
        }
    }

    IoSkipCurrentIrpStackLocation(Irp);
    status = IofCallDriver(ext->LowerDevice, Irp);
    IoReleaseRemoveLockEx(&ext->RemoveLock, Irp, sizeof(AXTA_EXTENSION));
    return status;
}

/* ------------------------------------------------------------------ */
/* PNP                                                                 */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
AxtaPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PAXTA_EXTENSION ext = (PAXTA_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;
    NTSTATUS savedStatus = Irp->IoStatus.Status;

    status = IoAcquireRemoveLockEx(&ext->RemoveLock, Irp, "AmdXata", TRUE,
                                   sizeof(AXTA_EXTENSION));
    if (!NT_SUCCESS(status)) {
        return AxtaComplete(Irp, status);
    }

    switch (sp->MinorFunction) {
    case IRP_MN_START_DEVICE:
        if (ext->Type == AXTA_TYPE_PAIR) {
            /* Forward pended; completion queues the work item (observed). */
            IoMarkIrpPending(Irp);
            AxtaForwardWithCompletion(DeviceObject, Irp, AxtaStartCompletion, NULL);
            IoReleaseRemoveLockEx(&ext->RemoveLock, Irp, sizeof(AXTA_EXTENSION));
            return STATUS_PENDING;
        }
        ext->Started = 1;
        PoSetPowerState(DeviceObject, DevicePowerState,
                        (POWER_STATE){ .DeviceState = PowerDeviceD0 });
        ext->SavedState = ext->State;
        ext->State = 1;
        break;

    case IRP_MN_QUERY_REMOVE_DEVICE:
        ext->SavedState = ext->State;
        ext->State = 4;
        break;

    case IRP_MN_REMOVE_DEVICE:
        if (ext->Type == AXTA_TYPE_PAIR) {
            if (ext->WorkItem1 != NULL) {
                IoUninitializeWorkItem((PIO_WORKITEM)ext->WorkItem1);
                ext->WorkItem1 = NULL;
            }
            if (ext->WorkItem2 != NULL) {
                IoUninitializeWorkItem((PIO_WORKITEM)ext->WorkItem2);
                ext->WorkItem2 = NULL;
            }
            if (ext->Pdo != (PDEVICE_OBJECT)-1) {
                if ((ext->FlagsA0 & 2) && ext->SavedState == 1) {
                    AxtaSendPrivateCommand(ext);   /* observed 0x730c */
                }
                ext->SavedState = ext->State;
                ext->State = 0;
                break;
            }
            /* Paired teardown: unlink from the paired device's work list. */
            if (ext->PairedDevice != NULL) {
                PAXTA_EXTENSION pairExt =
                    (PAXTA_EXTENSION)ext->PairedDevice->DeviceExtension;
                if (pairExt != NULL) {
                    ExAcquireFastMutex(&pairExt->PairLock);
                    RemoveEntryList(&ext->WorkList);
                    ExReleaseFastMutex(&pairExt->PairLock);
                }
            }
            if (ext->WorkItem != NULL) {
                IoUninitializeWorkItem(ext->WorkItem);
                ext->WorkItem = NULL;
            }
        }
        IoReleaseRemoveLockAndWaitEx(&ext->RemoveLock, Irp, sizeof(AXTA_EXTENSION));
        Irp->IoStatus.Status = savedStatus;
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(ext->LowerDevice, Irp);
        ext->SavedState = ext->State;
        ext->State = 6;
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(DeviceObject);
        return status;

    case IRP_MN_CANCEL_REMOVE_DEVICE:
        if (ext->State == 4) {
            ext->State = ext->SavedState;
        }
        break;

    case IRP_MN_STOP_DEVICE:
        ext->SavedState = ext->State;
        ext->State = 3;
        break;

    case IRP_MN_QUERY_STOP_DEVICE:
        ext->SavedState = ext->State;
        ext->State = 2;
        break;

    case IRP_MN_CANCEL_STOP_DEVICE:
        if (ext->State == 2) {
            ext->State = ext->SavedState;
        }
        break;

    case IRP_MN_SURPRISE_REMOVAL:
        ext->SavedState = ext->State;
        ext->State = 5;
        break;

    case IRP_MN_QUERY_DEVICE_TEXT:
        IoReleaseRemoveLockEx(&ext->RemoveLock, Irp, sizeof(AXTA_EXTENSION));
        AxtaForwardWithCompletion(DeviceObject, Irp, AxtaDeviceTextCompletion, NULL);
        return STATUS_SUCCESS;

    case IRP_MN_DEVICE_USAGE_NOTIFICATION:
        if (DeviceObject->AttachedDevice == NULL ||
            !(DeviceObject->AttachedDevice->Flags & DO_POWER_PAGABLE)) {
            DeviceObject->Flags |= DO_POWER_PAGABLE;
        }
        IoReleaseRemoveLockEx(&ext->RemoveLock, Irp, sizeof(AXTA_EXTENSION));
        AxtaForwardWithCompletion(DeviceObject, Irp, AxtaUsageNotificationCompletion, NULL);
        return STATUS_SUCCESS;

    default:
        break;
    }

    /* Common exit: release lock and forward down (observed 0x69bf). */
    Irp->IoStatus.Status = savedStatus;
    IoReleaseRemoveLockEx(&ext->RemoveLock, Irp, sizeof(AXTA_EXTENSION));
    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(ext->LowerDevice, Irp);
}

/* ------------------------------------------------------------------ */
/* POWER                                                               */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
AxtaPowerDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PAXTA_EXTENSION ext = (PAXTA_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    status = IoAcquireRemoveLockEx(&ext->RemoveLock, Irp, "AmdXata", TRUE,
                                   sizeof(AXTA_EXTENSION));
    if (!NT_SUCCESS(status)) {
        PoStartNextPowerIrp(Irp);
        return AxtaComplete(Irp, status);
    }

    if (sp->MinorFunction == IRP_MN_SET_POWER) {
        if (sp->Parameters.Power.Type == DevicePowerState) {
            PoSetPowerState(DeviceObject, DevicePowerState, sp->Parameters.Power.State);
            /* GAP: ext->Flag74 / ShutdownType==3 side path not disassembled. */
        } else {
            /* GAP: system-power SET path (0x14ac) not disassembled;
             * forwarded with completion. */
        }
    }

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    status = PoCallDriver(ext->LowerDevice, Irp);
    IoReleaseRemoveLockEx(&ext->RemoveLock, Irp, sizeof(AXTA_EXTENSION));
    return status;
}

/* ------------------------------------------------------------------ */
/* Private command IRP (observed 0x730c): builds an internal device
 * control (Major 0x0F, Minor 1) with a NOT_SUPPORTED preset and sends
 * it to the lower driver. Tail (send/wait/free) follows the standard
 * synchronous pattern. */
/* ------------------------------------------------------------------ */

static NTSTATUS
AxtaSendPrivateCommand(_In_ PAXTA_EXTENSION Ext)
{
    PIRP irp;
    PIO_STACK_LOCATION sp;
    KEVENT event;
    IO_STATUS_BLOCK iosb;
    NTSTATUS status;

    irp = IoAllocateIrp(Ext->Self->StackSize, FALSE);
    if (irp == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    KeInitializeEvent(&event, SynchronizationEvent, FALSE);
    irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    irp->IoStatus.Information = 0;

    /* Observed: stack is rewound one location before filling. */
    sp = IoGetNextIrpStackLocation(irp);
    sp->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
    sp->MinorFunction = 1;
    sp->DeviceObject = Ext->Self;
    sp->Parameters.Others.Argument1 = NULL;

    /* GAP: exact buffer/callback setup tail not fully disassembled. */
    status = IofCallDriver(Ext->LowerDevice, irp);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(&event, Executive, KernelMode, FALSE, NULL);
        status = iosb.Status;
    }
    IoFreeIrp(irp);
    return status;
}

/* ------------------------------------------------------------------ */
/* AddDevice / Unload / DriverEntry                                    */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
AxtaAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    PDEVICE_OBJECT dev = NULL;
    PDEVICE_OBJECT attached;
    PAXTA_EXTENSION ext;
    DEVICE_TYPE deviceType;
    NTSTATUS status;

    attached = IoGetAttachedDeviceReference(PhysicalDeviceObject);
    deviceType = attached->DeviceType;
    ObfDereferenceObject(attached);

    status = IoCreateDevice(DriverObject, AXTA_EXT_SIZE, NULL, deviceType,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &dev);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    ext = (PAXTA_EXTENSION)dev->DeviceExtension;
    RtlZeroMemory(ext, sizeof(*ext));
    ext->Type = AXTA_TYPE_FILTER;

    ext->LowerDevice = IoAttachDeviceToDeviceStack(dev, PhysicalDeviceObject);
    if (ext->LowerDevice == NULL) {
        IoDeleteDevice(dev);
        return STATUS_UNSUCCESSFUL;
    }

    dev->Flags |= (ext->LowerDevice->Flags & 0x2014);
    dev->DeviceType = ext->LowerDevice->DeviceType;
    dev->Characteristics = ext->LowerDevice->Characteristics;
    ext->Self = dev;
    IoInitializeRemoveLockEx(&ext->RemoveLock, AXTA_POOL_TAG, 0, 0,
                             sizeof(AXTA_EXTENSION));
    ext->Pdo = PhysicalDeviceObject;
    InitializeListHead(&ext->WorkList);
    ext->Started = 0;
    ext->FlagsA0 = 0;
    ext->State = 0;
    ext->SavedState = 0;
    ext->PowerState = 0;
    ext->PowerState2 = 0;
    ext->PowerState = 1;
    KeInitializeEvent(&ext->Event, SynchronizationEvent, FALSE);
    dev->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static VOID NTAPI
AxtaUnload(_In_ PDRIVER_OBJECT DriverObject)
{
    /* Observed: per device in the chain — WMI unregister when the global
     * mode is 2; power-setting callback unregister (via the runtime-resolved
     * pointer) when the mode is 4. */
    PDEVICE_OBJECT dev = DriverObject->DeviceObject;

    while (dev != NULL) {
        PAXTA_EXTENSION ext = (PAXTA_EXTENSION)dev->DeviceExtension;
        if (AxtaG_WmiMode == 2) {
            IoWMIRegistrationControl(dev, 0x80000002);
        } else if (AxtaG_WmiMode == 4) {
            if (ext->WorkItem1 != NULL && AxtaG_PoUnregister != NULL) {
                AxtaG_PoUnregister(ext->WorkItem1);
            }
        }
        dev = dev->NextDevice;
    }
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    ULONG i;

    UNREFERENCED_PARAMETER(RegistryPath);

    /* Observed: reads amdxata\Parameters via RtlQueryRegistryValues into
     * globals (table built on stack, RTL_REGISTRY_SERVICES|OPTIONAL), and
     * resolves the power-callback unregister routine dynamically. */
    {
        static UNICODE_STRING routineName;
        RtlInitUnicodeString(&routineName, L"PoUnregisterPowerSettingCallback");
        AxtaG_PoUnregister = (AXTA_PO_UNREGISTER)MmGetSystemRoutineAddress(&routineName);
    }

    for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) {
        DriverObject->MajorFunction[i] = AxtaPassDown;
    }
    DriverObject->MajorFunction[IRP_MJ_PNP] = AxtaPnpDispatch;
    DriverObject->MajorFunction[IRP_MJ_POWER] = AxtaPowerDispatch;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = AxtaDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = AxtaInternalDeviceControl;
    DriverObject->DriverExtension->AddDevice = AxtaAddDevice;
    DriverObject->DriverUnload = AxtaUnload;

    return STATUS_SUCCESS;
}
