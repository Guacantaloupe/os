#include "driver_compat_windows_shims.h"

#include <stddef.h>

#include "../include/abi/syscall.h"
#include "driver_dma.h"
#include "driver_pci.h"

#define WINDOWS_SHIM_COPY_CHUNK 128U
#define WINDOWS_SHIM_MAX_UNICODE_BYTES 0xFFFEU
#define WINDOWS_SHIM_MEMORY_LIMIT (16U * 1024U * 1024U)
#define WINDOWS_OSVERSIONINFO_SIZE 0x114U
#define WINDOWS_OSVERSIONINFOEX_SIZE 0x11CU
#define WINDOWS_VER_PLATFORM_WIN32_NT 2U
#define WINDOWS_VER_NT_WORKSTATION 1U
#define WINDOWS_STORPORT_BUS_DATA_PCI_CONFIGURATION 5U
#define WINDOWS_STORPORT_NOTIFICATION_REQUEST_COMPLETE 0U
#define WINDOWS_STORPORT_NOTIFICATION_QUERY_TICK_COUNT 12U
#define WINDOWS_STORPORT_PCI_CONFIG_MAX_BYTES 256U
#define WINDOWS_STORPORT_SCSI_REQUEST_BLOCK_SIZE 0x58U
#define WINDOWS_STORPORT_SRB_DATA_TRANSFER_LENGTH_OFFSET 0x10U
#define WINDOWS_STORPORT_SRB_DATA_BUFFER_OFFSET 0x18U
#define WINDOWS_STORPORT_SG_LIST_SIZE 40U
#define WINDOWS_STORPORT_HW_INITIALIZATION_DATA_SIZE 0x80U
#define WINDOWS_STORPORT_PORT_CONFIGURATION_INFORMATION_SIZE 0x90U
#define WINDOWS_STORPORT_CONFIG_MASTER_OFFSET 0x52U
#define WINDOWS_STORPORT_CONFIG_SCATTER_GATHER_OFFSET 0x51U
#define WINDOWS_STORPORT_CONFIG_MAX_TRANSFER_OFFSET 0x18U
#define WINDOWS_STORPORT_CONFIG_PHYSICAL_BREAKS_OFFSET 0x1CU
#define WINDOWS_STORPORT_CONFIG_ADDRESS_64_OFFSET 0x8CU
#define WINDOWS_STORPORT_CONFIG_DMA32_OFFSET 0x57U
#define WINDOWS_STORPORT_SYSTEM_DMA64_SUPPORTED 0x80U
#define WINDOWS_STORPORT_MINIPORT_DMA64_MASK 0x07U
#define WINDOWS_STORPORT_CONFIG_ACCESS_RANGES_OFFSET 0x38U
#define WINDOWS_STORPORT_CONFIG_ACCESS_RANGE_COUNT_OFFSET 0x34U
#define WINDOWS_STORPORT_CONFIG_SRB_EXTENSION_SIZE_OFFSET 0x88U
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
#define WINDOWS_STORPORT_DEVICE_EXTENSION_MAX (1024U * 1024U)
#define WINDOWS_STORPORT_LU_EXTENSION_MAX (64U * 1024U)
#define WINDOWS_STORPORT_SRB_EXTENSION_MAX (64U * 1024U)
#define WINDOWS_STORPORT_ACCESS_RANGE_MAX 64U
#define WINDOWS_STORPORT_ID_LENGTH_MAX 64U
#define WINDOWS_STORPORT_REGISTRY_BUFFER_MAX (64U * 1024U)
#define WINDOWS_STORPORT_REGISTRY_VALUE_NAME_MAX 256U
#define WINDOWS_STATUS_SUCCESS 0x00000000U
#define WINDOWS_STATUS_PENDING 0x00000103U
#define WINDOWS_STATUS_INVALID_PARAMETER 0xC000000DU
#define WINDOWS_STATUS_INSUFFICIENT_RESOURCES 0xC000009AU
#define WINDOWS_STATUS_NOT_SUPPORTED 0xC00000BBU
#define WINDOWS_STATUS_BUFFER_TOO_SMALL 0xC0000023U
#define WINDOWS_STORPORT_STATUS_SUCCESS 0x00000000U
#define WINDOWS_STORPORT_STATUS_NOT_IMPLEMENTED 0xC1000002U
#define WINDOWS_STORPORT_STATUS_INVALID_IRQL 0xC1000003U
#define WINDOWS_STORPORT_STATUS_INVALID_PARAMETER 0xC1000006U
#define WINDOWS_STORPORT_STATUS_INSUFFICIENT_RESOURCES 0xC1000008U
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
#define WINDOWS_IRP_REQUESTOR_MODE_OFFSET 0x40U
#define WINDOWS_IRP_IO_STATUS_OFFSET 0x30U
#define WINDOWS_IRP_STACK_COUNT_OFFSET 0x42U
#define WINDOWS_IRP_CURRENT_LOCATION_OFFSET 0x43U
#define WINDOWS_IRP_SYSTEM_BUFFER_OFFSET 0x18U
#define WINDOWS_IRP_CURRENT_STACK_OFFSET 0xB8U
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
#define WINDOWS_IRP_MJ_DEVICE_CONTROL 0x0EU
#define WINDOWS_IRP_MJ_CLEANUP 0x12U
#define WINDOWS_IRP_MJ_PNP DRIVER_COMPAT_WINDOWS_MAJOR_PNP
#define WINDOWS_IRP_MN_START_DEVICE \
    DRIVER_COMPAT_WINDOWS_PNP_MINOR_START_DEVICE
