/*
 * applessd.c — Clean-room C reimplementation of Apple's AppleSSD.sys
 *               ("Apple Solid State Drive Device", 111 KB, 6.1.7800.1, Boot Camp)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Apple Solid State Drive Device"; vendor Apple Inc.; the product string is Boot Camp.
 *    Imports are storport and ntoskrnl, so it is a StorPort miniport. Its string table holds nothing but the
 *    version resource.
 * 2. Boot Camp is how a Mac runs Windows, and it ships Windows drivers. This one drives Apple's own SSD
 *    controller: although based on NVMe, parts of it are non-standard - certain registers or an initialisation
 *    sequence that differs from the specification - so the generic stornvme may fail to bring it up, and Apple
 *    supplies its own miniport.
 * 3. That makes it the third vendor family in this project's storage drivers, after Broadcom/Avago and Intel, and
 *    the first from a company that is not primarily a Windows vendor. It is worth stating why a vendor driver sits
 *    in the Windows drivers directory at all: WHQL-certified third-party drivers ship with the system because
 *    without them the machine cannot boot. Microsoft provides the fallback (basicdisplay, basicrender) and the
 *    vendors provide the specialisation.
 * 4. The empty string table is a SIXTH cause, beyond the five already catalogued (no function, in ACPI, the peer
 *    decides, the external spec defines it, the standard is complete): a vendor miniport needs nothing but its
 *    version resource, because its behaviour is entirely fixed by the hardware interface and StorPort supplies the
 *    logging. It is the minimal-driver shape - necessary callbacks and no observable surface of its own.
 * 5. The risk is worth recording too. A vendor-specific storage driver is a single point of failure: when Apple
 *    stops updating it for a model, that model cannot safely upgrade Windows, and a bug in it decides whether the
 *    machine boots at all. That is true of every StorPort miniport here, but the Apple case adds a layer - a port
 *    from another platform, with a narrower test matrix than a native Windows vendor's.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - Where it differs from standard NVMe.
 *  - Queue depth and interrupt handling.
 *  - Power state transitions.
 *  - The health reporting interface.
 *  - Whether stornvme could replace it.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define AS_POOL_TAG 0x64737061u   /* 'apsd' */
#define AS_MAX_QUEUES 4
#define AS_QUEUE_DEPTH 64

/* Storage power states, which matter more than usual on a laptop's boot disk. */
typedef enum _AS_POWER {
    AsPowerD0 = 0,                  /* full on */
    AsPowerD3                     /* sleeping: the disk must survive it */
} AS_POWER;

/* One NVMe submission/completion queue pair. */
typedef struct _AS_QUEUE {
    ULONG       QueueId;
    ULONG       Producer;
    ULONG       Consumer;
    ULONG       Depth;
    ULONG       InterruptVector;
    BOOLEAN     Enabled;
} AS_QUEUE, *PAS_QUEUE;

typedef struct _AS_CONTROLLER {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    AS_QUEUE        Queues[AS_MAX_QUEUES];
    ULONG           QueueCount;
    AS_POWER        Power;
    ULONG64         CapacityInSectors;
    ULONG           TemperatureC;
    ULONG           PercentageUsed;     /* NVMe's wear indicator */
    ULONG           CommandsIssued;
    ULONG           Completions;
    ULONG           Resets;
    BOOLEAN         NonStandardInitDone; /* the reason this driver exists at all */
    EX_RUNDOWN_REF  Rundown;
} AS_CONTROLLER, *PAS_CONTROLLER;

static AS_CONTROLLER g_As;

/* ------------------------------------------------------------------ */
/* Initialisation                                                    */
/* ------------------------------------------------------------------ */

/*
 * The non-standard part. Without this sequence the controller does not answer, which is exactly why the generic NVMe
 * driver is not used on this hardware - and why a wrong assumption here means a machine that cannot boot.
 * GAP: the vendor-specific register writes.
 */
static NTSTATUS
AsNonStandardInit(_Inout_ PAS_CONTROLLER State)
{
    /* GAP: the sequence that differs from the NVMe specification. */
    State->NonStandardInitDone = TRUE;
    return STATUS_SUCCESS;
}

