#include "driver_compat_windows_module.h"
#include "driver_compat_windows_storport_layout.h"
#include "driver_compat_windows_pe.h"
#include "driver_compat_windows_srb.h"
#include "driver_compat_windows_shims.h"
#include "generated_windows_driver_profile.h"

#include "../include/abi/windows_driver_io.h"
#include "../include/abi/driver_control.h"
#include "../include/abi/block.h"
#include "../include/abi/irq.h"
#include "../include/abi/syscall.h"
#include "driver_dma.h"
#include "driver_pci.h"

#ifndef OS_WINDOWS_DRIVER_MODULE_IMAGE_CAP_HANDLE
#define OS_WINDOWS_DRIVER_MODULE_IMAGE_CAP_HANDLE UINT32_MAX
#endif
#ifndef OS_WINDOWS_DRIVER_MODULE_IMAGE_SIZE
#define OS_WINDOWS_DRIVER_MODULE_IMAGE_SIZE 0ULL
#endif
#if OS_WINDOWS_DRIVER_MODULE_IMAGE_CAP_HANDLE != 0xffffffffU
#if OS_WINDOWS_DRIVER_MODULE_IMAGE_CAP_HANDLE >= CAP_HANDLE_LIMIT
#error "Windows driver module image capability handle must be in 0..31"
#endif
#if OS_WINDOWS_DRIVER_MODULE_IMAGE_SIZE < 0x100ULL || \
    OS_WINDOWS_DRIVER_MODULE_IMAGE_SIZE > (64ULL * 1024ULL * 1024ULL)
#error "external Windows driver module image must be in 256 bytes..64 MiB"
#endif
#elif OS_WINDOWS_DRIVER_MODULE_IMAGE_SIZE != 0ULL
#error "module image size requires a module image capability"
#endif

#if OS_WINDOWS_DRIVER_TARGET_NT_MAJOR != \
        DRIVER_COMPAT_WINDOWS_NT_IO_DEVICE_MAJOR || \
    OS_WINDOWS_DRIVER_TARGET_NT_MINOR != \
        DRIVER_COMPAT_WINDOWS_NT_IO_DEVICE_MINOR || \
    OS_WINDOWS_DRIVER_TARGET_NT_BUILD != \
        DRIVER_COMPAT_WINDOWS_NT_IO_DEVICE_BUILD || \
    OS_WINDOWS_DRIVER_TARGET_NT_REVISION != \
        DRIVER_COMPAT_WINDOWS_NT_IO_DEVICE_REVISION
#error "generated NT ABI version does not match the compiled shim profile"
#endif

#define DRIVER_COMPAT_RUNNER_FUEL (1ULL << 24)
#define DRIVER_COMPAT_RUNNER_GUEST_BASE 0x100000000ULL
#define DRIVER_COMPAT_RUNNER_MEMOBJ_CHUNK_PAGES 4096U
#define DRIVER_COMPAT_RUNNER_PAGE_SIZE 4096U
#define DRIVER_COMPAT_RUNNER_REQUEST_FUEL (1ULL << 24)
#define DRIVER_COMPAT_RUNNER_DPC_FUEL (1ULL << 20)
#define DRIVER_COMPAT_RUNNER_STORPORT_TIMER_STEP_BATCH 64U
#define DRIVER_COMPAT_RUNNER_STORPORT_DPC_STEP_BATCH 64U
_Static_assert((DRIVER_COMPAT_RUNNER_STORPORT_DPC_STEP_BATCH &
                (DRIVER_COMPAT_RUNNER_STORPORT_DPC_STEP_BATCH - 1U)) == 0U,
               "Storport DPC batch must be a power of two");
#define DRIVER_COMPAT_RUNNER_STORPORT_TIMER_CALLBACK_MAX_TICKS \
    (1U * KERNEL_CLOCK_TICK_HZ)
/* The PE guest is interpreted in bounded slices. Give a legitimate device
 * completion DPC time to finish under DBT; the independent fuel limit still
 * caps guest instructions and the callback remains serialized. */
#define DRIVER_COMPAT_RUNNER_DPC_MAX_TICKS (10U * KERNEL_CLOCK_TICK_HZ)
#define DRIVER_COMPAT_RUNNER_DPC_DRAIN_MAX_TICKS (10U * KERNEL_CLOCK_TICK_HZ)
#define DRIVER_COMPAT_RUNNER_WORK_ITEM_MAX_TICKS \
    (10U * KERNEL_CLOCK_TICK_HZ)
#define DRIVER_COMPAT_RUNNER_WORK_ITEM_DRAIN_MAX 32U
#define DRIVER_COMPAT_RUNNER_STORPORT_ISR_MAX_TICKS \
    (10U * KERNEL_CLOCK_TICK_HZ)
#define DRIVER_COMPAT_RUNNER_STORPORT_DISCOVERY_MAX_TICKS \
    (180U * KERNEL_CLOCK_TICK_HZ)
#define DRIVER_COMPAT_RUNNER_STORPORT_DISCOVERY_STEP_BATCH 64U
#define DRIVER_COMPAT_RUNNER_STORPORT_DISCOVERY_SAMPLE_TICKS \
    (5U * KERNEL_CLOCK_TICK_HZ)
#define DRIVER_COMPAT_RUNNER_REQUEST_BASE 0x200000000ULL
#define DRIVER_COMPAT_RUNNER_NATIVE_STAGING 0x300000000ULL
#define DRIVER_COMPAT_RUNNER_NATIVE_CODE 0x300100000ULL
#define DRIVER_COMPAT_RUNNER_MODULE_IMAGE_BASE 0x400000000ULL
#define DRIVER_COMPAT_RUNNER_USER_VA_LIMIT 0x0000800000000000ULL
#define DRIVER_COMPAT_RUNNER_SESSION_MAX 32U
#define DRIVER_COMPAT_RUNNER_FILE_OBJECT_BYTES 0xD8U
#define DRIVER_COMPAT_RUNNER_IRP_STACK_BYTES 0x118U
#define DRIVER_COMPAT_RUNNER_PNP_START_BYTES 0x1A8U
#define DRIVER_COMPAT_RUNNER_STORPORT_SRB_BYTES 0x58U
#define DRIVER_COMPAT_RUNNER_STORPORT_SRB_CDB_OFFSET 0x48U
#define DRIVER_COMPAT_RUNNER_BLOCK_HOST_BASE 0x700000000ULL
#define DRIVER_COMPAT_RUNNER_BLOCK_GUEST_BASE 0xFFFF680000000000ULL
#define DRIVER_COMPAT_RUNNER_SRB_EXTENSION_OFFSET \
    DRIVER_COMPAT_WINDOWS_SRB_EXTENSION_DMA_OFFSET
#define DRIVER_COMPAT_RUNNER_BLOCK_MAX_BYTES (1U * 1024U * 1024U)
#define DRIVER_COMPAT_RUNNER_BLOCK_WAIT_TICKS (10U * KERNEL_CLOCK_TICK_HZ)
#ifndef OS_STORAHCI_VERBOSE_TRACE
#define OS_STORAHCI_VERBOSE_TRACE 0
#endif
#ifndef OS_STORNVME_VERBOSE_TRACE
#define OS_STORNVME_VERBOSE_TRACE 0
#endif
#ifndef OS_STORPORT_PROBE_MSIX_ROUTES
#define OS_STORPORT_PROBE_MSIX_ROUTES 0
#endif
#define DRIVER_COMPAT_RUNNER_SRB_FLAGS_DATA_IN 0x40U
#define DRIVER_COMPAT_RUNNER_SRB_FLAGS_DATA_OUT 0x80U
#define DRIVER_COMPAT_RUNNER_SRB_STATUS_SUCCESS 0x01U
#define DRIVER_COMPAT_RUNNER_STATUS_SUCCESS 0x00000000U
#define DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER 0xC000000DU
#define DRIVER_COMPAT_RUNNER_STATUS_INSUFFICIENT_RESOURCES 0xC000009AU
#define DRIVER_COMPAT_RUNNER_STATUS_INVALID_DEVICE_REQUEST 0xC0000010U
#define DRIVER_COMPAT_RUNNER_STATUS_DEVICE_NOT_READY 0xC00000A3U
#define DRIVER_COMPAT_RUNNER_STATUS_NOT_SUPPORTED 0xC00000BBU
#define DRIVER_COMPAT_RUNNER_STORPORT_CONFIG_SIZE \
    DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_SIZE
#define DRIVER_COMPAT_RUNNER_STORPORT_ACCESS_RANGE_SIZE 16U
#define DRIVER_COMPAT_RUNNER_STORPORT_ACCESS_RANGE_MAX 6U
#define DRIVER_COMPAT_RUNNER_STORPORT_CONFIG_TAG 0x4F735343U
#define DRIVER_COMPAT_RUNNER_PCI_COMMAND_MEMORY 0x0002U
#define DRIVER_COMPAT_RUNNER_STORPORT_SP_UNINITIALIZED UINT32_MAX
#define DRIVER_COMPAT_RUNNER_STORPORT_DEFAULT_PHYSICAL_BREAKS 0x11U
#define DRIVER_COMPAT_RUNNER_STORPORT_DEVICE_IRQL \
    DRIVER_COMPAT_WINDOWS_STORPORT_MESSAGE_IRQL

enum {
    RUNNER_STORPORT_TIMER_DRAIN_OK = 0,
    RUNNER_STORPORT_TIMER_DRAIN_OUTER_DEADLINE = 1,
    RUNNER_STORPORT_TIMER_DRAIN_BAD_TIMER_COUNT = 2,
    RUNNER_STORPORT_TIMER_DRAIN_BAD_TIMER_ENTRY = 3,
    RUNNER_STORPORT_TIMER_DRAIN_START_FAILED = 4,
    RUNNER_STORPORT_TIMER_DRAIN_CALLBACK_DEADLINE = 5,
    RUNNER_STORPORT_TIMER_DRAIN_CALLBACK_STEP_FAILED = 6,
    RUNNER_STORPORT_TIMER_DRAIN_CALLBACK_STEP_UNEXPECTED = 7,
    RUNNER_STORPORT_TIMER_DRAIN_CALLBACK_STATE = 8,
    RUNNER_STORPORT_TIMER_DRAIN_GUEST_STATE = 9,
    RUNNER_STORPORT_TIMER_DRAIN_IRQL_NOT_QUIESCENT = 10,
    RUNNER_STORPORT_TIMER_DRAIN_DPC_DRAIN_FAILED = 11,
    RUNNER_STORPORT_TIMER_DRAIN_CALLBACK_LIMIT = 12,
    RUNNER_STORPORT_TIMER_DRAIN_BAD_DEFERRED_IRQ = 13,
};

_Static_assert(DRIVER_COMPAT_RUNNER_STORPORT_SRB_CDB_OFFSET + 16U ==
                   DRIVER_COMPAT_RUNNER_STORPORT_SRB_BYTES,
               "x64 SCSI_REQUEST_BLOCK CDB offset/size mismatch");

#ifndef OS_WINDOWS_DRIVER_PCI_DEVICE_CAP
#define OS_WINDOWS_DRIVER_PCI_DEVICE_CAP UINT32_MAX
#endif
#ifndef OS_WINDOWS_DRIVER_MMIO_CAP
#define OS_WINDOWS_DRIVER_MMIO_CAP UINT32_MAX
#endif
#ifndef OS_WINDOWS_DRIVER_MMIO_BAR_INDEX
#define OS_WINDOWS_DRIVER_MMIO_BAR_INDEX UINT32_MAX
#endif
#ifndef OS_WINDOWS_DRIVER_MMIO_BAR_OFFSET_PAGES
#define OS_WINDOWS_DRIVER_MMIO_BAR_OFFSET_PAGES 0U
#endif
#ifndef OS_WINDOWS_DRIVER_MMIO_PAGES
#define OS_WINDOWS_DRIVER_MMIO_PAGES 0U
#endif
#ifndef OS_WINDOWS_DRIVER_DMA_BROKER_CAP
#define OS_WINDOWS_DRIVER_DMA_BROKER_CAP UINT32_MAX
#endif
#ifndef OS_WINDOWS_DRIVER_DMA_MAX_PAGES
#define OS_WINDOWS_DRIVER_DMA_MAX_PAGES 0U
#endif
#ifndef OS_WINDOWS_DRIVER_DMA_ADDRESS_BITS
#define OS_WINDOWS_DRIVER_DMA_ADDRESS_BITS 32U
#endif
#ifndef OS_WINDOWS_DRIVER_BLOCK_AUTHORITY_CAP
#define OS_WINDOWS_DRIVER_BLOCK_AUTHORITY_CAP UINT32_MAX
#endif

#if OS_WINDOWS_DRIVER_MODULE_IMAGE_CAP_HANDLE == 0xffffffffU
extern const uint8_t driver_compat_embedded_module_start[];
extern const uint8_t driver_compat_embedded_module_end[];
#else
static uint64_t runner_module_image_mapping_base;
static uint32_t runner_module_image_mapped;
#endif

static driver_compat_x64_instance_t guest =
    DRIVER_COMPAT_X64_INSTANCE_INIT;
static driver_compat_windows_shim_binding_t binding = {0};
static driver_compat_windows_module_t module =
    DRIVER_COMPAT_WINDOWS_MODULE_INIT;
static uint64_t runner_read_clock_ticks(void) {
    return syscall0(SYS_CLOCK_TICKS);
}
static driver_compat_windows_driver_context_t driver_context = {
    .abi_version = DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION,
    .device_cap_handle = OS_WINDOWS_DRIVER_PCI_DEVICE_CAP,
    .mmio_cap_handle = OS_WINDOWS_DRIVER_MMIO_CAP,
    .bar_index = OS_WINDOWS_DRIVER_MMIO_BAR_INDEX,
    .bar_offset_pages = OS_WINDOWS_DRIVER_MMIO_BAR_OFFSET_PAGES,
    .mmio_pages = OS_WINDOWS_DRIVER_MMIO_PAGES,
    .dma_broker_cap_handle = OS_WINDOWS_DRIVER_DMA_BROKER_CAP,
    .dma_page_quota = OS_WINDOWS_DRIVER_DMA_MAX_PAGES,
    .dma_address_bits = OS_WINDOWS_DRIVER_DMA_ADDRESS_BITS,
    .read_clock_ticks = runner_read_clock_ticks,
};
static uint8_t boundary_storage[
    OS_WINDOWS_DRIVER_BOUNDARY_STORAGE_CAPACITY];
static const uint16_t service_name[] =
    OS_WINDOWS_DRIVER_SERVICE_NAME_UTF16;
static uint64_t storport_workspace_address;
static int32_t storport_irq_cap_handle = -1;
static int32_t storport_irq_endpoint_cap_handle = -1;
static int32_t block_endpoint_cap_handle = -1;
static uint8_t storport_irq_bound;
static uint8_t storport_initialize_bus_master_enabled;
typedef struct {
    int32_t cap, endpoint;
    uint8_t bound;
} runner_storport_irq_route_t;
/* Message zero retains the legacy handles above. Extra routes are acquired
 * only for miniports with a message callback and a real MSI-X capability. */
static runner_storport_irq_route_t
    storport_extra_routes[DRIVER_COMPAT_WINDOWS_STORPORT_MSI_MAX - 1U];
static uint32_t storport_irq_route_count, storport_irq_next;
static uint8_t storport_msix_probe_active;
typedef struct {
    uint32_t active;
    uint32_t irq_cap_handle;
    uint32_t endpoint_cap_handle;
    uint32_t message_id;
    ipc_msg_t event;
} runner_storport_deferred_irq_t;
static runner_storport_deferred_irq_t storport_deferred_irq;
static uint32_t storport_find_adapter_failure;
static uint32_t storport_find_adapter_return_status;
static uint32_t storport_initialize_failure;
static int32_t storport_initialize_last_step;
typedef struct {
    uint32_t failure_reason;
    uint32_t callback_count;
    uint32_t timer_index;
    int32_t last_module_step;
    uint64_t timer_callback;
    uint64_t timer_scheduled_deadline;
    uint64_t start_ticks;
    uint64_t end_ticks;
    uint64_t drain_deadline_ticks;
    uint64_t callback_deadline_ticks;
    uint64_t guest_rip;
    uint64_t guest_fuel_remaining;
    uint32_t module_state;
    uint32_t guest_state;
    uint32_t guest_fault;
    uint32_t dpc_pending_count;
    uint32_t guest_irql_quiescent;
    uint32_t irq_observed;
    uint32_t irq_cap_handle;
    uint32_t irq_endpoint_cap_handle;
    uint32_t irq_message_tag;
} runner_storport_timer_diagnostic_t;

static runner_storport_timer_diagnostic_t storport_timer_diagnostic = {
    .timer_index = DRIVER_COMPAT_WINDOWS_STORPORT_TIMER_MAX,
    .last_module_step = INT32_MIN,
};
static uint32_t storport_find_adapter_pci_id;
static uint32_t storport_find_adapter_bar5;
static uint32_t storport_find_adapter_abar_cap;
static uint32_t storport_find_adapter_abar_ghc;
static uint32_t storport_find_adapter_abar_pi;
static uint32_t storport_find_adapter_abar_version;
static uint32_t storport_find_adapter_port0_ssts;
static uint32_t storport_find_adapter_port0_ssts_valid;
static uint32_t storport_find_adapter_mapping_count;
static uint64_t storport_find_adapter_first_mapping_size;
static uint64_t storport_find_adapter_first_mapping_guest;
static uint32_t storport_find_adapter_ssts_read_failure;
static uint32_t storport_find_adapter_access_range_diff_offset;
static uint32_t storport_find_adapter_access_range_diff_before;
static uint32_t storport_find_adapter_access_range_diff_after;
static uint8_t block_endpoint_registered;
static uint32_t block_sector_size;
static uint64_t block_sector_count;
static uint32_t storport_block_probe_stage;
static uint8_t storport_unit_start_supported;
static uint8_t storport_unit_pofx_power_info_supported;
static uint32_t storport_srb_stage;
static uint32_t storport_srb_irq_count;
static int32_t storport_srb_last_irq_result;
static uint32_t storport_srb_completion_count;
static uint32_t storport_srb_last_status;
static uint32_t storport_srb_last_scsi_status;
static uint32_t storport_srb_last_transfer_length;
static uint32_t storport_srb_last_cdb_opcode;
static uint32_t storport_srb_last_cdb_length;
static uint32_t storport_srb_last_request_flags;
static uint32_t storport_srb_last_extended;
static uint32_t storport_srb_last_sg_used;
static uint32_t storport_srb_last_physical_address_used;
static uint64_t storahci_inquiry_local_buffer_address;
static uint32_t storahci_inquiry_builder_source_snapshot_done;
static uint32_t storahci_inquiry_source_snapshot_done;

static int runner_storport_workspace_release(void);
static int runner_storport_irq_service(void);
static int runner_storport_irq_service_until(uint64_t deadline_ticks);
static int runner_storport_irq_service_mode(uint64_t deadline_ticks,
                                            int interrupt_passive);
static int runner_storport_irq_pump(uint64_t deadline_ticks);
static int runner_storport_irq_release(void);
static void runner_storahci_log_guest_state(
    const char *phase, uint64_t miniport_context,
    uint32_t extension_size, uint8_t configure_write_trace);
static void runner_storahci_dump_guest_write_trace(void);
static void runner_storahci_configure_identity_trace(
    uint64_t data_guest_address, uint32_t data_length);
static int runner_dpc_drain(void);
static int runner_storport_timer_drain(uint64_t deadline_ticks);
/* Read-only diagnostics for the pinned StorNVMe test profile. These offsets
 * describe the tested 10.0.26100.9974 image and are never used for control. */
static void runner_stornvme_failure_snapshot(void) {
    kernel_device_info_t device = {0};
    uint64_t extension = driver_context.storport_adapter_extension;
    uint64_t controller = 0;
    if (!OS_STORNVME_VERBOSE_TRACE || !extension || extension > UINT64_MAX - 0x1110U ||
        driver_pci_get_info(driver_context.device_cap_handle, &device) != 0 ||
        device.class_code != 0x010802U)
        return;
    static const struct { uint32_t offset, length; } ranges[] = {
        {0x140U, 0x50U}, {0x220U, 0xB0U}, {0x3A0U, 0x20U}, {0x3F0U, 0x10U},
        {0x450U, 8U}
    };
    for (uint32_t r = 0; r < sizeof(ranges) / sizeof(ranges[0]); ++r) {
        for (uint32_t offset = ranges[r].offset;
             offset < ranges[r].offset + ranges[r].length; offset += 8U) {
            uint64_t value;
            if (driver_compat_x64_guest_copy_from(&guest, extension + offset,
                                                  &value, sizeof(value)) != 0)
                continue;
            (void)syscall2(SYS_DEBUG_U64, (uint64_t)"StorNVMe extension offset", offset);
            (void)syscall2(SYS_DEBUG_U64, (uint64_t)"StorNVMe extension value", value);
        }
    }
    if (driver_compat_x64_guest_copy_from(&guest, extension + 0x450U,
                                         &controller, sizeof(controller)) != 0 ||
        !controller || controller > UINT64_MAX - 0x1088U)
        return;
    for (uint32_t offset = 0x1000U; offset < 0x1088U; offset += 8U) {
        uint64_t value;
        if (driver_compat_x64_guest_copy_from(&guest, controller + offset,
                                              &value, sizeof(value)) != 0)
            continue;
        (void)syscall2(SYS_DEBUG_U64, (uint64_t)"StorNVMe controller offset", offset);
        (void)syscall2(SYS_DEBUG_U64, (uint64_t)"StorNVMe controller value", value);
    }
    uint64_t completion_queue = 0;
    if (driver_compat_x64_guest_copy_from(&guest, extension + 0x220U,
            &completion_queue, sizeof(completion_queue)) != 0 || !completion_queue ||
        completion_queue > UINT64_MAX - 16U * 16U)
        return;
    for (uint32_t offset = 0U; offset < 16U * 16U; offset += 8U) {
        uint64_t value;
        if (driver_compat_x64_guest_copy_from(&guest, completion_queue + offset,
                                              &value, sizeof(value)) != 0)
            break;
        (void)syscall2(SYS_DEBUG_U64, (uint64_t)"StorNVMe completion offset", offset);
        (void)syscall2(SYS_DEBUG_U64, (uint64_t)"StorNVMe completion value", value);
    }
}

static void runner_storport_nvme_discovery_snapshot(
    const kernel_device_info_t *device);
static int runner_guest_irql_quiescent(void);
static int discard_request_capability(const ipc_msg_t *request, int mapped);
static uint32_t runner_read_u32(const uint8_t *bytes);
static uint64_t runner_read_u64(const uint8_t *bytes);

static uint32_t runner_storport_pending_dpc_count(void) {
    uint32_t pending = 0U;
    if (driver_context.dpc_count > DRIVER_COMPAT_WINDOWS_DPC_MAX)
        return UINT32_MAX;
    for (uint32_t i = 0U; i < DRIVER_COMPAT_WINDOWS_DPC_MAX; ++i) {
        if (driver_context.dpcs[i].pending) ++pending;
    }
    return pending;
}

static void runner_storport_timer_diagnostic_capture(uint32_t failure) {
    storport_timer_diagnostic.failure_reason = failure;
    storport_timer_diagnostic.end_ticks = syscall0(SYS_CLOCK_TICKS);
    storport_timer_diagnostic.module_state = (uint32_t)module.state;
    storport_timer_diagnostic.guest_state = (uint32_t)guest.state;
    storport_timer_diagnostic.guest_fault = guest.fault;
    storport_timer_diagnostic.guest_rip = guest.rip;
    storport_timer_diagnostic.guest_fuel_remaining = guest.fuel_remaining;
    storport_timer_diagnostic.dpc_pending_count =
        runner_storport_pending_dpc_count();
    storport_timer_diagnostic.guest_irql_quiescent =
        runner_guest_irql_quiescent() ? 1U : 0U;
    storport_timer_diagnostic.irq_observed =
        storport_deferred_irq.active == 1U ? 1U : 0U;
    if (storport_deferred_irq.active == 1U) {
        storport_timer_diagnostic.irq_cap_handle =
            storport_deferred_irq.irq_cap_handle;
        storport_timer_diagnostic.irq_endpoint_cap_handle =
            storport_deferred_irq.endpoint_cap_handle;
        storport_timer_diagnostic.irq_message_tag =
            storport_deferred_irq.event.data[2];
    }
}

static int runner_storport_irq_event_valid(const ipc_msg_t *event) {
    return event && event->data[0] == 0U && event->data[1] == 0U &&
           event->data[2] == OS_ABI_IRQ_EVENT_TAG &&
           event->cap_handle == -1 && !event->cap_rights &&
           !event->cap_flags && !event->reserved &&
           !event->sender_group_id;
}

static int runner_storport_irq_route(uint32_t index,
                                    runner_storport_irq_route_t *out) {
    if (!out || index >= storport_irq_route_count) return -1;
    *out = index ? storport_extra_routes[index - 1U] :
        (runner_storport_irq_route_t){storport_irq_cap_handle,
                                    storport_irq_endpoint_cap_handle,
                                    storport_irq_bound};
    return out->bound && out->cap >= 0 && out->endpoint >= 0 ? 0 : -1;
}

/* Poll private IRQ endpoints fairly. The endpoint identifies the message;
 * guest data never selects a route or a capability. */
static int runner_storport_irq_poll(ipc_msg_t *event, uint32_t *message_id) {
    if (!event || !message_id || !storport_irq_route_count) return -1;
    for (uint32_t n = 0; n < storport_irq_route_count; ++n) {
        uint32_t id = (storport_irq_next + n) % storport_irq_route_count;
        runner_storport_irq_route_t route;
        if (runner_storport_irq_route(id, &route)) return -1;
        *event = (ipc_msg_t){.cap_handle = -1};
        int64_t result = (int64_t)syscall2(SYS_EP_TRY_RECV,
            (uint32_t)route.endpoint, (uint64_t)(uintptr_t)event);
        if (result == -2) continue;
        if (result || !runner_storport_irq_event_valid(event)) return -1;
        *message_id = id;
        storport_irq_next = (id + 1U) % storport_irq_route_count;
        return 1;
    }
    return 0;
}

static int runner_storport_irq_info(uint32_t id, int32_t cap) {
    os_irq_msi_info_t info = {0};
    if (id >= DRIVER_COMPAT_WINDOWS_STORPORT_MSI_MAX || cap < 0 ||
        (int64_t)syscall3(SYS_IRQ_MSI_INFO, (uint32_t)cap,
            (uint64_t)(uintptr_t)&info, sizeof(info)) != 0 ||
        info.size != sizeof(info) || info.version != OS_IRQ_MSI_INFO_VERSION ||
        info.message_id != id || !info.message_address || !info.interrupt_vector ||
        info.message_data != info.interrupt_vector ||
        (info.mode != OS_IRQ_MSI_MODE_MSIX &&
         (info.mode != OS_IRQ_MSI_MODE_MSI || id))) return -1;
    driver_context.storport_msi[id] = info;
    if (driver_context.storport_msi_count <= id)
        driver_context.storport_msi_count = id + 1U;
    return 0;
}

/* AHCI_ADAPTER_EXTENSION.LogFlags is a read-only diagnostic sample at the
 * profile-pinned public offset.  Never modify the driver-owned field. */
static int runner_storahci_log_flags_read(uint32_t *flags_out) {
    uint64_t address;
    uint32_t flags;
    if (!flags_out || !driver_context.storport_adapter_extension ||
        driver_context.storport_adapter_extension > UINT32_MAX - 0x34U)
        return -1;
    address = driver_context.storport_adapter_extension + 0x34U;
    if (!driver_compat_x64_guest_range_accessible(
            &guest, address, sizeof(flags),
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(
            &guest, address, &flags, sizeof(flags)) != 0)
        return -1;
    *flags_out = flags;
    return 0;
}

static void runner_storahci_log_flags_sample(const char *sample_name) {
    uint32_t flags = UINT32_MAX;
    int valid = runner_storahci_log_flags_read(&flags) == 0;
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI LogFlags sample valid",
                   valid ? 1U : 0U);
    (void)syscall2(SYS_DEBUG_U64, (uint64_t)sample_name,
                   valid ? flags : UINT32_MAX);
}

/* Port 0 PxSSTS is at ABAR+0x128.  Read only the offset covered by the
 * manifest-backed mapping; never infer or widen MMIO authority from guest
 * configuration data. */
static int runner_storahci_port0_ssts_read(uint32_t *ssts_out) {
    const uint64_t port0_ssts_offset = 0x128U;
    for (uint32_t i = 0U; i < DRIVER_COMPAT_WINDOWS_MMIO_MAPPING_MAX; ++i) {
        const driver_compat_windows_mmio_mapping_t *mapping =
            &driver_context.mappings[i];
        uint64_t address;
        if (!mapping->active || mapping->requested_size <
                port0_ssts_offset + sizeof(uint32_t) ||
            mapping->guest_pointer > UINT64_MAX - port0_ssts_offset)
            continue;
        address = mapping->guest_pointer + port0_ssts_offset;
        /* Read only the value the translated driver actually read. MMIO is
         * not ordinary guest memory and must never go through guest_copy_from. */
        if (guest.debug_mmio_last_width != 32U ||
            guest.debug_mmio_last_address != address)
            continue;
        *ssts_out = (uint32_t)guest.debug_mmio_last_value;
        return 0;
    }
    return -1;
}

static void runner_storahci_port0_ssts_sample(const char *sample_name) {
    uint32_t ssts = UINT32_MAX;
    int valid = runner_storahci_port0_ssts_read(&ssts) == 0;
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI PxSSTS0 sample valid",
                   valid ? 1U : 0U);
    (void)syscall2(SYS_DEBUG_U64, (uint64_t)sample_name,
                   valid ? ssts : UINT32_MAX);
    (void)syscall2(
        SYS_DEBUG_U64,
        (uint64_t)"windows StorAHCI PxSSTS0 DET",
        valid ? (ssts & 0x0fU) : UINT32_MAX);
}

static void runner_storahci_log_port0_snapshot(const char *phase) {
    uint64_t tfd = UINT32_MAX, signature = UINT32_MAX, ssts = UINT32_MAX;
    uint8_t have_tfd = 0U, have_signature = 0U, have_ssts = 0U;
    uint32_t count = guest.debug_mmio_trace_count;
    uint32_t start = count < DRIVER_COMPAT_X64_DEBUG_MMIO_TRACE_MAX
        ? 0U : guest.debug_mmio_trace_next;
    for (uint32_t i = 0U; i < count; ++i) {
        uint32_t index = (start + i) % DRIVER_COMPAT_X64_DEBUG_MMIO_TRACE_MAX;
        uint64_t address = guest.debug_mmio_trace_address[index];
        for (uint32_t m = 0U;
             m < DRIVER_COMPAT_WINDOWS_MMIO_MAPPING_MAX; ++m) {
            const driver_compat_windows_mmio_mapping_t *mapping =
                &driver_context.mappings[m];
            if (!mapping->active || address < mapping->guest_pointer ||
                address - mapping->guest_pointer >= mapping->requested_size)
                continue;
            uint64_t offset = address - mapping->guest_pointer;
            if (guest.debug_mmio_trace_width[index] == 32U) {
                if (offset == 0x120U) {
                    tfd = guest.debug_mmio_trace_value[index];
                    have_tfd = 1U;
                } else if (offset == 0x124U) {
                    signature = guest.debug_mmio_trace_value[index];
                    have_signature = 1U;
                } else if (offset == 0x128U) {
                    ssts = guest.debug_mmio_trace_value[index];
                    have_ssts = 1U;
                }
            }
            break;
        }
    }
    (void)syscall2(SYS_DEBUG_U64,
        (uint64_t)"windows StorAHCI snapshot phase", (uint64_t)phase);
    (void)syscall2(SYS_DEBUG_U64,
        (uint64_t)"windows StorAHCI snapshot PxTFD valid", have_tfd);
    (void)syscall2(SYS_DEBUG_U64,
        (uint64_t)"windows StorAHCI snapshot PxTFD", tfd);
    (void)syscall2(SYS_DEBUG_U64,
        (uint64_t)"windows StorAHCI snapshot PxSIG valid", have_signature);
    (void)syscall2(SYS_DEBUG_U64,
        (uint64_t)"windows StorAHCI snapshot PxSIG", signature);
    (void)syscall2(SYS_DEBUG_U64,
        (uint64_t)"windows StorAHCI snapshot PxSSTS valid", have_ssts);
    (void)syscall2(SYS_DEBUG_U64,
        (uint64_t)"windows StorAHCI snapshot PxSSTS", ssts);
}

/* Capture the last AHCI slot before the runner tears down the controller.
 * This is diagnostic-only: command-list and PRDT addresses are accepted only
 * when the complete ranges lie inside the active, runner-owned common DMA
 * buffer. */
static void runner_storahci_log_port0_command(void) {
    const driver_compat_windows_dma_allocation_t *dma =
        &driver_context.uncached_extension;
    uint64_t adapter_extension =
        driver_context.storport_adapter_extension;
    uint64_t abar_guest = 0U;
    uint32_t clb = UINT32_MAX, fb = UINT32_MAX;
    uint8_t header[32] = {0};
    uint8_t cfis[20] = {0};
    uint8_t prdt[16] = {0};
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI common DMA active",
                   dma->active);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI common DMA host base",
                   dma->host_base);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI common DMA IOVA",
                   dma->iova);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI common DMA size",
                   dma->requested_size);
    if (!dma->active || dma->cpu_mapped != 1U || !dma->host_base ||
        !dma->iova || !dma->requested_size || !adapter_extension ||
        adapter_extension > UINT64_MAX - 0x198U ||
        driver_compat_x64_guest_copy_from(
            &guest, adapter_extension + 0x190U,
            &abar_guest, sizeof(abar_guest)) != 0 ||
        !abar_guest || abar_guest > UINT64_MAX - 0x13CU)
        return;

    for (uint32_t i = 0U; i < guest.mmio_region_count &&
                            i < DRIVER_COMPAT_X64_MMIO_REGION_MAX; ++i) {
        const driver_compat_x64_mmio_region_t *region =
            &guest.mmio_regions[i];
        if (abar_guest < region->guest_base ||
            abar_guest + 0x13CU >= region->guest_base + region->size)
            continue;
        volatile uint32_t *registers = (volatile uint32_t *)(void *)(
            region->host_base + (abar_guest - region->guest_base));
        clb = registers[0x100U / sizeof(uint32_t)];
        fb = registers[0x108U / sizeof(uint32_t)];
        break;
    }
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI PxCLB0 at failure",
                   clb);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI PxFB0 at failure",
                   fb);

    uint64_t dma_bytes = dma->pages * DRIVER_DMA_PAGE_SIZE;
    if (clb == UINT32_MAX || clb < dma->iova ||
        (uint64_t)clb - dma->iova > dma_bytes ||
        sizeof(header) > dma_bytes - ((uint64_t)clb - dma->iova))
        return;
    volatile const uint8_t *host =
        (volatile const uint8_t *)(uintptr_t)dma->host_base;
    uint64_t header_offset = (uint64_t)clb - dma->iova;
    for (uint32_t i = 0U; i < sizeof(header); ++i)
        header[i] = host[header_offset + i];
    uint16_t prdt_count = (uint16_t)header[2] |
                          ((uint16_t)header[3] << 8U);
    uint64_t command_table = runner_read_u64(header + 8U);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI slot0 flags",
                   (uint16_t)header[0] | ((uint16_t)header[1] << 8U));
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI slot0 PRDT count",
                   prdt_count);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI slot0 PRDBC",
                   runner_read_u32(header + 4U));
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI slot0 CTBA",
                   command_table);
    if (command_table < dma->iova || command_table - dma->iova > dma_bytes ||
        0x80U + sizeof(cfis) > dma_bytes - (command_table - dma->iova))
        return;
    uint64_t table_offset = command_table - dma->iova;
    for (uint32_t i = 0U; i < sizeof(cfis); ++i)
        cfis[i] = host[table_offset + i];
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI slot0 CFIS type",
                   cfis[0]);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI slot0 ATA command",
                   cfis[2]);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI slot0 ATA feature",
                   cfis[3]);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI slot0 ATA sector count",
                   cfis[12]);
    if (!prdt_count || 0x80U + sizeof(prdt) >
            dma_bytes - table_offset)
        return;
    for (uint32_t i = 0U; i < sizeof(prdt); ++i)
        prdt[i] = host[table_offset + 0x80U + i];
    uint64_t data_iova = runner_read_u64(prdt);
    uint32_t byte_count = runner_read_u32(prdt + 12U) & 0x003FFFFFU;
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI slot0 PRDT IOVA",
                   data_iova);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI slot0 PRDT bytes",
                   byte_count + 1U);
    if (data_iova >= dma->iova && data_iova - dma->iova <= dma_bytes &&
        16U <= dma_bytes - (data_iova - dma->iova)) {
        uint64_t data_offset = data_iova - dma->iova;
        uint32_t word0 = (uint32_t)host[data_offset] |
            ((uint32_t)host[data_offset + 1U] << 8U) |
            ((uint32_t)host[data_offset + 2U] << 16U) |
            ((uint32_t)host[data_offset + 3U] << 24U);
        uint32_t word1 = (uint32_t)host[data_offset + 4U] |
            ((uint32_t)host[data_offset + 5U] << 8U) |
            ((uint32_t)host[data_offset + 6U] << 16U) |
            ((uint32_t)host[data_offset + 7U] << 24U);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI slot0 data word0",
                       word0);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI slot0 data word1",
                       word1);
    }
}

