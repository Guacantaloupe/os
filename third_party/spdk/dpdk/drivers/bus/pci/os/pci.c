/* SPDX-License-Identifier: BSD-3-Clause */
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#include "private.h"
#include <eal_export.h>
#include <rte_malloc.h>
#include <rte_errno.h>
#include "rte_bus_pci_os.h"
#include "dpdk_os_pci.h"
#include "dpdk_os_dma.h"

static rte_os_pci_device_t g_os_pci = RTE_OS_PCI_DEVICE_INITIALIZER;
static struct rte_pci_device_internal *g_rte_device;
static uint64_t g_bar_caps[6];
static uint8_t g_configured;
static rte_os_dma_arena_t *g_dma_arena;

#define OS_DMA_HEAP_LIMIT 64U
#define OS_DMA_HEAP_NAME_LEN 32U

struct os_dma_heap {
	char name[OS_DMA_HEAP_NAME_LEN];
	int socket_id;
	uint32_t segments;
	uint8_t active;
};

struct os_dma_heap_segment {
	char heap_name[OS_DMA_HEAP_NAME_LEN];
	void *base;
	size_t length;
	uint32_t heap_index;
	uint8_t registered;
	uint8_t active;
};

static struct os_dma_heap g_dma_heaps[OS_DMA_HEAP_LIMIT];
static struct os_dma_heap_segment g_dma_heap_segments[OS_DMA_HEAP_LIMIT];
static pthread_mutex_t g_dma_heap_lock = PTHREAD_MUTEX_INITIALIZER;

static int
os_dma_heap_find(const char *name)
{
	for (uint32_t i = 0; i < OS_DMA_HEAP_LIMIT; ++i)
		if (g_dma_heaps[i].active && !strcmp(g_dma_heaps[i].name, name))
			return (int)i;
	return -1;
}

static int
os_dma_segment_find(const char *name, const void *base, size_t length)
{
	for (uint32_t i = 0; i < OS_DMA_HEAP_LIMIT; ++i) {
		struct os_dma_heap_segment *segment = &g_dma_heap_segments[i];
		if (segment->active && segment->base == base &&
		    segment->length == length && !strcmp(segment->heap_name, name))
			return (int)i;
	}
	return -1;
}

/* OS currently has no UIO mapping path. MMIO is mapped only through
 * manifest-granted BAR capabilities in rte_pci_map_device(). */
int
pci_uio_remap_resource(struct rte_pci_device *dev __rte_unused)
{
	return -ENOTSUP;
}

bool
pci_device_iommu_support_va(const struct rte_pci_device *dev __rte_unused)
{
	/* Per-device IOMMU presence is not yet represented by the PCI capability. */
	return false;
}

enum rte_iova_mode
pci_device_iova_mode(const struct rte_pci_driver *driver __rte_unused,
		const struct rte_pci_device *device __rte_unused)
{
	return RTE_IOVA_DC;
}

RTE_EXPORT_SYMBOL(rte_pci_os_configure)
int
rte_pci_os_configure(uint64_t device_cap, const uint64_t bar_caps[6],
			  uint64_t mmio_base, uint64_t mmio_size)
{
	if (g_configured || !bar_caps || device_cap >= CAP_HANDLE_LIMIT)
		return -EINVAL;
	memcpy(g_bar_caps, bar_caps, sizeof(g_bar_caps));
	if (rte_os_pci_device_init(&g_os_pci, device_cap, g_bar_caps,
				      mmio_base, mmio_size) != 0) {
		return -EINVAL;
	}
	g_configured = 1;
	return 0;
}

RTE_EXPORT_SYMBOL(rte_pci_os_set_dma_arena)
int
rte_pci_os_set_dma_arena(struct rte_os_dma_arena *arena)
{
	if (!g_configured || g_rte_device || g_dma_arena || !arena ||
	    !arena->initialized || arena->device_cap != g_os_pci.device_cap)
		return -EINVAL;
	g_dma_arena = arena;
	return 0;
}

RTE_EXPORT_SYMBOL(rte_pci_os_dma_map)
int
rte_pci_os_dma_map(struct rte_pci_device *device, void *address,
			uint64_t iova, size_t length)
{
	if (!g_rte_device || device != &g_rte_device->device || !g_dma_arena ||
	    !length) {
		rte_errno = EINVAL;
		return -EINVAL;
	}
	if (rte_os_dma_map_lease(g_dma_arena, address, iova, length) != 0) {
		rte_errno = EACCES;
		return -EACCES;
	}
	return 0;
}

