/*
 * OS-authored IoQueueWorkItemEx / ExQueueWorkItem fixture (not a Microsoft driver).
 * Verifies official distinct callback ABIs, QueueType rules and WORK_QUEUE_ITEM
 * field layout. Positive mode runs in OS and Host tests.
 */

typedef unsigned char UCHAR;
typedef unsigned short USHORT;
typedef unsigned int ULONG;
typedef int NTSTATUS;
typedef unsigned long long U64;

typedef void *PDEVICE_OBJECT;
typedef void *PIO_WORKITEM;
typedef void (*PIO_WORKITEM_ROUTINE)(PDEVICE_OBJECT DeviceObject, void *Context);
typedef void (*PIO_WORKITEM_ROUTINE_EX)(void *IoObject, void *Context, PIO_WORKITEM IoWorkItem);
typedef void (*PWORKER_THREAD_ROUTINE)(void *Parameter);

typedef struct _WORK_QUEUE_ITEM_MINI {
    U64 Flink;
    U64 Blink;
    PWORKER_THREAD_ROUTINE WorkerRoutine;
    void *Parameter;
} WORK_QUEUE_ITEM_MINI;

typedef struct _DRIVER_OBJECT_MINI {
    USHORT Type;
    USHORT Size;
    UCHAR pad4[4];
    void *DeviceObject;
    UCHAR pad16[0x68U - 16U];
    void (*DriverUnload)(void *DriverObject);
    void *MajorFunction[28];
} DRIVER_OBJECT_MINI;

_Static_assert(sizeof(WORK_QUEUE_ITEM_MINI) == 32U, "WORK_QUEUE_ITEM size 32");
_Static_assert(__builtin_offsetof(WORK_QUEUE_ITEM_MINI, WorkerRoutine) == 16U, "routine @0x10");
_Static_assert(__builtin_offsetof(WORK_QUEUE_ITEM_MINI, Parameter) == 24U, "param @0x18");
_Static_assert(__builtin_offsetof(DRIVER_OBJECT_MINI, MajorFunction) == 0x70U, "major off");

__declspec(dllimport) void IoQueueWorkItemEx(PIO_WORKITEM IoWorkItem,
    PIO_WORKITEM_ROUTINE_EX WorkerRoutine, ULONG QueueType, void *Context);
__declspec(dllimport) void IoQueueWorkItem(PIO_WORKITEM IoWorkItem,
    PIO_WORKITEM_ROUTINE WorkerRoutine, ULONG QueueType, void *Context);
__declspec(dllimport) void ExQueueWorkItem(WORK_QUEUE_ITEM_MINI *WorkItem, ULONG QueueType);
__declspec(dllimport) PIO_WORKITEM IoAllocateWorkItem(PDEVICE_OBJECT DeviceObject);
__declspec(dllimport) void IoFreeWorkItem(PIO_WORKITEM IoWorkItem);
__declspec(dllimport) void IoInitializeWorkItem(void *IoObject, PIO_WORKITEM IoWorkItem);
__declspec(dllimport) void IoUninitializeWorkItem(PIO_WORKITEM IoWorkItem);
__declspec(dllimport) void *ExAllocatePool2(ULONG Flags, U64 NumberOfBytes, ULONG Tag);
__declspec(dllimport) void ExFreePool(void *P);
__declspec(dllimport) NTSTATUS IoCreateDevice(void *DriverObject,
    ULONG DeviceExtensionSize, void *DeviceName, ULONG DeviceType,
    ULONG DeviceCharacteristics, UCHAR Exclusive, void **DeviceObject);
__declspec(dllimport) void IoDeleteDevice(void *DeviceObject);
__declspec(dllimport) void IofCompleteRequest(void *Irp, UCHAR PriorityBoost);
__declspec(dllimport) UCHAR KeGetCurrentIrql(void);

#define EXT_IOCTL     ((ULONG)0x00224E00U)
#define EXT_IOCTL_BAD ((ULONG)0x00224E08U)
#define DEV_EXT_SIZE  256U
#define NONPAGED_FLAG 0x40U

