#include "lwext4_blockdev.h"

#include "block.h"
#include "../mm/kmalloc.h"
#include "../string.h"

#include <ext4_blockdev.h>
#include <stdint.h>

#define LWEXT4_READ_CACHE_BYTES (64U * 1024U)

#ifndef BLOCK_IO_DIAG
#define BLOCK_IO_DIAG 0
#endif
#if BLOCK_IO_DIAG
static uint64_t lwext4_diag_reads;
static uint64_t lwext4_diag_hits;
static uint64_t lwext4_diag_misses;
static uint64_t lwext4_diag_direct_reads;
static uint64_t lwext4_diag_fill_sectors;

int lwext4_blockdev_diag_read_stats(uint64_t *reads, uint64_t *hits,
                                    uint64_t *misses, uint64_t *direct_reads,
                                    uint64_t *fill_sectors) {
    if (!reads || !hits || !misses || !direct_reads || !fill_sectors)
        return -1;
    *reads = lwext4_diag_reads;
    *hits = lwext4_diag_hits;
    *misses = lwext4_diag_misses;
    *direct_reads = lwext4_diag_direct_reads;
    *fill_sectors = lwext4_diag_fill_sectors;
    return 0;
}
#endif

typedef struct {
    struct ext4_blockdev_iface iface;
    uint32_t device_id;
    uint32_t sector_size;
    uint8_t *bounce;
    uint8_t *read_cache;
    uint64_t first_sector;
    uint64_t sector_count;
    uint64_t cache_first;
    uint32_t cache_sectors;
    uint8_t read_only;
} lwext4_blockdev_state_t;

static lwext4_blockdev_state_t *state_from_bdev(struct ext4_blockdev *bdev) {
    if (!bdev || !bdev->bdif || !bdev->bdif->p_user) return 0;
    return (lwext4_blockdev_state_t *)bdev->bdif->p_user;
}

static int lwext4_open(struct ext4_blockdev *bdev) {
    lwext4_blockdev_state_t *state = state_from_bdev(bdev);
    const block_device_t *device = state
        ? block_device_get(state->device_id) : 0;
    return device && device->sector_size == state->sector_size ? 0 : -1;
}

static int lwext4_read(struct ext4_blockdev *bdev, void *buffer,
                       uint64_t first, uint32_t count) {
    lwext4_blockdev_state_t *state = state_from_bdev(bdev);
    if (!state || !buffer || !count) return -1;
#if BLOCK_IO_DIAG
    lwext4_diag_reads++;
#endif
    /* Coalesce small reads within the partition. lwext4 operations on this
     * device are serialized by its filesystem lock. Writes invalidate the
     * cache before reaching the device. */
    uint32_t window = LWEXT4_READ_CACHE_BYTES / state->sector_size;
    if (state->read_cache && window && first >= state->first_sector &&
        first - state->first_sector < state->sector_count &&
        count <= state->sector_count - (first - state->first_sector)) {
        uint64_t relative = first - state->first_sector;
        uint64_t base = relative - relative % window;
        uint64_t offset = relative - base;
        uint64_t available = state->sector_count - base;
        uint32_t sectors = available < window ? (uint32_t)available : window;
        if (count <= sectors - offset) {
            uint64_t cache_first = state->first_sector + base;
#if BLOCK_IO_DIAG
            int diag_cache_hit = state->cache_sectors == sectors &&
                                 state->cache_first == cache_first;
#endif
            if (state->cache_sectors != sectors ||
                state->cache_first != cache_first) {
                state->cache_sectors = 0;
#if BLOCK_IO_DIAG
                lwext4_diag_misses++;
                lwext4_diag_fill_sectors += sectors;
#endif
                if (block_device_read(state->device_id, cache_first, sectors,
                                      state->read_cache) == 0) {
                    state->cache_first = cache_first;
                    state->cache_sectors = sectors;
                }
            }
            if (state->cache_sectors) {
#if BLOCK_IO_DIAG
                if (diag_cache_hit) lwext4_diag_hits++;
#endif
                memcpy(buffer, state->read_cache + offset * state->sector_size,
                       (size_t)count * state->sector_size);
                return 0;
            }
            /* A failed read-ahead may include an unrelated bad sector. */
        }
    }
#if BLOCK_IO_DIAG
    lwext4_diag_direct_reads++;
#endif
    return block_device_read(state->device_id, first, count, buffer) == 0
        ? 0 : -1;
}

