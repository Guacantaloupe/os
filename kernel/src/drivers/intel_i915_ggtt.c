#include "intel_i915_ggtt.h"

#include "../string.h"

#define I915_EXPECTED_VENDOR 0x8086U
#define I915_EXPECTED_DEVICE 0xA7A8U
#define I915_EXPECTED_CLASS 0x030000U
#define I915_ADLP_GTTMMADR_BYTES (16ULL * 1024ULL * 1024ULL)
#define I915_ADLP_GSM_OFFSET     (8ULL * 1024ULL * 1024ULL)
/* BDW_GMCH_GGMS field used by Gen8+ GGTT sizing. Do not use the older
 * SNB_GMCH_GGMS field (shift 8); ADLP follows gen8_get_total_gtt_size(). */
#define I915_GMCH_GGMS_SHIFT 6U
#define I915_GMCH_GGMS_MASK 0x03U
#define I915_PTE_PRESENT INTEL_I915_GGTT_PTE_PRESENT
#define I915_DMA_ADDRESS_LIMIT INTEL_I915_GGTT_PTE_ADDR_LIMIT

static int range_valid(uint64_t start, uint64_t length, uint64_t limit) {
    return length && start <= limit && length <= limit - start;
}

static int geometry_consistent(const intel_i915_ggtt_geometry_t *geometry) {
    if (!geometry || !geometry->pte_table_bytes ||
        (geometry->gsm_phys & (INTEL_I915_GGTT_PTE_BYTES - 1U)) ||
        (geometry->pte_table_bytes % INTEL_I915_GGTT_PTE_BYTES) ||
        geometry->gsm_phys > UINT64_MAX - geometry->pte_table_bytes ||
        geometry->pte_entries !=
            geometry->pte_table_bytes / INTEL_I915_GGTT_PTE_BYTES ||
        geometry->pte_entries > UINT64_MAX / INTEL_I915_GGTT_PAGE_SIZE)
        return 0;
    uint64_t aperture_bytes =
        geometry->pte_entries * INTEL_I915_GGTT_PAGE_SIZE;
    return geometry->aperture_bytes == aperture_bytes &&
        geometry->aperture_pages ==
            aperture_bytes / INTEL_I915_GGTT_PAGE_SIZE &&
        aperture_bytes != 0U &&
        !(aperture_bytes & (INTEL_I915_GGTT_PAGE_SIZE - 1U));
}

int intel_i915_adlp_ggtt_geometry(uint16_t vendor_id, uint16_t device_id,
                                  uint32_t class_code,
                                  uint64_t bar0_phys, uint64_t bar0_bytes,
                                  uint16_t gmch_control,
                                  intel_i915_ggtt_geometry_t *out) {
    if (!out || vendor_id != I915_EXPECTED_VENDOR ||
        device_id != I915_EXPECTED_DEVICE || class_code != I915_EXPECTED_CLASS ||
        bar0_bytes != I915_ADLP_GTTMMADR_BYTES ||
        (bar0_phys & (INTEL_I915_GGTT_PAGE_SIZE - 1U)) ||
        bar0_phys > UINT64_MAX - bar0_bytes)
        return -1;

    uint32_t ggms = (gmch_control >> I915_GMCH_GGMS_SHIFT) &
                    I915_GMCH_GGMS_MASK;
    if (!ggms || ggms >= 63U) return -1;

    /* Upstream gen8_get_total_gtt_size(): (1 << GGMS) MiB. The table has
     * 64-bit entries and each entry maps one 4 KiB graphics page. */
    uint64_t pte_table_bytes = (1ULL << ggms) << 20U;
    uint64_t gsm_phys = bar0_phys + I915_ADLP_GSM_OFFSET;
    if (pte_table_bytes > I915_ADLP_GSM_OFFSET ||
        I915_ADLP_GSM_OFFSET > bar0_bytes ||
        pte_table_bytes > bar0_bytes - I915_ADLP_GSM_OFFSET ||
        gsm_phys > UINT64_MAX - pte_table_bytes ||
        (gsm_phys & (INTEL_I915_GGTT_PTE_BYTES - 1U)) ||
        (pte_table_bytes % INTEL_I915_GGTT_PTE_BYTES) != 0U)
        return -1;

    uint64_t pte_entries = pte_table_bytes / INTEL_I915_GGTT_PTE_BYTES;
    if (pte_entries > UINT64_MAX / INTEL_I915_GGTT_PAGE_SIZE)
        return -1;
    uint64_t aperture_bytes = pte_entries * INTEL_I915_GGTT_PAGE_SIZE;
    if (!aperture_bytes || (aperture_bytes &
                            (INTEL_I915_GGTT_PAGE_SIZE - 1U)))
        return -1;

    *out = (intel_i915_ggtt_geometry_t){
        .gsm_phys = gsm_phys,
        .pte_table_bytes = pte_table_bytes,
        .pte_entries = pte_entries,
        .aperture_bytes = aperture_bytes,
        .aperture_pages = aperture_bytes >> INTEL_I915_GGTT_PAGE_SHIFT,
    };
    return 0;
}

