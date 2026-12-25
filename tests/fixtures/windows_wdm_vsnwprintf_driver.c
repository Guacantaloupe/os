/*
 * OS-authored _vsnwprintf fixture (NOT a third-party Microsoft driver).
 * Uses guest compiler native va_start/va_end to build real MS x64 va_list
 * pointers and passes them in R9 to imported ntoskrnl!_vsnwprintf.
 */

#include <stdarg.h>

typedef unsigned char UCHAR;
typedef unsigned short USHORT;
typedef unsigned short WCHAR;
typedef unsigned int ULONG;
typedef int NTSTATUS;
typedef unsigned long long U64;
typedef __SIZE_TYPE__ SIZE_T;

_Static_assert(sizeof(va_list) == sizeof(void *), "MS x64 va_list must be a pointer");
_Static_assert(sizeof(WCHAR) == 2U, "WCHAR is 16-bit");

__declspec(dllimport) int __cdecl _vsnwprintf(WCHAR *String, SIZE_T Count,
    const WCHAR *Format, va_list ArgList);
__declspec(dllimport) NTSTATUS IoCreateDevice(void *DriverObject,
    ULONG DeviceExtensionSize, void *DeviceName, ULONG DeviceType,
    ULONG DeviceCharacteristics, UCHAR Exclusive, void **DeviceObject);
__declspec(dllimport) void IoDeleteDevice(void *DeviceObject);
__declspec(dllimport) void IofCompleteRequest(void *Irp, UCHAR PriorityBoost);

#define VSNW_IOCTL_COUNT  ((ULONG)0x00224600U)
#define VSNW_IOCTL_BAD    ((ULONG)0x00224608U)
#define NEG_EXPECTED      14UL

static void *g_dev;
static int g_neg_cached = -1;
static UCHAR g_anchor_buf[16] = {1, 2, 3, 4};
static UCHAR * volatile g_anchor_ptr = g_anchor_buf;

static const WCHAR FMT_MIX[] = {
    's', '=', '%', 's', ',', 'd', '=', '%', 'd', ',', 'x', '=', '%', '0', '8', 'X',
    ',', 'l', '=', '%', 'l', 's', 0
};
static const WCHAR g_name_str[] = {'K', 'i', 'm', 'i', 0};
static const WCHAR g_cjk_str[] = {0x4E2DU, 0};
static const WCHAR EXP_MIX[] = {
    's', '=', 'K', 'i', 'm', 'i', ',', 'd', '=', '-', '4', '2', ',', 'x', '=',
    'A', 'B', 'C', 'D', 'E', 'F', '1', '2', ',', 'l', '=', 0x4E2DU, 0
};

static const WCHAR FMT_64[] = {
    '%', 'l', 'l', 'x', ' ', '%', 'I', '6', '4', 'd', ' ', '%', 'l', 'd', ' ',
    '%', 'p', ' ', '%', 'c', 0
};
static const WCHAR EXP_64[] = {
    '1', '1', '2', '2', '3', '3', '4', '4', '5', '5', '6', '6', '7', '7', '8', '8',
    ' ', '-', '9', '2', '2', '3', '3', '7', '2', '0', '3', '6', '8', '5', '4', '7',
    '7', '5', '8', '0', '8', ' ', '-', '2', '1', '4', '7', '4', '8', '3', '6', '4',
    '8', ' ', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0',
    '1', '2', '3', '4',
    ' ', 0x4E2DU, 0
};

static const WCHAR FMT_IOCTL[] = {'S', ':', '%', 's', ',', 'v', ':', '%', 'u', ',', 'p', ':', '%', 'p', 0};
static const WCHAR g_ok_str[] = {'O', 'K', 0};

static const WCHAR FMT_D[] = {'%', 'd', 0};
static const WCHAR FMT_S[] = {'%', 's', 0};
static const WCHAR FMT_Q[] = {'%', 'q', 0};
static const WCHAR FMT_F[] = {'%', 'f', 0};
static const WCHAR FMT_STAR[] = {'%', '*', 'd', 0};
static const WCHAR FMT_BIGS[] = {'%', 'S', 0};
static const WCHAR FMT_P_LP[] = {'%', 'l', 'p', 0};
static const WCHAR FMT_SMALL[] = {'a', 'b', 'c', 0};

