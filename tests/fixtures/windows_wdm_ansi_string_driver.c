/*
 * OS-authored RtlInitAnsiString fixture (NOT a third-party Microsoft driver).
 * Positive mode validates ANSI_STRING Length/MaximumLength/Buffer initialization
 * from DriverEntry and from an IOCTL dispatch callback without modifying the
 * source bytes or allocating string buffers.
 * Negative modes (ANSI_NEG_MODE=1/2/3) trigger specific fail-closed guards that
 * must fault with HOSTCALL_REJECTED before DriverEntry completes.
 */

typedef unsigned char UCHAR;
typedef unsigned short USHORT;
typedef unsigned int ULONG;
typedef int NTSTATUS;
typedef unsigned long long U64;

typedef struct _ANSI_STRING_LOCAL {
    USHORT Length;
    USHORT MaximumLength;
    void *Buffer;
} ANSI_STRING_LOCAL;

typedef struct _DRIVER_OBJECT_MINI {
    USHORT Type;
    USHORT Size;
    UCHAR pad4[4];
    void *DeviceObject;
    UCHAR pad16[0x68U - 16U];
    void (*DriverUnload)(void *DriverObject);
    void *MajorFunction[28];
} DRIVER_OBJECT_MINI;

_Static_assert(sizeof(ANSI_STRING_LOCAL) == 16U, "ANSI_STRING size");
_Static_assert(__builtin_offsetof(ANSI_STRING_LOCAL, Buffer) == 8U, "Buffer off");
_Static_assert(__builtin_offsetof(DRIVER_OBJECT_MINI, MajorFunction) == 0x70U, "major off");

__declspec(dllimport) void RtlInitAnsiString(ANSI_STRING_LOCAL *DestinationString,
    const UCHAR *SourceString);
__declspec(dllimport) void *ExAllocatePool2(ULONG Flags, U64 NumberOfBytes, ULONG Tag);
__declspec(dllimport) NTSTATUS IoCreateDevice(void *DriverObject,
    ULONG DeviceExtensionSize, void *DeviceName, ULONG DeviceType,
    ULONG DeviceCharacteristics, UCHAR Exclusive, void **DeviceObject);
__declspec(dllimport) void IoDeleteDevice(void *DeviceObject);
__declspec(dllimport) void IofCompleteRequest(void *Irp, UCHAR PriorityBoost);

#define ANSI_IOCTL_INFO ((ULONG)0x00224400U)
#define ANSI_IOCTL_BAD  ((ULONG)0x00224408U)

static void *g_dev;
static UCHAR g_anchor_buf[16] = {1, 2, 3, 4};
static UCHAR * volatile g_anchor_ptr = g_anchor_buf;
static const UCHAR g_driver_src[] __attribute__((used)) = "KimiAnsiDriverEntry";
static const UCHAR g_ioctl_src[] = "KimiAnsi\\Device";
static const UCHAR g_high_src[] __attribute__((used)) = {'K', 'i', 0x80U, 0xFFU, 'Z', 0U};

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
    ULONG ob = rd32((const UCHAR *)stack + 0x08U);
    UCHAR *buf = (UCHAR *)(U64)sysbuf;

    if (code == ANSI_IOCTL_INFO && ob >= 40U && buf) {
        ANSI_STRING_LOCAL a;
        a.Length = 0xFFFFU; a.MaximumLength = 0U; a.Buffer = 0;
        RtlInitAnsiString(&a, g_ioctl_src);
        ULONG n = 0;
        while (g_ioctl_src[n]) ++n;
        if (a.Length != n || a.MaximumLength != n + 1U || a.Buffer != (void *)g_ioctl_src) {
            complete_irp(irp, (NTSTATUS)0xC0A50001UL, 0);
            return (NTSTATUS)0xC0A50001UL;
        }
        wr32(buf, (ULONG)a.Length);
        wr32(buf + 4U, (ULONG)a.MaximumLength);
        wr64(buf + 8U, (U64)(U64 *)a.Buffer);
        for (int i = 0; i < 24; ++i) buf[16U + i] = (i < (int)a.Length) ? ((const UCHAR *)a.Buffer)[i] : 0U;
        complete_irp(irp, 0, 40U);
        return 0;
    }
    complete_irp(irp, (NTSTATUS)0xC0000010UL, 0U);
    return (NTSTATUS)0xC0000010UL;
}

