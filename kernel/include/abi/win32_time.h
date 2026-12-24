#ifndef KERNEL_ABI_WIN32_TIME_H
#define KERNEL_ABI_WIN32_TIME_H

#include <stdint.h>

/* Win32 SYSTEMTIME layout (16 bytes on AMD64). */
typedef struct {
    uint16_t wYear;
    uint16_t wMonth;
    uint16_t wDayOfWeek;
    uint16_t wDay;
    uint16_t wHour;
    uint16_t wMinute;
    uint16_t wSecond;
    uint16_t wMilliseconds;
} win32_system_time_t;

/* Win32 FILETIME layout: 100 ns ticks since 1601-01-01 UTC. */
typedef struct {
    uint32_t dwLowDateTime;
    uint32_t dwHighDateTime;
} win32_file_time_t;

/* Win32 TIME_ZONE_INFORMATION layout (172 bytes on AMD64). */
typedef struct {
    int32_t Bias;
    uint16_t StandardName[32];
    win32_system_time_t StandardDate;
    int32_t StandardBias;
    uint16_t DaylightName[32];
    win32_system_time_t DaylightDate;
    int32_t DaylightBias;
} win32_time_zone_information_t;

#define WIN32_TIME_ZONE_ID_UNKNOWN 0U
#define WIN32_TIME_ZONE_ID_INVALID 0xFFFFFFFFU

#endif
