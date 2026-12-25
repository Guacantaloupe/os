/* Ring 3 client for the OS-authored WDM IOCTL compatibility fixture. The
 * manifest grants endpoint handle 0 (the fixture's private endpoint) and
 * Memory Broker handle 1. The client opens device 0, sends one buffered
 * custom IOCTL (XOR 8 bytes with 0x5A), an unknown control code, then closes
 * the session. Markers are deterministic for serial-log gating. */

#include "../include/abi/syscall.h"
#include "../include/abi/windows_driver_io.h"

#define TEST_ENDPOINT_CAP 0U
#define TEST_MEM_BROKER_CAP 1U
#define TEST_BUFFER_PAGES 1U
#define TEST_BUFFER_VIRT 0x30000000ULL
#define TEST_TRANSFER_BYTES 8U
#define TEST_IOCTL_XOR 0x00222004U
#define TEST_IOCTL_UNKNOWN 0x00222008U
#define TEST_IOCTL_XOR_MASK 0x5AU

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
    print_text("windows WDM IOCTL endpoint test: FAIL");
    print_value("windows WDM IOCTL endpoint test stage", stage);
    (void)syscall1(SYS_THREAD_EXIT_GROUP, 1U);
    for (;;) {
    }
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

static void fill_input(volatile u8 *buffer, u32 value) {
    for (u32 i = 0; i < TEST_TRANSFER_BYTES; ++i)
        buffer[i] = (u8)(value + i);
}

