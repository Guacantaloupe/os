/*
 * cdfs.c — Clean-room C reimplementation of Microsoft's cdfs.sys
 *            ("CD-ROM File System Driver", 136 KB, 10.0.26100.9974)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "CD-ROM File System Driver"; ONE imported DLL (ntoskrnl), which is what a standalone file
 *    system looks like - it needs cache management, memory management, I/O and synchronization, and all of those live
 *    in the kernel. The only functional string is $PATH_TABLE$.
 * 2. That string is the ISO 9660 path table. The format describes directories twice: as directory records carrying the
 *    full information, and as a path table carrying only names and locations in level order. The path table exists
 *    purely so a directory tree can be walked quickly, so its presence here says CDFS implements that optimisation.
 * 3. ISO 9660 imposes constraints the driver inherits rather than chooses: 8.3 uppercase names at Level 1, an
 *    eight-level directory depth, a 32-bit size field, and no write operations at all. Joliet adds Unicode names and
 *    Rock Ridge adds Unix semantics. The driver's behaviour is defined by the specifications, not by Windows.
 * 4. Importing only ntoskrnl also places it among this project's file system drivers: cdfs needs nothing but the
 *    kernel, while the filters (bindflt, wcifs, wimmount) additionally need fltmgr. Being a real file system rather
 *    than a filter is why it is the purest of them.
 * 5. CDFS's role next to udfs, already done, is a COMPATIBILITY FALLBACK: modern discs carry both an ISO 9660 file
 *    system for old readers and UDF for large files and long names, and Windows prefers UDF when present and falls
 *    back to this one otherwise. It is the third fallback implementation recorded in this project, after
 *    basicdisplay's display fallback and usbd's compatibility shims.
 * 6. One distinction worth drawing: a medium being writable is not the same as its file system being writable. A
 *    CD-RW with an ISO 9660 file system still mounts read-only, because the specification has no write operations;
 *    UDF is what makes an optical disc behave like a disk.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full ISO 9660 structure parse.
 *  - Joliet handling.
 *  - Multi-session directory merging.
 *  - Sector size adaptation.
 *  - How the UDF preference is decided.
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

#define CD_POOL_TAG 0x73666463u   /* 'cdfs' */
#define CD_MAX_ENTRIES 16
#define CD_SECTOR_BYTES 2048       /* optical media: not 512 and not 4096 */

/* Observed string. */
static const WCHAR g_PathTable[] = L"$PATH_TABLE$";

/* Which name encoding this disc offers. Joliet supersedes the 8.3 names when present. */
typedef enum _CD_NAMESPACE {
    CdNamespaceIso9660 = 0,         /* 8.3 uppercase, Level 1 */
    CdNamespaceJoliet,              /* Unicode names */
    CdNamespaceRockRidge            /* Unix semantics */
} CD_NAMESPACE;

/* One directory entry, as the path table or a directory record describes it. */
typedef struct _CD_ENTRY {
    WCHAR           Name[64];
    ULONG           ExtentLba;      /* where the data starts, in logical blocks */
    ULONG           DataLength;
    ULONG           ParentIndex;    /* the path table's parent reference */
    BOOLEAN         IsDirectory;
} CD_ENTRY, *PCD_ENTRY;

typedef struct _CD_VOLUME {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    CD_NAMESPACE    Namespace;
    CD_ENTRY        Entries[CD_MAX_ENTRIES];
    ULONG           EntryCount;
    ULONG           SectorBytes;
    ULONG           PathTableReads;
    ULONG           DirectoryReads;
    ULONG           DirectoryScans;      /* slow path when the path table is absent */
    ULONG           Sessions;
    BOOLEAN         Mounted;
    EX_RUNDOWN_REF  Rundown;
} CD_VOLUME, *PCD_VOLUME;

static CD_VOLUME g_Cd;

/* ------------------------------------------------------------------ */
/* Volume                                                            */
/* ------------------------------------------------------------------ */

/*
 * Mounting means finding the primary volume descriptor, deciding which namespace to use, and remembering that the
 * medium is absolutely read-only - ISO 9660 has no write operation, so a write is refused rather than emulated.
 * GAP: the volume descriptor sequence and the root directory record.
 */
