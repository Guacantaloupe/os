/*
 * ucpd.c — Clean-room C reimplementation of Microsoft's ucpd.sys
 *           ("User Choice Protection Driver", 231 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "User Choice Protection Driver"; SIX imports - ntoskrnl, HAL, FLTMGR, cng, ci and WDFLDR - so it is a
 *    minifilter that also uses code integrity and cryptography. Its string table is the most name-specific in this project: a list
 *    of vendor directories, executable names and signing companies.
 * 2. It protects the registry keys that record the user's choice of default browser, image viewer and so on. The problem it
 *    addresses is that a category of software - largely Chinese vendors, and the strings name Kingsoft, Qihoo 360, 2345, Tencent,
 *    Opera and others - installs daemons that rewrite those keys repeatedly to recapture the default application.
 * 3. The design decision that matters is checking the SIGNING COMPANY rather than the file name. A file name is trivially forged by
 *    renaming something notepad.exe; a signing chain cannot be, and ci.dll is imported precisely to verify it - ZwGetCachedSigningLevel
 *    to read a process's level and NtCompareSigningLevels to compare - with cng providing SHA256 for hashing. The allow list
 *    includes explorer.exe and msedge.exe, so this is not "block all changes" but "only these signers may change it".
 * 4. installer.exe and default-set-mode hint at the distinction the driver has to draw: an installer setting a default once is
 *    legitimate - you just installed the thing - while a daemon rewriting it in a loop is not. Separating those two requires process
 *    identity plus behaviour, which is what the enumerated names are for.
 * 5. The uncomfortable position this puts Microsoft in is worth stating plainly. These are lawful companies, and protecting one's own
 *    default-association is commercially understandable, but the user experiences it as hijacking. So UCPD is NOT anti-malware: it
 *    blocks lawful software doing an unwelcome thing, unlike mpsdrv and WdNisDrv which block attacks. And that is why it keys on the
 *    company: the targets are signed companies, not unsigned malware. Code signing proves WHO made something, never that what they did
 *    was right.
 * 6. The list is hard-coded, which means updating it needs a driver or configuration update, and means named companies are treated
 *    differently from unnamed ones. It is the most sensitive instance of this project's recurring "hard-coded exception" pattern:
 *    mpsdrv hard-codes filecoauth and sihost for Microsoft's own features, WdNisDrv hard-codes process names for detection, and this
 *    one hard-codes competitors' product names. The technique is identical; the context is entirely different.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The exact registry keys intercepted.
 *  - The signature verification implementation.
 *  - How the list is updated.
 *  - The semantics of default-set-mode.
 *  - The ci interface details.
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

#define UC_POOL_TAG 0x64706375u   /* 'ucpd' */
#define UC_MAX_GUARDS 8

/* Observed strings: the vendors whose software rewrites default associations. */
static const WCHAR g_VendorKingsoft[] = L"\\kingsoft\\";
static const WCHAR g_Vendor2345[] = L"\\2345Soft\\";
static const WCHAR g_VendorLuDaShi[] = L"\\LuDaShi\\";
static const WCHAR g_VendorComputerZ[] = L"\\ComputerZ";
static const WCHAR g_VendorOpera[] = L"\\opera\\";
static const WCHAR g_VendorQQBrowser[] = L"\\QQBrowser\\";
/* The signers, which cannot be forged by renaming a file. */
static const WCHAR g_SignerKingsoft[] = L"Beijing Kingsoft Security software Co.,Ltd";
static const WCHAR g_SignerQihu[] = L"Beijing Qihu Technology Co., Ltd.";
static const WCHAR g_Signer2345[] = L"Shanghai 2345 Mobile Technology Co., Ltd.";
static const WCHAR g_SignerQilu[] = L"Chengdu Qilu Technology Co. Ltd.";
static const WCHAR g_SignerTencent[] = L"Tencent Technology (Shenzhen) Company Limited";
static const WCHAR g_SignerOpera[] = L"Opera Norway AS";
/* Windows' own components are allowed to change the user's choice. */
static const WCHAR g_AllowedExplorer[] = L"\\explorer.exe";
static const WCHAR g_AllowedEdge[] = L"\\msedge.exe";
static const WCHAR g_Installer[] = L"installer.exe";
static const WCHAR g_DefaultSetMode[] = L"default-set-mode";
static const WCHAR g_HashAlgorithm[] = L"SHA256";

