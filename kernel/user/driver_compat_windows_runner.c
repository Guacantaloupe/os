#include "driver_compat_windows_module.h"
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
#define DRIVER_COMPAT_RUNNER_DPC_MAX_TICKS (1U * KERNEL_CLOCK_TICK_HZ)
#define DRIVER_COMPAT_RUNNER_DPC_DRAIN_MAX_TICKS (10U * KERNEL_CLOCK_TICK_HZ)
#define DRIVER_COMPAT_RUNNER_STORPORT_ISR_MAX_TICKS \
    (1U * KERNEL_CLOCK_TICK_HZ)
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
#define DRIVER_COMPAT_RUNNER_BLOCK_MAX_BYTES (1U * 1024U * 1024U)
#define DRIVER_COMPAT_RUNNER_BLOCK_WAIT_TICKS (10U * KERNEL_CLOCK_TICK_HZ)
#define DRIVER_COMPAT_RUNNER_SRB_FLAGS_DATA_IN 0x40U
#define DRIVER_COMPAT_RUNNER_SRB_FLAGS_DATA_OUT 0x80U
#define DRIVER_COMPAT_RUNNER_SRB_STATUS_SUCCESS 0x01U
#define DRIVER_COMPAT_RUNNER_STATUS_SUCCESS 0x00000000U
#define DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER 0xC000000DU
#define DRIVER_COMPAT_RUNNER_STATUS_INSUFFICIENT_RESOURCES 0xC000009AU
#define DRIVER_COMPAT_RUNNER_STATUS_INVALID_DEVICE_REQUEST 0xC0000010U
#define DRIVER_COMPAT_RUNNER_STATUS_DEVICE_NOT_READY 0xC00000A3U
#define DRIVER_COMPAT_RUNNER_STATUS_NOT_SUPPORTED 0xC00000BBU
#define DRIVER_COMPAT_RUNNER_STORPORT_CONFIG_SIZE 0x90U
#define DRIVER_COMPAT_RUNNER_STORPORT_ACCESS_RANGE_SIZE 16U
#define DRIVER_COMPAT_RUNNER_STORPORT_SETUP_SIZE 0xB0U
#define DRIVER_COMPAT_RUNNER_STORPORT_CONFIG_TAG 0x4F735343U
#define DRIVER_COMPAT_RUNNER_PCI_COMMAND_MEMORY 0x0002U
#define DRIVER_COMPAT_RUNNER_STORPORT_SP_UNINITIALIZED UINT32_MAX
#define DRIVER_COMPAT_RUNNER_STORPORT_DEFAULT_PHYSICAL_BREAKS 0x11U
#define DRIVER_COMPAT_RUNNER_STORPORT_DEVICE_IRQL 5U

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
};
static uint8_t boundary_storage[DRIVER_COMPAT_X64_BOUNDARY_BYTES];
static const uint16_t service_name[] =
    OS_WINDOWS_DRIVER_SERVICE_NAME_UTF16;
static uint64_t storport_workspace_address;
static int32_t storport_irq_cap_handle = -1;
static int32_t storport_irq_endpoint_cap_handle = -1;
static int32_t block_endpoint_cap_handle = -1;
static uint8_t storport_irq_bound;
static uint8_t block_endpoint_registered;
static uint32_t block_sector_size;
static uint64_t block_sector_count;

static int runner_storport_workspace_release(void);
static int runner_storport_irq_service(void);
static int runner_dpc_service_one(uint64_t deadline_ticks);
static int runner_dpc_drain(void);
static int runner_guest_irql_quiescent(void);
static int discard_request_capability(const ipc_msg_t *request, int mapped);

#if OS_WINDOWS_DRIVER_NATIVE_DBT && defined(__x86_64__)
static driver_compat_code_cache_t native_cache =
    DRIVER_COMPAT_CODE_CACHE_INIT;
static uint8_t native_code_buffer[DRIVER_COMPAT_CODE_CACHE_MAX_BYTES];