static void runner_storahci_log_command_history(void) {
    uint32_t count = guest.debug_ahci_trace_count;
    uint32_t start = count < DRIVER_COMPAT_X64_DEBUG_AHCI_TRACE_MAX
        ? 0U : guest.debug_ahci_trace_next;
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI submitted command count",
                   count);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI PxCI candidates",
                   guest.debug_ahci_submission_candidates);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI DMA lookup misses",
                   guest.debug_ahci_dma_lookup_misses);
    for (uint32_t i = 0U; i < count; ++i) {
        uint32_t index = (start + i) %
                         DRIVER_COMPAT_X64_DEBUG_AHCI_TRACE_MAX;
        const driver_compat_x64_ahci_trace_t *trace =
            &guest.debug_ahci_trace[index];
        uint64_t identity = ((uint64_t)i << 32U) |
            ((uint64_t)trace->port << 16U) | trace->slot;
        uint64_t command = ((uint64_t)i << 32U) |
            ((uint64_t)trace->cfis[0] << 24U) |
            ((uint64_t)trace->cfis[2] << 16U) |
            ((uint64_t)trace->cfis[3] << 8U) | trace->cfis[12];
        uint64_t lba = ((uint64_t)trace->cfis[11] << 40U) |
            ((uint64_t)trace->cfis[10] << 32U) |
            ((uint64_t)trace->cfis[9] << 24U) |
            ((uint64_t)trace->cfis[8] << 16U) |
            ((uint64_t)trace->cfis[7] << 8U) | trace->cfis[6];
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI submitted command id",
                       identity);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI submitted command header",
                       trace->command_header_flags);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI submitted command RIP",
                       trace->guest_rip);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI submit HBA GHC",
                       trace->hba_ghc);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI submit PxCMD",
                       trace->port_command);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI submit PxIS",
                       trace->port_irq_status);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI submit PxIE",
                       trace->port_irq_mask);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI submit PxTFD",
                       trace->port_task_file);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI submit PxSIG",
                       trace->port_signature);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI submit PxSSTS",
                       trace->port_sstatus);
        (void)syscall2(
            SYS_DEBUG_U64,
            (uint64_t)"windows StorAHCI submit PxCI before write",
            trace->port_command_issue_before);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI submitted CFIS opcode",
                       command);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI submitted CFIS LBA",
                       lba);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI submitted CTBA",
                       trace->command_table_iova);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI command table available",
                       trace->command_table_available);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI first PRDT available",
                       trace->first_prdt_available);
        if (trace->first_prdt_available) {
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows StorAHCI first PRDT IOVA",
                           trace->first_prdt_iova);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows StorAHCI first PRDT bytes",
                           trace->first_prdt_byte_count);
        }
    }
    uint32_t write_count = guest.debug_mmio_write_trace_count;
    uint32_t write_start = write_count <
            DRIVER_COMPAT_X64_DEBUG_MMIO_WRITE_TRACE_MAX
        ? 0U : guest.debug_mmio_write_trace_next;
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI MMIO write count",
                   write_count);
    for (uint32_t i = 0U; i < write_count; ++i) {
        uint32_t index = (write_start + i) %
            DRIVER_COMPAT_X64_DEBUG_MMIO_WRITE_TRACE_MAX;
        const driver_compat_x64_mmio_write_trace_t *trace =
            &guest.debug_mmio_write_trace[index];
        uint64_t id_width = ((uint64_t)i << 32U) | trace->width;
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI MMIO write id/width",
                       id_width);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI MMIO write address",
                       trace->address);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI MMIO write region base",
                       trace->region_guest_base);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI MMIO write value",
                       trace->value);
    }
}

/* Observe, but do not dispatch or ACK, an IRQ while a serialized timer
 * callback is running.  The private endpoint is a one-event bounded queue:
 * after one validated event is retained, leave any further messages queued
 * for the normal service path rather than overwriting trusted state. */
static int runner_storport_irq_observe_deferred(void) {
    ipc_msg_t event = {0};
    uint32_t message_id;
    runner_storport_irq_route_t route;
    if (!storport_irq_bound || storport_irq_cap_handle < 0 ||
        storport_irq_endpoint_cap_handle < 0)
        return 0;
    if (storport_deferred_irq.active == 1U) return 1;
    if (storport_deferred_irq.active != 0U) return -1;
    int receive_result = runner_storport_irq_poll(&event, &message_id);
    if (receive_result <= 0) return receive_result;
    if (runner_storport_irq_route(message_id, &route)) return -1;
    storport_deferred_irq = (runner_storport_deferred_irq_t){
        .active = 1U,
        .irq_cap_handle = (uint32_t)route.cap,
        .endpoint_cap_handle = (uint32_t)route.endpoint,
        .message_id = message_id,
        .event = event,
    };
    return 1;
}

static void runner_storport_irq_log_deferred_observation(void) {
    uint32_t observed = storport_deferred_irq.active == 1U ? 1U : 0U;
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport deferred IRQ observed",
                   observed);
    if (!observed) return;
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport deferred IRQ handle",
                   storport_deferred_irq.irq_cap_handle);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport deferred IRQ endpoint",
                   storport_deferred_irq.endpoint_cap_handle);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport deferred IRQ tag",
                   storport_deferred_irq.event.data[2]);
}

#if OS_WINDOWS_DRIVER_NATIVE_DBT && defined(__x86_64__)
static driver_compat_code_cache_t native_cache =
    DRIVER_COMPAT_CODE_CACHE_INIT;
static uint8_t native_code_buffer[DRIVER_COMPAT_CODE_CACHE_MAX_BYTES];
#endif

#if OS_WINDOWS_DRIVER_NATIVE_DBT && defined(__x86_64__)
static driver_compat_windows_module_step_result_t runner_module_step_cached(void) {
    return driver_compat_windows_module_step_native(
        &module, &native_cache, native_code_buffer,
        sizeof(native_code_buffer), OS_WINDOWS_DRIVER_MEMORY_BROKER_CAP,
        DRIVER_COMPAT_RUNNER_NATIVE_STAGING,
        DRIVER_COMPAT_RUNNER_NATIVE_CODE);
}
#else
static driver_compat_windows_module_step_result_t runner_module_step_cached(void) {
    return driver_compat_windows_module_step(&module);
}
#endif

static driver_compat_windows_module_step_result_t runner_module_step(void) {
    driver_context.storport_clock_ticks = syscall0(SYS_CLOCK_TICKS);
    return runner_module_step_cached();
}

static int runner_destroy_native_cache(void) {
#if OS_WINDOWS_DRIVER_NATIVE_DBT && defined(__x86_64__)
    if (native_cache.active)
        return driver_compat_code_cache_destroy(&native_cache);
#endif
    return 0;
}

static uint64_t runner_deadline_after_ticks(uint64_t interval_ticks) {
    uint64_t now = syscall0(SYS_CLOCK_TICKS);
    return now > UINT64_MAX - interval_ticks
        ? UINT64_MAX
        : now + interval_ticks;
}

static int runner_storport_timer_drain(uint64_t deadline_ticks) {
    uint64_t next_irq_observe_tick = syscall0(SYS_CLOCK_TICKS);
    storport_timer_diagnostic = (runner_storport_timer_diagnostic_t){
        .timer_index = DRIVER_COMPAT_WINDOWS_STORPORT_TIMER_MAX,
        .last_module_step = INT32_MIN,
        .drain_deadline_ticks = deadline_ticks,
    };
    for (uint32_t callbacks = 0U; callbacks < 256U;) {
        uint64_t now = syscall0(SYS_CLOCK_TICKS);
        uint64_t earliest = UINT64_MAX;
        uint32_t timer_index = DRIVER_COMPAT_WINDOWS_STORPORT_TIMER_MAX;
        if (deadline_ticks && now >= deadline_ticks) {
            runner_storport_timer_diagnostic_capture(
                RUNNER_STORPORT_TIMER_DRAIN_OUTER_DEADLINE);
            return -1;
        }
        if (driver_context.storport_timer_count >
            DRIVER_COMPAT_WINDOWS_STORPORT_TIMER_MAX) {
            runner_storport_timer_diagnostic_capture(
                RUNNER_STORPORT_TIMER_DRAIN_BAD_TIMER_COUNT);
            return -1;
        }
        for (uint32_t i = 0U;
             i < DRIVER_COMPAT_WINDOWS_STORPORT_TIMER_MAX; ++i) {
            const driver_compat_windows_storport_timer_t *timer =
                &driver_context.storport_timers[i];
            if (!timer->initialized || !timer->pending) continue;
            if (timer->running || !timer->callback ||
                timer->deadline_ticks < earliest) {
                if (timer->running || !timer->callback) {
                    storport_timer_diagnostic.timer_index = i;
                    storport_timer_diagnostic.timer_callback =
                        timer->callback;
                    storport_timer_diagnostic.timer_scheduled_deadline =
                        timer->deadline_ticks;
                    storport_timer_diagnostic.start_ticks = now;
                    runner_storport_timer_diagnostic_capture(
                        RUNNER_STORPORT_TIMER_DRAIN_BAD_TIMER_ENTRY);
                    return -1;
                }
                earliest = timer->deadline_ticks;
                timer_index = i;
            }
        }
        if (timer_index == DRIVER_COMPAT_WINDOWS_STORPORT_TIMER_MAX) {
            storport_timer_diagnostic.callback_count = callbacks;
            int irq_result = runner_storport_irq_pump(deadline_ticks);
            if (irq_result < 0) {
                runner_storport_timer_diagnostic_capture(
                    RUNNER_STORPORT_TIMER_DRAIN_BAD_DEFERRED_IRQ);
                return -1;
            }
            /* An ISR or its DPC can arm the next port-start timer. Keep
             * pumping until both the Storport timer queue and hardware event
             * queue stay idle in the same serialized bring-up pass. */
            if (irq_result > 0) continue;
            runner_storport_irq_log_deferred_observation();
            return 0;
        }
        if (earliest > now) {
            (void)syscall1(SYS_YIELD, 0U);
            continue;
        }
        const driver_compat_windows_storport_timer_t *timer =
            &driver_context.storport_timers[timer_index];
        storport_timer_diagnostic.timer_index = timer_index;
        storport_timer_diagnostic.timer_callback = timer->callback;
        storport_timer_diagnostic.timer_scheduled_deadline =
            timer->deadline_ticks;
        storport_timer_diagnostic.start_ticks = now;
        storport_timer_diagnostic.callback_deadline_ticks =
            runner_deadline_after_ticks(
                DRIVER_COMPAT_RUNNER_STORPORT_TIMER_CALLBACK_MAX_TICKS);
        storport_timer_diagnostic.callback_count = callbacks + 1U;
        storport_timer_diagnostic.last_module_step = INT32_MIN;
        if (driver_compat_windows_module_storport_timer(
                &module, timer_index,
                DRIVER_COMPAT_RUNNER_DPC_FUEL) != 0) {
            runner_storport_timer_diagnostic_capture(
                RUNNER_STORPORT_TIMER_DRAIN_START_FAILED);
            return -1;
        }
        uint32_t steps_since_yield = 0U;
        while (module.state ==
               DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_TIMER_RUNNING) {
            if (!steps_since_yield &&
                syscall0(SYS_CLOCK_TICKS) >=
                    storport_timer_diagnostic.callback_deadline_ticks) {
                runner_storahci_log_flags_sample(
                    "windows StorAHCI LogFlags at timer deadline");
                runner_storahci_port0_ssts_sample(
                    "windows StorAHCI PxSSTS0 at timer deadline");
                runner_storport_timer_diagnostic_capture(
                    RUNNER_STORPORT_TIMER_DRAIN_CALLBACK_DEADLINE);
                return -1;
            }
            driver_compat_windows_module_step_result_t step =
                runner_module_step();
            storport_timer_diagnostic.last_module_step = (int32_t)step;
            if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
                step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR) {
                runner_storport_timer_diagnostic_capture(
                    RUNNER_STORPORT_TIMER_DRAIN_CALLBACK_STEP_FAILED);
                return -1;
            }
            if (step ==
                DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_TIMER_COMPLETE)
                break;
            if (step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED) {
                runner_storport_timer_diagnostic_capture(
                    RUNNER_STORPORT_TIMER_DRAIN_CALLBACK_STEP_UNEXPECTED);
                return -1;
            }
            if (++steps_since_yield >=
                DRIVER_COMPAT_RUNNER_STORPORT_TIMER_STEP_BATCH) {
                /* A translated basic block is a bounded guest quantum.
                 * Batch a small number before entering the scheduler so
                 * slow DBT callbacks can make progress without monopolizing
                 * this user thread or delaying deferred IRQ observation. */
                (void)syscall1(SYS_YIELD, 0U);
                uint64_t observed_now = syscall0(SYS_CLOCK_TICKS);
                if (observed_now >= next_irq_observe_tick) {
                    if (runner_storport_irq_observe_deferred() < 0) {
                        runner_storport_timer_diagnostic_capture(
                            RUNNER_STORPORT_TIMER_DRAIN_BAD_DEFERRED_IRQ);
                        return -1;
                    }
                    next_irq_observe_tick = observed_now == UINT64_MAX
                        ? UINT64_MAX : observed_now + 1U;
                }
                steps_since_yield = 0U;
            }
        }
        if (module.state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE) {
            runner_storport_timer_diagnostic_capture(
                RUNNER_STORPORT_TIMER_DRAIN_CALLBACK_STATE);
            return -1;
        }
        if (guest.state != DRIVER_COMPAT_X64_HALTED) {
            runner_storport_timer_diagnostic_capture(
                RUNNER_STORPORT_TIMER_DRAIN_GUEST_STATE);
            return -1;
        }
        if (runner_guest_irql_quiescent() == 0) {
            runner_storport_timer_diagnostic_capture(
                RUNNER_STORPORT_TIMER_DRAIN_IRQL_NOT_QUIESCENT);
            return -1;
        }
        if (runner_storport_irq_pump(deadline_ticks) < 0) {
            runner_storport_timer_diagnostic_capture(
                RUNNER_STORPORT_TIMER_DRAIN_BAD_DEFERRED_IRQ);
            return -1;
        }
        ++callbacks;
    }
    storport_timer_diagnostic.callback_count = 256U;
    runner_storport_timer_diagnostic_capture(
        RUNNER_STORPORT_TIMER_DRAIN_CALLBACK_LIMIT);
    return -1;
}

static int runner_dpc_service_one_mode(uint64_t deadline_ticks, int interrupt_passive) {
    driver_compat_windows_dpc_entry_t dpc = {0};
    driver_compat_x64_interrupt_frame_t frame = {0};
    uint64_t callback_deadline = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_DPC_MAX_TICKS);
    if (interrupt_passive &&
        (module.state != DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_PASSIVE_INITIALIZE_RUNNING ||
         guest.state != DRIVER_COMPAT_X64_RUNNING || !runner_guest_irql_quiescent()))
        return 0;
    int take_result = driver_compat_windows_shim_dpc_take_next(
        &driver_context, &dpc);
    if (take_result <= 0) return take_result;
    if (!deadline_ticks || callback_deadline < deadline_ticks)
        deadline_ticks = callback_deadline;
    if (syscall0(SYS_CLOCK_TICKS) >= deadline_ticks) {
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"Storport DPC failure stage", 1U);
        return -1;
    }
    if ((interrupt_passive
         ? driver_compat_windows_module_invoke_dpc_passive(
               &module, &dpc, DRIVER_COMPAT_RUNNER_DPC_FUEL, &frame)
         : driver_compat_windows_module_invoke_dpc(
               &module, &dpc, DRIVER_COMPAT_RUNNER_DPC_FUEL)) != 0) {
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"Storport DPC failure stage", 2U);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"Storport DPC guest RIP", guest.rip);
        return -1;
    }
    uint32_t dpc_steps = 0U;
    while (module.state == DRIVER_COMPAT_WINDOWS_MODULE_DPC_RUNNING) {
        /* Clock checks and yields are amortized over bounded batches. The
         * guest fuel budget still applies to every callback. */
        uint64_t now = driver_context.storport_clock_ticks;
        int check_clock = (dpc_steps &
            (DRIVER_COMPAT_RUNNER_STORPORT_DPC_STEP_BATCH - 1U)) == 0U;
        if (check_clock) {
            now = syscall0(SYS_CLOCK_TICKS);
            driver_context.storport_clock_ticks = now;
        }
        if (check_clock && deadline_ticks && now >= deadline_ticks) {
            uint8_t rip_bytes[8] = {0};
            uint64_t rip_byte_word = 0U;
            int rip_read = driver_compat_x64_guest_copy_from(
                &guest, guest.rip, rip_bytes, sizeof(rip_bytes));
            if (rip_read == 0) {
                for (uint32_t i = 0U; i < sizeof(rip_bytes); ++i)
                    rip_byte_word |= (uint64_t)rip_bytes[i] << (i * 8U);
            }
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC failure stage", 3U);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC step count", dpc_steps);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC guest RIP", guest.rip);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC RIP is boundary",
                           (uint64_t)driver_compat_x64_is_verified_entry(
                               &guest, guest.rip));
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC RIP bytes",
                           rip_byte_word);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC RIP bytes readable",
                           (uint64_t)(rip_read == 0));
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC fuel remaining",
                           guest.fuel_remaining);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC RAX",
                           guest.gpr[DRIVER_COMPAT_X64_RAX]);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC RBX",
                           guest.gpr[DRIVER_COMPAT_X64_RBX]);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC RCX",
                           guest.gpr[DRIVER_COMPAT_X64_RCX]);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC RDX",
                           guest.gpr[DRIVER_COMPAT_X64_RDX]);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC RFLAGS",
                           guest.rflags);
            return -1;
        }
        driver_compat_windows_module_step_result_t step = runner_module_step_cached();
        ++dpc_steps;
        if (dpc_steps <= 8U) {
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC sample step", dpc_steps);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC sample RIP", guest.rip);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC sample RCX",
                           guest.gpr[DRIVER_COMPAT_X64_RCX]);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC sample fuel",
                           guest.fuel_remaining);
        }
        if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
            step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR) {
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC failure stage", 4U);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC step result",
                           (uint64_t)(int64_t)step);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC guest RIP", guest.rip);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC guest fault",
                           guest.fault);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC callback RAX",
                           guest.gpr[DRIVER_COMPAT_X64_RAX]);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC callback IRQL",
                           driver_context.current_irql);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC callback spinlock depth",
                           driver_context.spinlock_depth);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC callback IRQL depth",
                           driver_context.irql_depth);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC callback guest RFLAGS",
                           guest.rflags);
            return -1;
        }
        if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_DPC_COMPLETE) break;
        if (step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED) {
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC failure stage", 5U);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport DPC step result",
                           (uint64_t)(int64_t)step);
            return -1;
        }
        if ((dpc_steps & (DRIVER_COMPAT_RUNNER_STORPORT_DPC_STEP_BATCH - 1U)) == 0U)
            (void)syscall1(SYS_YIELD, 0U);
    }
    if (module.state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        guest.state != DRIVER_COMPAT_X64_HALTED ||
        runner_guest_irql_quiescent() == 0) {
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"Storport DPC failure stage", 6U);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"Storport DPC module state",
                       (uint64_t)module.state);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"Storport DPC guest RIP", guest.rip);
        return -1;
    }
    if (driver_compat_windows_shim_dpc_complete(
            &driver_context, dpc.guest_address) != 0) {
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"Storport DPC failure stage", 7U);
        return -1;
    }
    if (interrupt_passive) {
        if (driver_compat_x64_interrupt_resume(module.instance, &frame) != 0)
            return -1;
        module.state = DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_PASSIVE_INITIALIZE_RUNNING;
    }
    return 1;
}

static int runner_dpc_drain_mode(uint64_t deadline_ticks, int interrupt_passive) {
    if (interrupt_passive) {
        int pending = driver_compat_windows_shim_dpc_has_pending(&driver_context);
        if (pending <= 0) return pending;
    }
    uint64_t drain_deadline = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_DPC_DRAIN_MAX_TICKS);
    if (!deadline_ticks || drain_deadline < deadline_ticks)
        deadline_ticks = drain_deadline;
    for (uint32_t i = 0U; i < DRIVER_COMPAT_WINDOWS_DPC_MAX; ++i) {
        int result = runner_dpc_service_one_mode(deadline_ticks, interrupt_passive);
        if (result < 0) return -1;
        if (result == 0) return 0;
    }
    return driver_compat_windows_shim_dpc_has_pending(&driver_context) == 0
        ? 0 : -1;
}

static int runner_dpc_drain_until(uint64_t deadline_ticks) {
    return runner_dpc_drain_mode(deadline_ticks, 0);
}

static int runner_dpc_drain(void) {
    return runner_dpc_drain_until(0U);
}

static int runner_work_item_service_one(uint64_t deadline_ticks) {
    driver_compat_windows_work_item_entry_t item = {0};
    int pending = driver_compat_windows_shim_work_item_has_pending(
        &driver_context);
    if (pending < 0) return -1;
    if (!pending) return 0;
    if (module.state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        guest.state != DRIVER_COMPAT_X64_HALTED ||
        !runner_guest_irql_quiescent())
        return 0; /* defer queued item until guest reaches quiescent halt */
    uint64_t callback_deadline = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_WORK_ITEM_MAX_TICKS);
    int take_result = driver_compat_windows_shim_work_item_take_next(
        &driver_context, &item);
    if (take_result != 1) return take_result < 0 ? -1 : 0;
    if (!deadline_ticks || callback_deadline < deadline_ticks)
        deadline_ticks = callback_deadline;
    if (syscall0(SYS_CLOCK_TICKS) >= deadline_ticks) return -1;
    uint64_t cb_a1, cb_a2, cb_a3;
    if (item.kind == 2U) {
        /* ExQueueWorkItem PWORKER_THREAD_ROUTINE(Parameter) in RCX. */
        cb_a1 = item.context_arg; cb_a2 = 0U; cb_a3 = 0U;
    } else if (item.kind & 0x100U) {
        /* IO_WORKITEM_ROUTINE_EX(IoObject, Context, IoWorkItem). */
        cb_a1 = item.device_object; cb_a2 = item.context_arg; cb_a3 = item.handle;
    } else {
        /* IO_WORKITEM_ROUTINE(DeviceObject, Context). */
        cb_a1 = item.device_object; cb_a2 = item.context_arg; cb_a3 = 0U;
    }
    if (driver_compat_windows_module_invoke_work_item(
            &module, item.callback, cb_a1, cb_a2, cb_a3,
            DRIVER_COMPAT_RUNNER_FUEL) != 0) {
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"WorkItem callback invoke failed RIP", guest.rip);
        return -1;
    }
    uint32_t wi_steps = 0U;
    while (module.state == DRIVER_COMPAT_WINDOWS_MODULE_WORK_ITEM_RUNNING) {
        if ((wi_steps & (DRIVER_COMPAT_RUNNER_STORPORT_DPC_STEP_BATCH - 1U)) == 0U &&
            deadline_ticks && syscall0(SYS_CLOCK_TICKS) >= deadline_ticks) {
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"WorkItem callback deadline RIP", guest.rip);
            return -1;
        }
        driver_compat_windows_module_step_result_t step =
            runner_module_step_cached();
        ++wi_steps;
        if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
            step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR) {
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"WorkItem callback failed guest fault",
                           guest.fault);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"WorkItem callback failed IRQL",
                           driver_context.current_irql);
            return -1;
        }
        if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_WORK_ITEM_COMPLETE) break;
        if (step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED) {
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"WorkItem callback bad step result",
                           (uint64_t)(int64_t)step);
            return -1;
        }
        if ((wi_steps & (DRIVER_COMPAT_RUNNER_STORPORT_DPC_STEP_BATCH - 1U)) == 0U)
            (void)syscall1(SYS_YIELD, 0U);
    }
    if (module.state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        guest.state != DRIVER_COMPAT_X64_HALTED ||
        !runner_guest_irql_quiescent() ||
        driver_compat_windows_shim_work_item_complete(
            &driver_context, item.handle) != 0)
        return -1;
    return 1;
}

static int runner_work_item_drain(void) {
    uint64_t drain_deadline = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_DPC_DRAIN_MAX_TICKS);
    for (uint32_t i = 0; i < DRIVER_COMPAT_RUNNER_WORK_ITEM_DRAIN_MAX; ++i) {
        int result = runner_work_item_service_one(drain_deadline);
        if (result < 0) return -1;
        if (result == 0) return 0;
    }
    return driver_compat_windows_shim_work_item_has_pending(
               &driver_context) == 0 ? 0 : -1;
}

static int runner_abort_module(void) {
    if (runner_destroy_native_cache() != 0) return -1;
    return driver_compat_windows_module_abort(&module);
}

typedef struct {
    uint64_t owner_group;
    uint64_t device_object;
    uint64_t file_object;
    uint32_t token;
    uint32_t active;
    uint32_t cleanup_completed;
    uint32_t close_completed;
    int32_t close_dispatch_status;
    int32_t close_io_status;
    uint64_t close_information;
} runner_session_t;

static runner_session_t sessions[DRIVER_COMPAT_RUNNER_SESSION_MAX];
static uint32_t next_session_token = 1U;

static int runner_storport_pool_cleanup(void) {
    if (driver_context.storport_pool_allocation_count >
        DRIVER_COMPAT_WINDOWS_STORPORT_POOL_MAX)
        return -1;
    if (!driver_context.storport_pool_allocation_count) return 0;
    if (guest.state != DRIVER_COMPAT_X64_HALTED) return -1;
    while (driver_context.storport_pool_allocation_count) {
        uint32_t index = driver_context.storport_pool_allocation_count - 1U;
        uint64_t address = driver_context.storport_pool_allocations[index];
        if (!address ||
            driver_compat_x64_guest_heap_free_quiescent(
                &guest, address) != 0)
            return -1;
        driver_context.storport_pool_allocations[index] = 0U;
        driver_context.storport_pool_allocation_count = index;
    }
    return 0;
}

static int runner_storport_registry_cleanup(void) {
    if (!driver_context.storport_registry_buffer &&
        !driver_context.storport_registry_buffer_size)
        return 0;
    if (!driver_context.storport_registry_buffer ||
        !driver_context.storport_registry_buffer_size ||
        guest.state != DRIVER_COMPAT_X64_HALTED ||
        driver_compat_x64_guest_heap_free_quiescent(
            &guest, driver_context.storport_registry_buffer) != 0)
        return -1;
    driver_context.storport_registry_buffer = 0;
    driver_context.storport_registry_buffer_size = 0;
    return 0;
}

static int runner_dma_cleanup(void) {
    driver_compat_windows_dma_allocation_t *allocation =
        &driver_context.uncached_extension;
    int result = 0;
    if (!allocation->active) return 0;
    if (allocation->active != 1U ||
        allocation->cpu_mapped > 1U || allocation->dma_mapped > 1U ||
        allocation->object_cap >= CAP_HANDLE_LIMIT || !allocation->pages ||
        driver_context.device_cap_handle >= CAP_HANDLE_LIMIT)
        return -1;

    if (allocation->region_installed &&
        (guest.state == DRIVER_COMPAT_X64_HALTED ||
         guest.state == DRIVER_COMPAT_X64_SERVICING_HOSTCALL)) {
        if (driver_compat_x64_dma_region_remove(
                &guest, allocation->guest_base) != 0) {
            result = -1;
        } else {
            allocation->region_installed = 0U;
        }
    }

    driver_dma_buffer_t buffer = {
        .object_cap = allocation->object_cap,
        .device_cap = driver_context.device_cap_handle,
        .virtual_base = allocation->host_base,
        .iova = allocation->iova,
        .pages = allocation->pages,
        .dma_offset_pages = 0U,
        .dma_pages = allocation->pages,
        .cpu_mapped = allocation->cpu_mapped,
        .dma_mapped = allocation->dma_mapped,
    };
    if (driver_dma_buffer_destroy(driver_context.device_cap_handle,
                                  &buffer) != 0) {
        allocation->object_cap = buffer.object_cap;
        allocation->cpu_mapped = buffer.cpu_mapped;
        allocation->dma_mapped = buffer.dma_mapped;
        return -1;
    }
    allocation->active = 0U;
    allocation->cpu_mapped = 0U;
    allocation->dma_mapped = 0U;
    allocation->guest_base = 0U;
    allocation->host_base = 0U;
    allocation->iova = 0U;
    allocation->requested_size = 0U;
    allocation->pages = 0U;
    allocation->object_cap = 0U;
    allocation->region_installed = 0U;
    driver_context.dma_active_pages = 0U;
    return result;
}

static int runner_map_module_image(const void **image_out,
                                  uint64_t *size_out) {
    if (!image_out || !size_out) return -1;
    *image_out = 0;
    *size_out = 0U;
#if OS_WINDOWS_DRIVER_MODULE_IMAGE_CAP_HANDLE != 0xffffffffU
    const uint64_t image_size = OS_WINDOWS_DRIVER_MODULE_IMAGE_SIZE;
    const uint64_t expected_pages = (image_size + 4095U) / 4096U;
    const uint64_t mapping_bytes = expected_pages * 4096U;
    const uint64_t mapping_base =
        DRIVER_COMPAT_RUNNER_MODULE_IMAGE_BASE;
    const uint64_t mapping_end = mapping_base + mapping_bytes;
    if (runner_module_image_mapped || runner_module_image_mapping_base ||
        image_size != OS_WINDOWS_DRIVER_MODULE_MAX_BYTES ||
        image_size < 0x100U ||
        image_size > (64ULL * 1024ULL * 1024ULL) ||
        !expected_pages || mapping_end <= mapping_base ||
        mapping_end > DRIVER_COMPAT_RUNNER_USER_VA_LIMIT ||
        mapping_base <= DRIVER_COMPAT_RUNNER_NATIVE_CODE +
                            (64ULL * 1024ULL * 1024ULL) ||
        mapping_end > DRIVER_COMPAT_WINDOWS_MMIO_HOST_BASE)
        return -1;
    /* Keep the image inside the dedicated gap after the native DBT cache and
     * before the first hardware mapping window. The 64 MiB guard also covers
     * the runner's entire configured DBT cache range. */
    if (syscall1(SYS_MEMOBJ_GET_PAGES,
                 OS_WINDOWS_DRIVER_MODULE_IMAGE_CAP_HANDLE) != expected_pages ||
        (int64_t)syscall3(SYS_MEMOBJ_MAP,
                          OS_WINDOWS_DRIVER_MODULE_IMAGE_CAP_HANDLE,
                          mapping_base, 0U) != 0)
        return -1;
    runner_module_image_mapping_base = mapping_base;
    runner_module_image_mapped = 1U;
    *image_out = (const void *)(uintptr_t)mapping_base;
    *size_out = image_size;
    return 0;
#else
    const uint64_t module_start = (uint64_t)(uintptr_t)
        driver_compat_embedded_module_start;
    const uint64_t module_end = (uint64_t)(uintptr_t)
        driver_compat_embedded_module_end;
    if (module_end <= module_start ||
        module_end - module_start > OS_WINDOWS_DRIVER_MODULE_MAX_BYTES)
        return -1;
    *image_out = driver_compat_embedded_module_start;
    *size_out = module_end - module_start;
    return 0;
#endif
}

static int runner_unmap_module_image(void) {
#if OS_WINDOWS_DRIVER_MODULE_IMAGE_CAP_HANDLE != 0xffffffffU
    if (!runner_module_image_mapped)
        return runner_module_image_mapping_base ? -1 : 0;
    if (runner_module_image_mapped != 1U ||
        runner_module_image_mapping_base !=
            DRIVER_COMPAT_RUNNER_MODULE_IMAGE_BASE ||
        (int64_t)syscall2(SYS_MEMOBJ_UNMAP,
                          OS_WINDOWS_DRIVER_MODULE_IMAGE_CAP_HANDLE,
                          runner_module_image_mapping_base) != 0)
        return -1;
    runner_module_image_mapping_base = 0;
    runner_module_image_mapped = 0U;
#endif
    return 0;
}

static __attribute__((noreturn)) void runner_exit(uint64_t status) {
    if (runner_unmap_module_image() != 0 && status == 0U) status = 24U;
    int cache_cleanup_failed = runner_destroy_native_cache() != 0;
    int resource_cleanup_failed = 0;
    if (cache_cleanup_failed) status = 19U;
    if (storport_irq_bound && storport_irq_cap_handle >= 0 &&
        (int64_t)syscall1(SYS_IRQ_UNBIND,
                          (uint32_t)storport_irq_cap_handle) == 0)
        storport_irq_bound = 0U;
    if (driver_context.device_cap_handle < CAP_HANDLE_LIMIT &&
        driver_context.mmio_cap_handle < CAP_HANDLE_LIMIT) {
        if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                              driver_context.device_cap_handle, 0U) != 0)
            resource_cleanup_failed = 1;
        if (driver_pci_command_update(driver_context.device_cap_handle, 0U,
                                      DRIVER_COMPAT_RUNNER_PCI_COMMAND_MEMORY) != 0)
            resource_cleanup_failed = 1;
    }
    if (storport_workspace_address &&
        guest.state == DRIVER_COMPAT_X64_HALTED &&
        runner_storport_workspace_release() != 0)
        resource_cleanup_failed = 1;
    if (runner_storport_pool_cleanup() != 0)
        resource_cleanup_failed = 1;
    if (runner_storport_registry_cleanup() != 0)
        resource_cleanup_failed = 1;
    if (driver_compat_windows_shim_cleanup_storport_dma(
            &driver_context, &guest) != 0)
        resource_cleanup_failed = 1;
    if (runner_dma_cleanup() != 0)
        resource_cleanup_failed = 1;
    if (resource_cleanup_failed && !cache_cleanup_failed) status = 18U;
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows driver runner exit status", status);
    (void)syscall1(SYS_THREAD_EXIT, status);
    for (;;) (void)syscall1(SYS_YIELD, 0);
}

static void runner_log(const char *message) {
    (void)syscall1(SYS_DEBUG_LOG, (uint64_t)(uintptr_t)message);
}

static int runner_guest_irql_quiescent(void) {
    return driver_context.current_irql == 0U &&
           driver_context.spinlock_depth == 0U &&
           driver_context.irql_depth == 0U &&
           (guest.rflags & DRIVER_COMPAT_X64_RFLAGS_IF) != 0;
}

static int runner_mmio_initialize(void) {
    kernel_device_info_t device_info = {0};
    if (!driver_context.mmio_pages) {
        if (driver_context.mmio_cap_handle != UINT32_MAX ||
            driver_context.bar_index != UINT32_MAX ||
            driver_context.bar_offset_pages || driver_context.physical_base ||
            driver_context.active_mapping_count)
            return -1;
        if (driver_context.device_cap_handle == UINT32_MAX) return 0;
        return driver_context.device_cap_handle < CAP_HANDLE_LIMIT &&
               driver_pci_get_info(driver_context.device_cap_handle,
                                   &device_info) == 0
            ? 0 : -1;
    }
    if (driver_context.mmio_cap_handle >= CAP_HANDLE_LIMIT ||
        driver_context.device_cap_handle >= CAP_HANDLE_LIMIT ||
        driver_context.bar_index >= 6U ||
        driver_context.mmio_pages > 4096U ||
        driver_pci_get_info(driver_context.device_cap_handle,
                            &device_info) != 0)
        return -1;

    const kernel_device_bar_info_t *bar =
        &device_info.bars[driver_context.bar_index];
    uint64_t offset_bytes =
        (uint64_t)driver_context.bar_offset_pages *
        DRIVER_COMPAT_WINDOWS_MMIO_PAGE_SIZE;
    uint64_t mapping_bytes =
        (uint64_t)driver_context.mmio_pages *
        DRIVER_COMPAT_WINDOWS_MMIO_PAGE_SIZE;
    if (!(bar->flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (bar->flags & KERNEL_DEVICE_BAR_IO) ||
        (bar->base & (DRIVER_COMPAT_WINDOWS_MMIO_PAGE_SIZE - 1U)) ||
        bar->base > UINT64_MAX - offset_bytes ||
        offset_bytes > bar->size || mapping_bytes > bar->size - offset_bytes)
        return -1;
    driver_context.physical_base = bar->base + offset_bytes;
    return 0;
}

static void runner_write_u32(uint8_t *bytes, uint32_t value) {
    for (uint32_t i = 0; i < 4U; ++i)
        bytes[i] = (uint8_t)(value >> (i * 8U));
}

static void runner_write_u64(uint8_t *bytes, uint64_t value) {
    for (uint32_t i = 0; i < 8U; ++i)
        bytes[i] = (uint8_t)(value >> (i * 8U));
}

static uint32_t runner_read_u32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8U) |
           ((uint32_t)bytes[2] << 16U) | ((uint32_t)bytes[3] << 24U);
}

static uint64_t runner_read_u64(const uint8_t *bytes) {
    uint64_t value = 0;
    for (uint32_t i = 0; i < 8U; ++i)
        value |= (uint64_t)bytes[i] << (i * 8U);
    return value;
}

