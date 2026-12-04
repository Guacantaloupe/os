/*
 * filecrypt.c — Clean-room C reimplementation of Microsoft's filecrypt.sys
 *                ("Windows sandboxing and encryption filter")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Windows sandboxing and encryption filter"; four
 *    DLLs - ntoskrnl, FLTMGR, ksecdd and tbs.sys.
 * 2. The tbs.sys import is the decisive clue: TPM Base Services. Together with
 *    kseccd (keys and certificates) it means this filter encrypts the private data
 *    of PACKAGED applications (MSIX / Store apps) under TPM-backed keys. That is
 *    Windows' application-container data protection.
 * 3. The strings show the input is an application identity document:
 *      User, PackageFamilyName, PackageFullName, PackageFullNameRedirected,
 *      ProductId, PackageSid, TargetNtPath, AppxPackageSidRef.
 *    PackageFamilyName / PackageFullName / ProductId are the three-level app
 *    identity; PackageSid is its AppContainer identity; TargetNtPath is the file to
 *    protect; AppxPackageSidRef with the registry key
 *    Software\Microsoft\Windows\CurrentVersion\Appx\PackageSidRef is a REFERENCE
 *    COUNT on the package SID, so deleting one app cannot delete data that another
 *    app sharing the SID still needs.
 * 4. The long SDDL is worth reading closely:
 *      D:AI(A;OICI;0x1200a9;;;BU) ... (A;ID;FA;;;SY) ...
 *      (A;OICIID;0x1200a9;;;BA)(A;OICIID;0x1200a9;;;LS)(A;OICIID;0x1200a9;;;NS)
 *    AI means inherit-from-parent; OICI means object AND container inherit.
 *    0x1200a9 is FILE_GENERIC_READ | FILE_GENERIC_EXECUTE - read and execute, NO
 *    WRITE. So Users, Administrators, LocalService and NetworkService all get
 *    read-only, while SYSTEM and one NT SERVICE SID (S-1-5-80-...) get FA, full
 *    control. THAT is the sandbox: even an administrator cannot write the protected
 *    data directly; writes must go through the service.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The cipher and the key derivation chain (exactly how TPM is used).
 *  - The protected-path decision rules.
 *  - The complete identity-document parse.
 *  - How the package-SID reference count is persisted.
 *  - Cooperation with AppContainer isolation.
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
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define FC_POOL_TAG 0x72636666u   /* 'ffcr' */
#define FC_MAX_PACKAGES 16

/* Observed strings: the identity document element names. */
static const WCHAR g_XmlUser[] = L"<User>";
static const WCHAR g_XmlPackageFamily[] = L"<PackageFamilyName>";
static const WCHAR g_XmlPackageFull[] = L"<PackageFullName>";
static const WCHAR g_XmlProductId[] = L"<ProductId>";
static const WCHAR g_XmlTargetPath[] = L"TargetNtPath";
static const WCHAR g_ValuePackageSid[] = L"PackageSid";
static const WCHAR g_ValueSidRef[] = L"AppxPackageSidRef";
static const WCHAR g_AppxKey[] =
    L"\\Registry\\Machine\\Software\\Microsoft\\Windows\\CurrentVersion\\Appx";
static const WCHAR g_SidRefKey[] =
    L"\\Registry\\Machine\\Software\\Microsoft\\Windows\\CurrentVersion\\Appx\\PackageSidRef";

/*
 * The access the SDDL grants: FILE_GENERIC_READ | FILE_GENERIC_EXECUTE. No write,
 * for anyone except SYSTEM and the service SID.
 */
#define FC_READ_EXEC_ACCESS 0x1200A9u

typedef struct _FC_PACKAGE {
    WCHAR       PackageFamilyName[64];
    WCHAR       PackageFullName[128];
    ULONG       ReferenceCount;         /* AppxPackageSidRef */
    BOOLEAN     HasSid;
    BOOLEAN     Active;
} FC_PACKAGE, *PFC_PACKAGE;

typedef struct _FC_STATE {
    PDRIVER_OBJECT  Self;
    PVOID           Filter;
    KSPIN_LOCK      Lock;
    FC_PACKAGE      Packages[FC_MAX_PACKAGES];
    ULONG           PackageCount;
    ULONG           ProtectedFileCount;
    EX_RUNDOWN_REF  Rundown;
} FC_STATE, *PFC_STATE;

static FC_STATE g_Fc;

/* ------------------------------------------------------------------ */
/* Identity document                                                 */
/* ------------------------------------------------------------------ */

/*
 * The identity arrives as XML fragments: the element names are in the string table
 * verbatim. Parsing the document is a gap; what is reproduced is the shape of the
 * record it produces and how the package SID reference count is maintained.
 * GAP: the parser and the full element set.
 */
