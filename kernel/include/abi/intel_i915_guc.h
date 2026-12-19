#ifndef OS_ABI_INTEL_I915_GUC_H
#define OS_ABI_INTEL_I915_GUC_H

#include <stdint.h>

enum {
    OS_INTEL_I915_GUC_PLAN_STATUS_VALIDATED_BLOCKED = 1U,
};

enum {
    OS_INTEL_I915_GUC_PLAN_DEVICE_EXACT = 1U << 0,
    OS_INTEL_I915_GUC_PLAN_FIRMWARE_HASH_VALID = 1U << 1,
    OS_INTEL_I915_GUC_PLAN_CSS_VALID = 1U << 2,
    OS_INTEL_I915_GUC_PLAN_WOPCM_VALID = 1U << 3,
    OS_INTEL_I915_GUC_PLAN_GGTT_GEOMETRY_VALID = 1U << 4,
    /* Set only when the kernel found the exact sealed read-only DMA mapping
     * for this object on the selected PCI function. This IOVA is not GGTT. */
    OS_INTEL_I915_GUC_PLAN_DMA_LEASE_VALID = 1U << 5,
};

enum {
    OS_INTEL_I915_GUC_BLOCK_GT_OWNERSHIP_MISSING = 1U << 0,
    OS_INTEL_I915_GUC_BLOCK_GGTT_RESERVED_RANGE_MISSING = 1U << 1,
    OS_INTEL_I915_GUC_BLOCK_IOMMU_DMA_IOVA_MISSING = 1U << 2,
    OS_INTEL_I915_GUC_BLOCK_HARDWARE_WRITER_DISABLED = 1U << 3,
    /* WOPCM_VALID is a firmware-layout check; these report missing hardware
     * state and lifecycle pieces needed before a real load/start. */
    OS_INTEL_I915_GUC_BLOCK_WOPCM_HARDWARE_STATE_UNKNOWN = 1U << 4,
    OS_INTEL_I915_GUC_BLOCK_GUC_RESET_PATH_MISSING = 1U << 5,
    OS_INTEL_I915_GUC_BLOCK_GUC_INTERRUPT_PATH_MISSING = 1U << 6,
};

/* The plan syscall is deliberately read-only. All action bits must stay zero
 * until a separate GT ownership and hardware writer implementation exists. */
enum {
    OS_INTEL_I915_GUC_ACTION_PCI_WRITE = 1U << 0,
    OS_INTEL_I915_GUC_ACTION_MMIO_WRITE = 1U << 1,
    OS_INTEL_I915_GUC_ACTION_GGTT_PTE_WRITE = 1U << 2,
    OS_INTEL_I915_GUC_ACTION_DMA_START = 1U << 3,
    OS_INTEL_I915_GUC_ACTION_GUC_STARTED = 1U << 4,
};

typedef struct {
    uint32_t size;
    uint16_t version;
    uint16_t status;
    uint32_t flags;
    uint32_t blocker_flags;
    uint32_t hardware_action_flags;
    uint32_t reserved;
    uint64_t firmware_size_bytes;
    uint64_t css_ucode_dma_bytes;
    uint64_t rsa_offset_bytes;
    uint64_t rsa_bytes;
    uint64_t wopcm_base_bytes;
    uint64_t wopcm_size_bytes;
    uint64_t ggtt_gsm_phys;
    uint64_t ggtt_pte_table_bytes;
    uint64_t ggtt_aperture_bytes;
    uint64_t ggtt_offset_bytes;
    uint64_t dma_iova;
} kernel_intel_i915_guc_plan_t;

#define KERNEL_INTEL_I915_GUC_PLAN_V1_SIZE 112U

_Static_assert(sizeof(kernel_intel_i915_guc_plan_t) ==
                   KERNEL_INTEL_I915_GUC_PLAN_V1_SIZE,
               "Intel i915 GuC plan ABI v1 layout changed");

enum {
    OS_INTEL_I915_GUC_HW_STATE_STATUS_UNAVAILABLE = 1U,
    OS_INTEL_I915_GUC_HW_STATE_STATUS_OBSERVED_BLOCKED = 2U,
};