static int lwext4_write(struct ext4_blockdev *bdev, const void *buffer,
                        uint64_t first, uint32_t count) {
    lwext4_blockdev_state_t *state = state_from_bdev(bdev);
    if (!state || state->read_only || !buffer || !count) return -1;
    if (state->cache_sectors &&
        ((first <= state->cache_first && state->cache_first - first < count) ||
         (first > state->cache_first && first - state->cache_first < state->cache_sectors)))
        state->cache_sectors = 0;
    if (block_device_write(state->device_id, first, count, buffer) != 0)
        return -1;
    /* Durability is provided by file close/sync and the block-device close
     * path. Flushing after every block write serializes the whole write on
     * each 4 KiB block and makes first-run fake-DLL installs unusable. */
    return 0;
}

static int lwext4_close(struct ext4_blockdev *bdev) {
    lwext4_blockdev_state_t *state = state_from_bdev(bdev);
    if (!state) return -1;
    if (state->read_only) return 0;
    return block_device_flush(state->device_id) == 0 ? 0 : -1;
}

int lwext4_blockdev_init(struct ext4_blockdev *bdev, uint32_t device_id,
                         uint64_t first_sector, uint64_t sector_count,
                         bool read_only) {
    if (!bdev || !sector_count) return -1;
    const block_device_t *device = block_device_get(device_id);
    if (!device || first_sector >= device->sector_count ||
        sector_count > device->sector_count - first_sector ||
        sector_count > UINT64_MAX / device->sector_size ||
        first_sector > UINT64_MAX / device->sector_size)
        return -1;

    lwext4_blockdev_state_t *state = kmalloc(sizeof(*state));
    if (!state) return -1;
    memset(state, 0, sizeof(*state));
    state->device_id = device_id;
    state->sector_size = device->sector_size;
    state->first_sector = first_sector;
    state->sector_count = sector_count;
    state->read_only = read_only;
    state->bounce = kmalloc(device->sector_size);
    if (!state->bounce) {
        kfree(state);
        return -1;
    }
    /* Read-ahead is optional when the kernel heap is under pressure. */
    state->read_cache = kmalloc(LWEXT4_READ_CACHE_BYTES);

    state->iface.open = lwext4_open;
    state->iface.bread = lwext4_read;
    state->iface.bwrite = lwext4_write;
    state->iface.close = lwext4_close;
    state->iface.ph_bsize = device->sector_size;
    state->iface.ph_bcnt = device->sector_count;
    state->iface.ph_bbuf = state->bounce;
    state->iface.p_user = state;

    memset(bdev, 0, sizeof(*bdev));
    bdev->bdif = &state->iface;
    bdev->part_offset = first_sector * device->sector_size;
    bdev->part_size = sector_count * device->sector_size;
    if (ext4_block_init(bdev) != 0) {
        kfree(state->read_cache);
        kfree(state->bounce);
        kfree(state);
        memset(bdev, 0, sizeof(*bdev));
        return -1;
    }
    return 0;
}

int lwext4_blockdev_fini(struct ext4_blockdev *bdev) {
    lwext4_blockdev_state_t *state = state_from_bdev(bdev);
    if (!state) return -1;
    int result = ext4_block_fini(bdev);
    if (result != 0) return result;
    kfree(state->read_cache);
    kfree(state->bounce);
    kfree(state);
    memset(bdev, 0, sizeof(*bdev));
    return 0;
}
