/*
 * CPU-only Navi 31 GART planner.
 *
 * This constructs typed GPU-VA and GART PTE candidates from caller-claimed
 * AMD-Vi lease verification and runtime geometry. It never accesses PCI,
 * MMIO, DMA, PSP mailboxes, page tables, Bus Master Enable, or reset controls.
 */

#include "amd_navi31_gart_plan.h"

#define AMD_NAVI31_GART_GPU_VA_LIMIT (1ULL << AMD_NAVI31_GART_GPU_VA_BITS)
#define AMD_NAVI31_GART_DMA_LIMIT (1ULL << AMD_NAVI31_GART_GPU_DMA_BITS)

static void clear_entries(amd_navi31_gart_plan_entry_t *entries,
                          amd_navi31_gart_u32 capacity) {
    if (!entries) return;
    if (capacity > AMD_NAVI31_GART_MAX_PLAN_PAGES)
        capacity = AMD_NAVI31_GART_MAX_PLAN_PAGES;
    for (amd_navi31_gart_u32 i = 0; i < capacity; ++i) {
        entries[i].gpu_va.value = 0;
        entries[i].system_iova.value = 0;
        entries[i].pte.value = 0;
        entries[i].table_index = 0;
    }
}

static amd_navi31_gart_plan_status_t finish(
    amd_navi31_gart_plan_result_t *result,
    amd_navi31_gart_u32 blockers,
    amd_navi31_gart_u32 entry_count) {
    result->status = blockers ? AMD_NAVI31_GART_PLAN_BLOCKED
                              : AMD_NAVI31_GART_PLAN_CPU_ONLY;
    result->blockers = blockers;
    result->install_blockers = AMD_NAVI31_GART_INSTALL_BLOCKED_REQUIRED;
    result->entry_count = entry_count;
    result->hardware_actions = 0;
    return result->status;
}

static int lease_is_valid(const amd_navi31_iova_lease_claim_t *lease,
                          amd_navi31_gart_u64 *byte_count) {
    if (!lease || lease->dma_verify_succeeded !=
                      AMD_NAVI31_GART_DMA_VERIFY_SUCCEEDED ||
        lease->vendor_id != 0x1002U || lease->device_id != 0x744CU ||
        lease->permissions != AMD_NAVI31_GART_DEVICE_READ ||
        lease->sealed_read_only != 1U || !lease->page_count ||
        lease->page_count > AMD_NAVI31_GART_MAX_PLAN_PAGES ||
        !lease->base.value ||
        (lease->base.value & (AMD_NAVI31_GART_PAGE_SIZE - 1ULL)) != 0ULL)
        return 0;

    *byte_count = (amd_navi31_gart_u64)lease->page_count *
                  AMD_NAVI31_GART_PAGE_SIZE;
    if (*byte_count > AMD_NAVI31_GART_DMA_LIMIT ||
        lease->base.value >= AMD_NAVI31_GART_DMA_LIMIT ||
        lease->base.value > AMD_NAVI31_GART_DMA_LIMIT - *byte_count)
        return 0;

    return 1;
}

static int add_u64(amd_navi31_gart_u64 left,
                   amd_navi31_gart_u64 right,
                   amd_navi31_gart_u64 *sum_out) {
    if (!sum_out || left > ~0ULL - right) return 0;
    *sum_out = left + right;
    return 1;
}

static int align_up_u64(amd_navi31_gart_u64 value,
                        amd_navi31_gart_u64 alignment,
                        amd_navi31_gart_u64 *aligned_out) {
    amd_navi31_gart_u64 adjusted;
    if (!alignment || (alignment & (alignment - 1ULL)) ||
        !add_u64(value, alignment - 1ULL, &adjusted))
        return 0;
    *aligned_out = adjusted & ~(alignment - 1ULL);
    return 1;
}

