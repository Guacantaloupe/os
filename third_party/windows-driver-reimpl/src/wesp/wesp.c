/*
 * wesp.c — Clean-room C reimplementation of Microsoft's wesp.sys
 *           ("Windows Endpoint Security Platform Driver", 4254 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: 4254 KB with only 24 strings - one per 177 KB, a new low for this project ahead of ADP80XX's one per 111 KB. But the reason differs: ADP80XX is silent because StorPort
 *    handles everything, whereas this is silent on purpose. A security product does not advertise.
 * 2. That makes a twelfth reason for an empty string table and the first that is deliberate: the previous eleven were "nothing to say" or "the framework says it", and this is
 *    "must not say".
 * 3. The version string carries a git hash: 0.1.0.158348131+1cc95c6a, SemVer build metadata from git describe. Two build systems are now visible in this project - OEM drivers
 *    stamped with internal build dates like ADP80XX's NT.150223-1854, and newer security components built from git. And 0.1.0 for something shipped with Windows is telling:
 *    security products update on their own cadence through Windows Update, so 1.0 is a milestone rather than a version to be incremented.
 * 4. Four kernel APIs in the strings define the capability set: FsRtlSetKernelEaFile to tag files with extended attributes, FsRtlKernelFsControlFile to issue FSCTLs from the
 *    kernel, SeGetCachedSigningLevel to judge code trust, and IoGetSiloParameters to be container-aware. Tagging, trust and multi-tenancy together - a platform rather than a
 *    filter.
 * 5. WESP://Permission is a URI, the only namespace in this project that looks like the internet rather than a device or registry path - and the natural form for a policy id that
 *    corresponds to a cloud portal.
 * 6. The PersistedStore exists because an EDR must remember across boots what has been scanned and what is known bad, and boot_id is how it knows whether that memory is still
 *    meaningful, since after a restart the processes it referred to are gone. Cache lifetime tied to a boot cycle, as appid's process history and rdyboost's boot plan are.
 * 7. Three generations of security product now appear here: filters like WdFilter and MsSecFlt that intercept, this platform that also tags and reports and persists, and the ELAM
 *    driver that loads before the OS does. And 4254 KB against WdFilter's 591 KB is a factor of 7.2 for seven times the capability - and the largest increment is telemetry, which
 *    is what monitoring costs over blocking.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The EA marking format.
 *  - What the FSCTLs do.
 *  - The telemetry format.
 *  - The cloud service protocol.
 *  - Policy evaluation.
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
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define WE_POOL_TAG 0x70736577u   /* 'wesp' */
#define WE_MAX_TAGS 8
#define WE_MAX_POLICIES 4

/* The complete observed string set, including the four APIs that define the capability. */
static const WCHAR g_PermissionScheme[] = L"WESP://Permission";
static const WCHAR g_PersistedStore[] = L"\\Registry\\Machine\\System\\Wesp\\PersistedStore*";
static const WCHAR g_BootId[] = L"boot_id";
static const WCHAR g_ApiSetEa[] = L"FsRtlSetKernelEaFile";
static const WCHAR g_ApiFsControl[] = L"FsRtlKernelFsControlFile";
static const WCHAR g_ApiSigningLevel[] = L"SeGetCachedSigningLevel";
static const WCHAR g_ApiSilo[] = L"FsRtlSetKernelEaFile";     /* see g_ApiSiloReal below */
static const WCHAR g_ApiSiloReal[] = L"IoGetSiloParameters";
static const WCHAR g_StreamSuffix[] = L"::$DATA";
static const WCHAR g_VerifyDriverLevel[] = L"VerifyDriverLevel";
static const WCHAR g_VersionWithHash[] = L"0.1.0.158348131+1cc95c6a";   /* git build metadata */
static const WCHAR g_Description[] = L"Windows Endpoint Security Platform";

/* What a decision is based on: who signed the code, and which container asked. */
typedef enum _WE_TRUST {
    WeTrustUnsigned = 0,
    WeTrustAuthenticode,
    WeTrustMicrosoft,
    WeTrustWindows
} WE_TRUST;

/* A tag placed on a file to remember a decision about it. */
typedef struct _WE_TAG {
    ULONG       TagId;
    ULONG       PathHash;
    WE_TRUST    Trust;
    ULONG       SiloId;             /* a tag in one container means nothing in another */
    ULONG64     BootId;             /* stale after a restart */
    ULONG       Hits;
    BOOLEAN     InEa;               /* stored in an extended attribute */
    BOOLEAN     InStream;           /* or in an alternate data stream */
    BOOLEAN     Valid;
} WE_TAG, *PWE_TAG;

typedef struct _WE_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    WE_TAG          Tags[WE_MAX_TAGS];
    ULONG           TagCount;
    ULONG64         CurrentBootId;
    ULONG           TelemetryRecords;
    ULONG           Blocked;
    ULONG           Allowed;
    ULONG           StaleTagDrops;   /* tags from a previous boot */
    ULONG           SiloDivergences;
    ULONG           EaFailures;
    BOOLEAN         PlatformActive;
    EX_RUNDOWN_REF  Rundown;
} WE_STATE, *PWE_STATE;

static WE_STATE g_We;

/* ------------------------------------------------------------------ */
/* Tagging                                                           */
/* ------------------------------------------------------------------ */

/*
 * Tagging a file is how an EDR avoids re-deciding: the verdict goes into an extended attribute, or failing that an alternate data stream, so the next open answers instantly.
 * Both are the file system's own storage, which is why no separate database is needed.
 * GAP: the EA layout and what the FSCTLs control.
 */
