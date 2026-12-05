#ifndef KERNEL_DEVICE_H
#define KERNEL_DEVICE_H

#include <stdint.h>

#include "../../include/abi/syscall.h"

struct thread;
struct cap;

/* Trusted driver-manager entry point for one PCI endpoint. CAP_DMA is accepted
 * only when the architecture can attach a private, default-deny IOMMU domain. */
int device_install_pci_cap(struct thread *t, uint8_t bus, uint8_t dev,
                           uint8_t fn, uint8_t rights);
/* AArch64 manager variant that binds a validated DTB-routed PCI INTx SPI. */
int device_install_pci_cap_with_irq(struct thread *t, uint8_t bus,
                                    uint8_t dev, uint8_t fn,
                                    uint32_t irq_line, uint8_t rights);
int device_install_pci_match_cap(struct thread *t, uint16_t vendor_id,
                                 uint16_t device_id, uint32_t class_code,
                                 uint8_t rights);
int device_install_pci_match_subsystem_cap(
    struct thread *t, uint16_t vendor_id, uint16_t device_id,
    uint16_t subsystem_vendor_id, uint16_t subsystem_device_id,
    uint8_t rights);
/* Confirm that this thread group has the narrow input-source authority for an
 * assigned EHCI controller and that the PCI function still matches identity. */
int device_input_cap_authorized(struct thread *t, int device_handle);
/* Copy identity from a caller-owned read-capable PCI Device capability. */
int device_get_info(struct thread *t, int device_handle,
                    kernel_device_info_t *info);
/* Read PCI configuration only through a live, caller-owned Device cap. This
 * never grants config-space writes or unrestricted PCI enumeration. */
int device_pci_config_read(struct thread *t, int device_handle,
                           uint16_t offset, uint8_t width,
                           uint32_t *value_out);
/* Update only memory decoding and INTx-disable bits through a live, owned PCI
 * Device capability. Bus Master remains controlled by device_set_bus_master. */
int device_pci_command_update(struct thread *t, int device_handle,
                              uint16_t set, uint16_t clear);
/* Trusted AArch64 manager entry point for one reserved, non-DMA platform
 * MMIO window and its optional GIC SPI. Use UINT32_MAX when it has no IRQ.
 * Platform Device capabilities do not grant DMA authority. */
int device_install_platform_cap(struct thread *t, uint64_t phys,
                                uint64_t pages, uint32_t irq_line,
                                uint8_t rights);
/* Trusted driver-manager check: require an MMIO range to lie inside a memory
 * BAR belonging to the referenced Device capability. */
int device_mmio_range_authorized(struct thread *t, int device_handle,
                                 uint64_t phys, uint64_t pages);
/* True only when a protected MMIO range is inside the exact platform-device
 * aperture granted to this driver. PCI BARs never use this exception. */
int device_platform_mmio_range_authorized(struct thread *t, int device_handle,
                                         uint64_t phys, uint64_t pages);
int device_mmio_bar_range_authorized(struct thread *t, int device_handle,
                                     uint8_t bar, uint64_t offset_pages,
                                     uint64_t pages, uint64_t *phys_out);
int device_io_range_authorized(struct thread *t, int device_handle,
                               uint16_t first, uint16_t count);
/* Confirm that a PCI Device resource advertises the requested legacy INTx
 * line before a driver manifest receives that IRQ capability. */
int device_irq_line_authorized(struct thread *t, int device_handle,
                              uint32_t irq_line);
/* Return a stable kernel-only PCI source token for a derived IRQ cap; platform
 * devices use a null token because their driver controls the source registers. */
int device_irq_source_authorized(struct thread *t, int device_handle,
                                 uint32_t irq_line, void **source_out);
/* Mask/unmask only the PCI INTx source associated with a live derived IRQ cap. */
int device_irq_source_set_masked(void *source, int masked);
/* Return the BDF and cached identity only for a live, owned PCI device cap. */
int device_msi_authorized(struct thread *t, int device_handle,
                          uint8_t *bus, uint8_t *dev, uint8_t *fn,
                          uint32_t *identity, uint64_t *msix_table_phys,
                          uint32_t *msix_table_entries);

/* Map pages of a MemoryObject into the isolated domain named by a Device cap.
 * The object must have no user mappings or other active DMA map. */
int device_dma_map(struct thread *t, int device_handle, int memobj_handle,
                   uint64_t iova, uint64_t object_offset_pages,
                   uint64_t pages, uint8_t permissions);
/* Select a free, page-aligned IOVA in this device's owned domain. `address_bits`
 * constrains the returned DMA address width (32..48 on VT-d, 32..39 on SMMUv3).
 * Returns the IOVA or -1. */
uint64_t device_dma_map_auto(struct thread *t, int device_handle,
                             int memobj_handle, uint64_t object_offset_pages,
                             uint64_t pages, uint8_t permissions,
                             uint8_t address_bits);
uint64_t device_dma_map_auto_aligned(
    struct thread *t, int device_handle, int memobj_handle,
    uint64_t object_offset_pages, uint64_t pages, uint8_t permissions,
    uint8_t address_bits, uint64_t alignment_pages);
int device_dma_unmap(struct thread *t, int device_handle, uint64_t iova,
                     uint64_t pages);
/* Perform direction-aware cache synchronization only for a tracked DMA
 * range owned by the caller's Device capability. `mapping_iova` plus the byte
 * range must remain inside live IOMMU mappings for that device. */
int device_dma_sync(struct thread *t, int device_handle,
                    uint64_t mapping_iova, uint64_t byte_offset,
                    uint64_t byte_length, int before_device);
/* Enable/disable PCI bus mastering for the function represented by a writable
 * Device capability. Enabling additionally requires CAP_DMA, a live isolated
 * domain, and at least one pinned DMA mapping. */
int device_set_bus_master(struct thread *t, int device_handle, int enable);
/* Quarantine a requester after an IOMMU fault; caller holds the scheduler lock. */
uint64_t device_quarantine_requester(uint8_t bus, uint8_t dev, uint8_t fn);
/* Quarantine every PCI requester owned by a failed driver; caller holds the
 * scheduler lock. */
void device_quarantine_owner(uint64_t owner_id);
/* Quarantine every active PCI requester after unidentifiable IOMMU overflow;
 * caller holds the scheduler lock. */
void device_quarantine_all(void);
/* Caller holds scheduler and capability-table locks. Revoke DMA mappings
 * created from a MemoryObject capability before its authority is removed. */
void device_memobj_cap_revoke(struct cap *authority, uint8_t rights);
void device_memobj_cap_move(struct cap *authority);
void device_cap_revoke(uint8_t type, void *object, uint8_t rights);
/* Capability table lifetime hooks; callers hold the capability-table lock. */
void device_cap_acquire(uint8_t type, void *object);
void device_cap_release(uint8_t type, void *object);
/* Device authority may only be handed off within its owning thread group. */
int device_cap_transfer_allowed(void *object, uint64_t source_group,
                                uint64_t destination_group);

#endif
