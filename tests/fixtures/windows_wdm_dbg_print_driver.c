/*
 * OS-authored DbgPrintEx fixture (NOT a third-party Microsoft driver).
 * Imports DbgPrintEx, IoCreateDevice, IoDeleteDevice, IofCompleteRequest.
 * Exercises DbgPrintEx in DriverEntry and inside IRP_MJ_DEVICE_CONTROL while
 * preserving normal IOCTL functional results (and negative IOCTL rejection).
 */

typedef unsigned char UCHAR;
typedef unsigned short USHORT;
typedef unsigned int ULONG;
typedef int NTSTATUS;
typedef unsigned long long U64;

typedef struct _DRIVER_OBJECT_MINI {
    USHORT Type;
    USHORT Size;
    UCHAR pad4[4];
    void *DeviceObject;
    UCHAR pad16[0x68U - 16U];
    void (*DriverUnload)(void *DriverObject);
    void *MajorFunction[28];
} DRIVER_OBJECT_MINI;

_Static_assert(__builtin_offsetof(DRIVER_OBJECT_MINI, DeviceObject) == 8U, "dev obj off");
_Static_assert(__builtin_offsetof(DRIVER_OBJECT_MINI, DriverUnload) == 0x68U, "unload off");
_Static_assert(__builtin_offsetof(DRIVER_OBJECT_MINI, MajorFunction) == 0x70U, "major off");

__declspec(dllimport) ULONG DbgPrintEx(ULONG ComponentId, ULONG Level,
                                       const char *Format, ...);
__declspec(dllimport) NTSTATUS IoCreateDevice(void *DriverObject,
    ULONG DeviceExtensionSize, void *DeviceName, ULONG DeviceType,
    ULONG DeviceCharacteristics, UCHAR Exclusive, void **DeviceObject);
__declspec(dllimport) void IoDeleteDevice(void *DeviceObject);
__declspec(dllimport) void IofCompleteRequest(void *Irp, UCHAR PriorityBoost);

#define IOCTL_DBG_XOR ((ULONG)0x00222000U) /* method 0 buffered, access 0 */

static void *g_dev;
static const char g_anchor_str[] = "anchor";
static const char * volatile g_fmt_anchor = g_anchor_str;

static void wr32(UCHAR *p, ULONG v) {
    p[0] = (UCHAR)v; p[1] = (UCHAR)(v >> 8); p[2] = (UCHAR)(v >> 16); p[3] = (UCHAR)(v >> 24);
}
static ULONG rd32(const UCHAR *p) {
    return (ULONG)p[0] | ((ULONG)p[1] << 8) | ((ULONG)p[2] << 16) | ((ULONG)p[3] << 24);
}
static void wr64(UCHAR *p, U64 v) {
    for (int i = 0; i < 8; ++i) p[i] = (UCHAR)(v >> (i * 8));
}
static U64 rd64(const UCHAR *p) {
    U64 v = 0;
    for (int i = 0; i < 8; ++i) v |= (U64)p[i] << (i * 8);
    return v;
}

static void complete_irp(UCHAR *irp, NTSTATUS st, U64 info) {
    wr32(irp + 0x30U, (ULONG)st);
    wr64(irp + 0x38U, info);
    IofCompleteRequest(irp, 0);
}

static NTSTATUS create_close_cb(void *dev, UCHAR *irp) {
    (void)dev;
    complete_irp(irp, 0, 0);
    return 0;
}

static NTSTATUS ioctl_cb(void *dev, UCHAR *irp) {
    (void)dev;
    U64 stack = rd64(irp + 0xB8U);
    U64 sysbuf = rd64(irp + 0x18U);
    ULONG code = rd32((const UCHAR *)stack + 0x18U);
    ULONG ib = rd32((const UCHAR *)stack + 0x10U);
    ULONG ob = rd32((const UCHAR *)stack + 0x08U);
    UCHAR *buf = (UCHAR *)(U64)sysbuf;

    if (code == IOCTL_DBG_XOR && ib == 4U && ob >= 4U && buf) {
        ULONG in_val = rd32(buf);
        if (DbgPrintEx(0x45U, 2U, "ioctl code=%x val=%u\\n", code, in_val) != 0U) {
            complete_irp(irp, (NTSTATUS)0xC0D00001UL, 0);
            return (NTSTATUS)0xC0D00001UL;
        }
        for (int i = 0; i < 4; ++i) buf[i] = (UCHAR)(buf[i] ^ 0x5AU);
        complete_irp(irp, 0, 4U);
        return 0;
    }
    if (DbgPrintEx(0x45U, 3U, "reject ioctl %x\n", code) != 0U) {
        complete_irp(irp, (NTSTATUS)0xC0D00002UL, 0);
        return (NTSTATUS)0xC0D00002UL;
    }
    complete_irp(irp, (NTSTATUS)0xC0000010UL, 0U); /* STATUS_INVALID_DEVICE_REQUEST */
    return (NTSTATUS)0xC0000010UL;
}

static void dbg_unload(void *driver_object) {
    DRIVER_OBJECT_MINI *d = (DRIVER_OBJECT_MINI *)driver_object;
    if (g_dev) {
        IoDeleteDevice(g_dev);
        g_dev = 0;
    }
    (void)d;
}

NTSTATUS DriverEntry(void *DriverObject, void *RegistryPath) {
    DRIVER_OBJECT_MINI *d = (DRIVER_OBJECT_MINI *)DriverObject;
    (void)RegistryPath;
    if (!DriverObject || !g_fmt_anchor || !*g_fmt_anchor) return -1;
    if (DbgPrintEx(1U, 4U, "dbg fixture entry\n") != 0U) return (NTSTATUS)0xC0D00010UL;
    if (DbgPrintEx(0x45U, 2U, "fmt %x %u %d %s %%\n", 0x1A2BU, 77U, -3,
                   "okstr") != 0U) return (NTSTATUS)0xC0D00011UL;

    /* Negative DbgPrintEx inputs return explicit error codes without crashing. */
    if (DbgPrintEx(0U, 0U, "%*d", 3, 4) != 0xC000000DU) return (NTSTATUS)0xC0D00012UL;
    if (DbgPrintEx(0U, 0U, "%s", (const char *)0xFFFFFFF0ULL) != 0xC000000DU)
        return (NTSTATUS)0xC0D00013UL;
    if (DbgPrintEx(0U, 0U, "%wZ", 0) != 0xC000000DU) return (NTSTATUS)0xC0D00014UL;

    void *dev = 0;
    if (IoCreateDevice(DriverObject, 0U, 0, 0x22U, 0U, 0U, &dev) != 0 || !dev)
        return (NTSTATUS)0xC0D00015UL;
    g_dev = dev;
    d->MajorFunction[0] = (void *)&create_close_cb;  /* IRP_MJ_CREATE */
    d->MajorFunction[2] = (void *)&create_close_cb;  /* IRP_MJ_CLOSE */
    d->MajorFunction[14] = (void *)&ioctl_cb;        /* IRP_MJ_DEVICE_CONTROL */
    d->DriverUnload = dbg_unload;
    return 0;
}

