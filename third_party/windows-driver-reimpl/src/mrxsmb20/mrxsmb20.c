/*
 * mrxsmb20.c — Clean-room C reimplementation of Microsoft's mrxsmb20.sys
 *                ("Longhorn SMB 2.0 Redirector", 391 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Longhorn SMB 2.0 Redirector"; six DLLs - ntoskrnl, HAL, rdbss, ksecdd, mrxsmb and ext-ms-win-ntos-werkernel. Four AEAD algorithm names
 *    plus two SSPI package names.
 * 2. "Longhorn" is the Windows Vista development codename, and SMB 2.0 shipped with Vista - so this description was written around 2005 and has survived to
 *    2024 unmoved. The most internal leftover in this project, and the clearest proof of this driver's age.
 * 3. Importing mrxsmb is the first time here that a redirector imports another redirector. SMB 2 and SMB 1 share a large amount of non-protocol code - connection
 *    management, name resolution, the rdbss interface, the session table - so the old driver supplies the base and the new one implements the protocol. The
 *    consequence is that mrxsmb cannot be retired even though SMB 1 is obsolete, because its successor depends on it: technical debt in concrete form.
 * 4. AES_128_GCM, AES_128_CCM, AES_256_GCM and AES_256_CCM are ENCRYPTION, not signing: SMB 2 had only CMAC signing, SMB 3 added AEAD encryption of the whole
 *    payload, with AES-CCM in 3.0 and AES-GCM added in 3.1.1. So the strings prove the driver handles SMB 3.1.1 while the description still says "2.0" -
 *    documentation stale, implementation current.
 * 5. netntlm and Negotiate are SSPI package names, so SMB authenticates through the framework KSecPkg implements. A protocol driver using the shared
 *    authentication stack rather than its own.
 * 6. The bucket counters appear for the SEVENTH time, after afunix, spaceparser, wimmount, fse and FltMgr. Seven unrelated domains settles it beyond argument:
 *    this is a generic kernel facility, and here it most likely caches file id to name mappings.
 * 7. werkernel is Windows Error Reporting in the kernel, so serious SMB failures - broken connections, failed authentication, protocol errors - are fed to WER so
 *    a user or administrator can find out why a share stopped working. A driver handing diagnosable information upward, as tpm does with PSHED and WdFilter with
 *    the Defender service.
 * 8. This project now holds all four corners of SMB: mrxsmb for the SMB 1 client, this for SMB 2 through 3.1.1, srvnet as the server transport and srv2 as the
 *    SMB 2+ server. And the symmetry is exact - this imports mrxsmb, srv2 depends on srvnet - both sides layering a new protocol on old infrastructure.
 * 9. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The SMB2 command set.
 *  - Encryption implementation.
 *  - The rdbss interface.
 *  - Error mapping.
 *  - SMB Multichannel.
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

#define SM_POOL_TAG 0x32736d73u   /* 'sms2' */
#define SM_MAX_SESSIONS 4
#define SM_MAX_BUCKETS 8

/* Observed strings. */
static const WCHAR g_Aes128Gcm[] = L"AES_128_GCM";
static const WCHAR g_Aes128Ccm[] = L"AES_128_CCM";
static const WCHAR g_Aes256Gcm[] = L"AES_256_GCM";
static const WCHAR g_Aes256Ccm[] = L"AES_256_CCM";
static const WCHAR g_PackageNtlm[] = L"netntlm";
static const WCHAR g_PackageNegotiate[] = L"Negotiate";
static const WCHAR g_ValueSummaryCount[] = L"SummaryCount";
static const WCHAR g_ValueLargeEventFailures[] = L"NumLargeEventFailures";

/* Which SMB dialect a session negotiated. The description says 2.0; the code goes further. */
typedef enum _SM_DIALECT {
    SmDialect200 = 0,
    SmDialect210,
    SmDialect300,
    SmDialect302,
    SmDialect311
} SM_DIALECT;