static int runner_storport_control_internal(uint8_t unit_control,
                                   uint32_t control_type,
                                   uint64_t parameters,
                                   uint32_t parameters_size,
                                   uint32_t *status_out,
                                   uint64_t filter_extension) {
    uint32_t status = UINT32_MAX;
    if (!status_out) return -1;
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport control unit flag",
                   unit_control);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport control type",
                   control_type);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport control parameter size",
                   parameters_size);
    if (parameters && parameters_size) {
        uint8_t parameter_prefix[16] = {0};
        uint32_t prefix_size = parameters_size < sizeof(parameter_prefix)
            ? parameters_size : (uint32_t)sizeof(parameter_prefix);
        if (driver_compat_x64_guest_copy_from(
                &guest, parameters, parameter_prefix, prefix_size) == 0) {
            uint64_t first_word = 0U;
            uint64_t second_word = 0U;
            for (uint32_t i = 0U; i < prefix_size && i < 8U; ++i)
                first_word |= (uint64_t)parameter_prefix[i] << (i * 8U);
            for (uint32_t i = 8U; i < prefix_size; ++i)
                second_word |= (uint64_t)parameter_prefix[i] <<
                               ((i - 8U) * 8U);
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows Storport control parameters 0..7",
                first_word);
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows Storport control parameters 8..15",
                second_word);
        }
    }
    int call_result = filter_extension
        ? driver_compat_windows_module_storport_filter_resources(
            &module, filter_extension, parameters, parameters_size,
            DRIVER_COMPAT_RUNNER_FUEL)
        : driver_compat_windows_module_storport_control(
            &module, unit_control, control_type, parameters,
            parameters_size, DRIVER_COMPAT_RUNNER_FUEL);
    if (call_result != 0) {
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport control call rejected",
                       (uint64_t)(int64_t)call_result);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport control module state",
                       module.state);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport control guest state",
                       module.instance->state);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport control adapter extension",
                       driver_context.storport_adapter_extension);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport control context IRQL",
                       driver_context.current_irql);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport control callback selected",
                       unit_control ? driver_context.storport.hw_unit_control
                                    : driver_context.storport.hw_adapter_control);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport control params accessible",
                       driver_compat_x64_guest_range_accessible(
                           &guest, parameters, parameters_size,
                           DRIVER_COMPAT_X64_MEMORY_READ |
                               DRIVER_COMPAT_X64_MEMORY_WRITE));
        return -1;
    }
    while (module.state ==
           DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_CONTROL_RUNNING) {
        driver_compat_windows_module_step_result_t step =
            runner_module_step();
        if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
            step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR) {
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport control failed state",
                           module.state);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport control failed RIP",
                           module.instance->rip);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport control fuel",
                           module.instance->fuel_remaining);
            return -1;
        }
        if (step ==
            DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_CONTROL_COMPLETE)
            break;
        if (step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED)
            return -1;
        (void)syscall1(SYS_YIELD, 0U);
    }
    if (module.state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        runner_guest_irql_quiescent() == 0 ||
        driver_compat_windows_module_take_storport_control_result(
            &module, &status) != 0 || status > 1U)
        return -1;
    *status_out = status;
    return 0;
}

static int runner_storport_control(uint8_t unit_control, uint32_t control_type,
                                 uint64_t parameters, uint32_t parameters_size,
                                 uint32_t *status_out) {
    return runner_storport_control_internal(unit_control, control_type,
        parameters, parameters_size, status_out, 0U);
}

/* Storport queries supported controls after HwInitialize and before I/O. */
static int runner_storport_prepare_unit(void) {
    enum { CONTROL_LIST_MAX = 32U, CONTROL_LIST_BYTES = 4U + CONTROL_LIST_MAX };
    uint8_t control_list[CONTROL_LIST_BYTES] = {0};
    uint64_t control_address = 0U;
    uint32_t control_status = UINT32_MAX;
    uint32_t control_stage = 1U;
    int result = -1;
    storport_unit_start_supported = 0U;
    storport_unit_pofx_power_info_supported = 0U;
    runner_write_u32(control_list, CONTROL_LIST_MAX);
    if (driver_compat_x64_guest_heap_alloc_quiescent(
            &guest, CONTROL_LIST_BYTES + 12U,
            &control_address) != 0 ||
        driver_compat_x64_guest_copy_to(
            &guest, control_address, control_list,
            sizeof(control_list)) != 0)
        goto out;

    if (driver_context.storport.hw_adapter_control) {
        control_stage = 2U;
        if (runner_storport_control(0U, 0U, control_address,
                                    sizeof(control_list),
                                    &control_status) != 0 ||
            control_status != 0U ||
            driver_compat_x64_guest_copy_from(
                &guest, control_address, control_list,
                sizeof(control_list)) != 0 ||
            runner_read_u32(control_list) != CONTROL_LIST_MAX)
            goto out;
        for (uint32_t i = 0U; i < CONTROL_LIST_MAX; ++i)
            if (control_list[4U + i] > 1U) goto out;
        uint32_t supported_controls = 0U;
        for (uint32_t i = 0U; i < 32U; ++i)
            supported_controls |=
                (uint32_t)control_list[4U + i] << i;
        (void)syscall2(
            SYS_DEBUG_U64,
            (uint64_t)"windows Storport adapter control bitmap",
            supported_controls);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport adapter controls queried",
                       1U);
    }

    if (driver_context.storport.hw_unit_control) {
        control_stage = 3U;
        for (uint32_t i = 0U; i < sizeof(control_list); ++i)
            control_list[i] = 0U;
        runner_write_u32(control_list, CONTROL_LIST_MAX);
        if (driver_compat_x64_guest_copy_to(
                &guest, control_address, control_list,
                sizeof(control_list)) != 0 ||
            runner_storport_control(1U, 0U, control_address,
                                    sizeof(control_list),
                                    &control_status) != 0 ||
            control_status != 0U ||
            driver_compat_x64_guest_copy_from(
                &guest, control_address, control_list,
                sizeof(control_list)) != 0 ||
            runner_read_u32(control_list) != CONTROL_LIST_MAX)
            goto out;
        for (uint32_t i = 0U; i < CONTROL_LIST_MAX; ++i)
            if (control_list[4U + i] > 1U) goto out;
        uint32_t supported_controls = 0U;
        for (uint32_t i = 0U; i < 32U; ++i)
            supported_controls |=
                (uint32_t)control_list[4U + i] << i;
        (void)syscall2(
            SYS_DEBUG_U64,
            (uint64_t)"windows Storport unit control bitmap",
            supported_controls);
        (void)syscall2(
            SYS_DEBUG_U64,
            (uint64_t)"windows Storport unit PoFx info supported",
            control_list[4U + 4U]);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport unit-start supported",
                       control_list[4U + 2U]);
        storport_unit_start_supported = control_list[4U + 2U];
        storport_unit_pofx_power_info_supported = control_list[4U + 4U];
    }
    control_stage = 0U;
    result = 0;

out:
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport control stage",
                   control_stage);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport control status",
                   control_status);
    if (control_address &&
        driver_compat_x64_guest_heap_free_quiescent(
            &guest, control_address) != 0)
        return -1;
    return result;
}

static int runner_storport_start_unit(void) {
    uint8_t address[12] = {0};
    uint64_t address_guest = 0U;
    uint32_t status = UINT32_MAX;
    int bus_master_enabled = 0;
    int result = -1;
    if (!storport_unit_start_supported) return 0;
    /* UnitStart can make StorAHCI ring the command-issue doorbell. Keep DMA
     * disabled between requests, but permit that synchronous control callback
     * to touch the HBA while the runner's bounded DMA lease is still active. */
    if (!driver_context.dma_active_pages ||
        driver_context.device_cap_handle >= CAP_HANDLE_LIMIT ||
        (int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                          driver_context.device_cap_handle, 1U) != 0)
        return -1;
    bus_master_enabled = 1;
    address[0] = 1U; /* STOR_ADDRESS_TYPE_BTL8 */
    runner_write_u32(address + 4U, 4U);
    if (driver_compat_x64_guest_heap_alloc_quiescent(
            &guest, sizeof(address), &address_guest) != 0 ||
        driver_compat_x64_guest_copy_to(
            &guest, address_guest, address, sizeof(address)) != 0 ||
        runner_storport_control(1U, 2U, address_guest,
                                sizeof(address), &status) != 0 ||
        status != 0U) {
        if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                              driver_context.device_cap_handle, 0U) != 0)
            return -1;
        bus_master_enabled = 0;
        goto out;
    }
    /* UnitStart may submit an asynchronous AHCI command and queue a DPC.
     * Retire an already-delivered MSI/DPC before issuing the first unit SRB,
     * using the normal callback deadline rather than a short polling budget. */
    int irq_result = runner_storport_irq_service_until(
        runner_deadline_after_ticks(
            DRIVER_COMPAT_RUNNER_STORPORT_ISR_MAX_TICKS));
    if (irq_result < 0) {
        if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                              driver_context.device_cap_handle, 0U) != 0)
            return -1;
        bus_master_enabled = 0;
        goto out;
    }
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport UnitStart IRQ drained",
                   (uint64_t)irq_result);
    if (bus_master_enabled &&
        (int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                          driver_context.device_cap_handle, 0U) != 0)
        return -1;
    bus_master_enabled = 0;
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport unit start status", status);
    result = 0;

out:
    if (bus_master_enabled &&
        (int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                          driver_context.device_cap_handle, 0U) != 0)
        return -1;
    if (address_guest &&
        driver_compat_x64_guest_heap_free_quiescent(
            &guest, address_guest) != 0)
        return -1;
    return result;
}

/* Storport's ScsiUnitPoFxPowerInfo callback receives a versioned power header
 * followed by IdlePowerEnabled. Report that runtime idle power management is
 * disabled in this runner; the miniport can then initialize the unit without
 * registering PoFx callbacks that this isolated environment does not expose. */
static int runner_storport_unit_power_info(void) {
    enum {
        STOR_POWER_CONTROL_HEADER_SIZE = 16U,
        STOR_POFX_UNIT_POWER_INFO_SIZE = 24U,
        STOR_ADDRESS_BTL8_SIZE = 12U,
        STOR_ADDRESS_STORAGE_SIZE = 16U,
    };
    uint8_t parameters[STOR_POFX_UNIT_POWER_INFO_SIZE] = {0};
    uint8_t address[STOR_ADDRESS_BTL8_SIZE] = {0};
    uint64_t allocation = 0U;
    uint64_t address_guest;
    uint64_t parameters_guest;
    uint32_t status = UINT32_MAX;
    int result = -1;

    if (!storport_unit_pofx_power_info_supported) return 0;
    if (driver_context.device_cap_handle >= CAP_HANDLE_LIMIT ||
        !driver_context.dma_active_pages ||
        (int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                          driver_context.device_cap_handle, 1U) != 0)
        return -1;

    address[0] = 1U; /* STOR_ADDRESS_TYPE_BTL8 */
    runner_write_u32(address + 4U, 4U);
    if (driver_compat_x64_guest_heap_alloc_quiescent(
            &guest, STOR_ADDRESS_STORAGE_SIZE + sizeof(parameters),
            &allocation) != 0)
        goto out;
    address_guest = allocation;
    parameters_guest = allocation + STOR_ADDRESS_STORAGE_SIZE;
    if (driver_compat_x64_guest_copy_to(
            &guest, address_guest, address, sizeof(address)) != 0)
        goto out;

    runner_write_u32(parameters, 1U); /* STOR_POWER_CONTROL_HEADER.Version */
    runner_write_u32(parameters + 4U, STOR_POFX_UNIT_POWER_INFO_SIZE);
    runner_write_u64(parameters + 8U, address_guest);
    parameters[STOR_POWER_CONTROL_HEADER_SIZE] = 0U; /* idle power disabled */
    if (driver_compat_x64_guest_copy_to(
            &guest, parameters_guest, parameters, sizeof(parameters)) != 0 ||
        runner_storport_control(1U, 4U, parameters_guest,
                                sizeof(parameters), &status) != 0 ||
        status != 0U)
        goto out;

    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport unit PoFx idle power enabled",
                   parameters[STOR_POWER_CONTROL_HEADER_SIZE]);
    result = 0;

out:
    if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                          driver_context.device_cap_handle, 0U) != 0)
        result = -1;
    if (allocation && driver_compat_x64_guest_heap_free_quiescent(
                          &guest, allocation) != 0)
        result = -1;
    return result;
}

static int runner_storport_inquiry_is_direct_access(
    const volatile uint8_t *inquiry, uint32_t transfer_length) {
    uint64_t raw_groups[5] = {0U, 0U, 0U, 0U, 0U};
    if (inquiry) {
        for (uint32_t i = 0U; i < 36U; ++i)
            raw_groups[i / 8U] |= (uint64_t)inquiry[i] <<
                ((i % 8U) * 8U);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport INQUIRY version",
                       inquiry[2]);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport INQUIRY removable",
                       (inquiry[1] >> 7U) & 1U);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport INQUIRY response length",
                       inquiry[4]);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport INQUIRY transfer length",
                       transfer_length);
        for (uint32_t i = 0U; i < 5U; ++i) {
            static const char *const raw_labels[5] = {
                "windows Storport INQUIRY raw bytes 00..07",
                "windows Storport INQUIRY raw bytes 08..15",
                "windows Storport INQUIRY raw bytes 16..23",
                "windows Storport INQUIRY raw bytes 24..31",
                "windows Storport INQUIRY raw bytes 32..35",
            };
            (void)syscall2(SYS_DEBUG_U64, (uint64_t)raw_labels[i],
                           raw_groups[i]);
        }
    }
    if (!inquiry || transfer_length < 36U ||
        (inquiry[0] & 0x1FU) != 0U ||
        inquiry[4] < 31U)
        return 0;
    /* Linux SCSI scan treats NUL as the end of a fixed-width INQUIRY string
     * and sanitizes every remaining byte in that field to spaces. Mirror that
     * input interpretation while still rejecting non-ASCII data before the
     * terminator, so an untouched/stale response cannot identify a disk. */
    static const uint8_t field_offsets[] = {8U, 16U, 32U};
    static const uint8_t field_lengths[] = {8U, 16U, 4U};
    for (uint32_t field = 0U;
         field < sizeof(field_offsets) / sizeof(field_offsets[0]); ++field) {
        int terminated = 0;
        for (uint32_t i = 0U; i < field_lengths[field]; ++i) {
            uint32_t offset = (uint32_t)field_offsets[field] + i;
            uint8_t byte = inquiry[offset];
            if (byte == 0U) {
                if (!terminated) {
                    (void)syscall2(
                        SYS_DEBUG_U64,
                        (uint64_t)"windows Storport INQUIRY NUL terminator offset",
                        offset);
                    (void)syscall2(
                        SYS_DEBUG_U64,
                        (uint64_t)"windows Storport INQUIRY NUL field index",
                        field);
                }
                terminated = 1;
                continue;
            }
            if (!terminated && (byte < 0x20U || byte > 0x7EU)) {
                (void)syscall2(
                    SYS_DEBUG_U64,
                    (uint64_t)"windows Storport INQUIRY first invalid offset",
                    offset);
                (void)syscall2(
                    SYS_DEBUG_U64,
                    (uint64_t)"windows Storport INQUIRY first invalid value",
                    byte);
                return 0;
            }
        }
    }
    return 1;
}

/* Select a capability present on this assigned PCI function. The current
 * runner can route MSI-X messages. Prefer MSI-X when both are available. */
static uint32_t runner_storport_pci_message_mode(void) {
    uint32_t pointer, header, mode = 0U;
    uint64_t visited = 0U;
    if (driver_pci_config_read(driver_context.device_cap_handle, 0x34U, 8U,
                               &pointer) != 0) return 0U;
    for (uint32_t i = 0U; pointer && i < 48U; ++i) {
        if (pointer < 0x40U || pointer > 0xFCU || (pointer & 3U) ||
            (visited & (1ULL << (pointer >> 2U)))) return 0U;
        visited |= 1ULL << (pointer >> 2U);
        if (driver_pci_config_read(driver_context.device_cap_handle, pointer,
                                   16U, &header) != 0) return 0U;
        if ((header & 0xFFU) == 0x11U) return OS_IRQ_MSI_MODE_MSIX;
        if ((header & 0xFFU) == 0x05U) mode = OS_IRQ_MSI_MODE_MSI;
        pointer = (header >> 8U) & 0xFFU;
    }
    return pointer ? 0U : mode;
}

static int runner_storport_irq_bind(void) {
    int64_t handle;
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport MSI device handle",
                   (uint64_t)(uint32_t)driver_context.device_cap_handle);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport MSI already bound",
                   storport_irq_bound);
    if (storport_irq_bound || storport_irq_cap_handle >= 0 ||
        storport_irq_endpoint_cap_handle >= 0 ||
        driver_context.device_cap_handle >= CAP_HANDLE_LIMIT ||
        (!module.storport_message_interrupt &&
         !driver_context.storport.hw_interrupt))
        return -1;

    handle = (int64_t)syscall0(SYS_EP_CREATE);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport MSI endpoint create",
                   (uint64_t)handle);
    if (handle < 0 || handle >= (int64_t)CAP_HANDLE_LIMIT) return -1;
    storport_irq_endpoint_cap_handle = (int32_t)handle;

    uint32_t mode = OS_IRQ_MSI_MODE_MSI;
    if (driver_context.storport.feature_support & 0x100U) {
        mode = runner_storport_pci_message_mode();
        if (!mode) goto fail;
    }
    handle = (int64_t)syscall2(
        SYS_IRQ_MSI, driver_context.device_cap_handle,
        mode);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport MSI capability create",
                   (uint64_t)handle);
    if (handle < 0 || handle >= (int64_t)CAP_HANDLE_LIMIT) goto fail;
    storport_irq_cap_handle = (int32_t)handle;

    int64_t bind_result = (int64_t)syscall2(
        SYS_IRQ_BIND, (uint32_t)storport_irq_cap_handle,
        (uint32_t)storport_irq_endpoint_cap_handle);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport MSI bind syscall",
                   (uint64_t)bind_result);
    if (bind_result != 0)
        goto fail;
    storport_irq_bound = 1U;
    storport_irq_route_count = 1U;
    storport_irq_next = 0U;
    /* Older kernels support a single interrupt without route metadata.
     * Additional messages require an exact kernel-reported table index. */
    if (runner_storport_irq_info(0U, storport_irq_cap_handle) == 0 &&
        mode == OS_IRQ_MSI_MODE_MSIX &&
        (module.storport_message_interrupt || storport_msix_probe_active)) {
        while (storport_irq_route_count < DRIVER_COMPAT_WINDOWS_STORPORT_MSI_MAX) {
            uint32_t id = storport_irq_route_count;
            int64_t cap = (int64_t)syscall2(SYS_IRQ_MSI,
                driver_context.device_cap_handle, OS_IRQ_MSI_MODE_MSIX);
            if (cap < 0 || cap >= (int64_t)CAP_HANDLE_LIMIT) break;
            int64_t ep = (int64_t)syscall0(SYS_EP_CREATE);
            if (ep < 0 || ep >= (int64_t)CAP_HANDLE_LIMIT) {
                (void)syscall2(SYS_CAP_REVOKE, cap, CAP_READ | CAP_WRITE);
                break;
            }
            if ((int64_t)syscall2(SYS_IRQ_BIND, cap, ep) != 0) {
                (void)syscall2(SYS_CAP_REVOKE, cap, CAP_READ | CAP_WRITE);
                (void)syscall2(SYS_CAP_REVOKE, ep, CAP_READ | CAP_WRITE | CAP_GRANT);
                break;
            }
            storport_extra_routes[id - 1U] =
                (runner_storport_irq_route_t){(int32_t)cap, (int32_t)ep, 1U};
            ++storport_irq_route_count;
            if (runner_storport_irq_info(id, (int32_t)cap) != 0 ||
                driver_context.storport_msi[id].mode != OS_IRQ_MSI_MODE_MSIX)
                goto fail;
        }
    }
    uint32_t msi_control = UINT32_MAX;
    uint32_t msi_address_low = UINT32_MAX;
    uint32_t msi_address_high = UINT32_MAX;
    uint32_t msi_data = UINT32_MAX;
    if (driver_pci_config_read(driver_context.device_cap_handle, 0x82U, 16U,
                               &msi_control) == 0 &&
        driver_pci_config_read(driver_context.device_cap_handle, 0x84U, 32U,
                               &msi_address_low) == 0 &&
        driver_pci_config_read(driver_context.device_cap_handle, 0x88U, 32U,
                               &msi_address_high) == 0 &&
        driver_pci_config_read(driver_context.device_cap_handle, 0x8CU, 16U,
                               &msi_data) == 0) {
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"Storport MSI control after bind",
                       msi_control);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"Storport MSI address low after bind",
                       msi_address_low);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"Storport MSI address high after bind",
                       msi_address_high);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"Storport MSI data after bind", msi_data);
    }
    return 0;

fail:
    if (storport_irq_bound) {
        (void)runner_storport_irq_release();
        return -1;
    }
    if (storport_irq_cap_handle >= 0) {
        (void)syscall2(SYS_CAP_REVOKE,
                       (uint32_t)storport_irq_cap_handle,
                       CAP_READ | CAP_WRITE);
        storport_irq_cap_handle = -1;
    }
    if (storport_irq_endpoint_cap_handle >= 0) {
        (void)syscall2(SYS_CAP_REVOKE,
                       (uint32_t)storport_irq_endpoint_cap_handle,
                       CAP_READ | CAP_WRITE | CAP_GRANT);
        storport_irq_endpoint_cap_handle = -1;
    }
    return -1;
}

/* Run one queued hardware interrupt in the serialized Storport guest. The
 * kernel keeps the MSI route masked until the callback returns and ACKs it. */
static int runner_storport_irq_service_mode(uint64_t deadline_ticks,
                                            int interrupt_passive) {
    ipc_msg_t event = {0};
    driver_compat_x64_interrupt_frame_t frame = {0};
    runner_storport_irq_route_t route;
    uint32_t message_id = 0U;
    uint8_t handled = 0U;
    int64_t receive_result;
    int using_deferred_event = 0;
    uint64_t callback_deadline = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_STORPORT_ISR_MAX_TICKS);
    if (!deadline_ticks || callback_deadline < deadline_ticks)
        deadline_ticks = callback_deadline;

    if (syscall0(SYS_CLOCK_TICKS) >= deadline_ticks)
        return -1;
    if (!storport_irq_bound || storport_irq_cap_handle < 0 ||
        storport_irq_endpoint_cap_handle < 0)
        return 0;
    if (interrupt_passive &&
        (module.state != DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_PASSIVE_INITIALIZE_RUNNING ||
         guest.state != DRIVER_COMPAT_X64_RUNNING ||
         !runner_guest_irql_quiescent()))
        return 0;
    if (storport_deferred_irq.active == 1U) {
        message_id = storport_deferred_irq.message_id;
        if (runner_storport_irq_route(message_id, &route) ||
            storport_deferred_irq.irq_cap_handle != (uint32_t)route.cap ||
            storport_deferred_irq.endpoint_cap_handle != (uint32_t)route.endpoint ||
            !runner_storport_irq_event_valid(
                &storport_deferred_irq.event))
            return -1;
        event = storport_deferred_irq.event;
        using_deferred_event = 1;
    } else if (storport_deferred_irq.active != 0U) {
        return -1;
    } else {
        receive_result = runner_storport_irq_poll(&event, &message_id);
        if (receive_result <= 0) {
            if (!receive_result) return 0;
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport IRQ receive failure",
                           (uint64_t)receive_result);
            return -1;
        }
        if (runner_storport_irq_route(message_id, &route)) return -1;
        if (OS_STORAHCI_VERBOSE_TRACE)
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport IRQ event received tag",
                           event.data[2]);
    }
    if (
        module.state != (interrupt_passive
            ? DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_PASSIVE_INITIALIZE_RUNNING
            : DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE) ||
        module.instance->state != (interrupt_passive
            ? DRIVER_COMPAT_X64_RUNNING : DRIVER_COMPAT_X64_HALTED) ||
        module.storport_initialize_status != 1U) {
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"Storport IRQ precondition module state",
                       (uint64_t)module.state);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"Storport IRQ precondition guest state",
                       (uint64_t)module.instance->state);
        return -1;
    }
    if ((interrupt_passive
         ? driver_compat_windows_module_storport_interrupt_passive(
               &module, message_id, DRIVER_COMPAT_RUNNER_STORPORT_DEVICE_IRQL,
               DRIVER_COMPAT_RUNNER_FUEL, &frame)
         : driver_compat_windows_module_storport_interrupt(
               &module, message_id, DRIVER_COMPAT_RUNNER_STORPORT_DEVICE_IRQL,
               DRIVER_COMPAT_RUNNER_FUEL)) != 0) {
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"Storport IRQ callback start failed RIP",
                       guest.rip);
        return -1;
    }

    uint32_t interrupt_steps = 0U;
    while (module.state ==
           DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_INTERRUPT_RUNNING) {
        if (syscall0(SYS_CLOCK_TICKS) >= deadline_ticks) {
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport ISR timeout guest RIP",
                           guest.rip);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport ISR timeout fuel remaining",
                           guest.fuel_remaining);
            return -1;
        }
        driver_compat_windows_module_step_result_t step = runner_module_step();
        ++interrupt_steps;
        if (syscall0(SYS_CLOCK_TICKS) >= deadline_ticks) {
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport ISR timeout guest RIP",
                           guest.rip);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport ISR timeout fuel remaining",
                           guest.fuel_remaining);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport ISR timeout step count",
                           interrupt_steps);
            return -1;
        }
        if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
            step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR) {
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport IRQ callback step failure",
                           (uint64_t)step);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport IRQ callback fault RIP",
                           guest.rip);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"Storport IRQ callback fault kind",
                           (uint64_t)guest.fault);
            return -1;
        }
        if (step ==
            DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_INTERRUPT_COMPLETE)
            break;
        if (step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED) return -1;
        (void)syscall1(SYS_YIELD, 0);
    }
    if (syscall0(SYS_CLOCK_TICKS) >= deadline_ticks) return -1;
    if (module.state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        runner_guest_irql_quiescent() == 0 ||
        driver_compat_windows_module_take_storport_interrupt_result(
            &module, &handled) != 0 || handled > 1U) {
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"Storport IRQ callback completion failure",
                       (uint64_t)module.state);
        return -1;
    }
    if (OS_STORAHCI_VERBOSE_TRACE)
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"Storport IRQ callback handled",
                       handled);
    if ((int64_t)syscall1(SYS_IRQ_ACK,
                          (uint32_t)route.cap) != 0) {
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"Storport IRQ acknowledge failure",
                       (uint64_t)route.cap);
        return -1;
    }
    if (message_id < driver_context.storport_msi_count &&
        runner_storport_irq_info(message_id, route.cap) != 0) return -1;
    if (OS_STORAHCI_VERBOSE_TRACE)
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)(uintptr_t)"Storport IRQ acknowledged");
    if (using_deferred_event)
        storport_deferred_irq = (runner_storport_deferred_irq_t){0};
    if (interrupt_passive) {
        if (driver_compat_x64_interrupt_resume(module.instance, &frame) != 0)
            return -1;
        module.state = DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_PASSIVE_INITIALIZE_RUNNING;
        /* DPCs run after the passive callback yields its module to the runner. */
        return 1;
    }
    if (driver_context.storport_request_extension_guest &&
        driver_context.storport_request_extension_size)
        runner_storahci_log_guest_state(
            "after ISR before DPC",
            driver_context.storport_request_extension_guest,
            driver_context.storport_request_extension_size, 1U);
    /* One DPC can queue another DPC while servicing an AHCI completion.
     * Drain the bounded serialized queue before returning to the SRB waiter;
     * servicing only the first queued item can strand the request forever. */
    int dpc_result = runner_dpc_drain_until(deadline_ticks);
    if (dpc_result < 0) {
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"Storport ISR deferred DPC failed state",
                       (uint64_t)module.state);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"Storport ISR deferred DPC guest RIP",
                       guest.rip);
        return -1;
    }
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"Storport IRQ DPC service result",
                   (uint64_t)(int64_t)dpc_result);
    if (driver_context.storport_request_extension_guest &&
        driver_context.storport_request_extension_size)
        runner_storahci_log_guest_state(
            "after DPC", driver_context.storport_request_extension_guest,
            driver_context.storport_request_extension_size, 0U);
    runner_storahci_dump_guest_write_trace();
    return 1;
}

static int runner_storport_irq_service_until(uint64_t deadline_ticks) {
    return runner_storport_irq_service_mode(deadline_ticks, 0);
}

static int runner_storport_irq_service(void) {
    return runner_storport_irq_service_until(0U);
}

/* Drain DPCs and pending interrupts between timer callbacks. StorAHCI's
 * StartPort state machine can complete through an ISR and arm another timer;
 * deferring all interrupts until after the timer queue empties strands that
 * sequence even though each individual callback succeeds. */
static int runner_storport_irq_pump(uint64_t deadline_ticks) {
    uint32_t handled_irqs = 0U;
    for (uint32_t i = 0U;
         i < DRIVER_COMPAT_WINDOWS_DPC_MAX * 2U; ++i) {
        if (deadline_ticks && syscall0(SYS_CLOCK_TICKS) >= deadline_ticks)
            return -1;
        if (runner_dpc_drain() != 0) return -1;
        int irq_result = runner_storport_irq_service_until(deadline_ticks);
        if (irq_result < 0) return -1;
        if (irq_result == 0) return handled_irqs ? 1 : 0;
        ++handled_irqs;
        if (runner_dpc_drain() != 0) return -1;
    }
    return -1;
}

static uint32_t runner_read_be32(const uint8_t *bytes) {
    return ((uint32_t)bytes[0] << 24U) | ((uint32_t)bytes[1] << 16U) |
           ((uint32_t)bytes[2] << 8U) | (uint32_t)bytes[3];
}

static uint64_t runner_read_be64(const uint8_t *bytes) {
    uint64_t value = 0U;
    for (uint32_t i = 0U; i < 8U; ++i)
        value = (value << 8U) | bytes[i];
    return value;
}

static void runner_write_be32(uint8_t *bytes, uint32_t value) {
    bytes[0] = (uint8_t)(value >> 24U);
    bytes[1] = (uint8_t)(value >> 16U);
    bytes[2] = (uint8_t)(value >> 8U);
    bytes[3] = (uint8_t)value;
}

static void runner_write_be64(uint8_t *bytes, uint64_t value) {
    for (uint32_t i = 0U; i < 8U; ++i)
        bytes[i] = (uint8_t)(value >> ((7U - i) * 8U));
}

/* Storport common buffers and request buffers are device-visible memory.
 * Keep the DMA ownership transition explicit so non-coherent architectures
 * get the required cache maintenance as well as the ordering fence. */
static int runner_storport_dma_sync(uint64_t iova, uint64_t byte_length,
                                    uint8_t before_device) {
    if (!iova || !byte_length || before_device > 1U ||
        iova > UINT64_MAX - byte_length)
        return -1;
    uint64_t page_offset = iova & (DRIVER_DMA_PAGE_SIZE - 1U);
    uint64_t aligned_iova = iova - page_offset;
    uint64_t offset = 0U;
    while (offset < byte_length) {
        uint64_t chunk = byte_length - offset;
        if (chunk > KERNEL_DMA_SYNC_MAX_BYTES)
            chunk = KERNEL_DMA_SYNC_MAX_BYTES;
        if (page_offset > UINT64_MAX - offset ||
            (int64_t)syscall6(SYS_DMA_SYNC,
                driver_context.device_cap_handle, aligned_iova,
                page_offset + offset, chunk,
                before_device ? DMA_SYNC_FOR_DEVICE : DMA_SYNC_FOR_CPU,
                0U) != 0)
            return -1;
        offset += chunk;
    }
    return 0;
}

/* The guest publishes descriptors between StorportStartIo and its MMIO
 * doorbell. Synchronize at the actual MMIO boundary as well as at runner
 * entry, so descriptor writes cannot occur after the device-ownership
 * transition on a non-coherent machine. */
static int runner_storport_mmio_sync_hook(
    void *opaque, uint64_t region_guest_base, uint64_t address,
    uint8_t width, uint64_t value) {
    static uint32_t logged_pre_doorbell_dma;
    driver_compat_windows_driver_context_t *context = opaque;
    if (!context) return -1;
    if (width == 32U && (value & 1U) &&
        address >= region_guest_base &&
        address - region_guest_base == 0x138U) {
        uint32_t pci_command = UINT32_MAX;
        if (driver_pci_config_read(context->device_cap_handle, 0x04U, 16U,
                                   &pci_command) == 0)
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"StorAHCI PCI command at PxCI hook entry",
                           pci_command);
    }
    if (context->uncached_extension.active &&
        runner_storport_dma_sync(context->uncached_extension.iova,
            context->uncached_extension.requested_size, 1U) != 0)
        return -1;
    if (context->storport_dma_arena.active &&
        runner_storport_dma_sync(context->storport_dma_arena.iova,
            context->storport_dma_arena.requested_size, 1U) != 0)
        return -1;
    if (context->storport_request_active &&
        !context->storport_request_completed &&
        context->storport_request_data_length &&
        runner_storport_dma_sync(context->storport_request_data_iova,
            context->storport_request_data_length, 1U) != 0)
        return -1;
    if (context->storport_request_active &&
        !context->storport_request_completed &&
        context->storport_request_extension_size &&
        runner_storport_dma_sync(
            context->storport_request_extension_iova,
            context->storport_request_extension_size, 1U) != 0)
        return -1;
    /* Capture the common-buffer bytes after DMA sync but before the guest's
     * PxCI store. This separates DBT publication from QEMU's DMA read. */
    if (!logged_pre_doorbell_dma && width == 32U && (value & 1U) &&
        address >= region_guest_base &&
        address - region_guest_base == 0x138U &&
        context->uncached_extension.active &&
        context->uncached_extension.cpu_mapped == 1U &&
        context->uncached_extension.host_base &&
        context->uncached_extension.iova &&
        context->uncached_extension.requested_size >= 0x514U) {
        const driver_compat_windows_dma_allocation_t *dma =
            &context->uncached_extension;
        uint32_t pci_command = UINT32_MAX;
        if (driver_pci_config_read(context->device_cap_handle, 0x04U, 16U,
                                   &pci_command) == 0)
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"StorAHCI PCI command before PxCI",
                           pci_command);
        const volatile uint8_t *bytes =
            (const volatile uint8_t *)(uintptr_t)dma->host_base;
        uint64_t command_table_iova = runner_read_u64((const uint8_t *)bytes + 8U);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"StorAHCI pre-PxCI DMA IOVA", dma->iova);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"StorAHCI pre-PxCI CTBA", command_table_iova);
        if (command_table_iova >= dma->iova &&
            command_table_iova - dma->iova <= dma->requested_size - 20U) {
            uint64_t offset = command_table_iova - dma->iova;
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"StorAHCI pre-PxCI CFIS bytes 0-7",
                           runner_read_u64((const uint8_t *)bytes + offset));
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"StorAHCI pre-PxCI CFIS bytes 8-15",
                           runner_read_u64((const uint8_t *)bytes + offset + 8U));
        }
        logged_pre_doorbell_dma = 1U;
    }
    return 0;
}

/* Read-only snapshot of selected StorAHCI guest fields around an IRQ DPC.
 * The offsets are diagnostic addresses only; this routine never writes them. */
