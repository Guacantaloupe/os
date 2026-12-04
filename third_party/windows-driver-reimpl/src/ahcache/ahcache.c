/*
 * ahcache.c — Clean-room C reimplementation of Microsoft's ahcache.sys
 *             (FileDescription "FileVersion", 372 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: the FileDescription is "FileVersion" - a placeholder, and the second such defect after MsSecFlt's "ProductName". Only one import, ntoskrnl. The strings settle the
 *    question immediately: AppCompatFlags, SdbUpdates and __PROCESS_HISTORY.
 * 2. This is the application compatibility cache. SDBs hold shims - patches that change what an old program sees so it runs on a new Windows - and this driver caches which shim
 *    applies to which program, because consulting the database on every launch would be too slow.
 * 3. The shims themselves are the interesting mechanism: version lies, registry and file virtualisation that redirect writes to per-user locations, automatic elevation. Nothing
 *    about the program changes - what changes is the world it observes. That is the strongest form of compatibility available, because it operates at the API boundary, and it is
 *    why changing the environment beats changing the program when the binary is signed and the source is gone.
 * 4. __PROCESS_HISTORY makes this dual-purpose: what began as a cache of compatibility decisions became forensic evidence of what ran on the machine, surviving the deletion of
 *    the programs themselves. Two uses, independently evolved - which is the project's central methodological point in one driver: the metadata left behind describes more history
 *    than the feature does.
 * 5. TASKHOST and HEADLESSHOST are the user-mode hosts, the headless one covering sessions with no interface, because a shim may need applying for a program started by a service.
 *    Compatibility has to reach every session type.
 * 6. systemroot and LOCALAPPDATA give two cache scopes, because shims do too - a system-level redirect belongs to everyone, a per-user setting overrides it. A configuration
 *    hierarchy with the user first and the machine second.
 * 7. The second placeholder is worse than the first: ProductName could at least be replaced by a product name, whereas FileVersion should have become a version number, so the
 *    two fields appear to have been cross-filled. Version resources are optional and easy to get wrong, which is why this project falls back to string tables - and here the
 *    strings are unambiguous, which is the second confirmation that unreliable metadata and reliable strings coexist.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The SDB format.
 *  - Where and how the cache is stored.
 *  - When shims are applied.
 *  - The protocol to the compatibility engine.
 *  - Virtualisation redirection.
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

#define AH_POOL_TAG 0x63686161u   /* 'ahca' */
#define AH_MAX_ENTRIES 8
#define AH_MAX_SHIMS 4

/* Observed strings. */
static const WCHAR g_FileDescPlaceholder[] = L"FileVersion";     /* sic: the placeholder itself */
static const WCHAR g_SdbUpdatesKey[] =
    L"Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\SdbUpdates\\ManifestedMergeStubSdbs";
static const WCHAR g_ProcessHistory[] = L"__PROCESS_HISTORY";
static const WCHAR g_SystemRoot[] = L"systemroot";
static const WCHAR g_LocalAppData[] = L"LOCALAPPDATA";
static const WCHAR g_TaskHost[] = L"TASKHOST.EXE";
static const WCHAR g_HeadlessHost[] = L"HEADLESSHOST.EXE";
static const WCHAR g_RegistryMachine[] = L"\\REGISTRY\\MACHINE\\%s";
static const WCHAR g_DosPrefix[] = L"\\??\\%s";
static const WCHAR g_Translation[] = L"\\VarFileInfo\\Translation";
static const WCHAR g_StringFileInfo[] = L"\\StringFileInfo\\%04X%04X\\%s";

/* The shims this driver remembers having decided on. */
typedef enum _AH_SHIM {
    AhShimVersionLie = 0,           /* report an older Windows version */
    AhShimRegistryVirtualize,       /* redirect HKLM writes to HKCU */
    AhShimFileVirtualize,           /* redirect Program Files writes to VirtualStore */
    AhShimElevate                   /* ask for elevation automatically */
} AH_SHIM;

