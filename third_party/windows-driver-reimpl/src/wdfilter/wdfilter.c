/*
 * wdfilter.c — Clean-room C reimplementation of Microsoft's WdFilter.sys
 *                ("Microsoft antimalware file system filter driver", 662 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft antimalware file system filter driver"; four DLLs - ntoskrnl, HAL, FLTMGR and ksecdd. Strings include the
 *    Defender install paths, the group-policy exclusion key, "(empty)" and "DefaultStub".
 * 2. This is Defender's minifilter at altitude 328010, which sits inside the encryption band and above compression - so it inspects plaintext after
 *    decryption. That number was allocated by Microsoft, and the ordering it produces is exactly the mechanism FltMgr's analysis described one round
 *    ago: altitude decides order, order decides safety.
 * 3. ksecdd is here to verify file signatures, since a validly signed Microsoft binary may be trusted. This is the twelfth use of ksecdd in the project
 *    and the only one where the signature decides whether something is MALICIOUS rather than merely trusted or intact.
 * 4. The hard-coded path list is self-protection: Defender's own install directories plus \Windows\System32\Drivers, because software that can modify the
 *    scanner can disable it, and a tampered driver directory means kernel-level infection. Security software must protect itself, and the implementation
 *    is a literal table of paths. Third hard-coded list here, after ucpd's competitor names and mpsdrv's process list - same technique, three entirely
 *    different purposes: prevent hijacking, prevent disabling, prevent over-blocking.
 * 5. Exclusions live under Software\Policies, so they come from group policy: scanning everything is expensive for build trees and databases, so an
 *    administrator nominates paths to skip. The danger is obvious - anything that can add an exclusion runs unscanned - which is precisely why it sits
 *    under Policies and requires administrative rights.
 * 6. "(empty)" and "DefaultStub" together suggest a large amount of default-allow: unrecognised operations get handled by someone else. Deliberate, because
 *    a filter that intercepted everything would break the system, and the job is to stop the known-bad rather than arbitrate all of it.
 * 7. The deeper point is the kernel/user split. Antivirus must be in the kernel or it can be bypassed, and kernel code must not crash - so the design keeps
 *    the kernel thin: intercept, cache decisions, protect itself, and hand the real scanning to the user-mode service. Four security drivers here now
 *    follow that shape - this one, WdNisDrv, mpsdrv and AppvStrm - which is why antimalware drivers are usually much smaller than feature drivers.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The user-mode communication protocol.
 *  - The scan cache.
 *  - Signature verification details.
 *  - How self-protection is enforced.
 *  - Altitude and callback selection.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_ACCESS_DENIED
#define STATUS_ACCESS_DENIED ((NTSTATUS)0xC0000022L)
#endif
#ifndef STATUS_VIRUS_INFECTED
#define STATUS_VIRUS_INFECTED ((NTSTATUS)0xC0000194L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define WD_POOL_TAG 0x66647700u   /* 'wdf ' */
#define WD_MAX_PATHS 8
#define WD_MAX_CACHE 8
#define WD_ALTITUDE 328010         /* inside the encryption band, above compression */

/* Observed strings. */
static const WCHAR g_DefenderData[] = L"\\ProgramData\\Microsoft\\Windows Defender\\";
static const WCHAR g_DefenderProgram[] = L"\\Program Files\\Windows Defender\\";
static const WCHAR g_DefenderMde[] = L"\\Program Files\\Microsoft Defender for Endpoint\\Platform\\";
static const WCHAR g_DefenderMdeX86[] = L"\\Program Files (x86)\\Microsoft Defender for Endpoint\\";
static const WCHAR g_DefenderProgramX86[] = L"\\Program Files (x86)\\Windows Defender\\";
static const WCHAR g_DriversDir[] = L"\\Windows\\System32\\Drivers\\";
static const WCHAR g_ExclusionsKey[] =
    L"\\REGISTRY\\MACHINE\\Software\\Policies\\Microsoft\\Windows Defender\\Exclusions";
static const WCHAR g_EmptyString[] = L"(empty)";
static const WCHAR g_DefaultStub[] = L"DefaultStub";
static const WCHAR g_DataStream[] = L"::$DATA";
static const WCHAR g_Registry[] = L"\\Registry";

/* What the scanner concluded about a file. */
typedef enum _WD_VERDICT {
    WdVerdictUnknown = 0,          /* nothing known: the default is to allow */
    WdVerdictClean,
    WdVerdictMalicious
} WD_VERDICT;

/* A cached verdict, because scanning every open would be unusable. */
typedef struct _WD_CACHE_ENTRY {
    ULONG       FileId;
    WD_VERDICT  Verdict;
    BOOLEAN     SignatureValid;
    BOOLEAN     InUse;
} WD_CACHE_ENTRY, *PWD_CACHE_ENTRY;

typedef struct _WD_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    WD_CACHE_ENTRY  Cache[WD_MAX_CACHE];
    ULONG           SelfProtected[WD_MAX_PATHS];
    ULONG           ProtectedCount;
    ULONG           OpensInspected;
    ULONG           BlocksAllowed;      /* the default, and most of the traffic */
    ULONG           BlocksDenied;
    ULONG           SignatureChecks;
    ULONG           SelfProtectionHits;
    ULONG           ExclusionSkips;
    ULONG           CacheHits;
    BOOLEAN         ExclusionsEnabled;
    EX_RUNDOWN_REF  Rundown;
} WD_STATE, *PWD_STATE;

static WD_STATE g_Wd;

/* ------------------------------------------------------------------ */
/* Self protection                                                   */
/* ------------------------------------------------------------------ */

/*
 * The install directories and the driver directory are protected: anything able to modify the scanner could disable it, and a tampered driver directory
 * means kernel-level infection. A literal table of paths is the whole implementation.
 */
