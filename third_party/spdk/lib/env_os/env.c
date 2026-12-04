/*   SPDX-License-Identifier: BSD-3-Clause
 *   OS SPDK environment primitives. Device visibility is limited to
 *   manifest-granted capabilities; the backend does not perform global PCI
 *   discovery and does not yet deliver PCI interrupts or hotplug events.
 */

#include "spdk/env.h"
#include "spdk/cpuset.h"
#include "spdk/env_os.h"

#include "spdk_os_dma.h"
#include "driver_mmio.h"
#include "driver_pci.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define OS_ALLOC_LIMIT 256U
#define OS_THREAD_LIMIT 8U
#define OS_CACHELINE 64U
#define OS_PCI_DRIVER_LIMIT 32U
#define OS_MEMZONE_LIMIT 16U
#define OS_MMIO_PAGE_SIZE 4096ULL

struct spdk_pci_driver {
	const char *name;
	struct spdk_pci_id *id_table;
	uint32_t flags;
};

typedef struct {
	struct spdk_pci_device public;
	kernel_device_info_t info;
	driver_mmio_mapping_t mappings[6];
	uint8_t attached;
	uint8_t removed;
} os_pci_device_t;

typedef struct {
	void *address;
	size_t size;
	size_t alignment;
	uint8_t dma;
} os_allocation_t;

typedef struct {
	thread_start_fn function;
	void *argument;
	pthread_t thread;
	uint32_t created;
	uint32_t joined;
} os_thread_t;

typedef struct {
	char name[SPDK_MAX_MEMZONE_NAME_LEN];
	void *address;
	size_t size;
} os_memzone_t;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static spdk_os_dma_arena_t g_dma_arena;
static os_allocation_t g_allocations[OS_ALLOC_LIMIT];
static os_thread_t g_threads[OS_THREAD_LIMIT];
static os_memzone_t g_memzones[OS_MEMZONE_LIMIT];
static uint32_t g_initialized;
static uint32_t g_pci_enabled;
static _Thread_local uint32_t g_current_core;
static struct spdk_pci_driver g_pci_drivers[OS_PCI_DRIVER_LIMIT];
static uint32_t g_pci_driver_count;
static os_pci_device_t g_pci_device;
static struct spdk_env_os_context g_context;
static uint64_t g_mmio_next;
static struct spdk_pci_driver *g_nvme_driver;

static int os_pci_map_bar(struct spdk_pci_device *dev, uint32_t bar,
			     void **mapped_addr, uint64_t *phys_addr,
			     uint64_t *size);
static int os_pci_unmap_bar(struct spdk_pci_device *dev, uint32_t bar,
			       void *mapped_addr);
static int os_pci_cfg_read(struct spdk_pci_device *dev, void *value,
			      uint32_t len, uint32_t offset);
static int os_pci_cfg_write(struct spdk_pci_device *dev, void *value,
			       uint32_t len, uint32_t offset);

static size_t os_alignment(size_t alignment) {
	if (alignment < OS_CACHELINE) alignment = OS_CACHELINE;
	if ((alignment & (alignment - 1U)) != 0 || alignment > (2U * 1024U * 1024U))
		return 0;
	return alignment;
}

static int os_record_allocation(void *address, size_t size,
				  size_t alignment, uint8_t dma) {
	for (uint32_t i = 0; i < OS_ALLOC_LIMIT; ++i) {
		if (!g_allocations[i].address) {
			g_allocations[i] = (os_allocation_t){
				.address = address,
				.size = size,
				.alignment = alignment,
				.dma = dma,
			};
			return 0;
		}
	}
	return -1;
}

static int os_find_allocation(void *address) {
	for (uint32_t i = 0; i < OS_ALLOC_LIMIT; ++i)
		if (g_allocations[i].address == address) return (int)i;
	return -1;
}

void *
spdk_malloc(size_t size, size_t align, uint64_t *unused, int numa_id,
	    uint32_t flags)
{
	if (!g_initialized || !size || unused || numa_id != SPDK_ENV_NUMA_ID_ANY ||
	    !flags || (flags & ~(SPDK_MALLOC_DMA | SPDK_MALLOC_SHARE))) return NULL;
	size_t alignment = os_alignment(align);
	if (!alignment) return NULL;
	int dma = (flags & SPDK_MALLOC_DMA) != 0;
	/* The backend is primary-process only, so SHARE-only objects remain
	 * private to this process. Secondary-process attachment is unsupported. */
	void *address = NULL;
	uint64_t ignored_iova = 0;
	if (dma) {
		if (spdk_os_dma_alloc(&g_dma_arena, size, alignment, &address,
					 &ignored_iova) != 0) return NULL;
	} else if (posix_memalign(&address, alignment, size) != 0) {
		return NULL;
	}

	pthread_mutex_lock(&g_lock);
	int recorded = os_record_allocation(address, size, alignment,
					       (uint8_t)dma);
	pthread_mutex_unlock(&g_lock);
	if (recorded != 0) {
		if (dma) (void)spdk_os_dma_free(&g_dma_arena, address);
		else free(address);
		return NULL;
	}
	return address;
}

