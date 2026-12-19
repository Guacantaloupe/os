#ifndef KERNEL_AMDVI_H
#define KERNEL_AMDVI_H

#include <stdint.h>
#include "dma_types.h"

/* Read-only ACPI IVRS discovery. This parser never maps AMD-Vi registers,
 * changes PCI Bus Master state, installs translation tables, or grants DMA.
 * A successful result means only that the portions reported below were
 * bounded and parsed; it does not mean that DMA isolation is available. */
enum {
    AMDVI_DISCOVERY_MALFORMED = -1,
    AMDVI_DISCOVERY_NO_TABLE = 0,
    AMDVI_DISCOVERY_PARSED = 1,
    AMDVI_DISCOVERY_PARSED_WITH_UNSUPPORTED = 2,
};

enum {
    AMDVI_IVRS_UNSUPPORTED_NONZERO_SEGMENT = 1U << 0,
    AMDVI_IVRS_UNSUPPORTED_IVMD = 1U << 1,
    AMDVI_IVRS_UNSUPPORTED_IVHD_40 = 1U << 2,
    AMDVI_IVRS_UNSUPPORTED_UNKNOWN_SUBTABLE = 1U << 3,
    AMDVI_IVRS_UNSUPPORTED_UNKNOWN_DEVICE_ENTRY = 1U << 4,
    AMDVI_IVRS_UNSUPPORTED_HID_SCOPE = 1U << 5,
    AMDVI_IVRS_UNSUPPORTED_ALIAS_SCOPE = 1U << 6,
    AMDVI_IVRS_UNSUPPORTED_OPAQUE_DEVICE_ENTRIES = 1U << 7,
};

/* Reasons why the read-only table shape is not the deliberately narrow
 * candidate accepted by the first AMD-Vi backend bring-up. A clear mask is
 * only a firmware-topology precondition; hardware capabilities, requester
 * routing, translation setup, and DMA drain still require independent checks. */
enum {
    AMDVI_DMA_TOPOLOGY_NOT_ONE_IVHD11 = 1U << 0,
    AMDVI_DMA_TOPOLOGY_NONZERO_SEGMENT = 1U << 1,
    AMDVI_DMA_TOPOLOGY_IVHD_FLAGS = 1U << 2,
    AMDVI_DMA_TOPOLOGY_MMIO_BASE = 1U << 3,
    AMDVI_DMA_TOPOLOGY_NOT_ALL_REQUESTERS = 1U << 4,
    AMDVI_DMA_TOPOLOGY_DEVICE_ENTRY_FLAGS = 1U << 5,
    AMDVI_DMA_TOPOLOGY_IVMD_PRESENT = 1U << 6,
    AMDVI_DMA_TOPOLOGY_UNSUPPORTED_SUBTABLE = 1U << 7,
    AMDVI_DMA_TOPOLOGY_EFR2_UNSUPPORTED = 1U << 8,
    AMDVI_DMA_TOPOLOGY_IVHD_PAIR = 1U << 9,
    AMDVI_DMA_TOPOLOGY_REQUESTER_SCOPE = 1U << 10,
};

typedef struct {
    uint32_t table_length;
    uint32_t subtable_count;
    uint32_t iommu_unit_count;
    uint32_t segment0_unit_count;
    uint32_t nonzero_segment_unit_count;
    uint32_t device_entry_count;
    uint32_t ivmd_block_count;
    uint32_t unknown_subtable_count;
    uint32_t unknown_device_entry_count;
    uint32_t hid_scope_count;
    uint32_t alias_scope_count;
    uint32_t opaque_device_entry_subtable_count;
    uint32_t all_requester_entry_count;
    uint32_t unsupported_reasons;
    uint32_t dma_topology_reasons;
    uint32_t ivinfo;
    uint64_t first_unit_mmio_base;
    uint64_t first_unit_efr;
    uint64_t first_unit_efr2;
    uint16_t first_unit_capability_pointer;
    uint16_t first_unit_device_id;
    uint16_t first_unit_segment;
    uint16_t first_unit_info;
    uint8_t first_unit_type;
    uint8_t first_unit_flags;
    uint8_t has_ivmd;
    uint8_t fully_parsed;
    uint8_t dma_topology_candidate;
    uint8_t reserved;
} amdvi_ivrs_info_t;

typedef struct {
    uint32_t pci_capability;
    uint64_t efr;
    uint64_t efr2;
    uint64_t mmio_virtual;
    uint64_t pci_mmio_base;
    uint8_t hardware_validated;
    uint8_t efr_valid;
    uint8_t translation_was_enabled;
    uint8_t firmware_state_clean;
} amdvi_hardware_info_t;

