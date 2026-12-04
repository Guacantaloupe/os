/*
 * luafv.c — Clean-room C reimplementation of Microsoft's luafv.sys
 *            ("LUA File Virtualization Filter Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "LUA File Virtualization Filter Driver"; two DLLs -
 *    ntoskrnl and FLTMGR.
 * 2. LUA is the Least-privileged User Account. After Vista introduced UAC, ordinary
 *    users' applications - especially old ones written for XP that assumed they had
 *    administrator rights - still tried to write to C:\Program Files or
 *    C:\Windows, and those writes simply failed. luafv redirects the write to a
 *    per-user location (%LOCALAPPDATA%\VirtualStore\...) and merges it back on read.
 *    The old program believes it succeeded.
 *    This makes a FOURTH redirecting minifilter in this project, after bindflt
 *    (layering), wcifs (containers) and filecrypt (encryption) - but for a different
 *    purpose: privilege compatibility.
 * 3. The strings are the protected-directory list, and note they are REGISTRY VALUE
 *    NAMES (ProgramFilesDir, CommonFilesDir, ProgramData, including the (x86)
 *    variants), not hard-coded paths - so the system drive and the language version
 *    do not matter.
 *    That list also explains the driver's famous limitation: only directories on it
 *    are virtualized. Writing to anything else, C:\Windows\System32 for instance,
 *    still fails for real. That is why some old installers still refuse to work.
 * 4. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - Which operations are virtualized.
 *  - The VirtualStore path construction and the mapping table.
 *  - When the merged read happens.
 *  - Cooperation with UAC elevation.
 *  - The 32/64-bit directory split.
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

#define LV_POOL_TAG 0x7666616cu   /* 'lafv' */
#define LV_MAX_DIRS 16
#define LV_MAX_MAPPINGS 32

/* The protected directories, named by registry value rather than by path. */
typedef struct _LV_PROTECTED {
    PCWSTR  ValueName;              /* ProgramFilesDir, CommonFilesDir, ... */
    PCWSTR  SubPath;                /* NULL when the value IS the path */
    BOOLEAN Wow64;                  /* the "(x86)" variant */
} LV_PROTECTED;

static const LV_PROTECTED g_Protected[] = {
    { L"ProgramFilesDir",         NULL,                        FALSE },
    { L"ProgramFilesDir (x86)",   NULL,                        TRUE  },
    { L"CommonFilesDir",          NULL,                        FALSE },
    { L"CommonFilesDir (x86)",    NULL,                        TRUE  },
    { L"ProgramData",             NULL,                        FALSE },
    /* Sub-directories of the Windows directory that are virtualized too. */
    { L"SystemRoot",              L"\\AppPatch",               FALSE },
    { L"SystemRoot",              L"\\Branding",               FALSE },
    { L"SystemRoot",              L"\\Cluster",                FALSE },
    { L"SystemRoot",              L"\\Cursors",                FALSE },
    { L"SystemRoot",              L"\\DigitalLocker",          FALSE },
    { L"SystemRoot",              L"\\Downloaded Program Files", FALSE },
    { L"SystemRoot",              L"\\Globalization",          FALSE },
    { L"SystemRoot",              L"\\Application Compatibility Scripts", FALSE }
};

/* One redirection: a real path that actually lives in the user's VirtualStore. */
typedef struct _LV_MAPPING {
    WCHAR   RealPath[128];
    WCHAR   StorePath[128];
    BOOLEAN Active;
} LV_MAPPING, *PLV_MAPPING;

typedef struct _LV_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    LV_MAPPING      Mappings[LV_MAX_MAPPINGS];
    ULONG           MappingCount;
    ULONG           RedirectedWrites;
    ULONG           RealDenials;
    BOOLEAN         Enabled;
    EX_RUNDOWN_REF  Rundown;
} LV_STATE, *PLV_STATE;

static LV_STATE g_Lv;

/* ------------------------------------------------------------------ */
/* Matching                                                          */
/* ------------------------------------------------------------------ */

static BOOLEAN
LvContains(_In_ PCWSTR Haystack, _In_ PCWSTR Needle)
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
    return FALSE;
}