void *
spdk_zmalloc(size_t size, size_t align, uint64_t *unused, int numa_id,
	    uint32_t flags)
{
	void *address = spdk_malloc(size, align, unused, numa_id, flags);
	if (!address) return NULL;
	if (!(flags & SPDK_MALLOC_DMA)) memset(address, 0, size);
	return address;
}

void
spdk_free(void *address)
{
	if (!address) return;
	pthread_mutex_lock(&g_lock);
	int index = os_find_allocation(address);
	if (index < 0) {
		pthread_mutex_unlock(&g_lock);
		return;
	}
	os_allocation_t allocation = g_allocations[index];
	if (allocation.dma) {
		if (spdk_os_dma_free(&g_dma_arena, address) != 0) {
			pthread_mutex_unlock(&g_lock);
			return;
		}
	} else {
		free(address);
	}
	g_allocations[index] = (os_allocation_t){0};
	pthread_mutex_unlock(&g_lock);
}

void *
spdk_realloc(void *address, size_t size, size_t align)
{
	if (!address) return spdk_malloc(size, align, NULL,
						 SPDK_ENV_NUMA_ID_ANY, SPDK_MALLOC_SHARE);
	if (!size) {
		spdk_free(address);
		return NULL;
	}
	align = os_alignment(align);
	if (!align) return NULL;
	pthread_mutex_lock(&g_lock);
	int index = os_find_allocation(address);
	if (index < 0 || g_allocations[index].dma) {
		pthread_mutex_unlock(&g_lock);
		return NULL;
	}
	size_t old_size = g_allocations[index].size;
	size_t old_alignment = g_allocations[index].alignment;
	pthread_mutex_unlock(&g_lock);
	if (align < old_alignment) align = old_alignment;
	void *replacement = spdk_malloc(size, align, NULL,
					SPDK_ENV_NUMA_ID_ANY, SPDK_MALLOC_SHARE);
	if (!replacement) return NULL;
	memcpy(replacement, address, old_size < size ? old_size : size);
	spdk_free(address);
	return replacement;
}

void *spdk_dma_malloc(size_t size, size_t align, uint64_t *unused) {
	return spdk_malloc(size, align, unused, SPDK_ENV_NUMA_ID_ANY,
			   SPDK_MALLOC_DMA | SPDK_MALLOC_SHARE);
}

void *spdk_dma_malloc_socket(size_t size, size_t align, uint64_t *unused,
			     int numa_id) {
	return spdk_malloc(size, align, unused, numa_id,
			   SPDK_MALLOC_DMA | SPDK_MALLOC_SHARE);
}

void *spdk_dma_zmalloc(size_t size, size_t align, uint64_t *unused) {
	return spdk_zmalloc(size, align, unused, SPDK_ENV_NUMA_ID_ANY,
			   SPDK_MALLOC_DMA | SPDK_MALLOC_SHARE);
}

void *spdk_dma_zmalloc_socket(size_t size, size_t align, uint64_t *unused,
			      int numa_id) {
	return spdk_zmalloc(size, align, unused, numa_id,
			   SPDK_MALLOC_DMA | SPDK_MALLOC_SHARE);
}

void *spdk_dma_realloc(void *address, size_t size, size_t align,
		       uint64_t *unused) {
	(void)address; (void)size; (void)align; (void)unused;
	/* SPDK NVMe core does not use DMA realloc; moving a live device mapping
	 * requires a device quiescence protocol, so fail instead of guessing. */
	return NULL;
}

void spdk_dma_free(void *address) { spdk_free(address); }

