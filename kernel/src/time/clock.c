#include "clock.h"

#include <limits.h>

static uint64_t realtime_epoch_seconds;
static uint64_t realtime_base_ticks;
static int realtime_available;

void kernel_clock_init_realtime(uint64_t epoch_seconds,
                                uint64_t monotonic_ticks) {
    if (realtime_available || epoch_seconds > (uint64_t)INT64_MAX) return;
    realtime_epoch_seconds = epoch_seconds;
    realtime_base_ticks = monotonic_ticks;
    __asm__ volatile("" ::: "memory");
    realtime_available = 1;
}

int kernel_clock_get_realtime(uint64_t monotonic_ticks,
                              kernel_timespec64_t *value) {
    if (!value || !realtime_available || monotonic_ticks < realtime_base_ticks)
        return -1;

    uint64_t elapsed_ticks = monotonic_ticks - realtime_base_ticks;
    uint64_t elapsed_seconds = elapsed_ticks / KERNEL_CLOCK_TICK_HZ;
    if (elapsed_seconds > (uint64_t)INT64_MAX - realtime_epoch_seconds)
        return -1;

    value->tv_sec = (int64_t)(realtime_epoch_seconds + elapsed_seconds);
    value->tv_nsec = (int64_t)((elapsed_ticks % KERNEL_CLOCK_TICK_HZ) *
                               (1000000000ULL / KERNEL_CLOCK_TICK_HZ));
    return 0;
}
