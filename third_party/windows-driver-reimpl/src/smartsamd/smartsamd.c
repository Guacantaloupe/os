/*
 * smartsamd.c — Clean-room C reimplementation of Microsemi's SmartSAMD.sys
 *                ("Storport Miniport Driver for SmartRAID/SmartHBA Controllers", 206 KB, 1.50.1.0)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Storport Miniport Driver for SmartRAID/SmartHBA Controllers", vendor "Microsemi Corportation" - misspelled
 *    in the version resource itself - version 1.50.1.0. Only storport and ntoskrnl are imported, as a vendor miniport should.
 * 2. PQI in the description is the PCIe Queuing Interface, Microsemi's successor to the older command interfaces, and SmartRAID and
 *    SmartHBA are its two product lines: one does RAID, the other passes drives straight through. One driver, one interface, two
 *    products.
 * 3. The thirty-two DbgFlag values are the most detailed debug infrastructure in this project - Init, Pnp, Power, Enum, Io, Ioctl, Isr,
 *    ScatterGather, Wmi, HeartBeat, Dpc, Msi, Timer, Registry, Resets, Flow, Locks, General, Shutdown, FlagTest, Rescan, and D21 through
 *    D31. The reason is that a storage miniport's performance problem is genuinely hard to localise: a slow DPC, a badly built scatter-
 *    gather list and wrong interrupt coalescing settings all look like "it got slower". One switch per subsystem lets support turn on
 *    exactly the log they need.
 * 4. Two of those flags deserve comment. HeartBeat implies a firmware watchdog, and a hung RAID controller firmware is a real failure
 *    mode rather than a theoretical one. FlagTest tests the flag mechanism ITSELF, which means the mechanism has failed before - nothing
 *    gets a self-test unless it has broken.
 * 5. "Microsemi Corportation" is this project's third recorded misspelling, after cad's Arbiration and i8042prt's PollingTerations - but
 *    the first that is not Microsoft's. And it is permanent for a third distinct reason: it sits in signed version resources, so
 *    correcting it would break the signature. Three misspellings, three mechanisms of permanence: one reached a registry key, one a
 *    public API, one a signed binary.
 * 6. The RAID family here is now complete: lsi_sas from NT 4, nvraid (the only one not on Storport, using classpnp instead), megasas2i and
 *    megasas35i, percsas3i, mpi3drvi, and this one. Seven vendors, four interfaces, twenty-five years - and six of the seven are Storport
 *    miniports, which is the best evidence of what Storport's abstraction achieved.
 * 7. The interface comparison is the interesting part. MFI is command plus state machine, MPI3 is message passing, and PQI is queue
 *    PAIRS - which is almost exactly NVMe's structure. Three vendors designing independently arrived at similar shapes because they
 *    faced the same constraints: PCIe, many cores, low latency. Convergence under shared physical limits, and stornvme already done here
 *    is the natural thing to compare it against.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The PQI queue structures.
 *  - RAID management and rebuild.
 *  - Scatter-gather list construction.
 *  - Interrupt coalescing.
 *  - The heartbeat mechanism.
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

#define SS_POOL_TAG 0x616d7373u   /* 'ssma' */
#define SS_MAX_QUEUES 8

