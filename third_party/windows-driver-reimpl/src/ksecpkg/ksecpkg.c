/*
 * ksecpkg.c — Clean-room C reimplementation of Microsoft's KSecPkg.sys
 *              ("Kernel Security Support Provider Interface Packages", 235 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Kernel Security Support Provider Interface Packages"; four DLLs - ntoskrnl, Kerb3961Kernel, cng and
 *    ksecdd. Its string table is a list of security packages by name and description.
 * 2. Those packages are the kernel side of SSPI: Microsoft Kerberos V1.0, NTLM Security Package, Digest Authentication for Windows,
 *    Schannel, WDigest, NegoExtender, the Unified Security Protocol Provider and the Primitive Provider. So this driver is the set of
 *    security packages available to kernel components - mup, rdbss, tdx, SMB - that need to authenticate.
 * 3. Importing Kerb3961Kernel is the structural detail: Kerberos is the largest and most intricate package, with PKINIT, delegation,
 *    ticket handling and FAST, so it is split into its own driver to be updated separately - and it needs updating often. Big
 *    component carved out for independent servicing, the same reasoning that put the algorithms in symcryptk rather than cng.
 * 4. The crypto stack in this project now reads bottom to top: symcryptk implements algorithms, cng is the provider framework,
 *    ksecdd supplies certificates, hashing and key storage, and ksecpkg implements the authentication PROTOCOLS on top. ci sits beside
 *    it, using cryptography to check signatures without taking part in any authentication protocol.
 * 5. MaxTokenSize is the string with the most operational history. A Kerberos token grows with group membership, and a user in enough
 *    groups exceeds the default 48000 bytes and then simply fails to authenticate - one of the classic Windows domain faults, with a
 *    knowledge-base article devoted to raising it to 65535. This driver is what reads that value, so a famous registry tweak lands
 *    here: a small parameter deciding a large behaviour, like bthmini's event length check.
 * 6. WDigest carries a darker history. In 2012 Mimikatz showed that the legacy Digest implementation cached PLAINTEXT passwords in
 *    LSASS memory, so dumping LSASS yielded passwords rather than hashes. Microsoft disabled it by default afterwards - and the string
 *    is still present, meaning the code remains and is merely not loaded. Another retired-but-present component, like bowser, except
 *    that the consequence of its presence was credential exposure.
 * 7. The architectural trade is worth stating: SSPI lets an application say "authenticate me" without knowing the mechanism, and
 *    Negotiator prefers Kerberos and falls back to NTLM. That convenience is also an attack surface, because forcing the fallback IS
 *    the downgrade attack. Every abstraction layer has a security price, and this one is paid in negotiation.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The kernel SSPI interface.
 *  - Where each package's implementation lives.
 *  - The Kerberos split.
 *  - Token size handling.
 *  - The relationship to LSA.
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

#define KS_POOL_TAG 0x6563736bu   /* 'ksce' */
#define KS_MAX_PACKAGES 8
#define KS_DEFAULT_MAX_TOKEN 48000  /* the default that domain admins raise to 65535 */

/* Observed strings: the package names and their descriptions. */
static const WCHAR g_KerberosName[] = L"Microsoft Kerberos V1.0";
static const WCHAR g_NtlmName[] = L"NTLM Security Package";
static const WCHAR g_DigestName[] = L"Digest Authentication for Windows";
static const WCHAR g_WDigestName[] = L"WDigest";
static const WCHAR g_SchannelName[] = L"Schannel";
static const WCHAR g_NegoExtenderName[] = L"NegoExtender";
static const WCHAR g_UnifiedName[] = L"Microsoft Unified Security Protocol Provider";
static const WCHAR g_PrimitiveName[] = L"Microsoft Primitive Provider";
static const WCHAR g_ValueMaxTokenSize[] = L"MaxTokenSize";
static const WCHAR g_KerberosParamsKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Lsa\\Kerberos\\Parameters";

/* What kind of work a package does, which decides who can use it. */
typedef enum _KS_KIND {
    KsKindAuthentication = 0,       /* Kerberos, NTLM: establishes identity */
    KsKindTransport,                /* Schannel: secures a stream */
    KsKindNegotiator,               /* picks another package */
    KsKindPrimitive                 /* building blocks for the others */
} KS_KIND;

typedef struct _KS_PACKAGE {
    PCWSTR      Name;
    KS_KIND     Kind;
    ULONG       MaxTokenSize;
    ULONG       Usages;
    BOOLEAN     Registered;
    BOOLEAN     LoadedByDefault;    /* WDigest is present but not loaded */
} KS_PACKAGE, *PKS_PACKAGE;

typedef struct _KS_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    KS_PACKAGE      Packages[KS_MAX_PACKAGES];
    ULONG           PackageCount;
    ULONG           Acquires;
    ULONG           Negotiations;
    ULONG           TokenTooBig;    /* the classic domain failure */
    ULONG           Downgrades;     /* Negotiator chose NTLM where Kerberos might have worked */
    EX_RUNDOWN_REF  Rundown;
} KS_STATE, *PKS_STATE;

static KS_STATE g_Ks;

