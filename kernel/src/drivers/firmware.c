#include "firmware.h"

#include "../boot.h"
#include "../obj/cap.h"
#include "../obj/memobj.h"
#include "../mm/pmm.h"
#include "../rng.h"
#include "../string.h"
#include "../sync.h"

#define DRIVER_FIRMWARE_TAG_MAX 128U
#define DRIVER_FIRMWARE_TAG_PREFIX "firmware:"
#define DRIVER_FIRMWARE_TAG_SIZE 83U
#define DRIVER_FIRMWARE_CACHE_MAX 64U
#define DRIVER_MODULE_TAG_PREFIX "driver-module:"
#define DRIVER_MODULE_TAG_SIZE 87U

typedef struct {
    uint64_t size;
    const char *blob;
    uint8_t sha256[32];
    uint32_t id;
} firmware_cache_entry_t;

static firmware_cache_entry_t firmware_cache[DRIVER_FIRMWARE_CACHE_MAX];
static uint32_t firmware_cache_count;
static spinlock_t firmware_cache_lock = SPINLOCK_INIT;

static int firmware_hex_value(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    return -1;
}

static int firmware_tag_has_prefix(const char *tag) {
    static const char prefix[] = DRIVER_FIRMWARE_TAG_PREFIX;
    for (uint32_t i = 0; i < sizeof(prefix) - 1U; ++i) {
        if (!tag[i] || tag[i] != prefix[i]) return 0;
    }
    return 1;
}

static int firmware_tag_parse(const char *tag, uint32_t *id_out,
                              uint8_t digest_out[32]) {
    if (!tag || !id_out || !digest_out || !firmware_tag_has_prefix(tag))
        return -1;
    uint32_t tag_length = 0;
    while (tag_length < DRIVER_FIRMWARE_TAG_MAX && tag[tag_length])
        ++tag_length;
    if (tag_length != DRIVER_FIRMWARE_TAG_SIZE - 1U || tag[17] != ':')
        return -1;

    uint32_t id = 0;
    for (uint32_t i = 0; i < 8U; ++i) {
        int nibble = firmware_hex_value(tag[9U + i]);
        if (nibble < 0) return -1;
        id = (id << 4U) | (uint32_t)nibble;
    }
    for (uint32_t i = 0; i < 32U; ++i) {
        int high = firmware_hex_value(tag[18U + i * 2U]);
        int low = firmware_hex_value(tag[19U + i * 2U]);
        if (high < 0 || low < 0) return -1;
        digest_out[i] = (uint8_t)((high << 4U) | low);
    }
    *id_out = id;
    return 0;
}

static int driver_module_tag_parse(const char *tag, uint32_t *id_out,
                                   uint8_t digest_out[32]) {
    static const char prefix[] = DRIVER_MODULE_TAG_PREFIX;
    if (!tag || !id_out || !digest_out) return -1;
    for (uint32_t i = 0; i < sizeof(prefix) - 1U; ++i)
        if (!tag[i] || tag[i] != prefix[i]) return -1;
    uint32_t length = 0;
    while (length < DRIVER_FIRMWARE_TAG_MAX && tag[length]) ++length;
    if (length != DRIVER_MODULE_TAG_SIZE || tag[22] != ':') return -1;
    uint32_t id = 0;
    for (uint32_t i = 0; i < 8U; ++i) {
        int nibble = firmware_hex_value(tag[14U + i]);
        if (nibble < 0) return -1;
        id = (id << 4U) | (uint32_t)nibble;
    }
    for (uint32_t i = 0; i < 32U; ++i) {
        int high = firmware_hex_value(tag[23U + i * 2U]);
        int low = firmware_hex_value(tag[24U + i * 2U]);
        if (high < 0 || low < 0) return -1;
        digest_out[i] = (uint8_t)((high << 4U) | low);
    }
    *id_out = id;
    return 0;
}

