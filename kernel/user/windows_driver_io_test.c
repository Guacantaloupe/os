/* Ring 3 client for the Windows DBT runner device endpoint. The manifest
 * grants endpoint handle 0 (a delegated private endpoint) and Memory Broker
 * handle 1. The test opens device 0, writes and reads an 8-byte SystemBuffer,
 * queries FileStandardInformation (class 5), then closes the session. */

#include "../include/abi/syscall.h"
#include "../include/abi/windows_driver_io.h"

#define TEST_ENDPOINT_CAP 0U
#define TEST_MEM_BROKER_CAP 1U
#define TEST_BUFFER_PAGES 1U
#define TEST_BUFFER_VIRT 0x30000000ULL
#define TEST_TRANSFER_BYTES 8U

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
    print_text("windows driver endpoint IO test: FAIL");
    print_value("windows driver endpoint IO test stage", stage);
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

void _start(void) {
    print_text("windows driver endpoint IO test: starting");
    ipc_msg_t message;
    clear_message(&message);
    message.label = OS_WINDOWS_DRIVER_IO_LABEL;
    message.data[0] = os_windows_driver_io_request_key(
        OS_WINDOWS_DRIVER_IO_QUERY_DEVICE, 0U);
    if (call_endpoint(&message) != 0 ||
        !reply_matches(&message, OS_WINDOWS_DRIVER_IO_QUERY_DEVICE, 0U))
        fail(1U);
    u32 device_count = (u32)message.data[1];
    print_value("windows driver endpoint IO test device count", device_count);
    print_value("windows driver endpoint IO test device type",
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
    print_value("windows driver endpoint IO test open dispatch status",
                (u32)open_dispatch);
    print_value("windows driver endpoint IO test open io status", (u32)open_io);
    if (!token || open_dispatch < 0 || open_io < 0) fail(4U);

    int64_t memory_object =
        (int64_t)syscall2(SYS_MEMOBJ_CREATE, TEST_MEM_BROKER_CAP,
                          TEST_BUFFER_PAGES);
    if (memory_object < 0 || (u64)memory_object >= CAP_HANDLE_LIMIT) fail(5U);
    if (syscall3(SYS_MEMOBJ_MAP, (u64)memory_object, TEST_BUFFER_VIRT,
                 MEMOBJ_MAP_WRITE) != 0U)
        fail(6U);
    volatile u8 *buffer = (volatile u8 *)(uintptr_t)TEST_BUFFER_VIRT;
    for (u32 i = 0; i < TEST_TRANSFER_BYTES; ++i)
        buffer[i] = (u8)(0x40U + i);

    clear_message(&message);
    message.label = OS_WINDOWS_DRIVER_IO_LABEL;
    message.data[0] =
        os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_WRITE, token);
    message.data[2] = os_windows_driver_io_pack_lengths(
        TEST_TRANSFER_BYTES, 0U);
    message.cap_handle = (int32_t)memory_object;
    message.cap_rights = CAP_READ | CAP_WRITE;
    message.cap_flags = IPC_CAP_PRESENT;
    if (call_endpoint(&message) != 0 ||
        !reply_matches(&message, OS_WINDOWS_DRIVER_IO_WRITE, token))
        fail(7U);
    int32_t write_dispatch =
        os_windows_driver_io_dispatch_status(message.data[1]);
    int32_t write_io = os_windows_driver_io_status(message.data[1]);
    u64 write_information = message.data[2];
    print_value("windows driver endpoint IO test write dispatch status",
                (u32)write_dispatch);
    print_value("windows driver endpoint IO test write io status",
                (u32)write_io);
    print_value("windows driver endpoint IO test write information",
                write_information);
    if (write_dispatch < 0 || write_io < 0 ||
        write_information != TEST_TRANSFER_BYTES)
        fail(8U);

    for (u32 i = 0; i < TEST_TRANSFER_BYTES; ++i) buffer[i] = 0xA5U;
    clear_message(&message);
    message.label = OS_WINDOWS_DRIVER_IO_LABEL;
    message.data[0] =
        os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_READ, token);
    message.data[2] = os_windows_driver_io_pack_lengths(
        0U, TEST_TRANSFER_BYTES);
    message.cap_handle = (int32_t)memory_object;
    message.cap_rights = CAP_READ | CAP_WRITE;
    message.cap_flags = IPC_CAP_PRESENT;
    if (call_endpoint(&message) != 0 ||
        !reply_matches(&message, OS_WINDOWS_DRIVER_IO_READ, token))
        fail(9U);
    int32_t read_dispatch =
        os_windows_driver_io_dispatch_status(message.data[1]);
    int32_t read_io = os_windows_driver_io_status(message.data[1]);
    u64 read_information = message.data[2];
    print_value("windows driver endpoint IO test read dispatch status",
                (u32)read_dispatch);
    print_value("windows driver endpoint IO test read io status", (u32)read_io);
    print_value("windows driver endpoint IO test read information",
                read_information);
    if ((u32)read_dispatch != 0xC0000011U ||
        (u32)read_io != 0xC0000011U || read_information != 0U)
        fail(10U);
    for (u32 i = 0; i < TEST_TRANSFER_BYTES; ++i)
        if (buffer[i] != 0xA5U) fail(11U);

    for (u32 i = 0; i < 24U; ++i) buffer[i] = 0xEEU;
    clear_message(&message);
    message.label = OS_WINDOWS_DRIVER_IO_LABEL;
    message.data[0] = os_windows_driver_io_request_key(
        OS_WINDOWS_DRIVER_IO_QUERY_INFORMATION, token);
    message.data[1] = 5U;
    message.data[2] = os_windows_driver_io_pack_lengths(0U, 24U);
    message.cap_handle = (int32_t)memory_object;
    message.cap_rights = CAP_READ | CAP_WRITE;
    message.cap_flags = IPC_CAP_PRESENT;
    if (call_endpoint(&message) != 0 ||
        !reply_matches(&message, OS_WINDOWS_DRIVER_IO_QUERY_INFORMATION,
                       token))
        fail(12U);
    int32_t query_dispatch =
        os_windows_driver_io_dispatch_status(message.data[1]);
    int32_t query_io = os_windows_driver_io_status(message.data[1]);
    u64 query_information = message.data[2];
    print_value("windows driver endpoint IO test query dispatch status",
                (u32)query_dispatch);
    print_value("windows driver endpoint IO test query io status",
                (u32)query_io);
    print_value("windows driver endpoint IO test query information",
                query_information);
    if (query_dispatch < 0 || query_io < 0 || query_information != 24U)
        fail(13U);
    for (u32 i = 0; i < 16U; ++i)
        if (buffer[i] != 0U) fail(14U);
    if (buffer[16] != 1U) fail(14U);
    for (u32 i = 17U; i < 22U; ++i)
        if (buffer[i] != 0U) fail(14U);

    clear_message(&message);
    message.label = OS_WINDOWS_DRIVER_IO_LABEL;
    message.data[0] =
        os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_CLOSE, token);
    if (call_endpoint(&message) != 0 ||
        !reply_matches(&message, OS_WINDOWS_DRIVER_IO_CLOSE, token))
        fail(15U);
    int32_t close_dispatch =
        os_windows_driver_io_dispatch_status(message.data[1]);
    int32_t close_io = os_windows_driver_io_status(message.data[1]);
    print_value("windows driver endpoint IO test close dispatch status",
                (u32)close_dispatch);
    print_value("windows driver endpoint IO test close io status",
                (u32)close_io);
    if (close_dispatch < 0 || close_io < 0) fail(16U);

    if (syscall2(SYS_MEMOBJ_UNMAP, (u64)memory_object,
                 TEST_BUFFER_VIRT) != 0U)
        fail(17U);
    if (syscall2(SYS_CAP_REVOKE, (u64)memory_object,
                 CAP_READ | CAP_WRITE | CAP_GRANT) != 0U)
        fail(18U);

    print_text("windows driver endpoint IO test: PASS");
    (void)syscall1(SYS_THREAD_EXIT_GROUP, 0U);
    for (;;) {
    }
}
