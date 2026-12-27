#include "driver_compat_windows_shims.h"

#include <stddef.h>

#include "../include/abi/syscall.h"
#include "driver_dma.h"
#include "driver_pci.h"
#include "driver_compat_windows_srb.h"
#include "driver_compat_windows_storport_layout.h"
#include "driver_compat_windows_storport_topology.h"

#define WINDOWS_SHIM_COPY_CHUNK 128U
#ifndef OS_STORAHCI_VERBOSE_TRACE
#define OS_STORAHCI_VERBOSE_TRACE 0
#endif
#define WINDOWS_SHIM_MAX_UNICODE_BYTES 0xFFFEU
#define WINDOWS_SHIM_MAX_ANSI_SOURCE_BYTES 65535U
#define WINDOWS_SHIM_MEMORY_LIMIT (16U * 1024U * 1024U)
#define WINDOWS_OSVERSIONINFO_SIZE 0x114U
#define WINDOWS_OSVERSIONINFOEX_SIZE 0x11CU
#define WINDOWS_VER_PLATFORM_WIN32_NT 2U
#define WINDOWS_VER_NT_WORKSTATION 1U
#define WINDOWS_STORPORT_BUS_DATA_PCI_CONFIGURATION 4U
#define WINDOWS_STORPORT_NOTIFICATION_REQUEST_COMPLETE 0U
#define WINDOWS_STORPORT_NOTIFICATION_QUERY_TICK_COUNT 12U
#define WINDOWS_STORPORT_NOTIFICATION_INITIALIZE_DPC 0x1001U
#define WINDOWS_STORPORT_NOTIFICATION_ISSUE_DPC 0x1002U
#define WINDOWS_STORPORT_NOTIFICATION_ACQUIRE_SPIN_LOCK 0x1003U
#define WINDOWS_STORPORT_NOTIFICATION_RELEASE_SPIN_LOCK 0x1004U
#define WINDOWS_STORPORT_NOTIFICATION_MARK_DEVICE_FAILED_EX 0x100DU
#define WINDOWS_STORPORT_LOCK_HANDLE_SIZE 32U
#define WINDOWS_STORPORT_LOCK_HANDLE_OLD_IRQL_OFFSET 24U
#define WINDOWS_STORPORT_DPC_SIZE 72U
#define WINDOWS_STORPORT_PCI_CONFIG_MAX_BYTES 256U
#define WINDOWS_STORPORT_SG_LIST_SIZE 40U
#define WINDOWS_STORPORT_HW_INITIALIZATION_DATA_LEGACY_SIZE 0x80U
#define WINDOWS_STORPORT_HW_INITIALIZATION_DATA_SIZE 0xD0U
#define WINDOWS_STORPORT_PORT_CONFIGURATION_INFORMATION_SIZE \
    DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_SIZE
#define WINDOWS_STORPORT_CONFIG_MASTER_OFFSET \
    DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_MASTER
#define WINDOWS_STORPORT_CONFIG_SCATTER_GATHER_OFFSET \
    DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_SCATTER_GATHER
#define WINDOWS_STORPORT_CONFIG_MAX_TRANSFER_OFFSET \
    DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_MAX_TRANSFER
#define WINDOWS_STORPORT_CONFIG_PHYSICAL_BREAKS_OFFSET \
    DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_PHYSICAL_BREAKS
#define WINDOWS_STORPORT_CONFIG_ADDRESS_64_OFFSET \
    DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_DMA64
#define WINDOWS_STORPORT_CONFIG_DMA32_OFFSET \
    DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_DMA32
#define WINDOWS_STORPORT_SYSTEM_DMA64_SUPPORTED 0x80U
#define WINDOWS_STORPORT_MINIPORT_DMA64_MASK 0x07U
#define WINDOWS_STORPORT_CONFIG_ACCESS_RANGES_OFFSET \
    DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_ACCESS_RANGES
#define WINDOWS_STORPORT_CONFIG_ACCESS_RANGE_COUNT_OFFSET \
    DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_ACCESS_RANGE_COUNT
#define WINDOWS_STORPORT_CONFIG_SRB_EXTENSION_SIZE_OFFSET \
    DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_SRB_EXTENSION_SIZE
#define WINDOWS_STORPORT_HW_FIND_ADAPTER_OFFSET 0x20U
#define WINDOWS_STORPORT_HW_INITIALIZE_OFFSET 0x08U
#define WINDOWS_STORPORT_HW_START_IO_OFFSET 0x10U
#define WINDOWS_STORPORT_HW_INTERRUPT_OFFSET 0x18U
#define WINDOWS_STORPORT_HW_RESET_BUS_OFFSET 0x28U
#define WINDOWS_STORPORT_HW_DMA_STARTED_OFFSET 0x30U
#define WINDOWS_STORPORT_HW_ADAPTER_STATE_OFFSET 0x38U
#define WINDOWS_STORPORT_DEVICE_EXTENSION_SIZE_OFFSET 0x40U
#define WINDOWS_STORPORT_SPECIFIC_LU_EXTENSION_SIZE_OFFSET 0x44U
#define WINDOWS_STORPORT_SRB_EXTENSION_SIZE_OFFSET 0x48U
#define WINDOWS_STORPORT_NUMBER_OF_ACCESS_RANGES_OFFSET 0x4CU
#define WINDOWS_STORPORT_RESERVED_OFFSET 0x50U
#define WINDOWS_STORPORT_BOOLEAN_FIELDS_OFFSET 0x58U
#define WINDOWS_STORPORT_VENDOR_ID_LENGTH_OFFSET 0x5EU
#define WINDOWS_STORPORT_VENDOR_ID_OFFSET 0x60U
#define WINDOWS_STORPORT_PORT_VERSION_FLAGS_OFFSET 0x68U
#define WINDOWS_STORPORT_DEVICE_ID_LENGTH_OFFSET 0x6AU
#define WINDOWS_STORPORT_DEVICE_ID_OFFSET 0x70U
#define WINDOWS_STORPORT_HW_ADAPTER_CONTROL_OFFSET 0x78U
#define WINDOWS_STORPORT_HW_BUILD_IO_OFFSET 0x80U
#define WINDOWS_STORPORT_HW_FREE_ADAPTER_RESOURCES_OFFSET 0x88U
#define WINDOWS_STORPORT_HW_PROCESS_SERVICE_REQUEST_OFFSET 0x90U
#define WINDOWS_STORPORT_HW_COMPLETE_SERVICE_IRP_OFFSET 0x98U
#define WINDOWS_STORPORT_HW_INITIALIZE_TRACING_OFFSET 0xA0U
#define WINDOWS_STORPORT_HW_CLEANUP_TRACING_OFFSET 0xA8U
#define WINDOWS_STORPORT_HW_TRACING_ENABLED_OFFSET 0xB0U
#define WINDOWS_STORPORT_FEATURE_SUPPORT_OFFSET 0xB8U
#define WINDOWS_STORPORT_SRB_TYPE_FLAGS_OFFSET 0xBCU
#define WINDOWS_STORPORT_ADDRESS_TYPE_FLAGS_OFFSET 0xC0U
#define WINDOWS_STORPORT_RESERVED1_OFFSET 0xC4U
#define WINDOWS_STORPORT_HW_UNIT_CONTROL_OFFSET 0xC8U
#define WINDOWS_STORPORT_SRB_TYPE_FLAG_SCSI_REQUEST_BLOCK 0x1U
#define WINDOWS_STORPORT_SRB_TYPE_FLAG_STORAGE_REQUEST_BLOCK 0x2U
#define WINDOWS_STORPORT_SRB_TYPE_FLAGS_SUPPORTED 0x3U
#define WINDOWS_STORPORT_ADDRESS_TYPE_FLAG_BTL8 0x1U
#define WINDOWS_STORPORT_MAP_BUFFERS_MAX 2U
#define WINDOWS_STORPORT_DEVICE_EXTENSION_MAX (1024U * 1024U)
#define WINDOWS_STORPORT_LU_EXTENSION_MAX (64U * 1024U)
#define WINDOWS_STORPORT_SRB_EXTENSION_MAX (64U * 1024U)
#define WINDOWS_STORPORT_ACCESS_RANGE_MAX 64U
#define WINDOWS_STORPORT_ID_LENGTH_MAX 64U
#define WINDOWS_STORPORT_REGISTRY_BUFFER_MAX (64U * 1024U)
#define WINDOWS_STORPORT_REGISTRY_VALUE_NAME_MAX 256U
#define WINDOWS_STATUS_SUCCESS 0x00000000U
#define WINDOWS_STATUS_TIMEOUT 0x00000102U
#define WINDOWS_STATUS_PENDING 0x00000103U
#define WINDOWS_STATUS_DELETE_PENDING 0xC0000056U
#define WINDOWS_STATUS_INVALID_PARAMETER 0xC000000DU
#define WINDOWS_STATUS_INSUFFICIENT_RESOURCES 0xC000009AU
#define WINDOWS_STATUS_NOT_SUPPORTED 0xC00000BBU
#define WINDOWS_STATUS_BUFFER_TOO_SMALL 0xC0000023U
#define WINDOWS_STATUS_UNKNOWN_REVISION 0xC0000058U
#define WINDOWS_STATUS_OBJECT_NAME_INVALID 0xC0000033U
#define WINDOWS_STATUS_OBJECT_NAME_NOT_FOUND 0xC0000034U
#define WINDOWS_STATUS_OBJECT_NAME_COLLISION 0xC0000035U
#define WINDOWS_STATUS_INVALID_HANDLE 0xC0000008U
#define WINDOWS_STATUS_ACCESS_DENIED 0xC0000022U
#define WINDOWS_STATUS_INVALID_SECURITY_DESCR 0xC000007AU
#define WINDOWS_STATUS_INVALID_ACL 0xC0000077U
#define WINDOWS_STATUS_INVALID_SID 0xC0000078U
#define WINDOWS_SECURITY_DESCRIPTOR_REVISION 1U
#define WINDOWS_SECURITY_DESCRIPTOR_SIZE 40U
#define WINDOWS_ACL_HEADER_SIZE 8U
#define WINDOWS_ACE_HEADER_SIZE 4U
#define WINDOWS_ACL_REVISION 2U
#define WINDOWS_ACL_REVISION_DS 4U
#define WINDOWS_SID_HEADER_SIZE 8U
#define WINDOWS_SID_MAX_SUBAUTHORITIES 15U
#define WINDOWS_SID_MAX_SIZE \
    (WINDOWS_SID_HEADER_SIZE + WINDOWS_SID_MAX_SUBAUTHORITIES * 4U)
#define WINDOWS_SE_OWNER_DEFAULTED 0x0001U
#define WINDOWS_SE_GROUP_DEFAULTED 0x0002U
#define WINDOWS_SE_DACL_PRESENT 0x0004U
#define WINDOWS_SE_DACL_DEFAULTED 0x0008U
#define WINDOWS_SE_SACL_PRESENT 0x0010U
#define WINDOWS_SE_SACL_DEFAULTED 0x0020U
#define WINDOWS_SE_SELF_RELATIVE 0x8000U
#define WINDOWS_SECURITY_INFORMATION_SUPPORTED 0x0000001FU
#define WINDOWS_STORPORT_STATUS_SUCCESS 0x00000000U
#define WINDOWS_STORPORT_STATUS_UNSUCCESSFUL 0xC1000001U
#define WINDOWS_STORPORT_STATUS_NOT_IMPLEMENTED 0xC1000002U
#define WINDOWS_STORPORT_STATUS_BUSY 0xC100000CU
#define WINDOWS_STORPORT_STATUS_INVALID_IRQL 0xC1000008U
#define WINDOWS_STORPORT_STATUS_INVALID_PARAMETER 0xC1000006U
#define WINDOWS_STORPORT_STATUS_INSUFFICIENT_RESOURCES 0xC1000003U
#define WINDOWS_STORPORT_STATUS_BUFFER_TOO_SMALL 0xC1000004U
#define WINDOWS_POOL_FLAG_UNINITIALIZED 0x00000002U
#define WINDOWS_POOL_FLAG_NON_PAGED 0x00000040U
#define WINDOWS_POOL_FLAG_PAGED 0x00000100U
#define WINDOWS_POOL_COLD_ALLOCATION 0x40000000U
#define WINDOWS_POOL_TYPE_NON_PAGED 0U
#define WINDOWS_POOL_TYPE_PAGED 1U
#define WINDOWS_POOL_TYPE_NON_PAGED_NX 512U
#define WINDOWS_IO_TYPE_DEVICE 3U
#define WINDOWS_IO_TYPE_DRIVER 4U
#define WINDOWS_DEVICE_OBJECT_SIZE 0x150U
#define WINDOWS_DRIVER_OBJECT_SIZE 0x150U
#define WINDOWS_IRP_TYPE 6U
#define WINDOWS_IRP_SIZE 0xD0U
#define WINDOWS_IRP_POOL_TAG 0x20707249U /* 'Irp ' */
#define WINDOWS_IRP_ALLOCATED_FIXED_SIZE 0x01U
#define WINDOWS_IRP_THREAD_LIST_OFFSET 0x20U
#define WINDOWS_KMUTEX_THREAD_TOKEN_TAG 0x4B544852U /* 'RHTK' */
#define WINDOWS_IRP_REQUESTOR_MODE_OFFSET 0x40U
#define WINDOWS_IRP_IO_STATUS_OFFSET 0x30U
#define WINDOWS_IRP_STACK_COUNT_OFFSET 0x42U
#define WINDOWS_IRP_CURRENT_LOCATION_OFFSET 0x43U
#define WINDOWS_IRP_SYSTEM_BUFFER_OFFSET 0x18U
#define WINDOWS_IRP_MDL_ADDRESS_OFFSET 0x08U
#define WINDOWS_IRP_CURRENT_STACK_OFFSET 0xB8U
#define WINDOWS_MDL_HEADER_SIZE 48U
#define WINDOWS_MDL_TRAILER_SIZE 32U
#define WINDOWS_MDL_PAGE_SIZE 4096U
#define WINDOWS_MDL_PAGE_MASK 0xFFFULL
#define WINDOWS_MDL_POOL_TAG 0x544C4449U /* 'IDLT' */
#define WINDOWS_MDL_TRAILER_MAGIC 0x544C444DU /* 'MDLT' */
#define WINDOWS_MDL_STATE_ALLOCATED 1U
#define WINDOWS_MDL_STATE_NONPAGED 2U
#define WINDOWS_MDL_MAX_CHAIN 32U
#define WINDOWS_MDL_FLAG_MAPPED_TO_SYSTEM_VA 0x0001U
#define WINDOWS_MDL_FLAG_PAGES_LOCKED 0x0002U
#define WINDOWS_MDL_FLAG_SOURCE_IS_NONPAGED_POOL 0x0004U
#define WINDOWS_MDL_FLAG_PARTIAL 0x0010U
#define WINDOWS_IO_STACK_LOCATION_SIZE 0x48U
#define WINDOWS_IO_STACK_MAJOR_OFFSET 0x00U
#define WINDOWS_IO_STACK_DEVICE_OFFSET 0x28U
#define WINDOWS_IO_STACK_FILE_OFFSET 0x30U
#define WINDOWS_IO_STACK_PARAMETERS_OFFSET 0x08U
#define WINDOWS_IO_STACK_COMPLETION_OFFSET 0x38U
#define WINDOWS_IO_STACK_CONTROL_OFFSET 0x03U
#define WINDOWS_IO_STACK_SLOTS 2U
#define WINDOWS_IO_STACK_TOTAL_SIZE \
    (WINDOWS_IO_STACK_LOCATION_SIZE * WINDOWS_IO_STACK_SLOTS)
#define WINDOWS_CM_RESOURCE_LIST_SIZE 36U
#define WINDOWS_PNP_START_PACKET_SIZE \
    (WINDOWS_IRP_SIZE + WINDOWS_IO_STACK_TOTAL_SIZE + \
     2U * WINDOWS_CM_RESOURCE_LIST_SIZE)
#define WINDOWS_CM_RESOURCE_TYPE_MEMORY 3U
#define WINDOWS_CM_RESOURCE_SHARE_EXCLUSIVE 1U
#define WINDOWS_CM_RESOURCE_MEMORY_PREFETCHABLE 0x0004U
#define WINDOWS_CM_RESOURCE_MEMORY_BAR 0x0080U
#define WINDOWS_INTERFACE_TYPE_PCI 5U
#define WINDOWS_FILE_OBJECT_TYPE 5U
#define WINDOWS_FILE_OBJECT_SIZE 0xD8U
#define WINDOWS_FILE_OBJECT_DEVICE_OFFSET 0x08U
#define WINDOWS_IRP_MJ_CREATE 0x00U
#define WINDOWS_IRP_MJ_CLOSE 0x02U
#define WINDOWS_IRP_MJ_READ 0x03U
#define WINDOWS_IRP_MJ_WRITE 0x04U
#define WINDOWS_IRP_MJ_QUERY_INFORMATION 0x05U
#define WINDOWS_IRP_MJ_DEVICE_CONTROL 0x0EU
#define WINDOWS_IRP_MJ_POWER DRIVER_COMPAT_WINDOWS_MAJOR_POWER
#define WINDOWS_IRP_MJ_CLEANUP 0x12U
#define WINDOWS_IRP_MJ_PNP DRIVER_COMPAT_WINDOWS_MAJOR_PNP
#define WINDOWS_IRP_MN_START_DEVICE \
    DRIVER_COMPAT_WINDOWS_PNP_MINOR_START_DEVICE
/* Official CTL_CODE is (DeviceType<<16)|((Access)<<14)|(Function<<2)|Method
 * (WDK winioctl.h / devioctl.h / wdm.h). Method occupies bits 0..1; Access
 * occupies bits 14..15. METHOD_BUFFERED is method value 0. */
#define WINDOWS_IOCTL_METHOD_MASK 0x03U
#define WINDOWS_IOCTL_METHOD_BUFFERED 0U
#define WINDOWS_IO_BUFFER_LIMIT (1024U * 1024U)
#define WINDOWS_KEVENT_SIZE 0x18U
#define WINDOWS_KMUTEX_SIZE 0x38U
#define WINDOWS_KMUTEX_TYPE 2U
#define WINDOWS_KMUTEX_HEADER_SIZE_UNITS (WINDOWS_KMUTEX_SIZE / 4U)
#define WINDOWS_KEVENT_NOTIFICATION 0U
#define WINDOWS_KEVENT_SYNCHRONIZATION 1U
#define WINDOWS_KEVENT_HEADER_SIZE_UNITS (WINDOWS_KEVENT_SIZE / 4U)
#define WINDOWS_IO_REMOVE_LOCK_SIZE 0x20U
#define WINDOWS_IO_REMOVE_LOCK_IO_COUNT_OFFSET 4U
#define WINDOWS_IO_REMOVE_LOCK_EVENT_OFFSET 8U
#define WINDOWS_WAIT_REASON_EXECUTIVE 0U
#define WINDOWS_KERNEL_MODE 0U
#define WINDOWS_DEVICE_OBJECT_PREFIX_SIZE 0x50U
#define WINDOWS_DEVICE_OBJECT_ATTACHED_DEVICE_OFFSET 0x18U
#define WINDOWS_DEVICE_OBJECT_FLAGS_OFFSET 0x30U
#define WINDOWS_DEVICE_OBJECT_CHARACTERISTICS_OFFSET 0x34U
#define WINDOWS_DEVICE_OBJECT_EXTENSION_OFFSET 0x40U
#define WINDOWS_DEVICE_OBJECT_TYPE_OFFSET 0x48U
#define WINDOWS_DEVICE_OBJECT_STACK_SIZE_OFFSET 0x4CU
#define WINDOWS_DRIVER_OBJECT_DEVICE_OFFSET 0x08U
#define WINDOWS_DO_EXCLUSIVE 0x00000008U
#define WINDOWS_DEVICE_TYPE_UNKNOWN 0x00000022U
#define WINDOWS_DO_DEVICE_INITIALIZING \
    DRIVER_COMPAT_WINDOWS_DO_DEVICE_INITIALIZING
#define WINDOWS_DEVICE_OBJECT_POOL_TAG 0x4F734F44U
#define WINDOWS_SYNTHETIC_BUS_POOL_TAG 0x4F734253U
#define WINDOWS_SYNTHETIC_PDO_POOL_TAG 0x4F735044U
#define WINDOWS_DRIVER_DEVICE_LIMIT DRIVER_COMPAT_X64_HEAP_ALLOCATION_MAX

static driver_compat_windows_storport_diagnostic_t
    storport_last_diagnostic;
static driver_compat_windows_hostcall_diagnostic_t
    hostcall_last_diagnostic;

enum {
    WINDOWS_HOSTCALL_DETAIL_NONE = 0U,
    WINDOWS_HOSTCALL_DETAIL_MISSING_CONTEXT = 1U,
    WINDOWS_HOSTCALL_DETAIL_ADAPTER_STATE = 2U,
    WINDOWS_HOSTCALL_DETAIL_LEVEL_OR_LOCK = 3U,
    WINDOWS_HOSTCALL_DETAIL_LENGTH_POINTER = 4U,
    WINDOWS_HOSTCALL_DETAIL_LENGTH_READ = 5U,
    WINDOWS_HOSTCALL_DETAIL_ALLOCATE = 6U,
    WINDOWS_HOSTCALL_DETAIL_LENGTH_WRITE = 7U,
    WINDOWS_HOSTCALL_DETAIL_FREE_ON_WRITE_FAILURE = 8U,
    WINDOWS_HOSTCALL_DETAIL_EXT_OUTPUT_INIT = 20U,
    WINDOWS_HOSTCALL_DETAIL_EXT_ALLOCATE = 21U,
    WINDOWS_HOSTCALL_DETAIL_EXT_OUTPUT_WRITE = 22U,
    WINDOWS_HOSTCALL_DETAIL_EXT_FREE_ON_WRITE_FAILURE = 23U,
};

void driver_compat_windows_shim_storport_diagnostics(
    driver_compat_windows_storport_diagnostic_t *diagnostics) {
    if (diagnostics) *diagnostics = storport_last_diagnostic;
}

void driver_compat_windows_shim_hostcall_diagnostics(
    driver_compat_windows_hostcall_diagnostic_t *diagnostics) {
    if (diagnostics) *diagnostics = hostcall_last_diagnostic;
}

static int windows_driver_context_valid(
    const driver_compat_windows_driver_context_t *context);
static driver_compat_windows_driver_context_t *windows_call_driver_context(
    void *operation_context);

static int windows_storport_registration_valid(
    const driver_compat_windows_storport_registration_t *registration) {
    if (!registration || registration->registered > 1U) return 0;
    if (!registration->registered) {
        return !registration->initialization_data_size &&
               !registration->hw_initialize &&
               !registration->hw_start_io && !registration->hw_interrupt &&
               !registration->hw_find_adapter &&
               !registration->hw_reset_bus &&
               !registration->hw_dma_started &&
               !registration->hw_adapter_state &&
               !registration->hw_adapter_control &&
               !registration->hw_build_io &&
               !registration->hw_free_adapter_resources &&
               !registration->hw_process_service_request &&
               !registration->hw_complete_service_irp &&
               !registration->hw_initialize_tracing &&
               !registration->hw_cleanup_tracing &&
               !registration->hw_tracing_enabled &&
               !registration->hw_unit_control &&
               !registration->miniport_context &&
               !registration->device_extension_size &&
               !registration->specific_lu_extension_size &&
               !registration->srb_extension_size &&
               !registration->number_of_access_ranges &&
               !registration->adapter_interface_type &&
               !registration->port_version_flags &&
               !registration->feature_support &&
               !registration->srb_type_flags &&
               !registration->address_type_flags &&
               !registration->reserved1 &&
               !registration->map_buffers &&
               !registration->need_physical_addresses &&
               !registration->tagged_queuing &&
               !registration->auto_request_sense &&
               !registration->multiple_request_per_lu &&
               !registration->receive_event &&
               !registration->reserved_flags[0] &&
               !registration->reserved_flags[1];
    }
    if ((registration->initialization_data_size !=
             WINDOWS_STORPORT_HW_INITIALIZATION_DATA_LEGACY_SIZE &&
         registration->initialization_data_size !=
             WINDOWS_STORPORT_HW_INITIALIZATION_DATA_SIZE) ||
        !registration->hw_initialize || !registration->hw_start_io ||
        !registration->hw_find_adapter ||
        !registration->srb_type_flags ||
        (registration->srb_type_flags &
         ~WINDOWS_STORPORT_SRB_TYPE_FLAGS_SUPPORTED) ||
        !driver_compat_windows_storport_features_valid(
            registration->feature_support) ||
        (registration->address_type_flags &
         ~WINDOWS_STORPORT_ADDRESS_TYPE_FLAG_BTL8) ||
        registration->reserved1 ||
        registration->port_version_flags ||
        registration->hw_initialize > UINT32_MAX ||
        registration->hw_start_io > UINT32_MAX ||
        registration->hw_find_adapter > UINT32_MAX ||
        registration->hw_interrupt > UINT32_MAX ||
        registration->hw_reset_bus > UINT32_MAX ||
        registration->hw_dma_started > UINT32_MAX ||
        registration->hw_adapter_state > UINT32_MAX ||
        registration->hw_adapter_control > UINT32_MAX ||
        registration->hw_build_io > UINT32_MAX ||
        registration->hw_free_adapter_resources > UINT32_MAX ||
        registration->hw_process_service_request > UINT32_MAX ||
        registration->hw_complete_service_irp > UINT32_MAX ||
        registration->hw_initialize_tracing > UINT32_MAX ||
        registration->hw_cleanup_tracing > UINT32_MAX ||
        registration->hw_tracing_enabled > UINT32_MAX ||
        registration->hw_unit_control > UINT32_MAX ||
        registration->miniport_context > UINT32_MAX ||
        registration->adapter_interface_type != WINDOWS_INTERFACE_TYPE_PCI ||
        registration->device_extension_size >
            WINDOWS_STORPORT_DEVICE_EXTENSION_MAX ||
        registration->specific_lu_extension_size >
            WINDOWS_STORPORT_LU_EXTENSION_MAX ||
        registration->srb_extension_size >
            WINDOWS_STORPORT_SRB_EXTENSION_MAX ||
        registration->number_of_access_ranges > 6U ||
        registration->map_buffers > WINDOWS_STORPORT_MAP_BUFFERS_MAX ||
        registration->need_physical_addresses > 1U ||
        registration->tagged_queuing > 1U ||
        registration->auto_request_sense > 1U ||
        registration->multiple_request_per_lu > 1U ||
        registration->receive_event > 1U ||
        registration->reserved_flags[0] || registration->reserved_flags[1])
        return 0;
    return 1;
}

/* Keep the runner's rejection policy fail-closed while reporting the first
 * exact profile constraint that rejected a real miniport registration. */
static uint32_t windows_storport_registration_failure_reason(
    const driver_compat_windows_storport_registration_t *registration) {
    if (!registration ||
        (registration->initialization_data_size !=
             WINDOWS_STORPORT_HW_INITIALIZATION_DATA_LEGACY_SIZE &&
         registration->initialization_data_size !=
             WINDOWS_STORPORT_HW_INITIALIZATION_DATA_SIZE) ||
        !registration->hw_initialize || !registration->hw_start_io ||
        !registration->hw_find_adapter)
        return 1U;
    if (!registration->srb_type_flags ||
        (registration->srb_type_flags &
         ~WINDOWS_STORPORT_SRB_TYPE_FLAGS_SUPPORTED))
        return 2U;
    if (!driver_compat_windows_storport_features_valid(
            registration->feature_support))
        return 3U;
    if (registration->address_type_flags &
        ~WINDOWS_STORPORT_ADDRESS_TYPE_FLAG_BTL8)
        return 4U;
    if (registration->reserved1 || registration->port_version_flags)
        return 5U;
    if (registration->hw_initialize > UINT32_MAX ||
        registration->hw_start_io > UINT32_MAX ||
        registration->hw_find_adapter > UINT32_MAX ||
        registration->hw_interrupt > UINT32_MAX ||
        registration->hw_reset_bus > UINT32_MAX ||
        registration->hw_dma_started > UINT32_MAX ||
        registration->hw_adapter_state > UINT32_MAX ||
        registration->hw_adapter_control > UINT32_MAX ||
        registration->hw_build_io > UINT32_MAX ||
        registration->hw_free_adapter_resources > UINT32_MAX ||
        registration->hw_process_service_request > UINT32_MAX ||
        registration->hw_complete_service_irp > UINT32_MAX ||
        registration->hw_initialize_tracing > UINT32_MAX ||
        registration->hw_cleanup_tracing > UINT32_MAX ||
        registration->hw_tracing_enabled > UINT32_MAX ||
        registration->hw_unit_control > UINT32_MAX ||
        registration->miniport_context > UINT32_MAX)
        return 6U;
    if (registration->adapter_interface_type != WINDOWS_INTERFACE_TYPE_PCI)
        return 7U;
    if (registration->device_extension_size >
            WINDOWS_STORPORT_DEVICE_EXTENSION_MAX ||
        registration->specific_lu_extension_size >
            WINDOWS_STORPORT_LU_EXTENSION_MAX ||
        registration->srb_extension_size >
            WINDOWS_STORPORT_SRB_EXTENSION_MAX)
        return 8U;
    if (registration->number_of_access_ranges > 6U)
        return 9U;
    if (registration->map_buffers > WINDOWS_STORPORT_MAP_BUFFERS_MAX ||
        registration->need_physical_addresses > 1U ||
        registration->tagged_queuing > 1U ||
        registration->auto_request_sense > 1U ||
        registration->multiple_request_per_lu > 1U ||
        registration->receive_event > 1U || registration->reserved_flags[0] ||
        registration->reserved_flags[1])
        return 10U;
    return 0U;
}

static int guest_ranges_overlap(uint64_t left, uint64_t left_size,
                                uint64_t right, uint64_t right_size) {
    if (!left_size || !right_size) return 0;
    if (left > UINT64_MAX - left_size || right > UINT64_MAX - right_size)
        return 1;
    return left < right + right_size && right < left + left_size;
}

static int host_ranges_overlap(const void *left, uint64_t left_size,
                               const void *right, uint64_t right_size) {
    uintptr_t left_start = (uintptr_t)left;
    uintptr_t right_start = (uintptr_t)right;
    if (!left_size || !right_size) return 0;
    if (!left || !right || left_size > UINTPTR_MAX - left_start ||
        right_size > UINTPTR_MAX - right_start)
        return 1;
    return left_start < right_start + (uintptr_t)right_size &&
           right_start < left_start + (uintptr_t)left_size;
}

typedef struct {
    uint16_t length;
    uint16_t maximum_length;
    uint64_t buffer;
} windows_guest_unicode_string_t;

typedef struct {
    uint16_t type;
    uint16_t size;
    int32_t reference_count;
    uint64_t driver_object;
    uint64_t next_device;
    uint64_t attached_device;
    uint64_t current_irp;
    uint64_t timer;
    uint32_t flags;
    uint32_t characteristics;
    uint64_t vpb;
    uint64_t device_extension;
    uint32_t device_type;
    int8_t stack_size;
    uint8_t reserved[3];
} windows_guest_device_object_prefix_t;

typedef struct {
    uint16_t type;
    uint16_t size;
    uint32_t reserved;
    uint64_t device_object;
} windows_guest_driver_object_prefix_t;

_Static_assert(sizeof(windows_guest_device_object_prefix_t) ==
                   WINDOWS_DEVICE_OBJECT_PREFIX_SIZE,
               "Windows x64 DEVICE_OBJECT prefix layout mismatch");
_Static_assert(offsetof(windows_guest_device_object_prefix_t, driver_object) == 0x08U &&
                   offsetof(windows_guest_device_object_prefix_t, next_device) == 0x10U &&
                   offsetof(windows_guest_device_object_prefix_t, attached_device) ==
                       WINDOWS_DEVICE_OBJECT_ATTACHED_DEVICE_OFFSET &&
                   offsetof(windows_guest_device_object_prefix_t, flags) == 0x30U &&
                   offsetof(windows_guest_device_object_prefix_t, characteristics) == 0x34U &&
                   offsetof(windows_guest_device_object_prefix_t, device_extension) == 0x40U &&
                   offsetof(windows_guest_device_object_prefix_t, device_type) == 0x48U &&
                   offsetof(windows_guest_device_object_prefix_t, stack_size) == 0x4CU,
               "Windows x64 DEVICE_OBJECT field offsets mismatch");
_Static_assert(sizeof(windows_guest_driver_object_prefix_t) == 0x10U &&
                   offsetof(windows_guest_driver_object_prefix_t, device_object) ==
                       WINDOWS_DRIVER_OBJECT_DEVICE_OFFSET,
               "Windows x64 DRIVER_OBJECT prefix layout mismatch");

static int windows_driver_owns_device(
    const driver_compat_x64_instance_t *guest, uint64_t driver_object,
    uint64_t wanted, windows_guest_device_object_prefix_t *wanted_prefix);

static uint16_t read_u16(const uint8_t *bytes) {
    return (uint16_t)bytes[0] | (uint16_t)((uint16_t)bytes[1] << 8U);
}

static uint32_t read_u32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] |
           ((uint32_t)bytes[1] << 8U) |
           ((uint32_t)bytes[2] << 16U) |
           ((uint32_t)bytes[3] << 24U);
}

static uint64_t read_u64(const uint8_t *bytes) {
    uint64_t value = 0;
    for (uint32_t i = 0; i < 8U; ++i)
        value |= (uint64_t)bytes[i] << (i * 8U);
    return value;
}

static void write_u16(uint8_t *bytes, uint16_t value) {
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8U);
}

static void write_u32(uint8_t *bytes, uint32_t value) {
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8U);
    bytes[2] = (uint8_t)(value >> 16U);
    bytes[3] = (uint8_t)(value >> 24U);
}

static void write_u64(uint8_t *bytes, uint64_t value) {
    for (uint32_t i = 0; i < 8U; ++i)
        bytes[i] = (uint8_t)(value >> (i * 8U));
}

static int read_guest_u64(const driver_compat_x64_instance_t *guest,
                          uint64_t address, uint64_t *value_out) {
    uint8_t bytes[8];
    if (!value_out ||
        !driver_compat_x64_guest_range_accessible(
            guest, address, sizeof(bytes), DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(
            guest, address, bytes, sizeof(bytes)) != 0)
        return -1;
    *value_out = read_u64(bytes);
    return 0;
}

static int write_guest_u64(const driver_compat_x64_instance_t *guest,
                           uint64_t address, uint64_t value) {
    uint8_t bytes[8];
    if (!driver_compat_x64_guest_range_accessible(
            guest, address, sizeof(bytes), DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;
    write_u64(bytes, value);
    return driver_compat_x64_guest_copy_to(guest, address, bytes,
                                           sizeof(bytes));
}

static int write_guest_u32(const driver_compat_x64_instance_t *guest,
                           uint64_t address, uint32_t value) {
    uint8_t bytes[4];
    if (!driver_compat_x64_guest_range_accessible(
            guest, address, sizeof(bytes), DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;
    write_u32(bytes, value);
    return driver_compat_x64_guest_copy_to(guest, address, bytes,
                                           sizeof(bytes));
}

static int windows_argument(const driver_compat_x64_instance_t *guest,
                            uint32_t index, uint64_t *value_out) {
    static const uint8_t argument_registers[4] = {
        DRIVER_COMPAT_X64_RCX,
        DRIVER_COMPAT_X64_RDX,
        DRIVER_COMPAT_X64_R8,
        DRIVER_COMPAT_X64_R9,
    };
    uint64_t stack_address;
    uint64_t stack_offset;
    if (!guest || !value_out || index >= 16U) return -1;
    if (index < 4U) {
        *value_out = guest->gpr[argument_registers[index]];
        return 0;
    }
    stack_offset = 0x28U + (uint64_t)(index - 4U) * sizeof(uint64_t);
    if (guest->gpr[DRIVER_COMPAT_X64_RSP] > UINT64_MAX - stack_offset)
        return -1;
    stack_address = guest->gpr[DRIVER_COMPAT_X64_RSP] + stack_offset;
    return read_guest_u64(guest, stack_address, value_out);
}

static uint8_t ascii_lower(uint8_t character) {
    return character >= 'A' && character <= 'Z'
        ? (uint8_t)(character + ('a' - 'A'))
        : character;
}

static int name_matches(const char *actual, const char *expected,
                        int ignore_case) {
    uint32_t i = 0;
    if (!actual || !expected) return 0;
    for (;; ++i) {
        uint8_t left = (uint8_t)actual[i];
        uint8_t right = (uint8_t)expected[i];
        if (ignore_case) {
            left = ascii_lower(left);
            right = ascii_lower(right);
        }
        if (left != right) return 0;
        if (left == 0) return 1;
    }
}

static int name_matches_length(const char *actual, const char *expected,
                               uint32_t expected_length) {
    if (!actual || !expected || !expected_length) return 0;
    for (uint32_t i = 0; i < expected_length; ++i) {
        if (!actual[i] || actual[i] != expected[i]) return 0;
    }
    return actual[expected_length] == '\0' &&
           expected[expected_length] == '\0';
}

static int kernel_module_name(const char *module_name) {
    return name_matches(module_name, "ntoskrnl.exe", 1) ||
           name_matches(module_name, "ntkrnlmp.exe", 1) ||
           name_matches(module_name, "ntkrnlpa.exe", 1) ||
           name_matches(module_name, "ntkrpamp.exe", 1);
}

int driver_compat_windows_shim_kernel_module_name(const char *module_name) {
    return kernel_module_name(module_name);
}

static int profile_module_name_valid(
    const driver_compat_windows_shim_module_profile_t *module) {
    if (!module || !module->name || !module->name_length ||
        module->name_length > 63U ||
        module->name[module->name_length] != '\0' ||
        kernel_module_name(module->name))
        return 0;
    for (uint32_t i = 0; i < module->name_length; ++i) {
        uint8_t c = (uint8_t)module->name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-'))
            return 0;
    }
    return 1;
}

static const driver_compat_windows_shim_module_profile_t *
find_module_profile(const driver_compat_windows_shim_profile_t *profile,
                    const char *module_name) {
    if (!profile || !module_name) return 0;
    for (uint32_t i = 0; i < profile->module_count; ++i) {
        const driver_compat_windows_shim_module_profile_t *module =
            &profile->modules[i];
        if (name_matches(module_name, module->name, 1)) return module;
    }
    return 0;
}

static int shim_rtl_init_unicode_string(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)operation_context;
    uint8_t descriptor[16] = {0};
    uint8_t scratch[WINDOWS_SHIM_COPY_CHUNK];
    uint64_t destination = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint64_t source = guest->gpr[DRIVER_COMPAT_X64_RDX];
    uint32_t length_bytes = 0;
    uint64_t source_buffer = source;

    if (!driver_compat_x64_guest_range_accessible(
            guest, destination, sizeof(descriptor),
            DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;

    if (source) {
        int terminated = 0;
        if (source > UINT64_MAX -
                         (WINDOWS_SHIM_MAX_UNICODE_BYTES - 2U))
            return -1;
        while (length_bytes < WINDOWS_SHIM_MAX_UNICODE_BYTES) {
            uint32_t chunk = WINDOWS_SHIM_MAX_UNICODE_BYTES - length_bytes;
            int copied = 0;
            if (chunk > sizeof(scratch)) chunk = sizeof(scratch);
            chunk &= ~1U;
            while (chunk >= 2U) {
                if (driver_compat_x64_guest_copy_from(
                        guest, source + length_bytes, scratch, chunk) == 0) {
                    copied = 1;
                    break;
                }
                chunk = (chunk >> 1U) & ~1U;
            }
            if (!copied) return -1;
            for (uint32_t offset = 0; offset < chunk; offset += 2U) {
                if (read_u16(scratch + offset) == 0) {
                    length_bytes += offset;
                    terminated = 1;
                    break;
                }
            }
            if (terminated) break;
            length_bytes += chunk;
        }
        if (!terminated) length_bytes = WINDOWS_SHIM_MAX_UNICODE_BYTES - 2U;
    } else {
        source_buffer = 0;
    }

    write_u16(descriptor, (uint16_t)length_bytes);
    write_u16(descriptor + 2U,
              source ? (uint16_t)(length_bytes + 2U) : 0U);
    write_u64(descriptor + 8U, source_buffer);
    if (driver_compat_x64_guest_copy_to(
            guest, destination, descriptor, sizeof(descriptor)) != 0)
        return -1;

    *return_value = 0;
    return 0;
}

/* RtlInitAnsiString (VOID, WDK max IRQL DISPATCH_LEVEL=2): writes
 * {Length, MaximumLength=Length+1, Buffer=SourceString} for a NUL-terminated
 * ANSI byte string, or {0, 0, NULL} when SourceString is NULL. Never allocates,
 * frees or modifies SourceString. Guest source scan is bounded to 65535 bytes
 * so Length <= 0xFFFE and MaximumLength <= 0xFFFF; unterminated/overlong input
 * or unreadable/unwritable pointers fail closed (-1 hostcall rejection) BEFORE
 * the single 16-byte DestinationString write (destination unchanged). */
static int shim_rtl_init_ansi_string(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context;
    uint8_t descriptor[16] = {0};
    uint8_t scratch[WINDOWS_SHIM_COPY_CHUNK];
    uint64_t destination, source;
    uint32_t length_bytes = 0;
    int terminated = 0;

    if (!guest || !return_value) return -1;
    *return_value = 0U;
    context = windows_call_driver_context(operation_context);
    if (!context || context->current_irql > 2U) return -1;

    destination = guest->gpr[DRIVER_COMPAT_X64_RCX];
    source = guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (!destination || destination > UINT64_MAX - sizeof(descriptor) ||
        !driver_compat_x64_guest_range_accessible(
            guest, destination, sizeof(descriptor),
            DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;

    if (source) {
        if (source > UINT64_MAX - WINDOWS_SHIM_MAX_ANSI_SOURCE_BYTES)
            return -1;
        while (length_bytes < WINDOWS_SHIM_MAX_ANSI_SOURCE_BYTES) {
            uint32_t chunk = WINDOWS_SHIM_MAX_ANSI_SOURCE_BYTES - length_bytes;
            uint32_t copied = 0;
            if (chunk > sizeof(scratch)) chunk = (uint32_t)sizeof(scratch);
            while (chunk >= 1U) {
                if (driver_compat_x64_guest_copy_from(
                        guest, source + length_bytes, scratch, chunk) == 0) {
                    copied = chunk;
                    break;
                }
                chunk >>= 1U;
            }
            if (!copied) return -1;
            for (uint32_t offset = 0; offset < copied; ++offset) {
                if (scratch[offset] == 0U) {
                    length_bytes += offset;
                    terminated = 1;
                    break;
                }
            }
            if (terminated) break;
            length_bytes += copied;
        }
        if (!terminated) return -1;
        write_u16(descriptor, (uint16_t)length_bytes);
        write_u16(descriptor + 2U, (uint16_t)(length_bytes + 1U));
        write_u64(descriptor + 8U, source);
    }

    if (driver_compat_x64_guest_copy_to(
            guest, destination, descriptor, sizeof(descriptor)) != 0)
        return -1;
    return 0;
}

#define WINDOWS_VSNWPRINTF_MAX_CCH 1024U
#define WINDOWS_VSNWPRINTF_MAX_FMT_UNITS 1024U
#define WINDOWS_VSNWPRINTF_MAX_STR_UNITS 256U
#define WINDOWS_VSNWPRINTF_MAX_ARG_SLOTS 16U
#define WINDOWS_VSNWPRINTF_MAX_WIDTH 64U

static int vsnw_read_u16(const driver_compat_x64_instance_t *guest,
                         uint64_t addr, uint16_t *out) {
    uint8_t b[2];
    if (!addr || addr > UINT64_MAX - 2U ||
        !driver_compat_x64_guest_range_accessible(
            guest, addr, 2U, DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(guest, addr, b, 2U) != 0)
        return -1;
    *out = (uint16_t)(b[0] | ((uint16_t)b[1] << 8));
    return 0;
}

static int vsnw_fmt_peek(const driver_compat_x64_instance_t *guest,
                         uint64_t fmt_base, uint32_t pos, uint16_t *out) {
    if (pos > WINDOWS_VSNWPRINTF_MAX_FMT_UNITS) return -1;
    return vsnw_read_u16(guest, fmt_base + (uint64_t)pos * 2U, out);
}

static int vsnw_vararg_slot(const driver_compat_x64_instance_t *guest,
                            uint64_t arg_list, uint32_t *slots_used,
                            uint64_t *value_out) {
    uint8_t b[8];
    uint32_t k;
    uint64_t addr;
    if (!arg_list || arg_list > UINT64_MAX - 136ULL ||
        *slots_used >= WINDOWS_VSNWPRINTF_MAX_ARG_SLOTS)
        return -1;
    k = *slots_used;
    addr = arg_list + (uint64_t)k * 8U;
    if (!driver_compat_x64_guest_range_accessible(
            guest, addr, sizeof(b), DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(guest, addr, b, sizeof(b)) != 0)
        return -1;
    *value_out = read_u64(b);
    (*slots_used)++;
    return 0;
}

/* Returns 1 once out_len reaches limit (caller treats as truncation), 0 otherwise. */
static int vsnw_emit(uint16_t *out, uint32_t *out_len, uint32_t limit,
                     uint16_t ch) {
    if (*out_len >= limit) return 1;
    out[(*out_len)++] = ch;
    return *out_len >= limit ? 1 : 0;
}

static int vsnw_emit_spaces(uint16_t *out, uint32_t *out_len, uint32_t limit,
                            uint32_t count, uint16_t ch) {
    for (uint32_t i = 0; i < count; ++i)
        if (vsnw_emit(out, out_len, limit, ch) != 0) return 1;
    return 0;
}

static int vsnw_emit_uint(uint16_t *out, uint32_t *out_len, uint32_t limit,
                          uint32_t width, int left_align, int zero_pad,
                          int negative, uint64_t mag, uint32_t base,
                          int upper, uint32_t min_digits) {
    uint16_t digits[24];
    uint32_t nd = 0, sig_digits, clen, pad;
    do {
        uint32_t rem = (uint32_t)(mag % base);
        digits[nd++] = (uint16_t)(rem < 10U ? ('0' + rem)
                           : ((upper ? 'A' : 'a') + (rem - 10U)));
        mag /= base;
    } while (mag != 0ULL);

    sig_digits = nd < min_digits ? min_digits : nd;
    clen = sig_digits + (negative ? 1U : 0U);
    pad = width > clen ? width - clen : 0U;

    if (!left_align && !zero_pad &&
        vsnw_emit_spaces(out, out_len, limit, pad, ' ') != 0)
        return 1;
    if (negative && vsnw_emit(out, out_len, limit, '-') != 0) return 1;
    if (!left_align && zero_pad &&
        vsnw_emit_spaces(out, out_len, limit, pad, '0') != 0)
        return 1;
    if (vsnw_emit_spaces(out, out_len, limit, sig_digits - nd, '0') != 0)
        return 1;
    while (nd)
        if (vsnw_emit(out, out_len, limit, digits[--nd]) != 0) return 1;
    if (left_align &&
        vsnw_emit_spaces(out, out_len, limit, pad, ' ') != 0)
        return 1;
    return 0;
}

/* _vsnwprintf (int, guest CRT va_list pointer in R9): approved bounded subset
 * (D1-D7 proposal A + %p). Returns wide units written excluding NUL on fit;
 * -1 on truncation, unsupported/bad input or Count outside [1, MAX_CCH], via
 * *return_value WITHOUT hostcall rejection. Atomic commit from host stack
 * buffer: errors never modify guest String; truncation writes exactly Count
 * u16 without NUL. No pool allocation, no guest errno or source writes. */
static int shim_vsnwprintf(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)operation_context;
    uint16_t out[WINDOWS_VSNWPRINTF_MAX_CCH];
    uint64_t string_addr, format_addr, arg_list, count;
    uint32_t out_len = 0, pos = 0, slots_used = 0, limit;

    if (!guest || !return_value) return -1;
    *return_value = (uint64_t)(int64_t)-1;

    count = guest->gpr[DRIVER_COMPAT_X64_RDX];
    string_addr = guest->gpr[DRIVER_COMPAT_X64_RCX];
    format_addr = guest->gpr[DRIVER_COMPAT_X64_R8];
    arg_list = guest->gpr[DRIVER_COMPAT_X64_R9];
    if (count == 0U || count > WINDOWS_VSNWPRINTF_MAX_CCH) return 0;
    limit = (uint32_t)count;
    if (!string_addr || !format_addr ||
        format_addr > UINT64_MAX -
                          ((uint64_t)WINDOWS_VSNWPRINTF_MAX_FMT_UNITS + 2ULL) * 2ULL)
        return 0;

    for (;;) {
        uint16_t c = 0, p = 0;
        uint32_t left_align = 0, zero_pad = 0, width = 0, len_mod = 0;
        if (vsnw_fmt_peek(guest, format_addr, pos, &c) != 0) goto fail;
        if (c == 0U) break;
        pos++;
        if (c != '%') {
            if (vsnw_emit(out, &out_len, limit, c) != 0) goto truncated;
            continue;
        }
        if (vsnw_fmt_peek(guest, format_addr, pos, &p) != 0 || p == 0U) goto fail;
        if (p == '%') {
            pos++;
            if (vsnw_emit(out, &out_len, limit, '%') != 0) goto truncated;
            continue;
        }

        for (;;) {
            if (vsnw_fmt_peek(guest, format_addr, pos, &p) != 0 || p == 0U)
                goto fail;
            if (p == '-') { left_align = 1U; pos++; }
            else if (p == '0') { zero_pad = 1U; pos++; }
            else break;
        }
        for (;;) {
            if (vsnw_fmt_peek(guest, format_addr, pos, &p) != 0) goto fail;
            if (p < '0' || p > '9') break;
            width = width * 10U + (uint32_t)(p - '0');
            if (width > WINDOWS_VSNWPRINTF_MAX_WIDTH) goto fail;
            pos++;
        }
        if (vsnw_fmt_peek(guest, format_addr, pos, &p) != 0) goto fail;
        if (p == 'l') {
            pos++;
            if (vsnw_fmt_peek(guest, format_addr, pos, &p) != 0) goto fail;
            if (p == 'l') { len_mod = 2U; pos++; }
            else len_mod = 1U;
        } else if (p == 'I') {
            uint16_t p1 = 0, p2 = 0;
            if (vsnw_fmt_peek(guest, format_addr, pos + 1U, &p1) != 0 ||
                vsnw_fmt_peek(guest, format_addr, pos + 2U, &p2) != 0)
                goto fail;
            if (p1 != '6' || p2 != '4') goto fail;
            len_mod = 2U;
            pos += 3U;
        }
        if (vsnw_fmt_peek(guest, format_addr, pos, &p) != 0 || p == 0U) goto fail;
        pos++;

        if (p == 's') {
            uint64_t raw = 0, sp;
            uint16_t sbuf[WINDOWS_VSNWPRINTF_MAX_STR_UNITS];
            uint32_t slen = 0, spad;
            int sterm = 0;
            if (len_mod == 2U) goto fail;
            if (vsnw_vararg_slot(guest, arg_list, &slots_used, &raw) != 0)
                goto fail;
            sp = raw;
            if (!sp || sp > UINT64_MAX -
                                    (uint64_t)WINDOWS_VSNWPRINTF_MAX_STR_UNITS * 2U)
                goto fail;
            for (uint32_t k = 0; k < WINDOWS_VSNWPRINTF_MAX_STR_UNITS; ++k) {
                uint16_t su = 0;
                if (vsnw_read_u16(guest, sp + (uint64_t)k * 2U, &su) != 0)
                    goto fail;
                if (su == 0U) { sterm = 1; break; }
                sbuf[slen++] = su;
            }
            if (!sterm) goto fail;
            spad = width > slen ? width - slen : 0U;
            if (!left_align &&
                vsnw_emit_spaces(out, &out_len, limit, spad, ' ') != 0)
                goto truncated;
            for (uint32_t i = 0; i < slen; ++i)
                if (vsnw_emit(out, &out_len, limit, sbuf[i]) != 0)
                    goto truncated;
            if (left_align &&
                vsnw_emit_spaces(out, &out_len, limit, spad, ' ') != 0)
                goto truncated;
            continue;
        }

        if (p == 'c' || p == 'p' ||
            p == 'd' || p == 'i' || p == 'u' || p == 'x' || p == 'X') {
            uint64_t raw = 0, mag = 0;
            uint32_t base = 10U, min_digits = 0U;
            int negative = 0, upper = 0;
            if ((p == 'c' || p == 'p') && len_mod != 0U) goto fail;
            if (vsnw_vararg_slot(guest, arg_list, &slots_used, &raw) != 0)
                goto fail;
            if (p == 'c') {
                if (vsnw_emit(out, &out_len, limit, (uint16_t)(raw & 0xFFFFU)) != 0)
                    goto truncated;
                continue;
            }
            if (p == 'p') {
                mag = raw; base = 16U; upper = 1; min_digits = 16U;
            } else if (p == 'd' || p == 'i') {
                if (len_mod == 2U) {
                    int64_t sv = (int64_t)raw;
                    negative = sv < 0 ? 1 : 0;
                    mag = negative ? (0ULL - raw) : raw;
                } else {
                    uint32_t v32 = (uint32_t)(raw & 0xFFFFFFFFULL);
                    int32_t sv32 = (int32_t)v32;
                    negative = sv32 < 0 ? 1 : 0;
                    mag = negative ? (uint64_t)(0U - v32) : (uint64_t)v32;
                }
            } else {
                if (len_mod == 2U) mag = raw;
                else mag = (uint64_t)(uint32_t)(raw & 0xFFFFFFFFULL);
                if (p == 'x' || p == 'X') {
                    base = 16U;
                    upper = p == 'X' ? 1 : 0;
                }
            }
            if (vsnw_emit_uint(out, &out_len, limit, width, (int)left_align,
                               (int)zero_pad, negative, mag, base, upper,
                               min_digits) != 0)
                goto truncated;
            continue;
        }
        goto fail;
    }

    out[out_len] = 0U;
    {
        uint32_t commit_bytes = (out_len + 1U) * 2U;
        if (!string_addr || string_addr > UINT64_MAX - commit_bytes ||
            !driver_compat_x64_guest_range_accessible(
                guest, string_addr, commit_bytes, DRIVER_COMPAT_X64_MEMORY_WRITE) ||
            driver_compat_x64_guest_copy_to(guest, string_addr, out,
                                            commit_bytes) != 0)
            goto fail;
        *return_value = (uint64_t)out_len;
        return 0;
    }

truncated:
    {
        uint32_t trunc_bytes = limit * 2U;
        if (!string_addr || string_addr > UINT64_MAX - trunc_bytes ||
            !driver_compat_x64_guest_range_accessible(
                guest, string_addr, trunc_bytes, DRIVER_COMPAT_X64_MEMORY_WRITE) ||
            driver_compat_x64_guest_copy_to(guest, string_addr, out,
                                            trunc_bytes) != 0)
            goto fail;
        *return_value = (uint64_t)(int64_t)-1;
        return 0;
    }

fail:
    *return_value = (uint64_t)(int64_t)-1;
    return 0;
}

static int read_guest_unicode_string(
    const driver_compat_x64_instance_t *guest, uint64_t address,
    windows_guest_unicode_string_t *string_out) {
    uint8_t descriptor[16];
    if (!string_out ||
        !driver_compat_x64_guest_range_accessible(
            guest, address, sizeof(descriptor),
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(
            guest, address, descriptor, sizeof(descriptor)) != 0)
        return -1;
    string_out->length = read_u16(descriptor);
    string_out->maximum_length = read_u16(descriptor + 2U);
    string_out->buffer = read_u64(descriptor + 8U);
    if ((string_out->length & 1U) ||
        (string_out->maximum_length & 1U) ||
        string_out->length > string_out->maximum_length ||
        (string_out->length && !string_out->buffer))
        return -1;
    return 0;
}

static int write_guest_unicode_string(
    const driver_compat_x64_instance_t *guest, uint64_t address,
    const windows_guest_unicode_string_t *string) {
    uint8_t descriptor[16] = {0};
    if (!string ||
        !driver_compat_x64_guest_range_accessible(
            guest, address, sizeof(descriptor),
            DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;
    write_u16(descriptor, string->length);
    write_u16(descriptor + 2U, string->maximum_length);
    write_u64(descriptor + 8U, string->buffer);
    return driver_compat_x64_guest_copy_to(
        guest, address, descriptor, sizeof(descriptor));
}

static int copy_guest_bytes(const driver_compat_x64_instance_t *guest,
                           uint64_t destination, uint64_t source,
                           uint32_t length) {
    uint8_t scratch[WINDOWS_SHIM_COPY_CHUNK];
    if (!length) return 0;
    if (!driver_compat_x64_guest_range_accessible(
            guest, source, length, DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_range_accessible(
            guest, destination, length, DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;
    if (destination > source && destination - source < length) {
        uint32_t remaining = length;
        while (remaining) {
            uint32_t chunk = remaining > sizeof(scratch)
                ? sizeof(scratch) : remaining;
            uint32_t offset = remaining - chunk;
            if (driver_compat_x64_guest_copy_from(
                    guest, source + offset, scratch, chunk) != 0 ||
                driver_compat_x64_guest_copy_to(
                    guest, destination + offset, scratch, chunk) != 0)
                return -1;
            remaining = offset;
        }
    } else {
        for (uint32_t offset = 0; offset < length;) {
            uint32_t chunk = length - offset;
            if (chunk > sizeof(scratch)) chunk = sizeof(scratch);
            if (driver_compat_x64_guest_copy_from(
                    guest, source + offset, scratch, chunk) != 0 ||
                driver_compat_x64_guest_copy_to(
                    guest, destination + offset, scratch, chunk) != 0)
                return -1;
            offset += chunk;
        }
    }
    return 0;
}

static int shim_rtl_copy_unicode_string(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)operation_context;
    uint64_t destination_address = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint64_t source_address = guest->gpr[DRIVER_COMPAT_X64_RDX];
    windows_guest_unicode_string_t destination;
    windows_guest_unicode_string_t source;
    uint32_t copy_length = 0;
    if (read_guest_unicode_string(guest, destination_address,
                                  &destination) != 0 ||
        !driver_compat_x64_guest_range_accessible(
            guest, destination_address, sizeof(uint8_t) * 16U,
            DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;

    if (!source_address) {
        destination.length = 0;
    } else {
        if (read_guest_unicode_string(guest, source_address, &source) != 0)
            return -1;
        copy_length = source.length < destination.maximum_length
            ? source.length : destination.maximum_length;
        if (copy_guest_bytes(guest, destination.buffer, source.buffer,
                             copy_length) != 0)
            return -1;
        destination.length = (uint16_t)copy_length;
    }

    if (write_guest_unicode_string(guest, destination_address,
                                   &destination) != 0)
        return -1;
    *return_value = 0;
    return 0;
}

static int shim_rtl_append_unicode_string(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)operation_context;
    uint64_t destination_address = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint64_t source_address = guest->gpr[DRIVER_COMPAT_X64_RDX];
    windows_guest_unicode_string_t destination;
    windows_guest_unicode_string_t source;
    if (read_guest_unicode_string(guest, destination_address,
                                  &destination) != 0 ||
        read_guest_unicode_string(guest, source_address, &source) != 0 ||
        !driver_compat_x64_guest_range_accessible(
            guest, destination_address, 16U,
            DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;

    if ((uint32_t)destination.length + source.length >
        destination.maximum_length) {
        *return_value = WINDOWS_STATUS_BUFFER_TOO_SMALL;
        return 0;
    }
    if (destination.length && !destination.buffer) return -1;
    if (destination.buffer > UINT64_MAX - destination.length) return -1;
    if (source.length) {
        if (source.buffer > UINT64_MAX - source.length ||
            destination.buffer > UINT64_MAX - destination.length ||
            copy_guest_bytes(guest,
                             destination.buffer + destination.length,
                             source.buffer, source.length) != 0)
            return -1;
    }
    destination.length = (uint16_t)(destination.length + source.length);
    if (write_guest_unicode_string(guest, destination_address,
                                   &destination) != 0)
        return -1;
    *return_value = WINDOWS_STATUS_SUCCESS;
    return 0;
}

static int shim_rtl_compare_memory(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)operation_context;
    uint64_t left = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint64_t right = guest->gpr[DRIVER_COMPAT_X64_RDX];
    uint64_t length = guest->gpr[DRIVER_COMPAT_X64_R8];
    uint8_t left_chunk[WINDOWS_SHIM_COPY_CHUNK];
    uint8_t right_chunk[WINDOWS_SHIM_COPY_CHUNK];
    uint64_t equal_bytes = 0;

    *return_value = 0;
    if (!length) return 0;
    if (!left || !right || length > UINT32_MAX ||
        !driver_compat_x64_guest_range_accessible(
            guest, left, (uint32_t)length, DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_range_accessible(
            guest, right, (uint32_t)length, DRIVER_COMPAT_X64_MEMORY_READ))
        return -1;

    while (equal_bytes < length) {
        uint32_t chunk = (uint32_t)(length - equal_bytes);
        if (chunk > sizeof(left_chunk)) chunk = sizeof(left_chunk);
        if (driver_compat_x64_guest_copy_from(
                guest, left + equal_bytes, left_chunk, chunk) != 0 ||
            driver_compat_x64_guest_copy_from(
                guest, right + equal_bytes, right_chunk, chunk) != 0)
            return -1;
        for (uint32_t i = 0; i < chunk; ++i) {
            if (left_chunk[i] != right_chunk[i]) {
                *return_value = equal_bytes + i;
                return 0;
            }
        }
        equal_bytes += chunk;
    }
    *return_value = equal_bytes;
    return 0;
}

static int shim_rtl_copy_memory(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    uint64_t destination = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint64_t source = guest->gpr[DRIVER_COMPAT_X64_RDX];
    uint64_t length = guest->gpr[DRIVER_COMPAT_X64_R8];
    (void)operation_context;
    *return_value = 0;
    if (length > WINDOWS_SHIM_MEMORY_LIMIT) return -1;
    return copy_guest_bytes(guest, destination, source, (uint32_t)length);
}

static int shim_rtl_fill_memory_value(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    uint8_t value, uint64_t destination, uint64_t length) {
    uint8_t chunk_bytes[WINDOWS_SHIM_COPY_CHUNK];
    uint32_t offset = 0;
    *return_value = 0;
    if (length > WINDOWS_SHIM_MEMORY_LIMIT ||
        !driver_compat_x64_guest_range_accessible(
            guest, destination, (uint32_t)length,
            DRIVER_COMPAT_X64_MEMORY_WRITE))
        return length ? -1 : 0;
    for (uint32_t i = 0; i < sizeof(chunk_bytes); ++i)
        chunk_bytes[i] = value;
    while (offset < (uint32_t)length) {
        uint32_t chunk = (uint32_t)length - offset;
        if (chunk > sizeof(chunk_bytes)) chunk = sizeof(chunk_bytes);
        if (driver_compat_x64_guest_copy_to(
                guest, destination + offset, chunk_bytes, chunk) != 0)
            return -1;
        offset += chunk;
    }
    return 0;
}

static int shim_rtl_fill_memory(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)operation_context;
    return shim_rtl_fill_memory_value(
        guest, return_value,
        (uint8_t)guest->gpr[DRIVER_COMPAT_X64_R8],
        guest->gpr[DRIVER_COMPAT_X64_RCX],
        guest->gpr[DRIVER_COMPAT_X64_RDX]);
}

static int shim_rtl_zero_memory(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)operation_context;
    return shim_rtl_fill_memory_value(
        guest, return_value, 0U,
        guest->gpr[DRIVER_COMPAT_X64_RCX],
        guest->gpr[DRIVER_COMPAT_X64_RDX]);
}

static int shim_rtl_get_version(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    uint64_t information_address = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint8_t size_bytes[sizeof(uint32_t)];
    uint8_t information[WINDOWS_OSVERSIONINFOEX_SIZE] = {0};
    uint32_t structure_size;
    (void)operation_context;
    *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
    if (!driver_compat_x64_guest_range_accessible(
            guest, information_address, sizeof(size_bytes),
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(
            guest, information_address, size_bytes,
            sizeof(size_bytes)) != 0)
        return -1;
    structure_size = read_u32(size_bytes);
    if (structure_size != WINDOWS_OSVERSIONINFO_SIZE &&
        structure_size != WINDOWS_OSVERSIONINFOEX_SIZE)
        return 0;
    if (!driver_compat_x64_guest_range_accessible(
            guest, information_address, structure_size,
            DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;

    write_u32(information, structure_size);
    write_u32(information + 4U,
              DRIVER_COMPAT_WINDOWS_NT_IO_DEVICE_MAJOR);
    write_u32(information + 8U,
              DRIVER_COMPAT_WINDOWS_NT_IO_DEVICE_MINOR);
    write_u32(information + 12U,
              DRIVER_COMPAT_WINDOWS_NT_IO_DEVICE_BUILD);
    write_u32(information + 16U, WINDOWS_VER_PLATFORM_WIN32_NT);
    if (structure_size == WINDOWS_OSVERSIONINFOEX_SIZE) {
        /* This profile presents a workstation personality with no service
         * pack. The extended fields are fixed policy, not host OS data. */
        information[282U] = WINDOWS_VER_NT_WORKSTATION;
    }
    if (driver_compat_x64_guest_copy_to(
            guest, information_address, information, structure_size) != 0)
        return -1;
    *return_value = WINDOWS_STATUS_SUCCESS;
    return 0;
}

/* Security-descriptor shims validate only the bounded guest structures the
 * inspected Null.sys build touches. They do not enforce object access; the
 * driver sandbox's capability model remains the authorization boundary. */
static int windows_read_sid(const driver_compat_x64_instance_t *guest,
                            uint64_t address, uint8_t *sid_out,
                            uint32_t *length_out) {
    uint8_t header[WINDOWS_SID_HEADER_SIZE];
    if (!guest || !sid_out || !length_out) return -1;
    if (!address) return 1;
    if (!driver_compat_x64_guest_range_accessible(
            guest, address, sizeof(header), DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(
            guest, address, header, sizeof(header)) != 0)
        return -1;
    if (header[0] != 1U || header[1] > WINDOWS_SID_MAX_SUBAUTHORITIES)
        return 1;
    uint32_t length = WINDOWS_SID_HEADER_SIZE + (uint32_t)header[1] * 4U;
    if (!driver_compat_x64_guest_range_accessible(
            guest, address, length, DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(
            guest, address, sid_out, length) != 0)
        return -1;
    *length_out = length;
    return 0;
}

static int windows_read_security_descriptor(
    const driver_compat_x64_instance_t *guest, uint64_t address,
    uint8_t *descriptor_out, int require_absolute, uint32_t *status_out) {
    if (!guest || !descriptor_out || !status_out) return -1;
    if (!address) {
        *status_out = WINDOWS_STATUS_INVALID_PARAMETER;
        return 0;
    }
    if (!driver_compat_x64_guest_range_accessible(
            guest, address, WINDOWS_SECURITY_DESCRIPTOR_SIZE,
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(
            guest, address, descriptor_out,
            WINDOWS_SECURITY_DESCRIPTOR_SIZE) != 0)
        return -1;
    if (descriptor_out[0] != WINDOWS_SECURITY_DESCRIPTOR_REVISION) {
        *status_out = WINDOWS_STATUS_UNKNOWN_REVISION;
        return 0;
    }
    if (require_absolute &&
        (read_u16(descriptor_out + 2U) & WINDOWS_SE_SELF_RELATIVE)) {
        *status_out = WINDOWS_STATUS_INVALID_SECURITY_DESCR;
        return 0;
    }
    *status_out = WINDOWS_STATUS_SUCCESS;
    return 0;
}

static int windows_acl_append_ace(
    const driver_compat_x64_instance_t *guest, uint64_t acl_address,
    uint8_t ace_type, uint8_t ace_flags, uint32_t access_mask,
    const uint8_t *sid, uint32_t sid_length, uint64_t *return_value) {
    uint8_t header[WINDOWS_ACL_HEADER_SIZE];
    uint8_t ace[WINDOWS_ACE_HEADER_SIZE + 4U + WINDOWS_SID_MAX_SIZE];
    if (!guest || !return_value || !sid) return -1;
    *return_value = WINDOWS_STATUS_INVALID_ACL;
    if (!acl_address) {
        *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
        return 0;
    }
    if (!driver_compat_x64_guest_range_accessible(
            guest, acl_address, sizeof(header),
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(
            guest, acl_address, header, sizeof(header)) != 0)
        return -1;
    uint8_t revision = header[0];
    uint16_t acl_size = read_u16(header + 2U);
    uint16_t ace_count = read_u16(header + 4U);
    if ((revision != WINDOWS_ACL_REVISION &&
         revision != WINDOWS_ACL_REVISION_DS) ||
        acl_size < WINDOWS_ACL_HEADER_SIZE ||
        ace_count > (uint32_t)(acl_size - WINDOWS_ACL_HEADER_SIZE) / 4U)
        return 0;
    uint32_t used = WINDOWS_ACL_HEADER_SIZE;
    for (uint32_t i = 0; i < ace_count; ++i) {
        uint8_t ace_header[WINDOWS_ACE_HEADER_SIZE];
        if (acl_size - used < sizeof(ace_header) ||
            ace_count > (uint32_t)(acl_size - WINDOWS_ACL_HEADER_SIZE) / 4U)
            return 0;
        if (!driver_compat_x64_guest_range_accessible(
                guest, acl_address + used, sizeof(ace_header),
                DRIVER_COMPAT_X64_MEMORY_READ) ||
            driver_compat_x64_guest_copy_from(
                guest, acl_address + used, ace_header,
                sizeof(ace_header)) != 0)
            return -1;
        uint16_t ace_size = read_u16(ace_header + 2U);
        if (ace_size < WINDOWS_ACL_HEADER_SIZE ||
            ace_size > acl_size - used)
            return 0;
        used += ace_size;
    }
    uint32_t new_ace_size = WINDOWS_ACL_HEADER_SIZE + sid_length;
    if (ace_count == UINT16_MAX ||
        new_ace_size > UINT16_MAX ||
        new_ace_size > (uint32_t)acl_size - used) {
        *return_value = WINDOWS_STATUS_BUFFER_TOO_SMALL;
        return 0;
    }
    if (!driver_compat_x64_guest_range_accessible(
            guest, acl_address + used, new_ace_size,
            DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;
    ace[0] = ace_type;
    ace[1] = ace_flags;
    write_u16(ace + 2U, (uint16_t)new_ace_size);
    write_u32(ace + 4U, access_mask);
    for (uint32_t i = 0; i < sid_length; ++i) ace[8U + i] = sid[i];
    if (driver_compat_x64_guest_copy_to(
            guest, acl_address + used, ace, new_ace_size) != 0)
        return -1;
    write_u16(header + 4U, (uint16_t)(ace_count + 1U));
    if (driver_compat_x64_guest_copy_to(
            guest, acl_address, header, sizeof(header)) != 0)
        return -1;
    *return_value = WINDOWS_STATUS_SUCCESS;
    return 0;
}

static int shim_mm_page_entire_driver(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)guest;
    (void)operation_context;
    if (!return_value) return -1;
    *return_value = 0U;
    return 0;
}

static int shim_rtl_length_sid(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    uint8_t sid[WINDOWS_SID_MAX_SIZE];
    uint32_t length = 0;
    (void)operation_context;
    if (!return_value) return -1;
    int read = windows_read_sid(
        guest, guest->gpr[DRIVER_COMPAT_X64_RCX], sid, &length);
    if (read < 0) return -1;
    *return_value = read == 0 ? length : 0U;
    return 0;
}

static int shim_rtl_create_security_descriptor(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    uint64_t descriptor_address = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint32_t revision = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDX];
    uint8_t descriptor[WINDOWS_SECURITY_DESCRIPTOR_SIZE] = {0};
    (void)operation_context;
    if (!return_value) return -1;
    *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
    if (!descriptor_address) return 0;
    if (revision != WINDOWS_SECURITY_DESCRIPTOR_REVISION) {
        *return_value = WINDOWS_STATUS_UNKNOWN_REVISION;
        return 0;
    }
    descriptor[0] = WINDOWS_SECURITY_DESCRIPTOR_REVISION;
    if (!driver_compat_x64_guest_range_accessible(
            guest, descriptor_address, sizeof(descriptor),
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        driver_compat_x64_guest_copy_to(
            guest, descriptor_address, descriptor, sizeof(descriptor)) != 0)
        return -1;
    *return_value = WINDOWS_STATUS_SUCCESS;
    return 0;
}

static int shim_rtl_set_owner_security_descriptor(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    uint64_t descriptor_address = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint64_t owner = guest->gpr[DRIVER_COMPAT_X64_RDX];
    uint32_t defaulted = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_R8];
    uint8_t descriptor[WINDOWS_SECURITY_DESCRIPTOR_SIZE];
    uint32_t status = 0;
    (void)operation_context;
    if (!return_value) return -1;
    if (windows_read_security_descriptor(
            guest, descriptor_address, descriptor, 1, &status) != 0)
        return -1;
    if (status) { *return_value = status; return 0; }
    uint16_t control = read_u16(descriptor + 2U);
    control &= (uint16_t)~WINDOWS_SE_OWNER_DEFAULTED;
    if (defaulted & 0xFFU) control |= WINDOWS_SE_OWNER_DEFAULTED;
    write_u16(descriptor + 2U, control);
    write_u64(descriptor + 8U, owner);
    if (!driver_compat_x64_guest_range_accessible(
            guest, descriptor_address, sizeof(descriptor),
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        driver_compat_x64_guest_copy_to(
            guest, descriptor_address, descriptor, sizeof(descriptor)) != 0)
        return -1;
    *return_value = WINDOWS_STATUS_SUCCESS;
    return 0;
}

static int shim_rtl_set_group_security_descriptor(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    uint64_t descriptor_address = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint64_t group = guest->gpr[DRIVER_COMPAT_X64_RDX];
    uint32_t defaulted = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_R8];
    uint8_t descriptor[WINDOWS_SECURITY_DESCRIPTOR_SIZE];
    uint32_t status = 0;
    (void)operation_context;
    if (!return_value) return -1;
    if (windows_read_security_descriptor(
            guest, descriptor_address, descriptor, 1, &status) != 0)
        return -1;
    if (status) { *return_value = status; return 0; }
    uint16_t control = read_u16(descriptor + 2U);
    control &= (uint16_t)~WINDOWS_SE_GROUP_DEFAULTED;
    if (defaulted & 0xFFU) control |= WINDOWS_SE_GROUP_DEFAULTED;
    write_u16(descriptor + 2U, control);
    write_u64(descriptor + 16U, group);
    if (!driver_compat_x64_guest_range_accessible(
            guest, descriptor_address, sizeof(descriptor),
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        driver_compat_x64_guest_copy_to(
            guest, descriptor_address, descriptor, sizeof(descriptor)) != 0)
        return -1;
    *return_value = WINDOWS_STATUS_SUCCESS;
    return 0;
}

static int shim_rtl_set_acl_security_descriptor(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    int sacl) {
    uint64_t descriptor_address = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint32_t present = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDX];
    uint64_t acl = guest->gpr[DRIVER_COMPAT_X64_R8];
    uint32_t defaulted = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_R9];
    uint8_t descriptor[WINDOWS_SECURITY_DESCRIPTOR_SIZE];
    uint32_t status = 0;
    uint32_t present_bit = sacl ? WINDOWS_SE_SACL_PRESENT
                                : WINDOWS_SE_DACL_PRESENT;
    uint32_t defaulted_bit = sacl ? WINDOWS_SE_SACL_DEFAULTED
                                  : WINDOWS_SE_DACL_DEFAULTED;
    uint32_t pointer_offset = sacl ? 24U : 32U;
    if (windows_read_security_descriptor(
            guest, descriptor_address, descriptor, 1, &status) != 0)
        return -1;
    if (status) { *return_value = status; return 0; }
    uint16_t control = read_u16(descriptor + 2U);
    control &= (uint16_t)~present_bit;
    control &= (uint16_t)~defaulted_bit;
    if (present & 0xFFU) control |= (uint16_t)present_bit;
    if (defaulted & 0xFFU) control |= (uint16_t)defaulted_bit;
    write_u16(descriptor + 2U, control);
    write_u64(descriptor + pointer_offset,
              (present & 0xFFU) ? acl : 0U);
    if (!driver_compat_x64_guest_range_accessible(
            guest, descriptor_address, sizeof(descriptor),
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        driver_compat_x64_guest_copy_to(
            guest, descriptor_address, descriptor, sizeof(descriptor)) != 0)
        return -1;
    *return_value = WINDOWS_STATUS_SUCCESS;
    return 0;
}

static int shim_rtl_set_dacl_security_descriptor(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)operation_context;
    if (!return_value) return -1;
    return shim_rtl_set_acl_security_descriptor(guest, return_value, 0);
}

static int shim_rtl_set_sacl_security_descriptor(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)operation_context;
    if (!return_value) return -1;
    return shim_rtl_set_acl_security_descriptor(guest, return_value, 1);
}

static int shim_rtl_create_acl(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    uint64_t acl_address = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint32_t acl_length = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDX];
    uint32_t revision = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_R8];
    uint8_t header[WINDOWS_ACL_HEADER_SIZE] = {0};
    (void)operation_context;
    if (!return_value) return -1;
    *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
    if (!acl_address || acl_length < WINDOWS_ACL_HEADER_SIZE ||
        acl_length > UINT16_MAX ||
        (revision != WINDOWS_ACL_REVISION &&
         revision != WINDOWS_ACL_REVISION_DS))
        return 0;
    if (!driver_compat_x64_guest_range_accessible(
            guest, acl_address, sizeof(header),
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        driver_compat_x64_guest_copy_to(
            guest, acl_address, header, sizeof(header)) != 0)
        return -1;
    header[0] = (uint8_t)revision;
    write_u16(header + 2U, (uint16_t)acl_length);
    if (driver_compat_x64_guest_copy_to(
            guest, acl_address, header, sizeof(header)) != 0)
        return -1;
    *return_value = WINDOWS_STATUS_SUCCESS;
    return 0;
}

static int shim_rtl_add_access_allowed_ace(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    uint64_t acl_address = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint32_t revision = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDX];
    uint32_t access_mask = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_R8];
    uint64_t sid_address = guest->gpr[DRIVER_COMPAT_X64_R9];
    uint8_t sid[WINDOWS_SID_MAX_SIZE];
    uint32_t sid_length = 0;
    uint64_t status = 0;
    (void)operation_context;
    if (!return_value) return -1;
    if (revision != WINDOWS_ACL_REVISION &&
        revision != WINDOWS_ACL_REVISION_DS) {
        *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
        return 0;
    }
    int read = windows_read_sid(guest, sid_address, sid, &sid_length);
    if (read < 0) return -1;
    if (read > 0) {
        *return_value = WINDOWS_STATUS_INVALID_SID;
        return 0;
    }
    if (windows_acl_append_ace(
            guest, acl_address, 0U, 0U, access_mask, sid, sid_length,
            &status) != 0)
        return -1;
    *return_value = status;
    return 0;
}

static int shim_rtl_add_mandatory_ace(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    uint64_t arguments[6];
    (void)operation_context;
    if (!return_value) return -1;
    for (uint32_t i = 0; i < 6U; ++i) {
        if (windows_argument(guest, i, &arguments[i]) != 0) return -1;
    }
    uint32_t revision = (uint32_t)arguments[1];
    uint32_t ace_flags = (uint32_t)arguments[2];
    uint8_t ace_type = (uint8_t)arguments[4];
    uint32_t access_mask = (uint32_t)arguments[5];
    uint8_t sid[WINDOWS_SID_MAX_SIZE];
    uint32_t sid_length = 0;
    if (revision != WINDOWS_ACL_REVISION &&
        revision != WINDOWS_ACL_REVISION_DS) {
        *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
        return 0;
    }
    int read = windows_read_sid(
        guest, arguments[3], sid, &sid_length);
    if (read < 0) return -1;
    if (read > 0) {
        *return_value = WINDOWS_STATUS_INVALID_SID;
        return 0;
    }
    if (windows_acl_append_ace(
            guest, arguments[0], ace_type, (uint8_t)ace_flags,
            access_mask, sid, sid_length, return_value) != 0)
        return -1;
    return 0;
}

static int shim_ob_set_security_object_by_pointer(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    uint64_t object = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint32_t information = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDX];
    uint64_t descriptor_address = guest->gpr[DRIVER_COMPAT_X64_R8];
    uint8_t descriptor[WINDOWS_SECURITY_DESCRIPTOR_SIZE];
    uint32_t status = 0;
    (void)operation_context;
    if (!return_value) return -1;
    *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
    if (!object || !descriptor_address ||
        (information & ~WINDOWS_SECURITY_INFORMATION_SUPPORTED))
        return 0;
    if (windows_read_security_descriptor(
            guest, descriptor_address, descriptor, 0, &status) != 0)
        return -1;
    if (status) { *return_value = status; return 0; }
    /* No host-visible object security state is mutated in this sandbox. */
    *return_value = WINDOWS_STATUS_SUCCESS;
    return 0;
}

/* Windows feature staging is deliberately presented as unavailable in this
 * NT profile. Queries and provider registrations fail before touching any
 * guest output buffer or callback pointer, so a driver can take its ordinary
 * disabled-feature path without registering host callbacks. */
static int shim_rtl_feature_configuration_unsupported(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)operation_context;
    if (!guest || !return_value) return -1;
    *return_value = WINDOWS_STATUS_NOT_SUPPORTED;
    return 0;
}

/* The compatibility VM has a stable empty feature configuration. */
static int shim_rtl_query_feature_configuration_change_stamp(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)operation_context;
    if (!guest || !return_value) return -1;
    *return_value = 0U;
    return 0;
}

/* A bounded synthetic SE_EXPORTS object for the imported SeExports pointer.
 * Null.sys uses these seven SID fields to build a device security descriptor.
 * The table is informational for the compatibility sandbox: object access is
 * still enforced by capabilities, not by these synthetic Windows SIDs. */
#define WINDOWS_SE_EXPORTS_TABLE_OFFSET 0x80U
#define WINDOWS_SE_EXPORTS_TABLE_SIZE 0x260U
#define WINDOWS_SE_EXPORTS_SID_BASE 0x300U
#define WINDOWS_SE_EXPORTS_SID_STRIDE 0x20U

_Static_assert(WINDOWS_SE_EXPORTS_TABLE_OFFSET + WINDOWS_SE_EXPORTS_TABLE_SIZE <=
                   WINDOWS_SE_EXPORTS_SID_BASE,
               "SeExports table overlaps SID data");
_Static_assert(WINDOWS_SE_EXPORTS_SID_BASE + 8U * WINDOWS_SE_EXPORTS_SID_STRIDE <=
                   DRIVER_COMPAT_WINDOWS_SE_EXPORTS_DATA_SIZE,
               "SeExports SID data exceeds the guest data slot");

typedef struct {
    uint8_t subauthority_count;
    uint64_t authority;
    uint32_t subauthorities[2];
} windows_se_exports_sid_spec_t;

typedef struct {
    uint32_t field_offset;
    uint32_t sid_index;
} windows_se_exports_field_t;

#define WINDOWS_SE_EXPORTS_COUNT(a) (sizeof(a) / sizeof((a)[0]))

static const windows_se_exports_sid_spec_t windows_se_exports_sids[] = {
    /* Everyone (S-1-1-0). */
    {1U, 1U, {0U, 0U}},
    /* NT AUTHORITY\SYSTEM (S-1-5-18). */
    {1U, 5U, {18U, 0U}},
    /* BUILTIN\Administrators (S-1-5-32-544). */
    {2U, 5U, {32U, 544U}},
    /* BUILTIN\Users (S-1-5-32-545). */
    {2U, 5U, {32U, 545U}},
    /* NT AUTHORITY\Authenticated Users (S-1-5-11). */
    {1U, 5U, {11U, 0U}},
    /* NT AUTHORITY\RESTRICTED (S-1-5-12). */
    {1U, 5U, {12U, 0U}},
    /* ALL APPLICATION PACKAGES (S-1-15-2-1). */
    {2U, 15U, {2U, 1U}},
    /* Mandatory Label\Medium Mandatory Level (S-1-16-8192). */
    {1U, 16U, {0x2000U, 0U}},
};

static const windows_se_exports_field_t windows_se_exports_fields[] = {
    {0xC0U, 0U},   /* Everyone */
    {0x108U, 1U},  /* LocalSystem */
    {0x110U, 1U},  /* LocalSystem */
    {0x158U, 4U},  /* Authenticated Users */
    {0x1E0U, 7U},  /* Mandatory Label Medium */
    {0x208U, 2U},  /* Administrators */
    {0x258U, 6U},  /* All Application Packages */
};

static void windows_se_exports_write_sid(uint8_t *slot,
                                         const windows_se_exports_sid_spec_t *spec) {
    slot[0] = 1U; /* SID revision */
    slot[1] = spec->subauthority_count;
    for (uint32_t i = 0; i < 6U; ++i)
        slot[2U + i] = (uint8_t)(spec->authority >> ((5U - i) * 8U));
    for (uint32_t i = 0; i < spec->subauthority_count; ++i)
        write_u32(slot + 8U + i * 4U, spec->subauthorities[i]);
}

static int windows_se_exports_fill(void *backing, uint32_t backing_size,
                                   uint64_t guest_base) {
    uint8_t *data = backing;
    if (!data || backing_size < DRIVER_COMPAT_WINDOWS_SE_EXPORTS_DATA_SIZE)
        return -1;
    for (uint32_t i = 0; i < backing_size; ++i) data[i] = 0;
    /* SeExports is a pointer variable: the IAT entry points at this cell,
     * whose value is the synthetic SE_EXPORTS table. */
    write_u64(data, guest_base + WINDOWS_SE_EXPORTS_TABLE_OFFSET);
    for (uint32_t i = 0; i < WINDOWS_SE_EXPORTS_COUNT(windows_se_exports_sids);
         ++i) {
        windows_se_exports_write_sid(
            data + WINDOWS_SE_EXPORTS_SID_BASE +
                i * WINDOWS_SE_EXPORTS_SID_STRIDE,
            &windows_se_exports_sids[i]);
    }
    for (uint32_t i = 0; i < WINDOWS_SE_EXPORTS_COUNT(windows_se_exports_fields);
         ++i) {
        const windows_se_exports_field_t *field =
            &windows_se_exports_fields[i];
        write_u64(data + WINDOWS_SE_EXPORTS_TABLE_OFFSET + field->field_offset,
                  guest_base + WINDOWS_SE_EXPORTS_SID_BASE +
                      (uint64_t)field->sid_index *
                          WINDOWS_SE_EXPORTS_SID_STRIDE);
    }
    return 0;
}

int driver_compat_windows_se_exports_install(
    driver_compat_x64_instance_t *instance, void *backing,
    uint32_t backing_size) {
    uint64_t guest_base = DRIVER_COMPAT_WINDOWS_DATA_GUEST_BASE +
        (uint64_t)DRIVER_COMPAT_WINDOWS_SE_EXPORTS_DATA_ID *
            DRIVER_COMPAT_WINDOWS_DATA_GUEST_STRIDE;
    if (!instance ||
        windows_se_exports_fill(backing, backing_size, guest_base) != 0)
        return -1;
    return driver_compat_x64_shared_data_region_install(
        instance, guest_base, DRIVER_COMPAT_WINDOWS_SE_EXPORTS_DATA_SIZE,
        backing, DRIVER_COMPAT_X64_MEMORY_READ);
}

static int shim_se_exports_data_unreachable(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)guest;
    (void)return_value;
    (void)operation_context;
    return -1;
}

/* Usage reporting and unregister operations have no host-side state. The
 * guest receives no host pointer, callback, or configuration data. */
static int shim_rtl_feature_usage_noop(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)operation_context;
    if (!guest || !return_value) return -1;
    *return_value = 0U;
    return 0;
}

static int shim_rtl_notify_feature_usage(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)operation_context;
    if (!guest || !return_value) return -1;
    /* This call is telemetry-only in the inspected storahci build; callers
     * ignore the status. Report success while keeping it guest-local/no-op. */
    *return_value = WINDOWS_STATUS_SUCCESS;
    return 0;
}

static int shim_ex_allocate_pool2(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)operation_context;
    uint64_t flags = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint64_t bytes = guest->gpr[DRIVER_COMPAT_X64_RDX];
    uint64_t tag_argument = guest->gpr[DRIVER_COMPAT_X64_R8];
    uint32_t required_flags = (uint32_t)flags;
    uint32_t tag = (uint32_t)tag_argument;
    uint64_t address = 0;
    int allocated;

    *return_value = 0;
    if (!bytes || !tag ||
        (required_flags != WINDOWS_POOL_FLAG_NON_PAGED &&
         required_flags != WINDOWS_POOL_FLAG_PAGED &&
         required_flags != (WINDOWS_POOL_FLAG_NON_PAGED |
                            WINDOWS_POOL_FLAG_UNINITIALIZED) &&
         required_flags != (WINDOWS_POOL_FLAG_PAGED |
                            WINDOWS_POOL_FLAG_UNINITIALIZED)))
        return 0;

    allocated = driver_compat_x64_guest_heap_alloc_tagged(
        guest, bytes, tag, &address);
    if (allocated < 0) return -1;
    if (allocated == 0) *return_value = address;
    return 0;
}

static int shim_ex_allocate_pool_with_tag(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)operation_context;
    uint64_t type_argument = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint64_t bytes = guest->gpr[DRIVER_COMPAT_X64_RDX];
    uint64_t tag_argument = guest->gpr[DRIVER_COMPAT_X64_R8];
    uint32_t pool_type = (uint32_t)type_argument;
    uint32_t tag = (uint32_t)tag_argument;
    uint64_t address = 0;
    int allocated;

    *return_value = 0;
    if (!bytes || !tag)
        return 0;
    pool_type &= ~WINDOWS_POOL_COLD_ALLOCATION;
    if (pool_type != WINDOWS_POOL_TYPE_NON_PAGED &&
        pool_type != WINDOWS_POOL_TYPE_PAGED &&
        pool_type != WINDOWS_POOL_TYPE_NON_PAGED_NX)
        return 0;

    allocated = driver_compat_x64_guest_heap_alloc_tagged(
        guest, bytes, tag, &address);
    if (allocated < 0) return -1;
    if (allocated == 0) *return_value = address;
    return 0;
}

static int shim_ex_allocate_pool(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)operation_context;
    uint32_t pool_type =
        (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint64_t bytes = guest->gpr[DRIVER_COMPAT_X64_RDX];
    uint64_t address = 0;
    int allocated;

    *return_value = 0;
    pool_type &= ~WINDOWS_POOL_COLD_ALLOCATION;
    if (!bytes || (pool_type != WINDOWS_POOL_TYPE_NON_PAGED &&
                   pool_type != WINDOWS_POOL_TYPE_PAGED &&
                   pool_type != WINDOWS_POOL_TYPE_NON_PAGED_NX))
        return 0;

    allocated = driver_compat_x64_guest_heap_alloc(
        guest, bytes, &address);
    if (allocated < 0) return -1;
    if (allocated == 0) *return_value = address;
    return 0;
}

static int windows_storport_pool_allocation_find(
    const driver_compat_windows_driver_context_t *context,
    uint64_t guest_address, uint32_t *index_out) {
    if (!context || !guest_address ||
        context->storport_pool_allocation_count >
            DRIVER_COMPAT_WINDOWS_STORPORT_POOL_MAX)
        return 0;
    for (uint32_t i = 0; i < context->storport_pool_allocation_count; ++i) {
        if (context->storport_pool_allocations[i] == guest_address) {
            if (index_out) *index_out = i;
            return 1;
        }
    }
    return 0;
}

static int windows_storport_pool_allocation_record(
    driver_compat_windows_driver_context_t *context, uint64_t guest_address) {
    if (!context || !guest_address || guest_address > UINT32_MAX ||
        context->storport_pool_allocation_count >=
            DRIVER_COMPAT_WINDOWS_STORPORT_POOL_MAX ||
        windows_storport_pool_allocation_find(context, guest_address, 0))
        return -1;
    context->storport_pool_allocations[
        context->storport_pool_allocation_count++] = guest_address;
    return 0;
}

static int windows_storport_pool_allocation_remove(
    driver_compat_windows_driver_context_t *context, uint32_t index) {
    if (!context || index >= context->storport_pool_allocation_count ||
        context->storport_pool_allocation_count >
            DRIVER_COMPAT_WINDOWS_STORPORT_POOL_MAX)
        return -1;
    for (uint32_t i = index + 1U;
         i < context->storport_pool_allocation_count; ++i)
        context->storport_pool_allocations[i - 1U] =
            context->storport_pool_allocations[i];
    context->storport_pool_allocations[
        --context->storport_pool_allocation_count] = 0U;
    return 0;
}

static int windows_mdl_is_pool_block(
    const driver_compat_x64_instance_t *guest, uint64_t address) {
    if (!guest || !address || address > UINT32_MAX ||
        guest->heap_allocation_count > DRIVER_COMPAT_X64_HEAP_ALLOCATION_MAX)
        return 0;
    for (uint32_t i = 0; i < guest->heap_allocation_count; ++i) {
        if (guest->heap_allocations[i].guest_offset == (uint32_t)address &&
            guest->heap_allocations[i].allocation_tag == WINDOWS_MDL_POOL_TAG)
            return 1;
    }
    return 0;
}

static int shim_ex_free_pool_with_tag(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    uint64_t address = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint64_t tag_argument = guest->gpr[DRIVER_COMPAT_X64_RDX];
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    *return_value = 0;
    if (windows_mdl_is_pool_block(guest, address))
        return -1;
    if (context && windows_storport_pool_allocation_find(
                       context, address, 0))
        return -1;
    if (!address) return 0;
    if (context && (address == context->bus_driver_object ||
                    address == context->physical_device_object ||
                    address == context->attached_device_object))
        return -1;
    if (context && context->driver_object &&
        windows_driver_owns_device(
            guest, context->driver_object, address, 0) != 0)
        return -1;
    /* A zero tag is accepted as an untagged free, matching callers that
     * pass zero through ExFreePoolWithTag. Nonzero tags still must match the
     * allocation's recorded tag. */
    if (!(uint32_t)tag_argument)
        return driver_compat_x64_guest_heap_free(guest, address);
    return driver_compat_x64_guest_heap_free_tagged(
        guest, address, (uint32_t)tag_argument);
}

/* RtlFreeUnicodeString (VOID, PASSIVE_LEVEL): frees only a proven live guest
 * pool block base recorded in the host-owned heap_allocations table. Stack,
 * static, interior, foreign and stale pointers fail closed via -1 hostcall
 * rejection BEFORE any pool or UNICODE_STRING mutation. Length/MaximumLength
 * are never used to read Buffer. On success Buffer block is freed and the
 * 16-byte UNICODE_STRING is cleared to {0, 0, NULL} per Windows semantics. */
static int shim_rtl_free_unicode_string(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context;
    uint64_t us_addr, buffer = 0;
    uint8_t us_bytes[16];

    if (!guest || !return_value) return -1;
    *return_value = 0U;
    context = windows_call_driver_context(operation_context);
    if (!context || context->current_irql != 0U) return -1;

    us_addr = guest->gpr[DRIVER_COMPAT_X64_RCX];
    if (!us_addr || (us_addr & 1U) || us_addr > UINT64_MAX - 16U ||
        !driver_compat_x64_guest_range_accessible(
            guest, us_addr, sizeof(us_bytes), DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_range_accessible(
            guest, us_addr, sizeof(us_bytes), DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        driver_compat_x64_guest_copy_from(guest, us_addr, us_bytes,
                                          sizeof(us_bytes)) != 0)
        return -1;

    buffer = read_u64(us_bytes + 8U);
    if (!buffer) {
        uint8_t zero_us[16] = {0};
        return driver_compat_x64_guest_copy_to(guest, us_addr, zero_us,
                                               sizeof(zero_us)) == 0 ? 0 : -1;
    }

    if (windows_storport_pool_allocation_find(context, buffer, 0))
        return -1;
    if (buffer == context->bus_driver_object ||
        buffer == context->physical_device_object ||
        buffer == context->attached_device_object)
        return -1;
    if (context->driver_object &&
        windows_driver_owns_device(guest, context->driver_object, buffer, 0) != 0)
        return -1;

    if (buffer > UINT32_MAX ||
        guest->heap_allocation_count > DRIVER_COMPAT_X64_HEAP_ALLOCATION_MAX)
        return -1;
    uint32_t found_index = guest->heap_allocation_count;
    for (uint32_t i = 0; i < guest->heap_allocation_count; ++i) {
        if (guest->heap_allocations[i].guest_offset == (uint32_t)buffer) {
            found_index = i;
            break;
        }
    }
    if (found_index >= guest->heap_allocation_count) return -1;

    uint64_t block_start = guest->heap_allocations[found_index].guest_offset;
    uint64_t block_end = block_start + guest->heap_allocations[found_index].size;
    if (us_addr < block_end && (us_addr + 16U) > block_start) return -1;

    int freed = driver_compat_x64_guest_heap_free(guest, buffer);
    if (freed != 0) return -1;

    uint8_t zero_us[16] = {0};
    return driver_compat_x64_guest_copy_to(guest, us_addr, zero_us,
                                           sizeof(zero_us)) == 0 ? 0 : -1;
}

static int shim_ex_free_pool(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    uint64_t address = guest->gpr[DRIVER_COMPAT_X64_RCX];
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    *return_value = 0;
    if (windows_mdl_is_pool_block(guest, address))
        return -1;
    if (context && windows_storport_pool_allocation_find(
                       context, address, 0))
        return -1;
    if (context && (address == context->bus_driver_object ||
                    address == context->physical_device_object ||
                    address == context->attached_device_object))
        return -1;
    if (context && context->driver_object &&
        windows_driver_owns_device(
            guest, context->driver_object, address, 0) != 0)
        return -1;
    return driver_compat_x64_guest_heap_free(
        guest, address);
}

static int read_guest_device_prefix(
    const driver_compat_x64_instance_t *guest, uint64_t address,
    windows_guest_device_object_prefix_t *prefix_out) {
    if (!prefix_out ||
        !driver_compat_x64_guest_range_accessible(
            guest, address, WINDOWS_DEVICE_OBJECT_PREFIX_SIZE,
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(
            guest, address, prefix_out,
            WINDOWS_DEVICE_OBJECT_PREFIX_SIZE) != 0)
        return -1;
    return 0;
}

static int read_guest_driver_prefix(
    const driver_compat_x64_instance_t *guest, uint64_t address,
    windows_guest_driver_object_prefix_t *prefix_out) {
    if (!prefix_out ||
        !driver_compat_x64_guest_range_accessible(
            guest, address, sizeof(*prefix_out),
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(
            guest, address, prefix_out, sizeof(*prefix_out)) != 0)
        return -1;
    return 0;
}

int driver_compat_windows_shim_prepare_physical_device(
    driver_compat_windows_shim_binding_t *binding,
    driver_compat_x64_instance_t *guest, uint64_t *physical_device_out) {
    driver_compat_windows_driver_context_t *context;
    windows_guest_driver_object_prefix_t driver_prefix;
    uint8_t bus_object[WINDOWS_DRIVER_OBJECT_SIZE] = {0};
    uint8_t physical_device[WINDOWS_DEVICE_OBJECT_SIZE] = {0};
    uint64_t bus_object_address = 0;
    uint64_t physical_device_address = 0;
    int bus_allocated = 0;
    int pdo_allocated = 0;
    int result = -1;

    if (!binding || !guest || !physical_device_out ||
        !driver_compat_windows_shim_binding_validate(binding) ||
        binding->profile_id !=
            DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2 ||
        guest->state != DRIVER_COMPAT_X64_HALTED ||
        !(context = binding->driver_context) ||
        !windows_driver_context_valid(context) ||
        /* Hardware-free PnP is allowed only when no MMIO/DMA resource state exists. */
        (context->device_cap_handle >= CAP_HANDLE_LIMIT &&
         (context->mmio_cap_handle < CAP_HANDLE_LIMIT ||
          context->bar_index != UINT32_MAX || context->mmio_pages ||
          context->bar_offset_pages || context->physical_base ||
          context->dma_page_quota || context->active_mapping_count)) ||
        !context->driver_object || context->bus_driver_object ||
        context->physical_device_object || context->lower_device_object ||
        context->attached_device_object ||
        host_ranges_overlap(physical_device_out, sizeof(*physical_device_out),
                            binding, sizeof(*binding)) ||
        host_ranges_overlap(physical_device_out, sizeof(*physical_device_out),
                            context, sizeof(*context)) ||
        host_ranges_overlap(physical_device_out, sizeof(*physical_device_out),
                            guest, sizeof(*guest)) ||
        host_ranges_overlap(physical_device_out, sizeof(*physical_device_out),
                            guest->external_guest_memory,
                            guest->external_guest_memory_capacity) ||
        host_ranges_overlap(physical_device_out, sizeof(*physical_device_out),
                            guest->external_instruction_boundaries,
                            guest->external_instruction_boundary_capacity) ||
        read_guest_driver_prefix(guest, context->driver_object,
                                 &driver_prefix) != 0 ||
        driver_prefix.type != WINDOWS_IO_TYPE_DRIVER ||
        driver_prefix.size != WINDOWS_DRIVER_OBJECT_SIZE)
        return -1;

    *physical_device_out = 0;
    if (driver_compat_x64_guest_heap_alloc_tagged_quiescent(
            guest, sizeof(bus_object), WINDOWS_SYNTHETIC_BUS_POOL_TAG,
            &bus_object_address) != 0)
        goto cleanup;
    bus_allocated = 1;
    if (driver_compat_x64_guest_heap_alloc_tagged_quiescent(
            guest, sizeof(physical_device), WINDOWS_SYNTHETIC_PDO_POOL_TAG,
            &physical_device_address) != 0)
        goto cleanup;
    pdo_allocated = 1;
    if ((bus_object_address & 7U) || (physical_device_address & 7U) ||
        bus_object_address > UINT32_MAX - sizeof(bus_object) ||
        physical_device_address > UINT32_MAX - sizeof(physical_device) ||
        guest_ranges_overlap(bus_object_address, sizeof(bus_object),
                             physical_device_address,
                             sizeof(physical_device)))
        goto cleanup;

    write_u16(bus_object, WINDOWS_IO_TYPE_DRIVER);
    write_u16(bus_object + 2U, WINDOWS_DRIVER_OBJECT_SIZE);
    write_u64(bus_object + WINDOWS_DRIVER_OBJECT_DEVICE_OFFSET,
              physical_device_address);

    write_u16(physical_device, WINDOWS_IO_TYPE_DEVICE);
    write_u16(physical_device + 2U, WINDOWS_DEVICE_OBJECT_SIZE);
    write_u64(physical_device + 8U, bus_object_address);
    write_u32(physical_device + WINDOWS_DEVICE_OBJECT_TYPE_OFFSET,
              WINDOWS_DEVICE_TYPE_UNKNOWN);
    physical_device[WINDOWS_DEVICE_OBJECT_STACK_SIZE_OFFSET] = 1U;

    if (!driver_compat_x64_guest_range_accessible(
            guest, bus_object_address, sizeof(bus_object),
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        !driver_compat_x64_guest_range_accessible(
            guest, physical_device_address, sizeof(physical_device),
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        driver_compat_x64_guest_copy_to(
            guest, bus_object_address, bus_object, sizeof(bus_object)) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, physical_device_address, physical_device,
            sizeof(physical_device)) != 0)
        goto cleanup;

    context->bus_driver_object = bus_object_address;
    context->physical_device_object = physical_device_address;
    *physical_device_out = physical_device_address;
    result = 0;

cleanup:
    if (result != 0) {
        if (pdo_allocated)
            (void)driver_compat_x64_guest_heap_free_tagged_quiescent(
                guest, physical_device_address,
                WINDOWS_SYNTHETIC_PDO_POOL_TAG);
        if (bus_allocated)
            (void)driver_compat_x64_guest_heap_free_tagged_quiescent(
                guest, bus_object_address, WINDOWS_SYNTHETIC_BUS_POOL_TAG);
    }
    return result;
}

static int windows_pnp_resource_lists(
    const driver_compat_windows_driver_context_t *context,
    uint8_t raw[WINDOWS_CM_RESOURCE_LIST_SIZE],
    uint8_t translated[WINDOWS_CM_RESOURCE_LIST_SIZE]) {
    kernel_device_info_t info = {0};
    const kernel_device_bar_info_t *bar;
    uint64_t offset_bytes, mapping_bytes;
    uint16_t resource_flags = WINDOWS_CM_RESOURCE_MEMORY_BAR;
    if (!windows_driver_context_valid(context)) return -1;
    /* A hardware-free software PnP PDO has no resources to report. */
    if (context->device_cap_handle >= CAP_HANDLE_LIMIT) {
        if (context->mmio_cap_handle < CAP_HANDLE_LIMIT ||
            context->bar_index != UINT32_MAX || context->mmio_pages ||
            context->bar_offset_pages || context->physical_base ||
            context->dma_page_quota || context->active_mapping_count)
            return -1;
        for (uint32_t i = 0; i < WINDOWS_CM_RESOURCE_LIST_SIZE; ++i) {
            raw[i] = 0U;
            translated[i] = 0U;
        }
        return 0;
    }
    if (context->mmio_cap_handle >= CAP_HANDLE_LIMIT ||
        context->bar_index >= 6U || !context->mmio_pages ||
        context->mmio_pages > 4096U ||
        driver_pci_get_info(context->device_cap_handle, &info) != 0)
        return -1;
    bar = &info.bars[context->bar_index];
    offset_bytes = (uint64_t)context->bar_offset_pages *
                   DRIVER_COMPAT_WINDOWS_MMIO_PAGE_SIZE;
    mapping_bytes = (uint64_t)context->mmio_pages *
                    DRIVER_COMPAT_WINDOWS_MMIO_PAGE_SIZE;
    if (!(bar->flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (bar->flags & KERNEL_DEVICE_BAR_IO) ||
        (bar->base & (DRIVER_COMPAT_WINDOWS_MMIO_PAGE_SIZE - 1U)) ||
        bar->base > UINT64_MAX - offset_bytes ||
        offset_bytes > bar->size || mapping_bytes > bar->size - offset_bytes ||
        context->physical_base != bar->base + offset_bytes ||
        mapping_bytes > UINT32_MAX)
        return -1;
    if (bar->flags & KERNEL_DEVICE_BAR_PREFETCHABLE)
        resource_flags |= WINDOWS_CM_RESOURCE_MEMORY_PREFETCHABLE;
    for (uint32_t pass = 0; pass < 2U; ++pass) {
        uint8_t *list = pass ? translated : raw;
        for (uint32_t i = 0; i < WINDOWS_CM_RESOURCE_LIST_SIZE; ++i)
            list[i] = 0;
        write_u32(list, 1U); /* CM_RESOURCE_LIST.Count */
        write_u32(list + 4U, WINDOWS_INTERFACE_TYPE_PCI);
        write_u32(list + 8U, info.bus);
        write_u16(list + 12U, 1U); /* CM_PARTIAL_RESOURCE_LIST.Version */
        write_u16(list + 14U, 1U); /* Revision */
        write_u32(list + 16U, 1U); /* PartialResourceList.Count */
        list[20U] = WINDOWS_CM_RESOURCE_TYPE_MEMORY;
        list[21U] = WINDOWS_CM_RESOURCE_SHARE_EXCLUSIVE;
        write_u16(list + 22U, resource_flags);
        write_u64(list + 24U, context->physical_base);
        write_u32(list + 32U, (uint32_t)mapping_bytes);
    }
    return 0;
}

int driver_compat_windows_shim_prepare_pnp_start_request(
    const driver_compat_windows_shim_binding_t *binding,
    const driver_compat_x64_instance_t *guest, uint64_t fdo_address,
    uint64_t irp_address) {
    const driver_compat_windows_driver_context_t *context;
    uint8_t packet[WINDOWS_PNP_START_PACKET_SIZE] = {0};
    uint8_t raw[WINDOWS_CM_RESOURCE_LIST_SIZE];
    uint8_t translated[WINDOWS_CM_RESOURCE_LIST_SIZE];
    uint64_t stack_base, fdo_stack, raw_address, translated_address;
    if (!driver_compat_windows_shim_binding_validate(binding) || !guest ||
        guest->state != DRIVER_COMPAT_X64_HALTED || !fdo_address ||
        !irp_address ||
        binding->profile_id !=
            DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2 ||
        !(context = binding->driver_context) ||
        context->pnp_started != 2U ||
        fdo_address != context->attached_device_object ||
        !context->physical_device_object ||
        context->lower_device_object != context->physical_device_object ||
        !context->bus_driver_object ||
        irp_address > UINT64_MAX - sizeof(packet) ||
        guest_ranges_overlap(irp_address, sizeof(packet),
                             context->driver_object,
                             WINDOWS_DRIVER_OBJECT_SIZE) ||
        guest_ranges_overlap(irp_address, sizeof(packet),
                             context->bus_driver_object,
                             WINDOWS_DRIVER_OBJECT_SIZE) ||
        guest_ranges_overlap(irp_address, sizeof(packet),
                             context->physical_device_object,
                             WINDOWS_DEVICE_OBJECT_SIZE) ||
        guest_ranges_overlap(irp_address, sizeof(packet), fdo_address,
                             WINDOWS_DEVICE_OBJECT_SIZE) ||
        windows_pnp_resource_lists(context, raw, translated) != 0)
        return -1;
    stack_base = irp_address + WINDOWS_IRP_SIZE;
    fdo_stack = stack_base + WINDOWS_IO_STACK_LOCATION_SIZE;
    raw_address = irp_address + WINDOWS_IRP_SIZE +
                  WINDOWS_IO_STACK_TOTAL_SIZE;
    translated_address = raw_address + WINDOWS_CM_RESOURCE_LIST_SIZE;
    write_u16(packet, WINDOWS_IRP_TYPE);
    write_u16(packet + 2U, WINDOWS_IRP_SIZE);
    write_u64(packet + WINDOWS_IRP_SYSTEM_BUFFER_OFFSET, 0U);
    write_u32(packet + WINDOWS_IRP_IO_STATUS_OFFSET, WINDOWS_STATUS_SUCCESS);
    packet[WINDOWS_IRP_REQUESTOR_MODE_OFFSET] = 0U; /* KernelMode */
    packet[WINDOWS_IRP_STACK_COUNT_OFFSET] = WINDOWS_IO_STACK_SLOTS;
    packet[WINDOWS_IRP_CURRENT_LOCATION_OFFSET] = WINDOWS_IO_STACK_SLOTS;
    write_u64(packet + WINDOWS_IRP_CURRENT_STACK_OFFSET, fdo_stack);
    for (uint32_t index = 0; index < WINDOWS_IO_STACK_SLOTS; ++index) {
        uint8_t *stack = packet + WINDOWS_IRP_SIZE +
                         index * WINDOWS_IO_STACK_LOCATION_SIZE;
        uint64_t device = index ? fdo_address
                                : context->physical_device_object;
        stack[WINDOWS_IO_STACK_MAJOR_OFFSET] = WINDOWS_IRP_MJ_PNP;
        stack[WINDOWS_IO_STACK_MAJOR_OFFSET + 1U] =
            WINDOWS_IRP_MN_START_DEVICE;
        write_u64(stack + WINDOWS_IO_STACK_DEVICE_OFFSET, device);
        write_u64(stack + WINDOWS_IO_STACK_PARAMETERS_OFFSET, raw_address);
        write_u64(stack + WINDOWS_IO_STACK_PARAMETERS_OFFSET + 8U,
                  translated_address);
    }
    for (uint32_t i = 0; i < sizeof(raw); ++i) {
        packet[WINDOWS_IRP_SIZE + WINDOWS_IO_STACK_TOTAL_SIZE + i] = raw[i];
        packet[WINDOWS_IRP_SIZE + WINDOWS_IO_STACK_TOTAL_SIZE +
               sizeof(raw) + i] = translated[i];
    }
    if (!driver_compat_x64_guest_range_accessible(
            guest, irp_address, sizeof(packet),
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        driver_compat_x64_guest_copy_to(guest, irp_address, packet,
                                        sizeof(packet)) != 0)
        return -1;
    return 0;
}

int driver_compat_windows_shim_prepare_pnp_remove_request(
    const driver_compat_windows_shim_binding_t *binding,
    const driver_compat_x64_instance_t *guest, uint64_t fdo_address,
    uint64_t irp_address) {
    const driver_compat_windows_driver_context_t *context;
    uint8_t packet[WINDOWS_PNP_START_PACKET_SIZE] = {0};
    uint64_t stack_base, fdo_stack;
    if (!driver_compat_windows_shim_binding_validate(binding) || !guest ||
        guest->state != DRIVER_COMPAT_X64_HALTED || !fdo_address ||
        !irp_address ||
        binding->profile_id !=
            DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2 ||
        !(context = binding->driver_context) ||
        context->pnp_started != 3U ||
        fdo_address != context->attached_device_object ||
        !context->physical_device_object ||
        context->lower_device_object != context->physical_device_object ||
        !context->bus_driver_object ||
        irp_address > UINT64_MAX - sizeof(packet) ||
        guest_ranges_overlap(irp_address, sizeof(packet),
                             context->driver_object,
                             WINDOWS_DRIVER_OBJECT_SIZE) ||
        guest_ranges_overlap(irp_address, sizeof(packet),
                             context->bus_driver_object,
                             WINDOWS_DRIVER_OBJECT_SIZE) ||
        guest_ranges_overlap(irp_address, sizeof(packet),
                             context->physical_device_object,
                             WINDOWS_DEVICE_OBJECT_SIZE) ||
        guest_ranges_overlap(irp_address, sizeof(packet), fdo_address,
                             WINDOWS_DEVICE_OBJECT_SIZE) ||
        !driver_compat_x64_guest_range_accessible(
            guest, irp_address, sizeof(packet),
            DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;
    stack_base = irp_address + WINDOWS_IRP_SIZE;
    fdo_stack = stack_base + WINDOWS_IO_STACK_LOCATION_SIZE;
    write_u16(packet, WINDOWS_IRP_TYPE);
    write_u16(packet + 2U, WINDOWS_IRP_SIZE);
    write_u32(packet + WINDOWS_IRP_IO_STATUS_OFFSET, WINDOWS_STATUS_SUCCESS);
    packet[WINDOWS_IRP_REQUESTOR_MODE_OFFSET] = 0U; /* KernelMode */
    packet[WINDOWS_IRP_STACK_COUNT_OFFSET] = WINDOWS_IO_STACK_SLOTS;
    packet[WINDOWS_IRP_CURRENT_LOCATION_OFFSET] = WINDOWS_IO_STACK_SLOTS;
    write_u64(packet + WINDOWS_IRP_CURRENT_STACK_OFFSET, fdo_stack);
    for (uint32_t index = 0; index < WINDOWS_IO_STACK_SLOTS; ++index) {
        uint8_t *stack = packet + WINDOWS_IRP_SIZE +
                         index * WINDOWS_IO_STACK_LOCATION_SIZE;
        uint64_t device = index ? fdo_address
                                : context->physical_device_object;
        stack[WINDOWS_IO_STACK_MAJOR_OFFSET] = WINDOWS_IRP_MJ_PNP;
        stack[WINDOWS_IO_STACK_MAJOR_OFFSET + 1U] =
            DRIVER_COMPAT_WINDOWS_PNP_MINOR_REMOVE_DEVICE;
        write_u64(stack + WINDOWS_IO_STACK_DEVICE_OFFSET, device);
    }
    return driver_compat_x64_guest_copy_to(
        guest, irp_address, packet, sizeof(packet));
}

static int windows_driver_owns_device(
    const driver_compat_x64_instance_t *guest, uint64_t driver_object,
    uint64_t wanted, windows_guest_device_object_prefix_t *wanted_prefix) {
    uint64_t visited[WINDOWS_DRIVER_DEVICE_LIMIT];
    windows_guest_driver_object_prefix_t driver_prefix;
    uint64_t current;
    uint32_t count = 0;
    if (!guest || !driver_object || !wanted ||
        read_guest_driver_prefix(guest, driver_object, &driver_prefix) != 0 ||
        driver_prefix.type != WINDOWS_IO_TYPE_DRIVER ||
        driver_prefix.size != WINDOWS_DRIVER_OBJECT_SIZE)
        return -1;
    current = driver_prefix.device_object;
    while (current && count < WINDOWS_DRIVER_DEVICE_LIMIT) {
        windows_guest_device_object_prefix_t prefix;
        if ((current & 7U) || current > UINT32_MAX -
                WINDOWS_DEVICE_OBJECT_PREFIX_SIZE ||
            read_guest_device_prefix(guest, current, &prefix) != 0 ||
            prefix.type != WINDOWS_IO_TYPE_DEVICE ||
            prefix.size != WINDOWS_DEVICE_OBJECT_SIZE ||
            prefix.driver_object != driver_object)
            return -1;
        for (uint32_t i = 0; i < count; ++i)
            if (visited[i] == current) return -1;
        visited[count++] = current;
        if (current == wanted) {
            if (wanted_prefix) *wanted_prefix = prefix;
            return 1;
        }
        current = prefix.next_device;
    }
    return current ? -1 : 0;
}

static int shim_io_attach_device_to_device_stack(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t source, target;
    windows_guest_device_object_prefix_t source_prefix, target_prefix;
    uint8_t stack_size;
    int owned;

    if (!guest || !return_value || !context) return -1;
    source = guest->gpr[DRIVER_COMPAT_X64_RCX];
    target = guest->gpr[DRIVER_COMPAT_X64_RDX];
    *return_value = 0;
    if (!context->driver_object ||
        target != context->physical_device_object || !source ||
        context->lower_device_object || context->attached_device_object)
        return 0;
    if (read_guest_device_prefix(guest, target, &target_prefix) != 0 ||
        target_prefix.type != WINDOWS_IO_TYPE_DEVICE ||
        target_prefix.size != WINDOWS_DEVICE_OBJECT_SIZE ||
        target_prefix.driver_object != context->bus_driver_object ||
        target_prefix.attached_device || target_prefix.stack_size != 1)
        return -1;
    owned = windows_driver_owns_device(
        guest, context->driver_object, source, &source_prefix);
    if (owned != 1 || source == target || source_prefix.attached_device ||
        source_prefix.stack_size <= 0 || source_prefix.stack_size >= 127 ||
        !driver_compat_x64_guest_range_accessible(
            guest, source + WINDOWS_DEVICE_OBJECT_ATTACHED_DEVICE_OFFSET,
            sizeof(uint64_t),
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        !driver_compat_x64_guest_range_accessible(
            guest, target + WINDOWS_DEVICE_OBJECT_ATTACHED_DEVICE_OFFSET,
            sizeof(uint64_t),
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        !driver_compat_x64_guest_range_accessible(
            guest, source + WINDOWS_DEVICE_OBJECT_STACK_SIZE_OFFSET,
            sizeof(stack_size), DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;

    stack_size = (uint8_t)(target_prefix.stack_size + 1);
    if (write_guest_u64(
            guest, target + WINDOWS_DEVICE_OBJECT_ATTACHED_DEVICE_OFFSET,
            source) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, source + WINDOWS_DEVICE_OBJECT_STACK_SIZE_OFFSET,
            &stack_size, sizeof(stack_size)) != 0)
        return -1;
    context->lower_device_object = target;
    context->attached_device_object = source;
    *return_value = target;
    return 0;
}

static int shim_io_detach_device(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t lower;
    uint64_t attached;
    windows_guest_device_object_prefix_t lower_prefix, attached_prefix;
    uint64_t zero = 0;
    uint8_t stack_size = 1U;
    if (!guest || !return_value || !context) return -1;
    lower = guest->gpr[DRIVER_COMPAT_X64_RCX];
    *return_value = 0;
    attached = context->attached_device_object;
    if (!lower || lower != context->lower_device_object ||
        lower != context->physical_device_object || !attached ||
        context->attached_device_reference_count)
        return -1;
    if (read_guest_device_prefix(guest, lower, &lower_prefix) != 0 ||
        read_guest_device_prefix(guest, attached, &attached_prefix) != 0 ||
        lower_prefix.attached_device != attached ||
        attached_prefix.attached_device ||
        attached_prefix.driver_object != context->driver_object ||
        windows_driver_owns_device(guest, context->driver_object,
                                  attached, 0) != 1 ||
        !driver_compat_x64_guest_range_accessible(
            guest, lower + WINDOWS_DEVICE_OBJECT_ATTACHED_DEVICE_OFFSET,
            sizeof(zero),
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        !driver_compat_x64_guest_range_accessible(
            guest, attached + WINDOWS_DEVICE_OBJECT_STACK_SIZE_OFFSET,
            sizeof(stack_size), DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;
    if (write_guest_u64(
            guest, lower + WINDOWS_DEVICE_OBJECT_ATTACHED_DEVICE_OFFSET,
            zero) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, attached + WINDOWS_DEVICE_OBJECT_STACK_SIZE_OFFSET,
            &stack_size, sizeof(stack_size)) != 0)
        return -1;
    context->lower_device_object = 0;
    context->attached_device_object = 0;
    return 0;
}

static int shim_io_get_attached_device_reference(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t input = guest ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0U;
    uint64_t current;
    uint64_t visited[2] = {0U, 0U};
    uint32_t visited_count = 0U;
    windows_guest_device_object_prefix_t pdo, fdo, current_prefix;

    if (!guest || !return_value || !context)
        return -1;
    if (context->current_irql > DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL ||
        (context->pnp_started != 1U && context->pnp_started != 2U) ||
        !context->driver_object || !context->bus_driver_object ||
        !context->physical_device_object || !context->attached_device_object ||
        context->lower_device_object != context->physical_device_object ||
        context->attached_device_reference_count >= INT32_MAX - 1U ||
        (input != context->physical_device_object &&
         input != context->attached_device_object))
        return -1;
    if (read_guest_device_prefix(
            guest, context->physical_device_object, &pdo) != 0 ||
        pdo.type != WINDOWS_IO_TYPE_DEVICE ||
        pdo.size != WINDOWS_DEVICE_OBJECT_SIZE ||
        pdo.driver_object != context->bus_driver_object ||
        pdo.attached_device != context->attached_device_object)
        return -1;
    if (read_guest_device_prefix(
            guest, context->attached_device_object, &fdo) != 0 ||
        fdo.type != WINDOWS_IO_TYPE_DEVICE ||
        fdo.size != WINDOWS_DEVICE_OBJECT_SIZE ||
        fdo.driver_object != context->driver_object || fdo.attached_device)
        return -1;
    if (windows_driver_owns_device(
            guest, context->driver_object, context->attached_device_object,
            0) != 1)
        return -1;

    current = input;
    while (current) {
        if (visited_count >= sizeof(visited) / sizeof(visited[0]) ||
            (current & 7U) || current > UINT32_MAX -
                WINDOWS_DEVICE_OBJECT_SIZE ||
            !driver_compat_x64_guest_range_accessible(
                guest, current, WINDOWS_DEVICE_OBJECT_SIZE,
                DRIVER_COMPAT_X64_MEMORY_READ) ||
            read_guest_device_prefix(guest, current, &current_prefix) != 0 ||
            current_prefix.type != WINDOWS_IO_TYPE_DEVICE ||
            current_prefix.size != WINDOWS_DEVICE_OBJECT_SIZE)
            return -1;
        for (uint32_t i = 0; i < visited_count; ++i)
            if (visited[i] == current) return -1;
        visited[visited_count++] = current;
        if (current == context->physical_device_object) {
            if (current_prefix.driver_object != context->bus_driver_object ||
                current_prefix.attached_device !=
                    context->attached_device_object)
                return -1;
        } else if (current == context->attached_device_object) {
            if (current_prefix.driver_object != context->driver_object ||
                current_prefix.attached_device)
                return -1;
        } else {
            return -1;
        }
        if (!current_prefix.attached_device) break;
        current = current_prefix.attached_device;
    }
    if (!visited_count || current != context->attached_device_object)
        return -1;
    /* Object-manager pointer references are trusted runner state. The
     * DEVICE_OBJECT.ReferenceCount field is an I/O-manager open-handle count
     * and must not be used as the ObReferenceObject ledger. */
    context->attached_device_reference_count++;
    *return_value = current;
    return 0;
}

static int shim_obf_dereference_object(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t object = guest ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0U;
    windows_guest_device_object_prefix_t device;

    if (!guest || !return_value || !context || !object ||
        context->current_irql > DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL ||
        (context->pnp_started != 1U && context->pnp_started != 2U &&
         context->pnp_started != 3U) ||
        object != context->attached_device_object ||
        !context->attached_device_reference_count ||
        read_guest_device_prefix(guest, object, &device) != 0 ||
        device.type != WINDOWS_IO_TYPE_DEVICE ||
        device.size != WINDOWS_DEVICE_OBJECT_SIZE ||
        device.driver_object != context->driver_object ||
        windows_driver_owns_device(
            guest, context->driver_object, object, 0) != 1)
        return -1;

    /* The base device-owner reference is implicit and never consumed here.
     * Only references returned by IoGetAttachedDeviceReference are eligible. */
    context->attached_device_reference_count--;
    *return_value = 0U;
    return 0;
}

static int windows_irp_allocation_slot(
    const driver_compat_windows_driver_context_t *context,
    uint64_t guest_address, uint32_t *slot_out) {
    if (!context || !guest_address) return 0;
    for (uint32_t i = 0;
         i < DRIVER_COMPAT_WINDOWS_IRP_ALLOCATION_MAX; ++i) {
        if (context->irp_allocations[i] == guest_address) {
            if (slot_out) *slot_out = i;
            return 1;
        }
    }
    return 0;
}

static int shim_io_allocate_irp(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t allocation_address = 0U;
    uint8_t packet[WINDOWS_IRP_SIZE +
                   2U * WINDOWS_IO_STACK_LOCATION_SIZE] = {0};
    uint8_t stack_count = guest
        ? (uint8_t)guest->gpr[DRIVER_COMPAT_X64_RCX] : 0U;
    uint64_t quota_argument = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RDX] : UINT64_MAX;
    uint32_t free_slot = DRIVER_COMPAT_WINDOWS_IRP_ALLOCATION_MAX;
    int allocation_result;

    if (!guest || !return_value || !context ||
        (context->pnp_started != 1U && context->pnp_started != 2U) ||
        context->current_irql > DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL)
        return -1;
    *return_value = 0U;

    /* This WMIACPI callsite passes the attached FDO's StackSize (2) and
     * ChargeQuota=FALSE. Other stack shapes and quota semantics stay closed. */
    if (stack_count != 2U || quota_argument != 0U) return 0;
    for (uint32_t i = 0;
         i < DRIVER_COMPAT_WINDOWS_IRP_ALLOCATION_MAX; ++i) {
        if (!context->irp_allocations[i]) {
            free_slot = i;
            break;
        }
    }
    if (free_slot == DRIVER_COMPAT_WINDOWS_IRP_ALLOCATION_MAX) return 0;

    allocation_result = driver_compat_x64_guest_heap_alloc_tagged(
        guest, sizeof(packet), WINDOWS_IRP_POOL_TAG, &allocation_address);
    if (allocation_result < 0) return -1;
    if (allocation_result > 0) return 0;
    if (!allocation_address || allocation_address > UINT32_MAX - sizeof(packet) ||
        (allocation_address & 7U)) {
        (void)driver_compat_x64_guest_heap_free_tagged(
            guest, allocation_address, WINDOWS_IRP_POOL_TAG);
        return -1;
    }

    write_u16(packet, WINDOWS_IRP_TYPE);
    write_u16(packet + 2U, (uint16_t)sizeof(packet));
    write_u64(packet + WINDOWS_IRP_THREAD_LIST_OFFSET + 0U,
              allocation_address + WINDOWS_IRP_THREAD_LIST_OFFSET);
    write_u64(packet + WINDOWS_IRP_THREAD_LIST_OFFSET + 8U,
              allocation_address + WINDOWS_IRP_THREAD_LIST_OFFSET);
    packet[WINDOWS_IRP_STACK_COUNT_OFFSET] = 2U;
    packet[WINDOWS_IRP_CURRENT_LOCATION_OFFSET] = 3U;
    packet[0x47U] = WINDOWS_IRP_ALLOCATED_FIXED_SIZE;
    write_u64(packet + WINDOWS_IRP_CURRENT_STACK_OFFSET,
              allocation_address + sizeof(packet));

    if (driver_compat_x64_guest_copy_to(
            guest, allocation_address, packet, sizeof(packet)) != 0) {
        if (driver_compat_x64_guest_heap_free_tagged(
                guest, allocation_address, WINDOWS_IRP_POOL_TAG) != 0)
            return -1;
        return -1;
    }
    context->irp_allocations[free_slot] = allocation_address;
    *return_value = allocation_address;
    return 0;
}

static int shim_io_free_irp(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t allocation_address = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0U;
    uint8_t header[WINDOWS_IRP_SIZE];
    uint32_t slot = 0U;

    if (!guest || !return_value || !context || !allocation_address ||
        !windows_irp_allocation_slot(context, allocation_address, &slot) ||
        allocation_address > UINT32_MAX - WINDOWS_IRP_SIZE ||
        !driver_compat_x64_guest_range_accessible(
            guest, allocation_address, WINDOWS_IRP_SIZE,
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(
            guest, allocation_address, header, sizeof(header)) != 0 ||
        read_u16(header) != WINDOWS_IRP_TYPE ||
        read_u16(header + 2U) !=
            WINDOWS_IRP_SIZE + 2U * WINDOWS_IO_STACK_LOCATION_SIZE ||
        header[WINDOWS_IRP_STACK_COUNT_OFFSET] != 2U ||
        header[0x47U] != WINDOWS_IRP_ALLOCATED_FIXED_SIZE)
        return -1;

    if (driver_compat_x64_guest_heap_free_tagged(
            guest, allocation_address, WINDOWS_IRP_POOL_TAG) != 0)
        return -1;
    context->irp_allocations[slot] = 0U;
    *return_value = 0U;
    return 0;
}

int driver_compat_windows_shim_device_info(
    const driver_compat_windows_shim_binding_t *binding,
    const driver_compat_x64_instance_t *guest, uint64_t driver_object,
    uint32_t index, uint64_t *device_object_out, uint32_t *device_count_out,
    uint32_t *device_type_out, uint32_t *characteristics_out,
    uint32_t *flags_out) {
    uint64_t visited[WINDOWS_DRIVER_DEVICE_LIMIT];
    windows_guest_driver_object_prefix_t driver_prefix;
    windows_guest_device_object_prefix_t selected = {0};
    uint64_t selected_address = 0;
    uint64_t current;
    uint32_t count = 0;

    if (!binding || !guest || !device_object_out || !device_count_out ||
        !device_type_out || !characteristics_out || !flags_out ||
        !driver_compat_windows_shim_binding_validate(binding) ||
        binding->profile_id !=
            DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2 ||
        read_guest_driver_prefix(guest, driver_object, &driver_prefix) != 0 ||
        driver_prefix.type != WINDOWS_IO_TYPE_DRIVER ||
        driver_prefix.size != WINDOWS_DRIVER_OBJECT_SIZE)
        return -1;

    const void *outputs[] = {
        device_object_out, device_count_out, device_type_out,
        characteristics_out, flags_out,
    };
    const uint64_t output_sizes[] = {
        sizeof(*device_object_out), sizeof(*device_count_out),
        sizeof(*device_type_out), sizeof(*characteristics_out),
        sizeof(*flags_out),
    };
    for (uint32_t i = 0; i < sizeof(outputs) / sizeof(outputs[0]); ++i) {
        if (host_ranges_overlap(outputs[i], output_sizes[i], binding,
                               sizeof(*binding)) ||
            host_ranges_overlap(outputs[i], output_sizes[i], guest,
                               sizeof(*guest)) ||
            host_ranges_overlap(outputs[i], output_sizes[i],
                               guest->external_guest_memory,
                               guest->external_guest_memory_capacity) ||
            host_ranges_overlap(outputs[i], output_sizes[i],
                               guest->external_instruction_boundaries,
                               guest->external_instruction_boundary_capacity))
            return -1;
        for (uint32_t j = 0; j < i; ++j)
            if (host_ranges_overlap(outputs[i], output_sizes[i], outputs[j],
                                    output_sizes[j])) return -1;
    }

    current = driver_prefix.device_object;
    while (current && count < WINDOWS_DRIVER_DEVICE_LIMIT) {
        windows_guest_device_object_prefix_t prefix;
        if ((current & 7U) || current > UINT32_MAX -
                WINDOWS_DEVICE_OBJECT_SIZE ||
            !driver_compat_x64_guest_range_accessible(
                guest, current, WINDOWS_DEVICE_OBJECT_SIZE,
                DRIVER_COMPAT_X64_MEMORY_READ) ||
            read_guest_device_prefix(guest, current, &prefix) != 0 ||
            prefix.type != WINDOWS_IO_TYPE_DEVICE ||
            prefix.size != WINDOWS_DEVICE_OBJECT_SIZE ||
            prefix.driver_object != driver_object ||
            guest_ranges_overlap(driver_object, WINDOWS_DRIVER_OBJECT_SIZE,
                                 current, WINDOWS_DEVICE_OBJECT_SIZE))
            return -1;
        for (uint32_t i = 0; i < count; ++i)
            if (visited[i] == current) return -1;
        visited[count] = current;
        if (count == index) {
            selected = prefix;
            selected_address = current;
        }
        count++;
        current = prefix.next_device;
    }
    if (current) return -1;
    *device_object_out = selected_address;
    *device_count_out = count;
    *device_type_out = selected.device_type;
    *characteristics_out = selected.characteristics;
    *flags_out = selected.flags;
    return selected_address ? 0 : 1;
}

int driver_compat_windows_shim_finalize_driver_entry_devices(
    const driver_compat_windows_shim_binding_t *binding,
    const driver_compat_x64_instance_t *guest, uint64_t driver_object) {
    windows_guest_driver_object_prefix_t driver_prefix;
    uint64_t devices[WINDOWS_DRIVER_DEVICE_LIMIT];
    uint64_t current;
    uint32_t count = 0;

    if (!binding || !guest || !driver_object ||
        !driver_compat_windows_shim_binding_validate(binding) ||
        binding->profile_id !=
            DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2 ||
        read_guest_driver_prefix(guest, driver_object, &driver_prefix) != 0 ||
        driver_prefix.type != WINDOWS_IO_TYPE_DRIVER ||
        driver_prefix.size != WINDOWS_DRIVER_OBJECT_SIZE)
        return -1;

    current = driver_prefix.device_object;
    while (current && count < WINDOWS_DRIVER_DEVICE_LIMIT) {
        windows_guest_device_object_prefix_t prefix;
        if ((current & 7U) ||
            current > UINT32_MAX - WINDOWS_DEVICE_OBJECT_SIZE ||
            !driver_compat_x64_guest_range_accessible(
                guest, current, WINDOWS_DEVICE_OBJECT_SIZE,
                DRIVER_COMPAT_X64_MEMORY_READ) ||
            !driver_compat_x64_guest_range_accessible(
                guest, current + WINDOWS_DEVICE_OBJECT_FLAGS_OFFSET,
                sizeof(uint32_t), DRIVER_COMPAT_X64_MEMORY_WRITE) ||
            read_guest_device_prefix(guest, current, &prefix) != 0 ||
            prefix.type != WINDOWS_IO_TYPE_DEVICE ||
            prefix.size != WINDOWS_DEVICE_OBJECT_SIZE ||
            prefix.driver_object != driver_object ||
            guest_ranges_overlap(driver_object, WINDOWS_DRIVER_OBJECT_SIZE,
                                 current, WINDOWS_DEVICE_OBJECT_SIZE))
            return -1;
        for (uint32_t i = 0; i < count; ++i)
            if (devices[i] == current) return -1;
        devices[count++] = current;
        current = prefix.next_device;
    }
    if (current) return -1;

    for (uint32_t i = 0; i < count; ++i) {
        windows_guest_device_object_prefix_t prefix;
        if (read_guest_device_prefix(guest, devices[i], &prefix) != 0)
            return -1;
        if ((prefix.flags & WINDOWS_DO_DEVICE_INITIALIZING) == 0)
            continue;
        uint8_t flags[4];
        write_u32(flags, prefix.flags & ~WINDOWS_DO_DEVICE_INITIALIZING);
        if (driver_compat_x64_guest_copy_to(
                guest, devices[i] + WINDOWS_DEVICE_OBJECT_FLAGS_OFFSET,
                flags, sizeof(flags)) != 0)
            return -1;
    }
    return 0;
}

int driver_compat_windows_shim_prepare_file_object(
    const driver_compat_x64_instance_t *guest, uint64_t device_object,
    uint64_t file_object_address) {
    windows_guest_device_object_prefix_t device_prefix;
    uint8_t file_object[WINDOWS_FILE_OBJECT_SIZE] = {0};
    if (!guest || !device_object || !file_object_address ||
        (device_object & 7U) || (file_object_address & 7U) ||
        file_object_address > UINT32_MAX - WINDOWS_FILE_OBJECT_SIZE ||
        !driver_compat_x64_guest_range_accessible(
            guest, device_object, WINDOWS_DEVICE_OBJECT_SIZE,
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        read_guest_device_prefix(guest, device_object, &device_prefix) != 0 ||
        device_prefix.type != WINDOWS_IO_TYPE_DEVICE ||
        device_prefix.size != WINDOWS_DEVICE_OBJECT_SIZE ||
        guest_ranges_overlap(file_object_address, sizeof(file_object),
                             device_object, WINDOWS_DEVICE_OBJECT_SIZE) ||
        !driver_compat_x64_guest_range_accessible(
            guest, file_object_address, sizeof(file_object),
            DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;

    write_u16(file_object, WINDOWS_FILE_OBJECT_TYPE);
    write_u16(file_object + 2U, WINDOWS_FILE_OBJECT_SIZE);
    write_u64(file_object + WINDOWS_FILE_OBJECT_DEVICE_OFFSET, device_object);
    return driver_compat_x64_guest_copy_to(
        guest, file_object_address, file_object, sizeof(file_object));
}

int driver_compat_windows_shim_prepare_dispatch_irp(
    const driver_compat_x64_instance_t *guest, uint64_t device_object,
    uint64_t file_object, uint32_t major_function, uint32_t control_code,
    uint32_t input_bytes, uint32_t output_bytes, uint64_t system_buffer,
    uint64_t irp_address) {
    windows_guest_device_object_prefix_t device_prefix;
    uint8_t file_prefix[16];
    uint8_t irp[WINDOWS_IRP_SIZE] = {0};
    uint8_t stack[WINDOWS_IO_STACK_LOCATION_SIZE] = {0};
    uint64_t stack_address;
    uint32_t transfer_bytes = input_bytes > output_bytes
        ? input_bytes : output_bytes;

    if (!guest || !device_object || !file_object || !irp_address ||
        (device_object & 7U) || (file_object & 7U) || (irp_address & 7U) ||
        irp_address > UINT32_MAX - WINDOWS_IRP_SIZE -
                          WINDOWS_IO_STACK_LOCATION_SIZE ||
        (major_function != WINDOWS_IRP_MJ_CREATE &&
         major_function != WINDOWS_IRP_MJ_CLOSE &&
         major_function != WINDOWS_IRP_MJ_CLEANUP &&
         major_function != WINDOWS_IRP_MJ_READ &&
         major_function != WINDOWS_IRP_MJ_WRITE &&
         major_function != WINDOWS_IRP_MJ_QUERY_INFORMATION &&
         major_function != WINDOWS_IRP_MJ_DEVICE_CONTROL) ||
        !driver_compat_x64_guest_range_accessible(
            guest, device_object, WINDOWS_DEVICE_OBJECT_SIZE,
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        read_guest_device_prefix(guest, device_object, &device_prefix) != 0 ||
        device_prefix.type != WINDOWS_IO_TYPE_DEVICE ||
        device_prefix.size != WINDOWS_DEVICE_OBJECT_SIZE ||
        !driver_compat_x64_guest_range_accessible(
            guest, file_object, WINDOWS_FILE_OBJECT_SIZE,
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_range_accessible(
            guest, file_object, WINDOWS_FILE_OBJECT_SIZE,
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        driver_compat_x64_guest_copy_from(
            guest, file_object, file_prefix, sizeof(file_prefix)) != 0 ||
        read_u16(file_prefix) != WINDOWS_FILE_OBJECT_TYPE ||
        read_u16(file_prefix + 2U) != WINDOWS_FILE_OBJECT_SIZE ||
        read_u64(file_prefix + WINDOWS_FILE_OBJECT_DEVICE_OFFSET) !=
            device_object)
        return -1;

    if (major_function == WINDOWS_IRP_MJ_DEVICE_CONTROL) {
        if ((control_code & WINDOWS_IOCTL_METHOD_MASK) !=
                WINDOWS_IOCTL_METHOD_BUFFERED ||
            input_bytes > WINDOWS_IO_BUFFER_LIMIT ||
            output_bytes > WINDOWS_IO_BUFFER_LIMIT ||
            (transfer_bytes && !system_buffer) ||
            (!transfer_bytes && system_buffer)) return -1;
    } else if (major_function == WINDOWS_IRP_MJ_READ) {
        if (control_code || input_bytes ||
            output_bytes > WINDOWS_IO_BUFFER_LIMIT ||
            ((output_bytes != 0U) != (system_buffer != 0U))) return -1;
    } else if (major_function == WINDOWS_IRP_MJ_WRITE) {
        if (control_code || output_bytes ||
            input_bytes > WINDOWS_IO_BUFFER_LIMIT ||
            ((input_bytes != 0U) != (system_buffer != 0U))) return -1;
    } else if (major_function == WINDOWS_IRP_MJ_QUERY_INFORMATION) {
        if (input_bytes || output_bytes == 0U ||
            output_bytes > WINDOWS_IO_BUFFER_LIMIT || !system_buffer)
            return -1;
    } else if (control_code || input_bytes || output_bytes || system_buffer) {
        return -1;
    }

    stack_address = irp_address + WINDOWS_IRP_SIZE;
    if (guest_ranges_overlap(irp_address,
                            WINDOWS_IRP_SIZE +
                                WINDOWS_IO_STACK_LOCATION_SIZE,
                            device_object, WINDOWS_DEVICE_OBJECT_SIZE) ||
        guest_ranges_overlap(irp_address,
                            WINDOWS_IRP_SIZE +
                                WINDOWS_IO_STACK_LOCATION_SIZE,
                            file_object, WINDOWS_FILE_OBJECT_SIZE) ||
        (transfer_bytes &&
         (guest_ranges_overlap(system_buffer, transfer_bytes,
                               irp_address, WINDOWS_IRP_SIZE +
                                   WINDOWS_IO_STACK_LOCATION_SIZE) ||
          guest_ranges_overlap(system_buffer, transfer_bytes,
                               device_object, WINDOWS_DEVICE_OBJECT_SIZE) ||
          guest_ranges_overlap(system_buffer, transfer_bytes,
                               file_object, WINDOWS_FILE_OBJECT_SIZE) ||
          !driver_compat_x64_guest_range_accessible(
              guest, system_buffer, transfer_bytes,
              DRIVER_COMPAT_X64_MEMORY_READ) ||
          !driver_compat_x64_guest_range_accessible(
              guest, system_buffer, transfer_bytes,
              DRIVER_COMPAT_X64_MEMORY_WRITE))) ||
        !driver_compat_x64_guest_range_accessible(
            guest, irp_address,
            WINDOWS_IRP_SIZE + WINDOWS_IO_STACK_LOCATION_SIZE,
            DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;

    write_u16(irp, WINDOWS_IRP_TYPE);
    write_u16(irp + 2U, WINDOWS_IRP_SIZE);
    irp[WINDOWS_IRP_REQUESTOR_MODE_OFFSET] = 1U; /* UserMode */
    irp[WINDOWS_IRP_STACK_COUNT_OFFSET] = 1U;
    irp[WINDOWS_IRP_CURRENT_LOCATION_OFFSET] = 1U;
    write_u64(irp + WINDOWS_IRP_SYSTEM_BUFFER_OFFSET, system_buffer);
    write_u64(irp + WINDOWS_IRP_CURRENT_STACK_OFFSET, stack_address);
    stack[WINDOWS_IO_STACK_MAJOR_OFFSET] = (uint8_t)major_function;
    write_u64(stack + WINDOWS_IO_STACK_DEVICE_OFFSET, device_object);
    write_u64(stack + WINDOWS_IO_STACK_FILE_OFFSET, file_object);
    if (major_function == WINDOWS_IRP_MJ_DEVICE_CONTROL) {
        uint32_t parameters = WINDOWS_IO_STACK_PARAMETERS_OFFSET;
        write_u32(stack + parameters, output_bytes);
        write_u32(stack + parameters + 8U, input_bytes);
        write_u32(stack + parameters + 16U, control_code);
    } else if (major_function == WINDOWS_IRP_MJ_READ) {
        write_u32(stack + WINDOWS_IO_STACK_PARAMETERS_OFFSET, output_bytes);
    } else if (major_function == WINDOWS_IRP_MJ_WRITE) {
        write_u32(stack + WINDOWS_IO_STACK_PARAMETERS_OFFSET, input_bytes);
    } else if (major_function == WINDOWS_IRP_MJ_QUERY_INFORMATION) {
        write_u32(stack + WINDOWS_IO_STACK_PARAMETERS_OFFSET, output_bytes);
        write_u32(stack + WINDOWS_IO_STACK_PARAMETERS_OFFSET + 8U,
                  control_code);
    }
    if (driver_compat_x64_guest_copy_to(
            guest, irp_address, irp, sizeof(irp)) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, stack_address, stack, sizeof(stack)) != 0)
        return -1;
    return 0;
}

static int shim_io_create_device(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t driver_object = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint64_t extension_size_argument = guest->gpr[DRIVER_COMPAT_X64_RDX];
    uint64_t device_name = guest->gpr[DRIVER_COMPAT_X64_R8];
    uint64_t device_type_argument = guest->gpr[DRIVER_COMPAT_X64_R9];
    uint64_t characteristics_argument;
    uint64_t exclusive_argument;
    uint64_t output_pointer;
    uint32_t extension_size = (uint32_t)extension_size_argument;
    uint64_t object_bytes_size =
        (uint64_t)WINDOWS_DEVICE_OBJECT_SIZE + extension_size;
    uint64_t device_object = 0;
    uint64_t old_head;
    int allocation_result;
    uint8_t object_storage[WINDOWS_DEVICE_OBJECT_SIZE] = {0};
    windows_guest_driver_object_prefix_t driver_prefix;
    uint16_t dev_name_folded[DRIVER_COMPAT_WINDOWS_NAMESPACE_NAME_UNITS_MAX];
    uint32_t dev_name_units = 0;

    if (windows_argument(guest, 4U, &characteristics_argument) != 0 ||
        windows_argument(guest, 5U, &exclusive_argument) != 0 ||
        windows_argument(guest, 6U, &output_pointer) != 0)
        return -1;
    if (!output_pointer) {
        *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
        return 0;
    }
    if (write_guest_u64(guest, output_pointer, 0) != 0) return -1;
    if (device_name) {
        windows_guest_unicode_string_t name;
        if (read_guest_unicode_string(guest, device_name, &name) != 0 ||
            (name.length &&
             !driver_compat_x64_guest_range_accessible(
                 guest, name.buffer, name.length,
                 DRIVER_COMPAT_X64_MEMORY_READ))) {
            *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
            return 0;
        }
        /* Device names outside bounded ASCII rules still create the device
         * as before, but are not addressable through symbolic links. */
        if (name.length > 0U &&
            name.length <= 2U * DRIVER_COMPAT_WINDOWS_NAMESPACE_NAME_UNITS_MAX &&
            !(name.buffer & 1U)) {
            uint8_t raw[2U * DRIVER_COMPAT_WINDOWS_NAMESPACE_NAME_UNITS_MAX];
            uint32_t units = (uint32_t)name.length / 2U;
            int ascii_ok = 1;
            if (driver_compat_x64_guest_copy_from(
                    guest, name.buffer, raw, name.length) != 0)
                return -1;
            for (uint32_t i = 0; i < units; ++i) {
                uint16_t c = read_u16(raw + i * 2U);
                if (c < 0x20U || c > 0x7EU) ascii_ok = 0;
                dev_name_folded[i] = c >= (uint16_t)'a' && c <= (uint16_t)'z'
                    ? (uint16_t)(c - ('a' - 'A')) : c;
            }
            if (ascii_ok) dev_name_units = units;
        }
    }
    if (context && context->driver_object &&
        driver_object != context->driver_object) {
        *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
        return 0;
    }
    if (!driver_object ||
        read_guest_driver_prefix(guest, driver_object, &driver_prefix) != 0)
        return -1;
    if (driver_prefix.type != WINDOWS_IO_TYPE_DRIVER ||
        driver_prefix.size != WINDOWS_DRIVER_OBJECT_SIZE ||
        !driver_compat_x64_guest_range_accessible(
            guest, driver_object + WINDOWS_DRIVER_OBJECT_DEVICE_OFFSET,
            sizeof(uint64_t), DRIVER_COMPAT_X64_MEMORY_WRITE)) {
        *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
        return 0;
    }

    old_head = driver_prefix.device_object;
    if (old_head) {
        windows_guest_device_object_prefix_t head_prefix;
        if (read_guest_device_prefix(guest, old_head, &head_prefix) != 0 ||
            head_prefix.type != WINDOWS_IO_TYPE_DEVICE ||
            head_prefix.size != WINDOWS_DEVICE_OBJECT_SIZE ||
            head_prefix.driver_object != driver_object)
            return -1;
    }

    if (object_bytes_size > UINT32_MAX) {
        *return_value = WINDOWS_STATUS_INSUFFICIENT_RESOURCES;
        return 0;
    }
    allocation_result = driver_compat_x64_guest_heap_alloc_tagged(
        guest, object_bytes_size, WINDOWS_DEVICE_OBJECT_POOL_TAG,
        &device_object);
    if (allocation_result < 0) return -1;
    if (allocation_result > 0) {
        *return_value = WINDOWS_STATUS_INSUFFICIENT_RESOURCES;
        return 0;
    }
    if (device_object > UINT32_MAX - WINDOWS_DEVICE_OBJECT_SIZE) {
        (void)driver_compat_x64_guest_heap_free_tagged(
            guest, device_object, WINDOWS_DEVICE_OBJECT_POOL_TAG);
        *return_value = WINDOWS_STATUS_INSUFFICIENT_RESOURCES;
        return 0;
    }

    write_u16(object_storage, WINDOWS_IO_TYPE_DEVICE);
    write_u16(object_storage + 2U, WINDOWS_DEVICE_OBJECT_SIZE);
    write_u64(object_storage + 8U, driver_object);
    write_u64(object_storage + 16U, old_head);
    write_u32(object_storage + WINDOWS_DEVICE_OBJECT_FLAGS_OFFSET,
        WINDOWS_DO_DEVICE_INITIALIZING |
        ((uint8_t)exclusive_argument ? WINDOWS_DO_EXCLUSIVE : 0U));
    write_u32(object_storage + WINDOWS_DEVICE_OBJECT_CHARACTERISTICS_OFFSET,
              (uint32_t)characteristics_argument);
    write_u64(object_storage + WINDOWS_DEVICE_OBJECT_EXTENSION_OFFSET,
        extension_size
            ? device_object + WINDOWS_DEVICE_OBJECT_SIZE
            : 0U);
    write_u32(object_storage + WINDOWS_DEVICE_OBJECT_TYPE_OFFSET,
              (uint32_t)device_type_argument);
    object_storage[WINDOWS_DEVICE_OBJECT_STACK_SIZE_OFFSET] = 1U;

    if (!driver_compat_x64_guest_range_accessible(
            guest, device_object, sizeof(object_storage),
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        driver_compat_x64_guest_copy_to(
            guest, device_object, object_storage,
            sizeof(object_storage)) != 0 ||
        write_guest_u64(
            guest, driver_object + WINDOWS_DRIVER_OBJECT_DEVICE_OFFSET,
            device_object) != 0) {
        (void)driver_compat_x64_guest_heap_free_tagged(
            guest, device_object, WINDOWS_DEVICE_OBJECT_POOL_TAG);
        return -1;
    }

    if (context && dev_name_units) {
        for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_NAMESPACE_DEVICE_MAX; ++i) {
            driver_compat_windows_device_name_entry_t *slot =
                &context->namespace_devices[i];
            if (slot->active) continue;
            slot->device_object = device_object;
            slot->driver_object = driver_object;
            slot->name_units = dev_name_units;
            for (uint32_t k = 0; k < dev_name_units; ++k)
                slot->name[k] = dev_name_folded[k];
            slot->reserved8[0] = slot->reserved8[1] = slot->reserved8[2] = 0U;
            slot->reserved32 = 0U;
            slot->active = 1U;
            break;
        }
    }

    if (write_guest_u64(guest, output_pointer, device_object) != 0)
        return -1;
    *return_value = WINDOWS_STATUS_SUCCESS;
    return 0;
}

static int shim_io_delete_device(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    uint64_t target = guest->gpr[DRIVER_COMPAT_X64_RCX];
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    windows_guest_device_object_prefix_t target_prefix;
    windows_guest_driver_object_prefix_t driver_prefix;
    uint64_t current;
    uint64_t previous = 0;

    *return_value = 0;
    if (!target || read_guest_device_prefix(
            guest, target, &target_prefix) != 0 ||
        target_prefix.type != WINDOWS_IO_TYPE_DEVICE ||
        target_prefix.size != WINDOWS_DEVICE_OBJECT_SIZE ||
        !target_prefix.driver_object ||
        read_guest_driver_prefix(
            guest, target_prefix.driver_object, &driver_prefix) != 0 ||
        driver_prefix.type != WINDOWS_IO_TYPE_DRIVER ||
        driver_prefix.size != WINDOWS_DRIVER_OBJECT_SIZE)
        return -1;
    if (context && context->driver_object &&
        target_prefix.driver_object != context->driver_object)
        return -1;

    /* Do not unlink an arbitrary guest object before discovering that it is
     * not storage allocated by IoCreateDevice. The free below is tagged and
     * can fail; validating allocator ownership first keeps the driver's
     * DEVICE_OBJECT chain unchanged on that refusal path. */
    if (guest->heap_allocation_count > DRIVER_COMPAT_X64_HEAP_ALLOCATION_MAX)
        return -1;
    int device_allocation_found = 0;
    for (uint32_t i = 0; i < guest->heap_allocation_count; ++i) {
        const driver_compat_x64_heap_allocation_t *allocation =
            &guest->heap_allocations[i];
        if (allocation->guest_offset != target) continue;
        if (allocation->allocation_tag != WINDOWS_DEVICE_OBJECT_POOL_TAG ||
            allocation->size < WINDOWS_DEVICE_OBJECT_SIZE)
            return -1;
        device_allocation_found = 1;
        break;
    }
    if (!device_allocation_found) return -1;

    current = driver_prefix.device_object;
    if (context &&
        (target == context->physical_device_object ||
         target == context->attached_device_object))
        return -1;
    for (uint32_t count = 0;
         current && count < WINDOWS_DRIVER_DEVICE_LIMIT; ++count) {
        windows_guest_device_object_prefix_t current_prefix;
        if (read_guest_device_prefix(guest, current, &current_prefix) != 0 ||
            current_prefix.type != WINDOWS_IO_TYPE_DEVICE ||
            current_prefix.size != WINDOWS_DEVICE_OBJECT_SIZE ||
            current_prefix.driver_object != target_prefix.driver_object)
            return -1;
        if (current == target) {
            uint64_t link_address = previous
                ? previous + 16U
                : target_prefix.driver_object +
                    WINDOWS_DRIVER_OBJECT_DEVICE_OFFSET;
            if (!driver_compat_x64_guest_range_accessible(
                    guest, link_address, sizeof(uint64_t),
                    DRIVER_COMPAT_X64_MEMORY_WRITE) ||
                driver_compat_x64_guest_heap_free_tagged(
                    guest, target, WINDOWS_DEVICE_OBJECT_POOL_TAG) != 0 ||
                write_guest_u64(
                    guest, link_address, current_prefix.next_device) != 0)
                return -1;
            if (context) {
                for (uint32_t i = 0;
                     i < DRIVER_COMPAT_WINDOWS_NAMESPACE_DEVICE_MAX; ++i) {
                    if (context->namespace_devices[i].active &&
                        context->namespace_devices[i].device_object == target)
                        context->namespace_devices[i] =
                            (driver_compat_windows_device_name_entry_t){0};
                }
            }
            return 0;
        }
        previous = current;
        current = current_prefix.next_device;
    }
    return -1;
}

static uint16_t namespace_ascii_fold(uint16_t c) {
    return (c >= (uint16_t)'a' && c <= (uint16_t)'z')
        ? (uint16_t)(c - ((uint16_t)'a' - (uint16_t)'A')) : c;
}

static int namespace_char_allowed(uint16_t c) {
    uint16_t upper = namespace_ascii_fold(c);
    return (upper >= (uint16_t)'A' && upper <= (uint16_t)'Z') ||
           (c >= (uint16_t)'0' && c <= (uint16_t)'9') ||
           c == 0x5CU || c == (uint16_t)'_' || c == (uint16_t)'.';
}

/* Returns 1 valid, 0 invalid. link_name=1 applies the DosDevices link rule. */
static int namespace_fold_validate(const uint16_t *in, uint32_t units,
                                  int link_name, uint16_t out_folded[]) {
    static const uint16_t link_prefix[12] = {
        0x5CU, (uint16_t)'D', (uint16_t)'o', (uint16_t)'s',
        (uint16_t)'D', (uint16_t)'e', (uint16_t)'v', (uint16_t)'i',
        (uint16_t)'c', (uint16_t)'e', (uint16_t)'s', 0x5CU,
    };
    if (!in || !units ||
        units > DRIVER_COMPAT_WINDOWS_NAMESPACE_NAME_UNITS_MAX)
        return 0;
    if (link_name && units <= 12U) return 0;
    if (in[units - 1U] == 0x5CU) return 0;
    for (uint32_t i = 0; i < units; ++i) {
        if (!namespace_char_allowed(in[i])) return 0;
        out_folded[i] = namespace_ascii_fold(in[i]);
    }
    if (link_name) {
        for (uint32_t i = 0; i < 12U; ++i)
            if (out_folded[i] != namespace_ascii_fold(link_prefix[i])) return 0;
    }
    return 1;
}

static int namespace_folded_eq(const uint16_t *a, uint32_t a_units,
                               const uint16_t *b, uint32_t b_units) {
    if (a_units != b_units) return 0;
    for (uint32_t i = 0; i < a_units; ++i)
        if (a[i] != b[i]) return 0;
    return 1;
}

/* Reads a guest UNICODE_STRING for symbolic link API arguments. Returns 0 on
 * success, 1 parameter invalid (STATUS_INVALID_PARAMETER), or 2 name invalid
 * (STATUS_OBJECT_NAME_INVALID). */
static int namespace_read_string_folded(
    const driver_compat_x64_instance_t *guest, uint64_t string_address,
    int link_name, uint16_t out_folded[], uint32_t *units_out) {
    windows_guest_unicode_string_t us;
    uint8_t raw[2U * DRIVER_COMPAT_WINDOWS_NAMESPACE_NAME_UNITS_MAX];
    uint16_t units[DRIVER_COMPAT_WINDOWS_NAMESPACE_NAME_UNITS_MAX];
    if (!units_out) return 1;
    *units_out = 0U;
    if (!string_address ||
        read_guest_unicode_string(guest, string_address, &us) != 0 ||
        !us.length || (us.length & 1U) ||
        us.length > 2U * DRIVER_COMPAT_WINDOWS_NAMESPACE_NAME_UNITS_MAX ||
        (us.buffer & 1U) ||
        !driver_compat_x64_guest_range_accessible(
            guest, us.buffer, us.length, DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(guest, us.buffer, raw, us.length) != 0)
        return 1;
    uint32_t count = (uint32_t)us.length / 2U;
    for (uint32_t i = 0; i < count; ++i) units[i] = read_u16(raw + i * 2U);
    if (!namespace_fold_validate(units, count, link_name, out_folded)) return 2;
    *units_out = count;
    return 0;
}

static int namespace_device_on_driver_chain(
    const driver_compat_x64_instance_t *guest, uint64_t driver_object,
    uint64_t target_device) {
    windows_guest_driver_object_prefix_t driver_prefix;
    uint64_t current;
    if (!guest || !driver_object || !target_device ||
        read_guest_driver_prefix(guest, driver_object, &driver_prefix) != 0 ||
        driver_prefix.type != WINDOWS_IO_TYPE_DRIVER ||
        driver_prefix.size != WINDOWS_DRIVER_OBJECT_SIZE)
        return 0;
    current = driver_prefix.device_object;
    for (uint32_t count = 0;
         current && count < WINDOWS_DRIVER_DEVICE_LIMIT; ++count) {
        windows_guest_device_object_prefix_t prefix;
        if (current == target_device) return 1;
        if (read_guest_device_prefix(guest, current, &prefix) != 0 ||
            prefix.type != WINDOWS_IO_TYPE_DEVICE ||
            prefix.size != WINDOWS_DEVICE_OBJECT_SIZE ||
            prefix.driver_object != driver_object)
            return 0;
        current = prefix.next_device;
    }
    return 0;
}

static int namespace_tables_valid(
    const driver_compat_windows_driver_context_t *context) {
    if (!context) return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_NAMESPACE_DEVICE_MAX; ++i) {
        const driver_compat_windows_device_name_entry_t *d =
            &context->namespace_devices[i];
        if (d->active > 1U || d->reserved8[0] || d->reserved8[1] ||
            d->reserved8[2] || d->reserved32 ||
            d->name_units > DRIVER_COMPAT_WINDOWS_NAMESPACE_NAME_UNITS_MAX)
            return 0;
        if (!d->active) {
            if (d->name_units || d->device_object || d->driver_object) return 0;
        } else if (!d->name_units || !d->device_object || !d->driver_object ||
                   (d->device_object & 7U) || (d->driver_object & 7U) ||
                   d->device_object > UINT32_MAX - WINDOWS_DEVICE_OBJECT_SIZE ||
                   d->driver_object > UINT32_MAX - WINDOWS_DRIVER_OBJECT_SIZE)
            return 0;
    }
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_NAMESPACE_LINK_MAX; ++i) {
        const driver_compat_windows_symbolic_link_entry_t *l =
            &context->namespace_links[i];
        if (l->active > 1U || l->reserved8[0] || l->reserved8[1] ||
            l->reserved8[2] || l->reserved32 ||
            l->link_name_units > DRIVER_COMPAT_WINDOWS_NAMESPACE_NAME_UNITS_MAX ||
            l->target_name_units > DRIVER_COMPAT_WINDOWS_NAMESPACE_NAME_UNITS_MAX)
            return 0;
        if (!l->active) {
            if (l->link_name_units || l->target_name_units ||
                l->target_device_object)
                return 0;
        } else if (l->link_name_units <= 12U || !l->target_name_units ||
                   !l->target_device_object || (l->target_device_object & 7U) ||
                   l->target_device_object >
                       UINT32_MAX - WINDOWS_DEVICE_OBJECT_SIZE)
            return 0;
    }
    return 1;
}

#define WINDOWS_REG_SZ_TYPE 1U
#define WINDOWS_REG_DWORD_TYPE 4U
#define WINDOWS_REG_QWORD_TYPE 11U
#define WINDOWS_KEY_QUERY_VALUE_ACCESS 0x0001U
#define WINDOWS_OBJ_CASE_INSENSITIVE_FLAG 0x0040U
#define WINDOWS_KEY_VALUE_PARTIAL_INFO_CLASS 2U

typedef struct {
    const char *name_ascii;
    uint32_t type;
    const uint8_t *data;
    uint32_t data_bytes;
} windows_sandbox_reg_value_t;

typedef struct {
    const char *path_ascii;
    const windows_sandbox_reg_value_t *values;
    uint32_t value_count;
} windows_sandbox_reg_key_t;

static const uint8_t sandbox_reg_dword_data[4] = {0x78U, 0x56U, 0x34U, 0x12U};
static const uint8_t sandbox_reg_qword_data[8] = {
    0x88U, 0x77U, 0x66U, 0x55U, 0x44U, 0x33U, 0x22U, 0x11U,
};
static const uint8_t sandbox_reg_str_data[28] = {
    'R', 0, 'e', 0, 'g', 0, 'i', 0, 's', 0, 't', 0, 'r', 0, 'y', 0,
    'S', 0, 'l', 0, 'i', 0, 'c', 0, 'e', 0, 0, 0,
};

static const windows_sandbox_reg_value_t sandbox_reg_root_values[] = {
    {"DwordValue", WINDOWS_REG_DWORD_TYPE, sandbox_reg_dword_data, 4U},
    {"StringValue", WINDOWS_REG_SZ_TYPE, sandbox_reg_str_data,
     sizeof(sandbox_reg_str_data)},
    {"QwordValue", WINDOWS_REG_QWORD_TYPE, sandbox_reg_qword_data, 8U},
};

static const windows_sandbox_reg_key_t sandbox_reg_key_table[] = {
    {"\\Registry\\Machine\\Software\\KimiWdmSandbox",
     sandbox_reg_root_values,
     sizeof(sandbox_reg_root_values) / sizeof(sandbox_reg_root_values[0])},
    {"\\Registry\\Machine\\Software\\KimiWdmSandbox\\EmptyKey", 0, 0U},
};

#define SANDBOX_REG_KEY_COUNT \
    (sizeof(sandbox_reg_key_table) / sizeof(sandbox_reg_key_table[0]))

static int registry_key_handles_valid(
    const driver_compat_windows_driver_context_t *context) {
    if (!context) return 0;
    for (uint32_t i = 0;
         i < DRIVER_COMPAT_WINDOWS_KEY_HANDLE_MAX; ++i) {
        const driver_compat_windows_registry_key_handle_t *h =
            &context->registry_key_handles[i];
        if (h->active > 1U || h->reserved8[0] || h->reserved8[1] ||
            h->reserved8[2] || h->reserved32)
            return 0;
        if (!h->active) {
            if (h->handle || h->key_index) return 0;
        } else if (h->key_index >= SANDBOX_REG_KEY_COUNT ||
                   h->handle != (i + 1U) * 4U) {
            return 0;
        }
    }
    return 1;
}

static int registry_units_eq_ascii(const uint16_t *units, uint32_t count,
                                   const char *ascii) {
    if (!units || !ascii) return 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (!ascii[i] ||
            namespace_ascii_fold(units[i]) !=
                namespace_ascii_fold((uint16_t)(uint8_t)ascii[i]))
            return 0;
    }
    return ascii[count] == '\0';
}

static int registry_read_name_units(
    const driver_compat_x64_instance_t *guest, uint64_t string_address,
    uint32_t max_units, int allow_empty, uint16_t units_out[],
    uint32_t *count_out) {
    windows_guest_unicode_string_t us;
    uint8_t raw[2U * DRIVER_COMPAT_WINDOWS_KEY_NAME_UNITS_MAX];
    if (!string_address || !units_out || !count_out ||
        read_guest_unicode_string(guest, string_address, &us) != 0)
        return 1;
    *count_out = 0U;
    if (!us.length) return allow_empty ? 0 : 2;
    if ((us.length & 1U) || !us.buffer || (us.buffer & 1U)) return 1;
    if (us.length > 2U * max_units) return 2;
    if (!driver_compat_x64_guest_range_accessible(
            guest, us.buffer, us.length, DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(guest, us.buffer, raw, us.length) != 0)
        return 1;
    for (uint32_t i = 0; i < (uint32_t)us.length / 2U; ++i) {
        uint16_t c = read_u16(raw + i * 2U);
        if (c < 0x20U || c > 0x7EU) return 2;
        units_out[i] = c;
    }
    *count_out = (uint32_t)us.length / 2U;
    return 0;
}

static int registry_key_path_syntax_valid(const uint16_t *units,
                                          uint32_t count) {
    static const uint16_t prefix[10] = {
        0x5CU, 'R', 'e', 'g', 'i', 's', 't', 'r', 'y', 0x5CU,
    };
    if (count <= 10U || count > DRIVER_COMPAT_WINDOWS_KEY_NAME_UNITS_MAX)
        return 0;
    for (uint32_t i = 0; i < 10U; ++i)
        if (namespace_ascii_fold(units[i]) != namespace_ascii_fold(prefix[i]))
            return 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (units[i] == 0x5CU &&
            (i + 1U == count || units[i + 1U] == 0x5CU))
            return 0;
    }
    return 1;
}

static int registry_find_handle_slot(
    const driver_compat_windows_driver_context_t *context, uint64_t handle) {
    if (!handle || handle > UINT32_MAX) return -1;
    for (uint32_t i = 0;
         i < DRIVER_COMPAT_WINDOWS_KEY_HANDLE_MAX; ++i)
        if (context->registry_key_handles[i].active &&
            context->registry_key_handles[i].handle == (uint32_t)handle)
            return (int)i;
    return -1;
}

static int shim_zw_open_key(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t handle_out = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint32_t desired_access =
        (uint32_t)(guest->gpr[DRIVER_COMPAT_X64_RDX] & 0xFFFFFFFFU);
    uint64_t oa_addr = guest->gpr[DRIVER_COMPAT_X64_R8];
    uint8_t oa[48];
    uint16_t units[DRIVER_COMPAT_WINDOWS_KEY_NAME_UNITS_MAX];
    uint32_t count = 0;
    int found_key = -1, free_slot = -1;

    if (!context || !return_value) return -1;
    *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
    if (context->current_irql != 0U) return 0;

    if (!handle_out || write_guest_u64(guest, handle_out, 0) != 0) {
        *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
        return 0;
    }
    if (!oa_addr ||
        !driver_compat_x64_guest_range_accessible(
            guest, oa_addr, sizeof(oa), DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(guest, oa_addr, oa, sizeof(oa)) != 0) {
        *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
        return 0;
    }
    if (read_u32(oa) != 48U) return 0;

    uint64_t root_dir = read_u64(oa + 8U);
    if (root_dir) {
        *return_value = registry_find_handle_slot(context, root_dir) >= 0
            ? WINDOWS_STATUS_NOT_SUPPORTED : WINDOWS_STATUS_INVALID_HANDLE;
        return 0;
    }
    if (read_u32(oa + 0x18U) & ~WINDOWS_OBJ_CASE_INSENSITIVE_FLAG) return 0;
    if (read_u64(oa + 0x20U) || read_u64(oa + 0x28U)) return 0;
    if (!(desired_access & WINDOWS_KEY_QUERY_VALUE_ACCESS)) {
        *return_value = WINDOWS_STATUS_ACCESS_DENIED;
        return 0;
    }

    int rc = registry_read_name_units(
        guest, read_u64(oa + 0x10U), DRIVER_COMPAT_WINDOWS_KEY_NAME_UNITS_MAX,
        0, units, &count);
    if (rc != 0) {
        *return_value = rc == 1 ? WINDOWS_STATUS_INVALID_PARAMETER
                                : WINDOWS_STATUS_OBJECT_NAME_INVALID;
        return 0;
    }
    if (!registry_key_path_syntax_valid(units, count)) {
        *return_value = WINDOWS_STATUS_OBJECT_NAME_INVALID;
        return 0;
    }
    for (uint32_t i = 0; i < SANDBOX_REG_KEY_COUNT; ++i) {
        if (registry_units_eq_ascii(units, count,
                                    sandbox_reg_key_table[i].path_ascii)) {
            found_key = (int)i;
            break;
        }
    }
    if (found_key < 0) {
        *return_value = WINDOWS_STATUS_OBJECT_NAME_NOT_FOUND;
        return 0;
    }
    for (uint32_t i = 0;
         i < DRIVER_COMPAT_WINDOWS_KEY_HANDLE_MAX; ++i) {
        if (!context->registry_key_handles[i].active) {
            free_slot = (int)i;
            break;
        }
    }
    if (free_slot < 0) {
        *return_value = WINDOWS_STATUS_INSUFFICIENT_RESOURCES;
        return 0;
    }

    driver_compat_windows_registry_key_handle_t *slot =
        &context->registry_key_handles[free_slot];
    slot->handle = (uint32_t)(free_slot + 1) * 4U;
    slot->key_index = (uint32_t)found_key;
    slot->active = 1U;
    if (write_guest_u64(guest, handle_out, slot->handle) != 0) {
        *slot = (driver_compat_windows_registry_key_handle_t){0};
        *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
        return 0;
    }
    *return_value = WINDOWS_STATUS_SUCCESS;
    return 0;
}

static int shim_zw_query_value_key(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t key_handle = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint64_t value_name_addr = guest->gpr[DRIVER_COMPAT_X64_RDX];
    uint32_t info_class =
        (uint32_t)(guest->gpr[DRIVER_COMPAT_X64_R8] & 0xFFFFFFFFU);
    uint64_t info_buf = guest->gpr[DRIVER_COMPAT_X64_R9];
    uint64_t length_arg = 0, result_length_addr = 0;
    uint16_t units[DRIVER_COMPAT_WINDOWS_KEY_NAME_UNITS_MAX];
    uint32_t count = 0;
    uint8_t header[12];
    const windows_sandbox_reg_value_t *value = 0;
    const windows_sandbox_reg_key_t *key = 0;

    if (!context || !return_value) return -1;
    *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
    if (context->current_irql != 0U) return 0;
    if (windows_argument(guest, 4U, &length_arg) != 0 ||
        windows_argument(guest, 5U, &result_length_addr) != 0 ||
        !result_length_addr ||
        write_guest_u32(guest, result_length_addr, 0) != 0) {
        *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
        return 0;
    }

    int slot_index = registry_find_handle_slot(context, key_handle);
    if (slot_index < 0) {
        *return_value = WINDOWS_STATUS_INVALID_HANDLE;
        return 0;
    }
    if (info_class != WINDOWS_KEY_VALUE_PARTIAL_INFO_CLASS) return 0;

    int rc = registry_read_name_units(
        guest, value_name_addr, DRIVER_COMPAT_WINDOWS_KEY_NAME_UNITS_MAX,
        1, units, &count);
    if (rc != 0) {
        *return_value = rc == 1 ? WINDOWS_STATUS_INVALID_PARAMETER
                                : WINDOWS_STATUS_OBJECT_NAME_INVALID;
        return 0;
    }

    uint32_t key_index =
        context->registry_key_handles[slot_index].key_index;
    if (key_index >= SANDBOX_REG_KEY_COUNT) return -1;
    key = &sandbox_reg_key_table[key_index];
    for (uint32_t i = 0; i < key->value_count; ++i) {
        if (registry_units_eq_ascii(units, count,
                                    key->values[i].name_ascii)) {
            value = &key->values[i];
            break;
        }
    }
    if (!value) {
        *return_value = WINDOWS_STATUS_OBJECT_NAME_NOT_FOUND;
        return 0;
    }

    uint32_t needed = 12U + value->data_bytes;
    uint32_t length = (uint32_t)(length_arg & 0xFFFFFFFFU);
    if (length < needed) {
        if (write_guest_u32(guest, result_length_addr, needed) != 0)
            return -1;
        *return_value = WINDOWS_STATUS_BUFFER_TOO_SMALL;
        return 0;
    }
    if (!info_buf ||
        guest_ranges_overlap(info_buf, needed, result_length_addr, 4U) ||
        !driver_compat_x64_guest_range_accessible(
            guest, info_buf, needed, DRIVER_COMPAT_X64_MEMORY_WRITE)) {
        *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
        return 0;
    }

    write_u32(header, 0U);
    write_u32(header + 4U, value->type);
    write_u32(header + 8U, value->data_bytes);
    if (driver_compat_x64_guest_copy_to(guest, info_buf, header,
                                        sizeof(header)) != 0 ||
        driver_compat_x64_guest_copy_to(guest, info_buf + 12U, value->data,
                                        value->data_bytes) != 0 ||
        write_guest_u32(guest, result_length_addr, needed) != 0)
        return -1;
    *return_value = WINDOWS_STATUS_SUCCESS;
    return 0;
}

static int shim_zw_close(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t handle = guest->gpr[DRIVER_COMPAT_X64_RCX];

    if (!context || !return_value) return -1;
    *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
    if (context->current_irql != 0U) return 0;
    int slot = registry_find_handle_slot(context, handle);
    if (slot < 0) {
        *return_value = WINDOWS_STATUS_INVALID_HANDLE;
        return 0;
    }
    context->registry_key_handles[slot] =
        (driver_compat_windows_registry_key_handle_t){0};
    *return_value = WINDOWS_STATUS_SUCCESS;
    return 0;
}

#define WINDOWS_ETW_HANDLE_TOKEN_BASE 0x45540000ULL
#define WINDOWS_ETW_USER_DATA_COUNT_MAX 64U
#define WINDOWS_ETW_SET_INFO_MAX_BYTES (64U * 1024U)
#define WINDOWS_EVENT_INFO_CLASS_MAX 4U

static int etw_registrations_valid(
    const driver_compat_windows_driver_context_t *context) {
    if (!context) return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_ETW_REG_MAX; ++i) {
        const driver_compat_windows_etw_registration_t *r =
            &context->etw_registrations[i];
        if (r->active > 1U || r->reserved8[0] || r->reserved8[1] ||
            r->reserved8[2] || r->reserved32)
            return 0;
        if (!r->active) {
            if (r->reg_handle || r->enable_callback || r->callback_context)
                return 0;
            for (uint32_t b = 0; b < 16U; ++b)
                if (r->provider_guid[b]) return 0;
        } else {
            if (r->reg_handle != WINDOWS_ETW_HANDLE_TOKEN_BASE + i ||
                r->enable_callback > UINT32_MAX)
                return 0;
        }
    }
    return 1;
}

static int etw_find_active_slot(
    const driver_compat_windows_driver_context_t *context, uint64_t handle) {
    if (!handle) return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_ETW_REG_MAX; ++i) {
        if (context->etw_registrations[i].active &&
            context->etw_registrations[i].reg_handle == handle)
            return (int)i;
    }
    return -1;
}

static int shim_etw_register(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t provider_id_addr = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint64_t callback = guest->gpr[DRIVER_COMPAT_X64_RDX];
    uint64_t callback_context = guest->gpr[DRIVER_COMPAT_X64_R8];
    uint64_t reg_handle_out = guest->gpr[DRIVER_COMPAT_X64_R9];
    uint8_t guid[16];
    int free_slot = -1;

    if (!context || !return_value) return -1;
    *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
    if (!reg_handle_out || write_guest_u64(guest, reg_handle_out, 0) != 0) {
        *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
        return 0;
    }
    if (context->current_irql != 0U) return 0;
    if (!provider_id_addr ||
        !driver_compat_x64_guest_range_accessible(
            guest, provider_id_addr, sizeof(guid), DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(guest, provider_id_addr, guid,
                                          sizeof(guid)) != 0) {
        *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
        return 0;
    }
    int guid_nonzero = 0;
    for (uint32_t b = 0; b < 16U; ++b)
        if (guid[b]) guid_nonzero = 1;
    if (!guid_nonzero) return 0;
    if (callback &&
        (callback > UINT32_MAX ||
         !driver_compat_x64_is_verified_entry(guest, (uint32_t)callback))) {
        *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
        return 0;
    }
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_ETW_REG_MAX; ++i) {
        if (!context->etw_registrations[i].active) {
            free_slot = (int)i;
            break;
        }
    }
    if (free_slot < 0) {
        *return_value = WINDOWS_STATUS_INSUFFICIENT_RESOURCES;
        return 0;
    }

    driver_compat_windows_etw_registration_t *slot =
        &context->etw_registrations[free_slot];
    slot->reg_handle = WINDOWS_ETW_HANDLE_TOKEN_BASE + (uint64_t)free_slot;
    slot->enable_callback = callback;
    slot->callback_context = callback_context;
    for (uint32_t b = 0; b < 16U; ++b) slot->provider_guid[b] = guid[b];
    slot->active = 1U;
    if (write_guest_u64(guest, reg_handle_out, slot->reg_handle) != 0) {
        *slot = (driver_compat_windows_etw_registration_t){0};
        *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
        return 0;
    }
    *return_value = WINDOWS_STATUS_SUCCESS;
    return 0;
}

static int shim_etw_unregister(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t handle = guest->gpr[DRIVER_COMPAT_X64_RCX];

    if (!context || !return_value) return -1;
    *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
    if (context->current_irql != 0U) return 0;
    int slot = etw_find_active_slot(context, handle);
    if (slot < 0) {
        *return_value = WINDOWS_STATUS_INVALID_HANDLE;
        return 0;
    }
    context->etw_registrations[slot] =
        (driver_compat_windows_etw_registration_t){0};
    *return_value = WINDOWS_STATUS_SUCCESS;
    return 0;
}

static int shim_etw_set_information(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t handle = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint32_t info_class =
        (uint32_t)(guest->gpr[DRIVER_COMPAT_X64_RDX] & 0xFFFFFFFFU);
    uint64_t info_ptr = guest->gpr[DRIVER_COMPAT_X64_R8];
    uint32_t info_len =
        (uint32_t)(guest->gpr[DRIVER_COMPAT_X64_R9] & 0xFFFFFFFFU);

    if (!context || !return_value) return -1;
    *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
    if (context->current_irql != 0U) return 0;
    if (etw_find_active_slot(context, handle) < 0) {
        *return_value = WINDOWS_STATUS_INVALID_HANDLE;
        return 0;
    }
    if (info_class >= WINDOWS_EVENT_INFO_CLASS_MAX) return 0;
    if (!info_ptr || !info_len || info_len > WINDOWS_ETW_SET_INFO_MAX_BYTES ||
        !driver_compat_x64_guest_range_accessible(
            guest, info_ptr, info_len, DRIVER_COMPAT_X64_MEMORY_READ)) {
        *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
        return 0;
    }
    /* Minimal model never applies traits, binary track info or descriptor
     * type settings: return an explicit unsupported status, never success. */
    *return_value = WINDOWS_STATUS_NOT_SUPPORTED;
    return 0;
}

static int shim_etw_write_transfer(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t handle = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint64_t desc_addr = guest->gpr[DRIVER_COMPAT_X64_RDX];
    uint64_t activity_id = guest->gpr[DRIVER_COMPAT_X64_R8];
    uint64_t related_id = guest->gpr[DRIVER_COMPAT_X64_R9];
    uint64_t count_arg = 0, user_data = 0;

    if (!context || !return_value) return -1;
    *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
    /* WDK marks EtwWriteTransfer _IRQL_requires_max_(HIGH_LEVEL); context
     * validation already bounds current_irql to HIGH_LEVEL. */
    if (windows_argument(guest, 4U, &count_arg) != 0 ||
        windows_argument(guest, 5U, &user_data) != 0) {
        *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
        return 0;
    }
    if (etw_find_active_slot(context, handle) < 0) {
        *return_value = WINDOWS_STATUS_INVALID_HANDLE;
        return 0;
    }
    uint32_t count = (uint32_t)(count_arg & 0xFFFFFFFFU);
    if (!desc_addr ||
        !driver_compat_x64_guest_range_accessible(
            guest, desc_addr, 16U, DRIVER_COMPAT_X64_MEMORY_READ)) {
        *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
        return 0;
    }
    if ((activity_id &&
         !driver_compat_x64_guest_range_accessible(
             guest, activity_id, 16U, DRIVER_COMPAT_X64_MEMORY_READ)) ||
        (related_id &&
         !driver_compat_x64_guest_range_accessible(
             guest, related_id, 16U, DRIVER_COMPAT_X64_MEMORY_READ))) {
        *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
        return 0;
    }
    if (count > WINDOWS_ETW_USER_DATA_COUNT_MAX ||
        (count &&
         (!user_data ||
          !driver_compat_x64_guest_range_accessible(
              guest, user_data, (uint64_t)count * 16U,
              DRIVER_COMPAT_X64_MEMORY_READ)))) {
        *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
        return 0;
    }
    /* Never fake event delivery to a trace session or consumer. */
    *return_value = WINDOWS_STATUS_NOT_SUPPORTED;
    return 0;
}

static int shim_mm_get_system_routine_address(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t name_addr = guest ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0U;
    windows_guest_unicode_string_t us;
    uint8_t raw[64];
    uint16_t units[32];
    uint32_t target_shim_id = 0;

    if (!guest || !return_value) return -1;
    *return_value = 0U;
    if (!context || context->current_irql != 0U) return 0;
    if (!name_addr || read_guest_unicode_string(guest, name_addr, &us) != 0)
        return 0;
    if (!us.length || (us.length & 1U) || us.length > us.maximum_length ||
        us.length > sizeof(raw)) return 0;
    if (!us.buffer || (us.buffer & 1U) ||
        !driver_compat_x64_guest_range_accessible(
            guest, us.buffer, us.length, DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(guest, us.buffer, raw, us.length) != 0)
        return 0;
    uint32_t count = (uint32_t)us.length / 2U;
    for (uint32_t i = 0; i < count; ++i) units[i] = read_u16(raw + i * 2U);

    static const uint16_t rtl_get_version_units[13] = {
        'R', 't', 'l', 'G', 'e', 't', 'V', 'e', 'r', 's', 'i', 'o', 'n',
    };
    static const uint16_t ke_get_current_irql_units[16] = {
        'K', 'e', 'G', 'e', 't', 'C', 'u', 'r', 'r',
        'e', 'n', 't', 'I', 'r', 'q', 'l',
    };
    if (count == 13U) {
        uint32_t match = 1U;
        for (uint32_t i = 0; i < 13U; ++i)
            if (units[i] != rtl_get_version_units[i]) match = 0U;
        if (match) target_shim_id = DRIVER_COMPAT_WINDOWS_SHIM_RTL_GET_VERSION;
    } else if (count == 16U) {
        uint32_t match = 1U;
        for (uint32_t i = 0; i < 16U; ++i)
            if (units[i] != ke_get_current_irql_units[i]) match = 0U;
        if (match) target_shim_id = DRIVER_COMPAT_WINDOWS_SHIM_KE_GET_CURRENT_IRQL;
    }
    if (!target_shim_id) return 0;

    uint32_t found = guest->hostcall_count;
    if (found > DRIVER_COMPAT_X64_HOSTCALL_MAX)
        found = DRIVER_COMPAT_X64_HOSTCALL_MAX;
    for (uint32_t i = 0; i < found; ++i)
        if (guest->hostcall_ids[i] == target_shim_id) {
            if (!guest->hostcall_thunk_start) return 0;
            uint64_t thunk_addr =
                guest->hostcall_thunk_start +
                (uint64_t)i * DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
            if (thunk_addr >= guest->code_size || thunk_addr > UINT32_MAX ||
                !driver_compat_x64_is_verified_entry(guest, thunk_addr))
                return 0;
            *return_value = thunk_addr;
            return 0;
        }
    return 0;
}

#define WINDOWS_DBG_FORMAT_MAX_BYTES 256U
#define WINDOWS_DBG_VARARGS_MAX 8U
#define WINDOWS_DBG_STRING_ARG_MAX 255U
#define WINDOWS_DBG_WIDTH_MAX 32U
#define WINDOWS_STATUS_BUFFER_OVERFLOW_U 0x80000005U

static int dbg_trace_valid(
    const driver_compat_windows_driver_context_t *context) {
    if (!context || context->dbg_trace_reserved ||
        context->dbg_trace_head >= DRIVER_COMPAT_WINDOWS_DBG_TRACE_SLOTS ||
        context->dbg_trace_count > DRIVER_COMPAT_WINDOWS_DBG_TRACE_SLOTS)
        return 0;
    uint32_t slots = DRIVER_COMPAT_WINDOWS_DBG_TRACE_SLOTS;
    uint32_t oldest = (context->dbg_trace_head + slots -
                       context->dbg_trace_count) % slots;
    for (uint32_t i = 0; i < slots; ++i) {
        const driver_compat_windows_dbg_trace_entry_t *e =
            &context->dbg_trace[i];
        int expected_active = 0;
        if (context->dbg_trace_count) {
            for (uint32_t k = 0; k < context->dbg_trace_count; ++k)
                if ((oldest + k) % slots == i) expected_active = 1;
        }
        if (!expected_active) {
            if (e->active || e->reserved8[0] || e->reserved8[1] ||
                e->reserved8[2] || e->length_chars || e->component_id ||
                e->level)
                return 0;
            for (uint32_t b = 0; b < DRIVER_COMPAT_WINDOWS_DBG_TRACE_TEXT; ++b)
                if (e->text[b]) return 0;
        } else {
            if (e->active != 1U ||
                e->reserved8[0] || e->reserved8[1] || e->reserved8[2] ||
                e->length_chars >= DRIVER_COMPAT_WINDOWS_DBG_TRACE_TEXT)
                return 0;
            for (uint32_t b = 0; b < e->length_chars; ++b) {
                uint8_t c = (uint8_t)e->text[b];
                if (c < 0x20U || c > 0x7EU) return 0;
            }
            if (e->text[e->length_chars] != 0) return 0;
            for (uint32_t b = e->length_chars + 1U;
                 b < DRIVER_COMPAT_WINDOWS_DBG_TRACE_TEXT; ++b)
                if (e->text[b] != 0) return 0;
        }
    }
    return 1;
}

static int dbg_out_char(uint8_t out[], uint32_t *len, uint8_t c) {
    if (*len >= DRIVER_COMPAT_WINDOWS_DBG_TRACE_TEXT - 1U) return -1;
    out[(*len)++] = c;
    return 0;
}

static uint32_t dbg_format_unsigned(char tmp[], unsigned long long value,
                                    unsigned int base, int upper) {
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    uint32_t n = 0;
    do {
        uint32_t rem = (uint32_t)(value % base);
        tmp[n++] = digits[rem];
        value /= base;
    } while (value && n < 24U);
    return n;
}

static int shim_dbg_print_ex(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint32_t component_id =
        (uint32_t)(guest->gpr[DRIVER_COMPAT_X64_RCX] & 0xFFFFFFFFU);
    uint32_t level =
        (uint32_t)(guest->gpr[DRIVER_COMPAT_X64_RDX] & 0xFFFFFFFFU);
    uint64_t format_addr = guest->gpr[DRIVER_COMPAT_X64_R8];
    uint8_t fmt[WINDOWS_DBG_FORMAT_MAX_BYTES + 1U];
    uint8_t out[DRIVER_COMPAT_WINDOWS_DBG_TRACE_TEXT];
    uint32_t out_len = 0, fmt_len = 0, pos = 0, args_used = 0;
    uint32_t error_status = WINDOWS_STATUS_INVALID_PARAMETER;

    if (!context || !return_value) return -1;
    *return_value = WINDOWS_STATUS_INVALID_PARAMETER;

    for (; fmt_len < WINDOWS_DBG_FORMAT_MAX_BYTES; ++fmt_len) {
        if (!format_addr || format_addr > UINT64_MAX - fmt_len ||
            !driver_compat_x64_guest_range_accessible(
                guest, format_addr + fmt_len, 1U, DRIVER_COMPAT_X64_MEMORY_READ) ||
            driver_compat_x64_guest_copy_from(
                guest, format_addr + fmt_len, fmt + fmt_len, 1U) != 0) {
            error_status = WINDOWS_STATUS_INVALID_PARAMETER;
            goto fail;
        }
        if (!fmt[fmt_len]) break;
    }
    if (fmt_len >= WINDOWS_DBG_FORMAT_MAX_BYTES) {
        error_status = WINDOWS_STATUS_INVALID_PARAMETER;
        goto fail;
    }
    fmt[fmt_len] = 0U;

    while (pos < fmt_len) {
        uint8_t c = fmt[pos++];
        if (c != '%') {
            uint8_t emit_c = c;
            if (c == '\r' || c == '\n' || c == '\t') emit_c = ' ';
            else if (c < 0x20U || c > 0x7EU) {
                error_status = WINDOWS_STATUS_INVALID_PARAMETER;
                goto fail;
            }
            if (dbg_out_char(out, &out_len, emit_c) != 0) {
                error_status = WINDOWS_STATUS_BUFFER_OVERFLOW_U;
                goto fail;
            }
            continue;
        }
        if (pos < fmt_len && fmt[pos] == '%') {
            if (dbg_out_char(out, &out_len, '%') != 0) {
                error_status = WINDOWS_STATUS_BUFFER_OVERFLOW_U;
                goto fail;
            }
            pos++;
            continue;
        }

        uint32_t zero_pad = 0, width = 0, is_long = 0;
        if (pos < fmt_len && fmt[pos] == '0') {
            zero_pad = 1U;
            pos++;
        }
        while (pos < fmt_len && fmt[pos] >= '0' && fmt[pos] <= '9') {
            width = width * 10U + (uint32_t)(fmt[pos] - '0');
            if (width > WINDOWS_DBG_WIDTH_MAX) {
                error_status = WINDOWS_STATUS_INVALID_PARAMETER;
                goto fail;
            }
            pos++;
        }
        if (pos < fmt_len && fmt[pos] == 'l') {
            is_long = 1U;
            pos++;
            if (pos < fmt_len && fmt[pos] == 'l') {
                is_long = 2U;
                pos++;
            }
        } else if (pos + 2U < fmt_len && fmt[pos] == 'I' &&
                   fmt[pos + 1U] == '6' && fmt[pos + 2U] == '4') {
            is_long = 2U;
            pos += 3U;
        }
        if (pos >= fmt_len || fmt[pos] == 0U) {
            error_status = WINDOWS_STATUS_INVALID_PARAMETER;
            goto fail;
        }
        uint8_t conv = fmt[pos++];
        if (conv == 's') {
            if (is_long != 0U || args_used >= WINDOWS_DBG_VARARGS_MAX) {
                error_status = WINDOWS_STATUS_INVALID_PARAMETER;
                goto fail;
            }
            uint64_t str_addr = 0;
            if (windows_argument(guest, 3U + args_used, &str_addr) != 0) {
                error_status = WINDOWS_STATUS_INVALID_PARAMETER;
                goto fail;
            }
            args_used++;
            if (!str_addr || str_addr > UINT64_MAX - WINDOWS_DBG_STRING_ARG_MAX) {
                error_status = WINDOWS_STATUS_INVALID_PARAMETER;
                goto fail;
            }
            uint32_t k = 0;
            int terminated = 0;
            for (; k < WINDOWS_DBG_STRING_ARG_MAX; ++k) {
                uint8_t sc = 0;
                if (!driver_compat_x64_guest_range_accessible(
                        guest, str_addr + k, 1U, DRIVER_COMPAT_X64_MEMORY_READ) ||
                    driver_compat_x64_guest_copy_from(guest, str_addr + k,
                                                      &sc, 1U) != 0) {
                    error_status = WINDOWS_STATUS_INVALID_PARAMETER;
                    goto fail;
                }
                if (!sc) { terminated = 1; break; }
                uint8_t clean = (sc >= 0x20U && sc <= 0x7EU) ? sc : '.';
                if (dbg_out_char(out, &out_len, clean) != 0) {
                    error_status = WINDOWS_STATUS_BUFFER_OVERFLOW_U;
                    goto fail;
                }
            }
            if (!terminated) {
                error_status = WINDOWS_STATUS_INVALID_PARAMETER;
                goto fail;
            }
            continue;
        }
        if (conv != 'd' && conv != 'i' && conv != 'u' &&
            conv != 'x' && conv != 'X' && conv != 'p') {
            error_status = WINDOWS_STATUS_INVALID_PARAMETER;
            goto fail;
        }
        if (args_used >= WINDOWS_DBG_VARARGS_MAX) {
            error_status = WINDOWS_STATUS_INVALID_PARAMETER;
            goto fail;
        }
        uint64_t raw_val = 0;
        if (windows_argument(guest, 3U + args_used, &raw_val) != 0) {
            error_status = WINDOWS_STATUS_INVALID_PARAMETER;
            goto fail;
        }
        args_used++;

        char digits[24];
        char body[40];
        uint32_t nd = 0, blen = 0;
        int negative = 0;
        if (conv == 'd' || conv == 'i') {
            long long sv = (is_long == 2U) ? (long long)raw_val
                                           : (long long)(int)(uint32_t)raw_val;
            unsigned long long mag = (sv < 0)
                ? (0ULL - (unsigned long long)sv) : (unsigned long long)sv;
            if (sv < 0) negative = 1;
            nd = dbg_format_unsigned(digits, mag, 10U, 0);
        } else if (conv == 'u') {
            unsigned long long uv = is_long == 2U ? raw_val : (uint32_t)raw_val;
            nd = dbg_format_unsigned(digits, uv, 10U, 0);
        } else if (conv == 'x' || conv == 'X') {
            unsigned long long uv = is_long == 2U ? raw_val : (uint32_t)raw_val;
            nd = dbg_format_unsigned(digits, uv, 16U, conv == 'X');
        } else { /* 'p' */
            uint32_t rev[16];
            for (uint32_t h = 0; h < 16U; ++h)
                rev[h] = (uint32_t)((raw_val >> (h * 4U)) & 0xFU);
            body[blen++] = '0';
            body[blen++] = 'x';
            for (int h = 15; h >= 0; --h)
                body[blen++] = (char)(rev[h] < 10U
                    ? ('0' + rev[h]) : ('a' + (rev[h] - 10U)));
        }
        if (conv != 'p') {
            for (uint32_t d = 0; d < nd; ++d)
                body[blen++] = digits[nd - 1U - d];
        }
        uint32_t natural = blen + (negative ? 1U : 0U);
        uint32_t pad = (width > natural) ? (width - natural) : 0U;
        if (!zero_pad) {
            for (uint32_t d = 0; d < pad; ++d)
                if (dbg_out_char(out, &out_len, ' ') != 0) goto overflow;
        }
        if (negative)
            if (dbg_out_char(out, &out_len, '-') != 0) goto overflow;
        if (zero_pad) {
            for (uint32_t d = 0; d < pad; ++d)
                if (dbg_out_char(out, &out_len, '0') != 0) goto overflow;
        }
        for (uint32_t b = 0; b < blen; ++b)
            if (dbg_out_char(out, &out_len, (uint8_t)body[b]) != 0) goto overflow;
    }

    {
        uint32_t slot = context->dbg_trace_head;
        driver_compat_windows_dbg_trace_entry_t entry = {0};
        entry.active = 1U;
        entry.length_chars = out_len;
        entry.component_id = component_id;
        entry.level = level;
        for (uint32_t i = 0; i < out_len; ++i) entry.text[i] = (char)out[i];
        entry.text[out_len] = 0;
        context->dbg_trace[slot] = entry;
        context->dbg_trace_head = (slot + 1U) %
            DRIVER_COMPAT_WINDOWS_DBG_TRACE_SLOTS;
        if (context->dbg_trace_count < DRIVER_COMPAT_WINDOWS_DBG_TRACE_SLOTS)
            context->dbg_trace_count++;
        context->dbg_trace_accepted_total++;
        *return_value = WINDOWS_STATUS_SUCCESS;
    }
    return 0;

overflow:
    error_status = WINDOWS_STATUS_BUFFER_OVERFLOW_U;
fail:
    *return_value = error_status;
    return 0;
}

#define WINDOWS_APC_LEVEL_IRQL 1U

/* VOID routines: on invalid IRQL or unbalanced Leave fail closed via -1
 * hostcall rejection (DBT HOSTCALL_REJECTED guest fault) instead of touching
 * counters. No pending APCs are delivered on depth reaching zero because this
 * DBT sandbox has no APC delivery engine. */
static int shim_ke_enter_critical_region(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    (void)guest;
    if (!context || !return_value) return -1;
    if (context->current_irql > WINDOWS_APC_LEVEL_IRQL ||
        context->critical_region_depth >=
            DRIVER_COMPAT_WINDOWS_CRIT_REGION_MAX_DEPTH)
        return -1;
    context->critical_region_depth++;
    *return_value = 0U;
    return 0;
}

static int shim_ke_leave_critical_region(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    (void)guest;
    if (!context || !return_value) return -1;
    if (context->current_irql > WINDOWS_APC_LEVEL_IRQL ||
        context->critical_region_depth == 0U)
        return -1;
    context->critical_region_depth--;
    *return_value = 0U;
    return 0;
}

static int shim_io_create_symbolic_link(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t link_arg = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint64_t device_arg = guest->gpr[DRIVER_COMPAT_X64_RDX];
    uint16_t link_folded[DRIVER_COMPAT_WINDOWS_NAMESPACE_NAME_UNITS_MAX];
    uint16_t device_folded[DRIVER_COMPAT_WINDOWS_NAMESPACE_NAME_UNITS_MAX];
    uint32_t link_units = 0, device_units = 0;
    int32_t target_index = -1, free_link = -1;
    int rc_link, rc_dev;

    if (!context || !return_value) return -1;
    *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
    if (context->current_irql != 0U) return 0;
    rc_link = namespace_read_string_folded(guest, link_arg, 1, link_folded,
                                           &link_units);
    if (rc_link != 0) {
        *return_value = rc_link == 1 ? WINDOWS_STATUS_INVALID_PARAMETER
                                     : WINDOWS_STATUS_OBJECT_NAME_INVALID;
        return 0;
    }
    rc_dev = namespace_read_string_folded(guest, device_arg, 0, device_folded,
                                          &device_units);
    if (rc_dev != 0) {
        *return_value = rc_dev == 1 ? WINDOWS_STATUS_INVALID_PARAMETER
                                    : WINDOWS_STATUS_OBJECT_NAME_INVALID;
        return 0;
    }

    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_NAMESPACE_LINK_MAX; ++i) {
        const driver_compat_windows_symbolic_link_entry_t *l =
            &context->namespace_links[i];
        if (l->active &&
            namespace_folded_eq(l->link_name, l->link_name_units,
                                link_folded, link_units)) {
            *return_value = WINDOWS_STATUS_OBJECT_NAME_COLLISION;
            return 0;
        }
        if (!l->active && free_link < 0) free_link = (int32_t)i;
    }
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_NAMESPACE_DEVICE_MAX; ++i) {
        const driver_compat_windows_device_name_entry_t *d =
            &context->namespace_devices[i];
        if (d->active &&
            namespace_folded_eq(d->name, d->name_units,
                                device_folded, device_units)) {
            target_index = (int32_t)i;
            break;
        }
    }
    if (target_index < 0 ||
        !namespace_device_on_driver_chain(
            guest, context->namespace_devices[target_index].driver_object,
            context->namespace_devices[target_index].device_object) ||
        (context->driver_object &&
         context->namespace_devices[target_index].driver_object !=
             context->driver_object)) {
        *return_value = WINDOWS_STATUS_OBJECT_NAME_INVALID;
        return 0;
    }
    if (free_link < 0) {
        *return_value = WINDOWS_STATUS_INSUFFICIENT_RESOURCES;
        return 0;
    }

    driver_compat_windows_symbolic_link_entry_t *slot =
        &context->namespace_links[free_link];
    slot->link_name_units = link_units;
    slot->target_name_units = device_units;
    slot->target_device_object =
        context->namespace_devices[target_index].device_object;
    for (uint32_t i = 0; i < link_units; ++i)
        slot->link_name[i] = link_folded[i];
    for (uint32_t i = 0; i < device_units; ++i)
        slot->target_device_name[i] = device_folded[i];
    slot->reserved8[0] = slot->reserved8[1] = slot->reserved8[2] = 0U;
    slot->reserved32 = 0U;
    slot->active = 1U;
    *return_value = WINDOWS_STATUS_SUCCESS;
    return 0;
}

static int shim_io_delete_symbolic_link(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t link_arg = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint16_t link_folded[DRIVER_COMPAT_WINDOWS_NAMESPACE_NAME_UNITS_MAX];
    uint32_t link_units = 0;
    int rc_link;

    if (!context || !return_value) return -1;
    *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
    if (context->current_irql != 0U) return 0;
    rc_link = namespace_read_string_folded(guest, link_arg, 1, link_folded,
                                           &link_units);
    if (rc_link != 0) {
        *return_value = rc_link == 1 ? WINDOWS_STATUS_INVALID_PARAMETER
                                     : WINDOWS_STATUS_OBJECT_NAME_INVALID;
        return 0;
    }
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_NAMESPACE_LINK_MAX; ++i) {
        driver_compat_windows_symbolic_link_entry_t *l =
            &context->namespace_links[i];
        if (l->active &&
            namespace_folded_eq(l->link_name, l->link_name_units,
                                link_folded, link_units)) {
            *l = (driver_compat_windows_symbolic_link_entry_t){0};
            *return_value = WINDOWS_STATUS_SUCCESS;
            return 0;
        }
    }
    *return_value = WINDOWS_STATUS_OBJECT_NAME_NOT_FOUND;
    return 0;
}

/* KeBugCheckEx is NORETURN in NT. The sandbox never emulates a kernel crash by
 * returning to guest code; fail the hostcall so the DBT runner aborts the
 * guest instead of continuing after a bugcheck. */
static int shim_ke_bug_check_ex(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)guest;
    (void)operation_context;
    if (!return_value) return -1;
    *return_value = 0U;
    return -1;
}

/* __C_specific_handler dispatches SEH unwind handlers. This sandbox has no
 * SEH unwind engine; reject the hostcall instead of returning an
 * EXCEPTION_DISPOSITION (0/1) that would pretend unwind or continuation
 * succeeded. */
static int shim_c_specific_handler(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)guest;
    (void)operation_context;
    if (!return_value) return -1;
    *return_value = 0U;
    return -1;
}

int driver_compat_windows_shim_resolve_named_device(
    const driver_compat_windows_shim_binding_t *binding,
    const driver_compat_x64_instance_t *guest, uint64_t driver_object,
    const uint16_t *name_utf16, uint32_t name_units, uint32_t *status_out,
    uint32_t *device_index_out) {
    uint16_t link_folded[DRIVER_COMPAT_WINDOWS_NAMESPACE_NAME_UNITS_MAX];
    const driver_compat_windows_driver_context_t *context =
        binding ? binding->driver_context : 0;
    int found = -1;

    if (!binding || !guest || !name_utf16 || !status_out || !device_index_out ||
        !driver_object || !name_units ||
        name_units > DRIVER_COMPAT_WINDOWS_NAMESPACE_NAME_UNITS_MAX ||
        !driver_compat_windows_shim_binding_validate(binding) ||
        !context || !windows_driver_context_valid(context))
        return -1;
    *status_out = WINDOWS_STATUS_SUCCESS;
    *device_index_out = 0U;
    static const uint16_t dev_prefix[8] = {
        0x5CU, (uint16_t)'D', (uint16_t)'e', (uint16_t)'v',
        (uint16_t)'i', (uint16_t)'c', (uint16_t)'e', 0x5CU,
    };
    uint64_t target = 0;
    int direct_device = name_units > 8U;
    if (direct_device) {
        for (uint32_t i = 0; i < 8U; ++i) {
            if (namespace_ascii_fold(name_utf16[i]) !=
                namespace_ascii_fold(dev_prefix[i])) {
                direct_device = 0;
                break;
            }
        }
    }
    if (direct_device) {
        if (!namespace_fold_validate(name_utf16, name_units, 0, link_folded)) {
            *status_out = WINDOWS_STATUS_OBJECT_NAME_INVALID;
            return 0;
        }
        for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_NAMESPACE_DEVICE_MAX; ++i) {
            const driver_compat_windows_device_name_entry_t *d =
                &context->namespace_devices[i];
            if (d->active && d->driver_object == driver_object &&
                namespace_folded_eq(d->name, d->name_units,
                                    link_folded, name_units)) {
                target = d->device_object;
                break;
            }
        }
    } else {
        if (!namespace_fold_validate(name_utf16, name_units, 1, link_folded)) {
            *status_out = WINDOWS_STATUS_OBJECT_NAME_INVALID;
            return 0;
        }
        for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_NAMESPACE_LINK_MAX; ++i) {
            const driver_compat_windows_symbolic_link_entry_t *l =
                &context->namespace_links[i];
            if (l->active &&
                namespace_folded_eq(l->link_name, l->link_name_units,
                                    link_folded, name_units)) {
                found = (int)i;
                break;
            }
        }
        if (found >= 0)
            target = context->namespace_links[found].target_device_object;
    }
    if (!target) {
        *status_out = WINDOWS_STATUS_OBJECT_NAME_NOT_FOUND;
        return 0;
    }
    for (uint32_t index = 0; index < WINDOWS_DRIVER_DEVICE_LIMIT; ++index) {
        uint64_t dev = 0;
        uint32_t count = 0, type = 0, characteristics = 0, flags = 0;
        int rc = driver_compat_windows_shim_device_info(
            binding, guest, driver_object, index, &dev, &count, &type,
            &characteristics, &flags);
        if (rc == 1) break;
        if (rc != 0) return -1;
        if (dev == target) {
            *status_out = WINDOWS_STATUS_SUCCESS;
            *device_index_out = index;
            return 0;
        }
    }
    *status_out = WINDOWS_STATUS_OBJECT_NAME_NOT_FOUND;
    return 0;
}

static int shim_io_complete_request(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_shim_call_context_t *call_context =
        (driver_compat_windows_shim_call_context_t *)operation_context;
    driver_compat_windows_io_context_t *context =
        call_context && call_context->magic ==
                            DRIVER_COMPAT_WINDOWS_SHIM_CALL_CONTEXT_MAGIC
            ? call_context->operation_context : 0;
    uint64_t irp = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint8_t io_status[16];

    (void)guest->gpr[DRIVER_COMPAT_X64_RDX]; /* PriorityBoost has no host effect. */
    if (!context || context->magic != DRIVER_COMPAT_WINDOWS_IO_CONTEXT_MAGIC ||
        !context->active || context->completed || irp != context->irp_address ||
        (context->major_function == WINDOWS_IRP_MJ_PNP &&
         ((context->minor_function != WINDOWS_IRP_MN_START_DEVICE &&
           context->minor_function !=
               DRIVER_COMPAT_WINDOWS_PNP_MINOR_REMOVE_DEVICE) ||
          context->lower_call_count != 1U)) ||
        irp > UINT64_MAX - WINDOWS_IRP_IO_STATUS_OFFSET ||
        !driver_compat_x64_guest_range_accessible(
            guest, irp + WINDOWS_IRP_IO_STATUS_OFFSET, sizeof(io_status),
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(
            guest, irp + WINDOWS_IRP_IO_STATUS_OFFSET,
            io_status, sizeof(io_status)) != 0)
        return -1;

    uint32_t completion_status = read_u32(io_status);
    /* This profile only models synchronous completion. STATUS_PENDING means
     * the driver retained the IRP for a later IofCompleteRequest, but the
     * runner drops the IRP/stack and its buffers as soon as dispatch returns.
     * Accepting it here would report a completed request to the host while the
     * guest can still reference released memory. Fail closed instead. */
    if (completion_status == WINDOWS_STATUS_PENDING) return -1;
    context->io_status = (int32_t)completion_status;
    context->information = read_u64(io_status + 8U);
    if (context->information > context->information_limit) return -1;
    context->completed = 1U;
    *return_value = 0;
    return 0;
}

static int shim_io_call_driver(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_shim_call_context_t *call_context =
        (driver_compat_windows_shim_call_context_t *)operation_context;
    driver_compat_windows_io_context_t *io =
        call_context && call_context->magic ==
                            DRIVER_COMPAT_WINDOWS_SHIM_CALL_CONTEXT_MAGIC
            ? call_context->operation_context : 0;
    driver_compat_windows_driver_context_t *driver_context =
        call_context && call_context->magic ==
                            DRIVER_COMPAT_WINDOWS_SHIM_CALL_CONTEXT_MAGIC
            ? call_context->driver_context : 0;
    uint64_t target;
    uint64_t irp_address;
    uint8_t irp[WINDOWS_IRP_SIZE];
    uint8_t lower_stack[WINDOWS_IO_STACK_LOCATION_SIZE];
    uint8_t raw[WINDOWS_CM_RESOURCE_LIST_SIZE];
    uint8_t translated[WINDOWS_CM_RESOURCE_LIST_SIZE];
    uint8_t expected_raw[WINDOWS_CM_RESOURCE_LIST_SIZE];
    uint8_t expected_translated[WINDOWS_CM_RESOURCE_LIST_SIZE];
    uint64_t stack_base, fdo_stack, current_stack;
    uint8_t current_location = 0;
    uint8_t minor_function;
    int start_request, remove_request;

    if (!guest || !return_value || !io || !driver_context) return -1;
    target = guest->gpr[DRIVER_COMPAT_X64_RCX];
    irp_address = guest->gpr[DRIVER_COMPAT_X64_RDX];
    start_request = io->minor_function == WINDOWS_IRP_MN_START_DEVICE &&
                    driver_context->pnp_started == 2U;
    remove_request = io->minor_function ==
                         DRIVER_COMPAT_WINDOWS_PNP_MINOR_REMOVE_DEVICE &&
                     driver_context->pnp_started == 3U;
    minor_function = (uint8_t)io->minor_function;
    if (io->magic != DRIVER_COMPAT_WINDOWS_IO_CONTEXT_MAGIC || !io->active ||
        io->completed || io->major_function != WINDOWS_IRP_MJ_PNP ||
        (!start_request && !remove_request) ||
        io->lower_call_count || irp_address != io->irp_address ||
        target != driver_context->physical_device_object ||
        driver_context->attached_device_object != io->device_object ||
        driver_context->lower_device_object != target ||
        driver_context->current_irql != 0U || driver_context->spinlock_depth ||
        driver_context->irql_depth ||
        irp_address > UINT64_MAX - WINDOWS_PNP_START_PACKET_SIZE ||
        !driver_compat_x64_guest_range_accessible(
            guest, irp_address, WINDOWS_PNP_START_PACKET_SIZE,
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_range_accessible(
            guest, irp_address, WINDOWS_PNP_START_PACKET_SIZE,
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        driver_compat_x64_guest_copy_from(guest, irp_address, irp,
                                          sizeof(irp)) != 0)
        return -1;
    stack_base = irp_address + WINDOWS_IRP_SIZE;
    fdo_stack = stack_base + WINDOWS_IO_STACK_LOCATION_SIZE;
    current_stack = read_u64(irp + WINDOWS_IRP_CURRENT_STACK_OFFSET);
    current_location = irp[WINDOWS_IRP_CURRENT_LOCATION_OFFSET];
    if (read_u16(irp) != WINDOWS_IRP_TYPE ||
        read_u16(irp + 2U) != WINDOWS_IRP_SIZE ||
        irp[WINDOWS_IRP_STACK_COUNT_OFFSET] != WINDOWS_IO_STACK_SLOTS ||
        current_location < 1U || current_location > 3U ||
        (current_stack != stack_base && current_stack != fdo_stack &&
         current_stack != fdo_stack + WINDOWS_IO_STACK_LOCATION_SIZE) ||
        driver_compat_x64_guest_copy_from(guest, stack_base, lower_stack,
                                          sizeof(lower_stack)) != 0 ||
        (read_u64(lower_stack + WINDOWS_IO_STACK_DEVICE_OFFSET) != target &&
         read_u64(lower_stack + WINDOWS_IO_STACK_DEVICE_OFFSET) !=
             driver_context->attached_device_object) ||
        lower_stack[WINDOWS_IO_STACK_MAJOR_OFFSET] != WINDOWS_IRP_MJ_PNP ||
        lower_stack[WINDOWS_IO_STACK_MAJOR_OFFSET + 1U] !=
            minor_function)
        return -1;
    if (start_request) {
        io->raw_resource_list = irp_address + WINDOWS_IRP_SIZE +
                                WINDOWS_IO_STACK_TOTAL_SIZE;
        io->translated_resource_list = io->raw_resource_list +
                                      WINDOWS_CM_RESOURCE_LIST_SIZE;
        if (read_u64(lower_stack + WINDOWS_IO_STACK_PARAMETERS_OFFSET) !=
                io->raw_resource_list ||
            read_u64(lower_stack + WINDOWS_IO_STACK_PARAMETERS_OFFSET + 8U) !=
                io->translated_resource_list ||
            driver_compat_x64_guest_copy_from(guest, io->raw_resource_list,
                                              raw, sizeof(raw)) != 0 ||
            driver_compat_x64_guest_copy_from(
                guest, io->translated_resource_list, translated,
                sizeof(translated)) != 0 ||
            windows_pnp_resource_lists(driver_context, expected_raw,
                                       expected_translated) != 0)
            return -1;
        for (uint32_t i = 0; i < WINDOWS_CM_RESOURCE_LIST_SIZE; ++i) {
            if (raw[i] != expected_raw[i] ||
                translated[i] != expected_translated[i])
                return -1;
        }
    } else {
        if (io->raw_resource_list || io->translated_resource_list ||
            read_u64(lower_stack + WINDOWS_IO_STACK_PARAMETERS_OFFSET) ||
            read_u64(lower_stack + WINDOWS_IO_STACK_PARAMETERS_OFFSET + 8U))
            return -1;
        for (uint32_t i = 0; i < 2U * WINDOWS_CM_RESOURCE_LIST_SIZE; ++i) {
            uint8_t byte;
            if (driver_compat_x64_guest_copy_from(
                    guest, irp_address + WINDOWS_IRP_SIZE +
                               WINDOWS_IO_STACK_TOTAL_SIZE + i,
                    &byte, sizeof(byte)) != 0 || byte != 0U)
                return -1;
        }
    }
    if (read_u64(lower_stack + WINDOWS_IO_STACK_COMPLETION_OFFSET) != 0U ||
        lower_stack[WINDOWS_IO_STACK_CONTROL_OFFSET] != 0U) {
        io->completion_unsupported = 1U;
        return -1;
    }
    /* The compatibility bus answers this one PnP request synchronously. */
    uint8_t io_status[16] = {0};
    uint8_t fdo_location = WINDOWS_IO_STACK_SLOTS;
    write_u32(io_status, WINDOWS_STATUS_SUCCESS);
    if (write_guest_u64(guest, stack_base +
            WINDOWS_IO_STACK_DEVICE_OFFSET, target) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, irp_address + WINDOWS_IRP_IO_STATUS_OFFSET,
            io_status, sizeof(io_status)) != 0 ||
        write_guest_u64(guest, irp_address +
            WINDOWS_IRP_CURRENT_STACK_OFFSET, fdo_stack) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, irp_address + WINDOWS_IRP_CURRENT_LOCATION_OFFSET,
            &fdo_location, sizeof(fdo_location)) != 0)
        return -1;
    io->io_status = (int32_t)WINDOWS_STATUS_SUCCESS;
    io->information = 0U;
    io->lower_call_count = 1U;
    *return_value = WINDOWS_STATUS_SUCCESS;
    return 0;
}

/* IoForwardIrpSynchronously is the synchronous variant used by filter drivers
 * to pass a PnP request to the lower device. Reuse the bounded single-PDO
 * synchronous completion path and translate its status result to the BOOLEAN
 * return ABI. Only the same single FDO/PDO start/remove requests are
 * forwarded; other IRPs return FALSE. */
static int shim_io_forward_irp_synchronously(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    uint64_t status = 0;
    if (!guest || !return_value) return -1;
    if (shim_io_call_driver(guest, &status, operation_context) != 0 ||
        status != WINDOWS_STATUS_SUCCESS) {
        *return_value = 0U; /* BOOLEAN FALSE: not forwarded synchronously. */
        return 0;
    }
    *return_value = 1U; /* BOOLEAN TRUE: lower PDO completed synchronously. */
    return 0;
}

/* NT 6.0 and later retain this legacy export as a no-op. Tie the no-op to
 * the active, trusted power IRP so it cannot bless another request path. */
static int shim_po_start_next_power_irp(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_shim_call_context_t *call_context =
        (driver_compat_windows_shim_call_context_t *)operation_context;
    driver_compat_windows_io_context_t *io =
        call_context && call_context->magic ==
                            DRIVER_COMPAT_WINDOWS_SHIM_CALL_CONTEXT_MAGIC
            ? call_context->operation_context : 0;
    if (!guest || !return_value || !io ||
        io->magic != DRIVER_COMPAT_WINDOWS_IO_CONTEXT_MAGIC ||
        !io->active || io->completed ||
        io->major_function != WINDOWS_IRP_MJ_POWER ||
        guest->gpr[DRIVER_COMPAT_X64_RCX] != io->irp_address)
        return -1;
    *return_value = 0U;
    return 0;
}

/* This is only the pinned profile's synthetic-PDO query for the fixed working
 * device state. It performs no ACPI or hardware transition; other power
 * minors and states remain unsupported. */
static int shim_po_call_driver(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_shim_call_context_t *call_context =
        (driver_compat_windows_shim_call_context_t *)operation_context;
    driver_compat_windows_io_context_t *io =
        call_context && call_context->magic ==
                            DRIVER_COMPAT_WINDOWS_SHIM_CALL_CONTEXT_MAGIC
            ? call_context->operation_context : 0;
    driver_compat_windows_driver_context_t *driver =
        call_context && call_context->magic ==
                            DRIVER_COMPAT_WINDOWS_SHIM_CALL_CONTEXT_MAGIC
            ? call_context->driver_context : 0;
    uint64_t target, irp_address, stack_base, fdo_stack, current_stack;
    uint8_t irp[WINDOWS_IRP_SIZE];
    uint8_t lower_stack[WINDOWS_IO_STACK_LOCATION_SIZE];
    uint8_t fdo_stack_bytes[WINDOWS_IO_STACK_LOCATION_SIZE];
    uint8_t io_status[16] = {0};
    uint8_t current_location = 0U;
    windows_guest_device_object_prefix_t pdo_prefix, fdo_prefix;

    if (!guest || !return_value || !io || !driver ||
        io->magic != DRIVER_COMPAT_WINDOWS_IO_CONTEXT_MAGIC || !io->active ||
        io->completed || io->major_function != WINDOWS_IRP_MJ_POWER ||
        io->minor_function != DRIVER_COMPAT_WINDOWS_POWER_MINOR_QUERY ||
        io->lower_call_count || driver->pnp_started != 1U ||
        driver->current_irql || driver->spinlock_depth || driver->irql_depth)
        return -1;
    target = guest->gpr[DRIVER_COMPAT_X64_RCX];
    irp_address = guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (target != driver->physical_device_object ||
        target != driver->lower_device_object ||
        driver->attached_device_object != io->device_object ||
        read_guest_device_prefix(guest, target, &pdo_prefix) != 0 ||
        pdo_prefix.type != WINDOWS_IO_TYPE_DEVICE ||
        pdo_prefix.size != WINDOWS_DEVICE_OBJECT_SIZE ||
        pdo_prefix.driver_object != driver->bus_driver_object ||
        pdo_prefix.attached_device != io->device_object ||
        read_guest_device_prefix(guest, io->device_object, &fdo_prefix) != 0 ||
        fdo_prefix.type != WINDOWS_IO_TYPE_DEVICE ||
        fdo_prefix.size != WINDOWS_DEVICE_OBJECT_SIZE ||
        fdo_prefix.driver_object != driver->driver_object ||
        (fdo_prefix.flags & DRIVER_COMPAT_WINDOWS_DO_DEVICE_INITIALIZING) ||
        windows_driver_owns_device(guest, driver->driver_object,
                                   io->device_object, 0) != 1 ||
        irp_address != io->irp_address ||
        irp_address > UINT64_MAX - WINDOWS_IRP_SIZE -
                          2U * WINDOWS_IO_STACK_LOCATION_SIZE ||
        !driver_compat_x64_guest_range_accessible(
            guest, irp_address,
            WINDOWS_IRP_SIZE + 2U * WINDOWS_IO_STACK_LOCATION_SIZE,
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_range_accessible(
            guest, irp_address,
            WINDOWS_IRP_SIZE + 2U * WINDOWS_IO_STACK_LOCATION_SIZE,
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        driver_compat_x64_guest_copy_from(guest, irp_address, irp,
                                          sizeof(irp)) != 0)
        return -1;
    stack_base = irp_address + WINDOWS_IRP_SIZE;
    fdo_stack = stack_base + WINDOWS_IO_STACK_LOCATION_SIZE;
    current_stack = read_u64(irp + WINDOWS_IRP_CURRENT_STACK_OFFSET);
    current_location = irp[WINDOWS_IRP_CURRENT_LOCATION_OFFSET];
    if (read_u16(irp) != WINDOWS_IRP_TYPE ||
        read_u16(irp + 2U) != WINDOWS_IRP_SIZE ||
        irp[WINDOWS_IRP_STACK_COUNT_OFFSET] != WINDOWS_IO_STACK_SLOTS ||
        current_location != WINDOWS_IO_STACK_SLOTS + 1U ||
        current_stack != fdo_stack + WINDOWS_IO_STACK_LOCATION_SIZE ||
        driver_compat_x64_guest_copy_from(guest, stack_base, lower_stack,
                                          sizeof(lower_stack)) != 0 ||
        driver_compat_x64_guest_copy_from(guest, fdo_stack, fdo_stack_bytes,
                                          sizeof(fdo_stack_bytes)) != 0)
        return -1;

    const uint8_t *stacks[] = {lower_stack, fdo_stack_bytes};
    const uint64_t devices[] = {target, io->device_object};
    for (uint32_t i = 0U; i < WINDOWS_IO_STACK_SLOTS; ++i) {
        const uint8_t *stack = stacks[i];
        uint32_t parameters = WINDOWS_IO_STACK_PARAMETERS_OFFSET;
        if (stack[WINDOWS_IO_STACK_MAJOR_OFFSET] != WINDOWS_IRP_MJ_POWER ||
            stack[WINDOWS_IO_STACK_MAJOR_OFFSET + 1U] !=
                DRIVER_COMPAT_WINDOWS_POWER_MINOR_QUERY ||
            read_u64(stack + WINDOWS_IO_STACK_DEVICE_OFFSET) != devices[i] ||
            read_u32(stack + parameters) != 0U || /* SystemContext */
            read_u32(stack + parameters + 4U) != 1U || /* DevicePowerState */
            read_u32(stack + parameters + 8U) != 1U || /* PowerDeviceD0 */
            read_u32(stack + parameters + 12U) != 0U || /* ShutdownType */
            read_u64(stack + WINDOWS_IO_STACK_COMPLETION_OFFSET) != 0U ||
            stack[WINDOWS_IO_STACK_CONTROL_OFFSET] != 0U)
            return -1;
    }

    write_u32(io_status, WINDOWS_STATUS_SUCCESS);
    uint8_t completed_location = WINDOWS_IO_STACK_SLOTS;
    if (driver_compat_x64_guest_copy_to(
            guest, irp_address + WINDOWS_IRP_IO_STATUS_OFFSET,
            io_status, sizeof(io_status)) != 0 ||
        write_guest_u64(guest, irp_address + WINDOWS_IRP_CURRENT_STACK_OFFSET,
                        fdo_stack) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, irp_address + WINDOWS_IRP_CURRENT_LOCATION_OFFSET,
            &completed_location, sizeof(completed_location)) != 0)
        return -1;
    io->io_status = (int32_t)WINDOWS_STATUS_SUCCESS;
    io->information = 0U;
    io->lower_call_count = 1U;
    io->completed = 1U;
    *return_value = WINDOWS_STATUS_SUCCESS;
    return 0;
}

enum {
    WINDOWS_SPINLOCK_ACQUIRE_NORMAL = 1U,
    WINDOWS_SPINLOCK_ACQUIRE_RAISE_TO_DPC = 2U,
    WINDOWS_SPINLOCK_ACQUIRE_AT_DPC = 3U,
    WINDOWS_SPINLOCK_TRY_ACQUIRE_AT_DPC = 4U,
    WINDOWS_SPINLOCK_ACQUIRE_STORPORT = 5U,
};

enum {
    WINDOWS_STORPORT_DPC_LOCK = 1U,
    WINDOWS_STORPORT_START_IO_LOCK = 2U,
    WINDOWS_STORPORT_INTERRUPT_LOCK = 3U,
    WINDOWS_STORPORT_MSI_LOCK = 4U,
};

#define WINDOWS_WORK_ITEM_POOL_TAG 0x6B4F4977U
#define WINDOWS_WORK_ITEM_POOL_BYTES 64U
#define WINDOWS_WORK_ITEM_TYPE_DELAYED_QUEUE 1U
#define WINDOWS_WQI_STRUCT_BYTES 32U
#define WINDOWS_WI_EX_KIND_FLAG 0x100U

static uint32_t windows_work_item_span_bytes(uint32_t kind) {
    return (kind & 0xFFU) == 2U ? WINDOWS_WQI_STRUCT_BYTES
                                : WINDOWS_WORK_ITEM_POOL_BYTES;
}

static int windows_work_item_entry_is_zero(
    const driver_compat_windows_work_item_entry_t *entry) {
    return entry->handle == 0U && entry->device_object == 0U &&
           entry->callback == 0U && entry->context_arg == 0U &&
           entry->queue_order == 0U && entry->queued == 0U &&
           entry->running == 0U && entry->freed_pending == 0U &&
           entry->kind == 0U;
}

static int windows_work_item_table_valid(
    const driver_compat_windows_driver_context_t *context) {
    uint32_t running_count = 0U;
    if (!context ||
        context->work_item_count > DRIVER_COMPAT_WINDOWS_WORK_ITEM_MAX ||
        context->work_item_reserved != 0U ||
        context->work_item_quiescing > 1U ||
        context->work_item_quiescing_reserved != 0U)
        return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_WORK_ITEM_MAX; ++i) {
        const driver_compat_windows_work_item_entry_t *entry =
            &context->work_items[i];
        if (i >= context->work_item_count) {
            if (!windows_work_item_entry_is_zero(entry)) return 0;
            continue;
        }
        uint32_t origin = entry->kind & 0xFFU;
        if (!entry->handle || entry->handle > UINT32_MAX ||
            (entry->kind != 0U && entry->kind != 1U && entry->kind != 2U &&
             entry->kind != WINDOWS_WI_EX_KIND_FLAG &&
             entry->kind != (WINDOWS_WI_EX_KIND_FLAG | 1U)) ||
            (origin == 0U ? (entry->handle & 15U) : (entry->handle & 7U)) ||
            (origin == 2U
                ? (entry->device_object != 0U)
                : (!entry->device_object || entry->device_object > UINT32_MAX)) ||
            entry->queued > 1U || entry->running > 1U ||
            entry->freed_pending > 1U)
            return 0;
        if (entry->queued) {
            if (!entry->callback || !entry->queue_order ||
                entry->queue_order > context->work_item_queue_order)
                return 0;
        } else if (entry->callback || entry->context_arg || entry->queue_order) {
            return 0;
        }
        if (entry->freed_pending &&
            (!entry->running || entry->queued ||
             entry->handle != context->active_work_item_handle))
            return 0;
        if (entry->running) ++running_count;
        uint32_t span_i = windows_work_item_span_bytes(entry->kind);
        for (uint32_t j = 0; j < i; ++j) {
            uint64_t h = context->work_items[j].handle;
            uint64_t other_end = h + windows_work_item_span_bytes(
                context->work_items[j].kind);
            if (entry->handle < other_end && h < entry->handle + span_i)
                return 0;
        }
    }
    if (running_count > 1U) return 0;
    if (!context->active_work_item_handle)
        return running_count == 0U;
    if (running_count != 1U) return 0;
    for (uint32_t i = 0; i < context->work_item_count; ++i)
        if (context->work_items[i].handle == context->active_work_item_handle)
            return context->work_items[i].running == 1U;
    return 0;
}

static int windows_dpc_table_valid(
    const driver_compat_windows_driver_context_t *context) {
    if (!context || context->dpc_count > DRIVER_COMPAT_WINDOWS_DPC_MAX ||
        context->dpc_reserved)
        return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_DPC_MAX; ++i) {
        const driver_compat_windows_dpc_entry_t *entry = &context->dpcs[i];
        if (i >= context->dpc_count) {
            if (entry->guest_address || entry->deferred_routine ||
                entry->deferred_context || entry->system_argument1 ||
                entry->system_argument2 || entry->queue_order ||
                entry->initialized || entry->pending || entry->running ||
                entry->kind)
                return 0;
            continue;
        }
        if (!entry->initialized || !entry->guest_address ||
            entry->guest_address > UINT32_MAX - sizeof(uint64_t) ||
            (entry->guest_address & 7U) || !entry->deferred_routine ||
            entry->deferred_routine > UINT32_MAX || entry->pending > 1U ||
            entry->running > 1U || entry->kind > 1U ||
            (entry->pending != (entry->queue_order != 0U)) ||
            (!entry->pending &&
             (entry->system_argument1 || entry->system_argument2)) ||
            (entry->pending &&
             entry->queue_order > context->dpc_queue_order))
            return 0;
        for (uint32_t j = 0; j < i; ++j)
            if (context->dpcs[j].guest_address == entry->guest_address)
                return 0;
    }
    return 1;
}

static int windows_driver_context_valid(
    const driver_compat_windows_driver_context_t *context) {
    uint32_t timer_count = 0U;
    if (!context || !windows_dpc_table_valid(context) ||
        !windows_work_item_table_valid(context) ||
        context->storport_msi_count > DRIVER_COMPAT_WINDOWS_STORPORT_MSI_MAX ||
        context->storport_msi_reserved ||
        context->storport_interrupt_sync_mode >
            DRIVER_COMPAT_WINDOWS_STORPORT_INTERRUPT_SYNC_PER_MESSAGE ||
        (context->storport_active_message &&
         (context->storport_active_message > context->storport_msi_count ||
          context->current_irql < DRIVER_COMPAT_WINDOWS_STORPORT_MESSAGE_IRQL)) ||
        context->abi_version !=
                        DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION ||
        context->active_mapping_count >
            DRIVER_COMPAT_WINDOWS_MMIO_MAPPING_MAX ||
        context->pnp_started > 4U ||
        context->spinlock_depth >
            DRIVER_COMPAT_WINDOWS_SPINLOCK_DEPTH_MAX ||
        context->irql_depth > DRIVER_COMPAT_WINDOWS_IRQL_DEPTH_MAX ||
        context->current_irql > DRIVER_COMPAT_WINDOWS_HIGH_LEVEL ||
        context->dma_page_quota > DRIVER_COMPAT_WINDOWS_DMA_MAX_PAGES ||
        context->dma_active_pages > context->dma_page_quota ||
        context->storport_find_adapter_active > 1U ||
        context->storport_passive_initialize_enabled > 1U ||
        context->storport_initialize_active > 1U ||
        context->storport_passive_initialize_active > 1U ||
        context->storport_reserved_initialize ||
        context->storport_pause_active > 1U ||
        context->storport_pause_reserved ||
        (!context->storport_pause_active &&
         context->storport_pause_deadline_ticks) ||
        (context->storport_pause_active &&
         (!context->storport.registered ||
          !context->storport_adapter_extension)) ||
        (context->storport_passive_initialize_active &&
         !context->storport_passive_initialize_enabled) ||
        ((context->storport_passive_initialize_enabled == 0U) !=
         (context->storport_passive_initialize_callback == 0U)) ||
        (context->storport_passive_initialize_callback &&
         context->storport_passive_initialize_callback > UINT32_MAX) ||
        context->storport_request_active > 1U ||
        context->storport_request_completed > 1U ||
        context->storport_notification_trace_count >
            DRIVER_COMPAT_WINDOWS_STORPORT_NOTIFICATION_TRACE_MAX ||
        context->storport_notification_trace_reserved ||
        context->storport_query_trace_count > DRIVER_COMPAT_WINDOWS_STORPORT_QUERY_TRACE_MAX ||
        context->storport_query_trace_next >= DRIVER_COMPAT_WINDOWS_STORPORT_QUERY_TRACE_MAX ||
        context->storport_fault.description_length >
            DRIVER_COMPAT_WINDOWS_STORPORT_FAULT_TEXT_MAX ||
        context->storport_fault.additional_length >
            DRIVER_COMPAT_WINDOWS_STORPORT_FAULT_DATA_MAX ||
        context->storport_fault.critical_length >
            DRIVER_COMPAT_WINDOWS_STORPORT_FAULT_DATA_MAX ||
        context->storport_feature_count > 64U || context->storport_feature_reserved ||
        (context->storport_feature_count < 64U &&
         (context->storport_feature_mask >> context->storport_feature_count)) ||
        context->storport_timer_count >
            DRIVER_COMPAT_WINDOWS_STORPORT_TIMER_MAX ||
        context->storport_timer_reserved ||
        context->storport_request_physical_address_used > 7U ||
        context->storport_request_extension_reserved ||
        context->attached_device_reference_reserved ||
        context->attached_device_reference_count >= INT32_MAX ||
        context->ke_mutex_reserved ||
        context->ke_mutex_recursion_depth > INT32_MAX ||
        ((!context->ke_mutex_recursion_depth) !=
         (!context->ke_mutex_owner_token)) ||
        (context->ke_mutex_address &&
         ((context->ke_mutex_address & 7U) ||
          context->ke_mutex_address > UINT32_MAX - WINDOWS_KMUTEX_SIZE)) ||
        (!context->ke_mutex_address &&
         (context->ke_mutex_recursion_depth ||
          context->ke_mutex_owner_token)) ||
        (context->ke_mutex_owner_token &&
         ((context->ke_mutex_owner_token & 7U) ||
          context->ke_mutex_owner_token > UINT32_MAX - sizeof(uint64_t))) ||
        (!context->attached_device_object &&
         context->attached_device_reference_count) ||
        (context->pnp_started == 4U &&
         context->attached_device_reference_count) ||
        ((context->storport_request_active == 0U) !=
         (context->storport_active_srb == 0U)) ||
        (!context->storport_request_active &&
         context->storport_request_completed) ||
        (!context->storport_request_active &&
         (context->storport_request_data_guest ||
          context->storport_request_data_iova ||
          context->storport_request_sg_list ||
          context->storport_request_data_length ||
          context->storport_request_physical_address_used)) ||
        (!context->storport_request_data_length &&
         (context->storport_request_data_guest ||
          context->storport_request_data_iova ||
          context->storport_request_sg_list)) ||
        ((context->storport_request_extension_size == 0U) !=
         (context->storport_request_extension_guest == 0U)) ||
        ((context->storport_request_extension_size == 0U) !=
         (context->storport_request_extension_iova == 0U)) ||
        (context->storport_request_extension_size &&
         (context->storport_request_extension_size !=
              context->storport.srb_extension_size ||
          context->storport_request_extension_guest !=
              DRIVER_COMPAT_WINDOWS_SRB_EXTENSION_DMA_GUEST_BASE +
                  DRIVER_COMPAT_WINDOWS_SRB_EXTENSION_DMA_OFFSET ||
          context->storport_request_extension_guest >
              UINT64_MAX - context->storport_request_extension_size ||
          context->storport_request_extension_iova >
              UINT64_MAX - context->storport_request_extension_size ||
          !context->dma_page_quota ||
          context->dma_address_bits < 32U ||
          context->dma_address_bits > 48U ||
          context->storport_request_extension_iova >=
              (1ULL << context->dma_address_bits) ||
          context->storport_request_extension_size >
              (1ULL << context->dma_address_bits) -
                  context->storport_request_extension_iova)) ||
        (context->storport_request_data_length &&
         (!context->storport_request_data_guest ||
          !context->storport_request_data_iova ||
          !context->dma_page_quota ||
          context->dma_address_bits < 32U ||
          context->dma_address_bits > 48U ||
          (context->storport_request_data_guest &
           (DRIVER_DMA_PAGE_SIZE - 1U)) ||
          (context->storport_request_data_iova &
           (DRIVER_DMA_PAGE_SIZE - 1U)) ||
          context->storport_request_data_length >
              DRIVER_COMPAT_WINDOWS_STORPORT_REQUEST_MAX_BYTES ||
          context->storport_request_data_guest > UINT64_MAX -
              context->storport_request_data_length ||
          context->storport_request_data_iova > UINT64_MAX -
              context->storport_request_data_length ||
          context->storport_request_data_iova >=
              (1ULL << context->dma_address_bits) ||
          context->storport_request_data_length >
              (1ULL << context->dma_address_bits) -
                  context->storport_request_data_iova)) ||
        (context->storport_request_sg_list &&
         (!context->storport_request_data_length ||
          context->storport_request_sg_list >
              UINT32_MAX - WINDOWS_STORPORT_SG_LIST_SIZE ||
          (context->storport_request_sg_list & 7U))) ||
        (context->storport_request_active &&
         (!context->storport.registered ||
          !context->storport_adapter_extension ||
          context->storport_active_srb > UINT32_MAX ||
          (context->storport_active_srb & 7U))) ||
        (context->storport_adapter_extension &&
         (!context->storport.registered ||
          context->storport_adapter_extension > UINT32_MAX ||
          (context->storport_adapter_extension & 7U))) ||
        (context->storport_initialize_active &&
         (!context->storport_adapter_extension ||
          context->current_irql <= DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL)) ||
        context->reserved_dma ||
        context->storport_registration_error > 6U ||
        context->reserved_registry ||
        context->storport_registry_buffer_size >
            WINDOWS_STORPORT_REGISTRY_BUFFER_MAX ||
        ((context->storport_registry_buffer == 0) !=
         (context->storport_registry_buffer_size == 0)) ||
        (context->storport_registry_buffer &&
         (!context->storport.registered ||
          context->storport_registry_buffer > UINT32_MAX ||
          context->storport_registry_buffer_size == 0)) ||
        context->storport_pool_allocation_count >
            DRIVER_COMPAT_WINDOWS_STORPORT_POOL_MAX ||
        context->reserved_pool ||
        (context->storport_pool_allocation_count &&
         !context->storport.registered) ||
        !windows_storport_registration_valid(&context->storport) ||
        (context->spinlock_depth && context->current_irql < 2U) ||
        (!context->spinlock_depth && !context->irql_depth &&
         context->current_irql != 0U) ||
        (context->irql_depth &&
         context->current_irql < context->irql_stack[
             context->irql_depth - 1U]) ||
        ((context->bus_driver_object == 0) !=
         (context->physical_device_object == 0)) ||
        ((context->lower_device_object == 0) !=
         (context->attached_device_object == 0)) ||
        ((context->pnp_started == 1U || context->pnp_started == 2U) &&
         (!context->bus_driver_object ||
          !context->attached_device_object)) ||
        ((context->pnp_started == 3U || context->pnp_started == 4U) &&
         !context->bus_driver_object) ||
        (context->pnp_started == 4U &&
         (context->lower_device_object ||
          context->attached_device_object)) ||
        (context->storport_find_adapter_active &&
         (!context->storport.registered || !context->storport_find_adapter_device_extension ||
          context->storport_adapter_extension ||
          !context->storport_find_adapter_config_information ||
          context->pnp_started || context->bus_driver_object ||
          context->physical_device_object ||
          context->attached_device_object)) ||
        (!context->storport_find_adapter_active &&
         (context->storport_find_adapter_device_extension ||
          context->storport_find_adapter_config_information)) ||
        (context->dma_page_quota &&
         (context->dma_broker_cap_handle >= CAP_HANDLE_LIMIT ||
          context->device_cap_handle >= CAP_HANDLE_LIMIT ||
          context->dma_broker_cap_handle == context->device_cap_handle ||
          context->dma_address_bits < 32U ||
          context->dma_address_bits > 48U)) ||
        (!context->dma_page_quota &&
         (context->dma_broker_cap_handle != UINT32_MAX ||
          context->dma_active_pages ||
          context->uncached_extension.active)) ||
        (context->bus_driver_object &&
         (!context->driver_object ||
          /* Software PnP may hold a synthetic PDO without hardware resources. */
          (context->device_cap_handle >= CAP_HANDLE_LIMIT &&
           (context->mmio_cap_handle < CAP_HANDLE_LIMIT ||
            context->bar_index != UINT32_MAX || context->mmio_pages ||
            context->bar_offset_pages || context->physical_base ||
            context->dma_page_quota || context->active_mapping_count)) ||
          (context->driver_object & 7U) ||
          context->driver_object > UINT32_MAX -
              WINDOWS_DRIVER_OBJECT_SIZE ||
          (context->bus_driver_object & 7U) ||
          (context->physical_device_object & 7U) ||
          context->bus_driver_object > UINT32_MAX -
              WINDOWS_DRIVER_OBJECT_SIZE ||
          context->physical_device_object > UINT32_MAX -
              WINDOWS_DEVICE_OBJECT_SIZE ||
          guest_ranges_overlap(context->driver_object,
                               WINDOWS_DRIVER_OBJECT_SIZE,
                               context->bus_driver_object,
                               WINDOWS_DRIVER_OBJECT_SIZE) ||
          guest_ranges_overlap(context->driver_object,
                               WINDOWS_DRIVER_OBJECT_SIZE,
                               context->physical_device_object,
                               WINDOWS_DEVICE_OBJECT_SIZE) ||
          guest_ranges_overlap(context->bus_driver_object,
                               WINDOWS_DRIVER_OBJECT_SIZE,
                               context->physical_device_object,
                               WINDOWS_DEVICE_OBJECT_SIZE))) ||
        (context->lower_device_object &&
         (context->lower_device_object != context->physical_device_object ||
          !context->attached_device_object ||
          (context->attached_device_object & 7U) ||
          context->attached_device_object > UINT32_MAX -
              WINDOWS_DEVICE_OBJECT_SIZE ||
          guest_ranges_overlap(context->attached_device_object,
                               WINDOWS_DEVICE_OBJECT_SIZE,
                               context->physical_device_object,
                               WINDOWS_DEVICE_OBJECT_SIZE) ||
          guest_ranges_overlap(context->attached_device_object,
                               WINDOWS_DEVICE_OBJECT_SIZE,
                               context->driver_object,
                               WINDOWS_DRIVER_OBJECT_SIZE) ||
          guest_ranges_overlap(context->attached_device_object,
                               WINDOWS_DEVICE_OBJECT_SIZE,
                               context->bus_driver_object,
                               WINDOWS_DRIVER_OBJECT_SIZE))))
        return 0;

    const driver_compat_windows_dma_allocation_t *dma =
        &context->uncached_extension;
    if (dma->active > 1U || dma->cpu_mapped > 1U ||
        dma->dma_mapped > 1U || dma->region_installed > 1U)
        return 0;
    if (!dma->active) {
        if (dma->guest_base || dma->host_base || dma->iova ||
            dma->requested_size || dma->pages || dma->object_cap ||
            dma->cpu_mapped || dma->dma_mapped || dma->region_installed)
            return 0;
    } else if (!context->dma_page_quota || !dma->cpu_mapped ||
               !dma->dma_mapped || !dma->region_installed ||
               !dma->requested_size ||
               !dma->pages || dma->pages > context->dma_page_quota ||
               dma->object_cap >= CAP_HANDLE_LIMIT ||
               dma->guest_base != DRIVER_COMPAT_WINDOWS_DMA_GUEST_BASE ||
               dma->host_base != DRIVER_COMPAT_WINDOWS_DMA_HOST_BASE ||
               dma->pages > UINT64_MAX / DRIVER_DMA_PAGE_SIZE ||
               dma->requested_size > dma->pages * DRIVER_DMA_PAGE_SIZE ||
               (dma->pages & (dma->pages - 1U)) ||
               dma->pages <
                   ((dma->requested_size - 1U) /
                        DRIVER_DMA_PAGE_SIZE + 1U) ||
               (dma->iova & (DRIVER_DMA_PAGE_SIZE - 1U)) ||
               dma->iova > UINT64_MAX - dma->requested_size ||
               dma->iova >= (1ULL << context->dma_address_bits) ||
               dma->requested_size >
                   (1ULL << context->dma_address_bits) - dma->iova)
        return 0;

    const driver_compat_windows_dma_allocation_t *arena =
        &context->storport_dma_arena;
    if (arena->active > 1U || arena->cpu_mapped > 1U ||
        arena->dma_mapped > 1U || arena->region_installed > 1U)
        return 0;
    if (!arena->active) {
        if (arena->guest_base || arena->host_base || arena->iova ||
            arena->requested_size || arena->pages || arena->object_cap ||
            arena->cpu_mapped || arena->dma_mapped || arena->region_installed)
            return 0;
    } else if (!context->dma_page_quota || !arena->cpu_mapped ||
               !arena->dma_mapped || !arena->region_installed || !arena->pages ||
               arena->pages > context->dma_page_quota ||
               (arena->pages & (arena->pages - 1U)) ||
               arena->pages > DRIVER_COMPAT_WINDOWS_DMA_MAX_PAGES ||
               arena->requested_size != arena->pages * DRIVER_DMA_PAGE_SIZE ||
               arena->object_cap >= CAP_HANDLE_LIMIT ||
               arena->guest_base != DRIVER_COMPAT_WINDOWS_STORPORT_DMA_ARENA_BASE ||
               arena->host_base != DRIVER_COMPAT_WINDOWS_STORPORT_DMA_ARENA_HOST ||
               (arena->iova & (DRIVER_DMA_PAGE_SIZE - 1U)) ||
               arena->iova >= (1ULL << context->dma_address_bits) ||
               arena->requested_size > (1ULL << context->dma_address_bits) - arena->iova)
        return 0;
    if (dma->pages + arena->pages != context->dma_active_pages ||
        context->dma_active_pages > context->dma_page_quota)
        return 0;
    for (uint32_t i = 0U; i < DRIVER_COMPAT_WINDOWS_STORPORT_DMA_BLOCK_MAX; ++i) {
        const driver_compat_windows_storport_dma_block_t *block =
            &context->storport_dma_blocks[i];
        if (block->active > 1U) return 0;
        if (!block->active) {
            if (block->offset || block->size || block->cache_type) return 0;
            continue;
        }
        if (!arena->active || !block->size || block->cache_type != 1U ||
            (block->offset & (DRIVER_DMA_PAGE_SIZE - 1U)) ||
            block->offset > arena->requested_size ||
            block->size > arena->requested_size - block->offset)
            return 0;
        for (uint32_t j = 0U; j < i; ++j) {
            const driver_compat_windows_storport_dma_block_t *other =
                &context->storport_dma_blocks[j];
            if (other->active && block->offset < other->offset + other->size &&
                other->offset < block->offset + block->size)
                return 0;
        }
    }

    for (uint32_t i = 0;
         i < DRIVER_COMPAT_WINDOWS_STORPORT_POOL_MAX; ++i) {
        uint64_t address = context->storport_pool_allocations[i];
        if (i < context->storport_pool_allocation_count) {
            if (!address || address > UINT32_MAX) return 0;
            for (uint32_t j = 0; j < i; ++j) {
                if (context->storport_pool_allocations[j] == address)
                    return 0;
            }
        } else if (address) {
            return 0;
        }
    }

    for (uint32_t i = 0;
         i < DRIVER_COMPAT_WINDOWS_IRP_ALLOCATION_MAX; ++i) {
        uint64_t address = context->irp_allocations[i];
        if (!address) continue;
        if (address > UINT32_MAX -
                          (WINDOWS_IRP_SIZE +
                           2U * WINDOWS_IO_STACK_LOCATION_SIZE) ||
            (address & 7U))
            return 0;
        for (uint32_t j = 0; j < i; ++j)
            if (context->irp_allocations[j] == address) return 0;
    }

    for (uint32_t i = 0;
         i < DRIVER_COMPAT_WINDOWS_STORPORT_TIMER_MAX; ++i) {
        const driver_compat_windows_storport_timer_t *timer =
            &context->storport_timers[i];
        if (!timer->initialized) {
            if (timer->guest_handle || timer->callback ||
                timer->callback_context || timer->deadline_ticks ||
                timer->interval_us || timer->pending || timer->running ||
                timer->reserved)
                return 0;
            continue;
        }
        if (timer->initialized != 1U || timer->pending > 1U ||
            timer->running > 1U || timer->reserved ||
            !timer->guest_handle || timer->guest_handle > UINT32_MAX ||
            (timer->guest_handle & 7U) ||
            timer->callback > UINT32_MAX ||
            timer->interval_us > 60000000U ||
            (timer->pending != (timer->deadline_ticks != 0U)) ||
            (timer->pending && !timer->callback))
            return 0;
        ++timer_count;
        for (uint32_t j = 0; j < i; ++j)
            if (context->storport_timers[j].initialized &&
                context->storport_timers[j].guest_handle ==
                    timer->guest_handle)
                return 0;
    }
    if (timer_count != context->storport_timer_count) return 0;
    for (uint32_t i = 0; i < context->storport_msi_count; ++i) {
        const os_irq_msi_info_t *info = &context->storport_msi[i];
        if (info->size != sizeof(*info) || info->version != OS_IRQ_MSI_INFO_VERSION ||
            info->message_id != i || !info->message_address || !info->interrupt_vector ||
            info->message_data != info->interrupt_vector ||
            (info->mode != OS_IRQ_MSI_MODE_MSIX &&
             (info->mode != OS_IRQ_MSI_MODE_MSI || i)) ||
            (i && info->mode != context->storport_msi[0].mode)) return 0;
    }

    for (uint32_t i = 0; i < context->spinlock_depth; ++i) {
        const driver_compat_windows_spinlock_frame_t *frame =
            &context->spinlock_stack[i];
        int msi_lock = frame->acquire_kind == WINDOWS_SPINLOCK_ACQUIRE_STORPORT &&
            frame->storport_lock_kind == WINDOWS_STORPORT_MSI_LOCK;
        if ((msi_lock
             ? (frame->guest_lock_address ||
                frame->old_irql > DRIVER_COMPAT_WINDOWS_STORPORT_MESSAGE_IRQL ||
                context->storport_interrupt_sync_mode !=
                    DRIVER_COMPAT_WINDOWS_STORPORT_INTERRUPT_SYNC_PER_MESSAGE ||
                frame->storport_lock_context >= context->storport_msi_count)
             : (!frame->guest_lock_address ||
                (frame->guest_lock_address & 7U) || frame->old_irql > 2U)) ||
            frame->acquire_kind < WINDOWS_SPINLOCK_ACQUIRE_NORMAL ||
            frame->acquire_kind > WINDOWS_SPINLOCK_ACQUIRE_STORPORT ||
            (frame->acquire_kind == WINDOWS_SPINLOCK_ACQUIRE_STORPORT &&
             (frame->storport_lock_kind < WINDOWS_STORPORT_DPC_LOCK ||
              frame->storport_lock_kind > WINDOWS_STORPORT_MSI_LOCK ||
              (frame->storport_lock_kind == WINDOWS_STORPORT_DPC_LOCK
                   ? (!frame->storport_lock_context ||
                      (frame->storport_lock_context & 7U))
                   : (!msi_lock && frame->storport_lock_context != 0U)))) ||
            (frame->acquire_kind != WINDOWS_SPINLOCK_ACQUIRE_STORPORT &&
             (frame->storport_lock_kind || frame->storport_lock_context)) ||
            frame->reserved ||
            ((frame->acquire_kind == WINDOWS_SPINLOCK_ACQUIRE_AT_DPC ||
              frame->acquire_kind == WINDOWS_SPINLOCK_TRY_ACQUIRE_AT_DPC) &&
             frame->old_irql != 2U))
            return 0;
        for (uint32_t j = 0; j < i; ++j) {
            const driver_compat_windows_spinlock_frame_t *other =
                &context->spinlock_stack[j];
            if ((frame->guest_lock_address &&
                 other->guest_lock_address == frame->guest_lock_address) ||
                (other->acquire_kind == WINDOWS_SPINLOCK_ACQUIRE_STORPORT &&
                 frame->acquire_kind == WINDOWS_SPINLOCK_ACQUIRE_STORPORT &&
                 other->storport_lock_kind == frame->storport_lock_kind &&
                 other->storport_lock_context == frame->storport_lock_context))
                return 0;
        }
    }
    for (uint32_t i = 0; i < context->irql_depth; ++i) {
        if (context->irql_stack[i] > DRIVER_COMPAT_WINDOWS_HIGH_LEVEL ||
            (i && context->irql_stack[i] < context->irql_stack[i - 1U]))
            return 0;
    }
    if (!namespace_tables_valid(context)) return 0;
    if (!registry_key_handles_valid(context)) return 0;
    if (!etw_registrations_valid(context)) return 0;
    if (!dbg_trace_valid(context)) return 0;
    if (context->critical_region_depth >
            DRIVER_COMPAT_WINDOWS_CRIT_REGION_MAX_DEPTH ||
        context->critical_region_reserved)
        return 0;
    return 1;
}

static driver_compat_windows_driver_context_t *windows_call_driver_context(
    void *operation_context) {
    driver_compat_windows_shim_call_context_t *call_context =
        (driver_compat_windows_shim_call_context_t *)operation_context;
    if (!call_context ||
        call_context->magic !=
            DRIVER_COMPAT_WINDOWS_SHIM_CALL_CONTEXT_MAGIC ||
        !windows_driver_context_valid(call_context->driver_context))
        return 0;
    return call_context->driver_context;
}

static driver_compat_windows_dpc_entry_t *windows_dpc_find(
    driver_compat_windows_driver_context_t *context, uint64_t guest_address) {
    if (!context || !guest_address) return 0;
    for (uint32_t i = 0; i < context->dpc_count; ++i)
        if (context->dpcs[i].guest_address == guest_address)
            return &context->dpcs[i];
    return 0;
}

int driver_compat_windows_shim_dpc_take_next(
    driver_compat_windows_driver_context_t *context,
    driver_compat_windows_dpc_entry_t *entry_out) {
    uint32_t selected = DRIVER_COMPAT_WINDOWS_DPC_MAX;
    uintptr_t out_address = (uintptr_t)entry_out;
    uintptr_t context_address = (uintptr_t)context;
    if (!windows_driver_context_valid(context) || !entry_out ||
        sizeof(*entry_out) > UINTPTR_MAX - out_address ||
        sizeof(*context) > UINTPTR_MAX - context_address ||
        (out_address < context_address + sizeof(*context) &&
         context_address < out_address + sizeof(*entry_out)))
        return -1;
    for (uint32_t i = 0; i < context->dpc_count; ++i)
        if (context->dpcs[i].pending && !context->dpcs[i].running &&
            (selected == DRIVER_COMPAT_WINDOWS_DPC_MAX ||
             context->dpcs[i].queue_order <
                 context->dpcs[selected].queue_order))
            selected = i;
    if (selected == DRIVER_COMPAT_WINDOWS_DPC_MAX) return 0;
    driver_compat_windows_dpc_entry_t *entry = &context->dpcs[selected];
    *entry_out = *entry;
    entry->pending = 0U;
    entry->system_argument1 = 0U;
    entry->system_argument2 = 0U;
    entry->queue_order = 0U;
    entry->running = 1U;
    return windows_driver_context_valid(context) ? 1 : -1;
}

int driver_compat_windows_shim_dpc_complete(
    driver_compat_windows_driver_context_t *context,
    uint64_t guest_dpc_address) {
    driver_compat_windows_dpc_entry_t *entry;
    if (!windows_driver_context_valid(context) || !guest_dpc_address ||
        !(entry = windows_dpc_find(context, guest_dpc_address)) ||
        !entry->running)
        return -1;
    entry->running = 0U;
    return windows_driver_context_valid(context) ? 0 : -1;
}

int driver_compat_windows_shim_dpc_has_pending(
    const driver_compat_windows_driver_context_t *context) {
    if (!windows_driver_context_valid(context)) return -1;
    for (uint32_t i = 0; i < context->dpc_count; ++i)
        if (context->dpcs[i].pending || context->dpcs[i].running) return 1;
    return 0;
}

static int windows_work_item_find_index(
    const driver_compat_windows_driver_context_t *context,
    uint64_t handle, uint32_t *index_out) {
    if (!context || !handle) return 0;
    for (uint32_t i = 0; i < context->work_item_count; ++i) {
        if (context->work_items[i].handle == handle) {
            if (index_out) *index_out = i;
            return 1;
        }
    }
    return 0;
}

static void windows_work_item_remove_at(
    driver_compat_windows_driver_context_t *context, uint32_t index) {
    if (!context || index >= context->work_item_count) return;
    for (uint32_t i = index + 1U; i < context->work_item_count; ++i)
        context->work_items[i - 1U] = context->work_items[i];
    context->work_items[context->work_item_count - 1U] =
        (driver_compat_windows_work_item_entry_t){0};
    context->work_item_count--;
}

static int windows_work_item_pool_block_live(
    const driver_compat_x64_instance_t *guest, uint64_t handle) {
    if (!guest || !handle || handle > UINT32_MAX ||
        guest->heap_allocation_count > DRIVER_COMPAT_X64_HEAP_ALLOCATION_MAX)
        return 0;
    for (uint32_t i = 0; i < guest->heap_allocation_count; ++i) {
        if (guest->heap_allocations[i].guest_offset == (uint32_t)handle)
            return guest->heap_allocations[i].allocation_tag ==
                   WINDOWS_WORK_ITEM_POOL_TAG ? 1 : 0;
    }
    return 0;
}

static int shim_io_allocate_work_item(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context;
    uint64_t device_object, address = 0;
    int allocated;

    if (!guest || !return_value) return -1;
    *return_value = 0U;
    context = windows_call_driver_context(operation_context);
    if (!context || context->current_irql > DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL)
        return -1;
    device_object = guest->gpr[DRIVER_COMPAT_X64_RCX];
    if (!device_object || (device_object & 7U) || device_object > UINT32_MAX ||
        !context->driver_object ||
        windows_driver_owns_device(guest, context->driver_object,
                                   device_object, 0) != 1)
        return -1;
    if (!windows_driver_context_valid(context)) return -1;
    /* Pool/table exhaustion is a legitimate NULL return, not a guest fault. */
    if (context->work_item_count >= DRIVER_COMPAT_WINDOWS_WORK_ITEM_MAX)
        return 0;
    allocated = driver_compat_x64_guest_heap_alloc_tagged(
        guest, WINDOWS_WORK_ITEM_POOL_BYTES, WINDOWS_WORK_ITEM_POOL_TAG,
        &address);
    if (allocated < 0) return -1;
    if (allocated != 0 || !address) {
        if (address) (void)driver_compat_x64_guest_heap_free(guest, address);
        *return_value = 0U;
        return 0;
    }
    driver_compat_windows_work_item_entry_t entry = {
        .handle = address,
        .device_object = device_object,
        .callback = 0U,
        .context_arg = 0U,
        .queue_order = 0U,
        .queued = 0U,
        .running = 0U,
        .freed_pending = 0U,
        .kind = 0U,
    };
    context->work_items[context->work_item_count++] = entry;
    *return_value = address;
    return windows_driver_context_valid(context) ? 0 : -1;
}

static int shim_io_free_work_item(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context;
    driver_compat_windows_work_item_entry_t *entry;
    uint64_t handle;
    uint32_t index = 0;

    if (!guest || !return_value) return -1;
    *return_value = 0U;
    context = windows_call_driver_context(operation_context);
    if (!context || context->current_irql > DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL)
        return -1;
    handle = guest->gpr[DRIVER_COMPAT_X64_RCX];
    if (!windows_work_item_find_index(context, handle, &index)) return -1;
    entry = &context->work_items[index];
    if ((entry->kind & 0xFFU) != 0U || entry->queued || entry->freed_pending ||
        (entry->running && handle != context->active_work_item_handle) ||
        !windows_work_item_pool_block_live(guest, handle))
        return -1;
    if (driver_compat_x64_guest_heap_free(guest, handle) != 0) return -1;
    if (entry->running) {
        /* Callback freed itself: pool block already freed; mark slot pending
         * removal at complete so handle cannot be queued or freed again now. */
        entry->freed_pending = 1U;
    } else {
        windows_work_item_remove_at(context, index);
    }
    return windows_driver_context_valid(context) ? 0 : -1;
}

static int shim_io_queue_work_item(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context;
    driver_compat_windows_work_item_entry_t *entry;
    uint64_t handle, routine, context_arg;
    uint32_t queue_type, index = 0;

    if (!guest || !return_value) return -1;
    *return_value = 0U;
    context = windows_call_driver_context(operation_context);
    if (!context || context->current_irql > DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL)
        return -1;
    handle = guest->gpr[DRIVER_COMPAT_X64_RCX];
    routine = guest->gpr[DRIVER_COMPAT_X64_RDX];
    queue_type = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_R8];
    context_arg = guest->gpr[DRIVER_COMPAT_X64_R9];
    if (context->work_item_quiescing ||
        !windows_work_item_find_index(context, handle, &index))
        return -1;
    entry = &context->work_items[index];
    if ((entry->kind & 0xFFU) == 2U ||
        entry->queued || entry->freed_pending ||
        queue_type != WINDOWS_WORK_ITEM_TYPE_DELAYED_QUEUE ||
        !routine || routine > UINT32_MAX ||
        (guest->hostcall_count && routine >= guest->hostcall_thunk_start) ||
        !driver_compat_x64_is_verified_entry(guest, (uint32_t)routine) ||
        (entry->running && handle != context->active_work_item_handle) ||
        !context->driver_object ||
        windows_driver_owns_device(guest, context->driver_object,
                                   entry->device_object, 0) != 1 ||
        context->work_item_queue_order == UINT64_MAX)
        return -1;
    entry->kind = entry->kind & 0xFFU; /* plain Io routine flavor (origin 0 or 1) */
    entry->callback = routine;
    entry->context_arg = context_arg;
    entry->queue_order = ++context->work_item_queue_order;
    entry->queued = 1U;
    return windows_driver_context_valid(context) ? 0 : -1;
}

/* Returns 1 if 64-byte [addr, addr+64) lies in one live guest pool allocation,
 * is guest-writable and does not overlap driver/device object headers or any
 * other registered work item's storage span. Never dereferences storage
 * content (IO_WORKITEM is opaque). */
static int windows_work_item_caller_storage_valid(
    const driver_compat_x64_instance_t *guest,
    const driver_compat_windows_driver_context_t *context,
    uint64_t addr) {
    if (!guest || !context || !addr || (addr & 7U) ||
        addr > UINT32_MAX - WINDOWS_WORK_ITEM_POOL_BYTES ||
        guest->heap_allocation_count > DRIVER_COMPAT_X64_HEAP_ALLOCATION_MAX)
        return 0;
    if (!driver_compat_x64_guest_range_accessible(
            guest, addr, WINDOWS_WORK_ITEM_POOL_BYTES,
            DRIVER_COMPAT_X64_MEMORY_WRITE))
        return 0;
    uint64_t end = addr + WINDOWS_WORK_ITEM_POOL_BYTES;
    int in_pool = 0;
    for (uint32_t i = 0; i < guest->heap_allocation_count; ++i) {
        uint64_t bs = guest->heap_allocations[i].guest_offset;
        uint64_t be = bs + guest->heap_allocations[i].size;
        if (addr >= bs && end <= be) in_pool = 1;
        /* Never overlap any live DEVICE_OBJECT header (first 0x150 bytes of
         * device pool blocks); DeviceExtension interior offsets remain valid. */
        if (guest->heap_allocations[i].allocation_tag ==
                WINDOWS_DEVICE_OBJECT_POOL_TAG &&
            addr < bs + WINDOWS_DEVICE_OBJECT_SIZE && bs < end)
            return 0;
    }
    if (!in_pool) return 0;
    if (context->driver_object &&
        addr < context->driver_object + WINDOWS_DRIVER_OBJECT_SIZE &&
        context->driver_object < end)
        return 0;
    for (uint32_t i = 0; i < context->work_item_count; ++i) {
        uint64_t h = context->work_items[i].handle;
        uint64_t oend = h + windows_work_item_span_bytes(
            context->work_items[i].kind);
        if (addr < oend && h < end) return 0;
    }
    return 1;
}

static int shim_io_sizeof_work_item(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    if (!guest || !return_value || !context ||
        !windows_driver_context_valid(context))
        return -1;
    /* Fixed model storage size; IRQL Any level per MS Learn, no guest memory IO. */
    *return_value = WINDOWS_WORK_ITEM_POOL_BYTES;
    return 0;
}

static int shim_io_initialize_work_item(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context;
    uint64_t io_object, storage_addr;

    if (!guest || !return_value) return -1;
    *return_value = 0U;
    context = windows_call_driver_context(operation_context);
    /* WDK/MS Learn: IoInitializeWorkItem IRQL = Any level (no IRQL cap check). */
    if (!context || !windows_driver_context_valid(context)) return -1;
    io_object = guest->gpr[DRIVER_COMPAT_X64_RCX];
    storage_addr = guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (!io_object || (io_object & 7U) || io_object > UINT32_MAX ||
        !context->driver_object ||
        windows_driver_owns_device(guest, context->driver_object,
                                   io_object, 0) != 1 ||
        context->work_item_quiescing ||
        context->work_item_count >= DRIVER_COMPAT_WINDOWS_WORK_ITEM_MAX ||
        !windows_work_item_caller_storage_valid(guest, context, storage_addr))
        return -1;
    driver_compat_windows_work_item_entry_t entry = {
        .handle = storage_addr,
        .device_object = io_object,
        .callback = 0U,
        .context_arg = 0U,
        .queue_order = 0U,
        .queued = 0U,
        .running = 0U,
        .freed_pending = 0U,
        .kind = 1U,
    };
    context->work_items[context->work_item_count++] = entry;
    /* Caller pool storage bytes are untouched; all metadata is host-owned. */
    return windows_driver_context_valid(context) ? 0 : -1;
}

static int shim_io_uninitialize_work_item(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context;
    driver_compat_windows_work_item_entry_t *entry;
    uint64_t handle;
    uint32_t index = 0;

    if (!guest || !return_value) return -1;
    *return_value = 0U;
    context = windows_call_driver_context(operation_context);
    /* IRQL Any level per MS Learn. */
    if (!context || !windows_driver_context_valid(context)) return -1;
    handle = guest->gpr[DRIVER_COMPAT_X64_RCX];
    if (!windows_work_item_find_index(context, handle, &index)) return -1;
    entry = &context->work_items[index];
    if ((entry->kind & 0xFFU) != 1U || entry->queued || entry->freed_pending ||
        (entry->running && handle != context->active_work_item_handle))
        return -1;
    if (entry->running) {
        /* Callback self-uninitialize (dequeued before callback started): keep
         * slot with freed_pending until complete removes it; storage not freed. */
        entry->freed_pending = 1U;
    } else {
        windows_work_item_remove_at(context, index);
    }
    /* Never free or write caller's pool storage on uninitialize. */
    return windows_driver_context_valid(context) ? 0 : -1;
}

static int windows_work_item_ex_wqi_storage_valid(
    const driver_compat_x64_instance_t *guest,
    const driver_compat_windows_driver_context_t *context,
    uint64_t addr, uint32_t skip_index) {
    if (!guest || !context || !addr || (addr & 7U) ||
        addr > UINT32_MAX - WINDOWS_WQI_STRUCT_BYTES ||
        guest->heap_allocation_count > DRIVER_COMPAT_X64_HEAP_ALLOCATION_MAX)
        return 0;
    if (!driver_compat_x64_guest_range_accessible(
            guest, addr, WINDOWS_WQI_STRUCT_BYTES,
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_range_accessible(
            guest, addr, WINDOWS_WQI_STRUCT_BYTES,
            DRIVER_COMPAT_X64_MEMORY_WRITE))
        return 0;
    uint64_t end = addr + WINDOWS_WQI_STRUCT_BYTES;
    int in_pool = 0;
    for (uint32_t i = 0; i < guest->heap_allocation_count; ++i) {
        uint64_t bs = guest->heap_allocations[i].guest_offset;
        uint64_t be = bs + guest->heap_allocations[i].size;
        if (addr >= bs && end <= be) in_pool = 1;
        if (guest->heap_allocations[i].allocation_tag ==
                WINDOWS_DEVICE_OBJECT_POOL_TAG &&
            addr < bs + WINDOWS_DEVICE_OBJECT_SIZE && bs < end)
            return 0;
    }
    if (!in_pool) return 0;
    if (context->driver_object &&
        addr < context->driver_object + WINDOWS_DRIVER_OBJECT_SIZE &&
        context->driver_object < end)
        return 0;
    for (uint32_t i = 0; i < context->work_item_count; ++i) {
        if (i == skip_index) continue;
        uint64_t h = context->work_items[i].handle;
        uint64_t oend = h + windows_work_item_span_bytes(
            context->work_items[i].kind);
        if (addr < oend && h < end) return 0;
    }
    return 1;
}

/* IoQueueWorkItemEx: only IoAllocate/IoInitialize items (origin 0/1, not kind 2
 * WQI), DelayedWorkQueue(1) per MS Learn, 3-arg WorkItemEx callback flag set. */
static int shim_io_queue_work_item_ex(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context;
    driver_compat_windows_work_item_entry_t *entry;
    uint64_t handle, routine, context_arg;
    uint32_t queue_type, index = 0, origin;

    if (!guest || !return_value) return -1;
    *return_value = 0U;
    context = windows_call_driver_context(operation_context);
    if (!context || context->current_irql > DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL)
        return -1;
    handle = guest->gpr[DRIVER_COMPAT_X64_RCX];
    routine = guest->gpr[DRIVER_COMPAT_X64_RDX];
    queue_type = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_R8];
    context_arg = guest->gpr[DRIVER_COMPAT_X64_R9];
    if (context->work_item_quiescing ||
        !windows_work_item_find_index(context, handle, &index))
        return -1;
    entry = &context->work_items[index];
    origin = entry->kind & 0xFFU;
    if (origin == 2U || entry->queued || entry->freed_pending ||
        queue_type != WINDOWS_WORK_ITEM_TYPE_DELAYED_QUEUE ||
        !routine || routine > UINT32_MAX ||
        (guest->hostcall_count && routine >= guest->hostcall_thunk_start) ||
        !driver_compat_x64_is_verified_entry(guest, (uint32_t)routine) ||
        (entry->running && handle != context->active_work_item_handle) ||
        !context->driver_object ||
        windows_driver_owns_device(guest, context->driver_object,
                                   entry->device_object, 0) != 1 ||
        context->work_item_queue_order == UINT64_MAX)
        return -1;
    entry->kind = origin | WINDOWS_WI_EX_KIND_FLAG;
    entry->callback = routine;
    entry->context_arg = context_arg;
    entry->queue_order = ++context->work_item_queue_order;
    entry->queued = 1U;
    return windows_driver_context_valid(context) ? 0 : -1;
}

/* ExQueueWorkItem(PWORK_QUEUE_ITEM, WORK_QUEUE_TYPE): caller WORK_QUEUE_ITEM
 * (32 bytes, WorkerRoutine @0x10, Parameter @0x18), QueueType Critical(0) or
 * Delayed(1) only (HyperCritical(2) reserved per MS Learn). Non-device-associated. */
static int shim_ex_queue_work_item(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context;
    driver_compat_windows_work_item_entry_t *entry;
    uint64_t wqi_addr, routine = 0, parameter = 0;
    uint32_t queue_type, index = 0;
    uint8_t wqi[WINDOWS_WQI_STRUCT_BYTES];

    if (!guest || !return_value) return -1;
    *return_value = 0U;
    context = windows_call_driver_context(operation_context);
    if (!context || context->current_irql > DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL)
        return -1;
    wqi_addr = guest->gpr[DRIVER_COMPAT_X64_RCX];
    queue_type = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (context->work_item_quiescing ||
        (queue_type != 0U && queue_type != 1U))
        return -1;

    int found = windows_work_item_find_index(context, wqi_addr, &index);
    if (found) {
        entry = &context->work_items[index];
        if (entry->kind != 2U || entry->queued || entry->freed_pending ||
            (entry->running && wqi_addr != context->active_work_item_handle))
            return -1;
    }
    uint32_t skip_idx = found ? index : context->work_item_count;
    if (!windows_work_item_ex_wqi_storage_valid(guest, context, wqi_addr, skip_idx))
        return -1;
    if (!found && context->work_item_count >= DRIVER_COMPAT_WINDOWS_WORK_ITEM_MAX)
        return -1;

    if (driver_compat_x64_guest_copy_from(guest, wqi_addr, wqi,
                                          WINDOWS_WQI_STRUCT_BYTES) != 0)
        return -1;
    routine = read_u64(wqi + 16U);   /* WORK_QUEUE_ITEM.WorkerRoutine @0x10 */
    parameter = read_u64(wqi + 24U); /* WORK_QUEUE_ITEM.Parameter @0x18 */
    if (!routine || routine > UINT32_MAX ||
        (guest->hostcall_count && routine >= guest->hostcall_thunk_start) ||
        !driver_compat_x64_is_verified_entry(guest, (uint32_t)routine))
        return -1;

    if (!found) {
        driver_compat_windows_work_item_entry_t new_entry = {
            .handle = wqi_addr,
            .device_object = 0U,
            .callback = routine,
            .context_arg = parameter,
            .queue_order = 0U,
            .queued = 0U,
            .running = 0U,
            .freed_pending = 0U,
            .kind = 2U,
        };
        context->work_items[context->work_item_count++] = new_entry;
        index = context->work_item_count - 1U;
    }
    entry = &context->work_items[index];
    entry->kind = 2U;
    entry->device_object = 0U;
    entry->callback = routine;
    entry->context_arg = parameter;
    entry->queue_order = ++context->work_item_queue_order;
    entry->queued = 1U;
    return windows_driver_context_valid(context) ? 0 : -1;
}

typedef struct {
    uint64_t linked_irp;
    uint64_t orig_vaddr;
    uint32_t block_size;
    uint32_t trailer_off;
    uint32_t mdl_bytes;
    uint32_t orig_byte_count;
    uint32_t state;
    uint8_t header[WINDOWS_MDL_HEADER_SIZE];
} windows_mdl_info_t;

/* Validates a live IoAllocateMdl pool block via host-owned heap_allocations
 * (exact base + dedicated pool tag) plus a 32-byte private trailer stored
 * beyond guest-visible MDL.Size (after the PFN array, never overlapping it).
 * Guest-writable Size/ByteCount/StartVa/ByteOffset must match trailer values. */
static int windows_mdl_load_live(
    const driver_compat_x64_instance_t *guest, uint64_t mdl_addr,
    windows_mdl_info_t *info_out) {
    if (!guest || !info_out || !mdl_addr || (mdl_addr & 15U) ||
        mdl_addr > UINT32_MAX ||
        guest->heap_allocation_count > DRIVER_COMPAT_X64_HEAP_ALLOCATION_MAX)
        return -1;
    *info_out = (windows_mdl_info_t){0};
    uint32_t index = guest->heap_allocation_count;
    for (uint32_t i = 0; i < guest->heap_allocation_count; ++i) {
        if (guest->heap_allocations[i].guest_offset == (uint32_t)mdl_addr) {
            index = i;
            break;
        }
    }
    if (index >= guest->heap_allocation_count ||
        guest->heap_allocations[index].allocation_tag != WINDOWS_MDL_POOL_TAG)
        return -1;

    uint32_t block_size = guest->heap_allocations[index].size;
    if (block_size < WINDOWS_MDL_HEADER_SIZE + WINDOWS_MDL_TRAILER_SIZE ||
        block_size > 8192U || (block_size & 15U) ||
        mdl_addr > UINT64_MAX - block_size ||
        !driver_compat_x64_guest_range_accessible(
            guest, mdl_addr, block_size, DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_range_accessible(
            guest, mdl_addr, block_size, DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;

    uint8_t trailer[WINDOWS_MDL_TRAILER_SIZE];
    uint32_t trailer_off = block_size - WINDOWS_MDL_TRAILER_SIZE;
    if (driver_compat_x64_guest_copy_from(
            guest, mdl_addr, info_out->header, sizeof(info_out->header)) != 0 ||
        driver_compat_x64_guest_copy_from(
            guest, mdl_addr + trailer_off, trailer, sizeof(trailer)) != 0)
        return -1;

    if (read_u32(trailer) != WINDOWS_MDL_TRAILER_MAGIC)
        return -1;
    uint32_t state = read_u32(trailer + 4U);
    if (state != WINDOWS_MDL_STATE_ALLOCATED && state != WINDOWS_MDL_STATE_NONPAGED)
        return -1;
    uint32_t mdl_bytes = read_u32(trailer + 28U);
    if (mdl_bytes < WINDOWS_MDL_HEADER_SIZE || (mdl_bytes & 7U) ||
        mdl_bytes > trailer_off || (trailer_off - mdl_bytes) >= 16U ||
        read_u16(info_out->header + 8U) != mdl_bytes ||
        read_u64(info_out->header + 16U) != 0U)
        return -1;

    uint64_t orig_vaddr = read_u64(trailer + 16U);
    uint32_t orig_byte_count = read_u32(trailer + 24U);
    if (!orig_byte_count || orig_byte_count > WINDOWS_IO_BUFFER_LIMIT ||
        orig_vaddr > UINT64_MAX - orig_byte_count ||
        read_u32(info_out->header + 40U) != orig_byte_count ||
        read_u64(info_out->header + 32U) != (orig_vaddr & ~WINDOWS_MDL_PAGE_MASK) ||
        read_u32(info_out->header + 44U) !=
            (uint32_t)(orig_vaddr & WINDOWS_MDL_PAGE_MASK))
        return -1;

    info_out->linked_irp = read_u64(trailer + 8U);
    info_out->orig_vaddr = orig_vaddr;
    info_out->block_size = block_size;
    info_out->trailer_off = trailer_off;
    info_out->mdl_bytes = mdl_bytes;
    info_out->orig_byte_count = orig_byte_count;
    info_out->state = state;
    return 0;
}

static int windows_mdl_write_trailer(
    const driver_compat_x64_instance_t *guest, uint64_t mdl_addr,
    const windows_mdl_info_t *info, uint32_t state, uint64_t linked_irp) {
    uint8_t trailer[WINDOWS_MDL_TRAILER_SIZE] = {0};
    write_u32(trailer + 0U, WINDOWS_MDL_TRAILER_MAGIC);
    write_u32(trailer + 4U, state);
    write_u64(trailer + 8U, linked_irp);
    write_u64(trailer + 16U, info->orig_vaddr);
    write_u32(trailer + 24U, info->orig_byte_count);
    write_u32(trailer + 28U, info->mdl_bytes);
    return driver_compat_x64_guest_copy_to(
        guest, mdl_addr + info->trailer_off, trailer, sizeof(trailer));
}

static int windows_mdl_irp_validate(
    const driver_compat_x64_instance_t *guest, uint64_t irp_addr) {
    uint8_t hdr[16];
    if (!irp_addr || (irp_addr & 7U) ||
        irp_addr > UINT32_MAX - WINDOWS_IRP_SIZE ||
        windows_mdl_is_pool_block(guest, irp_addr) ||
        !driver_compat_x64_guest_range_accessible(
            guest, irp_addr, WINDOWS_IRP_SIZE, DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_range_accessible(
            guest, irp_addr, WINDOWS_IRP_SIZE, DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        driver_compat_x64_guest_copy_from(guest, irp_addr, hdr, sizeof(hdr)) != 0 ||
        read_u16(hdr) != WINDOWS_IRP_TYPE)
        return -1;
    return 0;
}

/* Walks Irp->MdlAddress chain (bounded, every node verified as a live model
 * MDL block) and returns tail node and length. Returns 0 even if head==0. */
static int windows_mdl_irp_chain_tail(
    const driver_compat_x64_instance_t *guest, uint64_t irp_addr,
    uint64_t *tail_out, uint32_t *length_out) {
    uint64_t cur = 0;
    if (read_guest_u64(guest, irp_addr + WINDOWS_IRP_MDL_ADDRESS_OFFSET, &cur) != 0)
        return -1;
    uint64_t tail = 0;
    uint32_t count = 0;
    while (cur) {
        windows_mdl_info_t node_info;
        if (count >= WINDOWS_MDL_MAX_CHAIN ||
            windows_mdl_load_live(guest, cur, &node_info) != 0)
            return -1;
        ++count;
        tail = cur;
        cur = read_u64(node_info.header); /* MDL.Next @0 */
    }
    *tail_out = tail;
    *length_out = count;
    return 0;
}

/* IoAllocateMdl (PMDL): builds real 48-byte MDL header + PFN array + private
 * trailer in pool. Does not touch the described VirtualAddress buffer. */
static int shim_io_allocate_mdl(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    if (!guest || !return_value) return -1;
    *return_value = 0U;
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    if (!context || context->current_irql > DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL)
        return -1;

    uint64_t vaddr = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint32_t length = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDX];
    uint32_t sec = (uint32_t)(guest->gpr[DRIVER_COMPAT_X64_R8] & 0xFFU);
    uint32_t quota = (uint32_t)(guest->gpr[DRIVER_COMPAT_X64_R9] & 0xFFU);
    uint64_t irp_addr = 0U;
    if (windows_argument(guest, 4U, &irp_addr) != 0)
        return -1;

    if (!length || vaddr > UINT64_MAX - length ||
        sec > 1U || quota != 0U || (sec && !irp_addr))
        return -1; /* Violates documented driver parameter rules. */
    /* Model bounded allocation ceiling returns NULL like pool exhaustion. */
    if (length > WINDOWS_IO_BUFFER_LIMIT) return 0;

    uint64_t tail_node = 0U;
    uint32_t chain_len = 0U;
    if (irp_addr) {
        if (windows_mdl_irp_validate(guest, irp_addr) != 0)
            return -1;
        if (sec) {
            if (windows_mdl_irp_chain_tail(
                    guest, irp_addr, &tail_node, &chain_len) != 0 ||
                !tail_node || chain_len >= WINDOWS_MDL_MAX_CHAIN)
                return -1;
        }
    }

    uint32_t pages = (uint32_t)(((vaddr & WINDOWS_MDL_PAGE_MASK) + length +
                                 WINDOWS_MDL_PAGE_SIZE - 1U) >>
                                12U);
    uint32_t mdl_bytes = WINDOWS_MDL_HEADER_SIZE + pages * 8U;
    uint32_t trailer_off = (mdl_bytes + 15U) & ~15U;
    uint32_t alloc_size = trailer_off + WINDOWS_MDL_TRAILER_SIZE;

    uint64_t mdl_addr = 0U;
    int allocated = driver_compat_x64_guest_heap_alloc_tagged(
        guest, alloc_size, WINDOWS_MDL_POOL_TAG, &mdl_addr);
    if (allocated < 0) return -1;
    if (allocated != 0 || !mdl_addr) return 0; /* Return NULL on exhaustion. */

    uint8_t hdr[WINDOWS_MDL_HEADER_SIZE] = {0};
    write_u64(hdr + 0U, 0U);                         /* Next */
    write_u16(hdr + 8U, (uint16_t)mdl_bytes);        /* Size (header + PFNs) */
    write_u16(hdr + 10U, 0U);                       /* MdlFlags (pool MDL) */
    write_u64(hdr + 16U, 0U);                       /* Process = NULL */
    write_u64(hdr + 24U, 0U);                       /* MappedSystemVa = NULL */
    write_u64(hdr + 32U, vaddr & ~WINDOWS_MDL_PAGE_MASK); /* StartVa */
    write_u32(hdr + 40U, length);                   /* ByteCount */
    write_u32(hdr + 44U, (uint32_t)(vaddr & WINDOWS_MDL_PAGE_MASK)); /* ByteOffset */

    windows_mdl_info_t info = {0};
    info.trailer_off = trailer_off;
    info.orig_vaddr = vaddr;
    info.orig_byte_count = length;
    info.mdl_bytes = mdl_bytes;

    int ok = driver_compat_x64_guest_copy_to(
        guest, mdl_addr, hdr, sizeof(hdr)) == 0 &&
        windows_mdl_write_trailer(
            guest, mdl_addr, &info, WINDOWS_MDL_STATE_ALLOCATED,
            irp_addr) == 0;
    if (ok && irp_addr) {
        if (!sec)
            ok = write_guest_u64(
                guest, irp_addr + WINDOWS_IRP_MDL_ADDRESS_OFFSET,
                mdl_addr) == 0;
        else
            ok = write_guest_u64(guest, tail_node + 0U, mdl_addr) == 0;
    }
    if (!ok) {
        (void)driver_compat_x64_guest_heap_free_tagged(
            guest, mdl_addr, WINDOWS_MDL_POOL_TAG);
        return -1;
    }
    *return_value = mdl_addr;
    return 0;
}

/* IoFreeMdl (VOID): frees ONLY this IoAllocateMdl MDL block, unlinks it from a
 * linked IRP chain if still present. Rejects mapped/partial/probe-locked MDLs
 * and non-MDL/foreign/stale pointers before touching pool state. Never frees
 * chained MDLs or the buffer described by the MDL. */
static int shim_io_free_mdl(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    if (!guest || !return_value) return -1;
    *return_value = 0U;
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    if (!context || context->current_irql > DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL)
        return -1;

    uint64_t mdl_addr = guest->gpr[DRIVER_COMPAT_X64_RCX];
    windows_mdl_info_t info;
    if (windows_mdl_load_live(guest, mdl_addr, &info) != 0)
        return -1;
    uint16_t flags = read_u16(info.header + 10U);
    if (flags & (WINDOWS_MDL_FLAG_MAPPED_TO_SYSTEM_VA |
                 WINDOWS_MDL_FLAG_PARTIAL |
                 WINDOWS_MDL_FLAG_PAGES_LOCKED))
        return -1;

    if (info.linked_irp) {
        if (windows_mdl_irp_validate(guest, info.linked_irp) != 0)
            return -1;
        uint64_t cur = 0U;
        if (read_guest_u64(
                guest, info.linked_irp + WINDOWS_IRP_MDL_ADDRESS_OFFSET,
                &cur) != 0)
            return -1;
        uint64_t prev = 0U;
        uint32_t walked = 0U;
        while (cur) {
            windows_mdl_info_t node_info;
            if (walked++ >= WINDOWS_MDL_MAX_CHAIN ||
                windows_mdl_load_live(guest, cur, &node_info) != 0)
                return -1;
            uint64_t next = read_u64(node_info.header);
            if (cur == mdl_addr) {
                if (prev) {
                    if (write_guest_u64(guest, prev + 0U, next) != 0) return -1;
                } else if (write_guest_u64(
                               guest, info.linked_irp +
                                   WINDOWS_IRP_MDL_ADDRESS_OFFSET,
                               next) != 0) {
                    return -1;
                }
                break;
            }
            prev = cur;
            cur = next;
        }
    }

    if (driver_compat_x64_guest_heap_free_tagged(
            guest, mdl_addr, WINDOWS_MDL_POOL_TAG) != 0)
        return -1;
    return windows_driver_context_valid(context) ? 0 : -1;
}

/* MmBuildMdlForNonPagedPool (VOID): official contract maps pages that are
 * ALREADY in nonpaged system memory. Sets MDL_SOURCE_IS_NONPAGED_POOL (and
 * leaves MDL_PAGES_LOCKED / MDL_MAPPED_TO_SYSTEM_VA clear per WDK), sets
 * MappedSystemVa = StartVa + ByteOffset (= original VirtualAddress), so WDK
 * inline MmGetSystemAddressForMdlSafe returns the real buffer VA directly.
 * No copy, no fake mapping, buffer bytes untouched. */
static int shim_mm_build_mdl_for_nonpaged_pool(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    if (!guest || !return_value) return -1;
    *return_value = 0U;
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    if (!context || context->current_irql > DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL)
        return -1;

    uint64_t mdl_addr = guest->gpr[DRIVER_COMPAT_X64_RCX];
    windows_mdl_info_t info;
    if (windows_mdl_load_live(guest, mdl_addr, &info) != 0 ||
        info.state != WINDOWS_MDL_STATE_ALLOCATED)
        return -1;
    uint16_t flags = read_u16(info.header + 10U);
    if (flags & (WINDOWS_MDL_FLAG_PAGES_LOCKED |
                 WINDOWS_MDL_FLAG_MAPPED_TO_SYSTEM_VA |
                 WINDOWS_MDL_FLAG_SOURCE_IS_NONPAGED_POOL |
                 WINDOWS_MDL_FLAG_PARTIAL))
        return -1;

    uint64_t start = info.orig_vaddr;
    uint64_t end = start + info.orig_byte_count;
    if (start > UINT32_MAX || end > (uint64_t)UINT32_MAX + 1ULL ||
        guest->heap_allocation_count > DRIVER_COMPAT_X64_HEAP_ALLOCATION_MAX)
        return -1;
    int in_pool = 0;
    for (uint32_t i = 0; i < guest->heap_allocation_count; ++i) {
        uint64_t bs = guest->heap_allocations[i].guest_offset;
        uint64_t be = bs + guest->heap_allocations[i].size;
        if (start < bs || end > be)
            continue;
        if (guest->heap_allocations[i].allocation_tag == WINDOWS_MDL_POOL_TAG)
            return -1; /* MDL must describe target buffer, not another MDL block */
        if (guest->heap_allocations[i].allocation_tag ==
                WINDOWS_DEVICE_OBJECT_POOL_TAG &&
            start < bs + WINDOWS_DEVICE_OBJECT_SIZE)
            return -1;
        in_pool = 1;
        break;
    }
    if (!in_pool)
        return -1; /* Excludes stack, static .data and freed/non-pool memory. */
    if (context->driver_object &&
        start < context->driver_object + WINDOWS_DRIVER_OBJECT_SIZE &&
        context->driver_object < end)
        return -1;

    /* Note: heap_allocations does not distinguish NonPaged vs Paged pool type
     * (documented model boundary, same as R13/R14 storage checks). PFN array
     * is left zero: flat DBT guest RAM has no physical PFN database and these
     * model PFNs are never valid DMA bus addresses. */
    write_u64(info.header + 16U, 0U); /* Process = NULL */
    write_u64(info.header + 24U, start); /* StartVa + ByteOffset == orig_vaddr */
    write_u16(info.header + 10U, (uint16_t)(flags |
        WINDOWS_MDL_FLAG_SOURCE_IS_NONPAGED_POOL));

    if (driver_compat_x64_guest_copy_to(
            guest, mdl_addr, info.header, sizeof(info.header)) != 0 ||
        windows_mdl_write_trailer(
            guest, mdl_addr, &info, WINDOWS_MDL_STATE_NONPAGED,
            info.linked_irp) != 0)
        return -1;
    return windows_driver_context_valid(context) ? 0 : -1;
}

/* MmMapLockedPagesSpecifyCache (PVOID, 6 args): fail-closed. This model does
 * NOT create additional system-space or user-space mappings (MS Learn forbids
 * KernelMode remap of MmBuildMdlForNonPagedPool MDLs; UserMode requires a user
 * process VA space and SEH raise semantics). For KernelMode + BugCheckOnFailure
 * == FALSE returns NULL exactly per official failure contract; for
 * BugCheckOnFailure != 0 (official bugcheck) or UserMode (official SEH raise)
 * fails closed via hostcall rejection (-1), never returning a fake/copy VA. */
static int shim_mm_map_locked_pages_specify_cache(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    if (!guest || !return_value) return -1;
    *return_value = 0U;
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    if (!context) return -1;

    uint64_t mdl_addr = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint32_t access_mode = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDX];
    uint32_t cache_type = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_R8];
    uint64_t bugcheck_arg = 0U, priority_arg = 0U, requested_addr = 0U;
    if (windows_argument(guest, 3U, &requested_addr) != 0 ||
        windows_argument(guest, 4U, &bugcheck_arg) != 0 ||
        windows_argument(guest, 5U, &priority_arg) != 0)
        return -1;
    (void)requested_addr;
    uint32_t bugcheck_on_failure = (uint32_t)bugcheck_arg;
    uint32_t priority = (uint32_t)priority_arg;

    windows_mdl_info_t info;
    if (windows_mdl_load_live(guest, mdl_addr, &info) != 0)
        return -1;
    if (access_mode != 0U && access_mode != 1U)
        return -1; /* KPROCESSOR_MODE: only KernelMode(0) or UserMode(1). */
    if (access_mode == 0U) {
        if (context->current_irql > DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL)
            return -1;
    } else if (context->current_irql > 1U) {
        return -1; /* UserMode IRQL <= APC_LEVEL (1). */
    }
    if (cache_type >= 6U) /* MmMaximumCacheType == 6 in WDK. */
        return -1;
    if ((priority & ~(0xC0000000U | 0x0000FFFFU)) != 0U)
        return -1; /* Only MdlMappingNoWrite / MdlMappingNoExecute allowed. */
    uint32_t base_priority = priority & 0xFFFFU;
    if (base_priority != 0U && base_priority != 16U && base_priority != 32U)
        return -1; /* Low=0, Normal=16, High=32. */

    if (access_mode == 0U) {
        if (bugcheck_on_failure == 0U) {
            *return_value = 0U; /* Official failure return NULL. */
            return 0;
        }
        return -1; /* BugCheckOnFailure != 0: refuse fault injection into host. */
    }
    return -1; /* UserMode: official failure is SEH exception, not NULL return. */
}

/* MmUnmapLockedPages (VOID): fail-closed. Model creates zero unmap-capable
 * mappings; on nonpaged-pool MDLs unmapping is explicitly illegal per MS Learn.
 * Never returns fake success, never frees or alters underlying pool storage. */
static int shim_mm_unmap_locked_pages(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    if (!guest || !return_value) return -1;
    *return_value = 0U;
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    if (!context || context->current_irql > DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL)
        return -1;
    windows_mdl_info_t info;
    if (windows_mdl_load_live(guest, guest->gpr[DRIVER_COMPAT_X64_RDX], &info) != 0)
        return -1;
    (void)guest->gpr[DRIVER_COMPAT_X64_RCX]; /* BaseAddress: never mapped here. */
    return -1;
}

int driver_compat_windows_shim_work_item_take_next(
    driver_compat_windows_driver_context_t *context,
    driver_compat_windows_work_item_entry_t *entry_out) {
    uint32_t selected = DRIVER_COMPAT_WINDOWS_WORK_ITEM_MAX;
    uintptr_t out_address = (uintptr_t)entry_out;
    uintptr_t context_address = (uintptr_t)context;
    if (!windows_driver_context_valid(context) || !entry_out ||
        sizeof(*entry_out) > UINTPTR_MAX - out_address ||
        sizeof(*context) > UINTPTR_MAX - context_address ||
        (out_address < context_address + sizeof(*context) &&
         context_address < out_address + sizeof(*entry_out)))
        return -1;
    for (uint32_t i = 0; i < context->work_item_count; ++i)
        if (context->work_items[i].queued && !context->work_items[i].running &&
            (selected == DRIVER_COMPAT_WINDOWS_WORK_ITEM_MAX ||
             context->work_items[i].queue_order <
                 context->work_items[selected].queue_order))
            selected = i;
    if (selected == DRIVER_COMPAT_WINDOWS_WORK_ITEM_MAX) return 0;
    driver_compat_windows_work_item_entry_t *entry =
        &context->work_items[selected];
    *entry_out = *entry;
    entry->queued = 0U;
    entry->callback = 0U;
    entry->context_arg = 0U;
    entry->queue_order = 0U;
    entry->running = 1U;
    context->active_work_item_handle = entry->handle;
    return windows_driver_context_valid(context) ? 1 : -1;
}

int driver_compat_windows_shim_work_item_complete(
    driver_compat_windows_driver_context_t *context, uint64_t work_handle) {
    uint32_t index = 0;
    if (!windows_driver_context_valid(context) || !work_handle ||
        context->active_work_item_handle != work_handle ||
        !windows_work_item_find_index(context, work_handle, &index) ||
        !context->work_items[index].running)
        return -1;
    if (context->work_items[index].freed_pending ||
        (context->work_items[index].kind == 2U &&
         context->work_items[index].queued == 0U))
        windows_work_item_remove_at(context, index);
    else
        context->work_items[index].running = 0U;
    context->active_work_item_handle = 0U;
    return windows_driver_context_valid(context) ? 0 : -1;
}

int driver_compat_windows_shim_work_item_has_pending(
    const driver_compat_windows_driver_context_t *context) {
    if (!windows_driver_context_valid(context)) return -1;
    for (uint32_t i = 0; i < context->work_item_count; ++i)
        if (context->work_items[i].queued || context->work_items[i].running)
            return 1;
    return 0;
}

int driver_compat_windows_storport_pause(
    driver_compat_windows_driver_context_t *context,
    uint64_t adapter_extension, uint32_t timeout_seconds,
    uint64_t now_ticks, uint32_t tick_hz) {
    uint64_t duration;
    if (!windows_driver_context_valid(context) ||
        !context->storport.registered ||
        !context->storport_adapter_extension ||
        adapter_extension != context->storport_adapter_extension ||
        !tick_hz ||
        (timeout_seconds && timeout_seconds > UINT64_MAX / tick_hz))
        return -1;
    duration = (uint64_t)timeout_seconds * tick_hz;
    if (duration && now_ticks > UINT64_MAX - duration) return -1;
    context->storport_pause_active = duration ? 1U : 0U;
    context->storport_pause_deadline_ticks =
        duration ? now_ticks + duration : 0U;
    return windows_driver_context_valid(context) ? 0 : -1;
}

int driver_compat_windows_storport_resume(
    driver_compat_windows_driver_context_t *context,
    uint64_t adapter_extension) {
    if (!windows_driver_context_valid(context) ||
        !context->storport.registered ||
        !context->storport_adapter_extension ||
        adapter_extension != context->storport_adapter_extension)
        return -1;
    context->storport_pause_active = 0U;
    context->storport_pause_deadline_ticks = 0U;
    return windows_driver_context_valid(context) ? 0 : -1;
}

int driver_compat_windows_storport_pause_state(
    driver_compat_windows_driver_context_t *context,
    uint64_t now_ticks, uint8_t *paused_out) {
    if (!windows_driver_context_valid(context) || !paused_out) return -1;
    if (context->storport_pause_active &&
        context->storport_pause_deadline_ticks &&
        now_ticks >= context->storport_pause_deadline_ticks) {
        context->storport_pause_active = 0U;
        context->storport_pause_deadline_ticks = 0U;
    }
    *paused_out = (uint8_t)context->storport_pause_active;
    return windows_driver_context_valid(context) ? 0 : -1;
}

static int windows_dpc_object_valid(
    const driver_compat_x64_instance_t *guest, uint64_t guest_address) {
    return guest && guest_address && guest_address <= UINT32_MAX - 8U &&
        !(guest_address & 7U) &&
        driver_compat_x64_guest_range_accessible(
            guest, guest_address, 8U, DRIVER_COMPAT_X64_MEMORY_READ) &&
        driver_compat_x64_guest_range_accessible(
            guest, guest_address, 8U, DRIVER_COMPAT_X64_MEMORY_WRITE);
}

static int shim_ke_initialize_dpc(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t dpc_address = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0U;
    uint64_t deferred_routine = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RDX] : 0U;
    uint64_t deferred_context = guest
        ? guest->gpr[DRIVER_COMPAT_X64_R8] : 0U;
    driver_compat_windows_dpc_entry_t *entry;
    if (!guest || !context || !return_value ||
        !windows_dpc_object_valid(guest, dpc_address) ||
        deferred_routine > UINT32_MAX ||
        (guest->hostcall_count &&
         deferred_routine >= guest->hostcall_thunk_start) ||
        !driver_compat_x64_is_verified_entry(guest, deferred_routine))
        return -1;
    entry = windows_dpc_find(context, dpc_address);
    if (entry) {
        if (entry->pending || entry->running) return -1;
    } else {
        if (context->dpc_count >= DRIVER_COMPAT_WINDOWS_DPC_MAX)
            return -1;
        entry = &context->dpcs[context->dpc_count++];
    }
    *entry = (driver_compat_windows_dpc_entry_t){
        .guest_address = dpc_address,
        .deferred_routine = deferred_routine,
        .deferred_context = deferred_context,
        .initialized = 1U,
        .kind = 0U,
    };
    *return_value = 0U;
    return windows_driver_context_valid(context) ? 0 : -1;
}

static int shim_ke_insert_queue_dpc(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t dpc_address = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0U;
    driver_compat_windows_dpc_entry_t *entry;
    if (!guest || !context || !return_value ||
        !windows_dpc_object_valid(guest, dpc_address) ||
        !(entry = windows_dpc_find(context, dpc_address)) ||
        !entry->initialized)
        return -1;
    if (entry->pending) {
        *return_value = 0U;
        return 0;
    }
    if (context->dpc_queue_order == UINT64_MAX) return -1;
    entry->system_argument1 = guest->gpr[DRIVER_COMPAT_X64_RDX];
    entry->system_argument2 = guest->gpr[DRIVER_COMPAT_X64_R8];
    entry->queue_order = ++context->dpc_queue_order;
    entry->pending = 1U;
    *return_value = 1U;
    return windows_driver_context_valid(context) ? 0 : -1;
}

static int shim_ke_remove_queue_dpc(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t dpc_address = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0U;
    driver_compat_windows_dpc_entry_t *entry;
    if (!guest || !context || !return_value ||
        !windows_dpc_object_valid(guest, dpc_address) ||
        !(entry = windows_dpc_find(context, dpc_address)) ||
        !entry->initialized)
        return -1;
    *return_value = entry->pending ? 1U : 0U;
    if (entry->pending) {
        entry->pending = 0U;
        entry->system_argument1 = 0U;
        entry->system_argument2 = 0U;
        entry->queue_order = 0U;
    }
    return windows_driver_context_valid(context) ? 0 : -1;
}

int driver_compat_windows_shim_enter_guest_irql(
    driver_compat_windows_driver_context_t *context, uint8_t base_irql) {
    if (!windows_driver_context_valid(context) ||
        base_irql < DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL ||
        base_irql > DRIVER_COMPAT_WINDOWS_HIGH_LEVEL ||
        context->current_irql || context->spinlock_depth ||
        context->irql_depth)
        return -1;

    context->current_irql = base_irql;
    context->irql_stack[0] = base_irql;
    context->irql_depth = 1U;
    if (windows_driver_context_valid(context)) return 0;
    context->current_irql = 0U;
    context->irql_stack[0] = 0U;
    context->irql_depth = 0U;
    return -1;
}

int driver_compat_windows_shim_leave_guest_irql(
    driver_compat_windows_driver_context_t *context, uint8_t base_irql) {
    if (!windows_driver_context_valid(context) ||
        base_irql < DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL ||
        base_irql > DRIVER_COMPAT_WINDOWS_HIGH_LEVEL ||
        context->current_irql != base_irql || context->spinlock_depth ||
        context->irql_depth != 1U || context->irql_stack[0] != base_irql)
        return -1;

    context->current_irql = 0U;
    context->irql_stack[0] = 0U;
    context->irql_depth = 0U;
    return windows_driver_context_valid(context) ? 0 : -1;
}

static int windows_guest_spinlock_storage_valid(
    const driver_compat_x64_instance_t *guest, uint64_t lock_address) {
    uint8_t lock_bytes[sizeof(uint64_t)];
    if (!guest || !lock_address || (lock_address & 7U) ||
        !driver_compat_x64_guest_range_accessible(
            guest, lock_address, sizeof(lock_bytes),
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_range_accessible(
            guest, lock_address, sizeof(lock_bytes),
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        driver_compat_x64_guest_copy_from(
            guest, lock_address, lock_bytes, sizeof(lock_bytes)) != 0)
        return 0;
    return 1;
}

static int windows_guest_irql_storage_valid(
    const driver_compat_x64_instance_t *guest, uint64_t irql_address) {
    uint8_t value;
    return guest && irql_address &&
           driver_compat_x64_guest_range_accessible(
               guest, irql_address, sizeof(value),
               DRIVER_COMPAT_X64_MEMORY_READ) &&
           driver_compat_x64_guest_range_accessible(
               guest, irql_address, sizeof(value),
               DRIVER_COMPAT_X64_MEMORY_WRITE) &&
           driver_compat_x64_guest_copy_from(
               guest, irql_address, &value, sizeof(value)) == 0;
}

static int windows_spinlock_is_held(
    const driver_compat_windows_driver_context_t *context,
    uint64_t lock_address) {
    for (uint32_t i = 0; i < context->spinlock_depth; ++i) {
        if (context->spinlock_stack[i].guest_lock_address == lock_address)
            return 1;
    }
    return 0;
}

static int windows_spinlock_push(
    driver_compat_windows_driver_context_t *context, uint64_t lock_address,
    uint8_t acquire_kind, uint8_t *old_irql_out) {
    if (!windows_driver_context_valid(context) || !lock_address ||
        (lock_address & 7U) || context->current_irql > 2U ||
        context->spinlock_depth >=
            DRIVER_COMPAT_WINDOWS_SPINLOCK_DEPTH_MAX ||
        windows_spinlock_is_held(context, lock_address) ||
        ((acquire_kind == WINDOWS_SPINLOCK_ACQUIRE_AT_DPC ||
          acquire_kind == WINDOWS_SPINLOCK_TRY_ACQUIRE_AT_DPC) &&
         context->current_irql != 2U))
        return -1;

    uint8_t old_irql = context->current_irql;
    context->spinlock_stack[context->spinlock_depth++] =
        (driver_compat_windows_spinlock_frame_t){
            .guest_lock_address = lock_address,
            .old_irql = old_irql,
            .acquire_kind = acquire_kind,
        };
    context->current_irql = 2U;
    if (old_irql_out) *old_irql_out = old_irql;
    return 0;
}

static int shim_ke_initialize_spin_lock(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t lock_address = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0;
    uint8_t initialized_lock[sizeof(uint64_t)] = {0};
    if (!context || !return_value ||
        !windows_guest_spinlock_storage_valid(guest, lock_address) ||
        windows_spinlock_is_held(context, lock_address) ||
        driver_compat_x64_guest_copy_to(
            guest, lock_address, initialized_lock,
            sizeof(initialized_lock)) != 0)
        return -1;
    *return_value = 0;
    return 0;
}

static int shim_ke_acquire_spin_lock(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t lock_address = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0;
    uint64_t old_irql_address = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RDX] : 0;
    uint8_t old_irql;
    if (!context || !return_value ||
        !windows_guest_spinlock_storage_valid(guest, lock_address) ||
        !windows_guest_irql_storage_valid(guest, old_irql_address) ||
        (old_irql_address >= lock_address &&
         old_irql_address - lock_address < sizeof(uint64_t)) ||
        windows_spinlock_push(context, lock_address,
                              WINDOWS_SPINLOCK_ACQUIRE_NORMAL,
                              &old_irql) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, old_irql_address, &old_irql, sizeof(old_irql)) != 0)
        return -1;
    *return_value = 0;
    return 0;
}

static int windows_spinlock_release(
    driver_compat_windows_driver_context_t *context, uint64_t lock_address,
    uint8_t release_kind, uint8_t supplied_irql) {
    if (!windows_driver_context_valid(context) || !lock_address ||
        (lock_address & 7U) || !context->spinlock_depth ||
        context->current_irql != 2U)
        return -1;
    driver_compat_windows_spinlock_frame_t *frame =
        &context->spinlock_stack[context->spinlock_depth - 1U];
    if (frame->guest_lock_address != lock_address ||
        frame->old_irql > 2U || frame->acquire_kind != release_kind ||
        supplied_irql != frame->old_irql)
        return -1;
    *frame = (driver_compat_windows_spinlock_frame_t){0};
    context->spinlock_depth--;
    context->current_irql = supplied_irql;
    return 0;
}

static int shim_ke_release_spin_lock(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t lock_address = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0;
    uint64_t supplied_irql = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RDX] : UINT64_MAX;
    if (!context || !return_value || supplied_irql > 2U ||
        !windows_guest_spinlock_storage_valid(guest, lock_address) ||
        !context->spinlock_depth)
        return -1;
    uint8_t acquire_kind =
        context->spinlock_stack[context->spinlock_depth - 1U].acquire_kind;
    if ((acquire_kind != WINDOWS_SPINLOCK_ACQUIRE_NORMAL &&
         acquire_kind != WINDOWS_SPINLOCK_ACQUIRE_RAISE_TO_DPC &&
         acquire_kind != WINDOWS_SPINLOCK_TRY_ACQUIRE_AT_DPC) ||
        windows_spinlock_release(context, lock_address, acquire_kind,
                                  (uint8_t)supplied_irql) != 0)
        return -1;
    *return_value = 0;
    return 0;
}

static int shim_ke_acquire_spin_lock_at_dpc_level(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t lock_address = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0;
    if (!context || !return_value ||
        !windows_guest_spinlock_storage_valid(guest, lock_address) ||
        windows_spinlock_push(context, lock_address,
                              WINDOWS_SPINLOCK_ACQUIRE_AT_DPC, 0) != 0)
        return -1;
    *return_value = 0;
    return 0;
}

static int shim_ke_release_spin_lock_from_dpc_level(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t lock_address = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0;
    if (!context || !return_value ||
        !windows_guest_spinlock_storage_valid(guest, lock_address) ||
        windows_spinlock_release(
            context, lock_address, WINDOWS_SPINLOCK_ACQUIRE_AT_DPC, 2U) != 0)
        return -1;
    *return_value = 0;
    return 0;
}

static int shim_ke_acquire_spin_lock_raise_to_dpc(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t lock_address = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0;
    uint8_t old_irql;
    if (!context || !return_value ||
        !windows_guest_spinlock_storage_valid(guest, lock_address) ||
        windows_spinlock_push(context, lock_address,
                              WINDOWS_SPINLOCK_ACQUIRE_RAISE_TO_DPC,
                              &old_irql) != 0)
        return -1;
    *return_value = old_irql;
    return 0;
}

static int shim_ke_try_to_acquire_spin_lock_at_dpc_level(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t lock_address = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0;
    if (!context || !return_value || context->current_irql != 2U ||
        !windows_guest_spinlock_storage_valid(guest, lock_address))
        return -1;
    if (windows_spinlock_is_held(context, lock_address)) {
        *return_value = 0;
        return 0;
    }
    if (windows_spinlock_push(context, lock_address,
                              WINDOWS_SPINLOCK_TRY_ACQUIRE_AT_DPC, 0) != 0)
        return -1;
    *return_value = 1;
    return 0;
}

static int windows_irql_raise(
    driver_compat_windows_driver_context_t *context, uint8_t new_irql,
    uint8_t *old_irql_out) {
    if (!windows_driver_context_valid(context) || !old_irql_out ||
        new_irql > DRIVER_COMPAT_WINDOWS_HIGH_LEVEL ||
        new_irql < context->current_irql ||
        context->irql_depth >= DRIVER_COMPAT_WINDOWS_IRQL_DEPTH_MAX)
        return -1;
    *old_irql_out = context->current_irql;
    context->irql_stack[context->irql_depth++] = context->current_irql;
    context->current_irql = new_irql;
    return 0;
}

static int windows_irql_lower(
    driver_compat_windows_driver_context_t *context, uint8_t new_irql) {
    if (!windows_driver_context_valid(context) ||
        new_irql > context->current_irql || !context->irql_depth ||
        context->irql_stack[context->irql_depth - 1U] != new_irql ||
        (context->spinlock_depth && new_irql < 2U))
        return -1;
    context->irql_stack[--context->irql_depth] = 0U;
    context->current_irql = new_irql;
    return 0;
}

static int shim_ke_raise_irql(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t new_irql = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RCX] : UINT64_MAX;
    uint64_t old_irql_address = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RDX] : 0;
    uint8_t old_irql;
    if (!context || !return_value ||
        new_irql > DRIVER_COMPAT_WINDOWS_HIGH_LEVEL ||
        !windows_guest_irql_storage_valid(guest, old_irql_address) ||
        windows_irql_raise(context, (uint8_t)new_irql, &old_irql) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, old_irql_address, &old_irql, sizeof(old_irql)) != 0)
        return -1;
    *return_value = 0;
    return 0;
}

static int shim_ke_lower_irql(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t new_irql = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RCX] : UINT64_MAX;
    if (!context || !return_value ||
        new_irql > DRIVER_COMPAT_WINDOWS_HIGH_LEVEL ||
        windows_irql_lower(context, (uint8_t)new_irql) != 0)
        return -1;
    *return_value = 0;
    return 0;
}

static int shim_ke_raise_irql_to_dpc_level(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint8_t old_irql;
    if (!guest || !context || !return_value ||
        windows_irql_raise(context, 2U, &old_irql) != 0)
        return -1;
    *return_value = old_irql;
    return 0;
}

static int shim_ke_get_current_irql(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    if (!guest || !context || !return_value) return -1;
    *return_value = context->current_irql;
    return 0;
}

static int windows_mmio_context_valid(
    const driver_compat_windows_driver_context_t *context) {
    if (!context || !windows_driver_context_valid(context)) return 0;
    return context->device_cap_handle < CAP_HANDLE_LIMIT &&
           context->mmio_cap_handle < CAP_HANDLE_LIMIT &&
           context->bar_index < 6U && context->mmio_pages > 0U &&
           context->mmio_pages <= 4096U &&
           !(context->physical_base &
             (DRIVER_COMPAT_WINDOWS_MMIO_PAGE_SIZE - 1U)) &&
           context->physical_base <= UINT64_MAX -
               (uint64_t)context->mmio_pages *
                   DRIVER_COMPAT_WINDOWS_MMIO_PAGE_SIZE &&
           context->active_mapping_count <=
               DRIVER_COMPAT_WINDOWS_MMIO_MAPPING_MAX;
}

static int windows_mmio_map_range(
    const driver_compat_x64_instance_t *guest,
    driver_compat_windows_driver_context_t *context, uint64_t physical,
    uint64_t size, uint64_t *return_value) {
    uint64_t cap_bytes, cap_end, request_end;
    uint64_t mapped_physical, mapped_end, mapped_bytes, offset_pages, pages;
    if (!guest || !return_value) return -1;
    *return_value = 0;
    if (!windows_mmio_context_valid(context) || !size ||
        physical > UINT64_MAX - size)
        return 0;
    cap_bytes = (uint64_t)context->mmio_pages *
                DRIVER_COMPAT_WINDOWS_MMIO_PAGE_SIZE;
    cap_end = context->physical_base + cap_bytes;
    request_end = physical + size;
    if (physical < context->physical_base || request_end > cap_end) return 0;
    mapped_physical = physical &
        ~(DRIVER_COMPAT_WINDOWS_MMIO_PAGE_SIZE - 1U);
    if (request_end > UINT64_MAX -
                          (DRIVER_COMPAT_WINDOWS_MMIO_PAGE_SIZE - 1U))
        return 0;
    mapped_end = (request_end + DRIVER_COMPAT_WINDOWS_MMIO_PAGE_SIZE - 1U) &
        ~(DRIVER_COMPAT_WINDOWS_MMIO_PAGE_SIZE - 1U);
    if (mapped_end < request_end || mapped_physical < context->physical_base)
        return 0;
    offset_pages = (mapped_physical - context->physical_base) /
                   DRIVER_COMPAT_WINDOWS_MMIO_PAGE_SIZE;
    mapped_bytes = mapped_end - mapped_physical;
    pages = mapped_bytes / DRIVER_COMPAT_WINDOWS_MMIO_PAGE_SIZE;
    if (!pages || offset_pages > context->mmio_pages ||
        pages > context->mmio_pages - offset_pages)
        return 0;

    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_MMIO_MAPPING_MAX; ++i) {
        driver_compat_windows_mmio_mapping_t *mapping =
            &context->mappings[i];
        if (mapping->active && mapping->requested_physical == physical &&
            mapping->requested_size == size) {
            if (mapping->reference_count == UINT32_MAX) return 0;
            mapping->reference_count++;
            *return_value = mapping->guest_pointer;
            return 0;
        }
    }

    uint32_t slot = DRIVER_COMPAT_WINDOWS_MMIO_MAPPING_MAX;
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_MMIO_MAPPING_MAX; ++i) {
        if (!context->mappings[i].active) {
            slot = i;
            break;
        }
    }
    if (slot == DRIVER_COMPAT_WINDOWS_MMIO_MAPPING_MAX ||
        context->active_mapping_count >=
            DRIVER_COMPAT_WINDOWS_MMIO_MAPPING_MAX)
        return 0;

    uint64_t host_base = DRIVER_COMPAT_WINDOWS_MMIO_HOST_BASE +
        (uint64_t)slot * DRIVER_COMPAT_WINDOWS_MMIO_SLOT_STRIDE;
    uint64_t guest_base = DRIVER_COMPAT_WINDOWS_MMIO_GUEST_BASE +
        (uint64_t)slot * DRIVER_COMPAT_WINDOWS_MMIO_SLOT_STRIDE;
    if ((int64_t)syscall5(SYS_MMIO_MAP, context->mmio_cap_handle,
                          host_base, offset_pages, pages,
                          MMIO_MAP_WRITE) != 0)
        return 0;
    if (driver_compat_x64_mmio_region_install(
            (driver_compat_x64_instance_t *)(uintptr_t)guest,
            guest_base, mapped_bytes, (volatile void *)(uintptr_t)host_base,
            DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE) != 0) {
        if ((int64_t)syscall2(SYS_MMIO_UNMAP, context->mmio_cap_handle,
                              host_base) != 0)
            return -1;
        return 0;
    }
    context->mappings[slot] = (driver_compat_windows_mmio_mapping_t){
        .requested_physical = physical,
        .requested_size = size,
        .guest_pointer = guest_base + (physical - mapped_physical),
        .mapped_pages = (uint32_t)pages,
        .reference_count = 1U,
        .active = 1U,
    };
    context->active_mapping_count++;
    *return_value = context->mappings[slot].guest_pointer;
    return 0;
}

static int shim_mm_map_io_space(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_shim_call_context_t *call_context =
        (driver_compat_windows_shim_call_context_t *)operation_context;
    driver_compat_windows_driver_context_t *context =
        call_context && call_context->magic ==
                            DRIVER_COMPAT_WINDOWS_SHIM_CALL_CONTEXT_MAGIC
            ? (driver_compat_windows_driver_context_t *)
                  call_context->driver_context : 0;
    uint64_t physical = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0;
    uint64_t size = guest ? guest->gpr[DRIVER_COMPAT_X64_RDX] : 0;
    uint64_t cache_type = guest
        ? guest->gpr[DRIVER_COMPAT_X64_R8] : UINT64_MAX;
    if (!guest || !return_value) return -1;
    *return_value = 0;
    /* This ABI profile only models noncached device-register mappings. */
    if (cache_type != 0U) return 0;
    return windows_mmio_map_range(guest, context, physical, size,
                                  return_value);
}

static int windows_mmio_unmap_range(
    const driver_compat_x64_instance_t *guest,
    driver_compat_windows_driver_context_t *context, uint64_t pointer,
    uint64_t size, int require_size_match, uint64_t *return_value) {
    if (!windows_mmio_context_valid(context) || !guest || !return_value)
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_MMIO_MAPPING_MAX; ++i) {
        driver_compat_windows_mmio_mapping_t *mapping =
            &context->mappings[i];
        if (!mapping->active || mapping->guest_pointer != pointer ||
            (require_size_match && mapping->requested_size != size) ||
            !mapping->reference_count)
            continue;
        if (mapping->reference_count > 1U) {
            mapping->reference_count--;
            *return_value = 0;
            return 0;
        }
        uint64_t host_base = DRIVER_COMPAT_WINDOWS_MMIO_HOST_BASE +
            (uint64_t)i * DRIVER_COMPAT_WINDOWS_MMIO_SLOT_STRIDE;
        uint64_t guest_base = DRIVER_COMPAT_WINDOWS_MMIO_GUEST_BASE +
            (uint64_t)i * DRIVER_COMPAT_WINDOWS_MMIO_SLOT_STRIDE;
        if ((int64_t)syscall2(SYS_MMIO_UNMAP, context->mmio_cap_handle,
                              host_base) != 0)
            return -1;
        if (driver_compat_x64_mmio_region_remove(
                (driver_compat_x64_instance_t *)(uintptr_t)guest,
                guest_base) != 0)
            return -1;
        context->mappings[i] = (driver_compat_windows_mmio_mapping_t){0};
        context->active_mapping_count--;
        *return_value = 0;
        return 0;
    }
    return -1;
}

static int shim_mm_unmap_io_space(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_shim_call_context_t *call_context =
        (driver_compat_windows_shim_call_context_t *)operation_context;
    driver_compat_windows_driver_context_t *context =
        call_context && call_context->magic ==
                            DRIVER_COMPAT_WINDOWS_SHIM_CALL_CONTEXT_MAGIC
            ? (driver_compat_windows_driver_context_t *)
                  call_context->driver_context : 0;
    if (!guest || !return_value) return -1;
    uint64_t pointer = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint64_t size = guest->gpr[DRIVER_COMPAT_X64_RDX];
    return windows_mmio_unmap_range(guest, context, pointer, size, 1,
                                    return_value);
}

int driver_compat_windows_shim_cleanup_mmio(
    const driver_compat_windows_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance) {
    driver_compat_windows_driver_context_t *context;
    uint32_t active_count = 0;
    if (!driver_compat_windows_shim_binding_validate(binding) || !instance ||
        instance->hostcall_profile_id != binding->profile_id ||
        instance->state != DRIVER_COMPAT_X64_HALTED ||
        !(context = binding->driver_context) ||
        !windows_driver_context_valid(context) ||
        context->active_mapping_count >
            DRIVER_COMPAT_WINDOWS_MMIO_MAPPING_MAX)
        return -1;

    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_MMIO_MAPPING_MAX; ++i) {
        const driver_compat_windows_mmio_mapping_t *mapping =
            &context->mappings[i];
        if (mapping->active > 1U || mapping->reserved) return -1;
        if (!mapping->active) {
            if (mapping->requested_physical || mapping->requested_size ||
                mapping->guest_pointer || mapping->mapped_pages ||
                mapping->reference_count)
                return -1;
            continue;
        }
        if (!mapping->requested_size || !mapping->mapped_pages ||
            mapping->mapped_pages > context->mmio_pages ||
            !mapping->reference_count)
            return -1;
        active_count++;
    }
    if (active_count != context->active_mapping_count) return -1;
    if (!active_count) return 0;
    if (!windows_mmio_context_valid(context)) return -1;

    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_MMIO_MAPPING_MAX; ++i) {
        driver_compat_windows_mmio_mapping_t *mapping =
            &context->mappings[i];
        if (!mapping->active) continue;
        uint64_t host_base = DRIVER_COMPAT_WINDOWS_MMIO_HOST_BASE +
            (uint64_t)i * DRIVER_COMPAT_WINDOWS_MMIO_SLOT_STRIDE;
        uint64_t guest_base = DRIVER_COMPAT_WINDOWS_MMIO_GUEST_BASE +
            (uint64_t)i * DRIVER_COMPAT_WINDOWS_MMIO_SLOT_STRIDE;
        if ((int64_t)syscall2(SYS_MMIO_UNMAP, context->mmio_cap_handle,
                              host_base) != 0)
            return -1;
        if (driver_compat_x64_mmio_region_remove(instance, guest_base) != 0)
            return -1;
        *mapping = (driver_compat_windows_mmio_mapping_t){0};
        context->active_mapping_count--;
    }
    return context->active_mapping_count ? -1 : 0;
}

int driver_compat_windows_shim_validate_dispatch_request(
    const driver_compat_windows_shim_binding_t *binding,
    const driver_compat_x64_instance_t *guest, uint64_t driver_object,
    uint64_t device_object, uint64_t irp_address, uint32_t major_function,
    driver_compat_windows_io_context_t *context_out) {
    windows_guest_driver_object_prefix_t driver_prefix;
    windows_guest_device_object_prefix_t target_prefix;
    uint8_t irp[WINDOWS_IRP_SIZE];
    uint8_t stack[WINDOWS_IO_STACK_LOCATION_SIZE];
    uint8_t file_object[16];
    uint64_t current_device;
    uint64_t current_file;
    uint64_t current;
    uint64_t system_buffer = 0;
    uint64_t information_limit = UINT64_MAX;
    int found_device = 0;

    if (!context_out ||
        !driver_compat_windows_shim_binding_validate(binding) || !guest ||
        host_ranges_overlap(context_out, sizeof(*context_out),
                            binding, sizeof(*binding)) ||
        host_ranges_overlap(context_out, sizeof(*context_out),
                            guest, sizeof(*guest)) ||
        host_ranges_overlap(context_out, sizeof(*context_out),
                            guest->external_guest_memory,
                            guest->external_guest_memory_capacity) ||
        host_ranges_overlap(context_out, sizeof(*context_out),
                            guest->external_instruction_boundaries,
                            guest->external_instruction_boundary_capacity) ||
        binding->profile_id !=
            DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2 ||
        !driver_object || !device_object || !irp_address ||
        major_function == WINDOWS_IRP_MJ_POWER ||
        (major_function != WINDOWS_IRP_MJ_CREATE &&
         major_function != WINDOWS_IRP_MJ_CLOSE &&
         major_function != WINDOWS_IRP_MJ_CLEANUP &&
         major_function != WINDOWS_IRP_MJ_READ &&
         major_function != WINDOWS_IRP_MJ_WRITE &&
         major_function != WINDOWS_IRP_MJ_QUERY_INFORMATION &&
         major_function != WINDOWS_IRP_MJ_DEVICE_CONTROL) ||
        read_guest_driver_prefix(guest, driver_object, &driver_prefix) != 0 ||
        driver_prefix.type != WINDOWS_IO_TYPE_DRIVER ||
        driver_prefix.size != WINDOWS_DRIVER_OBJECT_SIZE ||
        read_guest_device_prefix(guest, device_object, &target_prefix) != 0 ||
        target_prefix.type != WINDOWS_IO_TYPE_DEVICE ||
        target_prefix.size != WINDOWS_DEVICE_OBJECT_SIZE ||
        target_prefix.driver_object != driver_object ||
        (target_prefix.flags & WINDOWS_DO_DEVICE_INITIALIZING) ||
        guest_ranges_overlap(driver_object, WINDOWS_DRIVER_OBJECT_SIZE,
                             device_object, WINDOWS_DEVICE_OBJECT_SIZE) ||
        !driver_compat_x64_guest_range_accessible(
            guest, irp_address, sizeof(irp), DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_range_accessible(
            guest, irp_address, sizeof(irp), DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        driver_compat_x64_guest_copy_from(
            guest, irp_address, irp, sizeof(irp)) != 0)
        return -1;

    current = driver_prefix.device_object;
    for (uint32_t count = 0;
         current && count < WINDOWS_DRIVER_DEVICE_LIMIT; ++count) {
        windows_guest_device_object_prefix_t current_prefix;
        if (read_guest_device_prefix(guest, current, &current_prefix) != 0 ||
            current_prefix.type != WINDOWS_IO_TYPE_DEVICE ||
            current_prefix.size != WINDOWS_DEVICE_OBJECT_SIZE ||
            current_prefix.driver_object != driver_object)
            return -1;
        if (current == device_object) {
            found_device = 1;
            break;
        }
        current = current_prefix.next_device;
    }
    if (!found_device || read_u16(irp) != WINDOWS_IRP_TYPE ||
        read_u16(irp + 2U) != WINDOWS_IRP_SIZE ||
        irp[WINDOWS_IRP_REQUESTOR_MODE_OFFSET] != 1U ||
        irp[WINDOWS_IRP_STACK_COUNT_OFFSET] != 1U ||
        irp[WINDOWS_IRP_CURRENT_LOCATION_OFFSET] != 1U)
        return -1;

    uint64_t stack_address = read_u64(
        irp + WINDOWS_IRP_CURRENT_STACK_OFFSET);
    if (!stack_address ||
        irp_address > UINT64_MAX - sizeof(irp) ||
        stack_address != irp_address + sizeof(irp) ||
        guest_ranges_overlap(irp_address, sizeof(irp), stack_address,
                             sizeof(stack)) ||
        guest_ranges_overlap(irp_address, sizeof(irp), driver_object,
                             WINDOWS_DRIVER_OBJECT_SIZE) ||
        guest_ranges_overlap(irp_address, sizeof(irp), device_object,
                             WINDOWS_DEVICE_OBJECT_SIZE) ||
        guest_ranges_overlap(stack_address, sizeof(stack), driver_object,
                             WINDOWS_DRIVER_OBJECT_SIZE) ||
        guest_ranges_overlap(stack_address, sizeof(stack), device_object,
                             WINDOWS_DEVICE_OBJECT_SIZE) ||
        !driver_compat_x64_guest_range_accessible(
            guest, stack_address, sizeof(stack),
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_range_accessible(
            guest, stack_address, sizeof(stack),
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        driver_compat_x64_guest_copy_from(
            guest, stack_address, stack, sizeof(stack)) != 0)
        return -1;

    current_device = read_u64(stack + WINDOWS_IO_STACK_DEVICE_OFFSET);
    current_file = read_u64(stack + WINDOWS_IO_STACK_FILE_OFFSET);
    if (stack[WINDOWS_IO_STACK_MAJOR_OFFSET] != major_function ||
        current_device != device_object || !current_file ||
        guest_ranges_overlap(current_file, WINDOWS_FILE_OBJECT_SIZE,
                             irp_address, sizeof(irp)) ||
        guest_ranges_overlap(current_file, WINDOWS_FILE_OBJECT_SIZE,
                             stack_address, sizeof(stack)) ||
        guest_ranges_overlap(current_file, WINDOWS_FILE_OBJECT_SIZE,
                             driver_object, WINDOWS_DRIVER_OBJECT_SIZE) ||
        guest_ranges_overlap(current_file, WINDOWS_FILE_OBJECT_SIZE,
                             device_object, WINDOWS_DEVICE_OBJECT_SIZE) ||
        !driver_compat_x64_guest_range_accessible(
            guest, current_file, WINDOWS_FILE_OBJECT_SIZE,
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_range_accessible(
            guest, current_file, WINDOWS_FILE_OBJECT_SIZE,
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        driver_compat_x64_guest_copy_from(
            guest, current_file, file_object, sizeof(file_object)) != 0 ||
        read_u16(file_object) != WINDOWS_FILE_OBJECT_TYPE ||
        read_u16(file_object + 2U) != WINDOWS_FILE_OBJECT_SIZE ||
        read_u64(file_object + WINDOWS_FILE_OBJECT_DEVICE_OFFSET) !=
            device_object)
        return -1;

    if (major_function == WINDOWS_IRP_MJ_DEVICE_CONTROL) {
        uint64_t parameters = WINDOWS_IO_STACK_PARAMETERS_OFFSET;
        uint32_t output_length = read_u32(stack + parameters);
        uint32_t input_length = read_u32(stack + parameters + 8U);
        uint32_t control_code = read_u32(stack + parameters + 16U);
        system_buffer = read_u64(
            irp + WINDOWS_IRP_SYSTEM_BUFFER_OFFSET);
        uint32_t transfer_length = output_length > input_length
            ? output_length : input_length;

        if ((control_code & WINDOWS_IOCTL_METHOD_MASK) !=
                WINDOWS_IOCTL_METHOD_BUFFERED ||
            output_length > WINDOWS_IO_BUFFER_LIMIT ||
            input_length > WINDOWS_IO_BUFFER_LIMIT ||
            read_u64(stack + parameters + 24U) != 0U ||
            (transfer_length &&
             (!system_buffer ||
              guest_ranges_overlap(system_buffer, transfer_length,
                                   irp_address, sizeof(irp)) ||
              guest_ranges_overlap(system_buffer, transfer_length,
                                   stack_address, sizeof(stack)) ||
              guest_ranges_overlap(system_buffer, transfer_length,
                                   current_file, WINDOWS_FILE_OBJECT_SIZE) ||
              guest_ranges_overlap(system_buffer, transfer_length,
                                   device_object,
                                   WINDOWS_DEVICE_OBJECT_SIZE) ||
              guest_ranges_overlap(system_buffer, transfer_length,
                                   driver_object,
                                   WINDOWS_DRIVER_OBJECT_SIZE) ||
              !driver_compat_x64_guest_range_accessible(
                  guest, system_buffer, transfer_length,
                  DRIVER_COMPAT_X64_MEMORY_READ) ||
              !driver_compat_x64_guest_range_accessible(
                  guest, system_buffer, transfer_length,
                  DRIVER_COMPAT_X64_MEMORY_WRITE))))
            return -1;
        information_limit = output_length;
    } else if (major_function == WINDOWS_IRP_MJ_READ ||
               major_function == WINDOWS_IRP_MJ_WRITE) {
        uint64_t parameters = WINDOWS_IO_STACK_PARAMETERS_OFFSET;
        uint32_t length = read_u32(stack + parameters);
        system_buffer = read_u64(irp + WINDOWS_IRP_SYSTEM_BUFFER_OFFSET);
        if (read_u32(stack + parameters + 4U) != 0U ||
            read_u64(stack + parameters + 8U) != 0U ||
            length > WINDOWS_IO_BUFFER_LIMIT ||
            ((length != 0U) != (system_buffer != 0U)) ||
            (length &&
             (guest_ranges_overlap(system_buffer, length,
                                   irp_address, sizeof(irp)) ||
              guest_ranges_overlap(system_buffer, length,
                                   stack_address, sizeof(stack)) ||
              guest_ranges_overlap(system_buffer, length,
                                   current_file, WINDOWS_FILE_OBJECT_SIZE) ||
              guest_ranges_overlap(system_buffer, length,
                                   device_object,
                                   WINDOWS_DEVICE_OBJECT_SIZE) ||
              guest_ranges_overlap(system_buffer, length,
                                   driver_object,
                                   WINDOWS_DRIVER_OBJECT_SIZE) ||
              !driver_compat_x64_guest_range_accessible(
                  guest, system_buffer, length,
                  DRIVER_COMPAT_X64_MEMORY_READ) ||
              !driver_compat_x64_guest_range_accessible(
                  guest, system_buffer, length,
                  DRIVER_COMPAT_X64_MEMORY_WRITE))))
            return -1;
        information_limit = length;
    } else if (major_function == WINDOWS_IRP_MJ_QUERY_INFORMATION) {
        uint64_t parameters = WINDOWS_IO_STACK_PARAMETERS_OFFSET;
        uint32_t length = read_u32(stack + parameters);
        system_buffer = read_u64(
            irp + WINDOWS_IRP_SYSTEM_BUFFER_OFFSET);
        if (!length || length > WINDOWS_IO_BUFFER_LIMIT || !system_buffer ||
            guest_ranges_overlap(system_buffer, length,
                                 irp_address, sizeof(irp)) ||
            guest_ranges_overlap(system_buffer, length,
                                 stack_address, sizeof(stack)) ||
            guest_ranges_overlap(system_buffer, length,
                                 current_file, WINDOWS_FILE_OBJECT_SIZE) ||
            guest_ranges_overlap(system_buffer, length,
                                 device_object,
                                 WINDOWS_DEVICE_OBJECT_SIZE) ||
            guest_ranges_overlap(system_buffer, length,
                                 driver_object,
                                 WINDOWS_DRIVER_OBJECT_SIZE) ||
            !driver_compat_x64_guest_range_accessible(
                guest, system_buffer, length,
                DRIVER_COMPAT_X64_MEMORY_READ) ||
            !driver_compat_x64_guest_range_accessible(
                guest, system_buffer, length,
                DRIVER_COMPAT_X64_MEMORY_WRITE))
            return -1;
        information_limit = length;
    }
    *context_out = (driver_compat_windows_io_context_t){
        .magic = DRIVER_COMPAT_WINDOWS_IO_CONTEXT_MAGIC,
        .irp_address = irp_address,
        .device_object = device_object,
        .system_buffer = system_buffer,
        .information_limit = information_limit,
        .major_function = major_function,
    };
    return 0;
}

int driver_compat_windows_shim_validate_power_dispatch_request(
    const driver_compat_windows_shim_binding_t *binding,
    const driver_compat_x64_instance_t *guest, uint64_t driver_object,
    uint64_t fdo_address, uint64_t physical_device_object,
    uint64_t irp_address,
    driver_compat_windows_io_context_t *context_out) {
    const driver_compat_windows_driver_context_t *driver_context;
    windows_guest_driver_object_prefix_t driver_prefix;
    windows_guest_device_object_prefix_t fdo_prefix, pdo_prefix;
    uint8_t irp[WINDOWS_IRP_SIZE];
    uint8_t stacks[WINDOWS_IO_STACK_SLOTS][WINDOWS_IO_STACK_LOCATION_SIZE];
    uint64_t stack_base, fdo_stack;

    if (!context_out || !driver_compat_windows_shim_binding_validate(binding) ||
        !guest ||
        host_ranges_overlap(context_out, sizeof(*context_out), binding,
                            sizeof(*binding)) ||
        host_ranges_overlap(context_out, sizeof(*context_out), guest,
                            sizeof(*guest)) ||
        host_ranges_overlap(context_out, sizeof(*context_out),
                            guest->external_guest_memory,
                            guest->external_guest_memory_capacity) ||
        host_ranges_overlap(context_out, sizeof(*context_out),
                            guest->external_instruction_boundaries,
                            guest->external_instruction_boundary_capacity) ||
        binding->profile_id !=
            DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2 ||
        !(driver_context = binding->driver_context) ||
        driver_context->pnp_started != 1U ||
        driver_context->driver_object != driver_object ||
        driver_context->attached_device_object != fdo_address ||
        driver_context->physical_device_object != physical_device_object ||
        driver_context->lower_device_object != physical_device_object ||
        !driver_object || !fdo_address || !physical_device_object ||
        !irp_address || irp_address > UINT64_MAX - WINDOWS_IRP_SIZE -
            WINDOWS_IO_STACK_TOTAL_SIZE ||
        read_guest_driver_prefix(guest, driver_object, &driver_prefix) != 0 ||
        driver_prefix.type != WINDOWS_IO_TYPE_DRIVER ||
        driver_prefix.size != WINDOWS_DRIVER_OBJECT_SIZE ||
        read_guest_device_prefix(guest, fdo_address, &fdo_prefix) != 0 ||
        fdo_prefix.type != WINDOWS_IO_TYPE_DEVICE ||
        fdo_prefix.size != WINDOWS_DEVICE_OBJECT_SIZE ||
        fdo_prefix.driver_object != driver_object ||
        (fdo_prefix.flags & DRIVER_COMPAT_WINDOWS_DO_DEVICE_INITIALIZING) ||
        read_guest_device_prefix(guest, physical_device_object,
                                 &pdo_prefix) != 0 ||
        pdo_prefix.type != WINDOWS_IO_TYPE_DEVICE ||
        pdo_prefix.size != WINDOWS_DEVICE_OBJECT_SIZE ||
        pdo_prefix.driver_object != driver_context->bus_driver_object ||
        pdo_prefix.attached_device != fdo_address ||
        windows_driver_owns_device(guest, driver_object, fdo_address, 0) != 1 ||
        guest_ranges_overlap(driver_object, WINDOWS_DRIVER_OBJECT_SIZE,
                             irp_address, WINDOWS_IRP_SIZE +
                                 WINDOWS_IO_STACK_TOTAL_SIZE) ||
        guest_ranges_overlap(fdo_address, WINDOWS_DEVICE_OBJECT_SIZE,
                             irp_address, WINDOWS_IRP_SIZE +
                                 WINDOWS_IO_STACK_TOTAL_SIZE) ||
        guest_ranges_overlap(physical_device_object,
                             WINDOWS_DEVICE_OBJECT_SIZE, irp_address,
                             WINDOWS_IRP_SIZE +
                                 WINDOWS_IO_STACK_TOTAL_SIZE) ||
        !driver_compat_x64_guest_range_accessible(
            guest, irp_address,
            WINDOWS_IRP_SIZE + WINDOWS_IO_STACK_TOTAL_SIZE,
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_range_accessible(
            guest, irp_address,
            WINDOWS_IRP_SIZE + WINDOWS_IO_STACK_TOTAL_SIZE,
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        driver_compat_x64_guest_copy_from(guest, irp_address, irp,
                                          sizeof(irp)) != 0)
        return -1;
    if (read_u16(irp) != WINDOWS_IRP_TYPE ||
        read_u16(irp + 2U) != WINDOWS_IRP_SIZE ||
        irp[WINDOWS_IRP_REQUESTOR_MODE_OFFSET] != 0U ||
        irp[WINDOWS_IRP_STACK_COUNT_OFFSET] != WINDOWS_IO_STACK_SLOTS ||
        irp[WINDOWS_IRP_CURRENT_LOCATION_OFFSET] != WINDOWS_IO_STACK_SLOTS)
        return -1;
    stack_base = irp_address + WINDOWS_IRP_SIZE;
    fdo_stack = stack_base + WINDOWS_IO_STACK_LOCATION_SIZE;
    if (read_u64(irp + WINDOWS_IRP_CURRENT_STACK_OFFSET) != fdo_stack ||
        driver_compat_x64_guest_copy_from(guest, stack_base, stacks[0],
                                          sizeof(stacks[0])) != 0 ||
        driver_compat_x64_guest_copy_from(guest, fdo_stack, stacks[1],
                                          sizeof(stacks[1])) != 0)
        return -1;
    const uint64_t devices[] = {physical_device_object, fdo_address};
    for (uint32_t i = 0U; i < WINDOWS_IO_STACK_SLOTS; ++i) {
        const uint8_t *stack = stacks[i];
        uint32_t parameters = WINDOWS_IO_STACK_PARAMETERS_OFFSET;
        if (stack[WINDOWS_IO_STACK_MAJOR_OFFSET] != WINDOWS_IRP_MJ_POWER ||
            stack[WINDOWS_IO_STACK_MAJOR_OFFSET + 1U] !=
                DRIVER_COMPAT_WINDOWS_POWER_MINOR_QUERY ||
            read_u64(stack + WINDOWS_IO_STACK_DEVICE_OFFSET) != devices[i] ||
            read_u32(stack + parameters) != 0U || /* SystemContext */
            read_u32(stack + parameters + 4U) != 1U || /* DevicePowerState */
            read_u32(stack + parameters + 8U) != 1U || /* PowerDeviceD0 */
            read_u32(stack + parameters + 12U) != 0U || /* ShutdownType */
            read_u64(stack + WINDOWS_IO_STACK_COMPLETION_OFFSET) != 0U ||
            stack[WINDOWS_IO_STACK_CONTROL_OFFSET] != 0U)
            return -1;
    }
    *context_out = (driver_compat_windows_io_context_t){
        .magic = DRIVER_COMPAT_WINDOWS_IO_CONTEXT_MAGIC,
        .irp_address = irp_address,
        .device_object = fdo_address,
        .major_function = WINDOWS_IRP_MJ_POWER,
        .minor_function = DRIVER_COMPAT_WINDOWS_POWER_MINOR_QUERY,
    };
    return 0;
}

int driver_compat_windows_shim_validate_pnp_start_request(
    const driver_compat_windows_shim_binding_t *binding,
    const driver_compat_x64_instance_t *guest, uint64_t driver_object,
    uint64_t fdo_address, uint64_t physical_device_object,
    uint64_t irp_address,
    driver_compat_windows_io_context_t *context_out) {
    const driver_compat_windows_driver_context_t *driver_context;
    uint8_t irp[WINDOWS_IRP_SIZE];
    uint8_t fdo_stack[WINDOWS_IO_STACK_LOCATION_SIZE];
    uint8_t pdo_stack[WINDOWS_IO_STACK_LOCATION_SIZE];
    uint8_t raw[WINDOWS_CM_RESOURCE_LIST_SIZE];
    uint8_t translated[WINDOWS_CM_RESOURCE_LIST_SIZE];
    uint8_t expected_raw[WINDOWS_CM_RESOURCE_LIST_SIZE];
    uint8_t expected_translated[WINDOWS_CM_RESOURCE_LIST_SIZE];
    windows_guest_device_object_prefix_t fdo_prefix;
    windows_guest_driver_object_prefix_t driver_prefix;
    uint64_t stack_base, fdo_stack_address, raw_address, translated_address;
    if (!context_out ||
        !driver_compat_windows_shim_binding_validate(binding) || !guest ||
        host_ranges_overlap(context_out, sizeof(*context_out), binding,
                            sizeof(*binding)) ||
        host_ranges_overlap(context_out, sizeof(*context_out), guest,
                            sizeof(*guest)) ||
        host_ranges_overlap(context_out, sizeof(*context_out),
                            guest->external_guest_memory,
                            guest->external_guest_memory_capacity) ||
        host_ranges_overlap(context_out, sizeof(*context_out),
                            guest->external_instruction_boundaries,
                            guest->external_instruction_boundary_capacity) ||
        binding->profile_id !=
            DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2 ||
        !(driver_context = binding->driver_context) ||
        driver_context->pnp_started != 2U ||
        driver_context->driver_object != driver_object ||
        driver_context->attached_device_object != fdo_address ||
        driver_context->physical_device_object != physical_device_object ||
        driver_context->lower_device_object != physical_device_object ||
        !driver_object || !fdo_address || !physical_device_object ||
        !irp_address || irp_address > UINT64_MAX -
            WINDOWS_PNP_START_PACKET_SIZE ||
        read_guest_driver_prefix(guest, driver_object, &driver_prefix) != 0 ||
        driver_prefix.type != WINDOWS_IO_TYPE_DRIVER ||
        driver_prefix.size != WINDOWS_DRIVER_OBJECT_SIZE ||
        read_guest_device_prefix(guest, fdo_address, &fdo_prefix) != 0 ||
        fdo_prefix.type != WINDOWS_IO_TYPE_DEVICE ||
        fdo_prefix.size != WINDOWS_DEVICE_OBJECT_SIZE ||
        fdo_prefix.driver_object != driver_object ||
        windows_driver_owns_device(guest, driver_object, fdo_address, 0) != 1 ||
        guest_ranges_overlap(driver_object, WINDOWS_DRIVER_OBJECT_SIZE,
                             irp_address, WINDOWS_PNP_START_PACKET_SIZE) ||
        guest_ranges_overlap(fdo_address, WINDOWS_DEVICE_OBJECT_SIZE,
                             irp_address, WINDOWS_PNP_START_PACKET_SIZE) ||
        guest_ranges_overlap(physical_device_object,
                             WINDOWS_DEVICE_OBJECT_SIZE, irp_address,
                             WINDOWS_PNP_START_PACKET_SIZE) ||
        !driver_compat_x64_guest_range_accessible(
            guest, irp_address, WINDOWS_PNP_START_PACKET_SIZE,
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_range_accessible(
            guest, irp_address, WINDOWS_PNP_START_PACKET_SIZE,
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        driver_compat_x64_guest_copy_from(guest, irp_address, irp,
                                          sizeof(irp)) != 0)
        return -1;
    if (read_u16(irp) != WINDOWS_IRP_TYPE ||
        read_u16(irp + 2U) != WINDOWS_IRP_SIZE ||
        irp[WINDOWS_IRP_REQUESTOR_MODE_OFFSET] != 0U ||
        irp[WINDOWS_IRP_STACK_COUNT_OFFSET] != WINDOWS_IO_STACK_SLOTS ||
        irp[WINDOWS_IRP_CURRENT_LOCATION_OFFSET] != WINDOWS_IO_STACK_SLOTS)
        return -1;
    stack_base = irp_address + WINDOWS_IRP_SIZE;
    fdo_stack_address = stack_base + WINDOWS_IO_STACK_LOCATION_SIZE;
    raw_address = irp_address + WINDOWS_IRP_SIZE +
                  WINDOWS_IO_STACK_TOTAL_SIZE;
    translated_address = raw_address + WINDOWS_CM_RESOURCE_LIST_SIZE;
    if (read_u64(irp + WINDOWS_IRP_CURRENT_STACK_OFFSET) !=
            fdo_stack_address ||
        driver_compat_x64_guest_copy_from(guest, stack_base, pdo_stack,
                                          sizeof(pdo_stack)) != 0 ||
        driver_compat_x64_guest_copy_from(guest, fdo_stack_address, fdo_stack,
                                          sizeof(fdo_stack)) != 0 ||
        driver_compat_x64_guest_copy_from(guest, raw_address, raw,
                                          sizeof(raw)) != 0 ||
        driver_compat_x64_guest_copy_from(guest, translated_address,
                                          translated, sizeof(translated)) != 0 ||
        windows_pnp_resource_lists(driver_context, expected_raw,
                                   expected_translated) != 0)
        return -1;
    if (pdo_stack[WINDOWS_IO_STACK_MAJOR_OFFSET] != WINDOWS_IRP_MJ_PNP ||
        pdo_stack[WINDOWS_IO_STACK_MAJOR_OFFSET + 1U] !=
            WINDOWS_IRP_MN_START_DEVICE ||
        fdo_stack[WINDOWS_IO_STACK_MAJOR_OFFSET] != WINDOWS_IRP_MJ_PNP ||
        fdo_stack[WINDOWS_IO_STACK_MAJOR_OFFSET + 1U] !=
            WINDOWS_IRP_MN_START_DEVICE ||
        read_u64(pdo_stack + WINDOWS_IO_STACK_DEVICE_OFFSET) !=
            physical_device_object ||
        read_u64(fdo_stack + WINDOWS_IO_STACK_DEVICE_OFFSET) != fdo_address ||
        read_u64(pdo_stack + WINDOWS_IO_STACK_PARAMETERS_OFFSET) !=
            raw_address ||
        read_u64(pdo_stack + WINDOWS_IO_STACK_PARAMETERS_OFFSET + 8U) !=
            translated_address ||
        read_u64(fdo_stack + WINDOWS_IO_STACK_PARAMETERS_OFFSET) !=
            raw_address ||
        read_u64(fdo_stack + WINDOWS_IO_STACK_PARAMETERS_OFFSET + 8U) !=
            translated_address)
        return -1;
    for (uint32_t i = 0; i < WINDOWS_CM_RESOURCE_LIST_SIZE; ++i) {
        if (raw[i] != expected_raw[i] ||
            translated[i] != expected_translated[i])
            return -1;
    }
    *context_out = (driver_compat_windows_io_context_t){
        .magic = DRIVER_COMPAT_WINDOWS_IO_CONTEXT_MAGIC,
        .irp_address = irp_address,
        .device_object = fdo_address,
        .major_function = WINDOWS_IRP_MJ_PNP,
        .minor_function = WINDOWS_IRP_MN_START_DEVICE,
        .raw_resource_list = raw_address,
        .translated_resource_list = translated_address,
    };
    return 0;
}

int driver_compat_windows_shim_validate_pnp_remove_request(
    const driver_compat_windows_shim_binding_t *binding,
    const driver_compat_x64_instance_t *guest, uint64_t driver_object,
    uint64_t fdo_address, uint64_t physical_device_object,
    uint64_t irp_address,
    driver_compat_windows_io_context_t *context_out) {
    const driver_compat_windows_driver_context_t *driver_context;
    uint8_t irp[WINDOWS_IRP_SIZE];
    uint8_t fdo_stack[WINDOWS_IO_STACK_LOCATION_SIZE];
    uint8_t pdo_stack[WINDOWS_IO_STACK_LOCATION_SIZE];
    uint64_t stack_base, fdo_stack_address;
    if (!context_out ||
        !driver_compat_windows_shim_binding_validate(binding) || !guest ||
        host_ranges_overlap(context_out, sizeof(*context_out), binding,
                            sizeof(*binding)) ||
        host_ranges_overlap(context_out, sizeof(*context_out), guest,
                            sizeof(*guest)) ||
        host_ranges_overlap(context_out, sizeof(*context_out),
                            guest->external_guest_memory,
                            guest->external_guest_memory_capacity) ||
        host_ranges_overlap(context_out, sizeof(*context_out),
                            guest->external_instruction_boundaries,
                            guest->external_instruction_boundary_capacity) ||
        binding->profile_id !=
            DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2 ||
        !(driver_context = binding->driver_context) ||
        driver_context->pnp_started != 3U ||
        driver_context->driver_object != driver_object ||
        driver_context->attached_device_object != fdo_address ||
        driver_context->physical_device_object != physical_device_object ||
        driver_context->lower_device_object != physical_device_object ||
        !driver_object || !fdo_address || !physical_device_object ||
        !irp_address || irp_address > UINT64_MAX -
            WINDOWS_PNP_START_PACKET_SIZE ||
        read_guest_driver_prefix(guest, driver_object, &(windows_guest_driver_object_prefix_t){0}) != 0 ||
        read_guest_device_prefix(guest, fdo_address,
                                 &(windows_guest_device_object_prefix_t){0}) != 0 ||
        windows_driver_owns_device(guest, driver_object, fdo_address, 0) != 1 ||
        guest_ranges_overlap(driver_object, WINDOWS_DRIVER_OBJECT_SIZE,
                             irp_address, WINDOWS_PNP_START_PACKET_SIZE) ||
        guest_ranges_overlap(fdo_address, WINDOWS_DEVICE_OBJECT_SIZE,
                             irp_address, WINDOWS_PNP_START_PACKET_SIZE) ||
        guest_ranges_overlap(physical_device_object,
                             WINDOWS_DEVICE_OBJECT_SIZE, irp_address,
                             WINDOWS_PNP_START_PACKET_SIZE) ||
        !driver_compat_x64_guest_range_accessible(
            guest, irp_address, WINDOWS_PNP_START_PACKET_SIZE,
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_range_accessible(
            guest, irp_address, WINDOWS_PNP_START_PACKET_SIZE,
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        driver_compat_x64_guest_copy_from(guest, irp_address, irp,
                                          sizeof(irp)) != 0)
        return -1;
    if (read_u16(irp) != WINDOWS_IRP_TYPE ||
        read_u16(irp + 2U) != WINDOWS_IRP_SIZE ||
        irp[WINDOWS_IRP_REQUESTOR_MODE_OFFSET] != 0U ||
        irp[WINDOWS_IRP_STACK_COUNT_OFFSET] != WINDOWS_IO_STACK_SLOTS ||
        irp[WINDOWS_IRP_CURRENT_LOCATION_OFFSET] != WINDOWS_IO_STACK_SLOTS)
        return -1;
    stack_base = irp_address + WINDOWS_IRP_SIZE;
    fdo_stack_address = stack_base + WINDOWS_IO_STACK_LOCATION_SIZE;
    if (read_u64(irp + WINDOWS_IRP_CURRENT_STACK_OFFSET) !=
            fdo_stack_address ||
        driver_compat_x64_guest_copy_from(guest, stack_base, pdo_stack,
                                          sizeof(pdo_stack)) != 0 ||
        driver_compat_x64_guest_copy_from(guest, fdo_stack_address, fdo_stack,
                                          sizeof(fdo_stack)) != 0)
        return -1;
    const uint8_t *stacks[] = {pdo_stack, fdo_stack};
    const uint64_t devices[] = {physical_device_object, fdo_address};
    for (uint32_t i = 0; i < WINDOWS_IO_STACK_SLOTS; ++i) {
        if (stacks[i][WINDOWS_IO_STACK_MAJOR_OFFSET] != WINDOWS_IRP_MJ_PNP ||
            stacks[i][WINDOWS_IO_STACK_MAJOR_OFFSET + 1U] !=
                DRIVER_COMPAT_WINDOWS_PNP_MINOR_REMOVE_DEVICE ||
            read_u64(stacks[i] + WINDOWS_IO_STACK_DEVICE_OFFSET) != devices[i] ||
            read_u64(stacks[i] + WINDOWS_IO_STACK_PARAMETERS_OFFSET) != 0U ||
            read_u64(stacks[i] + WINDOWS_IO_STACK_PARAMETERS_OFFSET + 8U) != 0U ||
            read_u64(stacks[i] + WINDOWS_IO_STACK_COMPLETION_OFFSET) != 0U ||
            stacks[i][WINDOWS_IO_STACK_CONTROL_OFFSET] != 0U)
            return -1;
    }
    for (uint32_t i = 0; i < 2U * WINDOWS_CM_RESOURCE_LIST_SIZE; ++i) {
        uint8_t byte;
        if (driver_compat_x64_guest_copy_from(
                guest, irp_address + WINDOWS_IRP_SIZE +
                           WINDOWS_IO_STACK_TOTAL_SIZE + i,
                &byte, sizeof(byte)) != 0 || byte != 0U)
            return -1;
    }
    *context_out = (driver_compat_windows_io_context_t){
        .magic = DRIVER_COMPAT_WINDOWS_IO_CONTEXT_MAGIC,
        .irp_address = irp_address,
        .device_object = fdo_address,
        .major_function = WINDOWS_IRP_MJ_PNP,
        .minor_function =
            DRIVER_COMPAT_WINDOWS_PNP_MINOR_REMOVE_DEVICE,
    };
    return 0;
}

static const driver_compat_windows_shim_export_t minimal_rtl_exports[] = {
    {"RtlInitUnicodeString", sizeof("RtlInitUnicodeString") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_INIT_UNICODE_STRING,
     shim_rtl_init_unicode_string},
    {"RtlInitUnicodeStringEx", sizeof("RtlInitUnicodeStringEx") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_INIT_UNICODE_STRING_EX,
     shim_rtl_init_unicode_string},
    {"RtlCopyUnicodeString", sizeof("RtlCopyUnicodeString") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_COPY_UNICODE_STRING,
     shim_rtl_copy_unicode_string},
    {"RtlAppendUnicodeStringToString",
     sizeof("RtlAppendUnicodeStringToString") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_APPEND_UNICODE_STRING,
     shim_rtl_append_unicode_string},
};

static const driver_compat_windows_shim_export_t nt_pool_exports[] = {
    {"RtlInitUnicodeString", sizeof("RtlInitUnicodeString") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_INIT_UNICODE_STRING,
     shim_rtl_init_unicode_string},
    {"RtlInitUnicodeStringEx", sizeof("RtlInitUnicodeStringEx") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_INIT_UNICODE_STRING_EX,
     shim_rtl_init_unicode_string},
    {"RtlCopyUnicodeString", sizeof("RtlCopyUnicodeString") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_COPY_UNICODE_STRING,
     shim_rtl_copy_unicode_string},
    {"RtlAppendUnicodeStringToString",
     sizeof("RtlAppendUnicodeStringToString") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_APPEND_UNICODE_STRING,
     shim_rtl_append_unicode_string},
    {"ExAllocatePool2", sizeof("ExAllocatePool2") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_EX_ALLOCATE_POOL2,
     shim_ex_allocate_pool2},
    {"ExAllocatePoolWithTag", sizeof("ExAllocatePoolWithTag") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_EX_ALLOCATE_POOL_WITH_TAG,
     shim_ex_allocate_pool_with_tag},
    {"ExFreePoolWithTag", sizeof("ExFreePoolWithTag") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_EX_FREE_POOL_WITH_TAG,
     shim_ex_free_pool_with_tag},
    {"ExFreePool", sizeof("ExFreePool") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_EX_FREE_POOL, shim_ex_free_pool},
    {"ExAllocatePool", sizeof("ExAllocatePool") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_EX_ALLOCATE_POOL, shim_ex_allocate_pool},
};

static const driver_compat_windows_shim_export_t nt_base_exports[] = {
    {"RtlInitUnicodeString", sizeof("RtlInitUnicodeString") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_INIT_UNICODE_STRING,
     shim_rtl_init_unicode_string},
    {"RtlInitUnicodeStringEx", sizeof("RtlInitUnicodeStringEx") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_INIT_UNICODE_STRING_EX,
     shim_rtl_init_unicode_string},
    {"RtlCopyUnicodeString", sizeof("RtlCopyUnicodeString") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_COPY_UNICODE_STRING,
     shim_rtl_copy_unicode_string},
    {"RtlAppendUnicodeStringToString",
     sizeof("RtlAppendUnicodeStringToString") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_APPEND_UNICODE_STRING,
     shim_rtl_append_unicode_string},
    {"RtlCompareMemory", sizeof("RtlCompareMemory") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_COMPARE_MEMORY,
     shim_rtl_compare_memory},
    {"RtlCopyMemory", sizeof("RtlCopyMemory") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_COPY_MEMORY, shim_rtl_copy_memory},
    {"RtlMoveMemory", sizeof("RtlMoveMemory") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_MOVE_MEMORY, shim_rtl_copy_memory},
    {"RtlFillMemory", sizeof("RtlFillMemory") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_FILL_MEMORY, shim_rtl_fill_memory},
    {"RtlZeroMemory", sizeof("RtlZeroMemory") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_ZERO_MEMORY, shim_rtl_zero_memory},
    {"ExAllocatePool2", sizeof("ExAllocatePool2") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_EX_ALLOCATE_POOL2,
     shim_ex_allocate_pool2},
    {"ExAllocatePoolWithTag", sizeof("ExAllocatePoolWithTag") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_EX_ALLOCATE_POOL_WITH_TAG,
     shim_ex_allocate_pool_with_tag},
    {"ExFreePoolWithTag", sizeof("ExFreePoolWithTag") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_EX_FREE_POOL_WITH_TAG,
     shim_ex_free_pool_with_tag},
    {"ExFreePool", sizeof("ExFreePool") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_EX_FREE_POOL, shim_ex_free_pool},
    {"ExAllocatePool", sizeof("ExAllocatePool") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_EX_ALLOCATE_POOL, shim_ex_allocate_pool},
};

static int shim_storport_get_bus_data(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    kernel_device_info_t device = {0};
    uint8_t config[WINDOWS_STORPORT_PCI_CONFIG_MAX_BYTES] = {0};
    uint64_t buffer_address, length_argument;
    uint32_t bus_data_type, system_bus, slot_number, length, bytes_to_copy;

    if (!guest || !return_value || !context ||
        windows_argument(guest, 4U, &buffer_address) != 0 ||
        windows_argument(guest, 5U, &length_argument) != 0)
        return -1;
    *return_value = 0;
    bus_data_type = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDX];
    system_bus = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_R8];
    slot_number = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_R9];
    length = (uint32_t)length_argument;
    storport_last_diagnostic.bus_data_type = bus_data_type;
    storport_last_diagnostic.bus_number = system_bus;
    storport_last_diagnostic.slot_number = slot_number;
    storport_last_diagnostic.requested_config_bytes = length;
    storport_last_diagnostic.returned_config_bytes = 0U;

    /* A zero length requests an allocated temporary buffer. Its ownership and
     * lifetime are not modeled by this profile, so do not return one. */
    if (bus_data_type != WINDOWS_STORPORT_BUS_DATA_PCI_CONFIGURATION ||
        !length || context->device_cap_handle >= CAP_HANDLE_LIMIT)
        return 0;
    bytes_to_copy = length > sizeof(config)
        ? (uint32_t)sizeof(config) : length;
    if (driver_pci_get_info(context->device_cap_handle, &device) != 0)
        return -1;

    /* The manifest grants one PCI function. Other functions on the bus are
     * reported absent instead of becoming an enumeration side channel. */
    if (system_bus != device.bus) return 0;
    uint32_t assigned_slot = (uint32_t)device.device |
                            ((uint32_t)device.function << 5U);
    if (slot_number != assigned_slot) {
        if (length < sizeof(uint16_t)) return 0;
        if (!buffer_address ||
            !driver_compat_x64_guest_range_accessible(
                guest, buffer_address, sizeof(uint16_t),
                DRIVER_COMPAT_X64_MEMORY_WRITE))
            return -1;
        config[0] = 0xFFU;
        config[1] = 0xFFU;
        if (driver_compat_x64_guest_copy_to(
                guest, buffer_address, config, sizeof(uint16_t)) != 0)
            return -1;
        *return_value = sizeof(uint16_t);
        return 0;
    }

    if (!buffer_address ||
        !driver_compat_x64_guest_range_accessible(
            guest, buffer_address, bytes_to_copy,
            DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;

    for (uint32_t offset = 0; offset < bytes_to_copy; offset += 4U) {
        uint32_t value = 0;
        if (driver_pci_config_read(context->device_cap_handle,
                                   (uint16_t)offset, 32U, &value) != 0)
            return -1;
        for (uint32_t byte = 0; byte < 4U && offset + byte < bytes_to_copy;
             ++byte)
            config[offset + byte] = (uint8_t)(value >> (byte * 8U));
    }
    if (driver_compat_x64_guest_copy_to(
            guest, buffer_address, config, bytes_to_copy) != 0)
        return -1;
    *return_value = bytes_to_copy;
    storport_last_diagnostic.returned_config_bytes = bytes_to_copy;
    return 0;
}

static int shim_storport_get_device_base(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    kernel_device_info_t device = {0};
    uint64_t bytes_argument, io_space_argument;
    uint64_t physical = guest ? guest->gpr[DRIVER_COMPAT_X64_R9] : 0;
    uint32_t bus_type = guest
        ? (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDX] : UINT32_MAX;
    uint32_t system_bus = guest
        ? (uint32_t)guest->gpr[DRIVER_COMPAT_X64_R8] : UINT32_MAX;

    if (!guest || !return_value || !context ||
        windows_argument(guest, 4U, &bytes_argument) != 0 ||
        windows_argument(guest, 5U, &io_space_argument) != 0 ||
        context->device_cap_handle >= CAP_HANDLE_LIMIT ||
        driver_pci_get_info(context->device_cap_handle, &device) != 0)
        return -1;
    *return_value = 0;
    storport_last_diagnostic.device_base_physical = physical;
    storport_last_diagnostic.device_base_size = (uint32_t)bytes_argument;
    storport_last_diagnostic.device_base_guest_pointer = 0U;

    /* INTERFACE_TYPE.PCIBus is 5. The manifest acts as the PnP-assigned
     * resource list; only its memory BAR slice may be mapped. */
    if (bus_type != WINDOWS_INTERFACE_TYPE_PCI ||
        system_bus != device.bus || (uint8_t)io_space_argument != 0U ||
        !((uint32_t)bytes_argument))
        return 0;
    int result = windows_mmio_map_range(
        guest, context, physical, (uint32_t)bytes_argument, return_value);
    if (result == 0)
        storport_last_diagnostic.device_base_guest_pointer = *return_value;
    return result;
}

static int shim_storport_free_device_base(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t mapped_address = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RDX] : 0;
    if (!guest || !return_value || !context) return -1;
    *return_value = 0;
    /* StorPortFreeDeviceBase identifies an owned mapping by its returned
     * pointer; it does not receive the original byte count. */
    return windows_mmio_unmap_range(guest, context, mapped_address, 0, 0,
                                    return_value);
}

static int windows_storport_stall_microseconds(uint32_t microseconds) {
    /* AHCI link startup legitimately polls with millisecond delays. Keep
     * each privileged interrupt-masked slice short while allowing at most
     * one 10 ms Storport stall per hostcall. */
    if (microseconds > 10000U)
        return -1;
    while (microseconds) {
        uint32_t slice = microseconds > KERNEL_CLOCK_STALL_MAX_US
            ? KERNEL_CLOCK_STALL_MAX_US : microseconds;
        if ((int64_t)syscall1(SYS_CLOCK_STALL_US, slice) != 0) return -1;
        microseconds -= slice;
    }
    return 0;
}

static int shim_storport_stall_execution(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)operation_context;
    if (!guest || !return_value ||
        guest->gpr[DRIVER_COMPAT_X64_RCX] > UINT32_MAX) return -1;
    if (windows_storport_stall_microseconds(
            (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RCX]) != 0) return -1;
    *return_value = 0;
    return 0;
}

static int shim_query_system_time(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)operation_context;
    const int64_t unix_to_windows_epoch_seconds = 11644473600LL;
    uint64_t guest_time_address;
    uint64_t seconds_since_1601;
    uint64_t file_time_value;
    kernel_timespec64_t realtime;
    int64_t file_time;

    if (!guest || !return_value) return -1;
    guest_time_address = guest->gpr[DRIVER_COMPAT_X64_RCX];
    if (!guest_time_address ||
        !driver_compat_x64_guest_range_accessible(
            guest, guest_time_address, sizeof(file_time),
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        (int64_t)syscall2(SYS_CLOCK_GET_REALTIME,
                          (uint64_t)(uintptr_t)&realtime, 0) != 0 ||
        realtime.tv_sec < 0 || realtime.tv_nsec < 0 ||
        realtime.tv_nsec >= 1000000000LL ||
        realtime.tv_sec > INT64_MAX - unix_to_windows_epoch_seconds)
        return -1;

    seconds_since_1601 = (uint64_t)(realtime.tv_sec +
                                    unix_to_windows_epoch_seconds);
    if (seconds_since_1601 > (uint64_t)INT64_MAX / 10000000ULL)
        return -1;
    file_time_value = seconds_since_1601 * 10000000ULL +
                      (uint64_t)realtime.tv_nsec / 100ULL;
    if (file_time_value > (uint64_t)INT64_MAX) return -1;
    file_time = (int64_t)file_time_value;
    if (driver_compat_x64_guest_copy_to(
            guest, guest_time_address, &file_time, sizeof(file_time)) != 0)
        return -1;
    *return_value = 0;
    return 0;
}

static int shim_ke_query_tick_count(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)operation_context;
    uint64_t guest_count_address;
    uint64_t tick_count;

    if (!guest || !return_value) return -1;
    guest_count_address = guest->gpr[DRIVER_COMPAT_X64_RCX];
    if (!guest_count_address ||
        !driver_compat_x64_guest_range_accessible(
            guest, guest_count_address, sizeof(tick_count),
            DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;
    tick_count = syscall0(SYS_CLOCK_TICKS);
    if (tick_count == UINT64_MAX ||
        driver_compat_x64_guest_copy_to(
            guest, guest_count_address, &tick_count,
            sizeof(tick_count)) != 0)
        return -1;
    *return_value = 0;
    return 0;
}

static int shim_ke_query_time_increment(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)operation_context;
    if (!guest || !return_value) return -1;
    *return_value = KERNEL_CLOCK_TICK_INCREMENT_100NS;
    return 0;
}

static int shim_ke_query_interrupt_time(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)operation_context;
    if (!guest || !return_value) return -1;
    uint64_t tick_count = syscall0(SYS_CLOCK_TICKS);
    if (tick_count == UINT64_MAX ||
        tick_count > UINT64_MAX / KERNEL_CLOCK_TICK_INCREMENT_100NS)
        return -1;
    *return_value = tick_count * KERNEL_CLOCK_TICK_INCREMENT_100NS;
    return 0;
}

/* The compatibility guest has one serialized virtual CPU and no host wait
 * queue. Keep event state in the guest's own KEVENT bytes, but validate the
 * dispatcher-header shape on every operation. A signaled wait and a zero-time
 * poll are modeled; a wait that would block is explicitly unsupported instead
 * of returning success or deadlocking the only runner thread. */
static int windows_guest_event_read(
    const driver_compat_x64_instance_t *guest, uint64_t event_address,
    uint8_t bytes[WINDOWS_KEVENT_SIZE]) {
    uint64_t list_head;
    uint64_t flink;
    uint64_t blink;
    if (!guest || !event_address || (event_address & 3U) ||
        event_address > UINT32_MAX - WINDOWS_KEVENT_SIZE ||
        !driver_compat_x64_guest_range_accessible(
            guest, event_address, WINDOWS_KEVENT_SIZE,
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(
            guest, event_address, bytes, WINDOWS_KEVENT_SIZE) != 0)
        return -1;
    list_head = event_address + 8U;
    flink = read_u64(bytes + 8U);
    blink = read_u64(bytes + 16U);
    if ((bytes[0] != WINDOWS_KEVENT_NOTIFICATION &&
         bytes[0] != WINDOWS_KEVENT_SYNCHRONIZATION) ||
        bytes[1] != 0U || bytes[2] != WINDOWS_KEVENT_HEADER_SIZE_UNITS ||
        bytes[3] != 0U || read_u32(bytes + 4U) > 1U ||
        flink != list_head || blink != list_head)
        return -1;
    return 0;
}

static int shim_ke_initialize_event(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    uint64_t event_address = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0;
    uint32_t event_type = guest
        ? (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDX] : UINT32_MAX;
    uint8_t initial_state = guest
        ? (uint8_t)guest->gpr[DRIVER_COMPAT_X64_R8] : UINT8_MAX;
    uint8_t bytes[WINDOWS_KEVENT_SIZE] = {0};
    if (!windows_call_driver_context(operation_context) || !return_value ||
        (event_type != WINDOWS_KEVENT_NOTIFICATION &&
         event_type != WINDOWS_KEVENT_SYNCHRONIZATION) ||
        initial_state > 1U || !event_address || (event_address & 3U) ||
        event_address > UINT32_MAX - WINDOWS_KEVENT_SIZE ||
        !driver_compat_x64_guest_range_accessible(
            guest, event_address, WINDOWS_KEVENT_SIZE,
            DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;

    bytes[0] = (uint8_t)event_type;
    bytes[2] = WINDOWS_KEVENT_HEADER_SIZE_UNITS;
    write_u32(bytes + 4U, initial_state);
    write_u64(bytes + 8U, event_address + 8U);
    write_u64(bytes + 16U, event_address + 8U);
    if (driver_compat_x64_guest_copy_to(
            guest, event_address, bytes, sizeof(bytes)) != 0)
        return -1;
    *return_value = 0U;
    return 0;
}

/* Pinned wmiacpi AddDevice initializes an x64 KMUTEX with Level=0. The
 * KMUTANT-compatible layout is DISPATCHER_HEADER (0x18), MutantListEntry
 * (+0x18), OwnerThread (+0x28), MutantFlags (+0x30), ApcDisable (+0x31),
 * padded to 0x38. This initializer creates an unowned, signaled mutex and
 * self-links both list heads; waiting/ownership remains separately gated. */
static int shim_ke_initialize_mutex(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t address = guest ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0U;
    uint64_t level = guest ? guest->gpr[DRIVER_COMPAT_X64_RDX] : UINT64_MAX;
    uint8_t bytes[WINDOWS_KMUTEX_SIZE] = {0};
    if (!context || !guest ||
        !return_value || level != 0U || !address || (address & 7U) ||
        context->ke_mutex_recursion_depth ||
        (context->ke_mutex_address && context->ke_mutex_address != address) ||
        address > UINT32_MAX - WINDOWS_KMUTEX_SIZE ||
        !driver_compat_x64_guest_range_accessible(
            guest, address, WINDOWS_KMUTEX_SIZE,
            DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;
    bytes[0] = WINDOWS_KMUTEX_TYPE;
    write_u16(bytes + 2U, WINDOWS_KMUTEX_HEADER_SIZE_UNITS);
    write_u32(bytes + 4U, 1U); /* Unowned mutex is signaled. */
    write_u64(bytes + 8U, address + 8U); /* Header.WaitListHead */
    write_u64(bytes + 16U, address + 8U);
    write_u64(bytes + 24U, address + 0x18U); /* MutantListEntry */
    write_u64(bytes + 32U, address + 0x18U);
    bytes[0x31U] = 1U; /* KMUTEX ApcDisable initial value. */
    if (driver_compat_x64_guest_copy_to(
            guest, address, bytes, sizeof(bytes)) != 0)
        return -1;
    context->ke_mutex_address = address;
    context->ke_mutex_owner_token = 0U;
    context->ke_mutex_recursion_depth = 0U;
    *return_value = 0U;
    return 0;
}

static int windows_guest_mutex_read(
    const driver_compat_x64_instance_t *guest,
    const driver_compat_windows_driver_context_t *context,
    uint64_t address, uint8_t bytes[WINDOWS_KMUTEX_SIZE]) {
    uint64_t wait_head, mutant_head;
    int32_t expected_state;
    if (!guest || !context || !bytes ||
        address != context->ke_mutex_address || !address || (address & 7U) ||
        address > UINT32_MAX - WINDOWS_KMUTEX_SIZE ||
        !driver_compat_x64_guest_range_accessible(
            guest, address, WINDOWS_KMUTEX_SIZE,
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(
            guest, address, bytes, WINDOWS_KMUTEX_SIZE) != 0)
        return -1;
    wait_head = address + 8U;
    mutant_head = address + 0x18U;
    expected_state = 1 - (int32_t)context->ke_mutex_recursion_depth;
    if (bytes[0] != WINDOWS_KMUTEX_TYPE || bytes[1] != 0U ||
        read_u16(bytes + 2U) != WINDOWS_KMUTEX_HEADER_SIZE_UNITS ||
        (int32_t)read_u32(bytes + 4U) != expected_state ||
        read_u64(bytes + 8U) != wait_head ||
        read_u64(bytes + 16U) != wait_head ||
        read_u64(bytes + 24U) != mutant_head ||
        read_u64(bytes + 32U) != mutant_head ||
        read_u64(bytes + 40U) != context->ke_mutex_owner_token ||
        bytes[0x30U] != 0U || bytes[0x31U] != 1U)
        return -1;
    return 0;
}

static int shim_ke_release_mutex(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t address = guest ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0U;
    uint64_t wait = guest ? guest->gpr[DRIVER_COMPAT_X64_RDX] : UINT64_MAX;
    uint8_t bytes[WINDOWS_KMUTEX_SIZE];
    uint32_t old_depth;
    int32_t old_state;
    uint64_t owner_token;

    if (!context || !guest || !return_value || wait != 0U ||
        !context->ke_mutex_recursion_depth ||
        !context->ke_mutex_owner_token ||
        windows_guest_mutex_read(guest, context, address, bytes) != 0 ||
        !driver_compat_x64_guest_range_accessible(
            guest, address, WINDOWS_KMUTEX_SIZE,
            DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;

    old_depth = context->ke_mutex_recursion_depth;
    old_state = 1 - (int32_t)old_depth;
    owner_token = context->ke_mutex_owner_token;
    write_u32(bytes + 4U, (uint32_t)(old_state + 1));
    if (old_depth == 1U) write_u64(bytes + 40U, 0U);
    if (driver_compat_x64_guest_copy_to(
            guest, address, bytes, sizeof(bytes)) != 0)
        return -1;

    if (old_depth == 1U) {
        if (driver_compat_x64_guest_heap_free_tagged(
                guest, owner_token, WINDOWS_KMUTEX_THREAD_TOKEN_TAG) != 0) {
            write_u32(bytes + 4U, (uint32_t)old_state);
            write_u64(bytes + 40U, owner_token);
            (void)driver_compat_x64_guest_copy_to(
                guest, address, bytes, sizeof(bytes));
            return -1;
        }
        context->ke_mutex_owner_token = 0U;
    }
    context->ke_mutex_recursion_depth--;
    *return_value = (uint64_t)(int64_t)old_state;
    return 0;
}

static int shim_ke_set_event(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t event_address = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0;
    uint8_t wait_argument = guest
        ? (uint8_t)guest->gpr[DRIVER_COMPAT_X64_R8] : UINT8_MAX;
    uint8_t bytes[WINDOWS_KEVENT_SIZE];
    uint32_t old_state;
    if (!context || !return_value || wait_argument > 1U ||
        context->current_irql > DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL ||
        windows_guest_event_read(guest, event_address, bytes) != 0)
        return -1;
    old_state = read_u32(bytes + 4U);
    write_u32(bytes + 4U, 1U);
    if (driver_compat_x64_guest_copy_to(
            guest, event_address, bytes, sizeof(bytes)) != 0)
        return -1;
    *return_value = old_state;
    return 0;
}

static int shim_ke_clear_event(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t event_address = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0;
    uint8_t bytes[WINDOWS_KEVENT_SIZE];
    uint32_t old_state;
    if (!context || !return_value ||
        context->current_irql > DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL ||
        windows_guest_event_read(guest, event_address, bytes) != 0)
        return -1;
    old_state = read_u32(bytes + 4U);
    write_u32(bytes + 4U, 0U);
    if (driver_compat_x64_guest_copy_to(
            guest, event_address, bytes, sizeof(bytes)) != 0)
        return -1;
    *return_value = old_state;
    return 0;
}

static int shim_ke_wait_for_single_object(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t event_address = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0;
    uint32_t wait_reason = guest
        ? (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDX] : UINT32_MAX;
    int8_t wait_mode = guest
        ? (int8_t)guest->gpr[DRIVER_COMPAT_X64_R8] : INT8_MIN;
    uint8_t alertable = guest
        ? (uint8_t)guest->gpr[DRIVER_COMPAT_X64_R9] : UINT8_MAX;
    uint64_t timeout_address = 0;
    uint64_t timeout_value = 0;
    uint8_t bytes[WINDOWS_KEVENT_SIZE];
    if (!context || !return_value ||
        context->current_irql > 1U ||
        wait_reason != WINDOWS_WAIT_REASON_EXECUTIVE ||
        wait_mode != WINDOWS_KERNEL_MODE || alertable != 0U ||
        windows_argument(guest, 4U, &timeout_address) != 0)
        return -1;

    if (event_address == context->ke_mutex_address && event_address) {
        uint8_t mutex[WINDOWS_KMUTEX_SIZE];
        uint64_t owner_token = context->ke_mutex_owner_token;
        uint64_t zero_token = 0U;
        uint32_t next_depth;
        int allocation_result = 0;

        if (windows_guest_mutex_read(guest, context, event_address,
                                     mutex) != 0 ||
            context->ke_mutex_recursion_depth >= INT32_MAX)
            return -1;
        if (timeout_address &&
            read_guest_u64(guest, timeout_address, &timeout_value) != 0)
            return -1;

        /* The runner serializes this profile's callbacks through one guest
         * execution context. An uncontended acquire or recursive acquire is
         * representable; an actual competing-thread wait queue is not. */
        if (!context->ke_mutex_recursion_depth) {
            allocation_result = driver_compat_x64_guest_heap_alloc_tagged(
                guest, sizeof(zero_token), WINDOWS_KMUTEX_THREAD_TOKEN_TAG,
                &owner_token);
            if (allocation_result < 0) return -1;
            if (allocation_result > 0) {
                *return_value = WINDOWS_STATUS_INSUFFICIENT_RESOURCES;
                return 0;
            }
            if (driver_compat_x64_guest_copy_to(
                    guest, owner_token, &zero_token,
                    sizeof(zero_token)) != 0) {
                (void)driver_compat_x64_guest_heap_free_tagged(
                    guest, owner_token, WINDOWS_KMUTEX_THREAD_TOKEN_TAG);
                return -1;
            }
        }

        next_depth = context->ke_mutex_recursion_depth + 1U;
        write_u32(mutex + 4U, (uint32_t)(1 - (int32_t)next_depth));
        write_u64(mutex + 40U, owner_token);
        if (driver_compat_x64_guest_copy_to(
                guest, event_address, mutex, sizeof(mutex)) != 0) {
            if (!context->ke_mutex_recursion_depth)
                (void)driver_compat_x64_guest_heap_free_tagged(
                    guest, owner_token, WINDOWS_KMUTEX_THREAD_TOKEN_TAG);
            return -1;
        }
        context->ke_mutex_owner_token = owner_token;
        context->ke_mutex_recursion_depth = next_depth;
        *return_value = WINDOWS_STATUS_SUCCESS;
        return 0;
    }

    if (windows_guest_event_read(guest, event_address, bytes) != 0)
        return -1;

    if (read_u32(bytes + 4U) != 0U) {
        if (bytes[0] == WINDOWS_KEVENT_SYNCHRONIZATION) {
            write_u32(bytes + 4U, 0U);
            if (driver_compat_x64_guest_copy_to(
                    guest, event_address, bytes, sizeof(bytes)) != 0)
                return -1;
        }
        *return_value = WINDOWS_STATUS_SUCCESS;
        return 0;
    }

    if (timeout_address) {
        if (read_guest_u64(guest, timeout_address, &timeout_value) != 0)
            return -1;
        if (timeout_value == 0U) {
            *return_value = WINDOWS_STATUS_TIMEOUT;
            return 0;
        }
    }
    /* A nonzero relative/absolute timeout and an infinite wait both require a
     * scheduler-backed wait queue. Do not claim they completed. */
    *return_value = WINDOWS_STATUS_NOT_SUPPORTED;
    return 0;
}

/* Windows 10.0.26100 x64 retail IO_REMOVE_LOCK layout used by the pinned
 * wmiacpi.sys profile: Removed/Reserved at 0..3, LONG IoCount at +4, and a
 * 0x18-byte notification KEVENT at +8 (total 0x20 bytes). The interpreter
 * serializes this guest, so these validated read/modify/write operations are
 * indivisible with respect to guest execution. */
static int windows_remove_lock_read(
    const driver_compat_x64_instance_t *guest, uint64_t address,
    uint8_t bytes[WINDOWS_IO_REMOVE_LOCK_SIZE]) {
    uint8_t event[WINDOWS_KEVENT_SIZE];
    int32_t count;
    if (!guest || !bytes || !address || (address & 3U) ||
        address > UINT32_MAX - WINDOWS_IO_REMOVE_LOCK_SIZE)
        return -1;
    if (!driver_compat_x64_guest_range_accessible(
            guest, address, WINDOWS_IO_REMOVE_LOCK_SIZE,
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(
            guest, address, bytes, WINDOWS_IO_REMOVE_LOCK_SIZE) != 0)
        return -1;
    if (bytes[0] > 1U || bytes[1] || bytes[2] || bytes[3])
        return -1;
    count = (int32_t)read_u32(bytes + WINDOWS_IO_REMOVE_LOCK_IO_COUNT_OFFSET);
    if (count < 0) return -1;
    if (windows_guest_event_read(
            guest, address + WINDOWS_IO_REMOVE_LOCK_EVENT_OFFSET, event) != 0) {
        return -1;
    }
    if (event[0] != WINDOWS_KEVENT_NOTIFICATION)
        return -1;
    if ((!bytes[0] && (count < 1 || read_u32(event + 4U) != 0U)) ||
        (bytes[0] && ((count == 0) != (read_u32(event + 4U) == 1U))))
        return -1;
    return 0;
}

static int windows_remove_lock_write(
    const driver_compat_x64_instance_t *guest, uint64_t address,
    const uint8_t bytes[WINDOWS_IO_REMOVE_LOCK_SIZE]) {
    if (!guest || !bytes ||
        !driver_compat_x64_guest_range_accessible(
            guest, address, WINDOWS_IO_REMOVE_LOCK_SIZE,
            DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;
    return driver_compat_x64_guest_copy_to(
        guest, address, bytes, WINDOWS_IO_REMOVE_LOCK_SIZE);
}

static int shim_io_initialize_remove_lock_ex(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t address = guest ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0U;
    uint64_t max_locked_minutes = guest
        ? guest->gpr[DRIVER_COMPAT_X64_R8] : UINT64_MAX;
    uint64_t high_watermark = guest
        ? guest->gpr[DRIVER_COMPAT_X64_R9] : UINT64_MAX;
    uint64_t size = 0U;
    uint8_t bytes[WINDOWS_IO_REMOVE_LOCK_SIZE] = {0};
    if (!context || !guest || !return_value || context->current_irql > 2U ||
        windows_argument(guest, 4U, &size) != 0 ||
        size != WINDOWS_IO_REMOVE_LOCK_SIZE || max_locked_minutes != 0U ||
        high_watermark != 0U || !address || (address & 3U) ||
        address > UINT32_MAX - WINDOWS_IO_REMOVE_LOCK_SIZE ||
        !driver_compat_x64_guest_range_accessible(
            guest, address, WINDOWS_IO_REMOVE_LOCK_SIZE,
            DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;
    write_u32(bytes + WINDOWS_IO_REMOVE_LOCK_IO_COUNT_OFFSET, 1U);
    bytes[WINDOWS_IO_REMOVE_LOCK_EVENT_OFFSET] =
        WINDOWS_KEVENT_NOTIFICATION;
    bytes[WINDOWS_IO_REMOVE_LOCK_EVENT_OFFSET + 2U] =
        WINDOWS_KEVENT_HEADER_SIZE_UNITS;
    write_u64(bytes + WINDOWS_IO_REMOVE_LOCK_EVENT_OFFSET + 8U,
              address + WINDOWS_IO_REMOVE_LOCK_EVENT_OFFSET + 8U);
    write_u64(bytes + WINDOWS_IO_REMOVE_LOCK_EVENT_OFFSET + 16U,
              address + WINDOWS_IO_REMOVE_LOCK_EVENT_OFFSET + 8U);
    if (windows_remove_lock_write(guest, address, bytes) != 0) return -1;
    *return_value = 0U;
    return 0;
}

static int shim_io_acquire_remove_lock_ex(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t address = guest ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0U;
    uint64_t size = 0U;
    uint8_t bytes[WINDOWS_IO_REMOVE_LOCK_SIZE];
    uint32_t count;
    if (!context || !guest || !return_value)
        return -1;
    if (context->current_irql > 2U)
        return -1;
    if (windows_argument(guest, 4U, &size) != 0)
        return -1;
    if (size != WINDOWS_IO_REMOVE_LOCK_SIZE)
        return -1;
    if (windows_remove_lock_read(guest, address, bytes) != 0)
        return -1;
    if (bytes[0]) {
        *return_value = WINDOWS_STATUS_DELETE_PENDING;
        return 0;
    }
    count = read_u32(bytes + WINDOWS_IO_REMOVE_LOCK_IO_COUNT_OFFSET);
    if (count == INT32_MAX) return -1;
    write_u32(bytes + WINDOWS_IO_REMOVE_LOCK_IO_COUNT_OFFSET, count + 1U);
    if (windows_remove_lock_write(guest, address, bytes) != 0) return -1;
    *return_value = WINDOWS_STATUS_SUCCESS;
    return 0;
}

static int shim_io_release_remove_lock_ex(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t address = guest ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0U;
    uint64_t size = guest ? guest->gpr[DRIVER_COMPAT_X64_R8] : 0U;
    uint8_t bytes[WINDOWS_IO_REMOVE_LOCK_SIZE];
    uint32_t count;
    if (!context || !guest || !return_value || context->current_irql > 2U ||
        size != WINDOWS_IO_REMOVE_LOCK_SIZE ||
        windows_remove_lock_read(guest, address, bytes) != 0)
        return -1;
    count = read_u32(bytes + WINDOWS_IO_REMOVE_LOCK_IO_COUNT_OFFSET);
    if ((!bytes[0] && count <= 1U) || (bytes[0] && count == 0U))
        return -1;
    --count;
    write_u32(bytes + WINDOWS_IO_REMOVE_LOCK_IO_COUNT_OFFSET, count);
    if (bytes[0] && count == 0U)
        write_u32(bytes + WINDOWS_IO_REMOVE_LOCK_EVENT_OFFSET + 4U, 1U);
    if (windows_remove_lock_write(guest, address, bytes) != 0) return -1;
    *return_value = 0U;
    return 0;
}

static int shim_io_release_remove_lock_and_wait_ex(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t address = guest ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0U;
    uint64_t size = guest ? guest->gpr[DRIVER_COMPAT_X64_R8] : 0U;
    uint8_t bytes[WINDOWS_IO_REMOVE_LOCK_SIZE];
    uint32_t count;
    if (!context || !guest || !return_value || context->current_irql > 1U ||
        size != WINDOWS_IO_REMOVE_LOCK_SIZE ||
        windows_remove_lock_read(guest, address, bytes) != 0 || bytes[0])
        return -1;
    count = read_u32(bytes + WINDOWS_IO_REMOVE_LOCK_IO_COUNT_OFFSET);
    if (count < 2U) return -1;
    /* The synchronous quiescent case is exact. Waiting for additional owners
     * needs scheduler wait queues absent from this runner; fail without
     * mutating guest state rather than pretending removal completed. */
    if (count != 2U) return -1;
    bytes[0] = 1U;
    write_u32(bytes + WINDOWS_IO_REMOVE_LOCK_IO_COUNT_OFFSET, 0U);
    write_u32(bytes + WINDOWS_IO_REMOVE_LOCK_EVENT_OFFSET + 4U, 1U);
    if (windows_remove_lock_write(guest, address, bytes) != 0) return -1;
    *return_value = 0U;
    return 0;
}

static int shim_storport_allocate_registry_buffer(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t length_address, requested_size, buffer_address = 0;
    uint32_t result_size;
    int allocation_result;

    if (!guest || !return_value || !context) {
        hostcall_last_diagnostic.detail =
            WINDOWS_HOSTCALL_DETAIL_MISSING_CONTEXT;
        return -1;
    }
    *return_value = 0;
    length_address = guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (!context->storport_find_adapter_active ||
        guest->gpr[DRIVER_COMPAT_X64_RCX] !=
            context->storport_find_adapter_device_extension) {
        hostcall_last_diagnostic.detail =
            WINDOWS_HOSTCALL_DETAIL_ADAPTER_STATE;
        return -1;
    }
    if (context->current_irql || context->spinlock_depth ||
        context->irql_depth) {
        hostcall_last_diagnostic.detail =
            WINDOWS_HOSTCALL_DETAIL_LEVEL_OR_LOCK;
        return -1;
    }
    if (!length_address || !driver_compat_x64_guest_range_accessible(
            guest, length_address, sizeof(result_size),
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_range_accessible(
            guest, length_address, sizeof(result_size),
            DRIVER_COMPAT_X64_MEMORY_WRITE)) {
        hostcall_last_diagnostic.detail =
            WINDOWS_HOSTCALL_DETAIL_LENGTH_POINTER;
        return -1;
    }
    if (driver_compat_x64_guest_copy_from(
            guest, length_address, &result_size, sizeof(result_size)) != 0) {
        hostcall_last_diagnostic.detail =
            WINDOWS_HOSTCALL_DETAIL_LENGTH_READ;
        return -1;
    }
    requested_size = result_size;
    if (!requested_size ||
        requested_size > WINDOWS_STORPORT_REGISTRY_BUFFER_MAX ||
        context->storport_registry_buffer)
        return 0;

    allocation_result = driver_compat_x64_guest_heap_alloc(
        guest, requested_size, &buffer_address);
    if (allocation_result < 0) {
        hostcall_last_diagnostic.detail =
            WINDOWS_HOSTCALL_DETAIL_ALLOCATE;
        return -1;
    }
    if (allocation_result > 0) return 0;
    if (driver_compat_x64_guest_copy_to(
            guest, length_address, &result_size, sizeof(result_size)) != 0) {
        if (driver_compat_x64_guest_heap_free(guest, buffer_address) != 0)
        {
            hostcall_last_diagnostic.detail =
                WINDOWS_HOSTCALL_DETAIL_FREE_ON_WRITE_FAILURE;
            return -1;
        }
        hostcall_last_diagnostic.detail =
            WINDOWS_HOSTCALL_DETAIL_LENGTH_WRITE;
        return -1;
    }

    context->storport_registry_buffer = buffer_address;
    context->storport_registry_buffer_size = result_size;
    *return_value = buffer_address;
    return 0;
}

static int shim_storport_free_registry_buffer(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t buffer_address;
    if (!guest || !return_value || !context) return -1;
    *return_value = 0;
    buffer_address = guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (!context->storport_find_adapter_active ||
        guest->gpr[DRIVER_COMPAT_X64_RCX] !=
            context->storport_find_adapter_device_extension ||
        context->current_irql || context->spinlock_depth ||
        context->irql_depth || !context->storport_registry_buffer ||
        buffer_address != context->storport_registry_buffer)
        return -1;
    if (driver_compat_x64_guest_heap_free(guest, buffer_address) != 0)
        return -1;
    context->storport_registry_buffer = 0;
    context->storport_registry_buffer_size = 0;
    return 0;
}

static int shim_storport_registry_read(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t value_name, buffer_address, length_address;
    uint64_t global_argument = guest
        ? guest->gpr[DRIVER_COMPAT_X64_R8] : UINT64_MAX;
    uint64_t type_argument = guest
        ? guest->gpr[DRIVER_COMPAT_X64_R9] : UINT64_MAX;
    uint32_t zero_length = 0U;
    uint8_t character;
    int terminated = 0;

    if (!guest || !return_value || !context ||
        windows_argument(guest, 4U, &buffer_address) != 0 ||
        windows_argument(guest, 5U, &length_address) != 0)
        return -1;
    *return_value = 0U;
    value_name = guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (!context->storport_find_adapter_active ||
        guest->gpr[DRIVER_COMPAT_X64_RCX] !=
            context->storport_find_adapter_device_extension ||
        context->current_irql || context->spinlock_depth ||
        context->irql_depth || global_argument > UINT32_MAX ||
        type_argument > 11U || !value_name ||
        !context->storport_registry_buffer ||
        context->storport_registry_buffer_size == 0U ||
        buffer_address != context->storport_registry_buffer ||
        !length_address ||
        !driver_compat_x64_guest_range_accessible(
            guest, length_address, sizeof(zero_length),
            DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;

    for (uint32_t i = 0; i < WINDOWS_STORPORT_REGISTRY_VALUE_NAME_MAX; ++i) {
        if (value_name > UINT32_MAX - i ||
            !driver_compat_x64_guest_range_accessible(
                guest, value_name + i, sizeof(character),
                DRIVER_COMPAT_X64_MEMORY_READ) ||
            driver_compat_x64_guest_copy_from(
                guest, value_name + i, &character, sizeof(character)) != 0)
            return -1;
        if (!character) {
            if (!i) return -1;
            terminated = 1;
            break;
        }
    }
    if (!terminated ||
        driver_compat_x64_guest_copy_to(
            guest, length_address, &zero_length, sizeof(zero_length)) != 0)
        return -1;

    /* This profile exposes a closed-world empty registry. No host registry
     * lookup or package-supplied value database is wired into the runner yet. */
    return 0;
}

static int windows_storport_adapter_matches(
    const driver_compat_windows_driver_context_t *context, uint64_t extension) {
    return context && extension &&
        ((context->storport_find_adapter_active &&
          extension == context->storport_find_adapter_device_extension) ||
         (!context->storport_find_adapter_active &&
          extension == context->storport_adapter_extension));
}

static int windows_storport_dpc_storage_valid(
    const driver_compat_x64_instance_t *guest, uint64_t address) {
    return windows_dpc_object_valid(guest, address) &&
        address <= UINT32_MAX - WINDOWS_STORPORT_DPC_SIZE &&
        driver_compat_x64_guest_range_accessible(
            guest, address, WINDOWS_STORPORT_DPC_SIZE,
            DRIVER_COMPAT_X64_MEMORY_READ) &&
        driver_compat_x64_guest_range_accessible(
            guest, address, WINDOWS_STORPORT_DPC_SIZE,
            DRIVER_COMPAT_X64_MEMORY_WRITE);
}

static int windows_storport_acquire_spinlock(
    const driver_compat_x64_instance_t *guest,
    driver_compat_windows_driver_context_t *context, uint64_t *return_value,
    uint64_t device_extension, uint64_t lock_kind) {
    uint64_t lock_context = guest->gpr[DRIVER_COMPAT_X64_R9];
    uint64_t lock_handle;
    uint8_t target_irql;
    uint8_t wire[WINDOWS_STORPORT_LOCK_HANDLE_SIZE] = {0};
    hostcall_last_diagnostic.detail = 101U;
    if (!windows_storport_adapter_matches(context, device_extension) ||
        lock_kind < WINDOWS_STORPORT_DPC_LOCK ||
        lock_kind > WINDOWS_STORPORT_INTERRUPT_LOCK ||
        context->current_irql > DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL)
        return -1;
    hostcall_last_diagnostic.detail = 102U;
    if (windows_argument(guest, 4U, &lock_handle) != 0 ||
        !lock_handle || (lock_handle & 7U) ||
        lock_handle > UINT32_MAX - WINDOWS_STORPORT_LOCK_HANDLE_SIZE ||
        !driver_compat_x64_guest_range_accessible(
            guest, lock_handle, WINDOWS_STORPORT_LOCK_HANDLE_SIZE,
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_range_accessible(
            guest, lock_handle, WINDOWS_STORPORT_LOCK_HANDLE_SIZE,
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        context->spinlock_depth >= DRIVER_COMPAT_WINDOWS_SPINLOCK_DEPTH_MAX ||
        windows_spinlock_is_held(context, lock_handle))
        return -1;
    hostcall_last_diagnostic.detail = 103U;
    if (lock_kind == WINDOWS_STORPORT_DPC_LOCK) {
        driver_compat_windows_dpc_entry_t *dpc =
            windows_dpc_find(context, lock_context);
        /* A miniport may use a zeroed STOR_DPC as a lock identity before
         * registering a callback for it. This does not make it queueable. */
        if (!windows_storport_dpc_storage_valid(guest, lock_context) ||
            (dpc && (!dpc->initialized || dpc->kind != 1U ||
                     dpc->deferred_context != device_extension))) return -1;
    } else if (lock_context) {
        return -1;
    }
    hostcall_last_diagnostic.detail = 104U;
    for (uint32_t i = 0U; i < context->spinlock_depth; ++i) {
        const driver_compat_windows_spinlock_frame_t *held =
            &context->spinlock_stack[i];
        if (held->acquire_kind == WINDOWS_SPINLOCK_ACQUIRE_STORPORT &&
            ((held->storport_lock_kind == lock_kind &&
              held->storport_lock_context == lock_context) ||
             (held->storport_lock_kind == WINDOWS_STORPORT_INTERRUPT_LOCK &&
              lock_kind != WINDOWS_STORPORT_INTERRUPT_LOCK))) return -1;
    }
    target_irql = lock_kind == WINDOWS_STORPORT_INTERRUPT_LOCK
        ? 5U : DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL;
    if (lock_kind == WINDOWS_STORPORT_INTERRUPT_LOCK &&
        context->current_irql > DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL) return -1;
    write_u32(wire, (uint32_t)lock_kind);
    wire[WINDOWS_STORPORT_LOCK_HANDLE_OLD_IRQL_OFFSET] = context->current_irql;
    if (driver_compat_x64_guest_copy_to(
            guest, lock_handle, wire, sizeof(wire)) != 0) return -1;
    driver_compat_windows_spinlock_frame_t *frame =
        &context->spinlock_stack[context->spinlock_depth++];
    *frame = (driver_compat_windows_spinlock_frame_t){
        .guest_lock_address = lock_handle,
        .old_irql = context->current_irql,
        .acquire_kind = WINDOWS_SPINLOCK_ACQUIRE_STORPORT,
        .storport_lock_kind = (uint8_t)lock_kind,
        .storport_lock_context = (uint32_t)lock_context,
    };
    context->current_irql = target_irql;
    *return_value = 0U;
    hostcall_last_diagnostic.detail = 0U;
    return windows_driver_context_valid(context) ? 0 : -1;
}

/* One IOMMU-backed arena supplies page-aligned, contiguous bus-address ranges.
 * Keep allocation identities outside guest memory and retain the backing lease
 * until the adapter is stopped. */
static int windows_storport_dma_arena_create(
    const driver_compat_x64_instance_t *guest,
    driver_compat_windows_driver_context_t *context, uint64_t needed) {
    driver_dma_buffer_t buffer = DRIVER_DMA_BUFFER_INITIALIZER;
    uint64_t remaining = context->dma_page_quota - context->dma_active_pages;
    uint64_t pages = 1U;
    if (context->storport_dma_arena.active) return 0;
    if (!needed || needed > remaining || remaining > DRIVER_COMPAT_WINDOWS_DMA_MAX_PAGES)
        return -1;
    while (pages < needed) pages <<= 1U;
    if (pages > remaining) return -1;
    while (pages < 64U && pages <= remaining / 2U) pages <<= 1U;
    uint64_t bytes = pages * DRIVER_DMA_PAGE_SIZE;
    uint64_t host = DRIVER_COMPAT_WINDOWS_STORPORT_DMA_ARENA_HOST;
    uint64_t base = DRIVER_COMPAT_WINDOWS_STORPORT_DMA_ARENA_BASE;
    int result = driver_dma_buffer_create_direction_ex(
        context->dma_broker_cap_handle, context->device_cap_handle, host,
        pages, pages, 0U, pages, MEMOBJ_MAP_WRITE, DRIVER_DMA_BIDIRECTIONAL,
        (uint8_t)context->dma_address_bits, &buffer);
    if (result == 0) {
        volatile uint8_t *memory = (volatile uint8_t *)(uintptr_t)host;
        for (uint64_t i = 0U; i < bytes; ++i) memory[i] = 0U;
        result = driver_compat_x64_dma_region_install(
            (driver_compat_x64_instance_t *)(uintptr_t)guest, base, buffer.iova,
            bytes, memory, DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE);
    }
    if (result != 0) {
        if (buffer.object_cap != UINT64_MAX &&
            driver_dma_buffer_destroy(context->device_cap_handle, &buffer) != 0) {
            /* Preserve the partial lease for supervisor cleanup. */
            context->storport_dma_arena = (driver_compat_windows_dma_allocation_t){
                .guest_base = base, .host_base = host, .iova = buffer.iova,
                .requested_size = bytes, .pages = buffer.pages,
                .object_cap = buffer.object_cap, .active = 1U,
                .cpu_mapped = buffer.cpu_mapped, .dma_mapped = buffer.dma_mapped
            };
            context->dma_active_pages += (uint32_t)buffer.pages;
            return -2;
        }
        return -1;
    }
    context->storport_dma_arena = (driver_compat_windows_dma_allocation_t){
        .guest_base = base, .host_base = host, .iova = buffer.iova,
        .requested_size = bytes, .pages = pages, .object_cap = buffer.object_cap,
        .active = 1U, .cpu_mapped = 1U, .dma_mapped = 1U, .region_installed = 1U
    };
    context->dma_active_pages += (uint32_t)pages;
    return 0;
}

int driver_compat_windows_shim_cleanup_storport_dma(
    driver_compat_windows_driver_context_t *context,
    driver_compat_x64_instance_t *guest) {
    if (!context || !guest) return -1;
    driver_compat_windows_dma_allocation_t *a = &context->storport_dma_arena;
    if (!a->active) return 0;
    if (a->object_cap >= CAP_HANDLE_LIMIT || !a->pages ||
        a->pages > context->dma_active_pages) return -1;
    if (a->region_installed &&
        (guest->state == DRIVER_COMPAT_X64_HALTED ||
         guest->state == DRIVER_COMPAT_X64_SERVICING_HOSTCALL)) {
        if (driver_compat_x64_dma_region_remove(guest, a->guest_base) != 0) return -1;
        a->region_installed = 0U;
    }
    driver_dma_buffer_t buffer = {
        .object_cap = a->object_cap, .device_cap = context->device_cap_handle,
        .virtual_base = a->host_base, .iova = a->iova, .pages = a->pages,
        .dma_pages = a->pages, .cpu_mapped = a->cpu_mapped,
        .dma_mapped = a->dma_mapped
    };
    if (driver_dma_buffer_destroy(context->device_cap_handle, &buffer) != 0) {
        a->object_cap = buffer.object_cap;
        a->cpu_mapped = buffer.cpu_mapped;
        a->dma_mapped = buffer.dma_mapped;
        return -1;
    }
    context->dma_active_pages -= (uint32_t)a->pages;
    *a = (driver_compat_windows_dma_allocation_t){0};
    for (uint32_t i = 0U; i < DRIVER_COMPAT_WINDOWS_STORPORT_DMA_BLOCK_MAX; ++i)
        context->storport_dma_blocks[i] = (driver_compat_windows_storport_dma_block_t){0};
    return 0;
}

static int windows_storport_allocate_dma(
    const driver_compat_x64_instance_t *guest,
    driver_compat_windows_driver_context_t *context, uint64_t *status) {
    uint64_t high, boundary, cache, node, output, physical;
    uint64_t size = guest->gpr[DRIVER_COMPAT_X64_R8];
    uint64_t low = guest->gpr[DRIVER_COMPAT_X64_R9];
    uint64_t null_value = 0U;
    *status = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
    if (context->current_irql > DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL ||
        windows_argument(guest, 4U, &high) || windows_argument(guest, 5U, &boundary) ||
        windows_argument(guest, 6U, &cache) || windows_argument(guest, 7U, &node) ||
        windows_argument(guest, 8U, &output) || windows_argument(guest, 9U, &physical) ||
        !output || !physical || output > UINT64_MAX - 8U || physical > UINT64_MAX - 8U ||
        (output < physical + 8U && physical < output + 8U) ||
        !driver_compat_x64_guest_range_accessible(guest, output, 8U, DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        !driver_compat_x64_guest_range_accessible(guest, physical, 8U, DRIVER_COMPAT_X64_MEMORY_WRITE))
        return 0;
    (void)node; /* PreferredNode is advisory in this single-node profile. */
    if (driver_compat_x64_guest_copy_to(guest, output, &null_value, 8U)) return -1;
    /* The OS maps these pages as coherent, write-back memory. Other cache
     * attributes need a kernel mapping API before they can be supported. */
    if (!size || size > (uint64_t)context->dma_page_quota * DRIVER_DMA_PAGE_SIZE ||
        low > high || (uint32_t)cache != 1U ||
        (boundary && (boundary & (boundary - 1U))) || (boundary && size > boundary))
        return 0;
    *status = WINDOWS_STORPORT_STATUS_INSUFFICIENT_RESOURCES;
    int created = windows_storport_dma_arena_create(guest, context,
        (size + DRIVER_DMA_PAGE_SIZE - 1U) / DRIVER_DMA_PAGE_SIZE);
    if (created == -2) return -1;
    if (created) return 0;
    driver_compat_windows_dma_allocation_t *a = &context->storport_dma_arena;
    uint32_t slot = DRIVER_COMPAT_WINDOWS_STORPORT_DMA_BLOCK_MAX;
    for (uint32_t i = 0U; i < DRIVER_COMPAT_WINDOWS_STORPORT_DMA_BLOCK_MAX; ++i)
        if (!context->storport_dma_blocks[i].active) { slot = i; break; }
    if (slot == DRIVER_COMPAT_WINDOWS_STORPORT_DMA_BLOCK_MAX) return 0;
    for (uint64_t offset = 0U; offset <= a->requested_size && size <= a->requested_size - offset;) {
        uint64_t address = a->iova + offset;
        if (address < low || address > high || size - 1U > high - address ||
            (boundary && (address & (boundary - 1U)) > boundary - size)) {
            offset += DRIVER_DMA_PAGE_SIZE;
            continue;
        }
        int overlaps = 0;
        for (uint32_t i = 0U; i < DRIVER_COMPAT_WINDOWS_STORPORT_DMA_BLOCK_MAX; ++i) {
            const driver_compat_windows_storport_dma_block_t *b = &context->storport_dma_blocks[i];
            if (b->active && offset < b->offset + b->size && b->offset < offset + size) {
                overlaps = 1; break;
            }
        }
        if (overlaps) { offset += DRIVER_DMA_PAGE_SIZE; continue; }
        uint64_t guest_address = a->guest_base + offset;
        volatile uint8_t *memory = (volatile uint8_t *)(uintptr_t)(a->host_base + offset);
        for (uint64_t i = 0U; i < size; ++i) memory[i] = 0U;
        if (driver_compat_x64_guest_copy_to(guest, physical, &address, 8U) ||
            driver_compat_x64_guest_copy_to(guest, output, &guest_address, 8U)) return -1;
        context->storport_dma_blocks[slot] = (driver_compat_windows_storport_dma_block_t){
            .offset = offset, .size = size, .cache_type = 1U, .active = 1U
        };
        *status = WINDOWS_STORPORT_STATUS_SUCCESS;
        return 0;
    }
    return 0;
}

/* The DBT runner services one guest instruction stream at a time. SList
 * updates are serialized at the hostcall boundary and are confined to guest
 * RAM without DMA or shared aliases. */
static int windows_storport_private_rw_range(
    const driver_compat_x64_instance_t *guest, uint64_t address, uint32_t size) {
    return address && driver_compat_x64_guest_unaliased_range_accessible(
        guest, address, size, DRIVER_COMPAT_X64_MEMORY_READ) &&
        driver_compat_x64_guest_unaliased_range_accessible(
        guest, address, size, DRIVER_COMPAT_X64_MEMORY_WRITE);
}

static int windows_storport_slist(
    const driver_compat_x64_instance_t *guest, uint32_t code,
    uint64_t *return_value) {
    uint64_t head = guest->gpr[DRIVER_COMPAT_X64_R8];
    uint64_t argument = guest->gpr[DRIVER_COMPAT_X64_R9], output = argument;
    uint64_t header[2] = {0U, 0U}, first, next = 0U, value = 0U;
    uint16_t depth;
    *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
    if ((head & 15U) || !windows_storport_private_rw_range(guest, head, sizeof(header)))
        return 0;
    if (code == 35U) {
        if (driver_compat_x64_guest_copy_to(guest, head, header, sizeof(header))) return -1;
        *return_value = WINDOWS_STORPORT_STATUS_SUCCESS;
        return 0;
    }
    if (code == 38U && windows_argument(guest, 4U, &output)) return 0;
    uint32_t output_size = code == 39U ? 2U : 8U;
    if (!output || (output & (output_size - 1U)) ||
        !windows_storport_private_rw_range(guest, output, output_size) ||
        (output < head + sizeof(header) && head < output + output_size) ||
        driver_compat_x64_guest_copy_from(guest, head, header, sizeof(header))) return 0;
    depth = (uint16_t)header[0];
    if ((header[1] & 15U) > 1U ||
        (!(header[1] & 1U) && (header[0] || header[1]))) return 0;
    first = header[1] & ~15ULL;
    if ((!depth) != (!first) || (first &&
        (!windows_storport_private_rw_range(guest, first, 8U) || first == head ||
         (output < first + 8U && first < output + output_size)))) return 0;
    /* Validate the complete list before changing guest memory. A duplicate
     * push or an aliased result can otherwise create a cycle or corrupt a
     * later entry. The 16-bit depth bounds the walk even for a corrupt list. */
    uint64_t node = first, first_next = 0U;
    for (uint32_t i = 0U; i < depth; ++i) {
        uint64_t link;
        if (!node || (node & 15U) || node == head ||
            (code == 38U && node == argument) ||
            (output < node + 8U && node < output + output_size) ||
            !windows_storport_private_rw_range(guest, node, 8U) ||
            driver_compat_x64_guest_copy_from(guest, node, &link, sizeof(link))) return 0;
        if (!i) first_next = link;
        node = link;
    }
    if (node) return 0;
    if (code == 39U) {
        if (driver_compat_x64_guest_copy_to(guest, output, &depth, sizeof(depth))) return -1;
        *return_value = WINDOWS_STORPORT_STATUS_SUCCESS;
        return 0;
    }
    if (code == 38U) {
        uint64_t entry = argument;
        if ((entry & 15U) || !entry || entry == first || depth == UINT16_MAX ||
            !windows_storport_private_rw_range(guest, entry, 8U) ||
            (entry < head + sizeof(header) && head < entry + 8U) ||
            (output < entry + 8U && entry < output + output_size)) return 0;
        if (driver_compat_x64_guest_copy_to(guest, entry, &first, sizeof(first))) return -1;
        header[0] = ((header[0] & ~0xFFFFULL) + 0x10000ULL) | (uint16_t)(depth + 1U);
        header[1] = entry | 1U;
        value = first;
    } else if (code == 36U || code == 37U) {
        value = first;
        if (code == 37U && first) {
            next = first_next;
        }
        header[0] = (header[0] & ~0xFFFFULL) | (code == 37U && depth ? depth - 1U : 0U);
        header[1] = next ? next | 1U : (header[1] & 1U);
    } else return 0;
    if (driver_compat_x64_guest_copy_to(guest, head, header, sizeof(header)) ||
        driver_compat_x64_guest_copy_to(guest, output, &value, sizeof(value))) return -1;
    *return_value = WINDOWS_STORPORT_STATUS_SUCCESS;
    return 0;
}

/* The runner executes one guest callback at a time. Track message locks on
 * the trusted stack so nested acquisitions and releases preserve guest IRQL.
 * A message ISR already owns its corresponding lock. */
static int windows_storport_msi_lock(
    const driver_compat_x64_instance_t *guest,
    driver_compat_windows_driver_context_t *context, uint64_t code,
    uint64_t *return_value) {
    uint32_t id = (uint32_t)guest->gpr[DRIVER_COMPAT_X64_R8];
    uint64_t argument = guest->gpr[DRIVER_COMPAT_X64_R9];
    *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
    if (context->storport_interrupt_sync_mode !=
            DRIVER_COMPAT_WINDOWS_STORPORT_INTERRUPT_SYNC_PER_MESSAGE ||
        id >= context->storport_msi_count)
        return 0;

    if (code == 11U) {
        uint32_t old_irql = context->current_irql;
        if (old_irql > DRIVER_COMPAT_WINDOWS_STORPORT_MESSAGE_IRQL ||
            context->storport_active_message == id + 1U ||
            context->spinlock_depth >= DRIVER_COMPAT_WINDOWS_SPINLOCK_DEPTH_MAX ||
            !argument || !driver_compat_x64_guest_range_accessible(
                guest, argument, sizeof(old_irql), DRIVER_COMPAT_X64_MEMORY_WRITE))
            return 0;
        for (uint32_t i = 0; i < context->spinlock_depth; ++i) {
            const driver_compat_windows_spinlock_frame_t *held =
                &context->spinlock_stack[i];
            if (held->acquire_kind == WINDOWS_SPINLOCK_ACQUIRE_STORPORT &&
                (held->storport_lock_kind == WINDOWS_STORPORT_INTERRUPT_LOCK ||
                 (held->storport_lock_kind == WINDOWS_STORPORT_MSI_LOCK &&
                  held->storport_lock_context == id)))
                return 0;
        }
        if (driver_compat_x64_guest_copy_to(guest, argument, &old_irql,
                                             sizeof(old_irql)) != 0)
            return -1;
        context->spinlock_stack[context->spinlock_depth++] =
            (driver_compat_windows_spinlock_frame_t){
                .old_irql = (uint8_t)old_irql,
                .acquire_kind = WINDOWS_SPINLOCK_ACQUIRE_STORPORT,
                .storport_lock_kind = WINDOWS_STORPORT_MSI_LOCK,
                .storport_lock_context = (uint32_t)id,
            };
        context->current_irql = DRIVER_COMPAT_WINDOWS_STORPORT_MESSAGE_IRQL;
    } else {
        if (!context->spinlock_depth ||
            context->current_irql != DRIVER_COMPAT_WINDOWS_STORPORT_MESSAGE_IRQL)
            return 0;
        driver_compat_windows_spinlock_frame_t *held =
            &context->spinlock_stack[context->spinlock_depth - 1U];
        if (held->acquire_kind != WINDOWS_SPINLOCK_ACQUIRE_STORPORT ||
            held->storport_lock_kind != WINDOWS_STORPORT_MSI_LOCK ||
            held->storport_lock_context != id || held->old_irql != (uint32_t)argument)
            return 0;
        context->current_irql = held->old_irql;
        *held = (driver_compat_windows_spinlock_frame_t){0};
        --context->spinlock_depth;
    }
    *return_value = WINDOWS_STORPORT_STATUS_SUCCESS;
    return windows_driver_context_valid(context) ? 0 : -1;
}

static int shim_storport_extended_function(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t function_code, device_extension;
    if (!guest || !return_value) {
        hostcall_last_diagnostic.detail = 30U;
        return -1;
    }
    if (!context) {
        hostcall_last_diagnostic.detail = 31U;
        return -1;
    }
    function_code = guest->gpr[DRIVER_COMPAT_X64_RCX];
    device_extension = guest->gpr[DRIVER_COMPAT_X64_RDX];
    *return_value = WINDOWS_STORPORT_STATUS_NOT_IMPLEMENTED;

    if (function_code > UINT32_MAX || !device_extension ||
        !((context->storport_find_adapter_active &&
           device_extension ==
               context->storport_find_adapter_device_extension) ||
          (!context->storport_find_adapter_active &&
           context->storport_adapter_extension &&
           device_extension == context->storport_adapter_extension))) {
        *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
        return 0;
    }
    if (function_code >= 35U && function_code <= 39U)
        return windows_storport_slist(guest, (uint32_t)function_code, return_value);

    if (function_code == 11U || function_code == 12U)
        return windows_storport_msi_lock(guest, context, function_code, return_value);

    /* StorPortGetMSIInfo reports only routes bound by the kernel. The x64
     * MESSAGE_INTERRUPT_INFORMATION layout has an eight-byte address at +8. */
    if (function_code == 13U) {
        uint64_t id = guest->gpr[DRIVER_COMPAT_X64_R8];
        uint64_t output = guest->gpr[DRIVER_COMPAT_X64_R9];
        uint8_t wire[32] = {0};
        *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
        if (id >= context->storport_msi_count || !output ||
            !driver_compat_x64_guest_range_accessible(guest, output, sizeof(wire),
                DRIVER_COMPAT_X64_MEMORY_WRITE)) return 0;
        const os_irq_msi_info_t *info = &context->storport_msi[id];
        write_u32(wire, (uint32_t)id);
        write_u32(wire + 4U, info->message_data);
        write_u64(wire + 8U, info->message_address);
        write_u32(wire + 16U, info->interrupt_vector);
        write_u32(wire + 20U, 5U); /* Serialized runner DIRQL. */
        write_u32(wire + 24U, 1U); /* Latched. */
        if (driver_compat_x64_guest_copy_to(guest, output, wire, sizeof(wire))) return -1;
        *return_value = WINDOWS_STORPORT_STATUS_SUCCESS;
        return 0;
    }

    /* StorPortInitializePerfOpts. The serialized runner does not provide
     * DPC redirection, concurrent StartIo, or interrupt affinity ranges.
     * Report no optimizations and reject attempts to enable them. */
    if (function_code == 14U) {
        uint64_t query = guest->gpr[DRIVER_COMPAT_X64_R8];
        uint64_t address = guest->gpr[DRIVER_COMPAT_X64_R9];
        uint32_t header[3], flags = 0U;
        *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
        if (query > 1U || !address ||
            !driver_compat_x64_guest_range_accessible(guest, address, 40U,
                DRIVER_COMPAT_X64_MEMORY_READ) ||
            driver_compat_x64_guest_copy_from(guest, address, header, sizeof(header)) ||
            header[0] < 2U || header[0] > 8U || header[1] != 40U)
            return 0;
        if (!context->storport_initialize_active &&
            !context->storport_passive_initialize_active) {
            *return_value = WINDOWS_STORPORT_STATUS_UNSUCCESSFUL;
            return 0;
        }
        if (query) {
            if (driver_compat_x64_guest_copy_to(guest, address + 8U,
                                               &flags, sizeof(flags)))
                return 0;
        } else if (header[2]) {
            *return_value = WINDOWS_STORPORT_STATUS_UNSUCCESSFUL;
            return 0;
        }
        *return_value = WINDOWS_STORPORT_STATUS_SUCCESS;
        return 0;
    }

    /* No D3 transition or NVMe inline crypto configuration is exposed by
     * this platform. Query types 0 and 1 report those capabilities. */
    if (function_code == 97U) {
        uint64_t type = guest->gpr[DRIVER_COMPAT_X64_R8];
        uint64_t output = guest->gpr[DRIVER_COMPAT_X64_R9];
        uint8_t enabled = 0U;
        *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
        if (type > 1U || !output || !driver_compat_x64_guest_range_accessible(
                guest, output, sizeof(enabled), DRIVER_COMPAT_X64_MEMORY_WRITE)) return 0;
        if (driver_compat_x64_guest_copy_to(guest, output, &enabled, sizeof(enabled))) return -1;
        *return_value = WINDOWS_STORPORT_STATUS_SUCCESS;
        return 0;
    }
    if (function_code == 103U) {
        uint64_t count = guest->gpr[DRIVER_COMPAT_X64_R8];
        uint64_t list = guest->gpr[DRIVER_COMPAT_X64_R9];
        uint8_t features[64];
        uint64_t mask = 0U;
        *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
        if (!context->storport_find_adapter_active || !count || count > sizeof(features) ||
            !list || driver_compat_x64_guest_copy_from(guest, list, features, (uint32_t)count)) return 0;
        for (uint32_t i = 0U; i < count; ++i) {
            if (features[i] > 1U) return 0;
            if (features[i]) mask |= 1ULL << i;
        }
        context->storport_feature_count = (uint32_t)count;
        context->storport_feature_mask = mask;
        *return_value = WINDOWS_STORPORT_STATUS_SUCCESS;
        return 0;
    }
    if ((function_code == 0U || function_code == 1U ||
         function_code == 32U || function_code == 34U) &&
        context->current_irql > 2U) {
        *return_value = WINDOWS_STORPORT_STATUS_INVALID_IRQL;
        return 0;
    }

    /* Newer miniports acquire through ExtendedFunction and release through
     * Notification. Both entry points share the same trusted lock stack. */
    if (function_code == 93U) {
        if (windows_storport_acquire_spinlock(guest, context, return_value,
                device_extension, guest->gpr[DRIVER_COMPAT_X64_R8]) != 0)
            *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
        return 0;
    }

    /* StorPortDelayExecution (ExtFunctionDelayExecution). Short delays must
     * retain microsecond precision even at PASSIVE_LEVEL. Longer passive
     * delays sleep with a tick of margin to prevent an early wake. */
    if (function_code == 81U) {
        uint64_t microseconds = guest->gpr[DRIVER_COMPAT_X64_R8];
        uint64_t ticks;
        if (microseconds > UINT32_MAX) {
            *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
            return 0;
        }
        if (!microseconds) {
            *return_value = WINDOWS_STORPORT_STATUS_SUCCESS;
            return 0;
        }
        if (context->current_irql >= DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL ||
            microseconds <= 1000U) {
            if (microseconds > 10000U ||
                windows_storport_stall_microseconds((uint32_t)microseconds))
                return 0;
        } else {
            if (context->spinlock_depth || context->irql_depth) {
                *return_value = WINDOWS_STORPORT_STATUS_INVALID_IRQL;
                return 0;
            }
            ticks = (microseconds * KERNEL_CLOCK_TICK_HZ + 999999U) /
                1000000U + 1U;
            if (ticks > KERNEL_SLEEP_TICKS_MAX ||
                syscall1(SYS_SLEEP_TICKS, ticks) != 0U) return 0;
        }
        *return_value = WINDOWS_STORPORT_STATUS_SUCCESS;
        return 0;
    }

    /* StorPortGetLogicalProcessorRelationship supports the scheduler's
     * single processor group. Other relationships need hardware topology. */
    if (function_code == 23U) {
        uint64_t processor = guest->gpr[DRIVER_COMPAT_X64_R8];
        uint64_t relationship = guest->gpr[DRIVER_COMPAT_X64_R9];
        uint64_t information, length_address, cpu_info;
        uint8_t number[4], length_bytes[4];
        uint8_t group[DRIVER_COMPAT_WINDOWS_STORPORT_GROUP_INFO_SIZE];
        uint32_t capacity;
        *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
        if (context->current_irql > DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL) {
            *return_value = WINDOWS_STORPORT_STATUS_INVALID_IRQL;
            return 0;
        }
        if (relationship != 4U) {
            *return_value = WINDOWS_STORPORT_STATUS_NOT_IMPLEMENTED;
            return 0;
        }
        if (windows_argument(guest, 4U, &information) ||
            windows_argument(guest, 5U, &length_address) || !length_address ||
            !driver_compat_x64_guest_range_accessible(guest, length_address,
                sizeof(length_bytes), DRIVER_COMPAT_X64_MEMORY_READ) ||
            !driver_compat_x64_guest_range_accessible(guest, length_address,
                sizeof(length_bytes), DRIVER_COMPAT_X64_MEMORY_WRITE) ||
            driver_compat_x64_guest_copy_from(guest, length_address,
                length_bytes, sizeof(length_bytes))) return 0;
        cpu_info = syscall1(SYS_CPU_INFO, 0U);
        if (driver_compat_windows_storport_group_info(cpu_info, group)) {
            *return_value = WINDOWS_STORPORT_STATUS_NOT_IMPLEMENTED;
            return 0;
        }
        if (processor && (!driver_compat_x64_guest_range_accessible(guest, processor,
                sizeof(number), DRIVER_COMPAT_X64_MEMORY_READ) ||
            driver_compat_x64_guest_copy_from(guest, processor, number, sizeof(number)) ||
            number[0] || number[1] || number[2] >= (uint32_t)(cpu_info >> 32))) return 0;
        capacity = (uint32_t)length_bytes[0] | ((uint32_t)length_bytes[1] << 8U) |
            ((uint32_t)length_bytes[2] << 16U) | ((uint32_t)length_bytes[3] << 24U);
        write_u32(length_bytes, sizeof(group));
        if (!information || capacity < sizeof(group)) {
            if (driver_compat_x64_guest_copy_to(guest, length_address,
                    length_bytes, sizeof(length_bytes))) return -1;
            *return_value = WINDOWS_STORPORT_STATUS_BUFFER_TOO_SMALL;
            return 0;
        }
        if ((information <= length_address && length_address - information < sizeof(group)) ||
            (length_address < information && information - length_address < sizeof(length_bytes)) ||
            !driver_compat_x64_guest_range_accessible(guest, information, sizeof(group),
                DRIVER_COMPAT_X64_MEMORY_WRITE)) return 0;
        if (driver_compat_x64_guest_copy_to(guest, information, group, sizeof(group)) ||
            driver_compat_x64_guest_copy_to(guest, length_address,
                length_bytes, sizeof(length_bytes))) return -1;
        *return_value = WINDOWS_STORPORT_STATUS_SUCCESS;
        return 0;
    }

    /* The scheduler currently exposes one group and one memory node. The
     * affinity mask describes its actual online, densely indexed CPUs. */
    if ((function_code >= 17U && function_code <= 22U) ||
        function_code == 56U || function_code == 94U) {
        uint64_t selector = guest->gpr[DRIVER_COMPAT_X64_R8];
        uint64_t output = selector, value[2] = {0U, 0U};
        uint32_t number = 0U;
        size_t size = 0U;
        *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
        if (context->current_irql > DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL) {
            *return_value = WINDOWS_STORPORT_STATUS_INVALID_IRQL;
            return 0;
        }
        if (function_code == 19U || function_code == 21U || function_code == 56U)
            output = guest->gpr[DRIVER_COMPAT_X64_R9];
        if (function_code == 56U && (!selector || driver_compat_x64_guest_copy_from(
                guest, selector, &number, sizeof(number)) != 0)) return 0;
        uint64_t cpu_info = syscall1(SYS_CPU_INFO, 0U);
        uint32_t count = (uint32_t)(cpu_info >> 32), index = (uint32_t)cpu_info;
        if (!count || count > 64U || index >= count) {
            *return_value = WINDOWS_STORPORT_STATUS_NOT_IMPLEMENTED;
            return 0;
        }
        if (driver_compat_windows_storport_topology((uint32_t)function_code, cpu_info,
                selector, number, value, &size) || !output ||
            !driver_compat_x64_guest_range_accessible(
                guest, output, size, DRIVER_COMPAT_X64_MEMORY_WRITE)) return 0;
        if (driver_compat_x64_guest_copy_to(guest, output, value, size)) return -1;
        *return_value = WINDOWS_STORPORT_STATUS_SUCCESS;
        return 0;
    }

    if (function_code == 82U) {
        return windows_storport_allocate_dma(guest, context, return_value);
    }

    /* StorPortFreeDmaMemory validates the exact allocation and its attributes. */
    if (function_code == 83U) {
        uint64_t base = guest->gpr[DRIVER_COMPAT_X64_R8];
        uint64_t size = guest->gpr[DRIVER_COMPAT_X64_R9];
        uint64_t cache, physical;
        *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
        if (context->current_irql > DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL ||
            windows_argument(guest, 4U, &cache) || windows_argument(guest, 5U, &physical))
            return 0;
        const driver_compat_windows_dma_allocation_t *a = &context->storport_dma_arena;
        for (uint32_t i = 0U; a->active && i < DRIVER_COMPAT_WINDOWS_STORPORT_DMA_BLOCK_MAX; ++i) {
            driver_compat_windows_storport_dma_block_t *b = &context->storport_dma_blocks[i];
            if (!b->active || base != a->guest_base + b->offset || size != b->size ||
                (uint32_t)cache != b->cache_type ||
                (physical && physical != a->iova + b->offset)) continue;
            *b = (driver_compat_windows_storport_dma_block_t){0};
            *return_value = WINDOWS_STORPORT_STATUS_SUCCESS;
            return 0;
        }
        return 0;
    }

    /* StorPortGetCurrentIrql writes a KIRQL byte to guest storage. */
    if (function_code == 109U) {
        uint64_t output = guest->gpr[DRIVER_COMPAT_X64_R8];
        uint8_t irql = context->current_irql;
        if (!output || !driver_compat_x64_guest_range_accessible(
                guest, output, sizeof(irql), DRIVER_COMPAT_X64_MEMORY_WRITE) ||
            driver_compat_x64_guest_copy_to(
                guest, output, &irql, sizeof(irql)) != 0) {
            *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
            return 0;
        }
        *return_value = WINDOWS_STORPORT_STATUS_SUCCESS;
        return 0;
    }

    if (function_code == 0U) {
        uint64_t output_address, requested_size, tag_argument;
        uint64_t allocation_address = 0;
        uint64_t null_pointer = 0;
        int allocation_result;

        requested_size = guest->gpr[DRIVER_COMPAT_X64_R8];
        tag_argument = guest->gpr[DRIVER_COMPAT_X64_R9];
        if (windows_argument(guest, 4U, &output_address) != 0) {
            *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
            return 0;
        }
        if (!output_address ||
            !driver_compat_x64_guest_range_accessible(
                guest, output_address, sizeof(null_pointer),
                DRIVER_COMPAT_X64_MEMORY_WRITE)) {
            *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
            return 0;
        }
        if (driver_compat_x64_guest_copy_to(
                guest, output_address, &null_pointer,
                sizeof(null_pointer)) != 0) {
            hostcall_last_diagnostic.detail =
                WINDOWS_HOSTCALL_DETAIL_EXT_OUTPUT_INIT;
            return -1;
        }
        if (requested_size > UINT32_MAX || tag_argument > UINT32_MAX ||
            !requested_size) {
            *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
            return 0;
        }
        if (context->storport_pool_allocation_count >=
            DRIVER_COMPAT_WINDOWS_STORPORT_POOL_MAX) {
            *return_value =
                WINDOWS_STORPORT_STATUS_INSUFFICIENT_RESOURCES;
            return 0;
        }

        allocation_result = tag_argument
            ? driver_compat_x64_guest_heap_alloc_tagged(
                  guest, requested_size, (uint32_t)tag_argument,
                  &allocation_address)
            : driver_compat_x64_guest_heap_alloc(
                  guest, requested_size, &allocation_address);
        if (allocation_result < 0) {
            hostcall_last_diagnostic.detail =
                WINDOWS_HOSTCALL_DETAIL_EXT_ALLOCATE;
            return -1;
        }
        if (allocation_result > 0) {
            *return_value =
                WINDOWS_STORPORT_STATUS_INSUFFICIENT_RESOURCES;
            return 0;
        }
        if (driver_compat_x64_guest_copy_to(
                guest, output_address, &allocation_address,
                sizeof(allocation_address)) != 0) {
            if (driver_compat_x64_guest_heap_free(
                    guest, allocation_address) != 0) {
                hostcall_last_diagnostic.detail =
                    WINDOWS_HOSTCALL_DETAIL_EXT_FREE_ON_WRITE_FAILURE;
                return -1;
            }
            hostcall_last_diagnostic.detail =
                WINDOWS_HOSTCALL_DETAIL_EXT_OUTPUT_WRITE;
            return -1;
        }
        if (windows_storport_pool_allocation_record(
                context, allocation_address) != 0) {
            if (driver_compat_x64_guest_heap_free(
                    guest, allocation_address) != 0)
                return -1;
            *return_value =
                WINDOWS_STORPORT_STATUS_INSUFFICIENT_RESOURCES;
            return 0;
        }
        *return_value = WINDOWS_STORPORT_STATUS_SUCCESS;
        return 0;
    }

    if (function_code == 1U) {
        uint64_t allocation_address =
            guest->gpr[DRIVER_COMPAT_X64_R8];
        uint32_t allocation_index;
        if (!allocation_address || allocation_address > UINT32_MAX ||
            !windows_storport_pool_allocation_find(
                context, allocation_address, &allocation_index)) {
            *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
            return 0;
        }
        if (driver_compat_x64_guest_heap_free(
                guest, allocation_address) != 0 ||
            windows_storport_pool_allocation_remove(
                context, allocation_index) != 0) {
            *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
            return 0;
        }
        *return_value = WINDOWS_STORPORT_STATUS_SUCCESS;
        return 0;
    }

    /* ExtFunctionInitializeTimer (32) returns a guest-owned opaque handle.
     * Keep the authoritative timer identity in the runner context; the
     * guest allocation is only the stable ABI handle and is never used as
     * host timer state. */
    if (function_code == 32U) {
        uint64_t output_address = guest->gpr[DRIVER_COMPAT_X64_R8];
        uint64_t timer_handle = 0U;
        uint32_t timer_index = DRIVER_COMPAT_WINDOWS_STORPORT_TIMER_MAX;
        int allocation_result;
        if (!output_address ||
            !driver_compat_x64_guest_range_accessible(
                guest, output_address, sizeof(timer_handle),
                DRIVER_COMPAT_X64_MEMORY_WRITE)) {
            *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
            return 0;
        }
        if (context->storport_timer_count >
                DRIVER_COMPAT_WINDOWS_STORPORT_TIMER_MAX) {
            return -1;
        }
        for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_STORPORT_TIMER_MAX;
             ++i) {
            if (!context->storport_timers[i].initialized) {
                timer_index = i;
                break;
            }
        }
        if (timer_index == DRIVER_COMPAT_WINDOWS_STORPORT_TIMER_MAX) {
            *return_value = WINDOWS_STORPORT_STATUS_INSUFFICIENT_RESOURCES;
            return 0;
        }
        allocation_result = driver_compat_x64_guest_heap_alloc(
            guest, sizeof(timer_handle), &timer_handle);
        if (allocation_result < 0) return -1;
        if (allocation_result > 0) {
            *return_value = WINDOWS_STORPORT_STATUS_INSUFFICIENT_RESOURCES;
            return 0;
        }
        if (driver_compat_x64_guest_copy_to(
                guest, timer_handle, &timer_handle,
                sizeof(timer_handle)) != 0 ||
            driver_compat_x64_guest_copy_to(
                guest, output_address, &timer_handle,
                sizeof(timer_handle)) != 0) {
            if (driver_compat_x64_guest_heap_free(guest, timer_handle) != 0)
                return -1;
            return -1;
        }
        context->storport_timers[timer_index].guest_handle = timer_handle;
        context->storport_timers[timer_index].initialized = 1U;
        ++context->storport_timer_count;
        *return_value = WINDOWS_STORPORT_STATUS_SUCCESS;
        return 0;
    }

    /* ExtFunctionRequestTimer (33). Timers are one-shot; the trusted runner
     * owns the deadline and re-enters only the registered guest callback. */
    if (function_code == 33U) {
        uint64_t timer_handle = guest->gpr[DRIVER_COMPAT_X64_R8];
        uint64_t callback = guest->gpr[DRIVER_COMPAT_X64_R9];
        uint64_t callback_context, timer_value, tolerable_delay;
        uint32_t timer_index = DRIVER_COMPAT_WINDOWS_STORPORT_TIMER_MAX;
        if (windows_argument(guest, 4U, &callback_context) != 0 ||
            windows_argument(guest, 5U, &timer_value) != 0 ||
            windows_argument(guest, 6U, &tolerable_delay) != 0 ||
            !timer_handle || !callback || callback > UINT32_MAX ||
            timer_value > 60000000U || tolerable_delay > 60000000U ||
            !driver_compat_x64_is_verified_entry(
                guest, (uint32_t)callback)) {
            *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
            return 0;
        }
        for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_STORPORT_TIMER_MAX;
             ++i) {
            if (context->storport_timers[i].initialized &&
                context->storport_timers[i].guest_handle == timer_handle) {
                timer_index = i;
                break;
            }
        }
        if (timer_index == DRIVER_COMPAT_WINDOWS_STORPORT_TIMER_MAX) {
            *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
            return 0;
        }
        driver_compat_windows_storport_timer_t *timer =
            &context->storport_timers[timer_index];
        if (timer_value && timer->pending) {
            *return_value = WINDOWS_STORPORT_STATUS_BUSY;
            return 0;
        }
        if (!timer_value) {
            timer->pending = 0U;
            timer->deadline_ticks = 0U;
            *return_value = WINDOWS_STORPORT_STATUS_SUCCESS;
            return 0;
        }
        uint64_t ticks = (timer_value + 9999U) / 10000U;
        if (!ticks) ticks = 1U;
        if (context->read_clock_ticks)
            context->storport_clock_ticks = context->read_clock_ticks();
        if (context->storport_clock_ticks > UINT64_MAX - ticks) {
            *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
            return 0;
        }
        timer->callback = callback;
        timer->callback_context = callback_context;
        timer->interval_us = timer_value;
        timer->deadline_ticks = context->storport_clock_ticks + ticks;
        timer->pending = 1U;
        *return_value = WINDOWS_STORPORT_STATUS_SUCCESS;
        return 0;
    }

    /* ExtFunctionFreeTimer (34) can release only an idle handle created by
     * this driver context. The runner must never free a live callback's data. */
    if (function_code == 34U) {
        uint64_t timer_handle = guest->gpr[DRIVER_COMPAT_X64_R8];
        uint32_t timer_index = DRIVER_COMPAT_WINDOWS_STORPORT_TIMER_MAX;
        if (!timer_handle) {
            *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
            return 0;
        }
        for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_STORPORT_TIMER_MAX;
             ++i) {
            if (context->storport_timers[i].initialized &&
                context->storport_timers[i].guest_handle == timer_handle) {
                timer_index = i;
                break;
            }
        }
        if (timer_index == DRIVER_COMPAT_WINDOWS_STORPORT_TIMER_MAX) {
            *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
            return 0;
        }
        driver_compat_windows_storport_timer_t *timer =
            &context->storport_timers[timer_index];
        if (timer->pending || timer->running) {
            *return_value = WINDOWS_STORPORT_STATUS_BUSY;
            return 0;
        }
        if (driver_compat_x64_guest_heap_free(
                guest, timer->guest_handle) != 0)
            return -1;
        *timer = (driver_compat_windows_storport_timer_t){0};
        if (!context->storport_timer_count) return -1;
        --context->storport_timer_count;
        *return_value = WINDOWS_STORPORT_STATUS_SUCCESS;
        return 0;
    }

    return 0;
}

/* Flags == 0 requests a diagnostic event for the adapter. Removal and
 * predicted-failure flags require a device/PnP lifecycle, which is not yet
 * implemented. Retain only bounded guest data in trusted storage. */
static int windows_storport_log_adapter_fault(
    const driver_compat_x64_instance_t *guest,
    driver_compat_windows_driver_context_t *context, uint64_t *return_value,
    uint64_t extension, uint64_t stor_address) {
    uint64_t code, description, additional_size, additional, critical_size, critical;
    driver_compat_windows_storport_fault_record_t record = {0};
    if (!windows_storport_adapter_matches(context, extension) || stor_address ||
        (uint32_t)guest->gpr[DRIVER_COMPAT_X64_R9] ||
        windows_argument(guest, 4U, &code) ||
        windows_argument(guest, 5U, &description) ||
        windows_argument(guest, 6U, &additional_size) ||
        windows_argument(guest, 7U, &additional) ||
        windows_argument(guest, 8U, &critical_size) ||
        windows_argument(guest, 9U, &critical))
        return -1;
    record.fault_code = (uint16_t)code;
    if (description) {
        for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_STORPORT_FAULT_TEXT_MAX; ++i) {
            uint16_t ch;
            if (description > UINT32_MAX - i * sizeof(ch) ||
                driver_compat_x64_guest_copy_from(guest,
                    description + i * sizeof(ch), &ch, sizeof(ch)) != 0)
                return -1;
            if (!ch) break;
            record.description[record.description_length++] = ch;
        }
    }
    uint16_t sizes[2] = {(uint16_t)additional_size, (uint16_t)critical_size};
    uint64_t addresses[2] = {additional, critical};
    for (uint32_t i = 0; i < 2U; ++i) {
        if (!sizes[i]) continue;
        if (!addresses[i] || !driver_compat_x64_guest_range_accessible(
                guest, addresses[i], sizes[i], DRIVER_COMPAT_X64_MEMORY_READ))
            return -1;
        uint16_t length = sizes[i] < DRIVER_COMPAT_WINDOWS_STORPORT_FAULT_DATA_MAX
            ? sizes[i] : DRIVER_COMPAT_WINDOWS_STORPORT_FAULT_DATA_MAX;
        uint8_t *destination = i ? record.critical : record.additional;
        if (driver_compat_x64_guest_copy_from(
                guest, addresses[i], destination, length) != 0)
            return -1;
        if (i) record.critical_length = length;
        else record.additional_length = length;
    }
    record.count = context->storport_fault.count == UINT32_MAX
        ? UINT32_MAX : context->storport_fault.count + 1U;
    context->storport_fault = record;
    *return_value = 0U;
    return 0;
}

static int shim_storport_notification(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t notification_type, device_extension, argument_address;
    uint64_t tick_count;

    if (!guest || !return_value || !context) return -1;
    notification_type = guest->gpr[DRIVER_COMPAT_X64_RCX];
    hostcall_last_diagnostic.storport_notification_type = notification_type;
    device_extension = guest->gpr[DRIVER_COMPAT_X64_RDX];
    argument_address = guest->gpr[DRIVER_COMPAT_X64_R8];

    if (notification_type == WINDOWS_STORPORT_NOTIFICATION_MARK_DEVICE_FAILED_EX)
        return windows_storport_log_adapter_fault(
            guest, context, return_value, device_extension, argument_address);

    /* StorPortInitializeDpc is an inline wrapper around notification
     * 0x1001. Bind its identity to the active adapter during discovery or
     * passive initialization. */
    if (notification_type == WINDOWS_STORPORT_NOTIFICATION_INITIALIZE_DPC) {
        uint64_t callback = guest->gpr[DRIVER_COMPAT_X64_R9];
        driver_compat_windows_dpc_entry_t *entry;
        if (!device_extension ||
            !((context->storport_find_adapter_active &&
               device_extension == context->storport_find_adapter_device_extension) ||
              (context->storport_passive_initialize_active &&
               device_extension == context->storport_adapter_extension)) ||
            context->current_irql != 0U ||
            !windows_storport_dpc_storage_valid(guest, argument_address) ||
            callback > UINT32_MAX ||
            (guest->hostcall_count &&
             callback >= guest->hostcall_thunk_start) ||
            !driver_compat_x64_is_verified_entry(guest, callback))
            return -1;
        entry = windows_dpc_find(context, argument_address);
        if (entry) {
            if (entry->pending || entry->running || entry->kind != 1U ||
                entry->deferred_context != device_extension) return -1;
        } else {
            if (context->dpc_count >= DRIVER_COMPAT_WINDOWS_DPC_MAX)
                return -1;
            entry = &context->dpcs[context->dpc_count++];
        }
        *entry = (driver_compat_windows_dpc_entry_t){
            .guest_address = argument_address,
            .deferred_routine = callback,
            .deferred_context = device_extension,
            .initialized = 1U,
            .kind = 1U,
        };
        *return_value = 0U;
        return windows_driver_context_valid(context) ? 0 : -1;
    }

    /* StorPortIssueDpc queues exactly one initialized Storport DPC and
     * returns success through its final BOOLEAN output parameter. */
    if (notification_type == WINDOWS_STORPORT_NOTIFICATION_ISSUE_DPC) {
        uint64_t system_argument2, succeeded_address;
        driver_compat_windows_dpc_entry_t *entry;
        if (!device_extension ||
            device_extension != context->storport_adapter_extension ||
            context->current_irql > DRIVER_COMPAT_WINDOWS_HIGH_LEVEL ||
            windows_argument(guest, 4U, &system_argument2) != 0 ||
            windows_argument(guest, 5U, &succeeded_address) != 0 ||
            !driver_compat_x64_guest_range_accessible(
                guest, succeeded_address, sizeof(uint32_t),
                DRIVER_COMPAT_X64_MEMORY_WRITE))
            return -1;
        entry = windows_dpc_find(context, argument_address);
        if (!entry || !entry->initialized || entry->kind != 1U ||
            entry->deferred_context != device_extension)
            return -1;
        uint32_t succeeded = 0U;
        /* A running DPC has already left the queue and may be queued once
         * again. Dispatch waits for its current invocation to finish. */
        if (!entry->pending) {
            if (context->dpc_queue_order == UINT64_MAX) return -1;
            entry->system_argument1 = guest->gpr[DRIVER_COMPAT_X64_R9];
            entry->system_argument2 = system_argument2;
            entry->queue_order = ++context->dpc_queue_order;
            entry->pending = 1U;
            succeeded = 1U;
        }
        if (driver_compat_x64_guest_copy_to(
                guest, succeeded_address, &succeeded,
                sizeof(succeeded)) != 0)
            return -1;
        *return_value = 0U;
        return windows_driver_context_valid(context) ? 0 : -1;
    }


    /* Both acquisition entry points use the same trusted lock stack. */
    if (notification_type == WINDOWS_STORPORT_NOTIFICATION_ACQUIRE_SPIN_LOCK)
        return windows_storport_acquire_spinlock(
            guest, context, return_value, device_extension, argument_address);

    if (notification_type ==
        WINDOWS_STORPORT_NOTIFICATION_RELEASE_SPIN_LOCK) {
        uint8_t wire[WINDOWS_STORPORT_LOCK_HANDLE_SIZE];
        uint64_t lock_handle = argument_address;
        hostcall_last_diagnostic.detail = 201U;
        if (!windows_storport_adapter_matches(context, device_extension) ||
            !lock_handle || (lock_handle & 7U) ||
            lock_handle > UINT32_MAX - WINDOWS_STORPORT_LOCK_HANDLE_SIZE ||
            !context->spinlock_depth ||
            !driver_compat_x64_guest_range_accessible(
                guest, lock_handle, sizeof(wire),
                DRIVER_COMPAT_X64_MEMORY_READ) ||
            !driver_compat_x64_guest_range_accessible(
                guest, lock_handle, sizeof(wire),
                DRIVER_COMPAT_X64_MEMORY_WRITE) ||
            driver_compat_x64_guest_copy_from(
                guest, lock_handle, wire, sizeof(wire)) != 0)
            return -1;
        driver_compat_windows_spinlock_frame_t *frame =
            &context->spinlock_stack[context->spinlock_depth - 1U];
        uint32_t wire_kind = read_u32(wire);
        uint8_t expected_irql = wire[WINDOWS_STORPORT_LOCK_HANDLE_OLD_IRQL_OFFSET];
        uint8_t expected_target = wire_kind == WINDOWS_STORPORT_INTERRUPT_LOCK
            ? 5U : DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL;
        hostcall_last_diagnostic.detail = 202U;
        if (frame->guest_lock_address != lock_handle ||
            frame->acquire_kind != WINDOWS_SPINLOCK_ACQUIRE_STORPORT) return -1;
        hostcall_last_diagnostic.detail = 203U;
        if (frame->storport_lock_kind != wire_kind) return -1;
        hostcall_last_diagnostic.detail = 204U;
        if (frame->old_irql != expected_irql) return -1;
        hostcall_last_diagnostic.detail = 205U;
        if (context->current_irql != expected_target) return -1;
        *frame = (driver_compat_windows_spinlock_frame_t){0};
        --context->spinlock_depth;
        context->current_irql = expected_irql;
        uint8_t cleared[WINDOWS_STORPORT_LOCK_HANDLE_SIZE] = {0};
        if (driver_compat_x64_guest_copy_to(
                guest, lock_handle, cleared, sizeof(cleared)) != 0)
            return -1;
        *return_value = 0U;
        hostcall_last_diagnostic.detail = 0U;
        return windows_driver_context_valid(context) ? 0 : -1;
    }

    /* StorPortEnablePassiveInitialization is encoded as notification 0x1000.
     * The callback is registered only from the active HwInitialize call; the
     * runner invokes it later at PASSIVE_LEVEL after the DIRQL callback ends. */
    if (notification_type == 0x1000U) {
        uint64_t output = guest->gpr[DRIVER_COMPAT_X64_R9];
        uint32_t enabled = 0U;
        if (!windows_storport_private_rw_range(guest, output, sizeof(enabled))) return -1;
        if (device_extension == context->storport_adapter_extension &&
            context->storport_initialize_active &&
            context->current_irql > DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL &&
            !context->storport_passive_initialize_enabled && argument_address &&
            argument_address <= UINT32_MAX &&
            driver_compat_x64_is_verified_entry(guest, (uint32_t)argument_address))
            enabled = 1U;
        /* The inline wrapper reads its result from the fourth argument. */
        if (driver_compat_x64_guest_copy_to(guest, output, &enabled, sizeof(enabled)))
            return -1;
        if (enabled) {
            context->storport_passive_initialize_callback = argument_address;
            context->storport_passive_initialize_enabled = 1U;
        }
        *return_value = 0U;
        return 0;
    }

    if (notification_type ==
        WINDOWS_STORPORT_NOTIFICATION_REQUEST_COMPLETE) {
        os_windows_srb_view_t srb;
        if (device_extension != context->storport_adapter_extension ||
            !context->storport_request_active ||
            context->storport_request_completed ||
            argument_address != context->storport_active_srb ||
            context->current_irql < DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL ||
            os_windows_srb_read(guest, argument_address, &srb, 1) != 0 ||
            !(context->storport.srb_type_flags &
              (srb.extended ?
                   WINDOWS_STORPORT_SRB_TYPE_FLAG_STORAGE_REQUEST_BLOCK :
                   WINDOWS_STORPORT_SRB_TYPE_FLAG_SCSI_REQUEST_BLOCK)))
            return -1;
        context->storport_request_completed = 1U;
        *return_value = 0U;
        return 0;
    }

    /* QueryTickCount is the only notification with a complete, safe mapping
     * besides the one-SRB RequestComplete path. Other variadic forms need
     * queue, DPC, timer, or interrupt state and fail closed. */
    if (notification_type !=
            WINDOWS_STORPORT_NOTIFICATION_QUERY_TICK_COUNT ||
        !((context->storport_find_adapter_active &&
           device_extension ==
               context->storport_find_adapter_device_extension) ||
          (context->storport_adapter_extension &&
           device_extension == context->storport_adapter_extension)) ||
        context->current_irql > 2U || !argument_address ||
        !driver_compat_x64_guest_range_accessible(
            guest, argument_address, sizeof(tick_count),
            DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;

    tick_count = syscall0(SYS_CLOCK_TICKS);
    if (driver_compat_x64_guest_copy_to(
            guest, argument_address, &tick_count,
            sizeof(tick_count)) != 0)
        return -1;
    *return_value = 0U;
    return 0;
}

/* Build one trusted SG element for the exact DMA aperture installed by the
 * runner for this SRB. The list is guest-owned and remains live until the
 * module consumes RequestComplete, when the module frees it. */
static int shim_storport_get_scatter_gather_list(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    os_windows_srb_view_t srb;
    uint8_t list[WINDOWS_STORPORT_SG_LIST_SIZE] = {0};
    uint64_t device_extension, srb_address, list_address;
    uint64_t data_buffer;
    uint32_t data_length;
    uint32_t data_guest_access;
    int allocated = 0;

    if (!guest || !return_value || !context) return -1;
    *return_value = 0U;
    device_extension = guest->gpr[DRIVER_COMPAT_X64_RCX];
    srb_address = guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (device_extension != context->storport_adapter_extension ||
        !context->storport_request_active ||
        context->storport_request_completed ||
        srb_address != context->storport_active_srb ||
        !context->storport_request_data_length ||
        !context->storport_request_data_guest ||
        !context->storport_request_data_iova ||
        !context->dma_page_quota ||
        os_windows_srb_read(guest, srb_address, &srb, 0) != 0 ||
        !(context->storport.srb_type_flags &
          (srb.extended ?
               WINDOWS_STORPORT_SRB_TYPE_FLAG_STORAGE_REQUEST_BLOCK :
               WINDOWS_STORPORT_SRB_TYPE_FLAG_SCSI_REQUEST_BLOCK)))
        return -1;

    data_length = srb.transfer_length;
    data_buffer = srb.data_buffer;
    data_guest_access = os_windows_srb_data_guest_access(srb.flags);
    int buffer_mapped = os_windows_srb_scsi_buffer_mapped(
        context->storport.map_buffers, srb.cdb);
    if (!data_length ||
        data_length != context->storport_request_data_length ||
        !data_guest_access ||
        data_buffer != (buffer_mapped
            ? context->storport_request_data_guest : 0U) ||
        context->storport_request_data_iova > UINT64_MAX - data_length ||
        !driver_compat_x64_guest_range_accessible(
            guest, context->storport_request_data_guest, data_length,
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        ((data_guest_access & DRIVER_COMPAT_X64_MEMORY_WRITE) &&
         !driver_compat_x64_guest_range_accessible(
             guest, context->storport_request_data_guest, data_length,
             DRIVER_COMPAT_X64_MEMORY_WRITE)))
        return -1;

    list_address = context->storport_request_sg_list;
    if (!list_address) {
        if (driver_compat_x64_guest_heap_alloc(
                guest, sizeof(list), &list_address) != 0)
            return 0;
        allocated = 1;
    } else if (!driver_compat_x64_guest_range_accessible(
                   guest, list_address, sizeof(list),
                   DRIVER_COMPAT_X64_MEMORY_WRITE)) {
        return -1;
    }

    /* x64 STOR_SCATTER_GATHER_LIST has a 16-byte header followed by a
     * 24-byte element: PHYSICAL_ADDRESS, ULONG length, ULONG_PTR reserved. */
    write_u32(list, 1U);
    write_u64(list + 16U, context->storport_request_data_iova);
    write_u32(list + 24U, data_length);
    if (driver_compat_x64_guest_copy_to(
            guest, list_address, list, sizeof(list)) != 0) {
        if (allocated)
            (void)driver_compat_x64_guest_heap_free(guest, list_address);
        return -1;
    }
    context->storport_request_sg_list = list_address;
    *return_value = list_address;
    return 0;
}

static void windows_storport_dma_capture(
    driver_compat_windows_driver_context_t *context, uint64_t guest_base,
    uint64_t host_base, uint64_t requested_size,
    const driver_dma_buffer_t *buffer, uint32_t region_installed) {
    if (!context || !buffer || buffer->object_cap >= CAP_HANDLE_LIMIT) return;
    context->uncached_extension =
        (driver_compat_windows_dma_allocation_t){
            .guest_base = guest_base,
            .host_base = host_base,
            .iova = buffer->iova,
            .requested_size = requested_size,
            .pages = buffer->pages,
            .object_cap = buffer->object_cap,
            .active = 1U,
            .cpu_mapped = buffer->cpu_mapped,
            .dma_mapped = buffer->dma_mapped,
            .region_installed = region_installed,
        };
    context->dma_active_pages = (uint32_t)buffer->pages;
}

static int shim_storport_get_uncached_extension(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    driver_compat_windows_dma_allocation_t *allocation;
    driver_dma_buffer_t buffer = DRIVER_DMA_BUFFER_INITIALIZER;
    kernel_device_info_t device = {0};
    uint8_t config[WINDOWS_STORPORT_PORT_CONFIGURATION_INFORMATION_SIZE];
    uint64_t device_extension, config_address, requested_argument;
    uint64_t requested_size, pages, alignment_pages, host_base, guest_base;
    uint32_t address_bits;
    volatile uint8_t *host_bytes;

    if (!guest || !return_value || !context) return -1;
    *return_value = 0;
    if (!context->dma_page_quota ||
        context->dma_broker_cap_handle >= CAP_HANDLE_LIMIT ||
        context->device_cap_handle >= CAP_HANDLE_LIMIT)
        return 0;

    device_extension = guest->gpr[DRIVER_COMPAT_X64_RCX];
    config_address = guest->gpr[DRIVER_COMPAT_X64_RDX];
    requested_argument = guest->gpr[DRIVER_COMPAT_X64_R8];
    if (!context->storport_find_adapter_active ||
        device_extension != context->storport_find_adapter_device_extension ||
        config_address != context->storport_find_adapter_config_information ||
        context->current_irql || context->spinlock_depth ||
        context->irql_depth || requested_argument > UINT32_MAX)
        return -1;
    requested_size = requested_argument;
    if (!requested_size ||
        requested_size > (uint64_t)context->dma_page_quota *
                             DRIVER_DMA_PAGE_SIZE)
        return 0;

    allocation = &context->uncached_extension;
    if (allocation->active) {
        if (requested_size <= allocation->requested_size &&
            allocation->region_installed)
            *return_value = allocation->guest_base;
        return 0;
    }
    if (!driver_compat_x64_guest_range_accessible(
            guest, config_address, sizeof(config),
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(
            guest, config_address, config, sizeof(config)) != 0 ||
        read_u32(config) != sizeof(config))
        return -1;

    uint32_t access_range_count = read_u32(
        config + WINDOWS_STORPORT_CONFIG_ACCESS_RANGE_COUNT_OFFSET);
    uint64_t access_ranges = read_u64(
        config + WINDOWS_STORPORT_CONFIG_ACCESS_RANGES_OFFSET);
    if (read_u32(config + 8U) != WINDOWS_INTERFACE_TYPE_PCI ||
        !config[WINDOWS_STORPORT_CONFIG_SCATTER_GATHER_OFFSET] ||
        !config[WINDOWS_STORPORT_CONFIG_MASTER_OFFSET] ||
        !read_u32(config + WINDOWS_STORPORT_CONFIG_MAX_TRANSFER_OFFSET) ||
        !read_u32(config + WINDOWS_STORPORT_CONFIG_PHYSICAL_BREAKS_OFFSET) ||
        !access_range_count || access_range_count > 6U ||
        access_range_count != context->storport.number_of_access_ranges ||
        !access_ranges ||
        !driver_compat_x64_guest_range_accessible(
            guest, access_ranges, (uint64_t)access_range_count * 16U,
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_pci_get_info(context->device_cap_handle, &device) != 0)
        return 0;
    if (read_u32(config + 4U) != device.bus) return 0;

    pages = (requested_size + DRIVER_DMA_PAGE_SIZE - 1U) /
            DRIVER_DMA_PAGE_SIZE;
    alignment_pages = 1U;
    while (alignment_pages < pages) alignment_pages <<= 1U;
    if (alignment_pages > context->dma_page_quota ||
        alignment_pages > DRIVER_COMPAT_WINDOWS_DMA_MAX_PAGES)
        return 0;

    address_bits = context->dma_address_bits;
    if (config[WINDOWS_STORPORT_CONFIG_DMA32_OFFSET] ||
        !(config[WINDOWS_STORPORT_CONFIG_ADDRESS_64_OFFSET] &
          WINDOWS_STORPORT_MINIPORT_DMA64_MASK))
        address_bits = 32U;

    host_base = DRIVER_COMPAT_WINDOWS_DMA_HOST_BASE;
    guest_base = DRIVER_COMPAT_WINDOWS_DMA_GUEST_BASE;
    if (driver_dma_buffer_create_direction_ex(
            context->dma_broker_cap_handle, context->device_cap_handle,
            host_base, alignment_pages, alignment_pages, 0U,
            alignment_pages, MEMOBJ_MAP_WRITE, DRIVER_DMA_BIDIRECTIONAL,
            (uint8_t)address_bits, &buffer) != 0) {
        if (buffer.object_cap != UINT64_MAX &&
            driver_dma_buffer_destroy(context->device_cap_handle,
                                      &buffer) != 0) {
            windows_storport_dma_capture(context, guest_base, host_base,
                                         requested_size, &buffer, 0U);
            return -1;
        }
        return 0;
    }

    host_bytes = (volatile uint8_t *)(uintptr_t)host_base;
    for (uint64_t i = 0; i < alignment_pages * DRIVER_DMA_PAGE_SIZE; ++i)
        host_bytes[i] = 0U;
    if (driver_compat_x64_dma_region_install(
            (driver_compat_x64_instance_t *)(uintptr_t)guest, guest_base,
            buffer.iova,
            alignment_pages * DRIVER_DMA_PAGE_SIZE, host_bytes,
            DRIVER_COMPAT_X64_MEMORY_READ |
                DRIVER_COMPAT_X64_MEMORY_WRITE) != 0) {
        if (driver_dma_buffer_destroy(context->device_cap_handle,
                                      &buffer) != 0) {
            windows_storport_dma_capture(context, guest_base, host_base,
                                         requested_size, &buffer, 0U);
            return -1;
        }
        return 0;
    }

    windows_storport_dma_capture(context, guest_base, host_base,
                                 requested_size, &buffer, 1U);
    driver_compat_x64_instance_t *mutable_guest =
        (driver_compat_x64_instance_t *)(uintptr_t)guest;
    if (!mutable_guest->debug_dma_write_watch_guest_address &&
        requested_size >= 0x30U && buffer.iova <= UINT64_MAX - 0x28U) {
        /* AHCI command slot 1's CTBA is command-list base + 0x20 + 8.
         * Watch the guest VA and corresponding IOVA without exposing host
         * pointers to the driver guest. */
        mutable_guest->debug_dma_write_watch_guest_address =
            guest_base + 0x28U;
        mutable_guest->debug_dma_write_watch_iova =
            buffer.iova + 0x28U;
        mutable_guest->debug_dma_write_watch_count = 0U;
        (void)syscall2(SYS_DEBUG_U64,
            (uint64_t)"StorAHCI slot1 CTBA watch guest VA",
            mutable_guest->debug_dma_write_watch_guest_address);
        (void)syscall2(SYS_DEBUG_U64,
            (uint64_t)"StorAHCI slot1 CTBA watch guest IOVA",
            mutable_guest->debug_dma_write_watch_iova);
    }
    *return_value = guest_base;
    return 0;
}

static int shim_storport_get_physical_address(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t virtual_address, length_address;
    uint32_t mapped_length = 0U;
    if (!guest || !return_value || !context) return -1;
    *return_value = 0U;
    virtual_address = guest->gpr[DRIVER_COMPAT_X64_R8];
    length_address = guest->gpr[DRIVER_COMPAT_X64_R9];
    uint32_t trace_request_data = OS_STORAHCI_VERBOSE_TRACE && (
        (virtual_address == 0x77F00U &&
         guest->gpr[DRIVER_COMPAT_X64_RDX] != 0U) ||
        (context->storport_request_extension_size &&
         virtual_address >= context->storport_request_extension_guest &&
         virtual_address - context->storport_request_extension_guest <
             context->storport_request_extension_size));
    if (OS_STORAHCI_VERBOSE_TRACE) {
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"Storport GetPhysicalAddress virtual address",
                       virtual_address);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"Storport GetPhysicalAddress SRB",
                       guest->gpr[DRIVER_COMPAT_X64_RDX]);
    }
    if (trace_request_data) {
        (void)syscall2(SYS_DEBUG_U64,
            (uint64_t)"Storport GPA trace request active",
            context->storport_request_active);
        (void)syscall2(SYS_DEBUG_U64,
            (uint64_t)"Storport GPA trace request completed",
            context->storport_request_completed);
        (void)syscall2(SYS_DEBUG_U64,
            (uint64_t)"Storport GPA trace active SRB",
            context->storport_active_srb);
        (void)syscall2(SYS_DEBUG_U64,
            (uint64_t)"Storport GPA trace data guest",
            context->storport_request_data_guest);
        (void)syscall2(SYS_DEBUG_U64,
            (uint64_t)"Storport GPA trace data IOVA",
            context->storport_request_data_iova);
        (void)syscall2(SYS_DEBUG_U64,
            (uint64_t)"Storport GPA trace data length",
            context->storport_request_data_length);
        (void)syscall2(SYS_DEBUG_U64,
            (uint64_t)"Storport GPA trace extension guest",
            context->storport_request_extension_guest);
        (void)syscall2(SYS_DEBUG_U64,
            (uint64_t)"Storport GPA trace extension IOVA",
            context->storport_request_extension_iova);
        (void)syscall2(SYS_DEBUG_U64,
            (uint64_t)"Storport GPA trace extension size",
            context->storport_request_extension_size);
        (void)syscall2(SYS_DEBUG_U64,
            (uint64_t)"Storport GPA trace device extension",
            guest->gpr[DRIVER_COMPAT_X64_RCX]);
        (void)syscall2(SYS_DEBUG_U64,
            (uint64_t)"Storport GPA trace adapter extension",
            context->storport_adapter_extension);
        (void)syscall2(SYS_DEBUG_U64,
            (uint64_t)"Storport GPA trace readable",
            driver_compat_x64_guest_range_accessible(
                guest, virtual_address, 1U, DRIVER_COMPAT_X64_MEMORY_READ));
        (void)syscall2(SYS_DEBUG_U64,
            (uint64_t)"Storport GPA trace writable",
            driver_compat_x64_guest_range_accessible(
                guest, virtual_address, 1U, DRIVER_COMPAT_X64_MEMORY_WRITE));
        (void)syscall2(SYS_DEBUG_U64,
            (uint64_t)"Storport GPA trace length pointer",
            length_address);
        (void)syscall2(SYS_DEBUG_U64,
            (uint64_t)"Storport GPA trace length writable",
            driver_compat_x64_guest_range_accessible(
                guest, length_address, sizeof(mapped_length),
                DRIVER_COMPAT_X64_MEMORY_WRITE));
    }
    if (context->storport_request_active &&
        !context->storport_request_completed &&
        guest->gpr[DRIVER_COMPAT_X64_RCX] ==
            context->storport_adapter_extension)
        context->storport_request_physical_address_used |= 1U;
    if (!length_address ||
        !driver_compat_x64_guest_range_accessible(
            guest, length_address, sizeof(mapped_length),
            DRIVER_COMPAT_X64_MEMORY_WRITE)) {
        if (trace_request_data)
            (void)syscall2(SYS_DEBUG_U64,
                (uint64_t)"Storport GPA trace failed length precondition", 1U);
        return -1;
    }
    if (driver_compat_x64_guest_copy_to(
            guest, length_address, &mapped_length,
            sizeof(mapped_length)) != 0) {
        if (trace_request_data)
            (void)syscall2(SYS_DEBUG_U64,
                (uint64_t)"Storport GPA trace failed length clear", 1U);
        return -1;
    }

    /* Storport gives each active SRB a private MiniportContext/SrbExtension.
     * The runner backs only that exact range with its own device-visible
     * MemoryObject; never translate an arbitrary guest-heap address. */
    if (guest->gpr[DRIVER_COMPAT_X64_RCX] ==
            context->storport_adapter_extension &&
        context->storport_request_active &&
        !context->storport_request_completed &&
        guest->gpr[DRIVER_COMPAT_X64_RDX] == context->storport_active_srb &&
        context->storport_request_extension_guest &&
        context->storport_request_extension_iova &&
        context->storport_request_extension_size &&
        virtual_address >= context->storport_request_extension_guest) {
        uint64_t offset = virtual_address -
                          context->storport_request_extension_guest;
        if (offset < context->storport_request_extension_size &&
            offset <= UINT64_MAX -
                context->storport_request_extension_iova &&
            driver_compat_x64_guest_range_accessible(
                guest, virtual_address, 1U,
                DRIVER_COMPAT_X64_MEMORY_READ) &&
            driver_compat_x64_guest_range_accessible(
                guest, virtual_address, 1U,
                DRIVER_COMPAT_X64_MEMORY_WRITE)) {
            mapped_length = context->storport_request_extension_size -
                            (uint32_t)offset;
            if (driver_compat_x64_guest_copy_to(
                    guest, length_address, &mapped_length,
                    sizeof(mapped_length)) != 0)
                return -1;
            *return_value =
                context->storport_request_extension_iova + offset;
            context->storport_request_physical_address_used |= 4U;
            if (trace_request_data) {
                (void)syscall2(SYS_DEBUG_U64,
                    (uint64_t)"Storport GPA trace extension returned",
                    *return_value);
                (void)syscall2(SYS_DEBUG_U64,
                    (uint64_t)"Storport GPA trace extension mapped length",
                    mapped_length);
            }
            return 0;
        }
    }

    /* Data buffers are granted per SRB by the trusted runner. Map only the
     * exact active SRB's guest buffer aperture; an arbitrary guest pointer or
     * another request must never inherit this device's IOVA authority. */
    if (guest->gpr[DRIVER_COMPAT_X64_RCX] ==
            context->storport_adapter_extension &&
        context->storport_request_active &&
        !context->storport_request_completed &&
        guest->gpr[DRIVER_COMPAT_X64_RDX] == context->storport_active_srb &&
        context->storport_request_data_guest &&
        context->storport_request_data_iova &&
        context->storport_request_data_length &&
        virtual_address >= context->storport_request_data_guest) {
        uint64_t offset = virtual_address -
                          context->storport_request_data_guest;
        if (offset < context->storport_request_data_length &&
            offset <= UINT64_MAX - context->storport_request_data_iova &&
            driver_compat_x64_guest_range_accessible(
                guest, virtual_address, 1U,
                DRIVER_COMPAT_X64_MEMORY_READ) &&
            driver_compat_x64_guest_range_accessible(
                guest, virtual_address, 1U,
                DRIVER_COMPAT_X64_MEMORY_WRITE)) {
            mapped_length = context->storport_request_data_length -
                            (uint32_t)offset;
            if (driver_compat_x64_guest_copy_to(
                    guest, length_address, &mapped_length,
                    sizeof(mapped_length)) != 0)
                return -1;
            *return_value = context->storport_request_data_iova + offset;
            context->storport_request_physical_address_used |= 2U;
            if (trace_request_data) {
                (void)syscall2(SYS_DEBUG_U64,
                    (uint64_t)"Storport GPA trace request returned",
                    *return_value);
                (void)syscall2(SYS_DEBUG_U64,
                    (uint64_t)"Storport GPA trace request mapped length",
                    mapped_length);
            }
            return 0;
        }
    }
    if (trace_request_data)
        (void)syscall2(SYS_DEBUG_U64,
            (uint64_t)"Storport GPA trace request mapping rejected", 1U);

    const driver_compat_windows_dma_allocation_t *allocation =
        &context->uncached_extension;
    uint64_t device_extension = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint32_t valid_device_extension = device_extension &&
        (device_extension == context->storport_adapter_extension ||
        (context->storport_find_adapter_active &&
         device_extension == context->storport_find_adapter_device_extension));
    const driver_compat_windows_dma_allocation_t *arena = &context->storport_dma_arena;
    if (!guest->gpr[DRIVER_COMPAT_X64_RDX] && valid_device_extension &&
        arena->active && arena->region_installed && virtual_address >= arena->guest_base) {
        uint64_t offset = virtual_address - arena->guest_base;
        for (uint32_t i = 0U; i < DRIVER_COMPAT_WINDOWS_STORPORT_DMA_BLOCK_MAX; ++i) {
            const driver_compat_windows_storport_dma_block_t *b = &context->storport_dma_blocks[i];
            if (!b->active || offset < b->offset || offset - b->offset >= b->size) continue;
            mapped_length = (uint32_t)(b->size - (offset - b->offset));
            if (driver_compat_x64_guest_copy_to(guest, length_address,
                    &mapped_length, sizeof(mapped_length)) != 0) return -1;
            *return_value = arena->iova + offset;
            return 0;
        }
    }
    if (guest->gpr[DRIVER_COMPAT_X64_RDX] ||
        !valid_device_extension ||
        !allocation->active ||
        !allocation->region_installed ||
        virtual_address < allocation->guest_base)
        return 0;
    uint64_t offset = virtual_address - allocation->guest_base;
    if (offset >= allocation->requested_size ||
        offset > UINT64_MAX - allocation->iova ||
        !driver_compat_x64_guest_range_accessible(
            guest, virtual_address, 1U, DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_range_accessible(
            guest, virtual_address, 1U, DRIVER_COMPAT_X64_MEMORY_WRITE))
        return 0;
    mapped_length = (uint32_t)(allocation->requested_size - offset);
    if (driver_compat_x64_guest_copy_to(
            guest, length_address, &mapped_length,
            sizeof(mapped_length)) != 0)
        return -1;
    *return_value = allocation->iova + offset;
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"Storport common-buffer physical address",
                   *return_value);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"Storport common-buffer mapped length",
                   mapped_length);
    return 0;
}

static int storport_callback_valid(
    const driver_compat_x64_instance_t *guest, uint64_t callback) {
    return !callback ||
           (callback <= UINT32_MAX &&
            driver_compat_x64_is_verified_entry(guest, callback));
}

static int shim_storport_initialize(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    windows_guest_driver_object_prefix_t driver_prefix;
    uint8_t registry_path[16];
    uint8_t init_data[WINDOWS_STORPORT_HW_INITIALIZATION_DATA_SIZE];
    uint8_t size_prefix[sizeof(uint32_t)];
    uint64_t driver_object, registry_path_address, init_data_address;
    uint64_t miniport_context;
    uint16_t registry_length, registry_maximum_length;
    uint64_t registry_buffer;
    uint16_t vendor_id_length, device_id_length;
    uint64_t vendor_id, device_id;
    uint32_t adapter_interface_type;
    driver_compat_windows_storport_registration_t registration = {0};

    if (!guest || !return_value || !context) return -1;
    storport_last_diagnostic =
        (driver_compat_windows_storport_diagnostic_t){0};
    context->storport_registration_error = 0U;
    *return_value = WINDOWS_STATUS_INVALID_PARAMETER;
    driver_object = guest->gpr[DRIVER_COMPAT_X64_RCX];
    registry_path_address = guest->gpr[DRIVER_COMPAT_X64_RDX];
    init_data_address = guest->gpr[DRIVER_COMPAT_X64_R8];
    miniport_context = guest->gpr[DRIVER_COMPAT_X64_R9];

    if (!context->driver_object || driver_object != context->driver_object ||
        context->storport.registered || !registry_path_address ||
        !init_data_address || (init_data_address & 7U) ||
        read_guest_driver_prefix(guest, driver_object, &driver_prefix) != 0 ||
        driver_prefix.type != WINDOWS_IO_TYPE_DRIVER ||
        driver_prefix.size != WINDOWS_DRIVER_OBJECT_SIZE ||
        !driver_compat_x64_guest_range_accessible(
            guest, registry_path_address, sizeof(registry_path),
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(
            guest, registry_path_address, registry_path,
            sizeof(registry_path)) != 0 ||
        !driver_compat_x64_guest_range_accessible(
            guest, init_data_address, sizeof(size_prefix),
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(
            guest, init_data_address, size_prefix, sizeof(size_prefix)) != 0)
        return -1;

    uint32_t init_data_size = read_u32(size_prefix);
    if (init_data_size != WINDOWS_STORPORT_HW_INITIALIZATION_DATA_LEGACY_SIZE &&
        init_data_size != WINDOWS_STORPORT_HW_INITIALIZATION_DATA_SIZE) {
        context->storport_registration_error = 1U;
        return 0;
    }
    if (!driver_compat_x64_guest_range_accessible(
            guest, init_data_address, init_data_size,
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(
            guest, init_data_address, init_data, init_data_size) != 0)
        return -1;

    registry_length = read_u16(registry_path);
    registry_maximum_length = read_u16(registry_path + 2U);
    registry_buffer = read_u64(registry_path + 8U);
    if ((registry_length & 1U) || (registry_maximum_length & 1U) ||
        registry_length > registry_maximum_length ||
        (registry_length && !registry_buffer) ||
        (registry_length &&
         !driver_compat_x64_guest_range_accessible(
             guest, registry_buffer, registry_length,
             DRIVER_COMPAT_X64_MEMORY_READ)))
        return -1;

    adapter_interface_type = read_u32(init_data + 4U);
    if (adapter_interface_type != WINDOWS_INTERFACE_TYPE_PCI ||
        read_u64(init_data + WINDOWS_STORPORT_RESERVED_OFFSET) != 0U ||
        read_u16(init_data + WINDOWS_STORPORT_PORT_VERSION_FLAGS_OFFSET) !=
            0U) {
        context->storport_registration_error = 2U;
        return 0;
    }

    /* MapBuffers is an enum (0..2), not a BOOLEAN. Modern miniports use
     * STOR_MAP_NON_READ_WRITE_BUFFERS (2); the remaining five fields are
     * BOOLEANs. */
    if (init_data[WINDOWS_STORPORT_BOOLEAN_FIELDS_OFFSET] >
        WINDOWS_STORPORT_MAP_BUFFERS_MAX) {
        context->storport_registration_error = 3U;
        return 0;
    }
    for (uint32_t i = 1U; i < 6U; ++i)
        if (init_data[WINDOWS_STORPORT_BOOLEAN_FIELDS_OFFSET + i] > 1U) {
            context->storport_registration_error = 3U;
            return 0;
        }

    vendor_id_length = read_u16(
        init_data + WINDOWS_STORPORT_VENDOR_ID_LENGTH_OFFSET);
    vendor_id = read_u64(init_data + WINDOWS_STORPORT_VENDOR_ID_OFFSET);
    device_id_length = read_u16(
        init_data + WINDOWS_STORPORT_DEVICE_ID_LENGTH_OFFSET);
    device_id = read_u64(init_data + WINDOWS_STORPORT_DEVICE_ID_OFFSET);
    if (vendor_id_length > WINDOWS_STORPORT_ID_LENGTH_MAX ||
        device_id_length > WINDOWS_STORPORT_ID_LENGTH_MAX ||
        (vendor_id_length &&
         (!vendor_id || !driver_compat_x64_guest_range_accessible(
             guest, vendor_id, vendor_id_length,
             DRIVER_COMPAT_X64_MEMORY_READ))) ||
        (device_id_length &&
         (!device_id || !driver_compat_x64_guest_range_accessible(
             guest, device_id, device_id_length,
             DRIVER_COMPAT_X64_MEMORY_READ))))
    {
        context->storport_registration_error = 4U;
        return 0;
    }

    registration.hw_initialize = read_u64(
        init_data + WINDOWS_STORPORT_HW_INITIALIZE_OFFSET);
    registration.hw_start_io = read_u64(
        init_data + WINDOWS_STORPORT_HW_START_IO_OFFSET);
    registration.hw_interrupt = read_u64(
        init_data + WINDOWS_STORPORT_HW_INTERRUPT_OFFSET);
    registration.hw_find_adapter = read_u64(
        init_data + WINDOWS_STORPORT_HW_FIND_ADAPTER_OFFSET);
    registration.hw_reset_bus = read_u64(
        init_data + WINDOWS_STORPORT_HW_RESET_BUS_OFFSET);
    registration.hw_dma_started = read_u64(
        init_data + WINDOWS_STORPORT_HW_DMA_STARTED_OFFSET);
    registration.hw_adapter_state = read_u64(
        init_data + WINDOWS_STORPORT_HW_ADAPTER_STATE_OFFSET);
    registration.device_extension_size = read_u32(
        init_data + WINDOWS_STORPORT_DEVICE_EXTENSION_SIZE_OFFSET);
    registration.specific_lu_extension_size = read_u32(
        init_data + WINDOWS_STORPORT_SPECIFIC_LU_EXTENSION_SIZE_OFFSET);
    registration.srb_extension_size = read_u32(
        init_data + WINDOWS_STORPORT_SRB_EXTENSION_SIZE_OFFSET);
    registration.number_of_access_ranges = read_u32(
        init_data + WINDOWS_STORPORT_NUMBER_OF_ACCESS_RANGES_OFFSET);
    registration.map_buffers =
        init_data[WINDOWS_STORPORT_BOOLEAN_FIELDS_OFFSET];
    registration.need_physical_addresses =
        init_data[WINDOWS_STORPORT_BOOLEAN_FIELDS_OFFSET + 1U];
    registration.tagged_queuing =
        init_data[WINDOWS_STORPORT_BOOLEAN_FIELDS_OFFSET + 2U];
    registration.auto_request_sense =
        init_data[WINDOWS_STORPORT_BOOLEAN_FIELDS_OFFSET + 3U];
    registration.multiple_request_per_lu =
        init_data[WINDOWS_STORPORT_BOOLEAN_FIELDS_OFFSET + 4U];
    registration.receive_event =
        init_data[WINDOWS_STORPORT_BOOLEAN_FIELDS_OFFSET + 5U];
    /* STOR_MAP_ALL_BUFFERS (1) is obsolete and has the exact
     * STOR_MAP_NON_READ_WRITE_BUFFERS (2) behavior. Store the effective mode
     * consumed by the isolated runner. */
    if (registration.map_buffers == 1U)
        registration.map_buffers = 2U;
    registration.hw_adapter_control = read_u64(
        init_data + WINDOWS_STORPORT_HW_ADAPTER_CONTROL_OFFSET);
    registration.initialization_data_size = init_data_size;
    registration.port_version_flags = read_u16(
        init_data + WINDOWS_STORPORT_PORT_VERSION_FLAGS_OFFSET);
    if (init_data_size == WINDOWS_STORPORT_HW_INITIALIZATION_DATA_SIZE) {
        registration.hw_build_io = read_u64(
            init_data + WINDOWS_STORPORT_HW_BUILD_IO_OFFSET);
        registration.hw_free_adapter_resources = read_u64(
            init_data + WINDOWS_STORPORT_HW_FREE_ADAPTER_RESOURCES_OFFSET);
        registration.hw_process_service_request = read_u64(
            init_data +
            WINDOWS_STORPORT_HW_PROCESS_SERVICE_REQUEST_OFFSET);
        registration.hw_complete_service_irp = read_u64(
            init_data + WINDOWS_STORPORT_HW_COMPLETE_SERVICE_IRP_OFFSET);
        registration.hw_initialize_tracing = read_u64(
            init_data + WINDOWS_STORPORT_HW_INITIALIZE_TRACING_OFFSET);
        registration.hw_cleanup_tracing = read_u64(
            init_data + WINDOWS_STORPORT_HW_CLEANUP_TRACING_OFFSET);
        registration.hw_tracing_enabled = read_u64(
            init_data + WINDOWS_STORPORT_HW_TRACING_ENABLED_OFFSET);
        registration.feature_support = read_u32(
            init_data + WINDOWS_STORPORT_FEATURE_SUPPORT_OFFSET);
        registration.srb_type_flags = read_u32(
            init_data + WINDOWS_STORPORT_SRB_TYPE_FLAGS_OFFSET);
        registration.address_type_flags = read_u32(
            init_data + WINDOWS_STORPORT_ADDRESS_TYPE_FLAGS_OFFSET);
        registration.reserved1 = read_u32(
            init_data + WINDOWS_STORPORT_RESERVED1_OFFSET);
        registration.hw_unit_control = read_u64(
            init_data + WINDOWS_STORPORT_HW_UNIT_CONTROL_OFFSET);
    } else {
        /* The legacy prefix predates the type mask and therefore describes
         * the original SCSI_REQUEST_BLOCK contract. */
        registration.srb_type_flags =
            WINDOWS_STORPORT_SRB_TYPE_FLAG_SCSI_REQUEST_BLOCK;
    }
    registration.miniport_context = miniport_context;
    registration.adapter_interface_type = adapter_interface_type;
    registration.registered = 1U;

    if (!registration.hw_initialize || !registration.hw_start_io ||
        !registration.hw_find_adapter ||
        !storport_callback_valid(guest, registration.hw_initialize) ||
        !storport_callback_valid(guest, registration.hw_start_io) ||
        !storport_callback_valid(guest, registration.hw_interrupt) ||
        !storport_callback_valid(guest, registration.hw_find_adapter) ||
        !storport_callback_valid(guest, registration.hw_reset_bus) ||
        !storport_callback_valid(guest, registration.hw_dma_started) ||
        !storport_callback_valid(guest, registration.hw_adapter_state) ||
        !storport_callback_valid(guest, registration.hw_adapter_control) ||
        !storport_callback_valid(guest, registration.hw_build_io) ||
        !storport_callback_valid(
            guest, registration.hw_free_adapter_resources) ||
        !storport_callback_valid(
            guest, registration.hw_process_service_request) ||
        !storport_callback_valid(
            guest, registration.hw_complete_service_irp) ||
        !storport_callback_valid(
            guest, registration.hw_initialize_tracing) ||
        !storport_callback_valid(guest, registration.hw_cleanup_tracing) ||
        !storport_callback_valid(guest, registration.hw_tracing_enabled) ||
        !storport_callback_valid(guest, registration.hw_unit_control) ||
        (miniport_context &&
         !driver_compat_x64_guest_range_accessible(
             guest, miniport_context, 1U, DRIVER_COMPAT_X64_MEMORY_READ)))
        return -1;

    if (!windows_storport_registration_valid(&registration)) {
        context->storport_registration_error = 6U;
        storport_last_diagnostic.registration_failure_reason =
            windows_storport_registration_failure_reason(&registration);
        storport_last_diagnostic.registration_feature_support =
            registration.feature_support;
        storport_last_diagnostic.registration_srb_type_flags =
            registration.srb_type_flags;
        storport_last_diagnostic.registration_address_type_flags =
            registration.address_type_flags;
        storport_last_diagnostic.registration_device_extension_size =
            registration.device_extension_size;
        storport_last_diagnostic.registration_lu_extension_size =
            registration.specific_lu_extension_size;
        storport_last_diagnostic.registration_srb_extension_size =
            registration.srb_extension_size;
        storport_last_diagnostic.registration_access_range_count =
            registration.number_of_access_ranges;
        storport_last_diagnostic.registration_map_buffers_flags =
            registration.map_buffers;
        storport_last_diagnostic.registration_boolean_flags =
            (uint32_t)registration.need_physical_addresses |
            ((uint32_t)registration.tagged_queuing << 4U) |
            ((uint32_t)registration.auto_request_sense << 8U) |
            ((uint32_t)registration.multiple_request_per_lu << 12U) |
            ((uint32_t)registration.receive_event << 16U);
        return 0;
    }
    context->storport = registration;
    *return_value = WINDOWS_STATUS_SUCCESS;
    return 0;
}

static const driver_compat_windows_shim_export_t nt_io_device_exports[] = {
    {"RtlInitUnicodeString", sizeof("RtlInitUnicodeString") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_INIT_UNICODE_STRING,
     shim_rtl_init_unicode_string},
    {"RtlInitUnicodeStringEx", sizeof("RtlInitUnicodeStringEx") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_INIT_UNICODE_STRING_EX,
     shim_rtl_init_unicode_string},
    {"RtlCopyUnicodeString", sizeof("RtlCopyUnicodeString") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_COPY_UNICODE_STRING,
     shim_rtl_copy_unicode_string},
    {"RtlAppendUnicodeStringToString",
     sizeof("RtlAppendUnicodeStringToString") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_APPEND_UNICODE_STRING,
     shim_rtl_append_unicode_string},
    {"RtlCompareMemory", sizeof("RtlCompareMemory") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_COMPARE_MEMORY,
     shim_rtl_compare_memory},
    {"RtlCopyMemory", sizeof("RtlCopyMemory") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_COPY_MEMORY, shim_rtl_copy_memory},
    {"RtlMoveMemory", sizeof("RtlMoveMemory") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_MOVE_MEMORY, shim_rtl_copy_memory},
    {"RtlFillMemory", sizeof("RtlFillMemory") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_FILL_MEMORY, shim_rtl_fill_memory},
    {"RtlZeroMemory", sizeof("RtlZeroMemory") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_ZERO_MEMORY, shim_rtl_zero_memory},
    {"RtlGetVersion", sizeof("RtlGetVersion") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_GET_VERSION, shim_rtl_get_version},
    {"RtlRecordFeatureUsage", sizeof("RtlRecordFeatureUsage") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_RECORD_FEATURE_USAGE,
     shim_rtl_feature_usage_noop},
    {"RtlUnregisterFeatureConfigurationChangeNotification",
     sizeof("RtlUnregisterFeatureConfigurationChangeNotification") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_UNREGISTER_FEATURE_CONFIG_NOTIFICATION,
     shim_rtl_feature_usage_noop},
    {"RtlUnregisterFeatureUsageProvider",
     sizeof("RtlUnregisterFeatureUsageProvider") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_UNREGISTER_FEATURE_USAGE_PROVIDER,
     shim_rtl_feature_usage_noop},
    {"RtlQueryFeatureConfigurationChangeStamp",
     sizeof("RtlQueryFeatureConfigurationChangeStamp") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_QUERY_FEATURE_CONFIG_CHANGE_STAMP,
     shim_rtl_query_feature_configuration_change_stamp},
    {"RtlArmFeatureUsageProviderFlushNotification",
     sizeof("RtlArmFeatureUsageProviderFlushNotification") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_ARM_FEATURE_USAGE_FLUSH,
     shim_rtl_feature_usage_noop},
    {"RtlQueryFeatureConfiguration",
     sizeof("RtlQueryFeatureConfiguration") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_QUERY_FEATURE_CONFIGURATION,
     shim_rtl_feature_configuration_unsupported},
    {"RtlRegisterFeatureConfigurationChangeNotification",
     sizeof("RtlRegisterFeatureConfigurationChangeNotification") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_REGISTER_FEATURE_CONFIG_NOTIFICATION,
     shim_rtl_feature_configuration_unsupported},
    {"RtlRegisterFeatureUsageProvider",
     sizeof("RtlRegisterFeatureUsageProvider") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_REGISTER_FEATURE_USAGE_PROVIDER,
     shim_rtl_feature_configuration_unsupported},
    {"RtlNotifyFeatureUsage", sizeof("RtlNotifyFeatureUsage") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_NOTIFY_FEATURE_USAGE,
     shim_rtl_notify_feature_usage},
    {"ExAllocatePool2", sizeof("ExAllocatePool2") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_EX_ALLOCATE_POOL2,
     shim_ex_allocate_pool2},
    {"ExAllocatePoolWithTag", sizeof("ExAllocatePoolWithTag") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_EX_ALLOCATE_POOL_WITH_TAG,
     shim_ex_allocate_pool_with_tag},
    {"ExFreePoolWithTag", sizeof("ExFreePoolWithTag") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_EX_FREE_POOL_WITH_TAG,
     shim_ex_free_pool_with_tag},
    {"ExFreePool", sizeof("ExFreePool") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_EX_FREE_POOL, shim_ex_free_pool},
    {"ExAllocatePool", sizeof("ExAllocatePool") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_EX_ALLOCATE_POOL, shim_ex_allocate_pool},
    {"IoCreateDevice", sizeof("IoCreateDevice") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_CREATE_DEVICE, shim_io_create_device},
    {"IoDeleteDevice", sizeof("IoDeleteDevice") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_DELETE_DEVICE, shim_io_delete_device},
    {"IoCreateSymbolicLink", sizeof("IoCreateSymbolicLink") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_CREATE_SYMBOLIC_LINK,
     shim_io_create_symbolic_link},
    {"IoDeleteSymbolicLink", sizeof("IoDeleteSymbolicLink") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_DELETE_SYMBOLIC_LINK,
     shim_io_delete_symbolic_link},
    {"KeBugCheckEx", sizeof("KeBugCheckEx") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_BUG_CHECK_EX, shim_ke_bug_check_ex},
    {"__C_specific_handler", sizeof("__C_specific_handler") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_C_SPECIFIC_HANDLER,
     shim_c_specific_handler},
    {"ZwOpenKey", sizeof("ZwOpenKey") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_ZW_OPEN_KEY, shim_zw_open_key},
    {"ZwQueryValueKey", sizeof("ZwQueryValueKey") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_ZW_QUERY_VALUE_KEY,
     shim_zw_query_value_key},
    {"ZwClose", sizeof("ZwClose") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_ZW_CLOSE, shim_zw_close},
    {"EtwRegister", sizeof("EtwRegister") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_ETW_REGISTER, shim_etw_register},
    {"EtwUnregister", sizeof("EtwUnregister") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_ETW_UNREGISTER, shim_etw_unregister},
    {"EtwWriteTransfer", sizeof("EtwWriteTransfer") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_ETW_WRITE_TRANSFER,
     shim_etw_write_transfer},
    {"EtwSetInformation", sizeof("EtwSetInformation") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_ETW_SET_INFORMATION,
     shim_etw_set_information},
    {"MmGetSystemRoutineAddress",
     sizeof("MmGetSystemRoutineAddress") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_MM_GET_SYSTEM_ROUTINE_ADDRESS,
     shim_mm_get_system_routine_address},
    {"DbgPrintEx", sizeof("DbgPrintEx") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_DBG_PRINT_EX, shim_dbg_print_ex},
    {"KeEnterCriticalRegion", sizeof("KeEnterCriticalRegion") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_ENTER_CRITICAL_REGION,
     shim_ke_enter_critical_region},
    {"KeLeaveCriticalRegion", sizeof("KeLeaveCriticalRegion") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_LEAVE_CRITICAL_REGION,
     shim_ke_leave_critical_region},
    {"RtlFreeUnicodeString",
     sizeof("RtlFreeUnicodeString") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_FREE_UNICODE_STRING,
     shim_rtl_free_unicode_string},
    {"RtlInitAnsiString",
     sizeof("RtlInitAnsiString") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_INIT_ANSI_STRING,
     shim_rtl_init_ansi_string},
    {"_vsnwprintf", sizeof("_vsnwprintf") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_VSNWPRINTF, shim_vsnwprintf},
    {"IoAttachDeviceToDeviceStack",
     sizeof("IoAttachDeviceToDeviceStack") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_ATTACH_DEVICE_TO_DEVICE_STACK,
     shim_io_attach_device_to_device_stack},
    {"IoDetachDevice", sizeof("IoDetachDevice") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_DETACH_DEVICE,
     shim_io_detach_device},
    {"IoGetAttachedDeviceReference",
     sizeof("IoGetAttachedDeviceReference") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_GET_ATTACHED_DEVICE_REFERENCE,
     shim_io_get_attached_device_reference},
    {"IoAllocateIrp", sizeof("IoAllocateIrp") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_ALLOCATE_IRP, shim_io_allocate_irp},
    {"IoFreeIrp", sizeof("IoFreeIrp") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_FREE_IRP, shim_io_free_irp},
    {"ObfDereferenceObject", sizeof("ObfDereferenceObject") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_OBF_DEREFERENCE_OBJECT,
     shim_obf_dereference_object},
    {"IoCallDriver", sizeof("IoCallDriver") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_CALL_DRIVER, shim_io_call_driver},
    {"IofCallDriver", sizeof("IofCallDriver") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IOF_CALL_DRIVER, shim_io_call_driver},
    {"IoForwardIrpSynchronously", sizeof("IoForwardIrpSynchronously") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_FORWARD_IRP_SYNCHRONOUS,
     shim_io_forward_irp_synchronously},
    {"PoCallDriver", sizeof("PoCallDriver") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_PO_CALL_DRIVER, shim_po_call_driver},
    {"PoStartNextPowerIrp", sizeof("PoStartNextPowerIrp") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_PO_START_NEXT_POWER_IRP,
     shim_po_start_next_power_irp},
    {"IofCompleteRequest", sizeof("IofCompleteRequest") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IOF_COMPLETE_REQUEST,
     shim_io_complete_request},
    {"MmMapIoSpace", sizeof("MmMapIoSpace") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_MM_MAP_IO_SPACE, shim_mm_map_io_space},
    {"MmUnmapIoSpace", sizeof("MmUnmapIoSpace") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_MM_UNMAP_IO_SPACE, shim_mm_unmap_io_space},
    {"KeInitializeSpinLock", sizeof("KeInitializeSpinLock") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_INITIALIZE_SPIN_LOCK,
     shim_ke_initialize_spin_lock},
    {"KeAcquireSpinLock", sizeof("KeAcquireSpinLock") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_ACQUIRE_SPIN_LOCK,
     shim_ke_acquire_spin_lock},
    {"KeReleaseSpinLock", sizeof("KeReleaseSpinLock") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_RELEASE_SPIN_LOCK,
     shim_ke_release_spin_lock},
    {"KeAcquireSpinLockAtDpcLevel",
     sizeof("KeAcquireSpinLockAtDpcLevel") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_ACQUIRE_SPIN_LOCK_AT_DPC_LEVEL,
     shim_ke_acquire_spin_lock_at_dpc_level},
    {"KeReleaseSpinLockFromDpcLevel",
     sizeof("KeReleaseSpinLockFromDpcLevel") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_RELEASE_SPIN_LOCK_FROM_DPC_LEVEL,
     shim_ke_release_spin_lock_from_dpc_level},
    {"KeAcquireSpinLockRaiseToDpc",
     sizeof("KeAcquireSpinLockRaiseToDpc") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_ACQUIRE_SPIN_LOCK_RAISE_TO_DPC,
     shim_ke_acquire_spin_lock_raise_to_dpc},
    {"KeTryToAcquireSpinLockAtDpcLevel",
     sizeof("KeTryToAcquireSpinLockAtDpcLevel") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_TRY_TO_ACQUIRE_SPIN_LOCK_AT_DPC_LEVEL,
     shim_ke_try_to_acquire_spin_lock_at_dpc_level},
    {"KeRaiseIrql", sizeof("KeRaiseIrql") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_RAISE_IRQL, shim_ke_raise_irql},
    {"KeLowerIrql", sizeof("KeLowerIrql") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_LOWER_IRQL, shim_ke_lower_irql},
    {"KeRaiseIrqlToDpcLevel", sizeof("KeRaiseIrqlToDpcLevel") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_RAISE_IRQL_TO_DPC_LEVEL,
     shim_ke_raise_irql_to_dpc_level},
    {"KeGetCurrentIrql", sizeof("KeGetCurrentIrql") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_GET_CURRENT_IRQL,
     shim_ke_get_current_irql},
    {"KeInitializeDpc", sizeof("KeInitializeDpc") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_INITIALIZE_DPC,
     shim_ke_initialize_dpc},
    {"KeInsertQueueDpc", sizeof("KeInsertQueueDpc") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_INSERT_QUEUE_DPC,
     shim_ke_insert_queue_dpc},
    {"KeRemoveQueueDpc", sizeof("KeRemoveQueueDpc") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_REMOVE_QUEUE_DPC,
     shim_ke_remove_queue_dpc},
    {"KeQuerySystemTime", sizeof("KeQuerySystemTime") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_QUERY_SYSTEM_TIME,
     shim_query_system_time},
    {"KeQueryTickCount", sizeof("KeQueryTickCount") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_QUERY_TICK_COUNT,
     shim_ke_query_tick_count},
    {"KeQueryTimeIncrement", sizeof("KeQueryTimeIncrement") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_QUERY_TIME_INCREMENT,
     shim_ke_query_time_increment},
    {"KeQueryInterruptTime", sizeof("KeQueryInterruptTime") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_QUERY_INTERRUPT_TIME,
     shim_ke_query_interrupt_time},
    {"KeInitializeEvent", sizeof("KeInitializeEvent") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_INITIALIZE_EVENT,
     shim_ke_initialize_event},
    {"KeSetEvent", sizeof("KeSetEvent") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_SET_EVENT, shim_ke_set_event},
    {"KeClearEvent", sizeof("KeClearEvent") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_CLEAR_EVENT, shim_ke_clear_event},
    {"KeWaitForSingleObject", sizeof("KeWaitForSingleObject") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_WAIT_FOR_SINGLE_OBJECT,
     shim_ke_wait_for_single_object},
    {"IoInitializeRemoveLockEx", sizeof("IoInitializeRemoveLockEx") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_INITIALIZE_REMOVE_LOCK_EX,
     shim_io_initialize_remove_lock_ex},
    {"IoAcquireRemoveLockEx", sizeof("IoAcquireRemoveLockEx") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_ACQUIRE_REMOVE_LOCK_EX,
     shim_io_acquire_remove_lock_ex},
    {"IoReleaseRemoveLockEx", sizeof("IoReleaseRemoveLockEx") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_RELEASE_REMOVE_LOCK_EX,
     shim_io_release_remove_lock_ex},
    {"IoReleaseRemoveLockAndWaitEx",
     sizeof("IoReleaseRemoveLockAndWaitEx") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_RELEASE_REMOVE_LOCK_AND_WAIT_EX,
     shim_io_release_remove_lock_and_wait_ex},
    {"KeInitializeMutex", sizeof("KeInitializeMutex") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_INITIALIZE_MUTEX,
     shim_ke_initialize_mutex},
    {"KeReleaseMutex", sizeof("KeReleaseMutex") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_KE_RELEASE_MUTEX, shim_ke_release_mutex},
    {"MmPageEntireDriver", sizeof("MmPageEntireDriver") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_MM_PAGE_ENTIRE_DRIVER,
     shim_mm_page_entire_driver},
    {"RtlLengthSid", sizeof("RtlLengthSid") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_LENGTH_SID, shim_rtl_length_sid},
    {"RtlCreateSecurityDescriptor",
     sizeof("RtlCreateSecurityDescriptor") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_CREATE_SECURITY_DESCRIPTOR,
     shim_rtl_create_security_descriptor},
    {"RtlSetOwnerSecurityDescriptor",
     sizeof("RtlSetOwnerSecurityDescriptor") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_SET_OWNER_SECURITY_DESCRIPTOR,
     shim_rtl_set_owner_security_descriptor},
    {"RtlSetGroupSecurityDescriptor",
     sizeof("RtlSetGroupSecurityDescriptor") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_SET_GROUP_SECURITY_DESCRIPTOR,
     shim_rtl_set_group_security_descriptor},
    {"RtlSetDaclSecurityDescriptor",
     sizeof("RtlSetDaclSecurityDescriptor") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_SET_DACL_SECURITY_DESCRIPTOR,
     shim_rtl_set_dacl_security_descriptor},
    {"RtlSetSaclSecurityDescriptor",
     sizeof("RtlSetSaclSecurityDescriptor") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_SET_SACL_SECURITY_DESCRIPTOR,
     shim_rtl_set_sacl_security_descriptor},
    {"RtlCreateAcl", sizeof("RtlCreateAcl") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_CREATE_ACL, shim_rtl_create_acl},
    {"RtlAddAccessAllowedAce", sizeof("RtlAddAccessAllowedAce") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_ADD_ACCESS_ALLOWED_ACE,
     shim_rtl_add_access_allowed_ace},
    {"RtlAddMandatoryAce", sizeof("RtlAddMandatoryAce") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_RTL_ADD_MANDATORY_ACE,
     shim_rtl_add_mandatory_ace},
    {"ObSetSecurityObjectByPointer",
     sizeof("ObSetSecurityObjectByPointer") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_OB_SET_SECURITY_OBJECT_BY_POINTER,
     shim_ob_set_security_object_by_pointer},
    {"SeExports", sizeof("SeExports") - 1U,
     DRIVER_COMPAT_WINDOWS_SE_EXPORTS_DATA_SHIM_ID,
     shim_se_exports_data_unreachable},
    {"IoAllocateWorkItem", sizeof("IoAllocateWorkItem") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_ALLOCATE_WORK_ITEM,
     shim_io_allocate_work_item},
    {"IoFreeWorkItem", sizeof("IoFreeWorkItem") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_FREE_WORK_ITEM,
     shim_io_free_work_item},
    {"IoQueueWorkItem", sizeof("IoQueueWorkItem") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_QUEUE_WORK_ITEM,
     shim_io_queue_work_item},
    {"IoSizeofWorkItem", sizeof("IoSizeofWorkItem") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_SIZEOF_WORK_ITEM,
     shim_io_sizeof_work_item},
    {"IoInitializeWorkItem", sizeof("IoInitializeWorkItem") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_INITIALIZE_WORK_ITEM,
     shim_io_initialize_work_item},
    {"IoUninitializeWorkItem", sizeof("IoUninitializeWorkItem") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_UNINITIALIZE_WORK_ITEM,
     shim_io_uninitialize_work_item},
    {"IoQueueWorkItemEx", sizeof("IoQueueWorkItemEx") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_QUEUE_WORK_ITEM_EX,
     shim_io_queue_work_item_ex},
    {"ExQueueWorkItem", sizeof("ExQueueWorkItem") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_EX_QUEUE_WORK_ITEM,
     shim_ex_queue_work_item},
    {"IoAllocateMdl", sizeof("IoAllocateMdl") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_ALLOCATE_MDL,
     shim_io_allocate_mdl},
    {"IoFreeMdl", sizeof("IoFreeMdl") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_FREE_MDL,
     shim_io_free_mdl},
    {"MmBuildMdlForNonPagedPool", sizeof("MmBuildMdlForNonPagedPool") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_MM_BUILD_MDL_FOR_NONPAGED_POOL,
     shim_mm_build_mdl_for_nonpaged_pool},
    {"MmMapLockedPagesSpecifyCache",
     sizeof("MmMapLockedPagesSpecifyCache") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_MM_MAP_LOCKED_PAGES_SPECIFY_CACHE,
     shim_mm_map_locked_pages_specify_cache},
    {"MmUnmapLockedPages", sizeof("MmUnmapLockedPages") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_MM_UNMAP_LOCKED_PAGES,
     shim_mm_unmap_locked_pages},
};

/* Only profile entries with an explicitly reviewed no-op/failure-shaped
 * result use this fallback. It is not a general Storport implementation. */
static int shim_storport_unsupported(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)guest;
    (void)operation_context;
    if (!return_value) return -1;
    *return_value = 0U;
    return 0;
}

static int shim_storport_pause(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    if (context && context->read_clock_ticks)
        context->storport_clock_ticks = context->read_clock_ticks();
    if (!guest || !return_value || !context ||
        guest->gpr[DRIVER_COMPAT_X64_RDX] > UINT32_MAX ||
        driver_compat_windows_storport_pause(
            context, guest->gpr[DRIVER_COMPAT_X64_RCX],
            (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RDX],
            context->storport_clock_ticks, 100U) != 0)
        return -1;
    *return_value = 1U; /* BOOLEAN: adapter admission is now paused. */
    return 0;
}

static int shim_storport_resume(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    if (!guest || !return_value || !context ||
        driver_compat_windows_storport_resume(
            context, guest->gpr[DRIVER_COMPAT_X64_RCX]) != 0)
        return -1;
    *return_value = 1U; /* BOOLEAN success, matching StorPortResume ABI. */
    return 0;
}

static const driver_compat_windows_shim_export_t storport_exports[] = {
    {"StorPortInitialize", sizeof("StorPortInitialize") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_INITIALIZE,
     shim_storport_initialize},
    {"StorPortGetBusData", sizeof("StorPortGetBusData") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_GET_BUS_DATA,
     shim_storport_get_bus_data},
    {"StorPortGetDeviceBase", sizeof("StorPortGetDeviceBase") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_GET_DEVICE_BASE,
     shim_storport_get_device_base},
    {"StorPortFreeDeviceBase", sizeof("StorPortFreeDeviceBase") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_FREE_DEVICE_BASE,
     shim_storport_free_device_base},
    {"StorPortStallExecution", sizeof("StorPortStallExecution") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_STALL_EXECUTION,
     shim_storport_stall_execution},
    {"StorPortQuerySystemTime", sizeof("StorPortQuerySystemTime") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_QUERY_SYSTEM_TIME,
     shim_query_system_time},
    {"StorPortDeviceBusy", sizeof("StorPortDeviceBusy") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_DEVICE_BUSY,
     shim_storport_unsupported},
    {"StorPortSetDeviceQueueDepth",
     sizeof("StorPortSetDeviceQueueDepth") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_SET_DEVICE_QUEUE_DEPTH,
     shim_storport_unsupported},
    {"StorPortGetScatterGatherList",
     sizeof("StorPortGetScatterGatherList") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_GET_SCATTER_GATHER_LIST,
     shim_storport_get_scatter_gather_list},
    {"StorPortGetUncachedExtension",
     sizeof("StorPortGetUncachedExtension") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_GET_UNCACHED_EXTENSION,
     shim_storport_get_uncached_extension},
    {"StorPortGetPhysicalAddress",
     sizeof("StorPortGetPhysicalAddress") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_GET_PHYSICAL_ADDRESS,
     shim_storport_get_physical_address},
    {"StorPortAllocateRegistryBuffer",
     sizeof("StorPortAllocateRegistryBuffer") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_ALLOCATE_REGISTRY_BUFFER,
     shim_storport_allocate_registry_buffer},
    {"StorPortFreeRegistryBuffer",
     sizeof("StorPortFreeRegistryBuffer") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_FREE_REGISTRY_BUFFER,
     shim_storport_free_registry_buffer},
    {"StorPortRegistryRead", sizeof("StorPortRegistryRead") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_REGISTRY_READ,
     shim_storport_registry_read},
    {"StorPortExtendedFunction", sizeof("StorPortExtendedFunction") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_EXTENDED_FUNCTION,
     shim_storport_extended_function},
    {"StorPortNotification", sizeof("StorPortNotification") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_NOTIFICATION,
     shim_storport_notification},
    {"StorPortPause", sizeof("StorPortPause") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_PAUSE,
     shim_storport_pause},
    {"StorPortResume", sizeof("StorPortResume") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_RESUME,
     shim_storport_resume},
};

static const driver_compat_windows_shim_module_profile_t
    nt_io_device_modules[] = {
        {
            .name = "storport.sys",
            .name_length = sizeof("storport.sys") - 1U,
            .exports = storport_exports,
            .export_count =
                sizeof(storport_exports) / sizeof(storport_exports[0]),
        },
    };

static const driver_compat_windows_shim_profile_t profiles[] = {
    {
        .struct_size = sizeof(driver_compat_windows_shim_profile_t),
        .abi_version = DRIVER_COMPAT_WINDOWS_SHIM_ABI_VERSION,
        .profile_id = DRIVER_COMPAT_WINDOWS_PROFILE_MINIMAL_RTL,
        .exports = minimal_rtl_exports,
        .export_count =
            sizeof(minimal_rtl_exports) / sizeof(minimal_rtl_exports[0]),
    },
    {
        .struct_size = sizeof(driver_compat_windows_shim_profile_t),
        .abi_version = DRIVER_COMPAT_WINDOWS_SHIM_ABI_VERSION,
        .profile_id = DRIVER_COMPAT_WINDOWS_PROFILE_NT_POOL_V1,
        .exports = nt_pool_exports,
        .export_count = sizeof(nt_pool_exports) / sizeof(nt_pool_exports[0]),
    },
    {
        .struct_size = sizeof(driver_compat_windows_shim_profile_t),
        .abi_version = DRIVER_COMPAT_WINDOWS_SHIM_ABI_VERSION,
        .profile_id = DRIVER_COMPAT_WINDOWS_PROFILE_NT_BASE_V1,
        .exports = nt_base_exports,
        .export_count = sizeof(nt_base_exports) / sizeof(nt_base_exports[0]),
    },
    {
        .struct_size = sizeof(driver_compat_windows_shim_profile_t),
        .abi_version = DRIVER_COMPAT_WINDOWS_SHIM_ABI_VERSION,
        .profile_id =
            DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2,
        .exports = nt_io_device_exports,
        .export_count = sizeof(nt_io_device_exports) /
                        sizeof(nt_io_device_exports[0]),
        .nt_major_version = DRIVER_COMPAT_WINDOWS_NT_IO_DEVICE_MAJOR,
        .nt_minor_version = DRIVER_COMPAT_WINDOWS_NT_IO_DEVICE_MINOR,
        .nt_build_number = DRIVER_COMPAT_WINDOWS_NT_IO_DEVICE_BUILD,
        .nt_update_revision = DRIVER_COMPAT_WINDOWS_NT_IO_DEVICE_REVISION,
        .modules = nt_io_device_modules,
        .module_count = sizeof(nt_io_device_modules) /
                        sizeof(nt_io_device_modules[0]),
    },
};

static const driver_compat_windows_shim_profile_t *find_profile(
    uint64_t profile_id) {
    for (uint32_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); ++i) {
        if (profiles[i].profile_id == profile_id) return &profiles[i];
    }
    return 0;
}

static int profile_target_version_valid(
    const driver_compat_windows_shim_profile_t *profile) {
    if (!profile) return 0;
    if (profile->profile_id ==
        DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) {
        return profile->nt_major_version ==
                   DRIVER_COMPAT_WINDOWS_NT_IO_DEVICE_MAJOR &&
               profile->nt_minor_version ==
                   DRIVER_COMPAT_WINDOWS_NT_IO_DEVICE_MINOR &&
               profile->nt_build_number ==
                   DRIVER_COMPAT_WINDOWS_NT_IO_DEVICE_BUILD &&
               profile->nt_update_revision ==
                   DRIVER_COMPAT_WINDOWS_NT_IO_DEVICE_REVISION;
    }
    return !profile->nt_major_version && !profile->nt_minor_version &&
           !profile->nt_build_number && !profile->nt_update_revision;
}

static int shim_export_valid(
    const driver_compat_windows_shim_export_t *export) {
    if (!export || !export->name || !export->name_length ||
        export->name_length > 255U || !export->shim_id ||
        !export->handler || export->name[export->name_length] != '\0')
        return 0;
    for (uint32_t i = 0; i < export->name_length; ++i) {
        uint8_t c = (uint8_t)export->name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_'))
            return 0;
    }
    return 1;
}

int driver_compat_windows_shim_binding_validate(
    const driver_compat_windows_shim_binding_t *binding) {
    const driver_compat_windows_shim_profile_t *registered;
    if (!binding || binding->struct_size != sizeof(*binding) ||
        binding->abi_version != DRIVER_COMPAT_WINDOWS_SHIM_ABI_VERSION ||
        !binding->profile_id ||
        !(registered = find_profile(binding->profile_id)) ||
        registered != binding->profile ||
        binding->profile->struct_size != sizeof(*binding->profile) ||
        binding->profile->abi_version != DRIVER_COMPAT_WINDOWS_SHIM_ABI_VERSION ||
        !profile_target_version_valid(binding->profile) ||
        !binding->profile->exports || !binding->profile->export_count ||
        binding->profile->export_count > DRIVER_COMPAT_WINDOWS_SHIM_EXPORT_MAX ||
        binding->profile->module_count > DRIVER_COMPAT_WINDOWS_SHIM_MODULE_MAX ||
        ((binding->profile->module_count != 0U) !=
         (binding->profile->modules != 0)))
        return 0;
    for (uint32_t i = 0; i < binding->profile->export_count; ++i) {
        const driver_compat_windows_shim_export_t *export =
            &binding->profile->exports[i];
        if (!shim_export_valid(export)) return 0;
        for (uint32_t j = 0; j < i; ++j) {
            const driver_compat_windows_shim_export_t *prior =
                &binding->profile->exports[j];
            if (prior->shim_id == export->shim_id ||
                (prior->name_length == export->name_length &&
                 name_matches_length(prior->name, export->name,
                                     export->name_length)))
                return 0;
        }
    }
    for (uint32_t i = 0; i < binding->profile->module_count; ++i) {
        const driver_compat_windows_shim_module_profile_t *module =
            &binding->profile->modules[i];
        if (!profile_module_name_valid(module) || !module->exports ||
            !module->export_count ||
            module->export_count > DRIVER_COMPAT_WINDOWS_SHIM_EXPORT_MAX)
            return 0;
        for (uint32_t prior_module_index = 0;
             prior_module_index < i; ++prior_module_index) {
            const driver_compat_windows_shim_module_profile_t *prior_module =
                &binding->profile->modules[prior_module_index];
            if (name_matches(module->name, prior_module->name, 1)) return 0;
        }
        for (uint32_t j = 0; j < module->export_count; ++j) {
            const driver_compat_windows_shim_export_t *export =
                &module->exports[j];
            if (!shim_export_valid(export)) return 0;
            for (uint32_t k = 0; k < binding->profile->export_count; ++k) {
                if (binding->profile->exports[k].shim_id == export->shim_id)
                    return 0;
            }
            for (uint32_t prior_module_index = 0;
                 prior_module_index <= i; ++prior_module_index) {
                const driver_compat_windows_shim_module_profile_t *prior_module =
                    &binding->profile->modules[prior_module_index];
                uint32_t prior_export_count = prior_module_index == i
                    ? j : prior_module->export_count;
                for (uint32_t k = 0; k < prior_export_count; ++k) {
                    const driver_compat_windows_shim_export_t *prior =
                        &prior_module->exports[k];
                    if (prior->shim_id == export->shim_id ||
                        (prior_module_index == i &&
                         prior->name_length == export->name_length &&
                         name_matches_length(prior->name, export->name,
                                             export->name_length)))
                        return 0;
                }
            }
        }
    }
    return 1;
}

int driver_compat_windows_shim_binding_init(
    driver_compat_windows_shim_binding_t *binding, uint64_t profile_id) {
    const driver_compat_windows_shim_profile_t *profile =
        find_profile(profile_id);
    if (!binding || !profile) return -1;
    *binding = (driver_compat_windows_shim_binding_t){
        .struct_size = sizeof(*binding),
        .abi_version = DRIVER_COMPAT_WINDOWS_SHIM_ABI_VERSION,
        .profile_id = profile_id,
        .profile = profile,
    };
    return 0;
}

int driver_compat_windows_shim_binding_set_driver_context(
    driver_compat_windows_shim_binding_t *binding,
    driver_compat_windows_driver_context_t *driver_context) {
    if (!driver_compat_windows_shim_binding_validate(binding) ||
        !driver_context ||
        !windows_driver_context_valid(driver_context) ||
        binding->driver_context)
        return -1;
    binding->driver_context = driver_context;
    return 0;
}

int driver_compat_windows_shim_resolve(
    void *context, const char *module_name, const char *symbol_name,
    uint16_t ordinal, int by_ordinal, uint32_t *shim_id_out) {
    const driver_compat_windows_shim_binding_t *binding = context;
    const driver_compat_windows_shim_export_t *exports = 0;
    uint32_t export_count = 0;
    if (!driver_compat_windows_shim_binding_validate(binding) ||
        !symbol_name || by_ordinal || !shim_id_out)
        return -1;
    if (kernel_module_name(module_name)) {
        exports = binding->profile->exports;
        export_count = binding->profile->export_count;
    } else {
        const driver_compat_windows_shim_module_profile_t *module =
            find_module_profile(binding->profile, module_name);
        if (!module) return -1;
        exports = module->exports;
        export_count = module->export_count;
    }
    for (uint32_t i = 0; i < export_count; ++i) {
        const driver_compat_windows_shim_export_t *export = &exports[i];
        if (export->name && export->name_length && export->shim_id &&
            export->handler && name_matches_length(
                symbol_name, export->name, export->name_length)) {
            *shim_id_out = export->shim_id;
            return 0;
        }
    }
    (void)ordinal;
    return -1;
}

/* Keep topology calls and failed extended calls during discovery. The ring
 * survives intervening lock operations and is bounded independently of guest
 * call frequency. */
static void windows_trace_storport_query(
    driver_compat_windows_driver_context_t *driver,
    const driver_compat_x64_instance_t *guest, uint32_t shim_id,
    int result, uint64_t status) {
    if (!driver || !guest ||
        (!driver->storport_find_adapter_active &&
         !driver->storport_initialize_active &&
         !driver->storport_passive_initialize_active) ||
        shim_id != DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_EXTENDED_FUNCTION)
        return;
    uint64_t code = guest->gpr[DRIVER_COMPAT_X64_RCX];
    /* Capture performance negotiation during HwInitialize as well. Other
     * initialization calls must not evict these bounded diagnostics. */
    if (driver->storport_initialize_active &&
        !driver->storport_find_adapter_active &&
        !driver->storport_passive_initialize_active && code != 14U)
        return;
    if (code != 14U && driver->storport_passive_initialize_active &&
        !result && !(uint32_t)status)
        return;
    if (!(code >= 17U && code <= 23U) && code != 14U && code != 56U && code != 94U &&
        (result == 0 && (uint32_t)status == 0U))
        return;
    uint32_t index = driver->storport_query_trace_next;
    if (index >= DRIVER_COMPAT_WINDOWS_STORPORT_QUERY_TRACE_MAX) return;
    driver->storport_query_trace[index] = (driver_compat_windows_storport_query_trace_t){
        .function_code = code <= UINT32_MAX ? (uint32_t)code : UINT32_MAX,
        .status = result ? UINT32_MAX : (uint32_t)status,
        .argument1 = guest->gpr[DRIVER_COMPAT_X64_R8],
        .argument2 = guest->gpr[DRIVER_COMPAT_X64_R9],
    };
    if (code == 14U) {
        uint32_t header[3];
        if (driver_compat_x64_guest_copy_from(guest, guest->gpr[DRIVER_COMPAT_X64_R9],
                                               header, sizeof(header)) == 0)
            driver->storport_query_trace[index].value =
                ((uint64_t)header[0] << 32U) | header[2];
    }
    driver->storport_query_trace_next =
        (index + 1U) % DRIVER_COMPAT_WINDOWS_STORPORT_QUERY_TRACE_MAX;
    if (driver->storport_query_trace_count < DRIVER_COMPAT_WINDOWS_STORPORT_QUERY_TRACE_MAX)
        ++driver->storport_query_trace_count;
}

static int invoke_shim(void *context, uint32_t shim_id,
                       const driver_compat_x64_instance_t *guest,
                       uint64_t *return_value) {
    const driver_compat_windows_shim_binding_t *binding = context;
    hostcall_last_diagnostic.shim_id = shim_id;
    hostcall_last_diagnostic.handler_result = -1;
    hostcall_last_diagnostic.detail = WINDOWS_HOSTCALL_DETAIL_NONE;
    hostcall_last_diagnostic.argument1 = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RCX] : 0U;
    hostcall_last_diagnostic.argument2 = guest
        ? guest->gpr[DRIVER_COMPAT_X64_RDX] : 0U;
    hostcall_last_diagnostic.argument3 = guest
        ? guest->gpr[DRIVER_COMPAT_X64_R8] : 0U;
    hostcall_last_diagnostic.argument4 = guest
        ? guest->gpr[DRIVER_COMPAT_X64_R9] : 0U;
    hostcall_last_diagnostic.argument5 = 0U;
    if (guest)
        (void)windows_argument(guest, 4U,
                               &hostcall_last_diagnostic.argument5);
    if (binding && binding->driver_context) {
        const driver_compat_windows_driver_context_t *driver =
            binding->driver_context;
        hostcall_last_diagnostic.context_valid =
            (uint32_t)windows_driver_context_valid(driver);
        hostcall_last_diagnostic.current_irql = driver->current_irql;
        hostcall_last_diagnostic.irql_depth = driver->irql_depth;
        hostcall_last_diagnostic.spinlock_depth = driver->spinlock_depth;
        hostcall_last_diagnostic.storport_find_adapter_active =
            driver->storport_find_adapter_active;
        hostcall_last_diagnostic.storport_registered =
            driver->storport.registered;
        hostcall_last_diagnostic.find_adapter_device_extension =
            driver->storport_find_adapter_device_extension;
        hostcall_last_diagnostic.find_adapter_config =
            driver->storport_find_adapter_config_information;
        hostcall_last_diagnostic.registry_buffer =
            driver->storport_registry_buffer;
        hostcall_last_diagnostic.registry_buffer_size =
            driver->storport_registry_buffer_size;
        hostcall_last_diagnostic.adapter_extension =
            driver->storport_adapter_extension;
        hostcall_last_diagnostic.pool_allocation_count =
            driver->storport_pool_allocation_count;
        hostcall_last_diagnostic.pnp_started = driver->pnp_started;
        hostcall_last_diagnostic.storport_registration_valid =
            (uint32_t)windows_storport_registration_valid(
                &driver->storport);
        hostcall_last_diagnostic.dpc_table_valid =
            (uint32_t)windows_dpc_table_valid(driver);
        hostcall_last_diagnostic.dma_page_quota = driver->dma_page_quota;
        hostcall_last_diagnostic.dma_active_pages = driver->dma_active_pages;
        hostcall_last_diagnostic.storport_adapter_extension =
            driver->storport_adapter_extension;
        hostcall_last_diagnostic.driver_object = driver->driver_object;
        hostcall_last_diagnostic.bus_driver_object =
            driver->bus_driver_object;
        hostcall_last_diagnostic.physical_device_object =
            driver->physical_device_object;
        hostcall_last_diagnostic.attached_device_object =
            driver->attached_device_object;
        hostcall_last_diagnostic.uncached_active =
            driver->uncached_extension.active;
        hostcall_last_diagnostic.uncached_cpu_mapped =
            driver->uncached_extension.cpu_mapped;
        hostcall_last_diagnostic.uncached_dma_mapped =
            driver->uncached_extension.dma_mapped;
        hostcall_last_diagnostic.uncached_region_installed =
            driver->uncached_extension.region_installed;
        hostcall_last_diagnostic.uncached_guest_base =
            driver->uncached_extension.guest_base;
        hostcall_last_diagnostic.uncached_host_base =
            driver->uncached_extension.host_base;
        hostcall_last_diagnostic.uncached_iova =
            driver->uncached_extension.iova;
        hostcall_last_diagnostic.uncached_requested_size =
            driver->uncached_extension.requested_size;
        hostcall_last_diagnostic.uncached_pages =
            driver->uncached_extension.pages;
        hostcall_last_diagnostic.uncached_object_cap =
            driver->uncached_extension.object_cap;
        hostcall_last_diagnostic.dma_address_bits =
            driver->dma_address_bits;
        hostcall_last_diagnostic.dma_broker_cap_handle =
            driver->dma_broker_cap_handle;
        hostcall_last_diagnostic.device_cap_handle =
            driver->device_cap_handle;
    }
    if (!driver_compat_windows_shim_binding_validate(binding) ||
        !guest || !return_value ||
        guest->hostcall_profile_id != binding->profile_id)
        return -1;
    for (uint32_t i = 0; i < binding->profile->export_count; ++i) {
        const driver_compat_windows_shim_export_t *export =
            &binding->profile->exports[i];
        if (export->shim_id == shim_id && export->handler) {
            driver_compat_windows_shim_call_context_t call_context = {
                .magic = DRIVER_COMPAT_WINDOWS_SHIM_CALL_CONTEXT_MAGIC,
                .driver_context = binding->driver_context,
                .operation_context = binding->operation_context,
            };
            driver_compat_x64_instance_t *mutable_guest =
                (driver_compat_x64_instance_t *)(uintptr_t)guest;
            uint32_t previous_write_trace_hostcall =
                mutable_guest->debug_guest_write_trace_hostcall_id;
            mutable_guest->debug_guest_write_trace_hostcall_id = shim_id;
            int result = export->handler(guest, return_value, &call_context);
            windows_trace_storport_query(binding->driver_context, guest,
                                        shim_id, result, result ? 0U : *return_value);
            mutable_guest->debug_guest_write_trace_hostcall_id =
                previous_write_trace_hostcall;
            hostcall_last_diagnostic.handler_result = result;
            if (shim_id == DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_NOTIFICATION &&
                binding->driver_context && guest &&
                (binding->driver_context->storport_request_active ||
                 binding->driver_context->storport_find_adapter_active)) {
                driver_compat_windows_driver_context_t *driver =
                    binding->driver_context;
                uint32_t index = driver->storport_notification_trace_count;
                if (index <
                    DRIVER_COMPAT_WINDOWS_STORPORT_NOTIFICATION_TRACE_MAX) {
                    driver_compat_windows_storport_notification_trace_t *trace =
                        &driver->storport_notification_trace[index];
                    *trace = (driver_compat_windows_storport_notification_trace_t){
                        .guest_rip = guest->rip,
                        .device_extension =
                            guest->gpr[DRIVER_COMPAT_X64_RDX],
                        .argument1 = guest->gpr[DRIVER_COMPAT_X64_R8],
                        .argument2 = guest->gpr[DRIVER_COMPAT_X64_R9],
                        .notification_type =
                            guest->gpr[DRIVER_COMPAT_X64_RCX] <= UINT32_MAX
                                ? (uint32_t)guest->gpr[
                                      DRIVER_COMPAT_X64_RCX]
                                : UINT32_MAX,
                        .handler_result = result,
                    };
                    (void)windows_argument(guest, 4U, &trace->argument3);
                    (void)windows_argument(guest, 5U, &trace->argument4);
                    driver->storport_notification_trace_count = index + 1U;
                }
            }
            if (export->shim_id ==
                DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_EXTENDED_FUNCTION) {
                hostcall_last_diagnostic.extended_function_code =
                    guest->gpr[DRIVER_COMPAT_X64_RCX] <= UINT32_MAX
                        ? (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RCX]
                        : UINT32_MAX;
                hostcall_last_diagnostic.extended_function_status =
                    *return_value;
                hostcall_last_diagnostic.extended_function_detail =
                    hostcall_last_diagnostic.detail;
                hostcall_last_diagnostic.extended_function_argument =
                    guest->gpr[DRIVER_COMPAT_X64_R9];
                hostcall_last_diagnostic.extended_function_seen = 1U;
            }
            return result;
        }
    }
    for (uint32_t module_index = 0;
         module_index < binding->profile->module_count; ++module_index) {
        const driver_compat_windows_shim_module_profile_t *module =
            &binding->profile->modules[module_index];
        for (uint32_t i = 0; i < module->export_count; ++i) {
            const driver_compat_windows_shim_export_t *export =
                &module->exports[i];
            if (export->shim_id == shim_id && export->handler) {
                driver_compat_windows_shim_call_context_t call_context = {
                    .magic = DRIVER_COMPAT_WINDOWS_SHIM_CALL_CONTEXT_MAGIC,
                    .driver_context = binding->driver_context,
                    .operation_context = binding->operation_context,
                };
                driver_compat_x64_instance_t *mutable_guest =
                    (driver_compat_x64_instance_t *)(uintptr_t)guest;
                uint32_t previous_write_trace_hostcall =
                    mutable_guest->debug_guest_write_trace_hostcall_id;
                mutable_guest->debug_guest_write_trace_hostcall_id = shim_id;
                int result = export->handler(guest, return_value,
                                             &call_context);
                windows_trace_storport_query(binding->driver_context, guest,
                                            shim_id, result, result ? 0U : *return_value);
                mutable_guest->debug_guest_write_trace_hostcall_id =
                    previous_write_trace_hostcall;
                hostcall_last_diagnostic.handler_result = result;
                if (shim_id ==
                        DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_NOTIFICATION &&
                    binding->driver_context && guest &&
                    (binding->driver_context->storport_request_active ||
                     binding->driver_context->storport_find_adapter_active)) {
                    driver_compat_windows_driver_context_t *driver =
                        binding->driver_context;
                    uint32_t index =
                        driver->storport_notification_trace_count;
                    if (index <
                        DRIVER_COMPAT_WINDOWS_STORPORT_NOTIFICATION_TRACE_MAX) {
                        driver_compat_windows_storport_notification_trace_t *
                            trace = &driver->storport_notification_trace[index];
                        *trace =
                            (driver_compat_windows_storport_notification_trace_t){
                                .guest_rip = guest->rip,
                                .device_extension =
                                    guest->gpr[DRIVER_COMPAT_X64_RDX],
                                .argument1 =
                                    guest->gpr[DRIVER_COMPAT_X64_R8],
                                .argument2 =
                                    guest->gpr[DRIVER_COMPAT_X64_R9],
                                .notification_type =
                                    guest->gpr[DRIVER_COMPAT_X64_RCX] <=
                                            UINT32_MAX
                                        ? (uint32_t)guest->gpr[
                                              DRIVER_COMPAT_X64_RCX]
                                        : UINT32_MAX,
                                .handler_result = result,
                            };
                        (void)windows_argument(guest, 4U,
                                               &trace->argument3);
                        (void)windows_argument(guest, 5U,
                                               &trace->argument4);
                        driver->storport_notification_trace_count =
                            index + 1U;
                    }
                }
                if (export->shim_id ==
                    DRIVER_COMPAT_WINDOWS_SHIM_STORPORT_EXTENDED_FUNCTION) {
                    hostcall_last_diagnostic.extended_function_code =
                        guest->gpr[DRIVER_COMPAT_X64_RCX] <= UINT32_MAX
                            ? (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RCX]
                            : UINT32_MAX;
                    hostcall_last_diagnostic.extended_function_status =
                        *return_value;
                    hostcall_last_diagnostic.extended_function_detail =
                        hostcall_last_diagnostic.detail;
                    hostcall_last_diagnostic.extended_function_argument =
                        guest->gpr[DRIVER_COMPAT_X64_R9];
                    hostcall_last_diagnostic.extended_function_seen = 1U;
                }
                return result;
            }
        }
    }
    return -1;
}

int driver_compat_windows_shim_dispatch_hostcall(
    const driver_compat_windows_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance) {
    if (!driver_compat_windows_shim_binding_validate(binding) || !instance ||
        instance->hostcall_profile_id != binding->profile_id)
        return -1;
    return driver_compat_x64_dispatch_hostcall(
        instance, invoke_shim, (void *)binding);
}

