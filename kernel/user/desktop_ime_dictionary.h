/*
 * Compact, file-backed IME dictionaries.
 *
 * The offline builder (scripts/build-ime-dictionaries.py) writes one
 * "OSIMD1" file per input engine.  Files are staged under
 * /data/system/ime and loaded by the input-method service (and by host
 * tests).  This header intentionally uses only standard C file I/O and
 * fixed-width types so the same loader is portable between the OS runtime
 * and host test builds.
 *
 * The binary layout is documented in the Python builder.  It is an array
 * of fixed 20-byte entries sorted by (UTF-8 key, -frequency, text), followed
 * by a pooled key/text byte area.  Binary search therefore yields both an
 * exact key range and a prefix lower bound.
 */
#ifndef OS_DESKTOP_IME_DICTIONARY_H
#define OS_DESKTOP_IME_DICTIONARY_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OS_IME_DICTIONARY_MAGIC "OSIMD1"
#define OS_IME_DICTIONARY_VERSION 1U
#define OS_IME_DICTIONARY_MAX_KEY_BYTES 64U
#define OS_IME_DICTIONARY_MAX_TEXT_BYTES 96U
#define OS_IME_DICTIONARY_ENTRY_BYTES 20U
#define OS_IME_DICTIONARY_HEADER_BYTES 32U
#define OS_IME_DICTIONARY_MAX_ENTRIES 1000000U

typedef struct __attribute__((packed)) {
    uint32_t key_offset;
    uint32_t text_offset;
    uint32_t frequency;
    uint16_t key_length;
    uint16_t text_length;
    uint8_t flags;
    uint8_t reserved[3];
} os_ime_dictionary_entry_t;

typedef struct {
    int loaded;
    char path[512];
    uint32_t entry_count;
    uint32_t string_pool_size;
    uint32_t max_key_length;
    uint32_t max_text_length;
    os_ime_dictionary_entry_t *entries;
    char *string_pool;
} os_ime_dictionary_t;

static inline uint32_t os_ime_dictionary_fnv1a(const void *data, size_t bytes) {
    const uint8_t *cursor = (const uint8_t *)data;
    uint32_t value = 0x811C9DC5U;
    for (size_t i = 0; i < bytes; ++i) {
        value ^= cursor[i];
        value *= 0x01000193U;
    }
    return value;
}

static inline uint32_t os_ime_dictionary_read_u32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static inline uint32_t os_ime_dictionary_read_u16(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8);
}

static inline void os_ime_dictionary_unload(os_ime_dictionary_t *dictionary) {
    if (!dictionary) return;
    free(dictionary->entries);
    free(dictionary->string_pool);
    memset(dictionary, 0, sizeof(*dictionary));
}

static inline int os_ime_dictionary_load(os_ime_dictionary_t *dictionary,
                                         const char *path) {
    if (!dictionary || !path) return -1;
    memset(dictionary, 0, sizeof(*dictionary));
    FILE *file = fopen(path, "rb");
    if (!file) return -1;
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return -1;
    }
    long file_length = ftell(file);
    if (file_length < (long)OS_IME_DICTIONARY_HEADER_BYTES ||
        file_length > 128L * 1024L * 1024L) {
        fclose(file);
        return -1;
    }
    if (fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return -1;
    }
    uint8_t header[OS_IME_DICTIONARY_HEADER_BYTES];
    if (fread(header, 1, sizeof(header), file) != sizeof(header)) {
        fclose(file);
        return -1;
    }
    if (memcmp(header, OS_IME_DICTIONARY_MAGIC, 6) != 0 ||
        header[6] != 0 || header[7] != 0) {
        fclose(file);
        return -1;
    }
    uint32_t version = os_ime_dictionary_read_u32(header + 8);
    uint32_t entry_count = os_ime_dictionary_read_u32(header + 12);
    uint32_t pool_size = os_ime_dictionary_read_u32(header + 16);
    uint32_t checksum = os_ime_dictionary_read_u32(header + 20);
    uint32_t max_key = os_ime_dictionary_read_u16(header + 24);
    uint32_t max_text = os_ime_dictionary_read_u16(header + 26);
    if (version != OS_IME_DICTIONARY_VERSION || entry_count == 0 ||
        entry_count > OS_IME_DICTIONARY_MAX_ENTRIES ||
        pool_size == 0 || max_key == 0 ||
        max_key > OS_IME_DICTIONARY_MAX_KEY_BYTES ||
        max_text > OS_IME_DICTIONARY_MAX_TEXT_BYTES) {
        fclose(file);
        return -1;
    }
    uint64_t expected = (uint64_t)OS_IME_DICTIONARY_HEADER_BYTES +
        (uint64_t)entry_count * OS_IME_DICTIONARY_ENTRY_BYTES + pool_size;
    if (expected != (uint64_t)file_length) {
        fclose(file);
        return -1;
    }
    os_ime_dictionary_entry_t *entries = (os_ime_dictionary_entry_t *)malloc(
        (size_t)entry_count * sizeof(*entries));
    char *pool = (char *)malloc((size_t)pool_size);
    if (!entries || !pool) {
        free(entries);
        free(pool);
        fclose(file);
        return -1;
    }
    size_t entry_bytes = (size_t)entry_count * sizeof(*entries);
    if (fread(entries, 1, entry_bytes, file) != entry_bytes ||
        fread(pool, 1, pool_size, file) != pool_size) {
        free(entries);
        free(pool);
        fclose(file);
        return -1;
    }
    fclose(file);
    /* The checksum covers the entry table and string pool only. */
    uint32_t actual = os_ime_dictionary_fnv1a(entries, entry_bytes);
    const uint8_t *pool_bytes = (const uint8_t *)pool;
    for (uint32_t i = 0; i < pool_size; ++i) {
        actual ^= pool_bytes[i];
        actual *= 0x01000193U;
    }
    if (actual != checksum) {
        free(entries);
        free(pool);
        return -1;
    }
    /* Validate every reference before exposing the dictionary. */
    for (uint32_t i = 0; i < entry_count; ++i) {
        const os_ime_dictionary_entry_t *entry = &entries[i];
        if (entry->key_length == 0 || entry->text_length == 0 ||
            entry->key_length > OS_IME_DICTIONARY_MAX_KEY_BYTES ||
            entry->text_length > OS_IME_DICTIONARY_MAX_TEXT_BYTES ||
            (uint64_t)entry->key_offset + entry->key_length > pool_size ||
            (uint64_t)entry->text_offset + entry->text_length > pool_size) {
            free(entries);
            free(pool);
            return -1;
        }
        if (memchr(pool + entry->key_offset, '\0', entry->key_length) ||
            memchr(pool + entry->text_offset, '\0', entry->text_length)) {
            free(entries);
            free(pool);
            return -1;
        }
    }
    dictionary->loaded = 1;
    dictionary->entry_count = entry_count;
    dictionary->string_pool_size = pool_size;
    dictionary->max_key_length = max_key;
    dictionary->max_text_length = max_text;
    dictionary->entries = entries;
    dictionary->string_pool = pool;
    snprintf(dictionary->path, sizeof(dictionary->path), "%s", path);
    return 0;
}

