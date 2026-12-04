/* SPDX-License-Identifier: BSD-3-Clause */
#include "dpdk_os_dma.h"

#include <limits.h>
#include <string.h>

#include <eal_export.h>

#define SLOT_FREE 0U
#define SLOT_RESERVED 1U
#define SLOT_ACTIVE 2U
#define SLOT_RELEASING 3U
#define SLOT_RECOVERY 4U

static void arena_lock(rte_os_dma_arena_t *arena) {
	while (__atomic_exchange_n(&arena->lock, 1U, __ATOMIC_ACQUIRE)) {
#if defined(__x86_64__)
		__asm__ volatile("pause" ::: "memory");
#elif defined(__aarch64__)
		__asm__ volatile("yield" ::: "memory");
#endif
	}
}

static void arena_unlock(rte_os_dma_arena_t *arena) {
	__atomic_store_n(&arena->lock, 0U, __ATOMIC_RELEASE);
}

static int align_up(uint64_t value, uint64_t alignment, uint64_t *out) {
	uint64_t mask = alignment - 1U;
	if (value > UINT64_MAX - mask) return -1;
	*out = (value + mask) & ~mask;
	return 0;
}

static int find_virtual_range(rte_os_dma_arena_t *arena, uint64_t bytes,
			      uint64_t alignment, uint64_t *base_out) {
	uint64_t limit = arena->virtual_base + arena->virtual_size;
	uint64_t candidate;
	if (align_up(arena->virtual_base, alignment, &candidate) != 0) return -1;
	for (uint32_t attempt = 0; attempt <= RTE_OS_DMA_ARENA_SLOTS; ++attempt) {
		if (candidate > limit || bytes > limit - candidate) return -1;
		uint64_t next = candidate;
		int collision = 0;
		for (uint32_t i = 0; i < RTE_OS_DMA_ARENA_SLOTS; ++i) {
			rte_os_dma_slot_t *slot = &arena->slots[i];
			if (slot->state == SLOT_FREE) continue;
			uint64_t span = slot->mapping.pages * RTE_OS_DMA_PAGE_SIZE;
			uint64_t end = slot->mapping.virtual_base + span;
			if (candidate < end && slot->mapping.virtual_base < candidate + bytes) {
				if (end > next) next = end;
				collision = 1;
			}
		}
		if (!collision) {
			*base_out = candidate;
			return 0;
		}
		if (align_up(next, alignment, &candidate) != 0) return -1;
	}
	return -1;
}

RTE_EXPORT_SYMBOL(rte_os_dma_arena_init)
int
rte_os_dma_arena_init(rte_os_dma_arena_t *arena, uint64_t broker_cap,
			 uint64_t device_cap, uint64_t virtual_base,
			 uint64_t virtual_size, uint8_t address_bits)
{
	if (!arena || arena->initialized || broker_cap >= CAP_HANDLE_LIMIT ||
	    device_cap >= CAP_HANDLE_LIMIT || virtual_base < RTE_OS_DMA_PAGE_SIZE ||
	    (virtual_base & (RTE_OS_DMA_PAGE_SIZE - 1U)) || !virtual_size ||
	    (virtual_size & (RTE_OS_DMA_PAGE_SIZE - 1U)) ||
	    virtual_size > UINT64_MAX - virtual_base ||
	    address_bits < 32U || address_bits > 48U) return -1;
	memset(arena, 0, sizeof(*arena));
	arena->broker_cap = broker_cap;
	arena->device_cap = device_cap;
	arena->virtual_base = virtual_base;
	arena->virtual_size = virtual_size;
	arena->address_bits = address_bits;
	for (uint32_t i = 0; i < RTE_OS_DMA_ARENA_SLOTS; ++i)
		driver_dma_buffer_init(&arena->slots[i].mapping);
	arena->initialized = 1;
	return 0;
}

