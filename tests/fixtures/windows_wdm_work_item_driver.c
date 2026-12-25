/*
 * OS-authored work item fixture (NOT a third-party Microsoft driver).
 * Positive mode (WI_NEG_MODE=0): queues a boot work item in DriverEntry and
 * verifies it has NOT run inline before DriverEntry returns; IOCTL callbacks
 * exercise queue/drain observation, free-of-never-queued, self-free in callback.
 * Negative modes WI_NEG_MODE=1..11 test specific fail-closed guards or
 * lifecycle contracts inside guest execution (never run on Windows host).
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
_Static_assert(__builtin_offsetof(DRIVER_OBJECT_MINI, DriverUnload) == 0x68U, "unload off");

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
__declspec(dllimport) void KeRaiseIrql(ULONG NewIrql, KIRQL *OldIrql);

#define WI_IOCTL_OP  ((ULONG)0x00224800U)
#define WI_IOCTL_BAD ((ULONG)0x00224808U)

static void *g_dev;
static void *g_wi_boot;
static void *g_wi_main;
static void *g_leak_wi __attribute__((used));
static UCHAR g_anchor_buf[16] = {1, 2, 3, 4};
static UCHAR * volatile g_anchor_ptr = g_anchor_buf;

static ULONG g_cb_count;
static ULONG g_self_free_count;
static ULONG g_boot_inline_clean;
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

static void __attribute__((used)) work_cb_record(PDEVICE_OBJECT dev, void *ctx) {
    g_last_ctx_val = (U64)(U64 *)ctx;
    g_last_dev_val = (U64)(U64 *)dev;
    g_last_irql = (ULONG)KeGetCurrentIrql();
    ++g_cb_count;
}

static void __attribute__((used)) work_cb_self_free(PDEVICE_OBJECT dev, void *ctx) {
    (void)dev;
    ++g_self_free_count;
    ++g_cb_count;
    if (ctx) IoFreeWorkItem((PIO_WORKITEM)ctx);
}

static void __attribute__((used)) work_cb_self_free_then_queue(PDEVICE_OBJECT dev, void *ctx) {
    (void)dev;
    IoFreeWorkItem((PIO_WORKITEM)ctx);
    IoQueueWorkItem((PIO_WORKITEM)ctx, work_cb_record, 1U, ctx);
}

static void __attribute__((used)) work_cb_requeue_storm(PDEVICE_OBJECT dev, void *ctx) {
    (void)dev;
    ++g_cb_count;
    IoQueueWorkItem((PIO_WORKITEM)ctx, work_cb_requeue_storm, 1U, ctx);
}

static void __attribute__((used)) work_cb_non_passive(PDEVICE_OBJECT dev, void *ctx) {
    KIRQL old_irql = 0U;
    (void)dev; (void)ctx;
    KeRaiseIrql(2U, &old_irql);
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

    if (code == WI_IOCTL_OP && ib >= 8U && ob >= 64U && buf) {
        ULONG op = rd32(buf);
        for (int i = 0; i < 64; ++i) buf[i] = 0U;
        wr32(buf + 56U, 0x57494954U);
        if (op == 1U) {
            if (!g_wi_main) g_wi_main = IoAllocateWorkItem((PDEVICE_OBJECT)g_dev);
            if (!g_wi_main) { complete_irp(irp, (NTSTATUS)0xC000009AUL, 0U); return (NTSTATUS)0xC000009AUL; }
            ULONG before = g_cb_count;
            IoQueueWorkItem((PIO_WORKITEM)g_wi_main, work_cb_record, 1U,
                            (void *)(U64)0x1122334455667788ULL);
            ULONG after = g_cb_count;
            wr32(buf, before);
            wr32(buf + 4U, after);
            wr32(buf + 8U, (before == after) ? 1U : 0U);
            wr64(buf + 16U, 0x1122334455667788ULL);
            complete_irp(irp, 0, 64U);
            return 0;
        }
        if (op == 2U) {
            wr32(buf, g_cb_count);
            wr32(buf + 4U, g_self_free_count);
            wr32(buf + 8U, g_boot_inline_clean);
            wr32(buf + 12U, g_last_irql);
            wr64(buf + 16U, g_last_ctx_val);
            wr64(buf + 24U, g_last_dev_val);
            wr64(buf + 32U, (U64)(U64 *)g_dev);
            wr64(buf + 40U, (U64)(U64 *)g_wi_main);
            complete_irp(irp, 0, 64U);
            return 0;
        }
        if (op == 3U) {
            PIO_WORKITEM t = IoAllocateWorkItem((PDEVICE_OBJECT)g_dev);
            if (!t) { complete_irp(irp, (NTSTATUS)0xC000009AUL, 0U); return (NTSTATUS)0xC000009AUL; }
            IoFreeWorkItem(t);
            wr32(buf, 1U);
            complete_irp(irp, 0, 64U);
            return 0;
        }
        if (op == 4U) {
            PIO_WORKITEM s = IoAllocateWorkItem((PDEVICE_OBJECT)g_dev);
            if (!s) { complete_irp(irp, (NTSTATUS)0xC000009AUL, 0U); return (NTSTATUS)0xC000009AUL; }
            wr32(buf, g_self_free_count);
            IoQueueWorkItem(s, work_cb_self_free, 1U, (void *)(U64)(U64 *)s);
            wr32(buf + 4U, (g_self_free_count != rd32(buf)) ? 0U : 1U);
            complete_irp(irp, 0, 64U);
            return 0;
        }
    }
    complete_irp(irp, (NTSTATUS)0xC0000010UL, 0U);
    return (NTSTATUS)0xC0000010UL;
}

static void __attribute__((used)) wi_unload(void *driver_object) {
    (void)driver_object;
    if (g_wi_main) { IoFreeWorkItem((PIO_WORKITEM)g_wi_main); g_wi_main = 0; }
    if (g_wi_boot) { IoFreeWorkItem((PIO_WORKITEM)g_wi_boot); g_wi_boot = 0; }
    /* Intentionally do NOT free g_leak_wi in WI_NEG_MODE == 10. */
    if (g_dev) { IoDeleteDevice((PDEVICE_OBJECT)g_dev); g_dev = 0; }
}

