/*
 * volsnap.c — Clean-room C reimplementation of Microsoft's volsnap.sys
 *              ("Volume Shadow Copy driver" 10.0.26100.8875)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Volume Shadow Copy driver"; INF volsnap.inf, class
 *    VolumeSnapshot. Exactly ONE imported DLL: ntoskrnl, with 248 functions. The
 *    image is smaller than it looks - .text is 65838 bytes and the bulk of the
 *    code sits in the paginated PAGELK section (0x42876), because snapshot work
 *    runs at PASSIVE_LEVEL.
 * 2. Mechanism:
 *      the AVL generic table set - the snapshot index, keyed by SnapshotGuid.
 *      ZwCreateSection / ZwMapViewOfSection / ZwUnmapViewOfSection plus
 *          MmProbeAndLockPages and IoBuildPartialMdl - the diff area is a file
 *          mapped into the kernel, and only the touched page is mapped (partial
 *          MDL), which is what makes copy-on-write cheap.
 *      the bitmap set (RtlSetBit / RtlClearBit / RtlFindNextForwardRunClear /
 *          RtlNumberOfSetBits) - which blocks have already been copied to the
 *          diff area.
 *      the manual descriptor set with SeAccessCheck - snapshot volumes get their
 *          own ACL.
 *      cache-aware rundown protection - the same fast rundown the rest of the
 *          storage stack uses.
 *      RtlCreateSystemVolumeInformationFolder - the metadata lives on the volume
 *          it protects.
 *    Strings: SnapshotGuid, TargetVolumeGuid, DiffVolumeName, DiffAreaCount,
 *    CommitTime, CountVisible, and three that explain the best-known behaviour:
 *    AddToReserveReason, SnapshotsDeletedOnDiskFull and PersistentDeleteReason.
 *    When the diff area fills up, volsnap deletes the oldest snapshots and
 *    records why - that is the mechanism users notice when old shadow copies
 *    disappear.
 * 3. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The diff area file format and the bitmap layout.
 *  - When copy-on-write is triggered and how writes are batched.
 *  - The reserve threshold computation behind AddToReserveReason.
 *  - The deletion policy (oldest first? persistent markers?).
 *  - The snapshot volume IOCTL set (the VSS user-mode interface).
 *  - The AVL key composition.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
NTKERNELAPI NTSTATUS NTAPI RtlCreateSystemVolumeInformationFolder(_In_ PCUNICODE_STRING VolumeRootPath);
NTKERNELAPI ULONG NTAPI FsRtlGetVirtualDiskNestingLevel(_In_ PDEVICE_OBJECT DeviceObject,
                                                        _Out_ PULONG NestingLevel);

#define VS_POOL_TAG 0x6e737356u   /* 'Vssn' */
#define VS_MAX_SNAPSHOTS 32
#define VS_MAX_BLOCKS 4096

/* Observed strings. */
static const WCHAR g_ValueSnapshotGuid[] = L"SnapshotGuid";
static const WCHAR g_ValueTargetVolume[] = L"TargetVolumeGuid";
static const WCHAR g_ValueDiffVolume[] = L"DiffVolumeName";
static const WCHAR g_ValueDiffAreaCount[] = L"DiffAreaCount";
static const WCHAR g_ValueCommitTime[] = L"CommitTime";
static const WCHAR g_ProviderName[] = L"Microsoft-Windows-VolumeSnapshot-Driver";

/* Why a chunk was added to the reserve, and why a snapshot was deleted. */
typedef enum _VS_RESERVE_REASON {
    VsReserveNone = 0,
    VsReserveForce,             /* AddToReserveReason */
    VsReserveLowSpace,
    VsReserveUserRequest
} VS_RESERVE_REASON;

typedef enum _VS_DELETE_REASON {
    VsDeleteNone = 0,
    VsDeleteDiskFull,           /* SnapshotsDeletedOnDiskFull */
    VsDeletePersistent,         /* PersistentDeleteReason */
    VsDeleteAged
} VS_DELETE_REASON;

typedef struct _VS_SNAPSHOT {
    GUID            SnapshotGuid;
    GUID            TargetVolumeGuid;
    ULONG           SnapshotId;
    LARGE_INTEGER   CommitTime;
    BOOLEAN         Visible;            /* CountVisible */
    BOOLEAN         Persistent;
    BOOLEAN         Deleted;
    VS_DELETE_REASON DeleteReason;
    LIST_ENTRY      Link;               /* the AVL index in the original */
} VS_SNAPSHOT, *PVS_SNAPSHOT;

typedef struct _VS_VOLUME {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    LIST_ENTRY      Snapshots;
    ULONG           SnapshotCount;
    ULONG           DiffAreaCount;
    RTL_BITMAP      BlockBitmap;        /* which blocks are copied out */
    PULONG          BlockBits;
    ULONG           BlockCount;
    PVOID           Rundown;            /* cache-aware */
    PVOID           Section;            /* ZwCreateSection */
    PVOID           ViewBase;           /* ZwMapViewOfSection */
    ULONGLONG       ReserveBytes;
} VS_VOLUME, *PVS_VOLUME;

static VS_VOLUME g_Vs;

/* ------------------------------------------------------------------ */
/* Diff-area bitmap                                                  */
/* ------------------------------------------------------------------ */

/*
 * One bit per block: set means the block has been copied into the diff area, so
 * a later write can go straight through. RtlFindNextForwardRunClear is what the
 * original uses to find the next block that still needs copying.
 * GAP: the block size and the diff area file layout.
 */