static void *g_dev;
static void *g_pool_wi;
static void *g_ext_wi;        /* DeviceExtension + 16 (64B IO_WORKITEM storage) */
static UCHAR *g_wqi_ext;      /* DeviceExtension + 128 (32B WORK_QUEUE_ITEM) */
static void *g_wqi_pool_ptrs[8];
static ULONG g_wqi_pool_n;
static WORK_QUEUE_ITEM_MINI g_static_wqi __attribute__((used)) __attribute__((aligned(16)));
static UCHAR g_anchor_buf[16] = {1, 2, 3, 4};
static UCHAR * volatile g_anchor_ptr = g_anchor_buf;

static ULONG g_io_ex_count;
static ULONG g_ex_wqi_count;
static ULONG g_ex_pool_free_count;
static ULONG g_last_io_ex_irql;
static ULONG g_last_ex_wqi_irql;
static U64 g_io_ex_a1, g_io_ex_a2, g_io_ex_a3;
static U64 g_ex_wqi_param;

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

static void ex_init_wqi(WORK_QUEUE_ITEM_MINI *item, PWORKER_THREAD_ROUTINE routine, void *ctx) {
    item->Flink = 0U;
    item->Blink = 0U;
    item->WorkerRoutine = routine;
    item->Parameter = ctx;
}

static void __attribute__((used)) cb_io_ex(void *io_object, void *ctx, PIO_WORKITEM work_item) {
    g_io_ex_a1 = (U64)(U64 *)io_object;
    g_io_ex_a2 = (U64)(U64 *)ctx;
    g_io_ex_a3 = (U64)(U64 *)work_item;
    g_last_io_ex_irql = (ULONG)KeGetCurrentIrql();
    ++g_io_ex_count;
}

static void __attribute__((used)) cb_io_plain(PDEVICE_OBJECT dev, void *ctx) {
    g_io_ex_a1 = (U64)(U64 *)dev;
    g_io_ex_a2 = (U64)(U64 *)ctx;
    g_last_io_ex_irql = (ULONG)KeGetCurrentIrql();
    ++g_io_ex_count;
}

static void __attribute__((used)) cb_ex_wqi(void *parameter) {
    g_ex_wqi_param = (U64)(U64 *)parameter;
    g_last_ex_wqi_irql = (ULONG)KeGetCurrentIrql();
    ++g_ex_wqi_count;
}

static void __attribute__((used)) cb_ex_wqi_self_free_pool(void *parameter) {
    g_ex_wqi_param = (U64)(U64 *)parameter;
    g_last_ex_wqi_irql = (ULONG)KeGetCurrentIrql();
    ++g_ex_pool_free_count;
    ExFreePool(parameter); /* MS Learn: Ex WQI callback frees pool storage */
}

