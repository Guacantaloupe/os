#ifndef OS_USER_DRIVER_COMPAT_WINDOWS_SHIMS_H
#define OS_USER_DRIVER_COMPAT_WINDOWS_SHIMS_H

#include <stdint.h>

#include "driver_compat_windows_pe.h"
#include "../include/abi/irq.h"

#define DRIVER_COMPAT_WINDOWS_SHIM_ABI_VERSION 32U
#define DRIVER_COMPAT_WINDOWS_MAJOR_CREATE 0U
#define DRIVER_COMPAT_WINDOWS_MAJOR_CLOSE 2U
#define DRIVER_COMPAT_WINDOWS_MAJOR_READ 3U
#define DRIVER_COMPAT_WINDOWS_MAJOR_WRITE 4U
#define DRIVER_COMPAT_WINDOWS_MAJOR_QUERY_INFORMATION 5U
#define DRIVER_COMPAT_WINDOWS_MAJOR_DEVICE_CONTROL 14U
#define DRIVER_COMPAT_WINDOWS_MAJOR_POWER 22U
#define DRIVER_COMPAT_WINDOWS_MAJOR_CLEANUP 18U
#define DRIVER_COMPAT_WINDOWS_MAJOR_PNP 27U
#define DRIVER_COMPAT_WINDOWS_POWER_MINOR_QUERY 3U
#define DRIVER_COMPAT_WINDOWS_PNP_MINOR_START_DEVICE 0U
#define DRIVER_COMPAT_WINDOWS_PNP_MINOR_REMOVE_DEVICE 2U
#define DRIVER_COMPAT_WINDOWS_DO_DEVICE_INITIALIZING 0x00000080U
#define DRIVER_COMPAT_WINDOWS_PROFILE_MINIMAL_RTL 0x4F535F4E545F3031ULL
#define DRIVER_COMPAT_WINDOWS_PROFILE_NT_POOL_V1 0x4F535F4E545F3032ULL
#define DRIVER_COMPAT_WINDOWS_PROFILE_NT_BASE_V1 0x4F535F4E545F3033ULL
#define DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2 \
    0x4F535F4E545F3131ULL
#define DRIVER_COMPAT_WINDOWS_NT_IO_DEVICE_MAJOR 10U
#define DRIVER_COMPAT_WINDOWS_NT_IO_DEVICE_MINOR 0U
#define DRIVER_COMPAT_WINDOWS_NT_IO_DEVICE_BUILD 26100U
#define DRIVER_COMPAT_WINDOWS_NT_IO_DEVICE_REVISION 9974U
#define DRIVER_COMPAT_WINDOWS_SHIM_EXPORT_MAX 256U
#define DRIVER_COMPAT_WINDOWS_SHIM_MODULE_MAX 8U
#define DRIVER_COMPAT_WINDOWS_MMIO_MAPPING_MAX 8U
#define DRIVER_COMPAT_WINDOWS_SPINLOCK_DEPTH_MAX 32U
#define DRIVER_COMPAT_WINDOWS_IRQL_DEPTH_MAX 32U
#define DRIVER_COMPAT_WINDOWS_DPC_MAX 32U
#define DRIVER_COMPAT_WINDOWS_WORK_ITEM_MAX 32U
#define DRIVER_COMPAT_WINDOWS_STORPORT_TIMER_MAX 64U
#define DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL 2U
#define DRIVER_COMPAT_WINDOWS_HIGH_LEVEL 15U
#define DRIVER_COMPAT_WINDOWS_MMIO_PAGE_SIZE 4096ULL
#define DRIVER_COMPAT_WINDOWS_MMIO_HOST_BASE 0x500000000ULL
#define DRIVER_COMPAT_WINDOWS_MMIO_GUEST_BASE 0xFFFF800000000000ULL
#define DRIVER_COMPAT_WINDOWS_MMIO_SLOT_STRIDE (4096ULL * 4096ULL)
#define DRIVER_COMPAT_WINDOWS_DMA_MAX_PAGES 512U
#define DRIVER_COMPAT_WINDOWS_STORPORT_REQUEST_MAX_BYTES (1U * 1024U * 1024U)
#define DRIVER_COMPAT_WINDOWS_STORPORT_POOL_MAX 64U
#define DRIVER_COMPAT_WINDOWS_STORPORT_SRB_TYPE_SCSI 0x1U
#define DRIVER_COMPAT_WINDOWS_STORPORT_SRB_TYPE_STORAGE 0x2U
#define DRIVER_COMPAT_WINDOWS_STORPORT_ADDRESS_TYPE_BTL8 0x1U
#define DRIVER_COMPAT_WINDOWS_DMA_HOST_BASE 0x600000000ULL
#define DRIVER_COMPAT_WINDOWS_DMA_GUEST_BASE 0xFFFF700000000000ULL
#define DRIVER_COMPAT_WINDOWS_SRB_EXTENSION_DMA_HOST_BASE 0x710000000ULL
#define DRIVER_COMPAT_WINDOWS_SRB_EXTENSION_DMA_GUEST_BASE \
    0xFFFF690000000000ULL
#define DRIVER_COMPAT_WINDOWS_SRB_EXTENSION_DMA_OFFSET 0xE0ULL
#define DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION 32U
#define DRIVER_COMPAT_WINDOWS_NAMESPACE_LINK_MAX 16U
#define DRIVER_COMPAT_WINDOWS_NAMESPACE_DEVICE_MAX 32U
#define DRIVER_COMPAT_WINDOWS_NAMESPACE_NAME_UNITS_MAX 128U
#define DRIVER_COMPAT_WINDOWS_STORPORT_MSI_MAX 8U
#define DRIVER_COMPAT_WINDOWS_STORPORT_MESSAGE_IRQL 5U
#define DRIVER_COMPAT_WINDOWS_STORPORT_DMA_ARENA_BASE \
    (DRIVER_COMPAT_WINDOWS_DMA_GUEST_BASE + 0x200000ULL)
#define DRIVER_COMPAT_WINDOWS_STORPORT_DMA_ARENA_HOST \
    (DRIVER_COMPAT_WINDOWS_DMA_HOST_BASE + 0x200000ULL)
#define DRIVER_COMPAT_WINDOWS_STORPORT_DMA_BLOCK_MAX 64U
#define DRIVER_COMPAT_WINDOWS_IRP_ALLOCATION_MAX 16U
#define DRIVER_COMPAT_WINDOWS_SHIM_CALL_CONTEXT_MAGIC \
    0x4F5357494E43414CULL

