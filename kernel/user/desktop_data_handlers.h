#ifndef OS_DESKTOP_DATA_HANDLERS_H
#define OS_DESKTOP_DATA_HANDLERS_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "abi/desktop_session.h"
#include "abi/os_app_catalog.h"

/* A preference selects an existing catalog declaration. It grants no rights. */
static inline const char *desktop_handler_mime(uint64_t type) {
    switch (type) {
    case OS_DESKTOP_DATA_TYPE_TEXT_PLAIN: return "text/plain";
    case OS_DESKTOP_DATA_TYPE_IMAGE_BMP: return "image/bmp";
    default: return NULL;
    }
}

static inline uint32_t desktop_handler_max_bytes(uint64_t type) {
    switch (type) {
    case OS_DESKTOP_DATA_TYPE_TEXT_PLAIN: return OS_APP_DATA_TEXT_MAX_BYTES;
    case OS_DESKTOP_DATA_TYPE_IMAGE_BMP: return OS_APP_DATA_BMP_MAX_BYTES;
    default: return 0;
    }
}

static inline int desktop_handler_matches(const os_builtin_app_entry_v1_t *app,
    uint64_t type, uint32_t *type_index) {
    const char *mime = desktop_handler_mime(type);
    if (!mime || !app || !app->entry_id ||
        app->runtime != OS_APP_RUNTIME_LINUX_ELF ||
        !app->actions || !app->data_types || app->action_count > 32U ||
        app->data_type_count > 32U) return 0;
    int open_action = 0;
    for (uint32_t i = 0; i < app->action_count; ++i)
        if (app->actions[i].id && !strcmp(app->actions[i].id, "open"))
            open_action = 1;
    if (!open_action) return 0;
    for (uint32_t i = 0; i < app->data_type_count; ++i) {
        if (app->data_types[i] && !strcmp(app->data_types[i], mime)) {
            if (type_index) *type_index = i;
            return 1;
        }
    }
    return 0;
}

static inline const os_builtin_app_entry_v1_t *desktop_handler_by_id(
    const os_builtin_app_entry_v1_t *apps, size_t count, uint64_t type,
    uint64_t id, uint32_t *type_index) {
    if (!apps || !id) return NULL;
    for (size_t i = 0; i < count; ++i)
        if (apps[i].entry_id == id &&
            desktop_handler_matches(&apps[i], type, type_index)) return &apps[i];
    return NULL;
}

static inline const os_builtin_app_entry_v1_t *desktop_handler_at(
    const os_builtin_app_entry_v1_t *apps, size_t count, uint64_t type,
    size_t ordinal) {
    if (!apps) return NULL;
    for (size_t i = 0; i < count; ++i) {
        if (!desktop_handler_matches(&apps[i], type, NULL)) continue;
        if (!ordinal--) return &apps[i];
    }
    return NULL;
}

static inline const os_builtin_app_entry_v1_t *desktop_handler_resolve(
    const os_builtin_app_entry_v1_t *apps, size_t count, uint64_t type,
    uint64_t preferred, uint32_t *type_index) {
    const os_builtin_app_entry_v1_t *app = desktop_handler_by_id(
        apps, count, type, preferred, type_index);
    if (!app) {
        app = desktop_handler_at(apps, count, type, 0);
        if (app) (void)desktop_handler_matches(app, type, type_index);
    }
    return app;
}

#define DESKTOP_HANDLER_CONFIG_MAGIC 0x3148444fU
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint64_t generation;
    uint64_t text_entry;
    uint32_t checksum;
    uint32_t reserved;
} desktop_handler_config_v1_t;

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint64_t generation;
    uint64_t entries[OS_DESKTOP_DATA_TYPE_COUNT - 1U];
    uint32_t checksum;
    uint32_t reserved;
} desktop_handler_config_t;

static inline uint32_t desktop_handler_checksum_bytes(const void *data, size_t size) {
    const uint8_t *bytes = (const uint8_t *)data;
    uint32_t checksum = 2166136261U;
    for (size_t i = 0; i < size; ++i)
        checksum = (checksum ^ bytes[i]) * 16777619U;
    return checksum;
}

static inline uint32_t desktop_handler_checksum(
    const desktop_handler_config_t *config) {
    return desktop_handler_checksum_bytes(config,
        offsetof(desktop_handler_config_t, checksum));
}

static inline int desktop_handler_config_valid(
    const desktop_handler_config_t *config) {
    return config && config->magic == DESKTOP_HANDLER_CONFIG_MAGIC &&
        config->version == 2U && config->generation && !config->reserved &&
        config->checksum == desktop_handler_checksum(config);
}

static inline int desktop_handler_config_upgrade_v1(
    const desktop_handler_config_v1_t *old, desktop_handler_config_t *config) {
    if (!old || !config || old->magic != DESKTOP_HANDLER_CONFIG_MAGIC ||
        old->version != 1U || !old->generation || old->reserved ||
        old->checksum != desktop_handler_checksum_bytes(old,
            offsetof(desktop_handler_config_v1_t, checksum))) return 0;
    memset(config, 0, sizeof(*config));
    config->magic = DESKTOP_HANDLER_CONFIG_MAGIC;
    config->version = 2U;
    config->generation = old->generation;
    config->entries[OS_DESKTOP_DATA_TYPE_TEXT_PLAIN - 1U] = old->text_entry;
    config->checksum = desktop_handler_checksum(config);
    return 1;
}

#endif
