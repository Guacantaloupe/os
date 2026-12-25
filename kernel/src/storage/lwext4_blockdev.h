#ifndef KERNEL_STORAGE_LWEXT4_BLOCKDEV_H
#define KERNEL_STORAGE_LWEXT4_BLOCKDEV_H

#include <stdbool.h>
#include <stdint.h>

#ifndef BLOCK_IO_DIAG
#define BLOCK_IO_DIAG 0
#endif

struct ext4_blockdev;

/* Bind one partition (in kernel block sectors) to lwext4. The caller owns the
 * ext4_blockdev and must serialize all lwext4 operations until fini succeeds. */
int lwext4_blockdev_init(struct ext4_blockdev *bdev, uint32_t device_id,
                         uint64_t first_sector, uint64_t sector_count,
                         bool read_only);
int lwext4_blockdev_fini(struct ext4_blockdev *bdev);

#if BLOCK_IO_DIAG
int lwext4_blockdev_diag_read_stats(uint64_t *reads, uint64_t *hits,
                                    uint64_t *misses, uint64_t *direct_reads,
                                    uint64_t *fill_sectors);
#endif

#endif
