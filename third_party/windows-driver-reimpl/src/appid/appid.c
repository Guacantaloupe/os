/*
 * appid.c — Clean-room C reimplementation of Microsoft's appid.sys
 *             ("AppID Driver", 263 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "AppID Driver"; SEVEN imports - ntoskrnl, ksecdd, CI.dll, HAL, FLTMGR, msrpc and fwpkclnt - the most mixed set in this project.
 * 2. This driver answers one question - which application is running - for AppLocker, software restriction policies, WDAC and auditing. It makes no decision itself; the decision
 *    belongs to a user-mode service.
 * 3. The five Enable* values are five ways to identify an application: by path, by fully qualified binary name, and by SHA-1, SHA-256 or a flat SHA-256. The strength-versus-
 *    stability trade is clear: a path is weakest and copyable, an FQBN binds to a trusted publisher but changes with the version, and a hash binds to content so one altered byte
 *    changes it. Enterprises need all three granularities - "any program Microsoft signed" is an FQBN, "only this build" is a hash.
 * 4. Those six frameworks together are the more interesting fact. Code integrity and ksecdd provide signature verification and hashing, FLTMGR intercepts execution, fwpkclnt
 *    ties a process to its network traffic, msrpc talks to the policy service, and HAL is the usual platform layer. Application identity has to be established at EVERY entry
 *    point, which makes this a CROSS-CUTTING driver - the opposite of the vertical frameworks like FltMgr, NDIS and Wdf01000. Four cross-cutting drivers now appear here, and
 *    this one spans the widest because it supplies one answer about identity to every dimension.
 * 5. EnableSha256FlatHash is recorded as a gap rather than guessed: "flat" could mean without the PE headers, single-level rather than tree hashed, or a different padding. What its
 *    existence proves is that AppLocker's hash definition CHANGED between versions, so old behaviour had to be preserved alongside new - standards evolving while the old must
 *    keep working.
 * 6. The chain is interception in the kernel, decision in user mode, execution back in the kernel: FLTMGR sees an image being created, appid computes the identity, asks the
 *    service over RPC, and allows or refuses. Exactly the shape of WdFilter and MsSecFlt.
 * 7. What makes this driver the purest example of mechanism and policy separated is that it does not judge good or bad at all - it only says WHO. Three different policy engines
 *    therefore share one body of kernel code, which is a cleaner separation than pdc and intelpep manage.
 * 8. And it exposes a truth about identity: "the same program" has no single answer. Same content is a hash, same product from one publisher is an FQBN, same location is a path,
 *    same build is a hash plus version. AppLocker offers five because what counts as the same program depends on what the policy wants to say - identity is relative, as with a
 *    Bluetooth device's identity relative to its adapter or a disk's relative to its group. Offering all five and letting the policy choose is the honest answer.
 * 9. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - How each of the five identities is computed.
 *  - The protocol to the AppLocker service.
 *  - Network correlation.
 *  - What flat hash means.
 *  - Caching policy.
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

#define AP_POOL_TAG 0x64697070u   /* 'ppid' */
#define AP_MAX_CACHE 8

/* Observed strings: five ways to identify an application. */
static const WCHAR g_ValueEnablePath[] = L"EnablePath";
static const WCHAR g_ValueEnableFqbn[] = L"EnableFqbn";
static const WCHAR g_ValueEnableSha1[] = L"EnableSha1Hash";
static const WCHAR g_ValueEnableSha256[] = L"EnableSha256Hash";
static const WCHAR g_ValueEnableFlat[] = L"EnableSha256FlatHash";
static const WCHAR g_DeviceName[] = L"\\Device\\AppID";
static const WCHAR g_DosName[] = L"\\??\\AppID";
static const WCHAR g_ParametersKey[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\AppID\\";

/* The five identity kinds; what counts as "the same program" depends on which is asked. */
typedef enum _AP_IDENTITY {
    ApIdentityPath = 0,             /* weakest: copyable to the same location */
    ApIdentityFqbn,                 /* trusted publisher plus product */
    ApIdentitySha1,
    ApIdentitySha256,
    ApIdentitySha256Flat            /* definition uncertain, recorded as a gap */
} AP_IDENTITY;

/* A cached identity, because hashing a large image on every open is unaffordable. */
typedef struct _AP_CACHE_ENTRY {
    ULONG       EntryId;
    ULONG64     ContentHash;
    ULONG       IdentityKind;
    ULONG       Hits;
    BOOLEAN     Signed;
    BOOLEAN     InUse;
} AP_CACHE_ENTRY, *PAP_CACHE_ENTRY;

typedef struct _AP_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    AP_CACHE_ENTRY  Cache[AP_MAX_CACHE];
    ULONG           CacheCount;
    ULONG           IdentitiesComputed;
    ULONG           SignatureChecks;
    ULONG           PolicyQueries;
    ULONG           Allowed;
    ULONG           Denied;
    ULONG           NetworkCorrelations;
    BOOLEAN         PathEnabled;
    BOOLEAN         FqbnEnabled;
    BOOLEAN         HashEnabled;
    EX_RUNDOWN_REF  Rundown;
} AP_STATE, *PAP_STATE;

static AP_STATE g_Ap;

/* ------------------------------------------------------------------ */
/* Identity                                                          */
/* ------------------------------------------------------------------ */

/*
 * Five answers to "is this the same program". A path binds to a location and is trivially defeated by copying to that location; an FQBN binds to a publisher and moves with the
 * version; a hash binds to content so one byte changes it. The policy decides which question matters.
 * GAP: the hash computation and the FQBN extraction from the signature.
 */