RTE_EXPORT_SYMBOL(rte_pci_os_dma_unmap)
int
rte_pci_os_dma_unmap(struct rte_pci_device *device, void *address,
			  uint64_t iova, size_t length)
{
	if (!g_rte_device || device != &g_rte_device->device || !g_dma_arena ||
	    !length) {
		rte_errno = EINVAL;
		return -EINVAL;
	}
	if (rte_os_dma_unmap_lease(g_dma_arena, address, iova, length) != 0) {
		rte_errno = EACCES;
		return -EACCES;
	}
	return 0;
}

int
rte_pci_scan(void)
{
	if (!rte_eal_has_pci()) return 0;
	if (!g_configured || g_rte_device) return 0;
	struct rte_pci_device_internal *internal = calloc(1, sizeof(*internal));
	if (!internal) return -ENOMEM;
	struct rte_pci_device *device = &internal->device;
	device->addr = (struct rte_pci_addr){
		.domain = 0,
		.bus = g_os_pci.info.bus,
		.devid = g_os_pci.info.device,
		.function = g_os_pci.info.function,
	};
	device->id = (struct rte_pci_id){
		.class_id = g_os_pci.info.class_code,
		.vendor_id = g_os_pci.info.vendor_id,
		.device_id = g_os_pci.info.device_id,
		.subsystem_vendor_id = RTE_PCI_ANY_ID,
		.subsystem_device_id = RTE_PCI_ANY_ID,
	};
	device->kdrv = RTE_PCI_KDRV_NONE;
	device->device.bus = &rte_pci_bus.bus;
	device->device.numa_node = 0;
	for (uint32_t i = 0; i < PCI_MAX_RESOURCE; ++i) {
		const kernel_device_bar_info_t *bar = &g_os_pci.info.bars[i];
		if (!(bar->flags & KERNEL_DEVICE_BAR_PRESENT) ||
		    (bar->flags & KERNEL_DEVICE_BAR_IO)) continue;
		device->mem_resource[i].phys_addr = bar->base;
		device->mem_resource[i].len = bar->size;
	}
	uint32_t subsystem = 0;
	if (rte_os_pci_config_read(&g_os_pci, 0x2c, 32, &subsystem) == 0) {
		device->id.subsystem_vendor_id = (uint16_t)subsystem;
		device->id.subsystem_device_id = (uint16_t)(subsystem >> 16);
	}
	pci_common_set(device);
	rte_pci_add_device(device);
	g_rte_device = internal;
	return 0;
}

RTE_EXPORT_SYMBOL(rte_pci_map_device)
int
rte_pci_map_device(struct rte_pci_device *device)
{
	if (!g_rte_device || device != &g_rte_device->device) return -ENODEV;
	uint32_t mapped = 0;
	for (uint32_t i = 0; i < PCI_MAX_RESOURCE; ++i) {
		if (!(g_os_pci.info.bars[i].flags & KERNEL_DEVICE_BAR_PRESENT) ||
		    (g_os_pci.info.bars[i].flags & KERNEL_DEVICE_BAR_IO) ||
		    g_bar_caps[i] >= CAP_HANDLE_LIMIT) continue;
		void *address = NULL;
		uint64_t device_address = 0, size = 0;
		int rc = rte_os_pci_map_bar(&g_os_pci, i, &address,
					      &device_address, &size);
		if (rc != 0) {
			rte_pci_unmap_device(device);
			return rc;
		}
		device->mem_resource[i].addr = address;
		device->mem_resource[i].phys_addr = device_address;
		device->mem_resource[i].len = size;
		mapped++;
	}
	return mapped ? 0 : -EACCES;
}

RTE_EXPORT_SYMBOL(rte_pci_unmap_device)
void
rte_pci_unmap_device(struct rte_pci_device *device)
{
	if (!g_rte_device || device != &g_rte_device->device) return;
	if (rte_os_pci_quiesce(&g_os_pci) != 0) return;
	for (uint32_t i = 0; i < PCI_MAX_RESOURCE; ++i) {
		if (!g_os_pci.bars[i].mapping.mapped) continue;
		if (rte_os_pci_unmap_bar(&g_os_pci, i) == 0)
			device->mem_resource[i].addr = NULL;
	}
}

