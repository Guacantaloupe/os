/*
 * udfs.c — Clean-room C reimplementation of Microsoft's udfs.sys
 *            ("UDF File System Driver", 400 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "UDF File System Driver"; exactly ONE import, ntoskrnl. The string table is the most technical in this project: a family
 *    of :$NAME$ system streams.
 * 2. UDF dates from 1995 and replaced ISO 9660 for optical media: DVD-Video requires it, so do Blu-ray and rewritable discs, and it is the standard
 *    for packet writing. Filenames up to 255 Unicode characters, writable media, terabyte files and real metadata, against ISO 9660's eight-dot-three
 *    and read-only simplicity.
 * 3. The :$NAME$ streams are UDF's metadata expressed through Windows' named-stream model: $INDEX for the directory B-tree, $VAT for the virtual
 *    allocation table, $PART for the virtual partition, $ICBEXTCONTAINER$ for metadata overflow, $BITMAP$, $SPARINGTABLE$, $UNIQUE_ID_MAP$ and
 *    $SECURITY_DESCRIPTOR. The whole metadata model laid out as stream names.
 * 4. $VAT is the key to writability. An optical disc is write-once, so nothing can be updated in place; instead new blocks are appended and the VAT
 *    records that logical block N now lives at physical block M. Updating a file means writing new blocks and appending a VAT entry - random writes
 *    simulated over an append-only medium, and $PART exists because the "partition" is virtual, made of VAT-mapped blocks.
 * 5. $INDEX shows the directory is a B-TREE rather than a list, which matters twice: a disc can hold tens of thousands of entries in one directory where
 *    linear search would be hopeless, and a B-tree is cheap to update incrementally because only the path to the changed node moves. Data structure
 *    chosen for the medium's properties.
 * 6. $SPARINGTABLE$ is defect management: rewritable optical media develop bad blocks and UDF maps them into spare areas - bad-block handling pushed
 *    up to the file system because the medium cannot do it itself.
 * 7. One import is the other observation. fastfat and exfat need six each for the cache manager and security; this needs one, because it is mostly a
 *    read-only optical driver with no journal, no transactions and little security. Requirement counts decide dependency counts, and udfs joins hwpolicy,
 *    pciidex and cdfs in the small set of drivers that do the simplest things.
 * 8. Optical storage here now has four layers: cdrom for the SCSI device, atapi for the transport, cdfs for ISO 9660 and this for UDF - four
 *    specifications across a decade, all of which Windows must carry because the disc's FORMAT decides which driver mounts it. Note that a DVD can be
 *    ISO 9660 or UDF, and the mount attempt is what settles it.
 * 9. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full UDF descriptor chain.
 *  - VAT format.
 *  - B-tree index implementation.
 *  - Write support.
 *  - Version compatibility.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_MEDIA_WRITE_PROTECTED
#define STATUS_MEDIA_WRITE_PROTECTED ((NTSTATUS)0xC00000A2L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define UD_POOL_TAG 0x73666475u   /* 'udfs' */
#define UD_MAX_ENTRIES 8

/* Observed strings: UDF's metadata model as Windows named streams. */
static const WCHAR g_StreamIndex[] = L":$INDEX";
static const WCHAR g_StreamSecurity[] = L":$SECURITY_DESCRIPTOR";
static const WCHAR g_StreamUniqueId[] = L":$UNIQUE_ID_MAP$";
static const WCHAR g_StreamVmcb[] = L":$VMCB$";
static const WCHAR g_StreamBitmap[] = L":$BITMAP$";
static const WCHAR g_StreamSparing[] = L":$SPARINGTABLE$";
static const WCHAR g_StreamIcbExt[] = L":$ICBEXTCONTAINER$";
static const WCHAR g_StreamIcbBitmap[] = L":$ICBBITMAP$";
static const WCHAR g_StreamVat[] = L":$VAT$";
static const WCHAR g_StreamVPart[] = L":$VPART$";
static const WCHAR g_StreamSysStreamDir[] = L":$SYSSTREAMDIR$";
static const WCHAR g_UniqueIdMapName[] = L"_UDF Unique ID Mapping Data#2F9B";