static BOOLEAN
VsBlockNeedsCopy(_In_ VS_VOLUME *Volume, _Out_ PULONG BlockIndex)
{
    ULONG index;

    index = RtlFindNextForwardRunClear(&Volume->BlockBitmap, 0, BlockIndex);
    if (index == 0) {
        return FALSE;               /* nothing clear: everything is copied */
    }
    return TRUE;
}

static VOID
VsMarkBlockCopied(_In_ VS_VOLUME *Volume, _In_ ULONG BlockIndex)
{
    KIRQL irql;

    if (BlockIndex >= Volume->BlockCount) {
        return;
    }
    KeAcquireSpinLock(&Volume->Lock, &irql);
    RtlSetBit(&Volume->BlockBitmap, BlockIndex);
    KeReleaseSpinLock(&Volume->Lock, irql);
}

/* ------------------------------------------------------------------ */
/* Reserve / deletion policy                                         */
/* ------------------------------------------------------------------ */

/*
 * This is the behaviour users notice: when the diff area reaches its limit the
 * OLDEST snapshots are deleted and the reason is recorded. AddToReserveReason
 * answers "why did this chunk enter the reserve".
 * GAP: the threshold computation and the exact ordering.
 */
static VS_RESERVE_REASON
VsShouldExtendReserve(_In_ VS_VOLUME *Volume, _In_ ULONGLONG BytesNeeded)
{
    if (Volume->ReserveBytes == 0) {
        return VsReserveLowSpace;
    }
    if (BytesNeeded > Volume->ReserveBytes) {
        return VsReserveForce;
    }
    return VsReserveNone;
}

static VOID
VsDeleteOldestSnapshot(_In_ VS_VOLUME *Volume, _In_ VS_DELETE_REASON Reason)
{
    KIRQL irql;
    PLIST_ENTRY entry;
    PVS_SNAPSHOT oldest = NULL;

    KeAcquireSpinLock(&Volume->Lock, &irql);

    /* The list is kept oldest-first, so the head is the victim. */
    for (entry = Volume->Snapshots.Flink; entry != &Volume->Snapshots;
         entry = entry->Flink) {
        PVS_SNAPSHOT candidate = CONTAINING_RECORD(entry, VS_SNAPSHOT, Link);

        if (!candidate->Persistent) {
            oldest = candidate;
            break;
        }
    }
    if (oldest != NULL) {
        oldest->Deleted = TRUE;
        oldest->DeleteReason = Reason;
        oldest->Visible = FALSE;
        RemoveEntryList(&oldest->Link);
        if (Volume->SnapshotCount > 0) {
            Volume->SnapshotCount--;
        }
    }
    KeReleaseSpinLock(&Volume->Lock, irql);

    (VOID)g_ValueSnapshotGuid;
    (VOID)g_ValueTargetVolume;
    (VOID)g_ValueDiffVolume;
    (VOID)g_ValueDiffAreaCount;
    (VOID)g_ValueCommitTime;
    (VOID)g_ProviderName;
}

/* ------------------------------------------------------------------ */
/* Snapshot index                                                    */
/* ------------------------------------------------------------------ */

/*
 * GAP: the AVL key is the snapshot GUID, but the comparison and the full-table
 * variant used by the original are not recovered.
 */
static NTSTATUS
VsInsertSnapshot(_Inout_ VS_VOLUME *Volume, _In_ const VS_SNAPSHOT *Template)
{
    PVS_SNAPSHOT entry;
    KIRQL irql;

    entry = (PVS_SNAPSHOT)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*entry), VS_POOL_TAG);
    if (entry == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    *entry = *Template;

    KeAcquireSpinLock(&Volume->Lock, &irql);
    if (Volume->SnapshotCount >= VS_MAX_SNAPSHOTS) {
        KeReleaseSpinLock(&Volume->Lock, irql);
        ExFreePoolWithTag(entry, VS_POOL_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    InsertTailList(&Volume->Snapshots, &entry->Link);
    Volume->SnapshotCount++;
    KeReleaseSpinLock(&Volume->Lock, irql);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch / entry                                                  */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
VsDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the VSS IOCTL set. */
    Irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS NTAPI
VsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    VS_SNAPSHOT template;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Vs, sizeof(g_Vs));
    KeInitializeSpinLock(&g_Vs.Lock);
    InitializeListHead(&g_Vs.Snapshots);

    g_Vs.BlockBits = (PULONG)ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                             VS_MAX_BLOCKS / 8, VS_POOL_TAG);
    if (g_Vs.BlockBits == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(g_Vs.BlockBits, VS_MAX_BLOCKS / 8);
    RtlInitializeBitMap(&g_Vs.BlockBitmap, g_Vs.BlockBits, VS_MAX_BLOCKS);
    RtlClearAllBits(&g_Vs.BlockBitmap);
    g_Vs.BlockCount = VS_MAX_BLOCKS;

    /* One visible snapshot to exercise the index. */
    RtlZeroMemory(&template, sizeof(template));
    template.SnapshotId = 1;
    template.Visible = TRUE;
    status = VsInsertSnapshot(&g_Vs, &template);

    (VOID)VsBlockNeedsCopy;
    (VOID)VsMarkBlockCopied;
    (VOID)VsShouldExtendReserve;
    (VOID)VsDeleteOldestSnapshot;
    (VOID)ZwCreateSection;
    (VOID)ZwMapViewOfSection;
    (VOID)IoBuildPartialMdl;
    (VOID)RtlCreateSystemVolumeInformationFolder;
    (VOID)FsRtlGetVirtualDiskNestingLevel;
    (VOID)PoRegisterPowerSettingCallback;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = VsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = VsDeviceControl;
    return status;
}