void *
spdk_memzone_reserve_aligned(const char *name, size_t size, int numa_id,
			     unsigned flags, unsigned alignment)
{
	if (!g_initialized || !name || !name[0] ||
	    strnlen(name, SPDK_MAX_MEMZONE_NAME_LEN) >= SPDK_MAX_MEMZONE_NAME_LEN ||
	    !size || (numa_id != SPDK_ENV_NUMA_ID_ANY && numa_id != 0) ||
	    (flags & ~SPDK_MEMZONE_NO_IOVA_CONTIG)) return NULL;
	if (alignment < OS_CACHELINE) alignment = OS_CACHELINE;
	if (!os_alignment(alignment)) return NULL;
	pthread_mutex_lock(&g_lock);
	int free_slot = -1;
	for (uint32_t i = 0; i < OS_MEMZONE_LIMIT; ++i) {
		if (g_memzones[i].address && strcmp(g_memzones[i].name, name) == 0) {
			pthread_mutex_unlock(&g_lock);
			return NULL;
		}
		if (!g_memzones[i].address && free_slot < 0) free_slot = (int)i;
	}
	pthread_mutex_unlock(&g_lock);
	if (free_slot < 0) return NULL;
	/* SPDK's only current caller reserves process metadata with
	 * SPDK_MEMZONE_NO_IOVA_CONTIG. IOVA-contiguous reservations use the
	 * capability-scoped DMA allocator. */
	uint32_t alloc_flags = (flags & SPDK_MEMZONE_NO_IOVA_CONTIG) ?
		SPDK_MALLOC_SHARE : (SPDK_MALLOC_DMA | SPDK_MALLOC_SHARE);
	void *address = spdk_zmalloc(size, alignment, NULL,
				     SPDK_ENV_NUMA_ID_ANY, alloc_flags);
	if (!address) return NULL;
	memset(address, 0, size);
	pthread_mutex_lock(&g_lock);
	int duplicate_name = 0;
	for (uint32_t i = 0; i < OS_MEMZONE_LIMIT; ++i) {
		if (g_memzones[i].address &&
		    strcmp(g_memzones[i].name, name) == 0) {
			duplicate_name = 1;
			break;
		}
	}
	if (duplicate_name || g_memzones[free_slot].address) {
		pthread_mutex_unlock(&g_lock);
		spdk_free(address);
		return NULL;
	}
	strncpy(g_memzones[free_slot].name, name,
		SPDK_MAX_MEMZONE_NAME_LEN - 1U);
	g_memzones[free_slot].address = address;
	g_memzones[free_slot].size = size;
	pthread_mutex_unlock(&g_lock);
	return address;
}

void *spdk_memzone_reserve(const char *name, size_t size, int numa_id,
			   unsigned flags) {
	return spdk_memzone_reserve_aligned(name, size, numa_id, flags,
					    OS_CACHELINE);
}

void *spdk_memzone_lookup(const char *name) {
	if (!name) return NULL;
	pthread_mutex_lock(&g_lock);
	void *address = NULL;
	for (uint32_t i = 0; i < OS_MEMZONE_LIMIT; ++i)
		if (g_memzones[i].address && strcmp(g_memzones[i].name, name) == 0) {
			address = g_memzones[i].address;
			break;
		}
	pthread_mutex_unlock(&g_lock);
	return address;
}

int spdk_memzone_free(const char *name) {
	if (!name) return -1;
	pthread_mutex_lock(&g_lock);
	int index = -1;
	for (uint32_t i = 0; i < OS_MEMZONE_LIMIT; ++i)
		if (g_memzones[i].address && strcmp(g_memzones[i].name, name) == 0) {
			index = (int)i;
			break;
		}
	if (index < 0) {
		pthread_mutex_unlock(&g_lock);
		return -1;
	}
	void *address = g_memzones[index].address;
	g_memzones[index] = (os_memzone_t){0};
	pthread_mutex_unlock(&g_lock);
	spdk_free(address);
	return 0;
}

void spdk_memzone_dump(FILE *file) {
	if (!file) return;
	pthread_mutex_lock(&g_lock);
	for (uint32_t i = 0; i < OS_MEMZONE_LIMIT; ++i)
		if (g_memzones[i].address)
			fprintf(file, "%s %zu\n", g_memzones[i].name,
				g_memzones[i].size);
	pthread_mutex_unlock(&g_lock);
}

uint64_t
spdk_vtophys(const void *address, uint64_t *size)
{
	if (!g_initialized || !address) return SPDK_VTOPHYS_ERROR;
	uint64_t span = size && *size ? *size : 1U;
	uint64_t iova = 0, contiguous = 0;
	if (spdk_os_dma_vtophys(&g_dma_arena, address, span, &iova,
				   &contiguous) != 0) return SPDK_VTOPHYS_ERROR;
	if (size) *size = contiguous;
	return iova;
}

void spdk_env_opts_init(struct spdk_env_opts *opts) {
	if (!opts) return;
	memset(opts, 0, sizeof(*opts));
	opts->main_core = 0;
	opts->no_pci = true;
	opts->no_huge = true;
	opts->opts_size = sizeof(*opts);
}

