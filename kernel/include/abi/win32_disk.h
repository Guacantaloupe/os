#ifndef KERNEL_ABI_WIN32_DISK_H
#define KERNEL_ABI_WIN32_DISK_H

#include <stdint.h>

/* Kernel32 -> kernel volume-space result for GetDiskFreeSpaceEx. */
typedef struct {
    uint64_t available_bytes;
    uint64_t total_bytes;
    uint64_t total_free_bytes;
} win32_disk_space_info_t;

#endif
