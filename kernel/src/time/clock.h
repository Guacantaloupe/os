#ifndef KERNEL_TIME_CLOCK_H
#define KERNEL_TIME_CLOCK_H

#include <stdint.h>

#include <abi/syscall.h>

#define KERNEL_REALTIME_TICK_HZ KERNEL_CLOCK_TICK_HZ

/* Initialize once during boot from a validated hardware RTC. */
void kernel_clock_init_realtime(uint64_t epoch_seconds,
                                uint64_t monotonic_ticks);
/* Returns 0 with UTC-like epoch time, or -1 if the source is unavailable. */
int kernel_clock_get_realtime(uint64_t monotonic_ticks,
                              kernel_timespec64_t *value);

#endif
