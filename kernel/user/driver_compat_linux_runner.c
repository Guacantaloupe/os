#include "driver_compat_linux_shims.h"
#include "driver_compat_profile_api.h"
#include "generated_linux_driver_profile.h"
#ifdef OS_LINUX_DRIVER_GROUP
#include "driver_compat_linux_group.h"
#include "generated_linux_driver_group.h"
#endif

#include "../include/abi/driver_control.h"
#include "../include/abi/netdev.h"
#include "../include/abi/syscall.h"
#include "../include/abi/irq.h"
#include "../src/drivers/firmware.h"

#ifndef OS_LINUX_DRIVER_MODULE_IMAGE_CAP_HANDLE
#define OS_LINUX_DRIVER_MODULE_IMAGE_CAP_HANDLE UINT32_MAX
#endif
#ifndef OS_LINUX_DRIVER_MODULE_IMAGE_SIZE
#define OS_LINUX_DRIVER_MODULE_IMAGE_SIZE 0ULL
#endif
#if OS_LINUX_DRIVER_MODULE_IMAGE_CAP_HANDLE != 0xffffffffU
#if OS_LINUX_DRIVER_MODULE_IMAGE_CAP_HANDLE >= CAP_HANDLE_LIMIT
#error "Linux driver module image capability handle must be in 0..31"
#endif
#if OS_LINUX_DRIVER_MODULE_IMAGE_SIZE < 1ULL || \
    OS_LINUX_DRIVER_MODULE_IMAGE_SIZE > DRIVER_MODULE_IMAGE_MAX_BYTES
#error "external Linux driver module image must be in 1..64 MiB"
#endif
#elif OS_LINUX_DRIVER_MODULE_IMAGE_SIZE != 0ULL
#error "module image size requires a module image capability"
#endif

#ifndef OS_LINUX_DRIVER_FIRMWARE_MAP_COUNT
#define OS_LINUX_DRIVER_FIRMWARE_MAP_COUNT 0U
#define OS_LINUX_DRIVER_FIRMWARE_MAP_INITIALIZERS {0}
#endif
#ifndef OS_LINUX_DRIVER_GUEST_HEAP_EXTRA
#define OS_LINUX_DRIVER_GUEST_HEAP_EXTRA 0U
#endif
#ifndef OS_LINUX_DRIVER_GUEST_MEMORY_BROKER_CAP_HANDLE
#define OS_LINUX_DRIVER_GUEST_MEMORY_BROKER_CAP_HANDLE UINT32_MAX
#endif
#ifndef OS_LINUX_DRIVER_DMA_TX_POOL_PAGES
#define OS_LINUX_DRIVER_DMA_TX_POOL_PAGES 0U
#endif
#if OS_LINUX_DRIVER_DMA_TX_POOL_PAGES > DRIVER_COMPAT_LINUX_DMA_TX_POOL_MAX_PAGES
#error "Linux driver DMA TX pool exceeds the supported page bound"
#endif
#ifndef OS_LINUX_DRIVER_MODULE_IMAGE_MAX
#define OS_LINUX_DRIVER_MODULE_IMAGE_MAX DRIVER_COMPAT_X64_CODE_MAX
#endif
#if OS_LINUX_DRIVER_MODULE_IMAGE_MAX < DRIVER_COMPAT_X64_CODE_MAX || \
    OS_LINUX_DRIVER_MODULE_IMAGE_MAX > \
        DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX || \
    (OS_LINUX_DRIVER_MODULE_IMAGE_MAX & 4095U)
#error "Linux driver image limit must be page-aligned and within the supported range"
#endif
#if OS_LINUX_DRIVER_FIRMWARE_MAP_COUNT > DRIVER_COMPAT_LINUX_FIRMWARE_MAP_MAX
#error "too many Linux driver firmware resources"
#endif
#ifdef OS_LINUX_DRIVER_GROUP
#if !defined(OS_LINUX_DRIVER_GROUP_MODULE_COUNT) || \
    OS_LINUX_DRIVER_GROUP_MODULE_COUNT < 1U || \
    OS_LINUX_DRIVER_GROUP_MODULE_COUNT > DRIVER_COMPAT_LINUX_GROUP_MODULE_MAX
#error "Linux driver group module count is outside the supported bound"
#endif
#if OS_LINUX_DRIVER_GUEST_MEMORY_BROKER_CAP_HANDLE >= CAP_HANDLE_LIMIT
#error "Linux driver group requires a valid guest Memory Broker"
#endif
#endif

#ifndef OS_LINUX_DRIVER_IRQ_CAP_HANDLE
#define OS_LINUX_DRIVER_IRQ_CAP_HANDLE UINT32_MAX
#endif
#ifndef OS_LINUX_DRIVER_IRQ_NUMBER
#define OS_LINUX_DRIVER_IRQ_NUMBER UINT32_MAX
#endif
#ifndef OS_LINUX_DRIVER_SERVICE_ENDPOINT_CAP_HANDLE
#define OS_LINUX_DRIVER_SERVICE_ENDPOINT_CAP_HANDLE UINT32_MAX
#endif
#ifndef OS_LINUX_DRIVER_SEMAPHORE_COUNT_OFFSET
#define OS_LINUX_DRIVER_SEMAPHORE_COUNT_OFFSET UINT32_MAX
#endif
#ifndef OS_LINUX_DRIVER_MMIO_CAP_HANDLE
#define OS_LINUX_DRIVER_MMIO_CAP_HANDLE UINT32_MAX
#endif
#ifndef OS_LINUX_DRIVER_MMIO_PHYSICAL_BASE
#define OS_LINUX_DRIVER_MMIO_PHYSICAL_BASE 0ULL
#endif
#ifndef OS_LINUX_DRIVER_MMIO_PAGES
#define OS_LINUX_DRIVER_MMIO_PAGES 0U
#endif
/* The legacy single-triplet profile remains accepted for older generated
 * headers. New packagers emit the explicit grant list. */
#ifndef OS_LINUX_DRIVER_MMIO_GRANT_COUNT
#if OS_LINUX_DRIVER_MMIO_CAP_HANDLE != 0xffffffffU
#define OS_LINUX_DRIVER_MMIO_GRANT_COUNT 1U
#define OS_LINUX_DRIVER_MMIO_GRANT_INITIALIZERS \
    {{OS_LINUX_DRIVER_MMIO_PHYSICAL_BASE, OS_LINUX_DRIVER_MMIO_CAP_HANDLE, \
      OS_LINUX_DRIVER_MMIO_PAGES, 0xffffffffU, 0ULL}}
#else
#define OS_LINUX_DRIVER_MMIO_GRANT_COUNT 0U
#define OS_LINUX_DRIVER_MMIO_GRANT_INITIALIZERS {{0ULL, 0U, 0U, 0xffffffffU, 0ULL}}
#endif
#endif
#ifndef OS_LINUX_DRIVER_MMIO_GRANT_INITIALIZERS
#define OS_LINUX_DRIVER_MMIO_GRANT_INITIALIZERS {{0ULL, 0U, 0U, 0xffffffffU, 0ULL}}
#endif
#if OS_LINUX_DRIVER_MMIO_GRANT_COUNT > DRIVER_COMPAT_LINUX_MMIO_GRANT_MAX
#error "Linux driver profile exceeds the six-grant MMIO limit"
#endif
#ifndef OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE
#define OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE UINT32_MAX
#endif
#ifndef OS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE
#define OS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE UINT32_MAX
#endif
#ifndef OS_LINUX_DRIVER_DMA_BROKER_CAP_HANDLE
#define OS_LINUX_DRIVER_DMA_BROKER_CAP_HANDLE UINT32_MAX
#endif
#ifndef OS_LINUX_DRIVER_DMA_ADDRESS_BITS
#define OS_LINUX_DRIVER_DMA_ADDRESS_BITS 0U
#endif

#define DRIVER_COMPAT_RUNNER_FUEL (1ULL << 24)
#define DRIVER_COMPAT_RUNNER_IRQ_CALLBACK_MAX_TICKS \
    (1U * KERNEL_CLOCK_TICK_HZ)
/* e1000's delayed watchdog performs PHY/MDIC polling and stats work under
 * the DBT interpreter; allow the same five-second budget as ndo_start_xmit. */
#define DRIVER_COMPAT_RUNNER_WORK_CALLBACK_MAX_TICKS \
    (5U * KERNEL_CLOCK_TICK_HZ)
/* Linux ndo_start_xmit is a bounded driver callback. Five seconds is much
 * shorter than the lifecycle timeout while still tolerating the DBT
 * interpreter under QEMU TCG. */
#define DRIVER_COMPAT_RUNNER_NETDEV_TX_MAX_TICKS \
    (5U * KERNEL_CLOCK_TICK_HZ)
/* Linux ndo_open/ndo_stop can perform long hardware resets and resource
 * teardown. The pinned e1000 stop path needs more than 10 seconds under the
 * DBT interpreter on QEMU TCG, so the lifecycle watchdog allows 60 seconds. */
#define DRIVER_COMPAT_RUNNER_LIFECYCLE_MAX_TICKS \
    (60U * KERNEL_CLOCK_TICK_HZ)
#define DRIVER_COMPAT_RUNNER_NATIVE_STAGING 0x300000000ULL
#define DRIVER_COMPAT_RUNNER_NATIVE_CODE 0x300100000ULL
#define DRIVER_COMPAT_RUNNER_MODULE_IMAGE_BASE 0x200000000ULL
#define DRIVER_COMPAT_RUNNER_GUEST_MEMORY_BASE 0x800000000ULL
#define DRIVER_COMPAT_RUNNER_GUEST_MEMORY_SEGMENT_MAX 8U
#define DRIVER_COMPAT_RUNNER_PAGE_SIZE 4096U
#define DRIVER_COMPAT_RUNNER_ALIGN_PAGE(value) \
    (((value) + DRIVER_COMPAT_RUNNER_PAGE_SIZE - 1U) & \
     ~(uint64_t)(DRIVER_COMPAT_RUNNER_PAGE_SIZE - 1U))

typedef struct {
    uint64_t virtual_base;
    uint32_t cap_handle;
    uint32_t pages;
    uint32_t mapped;
    uint32_t reserved;
} runner_guest_memory_segment_t;

#if OS_LINUX_DRIVER_MODULE_IMAGE_CAP_HANDLE == 0xffffffffU
extern const uint8_t driver_compat_embedded_module_start[];
extern const uint8_t driver_compat_embedded_module_end[];
#else
static uint64_t runner_module_image_mapping_base;
static uint32_t runner_module_image_mapped;
#endif

static driver_compat_x64_instance_t guest =
    DRIVER_COMPAT_X64_INSTANCE_INIT;
static driver_compat_linux_shim_binding_t binding = {0};
static driver_compat_linux_shim_profile_t profile;
static driver_compat_linux_module_t module =
    DRIVER_COMPAT_LINUX_MODULE_INIT;
#ifdef OS_LINUX_DRIVER_GROUP
static driver_compat_linux_group_t group =
    DRIVER_COMPAT_LINUX_GROUP_INIT;
#endif
static driver_compat_linux_module_t *runner_active_module = &module;
static driver_compat_x64_instance_t *runner_active_guest = &guest;
static driver_compat_linux_runner_context_t runner_context = {
    .abi_version = DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION,
    .irq_cap_handle = OS_LINUX_DRIVER_IRQ_CAP_HANDLE,
    .linux_irq_number = OS_LINUX_DRIVER_IRQ_NUMBER,
    .service_endpoint_cap_handle =
        OS_LINUX_DRIVER_SERVICE_ENDPOINT_CAP_HANDLE,
    .semaphore_count_offset = OS_LINUX_DRIVER_SEMAPHORE_COUNT_OFFSET,
    .virtual_irq_enabled = 1U,
    .endpoint_cap_handle = -1,
    .mmio_grant_count = OS_LINUX_DRIVER_MMIO_GRANT_COUNT,
    .mmio_grants = OS_LINUX_DRIVER_MMIO_GRANT_INITIALIZERS,
    .mmio_device_cap_handle = OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE,
    .dma_device_cap_handle = OS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE,
    .dma_broker_cap_handle = OS_LINUX_DRIVER_DMA_BROKER_CAP_HANDLE,
    .dma_max_address_bits = OS_LINUX_DRIVER_DMA_ADDRESS_BITS,
    .dma_streaming_address_bits = OS_LINUX_DRIVER_DMA_ADDRESS_BITS,
    .dma_coherent_address_bits =
        OS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE == UINT32_MAX ? 0U : 32U,
    .firmware_map_count = OS_LINUX_DRIVER_FIRMWARE_MAP_COUNT,
    .firmware_maps = OS_LINUX_DRIVER_FIRMWARE_MAP_INITIALIZERS,
};
#if OS_LINUX_DRIVER_MODULE_IMAGE_MAX <= DRIVER_COMPAT_X64_CODE_MAX
static uint8_t code_scratch[DRIVER_COMPAT_X64_CODE_MAX];
static uint8_t data_scratch[DRIVER_COMPAT_X64_DATA_MAX];
#endif
static runner_guest_memory_segment_t runner_guest_memory_segments[
    DRIVER_COMPAT_RUNNER_GUEST_MEMORY_SEGMENT_MAX];
static uint32_t runner_guest_memory_segment_count;
#if OS_LINUX_DRIVER_MODULE_IMAGE_MAX > DRIVER_COMPAT_X64_CODE_MAX
static uint32_t runner_guest_memory_capacity;
static uint32_t runner_code_scratch_offset;
static uint32_t runner_data_scratch_offset;
#endif
static uint32_t runner_guest_storage_capacity;
static uint32_t runner_boundary_offset;
static uint32_t runner_boundary_capacity;
static uint32_t runner_irq_poll_cursor;
static uint8_t runner_netdev_tx_frame[OS_NETDEV_ETHERNET_MAX_FRAME];

