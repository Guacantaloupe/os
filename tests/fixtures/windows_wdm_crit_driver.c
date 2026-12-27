/*
 * OS-authored critical-region fixture (NOT a third-party Microsoft driver).
 * Imports KeEnterCriticalRegion, KeLeaveCriticalRegion, KeGetCurrentIrql,
 * IoCreateDevice, IoDeleteDevice, IofCompleteRequest.
 * Default: DriverEntry and IOCTL run nested critical regions checking IRQL
 * unchanged. -DCRIT_UNBALANCED_LEAVE: calls KeLeaveCriticalRegion at depth 0
 * to test OS fail-closed rejection of unbalanced Leave.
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

_Static_assert(__builtin_offsetof(DRIVER_OBJECT_MINI, MajorFunction) == 0x70U, "major off");

__declspec(dllimport) void KeEnterCriticalRegion(void);
__declspec(dllimport) void KeLeaveCriticalRegion(void);
__declspec(dllimport) UCHAR KeGetCurrentIrql(void);
__declspec(dllimport) NTSTATUS IoCreateDevice(void *DriverObject,
    ULONG DeviceExtensionSize, void *DeviceName, ULONG DeviceType,
    ULONG DeviceCharacteristics, UCHAR Exclusive, void **DeviceObject);
__declspec(dllimport) void IoDeleteDevice(void *DeviceObject);
__declspec(dllimport) void IofCompleteRequest(void *Irp, UCHAR PriorityBoost);

#define CRIT_IOCTL_XOR ((ULONG)0x00223000U)
#define CRIT_IOCTL_BAD ((ULONG)0x00223008U)

static void *g_dev;
static UCHAR g_anchor_obj[8] = {1, 2, 3, 4, 5, 6, 7, 8};
static UCHAR * volatile g_anchor_ptr = g_anchor_obj;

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

    if (code == CRIT_IOCTL_XOR && ib == 4U && ob >= 4U && buf) {
        KeEnterCriticalRegion();
        KeEnterCriticalRegion();
        if (KeGetCurrentIrql() != 0U) {
            KeLeaveCriticalRegion();
            KeLeaveCriticalRegion();
            complete_irp(irp, (NTSTATUS)0xC0C10001UL, 0);
            return (NTSTATUS)0xC0C10001UL;
        }
        for (int i = 0; i < 4; ++i) buf[i] = (UCHAR)(buf[i] ^ 0x5AU);
        KeLeaveCriticalRegion();
        KeLeaveCriticalRegion();
        complete_irp(irp, 0, 4U);
        return 0;
    }
    complete_irp(irp, (NTSTATUS)0xC0000010UL, 0U);
    return (NTSTATUS)0xC0000010UL;
}

static void __attribute__((used)) crit_unload(void *driver_object) {
    (void)driver_object;
    if (g_dev) { IoDeleteDevice(g_dev); g_dev = 0; }
}

NTSTATUS DriverEntry(void *DriverObject, void *RegistryPath) {
    (void)RegistryPath;
    if (!DriverObject || !g_anchor_ptr || !g_anchor_ptr[0]) return (NTSTATUS)0xC0C100F0UL;

#ifdef CRIT_UNBALANCED_LEAVE
    /* Deliberate unbalanced Leave at depth 0: must fail closed (never returns 0 normally). */
    KeLeaveCriticalRegion();
    return (NTSTATUS)0xC0C1EE00UL; /* reached only if model erroneously accepts underflow */
#else
    DRIVER_OBJECT_MINI *d = (DRIVER_OBJECT_MINI *)DriverObject;
    if (KeGetCurrentIrql() != 0U) return (NTSTATUS)0xC0C10002UL;
    KeEnterCriticalRegion();
    KeEnterCriticalRegion();
    if (KeGetCurrentIrql() != 0U) return (NTSTATUS)0xC0C10003UL;
    KeEnterCriticalRegion();
    KeEnterCriticalRegion();
    for (int i = 0; i < 4; ++i) KeLeaveCriticalRegion();
    if (KeGetCurrentIrql() != 0U) return (NTSTATUS)0xC0C10004UL;
    /* Non-uniform balanced pattern: +2, -1, +3, -3, -1. */
    KeEnterCriticalRegion(); KeEnterCriticalRegion();
    KeLeaveCriticalRegion();
    KeEnterCriticalRegion(); KeEnterCriticalRegion(); KeEnterCriticalRegion();
    KeLeaveCriticalRegion(); KeLeaveCriticalRegion(); KeLeaveCriticalRegion();
    KeLeaveCriticalRegion();
    if (KeGetCurrentIrql() != 0U) return (NTSTATUS)0xC0C10005UL;

    void *dev = 0;
    if (IoCreateDevice(DriverObject, 0U, 0, 0x22U, 0U, 0U, &dev) != 0 || !dev)
        return (NTSTATUS)0xC0C10006UL;
    g_dev = dev;
    d->MajorFunction[0] = (void *)&create_close_cb;
    d->MajorFunction[2] = (void *)&create_close_cb;
    d->MajorFunction[14] = (void *)&ioctl_cb;
    d->DriverUnload = crit_unload;
    return 0;
#endif
}