static driver_compat_windows_module_step_result_t runner_module_step(void) {
    return driver_compat_windows_module_step_native(
        &module, &native_cache, native_code_buffer,
        sizeof(native_code_buffer), OS_WINDOWS_DRIVER_MEMORY_BROKER_CAP,
        DRIVER_COMPAT_RUNNER_NATIVE_STAGING,
        DRIVER_COMPAT_RUNNER_NATIVE_CODE);
}
#else
static driver_compat_windows_module_step_result_t runner_module_step(void) {
    return driver_compat_windows_module_step(&module);
}
#endif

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

static int runner_dpc_service_one(uint64_t deadline_ticks) {
    driver_compat_windows_dpc_entry_t dpc = {0};
    uint64_t callback_deadline = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_DPC_MAX_TICKS);
    int take_result = driver_compat_windows_shim_dpc_take_next(
        &driver_context, &dpc);
    if (take_result <= 0) return take_result;
    if (!deadline_ticks || callback_deadline < deadline_ticks)
        deadline_ticks = callback_deadline;
    if (syscall0(SYS_CLOCK_TICKS) >= deadline_ticks ||
        driver_compat_windows_module_invoke_dpc(
            &module, &dpc, DRIVER_COMPAT_RUNNER_DPC_FUEL) != 0)
        return -1;
    while (module.state == DRIVER_COMPAT_WINDOWS_MODULE_DPC_RUNNING) {
        if (deadline_ticks && syscall0(SYS_CLOCK_TICKS) >= deadline_ticks)
            return -1;
        driver_compat_windows_module_step_result_t step = runner_module_step();
        if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
            step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR)
            return -1;
        if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_DPC_COMPLETE) break;
        if (step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED) return -1;
        (void)syscall1(SYS_YIELD, 0U);
    }
    if (module.state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        guest.state != DRIVER_COMPAT_X64_HALTED ||
        runner_guest_irql_quiescent() == 0 ||
        driver_compat_windows_shim_dpc_complete(
            &driver_context, dpc.guest_address) != 0)
        return -1;
    return 1;
}

static int runner_dpc_drain(void) {
    uint64_t deadline_ticks = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_DPC_DRAIN_MAX_TICKS);
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_DPC_MAX * 2U; ++i) {
        int result = runner_dpc_service_one(deadline_ticks);
        if (result < 0) return -1;
        if (result == 0) return 0;
    }
    return driver_compat_windows_shim_dpc_has_pending(&driver_context) == 0
        ? 0 : -1;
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

static int runner_storport_irq_bind(void) {
    int64_t handle;
    if (storport_irq_bound || storport_irq_cap_handle >= 0 ||
        storport_irq_endpoint_cap_handle >= 0 ||
        driver_context.device_cap_handle >= CAP_HANDLE_LIMIT ||
        !driver_context.storport.hw_interrupt)
        return -1;

    handle = (int64_t)syscall0(SYS_EP_CREATE);
    if (handle < 0 || handle >= (int64_t)CAP_HANDLE_LIMIT) return -1;
    storport_irq_endpoint_cap_handle = (int32_t)handle;

    handle = (int64_t)syscall1(
        SYS_IRQ_MSI, driver_context.device_cap_handle);
    if (handle < 0 || handle >= (int64_t)CAP_HANDLE_LIMIT) goto fail;
    storport_irq_cap_handle = (int32_t)handle;

    if ((int64_t)syscall2(
            SYS_IRQ_BIND, (uint32_t)storport_irq_cap_handle,
            (uint32_t)storport_irq_endpoint_cap_handle) != 0)
        goto fail;
    storport_irq_bound = 1U;
    return 0;

fail:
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
static int runner_storport_irq_service_until(uint64_t deadline_ticks) {
    ipc_msg_t event = {0};
    uint8_t handled = 0U;
    int64_t receive_result;
    uint64_t callback_deadline = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_STORPORT_ISR_MAX_TICKS);
    if (!deadline_ticks || callback_deadline < deadline_ticks)
        deadline_ticks = callback_deadline;

    if (syscall0(SYS_CLOCK_TICKS) >= deadline_ticks)
        return -1;
    if (!storport_irq_bound || storport_irq_cap_handle < 0 ||
        storport_irq_endpoint_cap_handle < 0)
        return 0;
    event.cap_handle = -1;
    receive_result = (int64_t)syscall2(
        SYS_EP_TRY_RECV, (uint32_t)storport_irq_endpoint_cap_handle,
        (uint64_t)(uintptr_t)&event);
    if (receive_result == -2) return 0;
    if (receive_result != 0 || event.data[0] || event.data[1] ||
        event.data[2] != OS_ABI_IRQ_EVENT_TAG || event.cap_handle != -1 ||
        event.cap_rights || event.cap_flags || event.reserved ||
        event.sender_group_id ||
        module.state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        module.instance->state != DRIVER_COMPAT_X64_HALTED ||
        module.storport_initialize_status != 1U ||
        driver_compat_windows_module_storport_interrupt(
            &module, DRIVER_COMPAT_RUNNER_STORPORT_DEVICE_IRQL,
            DRIVER_COMPAT_RUNNER_FUEL) != 0)
        return -1;

    while (module.state ==
           DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_INTERRUPT_RUNNING) {
        if (syscall0(SYS_CLOCK_TICKS) >= deadline_ticks)
            return -1;
        driver_compat_windows_module_step_result_t step = runner_module_step();
        if (syscall0(SYS_CLOCK_TICKS) >= deadline_ticks) return -1;
        if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
            step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR)
            return -1;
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
            &module, &handled) != 0 || handled > 1U ||
        (int64_t)syscall1(SYS_IRQ_ACK,
                          (uint32_t)storport_irq_cap_handle) != 0)
        return -1;
    if (runner_dpc_service_one(deadline_ticks) < 0) return -1;
    return 1;
}

