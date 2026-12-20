#ifndef KERNEL_USER_DRIVER_DMA_H
#define KERNEL_USER_DRIVER_DMA_H

/* Reusable capability-backed DMA buffers for isolated drivers.
 * The caller supplies an unused, page-aligned CPU virtual range. The kernel
 * allocates physical pages from the caller's Memory Broker quota and chooses
 * an IOVA inside the device's VT-d domain. Initialize each buffer with
 * driver_dma_buffer_init() before its first create call. */

#include "../include/abi/syscall.h"

#define DRIVER_DMA_PAGE_SIZE 4096ULL
#define DRIVER_DMA_BUFFER_INITIALIZER { .object_cap = UINT64_MAX }

typedef enum {
    /* The device reads the mapped pages; the CPU prepares the payload. */
    DRIVER_DMA_TO_DEVICE = 1,
    /* The device writes the mapped pages; the CPU consumes the payload. */
    DRIVER_DMA_FROM_DEVICE = 2,
    DRIVER_DMA_BIDIRECTIONAL = 3
} driver_dma_direction_t;

typedef struct {
    uint64_t object_cap;
    uint64_t device_cap;
    uint64_t virtual_base;
    uint64_t iova;
    uint64_t pages;
    uint64_t alignment_pages;
    uint64_t dma_offset_pages;
    uint64_t dma_pages;
    uint32_t cpu_map_flags;
    uint32_t cpu_mapped;
    uint32_t dma_mapped;
} driver_dma_buffer_t;

static inline void driver_dma_buffer_init(driver_dma_buffer_t *buffer) {
    if (buffer) *buffer = (driver_dma_buffer_t)DRIVER_DMA_BUFFER_INITIALIZER;
}

/* Prepare a broker-backed buffer and CPU mapping without exposing it to the
 * device yet. Callers can initialize or copy the pages before map_ex() grants
 * the device an IOMMU mapping. */
static inline int driver_dma_buffer_create_cpu_ex(
    uint64_t broker_cap, uint64_t device_cap, uint64_t virtual_base,
    uint64_t object_pages, uint64_t alignment_pages,
    uint64_t dma_offset_pages, uint64_t dma_pages,
    uint32_t cpu_map_flags, driver_dma_buffer_t *buffer) {
    if (!buffer || buffer->object_cap != UINT64_MAX ||
        virtual_base < DRIVER_DMA_PAGE_SIZE ||
        (virtual_base & (DRIVER_DMA_PAGE_SIZE - 1)) ||
        !object_pages || !alignment_pages || alignment_pages > 512U ||
        (alignment_pages & (alignment_pages - 1U)) || !dma_pages ||
        dma_offset_pages > object_pages ||
        dma_pages > object_pages - dma_offset_pages ||
        (cpu_map_flags & ~(MEMOBJ_MAP_WRITE | MEMOBJ_MAP_HUGE)) ||
        object_pages > (UINT64_MAX - virtual_base) / DRIVER_DMA_PAGE_SIZE)
        return -1;
    uint64_t cap = alignment_pages == 1
        ? syscall2(SYS_MEMOBJ_CREATE, broker_cap, object_pages)
        : syscall3(SYS_MEMOBJ_CREATE_ALIGNED, broker_cap, object_pages,
                   alignment_pages);
        if (cap == UINT64_MAX) return -1;
    buffer->object_cap = cap;
    buffer->device_cap = device_cap;
    buffer->virtual_base = virtual_base;
    buffer->pages = object_pages;
    buffer->alignment_pages = alignment_pages;
    buffer->dma_offset_pages = dma_offset_pages;
    buffer->dma_pages = dma_pages;
    buffer->cpu_map_flags = cpu_map_flags;
    uint64_t map_result = syscall3(SYS_MEMOBJ_MAP, cap, virtual_base,
                                   cpu_map_flags);
        if (map_result != 0) {
        if (syscall2(SYS_CAP_REVOKE, cap,
                     CAP_READ | CAP_WRITE | CAP_GRANT) == 0)
            *buffer = (driver_dma_buffer_t){ .object_cap = UINT64_MAX };
        return -1;
    }
    buffer->cpu_mapped = 1;
    return 0;
}

/* Install the device mapping only after CPU-side initialization is complete.
 * The CPU alias is removed while the kernel establishes the exclusive DMA
 * lease, then restored only for the device-owning driver group. */