static void __attribute__((used)) cb_ex_wqi_requeue_double(void *parameter) {
    /* parameter holds WQI pointer itself */
    WORK_QUEUE_ITEM_MINI *self = (WORK_QUEUE_ITEM_MINI *)parameter;
    ++g_ex_wqi_count;
    ExQueueWorkItem(self, 1U); /* first self-requeue legal */
    ExQueueWorkItem(self, 1U); /* second while now queued must be rejected */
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

    if (code == EXT_IOCTL && ib >= 16U && ob >= 80U && buf) {
        ULONG op = rd32(buf);
        U64 in_ctx = rd64(buf + 8U);
        for (int i = 0; i < 80; ++i) buf[i] = 0U;
        wr32(buf + 76U, 0x45575449U); /* low byte of offset 76..79: magic at 76? use 72..75 magic */
        wr32(buf + 72U, 0x45575449U);
        if (op == 1U) {
            wr32(buf, g_io_ex_count);
            wr32(buf + 4U, g_ex_wqi_count);
            wr32(buf + 8U, g_ex_pool_free_count);
            wr32(buf + 12U, g_last_io_ex_irql);
            wr64(buf + 16U, g_io_ex_a1);
            wr64(buf + 24U, g_io_ex_a2);
            wr64(buf + 32U, g_io_ex_a3);
            wr64(buf + 40U, (U64)(U64 *)g_pool_wi);
            wr64(buf + 48U, (U64)(U64 *)g_ext_wi);
            wr64(buf + 56U, g_ex_wqi_param);
            wr32(buf + 64U, g_last_ex_wqi_irql);
            complete_irp(irp, 0, 80U);
            return 0;
        }
        if (op == 2U) {
            /* Queue pool item via IoQueueWorkItemEx */
            ULONG b = g_io_ex_count;
            IoQueueWorkItemEx((PIO_WORKITEM)g_pool_wi, cb_io_ex, 1U, (void *)(U64)in_ctx);
            wr32(buf, b);
            wr32(buf + 4U, g_io_ex_count);
            complete_irp(irp, 0, 80U);
            return 0;
        }
        if (op == 3U) {
            /* Queue embedded initialized item via IoQueueWorkItemEx */
            ULONG b = g_io_ex_count;
            IoQueueWorkItemEx((PIO_WORKITEM)g_ext_wi, cb_io_ex, 1U, (void *)(U64)in_ctx);
            wr32(buf, b);
            wr32(buf + 4U, g_io_ex_count);
            complete_irp(irp, 0, 80U);
            return 0;
        }
        if (op == 4U) {
            /* Queue pool-backed WQI via ExQueueWorkItem (CriticalWorkQueue=0 or Delayed=1 per input) */
            ULONG qt = (ULONG)(in_ctx & 0xFFFFFFFFULL);
            void *blk = ExAllocatePool2(NONPAGED_FLAG, 64U, 0x51575854U);
            if (!blk || g_wqi_pool_n >= 8U) {
                complete_irp(irp, (NTSTATUS)0xC000009AUL, 0U);
                return (NTSTATUS)0xC000009AUL;
            }
            g_wqi_pool_ptrs[g_wqi_pool_n++] = blk;
            WORK_QUEUE_ITEM_MINI *w = (WORK_QUEUE_ITEM_MINI *)blk;
            U64 param_tok = in_ctx >> 32U; /* pack token id in upper 32 bits? better pass fixed derived token */
            (void)param_tok;
            U64 param_val = 0x50000000ULL + (U64)g_wqi_pool_n; /* deterministic token derived from n */
            ex_init_wqi(w, cb_ex_wqi, (void *)(U64)param_val);
            ULONG b = g_ex_wqi_count;
            ExQueueWorkItem(w, qt);
            wr32(buf, b);
            wr32(buf + 4U, g_ex_wqi_count);
            wr64(buf + 16U, param_val); /* expected Parameter token */
            complete_irp(irp, 0, 80U);
            return 0;
        }
        if (op == 5U) {
            /* Self-freeing pool WQI callback (MS Learn pattern) */
            void *blk = ExAllocatePool2(NONPAGED_FLAG, 64U, 0x51575853U);
            if (!blk) { complete_irp(irp, (NTSTATUS)0xC000009AUL, 0U); return (NTSTATUS)0xC000009AUL; }
            WORK_QUEUE_ITEM_MINI *w = (WORK_QUEUE_ITEM_MINI *)blk;
            ex_init_wqi(w, cb_ex_wqi_self_free_pool, blk); /* Parameter = pool block itself */
            ULONG b = g_ex_pool_free_count;
            ExQueueWorkItem(w, 1U);
            wr32(buf, b);
            wr32(buf + 4U, g_ex_pool_free_count);
            wr64(buf + 16U, (U64)(U64 *)blk);
            complete_irp(irp, 0, 80U);
            return 0;
        }
    }
    complete_irp(irp, (NTSTATUS)0xC0000010UL, 0U);
    return (NTSTATUS)0xC0000010UL;
}

