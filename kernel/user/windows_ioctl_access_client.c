/* Ring 3 endpoint client verifying CTL_CODE Method/Access bit handling in the OS.
 * Positive: METHOD_BUFFERED IOCTLs with FILE_READ_ACCESS / FILE_WRITE_ACCESS /
 * FILE_READ|WRITE_ACCESS reach the guest callback and return exact XOR results.
 * Guest-reached negative: unknown buffered code with FILE_READ_ACCESS returns
 * driver NTSTATUS 0xC0000010 and increments the guest counter.
 * Pre-guest negative: non-buffered methods (IN_DIRECT/OUT_DIRECT/NEITHER) with
 * both Access=0 and Access=3 are rejected by the runner with 0xC000000D and the
 * guest callback counter never changes for them. */

#include "../include/abi/syscall.h"
#include "../include/abi/windows_driver_io.h"

#define TEST_ENDPOINT_CAP 0U
#define TEST_MEM_BROKER_CAP 1U
#define TEST_BUFFER_PAGES 1U
#define TEST_BUFFER_VIRT 0x31000000ULL

#define ACC_IOCTL_CODE(dt, fn, method, access) \
    (((unsigned int)(dt) << 16U) | ((unsigned int)(access) << 14U) | \
     ((unsigned int)(fn) << 2U) | (unsigned int)(method))

#define IOCTL_ACC_STATS ACC_IOCTL_CODE(0x22, 0xB00, 0U, 0U)
#define IOCTL_ACC_XOR_READ ACC_IOCTL_CODE(0x22, 0xB01, 0U, 1U)
#define IOCTL_ACC_XOR_WRITE ACC_IOCTL_CODE(0x22, 0xB01, 0U, 2U)
#define IOCTL_ACC_XOR_RW ACC_IOCTL_CODE(0x22, 0xB01, 0U, 3U)
#define IOCTL_ACC_UNKNOWN_BUF_R ACC_IOCTL_CODE(0x22, 0xB99, 0U, 1U)

_Static_assert(IOCTL_ACC_STATS == 0x00222C00U, "stats ioctl value mismatch");
_Static_assert(IOCTL_ACC_XOR_READ == 0x00226C04U, "read access ioctl value mismatch");
_Static_assert(IOCTL_ACC_XOR_WRITE == 0x0022AC04U, "write access ioctl value mismatch");
_Static_assert(IOCTL_ACC_XOR_RW == 0x0022EC04U, "rw access ioctl value mismatch");
_Static_assert(IOCTL_ACC_UNKNOWN_BUF_R == 0x00226E64U, "unknown buf ioctl value mismatch");

#define STATUS_INVALID_PARAMETER_U 0xC000000DU
#define STATUS_INVALID_DEVICE_REQUEST_U 0xC0000010U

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
    print_text("windows IOCTL access test: FAIL");
    print_value("windows IOCTL access test stage", stage);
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

static void fill_input(volatile u8 *buffer, u8 base) {
    for (u32 i = 0; i < 8U; ++i) buffer[i] = (u8)(base + i);
    for (u32 i = 8U; i < 32U; ++i) buffer[i] = 0xEEU;
}

static u32 read_nonstats_count(volatile u8 *buffer, int memobj, u32 token) {
    for (u32 i = 0; i < 32U; ++i) buffer[i] = 0;
    int32_t dispatch = 0, io = 0;
    u64 info = 0;
    if (do_ioctl(token, IOCTL_ACC_STATS, 0U, 32U, memobj, &dispatch, &io, &info) != 0 ||
        dispatch != 0 || io != 0 || info != 32U || read_u32_le(buffer) != 0x49414343U)
        fail(90U);
    return read_u32_le(buffer + 4);
}

