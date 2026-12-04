#ifndef OS_USER_DRIVER_COMPAT_LINUX_SHIMS_H
#define OS_USER_DRIVER_COMPAT_LINUX_SHIMS_H

#include <stdint.h>
#include "driver_compat_code_cache.h"
#include "driver_compat_elf64_loader.h"

#define DRIVER_COMPAT_LINUX_SHIM_REGISTRY_ABI_VERSION 29U
#define DRIVER_COMPAT_LINUX_SHIM_EXPORT_MAX 256U
#define DRIVER_COMPAT_LINUX_MUTEX_MAX 64U
#define DRIVER_COMPAT_LINUX_SPINLOCK_MAX 64U
#define DRIVER_COMPAT_LINUX_RWLOCK_MAX 64U
#define DRIVER_COMPAT_LINUX_SHIM_NAME_MAX \
    DRIVER_COMPAT_ELF64_SYMBOL_NAME_MAX
#define DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_MAX (1U << 16)
#define DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_GPL_ONLY 0x1U
#define DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_FLAGS_MASK \
    DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_GPL_ONLY
#define DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU UINT32_MAX

typedef enum {
    DRIVER_COMPAT_LINUX_SHIM_MEMCPY = 0x4C580001U,
    DRIVER_COMPAT_LINUX_SHIM_MEMMOVE = 0x4C580002U,
    DRIVER_COMPAT_LINUX_SHIM_MEMSET = 0x4C580003U,
    DRIVER_COMPAT_LINUX_SHIM_MEMCMP = 0x4C580004U,
    DRIVER_COMPAT_LINUX_SHIM_KMALLOC = 0x4C580005U,
    DRIVER_COMPAT_LINUX_SHIM_KFREE = 0x4C580006U,
    DRIVER_COMPAT_LINUX_SHIM_KMALLOC_ARRAY = 0x4C580007U,
    DRIVER_COMPAT_LINUX_SHIM_KFREE_SENSITIVE = 0x4C580008U,
    DRIVER_COMPAT_LINUX_SHIM_STRLEN = 0x4C580009U,
    DRIVER_COMPAT_LINUX_SHIM_STRNLEN = 0x4C58000AU,
    DRIVER_COMPAT_LINUX_SHIM_MEMCHR = 0x4C58000BU,
    DRIVER_COMPAT_LINUX_SHIM_MEMCHR_INV = 0x4C58000CU,
    DRIVER_COMPAT_LINUX_SHIM_KMEMDUP = 0x4C58000DU,
    DRIVER_COMPAT_LINUX_SHIM_KSTRDUP = 0x4C58000EU,
    DRIVER_COMPAT_LINUX_SHIM_KSTRNDUP = 0x4C58000FU,
    DRIVER_COMPAT_LINUX_SHIM_STRCMP = 0x4C580010U,
    DRIVER_COMPAT_LINUX_SHIM_STRNCMP = 0x4C580011U,
    DRIVER_COMPAT_LINUX_SHIM_STRCHR = 0x4C580012U,
    DRIVER_COMPAT_LINUX_SHIM_STRRCHR = 0x4C580013U,
    DRIVER_COMPAT_LINUX_SHIM_PRINTK = 0x4C580014U,
    DRIVER_COMPAT_LINUX_SHIM_STRSCPY = 0x4C580015U,
    DRIVER_COMPAT_LINUX_SHIM_REQUEST_IRQ = 0x4C580016U,
    DRIVER_COMPAT_LINUX_SHIM_REQUEST_THREADED_IRQ = 0x4C580017U,
    DRIVER_COMPAT_LINUX_SHIM_FREE_IRQ = 0x4C580018U,
    DRIVER_COMPAT_LINUX_SHIM_IOREMAP = 0x4C580019U,
    DRIVER_COMPAT_LINUX_SHIM_IOUNMAP = 0x4C58001AU,
    DRIVER_COMPAT_LINUX_SHIM_MUTEX_INIT = 0x4C58001BU,
    DRIVER_COMPAT_LINUX_SHIM_MUTEX_INIT_GENERIC = 0x4C58001CU,
    DRIVER_COMPAT_LINUX_SHIM_MUTEX_LOCK = 0x4C58001DU,
    DRIVER_COMPAT_LINUX_SHIM_MUTEX_LOCK_INTERRUPTIBLE = 0x4C58001EU,
    DRIVER_COMPAT_LINUX_SHIM_MUTEX_LOCK_KILLABLE = 0x4C58001FU,
    DRIVER_COMPAT_LINUX_SHIM_MUTEX_TRYLOCK = 0x4C580020U,
    DRIVER_COMPAT_LINUX_SHIM_MUTEX_UNLOCK = 0x4C580021U,
    DRIVER_COMPAT_LINUX_SHIM_MUTEX_IS_LOCKED = 0x4C580022U,
    DRIVER_COMPAT_LINUX_SHIM_MUTEX_DESTROY = 0x4C580023U,
    DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN = 0x4C580024U,
    DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN_INTERRUPTIBLE = 0x4C580025U,
    DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN_KILLABLE = 0x4C580026U,
    DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN_TRYLOCK = 0x4C580027U,
    DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_DOWN_TIMEOUT = 0x4C580028U,
    DRIVER_COMPAT_LINUX_SHIM_SEMAPHORE_UP = 0x4C580029U,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK = 0x4C58002AU,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_NESTED = 0x4C58002BU,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_NEST_LOCK = 0x4C58002CU,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_IRQSAVE = 0x4C58002DU,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_IRQSAVE_NESTED = 0x4C58002EU,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_IRQ = 0x4C58002FU,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_BH = 0x4C580030U,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_TRYLOCK = 0x4C580031U,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_TRYLOCK_BH = 0x4C580032U,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_TRYLOCK_IRQ = 0x4C580033U,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_TRYLOCK_IRQSAVE = 0x4C580034U,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK = 0x4C580035U,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK_IRQRESTORE = 0x4C580036U,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK_IRQ = 0x4C580037U,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK_BH = 0x4C580038U,
    DRIVER_COMPAT_LINUX_SHIM_SPIN_IS_LOCKED = 0x4C580039U,
    DRIVER_COMPAT_LINUX_SHIM_READ_LOCK = 0x4C58003BU,
    DRIVER_COMPAT_LINUX_SHIM_READ_TRYLOCK = 0x4C58003CU,
    DRIVER_COMPAT_LINUX_SHIM_READ_UNLOCK = 0x4C58003DU,
    DRIVER_COMPAT_LINUX_SHIM_READ_LOCK_BH = 0x4C58003EU,
    DRIVER_COMPAT_LINUX_SHIM_READ_UNLOCK_BH = 0x4C58003FU,
    DRIVER_COMPAT_LINUX_SHIM_WRITE_LOCK = 0x4C580040U,
    DRIVER_COMPAT_LINUX_SHIM_WRITE_TRYLOCK = 0x4C580041U,
    DRIVER_COMPAT_LINUX_SHIM_WRITE_UNLOCK = 0x4C580042U,
    DRIVER_COMPAT_LINUX_SHIM_WRITE_LOCK_BH = 0x4C580043U,
    DRIVER_COMPAT_LINUX_SHIM_WRITE_UNLOCK_BH = 0x4C580044U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_ALLOC_COHERENT = 0x4C580045U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_FREE_COHERENT = 0x4C580046U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_ALLOC_ATTRS = 0x4C580047U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_FREE_ATTRS = 0x4C580048U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_MAPPING_ERROR = 0x4C580049U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_SET_MASK = 0x4C58004AU,
    DRIVER_COMPAT_LINUX_SHIM_DMA_SET_COHERENT_MASK = 0x4C58004BU,
    DRIVER_COMPAT_LINUX_SHIM_DMA_SET_MASK_AND_COHERENT = 0x4C58004CU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_SET_MASTER = 0x4C58004DU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_CLEAR_MASTER = 0x4C58004EU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_IOMAP = 0x4C58004FU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_IOMAP_RANGE = 0x4C580050U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_IOUNMAP = 0x4C580051U,
    DRIVER_COMPAT_LINUX_SHIM_PCIM_IOMAP = 0x4C580052U,
    DRIVER_COMPAT_LINUX_SHIM_PCIM_IOMAP_RANGE = 0x4C580053U,
    DRIVER_COMPAT_LINUX_SHIM_PCIM_IOUNMAP = 0x4C580054U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_ENABLE_DEVICE = 0x4C580055U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_ENABLE_DEVICE_MEM = 0x4C580056U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_DISABLE_DEVICE = 0x4C580057U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_READ_CONFIG_BYTE = 0x4C580058U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_READ_CONFIG_WORD = 0x4C580059U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_READ_CONFIG_DWORD = 0x4C58005AU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_REQUEST_REGION = 0x4C58005BU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_REQUEST_REGIONS = 0x4C58005CU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_REQUEST_SELECTED_REGIONS = 0x4C58005DU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_REQUEST_REGIONS_EXCLUSIVE = 0x4C58005EU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_REQUEST_SELECTED_REGIONS_EXCLUSIVE =
        0x4C58005FU,
    DRIVER_COMPAT_LINUX_SHIM_PCI_RELEASE_REGION = 0x4C580060U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_RELEASE_REGIONS = 0x4C580061U,
    DRIVER_COMPAT_LINUX_SHIM_PCI_RELEASE_SELECTED_REGIONS = 0x4C580062U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_MAP_SINGLE_ATTRS = 0x4C580063U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_UNMAP_SINGLE_ATTRS = 0x4C580064U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_MAP_SINGLE = 0x4C580065U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_UNMAP_SINGLE = 0x4C580066U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_SYNC_SINGLE_FOR_CPU = 0x4C580067U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_SYNC_SINGLE_FOR_DEVICE = 0x4C580068U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_MAP_PAGE_ATTRS = 0x4C580069U,
    DRIVER_COMPAT_LINUX_SHIM_DMA_UNMAP_PAGE_ATTRS = 0x4C58006AU,
    DRIVER_COMPAT_LINUX_SHIM_DMA_MAP_SG_ATTRS = 0x4C58006BU,
    DRIVER_COMPAT_LINUX_SHIM_DMA_UNMAP_SG_ATTRS = 0x4C58006CU,
    DRIVER_COMPAT_LINUX_SHIM_DMA_SYNC_SG_FOR_CPU = 0x4C58006DU,
    DRIVER_COMPAT_LINUX_SHIM_DMA_SYNC_SG_FOR_DEVICE = 0x4C58006EU,
    DRIVER_COMPAT_LINUX_SHIM_SG_INIT_TABLE = 0x4C58006FU,
    DRIVER_COMPAT_LINUX_SHIM_SG_INIT_ONE = 0x4C580070U,
    DRIVER_COMPAT_LINUX_SHIM_SG_ALLOC_TABLE = 0x4C580071U,
    DRIVER_COMPAT_LINUX_SHIM_SG_FREE_TABLE = 0x4C580072U,
    DRIVER_COMPAT_LINUX_SHIM_SG_NEXT = 0x4C580073U,
    DRIVER_COMPAT_LINUX_SHIM_SG_NENTS = 0x4C580074U,
    DRIVER_COMPAT_LINUX_SHIM_SG_NENTS_FOR_LEN = 0x4C580075U,
    DRIVER_COMPAT_LINUX_SHIM_SG_LAST = 0x4C580076U,
    DRIVER_COMPAT_LINUX_SHIM_GET_FREE_PAGES = 0x4C580077U,
    DRIVER_COMPAT_LINUX_SHIM_GET_ZEROED_PAGE = 0x4C580078U,
    DRIVER_COMPAT_LINUX_SHIM_FREE_PAGES = 0x4C580079U,
    DRIVER_COMPAT_LINUX_SHIM_FREE_PAGE = 0x4C58007AU,
    DRIVER_COMPAT_LINUX_SHIM_ALLOC_PAGES = 0x4C58007BU,
    DRIVER_COMPAT_LINUX_SHIM_FREE_PAGES_STRUCT = 0x4C58007CU,
} driver_compat_linux_builtin_shim_id_t;