typedef enum {
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_INIT_UNICODE_STRING = 0x57494E01U,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_INIT_UNICODE_STRING_EX = 0x57494E02U,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_COPY_UNICODE_STRING = 0x57494E03U,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_APPEND_UNICODE_STRING = 0x57494E04U,
    DRIVER_COMPAT_WINDOWS_SHIM_EX_ALLOCATE_POOL2 = 0x57494E05U,
    DRIVER_COMPAT_WINDOWS_SHIM_EX_ALLOCATE_POOL_WITH_TAG = 0x57494E06U,
    DRIVER_COMPAT_WINDOWS_SHIM_EX_FREE_POOL_WITH_TAG = 0x57494E07U,
    DRIVER_COMPAT_WINDOWS_SHIM_EX_FREE_POOL = 0x57494E08U,
    DRIVER_COMPAT_WINDOWS_SHIM_EX_ALLOCATE_POOL = 0x57494E09U,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_COMPARE_MEMORY = 0x57494E0AU,
    DRIVER_COMPAT_WINDOWS_SHIM_IO_CREATE_DEVICE = 0x57494E0BU,
    DRIVER_COMPAT_WINDOWS_SHIM_IO_DELETE_DEVICE = 0x57494E0CU,
    DRIVER_COMPAT_WINDOWS_SHIM_IOF_COMPLETE_REQUEST = 0x57494E0DU,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_COPY_MEMORY = 0x57494E0EU,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_MOVE_MEMORY = 0x57494E0FU,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_FILL_MEMORY = 0x57494E10U,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_ZERO_MEMORY = 0x57494E11U,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_GET_VERSION = 0x57494E12U,
    DRIVER_COMPAT_WINDOWS_SHIM_MM_MAP_IO_SPACE = 0x57494E13U,
    DRIVER_COMPAT_WINDOWS_SHIM_MM_UNMAP_IO_SPACE = 0x57494E14U,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_INITIALIZE_SPIN_LOCK = 0x57494E15U,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_ACQUIRE_SPIN_LOCK = 0x57494E16U,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_RELEASE_SPIN_LOCK = 0x57494E17U,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_ACQUIRE_SPIN_LOCK_AT_DPC_LEVEL =
        0x57494E18U,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_RELEASE_SPIN_LOCK_FROM_DPC_LEVEL =
        0x57494E19U,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_ACQUIRE_SPIN_LOCK_RAISE_TO_DPC =
        0x57494E1AU,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_TRY_TO_ACQUIRE_SPIN_LOCK_AT_DPC_LEVEL =
        0x57494E1BU,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_RAISE_IRQL = 0x57494E1CU,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_LOWER_IRQL = 0x57494E1DU,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_RAISE_IRQL_TO_DPC_LEVEL = 0x57494E1EU,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_GET_CURRENT_IRQL = 0x57494E1FU,
    DRIVER_COMPAT_WINDOWS_SHIM_IO_ATTACH_DEVICE_TO_DEVICE_STACK =
        0x57494E20U,
    DRIVER_COMPAT_WINDOWS_SHIM_IO_DETACH_DEVICE = 0x57494E21U,
    DRIVER_COMPAT_WINDOWS_SHIM_IO_CALL_DRIVER = 0x57494E22U,
    DRIVER_COMPAT_WINDOWS_SHIM_IOF_CALL_DRIVER = 0x57494E23U,
    DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_GET_BUS_DATA = 0x57494E24U,
    DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_GET_DEVICE_BASE = 0x57494E25U,
    DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_FREE_DEVICE_BASE = 0x57494E26U,
    DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_STALL_EXECUTION = 0x57494E27U,
    DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_INITIALIZE = 0x57494E28U,
    DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_GET_UNCACHED_EXTENSION =
        0x57494E29U,
    DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_GET_PHYSICAL_ADDRESS =
        0x57494E2AU,
    DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_ALLOCATE_REGISTRY_BUFFER =
        0x57494E2BU,
    DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_FREE_REGISTRY_BUFFER =
        0x57494E2CU,
    DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_REGISTRY_READ = 0x57494E2DU,
    DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_EXTENDED_FUNCTION = 0x57494E2EU,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_RECORD_FEATURE_USAGE = 0x57494E2FU,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_UNREGISTER_FEATURE_CONFIG_NOTIFICATION =
        0x57494E30U,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_UNREGISTER_FEATURE_USAGE_PROVIDER =
        0x57494E31U,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_QUERY_FEATURE_CONFIG_CHANGE_STAMP =
        0x57494E32U,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_ARM_FEATURE_USAGE_FLUSH = 0x57494E33U,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_QUERY_FEATURE_CONFIGURATION =
        0x57494E34U,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_REGISTER_FEATURE_CONFIG_NOTIFICATION =
        0x57494E35U,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_REGISTER_FEATURE_USAGE_PROVIDER =
        0x57494E36U,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_NOTIFY_FEATURE_USAGE = 0x57494E37U,
    DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_NOTIFICATION = 0x57494E38U,
    DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_QUERY_SYSTEM_TIME = 0x57494E39U,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_QUERY_SYSTEM_TIME = 0x57494E3AU,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_QUERY_TICK_COUNT = 0x57494E3BU,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_QUERY_TIME_INCREMENT = 0x57494E3CU,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_QUERY_INTERRUPT_TIME = 0x57494E3DU,
    DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_DEVICE_BUSY = 0x57494E3EU,
    DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_SET_DEVICE_QUEUE_DEPTH = 0x57494E3FU,
    DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_GET_SCATTER_GATHER_LIST =
        0x57494E40U,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_INITIALIZE_DPC = 0x57494E41U,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_INSERT_QUEUE_DPC = 0x57494E42U,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_REMOVE_QUEUE_DPC = 0x57494E43U,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_INITIALIZE_EVENT = 0x57494E44U,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_SET_EVENT = 0x57494E45U,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_CLEAR_EVENT = 0x57494E46U,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_WAIT_FOR_SINGLE_OBJECT = 0x57494E47U,
    DRIVER_COMPAT_WINDOWS_SHIM_IO_INITIALIZE_REMOVE_LOCK_EX = 0x57494E48U,
    DRIVER_COMPAT_WINDOWS_SHIM_IO_ACQUIRE_REMOVE_LOCK_EX = 0x57494E49U,
    DRIVER_COMPAT_WINDOWS_SHIM_IO_RELEASE_REMOVE_LOCK_EX = 0x57494E4AU,
    DRIVER_COMPAT_WINDOWS_SHIM_IO_RELEASE_REMOVE_LOCK_AND_WAIT_EX =
        0x57494E4BU,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_INITIALIZE_MUTEX = 0x57494E4CU,
    DRIVER_COMPAT_WINDOWS_SHIM_IO_GET_ATTACHED_DEVICE_REFERENCE =
        0x57494E4DU,
    DRIVER_COMPAT_WINDOWS_SHIM_IO_ALLOCATE_IRP = 0x57494E4EU,
    DRIVER_COMPAT_WINDOWS_SHIM_IO_FREE_IRP = 0x57494E4FU,
    DRIVER_COMPAT_WINDOWS_SHIM_OBF_DEREFERENCE_OBJECT = 0x57494E50U,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_RELEASE_MUTEX = 0x57494E51U,
    DRIVER_COMPAT_WINDOWS_SHIM_PO_START_NEXT_POWER_IRP = 0x57494E52U,
    DRIVER_COMPAT_WINDOWS_SHIM_PO_CALL_DRIVER = 0x57494E53U,
    DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_PAUSE = 0x57494E54U,
    DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_RESUME = 0x57494E55U,
    DRIVER_COMPAT_WINDOWS_SHIM_MM_PAGE_ENTIRE_DRIVER = 0x57494E56U,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_LENGTH_SID = 0x57494E57U,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_CREATE_SECURITY_DESCRIPTOR =
        0x57494E58U,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_SET_OWNER_SECURITY_DESCRIPTOR =
        0x57494E59U,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_SET_GROUP_SECURITY_DESCRIPTOR =
        0x57494E5AU,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_SET_DACL_SECURITY_DESCRIPTOR =
        0x57494E5BU,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_SET_SACL_SECURITY_DESCRIPTOR =
        0x57494E5CU,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_CREATE_ACL = 0x57494E5DU,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_ADD_ACCESS_ALLOWED_ACE = 0x57494E5EU,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_ADD_MANDATORY_ACE = 0x57494E5FU,
    DRIVER_COMPAT_WINDOWS_SHIM_OB_SET_SECURITY_OBJECT_BY_POINTER =
        0x57494E60U,
    DRIVER_COMPAT_WINDOWS_SHIM_IO_FORWARD_IRP_SYNCHRONOUS = 0x57494E61U,
    DRIVER_COMPAT_WINDOWS_SHIM_IO_CREATE_SYMBOLIC_LINK = 0x57494E62U,
    DRIVER_COMPAT_WINDOWS_SHIM_IO_DELETE_SYMBOLIC_LINK = 0x57494E63U,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_BUG_CHECK_EX = 0x57494E64U,
    DRIVER_COMPAT_WINDOWS_SHIM_C_SPECIFIC_HANDLER = 0x57494E65U,
    DRIVER_COMPAT_WINDOWS_SHIM_ZW_OPEN_KEY = 0x57494E66U,
    DRIVER_COMPAT_WINDOWS_SHIM_ZW_QUERY_VALUE_KEY = 0x57494E67U,
    DRIVER_COMPAT_WINDOWS_SHIM_ZW_CLOSE = 0x57494E68U,
    DRIVER_COMPAT_WINDOWS_SHIM_ETW_REGISTER = 0x57494E69U,
    DRIVER_COMPAT_WINDOWS_SHIM_ETW_UNREGISTER = 0x57494E6AU,
    DRIVER_COMPAT_WINDOWS_SHIM_ETW_WRITE_TRANSFER = 0x57494E6BU,
    DRIVER_COMPAT_WINDOWS_SHIM_ETW_SET_INFORMATION = 0x57494E6CU,
    DRIVER_COMPAT_WINDOWS_SHIM_MM_GET_SYSTEM_ROUTINE_ADDRESS =
        0x57494E6DU,
    DRIVER_COMPAT_WINDOWS_SHIM_DBG_PRINT_EX = 0x57494E6EU,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_ENTER_CRITICAL_REGION = 0x57494E6FU,
    DRIVER_COMPAT_WINDOWS_SHIM_KE_LEAVE_CRITICAL_REGION = 0x57494E70U,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_FREE_UNICODE_STRING = 0x57494E71U,
    DRIVER_COMPAT_WINDOWS_SHIM_RTL_INIT_ANSI_STRING = 0x57494E72U,
    DRIVER_COMPAT_WINDOWS_SHIM_VSNWPRINTF = 0x57494E73U,
    DRIVER_COMPAT_WINDOWS_SHIM_IO_ALLOCATE_WORK_ITEM = 0x57494E74U,
    DRIVER_COMPAT_WINDOWS_SHIM_IO_FREE_WORK_ITEM = 0x57494E75U,
    DRIVER_COMPAT_WINDOWS_SHIM_IO_QUEUE_WORK_ITEM = 0x57494E76U,
    DRIVER_COMPAT_WINDOWS_SHIM_IO_SIZEOF_WORK_ITEM = 0x57494E77U,
    DRIVER_COMPAT_WINDOWS_SHIM_IO_INITIALIZE_WORK_ITEM = 0x57494E78U,
    DRIVER_COMPAT_WINDOWS_SHIM_IO_UNINITIALIZE_WORK_ITEM = 0x57494E79U,
    DRIVER_COMPAT_WINDOWS_SHIM_IO_QUEUE_WORK_ITEM_EX = 0x57494E7AU,
    DRIVER_COMPAT_WINDOWS_SHIM_EX_QUEUE_WORK_ITEM = 0x57494E7BU,
    DRIVER_COMPAT_WINDOWS_SHIM_IO_ALLOCATE_MDL = 0x57494E7CU,
    DRIVER_COMPAT_WINDOWS_SHIM_IO_FREE_MDL = 0x57494E7DU,
    DRIVER_COMPAT_WINDOWS_SHIM_MM_BUILD_MDL_FOR_NONPAGED_POOL = 0x57494E7EU,
    DRIVER_COMPAT_WINDOWS_SHIM_MM_MAP_LOCKED_PAGES_SPECIFY_CACHE = 0x57494E7FU,
    DRIVER_COMPAT_WINDOWS_SHIM_MM_UNMAP_LOCKED_PAGES = 0x57494E80U,
} driver_compat_windows_builtin_shim_id_t;

