/* Ring 3 data-plane client for real Microsoft Null.sys in OS QEMU.
 * Verifies OPEN, WRITE, READ (STATUS_END_OF_FILE), QUERY_INFORMATION,
 * unregistered IRP_MJ_DEVICE_CONTROL rejection without runner death, direct
 * \Device\Null OPEN_NAMED, negative \DosDevices\Null (no fabricated symlink),
 * session invalidation on STOP and post-restart OPEN_NAMED. */

#include "../include/abi/syscall.h"
#include "../include/abi/windows_driver_io.h"

#define TEST_ENDPOINT_CAP 0U
#define TEST_MEM_BROKER_CAP 1U
#define TEST_BUFFER_VIRT 0x32000000ULL

#define STATUS_END_OF_FILE_U 0xC0000011U
#define STATUS_INVALID_DEVICE_REQUEST_U 0xC0000010U
#define STATUS_OBJECT_NAME_NOT_FOUND_U 0xC0000034U

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long u64;

#define BSL 0x5CU

static const u16 MIXED_DEV_NULL[] = {
    BSL, 'd', 'E', 'V', 'i', 'c', 'e', BSL, 'n', 'U', 'l', 'L', 0,
};
static const u16 DOSDEVICES_NULL[] = {
    BSL, 'D', 'o', 's', 'D', 'e', 'v', 'i', 'c', 'e', 's', BSL,
    'N', 'u', 'l', 'l', 0,
};

static void pstr(const char *s) { (void)syscall1(SYS_DEBUG_LOG, (u64)(uintptr_t)s); }
static void pval(const char *l, u64 v) { (void)syscall2(SYS_DEBUG_U64, (u64)(uintptr_t)l, v); }

static __attribute__((noreturn)) void fail(u32 stage) {
    pstr("windows real Null client: FAIL");
    pval("windows real Null client stage", stage);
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
    for (u32 i = 0; i < bytes; ++i) buf[i] = ((const u8 *)name)[i];
    u32 disp = 0, io = 0, token = 0;
    if (open_named_raw(memobj, bytes, &token, &disp, &io) != 0) return -1;
    *token_out = token;
    return (token && disp == 0U && io == 0U) ? 1 : 0;
}

