/* Ring 3 data-plane client for MDL slice OS QEMU test (pending all-clear run). */

#include "../include/abi/syscall.h"
#include "../include/abi/windows_driver_io.h"

#define TEST_ENDPOINT_CAP 0U
#define TEST_MEM_BROKER_CAP 1U
#define TEST_BUFFER_VIRT_BASE 0x36000000ULL
#define MDL_IOCTL     ((u32)0x00225000U)
#define MDL_IOCTL_BAD ((u32)0x00225008U)
#define MDL_MAGIC     0x4D444C58U

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long u64;

static u32 g_mem_seq;
static u8 g_out[96];
static u32 g_io_st;

static void pstr(const char *s) { (void)syscall1(SYS_DEBUG_LOG, (u64)(uintptr_t)s); }
static void pval(const char *l, u64 v) { (void)syscall2(SYS_DEBUG_U64, (u64)(uintptr_t)l, v); }

static __attribute__((noreturn)) void fail(u32 stage) {
    pstr("windows MDL client: FAIL");
    pval("windows MDL client stage", stage);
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
    for (u32 i = 0; i < 96U; ++i) vbuf[i] = 0U;
    for (u32 i = 0; i < 4U; ++i) vbuf[i] = (u8)(op >> (i * 8U));
    for (u32 i = 0; i < 8U; ++i) vbuf[8U + i] = (u8)(in_ctx >> (i * 8U));

    ipc_msg_t m;
    clear_msg(&m);
    m.label = OS_WINDOWS_DRIVER_IO_LABEL;
    m.data[0] = os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL, token);
    m.data[1] = code;
    m.data[2] = os_windows_driver_io_pack_lengths(16U, 96U);
    m.cap_handle = (int32_t)mem;
    m.cap_rights = CAP_READ | CAP_WRITE;
    m.cap_flags = IPC_CAP_PRESENT;
    long sr = (long)(int64_t)syscall2(SYS_EP_CALL, TEST_ENDPOINT_CAP, (u64)(uintptr_t)&m);
    g_io_st = os_windows_driver_io_status(m.data[1]);
    if (sr == 0) {
        for (u32 i = 0; i < 96U; ++i) g_out[i] = vbuf[i];
    }
    (void)syscall2(SYS_MEMOBJ_UNMAP, (u64)mem, va);
    (void)syscall2(SYS_CAP_REVOKE, (u64)mem, CAP_READ | CAP_WRITE | CAP_GRANT);
    return sr == 0 ? 0 : -1;
}

static void run_positive_phase(u32 token, u32 base_stage) {
    if (call_ioctl(token, MDL_IOCTL, 1U, 0U) != 0 || g_io_st != 0U) fail(base_stage + 1U);
    u64 g_buf = rd64(g_out + 24U);
    if (rd32(g_out + 88U) != MDL_MAGIC || rd32(g_out) != 1U ||
        rd32(g_out + 4U) != 0U || rd32(g_out + 12U) != 4U || !g_buf ||
        rd64(g_out + 16U) != rd64(g_out + 32U) ||
        rd64(g_out + 32U) != g_buf + 0x30U || rd32(g_out + 40U) != 0x1F00U)
        fail(base_stage + 2U);
    u32 cycle_base = rd32(g_out + 48U);
    pstr("windows MDL nonpaged build inline-sys-VA selfcheck PASS");

    for (u32 k = 1; k <= 4U; ++k) {
        if (call_ioctl(token, MDL_IOCTL, 2U, ((u64)k << 8) | (u64)(k * 3U)) != 0 ||
            g_io_st != 0U)
            fail(base_stage + 2U + k * 3U);
        u64 buf_off = rd64(g_out + 24U);
        if (rd32(g_out) != cycle_base + k ||
            buf_off < g_buf + 0x2000ULL || buf_off > g_buf + 0x2100ULL ||
            rd32(g_out + 32U) == 0U || rd32(g_out + 36U) != 0x99U)
            fail(base_stage + 3U + k * 3U);
    }
    pstr("windows MDL IOCTL cycle IoFreeMdl keeps pool buffer alive PASS");

    if (call_ioctl(token, MDL_IOCTL, 3U, 0U) != 0 || g_io_st != 0U ||
        rd32(g_out) != 1U)
        fail(base_stage + 16U);
    pstr("windows MDL KernelMode map no-bugcheck NULL fail-closed PASS");
}

static void check_bad_ioctl(u32 token, u32 stage) {
    if (call_ioctl(token, MDL_IOCTL_BAD, 0U, 0U) != 0 || g_io_st != 0xC0000010U)
        fail(stage);
    pval("windows MDL bad ioctl status", g_io_st);
}

void _start(void) {
    pstr("windows MDL client: starting");
    u32 token = 0, opened = 0;
    for (u32 a = 0; a < 20000U && !opened; ++a) {
        if (do_open(&token) == 0) { opened = 1; break; }
        yield_pause(100U);
    }
    if (!opened) fail(1U);
    run_positive_phase(token, 10U);
    check_bad_ioctl(token, 50U);
    if (close_token(token) != 0) fail(52U);
    pstr("windows MDL client: initial phase PASS");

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
    if (!reopened || !token2) fail(53U);
    run_positive_phase(token2, 60U);
    if (close_token(token2) != 0) fail(80U);
    pstr("windows MDL test: post-restart IOCTL PASS");
    pstr("windows MDL client: PASS");
    (void)syscall1(SYS_THREAD_EXIT_GROUP, 0U);
    for (;;) {
    }
}
