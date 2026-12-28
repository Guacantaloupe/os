#ifndef KERNEL_VTD_H
#define KERNEL_VTD_H

#include <stdint.h>
#include "dma_types.h"

/* Intel VT-d: DMA isolation. Every requester covered by the active DRHD gets
 * a context; absent contexts are denied by translation. Requesters outside a
 * scoped DRHD remain bus-master-disabled and cannot receive a domain. Each
 * domain maps IOVAs to physical frames via second-level page tables. */

typedef struct vtd_domain {
    uint64_t slpt_root; /* second-level page table root (physical) */
    uint32_t did;       /* domain id */
    uint32_t mapped_pages;
    uint32_t table_pages;
    uint32_t dma_buffers; /* live vtd_dma_buffer_t references */
    uint8_t bus, dev, fn;
    uint8_t active;
    uint8_t aw; /* 1: 39-bit/3-level second-level tables, 2: 48-bit/4-level */
    uint64_t iova_cursor;
} vtd_domain_t;

typedef iommu_unmap_range_t vtd_unmap_range_t;

typedef struct {
    vtd_domain_t *domain;
    void *virtual_address;
    uint64_t physical_address;
    uint64_t iova;
    uint64_t pages;
    uint8_t permissions;
} vtd_dma_buffer_t;

#define VTD_DOMAIN_MAX_MAPPED_PAGES IOMMU_DOMAIN_MAX_MAPPED_PAGES /* 128 MiB */
#define VTD_DOMAIN_MAX_TABLE_PAGES 256U /* Includes root; 128 MiB needs ~67 */
#define VTD_MAX_TABLE_PAGES_TOTAL 4096U /* 16 MiB across all device domains */
#define VTD_MAX_MAPPED_PAGES_TOTAL 65536U /* 256 MiB across all device domains */

enum {
    VTD_DMA_READ = 1,  /* device may read host memory */
    VTD_DMA_WRITE = 2, /* device may write host memory */
};

/* Parse DMAR, require one segment-0 remapping unit with INCLUDE_PCI_ALL or
 * validated endpoint/bridge scopes, validate paging/domain/drain capabilities,
 * build root/context tables, and enable translation. Requesters outside a
 * scoped unit cannot receive a domain. Multiple units and nonzero segments
 * fail closed. Register-based invalidation versions above 5 require queued
 * invalidation support. */
int vtd_init(uint64_t hhdm);

/* Create a domain for a PCI device and attach it (context entry). */
vtd_domain_t *vtd_domain_create(uint8_t bus, uint8_t dev, uint8_t fn);
/* True only when a present context entry is attached to this requester. */
int vtd_device_translation_ready(uint8_t bus, uint8_t dev, uint8_t fn);
/* Permanently block new DMA contexts and detach every requester. Returns zero
 * only after the global invalidation/drain completes. */
int vtd_fail_closed(void);

/* Map `pages` physical frames at `iova` using explicit device permissions.
 * This function disables PCI Bus Master. The caller must complete
 * vtd_flush_caches() before re-enabling after success. A partial failure
 * rolls back, invalidates/drains, and reclaims empty tables before returning. */
int vtd_dma_map(vtd_domain_t *dom, uint64_t iova, uint64_t phys,
                uint64_t pages, uint8_t permissions);
/* Clear mappings, invalidate/drain VT-d caches, then reclaim empty tables. */
int vtd_dma_unmap(vtd_domain_t *dom, uint64_t iova, uint64_t pages);
/* Allocate zeroed, page-aligned backing and map it into one device domain.
 * `buffer` must be zero-initialized. Bus Master remains disabled after map;
 * the caller enables it only after programming the device. Free stops Bus
 * Master, drains/removes translations, then releases backing. Free all such
 * buffers before disabling or destroying their domain. */
int vtd_dma_buffer_alloc(vtd_domain_t *dom, uint64_t iova, uint64_t pages,
                         uint8_t permissions, vtd_dma_buffer_t *buffer);
/* Allocate a 32-bit-compatible IOVA from the domain aperture, skipping any
 * mappings already present in the domain. The allocation is page-aligned. */
int vtd_dma_buffer_alloc_auto(vtd_domain_t *dom, uint64_t pages,
                             uint8_t permissions, vtd_dma_buffer_t *buffer);
int vtd_dma_buffer_free(vtd_domain_t *dom, vtd_dma_buffer_t *buffer);
/* Translate only addresses wholly contained in a live DMA buffer. These
 * helpers are for hardware descriptors that store an IOVA while CPU code
 * retains the mapped virtual address; they never resolve arbitrary domain
 * mappings or accept a range crossing the allocation boundary. */
int vtd_dma_buffer_iova(const vtd_dma_buffer_t *buffer,
                        const void *virtual_address, uint64_t length,
                        uint64_t *iova_out);
int vtd_dma_buffer_resolve(const vtd_dma_buffer_t *buffer, uint64_t iova,
                           uint64_t length, void **virtual_address_out);
/* Remove sorted, non-overlapping ranges with one IOTLB invalidation/drain. */
int vtd_dma_unmap_batch(vtd_domain_t *dom,
                        const vtd_unmap_range_t *ranges, uint32_t count);
/* Detach a device from translation and drain translated reads/writes before
 * backing pages or page tables can be reclaimed. The domain cannot reactivate.
 * Returns -1 with all state retained while DMA buffer references remain. */
int vtd_domain_disable(vtd_domain_t *dom);
int vtd_domain_destroy(vtd_domain_t *dom);

/* Invalidate context cache + IOTLB (global). Call after a batch of
 * domain/mapping changes; QEMU replays pending DMAs on invalidation,
 * so invalidate only when all mappings are in place. */
void vtd_flush_caches(void);

/* Fault recording: returns 1, fills details, and returns the exact ring slot
 * that must be cleared after the caller has safely queued the event. */
int vtd_fault_pending(uint64_t *fault_addr, uint32_t *reason,
                      uint16_t *source_id, uint32_t *record_index);
void vtd_fault_clear(uint32_t record_index);
int vtd_fault_overflow_pending(void);
void vtd_fault_overflow_clear(void);

#endif
