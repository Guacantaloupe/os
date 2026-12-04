/*
 * rasacd.c — Clean-room C reimplementation of Microsoft's rasacd.sys
 *            (x64, analyzed from Windows 11 24H2/25H2 shipping binary)
 *
 * Methodology: black-box static analysis only (objdump). No Microsoft source
 * or decompiler output used. Evidence: ../../analysis/rasacd_analysis.md
 *
 * What the driver is: the RAS auto-dial connection driver. It monitors TCP
 * connection changes (\Callback\TcpConnectionCallbackTemp) and feeds them to
 * the user-mode RAS service through an inverted-call IRP queue, managed by a
 * system thread and a timer.
 *
 * Verified behavior contract (all from disassembly):
 *  - Single device \Device\RasAcd (type 0xF1, no extension); every major
 *    function routes through one dispatcher; CREATE/CLOSE track an open
 *    count (last close triggers state reset); CLEANUP succeeds trivially.
 *  - Device IOCTLs:
 *      0xF14008  queue a wait IRP (out >= 0x618): pend, cancel routine,
 *                tail-insert, KeSetEvent(worker) -> STATUS_PENDING
 *      0xF1400C  set entry flag 0x11 (in >= 0x408, find by key at buf+4)
 *      0xF14014  submit request (in >= 0x618, or 0x610 for WOW64):
 *                validate; flag&1 -> run client callback inline, else queue
 *                with per-index counter + cancel routine -> PENDING
 *      0xF18000  reset state (two helper passes)
 *      0xF18004  flush by selector byte; selector 0 also trims the free
 *                list to depth 1
 *      0xF18010  set entry flag 0x12 (mirror of 0xF1400C)
 *      0xF18018  enable/disable (requires state byte; buf[0] selects)
 *  - Internal IOCTLs:
 *      0xF148D0  register client: stores 3 driver callbacks into the client
 *                context, snapshots the state byte, links into client list
 *      0xF148D4  mark client references: walks the list, marks matching
 *                sub-entries, clears the client state byte under its lock
 *      0xF148D8  query state byte (1 byte out; 0 when master flag clear)
 *  - Unload: signal worker, wait thread, deref/close, delete device,
 *    unregister callback, drain free list.
 *
 * Documented gaps (marked inline): deep internals of the queue worker
 * (0x1f20), thread main loop body (0x2720 partially decoded), timer routine
 * (0x2a70), client callback bodies (0x14d0/0x1810/0x1120), and the
 * enable/disable/flush helper bodies (0x1c60/0x1e1c/0x2600/0x2334/0x18d4).
 */

#include <ddk/ntddk.h>

#ifndef STATUS_BUFFER_TOO_SMALL
#define STATUS_BUFFER_TOO_SMALL ((NTSTATUS)0xC0000023L)
#endif
#ifndef STATUS_NOT_IMPLEMENTED
#define STATUS_NOT_IMPLEMENTED ((NTSTATUS)0xC0000002L)
#endif
#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef POOL_FLAG_PAGED
#define POOL_FLAG_PAGED 0x00000100u
#endif

#define ACD_DEVICE_TYPE   0x000000F1u   /* observed */
#define ACD_WAIT_OUT_SIZE 0x618
#define ACD_WAIT_OUT_SIZE_WOW64 0x610
#define ACD_SUBMIT_FLAGS_OFF  0x404
#define ACD_SUBMIT_DATA_OFF   0x408
#define ACD_KEY_MAX_LEN   0x400

#define IOCTL_ACD_QUEUE_WAIT   0x00F14008u
#define IOCTL_ACD_MARK_11      0x00F1400Cu
#define IOCTL_ACD_SUBMIT       0x00F14014u
#define IOCTL_ACD_RESET        0x00F18000u
#define IOCTL_ACD_FLUSH        0x00F18004u
#define IOCTL_ACD_MARK_12      0x00F18010u
#define IOCTL_ACD_ENABLE       0x00F18018u
#define IOCTL_ACD_REG_CLIENT   0x00F148D0u
#define IOCTL_ACD_MARK_CLIENT  0x00F148D4u
#define IOCTL_ACD_QUERY_STATE  0x00F148D8u