#define DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION 25U
#define DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE 4096ULL
#define DRIVER_COMPAT_LINUX_MMIO_HOST_BASE 0x500000000ULL
#define DRIVER_COMPAT_LINUX_MMIO_GUEST_BASE 0xFFFF800000000000ULL
#define DRIVER_COMPAT_LINUX_GUEST_DIRECT_MAP_BASE 0xFFFF888000000000ULL
#define DRIVER_COMPAT_LINUX_MMIO_MAPPING_MAX 8U
#define DRIVER_COMPAT_LINUX_MMIO_SLOT_STRIDE \
    (4096ULL * DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE)
#define DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX 32U
#define DRIVER_COMPAT_LINUX_DMA_MAX_PAGES 512U
#define DRIVER_COMPAT_LINUX_DMA_HOST_BASE 0x600000000ULL
#define DRIVER_COMPAT_LINUX_DMA_GUEST_BASE 0xFFFF700000000000ULL
#define DRIVER_COMPAT_LINUX_DMA_SLOT_STRIDE \
    ((uint64_t)DRIVER_COMPAT_LINUX_DMA_MAX_PAGES * \
     DRIVER_COMPAT_LINUX_MMIO_PAGE_SIZE)
#define DRIVER_COMPAT_LINUX_SG_TABLE_ALLOCATION_MAX 128U
#define DRIVER_COMPAT_LINUX_PAGE_ALLOCATION_MAX 128U
typedef struct {
    uint64_t guest_address;
    uint32_t locked;
    uint32_t reserved;
} driver_compat_linux_mutex_state_t;