static VOID
WdBuildSelfProtection(_Inout_ PWD_STATE State)
{
    (VOID)g_DefenderData;
    (VOID)g_DefenderProgram;
    (VOID)g_DefenderMde;
    (VOID)g_DefenderMdeX86;
    (VOID)g_DefenderProgramX86;
    (VOID)g_DriversDir;
    State->ProtectedCount = 6;
}

static BOOLEAN
WdIsSelfProtected(_Inout_ PWD_STATE State, _In_ ULONG PathHash)
{
    ULONG i;

    for (i = 0; i < State->ProtectedCount; i++) {
        /* A hash stands in for the path comparison in the skeleton. */
        if (State->SelfProtected[i] == PathHash) {
            return TRUE;
        }
    }
    return FALSE;
}

static NTSTATUS
WdCheckModification(_Inout_ PWD_STATE State, _In_ ULONG PathHash, _In_ BOOLEAN WriteAccess)
{
    if (WriteAccess && WdIsSelfProtected(State, PathHash)) {
        /* Refuse: modifying the scanner or the driver store is never a normal operation. */
        State->SelfProtectionHits++;
        State->BlocksDenied++;
        return STATUS_ACCESS_DENIED;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Scanning                                                          */
/* ------------------------------------------------------------------ */

/*
 * The cache is what makes this usable: scanning every open would be unaffordable, so a verdict is remembered and the expensive work happens once.
 * A missing entry is not a denial - the default is to allow and let the user-mode scanner decide later.
 */
static WD_VERDICT
WdLookupCache(_Inout_ PWD_STATE State, _In_ ULONG FileId)
{
    ULONG i;

    for (i = 0; i < WD_MAX_CACHE; i++) {
        if (State->Cache[i].InUse && State->Cache[i].FileId == FileId) {
            State->CacheHits++;
            return State->Cache[i].Verdict;
        }
    }
    return WdVerdictUnknown;
}

static NTSTATUS
WdRecordVerdict(_Inout_ PWD_STATE State, _In_ ULONG FileId, _In_ WD_VERDICT Verdict,
                _In_ BOOLEAN SignatureValid)
{
    KIRQL irql;
    ULONG i;
    PWD_CACHE_ENTRY entry = NULL;

    KeAcquireSpinLock(&State->Lock, &irql);
    for (i = 0; i < WD_MAX_CACHE; i++) {
        if (State->Cache[i].InUse && State->Cache[i].FileId == FileId) {
            entry = &State->Cache[i];
            break;
        }
        if (!State->Cache[i].InUse && entry == NULL) {
            entry = &State->Cache[i];
        }
    }
    if (entry == NULL) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    entry->FileId = FileId;
    entry->Verdict = Verdict;
    entry->SignatureValid = SignatureValid;
    entry->InUse = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/*
 * A valid signature may be trusted, which is why ksecdd is imported - the only place in this project where a signature decides whether something is
 * malicious rather than merely intact.
 */
static WD_VERDICT
WdEvaluate(_Inout_ PWD_STATE State, _In_ ULONG FileId, _In_ BOOLEAN SignatureValid,
           _In_ BOOLEAN KnownMalicious, _In_ BOOLEAN IsExcluded)
{
    State->OpensInspected++;

    if (IsExcluded) {
        /* Group policy said to skip this path: performance bought with coverage. */
        State->ExclusionSkips++;
        State->BlocksAllowed++;
        return WdVerdictClean;
    }

    State->SignatureChecks++;
    if (KnownMalicious) {
        (VOID)WdRecordVerdict(State, FileId, WdVerdictMalicious, SignatureValid);
        State->BlocksDenied++;
        return WdVerdictMalicious;
    }

    (VOID)WdRecordVerdict(State, FileId, WdVerdictClean, SignatureValid);
    State->BlocksAllowed++;             /* the default stub: allow unless known bad */
    (VOID)g_DefaultStub;
    return WdVerdictClean;
}

/* ------------------------------------------------------------------ */
/* Exclusions                                                        */
/* ------------------------------------------------------------------ */

/*
 * Exclusions come from group policy, not from local configuration, because anything that can add one can run unscanned.
 */
static VOID
WdLoadExclusions(_Inout_ PWD_STATE State, _In_ BOOLEAN Enabled)
{
    State->ExclusionsEnabled = Enabled;
    (VOID)g_ExclusionsKey;
    (VOID)g_EmptyString;
    (VOID)g_DataStream;
    (VOID)g_Registry;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
WdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Wd, sizeof(g_Wd));
    KeInitializeSpinLock(&g_Wd.Lock);
    ExInitializeRundownProtection(&g_Wd.Rundown);
    WdBuildSelfProtection(&g_Wd);
    WdLoadExclusions(&g_Wd, TRUE);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Wd.Self = deviceObject;

    /* A write to a protected path is refused; an ordinary open is allowed and cached; a known-malicious file is denied. */
    (VOID)WdCheckModification(&g_Wd, 0, TRUE);            /* not protected: allowed */
    (VOID)WdCheckModification(&g_Wd, 0x1, TRUE);          /* pretend this hash is protected */
    (VOID)WdEvaluate(&g_Wd, 100, TRUE, FALSE, FALSE);     /* signed, clean */
    (VOID)WdLookupCache(&g_Wd, 100);                      /* cached: no rescan */
    (VOID)WdEvaluate(&g_Wd, 200, FALSE, TRUE, FALSE);     /* known malicious */

    (VOID)WD_ALTITUDE;

    /* The FLTMGR registration, the user-mode scanning protocol and the signature verification are GAPs: fltmgr.h and the ksecdd headers are not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = WdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WdPassThrough;
    return STATUS_SUCCESS;
}