typedef int (*driver_compat_windows_shim_handler_t)(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context);

typedef struct {
    const char *name;
    uint32_t name_length;
    uint32_t shim_id;
    driver_compat_windows_shim_handler_t handler;
} driver_compat_windows_shim_export_t;

/* Additional import modules are trusted runner code, never package data. */
typedef struct {
    const char *name;
    uint32_t name_length;
    const driver_compat_windows_shim_export_t *exports;
    uint32_t export_count;
} driver_compat_windows_shim_module_profile_t;

/* Profiles and handlers are compiled into the trusted runner. Package data
 * may select a registered profile, but cannot provide host code or exports. */
typedef struct {
    uint32_t struct_size;
    uint32_t abi_version;
    uint64_t profile_id;
    const driver_compat_windows_shim_export_t *exports;
    uint32_t export_count;
    uint32_t nt_major_version;
    uint32_t nt_minor_version;
    uint32_t nt_build_number;
    uint32_t nt_update_revision;
    const driver_compat_windows_shim_module_profile_t *modules;
    uint32_t module_count;
} driver_compat_windows_shim_profile_t;

#define DRIVER_COMPAT_WINDOWS_IO_CONTEXT_MAGIC 0x4F534E5449525031ULL

typedef struct {
    uint64_t magic;
    uint64_t irp_address;
    uint64_t device_object;
    uint64_t system_buffer;
    uint64_t information_limit;
    uint32_t major_function;
    uint32_t minor_function;
    uint32_t active;
    uint32_t completed;
    uint32_t completion_unsupported;
    int32_t io_status;
    uint64_t information;
    uint64_t raw_resource_list;
    uint64_t translated_resource_list;
    uint32_t lower_call_count;
    uint32_t reserved;
} driver_compat_windows_io_context_t;

