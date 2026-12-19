#ifndef KERNEL_IOMMU_DMA_TYPES_H
#define KERNEL_IOMMU_DMA_TYPES_H

#include <stdint.h>

/* Backend-neutral capacity limits. The page cap bounds translated DMA state;
 * the mapping-record cap independently bounds per-device cleanup batches and
 * auto-IOVA collision retries. Keep them separate so raising the page capacity
 * does not grow fixed cleanup arrays or turn unmap into unbounded work. */
#define IOMMU_DOMAIN_MAX_MAPPED_PAGES 32768U /* 128 MiB per device domain */
#define IOMMU_DOMAIN_MAX_MAPPING_RECORDS 4096U

_Static_assert(IOMMU_DOMAIN_MAX_MAPPED_PAGES <= 32768U,
               "IOMMU per-domain page cap exceeds the audited 128 MiB bound");
_Static_assert(IOMMU_DOMAIN_MAX_MAPPING_RECORDS <= 4096U,
               "IOMMU cleanup-record cap exceeds the audited bound");
_Static_assert(IOMMU_DOMAIN_MAX_MAPPING_RECORDS <=
                   IOMMU_DOMAIN_MAX_MAPPED_PAGES,
               "IOMMU mapping-record cap exceeds the page cap");

/* Backend-neutral shape for a set of IOVA ranges to remove atomically. */
typedef struct {
    uint64_t iova;
    uint64_t pages;
} iommu_unmap_range_t;

#endif
