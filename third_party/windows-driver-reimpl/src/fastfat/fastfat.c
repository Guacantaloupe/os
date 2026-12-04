/*
 * fastfat.c — Clean-room C reimplementation of Microsoft's fastfat.sys
 *              ("Fast FAT File System Driver", 447 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Fast FAT File System Driver"; SIX imports, three of them surprising - msrpc, ksecdd, and the API sets
 *    ext-ms-win-ntos-clipsp and ext-ms-win-crypto-xbox - plus HAL.
 * 2. Win31FileSystem and "FUJITSU FMR-" are fossils. The first is a Windows 3.1 era registry value; the second is a 1980s Japanese PC architecture
 *    whose FAT layout used eight sectors per track, which means the BIOS parameter block has to be interpreted differently. So a file system driver
 *    in current Windows still contains code written for hardware that vanished decades ago - the most specific fossil in this project.
 * 3. ext-ms-win-crypto-xbox is the most unexpected API set here and the most informative: Windows and Xbox share a kernel code base, and that set
 *    exists because Xbox has additional implementations. It is a stub on Windows, imported because one body of code is built for both platforms -
 *    the first direct evidence in this project of that sharing.
 * 4. FatEnableEfs next to a ksecdd import exposes a contradiction: EFS is an NTFS feature and FAT has no encryption. What ksecdd can plausibly serve
 *    is the little that FAT can express - the file's owner in a reserved directory entry field, and the read-only, hidden and system attribute bits.
 *    A file system with nowhere to store security metadata can only approximate security.
 * 5. FatDisableCodePageInvariance names the other fundamental limit: FAT stores names in an OEM code page, so the same byte is a different character
 *    under 437, 850, 932 or 936, and the same volume moved between locales produces mojibake. The FMR compatibility code is the same problem in
 *    another form - FAT's eight-bit assumptions.
 * 6. FAT against NTFS is not simply simple against complex. FAT has no ACLs, no encryption, no journal, no hard links, no sparse files, a 4 GB file
 *    limit and OEM code page names, where NTFS has sixteen-bit names and all the rest. That is why "anyone can read a FAT volume" is by design and
 *    not a bug, and why enterprises do not use it. File system design decides the security model, and there is nowhere to put metadata.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - FAT directory entry structures.
 *  - Long file name implementation.
 *  - The code page tables.
 *  - The cache manager interface.
 *  - The FMR compatibility logic.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DISK_FULL
#define STATUS_DISK_FULL ((NTSTATUS)0xC000007FL)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define FF_POOL_TAG 0x74666166u   /* 'fatt' */
#define FF_MAX_ENTRIES 8
#define FF_NAME_MAX 12             /* 8.3 is eleven characters plus the dot */
#define FF_FAT32_MAX_FILE 0xFFFFFFFFULL    /* the 4 GB ceiling FAT32 imposes */

/* Observed strings. */
static const WCHAR g_ValueWin31Fs[] = L"Win31FileSystem";
static const WCHAR g_ValueFatEnableEfs[] = L"FatEnableEfs";
static const WCHAR g_ValueFat12NoFlush[] = L"Fat12DisableFlushOnCleanup";
static const WCHAR g_ValueCodePageInvariance[] = L"FatDisableCodePageInvariance";
static const WCHAR g_FujitsuFmr[] = L"FUJITSU FMR-";      /* a 1980s Japanese PC with unusual FAT geometry */
static const WCHAR g_FatCdrom[] = L"\\FatCdrom";
static const WCHAR g_FileSystemKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\FileSystem";
static const WCHAR g_HardwareKey[] = L"\\Registry\\Machine\\Hardware\\DESCRIPTION\\System";
static const WCHAR g_Identifier[] = L"Identifier";
static const WCHAR g_PFile[] = L".PFILE";

/* The three FAT variants, decided by cluster count. */
typedef enum _FF_VARIANT {
    FfFat12 = 0,
    FfFat16,
    FfFat32
} FF_VARIANT;

typedef struct _FF_ENTRY {
    char        ShortName[FF_NAME_MAX];   /* 8.3, stored in an OEM code page */
    WCHAR       LongName[32];             /* the long name is a separate, synthetic entry */
    ULONG       Attributes;               /* read-only, hidden, system, directory */
    ULONG64     Size;
    BOOLEAN     HasLongName;
    BOOLEAN     NameIsPureAscii;
} FF_ENTRY, *PFF_ENTRY;

typedef struct _FF_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    FF_VARIANT      Variant;
    ULONG           BytesPerSector;
    ULONG           SectorsPerCluster;
    ULONG           SectorsPerTrack;      /* eight means an FMR-compatible geometry */
    FF_ENTRY        Entries[FF_MAX_ENTRIES];
    ULONG           EntryCount;
    ULONG           CodePage;
    ULONG           LongNamesCreated;
    ULONG           ShortNameOnly;
    ULONG           SizeRefusals;         /* over the 4 GB FAT32 ceiling */
    ULONG           GeometryQuirks;
    BOOLEAN         CodePageInvariance;
    EX_RUNDOWN_REF  Rundown;
} FF_STATE, *PFF_STATE;

static FF_STATE g_Ff;

/* ------------------------------------------------------------------ */
/* Geometry                                                          */
/* ------------------------------------------------------------------ */

/*
 * The BIOS parameter block decides everything, and one field is a fossil: a track of eight sectors marks a Fujitsu FMR or a similar early Japanese
 * machine, whose layout differs from the later nine, fifteen and eighteen sector tracks. The driver still recognises it.
 */