/* ------------------------------------------------------------------ */
/* Packages                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS
KsRegisterPackage(_Inout_ PKS_STATE State, _In_ PCWSTR Name, _In_ KS_KIND Kind,
                  _In_ BOOLEAN Default, _Out_ PULONG PackageIndex)
{
    KIRQL irql;
    PKS_PACKAGE package;

    if (Name == NULL || Kind > KsKindPrimitive) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PackageCount >= KS_MAX_PACKAGES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    package = &State->Packages[State->PackageCount];
    RtlZeroMemory(package, sizeof(*package));
    package->Name = Name;
    package->Kind = Kind;
    package->MaxTokenSize = KS_DEFAULT_MAX_TOKEN;
    package->LoadedByDefault = Default;
    package->Registered = TRUE;
    *PackageIndex = State->PackageCount;
    State->PackageCount++;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

static VOID
KsBuildPackages(_Inout_ PKS_STATE State)
{
    ULONG index = 0;

    (VOID)KsRegisterPackage(State, g_KerberosName, KsKindAuthentication, TRUE, &index);
    (VOID)KsRegisterPackage(State, g_NtlmName, KsKindAuthentication, TRUE, &index);
    (VOID)KsRegisterPackage(State, g_DigestName, KsKindAuthentication, FALSE, &index);
    /* WDigest is present in the driver and deliberately not loaded: it cached plaintext passwords in LSASS. */
    (VOID)KsRegisterPackage(State, g_WDigestName, KsKindAuthentication, FALSE, &index);
    (VOID)KsRegisterPackage(State, g_SchannelName, KsKindTransport, TRUE, &index);
    (VOID)KsRegisterPackage(State, g_NegoExtenderName, KsKindNegotiator, TRUE, &index);
    (VOID)KsRegisterPackage(State, g_UnifiedName, KsKindNegotiator, FALSE, &index);
    (VOID)KsRegisterPackage(State, g_PrimitiveName, KsKindPrimitive, TRUE, &index);
}

/* ------------------------------------------------------------------ */
/* Acquire                                                           */
/* ------------------------------------------------------------------ */

/*
 * A caller does not name a mechanism; it asks to authenticate and lets the negotiator decide, which prefers Kerberos and falls back to
 * NTLM. That fallback is exactly where a downgrade attack lives - an attacker who can make Kerberos fail gets NTLM - so the count of
 * downgrades is worth keeping even though the fallback itself is legitimate.
 * GAP: the real kernel SSPI dispatch.
 */
static NTSTATUS
KsAcquire(_Inout_ PKS_STATE State, _In_ PCWSTR PackageName, _In_ ULONG TokenSize,
          _Out_ PULONG PackageIndex)
{
    ULONG i;

    State->Acquires++;

    for (i = 0; i < State->PackageCount; i++) {
        PKS_PACKAGE package = &State->Packages[i];
        ULONG j;

        if (PackageName != NULL) {
            for (j = 0; package->Name[j] != L'\0' && PackageName[j] != L'\0'; j++) {
                if (package->Name[j] != PackageName[j]) {
                    break;
                }
            }
            if (package->Name[j] != L'\0') {
                continue;               /* not the requested package */
            }
        }

        if (!package->LoadedByDefault) {
            return STATUS_NOT_SUPPORTED;    /* present but not offered */
        }
        if (TokenSize > package->MaxTokenSize) {
            /* The classic domain failure: too many group memberships for the token limit. */
            State->TokenTooBig++;
            (VOID)g_ValueMaxTokenSize;
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        package->Usages++;
        *PackageIndex = i;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Negotiation                                                       */
/* ------------------------------------------------------------------ */

/*
 * Kerberos first, NTLM second. The ordering is the security, and the fact that it can be forced is the vulnerability.
 */
static NTSTATUS
KsNegotiate(_Inout_ PKS_STATE State, _In_ BOOLEAN KerberosAvailable, _Out_ PULONG PackageIndex)
{
    State->Negotiations++;

    if (KerberosAvailable) {
        return KsAcquire(State, g_KerberosName, 0, PackageIndex);
    }

    /* Falling back is legitimate and also exactly what a downgrade attack aims for. */
    State->Downgrades++;
    return KsAcquire(State, g_NtlmName, 0, PackageIndex);
}

/* ------------------------------------------------------------------ */
/* Token size                                                        */
/* ------------------------------------------------------------------ */

/*
 * MaxTokenSize lives under LSA\Kerberos\Parameters and defaults to 48000 bytes; a user in enough security groups exceeds it and
 * simply cannot authenticate. One small registry value deciding whether an entire domain login succeeds.
 */
static NTSTATUS
KsSetMaxTokenSize(_Inout_ PKS_STATE State, _In_ ULONG Bytes)
{
    ULONG i;

    if (Bytes < 4096 || Bytes > 0x10000) {
        return STATUS_INVALID_PARAMETER;
    }
    for (i = 0; i < State->PackageCount; i++) {
        if (State->Packages[i].Kind == KsKindAuthentication) {
            State->Packages[i].MaxTokenSize = Bytes;
        }
    }
    (VOID)g_KerberosParamsKey;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
KsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG packageIndex = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ks, sizeof(g_Ks));
    KeInitializeSpinLock(&g_Ks.Lock);
    ExInitializeRundownProtection(&g_Ks.Rundown);
    KsBuildPackages(&g_Ks);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ks.Self = deviceObject;

    /* Kerberos is available: negotiated to it. Then a token too large for the default, then a WDigest request that is refused. */
    (VOID)KsNegotiate(&g_Ks, TRUE, &packageIndex);
    (VOID)KsAcquire(&g_Ks, g_KerberosName, 60000, &packageIndex);   /* over 48000: refused */
    (VOID)KsSetMaxTokenSize(&g_Ks, 65535);
    (VOID)KsAcquire(&g_Ks, g_KerberosName, 60000, &packageIndex);   /* now accepted */
    (VOID)KsAcquire(&g_Ks, g_WDigestName, 0, &packageIndex);        /* present, not loaded */

    /* The LSA interface, the SSPI dispatch table and the Kerberos provider are GAPs: the LSA and SSPI headers are not in this header
     * set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = KsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = KsPassThrough;
    return STATUS_SUCCESS;
}