static inline int driver_dma_buffer_map_ex(
    driver_dma_buffer_t *buffer, uint64_t device_cap,
    uint8_t dma_permissions, uint8_t dma_address_bits) {
    if (!buffer || buffer->object_cap == UINT64_MAX ||
        buffer->device_cap != device_cap || !buffer->cpu_mapped ||
        buffer->dma_mapped || !buffer->pages ||
        !buffer->alignment_pages || buffer->alignment_pages > 512U ||
        (buffer->alignment_pages & (buffer->alignment_pages - 1U)) ||
        !buffer->dma_pages || buffer->dma_offset_pages > buffer->pages ||
        buffer->dma_pages > buffer->pages - buffer->dma_offset_pages ||
        !dma_permissions ||
        (dma_permissions & ~(DMA_DEVICE_READ | DMA_DEVICE_WRITE)) ||
        dma_address_bits < 32 || dma_address_bits > 48)
        return -1;
    uint8_t alignment_log2 = 0;
    for (uint64_t value = buffer->alignment_pages; value > 1U;
         value >>= 1)
        ++alignment_log2;
    uint64_t packed_iova_options = (uint64_t)dma_address_bits |
                                    ((uint64_t)alignment_log2 << 8);
    if (syscall2(SYS_MEMOBJ_UNMAP, buffer->object_cap,
                 buffer->virtual_base) != 0)
        return -1;
    buffer->cpu_mapped = 0;
    uint64_t iova = syscall6(SYS_DMA_MAP_AUTO_ALIGNED, device_cap,
                             buffer->object_cap, buffer->dma_offset_pages,
                             buffer->dma_pages, dma_permissions,
                             packed_iova_options);
    if (iova == UINT64_MAX) {
        if (syscall3(SYS_MEMOBJ_MAP, buffer->object_cap,
                     buffer->virtual_base, buffer->cpu_map_flags) == 0)
            buffer->cpu_mapped = 1;
        return -1;
    }
    buffer->iova = iova;
    buffer->dma_mapped = 1;
    if (syscall3(SYS_MEMOBJ_MAP, buffer->object_cap,
                 buffer->virtual_base, buffer->cpu_map_flags) != 0) {
        if (syscall3(SYS_DMA_UNMAP, device_cap, iova,
                     buffer->dma_pages) == 0) {
            buffer->dma_mapped = 0;
            buffer->iova = 0;
            if (syscall3(SYS_MEMOBJ_MAP, buffer->object_cap,
                         buffer->virtual_base,
                         buffer->cpu_map_flags) == 0)
                buffer->cpu_mapped = 1;
        } else if (syscall2(SYS_CAP_REVOKE, buffer->object_cap,
                            CAP_READ | CAP_WRITE | CAP_GRANT) == 0) {
            *buffer = (driver_dma_buffer_t)DRIVER_DMA_BUFFER_INITIALIZER;
        }
        return -1;
    }
    buffer->cpu_mapped = 1;
    return 0;
}

static inline int driver_dma_buffer_create_ex(
    uint64_t broker_cap, uint64_t device_cap, uint64_t virtual_base,
    uint64_t object_pages, uint64_t alignment_pages,
    uint64_t dma_offset_pages, uint64_t dma_pages,
    uint32_t cpu_map_flags, uint8_t dma_permissions,
    uint8_t dma_address_bits, driver_dma_buffer_t *buffer) {
    if (!buffer || buffer->object_cap != UINT64_MAX || !dma_permissions ||
        (dma_permissions & ~(DMA_DEVICE_READ | DMA_DEVICE_WRITE)) ||
        dma_address_bits < 32 || dma_address_bits > 48)
        return -1;
    if (driver_dma_buffer_create_cpu_ex(
            broker_cap, device_cap, virtual_base, object_pages,
            alignment_pages, dma_offset_pages, dma_pages, cpu_map_flags,
            buffer) != 0)
        return -1;
    if (driver_dma_buffer_map_ex(buffer, device_cap, dma_permissions,
                                 dma_address_bits) != 0) {
        if (syscall2(SYS_CAP_REVOKE, buffer->object_cap,
                     CAP_READ | CAP_WRITE | CAP_GRANT) == 0)
            *buffer = (driver_dma_buffer_t){ .object_cap = UINT64_MAX };
        return -1;
    }
    return 0;
}