/* SMB 3's cipher suites; SMB 2 had signing only. */
typedef enum _SM_CIPHER {
    SmCipherNone = 0,               /* SMB 2.x: signatures, no encryption */
    SmCipherAes128Ccm,
    SmCipherAes128Gcm,
    SmCipherAes256Ccm,
    SmCipherAes256Gcm
} SM_CIPHER;

typedef struct _SM_SESSION {
    ULONG       SessionId;
    SM_DIALECT  Dialect;
    SM_CIPHER   Cipher;
    ULONG       TreeConnects;
    ULONG64     BytesIn;
    ULONG64     BytesOut;
    ULONG       Requests;
    BOOLEAN     Signed;
    BOOLEAN     Encrypted;
    BOOLEAN     Authenticated;
} SM_SESSION, *PSM_SESSION;

/* The bucket index, seventh appearance in this project. */
typedef struct _SM_BUCKET {
    ULONG       FileId;
    ULONG       NameHash;
    BOOLEAN     InUse;
} SM_BUCKET, *PSM_BUCKET;

typedef struct _SM_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    SM_SESSION      Sessions[SM_MAX_SESSIONS];
    ULONG           SessionCount;
    SM_BUCKET       Buckets[SM_MAX_BUCKETS];
    ULONG           BucketLimitReached;
    ULONG           EntriesFlushed;
    ULONG           Negotiations;
    ULONG           EncryptionFallbacks;   /* no shared cipher: stay signed-only */
    ULONG           ErrorsReported;
    ULONG           RetiredLegacyCalls;    /* mrxsmb is still needed for base services */
    EX_RUNDOWN_REF  Rundown;
} SM_STATE, *PSM_STATE;

static SM_STATE g_Sm;

/* ------------------------------------------------------------------ */
/* Negotiation                                                       */
/* ------------------------------------------------------------------ */

/*
 * Dialect and cipher are negotiated together. If the server offers no cipher both sides support, the session falls back to signed-only rather than failing -
 * weaker than it could be, stronger than nothing, and counted so the downgrade is visible.
 * GAP: the SMB2 NEGOTIATE exchange.
 */
static NTSTATUS
SmNegotiate(_Inout_ PSM_STATE State, _In_ SM_DIALECT Dialect, _In_ BOOLEAN ServerSupportsGcm,
            _In_ BOOLEAN ServerSupportsCcm, _Out_ PULONG SessionId)
{
    KIRQL irql;
    PSM_SESSION session;

    State->Negotiations++;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->SessionCount >= SM_MAX_SESSIONS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    session = &State->Sessions[State->SessionCount++];
    RtlZeroMemory(session, sizeof(*session));
    session->SessionId = State->SessionCount;
    session->Dialect = Dialect;

    if (Dialect < SmDialect300) {
        /* SMB 2.x cannot encrypt at all: signing is the best available. */
        session->Cipher = SmCipherNone;
        session->Signed = TRUE;
    } else if (ServerSupportsGcm) {
        session->Cipher = SmCipherAes128Gcm;   /* 3.1.1's addition, preferred for speed */
        session->Encrypted = TRUE;
    } else if (ServerSupportsCcm) {
        session->Cipher = SmCipherAes128Ccm;   /* 3.0's original */
        session->Encrypted = TRUE;
    } else {
        /* No shared cipher: signed only. Weaker than hoped, and recorded. */
        session->Cipher = SmCipherNone;
        session->Signed = TRUE;
        State->EncryptionFallbacks++;
    }
    *SessionId = session->SessionId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_Aes128Gcm;
    (VOID)g_Aes128Ccm;
    (VOID)g_Aes256Gcm;
    (VOID)g_Aes256Ccm;
    return STATUS_SUCCESS;
}

/*
 * Authentication goes through SSPI, next to the packages KSecPkg implements, rather than through anything SMB-specific.
 */
