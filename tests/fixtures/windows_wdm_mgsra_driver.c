/*
 * OS-authored fixture for MmGetSystemRoutineAddress minimal model (NOT a
 * third-party Microsoft driver). Statically imports ONLY
 * MmGetSystemRoutineAddress (1 import). DriverEntry dynamically resolves and
 * calls RtlGetVersion and KeGetCurrentIrql through the returned guest function
 * pointers, and checks NULL returns for non-allowlisted, wrong-case and
 * malformed names. Compiled with -mno-sse* for DBT guest execution.
 */

typedef unsigned char UCHAR;
typedef unsigned short USHORT;
typedef unsigned int ULONG;
typedef int NTSTATUS;
typedef unsigned short WCHAR;

typedef struct _UNICODE_STRING_LOCAL {
    USHORT Length;
    USHORT MaximumLength;
    WCHAR *Buffer;
} UNICODE_STRING_LOCAL;

typedef struct _DRIVER_OBJECT_HEAD {
    USHORT Type;
    USHORT Size;
    UCHAR pad[0x68U - 4U];
    void (*DriverUnload)(void *DriverObject);
} DRIVER_OBJECT_HEAD;

_Static_assert(sizeof(UNICODE_STRING_LOCAL) == 16U, "US size");
_Static_assert(__builtin_offsetof(UNICODE_STRING_LOCAL, Buffer) == 8U, "US buf");
_Static_assert(__builtin_offsetof(DRIVER_OBJECT_HEAD, DriverUnload) == 0x68U, "unload off");

__declspec(dllimport) void *MmGetSystemRoutineAddress(
    UNICODE_STRING_LOCAL *SystemRoutineName);

typedef NTSTATUS (*PFN_RTL_GET_VERSION)(void *info);
typedef UCHAR (*PFN_KE_GET_CURRENT_IRQL)(void);

#define ST_SUCCESS 0
#define ST_BAD(stage) return (NTSTATUS)(0xC0B20000UL | (ULONG)(stage))

#define US_LEN(arr) ((USHORT)((sizeof(arr) / sizeof(WCHAR)) - 1U))
#define US_BYTES(arr) ((USHORT)(US_LEN(arr) * 2U))

static WCHAR g_rtl_get_version[] = L"RtlGetVersion";
static WCHAR g_ke_get_current_irql[] = L"KeGetCurrentIrql";
static WCHAR g_wrong1[] = L"rtlgetversion";
static WCHAR g_wrong2[] = L"Rtlgetversion";
static WCHAR g_wrong3[] = L"RtlGetversion";
static WCHAR g_wrong4[] = L"kegetcurrentirql";
static WCHAR g_wrong5[] = L"KeGetCurrentIRQL";
static WCHAR g_bugcheck[] = L"KeBugCheckEx";
static WCHAR g_csh[] = L"__C_specific_handler";
static WCHAR g_etw_wt[] = L"EtwWriteTransfer";
static WCHAR g_etw_si[] = L"EtwSetInformation";
static WCHAR g_etw_r[] = L"EtwRegister";
static WCHAR g_etw_u[] = L"EtwUnregister";
static WCHAR g_sp_init[] = L"StorPortInitialize";
static WCHAR g_sp_busy[] = L"StorPortDeviceBusy";
static WCHAR g_zw_open[] = L"ZwOpenKey";
static WCHAR g_rtl_init[] = L"RtlInitUnicodeString";
static WCHAR g_rtl_qrv[] = L"RtlQueryRegistryValuesEx";
static WCHAR g_self_name[] = L"MmGetSystemRoutineAddress";
static WCHAR g_long_str[100];
static WCHAR g_a_unit[] = { 'A' };
static WCHAR * volatile g_reloc_anchor = g_rtl_get_version;

static void make_us(UNICODE_STRING_LOCAL *us, WCHAR *buf, USHORT bytes) {
    us->Length = bytes;
    us->MaximumLength = (USHORT)(bytes + 2U);
    us->Buffer = buf;
}

static void wr32(UCHAR *p, ULONG v) {
    p[0] = (UCHAR)v; p[1] = (UCHAR)(v >> 8); p[2] = (UCHAR)(v >> 16); p[3] = (UCHAR)(v >> 24);
}
static ULONG rd32(const UCHAR *p) {
    return (ULONG)p[0] | ((ULONG)p[1] << 8) | ((ULONG)p[2] << 16) | ((ULONG)p[3] << 24);
}

static int resolves_null(WCHAR *buf, USHORT bytes) {
    UNICODE_STRING_LOCAL us;
    make_us(&us, buf, bytes);
    return MmGetSystemRoutineAddress(&us) == 0;
}

static void reg_unload(void *d) { (void)d; }

