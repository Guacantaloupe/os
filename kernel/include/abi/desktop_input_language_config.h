#ifndef OS_ABI_DESKTOP_INPUT_LANGUAGE_CONFIG_H
#define OS_ABI_DESKTOP_INPUT_LANGUAGE_CONFIG_H

/*
 * Shared, checksummed on-disk record for the selected language/input method.
 *
 * The compositor writes it after a successful Settings or quick-switch
 * selection; the input-method service polls and applies it.  The record is
 * deliberately small and independent of the larger desktop-settings slots so
 * the input-method process can read it without the compositor's persistence
 * implementation.  Generation is monotonic per write; readers ignore a record
 * whose generation did not change.
 */

#include <stddef.h>
#include <stdint.h>

#include "desktop_language.h"

#define OS_DESKTOP_INPUT_LANGUAGE_CONFIG_MAGIC 0x31474C49U /* "ILG1" */
#define OS_DESKTOP_INPUT_LANGUAGE_CONFIG_VERSION 1U
#define OS_DESKTOP_INPUT_LANGUAGE_LEGACY_LOCALE UINT32_MAX
#define OS_DESKTOP_INPUT_LANGUAGE_CONFIG_PATH \
    "/data/system/.input-language-v1"
#define OS_DESKTOP_INPUT_LANGUAGE_CONFIG_FALLBACK_PATH \
    "/ext/system/.input-language-v1"

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t size;
    uint64_t generation;
    uint32_t locale_id;    /* catalog index, or LEGACY_LOCALE for Dvorak */
    uint32_t layout;       /* OS_DESKTOP_KEYBOARD_LAYOUT_* */
    uint32_t ime_engine;   /* OS_DESKTOP_IME_ENGINE_* */
    uint32_t checksum;     /* FNV-1a over all preceding bytes */
} os_desktop_input_language_config_t;

_Static_assert(sizeof(os_desktop_input_language_config_t) == 32,
               "input language config layout changed");

static inline uint32_t os_desktop_input_language_checksum(
        const os_desktop_input_language_config_t *config) {
    if (!config) return 0;
    const uint8_t *bytes = (const uint8_t *)config;
    uint32_t hash = 2166136261U;
    for (size_t i = 0; i < offsetof(os_desktop_input_language_config_t,
                                    checksum); ++i) {
        hash ^= bytes[i];
        hash *= 16777619U;
    }
    return hash;
}

static inline int os_desktop_input_language_config_valid(
        const os_desktop_input_language_config_t *config) {
    if (!config) return 0;
    if (config->magic != OS_DESKTOP_INPUT_LANGUAGE_CONFIG_MAGIC ||
        config->version != OS_DESKTOP_INPUT_LANGUAGE_CONFIG_VERSION ||
        config->size != sizeof(*config) || config->generation == 0)
        return 0;
    if (config->checksum != os_desktop_input_language_checksum(config))
        return 0;
    if (config->layout >= OS_DESKTOP_KEYBOARD_LAYOUT_COUNT ||
        config->ime_engine >= OS_DESKTOP_IME_ENGINE_COUNT)
        return 0;
    if (config->locale_id == OS_DESKTOP_INPUT_LANGUAGE_LEGACY_LOCALE) {
        /* Only the legacy Dvorak choice has no catalog locale. */
        return config->layout == OS_DESKTOP_KEYBOARD_LAYOUT_DVORAK &&
               config->ime_engine == OS_DESKTOP_IME_ENGINE_NONE;
    }
    if (config->locale_id >= OS_DESKTOP_LANGUAGE_COUNT) return 0;
    const os_desktop_language_entry_t *entry =
        &g_os_desktop_languages[config->locale_id];
    return config->layout == entry->layout &&
           config->ime_engine == entry->ime_engine;
}

static inline int os_desktop_input_language_config_build(
        os_desktop_input_language_config_t *config, uint64_t generation,
        uint32_t locale_id, uint32_t layout, uint32_t ime_engine) {
    if (!config || !generation ||
        layout >= OS_DESKTOP_KEYBOARD_LAYOUT_COUNT ||
        ime_engine >= OS_DESKTOP_IME_ENGINE_COUNT)
        return -1;
    if (locale_id != OS_DESKTOP_INPUT_LANGUAGE_LEGACY_LOCALE &&
        locale_id >= OS_DESKTOP_LANGUAGE_COUNT)
        return -1;
    os_desktop_input_language_config_t candidate = {
        .magic = OS_DESKTOP_INPUT_LANGUAGE_CONFIG_MAGIC,
        .version = OS_DESKTOP_INPUT_LANGUAGE_CONFIG_VERSION,
        .size = sizeof(candidate),
        .generation = generation,
        .locale_id = locale_id,
        .layout = layout,
        .ime_engine = ime_engine,
        .checksum = 0,
    };
    candidate.checksum = os_desktop_input_language_checksum(&candidate);
    if (!os_desktop_input_language_config_valid(&candidate)) return -1;
    *config = candidate;
    return 0;
}

#endif
