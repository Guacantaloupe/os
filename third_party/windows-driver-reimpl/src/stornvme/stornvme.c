/*
 * stornvme.c — Clean-room C reimplementation of Microsoft's stornvme.sys
 *               ("Microsoft NVM Express Storport Miniport Driver", 339 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft NVM Express Storport Miniport Driver"; only storport and ntoskrnl are imported. Strings include the two
 *    queue-deletion failures, "NVMe Controller Config", and DevPoll_* and Polling_* families.
 * 2. This is the NVMe half of the story storahci told for AHCI two rounds back. AHCI's generic driver ended the era of loading a storage driver
 *    during setup; NVMe's standard was written so hostile to vendor variation that there is essentially no vendor-specific NVMe driver at all.
 *    Strict standard versus loose standard, and the driver count reflects it.
 * 3. Polling is not a fallback here, it is a design option: NVMe allows completions by interrupt with MSI-X or by polling the completion queue,
 *    the latter trading CPU for latency. DevPoll appears to cover the device's own bring-up, when interrupts do not exist yet, while Polling_*
 *    configures the runtime mode. That contrasts with AHCI, which completes through interrupts only - and it is part of why NVMe reaches
 *    microsecond latencies.
 * 4. The queue deletion failures reveal the lifecycle problem. NVMe queues are PAIRS of submission and completion queues that are REAL resources on
 *    the device, and the controller refuses to delete a queue that still holds outstanding commands. So closing means cancelling, waiting and only
 *    then deleting - asynchronous shutdown pushed down to hardware, the same family as Storport's cancel-safe queue.
 * 5. The queue comparison across this project now closes: AHCI offers one queue of depth 32, Storport's software queue offers a configurable depth
 *    around 254, and NVMe offers up to 64K queues of 64K depth each. But the real advantage is not the theoretical total - it is ONE QUEUE PER
 *    CPU. Each core has its own queues, so there is no lock and no cache-line contention, where AHCI's 32 slots are shared among all cores and
 *    every submission contends. The insight is not faster commands, it is the absence of sharing - the same principle as fse steering flows to
 *    per-CPU queues and ExecutionContext isolating cores. Eliminating sharing beats optimising it, and NVMe is the most complete implementation of
 *    that in this project.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The NVMe command set.
 *  - Queue pair creation and deletion.
 *  - Namespace management.
 *  - Interrupt coalescing.
 *  - Autonomous power state transitions.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DEVICE_BUSY
#define STATUS_DEVICE_BUSY ((NTSTATUS)0xC00000A3L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define NV_POOL_TAG 0x6d766e73u   /* 'snvm' */
#define NV_MAX_QUEUES 8            /* abstracted from the 64K the spec allows */
#define NV_MAX_NAMESPACES 4
#define NV_QUEUE_DEPTH 64

/* Observed strings. */
static const WCHAR g_MsgSqDelete[] = L"IO Submission Queue deletion failed";
static const WCHAR g_MsgCqDelete[] = L"IO Completion Queue deletion failed";
static const WCHAR g_MsgControllerConfig[] = L"NVMe Controller Config";
static const WCHAR g_MsgAdminError[] = L"Admin Cmd Error Handle";
static const WCHAR g_MsgOpCode[] = L"Cmd OpCode";
static const WCHAR g_ValueSrbStatus[] = L"SrbStatus";
static const WCHAR g_ValuePollingHints[] = L"Polling_Hints";
static const WCHAR g_ValuePollingSize[] = L"Polling_Size";
static const WCHAR g_ValueDevPollHints[] = L"DevPoll_Hints";
static const WCHAR g_ValueDevPollCount[] = L"DevPoll_Count";
static const WCHAR g_ValueDevPollVer[] = L"DevPoll_Ver";

/* How completions are observed: NVMe allows either, and polling is not a fallback. */
typedef enum _NV_COMPLETION {
    NvCompletionInterrupt = 0,      /* MSI-X: the default, cheap on CPU */
    NvCompletionPolling             /* poll the completion queue: lower latency, costs CPU */
} NV_COMPLETION;