/* Client context layout (offsets observed in handlers). */
typedef struct _ACD_CLIENT {
    LIST_ENTRY Link;              /* +0x00 */
    KSPIN_LOCK Lock;              /* +0x10 */
    UCHAR      StateByte;         /* +0x1C */
    PVOID      Callback1;         /* +0x20 filled by driver: 0x14d0 */
    PVOID      Callback2;         /* +0x28 filled by driver: 0x1810 */
    PVOID      Callback3;         /* +0x30 filled by driver: 0x1120 */
    ULONG      Key18;             /* +0x18 match key for MARK_CLIENT */
} ACD_CLIENT, *PACD_CLIENT;

/* Registry entry layout (partial, observed fields). */
typedef struct _ACD_ENTRY {
    LIST_ENTRY Link;              /* +0x00 */
    UCHAR      Flag11;            /* +0x11 */
    UCHAR      Flag12;            /* +0x12 */
    UCHAR      Pad13[5];
    ULONG      KeyType;           /* +0x18 key type (1/2/3) */
    UCHAR      KeyData[ACD_KEY_MAX_LEN + 8]; /* +0x20 */
} ACD_ENTRY, *PACD_ENTRY;

/* Globals (mirror the observed .data layout). */
static PDEVICE_OBJECT g_DeviceObject;          /* 0x60a8 */
static KSPIN_LOCK     g_Lock;                  /* 0x6148 */
static LIST_ENTRY     g_EntryList;             /* 0x6150 */
static LIST_ENTRY     g_WaitIrpList;           /* 0x6160 */
static LIST_ENTRY     g_ClientList;            /* 0x6100 */
static LIST_ENTRY     g_FreeList;              /* 0x6098 */
static ULONG          g_FreeListCount;
static KEVENT         g_WorkerEvent;           /* 0x60e0 */
static HANDLE         g_ThreadHandle;          /* 0x60b0 */
static PVOID          g_ThreadObject;          /* 0x60b8 */
static PVOID          g_CallbackObject;        /* 0x6088 */
static PVOID          g_CallbackRegistration;  /* 0x6090 */
static volatile LONG  g_OpenCount;             /* 0x60c8 */
static UCHAR          g_StateByte;             /* 0x6140 */
static UCHAR          g_MasterFlag;            /* 0x6084 */
static BOOLEAN        g_Unloading;             /* 0x60a0 */
static ULONG          g_IndexCounters[4];      /* 0x6120 */

/* Forward declarations. */
static VOID NTAPI AcdCancelWaitIrp(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp);
static VOID NTAPI AcdCancelSubmitIrp(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp);
static VOID NTAPI AcdUnload(_In_ PDRIVER_OBJECT DriverObject);
static NTSTATUS NTAPI AcdClientCallback1(PVOID A, PVOID B);
static BOOLEAN NTAPI AcdClientCallback2(PVOID A, PVOID B, ULONG C, PVOID D, USHORT E, PVOID F);
static VOID NTAPI AcdClientCallback3(PVOID A);

/* ------------------------------------------------------------------ */
/* Helpers with observed contracts                                     */
/* ------------------------------------------------------------------ */

/* Finds an entry in g_EntryList by (type, key). Type 3 keys compare up to
 * 0x400 bytes (observed loop bound). */
