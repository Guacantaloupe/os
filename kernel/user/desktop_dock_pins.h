#ifndef OS_DESKTOP_DOCK_PINS_H
#define OS_DESKTOP_DOCK_PINS_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define DESKTOP_DOCK_PIN_LIMIT 12U
#define DESKTOP_DOCK_PINS_MAGIC 0x31504E44U

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint64_t generation;
    uint32_t count;
    uint32_t reserved;
    uint64_t entries[DESKTOP_DOCK_PIN_LIMIT];
    uint32_t checksum;
    uint32_t reserved2;
} desktop_dock_pins_t;

_Static_assert(sizeof(desktop_dock_pins_t) == 128U, "dock pins layout changed");

static inline uint32_t desktop_dock_pins_checksum(const desktop_dock_pins_t *p) {
    const uint8_t *bytes = (const uint8_t *)p;
    uint32_t hash = 2166136261U;
    for (size_t i = 0; i < offsetof(desktop_dock_pins_t, checksum); ++i)
        hash = (hash ^ bytes[i]) * 16777619U;
    return hash;
}

static inline int desktop_dock_pins_valid(const desktop_dock_pins_t *p) {
    if (!p || p->magic != DESKTOP_DOCK_PINS_MAGIC || p->version != 1U ||
        !p->generation || p->count > DESKTOP_DOCK_PIN_LIMIT || p->reserved ||
        p->reserved2 || p->checksum != desktop_dock_pins_checksum(p)) return 0;
    for (uint32_t i = 0; i < DESKTOP_DOCK_PIN_LIMIT; ++i) {
        if (i >= p->count) { if (p->entries[i]) return 0; continue; }
        if (!p->entries[i]) return 0;
        for (uint32_t j = 0; j < i; ++j)
            if (p->entries[j] == p->entries[i]) return 0;
    }
    return 1;
}

static inline int desktop_dock_pins_index(const desktop_dock_pins_t *p,
                                          uint64_t entry) {
    if (!p || !entry) return -1;
    for (uint32_t i = 0; i < p->count && i < DESKTOP_DOCK_PIN_LIMIT; ++i)
        if (p->entries[i] == entry) return (int)i;
    return -1;
}

static inline int desktop_dock_pins_toggle(desktop_dock_pins_t *p,
                                           uint64_t entry) {
    if (!p || !entry || p->count > DESKTOP_DOCK_PIN_LIMIT ||
        p->generation == UINT64_MAX) return -1;
    int index = desktop_dock_pins_index(p, entry);
    if (index >= 0) {
        for (uint32_t i = (uint32_t)index + 1U; i < p->count; ++i)
            p->entries[i - 1U] = p->entries[i];
        p->entries[--p->count] = 0;
    } else {
        if (p->count == DESKTOP_DOCK_PIN_LIMIT) return -1;
        p->entries[p->count++] = entry;
    }
    p->magic = DESKTOP_DOCK_PINS_MAGIC;
    p->version = 1U;
    ++p->generation;
    p->reserved = p->reserved2 = 0;
    p->checksum = desktop_dock_pins_checksum(p);
    return 0;
}

#endif