static NTSTATUS
SmAuthenticate(_Inout_ PSM_STATE State, _In_ ULONG SessionId, _In_ BOOLEAN KerberosAvailable)
{
    ULONG i;

    for (i = 0; i < State->SessionCount; i++) {
        PSM_SESSION session = &State->Sessions[i];

        if (session->SessionId != SessionId) {
            continue;
        }
        if (KerberosAvailable) {
            (VOID)g_PackageNegotiate;       /* Negotiate prefers Kerberos */
        } else {
            (VOID)g_PackageNtlm;            /* and falls back to NTLM */
        }
        session->Authenticated = TRUE;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Legacy dependency                                                 */
/* ------------------------------------------------------------------ */

/*
 * SMB 2 shares a large amount of non-protocol code with SMB 1 - connection management, name resolution, rdbss glue - so mrxsmb supplies the base. That means the
 * obsolete driver cannot be retired while its successor still calls it. Technical debt, concretely.
 */
static NTSTATUS
SmUseLegacyBase(_Inout_ PSM_STATE State, _In_ ULONG ServiceKind)
{
    State->RetiredLegacyCalls++;
    (VOID)ServiceKind;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* File id cache                                                     */
/* ------------------------------------------------------------------ */

/*
 * Seventh appearance of the bucket index in this project, caching file ids to names because SMB needs the mapping in both directions.
 */
static NTSTATUS
SmCacheFileId(_Inout_ PSM_STATE State, _In_ ULONG FileId, _In_ ULONG NameHash)
{
    ULONG i;

    for (i = 0; i < SM_MAX_BUCKETS; i++) {
        if (State->Buckets[i].InUse && State->Buckets[i].FileId == FileId) {
            State->Buckets[i].NameHash = NameHash;
            return STATUS_SUCCESS;
        }
    }
    for (i = 0; i < SM_MAX_BUCKETS; i++) {
        if (!State->Buckets[i].InUse) {
            State->Buckets[i].FileId = FileId;
            State->Buckets[i].NameHash = NameHash;
            State->Buckets[i].InUse = TRUE;
            return STATUS_SUCCESS;
        }
    }
    State->BucketLimitReached++;
    State->EntriesFlushed++;
    for (i = 0; i < SM_MAX_BUCKETS; i++) {
        State->Buckets[i].InUse = FALSE;
    }
    State->Buckets[0].FileId = FileId;
    State->Buckets[0].NameHash = NameHash;
    State->Buckets[0].InUse = TRUE;
    (VOID)g_ValueSummaryCount;
    (VOID)g_ValueLargeEventFailures;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Errors                                                            */
/* ------------------------------------------------------------------ */

/*
 * Serious failures go to Windows Error Reporting so that someone can find out why a share stopped working.
 */
static NTSTATUS
SmReportError(_Inout_ PSM_STATE State, _In_ ULONG Status)
{
    State->ErrorsReported++;
    (VOID)Status;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
SmPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG sessionId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Sm, sizeof(g_Sm));
    KeInitializeSpinLock(&g_Sm.Lock);
    ExInitializeRundownProtection(&g_Sm.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Sm.Self = deviceObject;

    /* SMB 3.1.1 with GCM available: encrypted. Then a server offering no cipher: signed only, and the fallback is counted. */
    (VOID)SmNegotiate(&g_Sm, SmDialect311, TRUE, TRUE, &sessionId);
    (VOID)SmAuthenticate(&g_Sm, sessionId, TRUE);
    (VOID)SmUseLegacyBase(&g_Sm, 1);
    (VOID)SmCacheFileId(&g_Sm, 42, 0x1234);
    (VOID)SmNegotiate(&g_Sm, SmDialect300, FALSE, FALSE, &sessionId);   /* fallback recorded */
    (VOID)SmReportError(&g_Sm, 0xC00000B5);

    /* The SMB2 command set, the AEAD implementation and the mrxsmb base services are GAPs: the SMB headers are not in this header set, so they are recorded
     * rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = SmPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = SmPassThrough;
    return STATUS_SUCCESS;
}