/* Which scope a decision is cached in: a per-user setting overrides the machine's. */
typedef enum _AH_SCOPE {
    AhScopeMachine = 0,             /* under systemroot: shared by all users */
    AhScopeUser                     /* under LOCALAPPDATA: per user */
} AH_SCOPE;

typedef struct _AH_ENTRY {
    ULONG       EntryId;
    ULONG       ProcessId;
    ULONG       ImagePathHash;
    AH_SCOPE    Scope;
    ULONG       ShimMask;           /* which shims apply */
    ULONG       Hits;
    ULONG64     FirstSeen;
    ULONG64     LastSeen;
    BOOLEAN     Valid;
} AH_ENTRY, *PAH_ENTRY;

typedef struct _AH_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    AH_ENTRY        Entries[AH_MAX_ENTRIES];
    ULONG           EntryCount;
    ULONG           SdbUpdates;
    ULONG           CacheHits;
    ULONG           CacheMisses;
    ULONG           HistoryRecords;     /* what makes this forensic evidence too */
    ULONG           VirtualisedWrites;
    ULONG           ElevatedLaunches;
    BOOLEAN         HeadlessHostAvailable;
    EX_RUNDOWN_REF  Rundown;
} AH_STATE, *PAH_STATE;

static AH_STATE g_Ah;

/* ------------------------------------------------------------------ */
/* Shim decisions                                                    */
/* ------------------------------------------------------------------ */

/*
 * The decision is cached because consulting the SDB on every launch is too slow, and the process history is written as a side effect - which is why a compatibility cache became
 * forensic evidence. Nothing about the program changes; only the world it observes does.
 * GAP: the SDB format and where the cache is persisted.
 */
