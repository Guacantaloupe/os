#ifndef OS_DESKTOP_FILE_ICONS_H
#define OS_DESKTOP_FILE_ICONS_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "desktop_icon_layout.h"

#define DESKTOP_FILE_NAME_CAPACITY 256U
#define DESKTOP_FILE_LAYOUT_MAGIC 0x31464C44U
#define DESKTOP_FILE_ITEM_MAGIC 0x31494644U

enum { DESKTOP_FILE_VOLUME_DATA = 1, DESKTOP_FILE_VOLUME_EXT = 2 };
enum { DESKTOP_FILE_REGULAR = 1, DESKTOP_FILE_DIRECTORY = 2 };
enum { DESKTOP_FILE_OPEN = 1, DESKTOP_FILE_SELECT = 2, DESKTOP_FILE_TRASH = 3,
       DESKTOP_FILE_OPEN_ROOT = 4, DESKTOP_FILE_NEW_FOLDER = 5 };

typedef struct {
    uint32_t magic, version;
    uint64_t generation;
    char names[DESKTOP_ICON_SLOTS][DESKTOP_FILE_NAME_CAPACITY];
    uint32_t checksum, reserved;
} desktop_file_layout_t;

typedef struct {
    uint32_t magic, version, volume, action;
    char name[DESKTOP_FILE_NAME_CAPACITY];
} desktop_file_item_t;

_Static_assert(sizeof(desktop_file_layout_t) == 16408U, "desktop file layout changed");
_Static_assert(sizeof(desktop_file_item_t) == 272U, "desktop file item changed");

/* A desktop item is one directory entry, never a path. */
static inline int desktop_file_name_valid(const char *name) {
    if (!name || !name[0] || name[0] == '.') return 0;
    for (unsigned i = 0; i < DESKTOP_FILE_NAME_CAPACITY; ++i) {
        unsigned char ch = (unsigned char)name[i];
        if (!ch) return i != 0;
        if (ch < 32U || ch == 127U || ch == '/' || ch == '\\') return 0;
    }
    return 0;
}

static inline int desktop_file_item_valid(const desktop_file_item_t *item) {
    return item && item->magic == DESKTOP_FILE_ITEM_MAGIC && item->version == 1U &&
        (item->volume == DESKTOP_FILE_VOLUME_DATA || item->volume == DESKTOP_FILE_VOLUME_EXT) &&
        item->action >= DESKTOP_FILE_OPEN && item->action <= DESKTOP_FILE_NEW_FOLDER &&
        (item->action >= DESKTOP_FILE_OPEN_ROOT ? item->name[0] == 0 :
                                                 desktop_file_name_valid(item->name));
}

static inline uint32_t desktop_file_layout_checksum(const desktop_file_layout_t *layout) {
    const uint8_t *bytes = (const uint8_t *)layout;
    uint32_t hash = 2166136261U;
    for (size_t i = 0; i < offsetof(desktop_file_layout_t, checksum); ++i)
        hash = (hash ^ bytes[i]) * 16777619U;
    return hash;
}

static inline int desktop_file_layout_find(const desktop_file_layout_t *layout,
                                           const char *name) {
    if (!layout || !desktop_file_name_valid(name)) return -1;
    for (unsigned i = 0; i < DESKTOP_ICON_SLOTS; ++i)
        if (!strcmp(layout->names[i], name)) return (int)i;
    return -1;
}

static inline int desktop_file_layout_valid(const desktop_file_layout_t *layout) {
    if (!layout || layout->magic != DESKTOP_FILE_LAYOUT_MAGIC || layout->version != 1U ||
        !layout->generation || layout->reserved ||
        layout->checksum != desktop_file_layout_checksum(layout)) return 0;
    for (unsigned i = 0; i < DESKTOP_ICON_SLOTS; ++i) {
        if (!layout->names[i][0]) continue;
        if (!desktop_file_name_valid(layout->names[i])) return 0;
        for (unsigned j = 0; j < i; ++j)
            if (!strcmp(layout->names[i], layout->names[j])) return 0;
    }
    return 1;
}

static inline int desktop_file_layout_seal(desktop_file_layout_t *layout) {
    if (!layout || layout->generation == UINT64_MAX) return -1;
    layout->magic = DESKTOP_FILE_LAYOUT_MAGIC;
    layout->version = 1U;
    layout->reserved = 0;
    ++layout->generation;
    layout->checksum = desktop_file_layout_checksum(layout);
    return 0;
}

/* Preserve names at their old positions where possible. New entries use the
 * first available cells, in the caller's sorted order. */
static inline void desktop_file_layout_reconcile(
    desktop_file_layout_t *next, const desktop_file_layout_t *previous,
    const desktop_icon_layout_t *apps,
    const char names[][DESKTOP_FILE_NAME_CAPACITY], unsigned count) {
    memset(next, 0, sizeof(*next));
    if (count > DESKTOP_ICON_SLOTS) count = DESKTOP_ICON_SLOTS;
    for (unsigned n = 0; n < count; ++n) {
        if (!desktop_file_name_valid(names[n])) continue;
        int slot = desktop_file_layout_find(previous, names[n]);
        if (slot >= 0 && !apps->entries[slot] && !next->names[slot][0])
            memcpy(next->names[slot], names[n], DESKTOP_FILE_NAME_CAPACITY);
    }
    for (unsigned n = 0; n < count; ++n) {
        if (!desktop_file_name_valid(names[n]) || desktop_file_layout_find(next, names[n]) >= 0)
            continue;
        for (unsigned slot = 0; slot < DESKTOP_ICON_SLOTS; ++slot)
            if (!apps->entries[slot] && !next->names[slot][0]) {
                memcpy(next->names[slot], names[n], DESKTOP_FILE_NAME_CAPACITY);
                break;
            }
    }
}

static inline int desktop_file_layout_move(desktop_file_layout_t *layout,
    const desktop_icon_layout_t *apps, unsigned from, unsigned to) {
    if (!layout || !apps || from >= DESKTOP_ICON_SLOTS || to >= DESKTOP_ICON_SLOTS ||
        from == to || !layout->names[from][0] || apps->entries[to] ||
        layout->generation == UINT64_MAX) return -1;
    char temporary[DESKTOP_FILE_NAME_CAPACITY];
    memcpy(temporary, layout->names[to], sizeof(temporary));
    memcpy(layout->names[to], layout->names[from], sizeof(temporary));
    memcpy(layout->names[from], temporary, sizeof(temporary));
    return desktop_file_layout_seal(layout);
}

#endif
