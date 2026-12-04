/*
 * ksecdd.c — Clean-room C reimplementation of Microsoft's ksecdd.sys
 *             ("Kernel Security Support Provider Interface")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Kernel Security Support Provider Interface"; three
 *    DLLs - ntoskrnl, HAL and msrpc.
 * 2. This is the most-imported dependency in the whole project: at least eight
 *    drivers analysed here import it, and the NUMBER of imports says what each of
 *    them is doing:
 *      storport  17  (SecretAgreement, DeriveKey, GenerateKeyPair) - SED key
 *                    agreement
 *      tcpip      7  (AcceptSecurityContext, InitializeSecurityContextW) - IPsec
 *      filecrypt  -    MSIX data encryption
 *      wof        8  hashing only - compressed-data integrity
 *      classpnp   4  hashing only
 *      rdbss      9  SspiCompareAuthIdentities
 *      dfsc       5  SspiEncodeAuthIdentity
 *      hidbth     7  HID report hashing
 *    Same library, eight different slices.
 * 3. The strings explain the two devices:
 *      \Device\KsecDD - the kernel SSPI device: AUTHENTICATION
 *      \Device\CNG    - Cryptography Next Generation: the algorithm provider, i.e.
 *                       the entry behind BCrypt
 *      lsasspirpc     - THE key string. The kernel cannot implement Kerberos or
 *                       NTLM, so SSPI calls are forwarded by RPC to lsass.exe in
 *                       user mode. Pure hashing and encryption, by contrast, run
 *                       in the kernel and never cross the boundary.
 *    That is exactly why msrpc is imported: authentication crosses the process
 *    boundary, encryption does not.
 *    Negotiate is the default package (Kerberos first, NTLM fallback), and
 *    RSAPUBLICBLOB / ECCPUBLICBLOB / SHA256 are CNG algorithm and key-blob format
 *    names. TELASSERT is a kernel integrity assertion.
 * 4. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The SSPI-to-RPC message format and the security context handles.
 *  - The BCrypt algorithm provider registry.
 *  - The key blob layouts.
 *  - The TELASSERT verification.
 *  - The relationship with the user-mode CNG KSPs.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_NOT_IMPLEMENTED
#define STATUS_NOT_IMPLEMENTED ((NTSTATUS)0xC0000002L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
#ifndef FILE_DEVICE_SECURITY
#define FILE_DEVICE_SECURITY 0x00000048u
#endif

#define KS_POOL_TAG 0x6463736bu   /* 'kscd' */

/* Observed strings. */
static const WCHAR g_KsecDevice[] = L"\\Device\\KsecDD";
static const WCHAR g_CngDevice[] = L"\\Device\\CNG";
static const WCHAR g_RpcEndpoint[] = L"lsasspirpc";
static const WCHAR g_PackageNegotiate[] = L"Negotiate";
static const WCHAR g_BlobRsaPublic[] = L"RSAPUBLICBLOB";
static const WCHAR g_BlobEccPublic[] = L"ECCPUBLICBLOB";
static const WCHAR g_AlgorithmSha256[] = L"SHA256";
static const WCHAR g_TelAssert[] = L"TELASSERT";

/*
 * The split that matters: authentication has to leave the kernel, cryptography
 * does not.
 */
typedef enum _KS_OPERATION_CLASS {
    KsOpAuthenticate = 0,       /* SSPI: goes to lsass.exe over RPC */
    KsOpHash,                   /* BCrypt hash: stays in the kernel */
    KsOpAsymmetric,             /* BCrypt key import/derive: stays in the kernel */
    KsOpSymmetric               /* BCrypt encrypt/decrypt: stays in the kernel */
} KS_OPERATION_CLASS;

typedef struct _KS_DEVICE {
    PDEVICE_OBJECT  Self;
    UNICODE_STRING  Name;
    BOOLEAN         IsCng;              /* \Device\CNG vs \Device\KsecDD */
} KS_DEVICE, *PKS_DEVICE;

typedef struct _KS_STATE {
    KS_DEVICE       Ksec;
    KS_DEVICE       Cng;
    KSPIN_LOCK      Lock;
    ULONG           RpcCallCount;       /* authentication crossing the boundary */
    ULONG           LocalCryptoCount;   /* cryptography staying inside */
    BOOLEAN         RpcEndpointReady;
    EX_RUNDOWN_REF  Rundown;
} KS_STATE, *PKS_STATE;

