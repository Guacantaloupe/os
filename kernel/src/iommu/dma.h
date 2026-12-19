#ifndef KERNEL_IOMMU_DMA_H
#define KERNEL_IOMMU_DMA_H

#include <stdint.h>
#include "dma_types.h"

/* Callers hold only this opaque domain. Architecture/backend state stays in
 * the selected IOMMU implementation. */
typedef struct iommu_domain iommu_domain_t;

typedef struct {
    iommu_domain_t *domain;
    void *virtual_address;
    uint64_t physical_address;
    uint64_t iova;
    uint64_t pages;
    uint8_t permissions;
    void *backend_private;
} iommu_dma_buffer_t;

enum {
    IOMMU_DMA_READ = 1,  /* device may read host memory */
    IOMMU_DMA_WRITE = 2, /* device may write host memory */
};

/* Initializes the backend declared by firmware topology. x86-64 selects VT-d
 * for DMAR or the narrow AMD-Vi backend for IVRS; unsupported or ambiguous
 * topology leaves DMA unavailable and fail-closed. */
int iommu_init(uint64_t hhdm);
int iommu_available(void);
int iommu_device_translation_ready(uint8_t bus, uint8_t dev, uint8_t fn);

/* One isolated DMA domain per PCI requester. */
iommu_domain_t *iommu_domain_create(uint8_t bus, uint8_t dev, uint8_t fn);
int iommu_dma_map(iommu_domain_t *domain, uint64_t iova, uint64_t physical,
                  uint64_t pages, uint8_t permissions);
int iommu_dma_unmap(iommu_domain_t *domain, uint64_t iova, uint64_t pages);
int iommu_dma_unmap_batch(iommu_domain_t *domain,
                          const iommu_unmap_range_t *ranges,
                          uint32_t count);

/* Buffers own their backend mapping until successfully freed. Initialize
 * each output buffer to zero before first use. */
int iommu_dma_buffer_alloc(iommu_domain_t *domain, uint64_t iova,
                           uint64_t pages, uint8_t permissions,
                           iommu_dma_buffer_t *buffer);
int iommu_dma_buffer_alloc_auto(iommu_domain_t *domain, uint64_t pages,
                                uint8_t permissions,
                                iommu_dma_buffer_t *buffer);
int iommu_dma_buffer_free(iommu_domain_t *domain,
                          iommu_dma_buffer_t *buffer);
int iommu_dma_buffer_iova(const iommu_dma_buffer_t *buffer,
                          const void *virtual_address, uint64_t length,
                          uint64_t *iova_out);
int iommu_dma_buffer_resolve(const iommu_dma_buffer_t *buffer, uint64_t iova,
                             uint64_t length, void **virtual_address_out);

/* Invalidate mapping changes, or permanently deny new domains after a global
 * quarantine. These report failures so callers can retain DMA backing and
 * domain state whenever isolation/drain is unproven. */
void iommu_flush(void);
int iommu_fail_closed(void);

/* The fault record index is returned to the caller and cleared only after the
 * event has been safely recorded by the fault monitor. */
int iommu_fault_pending(uint64_t *fault_addr, uint32_t *reason,
                        uint16_t *source_id, uint32_t *record_index);
void iommu_fault_clear(uint32_t record_index);
int iommu_fault_overflow_pending(void);
void iommu_fault_overflow_clear(void);

/* Disable detaches a requester and drains translated reads/writes. The domain
 * cannot be reactivated. A nonzero return means state is retained and callers
 * must preserve all mapped backing. Destroy frees metadata only on success. */
int iommu_domain_disable(iommu_domain_t *domain);
int iommu_domain_destroy(iommu_domain_t *domain);

#endif