int
spdk_env_init(const struct spdk_env_opts *opts)
{
	if (g_initialized || !opts || opts->opts_size < sizeof(*opts) ||
	    opts->main_core > 0 || (opts->main_core < 0 && opts->main_core != -1) ||
	    opts->shm_id != 0 || opts->num_pci_addr != 0 ||
	    opts->pci_allowed || opts->pci_blocked || !opts->env_context)
		return -EINVAL;
	const struct spdk_env_os_context *context = opts->env_context;
	if (context->magic != SPDK_ENV_OS_CONTEXT_MAGIC ||
	    context->version != SPDK_ENV_OS_CONTEXT_VERSION ||
	    context->size < sizeof(*context) ||
	    (!opts->no_pci && (context->device_cap >= CAP_HANDLE_LIMIT ||
	     !context->mmio_virtual_base || !context->mmio_virtual_size ||
	     context->mmio_virtual_size > UINT64_MAX - context->mmio_virtual_base)))
		return -EINVAL;
	if (spdk_os_dma_arena_init(&g_dma_arena,
			context->memory_broker_cap, context->device_cap,
			context->dma_virtual_base, context->dma_virtual_size,
			context->dma_address_bits) != 0) return -EINVAL;
	g_context = *context;
	g_pci_enabled = !opts->no_pci;
	g_mmio_next = context->mmio_virtual_base;
	if (!opts->no_pci) {
		os_pci_device_t *device = &g_pci_device;
		memset(device, 0, sizeof(*device));
		if (driver_pci_get_info(context->device_cap, &device->info) != 0) {
			(void)spdk_os_dma_arena_fini(&g_dma_arena);
			return -EINVAL;
		}
		device->public.dev_handle = device;
		device->public.addr = (struct spdk_pci_addr){
			.domain = 0, .bus = device->info.bus,
			.dev = device->info.device, .func = device->info.function,
		};
		device->public.id.vendor_id = device->info.vendor_id;
		device->public.id.device_id = device->info.device_id;
		device->public.id.class_id = device->info.class_code;
		device->public.numa_id = 0;
		device->public.type = "os";
		device->public.map_bar = os_pci_map_bar;
		device->public.unmap_bar = os_pci_unmap_bar;
		device->public.cfg_read = os_pci_cfg_read;
		device->public.cfg_write = os_pci_cfg_write;
		device->public.internal.claim_fd = -1;
		for (uint32_t i = 0; i < 6; ++i)
			driver_mmio_mapping_init(&device->mappings[i]);
		uint32_t subsystem = 0;
		if (driver_pci_config_read(context->device_cap, 0x2c, 32,
					   &subsystem) == 0) {
			device->public.id.subvendor_id = (uint16_t)subsystem;
			device->public.id.subdevice_id = (uint16_t)(subsystem >> 16);
		}
	}
	g_current_core = 0;
	g_initialized = 1;
	return 0;
}

void
spdk_env_fini(void)
{
	spdk_env_thread_wait_all();
	if (g_context.device_cap < CAP_HANDLE_LIMIT) {
		if (g_pci_enabled) {
			spdk_pci_device_detach(&g_pci_device.public);
			if (g_pci_device.attached) return;
			for (uint32_t i = 0; i < 6; ++i)
				if (g_pci_device.mappings[i].mapped) return;
		} else if (syscall2(SYS_DEVICE_BUS_MASTER,
					   g_context.device_cap, 0) != 0) {
			return;
		}
	}
	pthread_mutex_lock(&g_lock);
	for (uint32_t i = 0; i < OS_ALLOC_LIMIT; ++i) {
		if (!g_allocations[i].address) continue;
		if (g_allocations[i].dma) {
			if (spdk_os_dma_free(&g_dma_arena,
						g_allocations[i].address) != 0) continue;
		} else {
			free(g_allocations[i].address);
		}
		g_allocations[i] = (os_allocation_t){0};
	}
	memset(g_memzones, 0, sizeof(g_memzones));
	pthread_mutex_unlock(&g_lock);
	if (spdk_os_dma_arena_fini(&g_dma_arena) == 0) g_initialized = 0;
}

uint32_t spdk_env_get_core_count(void) { return 1; }
uint32_t spdk_env_get_current_core(void) { return g_current_core; }
uint32_t spdk_env_get_main_core(void) { return 0; }
uint32_t spdk_env_get_first_core(void) { return 0; }
uint32_t spdk_env_get_last_core(void) { return 0; }
uint32_t spdk_env_get_next_core(uint32_t prev_core) {
	return prev_core == 0 ? UINT32_MAX : 0;
}
int32_t spdk_env_get_numa_id(uint32_t core) {
	return core == 0 ? 0 : SPDK_ENV_NUMA_ID_ANY;
}
int32_t spdk_env_get_first_numa_id(void) { return 0; }
int32_t spdk_env_get_last_numa_id(void) { return 0; }
int32_t spdk_env_get_next_numa_id(int32_t previous) {
	return previous < 0 ? 0 : INT32_MAX;
}