typedef struct {
    uint64_t guest_address;
    uint64_t irq_flags;
    uint32_t locked;
    uint32_t irq_mode;
} driver_compat_linux_spinlock_state_t;

typedef struct {
    uint64_t guest_table_address;
    uint64_t guest_sglist_address;
    uint32_t entries;
    uint32_t active;
} driver_compat_linux_sg_table_allocation_t;

typedef struct {
    uint64_t guest_address;
    /* Synthetic vmemmap address backed by this driver's private guest heap. */
    uint64_t guest_page_handle;
    uint64_t size;
    uint32_t order;
    uint32_t active;
} driver_compat_linux_page_allocation_t;

typedef struct {
    uint64_t guest_address;
    uint32_t reader_count;
    uint32_t writer_locked;
} driver_compat_linux_rwlock_state_t;

typedef struct {
    uint64_t requested_physical;
    uint64_t requested_size;
    uint64_t guest_pointer;
    uint32_t mapped_pages;
    uint32_t reference_count;
    uint32_t state;
    uint32_t reserved;
} driver_compat_linux_mmio_mapping_t;

typedef struct {
    uint64_t guest_base;
    uint64_t host_base;
    uint64_t iova;
    uint64_t requested_size;
    uint64_t pages;
    uint64_t guest_buffer;
    uint64_t object_cap;
    uint32_t active;
    uint32_t cpu_mapped;
    uint32_t dma_mapped;
    uint32_t region_installed;
    uint32_t mapping_kind;
    uint32_t direction;
} driver_compat_linux_dma_allocation_t;