static KS_STATE g_Ks;

/* ------------------------------------------------------------------ */
/* Where an operation is serviced                                    */
/* ------------------------------------------------------------------ */

/*
 * This function is the whole architecture in one place: an authentication request
 * is an RPC to lsasspirpc, while a hash or cipher request is answered inside the
 * kernel by the CNG provider.
 * GAP: the RPC message format and the security context handles.
 */
static BOOLEAN
KsRequiresUserMode(_In_ KS_OPERATION_CLASS Class)
{
    return (Class == KsOpAuthenticate) ? TRUE : FALSE;
}

static NTSTATUS
KsDispatch(_Inout_ PKS_STATE State, _In_ KS_OPERATION_CLASS Class)
{
    if (KsRequiresUserMode(Class)) {
        if (!State->RpcEndpointReady) {
            return STATUS_NOT_IMPLEMENTED;
        }
        /* GAP: the RPC call to lsasspirpc. */
        State->RpcCallCount++;
        (VOID)g_RpcEndpoint;
        (VOID)g_PackageNegotiate;
        return STATUS_SUCCESS;
    }

    /* Hashes and ciphers are served locally by the CNG device. */
    State->LocalCryptoCount++;
    (VOID)g_AlgorithmSha256;
    (VOID)g_BlobRsaPublic;
    (VOID)g_BlobEccPublic;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Integrity                                                         */
/* ------------------------------------------------------------------ */

/*
 * TELASSERT is a kernel integrity assertion: if the kernel image has been
 * tampered with, this is one of the places that can notice.
 * GAP: what it checks and what it does on failure.
 */
static BOOLEAN
KsIntegrityAssertionHolds(_In_ PKS_STATE State)
{
    UNREFERENCED_PARAMETER(State);
    (VOID)g_TelAssert;
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
KsDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PKS_DEVICE device = (PKS_DEVICE)DeviceObject->DeviceExtension;

    UNREFERENCED_PARAMETER(device);

    /* GAP: the IOCTL set for both devices (SSPI contexts and BCrypt handles). */
    Irp->IoStatus.Status = STATUS_NOT_IMPLEMENTED;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_NOT_IMPLEMENTED;
}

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
    PDEVICE_OBJECT ksecObject = NULL;
    PDEVICE_OBJECT cngObject = NULL;
    UNICODE_STRING ksecName;
    UNICODE_STRING cngName;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ks, sizeof(g_Ks));
    KeInitializeSpinLock(&g_Ks.Lock);
    ExInitializeRundownProtection(&g_Ks.Rundown);
    RtlInitUnicodeString(&ksecName, (PWSTR)g_KsecDevice);
    RtlInitUnicodeString(&cngName, (PWSTR)g_CngDevice);

    /* Authentication device. */
    status = IoCreateDevice(DriverObject, sizeof(KS_DEVICE), &ksecName,
                            FILE_DEVICE_SECURITY, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &ksecObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ks.Ksec.Self = ksecObject;
    g_Ks.Ksec.Name = ksecName;
    g_Ks.Ksec.IsCng = FALSE;
    ksecObject->DeviceExtension = &g_Ks.Ksec;

    /* Cryptography device. */
    status = IoCreateDevice(DriverObject, sizeof(KS_DEVICE), &cngName,
                            FILE_DEVICE_SECURITY, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &cngObject);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(ksecObject);
        return status;
    }
    g_Ks.Cng.Self = cngObject;
    g_Ks.Cng.Name = cngName;
    g_Ks.Cng.IsCng = TRUE;
    cngObject->DeviceExtension = &g_Ks.Cng;

    /* The RPC endpoint is not up until user mode says so; authentication would
     * fail with NOT_IMPLEMENTED until then, which is the honest answer. */
    g_Ks.RpcEndpointReady = FALSE;

    (VOID)KsDispatch(&g_Ks, KsOpAuthenticate);
    (VOID)KsDispatch(&g_Ks, KsOpHash);
    (VOID)KsIntegrityAssertionHolds(&g_Ks);

    DriverObject->MajorFunction[IRP_MJ_CREATE] = KsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = KsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = KsDeviceControl;
    return STATUS_SUCCESS;
}