typedef struct {
    uint64_t requested_physical;
    uint64_t requested_size;
    uint64_t guest_pointer;
    uint32_t mapped_pages;
    uint32_t reference_count;
    uint32_t active;
    uint32_t reserved;
} driver_compat_windows_mmio_mapping_t;

typedef struct {
    uint64_t guest_lock_address;
    uint8_t old_irql;
    uint8_t acquire_kind;
    uint8_t storport_lock_kind;
    uint8_t reserved;
    uint32_t storport_lock_context;
} driver_compat_windows_spinlock_frame_t;

/* Trusted copy of the supported x64 HW_INITIALIZATION_DATA prefix. Callback
 * entries are invoked only through the module's verified DBT state machine. */
typedef struct {
    uint32_t initialization_data_size;
    uint64_t hw_initialize;
    uint64_t hw_start_io;
    uint64_t hw_interrupt;
    uint64_t hw_find_adapter;
    uint64_t hw_reset_bus;
    uint64_t hw_dma_started;
    uint64_t hw_adapter_state;
    uint64_t hw_adapter_control;
    uint64_t hw_build_io;
    uint64_t hw_free_adapter_resources;
    uint64_t hw_process_service_request;
    uint64_t hw_complete_service_irp;
    uint64_t hw_initialize_tracing;
    uint64_t hw_cleanup_tracing;
    uint64_t hw_tracing_enabled;
    uint64_t hw_unit_control;
    uint64_t miniport_context;
    uint32_t device_extension_size;
    uint32_t specific_lu_extension_size;
    uint32_t srb_extension_size;
    uint32_t number_of_access_ranges;
    uint32_t adapter_interface_type;
    uint32_t registered;
    uint32_t port_version_flags;
    uint32_t feature_support;
    uint32_t srb_type_flags;
    uint32_t address_type_flags;
    uint32_t reserved1;
    uint8_t map_buffers;
    uint8_t need_physical_addresses;
    uint8_t tagged_queuing;
    uint8_t auto_request_sense;
    uint8_t multiple_request_per_lu;
    uint8_t receive_event;
    uint8_t reserved_flags[2];
} driver_compat_windows_storport_registration_t;

/* One Storport uncached common buffer, backed by a MemoryObject shared only
 * with this runner and mapped into this device's IOMMU domain. */
typedef struct {
    uint64_t guest_base;
    uint64_t host_base;
    uint64_t iova;
    uint64_t requested_size;
    uint64_t pages;
    uint64_t object_cap;
    uint32_t active;
    uint32_t cpu_mapped;
    uint32_t dma_mapped;
    uint32_t region_installed;
} driver_compat_windows_dma_allocation_t;

typedef struct {
    uint64_t offset;
    uint64_t size;
    uint32_t cache_type;
    uint32_t active;
} driver_compat_windows_storport_dma_block_t;

/* Guest KDPC storage is opaque. Trusted runner metadata owns callback identity,
 * queue state, and arguments; the device or guest cannot rewrite this state. */
typedef struct {
    uint64_t guest_address;
    uint64_t deferred_routine;
    uint64_t deferred_context;
    uint64_t system_argument1;
    uint64_t system_argument2;
    uint64_t queue_order;
    uint32_t initialized;
    uint32_t pending;
    uint32_t running;
    uint32_t kind; /* 0=Ke DPC, 1=Storport DPC (distinct shim/lock ABI). */
} driver_compat_windows_dpc_entry_t;

/* Storport timer handles are guest opaque objects; callback scheduling is
 * recorded by the trusted shim, never in guest writable timer state. */
typedef struct {
    uint64_t guest_handle;
    uint64_t callback;
    uint64_t callback_context;
    uint64_t deadline_ticks;
    uint64_t interval_us;
    uint32_t initialized;
    uint32_t pending;
    uint32_t running;
    uint32_t reserved;
} driver_compat_windows_storport_timer_t;

#define DRIVER_COMPAT_WINDOWS_STORPORT_NOTIFICATION_TRACE_MAX 32U
#define DRIVER_COMPAT_WINDOWS_STORPORT_FAULT_TEXT_MAX 64U
#define DRIVER_COMPAT_WINDOWS_STORPORT_FAULT_DATA_MAX 32U
#define DRIVER_COMPAT_WINDOWS_STORPORT_QUERY_TRACE_MAX 16U
typedef struct {
    uint32_t function_code;
    uint32_t status;
    uint64_t argument1;
    uint64_t argument2;
    uint64_t value; /* For performance queries, version and flags. */
} driver_compat_windows_storport_query_trace_t;
typedef struct {
    uint32_t count;
    uint16_t fault_code;
    uint16_t description_length;
    uint16_t additional_length;
    uint16_t critical_length;
    uint16_t description[DRIVER_COMPAT_WINDOWS_STORPORT_FAULT_TEXT_MAX];
    uint8_t additional[DRIVER_COMPAT_WINDOWS_STORPORT_FAULT_DATA_MAX];
    uint8_t critical[DRIVER_COMPAT_WINDOWS_STORPORT_FAULT_DATA_MAX];
} driver_compat_windows_storport_fault_record_t;
typedef struct {
    uint64_t guest_rip;
    uint64_t device_extension;
    uint64_t argument1;
    uint64_t argument2;
    uint64_t argument3;
    uint64_t argument4;
    uint32_t notification_type;
    int32_t handler_result;
} driver_compat_windows_storport_notification_trace_t;