typedef struct amdvi_domain {
    uint64_t slpt_root;
    uint32_t did;
    uint32_t mapped_pages;
    uint32_t table_pages;
    uint32_t dma_buffers;
    uint8_t bus, dev, fn;
    uint8_t active;
    uint8_t detached;
    uint8_t reserved;
    uint64_t iova_cursor;
} amdvi_domain_t;

typedef iommu_unmap_range_t amdvi_unmap_range_t;

typedef struct {
    amdvi_domain_t *domain;
    void *virtual_address;
    uint64_t physical_address;
    uint64_t iova;
    uint64_t pages;
    uint8_t permissions;
} amdvi_dma_buffer_t;

enum {
    AMDVI_DMA_READ = 1,
    AMDVI_DMA_WRITE = 2,
};

#define AMDVI_DOMAIN_MAX_MAPPED_PAGES IOMMU_DOMAIN_MAX_MAPPED_PAGES /* 128 MiB */

/* Discover and structurally inspect the firmware IVRS table. `hhdm` is the
 * kernel's higher-half direct-map offset. IVHD 0x10/0x11 and known fixed or
 * HID device entries are bounds-checked; opaque/reserved entries are reported
 * unsupported. IVMD descriptors are bounds/overflow checked but unsupported
 * for any future DMA backend until their unity/exclusion semantics are used.
 * No result from this function authorizes DMA. `dma_topology_candidate` is
 * set only for one segment-0 IVHD 0x11 with zero global flags, a nonzero
 * page-aligned register base, no IVMD/unknown subtables, and exactly one
 * zero-flag DEV_ALL entry, and EFR2 == 0. The backend must still validate the
 * PCI capability and MMIO register image and complete its own fail-closed
 * initialization. */
int amdvi_ivrs_discover(uint64_t hhdm, amdvi_ivrs_info_t *out);

/* Read-only hardware identity/capability probe for the above candidate. It
 * validates the IVHD-referenced PCI capability and its programmed MMIO base,
 * maps only the 16-KiB standard register window, and compares MMIO EFR/EFR2
 * with IVRS. It never writes AMD-Vi registers or changes PCI configuration. */
int amdvi_hardware_probe(const amdvi_ivrs_info_t *ivrs,
                         amdvi_hardware_info_t *out);

/* The DMA backend accepts only the narrowly parsed segment-0 DEV_ALL unit,
 * EFR2==0, cold/disabled firmware state, and the exact PCI/MMIO identity above.
 * It programs default-deny DTEs before enabling translation. */
int amdvi_init(uint64_t hhdm);
int amdvi_device_translation_ready(uint8_t bus, uint8_t dev, uint8_t fn);
amdvi_domain_t *amdvi_domain_create(uint8_t bus, uint8_t dev, uint8_t fn);
int amdvi_dma_map(amdvi_domain_t *dom, uint64_t iova, uint64_t phys,
                  uint64_t pages, uint8_t permissions);
/* Direct unmap requires an active attached domain. If disable/destroy first
 * fails because buffers are still owned, buffer_free may drain its retained
 * mapping from the deny-only detached domain before destroy is retried. */
int amdvi_dma_unmap(amdvi_domain_t *dom, uint64_t iova, uint64_t pages);
int amdvi_dma_unmap_batch(amdvi_domain_t *dom,
                          const amdvi_unmap_range_t *ranges,
                          uint32_t count);
int amdvi_dma_buffer_alloc(amdvi_domain_t *dom, uint64_t iova,
                           uint64_t pages, uint8_t permissions,
                           amdvi_dma_buffer_t *buffer);
int amdvi_dma_buffer_alloc_auto(amdvi_domain_t *dom, uint64_t pages,
                                uint8_t permissions,
                                amdvi_dma_buffer_t *buffer);
int amdvi_dma_buffer_free(amdvi_domain_t *dom,
                          amdvi_dma_buffer_t *buffer);
int amdvi_dma_buffer_iova(const amdvi_dma_buffer_t *buffer,
                          const void *virtual_address, uint64_t length,
                          uint64_t *iova_out);
int amdvi_dma_buffer_resolve(const amdvi_dma_buffer_t *buffer, uint64_t iova,
                             uint64_t length, void **virtual_address_out);
int amdvi_domain_disable(amdvi_domain_t *dom);
int amdvi_domain_destroy(amdvi_domain_t *dom);
int amdvi_fail_closed(void);
void amdvi_flush(void);
int amdvi_fault_pending(uint64_t *fault_addr, uint32_t *reason,
                        uint16_t *source_id, uint32_t *record_index);
void amdvi_fault_clear(uint32_t record_index);
int amdvi_fault_overflow_pending(void);
void amdvi_fault_overflow_clear(void);

#endif
