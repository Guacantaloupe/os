/*
 * csc.c — Clean-room C reimplementation of Microsoft's csc.sys
 *          ("Windows Client Side Caching Driver", 631 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Windows Client Side Caching Driver"; three DLLs - ntoskrnl, rdbss and MUP. Strings include :CscBitmapStream, the @GMT- path form,
 *    and the queue and control device interfaces.
 * 2. This is Offline Files: network shares cached locally so they remain reachable when the network is not, with local changes synchronised back on
 *    reconnect. A distributed file system's local cache, whose hard problem is conflict.
 * 3. Importing BOTH rdbss and MUP is a first in this project - rdbss has five clients already and none of them import the multiplexer above it. The reason is
 *    that CSC is not a protocol but a cache layer for every protocol: it has to sit at MUP to see any UNC path at all, then use rdbss's machinery to cache.
 *    A transparent middle layer between the multiplexer and the real redirector, the clearest one here.
 * 4. @GMT-****.**.**-**.**.** is the Previous Versions path form, meaning "this path as it was at that instant", and CSC needs it because offline files expose
 *    cached older copies. So there are two independent routes to an old version - volsnap's local snapshots and this cache - and they share a path syntax
 *    because to the user they are the same feature. An abstraction over implementations, imposed by the user's point of view.
 * 5. :CscBitmapStream is a named stream holding a bitmap, almost certainly recording which blocks are cached and which are dirty. One bit per block is the
 *    cheapest encoding, the same choice as udfs's $BITMAP$ and NTFS's $Bitmap.
 * 6. \.\control and \.\queue are the two user-mode interfaces: configuration and a synchronisation queue, because uploading must be asynchronous - the user
 *    will not wait for files to finish uploading.
 * 7. The conflict question is the real subject. Local and server copies can diverge, and there are only three cases: only local changed, only server
 *    changed, or both changed. The third has no automatic answer, and Windows chooses to be conservative - server wins by default, or both are kept - rather
 *    than merging. Detecting the case needs versions or timestamps, which is what the bitmap and the @GMT form are for. Distributed systems cannot avoid
 *    conflict, only decide who loses.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The cache storage format.
 *  - Synchronisation scheduling.
 *  - Conflict detection and resolution.
 *  - The SMB interface.
 *  - Bitmap semantics.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_NOT_FOUND
#define STATUS_NOT_FOUND ((NTSTATUS)0xC0000225L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define CS_POOL_TAG 0x63637363u   /* 'cscc' */
#define CS_MAX_ENTRIES 8
#define CS_MAX_MAPPINGS 8

/* Observed strings. */
static const WCHAR g_BitmapStream[] = L":CscBitmapStream";
static const WCHAR g_GmtFormat[] = L"@GMT-****.**.**-**.**.**";
static const WCHAR g_ParametersKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\CSC\\Parameters";
static const WCHAR g_MupDevice[] = L"\\Device\\Mup";
static const WCHAR g_ControlDevice[] = L"\\.\\control";
static const WCHAR g_QueueDevice[] = L"\\.\\queue";
static const WCHAR g_Store[] = L"Store:";
static const WCHAR g_StringTable[] = L"StringTable:";

/* The three divergence cases; the third has no automatic answer. */
typedef enum _CS_DIVERGENCE {
    CsClean = 0,                    /* neither side changed */
    CsLocalOnly,                    /* only the cache changed: upload */
    CsServerOnly,                   /* only the server changed: download */
    CsBothChanged                   /* conflict: someone must lose */
} CS_DIVERGENCE;

/* What to do about a conflict. */
typedef enum _CS_POLICY {
    CsPolicyServerWins = 0,         /* the conservative default */
    CsPolicyKeepBoth                /* write a local copy and keep the server's */
} CS_POLICY;

typedef struct _CS_ENTRY {
    ULONG           EntryId;
    ULONG64         ServerVersion;
    ULONG64         CachedVersion;
    ULONG           BlocksCached;
    ULONG           BlocksDirty;
    BOOLEAN         Online;
    BOOLEAN         Cached;
} CS_ENTRY, *PCS_ENTRY;

