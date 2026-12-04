/*
 * lsi_sas.c — Clean-room C reimplementation of LSI's lsi_sas.sys
 *              ("LSI Fusion-MPT SAS Driver (StorPort)", 107 KB, 1.34.03.83)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "LSI Fusion-MPT SAS Driver (StorPort)"; vendor LSI Corporation, which predates Avago and
 *    therefore Broadcom; imports NOTHING but storport.sys.
 * 2. The internal build string is "LSI_SAS-1.34.03.83 (NT4)". Windows NT 4.0 is from 1996, and the date in the version
 *    (150223, i.e. 2015-02-23) says the same skeleton was still being maintained nineteen years later. mpi3drvi showed
 *    a Windows 7 WDK banner, raspppoe carried NT4-era Hungarian notation; this is the most extreme case in the project -
 *    not a decade, but two.
 * 3. Fusion-MPT is LSI's Fusion Message Passing Technology, one driver architecture covering every LSI controller by
 *    keeping the hardware and firmware interface consistent. It is a different product line from the MegaRAID drivers
 *    already here: Fusion-MPT is a plain HBA passing disks straight through, while megasas and percsas manage RAID
 *    volumes. Both LSI/Broadcom lines are now covered.
 * 4. Importing only storport makes this the purest miniport in the project - no ksecdd for encryption, no HAL for
 *    timing, no WMI library, because StorPort offers all of it. Minimal dependencies, in the same spirit as applessd's
 *    version-resource-only string table.
 * 5. Four grades of driver longevity are now on record: serial.sys from NT 3.1 (whose hardware standard is older
 *    still), this from NT4, mpi3drvi from the Windows 7 WDK, and megasas35i on a current version line. The pattern is
 *    that storage and serial drivers age slowest because their hardware interfaces are the most stable, while network
 *    and graphics drivers churn with NDIS and WDDM revisions. Where the interface is stable, the code lives long.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The Fusion-MPT queue structures.
 *  - SAS topology discovery.
 *  - Multipath handling.
 *  - Interrupt coalescing.
 *  - The storport version requirement.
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

#define LS_POOL_TAG 0x7361736cu   /* 'lsas' */
#define LS_MAX_TARGETS 8
#define LS_QUEUE_DEPTH 64

/* Observed strings. */
static const WCHAR g_BuildString[] = L"LSI_SAS-1.34.03.83 (NT4)";

/* What a target is. Fusion-MPT is an HBA, so there are no RAID volumes here. */
typedef enum _LS_TARGET_KIND {
    LsTargetSasDisk = 0,
    LsTargetSataDisk,
    LsTargetEnclosure,                  /* an expander or backplane */
    LsTargetExpander
} LS_TARGET_KIND;

typedef struct _LS_TARGET {
    ULONG           TargetId;
    LS_TARGET_KIND  Kind;
    ULONG           PhyIdentifier;      /* SAS phys, not ports */
    ULONG           LinkRateGbps;
    ULONG64         SizeInSectors;
    ULONG           DualPort;           /* 0, 1 or 2 paths */
    BOOLEAN         Online;
} LS_TARGET, *PLS_TARGET;

typedef struct _LS_ADAPTER {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    LS_TARGET       Targets[LS_MAX_TARGETS];
    ULONG           TargetCount;
    ULONG           RequestProducer;
    ULONG           RequestConsumer;
    ULONG           ReplyProducer;
    ULONG           ReplyConsumer;
    ULONG           QueueDepth;
    ULONG           Commands;
    ULONG           Completions;
    ULONG           TopologyDiscoveries;
    BOOLEAN         ExpanderPresent;
    EX_RUNDOWN_REF  Rundown;
} LS_ADAPTER, *PLS_ADAPTER;

static LS_ADAPTER g_Ls;

/* ------------------------------------------------------------------ */
/* Topology                                                          */
/* ------------------------------------------------------------------ */

/*
 * SAS is not a bus in the SCSI sense - it is a set of point-to-point links joined by expanders, so the driver has to
 * DISCOVER the topology rather than scan addresses. A disk behind an expander is reached through a phy that has no
 * direct relationship to its address.
 * GAP: the discovery protocol and the expander SMP traffic.
 */