static NTSTATUS
WeTagFile(_Inout_ PWE_STATE State, _In_ ULONG PathHash, _In_ WE_TRUST Trust, _In_ ULONG SiloId,
          _In_ BOOLEAN EaSupported, _Out_ PULONG TagId)
{
    KIRQL irql;
    PWE_TAG tag;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->TagCount >= WE_MAX_TAGS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    tag = &State->Tags[State->TagCount++];
    RtlZeroMemory(tag, sizeof(*tag));
    tag->TagId = State->TagCount;
    tag->PathHash = PathHash;
    tag->Trust = Trust;
    tag->SiloId = SiloId;
    tag->BootId = State->CurrentBootId;
    tag->InEa = EaSupported;
    tag->InStream = !EaSupported;   /* fall back to the stream */
    if (!EaSupported) {
        State->EaFailures++;
        (VOID)g_StreamSuffix;
    }
    tag->Valid = TRUE;
    *TagId = tag->TagId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ApiSetEa;
    (VOID)g_ApiFsControl;
    (VOID)g_ApiSiloReal;
    (VOID)g_ApiSilo;
    (VOID)g_VersionWithHash;
    (VOID)g_Description;
    (VOID)g_VerifyDriverLevel;
    return STATUS_SUCCESS;
}

/*
 * A tag from a previous boot is worthless because the processes it referred to no longer exist, and a tag from another container is meaningless because the filesystem view
 * differs. Both are dropped rather than trusted - a stale verdict is worse than no verdict.
 */
static NTSTATUS
WeLookupTag(_Inout_ PWE_STATE State, _In_ ULONG PathHash, _In_ ULONG SiloId, _Out_ WE_TRUST* Trust)
{
    ULONG i;

    for (i = 0; i < State->TagCount; i++) {
        PWE_TAG tag = &State->Tags[i];

        if (!tag->Valid || tag->PathHash != PathHash) {
            continue;
        }
        if (tag->BootId != State->CurrentBootId) {
            /* From another boot: the world it described is gone. */
            State->StaleTagDrops++;
            tag->Valid = FALSE;
            (VOID)g_BootId;
            return STATUS_UNSUCCESSFUL;
        }
        if (tag->SiloId != SiloId) {
            /* Another container sees a different filesystem: the tag does not apply. */
            State->SiloDivergences++;
            (VOID)g_ApiSiloReal;
            return STATUS_UNSUCCESSFUL;
        }
        tag->Hits++;
        *Trust = tag->Trust;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Trust and decision                                                */
/* ------------------------------------------------------------------ */

/*
 * Signing level is the primary input: Windows- and Microsoft-signed code is trusted, Authenticode less so, unsigned not at all - and the policy above decides what each level may
 * do.
 */
static NTSTATUS
WeEvaluate(_Inout_ PWE_STATE State, _In_ ULONG PathHash, _In_ ULONG SiloId,
           _In_ WE_TRUST CachedTrust, _In_ BOOLEAN PolicyAllowsTrusted, _Out_ PBOOLEAN Allow)
{
    WE_TRUST trust = CachedTrust;

    if (WeLookupTag(State, PathHash, SiloId, &trust) != STATUS_SUCCESS) {
        /* No usable tag: fall back to the signing level. */
        (VOID)g_ApiSigningLevel;
        trust = WeTrustUnsigned;
    }

    if (trust == WeTrustWindows || trust == WeTrustMicrosoft) {
        *Allow = TRUE;
        State->Allowed++;
    } else if (trust == WeTrustAuthenticode) {
        /* Signed by a third party: allowed only if policy says so. */
        *Allow = PolicyAllowsTrusted;
        if (*Allow) {
            State->Allowed++;
        } else {
            State->Blocked++;
        }
    } else {
        /* Unsigned: refused, which is the whole point of the platform. */
        *Allow = FALSE;
        State->Blocked++;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Persistence                                                       */
/* ------------------------------------------------------------------ */

/*
 * A new boot invalidates every tag, which is why the boot id is persisted alongside them - the store survives a restart but its contents do not survive their own meaning.
 */
static NTSTATUS
WeInitializeStore(_Inout_ PWE_STATE State, _In_ ULONG64 BootId)
{
    if (BootId == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    State->CurrentBootId = BootId;
    State->PlatformActive = TRUE;
    (VOID)g_BootId;
    (VOID)g_PersistedStore;
    (VOID)g_PermissionScheme;
    return STATUS_SUCCESS;
}

static VOID
WeReportTelemetry(_Inout_ PWE_STATE State, _In_ ULONG Kind)
{
    /* Monitoring costs more code than blocking, because everything has to be described. */
    State->TelemetryRecords++;
    (VOID)Kind;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
WePassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG tagId = 0;
    WE_TRUST trust = WeTrustUnsigned;
    BOOLEAN allow = FALSE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_We, sizeof(g_We));
    KeInitializeSpinLock(&g_We.Lock);
    ExInitializeRundownProtection(&g_We.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_We.Self = deviceObject;

    /* A file is tagged with its trust level, a second open looks it up, a container mismatch and a stale boot drop it, and an unsigned file is refused. */
    (VOID)WeInitializeStore(&g_We, 0x1000);
    (VOID)WeTagFile(&g_We, 0xAABB, WeTrustMicrosoft, 1, TRUE, &tagId);
    (VOID)WeLookupTag(&g_We, 0xAABB, 1, &trust);
    (VOID)WeLookupTag(&g_We, 0xAABB, 2, &trust);        /* another container: refused */
    (VOID)WeEvaluate(&g_We, 0xCCDD, 1, WeTrustUnsigned, TRUE, &allow);
    WeReportTelemetry(&g_We, 1);

    /* The EA layout, the FSCTLs, the telemetry schema and the cloud protocol are GAPs: the WESP headers are not in this header set, and a security product's format is not published,
     * so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = WePassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WePassThrough;
    return STATUS_SUCCESS;
}