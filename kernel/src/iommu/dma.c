#include "dma.h"

#include "amdvi.h"
#include "vtd.h"
#include "../arch/x86_64/acpi.h"
#include "../mm/kmalloc.h"
#include "../string.h"

typedef enum {
    IOMMU_BACKEND_NONE = 0,
    IOMMU_BACKEND_VTD,
    IOMMU_BACKEND_AMDVI,
} iommu_backend_kind_t;

struct iommu_domain {
    iommu_backend_kind_t backend;
    void *backend_domain;
};

typedef struct {
    iommu_backend_kind_t backend;
    union {
        vtd_dma_buffer_t vtd;
        amdvi_dma_buffer_t amdvi;
    } state;
} iommu_dma_private_t;

static iommu_backend_kind_t iommu_backend;
static int iommu_ready;

static vtd_domain_t *iommu_vtd_domain(iommu_domain_t *domain) {
    if (!domain || domain->backend != IOMMU_BACKEND_VTD ||
        !domain->backend_domain) return 0;
    return (vtd_domain_t *)domain->backend_domain;
}

static uint8_t iommu_vtd_permissions(uint8_t permissions) {
    uint8_t result = 0;
    if (permissions & IOMMU_DMA_READ) result |= VTD_DMA_READ;
    if (permissions & IOMMU_DMA_WRITE) result |= VTD_DMA_WRITE;
    return result;
}

int iommu_init(uint64_t hhdm) {
    iommu_backend = IOMMU_BACKEND_NONE;
    iommu_ready = 0;
    /* Select from the firmware's declared hardware topology before touching
     * either unit. VT-d may fail after changing hardware state, so do not
     * fall through to AMD-Vi after a partial VT-d initialization. A platform
     * that declares both units is ambiguous for this single-backend build. */
    const uint8_t *dmar = acpi_find_table("DMAR", hhdm);
    const uint8_t *ivrs = acpi_find_table("IVRS", hhdm);
    if (dmar && ivrs) return -1;
    if (dmar && vtd_init(hhdm) == 0) {
        iommu_backend = IOMMU_BACKEND_VTD;
        iommu_ready = 1;
        return 0;
    }
    if (ivrs && amdvi_init(hhdm) == 0) {
        iommu_backend = IOMMU_BACKEND_AMDVI;
        iommu_ready = 1;
        return 0;
    }
    return -1;
}

int iommu_available(void) {
    return iommu_ready && iommu_backend != IOMMU_BACKEND_NONE;
}

int iommu_device_translation_ready(uint8_t bus, uint8_t dev, uint8_t fn) {
    if (!iommu_available()) return 0;
    if (iommu_backend == IOMMU_BACKEND_VTD)
        return vtd_device_translation_ready(bus, dev, fn);
    if (iommu_backend == IOMMU_BACKEND_AMDVI)
        return amdvi_device_translation_ready(bus, dev, fn);
    return 0;
}

iommu_domain_t *iommu_domain_create(uint8_t bus, uint8_t dev, uint8_t fn) {
    if (!iommu_available()) return 0;
    iommu_domain_t *domain = kmalloc(sizeof(*domain));
    if (!domain) return 0;
    domain->backend = iommu_backend;
    domain->backend_domain = 0;
    if (domain->backend == IOMMU_BACKEND_VTD)
        domain->backend_domain = vtd_domain_create(bus, dev, fn);
    else if (domain->backend == IOMMU_BACKEND_AMDVI)
        domain->backend_domain = amdvi_domain_create(bus, dev, fn);
    if (!domain->backend_domain) {
        kfree(domain);
        return 0;
    }
    return domain;
}

int iommu_dma_map(iommu_domain_t *domain, uint64_t iova, uint64_t physical,
                  uint64_t pages, uint8_t permissions) {
    if (!iommu_ready || !domain || !permissions ||
        (permissions & ~(IOMMU_DMA_READ | IOMMU_DMA_WRITE))) return -1;
    if (domain->backend == IOMMU_BACKEND_VTD)
        return vtd_dma_map(iommu_vtd_domain(domain), iova, physical, pages,
                           iommu_vtd_permissions(permissions));
    if (domain->backend == IOMMU_BACKEND_AMDVI)
        return amdvi_dma_map((amdvi_domain_t *)domain->backend_domain,
                             iova, physical, pages,
                             (uint8_t)(permissions &
                                       (AMDVI_DMA_READ | AMDVI_DMA_WRITE)));
    return -1;
}

int iommu_dma_unmap(iommu_domain_t *domain, uint64_t iova, uint64_t pages) {
    if (!iommu_ready || !domain) return -1;
    if (domain->backend == IOMMU_BACKEND_VTD)
        return vtd_dma_unmap(iommu_vtd_domain(domain), iova, pages);
    if (domain->backend == IOMMU_BACKEND_AMDVI)
        return amdvi_dma_unmap((amdvi_domain_t *)domain->backend_domain,
                               iova, pages);
    return -1;
}