typedef struct _CS_MAPPING {
    ULONG       MappingId;
    ULONG       ProviderId;         /* which redirector MUP handed this to */
    ULONG       Hits;
    BOOLEAN     Active;
} CS_MAPPING, *PCS_MAPPING;

typedef struct _CS_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    CS_ENTRY        Entries[CS_MAX_ENTRIES];
    ULONG           EntryCount;
    CS_MAPPING      Mappings[CS_MAX_MAPPINGS];
    ULONG           MappingCount;
    CS_POLICY       Policy;
    ULONG           CacheHits;          /* served from the cache, no network */
    ULONG           CacheMisses;
    ULONG           ConflictResolutions;
    ULONG           ConflictsUnresolved;
    ULONG           OfflineAccesses;
    ULONG           SyncQueued;
    BOOLEAN         Offline;
    EX_RUNDOWN_REF  Rundown;
} CS_STATE, *PCS_STATE;

static CS_STATE g_Cs;

/* ------------------------------------------------------------------ */
/* MUP interception                                                  */
/* ------------------------------------------------------------------ */

/*
 * CSC is not a protocol, it is a cache for every protocol, so it must sit at MUP to see any UNC path and then hand it to whichever redirector MUP chose. That
 * is why both rdbss and MUP are imported.
 * GAP: the MUP provider registration and the rdbss mini-redirector entry points.
 */