static int geometry_is_valid(
    const amd_navi31_gart_runtime_geometry_t *geometry,
    amd_navi31_gart_u64 byte_count) {
    amd_navi31_gart_u64 base;
    amd_navi31_gart_u64 offset;
    amd_navi31_gart_u64 max_mc;
    amd_navi31_gart_u64 framebuffer_after;
    amd_navi31_gart_u64 aligned_framebuffer_after;
    amd_navi31_gart_u64 max_after;
    amd_navi31_gart_u64 expected_base;
    amd_navi31_gart_u64 aperture_end;

    if (!geometry || geometry->snapshot_claimed != 1U ||
        geometry->gart_range_reserved_claimed != 1U ||
        geometry->gc_ip_major != 11U || geometry->gc_ip_minor != 0U ||
        geometry->gc_ip_revision > 4U ||
        geometry->mc_address_mask != AMD_NAVI31_GART_MC_ADDRESS_MASK ||
        !geometry->aperture_size ||
        (geometry->aperture_size & (AMD_NAVI31_GART_PAGE_SIZE - 1ULL)) ||
        geometry->cache_policy == AMD_NAVI31_GART_CACHE_UNKNOWN ||
        geometry->cache_policy > AMD_NAVI31_GART_CACHE_CACHED)
        return 0;

    base = geometry->aperture_base.value;
    offset = geometry->reserved_offset;
    if (geometry->framebuffer_start > geometry->framebuffer_end ||
        geometry->framebuffer_end > geometry->mc_address_mask ||
        geometry->aperture_size > AMD_NAVI31_GART_HOLE_START_48 ||
        (base & (AMD_NAVI31_GART_HIGH_PLACEMENT_ALIGNMENT - 1ULL)) != 0ULL ||
        (offset & (AMD_NAVI31_GART_PAGE_SIZE - 1ULL)) != 0ULL ||
        base >= AMD_NAVI31_GART_HOLE_START_48 ||
        geometry->aperture_size > AMD_NAVI31_GART_HOLE_START_48 - base ||
        offset > geometry->aperture_size ||
        byte_count > geometry->aperture_size - offset)
        return 0;

    max_mc = geometry->mc_address_mask;
    if (max_mc >= AMD_NAVI31_GART_HOLE_START_48)
        max_mc = AMD_NAVI31_GART_HOLE_START_48 - 1ULL;
    if (geometry->framebuffer_end >= max_mc || max_mc == ~0ULL ||
        !add_u64(geometry->framebuffer_end, 1ULL, &framebuffer_after) ||
        !align_up_u64(framebuffer_after,
                      AMD_NAVI31_GART_HIGH_PLACEMENT_ALIGNMENT,
                      &aligned_framebuffer_after))
        return 0;

    if (aligned_framebuffer_after > max_mc + 1ULL)
        return 0;
    max_after = (max_mc + 1ULL) - aligned_framebuffer_after;
    /* This profile accepts only AMDGPU_GART_PLACEMENT_HIGH. Although upstream
     * limits size to max(size_before_fb, size_after_fb), HIGH always computes
     * its base from max_mc_address. Do not accept a size that only fits before
     * VRAM and would overlap it under that high-placement formula. */
    if (geometry->aperture_size > max_after ||
        geometry->aperture_size > max_mc + 1ULL)
        return 0;

    expected_base =
        (max_mc - geometry->aperture_size + 1ULL) &
        ~(AMD_NAVI31_GART_HIGH_PLACEMENT_ALIGNMENT - 1ULL);
    if (base != expected_base || base < aligned_framebuffer_after ||
        !add_u64(base, geometry->aperture_size, &aperture_end) ||
        aperture_end > max_mc + 1ULL ||
        (base <= geometry->framebuffer_end &&
         geometry->framebuffer_start < aperture_end))
        return 0;

    return 1;
}

amd_navi31_gart_plan_status_t amd_navi31_gart_plan_read_only(
    const amd_navi31_iova_lease_claim_t *lease,
    const amd_navi31_gart_runtime_geometry_t *geometry,
    amd_navi31_gart_plan_entry_t *entries,
    amd_navi31_gart_u32 entry_capacity,
    amd_navi31_gart_plan_result_t *result) {
    amd_navi31_gart_u64 byte_count = 0;
    amd_navi31_gart_u32 blockers = 0;
    /* Match pinned GFX11 defaults: gmc_v11_0_gart_init() sets
     * MTYPE_UC | EXECUTABLE; amdgpu_ttm_tt_pte_flags() adds READABLE and
     * adds WRITEABLE only for a non-read-only object. This candidate mirrors
     * that format but does not grant authority to install it. */
    amd_navi31_gart_u64 flags =
        AMD_NAVI31_GART_GFX11_READ_ONLY_PTE_FLAGS;

    if (!result) {
        clear_entries(entries, entry_capacity);
        return AMD_NAVI31_GART_PLAN_BLOCKED;
    }

    result->status = AMD_NAVI31_GART_PLAN_BLOCKED;
    result->blockers = 0;
    result->install_blockers = AMD_NAVI31_GART_INSTALL_BLOCKED_REQUIRED;
    result->entry_count = 0;
    result->hardware_actions = 0;
    clear_entries(entries, entry_capacity);

    if (!lease_is_valid(lease, &byte_count))
        blockers |= AMD_NAVI31_GART_BLOCKER_BAD_LEASE;
    if (!geometry_is_valid(geometry, byte_count))
        blockers |= AMD_NAVI31_GART_BLOCKER_BAD_GEOMETRY;
    if (geometry && geometry->cache_policy == AMD_NAVI31_GART_CACHE_UNKNOWN)
        blockers |= AMD_NAVI31_GART_BLOCKER_CACHE_POLICY;
    if (!entries || !lease || entry_capacity < lease->page_count)
        blockers |= AMD_NAVI31_GART_BLOCKER_OUTPUT_CAPACITY;

    if (blockers)
        return finish(result, blockers, 0);

    if (geometry->cache_policy == AMD_NAVI31_GART_CACHE_CACHED)
        flags |= AMD_NAVI31_GART_PTE_SNOOPED;

    for (amd_navi31_gart_u32 i = 0; i < lease->page_count; ++i) {
        amd_navi31_gart_u64 page_offset =
            (amd_navi31_gart_u64)i * AMD_NAVI31_GART_PAGE_SIZE;
        amd_navi31_gart_u64 iova = lease->base.value + page_offset;
        amd_navi31_gart_u64 gpu_va = geometry->aperture_base.value +
                                     geometry->reserved_offset + page_offset;

        entries[i].gpu_va.value = gpu_va;
        entries[i].system_iova.value = iova;
        entries[i].pte.value = (iova & AMD_NAVI31_GART_PTE_ADDRESS_MASK) |
                               flags;
        entries[i].table_index = (geometry->reserved_offset /
                                  AMD_NAVI31_GART_PAGE_SIZE) + i;
    }

    return finish(result, 0, lease->page_count);
}

