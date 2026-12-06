#include "driver_compat_linux_shims.h"
#include "driver_compat_profile_api.h"
#include "generated_linux_driver_profile.h"
#ifdef OS_LINUX_DRIVER_GROUP
#include "driver_compat_linux_group.h"
#include "generated_linux_driver_group.h"
#endif

#include "../include/abi/driver_control.h"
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
#define DRIVER_COMPAT_RUNNER_WORK_CALLBACK_MAX_TICKS \
    (1U * KERNEL_CLOCK_TICK_HZ)
#define DRIVER_COMPAT_RUNNER_LIFECYCLE_MAX_TICKS \
    (10U * KERNEL_CLOCK_TICK_HZ)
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

#ifdef OS_LINUX_DRIVER_NATIVE_DBT_BROKER_CAP
static driver_compat_code_cache_t native_cache =
    DRIVER_COMPAT_CODE_CACHE_INIT;
static uint8_t native_code_buffer[DRIVER_COMPAT_CODE_CACHE_MAX_BYTES];

static driver_compat_linux_module_step_result_t runner_module_step(void) {
#ifdef OS_LINUX_DRIVER_GROUP
    return runner_group_step_member(0, runner_active_module);
#else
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
    return runner_group_step_member(0, runner_active_module);
#else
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
};

__attribute__((weak)) const driver_compat_linux_shim_export_t *
driver_compat_linux_profile_exports(uint32_t *count_out) {
    if (count_out) *count_out = 0;
    return 0;
}

static __attribute__((noreturn)) void runner_exit(uint64_t status) {
    if (runner_unmap_firmware_blobs() != 0 && status == 0U) status = 20U;
    if (runner_unmap_module_image() != 0 && status == 0U) status = 24U;
    if (runner_destroy_native_cache() != 0) status = 19U;
    if (runner_unmap_guest_memory() != 0 && status == 0U) status = 21U;
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"driver-compat runner exit status", status);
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
    if (!handler_offset || !callback_result_out) return -1;
    arguments[0] = linux_irq_number;
    arguments[1] = dev_id;
    if (driver_compat_linux_module_invoke_callback(
            runner_active_module, handler_offset, arguments,
            DRIVER_COMPAT_RUNNER_FUEL) != 0)
        return -1;
    if (driver_compat_x64_set_virtual_irq_enabled(
            runner_active_guest,
            (int)runner_context.virtual_irq_enabled) != 0)
        return -1;
    for (;;) {
        if (runner_deadline_expired(deadline_ticks)) return -1;
        driver_compat_linux_module_step_result_t result =
            runner_module_step();
        if (runner_deadline_expired(deadline_ticks)) return -1;
        if (result == DRIVER_COMPAT_LINUX_MODULE_STEP_CALLBACK_COMPLETE)
            break;
        if (result == DRIVER_COMPAT_LINUX_MODULE_STEP_FAILED ||
            result == DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR)
            return -1;
        (void)syscall1(SYS_YIELD, 0);
    }
    return driver_compat_linux_module_take_callback_result(
        &module, callback_result_out);
}

static int runner_locks_quiescent(void);

/* Work callbacks share the same serialized guest and fuel/deadline limits as
 * IRQ callbacks. Only offsets already verified by the ELF loader are invoked. */
static int runner_service_one_work(void) {
    uint64_t work_address = 0;
    uint64_t callback_result = 0;
    uint64_t arguments[6] = {0};
    uint64_t deadline_ticks;
    uint32_t callback_entry = 0;
    int take_result = driver_compat_linux_shim_take_work(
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
    if (driver_compat_linux_module_take_callback_result(
            runner_active_module, &callback_result) != 0 ||
        !runner_locks_quiescent() ||
        runner_context.virtual_irq_enabled != 1U ||
        driver_compat_linux_shim_complete_work(
            &binding, runner_active_guest, work_address) != 0) {
        runner_context.callback_active = 0U;
        return -1;
    }
    runner_context.callback_active = 0U;
    return 1;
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

/* Consume one authorized IRQ vector. A threaded handler runs serially after
 * its primary handler; acknowledgement waits until both callbacks finish. */
static int runner_service_irq_vector(
    uint32_t irq_cap_handle, int32_t endpoint_cap_handle,
    uint32_t linux_irq_number, uint32_t handler_offset,
    uint32_t thread_handler_offset, uint64_t dev_id,
    uint32_t *vector_callback_active) {
    ipc_msg_t event = {0};
    uint64_t primary_result = 2U; /* IRQ_WAKE_THREAD for a default primary. */
    uint64_t thread_result = 0;
    int64_t receive_result;

    if (endpoint_cap_handle < 0 || irq_cap_handle >= CAP_HANDLE_LIMIT ||
        !runner_context.virtual_irq_enabled)
        return 0;
    event.cap_handle = -1;
    receive_result = (int64_t)syscall2(
        SYS_EP_TRY_RECV, (uint32_t)endpoint_cap_handle,
        (uint64_t)(uintptr_t)&event);
    if (receive_result == -2) return 0;
    if (receive_result != 0 || event.data[0] != 0 || event.data[1] != 0 ||
        event.data[2] != OS_ABI_IRQ_EVENT_TAG || event.cap_handle != -1 ||
        event.cap_rights || event.cap_flags || event.reserved ||
        event.sender_group_id)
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
            if (!runner_context.registered) continue;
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
        control.label != OS_DRIVER_CONTROL_LABEL ||
        control.data[0] != OS_DRIVER_CONTROL_ORDERLY_STOP ||
        !control.data[1] || control.data[2] ||
        control.cap_handle != -1 || control.cap_rights ||
        control.cap_flags || control.reserved || control.sender_group_id)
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
    if (runner_cleanup_firmware_requests(instance) != 0)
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

static __attribute__((noreturn)) void runner_orderly_stop(void) {
    uint64_t deadline_ticks;
    (void)syscall1(SYS_DEBUG_LOG,
                   (uint64_t)"driver-compat: manager requested stop");
    if (runner_drain_work_before_stop() != 0) {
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
    if (runner_drain_work_before_stop() != 0) {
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
    (void)syscall2(SYS_DEBUG_U64,
                   (uint64_t)"driver-compat group failure cleanup status",
                   status | (cleanup_failed ? (1ULL << 63) : 0ULL));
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
        int work_result = runner_service_one_work();
        if (work_result < 0) runner_group_fail_cleanup(23);
        int control_result = runner_poll_driver_control();
        if (control_result < 0) runner_group_fail_cleanup(13);
        if (control_result > 0) runner_group_orderly_stop();
        if (!irq_result && !work_result)
            (void)syscall1(SYS_YIELD, 0);
    }
}
#endif

__attribute__((noreturn)) void _start(void) {
#ifdef OS_LINUX_DRIVER_GROUP
    runner_start_group();
#else
    uint32_t export_count = 0;
    uint32_t code_scratch_capacity = 0U;
    uint32_t data_scratch_capacity = 0U;
    uint8_t *module_code_scratch = 0;
    uint8_t *module_data_scratch = 0;
    uint64_t init_deadline_ticks;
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

    profile.exports = exports;
    profile.export_count = export_count;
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
    for (;;) {
        int irq_result = runner_service_irq();
        if (irq_result < 0) runner_exit(8);
        int work_result = runner_service_one_work();
        if (work_result < 0) runner_exit(23);
        int control_result = runner_poll_driver_control();
        if (control_result < 0) runner_exit(13);
        if (control_result > 0) runner_orderly_stop();
        if (!irq_result && !work_result)
            (void)syscall1(SYS_YIELD, 0);
    }
#endif
}
