#ifndef OS_DESKTOP_ICON_LAYOUT_H
#define OS_DESKTOP_ICON_LAYOUT_H

#include <stddef.h>
#include <stdint.h>
#include "desktop_icon_positions.h"

#define DESKTOP_ICON_SLOTS DESKTOP_ICON_POSITION_SLOTS
#define DESKTOP_ICON_LAYOUT_MAGIC 0x31494344U
#define DESKTOP_ICON_LAYOUT_VERSION 2U

/*
 * Version 2 stores the free top-left position for every application shortcut
 * next to its stable catalog entry id.  A slot without a position keeps
 * DESKTOP_ICON_POSITION_UNSET; readers migrate the version 1 grid layout
 * instead of discarding it.
 */
typedef struct {
    uint32_t magic, version;
    uint64_t generation;
    uint64_t entries[DESKTOP_ICON_SLOTS];
    int32_t pos_x[DESKTOP_ICON_SLOTS];
    int32_t pos_y[DESKTOP_ICON_SLOTS];
    uint32_t checksum, reserved;
} desktop_icon_layout_t;

typedef struct {
    uint32_t magic, version;
    uint64_t generation;
    uint64_t entries[DESKTOP_ICON_SLOTS];
    uint32_t checksum, reserved;
} desktop_icon_layout_v1_t;

_Static_assert(sizeof(desktop_icon_layout_t) == 1048U, "desktop icon layout changed");
_Static_assert(sizeof(desktop_icon_layout_v1_t) == 536U, "legacy desktop icon layout changed");

static inline uint32_t desktop_icon_checksum(const desktop_icon_layout_t *layout) {
    const uint8_t *bytes = (const uint8_t *)layout;
    uint32_t hash = 2166136261U;
    for (size_t i = 0; i < offsetof(desktop_icon_layout_t, checksum); ++i)
        hash = (hash ^ bytes[i]) * 16777619U;
    return hash;
}

static inline uint32_t desktop_icon_v1_checksum(const desktop_icon_layout_v1_t *layout) {
    const uint8_t *bytes = (const uint8_t *)layout;
    uint32_t hash = 2166136261U;
    for (size_t i = 0; i < offsetof(desktop_icon_layout_v1_t, checksum); ++i)
        hash = (hash ^ bytes[i]) * 16777619U;
    return hash;
}

static inline int desktop_icon_layout_valid_v1(const desktop_icon_layout_v1_t *layout) {
    if (!layout || layout->magic != DESKTOP_ICON_LAYOUT_MAGIC ||
        layout->version != 1U || !layout->generation || layout->reserved ||
        layout->checksum != desktop_icon_v1_checksum(layout)) return 0;
    for (unsigned i = 0; i < DESKTOP_ICON_SLOTS; ++i)
        for (unsigned j = 0; layout->entries[i] && j < i; ++j)
            if (layout->entries[i] == layout->entries[j]) return 0;
    return 1;
}

static inline int desktop_icon_layout_valid(const desktop_icon_layout_t *layout) {
    if (!layout || layout->magic != DESKTOP_ICON_LAYOUT_MAGIC ||
        layout->version != DESKTOP_ICON_LAYOUT_VERSION || !layout->generation ||
        layout->reserved || layout->checksum != desktop_icon_checksum(layout))
        return 0;
    for (unsigned i = 0; i < DESKTOP_ICON_SLOTS; ++i) {
        desktop_icon_position_t position = { layout->pos_x[i], layout->pos_y[i] };
        int unset = position.x == DESKTOP_ICON_POSITION_UNSET &&
                    position.y == DESKTOP_ICON_POSITION_UNSET;
        if (!layout->entries[i]) continue;
        if (!unset && !desktop_icon_position_valid(position)) return 0;
        for (unsigned j = 0; layout->entries[i] && j < i; ++j)
            if (layout->entries[i] == layout->entries[j]) return 0;
    }
    return 1;
}

/* Migrate a version 1 slot layout.  The caller resolves the unset positions
 * to first-free cells after desktop files have been reconciled. */