static void runner_storahci_log_guest_state(
        const char *phase, uint64_t miniport_context,
        uint32_t extension_size, uint8_t configure_write_trace) {
    if (!OS_STORAHCI_VERBOSE_TRACE) return;
    uint64_t object_address = miniport_context;
    uint32_t object_adjustment = (uint32_t)(miniport_context & 0x7FU);
    uint32_t object_size = extension_size;
    uint16_t operation_state = UINT16_MAX;
    uint32_t operation_flags = UINT32_MAX;
    uint8_t operation_code = UINT8_MAX;
    uint8_t target_slot = UINT8_MAX;
    uint64_t callback = UINT64_MAX;
    uint64_t operation_buffer = UINT64_MAX;
    uint64_t state_record = UINT64_MAX;
    uint32_t operation_length = UINT32_MAX;
    uint32_t copied = 0U;

    /* StorAHCI rounds the SRB extension pointer up to its 128-byte
     * miniport-context alignment before reading these fields. Keep the
     * diagnostic on that same in-allocation object, without mutating it. */
    if (object_adjustment) {
        object_adjustment = 0x80U - object_adjustment;
        if (object_adjustment > extension_size ||
            miniport_context > UINT64_MAX - object_adjustment) {
            object_address = 0U;
            object_size = 0U;
        } else {
            object_address += object_adjustment;
            object_size -= object_adjustment;
        }
    }

#define STORAHCI_GUEST_READ(offset, value) \
    (object_address && object_address <= UINT64_MAX - (offset) && \
     (offset) <= object_size && \
     sizeof(value) <= object_size - (offset) && \
     driver_compat_x64_guest_copy_from( \
         &guest, object_address + (offset), &(value), sizeof(value)) == 0)
    if (STORAHCI_GUEST_READ(0x1100U, operation_state)) copied |= 1U << 0;
    if (STORAHCI_GUEST_READ(0x1104U, operation_flags)) copied |= 1U << 1;
    if (STORAHCI_GUEST_READ(0x110EU, operation_code)) copied |= 1U << 2;
    if (STORAHCI_GUEST_READ(0x1120U, operation_buffer)) copied |= 1U << 3;
    if (STORAHCI_GUEST_READ(0x1128U, state_record)) copied |= 1U << 4;
    if (STORAHCI_GUEST_READ(0x1130U, operation_length)) copied |= 1U << 5;
    if (STORAHCI_GUEST_READ(0x2968U, callback)) copied |= 1U << 6;
    if (STORAHCI_GUEST_READ(0x2978U, target_slot)) copied |= 1U << 7;
#undef STORAHCI_GUEST_READ

    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI guest-state phase",
                   (uint64_t)phase);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI guest-state copied mask",
                   copied);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI aligned context",
                   object_address);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI context alignment offset",
                   object_adjustment);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI miniport operation state",
                   operation_state);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI miniport operation flags",
                   operation_flags);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI miniport operation code",
                   operation_code);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI miniport callback",
                   callback);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI miniport state record",
                   state_record);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI miniport operation buffer",
                   operation_buffer);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI miniport operation length",
                   operation_length);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI miniport target slot",
                   target_slot);
    uint64_t adapter = driver_context.storport_adapter_extension;
    uint64_t target = 0U;
    uint32_t target_kind = UINT32_MAX;
    uint32_t target_field_24 = UINT32_MAX;
    if (adapter && adapter <= UINT64_MAX - 0x1B8U &&
        driver_compat_x64_guest_copy_from(
            &guest, adapter + 0x1B0U, &target, sizeof(target)) == 0 &&
        target && target <= UINT64_MAX - 0x28U) {
        (void)driver_compat_x64_guest_copy_from(
            &guest, target + 0x18U, &target_kind, sizeof(target_kind));
        (void)driver_compat_x64_guest_copy_from(
            &guest, target + 0x24U, &target_field_24,
            sizeof(target_field_24));
    }
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI selected target pointer",
                   target);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI selected target kind",
                   target_kind);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI target field +0x24",
                   target_field_24);

    static const uint32_t queue_offsets[] = {
        0x2CCU, 0x2D0U, 0x2D4U, 0x2D8U, 0x2DCU, 0x2E0U,
    };
    static const char *const queue_labels[] = {
        "windows StorAHCI adapter field +0x2cc",
        "windows StorAHCI adapter field +0x2d0",
        "windows StorAHCI adapter field +0x2d4",
        "windows StorAHCI adapter field +0x2d8",
        "windows StorAHCI adapter field +0x2dc",
        "windows StorAHCI adapter field +0x2e0",
    };
    for (uint32_t i = 0U;
         i < sizeof(queue_offsets) / sizeof(queue_offsets[0]); ++i) {
        uint32_t queue_state = UINT32_MAX;
        if (adapter && adapter <= UINT64_MAX - queue_offsets[i] &&
            driver_compat_x64_guest_copy_from(
                &guest, adapter + queue_offsets[i], &queue_state,
                sizeof(queue_state)) == 0)
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)queue_labels[i], queue_state);
    }
    if (adapter && target_slot < 32U) {
        uint64_t slot_offset = 0x2F8U + (uint64_t)target_slot * 0x20U;
        uint64_t queue_entry = 0U;
        uint32_t buffer_first_dword = UINT32_MAX;
        uint64_t buffer_qword_08 = UINT64_MAX;
        uint64_t buffer_qword_10 = UINT64_MAX;
        uint64_t buffer_qword_18 = UINT64_MAX;
        if (slot_offset <= UINT64_MAX - 0x20U &&
            adapter <= UINT64_MAX - slot_offset - 0x20U) {
            queue_entry = adapter + slot_offset;
            (void)driver_compat_x64_guest_copy_from(
                &guest, queue_entry, &buffer_first_dword,
                sizeof(buffer_first_dword));
            (void)driver_compat_x64_guest_copy_from(
                &guest, queue_entry + 8U, &buffer_qword_08,
                sizeof(buffer_qword_08));
            (void)driver_compat_x64_guest_copy_from(
                &guest, queue_entry + 0x10U, &buffer_qword_10,
                sizeof(buffer_qword_10));
            (void)driver_compat_x64_guest_copy_from(
                &guest, queue_entry + 0x18U, &buffer_qword_18,
                sizeof(buffer_qword_18));
        }
        if (configure_write_trace && target && queue_entry &&
            storport_srb_last_cdb_opcode != 0xA0U &&
            storport_srb_last_cdb_opcode != 0x12U) {
            if (driver_compat_x64_debug_guest_write_trace_configure(
                    &guest, target + 0x24U, sizeof(target_field_24),
                    queue_entry, 0x20U) == 0) {
                (void)syscall2(
                    SYS_DEBUG_U64,
                    (uint64_t)"windows StorAHCI write trace target address",
                    target + 0x24U);
                (void)syscall2(
                    SYS_DEBUG_U64,
                    (uint64_t)"windows StorAHCI write trace queue address",
                    queue_entry);
            }
        }
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI character buffer address",
                       queue_entry);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI buffer first dword",
                       buffer_first_dword);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI buffer qword +0x08",
                       buffer_qword_08);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI buffer qword +0x10",
                       buffer_qword_10);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI buffer qword +0x18",
                       buffer_qword_18);
    }
}

static void runner_storahci_dump_guest_write_trace(void) {
    if (!OS_STORAHCI_VERBOSE_TRACE) return;
    uint32_t count = guest.debug_guest_write_trace_count;
    if (count > DRIVER_COMPAT_X64_DEBUG_GUEST_WRITE_TRACE_MAX)
        count = DRIVER_COMPAT_X64_DEBUG_GUEST_WRITE_TRACE_MAX;
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI guest write trace count",
                   count);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI guest write trace overflow",
                   guest.debug_guest_write_trace_overflow);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI guest write trace dropped",
                   guest.debug_guest_write_trace_dropped);
    for (uint32_t i = 0U; i < count;) {
        const driver_compat_x64_guest_write_trace_t *first =
            &guest.debug_guest_write_trace[i];
        uint64_t old_value = first->old_value;
        uint64_t new_value = first->new_value;
        uint64_t address = first->address;
        uint64_t rip = first->guest_rip;
        uint64_t guest_return_address = first->guest_return_address;
        uint32_t hostcall_id = first->hostcall_id;
        uint8_t source = first->source;
        uint8_t width = first->width_bytes;
        uint32_t next = i + 1U;
        while (next < count && width < 8U) {
            const driver_compat_x64_guest_write_trace_t *part =
                &guest.debug_guest_write_trace[next];
            if (part->source != source || part->guest_rip != rip ||
                part->guest_return_address != guest_return_address ||
                part->hostcall_id != hostcall_id ||
                address > UINT64_MAX - width ||
                part->address != address + width ||
                !part->width_bytes || part->width_bytes > 8U - width)
                break;
            old_value |= part->old_value << (width * 8U);
            new_value |= part->new_value << (width * 8U);
            width = (uint8_t)(width + part->width_bytes);
            ++next;
        }
        uint64_t compact_meta = ((uint64_t)(source & 3U) << 62U) |
            ((uint64_t)(width & 0x3FU) << 56U) |
            ((rip & 0x0FFFFFFFULL) << 28U) |
            (address & 0x0FFFFFFFULL);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI write compact meta",
                       compact_meta);
        if (rip >= 0x25140U && rip <= 0x25400U)
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows StorAHCI write guest return address",
                guest_return_address);
        if (width <= 4U) {
            uint64_t old_new = ((old_value & 0xFFFFFFFFULL) << 32U) |
                               (new_value & 0xFFFFFFFFULL);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows StorAHCI write compact old/new",
                           old_new);
        } else {
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows StorAHCI write old value",
                           old_value);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows StorAHCI write new value",
                           new_value);
        }
        if (source == 2U)
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows StorAHCI write hostcall ID",
                           hostcall_id);
        i = next;
    }
}

static void runner_storahci_dump_inquiry_source_snapshot(void) {
    uint8_t inquiry[60];
    if (!storahci_inquiry_local_buffer_address ||
        driver_compat_x64_guest_copy_from(
            &guest, storahci_inquiry_local_buffer_address,
            inquiry, sizeof(inquiry)) != 0)
        return;
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI inquiry local buffer address",
                   storahci_inquiry_local_buffer_address);
    for (uint32_t offset = 0U; offset < sizeof(inquiry); offset += 8U) {
        uint64_t value = 0U;
        uint32_t width = sizeof(inquiry) - offset;
        if (width > sizeof(value)) width = sizeof(value);
        for (uint32_t i = 0U; i < width; ++i)
            value |= (uint64_t)inquiry[offset + i] << (i * 8U);
        (void)syscall2(SYS_DEBUG_U64,
            (uint64_t)"windows StorAHCI inquiry local qword offset", offset);
        (void)syscall2(SYS_DEBUG_U64,
            (uint64_t)"windows StorAHCI inquiry local qword value", value);
    }
}

static void runner_storahci_dump_inquiry_builder_source(void) {
    uint8_t source[0x48];
    uint64_t source_base = guest.gpr[DRIVER_COMPAT_X64_RCX];
    if (!source_base || source_base > UINT64_MAX - 0x80U ||
        driver_compat_x64_guest_copy_from(
            &guest, source_base + 0x38U, source, sizeof(source)) != 0)
        return;
    storahci_inquiry_local_buffer_address =
        guest.gpr[DRIVER_COMPAT_X64_RDX];
    (void)syscall2(SYS_DEBUG_U64,
        (uint64_t)"windows StorAHCI inquiry builder source base",
        source_base);
    (void)syscall2(SYS_DEBUG_U64,
        (uint64_t)"windows StorAHCI identity source field address",
        source_base + 0x40U);
    for (uint32_t offset = 0U; offset < sizeof(source); offset += 8U) {
        uint64_t value = 0U;
        for (uint32_t i = 0U; i < 8U; ++i)
            value |= (uint64_t)source[offset + i] << (i * 8U);
        (void)syscall2(SYS_DEBUG_U64,
            (uint64_t)"windows StorAHCI identity source qword offset",
            offset + 0x38U);
        (void)syscall2(SYS_DEBUG_U64,
            (uint64_t)"windows StorAHCI identity source qword value", value);
    }
}

static void runner_storahci_configure_identity_trace(
        uint64_t data_guest_address, uint32_t data_length) {
    storahci_inquiry_local_buffer_address = 0U;
    storahci_inquiry_builder_source_snapshot_done = 0U;
    storahci_inquiry_source_snapshot_done = 0U;
    if (storport_srb_last_cdb_opcode == 0xA0U) {
        (void)driver_compat_x64_debug_guest_write_trace_configure(
            &guest, 0U, 0U, 0U, 0U);
        return;
    }
    if (storport_srb_last_cdb_opcode != 0x12U ||
        !data_guest_address || data_length < 36U)
        return;
    if (driver_compat_x64_debug_guest_write_trace_configure(
            &guest, data_guest_address, 36U, 0U, 0U) != 0)
        return;
    (void)syscall2(
        SYS_DEBUG_U64,
        (uint64_t)"windows StorAHCI identity trace data address",
        data_guest_address);
    (void)syscall2(
        SYS_DEBUG_U64,
        (uint64_t)"windows StorAHCI identity trace data length",
        36U);
}

static int runner_storport_srb_wait_failure(
    uint32_t reason, int return_code, int32_t irq_result,
    int32_t dpc_result, int32_t completion_result) {
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport SRB wait failure reason",
                   reason);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport SRB wait failure stage",
                   storport_srb_stage);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport SRB wait IRQ result",
                   (uint64_t)(int64_t)irq_result);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport SRB wait DPC result",
                   (uint64_t)(int64_t)dpc_result);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport SRB wait completion result",
                   (uint64_t)(int64_t)completion_result);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport SRB wait module state",
                   module.state);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport SRB wait guest state",
                   guest.state);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport SRB request active",
                   driver_context.storport_request_active);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport SRB request completed",
                   driver_context.storport_request_completed);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport SRB notification count",
                   driver_context.storport_notification_trace_count);
    if (driver_context.storport_notification_trace_count) {
        uint32_t index = driver_context.storport_notification_trace_count - 1U;
        if (index >= DRIVER_COMPAT_WINDOWS_STORPORT_NOTIFICATION_TRACE_MAX)
            index = DRIVER_COMPAT_WINDOWS_STORPORT_NOTIFICATION_TRACE_MAX - 1U;
        const driver_compat_windows_storport_notification_trace_t *last =
            &driver_context.storport_notification_trace[index];
        (void)syscall2(
            SYS_DEBUG_U64,
            (uint64_t)"windows Storport SRB last notification type",
            last->notification_type);
        (void)syscall2(
            SYS_DEBUG_U64,
            (uint64_t)"windows Storport SRB last notification RIP",
            last->guest_rip);
        (void)syscall2(
            SYS_DEBUG_U64,
            (uint64_t)"windows Storport SRB last notification argument 1",
            last->argument1);
    }
    return return_code;
}

/* Kernel endpoint RPC senders remain in its FIFO send-wait queue until this
 * runner replies. Holding the current request here therefore pauses adapter
 * admission without detaching/reordering IPC messages; after Resume/timeout,
 * ordinary endpoint receive drains them in kernel queue order. */
static int runner_storport_wait_adapter_unpaused(void) {
    for (;;) {
        uint8_t paused = 0U;
        uint64_t now = syscall0(SYS_CLOCK_TICKS);
        driver_context.storport_clock_ticks = now;
        if (driver_compat_windows_storport_pause_state(
                &driver_context, now, &paused) != 0)
            return -1;
        if (!paused) return 0;

        uint64_t pause_deadline =
            driver_context.storport_pause_deadline_ticks;
        int timer_result = runner_storport_timer_drain(pause_deadline);
        now = syscall0(SYS_CLOCK_TICKS);
        driver_context.storport_clock_ticks = now;
        if (driver_compat_windows_storport_pause_state(
                &driver_context, now, &paused) != 0)
            return -1;
        if (!paused) return 0;
        if (timer_result < 0 &&
            (!pause_deadline || now < pause_deadline))
            return -1;

        if (runner_storport_irq_pump(0U) < 0) return -1;
        if ((int64_t)syscall1(SYS_SLEEP_TICKS, 1U) != 0) return -1;
    }
}

/* Start one SRB and wait for its one-shot RequestComplete notification. A
 * negative return leaves DMA backing live so the caller can fail-stop before
 * any memory reachable by the device is released. */
static int runner_storport_run_srb(const uint8_t cdb[16], uint8_t cdb_length,
                                   uint32_t data_length,
                                   uint64_t data_guest_address,
                                   uint64_t data_iova, uint8_t srb_flags) {
    uint8_t srb[OS_WINDOWS_SRB_EXT_PACKET_SIZE] = {0};
    int extended_srb = (driver_context.storport.srb_type_flags &
        DRIVER_COMPAT_WINDOWS_STORPORT_SRB_TYPE_STORAGE) != 0U;
    uint32_t packet_bytes = extended_srb ? OS_WINDOWS_SRB_EXT_PACKET_SIZE
                                        : OS_WINDOWS_SRB_LEGACY_SIZE;
    uint32_t extension_offset = (packet_bytes + 15U) & ~15U;
    uint64_t allocation_bytes = extension_offset;
    uint64_t srb_address = 0U;
    uint32_t srb_extension_size =
        driver_context.storport.srb_extension_size;
    uint64_t srb_extension_dma_bytes =
        DRIVER_COMPAT_RUNNER_SRB_EXTENSION_OFFSET + srb_extension_size;
    uint64_t srb_extension_region_base =
        DRIVER_COMPAT_WINDOWS_SRB_EXTENSION_DMA_GUEST_BASE;
    uint64_t srb_extension_pages = srb_extension_size
        ? (srb_extension_dma_bytes + DRIVER_COMPAT_RUNNER_PAGE_SIZE - 1U) /
              DRIVER_COMPAT_RUNNER_PAGE_SIZE
        : 0U;
    uint64_t miniport_context = 0U;
    uint64_t srb_extension_iova = 0U;
    uint8_t srb_extension_region_installed = 0U;
    driver_dma_buffer_t srb_extension_dma =
        DRIVER_DMA_BUFFER_INITIALIZER;
    uint64_t start_ticks;
    uint64_t deadline_ticks;
    uint32_t module_steps = 0U;
    uint8_t started = 0U;
    uint8_t safe_to_free = 0U;
    uint8_t idle_dma_active = 0U;
    driver_dma_buffer_t idle_dma = DRIVER_DMA_BUFFER_INITIALIZER;
    int result = -1;

    /* StorPortPause holds requests before the miniport's BuildIo/StartIo
     * entry. Interrupts, DPCs and Storport timers continue to run so the
     * miniport can Resume; the timeout also releases admission automatically. */
    if (runner_storport_wait_adapter_unpaused() != 0) return -1;

    storport_srb_stage = 1U;
    storport_srb_irq_count = 0U;
    storport_srb_last_irq_result = INT32_MIN;
    storport_srb_completion_count = 0U;
    storport_srb_last_status = UINT32_MAX;
    storport_srb_last_scsi_status = UINT32_MAX;
    storport_srb_last_transfer_length = 0U;
    storport_srb_last_cdb_opcode = cdb[0];
    storport_srb_last_cdb_length = cdb_length;
    storport_srb_last_request_flags = srb_flags;
    storport_srb_last_extended = extended_srb ? 1U : 0U;
    storport_srb_last_sg_used = 0U;
    storport_srb_last_physical_address_used = 0U;
    if (!cdb || cdb_length < 6U || cdb_length > 16U ||
        (!data_length && (data_guest_address || data_iova || srb_flags)) ||
        (data_length && (!data_guest_address || !data_iova || !srb_flags)) ||
        module.state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        guest.state != DRIVER_COMPAT_X64_HALTED ||
        driver_compat_x64_guest_heap_alloc_quiescent(
            &guest, allocation_bytes, &srb_address) != 0)
        return -1;

    storport_srb_stage = 2U;
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport SRB extension size",
                   srb_extension_size);
    if (srb_extension_size) {
        uint64_t data_pages = data_length
            ? (data_length + DRIVER_COMPAT_RUNNER_PAGE_SIZE - 1U) /
                  DRIVER_COMPAT_RUNNER_PAGE_SIZE
            : 0U;
        if (!srb_extension_pages ||
            srb_extension_pages > DRIVER_COMPAT_WINDOWS_DMA_MAX_PAGES ||
            driver_context.dma_active_pages >
                driver_context.dma_page_quota ||
            data_pages > driver_context.dma_page_quota -
                driver_context.dma_active_pages ||
            srb_extension_pages > driver_context.dma_page_quota -
                driver_context.dma_active_pages - data_pages ||
            driver_context.dma_broker_cap_handle >= CAP_HANDLE_LIMIT ||
            driver_context.device_cap_handle >= CAP_HANDLE_LIMIT ||
            srb_extension_dma_bytes >
                srb_extension_pages * DRIVER_COMPAT_RUNNER_PAGE_SIZE ||
            DRIVER_COMPAT_WINDOWS_SRB_EXTENSION_DMA_HOST_BASE >
                UINT64_MAX - srb_extension_pages *
                    DRIVER_COMPAT_RUNNER_PAGE_SIZE ||
            DRIVER_COMPAT_WINDOWS_SRB_EXTENSION_DMA_GUEST_BASE >
                UINT64_MAX - srb_extension_dma_bytes)
            return -1;
        if (driver_dma_buffer_create_direction_ex(
                driver_context.dma_broker_cap_handle,
                driver_context.device_cap_handle,
                DRIVER_COMPAT_WINDOWS_SRB_EXTENSION_DMA_HOST_BASE,
                srb_extension_pages, 1U, 0U, srb_extension_pages,
                MEMOBJ_MAP_WRITE, DRIVER_DMA_BIDIRECTIONAL,
                (uint8_t)driver_context.dma_address_bits,
                &srb_extension_dma) != 0)
            return -1;
        volatile uint8_t *extension_host = (volatile uint8_t *)(uintptr_t)
            DRIVER_COMPAT_WINDOWS_SRB_EXTENSION_DMA_HOST_BASE;
        for (uint64_t i = 0U; i <
                srb_extension_pages * DRIVER_COMPAT_RUNNER_PAGE_SIZE; ++i)
            extension_host[i] = 0U;
        miniport_context =
            DRIVER_COMPAT_WINDOWS_SRB_EXTENSION_DMA_GUEST_BASE +
            DRIVER_COMPAT_RUNNER_SRB_EXTENSION_OFFSET;
        if (srb_extension_dma.iova > UINT64_MAX -
                DRIVER_COMPAT_RUNNER_SRB_EXTENSION_OFFSET) {
            (void)driver_dma_buffer_destroy(
                driver_context.device_cap_handle, &srb_extension_dma);
            return -1;
        }
        srb_extension_iova = srb_extension_dma.iova +
            DRIVER_COMPAT_RUNNER_SRB_EXTENSION_OFFSET;
        if (driver_compat_x64_dma_region_install(
                &guest, srb_extension_region_base, srb_extension_dma.iova,
                srb_extension_pages * DRIVER_COMPAT_RUNNER_PAGE_SIZE,
                extension_host,
                DRIVER_COMPAT_X64_MEMORY_READ |
                    DRIVER_COMPAT_X64_MEMORY_WRITE) != 0) {
            (void)driver_dma_buffer_destroy(
                driver_context.device_cap_handle, &srb_extension_dma);
            return -1;
        }
        srb_extension_region_installed = 1U;
        driver_context.storport_request_extension_guest = miniport_context;
        driver_context.storport_request_extension_iova = srb_extension_iova;
        driver_context.storport_request_extension_size = srb_extension_size;
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB extension guest",
                       miniport_context);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB extension IOVA",
                       srb_extension_iova);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB extension pages",
                       srb_extension_pages);
    }
    uint64_t srb_data_buffer = os_windows_srb_scsi_buffer_mapped(
        driver_context.storport.map_buffers, cdb) ? data_guest_address : 0U;
    if (os_windows_srb_build_scsi(
            srb, sizeof(srb), extended_srb, cdb, cdb_length,
            data_length, srb_data_buffer, srb_flags,
            miniport_context) != (int)packet_bytes ||
        driver_compat_x64_guest_copy_to(
            &guest, srb_address, srb, packet_bytes) != 0)
        return -1;

    runner_storahci_configure_identity_trace(
        data_guest_address, data_length);

    /* Adapter discovery leaves Bus Master disabled. The device capability
     * permits enabling it only while an IOMMU lease is live; keep it on only
     * for this SRB and stop it before the caller removes that lease. */
    storport_srb_stage = 3U;
    if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                          driver_context.device_cap_handle, 1U) != 0) {
        /* A no-data command such as SYNCHRONIZE CACHE still needs the PCI
         * function to issue MSI completion writes. If the miniport has no
         * persistent common-buffer lease, give this request one private
         * scratch page so the kernel can safely enable Bus Master. The guest
         * never receives its IOVA, and the IOMMU exposes no other memory. */
        if (data_length ||
            driver_context.dma_broker_cap_handle >= CAP_HANDLE_LIMIT ||
            driver_context.device_cap_handle >= CAP_HANDLE_LIMIT ||
            !driver_context.dma_page_quota ||
            driver_context.dma_active_pages >=
                driver_context.dma_page_quota ||
            driver_context.dma_address_bits < 32U ||
            driver_context.dma_address_bits > 48U)
            return -1;
        if (driver_dma_buffer_create_direction_ex(
                driver_context.dma_broker_cap_handle,
                driver_context.device_cap_handle,
                DRIVER_COMPAT_RUNNER_BLOCK_HOST_BASE, 1U, 1U, 0U, 1U,
                MEMOBJ_MAP_WRITE, DRIVER_DMA_BIDIRECTIONAL,
                (uint8_t)driver_context.dma_address_bits,
                &idle_dma) != 0) {
            if (idle_dma.object_cap != UINT64_MAX &&
                driver_dma_buffer_destroy(
                    driver_context.device_cap_handle, &idle_dma) != 0)
                return -1;
            return -1;
        }
        idle_dma_active = 1U;
        if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                              driver_context.device_cap_handle, 1U) != 0) {
            if (driver_dma_buffer_destroy(
                    driver_context.device_cap_handle, &idle_dma) != 0)
                return -1;
            return -1;
        }
    }
    uint32_t pci_command_before_start_io = UINT32_MAX;
    if (driver_pci_config_read(driver_context.device_cap_handle, 0x04U, 16U,
                               &pci_command_before_start_io) == 0)
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"Storport PCI command after bus-master enable",
                       pci_command_before_start_io);
    start_ticks = syscall0(SYS_CLOCK_TICKS);
    deadline_ticks = start_ticks > UINT64_MAX -
        DRIVER_COMPAT_RUNNER_BLOCK_WAIT_TICKS
        ? UINT64_MAX
        : start_ticks + DRIVER_COMPAT_RUNNER_BLOCK_WAIT_TICKS;
    guest.debug_memory_fault_address = 0U;
    guest.debug_memory_fault_width = 0U;
    guest.debug_memory_fault_write = 0U;
    guest.debug_memory_fault_reason = 0U;
    guest.debug_faulting_instruction_offset = 0U;
    guest.debug_faulting_opcode = 0U;
    guest.debug_faulting_base_value = 0U;
    guest.debug_faulting_index_value = 0U;
    guest.debug_faulting_displacement = 0;
    guest.debug_faulting_address_flags = 0U;
    guest.debug_faulting_address_scale = 0U;
    storport_srb_stage = 4U;
    if (driver_compat_x64_set_mmio_write_sync_hook(
            &guest, runner_storport_mmio_sync_hook,
            &driver_context) != 0)
        return -1;
    if ((driver_context.uncached_extension.active &&
         runner_storport_dma_sync(
             driver_context.uncached_extension.iova,
             driver_context.uncached_extension.requested_size, 1U) != 0) ||
        (data_length &&
         runner_storport_dma_sync(data_iova, data_length, 1U) != 0) ||
        (srb_extension_size &&
         runner_storport_dma_sync(
             driver_context.storport_request_extension_iova,
             srb_extension_size, 1U) != 0))
        return -1;
    uint32_t pci_command_after_dma_sync = UINT32_MAX;
    if (driver_pci_config_read(driver_context.device_cap_handle, 0x04U, 16U,
                               &pci_command_after_dma_sync) == 0)
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"Storport PCI command after DMA sync",
                       pci_command_after_dma_sync);
    if (driver_compat_windows_module_storport_start_io(
            &module, srb_address, data_guest_address, data_iova,
            data_length, DRIVER_COMPAT_RUNNER_REQUEST_FUEL) != 0)
        return -1;
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport SRB callback entry RIP",
                   guest.rip);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport SRB callback entry state",
                   module.state);

    while (module.state ==
               DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_START_IO_RUNNING ||
           module.state ==
               DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_BUILD_IO_RUNNING) {
        storport_srb_stage = 5U;
        if (syscall0(SYS_CLOCK_TICKS) >= deadline_ticks) return -2;
        uint32_t pci_command_before_step = UINT32_MAX;
        if (OS_STORAHCI_VERBOSE_TRACE)
            (void)driver_pci_config_read(driver_context.device_cap_handle,
                                         0x04U, 16U,
                                         &pci_command_before_step);
        driver_compat_windows_module_step_result_t step = runner_module_step();
        if (storport_srb_last_cdb_opcode == 0x12U &&
            !storahci_inquiry_builder_source_snapshot_done &&
            guest.rip == 0x1D720U) {
            storahci_inquiry_builder_source_snapshot_done = 1U;
            runner_storahci_dump_inquiry_builder_source();
        }
        if (storport_srb_last_cdb_opcode == 0x12U &&
            !storahci_inquiry_source_snapshot_done &&
            guest.rip == 0x11B8U) {
            storahci_inquiry_source_snapshot_done = 1U;
            runner_storahci_dump_inquiry_source_snapshot();
        }
        if ((module_steps++ & 0xFFFFU) == 0U) {
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows Storport SRB callback step count",
                module_steps);
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows Storport SRB callback step RIP",
                guest.rip);
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows Storport SRB callback step state",
                module.state);
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows Storport SRB callback fuel remaining",
                guest.fuel_remaining);
        }
        uint32_t pci_command_after_step = UINT32_MAX;
        if (OS_STORAHCI_VERBOSE_TRACE &&
            driver_pci_config_read(driver_context.device_cap_handle,
                                   0x04U, 16U,
                                   &pci_command_after_step) == 0 &&
            pci_command_after_step != pci_command_before_step) {
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"StorAHCI PCI command step before",
                           pci_command_before_step);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"StorAHCI PCI command step after",
                           pci_command_after_step);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"StorAHCI PCI command step result",
                           (uint64_t)step);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"StorAHCI PCI command step guest RIP",
                           guest.rip);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"StorAHCI PCI command step guest state",
                           (uint64_t)guest.state);
        }
        if (storport_srb_last_cdb_opcode == 0xA0U &&
            (module_steps <= 16U || (module_steps & 0x3FU) == 0U)) {
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"StorAHCI REPORT LUNS callback step",
                module_steps);
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"StorAHCI REPORT LUNS callback step result",
                (uint64_t)step);
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"StorAHCI REPORT LUNS callback step RIP",
                guest.rip);
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"StorAHCI REPORT LUNS callback fuel",
                guest.fuel_remaining);
            if (module_steps <= 16U) {
                (void)syscall2(
                    SYS_DEBUG_U64,
                    (uint64_t)"StorAHCI REPORT LUNS callback RCX",
                    guest.gpr[DRIVER_COMPAT_X64_RCX]);
                (void)syscall2(
                    SYS_DEBUG_U64,
                    (uint64_t)"StorAHCI REPORT LUNS callback RDX",
                    guest.gpr[DRIVER_COMPAT_X64_RDX]);
                (void)syscall2(
                    SYS_DEBUG_U64,
                    (uint64_t)"StorAHCI REPORT LUNS callback R8",
                    guest.gpr[DRIVER_COMPAT_X64_R8]);
                (void)syscall2(
                    SYS_DEBUG_U64,
                    (uint64_t)"StorAHCI REPORT LUNS callback RDI",
                    guest.gpr[DRIVER_COMPAT_X64_RDI]);
                (void)syscall2(
                    SYS_DEBUG_U64,
                    (uint64_t)"StorAHCI REPORT LUNS callback RBX",
                    guest.gpr[DRIVER_COMPAT_X64_RBX]);
                (void)syscall2(
                    SYS_DEBUG_U64,
                    (uint64_t)"StorAHCI REPORT LUNS callback R14",
                    guest.gpr[DRIVER_COMPAT_X64_R14]);
                (void)syscall2(
                    SYS_DEBUG_U64,
                    (uint64_t)"StorAHCI REPORT LUNS callback R15",
                    guest.gpr[DRIVER_COMPAT_X64_R15]);
            }
        }
        if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
            step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR)
            return -1;
        if (step ==
            DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_START_IO_COMPLETE)
            break;
        if (step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED) return -1;
        (void)syscall1(SYS_YIELD, 0U);
    }
    if (syscall0(SYS_CLOCK_TICKS) >= deadline_ticks) return -2;
    if (module.state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        runner_guest_irql_quiescent() == 0 ||
        driver_compat_windows_module_take_storport_start_io_result(
            &module, &started) != 0 || started > 1U)
        return -1;
    storport_srb_stage = 6U;
    if (runner_dpc_drain() != 0) return -1;
    if (!started) {
        if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                              driver_context.device_cap_handle, 0U) != 0)
            return -1;
        safe_to_free = 1U;
        result = 1;
        goto out;
    }

    int32_t last_wait_irq_result = INT32_MIN;
    int32_t last_wait_dpc_result = INT32_MIN;
    int32_t last_wait_completion_result = INT32_MIN;
    uint32_t wait_iterations = 0U;
    for (;;) {
        uint64_t completed_srb = 0U;
        storport_srb_stage = 7U;
        if (syscall0(SYS_CLOCK_TICKS) >= deadline_ticks)
            return runner_storport_srb_wait_failure(
                1U, -2, last_wait_irq_result, last_wait_dpc_result,
                last_wait_completion_result);
        int irq_result = runner_storport_irq_service_until(deadline_ticks);
        last_wait_irq_result = irq_result;
        storport_srb_last_irq_result = irq_result;
        if (irq_result > 0) ++storport_srb_irq_count;
        if (irq_result < 0)
            return runner_storport_srb_wait_failure(
                2U, -1, last_wait_irq_result, last_wait_dpc_result,
                last_wait_completion_result);
        last_wait_dpc_result = runner_dpc_drain();
        if (last_wait_dpc_result != 0)
            return runner_storport_srb_wait_failure(
                3U, -1, last_wait_irq_result, last_wait_dpc_result,
                last_wait_completion_result);
        storport_srb_last_sg_used =
            driver_context.storport_request_sg_list != 0U;
        storport_srb_last_physical_address_used =
            driver_context.storport_request_physical_address_used;
        int completion =
            driver_compat_windows_module_take_storport_request_completion(
                &module, &completed_srb);
        last_wait_completion_result = completion;
        ++wait_iterations;
        if (OS_STORAHCI_VERBOSE_TRACE &&
            (wait_iterations <= 8U || (wait_iterations & 0xFFU) == 0U)) {
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows Storport SRB wait iteration",
                wait_iterations);
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows Storport SRB wait completion result",
                (uint64_t)(int64_t)completion);
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows Storport SRB wait request active",
                driver_context.storport_request_active);
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows Storport SRB wait request completed",
                driver_context.storport_request_completed);
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows Storport SRB wait module state",
                module.state);
        }
        if (completion < 0)
            return runner_storport_srb_wait_failure(
                4U, -1, last_wait_irq_result, last_wait_dpc_result,
                last_wait_completion_result);
        if (completion == 0) {
            os_windows_srb_view_t completed;
            storport_srb_stage = 8U;
            uint32_t validation_failure_reason = 0U;
            if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                                  driver_context.device_cap_handle, 0U) != 0)
                validation_failure_reason = 17U;
            else if (driver_context.uncached_extension.active &&
                     runner_storport_dma_sync(
                         driver_context.uncached_extension.iova,
                         driver_context.uncached_extension.requested_size,
                         0U) != 0)
                validation_failure_reason = 18U;
            else if (data_length &&
                     runner_storport_dma_sync(data_iova, data_length, 0U) != 0)
                validation_failure_reason = 19U;
            else if (srb_extension_size &&
                     (srb_extension_dma.object_cap == UINT64_MAX ||
                      srb_extension_dma.device_cap !=
                          driver_context.device_cap_handle ||
                      !srb_extension_dma.cpu_mapped ||
                      !srb_extension_dma.dma_mapped ||
                      !srb_extension_dma.pages ||
                      srb_extension_dma.dma_pages != srb_extension_pages ||
                      srb_extension_pages >
                          DRIVER_COMPAT_WINDOWS_DMA_MAX_PAGES ||
                      srb_extension_dma_bytes >
                          srb_extension_pages *
                              DRIVER_COMPAT_RUNNER_PAGE_SIZE ||
                      srb_extension_iova != srb_extension_dma.iova +
                          DRIVER_COMPAT_RUNNER_SRB_EXTENSION_OFFSET ||
                      runner_storport_dma_sync(
                          srb_extension_iova, srb_extension_size, 0U) != 0))
                validation_failure_reason = 20U;
            else if (completed_srb != srb_address)
                validation_failure_reason = 21U;
            else if (os_windows_srb_read(
                         &guest, srb_address, &completed, 0) != 0)
                validation_failure_reason = 22U;
            else if (completed.extended != extended_srb)
                validation_failure_reason = 23U;
            else if (completed.packet_size != packet_bytes)
                validation_failure_reason = 24U;
            else if (completed.miniport_context != miniport_context)
                validation_failure_reason = 25U;
            else if (completed.data_buffer != srb_data_buffer)
                validation_failure_reason = 26U;
            if (validation_failure_reason)
                return runner_storport_srb_wait_failure(
                    validation_failure_reason, -1, last_wait_irq_result,
                    last_wait_dpc_result, last_wait_completion_result);
            storport_srb_completion_count++;
            storport_srb_last_status = completed.srb_status;
            storport_srb_last_scsi_status = completed.scsi_status;
            storport_srb_last_transfer_length =
                completed.transfer_length;
            safe_to_free = 1U;
            result = completed.srb_status == DRIVER_COMPAT_RUNNER_SRB_STATUS_SUCCESS &&
                     completed.scsi_status == 0U &&
                     completed.transfer_length == data_length
                ? 0 : 1;
            if (OS_STORAHCI_VERBOSE_TRACE || result != 0) {
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport SRB complete opcode",
                               storport_srb_last_cdb_opcode);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport SRB complete status",
                               storport_srb_last_status);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport SRB complete SCSI status",
                               storport_srb_last_scsi_status);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport SRB complete bytes",
                               storport_srb_last_transfer_length);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport SRB complete SG observed",
                               storport_srb_last_sg_used);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport SRB complete physical map observed",
                               storport_srb_last_physical_address_used);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport SRB HwBuildIo return",
                               module.storport_build_io_return);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport SRB HwBuildIo callback",
                               driver_context.storport.hw_build_io);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport SRB HwStartIo callback",
                               driver_context.storport.hw_start_io);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport SRB HwStartIo invoked",
                               module.storport_hw_start_io_invoked);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport SRB HwStartIo return",
                               module.storport_hw_start_io_return);
            }
            goto out;
        }
        (void)syscall1(SYS_YIELD, 0U);
    }

out:
    if (storport_srb_last_cdb_opcode == 0xA0U ||
        storport_srb_last_cdb_opcode == 0x12U)
        runner_storahci_dump_guest_write_trace();
    storport_srb_stage = 9U;
    if (safe_to_free && srb_extension_region_installed) {
        if (driver_compat_x64_dma_region_remove(
                &guest, srb_extension_region_base) != 0)
            return -1;
        srb_extension_region_installed = 0U;
    }
    if (safe_to_free && srb_extension_size) {
        driver_context.storport_request_extension_guest = 0U;
        driver_context.storport_request_extension_iova = 0U;
        driver_context.storport_request_extension_size = 0U;
        driver_context.storport_request_extension_reserved = 0U;
        if (driver_dma_buffer_destroy(
                driver_context.device_cap_handle,
                &srb_extension_dma) != 0)
            return -1;
    }
    if (safe_to_free && driver_compat_x64_guest_heap_free_quiescent(
                            &guest, srb_address) != 0)
        return -1;
    if (idle_dma_active && driver_dma_buffer_destroy(
            driver_context.device_cap_handle, &idle_dma) != 0)
        return -1;
    return result;
}

