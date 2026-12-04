#ifndef KERNEL_USER_DRIVER_DMA_POOL_H
#define KERNEL_USER_DRIVER_DMA_POOL_H

/* A bounded suballocator over one capability-backed, IOMMU-mapped DMA
 * MemoryObject. It is intended for controller descriptors and transfer
 * buffers whose individual leases can be reclaimed after device completion. */
#include "driver_dma.h"

#define DRIVER_DMA_POOL_INITIALIZER \
    { .backing = DRIVER_DMA_BUFFER_INITIALIZER, .generation = 1 }
#define DRIVER_DMA_REGION_INITIALIZER { 0 }
#define DRIVER_DMA_POOL_MAX_PAGES 16384ULL
#define DRIVER_DMA_POOL_MAX_ALIGNMENT (2ULL * 1024ULL * 1024ULL)
#define DRIVER_DMA_POOL_MAX_REGIONS 256U

typedef struct {
    uint64_t offset;
    uint64_t length;
    uint64_t allocation_id;
    uint32_t active;
} driver_dma_pool_allocation_t;

typedef struct {
    driver_dma_buffer_t backing;
    uint64_t capacity_bytes;
    uint64_t used_bytes;
    uint64_t next_allocation_id;
    uint64_t generation;
    driver_dma_direction_t direction;
    driver_dma_pool_allocation_t allocations[DRIVER_DMA_POOL_MAX_REGIONS];
} driver_dma_pool_t;

typedef struct {
    void *cpu_address;
    uint64_t iova;
    uint64_t length;
    uint64_t allocation_id;
    uint64_t pool_generation;
} driver_dma_region_t;

static inline void driver_dma_pool_reset(driver_dma_pool_t *pool,
                                         uint64_t generation) {
    if (!pool) return;
    driver_dma_buffer_init(&pool->backing);
    pool->capacity_bytes = 0;
    pool->used_bytes = 0;
    pool->next_allocation_id = 0;
    pool->generation = generation;
    pool->direction = (driver_dma_direction_t)0;
    for (uint32_t i = 0; i < DRIVER_DMA_POOL_MAX_REGIONS; ++i)
        pool->allocations[i] = (driver_dma_pool_allocation_t){0};
}

static inline void driver_dma_pool_init(driver_dma_pool_t *pool) {
    /* Initialize a fresh pool object only. driver_dma_pool_destroy() advances
     * and preserves the generation for the next create on the same object. */
    driver_dma_pool_reset(pool, 1);
}

static inline int driver_dma_pool_create(
    driver_dma_pool_t *pool, uint64_t broker_cap, uint64_t device_cap,
    uint64_t virtual_base, uint64_t pages, uint64_t alignment_pages,
    driver_dma_direction_t direction, uint8_t address_bits) {
    if (!pool || pool->backing.object_cap != UINT64_MAX ||
        !pool->generation || !pages ||
        pages > DRIVER_DMA_POOL_MAX_PAGES ||
        pages > UINT64_MAX / DRIVER_DMA_PAGE_SIZE || !alignment_pages ||
        alignment_pages > 512U ||
        (alignment_pages & (alignment_pages - 1U)) ||
        alignment_pages > UINT64_MAX / DRIVER_DMA_PAGE_SIZE ||
        virtual_base < DRIVER_DMA_PAGE_SIZE ||
        (virtual_base & (alignment_pages * DRIVER_DMA_PAGE_SIZE - 1U)) ||
        pages > (UINT64_MAX - virtual_base) / DRIVER_DMA_PAGE_SIZE)
        return -1;

    uint32_t map_flags = MEMOBJ_MAP_WRITE;
#if defined(__x86_64__)
    if (alignment_pages >= 512U && pages % 512U == 0)
        map_flags |= MEMOBJ_MAP_HUGE;
#endif
    if (driver_dma_buffer_create_direction_ex(
            broker_cap, device_cap, virtual_base, pages, alignment_pages,
            0, pages, map_flags, direction, address_bits,
            &pool->backing) != 0)
        return -1;
    pool->capacity_bytes = pages * DRIVER_DMA_PAGE_SIZE;
    pool->used_bytes = 0;
    pool->next_allocation_id = 1;
    pool->direction = direction;
    for (uint32_t i = 0; i < DRIVER_DMA_POOL_MAX_REGIONS; ++i)
        pool->allocations[i] = (driver_dma_pool_allocation_t){0};
    return 0;
}

