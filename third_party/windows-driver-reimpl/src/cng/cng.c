/*
 * cng.c — Clean-room C reimplementation of Microsoft's cng.sys
 *           ("Kernel Cryptography, Next Generation")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Kernel Cryptography, Next Generation"; three DLLs -
 *    ntoskrnl, HAL and symcryptk.dll.
 * 2. This driver is the implementation behind every BCrypt* call in this project.
 *    ksecdd exposes \Device\CNG; storport, tcpip, wof, classpnp, hidbth and
 *    filecrypt all end up here.
 *    The symcryptk.dll import is the most important fact about it: SymCrypt is
 *    Microsoft's own cryptographic primitive library, built in constant time and
 *    formally verified. The algorithms are NOT in this driver - so of its 960 KB,
 *    very little is mathematics and most is provider framework, blob parsing and
 *    policy.
 * 3. The strings fall into three groups:
 *      algorithms and modes: AES-CMAC, ChainingModeGCM (GCM is AEAD, so modern
 *          authenticated encryption is supported).
 *      blob and object types: OpaqueKeyBlob, KeyDataBlob, ObjectLength,
 *          MultiObjectLength. OpaqueKeyBlob means the provider owns the format and
 *          CNG does not interpret it.
 *      POLICY, which is the interesting part:
 *          ...\Control\Lsa\FipsAlgorithmPolicy   - turning this on restricts the
 *              kernel to FIPS-certified algorithms only.
 *          ...\Control\Cryptography\Configuration, ...\Local and ...\Domain.
 *          Local and Domain are two levels, and the domain level overrides the
 *          local one, so an enterprise can force an algorithm suite fleet-wide.
 * 4. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The algorithm provider registration structure.
 *  - The byte layout of each blob.
 *  - Where the SymCrypt boundary actually falls.
 *  - The FIPS algorithm allow-list.
 *  - Domain policy parsing and precedence.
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
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define CG_POOL_TAG 0x676e6363u   /* 'ccng' */
#define CG_MAX_ALGORITHMS 32

/* Observed strings. */
static const WCHAR g_ValueAlgorithmName[] = L"AlgorithmName";
static const WCHAR g_ValueObjectLength[] = L"ObjectLength";
static const WCHAR g_ValueMultiObjectLength[] = L"MultiObjectLength";
static const WCHAR g_ValueHashOidList[] = L"HashOIDList";
static const WCHAR g_AlgAesCmac[] = L"AES-CMAC";
static const WCHAR g_ModeGcm[] = L"ChainingModeGCM";
static const WCHAR g_BlobOpaque[] = L"OpaqueKeyBlob";
static const WCHAR g_BlobKeyData[] = L"KeyDataBlob";
static const WCHAR g_FipsPolicyKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Lsa\\FipsAlgorithmPolicy";
static const WCHAR g_ConfigLocal[] =
    L"System\\CurrentControlSet\\Control\\Cryptography\\Configuration\\Local";
static const WCHAR g_ConfigDomain[] =
    L"System\\CurrentControlSet\\Control\\Cryptography\\Configuration\\Domain";

/* A chaining mode, of which GCM is the AEAD one. */
typedef enum _CG_MODE {
    CgModeEcb = 0,
    CgModeCbc,
    CgModeCtr,
    CgModeGcm,                  /* authenticated encryption */
    CgModeCmac                 /* AES-CMAC: a MAC, not a cipher mode */
} CG_MODE;

typedef struct _CG_ALGORITHM {
    WCHAR       Name[32];               /* AlgorithmName */
    ULONG       ObjectLength;           /* provider object size */
    ULONG       MultiObjectLength;
    BOOLEAN     FipsApproved;
    BOOLEAN     SupportsGcm;
    BOOLEAN     Registered;
} CG_ALGORITHM, *PCG_ALGORITHM;

typedef struct _CG_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    CG_ALGORITHM    Algorithms[CG_MAX_ALGORITHMS];
    ULONG           AlgorithmCount;
    BOOLEAN         FipsEnabled;
    BOOLEAN         DomainPolicyPresent;
    ULONG           OpenHandleCount;
    EX_RUNDOWN_REF  Rundown;
} CG_STATE, *PCG_STATE;

static CG_STATE g_Cg;

/* ------------------------------------------------------------------ */
/* FIPS gating                                                       */
/* ------------------------------------------------------------------ */

/*
 * With FIPS enabled only certified algorithms are handed out; the rest are simply
 * not found, which is why the failure is NOT_FOUND rather than ACCESS_DENIED.
 */
static BOOLEAN
CgAlgorithmAllowed(_In_ PCG_STATE State, _In_ const CG_ALGORITHM *Algorithm)
{
    if (!State->FipsEnabled) {
        return TRUE;
    }
    return Algorithm->FipsApproved;
}