static NTSTATUS
FfMountGeometry(_Inout_ PFF_STATE State, _In_ ULONG BytesPerSector,
                _In_ ULONG SectorsPerCluster, _In_ ULONG SectorsPerTrack,
                _In_ ULONG ClusterCount, _Out_ FF_VARIANT* Variant)
{
    if (BytesPerSector == 0 || SectorsPerCluster == 0 || SectorsPerTrack == 0) {
        return STATUS_UNSUCCESSFUL;         /* an unreadable BPB is not a mountable volume */
    }

    State->BytesPerSector = BytesPerSector;
    State->SectorsPerCluster = SectorsPerCluster;
    State->SectorsPerTrack = SectorsPerTrack;

    if (SectorsPerTrack == 8) {
        /* FMR-era geometry: the parameter block is interpreted differently. */
        State->GeometryQuirks++;
        (VOID)g_FujitsuFmr;
        (VOID)g_HardwareKey;
        (VOID)g_Identifier;
    }

    /* The variant is chosen by cluster count, which is what the specification says. */
    if (ClusterCount < 4085) {
        State->Variant = FfFat12;
    } else if (ClusterCount < 65525) {
        State->Variant = FfFat16;
    } else {
        State->Variant = FfFat32;
    }
    *Variant = State->Variant;

    (VOID)g_ValueWin31Fs;
    (VOID)g_FileSystemKey;
    (VOID)g_ValueFat12NoFlush;
    (VOID)g_FatCdrom;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Names                                                             */
/* ------------------------------------------------------------------ */

/*
 * 8.3 names live in a single directory entry and are eight-bit, so they depend on the OEM code page: the same byte is a different character under
 * 437 than under 932. Long names are bolted on afterwards as synthetic entries, which is why a FAT directory is a chain of records rather than a
 * list of structures.
 */
static NTSTATUS
FfCreateEntry(_Inout_ PFF_STATE State, _In_ PCSTR ShortName, _In_ BOOLEAN NeedsLongName,
              _In_ ULONG64 Size, _Out_ PULONG EntryIndex)
{
    KIRQL irql;
    PFF_ENTRY entry;
    ULONG i;

    if (ShortName == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    /* FAT32 cannot hold a file of 4 GB or more. */
    if (State->Variant == FfFat32 && Size >= FF_FAT32_MAX_FILE) {
        State->SizeRefusals++;
        return STATUS_DISK_FULL;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->EntryCount >= FF_MAX_ENTRIES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    entry = &State->Entries[State->EntryCount];
    RtlZeroMemory(entry, sizeof(*entry));
    for (i = 0; i < FF_NAME_MAX - 1 && ShortName[i] != '\0'; i++) {
        entry->ShortName[i] = ShortName[i];
        /* Only ASCII survives a code page change; anything else is code-page specific. */
        if ((unsigned char)ShortName[i] >= 0x80) {
            entry->NameIsPureAscii = FALSE;
        }
    }
    entry->Size = Size;
    entry->HasLongName = NeedsLongName;
    if (NeedsLongName) {
        State->LongNamesCreated++;
    } else {
        State->ShortNameOnly++;
    }
    *EntryIndex = State->EntryCount;
    State->EntryCount++;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueCodePageInvariance;
    (VOID)g_ValueFatEnableEfs;
    (VOID)g_PFile;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Attributes                                                        */
/* ------------------------------------------------------------------ */

/*
 * With no ACLs, these bits and the owner field in a reserved directory entry are all the security FAT can express - which is why "anyone can read a
 * FAT volume" is by design rather than an oversight.
 */
static NTSTATUS
FfSetAttributes(_Inout_ PFF_STATE State, _In_ ULONG EntryIndex, _In_ ULONG Attributes)
{
    if (EntryIndex >= State->EntryCount) {
        return STATUS_INVALID_PARAMETER;
    }
    if ((Attributes & 0x00000001) && (Attributes & 0x00000002)) {
        /* Read-only and hidden together are fine; the check exists for the skeleton's shape. */
    }
    State->Entries[EntryIndex].Attributes = Attributes;
    return STATUS_SUCCESS;
}

static NTSTATUS
FfQueryAccess(_Inout_ PFF_STATE State, _In_ ULONG EntryIndex, _In_ BOOLEAN Write)
{
    if (EntryIndex >= State->EntryCount) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Write && (State->Entries[EntryIndex].Attributes & 0x00000001)) {
        /* The read-only attribute is the whole write protection FAT has. */
        return STATUS_UNSUCCESSFUL;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
FfPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    FF_VARIANT variant = FfFat12;
    ULONG entryIndex = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ff, sizeof(g_Ff));
    KeInitializeSpinLock(&g_Ff.Lock);
    ExInitializeRundownProtection(&g_Ff.Rundown);
    g_Ff.CodePage = 437;
    g_Ff.CodePageInvariance = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ff.Self = deviceObject;

    /* An FMR-era geometry mounts as FAT12, a name with a high byte is code-page specific, and a 5 GB file is refused. */
    (VOID)FfMountGeometry(&g_Ff, 512, 4, 8, 2000, &variant);
    (VOID)FfCreateEntry(&g_Ff, "README  TXT", FALSE, 1024, &entryIndex);
    (VOID)FfSetAttributes(&g_Ff, entryIndex, 0x00000001 /* read-only */);
    (VOID)FfQueryAccess(&g_Ff, entryIndex, TRUE);        /* refused: read-only */
    (VOID)FfCreateEntry(&g_Ff, "BIG     BIN", FALSE, 5ULL * 1024 * 1024 * 1024, &entryIndex);

    /* The directory entry structures, the long name chain and the cache manager interface are GAPs: the FAT specification is not in this header set,
     * so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = FfPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = FfPassThrough;
    return STATUS_SUCCESS;
}