int intel_i915_ggtt_allocator_init(
    intel_i915_ggtt_allocator_t *allocator,
    const intel_i915_ggtt_geometry_t *geometry,
    uint64_t reserved_base_bytes, uint64_t reserved_bytes) {
    if (!allocator || !geometry_consistent(geometry) ||
        (reserved_base_bytes & (INTEL_I915_GGTT_PAGE_SIZE - 1U)) ||
        (reserved_bytes & (INTEL_I915_GGTT_PAGE_SIZE - 1U)) ||
        !range_valid(reserved_base_bytes, reserved_bytes,
                     geometry->aperture_bytes))
        return -1;

    uint64_t start_page = reserved_base_bytes >> INTEL_I915_GGTT_PAGE_SHIFT;
    uint64_t pages = reserved_bytes >> INTEL_I915_GGTT_PAGE_SHIFT;
    if (!pages || pages > INTEL_I915_GGTT_MAX_RESERVED_PAGES ||
        start_page > geometry->aperture_pages ||
        pages > geometry->aperture_pages - start_page)
        return -1;

    memset(allocator, 0, sizeof(*allocator));
    allocator->reserved_base_page = start_page;
    allocator->reserved_page_count = pages;
    allocator->aperture_page_count = geometry->aperture_pages;
    allocator->next_cookie = 1U;
    return 0;
}

static int page_is_allocated(const intel_i915_ggtt_allocator_t *allocator,
                             uint64_t index) {
    return (allocator->allocated[index / 64U] &
            (1ULL << (index % 64U))) != 0U;
}

static void set_page_allocated(intel_i915_ggtt_allocator_t *allocator,
                               uint64_t index, int allocated) {
    uint64_t mask = 1ULL << (index % 64U);
    if (allocated) allocator->allocated[index / 64U] |= mask;
    else allocator->allocated[index / 64U] &= ~mask;
}

int intel_i915_ggtt_lease_acquire(intel_i915_ggtt_allocator_t *allocator,
                                  uint64_t pages,
                                  intel_i915_ggtt_lease_t *lease) {
    if (!allocator || !lease || !pages ||
        pages > INTEL_I915_GGTT_MAX_PLAN_PAGES ||
        !allocator->reserved_page_count ||
        allocator->reserved_page_count > INTEL_I915_GGTT_MAX_RESERVED_PAGES ||
        allocator->reserved_base_page > allocator->aperture_page_count ||
        allocator->reserved_page_count >
            allocator->aperture_page_count - allocator->reserved_base_page ||
        pages > allocator->reserved_page_count)
        return -1;

    uint32_t lease_slot;
    for (lease_slot = 0; lease_slot < INTEL_I915_GGTT_MAX_LEASES;
         ++lease_slot)
        if (!allocator->leases[lease_slot].cookie) break;
    if (lease_slot == INTEL_I915_GGTT_MAX_LEASES) return -1;

    uint64_t last_start = allocator->reserved_page_count - pages;
    for (uint64_t start = 0; start <= last_start; ++start) {
        uint64_t count = 0;
        while (count < pages &&
               !page_is_allocated(allocator, start + count))
            ++count;
        if (count != pages) {
            start += count;
            continue;
        }
        uint64_t cookie = allocator->next_cookie++;
        if (!cookie) cookie = allocator->next_cookie++;
        if (!allocator->next_cookie) allocator->next_cookie = 1U;
        for (uint32_t attempts = 0; attempts <= INTEL_I915_GGTT_MAX_LEASES;
             ++attempts) {
            int duplicate = 0;
            for (uint32_t i = 0; i < INTEL_I915_GGTT_MAX_LEASES; ++i)
                if (allocator->leases[i].cookie == cookie) duplicate = 1;
            if (!duplicate) break;
            cookie = allocator->next_cookie++;
            if (!cookie) cookie = allocator->next_cookie++;
            if (!allocator->next_cookie) allocator->next_cookie = 1U;
            if (attempts == INTEL_I915_GGTT_MAX_LEASES) return -1;
        }
        for (uint64_t page = 0; page < pages; ++page)
            set_page_allocated(allocator, start + page, 1);
        allocator->leases[lease_slot] = (intel_i915_ggtt_lease_record_t){
            .start_page = allocator->reserved_base_page + start,
            .page_count = pages,
            .cookie = cookie,
        };
        *lease = (intel_i915_ggtt_lease_t){
            .start_page = allocator->reserved_base_page + start,
            .page_count = pages,
            .cookie = cookie,
        };
        return 0;
    }
    return -1;
}