static int runner_block_release_buffer(uint32_t cap, uint64_t host_base,
                                       uint64_t iova, uint64_t pages,
                                       uint8_t cpu_mapped,
                                       uint8_t dma_mapped,
                                       uint8_t guest_region_installed) {
    if (cap >= CAP_HANDLE_LIMIT || !pages || cpu_mapped > 1U ||
        dma_mapped > 1U || guest_region_installed > 1U)
        return -1;
    if (guest_region_installed &&
        driver_compat_x64_dma_region_remove(
            &guest, DRIVER_COMPAT_RUNNER_BLOCK_GUEST_BASE) != 0)
        return -1;
    if (dma_mapped &&
        (int64_t)syscall3(SYS_DMA_UNMAP,
                          driver_context.device_cap_handle, iova, pages) != 0) {
        if ((int64_t)syscall2(SYS_CAP_REVOKE, cap,
                              CAP_READ | CAP_WRITE | CAP_GRANT | CAP_DMA) != 0)
            return -1;
        return 0;
    }
    if (cpu_mapped &&
        (int64_t)syscall2(SYS_MEMOBJ_UNMAP, cap, host_base) != 0) {
        if ((int64_t)syscall2(SYS_CAP_REVOKE, cap,
                              CAP_READ | CAP_WRITE | CAP_GRANT | CAP_DMA) != 0)
            return -1;
        return 0;
    }
    return (int64_t)syscall2(SYS_CAP_REVOKE, cap,
                             CAP_READ | CAP_WRITE | CAP_GRANT | CAP_DMA) == 0
        ? 0 : -1;
}

static int runner_block_probe_capacity(uint32_t *sector_size_out,
                                       uint64_t *sector_count_out) {
    uint64_t cap_value, iova = 0U;
    uint32_t sector_size = 0U;
    uint64_t last_lba = 0U;
    uint8_t cdb[16] = {0};
    int cap = -1;
    int mapped = 0, dma_mapped = 0, guest_region = 0;
    int result = -1;

    storport_block_probe_stage = 1U;
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport SRB type flags",
                   driver_context.storport.srb_type_flags);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport address type flags",
                   driver_context.storport.address_type_flags);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport probe DMA broker capability",
                   (uint64_t)(uint32_t)driver_context.dma_broker_cap_handle);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport probe DMA device capability",
                   (uint64_t)(uint32_t)driver_context.device_cap_handle);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport probe DMA page quota",
                   driver_context.dma_page_quota);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport probe DMA active pages",
                   driver_context.dma_active_pages);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport probe DMA address bits",
                   driver_context.dma_address_bits);
    if (!sector_size_out || !sector_count_out ||
        driver_context.dma_broker_cap_handle >= CAP_HANDLE_LIMIT ||
        driver_context.device_cap_handle >= CAP_HANDLE_LIMIT ||
        !driver_context.dma_page_quota ||
        driver_context.dma_active_pages >= driver_context.dma_page_quota ||
        driver_context.dma_address_bits < 32U ||
        driver_context.dma_address_bits > 48U)
        return -1;
    storport_block_probe_stage = 2U;
    if (runner_storport_prepare_unit() != 0) return -1;
    cap_value = syscall2(SYS_MEMOBJ_CREATE,
                         driver_context.dma_broker_cap_handle, 1U);
    if (cap_value >= CAP_HANDLE_LIMIT) return -1;
    cap = (int)cap_value;
    storport_block_probe_stage = 3U;
    if ((int64_t)syscall3(SYS_MEMOBJ_MAP, cap_value,
                          DRIVER_COMPAT_RUNNER_BLOCK_HOST_BASE,
                          MEMOBJ_MAP_WRITE) != 0)
        goto cleanup;
    mapped = 1;
    /* DMA leases are exclusive of CPU mappings at lease creation. Drop the
     * initialization alias before asking the kernel for an IOVA, then restore
     * this same runner-owned alias after the isolated DMA lease is live. */
    if ((int64_t)syscall2(
            SYS_MEMOBJ_UNMAP, cap_value,
            DRIVER_COMPAT_RUNNER_BLOCK_HOST_BASE) != 0)
        goto cleanup;
    mapped = 0;
    storport_block_probe_stage = 4U;
    iova = syscall6(SYS_DMA_MAP_AUTO, driver_context.device_cap_handle,
                    cap_value, 0U, 1U,
                    DMA_DEVICE_READ | DMA_DEVICE_WRITE,
                    driver_context.dma_address_bits);
    if (iova == UINT64_MAX) goto cleanup;
    dma_mapped = 1;
    if ((int64_t)syscall3(SYS_MEMOBJ_MAP, cap_value,
                          DRIVER_COMPAT_RUNNER_BLOCK_HOST_BASE,
                          MEMOBJ_MAP_WRITE) != 0)
        goto cleanup;
    mapped = 1;
    storport_block_probe_stage = 5U;
    if (driver_compat_x64_dma_region_install(
            &guest, DRIVER_COMPAT_RUNNER_BLOCK_GUEST_BASE,
            iova,
            DRIVER_COMPAT_RUNNER_PAGE_SIZE,
            (volatile void *)(uintptr_t)
                DRIVER_COMPAT_RUNNER_BLOCK_HOST_BASE,
            DRIVER_COMPAT_X64_MEMORY_READ |
                DRIVER_COMPAT_X64_MEMORY_WRITE) != 0)
        goto cleanup;
    guest_region = 1;

    /* The isolated runner is probing a known AHCI port/LUN rather than
     * running Storport's PnP discovery engine. Start that unit before asking
     * the miniport to synthesize INQUIRY data from its discovered identity. */
    if (runner_storport_start_unit() != 0) goto cleanup;
    uint64_t inquiry_target = 0U;
    uint32_t inquiry_target_kind = UINT32_MAX;
    if (driver_context.storport_adapter_extension <= UINT64_MAX - 0x1B8U &&
        driver_compat_x64_guest_copy_from(
            &guest, driver_context.storport_adapter_extension + 0x1B0U,
            &inquiry_target, sizeof(inquiry_target)) == 0 &&
        inquiry_target <= UINT64_MAX - 0x1CU &&
        driver_compat_x64_guest_copy_from(
            &guest, inquiry_target + 0x18U, &inquiry_target_kind,
            sizeof(inquiry_target_kind)) == 0)
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport target kind after UnitStart",
                       inquiry_target_kind);
    if (runner_storport_unit_power_info() != 0) goto cleanup;

    /* StorAHCI's kind-0 path accepts REPORT LUNS as a control request. Keep
     * this a valid SCSI command and do not treat acceptance as proof that the
     * driver's target discovery or ATA IDENTIFY path has run. */
    volatile uint8_t *report_luns = (volatile uint8_t *)(uintptr_t)
        DRIVER_COMPAT_RUNNER_BLOCK_HOST_BASE;
    for (uint32_t i = 0U; i < 512U; ++i) report_luns[i] = 0U;
    for (uint32_t i = 0U; i < sizeof(cdb); ++i) cdb[i] = 0U;
    cdb[0] = 0xA0U; /* REPORT LUNS */
    cdb[9] = 0x00U;
    cdb[8] = 0x02U; /* allocation length 512 */
    storport_block_probe_stage = 12U;
    int report_luns_result = runner_storport_run_srb(
        cdb, 12U, 512U, DRIVER_COMPAT_RUNNER_BLOCK_GUEST_BASE, iova,
        DRIVER_COMPAT_RUNNER_SRB_FLAGS_DATA_IN);
    (void)syscall2(
        SYS_DEBUG_U64,
        (uint64_t)"windows Storport REPORT LUNS request result",
        (uint64_t)(int64_t)report_luns_result);
    if (report_luns_result < 0) return -1;
    if (report_luns_result != 0) goto cleanup;

    uint64_t discovered_target = 0U;
    uint32_t discovered_kind = UINT32_MAX;
    if (driver_context.storport_adapter_extension <= UINT64_MAX - 0x1B8U &&
        driver_compat_x64_guest_copy_from(
            &guest, driver_context.storport_adapter_extension + 0x1B0U,
            &discovered_target, sizeof(discovered_target)) == 0 &&
        discovered_target <= UINT64_MAX - 0x88U &&
        driver_compat_x64_guest_copy_from(
            &guest, discovered_target + 0x18U, &discovered_kind,
            sizeof(discovered_kind)) == 0) {
        (void)syscall2(
            SYS_DEBUG_U64,
            (uint64_t)"windows Storport target kind after REPORT LUNS",
            discovered_kind);
        if (discovered_kind == 1U &&
            driver_compat_x64_guest_copy_from(
                &guest, discovered_target + 0x40U, &discovered_kind,
                sizeof(discovered_kind)) == 0)
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows Storport target model bytes 0..3",
                discovered_kind);
    }

    volatile uint8_t *inquiry = (volatile uint8_t *)(uintptr_t)
        DRIVER_COMPAT_RUNNER_BLOCK_HOST_BASE;
    for (uint32_t i = 0U; i < 36U; ++i) inquiry[i] = 0U;
    cdb[0] = 0x12U; /* INQUIRY */
    cdb[4] = 36U;
    storport_block_probe_stage = 13U;
    int probe = runner_storport_run_srb(
        cdb, 6U, 36U, DRIVER_COMPAT_RUNNER_BLOCK_GUEST_BASE, iova,
        DRIVER_COMPAT_RUNNER_SRB_FLAGS_DATA_IN);
    if (probe < 0) return -1;
    if (probe != 0) goto cleanup;
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport INQUIRY peripheral",
                   inquiry[0]);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport INQUIRY response length",
                   inquiry[4]);
    (void)syscall2(
        SYS_DEBUG_U64,
        (uint64_t)"windows Storport INQUIRY vendor bytes",
        (uint64_t)inquiry[8] | (uint64_t)inquiry[9] << 8U |
            (uint64_t)inquiry[10] << 16U | (uint64_t)inquiry[11] << 24U |
            (uint64_t)inquiry[12] << 32U | (uint64_t)inquiry[13] << 40U |
            (uint64_t)inquiry[14] << 48U | (uint64_t)inquiry[15] << 56U);
    (void)syscall2(
        SYS_DEBUG_U64,
        (uint64_t)"windows Storport INQUIRY product bytes",
        (uint64_t)inquiry[16] | (uint64_t)inquiry[17] << 8U |
            (uint64_t)inquiry[18] << 16U | (uint64_t)inquiry[19] << 24U |
            (uint64_t)inquiry[20] << 32U | (uint64_t)inquiry[21] << 40U |
            (uint64_t)inquiry[22] << 48U | (uint64_t)inquiry[23] << 56U);
    if (!runner_storport_inquiry_is_direct_access(
            inquiry, storport_srb_last_transfer_length)) {
        (void)syscall2(
            SYS_DEBUG_U64,
            (uint64_t)"windows Storport INQUIRY direct-access data valid",
            0U);
        goto cleanup;
    }
    (void)syscall2(
        SYS_DEBUG_U64,
        (uint64_t)"windows Storport INQUIRY direct-access data valid", 1U);
    (void)syscall2(
        SYS_DEBUG_U64,
        (uint64_t)"windows Storport INQUIRY transferred bytes",
        storport_srb_last_transfer_length);
    (void)syscall2(
        SYS_DEBUG_U64,
        (uint64_t)"windows Storport INQUIRY SG list observed",
        storport_srb_last_sg_used);
    (void)syscall2(
        SYS_DEBUG_U64,
        (uint64_t)"windows Storport INQUIRY physical map observed",
        storport_srb_last_physical_address_used);
    (void)syscall2(
        SYS_DEBUG_U64,
        (uint64_t)"windows Storport INQUIRY HwBuildIo return",
        module.storport_build_io_return);
    (void)syscall2(
        SYS_DEBUG_U64,
        (uint64_t)"windows Storport INQUIRY HwStartIo invoked",
        module.storport_hw_start_io_invoked);
    (void)syscall2(
        SYS_DEBUG_U64,
        (uint64_t)"windows Storport INQUIRY HwStartIo return",
        module.storport_hw_start_io_return);
    (void)syscall2(
        SYS_DEBUG_U64,
        (uint64_t)"windows Storport INQUIRY IRQ count",
        storport_srb_irq_count);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport INQUIRY peripheral",
                   inquiry[0]);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport INQUIRY version",
                   inquiry[2]);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport INQUIRY response length",
                   inquiry[4]);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport INQUIRY bytes 0..7",
                   (uint64_t)inquiry[0] | (uint64_t)inquiry[1] << 8U |
                       (uint64_t)inquiry[2] << 16U |
                       (uint64_t)inquiry[3] << 24U |
                       (uint64_t)inquiry[4] << 32U |
                       (uint64_t)inquiry[5] << 40U |
                       (uint64_t)inquiry[6] << 48U |
                       (uint64_t)inquiry[7] << 56U);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport INQUIRY vendor bytes",
                   (uint64_t)inquiry[8] | (uint64_t)inquiry[9] << 8U |
                   (uint64_t)inquiry[10] << 16U |
                   (uint64_t)inquiry[11] << 24U |
                   (uint64_t)inquiry[12] << 32U |
                   (uint64_t)inquiry[13] << 40U |
                   (uint64_t)inquiry[14] << 48U |
                   (uint64_t)inquiry[15] << 56U);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport INQUIRY product bytes",
                   (uint64_t)inquiry[16] | (uint64_t)inquiry[17] << 8U |
                       (uint64_t)inquiry[18] << 16U |
                       (uint64_t)inquiry[19] << 24U |
                       (uint64_t)inquiry[20] << 32U |
                       (uint64_t)inquiry[21] << 40U |
                       (uint64_t)inquiry[22] << 48U |
                       (uint64_t)inquiry[23] << 56U);
    for (uint32_t i = 0U; i < sizeof(cdb); ++i) cdb[i] = 0U;
    cdb[0] = 0x9EU; /* READ CAPACITY(16) */
    cdb[1] = 0x10U;
    runner_write_be32(cdb + 10U, 32U);
    storport_block_probe_stage = 6U;
    probe = runner_storport_run_srb(
        cdb, 16U, 32U, DRIVER_COMPAT_RUNNER_BLOCK_GUEST_BASE, iova,
        DRIVER_COMPAT_RUNNER_SRB_FLAGS_DATA_IN);
    if (probe < 0) return -1;
    if (probe == 0) {
        const uint8_t *capacity = (const uint8_t *)(uintptr_t)
            DRIVER_COMPAT_RUNNER_BLOCK_HOST_BASE;
        last_lba = runner_read_be64(capacity);
        sector_size = runner_read_be32(capacity + 8U);
    } else {
        storport_block_probe_stage = 7U;
        volatile uint8_t *capacity = (volatile uint8_t *)(uintptr_t)
            DRIVER_COMPAT_RUNNER_BLOCK_HOST_BASE;
        for (uint32_t i = 0U; i < 8U; ++i) capacity[i] = 0U;
        for (uint32_t i = 0U; i < 16U; ++i) cdb[i] = 0U;
        cdb[0] = 0x25U; /* READ CAPACITY(10) */
        probe = runner_storport_run_srb(
            cdb, 10U, 8U, DRIVER_COMPAT_RUNNER_BLOCK_GUEST_BASE, iova,
            DRIVER_COMPAT_RUNNER_SRB_FLAGS_DATA_IN);
        if (probe < 0) return -1;
        if (probe != 0) goto cleanup;
        last_lba = runner_read_be32((const uint8_t *)(uintptr_t)
            DRIVER_COMPAT_RUNNER_BLOCK_HOST_BASE);
        sector_size = runner_read_be32((const uint8_t *)(uintptr_t)
            (DRIVER_COMPAT_RUNNER_BLOCK_HOST_BASE + 4U));
        if (last_lba == UINT32_MAX) goto cleanup;
    }
    if (last_lba == UINT64_MAX || sector_size < 512U ||
        sector_size > DRIVER_COMPAT_RUNNER_PAGE_SIZE ||
        (sector_size & (sector_size - 1U)) != 0U)
        goto cleanup;
    storport_block_probe_stage = 8U;
    *sector_size_out = sector_size;
    *sector_count_out = last_lba + 1U;
    result = 0;

cleanup:
    if (runner_block_release_buffer((uint32_t)cap,
            DRIVER_COMPAT_RUNNER_BLOCK_HOST_BASE, iova, 1U,
            (uint8_t)mapped, (uint8_t)dma_mapped,
            (uint8_t)guest_region) != 0) {
        storport_block_probe_stage = 10U;
        return -1;
    }
    if (result == 0) storport_block_probe_stage = 11U;
    return result;
}

static int runner_block_register(void) {
    uint32_t sector_size = 0U;
    uint64_t sector_count = 0U;
    if (OS_WINDOWS_DRIVER_BLOCK_AUTHORITY_CAP == UINT32_MAX) return 0;
    if (OS_WINDOWS_DRIVER_BLOCK_AUTHORITY_CAP >= CAP_HANDLE_LIMIT ||
        module.storport_initialize_status != 1U ||
        (module.entry_result.add_device && driver_context.pnp_started != 1U))
        return -1;
    int probe_result =
        runner_block_probe_capacity(&sector_size, &sector_count);
    if (probe_result != 0) {
        runner_storahci_log_port0_snapshot("block probe failure");
        runner_storahci_log_port0_command();
        runner_storahci_log_command_history();
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB MMIO read count",
                       guest.debug_mmio_read_count);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB last MMIO address",
                       guest.debug_mmio_last_address);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB last MMIO value",
                       guest.debug_mmio_last_value);
        uint64_t abar_guest = driver_context.storport_adapter_extension;
        if (driver_compat_x64_guest_copy_from(
                &guest, abar_guest + 0x190U,
                &abar_guest, sizeof(abar_guest)) == 0 &&
            abar_guest <= UINT64_MAX - 0x14U) {
            for (uint32_t i = 0U;
                 i < guest.mmio_region_count &&
                     i < DRIVER_COMPAT_X64_MMIO_REGION_MAX;
                 ++i) {
                const driver_compat_x64_mmio_region_t *region =
                    &guest.mmio_regions[i];
                if (abar_guest + 0x14U <= region->guest_base ||
                    abar_guest + 0x10U >= region->guest_base + region->size)
                    continue;
                volatile uint32_t *version = (volatile uint32_t *)(void *)(
                    region->host_base + (abar_guest + 0x10U -
                                         region->guest_base));
                (void)syscall2(
                    SYS_DEBUG_U64,
                    (uint64_t)"windows StorAHCI VS diagnostic valid", 1U);
                (void)syscall2(
                    SYS_DEBUG_U64,
                    (uint64_t)"windows StorAHCI VS diagnostic value",
                    *version);
                break;
            }
        }
        /* StorAHCI's HwBuildIo indexes its per-target state through these
         * adapter-extension fields. Capture them with the failing SRB so a
         * NO_DEVICE completion can be distinguished from a request/DMA fault. */
        uint64_t adapter_extension =
            driver_context.storport_adapter_extension;
        uint32_t adapter_flags = UINT32_MAX;
        if (adapter_extension <= UINT64_MAX - 0x30U &&
            driver_compat_x64_guest_copy_from(
                &guest, adapter_extension + 0x2CU,
                &adapter_flags, sizeof(adapter_flags)) == 0)
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows Storport HwBuildIo adapter flags",
                adapter_flags);
        uint64_t abar_address = 0U;
        if (adapter_extension <= UINT64_MAX - 0x198U &&
            driver_compat_x64_guest_copy_from(
                &guest, adapter_extension + 0x190U,
                &abar_address, sizeof(abar_address)) == 0) {
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows Storport HwBuildIo ABAR pointer",
                abar_address);
            uint32_t abar_version = UINT32_MAX;
            if (abar_address <= UINT64_MAX - 0x14U &&
                driver_compat_x64_guest_copy_from(
                    &guest, abar_address + 0x10U,
                    &abar_version, sizeof(abar_version)) == 0)
                (void)syscall2(
                    SYS_DEBUG_U64,
                    (uint64_t)"windows Storport HwBuildIo ABAR version",
                    abar_version);
        }
        uint32_t target_count = UINT32_MAX;
        if (adapter_extension <= UINT64_MAX - 0x188U &&
            driver_compat_x64_guest_copy_from(
                &guest, adapter_extension + 0x184U,
                &target_count, sizeof(target_count)) == 0) {
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport target table count",
                           target_count);
            for (uint32_t i = 0U; i < 1U; ++i) {
                uint64_t target_state = 0U;
                if (driver_compat_x64_guest_copy_from(
                        &guest, adapter_extension + 0x1B0U +
                            (uint64_t)i * sizeof(target_state),
                        &target_state, sizeof(target_state)) != 0)
                    break;
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport target table entry",
                               ((uint64_t)i << 56U) |
                                   (target_state & 0x00FFFFFFFFFFFFFFULL));
                if (i == 0U && target_state <= UINT64_MAX - 0x258U) {
                    uint64_t target_flags = UINT64_MAX;
                    if (driver_compat_x64_guest_copy_from(
                            &guest, target_state + 0x250U,
                            &target_flags, sizeof(target_flags)) == 0)
                        (void)syscall2(
                            SYS_DEBUG_U64,
                            (uint64_t)"windows Storport target 0 flags",
                            target_flags);
                    uint32_t target_status = UINT32_MAX;
                    if (driver_compat_x64_guest_copy_from(
                            &guest, target_state + 0x10U,
                            &target_status, sizeof(target_status)) == 0)
                        (void)syscall2(
                            SYS_DEBUG_U64,
                            (uint64_t)"windows Storport target 0 status",
                            target_status);
                    uint32_t target_kind = UINT32_MAX;
                    if (driver_compat_x64_guest_copy_from(
                            &guest, target_state + 0x18U,
                            &target_kind, sizeof(target_kind)) == 0)
                        (void)syscall2(
                            SYS_DEBUG_U64,
                            (uint64_t)"windows Storport target 0 kind",
                            target_kind);
                }
            }
        }
        if (adapter_extension <= UINT64_MAX - 0x198U) {
            uint64_t adapter_port_mmio = 0U;
            if (driver_compat_x64_guest_copy_from(
                    &guest, adapter_extension + 0x190U,
                    &adapter_port_mmio, sizeof(adapter_port_mmio)) == 0) {
                (void)syscall2(
                    SYS_DEBUG_U64,
                    (uint64_t)"windows Storport adapter MMIO base",
                    adapter_port_mmio);
            }
        }
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport block probe result",
                       (uint64_t)(int64_t)probe_result);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport block probe stage",
                       storport_block_probe_stage);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB stage",
                       storport_srb_stage);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB IRQ count",
                       storport_srb_irq_count);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB last IRQ result",
                       (uint64_t)(int64_t)storport_srb_last_irq_result);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB completion count",
                       storport_srb_completion_count);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB status",
                       storport_srb_last_status);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB SCSI status",
                       storport_srb_last_scsi_status);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB transfer length",
                       storport_srb_last_transfer_length);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB CDB opcode",
                       storport_srb_last_cdb_opcode);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB CDB length",
                       storport_srb_last_cdb_length);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB request flags",
                       storport_srb_last_request_flags);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB extended packet",
                       storport_srb_last_extended);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB SG list observed",
                       storport_srb_last_sg_used);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB physical map observed",
                       storport_srb_last_physical_address_used);
        uint32_t notification_count =
            driver_context.storport_notification_trace_count;
        if (notification_count >
            DRIVER_COMPAT_WINDOWS_STORPORT_NOTIFICATION_TRACE_MAX)
            notification_count =
                DRIVER_COMPAT_WINDOWS_STORPORT_NOTIFICATION_TRACE_MAX;
        for (uint32_t i = 0U; i < notification_count; ++i) {
            const driver_compat_windows_storport_notification_trace_t *entry =
                &driver_context.storport_notification_trace[i];
            uint64_t type_id = ((uint64_t)i << 32U) |
                               entry->notification_type;
            uint64_t result_id = ((uint64_t)i << 32U) |
                                 (uint32_t)entry->handler_result;
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport SRB notification index/type",
                           type_id);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport SRB notification RIP",
                           entry->guest_rip);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport SRB notification device extension",
                           entry->device_extension);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport SRB notification result",
                           result_id);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport SRB notification argument 1",
                           entry->argument1);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport SRB notification argument 2",
                           entry->argument2);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport SRB notification argument 3",
                           entry->argument3);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport SRB notification argument 4",
                           entry->argument4);
        }
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB guest RIP",
                       guest.rip);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB guest fault",
                       guest.fault);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB memory fault address",
                       guest.debug_memory_fault_address);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB memory fault width",
                       guest.debug_memory_fault_width);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB memory fault write",
                       guest.debug_memory_fault_write);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB memory fault reason",
                       guest.debug_memory_fault_reason);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB fault instruction offset",
                       guest.debug_faulting_instruction_offset);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB fault opcode",
                       guest.debug_faulting_opcode);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB fault address flags",
                       guest.debug_faulting_address_flags);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB fault address scale",
                       guest.debug_faulting_address_scale);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB fault base value",
                       guest.debug_faulting_base_value);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB fault index value",
                       guest.debug_faulting_index_value);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB fault displacement",
                       (uint64_t)guest.debug_faulting_displacement);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport SRB guest fuel",
                       guest.fuel_remaining);
        return -1;
    }
    int64_t endpoint = (int64_t)syscall0(SYS_EP_CREATE);
    if (endpoint < 0 || endpoint >= (int64_t)CAP_HANDLE_LIMIT) return -1;
    if ((int64_t)syscall4(
            SYS_BLOCK_REGISTER_ENDPOINT,
            OS_WINDOWS_DRIVER_BLOCK_AUTHORITY_CAP, (uint64_t)endpoint,
            sector_size, sector_count) != 0) {
        (void)syscall2(SYS_CAP_REVOKE, (uint64_t)endpoint,
                       CAP_READ | CAP_WRITE | CAP_GRANT);
        return -1;
    }
    block_endpoint_cap_handle = (int32_t)endpoint;
    block_endpoint_registered = 1U;
    block_sector_size = sector_size;
    block_sector_count = sector_count;
    runner_log("windows-driver-compat: Storport block endpoint registered");
    return 0;
}

static int runner_block_reply(int success) {
    ipc_msg_t reply = {0};
    if (block_endpoint_cap_handle < 0 || !block_endpoint_registered)
        return -1;
    reply.label = BLOCK_DRIVER_REPLY_LABEL;
    reply.data[0] = success ? 0U : 1U;
    reply.cap_handle = -1;
    return (int64_t)syscall2(
        SYS_EP_REPLY, (uint32_t)block_endpoint_cap_handle,
        (uint64_t)(uintptr_t)&reply) == 0 ? 0 : -1;
}

static void runner_log_block_buffer_sample(const char *label0,
                                           const char *label1) {
    if (!OS_STORAHCI_VERBOSE_TRACE) return;
    const volatile uint8_t *bytes =
        (const volatile uint8_t *)(uintptr_t)
            DRIVER_COMPAT_RUNNER_REQUEST_BASE;
    uint64_t first = 0U, second = 0U;
    for (uint32_t i = 0U; i < 8U; ++i) {
        first |= (uint64_t)bytes[i] << (i * 8U);
        second |= (uint64_t)bytes[i + 8U] << (i * 8U);
    }
    (void)syscall2(SYS_DEBUG_U64, (uint64_t)label0, first);
    (void)syscall2(SYS_DEBUG_U64, (uint64_t)label1, second);
}

static void runner_log_block_guest_sample(const char *label0,
                                          const char *label1,
                                          uint64_t guest_address) {
    if (!OS_STORAHCI_VERBOSE_TRACE) return;
    uint8_t bytes[16];
    uint64_t first = 0U, second = 0U;
    if (!guest_address || driver_compat_x64_guest_copy_from(
            &guest, guest_address, bytes, sizeof(bytes)) != 0) {
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"StorAHCI guest buffer sample unavailable",
                       guest_address);
        return;
    }
    for (uint32_t i = 0U; i < 8U; ++i) {
        first |= (uint64_t)bytes[i] << (i * 8U);
        second |= (uint64_t)bytes[i + 8U] << (i * 8U);
    }
    (void)syscall2(SYS_DEBUG_U64, (uint64_t)label0, first);
    (void)syscall2(SYS_DEBUG_U64, (uint64_t)label1, second);
}

static int runner_block_service_one(void) {
    ipc_msg_t request = {0};
    request.cap_handle = -1;
    if (!block_endpoint_registered || block_endpoint_cap_handle < 0) return 0;
    int64_t receive_result = (int64_t)syscall2(
        SYS_EP_TRY_RECV, (uint32_t)block_endpoint_cap_handle,
        (uint64_t)(uintptr_t)&request);
    if (receive_result == -2) return 0;
    if (receive_result != 0) return -1;

    uint64_t operation = request.data[0];
    uint64_t first = request.data[1];
    uint64_t count64 = request.data[2];
    runner_log("windows-driver-compat: block request received");
    if (OS_STORAHCI_VERBOSE_TRACE) {
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI block request label",
                       request.label);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI block request operation",
                       operation);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI block request first sector",
                       first);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI block request sector count",
                       count64);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI block request cap handle",
                       (uint64_t)(int64_t)request.cap_handle);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI block request cap rights",
                       request.cap_rights);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows StorAHCI block request cap flags",
                       request.cap_flags);
    }
    if (request.label != BLOCK_DRIVER_REQUEST_LABEL || request.reserved ||
        request.cap_rights != (request.cap_flags ?
            (CAP_READ | CAP_WRITE) : 0U)) {
        runner_log("windows-driver-compat: block request metadata rejected");
        if (discard_request_capability(&request, 0) != 0) return -1;
        return runner_block_reply(0);
    }

    uint32_t cap = UINT32_MAX;
    uint64_t pages = 0U, bytes = 0U, iova = 0U;
    uint8_t cpu_mapped = 0U, dma_mapped = 0U, guest_region = 0U;
    uint8_t cdb[16] = {0};
    uint8_t data_flags = 0U;
    int io_result = 1;

    if (operation == BLOCK_DRIVER_FLUSH) {
        if (first || count64 || request.cap_flags || request.cap_handle != -1)
            goto reply_error;
        cdb[0] = 0x35U; /* SYNCHRONIZE CACHE(10) */
        io_result = runner_storport_run_srb(cdb, 10U, 0U, 0U, 0U, 0U);
        if (io_result < 0) return -1;
        return runner_block_reply(io_result == 0);
    }

    if ((operation != BLOCK_DRIVER_READ && operation != BLOCK_DRIVER_WRITE) ||
        !count64 || count64 > UINT32_MAX ||
        first > UINT64_MAX - count64 ||
        request.cap_flags != IPC_CAP_PRESENT || request.cap_handle < 0 ||
        (uint32_t)request.cap_handle >= CAP_HANDLE_LIMIT ||
        request.cap_rights != (CAP_READ | CAP_WRITE))
        goto reply_error;

    if (!block_sector_size || !block_sector_count || first >= block_sector_count ||
        count64 > block_sector_count - first ||
        count64 > DRIVER_COMPAT_RUNNER_BLOCK_MAX_BYTES / block_sector_size)
        goto reply_error;
    bytes = count64 * block_sector_size;
    pages = (bytes + DRIVER_COMPAT_RUNNER_PAGE_SIZE - 1U) /
            DRIVER_COMPAT_RUNNER_PAGE_SIZE;
    if (!pages || driver_context.dma_active_pages >
                      driver_context.dma_page_quota ||
        pages > driver_context.dma_page_quota -
                    driver_context.dma_active_pages)
        goto reply_error;
    cap = (uint32_t)request.cap_handle;
    uint64_t object_pages = syscall1(SYS_MEMOBJ_GET_PAGES, cap);
    if (!object_pages || object_pages == UINT64_MAX ||
        object_pages > DRIVER_COMPAT_RUNNER_BLOCK_MAX_BYTES /
                           DRIVER_COMPAT_RUNNER_PAGE_SIZE)
        goto reply_error;
    if (pages > object_pages)
        goto reply_error;
    if ((int64_t)syscall3(SYS_MEMOBJ_MAP, cap,
                          DRIVER_COMPAT_RUNNER_REQUEST_BASE,
                          MEMOBJ_MAP_WRITE) != 0)
        goto reply_error;
    cpu_mapped = 1U;
    if (operation == BLOCK_DRIVER_WRITE)
        runner_log_block_buffer_sample(
            "StorAHCI WRITE buffer before SRB qword0",
            "StorAHCI WRITE buffer before SRB qword1");
    /* DMA leases are exclusive of pre-existing CPU aliases. Drop the
     * initialization mapping before granting the device an IOVA, then restore
     * the runner-owned mapping only after the lease is active. The runner
     * serializes this guest callback path; the lease remains live until SRB
     * completion and is revoked before the caller consumes READ data. */
    if ((int64_t)syscall2(SYS_MEMOBJ_UNMAP, cap,
                          DRIVER_COMPAT_RUNNER_REQUEST_BASE) != 0)
        goto cleanup_request;
    cpu_mapped = 0U;
    uint8_t dma_permissions = operation == BLOCK_DRIVER_READ
        ? DMA_DEVICE_WRITE : DMA_DEVICE_READ;
    iova = syscall6(SYS_DMA_MAP_AUTO,
                    driver_context.device_cap_handle, cap, 0U, pages,
                    dma_permissions, driver_context.dma_address_bits);
    if (iova == UINT64_MAX) {
        runner_log("windows-driver-compat: block DMA map failed");
        goto cleanup_request;
    }
    dma_mapped = 1U;
    uint32_t cpu_map_flags = operation == BLOCK_DRIVER_READ
        ? 0U : MEMOBJ_MAP_WRITE;
    uint32_t guest_memory_flags = DRIVER_COMPAT_X64_MEMORY_READ |
        (operation == BLOCK_DRIVER_READ
            ? 0U : DRIVER_COMPAT_X64_MEMORY_WRITE);
    if ((int64_t)syscall3(SYS_MEMOBJ_MAP, cap,
                          DRIVER_COMPAT_RUNNER_REQUEST_BASE,
                          cpu_map_flags) != 0) {
        runner_log("windows-driver-compat: block CPU remap failed");
        goto cleanup_request;
    }
    cpu_mapped = 1U;
    if (driver_compat_x64_dma_region_install(
            &guest, DRIVER_COMPAT_RUNNER_BLOCK_GUEST_BASE,
            iova,
            pages * DRIVER_COMPAT_RUNNER_PAGE_SIZE,
        (volatile void *)(uintptr_t)DRIVER_COMPAT_RUNNER_REQUEST_BASE,
            guest_memory_flags) != 0) {
        runner_log("windows-driver-compat: block guest DMA region install failed");
        goto cleanup_request;
    }
    guest_region = 1U;

    if (operation == BLOCK_DRIVER_WRITE)
        runner_log_block_guest_sample(
            "StorAHCI WRITE guest buffer before SRB qword0",
            "StorAHCI WRITE guest buffer before SRB qword1",
            DRIVER_COMPAT_RUNNER_BLOCK_GUEST_BASE);

    cdb[0] = operation == BLOCK_DRIVER_READ ? 0x88U : 0x8AU;
    runner_write_be64(cdb + 2U, first);
    runner_write_be32(cdb + 10U, (uint32_t)count64);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI block CDB opcode",
                   cdb[0]);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI block CDB transfer bytes",
                   bytes);
    data_flags = operation == BLOCK_DRIVER_READ
        ? DRIVER_COMPAT_RUNNER_SRB_FLAGS_DATA_IN
        : DRIVER_COMPAT_RUNNER_SRB_FLAGS_DATA_OUT;
    io_result = runner_storport_run_srb(
        cdb, 16U, (uint32_t)bytes, DRIVER_COMPAT_RUNNER_BLOCK_GUEST_BASE,
        iova, data_flags);
    if (io_result < 0) {
        (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport block SRB error",
                       (uint64_t)(int64_t)io_result);
        (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport block SRB stage",
                       storport_srb_stage);
        (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport block module state",
                       module.state);
        (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport block guest fault",
                       guest.fault);
        (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport block guest RIP",
                       guest.rip);
        return -1;
    }
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI block SRB result",
                   (uint64_t)io_result);
    if (operation == BLOCK_DRIVER_WRITE)
        runner_log_block_buffer_sample(
            "StorAHCI WRITE buffer after SRB qword0",
            "StorAHCI WRITE buffer after SRB qword1");
    if (operation == BLOCK_DRIVER_WRITE)
        runner_log_block_guest_sample(
            "StorAHCI WRITE guest buffer after SRB qword0",
            "StorAHCI WRITE guest buffer after SRB qword1",
            DRIVER_COMPAT_RUNNER_BLOCK_GUEST_BASE);

cleanup_request:
    if (runner_block_release_buffer(cap,
            DRIVER_COMPAT_RUNNER_REQUEST_BASE, iova, pages,
            cpu_mapped, dma_mapped, guest_region) != 0)
        return -1;
    return runner_block_reply(io_result == 0);

reply_error:
    runner_log("windows-driver-compat: block request rejected by bounds");
    if (request.cap_flags && discard_request_capability(&request, 0) != 0)
        return -1;
    return runner_block_reply(0);
}

static int runner_storport_irq_discard(void) {
    ipc_msg_t event = {0};
    runner_storport_irq_route_t route;
    uint32_t message_id = 0U;
    if (!storport_irq_bound || storport_irq_cap_handle < 0 ||
        storport_irq_endpoint_cap_handle < 0)
        return 0;
    if (storport_deferred_irq.active == 1U) {
        message_id = storport_deferred_irq.message_id;
        if (runner_storport_irq_route(message_id, &route) ||
            storport_deferred_irq.irq_cap_handle != (uint32_t)route.cap ||
            storport_deferred_irq.endpoint_cap_handle != (uint32_t)route.endpoint ||
            !runner_storport_irq_event_valid(&storport_deferred_irq.event)) return -1;
    } else {
        if (storport_deferred_irq.active) return -1;
        int result = runner_storport_irq_poll(&event, &message_id);
        if (result <= 0) return result;
        if (runner_storport_irq_route(message_id, &route)) return -1;
    }
    if ((int64_t)syscall1(SYS_IRQ_ACK, (uint32_t)route.cap) != 0) return -1;
    storport_deferred_irq = (runner_storport_deferred_irq_t){0};
    return 1;
}

