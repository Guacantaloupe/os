/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef RTE_BUS_PCI_OS_H
#define RTE_BUS_PCI_OS_H

#include <stdint.h>
#include <stddef.h>

#include "rte_pci.h"
#include "driver_dma.h"

struct rte_os_dma_arena;
struct rte_pci_device;

/* Configure the single capability-assigned function before rte_eal_init().
 * The normal rte_bus_scan()/probe sequence then exposes it to matching PMDs. */
int rte_pci_os_configure(uint64_t device_cap,
			      const uint64_t bar_caps[6],
			      uint64_t mmio_virtual_base,
			      uint64_t mmio_virtual_size);

/* Optional DMA arena used by the OS PCI bus for rte_dev_dma_map/unmap.
 * The arena must belong to the configured device and outlive EAL/PMD teardown. */
int rte_pci_os_set_dma_arena(struct rte_os_dma_arena *arena);
int rte_pci_os_dma_map(struct rte_pci_device *device, void *address,
			    uint64_t iova, size_t length);
int rte_pci_os_dma_unmap(struct rte_pci_device *device, void *address,
			      uint64_t iova, size_t length);

/* Call after rte_eal_init() and PCI probe. Create an external malloc heap
 * backed by this device's authorized DMA arena. Allocate with
 * rte_malloc_socket(..., *socket_id_out); the returned IOVA is the first page
 * and the segment is IOVA-contiguous. The direction grants the narrowest
 * kernel DMA permission appropriate for the heap's use. */
int rte_pci_os_dma_heap_add(const char *heap_name, size_t bytes,
				 size_t alignment,
				 driver_dma_direction_t direction,
				 int *socket_id_out, void **base_out,
				 uint64_t *iova_out);
/* Remove a previously added whole heap segment after all rte_malloc_socket
 * allocations and rte_dev_dma_map leases for the segment have been released. */
int rte_pci_os_dma_heap_remove(const char *heap_name, void *base,
				    size_t bytes);

/* Call after the PMD is detached and before rte_eal_cleanup(). */
int rte_pci_os_cleanup(void);

#endif