static PACD_ENTRY
AcdFindEntry(_In_ PUCHAR Key)
{
    ULONG type = *(PULONG)Key;
    PLIST_ENTRY e;

    for (e = g_EntryList.Flink; e != &g_EntryList; e = e->Flink) {
        PACD_ENTRY entry = CONTAINING_RECORD(e, ACD_ENTRY, Link);
        if (entry->KeyType != type) {
            continue;
        }
        switch (type) {
        case 1:
            if (RtlCompareMemory(Key + 4, entry->KeyData, sizeof(ULONG)) == sizeof(ULONG)) {
                return entry;
            }
            break;
        case 2:
            if (RtlCompareMemory(Key + 4, entry->KeyData, sizeof(ULONGLONG)) == sizeof(ULONGLONG)) {
                return entry;
            }
            break;
        case 3:
        default: {
            ULONG i;
            for (i = 0; i < ACD_KEY_MAX_LEN; i++) {
                if (Key[4 + i] != entry->KeyData[i]) {
                    break;
                }
                if (Key[4 + i] == 0) {
                    return entry;
                }
            }
            if (i == ACD_KEY_MAX_LEN) {
                return entry;
            }
            break;
        }
        }
    }
    return NULL;
}

/* Queues a submit request (observed 0x1810): requires state byte set and
 * index < 4; bumps the per-index counter; real queue worker is 0x1f20 (GAP:
 * body not disassembled). Returns TRUE when the request was accepted. */
static BOOLEAN
AcdQueueSubmit(_In_ ULONG Index, _In_ PVOID Buffer, _In_ ULONG Flags,
               _In_ PVOID Context, _In_ USHORT Tag)
{
    BOOLEAN accepted = FALSE;
    KIRQL irql;

    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Tag);
    UNREFERENCED_PARAMETER(Buffer);
    UNREFERENCED_PARAMETER(Flags);

    if (g_StateByte == 0 || Index >= 4) {
        return FALSE;
    }

    irql = KeAcquireSpinLockRaiseToDpc(&g_Lock);
    g_IndexCounters[Index]++;
    /* GAP: queue worker 0x1f20 (allocates the work node, links it for the
     * system thread, invokes client callbacks). */
    accepted = TRUE;
    KeReleaseSpinLock(&g_Lock, irql);
    return accepted;
}

/* Reset/flush helpers (bodies 0x2600/0x2334/0x18d4/0x1c60/0x1e1c — GAP). */
static VOID AcdHelper2600(_In_ UCHAR Selector) { UNREFERENCED_PARAMETER(Selector); }
static VOID AcdHelper2334(_In_ UCHAR Selector) { UNREFERENCED_PARAMETER(Selector); }
static VOID AcdHelper18d4(_In_ UCHAR Selector) { UNREFERENCED_PARAMETER(Selector); }
static VOID AcdEnableNotify(VOID) { }
static VOID AcdDisableNotify(VOID) { }

/* ------------------------------------------------------------------ */
/* IOCTL handlers                                                      */
/* ------------------------------------------------------------------ */

/* 0xF14008: queue a wait IRP for the next notification (observed 0x1b70). */
static NTSTATUS
AcdQueueWaitIrp(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION sp)
{
    KIRQL irql;

    if (sp->Parameters.DeviceIoControl.OutputBufferLength < ACD_WAIT_OUT_SIZE) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    Irp->IoStatus.Status = STATUS_PENDING;
    IoMarkIrpPending(Irp);

    irql = KeAcquireSpinLockRaiseToDpc(&g_Lock);
    IoSetCancelRoutine(Irp, AcdCancelWaitIrp);
    InsertTailList(&g_WaitIrpList, &Irp->Tail.Overlay.ListEntry);
    KeSetEvent(&g_WorkerEvent, 0, FALSE);
    KeReleaseSpinLock(&g_Lock, irql);

    return STATUS_PENDING;
}