static int runner_storport_irq_release(void) {
    /* Retire higher table entries first so the remaining message IDs stay
     * stable while queued interrupts are drained. */
    while (storport_irq_route_count > 1U) {
        uint32_t id = storport_irq_route_count - 1U;
        runner_storport_irq_route_t *route = &storport_extra_routes[id - 1U];
        if (route->bound) {
            uint32_t attempt;
            for (attempt = 0; attempt < 32U; ++attempt) {
                int result = module.storport_initialize_status == 1U
                    ? runner_storport_irq_service() : runner_storport_irq_discard();
                if (result < 0) return -1;
                if ((int64_t)syscall1(SYS_IRQ_UNBIND, (uint32_t)route->cap) == 0) {
                    route->bound = 0U;
                    break;
                }
                (void)syscall1(SYS_YIELD, 0);
            }
            if (route->bound) return -1;
        }
        if (route->cap >= 0) {
            if ((int64_t)syscall2(SYS_CAP_REVOKE, (uint32_t)route->cap,
                                  CAP_READ | CAP_WRITE) != 0) return -1;
            route->cap = -1;
        }
        if (route->endpoint >= 0) {
            if ((int64_t)syscall2(SYS_CAP_REVOKE, (uint32_t)route->endpoint,
                                  CAP_READ | CAP_WRITE | CAP_GRANT) != 0) return -1;
            route->endpoint = -1;
        }
        *route = (runner_storport_irq_route_t){0};
        --storport_irq_route_count;
        if (driver_context.storport_msi_count > id) {
            driver_context.storport_msi[id] = (os_irq_msi_info_t){0};
            driver_context.storport_msi_count = id;
        }
        if (storport_irq_next >= storport_irq_route_count) storport_irq_next = 0U;
    }
    if (storport_irq_bound) {
        uint32_t attempt;
        for (attempt = 0; attempt < 32U; ++attempt) {
            int service_result = module.storport_initialize_status == 1U
                ? runner_storport_irq_service()
                : runner_storport_irq_discard();
            if (service_result < 0) return -1;
            if ((int64_t)syscall1(
                    SYS_IRQ_UNBIND,
                    (uint32_t)storport_irq_cap_handle) == 0) {
                storport_irq_bound = 0U;
                storport_irq_route_count = 0U;
                storport_irq_next = 0U;
                driver_context.storport_msi_count = 0U;
                driver_context.storport_msi[0] = (os_irq_msi_info_t){0};
                break;
            }
            (void)syscall1(SYS_YIELD, 0);
        }
        if (storport_irq_bound) return -1;
    }

    if (storport_irq_cap_handle >= 0) {
        if ((int64_t)syscall2(SYS_CAP_REVOKE,
                              (uint32_t)storport_irq_cap_handle,
                              CAP_READ | CAP_WRITE) != 0)
            return -1;
        storport_irq_cap_handle = -1;
    }
    if (storport_irq_endpoint_cap_handle >= 0) {
        if ((int64_t)syscall2(SYS_CAP_REVOKE,
                              (uint32_t)storport_irq_endpoint_cap_handle,
                              CAP_READ | CAP_WRITE | CAP_GRANT) != 0)
            return -1;
        storport_irq_endpoint_cap_handle = -1;
    }
    return 0;
}

static int runner_storport_workspace_release(void) {
    if (!storport_workspace_address) return 0;
    if (guest.state != DRIVER_COMPAT_X64_HALTED ||
        driver_compat_windows_shim_cleanup_mmio(&binding, &guest) != 0 ||
        driver_compat_x64_guest_heap_free_quiescent(
            &guest, storport_workspace_address) != 0)
        return -1;
    storport_workspace_address = 0U;
    return 0;
}

static int runner_storport_initialize_finish(int result) {
    if (storport_initialize_bus_master_enabled) {
        if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                              driver_context.device_cap_handle, 0U) != 0)
            return -1;
        storport_initialize_bus_master_enabled = 0U;
    }
    return result;
}

static int runner_storport_initialize(void) {
    uint8_t initialized = 0U;
    storport_initialize_failure = 0U;
    storport_initialize_last_step = INT32_MIN;
    runner_storahci_log_flags_sample(
        "windows StorAHCI LogFlags after FindAdapter");
    (void)syscall2(
        SYS_DEBUG_U64,
        (uint64_t)"windows StorAHCI PxSSTS0 sample valid",
        storport_find_adapter_port0_ssts_valid);
    (void)syscall2(
        SYS_DEBUG_U64,
        (uint64_t)"windows StorAHCI PxSSTS0 after FindAdapter",
        storport_find_adapter_port0_ssts_valid
            ? storport_find_adapter_port0_ssts : UINT32_MAX);
    (void)syscall2(
        SYS_DEBUG_U64,
        (uint64_t)"windows StorAHCI PxSSTS0 DET",
        storport_find_adapter_port0_ssts_valid
            ? (storport_find_adapter_port0_ssts & 0x0fU) : UINT32_MAX);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI MMIO mapping count",
                   storport_find_adapter_mapping_count);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI first MMIO mapping size",
                   storport_find_adapter_first_mapping_size);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI first MMIO guest pointer",
                   storport_find_adapter_first_mapping_guest);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI last MMIO address",
                   guest.debug_mmio_last_address);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI last MMIO value",
                   guest.debug_mmio_last_value);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI last MMIO width",
                   guest.debug_mmio_last_width);
    for (uint32_t i = 0U; i < guest.debug_mmio_trace_count; ++i) {
        uint32_t index = guest.debug_mmio_trace_count <
                                 DRIVER_COMPAT_X64_DEBUG_MMIO_TRACE_MAX
            ? i
            : (guest.debug_mmio_trace_next + i) %
                  DRIVER_COMPAT_X64_DEBUG_MMIO_TRACE_MAX;
        uint64_t address = guest.debug_mmio_trace_address[index];
        for (uint32_t m = 0U;
             m < DRIVER_COMPAT_WINDOWS_MMIO_MAPPING_MAX; ++m) {
            const driver_compat_windows_mmio_mapping_t *mapping =
                &driver_context.mappings[m];
            if (!mapping->active || address < mapping->guest_pointer ||
                address - mapping->guest_pointer >= mapping->requested_size)
                continue;
            uint64_t offset = address - mapping->guest_pointer;
            if (guest.debug_mmio_trace_width[index] == 32U) {
                uint64_t port_offset = offset & 0x7fU;
                const char *register_name = 0;
                if (offset >= 0x120U && offset <= 0x120U + 31U * 0x80U &&
                    (port_offset == 0x20U || port_offset == 0x24U ||
                     port_offset == 0x28U)) {
                    register_name = port_offset == 0x20U
                        ? "windows StorAHCI traced PxTFD value"
                        : port_offset == 0x24U
                            ? "windows StorAHCI traced PxSIG value"
                            : "windows StorAHCI traced PxSSTS value";
                }
                if (register_name) {
                    (void)syscall2(SYS_DEBUG_U64,
                        (uint64_t)"windows StorAHCI traced port-register offset",
                        offset);
                    (void)syscall2(SYS_DEBUG_U64,
                        (uint64_t)register_name,
                        guest.debug_mmio_trace_value[index]);
                }
            }
            break;
        }
    }
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows StorAHCI PxSSTS0 read failure",
                   storport_find_adapter_ssts_read_failure);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport workspace address",
                   storport_workspace_address);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport device capability",
                   (uint64_t)(uint32_t)driver_context.device_cap_handle);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport interrupt callback",
                   module.storport_message_interrupt
                       ? module.storport_message_interrupt
                       : driver_context.storport.hw_interrupt);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport adapter-control callback",
                   driver_context.storport.hw_adapter_control);
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport unit-control callback",
                   driver_context.storport.hw_unit_control);
    if (!storport_workspace_address ||
        driver_context.device_cap_handle >= CAP_HANDLE_LIMIT ||
        (!module.storport_message_interrupt &&
         !driver_context.storport.hw_interrupt)) {
        storport_initialize_failure = 1U;
        return -1;
    }
    if (OS_STORPORT_PROBE_MSIX_ROUTES) {
        /* Opt-in hardware probe before HwInitialize and DMA. No miniport
         * callbacks are invoked while the temporary routes are installed. */
        storport_msix_probe_active = 1U;
        int result = runner_storport_irq_bind();
        storport_msix_probe_active = 0U;
        uint32_t count = storport_irq_route_count;
        int valid = result == 0 && count >= 2U &&
            driver_context.storport_msi_count == count &&
            driver_context.storport_msi[0].mode == OS_IRQ_MSI_MODE_MSIX;
        if (runner_storport_irq_release() != 0 || !valid) {
            storport_initialize_failure = 1U;
            return -1;
        }
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport MSI-X routes verified", count);
    }
    if (driver_context.dma_active_pages &&
        driver_context.dma_active_pages <= driver_context.dma_page_quota) {
        if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                              driver_context.device_cap_handle, 1U) != 0) {
            storport_initialize_failure = 1U;
            return -1;
        }
        storport_initialize_bus_master_enabled = 1U;
    }
    int irq_bind_result = runner_storport_irq_bind();
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows Storport IRQ bind result",
                   (uint64_t)(int64_t)irq_bind_result);
    if (irq_bind_result != 0 ||
        driver_compat_windows_module_storport_initialize(
            &module, DRIVER_COMPAT_RUNNER_STORPORT_DEVICE_IRQL,
            DRIVER_COMPAT_RUNNER_FUEL) != 0) {
        storport_initialize_failure = 1U;
        return runner_storport_initialize_finish(-1);
    }

    while (module.state ==
           DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_INITIALIZE_RUNNING) {
        driver_compat_windows_module_step_result_t step = runner_module_step();
        storport_initialize_last_step = (int32_t)step;
        if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
            step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR) {
            storport_initialize_failure = 2U;
            return runner_storport_initialize_finish(-1);
        }
        if (step ==
            DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_INITIALIZE_COMPLETE)
            break;
        if (step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED) {
            storport_initialize_failure = 3U;
            return runner_storport_initialize_finish(-1);
        }
        (void)syscall1(SYS_YIELD, 0);
    }
    if (module.state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        runner_guest_irql_quiescent() == 0 ||
        driver_compat_windows_module_take_storport_initialize_result(
            &module, &initialized) != 0) {
        storport_initialize_failure = 4U;
        return runner_storport_initialize_finish(-1);
    }
    if (!initialized) {
        storport_initialize_failure = 5U;
        return runner_storport_initialize_finish(0);
    }

    runner_storahci_log_flags_sample(
        "windows StorAHCI LogFlags before passive init");
    if (driver_context.storport_passive_initialize_enabled) {
        uint8_t passive_initialized = 0U;
        uint64_t passive_deadline = runner_deadline_after_ticks(
            180U * KERNEL_CLOCK_TICK_HZ);
        uint64_t passive_sample = runner_deadline_after_ticks(
            2U * KERNEL_CLOCK_TICK_HZ);
        uint32_t passive_interrupts = 0U;
        uint32_t passive_steps = 0U;
        driver_context.storport_passive_initialize_active = 1U;
        if (driver_compat_windows_module_storport_passive_initialize(
                &module, DRIVER_COMPAT_RUNNER_FUEL) != 0) {
            driver_context.storport_passive_initialize_active = 0U;
            storport_initialize_failure = 7U;
            return runner_storport_initialize_finish(-1);
        }
        while (module.state == DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_PASSIVE_INITIALIZE_RUNNING) {
            driver_compat_windows_module_step_result_t step = runner_module_step();
            if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
                step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR) {
                driver_context.storport_passive_initialize_active = 0U;
                storport_initialize_failure = 8U;
                return runner_storport_initialize_finish(-1);
            }
            if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_PASSIVE_INITIALIZE_COMPLETE)
                break;
            if (step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED) {
                driver_context.storport_passive_initialize_active = 0U;
                storport_initialize_failure = 9U;
                return runner_storport_initialize_finish(-1);
            }
            /* Bound scheduler and IRQ polling overhead while retaining a
             * frequent interrupt opportunity at DBT block boundaries. */
            if (++passive_steps < DRIVER_COMPAT_RUNNER_STORPORT_TIMER_STEP_BATCH)
                continue;
            passive_steps = 0U;
            uint64_t now = syscall0(SYS_CLOCK_TICKS);
            if (now >= passive_deadline) {
                driver_context.storport_passive_initialize_active = 0U;
                storport_initialize_failure = 13U;
                return runner_storport_initialize_finish(-1);
            }
            if (now >= passive_sample) {
                driver_compat_windows_hostcall_diagnostic_t hostcall = {0};
                driver_compat_windows_shim_hostcall_diagnostics(&hostcall);
                (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport passive guest RIP", guest.rip);
                (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport passive IRQL", driver_context.current_irql);
                (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport passive spinlocks", driver_context.spinlock_depth);
                (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport passive flags", guest.rflags);
                (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport passive interrupts serviced", passive_interrupts);
                (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport passive last shim", hostcall.shim_id);
                (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport passive extended code", hostcall.extended_function_code);
                (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport passive shim argument 2", hostcall.argument2);
                {
                    kernel_device_info_t device = {0};
                    if (driver_pci_get_info(driver_context.device_cap_handle, &device) == 0)
                        runner_storport_nvme_discovery_snapshot(&device);
                }
                passive_sample = UINT64_MAX;
            }
            int passive_irq = runner_storport_irq_service_mode(0U, 1);
            if (passive_irq < 0) {
                driver_context.storport_passive_initialize_active = 0U;
                storport_initialize_failure = 12U;
                return runner_storport_initialize_finish(-1);
            }
            if (passive_irq > 0) ++passive_interrupts;
            /* A miniport can wait for a DPC from its passive initialization.
             * Run queued DPCs only at a quiescent DBT boundary and restore the
             * interrupted guest state after each callback. */
            if (runner_dpc_drain_mode(passive_deadline, 1) != 0) {
                driver_context.storport_passive_initialize_active = 0U;
                storport_initialize_failure = 14U;
                return runner_storport_initialize_finish(-1);
            }
            (void)syscall1(SYS_YIELD, 0);
        }
        driver_context.storport_passive_initialize_active = 0U;
        if (module.state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
            driver_compat_windows_module_take_storport_passive_initialize_result(
                &module, &passive_initialized) != 0 ||
            !passive_initialized) {
            if (OS_STORNVME_VERBOSE_TRACE) {
                uint32_t count = driver_context.storport_query_trace_count;
                uint32_t start = count == DRIVER_COMPAT_WINDOWS_STORPORT_QUERY_TRACE_MAX
                    ? driver_context.storport_query_trace_next : 0U;
                for (uint32_t i = 0; i < count; ++i) {
                    const driver_compat_windows_storport_query_trace_t *trace =
                        &driver_context.storport_query_trace[(start + i) %
                            DRIVER_COMPAT_WINDOWS_STORPORT_QUERY_TRACE_MAX];
                    if (trace->function_code != 14U) continue;
                    (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport perf query", trace->argument1);
                    (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport perf status", trace->status);
                    (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport perf version and flags", trace->value);
                }
            }
            storport_initialize_failure = 10U;
            return runner_storport_initialize_finish(
                passive_initialized ? -1 : 0);
        }
    }

    if (runner_storport_timer_drain(runner_deadline_after_ticks(
            10U * KERNEL_CLOCK_TICK_HZ)) != 0) {
        storport_initialize_failure = 11U;
        return runner_storport_initialize_finish(-1);
    }

    int irq_result = runner_storport_irq_service();
    if (irq_result < 0) storport_initialize_failure = 6U;
    return runner_storport_initialize_finish(irq_result < 0 ? -1 : 1);
}

/* Run discovery and retain its bounded BAR lease/workspace for initialization. */
/* Inspect the last NVMe admin command and completion in the delegated
 * common buffer when discovery times out. The register and buffer ranges
 * remain restricted to this device's mapped apertures. */
static void runner_storport_nvme_discovery_snapshot(
    const kernel_device_info_t *device) {
    const driver_compat_windows_dma_allocation_t *dma =
        &driver_context.uncached_extension;
    if (!device || device->class_code != 0x010802U || !dma->active ||
        !dma->cpu_mapped || !dma->dma_mapped || !dma->region_installed)
        return;
    for (uint32_t i = 0U; i < guest.mmio_region_count; ++i) {
        const driver_compat_x64_mmio_region_t *region = &guest.mmio_regions[i];
        if (!region->host_base || region->size < 0x1008U) continue;
        volatile const uint32_t *regs =
            (volatile const uint32_t *)(const void *)region->host_base;
        static const uint32_t register_offsets[] = {
            0x00U, 0x04U, 0x08U, 0x14U, 0x1CU, 0x24U,
            0x28U, 0x2CU, 0x30U, 0x34U
        };
        for (uint32_t j = 0U; j < sizeof(register_offsets) / sizeof(register_offsets[0]); ++j) {
            uint32_t offset = register_offsets[j];
            (void)syscall2(SYS_DEBUG_U64,
                (uint64_t)"Storport NVMe register offset", offset);
            (void)syscall2(SYS_DEBUG_U64,
                (uint64_t)"Storport NVMe register value", regs[offset / 4U]);
        }
        uint32_t aqa = regs[0x24U / 4U];
        uint64_t queues[2] = {
            (uint64_t)regs[0x28U / 4U] | (uint64_t)regs[0x2CU / 4U] << 32U,
            (uint64_t)regs[0x30U / 4U] | (uint64_t)regs[0x34U / 4U] << 32U
        };
        uint32_t depth[2] = {(aqa & 0xFFFU) + 1U, ((aqa >> 16U) & 0xFFFU) + 1U};
        /* CAP.DSTRD is bits 35:32, in the second CAP dword. */
        uint64_t stride = 4ULL << (regs[1] & 0xFU);
        uint32_t tail[2] = {UINT32_MAX, UINT32_MAX};
        uint32_t count = guest.debug_mmio_write_trace_count;
        uint32_t start = count < DRIVER_COMPAT_X64_DEBUG_MMIO_WRITE_TRACE_MAX
            ? 0U : guest.debug_mmio_write_trace_next;
        for (uint32_t j = 0U; j < count; ++j) {
            const driver_compat_x64_mmio_write_trace_t *write =
                &guest.debug_mmio_write_trace[(start + j) %
                    DRIVER_COMPAT_X64_DEBUG_MMIO_WRITE_TRACE_MAX];
            if (write->address == region->guest_base + 0x1000U)
                tail[0] = (uint32_t)write->value;
            if (write->address == region->guest_base + 0x1000U + stride)
                tail[1] = (uint32_t)write->value;
        }
        for (uint32_t q = 0U; q < 2U; ++q) {
            uint64_t entry_size = q ? 16U : 64U;
            if (tail[q] == UINT32_MAX || tail[q] >= depth[q] ||
                queues[q] < dma->iova) continue;
            uint64_t offset = queues[q] - dma->iova;
            uint64_t slot = (tail[q] + depth[q] - 1U) % depth[q];
            if (offset > dma->requested_size ||
                slot * entry_size + entry_size > dma->requested_size - offset)
                continue;
            volatile const uint32_t *entry = (volatile const uint32_t *)(uintptr_t)
                (dma->host_base + offset + slot * entry_size);
            (void)syscall2(SYS_DEBUG_U64,
                (uint64_t)"Storport NVMe admin queue/slot", (uint64_t)q << 32U | slot);
            for (uint32_t word = 0U; word < (q ? 4U : 16U); ++word) {
                (void)syscall2(SYS_DEBUG_U64,
                    (uint64_t)"Storport NVMe admin dword index", word);
                (void)syscall2(SYS_DEBUG_U64,
                    (uint64_t)"Storport NVMe admin dword", entry[word]);
            }
        }
        break;
    }
}

/* Supply a bounded PCI resource requirements list to the opted-in filter.
 * The memory range comes from the kernel's cached BAR probe. The runner can
 * route one message interrupt; no guest-written resource grants are used. */
static int runner_storport_filter_resources(
    uint64_t extension, const kernel_device_info_t *device, uint32_t slot) {
    enum { FILTER_BYTES = 16U, REQUIREMENTS_BYTES = 104U,
           TOTAL_BYTES = FILTER_BYTES + REQUIREMENTS_BYTES };
    uint8_t buffer[TOTAL_BYTES] = {0}, result[TOTAL_BYTES];
    uint64_t address = 0U;
    uint32_t status = UINT32_MAX;
    int outcome = -1;
    if (!device || driver_context.bar_index >= 6U ||
        !runner_storport_pci_message_mode()) return -1;
    const kernel_device_bar_info_t *bar = &device->bars[driver_context.bar_index];
    if (!(bar->flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (bar->flags & KERNEL_DEVICE_BAR_IO) || !bar->size ||
        bar->size > UINT32_MAX || (bar->size & (bar->size - 1U)) ||
        bar->base > UINT64_MAX - (bar->size - 1U)) return -1;
    if (driver_compat_x64_guest_heap_alloc_quiescent(&guest, sizeof(buffer),
                                                     &address) != 0) return -1;
    runner_write_u32(buffer, 1U); /* STOR_FILTER_RESOURCE_REQUIREMENTS_V1 */
    runner_write_u32(buffer + 4U, FILTER_BYTES);
    runner_write_u64(buffer + 8U, address + FILTER_BYTES);
    uint8_t *list = buffer + FILTER_BYTES;
    runner_write_u32(list, REQUIREMENTS_BYTES);
    runner_write_u32(list + 4U, 5U); /* PCIBus */
    runner_write_u32(list + 8U, device->bus);
    runner_write_u32(list + 12U, slot);
    runner_write_u32(list + 28U, 1U); /* AlternativeLists */
    runner_write_u32(list + 32U, 0x00010001U); /* version and revision */
    runner_write_u32(list + 36U, 2U);
    uint8_t *memory = list + 40U, *interrupt = list + 72U;
    memory[1] = 3U; memory[2] = 1U; /* memory, device-exclusive */
    runner_write_u32(memory + 8U, (uint32_t)bar->size);
    runner_write_u32(memory + 12U, (uint32_t)bar->size);
    runner_write_u64(memory + 16U, bar->base);
    runner_write_u64(memory + 24U, bar->base + bar->size - 1U);
    interrupt[1] = 2U; interrupt[2] = 1U;
    interrupt[4] = 3U; /* latched, message-signaled */
    runner_write_u32(interrupt + 8U, 0xFFFFFFFEU);
    runner_write_u32(interrupt + 12U, 0xFFFFFFFEU);
    if (driver_compat_x64_guest_copy_to(&guest, address, buffer, sizeof(buffer)) == 0 &&
        runner_storport_control_internal(0U, 13U, address, sizeof(buffer),
                                         &status, extension) == 0 &&
        status == 0U &&
        driver_compat_x64_guest_copy_from(&guest, address, result, sizeof(result)) == 0) {
        uint32_t changed = 0U;
        for (uint32_t i = 0U; i < sizeof(buffer); ++i)
            if (buffer[i] != result[i]) ++changed;
        (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport filter changed bytes", changed);
        /* This platform cannot reassign BARs or additional vectors here. */
        if (!changed) outcome = 0;
    }
    if (guest.state != DRIVER_COMPAT_X64_HALTED ||
        driver_compat_x64_guest_heap_free_quiescent(&guest, address) != 0)
        return -1;
    return outcome;
}

static int runner_storport_find_adapter(void) {
    driver_compat_windows_storport_registration_t *registration =
        &driver_context.storport;
    uint64_t cpu_info = syscall1(SYS_CPU_INFO, 0U);
    if (cpu_info != UINT64_MAX)
        (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport online CPU count",
                       cpu_info >> 32U);
    (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport HwFindAdapter entry",
                   registration->hw_find_adapter);
    (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport HwInitialize entry",
                   registration->hw_initialize);
    (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport HwAdapterControl entry",
                   registration->hw_adapter_control);
    kernel_device_info_t device_info = {0};
    uint8_t config[DRIVER_COMPAT_RUNNER_STORPORT_CONFIG_SIZE] = {0};
    uint8_t access_range[DRIVER_COMPAT_RUNNER_STORPORT_ACCESS_RANGE_SIZE *
                         DRIVER_COMPAT_RUNNER_STORPORT_ACCESS_RANGE_MAX] = {0};
    uint8_t config_after[DRIVER_COMPAT_RUNNER_STORPORT_CONFIG_SIZE];
    uint8_t access_range_after[sizeof(access_range)];
    uint8_t empty_argument = 0;
    uint32_t extension_bytes;
    uint32_t access_range_count, access_range_bytes, granted_range_index;
    uint32_t setup_prefix_bytes;
    uint64_t setup_bytes, setup_address = 0;
    uint64_t access_range_address, again_address, argument_address;
    uint64_t extension_address;
    uint32_t last_fault_count = driver_context.storport_fault.count;
    int fault_snapshot_taken = 0;
    uint32_t return_status = UINT32_MAX;
    uint32_t slot_number;
    uint64_t mmio_bytes;
    int discovery_bus_master_enabled = 0;
    int result = -1;
    storport_find_adapter_failure = 0U;
    storport_find_adapter_return_status = UINT32_MAX;
    storport_find_adapter_pci_id = 0U;
    storport_find_adapter_bar5 = 0U;
    storport_find_adapter_abar_cap = 0U;
    storport_find_adapter_abar_ghc = 0U;
    storport_find_adapter_abar_pi = 0U;
    storport_find_adapter_abar_version = 0U;
    storport_find_adapter_port0_ssts = 0U;
    storport_find_adapter_port0_ssts_valid = 0U;
    storport_find_adapter_mapping_count = 0U;
    storport_find_adapter_first_mapping_size = 0U;
    storport_find_adapter_first_mapping_guest = 0U;
    storport_find_adapter_ssts_read_failure = 0U;
    guest.debug_mmio_read_count = 0U;
    guest.debug_mmio_first_address = 0U;
    guest.debug_mmio_first_value = 0U;
    guest.debug_mmio_last_address = 0U;
    guest.debug_mmio_last_value = 0U;
    guest.debug_mmio_first_width = 0U;
    guest.debug_mmio_last_width = 0U;
    storport_find_adapter_access_range_diff_offset = UINT32_MAX;
    storport_find_adapter_access_range_diff_before = 0U;
    storport_find_adapter_access_range_diff_after = 0U;

    if (!registration->registered || registration->miniport_context ||
        !registration->number_of_access_ranges ||
        registration->number_of_access_ranges >
            DRIVER_COMPAT_RUNNER_STORPORT_ACCESS_RANGE_MAX ||
        driver_context.device_cap_handle >= CAP_HANDLE_LIMIT ||
        driver_context.mmio_cap_handle >= CAP_HANDLE_LIMIT ||
        !driver_context.mmio_pages || driver_context.bar_index >= 6U ||
        driver_context.mmio_pages > 4096U ||
        driver_pci_get_info(driver_context.device_cap_handle,
                            &device_info) != 0) {
        storport_find_adapter_failure = 1U;
        return -1;
    }
    if (driver_pci_config_read(driver_context.device_cap_handle, 0x00U,
                               32U, &storport_find_adapter_pci_id) != 0 ||
        driver_pci_config_read(driver_context.device_cap_handle, 0x24U,
                               32U, &storport_find_adapter_bar5) != 0) {
        storport_find_adapter_failure = 19U;
        return -1;
    }

    access_range_count = registration->number_of_access_ranges;
    access_range_bytes = access_range_count *
                         DRIVER_COMPAT_RUNNER_STORPORT_ACCESS_RANGE_SIZE;
    granted_range_index = access_range_count == 1U
        ? 0U : driver_context.bar_index;
    if (granted_range_index >= access_range_count) {
        storport_find_adapter_failure = 2U;
        return -1;
    }
    setup_prefix_bytes = DRIVER_COMPAT_RUNNER_STORPORT_CONFIG_SIZE +
                         access_range_bytes + 16U;
    extension_bytes = registration->device_extension_size
        ? registration->device_extension_size : 1U;
    mmio_bytes = (uint64_t)driver_context.mmio_pages *
                 DRIVER_COMPAT_WINDOWS_MMIO_PAGE_SIZE;
    if (!mmio_bytes || mmio_bytes > UINT32_MAX ||
        extension_bytes > UINT32_MAX - setup_prefix_bytes) {
        storport_find_adapter_failure = 3U;
        return -1;
    }
    setup_bytes = setup_prefix_bytes +
                  (uint64_t)extension_bytes;
    if (driver_compat_x64_guest_heap_alloc_quiescent(
            &guest, setup_bytes, &setup_address) != 0) {
        storport_find_adapter_failure = 4U;
        return -1;
    }

    access_range_address = setup_address + DRIVER_COMPAT_RUNNER_STORPORT_CONFIG_SIZE;
    again_address = access_range_address + access_range_bytes;
    argument_address = again_address + 8U;
    extension_address = setup_address + setup_prefix_bytes;
    slot_number = (uint32_t)device_info.device |
                  ((uint32_t)device_info.function << 5U);

    /* Windows 8+ x64 PORT_CONFIGURATION_INFORMATION for the assigned PCI
     * BAR. Keep the modern SrbType/AddressType fields and pointer-expanded
     * tail at their WDK offsets; the legacy 0x90-byte prefix is insufficient. */
    runner_write_u32(config, DRIVER_COMPAT_RUNNER_STORPORT_CONFIG_SIZE);
    runner_write_u32(config + 4U, device_info.bus);
    runner_write_u32(config + 8U, 5U); /* INTERFACE_TYPE.PCIBus */
    runner_write_u32(config + 0x18U,
                     DRIVER_COMPAT_RUNNER_STORPORT_SP_UNINITIALIZED);
    runner_write_u32(config + 0x1CU,
                     DRIVER_COMPAT_RUNNER_STORPORT_DEFAULT_PHYSICAL_BREAKS);
    runner_write_u32(config + 0x20U,
                     DRIVER_COMPAT_RUNNER_STORPORT_SP_UNINITIALIZED);
    runner_write_u32(config + 0x24U,
                     DRIVER_COMPAT_RUNNER_STORPORT_SP_UNINITIALIZED);
    runner_write_u32(config + 0x34U, access_range_count);
    runner_write_u64(config + 0x38U, access_range_address);
    config[DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_INITIATOR_BUS_ID] =
        UINT8_MAX; /* InitiatorBusId[0] = SP_UNINITIALIZED_VALUE */
    config[DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_SCATTER_GATHER] = 1U;
    config[DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_MASTER] = 1U;
    config[DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_DMA32] = 1U;
    config[DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_MAP_BUFFERS] =
        registration->map_buffers;
    config[DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_NEED_PHYSICAL] =
        registration->need_physical_addresses;
    config[DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_TAGGED_QUEUING] =
        registration->tagged_queuing;
    config[DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_AUTO_REQUEST_SENSE] =
        registration->auto_request_sense;
    config[DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_MULTIPLE_REQUESTS] =
        registration->multiple_request_per_lu;
    config[DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_RECEIVE_EVENT] =
        registration->receive_event;
    config[DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_MAX_TARGETS] = 128U;
    config[DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_SRB_TYPE] =
        (registration->srb_type_flags &
         DRIVER_COMPAT_WINDOWS_STORPORT_SRB_TYPE_STORAGE)
            ? DRIVER_COMPAT_WINDOWS_STORPORT_SRB_TYPE_VALUE_STORAGE
            : DRIVER_COMPAT_WINDOWS_STORPORT_SRB_TYPE_VALUE_SCSI;
    config[DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_ADDRESS_TYPE] =
        DRIVER_COMPAT_WINDOWS_STORPORT_ADDRESS_TYPE_VALUE_BTL8;
    runner_write_u32(
        config + DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_SLOT_NUMBER,
        slot_number);
    runner_write_u32(
        config + DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_DEVICE_EXTENSION_SIZE,
        registration->device_extension_size);
    runner_write_u32(
        config + DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_LU_EXTENSION_SIZE,
                     registration->specific_lu_extension_size);
    runner_write_u32(
        config + DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_SRB_EXTENSION_SIZE,
        registration->srb_extension_size);
    if (driver_context.dma_page_quota &&
        driver_context.dma_address_bits > 32U)
        config[DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_DMA64] =
            0x80U; /* System supports 64-bit DMA addresses. */

    /* PCI miniports may request one slot per BAR, including empty BARs. Only
     * the manifest-authorized BAR slice receives a resource; no other BAR
     * gains mapping rights from its position in this table. */
    uint8_t *granted_range = access_range + granted_range_index *
        DRIVER_COMPAT_RUNNER_STORPORT_ACCESS_RANGE_SIZE;
    runner_write_u64(granted_range, driver_context.physical_base);
    runner_write_u32(granted_range + 8U, (uint32_t)mmio_bytes);
    granted_range[12U] = 1U; /* ACCESS_RANGE.RangeInMemory */

    if (driver_compat_x64_guest_copy_to(
            &guest, setup_address, config, sizeof(config)) != 0 ||
        driver_compat_x64_guest_copy_to(
            &guest, access_range_address, access_range,
            access_range_bytes) != 0 ||
        driver_compat_x64_guest_copy_to(
            &guest, argument_address, &empty_argument,
            sizeof(empty_argument)) != 0) {
        storport_find_adapter_failure = 5U;
        goto cleanup;
    }

    if ((registration->feature_support & 0x100U) &&
        runner_storport_filter_resources(extension_address, &device_info,
                                        slot_number) != 0) {
        storport_find_adapter_failure = 23U;
        goto cleanup;
    }

    /* Start discovery with bus mastering disabled. The kernel permits it
     * only after this device has a live, authorized IOMMU mapping. */
    if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                          driver_context.device_cap_handle, 0U) != 0 ||
        driver_pci_config_read(driver_context.device_cap_handle, 0x04U, 16U,
                               &return_status) != 0 ||
        (return_status & 0x0004U) ||
        driver_pci_command_update(driver_context.device_cap_handle,
                                  DRIVER_COMPAT_RUNNER_PCI_COMMAND_MEMORY,
                                   0U) != 0) {
        storport_find_adapter_failure = 6U;
        goto cleanup;
    }

    if (driver_compat_x64_set_mmio_write_sync_hook(
            &guest, runner_storport_mmio_sync_hook, &driver_context) != 0 ||
        driver_compat_windows_module_storport_find_adapter(
            &module, extension_address, argument_address, setup_address,
            again_address,
            DRIVER_COMPAT_RUNNER_FUEL) != 0) {
        storport_find_adapter_failure = 7U;
        goto cleanup;
    }
    uint64_t discovery_deadline = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_STORPORT_DISCOVERY_MAX_TICKS);
    uint64_t next_discovery_sample = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_STORPORT_DISCOVERY_SAMPLE_TICKS);
    uint32_t discovery_steps = 0U;
    while (module.state ==
           DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_FIND_ADAPTER_RUNNING) {
        const driver_compat_windows_dma_allocation_t *dma =
            &driver_context.uncached_extension;
        if (!discovery_bus_master_enabled && dma->active && dma->dma_mapped &&
            dma->cpu_mapped && dma->region_installed &&
            driver_context.dma_active_pages &&
            driver_context.dma_active_pages <= driver_context.dma_page_quota) {
            if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                                  driver_context.device_cap_handle, 1U) != 0) {
                storport_find_adapter_failure = 22U;
                goto cleanup;
            }
            discovery_bus_master_enabled = 1;
        }
        uint64_t now = syscall0(SYS_CLOCK_TICKS);
        if (now >= next_discovery_sample) {
            driver_compat_windows_hostcall_diagnostic_t hostcall = {0};
            driver_compat_windows_shim_hostcall_diagnostics(&hostcall);
            (void)syscall2(SYS_DEBUG_U64,
                (uint64_t)"Storport discovery guest RIP", guest.rip);
            (void)syscall2(SYS_DEBUG_U64,
                (uint64_t)"Storport discovery fuel", guest.fuel_remaining);
            (void)syscall2(SYS_DEBUG_U64,
                (uint64_t)"Storport discovery MMIO reads",
                guest.debug_mmio_read_count);
            (void)syscall2(SYS_DEBUG_U64,
                (uint64_t)"Storport discovery last MMIO address",
                guest.debug_mmio_last_address);
            (void)syscall2(SYS_DEBUG_U64,
                (uint64_t)"Storport discovery last MMIO value",
                guest.debug_mmio_last_value);
            (void)syscall2(SYS_DEBUG_U64,
                (uint64_t)"Storport discovery last shim", hostcall.shim_id);
            next_discovery_sample = runner_deadline_after_ticks(
                DRIVER_COMPAT_RUNNER_STORPORT_DISCOVERY_SAMPLE_TICKS);
        }
        if (now >= discovery_deadline) {
            runner_storport_nvme_discovery_snapshot(&device_info);
            static const char *const register_names[] = {
                "Storport discovery RAX", "Storport discovery RCX",
                "Storport discovery RDX", "Storport discovery RSI",
                "Storport discovery RDI", "Storport discovery RSP",
                "Storport discovery R8", "Storport discovery R9"
            };
            static const uint8_t registers[] = {
                DRIVER_COMPAT_X64_RAX, DRIVER_COMPAT_X64_RCX,
                DRIVER_COMPAT_X64_RDX, DRIVER_COMPAT_X64_RSI,
                DRIVER_COMPAT_X64_RDI, DRIVER_COMPAT_X64_RSP,
                DRIVER_COMPAT_X64_R8, DRIVER_COMPAT_X64_R9
            };
            for (uint32_t i = 0U; i < sizeof(registers); ++i)
                (void)syscall2(SYS_DEBUG_U64, (uint64_t)register_names[i],
                               guest.gpr[registers[i]]);
            uint64_t stack[8];
            if (driver_compat_x64_guest_copy_from(&guest,
                    guest.gpr[DRIVER_COMPAT_X64_RSP], stack, sizeof(stack)) == 0)
                for (uint32_t i = 0U; i < 8U; ++i) {
                    (void)syscall2(SYS_DEBUG_U64,
                        (uint64_t)"Storport discovery stack index", i);
                    (void)syscall2(SYS_DEBUG_U64,
                        (uint64_t)"Storport discovery stack value", stack[i]);
                }
            uint32_t count = guest.debug_mmio_write_trace_count;
            uint32_t start = count < DRIVER_COMPAT_X64_DEBUG_MMIO_WRITE_TRACE_MAX
                ? 0U : guest.debug_mmio_write_trace_next;
            for (uint32_t i = 0U; i < count; ++i) {
                const driver_compat_x64_mmio_write_trace_t *trace =
                    &guest.debug_mmio_write_trace[(start + i) %
                        DRIVER_COMPAT_X64_DEBUG_MMIO_WRITE_TRACE_MAX];
                (void)syscall2(SYS_DEBUG_U64,
                    (uint64_t)"Storport discovery MMIO write address", trace->address);
                (void)syscall2(SYS_DEBUG_U64,
                    (uint64_t)"Storport discovery MMIO write value", trace->value);
            }
            storport_find_adapter_failure = 21U;
            goto cleanup;
        }
        driver_compat_windows_module_step_result_t step = runner_module_step();
        if (driver_context.storport_fault.count != last_fault_count) {
            const driver_compat_windows_storport_fault_record_t *fault =
                &driver_context.storport_fault;
            char description[DRIVER_COMPAT_WINDOWS_STORPORT_FAULT_TEXT_MAX + 1U];
            last_fault_count = fault->count;
            (void)syscall2(SYS_DEBUG_U64,
                (uint64_t)"Storport adapter fault code", fault->fault_code);
            uint32_t count = driver_context.storport_query_trace_count;
            uint32_t start = count == DRIVER_COMPAT_WINDOWS_STORPORT_QUERY_TRACE_MAX
                ? driver_context.storport_query_trace_next : 0U;
            for (uint32_t i = 0U; i < count; ++i) {
                const driver_compat_windows_storport_query_trace_t *query =
                    &driver_context.storport_query_trace[(start + i) %
                        DRIVER_COMPAT_WINDOWS_STORPORT_QUERY_TRACE_MAX];
                (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport query code", query->function_code);
                (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport query status", query->status);
                (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport query argument 1", query->argument1);
                (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport query argument 2", query->argument2);
            }
            for (uint32_t i = 0U; i < fault->description_length; ++i) {
                uint16_t ch = fault->description[i];
                description[i] = ch >= 32U && ch < 127U ? (char)ch : '?';
            }
            description[fault->description_length] = 0;
            if (description[0]) runner_log(description);
            for (uint32_t i = 0U; i < fault->additional_length; i += 8U) {
                uint64_t word = 0U;
                for (uint32_t j = 0U; j < 8U && i + j < fault->additional_length; ++j)
                    word |= (uint64_t)fault->additional[i + j] << (8U * j);
                (void)syscall2(SYS_DEBUG_U64,
                    (uint64_t)"Storport fault additional word", word);
            }
            for (uint32_t i = 0U; i < fault->critical_length; i += 8U) {
                uint64_t word = 0U;
                for (uint32_t j = 0U; j < 8U && i + j < fault->critical_length; ++j)
                    word |= (uint64_t)fault->critical[i + j] << (8U * j);
                (void)syscall2(SYS_DEBUG_U64,
                    (uint64_t)"Storport fault critical word", word);
            }
            if (!fault_snapshot_taken) {
                runner_storport_nvme_discovery_snapshot(&device_info);
                fault_snapshot_taken = 1;
            }
        }
        if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
            step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR) {
            runner_storport_nvme_discovery_snapshot(&device_info);
            /* MarkDeviceFailedEx can carry a guest UTF-16 description. Capture
             * the bounded diagnostic before the discovery workspace is freed. */
            if (guest.fault == DRIVER_COMPAT_X64_FAULT_HOSTCALL_REJECTED &&
                guest.gpr[DRIVER_COMPAT_X64_RCX] == 0x100DU) {
                uint64_t description = 0U;
                uint64_t stack = guest.gpr[DRIVER_COMPAT_X64_RSP];
                char text[96] = {0};
                if (stack <= UINT32_MAX - 0x38U &&
                    driver_compat_x64_guest_copy_from(
                        &guest, stack + 0x30U, &description,
                        sizeof(description)) == 0 && description) {
                    for (uint32_t i = 0U; i + 1U < sizeof(text); ++i) {
                        uint16_t ch;
                        if (description > UINT32_MAX - 2U * i ||
                            driver_compat_x64_guest_copy_from(
                                &guest, description + 2U * i, &ch,
                                sizeof(ch)) != 0 || !ch)
                            break;
                        text[i] = ch >= 32U && ch < 127U ? (char)ch : '?';
                    }
                    if (text[0]) runner_log(text);
                }
            }
            storport_find_adapter_failure = 8U;
            goto cleanup;
        }
        if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_FIND_ADAPTER_COMPLETE)
            break;
        if (step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED) {
            storport_find_adapter_failure = 9U;
            goto cleanup;
        }
        if ((++discovery_steps &
             (DRIVER_COMPAT_RUNNER_STORPORT_DISCOVERY_STEP_BATCH - 1U)) == 0U)
            (void)syscall1(SYS_YIELD, 0);
    }
    if (module.state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        driver_compat_windows_module_take_storport_find_adapter_result(
            &module, &return_status) != 0 ||
        driver_compat_x64_guest_copy_from(
            &guest, setup_address, config_after, sizeof(config_after)) != 0 ||
        driver_compat_x64_guest_copy_from(
            &guest, access_range_address, access_range_after,
            access_range_bytes) != 0 ||
        runner_read_u32(config_after) !=
            DRIVER_COMPAT_RUNNER_STORPORT_CONFIG_SIZE ||
        runner_read_u32(config_after + 4U) != device_info.bus ||
        runner_read_u32(config_after + 8U) != 5U ||
        runner_read_u32(config_after + 0x34U) != access_range_count ||
        runner_read_u64(config_after + 0x38U) != access_range_address ||
        runner_read_u32(
            config_after +
                DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_SLOT_NUMBER) !=
            slot_number) {
        storport_find_adapter_failure = 10U;
        goto cleanup;
    }
    /* ACCESS_RANGE is guest-owned in/out callback data. Storport miniports
     * may normalize its entries while completing PORT_CONFIGURATION_INFO.
     * Never use the returned guest ranges to derive authority: all MMIO calls
     * below remain checked against the original manifest-backed BAR grant. */
    storport_find_adapter_return_status = return_status;
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_MMIO_MAPPING_MAX; ++i) {
        const driver_compat_windows_mmio_mapping_t *mapping =
            &driver_context.mappings[i];
        if (!mapping->active) continue;
        if (storport_find_adapter_mapping_count++ == 0U) {
            storport_find_adapter_first_mapping_size =
                mapping->requested_size;
            storport_find_adapter_first_mapping_guest =
                mapping->guest_pointer;
        }
        /* BAR registers are MMIO and cannot be inspected with guest_copy_from.
         * Keep the actual MMIO access trace recorded by the DBT instead. */
        break;
    }
    uint32_t ssts;
    if (runner_storahci_port0_ssts_read(&ssts) == 0) {
        storport_find_adapter_port0_ssts = ssts;
        storport_find_adapter_port0_ssts_valid = 1U;
    }

    if (return_status == 1U) {
        /* Storport requires the miniport to return useful transfer limits. */
        if (!runner_read_u32(config_after + 0x18U) ||
            !runner_read_u32(config_after + 0x1CU)) {
            storport_find_adapter_failure = 12U;
            goto cleanup;
        }
        result = 1;
    } else if (return_status == 0U) {
        result = 0;
    } else {
        storport_find_adapter_failure = 18U;
    }

cleanup:
    /* Stop device DMA before tearing down discovery mappings on every path. */
    if (driver_context.device_cap_handle < CAP_HANDLE_LIMIT &&
        (int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                          driver_context.device_cap_handle, 0U) != 0) {
        storport_find_adapter_failure = 15U;
        result = -1;
    }
    discovery_bus_master_enabled = 0;
    if (result == 1) {
        if (guest.state == DRIVER_COMPAT_X64_HALTED &&
            !storport_workspace_address && setup_address &&
            driver_context.storport_adapter_extension == extension_address) {
            storport_workspace_address = setup_address;
            setup_address = 0U;
        } else {
            storport_find_adapter_failure = 13U;
            result = -1;
        }
    }
    if (guest.state == DRIVER_COMPAT_X64_HALTED) {
        if (result != 1 &&
            driver_compat_windows_shim_cleanup_mmio(&binding, &guest) != 0) {
            storport_find_adapter_failure = 14U;
            result = -1;
        }
        if (setup_address && driver_compat_x64_guest_heap_free_quiescent(
                &guest, setup_address) != 0) {
            storport_find_adapter_failure = 17U;
            result = -1;
        }
    }
    if (result != 1 && driver_context.device_cap_handle < CAP_HANDLE_LIMIT &&
        driver_context.mmio_cap_handle < CAP_HANDLE_LIMIT &&
        driver_pci_command_update(driver_context.device_cap_handle, 0U,
                                  DRIVER_COMPAT_RUNNER_PCI_COMMAND_MEMORY) != 0) {
        storport_find_adapter_failure = 16U;
        result = -1;
    }
    return result;
}

static int map_guest_storage(void) {
    uint32_t remaining_pages = OS_WINDOWS_DRIVER_GUEST_PAGE_COUNT;
    uint32_t mapped_pages = 0;
    for (uint32_t index = 0; remaining_pages; ++index) {
        uint32_t pages = remaining_pages;
        if (pages > DRIVER_COMPAT_RUNNER_MEMOBJ_CHUNK_PAGES)
            pages = DRIVER_COMPAT_RUNNER_MEMOBJ_CHUNK_PAGES;
        if (index >= OS_WINDOWS_DRIVER_GUEST_MEMOBJ_COUNT) return -1;

        uint64_t cap = syscall2(SYS_MEMOBJ_CREATE,
            OS_WINDOWS_DRIVER_MEMORY_BROKER_CAP, pages);
        if (cap >= CAP_HANDLE_LIMIT) return -1;
        uint64_t address = DRIVER_COMPAT_RUNNER_GUEST_BASE +
            (uint64_t)mapped_pages * DRIVER_COMPAT_RUNNER_PAGE_SIZE;
        if (syscall3(SYS_MEMOBJ_MAP, cap, address, MEMOBJ_MAP_WRITE) != 0)
            return -1;
        mapped_pages += pages;
        remaining_pages -= pages;
    }
    return mapped_pages == OS_WINDOWS_DRIVER_GUEST_PAGE_COUNT ? 0 : -1;
}

static void runner_reply(const ipc_msg_t *request, uint64_t reply_key,
                        int32_t dispatch_status, int32_t io_status,
                        uint64_t information) {
    ipc_msg_t reply = {0};
    reply.label = OS_WINDOWS_DRIVER_IO_LABEL;
    reply.data[0] = reply_key;
    reply.data[1] = ((uint64_t)(uint32_t)dispatch_status << 32U) |
                    (uint32_t)io_status;
    reply.data[2] = information;
    (void)syscall2(SYS_EP_REPLY, OS_WINDOWS_DRIVER_ENDPOINT_CAP,
                   (uint64_t)(uintptr_t)&reply);
    (void)request;
}

static void runner_reply_error(const ipc_msg_t *request, uint32_t operation,
                               uint32_t key, uint32_t status) {
    runner_reply(request,
                 os_windows_driver_io_request_key(operation, key),
                 (int32_t)status, (int32_t)status, 0);
}

static void runner_reply_device_query(const ipc_msg_t *request,
                                      uint32_t count, uint32_t device_type,
                                      uint32_t characteristics) {
    ipc_msg_t reply = {0};
    reply.label = OS_WINDOWS_DRIVER_IO_LABEL;
    reply.data[0] = request->data[0];
    reply.data[1] = count;
    reply.data[2] = ((uint64_t)characteristics << 32U) | device_type;
    (void)syscall2(SYS_EP_REPLY, OS_WINDOWS_DRIVER_ENDPOINT_CAP,
                   (uint64_t)(uintptr_t)&reply);
}

static int discard_request_capability(const ipc_msg_t *request, int mapped) {
    if (!request || request->cap_flags == 0) return 0;
    if (request->cap_handle < 0 ||
        (uint32_t)request->cap_handle >= CAP_HANDLE_LIMIT) return -1;
    if (mapped)
        (void)syscall3(SYS_MEMOBJ_UNMAP, (uint32_t)request->cap_handle,
                       DRIVER_COMPAT_RUNNER_REQUEST_BASE, 0);
    return (int)(int64_t)syscall2(
        SYS_CAP_REVOKE, (uint32_t)request->cap_handle,
        CAP_READ | CAP_WRITE | CAP_GRANT | CAP_DMA);
}

static int runner_device_info(uint32_t index, uint64_t *device_out,
                              uint32_t *count_out, uint32_t *type_out,
                              uint32_t *characteristics_out,
                              uint32_t *flags_out) {
    return driver_compat_windows_shim_device_info(
        &binding, &guest, module.entry_context.driver_object, index,
        device_out, count_out, type_out, characteristics_out, flags_out);
}

static int runner_attached_fdo_initialized(void) {
    for (uint32_t index = 0;
         index < DRIVER_COMPAT_X64_HEAP_ALLOCATION_MAX; ++index) {
        uint64_t device = 0;
        uint32_t count = 0, type = 0, characteristics = 0, flags = 0;
        int rc = runner_device_info(index, &device, &count, &type,
                                    &characteristics, &flags);
        (void)count;
        (void)type;
        (void)characteristics;
        if (rc < 0 || rc > 0) return 0;
        if (device == driver_context.attached_device_object)
            return (flags & DRIVER_COMPAT_WINDOWS_DO_DEVICE_INITIALIZING) == 0;
    }
    return 0;
}

static runner_session_t *runner_session_find(uint64_t owner_group,
                                              uint32_t token) {
    if (!owner_group || !token) return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_RUNNER_SESSION_MAX; ++i)
        if (sessions[i].active && sessions[i].owner_group == owner_group &&
            sessions[i].token == token) return &sessions[i];
    return 0;
}

static runner_session_t *runner_session_free_slot(void) {
    for (uint32_t i = 0; i < DRIVER_COMPAT_RUNNER_SESSION_MAX; ++i)
        if (!sessions[i].active) return &sessions[i];
    return 0;
}

static int runner_dispatch(uint64_t device_object, uint64_t file_object,
                           uint32_t major_function, uint32_t control_code,
                           uint32_t input_bytes, uint32_t output_bytes,
                           uint64_t system_buffer,
                           driver_compat_windows_request_result_t *result);

/* Windows sends CLEANUP when the last user handle to a FILE_OBJECT closes,
 * followed by CLOSE. The guest callbacks run serially before the object is
 * released from the compatibility heap. */
static int runner_close_session(runner_session_t *session,
                                driver_compat_windows_request_result_t *out) {
    if (!session || !session->active || !session->file_object || !out)
        return -1;

    if (!session->cleanup_completed) {
        if (module.entry_result.major_function[
                DRIVER_COMPAT_WINDOWS_MAJOR_CLEANUP]) {
            driver_compat_windows_request_result_t cleanup_result = {0};
            int rc = runner_dispatch(session->device_object,
                session->file_object, DRIVER_COMPAT_WINDOWS_MAJOR_CLEANUP,
                0, 0, 0, 0, &cleanup_result);
            if (rc != 0) return rc;
        }
        session->cleanup_completed = 1U;
    }

    if (!session->close_completed) {
        driver_compat_windows_request_result_t close_result = {0};
        if (module.entry_result.major_function[
                DRIVER_COMPAT_WINDOWS_MAJOR_CLOSE]) {
            int rc = runner_dispatch(session->device_object,
                session->file_object, DRIVER_COMPAT_WINDOWS_MAJOR_CLOSE,
                0, 0, 0, 0, &close_result);
            if (rc != 0) return rc;
        } else {
            close_result = (driver_compat_windows_request_result_t){
                .struct_size = sizeof(close_result),
                .major_function = DRIVER_COMPAT_WINDOWS_MAJOR_CLOSE,
                .dispatch_status = (int32_t)
                    DRIVER_COMPAT_RUNNER_STATUS_INVALID_DEVICE_REQUEST,
                .io_status = (int32_t)
                    DRIVER_COMPAT_RUNNER_STATUS_INVALID_DEVICE_REQUEST,
            };
        }
        session->close_dispatch_status = close_result.dispatch_status;
        session->close_io_status = close_result.io_status;
        session->close_information = close_result.information;
        session->close_completed = 1U;
    }

    driver_compat_windows_request_result_t result = {
        .struct_size = sizeof(result),
        .major_function = DRIVER_COMPAT_WINDOWS_MAJOR_CLOSE,
        .dispatch_status = session->close_dispatch_status,
        .io_status = session->close_io_status,
        .information = session->close_information,
    };
    if (driver_compat_x64_guest_heap_free_quiescent(
            &guest, session->file_object) != 0)
        return -1;
    *session = (runner_session_t){0};
    *out = result;
    return 0;
}

static int runner_close_sessions_for_group(uint64_t owner_group) {
    if (!owner_group) return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_RUNNER_SESSION_MAX; ++i) {
        runner_session_t *session = &sessions[i];
        if (!session->active || session->owner_group != owner_group) continue;
        driver_compat_windows_request_result_t result = {0};
        if (runner_close_session(session, &result) != 0) return -1;
    }
    return 0;
}

static uint32_t runner_session_allocate_token(void) {
    for (uint32_t attempt = 0;
         attempt <= DRIVER_COMPAT_RUNNER_SESSION_MAX; ++attempt) {
        uint32_t candidate = next_session_token++;
        if (!candidate) candidate = next_session_token++;
        int in_use = 0;
        for (uint32_t i = 0; i < DRIVER_COMPAT_RUNNER_SESSION_MAX; ++i)
            if (sessions[i].active && sessions[i].token == candidate)
                in_use = 1;
        if (!in_use && candidate) return candidate;
    }
    return 0;
}

/* Return 0 on a completed guest dispatch, 1 on a rejected host request, and
 * -1 if the compatibility guest faults and must be stopped. */
static int runner_dispatch(uint64_t device_object, uint64_t file_object,
                           uint32_t major_function, uint32_t control_code,
                           uint32_t input_bytes, uint32_t output_bytes,
                           uint64_t system_buffer,
                           driver_compat_windows_request_result_t *result) {
    uint64_t irp_address = 0;
    int allocation = driver_compat_x64_guest_heap_alloc_quiescent(
        &guest, DRIVER_COMPAT_RUNNER_IRP_STACK_BYTES, &irp_address);
    if (allocation != 0) return 1;
    if (driver_compat_windows_shim_prepare_dispatch_irp(
            &guest, device_object, file_object, major_function, control_code,
            input_bytes, output_bytes, system_buffer, irp_address) != 0 ||
        driver_compat_windows_module_dispatch(
            &module, major_function, device_object, irp_address,
            DRIVER_COMPAT_RUNNER_REQUEST_FUEL) != 0) {
        (void)driver_compat_x64_guest_heap_free_quiescent(&guest, irp_address);
        return 1;
    }

    while (module.state == DRIVER_COMPAT_WINDOWS_MODULE_REQUEST_RUNNING) {
        driver_compat_windows_module_step_result_t step =
            runner_module_step();
        if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
            step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR)
            return -1;
        if (step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_REQUEST_COMPLETE &&
            step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED)
            return -1;
        if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED)
            (void)syscall1(SYS_YIELD, 0);
    }
    if (module.state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        !runner_guest_irql_quiescent() ||
        driver_compat_windows_module_take_request_result(&module, result) != 0)
        return -1;
    if (driver_compat_x64_guest_heap_free_quiescent(&guest, irp_address) != 0)
        return -1;
    return 0;
}

static int runner_handle_query(const ipc_msg_t *request, uint32_t key) {
    uint64_t device_object = 0;
    uint32_t count = 0, type = 0, characteristics = 0, flags = 0;
    int rc = runner_device_info(key, &device_object, &count, &type,
                                &characteristics, &flags);
    (void)device_object;
    (void)flags;
    if (rc < 0) return -1;
    if (rc > 0) {
        runner_reply_device_query(request, count, 0, 0);
        return 0;
    }
    runner_reply_device_query(request, count, type, characteristics);
    return 0;
}

static int runner_handle_open(const ipc_msg_t *request, uint32_t device_index) {
    uint64_t device_object = 0, file_object = 0;
    uint32_t device_count = 0, device_type = 0, characteristics = 0, flags = 0;
    runner_session_t *slot = runner_session_free_slot();
    uint32_t token = runner_session_allocate_token();
    if (module.entry_result.add_device &&
        driver_context.pnp_started != 1U) {
        runner_reply_error(request, OS_WINDOWS_DRIVER_IO_OPEN, device_index,
            DRIVER_COMPAT_RUNNER_STATUS_DEVICE_NOT_READY);
        return 0;
    }
    if (!slot || !token) {
        runner_reply_error(request, OS_WINDOWS_DRIVER_IO_OPEN, device_index,
            DRIVER_COMPAT_RUNNER_STATUS_INSUFFICIENT_RESOURCES);
        return 0;
    }
    int device_rc = runner_device_info(device_index, &device_object,
        &device_count, &device_type, &characteristics, &flags);
    (void)device_count;
    (void)device_type;
    (void)characteristics;
    if (device_rc != 0 ||
        (flags & DRIVER_COMPAT_WINDOWS_DO_DEVICE_INITIALIZING)) {
        runner_reply_error(request, OS_WINDOWS_DRIVER_IO_OPEN, device_index,
            device_rc == 1 || device_rc < 0
                ? DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER
                : DRIVER_COMPAT_RUNNER_STATUS_DEVICE_NOT_READY);
        return 0;
    }
    if (driver_compat_x64_guest_heap_alloc_quiescent(
            &guest, DRIVER_COMPAT_RUNNER_FILE_OBJECT_BYTES,
            &file_object) != 0 ||
        driver_compat_windows_shim_prepare_file_object(
            &guest, device_object, file_object) != 0) {
        if (file_object)
            (void)driver_compat_x64_guest_heap_free_quiescent(
                &guest, file_object);
        runner_reply_error(request, OS_WINDOWS_DRIVER_IO_OPEN, device_index,
            DRIVER_COMPAT_RUNNER_STATUS_INSUFFICIENT_RESOURCES);
        return 0;
    }

    driver_compat_windows_request_result_t result = {0};
    int rc = runner_dispatch(device_object, file_object,
        DRIVER_COMPAT_WINDOWS_MAJOR_CREATE, 0, 0, 0, 0, &result);
    if (rc != 0) {
        if (rc > 0)
            (void)driver_compat_x64_guest_heap_free_quiescent(
                &guest, file_object);
        runner_reply_error(request, OS_WINDOWS_DRIVER_IO_OPEN, device_index,
            rc < 0 ? DRIVER_COMPAT_RUNNER_STATUS_NOT_SUPPORTED
                   : DRIVER_COMPAT_RUNNER_STATUS_INVALID_DEVICE_REQUEST);
        return rc < 0 ? -1 : 0;
    }
    if (result.dispatch_status < 0 || result.io_status < 0) {
        (void)driver_compat_x64_guest_heap_free_quiescent(&guest, file_object);
        runner_reply(request,
            os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_OPEN, 0),
            result.dispatch_status, result.io_status, result.information);
        return 0;
    }
    *slot = (runner_session_t){
        .owner_group = request->sender_group_id,
        .device_object = device_object,
        .file_object = file_object,
        .token = token,
        .active = 1U,
    };
    runner_reply(request,
        os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_OPEN, token),
        result.dispatch_status, result.io_status, result.information);
    return 0;
}

