/* Userspace supervisor decides whether to restart a failed driver. The
 * kernel manager limits it to registered boot manifests and rate-limits
 * retries while keeping the IRQ line quarantined. */

#include "../include/abi/syscall.h"

typedef unsigned long u64;

#define IRQ_MSG_TIMEOUT (~0ULL - 1ULL)
#define IRQ_MSG_DRIVER_EXIT (~0ULL - 2ULL)
#define IRQ_MSG_STORM (~0ULL - 3ULL)
#define IRQ_MSG_DMA_FAULT (~0ULL - 4ULL)
#define IRQ_MSG_START_TIMEOUT (~0ULL - 5ULL)
#define IOMMU_FAULT_OVERFLOW_REASON 0xFFFFFFFFULL
#if defined(__aarch64__)
#define IRQ_LINE_COUNT 1020
#else
#define IRQ_LINE_COUNT 24
#endif
#define RESTART_STABLE_TICKS 6000ULL
#define RESTART_MAX_DELAY_TICKS 3000ULL

static unsigned char restart_failures[IRQ_LINE_COUNT];
static u64 last_failure_tick[IRQ_LINE_COUNT];

static void restart_backoff(u64 line) {
    u64 now = syscall2(SYS_CLOCK_TICKS, 0, 0);
    if (restart_failures[line] && now >= last_failure_tick[line] &&
        now - last_failure_tick[line] >= RESTART_STABLE_TICKS) {
        restart_failures[line] = 0;
    }
    if (restart_failures[line]) {
        u64 delay = restart_failures[line] >= 6
                        ? RESTART_MAX_DELAY_TICKS
                        : 100ULL << (restart_failures[line] - 1);
        u64 deadline = now + delay;
        while (syscall2(SYS_CLOCK_TICKS, 0, 0) < deadline)
            syscall2(SYS_YIELD, 0, 0);
    }
    last_failure_tick[line] = syscall2(SYS_CLOCK_TICKS, 0, 0);
    if (restart_failures[line] < 6) restart_failures[line]++;
}

void _start(void) {
    for (;;) {
        ipc_msg_t msg = {0};
        if ((long)syscall2(SYS_EP_RECV, 0, (u64)&msg) != 0) {
            syscall2(SYS_YIELD, 0, 0);
            continue;
        }
        if (msg.label == IRQ_MSG_DMA_FAULT) {
            if (msg.data[2] == IOMMU_FAULT_OVERFLOW_REASON) {
                syscall2(SYS_DEBUG_U64, (u64)"VT-d fault log overflow; all PCI DMA disabled",
                         msg.data[2]);
                continue;
            }
            syscall2(SYS_DEBUG_U64, (u64)"VT-d quarantined requester",
                     msg.data[0]);
            syscall2(SYS_DEBUG_U64, (u64)"blocked DMA address",
                     msg.data[1]);
            syscall2(SYS_DEBUG_U64, (u64)"VT-d fault reason", msg.data[2]);
            continue;
        }
        if (msg.label == IRQ_MSG_TIMEOUT ||
            msg.label == IRQ_MSG_START_TIMEOUT ||
            msg.label == IRQ_MSG_DRIVER_EXIT || msg.label == IRQ_MSG_STORM) {
            syscall2(SYS_DEBUG_U64,
                     (u64)(msg.label == IRQ_MSG_TIMEOUT
                               ? "driver IRQ deadline exceeded, line"
                               : msg.label == IRQ_MSG_START_TIMEOUT
                                     ? "driver startup IRQ bind deadline exceeded, line"
                               : msg.label == IRQ_MSG_STORM
                                     ? "driver IRQ storm quarantined, line"
                                     : "driver exited; IRQ isolated, line"),
                     msg.data[0]);
            syscall2(SYS_DEBUG_U64, (u64)"driver thread id", msg.data[1]);
            if (msg.label == IRQ_MSG_TIMEOUT) {
                syscall2(SYS_DEBUG_U64, (u64)"unacknowledged ticks",
                         msg.data[2]);
            } else if (msg.label == IRQ_MSG_START_TIMEOUT) {
                syscall2(SYS_DEBUG_U64, (u64)"IRQ bind startup deadline ticks",
                         msg.data[2]);
            } else if (msg.label == IRQ_MSG_STORM) {
                syscall2(SYS_DEBUG_U64, (u64)"IRQ events in one tick",
                         msg.data[2]);
            }
            if (msg.data[0] < IRQ_LINE_COUNT) {
                restart_backoff(msg.data[0]);
                u64 rc = syscall2(SYS_DRIVER_RESTART_IRQ, 1, msg.data[0]);
                syscall2(SYS_DEBUG_U64, (u64)"driver restart result", rc);
            }
        }
    }
}