static int runner_map_module_image(const uint8_t **image_out,
                                   uint64_t *size_out) {
    if (!image_out || !size_out) return -1;
    *image_out = 0;
    *size_out = 0;
#if OS_LINUX_DRIVER_MODULE_IMAGE_CAP_HANDLE != 0xffffffffU
    const uint64_t image_size = OS_LINUX_DRIVER_MODULE_IMAGE_SIZE;
    const uint64_t expected_pages = (image_size + 4095U) / 4096U;
    const uint64_t mapping_bytes = expected_pages * 4096U;
    const uint64_t mapping_base =
        DRIVER_COMPAT_RUNNER_MODULE_IMAGE_BASE;
    const uint64_t mapping_end = mapping_base + mapping_bytes;
    const uint64_t reserved_bases[] = {
        DRIVER_COMPAT_RUNNER_NATIVE_STAGING,
        DRIVER_COMPAT_RUNNER_NATIVE_CODE,
        DRIVER_COMPAT_LINUX_MMIO_HOST_BASE,
        DRIVER_COMPAT_LINUX_DMA_HOST_BASE,
        DRIVER_COMPAT_LINUX_FIRMWARE_HOST_BASE,
        DRIVER_COMPAT_RUNNER_GUEST_MEMORY_BASE,
    };
    if (runner_module_image_mapped || runner_module_image_mapping_base ||
        image_size < 1U || image_size > DRIVER_MODULE_IMAGE_MAX_BYTES ||
        !expected_pages || mapping_end <= mapping_base)
        return -1;
    /* Keep the entire fixed module window below every other runner mapping
     * reservation (native code, MMIO, DMA, firmware, and DBT guest memory). */
    for (uint32_t i = 0; i < sizeof(reserved_bases) /
                                sizeof(reserved_bases[0]); ++i) {
        if (mapping_base >= reserved_bases[i] ||
            mapping_end > reserved_bases[i]) return -1;
    }
    if (syscall1(SYS_MEMOBJ_GET_PAGES,
                 OS_LINUX_DRIVER_MODULE_IMAGE_CAP_HANDLE) != expected_pages ||
        (int64_t)syscall3(SYS_MEMOBJ_MAP,
                          OS_LINUX_DRIVER_MODULE_IMAGE_CAP_HANDLE,
                          mapping_base, 0U) != 0)
        return -1;
    runner_module_image_mapping_base = mapping_base;
    runner_module_image_mapped = 1U;
    *image_out = (const uint8_t *)(uintptr_t)mapping_base;
    *size_out = image_size;
    return 0;
#else
    const uint64_t module_start = (uint64_t)(uintptr_t)
        driver_compat_embedded_module_start;
    const uint64_t module_end = (uint64_t)(uintptr_t)
        driver_compat_embedded_module_end;
    if (module_end <= module_start ||
        module_end - module_start > DRIVER_COMPAT_ELF64_FILE_MAX)
        return -1;
    *image_out = driver_compat_embedded_module_start;
    *size_out = module_end - module_start;
    return 0;
#endif
}

static int runner_unmap_module_image(void) {
#if OS_LINUX_DRIVER_MODULE_IMAGE_CAP_HANDLE != 0xffffffffU
    if (!runner_module_image_mapped)
        return runner_module_image_mapping_base ? -1 : 0;
    if (runner_module_image_mapped != 1U ||
        runner_module_image_mapping_base !=
            DRIVER_COMPAT_RUNNER_MODULE_IMAGE_BASE ||
        (int64_t)syscall2(SYS_MEMOBJ_UNMAP,
                          OS_LINUX_DRIVER_MODULE_IMAGE_CAP_HANDLE,
                          runner_module_image_mapping_base) != 0)
        return -1;
    runner_module_image_mapping_base = 0;
    runner_module_image_mapped = 0U;
#endif
    return 0;
}

static int runner_map_guest_memory(void) {
    uint64_t heap_size = DRIVER_COMPAT_X64_HEAP_SIZE +
                         OS_LINUX_DRIVER_GUEST_HEAP_EXTRA;
    uint64_t required_bytes;
    uint64_t guest_storage_bytes;
    uint64_t guest_image_bytes = OS_LINUX_DRIVER_MODULE_IMAGE_MAX;
    uint64_t code_scratch_offset = 0U;
    uint64_t data_scratch_offset = 0U;
    uint64_t boundary_offset = 0U;
    uint64_t boundary_bytes = 0U;
    uint64_t total_pages;
    uint64_t remaining_pages;
    uint64_t offset_pages = 0;
    if (runner_context.firmware_map_count == 0U &&
        OS_LINUX_DRIVER_GUEST_HEAP_EXTRA == 0U &&
        OS_LINUX_DRIVER_MODULE_IMAGE_MAX <= DRIVER_COMPAT_X64_CODE_MAX)
        return 0;
    if (OS_LINUX_DRIVER_GUEST_MEMORY_BROKER_CAP_HANDLE >=
            CAP_HANDLE_LIMIT ||
        heap_size > DRIVER_COMPAT_X64_HEAP_MAX)
        return -1;
    if (OS_LINUX_DRIVER_MODULE_IMAGE_MAX > DRIVER_COMPAT_X64_CODE_MAX) {
        if (guest_image_bytes < (uint64_t)DRIVER_COMPAT_X64_CODE_MAX +
                                    DRIVER_COMPAT_X64_DATA_MAX)
            guest_image_bytes = (uint64_t)DRIVER_COMPAT_X64_CODE_MAX +
                                DRIVER_COMPAT_X64_DATA_MAX;
        guest_storage_bytes = guest_image_bytes +
            heap_size + DRIVER_COMPAT_X64_STACK_SIZE + 15U;
        code_scratch_offset = DRIVER_COMPAT_RUNNER_ALIGN_PAGE(
            guest_storage_bytes);
        data_scratch_offset = code_scratch_offset +
            OS_LINUX_DRIVER_MODULE_IMAGE_MAX;
        boundary_offset = DRIVER_COMPAT_RUNNER_ALIGN_PAGE(
            data_scratch_offset + OS_LINUX_DRIVER_MODULE_IMAGE_MAX);
        boundary_bytes =
            (OS_LINUX_DRIVER_MODULE_IMAGE_MAX + 7U) / 8U;
        required_bytes = boundary_offset + boundary_bytes;
    } else {
        guest_storage_bytes = (uint64_t)DRIVER_COMPAT_X64_CODE_MAX +
            DRIVER_COMPAT_X64_DATA_MAX + heap_size +
            DRIVER_COMPAT_X64_STACK_SIZE + 15U;
        required_bytes = guest_storage_bytes;
    }
    total_pages = (required_bytes + 4095U) / 4096U;
    if (!total_pages || total_pages >
            (uint64_t)DRIVER_COMPAT_RUNNER_GUEST_MEMORY_SEGMENT_MAX * 4096U)
        return -1;
    remaining_pages = total_pages;
    while (remaining_pages) {
        uint32_t pages = remaining_pages > 4096U
            ? 4096U : (uint32_t)remaining_pages;
        uint64_t cap = syscall2(
            SYS_MEMOBJ_CREATE,
            OS_LINUX_DRIVER_GUEST_MEMORY_BROKER_CAP_HANDLE, pages);
                uint64_t virtual_base = DRIVER_COMPAT_RUNNER_GUEST_MEMORY_BASE +
            offset_pages * 4096U;
        if (cap >= CAP_HANDLE_LIMIT ||
            runner_guest_memory_segment_count >=
                DRIVER_COMPAT_RUNNER_GUEST_MEMORY_SEGMENT_MAX ||
            virtual_base > UINT64_MAX - (uint64_t)pages * 4096U)
            return -1;
        runner_guest_memory_segment_t *segment =
            &runner_guest_memory_segments[
                runner_guest_memory_segment_count++];
        *segment = (runner_guest_memory_segment_t){
            .virtual_base = virtual_base,
            .cap_handle = (uint32_t)cap,
            .pages = pages,
        };
        if ((int64_t)syscall3(SYS_MEMOBJ_MAP, cap, virtual_base,
                              MEMOBJ_MAP_WRITE) != 0)
            return -1;
        segment->mapped = 1U;
        offset_pages += pages;
        remaining_pages -= pages;
    }
    runner_guest_storage_capacity = (uint32_t)guest_storage_bytes;
#if OS_LINUX_DRIVER_MODULE_IMAGE_MAX > DRIVER_COMPAT_X64_CODE_MAX
    runner_guest_memory_capacity = (uint32_t)(total_pages * 4096U);
    runner_code_scratch_offset = (uint32_t)code_scratch_offset;
    runner_data_scratch_offset = (uint32_t)data_scratch_offset;
#endif
    runner_boundary_offset = (uint32_t)boundary_offset;
    runner_boundary_capacity = (uint32_t)boundary_bytes;
    guest.external_guest_memory =
        (uint8_t *)(uintptr_t)DRIVER_COMPAT_RUNNER_GUEST_MEMORY_BASE;
    guest.external_guest_memory_capacity = runner_guest_storage_capacity;
    if (runner_boundary_capacity) {
        guest.external_instruction_boundaries =
            (uint8_t *)(uintptr_t)(DRIVER_COMPAT_RUNNER_GUEST_MEMORY_BASE +
                                   runner_boundary_offset);
        guest.external_instruction_boundary_capacity =
            runner_boundary_capacity;
    }
    if (driver_compat_x64_set_guest_heap_size(
            &guest, (uint32_t)heap_size) != 0)
        return -1;
    return 0;
}

static int runner_module_scratch_buffers(uint8_t **code_out,
                                         uint32_t *code_capacity_out,
                                         uint8_t **data_out,
                                         uint32_t *data_capacity_out) {
    if (!code_out || !code_capacity_out || !data_out ||
        !data_capacity_out)
        return -1;
#if OS_LINUX_DRIVER_MODULE_IMAGE_MAX > DRIVER_COMPAT_X64_CODE_MAX
    uint64_t code_end = (uint64_t)runner_code_scratch_offset +
                        OS_LINUX_DRIVER_MODULE_IMAGE_MAX;
    uint64_t data_end = (uint64_t)runner_data_scratch_offset +
                        OS_LINUX_DRIVER_MODULE_IMAGE_MAX;
    uint64_t boundary_end = (uint64_t)runner_boundary_offset +
                            runner_boundary_capacity;
    if (!guest.external_guest_memory ||
        !guest.external_instruction_boundaries ||
        runner_boundary_capacity <
            (OS_LINUX_DRIVER_MODULE_IMAGE_MAX + 7U) / 8U ||
        code_end > runner_guest_memory_capacity ||
        data_end > runner_guest_memory_capacity ||
        boundary_end > runner_guest_memory_capacity ||
        runner_code_scratch_offset < runner_guest_storage_capacity ||
        runner_data_scratch_offset < code_end ||
        runner_boundary_offset < data_end)
        return -1;
    *code_out = (uint8_t *)(uintptr_t)(
        DRIVER_COMPAT_RUNNER_GUEST_MEMORY_BASE +
        runner_code_scratch_offset);
    *data_out = (uint8_t *)(uintptr_t)(
        DRIVER_COMPAT_RUNNER_GUEST_MEMORY_BASE +
        runner_data_scratch_offset);
    *code_capacity_out = OS_LINUX_DRIVER_MODULE_IMAGE_MAX;
    *data_capacity_out = OS_LINUX_DRIVER_MODULE_IMAGE_MAX;
#else
    *code_out = code_scratch;
    *data_out = data_scratch;
    *code_capacity_out = sizeof(code_scratch);
    *data_capacity_out = sizeof(data_scratch);
#endif
    return 0;
}

/* The pinned e1000 relocation profile is the only Linux module currently
 * permitted to touch kernel pcpu_hot. Seed its private, Ring 3 GS shadow as
 * a single virtual CPU: PREEMPT_ENABLED and cpu 0. The loader separately
 * validates the two exact instructions (local_bh_disable and cpu_number
 * read); current_task and every other pcpu_hot byte remain inaccessible. */
static int runner_init_e1000_pcpu_hot_shadow(
    driver_compat_linux_module_t *loaded,
    driver_compat_x64_instance_t *instance) {
    const driver_compat_linux_kernel_symbol_crc_t *symbol = 0;
    uint32_t matches = 0U;
    uint32_t preempt_enabled = UINT32_C(0x80000000);
    uint32_t cpu_number = 0U;
    uint64_t guest_address;
    if (!loaded || !instance || loaded->instance != instance ||
        loaded->image_info.percpu_offset > instance->data_size ||
        loaded->image_info.percpu_size > instance->data_size -
            loaded->image_info.percpu_offset)
        return -1;
    for (uint32_t i = 0; i < profile.kernel_symbol_crc_count; ++i) {
        const driver_compat_linux_kernel_symbol_crc_t *entry =
            &profile.kernel_symbol_crcs[i];
        if (entry->name_length == sizeof("pcpu_hot") - 1U && entry->name &&
            entry->name[0] == 'p' && entry->name[1] == 'c' &&
            entry->name[2] == 'p' && entry->name[3] == 'u' &&
            entry->name[4] == '_' && entry->name[5] == 'h' &&
            entry->name[6] == 'o' && entry->name[7] == 't') {
            symbol = entry;
            matches++;
        }
    }
    if (matches == 0U) return 0;
    if (matches != 1U || !symbol || symbol->crc == 0U ||
        loaded->image_info.percpu_size == 0U ||
        profile.kernel_percpu_size != UINT32_C(0x38000) ||
        symbol->percpu_offset != UINT32_C(0x34340) ||
        (uint64_t)symbol->percpu_offset + 16U >
            profile.kernel_percpu_size)
        return -1;
    guest_address = (uint64_t)loaded->image_info.code_size +
        loaded->image_info.percpu_offset + symbol->percpu_offset;
    if (driver_compat_x64_guest_copy_to(
            instance, guest_address + 8U, &preempt_enabled,
            sizeof(preempt_enabled)) != 0 ||
        driver_compat_x64_guest_copy_to(
            instance, guest_address + 12U, &cpu_number,
            sizeof(cpu_number)) != 0)
        return -1;
    return 0;
}

static int runner_unmap_guest_memory(void) {
    int failed = 0;
    if (runner_guest_memory_segment_count >
        DRIVER_COMPAT_RUNNER_GUEST_MEMORY_SEGMENT_MAX)
        return -1;
    for (uint32_t i = 0; i < runner_guest_memory_segment_count; ++i) {
        runner_guest_memory_segment_t *segment =
            &runner_guest_memory_segments[i];
        if (!segment->mapped) continue;
        if (segment->mapped != 1U || !segment->virtual_base ||
            (int64_t)syscall2(SYS_MEMOBJ_UNMAP, segment->cap_handle,
                              segment->virtual_base) != 0) {
            failed = 1;
            continue;
        }
        segment->mapped = 0U;
    }
    if (!failed) {
        runner_guest_memory_segment_count = 0U;
        runner_guest_storage_capacity = 0U;
#if OS_LINUX_DRIVER_MODULE_IMAGE_MAX > DRIVER_COMPAT_X64_CODE_MAX
        runner_guest_memory_capacity = 0U;
        runner_code_scratch_offset = 0U;
        runner_data_scratch_offset = 0U;
#endif
        runner_boundary_offset = 0U;
        runner_boundary_capacity = 0U;
        guest.external_guest_memory = 0;
        guest.external_guest_memory_capacity = 0U;
        guest.external_instruction_boundaries = 0;
        guest.external_instruction_boundary_capacity = 0U;
    }
    return failed ? -1 : 0;
}

