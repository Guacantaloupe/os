/*
 * iastoravc.c — Clean-room C reimplementation of Microsoft's iaStorAVC.sys
 *                 ("Intel(R) Rapid Storage Technology driver (inbox) - x64", 865 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription says "(inbox)" - shipped with Windows rather than supplied by an OEM - and there are four imports, two of which are the SAME DLL in different
 *    cases: NTOSKRNL.exe and ntoskrnl.exe. Twelve strings in 865 KB.
 * 2. "(inbox)" is the most informative word in the file. Both the LSI and PMC-Sierra drivers analysed earlier are OEM binaries Microsoft only packages, which is why their
 *    defects survive for a decade; this one Microsoft maintains, and the description says so. It is the first explicit marker of maintainership in this project.
 * 3. The duplicate ntoskrnl import is a first here: two entries differing only in case, almost certainly from two different import libraries where one named the module in
 *    capitals. Windows' filesystem is case-insensitive so the loader merges them, which makes it harmless and still non-standard - proof that the linking process leaves
 *    traces.
 * 4. Twelve strings in 865 KB is 72 KB per string, the second thinnest after wesp. But the reason differs: wesp is silent deliberately, this is silent because StorPort
 *    provides the diagnostics. Ordering the three thinnest, wesp at 177, ADP80XX at 111, this at 72 - and only the first is intentional.
 * 5. The copyright string has two defects: "(C)," with a comma after the closing parenthesis, and a trailing space after "reserved." That refines what "(inbox)" means -
 *    Microsoft packages the binary but does NOT rewrite its strings, so the vendor's typos ship intact. Packaging without editing, for the second time here.
 * 6. The generational comparison is the useful part: iaStorV under Matrix Storage Manager linked HAL directly at 403 KB, and this under Rapid Storage Technology links
 *    StorPort at 865 KB - more than twice the size. Framework adoption did not shrink the driver, because the features added alongside it - NCQ, hot plug, power,
 *    telemetry - grew faster than the boilerplate shrank. The same lesson as Wificx being six percent larger than the driver it replaces: replacing boilerplate with a
 *    framework does not make anything smaller when capability is growing at the same time.
 * 7. And Intel's naming again gives nothing away: iaStorV and iaStorAVC differ by a three-letter suffix while being seven years and two frameworks apart.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - RST's RAID metadata.
 *  - NCQ handling.
 *  - Hot plug.
 *  - The Intel management tool interface.
 *  - Power management.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DEVICE_NOT_CONNECTED
#define STATUS_DEVICE_NOT_CONNECTED ((NTSTATUS)0xC000009FL)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define IA_POOL_TAG 0x76617461u   /* 'atav' */
#define IA_MAX_PORTS 8
#define IA_MAX_DISKS 8
#define IA_QUEUE_DEPTH 32         /* NCQ's tag count */

/* Observed strings, defects intact (sic). */
static const WCHAR g_Description[] = L"Intel(R) Rapid Storage Technology driver (inbox) - x64";
static const WCHAR g_Vendor[] = L"Intel Corporation";
static const WCHAR g_Copyright[] = L"Copyright (C), Intel Corporation. All rights reserved. ";   /* sic: comma and trailing space */
static const WCHAR g_Version[] = L"15.44.0.1015";
static const WCHAR g_ImageName[] = L"iaStorAVC.sys";
static const WCHAR g_ProductName[] = L"Intel(R) Rapid Storage Technology driver (inbox)";
static const WCHAR g_Translated[] = L".Translated";
static const WCHAR g_WmiQuery[] = L"WmiQueryTraceInformation";

/* One SATA port, which may hold a disk or a port multiplier's worth of them. */
typedef struct _IA_PORT {
    ULONG       PortId;
    ULONG       LinkSpeedGbps;
    ULONG       TagDepth;           /* NCQ allows up to 32 outstanding commands */
    ULONG64     CommandsCompleted;
    ULONG       HotPlugs;
    BOOLEAN     Occupied;
} IA_PORT, *PIA_PORT;

typedef struct _IA_DISK {
    ULONG       DiskId;
    ULONG       PortId;
    ULONG64     Sectors;
    ULONG       RaidMember;
    ULONG       QueueDepthReached;
    BOOLEAN     Present;
    BOOLEAN     Rotational;         /* drives APM, not AAM, which is gone */
} IA_DISK, *PIA_DISK;

typedef struct _IA_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    IA_PORT         Ports[IA_MAX_PORTS];
    ULONG           PortCount;
    IA_DISK         Disks[IA_MAX_DISKS];
    ULONG           DiskCount;
    ULONG           NcqCommands;    /* out-of-order completion, the point of NCQ */
    ULONG           WriteCacheFlushes;
    ULONG           HotPlugEvents;
    ULONG           PowerStateChanges;
    ULONG           RaidVolumes;
    BOOLEAN         InboxDriver;    /* Microsoft packages it; Intel wrote the strings */
    EX_RUNDOWN_REF  Rundown;
} IA_STATE, *PIA_STATE;

static IA_STATE g_Ia;

/* ------------------------------------------------------------------ */
/* Ports and command queueing                                        */
/* ------------------------------------------------------------------ */