static inline int driver_dma_pool_align_offset(uint64_t offset,
                                               uint64_t alignment,
                                               uint64_t *aligned_out) {
    if (!aligned_out || !alignment || (alignment & (alignment - 1U)) ||
        offset > UINT64_MAX - (alignment - 1U))
        return -1;
    *aligned_out = (offset + alignment - 1U) & ~(alignment - 1U);
    return 0;
}

/* Allocations are zero-filled and fit in one of a fixed number of tracked
 * leases. Both CPU VA and IOVA satisfy the requested alignment. */
static inline int driver_dma_pool_alloc(
    driver_dma_pool_t *pool, uint64_t size, uint64_t alignment,
    driver_dma_region_t *region) {
    if (!region) return -1;
    *region = (driver_dma_region_t)DRIVER_DMA_REGION_INITIALIZER;
    if (!pool || !size ||
        pool->backing.object_cap == UINT64_MAX ||
        !pool->backing.cpu_mapped || !pool->backing.dma_mapped ||
        !pool->capacity_bytes || pool->used_bytes > pool->capacity_bytes ||
        !pool->next_allocation_id || !pool->generation ||
        !alignment || alignment > DRIVER_DMA_POOL_MAX_ALIGNMENT ||
        (alignment & (alignment - 1U)))
        return -1;

    uint64_t cpu_base = pool->backing.virtual_base;
    uint64_t iova_base = pool->backing.iova;
    if ((cpu_base & (alignment - 1U)) !=
        (iova_base & (alignment - 1U)))
        return -1;

    if (size > pool->capacity_bytes - pool->used_bytes)
        return -1;

    uint32_t free_slot = DRIVER_DMA_POOL_MAX_REGIONS;
    for (uint32_t i = 0; i < DRIVER_DMA_POOL_MAX_REGIONS; ++i) {
        if (!pool->allocations[i].active) {
            free_slot = i;
            break;
        }
    }
    if (free_slot == DRIVER_DMA_POOL_MAX_REGIONS)
        return -1;

    uint64_t offset = 0;
    uint32_t found = 0;
    for (uint32_t attempt = 0; attempt <= DRIVER_DMA_POOL_MAX_REGIONS;
         ++attempt) {
        if (offset > pool->capacity_bytes ||
            size > pool->capacity_bytes - offset)
            return -1;
        uint64_t candidate_end = offset + size;
        uint64_t next_offset = offset;
        for (uint32_t i = 0; i < DRIVER_DMA_POOL_MAX_REGIONS; ++i) {
            const driver_dma_pool_allocation_t *allocation =
                &pool->allocations[i];
            if (!allocation->active) continue;
            if (!allocation->allocation_id || !allocation->length ||
                allocation->offset > pool->capacity_bytes ||
                allocation->length > pool->capacity_bytes - allocation->offset)
                return -1;
            uint64_t allocation_end = allocation->offset + allocation->length;
            if (offset < allocation_end && allocation->offset < candidate_end &&
                allocation_end > next_offset)
                next_offset = allocation_end;
        }
        if (next_offset == offset) {
            found = 1;
            break;
        }
        if (driver_dma_pool_align_offset(next_offset, alignment, &offset) != 0)
            return -1;
    }
    if (!found || offset > pool->capacity_bytes - size ||
        offset > UINT64_MAX - cpu_base || offset > UINT64_MAX - iova_base)
        return -1;

    uint64_t aligned_cpu = cpu_base + offset;

    void *cpu_address = (void *)(uintptr_t)aligned_cpu;
    uint64_t iova = iova_base + offset;
    uint64_t checked_iova = 0;
    if (driver_dma_iova_for_range(&pool->backing, cpu_address, size,
                                  &checked_iova) != 0 ||
        checked_iova != iova || (iova & (alignment - 1U)))
        return -1;

    uint8_t *bytes = (uint8_t *)cpu_address;
    for (uint64_t i = 0; i < size; ++i) bytes[i] = 0;
    uint64_t allocation_id = pool->next_allocation_id;
    pool->next_allocation_id = allocation_id == UINT64_MAX
        ? 0 : allocation_id + 1U;
    pool->allocations[free_slot] = (driver_dma_pool_allocation_t){
        .offset = offset,
        .length = size,
        .allocation_id = allocation_id,
        .active = 1,
    };
    pool->used_bytes += size;
    *region = (driver_dma_region_t){
        .cpu_address = cpu_address,
        .iova = iova,
        .length = size,
        .allocation_id = allocation_id,
        .pool_generation = pool->generation,
    };
    return 0;
}

