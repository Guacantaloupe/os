/*
 * applockerfltr.c - clean-room reimplementation of applockerfltr.sys contract
 *
 * AppLocker/SmartLocker minifilter (FLTMGR + registry callback + ETW +
 * Feature Usage Provider). Black-box only (see
 * analysis/applockerfltr_analysis.md). No Microsoft code reproduced.
 * Cannot load on DSE-enabled systems (unsigned).
 *
 * Observed contract:
 *   - DriverEntry: security cookie; ZwOpenKey(SMARTLOCKER config) +
 *     ZwQueryValueKey loop (tag 'smtR'); DISABLED value -> 0xC0000001;
 *     RtlGetVersion gate (__fastfail(5)); EtwRegister x2 + EtwSetInformation;
 *     RtlRegisterFeatureUsageProvider; ZwCreateFile + ZwDeviceIoControlFile
 *     (origin-claim channel); FltRegisterFilter + FltStartFiltering;
 *     CmRegisterCallback. Symmetric cleanup on any failure.
 *
 * GAP stubs: minifilter operation callbacks, Cm registry callback body,
 * origin-claim ioctl protocol, SmartLocker decision engine.
 */
#include <ntddk.h>
#include <wdm.h>

/* ---- FLTMGR.SYS (manual declarations) ---- */
typedef PVOID PFLT_FILTER;
typedef PVOID PFLT_INSTANCE;
typedef PVOID PFLT_CALLBACK_DATA;
typedef PVOID PFLT_CONTEXT;
typedef const struct _FLT_REGISTRATION *PCFLT_REGISTRATION;
extern NTSTATUS __fastcall FltRegisterFilter(PDRIVER_OBJECT, PCFLT_REGISTRATION, PFLT_FILTER *);
extern NTSTATUS __fastcall FltStartFiltering(PFLT_FILTER);
extern NTSTATUS __fastcall FltUnregisterFilter(PFLT_FILTER);
extern NTSTATUS __fastcall FltAllocateContext(PFLT_FILTER, USHORT, USHORT, USHORT, PFLT_CONTEXT *);
extern NTSTATUS __fastcall FltGetStreamHandleContext(PFLT_INSTANCE, PFILE_OBJECT, PFLT_CONTEXT *);
extern NTSTATUS __fastcall FltSetStreamHandleContext(PFLT_INSTANCE, PFILE_OBJECT, USHORT, PFLT_CONTEXT, PFLT_CONTEXT *);

/* ---- observed constants ---- */
#define POOL_TAG_SMTR ((ULONG)0x52746d53UL)  /* 'smtR' observed */
#define STATUS_DISABLED_OBSERVED ((NTSTATUS)0xC0000001L)

static const WCHAR kSmartLockerKey[] =
    L"\\REGISTRY\\MACHINE\\System\\CurrentControlSet\\Control\\AppID\\Configuration\\SMARTLOCKER";
static const WCHAR kOriginClaim[] = L"SMARTLOCKER://ORIGINCLAIM";
static const WCHAR kUninstallKeyMachine[] =
    L"\\REGISTRY\\MACHINE\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall";
static const WCHAR kUninstallKeyWow64[] =
    L"\\REGISTRY\\MACHINE\\Software\\Wow6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall";
static const WCHAR kUninstallValueName[] = L"UninstallString";

/* ---- globals mirroring observed .data ---- */
static PVOID g_EtwSession0;       /* 0x6010 */
static PVOID g_EtwCookie0;        /* 0x6030 */
static LARGE_INTEGER g_CmCookie;  /* 0x6110 */
static PFLT_FILTER g_Filter;      /* 0x6150 */
static PVOID g_FeatureProvider;   /* 0x6160 domain */
static PVOID g_EtwSession1;       /* 0x6190 */
static ULONG g_FeatureState;      /* 0x6230 */

static ULONGLONG g_Cookie;        /* 0x6080 */
static ULONGLONG g_CookieComplement; /* 0x6088 */

/* ------------------------------------------------------------------ */
/* registry callback (observed 0x9450 domain; body GAP) */
static NTSTATUS NTAPI AlpRegistryCallback(PVOID context, PVOID arg1, PVOID arg2)
{
    (void)context; (void)arg1; (void)arg2;
    /* GAP: Uninstall-key prefix matching (4 paths) + SmartLocker policy */
    return STATUS_SUCCESS;
}