static VOID NTAPI
AcdCancelWaitIrp(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    KIRQL irql;
    UNREFERENCED_PARAMETER(DeviceObject);

    IoReleaseCancelSpinLock(Irp->CancelIrql);
    irql = KeAcquireSpinLockRaiseToDpc(&g_Lock);
    if (Irp->Tail.Overlay.ListEntry.Flink != NULL) {
        RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
    }
    KeReleaseSpinLock(&g_Lock, irql);

    Irp->IoStatus.Status = STATUS_CANCELLED;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

/* 0xF1400C / 0xF18010: set flag 0x11 / 0x12 on the entry matching the key
 * at buffer+4 (observed 0x1334 / 0x1618). */
static NTSTATUS
AcdMarkEntry(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION sp, _In_ BOOLEAN Second)
{
    PUCHAR buffer = (PUCHAR)Irp->AssociatedIrp.SystemBuffer;
    PACD_ENTRY entry;
    KIRQL irql;
    BOOLEAN done = FALSE;

    if (sp->Parameters.DeviceIoControl.InputBufferLength < 0x408) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    irql = KeAcquireSpinLockRaiseToDpc(&g_Lock);
    entry = AcdFindEntry(buffer);
    if (entry != NULL) {
        if (Second) {
            if (entry->Flag12 == 0) {
                entry->Flag12 = 1;
                done = TRUE;
            }
        } else {
            entry->Flag11 = 1;
            done = TRUE;
        }
    }
    KeReleaseSpinLock(&g_Lock, irql);

    return done ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

/* 0xF14014: submit a request (observed 0x1214, with WOW64 size split). */
static NTSTATUS
AcdSubmitRequest(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp, _In_ PIO_STACK_LOCATION sp)
{
    PUCHAR buffer = (PUCHAR)Irp->AssociatedIrp.SystemBuffer;
    ULONG required = ACD_WAIT_OUT_SIZE;
    ULONG flags;
    KIRQL irql;
    NTSTATUS status = STATUS_UNSUCCESSFUL;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (IoIs32bitProcess(Irp)) {
        required = ACD_WAIT_OUT_SIZE_WOW64;
    }
    if (sp->Parameters.DeviceIoControl.InputBufferLength < required) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    flags = *(PULONG)(buffer + ACD_SUBMIT_FLAGS_OFF);

    /* GAP: validation helper 0x2460 (returns nonzero to reject). */

    if (flags & 1) {
        /* Inline execution path: invoke the client callback registered in
         * the request (callback body 0x14d0 — GAP). */
        status = STATUS_SUCCESS;
    } else {
        irql = KeAcquireSpinLockRaiseToDpc(&g_Lock);
        if (AcdQueueSubmit(*(PULONG)buffer, buffer, flags, Irp, 2)) {
            IoSetCancelRoutine(Irp, AcdCancelSubmitIrp);
            status = STATUS_PENDING;
        }
        KeReleaseSpinLock(&g_Lock, irql);
    }
    return status;
}

static VOID NTAPI
AcdCancelSubmitIrp(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    Irp->IoStatus.Status = STATUS_CANCELLED;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

/* 0xF18000: reset (observed 0x15cc). */
static NTSTATUS
AcdResetState(VOID)
{
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_Lock);
    AcdHelper2600(0);
    AcdHelper2334(g_StateByte);
    KeReleaseSpinLock(&g_Lock, irql);
    return STATUS_SUCCESS;
}

/* 0xF18004: flush by selector byte (observed 0x13b4). */
static NTSTATUS
AcdFlushBySelector(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION sp)
{
    PUCHAR buffer = (PUCHAR)Irp->AssociatedIrp.SystemBuffer;
    UCHAR selector;
    KIRQL irql;

    if (sp->Parameters.DeviceIoControl.InputBufferLength < 1) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    selector = buffer[0];
    irql = KeAcquireSpinLockRaiseToDpc(&g_Lock);
    AcdHelper2600(selector);
    if (selector == 0) {
        AcdHelper2334(g_StateByte);
        while (g_FreeListCount > 1 && !IsListEmpty(&g_FreeList)) {
            PLIST_ENTRY e = RemoveHeadList(&g_FreeList);
            ExFreePoolWithTag(CONTAINING_RECORD(e, ACD_ENTRY, Link), 0);
            g_FreeListCount--;
        }
    }
    KeReleaseSpinLock(&g_Lock, irql);
    AcdHelper18d4(selector);
    return STATUS_SUCCESS;
}

/* 0xF18018: enable/disable notifications (observed 0x147c). */
static NTSTATUS
AcdEnableDisable(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION sp)
{
    PUCHAR buffer = (PUCHAR)Irp->AssociatedIrp.SystemBuffer;

    if (sp->Parameters.DeviceIoControl.InputBufferLength < 0x408) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    if (g_StateByte == 0) {
        return STATUS_UNSUCCESSFUL;
    }
    if (buffer[0] != 0) {
        AcdEnableNotify();
    } else {
        AcdDisableNotify();
    }
    return STATUS_SUCCESS;
}

/* 0xF148D0: register a client context (observed 0x1020). */
static NTSTATUS
AcdRegisterClient(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION sp)
{
    PACD_CLIENT client;
    KIRQL irql;
    PVOID *input = (PVOID *)Irp->AssociatedIrp.SystemBuffer;

    if (sp->Parameters.DeviceIoControl.InputBufferLength < sizeof(PVOID)) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    client = (PACD_CLIENT)*input;
    client->Callback1 = (PVOID)AcdClientCallback1;
    client->Callback2 = (PVOID)AcdClientCallback2;
    client->Callback3 = (PVOID)AcdClientCallback3;

    irql = KeAcquireSpinLockRaiseToDpc(&g_Lock);
    client->StateByte = g_StateByte;
    InsertTailList(&g_ClientList, &client->Link);
    KeReleaseSpinLock(&g_Lock, irql);

    Irp->IoStatus.Information = 0;
    return STATUS_SUCCESS;
}

/* Client callbacks the driver installs (bodies 0x14d0/0x1810/0x1120 — GAP). */
static NTSTATUS NTAPI AcdClientCallback1(PVOID A, PVOID B) { UNREFERENCED_PARAMETER(A); UNREFERENCED_PARAMETER(B); return STATUS_SUCCESS; }
static BOOLEAN NTAPI AcdClientCallback2(PVOID A, PVOID B, ULONG C, PVOID D, USHORT E, PVOID F) { UNREFERENCED_PARAMETER(A); UNREFERENCED_PARAMETER(B); UNREFERENCED_PARAMETER(C); UNREFERENCED_PARAMETER(D); UNREFERENCED_PARAMETER(E); UNREFERENCED_PARAMETER(F); return TRUE; }
static VOID NTAPI AcdClientCallback3(PVOID A) { UNREFERENCED_PARAMETER(A); }

/* 0xF148D4: mark sub-entries referencing this client (observed 0x1a78). */
static NTSTATUS
AcdMarkClient(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION sp)
{
    PACD_CLIENT client;
    KIRQL irql;
    PLIST_ENTRY e;
    PVOID *input = (PVOID *)Irp->AssociatedIrp.SystemBuffer;

    if (sp->Parameters.DeviceIoControl.InputBufferLength < sizeof(PVOID)) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    client = (PACD_CLIENT)*input;
    irql = KeAcquireSpinLockRaiseToDpc(&g_Lock);
    for (e = g_EntryList.Flink; e != &g_EntryList; e = e->Flink) {
        /* Observed: nested walk marking sub-nodes whose +0x10 matches the
         * client's +0x18 key. */
        PACD_ENTRY entry = CONTAINING_RECORD(e, ACD_ENTRY, Link);
        if (entry->KeyType == client->Key18) {
            entry->Flag12 = 1;
        }
    }
    /* Observed: takes the client's own lock and clears its state byte. */
    KeAcquireSpinLockAtDpcLevel(&client->Lock);
    client->StateByte = 0;
    KeReleaseSpinLockFromDpcLevel(&client->Lock);
    KeReleaseSpinLock(&g_Lock, irql);
    return STATUS_SUCCESS;
}

/* 0xF148D8: query the state byte (observed 0x155c). */
static NTSTATUS
AcdQueryState(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION sp)
{
    PUCHAR buffer = (PUCHAR)Irp->AssociatedIrp.SystemBuffer;
    KIRQL irql;

    if (sp->Parameters.DeviceIoControl.OutputBufferLength < 1) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    irql = KeAcquireSpinLockRaiseToDpc(&g_Lock);
    buffer[0] = (g_MasterFlag != 0) ? g_StateByte : 0;
    KeReleaseSpinLock(&g_Lock, irql);

    Irp->IoStatus.Information = 1;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                            */
/* ------------------------------------------------------------------ */

static NTSTATUS
AcdDeviceControl(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION sp)
{
    switch (sp->Parameters.DeviceIoControl.IoControlCode) {
    case IOCTL_ACD_QUEUE_WAIT:  return AcdQueueWaitIrp(Irp, sp);
    case IOCTL_ACD_MARK_11:     return AcdMarkEntry(Irp, sp, FALSE);
    case IOCTL_ACD_SUBMIT:      return AcdSubmitRequest(NULL, Irp, sp);
    case IOCTL_ACD_RESET:       return AcdResetState();
    case IOCTL_ACD_FLUSH:       return AcdFlushBySelector(Irp, sp);
    case IOCTL_ACD_MARK_12:     return AcdMarkEntry(Irp, sp, TRUE);
    case IOCTL_ACD_ENABLE:      return AcdEnableDisable(Irp, sp);
    default:                    return STATUS_NOT_IMPLEMENTED;
    }
}

static NTSTATUS
AcdInternalDeviceControl(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION sp)
{
    switch (sp->Parameters.DeviceIoControl.IoControlCode) {
    case IOCTL_ACD_REG_CLIENT:  return AcdRegisterClient(Irp, sp);
    case IOCTL_ACD_MARK_CLIENT: return AcdMarkClient(Irp, sp);
    case IOCTL_ACD_QUERY_STATE: return AcdQueryState(Irp, sp);
    default:                    return STATUS_NOT_IMPLEMENTED;
    }
}

static NTSTATUS NTAPI
AcdDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    UNREFERENCED_PARAMETER(DeviceObject);

    switch (sp->MajorFunction) {
    case IRP_MJ_CREATE:
        InterlockedIncrement(&g_OpenCount);
        status = STATUS_SUCCESS;
        break;
    case IRP_MJ_CLOSE:
        if (InterlockedDecrement(&g_OpenCount) == 0) {
            AcdResetState();
        }
        status = STATUS_SUCCESS;
        break;
    case IRP_MJ_CLEANUP:
        status = STATUS_SUCCESS;
        break;
    case IRP_MJ_DEVICE_CONTROL:
        status = AcdDeviceControl(Irp, sp);
        break;
    case IRP_MJ_INTERNAL_DEVICE_CONTROL:
        status = AcdInternalDeviceControl(Irp, sp);
        break;
    default:
        status = STATUS_NOT_IMPLEMENTED;
        break;
    }

    if (status != STATUS_PENDING) {
        Irp->IoStatus.Information = 0;
        Irp->IoStatus.Status = status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
    }
    return status;
}

/* ------------------------------------------------------------------ */
/* Worker thread / timer / callback                                    */
/* ------------------------------------------------------------------ */

/* System thread main loop (observed 0x2720 head: acquires the cancel spin
 * lock, walks the wait/request lists, dequeues nodes, processes them via
 * 0x28ac, frees with ExFreePool). GAP: full body. */
static VOID NTAPI
AcdWorkerThread(_In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);

    for (;;) {
        KeWaitForSingleObject(&g_WorkerEvent, Executive, KernelMode, FALSE, NULL);
        if (g_Unloading) {
            break;
        }
        /* GAP: queue processing body (0x2720/0x28ac). */
        KeClearEvent(&g_WorkerEvent);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* Timer routine (0x2a70 — GAP: body not disassembled). */
static VOID NTAPI
AcdTimerRoutine(_In_ PDEVICE_OBJECT DeviceObject, _In_opt_ PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Context);
}

/* TCP connection callback (registered on \Callback\TcpConnectionCallbackTemp).
 * Body GAP: enqueues connection-change work for the system thread. */
static VOID NTAPI
AcdTcpConnectionCallback(_In_opt_ PVOID Context, _In_opt_ PVOID Argument1, _In_opt_ PVOID Argument2)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);
}