static void __attribute__((used)) ext_unload(void *driver_object) {
    (void)driver_object;
    /* Free non-self-freed pool WQI blocks (callbacks already drained by STOP). */
    for (ULONG i = 0; i < g_wqi_pool_n; ++i)
        if (g_wqi_pool_ptrs[i]) { ExFreePool(g_wqi_pool_ptrs[i]); g_wqi_pool_ptrs[i] = 0; }
    g_wqi_pool_n = 0;
    if (g_ext_wi) { IoUninitializeWorkItem((PIO_WORKITEM)g_ext_wi); g_ext_wi = 0; }
    if (g_pool_wi) { IoFreeWorkItem((PIO_WORKITEM)g_pool_wi); g_pool_wi = 0; }
    if (g_dev) { IoDeleteDevice((PDEVICE_OBJECT)g_dev); g_dev = 0; }
}

NTSTATUS DriverEntry(void *DriverObject, void *RegistryPath) {
    DRIVER_OBJECT_MINI *d = (DRIVER_OBJECT_MINI *)DriverObject;
    (void)RegistryPath;
    if (!DriverObject || !g_anchor_ptr) return (NTSTATUS)0xC0E400FEUL;

    void *dev = 0;
    if (IoCreateDevice(DriverObject, DEV_EXT_SIZE, 0, 0x22U, 0U, 0U, &dev) != 0 || !dev)
        return (NTSTATUS)0xC0E400FDUL;
    g_dev = dev;
    d->MajorFunction[0] = (void *)&create_close_cb;
    d->MajorFunction[2] = (void *)&create_close_cb;
    d->MajorFunction[14] = (void *)&ioctl_cb;
    d->DriverUnload = ext_unload;

    U64 ext_base = rd64((const UCHAR *)dev + 0x40U);
    g_ext_wi = (void *)(U64)(ext_base + 16U);
    g_wqi_ext = (UCHAR *)(U64)(ext_base + 128U);
    g_wqi_pool_n = 0;

    /* Always allocate pool + initialize embedded item (coexist origins 0 and 1). */
    g_pool_wi = IoAllocateWorkItem((PDEVICE_OBJECT)dev);
    if (!g_pool_wi) return (NTSTATUS)0xC0E400FCUL;
    IoInitializeWorkItem(dev, (PIO_WORKITEM)g_ext_wi);

#if defined(EXT_NEG_MODE) && EXT_NEG_MODE == 1
    /* IoQueueWorkItemEx with QueueType=Critical(0) -> reject (only Delayed allowed). */
    IoQueueWorkItemEx((PIO_WORKITEM)g_pool_wi, cb_io_ex, 0U, 0);
    return (NTSTATUS)0xC0E4EE01UL;
#elif defined(EXT_NEG_MODE) && EXT_NEG_MODE == 2
    /* ExQueueWorkItem with HyperCritical(2) (reserved for system) -> reject. */
    ex_init_wqi((WORK_QUEUE_ITEM_MINI *)g_wqi_ext, cb_ex_wqi, 0);
    ExQueueWorkItem((WORK_QUEUE_ITEM_MINI *)g_wqi_ext, 2U);
    return (NTSTATUS)0xC0E4EE02UL;
#elif defined(EXT_NEG_MODE) && EXT_NEG_MODE == 3
    /* Duplicate ExQueueWorkItem while still queued -> reject. */
    ex_init_wqi((WORK_QUEUE_ITEM_MINI *)g_wqi_ext, cb_ex_wqi, 0);
    ExQueueWorkItem((WORK_QUEUE_ITEM_MINI *)g_wqi_ext, 0U);
    ExQueueWorkItem((WORK_QUEUE_ITEM_MINI *)g_wqi_ext, 1U);
    return (NTSTATUS)0xC0E4EE03UL;
#elif defined(EXT_NEG_MODE) && EXT_NEG_MODE == 4
    /* Bad callback pointer passed to IoQueueWorkItemEx -> reject. */
    IoQueueWorkItemEx((PIO_WORKITEM)g_pool_wi, (PIO_WORKITEM_ROUTINE_EX)(U64)0x100000000ULL, 1U, 0);
    return (NTSTATUS)0xC0E4EE04UL;
#elif defined(EXT_NEG_MODE) && EXT_NEG_MODE == 5
    /* Invalid WorkerRoutine field inside WORK_QUEUE_ITEM struct -> reject. */
    ex_init_wqi((WORK_QUEUE_ITEM_MINI *)g_wqi_ext, (PWORKER_THREAD_ROUTINE)(U64)0x12345ULL, 0);
    ExQueueWorkItem((WORK_QUEUE_ITEM_MINI *)g_wqi_ext, 1U);
    return (NTSTATUS)0xC0E4EE05UL;
#elif defined(EXT_NEG_MODE) && EXT_NEG_MODE == 6
    /* Cross-family queue: IoQueueWorkItem on kind=2 Ex WQI handle -> reject. */
    ex_init_wqi((WORK_QUEUE_ITEM_MINI *)g_wqi_ext, cb_ex_wqi, 0);
    ExQueueWorkItem((WORK_QUEUE_ITEM_MINI *)g_wqi_ext, 1U);
    IoQueueWorkItem((PIO_WORKITEM)g_wqi_ext, cb_io_plain, 1U, 0);
    return (NTSTATUS)0xC0E4EE06UL;
#elif defined(EXT_NEG_MODE) && EXT_NEG_MODE == 7
    /* Static non-pool WORK_QUEUE_ITEM storage -> reject. */
    ex_init_wqi(&g_static_wqi, cb_ex_wqi, 0);
    ExQueueWorkItem(&g_static_wqi, 1U);
    return (NTSTATUS)0xC0E4EE07UL;
#elif defined(EXT_NEG_MODE) && EXT_NEG_MODE == 8
    /* IoQueueWorkItemEx on a kind=2 Ex WQI handle -> reject (origin must be 0/1). */
    ex_init_wqi((WORK_QUEUE_ITEM_MINI *)g_wqi_ext, cb_ex_wqi, 0);
    ExQueueWorkItem((WORK_QUEUE_ITEM_MINI *)g_wqi_ext, 1U);
    /* kind==2 origin rejects IoQueueWorkItemEx specifically */
    IoQueueWorkItemEx((PIO_WORKITEM)g_wqi_ext, cb_io_ex, 1U, 0);
    return (NTSTATUS)0xC0E4EE08UL;
#elif defined(EXT_NEG_MODE) && EXT_NEG_MODE == 9
    /* Cross-family: ExQueueWorkItem on an IoAllocateWorkItem handle with valid fields planted. */
    {
        UCHAR *p = (UCHAR *)(U64)(U64 *)g_pool_wi;
        wr64(p + 16U, (U64)(U64 *)&cb_ex_wqi); /* valid verified callback at WQI offset */
        wr64(p + 24U, (U64)0x1234ULL);         /* valid Parameter */
        ExQueueWorkItem((WORK_QUEUE_ITEM_MINI *)g_pool_wi, 1U);
        return (NTSTATUS)0xC0E4EE09UL;         /* only origin!=2 cross-family guard rejects */
    }
#elif defined(EXT_NEG_MODE) && EXT_NEG_MODE == 10
    /* Callback self-requeues once (legal) then queues again (duplicate -> reject). */
    ex_init_wqi((WORK_QUEUE_ITEM_MINI *)g_wqi_ext, cb_ex_wqi_requeue_double, g_wqi_ext);
    ExQueueWorkItem((WORK_QUEUE_ITEM_MINI *)g_wqi_ext, 1U);
    return 0; /* drains at idle loop -> second queue inside callback faults */
#else
    /* Store callback addresses in DeviceExtension tail for Host test readback. */
    wr64((UCHAR *)(U64)ext_base + 200U, (U64)(U64 *)&cb_io_ex);
    wr64((UCHAR *)(U64)ext_base + 208U, (U64)(U64 *)&cb_ex_wqi);
    wr64((UCHAR *)(U64)ext_base + 216U, (U64)(U64 *)&cb_ex_wqi_self_free_pool);
    /* Queue boot IoQueueWorkItemEx on pool item and verify not inline. */
    ULONG b = g_io_ex_count;
    IoQueueWorkItemEx((PIO_WORKITEM)g_pool_wi, cb_io_ex, 1U, (void *)(U64)0x0B0B0B0B0B0B0B0BULL);
    if (g_io_ex_count != b) return (NTSTATUS)0xC0E40001UL;
    return 0;
#endif
}
