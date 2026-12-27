/* Ring 3 data-plane client for the DbgPrintEx OS QEMU test. */

#include "../include/abi/syscall.h"
#include "../include/abi/windows_driver_io.h"

#define TEST_ENDPOINT_CAP 0U
#define TEST_MEM_BROKER_CAP 1U
#define TEST_BUFFER_VIRT 0x32000000ULL
#define IOCTL_DBG_XOR 0x00222000U
#define IOCTL_DBG_BAD 0x00222008U

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long u64;

static void pstr(const char *s) { (void)syscall1(SYS_DEBUG_LOG, (u64)(uintptr_t)s); }
static void pval(const char *l, u64 v) { (void)syscall2(SYS_DEBUG_U64, (u64)(uintptr_t)l, v); }

static __attribute__((noreturn)) void fail(u32 stage) {
    pstr("windows DbgPrintEx client: FAIL");
    pval("windows DbgPrintEx client stage", stage);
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

static int do_ioctl(int mem, volatile u8 *buf, u32 token, u32 code,
                    u32 *io_status_out) {
    for (u32 i = 0; i < 32U; ++i) buf[i] = (u8)(0x10U + i);
    buf[0] = 0x44U; buf[1] = 0x33U; buf[2] = 0x22U; buf[3] = 0x11U;
    ipc_msg_t m;
    clear_msg(&m);
    m.label = OS_WINDOWS_DRIVER_IO_LABEL;
    m.data[0] = os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL, token);
    m.data[1] = code;
    m.data[2] = os_windows_driver_io_pack_lengths(4U, 16U);
    m.cap_handle = (int32_t)mem;
    m.cap_rights = CAP_READ | CAP_WRITE;
    m.cap_flags = IPC_CAP_PRESENT;
    if ((int64_t)syscall2(SYS_EP_CALL, TEST_ENDPOINT_CAP, (u64)(uintptr_t)&m) != 0)
        return -1;
    *io_status_out = (u32)os_windows_driver_io_status(m.data[1]);
    if (code == IOCTL_DBG_XOR && *io_status_out == 0U) {
        if (m.data[2] != 4U) return -2;
        if (buf[0] != (0x44U ^ 0x5AU) || buf[1] != (0x33U ^ 0x5AU) ||
            buf[2] != (0x22U ^ 0x5AU) || buf[3] != (0x11U ^ 0x5AU))
            return -3;
        return 1;
    }
    return 0;
}

void _start(void) {
    pstr("windows DbgPrintEx client: starting");
    int64_t mem = (int64_t)syscall2(SYS_MEMOBJ_CREATE, TEST_MEM_BROKER_CAP, 1U);
    if (mem < 0 || (u64)mem >= CAP_HANDLE_LIMIT) fail(1U);
    if (syscall3(SYS_MEMOBJ_MAP, (u64)mem, TEST_BUFFER_VIRT, MEMOBJ_MAP_WRITE) != 0U)
        fail(2U);
    volatile u8 *buffer = (volatile u8 *)(uintptr_t)TEST_BUFFER_VIRT;

    u32 token = 0, opened = 0;
    for (u32 a = 0; a < 20000U && !opened; ++a) {
        if (do_open(&token) == 0) { opened = 1; break; }
        yield_pause(100U);
    }
    if (!opened) fail(3U);
    u32 io_st = 0;
    if (do_ioctl((int)mem, buffer, token, IOCTL_DBG_XOR, &io_st) != 1) fail(4U);
    if (do_ioctl((int)mem, buffer, token, IOCTL_DBG_BAD, &io_st) != 0 ||
        io_st != 0xC0000010U) fail(5U);
    pval("windows DbgPrintEx bad ioctl status", io_st);
    if (close_token(token) != 0) fail(6U);
    pstr("windows DbgPrintEx test: IOCTL and functional rejection PASS");
    pstr("windows DbgPrintEx client: initial phase PASS");

    /* Wait for runner to stop and then restart, retrying OPEN across gap. */
    u32 token2 = 0, reopened = 0, saw_stop = 0;
    for (u32 a = 0; a < 200000U && !reopened; ++a) {
        if (do_open(&token2) != 0) {
            saw_stop = 1;
        } else if (saw_stop && token2) {
            reopened = 1;
            break;
        }
        yield_pause(200U);
    }
    if (!reopened || !token2) fail(7U);
    if (do_ioctl((int)mem, buffer, token2, IOCTL_DBG_XOR, &io_st) != 1) fail(8U);
    if (close_token(token2) != 0) fail(9U);
    pstr("windows DbgPrintEx test: post-restart IOCTL PASS");

    (void)syscall2(SYS_MEMOBJ_UNMAP, (u64)mem, TEST_BUFFER_VIRT);
    (void)syscall2(SYS_CAP_REVOKE, (u64)mem, CAP_READ | CAP_WRITE | CAP_GRANT);
    pstr("windows DbgPrintEx client: PASS");
    (void)syscall1(SYS_THREAD_EXIT_GROUP, 0U);
    for (;;) {
    }
}