RTE_EXPORT_SYMBOL(rte_os_dma_alloc)
int
rte_os_dma_alloc(rte_os_dma_arena_t *arena, uint64_t size,
		    uint64_t alignment, driver_dma_direction_t direction,
		    void **virtual_address, uint64_t *iova)
{
	if (!arena || !arena->initialized || !size || !virtual_address || !iova)
		return -1;
	if (alignment < RTE_OS_DMA_PAGE_SIZE) alignment = RTE_OS_DMA_PAGE_SIZE;
	if (alignment > RTE_OS_DMA_MAX_ALIGNMENT ||
	    (alignment & (alignment - 1U)) ||
	    size > UINT64_MAX - (RTE_OS_DMA_PAGE_SIZE - 1U)) return -1;
	uint64_t span = (size + RTE_OS_DMA_PAGE_SIZE - 1U) &
		~(RTE_OS_DMA_PAGE_SIZE - 1U);
	uint64_t pages = span / RTE_OS_DMA_PAGE_SIZE;
	uint64_t alignment_pages = alignment / RTE_OS_DMA_PAGE_SIZE;
	uint64_t base = 0;
	arena_lock(arena);
	uint32_t slot_index = RTE_OS_DMA_ARENA_SLOTS;
	for (uint32_t i = 0; i < RTE_OS_DMA_ARENA_SLOTS; ++i)
		if (arena->slots[i].state == SLOT_FREE) { slot_index = i; break; }
	if (slot_index == RTE_OS_DMA_ARENA_SLOTS ||
	    find_virtual_range(arena, span, alignment, &base) != 0) {
		arena_unlock(arena);
		return -1;
	}
	rte_os_dma_slot_t *slot = &arena->slots[slot_index];
	slot->state = SLOT_RESERVED; /* Reserve range during kernel calls. */
	slot->requested_bytes = size;
	slot->mapping.virtual_base = base;
	slot->mapping.pages = pages;
	arena_unlock(arena);

	driver_dma_buffer_t mapping;
	driver_dma_buffer_init(&mapping);
	if (driver_dma_buffer_create_direction_ex(
			arena->broker_cap, arena->device_cap, base, pages,
			alignment_pages, 0, pages, MEMOBJ_MAP_WRITE, direction,
			(uint8_t)arena->address_bits, &mapping) != 0) {
		arena_lock(arena);
		if (mapping.object_cap != UINT64_MAX) {
			slot->mapping = mapping; /* Keep an unrevokeable partial lease. */
			slot->state = SLOT_RECOVERY;
		} else {
			memset(slot, 0, sizeof(*slot));
			driver_dma_buffer_init(&slot->mapping);
		}
		arena_unlock(arena);
		return -1;
	}
	uint64_t result_iova;
	if (driver_dma_iova_for_range(&mapping,
				      (const void *)(uintptr_t)base, size,
				      &result_iova) != 0) {
		if (driver_dma_buffer_destroy(arena->device_cap,
					      &mapping) != 0) {
			arena_lock(arena);
			slot->mapping = mapping;
			slot->state = SLOT_RECOVERY;
			arena_unlock(arena);
			return -1;
		}
		arena_lock(arena);
		memset(slot, 0, sizeof(*slot));
		driver_dma_buffer_init(&slot->mapping);
		arena_unlock(arena);
		return -1;
	}
	arena_lock(arena);
	slot->mapping = mapping;
	slot->state = SLOT_ACTIVE;
	arena_unlock(arena);
	*virtual_address = (void *)(uintptr_t)base;
	*iova = result_iova;
	return 0;
}

