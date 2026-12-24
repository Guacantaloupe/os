/* Ring 3 lifecycle test client for the AArch64 driver-control service.
 *
 * The kernel installs one driver-control endpoint capability at handle 0 when
 * this test boot module is present.  The client waits for the PL031 RTC
 * platform driver (manifest 3) to be running, then repeats the normal
 * OS_DRIVER_MANAGER_OP_STOP / OS_DRIVER_MANAGER_OP_START lifecycle several
 * times.  Each cycle must observe STOPPING, retry START until the old group has
 * quiesced and the manager can reopen the endpoint, and verify the restarted
 * driver returns to RUNNING. */

#include "../include/abi/syscall.h"
#include "../include/abi/driver_manager_service.h"

#define TEST_ENDPOINT_CAP 0U
#define TEST_DRIVER_ID 3ULL
#define TEST_VOLUME_DRIVER_ID 65100ULL
#define TEST_ENUM_LIMIT 64U
#define TEST_POLL_LIMIT 2000U
#define TEST_START_LIMIT 20000U
#define TEST_CYCLE_COUNT 3U

typedef unsigned int u32;
typedef unsigned long u64;

static void print_text(const char *text) {
    (void)syscall1(SYS_DEBUG_LOG, (u64)(uintptr_t)text);
}

static void print_value(const char *label, u64 value) {
    (void)syscall2(SYS_DEBUG_U64, (u64)(uintptr_t)label, value);
}