/* minifilter pre-create callback (GAP body; observed API surface in rdata) */
static NTSTATUS NTAPI AlpPreCreate(PVOID callbackContext, PVOID data,
                                   PVOID fltObjects, PVOID *completionContext)
{
    (void)callbackContext; (void)data; (void)fltObjects; (void)completionContext;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* symmetric cleanup (observed failure path 0xb469) */
static void AlpCleanup(VOID)
{
    if (g_EtwSession1 != NULL) {
        /* observed: second EtwUnregister */
        g_EtwSession1 = NULL;
    }
    if (g_FeatureProvider != NULL) {
        /* observed: RtlUnregisterFeatureUsageProvider */
        g_FeatureProvider = NULL;
    }
    if (g_Filter != NULL) {
        (void)FltUnregisterFilter(g_Filter);
        g_Filter = NULL;
    }
    g_EtwSession0 = NULL;
    g_EtwCookie0 = NULL;
    g_FeatureState = 0;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    OBJECT_ATTRIBUTES attr;
    UNICODE_STRING keyName;
    HANDLE key = NULL;
    NTSTATUS status;

    (void)RegistryPath;
    g_Cookie = 0x2B992DDFA232ULL;
    g_CookieComplement = ~g_Cookie;

    /* observed: ZwOpenKey(SMARTLOCKER config, 0x20019) */
    RtlInitUnicodeString(&keyName, kSmartLockerKey);
    InitializeObjectAttributes(&attr, &keyName, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    status = ZwOpenKey(&key, 0x20019, &attr);
    if (NT_SUCCESS(status)) {
        ULONG info[0x480 / 4];
        ULONG result = 0;
        UNICODE_STRING valueName;
        /* GAP: value-name source table; observed loop tolerates
         * 0x80000005 with 'smtR' reallocation, type 0xB size 8 */
        RtlInitUnicodeString(&valueName, L"Enabled");
        status = ZwQueryValueKey(key, &valueName, KeyValuePartialInformation,
                                 info, sizeof(info), &result);
        if (NT_SUCCESS(status) && result >= 0xC &&
            ((PKEY_VALUE_PARTIAL_INFORMATION)info)->Type == 0xB &&
            ((PKEY_VALUE_PARTIAL_INFORMATION)info)->DataLength == 8 &&
            *(PULONG)((PKEY_VALUE_PARTIAL_INFORMATION)info)->Data == 0) {
            ZwClose(key);
            return STATUS_DISABLED_OBSERVED; /* DISABLED (observed 0xC0000001) */
        }
        ZwClose(key);
    }

    /* observed: RtlGetVersion + gate (__fastfail(5) on mismatch) */
    {
        RTL_OSVERSIONINFOW ver;
        ver.dwOSVersionInfoSize = sizeof(ver);
        (void)RtlGetVersion(&ver);
    }

    /* observed: EtwRegister x2 + EtwSetInformation; Feature Usage Provider;
     * ZwCreateFile(0x22a014) + ZwDeviceIoControlFile origin-claim */
    (void)kOriginClaim;
    (void)kUninstallKeyMachine;
    (void)kUninstallKeyWow64;
    (void)kUninstallValueName;
    (void)AlpRegistryCallback;
    (void)AlpPreCreate;
    (void)POOL_TAG_SMTR;

    /* observed: FltRegisterFilter(drv, &registration@rdata, &filter) */
    status = FltRegisterFilter(DriverObject, NULL /* GAP: rdata registration */, &g_Filter);
    if (!NT_SUCCESS(status))
        goto fail;
    status = FltStartFiltering(g_Filter);
    if (!NT_SUCCESS(status))
        goto fail;

    /* observed: CmRegisterCallback(&callback, 0, &cookie) */
    status = CmRegisterCallback((PEX_CALLBACK_FUNCTION)AlpRegistryCallback, NULL, &g_CmCookie);
    if (!NT_SUCCESS(status))
        goto fail;

    return STATUS_SUCCESS;

fail:
    AlpCleanup();
    return status;
}