/* Trusted per-runner BAR lease metadata; it never resides in guest memory. */
/* Bounded runner-scoped device name and symbolic-link tables stored directly
 * inside driver_context (no host heap pointers) so clear/copy and context
 * validity checks cover them. Names stored here are folded ASCII UTF-16 units. */
typedef struct {
    uint8_t active; /* 0 or 1 */
    uint8_t reserved8[3];
    uint32_t name_units; /* 1..NAMESPACE_NAME_UNITS_MAX */
    uint64_t device_object; /* guest DEVICE_OBJECT offset */
    uint64_t driver_object; /* owning guest DRIVER_OBJECT offset */
    uint16_t name[DRIVER_COMPAT_WINDOWS_NAMESPACE_NAME_UNITS_MAX];
    uint32_t reserved32;
} driver_compat_windows_device_name_entry_t;

typedef struct {
    uint8_t active; /* 0 or 1 */
    uint8_t reserved8[3];
    uint32_t link_name_units;
    uint32_t target_name_units;
    uint64_t target_device_object; /* guest DEVICE_OBJECT offset */
    uint16_t link_name[DRIVER_COMPAT_WINDOWS_NAMESPACE_NAME_UNITS_MAX];
    uint16_t target_device_name[DRIVER_COMPAT_WINDOWS_NAMESPACE_NAME_UNITS_MAX];
    uint32_t reserved32;
} driver_compat_windows_symbolic_link_entry_t;

#define DRIVER_COMPAT_WINDOWS_KEY_HANDLE_MAX 8U
#define DRIVER_COMPAT_WINDOWS_KEY_NAME_UNITS_MAX 128U

typedef struct {
    uint8_t active; /* 0 or 1 */
    uint8_t reserved8[3];
    uint32_t handle; /* non-zero small token (slot_index + 1) * 4 */
    uint32_t key_index; /* index into the built-in read-only sandbox key table */
    uint32_t reserved32;
} driver_compat_windows_registry_key_handle_t;

#define DRIVER_COMPAT_WINDOWS_ETW_REG_MAX 4U

typedef struct {
    uint8_t active; /* 0 or 1 */
    uint8_t reserved8[3];
    uint32_t reserved32;
    uint64_t reg_handle; /* token 0x45540000 + slot index */
    uint64_t enable_callback; /* 0 or verified guest entry RVA */
    uint64_t callback_context; /* opaque value, never dereferenced by model */
    uint8_t provider_guid[16];
} driver_compat_windows_etw_registration_t;

#define DRIVER_COMPAT_WINDOWS_DBG_TRACE_SLOTS 4U
#define DRIVER_COMPAT_WINDOWS_DBG_TRACE_TEXT 80U

typedef struct {
    uint8_t active; /* 0 or 1 */
    uint8_t reserved8[3];
    uint32_t length_chars; /* 0..79, text[length_chars] == 0 */
    uint32_t component_id;
    uint32_t level;
    char text[DRIVER_COMPAT_WINDOWS_DBG_TRACE_TEXT];
} driver_compat_windows_dbg_trace_entry_t;

typedef struct {
    uint64_t handle;          /* guest pool block base offset */
    uint64_t device_object;   /* IoObject/DeviceObject for Io kinds; 0 for Ex WQI */
    uint64_t callback;        /* queued WorkerRoutine entry (0 if not queued) */
    uint64_t context_arg;     /* queued Context argument (0 if not queued) */
    uint64_t queue_order;     /* nonzero monotonic order iff queued == 1 */
    uint32_t queued;          /* 0 or 1 */
    uint32_t running;         /* 0 or 1 */
    uint32_t freed_pending;   /* self-freed/uninit while running; removed at complete */
    uint32_t kind;            /* origin:0=IoAlloc,1=IoInit,2=ExWQI; |0x100 = Io Ex routine */
} driver_compat_windows_work_item_entry_t;

