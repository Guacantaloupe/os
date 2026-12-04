/*
 * beep.c — Clean-room C reimplementation of Microsoft's Beep.sys
 *          (x64, analyzed from Windows 11 24H2/25H2 shipping binary)
 *
 * Methodology: black-box static analysis only (objdump disassembly, import
 * table, .rdata strings). No Microsoft source code or decompiler output was
 * consulted or copied. Evidence trail: ../../analysis/beep_analysis.md
 *
 * Observed behavior contract:
 *  - Creates \Device\Beep, FILE_DEVICE_BEEP (1), FILE_DEVICE_SECURE_OPEN,
 *    DO_BUFFERED_IO, device extension 0xA0 bytes.
 *  - IOCTL_BEEP_SET (0x10000), input >= 8 bytes { ULONG Frequency; ULONG Duration; }:
 *      * Frequency != 0 && Duration == 0  -> complete STATUS_SUCCESS (no-op)
 *      * otherwise                        -> STATUS_PENDING, queued via IoStartPacket
 *  - IOCTL 0x10004 (undocumented "beep listener"), output buffer >= 8:
 *      * STATUS_PENDING, queued in a cancel-safe queue (IO_CSQ)
 *  - StartIo: delivers {Frequency, Duration} of the active SET request into the
 *    oldest pending listener IRP from the *same session*; completes the SET IRP
 *    with STATUS_SUCCESS, or STATUS_NOT_FOUND when no listener is waiting.
 *  - IRP_MJ_SYSTEM_CONTROL: global abort — cancels every queued SET IRP and
 *    answers one pending listener with {0,0} ("stop beeping"), completes SUCCESS.
 *  - Create/Close: open refcount; first open locks the pageable image section,
 *    last close unlocks it.
 *  - Unload: drains the listener queue with STATUS_CANCELLED, deletes device.
 */

#include <ddk/ntddk.h>

#define BEEP_IOCTL_SET   0x00010000u  /* CTL_CODE(FILE_DEVICE_BEEP, 0, METHOD_BUFFERED, FILE_ANY_ACCESS) */
#define BEEP_IOCTL_WAIT  0x00010004u  /* undocumented; CTL_CODE(FILE_DEVICE_BEEP, 1, METHOD_BUFFERED, FILE_ANY_ACCESS) */

#ifndef STATUS_NOT_FOUND
#define STATUS_NOT_FOUND ((NTSTATUS)0xC0000225L)
#endif
#ifndef IO_NO_INCREMENT
#define IO_NO_INCREMENT 0
#endif

/* Documented by Microsoft but absent from some WDM header sets. */
NTKERNELAPI NTSTATUS IoGetRequestorSessionId(_In_ PIRP Irp, _Out_ PULONG pSessionId);

typedef struct _BEEP_SET_PARAMS {
    ULONG Frequency;   /* Hz; 0 = stop */
    ULONG Duration;    /* ms */
} BEEP_SET_PARAMS, *PBEEP_SET_PARAMS;

/*
 * Layout matches the original binary exactly (offsets verified against
 * Beep.sys disassembly): mutex 0x00, count 0x38, section 0x40,
 * CSQ list lock 0x48, CSQ list head 0x50, IO_CSQ 0x60 .. 0xA0.
 */
typedef struct _BEEP_EXTENSION {
    FAST_MUTEX  OpenLock;       /* +0x00 guards OpenCount/PageSection */
    ULONG       OpenCount;      /* +0x38 */
    PVOID       PageSection;    /* +0x40 result of MmLockPagableDataSection */
    KSPIN_LOCK  ListenerLock;   /* +0x48 */
    LIST_ENTRY  ListenerHead;   /* +0x50 */
    IO_CSQ      Csq;            /* +0x60 cancel-safe queue for listener IRPs */
} BEEP_EXTENSION, *PBEEP_EXTENSION;

static VOID NTAPI BeepCancelSetIrp(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp);

static NTSTATUS
BeepComplete(_In_ PIRP Irp, _In_ NTSTATUS Status, _In_ ULONG_PTR Information)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* ------------------------------------------------------------------ */
/* IO_CSQ callbacks: listener queue lives in the extension, protected  */
/* by its own spinlock (mirrors the original driver's design).         */
/* ------------------------------------------------------------------ */

