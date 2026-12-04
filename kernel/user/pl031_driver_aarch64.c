#include "../include/abi/syscall.h"
#include "../include/abi/driver_control.h"

typedef uint64_t u64;
typedef uint32_t u32;

enum {
    IRQ_CAP = 1,
    MMIO_CAP = 2,
    EVENT_ENDPOINT_CAP = 3,
    RTC_MAP = 0x500000,
};

enum {
    RTC_DATA = 0x000 / 4,
    RTC_MATCH = 0x004 / 4,
    RTC_CONTROL = 0x00c / 4,
    RTC_INT_MASK = 0x010 / 4,
    RTC_RAW_INT_STATUS = 0x014 / 4,
    RTC_MASKED_INT_STATUS = 0x018 / 4,
    RTC_INT_CLEAR = 0x01c / 4,
};

static void fail(const char *reason);

static void orderly_stop(volatile u32 *rtc, const ipc_msg_t *event) {
    if (event->sender_group_id != 0 ||
        event->data[0] != OS_DRIVER_CONTROL_ORDERLY_STOP ||
        event->data[1] != 3 || event->data[2] != 0 ||
        event->cap_handle != -1 || event->cap_rights ||
        event->cap_flags || event->reserved)
        fail("pl031: malformed driver control message");

    rtc[RTC_INT_MASK] = 0;
    rtc[RTC_INT_CLEAR] = 1;
    __asm__ volatile("dsb sy" ::: "memory");
    if (syscall1(SYS_IRQ_UNBIND, IRQ_CAP) != 0)
        fail("pl031: IRQ unbind failed during stop");
    if (syscall2(SYS_MMIO_UNMAP, MMIO_CAP, RTC_MAP) != 0)
        fail("pl031: MMIO unmap failed during stop");
    (void)syscall1(SYS_DEBUG_LOG, (u64)"pl031: orderly stop complete");
    (void)syscall1(SYS_THREAD_EXIT, 0);
    for (;;) __asm__ volatile("wfi");
}

static void fail(const char *reason) {
    (void)syscall1(SYS_DEBUG_LOG, (u64)reason);
    (void)syscall1(SYS_THREAD_EXIT, 0);
    for (;;) __asm__ volatile("wfi");
}

void _start(void) {
    if (syscall5(SYS_MMIO_MAP, MMIO_CAP, RTC_MAP, 0, 1,
                 MMIO_MAP_WRITE) != 0)
        fail("pl031: MMIO mapping failed");
    if (syscall2(SYS_IRQ_BIND, IRQ_CAP, EVENT_ENDPOINT_CAP) != 0)
        fail("pl031: IRQ binding failed");

    volatile u32 *rtc = (volatile u32 *)RTC_MAP;
    rtc[RTC_INT_MASK] = 0;
    rtc[RTC_INT_CLEAR] = 1;
    rtc[RTC_CONTROL] = 1;
    rtc[RTC_MATCH] = rtc[RTC_DATA] + 1U;
    rtc[RTC_INT_MASK] = 1;
    __asm__ volatile("dsb sy" ::: "memory");
    (void)syscall1(SYS_DEBUG_LOG, (u64)"pl031: user driver started");

    for (;;) {
        ipc_msg_t event = {0};
        if (syscall2(SYS_EP_RECV, EVENT_ENDPOINT_CAP, (u64)&event) != 0)
            fail("pl031: event receive failed");
        if (event.label == OS_DRIVER_CONTROL_LABEL)
            orderly_stop(rtc, &event);
        if (!(rtc[RTC_RAW_INT_STATUS] & 1U) &&
            !(rtc[RTC_MASKED_INT_STATUS] & 1U))
            fail("pl031: unexpected interrupt");

        rtc[RTC_INT_MASK] = 0;
        rtc[RTC_INT_CLEAR] = 1;
        u32 now = rtc[RTC_DATA];
        (void)syscall2(SYS_DEBUG_U64, (u64)"pl031 RTC seconds", now);
        rtc[RTC_MATCH] = now + 1U;
        rtc[RTC_INT_MASK] = 1;
        __asm__ volatile("dsb sy" ::: "memory");
        if (syscall1(SYS_IRQ_ACK, IRQ_CAP) != 0)
            fail("pl031: IRQ acknowledgement failed");
    }
}
