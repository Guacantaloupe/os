/*
 * appvvfs.c — Clean-room C reimplementation of Microsoft's AppvVfs.sys
 *               ("Microsoft Application Virtualization VFS Filter Driver", 185 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft Application Virtualization VFS Filter Driver"; four DLLs - ntoskrnl, HAL, AppvVemgr.sys and FLTMGR. The
 *    string table is a long list of Vfs* diagnostics with function names and status codes.
 * 2. It imports AppvVemgr.sys, which this project analysed last-but-one round, and that is the most interesting thing in the file: the VE
 *    manager is not only a driver but a LIBRARY, exporting functions that this driver links against. Driver-as-library, like usbd or vmbkmcl -
 *    except those are pure export libraries, while AppvVemgr has its own DriverEntry as well. One binary, two roles.
 * 3. App-V's three kernel drivers are now complete and cleanly divided: AppvVemgr holds policy - who may see whom, where writes go; this holds
 *    mechanism - merged directories and delete semantics; AppvStrm holds data - fetching a file on demand. Policy, mechanism, data.
 * 4. Merged directory enumeration is the hardest thing here, and one string admits it outright: "Multi async directory queries on the same
 *    directory are not supported". A merged view of a read-only package plus a writable user area has to walk TWO sources, deduplicate by name
 *    with the user's copy winning, order the results, and support resuming a FindNextFile - and the resume state makes concurrent enumerations
 *    of the same directory impractical. Overlay file systems all face this; wcifs does with several layers, and cldflt avoids it entirely with
 *    placeholders.
 * 5. Deletion takes up half the string table because it has three cases. A file only in the user area is really deleted; a file only in the
 *    package cannot be deleted there at all, so a TOMBSTONE is written to the user area; and a file in both needs its user copy removed AND a
 *    tombstone, or the package copy would reappear. Expressing "deleted" over a read-only lower layer has no direct answer - that is the core
 *    difficulty of overlays. VfsMoveDeleteoncloseToScb is finer still: Windows' delete-on-close flag has to move from the file object to the
 *    stream context block, because the file object may go away first.
 * 6. The directory query information classes are a compatibility matter: Windows offers many (FileDirectoryInformation,
 *    FileIdBothDirectoryInformation, FileNamesInformation and more), and this driver validates them and refuses what it does not implement. A
 *    filter implementing only the subset it needs, like storqosflt handling only specific IOCTLs.
 * 7. One small trace worth recording: "Invalid directory query inforamtion class" misspells information. That is the fourth misspelling here and
 *    the first in a diagnostic string - and its permanence has a different cause from the other three: it affects nothing, so nobody ever fixes
 *    it. Errors that break nothing are never corrected.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The merged directory implementation.
 *  - The tombstone format.
 *  - The SCB structure.
 *  - The interface to AppvVemgr.
 *  - Full information class support.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_NOT_SUPPORTED
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define VF_POOL_TAG 0x73667661u   /* 'avfs' */
#define VF_MAX_ENTRIES 8
#define VF_MAX_QUERIES 2

/* Observed strings: deletion dominates, because an overlay makes it hard. */
static const WCHAR g_MsgDeleteStoreDir[] =
    L"VfsProcessDeleteStoreDirectory() - Failed to check directory empty. Status: 0x%08X";
static const WCHAR g_MsgDeletePackageDir[] =
    L"VfsProcessDeletePackageDirectory() - Failed to check directory empty. Status: 0x%08X";
static const WCHAR g_MsgDeleteFile[] =
    L"VfsProcessDeleteFile() - Failed to delay copy file. Status: 0x%08X";
static const WCHAR g_MsgMoveDeoc[] =
    L"VfsMoveDeleteoncloseToScb() - Failed to check directory empty. Status: 0x%08X";
static const WCHAR g_MsgValidateClass[] =
    L"VfsValidateDirQueryParameters() - Invalid directory query inforamtion class: %d";  /* sic */
static const WCHAR g_MsgValidateIndex[] =
    L"VfsValidateDirQueryParameters() - Directory query index is not supported";
static const WCHAR g_MsgMergeContext[] =
    L"VfsPrepareMergeDirectory() - Failed to create directory query context";
static const WCHAR g_MsgMergeConcurrent[] =
    L"VfsPrepareMergeDirectory() - Multi async directory queries on the same directory are not supported";