static VOID NTAPI
BeepCsqInsert(_In_ PIO_CSQ Csq, _In_ PIRP Irp)
{
    PBEEP_EXTENSION ext = CONTAINING_RECORD(Csq, BEEP_EXTENSION, Csq);
    InsertTailList(&ext->ListenerHead, &Irp->Tail.Overlay.ListEntry);
}

static VOID NTAPI
BeepCsqRemove(_In_ PIO_CSQ Csq, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(Csq);
    RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
}

static PIRP NTAPI
BeepCsqPeek(_In_ PIO_CSQ Csq, _In_opt_ PIRP Irp, _In_opt_ PVOID PeekContext)
{
    PBEEP_EXTENSION ext = CONTAINING_RECORD(Csq, BEEP_EXTENSION, Csq);
    LIST_ENTRY *head = &ext->ListenerHead;
    LIST_ENTRY *entry = (Irp != NULL) ? Irp->Tail.Overlay.ListEntry.Flink : head->Flink;
    ULONG want = (ULONG)(ULONG_PTR)PeekContext;

    while (entry != head) {
        PIRP candidate = CONTAINING_RECORD(entry, IRP, Tail.Overlay.ListEntry);
        ULONG session = 0;

        if (NT_SUCCESS(IoGetRequestorSessionId(candidate, &session)) &&
            (session == want || want == (ULONG)-1)) {
            return candidate;
        }
        entry = entry->Flink;
    }
    return NULL;
}

static VOID NTAPI
BeepCsqAcquire(_In_ PIO_CSQ Csq, _Out_ PKIRQL Irql)
{
    PBEEP_EXTENSION ext = CONTAINING_RECORD(Csq, BEEP_EXTENSION, Csq);
    *Irql = KeAcquireSpinLockRaiseToDpc(&ext->ListenerLock);
}

static VOID NTAPI
BeepCsqRelease(_In_ PIO_CSQ Csq, _In_ KIRQL Irql)
{
    PBEEP_EXTENSION ext = CONTAINING_RECORD(Csq, BEEP_EXTENSION, Csq);
    KeReleaseSpinLock(&ext->ListenerLock, Irql);
}