static BOOLEAN
FcContainsElement(_In_ PCWSTR Haystack, _In_ PCWSTR Needle)
{
    ULONG i;
    ULONG j;

    if (Haystack == NULL || Needle == NULL) {
        return FALSE;
    }

    for (i = 0; Haystack[i] != L'\0'; i++) {
        for (j = 0; Needle[j] != L'\0' && Haystack[i + j] == Needle[j]; j++) {
            /* character-wise scan */
        }
        if (Needle[j] == L'\0') {
            return TRUE;
        }
    }

    (VOID)g_XmlUser;
    (VOID)g_XmlPackageFamily;
    (VOID)g_XmlPackageFull;
    (VOID)g_XmlProductId;
    return FALSE;
}

static NTSTATUS
FcAddPackage(_Inout_ PFC_STATE State, _In_ PCWSTR PackageFamilyName)
{
    KIRQL irql;
    PFC_PACKAGE package;
    ULONG i;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PackageCount >= FC_MAX_PACKAGES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    package = &State->Packages[State->PackageCount++];
    RtlZeroMemory(package, sizeof(*package));
    for (i = 0; i < 63 && PackageFamilyName[i] != L'\0'; i++) {
        package->PackageFamilyName[i] = PackageFamilyName[i];
    }
    package->ReferenceCount = 1;        /* AppxPackageSidRef starts at one */
    package->Active = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValuePackageSid;
    (VOID)g_ValueSidRef;
    (VOID)g_AppxKey;
    (VOID)g_SidRefKey;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Reference counting                                                */
/* ------------------------------------------------------------------ */

/*
 * Several packages can share one package SID. Removing one must therefore not drop
 * the data - the reference count decides when the last user is gone.
 */
static BOOLEAN
FcReleasePackage(_Inout_ PFC_STATE State, _In_ PCWSTR PackageFamilyName)
{
    ULONG i;
    ULONG j;
    KIRQL irql;
    BOOLEAN lastReference = FALSE;

    KeAcquireSpinLock(&State->Lock, &irql);
    for (i = 0; i < State->PackageCount; i++) {
        BOOLEAN match = TRUE;

        for (j = 0; j < 63; j++) {
            if (State->Packages[i].PackageFamilyName[j] != PackageFamilyName[j]) {
                match = FALSE;
                break;
            }
            if (PackageFamilyName[j] == L'\0') {
                break;
            }
        }
        if (!match) {
            continue;
        }
        if (State->Packages[i].ReferenceCount > 0) {
            State->Packages[i].ReferenceCount--;
        }
        lastReference = (State->Packages[i].ReferenceCount == 0) ? TRUE : FALSE;
        break;
    }
    KeReleaseSpinLock(&State->Lock, irql);

    return lastReference;
}

/* ------------------------------------------------------------------ */
/* Access model                                                      */
/* ------------------------------------------------------------------ */

/*
 * The SDDL's whole point: read-execute for BU, BA, LS and NS; full control only for
 * SYSTEM and one NT SERVICE SID. So an administrator cannot write protected data
 * directly - the write has to go through the service that holds the key.
 * GAP: mapping a caller to one of those principals.
 */
static BOOLEAN
FcMayWriteProtectedData(_In_ BOOLEAN IsSystem, _In_ BOOLEAN IsServiceSid)
{
    if (IsSystem || IsServiceSid) {
        return TRUE;
    }
    /* Everyone else gets FC_READ_EXEC_ACCESS only. */
    (VOID)FC_READ_EXEC_ACCESS;
    return FALSE;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
FcCreate(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = STATUS_SUCCESS;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (stack->FileObject == NULL) {
        status = STATUS_UNSUCCESSFUL;
    } else {
        /* GAP: decide whether this path belongs to a package and needs
         * encryption, then check the caller against the SDDL model. */
    }

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI
FcPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Fc, sizeof(g_Fc));
    KeInitializeSpinLock(&g_Fc.Lock);
    ExInitializeRundownProtection(&g_Fc.Rundown);
    g_Fc.Self = DriverObject;

    status = IoCreateDevice(DriverObject, 0, NULL,
                            FILE_DEVICE_DISK_FILE_SYSTEM, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    (VOID)FcAddPackage(&g_Fc, L"Contoso.App_8wekyb3d8bbwe");
    (VOID)FcContainsElement(L"<PackageFamilyName>", g_XmlPackageFamily);
    (VOID)FcReleasePackage(&g_Fc, L"Contoso.App_8wekyb3d8bbwe");
    (VOID)FcMayWriteProtectedData(FALSE, FALSE);

    (VOID)g_XmlTargetPath;
    /* FLTMGR registration, and the TBS/ksecdd key path, are gaps: fltmgr.h and
     * tbs.h are not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = FcCreate;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = FcPassThrough;
    return STATUS_SUCCESS;
}