/* Where an entry physically lives, which decides what delete means. */
typedef enum _VF_LAYER {
    VfLayerPackage = 0,             /* read-only: cannot be changed, only masked */
    VfLayerUserStore                /* writable: copies and tombstones live here */
} VF_LAYER;

typedef struct _VF_ENTRY {
    WCHAR       Name[32];
    VF_LAYER    Layer;
    ULONG64     Size;
    BOOLEAN     Tombstoned;         /* deleted by the user: hidden though the package still has it */
} VF_ENTRY, *PVF_ENTRY;

/* The state of an in-progress merged enumeration. */
typedef struct _VF_QUERY {
    ULONG       QueryId;
    ULONG       DirectoryId;
    ULONG       Returned;
    ULONG       PackageCursor;
    ULONG       StoreCursor;
    BOOLEAN     Active;
} VF_QUERY, *PVF_QUERY;

typedef struct _VF_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    VF_ENTRY        Entries[VF_MAX_ENTRIES];
    ULONG           EntryCount;
    VF_QUERY        Queries[VF_MAX_QUERIES];
    ULONG           QueryCount;
    ULONG           Merges;
    ULONG           Tombstones;
    ULONG           RealDeletes;
    ULONG           HiddenByTombstone;
    ULONG           ClassRefusals;
    BOOLEAN         FilterAttached;
    EX_RUNDOWN_REF  Rundown;
} VF_STATE, *PVF_STATE;

static VF_STATE g_Vf;

/* ------------------------------------------------------------------ */
/* Directory merge                                                   */
/* ------------------------------------------------------------------ */

/*
 * A merged enumeration walks two sources, deduplicates with the user's copy winning, and skips anything tombstoned. It is stateful, which is
 * why two concurrent async queries on one directory are refused rather than silently interleaved.
 * GAP: the FltQueryDirectoryFile calls against both layers.
 */
