/* Ring 3 data-plane client for controlled work item OS QEMU test. */

#include "../include/abi/syscall.h"
#include "../include/abi/windows_driver_io.h"

#define TEST_ENDPOINT_CAP 0U
#define TEST_MEM_BROKER_CAP 1U
#define TEST_BUFFER_VIRT_BASE 0x33000000ULL
#define WI_IOCTL_OP  ((u32)0x00224800U)
#define WI_IOCTL_BAD ((u32)0x00224808U)

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long u64;

static u32 g_mem_seq;
static u8 g_out[64];
static u32 g_io_st;

static void pstr(const char *s) { (void)syscall1(SYS_DEBUG_LOG, (u64)(uintptr_t)s); }
static void pval(const char *l, u64 v) { (void)syscall2(SYS_DEBUG_U64, (u64)(uintptr_t)l, v); }

static __attribute__((noreturn)) void fail(u32 stage) {
    pstr("windows WorkItem client: FAIL");
    pval("windows WorkItem client stage", stage);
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

static int call_ioctl(u32 token, u32 code, u32 op) {
    u64 va = TEST_BUFFER_VIRT_BASE + ((u64)g_mem_seq++) * 0x10000ULL;
    int64_t mem = (int64_t)syscall2(SYS_MEMOBJ_CREATE, TEST_MEM_BROKER_CAP, 1U);
    if (mem < 0 || (u64)mem >= CAP_HANDLE_LIMIT) return -10;
    if (syscall3(SYS_MEMOBJ_MAP, (u64)mem, va, MEMOBJ_MAP_WRITE) != 0U) return -11;
    volatile u8 *vbuf = (volatile u8 *)(uintptr_t)va;
    for (u32 i = 0; i < 64U; ++i) vbuf[i] = 0U;
    for (u32 i = 0; i < 4U; ++i) vbuf[i] = (u8)(op >> (i * 8U));

    ipc_msg_t m;
    clear_msg(&m);
    m.label = OS_WINDOWS_DRIVER_IO_LABEL;
    m.data[0] = os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL, token);
    m.data[1] = code;
    m.data[2] = os_windows_driver_io_pack_lengths(8U, 64U);
    m.cap_handle = (int32_t)mem;
    m.cap_rights = CAP_READ | CAP_WRITE;
    m.cap_flags = IPC_CAP_PRESENT;
    long sr = (long)(int64_t)syscall2(SYS_EP_CALL, TEST_ENDPOINT_CAP, (u64)(uintptr_t)&m);
    g_io_st = os_windows_driver_io_status(m.data[1]);
    if (sr == 0) {
        for (u32 i = 0; i < 64U; ++i) g_out[i] = vbuf[i];
    }
    (void)syscall2(SYS_MEMOBJ_UNMAP, (u64)mem, va);
    (void)syscall2(SYS_CAP_REVOKE, (u64)mem, CAP_READ | CAP_WRITE | CAP_GRANT);
    return sr == 0 ? 0 : -1;
}

static int check_boot_drained(u32 token) {
    for (u32 a = 0; a < 20000U; ++a) {
        if (call_ioctl(token, WI_IOCTL_OP, 2U) != 0 || g_io_st != 0U) return -1;
        if (rd32(g_out + 56U) != 0x57494954U) return -2;
        u32 cb_count = rd32(g_out);
        if (cb_count >= 1U) {
            if (rd32(g_out + 8U) != 1U) return -3;  /* DriverEntry saw not-inline */
            if (rd32(g_out + 12U) != 0U) return -4; /* callback IRQL must be PASSIVE 0 */
            if (rd64(g_out + 16U) != 0x1234ABCDULL) return -5;
            u64 dev = rd64(g_out + 24U);
            if (!dev || dev != rd64(g_out + 32U)) return -6; /* DeviceObject arg exact */
            return 1;
        }
        yield_pause(100U);
    }
    return -7;
}