static int runner_map_firmware_blobs(void) {
    if (runner_context.firmware_map_count >
        DRIVER_COMPAT_LINUX_FIRMWARE_MAP_MAX)
        return -1;
    for (uint32_t i = 0; i < runner_context.firmware_map_count; ++i) {
        driver_compat_linux_firmware_map_t *blob =
            &runner_context.firmware_maps[i];
        uint64_t expected_pages;
        uint64_t actual_pages;
        uint64_t mapping_base;
        if (!blob->name || !blob->name_length ||
            blob->name_length > DRIVER_COMPAT_LINUX_FIRMWARE_NAME_MAX ||
            blob->cap_handle >= CAP_HANDLE_LIMIT || !blob->size ||
            blob->size > DRIVER_FIRMWARE_MAX_BYTES || blob->mapped ||
            blob->mapping_base || blob->reserved)
            return -1;
        expected_pages = (blob->size + 4095U) / 4096U;
        if (!expected_pages || expected_pages > 4096U) return -1;
        actual_pages = syscall1(SYS_MEMOBJ_GET_PAGES, blob->cap_handle);
        if (actual_pages != expected_pages) return -1;
        mapping_base = DRIVER_COMPAT_LINUX_FIRMWARE_HOST_BASE +
            (uint64_t)i * DRIVER_COMPAT_LINUX_FIRMWARE_SLOT_STRIDE;
        if (mapping_base > UINT64_MAX - expected_pages * 4096U ||
            (int64_t)syscall3(SYS_MEMOBJ_MAP, blob->cap_handle,
                              mapping_base, 0U) != 0)
            return -1;
        blob->mapping_base = mapping_base;
        blob->mapped = 1U;
    }
    return 0;
}

static int runner_unmap_firmware_blobs(void) {
    int failed = 0;
    if (runner_context.firmware_map_count >
        DRIVER_COMPAT_LINUX_FIRMWARE_MAP_MAX)
        return -1;
    for (uint32_t i = 0; i < runner_context.firmware_map_count; ++i) {
        driver_compat_linux_firmware_map_t *blob =
            &runner_context.firmware_maps[i];
        if (!blob->mapped) {
            if (blob->mapping_base) failed = 1;
            continue;
        }
        if (blob->mapped != 1U || !blob->mapping_base ||
            (int64_t)syscall2(SYS_MEMOBJ_UNMAP, blob->cap_handle,
                              blob->mapping_base) != 0) {
            failed = 1;
            continue;
        }
        blob->mapping_base = 0;
        blob->mapped = 0;
    }
    return failed ? -1 : 0;
}

#ifdef OS_LINUX_DRIVER_GROUP
static driver_compat_linux_module_step_result_t runner_group_step_member(
    void *context, driver_compat_linux_module_t *member);
#endif

static int runner_update_jiffies(
    const driver_compat_linux_module_t *module,
    const driver_compat_x64_instance_t *instance) {
    uint32_t slot_offset;
    uint64_t ticks, hz, jiffies;
    if (!module || !instance) return -1;
    slot_offset = module->image_info.kernel_data_slot_offsets[
        DRIVER_COMPAT_ELF64_KERNEL_DATA_JIFFIES];
    if (slot_offset == UINT32_MAX) return 0;
    if (!OS_LINUX_KERNEL_SYMBOLS_KERNEL_HZ) return -1;
    ticks = syscall1(SYS_CLOCK_TICKS, 0U);
    runner_context.monotonic_ticks = ticks;
    hz = OS_LINUX_KERNEL_SYMBOLS_KERNEL_HZ;
    uint64_t whole = ticks / KERNEL_CLOCK_TICK_HZ;
    uint64_t remainder = ticks % KERNEL_CLOCK_TICK_HZ;
    jiffies = UINT64_C(4294667296) + whole * hz +
        (remainder * hz) / KERNEL_CLOCK_TICK_HZ;
    return driver_compat_x64_guest_update_readonly_data(
        instance, slot_offset, &jiffies, sizeof(jiffies));
}

#ifdef OS_LINUX_DRIVER_NATIVE_DBT_BROKER_CAP
static driver_compat_code_cache_t native_cache =
    DRIVER_COMPAT_CODE_CACHE_INIT;
static uint8_t native_code_buffer[DRIVER_COMPAT_CODE_CACHE_MAX_BYTES];

static driver_compat_linux_module_step_result_t runner_module_step(void) {
#ifdef OS_LINUX_DRIVER_GROUP
    if (runner_update_jiffies(runner_active_module,
                              runner_active_guest) != 0)
        return DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR;
    if (driver_compat_linux_shim_service_timers(
            &binding, runner_active_guest) != 0)
        return DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR;
    return runner_group_step_member(0, runner_active_module);
#else
    if (runner_update_jiffies(&module, &guest) != 0)
        return DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR;
    if (driver_compat_linux_shim_service_timers(
            &binding, &guest) != 0)
        return DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR;
    driver_compat_linux_module_step_result_t result =
        driver_compat_linux_module_step_native(
        &module, &native_cache, native_code_buffer,
        sizeof(native_code_buffer),
        OS_LINUX_DRIVER_NATIVE_DBT_BROKER_CAP,
        DRIVER_COMPAT_RUNNER_NATIVE_STAGING,
        DRIVER_COMPAT_RUNNER_NATIVE_CODE);
    runner_context.virtual_irq_enabled =
        (guest.rflags & DRIVER_COMPAT_X64_RFLAGS_IF) != 0;
    return result;
#endif
}
#else
static driver_compat_linux_module_step_result_t runner_module_step(void) {
#ifdef OS_LINUX_DRIVER_GROUP
    if (runner_update_jiffies(runner_active_module,
                              runner_active_guest) != 0)
        return DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR;
    if (driver_compat_linux_shim_service_timers(
            &binding, runner_active_guest) != 0)
        return DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR;
    return runner_group_step_member(0, runner_active_module);
#else
    if (runner_update_jiffies(&module, &guest) != 0)
        return DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR;
    if (driver_compat_linux_shim_service_timers(
            &binding, &guest) != 0)
        return DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR;
    driver_compat_linux_module_step_result_t result =
        driver_compat_linux_module_step(&module);
    runner_context.virtual_irq_enabled =
        (guest.rflags & DRIVER_COMPAT_X64_RFLAGS_IF) != 0;
    return result;
#endif
}
#endif

static int runner_destroy_native_cache(void) {
#ifdef OS_LINUX_DRIVER_NATIVE_DBT_BROKER_CAP
    if (native_cache.active)
        return driver_compat_code_cache_destroy(&native_cache);
#endif
    return 0;
}

#ifdef OS_LINUX_DRIVER_GROUP
static driver_compat_linux_module_step_result_t runner_group_step_member(
    void *context, driver_compat_linux_module_t *member) {
    (void)context;
    if (!member || !member->instance) return
        DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR;
    if (runner_update_jiffies(member, member->instance) != 0)
        return DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR;
#ifdef OS_LINUX_DRIVER_NATIVE_DBT_BROKER_CAP
    driver_compat_linux_module_step_result_t result =
        driver_compat_linux_module_step_native(
            member, &native_cache, native_code_buffer,
            sizeof(native_code_buffer),
            OS_LINUX_DRIVER_NATIVE_DBT_BROKER_CAP,
            DRIVER_COMPAT_RUNNER_NATIVE_STAGING,
            DRIVER_COMPAT_RUNNER_NATIVE_CODE);
#else
    driver_compat_linux_module_step_result_t result =
        driver_compat_linux_module_step(member);
#endif
    runner_context.virtual_irq_enabled =
        (member->instance->rflags & DRIVER_COMPAT_X64_RFLAGS_IF) != 0;
    return result;
}
#endif

static int runner_abort_module(void) {
    if (runner_destroy_native_cache() != 0) return -1;
    return driver_compat_linux_module_abort(&module);
}

#ifdef OS_LINUX_DRIVER_GROUP
static int runner_abort_group(void) {
    if (runner_destroy_native_cache() != 0) return -1;
    return driver_compat_linux_group_destroy(&group);
}
#endif