static void __attribute__((used)) ansi_unload(void *driver_object) {
    (void)driver_object;
    if (g_dev) { IoDeleteDevice(g_dev); g_dev = 0; }
}

NTSTATUS DriverEntry(void *DriverObject, void *RegistryPath) {
    DRIVER_OBJECT_MINI *d = (DRIVER_OBJECT_MINI *)DriverObject;
    (void)RegistryPath;
    if (!DriverObject || !g_anchor_ptr) return (NTSTATUS)0xC0A500FEUL;

    void *dev = 0;
    if (IoCreateDevice(DriverObject, 0U, 0, 0x22U, 0U, 0U, &dev) != 0 || !dev)
        return (NTSTATUS)0xC0A500FDUL;
    g_dev = dev;
    d->MajorFunction[0] = (void *)&create_close_cb;
    d->MajorFunction[2] = (void *)&create_close_cb;
    d->MajorFunction[14] = (void *)&ioctl_cb;
    d->DriverUnload = ansi_unload;

#if defined(ANSI_NEG_MODE) && ANSI_NEG_MODE == 1
    RtlInitAnsiString((ANSI_STRING_LOCAL *)0, g_driver_src);
    return (NTSTATUS)0xC0A5EE01UL;
#elif defined(ANSI_NEG_MODE) && ANSI_NEG_MODE == 2
    ANSI_STRING_LOCAL a;
    a.Length = 7U; a.MaximumLength = 8U; a.Buffer = 0;
    RtlInitAnsiString(&a, (const UCHAR *)(U64)0x100000000ULL);
    return (NTSTATUS)0xC0A5EE02UL;
#elif defined(ANSI_NEG_MODE) && ANSI_NEG_MODE == 3
    ANSI_STRING_LOCAL a;
    UCHAR *pool = (UCHAR *)ExAllocatePool2(0x40U, 65536U, 0x414E5349U);
    if (!pool) return (NTSTATUS)0xC0A500FCUL;
    for (U64 i = 0; i < 65536U; ++i) pool[i] = 0x41U;
    a.Length = 9U; a.MaximumLength = 10U; a.Buffer = 0;
    RtlInitAnsiString(&a, pool);
    return (NTSTATUS)0xC0A5EE03UL;
#else
    ANSI_STRING_LOCAL a, b, e, nul;
    RtlInitAnsiString(&a, g_driver_src);
    ULONG n = 0;
    while (g_driver_src[n]) ++n;
    if (a.Length != n || a.MaximumLength != n + 1U || a.Buffer != (void *)g_driver_src)
        return (NTSTATUS)0xC0A50001UL;

    RtlInitAnsiString(&b, g_high_src);
    if (b.Length != 5U || b.MaximumLength != 6U || b.Buffer != (void *)g_high_src ||
        ((const UCHAR *)b.Buffer)[2] != 0x80U || ((const UCHAR *)b.Buffer)[3] != 0xFFU)
        return (NTSTATUS)0xC0A50002UL;

    RtlInitAnsiString(&e, g_driver_src + n);
    if (e.Length != 0U || e.MaximumLength != 1U || e.Buffer != (void *)(g_driver_src + n))
        return (NTSTATUS)0xC0A50003UL;

    nul.Length = 0xFFFFU; nul.MaximumLength = 0xFFFFU; nul.Buffer = (void *)g_driver_src;
    RtlInitAnsiString(&nul, 0);
    if (nul.Length != 0U || nul.MaximumLength != 0U || nul.Buffer != 0)
        return (NTSTATUS)0xC0A50004UL;

    return 0;
#endif
}
