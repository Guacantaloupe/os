/* Ring 3 data-plane client for _vsnwprintf OS QEMU test.
 * Each IOCTL uses a fresh client memobj cap so repeated non-MOVE cap transfers
 * never accumulate children on one source cap slot. */

#include "../include/abi/syscall.h"
#include "../include/abi/windows_driver_io.h"

#define TEST_ENDPOINT_CAP 0U
#define TEST_MEM_BROKER_CAP 1U
#define TEST_BUFFER_VIRT_BASE 0x32000000ULL
#define VSNW_IOCTL_COUNT ((u32)0x00224600U)
#define VSNW_IOCTL_BAD   ((u32)0x00224608U)

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long u64;

static u32 g_mem_seq;
static u32 g_last_ret, g_last_neg, g_last_io_st;
static u16 g_last_got[64];

static void pstr(const char *s) { (void)syscall1(SYS_DEBUG_LOG, (u64)(uintptr_t)s); }
static void pval(const char *l, u64 v) { (void)syscall2(SYS_DEBUG_U64, (u64)(uintptr_t)l, v); }

static __attribute__((noreturn)) void fail(u32 stage) {
    pstr("windows _vsnwprintf client: FAIL");
    pval("windows _vsnwprintf client stage", stage);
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

static u32 rd32(const volatile u8 *p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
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

static int run_ioctl(u32 token, u32 code, u32 ib, u32 ob, u64 input_count, int log_bad) {
    u64 va = TEST_BUFFER_VIRT_BASE + ((u64)g_mem_seq++) * 0x10000ULL;
    int64_t mem = (int64_t)syscall2(SYS_MEMOBJ_CREATE, TEST_MEM_BROKER_CAP, 1U);
    if (mem < 0 || (u64)mem >= CAP_HANDLE_LIMIT) return -10;
    if (syscall3(SYS_MEMOBJ_MAP, (u64)mem, va, MEMOBJ_MAP_WRITE) != 0U) return -11;
    volatile u8 *vbuf = (volatile u8 *)(uintptr_t)va;
    u8 *buf = (u8 *)(uintptr_t)va;
    for (u32 i = 0; i < 144U; ++i) buf[i] = 0x77U;
    if (ib >= 8U)
        for (u32 i = 0; i < 8U; ++i) vbuf[i] = (u8)(input_count >> (i * 8));

    ipc_msg_t m;
    clear_msg(&m);
    m.label = OS_WINDOWS_DRIVER_IO_LABEL;
    m.data[0] = os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL, token);
    m.data[1] = code;
    m.data[2] = os_windows_driver_io_pack_lengths(ib, ob);
    m.cap_handle = (int32_t)mem;
    m.cap_rights = CAP_READ | CAP_WRITE;
    m.cap_flags = IPC_CAP_PRESENT;
    long sr = (long)(int64_t)syscall2(SYS_EP_CALL, TEST_ENDPOINT_CAP, (u64)(uintptr_t)&m);
    g_last_io_st = os_windows_driver_io_status(m.data[1]);
    if (log_bad || sr != 0) {
        pval("windows _vsnwprintf last ioctl sr", (u64)sr);
        pval("windows _vsnwprintf last ioctl status", g_last_io_st);
    }
    if (sr == 0) {
        g_last_ret = rd32(buf);
        g_last_neg = rd32(buf + 8U);
        for (u32 i = 0; i < 64U; ++i)
            g_last_got[i] = (u16)(vbuf[16U + i * 2U] | ((u16)vbuf[17U + i * 2U] << 8));
    }
    (void)syscall2(SYS_MEMOBJ_UNMAP, (u64)mem, va);
    (void)syscall2(SYS_CAP_REVOKE, (u64)mem, CAP_READ | CAP_WRITE | CAP_GRANT);
    if (sr != 0) return -12;
    return 0;
}

static u32 build_expected(u16 *exp) {
    u32 p = 0;
    const char *pre = "S:OK,v:7,p:";
    for (u32 i = 0; pre[i]; ++i) exp[p++] = (u16)pre[i];
    for (int i = 0; i < 10; ++i) exp[p++] = '0';
    exp[p++] = 'A'; exp[p++] = 'B'; exp[p++] = 'C';
    exp[p++] = 'D'; exp[p++] = 'E'; exp[p++] = 'F';
    exp[p] = 0U;
    return p;
}

static int do_count_case(u32 token, u64 count, const u16 *exp, u32 elen) {
    if (run_ioctl(token, VSNW_IOCTL_COUNT, 8U, 144U, count, 0) != 0) return -1;
    if (g_last_neg != 14U) return -2;
    u32 ret = g_last_ret;
    for (u32 i = 0; i < 64U; ++i) {
        u16 got = g_last_got[i];
        u16 want;
        if (count == 0U || count > 1024U) {
            if (ret != 0xFFFFFFFFU) return -3;
            want = 0xBEEFU;
        } else if (elen < count) {
            if (ret != elen) return -4;
            want = (i < elen) ? exp[i] : (i == elen ? 0U : 0xBEEFU);
        } else {
            if (ret != 0xFFFFFFFFU) return -5;
            want = (i < count) ? exp[i] : 0xBEEFU;
        }
        if (got != want) return -6;
    }
    return 0;
}

static int run_all_cases(u32 token) {
    u16 exp[64];
    u32 elen = build_expected(exp);
    u64 cases[] = {
        (u64)elen + 1U, (u64)elen, 10U, 0U,
        (u64)-1LL, (u64)-5LL, 1025U, 1024U
    };
    for (u32 i = 0; i < 8U; ++i) {
        int rc = do_count_case(token, cases[i], exp, elen);
        if (rc != 0) {
            pval("windows _vsnwprintf failing case index", i);
            pval("windows _vsnwprintf failing case rc", (u64)(long)rc);
            return -1;
        }
    }
    return 0;
}

void _start(void) {
    pstr("windows _vsnwprintf client: starting");
    u32 token = 0, opened = 0;
    for (u32 a = 0; a < 20000U && !opened; ++a) {
        if (do_open(&token) == 0) { opened = 1; break; }
        yield_pause(100U);
    }
    if (!opened) fail(1U);
    if (run_all_cases(token) != 0) fail(2U);
    if (run_ioctl(token, VSNW_IOCTL_BAD, 0U, 16U, 0U, 1) != 0) fail(3U);
    u32 io_st = g_last_io_st;
    if (io_st != 0xC0000010U) fail(4U);
    pval("windows _vsnwprintf bad ioctl status", io_st);
    if (close_token(token) != 0) fail(5U);
    pstr("windows _vsnwprintf client: initial phase PASS");

    u32 token2 = 0, reopened = 0, saw_stop = 0;
    for (u32 a = 0; a < 200000U && !reopened; ++a) {
        if (do_open(&token2) != 0) saw_stop = 1;
        else if (saw_stop && token2) { reopened = 1; break; }
        yield_pause(200U);
    }
    if (!reopened || !token2) fail(6U);
    if (run_all_cases(token2) != 0) fail(7U);
    if (close_token(token2) != 0) fail(8U);
    pstr("windows _vsnwprintf test: post-restart IOCTL PASS");
    pstr("windows _vsnwprintf client: PASS");
    (void)syscall1(SYS_THREAD_EXIT_GROUP, 0U);
    for (;;) {
    }
}
