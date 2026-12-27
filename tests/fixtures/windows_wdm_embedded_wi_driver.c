/*
 * OS-authored IoSizeof/IoInitialize/IoUninitialize fixture (not a Microsoft driver).
 * Uses DeviceExtension interior storage (pool-backed, non-16-aligned interior
 * offsets) for caller-initialized work items alongside IoAllocateWorkItem pool
 * handles in the same context table. Positive mode runs in OS and Host tests.
 */

typedef unsigned char UCHAR;
typedef unsigned short USHORT;
typedef unsigned int ULONG;
typedef int NTSTATUS;
typedef unsigned char KIRQL;
typedef unsigned long long U64;

typedef void *PDEVICE_OBJECT;
typedef void *PIO_WORKITEM;
typedef void (*PIO_WORKITEM_ROUTINE)(PDEVICE_OBJECT DeviceObject, void *Context);

typedef struct _DRIVER_OBJECT_MINI {
    USHORT Type;
    USHORT Size;
    UCHAR pad4[4];
    void *DeviceObject;
    UCHAR pad16[0x68U - 16U];
    void (*DriverUnload)(void *DriverObject);
    void *MajorFunction[28];
} DRIVER_OBJECT_MINI;

_Static_assert(sizeof(ULONG) == 4U, "ULONG 4");
_Static_assert(__builtin_offsetof(DRIVER_OBJECT_MINI, MajorFunction) == 0x70U, "major off");

__declspec(dllimport) ULONG IoSizeofWorkItem(void);
__declspec(dllimport) void IoInitializeWorkItem(void *IoObject, PIO_WORKITEM IoWorkItem);
__declspec(dllimport) void IoUninitializeWorkItem(PIO_WORKITEM IoWorkItem);
__declspec(dllimport) PIO_WORKITEM IoAllocateWorkItem(PDEVICE_OBJECT DeviceObject);
__declspec(dllimport) void IoFreeWorkItem(PIO_WORKITEM IoWorkItem);
__declspec(dllimport) void IoQueueWorkItem(PIO_WORKITEM IoWorkItem,
    PIO_WORKITEM_ROUTINE WorkerRoutine, ULONG QueueType, void *Context);
__declspec(dllimport) NTSTATUS IoCreateDevice(void *DriverObject,
    ULONG DeviceExtensionSize, void *DeviceName, ULONG DeviceType,
    ULONG DeviceCharacteristics, UCHAR Exclusive, void **DeviceObject);
__declspec(dllimport) void IoDeleteDevice(void *DeviceObject);
__declspec(dllimport) void IofCompleteRequest(void *Irp, UCHAR PriorityBoost);
__declspec(dllimport) UCHAR KeGetCurrentIrql(void);

#define EMB_IOCTL      ((ULONG)0x00224C00U)
#define EMB_IOCTL_BAD  ((ULONG)0x00224C08U)
#define DEV_EXT_SIZE   192U

static void *g_dev;
static void *g_pool_wi;
static void *g_ext1; /* DeviceExtension + 24 (interior, 8-aligned not 16) */
static void *g_ext2; /* DeviceExtension + 104 (interior, 8-aligned not 16) */
static UCHAR g_static_store[64] __attribute__((used)) __attribute__((aligned(16)));
static UCHAR g_anchor_buf[16] = {1, 2, 3, 4};
static UCHAR * volatile g_anchor_ptr = g_anchor_buf;

static ULONG g_ext1_registered;
static ULONG g_ext2_registered;
static ULONG g_emb_cb_count;
static ULONG g_self_uninit_count;
static ULONG g_sizeof_seen;
static ULONG g_storage_preserved;
static ULONG g_last_irql;
static U64 g_last_ctx_val;
static U64 g_last_dev_val;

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

static int __attribute__((used)) ext_bytes_are(UCHAR *p, UCHAR val) {
    for (int i = 0; i < 64; ++i) if (p[i] != val) return 0;
    return 1;
}

static void __attribute__((used)) emb_cb_record(PDEVICE_OBJECT dev, void *ctx) {
    g_last_ctx_val = (U64)(U64 *)ctx;
    g_last_dev_val = (U64)(U64 *)dev;
    g_last_irql = (ULONG)KeGetCurrentIrql();
    ++g_emb_cb_count;
}

static void __attribute__((used)) emb_cb_self_uninit(PDEVICE_OBJECT dev, void *ctx) {
    (void)dev;
    ++g_self_uninit_count;
    ++g_emb_cb_count;
    g_last_irql = (ULONG)KeGetCurrentIrql();
    IoUninitializeWorkItem((PIO_WORKITEM)ctx);
    /* Context is ext2 handle in positive self-uninit path. */
    g_ext2_registered = 0U;
}