static ULONG rd32(const UCHAR *p) {
    return (ULONG)p[0] | ((ULONG)p[1] << 8) | ((ULONG)p[2] << 16) | ((ULONG)p[3] << 24);
}
static void wr32(UCHAR *p, ULONG v) {
    p[0] = (UCHAR)v; p[1] = (UCHAR)(v >> 8); p[2] = (UCHAR)(v >> 16); p[3] = (UCHAR)(v >> 24);
}
static void wr64(UCHAR *p, U64 v) {
    for (int i = 0; i < 8; ++i) p[i] = (UCHAR)(v >> (i * 8));
}
static U64 rd64(const UCHAR *p) {
    U64 v = 0;
    for (int i = 0; i < 8; ++i) v |= (U64)p[i] << (i * 8);
    return v;
}

static ULONG u16_len(const WCHAR *s) {
    ULONG n = 0;
    while (s[n]) ++n;
    return n;
}

static int wbuf_equal(const WCHAR *a, const WCHAR *b, ULONG n) {
    for (ULONG i = 0; i < n; ++i) if (a[i] != b[i]) return 0;
    return 1;
}

static int fmt_w(WCHAR *dst, SIZE_T count, const WCHAR *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = _vsnwprintf(dst, count, fmt, ap);
    va_end(ap);
    return r;
}

static int neg_one(WCHAR *dst, SIZE_T count, const WCHAR *fmt, ...) {
    for (ULONG i = 0; i < 64U; ++i) dst[i] = (WCHAR)(0xBE00U + (i & 0xFFU));
    WCHAR before[64];
    for (ULONG i = 0; i < 64U; ++i) before[i] = dst[i];
    va_list ap;
    va_start(ap, fmt);
    int r = _vsnwprintf(dst, count, fmt, ap);
    va_end(ap);
    return r == -1 && wbuf_equal(dst, before, 64U);
}

static int run_neg_suite(void) {
    WCHAR dst[64];
    int pass = 0;
    /* 1: Count == 0 */
    if (neg_one(dst, 0U, FMT_SMALL)) ++pass;
    /* 2: Count == (SIZE_T)-1 negative bit pattern */
    if (neg_one(dst, (SIZE_T)(U64)-1LL, FMT_SMALL)) ++pass;
    /* 3: Count == MAX_CCH + 1 (1025) */
    if (neg_one(dst, 1025U, FMT_SMALL)) ++pass;
    /* 4: String == NULL */
    if (fmt_w(0, 32U, FMT_SMALL) == -1) ++pass;
    /* 5: unknown %q */
    if (neg_one(dst, 32U, FMT_Q)) ++pass;
    /* 6: unsupported %f */
    if (neg_one(dst, 32U, FMT_F)) ++pass;
    /* 7: unsupported * width */
    if (neg_one(dst, 32U, FMT_STAR, 5)) ++pass;
    /* 8: unsupported %S narrow */
    if (neg_one(dst, 32U, FMT_BIGS, "x")) ++pass;
    /* 9: NULL %s string argument */
    if (neg_one(dst, 32U, FMT_S, (const WCHAR *)0)) ++pass;
    /* 10: unreadable %s string argument */
    if (neg_one(dst, 32U, FMT_S, (const WCHAR *)(U64)0x100000000ULL)) ++pass;
    /* 11: unreadable argList pointer */
    {
        va_list bad_ap;
        bad_ap = (va_list)(U64)0x100000000ULL;
        for (ULONG i = 0; i < 64U; ++i) dst[i] = (WCHAR)(0xBE00U + (i & 0xFFU));
        WCHAR before[64];
        for (ULONG i = 0; i < 64U; ++i) before[i] = dst[i];
        int r = _vsnwprintf(dst, 32U, FMT_D, bad_ap);
        if (r == -1 && wbuf_equal(dst, before, 64U)) ++pass;
    }
    /* 12: unreadable Format pointer */
    {
        for (ULONG i = 0; i < 64U; ++i) dst[i] = (WCHAR)(0xBE00U + (i & 0xFFU));
        WCHAR before12[64];
        for (ULONG i = 0; i < 64U; ++i) before12[i] = dst[i];
        int r12 = fmt_w(dst, 32U, (const WCHAR *)(U64)0x100000000ULL);
        if (r12 == -1 && wbuf_equal(dst, before12, 64U)) ++pass;
    }
    /* 13: %lp rejected */
    if (neg_one(dst, 32U, FMT_P_LP, (void *)0x1234)) ++pass;
    /* 14: unterminated width/percent at end ("abc%l") */
    {
        static const WCHAR FMT_ENDL[] = {'a', 'b', 'c', '%', 'l', 0};
        if (neg_one(dst, 32U, FMT_ENDL)) ++pass;
    }
    return pass;
}

