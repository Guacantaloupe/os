#include "spdk_os_dma.h"

#define SPDK_OS_PAGE_SIZE 4096ULL
#define SPDK_OS_MAX_ALIGNMENT (2ULL * 1024ULL * 1024ULL)

static void arena_lock(spdk_os_dma_arena_t *arena) {
    while (__atomic_exchange_n(&arena->lock, 1U, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&arena->lock, __ATOMIC_RELAXED))
#if defined(__x86_64__)
            __asm__ volatile("pause" ::: "memory");
#elif defined(__aarch64__)
            __asm__ volatile("yield" ::: "memory");
#else
#error Unsupported OS architecture
#endif
    }
}

static void arena_unlock(spdk_os_dma_arena_t *arena) {
    __atomic_store_n(&arena->lock, 0U, __ATOMIC_RELEASE);
}

static int add_overflow_u64(uint64_t a, uint64_t b, uint64_t *out) {
    if (a > UINT64_MAX - b) return 1;
    *out = a + b;
    return 0;
}

static int align_up_u64(uint64_t value, uint64_t alignment, uint64_t *out) {
    uint64_t mask = alignment - 1U;
    if (value > UINT64_MAX - mask) return -1;
    *out = (value + mask) & ~mask;
    return 0;
}

int spdk_os_dma_arena_init(spdk_os_dma_arena_t *arena,
                              uint64_t broker_cap, uint64_t device_cap,
                              uint64_t virtual_base, uint64_t virtual_bytes,
                              uint8_t address_bits) {
    if (!arena || broker_cap >= CAP_HANDLE_LIMIT ||
        device_cap >= CAP_HANDLE_LIMIT ||
        virtual_base < SPDK_OS_PAGE_SIZE ||
        (virtual_base & (SPDK_OS_PAGE_SIZE - 1U)) ||
        !virtual_bytes || (virtual_bytes & (SPDK_OS_PAGE_SIZE - 1U)) ||
        virtual_bytes > UINT64_MAX - virtual_base ||
        address_bits < 32U || address_bits > 48U)
        return -1;

    arena->broker_cap = broker_cap;
    arena->device_cap = device_cap;
    arena->virtual_base = virtual_base;
    arena->virtual_bytes = virtual_bytes;
    arena->address_bits = address_bits;
    arena->reserved = 0;
    arena->lock = 0;
    for (uint32_t i = 0; i < SPDK_OS_DMA_ARENA_SLOTS; ++i) {
        driver_dma_buffer_init(&arena->slots[i].mapping);
        arena->slots[i].requested_bytes = 0;
        arena->slots[i].active = 0;
    }
    __atomic_store_n(&arena->initialized, 1U, __ATOMIC_RELEASE);
    return 0;
}

static int arena_find_gap(spdk_os_dma_arena_t *arena, uint64_t span_bytes,
                          uint64_t alignment, uint64_t *base_out) {
    uint64_t arena_end;
    if (add_overflow_u64(arena->virtual_base, arena->virtual_bytes,
                         &arena_end)) return -1;
    uint64_t candidate;
    if (align_up_u64(arena->virtual_base, alignment, &candidate) != 0)
        return -1;

    for (uint32_t attempt = 0; attempt <= SPDK_OS_DMA_ARENA_SLOTS;
         ++attempt) {
        uint64_t candidate_end;
        if (candidate > arena_end ||
            add_overflow_u64(candidate, span_bytes, &candidate_end) ||
            candidate_end > arena_end) return -1;

        const spdk_os_dma_slot_t *overlap = 0;
        uint64_t overlap_end = 0;
        for (uint32_t i = 0; i < SPDK_OS_DMA_ARENA_SLOTS; ++i) {
            const spdk_os_dma_slot_t *slot = &arena->slots[i];
            if (!slot->active) continue;
            uint64_t start = slot->mapping.virtual_base;
            uint64_t end;
            if (add_overflow_u64(start,
                    slot->mapping.pages * SPDK_OS_PAGE_SIZE, &end))
                return -1;
            if (candidate < end && start < candidate_end &&
                (!overlap || end < overlap_end)) {
                overlap = slot;
                overlap_end = end;
            }
        }
        if (!overlap) {
            *base_out = candidate;
            return 0;
        }
        if (align_up_u64(overlap_end, alignment, &candidate) != 0)
            return -1;
    }
    return -1;
}

