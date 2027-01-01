/*
 * Small per-user IME dictionary.
 *
 * Entries are created automatically when the user commits a candidate that
 * is not the literal/top candidate, and are stored in a checksummed binary
 * file under /data/system/ime.  The file is deliberately independent of the
 * compositor's desktop-settings record so the input-method service can own
 * it.  Key/text are UTF-8; the key is the canonical composition text for the
 * engine (Pinyin raw input, Zhuyin symbols, Japanese reading, Hangul, or
 * composed Vietnamese).
 *
 * Only standard C file I/O is used so host tests exercise the exact loader.
 */
#ifndef OS_DESKTOP_IME_USERDICT_H
#define OS_DESKTOP_IME_USERDICT_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "desktop_ime_dictionary.h"

#define OS_IME_USERDICT_MAGIC "OSUD1"
#define OS_IME_USERDICT_VERSION 1U
#define OS_IME_USERDICT_HEADER_BYTES 24U
#define OS_IME_USERDICT_MAX_ENTRIES 512U
#define OS_IME_USERDICT_MAX_KEY_BYTES 64U
#define OS_IME_USERDICT_MAX_TEXT_BYTES 256U
#define OS_IME_USERDICT_MAX_FREQUENCY 1000000U

typedef struct {
    uint8_t engine;
    uint32_t frequency;
    char key[OS_IME_USERDICT_MAX_KEY_BYTES + 1U];
    char text[OS_IME_USERDICT_MAX_TEXT_BYTES + 1U];
    uint16_t key_length;
    uint16_t text_length;
} os_ime_userdict_entry_t;

typedef struct {
    os_ime_userdict_entry_t entries[OS_IME_USERDICT_MAX_ENTRIES];
    uint32_t count;
    uint8_t dirty;
} os_ime_userdict_t;

static inline void os_ime_userdict_init(os_ime_userdict_t *userdict) {
    if (userdict) memset(userdict, 0, sizeof(*userdict));
}

static inline uint32_t os_ime_userdict_read_u32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static inline uint32_t os_ime_userdict_read_u16(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8);
}

static inline void os_ime_userdict_write_u32(uint8_t *bytes, uint32_t value) {
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8);
    bytes[2] = (uint8_t)(value >> 16);
    bytes[3] = (uint8_t)(value >> 24);
}

static inline void os_ime_userdict_write_u16(uint8_t *bytes, uint16_t value) {
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8);
}

static inline os_ime_userdict_entry_t *os_ime_userdict_find(
        os_ime_userdict_t *userdict, uint8_t engine, const char *key,
        size_t key_length, const char *text, size_t text_length) {
    if (!userdict || !key || !text) return NULL;
    for (uint32_t i = 0; i < userdict->count; ++i) {
        os_ime_userdict_entry_t *entry = &userdict->entries[i];
        if (entry->engine == engine &&
            entry->key_length == key_length && entry->text_length == text_length &&
            memcmp(entry->key, key, key_length) == 0 &&
            memcmp(entry->text, text, text_length) == 0)
            return entry;
    }
    return NULL;
}

static inline int os_ime_userdict_touch(os_ime_userdict_t *userdict,
                                        uint8_t engine, const char *key,
                                        size_t key_length, const char *text,
                                        size_t text_length, uint32_t boost) {
    if (!userdict || !key || !text || !key_length || !text_length) return 0;
    if (key_length > OS_IME_USERDICT_MAX_KEY_BYTES ||
        text_length > OS_IME_USERDICT_MAX_TEXT_BYTES)
        return 0;
    os_ime_userdict_entry_t *entry = os_ime_userdict_find(
        userdict, engine, key, key_length, text, text_length);
    if (entry) {
        if (entry->frequency < OS_IME_USERDICT_MAX_FREQUENCY) {
            entry->frequency += boost ? boost : 1U;
            if (entry->frequency > OS_IME_USERDICT_MAX_FREQUENCY)
                entry->frequency = OS_IME_USERDICT_MAX_FREQUENCY;
        }
        userdict->dirty = 1;
        return 1;
    }
    if (userdict->count >= OS_IME_USERDICT_MAX_ENTRIES) {
        /* Evict the least useful learned entry instead of refusing new
         * input forever. */
        uint32_t victim = 0;
        for (uint32_t i = 1; i < userdict->count; ++i)
            if (userdict->entries[i].frequency <
                userdict->entries[victim].frequency)
                victim = i;
        if (userdict->entries[victim].frequency >=
            (boost ? boost : 1U))
            return 0;
        memmove(&userdict->entries[victim],
                &userdict->entries[victim + 1U],
                (userdict->count - victim - 1U) * sizeof(*entry));
        userdict->count--;
    }
    entry = &userdict->entries[userdict->count++];
    memset(entry, 0, sizeof(*entry));
    entry->engine = engine;
    entry->frequency = boost ? boost : 1U;
    entry->key_length = (uint16_t)key_length;
    entry->text_length = (uint16_t)text_length;
    memcpy(entry->key, key, key_length);
    memcpy(entry->text, text, text_length);
    userdict->dirty = 1;
    return 1;
}

