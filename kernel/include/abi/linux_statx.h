#ifndef KERNEL_ABI_LINUX_STATX_H
#define KERNEL_ABI_LINUX_STATX_H

#include <stddef.h>
#include <stdint.h>

/* Linux uses the same statx structure layout on x86-64 and AArch64. */
typedef struct {
    int64_t tv_sec;
    uint32_t tv_nsec;
    uint32_t padding;
} linux_statx_timestamp_t;

typedef struct {
    uint32_t mask;
    uint32_t blksize;
    uint64_t attributes;
    uint32_t nlink;
    uint32_t uid;
    uint32_t gid;
    uint16_t mode;
    uint16_t padding;
    uint64_t inode;
    uint64_t size;
    uint64_t blocks;
    uint64_t attributes_mask;
    linux_statx_timestamp_t atime;
    linux_statx_timestamp_t btime;
    linux_statx_timestamp_t ctime;
    linux_statx_timestamp_t mtime;
    uint32_t rdev_major;
    uint32_t rdev_minor;
    uint32_t dev_major;
    uint32_t dev_minor;
    uint64_t mount_id;
    uint32_t dio_mem_align;
    uint32_t dio_offset_align;
    uint64_t reserved[12];
} linux_statx_t;

_Static_assert(sizeof(linux_statx_t) == 256,
               "Linux statx layout must be 256 bytes");
_Static_assert(offsetof(linux_statx_t, inode) == 32 &&
                   offsetof(linux_statx_t, atime) == 64 &&
                   offsetof(linux_statx_t, rdev_major) == 128 &&
                   offsetof(linux_statx_t, mount_id) == 144 &&
                   offsetof(linux_statx_t, reserved) == 160,
               "Linux statx field offsets must match the ABI");

#endif