/* Prefer this direction-based entry point for device buffers. It translates
 * the transfer direction into the narrowest IOMMU permissions and keeps the
 * explicit permissions API above for descriptors shared in both directions. */
static inline int driver_dma_buffer_create_direction_ex(
    uint64_t broker_cap, uint64_t device_cap, uint64_t virtual_base,
    uint64_t object_pages, uint64_t alignment_pages,
    uint64_t dma_offset_pages, uint64_t dma_pages,
    uint32_t cpu_map_flags, driver_dma_direction_t direction,
    uint8_t dma_address_bits, driver_dma_buffer_t *buffer) {
    uint8_t dma_permissions;
    switch (direction) {
    case DRIVER_DMA_TO_DEVICE:
        dma_permissions = DMA_DEVICE_READ;
        break;
    case DRIVER_DMA_FROM_DEVICE:
        dma_permissions = DMA_DEVICE_WRITE;
        break;
    case DRIVER_DMA_BIDIRECTIONAL:
        dma_permissions = DMA_DEVICE_READ | DMA_DEVICE_WRITE;
        break;
    default:
        return -1;
    }
    return driver_dma_buffer_create_ex(
        broker_cap, device_cap, virtual_base, object_pages, alignment_pages,
        dma_offset_pages, dma_pages, cpu_map_flags, dma_permissions,
        dma_address_bits, buffer);
}

static inline int driver_dma_buffer_map_direction_ex(
    driver_dma_buffer_t *buffer, uint64_t device_cap,
    driver_dma_direction_t direction, uint8_t dma_address_bits) {
    uint8_t dma_permissions;
    switch (direction) {
    case DRIVER_DMA_TO_DEVICE:
        dma_permissions = DMA_DEVICE_READ;
        break;
    case DRIVER_DMA_FROM_DEVICE:
        dma_permissions = DMA_DEVICE_WRITE;
        break;
    case DRIVER_DMA_BIDIRECTIONAL:
        dma_permissions = DMA_DEVICE_READ | DMA_DEVICE_WRITE;
        break;
    default:
        return -1;
    }
    return driver_dma_buffer_map_ex(
        buffer, device_cap, dma_permissions, dma_address_bits);
}

/* Permanently seal this MemoryObject object against CPU and device writes.
 * Call after the writable CPU alias is removed, with a live read-only CPU map
 * and an active DMA lease owned by this driver group. The object-level kernel
 * seal blocks writes through every capability, including independent caps. */
static inline int driver_dma_buffer_seal_writes(
    const driver_dma_buffer_t *buffer) {
    if (!buffer || buffer->object_cap == UINT64_MAX || !buffer->cpu_mapped ||
        !buffer->dma_mapped ||
        (buffer->cpu_map_flags & MEMOBJ_MAP_WRITE) != 0U)
        return -1;
    return syscall1(SYS_MEMOBJ_SEAL_WRITES, buffer->object_cap) == 0 ? 0 : -1;
}

static inline int driver_dma_buffer_create(
    uint64_t broker_cap, uint64_t device_cap, uint64_t virtual_base,
    uint64_t pages, uint32_t cpu_map_flags, uint8_t dma_permissions,
    uint8_t dma_address_bits, driver_dma_buffer_t *buffer) {
    return driver_dma_buffer_create_ex(
        broker_cap, device_cap, virtual_base, pages, 1, 0, pages,
        cpu_map_flags, dma_permissions, dma_address_bits, buffer);
}

/* Capability revocation synchronously removes any DMA leases derived from this
 * MemoryObject. If an explicit unmap fails, use that stronger revocation path;
 * preserve state only if the kernel cannot revoke the capability. */
