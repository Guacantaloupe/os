/*
 * uevagentdriver.c — Clean-room C reimplementation of Microsoft's
 *                    UevAgentDriver.sys ("Microsoft User Experience
 *                    Virtualization Agent Driver")
 *
 * Methodology: import table + string table driven. No Microsoft source or
 * decompiler output used. Evidence: ../../analysis/uevagentdriver_analysis.md
 *
 * What the driver is: the kernel side of the UE-V agent. The string table spells
 * the control plane out:
 *
 *     \UevConnectCreateNotifyPort        - filter port for connect/create events
 *     \UevProcessEventPort               - filter port for process events
 *     \REGISTRY\MACHINE\SOFTWARE\Microsoft\UEV\Agent\Configuration
 *         FilterSendMsgTimeout / MaxProcessEventConnections / FilterDebugLevel
 *     \REGISTRY\MACHINE\SOFTWARE\Microsoft\UEV\Agent\Processes\
 *     \REGISTRY\MACHINE\SOFTWARE\Microsoft\UEV\Agent\ShellProcesses\
 *     mavinject.exe                      - App-V injector special case
 *
 * and the imports confirm the mechanism: PsSetCreateProcessNotifyRoutineEx for
 * process events, the RtlCreateAcl + RtlAddAccessAllowedAce +
 * RtlSetDaclSecurityDescriptor trio for the port security, ZwQueryValueKey for
 * configuration, EtwRegister/EtwWriteTransfer for diagnostics, plus a guarded
 * mutex and an executive resource for locking.
 *
 * Documented gaps (marked inline):
 *  - Whether the minifilter registration lives in this image (the import list was
 *    not fully enumerated; fltmgr may be imported further down).
 *  - The port message protocol shared with user mode.
 *  - The RtlVerifyVersionInfo threshold.
 *  - How the process lists are laid out under the two registry keys.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define UEV_POOL_TAG 0x76655555u   /* 'UUev' */
#define UEV_DEBUG_DEFAULT 0

/* Observed strings. */
static const WCHAR g_ConfigKey[] =
    L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\UEV\\Agent\\Configuration";
static const WCHAR g_ProcessKey[] =
    L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\UEV\\Agent\\Processes\\";
static const WCHAR g_ShellProcessKey[] =
    L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\UEV\\Agent\\ShellProcesses\\";
static const WCHAR g_ValueTimeout[] = L"FilterSendMsgTimeout";
static const WCHAR g_ValueMaxConnections[] = L"MaxProcessEventConnections";
static const WCHAR g_ValueDebugLevel[] = L"FilterDebugLevel";
static const WCHAR g_VirtualInjector[] = L"mavinject.exe";

typedef struct _UEV_STATE {
    KGUARDED_MUTEX  Lock;            /* KeInitializeGuardedMutex */
    ERESOURCE       Resource;        /* ExInitializeResourceLite */
    ULONG           SendTimeout;
    ULONG           MaxConnections;
    ULONG           DebugLevel;
    ULONGLONG       EtwHandle;       /* EtwRegister */
    BOOLEAN         NotifyRegistered;
} UEV_STATE, *PUEV_STATE;

static UEV_STATE g_Uev;

/* ------------------------------------------------------------------ */
/* Configuration (ZwQueryValueKey)                                     */
/* ------------------------------------------------------------------ */

static ULONG
UevQueryConfigDword(_In_ PCWSTR ValueName, _In_ ULONG Default)
{
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING keyName;
    UNICODE_STRING value;
    HANDLE key = NULL;
    UCHAR buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buffer;
    ULONG length = 0;
    ULONG result = Default;

    RtlInitUnicodeString(&keyName, (PWSTR)g_ConfigKey);
    InitializeObjectAttributes(&attributes, &keyName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&key, KEY_READ, &attributes))) {
        return Default;
    }
    RtlInitUnicodeString(&value, (PWSTR)ValueName);
    if (NT_SUCCESS(ZwQueryValueKey(key, &value, KeyValuePartialInformation,
                                   info, sizeof(buffer), &length)) &&
        info->Type == REG_DWORD && info->DataLength >= sizeof(ULONG)) {
        result = *(PULONG)info->Data;
    }
    ZwClose(key);
    return result;
}

static VOID
UevLoadConfiguration(VOID)
{
    g_Uev.SendTimeout = UevQueryConfigDword(g_ValueTimeout, 0);
    g_Uev.MaxConnections = UevQueryConfigDword(g_ValueMaxConnections, 8);
    g_Uev.DebugLevel = UevQueryConfigDword(g_ValueDebugLevel, UEV_DEBUG_DEFAULT);
}

/* ------------------------------------------------------------------ */
/* Port security descriptor (GAP)                                      */
/* ------------------------------------------------------------------ */

/*
 * The original builds the communication-port DACL by hand - it imports exactly
 * RtlCreateAcl + RtlAddAccessAllowedAce + RtlSetDaclSecurityDescriptor +
 * RtlLengthSid. The shipped DDK headers expose none of those types
 * (SECURITY_DESCRIPTOR / ACL / ACCESS_ALLOWED_ACE), so the construction is
 * recorded as a GAP rather than approximated; the SID list and access masks
 * were not recovered either.
 */
/* ------------------------------------------------------------------ */
/* Process creation notification                                       */
/* ------------------------------------------------------------------ */

static BOOLEAN
UevIsVirtualInjector(_In_ PCUNICODE_STRING ImageName)
{
    UNICODE_STRING target;

    if (ImageName == NULL || ImageName->Buffer == NULL) {
        return FALSE;
    }
    RtlInitUnicodeString(&target, (PWSTR)g_VirtualInjector);
    return RtlEqualUnicodeString(ImageName, &target, TRUE) ? TRUE : FALSE;
}

/*
 * Process creation callback: filter the image name, consult the per-process
 * registry lists, then notify user mode through \UevProcessEventPort.
 * GAP: the port message layout and the two registry list layouts.
 */
static VOID NTAPI
UevProcessNotify(_In_ PEPROCESS Process, _In_ HANDLE ProcessId,
                 _In_opt_ PPS_CREATE_NOTIFY_INFO CreateInfo)
{
    UNREFERENCED_PARAMETER(Process);

    if (CreateInfo == NULL) {
        return;                     /* process exit */
    }
    if (CreateInfo->ImageFileName == NULL) {
        return;
    }

    KeAcquireGuardedMutex(&g_Uev.Lock);
    if (UevIsVirtualInjector(CreateInfo->ImageFileName)) {
        /* App-V injector: always reported, see the string table. */
        (VOID)ProcessId;
    }
    KeReleaseGuardedMutex(&g_Uev.Lock);
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                         */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);
    UNREFERENCED_PARAMETER(DriverObject);

    KeInitializeGuardedMutex(&g_Uev.Lock);
    (VOID)ExInitializeResourceLite(&g_Uev.Resource);
    UevLoadConfiguration();


    /* GAP: the two communication ports (FltCreateCommunicationPort) are created
     * by the minifilter part of the image, whose import block was not fully
     * enumerated; only the registry/notify side is reproduced here. */
    (VOID)g_ProcessKey;
    (VOID)g_ShellProcessKey;

    status = PsSetCreateProcessNotifyRoutineEx((PVOID)&UevProcessNotify, FALSE);
    if (NT_SUCCESS(status)) {
        g_Uev.NotifyRegistered = TRUE;
    }

    return STATUS_SUCCESS;
}