RTE_EXPORT_SYMBOL(rte_pci_os_dma_heap_add)
int
rte_pci_os_dma_heap_add(const char *heap_name, size_t bytes,
			     size_t alignment,
			     driver_dma_direction_t direction,
			     int *socket_id_out, void **base_out,
			     uint64_t *iova_out)
{
	struct os_dma_heap_segment *segment;
	struct os_dma_heap *heap;
	rte_iova_t *iovas = NULL;
	void *base = NULL;
	uint64_t iova = 0;
	size_t length, pages;
	int heap_index, segment_index, ret = -1;
	int heap_created = 0;

	if (!heap_name || !bytes || !socket_id_out || !base_out || !iova_out ||
	    strnlen(heap_name, OS_DMA_HEAP_NAME_LEN) == 0 ||
	    strnlen(heap_name, OS_DMA_HEAP_NAME_LEN) >=
		OS_DMA_HEAP_NAME_LEN || !g_rte_device || !g_dma_arena) {
		rte_errno = EINVAL;
		return -EINVAL;
	}
	if (alignment > RTE_OS_DMA_MAX_ALIGNMENT ||
	    (alignment > RTE_OS_DMA_PAGE_SIZE &&
	     (alignment & (alignment - 1U))) ||
	    (direction != DRIVER_DMA_TO_DEVICE &&
	     direction != DRIVER_DMA_FROM_DEVICE &&
	     direction != DRIVER_DMA_BIDIRECTIONAL)) {
		rte_errno = EINVAL;
		return -EINVAL;
	}
	if (bytes > SIZE_MAX - (RTE_OS_DMA_PAGE_SIZE - 1U)) {
		rte_errno = EOVERFLOW;
		return -EOVERFLOW;
	}
	length = RTE_ALIGN_CEIL(bytes, RTE_OS_DMA_PAGE_SIZE);
	pages = length / RTE_OS_DMA_PAGE_SIZE;
	if (pages > UINT_MAX || pages > SIZE_MAX / sizeof(*iovas)) {
		rte_errno = EOVERFLOW;
		return -EOVERFLOW;
	}

	pthread_mutex_lock(&g_dma_heap_lock);
	heap_index = os_dma_heap_find(heap_name);
	if (heap_index < 0) {
		for (uint32_t i = 0; i < OS_DMA_HEAP_LIMIT; ++i)
			if (!g_dma_heaps[i].active) {
				heap_index = (int)i;
				break;
			}
		if (heap_index < 0) {
			rte_errno = ENOSPC;
			ret = -ENOSPC;
			goto out;
		}
		if (rte_malloc_heap_create(heap_name) != 0) {
			ret = rte_errno ? -rte_errno : -ENOMEM;
			goto out;
		}
		int socket_id = rte_malloc_heap_get_socket(heap_name);
		if (socket_id < 0) {
			(void)rte_malloc_heap_destroy(heap_name);
			ret = rte_errno ? -rte_errno : -ENOMEM;
			goto out;
		}
		heap = &g_dma_heaps[heap_index];
		memset(heap, 0, sizeof(*heap));
		memcpy(heap->name, heap_name, strlen(heap_name) + 1U);
		heap->socket_id = socket_id;
		heap->active = 1;
		heap_created = 1;
	} else {
		heap = &g_dma_heaps[heap_index];
	}

	segment_index = -1;
	for (uint32_t i = 0; i < OS_DMA_HEAP_LIMIT; ++i)
		if (!g_dma_heap_segments[i].active) {
			segment_index = (int)i;
			break;
		}
	if (segment_index < 0) {
		rte_errno = ENOSPC;
		ret = -ENOSPC;
		goto rollback_heap;
	}
	if (rte_os_dma_alloc(g_dma_arena, length, alignment, direction,
				&base, &iova) != 0) {
		rte_errno = ENOMEM;
		ret = -ENOMEM;
		goto rollback_heap;
	}
	iovas = calloc(pages, sizeof(*iovas));
	if (!iovas) {
		rte_errno = ENOMEM;
		ret = -ENOMEM;
		goto rollback_dma;
	}
	for (size_t page = 0; page < pages; ++page) {
		uint64_t page_iova;
		void *page_va = (uint8_t *)base + page * RTE_OS_DMA_PAGE_SIZE;
		if (rte_os_dma_iova(g_dma_arena, page_va,
				      RTE_OS_DMA_PAGE_SIZE, &page_iova) != 0 ||
		    page_iova != iova + page * RTE_OS_DMA_PAGE_SIZE) {
			rte_errno = EIO;
			ret = -EIO;
			goto rollback_dma;
		}
		iovas[page] = page_iova;
	}
	if (rte_malloc_heap_memory_add(heap_name, base, length, iovas,
				       (unsigned int)pages,
				       RTE_OS_DMA_PAGE_SIZE) != 0) {
		ret = rte_errno ? -rte_errno : -ENOMEM;
		goto rollback_dma;
	}
	segment = &g_dma_heap_segments[segment_index];
	memset(segment, 0, sizeof(*segment));
	memcpy(segment->heap_name, heap_name, strlen(heap_name) + 1U);
	segment->base = base;
	segment->length = length;
	segment->heap_index = (uint32_t)heap_index;
	segment->registered = 1;
	segment->active = 1;
	++heap->segments;
	*socket_id_out = heap->socket_id;
	*base_out = base;
	*iova_out = iova;
	ret = 0;
	goto out;

rollback_dma:
	free(iovas);
	if (base && rte_os_dma_free(g_dma_arena, base) != 0) {
		segment = &g_dma_heap_segments[segment_index];
		memset(segment, 0, sizeof(*segment));
		memcpy(segment->heap_name, heap_name, strlen(heap_name) + 1U);
		segment->base = base;
		segment->length = length;
		segment->heap_index = (uint32_t)heap_index;
		segment->active = 1;
		++heap->segments;
		*socket_id_out = heap->socket_id;
		*base_out = base;
		*iova_out = iova;
		goto out;
	}
rollback_heap:
	if (heap_created) {
		(void)rte_malloc_heap_destroy(heap_name);
		memset(&g_dma_heaps[heap_index], 0, sizeof(g_dma_heaps[heap_index]));
	}
out:
	pthread_mutex_unlock(&g_dma_heap_lock);
	return ret;
}

