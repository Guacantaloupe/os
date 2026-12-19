#ifndef AMD_NAVI31_GART_PLAN_H
#define AMD_NAVI31_GART_PLAN_H

#include "../include/abi/syscall.h"

/* CPU-only Navi 31 GART PTE planner. This ABI describes a candidate mapping;
 * it does not grant authority to edit a GPU page table or start a GPU. */

typedef unsigned int amd_navi31_gart_u32;
typedef unsigned long long amd_navi31_gart_u64;

#define AMD_NAVI31_GART_PAGE_SIZE 4096ULL
#define AMD_NAVI31_GART_GPU_VA_BITS 48U
#define AMD_NAVI31_GART_GPU_DMA_BITS 44U
#define AMD_NAVI31_GART_PTE_ADDRESS_MASK 0x0000FFFFFFFFF000ULL
#define AMD_NAVI31_GART_DEFAULT_APERTURE_BYTES (512ULL * 1024ULL * 1024ULL)
#define AMD_NAVI31_GART_MC_ADDRESS_MASK 0x0000FFFFFFFFFFFFULL
#define AMD_NAVI31_GART_HOLE_START_48 0x0000800000000000ULL
#define AMD_NAVI31_GART_HIGH_PLACEMENT_ALIGNMENT (4ULL * 1024ULL * 1024ULL * 1024ULL)
#define AMD_NAVI31_GART_MAX_PLAN_PAGES 512U

/* GFX10/11 PTE MTYPE field (bits 50:48), from pinned navi10_enum.h. */
#define AMD_NAVI31_GART_MTYPE_UC 3ULL

/* Upstream AMDGPU PTE bit assignments for GFX11. */
#define AMD_NAVI31_GART_PTE_VALID       (1ULL << 0)
#define AMD_NAVI31_GART_PTE_SYSTEM      (1ULL << 1)
#define AMD_NAVI31_GART_PTE_SNOOPED     (1ULL << 2)
#define AMD_NAVI31_GART_PTE_EXECUTABLE  (1ULL << 4)
#define AMD_NAVI31_GART_PTE_READABLE    (1ULL << 5)
#define AMD_NAVI31_GART_PTE_WRITEABLE   (1ULL << 6)
#define AMD_NAVI31_GART_PTE_MTYPE_SHIFT 48U
#define AMD_NAVI31_GART_GFX11_READ_ONLY_PTE_FLAGS \
    (AMD_NAVI31_GART_PTE_VALID | AMD_NAVI31_GART_PTE_SYSTEM | \
     AMD_NAVI31_GART_PTE_EXECUTABLE | AMD_NAVI31_GART_PTE_READABLE | \
     (AMD_NAVI31_GART_MTYPE_UC << AMD_NAVI31_GART_PTE_MTYPE_SHIFT))

#define AMD_NAVI31_GART_DMA_VERIFY_SUCCEEDED 1U
#define AMD_NAVI31_GART_DEVICE_READ 1U

typedef struct {
    amd_navi31_gart_u64 value;
} amd_navi31_iova_t;

typedef struct {
    amd_navi31_gart_u64 value;
} amd_navi31_gpu_va_t;

typedef struct {
    amd_navi31_gart_u64 value;
} amd_navi31_gart_pte_t;

/* Caller-side claim for planning only. Set dma_verify_succeeded after a
 * successful SYS_DEVICE_DMA_VERIFY for the complete AMD-Vi mapping. This
 * marker is forgeable and is not kernel-authenticated authority. */
typedef struct {
    amd_navi31_iova_t base;
    amd_navi31_gart_u32 page_count;
    amd_navi31_gart_u32 dma_verify_succeeded;
    amd_navi31_gart_u32 vendor_id;
    amd_navi31_gart_u32 device_id;
    amd_navi31_gart_u32 permissions;
    amd_navi31_gart_u32 sealed_read_only;
} amd_navi31_iova_lease_claim_t;

typedef enum {
    AMD_NAVI31_GART_CACHE_UNKNOWN = 0,
    AMD_NAVI31_GART_CACHE_UNCACHED = 1,
    AMD_NAVI31_GART_CACHE_CACHED = 2
} amd_navi31_gart_cache_policy_t;