static int runner_storport_irq_service(void) {
    return runner_storport_irq_service_until(0U);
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

/* Start one SRB and wait for its one-shot RequestComplete notification. A
 * negative return leaves DMA backing live so the caller can fail-stop before
 * any memory reachable by the device is released. */
static int runner_storport_run_srb(const uint8_t cdb[16], uint8_t cdb_length,
                                   uint32_t data_length,
                                   uint64_t data_guest_address,
                                   uint64_t data_iova, uint8_t srb_flags) {
    uint8_t srb[DRIVER_COMPAT_RUNNER_STORPORT_SRB_BYTES] = {0};
    uint64_t srb_address = 0U;
    uint64_t start_ticks;
    uint64_t deadline_ticks;
    uint8_t started = 0U;
    uint8_t safe_to_free = 0U;
    uint8_t idle_dma_active = 0U;
    driver_dma_buffer_t idle_dma = DRIVER_DMA_BUFFER_INITIALIZER;
    int result = -1;

    if (!cdb || cdb_length < 6U || cdb_length > 16U ||
        (!data_length && (data_guest_address || data_iova || srb_flags)) ||
        (data_length && (!data_guest_address || !data_iova || !srb_flags)) ||
        module.state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        guest.state != DRIVER_COMPAT_X64_HALTED ||
        driver_compat_x64_guest_heap_alloc_quiescent(
            &guest, sizeof(srb), &srb_address) != 0)
        return -1;

    srb[0] = (uint8_t)sizeof(srb);
    srb[1] = (uint8_t)(sizeof(srb) >> 8U);
    srb[2] = 0U; /* SRB_FUNCTION_EXECUTE_SCSI */
    srb[10] = cdb_length;
    srb[12] = srb_flags;
    runner_write_u32(srb + 0x10U, data_length);
    runner_write_u32(srb + 0x14U, 10U);
    runner_write_u64(srb + 0x18U, data_guest_address);
    for (uint32_t i = 0U; i < 16U; ++i)
        srb[DRIVER_COMPAT_RUNNER_STORPORT_SRB_CDB_OFFSET + i] = cdb[i];
    if (driver_compat_x64_guest_copy_to(
            &guest, srb_address, srb, sizeof(srb)) != 0)
        return -1;

    /* Adapter discovery leaves Bus Master disabled. The device capability
     * permits enabling it only while an IOMMU lease is live; keep it on only
     * for this SRB and stop it before the caller removes that lease. */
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
    start_ticks = syscall0(SYS_CLOCK_TICKS);
    deadline_ticks = start_ticks > UINT64_MAX -
        DRIVER_COMPAT_RUNNER_BLOCK_WAIT_TICKS
        ? UINT64_MAX
        : start_ticks + DRIVER_COMPAT_RUNNER_BLOCK_WAIT_TICKS;
    if (driver_compat_windows_module_storport_start_io(
            &module, srb_address, data_guest_address, data_iova,
            data_length, DRIVER_COMPAT_RUNNER_REQUEST_FUEL) != 0)
        return -1;

    while (module.state ==
           DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_START_IO_RUNNING) {
        if (syscall0(SYS_CLOCK_TICKS) >= deadline_ticks) return -2;
        driver_compat_windows_module_step_result_t step = runner_module_step();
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
    if (runner_dpc_service_one(deadline_ticks) < 0) return -1;
    if (!started) {
        if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                              driver_context.device_cap_handle, 0U) != 0)
            return -1;
        safe_to_free = 1U;
        result = 1;
        goto out;
    }

    for (;;) {
        uint64_t completed_srb = 0U;
        if (syscall0(SYS_CLOCK_TICKS) >= deadline_ticks) return -2;
        int irq_result = runner_storport_irq_service_until(deadline_ticks);
        if (irq_result < 0) return -1;
        if (runner_dpc_service_one(deadline_ticks) < 0) return -1;
        int completion =
            driver_compat_windows_module_take_storport_request_completion(
                &module, &completed_srb);
        if (completion < 0) return -1;
        if (completion == 0) {
            uint8_t status[2];
            uint8_t transfer_length_bytes[4];
            if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                                  driver_context.device_cap_handle, 0U) != 0 ||
                completed_srb != srb_address ||
                driver_compat_x64_guest_copy_from(
                    &guest, srb_address + 3U, status, sizeof(status)) != 0 ||
                driver_compat_x64_guest_copy_from(
                    &guest, srb_address + 0x10U, transfer_length_bytes,
                    sizeof(transfer_length_bytes)) != 0)
                return -1;
            safe_to_free = 1U;
            result = status[0] == DRIVER_COMPAT_RUNNER_SRB_STATUS_SUCCESS &&
                     status[1] == 0U &&
                     runner_read_u32(transfer_length_bytes) == data_length
                ? 0 : 1;
            goto out;
        }
        (void)syscall1(SYS_YIELD, 0U);
    }