typedef struct {
    uint32_t abi_version;
    uint32_t irq_cap_handle;
    uint32_t linux_irq_number;
    uint32_t service_endpoint_cap_handle;
    uint32_t semaphore_count_offset;
    int32_t endpoint_cap_handle;
    uint32_t handler_offset;
    uint32_t thread_handler_offset;
    uint32_t registered;
    uint32_t callback_active;
    uint64_t dev_id;
    uint32_t mmio_cap_handle;
    uint32_t mmio_pages;
    uint64_t mmio_physical_base;
    driver_compat_linux_mmio_mapping_t mmio_mappings[
        DRIVER_COMPAT_LINUX_MMIO_MAPPING_MAX];
    uint32_t mmio_device_cap_handle;
    uint32_t mmio_reserved2;
    uint32_t pci_enable_references;
    uint32_t pci_memory_decode_enabled;
    uint64_t pci_guest_device;
    uint32_t pci_requested_bars;
    uint32_t pci_resource_reserved;
    uint64_t pci_resource_guest_device;
    uint32_t virtual_irq_enabled;
    uint32_t spinlock_reserved;
    driver_compat_linux_mutex_state_t mutexes[
        DRIVER_COMPAT_LINUX_MUTEX_MAX];
    driver_compat_linux_spinlock_state_t spinlocks[
        DRIVER_COMPAT_LINUX_SPINLOCK_MAX];
    driver_compat_linux_rwlock_state_t rwlocks[
        DRIVER_COMPAT_LINUX_RWLOCK_MAX];
    uint32_t dma_device_cap_handle;
    uint32_t dma_broker_cap_handle;
    uint32_t dma_max_address_bits;
    uint32_t dma_streaming_address_bits;
    uint32_t dma_coherent_address_bits;
    uint32_t dma_active_count;
    uint32_t dma_bus_master_requested;
    uint32_t dma_bus_master_enabled;
    uint64_t dma_guest_device;
    uint64_t guest_page_offset_base;
    uint64_t guest_vmemmap_base;
    uint32_t guest_page_size;
    uint32_t guest_struct_page_size;
    uint32_t guest_struct_page_flags_offset;
    uint32_t guest_struct_page_mapcount_offset;
    uint32_t guest_struct_page_refcount_offset;
    uint32_t guest_scatterlist_size;
    uint32_t guest_sg_dma_length_offset;
    uint32_t guest_sg_chain_enabled;
    driver_compat_linux_sg_table_allocation_t sg_table_allocations[
        DRIVER_COMPAT_LINUX_SG_TABLE_ALLOCATION_MAX];
    driver_compat_linux_dma_allocation_t dma_allocations[
        DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX];
    driver_compat_linux_page_allocation_t page_allocations[
        DRIVER_COMPAT_LINUX_PAGE_ALLOCATION_MAX];
} driver_compat_linux_runner_context_t;