/* CPU planner inputs are caller claims, even when copied from the kernel query:
 * user memory can be forged. Only a future kernel-owned installer may
 * authenticate its own live GMC/GART snapshot and exclusive reservation. */
typedef struct {
    amd_navi31_gart_u32 snapshot_claimed;
    amd_navi31_gart_u32 gart_range_reserved_claimed;
    amd_navi31_gart_u32 gc_ip_major;
    amd_navi31_gart_u32 gc_ip_minor;
    amd_navi31_gart_u32 gc_ip_revision;
    amd_navi31_gart_u32 cache_policy;
    amd_navi31_gpu_va_t aperture_base;
    amd_navi31_gart_u64 aperture_size;
    amd_navi31_gart_u64 reserved_offset;
    amd_navi31_gart_u64 mc_address_mask;
    amd_navi31_gart_u64 framebuffer_start;
    amd_navi31_gart_u64 framebuffer_end;
} amd_navi31_gart_runtime_geometry_t;

typedef struct {
    amd_navi31_gpu_va_t gpu_va;
    amd_navi31_iova_t system_iova;
    amd_navi31_gart_pte_t pte;
    amd_navi31_gart_u64 table_index;
} amd_navi31_gart_plan_entry_t;

typedef enum {
    AMD_NAVI31_GART_PLAN_BLOCKED = 0,
    AMD_NAVI31_GART_PLAN_CPU_ONLY = 1
} amd_navi31_gart_plan_status_t;

#define AMD_NAVI31_GART_BLOCKER_BAD_LEASE          (1U << 0)
#define AMD_NAVI31_GART_BLOCKER_BAD_GEOMETRY       (1U << 1)
#define AMD_NAVI31_GART_BLOCKER_CACHE_POLICY       (1U << 2)
#define AMD_NAVI31_GART_BLOCKER_OUTPUT_CAPACITY    (1U << 3)
#define AMD_NAVI31_GART_BLOCKER_UNTRUSTED_QUERY    (1U << 4)

/* Every CPU plan remains un-installable until a kernel-owned path proves GPU
 * reset/ownership and firmware state, discovers runtime IP/MC geometry,
 * allocates and CPU-maps a VRAM table, validates the live DMA ledger, writes
 * the root/table, and performs the source-required flush/enable sequence. */
#define AMD_NAVI31_GART_INSTALL_BLOCKED_NO_ROOT_OWNER (1U << 0)
#define AMD_NAVI31_GART_INSTALL_BLOCKED_NO_TABLE_MAP  (1U << 1)
#define AMD_NAVI31_GART_INSTALL_BLOCKED_NO_HDP_FLUSH  (1U << 2)
#define AMD_NAVI31_GART_INSTALL_BLOCKED_NO_TLB_FLUSH  (1U << 3)
#define AMD_NAVI31_GART_INSTALL_BLOCKED_NO_GART_ENABLE (1U << 4)
#define AMD_NAVI31_GART_INSTALL_BLOCKED_NO_DEVICE_RESET_OWNERSHIP (1U << 5)
#define AMD_NAVI31_GART_INSTALL_BLOCKED_NO_RUNTIME_IP_DISCOVERY (1U << 6)
#define AMD_NAVI31_GART_INSTALL_BLOCKED_NO_MC_FRAMEBUFFER_GEOMETRY (1U << 7)
#define AMD_NAVI31_GART_INSTALL_BLOCKED_NO_VRAM_TABLE_ALLOCATOR (1U << 8)
#define AMD_NAVI31_GART_INSTALL_BLOCKED_NO_CPU_VISIBLE_VRAM_TABLE (1U << 9)
#define AMD_NAVI31_GART_INSTALL_BLOCKED_NO_FIRMWARE_STATE (1U << 10)
#define AMD_NAVI31_GART_INSTALL_BLOCKED_NO_KERNEL_LEDGER_INSTALLER (1U << 11)
#define AMD_NAVI31_GART_INSTALL_BLOCKED_REQUIRED \
    (AMD_NAVI31_GART_INSTALL_BLOCKED_NO_ROOT_OWNER | \
     AMD_NAVI31_GART_INSTALL_BLOCKED_NO_TABLE_MAP | \
     AMD_NAVI31_GART_INSTALL_BLOCKED_NO_HDP_FLUSH | \
     AMD_NAVI31_GART_INSTALL_BLOCKED_NO_TLB_FLUSH | \
     AMD_NAVI31_GART_INSTALL_BLOCKED_NO_GART_ENABLE | \
     AMD_NAVI31_GART_INSTALL_BLOCKED_NO_DEVICE_RESET_OWNERSHIP | \
     AMD_NAVI31_GART_INSTALL_BLOCKED_NO_RUNTIME_IP_DISCOVERY | \
     AMD_NAVI31_GART_INSTALL_BLOCKED_NO_MC_FRAMEBUFFER_GEOMETRY | \
     AMD_NAVI31_GART_INSTALL_BLOCKED_NO_VRAM_TABLE_ALLOCATOR | \
     AMD_NAVI31_GART_INSTALL_BLOCKED_NO_CPU_VISIBLE_VRAM_TABLE | \
     AMD_NAVI31_GART_INSTALL_BLOCKED_NO_FIRMWARE_STATE | \
     AMD_NAVI31_GART_INSTALL_BLOCKED_NO_KERNEL_LEDGER_INSTALLER)

