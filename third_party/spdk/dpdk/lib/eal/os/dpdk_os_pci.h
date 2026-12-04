/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef DPDK_OS_PCI_H
#define DPDK_OS_PCI_H

#include <stdint.h>
#include "driver_mmio.h"
#include "driver_pci.h"

#define RTE_OS_PCI_BAR_COUNT 6U
#define RTE_OS_PCI_PAGE_SIZE 4096ULL
/* Zero-initialize the device before first init; init rejects an active one. */
#define RTE_OS_PCI_DEVICE_INITIALIZER {0}

typedef struct {
	uint64_t mmio_cap;
	driver_mmio_mapping_t mapping;
} rte_os_pci_bar_t;

/* A process-local view of exactly one PCI function granted by the launch
 * manifest. This deliberately contains no bus-scan or physical-address API. */
typedef struct {
	uint64_t device_cap;
	uint64_t mmio_virtual_base;
	uint64_t mmio_virtual_size;
	uint64_t mmio_virtual_next;
	kernel_device_info_t info;
	rte_os_pci_bar_t bars[RTE_OS_PCI_BAR_COUNT];
	uint32_t initialized;
} rte_os_pci_device_t;

int rte_os_pci_device_init(rte_os_pci_device_t *device,
			      uint64_t device_cap,
			      const uint64_t bar_caps[RTE_OS_PCI_BAR_COUNT],
			      uint64_t mmio_virtual_base,
			      uint64_t mmio_virtual_size);
int rte_os_pci_config_read(rte_os_pci_device_t *device,
			      uint16_t offset, uint8_t width,
			      uint32_t *value_out);
int rte_os_pci_config_write(rte_os_pci_device_t *device,
			       uint16_t offset, uint8_t width,
			       uint32_t value);
int rte_os_pci_quiesce(rte_os_pci_device_t *device);
int rte_os_pci_map_bar(rte_os_pci_device_t *device, uint32_t bar,
			  void **virtual_address, uint64_t *device_address,
			  uint64_t *size_bytes);
int rte_os_pci_unmap_bar(rte_os_pci_device_t *device, uint32_t bar);
int rte_os_pci_device_fini(rte_os_pci_device_t *device);

#endif