/* Whether this disc can be written, which decides whether the VAT matters. */
typedef enum _UD_MEDIA {
    UdMediaRom = 0,                 /* DVD/BD-ROM: read only */
    UdMediaWriteOnce,               /* DVD-R: append only, VAT essential */
    UdMediaRewritable               /* DVD-RW, BD-RE: sparing table matters */
} UD_MEDIA;

/* A VAT remapping: logical block to physical block, growing with every write. */
typedef struct _UD_VAT_ENTRY {
    ULONG64     LogicalBlock;
    ULONG64     PhysicalBlock;
    ULONG       Generation;         /* a later entry supersedes an earlier one */
    BOOLEAN     Active;
} UD_VAT_ENTRY, *PUD_VAT_ENTRY;

typedef struct _UD_ENTRY {
    WCHAR       Name[32];
    ULONG64     Size;
    ULONG64     IcbLocation;        /* where the information control block lives */
    ULONG       BadBlocksRemapped;
    BOOLEAN     Directory;
} UD_ENTRY, *PUD_ENTRY;

typedef struct _UD_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    UD_MEDIA        Media;
    UD_ENTRY        Entries[UD_MAX_ENTRIES];
    ULONG           EntryCount;
    UD_VAT_ENTRY    Vat[UD_MAX_ENTRIES];
    ULONG           VatCount;
    ULONG64         NextFreeBlock;    /* append-only: nothing is ever rewritten */
    ULONG           StreamsExposed;
    ULONG           VatUpdates;
    ULONG           WriteRefusals;
    ULONG           SparingEvents;
    BOOLEAN         DirectoryIsBTree;
    EX_RUNDOWN_REF  Rundown;
} UD_STATE, *PUD_STATE;

static UD_STATE g_Ud;

/* ------------------------------------------------------------------ */
/* Mount                                                             */
/* ------------------------------------------------------------------ */

/*
 * The format decides the driver, so mounting is an attempt: a DVD may carry ISO 9660 or UDF and whichever recognises it wins. Once mounted, the media
 * type decides what is even possible.
 */