typedef struct {
    uint32_t abi_version;
    uint32_t device_cap_handle;
    uint32_t mmio_cap_handle;
    uint32_t bar_index;
    uint32_t bar_offset_pages;
    uint32_t mmio_pages;
    uint32_t active_mapping_count;
    /* 0=not started, 1=started, 2=start transition, 3=remove transition,
     * 4=removed. Values 2-4 are trusted runner/module states. */
    uint32_t pnp_started;
    uint8_t current_irql;
    uint8_t spinlock_depth;
    uint8_t irql_depth;
    uint8_t reserved_state;
    uint32_t reserved;
    uint64_t physical_base;
    uint64_t driver_object;
    uint64_t bus_driver_object;
    uint64_t physical_device_object;
    uint64_t lower_device_object;
    uint64_t attached_device_object;
    driver_compat_windows_storport_registration_t storport;
    /* Trusted diagnostic for a rejected StorPortInitialize registration:
     * 1=size, 2=interface/reserved, 3=boolean, 4=ID strings,
     * 6=registration policy. */
    uint32_t storport_registration_error;
    driver_compat_windows_mmio_mapping_t
        mappings[DRIVER_COMPAT_WINDOWS_MMIO_MAPPING_MAX];
    driver_compat_windows_spinlock_frame_t
        spinlock_stack[DRIVER_COMPAT_WINDOWS_SPINLOCK_DEPTH_MAX];
    uint8_t irql_stack[DRIVER_COMPAT_WINDOWS_IRQL_DEPTH_MAX];
    uint32_t dma_broker_cap_handle;
    uint32_t dma_page_quota;
    uint32_t dma_address_bits;
    uint32_t dma_active_pages;
    uint32_t storport_find_adapter_active;
    uint32_t reserved_dma;
    /* Trusted guest address retained only after SP_RETURN_FOUND, so later
     * Storport callbacks can be bound to the same per-adapter extension. */
    uint64_t storport_adapter_extension;
    /* References granted by IoGetAttachedDeviceReference for this synthetic
     * FDO. Dereferences may consume only this trusted acquisition count. */
    uint32_t attached_device_reference_count;
    uint32_t attached_device_reference_reserved;
    uint64_t storport_find_adapter_device_extension;
    uint64_t storport_find_adapter_config_information;
    uint64_t storport_passive_initialize_callback;
    uint32_t storport_passive_initialize_enabled;
    uint32_t storport_initialize_active;
    uint32_t storport_passive_initialize_active;
    uint32_t storport_reserved_initialize;
    uint64_t storport_clock_ticks;
    /* Storport request admission is paused until Resume or deadline. A zero
     * deadline denotes the documented caller-managed (no timeout) interval. */
    uint32_t storport_pause_active;
    uint32_t storport_pause_reserved;
    uint64_t storport_pause_deadline_ticks;
    /* One serialized SRB is published only while the trusted runner invokes
     * HwStartIo. RequestComplete must name this exact guest SRB. */
    uint64_t storport_active_srb;
    uint32_t storport_request_active;
    uint32_t storport_request_completed;
    /* Request-scoped guest DMA aperture and its IOVA, published by the
     * trusted runner only for the active SRB. The SG list lives until reply. */
    uint64_t storport_request_data_guest;
    uint64_t storport_request_data_iova;
    uint64_t storport_request_sg_list;
    uint32_t storport_request_data_length;
    /* One active SRB extension is separately DMA-backed. Only this exact
     * range may be returned by StorPortGetPhysicalAddress for the SRB. */
    uint64_t storport_request_extension_guest;
    uint64_t storport_request_extension_iova;
    uint32_t storport_request_extension_size;
    uint32_t storport_request_extension_reserved;
    uint32_t storport_notification_trace_count;
    uint32_t storport_notification_trace_reserved;
    driver_compat_windows_storport_notification_trace_t
        storport_notification_trace[
            DRIVER_COMPAT_WINDOWS_STORPORT_NOTIFICATION_TRACE_MAX];
    driver_compat_windows_storport_fault_record_t storport_fault;
    /* Miniport-declared control features. Unimplemented controls are never
     * dispatched solely because their bit is present here. */
    uint64_t storport_feature_mask;
    uint32_t storport_feature_count;
    uint32_t storport_feature_reserved;
    uint32_t storport_query_trace_count;
    uint32_t storport_query_trace_next;
    driver_compat_windows_storport_query_trace_t storport_query_trace[
        DRIVER_COMPAT_WINDOWS_STORPORT_QUERY_TRACE_MAX];
    /* Per-SRB diagnostic bits: bit 0 = GetPhysicalAddress was called,
     * bit 1 = the request-scoped data aperture was returned successfully. */
    uint32_t storport_request_physical_address_used;
    uint64_t storport_registry_buffer;
    uint32_t storport_registry_buffer_size;
    uint32_t reserved_registry;
    uint32_t storport_pool_allocation_count;
    uint32_t reserved_pool;
    uint64_t storport_pool_allocations[
        DRIVER_COMPAT_WINDOWS_STORPORT_POOL_MAX];
    driver_compat_windows_dma_allocation_t uncached_extension;
    driver_compat_windows_dma_allocation_t storport_dma_arena;
    driver_compat_windows_storport_dma_block_t storport_dma_blocks[
        DRIVER_COMPAT_WINDOWS_STORPORT_DMA_BLOCK_MAX];
    uint32_t dpc_count;
    uint32_t dpc_reserved;
    uint64_t dpc_queue_order;
    driver_compat_windows_dpc_entry_t
        dpcs[DRIVER_COMPAT_WINDOWS_DPC_MAX];
    uint32_t storport_timer_count;
    uint32_t storport_timer_reserved;
    driver_compat_windows_storport_timer_t
        storport_timers[DRIVER_COMPAT_WINDOWS_STORPORT_TIMER_MAX];
    /* Only IoAllocateIrp-created packets are released through IoFreeIrp.
     * Guest pointers are never accepted unless present in this table. */
    uint64_t irp_allocations[DRIVER_COMPAT_WINDOWS_IRP_ALLOCATION_MAX];
    /* Single-guest-thread KMUTEX subset used by the pinned WMIACPI path. */
    uint64_t ke_mutex_address;
    uint64_t ke_mutex_owner_token;
    uint32_t ke_mutex_recursion_depth;
    uint32_t ke_mutex_reserved;
    /* Bound kernel-owned message routes, indexed by the PCI message ID. */
    uint32_t storport_msi_count;
    uint32_t storport_msi_reserved;
    os_irq_msi_info_t storport_msi[DRIVER_COMPAT_WINDOWS_STORPORT_MSI_MAX];
    uint32_t storport_interrupt_sync_mode;
    /* Zero outside a message ISR, otherwise the message ID plus one. */
    uint32_t storport_active_message;
    /* Trusted runner clock, used by time-sensitive hostcalls. Host tests may
     * omit it and supply storport_clock_ticks directly. */
    uint64_t (*read_clock_ticks)(void);
    driver_compat_windows_device_name_entry_t
        namespace_devices[DRIVER_COMPAT_WINDOWS_NAMESPACE_DEVICE_MAX];
    driver_compat_windows_symbolic_link_entry_t
        namespace_links[DRIVER_COMPAT_WINDOWS_NAMESPACE_LINK_MAX];
    driver_compat_windows_registry_key_handle_t
        registry_key_handles[DRIVER_COMPAT_WINDOWS_KEY_HANDLE_MAX];
    driver_compat_windows_etw_registration_t
        etw_registrations[DRIVER_COMPAT_WINDOWS_ETW_REG_MAX];
    uint32_t dbg_trace_head; /* next ring slot to overwrite, < DBG_TRACE_SLOTS */
    uint32_t dbg_trace_count; /* active ring entries, <= DBG_TRACE_SLOTS */
    uint32_t dbg_trace_accepted_total; /* modulo-uint32 accepted write counter */
    uint32_t dbg_trace_reserved; /* must be zero */
    driver_compat_windows_dbg_trace_entry_t
        dbg_trace[DRIVER_COMPAT_WINDOWS_DBG_TRACE_SLOTS];
    /* Per-runner single guest thread normal-kernel/user APC disable depth
     * (critical-region bookkeeping only; no APC delivery engine in DBT). */
    uint32_t critical_region_depth;
    uint32_t critical_region_reserved;
    /* Host-owned controlled work item table (never guest-writable metadata). */
    uint32_t work_item_count;
    uint32_t work_item_reserved;
    uint64_t work_item_queue_order;
    uint64_t active_work_item_handle;
    uint32_t work_item_quiescing;
    uint32_t work_item_quiescing_reserved;
    driver_compat_windows_work_item_entry_t
        work_items[DRIVER_COMPAT_WINDOWS_WORK_ITEM_MAX];
} driver_compat_windows_driver_context_t;

#define DRIVER_COMPAT_WINDOWS_CRIT_REGION_MAX_DEPTH 64U

typedef struct {
    uint64_t magic;
    void *driver_context;
    driver_compat_windows_io_context_t *operation_context;
} driver_compat_windows_shim_call_context_t;

/* Registry-validated Windows ABI personality plus a trusted transient
 * operation context. The context is set only around a serialized hostcall. */