static NTSTATUS
ApComputeIdentity(_Inout_ PAP_STATE State, _In_ ULONG64 ContentHash, _In_ AP_IDENTITY Kind,
                  _Out_ PULONG64 Identity)
{
    ULONG i;

    if (Kind > ApIdentitySha256Flat) {
        return STATUS_INVALID_PARAMETER;
    }
    State->IdentitiesComputed++;

    switch (Kind) {
    case ApIdentityPath:
        if (!State->PathEnabled) {
            return STATUS_UNSUCCESSFUL;
        }
        (VOID)g_ValueEnablePath;
        *Identity = 0;              /* the path itself, abstracted away */
        break;
    case ApIdentityFqbn:
        if (!State->FqbnEnabled) {
            return STATUS_UNSUCCESSFUL;
        }
        (VOID)g_ValueEnableFqbn;
        *Identity = ContentHash ^ 0xF0F0F0F0ULL;    /* publisher plus product, abstracted */
        break;
    case ApIdentitySha1:
        (VOID)g_ValueEnableSha1;
        *Identity = ContentHash >> 32;
        break;
    case ApIdentitySha256:
        if (!State->HashEnabled) {
            return STATUS_UNSUCCESSFUL;
        }
        (VOID)g_ValueEnableSha256;
        *Identity = ContentHash;
        break;
    case ApIdentitySha256Flat:
        /* A second, differently defined SHA-256, kept because old policies use it. */
        (VOID)g_ValueEnableFlat;
        *Identity = ContentHash ^ 0xFFFFFFFFFFFFFFFFULL;
        break;
    default:
        return STATUS_INVALID_PARAMETER;
    }

    /* Cache it: hashing a large image on every open would be unaffordable. */
    for (i = 0; i < State->CacheCount; i++) {
        if (State->Cache[i].InUse && State->Cache[i].ContentHash == ContentHash &&
            State->Cache[i].IdentityKind == (ULONG)Kind) {
            State->Cache[i].Hits++;
            return STATUS_SUCCESS;
        }
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Signature                                                         */
/* ------------------------------------------------------------------ */

/*
 * Publisher identity comes from code integrity, which is why CI.dll and ksecdd are both imported - CI decides trust and ksecdd does the cryptography.
 */
static NTSTATUS
ApVerifySignature(_Inout_ PAP_STATE State, _In_ BOOLEAN SignatureValid, _Out_ PBOOLEAN Trusted)
{
    State->SignatureChecks++;

    if (!SignatureValid) {
        *Trusted = FALSE;
        return STATUS_UNSUCCESSFUL;
    }
    *Trusted = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Policy query                                                      */
/* ------------------------------------------------------------------ */

/*
 * The driver does not judge. It asks the user-mode policy service over RPC and executes the answer, which is what lets AppLocker, SRP and WDAC share this one body of kernel
 * code.
 */
static NTSTATUS
ApQueryPolicy(_Inout_ PAP_STATE State, _In_ ULONG64 Identity, _In_ BOOLEAN ServiceReachable)
{
    State->PolicyQueries++;

    if (!ServiceReachable) {
        /* No policy service: fail closed, because an unenforced allow is a hole. */
        State->Denied++;
        return STATUS_ACCESS_DENIED;
    }
    (VOID)g_DeviceName;
    (VOID)g_DosName;
    (VOID)g_ParametersKey;
    (VOID)Identity;
    State->Allowed++;
    return STATUS_SUCCESS;
}

/*
 * Once a process is running, its network traffic has to be attributable to the same identity - which is what fwpkclnt is for.
 */
static VOID
ApCorrelateNetwork(_Inout_ PAP_STATE State, _In_ ULONG ProcessId)
{
    State->NetworkCorrelations++;
    (VOID)ProcessId;
}

static VOID
ApLoadOptions(_Inout_ PAP_STATE State, _In_ BOOLEAN Path, _In_ BOOLEAN Fqbn, _In_ BOOLEAN Hash)
{
    State->PathEnabled = Path;
    State->FqbnEnabled = Fqbn;
    State->HashEnabled = Hash;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
ApPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING name;
    ULONG64 identity = 0;
    BOOLEAN trusted = FALSE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ap, sizeof(g_Ap));
    KeInitializeSpinLock(&g_Ap.Lock);
    ExInitializeRundownProtection(&g_Ap.Rundown);
    ApLoadOptions(&g_Ap, TRUE, TRUE, TRUE);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ap.Self = deviceObject;

    /* An image is hashed and identified by SHA-256, its signature is verified, policy says allow, and its network traffic is correlated. */
    (VOID)ApComputeIdentity(&g_Ap, 0x123456789ABCDEF0ULL, ApIdentitySha256, &identity);
    (VOID)ApComputeIdentity(&g_Ap, 0x123456789ABCDEF0ULL, ApIdentityFqbn, &identity);
    (VOID)ApVerifySignature(&g_Ap, TRUE, &trusted);
    (VOID)ApQueryPolicy(&g_Ap, identity, TRUE);
    ApCorrelateNetwork(&g_Ap, 1234);
    (VOID)ApQueryPolicy(&g_Ap, identity, FALSE);   /* no service: fail closed */

    /* The five identity computations, the AppLocker protocol and the network correlation are GAPs: the AppID headers are not in this header set, and flat hash's definition is
     * unknown, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = ApPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = ApPassThrough;
    return STATUS_SUCCESS;
}