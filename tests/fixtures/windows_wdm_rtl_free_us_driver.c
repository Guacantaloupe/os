/*
 * OS-authored RtlFreeUnicodeString fixture (NOT a third-party Microsoft driver).
 * Positive mode validates pool2/tagged pool free, US field clearing, garbage
 * Length/MaximumLength safety, NULL idempotency and IOCTL-time frees.
 * Negative modes (US_NEG_MODE=1/2/3) trigger specific ownership guards that
 * must fault with HOSTCALL_REJECTED before DriverEntry completes.
 */

typedef unsigned char UCHAR;
typedef unsigned short USHORT;
typedef unsigned int ULONG;
typedef int NTSTATUS;
typedef unsigned long long U64;
typedef unsigned short WCHAR;

typedef struct _UNICODE_STRING_LOCAL {
    USHORT Length;
    USHORT MaximumLength;
    void *Buffer;
} UNICODE_STRING_LOCAL;

typedef struct _DRIVER_OBJECT_MINI {
    USHORT Type;
    USHORT Size;
    UCHAR pad4[4];
    void *DeviceObject;
    UCHAR pad16[0x68U - 16U];
    void (*DriverUnload)(void *DriverObject);
    void *MajorFunction[28];
} DRIVER_OBJECT_MINI;

_Static_assert(sizeof(UNICODE_STRING_LOCAL) == 16U, "US size");
_Static_assert(__builtin_offsetof(UNICODE_STRING_LOCAL, Buffer) == 8U, "US buf");
_Static_assert(__builtin_offsetof(DRIVER_OBJECT_MINI, MajorFunction) == 0x70U, "major off");

__declspec(dllimport) void RtlFreeUnicodeString(UNICODE_STRING_LOCAL *UnicodeString);
__declspec(dllimport) void *ExAllocatePool2(ULONG Flags, U64 NumberOfBytes, ULONG Tag);
__declspec(dllimport) void *ExAllocatePoolWithTag(ULONG PoolType, U64 NumberOfBytes, ULONG Tag);
__declspec(dllimport) NTSTATUS IoCreateDevice(void *DriverObject,
    ULONG DeviceExtensionSize, void *DeviceName, ULONG DeviceType,
    ULONG DeviceCharacteristics, UCHAR Exclusive, void **DeviceObject);
__declspec(dllimport) void IoDeleteDevice(void *DeviceObject);
__declspec(dllimport) void IofCompleteRequest(void *Irp, UCHAR PriorityBoost);

#define US_IOCTL_XOR ((ULONG)0x00224000U)
#define US_IOCTL_BAD ((ULONG)0x00224008U)

static void *g_dev;
static UCHAR g_static_buf[32] = {1, 2, 3, 4, 5, 6, 7, 8};
static UCHAR * volatile g_anchor_ptr = g_static_buf;