void spdk_env_get_cpuset(struct spdk_cpuset *cpuset) {
	if (!cpuset) return;
	spdk_cpuset_zero(cpuset);
	spdk_cpuset_set_cpu(cpuset, 0, true);
}

bool spdk_env_core_get_smt_cpuset(struct spdk_cpuset *cpuset, uint32_t core) {
	if (cpuset) spdk_cpuset_zero(cpuset);
	(void)core;
	return false;
}

static void *os_thread_entry(void *opaque) {
	os_thread_t *thread = opaque;
	g_current_core = 0;
	int result = thread->function(thread->argument);
	return (void *)(intptr_t)result;
}

int
spdk_env_thread_launch_pinned(uint32_t core, thread_start_fn function,
			      void *argument)
{
	if (!g_initialized || core != 0 || !function) return -EINVAL;
	pthread_mutex_lock(&g_lock);
	os_thread_t *thread = &g_threads[0];
	if (thread->created && !thread->joined) {
		pthread_mutex_unlock(&g_lock);
		return -EBUSY;
	}
	*thread = (os_thread_t){
		.function = function,
		.argument = argument,
	};
	int rc = pthread_create(&thread->thread, NULL, os_thread_entry, thread);
	if (rc == 0) thread->created = 1;
	pthread_mutex_unlock(&g_lock);
	return rc ? -rc : 0;
}

void
spdk_env_thread_wait_all(void)
{
	os_thread_t *thread = &g_threads[0];
	pthread_mutex_lock(&g_lock);
	int join = thread->created && !thread->joined;
	pthread_t handle = thread->thread;
	pthread_mutex_unlock(&g_lock);
	if (join) {
		(void)pthread_join(handle, NULL);
		pthread_mutex_lock(&g_lock);
		thread->joined = 1;
		pthread_mutex_unlock(&g_lock);
	}
}

bool spdk_process_is_primary(void) { return true; }

uint64_t
spdk_get_ticks(void)
{
	struct timespec now;
	if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return 0;
	return (uint64_t)now.tv_sec * 1000000000ULL + (uint64_t)now.tv_nsec;
}

uint64_t spdk_get_ticks_hz(void) { return 1000000000ULL; }

void
spdk_delay_us(unsigned int microseconds)
{
	struct timespec delay = {
		.tv_sec = microseconds / 1000000U,
		.tv_nsec = (long)(microseconds % 1000000U) * 1000L,
	};
	while (nanosleep(&delay, &delay) != 0 && errno == EINTR) {}
}

void spdk_pause(void) {
#if defined(__x86_64__)
	__asm__ volatile("pause" ::: "memory");
#elif defined(__aarch64__)
	__asm__ volatile("yield" ::: "memory");
#endif
}

/* PCI operations are deliberately limited to the single function and BAR
 * capabilities explicitly supplied by the device manifest. This backend
 * never scans configuration space or discovers devices system-wide. */
void
spdk_pci_driver_register(const char *name, struct spdk_pci_id *id_table,
			 uint32_t flags)
{
	if (!name || !id_table || g_pci_driver_count >= OS_PCI_DRIVER_LIMIT)
		return;
	struct spdk_pci_driver *driver = &g_pci_drivers[g_pci_driver_count++];
	*driver = (struct spdk_pci_driver){
		.name = name, .id_table = id_table, .flags = flags,
	};
	if (strcmp(name, "nvme") == 0) g_nvme_driver = driver;
}

struct spdk_pci_driver *spdk_pci_get_driver(const char *name) {
	if (!name) return NULL;
	for (uint32_t i = 0; i < g_pci_driver_count; ++i)
		if (strcmp(name, g_pci_drivers[i].name) == 0) return &g_pci_drivers[i];
	return NULL;
}

struct spdk_pci_driver *spdk_pci_nvme_get_driver(void) {
	return g_nvme_driver;
}

static int
os_pci_id_matches(const struct spdk_pci_driver *driver)
{
	if (!driver || !driver->id_table) return 0;
	const struct spdk_pci_id *id = driver->id_table;
	for (uint32_t n = 0; n < 256; ++n, ++id) {
		if (!id->vendor_id && !id->device_id && !id->class_id) break;
		if (id->vendor_id != SPDK_PCI_ANY_ID &&
		    id->vendor_id != g_pci_device.public.id.vendor_id) continue;
		if (id->device_id != SPDK_PCI_ANY_ID &&
		    id->device_id != g_pci_device.public.id.device_id) continue;
		if (id->subvendor_id != SPDK_PCI_ANY_ID &&
		    id->subvendor_id != g_pci_device.public.id.subvendor_id) continue;
		if (id->subdevice_id != SPDK_PCI_ANY_ID &&
		    id->subdevice_id != g_pci_device.public.id.subdevice_id) continue;
		if (id->class_id != SPDK_PCI_CLASS_ANY_ID &&
		    id->class_id != g_pci_device.public.id.class_id) continue;
		return 1;
	}
	return 0;
}