int intel_i915_ggtt_lease_release(intel_i915_ggtt_allocator_t *allocator,
                                  intel_i915_ggtt_lease_t *lease) {
    if (!allocator || !lease || !lease->cookie || !lease->page_count ||
        lease->page_count > INTEL_I915_GGTT_MAX_PLAN_PAGES ||
        !allocator->reserved_page_count ||
        allocator->reserved_page_count > INTEL_I915_GGTT_MAX_RESERVED_PAGES ||
        allocator->reserved_base_page > allocator->aperture_page_count ||
        allocator->reserved_page_count >
            allocator->aperture_page_count - allocator->reserved_base_page ||
        lease->start_page < allocator->reserved_base_page)
        return -1;
    uint64_t start = lease->start_page - allocator->reserved_base_page;
    if (start > allocator->reserved_page_count ||
        lease->page_count > allocator->reserved_page_count - start)
        return -1;
    uint32_t lease_slot;
    for (lease_slot = 0; lease_slot < INTEL_I915_GGTT_MAX_LEASES;
         ++lease_slot) {
        const intel_i915_ggtt_lease_record_t *record =
            &allocator->leases[lease_slot];
        if (record->cookie == lease->cookie &&
            record->start_page == lease->start_page &&
            record->page_count == lease->page_count)
            break;
    }
    if (lease_slot == INTEL_I915_GGTT_MAX_LEASES) return -1;
    for (uint64_t page = 0; page < lease->page_count; ++page)
        if (!page_is_allocated(allocator, start + page)) return -1;
    for (uint64_t page = 0; page < lease->page_count; ++page)
        set_page_allocated(allocator, start + page, 0);
    memset(&allocator->leases[lease_slot], 0,
           sizeof(allocator->leases[lease_slot]));
    memset(lease, 0, sizeof(*lease));
    return 0;
}

int intel_i915_ggtt_build_pte_plan(
    const intel_i915_ggtt_geometry_t *geometry,
    const intel_i915_ggtt_allocator_t *allocator,
    const intel_i915_ggtt_lease_t *lease,
    uint64_t dma_iova, uint64_t pages,
    intel_i915_ggtt_pte_plan_entry_t *entries,
    uint64_t entry_capacity) {
    if (!geometry_consistent(geometry) || !allocator || !lease ||
        !entries || !lease->cookie ||
        allocator->aperture_page_count != geometry->aperture_pages ||
        !allocator->reserved_page_count ||
        allocator->reserved_page_count > INTEL_I915_GGTT_MAX_RESERVED_PAGES ||
        allocator->reserved_base_page > geometry->aperture_pages ||
        allocator->reserved_page_count >
            geometry->aperture_pages - allocator->reserved_base_page ||
        !pages || pages != lease->page_count || pages > entry_capacity ||
        pages > INTEL_I915_GGTT_MAX_PLAN_PAGES ||
        (dma_iova & (INTEL_I915_GGTT_PAGE_SIZE - 1U)) ||
        lease->start_page > geometry->aperture_pages ||
        pages > geometry->aperture_pages - lease->start_page ||
        lease->start_page < allocator->reserved_base_page)
        return -1;

    uint64_t relative_page = lease->start_page - allocator->reserved_base_page;
    if (relative_page > allocator->reserved_page_count ||
        pages > allocator->reserved_page_count - relative_page)
        return -1;
    int lease_found = 0;
    for (uint32_t i = 0; i < INTEL_I915_GGTT_MAX_LEASES; ++i) {
        const intel_i915_ggtt_lease_record_t *record =
            &allocator->leases[i];
        if (record->cookie == lease->cookie &&
            record->start_page == lease->start_page &&
            record->page_count == lease->page_count) {
            lease_found = 1;
            break;
        }
    }
    if (!lease_found) return -1;
    for (uint64_t page = 0; page < pages; ++page)
        if (!page_is_allocated(allocator, relative_page + page)) return -1;
    uint64_t dma_span_bytes = pages * INTEL_I915_GGTT_PAGE_SIZE;
    if (dma_iova >= I915_DMA_ADDRESS_LIMIT ||
        dma_span_bytes > I915_DMA_ADDRESS_LIMIT - dma_iova)
        return -1;

    uint64_t pte_index = lease->start_page;
    if (pte_index > geometry->pte_entries ||
        pages > geometry->pte_entries - pte_index ||
        pte_index > (UINT64_MAX - geometry->gsm_phys) /
                        INTEL_I915_GGTT_PTE_BYTES)
        return -1;
    uint64_t pte_phys = geometry->gsm_phys +
                        pte_index * INTEL_I915_GGTT_PTE_BYTES;
    if (pages > (UINT64_MAX - pte_phys) / INTEL_I915_GGTT_PTE_BYTES ||
        pte_phys + pages * INTEL_I915_GGTT_PTE_BYTES >
            geometry->gsm_phys + geometry->pte_table_bytes)
        return -1;

    for (uint64_t page = 0; page < pages; ++page) {
        uint64_t dma_address = dma_iova +
                               page * INTEL_I915_GGTT_PAGE_SIZE;
        entries[page].pte_mmio_phys = pte_phys +
                                      page * INTEL_I915_GGTT_PTE_BYTES;
        entries[page].pte_value = dma_address | I915_PTE_PRESENT;
    }
    return 0;
}