RTE_EXPORT_SYMBOL(rte_pci_os_dma_heap_remove)
int
rte_pci_os_dma_heap_remove(const char *heap_name, void *base,
				size_t bytes)
{
	struct os_dma_heap_segment *segment;
	struct os_dma_heap *heap;
	size_t length;
	int segment_index, ret;

	if (!heap_name || !base || !bytes ||
	    strnlen(heap_name, OS_DMA_HEAP_NAME_LEN) == 0 ||
	    strnlen(heap_name, OS_DMA_HEAP_NAME_LEN) >=
		OS_DMA_HEAP_NAME_LEN ||
	    bytes > SIZE_MAX - (RTE_OS_DMA_PAGE_SIZE - 1U) || !g_dma_arena) {
		rte_errno = EINVAL;
		return -EINVAL;
	}
	length = RTE_ALIGN_CEIL(bytes, RTE_OS_DMA_PAGE_SIZE);
	pthread_mutex_lock(&g_dma_heap_lock);
	segment_index = os_dma_segment_find(heap_name, base, length);
	if (segment_index < 0) {
		rte_errno = ENOENT;
		ret = -ENOENT;
		goto out;
	}
	segment = &g_dma_heap_segments[segment_index];
	int leases = rte_os_dma_allocation_has_leases(g_dma_arena, base);
	if (leases != 0) {
		rte_errno = EBUSY;
		ret = -EBUSY;
		goto out;
	}
	if (segment->registered) {
		ret = rte_malloc_heap_memory_remove(heap_name, base, length);
		if (ret != 0) {
			ret = rte_errno ? -rte_errno : -EBUSY;
			goto out;
		}
		segment->registered = 0;
	}
	if (rte_os_dma_free(g_dma_arena, base) != 0) {
		rte_errno = EIO;
		ret = -EIO;
		goto out;
	}
	heap = &g_dma_heaps[segment->heap_index];
	memset(segment, 0, sizeof(*segment));
	if (heap->segments > 0)
		--heap->segments;
	if (heap->segments == 0 && rte_malloc_heap_destroy(heap->name) == 0)
		memset(heap, 0, sizeof(*heap));
	ret = 0;
out:
	pthread_mutex_unlock(&g_dma_heap_lock);
	return ret;
}

RTE_EXPORT_SYMBOL(rte_pci_read_config)
int
rte_pci_read_config(const struct rte_pci_device *device, void *buffer,
		    size_t length, off_t offset)
{
	if (!g_rte_device || device != &g_rte_device->device || !buffer ||
	    !length || offset < 0 || (uint64_t)offset > 0x1000U ||
	    length > 0x1000U - (uint64_t)offset) return -EINVAL;
	uint8_t *dst = buffer;
	for (size_t done = 0; done < length;) {
		uint8_t width = 8;
		if (length - done >= 4 && (((uint64_t)offset + done) & 3U) == 0)
			width = 32;
		else if (length - done >= 2 && (((uint64_t)offset + done) & 1U) == 0)
			width = 16;
		uint32_t value = 0;
		if (rte_os_pci_config_read(&g_os_pci,
					      (uint16_t)((uint64_t)offset + done),
					      width, &value) != 0) return -EIO;
		memcpy(dst + done, &value, width / 8U);
		done += width / 8U;
	}
	return (int)length;
}

