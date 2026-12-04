#ifndef KERNEL_USER_SPDK_OS_DMA_H
#define KERNEL_USER_SPDK_OS_DMA_H

/* Device-scoped DMA arena used by the SPDK OS env backend.
 * Every allocation is backed by a kernel MemoryObject and mapped only into
 * the configured device's IOMMU domain. This deliberately does not expose a
 * process-independent physical address. */

#include <stdint.h>

#include "driver_dma.h"

#define SPDK_OS_DMA_ARENA_SLOTS 64U

typedef struct {
    driver_dma_buffer_t mapping;
    uint64_t requested_bytes;
    uint32_t active;
} spdk_os_dma_slot_t;

typedef struct {
    uint64_t broker_cap;
    uint64_t device_cap;
    uint64_t virtual_base;
    uint64_t virtual_bytes;
    uint8_t address_bits;
    uint8_t initialized;
    uint16_t reserved;
    uint32_t lock;
    spdk_os_dma_slot_t slots[SPDK_OS_DMA_ARENA_SLOTS];
} spdk_os_dma_arena_t;

/* Reserve a page-aligned virtual range for DMA MemoryObjects. The broker and
 * device capabilities must belong to this process; the kernel enforces both. */
int spdk_os_dma_arena_init(spdk_os_dma_arena_t *arena,
                              uint64_t broker_cap, uint64_t device_cap,
                              uint64_t virtual_base, uint64_t virtual_bytes,
                              uint8_t address_bits);

/* Allocate a zeroed, bidirectional DMA buffer. `alignment` must be a power of
 * two; device-visible memory is page-aligned even if a smaller value is given. */
int spdk_os_dma_alloc(spdk_os_dma_arena_t *arena, uint64_t bytes,
                         uint64_t alignment, void **virtual_address_out,
                         uint64_t *iova_out);

/* Translate only spans wholly contained in an active arena allocation. */
int spdk_os_dma_vtophys(spdk_os_dma_arena_t *arena,
                           const void *virtual_address, uint64_t bytes,
                           uint64_t *iova_out, uint64_t *contiguous_out);

/* Free the exact base pointer returned by spdk_os_dma_alloc(). */
int spdk_os_dma_free(spdk_os_dma_arena_t *arena,
                        void *virtual_address);

/* Revoke every remaining device mapping and CPU mapping. Fails closed and
 * leaves an allocation tracked when the kernel cannot revoke its capability. */
int spdk_os_dma_arena_fini(spdk_os_dma_arena_t *arena);

#endif