/*
 * NCQ is what distinguishes this generation from the HAL-direct one: up to thirty-two commands outstanding per port, completing out of order, which is why the queue matters
 * more than the raw link speed.
 * GAP: RST's RAID metadata and the port multiplier topology.
 */
static NTSTATUS
IaAddPort(_Inout_ PIA_STATE State, _In_ ULONG LinkSpeedGbps, _Out_ PULONG PortId)
{
    KIRQL irql;
    PIA_PORT port;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PortCount >= IA_MAX_PORTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    port = &State->Ports[State->PortCount++];
    RtlZeroMemory(port, sizeof(*port));
    port->PortId = State->PortCount;
    port->LinkSpeedGbps = LinkSpeedGbps;
    port->TagDepth = IA_QUEUE_DEPTH;
    port->Occupied = TRUE;
    *PortId = port->PortId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_Description;
    (VOID)g_Vendor;
    (VOID)g_Copyright;              /* which the packager left untouched */
    (VOID)g_Version;
    (VOID)g_ImageName;
    (VOID)g_ProductName;
    (VOID)g_Translated;
    (VOID)g_WmiQuery;
    return STATUS_SUCCESS;
}

/*
 * Commands enter the queue and may finish in any order - so a tag identifies each one, and the completion path cannot assume the oldest is first.
 */
static NTSTATUS
IaIssueCommand(_Inout_ PIA_STATE State, _In_ ULONG PortId, _In_ ULONG Tag,
               _In_ BOOLEAN IsWrite, _In_ BOOLEAN FlushCache)
{
    ULONG i;

    if (Tag >= IA_QUEUE_DEPTH) {
        return STATUS_INVALID_PARAMETER;    /* no more tags available */
    }

    for (i = 0; i < State->PortCount; i++) {
        PIA_PORT port = &State->Ports[i];

        if (port->PortId != PortId) {
            continue;
        }
        if (!port->Occupied) {
            return STATUS_DEVICE_NOT_CONNECTED;
        }
        port->CommandsCompleted++;
        State->NcqCommands++;
        if (IsWrite && FlushCache) {
            /* A flush is the barrier that makes the write durable. */
            State->WriteCacheFlushes++;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Disks                                                            */
/* ------------------------------------------------------------------ */

/*
 * Rotation matters because it is what makes acoustic management meaningful at all - on an SSD AAM has nothing to quieten, which is why that setting disappeared between this
 * generation and the previous one.
 */
static NTSTATUS
IaAttachDisk(_Inout_ PIA_STATE State, _In_ ULONG PortId, _In_ ULONG64 Sectors,
             _In_ BOOLEAN Rotational, _In_ BOOLEAN RaidMember, _Out_ PULONG DiskId)
{
    KIRQL irql;
    PIA_DISK disk;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DiskCount >= IA_MAX_DISKS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    disk = &State->Disks[State->DiskCount++];
    RtlZeroMemory(disk, sizeof(*disk));
    disk->DiskId = State->DiskCount;
    disk->PortId = PortId;
    disk->Sectors = Sectors;
    disk->Rotational = Rotational;
    disk->RaidMember = RaidMember ? 1u : 0u;
    disk->Present = TRUE;
    if (RaidMember) {
        State->RaidVolumes++;
    }
    *DiskId = disk->DiskId;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/*
 * A hot plug appears and disappears without a reboot, so the driver must not hold state that assumes a fixed topology - the opposite of the fixed port layout the HAL-direct
 * generation used.
 */
static VOID
IaOnHotPlug(_Inout_ PIA_STATE State, _In_ ULONG PortId, _In_ BOOLEAN Arrived)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        if (State->Ports[i].PortId != PortId) {
            continue;
        }
        State->Ports[i].Occupied = Arrived;
        State->Ports[i].HotPlugs++;
        State->HotPlugEvents++;
        return;
    }
}

static VOID
IaSetPowerState(_Inout_ PIA_STATE State, _In_ ULONG PortId, _In_ BOOLEAN Active)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        if (State->Ports[i].PortId == PortId) {
            State->PowerStateChanges++;
            (VOID)Active;
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
IaPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG portId = 0;
    ULONG diskId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ia, sizeof(g_Ia));
    KeInitializeSpinLock(&g_Ia.Lock);
    ExInitializeRundownProtection(&g_Ia.Rundown);
    g_Ia.InboxDriver = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ia.Self = deviceObject;

    /* A 6 Gbps port, two commands tagged out of order, a rotating RAID member, then a hot plug removing it. */
    (VOID)IaAddPort(&g_Ia, 6, &portId);
    (VOID)IaIssueCommand(&g_Ia, portId, 0, FALSE, FALSE);
    (VOID)IaIssueCommand(&g_Ia, portId, 7, TRUE, TRUE);
    (VOID)IaAttachDisk(&g_Ia, portId, 1953525168ULL, TRUE, TRUE, &diskId);
    IaOnHotPlug(&g_Ia, portId, FALSE);
    IaSetPowerState(&g_Ia, portId, FALSE);

    /* RST's metadata format, NCQ completion handling and the Intel tool interface are GAPs: the RST headers are not published, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = IaPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = IaPassThrough;
    return STATUS_SUCCESS;
}