/*
 * Only paths under a listed directory are virtualized. Anything else fails for
 * real - which is the documented limit of this whole mechanism.
 * GAP: resolving a registry value name to a path at check time.
 */
static BOOLEAN
LvIsProtectedPath(_In_ PCWSTR Path)
{
    ULONG i;

    if (Path == NULL) {
        return FALSE;
    }

    for (i = 0; i < sizeof(g_Protected) / sizeof(g_Protected[0]); i++) {
        const LV_PROTECTED *entry = &g_Protected[i];

        (VOID)entry->ValueName;     /* the name is resolved elsewhere */

        if (entry->SubPath != NULL && LvContains(Path, entry->SubPath)) {
            return TRUE;
        }
        if (entry->SubPath == NULL && entry->Wow64 && LvContains(Path, L"(x86)")) {
            return TRUE;
        }
        if (entry->SubPath == NULL && !entry->Wow64 &&
            LvContains(Path, L"\\Program Files")) {
            return TRUE;
        }
    }
    return FALSE;
}

/* ------------------------------------------------------------------ */
/* Redirection                                                       */
/* ------------------------------------------------------------------ */

/*
 * An elevated process writes the real path; a normal one is redirected. That is
 * why running an installer "as administrator" is the standard way to make it work.
 * GAP: the VirtualStore path construction.
 */
static NTSTATUS
LvRedirectWrite(_Inout_ PLV_STATE State, _In_ PCWSTR RealPath, _In_ BOOLEAN Elevated,
                _Out_writes_(Capacity) PWSTR StorePath, _In_ ULONG Capacity)
{
    ULONG i;

    if (!State->Enabled) {
        return STATUS_ACCESS_DENIED;
    }
    if (Elevated) {
        return STATUS_SUCCESS;          /* writes the real path, no redirect */
    }
    if (!LvIsProtectedPath(RealPath)) {
        State->RealDenials++;
        return STATUS_ACCESS_DENIED;    /* not on the list: a real denial */
    }

    if (Capacity < 32) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* %LOCALAPPDATA%\VirtualStore + the original path. */
    for (i = 0; i < 20 && L"%LOCALAPPDATA%\\VirtualStore"[i] != L'\0' && i < Capacity - 1; i++) {
        StorePath[i] = L"%LOCALAPPDATA%\\VirtualStore"[i];
    }
    StorePath[i] = L'\0';

    State->RedirectedWrites++;

    (VOID)g_Protected;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Merged read                                                       */
/* ------------------------------------------------------------------ */

/*
 * A read must see BOTH: the virtual store first, then the real file. Without the
 * merge an application would think the file it just wrote had vanished.
 * GAP: the merge order and how directory enumeration combines the two.
 */
static NTSTATUS
LvReadPath(_In_ PLV_STATE State, _In_ PCWSTR RealPath, _Out_ PBOOLEAN PreferStore)
{
    if (RealPath == NULL || PreferStore == NULL) {
        return STATUS_ACCESS_DENIED;
    }

    /* Virtual store wins when it holds a copy. */
    *PreferStore = State->MappingCount > 0 ? TRUE : FALSE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
LvPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    WCHAR storePath[160];
    BOOLEAN preferStore = FALSE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Lv, sizeof(g_Lv));
    KeInitializeSpinLock(&g_Lv.Lock);
    ExInitializeRundownProtection(&g_Lv.Rundown);
    g_Lv.Enabled = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL,
                            FILE_DEVICE_DISK_FILE_SYSTEM, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Lv.Self = deviceObject;

    RtlZeroMemory(storePath, sizeof(storePath));
    (VOID)LvRedirectWrite(&g_Lv,
                          L"\\Device\\HarddiskVolume3\\Program Files\\Old App\\settings.ini",
                          FALSE, storePath, 160);
    (VOID)LvRedirectWrite(&g_Lv,
                          L"\\Device\\HarddiskVolume3\\Windows\\System32\\drivers\\x.sys",
                          FALSE, storePath, 160);
    (VOID)LvReadPath(&g_Lv,
                     L"\\Device\\HarddiskVolume3\\Program Files\\Old App\\settings.ini",
                     &preferStore);

    /* FLTMGR registration is a GAP: fltmgr.h is not in this header set. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = LvPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = LvPassThrough;
    return STATUS_SUCCESS;
}