static driver_compat_linux_shim_profile_t profile = {
    .struct_size = sizeof(driver_compat_linux_shim_profile_t),
    .registry_abi_version = DRIVER_COMPAT_LINUX_SHIM_REGISTRY_ABI_VERSION,
    .profile_id = OS_LINUX_KERNEL_SYMBOLS_PROFILE_ID,
    .vermagic = OS_LINUX_KERNEL_SYMBOLS_VERMAGIC,
    .vermagic_length = OS_LINUX_KERNEL_SYMBOLS_VERMAGIC_LENGTH,
    .exports = 0,
    .export_count = 0,
    .kernel_symbol_crcs = os_linux_kernel_symbols,
    .kernel_symbol_crc_count = OS_LINUX_KERNEL_SYMBOLS_KERNEL_SYMBOL_CRC_COUNT,
    .module_image_sha256 = OS_LINUX_DRIVER_MODULE_SHA256_INITIALIZER,
    .module_symvers_sha256 =
        OS_LINUX_DRIVER_MODULE_SYMVERS_SHA256_INITIALIZER,
    .weak_absent_symbols = os_linux_driver_weak_absent_symbols,
    .weak_absent_symbol_count =
        OS_LINUX_DRIVER_WEAK_ABSENT_SYMBOL_COUNT,
    .kernel_percpu_size = OS_LINUX_KERNEL_SYMBOLS_KERNEL_PERCPU_SIZE,
    .kernel_page_offset_base =
        OS_LINUX_KERNEL_SYMBOLS_PAGE_OFFSET_BASE,
    .kernel_vmemmap_base = OS_LINUX_KERNEL_SYMBOLS_VMEMMAP_BASE,
    .kernel_struct_page_size =
        OS_LINUX_KERNEL_SYMBOLS_STRUCT_PAGE_SIZE,
    .kernel_struct_page_flags_offset =
        OS_LINUX_KERNEL_SYMBOLS_STRUCT_PAGE_FLAGS_OFFSET,
    .kernel_struct_page_mapcount_offset =
        OS_LINUX_KERNEL_SYMBOLS_STRUCT_PAGE_MAPCOUNT_OFFSET,
    .kernel_struct_page_refcount_offset =
        OS_LINUX_KERNEL_SYMBOLS_STRUCT_PAGE_REFCOUNT_OFFSET,
    .kernel_scatterlist_size =
        OS_LINUX_KERNEL_SYMBOLS_SCATTERLIST_SIZE,
    .kernel_sg_dma_length_offset =
        OS_LINUX_KERNEL_SYMBOLS_SG_DMA_LENGTH_OFFSET,
    .kernel_sg_chain_enabled =
        OS_LINUX_KERNEL_SYMBOLS_SG_CHAINING_ENABLED,
    .kernel_pci_layout = OS_LINUX_KERNEL_SYMBOLS_PCI_LAYOUT_INITIALIZER,
    .kernel_work_struct_size =
        OS_LINUX_KERNEL_SYMBOLS_WORK_STRUCT_SIZE,
    .kernel_work_struct_data_offset =
        OS_LINUX_KERNEL_SYMBOLS_WORK_STRUCT_DATA_OFFSET,
    .kernel_work_struct_func_offset =
        OS_LINUX_KERNEL_SYMBOLS_WORK_STRUCT_FUNC_OFFSET,
    .kernel_workqueue_nr_cpus =
        OS_LINUX_KERNEL_SYMBOLS_WORKQUEUE_NR_CPUS,
    .kernel_hz = OS_LINUX_KERNEL_SYMBOLS_KERNEL_HZ,
    .kernel_delayed_work_size = OS_LINUX_KERNEL_SYMBOLS_DELAYED_WORK_SIZE,
    .kernel_delayed_work_work_offset =
        OS_LINUX_KERNEL_SYMBOLS_DELAYED_WORK_WORK_OFFSET,
    .kernel_delayed_work_timer_offset =
        OS_LINUX_KERNEL_SYMBOLS_DELAYED_WORK_TIMER_OFFSET,
    .kernel_delayed_work_wq_offset =
        OS_LINUX_KERNEL_SYMBOLS_DELAYED_WORK_WQ_OFFSET,
    .kernel_delayed_work_cpu_offset =
        OS_LINUX_KERNEL_SYMBOLS_DELAYED_WORK_CPU_OFFSET,
    .kernel_timer_list_size = OS_LINUX_KERNEL_SYMBOLS_TIMER_LIST_SIZE,
    .kernel_timer_list_entry_offset =
        OS_LINUX_KERNEL_SYMBOLS_TIMER_LIST_ENTRY_OFFSET,
    .kernel_timer_list_expires_offset =
        OS_LINUX_KERNEL_SYMBOLS_TIMER_LIST_EXPIRES_OFFSET,
    .kernel_timer_list_function_offset =
        OS_LINUX_KERNEL_SYMBOLS_TIMER_LIST_FUNCTION_OFFSET,
    .kernel_timer_list_flags_offset =
        OS_LINUX_KERNEL_SYMBOLS_TIMER_LIST_FLAGS_OFFSET,
    .kernel_hlist_node_size = OS_LINUX_KERNEL_SYMBOLS_HLIST_NODE_SIZE,
    .kernel_hlist_node_next_offset =
        OS_LINUX_KERNEL_SYMBOLS_HLIST_NODE_NEXT_OFFSET,
    .kernel_hlist_node_pprev_offset =
        OS_LINUX_KERNEL_SYMBOLS_HLIST_NODE_PPREV_OFFSET,
    .kernel_ethtool_link_mode_mask_nbits =
        OS_LINUX_ETHTOOL_LINK_MODE_MASK_NBITS,
    .kernel_phys_base = DRIVER_COMPAT_LINUX_SYNTHETIC_PHYS_BASE,
#ifdef OS_LINUX_DRIVER_SKB_SIZE
    .kernel_skb_layout = {
        .skb_size = OS_LINUX_DRIVER_SKB_SIZE,
        .skb_next_offset = OS_LINUX_DRIVER_SKB_NEXT_OFFSET,
        .skb_dev_offset = OS_LINUX_DRIVER_SKB_DEV_OFFSET,
        .skb_sk_offset = OS_LINUX_DRIVER_SKB_SK_OFFSET,
        .skb_protocol_offset = OS_LINUX_DRIVER_SKB_PROTOCOL_OFFSET,
        .skb_mac_header_offset = OS_LINUX_DRIVER_SKB_MAC_HEADER_OFFSET,
        .skb_pkt_type_offset = OS_LINUX_DRIVER_SKB_PKT_TYPE_OFFSET,
        .skb_len_offset = OS_LINUX_DRIVER_SKB_LEN_OFFSET,
        .skb_data_len_offset = OS_LINUX_DRIVER_SKB_DATA_LEN_OFFSET,
        .skb_truesize_offset = OS_LINUX_DRIVER_SKB_TRUESIZE_OFFSET,
        .skb_tail_offset = OS_LINUX_DRIVER_SKB_TAIL_OFFSET,
        .skb_end_offset = OS_LINUX_DRIVER_SKB_END_OFFSET,
        .skb_head_offset = OS_LINUX_DRIVER_SKB_HEAD_OFFSET,
        .skb_data_offset = OS_LINUX_DRIVER_SKB_DATA_OFFSET,
        .skb_users_offset = OS_LINUX_DRIVER_SKB_USERS_OFFSET,
        .skb_destructor_offset = OS_LINUX_DRIVER_SKB_DESTRUCTOR_OFFSET,
        .skb_refdst_offset = OS_LINUX_DRIVER_SKB_REFDST_OFFSET,
        .skb_nfct_offset = OS_LINUX_DRIVER_SKB_NFCT_OFFSET,
        .skb_active_extensions_offset =
            OS_LINUX_DRIVER_SKB_ACTIVE_EXTENSIONS_OFFSET,
        .skb_cloned_flags_offset =
            OS_LINUX_DRIVER_SKB_CLONED_FLAGS_OFFSET,
        .shared_info_size = OS_LINUX_DRIVER_SKB_SHARED_INFO_SIZE,
        .shared_info_flags_offset =
            OS_LINUX_DRIVER_SKB_SHARED_INFO_FLAGS_OFFSET,
        .shared_info_nr_frags_offset =
            OS_LINUX_DRIVER_SKB_SHARED_INFO_NR_FRAGS_OFFSET,
        .shared_info_frag_list_offset =
            OS_LINUX_DRIVER_SKB_SHARED_INFO_FRAG_LIST_OFFSET,
        .shared_info_dataref_offset =
            OS_LINUX_DRIVER_SKB_SHARED_INFO_DATAREF_OFFSET,
        .shared_info_destructor_arg_offset =
            OS_LINUX_DRIVER_SKB_SHARED_INFO_DESTRUCTOR_ARG_OFFSET,
        .shared_info_frags_offset =
            OS_LINUX_DRIVER_SKB_SHARED_INFO_FRAGS_OFFSET,
        .skb_frag_size = OS_LINUX_DRIVER_SKB_FRAG_SIZE,
        .skb_frag_page_offset = OS_LINUX_DRIVER_SKB_FRAG_PAGE_OFFSET,
        .skb_frag_len_offset = OS_LINUX_DRIVER_SKB_FRAG_LEN_OFFSET,
        .skb_frag_offset_offset = OS_LINUX_DRIVER_SKB_FRAG_OFFSET_OFFSET,
        .max_skb_frags = OS_LINUX_DRIVER_MAX_SKB_FRAGS,
        .skb_napi_id_offset = OS_LINUX_DRIVER_SKB_NAPI_ID_OFFSET,
        .napi_size = OS_LINUX_DRIVER_NAPI_SIZE,
        .napi_dev_offset = OS_LINUX_DRIVER_NAPI_DEV_OFFSET,
        .net_device_size = OS_LINUX_DRIVER_NET_DEVICE_SIZE,
        .net_device_dev_offset = OS_LINUX_DRIVER_NET_DEVICE_DEV_OFFSET,
        .net_device_phydev_offset = OS_LINUX_DRIVER_NET_DEVICE_PHYDEV_OFFSET,
        .net_device_dev_addr_offset =
            OS_LINUX_DRIVER_NET_DEVICE_DEV_ADDR_OFFSET,
        .net_device_dev_addr_shadow_offset =
            OS_LINUX_DRIVER_NET_DEVICE_DEV_ADDR_SHADOW_OFFSET,
        .net_device_dev_addrs_offset =
            OS_LINUX_DRIVER_NET_DEVICE_DEV_ADDRS_OFFSET,
        .net_device_broadcast_offset =
            OS_LINUX_DRIVER_NET_DEVICE_BROADCAST_OFFSET,
        .net_device_addr_len_offset =
            OS_LINUX_DRIVER_NET_DEVICE_ADDR_LEN_OFFSET,
        .netdev_hw_addr_size = OS_LINUX_DRIVER_NETDEV_HW_ADDR_SIZE,
        .netdev_hw_addr_node_offset =
            OS_LINUX_DRIVER_NETDEV_HW_ADDR_NODE_OFFSET,
        .netdev_hw_addr_list_offset =
            OS_LINUX_DRIVER_NETDEV_HW_ADDR_LIST_OFFSET,
        .netdev_hw_addr_addr_offset =
            OS_LINUX_DRIVER_NETDEV_HW_ADDR_ADDR_OFFSET,
        .netdev_hw_addr_addr_size =
            OS_LINUX_DRIVER_NETDEV_HW_ADDR_ADDR_SIZE,
        .netdev_hw_addr_type_offset =
            OS_LINUX_DRIVER_NETDEV_HW_ADDR_TYPE_OFFSET,
        .netdev_hw_addr_refcount_offset =
            OS_LINUX_DRIVER_NETDEV_HW_ADDR_REFCOUNT_OFFSET,
        .netdev_hw_addr_list_size =
            OS_LINUX_DRIVER_NETDEV_HW_ADDR_LIST_SIZE,
        .netdev_hw_addr_list_count_offset =
            OS_LINUX_DRIVER_NETDEV_HW_ADDR_LIST_COUNT_OFFSET,
        .netdev_hw_addr_list_tree_offset =
            OS_LINUX_DRIVER_NETDEV_HW_ADDR_LIST_TREE_OFFSET,
        .rb_node_size = OS_LINUX_DRIVER_RB_NODE_SIZE,
        .rb_node_parent_color_offset =
            OS_LINUX_DRIVER_RB_NODE_PARENT_COLOR_OFFSET,
        .rb_node_right_offset = OS_LINUX_DRIVER_RB_NODE_RIGHT_OFFSET,
        .rb_node_left_offset = OS_LINUX_DRIVER_RB_NODE_LEFT_OFFSET,
        .net_skb_pad = OS_LINUX_DRIVER_NET_SKB_PAD,
        .net_ip_align = OS_LINUX_DRIVER_NET_IP_ALIGN,
        .l1_cache_bytes = OS_LINUX_DRIVER_L1_CACHE_BYTES,
    },
#endif
#ifdef OS_LINUX_DRIVER_DQL_SIZE
    .kernel_dql_layout = {
        .size = OS_LINUX_DRIVER_DQL_SIZE,
        .num_queued_offset = OS_LINUX_DRIVER_DQL_NUM_QUEUED_OFFSET,
        .adj_limit_offset = OS_LINUX_DRIVER_DQL_ADJ_LIMIT_OFFSET,
        .last_obj_cnt_offset = OS_LINUX_DRIVER_DQL_LAST_OBJ_CNT_OFFSET,
        .limit_offset = OS_LINUX_DRIVER_DQL_LIMIT_OFFSET,
        .num_completed_offset = OS_LINUX_DRIVER_DQL_NUM_COMPLETED_OFFSET,
        .prev_ovlimit_offset = OS_LINUX_DRIVER_DQL_PREV_OVLIMIT_OFFSET,
        .prev_num_queued_offset =
            OS_LINUX_DRIVER_DQL_PREV_NUM_QUEUED_OFFSET,
        .prev_last_obj_cnt_offset =
            OS_LINUX_DRIVER_DQL_PREV_LAST_OBJ_CNT_OFFSET,
        .lowest_slack_offset = OS_LINUX_DRIVER_DQL_LOWEST_SLACK_OFFSET,
        .slack_start_time_offset =
            OS_LINUX_DRIVER_DQL_SLACK_START_TIME_OFFSET,
        .max_limit_offset = OS_LINUX_DRIVER_DQL_MAX_LIMIT_OFFSET,
        .min_limit_offset = OS_LINUX_DRIVER_DQL_MIN_LIMIT_OFFSET,
        .slack_hold_time_offset =
            OS_LINUX_DRIVER_DQL_SLACK_HOLD_TIME_OFFSET,
    },
#endif
#ifdef OS_LINUX_DRIVER_QDISC_SIZE
    .kernel_qdisc_layout = {
        .qdisc_size = OS_LINUX_DRIVER_QDISC_SIZE,
        .qdisc_state_offset = OS_LINUX_DRIVER_QDISC_STATE_OFFSET,
        .qdisc_next_sched_offset = OS_LINUX_DRIVER_QDISC_NEXT_SCHED_OFFSET,
        .qdisc_dequeue_offset = OS_LINUX_DRIVER_QDISC_DEQUEUE_OFFSET,
        .netdev_queue_size = OS_LINUX_DRIVER_QDISC_NETDEV_QUEUE_SIZE,
        .netdev_queue_state_offset =
            OS_LINUX_DRIVER_QDISC_NETDEV_QUEUE_STATE_OFFSET,
        .netdev_queue_qdisc_offset =
            OS_LINUX_DRIVER_QDISC_NETDEV_QUEUE_QDISC_OFFSET,
        .qdisc_scheduled_bit = OS_LINUX_DRIVER_QDISC_SCHEDULED_BIT,
        .xmit_stopped_mask = OS_LINUX_DRIVER_QDISC_XMIT_STOPPED_MASK,
    },
#endif
#ifdef OS_LINUX_DRIVER_NAPI_STATE_SCHED_MASK
    .kernel_napi_layout = {
        .napi_size = OS_LINUX_DRIVER_NAPI_SIZE,
        .napi_poll_list_offset = OS_LINUX_DRIVER_NAPI_POLL_LIST_OFFSET,
        .napi_state_offset = OS_LINUX_DRIVER_NAPI_STATE_OFFSET,
        .napi_defer_hard_irqs_count_offset =
            OS_LINUX_DRIVER_NAPI_DEFER_HARD_IRQS_OFFSET,
        .napi_gro_bitmask_offset = OS_LINUX_DRIVER_NAPI_GRO_BITMASK_OFFSET,
        .napi_list_owner_offset = OS_LINUX_DRIVER_NAPI_LIST_OWNER_OFFSET,
        .napi_dev_offset = OS_LINUX_DRIVER_NAPI_DEV_OFFSET,
        .napi_rx_list_offset = OS_LINUX_DRIVER_NAPI_RX_LIST_OFFSET,
        .napi_rx_count_offset = OS_LINUX_DRIVER_NAPI_RX_COUNT_OFFSET,
        .napi_skb_offset = OS_LINUX_DRIVER_NAPI_SKB_OFFSET,
        .napi_id_offset = OS_LINUX_DRIVER_NAPI_NAPI_ID_OFFSET,
        .gro_max_head = OS_LINUX_DRIVER_GRO_MAX_HEAD,
        .net_device_size = OS_LINUX_DRIVER_NET_DEVICE_SIZE,
        .net_device_state_offset = OS_LINUX_DRIVER_NET_DEVICE_STATE_OFFSET,
        .net_device_carrier_up_count_offset =
            OS_LINUX_DRIVER_NET_DEVICE_CARRIER_UP_COUNT_OFFSET,
        .net_device_carrier_down_count_offset =
            OS_LINUX_DRIVER_NET_DEVICE_CARRIER_DOWN_COUNT_OFFSET,
        .net_device_napi_defer_hard_irqs_offset =
            OS_LINUX_DRIVER_NET_DEVICE_NAPI_DEFER_HARD_IRQS_OFFSET,
        .net_device_gro_flush_timeout_offset =
            OS_LINUX_DRIVER_NET_DEVICE_GRO_FLUSH_TIMEOUT_OFFSET,
        .state_sched_mask = OS_LINUX_DRIVER_NAPI_STATE_SCHED_MASK,
        .state_missed_mask = OS_LINUX_DRIVER_NAPI_STATE_MISSED_MASK,
        .state_early_return_mask =
            OS_LINUX_DRIVER_NAPI_STATE_EARLY_RETURN_MASK,
        .state_clear_mask = OS_LINUX_DRIVER_NAPI_STATE_CLEAR_MASK,
    },
#endif
};

__attribute__((weak)) const driver_compat_linux_shim_export_t *
driver_compat_linux_profile_exports(uint32_t *count_out) {
    if (count_out) *count_out = 0;
    return 0;
}

static __attribute__((noreturn)) void runner_exit(uint64_t status) {
    if (runner_context.irq_prebound) {
        (void)syscall1(SYS_IRQ_UNBIND, runner_context.irq_cap_handle);
        runner_context.irq_prebound = 0U;
    }
    if (runner_unmap_firmware_blobs() != 0 && status == 0U) status = 20U;
    if (runner_unmap_module_image() != 0 && status == 0U) status = 24U;
    if (runner_destroy_native_cache() != 0) status = 19U;
    if (runner_unmap_guest_memory() != 0 && status == 0U) status = 21U;
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)(uintptr_t)"driver-compat runner exit status",
                   status);
    (void)syscall1(SYS_THREAD_EXIT, status);
    for (;;) (void)syscall1(SYS_YIELD, 0);
}

static uint64_t runner_deadline_after_ticks(uint64_t interval_ticks) {
    uint64_t now = syscall1(SYS_CLOCK_TICKS, 0U);
    return now > UINT64_MAX - interval_ticks
        ? UINT64_MAX
        : now + interval_ticks;
}

