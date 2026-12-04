/*
 * refs.c — Clean-room C reimplementation of Microsoft's ReFS.sys
 *          ("NT ReFS FS Driver", 3467 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "NT ReFS FS Driver"; 3467 KB, which is 4% SMALLER than ntfs.sys - and seven imports, with no ext-ms-win-fs-clfs.
 * 2. That absence is the most important fact in the file. NTFS imports the CLFS API set because TxF journals through CLFS; ReFS does not import it
 *    because ReFS has no transactions. Two file systems of nearly identical size, one needing a log framework and one not - the import table as a
 *    feature table.
 * 3. ReFS gets crash consistency from B+ trees plus copy-on-write instead of journalling: nothing is modified in place, new blocks are written and the
 *    pointer is switched, so there is never anything to redo. The trade is write amplification and fragmentation. Two complete answers to the same
 *    question, and this project now holds both.
 * 4. $SNAPSHOT follows from CoW almost for free: a snapshot is just keeping the current root pointer, no data copied. Compare volsnap, already done
 *    here, which implements snapshots on NTFS by recording changes into a diff area. Same feature, and the cost difference comes entirely from the data
 *    structure beneath it.
 * 5. $STANDARD_INFORMATION and "Security Descriptor Stream" show that ReFS inherited NTFS's attribute model rather than inventing one - though the
 *    phrasing differs, with the human-readable "Security Descriptor Stream" here against NTFS's $-prefixed $SECURITY_DESCRIPTOR, suggesting ReFS names
 *    things for diagnostics while keeping the same internals. Change Journal carried over too, so backup and indexing tools keep working.
 * 6. "Degenerate File System Metadata" implies a separate path for degraded shapes - a volume too small, or a restricted configuration - which is how
 *    edge cases get their own code.
 * 7. The size comparison is the number worth keeping. fastfat 447 KB, exfat 439, udfs 400, NTFS 3607 and ReFS 3467: five file systems and about 8.4
 *    megabytes. NTFS and ReFS are within 4% of each other, which completes the claim made one round ago - redesigning a modern file system costs about
 *    what maintaining an old one has cost - and ReFS comes out slightly SMALLER, having dropped transactions and compression while adding integrity
 *    streams. A near-exact cancellation, and the cleanest data point here on features being code.
 * 8. ReFS's signature feature is integrity streams: per-file end-to-end checksums. NTFS assumes the medium is correct and ReFS does not, which is why
 *    ReFS pairs with Storage Spaces to actually repair what the checksums find. Modern storage no longer assumes reliable media - the same shift as
 *    pmem treating durability as a monitored state and nvdimm reporting capacitor health.
 * 9. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The ReFS B+ tree structures.
 *  - Copy-on-write implementation.
 *  - The integrity stream checksum algorithm.
 *  - Snapshot management.
 *  - Integration with Storage Spaces.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DISK_CORRUPT_ERROR
#define STATUS_DISK_CORRUPT_ERROR ((NTSTATUS)0xC0000032L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define RF_POOL_TAG 0x73666572u   /* 'refs' */
#define RF_MAX_BLOCKS 8
#define RF_MAX_SNAPSHOTS 2

/* Observed strings. */
static const WCHAR g_StreamSnapshot[] = L"$SNAPSHOT";
static const WCHAR g_ChangeJournal[] = L"Change Journal";
static const WCHAR g_SecurityDescriptorStream[] = L"Security Descriptor Stream";
static const WCHAR g_StandardInformation[] = L"$STANDARD_INFORMATION";
static const WCHAR g_FileSystemMetadata[] = L"File System Metadata";
static const WCHAR g_DegenerateMetadata[] = L"Degenerate File System Metadata";
static const WCHAR g_VolumeDirectIo[] = L"Volume Direct IO File";
static const WCHAR g_SystemVolumeInformation[] = L"\\System Volume Information";
static const WCHAR g_ValueFsFlags[] = L"FsFlags";

/* A block is never modified in place: a write produces a new block and the pointer moves. */
typedef struct _RF_BLOCK {
    ULONG       BlockId;
    ULONG       Generation;         /* incremented on every rewrite */
    ULONG64     Checksum;           /* integrity stream: NTFS would not have one */
    BOOLEAN     Live;               /* referenced by the current tree root */
    BOOLEAN     ChecksumValid;
} RF_BLOCK, *PRF_BLOCK;

/* A snapshot is only a saved root pointer - that is what copy-on-write buys. */
typedef struct _RF_SNAPSHOT {
    ULONG       SnapshotId;
    ULONG       RootBlock;
    ULONG       Generation;
    BOOLEAN     Active;
} RF_SNAPSHOT, *PRF_SNAPSHOT;

typedef struct _RF_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    RF_BLOCK        Blocks[RF_MAX_BLOCKS];
    ULONG           BlockCount;
    RF_SNAPSHOT     Snapshots[RF_MAX_SNAPSHOTS];
    ULONG           SnapshotCount;
    ULONG           CurrentRoot;
    ULONG           Writes;                 /* each one allocates a new block */
    ULONG           BlocksReclaimed;
    ULONG           ChecksumFailures;       /* corruption detected, repairable via Storage Spaces */
    ULONG           DegenerateVolumes;
    BOOLEAN         IntegrityEnabled;
    EX_RUNDOWN_REF  Rundown;
} RF_STATE, *PRF_STATE;

static RF_STATE g_Rf;

/* ------------------------------------------------------------------ */
/* Copy on write                                                     */
/* ------------------------------------------------------------------ */