/* Open via a runner-local symbolic-link name. Request carries UTF-16LE name
 * bytes in one read/write MemoryObject; replies use OS_WINDOWS_DRIVER_IO_OPEN. */
static int runner_handle_open_named(const ipc_msg_t *request) {
    uint16_t name_buf[DRIVER_COMPAT_WINDOWS_NAMESPACE_NAME_UNITS_MAX];
    uint32_t name_bytes, name_units, status = 0, device_index = 0;
    uint64_t object_pages;
    int mapped = 0;

    if (!request) return -1;
    name_bytes = (uint32_t)request->data[2];
    if (request->data[0] >> 32U || request->data[1] != 0U ||
        name_bytes < 2U || name_bytes > 256U || (name_bytes & 1U) ||
        request->cap_flags != IPC_CAP_PRESENT ||
        request->cap_handle < 0 ||
        (uint32_t)request->cap_handle >= CAP_HANDLE_LIMIT ||
        request->cap_rights != (CAP_READ | CAP_WRITE)) {
        (void)discard_request_capability(request, 0);
        runner_reply_error(request, OS_WINDOWS_DRIVER_IO_OPEN, 0,
                           DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER);
        return 0;
    }
    object_pages = syscall1(SYS_MEMOBJ_GET_PAGES, (uint64_t)request->cap_handle);
    if (!object_pages || object_pages == UINT64_MAX ||
        (uint64_t)name_bytes > object_pages * 4096U) {
        (void)discard_request_capability(request, 0);
        runner_reply_error(request, OS_WINDOWS_DRIVER_IO_OPEN, 0,
                           DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER);
        return 0;
    }
    if (syscall3(SYS_MEMOBJ_MAP, (uint64_t)request->cap_handle,
                 DRIVER_COMPAT_RUNNER_REQUEST_BASE, MEMOBJ_MAP_WRITE) != 0U) {
        (void)discard_request_capability(request, 0);
        runner_reply_error(request, OS_WINDOWS_DRIVER_IO_OPEN, 0,
                           DRIVER_COMPAT_RUNNER_STATUS_INSUFFICIENT_RESOURCES);
        return 0;
    }
    mapped = 1;
    volatile uint8_t *dst = (volatile uint8_t *)name_buf;
    const volatile uint8_t *src =
        (const volatile uint8_t *)(uintptr_t)DRIVER_COMPAT_RUNNER_REQUEST_BASE;
    for (uint32_t i = 0; i < name_bytes; ++i) dst[i] = src[i];
    if (discard_request_capability(request, mapped) != 0) return -1;

    name_units = name_bytes / 2U;
    if (driver_compat_windows_shim_resolve_named_device(
            &binding, &guest, module.entry_context.driver_object,
            name_buf, name_units, &status, &device_index) != 0) {
        runner_reply_error(request, OS_WINDOWS_DRIVER_IO_OPEN, 0,
                           DRIVER_COMPAT_RUNNER_STATUS_NOT_SUPPORTED);
        return 0;
    }
    if (status != DRIVER_COMPAT_RUNNER_STATUS_SUCCESS) {
        runner_reply_error(request, OS_WINDOWS_DRIVER_IO_OPEN, 0, status);
        return 0;
    }

    ipc_msg_t open_request = *request;
    open_request.data[0] = os_windows_driver_io_request_key(
        OS_WINDOWS_DRIVER_IO_OPEN, device_index);
    open_request.data[1] = 0U;
    open_request.data[2] = 0U;
    open_request.cap_handle = -1;
    open_request.cap_rights = 0;
    open_request.cap_flags = 0;
    return runner_handle_open(&open_request, device_index);
}

static int runner_handle_close(const ipc_msg_t *request, uint32_t token) {
    runner_session_t *session =
        runner_session_find(request->sender_group_id, token);
    if (!session) {
        runner_reply_error(request, OS_WINDOWS_DRIVER_IO_CLOSE, token,
            DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER);
        return 0;
    }
    driver_compat_windows_request_result_t result = {0};
    int rc = runner_close_session(session, &result);
    if (rc != 0) {
        runner_reply_error(request, OS_WINDOWS_DRIVER_IO_CLOSE, token,
            rc < 0 ? DRIVER_COMPAT_RUNNER_STATUS_NOT_SUPPORTED
                   : DRIVER_COMPAT_RUNNER_STATUS_INVALID_DEVICE_REQUEST);
        return rc < 0 ? -1 : 0;
    }
    runner_reply(request,
        os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_CLOSE, token),
        result.dispatch_status, result.io_status, result.information);
    return 0;
}

static int runner_close_sessions_for_stop(void) {
    for (uint32_t i = 0; i < DRIVER_COMPAT_RUNNER_SESSION_MAX; ++i) {
        runner_session_t *session = &sessions[i];
        if (!session->active) continue;
        driver_compat_windows_request_result_t result = {0};
        if (runner_close_session(session, &result) != 0) return -1;
    }
    return 0;
}

static int runner_remove_pnp_device(void) {
    if (!module.entry_result.add_device) return 0;
    if (driver_context.pnp_started != 1U) return -1;

    uint64_t irp = 0;
    int32_t status = -1;
    if (driver_compat_x64_guest_heap_alloc_quiescent(
            &guest, DRIVER_COMPAT_RUNNER_PNP_START_BYTES, &irp) != 0 ||
        driver_compat_windows_module_remove_device(
            &module, irp, DRIVER_COMPAT_RUNNER_REQUEST_FUEL) != 0)
        return -1;

    while (module.state ==
           DRIVER_COMPAT_WINDOWS_MODULE_REMOVE_DEVICE_RUNNING) {
        driver_compat_windows_module_step_result_t step =
            runner_module_step();
        if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
            step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR)
            return -1;
        if (step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_REMOVE_DEVICE_COMPLETE &&
            step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED)
            return -1;
        if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED)
            (void)syscall1(SYS_YIELD, 0);
    }

    int result = module.state == DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE &&
        driver_compat_windows_module_take_remove_device_result(
            &module, &status) == 0 &&
        status == (int32_t)DRIVER_COMPAT_RUNNER_STATUS_SUCCESS &&
        driver_context.pnp_started == 4U && runner_guest_irql_quiescent()
        ? 0 : -1;
    if (driver_compat_x64_guest_heap_free_quiescent(&guest, irp) != 0)
        return -1;
    return result;
}

static __attribute__((noreturn)) void runner_orderly_stop(void) {
    runner_log("windows-driver-compat: manager requested orderly stop");
    if (block_endpoint_registered && block_endpoint_cap_handle >= 0) {
        if ((int64_t)syscall2(SYS_CAP_REVOKE,
                              (uint32_t)block_endpoint_cap_handle,
                              CAP_READ | CAP_WRITE | CAP_GRANT) != 0) {
            runner_log("windows-driver-compat: block endpoint close failed");
            (void)runner_abort_module();
            runner_exit(40);
        }
        block_endpoint_cap_handle = -1;
        block_endpoint_registered = 0U;
    }
    if (runner_close_sessions_for_stop() != 0 || runner_dpc_drain() != 0 ||
        runner_work_item_drain() != 0 ||
        runner_remove_pnp_device() != 0 || runner_dpc_drain() != 0) {
        runner_log("windows-driver-compat: orderly stop failed; aborting guest");
        (void)runner_abort_module();
        runner_exit(40);
    }
    driver_context.work_item_quiescing = 1U;
    if (driver_compat_windows_shim_work_item_has_pending(
            &driver_context) != 0) {
        runner_log("windows-driver-compat: work items pending before remove");
        (void)runner_abort_module();
        runner_exit(40);
    }
    if (module.storport_initialize_status == 1U &&
        (runner_storport_irq_release() != 0 ||
         runner_dpc_drain() != 0 ||
         (int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                           driver_context.device_cap_handle, 0U) != 0 ||
         driver_compat_windows_module_storport_mark_quiesced(&module) != 0)) {
        runner_log("windows-driver-compat: Storport IRQ/DMA quiesce failed");
        (void)runner_abort_module();
        runner_exit(40);
    }
    int had_unload_callback = module.entry_result.unload != 0U;
    if (had_unload_callback)
        runner_log("windows-driver-compat: DriverUnload starting");
    if (driver_compat_windows_module_stop(
            &module, DRIVER_COMPAT_RUNNER_FUEL) != 0) {
        runner_log("windows-driver-compat: orderly stop failed; aborting guest");
        (void)runner_abort_module();
        runner_exit(40);
    }
    while (module.state == DRIVER_COMPAT_WINDOWS_MODULE_UNLOAD_RUNNING) {
        driver_compat_windows_module_step_result_t step =
            runner_module_step();
        if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
            step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR) {
            (void)runner_abort_module();
            runner_exit(41);
        }
        if (step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_STOPPED &&
            step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED) {
            (void)runner_abort_module();
            runner_exit(42);
        }
        if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED)
            (void)syscall1(SYS_YIELD, 0);
    }
    if (had_unload_callback &&
        module.state == DRIVER_COMPAT_WINDOWS_MODULE_STOPPED)
        runner_log("windows-driver-compat: DriverUnload completed");
    if (driver_context.work_item_count != 0U ||
        driver_compat_windows_shim_work_item_has_pending(
            &driver_context) != 0) {
        runner_log("windows-driver-compat: work items leaked after DriverUnload");
        (void)runner_abort_module();
        runner_exit(43);
    }
    if (driver_context.device_cap_handle < CAP_HANDLE_LIMIT &&
        driver_context.mmio_cap_handle < CAP_HANDLE_LIMIT &&
        driver_pci_command_update(driver_context.device_cap_handle, 0U,
                                  DRIVER_COMPAT_RUNNER_PCI_COMMAND_MEMORY) != 0) {
        (void)runner_abort_module();
        runner_exit(43);
    }
    int mmio_cleanup_result = storport_workspace_address
        ? runner_storport_workspace_release()
        : driver_compat_windows_shim_cleanup_mmio(&binding, &guest);
    int namespace_links_remaining = 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_NAMESPACE_LINK_MAX; ++i)
        if (driver_context.namespace_links[i].active)
            namespace_links_remaining = 1U;
    if (namespace_links_remaining)
        runner_log("windows-driver-compat: namespace links leaked at unload");
    if (module.state != DRIVER_COMPAT_WINDOWS_MODULE_STOPPED ||
        driver_compat_windows_shim_dpc_has_pending(&driver_context) != 0 ||
        mmio_cleanup_result != 0 ||
        runner_destroy_native_cache() != 0 ||
        driver_compat_windows_module_destroy(&module) != 0) {
        (void)runner_abort_module();
        runner_exit(43);
    }
    runner_log("windows-driver-compat: orderly stop completed");
    runner_exit(0);
}