enum {
    OS_INTEL_I915_GUC_HW_VALID_DEVICE = 1U << 0,
    OS_INTEL_I915_GUC_HW_VALID_PCI_COMMAND = 1U << 1,
    OS_INTEL_I915_GUC_HW_VALID_GUC_STATUS = 1U << 2,
    OS_INTEL_I915_GUC_HW_VALID_DMA_CTRL = 1U << 3,
    OS_INTEL_I915_GUC_HW_VALID_WOPCM_SIZE = 1U << 4,
    OS_INTEL_I915_GUC_HW_VALID_GUC_WOPCM_OFFSET = 1U << 5,
    OS_INTEL_I915_GUC_HW_VALID_SHIM_CONTROL2 = 1U << 6,
};

enum {
    OS_INTEL_I915_GUC_HW_BLOCK_GT_OWNERSHIP_MISSING = 1U << 0,
    OS_INTEL_I915_GUC_HW_BLOCK_GGTT_RESERVED_RANGE_MISSING = 1U << 1,
    OS_INTEL_I915_GUC_HW_BLOCK_HARDWARE_WRITER_DISABLED = 1U << 2,
    OS_INTEL_I915_GUC_HW_BLOCK_GUC_RESET_PATH_MISSING = 1U << 3,
    OS_INTEL_I915_GUC_HW_BLOCK_GUC_INTERRUPT_PATH_MISSING = 1U << 4,
    OS_INTEL_I915_GUC_HW_BLOCK_PCI_MSE_DISABLED = 1U << 5,
    OS_INTEL_I915_GUC_HW_BLOCK_PCI_BME_ENABLED = 1U << 6,
    OS_INTEL_I915_GUC_HW_BLOCK_WRITABLE_MMIO_MAPPED = 1U << 7,
    OS_INTEL_I915_GUC_HW_BLOCK_FORCEWAKE_ALREADY_ACTIVE = 1U << 8,
    OS_INTEL_I915_GUC_HW_BLOCK_FORCEWAKE_ACK_TIMEOUT = 1U << 9,
    OS_INTEL_I915_GUC_HW_BLOCK_GUC_MMIO_UNAVAILABLE = 1U << 10,
    OS_INTEL_I915_GUC_HW_BLOCK_MSIX_TABLE_OVERLAP = 1U << 11,
    OS_INTEL_I915_GUC_HW_BLOCK_MSIX_TABLE_UNAVAILABLE = 1U << 12,
};

enum {
    OS_INTEL_I915_GUC_HW_FORCEWAKE_ACQUIRED = 1U << 0,
    OS_INTEL_I915_GUC_HW_FORCEWAKE_RELEASED = 1U << 1,
    OS_INTEL_I915_GUC_HW_FORCEWAKE_RELEASE_VERIFIED = 1U << 2,
};

/* The syscall exposes only fixed ADLP/Gen12 GuC fields decoded from five
 * pinned registers. It never returns an arbitrary MMIO offset or dword. */
typedef struct {
    uint32_t size;
    uint16_t version;
    uint16_t status;
    uint32_t valid_fields;
    uint32_t blocker_flags;
    uint32_t pci_command;
    uint32_t forcewake_flags;
    uint32_t guc_mia_reset;
    uint32_t guc_bootrom_status;
    uint32_t guc_ukernel_status;
    uint32_t guc_mia_status;
    uint32_t guc_auth_status;
    uint32_t dma_active;
    uint32_t wopcm_size_bytes;
    uint32_t wopcm_size_locked;
    uint32_t guc_wopcm_base_bytes;
    uint32_t guc_wopcm_offset_valid;
    uint32_t huc_loading_agent;
    uint32_t guc_is_privileged;
    uint32_t reserved;
} kernel_intel_i915_guc_hw_state_v1_t;

#define KERNEL_INTEL_I915_GUC_HW_STATE_V1_SIZE 76U

_Static_assert(sizeof(kernel_intel_i915_guc_hw_state_v1_t) ==
                   KERNEL_INTEL_I915_GUC_HW_STATE_V1_SIZE,
               "Intel i915 GuC hardware-state ABI v1 layout changed");

enum {
    OS_INTEL_I915_GUC_GGTT_SCAN_STATUS_RESERVED = 1U,
    OS_INTEL_I915_GUC_GGTT_SCAN_STATUS_BLOCKED = 2U,
};

