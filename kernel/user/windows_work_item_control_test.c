/* Ring 3 control client for real-driver lifecycle QEMU tests (handle 0 granted
 * by kernel for boot tag user:windows-driver-stop-test). */

#include "../include/abi/syscall.h"
#include "../include/abi/driver_manager_service.h"

#ifndef TEST_DRIVER_ID
#define TEST_DRIVER_ID 65060ULL
#endif
#define TEST_CONTROL_CAP 0U
#define TEST_ENUM_LIMIT 64U
#define TEST_POLL_LIMIT 200000U

typedef unsigned int u32;
typedef unsigned long u64;

static void pstr(const char *s) { (void)syscall1(SYS_DEBUG_LOG, (u64)(uintptr_t)s); }
static void pval(const char *l, u64 v) { (void)syscall2(SYS_DEBUG_U64, (u64)(uintptr_t)l, v); }

static __attribute__((noreturn)) void fail(u64 stage) {
    pstr("windows real driver control test: FAIL");
    pval("windows real driver control test stage", stage);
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

static int ctrl_call(u64 op, u64 a1, u64 a2, ipc_msg_t *reply) {
    ipc_msg_t req;
    clear_msg(&req);
    req.label = OS_DRIVER_MANAGER_REQUEST_LABEL;
    req.data[0] = op; req.data[1] = a1; req.data[2] = a2;
    if ((int64_t)syscall2(SYS_EP_CALL, TEST_CONTROL_CAP, (u64)(uintptr_t)&req) != 0)
        return -1;
    if (req.label != OS_DRIVER_MANAGER_REPLY_LABEL || req.data[0] != op ||
        req.cap_handle >= 0 || req.cap_rights != 0 || req.cap_flags != 0 ||
        req.reserved != 0)
        return -1;
    *reply = req;
    return 0;
}

static int find_target(u32 *flags_out) {
    for (u32 index = 0; index < TEST_ENUM_LIMIT; ++index) {
        ipc_msg_t reply;
        if (ctrl_call(OS_DRIVER_MANAGER_OP_ENUM, index, 0, &reply) != 0) return -1;
        if (!reply.data[1]) return 0;
        if (reply.data[1] != TEST_DRIVER_ID) continue;
        if (reply.data[2] > 0xFFFFFFFFULL) return -1;
        *flags_out = (u32)reply.data[2];
        return 1;
    }
    return -1;
}

static int wait_running(void) {
    for (u32 attempt = 0; attempt < TEST_POLL_LIMIT; ++attempt) {
        u32 flags = 0;
        int found = find_target(&flags);
        if (found < 0) return -1;
        if (found > 0 && (flags & OS_DRIVER_MANAGER_ENTRY_PRESENT) &&
            (flags & OS_DRIVER_MANAGER_ENTRY_RUNNING) &&
            !(flags & OS_DRIVER_MANAGER_ENTRY_STARTING) &&
            !(flags & OS_DRIVER_MANAGER_ENTRY_STOPPING))
            return 1;
        yield_pause(100U);
    }
    return 0;
}

void _start(void) {
    pstr("windows real driver control test: starting");
    if (wait_running() != 1) fail(1U);
    yield_pause(150000U);

    ipc_msg_t reply;
    if (ctrl_call(OS_DRIVER_MANAGER_OP_STOP, TEST_DRIVER_ID, 0, &reply) != 0 ||
        (int64_t)reply.data[1] != 0)
        fail(2U);
    pstr("windows real driver control test: STOP accepted");

    int restarted = 0;
    for (u32 a = 0; a < TEST_POLL_LIMIT; ++a) {
        ipc_msg_t sr;
        if (ctrl_call(OS_DRIVER_MANAGER_OP_START, TEST_DRIVER_ID, 0, &sr) == 0 &&
            (int64_t)sr.data[1] == 0) { restarted = 1; break; }
        yield_pause(100U);
    }
    if (!restarted) fail(3U);
    pstr("windows real driver control test: RESTART accepted");
    if (wait_running() != 1) fail(4U);
    yield_pause(20000U);
    pstr("windows real driver control test: PASS");
    (void)syscall1(SYS_THREAD_EXIT_GROUP, 0U);
    for (;;) {
    }
}
