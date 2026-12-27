/* Ring 3 data-plane client for the WDM lifecycle fixture.
 *
 * Holds an OPEN session without closing it across manager-requested orderly
 * stop, verifies IOCTL success and NTSTATUS error paths, then after the runner
 * restarts checks the old token is rejected and completes a fresh OPEN/IOCTL/
 * CLOSE on the restarted driver. Cap 0 is the runner endpoint grant, cap 1 is
 * the Memory Broker grant. */

#include "../include/abi/syscall.h"
#include "../include/abi/windows_driver_io.h"

#define TEST_ENDPOINT_CAP 0U
#define TEST_MEM_BROKER_CAP 1U
#define TEST_BUFFER_PAGES 1U
#define TEST_BUFFER_VIRT 0x30000000ULL
#define IOCTL_KWDM_ECHO 0x00222404U
#define IOCTL_KWDM_INFO 0x00222408U
#define IOCTL_KWDM_UNKNOWN 0x002227FCU
#define KWDM_MAGIC 0x4B57444DU
#define STATUS_BUFFER_TOO_SMALL_U 0xC0000023U
#define STATUS_INVALID_DEVICE_REQUEST_U 0xC0000010U
#define STATUS_INVALID_PARAMETER_U 0xC000000DU

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long u64;

static void print_text(const char *text) {
    (void)syscall1(SYS_DEBUG_LOG, (u64)(uintptr_t)text);
}

static void print_value(const char *label, u64 value) {
    (void)syscall2(SYS_DEBUG_U64, (u64)(uintptr_t)label, value);
}

static __attribute__((noreturn)) void fail(u64 stage) {
    print_text("windows WDM lifecycle client: FAIL");
    print_value("windows WDM lifecycle client stage", stage);
    (void)syscall1(SYS_THREAD_EXIT_GROUP, 1U);
    for (;;) {
    }
}

static void yield_pause(u32 iterations) {
    for (u32 i = 0; i < iterations; ++i) (void)syscall1(SYS_YIELD, 0);
}

static void clear_message(ipc_msg_t *message) {
    message->label = 0;
    message->data[0] = 0;
    message->data[1] = 0;
    message->data[2] = 0;
    message->cap_handle = -1;
    message->cap_rights = 0;
    message->cap_flags = 0;
    message->reserved = 0;
    message->sender_group_id = 0;
}

static int call_endpoint(ipc_msg_t *message) {
    return (int64_t)syscall2(SYS_EP_CALL, TEST_ENDPOINT_CAP,
                             (u64)(uintptr_t)message) == 0 ? 0 : -1;
}

static int reply_matches(const ipc_msg_t *reply, u32 operation, u32 key) {
    return reply->label == OS_WINDOWS_DRIVER_IO_LABEL &&
           reply->data[0] == os_windows_driver_io_request_key(operation, key);
}

static int open_device(u32 *token_out) {
    ipc_msg_t message;
    clear_message(&message);
    message.label = OS_WINDOWS_DRIVER_IO_LABEL;
    message.data[0] = os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_OPEN, 0U);
    if (call_endpoint(&message) != 0 ||
        message.label != OS_WINDOWS_DRIVER_IO_LABEL ||
        os_windows_driver_io_request_operation(message.data[0]) !=
            OS_WINDOWS_DRIVER_IO_OPEN)
        return -1;
    int32_t dispatch = os_windows_driver_io_dispatch_status(message.data[1]);
    int32_t io = os_windows_driver_io_status(message.data[1]);
    u32 token = os_windows_driver_io_request_value(message.data[0]);
    if (!token || dispatch != 0 || io != 0) return -1;
    *token_out = token;
    return 0;
}