static int runner_deadline_expired(uint64_t deadline_ticks) {
    return syscall1(SYS_CLOCK_TICKS, 0U) >= deadline_ticks;
}

static int runner_run_irq_callback(uint32_t handler_offset,
                                   uint32_t linux_irq_number,
                                   uint64_t dev_id,
                                   uint64_t *callback_result_out) {
    uint64_t arguments[6] = {0};
    uint64_t deadline_ticks = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_IRQ_CALLBACK_MAX_TICKS);
    int status = -1;
    if (!handler_offset || !callback_result_out ||
        runner_context.irq_dispatch_depth != 0U)
        return -1;
    runner_context.irq_dispatch_depth = 1U;
    runner_context.irq_dispatch_number = linux_irq_number;
    arguments[0] = linux_irq_number;
    arguments[1] = dev_id;
    if (driver_compat_linux_module_invoke_callback(
            runner_active_module, handler_offset, arguments,
            DRIVER_COMPAT_RUNNER_FUEL) != 0)
        goto out;
    if (driver_compat_x64_set_virtual_irq_enabled(
            runner_active_guest,
            (int)runner_context.virtual_irq_enabled) != 0)
        goto out;
    for (;;) {
        if (runner_deadline_expired(deadline_ticks)) goto out;
        driver_compat_linux_module_step_result_t result =
            runner_module_step();
        if (runner_deadline_expired(deadline_ticks)) goto out;
        if (result == DRIVER_COMPAT_LINUX_MODULE_STEP_CALLBACK_COMPLETE)
            break;
        if (result == DRIVER_COMPAT_LINUX_MODULE_STEP_FAILED ||
            result == DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR)
            goto out;
        (void)syscall1(SYS_YIELD, 0);
    }
    status = driver_compat_linux_module_take_callback_result(
        runner_active_module, callback_result_out);
out:
    runner_context.irq_dispatch_depth = 0U;
    runner_context.irq_dispatch_number = 0U;
    return status;
}

static int runner_locks_quiescent(void);

/* Work callbacks share the same serialized guest and fuel/deadline limits as
 * IRQ callbacks. Only offsets already verified by the ELF loader are invoked. */
static int runner_service_one_deferred(uint32_t timer) {
    uint64_t work_address = 0;
    uint64_t callback_result = 0;
    uint64_t arguments[6] = {0};
    uint64_t deadline_ticks;
    uint32_t callback_entry = 0;
    int take_result = timer
        ? driver_compat_linux_shim_take_timer_at(
            &binding, runner_active_guest, syscall1(SYS_CLOCK_TICKS, 0U),
            &work_address, &callback_entry)
        : driver_compat_linux_shim_take_work(
            &binding, runner_active_guest, &work_address, &callback_entry);
    if (take_result <= 0) return take_result;

    deadline_ticks = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_WORK_CALLBACK_MAX_TICKS);
    arguments[0] = work_address;
    runner_context.callback_active = 1U;
    runner_context.virtual_irq_enabled = 1U;
    if (driver_compat_linux_module_invoke_callback(
            runner_active_module, callback_entry, arguments,
            DRIVER_COMPAT_RUNNER_FUEL) != 0 ||
        driver_compat_x64_set_virtual_irq_enabled(
            runner_active_guest, 1) != 0) {
        runner_context.callback_active = 0U;
        return -1;
    }
    for (;;) {
        if (runner_deadline_expired(deadline_ticks)) {
            runner_context.callback_active = 0U;
            return -1;
        }
        driver_compat_linux_module_step_result_t result =
            runner_module_step();
        if (runner_deadline_expired(deadline_ticks)) {
            runner_context.callback_active = 0U;
            return -1;
        }
        if (result == DRIVER_COMPAT_LINUX_MODULE_STEP_CALLBACK_COMPLETE)
            break;
        if (result == DRIVER_COMPAT_LINUX_MODULE_STEP_FAILED ||
            result == DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR) {
            runner_context.callback_active = 0U;
            return -1;
        }
        (void)syscall1(SYS_YIELD, 0);
    }
    int take_callback_result = driver_compat_linux_module_take_callback_result(
        runner_active_module, &callback_result);
    if (take_callback_result != 0) {
        runner_context.callback_active = 0U;
        return -1;
    }
    if (!runner_locks_quiescent()) {
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"work locks not quiescent");
        runner_context.callback_active = 0U;
        return -1;
    }
    if (runner_context.virtual_irq_enabled != 1U) {
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"work virtual irq not enabled");
        runner_context.callback_active = 0U;
        return -1;
    }
    int complete_result = timer
        ? driver_compat_linux_shim_complete_timer(
            &binding, runner_active_guest, work_address)
        : driver_compat_linux_shim_complete_work(
            &binding, runner_active_guest, work_address);
    if (complete_result != 0) {
        runner_context.callback_active = 0U;
        return -1;
    }
    runner_context.callback_active = 0U;
    return 1;
}

static int runner_service_one_work(void) {
    /* Delayed-work timers are tracked as delayed work items, not as ordinary
     * timer_list entries. The guest may be idle between callbacks, so the
     * active loop must mature expired delayed work before taking a work item;
     * otherwise service_timers() only runs when some other event steps the
     * guest and a timer-only driver never wakes. */
    if (driver_compat_linux_shim_service_timers(
            &binding, runner_active_guest) != 0)
        return -1;
    int timer = runner_service_one_deferred(1U);
    if (timer < 0) return timer;
    int work = runner_service_one_deferred(0U);
    return work < 0 ? work : (timer || work);
}

/* A module without a network profile has an all-zero NAPI layout. Do not
 * treat that as a NAPI error: a non-network module must still be able to run
 * and unload when the runner has no NAPI work to service. A partially
 * populated layout remains non-empty and fails closed in the shim layer. */
static int runner_napi_layout_is_empty(
    const driver_compat_linux_napi_layout_t *layout) {
    const uint8_t *bytes = (const uint8_t *)layout;
    for (size_t i = 0; i < sizeof(*layout); ++i)
        if (bytes[i]) return 0;
    return 1;
}

/* Linux queues __napi_schedule() for softirq processing. This single-runner
 * subset invokes one verified NAPI callback only after the IRQ callback has
 * returned, serializes it through the module callback API, and requeues a
 * full-budget poll exactly as the kernel does. */
static int runner_service_one_napi(void) {
    uint64_t napi_address = 0U, callback_result = 0U;
    uint64_t arguments[6] = {0};
    uint64_t deadline_ticks;
    uint32_t poll_entry = 0U, budget = 0U;
    if (runner_napi_layout_is_empty(&runner_context.guest_napi_layout))
        return 0;
    int take_result = driver_compat_linux_shim_take_napi(
        &binding, runner_active_guest, &napi_address, &poll_entry, &budget);
    if (take_result <= 0) return take_result;
    if (!napi_address || !poll_entry || !budget || budget > 64U)
        return -1;
    deadline_ticks = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_WORK_CALLBACK_MAX_TICKS);
    arguments[0] = napi_address;
    arguments[1] = budget;
    runner_context.callback_active = 1U;
    runner_context.virtual_irq_enabled = 1U;
    if (driver_compat_linux_module_invoke_callback(
            runner_active_module, poll_entry, arguments,
            DRIVER_COMPAT_RUNNER_FUEL) != 0 ||
        driver_compat_x64_set_virtual_irq_enabled(
            runner_active_guest, 1) != 0) {
        runner_context.callback_active = 0U;
        return -1;
    }
    for (;;) {
        if (runner_deadline_expired(deadline_ticks)) {
            runner_context.callback_active = 0U;
            return -1;
        }
        driver_compat_linux_module_step_result_t result = runner_module_step();
        if (runner_deadline_expired(deadline_ticks)) {
            runner_context.callback_active = 0U;
            return -1;
        }
        if (result == DRIVER_COMPAT_LINUX_MODULE_STEP_CALLBACK_COMPLETE)
            break;
        if (result == DRIVER_COMPAT_LINUX_MODULE_STEP_FAILED ||
            result == DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR) {
            runner_context.callback_active = 0U;
            return -1;
        }
        (void)syscall1(SYS_YIELD, 0);
    }
    int take_callback_result =
        driver_compat_linux_module_take_callback_result(
            runner_active_module, &callback_result);
    if (take_callback_result != 0) {
        runner_context.callback_active = 0U;
        return -1;
    }
    if (callback_result > budget) {
        runner_context.callback_active = 0U;
        return -1;
    }
    if (!runner_locks_quiescent()) {
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"napi locks not quiescent");
        runner_context.callback_active = 0U;
        return -1;
    }
    if (runner_context.virtual_irq_enabled != 1U) {
        runner_context.callback_active = 0U;
        return -1;
    }
    int complete_result = driver_compat_linux_shim_complete_napi(
        &binding, runner_active_guest, napi_address,
        (uint32_t)callback_result);
    if (complete_result != 0) {
        runner_context.callback_active = 0U;
        return -1;
    }
    runner_context.callback_active = 0U;
    return 1;
}

static int runner_drain_napi_before_stop(void) {
    uint64_t deadline_ticks = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_LIFECYCLE_MAX_TICKS);
    for (;;) {
        if (runner_deadline_expired(deadline_ticks)) return -1;
        int result = runner_service_one_napi();
        if (result < 0) return -1;
        if (result == 0) return 0;
    }
}

static int runner_drain_work_before_stop(void) {
    uint64_t deadline_ticks = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_LIFECYCLE_MAX_TICKS);
    for (;;) {
        if (runner_deadline_expired(deadline_ticks)) return -1;
        int result = runner_service_one_work();
        if (result < 0) return -1;
        if (result == 0) return 0;
    }
}

/* Process one already-received authorized IRQ event. A threaded handler runs
 * serially after its primary handler; acknowledgement waits until both
 * callbacks finish. Used both by the private IRQ endpoint poller and by the
 * shared service-endpoint poller that also carries control/admin events. */
static int runner_process_irq_event(
    const ipc_msg_t *event, uint32_t irq_cap_handle,
    uint32_t linux_irq_number, uint32_t handler_offset,
    uint32_t thread_handler_offset, uint64_t dev_id,
    uint32_t *vector_callback_active) {
    uint64_t primary_result = 2U; /* IRQ_WAKE_THREAD for a default primary. */
    uint64_t thread_result = 0;
    if (!event || event->data[0] != 0 || event->data[1] != 0 ||
        event->data[2] != OS_ABI_IRQ_EVENT_TAG || event->cap_handle != -1 ||
        event->cap_rights || event->cap_flags || event->reserved ||
        event->sender_group_id)
        return -1;
    
    runner_context.callback_active = 1;
    if (vector_callback_active) *vector_callback_active = 1U;
    if (handler_offset) {
        runner_context.virtual_irq_enabled = 0U;
        if (runner_run_irq_callback(handler_offset, linux_irq_number,
                                    dev_id, &primary_result) != 0 ||
            !runner_locks_quiescent() ||
            runner_context.virtual_irq_enabled != 0U) {
            runner_context.callback_active = 0;
            if (vector_callback_active) *vector_callback_active = 0U;
            return -1;
        }
    }
        if (primary_result > 2U ||
        (primary_result == 2U && !thread_handler_offset)) {
        runner_context.callback_active = 0;
        if (vector_callback_active) *vector_callback_active = 0U;
        return -1;
    }
    if (primary_result == 2U) {
        runner_context.virtual_irq_enabled = 1U;
        if (runner_run_irq_callback(thread_handler_offset,
                                    linux_irq_number, dev_id,
                                    &thread_result) != 0 ||
            thread_result > 1U || !runner_locks_quiescent() ||
            runner_context.virtual_irq_enabled != 1U) {
            runner_context.callback_active = 0;
            if (vector_callback_active) *vector_callback_active = 0U;
            return -1;
        }
    }
    runner_context.callback_active = 0;
    if (vector_callback_active) *vector_callback_active = 0U;
    runner_context.virtual_irq_enabled = 1U;
    if ((int64_t)syscall1(SYS_IRQ_ACK, irq_cap_handle) != 0)
        return -1;
    return 1;
}

/* Consume one authorized IRQ vector from its private endpoint. */
static int runner_service_irq_vector(
    uint32_t irq_cap_handle, int32_t endpoint_cap_handle,
    uint32_t linux_irq_number, uint32_t handler_offset,
    uint32_t thread_handler_offset, uint64_t dev_id,
    uint32_t *vector_callback_active) {
    ipc_msg_t event = {0};
    int64_t receive_result;

    if (endpoint_cap_handle < 0 || irq_cap_handle >= CAP_HANDLE_LIMIT ||
        !runner_context.virtual_irq_enabled)
        return 0;
    event.cap_handle = -1;
    receive_result = (int64_t)syscall2(
        SYS_EP_TRY_RECV, (uint32_t)endpoint_cap_handle,
        (uint64_t)(uintptr_t)&event);
    if (receive_result == -2) return 0;
    if (receive_result != 0) return -1;
    return runner_process_irq_event(
        &event, irq_cap_handle, linux_irq_number, handler_offset,
        thread_handler_offset, dev_id, vector_callback_active);
}

static int runner_primary_irq_shared(void) {
    return runner_context.service_endpoint_cap_handle < CAP_HANDLE_LIMIT &&
           runner_context.endpoint_cap_handle >= 0 &&
           (uint32_t)runner_context.endpoint_cap_handle ==
               runner_context.service_endpoint_cap_handle;
}