void _start(void) {
    print_text("windows IOCTL access test: starting");
    ipc_msg_t message;
    clear_message(&message);
    message.label = OS_WINDOWS_DRIVER_IO_LABEL;
    message.data[0] = os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_QUERY_DEVICE, 0U);
    if (call_endpoint(&message) != 0 ||
        !reply_matches(&message, OS_WINDOWS_DRIVER_IO_QUERY_DEVICE, 0U) ||
        (u32)message.data[1] != 1U || (u32)message.data[2] != 0x22U)
        fail(1U);

    clear_message(&message);
    message.label = OS_WINDOWS_DRIVER_IO_LABEL;
    message.data[0] = os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_OPEN, 0U);
    if (call_endpoint(&message) != 0 || message.label != OS_WINDOWS_DRIVER_IO_LABEL ||
        os_windows_driver_io_request_operation(message.data[0]) != OS_WINDOWS_DRIVER_IO_OPEN)
        fail(2U);
    u32 token = os_windows_driver_io_request_value(message.data[0]);
    if (!token || os_windows_driver_io_dispatch_status(message.data[1]) != 0 ||
        os_windows_driver_io_status(message.data[1]) != 0)
        fail(3U);

    int64_t memory_object = (int64_t)syscall2(SYS_MEMOBJ_CREATE, TEST_MEM_BROKER_CAP,
                                               TEST_BUFFER_PAGES);
    if (memory_object < 0 || (u64)memory_object >= CAP_HANDLE_LIMIT) fail(4U);
    if (syscall3(SYS_MEMOBJ_MAP, (u64)memory_object, TEST_BUFFER_VIRT,
                 MEMOBJ_MAP_WRITE) != 0U)
        fail(5U);
    volatile u8 *buffer = (volatile u8 *)(uintptr_t)TEST_BUFFER_VIRT;

    int32_t dispatch = 0, io = 0;
    u64 info = 0;
    u32 base_count = read_nonstats_count(buffer, (int)memory_object, token);
    print_value("windows IOCTL access test baseline non-stats count", base_count);

    struct { u32 code; u8 mask; } pos[3] = {
        {IOCTL_ACC_XOR_READ, 0x33U},
        {IOCTL_ACC_XOR_WRITE, 0x77U},
        {IOCTL_ACC_XOR_RW, 0x55U},
    };
    const char *pos_markers[3] = {
        "windows IOCTL access test: FILE_READ_ACCESS buffered IOCTL PASS",
        "windows IOCTL access test: FILE_WRITE_ACCESS buffered IOCTL PASS",
        "windows IOCTL access test: FILE_READ_WRITE_ACCESS buffered IOCTL PASS",
    };
    for (u32 k = 0; k < 3U; ++k) {
        fill_input(buffer, 0x10U);
        if (do_ioctl(token, pos[k].code, 8U, 32U, (int)memory_object,
                     &dispatch, &io, &info) != 0 ||
            dispatch != 0 || io != 0 || info != 8U) {
            print_value("windows IOCTL access test failed dispatch", (u32)dispatch);
            print_value("windows IOCTL access test failed code", pos[k].code);
            fail(10U + k);
        }
        for (u32 i = 0; i < 8U; ++i)
            if (buffer[i] != (u8)((0x10U + i) ^ pos[k].mask)) fail(20U + k);
        for (u32 i = 8U; i < 32U; ++i)
            if (buffer[i] != 0xEEU) fail(25U + k);
        print_text(pos_markers[k]);
    }

    fill_input(buffer, 0x40U);
    if (do_ioctl(token, IOCTL_ACC_UNKNOWN_BUF_R, 8U, 16U, (int)memory_object,
                 &dispatch, &io, &info) != 0 ||
        (u32)dispatch != STATUS_INVALID_DEVICE_REQUEST_U ||
        (u32)io != STATUS_INVALID_DEVICE_REQUEST_U || info != 0U)
        fail(30U);
    print_value("windows IOCTL access test guest unknown buffered status",
                (u32)io);
    print_text("windows IOCTL access test: guest-reached unknown buffered IOCTL PASS");

    u32 before_rej = read_nonstats_count(buffer, (int)memory_object, token);
    print_value("windows IOCTL access test non-stats count before rejects", before_rej);
    if (before_rej != base_count + 4U) fail(31U);

    u32 rejected_ok = 0;
    u32 method_seen[4] = {0, 0, 0, 0};
    for (u32 method = 1U; method <= 3U; ++method) {
        for (u32 access = 0U; access <= 3U; access += 3U) {
            u32 code = ACC_IOCTL_CODE(0x22U, 0xB01U, method, access);
            fill_input(buffer, 0x60U);
            if (do_ioctl(token, code, 16U, 16U, (int)memory_object,
                         &dispatch, &io, &info) != 0) {
                print_value("windows IOCTL access test unexpected nonbuf code", code);
                fail(40U + method);
            }
            if ((u32)dispatch != STATUS_INVALID_PARAMETER_U ||
                (u32)io != STATUS_INVALID_PARAMETER_U || info != 0U) {
                print_value("windows IOCTL access test nonbuf dispatch", (u32)dispatch);
                print_value("windows IOCTL access test nonbuf io", (u32)io);
                print_value("windows IOCTL access test nonbuf code", code);
                fail(50U + method);
            }
            rejected_ok++;
            method_seen[method] = 1U;
        }
    }
    if (rejected_ok != 6U || !method_seen[1] || !method_seen[2] || !method_seen[3])
        fail(60U);
    print_value("windows IOCTL access test non-buffered rejected status",
                (u64)STATUS_INVALID_PARAMETER_U);
    print_value("windows IOCTL access test non-buffered rejected count", rejected_ok);
    print_text("windows IOCTL access test: METHOD_IN_DIRECT negative PASS");
    print_text("windows IOCTL access test: METHOD_OUT_DIRECT negative PASS");
    print_text("windows IOCTL access test: METHOD_NEITHER negative PASS");

    u32 after_rej = read_nonstats_count(buffer, (int)memory_object, token);
    print_value("windows IOCTL access test non-stats count after rejects", after_rej);
    if (after_rej != before_rej) fail(61U);
    print_text("windows IOCTL access test: guest callback not entered on non-buffered PASS");

    clear_message(&message);
    message.label = OS_WINDOWS_DRIVER_IO_LABEL;
    message.data[0] = os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_CLOSE, token);
    if (call_endpoint(&message) != 0 ||
        !reply_matches(&message, OS_WINDOWS_DRIVER_IO_CLOSE, token))
        fail(70U);
    if (os_windows_driver_io_dispatch_status(message.data[1]) != 0 ||
        os_windows_driver_io_status(message.data[1]) != 0)
        fail(71U);

    (void)syscall2(SYS_MEMOBJ_UNMAP, (u64)memory_object, TEST_BUFFER_VIRT);
    (void)syscall2(SYS_CAP_REVOKE, (u64)memory_object,
                   CAP_READ | CAP_WRITE | CAP_GRANT);
    print_text("windows IOCTL access test: PASS");
    (void)syscall1(SYS_THREAD_EXIT_GROUP, 0U);
    for (;;) {
    }
}