int iommu_dma_unmap_batch(iommu_domain_t *domain,
                          const iommu_unmap_range_t *ranges,
                          uint32_t count) {
    if (!iommu_ready || !domain ||
        count > IOMMU_DOMAIN_MAX_MAPPING_RECORDS ||
        (count && !ranges)) return -1;
    if (domain->backend == IOMMU_BACKEND_VTD)
        return vtd_dma_unmap_batch(iommu_vtd_domain(domain), ranges, count);
    if (domain->backend == IOMMU_BACKEND_AMDVI)
        return amdvi_dma_unmap_batch(
            (amdvi_domain_t *)domain->backend_domain, ranges, count);
    return -1;
}

static int iommu_dma_buffer_alloc_common(iommu_domain_t *domain,
                                         uint64_t iova, uint64_t pages,
                                         uint8_t permissions,
                                         iommu_dma_buffer_t *buffer,
                                         int automatic_iova) {
    if (!iommu_ready || !domain || !buffer || buffer->backend_private ||
        buffer->domain || !pages || !permissions ||
        (permissions & ~(IOMMU_DMA_READ | IOMMU_DMA_WRITE))) return -1;
    iommu_dma_private_t *private_buffer = kmalloc(sizeof(*private_buffer));
    if (!private_buffer) return -1;
    memset(private_buffer, 0, sizeof(*private_buffer));
    private_buffer->backend = domain->backend;
    int rc = -1;
    if (domain->backend == IOMMU_BACKEND_VTD) {
        vtd_domain_t *vtd_domain = iommu_vtd_domain(domain);
        rc = automatic_iova
            ? vtd_dma_buffer_alloc_auto(vtd_domain, pages,
                                        iommu_vtd_permissions(permissions),
                                        &private_buffer->state.vtd)
            : vtd_dma_buffer_alloc(vtd_domain, iova, pages,
                                   iommu_vtd_permissions(permissions),
                                   &private_buffer->state.vtd);
    } else if (domain->backend == IOMMU_BACKEND_AMDVI) {
        amdvi_domain_t *amdvi = (amdvi_domain_t *)domain->backend_domain;
        rc = automatic_iova
            ? amdvi_dma_buffer_alloc_auto(amdvi, pages,
                    (uint8_t)(permissions &
                              (AMDVI_DMA_READ | AMDVI_DMA_WRITE)),
                    &private_buffer->state.amdvi)
            : amdvi_dma_buffer_alloc(amdvi, iova, pages,
                    (uint8_t)(permissions &
                              (AMDVI_DMA_READ | AMDVI_DMA_WRITE)),
                    &private_buffer->state.amdvi);
    }
    if (rc != 0) {
        kfree(private_buffer);
        return -1;
    }
    buffer->domain = domain;
    if (domain->backend == IOMMU_BACKEND_VTD) {
        buffer->virtual_address = private_buffer->state.vtd.virtual_address;
        buffer->physical_address = private_buffer->state.vtd.physical_address;
        buffer->iova = private_buffer->state.vtd.iova;
        buffer->pages = private_buffer->state.vtd.pages;
    } else {
        buffer->virtual_address = private_buffer->state.amdvi.virtual_address;
        buffer->physical_address = private_buffer->state.amdvi.physical_address;
        buffer->iova = private_buffer->state.amdvi.iova;
        buffer->pages = private_buffer->state.amdvi.pages;
    }
    buffer->permissions = permissions;
    buffer->backend_private = private_buffer;
    return 0;
}

int iommu_dma_buffer_alloc(iommu_domain_t *domain, uint64_t iova,
                           uint64_t pages, uint8_t permissions,
                           iommu_dma_buffer_t *buffer) {
    return iommu_dma_buffer_alloc_common(domain, iova, pages, permissions,
                                         buffer, 0);
}

int iommu_dma_buffer_alloc_auto(iommu_domain_t *domain, uint64_t pages,
                                uint8_t permissions,
                                iommu_dma_buffer_t *buffer) {
    return iommu_dma_buffer_alloc_common(domain, 0, pages, permissions,
                                         buffer, 1);
}

int iommu_dma_buffer_free(iommu_domain_t *domain,
                          iommu_dma_buffer_t *buffer) {
    if (!domain || !buffer || buffer->domain != domain ||
        !buffer->backend_private) return -1;
    iommu_dma_private_t *private_buffer = buffer->backend_private;
    int rc = -1;
    if (domain->backend == IOMMU_BACKEND_VTD) {
        rc = vtd_dma_buffer_free(iommu_vtd_domain(domain),
                                 &private_buffer->state.vtd);
    } else if (domain->backend == IOMMU_BACKEND_AMDVI) {
        rc = amdvi_dma_buffer_free(
            (amdvi_domain_t *)domain->backend_domain,
            &private_buffer->state.amdvi);
    }
    if (rc == 0) {
        kfree(private_buffer);
        *buffer = (iommu_dma_buffer_t){0};
    }
    return rc;
}

