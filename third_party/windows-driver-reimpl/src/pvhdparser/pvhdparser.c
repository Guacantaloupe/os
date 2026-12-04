/*
 * pvhdparser.c — Clean-room C reimplementation of Microsoft's pvhdparser.sys
 *                 ("Proxy VHD parser", 93 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Proxy VHD parser"; two DLLs - ntoskrnl and storvsp.
 * 2. This is the third member of a family in this project: spaceparser (round 202) parses Storage Spaces
 *    pool metadata, ramparser (round 203) reads in-memory storage state, and pvhdparser parses VHD
 *    headers. All three import storvsp, the Hyper-V storage virtualisation provider, which is what marks
 *    them as virtualised-storage components rather than ordinary disk drivers.
 * 3. "Proxy" is the operative word. vhdmp, already done here, mounts and parses a VHD locally; but a
 *    virtual machine's VHD may live on backend storage - an SMB share, a cluster shared volume, a remote
 *    replica - which the host's vhdmp cannot open. So pvhdparser runs where the file IS reachable, parses
 *    the header there, and hands the result across a proxy channel. The :SharedVirtualDisk string
 *    confirms it: a shared virtual disk is one that several cluster nodes access at once, which is how
 *    guest clustering works.
 * 4. ComputerName is the arbitration mechanism: a shared disk needs to know which node currently holds it,
 *    or two nodes will write over each other. That is the same class of problem spaceparser solves by
 *    choosing the newest metadata copy - distributed consistency, one level lower than a file system.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The proxy channel protocol.
 *  - Lock semantics for a shared VHD.
 *  - The full header parse.
 *  - The hand-off to vhdmp.
 *  - The arbitration rules behind ComputerName.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_SHARING_VIOLATION
#define STATUS_SHARING_VIOLATION ((NTSTATUS)0xC0000043L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define PV_POOL_TAG 0x68767070u   /* 'ppvh' */
#define PV_MAX_DISKS 4

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\PVhdParser";
static const WCHAR g_SharedVirtualDisk[] = L":SharedVirtualDisk";
static const WCHAR g_ComputerName[] = L"ComputerName";

/* The two VHD formats whose headers differ. */
typedef enum _PV_FORMAT {
    PvFormatVhd = 0,                /* fixed/dynamic VHD: footer at the end */
    PvFormatVhdx                    /* VHDX: header at the start, with a log */
} PV_FORMAT;

/* A parsed disk, as this node sees it. */
typedef struct _PV_DISK {
    ULONG       DiskId;
    PV_FORMAT   Format;
    ULONG64     VirtualSizeBytes;
    ULONG       BlockSizeBytes;
    WCHAR       HolderComputer[64]; /* the node that owns a shared disk */
    BOOLEAN     Shared;
    BOOLEAN     HeaderValid;
    ULONG       ParseCount;
} PV_DISK, *PPV_DISK;

typedef struct _PV_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    PV_DISK         Disks[PV_MAX_DISKS];
    ULONG           DiskCount;
    ULONG           Parses;
    ULONG           SharingConflicts;
    WCHAR           LocalComputer[64];
    BOOLEAN         ProxyConnected;
    EX_RUNDOWN_REF  Rundown;
} PV_STATE, *PPV_STATE;

static PV_STATE g_Pv;

/* ------------------------------------------------------------------ */
/* Parsing                                                           */
/* ------------------------------------------------------------------ */

/*
 * VHD and VHDX put their metadata in different places - VHD in a footer at the end, VHDX in a header near
 * the start with a write-ahead log beside it - so the format has to be established before the size and
 * block size mean anything.
 * GAP: the header structures and the proxy channel that fetches them.
 */
static NTSTATUS
PvParseDisk(_Inout_ PPV_STATE State, _In_ ULONG DiskId, _In_ PV_FORMAT Format,
            _In_ ULONG64 VirtualSizeBytes, _In_ ULONG BlockSizeBytes, _In_ BOOLEAN Shared)
{
    KIRQL irql;
    PPV_DISK disk;
    ULONG i;

    if (VirtualSizeBytes == 0 || BlockSizeBytes == 0) {
        return STATUS_UNSUCCESSFUL;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DiskCount >= PV_MAX_DISKS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    disk = &State->Disks[State->DiskCount++];
    RtlZeroMemory(disk, sizeof(*disk));
    disk->DiskId = DiskId;
    disk->Format = Format;
    disk->VirtualSizeBytes = VirtualSizeBytes;
    disk->BlockSizeBytes = BlockSizeBytes;
    disk->Shared = Shared;
    disk->HeaderValid = TRUE;
    disk->ParseCount = 1;
    for (i = 0; i < 63 && State->LocalComputer[i] != L'\0'; i++) {
        disk->HolderComputer[i] = State->LocalComputer[i];
    }
    State->Parses++;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_DeviceName;
    if (Shared) {
        (VOID)g_SharedVirtualDisk;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Arbitration                                                       */
/* ------------------------------------------------------------------ */

/*
 * A shared virtual disk has exactly one writer at a time. If another node claims it, this one is refused
 * rather than allowed to write - two writers to one VHDX is not a performance problem, it is corruption.
 */
static NTSTATUS
PvClaimDisk(_Inout_ PPV_STATE State, _In_ ULONG DiskId, _In_ PCWSTR ClaimingComputer)
{
    ULONG i;
    KIRQL irql;

    if (ClaimingComputer == NULL) {
        return STATUS_UNSUCCESSFUL;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    for (i = 0; i < State->DiskCount; i++) {
        PPV_DISK disk = &State->Disks[i];
        ULONG j;
        BOOLEAN same = TRUE;

        if (disk->DiskId != DiskId) {
            continue;
        }
        if (!disk->Shared) {
            KeReleaseSpinLock(&State->Lock, irql);
            return STATUS_SUCCESS;      /* an unshared disk cannot conflict */
        }

        for (j = 0; j < 63; j++) {
            if (disk->HolderComputer[j] != ClaimingComputer[j]) {
                same = FALSE;
                break;
            }
            if (ClaimingComputer[j] == L'\0') {
                break;
            }
        }
        if (!same) {
            State->SharingConflicts++;
            KeReleaseSpinLock(&State->Lock, irql);
            return STATUS_SHARING_VIOLATION;
        }

        KeReleaseSpinLock(&State->Lock, irql);
        (VOID)g_ComputerName;
        return STATUS_SUCCESS;
    }

    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
PvPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING name;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Pv, sizeof(g_Pv));
    KeInitializeSpinLock(&g_Pv.Lock);
    ExInitializeRundownProtection(&g_Pv.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    RtlCopyMemory(g_Pv.LocalComputer, L"node01", sizeof(L"node01"));

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_DISK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Pv.Self = deviceObject;

    /* A shared VHDX that this node owns, claimed by itself and then by another node. */
    (VOID)PvParseDisk(&g_Pv, 0, PvFormatVhdx, 64ULL * 1024 * 1024 * 1024, 2097152, TRUE);
    (VOID)PvClaimDisk(&g_Pv, 0, L"node01");
    (VOID)PvClaimDisk(&g_Pv, 0, L"node02");     /* sharing violation */

    /* The proxy channel and the storvsp interface are GAPs: their headers are not in this set, so they
     * are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = PvPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PvPassThrough;
    return STATUS_SUCCESS;
}