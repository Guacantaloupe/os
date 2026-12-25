/*
 * OS-authored MDL fixture (not a Microsoft driver). Tests IoAllocateMdl /
 * MmBuildMdlForNonPagedPool / IoFreeMdl and inline MmGetSystemAddressForMdlSafe
 * semantics, plus fail-closed MmMapLockedPagesSpecifyCache / MmUnmapLockedPages.
 */

typedef unsigned char UCHAR;
typedef unsigned short USHORT;
typedef unsigned int ULONG;
typedef int NTSTATUS;
typedef unsigned long long U64;

typedef void *PMDL;
typedef struct _MDL_MINI {
    struct _MDL_MINI *Next;
    short Size;
    short MdlFlags;
    void *Process;
    void *MappedSystemVa;
    void *StartVa;
    ULONG ByteCount;
    ULONG ByteOffset;
} MDL_MINI;

_Static_assert(sizeof(MDL_MINI) == 48U, "MDL header must be 48 bytes");
_Static_assert(__builtin_offsetof(MDL_MINI, Next) == 0U, "Next @0");
_Static_assert(__builtin_offsetof(MDL_MINI, Size) == 8U, "Size @8");
_Static_assert(__builtin_offsetof(MDL_MINI, MdlFlags) == 10U, "MdlFlags @10");
_Static_assert(__builtin_offsetof(MDL_MINI, Process) == 16U, "Process @16");
_Static_assert(__builtin_offsetof(MDL_MINI, MappedSystemVa) == 24U, "MappedSystemVa @24");
_Static_assert(__builtin_offsetof(MDL_MINI, StartVa) == 32U, "StartVa @32");
_Static_assert(__builtin_offsetof(MDL_MINI, ByteCount) == 40U, "ByteCount @40");
_Static_assert(__builtin_offsetof(MDL_MINI, ByteOffset) == 44U, "ByteOffset @44");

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

__declspec(dllimport) PMDL IoAllocateMdl(void *VirtualAddress, ULONG Length,
    UCHAR SecondaryBuffer, UCHAR ChargeQuota, void *Irp);
__declspec(dllimport) void IoFreeMdl(PMDL Mdl);
__declspec(dllimport) void MmBuildMdlForNonPagedPool(PMDL Mdl);
__declspec(dllimport) void *MmMapLockedPagesSpecifyCache(PMDL Mdl,
    ULONG AccessMode, ULONG CacheType, void *RequestedAddress,
    ULONG BugCheckOnFailure, ULONG Priority);
__declspec(dllimport) void MmUnmapLockedPages(void *BaseAddress, PMDL Mdl);
__declspec(dllimport) void *ExAllocatePool2(ULONG Flags, U64 NumberOfBytes, ULONG Tag);
__declspec(dllimport) void ExFreePool(void *P);
__declspec(dllimport) NTSTATUS IoCreateDevice(void *DriverObject,
    ULONG DeviceExtensionSize, void *DeviceName, ULONG DeviceType,
    ULONG DeviceCharacteristics, UCHAR Exclusive, void **DeviceObject);
__declspec(dllimport) void IoDeleteDevice(void *DeviceObject);
__declspec(dllimport) void IofCompleteRequest(void *Irp, UCHAR PriorityBoost);
__declspec(dllimport) UCHAR KeGetCurrentIrql(void);

/* Replica of WDK km/wdm.h:30178-30184 MmGetSystemAddressForMdlSafe inline body:
 * checks MDL_MAPPED_TO_SYSTEM_VA | MDL_SOURCE_IS_NONPAGED_POOL and returns
 * MappedSystemVa directly, otherwise calls MmMapLockedPagesSpecifyCache
 * (AccessMode=KernelMode=0, CacheType=MmCached=1, RequestedAddress=NULL,
 * BugCheckOnFailure=FALSE). */
