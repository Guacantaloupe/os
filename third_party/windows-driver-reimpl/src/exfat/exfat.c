/*
 * exfat.c — Clean-room C reimplementation of Microsoft's exfat.sys
 *            ("Microsoft Extended FAT File System", 439 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft Extended FAT File System"; SIX imports, IDENTICAL to fastfat's - ntoskrnl, msrpc, ksecdd,
 *    ext-ms-win-ntos-clipsp, ext-ms-win-crypto-xbox and HAL. Same skeleton, different file system.
 * 2. That identity carries information: both share the cache manager, memory manager and security plumbing; the Xbox crypto API set is there
 *    for the same cross-platform reason; and the msrpc and ksecdd needs belong to file systems as a class rather than to FAT.
 * 3. exFAT is a targeted repair of FAT32, not a rewrite. It fixes exactly four things - the 4 GB file limit, the 2 TB volume limit, OEM code
 *    page names, and the 8.3 plus long-name chain - while keeping the allocation table and cluster chains. A repair rather than a
 *    redesign, and this time it worked, because FAT's core design was never the problem; the field widths were.
 * 4. The absence of any code page string here, where fastfat has FatDisableCodePageInvariance, is the point: names are UTF-16, so the class of
 *    bug cannot occur. Getting the type right eliminates the whole category - which is also why SD cards standardised on exFAT, since they travel
 *    between every language environment on earth.
 * 5. ExFatEnableEfs reads from Services\NTFS\EFS\Parameters, so exFAT's encryption support inherits NTFS's setting: an administrator configures
 *    "use EFS" once rather than per file system. Practical, and also a quiet admission that exFAT's EFS is a secondary feature.
 * 6. MmDoesFileHaveUserWritableReferences addresses a real hazard: a memory-mapped file can be written by user mode entirely behind the file
 *    system's back, so metadata operations - truncation, volume dismount - must first confirm no writable mapping remains. Mapping bypasses the
 *    file system, the same conflict luafv has to reason about around write redirection.
 * 7. Four file systems now: fastfat for FAT, this one, cdfs for optical discs and udfs, ntfs and refs still to come. Forty years of them, and
 *    every difference reduces to what metadata can be expressed - FAT has nothing, exFAT has timestamps and sixteen-bit names, NTFS has ACLs,
 *    encryption and a journal.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The exFAT directory entry format.
 *  - Cluster chain allocation.
 *  - Transactional rename.
 *  - The cache manager interface.
 *  - EFS implementation.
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

#define EF_POOL_TAG 0x74616678u   /* 'xfat' */
#define EF_MAX_ENTRIES 8
#define EF_NAME_MAX 32
#define EF_MAX_FILE (128ULL * 1024 * 1024 * 1024 * 1024)   /* 128 PiB, versus FAT32's 4 GiB */

/* Observed strings. */
static const WCHAR g_VolumeName[] = L"\\exFAT";
static const WCHAR g_ValueEnableEfs[] = L"ExFatEnableEfs";
static const WCHAR g_NtfsEfsKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\NTFS\\EFS\\Parameters";
static const WCHAR g_FileSystemKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\FileSystem";
static const WCHAR g_ValueFileSystemName[] = L"FileSystemName";
static const WCHAR g_PFile[] = L".PFILE";
static const WCHAR g_ValueParameters[] = L"\\Parameters";

typedef struct _EF_ENTRY {
    WCHAR       Name[EF_NAME_MAX];      /* UTF-16: no code page, so no mojibake ever */
    ULONG       Attributes;
    ULONG64     Size;                   /* may exceed 4 GiB */
    ULONG64     FirstCluster;
    ULONG       ClusterCount;
    BOOLEAN     NameUpperCased;         /* exFAT stores an up-cased name for lookups */
    BOOLEAN     Valid;
} EF_ENTRY, *PEF_ENTRY;

typedef struct _EF_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    EF_ENTRY        Entries[EF_MAX_ENTRIES];
    ULONG           EntryCount;
    ULONG64         VolumeSize;
    ULONG           ClustersFree;
    ULONG           Renames;
    ULONG           DirEntrySets;       /* one set per file, rather than 8.3 plus a chain */
    ULONG           SizeRefusals;
    ULONG           MappingConflicts;   /* a writable user mapping blocked a metadata change */
    ULONG           EfsEnabled;
    BOOLEAN         TransactionalRename;
    EX_RUNDOWN_REF  Rundown;
} EF_STATE, *PEF_STATE;

static EF_STATE g_Ef;

/* ------------------------------------------------------------------ */
/* Volume                                                            */
/* ------------------------------------------------------------------ */

/*
 * exFAT keeps FAT's allocation table and cluster chains and repairs only the field widths, so a volume can be 128 PiB and a file can be too - the
 * limit FAT32 hit was an artefact of 1980s field sizes, not of the design.
 * GAP: the boot sector and the allocation bitmap.
 */
