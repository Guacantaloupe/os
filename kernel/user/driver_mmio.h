#ifndef KERNEL_USER_DRIVER_MMIO_H
#define KERNEL_USER_DRIVER_MMIO_H

/* Explicit lifetime tracking for a capability-scoped device MMIO mapping. */
#include "../include/abi/syscall.h"

#define DRIVER_MMIO_PAGE_SIZE 4096ULL
#define DRIVER_MMIO_MAPPING_INITIALIZER { .object_cap = UINT64_MAX }

typedef struct {
    uint64_t object_cap;
    uint64_t virtual_base;
    uint64_t offset_pages;
    uint64_t pages;
    uint32_t flags;
    uint32_t mapped;
} driver_mmio_mapping_t;

static inline void driver_mmio_mapping_init(driver_mmio_mapping_t *mapping) {
    if (mapping)
        *mapping = (driver_mmio_mapping_t)DRIVER_MMIO_MAPPING_INITIALIZER;
}

static inline int driver_mmio_mapping_create(
    uint64_t mmio_cap, uint64_t virtual_base, uint64_t offset_pages,
    uint64_t pages, uint32_t flags, driver_mmio_mapping_t *mapping) {
    if (!mapping || mapping->object_cap != UINT64_MAX || !pages ||
        virtual_base < DRIVER_MMIO_PAGE_SIZE ||
        (virtual_base & (DRIVER_MMIO_PAGE_SIZE - 1U)) ||
        (flags & ~MMIO_MAP_WRITE) ||
        offset_pages > UINT64_MAX - pages ||
        pages > (UINT64_MAX - virtual_base) / DRIVER_MMIO_PAGE_SIZE)
        return -1;

    if (syscall5(SYS_MMIO_MAP, mmio_cap, virtual_base, offset_pages,
                 pages, flags) != 0)
        return -1;
    mapping->object_cap = mmio_cap;
    mapping->virtual_base = virtual_base;
    mapping->offset_pages = offset_pages;
    mapping->pages = pages;
    mapping->flags = flags;
    mapping->mapped = 1;
    return 0;
}

static inline int driver_mmio_mapping_destroy(
    driver_mmio_mapping_t *mapping) {
    if (!mapping || mapping->object_cap == UINT64_MAX || !mapping->mapped)
        return -1;
    if (syscall2(SYS_MMIO_UNMAP, mapping->object_cap,
                 mapping->virtual_base) != 0)
        return -1;
    driver_mmio_mapping_init(mapping);
    return 0;
}

#endif