enum {
    OS_INTEL_I915_GUC_GGTT_SCAN_VALID_DEVICE = 1U << 0,
    OS_INTEL_I915_GUC_GGTT_SCAN_VALID_DMA_LEASE = 1U << 1,
    OS_INTEL_I915_GUC_GGTT_SCAN_VALID_PCI_COMMAND = 1U << 2,
    OS_INTEL_I915_GUC_GGTT_SCAN_VALID_GEOMETRY = 1U << 3,
    OS_INTEL_I915_GUC_GGTT_SCAN_VALID_LIVE_ZERO_RANGE = 1U << 4,
    OS_INTEL_I915_GUC_GGTT_SCAN_VALID_RESERVATION = 1U << 5,
};

enum {
    OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_DEVICE_UNAVAILABLE = 1U << 0,
    OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_DMA_LEASE_UNAVAILABLE = 1U << 1,
    OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_PCI_MSE_DISABLED = 1U << 2,
    OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_PCI_BME_ENABLED = 1U << 3,
    OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_WRITABLE_MMIO_MAPPED = 1U << 4,
    OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_GEOMETRY_UNAVAILABLE = 1U << 5,
    OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_MSIX_TABLE_OVERLAP = 1U << 6,
    OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_MMIO_UNAVAILABLE = 1U << 7,
    OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_NO_ZERO_RANGE = 1U << 8,
    OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_RESERVATION_CONFLICT = 1U << 9,
    OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_RESERVATION_CHANGED = 1U << 10,
};

/* Observation-only live GGTT PTE scan result for the exact 84-page ADLP GuC
 * stage. A returned offset is an OS software reservation only: this call
 * writes no PTE and does not prove reset, display handoff, or permission to
 * DMA/start. The separate PTE-update syscall is the only writer. */
typedef struct {
    uint32_t size;
    uint16_t version;
    uint16_t status;
    uint32_t valid_fields;
    uint32_t blocker_flags;
    uint64_t ggtt_gsm_phys;
    uint64_t ggtt_pte_table_bytes;
    uint64_t ggtt_aperture_bytes;
    uint64_t ggtt_offset_bytes;
    uint64_t dma_iova;
    uint64_t page_count;
    uint64_t reservation_cookie;
} kernel_intel_i915_guc_ggtt_scan_v1_t;

#define KERNEL_INTEL_I915_GUC_GGTT_SCAN_V1_SIZE 72U

_Static_assert(sizeof(kernel_intel_i915_guc_ggtt_scan_v1_t) ==
                   KERNEL_INTEL_I915_GUC_GGTT_SCAN_V1_SIZE,
               "Intel i915 GuC GGTT scan ABI v1 layout changed");

enum {
    OS_INTEL_I915_GUC_GGTT_PTE_ACTION_INSTALL = 0U,
    OS_INTEL_I915_GUC_GGTT_PTE_ACTION_REMOVE = 1U,
};

enum {
    OS_INTEL_I915_GUC_GGTT_PTE_STATUS_INSTALLED = 1U,
    OS_INTEL_I915_GUC_GGTT_PTE_STATUS_REMOVED = 2U,
    OS_INTEL_I915_GUC_GGTT_PTE_STATUS_BLOCKED = 3U,
};

enum {
    OS_INTEL_I915_GUC_GGTT_PTE_VALID_DEVICE = 1U << 0,
    OS_INTEL_I915_GUC_GGTT_PTE_VALID_DMA_LEASE = 1U << 1,
    OS_INTEL_I915_GUC_GGTT_PTE_VALID_PCI_COMMAND = 1U << 2,
    OS_INTEL_I915_GUC_GGTT_PTE_VALID_GEOMETRY = 1U << 3,
    OS_INTEL_I915_GUC_GGTT_PTE_VALID_RESERVATION = 1U << 4,
    /* The 84 entries are currently owned (installed) or verified removed. */
    OS_INTEL_I915_GUC_GGTT_PTE_VALID_INSTALLED = 1U << 5,
    OS_INTEL_I915_GUC_GGTT_PTE_VALID_REMOVED = 1U << 6,
};

