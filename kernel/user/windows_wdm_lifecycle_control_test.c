/* Ring 3 driver-control client for the WDM lifecycle QEMU test.
 *
 * Launched with boot tag user:windows-driver-stop-test so kernel main grants
 * handle 0 = driver-control service endpoint. Requests STOP of the fixture
 * while the data client holds an open session, restarts it, and checks manager
 * state transitions. */

#include "../include/abi/syscall.h"
#include "../include/abi/driver_manager_service.h"

#define TEST_CONTROL_CAP 0U
#define TEST_DRIVER_ID 65030ULL
#define TEST_ENUM_LIMIT 64U
#define TEST_POLL_LIMIT 200000U

typedef unsigned int u32;
typedef unsigned long u64;

static void print_text(const char *text) {
    (void)syscall1(SYS_DEBUG_LOG, (u64)(uintptr_t)text);
}

static void print_value(const char *label, u64 value) {
    (void)syscall2(SYS_DEBUG_U64, (u64)(uintptr_t)label, value);
}

static __attribute__((noreturn)) void fail(u64 stage) {
    print_text("windows WDM lifecycle control test: FAIL");
    print_value("windows WDM lifecycle control test stage", stage);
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

static int driver_control_call(u64 operation, u64 argument, u64 argument2,
                               ipc_msg_t *reply) {
    ipc_msg_t request;
    clear_message(&request);
    request.label = OS_DRIVER_MANAGER_REQUEST_LABEL;
    request.data[0] = operation;
    request.data[1] = argument;
    request.data[2] = argument2;
    if ((int64_t)syscall2(SYS_EP_CALL, TEST_CONTROL_CAP,
                          (u64)(uintptr_t)&request) != 0)
        return -1;
    if (request.label != OS_DRIVER_MANAGER_REPLY_LABEL ||
        request.data[0] != operation || request.cap_handle >= 0 ||
        request.cap_rights != 0 || request.cap_flags != 0 ||
        request.reserved != 0)
        return -1;
    *reply = request;
    return 0;
}

static int find_target(u32 *index_out, u32 *flags_out) {
    for (u32 index = 0; index < TEST_ENUM_LIMIT; ++index) {
        ipc_msg_t reply;
        if (driver_control_call(OS_DRIVER_MANAGER_OP_ENUM, index, 0,
                                &reply) != 0)
            return -1;
        if (!reply.data[1]) return 0;
        if (reply.data[1] != TEST_DRIVER_ID) continue;
        if (reply.data[2] > 0xFFFFFFFFULL) return -1;
        *index_out = index;
        *flags_out = (u32)reply.data[2];
        return 1;
    }
    return -1;
}

void _start(void) {
    print_text("windows WDM lifecycle control test: starting");

    u32 index = 0, flags = 0;
    int running = 0;
    for (u32 attempt = 0; attempt < TEST_POLL_LIMIT; ++attempt) {
        int found = find_target(&index, &flags);
        if (found < 0) fail(1U);
        if (found > 0 && (flags & OS_DRIVER_MANAGER_ENTRY_PRESENT) &&
            (flags & OS_DRIVER_MANAGER_ENTRY_RUNNING) &&
            !(flags & OS_DRIVER_MANAGER_ENTRY_STARTING) &&
            !(flags & OS_DRIVER_MANAGER_ENTRY_STOPPING)) {
            running = 1;
            break;
        }
        yield_pause(100U);
    }
    if (!running) fail(2U);
    print_value("windows WDM lifecycle control test initial flags", flags);

    /* Let the data-plane client finish its IOCTL assertions and reach its
     * held-session loop before STOP is requested. The QEMU gate also checks
     * the serial line order. */
    yield_pause(20000U);

    ipc_msg_t reply;
    if (driver_control_call(OS_DRIVER_MANAGER_OP_STOP, TEST_DRIVER_ID, 0,
                            &reply) != 0 || (int64_t)reply.data[1] != 0)
        fail(3U);
    print_text("windows WDM lifecycle control test: STOP accepted");

    int restart_accepted = 0;
    for (u32 attempt = 0; attempt < TEST_POLL_LIMIT; ++attempt) {
        ipc_msg_t start_reply;
        if (driver_control_call(OS_DRIVER_MANAGER_OP_START, TEST_DRIVER_ID,
                                0, &start_reply) == 0 &&
            (int64_t)start_reply.data[1] == 0) {
            restart_accepted = 1;
            break;
        }
        yield_pause(100U);
    }
    if (!restart_accepted) fail(4U);
    print_text("windows WDM lifecycle control test: RESTART accepted");

    int restarted_running = 0;
    for (u32 attempt = 0; attempt < TEST_POLL_LIMIT; ++attempt) {
        u32 after_index = 0, after_flags = 0;
        int found = find_target(&after_index, &after_flags);
        if (found < 0) fail(5U);
        if (found > 0 && (after_flags & OS_DRIVER_MANAGER_ENTRY_PRESENT) &&
            (after_flags & OS_DRIVER_MANAGER_ENTRY_RUNNING) &&
            !(after_flags & OS_DRIVER_MANAGER_ENTRY_STARTING) &&
            !(after_flags & OS_DRIVER_MANAGER_ENTRY_STOPPING)) {
            restarted_running = 1;
            print_value("windows WDM lifecycle control test restart flags",
                        after_flags);
            break;
        }
        yield_pause(100U);
    }
    if (!restarted_running) fail(6U);

    yield_pause(5000U);
    print_text("windows WDM lifecycle control test: PASS");
    (void)syscall1(SYS_THREAD_EXIT_GROUP, 0U);
    for (;;) {
    }
}