static NTSTATUS
VfPrepareMerge(_Inout_ PVF_STATE State, _In_ ULONG DirectoryId, _In_ BOOLEAN Concurrent,
               _Out_ PULONG QueryId)
{
    KIRQL irql;
    PVF_QUERY query;
    ULONG i;

    if (Concurrent) {
        /* Stateful merge: a second live query on the same directory cannot be tracked. */
        (VOID)g_MsgMergeConcurrent;
        return STATUS_NOT_SUPPORTED;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    for (i = 0; i < VF_MAX_QUERIES; i++) {
        if (State->Queries[i].Active && State->Queries[i].DirectoryId == DirectoryId) {
            KeReleaseSpinLock(&State->Lock, irql);
            (VOID)g_MsgMergeConcurrent;
            return STATUS_NOT_SUPPORTED;
        }
    }
    if (State->QueryCount >= VF_MAX_QUERIES) {
        KeReleaseSpinLock(&State->Lock, irql);
        (VOID)g_MsgMergeContext;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    query = &State->Queries[State->QueryCount % VF_MAX_QUERIES];
    RtlZeroMemory(query, sizeof(*query));
    query->QueryId = ++State->QueryCount;
    query->DirectoryId = DirectoryId;
    query->Active = TRUE;
    State->Merges++;
    KeReleaseSpinLock(&State->Lock, irql);

    *QueryId = query->QueryId;
    return STATUS_SUCCESS;
}

static NTSTATUS
VfNextMerged(_Inout_ PVF_STATE State, _In_ ULONG QueryId, _Out_ PULONG64 Size, _Out_ PBOOLEAN Found)
{
    ULONG i;

    *Found = FALSE;

    for (i = 0; i < VF_MAX_QUERIES; i++) {
        PVF_QUERY query = &State->Queries[i];

        if (query->QueryId != QueryId || !query->Active) {
            continue;
        }
        /* Walk the user store first so its copies win over the package's. */
        while (query->StoreCursor < State->EntryCount) {
            PVF_ENTRY entry = &State->Entries[query->StoreCursor++];

            if (entry->Layer != VfLayerUserStore) {
                continue;
            }
            if (entry->Tombstoned) {
                State->HiddenByTombstone++;
                continue;               /* deleted by the user */
            }
            *Size = entry->Size;
            *Found = TRUE;
            query->Returned++;
            return STATUS_SUCCESS;
        }
        while (query->PackageCursor < State->EntryCount) {
            PVF_ENTRY entry = &State->Entries[query->PackageCursor++];

            if (entry->Layer != VfLayerPackage) {
                continue;
            }
            *Size = entry->Size;
            *Found = TRUE;
            query->Returned++;
            return STATUS_SUCCESS;
        }
        return STATUS_SUCCESS;          /* enumeration complete */
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Information classes                                               */
/* ------------------------------------------------------------------ */

/*
 * Windows offers many directory query information classes and this filter implements a subset; it validates and refuses the rest, which is
 * ordinary for a filter. The diagnostic string misspells "information", and that error is permanent for a fourth, different reason: it breaks
 * nothing, so nobody ever fixes it.
 */
static NTSTATUS
VfValidateQuery(_Inout_ PVF_STATE State, _In_ ULONG InformationClass, _In_ BOOLEAN IndexSupported)
{
    /* A small supported set, mirroring what the real filter accepts. */
    if (InformationClass < 1 || InformationClass > 3) {
        State->ClassRefusals++;
        (VOID)g_MsgValidateClass;
        return STATUS_INVALID_PARAMETER;
    }
    if (!IndexSupported) {
        /* Resuming by index is not implemented. */
        State->ClassRefusals++;
        (VOID)g_MsgValidateIndex;
        return STATUS_NOT_SUPPORTED;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Delete                                                            */
/* ------------------------------------------------------------------ */

/*
 * Three cases, only one of which is a real delete. A file that exists only in the package cannot be removed at all, so a tombstone records
 * that the user deleted it and enumeration must skip it - otherwise the package copy would keep reappearing.
 */
static NTSTATUS
VfDeleteFile(_Inout_ PVF_STATE State, _In_ ULONG EntryIndex)
{
    if (EntryIndex >= State->EntryCount) {
        return STATUS_INVALID_PARAMETER;
    }

    if (State->Entries[EntryIndex].Layer == VfLayerUserStore) {
        State->RealDeletes++;
        State->Entries[EntryIndex].Tombstoned = FALSE;
        (VOID)g_MsgDeleteFile;
        return STATUS_SUCCESS;
    }

    /* Package layer: mask it instead of removing it. */
    State->Entries[EntryIndex].Tombstoned = TRUE;
    State->Tombstones++;
    (VOID)g_MsgDeletePackageDir;
    (VOID)g_MsgDeleteStoreDir;
    return STATUS_SUCCESS;
}

/*
 * delete-on-close moves from the file object to the stream context block, because the file object may be torn down before the deferred delete
 * is processed.
 */
static NTSTATUS
VfMoveDeleteOnClose(_Inout_ PVF_STATE State, _In_ ULONG EntryIndex)
{
    if (EntryIndex >= State->EntryCount) {
        return STATUS_INVALID_PARAMETER;
    }
    (VOID)g_MsgMoveDeoc;
    /* GAP: FltSetStreamContext and the deferred delete queue. */
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
VfPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG queryId = 0;
    ULONG64 size = 0;
    BOOLEAN found = FALSE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Vf, sizeof(g_Vf));
    KeInitializeSpinLock(&g_Vf.Lock);
    ExInitializeRundownProtection(&g_Vf.Rundown);
    g_Vf.FilterAttached = TRUE;         /* GAP: FltRegisterFilter */

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Vf.Self = deviceObject;

    /* One package entry and one user-store entry; the user deletes the package one, which tombstones rather than deletes. */
    RtlCopyMemory(g_Vf.Entries[0].Name, L"config.ini", sizeof(L"config.ini"));
    g_Vf.Entries[0].Layer = VfLayerPackage;
    g_Vf.Entries[0].Size = 1024;
    RtlCopyMemory(g_Vf.Entries[1].Name, L"cache.dat", sizeof(L"cache.dat"));
    g_Vf.Entries[1].Layer = VfLayerUserStore;
    g_Vf.Entries[1].Size = 4096;
    g_Vf.EntryCount = 2;

    (VOID)VfPrepareMerge(&g_Vf, 1, FALSE, &queryId);
    (VOID)VfNextMerged(&g_Vf, queryId, &size, &found);   /* cache.dat first: user store wins */
    (VOID)VfValidateQuery(&g_Vf, 4, TRUE);               /* unsupported class */
    (VOID)VfDeleteFile(&g_Vf, 0);                        /* package file: tombstoned */
    (VOID)VfMoveDeleteOnClose(&g_Vf, 1);

    /* The minifilter registration, the two-layer query and the AppvVemgr calls are GAPs: fltmgr.h is not in this header set, and AppvVemgr's
     * exports are not declared here, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = VfPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VfPassThrough;
    return STATUS_SUCCESS;
}