typedef struct {
    const char *name;
    uint32_t name_length;
    uint32_t shim_id;
    driver_compat_x64_hostcall_handler_t handler;
} driver_compat_linux_shim_export_t;

typedef struct {
    const char *name;
    uint32_t name_length;
    uint32_t crc;
    uint32_t flags;
    const char *name_space;
    uint32_t namespace_length;
    /* Offset from the target kernel's __per_cpu_start, or NOT_PERCPU. */
    uint32_t percpu_offset;
} driver_compat_linux_kernel_symbol_crc_t;

/* One immutable import personality for one exact Linux module build profile.
 * Built-in bounded memory and guest-heap helpers are always present.
 * profile_id must be stable and unique among profiles in the running OS. */
typedef struct {
    uint32_t struct_size;
    uint32_t registry_abi_version;
    uint64_t profile_id;
    const char *vermagic;
    uint32_t vermagic_length;
    const driver_compat_linux_shim_export_t *exports;
    uint32_t export_count;
    /* Sorted by name; generated from Module.symvers and must cover every
     * version record in admitted modules, including export policy metadata. */
    const driver_compat_linux_kernel_symbol_crc_t *kernel_symbol_crcs;
    uint32_t kernel_symbol_crc_count;
    /* Exact __per_cpu_end - __per_cpu_start from the target System.map. */
    uint32_t kernel_percpu_size;
    /* Exact target x86-64 page_offset_base and vmemmap_base values. */
    uint64_t kernel_page_offset_base;
    uint64_t kernel_vmemmap_base;
    /* Exact target sizeof(struct page); zero disables page-based DMA. */
    uint32_t kernel_struct_page_size;
    /* Exact target offsets; UINT32_MAX disables alloc_pages descriptors. */
    uint32_t kernel_struct_page_flags_offset;
    uint32_t kernel_struct_page_mapcount_offset;
    uint32_t kernel_struct_page_refcount_offset;
    /* Exact x86-64 sizeof(struct scatterlist) and dma_length offset; zero
     * size disables SG initialization and DMA. Page DMA also needs the
     * struct-page stride above. */
    uint32_t kernel_scatterlist_size;
    uint32_t kernel_sg_dma_length_offset;
    uint32_t kernel_sg_chain_enabled;
} driver_compat_linux_shim_profile_t;

/* Keep one binding per driver. The profile and its export table must remain
 * immutable and alive until the guest is stopped and destroyed. */
typedef struct {
    const driver_compat_linux_shim_profile_t *profile;
    void *driver_context;
    uint64_t profile_id;
    uint32_t registry_abi_version;
} driver_compat_linux_shim_binding_t;

typedef enum {
    DRIVER_COMPAT_LINUX_MODULE_EMPTY = 0,
    DRIVER_COMPAT_LINUX_MODULE_LOADED,
    DRIVER_COMPAT_LINUX_MODULE_INITIALIZING,
    DRIVER_COMPAT_LINUX_MODULE_ACTIVE,
    DRIVER_COMPAT_LINUX_MODULE_STOPPING,
    DRIVER_COMPAT_LINUX_MODULE_CALLBACK_RUNNING,
    DRIVER_COMPAT_LINUX_MODULE_STOPPED,
    DRIVER_COMPAT_LINUX_MODULE_FAILED,
} driver_compat_linux_module_state_t;

typedef enum {
    DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR = -1,
    DRIVER_COMPAT_LINUX_MODULE_STEP_YIELDED = 0,
    DRIVER_COMPAT_LINUX_MODULE_STEP_INITIALIZED = 1,
    DRIVER_COMPAT_LINUX_MODULE_STEP_STOPPED = 2,
    DRIVER_COMPAT_LINUX_MODULE_STEP_FAILED = 3,
    DRIVER_COMPAT_LINUX_MODULE_STEP_CALLBACK_COMPLETE = 4,
} driver_compat_linux_module_step_result_t;