int intel_i915_ggtt_build_pte_plan_exact(
    const intel_i915_ggtt_geometry_t *geometry,
    uint64_t lease_start_page, uint64_t lease_page_count,
    uint64_t reserved_base_page, uint64_t reserved_page_count,
    uint64_t dma_iova, uint64_t pages,
    intel_i915_ggtt_pte_plan_entry_t *entries,
    uint64_t entry_capacity) {
    if (!geometry_consistent(geometry) || !entries || !lease_page_count ||
        !reserved_page_count ||
        reserved_page_count > INTEL_I915_GGTT_MAX_RESERVED_PAGES ||
        reserved_base_page > geometry->aperture_pages ||
        reserved_page_count >
            geometry->aperture_pages - reserved_base_page ||
        lease_start_page < reserved_base_page ||
        lease_start_page - reserved_base_page > reserved_page_count ||
        lease_page_count >
            reserved_page_count - (lease_start_page - reserved_base_page) ||
        !pages || pages != lease_page_count ||
        pages > entry_capacity ||
        pages > INTEL_I915_GGTT_MAX_PLAN_PAGES ||
        (dma_iova & (INTEL_I915_GGTT_PAGE_SIZE - 1U)) ||
        dma_iova >= I915_DMA_ADDRESS_LIMIT ||
        pages > (I915_DMA_ADDRESS_LIMIT - dma_iova) /
                    INTEL_I915_GGTT_PAGE_SIZE ||
        lease_start_page > geometry->pte_entries ||
        pages > geometry->pte_entries - lease_start_page ||
        lease_start_page >
            (UINT64_MAX - geometry->gsm_phys) /
                INTEL_I915_GGTT_PTE_BYTES)
        return -1;

    uint64_t pte_phys = geometry->gsm_phys +
                        lease_start_page * INTEL_I915_GGTT_PTE_BYTES;
    if (pages > (UINT64_MAX - pte_phys) / INTEL_I915_GGTT_PTE_BYTES ||
        pte_phys + pages * INTEL_I915_GGTT_PTE_BYTES < pte_phys ||
        pte_phys + pages * INTEL_I915_GGTT_PTE_BYTES >
            geometry->gsm_phys + geometry->pte_table_bytes)
        return -1;

    for (uint64_t page = 0; page < pages; ++page) {
        uint64_t dma_address = dma_iova +
                               page * INTEL_I915_GGTT_PAGE_SIZE;
        if (dma_address >= I915_DMA_ADDRESS_LIMIT ||
            (dma_address & (INTEL_I915_GGTT_PAGE_SIZE - 1U)))
            return -1;
        entries[page].pte_mmio_phys = pte_phys +
                                      page * INTEL_I915_GGTT_PTE_BYTES;
        entries[page].pte_value = dma_address | I915_PTE_PRESENT;
    }
    return 0;
}
