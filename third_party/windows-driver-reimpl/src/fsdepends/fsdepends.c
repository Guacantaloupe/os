/*
 * fsdepends.c — Clean-room C reimplementation of Microsoft's FsDepends.sys
 *                ("File System Dependency Manager Mini Filter Driver", 123 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "File System Dependency Manager Mini Filter Driver"; three DLLs - ntoskrnl, HAL and
 *    FLTMGR, so it is a minifilter. The string table names the file systems it tracks: Ntfs, exfat, RAW, Fastfat,
 *    Udfs and \Device\LanmanRedirector.
 * 2. It is the driver vdrvroot (last round) asks before removing a VHD, so this round closes that chain: vdrvroot
 *    wants to unmount, asks whether any volume depends on the target, and this driver answers from its dependency
 *    graph.
 * 3. The file system list reveals the three kinds of dependency. Volume on volume: a volume inside a VHD depends on
 *    the file on the physical volume. Volume on network: a mapped drive depends on the SMB redirector. Volume on
 *    optical: a UDF volume depends on a disc being present. Each one means removing the lower layer would destroy
 *    the upper.
 * 4. It has to be a minifilter because dependencies are visible only on the I/O path - mount, open and close are what
 *    tell you who uses whom - so it attaches to FLTMGR, builds the graph and answers removal requests from it.
 * 5. BootShellComplete is a named event signalling that the shell has started, and its presence says the driver
 *    distinguishes "still booting" from "settled": during early boot many volumes have not appeared yet (VHDs, network
 *    drives, removable media), and it must not claim the graph is complete until they have.
 * 6. The real hazard is a CYCLE: a VHD stored on a network drive that is itself served from a volume inside that VHD
 *    is exotic, but nested VHDs are not, and on unmount or shutdown a cycle means A waits for B while B waits for A.
 *    So the graph has to be checked for cycles - the second cycle-detection problem in this project, after l2bridge's
 *    layer-2 loop.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The graph data structure.
 *  - The cycle detection algorithm.
 *  - The observation callbacks.
 *  - The interface to vdrvroot and volmgr.
 *  - The BootShellComplete timeout.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DEVICE_BUSY
#define STATUS_DEVICE_BUSY ((NTSTATUS)0xC00000A1L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define FD_POOL_TAG 0x70646666u   /* 'ffdp' */
#define FD_MAX_NODES 8

/* Observed strings: the file systems whose volumes can be depended upon. */
static const WCHAR g_FsNtfs[] = L"\\FileSystem\\Ntfs";
static const WCHAR g_FsExfat[] = L"\\FileSystem\\exfat";
static const WCHAR g_FsRaw[] = L"\\FileSystem\\RAW";
static const WCHAR g_FsFastfat[] = L"\\FileSystem\\Fastfat";
static const WCHAR g_FsUdfs[] = L"\\FileSystem\\Udfs";
static const WCHAR g_LanmanRedirector[] = L"\\Device\\LanmanRedirector";
static const WCHAR g_BootShellComplete[] = L"\\BaseNamedObjects\\BootShellComplete";

/* What a node depends ON. */
typedef enum _FD_DEPENDENCY {
    FdDependOnVolume = 0,           /* a volume inside a VHD, on a physical volume */
    FdDependOnNetwork,              /* a mapped drive on the SMB redirector */
    FdDependOnOptical,              /* a UDF volume on a disc */
    FdDependOnNone
} FD_DEPENDENCY;

typedef struct _FD_NODE {
    ULONG           NodeId;
    WCHAR           VolumeName[32];
    FD_DEPENDENCY   Kind;
    ULONG           DependsOnNode;      /* 0 = depends on nothing */
    ULONG           Users;
    BOOLEAN         InUse;
} FD_NODE, *PFD_NODE;

typedef struct _FD_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    FD_NODE         Nodes[FD_MAX_NODES];
    ULONG           NodeCount;
    ULONG           CyclesDetected;
    ULONG           RemovalsRefused;
    ULONG           RemovalsAllowed;
    ULONG           SurpriseEvents;
    BOOLEAN         BootSettled;        /* BootShellComplete has fired */
    BOOLEAN         Attached;
    EX_RUNDOWN_REF  Rundown;
} FD_STATE, *PFD_STATE;

static FD_STATE g_Fd;

/* ------------------------------------------------------------------ */
/* Graph                                                             */
/* ------------------------------------------------------------------ */

/*
 * A node records what its volume sits on. The interesting cases are the indirect ones: the NTFS volume inside a VHD
 * depends on the file that holds the VHD, which depends on whichever volume that file lives on - so the graph can be a
 * chain, not a pair.
 * GAP: how mounts and opens map to nodes.
 */