RTE_EXPORT_SYMBOL(rte_os_dma_free)
int
rte_os_dma_free(rte_os_dma_arena_t *arena, void *address)
{
	if (!arena || !arena->initialized || !address) return -1;
	arena_lock(arena);
	rte_os_dma_slot_t *slot = NULL;
	for (uint32_t i = 0; i < RTE_OS_DMA_ARENA_SLOTS; ++i)
		if ((arena->slots[i].state == SLOT_ACTIVE ||
		     arena->slots[i].state == SLOT_RECOVERY) &&
		    arena->slots[i].mapping.virtual_base == (uint64_t)(uintptr_t)address) {
			slot = &arena->slots[i];
			if (slot->users != 0U || slot->map_leases != 0U) {
				slot = NULL;
				break;
			}
			slot->state = SLOT_RELEASING;
			break;
		}
	arena_unlock(arena);
	if (!slot || driver_dma_buffer_destroy(arena->device_cap,
						      &slot->mapping) != 0) {
		if (slot) {
			arena_lock(arena);
				slot->state = SLOT_RECOVERY;
			arena_unlock(arena);
		}
		return -1;
	}
	arena_lock(arena);
	memset(slot, 0, sizeof(*slot));
	driver_dma_buffer_init(&slot->mapping);
	arena_unlock(arena);
	return 0;
}

RTE_EXPORT_SYMBOL(rte_os_dma_iova)
int
rte_os_dma_iova(rte_os_dma_arena_t *arena, const void *address,
		   uint64_t length, uint64_t *iova_out)
{
	if (!arena || !arena->initialized || !address || !length || !iova_out)
		return -1;
	arena_lock(arena);
	int result = -1;
	for (uint32_t i = 0; i < RTE_OS_DMA_ARENA_SLOTS; ++i) {
		rte_os_dma_slot_t *slot = &arena->slots[i];
		if (slot->state != SLOT_ACTIVE ||
		    length > UINT64_MAX - (uint64_t)(uintptr_t)address ||
		    (uint64_t)(uintptr_t)address < slot->mapping.virtual_base ||
		    (uint64_t)(uintptr_t)address + length >
		    slot->mapping.virtual_base + slot->mapping.pages * RTE_OS_DMA_PAGE_SIZE)
			continue;
		++slot->users;
		arena_unlock(arena);
		result = driver_dma_iova_for_range(&slot->mapping, address, length,
						   iova_out);
		arena_lock(arena);
		--slot->users;
		break;
	}
	arena_unlock(arena);
	return result;
}

RTE_EXPORT_SYMBOL(rte_os_dma_map_lease)
int
rte_os_dma_map_lease(rte_os_dma_arena_t *arena, void *address,
			uint64_t iova, uint64_t length)
{
	if (!arena || !arena->initialized || !address || !length ||
	    ((uint64_t)(uintptr_t)address & (RTE_OS_DMA_PAGE_SIZE - 1U)) ||
	    (iova & (RTE_OS_DMA_PAGE_SIZE - 1U)) ||
	    (length & (RTE_OS_DMA_PAGE_SIZE - 1U)) ||
	    length > UINT64_MAX - (uint64_t)(uintptr_t)address)
		return -1;

	arena_lock(arena);
	uint32_t slot_index = RTE_OS_DMA_ARENA_SLOTS;
	uint64_t expected_iova = 0;
	for (uint32_t i = 0; i < RTE_OS_DMA_ARENA_SLOTS; ++i) {
		rte_os_dma_slot_t *slot = &arena->slots[i];
		if (slot->state == SLOT_ACTIVE &&
		    driver_dma_iova_for_range(&slot->mapping, address, length,
					      &expected_iova) == 0) {
			slot_index = i;
			break;
		}
	}
	if (slot_index == RTE_OS_DMA_ARENA_SLOTS || expected_iova != iova) {
		arena_unlock(arena);
		return -1;
	}

	uint32_t free_lease = RTE_OS_DMA_MAX_MAP_LEASES;
	for (uint32_t i = 0; i < RTE_OS_DMA_MAX_MAP_LEASES; ++i) {
		rte_os_dma_lease_t *lease = &arena->leases[i];
		if (!lease->references) {
			if (free_lease == RTE_OS_DMA_MAX_MAP_LEASES) free_lease = i;
			continue;
		}
		if (lease->address == (uint64_t)(uintptr_t)address &&
		    lease->iova == iova && lease->length == length &&
		    lease->slot == slot_index) {
			if (lease->references == UINT32_MAX ||
			    arena->slots[slot_index].map_leases == UINT32_MAX) {
				arena_unlock(arena);
				return -1;
			}
			++lease->references;
			++arena->slots[slot_index].map_leases;
			arena_unlock(arena);
			return 0;
		}
	}
	if (free_lease == RTE_OS_DMA_MAX_MAP_LEASES ||
	    arena->slots[slot_index].map_leases == UINT32_MAX) {
		arena_unlock(arena);
		return -1;
	}
	arena->leases[free_lease] = (rte_os_dma_lease_t){
		.address = (uint64_t)(uintptr_t)address,
		.iova = iova,
		.length = length,
		.slot = slot_index,
		.references = 1U,
	};
	++arena->slots[slot_index].map_leases;
	arena_unlock(arena);
	return 0;
}