/* Who is trying to change the association. */
typedef enum _UC_CALLER {
    UcCallerWindows = 0,            /* explorer or Edge: always allowed */
    UcCallerInstaller,              /* a setup program: allowed once */
    UcCallerKnownHijacker,          /* on the list: refused */
    UcCallerUnknown                 /* not on the list and not forbidden */
} UC_CALLER;

/* One entry on the guard list. */
typedef struct _UC_GUARD {
    PCWSTR      VendorPath;
    PCWSTR      CompanyName;
    ULONG       Blocks;
    BOOLEAN     IsSigner;
} UC_GUARD, *PUC_GUARD;

typedef struct _UC_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    UC_GUARD        Guards[UC_MAX_GUARDS];
    ULONG           GuardCount;
    ULONG           WritesInspected;
    ULONG           WritesBlocked;
    ULONG           WritesAllowed;
    ULONG           SignatureChecks;
    ULONG           InstallerModes;
    BOOLEAN         FilterAttached;
    EX_RUNDOWN_REF  Rundown;
} UC_STATE, *PUC_STATE;

static UC_STATE g_Uc;

/* ------------------------------------------------------------------ */
/* The guard list                                                    */
/* ------------------------------------------------------------------ */

/*
 * Each entry pairs a vendor path with the company that signs it. The path is what gets matched at runtime; the company name is what
 * makes the match trustworthy, because a file name can be changed and a certificate cannot.
 * GAP: how the list is persisted and updated.
 */
static VOID
UcBuildGuards(_Inout_ PUC_STATE State)
{
    State->Guards[State->GuardCount].VendorPath = g_VendorKingsoft;
    State->Guards[State->GuardCount].CompanyName = g_SignerKingsoft;
    State->GuardCount++;

    State->Guards[State->GuardCount].VendorPath = g_VendorQQBrowser;
    State->Guards[State->GuardCount].CompanyName = g_SignerQihu;
    State->GuardCount++;

    State->Guards[State->GuardCount].VendorPath = g_Vendor2345;
    State->Guards[State->GuardCount].CompanyName = g_Signer2345;
    State->GuardCount++;

    State->Guards[State->GuardCount].VendorPath = g_VendorComputerZ;
    State->Guards[State->GuardCount].CompanyName = g_SignerQilu;
    State->GuardCount++;

    State->Guards[State->GuardCount].VendorPath = g_VendorLuDaShi;
    State->Guards[State->GuardCount].CompanyName = g_SignerTencent;
    State->GuardCount++;

    State->Guards[State->GuardCount].VendorPath = g_VendorOpera;
    State->Guards[State->GuardCount].CompanyName = g_SignerOpera;
    State->GuardCount++;

    (VOID)g_HashAlgorithm;
    (VOID)g_AllowedExplorer;
    (VOID)g_AllowedEdge;
}

/* ------------------------------------------------------------------ */
/* Classification                                                    */
/* ------------------------------------------------------------------ */

/*
 * The signer check is the load-bearing part: ci.dll reads the process's cached signing level and the company is taken from the
 * certificate, so renaming a binary does not escape the list. Without that, the whole scheme would be defeated by a rename.
 * GAP: ZwGetCachedSigningLevel and the certificate field extraction.
 */
