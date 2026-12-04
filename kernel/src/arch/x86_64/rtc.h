#ifndef KERNEL_X86_64_RTC_H
#define KERNEL_X86_64_RTC_H

#include <stdint.h>

/* Reads and validates the firmware-described CMOS RTC as Unix epoch seconds. */
int x86_64_rtc_read_unix_seconds(uint64_t *seconds);

#endif