static void __attribute__((used)) emb_cb_self_uninit_then_queue(PDEVICE_OBJECT dev, void *ctx) {
    (void)dev;
    IoUninitializeWorkItem((PIO_WORKITEM)ctx);
    IoQueueWorkItem((PIO_WORKITEM)ctx, emb_cb_record, 1U, 0);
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

    if (code == EMB_IOCTL && ib >= 8U && ob >= 64U && buf) {
        ULONG op = rd32(buf);
        for (int i = 0; i < 64; ++i) buf[i] = 0U;
        if (op == 1U) {
            wr32(buf, g_emb_cb_count);
            wr32(buf + 4U, g_self_uninit_count);
            wr32(buf + 8U, g_sizeof_seen);
            wr32(buf + 12U, g_storage_preserved);
            wr32(buf + 16U, g_last_irql);
            wr32(buf + 20U, g_ext1_registered);
            wr64(buf + 24U, g_last_ctx_val);
            wr64(buf + 32U, g_last_dev_val);
            wr64(buf + 40U, (U64)(U64 *)g_dev);
            wr64(buf + 48U, (U64)(U64 *)g_ext1);
            wr32(buf + 56U, g_ext2_registered);
            wr32(buf + 60U, 0x454D5731U);
            complete_irp(irp, 0, 64U);
            return 0;
        }
        if (op == 2U) {
            /* Legal uninitialize of idle embedded item then re-initialize and queue. */
            if (!g_ext1_registered) {
                complete_irp(irp, (NTSTATUS)0xC0E300F1UL, 0U);
                return (NTSTATUS)0xC0E300F1UL;
            }
            IoUninitializeWorkItem((PIO_WORKITEM)g_ext1);
            g_ext1_registered = 0U;
            IoInitializeWorkItem(g_dev, (PIO_WORKITEM)g_ext1);
            g_ext1_registered = 1U;
            ULONG before = g_emb_cb_count;
            IoQueueWorkItem((PIO_WORKITEM)g_ext1, emb_cb_record, 1U,
                            (void *)(U64)0xCAFE123456789ABCULL);
            ULONG after = g_emb_cb_count;
            wr32(buf, before);
            wr32(buf + 4U, after);
            wr32(buf + 8U, (before == after) ? 1U : 0U);
            complete_irp(irp, 0, 64U);
            return 0;
        }
        if (op == 3U) {
            /* Self-uninitialize inside callback on ext2 (re-init first if needed). */
            if (!g_ext2_registered) {
                IoInitializeWorkItem(g_dev, (PIO_WORKITEM)g_ext2);
                g_ext2_registered = 1U;
            }
            ULONG before = g_self_uninit_count;
            IoQueueWorkItem((PIO_WORKITEM)g_ext2, emb_cb_self_uninit, 1U,
                            (void *)(U64)(U64 *)g_ext2);
            ULONG after = g_self_uninit_count;
            wr32(buf, before);
            wr32(buf + 4U, after);
            wr32(buf + 8U, (before == after) ? 1U : 0U);
            complete_irp(irp, 0, 64U);
            return 0;
        }
    }
    complete_irp(irp, (NTSTATUS)0xC0000010UL, 0U);
    return (NTSTATUS)0xC0000010UL;
}

static void __attribute__((used)) emb_unload(void *driver_object) {
    (void)driver_object;
    if (g_ext1_registered) { IoUninitializeWorkItem((PIO_WORKITEM)g_ext1); g_ext1_registered = 0U; }
    if (g_ext2_registered) { IoUninitializeWorkItem((PIO_WORKITEM)g_ext2); g_ext2_registered = 0U; }
    if (g_pool_wi) { IoFreeWorkItem((PIO_WORKITEM)g_pool_wi); g_pool_wi = 0; }
    if (g_dev) { IoDeleteDevice((PDEVICE_OBJECT)g_dev); g_dev = 0; }
}