static inline int driver_dma_pool_region_is_live(
    const driver_dma_pool_t *pool, const driver_dma_region_t *region) {
    if (!pool || !region || !region->cpu_address || !region->length ||
        !region->allocation_id || !pool->generation ||
        region->pool_generation != pool->generation ||
        pool->backing.object_cap == UINT64_MAX ||
        !pool->backing.cpu_mapped || !pool->backing.dma_mapped ||
        pool->used_bytes > pool->capacity_bytes)
        return -1;
    uintptr_t cpu = (uintptr_t)region->cpu_address;
    if (cpu < pool->backing.virtual_base) return -1;
    uint64_t offset = (uint64_t)(cpu - pool->backing.virtual_base);
    for (uint32_t i = 0; i < DRIVER_DMA_POOL_MAX_REGIONS; ++i) {
        const driver_dma_pool_allocation_t *allocation =
            &pool->allocations[i];
        if (!allocation->active || allocation->allocation_id !=
                                       region->allocation_id)
            continue;
        if (allocation->offset != offset ||
            allocation->length != region->length ||
            offset > UINT64_MAX - pool->backing.iova ||
            pool->backing.iova + offset != region->iova ||
            allocation->length > pool->used_bytes)
            return -1;
        return 0;
    }
    return -1;
}

/* Call only after the device has completed or stopped referencing this region.
 * Releasing a live DMA buffer would let hardware access memory reused by the
 * driver. Exact lease identity prevents stale handles from freeing a later
 * allocation at the same address. */
static inline int driver_dma_pool_free(driver_dma_pool_t *pool,
                                       driver_dma_region_t *region) {
    if (driver_dma_pool_region_is_live(pool, region) != 0) return -1;
    uint64_t offset = (uint64_t)((uintptr_t)region->cpu_address -
                                 pool->backing.virtual_base);
    for (uint32_t i = 0; i < DRIVER_DMA_POOL_MAX_REGIONS; ++i) {
        driver_dma_pool_allocation_t *allocation = &pool->allocations[i];
        if (!allocation->active ||
            allocation->allocation_id != region->allocation_id)
            continue;
        if (allocation->offset != offset ||
            allocation->length != region->length)
            return -1;
        uint8_t *bytes = (uint8_t *)region->cpu_address;
        for (uint64_t j = 0; j < region->length; ++j) bytes[j] = 0;
        pool->used_bytes -= allocation->length;
        *allocation = (driver_dma_pool_allocation_t){0};
        *region = (driver_dma_region_t)DRIVER_DMA_REGION_INITIALIZER;
        return 0;
    }
    return -1;
}

static inline int driver_dma_pool_allows_device_access(
    const driver_dma_pool_t *pool, uint8_t permissions) {
    if (!pool || pool->backing.object_cap == UINT64_MAX ||
        !pool->backing.dma_mapped || !permissions ||
        (permissions & ~(DMA_DEVICE_READ | DMA_DEVICE_WRITE)))
        return 0;
    uint8_t available = 0;
    if (pool->direction == DRIVER_DMA_TO_DEVICE)
        available = DMA_DEVICE_READ;
    else if (pool->direction == DRIVER_DMA_FROM_DEVICE)
        available = DMA_DEVICE_WRITE;
    else if (pool->direction == DRIVER_DMA_BIDIRECTIONAL)
        available = DMA_DEVICE_READ | DMA_DEVICE_WRITE;
    return (available & permissions) == permissions;
}

static inline int driver_dma_pool_contains_cpu_range(
    const driver_dma_pool_t *pool, uintptr_t address, uint64_t length) {
    if (!pool || !address || !length ||
        address < pool->backing.virtual_base)
        return -1;
    uint64_t offset = (uint64_t)(address - pool->backing.virtual_base);
    for (uint32_t i = 0; i < DRIVER_DMA_POOL_MAX_REGIONS; ++i) {
        const driver_dma_pool_allocation_t *allocation =
            &pool->allocations[i];
        if (!allocation->active) continue;
        if (!allocation->allocation_id || !allocation->length ||
            allocation->offset > pool->capacity_bytes ||
            allocation->length > pool->capacity_bytes - allocation->offset)
            return -1;
        if (offset >= allocation->offset) {
            uint64_t within = offset - allocation->offset;
            if (within <= allocation->length &&
                length <= allocation->length - within)
                return 0;
        }
    }
    return -1;
}

static inline int driver_dma_pool_iova_for_range(
    const driver_dma_pool_t *pool, const void *cpu_address,
    uint64_t length, uint64_t *iova_out) {
    if (!pool || !cpu_address || !length || !iova_out ||
        pool->backing.object_cap == UINT64_MAX || !pool->backing.cpu_mapped ||
        !pool->backing.dma_mapped || pool->used_bytes > pool->capacity_bytes)
        return -1;
    if (driver_dma_pool_contains_cpu_range(pool, (uintptr_t)cpu_address,
                                           length) != 0)
        return -1;
    return driver_dma_iova_for_range(&pool->backing, cpu_address, length,
                                     iova_out);
}