int
spdk_pci_enumerate(struct spdk_pci_driver *driver, spdk_pci_enum_cb callback,
		   void *context)
{
	if (!g_initialized || !g_pci_enabled || !driver || !callback ||
	    g_context.device_cap >= CAP_HANDLE_LIMIT ||
	    !os_pci_id_matches(driver) ||
	    g_pci_device.attached) return 0;
	int result = callback(context, &g_pci_device.public);
	if (result < 0) return -1;
	if (result == 0) {
		g_pci_device.attached = 1;
		g_pci_device.public.internal.attached = true;
		g_pci_device.public.internal.driver = driver;
	}
	return 0;
}

int
spdk_pci_device_attach(struct spdk_pci_driver *driver, spdk_pci_enum_cb callback,
		       void *context, struct spdk_pci_addr *address)
{
	if (!address || !callback || !g_initialized || !g_pci_enabled ||
	    spdk_pci_addr_compare(address, &g_pci_device.public.addr) != 0 ||
	    !os_pci_id_matches(driver) || g_pci_device.attached) return -1;
	int result = callback(context, &g_pci_device.public);
	if (result != 0) return -1;
	g_pci_device.attached = 1;
	g_pci_device.public.internal.attached = true;
	g_pci_device.public.internal.driver = driver;
	return 0;
}

void
spdk_pci_for_each_device(void *context,
			 void (*callback)(void *, struct spdk_pci_device *))
{
	if (g_pci_device.attached && callback) callback(context,
							      &g_pci_device.public);
}

static os_pci_device_t *os_pci_from_public(struct spdk_pci_device *dev) {
	if (!dev || dev != &g_pci_device.public || !g_initialized || !g_pci_enabled) return NULL;
	return &g_pci_device;
}

static int
os_pci_map_bar(struct spdk_pci_device *dev, uint32_t bar, void **mapped_addr,
		  uint64_t *phys_addr, uint64_t *size)
{
	os_pci_device_t *device = os_pci_from_public(dev);
	if (!device || bar >= 6 || !mapped_addr || !phys_addr || !size ||
	    g_context.bar_caps[bar] >= CAP_HANDLE_LIMIT ||
	    device->mappings[bar].mapped) return -EINVAL;
	const kernel_device_bar_info_t *info = &device->info.bars[bar];
	if (!(info->flags & KERNEL_DEVICE_BAR_PRESENT) ||
	    (info->flags & KERNEL_DEVICE_BAR_IO) || !info->size ||
	    (info->base & (OS_MMIO_PAGE_SIZE - 1U))) return -ENODEV;
	if (info->size > UINT64_MAX - (OS_MMIO_PAGE_SIZE - 1U))
		return -EOVERFLOW;
	uint64_t pages = (info->size + OS_MMIO_PAGE_SIZE - 1U) /
		OS_MMIO_PAGE_SIZE;
	if (pages > UINT64_MAX / OS_MMIO_PAGE_SIZE) return -EOVERFLOW;
	uint64_t bytes = pages * OS_MMIO_PAGE_SIZE;
	uint64_t mmio_end = g_context.mmio_virtual_base +
		g_context.mmio_virtual_size;
	if (bytes < info->size || g_mmio_next < g_context.mmio_virtual_base ||
	    g_mmio_next > mmio_end || bytes > mmio_end - g_mmio_next)
		return -ENOMEM;
	uint64_t virtual_address = g_mmio_next;
	if (driver_mmio_mapping_create(g_context.bar_caps[bar], virtual_address,
				       0, pages, MMIO_MAP_WRITE,
				       &device->mappings[bar]) != 0) return -EACCES;
	g_mmio_next += bytes;
	*mapped_addr = (void *)(uintptr_t)virtual_address;
	*phys_addr = info->base;
	*size = info->size;
	return 0;
}

static int
os_pci_unmap_bar(struct spdk_pci_device *dev, uint32_t bar, void *addr)
{
	os_pci_device_t *device = os_pci_from_public(dev);
	if (!device || bar >= 6 || !device->mappings[bar].mapped ||
	    addr != (void *)(uintptr_t)device->mappings[bar].virtual_base)
		return -EINVAL;
	return driver_mmio_mapping_destroy(&device->mappings[bar]) == 0 ? 0 : -EIO;
}

