/* Ring 3 data-plane client for the WDM namespace / symbolic-link slice.
 * Explicit 16-bit unsigned short arrays (not L"" literals, whose wchar_t is
 * 32-bit on this freestanding ELF target). */

#include "../include/abi/syscall.h"
#include "../include/abi/windows_driver_io.h"

#define TEST_ENDPOINT_CAP 0U
#define TEST_MEM_BROKER_CAP 1U
#define TEST_BUFFER_VIRT 0x32000000ULL
#define NS_IOCTL_XOR 0x00222404U

#define STATUS_INVALID_PARAMETER_U 0xC000000DU
#define STATUS_OBJECT_NAME_INVALID_U 0xC0000033U
#define STATUS_OBJECT_NAME_NOT_FOUND_U 0xC0000034U

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long u64;

#define BSL 0x5CU

static const u16 MIXED_NAME[] = {
    BSL, 'd', 'O', 's', 'D', 'e', 'V', 'i', 'c', 'e', 's', BSL,
    'k', 'I', 'm', 'I', 'w', 'D', 'm', 'N', 's', 0,
};
static const u16 UNKNOWN_NAME[] = {
    BSL, 'D', 'o', 's', 'D', 'e', 'v', 'i', 'c', 'e', 's', BSL,
    'N', 'o', 'S', 'u', 'c', 'h', 'L', 'i', 'n', 'k', 0,
};
static const u16 BAD_PREFIX_NAME[] = {BSL, 'B', 'a', 'd', 'R', 'o', 'o', 't', BSL, 'F', 'o', 'o', 0};

static void pstr(const char *s) { (void)syscall1(SYS_DEBUG_LOG, (u64)(uintptr_t)s); }
static void pval(const char *l, u64 v) { (void)syscall2(SYS_DEBUG_U64, (u64)(uintptr_t)l, v); }

static __attribute__((noreturn)) void fail(u32 stage) {
    pstr("windows WDM namespace client: FAIL");
    pval("windows WDM namespace client stage", stage);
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

static u32 w_units(const u16 *s) {
    u32 n = 0;
    while (s[n]) ++n;
    return n;
}

static void copy_u16_to_buf(volatile u8 *buf, const u16 *src, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) buf[i] = ((const u8 *)src)[i];
}

static int open_named_raw(int memobj, u32 name_bytes,
                          u32 *token_out, u32 *dispatch_out, u32 *io_out) {
    ipc_msg_t m;
    clear_msg(&m);
    m.label = OS_WINDOWS_DRIVER_IO_LABEL;
    m.data[0] = os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_OPEN_NAMED, 0U);
    m.data[1] = 0U;
    m.data[2] = name_bytes;
    m.cap_handle = (int32_t)memobj;
    m.cap_rights = CAP_READ | CAP_WRITE;
    m.cap_flags = IPC_CAP_PRESENT;
    if ((int64_t)syscall2(SYS_EP_CALL, TEST_ENDPOINT_CAP, (u64)(uintptr_t)&m) != 0)
        return -1;
    if (m.label != OS_WINDOWS_DRIVER_IO_LABEL ||
        os_windows_driver_io_request_operation(m.data[0]) != OS_WINDOWS_DRIVER_IO_OPEN)
        return -1;
    *token_out = os_windows_driver_io_request_value(m.data[0]);
    *dispatch_out = (u32)os_windows_driver_io_dispatch_status(m.data[1]);
    *io_out = (u32)os_windows_driver_io_status(m.data[1]);
    return 0;
}

static int open_named_utf16(int memobj, volatile u8 *buf, const u16 *name, u32 *token_out) {
    u32 bytes = w_units(name) * 2U;
    copy_u16_to_buf(buf, name, bytes);
    u32 disp = 0, io = 0, token = 0;
    if (open_named_raw(memobj, bytes, &token, &disp, &io) != 0) return -1;
    *token_out = token;
    if (token && disp == 0U && io == 0U) return 1;
    return 0;
}

static int do_xor_ioctl(int memobj, volatile u8 *buf, u32 token) {
    for (u32 i = 0; i < 8U; ++i) buf[i] = (u8)(0x30U + i);
    for (u32 i = 8U; i < 32U; ++i) buf[i] = 0xEEU;
    ipc_msg_t m;
    clear_msg(&m);
    m.label = OS_WINDOWS_DRIVER_IO_LABEL;
    m.data[0] = os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL, token);
    m.data[1] = NS_IOCTL_XOR;
    m.data[2] = os_windows_driver_io_pack_lengths(8U, 16U);
    m.cap_handle = (int32_t)memobj;
    m.cap_rights = CAP_READ | CAP_WRITE;
    m.cap_flags = IPC_CAP_PRESENT;
    if ((int64_t)syscall2(SYS_EP_CALL, TEST_ENDPOINT_CAP, (u64)(uintptr_t)&m) != 0)
        return -1;
    if (os_windows_driver_io_status(m.data[1]) != 0 || m.data[2] != 8U) return -2;
    for (u32 i = 0; i < 8U; ++i)
        if (buf[i] != (u8)((0x30U + i) ^ 0x3CU)) return -3;
    for (u32 i = 8U; i < 32U; ++i)
        if (buf[i] != 0xEEU) return -4;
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

