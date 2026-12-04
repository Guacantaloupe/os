/*
 * megasas35i.c — Clean-room C reimplementation of Broadcom's megasas35i.sys
 *                  ("MEGASAS RAID Controller Driver for Windows", 99 KB, 7.717.02.00)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "MEGASAS RAID Controller Driver for Windows"; two DLLs - storport and ntoskrnl;
 *    vendor Broadcom Inc, version 7.717.02.00.
 * 2. This is the third of the MegaRAID siblings in this project: percsas3i (6.604, Dell-branded), megasas2i
 *    (6.714) and now megasas35i (7.717.02.00). Three vendor names (Avago and Broadcom being the same company
 *    after the acquisition), three version lines, one pattern - which confirms what mpi3drvi showed in round
 *    230: vendor driver skeletons outlive operating system versions by a decade or more.
 * 3. ScsiMiniPort now appears for the FOURTH time here, after percsas3i, megasas2i and mpi3drvi. Four StorPort
 *    miniports from three product generations of one company is the most concentrated family in this project.
 * 4. The major version jumped from 6 to 7, and a big jump usually accompanies a protocol change: the SAS-3.5
 *    and SAS-4 generation brought 24 Gb/s links, deeper queues and TRI-MODE operation, where one port speaks
 *    SAS, SATA or NVMe. Tri-mode is the important new thing and it is a GAP here, because the string table
 *    does not expose it.
 * 5. The structural observation this file makes concrete: these four StorPort miniports total roughly 400 KB
 *    but share almost the same mechanism - StorPort callbacks, MPI messages, SAS topology. Counted by
 *    MECHANISM they are one or two items; counted by FILE they are four. Round 235 recorded the same thing
 *    from the platform-variant direction; this records it from the product-line direction.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The three tri-mode paths.
 *  - MPI version details.
 *  - Code shared with megasas2i.
 *  - Rebuild and hot-spare state machines.
 *  - The storport interface version.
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

#define MS_POOL_TAG 0x3335736du   /* 'ms53' */
#define MS_MAX_DEVICES 8
#define MS_QUEUE_DEPTH 64

/* Observed string. */
static const WCHAR g_ScsiMiniport[] = L"ScsiMiniPort";

/* Tri-mode: one port speaks three protocols, which is what this generation added. */
typedef enum _MS_PROTOCOL {
    MsProtocolSas = 0,
    MsProtocolSata,
    MsProtocolNvme
} MS_PROTOCOL;

typedef enum _MS_DEVICE_STATE {
    MsStateOnline = 0,
    MsStateRebuilding,
    MsStateFailed,
    MsStateHotSpare
} MS_DEVICE_STATE;

typedef struct _MS_DEVICE {
    ULONG           DeviceId;
    MS_PROTOCOL     Protocol;
    MS_DEVICE_STATE State;
    ULONG           LinkRateGbps;       /* 12 on SAS-3, 24 on SAS-4 */
    ULONG64         SizeInSectors;
    ULONG           RaidLevel;          /* 0 = a plain disk */
} MS_DEVICE, *PMS_DEVICE;

typedef struct _MS_ADAPTER {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    MS_DEVICE       Devices[MS_MAX_DEVICES];
    ULONG           DeviceCount;
    ULONG           QueueProducer;
    ULONG           QueueConsumer;
    ULONG           QueueDepth;
    ULONG           RebuildsStarted;
    ULONG           Commands;
    BOOLEAN         TriModeEnabled;
    EX_RUNDOWN_REF  Rundown;
} MS_ADAPTER, *PMS_ADAPTER;

static MS_ADAPTER g_Ms;

/* ------------------------------------------------------------------ */
/* Devices                                                           */
/* ------------------------------------------------------------------ */

/*
 * Tri-mode is the generation's defining feature: one physical port accepts a SAS drive, a SATA drive or an
 * NVMe drive, so the driver must carry the protocol per device rather than per controller.
 * GAP: how the protocol is actually detected on connect.
 */