typedef struct {
    amd_navi31_gart_plan_status_t status;
    amd_navi31_gart_u32 blockers;
    amd_navi31_gart_u32 install_blockers;
    amd_navi31_gart_u32 entry_count;
    amd_navi31_gart_u32 hardware_actions;
} amd_navi31_gart_plan_result_t;

amd_navi31_gart_plan_status_t amd_navi31_gart_plan_read_only(
    const amd_navi31_iova_lease_claim_t *lease,
    const amd_navi31_gart_runtime_geometry_t *geometry,
    amd_navi31_gart_plan_entry_t *entries,
    amd_navi31_gart_u32 entry_capacity,
    amd_navi31_gart_plan_result_t *result);

/* Consume the typed kernel query as input to the CPU-only planner. The query
 * buffer is still caller-controlled and forgeable; this helper is not an
 * authenticity check or an install authority. The kernel's live Device DMA
 * ledger must be checked again by any future PTE installer. */
amd_navi31_gart_plan_status_t amd_navi31_gart_plan_from_kernel_query(
    const kernel_amd_gart_geometry_v1_t *query,
    const amd_navi31_iova_lease_claim_t *lease,
    amd_navi31_gart_plan_entry_t *entries,
    amd_navi31_gart_u32 entry_capacity,
    amd_navi31_gart_plan_result_t *result);

_Static_assert(AMD_NAVI31_GART_PAGE_SIZE == 4096ULL,
               "Navi 31 GART page size changed");
_Static_assert((AMD_NAVI31_GART_PTE_ADDRESS_MASK &
                (AMD_NAVI31_GART_PAGE_SIZE - 1ULL)) == 0ULL,
               "GART PTE address mask must exclude page-offset bits");
_Static_assert(AMD_NAVI31_GART_MC_ADDRESS_MASK ==
                   0x0000FFFFFFFFFFFFULL &&
               AMD_NAVI31_GART_HOLE_START_48 ==
                   0x0000800000000000ULL &&
               AMD_NAVI31_GART_HIGH_PLACEMENT_ALIGNMENT ==
                   0x100000000ULL,
               "Navi 31 MC/GART placement profile changed");
_Static_assert((AMD_NAVI31_GART_MTYPE_UC <<
                AMD_NAVI31_GART_PTE_MTYPE_SHIFT) == 0x0003000000000000ULL,
               "GFX11 UC MTYPE encoding changed");
_Static_assert(AMD_NAVI31_GART_GFX11_READ_ONLY_PTE_FLAGS ==
                   0x0003000000000033ULL &&
               (AMD_NAVI31_GART_GFX11_READ_ONLY_PTE_FLAGS &
                AMD_NAVI31_GART_PTE_WRITEABLE) == 0ULL,
               "GFX11 read-only GART PTE profile changed");

#endif