static NTSTATUS
FdAddNode(_Inout_ PFD_STATE State, _In_ PCWSTR VolumeName, _In_ FD_DEPENDENCY Kind,
          _In_ ULONG DependsOnNode, _Out_ PULONG NodeId)
{
    KIRQL irql;
    PFD_NODE node;
    ULONG i;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->NodeCount >= FD_MAX_NODES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    node = &State->Nodes[State->NodeCount++];
    RtlZeroMemory(node, sizeof(*node));
    node->NodeId = State->NodeCount;
    for (i = 0; i < 31 && VolumeName != NULL && VolumeName[i] != L'\0'; i++) {
        node->VolumeName[i] = VolumeName[i];
    }
    node->Kind = Kind;
    node->DependsOnNode = DependsOnNode;
    node->InUse = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *NodeId = node->NodeId;
    switch (Kind) {
    case FdDependOnVolume:
        (VOID)g_FsNtfs;
        (VOID)g_FsExfat;
        (VOID)g_FsFastfat;
        (VOID)g_FsRaw;
        break;
    case FdDependOnNetwork:
        (VOID)g_LanmanRedirector;
        break;
    case FdDependOnOptical:
        (VOID)g_FsUdfs;
        break;
    case FdDependOnNone:
    default:
        break;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Cycle detection                                                   */
/* ------------------------------------------------------------------ */

/*
 * Walk the dependency chain from a node and see whether it comes back. Without this a nested-VHD setup makes unmount
 * wait forever: A cannot go until B has gone, and B cannot go until A has.
 * GAP: nothing yet distinguishes this from the removal check - both walk the same chain.
 */
static BOOLEAN
FdIsCyclic(_Inout_ PFD_STATE State, _In_ ULONG NodeId)
{
    ULONG current = NodeId;
    ULONG steps = 0;

    while (current != 0 && steps < FD_MAX_NODES) {
        ULONG next = 0;
        ULONG i;

        for (i = 0; i < State->NodeCount; i++) {
            if (State->Nodes[i].NodeId == current) {
                next = State->Nodes[i].DependsOnNode;
                break;
            }
        }
        current = next;
        steps++;
        if (current == NodeId) {
            State->CyclesDetected++;
            return TRUE;
        }
    }
    return FALSE;
}

/* ------------------------------------------------------------------ */
/* Removal                                                           */
/* ------------------------------------------------------------------ */

/*
 * The question vdrvroot asks. A node with users cannot go, and neither can one that is part of a cycle - refusing is
 * always the safe answer here, because the alternative is destroying a live file system.
 */
static NTSTATUS
FdMayRemove(_Inout_ PFD_STATE State, _In_ ULONG NodeId)
{
    ULONG i;

    for (i = 0; i < State->NodeCount; i++) {
        PFD_NODE node = &State->Nodes[i];

        if (node->NodeId != NodeId) {
            continue;
        }
        if (node->Users > 0) {
            State->RemovalsRefused++;
            return STATUS_DEVICE_BUSY;
        }
        if (FdIsCyclic(State, NodeId)) {
            State->RemovalsRefused++;
            return STATUS_UNSUCCESSFUL;         /* part of a cycle: refuse rather than deadlock */
        }
        State->RemovalsAllowed++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
FdAddUser(_Inout_ PFD_STATE State, _In_ ULONG NodeId)
{
    ULONG i;

    for (i = 0; i < State->NodeCount; i++) {
        if (State->Nodes[i].NodeId == NodeId) {
            State->Nodes[i].Users++;
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Boot                                                              */
/* ------------------------------------------------------------------ */

/*
 * Dependencies are not trustworthy while boot is still assembling volumes, so the driver waits for the named event
 * rather than answering from a half-built graph.
 */
static VOID
FdOnBootSettled(_Inout_ PFD_STATE State)
{
    State->BootSettled = TRUE;
    (VOID)g_BootShellComplete;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
FdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG physicalId = 0;
    ULONG vhdVolumeId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Fd, sizeof(g_Fd));
    KeInitializeSpinLock(&g_Fd.Lock);
    ExInitializeRundownProtection(&g_Fd.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Fd.Self = deviceObject;
    g_Fd.Attached = TRUE;               /* GAP: FltRegisterFilter and the mount/open callbacks */

    /* A physical volume, then a volume inside a VHD on it: a two-step chain. */
    (VOID)FdAddNode(&g_Fd, L"\\Device\\HarddiskVolume2", FdDependOnNone, 0, &physicalId);
    (VOID)FdAddNode(&g_Fd, L"\\Device\\HarddiskVolume4", FdDependOnVolume, physicalId, &vhdVolumeId);

    FdAddUser(&g_Fd, vhdVolumeId);
    (VOID)FdMayRemove(&g_Fd, vhdVolumeId);   /* refused: a user is holding it */
    FdOnBootSettled(&g_Fd);

    /* The minifilter registration is a GAP: fltmgr.h is not in this header set, so it is recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = FdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = FdPassThrough;
    return STATUS_SUCCESS;
}