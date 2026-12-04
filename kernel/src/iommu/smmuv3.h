#ifndef KERNEL_IOMMU_SMMUV3_H
#define KERNEL_IOMMU_SMMUV3_H

#include <stdint.h>

#include "../arch/aarch64/fdt.h"

typedef struct {
    uint64_t physical_base;
    uint32_t idr0;
    uint32_t idr1;
    uint32_t idr2;
    uint32_t idr3;
    uint32_t idr5;
    uint32_t iidr;
    uint32_t cr0;
    uint32_t cr0ack;
    uint32_t gbpa;
    uint8_t stream_id_bits;
    uint8_t command_queue_log2;
    uint8_t event_queue_log2;
    uint8_t pri_queue_log2;
    uint8_t stage1_supported;
    uint8_t stage2_supported;
    uint8_t two_level_stream_table_supported;
    uint8_t aarch64_walk_supported;
    uint8_t little_endian_walk_supported;
    uint8_t coherent_walk_supported;
    uint8_t granule_4k_supported;
    uint8_t output_address_bits;
    uint8_t tables_preset;
    uint8_t queues_preset;
    uint8_t relaxed_ordering_supported;
    uint8_t control_idle_at_probe;
    uint8_t gbpa_update_at_probe;
    uint8_t default_deny_candidate;
    uint8_t smmu_enabled_at_probe;
} smmuv3_caps_t;

typedef struct {
    uint64_t event_count;
    uint64_t event_overflows;
    uint64_t last_event[4];
    uint32_t gerror_bits;
    uint8_t fault_reporting_ready;
    uint8_t translation_enabled;
    uint8_t fail_closed;
} smmuv3_fault_status_t;

/* Kernel-only, per-StreamID Stage-2 DMA domain. Treat the handle as opaque;
 * callers must keep the device bus-master disabled and drain outstanding DMA
 * before changing mappings or destroying the domain. */
typedef struct smmuv3_dma_domain smmuv3_dma_domain_t;

enum {
    SMMUV3_DMA_READ = 1U << 0,
    SMMUV3_DMA_WRITE = 1U << 1,
    SMMUV3_DMA_INPUT_BITS = 39U,
    SMMUV3_DMA_MAX_PAGES = 4096U,
    SMMUV3_DMA_MAX_MAPPED_PAGES_TOTAL = 65536U,
    SMMUV3_DMA_MAX_PAGE_TABLE_PAGES_TOTAL = 8192U,
};

enum {
    SMMUV3_DMA_ERROR = -1,
    /* Hardware invalidation failed after a page-table update. Keep all
     * potentially reachable MemoryObject pins until the domain is detached. */
    SMMUV3_DMA_ERROR_FAIL_CLOSED = -2,
};

enum {
    SMMUV3_PROBE_ERROR_INVALID_ARGUMENT = -1,
    SMMUV3_PROBE_ERROR_MEMMAP_REJECTED = -2,
    SMMUV3_PROBE_ERROR_MMIO_CONFLICT = -3,
    SMMUV3_PROBE_ERROR_VIRTUAL_MAP = -4,
    SMMUV3_PROBE_ERROR_INVALID_ID = -5,
};

enum {
    SMMUV3_PREPARE_ERROR_UNSUPPORTED = -1,
    SMMUV3_PREPARE_ERROR_ALREADY_ACTIVE = -2,
    SMMUV3_PREPARE_ERROR_ALLOCATION = -3,
    SMMUV3_PREPARE_ERROR_ADDRESS_RANGE = -4,
    SMMUV3_PREPARE_ERROR_REGISTER_STATE = -5,
    SMMUV3_PREPARE_ERROR_QUEUE = -6,
    SMMUV3_PREPARE_ERROR_MAPPING = -7,
};

/* Read SMMUv3 identification registers without changing hardware state.
 * Returns one of SMMUV3_PROBE_ERROR_* on failure and 0 after a valid
 * identification read. On an invalid-ID failure, caps contains the raw
 * values for diagnostics. */
int smmuv3_probe(uint64_t physical_base, uint64_t register_window_size,
                 smmuv3_caps_t *caps);

/* Keep translation disabled and make globally bypassed transactions abort. */
int smmuv3_enable_global_abort(uint64_t physical_base,
                               uint64_t register_window_size,
                               uint32_t *gbpa_after);

/* Allocate a command queue and two-level stream table, program their base
 * registers, and enable only CMDQ. This requires the global-bypass abort to
 * be active and keeps SMMUEN clear, so no PCI requester can DMA yet. */
int smmuv3_prepare_isolated_mode(uint64_t physical_base,
                                 uint64_t register_window_size,
                                 const smmuv3_caps_t *caps);

/* Allocate/enable EVTQ and install exclusive kernel handlers for the
 * firmware-described event and global-error routes. This leaves SMMUEN clear;
 * call smmuv3_enable_isolated_translation() after requester quiescence. */
int smmuv3_enable_fault_reporting(const fdt_smmuv3_irqs_t *irqs);
/* Enable translation only after PCI requesters have been quiesced and fault
 * reporting is live. Every StreamID remains deny-by-default until a private
 * domain is explicitly installed. */
int smmuv3_enable_isolated_translation(void);
/* Copy the latest bounded fault state for diagnostics or supervisor policy. */
int smmuv3_get_fault_status(smmuv3_fault_status_t *status);

/* Bind one StreamID to a private Stage-2 translation table. SMMUEN and fault
 * reporting must be active. The device must be quiesced by the caller. */
smmuv3_dma_domain_t *smmuv3_dma_domain_create(uint32_t stream_id);
/* Map/unmap contiguous, pinned physical RAM at page granularity. `permissions`
 * is a bitwise OR of SMMUV3_DMA_READ and SMMUV3_DMA_WRITE. Ordinary validation
 * errors return SMMUV3_DMA_ERROR. If an update reached hardware before an
 * invalidation failed, return SMMUV3_DMA_ERROR_FAIL_CLOSED and retain pins. */
int smmuv3_dma_domain_map(smmuv3_dma_domain_t *domain, uint64_t iova,
                          uint64_t physical, uint32_t page_count,
                          uint32_t permissions);
int smmuv3_dma_domain_unmap(smmuv3_dma_domain_t *domain, uint64_t iova,
                            uint32_t page_count);
/* True only while the SMMU and this live, attached domain can accept DMA. */
int smmuv3_dma_domain_ready(smmuv3_dma_domain_t *domain);
/* Detach a domain from its StreamID and synchronously invalidate the STE and
 * VMID. The caller must first stop the requester and drain its DMA queues.
 * After success, new transactions cannot use this domain; backing pins may be
 * released even if page mappings remain. */
int smmuv3_dma_domain_disable(smmuv3_dma_domain_t *domain);
/* Destroy a detached domain (possibly with mappings still present), or an
 * attached but empty domain. Page tables are released only after validation
 * and invalidation; on failure the handle and its accounting remain live. */
int smmuv3_dma_domain_destroy(smmuv3_dma_domain_t *domain);

#endif
