/*
 * vhdparser.c — Clean-room C reimplementation of Microsoft's vhdparser.sys
 *                ("Native VHD parser", 95 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Native VHD parser"; three DLLs - ntoskrnl, WppRecorder and storvsp. Both it
 *    and pvhdparser (last round) import storvsp and both parse VHD headers; the difference is in the name.
 * 2. Native versus Proxy is the distinction: pvhdparser runs where a remote file is reachable and hands
 *    the result across a proxy channel, while this one runs on the machine that can open the file
 *    directly. Along with vhdmp, already done, the three split cleanly - vhdmp MOUNTS, these two PARSE,
 *    one locally and one remotely.
 * 3. FastPause and FastClose are the same two operation names found in ramparser (round 203), which
 *    confirms them as a standard part of the storvsp family's interface: stop an object immediately rather
 *    than draining it, which is what a cluster failover needs. (ramparser also has randomdelay for
 *    spreading I/O across nodes; this driver does not.)
 * 4. IgnoreFlushes is a deliberate trade-off made explicit. A flush forces the cache through to backend
 *    storage and costs hundreds of milliseconds on a cluster or remote path, so this switch lets the
 *    driver skip them - buying throughput and selling crash consistency: a host crash may then lose the
 *    most recent writes. Reasonable in a test environment, dangerous in production.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full VHD header structure.
 *  - The FastPause state machine.
 *  - How IgnoreFlushes is decided.
 *  - The interface to vhdmp.
 *  - How much code it shares with pvhdparser.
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

#define VH_POOL_TAG 0x73706876u   /* 'vhps' */
#define VH_MAX_DISKS 4

/* Observed strings. */
static const WCHAR g_ValueIgnoreFlushes[] = L"IgnoreFlushes";
static const WCHAR g_OpFastPause[] = L"FastPause";
static const WCHAR g_OpFastClose[] = L"FastClose";

typedef enum _VH_FORMAT {
    VhFormatVhd = 0,
    VhFormatVhdx
} VH_FORMAT;

typedef enum _VH_DISK_STATE {
    VhStateOpen = 0,
    VhStatePausedFast,
    VhStateClosedFast
} VH_DISK_STATE;

/* A locally parsed disk. */
typedef struct _VH_DISK {
    ULONG           DiskId;
    VH_FORMAT       Format;
    ULONG64         VirtualSizeBytes;
    ULONG           BlockSizeBytes;
    VH_DISK_STATE   State;
    ULONG           FlushesIgnored;
    ULONG           FlushesHonoured;
    BOOLEAN         HeaderValid;
    BOOLEAN         Native;
} VH_DISK, *PVH_DISK;

typedef struct _VH_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    VH_DISK         Disks[VH_MAX_DISKS];
    ULONG           DiskCount;
    ULONG           Parses;
    ULONG           Pauses;
    ULONG           Closes;
    BOOLEAN         IgnoreFlushes;
    EX_RUNDOWN_REF  Rundown;
} VH_STATE, *PVH_STATE;

static VH_STATE g_Vh;

/* ------------------------------------------------------------------ */
/* Parse                                                             */
/* ------------------------------------------------------------------ */

/*
 * The format must be established before size and block size can be trusted: VHD keeps a footer at the end
 * of the file and VHDX keeps a header near the front with a log beside it, so the same bytes read as one
 * format are meaningless in the other.
 * GAP: the header structures and the footer/header location logic.
 */
static NTSTATUS
VhParseDisk(_Inout_ PVH_STATE State, _In_ ULONG DiskId, _In_ VH_FORMAT Format,
            _In_ ULONG64 VirtualSizeBytes, _In_ ULONG BlockSizeBytes)
{
    KIRQL irql;
    PVH_DISK disk;

    if (VirtualSizeBytes == 0 || BlockSizeBytes == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DiskCount >= VH_MAX_DISKS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    disk = &State->Disks[State->DiskCount++];
    RtlZeroMemory(disk, sizeof(*disk));
    disk->DiskId = DiskId;
    disk->Format = Format;
    disk->VirtualSizeBytes = VirtualSizeBytes;
    disk->BlockSizeBytes = BlockSizeBytes;
    disk->State = VhStateOpen;
    disk->HeaderValid = TRUE;
    disk->Native = TRUE;                /* the file is reachable here */
    State->Parses++;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Flush policy                                                      */
/* ------------------------------------------------------------------ */

/*
 * Ignoring a flush trades crash consistency for throughput. The switch is deliberately explicit because the
 * consequence - losing recent writes if the host dies - is never what someone wants by accident.
 */
static NTSTATUS
VhFlush(_Inout_ PVH_STATE State, _In_ ULONG DiskId)
{
    ULONG i;
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    for (i = 0; i < State->DiskCount; i++) {
        PVH_DISK disk = &State->Disks[i];

        if (disk->DiskId != DiskId) {
            continue;
        }
        if (State->IgnoreFlushes) {
            disk->FlushesIgnored++;
            KeReleaseSpinLock(&State->Lock, irql);
            (VOID)g_ValueIgnoreFlushes;
            return STATUS_SUCCESS;      /* skipped on purpose */
        }
        disk->FlushesHonoured++;
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_SUCCESS;
    }

    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Fast stop                                                         */
/* ------------------------------------------------------------------ */

/*
 * The same two operations ramparser exposes: stop the object where it stands rather than draining it. A
 * cluster failover cannot wait for outstanding I/O to finish, so it needs exactly this.
 */
static NTSTATUS
VhFastPause(_Inout_ PVH_STATE State, _In_ ULONG DiskId)
{
    ULONG i;

    for (i = 0; i < State->DiskCount; i++) {
        if (State->Disks[i].DiskId != DiskId) {
            continue;
        }
        State->Disks[i].State = VhStatePausedFast;
        State->Pauses++;
        (VOID)g_OpFastPause;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

static NTSTATUS
VhFastClose(_Inout_ PVH_STATE State, _In_ ULONG DiskId)
{
    ULONG i;

    for (i = 0; i < State->DiskCount; i++) {
        if (State->Disks[i].DiskId != DiskId) {
            continue;
        }
        State->Disks[i].State = VhStateClosedFast;
        State->Disks[i].HeaderValid = FALSE;
        State->Closes++;
        (VOID)g_OpFastClose;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
VhPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Vh, sizeof(g_Vh));
    KeInitializeSpinLock(&g_Vh.Lock);
    ExInitializeRundownProtection(&g_Vh.Rundown);
    g_Vh.IgnoreFlushes = FALSE;         /* the safe default: honour flushes */

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Vh.Self = deviceObject;

    /* A local VHDX, a flush that is honoured, then a pause. */
    (VOID)VhParseDisk(&g_Vh, 0, VhFormatVhdx, 32ULL * 1024 * 1024 * 1024, 2097152);
    (VOID)VhFlush(&g_Vh, 0);
    (VOID)VhFastPause(&g_Vh, 0);
    (VOID)VhFastClose(&g_Vh, 0);

    /* The storvsp interface and the hand-off to vhdmp are GAPs: their headers are not in this set, so they
     * are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = VhPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VhPassThrough;
    return STATUS_SUCCESS;
}