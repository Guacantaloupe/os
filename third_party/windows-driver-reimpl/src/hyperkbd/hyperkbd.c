/*
 * hyperkbd.c — Clean-room C reimplementation of Microsoft's hyperkbd.sys
 *              (Hyper-V synthetic keyboard driver)
 *
 * Methodology: import table + string table driven. No Microsoft source or
 * decompiler output used. Evidence: ../../analysis/hyperkbd_analysis.md
 *
 * What the driver is: the Hyper-V synthetic keyboard driver. Beyond reporting
 * key codes it implements two crash-dump aids, which the string table states
 * verbatim:
 *
 *     \Registry\Machine\System\CurrentControlSet\Services\kbdclass\Parameters\
 *         KeyboardDataQueueSize                 - match the class driver's queue
 *     \Registry\Machine\System\CurrentControlSet\Services\hyperkbd\Parameters\
 *         CrashOnCtrlScroll                     - Ctrl + double Scroll Lock
 *         Dump1Keys / Dump2Key                  - dump trigger keys
 *     \hyperkbd\crashdump                       - dump device name
 *
 * and the imports confirm the mechanism: KeBugCheckEx for the manual crash,
 * KeInitializeTimer + KeSetTimer + KeInitializeDpc for repeat/debounce, and
 * KfRaiseIrql / KeLowerIrql because the ISR handles keys at DIRQL.
 * RtlQueryRegistryValues reads the parameters (RtlQueryRegistryValuesEx is
 * resolved dynamically).
 *
 * Documented gaps (marked inline):
 *  - The VMBus channel protocol (message format, key code layout).
 *  - The exact Dump1Keys / Dump2Key combinations.
 *  - The timer intervals (repeat rate / debounce).
 *  - What RtlGetVersion gates.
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

#define HK_POOL_TAG 0x6b626b48u   /* 'Hkbk' */

/* Observed registry locations and value names. */
static const WCHAR g_ClassParamsKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\kbdclass\\Parameters";
static const WCHAR g_ParamsKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\hyperkbd\\Parameters";
static const WCHAR g_ValueQueueSize[] = L"KeyboardDataQueueSize";
static const WCHAR g_ValueCrashOnCtrlScroll[] = L"CrashOnCtrlScroll";
static const WCHAR g_ValueDump1Keys[] = L"Dump1Keys";
static const WCHAR g_ValueDump2Key[] = L"Dump2Key";

/* MANUALLY_INITIATED_CRASH - the bugcheck the Ctrl+Scroll hotkey raises. */
#define HK_MANUALLY_INITIATED_CRASH 0x000000E2u

typedef struct _HK_STATE {
    ULONG   KeyboardDataQueueSize;
    ULONG   CrashOnCtrlScroll;
    ULONG   Dump1Keys;
    ULONG   Dump2Key;
    ULONG   CtrlDown;
    ULONG   ScrollLockCount;
    KTIMER  RepeatTimer;        /* KeInitializeTimer */
    KDPC    RepeatDpc;          /* KeInitializeDpc */
} HK_STATE, *PHK_STATE;

static HK_STATE g_HyperKbd;

/* ------------------------------------------------------------------ */
/* Parameter reading (RtlQueryRegistryValues)                          */
/* ------------------------------------------------------------------ */

static ULONG
HkQueryDword(_In_ PCWSTR KeyPath, _In_ PCWSTR ValueName, _In_ ULONG Default)
{
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING keyName;
    UNICODE_STRING value;
    HANDLE key = NULL;
    UCHAR buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buffer;
    ULONG length = 0;
    ULONG result = Default;

    RtlInitUnicodeString(&keyName, (PWSTR)KeyPath);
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
HkLoadParameters(VOID)
{
    /* The queue size comes from the class driver's key so that this driver's
     * buffering matches kbdclass. */
    g_HyperKbd.KeyboardDataQueueSize =
        HkQueryDword(g_ClassParamsKey, g_ValueQueueSize, 0x64);
    g_HyperKbd.CrashOnCtrlScroll =
        HkQueryDword(g_ParamsKey, g_ValueCrashOnCtrlScroll, 0);
    g_HyperKbd.Dump1Keys = HkQueryDword(g_ParamsKey, g_ValueDump1Keys, 0);
    g_HyperKbd.Dump2Key = HkQueryDword(g_ParamsKey, g_ValueDump2Key, 0);
}

/* ------------------------------------------------------------------ */
/* Crash-on-Ctrl-Scroll (KeBugCheckEx)                                 */
/* ------------------------------------------------------------------ */

/*
 * Right Ctrl held + Scroll Lock pressed twice raises MANUALLY_INITIATED_CRASH.
 * GAP: the exact key scan codes and the "right" modifier test are not recovered;
 * the state machine below keeps the observed two-press count.
 */
static VOID
HkHandleKey(_In_ ULONG ScanCode, _In_ BOOLEAN KeyDown)
{
    KIRQL irql;

    irql = KfRaiseIrql(DISPATCH_LEVEL);         /* ISR style handling */

    if (ScanCode == 0x1D) {                     /* Ctrl */
        g_HyperKbd.CtrlDown = KeyDown ? 1 : 0;
        if (!KeyDown) {
            g_HyperKbd.ScrollLockCount = 0;
        }
    } else if (ScanCode == 0x46 && KeyDown) {   /* Scroll Lock */
        if (g_HyperKbd.CtrlDown != 0) {
            g_HyperKbd.ScrollLockCount++;
            if (g_HyperKbd.CrashOnCtrlScroll != 0 &&
                g_HyperKbd.ScrollLockCount >= 2) {
                KeLowerIrql(irql);
                KeBugCheckEx(HK_MANUALLY_INITIATED_CRASH, 0, 0, 0, 0);
                return;
            }
        } else {
            g_HyperKbd.ScrollLockCount = 0;
        }
    }

    KeLowerIrql(irql);
}

/* ------------------------------------------------------------------ */
/* Repeat timer / DPC                                                  */
/* ------------------------------------------------------------------ */

static VOID
HkRepeatDpc(_In_ PKDPC Dpc, _In_opt_ PVOID Context, _In_opt_ PVOID Arg1, _In_opt_ PVOID Arg2)
{
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);

    /* GAP: the repeat rate and the deferred key injection are not recovered. */
    {
        LARGE_INTEGER due;
        due.QuadPart = -10000;          /* 1 ms, provisional */
        KeSetTimer(&g_HyperKbd.RepeatTimer, due, &g_HyperKbd.RepeatDpc);
    }
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                         */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(DriverObject);
    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_HyperKbd, sizeof(g_HyperKbd));
    HkLoadParameters();

    KeInitializeTimer(&g_HyperKbd.RepeatTimer);
    KeInitializeDpc(&g_HyperKbd.RepeatDpc, HkRepeatDpc, &g_HyperKbd);

    /* Keep the key path reachable: it is the driver's distinctive behaviour. */
    (VOID)&HkHandleKey;
    return STATUS_SUCCESS;
}