NTSTATUS DriverEntry(void *DriverObject, void *RegistryPath) {
    DRIVER_OBJECT_MINI *d = (DRIVER_OBJECT_MINI *)DriverObject;
    (void)RegistryPath;
    if (!DriverObject || !g_anchor_ptr) return (NTSTATUS)0xC0E300FEUL;

    void *dev = 0;
    if (IoCreateDevice(DriverObject, DEV_EXT_SIZE, 0, 0x22U, 0U, 0U, &dev) != 0 || !dev)
        return (NTSTATUS)0xC0E300FDUL;
    g_dev = dev;
    d->MajorFunction[0] = (void *)&create_close_cb;
    d->MajorFunction[2] = (void *)&create_close_cb;
    d->MajorFunction[14] = (void *)&ioctl_cb;
    d->DriverUnload = emb_unload;

    U64 ext_base = rd64((const UCHAR *)dev + 0x40U); /* DEVICE_OBJECT.DeviceExtension */
    g_ext1 = (void *)(U64)(ext_base + 24U);
    g_ext2 = (void *)(U64)(ext_base + 104U);
    g_ext1_registered = 0U;
    g_ext2_registered = 0U;

#if defined(EMB_NEG_MODE) && EMB_NEG_MODE == 1
    /* Cross-free: IoFreeWorkItem on an IoInitializeWorkItem item -> reject. */
    IoInitializeWorkItem(dev, (PIO_WORKITEM)g_ext1);
    IoFreeWorkItem((PIO_WORKITEM)g_ext1);
    return (NTSTATUS)0xC0E3EE01UL;
#elif defined(EMB_NEG_MODE) && EMB_NEG_MODE == 2
    /* Cross-uninit: IoUninitializeWorkItem on IoAllocateWorkItem item -> reject. */
    g_pool_wi = IoAllocateWorkItem((PDEVICE_OBJECT)dev);
    if (!g_pool_wi) return (NTSTATUS)0xC0E300FCUL;
    IoUninitializeWorkItem((PIO_WORKITEM)g_pool_wi);
    return (NTSTATUS)0xC0E3EE02UL;
#elif defined(EMB_NEG_MODE) && EMB_NEG_MODE == 3
    /* Uninitialize while still queued -> reject. */
    IoInitializeWorkItem(dev, (PIO_WORKITEM)g_ext1);
    IoQueueWorkItem((PIO_WORKITEM)g_ext1, emb_cb_record, 1U, 0);
    IoUninitializeWorkItem((PIO_WORKITEM)g_ext1);
    return (NTSTATUS)0xC0E3EE03UL;
#elif defined(EMB_NEG_MODE) && EMB_NEG_MODE == 4
    /* Use after uninitialize (queue after uninit) -> reject. */
    IoInitializeWorkItem(dev, (PIO_WORKITEM)g_ext1);
    IoUninitializeWorkItem((PIO_WORKITEM)g_ext1);
    IoQueueWorkItem((PIO_WORKITEM)g_ext1, emb_cb_record, 1U, 0);
    return (NTSTATUS)0xC0E3EE04UL;
#elif defined(EMB_NEG_MODE) && EMB_NEG_MODE == 5
    /* Double uninitialize -> reject. */
    IoInitializeWorkItem(dev, (PIO_WORKITEM)g_ext1);
    IoUninitializeWorkItem((PIO_WORKITEM)g_ext1);
    IoUninitializeWorkItem((PIO_WORKITEM)g_ext1);
    return (NTSTATUS)0xC0E3EE05UL;
#elif defined(EMB_NEG_MODE) && EMB_NEG_MODE == 6
    /* Non-pool storage (static .data) -> reject non-paged pool requirement. */
    IoInitializeWorkItem(dev, (PIO_WORKITEM)g_static_store);
    return (NTSTATUS)0xC0E3EE06UL;
#elif defined(EMB_NEG_MODE) && EMB_NEG_MODE == 7
    /* Callback self-uninitialize then re-queue -> queue rejected in callback. */
    IoInitializeWorkItem(dev, (PIO_WORKITEM)g_ext1);
    IoQueueWorkItem((PIO_WORKITEM)g_ext1, emb_cb_self_uninit_then_queue, 1U,
                    (void *)(U64)(U64 *)g_ext1);
    return 0;
#elif defined(EMB_NEG_MODE) && EMB_NEG_MODE == 8
    /* IoObject not a registered DEVICE_OBJECT (DriverObject) -> reject. */
    {
        void *pool_stor = IoAllocateWorkItem((PDEVICE_OBJECT)dev);
        (void)pool_stor;
        if (!pool_stor) return (NTSTATUS)0xC0E300FCUL;
        /* Allocate a separate non-workitem pool buffer via device ext + 24 is fine
         * for storage; the failing condition here is IoObject == DriverObject. */
        IoInitializeWorkItem(DriverObject, (PIO_WORKITEM)g_ext1);
        return (NTSTATUS)0xC0E3EE08UL;
    }
#else
    g_sizeof_seen = IoSizeofWorkItem();
    if (g_sizeof_seen != 64U) return (NTSTATUS)0xC0E30001UL;

    /* Fill ext1 storage with pattern and verify model never touches it. */
    UCHAR *s1 = (UCHAR *)g_ext1;
    for (int i = 0; i < 64; ++i) s1[i] = 0xA5U;
    IoInitializeWorkItem(dev, (PIO_WORKITEM)g_ext1);
    IoUninitializeWorkItem((PIO_WORKITEM)g_ext1); /* legal never-queued uninit */
    g_storage_preserved = ext_bytes_are(s1, 0xA5U) ? 1U : 0U;
    if (!g_storage_preserved) return (NTSTATUS)0xC0E30002UL;

    /* Re-initialize ext1 and queue it in DriverEntry (drains later in idle loop). */
    IoInitializeWorkItem(dev, (PIO_WORKITEM)g_ext1);
    g_ext1_registered = 1U;
    IoQueueWorkItem((PIO_WORKITEM)g_ext1, emb_cb_record, 1U, (void *)(U64)0x77778888ULL);
    if (g_emb_cb_count != 0U) return (NTSTATUS)0xC0E30003UL; /* must not inline */

    /* Also initialize ext2 idle and one IoAllocateWorkItem pool item so both
     * kinds coexist and are cleaned with their exact pairings in DriverUnload. */
    IoInitializeWorkItem(dev, (PIO_WORKITEM)g_ext2);
    g_ext2_registered = 1U;
    g_pool_wi = IoAllocateWorkItem((PDEVICE_OBJECT)dev);
    if (!g_pool_wi) return (NTSTATUS)0xC0E30004UL;
    return 0;
#endif
}