static int runner_handle_device_control(const ipc_msg_t *request,
                                       uint32_t token, uint32_t control_code,
                                       uint32_t input_bytes,
                                       uint32_t output_bytes) {
    runner_session_t *session =
        runner_session_find(request->sender_group_id, token);
    if (!session) {
        (void)discard_request_capability(request, 0);
        runner_reply_error(request, OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL,
            token, DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER);
        return 0;
    }
    uint32_t transfer_bytes = input_bytes > output_bytes
        ? input_bytes : output_bytes;
    if (input_bytes > OS_WINDOWS_DRIVER_IO_BUFFER_MAX ||
        output_bytes > OS_WINDOWS_DRIVER_IO_BUFFER_MAX ||
        (control_code & 0x03U) != 0U ||
        (transfer_bytes == 0U) != (request->cap_flags == 0U)) {
        (void)discard_request_capability(request, 0);
        runner_reply_error(request, OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL,
            token, DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER);
        return 0;
    }

    int buffer_cap = -1;
    int mapped = 0;
    uint32_t pages = 0;
    if (transfer_bytes) {
        if (request->cap_flags != IPC_CAP_PRESENT ||
            request->cap_handle < 0 ||
            (uint32_t)request->cap_handle >= CAP_HANDLE_LIMIT ||
            request->cap_rights != (CAP_READ | CAP_WRITE)) {
            (void)discard_request_capability(request, 0);
            runner_reply_error(request, OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL,
                token, DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER);
            return 0;
        }
        buffer_cap = request->cap_handle;
        uint64_t object_pages = syscall1(SYS_MEMOBJ_GET_PAGES,
                                         (uint64_t)buffer_cap);
        if (!object_pages || object_pages == UINT64_MAX ||
            object_pages > OS_WINDOWS_DRIVER_IO_BUFFER_MAX /
                               DRIVER_COMPAT_RUNNER_PAGE_SIZE ||
            transfer_bytes > object_pages * DRIVER_COMPAT_RUNNER_PAGE_SIZE) {
            (void)discard_request_capability(request, 0);
            runner_reply_error(request, OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL,
                token, DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER);
            return 0;
        }
        pages = (uint32_t)object_pages;
        if (syscall3(SYS_MEMOBJ_MAP, (uint64_t)buffer_cap,
                     DRIVER_COMPAT_RUNNER_REQUEST_BASE,
                     MEMOBJ_MAP_WRITE) != 0) {
            (void)discard_request_capability(request, 0);
            runner_reply_error(request, OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL,
                token, DRIVER_COMPAT_RUNNER_STATUS_INSUFFICIENT_RESOURCES);
            return 0;
        }
        mapped = 1;
    } else if (request->cap_flags != 0U || request->cap_handle != -1) {
        (void)discard_request_capability(request, 0);
        runner_reply_error(request, OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL,
            token, DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER);
        return 0;
    }
    (void)pages;

    uint64_t system_buffer = 0;
    if (transfer_bytes &&
        driver_compat_x64_guest_heap_alloc_quiescent(
            &guest, transfer_bytes, &system_buffer) != 0) {
        (void)discard_request_capability(request, mapped);
        runner_reply_error(request, OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL,
            token, DRIVER_COMPAT_RUNNER_STATUS_INSUFFICIENT_RESOURCES);
        return 0;
    }
    if (input_bytes &&
        driver_compat_x64_guest_copy_to(
            &guest, system_buffer,
            (const void *)(uintptr_t)DRIVER_COMPAT_RUNNER_REQUEST_BASE,
            input_bytes) != 0) {
        (void)driver_compat_x64_guest_heap_free_quiescent(
            &guest, system_buffer);
        (void)discard_request_capability(request, mapped);
        runner_reply_error(request, OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL,
            token, DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER);
        return 0;
    }

    driver_compat_windows_request_result_t result = {0};
    int rc = runner_dispatch(session->device_object, session->file_object,
        DRIVER_COMPAT_WINDOWS_MAJOR_DEVICE_CONTROL, control_code,
        input_bytes, output_bytes, system_buffer, &result);
    if (rc != 0) {
        if (system_buffer && rc > 0)
            (void)driver_compat_x64_guest_heap_free_quiescent(
                &guest, system_buffer);
        (void)discard_request_capability(request, mapped);
        runner_reply_error(request, OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL,
            token, rc < 0 ? DRIVER_COMPAT_RUNNER_STATUS_NOT_SUPPORTED
                          : DRIVER_COMPAT_RUNNER_STATUS_INVALID_DEVICE_REQUEST);
        return rc < 0 ? -1 : 0;
    }

    if (result.major_function !=
            DRIVER_COMPAT_WINDOWS_MAJOR_DEVICE_CONTROL ||
        result.information > output_bytes ||
        result.information > OS_WINDOWS_DRIVER_IO_BUFFER_MAX ||
        (result.information &&
         (!system_buffer || driver_compat_x64_guest_copy_from(
             &guest, system_buffer,
             (void *)(uintptr_t)DRIVER_COMPAT_RUNNER_REQUEST_BASE,
             (uint32_t)result.information) != 0))) {
        if (system_buffer)
            (void)driver_compat_x64_guest_heap_free_quiescent(
                &guest, system_buffer);
        (void)discard_request_capability(request, mapped);
        runner_reply_error(request, OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL,
            token, DRIVER_COMPAT_RUNNER_STATUS_NOT_SUPPORTED);
        return -1;
    }

    if (system_buffer && driver_compat_x64_guest_heap_free_quiescent(
                             &guest, system_buffer) != 0) return -1;
    if (discard_request_capability(request, mapped) != 0) return -1;
    runner_reply(request,
        os_windows_driver_io_request_key(
            OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL, token),
        result.dispatch_status, result.io_status, result.information);
    return 0;
}

static int runner_handle_io_request(const ipc_msg_t *request,
                                    uint32_t token, uint32_t operation,
                                    uint32_t control_or_class,
                                    uint32_t input_bytes,
                                    uint32_t output_bytes) {
    runner_session_t *session =
        runner_session_find(request->sender_group_id, token);
    if (!session) {
        (void)discard_request_capability(request, 0);
        runner_reply_error(request, operation, token,
            DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER);
        return 0;
    }

    uint32_t major_function;
    uint32_t transfer_bytes;
    uint32_t dispatch_control = 0U;
    if (operation == OS_WINDOWS_DRIVER_IO_READ) {
        if (input_bytes != 0U) {
            (void)discard_request_capability(request, 0);
            runner_reply_error(request, operation, token,
                DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER);
            return 0;
        }
        major_function = DRIVER_COMPAT_WINDOWS_MAJOR_READ;
        transfer_bytes = output_bytes;
    } else if (operation == OS_WINDOWS_DRIVER_IO_WRITE) {
        if (output_bytes != 0U) {
            (void)discard_request_capability(request, 0);
            runner_reply_error(request, operation, token,
                DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER);
            return 0;
        }
        major_function = DRIVER_COMPAT_WINDOWS_MAJOR_WRITE;
        transfer_bytes = input_bytes;
    } else if (operation == OS_WINDOWS_DRIVER_IO_QUERY_INFORMATION) {
        if (input_bytes != 0U || output_bytes == 0U) {
            (void)discard_request_capability(request, 0);
            runner_reply_error(request, operation, token,
                DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER);
            return 0;
        }
        major_function = DRIVER_COMPAT_WINDOWS_MAJOR_QUERY_INFORMATION;
        transfer_bytes = output_bytes;
        dispatch_control = control_or_class;
    } else {
        (void)discard_request_capability(request, 0);
        runner_reply_error(request, operation, token,
            DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER);
        return 0;
    }
    if (transfer_bytes > OS_WINDOWS_DRIVER_IO_BUFFER_MAX ||
        (transfer_bytes == 0U) != (request->cap_flags == 0U)) {
        (void)discard_request_capability(request, 0);
        runner_reply_error(request, operation, token,
            DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER);
        return 0;
    }

    int buffer_cap = -1;
    int mapped = 0;
    uint32_t pages = 0;
    if (transfer_bytes) {
        if (request->cap_flags != IPC_CAP_PRESENT ||
            request->cap_handle < 0 ||
            (uint32_t)request->cap_handle >= CAP_HANDLE_LIMIT ||
            request->cap_rights != (CAP_READ | CAP_WRITE)) {
            (void)discard_request_capability(request, 0);
            runner_reply_error(request, operation, token,
                DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER);
            return 0;
        }
        buffer_cap = request->cap_handle;
        uint64_t object_pages = syscall1(SYS_MEMOBJ_GET_PAGES,
                                         (uint64_t)buffer_cap);
        if (!object_pages || object_pages == UINT64_MAX ||
            object_pages > OS_WINDOWS_DRIVER_IO_BUFFER_MAX /
                               DRIVER_COMPAT_RUNNER_PAGE_SIZE ||
            transfer_bytes > object_pages * DRIVER_COMPAT_RUNNER_PAGE_SIZE) {
            (void)discard_request_capability(request, 0);
            runner_reply_error(request, operation, token,
                DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER);
            return 0;
        }
        pages = (uint32_t)object_pages;
        if (syscall3(SYS_MEMOBJ_MAP, (uint64_t)buffer_cap,
                     DRIVER_COMPAT_RUNNER_REQUEST_BASE,
                     MEMOBJ_MAP_WRITE) != 0) {
            (void)discard_request_capability(request, 0);
            runner_reply_error(request, operation, token,
                DRIVER_COMPAT_RUNNER_STATUS_INSUFFICIENT_RESOURCES);
            return 0;
        }
        mapped = 1;
    } else if (request->cap_flags != 0U || request->cap_handle != -1) {
        (void)discard_request_capability(request, 0);
        runner_reply_error(request, operation, token,
            DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER);
        return 0;
    }
    (void)pages;

    uint64_t system_buffer = 0;
    if (transfer_bytes &&
        driver_compat_x64_guest_heap_alloc_quiescent(
            &guest, transfer_bytes, &system_buffer) != 0) {
        (void)discard_request_capability(request, mapped);
        runner_reply_error(request, operation, token,
            DRIVER_COMPAT_RUNNER_STATUS_INSUFFICIENT_RESOURCES);
        return 0;
    }
    if (operation == OS_WINDOWS_DRIVER_IO_WRITE && input_bytes &&
        driver_compat_x64_guest_copy_to(
            &guest, system_buffer,
            (const void *)(uintptr_t)DRIVER_COMPAT_RUNNER_REQUEST_BASE,
            input_bytes) != 0) {
        (void)driver_compat_x64_guest_heap_free_quiescent(
            &guest, system_buffer);
        (void)discard_request_capability(request, mapped);
        runner_reply_error(request, operation, token,
            DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER);
        return 0;
    }

    driver_compat_windows_request_result_t result = {0};
    int rc = runner_dispatch(session->device_object, session->file_object,
        major_function, dispatch_control, input_bytes, output_bytes,
        system_buffer, &result);
    if (rc != 0) {
        if (system_buffer && rc > 0)
            (void)driver_compat_x64_guest_heap_free_quiescent(
                &guest, system_buffer);
        (void)discard_request_capability(request, mapped);
        runner_reply_error(request, operation, token,
            rc < 0 ? DRIVER_COMPAT_RUNNER_STATUS_NOT_SUPPORTED
                   : DRIVER_COMPAT_RUNNER_STATUS_INVALID_DEVICE_REQUEST);
        return rc < 0 ? -1 : 0;
    }

    if (result.major_function != major_function ||
        result.information > transfer_bytes ||
        result.information > OS_WINDOWS_DRIVER_IO_BUFFER_MAX ||
        ((operation == OS_WINDOWS_DRIVER_IO_READ ||
          operation == OS_WINDOWS_DRIVER_IO_QUERY_INFORMATION) &&
         result.information &&
         (!system_buffer || driver_compat_x64_guest_copy_from(
             &guest, system_buffer,
             (void *)(uintptr_t)DRIVER_COMPAT_RUNNER_REQUEST_BASE,
             (uint32_t)result.information) != 0))) {
        if (system_buffer)
            (void)driver_compat_x64_guest_heap_free_quiescent(
                &guest, system_buffer);
        (void)discard_request_capability(request, mapped);
        runner_reply_error(request, operation, token,
            DRIVER_COMPAT_RUNNER_STATUS_NOT_SUPPORTED);
        return -1;
    }

    if (system_buffer && driver_compat_x64_guest_heap_free_quiescent(
                             &guest, system_buffer) != 0) return -1;
    if (discard_request_capability(request, mapped) != 0) return -1;
    runner_reply(request,
        os_windows_driver_io_request_key(operation, token),
        result.dispatch_status, result.io_status, result.information);
    return 0;
}

static __attribute__((noreturn)) void runner_serve_requests(void) {
    runner_log("windows-driver-compat: endpoint request service active");
    for (;;) {
        int irq_result = runner_storport_irq_service();
        if (irq_result < 0) {
            (void)runner_abort_module();
            runner_exit(20);
        }
        if (runner_dpc_service_one_mode(0U, 0) < 0) {
            (void)runner_abort_module();
            runner_exit(22);
        }
        if (runner_work_item_service_one(0U) < 0) {
            runner_log("windows-driver-compat: work item drain failed");
            (void)runner_abort_module();
            runner_exit(44);
        }
        if (runner_block_service_one() < 0) {
            runner_log("windows-driver-compat: block request failed closed");
            runner_exit(21);
        }
        ipc_msg_t request = {0};
        request.cap_handle = -1;
        int64_t receive_result = (int64_t)syscall2(
            SYS_EP_TRY_RECV, OS_WINDOWS_DRIVER_ENDPOINT_CAP,
            (uint64_t)(uintptr_t)&request);
        if (receive_result == -2) {
            (void)syscall1(SYS_YIELD, 0);
            continue;
        }
        if (receive_result != 0)
            runner_exit(9);
        if (request.label == OS_DRIVER_CONTROL_LABEL &&
            request.sender_group_id == 0) {
            if (request.cap_handle != -1 || request.cap_rights != 0 ||
                request.cap_flags != 0 || request.reserved != 0)
                runner_exit(9);
            if (request.data[0] == OS_DRIVER_CONTROL_ORDERLY_STOP &&
                request.data[1] != 0 && request.data[2] == 0)
                runner_orderly_stop();
            if (request.data[0] == OS_DRIVER_CONTROL_USER_GROUP_EXIT &&
                request.data[1] != 0 && request.data[2] == 0) {
                if (runner_close_sessions_for_group(request.data[1]) != 0) {
                    (void)runner_abort_module();
                    runner_exit(23);
                }
                continue;
            }
            runner_exit(9);
        }
        if (request.label != OS_WINDOWS_DRIVER_IO_LABEL ||
            request.sender_group_id == 0 || request.reserved != 0) {
            (void)discard_request_capability(&request, 0);
            runner_reply_error(&request, 0, 0,
                DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER);
            continue;
        }

        uint32_t operation =
            os_windows_driver_io_request_operation(request.data[0]);
        uint32_t key = os_windows_driver_io_request_value(request.data[0]);
        if (operation == OS_WINDOWS_DRIVER_IO_QUERY_DEVICE &&
            request.data[1] == 0 && request.data[2] == 0 &&
            request.cap_flags == 0) {
            if (runner_handle_query(&request, key) != 0) runner_exit(10);
        } else if (operation == OS_WINDOWS_DRIVER_IO_OPEN &&
                   request.data[1] == 0 && request.data[2] == 0 &&
                   request.cap_flags == 0) {
            int rc = runner_handle_open(&request, key);
            if (rc < 0) {
                (void)runner_abort_module();
                runner_exit(11);
            }
        } else if (operation == OS_WINDOWS_DRIVER_IO_OPEN_NAMED) {
            int rc = runner_handle_open_named(&request);
            if (rc < 0) {
                (void)runner_abort_module();
                runner_exit(30);
            }
        } else if (operation == OS_WINDOWS_DRIVER_IO_CLOSE &&
                   request.data[1] == 0 && request.data[2] == 0 &&
                   request.cap_flags == 0) {
            int rc = runner_handle_close(&request, key);
            if (rc < 0) {
                (void)runner_abort_module();
                runner_exit(12);
            }
        } else if (operation == OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL) {
            int rc = runner_handle_device_control(
                &request, key, (uint32_t)request.data[1],
                os_windows_driver_io_input_bytes(request.data[2]),
                os_windows_driver_io_output_bytes(request.data[2]));
            if (rc < 0) {
                (void)runner_abort_module();
                runner_exit(13);
            }
        } else if (operation == OS_WINDOWS_DRIVER_IO_READ ||
                   operation == OS_WINDOWS_DRIVER_IO_WRITE ||
                   operation == OS_WINDOWS_DRIVER_IO_QUERY_INFORMATION) {
            int bad_control =
                operation == OS_WINDOWS_DRIVER_IO_QUERY_INFORMATION
                    ? (request.data[1] >> 32U) != 0U
                    : request.data[1] != 0U;
            if (bad_control) {
                (void)discard_request_capability(&request, 0);
                runner_reply_error(&request, operation, key,
                    DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER);
                continue;
            }
            int rc = runner_handle_io_request(
                &request, key, operation, (uint32_t)request.data[1],
                os_windows_driver_io_input_bytes(request.data[2]),
                os_windows_driver_io_output_bytes(request.data[2]));
            if (rc < 0) {
                (void)runner_abort_module();
                runner_exit(19);
            }
        } else {
            (void)discard_request_capability(&request, 0);
            runner_reply_error(&request, operation, key,
                DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER);
        }
    }
}

#if defined(__x86_64__)
__attribute__((noreturn, force_align_arg_pointer))
#else
__attribute__((noreturn))
#endif
void _start(void) {
    const void *driver_image = 0;
    uint64_t driver_image_size = 0U;

    if (runner_map_module_image(&driver_image, &driver_image_size) != 0) {
        runner_log("windows-driver-compat: module image capability rejected");
        runner_exit(2);
    }
    if (map_guest_storage() != 0) {
        runner_log("windows-driver-compat: guest memory quota/map failed");
        runner_exit(3);
    }
    if (runner_mmio_initialize() != 0) {
        runner_log("windows-driver-compat: invalid manifest MMIO BAR");
        runner_exit(4);
    }
    if (driver_compat_windows_shim_binding_init(
            &binding, OS_WINDOWS_DRIVER_SHIM_PROFILE_ID) != 0) {
        runner_log("windows-driver-compat: ABI profile rejected");
        runner_exit(5);
    }
    if (driver_compat_windows_shim_binding_set_driver_context(
            &binding, &driver_context) != 0) {
        runner_log("windows-driver-compat: driver resource context rejected");
        runner_exit(6);
    }
    if (driver_compat_windows_module_load(
            &module, &binding, &guest,
            (uint8_t *)(uintptr_t)DRIVER_COMPAT_RUNNER_GUEST_BASE,
            OS_WINDOWS_DRIVER_GUEST_STORAGE_CAPACITY,
            boundary_storage, sizeof(boundary_storage),
            driver_image, driver_image_size) != 0) {
        runner_log("windows-driver-compat: Native PE guest rejected");
        runner_exit(7);
    }
    uint64_t security_cookie = 0;
    int cookie_ready = 0;
    for (uint32_t attempt = 0; attempt < 4U; ++attempt) {
        if (syscall2(SYS_RANDOM_BYTES,
                     (uint64_t)(uintptr_t)&security_cookie,
                     sizeof(security_cookie)) != sizeof(security_cookie)) {
            runner_log("windows-driver-compat: security cookie RNG failed");
            runner_abort_module();
            runner_exit(25);
        }
        security_cookie &= 0x0000FFFFFFFFFFFFULL;
        if (security_cookie != 0U &&
            security_cookie != 0x00002B992DDFA232ULL) {
            cookie_ready = 1;
            break;
        }
    }
    int cookie_result = cookie_ready
        ? driver_compat_windows_pe_initialize_security_cookie(
              &guest, driver_image, driver_image_size, security_cookie)
        : -9;
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"windows driver cookie setup result",
                   (uint64_t)(int64_t)cookie_result);
    if (cookie_result < 0) {
        runner_log("windows-driver-compat: PE security cookie setup failed");
        runner_abort_module();
        runner_exit(26);
    }
    security_cookie = 0;
    if (runner_unmap_module_image() != 0) {
        runner_log("windows-driver-compat: module image unmap failed");
        (void)runner_abort_module();
        runner_exit(24);
    }
    if (driver_compat_windows_module_start(
            &module, service_name,
            OS_WINDOWS_DRIVER_SERVICE_NAME_CHARS,
            DRIVER_COMPAT_RUNNER_FUEL) != 0) {
        runner_log("windows-driver-compat: DriverEntry could not start");
        (void)runner_abort_module();
        runner_exit(8);
    }
    driver_context.driver_object = module.entry_context.driver_object;

    while (module.state == DRIVER_COMPAT_WINDOWS_MODULE_ENTRY_RUNNING) {
        driver_compat_windows_module_step_result_t result =
            runner_module_step();
        if (result == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
            result == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR) {
            driver_compat_windows_storport_diagnostic_t registration = {0};
            runner_log("windows-driver-compat: DriverEntry execution failed");
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows driver guest RIP", guest.rip);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows driver guest fault",
                           guest.fault);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows driver entry NTSTATUS",
                           (uint32_t)module.entry_status);
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows StorPortInitialize rejection",
                driver_context.storport_registration_error);
            driver_compat_windows_shim_storport_diagnostics(&registration);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"StorPortInitialize reject reason",
                           registration.registration_failure_reason);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"StorPortInitialize feature flags",
                           registration.registration_feature_support);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"StorPortInitialize SRB/address flags",
                           ((uint64_t)registration.registration_srb_type_flags << 32U) |
                           registration.registration_address_type_flags);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"StorPortInitialize ext sizes",
                           ((uint64_t)registration.registration_device_extension_size << 32U) |
                           registration.registration_srb_extension_size);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"StorPortInitialize access/map/booleans",
                           ((uint64_t)registration.registration_access_range_count << 32U) |
                           ((uint64_t)registration.registration_map_buffers_flags << 24U) |
                           registration.registration_boolean_flags);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows driver guest state",
                           guest.state);
            (void)runner_abort_module();
            runner_exit(9);
        }
        if (result == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ACTIVE) break;
        (void)syscall1(SYS_YIELD, 0);
    }
    if (module.state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        !runner_guest_irql_quiescent()) {
        runner_log("windows-driver-compat: DriverEntry left IRQL/spinlock state active");
        (void)runner_abort_module();
        runner_exit(10);
    }

    if (driver_context.storport.registered) {
        int find_adapter = runner_storport_find_adapter();
        if (find_adapter == 0)
            runner_log("windows-driver-compat: HwFindAdapter did not recognize the assigned controller");
        else if (find_adapter < 0) {
            driver_compat_windows_storport_diagnostic_t diagnostics = {0};
            driver_compat_windows_hostcall_diagnostic_t hostcall = {0};
            driver_compat_windows_shim_storport_diagnostics(&diagnostics);
            driver_compat_windows_shim_hostcall_diagnostics(&hostcall);
            runner_log("windows-driver-compat: HwFindAdapter setup or validation failed");
            uint64_t caller = 0U;
            if (driver_compat_x64_guest_copy_from(&guest,
                    guest.gpr[DRIVER_COMPAT_X64_RSP], &caller,
                    sizeof(caller)) == 0)
                (void)syscall2(SYS_DEBUG_U64,
                    (uint64_t)"windows HwFindAdapter hostcall return address",
                    caller);
            for (uint32_t i = 0U;
                 i < driver_context.storport_notification_trace_count &&
                 i < DRIVER_COMPAT_WINDOWS_STORPORT_NOTIFICATION_TRACE_MAX;
                 ++i) {
                const driver_compat_windows_storport_notification_trace_t *trace =
                    &driver_context.storport_notification_trace[i];
                (void)syscall2(SYS_DEBUG_U64,
                    (uint64_t)"windows HwFindAdapter notification index/type",
                    ((uint64_t)i << 32U) | trace->notification_type);
                (void)syscall2(SYS_DEBUG_U64,
                    (uint64_t)"windows HwFindAdapter notification result",
                    (uint32_t)trace->handler_result);
                (void)syscall2(SYS_DEBUG_U64,
                    (uint64_t)"windows HwFindAdapter notification argument",
                    trace->argument1);
            }
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter failure stage",
                           storport_find_adapter_failure);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter guest RIP",
                           guest.rip);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter guest fault",
                           guest.fault);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter last shim id",
                           hostcall.shim_id);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter last shim result",
                           (uint32_t)hostcall.handler_result);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter last shim detail",
                           hostcall.detail);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter extended detail",
                           hostcall.extended_function_detail);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter extended argument",
                           hostcall.extended_function_argument);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter last shim arg1",
                           hostcall.argument1);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter last shim arg2",
                           hostcall.argument2);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter last shim arg3",
                           hostcall.argument3);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter last shim arg4",
                           hostcall.argument4);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter last shim arg5",
                           hostcall.argument5);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim context valid",
                           hostcall.context_valid);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim context IRQL",
                           hostcall.current_irql);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim context IRQL depth",
                           hostcall.irql_depth);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim context spinlocks",
                           hostcall.spinlock_depth);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim context find active",
                           hostcall.storport_find_adapter_active);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim context registered",
                           hostcall.storport_registered);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim context adapter extension",
                           hostcall.find_adapter_device_extension);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim context config",
                           hostcall.find_adapter_config);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim context registry buffer",
                           hostcall.registry_buffer);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim context registry size",
                           hostcall.registry_buffer_size);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim context pool count",
                           hostcall.pool_allocation_count);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim context PnP",
                           hostcall.pnp_started);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim context Storport valid",
                           hostcall.storport_registration_valid);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim context DPC valid",
                           hostcall.dpc_table_valid);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim context DMA quota",
                           hostcall.dma_page_quota);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim context DMA active",
                           hostcall.dma_active_pages);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim context Storport adapter extension",
                           hostcall.storport_adapter_extension);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim context driver object",
                           hostcall.driver_object);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim context bus driver object",
                           hostcall.bus_driver_object);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim context PDO",
                           hostcall.physical_device_object);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim context FDO",
                           hostcall.attached_device_object);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim DMA active",
                           hostcall.uncached_active);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim DMA cpu mapped",
                           hostcall.uncached_cpu_mapped);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim DMA mapped",
                           hostcall.uncached_dma_mapped);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim DMA region",
                           hostcall.uncached_region_installed);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim DMA guest base",
                           hostcall.uncached_guest_base);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim DMA host base",
                           hostcall.uncached_host_base);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim DMA IOVA",
                           hostcall.uncached_iova);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim DMA requested size",
                           hostcall.uncached_requested_size);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim DMA pages",
                           hostcall.uncached_pages);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim DMA object cap",
                           hostcall.uncached_object_cap);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter shim DMA address bits",
                           hostcall.dma_address_bits);
            uint64_t instruction_word0 = 0U, instruction_word1 = 0U;
            if (guest.external_guest_memory &&
                guest.rip < guest.guest_memory_size) {
                for (uint32_t i = 0U; i < 16U; ++i) {
                    if (guest.rip + i >= guest.guest_memory_size) break;
                    uint64_t byte = guest.external_guest_memory[guest.rip + i];
                    if (i < 8U)
                        instruction_word0 |= byte << (i * 8U);
                    else
                        instruction_word1 |= byte << ((i - 8U) * 8U);
                }
            }
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter bytes 0",
                           instruction_word0);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter bytes 8",
                           instruction_word1);
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows HwFindAdapter SP_RETURN code",
                storport_find_adapter_return_status);
            if (storport_find_adapter_return_status == 2U)
                runner_log("windows-driver-compat: HwFindAdapter returned SP_RETURN_ERROR");
            else if (storport_find_adapter_return_status == 3U)
                runner_log("windows-driver-compat: HwFindAdapter returned SP_RETURN_BAD_CONFIG");
            else if (storport_find_adapter_return_status == 4U)
                runner_log("windows-driver-compat: HwFindAdapter returned SP_RETURN_NOT_FOUND");
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows HwFindAdapter last extended function code",
                hostcall.extended_function_code);
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows HwFindAdapter last extended function status",
                hostcall.extended_function_status);
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows HwFindAdapter access range diff offset",
                storport_find_adapter_access_range_diff_offset);
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows HwFindAdapter access range diff before",
                storport_find_adapter_access_range_diff_before);
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows HwFindAdapter access range diff after",
                storport_find_adapter_access_range_diff_after);
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows HwFindAdapter MMIO read count",
                guest.debug_mmio_read_count);
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows HwFindAdapter first MMIO address",
                guest.debug_mmio_first_address);
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows HwFindAdapter first MMIO value",
                guest.debug_mmio_first_value);
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows HwFindAdapter last MMIO address",
                guest.debug_mmio_last_address);
            (void)syscall2(
                SYS_DEBUG_U64,
                (uint64_t)"windows HwFindAdapter last MMIO value",
                guest.debug_mmio_last_value);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter PCI ID",
                           storport_find_adapter_pci_id);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter BAR5",
                           storport_find_adapter_bar5);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter CAP",
                           storport_find_adapter_abar_cap);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter GHC",
                           storport_find_adapter_abar_ghc);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter PI",
                           storport_find_adapter_abar_pi);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows HwFindAdapter VS",
                           storport_find_adapter_abar_version);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows StorPortGetBusData type",
                           diagnostics.bus_data_type);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows StorPortGetBusData bus",
                           diagnostics.bus_number);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows StorPortGetBusData slot",
                           diagnostics.slot_number);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows StorPortGetBusData returned",
                           diagnostics.returned_config_bytes);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows StorPortGetDeviceBase physical",
                           diagnostics.device_base_physical);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows StorPortGetDeviceBase size",
                           diagnostics.device_base_size);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows StorPortGetDeviceBase pointer",
                           diagnostics.device_base_guest_pointer);
        }
        if (find_adapter != 1) {
            (void)runner_abort_module();
            runner_exit(17);
        }

        int initialize_result = runner_storport_initialize();
        if (initialize_result != 1) {
            driver_compat_windows_hostcall_diagnostic_t hostcall = {0};
            driver_compat_windows_shim_hostcall_diagnostics(&hostcall);
            runner_log(storport_initialize_failure == 10U && initialize_result == 0
                ? "windows-driver-compat: HwPassiveInitialize returned FALSE"
                : initialize_result == 0
                ? "windows-driver-compat: HwInitialize returned FALSE"
                : "windows-driver-compat: HwInitialize or interrupt callback failed");
            if (storport_initialize_failure == 10U)
                runner_stornvme_failure_snapshot();
            const driver_compat_windows_storport_fault_record_t *fault =
                &driver_context.storport_fault;
            if (fault->count) {
                char description[DRIVER_COMPAT_WINDOWS_STORPORT_FAULT_TEXT_MAX + 1U] = {0};
                for (uint32_t i = 0; i < fault->description_length; ++i)
                    description[i] = fault->description[i] < 128U
                        ? (char)fault->description[i] : '?';
                runner_log(description);
                (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport fault code", fault->fault_code);
                (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport fault count", fault->count);
                for (uint32_t i = 0; i < fault->additional_length; ++i) {
                    (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport fault data index", i);
                    (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport fault data byte", fault->additional[i]);
                }
            }
            for (uint32_t i = 0; i < driver_context.storport_query_trace_count; ++i) {
                uint32_t index = (driver_context.storport_query_trace_next +
                    DRIVER_COMPAT_WINDOWS_STORPORT_QUERY_TRACE_MAX -
                    driver_context.storport_query_trace_count + i) %
                    DRIVER_COMPAT_WINDOWS_STORPORT_QUERY_TRACE_MAX;
                const driver_compat_windows_storport_query_trace_t *query =
                    &driver_context.storport_query_trace[index];
                (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport query code", query->function_code);
                (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport query status", query->status);
                (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport query argument", query->argument1);
                (void)syscall2(SYS_DEBUG_U64, (uint64_t)"Storport query argument 2", query->argument2);
            }
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport initialize failure stage",
                           storport_initialize_failure);
            if (storport_initialize_failure == 11U) {
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport timer failure reason",
                               storport_timer_diagnostic.failure_reason);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport timer callback count",
                               storport_timer_diagnostic.callback_count);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport timer index",
                               storport_timer_diagnostic.timer_index);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport timer callback",
                               storport_timer_diagnostic.timer_callback);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport timer scheduled deadline",
                               storport_timer_diagnostic.timer_scheduled_deadline);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport timer start ticks",
                               storport_timer_diagnostic.start_ticks);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport timer end ticks",
                               storport_timer_diagnostic.end_ticks);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport timer drain deadline",
                               storport_timer_diagnostic.drain_deadline_ticks);
        (void)syscall2(
            SYS_DEBUG_U64,
            (uint64_t)"windows Storport timer callback deadline",
            storport_timer_diagnostic.callback_deadline_ticks);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport timer module step",
                               (uint32_t)storport_timer_diagnostic.last_module_step);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport timer module state",
                               storport_timer_diagnostic.module_state);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport timer guest state",
                               storport_timer_diagnostic.guest_state);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport timer guest fault",
                               storport_timer_diagnostic.guest_fault);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport timer guest RIP",
                               storport_timer_diagnostic.guest_rip);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport timer guest fuel remaining",
                               storport_timer_diagnostic.guest_fuel_remaining);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport timer queued DPC count",
                               storport_timer_diagnostic.dpc_pending_count);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport timer IRQL quiescent",
                               storport_timer_diagnostic.guest_irql_quiescent);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport timer IRQ observed",
                               storport_timer_diagnostic.irq_observed);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport timer IRQ handle",
                               storport_timer_diagnostic.irq_cap_handle);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport timer IRQ endpoint",
                               storport_timer_diagnostic.irq_endpoint_cap_handle);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport timer IRQ tag",
                               storport_timer_diagnostic.irq_message_tag);
            }
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport initialize last step",
                           (uint32_t)storport_initialize_last_step);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport active timer index",
                           module.storport_timer_index);
            if (module.storport_timer_index <
                DRIVER_COMPAT_WINDOWS_STORPORT_TIMER_MAX) {
                const driver_compat_windows_storport_timer_t *timer =
                    &driver_context.storport_timers[
                        module.storport_timer_index];
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport active timer callback",
                               timer->callback);
                (void)syscall2(SYS_DEBUG_U64,
                               (uint64_t)"windows Storport active timer deadline",
                               timer->deadline_ticks);
            }
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport guest fuel remaining",
                           guest.fuel_remaining);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport runner tick now",
                           syscall0(SYS_CLOCK_TICKS));
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport initialize guest RIP",
                           guest.rip);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport initialize guest RAX",
                           guest.gpr[DRIVER_COMPAT_X64_RAX]);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport initialize guest fault",
                           guest.fault);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport initialize IRQL",
                           driver_context.current_irql);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport initialize IRQL depth",
                           driver_context.irql_depth);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport initialize spinlock depth",
                           driver_context.spinlock_depth);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport initialize last shim",
                           hostcall.shim_id);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport initialize last shim args1",
                           hostcall.argument1);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport initialize last shim args2",
                           hostcall.argument2);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport initialize last shim args3",
                           hostcall.argument3);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport initialize last shim args4",
                           hostcall.argument4);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport initialize last shim args5",
                           hostcall.argument5);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport initialize last shim result",
                           (uint32_t)hostcall.handler_result);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport initialize last shim detail",
                           hostcall.detail);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport initialize last extended code",
                           hostcall.extended_function_code);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport initialize last extended status",
                           hostcall.extended_function_status);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)"windows Storport initialize notification type",
                           hostcall.storport_notification_type);
            (void)syscall2(SYS_DEVICE_BUS_MASTER,
                           driver_context.device_cap_handle, 0U);
            (void)runner_storport_irq_release();
            if (driver_context.mmio_cap_handle < CAP_HANDLE_LIMIT)
                (void)driver_pci_command_update(
                    driver_context.device_cap_handle, 0U,
                    DRIVER_COMPAT_RUNNER_PCI_COMMAND_MEMORY);
            (void)runner_storport_workspace_release();
            (void)runner_abort_module();
            runner_exit(17);
        }
        runner_log("windows-driver-compat: HwInitialize completed; MSI callback active");
    }

    if (!driver_context.storport.registered &&
        module.entry_result.add_device) {
        uint64_t physical_device = 0;
        int32_t add_device_status = -1;
        if (driver_compat_windows_shim_prepare_physical_device(
                &binding, &guest, &physical_device) != 0 ||
            driver_compat_windows_module_add_device(
                &module, physical_device, DRIVER_COMPAT_RUNNER_FUEL) != 0) {
            runner_log("windows-driver-compat: AddDevice setup rejected");
            (void)runner_abort_module();
            runner_exit(11);
        }
        while (module.state ==
               DRIVER_COMPAT_WINDOWS_MODULE_ADD_DEVICE_RUNNING) {
            driver_compat_windows_module_step_result_t result =
                runner_module_step();
            if (result == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
                result == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR) {
                (void)runner_abort_module();
                runner_exit(12);
            }
            if (result ==
                DRIVER_COMPAT_WINDOWS_MODULE_STEP_ADD_DEVICE_COMPLETE)
                break;
            (void)syscall1(SYS_YIELD, 0);
        }
        if (module.state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
            driver_compat_windows_module_take_add_device_result(
                &module, &add_device_status) != 0 ||
            add_device_status != (int32_t)DRIVER_COMPAT_RUNNER_STATUS_SUCCESS ||
            driver_context.lower_device_object != physical_device ||
            !driver_context.attached_device_object ||
            !runner_guest_irql_quiescent()) {
            runner_log("windows-driver-compat: AddDevice did not attach a ready FDO");
            (void)runner_abort_module();
            runner_exit(13);
        }

        uint64_t start_irp = 0;
        int32_t start_status = -1;
        driver_context.pnp_started = 2U;
        if (driver_compat_x64_guest_heap_alloc_quiescent(
                &guest, DRIVER_COMPAT_RUNNER_PNP_START_BYTES,
                &start_irp) != 0 ||
            driver_compat_windows_shim_prepare_pnp_start_request(
                &binding, &guest, driver_context.attached_device_object,
                start_irp) != 0 ||
            driver_compat_windows_module_start_device(
                &module, start_irp, DRIVER_COMPAT_RUNNER_REQUEST_FUEL) != 0) {
            runner_log("windows-driver-compat: START_DEVICE setup rejected");
            (void)runner_abort_module();
            runner_exit(14);
        }
        while (module.state ==
               DRIVER_COMPAT_WINDOWS_MODULE_START_DEVICE_RUNNING) {
            driver_compat_windows_module_step_result_t result =
                runner_module_step();
            if (result == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
                result == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR) {
                (void)runner_abort_module();
                runner_exit(15);
            }
            if (result ==
                DRIVER_COMPAT_WINDOWS_MODULE_STEP_START_DEVICE_COMPLETE)
                break;
            (void)syscall1(SYS_YIELD, 0);
        }
        if (module.state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
            driver_compat_windows_module_take_start_device_result(
                &module, &start_status) != 0 ||
            start_status != (int32_t)DRIVER_COMPAT_RUNNER_STATUS_SUCCESS ||
            driver_context.pnp_started != 1U ||
            !runner_attached_fdo_initialized() ||
            !runner_guest_irql_quiescent() ||
            driver_compat_x64_guest_heap_free_quiescent(
                &guest, start_irp) != 0) {
            runner_log("windows-driver-compat: START_DEVICE failed");
            (void)runner_abort_module();
            runner_exit(16);
        }
    }

    if (runner_block_register() != 0) {
        driver_compat_windows_hostcall_diagnostic_t hostcall = {0};
        driver_compat_windows_shim_hostcall_diagnostics(&hostcall);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport final shim id",
                       hostcall.shim_id);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport final shim result",
                       (uint32_t)hostcall.handler_result);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport final notification type",
                       hostcall.storport_notification_type);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport final extended code",
                       hostcall.extended_function_code);
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)"windows Storport final extended status",
                       hostcall.extended_function_status);
        runner_log("windows-driver-compat: block device probe/registration failed");
        (void)runner_abort_module();
        runner_exit(18);
    }

    runner_log("windows-driver-compat: DriverEntry completed; guest isolated");
    runner_serve_requests();
}