static int runner_service_irq(void) {
    const uint32_t slots = DRIVER_COMPAT_LINUX_IRQ_VECTOR_MAX + 1U;
    uint32_t dynamic_count = runner_context.pci_irq_vector_count;
    if (!runner_context.virtual_irq_enabled)
        return 0;
    if (dynamic_count > DRIVER_COMPAT_LINUX_IRQ_VECTOR_MAX)
        return -1;
    if (runner_context.pci_irq_vector_mode ==
        DRIVER_COMPAT_LINUX_PCI_IRQ_MODE_INTX) {
        if (dynamic_count != 1U) return -1;
        dynamic_count = 0U;
    } else if (runner_context.pci_irq_vector_mode ==
               DRIVER_COMPAT_LINUX_PCI_IRQ_MODE_NONE) {
        if (dynamic_count) return -1;
    } else if (runner_context.pci_irq_vector_mode !=
                   DRIVER_COMPAT_LINUX_PCI_IRQ_MODE_MSI &&
               runner_context.pci_irq_vector_mode !=
                   DRIVER_COMPAT_LINUX_PCI_IRQ_MODE_MSIX) {
        return runner_context.virtual_irq_enabled ? -1 : 0;
    }
    for (uint32_t attempt = 0; attempt < slots; ++attempt) {
        uint32_t slot = (runner_irq_poll_cursor + attempt) % slots;
        int result = 0;
        if (slot == 0U) {
            if (!runner_context.registered || runner_primary_irq_shared())
                continue;
            result = runner_service_irq_vector(
                runner_context.irq_cap_handle,
                runner_context.endpoint_cap_handle,
                runner_context.linux_irq_number,
                runner_context.handler_offset,
                runner_context.thread_handler_offset,
                runner_context.dev_id, 0);
        } else {
            uint32_t index = slot - 1U;
            if (index >= dynamic_count) continue;
            driver_compat_linux_irq_vector_t *vector =
                &runner_context.pci_irq_vectors[index];
            if (vector->allocated != 1U || vector->reserved ||
                vector->registered > 1U || vector->callback_active > 1U ||
                vector->irq_cap_handle >= CAP_HANDLE_LIMIT ||
                vector->linux_irq_number <
                    DRIVER_COMPAT_LINUX_IRQ_NUMBER_BASE ||
                vector->linux_irq_number >=
                    DRIVER_COMPAT_LINUX_IRQ_NUMBER_BASE +
                        DRIVER_COMPAT_LINUX_IRQ_VECTOR_MAX ||
                vector->endpoint_cap_handle < -1)
                return -1;
            if (!vector->registered) continue;
            result = runner_service_irq_vector(
                vector->irq_cap_handle, vector->endpoint_cap_handle,
                vector->linux_irq_number, vector->handler_offset,
                vector->thread_handler_offset, vector->dev_id,
                &vector->callback_active);
        }
        if (result < 0) return -1;
        if (result > 0) {
            runner_irq_poll_cursor = (slot + 1U) % slots;
            return 1;
        }
    }
    runner_irq_poll_cursor = (runner_irq_poll_cursor + 1U) % slots;
    return 0;
}

static int runner_invoke_netdev_admin_callback(uint32_t up) {
    driver_compat_linux_netdev_bridge_t *bridge =
        &runner_context.netdev_bridge;
    driver_compat_x64_instance_t *guest = runner_active_guest;
    uint64_t netdev, ops = 0U, entry = 0U, callback_result = UINT64_MAX;
    uint64_t arguments[6] = {0};
    uint64_t deadline_ticks;
    if (!guest || !runner_active_module || up > 1U ||
        bridge->state != DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REGISTERED ||
        !(netdev = bridge->netdev_identity) || (netdev & 7U) ||
        driver_compat_x64_guest_copy_from(
            guest, netdev + 8U, &ops, sizeof(ops)) != 0 ||
        !ops || (ops & 7U) ||
        ops > UINT64_MAX - (up ? 16U : 24U) ||
        driver_compat_x64_guest_copy_from(
            guest, ops + (up ? 16U : 24U), &entry, sizeof(entry)) != 0 ||
        !entry || entry > UINT32_MAX ||
        !driver_compat_x64_is_verified_entry(guest, entry) ||
        (guest->hostcall_count && entry >= guest->hostcall_thunk_start)) {
        (void)syscall1(SYS_DEBUG_LOG,
            (uint64_t)"driver-compat: invalid netdev admin callback");
        return -1;
    }

    arguments[0] = netdev;
    deadline_ticks = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_LIFECYCLE_MAX_TICKS);
    runner_context.callback_active = 1U;
    runner_context.virtual_irq_enabled = 1U;
    if (driver_compat_linux_module_invoke_callback(
            runner_active_module, (uint32_t)entry, arguments,
            DRIVER_COMPAT_RUNNER_FUEL) != 0 ||
        driver_compat_x64_set_virtual_irq_enabled(guest, 1) != 0) {
        (void)syscall1(SYS_DEBUG_LOG,
            (uint64_t)"driver-compat: netdev admin callback start failed");
        runner_context.callback_active = 0U;
        return -1;
    }
    for (;;) {
        if (runner_deadline_expired(deadline_ticks)) {
            (void)syscall1(SYS_DEBUG_LOG,
                (uint64_t)"driver-compat: netdev admin callback timed out");
            (void)syscall2(SYS_DEBUG_U64,
                (uint64_t)"netdev admin guest RIP", guest->rip);
            runner_context.callback_active = 0U;
            return -1;
        }
        driver_compat_linux_module_step_result_t step = runner_module_step();
        if (runner_deadline_expired(deadline_ticks)) {
            (void)syscall1(SYS_DEBUG_LOG,
                (uint64_t)"driver-compat: netdev admin callback timed out");
            (void)syscall2(SYS_DEBUG_U64,
                (uint64_t)"netdev admin guest RIP", guest->rip);
            runner_context.callback_active = 0U;
            return -1;
        }
        if (step == DRIVER_COMPAT_LINUX_MODULE_STEP_CALLBACK_COMPLETE) break;
        if (step == DRIVER_COMPAT_LINUX_MODULE_STEP_FAILED ||
            step == DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR) {
            (void)syscall1(SYS_DEBUG_LOG,
                (uint64_t)"driver-compat: netdev admin callback execution failed");
            runner_context.callback_active = 0U;
            return -1;
        }
        (void)syscall1(SYS_YIELD, 0U);
    }
    int result = driver_compat_linux_module_take_callback_result(
        runner_active_module, &callback_result);
    runner_context.callback_active = 0U;
    if (result != 0 || callback_result != 0U) {
        (void)syscall1(SYS_DEBUG_LOG,
            (uint64_t)"driver-compat: netdev admin callback result failed");
        return -1;
    }
    if (!runner_locks_quiescent() || runner_context.virtual_irq_enabled != 1U) {
        (void)syscall1(SYS_DEBUG_LOG,
            (uint64_t)"driver-compat: netdev admin callback not quiescent");
        return -1;
    }
    return 0;
}

/* Linux ndo_start_xmit(struct sk_buff *skb, struct net_device *dev) for the
 * one registered guest net_device. The skb was built by the shim layer from an
 * OS TX frame and is owned by the guest after a successful callback. Return 0
 * on success, 1 for NETDEV_TX_BUSY, and -1 on a rejected/unsupported path. */
static int runner_invoke_netdev_tx_callback(uint64_t skb) {
    driver_compat_linux_netdev_bridge_t *bridge =
        &runner_context.netdev_bridge;
    driver_compat_x64_instance_t *guest = runner_active_guest;
    uint64_t netdev, ops = 0U, entry = 0U, callback_result = UINT64_MAX;
    uint64_t arguments[6] = {0};
    uint64_t deadline_ticks;
    if (!guest || !runner_active_module || !skb ||
        bridge->state != DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REGISTERED ||
        bridge->admin_state != OS_NETDEV_ADMIN_UP ||
        !(netdev = bridge->netdev_identity) || (netdev & 7U) ||
        driver_compat_x64_guest_copy_from(
            guest, netdev + 8U, &ops, sizeof(ops)) != 0 ||
        !ops || (ops & 7U) || ops > UINT64_MAX - 32U ||
        driver_compat_x64_guest_copy_from(
            guest, ops + 32U, &entry, sizeof(entry)) != 0 ||
        !entry || entry > UINT32_MAX ||
        !driver_compat_x64_is_verified_entry(guest, entry) ||
        (guest->hostcall_count && entry >= guest->hostcall_thunk_start)) {
                                return -1;
    }

    arguments[0] = skb;
    arguments[1] = netdev;
    deadline_ticks = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_NETDEV_TX_MAX_TICKS);
    runner_context.callback_active = 1U;
    runner_context.virtual_irq_enabled = 1U;
    if (driver_compat_linux_module_invoke_callback(
            runner_active_module, (uint32_t)entry, arguments,
            DRIVER_COMPAT_RUNNER_FUEL) != 0 ||
        driver_compat_x64_set_virtual_irq_enabled(guest, 1) != 0) {
        runner_context.callback_active = 0U;
        return -1;
    }
    for (;;) {
        if (runner_deadline_expired(deadline_ticks)) {
            runner_context.callback_active = 0U;
            return -1;
        }
        driver_compat_linux_module_step_result_t step = runner_module_step();
        if (runner_deadline_expired(deadline_ticks)) {
            runner_context.callback_active = 0U;
            return -1;
        }
        if (step == DRIVER_COMPAT_LINUX_MODULE_STEP_CALLBACK_COMPLETE) break;
        if (step == DRIVER_COMPAT_LINUX_MODULE_STEP_FAILED ||
            step == DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR) {
                                    runner_context.callback_active = 0U;
            return -1;
        }
        (void)syscall1(SYS_YIELD, 0U);
    }
    int result = driver_compat_linux_module_take_callback_result(
        runner_active_module, &callback_result);
    runner_context.callback_active = 0U;
    if (result != 0 || !runner_locks_quiescent() ||
        runner_context.virtual_irq_enabled != 1U)
        return -1;
    int32_t tx_result = (int32_t)(uint32_t)callback_result;
    if (tx_result == 0) return 0;       /* NETDEV_TX_OK */
    if (tx_result == 16) return 1;      /* NETDEV_TX_BUSY */
    return -1;
}

/* Service OS-to-driver network transmit frames. TX notifications arrive on
 * the netdev bridge's data endpoint; frames are dequeued from the kernel's
 * bounded queue and handed to the guest ndo_start_xmit callback. */
static int runner_service_netdev_tx(void) {
    driver_compat_linux_netdev_bridge_t *bridge =
        &runner_context.netdev_bridge;
    int handled = 0;
    if (!runner_active_guest || !runner_active_module ||
        bridge->state != DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REGISTERED ||
        bridge->admin_state != OS_NETDEV_ADMIN_UP ||
        bridge->endpoint_cap_handle < 0 ||
        (uint32_t)bridge->endpoint_cap_handle >= CAP_HANDLE_LIMIT ||
        bridge->assigned_device_cap_handle >= CAP_HANDLE_LIMIT)
        return 0;

    /* Drain notifications first so the endpoint's bounded async queue never
     * blocks future TX submissions. */
    for (uint32_t i = 0; i < OS_NETDEV_TX_QUEUE_DEPTH; ++i) {
        ipc_msg_t event = {0};
        event.cap_handle = -1;
        int64_t receive_result = (int64_t)syscall2(
            SYS_EP_TRY_RECV, (uint32_t)bridge->endpoint_cap_handle,
            (uint64_t)(uintptr_t)&event);
        if (receive_result == -2) break;
        if (receive_result != 0 ||
            event.label != OS_NETDEV_TX_EVENT_LABEL ||
            !event.data[0] ||
            event.data[1] < OS_NETDEV_ETHERNET_MIN_FRAME ||
            event.data[1] > OS_NETDEV_ETHERNET_MAX_FRAME ||
            event.cap_handle != -1 || event.cap_rights ||
            event.cap_flags || event.reserved || event.sender_group_id) {
                                                return -1;
        }
        handled = 1;
    }

    /* Dequeue even when no notification is pending: endpoint notification
     * delivery is best-effort while the kernel TX ring remains authoritative. */
    for (uint32_t i = 0; i < OS_NETDEV_TX_QUEUE_DEPTH; ++i) {
        uint64_t sequence = 0U;
        int64_t dequeue_result = (int64_t)syscall5(
            SYS_NETDEV_TX_DEQUEUE, bridge->assigned_device_cap_handle,
            (uint32_t)bridge->endpoint_cap_handle,
            (uint64_t)(uintptr_t)runner_netdev_tx_frame,
            OS_NETDEV_ETHERNET_MAX_FRAME,
            (uint64_t)(uintptr_t)&sequence);
        if (dequeue_result == -11) break; /* EAGAIN */
        if (dequeue_result < OS_NETDEV_ETHERNET_MIN_FRAME ||
            dequeue_result > OS_NETDEV_ETHERNET_MAX_FRAME || !sequence) {
                                    return -1;
        }
        uint64_t skb = 0U;
        if (driver_compat_linux_shim_build_tx_skb(
                &binding, runner_active_guest,
                bridge->netdev_identity, runner_netdev_tx_frame,
                (uint32_t)dequeue_result, &skb) != 0 || !skb) {
                        return -1;
        }
        int tx_result = runner_invoke_netdev_tx_callback(skb);
                if (tx_result < 0) {
                        return -1;
        }
        if (tx_result > 0) {
            if (driver_compat_linux_shim_discard_tx_skb(
                    &binding, runner_active_guest, skb) != 0) {
                                return -1;
            }
            /* Leave the frame lease and retry this TX on the next loop. */
            return handled;
        }
        if ((int64_t)syscall3(
                SYS_NETDEV_TX_ACK, bridge->assigned_device_cap_handle,
                (uint32_t)bridge->endpoint_cap_handle, sequence) != 0) {
                        return -1;
        }
        handled = 1;
    }
    return handled;
}

/* Returns 0 when idle, 1 for a stop request, and 2 for other work. */
static int runner_poll_driver_control(void) {
    ipc_msg_t control = {0};
    int64_t receive_result;
    if (runner_context.service_endpoint_cap_handle >= CAP_HANDLE_LIMIT)
        return 0;
    control.cap_handle = -1;
    receive_result = (int64_t)syscall2(
        SYS_EP_TRY_RECV, runner_context.service_endpoint_cap_handle,
        (uint64_t)(uintptr_t)&control);
    if (receive_result == -2) return 0;
    if (receive_result != 0 ||
        control.cap_handle != -1 || control.cap_rights ||
        control.cap_flags || control.reserved || control.sender_group_id)
        return -1;
    if (runner_primary_irq_shared() &&
        control.data[2] == OS_ABI_IRQ_EVENT_TAG &&
        control.label == runner_context.linux_irq_number) {
        if (!runner_context.registered) {
            /* No handler registered yet; consume and acknowledge so control
             * traffic on the shared endpoint cannot be blocked. */
            return (int64_t)syscall1(
                SYS_IRQ_ACK, runner_context.irq_cap_handle) == 0 ? 2 : -1;
        }
        return runner_process_irq_event(
            &control, runner_context.irq_cap_handle,
            runner_context.linux_irq_number, runner_context.handler_offset,
            runner_context.thread_handler_offset, runner_context.dev_id,
            0) == 1 ? 2 : -1;
    }
    if (control.label == OS_NETDEV_ADMIN_EVENT_LABEL) {
        if (driver_compat_linux_netdev_bridge_accept_admin_up(
                &runner_context.netdev_bridge, &control) != 0 ||
            runner_invoke_netdev_admin_callback(1U) != 0) {
            (void)syscall1(SYS_DEBUG_LOG,
                (uint64_t)"driver-compat: netdev admin-up failed");
            return -1;
        }
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"driver-compat: netdev admin-up completed");
        return 2;
    }
    if (control.label != OS_DRIVER_CONTROL_LABEL || !control.data[1])
        return -1;
    if (control.data[0] ==
        OS_DRIVER_CONTROL_NETDEV_ADMIN_DOWN_AND_STOP) {
        int stop_callback = driver_compat_linux_netdev_bridge_accept_admin_down(
            &runner_context.netdev_bridge, &control);
        if (stop_callback < 0 ||
            (stop_callback && runner_invoke_netdev_admin_callback(0U) != 0)) {
            (void)syscall1(SYS_DEBUG_LOG,
                (uint64_t)"driver-compat: netdev admin-down failed");
            return -1;
        }
        return 1;
    }
    if (control.data[0] != OS_DRIVER_CONTROL_ORDERLY_STOP || control.data[2])
        return -1;
    return 1;
}