static void *mdl_sys_addr_safe(PMDL m, ULONG priority) {
    MDL_MINI *mdl = (MDL_MINI *)m;
    USHORT f = (USHORT)mdl->MdlFlags;
    if (f & (0x0001U | 0x0004U)) return mdl->MappedSystemVa;
    return MmMapLockedPagesSpecifyCache(m, 0U, 1U, (void *)0, 0U, priority);
}

#define MDL_IOCTL     ((ULONG)0x00225000U)
#define MDL_IOCTL_BAD ((ULONG)0x00225008U)
#define MDL_MAGIC     ((ULONG)0x4D444C58U)
#define NONPAGED_FLAG 0x40U

static void *g_dev;
static UCHAR *g_buf;
static PMDL g_m1;
static UCHAR g_static_buf[256] __attribute__((used)) __attribute__((aligned(16)));
static UCHAR g_anchor_buf[8] = {9, 8, 7, 6, 5, 4, 3, 2};
static UCHAR * volatile g_anchor_ptr = g_anchor_buf;

static ULONG g_selfcheck_ok;
static ULONG g_last_irql;
static ULONG g_cycle_count;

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

static void complete_irp(UCHAR *irp, NTSTATUS st, U64 info) {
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

    if (code == MDL_IOCTL && ib >= 16U && ob >= 96U && buf) {
        ULONG op = rd32(buf);
        U64 in_ctx = rd64(buf + 8U);
        for (int i = 0; i < 96; ++i) buf[i] = 0U;
        wr32(buf + 88U, MDL_MAGIC);
        if (op == 1U) {
            MDL_MINI *m = (MDL_MINI *)g_m1;
            wr32(buf + 0U, g_selfcheck_ok);
            wr32(buf + 4U, g_last_irql);
            wr32(buf + 8U, (ULONG)(USHORT)m->Size);
            wr32(buf + 12U, (ULONG)(USHORT)m->MdlFlags);
            wr64(buf + 16U, (U64)(U64 *)m->MappedSystemVa);
            wr64(buf + 24U, (U64)(U64 *)g_buf);
            wr64(buf + 32U, (U64)(U64 *)(g_buf + 0x30));
            wr32(buf + 40U, m->ByteCount);
            wr32(buf + 44U, m->ByteOffset);
            wr32(buf + 48U, g_cycle_count);
            complete_irp(irp, 0, 96U);
            return 0;
        }
        if (op == 2U) {
            /* Fresh nonpaged MDL cycle: allocate -> build -> inline sys VA ->
             * verify shared backing write -> IoFreeMdl -> verify buffer alive. */
            ULONG off = 0x2000U + (ULONG)(in_ctx & 0xFFULL);
            UCHAR token = (UCHAR)(0x40U + (ULONG)((in_ctx >> 8U) & 0x3FULL));
            PMDL m = IoAllocateMdl((void *)(g_buf + off), 0x123U, 0U, 0U, (void *)0);
            if (!m) { complete_irp(irp, (NTSTATUS)0xC0E50010UL, 0U); return (NTSTATUS)0xC0E50010UL; }
            MmBuildMdlForNonPagedPool(m);
            UCHAR *p = (UCHAR *)mdl_sys_addr_safe(m, 16U); /* NormalPagePriority=16 */
            if (p != g_buf + off) {
                IoFreeMdl(m);
                complete_irp(irp, (NTSTATUS)0xC0E50011UL, 0U);
                return (NTSTATUS)0xC0E50011UL;
            }
            p[5] = token;
            UCHAR direct_seen = g_buf[off + 5U];
            IoFreeMdl(m); /* Buffer must NOT be freed with MDL. */
            UCHAR still_there = g_buf[off + 5U];
            g_buf[off + 6U] = 0x99U; /* Prove buffer is still writable pool RAM. */
            UCHAR post_write = g_buf[off + 6U];
            if (direct_seen != token || still_there != token || post_write != 0x99U) {
                complete_irp(irp, (NTSTATUS)0xC0E50012UL, 0U);
                return (NTSTATUS)0xC0E50012UL;
            }
            ++g_cycle_count;
            wr32(buf + 0U, g_cycle_count);
            wr64(buf + 16U, (U64)(U64 *)m); /* Freed MDL pointer (info only) */
            wr64(buf + 24U, (U64)(U64 *)(g_buf + off));
            wr32(buf + 32U, still_there);
            wr32(buf + 36U, post_write);
            complete_irp(irp, 0, 96U);
            return 0;
        }
        if (op == 3U) {
            /* Official failure contract: KernelMode + BugCheckOnFailure=FALSE
             * returns NULL cleanly (no hostcall fault, no fake VA) and leaves
             * existing nonpaged MDL fields untouched. */
            MDL_MINI *m = (MDL_MINI *)g_m1;
            void *r = MmMapLockedPagesSpecifyCache(m, 0U, 1U, (void *)0, 0U, 0U);
            if (r || (USHORT)m->MdlFlags != 0x4U ||
                (U64)(U64 *)m->MappedSystemVa != (U64)(U64 *)(g_buf + 0x30)) {
                complete_irp(irp, (NTSTATUS)0xC0E50020UL, 0U);
                return (NTSTATUS)0xC0E50020UL;
            }
            wr32(buf + 0U, 1U); /* NULL-return verified */
            complete_irp(irp, 0, 96U);
            return 0;
        }
    }
    complete_irp(irp, (NTSTATUS)0xC0000010UL, 0U);
    return (NTSTATUS)0xC0000010UL;
}