static void __attribute__((used)) complete_irp(UCHAR *irp, NTSTATUS st, U64 info) {
    wr32(irp + 0x30U, (ULONG)st);
    wr64(irp + 0x38U, info);
    IofCompleteRequest(irp, 0);
}

static NTSTATUS __attribute__((used)) create_close_cb(void *dev, UCHAR *irp) {
    (void)dev;
    complete_irp(irp, 0, 0);
    return 0;
}

static NTSTATUS __attribute__((used)) ioctl_cb(void *dev, UCHAR *irp) {
    (void)dev;
    U64 stack = rd64(irp + 0xB8U);
    U64 sysbuf = rd64(irp + 0x18U);
    ULONG code = rd32((const UCHAR *)stack + 0x18U);
    ULONG ib = rd32((const UCHAR *)stack + 0x10U);
    ULONG ob = rd32((const UCHAR *)stack + 0x08U);
    UCHAR *buf = (UCHAR *)(U64)sysbuf;

    if (code == VSNW_IOCTL_COUNT && ib >= 8U && ob >= 144U && buf) {
        U64 count = rd64(buf);
        WCHAR tmp[64];
        for (int i = 0; i < 64; ++i) tmp[i] = (WCHAR)0xBEEFU;
        int real_r = fmt_w(tmp, count, FMT_IOCTL, g_ok_str, 7U, 0xABCDEFULL);
        wr32(buf, (ULONG)real_r);
        wr32(buf + 4U, 0x564E5057U);
        if (g_neg_cached < 0) g_neg_cached = run_neg_suite();
        wr32(buf + 8U, (ULONG)g_neg_cached);
        wr32(buf + 12U, 64U);
        for (int i = 0; i < 64; ++i) {
            USHORT v = tmp[i];
            buf[16U + i * 2U] = (UCHAR)(v & 0xFFU);
            buf[17U + i * 2U] = (UCHAR)(v >> 8);
        }
        complete_irp(irp, 0, 144U);
        return 0;
    }
    complete_irp(irp, (NTSTATUS)0xC0000010UL, 0U);
    return (NTSTATUS)0xC0000010UL;
}

static void __attribute__((used)) vsnw_unload(void *driver_object) {
    (void)driver_object;
    if (g_dev) { IoDeleteDevice(g_dev); g_dev = 0; }
}

NTSTATUS DriverEntry(void *DriverObject, void *RegistryPath) {
    void *dev = 0;
    if (!DriverObject || !g_anchor_ptr) return (NTSTATUS)0xC0B100FEUL;
    if (IoCreateDevice(DriverObject, 0U, 0, 0x22U, 0U, 0U, &dev) != 0 || !dev)
        return (NTSTATUS)0xC0B100FDUL;
    g_dev = dev;
    g_neg_cached = -1;

    /* DriverUnload and MajorFunction offsets verified by ABI policy (0x68 / 0x70). */
    UCHAR *d = (UCHAR *)DriverObject;
    void (**mf)(void) = (void (**)(void))(d + 0x70U);
    mf[0] = (void (*)(void))&create_close_cb;
    mf[2] = (void (*)(void))&create_close_cb;
    mf[14] = (void (*)(void))&ioctl_cb;
    *(void (**)(void))(d + 0x68U) = (void (*)(void))&vsnw_unload;

    WCHAR buf[128];
    ULONG n = u16_len(EXP_MIX);
    for (int i = 0; i < 128; ++i) buf[i] = 0U;
    if (fmt_w(buf, 128U, FMT_MIX, g_name_str, -42, 0xABCDEF12U, g_cjk_str) != (int)n ||
        !wbuf_equal(buf, EXP_MIX, n + 1U))
        return (NTSTATUS)0xC0B10001UL;

    for (int i = 0; i < 128; ++i) buf[i] = 0xBEEFU;
    if (fmt_w(buf, n, FMT_MIX, g_name_str, -42, 0xABCDEF12U, g_cjk_str) != -1 ||
        !wbuf_equal(buf, EXP_MIX, n) || buf[n] != 0xBEEFU)
        return (NTSTATUS)0xC0B10002UL;

    ULONG n64 = u16_len(EXP_64);
    if (fmt_w(buf, 128U, FMT_64, 0x1122334455667788ULL, 0x8000000000000000ULL,
              0xFFFFFFFF80000000ULL, 0x1234ULL, 0x4E2DU) != (int)n64 ||
        !wbuf_equal(buf, EXP_64, n64 + 1U))
        return (NTSTATUS)0xC0B10003UL;

    if (run_neg_suite() != (int)NEG_EXPECTED)
        return (NTSTATUS)0xC0B10099UL;

    (void)RegistryPath;
    return 0;
}
