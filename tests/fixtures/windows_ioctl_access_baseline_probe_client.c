/* Baseline fault-reproduction probe client (used ONLY for evidence capture on
 * the known-broken 0xC000 Access-mask build 58c76e5d, never in normal gates).
 * Verifies in OS that BOTH failure modes occur on those broken masks:
 *   1. A valid METHOD_BUFFERED + FILE_READ_ACCESS IOCTL is rejected with
 *      STATUS_INVALID_PARAMETER (0xC000000D) by the wrong Access-bit mask.
 *   2. Non-buffered IOCTLs (METHOD_IN_DIRECT/OUT_DIRECT/NEITHER) with
 *      Access=FILE_ANY_ACCESS(0) pass the wrong mask and enter the guest
 *      callback (guest non-buffered safety guard returns 0xC0000010 and bumps
 *      UnexpectedMethodCount from N to N+3). */

#include "../include/abi/syscall.h"
#include "../include/abi/windows_driver_io.h"

#define TEST_ENDPOINT_CAP 0U
#define TEST_MEM_BROKER_CAP 1U
#define TEST_BUFFER_VIRT 0x32000000ULL
#define ACC_CODE(dt, fn, m, a) (((u32)(dt) << 16U) | ((u32)(a) << 14U) | ((u32)(fn) << 2U) | (u32)(m))

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long u64;

static void pstr(const char *s) { (void)syscall1(SYS_DEBUG_LOG, (u64)(uintptr_t)s); }
static void pval(const char *l, u64 v) { (void)syscall2(SYS_DEBUG_U64, (u64)(uintptr_t)l, v); }

static void clear_msg(ipc_msg_t *m) {
    m->label = 0; m->data[0] = 0; m->data[1] = 0; m->data[2] = 0;
    m->cap_handle = -1; m->cap_rights = 0; m->cap_flags = 0;
    m->reserved = 0; m->sender_group_id = 0;
}

static int ioctl_call(u32 token, u32 code, u32 ib, u32 ob, int mem, int32_t *d, int32_t *io, u64 *inf) {
    ipc_msg_t m;
    clear_msg(&m);
    m.label = OS_WINDOWS_DRIVER_IO_LABEL;
    m.data[0] = os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL, token);
    m.data[1] = code;
    m.data[2] = os_windows_driver_io_pack_lengths(ib, ob);
    m.cap_handle = (int32_t)mem;
    m.cap_rights = CAP_READ | CAP_WRITE;
    m.cap_flags = IPC_CAP_PRESENT;
    if ((int64_t)syscall2(SYS_EP_CALL, TEST_ENDPOINT_CAP, (u64)(uintptr_t)&m) != 0)
        return -1;
    *d = os_windows_driver_io_dispatch_status(m.data[1]);
    *io = os_windows_driver_io_status(m.data[1]);
    *inf = m.data[2];
    return 0;
}

static u32 r32(volatile const u8 *p) {
    return (u32)p[0] | ((u32)p[1] << 8U) | ((u32)p[2] << 16U) | ((u32)p[3] << 24U);
}

static u32 read_stats_word(u32 token, int mem, volatile u8 *buf, u32 offset) {
    for (u32 i = 0; i < 32U; ++i) buf[i] = 0;
    int32_t d = 0, io = 0; u64 inf = 0;
    if (ioctl_call(token, ACC_CODE(0x22, 0xB00, 0, 0), 0U, 32U, mem, &d, &io, &inf) != 0 || d != 0 || io != 0)
        (void)syscall1(SYS_THREAD_EXIT_GROUP, 9U);
    return r32(buf + offset);
}

void _start(void) {
    pstr("windows IOCTL access baseline probe: starting");
    ipc_msg_t m;
    clear_msg(&m);
    m.label = OS_WINDOWS_DRIVER_IO_LABEL;
    m.data[0] = os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_OPEN, 0U);
    if ((int64_t)syscall2(SYS_EP_CALL, TEST_ENDPOINT_CAP, (u64)(uintptr_t)&m) != 0) goto abort_probe;
    u32 token = os_windows_driver_io_request_value(m.data[0]);
    if (!token) goto abort_probe;

    int64_t mem = (int64_t)syscall2(SYS_MEMOBJ_CREATE, TEST_MEM_BROKER_CAP, 1U);
    if (mem < 0 || syscall3(SYS_MEMOBJ_MAP, (u64)mem, TEST_BUFFER_VIRT, MEMOBJ_MAP_WRITE) != 0U) goto abort_probe;
    volatile u8 *buf = (volatile u8 *)(uintptr_t)TEST_BUFFER_VIRT;
    int32_t d = 0, io = 0; u64 inf = 0;

    /* Mode 1: valid buffered read-access IOCTL rejected by wrong Access mask. */
    for (u32 i = 0; i < 32U; ++i) buf[i] = (u8)(0x10 + i);
    int rc1 = ioctl_call(token, ACC_CODE(0x22, 0xB01, 0, 1), 8U, 32U, (int)mem, &d, &io, &inf);
    pval("baseline probe positive buffered read access status", (u32)io);
    int mode1 = (rc1 == 0 && (u32)io == 0xC000000DU);

    /* Mode 2: non-buffered methods with Access=0 pass runner/shim and enter guest. */
    u32 unexp_before = read_stats_word(token, (int)mem, buf, 12U);
    u32 nonbuf_status[3] = {0, 0, 0};
    u32 codes[3] = {ACC_CODE(0x22, 0xB01, 1, 0), ACC_CODE(0x22, 0xB01, 2, 0), ACC_CODE(0x22, 0xB01, 3, 0)};
    for (int k = 0; k < 3; ++k) {
        ioctl_call(token, codes[k], 16U, 16U, (int)mem, &d, &io, &inf);
        nonbuf_status[k] = (u32)io;
    }
    u32 unexp_after = read_stats_word(token, (int)mem, buf, 12U);
    pval("baseline probe guest unexpected method count before", unexp_before);
    pval("baseline probe guest unexpected method count after", unexp_after);
    pval("baseline probe non-buffered guest reply status 0", nonbuf_status[0]);
    pval("baseline probe non-buffered guest reply status 1", nonbuf_status[1]);
    pval("baseline probe non-buffered guest reply status 2", nonbuf_status[2]);

    int mode2 = (nonbuf_status[0] == 0xC0000010U && nonbuf_status[1] == 0xC0000010U &&
                 nonbuf_status[2] == 0xC0000010U && unexp_after == unexp_before + 3U);

    if (mode1) pstr("baseline probe: positive FILE_READ_ACCESS buffered rejected confirmed");
    if (mode2) pstr("baseline probe: non-buffered Access=0 dispatched into guest confirmed");
    if (mode1 && mode2) pstr("baseline probe: BOTH broken mask failure modes reproduced");
    (void)syscall1(SYS_THREAD_EXIT_GROUP, (mode1 && mode2) ? 0U : 1U);
    for (;;) {
    }

abort_probe:
    pstr("baseline probe setup abort");
    (void)syscall1(SYS_THREAD_EXIT_GROUP, 2U);
    for (;;) {
    }
}
