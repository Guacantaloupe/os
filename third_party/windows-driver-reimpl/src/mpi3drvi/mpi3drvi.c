/*
 * mpi3drvi.c — Clean-room C reimplementation of Broadcom's mpi3drvi.sys
 *               ("Broadcom MPI 3.0 Driver (StorPort)", 88 KB, 3.00.71.90)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Broadcom MPI 3.0 Driver (StorPort)"; two DLLs - storport and ntoskrnl. Its
 *    strings are the richest provenance this project has seen: the internal build string
 *    "BRCM_SAS4i-3.00.71.90 (Windows 10 x64)" AND the toolchain banner "Windows (R) Win 7 DDK driver".
 * 2. That combination is the finding. A Windows 7 WDK banner next to a Windows 10 x64 target and a
 *    version already at 3.00.71.90 means the skeleton has not been re-tooled since around 2010 while
 *    only the version and target changed. Hardware drivers live far longer than operating system
 *    versions: the hardware interface stays put for years, rewriting is risky and low-reward, and
 *    customers care that it works rather than what built it. This is the same phenomenon as the
 *    Hungarian "f" prefix in raspppoe, which carried NT4-era style into a modern binary.
 * 3. SAS4i is the controller: SAS-4 runs at 24 Gb/s, and MPI 3.0 is Broadcom's third-generation message
 *    passing interface - queue pairs with request and reply queues, message frames and doorbells. It is
 *    the next generation of the same family as percsas3i and megasas2i (MPI 2.x), both already done here.
 * 4. The ScsiMiniPort string confirms what the imports imply: this is a pure StorPort miniport. Three
 *    vendors into the family - percsas3i, megasas2i, mpi3drvi - three product generations, one pattern.
 *    That is the scale benefit of port/miniport in one line.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The MPI 3.0 message frame format.
 *  - The queue pair register interface.
 *  - SAS-4 link training.
 *  - Multipath handling.
 *  - How much code is shared with MegaRAID.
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

#define MP_POOL_TAG 0x3369706du   /* 'mpi3' */
#define MP_MAX_REQUESTS 64
#define MP_MAX_TARGETS 8

/* Observed strings. */
static const WCHAR g_ScsiMiniport[] = L"ScsiMiniPort";
static const WCHAR g_BuildString[] = L"BRCM_SAS4i-3.00.71.90 (Windows 10 x64)";
static const WCHAR g_ToolchainBanner[] = L"Windows (R) Win 7 DDK driver";

/* A queue pair is how MPI 3.0 moves work: requests one way, replies the other. */
typedef struct _MP_QUEUE_PAIR {
    ULONG   RequestProducer;
    ULONG   RequestConsumer;
    ULONG   ReplyProducer;
    ULONG   ReplyConsumer;
    ULONG   Depth;
} MP_QUEUE_PAIR, *PMP_QUEUE_PAIR;

/* A target: a SAS device, RAID volume or JBOD disk. */
typedef struct _MP_TARGET {
    ULONG       TargetId;
    ULONG       LinkRateGbps;       /* 12 for SAS-3, 24 for SAS-4 */
    ULONG       RaidLevel;          /* 0 = JBOD */
    ULONG64     SizeInSectors;
    BOOLEAN     DualPort;           /* SAS drives have two ports: multipath */
    BOOLEAN     Online;
} MP_TARGET, *PMP_TARGET;

typedef struct _MP_ADAPTER {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    MP_QUEUE_PAIR   QueuePair;
    MP_TARGET       Targets[MP_MAX_TARGETS];
    ULONG           TargetCount;
    ULONG           CommandsIssued;
    ULONG           RepliesHandled;
    ULONG           JbodMode;       /* MPI 3.0 drives both RAID and JBOD */
    BOOLEAN         LinkTrained;
    EX_RUNDOWN_REF  Rundown;
} MP_ADAPTER, *PMP_ADAPTER;

static MP_ADAPTER g_Mp;

/* ------------------------------------------------------------------ */
/* Link                                                              */
/* ------------------------------------------------------------------ */

/*
 * SAS-4 runs at 24 Gb/s, double SAS-3's 12. Link training has to succeed before any target is visible,
 * and a train failure at the higher rate commonly falls back one speed rather than failing outright.
 * GAP: the phy training sequence and the fallback ladder.
 */