static NTSTATUS
UdMountMedia(_Inout_ PUD_STATE State, _In_ UD_MEDIA Media, _In_ ULONG64 VolumeBlocks)
{
    State->Media = Media;
    State->NextFreeBlock = VolumeBlocks;
    /* UDF directories are B-trees, which is why :$INDEX exists as a stream. */
    State->DirectoryIsBTree = TRUE;

    (VOID)g_StreamIndex;
    (VOID)g_StreamSecurity;
    (VOID)g_StreamUniqueId;
    (VOID)g_StreamVmcb;
    (VOID)g_StreamBitmap;
    (VOID)g_StreamSparing;
    (VOID)g_StreamIcbExt;
    (VOID)g_StreamIcbBitmap;
    (VOID)g_StreamVat;
    (VOID)g_StreamVPart;
    (VOID)g_StreamSysStreamDir;
    (VOID)g_UniqueIdMapName;
    State->StreamsExposed = 11;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* VAT                                                               */
/* ------------------------------------------------------------------ */

/*
 * Nothing on a write-once disc is ever rewritten. A "update" appends the new block and appends a VAT entry saying the logical block now maps there, so
 * the newest generation wins. Random writes over an append-only medium.
 * GAP: the VAT ICB chain and the virtual partition descriptor.
 */
static NTSTATUS
UdWriteBlock(_Inout_ PUD_STATE State, _In_ ULONG64 LogicalBlock)
{
    KIRQL irql;
    PUD_VAT_ENTRY entry;

    if (State->Media == UdMediaRom) {
        State->WriteRefusals++;
        return STATUS_MEDIA_WRITE_PROTECTED;    /* pressed media cannot change, ever */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->VatCount >= UD_MAX_ENTRIES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    /* Supersede any earlier mapping for this logical block. */
    for (ULONG i = 0; i < State->VatCount; i++) {
        if (State->Vat[i].LogicalBlock == LogicalBlock && State->Vat[i].Active) {
            State->Vat[i].Active = FALSE;
        }
    }
    entry = &State->Vat[State->VatCount++];
    RtlZeroMemory(entry, sizeof(*entry));
    entry->LogicalBlock = LogicalBlock;
    entry->PhysicalBlock = State->NextFreeBlock++;   /* always append */
    entry->Generation = State->VatCount;
    entry->Active = TRUE;
    State->VatUpdates++;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

static NTSTATUS
UdResolveBlock(_Inout_ PUD_STATE State, _In_ ULONG64 LogicalBlock, _Out_ PULONG64 PhysicalBlock)
{
    ULONG i;

    for (i = State->VatCount; i > 0; i--) {
        PUD_VAT_ENTRY entry = &State->Vat[i - 1];

        /* Newest generation wins. */
        if (entry->LogicalBlock == LogicalBlock && entry->Active) {
            *PhysicalBlock = entry->PhysicalBlock;
            return STATUS_SUCCESS;
        }
    }
    return STATUS_UNSUCCESSFUL;         /* never written: on a ROM disc this is the normal answer */
}

/* ------------------------------------------------------------------ */
/* Defect management                                                 */
/* ------------------------------------------------------------------ */

/*
 * Rewritable optical media develop bad blocks, and the medium cannot remap them itself - so UDF carries a sparing table and maps them into spare areas.
 */
static NTSTATUS
UdRemapBadBlock(_Inout_ PUD_STATE State, _In_ ULONG64 BadBlock, _Out_ PULONG64 ReplacementBlock)
{
    if (State->Media != UdMediaRewritable) {
        return STATUS_UNSUCCESSFUL;     /* only rewritable media has spare areas */
    }
    State->SparingEvents++;
    *ReplacementBlock = State->NextFreeBlock++;
    (VOID)BadBlock;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entries                                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS
UdAddEntry(_Inout_ PUD_STATE State, _In_ PCWSTR Name, _In_ ULONG64 Size,
           _In_ BOOLEAN Directory, _Out_ PULONG EntryIndex)
{
    KIRQL irql;
    PUD_ENTRY entry;
    ULONG i;

    if (Name == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->EntryCount >= UD_MAX_ENTRIES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    entry = &State->Entries[State->EntryCount];
    RtlZeroMemory(entry, sizeof(*entry));
    for (i = 0; i < 31 && Name[i] != L'\0'; i++) {
        entry->Name[i] = Name[i];
    }
    entry->Size = Size;
    entry->Directory = Directory;
    entry->IcbLocation = State->NextFreeBlock++;
    *EntryIndex = State->EntryCount;
    State->EntryCount++;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
UdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG entryIndex = 0;
    ULONG64 physical = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ud, sizeof(g_Ud));
    KeInitializeSpinLock(&g_Ud.Lock);
    ExInitializeRundownProtection(&g_Ud.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CD_ROM_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ud.Self = deviceObject;

    /* A write-once disc: a block is written, the same logical block written again supersedes it, and a bad block is spared. */
    (VOID)UdMountMedia(&g_Ud, UdMediaWriteOnce, 1000000);
    (VOID)UdAddEntry(&g_Ud, L"VIDEO_TS", 0, TRUE, &entryIndex);
    (VOID)UdWriteBlock(&g_Ud, 100);
    (VOID)UdWriteBlock(&g_Ud, 100);          /* supersedes: the second generation wins */
    (VOID)UdResolveBlock(&g_Ud, 100, &physical);
    (VOID)UdRemapBadBlock(&g_Ud, 500, &physical);   /* refused: write-once has no spare area */

    /* The descriptor chain, the VAT ICB and the B-tree index are GAPs: the UDF specification is not in this header set, so they are recorded rather
     * than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = UdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UdPassThrough;
    return STATUS_SUCCESS;
}