static int do_write(int memobj, volatile u8 *buf, u32 token) {
    for (u32 i = 0; i < 8U; ++i) buf[i] = (u8)(0x40U + i);
    ipc_msg_t m;
    clear_msg(&m);
    m.label = OS_WINDOWS_DRIVER_IO_LABEL;
    m.data[0] = os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_WRITE, token);
    m.data[2] = os_windows_driver_io_pack_lengths(8U, 0U);
    m.cap_handle = (int32_t)memobj;
    m.cap_rights = CAP_READ | CAP_WRITE;
    m.cap_flags = IPC_CAP_PRESENT;
    if ((int64_t)syscall2(SYS_EP_CALL, TEST_ENDPOINT_CAP, (u64)(uintptr_t)&m) != 0)
        return -1;
    if (os_windows_driver_io_dispatch_status(m.data[1]) != 0 ||
        os_windows_driver_io_status(m.data[1]) != 0 || m.data[2] != 8U)
        return -2;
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
    pstr("windows real Null client: starting");
    ipc_msg_t m;
    u32 count = 0;
    for (u32 a = 0; a < 20000U; ++a) {
        clear_msg(&m);
        m.label = OS_WINDOWS_DRIVER_IO_LABEL;
        m.data[0] = os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_QUERY_DEVICE, 0U);
        if ((int64_t)syscall2(SYS_EP_CALL, TEST_ENDPOINT_CAP, (u64)(uintptr_t)&m) == 0 &&
            m.label == OS_WINDOWS_DRIVER_IO_LABEL && (u32)m.data[1] >= 1U) {
            count = (u32)m.data[1];
            break;
        }
        yield_pause(100U);
    }
    pval("windows real Null device count", count);
    if (count != 1U) fail(1U);

    clear_msg(&m);
    m.label = OS_WINDOWS_DRIVER_IO_LABEL;
    m.data[0] = os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_OPEN, 0U);
    if ((int64_t)syscall2(SYS_EP_CALL, TEST_ENDPOINT_CAP, (u64)(uintptr_t)&m) != 0 ||
        m.label != OS_WINDOWS_DRIVER_IO_LABEL ||
        os_windows_driver_io_request_operation(m.data[0]) != OS_WINDOWS_DRIVER_IO_OPEN)
        fail(2U);
    u32 token = os_windows_driver_io_request_value(m.data[0]);
    if (!token || os_windows_driver_io_dispatch_status(m.data[1]) != 0 ||
        os_windows_driver_io_status(m.data[1]) != 0)
        fail(3U);

    int64_t mem = (int64_t)syscall2(SYS_MEMOBJ_CREATE, TEST_MEM_BROKER_CAP, 1U);
    if (mem < 0 || (u64)mem >= CAP_HANDLE_LIMIT) fail(4U);
    if (syscall3(SYS_MEMOBJ_MAP, (u64)mem, TEST_BUFFER_VIRT, MEMOBJ_MAP_WRITE) != 0U)
        fail(5U);
    volatile u8 *buffer = (volatile u8 *)(uintptr_t)TEST_BUFFER_VIRT;

    if (do_write((int)mem, buffer, token) != 0) fail(6U);

    for (u32 i = 0; i < 8U; ++i) buffer[i] = 0xA5U;
    clear_msg(&m);
    m.label = OS_WINDOWS_DRIVER_IO_LABEL;
    m.data[0] = os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_READ, token);
    m.data[2] = os_windows_driver_io_pack_lengths(0U, 8U);
    m.cap_handle = (int32_t)mem;
    m.cap_rights = CAP_READ | CAP_WRITE;
    m.cap_flags = IPC_CAP_PRESENT;
    if ((int64_t)syscall2(SYS_EP_CALL, TEST_ENDPOINT_CAP, (u64)(uintptr_t)&m) != 0 ||
        (u32)os_windows_driver_io_dispatch_status(m.data[1]) != STATUS_END_OF_FILE_U ||
        (u32)os_windows_driver_io_status(m.data[1]) != STATUS_END_OF_FILE_U ||
        m.data[2] != 0U)
        fail(7U);
    for (u32 i = 0; i < 8U; ++i) if (buffer[i] != 0xA5U) fail(8U);

    for (u32 i = 0; i < 24U; ++i) buffer[i] = 0xEEU;
    clear_msg(&m);
    m.label = OS_WINDOWS_DRIVER_IO_LABEL;
    m.data[0] = os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_QUERY_INFORMATION, token);
    m.data[1] = 5U;
    m.data[2] = os_windows_driver_io_pack_lengths(0U, 24U);
    m.cap_handle = (int32_t)mem;
    m.cap_rights = CAP_READ | CAP_WRITE;
    m.cap_flags = IPC_CAP_PRESENT;
    if ((int64_t)syscall2(SYS_EP_CALL, TEST_ENDPOINT_CAP, (u64)(uintptr_t)&m) != 0 ||
        os_windows_driver_io_status(m.data[1]) != 0 || m.data[2] != 24U)
        fail(9U);
    for (u32 i = 0; i < 16U; ++i) if (buffer[i] != 0U) fail(10U);
    if (buffer[16] != 1U) fail(10U);
    pstr("windows real Null test: WRITE/READ/QUERY_INFORMATION PASS");

    for (u32 i = 0; i < 32U; ++i) buffer[i] = (u8)i;
    clear_msg(&m);
    m.label = OS_WINDOWS_DRIVER_IO_LABEL;
    m.data[0] = os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL, token);
    m.data[1] = 0x00222800U; /* DeviceType 0x22, Function 0x200, BUFFERED, ANY_ACCESS */
    m.data[2] = os_windows_driver_io_pack_lengths(16U, 16U);
    m.cap_handle = (int32_t)mem;
    m.cap_rights = CAP_READ | CAP_WRITE;
    m.cap_flags = IPC_CAP_PRESENT;
    if ((int64_t)syscall2(SYS_EP_CALL, TEST_ENDPOINT_CAP, (u64)(uintptr_t)&m) != 0 ||
        m.label != OS_WINDOWS_DRIVER_IO_LABEL ||
        (u32)os_windows_driver_io_dispatch_status(m.data[1]) != STATUS_INVALID_DEVICE_REQUEST_U ||
        (u32)os_windows_driver_io_status(m.data[1]) != STATUS_INVALID_DEVICE_REQUEST_U ||
        m.data[2] != 0U)
        fail(11U);
    pval("windows real Null IOCTL unregistered major status",
         (u32)os_windows_driver_io_status(m.data[1]));
    if (do_write((int)mem, buffer, token) != 0) fail(12U);
    pstr("windows real Null test: unregistered IOCTL and session survival PASS");

    u32 named_token = 0, opened = 0;
    for (u32 a = 0; a < 2000U && !opened; ++a) {
        if (open_named_utf16((int)mem, buffer, MIXED_DEV_NULL, &named_token) == 1) {
            opened = 1;
            break;
        }
        yield_pause(100U);
    }
    if (!opened || !named_token) fail(13U);
    if (do_write((int)mem, buffer, named_token) != 0 || close_token(named_token) != 0)
        fail(14U);
    pstr("windows real Null test: OPEN_NAMED direct \\Device\\Null PASS");

    u32 bytes = w_units(DOSDEVICES_NULL) * 2U;
    for (u32 i = 0; i < bytes; ++i) buffer[i] = ((const u8 *)DOSDEVICES_NULL)[i];
    u32 tok_u = 1U, disp_u = 0, io_u = 0;
    if (open_named_raw((int)mem, bytes, &tok_u, &disp_u, &io_u) != 0 ||
        tok_u != 0U || disp_u != STATUS_OBJECT_NAME_NOT_FOUND_U ||
        io_u != STATUS_OBJECT_NAME_NOT_FOUND_U)
        fail(15U);
    pval("windows real Null no symlink OPEN_NAMED status", io_u);
    pstr("windows real Null test: no fabricated DosDevices symlink PASS");
    pstr("windows real Null client: initial phase PASS");
    pstr("windows real Null client: session left open");

    int invalidated = 0;
    for (u32 a = 0; a < 200000U; ++a) {
        if (do_write((int)mem, buffer, token) != 0) {
            invalidated = 1;
            break;
        }
        yield_pause(200U);
    }
    if (!invalidated) fail(16U);
    pstr("windows real Null client: old session invalidated");

    u32 token2 = 0, opened2 = 0;
    for (u32 a = 0; a < 200000U && !opened2; ++a) {
        if (open_named_utf16((int)mem, buffer, MIXED_DEV_NULL, &token2) == 1) {
            opened2 = 1;
            break;
        }
        yield_pause(200U);
    }
    if (!opened2 || !token2) fail(17U);
    if (do_write((int)mem, buffer, token2) != 0 || close_token(token2) != 0) fail(18U);
    pstr("windows real Null test: post-restart OPEN_NAMED PASS");

    (void)syscall2(SYS_MEMOBJ_UNMAP, (u64)mem, TEST_BUFFER_VIRT);
    (void)syscall2(SYS_CAP_REVOKE, (u64)mem, CAP_READ | CAP_WRITE | CAP_GRANT);
    pstr("windows real Null client: PASS");
    (void)syscall1(SYS_THREAD_EXIT_GROUP, 0U);
    for (;;) {
    }
}