static inline int os_ime_userdict_remove(os_ime_userdict_t *userdict,
                                         uint8_t engine, const char *key,
                                         size_t key_length, const char *text,
                                         size_t text_length) {
    if (!userdict || !key || !text) return 0;
    for (uint32_t i = 0; i < userdict->count; ++i) {
        os_ime_userdict_entry_t *entry = &userdict->entries[i];
        if (entry->engine == engine &&
            entry->key_length == key_length && entry->text_length == text_length &&
            memcmp(entry->key, key, key_length) == 0 &&
            memcmp(entry->text, text, text_length) == 0) {
            memmove(entry, entry + 1U,
                    (userdict->count - i - 1U) * sizeof(*entry));
            userdict->count--;
            userdict->dirty = 1;
            return 1;
        }
    }
    return 0;
}

static inline void os_ime_userdict_clear(os_ime_userdict_t *userdict,
                                         uint8_t engine) {
    if (!userdict) return;
    uint32_t write = 0;
    for (uint32_t read = 0; read < userdict->count; ++read) {
        /* Keep entries belonging to other engines; remove the selected
         * engine's entries (engine == 0xFF removes every entry). */
        if (engine != 0xFFU && userdict->entries[read].engine != engine) {
            if (write != read)
                userdict->entries[write] = userdict->entries[read];
            ++write;
        }
    }
    if (write != userdict->count) {
        userdict->count = write;
        userdict->dirty = 1;
    } else if (engine == 0xFFU && userdict->count == 0) {
        /* Clearing an already empty dictionary still needs to remove a
         * stale on-disk copy. */
        userdict->dirty = 1;
    }
}

static inline int os_ime_userdict_load_file(os_ime_userdict_t *userdict,
                                            const char *path) {
    if (!userdict || !path) return -1;
    os_ime_userdict_init(userdict);
    FILE *file = fopen(path, "rb");
    if (!file) return -1;
    uint8_t header[OS_IME_USERDICT_HEADER_BYTES];
    if (fread(header, 1, sizeof(header), file) != sizeof(header) ||
        memcmp(header, OS_IME_USERDICT_MAGIC, 5) != 0 || header[5] != 0 ||
        header[6] != 0 || header[7] != 0) {
        fclose(file);
        return -1;
    }
    uint32_t version = os_ime_userdict_read_u32(header + 8);
    uint32_t count = os_ime_userdict_read_u32(header + 12);
    uint32_t checksum = os_ime_userdict_read_u32(header + 16);
    if (version != OS_IME_USERDICT_VERSION || count > OS_IME_USERDICT_MAX_ENTRIES) {
        fclose(file);
        return -1;
    }
    uint32_t actual = 0x811C9DC5U;
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t record[12];
        if (fread(record, 1, sizeof(record), file) != sizeof(record)) {
            fclose(file);
            return -1;
        }
        uint8_t engine = record[0];
        uint32_t frequency = os_ime_userdict_read_u32(record + 4);
        uint32_t key_length = os_ime_userdict_read_u16(record + 8);
        uint32_t text_length = os_ime_userdict_read_u16(record + 10);
        if (engine >= 6U || frequency == 0 ||
            key_length == 0 || key_length > OS_IME_USERDICT_MAX_KEY_BYTES ||
            text_length == 0 || text_length > OS_IME_USERDICT_MAX_TEXT_BYTES) {
            fclose(file);
            return -1;
        }
        os_ime_userdict_entry_t *entry = &userdict->entries[userdict->count];
        memset(entry, 0, sizeof(*entry));
        entry->engine = engine;
        entry->frequency = frequency;
        entry->key_length = (uint16_t)key_length;
        entry->text_length = (uint16_t)text_length;
        if (fread(entry->key, 1, key_length, file) != key_length ||
            fread(entry->text, 1, text_length, file) != text_length) {
            fclose(file);
            return -1;
        }
        for (uint32_t j = 0; j < 12U; ++j) {
            actual ^= record[j];
            actual *= 0x01000193U;
        }
        for (uint32_t j = 0; j < key_length; ++j) {
            actual ^= (uint8_t)entry->key[j];
            actual *= 0x01000193U;
        }
        for (uint32_t j = 0; j < text_length; ++j) {
            actual ^= (uint8_t)entry->text[j];
            actual *= 0x01000193U;
        }
        userdict->count++;
    }
    fclose(file);
    if (actual != checksum) {
        os_ime_userdict_init(userdict);
        return -1;
    }
    userdict->dirty = 0;
    return 0;
}