static int do_ioctl(u32 token, u32 code, u32 input_bytes, u32 output_bytes,
                    int memory_object, int32_t *dispatch_out,
                    int32_t *io_out, u64 *info_out) {
    ipc_msg_t message;
    clear_message(&message);
    message.label = OS_WINDOWS_DRIVER_IO_LABEL;
    message.data[0] = os_windows_driver_io_request_key(
        OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL, token);
    message.data[1] = code;
    message.data[2] = os_windows_driver_io_pack_lengths(input_bytes, output_bytes);
    if (input_bytes != 0U || output_bytes != 0U) {
        message.cap_handle = (int32_t)memory_object;
        message.cap_rights = CAP_READ | CAP_WRITE;
        message.cap_flags = IPC_CAP_PRESENT;
    }
    if (call_endpoint(&message) != 0 ||
        !reply_matches(&message, OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL, token))
        return -1;
    *dispatch_out = os_windows_driver_io_dispatch_status(message.data[1]);
    *io_out = os_windows_driver_io_status(message.data[1]);
    *info_out = message.data[2];
    return 0;
}

static u32 read_u32_le(volatile const u8 *p) {
    return (u32)p[0] | ((u32)p[1] << 8U) | ((u32)p[2] << 16U) | ((u32)p[3] << 24U);
}