out:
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

    if (!sector_size_out || !sector_count_out ||
        driver_context.dma_broker_cap_handle >= CAP_HANDLE_LIMIT ||
        driver_context.device_cap_handle >= CAP_HANDLE_LIMIT ||
        !driver_context.dma_page_quota ||
        driver_context.dma_active_pages >= driver_context.dma_page_quota ||
        driver_context.dma_address_bits < 32U ||
        driver_context.dma_address_bits > 48U)
        return -1;
    cap_value = syscall2(SYS_MEMOBJ_CREATE,
                         driver_context.dma_broker_cap_handle, 1U);
    if (cap_value >= CAP_HANDLE_LIMIT) return -1;
    cap = (int)cap_value;
    if ((int64_t)syscall3(SYS_MEMOBJ_MAP, cap_value,
                          DRIVER_COMPAT_RUNNER_BLOCK_HOST_BASE,
                          MEMOBJ_MAP_WRITE) != 0)
        goto cleanup;
    mapped = 1;
    iova = syscall6(SYS_DMA_MAP_AUTO, driver_context.device_cap_handle,
                    cap_value, 0U, 1U,
                    DMA_DEVICE_READ | DMA_DEVICE_WRITE,
                    driver_context.dma_address_bits);
    if (iova == UINT64_MAX) goto cleanup;
    dma_mapped = 1;
    if (driver_compat_x64_dma_region_install(
            &guest, DRIVER_COMPAT_RUNNER_BLOCK_GUEST_BASE,
            DRIVER_COMPAT_RUNNER_PAGE_SIZE,
            (volatile void *)(uintptr_t)
                DRIVER_COMPAT_RUNNER_BLOCK_HOST_BASE,
            DRIVER_COMPAT_X64_MEMORY_READ |
                DRIVER_COMPAT_X64_MEMORY_WRITE) != 0)
        goto cleanup;
    guest_region = 1;

    cdb[0] = 0x9EU; /* READ CAPACITY(16) */
    cdb[1] = 0x10U;
    runner_write_be32(cdb + 10U, 32U);
    int probe = runner_storport_run_srb(
        cdb, 16U, 32U, DRIVER_COMPAT_RUNNER_BLOCK_GUEST_BASE, iova,
        DRIVER_COMPAT_RUNNER_SRB_FLAGS_DATA_IN);
    if (probe < 0) return -1;
    if (probe == 0) {
        const uint8_t *capacity = (const uint8_t *)(uintptr_t)
            DRIVER_COMPAT_RUNNER_BLOCK_HOST_BASE;
        last_lba = runner_read_be64(capacity);
        sector_size = runner_read_be32(capacity + 8U);
    } else {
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
    *sector_size_out = sector_size;
    *sector_count_out = last_lba + 1U;
    result = 0;

cleanup:
    if (runner_block_release_buffer((uint32_t)cap,
            DRIVER_COMPAT_RUNNER_BLOCK_HOST_BASE, iova, 1U,
            (uint8_t)mapped, (uint8_t)dma_mapped,
            (uint8_t)guest_region) != 0)
        return -1;
    return result;
}

