#ifndef OS_DESKTOP_INSTALLED_CATALOG_H
#define OS_DESKTOP_INSTALLED_CATALOG_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "abi/app_manager.h"

typedef struct {
    uint64_t entry_id;
    char application_id[129];
    char display_name[129];
} desktop_installed_app_t;

static inline int desktop_installed_app_id_valid(const char *text, size_t length) {
    size_t label_length = 0;
    uint32_t labels = 0;
    char previous = '.';
    if (!text || length < 3U || length > 128U) return 0;
    for (size_t i = 0; i <= length; ++i) {
        char ch = i == length ? '.' : text[i];
        if (ch == '.') {
            if (!label_length || label_length > 63U || previous == '-') return 0;
            ++labels;
            label_length = 0;
        } else {
            if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
                  ch == '-') || (!label_length && ch == '-')) return 0;
            ++label_length;
        }
        previous = ch;
    }
    return labels >= 2U;
}

/* Decode only a complete snapshot matching the authenticated RPC reply.
 * The caller publishes output only after this returns success. */
static inline int desktop_installed_catalog_decode(
    const uint8_t *bytes, size_t size, uint64_t generation, uint64_t count,
    desktop_installed_app_t output[OS_APP_MANAGER_INSTALLED_LIMIT]) {
    if (!bytes || !output || size < sizeof(os_app_manager_installed_snapshot_v1_t) ||
        !generation || generation > UINT32_MAX || count > OS_APP_MANAGER_INSTALLED_LIMIT)
        return -1;
    os_app_manager_installed_snapshot_v1_t header;
    memcpy(&header, bytes, sizeof(header));
    uint64_t records_end = (uint64_t)header.records_offset +
        (uint64_t)header.record_count * sizeof(os_app_manager_installed_record_v1_t);
    if (header.magic != OS_APP_MANAGER_INSTALLED_SNAPSHOT_MAGIC || header.version != 1U ||
        header.header_size != sizeof(header) || header.total_size < sizeof(header) ||
        header.total_size > size || header.record_count != count ||
        header.generation != generation || header.records_offset != sizeof(header) ||
        records_end != header.strings_offset || header.strings_offset > header.total_size ||
        header.strings_size != header.total_size - header.strings_offset || header.reserved)
        return -1;
    memset(output, 0, sizeof(*output) * OS_APP_MANAGER_INSTALLED_LIMIT);
    for (uint32_t i = 0; i < header.record_count; ++i) {
        os_app_manager_installed_record_v1_t record;
        memcpy(&record, bytes + header.records_offset + i * sizeof(record), sizeof(record));
        if (record.application_id_length < 3U || record.application_id_length > 128U ||
            !record.display_name_length || record.display_name_length > 128U ||
            record.application_id_offset < header.strings_offset ||
            record.display_name_offset < header.strings_offset ||
            record.application_id_offset > header.total_size ||
            record.display_name_offset > header.total_size ||
            record.application_id_length > header.total_size - record.application_id_offset ||
            record.display_name_length > header.total_size - record.display_name_offset)
            return -1;
        const char *id = (const char *)bytes + record.application_id_offset;
        const char *name = (const char *)bytes + record.display_name_offset;
        if (!desktop_installed_app_id_valid(id, record.application_id_length) ||
            os_app_manager_installed_entry_id(id, record.application_id_length) != record.entry_id)
            return -1;
        for (uint32_t j = 0; j < record.display_name_length; ++j)
            if ((uint8_t)name[j] < 0x20U || (uint8_t)name[j] > 0x7eU) return -1;
        for (uint32_t j = 0; j < i; ++j)
            if (output[j].entry_id == record.entry_id) return -1;
        output[i].entry_id = record.entry_id;
        memcpy(output[i].application_id, id, record.application_id_length);
        memcpy(output[i].display_name, name, record.display_name_length);
    }
    return 0;
}

#endif