typedef struct {
    uint32_t struct_size;
    uint32_t abi_version;
    uint64_t profile_id;
    const driver_compat_windows_shim_profile_t *profile;
    /* Trusted transient context, set only while servicing one serialized IRP. */
    driver_compat_windows_io_context_t *operation_context;
    /* Persistent manifest capability context owned by the Ring 3 runner. */
    driver_compat_windows_driver_context_t *driver_context;
} driver_compat_windows_shim_binding_t;

typedef struct {
    uint32_t bus_data_type;
    uint32_t bus_number;
    uint32_t slot_number;
    uint32_t requested_config_bytes;
    uint32_t returned_config_bytes;
    uint32_t reserved;
    uint64_t device_base_physical;
    uint64_t device_base_size;
    uint64_t device_base_guest_pointer;
    uint32_t registration_failure_reason;
    uint32_t registration_feature_support;
    uint32_t registration_srb_type_flags;
    uint32_t registration_address_type_flags;
    uint32_t registration_device_extension_size;
    uint32_t registration_lu_extension_size;
    uint32_t registration_srb_extension_size;
    uint32_t registration_access_range_count;
    uint32_t registration_map_buffers_flags;
    uint32_t registration_boolean_flags;
} driver_compat_windows_storport_diagnostic_t;

typedef struct {
    uint32_t shim_id;
    int32_t handler_result;
    uint32_t detail;
    uint32_t reserved;
    uint64_t argument1;
    uint64_t argument2;
    uint64_t argument3;
    uint64_t argument4;
    uint64_t argument5;
    uint32_t context_valid;
    uint32_t current_irql;
    uint32_t irql_depth;
    uint32_t spinlock_depth;
    uint32_t storport_find_adapter_active;
    uint32_t storport_registered;
    uint64_t find_adapter_device_extension;
    uint64_t find_adapter_config;
    uint64_t registry_buffer;
    uint64_t registry_buffer_size;
    uint64_t adapter_extension;
    uint32_t pool_allocation_count;
    uint32_t pnp_started;
    uint32_t storport_registration_valid;
    uint32_t dpc_table_valid;
    uint32_t dma_page_quota;
    uint32_t dma_active_pages;
    uint64_t storport_adapter_extension;
    uint64_t driver_object;
    uint64_t bus_driver_object;
    uint64_t physical_device_object;
    uint64_t attached_device_object;
    uint32_t uncached_active;
    uint32_t uncached_cpu_mapped;
    uint32_t uncached_dma_mapped;
    uint32_t uncached_region_installed;
    uint64_t uncached_guest_base;
    uint64_t uncached_host_base;
    uint64_t uncached_iova;
    uint64_t uncached_requested_size;
    uint64_t uncached_pages;
    uint64_t uncached_object_cap;
    uint32_t dma_address_bits;
    uint32_t dma_broker_cap_handle;
    uint32_t device_cap_handle;
    uint32_t extended_function_code;
    uint32_t extended_function_seen;
    uint64_t extended_function_status;
    uint32_t extended_function_detail;
    uint32_t extended_function_reserved;
    uint64_t extended_function_argument;
    uint64_t storport_notification_type;
} driver_compat_windows_hostcall_diagnostic_t;

#define DRIVER_COMPAT_WINDOWS_SE_EXPORTS_DATA_ID 0U
#define DRIVER_COMPAT_WINDOWS_SE_EXPORTS_DATA_SIZE 0x400U
#define DRIVER_COMPAT_WINDOWS_SE_EXPORTS_DATA_SHIM_ID \
    (DRIVER_COMPAT_WINDOWS_IMPORT_DATA_FLAG | \
     DRIVER_COMPAT_WINDOWS_SE_EXPORTS_DATA_ID)

/* Fill caller-owned host backing with the synthetic SeExports pointer/table
 * and known SID objects, then install it read-only as the guest data slot. */
int driver_compat_windows_se_exports_install(
    driver_compat_x64_instance_t *instance, void *backing,
    uint32_t backing_size);

int driver_compat_windows_shim_kernel_module_name(const char *module_name);

int driver_compat_windows_shim_binding_init(
    driver_compat_windows_shim_binding_t *binding, uint64_t profile_id);

int driver_compat_windows_shim_binding_validate(
    const driver_compat_windows_shim_binding_t *binding);
int driver_compat_windows_shim_binding_set_driver_context(
    driver_compat_windows_shim_binding_t *binding,
    driver_compat_windows_driver_context_t *driver_context);

/* Enter/leave a serialized guest callback at DISPATCH_LEVEL or above. The
 * base level is represented as a protected IRQL-stack frame so guest
 * KeRaiseIrql/KeLowerIrql calls cannot escape below callback entry IRQL. */
int driver_compat_windows_shim_enter_guest_irql(
    driver_compat_windows_driver_context_t *driver_context,
    uint8_t base_irql);
int driver_compat_windows_shim_leave_guest_irql(
    driver_compat_windows_driver_context_t *driver_context,
    uint8_t base_irql);

/* Drain one serialized guest DPC after the interrupt-level callback returns.
 * The copied entry is trusted runner data; completion releases its running bit. */
int driver_compat_windows_shim_dpc_take_next(
    driver_compat_windows_driver_context_t *driver_context,
    driver_compat_windows_dpc_entry_t *entry_out);
int driver_compat_windows_shim_dpc_complete(
    driver_compat_windows_driver_context_t *driver_context,
    uint64_t guest_dpc_address);
int driver_compat_windows_shim_dpc_has_pending(
    const driver_compat_windows_driver_context_t *driver_context);
int driver_compat_windows_shim_work_item_take_next(
    driver_compat_windows_driver_context_t *driver_context,
    driver_compat_windows_work_item_entry_t *entry_out);
int driver_compat_windows_shim_work_item_complete(
    driver_compat_windows_driver_context_t *driver_context,
    uint64_t work_handle);
int driver_compat_windows_shim_work_item_has_pending(
    const driver_compat_windows_driver_context_t *driver_context);

/* Profile-bound Storport adapter pause state. timeout_seconds==0 requests an
 * indefinite pause; now/tick_hz are supplied by the trusted runner clock. */
int driver_compat_windows_storport_pause(
    driver_compat_windows_driver_context_t *driver_context,
    uint64_t adapter_extension, uint32_t timeout_seconds,
    uint64_t now_ticks, uint32_t tick_hz);
int driver_compat_windows_storport_resume(
    driver_compat_windows_driver_context_t *driver_context,
    uint64_t adapter_extension);
int driver_compat_windows_storport_pause_state(
    driver_compat_windows_driver_context_t *driver_context,
    uint64_t now_ticks, uint8_t *paused_out);

