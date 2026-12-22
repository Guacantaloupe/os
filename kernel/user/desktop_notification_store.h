#ifndef OS_DESKTOP_NOTIFICATION_STORE_H
#define OS_DESKTOP_NOTIFICATION_STORE_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "../include/abi/desktop_session.h"

#define DESKTOP_NOTIFICATION_STORE_MAGIC 0x31534E4FU
#define DESKTOP_NOTIFICATION_STORE_VERSION 1U

/* Private on-disk format. Two alternating copies are kept on /data. */
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint64_t generation;
    uint64_t next_id;
    uint32_t count;
    uint32_t reserved;
    os_desktop_notification_record_v1_t records[OS_DESKTOP_NOTIFICATION_HISTORY_MAX];
    uint32_t checksum;
    uint32_t reserved2;
} desktop_notification_store_v1_t;

_Static_assert(sizeof(desktop_notification_store_v1_t) == 2344,
               "notification store layout changed");

static inline int desktop_notification_text_valid(const char *text,
                                                   uint32_t capacity,
                                                   uint16_t length) {
    if (!text || !length || length >= capacity || text[length] != '\0')
        return 0;
    for (uint32_t i = 0; i < length; ++i)
        if ((unsigned char)text[i] < 0x20U ||
            (unsigned char)text[i] > 0x7eU) return 0;
    for (uint32_t i = (uint32_t)length + 1U; i < capacity; ++i)
        if (text[i] != '\0') return 0;
    return 1;
}

static inline uint32_t desktop_notification_store_checksum(
    const desktop_notification_store_v1_t *store) {
    const uint8_t *bytes = (const uint8_t *)store;
    uint32_t value = 2166136261U;
    for (size_t i = 0; i < offsetof(desktop_notification_store_v1_t, checksum); ++i)
        value = (value ^ bytes[i]) * 16777619U;
    return value;
}

static inline int desktop_notification_store_valid(
    const desktop_notification_store_v1_t *store) {
    if (!store || store->magic != DESKTOP_NOTIFICATION_STORE_MAGIC ||
        store->version != DESKTOP_NOTIFICATION_STORE_VERSION ||
        !store->generation || !store->next_id ||
        store->count > OS_DESKTOP_NOTIFICATION_HISTORY_MAX ||
        store->reserved || store->reserved2 ||
        store->checksum != desktop_notification_store_checksum(store))
        return 0;
    uint64_t previous = 0;
    for (uint32_t i = 0; i < store->count; ++i) {
        const os_desktop_notification_record_v1_t *r = &store->records[i];
        if (!r->id || r->id <= previous || r->id >= store->next_id ||
            !r->app_entry_id || r->flags ||
            !desktop_notification_text_valid(r->title, sizeof(r->title),
                                              r->title_length) ||
            !desktop_notification_text_valid(r->body, sizeof(r->body),
                                              r->body_length))
            return 0;
        previous = r->id;
    }
    const uint8_t *unused = (const uint8_t *)&store->records[store->count];
    size_t unused_size = (OS_DESKTOP_NOTIFICATION_HISTORY_MAX - store->count) *
                         sizeof(store->records[0]);
    for (size_t i = 0; i < unused_size; ++i)
        if (unused[i]) return 0;
    return 1;
}

static inline int desktop_notification_store_init(
    desktop_notification_store_v1_t *store, uint64_t generation, uint64_t next_id,
    const os_desktop_notification_record_v1_t *records, uint32_t count) {
    if (!store || count > OS_DESKTOP_NOTIFICATION_HISTORY_MAX ||
        (count && !records)) return -1;
    memset(store, 0, sizeof(*store));
    store->magic = DESKTOP_NOTIFICATION_STORE_MAGIC;
    store->version = DESKTOP_NOTIFICATION_STORE_VERSION;
    store->generation = generation;
    store->next_id = next_id;
    store->count = count;
    if (count) memcpy(store->records, records, count * sizeof(records[0]));
    store->checksum = desktop_notification_store_checksum(store);
    return desktop_notification_store_valid(store) ? 0 : -1;
}

/* The caller also validates application identities before marking a copy valid. */
static inline int desktop_notification_store_choose(
    const desktop_notification_store_v1_t stores[2], const int valid[2]) {
    if (!stores || !valid || (valid[0] != 1 && valid[1] != 1)) return -1;
    return valid[1] == 1 &&
        (valid[0] != 1 || stores[1].generation > stores[0].generation);
}

#endif