static int
os_pci_cfg_read(struct spdk_pci_device *dev, void *value, uint32_t len,
		   uint32_t offset)
{
	if (!os_pci_from_public(dev) || !value ||
	    (len != 1 && len != 2 && len != 4) || offset > UINT16_MAX) return -EINVAL;
	uint32_t raw = 0;
	if (driver_pci_config_read(g_context.device_cap, (uint16_t)offset,
				   (uint8_t)(len * 8U), &raw) != 0) return -EIO;
	memcpy(value, &raw, len);
	return (int)len;
}

static int
os_pci_cfg_write(struct spdk_pci_device *dev, void *value, uint32_t len,
		    uint32_t offset)
{
	if (!os_pci_from_public(dev) || !value || offset != 4 || len != 2)
		return -EPERM;
	uint16_t command;
	memcpy(&command, value, sizeof(command));
	if (command & (uint16_t)~0x0406U) return -EPERM;
	uint16_t set = command & 0x0402U;
	uint16_t clear = (uint16_t)(~command) & 0x0402U;
	if (driver_pci_command_update(g_context.device_cap, set, clear) != 0)
		return -EIO;
	if (syscall2(SYS_DEVICE_BUS_MASTER, g_context.device_cap,
		     (command & 0x0004U) ? 1U : 0U) != 0) return -EIO;
	return (int)len;
}

int spdk_pci_device_map_bar(struct spdk_pci_device *dev, uint32_t bar,
			    void **addr, uint64_t *phys, uint64_t *size) {
	return dev && dev->map_bar ? dev->map_bar(dev, bar, addr, phys, size) : -EINVAL;
}
int spdk_pci_device_unmap_bar(struct spdk_pci_device *dev, uint32_t bar,
			      void *addr) {
	return dev && dev->unmap_bar ? dev->unmap_bar(dev, bar, addr) : -EINVAL;
}
int spdk_pci_device_cfg_read(struct spdk_pci_device *dev, void *value,
			     uint32_t len, uint32_t offset) {
	return dev && dev->cfg_read ? dev->cfg_read(dev, value, len, offset) : -EINVAL;
}
int spdk_pci_device_cfg_write(struct spdk_pci_device *dev, void *value,
			      uint32_t len, uint32_t offset) {
	return dev && dev->cfg_write ? dev->cfg_write(dev, value, len, offset) : -EINVAL;
}
int spdk_pci_device_cfg_read8(struct spdk_pci_device *d, uint8_t *v, uint32_t o) { return spdk_pci_device_cfg_read(d, v, 1, o); }
int spdk_pci_device_cfg_read16(struct spdk_pci_device *d, uint16_t *v, uint32_t o) { return spdk_pci_device_cfg_read(d, v, 2, o); }
int spdk_pci_device_cfg_read32(struct spdk_pci_device *d, uint32_t *v, uint32_t o) { return spdk_pci_device_cfg_read(d, v, 4, o); }
int spdk_pci_device_cfg_write8(struct spdk_pci_device *d, uint8_t v, uint32_t o) { return spdk_pci_device_cfg_write(d, &v, 1, o); }
int spdk_pci_device_cfg_write16(struct spdk_pci_device *d, uint16_t v, uint32_t o) { return spdk_pci_device_cfg_write(d, &v, 2, o); }
int spdk_pci_device_cfg_write32(struct spdk_pci_device *d, uint32_t v, uint32_t o) { return spdk_pci_device_cfg_write(d, &v, 4, o); }

int spdk_pci_device_enable_interrupt(struct spdk_pci_device *dev) { (void)dev; return -ENOTSUP; }
int spdk_pci_device_disable_interrupt(struct spdk_pci_device *dev) { (void)dev; return 0; }
int spdk_pci_device_enable_interrupts(struct spdk_pci_device *dev, uint32_t n) { (void)dev; (void)n; return -ENOTSUP; }
int spdk_pci_device_disable_interrupts(struct spdk_pci_device *dev) { (void)dev; return 0; }
int spdk_pci_device_get_interrupt_efd(struct spdk_pci_device *dev) { (void)dev; return -ENOTSUP; }
int spdk_pci_device_get_interrupt_efd_by_index(struct spdk_pci_device *dev, uint32_t n) { (void)dev; (void)n; return -ENOTSUP; }
int spdk_pci_device_claim(struct spdk_pci_device *dev) { return os_pci_from_public(dev) ? 0 : -EINVAL; }
void spdk_pci_device_unclaim(struct spdk_pci_device *dev) { (void)dev; }
bool spdk_pci_device_is_removed(struct spdk_pci_device *dev) { return !os_pci_from_public(dev) || g_pci_device.removed; }
void spdk_pci_device_detach(struct spdk_pci_device *dev) {
	if (!os_pci_from_public(dev)) return;
	if (syscall2(SYS_DEVICE_BUS_MASTER, g_context.device_cap, 0) != 0) return;
	if (driver_pci_command_update(g_context.device_cap, 0x0400U, 0x0002U) != 0)
		return;
	for (uint32_t i = 0; i < 6; ++i)
		if (g_pci_device.mappings[i].mapped)
			(void)driver_mmio_mapping_destroy(&g_pci_device.mappings[i]);
	g_pci_device.attached = 0;
	g_pci_device.public.internal.attached = false;
	g_pci_device.public.internal.driver = NULL;
}

