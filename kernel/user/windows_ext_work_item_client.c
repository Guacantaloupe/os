/* Ring 3 data-plane client for IoQueueWorkItemEx / ExQueueWorkItem OS test. */

#include "../include/abi/syscall.h"
#include "../include/abi/windows_driver_io.h"

#define TEST_ENDPOINT_CAP 0U
#define TEST_MEM_BROKER_CAP 1U
#define TEST_BUFFER_VIRT_BASE 0x35000000ULL
#define EXT_IOCTL     ((u32)0x00224E00U)
#define EXT_IOCTL_BAD ((u32)0x00224E08U)
#define EXT_MAGIC     0x45575449U

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long u64;

static u32 g_mem_seq;
static u8 g_out[80];
static u32 g_io_st;

static void pstr(const char *s) { (void)syscall1(SYS_DEBUG_LOG, (u64)(uintptr_t)s); }
static void pval(const char *l, u64 v) { (void)syscall2(SYS_DEBUG_U64, (u64)(uintptr_t)l, v); }

static __attribute__((noreturn)) void fail(u32 stage) {
    pstr("windows ExtWI client: FAIL");
    pval("windows ExtWI client stage", stage);
    (void)syscall1(SYS_THREAD_EXIT_GROUP, 1U);
    for (;;) {
    }
}

static void yield_pause(u32 n) {
    for (u32 i = 0; i < n; ++i) (void)syscall1(SYS_YIELD, 0);
}

static void clear_msg(ipc_msg_t *m) {
    m->label = 0; m->data[0] = 0; m->data[1] = 0; m->data[2] = 0;
    m->cap_handle = -1; m->cap_rights = 0; m->cap_flags = 0;
    m->reserved = 0; m->sender_group_id = 0;
}

static u32 rd32(const u8 *p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static u64 rd64(const u8 *p) {
    u64 v = 0;
    for (u32 i = 0; i < 8U; ++i) v |= (u64)p[i] << (i * 8U);
    return v;
}

static int do_open(u32 *token_out) {
    ipc_msg_t m;
    clear_msg(&m);
    m.label = OS_WINDOWS_DRIVER_IO_LABEL;
    m.data[0] = os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_OPEN, 0U);
    if ((int64_t)syscall2(SYS_EP_CALL, TEST_ENDPOINT_CAP, (u64)(uintptr_t)&m) != 0)
        return -1;
    u32 token = os_windows_driver_io_request_value(m.data[0]);
    if (!token || os_windows_driver_io_dispatch_status(m.data[1]) != 0 ||
        os_windows_driver_io_status(m.data[1]) != 0)
        return -2;
    *token_out = token;
    return 0;
}

static int close_token(u32 token) {
    ipc_msg_t m;
    clear_msg(&m);
    m.label = OS_WINDOWS_DRIVER_IO_LABEL;
    m.data[0] = os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_CLOSE, token);
    if ((int64_t)syscall2(SYS_EP_CALL, TEST_ENDPOINT_CAP, (u64)(uintptr_t)&m) != 0)
        return -1;
    return (os_windows_driver_io_dispatch_status(m.data[1]) == 0 &&
            os_windows_driver_io_status(m.data[1]) == 0) ? 0 : -2;
}

static int call_ioctl(u32 token, u32 code, u32 op, u64 in_ctx) {
    u64 va = TEST_BUFFER_VIRT_BASE + ((u64)g_mem_seq++) * 0x10000ULL;
    int64_t mem = (int64_t)syscall2(SYS_MEMOBJ_CREATE, TEST_MEM_BROKER_CAP, 1U);
    if (mem < 0 || (u64)mem >= CAP_HANDLE_LIMIT) return -10;
    if (syscall3(SYS_MEMOBJ_MAP, (u64)mem, va, MEMOBJ_MAP_WRITE) != 0U) return -11;
    volatile u8 *vbuf = (volatile u8 *)(uintptr_t)va;
    for (u32 i = 0; i < 80U; ++i) vbuf[i] = 0U;
    for (u32 i = 0; i < 4U; ++i) vbuf[i] = (u8)(op >> (i * 8U));
    for (u32 i = 0; i < 8U; ++i) vbuf[8U + i] = (u8)(in_ctx >> (i * 8U));

    ipc_msg_t m;
    clear_msg(&m);
    m.label = OS_WINDOWS_DRIVER_IO_LABEL;
    m.data[0] = os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL, token);
    m.data[1] = code;
    m.data[2] = os_windows_driver_io_pack_lengths(16U, 80U);
    m.cap_handle = (int32_t)mem;
    m.cap_rights = CAP_READ | CAP_WRITE;
    m.cap_flags = IPC_CAP_PRESENT;
    long sr = (long)(int64_t)syscall2(SYS_EP_CALL, TEST_ENDPOINT_CAP, (u64)(uintptr_t)&m);
    g_io_st = os_windows_driver_io_status(m.data[1]);
    if (sr == 0) {
        for (u32 i = 0; i < 80U; ++i) g_out[i] = vbuf[i];
    }
    (void)syscall2(SYS_MEMOBJ_UNMAP, (u64)mem, va);
    (void)syscall2(SYS_CAP_REVOKE, (u64)mem, CAP_READ | CAP_WRITE | CAP_GRANT);
    return sr == 0 ? 0 : -1;
}