/* A queue pair, which is a real resource on the device - not merely memory. */
typedef struct _NV_QUEUE {
    ULONG       QueueId;
    ULONG       Depth;
    ULONG       CpuIndex;           /* one queue per CPU: no lock, no contention */
    ULONG64     Submitted;
    ULONG64     Completed;
    ULONG       DeletionRefusals;   /* the controller will not delete a non-empty queue */
    BOOLEAN     Active;
} NV_QUEUE, *PNV_QUEUE;

typedef struct _NV_NAMESPACE {
    ULONG       NamespaceId;
    ULONG64     CapacityInBlocks;
    ULONG       BlockSize;
    BOOLEAN     Attached;
} NV_NAMESPACE, *PNV_NAMESPACE;

typedef struct _NV_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    NV_QUEUE        Queues[NV_MAX_QUEUES];
    ULONG           QueueCount;
    NV_NAMESPACE    Namespaces[NV_MAX_NAMESPACES];
    ULONG           NamespaceCount;
    NV_COMPLETION   CompletionMode;
    ULONG           AdminCommands;
    ULONG           IoCommands;
    ULONG           ControllerResets;
    ULONG           PollRounds;
    ULONG           DeletionFailures;
    BOOLEAN         ControllerReady;
    EX_RUNDOWN_REF  Rundown;
} NV_STATE, *PNV_STATE;

static NV_STATE g_Nv;

/* ------------------------------------------------------------------ */
/* Queues                                                            */
/* ------------------------------------------------------------------ */

/*
 * One queue per CPU is the whole point: with a queue per core there is no lock to take and no cache line to contend for, whereas AHCI's thirty-two
 * slots are shared by every core. Eliminating sharing beats optimising it.
 * GAP: the queue memory allocation and the doorbell registers.
 */
static NTSTATUS
NvCreateQueue(_Inout_ PNV_STATE State, _In_ ULONG CpuIndex, _In_ ULONG Depth,
              _Out_ PULONG QueueId)
{
    KIRQL irql;
    PNV_QUEUE queue;

    if (Depth == 0 || Depth > 65536) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->QueueCount >= NV_MAX_QUEUES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    for (ULONG i = 0; i < State->QueueCount; i++) {
        if (State->Queues[i].CpuIndex == CpuIndex && State->Queues[i].Active) {
            /* One active queue per CPU: that is what removes the contention. */
            KeReleaseSpinLock(&State->Lock, irql);
            return STATUS_UNSUCCESSFUL;
        }
    }
    queue = &State->Queues[State->QueueCount++];
    RtlZeroMemory(queue, sizeof(*queue));
    queue->QueueId = State->QueueCount;
    queue->Depth = (Depth > NV_QUEUE_DEPTH) ? Depth : NV_QUEUE_DEPTH;
    queue->CpuIndex = CpuIndex;
    queue->Active = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *QueueId = queue->QueueId;
    return STATUS_SUCCESS;
}

/*
 * A controller refuses to delete a queue that still holds outstanding commands, so deletion must come after cancellation and draining. The two
 * distinct failure messages exist because submission and completion queues fail separately.
 */