static int driver_module_image_find(uint64_t module_id,
                                    uint64_t expected_size,
                                    const char **image_out) {
    if (!module_id || module_id > UINT32_MAX || !expected_size ||
        expected_size > DRIVER_MODULE_IMAGE_MAX_BYTES || !image_out)
        return -1;
    uint64_t module_count = 0;
    if (boot_module_list_count(&module_count) != 0) return -1;
    const char *found_image = 0;
    uint32_t found_count = 0;
    uint8_t expected_digest[32];
    for (uint64_t i = 0; i < module_count; ++i) {
        char tag[DRIVER_FIRMWARE_TAG_MAX];
        const char *image = 0;
        uint64_t image_size = 0;
        if (boot_module_get_info(i, tag, sizeof(tag), &image,
                                 &image_size) != 0) continue;
        static const char prefix[] = DRIVER_MODULE_TAG_PREFIX;
        uint32_t prefix_index = 0;
        while (prefix_index < sizeof(prefix) - 1U && tag[prefix_index] &&
               tag[prefix_index] == prefix[prefix_index])
            ++prefix_index;
        if (prefix_index != sizeof(prefix) - 1U) continue;
        uint32_t tag_id = 0;
        uint8_t tag_digest[32];
        if (driver_module_tag_parse(tag, &tag_id, tag_digest) != 0)
            return -1;
        if (tag_id != (uint32_t)module_id) continue;
        if (++found_count != 1U || image_size != expected_size || !image ||
            (uintptr_t)image > UINTPTR_MAX - image_size)
            return -1;
        if (kernel_sha256_digest(image, (size_t)image_size,
                                 expected_digest) != 0 ||
            memcmp(expected_digest, tag_digest, sizeof(expected_digest)) != 0)
            return -1;
        found_image = image;
    }
    if (found_count != 1U || !found_image) return -1;
    *image_out = found_image;
    return 0;
}

/* Boot modules are immutable for the lifetime of the kernel. Cache successful
 * checks so that multiple manifests or restarts do not repeatedly hash a GPU
 * firmware image up to 64 MiB. Returns 0 for a hit, 1 for a miss, -1 when a
 * previously verified ID is requested with a conflicting length. */
static int firmware_cache_lookup(uint32_t id, uint64_t size,
                                 const char **blob_out,
                                 uint8_t digest_out[32]) {
    if (!blob_out || !digest_out) return -1;
    uint64_t flags = spin_lock_irqsave(&firmware_cache_lock);
    for (uint32_t i = 0; i < firmware_cache_count; ++i) {
        const firmware_cache_entry_t *entry = &firmware_cache[i];
        if (entry->id != id) continue;
        int result = entry->size == size ? 0 : -1;
        if (result == 0) {
            *blob_out = entry->blob;
            memcpy(digest_out, entry->sha256, sizeof(entry->sha256));
        }
        spin_unlock_irqrestore(&firmware_cache_lock, flags);
        return result;
    }
    spin_unlock_irqrestore(&firmware_cache_lock, flags);
    return 1;
}

static void firmware_cache_insert(uint32_t id, uint64_t size,
                                  const char *blob,
                                  const uint8_t digest[32]) {
    if (!digest) return;
    uint64_t flags = spin_lock_irqsave(&firmware_cache_lock);
    for (uint32_t i = 0; i < firmware_cache_count; ++i) {
        if (firmware_cache[i].id == id) {
            spin_unlock_irqrestore(&firmware_cache_lock, flags);
            return;
        }
    }
    if (firmware_cache_count < DRIVER_FIRMWARE_CACHE_MAX) {
        firmware_cache[firmware_cache_count++] = (firmware_cache_entry_t){
            .size = size,
            .blob = blob,
            .sha256 = {0},
            .id = id,
        };
        memcpy(firmware_cache[firmware_cache_count - 1U].sha256, digest, 32U);
    }
    spin_unlock_irqrestore(&firmware_cache_lock, flags);
}