RTE_EXPORT_SYMBOL(rte_pci_write_config)
int
rte_pci_write_config(const struct rte_pci_device *device, const void *buffer,
		     size_t length, off_t offset)
{
	if (!g_rte_device || device != &g_rte_device->device || !buffer ||
	    offset != 4 || length != sizeof(uint16_t)) return -EPERM;
	uint16_t command;
	memcpy(&command, buffer, sizeof(command));
	return rte_os_pci_config_write(&g_os_pci, 4, 16, command) == 0 ?
		(int)length : -EIO;
}

RTE_EXPORT_EXPERIMENTAL_SYMBOL(rte_pci_mmio_read, 23.07)
int
rte_pci_mmio_read(const struct rte_pci_device *device, int bar, void *buffer,
		  size_t length, off_t offset)
{
	if (!g_rte_device || device != &g_rte_device->device || bar < 0 ||
	    bar >= PCI_MAX_RESOURCE || !buffer || offset < 0 ||
	    !device->mem_resource[bar].addr ||
	    (uint64_t)offset > device->mem_resource[bar].len ||
	    length > device->mem_resource[bar].len - (uint64_t)offset) return -EINVAL;
	volatile const uint8_t *source =
		(volatile const uint8_t *)device->mem_resource[bar].addr + offset;
	uint8_t *destination = buffer;
	for (size_t i = 0; i < length; ++i) destination[i] = source[i];
	return (int)length;
}

RTE_EXPORT_EXPERIMENTAL_SYMBOL(rte_pci_mmio_write, 23.07)
int
rte_pci_mmio_write(const struct rte_pci_device *device, int bar,
		   const void *buffer, size_t length, off_t offset)
{
	if (!g_rte_device || device != &g_rte_device->device || bar < 0 ||
	    bar >= PCI_MAX_RESOURCE || !buffer || offset < 0 ||
	    !device->mem_resource[bar].addr ||
	    (uint64_t)offset > device->mem_resource[bar].len ||
	    length > device->mem_resource[bar].len - (uint64_t)offset) return -EINVAL;
	volatile uint8_t *destination =
		(volatile uint8_t *)device->mem_resource[bar].addr + offset;
	const uint8_t *source = buffer;
	for (size_t i = 0; i < length; ++i) destination[i] = source[i];
	return (int)length;
}

RTE_EXPORT_SYMBOL(rte_pci_os_cleanup)
int
rte_pci_os_cleanup(void)
{
	if (!g_configured) return 0;
	if (g_rte_device && g_rte_device->device.driver) return -EBUSY;
	if (g_dma_arena && rte_os_dma_arena_has_leases(g_dma_arena) != 0)
		return -EBUSY;
	pthread_mutex_lock(&g_dma_heap_lock);
	for (uint32_t i = 0; i < OS_DMA_HEAP_LIMIT; ++i) {
		struct os_dma_heap *heap = &g_dma_heaps[i];
		if (!heap->active)
			continue;
		if (heap->segments != 0 || rte_malloc_heap_destroy(heap->name) != 0) {
			pthread_mutex_unlock(&g_dma_heap_lock);
			return -EBUSY;
		}
		memset(heap, 0, sizeof(*heap));
	}
	pthread_mutex_unlock(&g_dma_heap_lock);
	if (g_rte_device) rte_pci_unmap_device(&g_rte_device->device);
	if (g_rte_device) {
		for (uint32_t i = 0; i < PCI_MAX_RESOURCE; ++i)
			if (g_os_pci.bars[i].mapping.mapped) return -EIO;
	}
	if (rte_os_pci_device_fini(&g_os_pci) != 0) return -EIO;
	if (g_rte_device) {
		TAILQ_REMOVE(&rte_pci_bus.device_list, &g_rte_device->device, next);
		free(g_rte_device->device.bus_info);
		free(g_rte_device);
		g_rte_device = NULL;
	}
	g_dma_arena = NULL;
	g_configured = 0;
	return 0;
}