static NTSTATUS
LsAddTarget(_Inout_ PLS_ADAPTER State, _In_ ULONG TargetId, _In_ LS_TARGET_KIND Kind,
            _In_ ULONG PhyIdentifier, _In_ ULONG LinkRateGbps, _In_ ULONG DualPort)
{
    KIRQL irql;
    PLS_TARGET target;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->TargetCount >= LS_MAX_TARGETS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    target = &State->Targets[State->TargetCount++];
    RtlZeroMemory(target, sizeof(*target));
    target->TargetId = TargetId;
    target->Kind = Kind;
    target->PhyIdentifier = PhyIdentifier;
    target->LinkRateGbps = LinkRateGbps;
    target->DualPort = DualPort;
    target->Online = TRUE;
    if (Kind == LsTargetExpander) {
        State->ExpanderPresent = TRUE;
    }
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_BuildString;
    return STATUS_SUCCESS;
}

static ULONG
LsDiscoverTopology(_Inout_ PLS_ADAPTER State)
{
    ULONG found = 0;
    ULONG i;

    for (i = 0; i < State->TargetCount; i++) {
        if (State->Targets[i].Online) {
            found++;
        }
    }
    State->TopologyDiscoveries++;
    return found;
}

/* ------------------------------------------------------------------ */
/* Queue                                                             */
/* ------------------------------------------------------------------ */

/*
 * Two rings: requests out, replies back. Full means back-pressure; a dropped request would leave the upper layer waiting
 * on a completion that never arrives, which on a boot controller means a hang.
 * GAP: the Fusion-MPT request frame format and the doorbell.
 */
static NTSTATUS
LsQueueCommand(_Inout_ PLS_ADAPTER State, _In_ ULONG TargetId, _In_ ULONG CdbLength)
{
    KIRQL irql;

    if (CdbLength == 0 || CdbLength > 32) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->RequestProducer - State->RequestConsumer >= State->QueueDepth) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    State->RequestProducer++;
    State->Commands++;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)TargetId;
    return STATUS_SUCCESS;
}

static ULONG
LsCompleteReplies(_Inout_ PLS_ADAPTER State)
{
    ULONG completed = 0;

    while (State->ReplyConsumer != State->ReplyProducer) {
        State->ReplyConsumer++;
        State->Completions++;
        completed++;
    }
    return completed;
}

/* ------------------------------------------------------------------ */
/* Multipath                                                         */
/* ------------------------------------------------------------------ */

/*
 * A dual-ported SAS disk has two independent paths, and the driver must not report one of them as a separate device or
 * the volume manager will see the same data twice. The paths are per-device, not per-target.
 */
static NTSTATUS
LsSelectPath(_Inout_ PLS_ADAPTER State, _In_ ULONG TargetId, _In_ ULONG PathIndex,
             _Out_ PULONG PhyIdentifier)
{
    ULONG i;

    for (i = 0; i < State->TargetCount; i++) {
        PLS_TARGET target = &State->Targets[i];

        if (target->TargetId != TargetId || !target->Online) {
            continue;
        }
        if (PathIndex >= target->DualPort) {
            return STATUS_UNSUCCESSFUL;     /* only as many paths as the device has ports */
        }
        *PhyIdentifier = target->PhyIdentifier + PathIndex;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
LsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG phy = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ls, sizeof(g_Ls));
    KeInitializeSpinLock(&g_Ls.Lock);
    ExInitializeRundownProtection(&g_Ls.Rundown);
    g_Ls.QueueDepth = LS_QUEUE_DEPTH;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ls.Self = deviceObject;

    /* A dual-ported SAS disk, a SATA disk behind it, and an expander joining them. */
    (VOID)LsAddTarget(&g_Ls, 0, LsTargetSasDisk, 0, 12, 2);
    (VOID)LsAddTarget(&g_Ls, 1, LsTargetSataDisk, 4, 6, 1);
    (VOID)LsAddTarget(&g_Ls, 2, LsTargetExpander, 8, 12, 0);
    (VOID)LsDiscoverTopology(&g_Ls);

    (VOID)LsQueueCommand(&g_Ls, 0, 10);
    g_Ls.ReplyProducer = 1;
    (VOID)LsCompleteReplies(&g_Ls);
    (VOID)LsSelectPath(&g_Ls, 0, 1, &phy);

    /* The StorPort miniport registration is a GAP: storport.h is not in this header set, so it is recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = LsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = LsPassThrough;
    return STATUS_SUCCESS;
}