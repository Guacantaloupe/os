#ifndef KERNEL_INTEL_I915_GGTT_H
#define KERNEL_INTEL_I915_GGTT_H

#include <stdint.h>

/* Intel Gen8+ GGTT page size and PTE width. The ADLP profile is Gen12. */
#define INTEL_I915_GGTT_PAGE_SHIFT 12U
#define INTEL_I915_GGTT_PAGE_SIZE (1ULL << INTEL_I915_GGTT_PAGE_SHIFT)
#define INTEL_I915_GGTT_PTE_BYTES 8U
/* Upstream gen8_ggtt_pte_encode() uses bits 45:12 for the DMA address.
 * Address bits above 45 are not representable in an ADLP GGTT PTE. */
#define INTEL_I915_GGTT_PTE_ADDR_BITS 45U
#define INTEL_I915_GGTT_PTE_ADDR_LIMIT (1ULL << INTEL_I915_GGTT_PTE_ADDR_BITS)
#define INTEL_I915_GGTT_PTE_PRESENT (1ULL << 0)
#define INTEL_I915_GGTT_PTE_LM (1ULL << 1)

/* A GuC image is 84 pages. Keep the pure planning API bounded well above that
 * image size without introducing an unbounded stack or allocator request. */
#define INTEL_I915_GGTT_MAX_PLAN_PAGES 256U
#define INTEL_I915_GGTT_MAX_RESERVED_PAGES 4096U
#define INTEL_I915_GGTT_MAX_LEASES 16U
#define INTEL_I915_GGTT_BITMAP_WORDS \
    (INTEL_I915_GGTT_MAX_RESERVED_PAGES / 64U)

typedef struct {
    uint64_t gsm_phys;
    uint64_t pte_table_bytes;
    uint64_t pte_entries;
    uint64_t aperture_bytes;
    uint64_t aperture_pages;
} intel_i915_ggtt_geometry_t;

/* The allocator only manages a range already reserved by a trusted GT owner.
 * It neither discovers ownership nor reads/writes the live GGTT. */
typedef struct {
    uint64_t start_page;
    uint64_t page_count;
    uint64_t cookie;
} intel_i915_ggtt_lease_record_t;

typedef struct {
    uint64_t reserved_base_page;
    uint64_t reserved_page_count;
    uint64_t aperture_page_count;
    uint64_t next_cookie;
    uint64_t allocated[INTEL_I915_GGTT_BITMAP_WORDS];
    intel_i915_ggtt_lease_record_t leases[INTEL_I915_GGTT_MAX_LEASES];
} intel_i915_ggtt_allocator_t;

typedef struct {
    uint64_t start_page;
    uint64_t page_count;
    uint64_t cookie;
} intel_i915_ggtt_lease_t;

typedef struct {
    uint64_t pte_mmio_phys;
    uint64_t pte_value;
} intel_i915_ggtt_pte_plan_entry_t;

/* Decode ADLP's Gen8+ GGMS field for the exact upstream 16 MiB GTTMMADR BAR
 * and fixed GSM offset +8 MiB. No device access occurs. */
int intel_i915_adlp_ggtt_geometry(uint16_t vendor_id, uint16_t device_id,
                                  uint32_t class_code,
                                  uint64_t bar0_phys, uint64_t bar0_bytes,
                                  uint16_t gmch_control,
                                  intel_i915_ggtt_geometry_t *out);

/* Caller must serialize allocator operations and must pass a range that has
 * already been reserved after exclusive GT ownership was established. */
int intel_i915_ggtt_allocator_init(
    intel_i915_ggtt_allocator_t *allocator,
    const intel_i915_ggtt_geometry_t *geometry,
    uint64_t reserved_base_bytes, uint64_t reserved_bytes);
int intel_i915_ggtt_lease_acquire(intel_i915_ggtt_allocator_t *allocator,
                                  uint64_t pages,
                                  intel_i915_ggtt_lease_t *lease);
int intel_i915_ggtt_lease_release(intel_i915_ggtt_allocator_t *allocator,
                                  intel_i915_ggtt_lease_t *lease);

/* Build, but never write, the full Gen8/ADLP 64-bit PTE plan. `dma_iova` is
 * the device-visible DMA address for the backing object, not the GGTT offset.
 * The PTE value follows upstream gen8_ggtt_pte_encode(): dma_addr | PRESENT. */
int intel_i915_ggtt_build_pte_plan(
    const intel_i915_ggtt_geometry_t *geometry,
    const intel_i915_ggtt_allocator_t *allocator,
    const intel_i915_ggtt_lease_t *lease,
    uint64_t dma_iova, uint64_t pages,
    intel_i915_ggtt_pte_plan_entry_t *entries,
    uint64_t entry_capacity);

/* Build the same 64-bit Gen8/ADLP PTE plan from the exact per-device
 * reservation, without inventing an allocator or lease. The caller must pass
 * the live start page, page count, and reservation bounds from its ledger.
 * This validates that the lease lies inside the reservation, that the PTE
 * addresses stay inside the 45-bit ADLP field, and that every PTE physical
 * address stays inside the GSM table. It never writes MMIO. */
int intel_i915_ggtt_build_pte_plan_exact(
    const intel_i915_ggtt_geometry_t *geometry,
    uint64_t lease_start_page, uint64_t lease_page_count,
    uint64_t reserved_base_page, uint64_t reserved_page_count,
    uint64_t dma_iova, uint64_t pages,
    intel_i915_ggtt_pte_plan_entry_t *entries,
    uint64_t entry_capacity);

#endif