uint32_t spdk_pci_device_get_domain(struct spdk_pci_device *d) { return d ? d->addr.domain : 0; }
uint8_t spdk_pci_device_get_bus(struct spdk_pci_device *d) { return d ? d->addr.bus : 0; }
uint8_t spdk_pci_device_get_dev(struct spdk_pci_device *d) { return d ? d->addr.dev : 0; }
uint8_t spdk_pci_device_get_func(struct spdk_pci_device *d) { return d ? d->addr.func : 0; }
struct spdk_pci_addr spdk_pci_device_get_addr(struct spdk_pci_device *d) { return d ? d->addr : (struct spdk_pci_addr){0}; }
uint16_t spdk_pci_device_get_vendor_id(struct spdk_pci_device *d) { return d ? d->id.vendor_id : 0; }
uint16_t spdk_pci_device_get_device_id(struct spdk_pci_device *d) { return d ? d->id.device_id : 0; }
uint16_t spdk_pci_device_get_subvendor_id(struct spdk_pci_device *d) { return d ? d->id.subvendor_id : 0; }
uint16_t spdk_pci_device_get_subdevice_id(struct spdk_pci_device *d) { return d ? d->id.subdevice_id : 0; }
struct spdk_pci_id spdk_pci_device_get_id(struct spdk_pci_device *d) { return d ? d->id : (struct spdk_pci_id){0}; }
int spdk_pci_device_get_numa_id(struct spdk_pci_device *d) { return d ? d->numa_id : SPDK_ENV_NUMA_ID_ANY; }
const char *spdk_pci_device_get_type(const struct spdk_pci_device *d) { return d ? d->type : NULL; }

int spdk_pci_addr_compare(const struct spdk_pci_addr *a, const struct spdk_pci_addr *b) {
	if (!a || !b) return -1;
	if (a->domain != b->domain) return a->domain < b->domain ? -1 : 1;
	if (a->bus != b->bus) return a->bus < b->bus ? -1 : 1;
	if (a->dev != b->dev) return a->dev < b->dev ? -1 : 1;
	if (a->func != b->func) return a->func < b->func ? -1 : 1;
	return 0;
}
int spdk_pci_addr_parse(struct spdk_pci_addr *a, const char *s) {
	unsigned domain, bus, dev, func;
	if (!a || !s) return -EINVAL;
	int n = sscanf(s, "%x:%x:%x.%x", &domain, &bus, &dev, &func);
	if (n == 4) {
		if (domain || bus > 255 || dev > 31 || func > 7) return -EINVAL;
	} else {
		n = sscanf(s, "%x:%x.%x", &bus, &dev, &func);
		if (n != 3 || bus > 255 || dev > 31 || func > 7) return -EINVAL;
		domain = 0;
	}
	*a = (struct spdk_pci_addr){domain, (uint8_t)bus, (uint8_t)dev, (uint8_t)func};
	return 0;
}
int spdk_pci_addr_fmt(char *buf, size_t size, const struct spdk_pci_addr *a) {
	if (!buf || !size || !a || a->domain) return -EINVAL;
	int n = snprintf(buf, size, "%04x:%02x:%02x.%x", a->domain, a->bus,
			 a->dev, a->func);
	return n < 0 || (size_t)n >= size ? -ENOSPC : n;
}
int spdk_pci_device_allow(struct spdk_pci_addr *a) {
	return a && spdk_pci_addr_compare(a, &g_pci_device.public.addr) == 0 ? 0 : -ENODEV;
}

int spdk_pci_event_listen(void) { return -ENOTSUP; }
int spdk_pci_get_event(int fd, struct spdk_pci_event *event) {
	(void)fd; (void)event; return -ENOTSUP;
}
int spdk_pci_register_error_handler(spdk_pci_error_handler handler, void *ctx) {
	(void)handler; (void)ctx; return -ENOTSUP;
}
void spdk_pci_unregister_error_handler(spdk_pci_error_handler handler) {
	(void)handler;
}