static int query_until(u32 token, u64 match_a2, u64 match_a3) {
    for (u32 a = 0; a < 20000U; ++a) {
        if (call_ioctl(token, EXT_IOCTL, 1U, 0U) != 0 || g_io_st != 0U) return -1;
        if (rd32(g_out + 72U) != EXT_MAGIC) return -2;
        if (match_a2 && rd64(g_out + 24U) == match_a2 &&
            (!match_a3 || rd64(g_out + 32U) == match_a3))
            return 1;
        yield_pause(100U);
    }
    return 0;
}

static int run_positive_phase(u32 token, u32 base_stage) {
    /* Boot item was queued via IoQueueWorkItemEx on pool work item. */
    u32 boot_ok = 0;
    for (u32 a = 0; a < 20000U; ++a) {
        if (call_ioctl(token, EXT_IOCTL, 1U, 0U) != 0 || g_io_st != 0U) fail(base_stage + 1U);
        if (rd32(g_out + 72U) != EXT_MAGIC) fail(base_stage + 2U);
        if (rd32(g_out) >= 1U) { boot_ok = 1; break; }
        yield_pause(100U);
    }
    if (!boot_ok) fail(base_stage + 3U);
    u64 a1_boot = rd64(g_out + 16U);
    u64 pool_h = rd64(g_out + 40U);
    u64 ext_h = rd64(g_out + 48U);
    if (rd32(g_out + 12U) != 0U || !a1_boot || !pool_h || !ext_h ||
        pool_h == ext_h || rd64(g_out + 24U) != 0x0B0B0B0B0B0B0B0BULL ||
        rd64(g_out + 32U) != pool_h)
        fail(base_stage + 4U);
    pstr("windows ExtWI boot IoEx PASSIVE 3-arg drain PASS");

    /* op=2: pool IoAllocateWorkItem handle through IoQueueWorkItemEx. */
    const u64 token_a = 0x1111222233334444ULL;
    if (call_ioctl(token, EXT_IOCTL, 2U, token_a) != 0 || g_io_st != 0U)
        fail(base_stage + 5U);
    u32 b2 = rd32(g_out);
    if (rd32(g_out + 4U) != b2) fail(base_stage + 6U); /* not inline */
    pstr("windows ExtWI IOCTL queue-returned-before-callback PASS");
    if (query_until(token, token_a, pool_h) != 1) fail(base_stage + 7U);
    if (rd32(g_out) <= b2 || rd32(g_out + 12U) != 0U ||
        rd64(g_out + 16U) != a1_boot)
        fail(base_stage + 8U);

    /* op=3: embedded IoInitializeWorkItem storage through IoQueueWorkItemEx. */
    const u64 token_b = 0x2222333344445555ULL;
    if (call_ioctl(token, EXT_IOCTL, 3U, token_b) != 0 || g_io_st != 0U)
        fail(base_stage + 9U);
    u32 b3 = rd32(g_out);
    if (rd32(g_out + 4U) != b3) fail(base_stage + 10U); /* not inline */
    if (query_until(token, token_b, ext_h) != 1) fail(base_stage + 11U);
    if (rd32(g_out) <= b3 || rd32(g_out + 12U) != 0U ||
        rd64(g_out + 16U) != a1_boot)
        fail(base_stage + 12U);
    pstr("windows ExtWI embedded IoQueueWorkItemEx PASS");

    /* op=4: pool WORK_QUEUE_ITEM via ExQueueWorkItem (Critical=0, Delayed=1). */
    for (u32 k = 0; k < 2U; ++k) {
        if (call_ioctl(token, EXT_IOCTL, 4U, (u64)k) != 0 || g_io_st != 0U)
            fail(base_stage + 13U + k * 4U);
        u32 eb = rd32(g_out);
        u64 expected_param = rd64(g_out + 16U);
        if (rd32(g_out + 4U) != eb) fail(base_stage + 14U + k * 4U);
        if (!expected_param) fail(base_stage + 15U + k * 4U);
        u32 matched = 0;
        for (u32 a = 0; a < 20000U; ++a) {
            if (call_ioctl(token, EXT_IOCTL, 1U, 0U) != 0 || g_io_st != 0U)
                fail(base_stage + 16U + k * 4U);
            if (rd64(g_out + 56U) == expected_param) {
                if (rd32(g_out + 4U) <= eb || rd32(g_out + 64U) != 0U)
                    fail(base_stage + 17U + k * 4U);
                matched = 1;
                break;
            }
            yield_pause(100U);
        }
        if (!matched) fail(base_stage + 18U + k * 4U);
    }
    pstr("windows ExtWI ExQueueWorkItem Critical/Delayed 1-arg PASS");

    /* op=5: MS Learn pool WQI pattern — callback ExFreePool(Parameter). */
    if (call_ioctl(token, EXT_IOCTL, 5U, 0U) != 0 || g_io_st != 0U)
        fail(base_stage + 25U);
    u32 fb = rd32(g_out);
    u64 blk = rd64(g_out + 16U);
    if (rd32(g_out + 4U) != fb) fail(base_stage + 26U); /* not inline */
    if (!blk) fail(base_stage + 27U);
    u32 freed = 0;
    for (u32 a = 0; a < 20000U; ++a) {
        if (call_ioctl(token, EXT_IOCTL, 1U, 0U) != 0 || g_io_st != 0U)
            fail(base_stage + 28U);
        if (rd32(g_out + 8U) > fb) {
            if (rd64(g_out + 56U) != blk || rd32(g_out + 64U) != 0U)
                fail(base_stage + 29U);
            freed = 1;
            break;
        }
        yield_pause(100U);
    }
    if (!freed) fail(base_stage + 30U);
    pstr("windows ExtWI pool WQI self-ExFreePool PASS");
    return 0;
}

