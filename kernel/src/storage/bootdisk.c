#include "bootdisk.h"

#include "../boot.h"
#include "../kprintf.h"
#include "../mm/pmm.h"
#include "../string.h"
#include "block.h"

#define BOOTDISK_SECTOR_SIZE 512U
/* The KDE /ext home volume carries Qt/KConfig/KSycoca caches, so it is larger
 * than the legacy 2 MiB FAT/ext demo volumes. Back it with contiguous PMM
 * frames instead of the bounded kernel heap. */
#define BOOTDISK_MAX_BYTES (64ULL * 1024 * 1024)

typedef struct {
    uint8_t *bytes;
    uint64_t size;
    uint64_t phys;
    uint64_t pages;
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
    int found = boot_module_find(tag, &image, &size);
    if (found != 0 || !image || size < BOOTDISK_SECTOR_SIZE ||
        size > BOOTDISK_MAX_BYTES || (size % BOOTDISK_SECTOR_SIZE) != 0) {
        kprintf("bootdisk: module %s rejected (find=%d size=%lu max=%lu)\n",
                tag, found, size, BOOTDISK_MAX_BYTES);
        return -1;
    }

    uint64_t pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;
    uint64_t phys = pmm_alloc_frames(pages);
    if (!phys) {
        kprintf("bootdisk: module %s PMM allocation failed (size=%lu pages=%lu)\n",
                tag, size, pages);
        return -1;
    }
    uint8_t *copy = (uint8_t *)pmm_phys_to_virt(phys);
    if (!copy) {
        pmm_free_frames(phys, pages);
        return -1;
    }
    memcpy(copy, image, (size_t)size);

    bootdisk_state_t *state = &bootdisk_states[bootdisk_state_count];
    state->bytes = copy;
    state->size = size;
    state->phys = phys;
    state->pages = pages;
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
        kprintf("bootdisk: module %s block registration failed\n", tag);
        pmm_free_frames(phys, pages);
        memset(state, 0, sizeof(*state));
        return -1;
    }
    kprintf("bootdisk: module %s registered (size=%lu phys=%lx)\n",
            tag, size, phys);
    bootdisk_state_count++;
    return 0;
}
