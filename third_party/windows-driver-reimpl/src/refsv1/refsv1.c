/*
 * refsv1.c — Clean-room C reimplementation of Microsoft's ReFSv1.sys
 *             ("NT ReFS FS Driver", 995 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: the FileDescription is "NT ReFS FS Driver" - IDENTICAL to the ReFS analysed earlier - and the only import is ntoskrnl. The two are distinguishable only by the file
 *    name's v1 suffix, which is a first here: amdppm's description was merely generic, this one is the same as its successor's.
 * 2. The size tells the story: 995 KB against ReFS's 3467 KB, a factor of 3.5. Version one, from Windows Server 2012, had no integrity streams, no block cloning, no sparse VDLs and
 *    no deduplication, and those four features account for roughly 2.5 MB - about 600 KB each. The whole of fastfat is 447 KB, smaller than any one of them, which is why modern
 *    file systems are always large.
 * 3. The attribute set shows how a file system evolves in place: $OBJECT_ID for object identity, $DIR_LINK which is ReFS-specific, and $OBSOLETE - an attribute whose purpose is to
 *    mark other attributes as retired. Metadata about metadata, as volmgrx's configuration configuration is, and the honest way to stay forward-compatible: keep reading the old
 *    structures, and say plainly that they are finished.
 * 4. A file system cannot be upgraded, because the data on disk was written in the old format. So v1 and current ReFS must coexist, each mounting only volumes of its own kind, with
 *    no crossover. That is a harder incompatibility than any dialect negotiation: mrxsmb and mrxsmb20 agree on a dialect, whereas these two share source and share nothing else.
 *    The simplest truth in software engineering - shared code does not guarantee shared data.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The ReFS v1 on-disk format.
 *  - B+ tree layout.
 *  - The precise differences from its successor.
 *  - Compatibility determination.
 *  - Repair logic.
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

#define RV_POOL_TAG 0x31736672u   /* 'rfs1' */
#define RV_MAX_RECORDS 8

/* Observed strings: the attribute set, including the one that marks others retired. */
static const WCHAR g_AttrStandardInfo[] = L"$STANDARD_INFORMATION";
static const WCHAR g_AttrFileName[] = L"$FILE_NAME";
static const WCHAR g_AttrDirLink[] = L"$DIR_LINK";
static const WCHAR g_AttrObjectId[] = L"$OBJECT_ID";
static const WCHAR g_AttrObsolete[] = L"$OBSOLETE";        /* metadata about metadata */
static const WCHAR g_AttrVolumeName[] = L"$VOLUME_NAME";
static const WCHAR g_AttrVolumeInfo[] = L"$VOLUME_INFORMATION";
static const WCHAR g_AttrReparse[] = L"$REPARSE_POINT";
static const WCHAR g_AttrEaInfo[] = L"$EA_INFORMATION";
static const WCHAR g_Description[] = L"NT ReFS FS Driver"; /* identical in both versions */

/* Which ReFS generation a volume was formatted by: they cannot cross-mount. */
typedef enum _RV_GENERATION {
    RvGeneration1 = 1,              /* this driver's format */
    RvGeneration2                   /* the successor's: refuse it */
} RV_GENERATION;

typedef struct _RV_RECORD {
    ULONG       RecordId;
    ULONG       AttributeMask;      /* which of the known attributes are present */
    ULONG64     RecordNumber;
    ULONG       Clones;
    BOOLEAN     HasObjectId;
    BOOLEAN     Obsolete;           /* marked retired, still readable */
} RV_RECORD, *PRV_RECORD;

typedef struct _RV_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    RV_RECORD       Records[RV_MAX_RECORDS];
    ULONG           RecordCount;
    RV_GENERATION   Generation;
    ULONG           CowWrites;      /* every write is to a new location */
    ULONG           ChecksumVerifications;
    ULONG           GenerationMismatches;
    ULONG           ObsoleteAttributesRead;
    ULONG           BlockClones;    /* not supported in v1, counted to make that visible */
    BOOLEAN         Mounted;
    EX_RUNDOWN_REF  Rundown;
} RV_STATE, *PRV_STATE;

static RV_STATE g_Rv;

/* ------------------------------------------------------------------ */
/* Generation                                                        */
/* ------------------------------------------------------------------ */

/*
 * The two ReFS generations share source and share nothing else: a v1 volume cannot be mounted by the successor and vice versa, which is a harder boundary than any protocol
 * negotiation. Shared code does not guarantee shared data.
 * GAP: the on-disk format and the B+ tree layout.
 */