int iommu_dma_buffer_iova(const iommu_dma_buffer_t *buffer,
                          const void *virtual_address, uint64_t length,
                          uint64_t *iova_out) {
    if (!buffer || !buffer->backend_private ||
        !buffer->domain || !iommu_ready) return -1;
    const iommu_dma_private_t *private_buffer = buffer->backend_private;
    if (buffer->domain->backend == IOMMU_BACKEND_VTD)
        return vtd_dma_buffer_iova(&private_buffer->state.vtd, virtual_address,
                                   length, iova_out);
    if (buffer->domain->backend == IOMMU_BACKEND_AMDVI)
        return amdvi_dma_buffer_iova(&private_buffer->state.amdvi,
                                     virtual_address, length, iova_out);
    return -1;
}

int iommu_dma_buffer_resolve(const iommu_dma_buffer_t *buffer, uint64_t iova,
                             uint64_t length, void **virtual_address_out) {
    if (!buffer || !buffer->backend_private ||
        !buffer->domain || !iommu_ready) return -1;
    const iommu_dma_private_t *private_buffer = buffer->backend_private;
    if (buffer->domain->backend == IOMMU_BACKEND_VTD)
        return vtd_dma_buffer_resolve(&private_buffer->state.vtd, iova, length,
                                      virtual_address_out);
    if (buffer->domain->backend == IOMMU_BACKEND_AMDVI)
        return amdvi_dma_buffer_resolve(&private_buffer->state.amdvi, iova,
                                        length, virtual_address_out);
    return -1;
}

void iommu_flush(void) {
    if (!iommu_ready) return;
    if (iommu_backend == IOMMU_BACKEND_VTD) vtd_flush_caches();
    else if (iommu_backend == IOMMU_BACKEND_AMDVI) amdvi_flush();
}

int iommu_fail_closed(void) {
    if (!iommu_ready) return -1;
    if (iommu_backend == IOMMU_BACKEND_VTD) return vtd_fail_closed();
    if (iommu_backend == IOMMU_BACKEND_AMDVI) return amdvi_fail_closed();
    return -1;
}

int iommu_fault_pending(uint64_t *fault_addr, uint32_t *reason,
                        uint16_t *source_id, uint32_t *record_index) {
    if (!iommu_ready) return 0;
    if (iommu_backend == IOMMU_BACKEND_VTD)
        return vtd_fault_pending(fault_addr, reason, source_id, record_index);
    if (iommu_backend == IOMMU_BACKEND_AMDVI)
        return amdvi_fault_pending(fault_addr, reason, source_id, record_index);
    return 0;
}

void iommu_fault_clear(uint32_t record_index) {
    if (!iommu_ready) return;
    if (iommu_backend == IOMMU_BACKEND_VTD) vtd_fault_clear(record_index);
    else if (iommu_backend == IOMMU_BACKEND_AMDVI)
        amdvi_fault_clear(record_index);
}

int iommu_fault_overflow_pending(void) {
    if (!iommu_ready) return 0;
    if (iommu_backend == IOMMU_BACKEND_VTD)
        return vtd_fault_overflow_pending();
    if (iommu_backend == IOMMU_BACKEND_AMDVI)
        return amdvi_fault_overflow_pending();
    return 0;
}

void iommu_fault_overflow_clear(void) {
    if (!iommu_ready) return;
    if (iommu_backend == IOMMU_BACKEND_VTD) vtd_fault_overflow_clear();
    else if (iommu_backend == IOMMU_BACKEND_AMDVI)
        amdvi_fault_overflow_clear();
}

int iommu_domain_disable(iommu_domain_t *domain) {
    if (!domain) return 0;
    if (domain->backend == IOMMU_BACKEND_VTD) {
        vtd_domain_t *vtd = iommu_vtd_domain(domain);
        return vtd ? vtd_domain_disable(vtd) : -1;
    }
    if (domain->backend == IOMMU_BACKEND_AMDVI)
        return amdvi_domain_disable(
            (amdvi_domain_t *)domain->backend_domain);
    return -1;
}

int iommu_domain_destroy(iommu_domain_t *domain) {
    if (!domain) return 0;
    if (domain->backend == IOMMU_BACKEND_VTD) {
        vtd_domain_t *vtd = iommu_vtd_domain(domain);
        if (!vtd || vtd_domain_destroy(vtd) != 0) return -1;
    } else if (domain->backend == IOMMU_BACKEND_AMDVI) {
        if (!domain->backend_domain ||
            amdvi_domain_destroy(
                (amdvi_domain_t *)domain->backend_domain) != 0)
            return -1;
    } else {
        return -1;
    }
    kfree(domain);
    return 0;
}