static VOID NTAPI
BeepCsqCompleteCanceled(_In_ PIO_CSQ Csq, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(Csq);
    Irp->IoStatus.Status = STATUS_CANCELLED;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

/* ------------------------------------------------------------------ */
/* Dispatch routines                                                   */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
BeepCreate(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PBEEP_EXTENSION ext = (PBEEP_EXTENSION)DeviceObject->DeviceExtension;

    ExAcquireFastMutex(&ext->OpenLock);
    if (++ext->OpenCount == 1) {
        /* Keep pageable code resident while at least one handle is open. */
        ext->PageSection = MmLockPagableDataSection((PVOID)(ULONG_PTR)&BeepCreate);
    }
    ExReleaseFastMutex(&ext->OpenLock);

    return BeepComplete(Irp, STATUS_SUCCESS, 0);
}

static NTSTATUS NTAPI
BeepClose(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PBEEP_EXTENSION ext = (PBEEP_EXTENSION)DeviceObject->DeviceExtension;

    ExAcquireFastMutex(&ext->OpenLock);
    if (--ext->OpenCount == 0) {
        MmUnlockPagableImageSection(ext->PageSection);
    }
    ExReleaseFastMutex(&ext->OpenLock);

    return BeepComplete(Irp, STATUS_SUCCESS, 0);
}

static NTSTATUS NTAPI
BeepDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PBEEP_EXTENSION ext = (PBEEP_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    ULONG code = sp->Parameters.DeviceIoControl.IoControlCode;

    if (code == BEEP_IOCTL_SET) {
        PBEEP_SET_PARAMS params;

        if (sp->Parameters.DeviceIoControl.InputBufferLength < sizeof(BEEP_SET_PARAMS)) {
            return BeepComplete(Irp, STATUS_INVALID_PARAMETER, 0);
        }
        params = (PBEEP_SET_PARAMS)Irp->AssociatedIrp.SystemBuffer;

        /* Observed quirk: a zero-duration beep succeeds without doing anything. */
        if (params->Frequency != 0 && params->Duration == 0) {
            return BeepComplete(Irp, STATUS_SUCCESS, 0);
        }

        Irp->IoStatus.Status = STATUS_PENDING;
        Irp->IoStatus.Information = 0;
        IoMarkIrpPending(Irp);
        IoStartPacket(DeviceObject, Irp, NULL, BeepCancelSetIrp);
        return STATUS_PENDING;
    }

    if (code == BEEP_IOCTL_WAIT) {
        if (sp->Parameters.DeviceIoControl.OutputBufferLength < sizeof(BEEP_SET_PARAMS)) {
            return BeepComplete(Irp, STATUS_INVALID_PARAMETER, 0);
        }
        Irp->IoStatus.Status = STATUS_PENDING;
        Irp->IoStatus.Information = 0;
        IoMarkIrpPending(Irp);
        IoCsqInsertIrp(&ext->Csq, Irp, NULL);
        return STATUS_PENDING;
    }

    return BeepComplete(Irp, STATUS_INVALID_PARAMETER, 0);
}

/*
 * Global abort. Raises to DISPATCH_LEVEL, empties the StartIo device queue
 * (every queued BEEP_SET completes STATUS_CANCELLED), then answers one
 * pending listener of the caller's session with {0,0}. The incoming IRP
 * itself always completes STATUS_SUCCESS.
 */
static NTSTATUS NTAPI
BeepSystemControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PBEEP_EXTENSION ext = (PBEEP_EXTENSION)DeviceObject->DeviceExtension;
    KIRQL oldIrql = KfRaiseIrql(DISPATCH_LEVEL);
    KIRQL cancelIrql;
    PIRP current;
    ULONG session;
    NTSTATUS status;

    IoAcquireCancelSpinLock(&cancelIrql);
    current = DeviceObject->CurrentIrp;
    DeviceObject->CurrentIrp = NULL;

    while (current != NULL) {
        PKDEVICE_QUEUE_ENTRY entry = KeRemoveDeviceQueue(&DeviceObject->DeviceQueue);
        PIRP queued;

        if (entry == NULL) {
            break;
        }
        queued = CONTAINING_RECORD(entry, IRP, Tail.Overlay.DeviceQueueEntry);
        InterlockedExchangePointer((PVOID volatile *)&queued->CancelRoutine, NULL);
        queued->IoStatus.Status = STATUS_CANCELLED;
        queued->IoStatus.Information = 0;
        IoReleaseCancelSpinLock(cancelIrql);
        IoCompleteRequest(queued, IO_NO_INCREMENT);
        IoAcquireCancelSpinLock(&cancelIrql);
    }
    IoReleaseCancelSpinLock(cancelIrql);
    KeLowerIrql(oldIrql);

    status = IoGetRequestorSessionId(Irp, &session);
    if (NT_SUCCESS(status)) {
        PIRP listener = IoCsqRemoveNextIrp(&ext->Csq, (PVOID)(ULONG_PTR)session);
        if (listener != NULL) {
            *(PULONG64)listener->AssociatedIrp.SystemBuffer = 0;  /* freq=0, dur=0 */
            BeepComplete(listener, STATUS_SUCCESS, sizeof(BEEP_SET_PARAMS));
        }
    }

    return BeepComplete(Irp, STATUS_SUCCESS, 0);
}

/* DriverStartIo: hands the active beep request to the oldest listener of the
 * same session. Called with a NULL IRP only to flush; nothing to do then. */
