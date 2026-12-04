/*
 * npsvctrig.c — Clean-room C reimplementation of Microsoft's npsvctrig.sys
 *               (Network Service Triggers)
 *
 * Methodology: import table + string table driven. No Microsoft source or
 * decompiler output used. Evidence: ../../analysis/npsvctrig_analysis.md
 *
 * What the driver is: it watches named-pipe activity and starts (or cancels the
 * start of) network services after a configured timeout. The string table gives
 * the configuration and the two identifiers:
 *
 *     \Registry\Machine\Software\Microsoft\Windows\CurrentVersion\
 *         NetworkServiceTriggers\Config\NamedPipeTimeout
 *     {bc90d167-9470-4139-a9ba-be0bbbf5b74d}
 *     {1f81d131-3fac-4537-9e0c-7e7b0c2f4b55}
 *
 * and the imports show the mechanism: ZwOpenKey/ZwQueryValueKey for the timeout,
 * KeCancelTimer/timer services for the deferred start, RtlCompareMemory for the
 * pipe-name matching, EtwRegister/IoWMIRegistrationControl for diagnostics, and
 * the Wil feature-usage pair for staged rollout.
 *
 * Documented gaps (marked inline):
 *  - Which of the two GUIDs is the ETW/WMI provider and which is the device or
 *    interface identity.
 *  - Where the named-pipe activity is observed from.
 *  - What the timeout expiry actually does (start service vs cancel pending).
 *  - The ETW event layout.
 */

#include <ddk/ntddk.h>

#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define NP_POOL_TAG 0x7653704eu   /* 'nPsv' */
#define NP_TIMEOUT_DEFAULT 5000u  /* ms, provisional */

/* Observed configuration location and the two identifiers. */
static const WCHAR g_ConfigKey[] =
    L"\\Registry\\Machine\\Software\\Microsoft\\Windows\\CurrentVersion\\NetworkServiceTriggers\\Config";
static const WCHAR g_ValueTimeout[] = L"NamedPipeTimeout";

static const GUID g_TriggerProviderGuid =
    { 0xbc90d167, 0x9470, 0x4139, { 0xa9, 0xba, 0xbe, 0x0b, 0xbb, 0xf5, 0xb7, 0x4d } };
static const GUID g_TriggerInterfaceGuid =
    { 0x1f81d131, 0x3fac, 0x4537, { 0x9e, 0x0c, 0x7e, 0x7b, 0x0c, 0x2f, 0x4b, 0x55 } };

typedef struct _NP_STATE {
    KTIMER          TriggerTimer;   /* KeCancelTimer / KeSetTimer */
    KDPC            TriggerDpc;
    ULONG           NamedPipeTimeout;
    ULONGLONG       EtwHandle;
    BOOLEAN         Armed;
} NP_STATE, *PNP_STATE;

static NP_STATE g_NpTrigger;

/* ------------------------------------------------------------------ */
/* Configuration                                                       */
/* ------------------------------------------------------------------ */

static ULONG
NpQueryTimeout(VOID)
{
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING keyName;
    UNICODE_STRING value;
    HANDLE key = NULL;
    UCHAR buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buffer;
    ULONG length = 0;
    ULONG result = NP_TIMEOUT_DEFAULT;

    RtlInitUnicodeString(&keyName, (PWSTR)g_ConfigKey);
    InitializeObjectAttributes(&attributes, &keyName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&key, KEY_READ, &attributes))) {
        return result;
    }
    RtlInitUnicodeString(&value, (PWSTR)g_ValueTimeout);
    if (NT_SUCCESS(ZwQueryValueKey(key, &value, KeyValuePartialInformation,
                                   info, sizeof(buffer), &length)) &&
        info->Type == REG_DWORD && info->DataLength >= sizeof(ULONG)) {
        result = *(PULONG)info->Data;
    }
    ZwClose(key);
    return result;
}

/* ------------------------------------------------------------------ */
/* Timer                                                               */
/* ------------------------------------------------------------------ */

static VOID
NpTriggerDpc(_In_ PKDPC Dpc, _In_opt_ PVOID Context, _In_opt_ PVOID Arg1, _In_opt_ PVOID Arg2)
{
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);

    /* GAP: the actual trigger (start the network service / complete a pending
     * request). Only the timer-driven shape is recovered. */
    g_NpTrigger.Armed = FALSE;
}

/* Arm the deferred trigger; a new pipe event re-arms it (KeCancelTimer first,
 * which is why the import is present). */
static VOID
NpArmTrigger(VOID)
{
    LARGE_INTEGER due;

    if (g_NpTrigger.Armed) {
        (VOID)KeCancelTimer(&g_NpTrigger.TriggerTimer);
    }
    due.QuadPart = -((LONGLONG)g_NpTrigger.NamedPipeTimeout * 10000);
    KeSetTimer(&g_NpTrigger.TriggerTimer, due, &g_NpTrigger.TriggerDpc);
    g_NpTrigger.Armed = TRUE;
}

/* ------------------------------------------------------------------ */
/* Pipe-name matching (RtlCompareMemory)                               */
/* ------------------------------------------------------------------ */

static BOOLEAN
NpPipeNameMatches(_In_ const UCHAR *Observed, _In_ ULONG ObservedLength,
                  _In_ const UCHAR *Expected, _In_ ULONG ExpectedLength)
{
    if (Observed == NULL || Expected == NULL) {
        return FALSE;
    }
    if (ObservedLength != ExpectedLength) {
        return FALSE;
    }
    return (RtlCompareMemory(Observed, Expected, ExpectedLength) == ExpectedLength) ?
           TRUE : FALSE;
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                         */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(DriverObject);
    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_NpTrigger, sizeof(g_NpTrigger));
    g_NpTrigger.NamedPipeTimeout = NpQueryTimeout();

    KeInitializeTimer(&g_NpTrigger.TriggerTimer);
    KeInitializeDpc(&g_NpTrigger.TriggerDpc, NpTriggerDpc, &g_NpTrigger);

    /* Keep the recovered pieces reachable: the identifiers, the matching helper
     * and the arming path are the driver's observable behaviour. */
    (VOID)&g_TriggerProviderGuid;
    (VOID)&g_TriggerInterfaceGuid;
    (VOID)&NpPipeNameMatches;
    (VOID)&NpArmTrigger;
    return STATUS_SUCCESS;
}