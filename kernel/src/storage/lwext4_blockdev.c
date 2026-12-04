#include "lwext4_blockdev.h"

#include "block.h"
#include "../mm/kmalloc.h"
#include "../string.h"

#include <ext4_blockdev.h>
#include <stdint.h>

typedef struct {
    struct ext4_blockdev_iface iface;
    uint32_t device_id;
    uint32_t sector_size;
    uint8_t *bounce;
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
    if (!state || state->read_only || !buffer || !count) return -1;
    return block_device_read(state->device_id, first, count, buffer) == 0
        ? 0 : -1;
}

static int lwext4_write(struct ext4_blockdev *bdev, const void *buffer,
                        uint64_t first, uint32_t count) {
    lwext4_blockdev_state_t *state = state_from_bdev(bdev);
    if (!state || !buffer || !count) return -1;
    if (block_device_write(state->device_id, first, count, buffer) != 0)
        return -1;
    return block_device_flush(state->device_id) == 0 ? 0 : -1;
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
    state->read_only = read_only;
    state->bounce = kmalloc(device->sector_size);
    if (!state->bounce) {
        kfree(state);
        return -1;
    }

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
    kfree(state->bounce);
    kfree(state);
    memset(bdev, 0, sizeof(*bdev));
    return 0;
}