static void __attribute__((used)) wr32(UCHAR *p, ULONG v) {
    p[0] = (UCHAR)v; p[1] = (UCHAR)(v >> 8); p[2] = (UCHAR)(v >> 16); p[3] = (UCHAR)(v >> 24);
}
static ULONG rd32(const UCHAR *p) {
    return (ULONG)p[0] | ((ULONG)p[1] << 8) | ((ULONG)p[2] << 16) | ((ULONG)p[3] << 24);
}
static void __attribute__((used)) wr64(UCHAR *p, U64 v) {
    for (int i = 0; i < 8; ++i) p[i] = (UCHAR)(v >> (i * 8));
}
static U64 rd64(const UCHAR *p) {
    U64 v = 0;
    for (int i = 0; i < 8; ++i) v |= (U64)p[i] << (i * 8);
    return v;
}
static int __attribute__((used)) us_cleared(const UNICODE_STRING_LOCAL *u) {
    return u->Length == 0U && u->MaximumLength == 0U && u->Buffer == 0;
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

__attribute__((used)) static NTSTATUS __attribute__((used)) ioctl_cb(void *dev, UCHAR *irp) {
    (void)dev;
    U64 stack = rd64(irp + 0xB8U);
    U64 sysbuf = rd64(irp + 0x18U);
    ULONG code = rd32((const UCHAR *)stack + 0x18U);
    ULONG ib = rd32((const UCHAR *)stack + 0x10U);
    ULONG ob = rd32((const UCHAR *)stack + 0x08U);
    UCHAR *buf = (UCHAR *)(U64)sysbuf;

    if (code == US_IOCTL_XOR && ib == 4U && ob >= 4U && buf) {
        void *pool = ExAllocatePool2(0x40U, 32U, 0x52545349U);
        UNICODE_STRING_LOCAL tu;
        if (!pool) { complete_irp(irp, (NTSTATUS)0xC0F100F0UL, 0); return (NTSTATUS)0xC0F100F0UL; }
        for (int i = 0; i < 32; ++i) ((UCHAR *)pool)[i] = 0x33U;
        tu.Length = 16U; tu.MaximumLength = 32U; tu.Buffer = pool;
        RtlFreeUnicodeString(&tu);
        if (!us_cleared(&tu)) {
            complete_irp(irp, (NTSTATUS)0xC0F100F1UL, 0);
            return (NTSTATUS)0xC0F100F1UL;
        }
        for (int i = 0; i < 4; ++i) buf[i] = (UCHAR)(buf[i] ^ 0x5AU);
        complete_irp(irp, 0, 4U);
        return 0;
    }
    complete_irp(irp, (NTSTATUS)0xC0000010UL, 0U);
    return (NTSTATUS)0xC0000010UL;
}

static void __attribute__((used)) us_unload(void *driver_object) {
    (void)driver_object;
    if (g_dev) { IoDeleteDevice(g_dev); g_dev = 0; }
}

NTSTATUS DriverEntry(void *DriverObject, void *RegistryPath) {
    DRIVER_OBJECT_MINI *d = (DRIVER_OBJECT_MINI *)DriverObject;
    UNICODE_STRING_LOCAL u1;
    (void)RegistryPath;
    if (!DriverObject || !g_anchor_ptr || !g_static_buf[0]) return (NTSTATUS)0xC0F100FEUL;

    /* Always reference pool/device imports so every variant keeps 7 imports. */
    void *dev = 0;
    if (IoCreateDevice(DriverObject, 0U, 0, 0x22U, 0U, 0U, &dev) != 0 || !dev)
        return (NTSTATUS)0xC0F100FDUL;
    g_dev = dev;
    d->MajorFunction[0] = (void *)&create_close_cb;
    d->MajorFunction[2] = (void *)&create_close_cb;
    d->MajorFunction[14] = (void *)&ioctl_cb;
    d->DriverUnload = us_unload;

#if defined(US_NEG_MODE) && US_NEG_MODE == 1
    /* Negative 1: Buffer points to writable static .data (non-pool) address. */
    u1.Length = 8U; u1.MaximumLength = 32U; u1.Buffer = g_static_buf;
    RtlFreeUnicodeString(&u1);
    return (NTSTATUS)0xC0F1EE01UL; /* must not be returned (would fail gate differently) */
#elif defined(US_NEG_MODE) && US_NEG_MODE == 2
    /* Negative 2: double free via stale pointer copy in a fresh US. */
    UCHAR *pool = (UCHAR *)ExAllocatePool2(0x40U, 64U, 0x52545344U);
    if (!pool) return (NTSTATUS)0xC0F100FCUL;
    U64 stale = (U64)pool;
    u1.Length = 16U; u1.MaximumLength = 64U; u1.Buffer = pool;
    RtlFreeUnicodeString(&u1);
    if (!us_cleared(&u1)) return (NTSTATUS)0xC0F1EE09UL;
    UNICODE_STRING_LOCAL u2;
    u2.Length = 16U; u2.MaximumLength = 64U; u2.Buffer = (void *)(U64)stale;
    RtlFreeUnicodeString(&u2);
    return (NTSTATUS)0xC0F1EE02UL; /* must not reach */
#elif defined(US_NEG_MODE) && US_NEG_MODE == 3
    /* Negative 3: Buffer points to a live DEVICE_OBJECT (device guard). */
    u1.Length = 16U; u1.MaximumLength = 32U; u1.Buffer = g_dev;
    RtlFreeUnicodeString(&u1);
    return (NTSTATUS)0xC0F1EE03UL; /* must not reach */
#else
    UNICODE_STRING_LOCAL u2, un;
    UCHAR *pool;
    /* Positive stage 1-2: pool2 block freed and US fields zeroed. */
    pool = (UCHAR *)ExAllocatePool2(0x40U, 128U, 0x52545331U);
    if (!pool) return (NTSTATUS)0xC0F10001UL;
    for (int i = 0; i < 128; ++i) pool[i] = 0x41U;
    u1.Length = 64U; u1.MaximumLength = 128U; u1.Buffer = pool;
    RtlFreeUnicodeString(&u1);
    if (!us_cleared(&u1)) return (NTSTATUS)0xC0F10002UL;

    /* Stage 3: allocator still healthy after free. */
    pool = (UCHAR *)ExAllocatePool2(0x40U, 32U, 0x52545332U);
    if (!pool) return (NTSTATUS)0xC0F10003UL;
    pool[0] = 0x77U;
    if (pool[0] != 0x77U) return (NTSTATUS)0xC0F10004UL;
    u2.Length = 4U; u2.MaximumLength = 32U; u2.Buffer = pool;
    RtlFreeUnicodeString(&u2);
    if (!us_cleared(&u2)) return (NTSTATUS)0xC0F10005UL;

    /* Stage 4: tagged allocation with garbage Length > MaxLength > block size. */
    pool = (UCHAR *)ExAllocatePoolWithTag(0U, 96U, 0x52545333U);
    if (!pool) return (NTSTATUS)0xC0F10006UL;
    u2.Length = 0xFFFFU; u2.MaximumLength = 0xFFF0U; u2.Buffer = pool;
    RtlFreeUnicodeString(&u2);
    if (!us_cleared(&u2)) return (NTSTATUS)0xC0F10007UL;

    /* Stage 5: NULL Buffer safe and idempotent. */
    un.Length = 10U; un.MaximumLength = 20U; un.Buffer = 0;
    RtlFreeUnicodeString(&un);
    if (!us_cleared(&un)) return (NTSTATUS)0xC0F10008UL;
    RtlFreeUnicodeString(&un);
    if (!us_cleared(&un)) return (NTSTATUS)0xC0F10009UL;

    return 0;
#endif
}