NTSTATUS DriverEntry(void *DriverObject, void *RegistryPath) {
    DRIVER_OBJECT_MINI *d = (DRIVER_OBJECT_MINI *)DriverObject;
    (void)RegistryPath;
    if (!DriverObject || !g_anchor_ptr) return (NTSTATUS)0xC0B200FEUL;

    void *dev = 0;
    if (IoCreateDevice(DriverObject, 0U, 0, 0x22U, 0U, 0U, &dev) != 0 || !dev)
        return (NTSTATUS)0xC0B200FDUL;
    g_dev = dev;
    d->MajorFunction[0] = (void *)&create_close_cb;
    d->MajorFunction[2] = (void *)&create_close_cb;
    d->MajorFunction[14] = (void *)&ioctl_cb;
    d->DriverUnload = wi_unload;

#if defined(WI_NEG_MODE) && WI_NEG_MODE == 1
    {
        PIO_WORKITEM w = IoAllocateWorkItem((PDEVICE_OBJECT)g_dev);
        if (!w) return (NTSTATUS)0xC0B200FCUL;
        IoFreeWorkItem(w);
        IoQueueWorkItem(w, work_cb_record, 1U, 0); /* queue after free -> reject */
        return (NTSTATUS)0xC0B2EE01UL;
    }
#elif defined(WI_NEG_MODE) && WI_NEG_MODE == 2
    {
        PIO_WORKITEM w = IoAllocateWorkItem((PDEVICE_OBJECT)g_dev);
        if (!w) return (NTSTATUS)0xC0B200FCUL;
        IoFreeWorkItem(w);
        IoFreeWorkItem(w); /* double free -> reject */
        return (NTSTATUS)0xC0B2EE02UL;
    }
#elif defined(WI_NEG_MODE) && WI_NEG_MODE == 3
    {
        PIO_WORKITEM w = IoAllocateWorkItem((PDEVICE_OBJECT)g_dev);
        if (!w) return (NTSTATUS)0xC0B200FCUL;
        IoQueueWorkItem(w, work_cb_record, 1U, 0);
        IoQueueWorkItem(w, work_cb_record, 1U, 0); /* duplicate queue -> reject */
        return (NTSTATUS)0xC0B2EE03UL;
    }
#elif defined(WI_NEG_MODE) && WI_NEG_MODE == 4
    {
        PIO_WORKITEM w = IoAllocateWorkItem((PDEVICE_OBJECT)g_dev);
        if (!w) return (NTSTATUS)0xC0B200FCUL;
        IoQueueWorkItem(w, work_cb_record, 1U, 0);
        IoFreeWorkItem(w); /* free still-queued item -> reject */
        return (NTSTATUS)0xC0B2EE04UL;
    }
#elif defined(WI_NEG_MODE) && WI_NEG_MODE == 5
    {
        PIO_WORKITEM w = IoAllocateWorkItem((PDEVICE_OBJECT)g_dev);
        if (!w) return (NTSTATUS)0xC0B200FCUL;
        IoQueueWorkItem(w, work_cb_record, 0U /* CriticalWorkQueue */, 0);
        return (NTSTATUS)0xC0B2EE05UL;
    }
#elif defined(WI_NEG_MODE) && WI_NEG_MODE == 6
    {
        PIO_WORKITEM w = IoAllocateWorkItem((PDEVICE_OBJECT)g_dev);
        if (!w) return (NTSTATUS)0xC0B200FCUL;
        IoQueueWorkItem(w, (PIO_WORKITEM_ROUTINE)(U64)0x100000000ULL, 1U, 0);
        return (NTSTATUS)0xC0B2EE06UL;
    }
#elif defined(WI_NEG_MODE) && WI_NEG_MODE == 7
    /* DeviceObject ownership: DriverObject is not a registered DEVICE_OBJECT. */
    {
        PIO_WORKITEM w = IoAllocateWorkItem(DriverObject);
        if (w) return (NTSTATUS)0xC0B2EE07UL; /* must have failed */
        return 0;
    }
#elif defined(WI_NEG_MODE) && WI_NEG_MODE == 8
    {
        PIO_WORKITEM w = IoAllocateWorkItem((PDEVICE_OBJECT)g_dev);
        if (!w) return (NTSTATUS)0xC0B200FCUL;
        IoQueueWorkItem(w, work_cb_self_free_then_queue, 1U, (void *)(U64)(U64 *)w);
        return 0; /* drains in idle loop -> self-free-then-queue faults */
    }
#elif defined(WI_NEG_MODE) && WI_NEG_MODE == 9
    {
        PIO_WORKITEM w = IoAllocateWorkItem((PDEVICE_OBJECT)g_dev);
        if (!w) return (NTSTATUS)0xC0B200FCUL;
        IoQueueWorkItem(w, work_cb_non_passive, 1U, 0);
        return 0; /* callback returns at DISPATCH IRQL=2 -> fail closed */
    }
#elif defined(WI_NEG_MODE) && WI_NEG_MODE == 10
    g_leak_wi = IoAllocateWorkItem((PDEVICE_OBJECT)g_dev);
    if (!g_leak_wi) return (NTSTATUS)0xC0B200FCUL;
    return 0; /* never freed in DriverUnload -> leak fail-closed on STOP */
#elif defined(WI_NEG_MODE) && WI_NEG_MODE == 11
    {
        PIO_WORKITEM w = IoAllocateWorkItem((PDEVICE_OBJECT)g_dev);
        if (!w) return (NTSTATUS)0xC0B200FCUL;
        IoQueueWorkItem(w, work_cb_requeue_storm, 1U, (void *)(U64)(U64 *)w);
        return 0; /* infinite self-requeue exceeds STOP drain budget */
    }
#else
    g_wi_boot = IoAllocateWorkItem((PDEVICE_OBJECT)g_dev);
    if (!g_wi_boot) return (NTSTATUS)0xC0B20001UL;
    IoQueueWorkItem((PIO_WORKITEM)g_wi_boot, work_cb_record, 1U,
                    (void *)(U64)0x1234ABCDULL);
    g_boot_inline_clean = (g_cb_count == 0U) ? 1U : 0U;
    if (!g_boot_inline_clean) return (NTSTATUS)0xC0B20002UL;
    return 0;
#endif
}