static NTSTATUS
AhLookupShims(_Inout_ PAH_STATE State, _In_ ULONG ImagePathHash, _In_ ULONG ProcessId,
              _In_ BOOLEAN SdbHasMatch, _Out_ PULONG ShimMask)
{
    ULONG i;

    /* A per-user entry wins over the machine-wide one, so look for it first. */
    for (AH_SCOPE scope = AhScopeUser; scope >= AhScopeMachine; scope--) {
        for (i = 0; i < State->EntryCount; i++) {
            PAH_ENTRY entry = &State->Entries[i];

            if (!entry->Valid || entry->Scope != scope || entry->ImagePathHash != ImagePathHash) {
                continue;
            }
            entry->Hits++;
            entry->LastSeen = 0;
            State->CacheHits++;
            *ShimMask = entry->ShimMask;
            (VOID)g_RegistryMachine;
            return STATUS_SUCCESS;
        }
        if (scope == AhScopeMachine) {
            break;      /* the enum would otherwise wrap: AhScopeMachine is zero */
        }
    }

    State->CacheMisses++;
    if (!SdbHasMatch) {
        *ShimMask = 0;              /* no shim: run the program as it is */
        return STATUS_NOT_FOUND;
    }

    /* A fresh decision: cache it and record the execution, which is the history. */
    if (State->EntryCount >= AH_MAX_ENTRIES) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    PAH_ENTRY entry = &State->Entries[State->EntryCount++];
    RtlZeroMemory(entry, sizeof(*entry));
    entry->EntryId = State->EntryCount;
    entry->ImagePathHash = ImagePathHash;
    entry->ProcessId = ProcessId;
    entry->Scope = AhScopeMachine;
    entry->ShimMask = (1u << AhShimVersionLie);
    entry->Valid = TRUE;
    State->HistoryRecords++;
    *ShimMask = entry->ShimMask;

    (VOID)g_SdbUpdatesKey;
    (VOID)g_ProcessHistory;
    (VOID)g_FileDescPlaceholder;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Virtualisation                                                    */
/* ------------------------------------------------------------------ */

/*
 * The two redirecting shims exist because a program written for XP writes to Program Files and HKLM with no rights to do so. Rather than fail it, the write is sent somewhere it is
 * allowed - per user, where the program cannot tell the difference.
 */
static NTSTATUS
AhRedirectWrite(_Inout_ PAH_STATE State, _In_ ULONG ShimMask, _In_ BOOLEAN IsRegistry,
                _Out_ PBOOLEAN Redirected)
{
    *Redirected = FALSE;

    if (IsRegistry && (ShimMask & (1u << AhShimRegistryVirtualize))) {
        /* HKLM write becomes an HKCU write. */
        *Redirected = TRUE;
        State->VirtualisedWrites++;
        (VOID)g_RegistryMachine;
        return STATUS_SUCCESS;
    }
    if (!IsRegistry && (ShimMask & (1u << AhShimFileVirtualize))) {
        /* Program Files write becomes a VirtualStore write under LOCALAPPDATA. */
        *Redirected = TRUE;
        State->VirtualisedWrites++;
        (VOID)g_LocalAppData;
        (VOID)g_SystemRoot;
        (VOID)g_DosPrefix;
        return STATUS_SUCCESS;
    }
    return STATUS_SUCCESS;
}

/*
 * Elevation is the most consequential shim: a program that assumed it ran as administrator gets asked for elevation on its behalf.
 */
static NTSTATUS
AhElevate(_Inout_ PAH_STATE State, _In_ ULONG ShimMask, _In_ BOOLEAN ConsentGranted)
{
    if (!(ShimMask & (1u << AhShimElevate))) {
        return STATUS_UNSUCCESSFUL;     /* no elevation shim applies */
    }
    if (!ConsentGranted) {
        return STATUS_UNSUCCESSFUL;     /* the user said no, and no shim overrides that */
    }
    State->ElevatedLaunches++;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Hosts and SDB updates                                             */
/* ------------------------------------------------------------------ */

/*
 * A shim may need applying in a session with no interface, which is why there is a headless host as well as the interactive one - compatibility has to reach every session type.
 */
static NTSTATUS
AhSelectHost(_Inout_ PAH_STATE State, _In_ BOOLEAN Interactive)
{
    if (Interactive) {
        (VOID)g_TaskHost;
        return STATUS_SUCCESS;
    }
    if (!State->HeadlessHostAvailable) {
        return STATUS_UNSUCCESSFUL;
    }
    (VOID)g_HeadlessHost;
    return STATUS_SUCCESS;
}

/*
 * SDB updates arrive through this key, which is how a new compatibility fix reaches a machine without a serviced OS update.
 */
static NTSTATUS
AhApplySdbUpdate(_Inout_ PAH_STATE State, _In_ BOOLEAN ManifestedMerge)
{
    if (!ManifestedMerge) {
        return STATUS_UNSUCCESSFUL;
    }
    State->SdbUpdates++;
    (VOID)g_Translation;
    (VOID)g_StringFileInfo;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
AhPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG shimMask = 0;
    BOOLEAN redirected = FALSE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ah, sizeof(g_Ah));
    KeInitializeSpinLock(&g_Ah.Lock);
    ExInitializeRundownProtection(&g_Ah.Rundown);
    g_Ah.HeadlessHostAvailable = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ah.Self = deviceObject;

    /* A program with no cached decision gets the version-lie shim, a registry write is redirected, a headless host is chosen, and an SDB update lands. */
    (VOID)AhLookupShims(&g_Ah, 0x1234, 4321, TRUE, &shimMask);
    (VOID)AhRedirectWrite(&g_Ah, (1u << AhShimRegistryVirtualize), TRUE, &redirected);
    (VOID)AhSelectHost(&g_Ah, FALSE);
    (VOID)AhApplySdbUpdate(&g_Ah, TRUE);
    (VOID)AhElevate(&g_Ah, (1u << AhShimElevate), FALSE);   /* refused: no consent */

    /* The SDB format, the cache persistence and the compatibility engine protocol are GAPs: the AppCompat headers are not in this header set, so they are recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = AhPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = AhPassThrough;
    return STATUS_SUCCESS;
}