static inline int os_ime_userdict_save_file(const os_ime_userdict_t *userdict,
                                            const char *path) {
    if (!userdict || !path) return -1;
    if (!userdict->dirty) return 0;
    uint8_t header[OS_IME_USERDICT_HEADER_BYTES];
    memset(header, 0, sizeof(header));
    memcpy(header, OS_IME_USERDICT_MAGIC, 5);
    os_ime_userdict_write_u32(header + 8, OS_IME_USERDICT_VERSION);
    os_ime_userdict_write_u32(header + 12, userdict->count);
    uint32_t checksum = 0x811C9DC5U;
    for (uint32_t i = 0; i < userdict->count; ++i) {
        const os_ime_userdict_entry_t *entry = &userdict->entries[i];
        uint8_t record[12];
        memset(record, 0, sizeof(record));
        record[0] = entry->engine;
        os_ime_userdict_write_u32(record + 4, entry->frequency);
        os_ime_userdict_write_u16(record + 8, entry->key_length);
        os_ime_userdict_write_u16(record + 10, entry->text_length);
        for (uint32_t j = 0; j < 12U; ++j) {
            checksum ^= record[j];
            checksum *= 0x01000193U;
        }
        for (uint32_t j = 0; j < entry->key_length; ++j) {
            checksum ^= (uint8_t)entry->key[j];
            checksum *= 0x01000193U;
        }
        for (uint32_t j = 0; j < entry->text_length; ++j) {
            checksum ^= (uint8_t)entry->text[j];
            checksum *= 0x01000193U;
        }
    }
    os_ime_userdict_write_u32(header + 16, checksum);
    FILE *file = fopen(path, "wb");
    if (!file) return -1;
    int ok = fwrite(header, 1, sizeof(header), file) == sizeof(header);
    for (uint32_t i = 0; ok && i < userdict->count; ++i) {
        const os_ime_userdict_entry_t *entry = &userdict->entries[i];
        uint8_t record[12];
        memset(record, 0, sizeof(record));
        record[0] = entry->engine;
        os_ime_userdict_write_u32(record + 4, entry->frequency);
        os_ime_userdict_write_u16(record + 8, entry->key_length);
        os_ime_userdict_write_u16(record + 10, entry->text_length);
        ok = fwrite(record, 1, sizeof(record), file) == sizeof(record) &&
             fwrite(entry->key, 1, entry->key_length, file) == entry->key_length &&
             fwrite(entry->text, 1, entry->text_length, file) == entry->text_length;
    }
    if (fflush(file) != 0) ok = 0;
    if (fclose(file) != 0) ok = 0;
    if (ok) ((os_ime_userdict_t *)userdict)->dirty = 0;
    return ok ? 0 : -1;
}

#endif