static NTSTATUS
CgOpenAlgorithm(_Inout_ PCG_STATE State, _In_ PCWSTR Name, _Out_ PULONG Index)
{
    ULONG i;
    KIRQL irql;

    for (i = 0; i < State->AlgorithmCount; i++) {
        ULONG j;
        BOOLEAN match = TRUE;

        for (j = 0; j < 31; j++) {
            if (State->Algorithms[i].Name[j] != Name[j]) {
                match = FALSE;
                break;
            }
            if (Name[j] == L'\0') {
                break;
            }
        }
        if (!match) {
            continue;
        }
        if (!CgAlgorithmAllowed(State, &State->Algorithms[i])) {
            return STATUS_NOT_FOUND;    /* FIPS: not offered at all */
        }
        KeAcquireSpinLock(&State->Lock, &irql);
        State->OpenHandleCount++;
        KeReleaseSpinLock(&State->Lock, irql);
        *Index = i;
        return STATUS_SUCCESS;
    }

    (VOID)g_ValueAlgorithmName;
    return STATUS_NOT_FOUND;
}

/* ------------------------------------------------------------------ */
/* Policy                                                            */
/* ------------------------------------------------------------------ */

/*
 * Two levels of configuration and one override rule: the domain level beats the
 * local one, which is how an enterprise forces an algorithm suite. FIPS is a
 * separate switch under Lsa.
 * GAP: parsing the configuration strings and the precedence details.
 */
static VOID
CgLoadPolicy(_Inout_ PCG_STATE State)
{
    State->FipsEnabled = FALSE;
    State->DomainPolicyPresent = FALSE;

    (VOID)g_FipsPolicyKey;
    (VOID)g_ConfigLocal;
    (VOID)g_ConfigDomain;
    (VOID)g_ValueHashOidList;
}

/* ------------------------------------------------------------------ */
/* Blobs                                                             */
/* ------------------------------------------------------------------ */

/*
 * A blob type decides who owns the layout. OpaqueKeyBlob means the provider owns
 * it and CNG must not look inside; KeyDataBlob is the transparent one that CNG can
 * hand to SymCrypt.
 */
static BOOLEAN
CgBlobIsTransparent(_In_ PCWSTR BlobType)
{
    ULONG i;
    ULONG j;

    for (i = 0; BlobType[i] != L'\0'; i++) {
        for (j = 0; g_BlobKeyData[j] != L'\0' && BlobType[i + j] == g_BlobKeyData[j]; j++) {
            /* character-wise compare */
        }
        if (g_BlobKeyData[j] == L'\0') {
            return TRUE;
        }
    }

    (VOID)g_BlobOpaque;
    (VOID)g_ValueObjectLength;
    (VOID)g_ValueMultiObjectLength;
    return FALSE;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
CgDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the BCrypt/NCrypt IOCTL surface. */
    Irp->IoStatus.Status = STATUS_NOT_FOUND;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_NOT_FOUND;
}

static NTSTATUS NTAPI
CgPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG index = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Cg, sizeof(g_Cg));
    KeInitializeSpinLock(&g_Cg.Lock);
    ExInitializeRundownProtection(&g_Cg.Rundown);

    /* Two representative algorithms: one FIPS approved, one AEAD capable. */
    RtlCopyMemory(g_Cg.Algorithms[0].Name, L"SHA256", sizeof(L"SHA256"));
    g_Cg.Algorithms[0].ObjectLength = 0x100;
    g_Cg.Algorithms[0].MultiObjectLength = 0x200;
    g_Cg.Algorithms[0].FipsApproved = TRUE;
    g_Cg.Algorithms[0].Registered = TRUE;

    RtlCopyMemory(g_Cg.Algorithms[1].Name, L"AES", sizeof(L"AES"));
    g_Cg.Algorithms[1].ObjectLength = 0x200;
    g_Cg.Algorithms[1].MultiObjectLength = 0x400;
    g_Cg.Algorithms[1].FipsApproved = TRUE;
    g_Cg.Algorithms[1].SupportsGcm = TRUE;
    g_Cg.Algorithms[1].Registered = TRUE;
    g_Cg.AlgorithmCount = 2;

    CgLoadPolicy(&g_Cg);

    status = IoCreateDevice(DriverObject, 0, NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Cg.Self = deviceObject;

    (VOID)CgOpenAlgorithm(&g_Cg, L"AES", &index);
    (VOID)CgBlobIsTransparent(g_BlobKeyData);
    (VOID)g_AlgAesCmac;
    (VOID)g_ModeGcm;
    /* The SymCrypt boundary is a gap: symcryptk.dll is linked, not imported as a
     * normal DLL with a documented surface, and this header set has no
     * declaration for it. Recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = CgPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = CgPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = CgDeviceControl;
    return STATUS_SUCCESS;
}