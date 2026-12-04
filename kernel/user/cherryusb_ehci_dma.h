#ifndef KERNEL_USER_CHERRYUSB_EHCI_DMA_H
#define KERNEL_USER_CHERRYUSB_EHCI_DMA_H

/* Ring 3 DMA provider for the opt-in CherryUSB EHCI HCD. Each lease owns a
 * separate MemoryObject and device-scoped IOMMU mapping. */
#include <stdint.h>

#include "driver_dma.h"
#include "../../third_party/cherryusb/port/ehci/usb_hc_ehci.h"

#define CHERRYUSB_EHCI_DMA_MAX_REGIONS 64U
#define CHERRYUSB_EHCI_DMA_MAX_BYTES (1024ULL * 1024ULL)
#define CHERRYUSB_EHCI_DMA_MAX_ALIGNMENT (2ULL * 1024ULL * 1024ULL)
#define CHERRYUSB_EHCI_DMA_PAGE_SIZE DRIVER_DMA_PAGE_SIZE
#define CHERRYUSB_EHCI_DMA_DEFAULT_BASE 0x700100000000ULL
#define CHERRYUSB_EHCI_DMA_DEFAULT_BYTES (64ULL * 1024ULL * 1024ULL)

typedef struct {
    driver_dma_buffer_t mapping;
    uint64_t reserved_base;
    uint64_t reserved_bytes;
    uint64_t requested_bytes;
    uint64_t token;
    uint64_t owner_thread_id;
    uint32_t access;
    uint32_t state; /* 0 free, 1 live, 2 quarantined after failed rollback. */
    uint32_t active_syncs;
} cherryusb_ehci_dma_slot_t;

typedef struct {
    uint64_t broker_cap;
    uint64_t device_cap;
    uint64_t virtual_base;
    uint64_t virtual_bytes;
    uint64_t next_token;
    uint32_t address_bits;
    uint32_t busid;
    uint32_t initialized;
    uint32_t bound;
    uint32_t bus_master_enabled;
    uint32_t lock;
    cherryusb_ehci_dma_slot_t slots[CHERRYUSB_EHCI_DMA_MAX_REGIONS];
} cherryusb_ehci_dma_provider_t;

/* The default VA window is reserved only by explicit MemoryObject mappings;
 * initialize it only in a dedicated USB service address space. */
int cherryusb_ehci_dma_provider_init(
    cherryusb_ehci_dma_provider_t *provider, uint64_t broker_cap,
    uint64_t device_cap, uint64_t virtual_base, uint64_t virtual_bytes,
    uint8_t address_bits);

int cherryusb_ehci_dma_provider_register(
    cherryusb_ehci_dma_provider_t *provider, uint8_t busid);

/* Call after usbh_deinitialize() has stopped/reset the controller. Any lease
 * that cannot be revoked remains tracked and makes this return an error. */
int cherryusb_ehci_dma_provider_fini(
    cherryusb_ehci_dma_provider_t *provider);

#endif