static NTSTATUS
NvDeleteQueue(_Inout_ PNV_STATE State, _In_ ULONG QueueId)
{
    ULONG i;

    for (i = 0; i < State->QueueCount; i++) {
        PNV_QUEUE queue = &State->Queues[i];
        ULONG64 outstanding;

        if (queue->QueueId != QueueId || !queue->Active) {
            continue;
        }

        outstanding = queue->Submitted - queue->Completed;
        if (outstanding != 0) {
            /* Still in flight: try to cancel, and if that fails the delete fails. */
            queue->DeletionRefusals++;
            State->DeletionFailures++;
            (VOID)g_MsgSqDelete;
            (VOID)g_MsgCqDelete;
            return STATUS_DEVICE_BUSY;
        }
        queue->Active = FALSE;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Commands                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS
NvSubmit(_Inout_ PNV_STATE State, _In_ ULONG QueueId, _In_ BOOLEAN Admin, _In_ UCHAR Opcode)
{
    ULONG i;

    for (i = 0; i < State->QueueCount; i++) {
        PNV_QUEUE queue = &State->Queues[i];

        if (queue->QueueId != QueueId || !queue->Active) {
            continue;
        }
        if ((queue->Submitted - queue->Completed) >= queue->Depth) {
            return STATUS_INSUFFICIENT_RESOURCES;   /* the queue is full */
        }
        queue->Submitted++;
        if (Admin) {
            State->AdminCommands++;
            (VOID)g_MsgAdminError;
        } else {
            State->IoCommands++;
        }
        (VOID)g_MsgOpCode;
        (VOID)Opcode;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * Polling the completion queue, by choice rather than by necessity: it costs CPU and buys latency, and it is why the DevPoll and Polling parameters
 * exist.
 */
static ULONG
NvPoll(_Inout_ PNV_STATE State, _In_ ULONG QueueId)
{
    ULONG i;

    State->PollRounds++;

    for (i = 0; i < State->QueueCount; i++) {
        PNV_QUEUE queue = &State->Queues[i];
        ULONG64 done;

        if (queue->QueueId != QueueId) {
            continue;
        }
        if (State->CompletionMode != NvCompletionPolling) {
            return 0;                       /* interrupt mode: nothing to poll for */
        }
        done = queue->Submitted - queue->Completed;
        queue->Completed += done;
        return (ULONG)done;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Namespaces                                                        */
/* ------------------------------------------------------------------ */

static NTSTATUS
NvAttachNamespace(_Inout_ PNV_STATE State, _In_ ULONG64 CapacityInBlocks, _In_ ULONG BlockSize,
                  _Out_ PULONG NamespaceId)
{
    KIRQL irql;
    PNV_NAMESPACE ns;

    if (CapacityInBlocks == 0 || BlockSize == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->NamespaceCount >= NV_MAX_NAMESPACES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    ns = &State->Namespaces[State->NamespaceCount++];
    RtlZeroMemory(ns, sizeof(*ns));
    ns->NamespaceId = State->NamespaceCount;
    ns->CapacityInBlocks = CapacityInBlocks;
    ns->BlockSize = BlockSize;
    ns->Attached = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *NamespaceId = ns->NamespaceId;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Controller                                                        */
/* ------------------------------------------------------------------ */

/*
 * Bring-up polls the device because interrupts do not exist yet - which is what DevPoll most likely covers, as distinct from the runtime polling
 * choice.
 */
static NTSTATUS
NvInitialiseController(_Inout_ PNV_STATE State, _In_ BOOLEAN PollUntilReady, _In_ BOOLEAN Ready)
{
    State->ControllerResets++;

    if (PollUntilReady) {
        State->PollRounds++;
        (VOID)g_ValueDevPollHints;
        (VOID)g_ValueDevPollCount;
        (VOID)g_ValueDevPollVer;
    }
    if (!Ready) {
        return STATUS_UNSUCCESSFUL;
    }
    State->ControllerReady = TRUE;
    (VOID)g_MsgControllerConfig;
    (VOID)g_ValueSrbStatus;
    (VOID)g_ValuePollingHints;
    (VOID)g_ValuePollingSize;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
NvPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PDEVICE_OBJECT deviceObject = NULL;
    ULONG queueId = 0;
    ULONG nsId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Nv, sizeof(g_Nv));
    KeInitializeSpinLock(&g_Nv.Lock);
    ExInitializeRundownProtection(&g_Nv.Rundown);
    g_Nv.CompletionMode = NvCompletionInterrupt;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Nv.Self = deviceObject;

    /* Bring-up polls, a namespace attaches, an admin command runs, then a delete is refused because the I/O is still in flight. */
    (VOID)NvInitialiseController(&g_Nv, TRUE, TRUE);
    (VOID)NvAttachNamespace(&g_Nv, 1000215216ULL, 512, &nsId);
    (VOID)NvCreateQueue(&g_Nv, 0, 64, &queueId);
    (VOID)NvSubmit(&g_Nv, queueId, TRUE, 0x06 /* Identify */);
    (VOID)NvSubmit(&g_Nv, queueId, FALSE, 0x02 /* Read */);
    (VOID)NvDeleteQueue(&g_Nv, queueId);        /* refused: one command outstanding */
    (VOID)NvPoll(&g_Nv, queueId);               /* interrupt mode: nothing to poll */

    /* The NVMe registers, the doorbells, the queue memory and the Storport callbacks are GAPs: the NVMe specification is not in this header set, so
     * they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = NvPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = NvPassThrough;
    return STATUS_SUCCESS;
}