static inline const char *os_ime_dictionary_key(
        const os_ime_dictionary_t *dictionary,
        const os_ime_dictionary_entry_t *entry) {
    return dictionary->string_pool + entry->key_offset;
}

static inline const char *os_ime_dictionary_text(
        const os_ime_dictionary_t *dictionary,
        const os_ime_dictionary_entry_t *entry) {
    return dictionary->string_pool + entry->text_offset;
}

static inline int os_ime_dictionary_entry_compare(
        const os_ime_dictionary_entry_t *entry,
        const os_ime_dictionary_t *dictionary, const char *key,
        size_t key_length) {
    size_t common = entry->key_length < key_length
        ? entry->key_length : key_length;
    int result = memcmp(dictionary->string_pool + entry->key_offset, key,
                        common);
    if (result != 0) return result;
    if (entry->key_length < key_length) return -1;
    if (entry->key_length > key_length) return 1;
    return 0;
}

/* Lower bound for a key.  Returns the first entry whose key is >= key. */
static inline uint32_t os_ime_dictionary_lower_bound(
        const os_ime_dictionary_t *dictionary, const char *key,
        size_t key_length) {
    if (!dictionary || !dictionary->loaded) return 0;
    uint32_t low = 0;
    uint32_t high = dictionary->entry_count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2U;
        if (os_ime_dictionary_entry_compare(&dictionary->entries[middle],
                                            dictionary, key, key_length) < 0)
            low = middle + 1U;
        else
            high = middle;
    }
    return low;
}

/* Returns the first entry with exactly this key and the number of entries
 * sharing the key.  Entries for a key are sorted by descending frequency. */
static inline uint32_t os_ime_dictionary_find(
        const os_ime_dictionary_t *dictionary, const char *key,
        size_t key_length, uint32_t *count) {
    if (count) *count = 0;
    if (!dictionary || !dictionary->loaded || !key || !key_length) return 0;
    uint32_t index = os_ime_dictionary_lower_bound(dictionary, key, key_length);
    if (index >= dictionary->entry_count) return index;
    if (os_ime_dictionary_entry_compare(&dictionary->entries[index],
                                        dictionary, key, key_length) != 0)
        return index;
    uint32_t end = index;
    while (end < dictionary->entry_count &&
           os_ime_dictionary_entry_compare(&dictionary->entries[end],
                                           dictionary, key, key_length) == 0)
        ++end;
    if (count) *count = end - index;
    return index;
}

static inline uint32_t os_ime_dictionary_prefix_start(
        const os_ime_dictionary_t *dictionary, const char *prefix,
        size_t prefix_length) {
    return os_ime_dictionary_lower_bound(dictionary, prefix, prefix_length);
}

static inline int os_ime_dictionary_key_has_prefix(
        const os_ime_dictionary_t *dictionary,
        const os_ime_dictionary_entry_t *entry, const char *prefix,
        size_t prefix_length) {
    if (!dictionary || !entry || !prefix) return 0;
    if (entry->key_length < prefix_length) return 0;
    return memcmp(dictionary->string_pool + entry->key_offset, prefix,
                  prefix_length) == 0;
}

#endif