static NTSTATUS
AsCreateQueue(_Inout_ PAS_CONTROLLER State, _In_ ULONG Depth, _In_ ULONG InterruptVector,
              _Out_ PULONG QueueId)
{
    KIRQL irql;
    PAS_QUEUE queue;

    if (Depth == 0 || Depth > AS_QUEUE_DEPTH) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->QueueCount >= AS_MAX_QUEUES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    queue = &State->Queues[State->QueueCount++];
    RtlZeroMemory(queue, sizeof(*queue));
    queue->QueueId = State->QueueCount;
    queue->Depth = Depth;
    queue->InterruptVector = InterruptVector;
    queue->Enabled = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *QueueId = queue->QueueId;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Commands                                                          */
/* ------------------------------------------------------------------ */

/*
 * A full queue is back-pressure. Discarding a command silently would leave the upper layer waiting for a
 * completion that never arrives, which on a boot disk means a hang at the worst possible moment.
 * GAP: the submission and completion ring memory.
 */
static NTSTATUS
AsSubmit(_Inout_ PAS_CONTROLLER State, _In_ ULONG QueueId, _In_ ULONG Opcode)
{
    PAS_QUEUE queue = NULL;
    ULONG i;

    if (!State->NonStandardInitDone) {
        return STATUS_UNSUCCESSFUL;     /* nothing works before the vendor sequence */
    }

    for (i = 0; i < State->QueueCount; i++) {
        if (State->Queues[i].QueueId == QueueId && State->Queues[i].Enabled) {
            queue = &State->Queues[i];
            break;
        }
    }
    if (queue == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (queue->Producer - queue->Consumer >= queue->Depth) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    queue->Producer++;
    State->CommandsIssued++;
    (VOID)Opcode;
    return STATUS_SUCCESS;
}

static ULONG
AsDrainCompletions(_Inout_ PAS_CONTROLLER State, _In_ ULONG QueueId)
{
    ULONG drained = 0;
    ULONG i;

    for (i = 0; i < State->QueueCount; i++) {
        if (State->Queues[i].QueueId != QueueId) {
            continue;
        }
        while (State->Queues[i].Consumer != State->Queues[i].Producer) {
            State->Queues[i].Consumer++;
            State->Completions++;
            drained++;
        }
    }
    return drained;
}

/* ------------------------------------------------------------------ */
/* Power and health                                                  */
/* ------------------------------------------------------------------ */

/*
 * A laptop's boot disk has to come back from D3 reliably: a disk that fails to resume is a machine that will not
 * wake, which is a worse failure than a slow one.
 * GAP: the power state handshake.
 */
static NTSTATUS
AsSetPower(_Inout_ PAS_CONTROLLER State, _In_ AS_POWER Power)
{
    if (Power == State->Power) {
        return STATUS_SUCCESS;
    }
    if (Power == AsPowerD3) {
        /* Nothing may be in flight when the controller sleeps. */
        if (State->CommandsIssued != State->Completions) {
            return STATUS_UNSUCCESSFUL;
        }
    }
    State->Power = Power;
    return STATUS_SUCCESS;
}

static VOID
AsReadHealth(_Inout_ PAS_CONTROLLER State, _Out_ PULONG TemperatureC, _Out_ PULONG PercentageUsed)
{
    *TemperatureC = State->TemperatureC;
    *PercentageUsed = State->PercentageUsed;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
AsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG temperature = 0;
    ULONG used = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_As, sizeof(g_As));
    KeInitializeSpinLock(&g_As.Lock);
    ExInitializeRundownProtection(&g_As.Rundown);
    g_As.Power = AsPowerD0;
    g_As.CapacityInSectors = 1000215216ULL;     /* a 512 GB class device */
    g_As.TemperatureC = 41;
    g_As.PercentageUsed = 3;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_As.Self = deviceObject;

    /* Vendor sequence, one queue, one command, a sleep that is refused while work is outstanding. */
    (VOID)AsNonStandardInit(&g_As);
    (VOID)AsCreateQueue(&g_As, AS_QUEUE_DEPTH, 0, &queueId);
    (VOID)AsSubmit(&g_As, queueId, 0x02);
    (VOID)AsSetPower(&g_As, AsPowerD3);          /* refused: the command is still in flight */
    (VOID)AsDrainCompletions(&g_As, queueId);
    (VOID)AsSetPower(&g_As, AsPowerD3);          /* now allowed */
    AsReadHealth(&g_As, &temperature, &used);

    /* The StorPort miniport registration is a GAP: storport.h is not in this header set, so it is recorded rather
     * than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = AsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = AsPassThrough;
    return STATUS_SUCCESS;
}