/* Create a guest-owned synthetic bus driver/PDO pair, either for one
 * manifest-assigned PCI device or for a hardware-free software PnP manifest.
 * The objects are valid only inside this compatibility VM. */
int driver_compat_windows_shim_prepare_physical_device(
    driver_compat_windows_shim_binding_t *binding,
    driver_compat_x64_instance_t *guest, uint64_t *physical_device_out);

/* Build a two-stack synchronous IRP_MN_START_DEVICE with raw and translated
 * resources limited to the manifest-authorized PCI BAR slice, or empty lists
 * when a software PnP manifest has no hardware resources. The whole packet
 * resides in one guest heap allocation beginning at irp_address. */
int driver_compat_windows_shim_prepare_pnp_start_request(
    const driver_compat_windows_shim_binding_t *binding,
    const driver_compat_x64_instance_t *guest, uint64_t fdo_address,
    uint64_t irp_address);

/* Build a two-stack synchronous IRP_MN_REMOVE_DEVICE for the attached FDO. */
int driver_compat_windows_shim_prepare_pnp_remove_request(
    const driver_compat_windows_shim_binding_t *binding,
    const driver_compat_x64_instance_t *guest, uint64_t fdo_address,
    uint64_t irp_address);

/* PE import allowlist for the supported ntoskrnl export subset. */
int driver_compat_windows_shim_resolve(
    void *context, const char *module_name, const char *symbol_name,
    uint16_t ordinal, int by_ordinal, uint32_t *shim_id_out);

/* Dispatch only when the guest was loaded with this exact ABI profile. */
int driver_compat_windows_shim_dispatch_hostcall(
    const driver_compat_windows_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance);

/* Revoke every remaining MMIO mapping after DriverUnload has halted. This is
 * supervisor cleanup for drivers that fail to call MmUnmapIoSpace. */
int driver_compat_windows_shim_cleanup_mmio(
    const driver_compat_windows_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance);
int driver_compat_windows_shim_cleanup_storport_dma(
    driver_compat_windows_driver_context_t *context,
    driver_compat_x64_instance_t *instance);

/* Validate one single-stack, synchronous WDM IRP against a driver-owned
 * DEVICE_OBJECT and FILE_OBJECT before entering guest dispatch code. */
int driver_compat_windows_shim_validate_dispatch_request(
    const driver_compat_windows_shim_binding_t *binding,
    const driver_compat_x64_instance_t *guest, uint64_t driver_object,
    uint64_t device_object, uint64_t irp_address, uint32_t major_function,
    driver_compat_windows_io_context_t *context_out);
int driver_compat_windows_shim_validate_power_dispatch_request(
    const driver_compat_windows_shim_binding_t *binding,
    const driver_compat_x64_instance_t *guest, uint64_t driver_object,
    uint64_t fdo_address, uint64_t physical_device_object,
    uint64_t irp_address,
    driver_compat_windows_io_context_t *context_out);

void driver_compat_windows_shim_storport_diagnostics(
    driver_compat_windows_storport_diagnostic_t *diagnostics);
void driver_compat_windows_shim_hostcall_diagnostics(
    driver_compat_windows_hostcall_diagnostic_t *diagnostics);

/* Validate the exact synthetic-PDO start request prepared above. */
int driver_compat_windows_shim_validate_pnp_start_request(
    const driver_compat_windows_shim_binding_t *binding,
    const driver_compat_x64_instance_t *guest, uint64_t driver_object,
    uint64_t fdo_address, uint64_t physical_device_object,
    uint64_t irp_address,
    driver_compat_windows_io_context_t *context_out);

/* Validate the exact synthetic-PDO remove request prepared above. */
int driver_compat_windows_shim_validate_pnp_remove_request(
    const driver_compat_windows_shim_binding_t *binding,
    const driver_compat_x64_instance_t *guest, uint64_t driver_object,
    uint64_t fdo_address, uint64_t physical_device_object,
    uint64_t irp_address,
    driver_compat_windows_io_context_t *context_out);

/* Enumerate the validated guest DEVICE_OBJECT list produced by DriverEntry.
 * Returns 0 when index exists, 1 when index is past the end, and -1 for a
 * malformed list. All returned addresses remain guest offsets. */
int driver_compat_windows_shim_device_info(
    const driver_compat_windows_shim_binding_t *binding,
    const driver_compat_x64_instance_t *guest, uint64_t driver_object,
    uint32_t index, uint64_t *device_object_out, uint32_t *device_count_out,
    uint32_t *device_type_out, uint32_t *characteristics_out,
    uint32_t *flags_out);

/* Model the I/O manager clearing DO_DEVICE_INITIALIZING on every valid device
 * linked from the driver object when DriverEntry returns success. The helper
 * is restricted to the NT IO device profile and validates the complete device
 * chain before writing any flags. Returns 0 on success. */
/* Resolve one runner-local symbolic-link name to the index of its target device
 * on driver_object's current DeviceObject chain. Returns 0 when lookup ran (and
 * writes *status_out, which is 0 on success or an NT status such as
 * STATUS_OBJECT_NAME_NOT_FOUND), or -1 for invalid host arguments/binding. */
int driver_compat_windows_shim_resolve_named_device(
    const driver_compat_windows_shim_binding_t *binding,
    const driver_compat_x64_instance_t *guest, uint64_t driver_object,
    const uint16_t *name_utf16, uint32_t name_units, uint32_t *status_out,
    uint32_t *device_index_out);

int driver_compat_windows_shim_finalize_driver_entry_devices(
    const driver_compat_windows_shim_binding_t *binding,
    const driver_compat_x64_instance_t *guest, uint64_t driver_object);

/* Construct guest-owned FILE_OBJECT and one contiguous IRP/stack pair for a
 * single synchronous WDM dispatch. Addresses are checked guest offsets. */
int driver_compat_windows_shim_prepare_file_object(
    const driver_compat_x64_instance_t *guest, uint64_t device_object,
    uint64_t file_object_address);
/* Prepare one IRP/stack pair for the supported dispatch majors. For
 * QUERY_INFORMATION, control_code carries FileInformationClass and
 * output_bytes/system_buffer describe the output SystemBuffer. */
int driver_compat_windows_shim_prepare_dispatch_irp(
    const driver_compat_x64_instance_t *guest, uint64_t device_object,
    uint64_t file_object, uint32_t major_function, uint32_t control_code,
    uint32_t input_bytes, uint32_t output_bytes, uint64_t system_buffer,
    uint64_t irp_address);

#endif