static VOID NTAPI
BeepStartIo(_In_ PDEVICE_OBJECT DeviceObject, _In_opt_ PIRP Irp)
{
    PBEEP_EXTENSION ext = (PBEEP_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp;
    KIRQL cancelIrql;
    NTSTATUS status;
    BEEP_SET_PARAMS params;
    ULONG session;

    if (Irp == NULL) {
        return;
    }

    /* Detach the cancel routine under the cancel spinlock (as observed). */
    IoAcquireCancelSpinLock(&cancelIrql);
    InterlockedExchangePointer((PVOID volatile *)&Irp->CancelRoutine, NULL);
    IoReleaseCancelSpinLock(cancelIrql);

    sp = IoGetCurrentIrpStackLocation(Irp);
    if (sp->Parameters.DeviceIoControl.IoControlCode != BEEP_IOCTL_SET) {
        status = STATUS_INVALID_PARAMETER;
    } else {
        params = *(PBEEP_SET_PARAMS)Irp->AssociatedIrp.SystemBuffer;
        status = IoGetRequestorSessionId(Irp, &session);
        if (NT_SUCCESS(status)) {
            PIRP listener = IoCsqRemoveNextIrp(&ext->Csq, (PVOID)(ULONG_PTR)session);
            if (listener != NULL) {
                *(PBEEP_SET_PARAMS)listener->AssociatedIrp.SystemBuffer = params;
                BeepComplete(listener, STATUS_SUCCESS, sizeof(BEEP_SET_PARAMS));
                status = STATUS_SUCCESS;
            } else {
                status = STATUS_NOT_FOUND;
            }
        }
    }

    IoStartNextPacket(DeviceObject, TRUE);
    BeepComplete(Irp, status, 0);
}

/* Cancel routine for StartIo-queued BEEP_SET IRPs. */
static VOID NTAPI
BeepCancelSetIrp(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    if (DeviceObject->CurrentIrp == Irp) {
        /* Actively running in StartIo; that path owns completion. */
        IoReleaseCancelSpinLock(Irp->CancelIrql);
        return;
    }

    if (KeRemoveEntryDeviceQueue(&DeviceObject->DeviceQueue,
                                 &Irp->Tail.Overlay.DeviceQueueEntry)) {
        IoReleaseCancelSpinLock(Irp->CancelIrql);
        BeepComplete(Irp, STATUS_CANCELLED, 0);
        return;
    }

    IoReleaseCancelSpinLock(Irp->CancelIrql);
}

static VOID NTAPI
BeepUnload(_In_ PDRIVER_OBJECT DriverObject)
{
    PDEVICE_OBJECT dev = DriverObject->DeviceObject;
    PBEEP_EXTENSION ext;

    if (dev == NULL) {
        return;
    }
    ext = (PBEEP_EXTENSION)dev->DeviceExtension;

    for (;;) {
        PIRP irp = IoCsqRemoveNextIrp(&ext->Csq, (PVOID)(ULONG_PTR)-1);
        if (irp == NULL) {
            break;
        }
        BeepComplete(irp, STATUS_CANCELLED, 0);
    }

    IoDeleteDevice(dev);
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING deviceName;
    PDEVICE_OBJECT dev = NULL;
    PBEEP_EXTENSION ext;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlInitUnicodeString(&deviceName, L"\\Device\\Beep");

    status = IoCreateDevice(DriverObject,
                            sizeof(BEEP_EXTENSION),
                            &deviceName,
                            FILE_DEVICE_BEEP,
                            FILE_DEVICE_SECURE_OPEN,
                            FALSE,
                            &dev);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    dev->Flags |= DO_BUFFERED_IO;

    ext = (PBEEP_EXTENSION)dev->DeviceExtension;
    ExInitializeFastMutex(&ext->OpenLock);
    ext->OpenCount = 0;
    ext->PageSection = NULL;
    KeInitializeSpinLock(&ext->ListenerLock);
    InitializeListHead(&ext->ListenerHead);

    status = IoCsqInitialize(&ext->Csq,
                             BeepCsqInsert,
                             BeepCsqRemove,
                             BeepCsqPeek,
                             BeepCsqAcquire,
                             BeepCsqRelease,
                             BeepCsqCompleteCanceled);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(dev);   /* note: the original binary leaks the device here */
        return status;
    }

    DriverObject->DriverStartIo = BeepStartIo;
    DriverObject->DriverUnload = BeepUnload;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = BeepCreate;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = BeepClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = BeepDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = BeepSystemControl;

    IoSetStartIoAttributes(dev, TRUE, FALSE);   /* cancelable StartIo queue */

    return STATUS_SUCCESS;
}
