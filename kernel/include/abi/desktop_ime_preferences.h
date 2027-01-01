#ifndef OS_ABI_DESKTOP_IME_PREFERENCES_H
#define OS_ABI_DESKTOP_IME_PREFERENCES_H

/*
 * Persisted input-method preferences.
 *
 * Kept separate from the selected language record so the Settings service and
 * the input-method service can evolve the option set without changing the
 * 32-byte language record consumed by other components.  The compositor owns
 * this record; it transfers the live values to the input-method service in the
 * input-method grab keymap comment channel and the service also reads the file
 * at startup.
 */

#include <stddef.h>
#include <stdint.h>

#define OS_DESKTOP_IME_PREFERENCES_MAGIC 0x31504D49U /* "IMP1" */
#define OS_DESKTOP_IME_PREFERENCES_VERSION 1U
#define OS_DESKTOP_IME_PREFERENCES_PATH \
    "/data/system/.ime-preferences-v1"
#define OS_DESKTOP_IME_PREFERENCES_FALLBACK_PATH \
    "/ext/system/.ime-preferences-v1"
#define OS_DESKTOP_IME_PAGE_SIZE_DEFAULT 7U
#define OS_DESKTOP_IME_PAGE_SIZE_MIN 5U
#define OS_DESKTOP_IME_PAGE_SIZE_MAX 9U

#define OS_DESKTOP_IME_PREF_FULLWIDTH (1U << 0)
#define OS_DESKTOP_IME_PREF_PUNCTUATION (1U << 1)
#define OS_DESKTOP_IME_PREF_SHOW_CANDIDATES (1U << 2)
#define OS_DESKTOP_IME_PREF_USER_DICTIONARY (1U << 3)
#define OS_DESKTOP_IME_PREF_ALL_MASK \
    (OS_DESKTOP_IME_PREF_FULLWIDTH | OS_DESKTOP_IME_PREF_PUNCTUATION | \
     OS_DESKTOP_IME_PREF_SHOW_CANDIDATES | OS_DESKTOP_IME_PREF_USER_DICTIONARY)

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t size;
    uint64_t generation;
    uint32_t page_size;
    uint32_t flags;
    uint32_t userdict_clear_generation;
    uint32_t checksum;
} os_desktop_ime_preferences_t;

_Static_assert(sizeof(os_desktop_ime_preferences_t) == 32,
               "IME preferences record layout changed");

static inline uint32_t os_desktop_ime_preferences_checksum(
        const os_desktop_ime_preferences_t *preferences) {
    if (!preferences) return 0;
    const uint8_t *bytes = (const uint8_t *)preferences;
    uint32_t hash = 2166136261U;
    for (size_t i = 0; i < offsetof(os_desktop_ime_preferences_t, checksum); ++i) {
        hash ^= bytes[i];
        hash *= 16777619U;
    }
    return hash;
}

static inline int os_desktop_ime_preferences_valid(
        const os_desktop_ime_preferences_t *preferences) {
    if (!preferences) return 0;
    if (preferences->magic != OS_DESKTOP_IME_PREFERENCES_MAGIC ||
        preferences->version != OS_DESKTOP_IME_PREFERENCES_VERSION ||
        preferences->size != sizeof(*preferences) ||
        preferences->generation == 0)
        return 0;
    if (preferences->page_size < OS_DESKTOP_IME_PAGE_SIZE_MIN ||
        preferences->page_size > OS_DESKTOP_IME_PAGE_SIZE_MAX ||
        (preferences->page_size & 1U) == 0U)
        return 0;
    if ((preferences->flags & ~OS_DESKTOP_IME_PREF_ALL_MASK) != 0)
        return 0;
    return preferences->checksum ==
           os_desktop_ime_preferences_checksum(preferences);
}

static inline int os_desktop_ime_preferences_build(
        os_desktop_ime_preferences_t *preferences, uint64_t generation,
        uint32_t page_size, uint32_t flags,
        uint32_t userdict_clear_generation) {
    if (!preferences || !generation ||
        page_size < OS_DESKTOP_IME_PAGE_SIZE_MIN ||
        page_size > OS_DESKTOP_IME_PAGE_SIZE_MAX ||
        (page_size & 1U) == 0U ||
        (flags & ~OS_DESKTOP_IME_PREF_ALL_MASK) != 0)
        return -1;
    os_desktop_ime_preferences_t candidate = {
        .magic = OS_DESKTOP_IME_PREFERENCES_MAGIC,
        .version = OS_DESKTOP_IME_PREFERENCES_VERSION,
        .size = sizeof(candidate),
        .generation = generation,
        .page_size = page_size,
        .flags = flags,
        .userdict_clear_generation = userdict_clear_generation,
        .checksum = 0,
    };
    candidate.checksum = os_desktop_ime_preferences_checksum(&candidate);
    if (!os_desktop_ime_preferences_valid(&candidate)) return -1;
    *preferences = candidate;
    return 0;
}

#endif