void _start(void) {
    pstr("windows WDM namespace client: starting");
    int64_t mem = (int64_t)syscall2(SYS_MEMOBJ_CREATE, TEST_MEM_BROKER_CAP, 1U);
    if (mem < 0 || (u64)mem >= CAP_HANDLE_LIMIT) fail(1U);
    if (syscall3(SYS_MEMOBJ_MAP, (u64)mem, TEST_BUFFER_VIRT, MEMOBJ_MAP_WRITE) != 0U)
        fail(2U);
    volatile u8 *buffer = (volatile u8 *)(uintptr_t)TEST_BUFFER_VIRT;

    u32 token = 0, opened = 0;
    for (u32 a = 0; a < 20000U && !opened; ++a) {
        if (open_named_utf16((int)mem, buffer, MIXED_NAME, &token) == 1) {
            opened = 1;
            break;
        }
        yield_pause(100U);
    }
    if (!opened || !token) fail(3U);
    pstr("windows WDM namespace test: OPEN_BY_NAME mixed-case PASS");

    if (do_xor_ioctl((int)mem, buffer, token) != 0) fail(4U);
    pstr("windows WDM namespace test: symlink IOCTL PASS");

    u32 bytes = w_units(UNKNOWN_NAME) * 2U;
    copy_u16_to_buf(buffer, UNKNOWN_NAME, bytes);
    u32 tok_u = 1U, disp_u = 0, io_u = 0;
    if (open_named_raw((int)mem, bytes, &tok_u, &disp_u, &io_u) != 0 ||
        tok_u != 0U || disp_u != STATUS_OBJECT_NAME_NOT_FOUND_U ||
        io_u != STATUS_OBJECT_NAME_NOT_FOUND_U)
        fail(5U);
    pval("windows WDM namespace test unknown link status", io_u);
    pstr("windows WDM namespace test: unknown name rejected 3221225524 PASS");

    u32 bad_bytes = w_units(BAD_PREFIX_NAME) * 2U;
    copy_u16_to_buf(buffer, BAD_PREFIX_NAME, bad_bytes);
    u32 tok_b = 1U, disp_b = 0, io_b = 0;
    if (open_named_raw((int)mem, bad_bytes, &tok_b, &disp_b, &io_b) != 0 ||
        tok_b != 0U || disp_b != STATUS_OBJECT_NAME_INVALID_U ||
        io_b != STATUS_OBJECT_NAME_INVALID_U)
        fail(6U);
    pstr("windows WDM namespace test: invalid link name rejected PASS");

    for (u32 i = 0; i < 16U; ++i) buffer[i] = (u8)i;
    u32 tok_o = 1U, disp_o = 0, io_o = 0;
    if (open_named_raw((int)mem, 7U, &tok_o, &disp_o, &io_o) != 0 ||
        tok_o != 0U || disp_o != STATUS_INVALID_PARAMETER_U ||
        io_o != STATUS_INVALID_PARAMETER_U)
        fail(7U);
    pstr("windows WDM namespace test: odd name bytes rejected PASS");
    pstr("windows WDM namespace client: initial phase PASS");
    pstr("windows WDM namespace client: session left open");

    int invalidated = 0;
    for (u32 a = 0; a < 200000U; ++a) {
        if (do_xor_ioctl((int)mem, buffer, token) != 0) {
            invalidated = 1;
            break;
        }
        yield_pause(200U);
    }
    if (!invalidated) fail(8U);
    pstr("windows WDM namespace client: old session invalidated");

    u32 token2 = 0, opened2 = 0;
    for (u32 a = 0; a < 200000U && !opened2; ++a) {
        if (open_named_utf16((int)mem, buffer, MIXED_NAME, &token2) == 1) {
            opened2 = 1;
            break;
        }
        yield_pause(200U);
    }
    if (!opened2 || !token2) fail(9U);
    if (do_xor_ioctl((int)mem, buffer, token2) != 0) fail(10U);
    pstr("windows WDM namespace test: post-restart OPEN_BY_NAME PASS");

    if (close_token(token2) != 0) fail(11U);
    (void)syscall2(SYS_MEMOBJ_UNMAP, (u64)mem, TEST_BUFFER_VIRT);
    (void)syscall2(SYS_CAP_REVOKE, (u64)mem, CAP_READ | CAP_WRITE | CAP_GRANT);
    pstr("windows WDM namespace client: PASS");
    (void)syscall1(SYS_THREAD_EXIT_GROUP, 0U);
    for (;;) {
    }
}