void _start(void) {
    print_text("windows WDM IOCTL endpoint test: starting");
    ipc_msg_t message;
    clear_message(&message);
    message.label = OS_WINDOWS_DRIVER_IO_LABEL;
    message.data[0] = os_windows_driver_io_request_key(
        OS_WINDOWS_DRIVER_IO_QUERY_DEVICE, 0U);
    if (call_endpoint(&message) != 0 ||
        !reply_matches(&message, OS_WINDOWS_DRIVER_IO_QUERY_DEVICE, 0U))
        fail(1U);
    u32 device_count = (u32)message.data[1];
    print_value("windows WDM IOCTL endpoint test device count", device_count);
    print_value("windows WDM IOCTL endpoint test device type",
                (u32)message.data[2]);
    if (device_count == 0U) fail(2U);

    clear_message(&message);
    message.label = OS_WINDOWS_DRIVER_IO_LABEL;
    message.data[0] =
        os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_OPEN, 0U);
    if (call_endpoint(&message) != 0 ||
        message.label != OS_WINDOWS_DRIVER_IO_LABEL ||
        os_windows_driver_io_request_operation(message.data[0]) !=
            OS_WINDOWS_DRIVER_IO_OPEN)
        fail(3U);
    u32 token = os_windows_driver_io_request_value(message.data[0]);
    int32_t open_dispatch = os_windows_driver_io_dispatch_status(message.data[1]);
    int32_t open_io = os_windows_driver_io_status(message.data[1]);
    print_value("windows WDM IOCTL endpoint test open dispatch status",
                (u32)open_dispatch);
    print_value("windows WDM IOCTL endpoint test open io status", (u32)open_io);
    if (!token || open_dispatch < 0 || open_io < 0) fail(4U);

    int64_t memory_object =
        (int64_t)syscall2(SYS_MEMOBJ_CREATE, TEST_MEM_BROKER_CAP,
                          TEST_BUFFER_PAGES);
    if (memory_object < 0 || (u64)memory_object >= CAP_HANDLE_LIMIT) fail(5U);
    if (syscall3(SYS_MEMOBJ_MAP, (u64)memory_object, TEST_BUFFER_VIRT,
                 MEMOBJ_MAP_WRITE) != 0U)
        fail(6U);
    volatile u8 *buffer = (volatile u8 *)(uintptr_t)TEST_BUFFER_VIRT;

    fill_input(buffer, 0x40U);
    clear_message(&message);
    message.label = OS_WINDOWS_DRIVER_IO_LABEL;
    message.data[0] = os_windows_driver_io_request_key(
        OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL, token);
    message.data[1] = TEST_IOCTL_XOR;
    message.data[2] = os_windows_driver_io_pack_lengths(
        TEST_TRANSFER_BYTES, TEST_TRANSFER_BYTES);
    message.cap_handle = (int32_t)memory_object;
    message.cap_rights = CAP_READ | CAP_WRITE;
    message.cap_flags = IPC_CAP_PRESENT;
    if (call_endpoint(&message) != 0 ||
        !reply_matches(&message, OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL, token))
        fail(7U);
    int32_t ioctl_dispatch =
        os_windows_driver_io_dispatch_status(message.data[1]);
    int32_t ioctl_io = os_windows_driver_io_status(message.data[1]);
    u64 ioctl_information = message.data[2];
    print_value("windows WDM IOCTL endpoint test ioctl dispatch status",
                (u32)ioctl_dispatch);
    print_value("windows WDM IOCTL endpoint test ioctl io status",
                (u32)ioctl_io);
    print_value("windows WDM IOCTL endpoint test ioctl information",
                ioctl_information);
    if (ioctl_dispatch != 0 || ioctl_io != 0 ||
        ioctl_information != TEST_TRANSFER_BYTES)
        fail(8U);
    for (u32 i = 0; i < TEST_TRANSFER_BYTES; ++i)
        if (buffer[i] != (u8)((0x40U + i) ^ TEST_IOCTL_XOR_MASK)) fail(9U);

    fill_input(buffer, 0x60U);
    clear_message(&message);
    message.label = OS_WINDOWS_DRIVER_IO_LABEL;
    message.data[0] = os_windows_driver_io_request_key(
        OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL, token);
    message.data[1] = TEST_IOCTL_UNKNOWN;
    message.data[2] = os_windows_driver_io_pack_lengths(
        TEST_TRANSFER_BYTES, TEST_TRANSFER_BYTES);
    message.cap_handle = (int32_t)memory_object;
    message.cap_rights = CAP_READ | CAP_WRITE;
    message.cap_flags = IPC_CAP_PRESENT;
    if (call_endpoint(&message) != 0 ||
        !reply_matches(&message, OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL, token))
        fail(10U);
    int32_t unknown_dispatch =
        os_windows_driver_io_dispatch_status(message.data[1]);
    int32_t unknown_io = os_windows_driver_io_status(message.data[1]);
    u64 unknown_information = message.data[2];
    print_value("windows WDM IOCTL endpoint test unknown dispatch status",
                (u32)unknown_dispatch);
    print_value("windows WDM IOCTL endpoint test unknown io status",
                (u32)unknown_io);
    print_value("windows WDM IOCTL endpoint test unknown information",
                unknown_information);
    if ((u32)unknown_dispatch != 0xC0000010U ||
        (u32)unknown_io != 0xC0000010U || unknown_information != 0U)
        fail(11U);

    clear_message(&message);
    message.label = OS_WINDOWS_DRIVER_IO_LABEL;
    message.data[0] =
        os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_CLOSE, token);
    if (call_endpoint(&message) != 0 ||
        !reply_matches(&message, OS_WINDOWS_DRIVER_IO_CLOSE, token))
        fail(12U);
    int32_t close_dispatch =
        os_windows_driver_io_dispatch_status(message.data[1]);
    int32_t close_io = os_windows_driver_io_status(message.data[1]);
    print_value("windows WDM IOCTL endpoint test close dispatch status",
                (u32)close_dispatch);
    print_value("windows WDM IOCTL endpoint test close io status",
                (u32)close_io);
    if (close_dispatch < 0 || close_io < 0) fail(13U);

    if (syscall2(SYS_MEMOBJ_UNMAP, (u64)memory_object,
                 TEST_BUFFER_VIRT) != 0U)
        fail(14U);
    if (syscall2(SYS_CAP_REVOKE, (u64)memory_object,
                 CAP_READ | CAP_WRITE | CAP_GRANT) != 0U)
        fail(15U);

    print_text("windows WDM IOCTL endpoint test: PASS");
    (void)syscall1(SYS_THREAD_EXIT_GROUP, 0U);
    for (;;) {
    }
}