#define DRIVER_COMPAT_LINUX_MODULE_INIT {0}

/* Lifecycle wrapper for one loaded module. Keep one per driver; serialize all
 * operations and retain the referenced guest instance and profile. */
typedef struct {
    driver_compat_linux_shim_binding_t binding;
    driver_compat_x64_instance_t *instance;
    uint32_t init_entry;
    uint32_t exit_entry;
    int32_t init_status;
    uint32_t state;
    uint64_t callback_status;
    uint32_t callback_result_ready;
    uint32_t reserved;
} driver_compat_linux_module_t;

int driver_compat_linux_shim_binding_init(
    driver_compat_linux_shim_binding_t *binding,
    const driver_compat_linux_shim_profile_t *profile,
    void *driver_context);

/* Load only modules whose exact .modinfo vermagic matches the bound profile.
 * Unknown imports, including unresolved weak imports, fail during loading. */
int driver_compat_linux_shim_load_instance(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance, const uint8_t *file,
    uint64_t file_size, uint8_t *code_scratch, uint32_t code_capacity,
    uint8_t *data_scratch, uint32_t data_capacity,
    driver_compat_elf64_image_info_t *image_info);

/* Service the current pending hostcall only through the same profile that
 * was bound to this guest at load time. */
int driver_compat_linux_shim_dispatch_hostcall(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance);

/* Revoke the runner's remaining MMIO lease after the guest exit hook has
 * halted. A driver may omit iounmap; orderly guest teardown still revokes it. */
int driver_compat_linux_shim_cleanup_mmio(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance);

/* Disable bus mastering and memory decoding left enabled by the PCI shim after
 * the guest exit hook has halted. */
int driver_compat_linux_shim_cleanup_pci(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance);

/* Disable DMA before revoking every remaining coherent allocation at orderly
 * driver exit. Failed cleanup leaves the runner to fail closed and exit. */
int driver_compat_linux_shim_cleanup_dma(
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance);

/* Load and retain the exact verified init/exit entries for one module. The
 * module and guest must be initialized with their *_INIT macros. */
int driver_compat_linux_module_load(
    driver_compat_linux_module_t *module,
    const driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance, const uint8_t *file,
    uint64_t file_size, uint8_t *code_scratch, uint32_t code_capacity,
    uint8_t *data_scratch, uint32_t data_capacity);

int driver_compat_linux_module_start(
    driver_compat_linux_module_t *module, uint64_t fuel);

/* Run at most one verified DBT block, dispatching a pending shim call before
 * yielding. Initialization and exit hooks execute under separate fuel caps. */
driver_compat_linux_module_step_result_t driver_compat_linux_module_step(
    driver_compat_linux_module_t *module);

/* Start one serialized SysV callback inside an active guest. The entry must
 * be an instruction boundary in the driver's executable image, never a
 * synthetic hostcall thunk. Callback arguments use RDI, RSI, RDX, RCX, R8,
 * and R9; module globals and heap survive while the private stack is reset. */
int driver_compat_linux_module_invoke_callback(
    driver_compat_linux_module_t *module, uint32_t entry_offset,
    const uint64_t arguments[6], uint64_t fuel);

/* Consume the return value after STEP_CALLBACK_COMPLETE. */
int driver_compat_linux_module_take_callback_result(
    driver_compat_linux_module_t *module, uint64_t *result_out);

/* x86-64 hosts may execute translator-generated blocks from the current
 * address space. Unsupported blocks fall back to the checked interpreter. */
driver_compat_linux_module_step_result_t
driver_compat_linux_module_step_native(
    driver_compat_linux_module_t *module,
    driver_compat_code_cache_t *cache, uint8_t *generated_buffer,
    uint32_t buffer_capacity, uint64_t broker_cap,
    uint64_t staging_address, uint64_t code_address);

int driver_compat_linux_module_stop(
    driver_compat_linux_module_t *module, uint64_t fuel);

/* Destroy only a module that is not active or running a lifecycle hook. */
int driver_compat_linux_module_destroy(
    driver_compat_linux_module_t *module);

/* Forcefully erase any module state after the manager has removed it from the
 * scheduler and serialized against step/hostcall execution. */
int driver_compat_linux_module_abort(
    driver_compat_linux_module_t *module);

#endif