static void check_bad_ioctl(u32 token, u32 stage) {
    u64 va = TEST_BUFFER_VIRT_BASE + ((u64)g_mem_seq++) * 0x10000ULL;
    int64_t mem = (int64_t)syscall2(SYS_MEMOBJ_CREATE, TEST_MEM_BROKER_CAP, 1U);
    if (mem < 0 || syscall3(SYS_MEMOBJ_MAP, (u64)mem, va, MEMOBJ_MAP_WRITE) != 0U)
        fail(stage);
    ipc_msg_t bm;
    clear_msg(&bm);
    bm.label = OS_WINDOWS_DRIVER_IO_LABEL;
    bm.data[0] = os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL, token);
    bm.data[1] = EXT_IOCTL_BAD;
    bm.data[2] = os_windows_driver_io_pack_lengths(16U, 80U);
    bm.cap_handle = (int32_t)mem;
    bm.cap_rights = CAP_READ | CAP_WRITE;
    bm.cap_flags = IPC_CAP_PRESENT;
    if ((int64_t)syscall2(SYS_EP_CALL, TEST_ENDPOINT_CAP, (u64)(uintptr_t)&bm) != 0)
        fail(stage + 1U);
    u32 io_st = (u32)os_windows_driver_io_status(bm.data[1]);
    (void)syscall2(SYS_MEMOBJ_UNMAP, (u64)mem, va);
    (void)syscall2(SYS_CAP_REVOKE, (u64)mem, CAP_READ | CAP_WRITE | CAP_GRANT);
    if (io_st != 0xC0000010U) fail(stage + 2U);
    pval("windows ExtWI bad ioctl status", io_st);
}

void _start(void) {
    pstr("windows ExtWI client: starting");
    u32 token = 0, opened = 0;
    for (u32 a = 0; a < 20000U && !opened; ++a) {
        if (do_open(&token) == 0) { opened = 1; break; }
        yield_pause(100U);
    }
    if (!opened) fail(1U);
    run_positive_phase(token, 10U);
    check_bad_ioctl(token, 100U);
    if (close_token(token) != 0) fail(110U);
    pstr("windows ExtWI client: initial phase PASS");

    u32 token2 = 0, reopened = 0, saw_stop = 0;
    for (u32 a = 0; a < 200000U && !reopened; ++a) {
        u32 t = 0;
        if (do_open(&t) != 0) {
            saw_stop = 1;
        } else if (saw_stop && t) {
            token2 = t; reopened = 1; break;
        } else if (t) {
            close_token(t);
        }
        yield_pause(200U);
    }
    if (!reopened || !token2) fail(111U);
    run_positive_phase(token2, 120U);
    if (close_token(token2) != 0) fail(170U);
    pstr("windows ExtWI test: post-restart IOCTL PASS");
    pstr("windows ExtWI client: PASS");
    (void)syscall1(SYS_THREAD_EXIT_GROUP, 0U);
    for (;;) {
    }
}