int spdk_os_dma_alloc(spdk_os_dma_arena_t *arena, uint64_t bytes,
                         uint64_t alignment, void **virtual_address_out,
                         uint64_t *iova_out) {
    if (!arena || !virtual_address_out || !iova_out || !bytes ||
        !__atomic_load_n(&arena->initialized, __ATOMIC_ACQUIRE))
        return -1;
    if (!alignment) alignment = SPDK_OS_PAGE_SIZE;
    if ((alignment & (alignment - 1U)) != 0) return -1;
    if (alignment < SPDK_OS_PAGE_SIZE) alignment = SPDK_OS_PAGE_SIZE;
    if (alignment > SPDK_OS_MAX_ALIGNMENT ||
        bytes > UINT64_MAX - (SPDK_OS_PAGE_SIZE - 1U)) return -1;
    uint64_t span_bytes = (bytes + SPDK_OS_PAGE_SIZE - 1U) &
                          ~(SPDK_OS_PAGE_SIZE - 1U);
    uint64_t pages = span_bytes / SPDK_OS_PAGE_SIZE;
    uint64_t alignment_pages = alignment / SPDK_OS_PAGE_SIZE;

    arena_lock(arena);
    uint32_t slot_index = SPDK_OS_DMA_ARENA_SLOTS;
    for (uint32_t i = 0; i < SPDK_OS_DMA_ARENA_SLOTS; ++i) {
        if (!arena->slots[i].active) {
            slot_index = i;
            break;
        }
    }
    uint64_t virtual_base = 0;
    if (slot_index == SPDK_OS_DMA_ARENA_SLOTS ||
        arena_find_gap(arena, span_bytes, alignment, &virtual_base) != 0) {
        arena_unlock(arena);
        return -1;
    }

    spdk_os_dma_slot_t *slot = &arena->slots[slot_index];
    driver_dma_buffer_init(&slot->mapping);
    int rc = driver_dma_buffer_create_ex(
        arena->broker_cap, arena->device_cap, virtual_base, pages,
        alignment_pages, 0, pages,
        MEMOBJ_MAP_WRITE, DMA_DEVICE_READ | DMA_DEVICE_WRITE,
        arena->address_bits, &slot->mapping);
    if (rc != 0) {
        /* Preserve a capability when the helper could not revoke it. The
         * failed slot is quarantined from allocation/translation, but fini()
         * can still retry complete kernel revocation. */
        if (slot->mapping.object_cap != UINT64_MAX)
            slot->active = 2;
        arena_unlock(arena);
        return -1;
    }
    slot->requested_bytes = bytes;
    slot->active = 1;
    /* DMA MemoryObjects are zeroed by the kernel before CPU mapping. */
    *virtual_address_out = (void *)(uintptr_t)virtual_base;
    *iova_out = slot->mapping.iova;
    arena_unlock(arena);
    return 0;
}

int spdk_os_dma_vtophys(spdk_os_dma_arena_t *arena,
                           const void *virtual_address, uint64_t bytes,
                           uint64_t *iova_out, uint64_t *contiguous_out) {
    if (!arena || !virtual_address || !bytes || !iova_out ||
        !__atomic_load_n(&arena->initialized, __ATOMIC_ACQUIRE))
        return -1;
    uint64_t address = (uint64_t)(uintptr_t)virtual_address;
    arena_lock(arena);
    for (uint32_t i = 0; i < SPDK_OS_DMA_ARENA_SLOTS; ++i) {
        spdk_os_dma_slot_t *slot = &arena->slots[i];
        if (slot->active != 1 || address < slot->mapping.virtual_base) continue;
        uint64_t offset = address - slot->mapping.virtual_base;
        if (offset > slot->requested_bytes ||
            bytes > slot->requested_bytes - offset) continue;
        uint64_t contiguous = 0;
        if (driver_dma_iova_for_range(&slot->mapping, virtual_address, bytes,
                                      iova_out) != 0) {
            arena_unlock(arena);
            return -1;
        }
        contiguous = slot->requested_bytes - offset;
        if (contiguous_out) *contiguous_out = contiguous;
        arena_unlock(arena);
        return 0;
    }
    arena_unlock(arena);
    return -1;
}

int spdk_os_dma_free(spdk_os_dma_arena_t *arena,
                        void *virtual_address) {
    if (!arena || !virtual_address ||
        !__atomic_load_n(&arena->initialized, __ATOMIC_ACQUIRE)) return -1;
    uint64_t address = (uint64_t)(uintptr_t)virtual_address;
    arena_lock(arena);
    for (uint32_t i = 0; i < SPDK_OS_DMA_ARENA_SLOTS; ++i) {
        spdk_os_dma_slot_t *slot = &arena->slots[i];
        if (slot->active != 1 || slot->mapping.virtual_base != address) continue;
        if (driver_dma_buffer_destroy(arena->device_cap,
                                      &slot->mapping) != 0) {
            arena_unlock(arena);
            return -1;
        }
        slot->requested_bytes = 0;
        slot->active = 0;
        arena_unlock(arena);
        return 0;
    }
    arena_unlock(arena);
    return -1;
}

int spdk_os_dma_arena_fini(spdk_os_dma_arena_t *arena) {
    if (!arena || !__atomic_load_n(&arena->initialized, __ATOMIC_ACQUIRE))
        return -1;
    arena_lock(arena);
    int failed = 0;
    for (uint32_t i = 0; i < SPDK_OS_DMA_ARENA_SLOTS; ++i) {
        spdk_os_dma_slot_t *slot = &arena->slots[i];
        if (!slot->active) continue;
        if (driver_dma_buffer_destroy(arena->device_cap,
                                      &slot->mapping) != 0) {
            failed = 1;
            continue;
        }
        slot->requested_bytes = 0;
        slot->active = 0;
    }
    if (!failed)
        __atomic_store_n(&arena->initialized, 0U, __ATOMIC_RELEASE);
    arena_unlock(arena);
    return failed ? -1 : 0;
}