static int runner_block_register(void) {
    uint32_t sector_size = 0U;
    uint64_t sector_count = 0U;
    if (OS_WINDOWS_DRIVER_BLOCK_AUTHORITY_CAP == UINT32_MAX) return 0;
    if (OS_WINDOWS_DRIVER_BLOCK_AUTHORITY_CAP >= CAP_HANDLE_LIMIT ||
        module.storport_initialize_status != 1U ||
        (module.entry_result.add_device && driver_context.pnp_started != 1U) ||
        runner_block_probe_capacity(&sector_size, &sector_count) != 0)
        return -1;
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
    if (request.label != BLOCK_DRIVER_REQUEST_LABEL || request.reserved ||
        request.cap_rights != (request.cap_flags ?
            (CAP_READ | CAP_WRITE) : 0U)) {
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
    uint8_t dma_permissions = operation == BLOCK_DRIVER_READ
        ? DMA_DEVICE_WRITE : DMA_DEVICE_READ;
    iova = syscall6(SYS_DMA_MAP_AUTO,
                    driver_context.device_cap_handle, cap, 0U, pages,
                    dma_permissions, driver_context.dma_address_bits);
    if (iova == UINT64_MAX) goto cleanup_request;
    dma_mapped = 1U;
    if (driver_compat_x64_dma_region_install(
            &guest, DRIVER_COMPAT_RUNNER_BLOCK_GUEST_BASE,
            pages * DRIVER_COMPAT_RUNNER_PAGE_SIZE,
            (volatile void *)(uintptr_t)DRIVER_COMPAT_RUNNER_REQUEST_BASE,
            DRIVER_COMPAT_X64_MEMORY_READ |
                DRIVER_COMPAT_X64_MEMORY_WRITE) != 0)
        goto cleanup_request;
    guest_region = 1U;

    cdb[0] = operation == BLOCK_DRIVER_READ ? 0x88U : 0x8AU;
    runner_write_be64(cdb + 2U, first);
    runner_write_be32(cdb + 10U, (uint32_t)count64);
    data_flags = operation == BLOCK_DRIVER_READ
        ? DRIVER_COMPAT_RUNNER_SRB_FLAGS_DATA_IN
        : DRIVER_COMPAT_RUNNER_SRB_FLAGS_DATA_OUT;
    io_result = runner_storport_run_srb(
        cdb, 16U, (uint32_t)bytes, DRIVER_COMPAT_RUNNER_BLOCK_GUEST_BASE,
        iova, data_flags);
    if (io_result < 0) return -1;

cleanup_request:
    if (runner_block_release_buffer(cap,
            DRIVER_COMPAT_RUNNER_REQUEST_BASE, iova, pages,
            cpu_mapped, dma_mapped, guest_region) != 0)
        return -1;
    return runner_block_reply(io_result == 0);

reply_error:
    if (request.cap_flags && discard_request_capability(&request, 0) != 0)
        return -1;
    return runner_block_reply(0);
}

static int runner_storport_irq_discard(void) {
    ipc_msg_t event = {0};
    int64_t receive_result;
    if (!storport_irq_bound || storport_irq_cap_handle < 0 ||
        storport_irq_endpoint_cap_handle < 0)
        return 0;
    event.cap_handle = -1;
    receive_result = (int64_t)syscall2(
        SYS_EP_TRY_RECV, (uint32_t)storport_irq_endpoint_cap_handle,
        (uint64_t)(uintptr_t)&event);
    if (receive_result == -2) return 0;
    if (receive_result != 0 || event.data[0] || event.data[1] ||
        event.data[2] != OS_ABI_IRQ_EVENT_TAG || event.cap_handle != -1 ||
        event.cap_rights || event.cap_flags || event.reserved ||
        event.sender_group_id ||
        (int64_t)syscall1(SYS_IRQ_ACK,
                          (uint32_t)storport_irq_cap_handle) != 0)
        return -1;
    return 1;
}

static int runner_storport_irq_release(void) {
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

static int runner_storport_initialize(void) {
    uint8_t initialized = 0U;
    if (!storport_workspace_address ||
        driver_context.device_cap_handle >= CAP_HANDLE_LIMIT ||
        !driver_context.storport.hw_interrupt ||
        runner_storport_irq_bind() != 0 ||
        driver_compat_windows_module_storport_initialize(
            &module, DRIVER_COMPAT_RUNNER_STORPORT_DEVICE_IRQL,
            DRIVER_COMPAT_RUNNER_FUEL) != 0)
        return -1;

    while (module.state ==
           DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_INITIALIZE_RUNNING) {
        driver_compat_windows_module_step_result_t step = runner_module_step();
        if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
            step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR)
            return -1;
        if (step ==
            DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_INITIALIZE_COMPLETE)
            break;
        if (step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED) return -1;
        (void)syscall1(SYS_YIELD, 0);
    }
    if (module.state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        runner_guest_irql_quiescent() == 0 ||
        driver_compat_windows_module_take_storport_initialize_result(
            &module, &initialized) != 0)
        return -1;
    if (!initialized) return 0;

    int irq_result = runner_storport_irq_service();
    return irq_result < 0 ? -1 : 1;
}

/* Run discovery and retain its bounded BAR lease/workspace for initialization. */
static int runner_storport_find_adapter(void) {
    driver_compat_windows_storport_registration_t *registration =
        &driver_context.storport;
    kernel_device_info_t device_info = {0};
    uint8_t config[DRIVER_COMPAT_RUNNER_STORPORT_CONFIG_SIZE] = {0};
    uint8_t access_range[DRIVER_COMPAT_RUNNER_STORPORT_ACCESS_RANGE_SIZE] = {0};
    uint8_t config_after[DRIVER_COMPAT_RUNNER_STORPORT_CONFIG_SIZE];
    uint8_t access_range_after[DRIVER_COMPAT_RUNNER_STORPORT_ACCESS_RANGE_SIZE];
    uint8_t empty_argument = 0;
    uint32_t extension_bytes;
    uint64_t setup_bytes, setup_address = 0;
    uint64_t access_range_address, again_address, argument_address;
    uint64_t extension_address;
    uint32_t return_status = UINT32_MAX;
    uint32_t slot_number;
    uint64_t mmio_bytes;
    int result = -1;

    if (!registration->registered || registration->miniport_context ||
        registration->number_of_access_ranges != 1U ||
        driver_context.device_cap_handle >= CAP_HANDLE_LIMIT ||
        driver_context.mmio_cap_handle >= CAP_HANDLE_LIMIT ||
        !driver_context.mmio_pages || driver_context.bar_index >= 6U ||
        driver_context.mmio_pages > 4096U ||
        driver_pci_get_info(driver_context.device_cap_handle,
                            &device_info) != 0)
        return -1;

    extension_bytes = registration->device_extension_size
        ? registration->device_extension_size : 1U;
    mmio_bytes = (uint64_t)driver_context.mmio_pages *
                 DRIVER_COMPAT_WINDOWS_MMIO_PAGE_SIZE;
    if (!mmio_bytes || mmio_bytes > UINT32_MAX ||
        extension_bytes > UINT32_MAX - DRIVER_COMPAT_RUNNER_STORPORT_SETUP_SIZE)
        return -1;
    setup_bytes = DRIVER_COMPAT_RUNNER_STORPORT_SETUP_SIZE +
                  (uint64_t)extension_bytes;
    if (driver_compat_x64_guest_heap_alloc_quiescent(
            &guest, setup_bytes, &setup_address) != 0)
        return -1;

    access_range_address = setup_address + DRIVER_COMPAT_RUNNER_STORPORT_CONFIG_SIZE;
    again_address = setup_address + 0xA0U;
    argument_address = setup_address + 0xA8U;
    extension_address = setup_address +
                        DRIVER_COMPAT_RUNNER_STORPORT_SETUP_SIZE;
    slot_number = (uint32_t)device_info.device |
                  ((uint32_t)device_info.function << 5U);

    /* x64 PORT_CONFIGURATION_INFORMATION (WDK srb.h, 0x90 bytes) for the
     * one manifest-assigned PCI BAR. The guest receives bounded guest pointers,
     * never host addresses. Seed the documented Storport defaults needed by
     * miniports that leave those fields unchanged. */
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
    runner_write_u32(config + 0x34U, 1U);
    runner_write_u64(config + 0x38U, access_range_address);
    config[0x49U] = UINT8_MAX; /* InitiatorBusId[0] = SP_UNINITIALIZED_VALUE */
    config[0x51U] = 1U; /* Storport sets ScatterGather for miniports. */
    config[0x52U] = 1U; /* Storport sets Master for miniports. */
    config[0x59U] = registration->map_buffers;
    config[0x5AU] = registration->need_physical_addresses;
    config[0x5BU] = registration->tagged_queuing;
    config[0x5CU] = registration->auto_request_sense;
    config[0x5DU] = registration->multiple_request_per_lu;
    config[0x5EU] = registration->receive_event;
    runner_write_u32(config + 0x64U, slot_number);
    runner_write_u32(config + 0x80U, registration->device_extension_size);
    runner_write_u32(config + 0x84U,
                     registration->specific_lu_extension_size);
    runner_write_u32(config + 0x88U, registration->srb_extension_size);
    if (driver_context.dma_page_quota &&
        driver_context.dma_address_bits > 32U)
        config[0x8CU] = 0x80U; /* System supports 64-bit DMA addresses. */

    runner_write_u64(access_range, driver_context.physical_base);
    runner_write_u32(access_range + 8U, (uint32_t)mmio_bytes);
    access_range[12U] = 1U; /* ACCESS_RANGE.RangeInMemory */

    if (driver_compat_x64_guest_copy_to(
            &guest, setup_address, config, sizeof(config)) != 0 ||
        driver_compat_x64_guest_copy_to(
            &guest, access_range_address, access_range,
            sizeof(access_range)) != 0 ||
        driver_compat_x64_guest_copy_to(
            &guest, argument_address, &empty_argument,
            sizeof(empty_argument)) != 0)
        goto cleanup;

    /* The Storport discovery callback may map/use the BAR, but this runner
     * does not grant or enable PCI bus mastering without a DMA lifecycle. */
    if ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                          driver_context.device_cap_handle, 0U) != 0 ||
        driver_pci_config_read(driver_context.device_cap_handle, 0x04U, 16U,
                               &return_status) != 0 ||
        (return_status & 0x0004U) ||
        driver_pci_command_update(driver_context.device_cap_handle,
                                  DRIVER_COMPAT_RUNNER_PCI_COMMAND_MEMORY,
                                  0U) != 0)
        goto cleanup;

    if (driver_compat_windows_module_storport_find_adapter(
            &module, extension_address, argument_address, setup_address,
            again_address,
            DRIVER_COMPAT_RUNNER_FUEL) != 0)
        goto cleanup;
    while (module.state ==
           DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_FIND_ADAPTER_RUNNING) {
        driver_compat_windows_module_step_result_t step = runner_module_step();
        if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
            step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR)
            goto cleanup;
        if (step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_FIND_ADAPTER_COMPLETE)
            break;
        if (step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED) goto cleanup;
        (void)syscall1(SYS_YIELD, 0);
    }
    if (module.state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        driver_compat_windows_module_take_storport_find_adapter_result(
            &module, &return_status) != 0 ||
        driver_compat_x64_guest_copy_from(
            &guest, setup_address, config_after, sizeof(config_after)) != 0 ||
        driver_compat_x64_guest_copy_from(
            &guest, access_range_address, access_range_after,
            sizeof(access_range_after)) != 0 ||
        runner_read_u32(config_after) !=
            DRIVER_COMPAT_RUNNER_STORPORT_CONFIG_SIZE ||
        runner_read_u32(config_after + 4U) != device_info.bus ||
        runner_read_u32(config_after + 8U) != 5U ||
        runner_read_u32(config_after + 0x34U) != 1U ||
        runner_read_u64(config_after + 0x38U) != access_range_address ||
        runner_read_u32(config_after + 0x64U) != slot_number ||
        runner_read_u64(access_range_after) != driver_context.physical_base ||
        runner_read_u32(access_range_after + 8U) != (uint32_t)mmio_bytes ||
        access_range_after[12U] != 1U || access_range_after[13U] ||
        access_range_after[14U] || access_range_after[15U])
        goto cleanup;

    if (return_status == 1U) {
        /* Storport requires the miniport to return useful transfer limits. */
        if (!runner_read_u32(config_after + 0x18U) ||
            !runner_read_u32(config_after + 0x1CU))
            goto cleanup;
        result = 1;
    } else if (return_status == 0U) {
        result = 0;
    }