static void __attribute__((used)) mdl_unload(void *driver_object) {
    (void)driver_object;
    if (g_m1) { IoFreeMdl(g_m1); g_m1 = 0; }
    if (g_buf) { ExFreePool(g_buf); g_buf = 0; }
    if (g_dev) { IoDeleteDevice(g_dev); g_dev = 0; }
}

NTSTATUS DriverEntry(void *DriverObject, void *RegistryPath) {
    DRIVER_OBJECT_MINI *d = (DRIVER_OBJECT_MINI *)DriverObject;
    (void)RegistryPath;
    if (!DriverObject || !g_anchor_ptr) return (NTSTATUS)0xC0E400FEUL;

    void *dev = 0;
    if (IoCreateDevice(DriverObject, 256U, 0, 0x22U, 0U, 0U, &dev) != 0 || !dev)
        return (NTSTATUS)0xC0E400FDUL;
    g_dev = dev;
    d->MajorFunction[0] = (void *)&create_close_cb;
    d->MajorFunction[2] = (void *)&create_close_cb;
    d->MajorFunction[14] = (void *)&ioctl_cb;
    d->DriverUnload = mdl_unload;

    g_buf = (UCHAR *)ExAllocatePool2(NONPAGED_FLAG, 12288U, 0x4D4C4249U);
    if (!g_buf) return (NTSTATUS)0xC0E400FCUL;
    for (ULONG i = 0; i < 12288U; ++i) g_buf[i] = (UCHAR)(i & 0xFFU);

    g_m1 = IoAllocateMdl((void *)(g_buf + 0x30), 0x1F00U, 0U, 0U, (void *)0);
    if (!g_m1) return (NTSTATUS)0xC0E400FBUL;
    MDL_MINI *m = (MDL_MINI *)g_m1;
    /* Pre-build header checks (g_buf is pool-aligned; compute ByteOffset live). */
    U64 va_full = (U64)(U64 *)(g_buf + 0x30);
    ULONG exp_off = (ULONG)(va_full & 0xFFFULL);
    ULONG exp_pages = (exp_off + 0x1F00U + 4095U) >> 12U;
    ULONG exp_size = 48U + exp_pages * 8U;
    if ((ULONG)(USHORT)m->Size != exp_size || (USHORT)m->MdlFlags != 0U || m->Process ||
        m->MappedSystemVa || (U64)(U64 *)m->StartVa != (va_full & ~0xFFFULL) ||
        m->ByteCount != 0x1F00U || m->ByteOffset != exp_off)
        return (NTSTATUS)0xC0E50001UL;

    MmBuildMdlForNonPagedPool(g_m1);
    if ((USHORT)m->MdlFlags != 0x4U || !m->MappedSystemVa ||
        (U64)(U64 *)m->MappedSystemVa != (U64)(U64 *)(g_buf + 0x30) ||
        m->Process || (ULONG)(USHORT)m->Size != exp_size)
        return (NTSTATUS)0xC0E50002UL;

    UCHAR *sys = (UCHAR *)mdl_sys_addr_safe(g_m1, 0U);
    if (sys != g_buf + 0x30) return (NTSTATUS)0xC0E50003UL;
    sys[0] = 0xA5U;
    sys[0x1F00U - 1U] = 0x5AU;
    if (g_buf[0x30] != 0xA5U || g_buf[0x30 + 0x1F00U - 1U] != 0x5AU)
        return (NTSTATUS)0xC0E50004UL;
    g_selfcheck_ok = 1U;
    g_last_irql = (ULONG)KeGetCurrentIrql();

#if defined(MDL_NEG_MODE) && MDL_NEG_MODE == 1
    /* ChargeQuota=TRUE violates MS Learn "Drivers must set this to FALSE". */
    (void)IoAllocateMdl((void *)g_buf, 64U, 0U, 1U, (void *)0);
    return (NTSTATUS)0xC0E5EE01UL;
#elif defined(MDL_NEG_MODE) && MDL_NEG_MODE == 2
    /* SecondaryBuffer=TRUE without Irp -> reject. */
    (void)IoAllocateMdl((void *)g_buf, 64U, 1U, 0U, (void *)0);
    return (NTSTATUS)0xC0E5EE02UL;
#elif defined(MDL_NEG_MODE) && MDL_NEG_MODE == 3
    /* Non-pool static .data buffer -> MmBuildMdlForNonPagedPool must reject. */
    PMDL ms = IoAllocateMdl((void *)g_static_buf, 64U, 0U, 0U, (void *)0);
    if (!ms) return (NTSTATUS)0xC0E5EE03UL;
    MmBuildMdlForNonPagedPool(ms);
    return (NTSTATUS)0xC0E5EE04UL;
#elif defined(MDL_NEG_MODE) && MDL_NEG_MODE == 4
    /* IoFreeMdl on an ordinary pool buffer (not IoAllocateMdl MDL) -> reject. */
    IoFreeMdl((PMDL)g_buf);
    return (NTSTATUS)0xC0E5EE05UL;
#elif defined(MDL_NEG_MODE) && MDL_NEG_MODE == 5
    /* MmUnmapLockedPages on a nonpaged-pool MDL is illegal per MS Learn -> fault. */
    MmUnmapLockedPages(m->MappedSystemVa, g_m1);
    return (NTSTATUS)0xC0E5EE06UL;
#elif defined(MDL_NEG_MODE) && MDL_NEG_MODE == 6
    /* MmMapLockedPagesSpecifyCache with BugCheckOnFailure=TRUE fails closed. */
    (void)MmMapLockedPagesSpecifyCache(g_m1, 0U, 1U, (void *)0, 1U, 0U);
    return (NTSTATUS)0xC0E5EE07UL;
#elif defined(MDL_NEG_MODE) && MDL_NEG_MODE == 7
    /* UserMode AccessMode requires user process VA + SEH -> fail closed. */
    (void)MmMapLockedPagesSpecifyCache(g_m1, 1U, 1U, (void *)0, 0U, 0U);
    return (NTSTATUS)0xC0E5EE08UL;
#else
    return 0;
#endif
}