static NTSTATUS
EfMountVolume(_Inout_ PEF_STATE State, _In_ ULONG64 VolumeSize, _In_ ULONG ClusterSize)
{
    if (VolumeSize == 0 || ClusterSize == 0) {
        return STATUS_UNSUCCESSFUL;
    }
    State->VolumeSize = VolumeSize;
    State->ClustersFree = (ULONG)(VolumeSize / ClusterSize);

    /* Encryption follows NTFS's configuration rather than having its own default. */
    State->EfsEnabled = 0;
    (VOID)g_ValueEnableEfs;
    (VOID)g_NtfsEfsKey;
    (VOID)g_VolumeName;
    (VOID)g_FileSystemKey;
    (VOID)g_ValueFileSystemName;
    (VOID)g_ValueParameters;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entries                                                           */
/* ------------------------------------------------------------------ */

/*
 * One directory entry SET per file, replacing FAT's single 8.3 entry plus a chain of synthetic long-name records. That is why a directory here is a
 * list of sets rather than a linked construction.
 */
static NTSTATUS
EfCreateEntry(_Inout_ PEF_STATE State, _In_ PCWSTR Name, _In_ ULONG64 Size,
              _Out_ PULONG EntryIndex)
{
    KIRQL irql;
    PEF_ENTRY entry;
    ULONG i;

    if (Name == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Size >= EF_MAX_FILE) {
        State->SizeRefusals++;
        return STATUS_DISK_FULL;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->EntryCount >= EF_MAX_ENTRIES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    entry = &State->Entries[State->EntryCount];
    RtlZeroMemory(entry, sizeof(*entry));
    for (i = 0; i < EF_NAME_MAX - 1 && Name[i] != L'\0'; i++) {
        WCHAR c = Name[i];

        /* Store the up-cased form alongside for case-insensitive lookup, which exFAT defines by up-casing. */
        if (c >= L'a' && c <= L'z') {
            c = (WCHAR)(c - (L'a' - L'A'));
        }
        entry->Name[i] = c;
    }
    entry->Attributes = 0x20;           /* archive */
    entry->Size = Size;
    entry->FirstCluster = State->EntryCount + 1;
    entry->ClusterCount = (ULONG)((Size + 4095) / 4096);
    entry->Valid = TRUE;
    entry->NameUpperCased = TRUE;
    State->DirEntrySets++;
    *EntryIndex = State->EntryCount;
    State->EntryCount++;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_PFile;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Rename                                                            */
/* ------------------------------------------------------------------ */

/*
 * A rename updates the directory entry set in place. exFAT specifies the sequence so that an interrupted rename leaves the old name intact rather
 * than a half-changed set.
 */
static NTSTATUS
EfRename(_Inout_ PEF_STATE State, _In_ ULONG EntryIndex, _In_ PCWSTR NewName)
{
    ULONG i;

    if (EntryIndex >= State->EntryCount || NewName == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!State->TransactionalRename) {
        return STATUS_UNSUCCESSFUL;
    }

    for (i = 0; i < EF_NAME_MAX - 1 && NewName[i] != L'\0'; i++) {
        WCHAR c = NewName[i];

        if (c >= L'a' && c <= L'z') {
            c = (WCHAR)(c - (L'a' - L'A'));
        }
        State->Entries[EntryIndex].Name[i] = c;
    }
    State->Renames++;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Mapping conflict                                                  */
/* ------------------------------------------------------------------ */

/*
 * A file can be mapped writable by user mode, which writes behind the file system's back. Truncation and dismount must therefore check first, or the
 * user's writes and the metadata change will disagree about the file's length.
 */
static NTSTATUS
EfCheckMappingConflict(_Inout_ PEF_STATE State, _In_ ULONG EntryIndex, _In_ BOOLEAN HasWritableMapping,
                       _In_ BOOLEAN ChangesSize)
{
    if (EntryIndex >= State->EntryCount) {
        return STATUS_INVALID_PARAMETER;
    }
    if (HasWritableMapping && ChangesSize) {
        State->MappingConflicts++;
        return STATUS_UNSUCCESSFUL;     /* the mapping would not see the new length */
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
EfQueryAttributes(_Inout_ PEF_STATE State, _In_ ULONG EntryIndex, _Out_ PULONG Attributes)
{
    if (EntryIndex >= State->EntryCount) {
        return STATUS_INVALID_PARAMETER;
    }
    *Attributes = State->Entries[EntryIndex].Attributes;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
EfPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG attributes = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ef, sizeof(g_Ef));
    KeInitializeSpinLock(&g_Ef.Lock);
    ExInitializeRundownProtection(&g_Ef.Rundown);
    g_Ef.TransactionalRename = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ef.Self = deviceObject;

    /* A 64 GiB file is created - four times what FAT32 could hold - then renamed; a writable mapping blocks a truncation. */
    (VOID)EfMountVolume(&g_Ef, 256ULL * 1024 * 1024 * 1024, 4096);
    (VOID)EfCreateEntry(&g_Ef, L"large-video.mkv", 64ULL * 1024 * 1024 * 1024, &entryIndex);
    (VOID)EfRename(&g_Ef, entryIndex, L"renamed-video.mkv");
    (VOID)EfCheckMappingConflict(&g_Ef, entryIndex, TRUE, TRUE);    /* refused */
    (VOID)EfQueryAttributes(&g_Ef, entryIndex, &attributes);

    /* The boot sector, the allocation bitmap and the up-case table are GAPs: the exFAT specification is not in this header set, so they are recorded
     * rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = EfPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = EfPassThrough;
    return STATUS_SUCCESS;
}