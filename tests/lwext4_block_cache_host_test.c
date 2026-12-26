#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Exercise the same block adapter used by the kernel with a memory device. */
#include "../kernel/src/storage/lwext4_blockdev.c"

static unsigned char storage[1024U * 4096U];
static block_device_t device = {.id = 1, .sector_count = 1024};
static unsigned reads, writes, flushes;
static uint64_t last_first;
static uint32_t last_count;
static bool fail_readahead, fail_write, fail_cache_allocation;

void *kmalloc(size_t size) {
    if (fail_cache_allocation && size == LWEXT4_READ_CACHE_BYTES) return NULL;
    return malloc(size);
}

void kfree(void *pointer) { free(pointer); }

const block_device_t *block_device_get(uint32_t id) {
    return id == device.id ? &device : NULL;
}

int block_device_read(uint32_t id, uint64_t first, uint32_t count, void *out) {
    if (id != device.id || !out || !count || first >= device.sector_count ||
        count > device.sector_count - first) return -1;
    ++reads;
    last_first = first;
    last_count = count;
    if (fail_readahead && count > 1) return -1;
    memcpy(out, storage + first * device.sector_size,
           (size_t)count * device.sector_size);
    return 0;
}

int block_device_write(uint32_t id, uint64_t first, uint32_t count,
                       const void *input) {
    if (id != device.id || !input || !count || first >= device.sector_count ||
        count > device.sector_count - first || fail_write) return -1;
    ++writes;
    memcpy(storage + first * device.sector_size, input,
           (size_t)count * device.sector_size);
    return 0;
}

int block_device_flush(uint32_t id) {
    if (id != device.id) return -1;
    ++flushes;
    return 0;
}

int ext4_block_init(struct ext4_blockdev *bdev) { return bdev ? 0 : -1; }
int ext4_block_fini(struct ext4_blockdev *bdev) { return bdev ? 0 : -1; }

static void test_sector_size(uint32_t sector_size) {
    struct ext4_blockdev bdev;
    unsigned char result[8192], replacement[4096];
    device.sector_size = sector_size;
    reads = writes = flushes = 0;
    fail_readahead = fail_write = fail_cache_allocation = false;
    memset(storage, 0x31, sizeof(storage));
    memset(replacement, 0x73, sizeof(replacement));
    assert(lwext4_blockdev_init(&bdev, 1, 7, 300, false) == 0);
    assert(lwext4_read(&bdev, result, 8, 1) == 0);
    assert(reads == 1 && last_first == 7 &&
           last_count == LWEXT4_READ_CACHE_BYTES / sector_size);
    assert(result[0] == 0x31);
    assert(lwext4_read(&bdev, result, 9, 1) == 0 && reads == 1);
    assert(lwext4_write(&bdev, replacement, 250, 1) == 0);
    assert(lwext4_read(&bdev, result, 9, 1) == 0 && reads == 1);
    assert(lwext4_write(&bdev, replacement, 9, 1) == 0);
    assert(writes == 2 && flushes == 0);
    assert(lwext4_read(&bdev, result, 9, 1) == 0 && reads == 2);
    assert(memcmp(result, replacement, sector_size) == 0);
    fail_write = true;
    assert(lwext4_write(&bdev, replacement, 9, 1) != 0);
    assert(lwext4_read(&bdev, result, 9, 1) == 0 && reads == 3);
    fail_write = false;
    uint32_t window = LWEXT4_READ_CACHE_BYTES / sector_size;
    assert(lwext4_read(&bdev, result, 7 + window - 1, 2) == 0);
    assert(last_first == 7 + window - 1 && last_count == 2);
    assert(lwext4_read(&bdev, result, 306, 1) == 0);
    assert(last_first >= 7 && last_first + last_count == 307);
    fail_readahead = true;
    assert(lwext4_read(&bdev, result, 8, 1) == 0);
    assert(last_first == 8 && last_count == 1);
    assert(lwext4_close(&bdev) == 0 && flushes == 1);
    assert(lwext4_blockdev_fini(&bdev) == 0);

    fail_readahead = false;
    fail_cache_allocation = true;
    assert(lwext4_blockdev_init(&bdev, 1, 7, 300, true) == 0);
    assert(lwext4_read(&bdev, result, 8, 1) == 0 && last_count == 1);
    assert(lwext4_write(&bdev, replacement, 9, 1) != 0);
    assert(lwext4_close(&bdev) == 0 && flushes == 1);
    assert(lwext4_blockdev_fini(&bdev) == 0);
}

int main(void) {
    test_sector_size(512);
    test_sector_size(4096);
    puts("PASS lwext4 read-ahead, invalidation, boundaries, fallback and flush policy");
    return 0;
}