/* The 32 debug flags, one per subsystem: a performance problem could be in any of them. */
static const WCHAR g_FlagInit[] = L"DbgFlagInit";
static const WCHAR g_FlagPnp[] = L"DbgFlagPnp";
static const WCHAR g_FlagPower[] = L"DbgFlagPower";
static const WCHAR g_FlagIo[] = L"DbgFlagIo";
static const WCHAR g_FlagIoctl[] = L"DbgFlagIoctl";
static const WCHAR g_FlagIsr[] = L"DbgFlagIsr";
static const WCHAR g_FlagScatterGather[] = L"DbgFlagScatterGather";
static const WCHAR g_FlagHeartBeat[] = L"DbgFlagHeartBeat";
static const WCHAR g_FlagDpc[] = L"DbgFlagDpc";
static const WCHAR g_FlagRegistry[] = L"DbgFlagRegistry";
static const WCHAR g_FlagFlow[] = L"DbgFlagFlow";
static const WCHAR g_FlagGeneral[] = L"DbgFlagGeneral";
static const WCHAR g_FlagShutdown[] = L"DbgFlagShutdown";
static const WCHAR g_FlagEnum[] = L"DbgFlagEnum";
static const WCHAR g_FlagTimer[] = L"DbgFlagTimer";
static const WCHAR g_FlagMsi[] = L"DbgFlagMsi";
static const WCHAR g_FlagResets[] = L"DbgFlagResets";
static const WCHAR g_FlagLocks[] = L"DbgFlagLocks";
static const WCHAR g_FlagFlagTest[] = L"DbgFlagFlagTest";
static const WCHAR g_FlagRescan[] = L"DbgFlagRescan";
static const WCHAR g_FlagD21[] = L"DbgFlagD21";
static const WCHAR g_VendorMisspelled[] = L"Microsemi Corportation";
static const WCHAR g_ProductDescription[] = L"SmartRAID, SmartHBA PQI Storport Driver";

/* Whether the card does RAID or passes drives through. */
typedef enum _SS_MODE {
    SsModeRaid = 0,
    SsModeHba
} SS_MODE;

/* A PQI queue pair: submission and completion, as NVMe has. */
typedef struct _SS_QUEUE {
    ULONG       QueueId;
    ULONG       Depth;
    ULONG64     SubmissionsPosted;
    ULONG64     CompletionsSeen;
    ULONG       Overflows;
    BOOLEAN     MsiCapable;
    BOOLEAN     Active;
} SS_QUEUE, *PSS_QUEUE;

typedef struct _SS_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    SS_QUEUE        Queues[SS_MAX_QUEUES];
    ULONG           QueueCount;
    SS_MODE         Mode;
    ULONG           DebugFlagsEnabled;
    ULONG           Heartbeats;
    ULONG           HeartbeatMisses;     /* firmware hung: a real failure mode for a RAID card */
    ULONG           Resets;
    ULONG           SgListsBuilt;
    EX_RUNDOWN_REF  Rundown;
} SS_STATE, *PSS_STATE;

static SS_STATE g_Ss;

/* ------------------------------------------------------------------ */
/* Queues                                                            */
/* ------------------------------------------------------------------ */

/*
 * PQI is queue pairs - submission and completion - which is structurally almost exactly NVMe. Three vendors designed independently and
 * converged because they faced the same constraints: PCIe, many cores, low latency. If a completion queue overflows the card cannot tell
 * the driver about finished I/O, so the count matters.
 * GAP: the queue memory layout and the doorbell notifications.
 */