static inline int driver_dma_buffer_destroy(uint64_t device_cap,
                                            driver_dma_buffer_t *buffer) {
    if (!buffer || buffer->object_cap == UINT64_MAX || !buffer->pages ||
        device_cap != buffer->device_cap)
        return -1;
    if (buffer->dma_mapped) {
        if (syscall3(SYS_DMA_UNMAP, buffer->device_cap, buffer->iova,
                     buffer->dma_pages) != 0) {
            if (syscall2(SYS_CAP_REVOKE, buffer->object_cap,
                         CAP_READ | CAP_WRITE | CAP_GRANT) != 0)
                return -1;
            *buffer = (driver_dma_buffer_t)DRIVER_DMA_BUFFER_INITIALIZER;
            return 0;
        }
        buffer->dma_mapped = 0;
    }
    if (buffer->cpu_mapped) {
        if (syscall2(SYS_MEMOBJ_UNMAP, buffer->object_cap,
                     buffer->virtual_base) != 0) {
            if (syscall2(SYS_CAP_REVOKE, buffer->object_cap,
                         CAP_READ | CAP_WRITE | CAP_GRANT) != 0)
                return -1;
            *buffer = (driver_dma_buffer_t)DRIVER_DMA_BUFFER_INITIALIZER;
            return 0;
        }
        buffer->cpu_mapped = 0;
    }
        if (syscall2(SYS_CAP_REVOKE, buffer->object_cap,
                 CAP_READ | CAP_WRITE | CAP_GRANT) != 0)
        return -1;
    *buffer = (driver_dma_buffer_t)DRIVER_DMA_BUFFER_INITIALIZER;
    return 0;
}

/* Convert only a CPU span wholly inside this buffer's device-mapped subrange.
 * Never derive a DMA address from an arbitrary CPU pointer. */
static inline int driver_dma_iova_for_range(
    const driver_dma_buffer_t *buffer, const void *virtual_address,
    uint64_t length, uint64_t *iova_out) {
    if (!buffer || !virtual_address || !length || !iova_out ||
        buffer->object_cap == UINT64_MAX || !buffer->cpu_mapped ||
        !buffer->dma_mapped || !buffer->dma_pages ||
        buffer->pages > UINT64_MAX / DRIVER_DMA_PAGE_SIZE ||
        buffer->dma_offset_pages > buffer->pages ||
        buffer->dma_pages > buffer->pages - buffer->dma_offset_pages)
        return -1;

    uint64_t span_offset = buffer->dma_offset_pages * DRIVER_DMA_PAGE_SIZE;
    uint64_t span_bytes = buffer->dma_pages * DRIVER_DMA_PAGE_SIZE;
    if (span_offset > UINT64_MAX - buffer->virtual_base ||
        span_bytes > UINT64_MAX - buffer->virtual_base - span_offset ||
        span_bytes > UINT64_MAX - buffer->iova)
        return -1;
    uint64_t span_base = buffer->virtual_base + span_offset;
    uintptr_t address = (uintptr_t)virtual_address;
    if (address < span_base) return -1;
    uint64_t offset = (uint64_t)(address - span_base);
    if (offset > span_bytes || length > span_bytes - offset ||
        offset > UINT64_MAX - buffer->iova)
        return -1;
    *iova_out = buffer->iova + offset;
    return 0;
}

/* Resolve only a device address wholly inside the same live DMA subrange. */
static inline int driver_dma_cpu_for_iova(
    const driver_dma_buffer_t *buffer, uint64_t iova, uint64_t length,
    void **virtual_address_out) {
    if (!buffer || !virtual_address_out || !length ||
        buffer->object_cap == UINT64_MAX || !buffer->cpu_mapped ||
        !buffer->dma_mapped || !buffer->dma_pages ||
        buffer->pages > UINT64_MAX / DRIVER_DMA_PAGE_SIZE ||
        buffer->dma_offset_pages > buffer->pages ||
        buffer->dma_pages > buffer->pages - buffer->dma_offset_pages)
        return -1;

    uint64_t span_offset = buffer->dma_offset_pages * DRIVER_DMA_PAGE_SIZE;
    uint64_t span_bytes = buffer->dma_pages * DRIVER_DMA_PAGE_SIZE;
    if (span_offset > UINT64_MAX - buffer->virtual_base ||
        span_bytes > UINT64_MAX - buffer->virtual_base - span_offset ||
        span_bytes > UINT64_MAX - buffer->iova || iova < buffer->iova)
        return -1;
    uint64_t offset = iova - buffer->iova;
    if (offset > span_bytes || length > span_bytes - offset ||
        offset > UINT64_MAX - buffer->virtual_base - span_offset)
        return -1;
    *virtual_address_out = (void *)(uintptr_t)(
        buffer->virtual_base + span_offset + offset);
    return 0;
}

#endif