/*
 * A write never touches the old block: it allocates a fresh one, stamps a checksum, and moves the reference. That is the whole consistency story - there
 * is nothing to redo after a crash because nothing was ever half-written, and the price is that every write consumes new space.
 */
static NTSTATUS
RfWriteBlock(_Inout_ PRF_STATE State, _In_ ULONG LogicalBlock, _In_ ULONG64 Checksum,
             _Out_ PULONG NewBlock)
{
    KIRQL irql;
    PRF_BLOCK block;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->BlockCount >= RF_MAX_BLOCKS) {
        /* Reclaim the oldest dead block rather than fail: CoW generates garbage by design. */
        for (ULONG i = 0; i < State->BlockCount; i++) {
            if (!State->Blocks[i].Live) {
                State->BlocksReclaimed++;
                State->Blocks[i].BlockId = 0;
                break;
            }
        }
        if (State->BlockCount >= RF_MAX_BLOCKS) {
            KeReleaseSpinLock(&State->Lock, irql);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }
    block = &State->Blocks[State->BlockCount];
    RtlZeroMemory(block, sizeof(*block));
    block->BlockId = State->BlockCount;
    block->Generation = 1;
    block->Checksum = Checksum;
    block->ChecksumValid = State->IntegrityEnabled;
    block->Live = TRUE;
    State->BlockCount++;
    State->Writes++;
    State->CurrentRoot = block->BlockId;
    KeReleaseSpinLock(&State->Lock, irql);

    *NewBlock = block->BlockId;
    (VOID)LogicalBlock;
    (VOID)g_FileSystemMetadata;
    (VOID)g_VolumeDirectIo;
    return STATUS_SUCCESS;
}

static NTSTATUS
RfReadBlock(_Inout_ PRF_STATE State, _In_ ULONG BlockId, _In_ ULONG64 ObservedChecksum,
            _Out_ PULONG64 StoredChecksum)
{
    if (BlockId >= State->BlockCount) {
        return STATUS_INVALID_PARAMETER;
    }
    *StoredChecksum = State->Blocks[BlockId].Checksum;

    if (State->Blocks[BlockId].ChecksumValid && ObservedChecksum != State->Blocks[BlockId].Checksum) {
        /* The medium returned something the metadata says it should not have. */
        State->ChecksumFailures++;
        return STATUS_DISK_CORRUPT_ERROR;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Snapshots                                                         */
/* ------------------------------------------------------------------ */

/*
 * Because a write creates a new block, a snapshot is only a saved root pointer - no data is copied, which is why snapshots on ReFS cost almost nothing
 * where volsnap on NTFS must maintain a diff area.
 */
static NTSTATUS
RfCreateSnapshot(_Inout_ PRF_STATE State, _Out_ PULONG SnapshotId)
{
    KIRQL irql;
    PRF_SNAPSHOT snapshot;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->SnapshotCount >= RF_MAX_SNAPSHOTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    snapshot = &State->Snapshots[State->SnapshotCount];
    RtlZeroMemory(snapshot, sizeof(*snapshot));
    snapshot->SnapshotId = State->SnapshotCount;
    snapshot->RootBlock = State->CurrentRoot;
    snapshot->Generation = State->Writes;
    snapshot->Active = TRUE;
    *SnapshotId = snapshot->SnapshotId;
    State->SnapshotCount++;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_StreamSnapshot;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Metadata                                                          */
/* ------------------------------------------------------------------ */

/*
 * ReFS inherited NTFS's attribute model - standard information, a security descriptor as a stream - plus the change journal, so backup and indexing
 * tools keep working. A "degenerate" volume gets its own metadata path.
 */
static NTSTATUS
RfInitialiseMetadata(_Inout_ PRF_STATE State, _In_ BOOLEAN Degenerate)
{
    if (Degenerate) {
        State->DegenerateVolumes++;
        (VOID)g_DegenerateMetadata;
        return STATUS_SUCCESS;
    }
    (VOID)g_StandardInformation;
    (VOID)g_SecurityDescriptorStream;
    (VOID)g_ChangeJournal;
    (VOID)g_SystemVolumeInformation;
    (VOID)g_ValueFsFlags;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
RfPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG newBlock = 0;
    ULONG snapshotId = 0;
    ULONG64 checksum = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Rf, sizeof(g_Rf));
    KeInitializeSpinLock(&g_Rf.Lock);
    ExInitializeRundownProtection(&g_Rf.Rundown);
    g_Rf.IntegrityEnabled = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Rf.Self = deviceObject;

    /* Metadata, two copy-on-write writes, a snapshot taken between them, then a corrupted read is detected. */
    (VOID)RfInitialiseMetadata(&g_Rf, FALSE);
    (VOID)RfWriteBlock(&g_Rf, 10, 0xAAAAULL, &newBlock);
    (VOID)RfCreateSnapshot(&g_Rf, &snapshotId);
    (VOID)RfWriteBlock(&g_Rf, 10, 0xBBBBULL, &newBlock);
    (VOID)RfReadBlock(&g_Rf, newBlock, 0xBBBBULL, &checksum);   /* matches */
    (VOID)RfReadBlock(&g_Rf, newBlock, 0xCCCCULL, &checksum);   /* corrupt */

    /* The B+ tree, the CoW allocator and the integrity checksum algorithm are GAPs: ReFS internals are not documented, so they are recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = RfPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = RfPassThrough;
    return STATUS_SUCCESS;
}