static int run_positive_phase(u32 token, u32 base_stage) {
    if (check_boot_drained(token) != 1) fail(base_stage + 1U);
    pstr("windows WorkItem boot not-inline and PASSIVE drain PASS");

    /* Queue main work item: IoQueueWorkItem must return before callback runs. */
    if (call_ioctl(token, WI_IOCTL_OP, 1U) != 0 || g_io_st != 0U) fail(base_stage + 2U);
    u32 before = rd32(g_out);
    if (rd32(g_out + 4U) != before || rd32(g_out + 8U) != 1U ||
        rd64(g_out + 16U) != 0x1122334455667788ULL)
        fail(base_stage + 3U);
    pstr("windows WorkItem queue-returned-before-callback PASS");

    for (u32 a = 0; a < 20000U; ++a) {
        if (call_ioctl(token, WI_IOCTL_OP, 2U) != 0 || g_io_st != 0U) fail(base_stage + 4U);
        if (rd32(g_out) > before) {
            if (rd32(g_out + 12U) != 0U ||
                rd64(g_out + 16U) != 0x1122334455667788ULL ||
                rd64(g_out + 24U) != rd64(g_out + 32U) || !rd64(g_out + 24U))
                fail(base_stage + 5U);
            break;
        }
        yield_pause(100U);
        if (a == 19999U) fail(base_stage + 6U);
    }

    /* Free of a never-queued work item is legal and succeeds. */
    if (call_ioctl(token, WI_IOCTL_OP, 3U) != 0 || g_io_st != 0U || rd32(g_out) != 1U)
        fail(base_stage + 7U);

    /* Callback self-free (legal because dequeued before callback), then allocator health. */
    if (call_ioctl(token, WI_IOCTL_OP, 4U) != 0 || g_io_st != 0U || rd32(g_out + 4U) != 1U)
        fail(base_stage + 8U);
    u32 self_before = rd32(g_out);
    for (u32 a = 0; a < 20000U; ++a) {
        if (call_ioctl(token, WI_IOCTL_OP, 2U) != 0 || g_io_st != 0U) fail(base_stage + 9U);
        if (rd32(g_out + 4U) > self_before) break;
        yield_pause(100U);
        if (a == 19999U) fail(base_stage + 10U);
    }
    if (call_ioctl(token, WI_IOCTL_OP, 3U) != 0 || g_io_st != 0U || rd32(g_out) != 1U)
        fail(base_stage + 11U);
    return 0;
}

void _start(void) {
    pstr("windows WorkItem client: starting");
    u32 token = 0, opened = 0;
    for (u32 a = 0; a < 20000U && !opened; ++a) {
        if (do_open(&token) == 0) { opened = 1; break; }
        yield_pause(100U);
    }
    if (!opened) fail(1U);
    if (run_positive_phase(token, 10U) != 0) fail(30U);

    {
        u64 va = TEST_BUFFER_VIRT_BASE + ((u64)g_mem_seq++) * 0x10000ULL;
        int64_t mem = (int64_t)syscall2(SYS_MEMOBJ_CREATE, TEST_MEM_BROKER_CAP, 1U);
        if (mem < 0 || syscall3(SYS_MEMOBJ_MAP, (u64)mem, va, MEMOBJ_MAP_WRITE) != 0U) fail(31U);
        ipc_msg_t bm;
        clear_msg(&bm);
        bm.label = OS_WINDOWS_DRIVER_IO_LABEL;
        bm.data[0] = os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL, token);
        bm.data[1] = WI_IOCTL_BAD;
        bm.data[2] = os_windows_driver_io_pack_lengths(8U, 64U);
        bm.cap_handle = (int32_t)mem;
        bm.cap_rights = CAP_READ | CAP_WRITE;
        bm.cap_flags = IPC_CAP_PRESENT;
        if ((int64_t)syscall2(SYS_EP_CALL, TEST_ENDPOINT_CAP, (u64)(uintptr_t)&bm) != 0) fail(32U);
        u32 io_st = (u32)os_windows_driver_io_status(bm.data[1]);
        (void)syscall2(SYS_MEMOBJ_UNMAP, (u64)mem, va);
        (void)syscall2(SYS_CAP_REVOKE, (u64)mem, CAP_READ | CAP_WRITE | CAP_GRANT);
        if (io_st != 0xC0000010U) fail(33U);
        pval("windows WorkItem bad ioctl status", io_st);
    }
    if (close_token(token) != 0) fail(34U);
    pstr("windows WorkItem client: initial phase PASS");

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
    if (!reopened || !token2) fail(35U);
    if (run_positive_phase(token2, 40U) != 0) fail(50U);
    if (close_token(token2) != 0) fail(51U);
    pstr("windows WorkItem test: post-restart IOCTL PASS");
    pstr("windows WorkItem client: PASS");
    (void)syscall1(SYS_THREAD_EXIT_GROUP, 0U);
    for (;;) {
    }
}