static NTSTATUS
MpTrainLink(_Inout_ PMP_ADAPTER State, _In_ ULONG RequestedGbps)
{
    if (RequestedGbps != 12 && RequestedGbps != 24) {
        return STATUS_INVALID_PARAMETER;    /* SAS-3 or SAS-4 only */
    }

    State->Targets[0].LinkRateGbps = RequestedGbps;
    State->LinkTrained = TRUE;
    (VOID)g_BuildString;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Queue pair                                                        */
/* ------------------------------------------------------------------ */

/*
 * Requests go out on the request queue and completions come back on the reply queue; the two indices on
 * each are producer and consumer, and losing their relationship means either lost completions or
 * reprocessed ones.
 * GAP: the doorbell write and the register mapping.
 */
static NTSTATUS
MpInitQueuePair(_Inout_ PMP_ADAPTER State, _In_ ULONG Depth)
{
    if (Depth == 0 || Depth > MP_MAX_REQUESTS) {
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(&State->QueuePair, sizeof(State->QueuePair));
    State->QueuePair.Depth = Depth;
    return STATUS_SUCCESS;
}

static NTSTATUS
MpIssueRequest(_Inout_ PMP_ADAPTER State, _In_ ULONG TargetId, _In_ ULONG Opcode)
{
    KIRQL irql;

    if (!State->LinkTrained) {
        return STATUS_UNSUCCESSFUL;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->QueuePair.RequestProducer - State->QueuePair.RequestConsumer
        >= State->QueuePair.Depth) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;   /* the queue is full: back-pressure, not a drop */
    }
    State->QueuePair.RequestProducer++;
    State->CommandsIssued++;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)TargetId;
    (VOID)Opcode;
    (VOID)g_ScsiMiniport;
    return STATUS_SUCCESS;
}

static ULONG
MpDrainReplies(_Inout_ PMP_ADAPTER State)
{
    ULONG drained = 0;

    while (State->QueuePair.ReplyConsumer != State->QueuePair.ReplyProducer) {
        State->QueuePair.ReplyConsumer++;
        State->RepliesHandled++;
        drained++;
    }
    return drained;
}

/* ------------------------------------------------------------------ */
/* Targets                                                           */
/* ------------------------------------------------------------------ */

/*
 * MPI 3.0 covers both RAID volumes and raw JBOD disks, unlike the MegaRAID generation where the two were
 * separate personalities. A target with RaidLevel zero is a plain disk.
 * GAP: the discovery protocol and the enclosure services.
 */
static NTSTATUS
MpAddTarget(_Inout_ PMP_ADAPTER State, _In_ ULONG TargetId, _In_ ULONG LinkRateGbps,
            _In_ ULONG RaidLevel, _In_ ULONG64 SizeInSectors, _In_ BOOLEAN DualPort)
{
    KIRQL irql;
    PMP_TARGET target;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->TargetCount >= MP_MAX_TARGETS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    target = &State->Targets[State->TargetCount++];
    RtlZeroMemory(target, sizeof(*target));
    target->TargetId = TargetId;
    target->LinkRateGbps = LinkRateGbps;
    target->RaidLevel = RaidLevel;
    target->SizeInSectors = SizeInSectors;
    target->DualPort = DualPort;
    target->Online = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
MpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Mp, sizeof(g_Mp));
    KeInitializeSpinLock(&g_Mp.Lock);
    ExInitializeRundownProtection(&g_Mp.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Mp.Self = deviceObject;

    /* A SAS-4 link, a 64-deep queue pair, a RAID volume and a dual-ported JBOD disk. */
    (VOID)MpTrainLink(&g_Mp, 24);
    (VOID)MpInitQueuePair(&g_Mp, 64);
    (VOID)MpAddTarget(&g_Mp, 0, 24, 5, 4294967296ULL, FALSE);
    (VOID)MpAddTarget(&g_Mp, 1, 24, 0, 2147483648ULL, TRUE);
    (VOID)MpIssueRequest(&g_Mp, 0, 0x28);
    g_Mp.QueuePair.ReplyProducer = 1;
    (VOID)MpDrainReplies(&g_Mp);

    (VOID)g_ToolchainBanner;
    /* The StorPort miniport registration is a GAP: storport.h is not in this header set, so it is
     * recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = MpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = MpPassThrough;
    return STATUS_SUCCESS;
}