RTE_EXPORT_SYMBOL(rte_os_dma_unmap_lease)
int
rte_os_dma_unmap_lease(rte_os_dma_arena_t *arena, void *address,
			  uint64_t iova, uint64_t length)
{
	if (!arena || !arena->initialized || !address || !length) return -1;
	arena_lock(arena);
	for (uint32_t i = 0; i < RTE_OS_DMA_MAX_MAP_LEASES; ++i) {
		rte_os_dma_lease_t *lease = &arena->leases[i];
		if (!lease->references ||
		    lease->address != (uint64_t)(uintptr_t)address ||
		    lease->iova != iova || lease->length != length ||
		    lease->slot >= RTE_OS_DMA_ARENA_SLOTS)
			continue;
		if (arena->slots[lease->slot].map_leases == 0U) {
			arena_unlock(arena);
			return -1;
		}
		--lease->references;
		--arena->slots[lease->slot].map_leases;
		if (!lease->references) memset(lease, 0, sizeof(*lease));
		arena_unlock(arena);
		return 0;
	}
	arena_unlock(arena);
	return -1;
}

RTE_EXPORT_SYMBOL(rte_os_dma_allocation_has_leases)
int
rte_os_dma_allocation_has_leases(rte_os_dma_arena_t *arena,
				    void *address)
{
	if (!arena || !arena->initialized || !address) return -1;
	arena_lock(arena);
	for (uint32_t i = 0; i < RTE_OS_DMA_ARENA_SLOTS; ++i) {
		rte_os_dma_slot_t *slot = &arena->slots[i];
		if ((slot->state == SLOT_ACTIVE || slot->state == SLOT_RECOVERY) &&
		    slot->mapping.virtual_base == (uint64_t)(uintptr_t)address) {
			int result = slot->map_leases != 0U;
			arena_unlock(arena);
			return result;
		}
	}
	arena_unlock(arena);
	return -1;
}

RTE_EXPORT_SYMBOL(rte_os_dma_arena_has_leases)
int
rte_os_dma_arena_has_leases(rte_os_dma_arena_t *arena)
{
	if (!arena || !arena->initialized) return -1;
	arena_lock(arena);
	for (uint32_t i = 0; i < RTE_OS_DMA_ARENA_SLOTS; ++i) {
		if (arena->slots[i].map_leases != 0U) {
			arena_unlock(arena);
			return 1;
		}
	}
	arena_unlock(arena);
	return 0;
}

RTE_EXPORT_SYMBOL(rte_os_dma_arena_fini)
int
rte_os_dma_arena_fini(rte_os_dma_arena_t *arena)
{
	if (!arena || !arena->initialized) return -1;
	for (uint32_t i = 0; i < RTE_OS_DMA_ARENA_SLOTS; ++i) {
		if (arena->slots[i].state == SLOT_RESERVED ||
		    arena->slots[i].state == SLOT_RELEASING ||
		    arena->slots[i].users != 0U ||
		    arena->slots[i].map_leases != 0U)
			return -1;
		if ((arena->slots[i].state == SLOT_ACTIVE ||
		     arena->slots[i].state == SLOT_RECOVERY) &&
		    rte_os_dma_free(arena,
				       (void *)(uintptr_t)arena->slots[i].mapping.virtual_base) != 0)
			return -1;
	}
	memset(arena, 0, sizeof(*arena));
	return 0;
}
