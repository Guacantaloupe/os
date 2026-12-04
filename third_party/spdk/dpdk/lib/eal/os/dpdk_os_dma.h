/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef DPDK_OS_DMA_H
#define DPDK_OS_DMA_H

#include <stdint.h>
#include "driver_dma.h"

#define RTE_OS_DMA_ARENA_SLOTS 64U
#define RTE_OS_DMA_PAGE_SIZE 4096ULL
#define RTE_OS_DMA_MAX_ALIGNMENT (2ULL * 1024ULL * 1024ULL)
#define RTE_OS_DMA_ARENA_INITIALIZER {0}
#define RTE_OS_DMA_MAX_MAP_LEASES 64U

typedef struct {
	driver_dma_buffer_t mapping;
	uint64_t requested_bytes;
	uint32_t state;
	uint32_t users;
	uint32_t map_leases;
} rte_os_dma_slot_t;

typedef struct {
	uint64_t address;
	uint64_t iova;
	uint64_t length;
	uint32_t slot;
	uint32_t references;
} rte_os_dma_lease_t;

typedef struct rte_os_dma_arena {
	uint64_t broker_cap;
	uint64_t device_cap;
	uint64_t virtual_base;
	uint64_t virtual_size;
	uint64_t address_bits;
	uint32_t lock;
	uint32_t initialized;
	rte_os_dma_slot_t slots[RTE_OS_DMA_ARENA_SLOTS];
	rte_os_dma_lease_t leases[RTE_OS_DMA_MAX_MAP_LEASES];
} rte_os_dma_arena_t;

/* Zero-initialize with RTE_OS_DMA_ARENA_INITIALIZER before first init.
 * The caller must stop allocator users before fini. */
int rte_os_dma_arena_init(rte_os_dma_arena_t *arena,
			     uint64_t broker_cap, uint64_t device_cap,
			     uint64_t virtual_base, uint64_t virtual_size,
			     uint8_t address_bits);
int rte_os_dma_alloc(rte_os_dma_arena_t *arena, uint64_t size,
			uint64_t alignment, driver_dma_direction_t direction,
			void **virtual_address, uint64_t *iova);
int rte_os_dma_free(rte_os_dma_arena_t *arena, void *address);
int rte_os_dma_iova(rte_os_dma_arena_t *arena, const void *address,
		       uint64_t length, uint64_t *iova_out);
/* DPDK PMD dma_map callbacks may acknowledge only ranges already mapped by
 * this arena, with the exact kernel-assigned IOVA. */
int rte_os_dma_map_lease(rte_os_dma_arena_t *arena, void *address,
			    uint64_t iova, uint64_t length);
int rte_os_dma_unmap_lease(rte_os_dma_arena_t *arena, void *address,
			      uint64_t iova, uint64_t length);
int rte_os_dma_allocation_has_leases(rte_os_dma_arena_t *arena,
					void *address);
int rte_os_dma_arena_has_leases(rte_os_dma_arena_t *arena);
int rte_os_dma_arena_fini(rte_os_dma_arena_t *arena);

#endif