static inline int desktop_icon_layout_migrate_v1(
    const desktop_icon_layout_v1_t *legacy, desktop_icon_layout_t *layout) {
    if (!legacy || !layout || !desktop_icon_layout_valid_v1(legacy) ||
        legacy->generation == UINT64_MAX) return -1;
    for (unsigned i = 0; i < DESKTOP_ICON_SLOTS; ++i) {
        layout->entries[i] = legacy->entries[i];
        layout->pos_x[i] = DESKTOP_ICON_POSITION_UNSET;
        layout->pos_y[i] = DESKTOP_ICON_POSITION_UNSET;
    }
    layout->magic = DESKTOP_ICON_LAYOUT_MAGIC;
    layout->version = DESKTOP_ICON_LAYOUT_VERSION;
    layout->generation = legacy->generation;
    layout->reserved = 0;
    layout->checksum = desktop_icon_checksum(layout);
    return 0;
}

static inline int desktop_icon_find(const desktop_icon_layout_t *layout, uint64_t entry) {
    if (!layout || !entry) return -1;
    for (unsigned i = 0; i < DESKTOP_ICON_SLOTS; ++i)
        if (layout->entries[i] == entry) return (int)i;
    return -1;
}

static inline int desktop_icon_seal(desktop_icon_layout_t *layout) {
    if (!layout || layout->generation == UINT64_MAX) return -1;
    layout->magic = DESKTOP_ICON_LAYOUT_MAGIC;
    layout->version = DESKTOP_ICON_LAYOUT_VERSION;
    layout->reserved = 0;
    ++layout->generation;
    layout->checksum = desktop_icon_checksum(layout);
    return 0;
}

static inline int desktop_icon_position_set(desktop_icon_layout_t *layout,
                                            unsigned slot,
                                            desktop_icon_position_t position) {
    if (!layout || slot >= DESKTOP_ICON_SLOTS || !layout->entries[slot] ||
        !desktop_icon_position_valid(position) ||
        layout->generation == UINT64_MAX) return -1;
    layout->pos_x[slot] = position.x;
    layout->pos_y[slot] = position.y;
    return desktop_icon_seal(layout);
}

static inline int desktop_icon_position_get(const desktop_icon_layout_t *layout,
                                            unsigned slot,
                                            desktop_icon_position_t *position) {
    if (!layout || !position || slot >= DESKTOP_ICON_SLOTS ||
        !layout->entries[slot]) return 0;
    position->x = layout->pos_x[slot];
    position->y = layout->pos_y[slot];
    return desktop_icon_position_valid(*position);
}

static inline int desktop_icon_add(desktop_icon_layout_t *layout, uint64_t entry) {
    if (!layout || !entry || layout->generation == UINT64_MAX ||
        desktop_icon_find(layout, entry) >= 0) return -1;
    for (unsigned i = 0; i < DESKTOP_ICON_SLOTS; ++i) {
        if (layout->entries[i]) continue;
        layout->entries[i] = entry;
        layout->pos_x[i] = DESKTOP_ICON_POSITION_UNSET;
        layout->pos_y[i] = DESKTOP_ICON_POSITION_UNSET;
        return desktop_icon_seal(layout);
    }
    return -1;
}

static inline int desktop_icon_remove(desktop_icon_layout_t *layout, unsigned slot) {
    if (!layout || slot >= DESKTOP_ICON_SLOTS || !layout->entries[slot] ||
        layout->generation == UINT64_MAX) return -1;
    layout->entries[slot] = 0;
    layout->pos_x[slot] = DESKTOP_ICON_POSITION_UNSET;
    layout->pos_y[slot] = DESKTOP_ICON_POSITION_UNSET;
    return desktop_icon_seal(layout);
}

static inline int desktop_icon_move(desktop_icon_layout_t *layout, unsigned from, unsigned to) {
    if (!layout || from >= DESKTOP_ICON_SLOTS || to >= DESKTOP_ICON_SLOTS ||
        from == to || !layout->entries[from] || layout->generation == UINT64_MAX) return -1;
    uint64_t entry = layout->entries[to];
    int32_t x = layout->pos_x[to], y = layout->pos_y[to];
    layout->entries[to] = layout->entries[from];
    layout->pos_x[to] = layout->pos_x[from];
    layout->pos_y[to] = layout->pos_y[from];
    layout->entries[from] = entry;
    layout->pos_x[from] = x;
    layout->pos_y[from] = y;
    return desktop_icon_seal(layout);
}

#endif
