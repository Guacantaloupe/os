#ifndef OS_DESKTOP_ICON_LAYOUT_H
#define OS_DESKTOP_ICON_LAYOUT_H

#include <stddef.h>
#include <stdint.h>

#define DESKTOP_ICON_SLOTS 64U
#define DESKTOP_ICON_LAYOUT_MAGIC 0x31494344U

typedef struct {
    uint32_t magic, version;
    uint64_t generation;
    uint64_t entries[DESKTOP_ICON_SLOTS];
    uint32_t checksum, reserved;
} desktop_icon_layout_t;

_Static_assert(sizeof(desktop_icon_layout_t) == 536U, "desktop icon layout changed");

static inline uint32_t desktop_icon_checksum(const desktop_icon_layout_t *layout) {
    const uint8_t *bytes = (const uint8_t *)layout;
    uint32_t hash = 2166136261U;
    for (size_t i = 0; i < offsetof(desktop_icon_layout_t, checksum); ++i)
        hash = (hash ^ bytes[i]) * 16777619U;
    return hash;
}

static inline int desktop_icon_layout_valid(const desktop_icon_layout_t *layout) {
    if (!layout || layout->magic != DESKTOP_ICON_LAYOUT_MAGIC ||
        layout->version != 1U || !layout->generation || layout->reserved ||
        layout->checksum != desktop_icon_checksum(layout)) return 0;
    for (unsigned i = 0; i < DESKTOP_ICON_SLOTS; ++i)
        for (unsigned j = 0; layout->entries[i] && j < i; ++j)
            if (layout->entries[i] == layout->entries[j]) return 0;
    return 1;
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
    layout->version = 1U;
    layout->reserved = 0;
    ++layout->generation;
    layout->checksum = desktop_icon_checksum(layout);
    return 0;
}

static inline int desktop_icon_add(desktop_icon_layout_t *layout, uint64_t entry) {
    if (!layout || !entry || layout->generation == UINT64_MAX ||
        desktop_icon_find(layout, entry) >= 0) return -1;
    for (unsigned i = 0; i < DESKTOP_ICON_SLOTS; ++i) {
        if (layout->entries[i]) continue;
        layout->entries[i] = entry;
        return desktop_icon_seal(layout);
    }
    return -1;
}

static inline int desktop_icon_remove(desktop_icon_layout_t *layout, unsigned slot) {
    if (!layout || slot >= DESKTOP_ICON_SLOTS || !layout->entries[slot] ||
        layout->generation == UINT64_MAX) return -1;
    layout->entries[slot] = 0;
    return desktop_icon_seal(layout);
}

static inline int desktop_icon_move(desktop_icon_layout_t *layout, unsigned from, unsigned to) {
    if (!layout || from >= DESKTOP_ICON_SLOTS || to >= DESKTOP_ICON_SLOTS ||
        from == to || !layout->entries[from] || layout->generation == UINT64_MAX) return -1;
    uint64_t entry = layout->entries[to];
    layout->entries[to] = layout->entries[from];
    layout->entries[from] = entry;
    return desktop_icon_seal(layout);
}

#endif
