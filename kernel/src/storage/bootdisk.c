#include "bootdisk.h"

#include "../boot.h"
#include "../mm/kmalloc.h"
#include "../string.h"
#include "block.h"

#define BOOTDISK_SECTOR_SIZE 512U
#define BOOTDISK_MAX_BYTES (4ULL * 1024 * 1024)

typedef struct {
    uint8_t *bytes;
    uint64_t size;
} bootdisk_state_t;

static bootdisk_state_t bootdisk_states[BLOCK_DEVICE_MAX];
static uint32_t bootdisk_state_count;

static int bootdisk_read(void *opaque, uint64_t first, uint32_t count,
                         void *buffer) {
    bootdisk_state_t *state = opaque;
    if (!state || !state->bytes || !buffer || !count ||
        first >= state->size / BOOTDISK_SECTOR_SIZE ||
        (uint64_t)count > state->size / BOOTDISK_SECTOR_SIZE - first)
        return -1;
    uint64_t offset = first * BOOTDISK_SECTOR_SIZE;
    uint64_t length = (uint64_t)count * BOOTDISK_SECTOR_SIZE;
    memcpy(buffer, state->bytes + offset, (size_t)length);
    return 0;
}

static int bootdisk_write(void *opaque, uint64_t first, uint32_t count,
                          const void *buffer) {
    bootdisk_state_t *state = opaque;
    if (!state || !state->bytes || !buffer || !count ||
        first >= state->size / BOOTDISK_SECTOR_SIZE ||
        (uint64_t)count > state->size / BOOTDISK_SECTOR_SIZE - first)
        return -1;
    uint64_t offset = first * BOOTDISK_SECTOR_SIZE;
    uint64_t length = (uint64_t)count * BOOTDISK_SECTOR_SIZE;
    memcpy(state->bytes + offset, buffer, (size_t)length);
    return 0;
}

static int bootdisk_flush(void *opaque) {
    bootdisk_state_t *state = opaque;
    return state && state->bytes ? 0 : -1;
}

int bootdisk_register_module(const char *tag, uint32_t device_id) {
    if (!tag || bootdisk_state_count >= BLOCK_DEVICE_MAX) return -1;
    const char *image = 0;
    uint64_t size = 0;
    if (boot_module_find(tag, &image, &size) != 0 || !image ||
        size < BOOTDISK_SECTOR_SIZE || size > BOOTDISK_MAX_BYTES ||
        (size % BOOTDISK_SECTOR_SIZE) != 0)
        return -1;

    uint8_t *copy = kmalloc((size_t)size);
    if (!copy) return -1;
    memcpy(copy, image, (size_t)size);

    bootdisk_state_t *state = &bootdisk_states[bootdisk_state_count];
    state->bytes = copy;
    state->size = size;
    block_device_t device = {
        .id = device_id,
        .context = state,
        .sector_count = size / BOOTDISK_SECTOR_SIZE,
        .sector_size = BOOTDISK_SECTOR_SIZE,
        .read = bootdisk_read,
        .write = bootdisk_write,
        .flush = bootdisk_flush,
    };
    if (block_device_register(&device) != 0) {
        kfree(copy);
        memset(state, 0, sizeof(*state));
        return -1;
    }
    bootdisk_state_count++;
    return 0;
}