static int firmware_blob_find(uint64_t firmware_id,
                              uint64_t expected_size,
                              const char **blob_out,
                              uint8_t digest_out[32]) {
    if (firmware_id > UINT32_MAX || expected_size == 0 ||
        expected_size > DRIVER_FIRMWARE_MAX_BYTES || !blob_out || !digest_out)
        return -1;
    int cache_rc = firmware_cache_lookup((uint32_t)firmware_id,
                                         expected_size, blob_out, digest_out);
    if (cache_rc <= 0) return cache_rc;

    uint64_t module_count = 0;
    if (boot_module_list_count(&module_count) != 0) return -1;
    const char *found_blob = 0;
    uint8_t found_digest[32] = {0};
    uint32_t found_count = 0;
    uint8_t expected_digest[32];
    for (uint64_t i = 0; i < module_count; ++i) {
        char tag[DRIVER_FIRMWARE_TAG_MAX];
        const char *blob = 0;
        uint64_t blob_size = 0;
        if (boot_module_get_info(i, tag, sizeof(tag), &blob,
                                 &blob_size) != 0) continue;
        if (!firmware_tag_has_prefix(tag)) continue;

        uint32_t tag_id;
        uint8_t tag_digest[32];
        if (firmware_tag_parse(tag, &tag_id, tag_digest) != 0) return -1;
        if (tag_id != (uint32_t)firmware_id) continue;
        if (++found_count != 1U || blob_size != expected_size || !blob ||
            (uintptr_t)blob > UINTPTR_MAX - blob_size)
            return -1;
        if (kernel_sha256_digest(blob, (size_t)blob_size,
                                 expected_digest) != 0 ||
            memcmp(expected_digest, tag_digest, sizeof(expected_digest)) != 0)
            return -1;
        found_blob = blob;
        memcpy(found_digest, tag_digest, sizeof(found_digest));
    }
    if (found_count != 1U || !found_blob) return -1;
    firmware_cache_insert((uint32_t)firmware_id, expected_size, found_blob,
                          found_digest);
    *blob_out = found_blob;
    memcpy(digest_out, found_digest, sizeof(found_digest));
    return 0;
}

int driver_firmware_blob_validate(uint64_t firmware_id,
                                  uint64_t expected_size) {
    const char *blob = 0;
    uint8_t digest[32];
    return firmware_blob_find(firmware_id, expected_size, &blob, digest);
}

int driver_firmware_blob_install(struct thread *driver,
                                 uint64_t firmware_id,
                                 uint64_t expected_size) {
    if (!driver) return -1;
    const char *blob = 0;
    uint8_t digest[32];
    if (firmware_id > UINT32_MAX ||
        firmware_blob_find(firmware_id, expected_size, &blob, digest) != 0)
        return -1;

    uint64_t pages = (expected_size + PAGE_SIZE - 1U) / PAGE_SIZE;
    memobj_t *object = memobj_create_data_only(pages);
    if (!object) return -1;
    void *destination = (void *)pmm_phys_to_virt(object->phys);
    if (!destination) {
        memobj_release(object);
        return -1;
    }
    memcpy(destination, blob, (size_t)expected_size);
    uint8_t copied_digest[32];
    if (kernel_sha256_digest(destination, (size_t)expected_size,
                             copied_digest) != 0 ||
        memcmp(copied_digest, digest, sizeof(copied_digest)) != 0) {
        memobj_release(object);
        return -1;
    }
    object->firmware_id = (uint32_t)firmware_id;
    object->firmware_size_bytes = expected_size;
    memcpy(object->firmware_sha256, digest, sizeof(object->firmware_sha256));
    object->firmware_metadata_valid = 1U;
    int handle = cap_install(driver, OBJ_MEMOBJ, object, CAP_READ);
    memobj_release(object);
    return handle;
}

int driver_module_image_validate(uint64_t module_id,
                                 uint64_t expected_size) {
    const char *image = 0;
    return driver_module_image_find(module_id, expected_size, &image);
}

int driver_module_image_install(struct thread *driver, uint64_t module_id,
                                uint64_t expected_size) {
    if (!driver) return -1;
    const char *image = 0;
    if (driver_module_image_find(module_id, expected_size, &image) != 0)
        return -1;
    uint64_t pages = (expected_size + PAGE_SIZE - 1U) / PAGE_SIZE;
    memobj_t *object = memobj_create_data_only(pages);
    if (!object) return -1;
    void *destination = (void *)pmm_phys_to_virt(object->phys);
    if (!destination) {
        memobj_release(object);
        return -1;
    }
    memcpy(destination, image, (size_t)expected_size);
    int handle = cap_install(driver, OBJ_MEMOBJ, object, CAP_READ);
    memobj_release(object);
    return handle;
}