static int runner_irq_vector_is_empty(
    const driver_compat_linux_irq_vector_t *vector) {
    return vector && vector->allocated == 0U &&
        vector->irq_cap_handle == UINT32_MAX &&
        vector->linux_irq_number == 0U &&
        vector->endpoint_cap_handle == -1 &&
        vector->handler_offset == 0U &&
        vector->thread_handler_offset == 0U &&
        vector->registered == 0U &&
        vector->callback_active == 0U &&
        vector->reserved == 0U && vector->dev_id == 0U;
}

static int runner_release_irq(void) {
    if (runner_context.callback_active ||
        runner_context.pci_irq_vector_count >
            DRIVER_COMPAT_LINUX_IRQ_VECTOR_MAX)
        return -1;
    if (runner_context.pci_irq_vector_mode ==
        DRIVER_COMPAT_LINUX_PCI_IRQ_MODE_INTX) {
        if (runner_context.pci_irq_vector_count != 1U) return -1;
        runner_context.pci_irq_vector_count = 0U;
        runner_context.pci_irq_vector_mode =
            DRIVER_COMPAT_LINUX_PCI_IRQ_MODE_NONE;
        /* INTX shares the primary IRQ binding. Fall through so a handler
         * that was never freed is still unbound (and a pending IRQ fails
         * teardown) instead of being silently reported as clean. */
    }
    if (runner_context.pci_irq_vector_mode !=
            DRIVER_COMPAT_LINUX_PCI_IRQ_MODE_NONE &&
        runner_context.pci_irq_vector_mode !=
            DRIVER_COMPAT_LINUX_PCI_IRQ_MODE_MSI &&
        runner_context.pci_irq_vector_mode !=
            DRIVER_COMPAT_LINUX_PCI_IRQ_MODE_MSIX)
        return -1;
    if (runner_context.pci_irq_vector_mode ==
            DRIVER_COMPAT_LINUX_PCI_IRQ_MODE_NONE &&
        runner_context.pci_irq_vector_count)
        return -1;
    if (runner_context.registered) {
        if (runner_context.irq_cap_handle >= CAP_HANDLE_LIMIT ||
            (int64_t)syscall1(SYS_IRQ_UNBIND,
                              runner_context.irq_cap_handle) != 0)
            return -1;
        runner_context.registered = 0U;
        runner_context.handler_offset = 0U;
        runner_context.thread_handler_offset = 0U;
        runner_context.dev_id = 0U;
    }
    /* Validate the full set first. Once cleanup starts, record each successful
     * revoke so a later syscall failure can be retried without touching stale
     * capability slots. */
    for (uint32_t i = 0; i < runner_context.pci_irq_vector_count; ++i) {
        const driver_compat_linux_irq_vector_t *vector =
            &runner_context.pci_irq_vectors[i];
        if (runner_irq_vector_is_empty(vector)) continue;
        if (vector->allocated != 1U || vector->reserved ||
            vector->registered > 1U || vector->callback_active > 1U ||
            vector->callback_active ||
            (vector->irq_cap_handle >= CAP_HANDLE_LIMIT &&
             vector->irq_cap_handle != UINT32_MAX) ||
            (vector->irq_cap_handle == UINT32_MAX &&
             vector->endpoint_cap_handle < 0) ||
            vector->endpoint_cap_handle < -1 ||
            vector->endpoint_cap_handle >= (int32_t)CAP_HANDLE_LIMIT ||
            vector->linux_irq_number !=
                DRIVER_COMPAT_LINUX_IRQ_NUMBER_BASE + i ||
            (vector->registered &&
             (vector->irq_cap_handle >= CAP_HANDLE_LIMIT ||
              vector->endpoint_cap_handle < 0)) ||
            (!vector->registered &&
             (vector->handler_offset || vector->thread_handler_offset ||
              vector->dev_id)))
            return -1;
    }
    for (uint32_t i = 0; i < runner_context.pci_irq_vector_count; ++i) {
        driver_compat_linux_irq_vector_t *vector =
            &runner_context.pci_irq_vectors[i];
        if (runner_irq_vector_is_empty(vector)) continue;
        if (vector->registered) {
            if (vector->irq_cap_handle >= CAP_HANDLE_LIMIT ||
                (int64_t)syscall1(SYS_IRQ_UNBIND,
                                  vector->irq_cap_handle) != 0)
                return -1;
            vector->registered = 0U;
            vector->handler_offset = 0U;
            vector->thread_handler_offset = 0U;
            vector->dev_id = 0U;
        }
        if (vector->endpoint_cap_handle >= 0) {
            if ((int64_t)syscall2(
                    SYS_CAP_REVOKE,
                    (uint32_t)vector->endpoint_cap_handle,
                    CAP_READ | CAP_WRITE | CAP_GRANT) != 0)
                return -1;
            vector->endpoint_cap_handle = -1;
        }
        if (vector->irq_cap_handle < CAP_HANDLE_LIMIT) {
            if ((int64_t)syscall2(SYS_CAP_REVOKE,
                                  vector->irq_cap_handle,
                                  CAP_READ | CAP_WRITE) != 0)
                return -1;
            vector->irq_cap_handle = UINT32_MAX;
        }
        *vector = (driver_compat_linux_irq_vector_t){
            .irq_cap_handle = UINT32_MAX,
            .endpoint_cap_handle = -1,
        };
    }
    runner_context.pci_irq_vector_count = 0U;
    runner_context.pci_irq_vector_mode = 0U;
    return 0;
}

static int runner_cleanup_firmware_requests(
    driver_compat_x64_instance_t *instance) {
    int failed = 0;
    uint32_t active_count = 0;
    if (!instance ||
        runner_context.firmware_map_count >
            DRIVER_COMPAT_LINUX_FIRMWARE_MAP_MAX ||
        runner_context.firmware_request_count >
            DRIVER_COMPAT_LINUX_FIRMWARE_REQUEST_MAX ||
        instance->state != DRIVER_COMPAT_X64_HALTED)
        return -1;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_FIRMWARE_REQUEST_MAX; ++i) {
        driver_compat_linux_firmware_request_t *request =
            &runner_context.firmware_requests[i];
        if (!request->active) {
            if (request->firmware_struct || request->firmware_data ||
                request->map_index)
                failed = 1;
            continue;
        }
        if (request->active != 1U || !request->firmware_struct ||
            !request->firmware_data ||
            request->map_index >= runner_context.firmware_map_count) {
            failed = 1;
            continue;
        }
        active_count++;
        int data_result = driver_compat_x64_guest_heap_free_alias_quiescent(
            instance, request->firmware_data);
        int struct_result = driver_compat_x64_guest_heap_free_alias_quiescent(
            instance, request->firmware_struct);
        if (data_result != 0 || struct_result != 0) {
            failed = 1;
            continue;
        }
        *request = (driver_compat_linux_firmware_request_t){0};
    }
    if (active_count != runner_context.firmware_request_count) failed = 1;
    if (!failed) runner_context.firmware_request_count = 0;
    return failed ? -1 : 0;
}

static int runner_locks_quiescent(void) {
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_MUTEX_MAX; ++i)
        if (runner_context.mutexes[i].guest_address &&
            runner_context.mutexes[i].locked)
            return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SPINLOCK_MAX; ++i)
        if (runner_context.spinlocks[i].guest_address &&
            runner_context.spinlocks[i].locked)
            return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_RWLOCK_MAX; ++i)
        if (runner_context.rwlocks[i].guest_address &&
            (runner_context.rwlocks[i].reader_count ||
             runner_context.rwlocks[i].writer_locked))
            return 0;
    return 1;
}

static int runner_cleanup_shared_resources(
    driver_compat_x64_instance_t *instance) {
    int cleanup_failed = 0;
    if (driver_compat_linux_shim_cleanup_timer_runtime(
            &binding, instance) != 0)
        cleanup_failed = 1;
    if (runner_cleanup_firmware_requests(instance) != 0)
        cleanup_failed = 1;
    if (driver_compat_linux_shim_cleanup_devm(&binding, instance) != 0)
        cleanup_failed = 1;
    if (driver_compat_linux_shim_cleanup_textsearch(&binding, instance) != 0)
        cleanup_failed = 1;
    if (runner_release_irq() != 0) cleanup_failed = 1;
    if (driver_compat_linux_shim_cleanup_dma(&binding, instance) != 0)
        cleanup_failed = 1;
    if (driver_compat_linux_shim_cleanup_mmio(&binding, instance) != 0)
        cleanup_failed = 1;
    if (driver_compat_linux_shim_cleanup_pci(&binding, instance) != 0)
        cleanup_failed = 1;
    return cleanup_failed ? -1 : 0;
}

static int runner_drain_network_before_stop(void) {
    uint64_t deadline = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_LIFECYCLE_MAX_TICKS);
    for (;;) {
        if (runner_deadline_expired(deadline)) return -1;
        int irq = runner_service_irq();
        if (irq < 0) return -1;
        int control = runner_poll_driver_control();
        if (control < 0) return -1;
        int napi = runner_service_one_napi();
        if (napi < 0) return -1;
        if (!irq && !control && !napi) return 0;
    }
}

static __attribute__((noreturn)) void runner_orderly_stop(
    uint32_t manager_requested) {
    uint64_t deadline_ticks;
    (void)syscall1(SYS_DEBUG_LOG,
        (uint64_t)(manager_requested
            ? "driver-compat: manager requested stop"
            : "driver-compat: test requested orderly stop"));
    /* ndo_stop may disable NAPI synchronously. Complete any serialized poll
     * before entering the callback so napi_disable sees an idle instance. */
    if (runner_drain_network_before_stop() != 0) {
        (void)runner_abort_module();
        runner_exit(22);
    }
    if (runner_context.netdev_bridge.state ==
            DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REGISTERED &&
        runner_context.netdev_bridge.admin_state == OS_NETDEV_ADMIN_UP) {
        int down = driver_compat_linux_netdev_bridge_mark_local_down(
            &runner_context.netdev_bridge);
        if (down != 1 || runner_invoke_netdev_admin_callback(0U) != 0) {
            (void)runner_abort_module();
            runner_exit(28);
        }
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"driver-compat: netdev admin-down completed");
    }
    if (runner_drain_napi_before_stop() != 0 ||
        runner_drain_work_before_stop() != 0) {
        (void)runner_abort_module();
        runner_exit(22);
    }
    if (driver_compat_linux_module_stop(
            &module, DRIVER_COMPAT_RUNNER_FUEL) != 0) {
        (void)runner_abort_module();
        runner_exit(9);
    }
    deadline_ticks = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_LIFECYCLE_MAX_TICKS);
    while (module.state == DRIVER_COMPAT_LINUX_MODULE_STOPPING) {
        if (runner_deadline_expired(deadline_ticks)) {
            (void)runner_abort_module();
            runner_exit(14);
        }
        driver_compat_linux_module_step_result_t result =
            runner_module_step();
        if (runner_deadline_expired(deadline_ticks)) {
            (void)runner_abort_module();
            runner_exit(14);
        }
        if (result == DRIVER_COMPAT_LINUX_MODULE_STEP_FAILED ||
            result == DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR) {
            (void)runner_abort_module();
            runner_exit(10);
        }
        if (result != DRIVER_COMPAT_LINUX_MODULE_STEP_STOPPED &&
            result != DRIVER_COMPAT_LINUX_MODULE_STEP_YIELDED) {
            (void)runner_abort_module();
            runner_exit(11);
        }
        if (result == DRIVER_COMPAT_LINUX_MODULE_STEP_YIELDED)
            (void)syscall1(SYS_YIELD, 0);
    }
    if (module.state != DRIVER_COMPAT_LINUX_MODULE_STOPPED ||
        !runner_locks_quiescent() ||
        !driver_compat_linux_shim_workqueues_quiescent(&binding) ||
        runner_context.virtual_irq_enabled != 1U) {
        (void)runner_abort_module();
        runner_exit(12);
    }
    int cleanup_failed =
        runner_cleanup_shared_resources(&guest) != 0 ? 1 : 0;
    if (runner_destroy_native_cache() != 0) cleanup_failed = 1;
    if (cleanup_failed ||
        driver_compat_linux_module_destroy(&module) != 0) {
        (void)runner_abort_module();
        runner_exit(12);
    }
    (void)syscall1(SYS_DEBUG_LOG,
                   (uint64_t)"driver-compat: orderly stop completed");
    runner_exit(0);
}