static __attribute__((noreturn)) void fail(u64 stage) {
    print_text("aarch64 driver stop test: FAIL");
    print_value("aarch64 driver stop test stage", stage);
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

static int driver_control_call(u64 operation, u64 argument, u64 argument2,
                               ipc_msg_t *reply) {
    ipc_msg_t request;
    clear_message(&request);
    request.label = OS_DRIVER_MANAGER_REQUEST_LABEL;
    request.data[0] = operation;
    request.data[1] = argument;
    request.data[2] = argument2;
    if ((int64_t)syscall2(SYS_EP_CALL, TEST_ENDPOINT_CAP,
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

/* Returns 1 when the target is present (index/flags filled), 0 at end of the
 * driver list, and -1 on a malformed reply or enumeration overflow. */
static int find_target_id(u64 driver_id, u32 *index_out, u32 *flags_out) {
    for (u32 index = 0; index < TEST_ENUM_LIMIT; ++index) {
        ipc_msg_t reply;
        if (driver_control_call(OS_DRIVER_MANAGER_OP_ENUM, index, 0,
                                &reply) != 0)
            return -1;
        if (!reply.data[1]) return 0;
        if (reply.data[1] != driver_id) continue;
        if (reply.data[2] > 0xFFFFFFFFULL) return -1;
        *index_out = index;
        *flags_out = (u32)reply.data[2];
        return 1;
    }
    return -1;
}

static int find_target(u32 *index_out, u32 *flags_out) {
    return find_target_id(TEST_DRIVER_ID, index_out, flags_out);
}

void _start(void) {
    print_text("aarch64 driver stop test: starting");

    u32 target_index = 0;
    u32 target_flags = 0;
    int found_running = 0;
    for (u32 attempt = 0; attempt < TEST_POLL_LIMIT; ++attempt) {
        u32 index = 0;
        u32 flags = 0;
        int found = find_target(&index, &flags);
        if (found < 0) fail(1U);
        if (found > 0) {
            target_index = index;
            target_flags = flags;
            if ((flags & OS_DRIVER_MANAGER_ENTRY_PRESENT) &&
                (flags & OS_DRIVER_MANAGER_ENTRY_RUNNING) &&
                !(flags & OS_DRIVER_MANAGER_ENTRY_STARTING) &&
                !(flags & OS_DRIVER_MANAGER_ENTRY_STOPPING)) {
                found_running = 1;
                break;
            }
            if (flags & OS_DRIVER_MANAGER_ENTRY_STOPPING) fail(2U);
        }
        (void)syscall1(SYS_YIELD, 0);
    }
    if (!found_running) fail(3U);
    print_value("aarch64 driver stop test target index", target_index);
    print_value("aarch64 driver stop test target flags", target_flags);

    for (u32 cycle = 1U; cycle <= TEST_CYCLE_COUNT; ++cycle) {
        print_value("aarch64 driver stop test cycle", cycle);

        ipc_msg_t reply;
        if (driver_control_call(OS_DRIVER_MANAGER_OP_STOP, TEST_DRIVER_ID, 0,
                                &reply) != 0)
            fail(4U);
        if ((int64_t)reply.data[1] != 0) {
            print_value("aarch64 driver stop test stop result", reply.data[1]);
            fail(5U);
        }
        print_text("aarch64 driver stop test: STOP accepted");

        u32 after_index = 0;
        u32 after_flags = 0;
        int after = find_target(&after_index, &after_flags);
        if (after != 1) fail(6U);
        print_value("aarch64 driver stop test flags after stop", after_flags);
        if (!(after_flags & OS_DRIVER_MANAGER_ENTRY_STOPPING) &&
            (after_flags & OS_DRIVER_MANAGER_ENTRY_RUNNING))
            fail(7U);

        int restart_accepted = 0;
        for (u32 attempt = 0; attempt < TEST_START_LIMIT; ++attempt) {
            ipc_msg_t start_reply;
            if (driver_control_call(OS_DRIVER_MANAGER_OP_START, TEST_DRIVER_ID,
                                    0, &start_reply) != 0)
                fail(8U);
            if ((int64_t)start_reply.data[1] == 0) {
                restart_accepted = 1;
                break;
            }
            (void)syscall1(SYS_YIELD, 0);
        }
        if (!restart_accepted) fail(9U);
        print_text("aarch64 driver stop test: RESTART accepted");

        int restarted_running = 0;
        for (u32 attempt = 0; attempt < TEST_POLL_LIMIT; ++attempt) {
            u32 index = 0;
            u32 flags = 0;
            int found = find_target(&index, &flags);
            if (found < 0) fail(10U);
            if (found > 0 && (flags & OS_DRIVER_MANAGER_ENTRY_PRESENT) &&
                (flags & OS_DRIVER_MANAGER_ENTRY_RUNNING) &&
                !(flags & OS_DRIVER_MANAGER_ENTRY_STARTING) &&
                !(flags & OS_DRIVER_MANAGER_ENTRY_STOPPING)) {
                restarted_running = 1;
                print_value("aarch64 driver stop test flags after restart",
                            flags);
                break;
            }
            (void)syscall1(SYS_YIELD, 0);
        }
        if (!restarted_running) fail(11U);

        /* Let the restarted driver reach its endpoint service before the next
         * cycle requests another orderly stop. */
        (void)syscall1(SYS_SLEEP_TICKS, 5U);
        print_text("aarch64 driver stop test: CYCLE complete");
    }

    /* The Windows volume driver, when present, gets a second one-cycle
     * orderly stop/restart check.  It may start after the PL031 cycles, so
     * wait for the manager to report it as running before issuing STOP. */
    int volume_running = 0;
    for (u32 attempt = 0; attempt < TEST_START_LIMIT; ++attempt) {
        u32 index = 0;
        u32 flags = 0;
        int found = find_target_id(TEST_VOLUME_DRIVER_ID, &index, &flags);
        if (found < 0) fail(12U);
        if (found > 0) {
            if ((flags & OS_DRIVER_MANAGER_ENTRY_PRESENT) &&
                (flags & OS_DRIVER_MANAGER_ENTRY_RUNNING) &&
                !(flags & OS_DRIVER_MANAGER_ENTRY_STARTING) &&
                !(flags & OS_DRIVER_MANAGER_ENTRY_STOPPING)) {
                volume_running = 1;
                break;
            }
            if (flags & OS_DRIVER_MANAGER_ENTRY_STOPPING) fail(13U);
        }
        (void)syscall1(SYS_YIELD, 0);
    }
    if (volume_running) {
        print_text("aarch64 driver stop test: volume starting");
        (void)syscall1(SYS_SLEEP_TICKS, 20U);

        ipc_msg_t volume_reply;
        if (driver_control_call(OS_DRIVER_MANAGER_OP_STOP,
                                TEST_VOLUME_DRIVER_ID, 0,
                                &volume_reply) != 0)
            fail(14U);
        if ((int64_t)volume_reply.data[1] != 0) {
            print_value("aarch64 driver stop test volume stop result",
                        volume_reply.data[1]);
            fail(15U);
        }
        print_text("aarch64 driver stop test: volume STOP accepted");

        u32 after_index = 0;
        u32 after_flags = 0;
        int after = find_target_id(TEST_VOLUME_DRIVER_ID,
                                   &after_index, &after_flags);
        if (after != 1) fail(16U);
        if (!(after_flags & OS_DRIVER_MANAGER_ENTRY_STOPPING) &&
            (after_flags & OS_DRIVER_MANAGER_ENTRY_RUNNING))
            fail(17U);

        int restart_accepted = 0;
        for (u32 attempt = 0; attempt < TEST_START_LIMIT; ++attempt) {
            ipc_msg_t start_reply;
            if (driver_control_call(OS_DRIVER_MANAGER_OP_START,
                                    TEST_VOLUME_DRIVER_ID, 0,
                                    &start_reply) != 0)
                fail(18U);
            if ((int64_t)start_reply.data[1] == 0) {
                restart_accepted = 1;
                break;
            }
            (void)syscall1(SYS_YIELD, 0);
        }
        if (!restart_accepted) fail(19U);
        print_text("aarch64 driver stop test: volume RESTART accepted");

        int restarted_running = 0;
        for (u32 attempt = 0; attempt < TEST_POLL_LIMIT; ++attempt) {
            u32 index = 0;
            u32 flags = 0;
            int found = find_target_id(TEST_VOLUME_DRIVER_ID,
                                       &index, &flags);
            if (found < 0) fail(20U);
            if (found > 0 &&
                (flags & OS_DRIVER_MANAGER_ENTRY_PRESENT) &&
                (flags & OS_DRIVER_MANAGER_ENTRY_RUNNING) &&
                !(flags & OS_DRIVER_MANAGER_ENTRY_STARTING) &&
                !(flags & OS_DRIVER_MANAGER_ENTRY_STOPPING)) {
                restarted_running = 1;
                break;
            }
            (void)syscall1(SYS_YIELD, 0);
        }
        if (!restarted_running) fail(21U);
        (void)syscall1(SYS_SLEEP_TICKS, 5U);
        print_text("aarch64 driver stop test: volume CYCLE complete");
        print_text("aarch64 driver stop test: volume PASS");
    } else {
        print_text("aarch64 driver stop test: volume absent");
    }

    print_text("aarch64 driver stop test: PASS");
    (void)syscall1(SYS_THREAD_EXIT_GROUP, 0U);
    for (;;) {
    }
}