static NTSTATUS
CsInterceptPath(_Inout_ PCS_STATE State, _In_ ULONG ProviderId, _Out_ PULONG MappingId)
{
    KIRQL irql;
    PCS_MAPPING mapping;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->MappingCount >= CS_MAX_MAPPINGS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    mapping = &State->Mappings[State->MappingCount++];
    RtlZeroMemory(mapping, sizeof(*mapping));
    mapping->MappingId = State->MappingCount;
    mapping->ProviderId = ProviderId;
    mapping->Active = TRUE;
    *MappingId = mapping->MappingId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_MupDevice;
    (VOID)g_ControlDevice;
    (VOID)g_QueueDevice;
    (VOID)g_Store;
    (VOID)g_StringTable;
    (VOID)g_ParametersKey;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Cache                                                             */
/* ------------------------------------------------------------------ */

/*
 * An open consults the cache first. Offline the cache is the only answer there is; online a hit may still be stale, so a version comparison decides. A miss
 * while offline is an honest failure, not an empty file.
 */
static NTSTATUS
CsReadFile(_Inout_ PCS_STATE State, _In_ ULONG EntryId, _Out_ PBOOLEAN FromCache)
{
    ULONG i;

    *FromCache = FALSE;

    for (i = 0; i < State->EntryCount; i++) {
        PCS_ENTRY entry = &State->Entries[i];

        if (entry->EntryId != EntryId) {
            continue;
        }
        if (entry->Cached) {
            *FromCache = TRUE;
            State->CacheHits++;
            if (State->Offline) {
                State->OfflineAccesses++;
            }
            return STATUS_SUCCESS;
        }
        State->CacheMisses++;
        if (State->Offline) {
            /* Nothing cached and no network: the file genuinely is not available. */
            return STATUS_NOT_FOUND;
        }
        return STATUS_UNSUCCESSFUL;     /* go to the network instead */
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
CsWriteFile(_Inout_ PCS_STATE State, _In_ ULONG EntryId, _In_ ULONG Blocks)
{
    ULONG i;

    for (i = 0; i < State->EntryCount; i++) {
        PCS_ENTRY entry = &State->Entries[i];

        if (entry->EntryId != EntryId) {
            continue;
        }
        /* A write always goes to the cache and is marked dirty for later synchronisation. */
        entry->BlocksDirty += Blocks;
        if (!entry->Cached) {
            entry->Cached = TRUE;
        }
        if (State->Offline) {
            /* Accept the write now and queue the synchronisation for reconnect. */
            State->SyncQueued++;
        }
        (VOID)g_BitmapStream;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Conflict                                                          */
/* ------------------------------------------------------------------ */

/*
 * Three cases and only three. The one that needs a decision is "both changed", and Windows is deliberately conservative: the server wins by default, or both
 * copies are kept. Merging is not attempted, because automatically merging is how data gets lost quietly.
 */
static NTSTATUS
CsDetectDivergence(_Inout_ PCS_STATE State, _In_ ULONG EntryId, _In_ ULONG64 ServerVersion,
                   _In_ ULONG64 CachedVersion, _Out_ CS_DIVERGENCE* Divergence)
{
    ULONG i;

    for (i = 0; i < State->EntryCount; i++) {
        PCS_ENTRY entry = &State->Entries[i];

        if (entry->EntryId != EntryId) {
            continue;
        }
        entry->ServerVersion = ServerVersion;
        entry->CachedVersion = CachedVersion;

        if (ServerVersion == CachedVersion) {
            *Divergence = CsClean;
        } else if (CachedVersion > ServerVersion) {
            *Divergence = CsLocalOnly;
        } else if (entry->BlocksDirty == 0) {
            *Divergence = CsServerOnly;
        } else {
            *Divergence = CsBothChanged;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
CsResolveConflict(_Inout_ PCS_STATE State, _In_ ULONG EntryId)
{
    ULONG i;

    for (i = 0; i < State->EntryCount; i++) {
        PCS_ENTRY entry = &State->Entries[i];

        if (entry->EntryId != EntryId) {
            continue;
        }
        State->ConflictResolutions++;
        switch (State->Policy) {
        case CsPolicyServerWins:
            /* Local changes are discarded - deliberately, and the user is told. */
            entry->BlocksDirty = 0;
            entry->CachedVersion = entry->ServerVersion;
            return STATUS_SUCCESS;
        case CsPolicyKeepBoth:
            /* Both survive: the server's under its name, the local copy beside it. */
            if (entry->BlocksDirty > 0) {
                entry->BlocksDirty = 0;
            }
            return STATUS_SUCCESS;
        default:
            State->ConflictsUnresolved++;
            return STATUS_UNSUCCESSFUL;
        }
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Previous versions                                                 */
/* ------------------------------------------------------------------ */

/*
 * The @GMT- form means "as of that instant", and CSC serves it from the cache - a different mechanism from volsnap's local snapshots but the same syntax,
 * because to the user they are one feature.
 */
static NTSTATUS
CsOpenAtTimestamp(_Inout_ PCS_STATE State, _In_ ULONG EntryId, _In_ BOOLEAN HasGmtSuffix)
{
    ULONG i;

    (VOID)g_GmtFormat;
    (VOID)HasGmtSuffix;

    for (i = 0; i < State->EntryCount; i++) {
        if (State->Entries[i].EntryId == EntryId && State->Entries[i].Cached) {
            /* Only a cached copy can answer a historical question. */
            return STATUS_SUCCESS;
        }
    }
    return STATUS_NOT_FOUND;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
CsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG mappingId = 0;
    BOOLEAN fromCache = FALSE;
    CS_DIVERGENCE divergence = CsClean;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Cs, sizeof(g_Cs));
    KeInitializeSpinLock(&g_Cs.Lock);
    ExInitializeRundownProtection(&g_Cs.Rundown);
    g_Cs.Policy = CsPolicyServerWins;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Cs.Self = deviceObject;

    /* An entry is cached, read offline from the cache, written while offline (queued for sync), and then both sides changed. */
    g_Cs.EntryCount = 1;
    g_Cs.Entries[0].EntryId = 1;
    g_Cs.Entries[0].Cached = TRUE;
    g_Cs.Entries[0].ServerVersion = 10;
    g_Cs.Entries[0].CachedVersion = 10;

    (VOID)CsInterceptPath(&g_Cs, 1, &mappingId);
    g_Cs.Offline = TRUE;
    (VOID)CsReadFile(&g_Cs, 1, &fromCache);
    (VOID)CsWriteFile(&g_Cs, 1, 4);                        /* offline write: sync queued */
    (VOID)CsDetectDivergence(&g_Cs, 1, 12, 10, &divergence);   /* both changed */
    (VOID)CsResolveConflict(&g_Cs, 1);                     /* server wins */
    (VOID)CsOpenAtTimestamp(&g_Cs, 1, TRUE);

    /* The MUP provider registration, the cache store format and the sync scheduler are GAPs: the CSC format is undocumented, so they are recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = CsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = CsPassThrough;
    return STATUS_SUCCESS;
}