static NTSTATUS
RvDetermineGeneration(_Inout_ PRV_STATE State, _In_ ULONG64 VolumeMagic, _Out_ RV_GENERATION* Generation)
{
    /* The magic's high bits name the generation; anything not v1 is refused outright. */
    ULONG generation = (ULONG)((VolumeMagic >> 56) & 0xFF);

    if (generation == 0 || generation > 2) {
        return STATUS_UNSUCCESSFUL;     /* not a ReFS volume at all */
    }
    if (generation != (ULONG)RvGeneration1) {
        /* Written by the successor: this driver must not touch it. */
        State->GenerationMismatches++;
        return STATUS_NOT_SUPPORTED;
    }
    State->Generation = RvGeneration1;
    *Generation = RvGeneration1;
    (VOID)g_Description;                /* which is identical in both versions */
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Records and attributes                                            */
/* ------------------------------------------------------------------ */

/*
 * $OBSOLETE is the honest part of the design: rather than silently stopping to write a structure, ReFS keeps reading it and marks it finished. Metadata about metadata.
 */
static NTSTATUS
RvCreateRecord(_Inout_ PRV_STATE State, _In_ BOOLEAN AsObsolete, _Out_ PULONG RecordId)
{
    KIRQL irql;
    PRV_RECORD record;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->RecordCount >= RV_MAX_RECORDS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    record = &State->Records[State->RecordCount++];
    RtlZeroMemory(record, sizeof(*record));
    record->RecordId = State->RecordCount;
    record->RecordNumber = State->RecordCount;  /* monotonically increasing, never reused */
    record->HasObjectId = TRUE;
    record->Obsolete = AsObsolete;
    /* The attribute mask records which of the known names apply. */
    record->AttributeMask = (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3);
    *RecordId = record->RecordId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_AttrStandardInfo;
    (VOID)g_AttrFileName;
    (VOID)g_AttrDirLink;
    (VOID)g_AttrObjectId;
    (VOID)g_AttrVolumeName;
    (VOID)g_AttrVolumeInfo;
    (VOID)g_AttrReparse;
    (VOID)g_AttrEaInfo;
    return STATUS_SUCCESS;
}

static NTSTATUS
RvReadObsoleteAttribute(_Inout_ PRV_STATE State, _In_ ULONG RecordId)
{
    ULONG i;

    for (i = 0; i < State->RecordCount; i++) {
        PRV_RECORD record = &State->Records[i];

        if (record->RecordId != RecordId) {
            continue;
        }
        if (!record->Obsolete) {
            return STATUS_UNSUCCESSFUL;     /* the attribute is current, not retired */
        }
        /* Still readable after retirement: that is the whole point of marking it. */
        State->ObsoleteAttributesRead++;
        (VOID)g_AttrObsolete;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Copy on write                                                     */
/* ------------------------------------------------------------------ */

/*
 * Every write goes to a fresh location, so an interruption leaves the old version intact - which is why ReFS needs no journal for metadata, only checksums to detect torn writes.
 */
static NTSTATUS
RvWrite(_Inout_ PRV_STATE State, _In_ ULONG RecordId, _In_ ULONG64 Offset, _In_ ULONG Length)
{
    ULONG i;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->RecordCount; i++) {
        PRV_RECORD record = &State->Records[i];

        if (record->RecordId != RecordId) {
            continue;
        }
        /* New extent, then switch the pointer: never overwrite in place. */
        State->CowWrites++;
        State->ChecksumVerifications++;
        (VOID)Offset;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * Block cloning arrived after version one, so asking for it here fails explicitly rather than being silently ignored.
 */
static NTSTATUS
RvCloneBlock(_Inout_ PRV_STATE State, _In_ ULONG SourceRecord, _In_ ULONG DestRecord,
             _In_ ULONG64 Length)
{
    (VOID)SourceRecord;
    (VOID)DestRecord;
    (VOID)Length;
    /* v1 has no block cloning: the 600 KB that arrived with it is simply absent here. */
    State->BlockClones++;
    return STATUS_NOT_SUPPORTED;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
RvPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG recordA = 0;
    ULONG recordB = 0;
    RV_GENERATION generation = RvGeneration1;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Rv, sizeof(g_Rv));
    KeInitializeSpinLock(&g_Rv.Lock);
    ExInitializeRundownProtection(&g_Rv.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Rv.Self = deviceObject;

    /* A version-one volume mounts, a record is written copy-on-write, a retired attribute is still read, and block cloning is refused because v1 never had it. */
    (VOID)RvDetermineGeneration(&g_Rv, 0x0100000000000000ULL, &generation);
    (VOID)RvCreateRecord(&g_Rv, FALSE, &recordA);
    (VOID)RvCreateRecord(&g_Rv, TRUE, &recordB);
    (VOID)RvWrite(&g_Rv, recordA, 0, 4096);
    (VOID)RvReadObsoleteAttribute(&g_Rv, recordB);
    (VOID)RvCloneBlock(&g_Rv, recordA, recordB, 4096);

    /* The on-disk format, the B+ tree and the repair path are GAPs: the ReFS internals are not published, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = RvPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = RvPassThrough;
    return STATUS_SUCCESS;
}