static NTSTATUS
MsAddDevice(_Inout_ PMS_ADAPTER State, _In_ ULONG DeviceId, _In_ MS_PROTOCOL Protocol,
            _In_ ULONG LinkRateGbps, _In_ ULONG64 SizeInSectors, _In_ ULONG RaidLevel)
{
    KIRQL irql;
    PMS_DEVICE device;

    if (Protocol > MsProtocolNvme) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DeviceCount >= MS_MAX_DEVICES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    device = &State->Devices[State->DeviceCount++];
    RtlZeroMemory(device, sizeof(*device));
    device->DeviceId = DeviceId;
    device->Protocol = Protocol;
    device->LinkRateGbps = LinkRateGbps;
    device->SizeInSectors = SizeInSectors;
    device->RaidLevel = RaidLevel;
    device->State = MsStateOnline;
    State->TriModeEnabled = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ScsiMiniport;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Queue                                                             */
/* ------------------------------------------------------------------ */

/*
 * The queue is bounded and full means back-pressure, never a silent drop: a dropped command leaves the upper
 * layer waiting for a completion that will never come.
 */
static NTSTATUS
MsQueueCommand(_Inout_ PMS_ADAPTER State, _In_ ULONG DeviceId, _In_ ULONG CdbLength)
{
    KIRQL irql;

    if (CdbLength == 0 || CdbLength > 32) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->QueueProducer - State->QueueConsumer >= State->QueueDepth) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    State->QueueProducer++;
    State->Commands++;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)DeviceId;
    return STATUS_SUCCESS;
}

static ULONG
MsCompleteCommands(_Inout_ PMS_ADAPTER State)
{
    ULONG completed = 0;

    while (State->QueueConsumer != State->QueueProducer) {
        State->QueueConsumer++;
        completed++;
    }
    return completed;
}

/* ------------------------------------------------------------------ */
/* Rebuild                                                           */
/* ------------------------------------------------------------------ */

/*
 * A rebuild is the controller's most demanding background job: it reads every block of a failed member while
 * still serving I/O. A device that fails DURING a rebuild is the case worth handling explicitly, because the
 * volume may already be degraded.
 */
static NTSTATUS
MsStartRebuild(_Inout_ PMS_ADAPTER State, _In_ ULONG DeviceId)
{
    ULONG i;

    for (i = 0; i < State->DeviceCount; i++) {
        PMS_DEVICE device = &State->Devices[i];

        if (device->DeviceId != DeviceId) {
            continue;
        }
        if (device->State != MsStateFailed && device->State != MsStateHotSpare) {
            return STATUS_UNSUCCESSFUL;     /* nothing to rebuild */
        }
        device->State = MsStateRebuilding;
        State->RebuildsStarted++;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
MsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Ms, sizeof(g_Ms));
    KeInitializeSpinLock(&g_Ms.Lock);
    ExInitializeRundownProtection(&g_Ms.Rundown);
    g_Ms.QueueDepth = MS_QUEUE_DEPTH;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ms.Self = deviceObject;

    /* A RAID 5 volume, a SAS disk at 24 Gb/s, a SATA disk and an NVMe drive - all on the same ports. */
    (VOID)MsAddDevice(&g_Ms, 0, MsProtocolSas, 24, 4294967296ULL, 5);
    (VOID)MsAddDevice(&g_Ms, 1, MsProtocolSas, 24, 2147483648ULL, 0);
    (VOID)MsAddDevice(&g_Ms, 2, MsProtocolSata, 6, 1073741824ULL, 0);
    (VOID)MsAddDevice(&g_Ms, 3, MsProtocolNvme, 32, 8589934592ULL, 0);

    (VOID)MsQueueCommand(&g_Ms, 0, 10);
    (VOID)MsCompleteCommands(&g_Ms);
    (VOID)MsStartRebuild(&g_Ms, 1);

    /* The StorPort miniport registration is a GAP: storport.h is not in this header set, so it is recorded
     * rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = MsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = MsPassThrough;
    return STATUS_SUCCESS;
}