enum {
    OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_DEVICE_UNAVAILABLE = 1U << 0,
    OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_DMA_LEASE_UNAVAILABLE = 1U << 1,
    OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_PCI_MSE_DISABLED = 1U << 2,
    OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_PCI_BME_ENABLED = 1U << 3,
    OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_WRITABLE_MMIO_MAPPED = 1U << 4,
    OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_GEOMETRY_UNAVAILABLE = 1U << 5,
    OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_MSIX_TABLE_OVERLAP = 1U << 6,
    OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_MMIO_UNAVAILABLE = 1U << 7,
    OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_RESERVATION_MISSING = 1U << 8,
    OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_RESERVATION_CHANGED = 1U << 9,
    OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_ALREADY_INSTALLED = 1U << 10,
    OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_NOT_INSTALLED = 1U << 11,
    OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_RANGE_NOT_ZERO = 1U << 12,
    OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_OWNED_VALUE_MISMATCH = 1U << 13,
    OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_FORCEWAKE_ALREADY_ACTIVE = 1U << 14,
    OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_FORCEWAKE_ACK_TIMEOUT = 1U << 15,
    OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_CLEANUP_INCOMPLETE = 1U << 16,
    OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_STAGE_CONTENT_MISMATCH = 1U << 17,
    /* Remove kept the installed-ownership bit, reservation, and DMA pin:
     * at least one non-zero reserved entry was not provably written by this
     * reservation, or the post-invalidate readback was not entirely zero.
     * The same remove may be retried with the same cookie once the foreign
     * condition is resolved. */
    OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_PARTIAL_ROLLBACK_PENDING = 1U << 18,
};

enum {
    OS_INTEL_I915_GUC_GGTT_PTE_ACTION_PTE_WRITTEN = 1U << 0,
    OS_INTEL_I915_GUC_GGTT_PTE_ACTION_PTE_ZEROED = 1U << 1,
    OS_INTEL_I915_GUC_GGTT_PTE_ACTION_TLB_INVALIDATED = 1U << 2,
    OS_INTEL_I915_GUC_GGTT_PTE_ACTION_FORCEWAKE_ACQUIRED = 1U << 3,
    OS_INTEL_I915_GUC_GGTT_PTE_ACTION_FORCEWAKE_RELEASED = 1U << 4,
    /* A remove selectively zeroed only the entries proven to belong to this
     * reservation and could not verify the entire 84-entry range as zero. */
    OS_INTEL_I915_GUC_GGTT_PTE_ACTION_PTE_PARTIAL_ROLLBACK = 1U << 5,
};

/* Reversible Gen12 GGTT PTE update for the exact reserved ADLP GuC stage.
 * The kernel accepts only the live per-device reservation, the exact sealed
 * read-only DMA lease, and the exact staged MemoryObject. It writes only the
 * reserved 84 PTE entries and performs the upstream Gen12 GuC TLB invalidation
 * register write. Install records a per-entry write ledger; remove zeroes only
 * entries whose ledger bit is set and whose live value still equals the PTE
 * plan for the same sealed lease and cookie. Foreign entries are never
 * overwritten, and ownership, the reservation, and the DMA pin are released
 * only after invalidation and a full 84-entry zero readback. It never enables
 * Bus Master, uploads or starts GuC, resets the device, or exposes the PTE
 * window to Ring 3. */
typedef struct {
    uint32_t size;
    uint16_t version;
    uint16_t status;
    uint32_t valid_fields;
    uint32_t blocker_flags;
    uint32_t action_flags;
    uint32_t reserved;
    uint64_t ggtt_gsm_phys;
    uint64_t ggtt_pte_table_bytes;
    uint64_t ggtt_aperture_bytes;
    uint64_t ggtt_offset_bytes;
    uint64_t dma_iova;
    uint64_t page_count;
    uint64_t reservation_cookie;
} kernel_intel_i915_guc_ggtt_pte_v1_t;

#define KERNEL_INTEL_I915_GUC_GGTT_PTE_V1_SIZE 80U

_Static_assert(sizeof(kernel_intel_i915_guc_ggtt_pte_v1_t) ==
                   KERNEL_INTEL_I915_GUC_GGTT_PTE_V1_SIZE,
               "Intel i915 GuC GGTT PTE ABI v1 layout changed");

#endif
