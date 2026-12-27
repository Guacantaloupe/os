/* Ring 3 data-plane client for embedded work item trio OS QEMU test. */

#include "../include/abi/syscall.h"
#include "../include/abi/windows_driver_io.h"

#define TEST_ENDPOINT_CAP 0U
#define TEST_MEM_BROKER_CAP 1U
#define TEST_BUFFER_VIRT_BASE 0x34000000ULL
#define EMB_IOCTL     ((u32)0x00224C00U)
#define EMB_IOCTL_BAD ((u32)0x00224C08U)

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long u64;

static u32 g_mem_seq;
static u8 g_out[64];
static u32 g_io_st;

static void pstr(const char *s) { (void)syscall1(SYS_DEBUG_LOG, (u64)(uintptr_t)s); }
static void pval(const char *l, u64 v) { (void)syscall2(SYS_DEBUG_U64, (u64)(uintptr_t)l, v); }

static __attribute__((noreturn)) void fail(u32 stage) {
    pstr("windows EmbeddedWI client: FAIL");
    pval("windows EmbeddedWI client stage", stage);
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

static int do_ioctl_code(u32 token, u32 code, u32 op) {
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
    if (sr == 0)
        for (u32 i = 0; i < 64U; ++i) g_out[i] = vbuf[i];
    (void)syscall2(SYS_MEMOBJ_UNMAP, (u64)mem, va);
    (void)syscall2(SYS_CAP_REVOKE, (u64)mem, CAP_READ | CAP_WRITE | CAP_GRANT);
    return sr == 0 ? 0 : -1;
}

static int query_state(u32 token) {
    if (do_ioctl_code(token, EMB_IOCTL, 1U) != 0) return -1;
    if (g_io_st != 0U || rd32(g_out + 60U) != 0x454D5731U) return -2;
    return 0;
}

static int run_phase(u32 token, u32 stage) {
    /* 1. Boot embedded work item drained at PASSIVE with exact Context/Device. */
    u32 ok = 0;
    for (u32 a = 0; a < 20000U && !ok; ++a) {
        if (query_state(token) != 0) fail(stage + 1U);
        if (rd32(g_out) >= 1U) ok = 1;
        else yield_pause(100U);
    }
    if (!ok) fail(stage + 2U);
    if (rd32(g_out + 8U) != 64U || rd32(g_out + 12U) != 1U ||
        rd32(g_out + 16U) != 0U || rd64(g_out + 24U) != 0x77778888ULL ||
        rd64(g_out + 32U) != rd64(g_out + 40U) || !rd64(g_out + 32U))
        fail(stage + 3U);
    pstr("windows EmbeddedWI sizeof/storage-preserved/boot-drain PASS");

    /* 2. Uninitialize idle ext1 + re-initialize + queue: no inline execution. */
    if (do_ioctl_code(token, EMB_IOCTL, 2U) != 0 || g_io_st != 0U) fail(stage + 4U);
    u32 before = rd32(g_out);
    if (rd32(g_out + 4U) != before || rd32(g_out + 8U) != 1U) fail(stage + 5U);
    ok = 0;
    for (u32 a = 0; a < 20000U && !ok; ++a) {
        if (query_state(token) != 0) fail(stage + 6U);
        if (rd32(g_out) > before) {
            if (rd32(g_out + 16U) != 0U ||
                rd64(g_out + 24U) != 0xCAFE123456789ABCULL ||
                rd64(g_out + 32U) != rd64(g_out + 40U)) fail(stage + 7U);
            ok = 1;
        } else {
            yield_pause(100U);
        }
    }
    if (!ok) fail(stage + 8U);
    pstr("windows EmbeddedWI uninit-reinit-queue-drain PASS");

    /* 3. Two consecutive self-uninitialize cycles inside callbacks.
     * Runner services callbacks to completion on its single thread before
     * serving subsequent IOCTL polls, so observing count increment via QUERY
     * guarantees callback exit and complete() cleanup already finished. */
    for (u32 c = 0; c < 2U; ++c) {
        if (do_ioctl_code(token, EMB_IOCTL, 3U) != 0 || g_io_st != 0U) fail(stage + 9U);
        u32 sb = rd32(g_out);
        if (rd32(g_out + 4U) != sb || rd32(g_out + 8U) != 1U) fail(stage + 10U);
        u32 done = 0;
        for (u32 a = 0; a < 20000U && !done; ++a) {
            if (query_state(token) != 0) fail(stage + 11U);
            if (rd32(g_out + 4U) > sb && rd32(g_out + 56U) == 0U) done = 1;
            else yield_pause(100U);
        }
        if (!done) fail(stage + 12U);
        if (rd32(g_out + 16U) != 0U) fail(stage + 13U); /* PASSIVE IRQL during self-uninit */
    }
    pstr("windows EmbeddedWI callback self-uninit x2 cycle PASS");
    return 0;
}

void _start(void) {
    pstr("windows EmbeddedWI client: starting");
    u32 token = 0, opened = 0;
    for (u32 a = 0; a < 20000U && !opened; ++a) {
        if (do_open(&token) == 0) { opened = 1; break; }
        yield_pause(100U);
    }
    if (!opened) fail(1U);
    if (run_phase(token, 20U) != 0) fail(40U);

    if (do_ioctl_code(token, EMB_IOCTL_BAD, 0U) != 0 || g_io_st != 0xC0000010U) fail(41U);
    pval("windows EmbeddedWI bad ioctl status", g_io_st);
    if (close_token(token) != 0) fail(42U);
    pstr("windows EmbeddedWI client: initial phase PASS");

    u32 token2 = 0, reopened = 0, saw_stop = 0;
    for (u32 a = 0; a < 200000U && !reopened; ++a) {
        u32 t = 0;
        if (do_open(&t) != 0) saw_stop = 1;
        else if (saw_stop && t) { token2 = t; reopened = 1; break; }
        else if (t) close_token(t);
        yield_pause(200U);
    }
    if (!reopened || !token2) fail(43U);
    if (run_phase(token2, 50U) != 0) fail(70U);
    if (close_token(token2) != 0) fail(71U);
    pstr("windows EmbeddedWI test: post-restart IOCTL PASS");
    pstr("windows EmbeddedWI client: PASS");
    (void)syscall1(SYS_THREAD_EXIT_GROUP, 0U);
    for (;;) {
    }
}