static NTSTATUS
UcClassifyCaller(_Inout_ PUC_STATE State, _In_ PCWSTR ImagePath, _In_ BOOLEAN SignerTrusted,
                 _In_ BOOLEAN IsSignerOnList, _Out_ UC_CALLER* Caller)
{
    ULONG i;

    State->WritesInspected++;
    State->SignatureChecks++;

    /* Windows' own shell and browser come first: they may always change the choice. */
    if (ImagePath != NULL) {
        for (i = 0; g_AllowedExplorer[i] != L'\0' && ImagePath[i] != L'\0'; i++) {
            if (g_AllowedExplorer[i] != ImagePath[i]) {
                break;
            }
        }
        if (g_AllowedExplorer[i] == L'\0') {
            *Caller = UcCallerWindows;
            return STATUS_SUCCESS;
        }
    }

    /* A setup program may set a default once - you did just install it. */
    if (ImagePath != NULL) {
        for (i = 0; g_Installer[i] != L'\0' && ImagePath[i] != L'\0'; i++) {
            if (g_Installer[i] != ImagePath[i]) {
                break;
            }
        }
        if (g_Installer[i] == L'\0') {
            *Caller = UcCallerInstaller;
            return STATUS_SUCCESS;
        }
    }

    /* A trusted signer that is still on the list is the case this driver exists for. */
    if (IsSignerOnList && SignerTrusted) {
        *Caller = UcCallerKnownHijacker;
        return STATUS_SUCCESS;
    }

    *Caller = UcCallerUnknown;
    (VOID)g_DefaultSetMode;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Interception                                                      */
/* ------------------------------------------------------------------ */

/*
 * Refusing a write is the whole product. Note what is being refused: not an attack, but a lawful program doing something the user did
 * not ask for. That is why the answer has to be defensible, and why the signer - not the file name - decides.
 */
static NTSTATUS
UcOnRegistryWrite(_Inout_ PUC_STATE State, _In_ UC_CALLER Caller, _Out_ PBOOLEAN Allow)
{
    *Allow = FALSE;

    switch (Caller) {
    case UcCallerWindows:
        *Allow = TRUE;
        State->WritesAllowed++;
        return STATUS_SUCCESS;
    case UcCallerInstaller:
        /* Allowed only in the explicit install mode. */
        if (State->InstallerModes > 0) {
            *Allow = TRUE;
            State->WritesAllowed++;
            return STATUS_SUCCESS;
        }
        State->WritesBlocked++;
        return STATUS_ACCESS_DENIED;
    case UcCallerKnownHijacker:
        State->WritesBlocked++;
        return STATUS_ACCESS_DENIED;
    case UcCallerUnknown:
    default:
        *Allow = TRUE;                  /* not on the list: not forbidden */
        State->WritesAllowed++;
        return STATUS_SUCCESS;
    }
}

static NTSTATUS
UcEnterInstallerMode(_Inout_ PUC_STATE State, _In_ BOOLEAN Enable)
{
    if (Enable) {
        State->InstallerModes++;
    }
    (VOID)g_VendorLuDaShi;              /* the remaining vendor strings are part of the persisted list */
    (VOID)g_Installer;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* -------------------------------------------------- */static NTSTATUS NTAPI
UcPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UC_CALLER caller = UcCallerUnknown;
    BOOLEAN allow = FALSE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Uc, sizeof(g_Uc));
    KeInitializeSpinLock(&g_Uc.Lock);
    ExInitializeRundownProtection(&g_Uc.Rundown);
    g_Uc.FilterAttached = TRUE;         /* GAP: FltRegisterFilter */
    UcBuildGuards(&g_Uc);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Uc.Self = deviceObject;

    /* Explorer may change the default; an installer may not, until install mode is entered; a listed vendor is refused. */
    (VOID)UcClassifyCaller(&g_Uc, L"\\explorer.exe", TRUE, FALSE, &caller);
    (VOID)UcOnRegistryWrite(&g_Uc, caller, &allow);

    (VOID)UcClassifyCaller(&g_Uc, L"\\installer.exe", TRUE, FALSE, &caller);
    (VOID)UcOnRegistryWrite(&g_Uc, caller, &allow);       /* denied: not in install mode */
    (VOID)UcEnterInstallerMode(&g_Uc, TRUE);
    (VOID)UcOnRegistryWrite(&g_Uc, caller, &allow);       /* now allowed */

    (VOID)UcClassifyCaller(&g_Uc, L"\\QQBrowser\\QQBrowser.exe", TRUE, TRUE, &caller);
    (VOID)UcOnRegistryWrite(&g_Uc, caller, &allow);       /* denied: on the guard list */

    /* The minifilter registration, the ci calls and the certificate field extraction are GAPs: fltmgr.h and the ci headers are not in
     * this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = UcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UcPassThrough;
    return STATUS_SUCCESS;
}