/* ------------------------------------------------------------------ */
/* DriverEntry / Unload                                                */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING deviceName;
    UNICODE_STRING callbackName;
    UNICODE_STRING routineName;
    OBJECT_ATTRIBUTES attrs;
    ULONG i;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    InitializeListHead(&g_EntryList);
    InitializeListHead(&g_WaitIrpList);
    InitializeListHead(&g_ClientList);
    InitializeListHead(&g_FreeList);
    KeInitializeSpinLock(&g_Lock);
    KeInitializeEvent(&g_WorkerEvent, SynchronizationEvent, FALSE);

    RtlInitUnicodeString(&deviceName, L"\\Device\\RasAcd");
    status = IoCreateDevice(DriverObject, 0, &deviceName, ACD_DEVICE_TYPE,
                            0, FALSE, &g_DeviceObject);
    if (!NT_SUCCESS(status)) {
        DbgPrint("AcdDriver: IoCreateDevice failed %x\n", status);
        return status;
    }

    for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) {
        DriverObject->MajorFunction[i] = AcdDispatch;
    }
    DriverObject->DriverUnload = AcdUnload;

    IoInitializeTimer(g_DeviceObject, AcdTimerRoutine, NULL);

    /* Registry: RasAcd\Parameters\EnableRedirNotifications (observed
     * RTL_QUERY_REGISTRY_TABLE read; value feeds g_MasterFlag/g_StateByte). */

    /* Dynamic resolution observed via MmGetSystemRoutineAddress. */
    RtlInitUnicodeString(&routineName, L"PsTerminateSystemThread");
    (VOID)MmGetSystemRoutineAddress(&routineName);

    /* TCP connection callback object (observed name). */
    RtlInitUnicodeString(&callbackName, L"\\Callback\\TcpConnectionCallbackTemp");
    InitializeObjectAttributes(&attrs, &callbackName,
                               OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
    status = ExCreateCallback((PCALLBACK_OBJECT *)&g_CallbackObject, &attrs, TRUE, FALSE);
    if (NT_SUCCESS(status)) {
        g_CallbackRegistration =
            ExRegisterCallback(g_CallbackObject, AcdTcpConnectionCallback, NULL);
    }

    /* System worker thread (handle/object kept for unload). */
    status = PsCreateSystemThread(&g_ThreadHandle, (ACCESS_MASK)0,
                                  NULL, NULL, NULL, AcdWorkerThread, NULL);
    if (NT_SUCCESS(status)) {
        ObReferenceObjectByHandle(g_ThreadHandle, 0, NULL, KernelMode,
                                  &g_ThreadObject, NULL);
    }

    return STATUS_SUCCESS;
}

static VOID NTAPI
AcdUnload(_In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);

    /* Observed sequence (0x9170). */
    g_Unloading = TRUE;
    KeSetEvent(&g_WorkerEvent, 0, FALSE);

    if (g_ThreadObject != NULL) {
        KeWaitForSingleObject(g_ThreadObject, Executive, KernelMode, FALSE, NULL);
        ObfDereferenceObject(g_ThreadObject);
    }
    if (g_ThreadHandle != NULL) {
        ZwClose(g_ThreadHandle);
    }
    if (g_DeviceObject != NULL) {
        IoDeleteDevice(g_DeviceObject);
    }
    if (g_CallbackRegistration != NULL) {
        ExUnregisterCallback(g_CallbackRegistration);
    }
    if (g_CallbackObject != NULL) {
        ObfDereferenceObject(g_CallbackObject);
    }

    while (!IsListEmpty(&g_FreeList)) {
        PLIST_ENTRY e = RemoveHeadList(&g_FreeList);
        ExFreePoolWithTag(CONTAINING_RECORD(e, ACD_ENTRY, Link), 0);
    }
}