#define WINDOWS_IOCTL_METHOD_MASK 0x03U
#define WINDOWS_IOCTL_METHOD_BUFFERED 0U
#define WINDOWS_IO_BUFFER_LIMIT (1024U * 1024U)
#define WINDOWS_DEVICE_OBJECT_PREFIX_SIZE 0x50U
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

static int windows_driver_context_valid(
    const driver_compat_windows_driver_context_t *context);
static driver_compat_windows_driver_context_t *windows_call_driver_context(
    void *operation_context);

static int windows_storport_registration_valid(
    const driver_compat_windows_storport_registration_t *registration) {
    if (!registration || registration->registered > 1U) return 0;
    if (!registration->registered) {
        return !registration->hw_initialize &&
               !registration->hw_start_io && !registration->hw_interrupt &&
               !registration->hw_find_adapter &&
               !registration->hw_reset_bus &&
               !registration->hw_dma_started &&
               !registration->hw_adapter_state &&
               !registration->hw_adapter_control &&
               !registration->miniport_context &&
               !registration->device_extension_size &&
               !registration->specific_lu_extension_size &&
               !registration->srb_extension_size &&
               !registration->number_of_access_ranges &&
               !registration->adapter_interface_type &&
               !registration->map_buffers &&
               !registration->need_physical_addresses &&
               !registration->tagged_queuing &&
               !registration->auto_request_sense &&
               !registration->multiple_request_per_lu &&
               !registration->receive_event &&
               !registration->reserved_flags[0] &&
               !registration->reserved_flags[1];
    }
    if (!registration->hw_initialize || !registration->hw_start_io ||
        !registration->hw_find_adapter ||
        registration->hw_initialize > UINT32_MAX ||
        registration->hw_start_io > UINT32_MAX ||
        registration->hw_find_adapter > UINT32_MAX ||
        registration->hw_interrupt > UINT32_MAX ||
        registration->hw_reset_bus > UINT32_MAX ||
        registration->hw_dma_started > UINT32_MAX ||
        registration->hw_adapter_state > UINT32_MAX ||
        registration->hw_adapter_control > UINT32_MAX ||
        registration->miniport_context > UINT32_MAX ||
        registration->adapter_interface_type != WINDOWS_INTERFACE_TYPE_PCI ||
        registration->device_extension_size >
            WINDOWS_STORPORT_DEVICE_EXTENSION_MAX ||
        registration->specific_lu_extension_size >
            WINDOWS_STORPORT_LU_EXTENSION_MAX ||
        registration->srb_extension_size >
            WINDOWS_STORPORT_SRB_EXTENSION_MAX ||
        registration->number_of_access_ranges >
            WINDOWS_STORPORT_ACCESS_RANGE_MAX ||
        registration->map_buffers > 1U ||
        registration->need_physical_addresses > 1U ||
        registration->tagged_queuing > 1U ||
        registration->auto_request_sense > 1U ||
        registration->multiple_request_per_lu > 1U ||
        registration->receive_event > 1U ||
        registration->reserved_flags[0] || registration->reserved_flags[1])
        return 0;
    return 1;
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

static int shim_ex_free_pool_with_tag(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    uint64_t address = guest->gpr[DRIVER_COMPAT_X64_RCX];
    uint64_t tag_argument = guest->gpr[DRIVER_COMPAT_X64_RDX];
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    *return_value = 0;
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
    if (!(uint32_t)tag_argument) return -1;
    return driver_compat_x64_guest_heap_free_tagged(
        guest, address, (uint32_t)tag_argument);
}

static int shim_ex_free_pool(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    uint64_t address = guest->gpr[DRIVER_COMPAT_X64_RCX];
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    *return_value = 0;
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
        context->device_cap_handle >= CAP_HANDLE_LIMIT ||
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
    if (driver_compat_x64_guest_heap_alloc_tagged(
            guest, sizeof(bus_object), WINDOWS_SYNTHETIC_BUS_POOL_TAG,
            &bus_object_address) != 0)
        goto cleanup;
    bus_allocated = 1;
    if (driver_compat_x64_guest_heap_alloc_tagged(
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
            (void)driver_compat_x64_guest_heap_free_tagged(
                guest, physical_device_address,
                WINDOWS_SYNTHETIC_PDO_POOL_TAG);
        if (bus_allocated)
            (void)driver_compat_x64_guest_heap_free_tagged(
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
    if (!windows_driver_context_valid(context) ||
        context->device_cap_handle >= CAP_HANDLE_LIMIT ||
        context->mmio_cap_handle >= CAP_HANDLE_LIMIT ||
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
            guest, source + 0x20U, sizeof(uint64_t),
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        !driver_compat_x64_guest_range_accessible(
            guest, target + 0x20U, sizeof(uint64_t),
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        !driver_compat_x64_guest_range_accessible(
            guest, source + WINDOWS_DEVICE_OBJECT_STACK_SIZE_OFFSET,
            sizeof(stack_size), DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;

    stack_size = (uint8_t)(target_prefix.stack_size + 1);
    if (write_guest_u64(guest, target + 0x20U, source) != 0 ||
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
        lower != context->physical_device_object || !attached)
        return -1;
    if (read_guest_device_prefix(guest, lower, &lower_prefix) != 0 ||
        read_guest_device_prefix(guest, attached, &attached_prefix) != 0 ||
        lower_prefix.attached_device != attached ||
        attached_prefix.attached_device ||
        attached_prefix.driver_object != context->driver_object ||
        windows_driver_owns_device(guest, context->driver_object,
                                  attached, 0) != 1 ||
        !driver_compat_x64_guest_range_accessible(
            guest, lower + 0x20U, sizeof(zero),
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        !driver_compat_x64_guest_range_accessible(
            guest, attached + WINDOWS_DEVICE_OBJECT_STACK_SIZE_OFFSET,
            sizeof(stack_size), DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;
    if (write_guest_u64(guest, lower + 0x20U, zero) != 0 ||
        driver_compat_x64_guest_copy_to(
            guest, attached + WINDOWS_DEVICE_OBJECT_STACK_SIZE_OFFSET,
            &stack_size, sizeof(stack_size)) != 0)
        return -1;
    context->lower_device_object = 0;
    context->attached_device_object = 0;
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
        *return_value = WINDOWS_STATUS_NOT_SUPPORTED;
        return 0;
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
            if (write_guest_u64(
                    guest, link_address, current_prefix.next_device) != 0 ||
                driver_compat_x64_guest_heap_free_tagged(
                    guest, target, WINDOWS_DEVICE_OBJECT_POOL_TAG) != 0)
                return -1;
            return 0;
        }
        previous = current;
        current = current_prefix.next_device;
    }
    return -1;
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

enum {
    WINDOWS_SPINLOCK_ACQUIRE_NORMAL = 1U,
    WINDOWS_SPINLOCK_ACQUIRE_RAISE_TO_DPC = 2U,
    WINDOWS_SPINLOCK_ACQUIRE_AT_DPC = 3U,
    WINDOWS_SPINLOCK_TRY_ACQUIRE_AT_DPC = 4U,
};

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
                entry->reserved)
                return 0;
            continue;
        }
        if (!entry->initialized || !entry->guest_address ||
            entry->guest_address > UINT32_MAX - sizeof(uint64_t) ||
            (entry->guest_address & 7U) || !entry->deferred_routine ||
            entry->deferred_routine > UINT32_MAX || entry->pending > 1U ||
            entry->running > 1U || entry->reserved ||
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
    if (!context || !windows_dpc_table_valid(context) ||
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
        context->storport_request_active > 1U ||
        context->storport_request_completed > 1U ||
        context->reserved_srb ||
        ((context->storport_request_active == 0U) !=
         (context->storport_active_srb == 0U)) ||
        (!context->storport_request_active &&
         context->storport_request_completed) ||
        (!context->storport_request_active &&
         (context->storport_request_data_guest ||
          context->storport_request_data_iova ||
          context->storport_request_sg_list ||
          context->storport_request_data_length)) ||
        (!context->storport_request_data_length &&
         (context->storport_request_data_guest ||
          context->storport_request_data_iova ||
          context->storport_request_sg_list)) ||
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
        context->reserved_dma ||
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
        (context->spinlock_depth && context->current_irql != 2U) ||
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
          context->device_cap_handle >= CAP_HANDLE_LIMIT ||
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
            dma->cpu_mapped || dma->dma_mapped || dma->region_installed ||
            context->dma_active_pages)
            return 0;
    } else if (!context->dma_page_quota || !dma->cpu_mapped ||
               !dma->dma_mapped || !dma->region_installed ||
               !dma->requested_size ||
               !dma->pages || dma->pages > context->dma_page_quota ||
               dma->pages != context->dma_active_pages ||
               dma->object_cap >= CAP_HANDLE_LIMIT ||
               dma->guest_base != DRIVER_COMPAT_WINDOWS_DMA_GUEST_BASE ||
               dma->host_base != DRIVER_COMPAT_WINDOWS_DMA_HOST_BASE ||
               dma->pages > UINT64_MAX / DRIVER_DMA_PAGE_SIZE ||
               dma->requested_size > dma->pages * DRIVER_DMA_PAGE_SIZE ||
               dma->requested_size <=
                   (dma->pages - 1U) * DRIVER_DMA_PAGE_SIZE ||
               (dma->iova & (DRIVER_DMA_PAGE_SIZE - 1U)) ||
               dma->iova > UINT64_MAX - dma->requested_size ||
               dma->iova >= (1ULL << context->dma_address_bits) ||
               dma->requested_size >
                   (1ULL << context->dma_address_bits) - dma->iova)
        return 0;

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

    for (uint32_t i = 0; i < context->spinlock_depth; ++i) {
        const driver_compat_windows_spinlock_frame_t *frame =
            &context->spinlock_stack[i];
        if (!frame->guest_lock_address ||
            (frame->guest_lock_address & 7U) || frame->old_irql > 2U ||
            frame->acquire_kind < WINDOWS_SPINLOCK_ACQUIRE_NORMAL ||
            frame->acquire_kind > WINDOWS_SPINLOCK_TRY_ACQUIRE_AT_DPC ||
            ((frame->acquire_kind == WINDOWS_SPINLOCK_ACQUIRE_AT_DPC ||
              frame->acquire_kind == WINDOWS_SPINLOCK_TRY_ACQUIRE_AT_DPC) &&
             frame->old_irql != 2U))
            return 0;
        for (uint32_t j = 0; j < i; ++j) {
            if (context->spinlock_stack[j].guest_lock_address ==
                frame->guest_lock_address)
                return 0;
        }
    }
    for (uint32_t i = 0; i < context->irql_depth; ++i) {
        if (context->irql_stack[i] > DRIVER_COMPAT_WINDOWS_HIGH_LEVEL ||
            (i && context->irql_stack[i] < context->irql_stack[i - 1U]))
            return 0;
    }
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
        if (context->dpcs[i].pending &&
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
        (major_function != WINDOWS_IRP_MJ_CREATE &&
         major_function != WINDOWS_IRP_MJ_CLOSE &&
         major_function != WINDOWS_IRP_MJ_CLEANUP &&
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

    /* INTERFACE_TYPE.PCIBus is 5. The manifest acts as the PnP-assigned
     * resource list; only its memory BAR slice may be mapped. */
    if (bus_type != WINDOWS_INTERFACE_TYPE_PCI ||
        system_bus != device.bus || (uint8_t)io_space_argument != 0U ||
        !((uint32_t)bytes_argument))
        return 0;
    return windows_mmio_map_range(
        guest, context, physical, (uint32_t)bytes_argument, return_value);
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

static int shim_storport_stall_execution(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    (void)operation_context;
    if (!guest || !return_value) return -1;
    uint32_t microseconds =
        (uint32_t)guest->gpr[DRIVER_COMPAT_X64_RCX];
    if (microseconds > KERNEL_CLOCK_STALL_MAX_US ||
        (int64_t)syscall1(SYS_CLOCK_STALL_US, microseconds) != 0)
        return -1;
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

static int shim_storport_allocate_registry_buffer(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t length_address, requested_size, buffer_address = 0;
    uint32_t result_size;
    int allocation_result;

    if (!guest || !return_value || !context) return -1;
    *return_value = 0;
    length_address = guest->gpr[DRIVER_COMPAT_X64_RDX];
    if (!context->storport_find_adapter_active ||
        guest->gpr[DRIVER_COMPAT_X64_RCX] !=
            context->storport_find_adapter_device_extension ||
        context->current_irql || context->spinlock_depth ||
        context->irql_depth || !length_address ||
        !driver_compat_x64_guest_range_accessible(
            guest, length_address, sizeof(result_size),
            DRIVER_COMPAT_X64_MEMORY_READ |
                DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;
    if (driver_compat_x64_guest_copy_from(
            guest, length_address, &result_size, sizeof(result_size)) != 0)
        return -1;
    requested_size = result_size;
    if (!requested_size ||
        requested_size > WINDOWS_STORPORT_REGISTRY_BUFFER_MAX ||
        context->storport_registry_buffer)
        return 0;

    allocation_result = driver_compat_x64_guest_heap_alloc(
        guest, requested_size, &buffer_address);
    if (allocation_result < 0) return -1;
    if (allocation_result > 0) return 0;
    if (driver_compat_x64_guest_copy_to(
            guest, length_address, &result_size, sizeof(result_size)) != 0) {
        if (driver_compat_x64_guest_heap_free(guest, buffer_address) != 0)
            return -1;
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

static int shim_storport_extended_function(
    const driver_compat_x64_instance_t *guest, uint64_t *return_value,
    void *operation_context) {
    driver_compat_windows_driver_context_t *context =
        windows_call_driver_context(operation_context);
    uint64_t function_code, device_extension;
    if (!guest || !return_value || !context) return -1;
    function_code = guest->gpr[DRIVER_COMPAT_X64_RCX];
    device_extension = guest->gpr[DRIVER_COMPAT_X64_RDX];
    *return_value = WINDOWS_STORPORT_STATUS_NOT_IMPLEMENTED;

    if (function_code > UINT32_MAX || !device_extension ||
        !context->storport_find_adapter_active ||
        device_extension !=
            context->storport_find_adapter_device_extension) {
        *return_value = WINDOWS_STORPORT_STATUS_INVALID_PARAMETER;
        return 0;
    }
    if (context->current_irql > 2U) {
        *return_value = WINDOWS_STORPORT_STATUS_INVALID_IRQL;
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
                sizeof(null_pointer)) != 0)
            return -1;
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
        if (allocation_result < 0) return -1;
        if (allocation_result > 0) {
            *return_value =
                WINDOWS_STORPORT_STATUS_INSUFFICIENT_RESOURCES;
            return 0;
        }
        if (driver_compat_x64_guest_copy_to(
                guest, output_address, &allocation_address,
                sizeof(allocation_address)) != 0) {
            if (driver_compat_x64_guest_heap_free(
                    guest, allocation_address) != 0)
                return -1;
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
    device_extension = guest->gpr[DRIVER_COMPAT_X64_RDX];
    argument_address = guest->gpr[DRIVER_COMPAT_X64_R8];

    if (notification_type ==
        WINDOWS_STORPORT_NOTIFICATION_REQUEST_COMPLETE) {
        uint8_t srb_prefix[3];
        if (device_extension != context->storport_adapter_extension ||
            !context->storport_request_active ||
            context->storport_request_completed ||
            argument_address != context->storport_active_srb ||
            context->current_irql < DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL ||
            !driver_compat_x64_guest_range_accessible(
                guest, argument_address,
                WINDOWS_STORPORT_SCSI_REQUEST_BLOCK_SIZE,
                DRIVER_COMPAT_X64_MEMORY_READ) ||
            !driver_compat_x64_guest_range_accessible(
                guest, argument_address,
                WINDOWS_STORPORT_SCSI_REQUEST_BLOCK_SIZE,
                DRIVER_COMPAT_X64_MEMORY_WRITE))
            return -1;
        if (driver_compat_x64_guest_copy_from(
                guest, argument_address, srb_prefix,
                sizeof(srb_prefix)) != 0 ||
            ((uint32_t)srb_prefix[0] |
             ((uint32_t)srb_prefix[1] << 8U)) !=
                WINDOWS_STORPORT_SCSI_REQUEST_BLOCK_SIZE ||
            srb_prefix[2] != 0U)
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
    uint8_t srb_fields[0x20U];
    uint8_t list[WINDOWS_STORPORT_SG_LIST_SIZE] = {0};
    uint64_t device_extension, srb_address, list_address;
    uint64_t data_buffer;
    uint32_t data_length;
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
        !driver_compat_x64_guest_range_accessible(
            guest, srb_address, sizeof(srb_fields),
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(
            guest, srb_address, srb_fields, sizeof(srb_fields)) != 0)
        return -1;

    if (((uint32_t)srb_fields[0] |
         ((uint32_t)srb_fields[1] << 8U)) !=
            WINDOWS_STORPORT_SCSI_REQUEST_BLOCK_SIZE ||
        srb_fields[2] != 0U)
        return -1;
    data_length = read_u32(
        srb_fields + WINDOWS_STORPORT_SRB_DATA_TRANSFER_LENGTH_OFFSET);
    data_buffer = read_u64(
        srb_fields + WINDOWS_STORPORT_SRB_DATA_BUFFER_OFFSET);
    if (!data_length ||
        data_length != context->storport_request_data_length ||
        data_buffer != context->storport_request_data_guest ||
        context->storport_request_data_iova > UINT64_MAX - data_length ||
        !driver_compat_x64_guest_range_accessible(
            guest, data_buffer, data_length,
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_range_accessible(
            guest, data_buffer, data_length,
            DRIVER_COMPAT_X64_MEMORY_WRITE))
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

    if (read_u32(config + 8U) != WINDOWS_INTERFACE_TYPE_PCI ||
        !config[WINDOWS_STORPORT_CONFIG_SCATTER_GATHER_OFFSET] ||
        !config[WINDOWS_STORPORT_CONFIG_MASTER_OFFSET] ||
        !read_u32(config + WINDOWS_STORPORT_CONFIG_MAX_TRANSFER_OFFSET) ||
        !read_u32(config + WINDOWS_STORPORT_CONFIG_PHYSICAL_BREAKS_OFFSET) ||
        read_u32(config + WINDOWS_STORPORT_CONFIG_ACCESS_RANGE_COUNT_OFFSET) != 1U ||
        !read_u64(config + WINDOWS_STORPORT_CONFIG_ACCESS_RANGES_OFFSET) ||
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
    if (!length_address ||
        !driver_compat_x64_guest_range_accessible(
            guest, length_address, sizeof(mapped_length),
            DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;
    if (driver_compat_x64_guest_copy_to(
            guest, length_address, &mapped_length,
            sizeof(mapped_length)) != 0)
        return -1;

    const driver_compat_windows_dma_allocation_t *allocation =
        &context->uncached_extension;
    if (guest->gpr[DRIVER_COMPAT_X64_RDX] ||
        !context->storport_find_adapter_active ||
        guest->gpr[DRIVER_COMPAT_X64_RCX] !=
            context->storport_find_adapter_device_extension ||
        !allocation->active ||
        !allocation->region_installed ||
        virtual_address < allocation->guest_base)
        return 0;
    uint64_t offset = virtual_address - allocation->guest_base;
    if (offset >= allocation->requested_size ||
        offset > UINT64_MAX - allocation->iova)
        return 0;
    mapped_length = (uint32_t)(allocation->requested_size - offset);
    if (driver_compat_x64_guest_copy_to(
            guest, length_address, &mapped_length,
            sizeof(mapped_length)) != 0)
        return -1;
    *return_value = allocation->iova + offset;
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
    uint64_t driver_object, registry_path_address, init_data_address;
    uint64_t miniport_context;
    uint16_t registry_length, registry_maximum_length;
    uint64_t registry_buffer;
    uint16_t vendor_id_length, device_id_length;
    uint64_t vendor_id, device_id;
    uint32_t adapter_interface_type;
    driver_compat_windows_storport_registration_t registration = {0};

    if (!guest || !return_value || !context) return -1;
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
            guest, init_data_address, sizeof(init_data),
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(
            guest, init_data_address, init_data, sizeof(init_data)) != 0)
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

    if (read_u32(init_data) !=
        WINDOWS_STORPORT_HW_INITIALIZATION_DATA_SIZE)
        return 0;
    adapter_interface_type = read_u32(init_data + 4U);
    if (adapter_interface_type != WINDOWS_INTERFACE_TYPE_PCI ||
        read_u64(init_data + WINDOWS_STORPORT_RESERVED_OFFSET) != 0U ||
        read_u16(init_data + WINDOWS_STORPORT_PORT_VERSION_FLAGS_OFFSET) !=
            0U)
        return 0;

    for (uint32_t i = 0; i < 6U; ++i)
        if (init_data[WINDOWS_STORPORT_BOOLEAN_FIELDS_OFFSET + i] > 1U)
            return 0;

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
        return 0;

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
    registration.hw_adapter_control = read_u64(
        init_data + WINDOWS_STORPORT_HW_ADAPTER_CONTROL_OFFSET);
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
        (miniport_context &&
         !driver_compat_x64_guest_range_accessible(
             guest, miniport_context, 1U, DRIVER_COMPAT_X64_MEMORY_READ)))
        return -1;

    if (!windows_storport_registration_valid(&registration)) return 0;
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
    {"IoAttachDeviceToDeviceStack",
     sizeof("IoAttachDeviceToDeviceStack") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_ATTACH_DEVICE_TO_DEVICE_STACK,
     shim_io_attach_device_to_device_stack},
    {"IoDetachDevice", sizeof("IoDetachDevice") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_DETACH_DEVICE,
     shim_io_detach_device},
    {"IoCallDriver", sizeof("IoCallDriver") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IO_CALL_DRIVER, shim_io_call_driver},
    {"IofCallDriver", sizeof("IofCallDriver") - 1U,
     DRIVER_COMPAT_WINDOWS_SHIM_IOF_CALL_DRIVER, shim_io_call_driver},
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

static int invoke_shim(void *context, uint32_t shim_id,
                       const driver_compat_x64_instance_t *guest,
                       uint64_t *return_value) {
    const driver_compat_windows_shim_binding_t *binding = context;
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
            return export->handler(guest, return_value, &call_context);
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
                return export->handler(guest, return_value, &call_context);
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

