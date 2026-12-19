#ifndef KERNEL_AARCH64_PCI_H
#define KERNEL_AARCH64_PCI_H

#include <stdint.h>

#include "fdt.h"

/* Validate the DTB-described generic ECAM host and quiesce every present
 * function before exposing read-only configuration access. */
int pci_aarch64_init(const fdt_view_t *dtb);

/* ACPICA configuration reads remain read-only. The following kernel-only
 * helpers perform narrowly checked PCI management operations. */
int pci_segment_config_read(uint16_t segment, uint8_t bus, uint8_t device,
                            uint8_t function, uint16_t offset,
                            uint32_t width, uint32_t *value);

enum {
    AARCH64_PCI_BAR_PRESENT = 1U << 0,
    AARCH64_PCI_BAR_IO = 1U << 1,
    AARCH64_PCI_BAR_PREFETCHABLE = 1U << 2,
    AARCH64_PCI_BAR_64BIT = 1U << 3,
};

int pci_aarch64_function_info(uint8_t bus, uint8_t device, uint8_t function,
                              uint32_t *identity, uint32_t *class_register,
                              uint8_t *header_type);
/* Resolve a live PCI function's INTx pin through validated bridge swizzles
 * and the host bridge interrupt-map. */
int pci_aarch64_intx_irq(uint8_t bus, uint8_t device, uint8_t function,
                         uint32_t *irq_line);
/* Only the kernel IRQ capability path may unmask a routed PCI INTx source. */
int pci_aarch64_set_intx_enabled(uint8_t bus, uint8_t device,
                                 uint8_t function, uint32_t identity,
                                 uint32_t class_register, int enabled);
int pci_aarch64_find_unique_match(uint16_t vendor_id, uint16_t device_id,
                                  uint32_t class_code, uint8_t *bus,
                                  uint8_t *device, uint8_t *function);
/* Match one reachable type-0 PCI function by all four exact hardware IDs. */
int pci_aarch64_find_unique_subsystem_match(
    uint16_t vendor_id, uint16_t device_id, uint16_t subsystem_vendor_id,
    uint16_t subsystem_device_id, uint8_t *bus, uint8_t *device,
    uint8_t *function);
int pci_aarch64_bar_info(uint8_t bus, uint8_t device, uint8_t function,
                         uint8_t bar, uint64_t *base, uint64_t *size,
                         uint32_t *flags);
int pci_aarch64_bar_assignment_matches(uint8_t bus, uint8_t device,
                                       uint8_t function, uint8_t bar,
                                       uint32_t identity,
                                       uint64_t expected_base,
                                       uint32_t expected_flags);
int pci_aarch64_quiesce_requester(uint8_t bus, uint8_t device,
                                 uint8_t function);
int pci_aarch64_disable_bus_master(uint8_t bus, uint8_t device,
                                  uint8_t function, uint32_t identity,
                                  uint32_t class_register);
/* Narrow BME enable primitive. The caller must have an attached SMMU domain
 * and at least one live DMA mapping; the helper rechecks PCI DMA isolation. */
int pci_aarch64_enable_bus_master(uint8_t bus, uint8_t device,
                                  uint8_t function, uint32_t identity,
                                  uint32_t class_register);
int pci_aarch64_command_update(uint8_t bus, uint8_t device,
                               uint8_t function, uint32_t identity,
                               uint32_t class_register, uint16_t set,
                               uint16_t clear);
int pci_aarch64_mwi_update(uint8_t bus, uint8_t device, uint8_t function,
                           uint32_t identity, uint32_t class_register,
                           int enable);
int pci_aarch64_pcix_mmrbc_update(uint8_t bus, uint8_t device,
                                  uint8_t function, uint32_t identity,
                                  uint32_t class_register,
                                  uint32_t requested_bytes);

/* Resolve BDF to the SMMUv3 stream ID assigned by the PCI host's iommu-map.
 * Rejects a provider phandle that does not match the unique SMMUv3 controller
 * selected by the kernel's FDT discovery. */
int pci_aarch64_requester_smmu_stream_id(uint8_t bus, uint8_t device,
                                         uint8_t function,
                                         uint32_t *smmu_phandle,
                                         uint32_t *stream_id);
/* Require a live reachable requester, coherent DMA declared by the PCI host
 * or DT root, a map to the selected SMMUv3, disabled ATS/PRI/PASID, and ACS
 * redirect controls on every upstream PCIe bridge. Direct root-bus endpoints
 * and unprovable topologies fail closed. */
int pci_aarch64_requester_dma_isolation_ready(uint8_t bus, uint8_t device,
                                               uint8_t function);

#endif
