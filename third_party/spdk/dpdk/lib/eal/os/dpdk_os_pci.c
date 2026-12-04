/* SPDX-License-Identifier: BSD-3-Clause */
#include "dpdk_os_pci.h"

#include <errno.h>
#include <limits.h>
#include <string.h>

#include <eal_export.h>

static int
os_range_valid(uint64_t base, uint64_t size)
{
	return base && size && base <= UINT64_MAX - size;
}

RTE_EXPORT_SYMBOL(rte_os_pci_device_init)
int
rte_os_pci_device_init(rte_os_pci_device_t *device, uint64_t device_cap,
			  const uint64_t bar_caps[RTE_OS_PCI_BAR_COUNT],
			  uint64_t mmio_base, uint64_t mmio_size)
{
	if (!device || !bar_caps || device->initialized ||
	    device_cap >= CAP_HANDLE_LIMIT ||
	    !os_range_valid(mmio_base, mmio_size) ||
	    (mmio_base & (RTE_OS_PCI_PAGE_SIZE - 1U)) ||
	    (mmio_size & (RTE_OS_PCI_PAGE_SIZE - 1U))) return -EINVAL;
	memset(device, 0, sizeof(*device));
	device->device_cap = device_cap;
	device->mmio_virtual_base = mmio_base;
	device->mmio_virtual_size = mmio_size;
	device->mmio_virtual_next = mmio_base;
	if (driver_pci_get_info(device_cap, &device->info) != 0) {
		memset(device, 0, sizeof(*device));
		return -ENODEV;
	}
	for (uint32_t i = 0; i < RTE_OS_PCI_BAR_COUNT; ++i) {
		device->bars[i].mmio_cap = bar_caps[i];
		driver_mmio_mapping_init(&device->bars[i].mapping);
	}
	device->initialized = 1;
	return 0;
}

RTE_EXPORT_SYMBOL(rte_os_pci_config_read)
int
rte_os_pci_config_read(rte_os_pci_device_t *device, uint16_t offset,
			  uint8_t width, uint32_t *value_out)
{
	if (!device || !device->initialized || !value_out ||
	    (width != 8 && width != 16 && width != 32) || offset > 0x0FFFU ||
	    (offset & ((width / 8U) - 1U))) return -EINVAL;
	return driver_pci_config_read(device->device_cap, offset, width,
				      value_out) == 0 ? 0 : -EIO;
}

RTE_EXPORT_SYMBOL(rte_os_pci_config_write)
int
rte_os_pci_config_write(rte_os_pci_device_t *device, uint16_t offset,
			   uint8_t width, uint32_t value)
{
	if (!device || !device->initialized || offset != 4 || width != 16 ||
	    (value & ~0x0406U)) return -EPERM;
	uint16_t command = (uint16_t)value;
	uint16_t set = command & 0x0402U;
	uint16_t clear = (uint16_t)(~command) & 0x0402U;
	if (driver_pci_command_update(device->device_cap, set, clear) != 0)
		return -EIO;
	return syscall2(SYS_DEVICE_BUS_MASTER, device->device_cap,
			(command & 0x0004U) ? 1U : 0U) == 0 ? 0 : -EIO;
}

RTE_EXPORT_SYMBOL(rte_os_pci_map_bar)
int
rte_os_pci_map_bar(rte_os_pci_device_t *device, uint32_t bar,
		      void **virtual_address, uint64_t *device_address,
		      uint64_t *size_bytes)
{
	if (!device || !device->initialized || bar >= RTE_OS_PCI_BAR_COUNT ||
	    !virtual_address || !device_address || !size_bytes ||
	    device->bars[bar].mmio_cap >= CAP_HANDLE_LIMIT ||
	    device->bars[bar].mapping.mapped) return -EINVAL;
	const kernel_device_bar_info_t *info = &device->info.bars[bar];
	if (!(info->flags & KERNEL_DEVICE_BAR_PRESENT) ||
	    (info->flags & KERNEL_DEVICE_BAR_IO) || !info->size ||
	    (info->base & (RTE_OS_PCI_PAGE_SIZE - 1U)) ||
	    info->size > UINT64_MAX - (RTE_OS_PCI_PAGE_SIZE - 1U)) return -ENODEV;
	uint64_t pages = (info->size + RTE_OS_PCI_PAGE_SIZE - 1U) /
		RTE_OS_PCI_PAGE_SIZE;
	uint64_t span = pages * RTE_OS_PCI_PAGE_SIZE;
	if (span < info->size || device->mmio_virtual_next > UINT64_MAX - span ||
	    device->mmio_virtual_next + span >
		device->mmio_virtual_base + device->mmio_virtual_size) return -ENOMEM;
	uint64_t base = device->mmio_virtual_next;
	if (driver_mmio_mapping_create(device->bars[bar].mmio_cap, base, 0, pages,
				       MMIO_MAP_WRITE,
				       &device->bars[bar].mapping) != 0) return -EACCES;
	device->mmio_virtual_next += span;
	*virtual_address = (void *)(uintptr_t)base;
	*device_address = info->base;
	*size_bytes = info->size;
	return 0;
}

RTE_EXPORT_SYMBOL(rte_os_pci_quiesce)
int
rte_os_pci_quiesce(rte_os_pci_device_t *device)
{
	if (!device || !device->initialized) return -EINVAL;
	if (syscall2(SYS_DEVICE_BUS_MASTER, device->device_cap, 0) != 0)
		return -EIO;
	return driver_pci_command_update(device->device_cap, 0x0400U, 0x0002U) == 0 ?
		0 : -EIO;
}

RTE_EXPORT_SYMBOL(rte_os_pci_unmap_bar)
int
rte_os_pci_unmap_bar(rte_os_pci_device_t *device, uint32_t bar)
{
	if (!device || !device->initialized || bar >= RTE_OS_PCI_BAR_COUNT ||
	    !device->bars[bar].mapping.mapped) return -EINVAL;
	return driver_mmio_mapping_destroy(&device->bars[bar].mapping) == 0 ? 0 : -EIO;
}

RTE_EXPORT_SYMBOL(rte_os_pci_device_fini)
int
rte_os_pci_device_fini(rte_os_pci_device_t *device)
{
	if (!device || !device->initialized) return -EINVAL;
	if (rte_os_pci_quiesce(device) != 0) return -EIO;
	for (uint32_t i = 0; i < RTE_OS_PCI_BAR_COUNT; ++i)
		if (device->bars[i].mapping.mapped &&
		    rte_os_pci_unmap_bar(device, i) != 0) return -EIO;
	memset(device, 0, sizeof(*device));
	return 0;
}