#ifdef OS_LINUX_DRIVER_GROUP
static __attribute__((noreturn)) void runner_group_orderly_stop(void) {
    uint64_t deadline_ticks;
    driver_compat_x64_instance_t *root_instance;
    (void)syscall1(SYS_DEBUG_LOG,
                   (uint64_t)"driver-compat: manager requested group stop");
    if (runner_drain_napi_before_stop() != 0 ||
        runner_drain_work_before_stop() != 0) {
        (void)runner_abort_group();
        runner_exit(22);
    }
    deadline_ticks = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_LIFECYCLE_MAX_TICKS);
    if (driver_compat_linux_group_stop_all(
            &group, DRIVER_COMPAT_RUNNER_FUEL, deadline_ticks,
            runner_group_step_member, &group) != 0) {
        (void)runner_abort_group();
        runner_exit(9);
    }
    if (!runner_locks_quiescent() ||
        !driver_compat_linux_shim_workqueues_quiescent(&binding) ||
        runner_context.virtual_irq_enabled != 1U) {
        (void)runner_abort_group();
        runner_exit(12);
    }
    root_instance = driver_compat_linux_group_instance_at(&group, 0);
    int cleanup_failed = root_instance
        ? (runner_cleanup_shared_resources(root_instance) != 0)
        : 1;
    if (runner_destroy_native_cache() != 0) cleanup_failed = 1;
    if (driver_compat_linux_group_destroy(&group) != 0)
        cleanup_failed = 1;
    if (cleanup_failed) {
        (void)runner_abort_group();
        runner_exit(12);
    }
    (void)syscall1(SYS_DEBUG_LOG,
                   (uint64_t)"driver-compat: orderly group stop completed");
    runner_exit(0);
}

static __attribute__((noreturn)) void runner_group_fail_cleanup(
    uint64_t status) {
    uint64_t deadline_ticks = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_LIFECYCLE_MAX_TICKS);
    int cleanup_failed = 0;
    driver_compat_x64_instance_t *root_instance;
    (void)driver_compat_linux_group_stop_active(
        &group, DRIVER_COMPAT_RUNNER_FUEL, deadline_ticks,
        runner_group_step_member, &group);
    if (!runner_locks_quiescent() ||
        !driver_compat_linux_shim_workqueues_quiescent(&binding))
        cleanup_failed = 1;
    root_instance = driver_compat_linux_group_instance_at(&group, 0);
    if (root_instance &&
        root_instance->state == DRIVER_COMPAT_X64_HALTED) {
        if (runner_cleanup_shared_resources(root_instance) != 0)
            cleanup_failed = 1;
    } else {
        cleanup_failed = 1;
    }
    if (runner_destroy_native_cache() != 0) cleanup_failed = 1;
    if (driver_compat_linux_group_destroy(&group) != 0)
        cleanup_failed = 1;
        runner_exit(status | (cleanup_failed ? (1ULL << 63) : 0ULL));
}
#endif

#ifdef OS_LINUX_DRIVER_GROUP
static __attribute__((noreturn)) void runner_start_group(void) {
    uint32_t export_count = 0;
    uint64_t init_deadline_ticks;
    const uint8_t *driver_module_image = 0;
    uint64_t driver_module_image_size = 0U;
    const driver_compat_linux_shim_export_t *exports =
        driver_compat_linux_profile_exports(&export_count);

    if (!exports && export_count) runner_exit(1);
    if (runner_map_module_image(&driver_module_image,
                                &driver_module_image_size) != 0) {
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"driver-compat: group bundle image rejected");
        runner_exit(2);
    }
    if (runner_map_firmware_blobs() != 0) {
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"driver-compat: firmware capability map rejected");
        runner_exit(16);
    }
    profile.exports = exports;
    profile.export_count = export_count;
    driver_compat_linux_netdev_bridge_init(
        &runner_context.netdev_bridge, OS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE,
        OS_LINUX_DRIVER_SERVICE_ENDPOINT_CAP_HANDLE);
    if (driver_compat_linux_shim_binding_init(
            &binding, &profile, &runner_context) != 0) {
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"driver-compat: ABI profile rejected");
        runner_exit(3);
    }
    if (driver_compat_linux_group_prepare(
            &group, &os_linux_driver_group_profile, &binding,
            &runner_context, driver_module_image,
            driver_module_image_size,
            DRIVER_COMPAT_X64_HEAP_SIZE + OS_LINUX_DRIVER_GUEST_HEAP_EXTRA,
            OS_LINUX_DRIVER_GUEST_MEMORY_BROKER_CAP_HANDLE,
            runner_group_step_member, &group) != 0) {
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"driver-compat: group preparation rejected");
        (void)runner_abort_group();
        runner_exit(4);
    }
    if (runner_unmap_module_image() != 0) {
        (void)runner_abort_group();
        runner_exit(24);
    }
    runner_active_module = &group.members[0].module;
    runner_active_guest = &group.members[0].instance;
    init_deadline_ticks = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_LIFECYCLE_MAX_TICKS);
    if (driver_compat_linux_group_initialize(
            &group, DRIVER_COMPAT_RUNNER_FUEL, init_deadline_ticks,
            runner_group_step_member, &group) != 0) {
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"driver-compat: group init failed");
        runner_group_fail_cleanup(6);
    }
    if (!runner_locks_quiescent() ||
        runner_context.virtual_irq_enabled != 1U) {
        runner_group_fail_cleanup(7);
    }
    (void)syscall1(SYS_DEBUG_LOG,
                   (uint64_t)"driver-compat: group init completed");
    for (;;) {
        int irq_result = runner_service_irq();
        if (irq_result < 0) runner_group_fail_cleanup(8);
        int napi_result = runner_service_one_napi();
        if (napi_result < 0) runner_group_fail_cleanup(25);
        int work_result = runner_service_one_work();
        if (work_result < 0) runner_group_fail_cleanup(23);
        int control_result = runner_poll_driver_control();
        if (control_result < 0) runner_group_fail_cleanup(13);
        if (control_result > 0) runner_group_orderly_stop();
        int tx_result = runner_service_netdev_tx();
        if (tx_result < 0) runner_group_fail_cleanup(30);
        if (!irq_result && !napi_result && !work_result && !tx_result)
            (void)syscall1(SYS_YIELD, 0);
    }
}
#endif

#if defined(__x86_64__)
__attribute__((noreturn, force_align_arg_pointer))
#else
__attribute__((noreturn))
#endif
void _start(void) {
    uint64_t kmalloc_seed = 0U;
    /* The driver manager installs an address-space capability after the
     * manifest resources. This runner maps guest memory through MemoryObject
     * capabilities, so that extra handle is unused; releasing it keeps one of
     * the 32 capability slots available for the driver's DMA object caps. */
    {
        uint64_t addrspace_cap = syscall0(SYS_ADDRSPACE_SELF);
        if (addrspace_cap < CAP_HANDLE_LIMIT)
            (void)syscall2(SYS_CAP_REVOKE, (uint32_t)addrspace_cap,
                           CAP_READ | CAP_WRITE);
    }
    if (runner_context.irq_cap_handle < CAP_HANDLE_LIMIT &&
        runner_context.linux_irq_number != UINT32_MAX) {
        int endpoint_created = 0;
        int64_t irq_endpoint;
        /* The manifest's private service endpoint already exists for drivers
         * that enable orderly stop. Reusing it for the primary IRQ avoids a
         * second endpoint capability and leaves more of the 32-slot table for
         * driver DMA mappings. The main loop demultiplexes IRQ events from
         * control/admin events on this endpoint. */
        if (runner_context.service_endpoint_cap_handle < CAP_HANDLE_LIMIT) {
            irq_endpoint =
                (int64_t)runner_context.service_endpoint_cap_handle;
        } else {
            irq_endpoint = (int64_t)syscall0(SYS_EP_CREATE);
            endpoint_created = 1;
        }
        if (irq_endpoint < 0 || irq_endpoint >= (int64_t)CAP_HANDLE_LIMIT) {
            (void)syscall1(SYS_DEBUG_LOG,
                           (uint64_t)"driver-compat: IRQ endpoint creation failed");
            runner_exit(27);
        }
        if ((int64_t)syscall2(SYS_IRQ_BIND, runner_context.irq_cap_handle,
                              (uint32_t)irq_endpoint) != 0) {
            if (endpoint_created)
                (void)syscall2(SYS_CAP_REVOKE, (uint32_t)irq_endpoint,
                               CAP_READ | CAP_WRITE | CAP_GRANT);
            (void)syscall1(SYS_DEBUG_LOG,
                           (uint64_t)"driver-compat: IRQ capability bind failed");
            runner_exit(28);
        }
                runner_context.endpoint_cap_handle = (int32_t)irq_endpoint;
        runner_context.irq_prebound = 1U;
    }
    int64_t random_bytes_result = (int64_t)syscall2(
        SYS_RANDOM_BYTES, (uint64_t)(uintptr_t)&kmalloc_seed,
        sizeof(kmalloc_seed));
    if (driver_compat_linux_shim_set_kmalloc_seed(
            &runner_context, kmalloc_seed, random_bytes_result) != 0) {
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"driver-compat: CSPRNG seed unavailable");
        runner_exit(26);
    }
#ifdef OS_LINUX_DRIVER_GROUP
    runner_start_group();
#else
    uint32_t export_count = 0;
    uint32_t code_scratch_capacity = 0U;
    uint32_t data_scratch_capacity = 0U;
    uint8_t *module_code_scratch = 0;
    uint8_t *module_data_scratch = 0;
    uint64_t init_deadline_ticks;
#if defined(OS_LINUX_DRIVER_TEST_AUTO_STOP_AFTER_TICKS)
    uint64_t test_stop_deadline_ticks;
#endif
    const uint8_t *driver_module_image = 0;
    uint64_t driver_module_image_size = 0U;
    const driver_compat_linux_shim_export_t *exports =
        driver_compat_linux_profile_exports(&export_count);

    if (!exports && export_count) runner_exit(1);
    if (runner_map_module_image(&driver_module_image,
                                &driver_module_image_size) != 0) {
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"driver-compat: module image capability rejected");
        runner_exit(2);
    }

    if (runner_map_firmware_blobs() != 0) {
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"driver-compat: firmware capability map rejected");
        runner_exit(16);
    }
    if (runner_map_guest_memory() != 0) {
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"driver-compat: guest memory allocation rejected");
        runner_exit(17);
    }
    if (runner_module_scratch_buffers(
            &module_code_scratch, &code_scratch_capacity,
            &module_data_scratch, &data_scratch_capacity) != 0) {
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"driver-compat: module storage unavailable");
        runner_exit(18);
    }
#if OS_LINUX_DRIVER_DMA_TX_POOL_PAGES > 0
    if (driver_compat_linux_shim_dma_tx_pool_init(
            &runner_context, OS_LINUX_DRIVER_DMA_TX_POOL_PAGES) != 0) {
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"driver-compat: DMA TX pool rejected");
        runner_exit(31);
    }
#endif

    profile.exports = exports;
    profile.export_count = export_count;
    driver_compat_linux_netdev_bridge_init(
        &runner_context.netdev_bridge, OS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE,
        OS_LINUX_DRIVER_SERVICE_ENDPOINT_CAP_HANDLE);
    if (driver_compat_linux_shim_binding_init(
            &binding, &profile, &runner_context) != 0) {
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"driver-compat: ABI profile rejected");
        runner_exit(3);
    }
    if (driver_compat_linux_module_load(
            &module, &binding, &guest,
            driver_module_image, driver_module_image_size,
            module_code_scratch,
            code_scratch_capacity, module_data_scratch,
            data_scratch_capacity) != 0) {
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"driver-compat: module rejected");
        runner_exit(4);
    }
    {
        uint32_t kmalloc_caches_slot =
            module.image_info.kernel_data_slot_offsets[
                DRIVER_COMPAT_ELF64_KERNEL_DATA_KMALLOC_CACHES];
        runner_context.guest_kmalloc_caches_address =
            kmalloc_caches_slot == UINT32_MAX
                ? 0U
                : (uint64_t)guest.code_size + kmalloc_caches_slot;
    }
    if (runner_init_e1000_pcpu_hot_shadow(&module, &guest) != 0) {
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"driver-compat: per-CPU hot profile rejected");
        (void)runner_abort_module();
        runner_exit(25);
    }
    if (runner_unmap_module_image() != 0) {
        (void)runner_abort_module();
        runner_exit(24);
    }
    if (driver_compat_linux_module_start(&module,
                                        DRIVER_COMPAT_RUNNER_FUEL) != 0) {
        (void)syscall1(SYS_DEBUG_LOG,
                       (uint64_t)"driver-compat: init could not start");
        runner_exit(5);
    }

    init_deadline_ticks = runner_deadline_after_ticks(
        DRIVER_COMPAT_RUNNER_LIFECYCLE_MAX_TICKS);
    while (module.state == DRIVER_COMPAT_LINUX_MODULE_INITIALIZING) {
        if (runner_deadline_expired(init_deadline_ticks)) {
            (void)runner_abort_module();
            runner_exit(15);
        }
        driver_compat_linux_module_step_result_t result =
            runner_module_step();
        if (runner_deadline_expired(init_deadline_ticks)) {
            (void)runner_abort_module();
            runner_exit(15);
        }
        if (result == DRIVER_COMPAT_LINUX_MODULE_STEP_FAILED ||
            result == DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR)
            runner_exit(6);
        if (result == DRIVER_COMPAT_LINUX_MODULE_STEP_INITIALIZED) break;
        (void)syscall1(SYS_YIELD, 0);
    }
    if (module.state != DRIVER_COMPAT_LINUX_MODULE_ACTIVE ||
        !runner_locks_quiescent() ||
        runner_context.virtual_irq_enabled != 1U)
        runner_exit(7);

    (void)syscall1(SYS_DEBUG_LOG,
                   (uint64_t)"driver-compat: guest init completed");
#if defined(OS_LINUX_DRIVER_TEST_AUTO_STOP_AFTER_TICKS)
    test_stop_deadline_ticks = runner_deadline_after_ticks(
        OS_LINUX_DRIVER_TEST_AUTO_STOP_AFTER_TICKS);
#endif
    for (;;) {
        int irq_result = runner_service_irq();
        if (irq_result < 0) runner_exit(8);
        int napi_result = runner_service_one_napi();
        if (napi_result < 0) runner_exit(25);
        int work_result = runner_service_one_work();
        if (work_result < 0) runner_exit(23);
        int control_result = runner_poll_driver_control();
        if (control_result < 0) runner_exit(13);
        if (control_result == 1) runner_orderly_stop(1U);
        int tx_result = runner_service_netdev_tx();
        if (tx_result < 0) runner_exit(30);
#if defined(OS_LINUX_DRIVER_TEST_AUTO_STOP_AFTER_TICKS)
        if (runner_deadline_expired(test_stop_deadline_ticks))
            runner_orderly_stop(0U);
#endif
        if (!irq_result && !napi_result && !work_result && !control_result &&
            !tx_result)
            (void)syscall1(SYS_YIELD, 0);
    }
#endif
}