static amd_navi31_gart_plan_status_t reject_kernel_query(
    amd_navi31_gart_plan_entry_t *entries,
    amd_navi31_gart_u32 entry_capacity,
    amd_navi31_gart_plan_result_t *result,
    amd_navi31_gart_u32 blocker) {
    clear_entries(entries, entry_capacity);
    if (!result) return AMD_NAVI31_GART_PLAN_BLOCKED;
    result->status = AMD_NAVI31_GART_PLAN_BLOCKED;
    result->blockers = blocker;
    result->install_blockers = AMD_NAVI31_GART_INSTALL_BLOCKED_REQUIRED;
    result->entry_count = 0;
    result->hardware_actions = 0;
    return result->status;
}

amd_navi31_gart_plan_status_t amd_navi31_gart_plan_from_kernel_query(
    const kernel_amd_gart_geometry_v1_t *query,
    const amd_navi31_iova_lease_claim_t *lease,
    amd_navi31_gart_plan_entry_t *entries,
    amd_navi31_gart_u32 entry_capacity,
    amd_navi31_gart_plan_result_t *result) {
    const amd_navi31_gart_u32 required_fields =
        KERNEL_AMD_GART_VALID_EXACT_DEVICE |
        KERNEL_AMD_GART_VALID_LIVE_SEALED_READ_LEASE |
        KERNEL_AMD_GART_VALID_PCI_COMMAND |
        KERNEL_AMD_GART_VALID_BME_OFF |
        KERNEL_AMD_GART_VALID_IP_DISCOVERY_VERSION |
        KERNEL_AMD_GART_VALID_GC_IP_REVISION |
        KERNEL_AMD_GART_VALID_GART_APERTURE |
        KERNEL_AMD_GART_VALID_MC_FRAMEBUFFER_RANGE |
        KERNEL_AMD_GART_VALID_GART_RANGE_RESERVATION |
        KERNEL_AMD_GART_VALID_CACHE_POLICY;
    amd_navi31_gart_runtime_geometry_t geometry = {0};

    if (!query || !lease || query->size < sizeof(*query) ||
        query->version != 1U ||
        query->status != KERNEL_AMD_GART_QUERY_READY ||
        (query->valid_fields & required_fields) != required_fields ||
        query->vendor_id != 0x1002U || query->device_id != 0x744CU ||
        query->ip_discovery_version != 4U ||
        query->lease_iova != lease->base.value ||
        query->lease_pages != lease->page_count ||
        !(query->pci_command & (1U << 1U)) ||
        (query->pci_command & (1U << 2U)) ||
        query->bar_mmio_reads > 2U)
        return reject_kernel_query(entries, entry_capacity, result,
                                   AMD_NAVI31_GART_BLOCKER_UNTRUSTED_QUERY);

    geometry.snapshot_claimed = 1U;
    geometry.gart_range_reserved_claimed = 1U;
    geometry.gc_ip_major = query->gc_ip_major;
    geometry.gc_ip_minor = query->gc_ip_minor;
    geometry.gc_ip_revision = query->gc_ip_revision;
    geometry.cache_policy = query->cache_policy;
    geometry.aperture_base.value = query->gart_gpu_va_base;
    geometry.aperture_size = query->gart_aperture_bytes;
    geometry.reserved_offset = query->gart_reserved_offset;
    geometry.mc_address_mask = query->mc_address_mask;
    geometry.framebuffer_start = query->framebuffer_start;
    geometry.framebuffer_end = query->framebuffer_end;
    return amd_navi31_gart_plan_read_only(
        lease, &geometry, entries, entry_capacity, result);
}