void _start(void) {
    print_text("windows WDM lifecycle client: starting");
    ipc_msg_t message;
    clear_message(&message);
    message.label = OS_WINDOWS_DRIVER_IO_LABEL;
    message.data[0] = os_windows_driver_io_request_key(
        OS_WINDOWS_DRIVER_IO_QUERY_DEVICE, 0U);
    if (call_endpoint(&message) != 0 ||
        !reply_matches(&message, OS_WINDOWS_DRIVER_IO_QUERY_DEVICE, 0U) ||
        (u32)message.data[1] != 1U || (u32)message.data[2] != 0x22U)
        fail(1U);

    u32 token = 0;
    for (u32 attempt = 0; attempt < 20000U; ++attempt) {
        if (open_device(&token) == 0) break;
        yield_pause(100U);
    }
    if (!token) fail(2U);
    print_text("windows WDM lifecycle client: OPEN 1 PASS");

    int64_t memory_object = (int64_t)syscall2(SYS_MEMOBJ_CREATE,
                                               TEST_MEM_BROKER_CAP,
                                               TEST_BUFFER_PAGES);
    if (memory_object < 0 || (u64)memory_object >= CAP_HANDLE_LIMIT) fail(3U);
    if (syscall3(SYS_MEMOBJ_MAP, (u64)memory_object, TEST_BUFFER_VIRT,
                 MEMOBJ_MAP_WRITE) != 0U)
        fail(4U);
    volatile u8 *buffer = (volatile u8 *)(uintptr_t)TEST_BUFFER_VIRT;

    int32_t dispatch = 0, io = 0;
    u64 information = 0;
    for (u32 i = 0; i < 16U; ++i) buffer[i] = (u8)(0x30U + i);
    for (u32 i = 16U; i < 32U; ++i) buffer[i] = 0xEEU;
    if (do_ioctl(token, IOCTL_KWDM_ECHO, 16U, 32U, (int)memory_object,
                 &dispatch, &io, &information) != 0 ||
        dispatch != 0 || io != 0 || information != 16U)
        fail(5U);
    for (u32 i = 0; i < 16U; ++i)
        if (buffer[i] != (u8)((0x30U + i) ^ 0xA5U)) fail(6U);
    for (u32 i = 16U; i < 32U; ++i)
        if (buffer[i] != 0xEEU) fail(7U);
    print_text("windows WDM lifecycle client: ECHO IOCTL PASS");

    for (u32 i = 0; i < 32U; ++i) buffer[i] = 0;
    if (do_ioctl(token, IOCTL_KWDM_INFO, 0U, 32U, (int)memory_object,
                 &dispatch, &io, &information) != 0 ||
        dispatch != 0 || io != 0 || information != 32U)
        fail(8U);
    if (read_u32_le(buffer) != KWDM_MAGIC ||
        read_u32_le(buffer + 4) != 32U ||
        read_u32_le(buffer + 8) < 24U ||
        read_u32_le(buffer + 12) != 1U ||
        read_u32_le(buffer + 16) != 0U ||
        read_u32_le(buffer + 20) != 0U ||
        read_u32_le(buffer + 28) != 1U)
        fail(9U);
    print_value("windows WDM lifecycle client extension bytes",
                read_u32_le(buffer + 8));

    for (u32 i = 0; i < 32U; ++i) buffer[i] = 0;
    if (do_ioctl(token, IOCTL_KWDM_INFO, 0U, 8U, (int)memory_object,
                 &dispatch, &io, &information) != 0 ||
        (u32)dispatch != STATUS_BUFFER_TOO_SMALL_U ||
        (u32)io != STATUS_BUFFER_TOO_SMALL_U || information != 0U)
        fail(10U);
    print_text("windows WDM lifecycle client: short IOCTL rejection PASS");

    if (do_ioctl(token, IOCTL_KWDM_UNKNOWN, 16U, 16U, (int)memory_object,
                 &dispatch, &io, &information) != 0 ||
        (u32)dispatch != STATUS_INVALID_DEVICE_REQUEST_U ||
        (u32)io != STATUS_INVALID_DEVICE_REQUEST_U || information != 0U)
        fail(11U);
    print_text("windows WDM lifecycle client: unknown IOCTL rejection PASS");

    print_text("windows WDM lifecycle client: IOCTL PASS");
    print_text("windows WDM lifecycle client: session left open");

    int session_invalidated = 0;
    for (u32 attempt = 0; attempt < 200000U; ++attempt) {
        for (u32 i = 0; i < 16U; ++i) buffer[i] = (u8)(0x30U + i);
        dispatch = 0;
        io = 0;
        information = 0;
        int call_rc = do_ioctl(token, IOCTL_KWDM_ECHO, 16U, 32U,
                               (int)memory_object,
                               &dispatch, &io, &information);
        if (call_rc != 0 ||
            (u32)dispatch == STATUS_INVALID_PARAMETER_U) {
            session_invalidated = 1;
            break;
        }
        if (dispatch != 0 || io != 0) fail(12U);
        yield_pause(200U);
    }
    if (!session_invalidated) fail(13U);
    print_text("windows WDM lifecycle client: old session invalidated");

    u32 token2 = 0;
    for (u32 attempt = 0; attempt < 200000U; ++attempt) {
        if (open_device(&token2) == 0) break;
        yield_pause(200U);
    }
    if (!token2) fail(14U);

    for (u32 i = 0; i < 16U; ++i) buffer[i] = (u8)(0x50U + i);
    if (do_ioctl(token2, IOCTL_KWDM_ECHO, 16U, 32U, (int)memory_object,
                 &dispatch, &io, &information) != 0 ||
        dispatch != 0 || io != 0 || information != 16U)
        fail(15U);
    for (u32 i = 0; i < 16U; ++i)
        if (buffer[i] != (u8)((0x50U + i) ^ 0xA5U)) fail(16U);

    clear_message(&message);
    message.label = OS_WINDOWS_DRIVER_IO_LABEL;
    message.data[0] = os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_CLOSE,
                                                      token2);
    if (call_endpoint(&message) != 0 ||
        !reply_matches(&message, OS_WINDOWS_DRIVER_IO_CLOSE, token2))
        fail(17U);

    print_text("windows WDM lifecycle client: restart IOCTL PASS");
    print_text("windows WDM lifecycle client: PASS");
    (void)syscall2(SYS_MEMOBJ_UNMAP, (u64)memory_object, TEST_BUFFER_VIRT);
    (void)syscall2(SYS_CAP_REVOKE, (u64)memory_object,
                   CAP_READ | CAP_WRITE | CAP_GRANT);
    (void)syscall1(SYS_THREAD_EXIT_GROUP, 0U);
    for (;;) {
    }
}
