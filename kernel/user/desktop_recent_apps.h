#ifndef OS_DESKTOP_RECENT_APPS_H
#define OS_DESKTOP_RECENT_APPS_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Bounded, most-recent-first application history for the Start menu. It is
 * stored as two checksummed slots under /data, following the Dock pin store.
 * Entries are trusted App Manager catalog entry IDs; the compositor validates
 * them against the live catalog before showing a row. */
#define DESKTOP_RECENT_APP_LIMIT 8U
#define DESKTOP_RECENT_APPS_MAGIC 0x31524344U
#define DESKTOP_RECENT_APPS_VERSION 1U

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint64_t generation;
    uint32_t count;
    uint32_t reserved;
    uint64_t entries[DESKTOP_RECENT_APP_LIMIT];
    uint32_t checksum;
    uint32_t reserved2;
} desktop_recent_apps_t;

_Static_assert(sizeof(desktop_recent_apps_t) == 96U,
               "recent apps layout changed");

static inline uint32_t desktop_recent_apps_checksum(
    const desktop_recent_apps_t *recent) {
    const uint8_t *bytes = (const uint8_t *)recent;
    uint32_t hash = 2166136261U;
    for (size_t i = 0; i < offsetof(desktop_recent_apps_t, checksum); ++i)
        hash = (hash ^ bytes[i]) * 16777619U;
    return hash;
}

static inline int desktop_recent_apps_valid(
    const desktop_recent_apps_t *recent) {
    if (!recent || recent->magic != DESKTOP_RECENT_APPS_MAGIC ||
        recent->version != DESKTOP_RECENT_APPS_VERSION || !recent->generation ||
        recent->count > DESKTOP_RECENT_APP_LIMIT || recent->reserved ||
        recent->reserved2 ||
        recent->checksum != desktop_recent_apps_checksum(recent)) return 0;
    for (uint32_t i = 0; i < DESKTOP_RECENT_APP_LIMIT; ++i) {
        if (i >= recent->count) {
            if (recent->entries[i]) return 0;
            continue;
        }
        if (!recent->entries[i]) return 0;
        for (uint32_t j = 0; j < i; ++j)
            if (recent->entries[j] == recent->entries[i]) return 0;
    }
    return 1;
}

static inline int desktop_recent_apps_index(const desktop_recent_apps_t *recent,
                                             uint64_t entry) {
    if (!recent || !entry) return -1;
    for (uint32_t i = 0; i < recent->count &&
         i < DESKTOP_RECENT_APP_LIMIT; ++i)
        if (recent->entries[i] == entry) return (int)i;
    return -1;
}

/* Move an existing entry to the front, prepend a new one, or evict the oldest
 * entry when the list is full. A zeroed state is a valid empty list. */
static inline int desktop_recent_apps_record(desktop_recent_apps_t *recent,
                                              uint64_t entry) {
    if (!recent || !entry || recent->count > DESKTOP_RECENT_APP_LIMIT ||
        recent->generation == UINT64_MAX) return -1;
    uint32_t count = recent->count;
    int existing = desktop_recent_apps_index(recent, entry);
    if (existing < 0) {
        if (count == DESKTOP_RECENT_APP_LIMIT) --count;
        for (uint32_t i = count; i > 0; --i)
            recent->entries[i] = recent->entries[i - 1U];
    } else {
        for (uint32_t i = (uint32_t)existing; i > 0; --i)
            recent->entries[i] = recent->entries[i - 1U];
    }
    recent->entries[0] = entry;
    recent->count = existing < 0 ? count + 1U : count;
    for (uint32_t i = recent->count; i < DESKTOP_RECENT_APP_LIMIT; ++i)
        recent->entries[i] = 0;
    recent->magic = DESKTOP_RECENT_APPS_MAGIC;
    recent->version = DESKTOP_RECENT_APPS_VERSION;
    recent->reserved = recent->reserved2 = 0;
    ++recent->generation;
    recent->checksum = desktop_recent_apps_checksum(recent);
    return 0;
}

#endif