static inline int driver_dma_pool_cpu_for_iova(
    const driver_dma_pool_t *pool, uint64_t iova, uint64_t length,
    void **cpu_address_out) {
    if (!pool || !cpu_address_out || !length ||
        pool->backing.object_cap == UINT64_MAX || !pool->backing.cpu_mapped ||
        !pool->backing.dma_mapped || pool->used_bytes > pool->capacity_bytes ||
        iova < pool->backing.iova)
        return -1;
    uint64_t offset = iova - pool->backing.iova;
    uint64_t cpu_base = pool->backing.virtual_base;
    if (offset > UINT64_MAX - cpu_base ||
        driver_dma_pool_contains_cpu_range(pool,
                                           (uintptr_t)(cpu_base + offset),
                                           length) != 0)
        return -1;
    return driver_dma_cpu_for_iova(&pool->backing, iova, length,
                                   cpu_address_out);
}

static inline int driver_dma_pool_copy_bytes(void *destination,
                                             const void *source,
                                             uint64_t length) {
    if (!length) return 0;
    if (!destination || !source) return -1;
    uintptr_t dst = (uintptr_t)destination;
    uintptr_t src = (uintptr_t)source;
    if (length > UINTPTR_MAX - dst || length > UINTPTR_MAX - src)
        return -1;
    if (dst > src && (uint64_t)(dst - src) < length) {
        for (uint64_t i = length; i != 0; --i)
            ((uint8_t *)destination)[i - 1U] = ((const uint8_t *)source)[i - 1U];
    } else {
        for (uint64_t i = 0; i < length; ++i)
            ((uint8_t *)destination)[i] = ((const uint8_t *)source)[i];
    }
    return 0;
}

/* Copy an OUT payload into a DMA-owned lease. The pool must be mapped with
 * device-read permission; the caller retains the lease until the URB completes
 * or the controller has been stopped and drained. */
static inline int driver_dma_pool_stage_to_device(
    driver_dma_pool_t *pool, const void *source, uint64_t length,
    uint64_t alignment, driver_dma_region_t *region) {
    if (!region) return -1;
    *region = (driver_dma_region_t)DRIVER_DMA_REGION_INITIALIZER;
    if (!source ||
        !driver_dma_pool_allows_device_access(pool, DMA_DEVICE_READ) ||
        driver_dma_pool_alloc(pool, length, alignment, region) != 0)
        return -1;
    if (driver_dma_pool_copy_bytes(region->cpu_address, source, length) != 0) {
        (void)driver_dma_pool_free(pool, region);
        return -1;
    }
    return 0;
}

/* Allocate a zeroed IN payload lease. Copy data to the caller only after the
 * HCD reports completion, using driver_dma_pool_complete_from_device(). */
static inline int driver_dma_pool_stage_from_device(
    driver_dma_pool_t *pool, uint64_t length, uint64_t alignment,
    driver_dma_region_t *region) {
    if (!region) return -1;
    *region = (driver_dma_region_t)DRIVER_DMA_REGION_INITIALIZER;
    if (!driver_dma_pool_allows_device_access(pool, DMA_DEVICE_WRITE))
        return -1;
    return driver_dma_pool_alloc(pool, length, alignment, region);
}

/* Finish an IN request: validate its live lease and actual byte count, copy
 * only completed bytes back, then zero and release the DMA region. */
static inline int driver_dma_pool_complete_from_device(
    driver_dma_pool_t *pool, void *destination, uint64_t actual_length,
    driver_dma_region_t *region) {
    if (!driver_dma_pool_allows_device_access(pool, DMA_DEVICE_WRITE) ||
        !region || actual_length > region->length ||
        (actual_length && !destination) ||
        driver_dma_pool_region_is_live(pool, region) != 0)
        return -1;
    if (driver_dma_pool_copy_bytes(destination, region->cpu_address,
                                   actual_length) != 0)
        return -1;
    return driver_dma_pool_free(pool, region);
}

static inline int driver_dma_pool_destroy(uint64_t device_cap,
                                          driver_dma_pool_t *pool) {
    if (!pool || pool->backing.object_cap == UINT64_MAX ||
        driver_dma_buffer_destroy(device_cap, &pool->backing) != 0)
        return -1;
    uint64_t next_generation = pool->generation == UINT64_MAX
        ? 0 : pool->generation + 1U;
    driver_dma_pool_reset(pool, next_generation);
    return 0;
}

#endif