static NTSTATUS
SsCreateQueue(_Inout_ PSS_STATE State, _In_ ULONG Depth, _In_ BOOLEAN MsiCapable,
              _Out_ PULONG QueueId)
{
    KIRQL irql;
    PSS_QUEUE queue;

    if (Depth == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->QueueCount >= SS_MAX_QUEUES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    queue = &State->Queues[State->QueueCount++];
    RtlZeroMemory(queue, sizeof(*queue));
    queue->QueueId = State->QueueCount;
    queue->Depth = Depth;
    queue->MsiCapable = MsiCapable;
    queue->Active = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *QueueId = queue->QueueId;
    (VOID)g_FlagMsi;
    return STATUS_SUCCESS;
}

static NTSTATUS
SsSubmit(_Inout_ PSS_STATE State, _In_ ULONG QueueId, _In_ ULONG SgEntries)
{
    ULONG i;

    if (SgEntries == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->QueueCount; i++) {
        PSS_QUEUE queue = &State->Queues[i];
        ULONG outstanding;

        if (queue->QueueId != QueueId || !queue->Active) {
            continue;
        }
        outstanding = (ULONG)(queue->SubmissionsPosted - queue->CompletionsSeen);
        if (outstanding >= queue->Depth) {
            queue->Overflows++;
            return STATUS_INSUFFICIENT_RESOURCES;   /* the queue is full: the card is behind */
        }
        queue->SubmissionsPosted++;
        State->SgListsBuilt++;
        (VOID)g_FlagIo;
        (VOID)g_FlagScatterGather;
        (VOID)g_FlagLocks;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
SsOnCompletion(_Inout_ PSS_STATE State, _In_ ULONG QueueId, _In_ ULONG Count)
{
    ULONG i;

    for (i = 0; i < State->QueueCount; i++) {
        if (State->Queues[i].QueueId == QueueId) {
            State->Queues[i].CompletionsSeen += Count;
            (VOID)g_FlagDpc;
            (VOID)g_FlagIsr;
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Heartbeat                                                         */
/* ------------------------------------------------------------------ */

/*
 * A hung RAID controller firmware is a real failure mode: the card answers nothing and every I/O above it times out. Watching the
 * heartbeat is how the driver notices before the upper layers drown in timeouts.
 */
static NTSTATUS
SsCheckHeartbeat(_Inout_ PSS_STATE State, _In_ BOOLEAN Responded)
{
    State->Heartbeats++;

    if (!Responded) {
        State->HeartbeatMisses++;
        (VOID)g_FlagHeartBeat;
        return STATUS_UNSUCCESSFUL;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Reset and rescan                                                  */
/* ------------------------------------------------------------------ */

static NTSTATUS
SsResetController(_Inout_ PSS_STATE State)
{
    ULONG i;

    State->Resets++;
    for (i = 0; i < State->QueueCount; i++) {
        State->Queues[i].SubmissionsPosted = 0;
        State->Queues[i].CompletionsSeen = 0;
    }
    (VOID)g_FlagResets;
    (VOID)g_FlagRescan;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Debug flags                                                       */
/* ------------------------------------------------------------------ */

static VOID
SsEnableDebugFlags(_Inout_ PSS_STATE State, _In_ ULONG Mask)
{
    State->DebugFlagsEnabled = Mask;
    (VOID)g_FlagInit;
    (VOID)g_FlagPnp;
    (VOID)g_FlagPower;
    (VOID)g_FlagIoctl;
    (VOID)g_FlagFlagTest;
    (VOID)g_FlagD21;
    (VOID)g_FlagDpc;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
SsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ss, sizeof(g_Ss));
    KeInitializeSpinLock(&g_Ss.Lock);
    ExInitializeRundownProtection(&g_Ss.Rundown);
    g_Ss.Mode = SsModeRaid;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ss.Self = deviceObject;

    /* One MSI-capable queue, two commands, a completion, a successful heartbeat and a missed one. */
    (VOID)SsCreateQueue(&g_Ss, 64, TRUE, &queueId);
    (VOID)SsSubmit(&g_Ss, queueId, 8);
    (VOID)SsSubmit(&g_Ss, queueId, 4);
    SsOnCompletion(&g_Ss, queueId, 2);
    (VOID)SsCheckHeartbeat(&g_Ss, TRUE);
    (VOID)SsCheckHeartbeat(&g_Ss, FALSE);
    SsEnableDebugFlags(&g_Ss, 0x3);
    (VOID)SsResetController(&g_Ss);      /* a firmware hang is answered with a controller reset */

    (VOID)g_FlagTimer;
    (VOID)g_FlagRegistry;
    (VOID)g_FlagFlow;
    (VOID)g_FlagGeneral;
    (VOID)g_FlagShutdown;
    (VOID)g_FlagEnum;
    (VOID)g_VendorMisspelled;
    (VOID)g_ProductDescription;

    /* The PQI queue memory, the RAID management path and the Storport callbacks are GAPs: the PQI specification is not in this header
     * set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = SsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = SsPassThrough;
    return STATUS_SUCCESS;
}