NTSTATUS DriverEntry(void *DriverObject, void *RegistryPath) {
    UNICODE_STRING_LOCAL us, tmp;
    UCHAR info[284];
    ULONG i;

    (void)RegistryPath;
    for (i = 0; i < 100U; ++i) g_long_str[i] = L'A';
    if (!g_reloc_anchor || !*g_reloc_anchor) ST_BAD(255);
    ((DRIVER_OBJECT_HEAD *)DriverObject)->DriverUnload = reg_unload;

    /* 1-3: Resolve and actually call RtlGetVersion via returned thunk (not imported). */
    make_us(&us, g_rtl_get_version, US_BYTES(g_rtl_get_version));
    void *p_ver = MmGetSystemRoutineAddress(&us);
    if (!p_ver) ST_BAD(1);
    for (i = 0; i < sizeof(info); ++i) info[i] = 0xEEU;
    wr32(info, 0x114U);
    PFN_RTL_GET_VERSION fn_ver = (PFN_RTL_GET_VERSION)p_ver;
    if (fn_ver(info) != ST_SUCCESS) ST_BAD(2);
    if (rd32(info) != 0x114U || rd32(info + 4U) != 10U ||
        rd32(info + 8U) != 0U || rd32(info + 12U) != 26100U ||
        rd32(info + 16U) != 2U)
        ST_BAD(3);

    /* 4: OSVERSIONINFOEX size 0x11C with workstation product type at offset 282. */
    wr32(info, 0x11CU);
    if (fn_ver(info) != ST_SUCCESS || info[282U] != 1U) ST_BAD(4);

    /* 5-6: Resolve and actually call KeGetCurrentIrql via returned thunk (not imported). */
    make_us(&us, g_ke_get_current_irql, US_BYTES(g_ke_get_current_irql));
    void *p_irql = MmGetSystemRoutineAddress(&us);
    if (!p_irql || p_irql == p_ver) ST_BAD(5);
    PFN_KE_GET_CURRENT_IRQL fn_irql = (PFN_KE_GET_CURRENT_IRQL)p_irql;
    if (fn_irql() != 0) ST_BAD(6);

    /* 7: Case-sensitive negative names must all return NULL. */
    if (!resolves_null(g_wrong1, US_BYTES(g_wrong1)) ||
        !resolves_null(g_wrong2, US_BYTES(g_wrong2)) ||
        !resolves_null(g_wrong3, US_BYTES(g_wrong3)) ||
        !resolves_null(g_wrong4, US_BYTES(g_wrong4)) ||
        !resolves_null(g_wrong5, US_BYTES(g_wrong5)))
        ST_BAD(7);

    /* 8-11: Trap, ETW, StorPort, other registered or unregistered shims all NULL. */
    if (!resolves_null(g_bugcheck, US_BYTES(g_bugcheck)) ||
        !resolves_null(g_csh, US_BYTES(g_csh)))
        ST_BAD(8);
    if (!resolves_null(g_etw_wt, US_BYTES(g_etw_wt)) ||
        !resolves_null(g_etw_si, US_BYTES(g_etw_si)) ||
        !resolves_null(g_etw_r, US_BYTES(g_etw_r)) ||
        !resolves_null(g_etw_u, US_BYTES(g_etw_u)))
        ST_BAD(9);
    if (!resolves_null(g_sp_init, US_BYTES(g_sp_init)) ||
        !resolves_null(g_sp_busy, US_BYTES(g_sp_busy)))
        ST_BAD(10);
    if (!resolves_null(g_zw_open, US_BYTES(g_zw_open)) ||
        !resolves_null(g_rtl_init, US_BYTES(g_rtl_init)) ||
        !resolves_null(g_rtl_qrv, US_BYTES(g_rtl_qrv)) ||
        !resolves_null(g_self_name, US_BYTES(g_self_name)))
        ST_BAD(11);

    /* 12-19: Malformed UNICODE_STRING inputs all return NULL. */
    if (MmGetSystemRoutineAddress(0) != 0) ST_BAD(12);
    make_us(&us, g_rtl_get_version, 0);
    if (MmGetSystemRoutineAddress(&us) != 0) ST_BAD(13);
    make_us(&us, g_rtl_get_version, 25U);
    if (MmGetSystemRoutineAddress(&us) != 0) ST_BAD(14);
    make_us(&tmp, g_long_str, 200U);
    if (MmGetSystemRoutineAddress(&tmp) != 0) ST_BAD(15);
    make_us(&us, 0, 26U);
    us.MaximumLength = 26U;
    if (MmGetSystemRoutineAddress(&us) != 0) ST_BAD(16);
    make_us(&us, g_rtl_get_version, 26U);
    us.MaximumLength = 10U;
    if (MmGetSystemRoutineAddress(&us) != 0) ST_BAD(17);
    make_us(&us, (WCHAR *)0xFFFFFFF0ULL, 26U);
    us.MaximumLength = 26U;
    if (MmGetSystemRoutineAddress(&us) != 0) ST_BAD(18);
    make_us(&us, (WCHAR *)((UCHAR *)g_rtl_get_version + 1U), 26U);
    us.MaximumLength = 26U;
    if (MmGetSystemRoutineAddress(&us) != 0) ST_BAD(19);

    /* Extra unused-symbol silence helper (g_a_unit referenced so static array kept). */
    if (g_a_unit[0] != 'A') ST_BAD(20);

    return ST_SUCCESS;
}