cleanup:
    if (result == 1) {
        if (guest.state == DRIVER_COMPAT_X64_HALTED &&
            !storport_workspace_address && setup_address &&
            driver_context.storport_adapter_extension == extension_address) {
            storport_workspace_address = setup_address;
            setup_address = 0U;
        } else {
            result = -1;
        }
    }
    if (guest.state == DRIVER_COMPAT_X64_HALTED) {
        if (result != 1 &&
            driver_compat_windows_shim_cleanup_mmio(&binding, &guest) != 0)
            result = -1;
        if (setup_address && driver_compat_x64_guest_heap_free_quiescent(
                &guest, setup_address) != 0)
            result = -1;
    }
    if (driver_context.device_cap_handle < CAP_HANDLE_LIMIT &&
        ((int64_t)syscall2(SYS_DEVICE_BUS_MASTER,
                           driver_context.device_cap_handle, 0U) != 0))
        result = -1;
    if (result != 1 && driver_context.device_cap_handle < CAP_HANDLE_LIMIT &&
        driver_context.mmio_cap_handle < CAP_HANDLE_LIMIT &&
        driver_pci_command_update(driver_context.device_cap_handle, 0U,
                                  DRIVER_COMPAT_RUNNER_PCI_COMMAND_MEMORY) != 0)
        result = -1;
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
        runner_remove_pnp_device() != 0 || runner_dpc_drain() != 0) {
        runner_log("windows-driver-compat: orderly stop failed; aborting guest");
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
        (control_code & 3U) != 0U ||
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

static __attribute__((noreturn)) void runner_serve_requests(void) {
    runner_log("windows-driver-compat: endpoint request service active");
    for (;;) {
        int irq_result = runner_storport_irq_service();
        if (irq_result < 0) {
            (void)runner_abort_module();
            runner_exit(20);
        }
        if (runner_dpc_service_one(0U) < 0) {
            (void)runner_abort_module();
            runner_exit(22);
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
        } else {
            (void)discard_request_capability(&request, 0);
            runner_reply_error(&request, operation, key,
                DRIVER_COMPAT_RUNNER_STATUS_INVALID_PARAMETER);
        }
    }
}

__attribute__((noreturn)) void _start(void) {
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
        else if (find_adapter < 0)
            runner_log("windows-driver-compat: HwFindAdapter setup or validation failed");
        if (find_adapter != 1) {
            (void)runner_abort_module();
            runner_exit(17);
        }

        int initialize_result = runner_storport_initialize();
        if (initialize_result != 1) {
            runner_log(initialize_result == 0
                ? "windows-driver-compat: HwInitialize returned FALSE"
                : "windows-driver-compat: HwInitialize or interrupt callback failed");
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
        runner_log("windows-driver-compat: block device probe/registration failed");
        (void)runner_abort_module();
        runner_exit(18);
    }

    runner_log("windows-driver-compat: DriverEntry completed; guest isolated");
    runner_serve_requests();
}