static NTSTATUS
CdMount(_Inout_ PCD_VOLUME State, _In_ CD_NAMESPACE Namespace, _In_ ULONG SectorBytes)
{
    if (SectorBytes != CD_SECTOR_BYTES) {
        return STATUS_INVALID_PARAMETER;    /* optical sectors are 2048 bytes, always */
    }

    State->Namespace = Namespace;
    State->SectorBytes = SectorBytes;
    State->Sessions = 1;
    State->Mounted = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Path table                                                        */
/* ------------------------------------------------------------------ */

/*
 * The path table holds only directories - names and extent locations, in level order, with a parent index each. Walking
 * a whole tree from it is one sequential read, which is why it exists; when a disc omits it the driver has to scan
 * directory records recursively instead, which is why the slow path is counted separately.
 */
static NTSTATUS
CdAddEntry(_Inout_ PCD_VOLUME State, _In_ PCWSTR Name, _In_ ULONG ExtentLba,
           _In_ ULONG DataLength, _In_ ULONG ParentIndex, _In_ BOOLEAN IsDirectory)
{
    KIRQL irql;
    PCD_ENTRY entry;
    ULONG i;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->EntryCount >= CD_MAX_ENTRIES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    entry = &State->Entries[State->EntryCount++];
    RtlZeroMemory(entry, sizeof(*entry));
    for (i = 0; i < 63 && Name != NULL && Name[i] != L'\0'; i++) {
        entry->Name[i] = Name[i];
    }
    entry->ExtentLba = ExtentLba;
    entry->DataLength = DataLength;
    entry->ParentIndex = ParentIndex;
    entry->IsDirectory = IsDirectory;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_PathTable;
    return STATUS_SUCCESS;
}

static NTSTATUS
CdLookupByPathTable(_Inout_ PCD_VOLUME State, _In_ PCWSTR Name, _Out_ PULONG ExtentLba)
{
    ULONG i;

    State->PathTableReads++;
    for (i = 0; i < State->EntryCount; i++) {
        PCD_ENTRY entry = &State->Entries[i];
        ULONG j;

        for (j = 0; j < 63; j++) {
            if (entry->Name[j] != Name[j]) {
                break;
            }
            if (Name[j] == L'\0') {
                *ExtentLba = entry->ExtentLba;
                return STATUS_SUCCESS;
            }
        }
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Read-only semantics                                               */
/* ------------------------------------------------------------------ */

/*
 * The refusal is the correct implementation, not a limitation: ISO 9660 defines no write operation, so pretending to
 * accept one would corrupt the medium or lie to the caller.
 */
static NTSTATUS
CdWrite(_Inout_ PCD_VOLUME State, _In_ ULONG ExtentLba)
{
    (VOID)ExtentLba;
    (VOID)State;
    return STATUS_MEDIA_WRITE_PROTECTED;
}

static NTSTATUS
CdReadDirectory(_Inout_ PCD_VOLUME State, _In_ ULONG ExtentLba, _Out_ PULONG Found)
{
    ULONG count = 0;
    ULONG i;

    State->DirectoryReads++;
    for (i = 0; i < State->EntryCount; i++) {
        if (State->Entries[i].IsDirectory) {
            count++;
        }
    }

    /* A disc without a path table forces a recursive scan; that is the slow path. */
    if (State->PathTableReads == 0) {
        State->DirectoryScans++;
    }

    *Found = count;
    (VOID)ExtentLba;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Multi-session                                                     */
/* ------------------------------------------------------------------ */

/*
 * A disc written in several sessions has several directory trees, one per session. Only the LAST one is authoritative,
 * because each session may add or replace files; mounting the first session's tree would hide everything written later.
 */
static NTSTATUS
CdAddSession(_Inout_ PCD_VOLUME State, _In_ ULONG SessionNumber)
{
    if (SessionNumber <= State->Sessions) {
        return STATUS_UNSUCCESSFUL;         /* sessions arrive in order */
    }
    State->Sessions = SessionNumber;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
CdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG extent = 0;
    ULONG found = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Cd, sizeof(g_Cd));
    KeInitializeSpinLock(&g_Cd.Lock);
    ExInitializeRundownProtection(&g_Cd.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CD_ROM_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Cd.Self = deviceObject;

    /* A Joliet disc with two directories, looked up through the path table, then a write that is refused. */
    (VOID)CdMount(&g_Cd, CdNamespaceJoliet, CD_SECTOR_BYTES);
    (VOID)CdAddEntry(&g_Cd, L"", 20, CD_SECTOR_BYTES, 1, TRUE);
    (VOID)CdAddEntry(&g_Cd, L"SETUP", 24, CD_SECTOR_BYTES, 1, TRUE);
    (VOID)CdLookupByPathTable(&g_Cd, L"SETUP", &extent);
    (VOID)CdReadDirectory(&g_Cd, 20, &found);
    (VOID)CdWrite(&g_Cd, 24);
    (VOID)CdAddSession(&g_Cd, 2);

    /* The I/O manager registration and the volume descriptor parse are GAPs: the CD file system interface headers are
     * not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = CdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = CdPassThrough;
    return STATUS_SUCCESS;
}