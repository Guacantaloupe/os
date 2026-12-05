/*
 * Capability-isolated x86-64 VirtIO-GPU 2D service.
 *
 * The driver owns only one uniquely matched VirtIO-GPU PCI function, the
 * first four pages of BAR0, one Memory Broker, and one private endpoint. It
 * uses the device's modern PCI transport and the control queue only. Rendering
 * remains CPU-side: callers hand over a read-only MemoryObject containing one
 * packed XRGB frame. The driver copies that frame into a bounded DMA surface,
 * transfers it to the host resource, flushes it, then selects the scanout.
 *
 * This binary is an opt-in development artifact. The Wayland QEMU runner can
 * add its manifest and delegate the private endpoint to the compositor; the
 * normal boot catalog does not start it by default.
 */

#include "../include/abi/syscall.h"
#include "../include/abi/gpu_output.h"
#include "driver_dma_pool.h"
#include "driver_mmio.h"
#include "driver_pci.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long u64;

#define GPU_DEVICE_CAP 0U
#define GPU_MMIO_CAP 1U
#define GPU_BROKER_CAP 2U
#define GPU_ENDPOINT_CAP 3U

#define GPU_MMIO_VIRT 0x40000000ULL
#define GPU_DMA_VIRT 0x20000000ULL
#define GPU_FRAME_SOURCE_VIRT 0x30000000ULL
#define GPU_PAGE_SIZE 4096ULL
#define GPU_MMIO_PAGES 4ULL
#define GPU_DMA_PAGES 4096ULL
#define GPU_QUEUE_MAX 16U
#define GPU_RESOURCE_ID 1U
#define GPU_MAX_SCANOUTS 16U
#define GPU_COMMAND_TIMEOUT_TICKS 300U
#define GPU_SYNC_CHUNK_BYTES KERNEL_DMA_SYNC_MAX_BYTES
#define GPU_CAP_REVOKE_MASK \
    (CAP_READ | CAP_WRITE | CAP_GRANT | CAP_DMA | CAP_INPUT)

#define PCI_CAP_VENDOR_SPECIFIC 0x09U
#define VIRTIO_PCI_CAP_COMMON 1U
#define VIRTIO_PCI_CAP_NOTIFY 2U
#define VIRTIO_PCI_CAP_DEVICE 4U

#define VIRTIO_STATUS_ACKNOWLEDGE 1U
#define VIRTIO_STATUS_DRIVER 2U
#define VIRTIO_STATUS_DRIVER_OK 4U
#define VIRTIO_STATUS_FEATURES_OK 8U
#define VIRTIO_STATUS_FAILED 128U

#define VIRTIO_F_VERSION_1 32U
#define VIRTIO_F_ACCESS_PLATFORM 33U

#define GPU_CMD_GET_DISPLAY_INFO 0x0100U
#define GPU_CMD_RESOURCE_CREATE_2D 0x0101U
#define GPU_CMD_RESOURCE_UNREF 0x0102U
#define GPU_CMD_SET_SCANOUT 0x0103U
#define GPU_CMD_RESOURCE_FLUSH 0x0104U
#define GPU_CMD_TRANSFER_TO_HOST_2D 0x0105U
#define GPU_CMD_RESOURCE_ATTACH_BACKING 0x0106U
#define GPU_RESP_OK_NODATA 0x1100U
#define GPU_RESP_OK_DISPLAY_INFO 0x1101U

#define GPU_FORMAT_B8G8R8X8_UNORM 2U

enum {
    VQ_DESC_NEXT = 1U,
    VQ_DESC_WRITE = 2U,
};

typedef struct {
    u32 type;
    u32 flags;
    u64 fence_id;
    u32 context_id;
    u32 padding;
} gpu_ctrl_header_t;

typedef struct {
    u32 x;
    u32 y;
    u32 width;
    u32 height;
} gpu_rect_t;

typedef struct {
    u32 x;
    u32 y;
    u32 width;
    u32 height;
    u32 enabled;
    u32 flags;
} gpu_display_one_t;

typedef struct {
    gpu_ctrl_header_t header;
    gpu_display_one_t scanouts[GPU_MAX_SCANOUTS];
} gpu_display_info_response_t;

typedef struct {
    gpu_ctrl_header_t header;
    u32 resource_id;
    u32 format;
    u32 width;
    u32 height;
} gpu_resource_create_2d_t;

typedef struct {
    gpu_ctrl_header_t header;
    gpu_rect_t rect;
    u32 scanout_id;
    u32 resource_id;
} gpu_set_scanout_t;

typedef struct {
    gpu_ctrl_header_t header;
    u32 resource_id;
    u32 entries;
    u64 address;
    u32 length;
    u32 padding;
} gpu_resource_attach_backing_t;

typedef struct {
    gpu_ctrl_header_t header;
    gpu_rect_t rect;
    u64 offset;
    u32 resource_id;
    u32 padding;
} gpu_transfer_2d_t;

typedef struct {
    gpu_ctrl_header_t header;
    gpu_rect_t rect;
    u32 resource_id;
    u32 padding;
} gpu_resource_flush_t;

typedef struct {
    u64 address;
    u32 length;
    u16 flags;
    u16 next;
} virtq_desc_t;

typedef struct {
    u16 flags;
    u16 index;
    u16 ring[GPU_QUEUE_MAX];
} virtq_avail_t;

typedef struct {
    u32 id;
    u32 length;
} virtq_used_element_t;

typedef struct {
    u16 flags;
    u16 index;
    virtq_used_element_t ring[GPU_QUEUE_MAX];
} virtq_used_t;

typedef struct {
    u8 common_bar;
    u32 common_offset;
    u32 common_length;
    u8 notify_bar;
    u32 notify_offset;
    u32 notify_length;
    u32 notify_multiplier;
    u8 device_bar;
    u32 device_offset;
    u32 device_length;
} virtio_caps_t;

typedef struct {
    u8 *common;
    u8 *notify;
    u32 notify_length;
    u32 notify_multiplier;
    u16 queue_size;
    u16 queue_notify_offset;
    virtq_desc_t *descriptors;
    virtq_avail_t *available;
    virtq_used_t *used;
    u16 last_used;
    driver_dma_pool_t dma;
    driver_dma_region_t queue_region;
    driver_dma_region_t command_region;
    driver_dma_region_t frame_region;
    driver_mmio_mapping_t mmio;
    u32 device_started;
    u32 queue_faulted;
    u32 resource_created;
    u32 backing_attached;
    u32 scanout_selected;
    u32 scanout_id;
    u32 width;
    u32 height;
    u32 pitch;
    u64 frame_bytes;
} gpu_state_t;

static gpu_state_t gpu = {
    .dma = DRIVER_DMA_POOL_INITIALIZER,
    .queue_region = DRIVER_DMA_REGION_INITIALIZER,
    .command_region = DRIVER_DMA_REGION_INITIALIZER,
    .frame_region = DRIVER_DMA_REGION_INITIALIZER,
    .mmio = DRIVER_MMIO_MAPPING_INITIALIZER,
};

static inline u64 gpu_ticks(void) {
    return syscall1(SYS_CLOCK_TICKS, 0);
}

static inline void gpu_fence(void) {
    __asm__ volatile("mfence" ::: "memory");
}

static int gpu_dma_sync_range(const void *address, u64 length, u64 direction) {
    if (!address || !length || !gpu.dma.backing.cpu_mapped ||
        gpu.dma.backing.object_cap == UINT64_MAX)
        return -1;
    uintptr_t base = (uintptr_t)gpu.dma.backing.virtual_base;
    uintptr_t start = (uintptr_t)address;
    if (start < base) return -1;
    u64 offset = (u64)(start - base);
    if (offset > gpu.dma.capacity_bytes ||
        length > gpu.dma.capacity_bytes - offset)
        return -1;
    while (length) {
        u64 chunk = length > GPU_SYNC_CHUNK_BYTES
            ? GPU_SYNC_CHUNK_BYTES : length;
        if (syscall5(SYS_DMA_SYNC, GPU_DEVICE_CAP, gpu.dma.backing.iova,
                     offset, chunk, direction) != 0)
            return -1;
        offset += chunk;
        length -= chunk;
    }
    return 0;
}

static u8 mmio_read8(const volatile u8 *address) {
    return *address;
}

static u16 mmio_read16(const volatile u16 *address) {
    return *address;
}

static u32 mmio_read32(const volatile u32 *address) {
    return *address;
}

static void mmio_write8(volatile u8 *address, u8 value) {
    *address = value;
    gpu_fence();
}

static void mmio_write16(volatile u16 *address, u16 value) {
    *address = value;
    gpu_fence();
}

static void mmio_write32(volatile u32 *address, u32 value) {
    *address = value;
    gpu_fence();
}

static void mmio_write64(volatile u64 *address, u64 value) {
    address[0] = value;
    gpu_fence();
}

static int wait_status_bit(volatile u8 *status, u8 mask, int set) {
    u64 deadline = gpu_ticks() + GPU_COMMAND_TIMEOUT_TICKS;
    do {
        if (!!(*status & mask) == !!set) return 0;
        syscall1(SYS_YIELD, 0);
    } while (gpu_ticks() < deadline);
    return -1;
}

static int virtio_cap_read(u8 capability, u8 capability_length,
                           u8 *bar_out, u32 *offset_out,
                           u32 *length_out, u32 *extra_out) {
    u32 bar = 0, offset = 0, length = 0, extra = 0;
    if (capability_length < 16U ||
        driver_pci_config_read(GPU_DEVICE_CAP, capability + 4U, 8U,
                               &bar) != 0 ||
        driver_pci_config_read(GPU_DEVICE_CAP, capability + 8U, 32U,
                               &offset) != 0 ||
        driver_pci_config_read(GPU_DEVICE_CAP, capability + 12U, 32U,
                               &length) != 0 ||
        !length || offset > UINT32_MAX - length)
        return -1;
    if (capability_length >= 20U &&
        driver_pci_config_read(GPU_DEVICE_CAP, capability + 16U, 32U,
                               &extra) != 0)
        return -1;
    *bar_out = (u8)bar;
    *offset_out = offset;
    *length_out = length;
    if (extra_out) *extra_out = extra;
    return 0;
}

static int virtio_find_caps(virtio_caps_t *caps) {
    if (!caps) return -1;
    *caps = (virtio_caps_t){0};
    u8 pointer = 0;
    int found = driver_pci_find_capability(
        GPU_DEVICE_CAP, PCI_CAP_VENDOR_SPECIFIC, &pointer);
    if (found != 0) return -1;
    u8 visited[32] = {0};
    for (u32 count = 0; pointer && count < 48U; ++count) {
        if (pointer < 0x40U || pointer > 0xFCU || (pointer & 3U))
            return -1;
        u32 slot = (pointer - 0x40U) / 4U;
        u8 mask = (u8)(1U << (slot & 7U));
        if (visited[slot >> 3] & mask) return -1;
        visited[slot >> 3] |= mask;

        u32 id = 0, next = 0, capability_length = 0, type = 0;
        if (driver_pci_config_read(GPU_DEVICE_CAP, pointer, 8U, &id) != 0 ||
            driver_pci_config_read(GPU_DEVICE_CAP, pointer + 1U, 8U,
                                   &next) != 0 ||
            driver_pci_config_read(GPU_DEVICE_CAP, pointer + 2U, 8U,
                                   &capability_length) != 0 ||
            driver_pci_config_read(GPU_DEVICE_CAP, pointer + 3U, 8U,
                                   &type) != 0)
            return -1;
        if (id != PCI_CAP_VENDOR_SPECIFIC || capability_length < 16U ||
            pointer + capability_length > 0x100U)
            return -1;
        u8 bar = 0;
        u32 offset = 0, length = 0, extra = 0;
        if (virtio_cap_read(pointer, (u8)capability_length, &bar, &offset,
                            &length, &extra) != 0)
            return -1;
        switch (type) {
        case VIRTIO_PCI_CAP_COMMON:
            if (caps->common_length) return -1;
            caps->common_bar = bar;
            caps->common_offset = offset;
            caps->common_length = length;
            break;
        case VIRTIO_PCI_CAP_NOTIFY:
            if (caps->notify_length || capability_length < 20U || !extra)
                return -1;
            caps->notify_bar = bar;
            caps->notify_offset = offset;
            caps->notify_length = length;
            caps->notify_multiplier = extra;
            break;
        case VIRTIO_PCI_CAP_DEVICE:
            if (caps->device_length) return -1;
            caps->device_bar = bar;
            caps->device_offset = offset;
            caps->device_length = length;
            break;
        default:
            break;
        }
        pointer = (u8)next;
    }
    if (pointer || !caps->common_length || !caps->notify_length ||
        !caps->device_length)
        return -1;
    return 0;
}

static int virtio_cap_in_grant(u8 bar, u32 offset, u32 length,
                               const kernel_device_info_t *device) {
    if (!device || bar >= 6U || !length ||
        !(device->bars[bar].flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (device->bars[bar].flags & KERNEL_DEVICE_BAR_IO) ||
        offset > device->bars[bar].size ||
        length > device->bars[bar].size - offset)
        return 0;
    if (bar != 0U || offset > GPU_MMIO_PAGES * GPU_PAGE_SIZE ||
        length > GPU_MMIO_PAGES * GPU_PAGE_SIZE - offset)
        return 0;
    return 1;
}

static int virtio_map_caps(const virtio_caps_t *caps,
                           const kernel_device_info_t *device) {
    if (!caps || !device || caps->common_bar != 0U ||
        caps->notify_bar != 0U || caps->device_bar != 0U ||
        !virtio_cap_in_grant(caps->common_bar, caps->common_offset,
                             caps->common_length, device) ||
        !virtio_cap_in_grant(caps->notify_bar, caps->notify_offset,
                             caps->notify_length, device) ||
        !virtio_cap_in_grant(caps->device_bar, caps->device_offset,
                             caps->device_length, device))
        return -1;
    if (driver_mmio_mapping_create(GPU_MMIO_CAP, GPU_MMIO_VIRT, 0,
                                   GPU_MMIO_PAGES, MMIO_MAP_WRITE,
                                   &gpu.mmio) != 0)
        return -1;
    volatile u8 *base = (volatile u8 *)(uintptr_t)GPU_MMIO_VIRT;
    gpu.common = (u8 *)(uintptr_t)(base + caps->common_offset);
    gpu.notify = (u8 *)(uintptr_t)(base + caps->notify_offset);
    gpu.notify_length = caps->notify_length;
    gpu.notify_multiplier = caps->notify_multiplier;
    return 0;
}

static int virtqueue_init(void) {
    volatile u8 *common = (volatile u8 *)gpu.common;
    if (!common || gpu.queue_region.cpu_address) return -1;
    if (driver_dma_pool_alloc(&gpu.dma, GPU_PAGE_SIZE, GPU_PAGE_SIZE,
                              &gpu.queue_region) != 0)
        return -1;
    gpu.descriptors = (virtq_desc_t *)gpu.queue_region.cpu_address;
    gpu.available = (virtq_avail_t *)((u8 *)gpu.queue_region.cpu_address +
                                       256U);
    gpu.used = (virtq_used_t *)((u8 *)gpu.queue_region.cpu_address +
                                 512U);

    /* Select control queue 0; cursor queue 1 is optional and not used. */
    mmio_write16((volatile u16 *)(common + 22U), 0U);
    u16 device_queue_size = mmio_read16((volatile u16 *)(common + 24U));
    if (device_queue_size < 2U) return -1;
    gpu.queue_size = device_queue_size < GPU_QUEUE_MAX
        ? device_queue_size : GPU_QUEUE_MAX;
    mmio_write16((volatile u16 *)(common + 24U), gpu.queue_size);
    mmio_write16((volatile u16 *)(common + 26U), UINT16_MAX);
    gpu.queue_notify_offset = mmio_read16((volatile u16 *)(common + 30U));

    u64 descriptor_iova = 0, available_iova = 0, used_iova = 0;
    if (driver_dma_iova_for_range(&gpu.dma.backing, gpu.queue_region.cpu_address,
                                  sizeof(virtq_desc_t) * gpu.queue_size,
                                  &descriptor_iova) != 0 ||
        driver_dma_iova_for_range(&gpu.dma.backing, gpu.available,
                                  4U + sizeof(u16) * gpu.queue_size,
                                  &available_iova) != 0 ||
        driver_dma_iova_for_range(&gpu.dma.backing, gpu.used,
                                  4U + sizeof(virtq_used_element_t) *
                                           gpu.queue_size,
                                  &used_iova) != 0)
        return -1;
    if ((descriptor_iova & 15U) || (available_iova & 1U) ||
        (used_iova & 3U))
        return -1;
    if (gpu_dma_sync_range(gpu.queue_region.cpu_address, GPU_PAGE_SIZE,
                           DMA_SYNC_FOR_DEVICE) != 0)
        return -1;
    mmio_write64((volatile u64 *)(common + 32U), descriptor_iova);
    mmio_write64((volatile u64 *)(common + 40U), available_iova);
    mmio_write64((volatile u64 *)(common + 48U), used_iova);
    mmio_write16((volatile u16 *)(common + 28U), 1U);
    if (mmio_read16((volatile u16 *)(common + 28U)) != 1U) return -1;
    return 0;
}

static int virtio_wait_completion(u16 expected_used, u32 response_capacity,
                                 u32 *used_length) {
    u64 deadline = gpu_ticks() + GPU_COMMAND_TIMEOUT_TICKS;
    u64 used_bytes = 4U + sizeof(virtq_used_element_t) * gpu.queue_size;
    for (;;) {
        if (gpu_dma_sync_range(gpu.used, used_bytes, DMA_SYNC_FOR_CPU) != 0)
            return -1;
        if (mmio_read16((volatile u16 *)&gpu.used->index) != gpu.last_used)
            break;
        if (gpu_ticks() >= deadline) return -1;
        syscall1(SYS_YIELD, 0);
    }
    gpu_fence();
    u16 slot = gpu.last_used % gpu.queue_size;
    virtq_used_element_t completion = gpu.used->ring[slot];
    if (completion.id != 0U || !completion.length ||
        completion.length > response_capacity ||
        gpu.used->index != expected_used)
        return -1;
    gpu.last_used = expected_used;
    if (used_length) *used_length = completion.length;
    return 0;
}

static int virtio_notify_control_queue(void) {
    u64 byte_offset = (u64)gpu.queue_notify_offset * gpu.notify_multiplier;
    if (byte_offset > gpu.notify_length ||
        sizeof(u16) > gpu.notify_length - byte_offset)
        return -1;
    mmio_write16((volatile u16 *)(gpu.notify + byte_offset), 0U);
    return 0;
}

static int virtio_command(const void *command, u32 command_length,
                          void *response, u32 response_capacity,
                          u32 *response_length) {
    if (gpu.queue_faulted || !gpu.common || !command ||
        command_length < sizeof(gpu_ctrl_header_t) ||
        command_length > 2048U || !response || !response_capacity ||
        response_capacity > 2048U || gpu.queue_size < 2U)
        return -1;
    u8 *command_page = (u8 *)gpu.command_region.cpu_address;
    if (!command_page ||
        command_length > GPU_PAGE_SIZE / 2U ||
        response_capacity > GPU_PAGE_SIZE / 2U)
        return -1;
    for (u32 i = 0; i < command_length; ++i)
        command_page[i] = ((const u8 *)command)[i];
    for (u32 i = 0; i < response_capacity; ++i)
        command_page[GPU_PAGE_SIZE / 2U + i] = 0;

    u64 command_iova = 0, response_iova = 0;
    if (driver_dma_iova_for_range(&gpu.dma.backing, command_page,
                                  command_length, &command_iova) != 0 ||
        driver_dma_iova_for_range(&gpu.dma.backing,
                                  command_page + GPU_PAGE_SIZE / 2U,
                                  response_capacity, &response_iova) != 0) {
        gpu.queue_faulted = 1U;
        return -1;
    }
    if (gpu_dma_sync_range(command_page, command_length,
                           DMA_SYNC_FOR_DEVICE) != 0 ||
        gpu_dma_sync_range(command_page + GPU_PAGE_SIZE / 2U,
                           response_capacity, DMA_SYNC_FOR_DEVICE) != 0) {
        gpu.queue_faulted = 1U;
        return -1;
    }

    gpu.descriptors[0] = (virtq_desc_t){
        .address = command_iova,
        .length = command_length,
        .flags = VQ_DESC_NEXT,
        .next = 1U,
    };
    gpu.descriptors[1] = (virtq_desc_t){
        .address = response_iova,
        .length = response_capacity,
        .flags = VQ_DESC_WRITE,
        .next = 0U,
    };
    u32 response_bytes = 0;
    if (gpu_dma_sync_range(gpu.descriptors,
                           sizeof(virtq_desc_t) * 2U,
                           DMA_SYNC_FOR_DEVICE) != 0 ||
        gpu_dma_sync_range(gpu.available,
                           4U + sizeof(u16) * gpu.queue_size,
                           DMA_SYNC_FOR_DEVICE) != 0) {
        gpu.queue_faulted = 1U;
        return -1;
    }
    u16 new_available = (u16)(gpu.available->index + 1U);
    gpu.available->ring[gpu.available->index % gpu.queue_size] = 0U;
    gpu_fence();
    gpu.available->index = new_available;
    gpu_fence();
    if (gpu_dma_sync_range(gpu.available,
                           4U + sizeof(u16) * gpu.queue_size,
                           DMA_SYNC_FOR_DEVICE) != 0) {
        gpu.queue_faulted = 1U;
        return -1;
    }
    if (virtio_notify_control_queue() != 0) {
        gpu.queue_faulted = 1U;
        return -1;
    }
    u16 expected_used = (u16)(gpu.last_used + 1U);
    if (virtio_wait_completion(expected_used, response_capacity,
                               &response_bytes) != 0 ||
        gpu_dma_sync_range(command_page + GPU_PAGE_SIZE / 2U,
                           response_capacity, DMA_SYNC_FOR_CPU) != 0) {
        /* The device may still own this chain. Never reuse its DMA slots. */
        gpu.queue_faulted = 1U;
        return -1;
    }
    for (u32 i = 0; i < response_capacity; ++i)
        ((u8 *)response)[i] = command_page[GPU_PAGE_SIZE / 2U + i];
    if (response_length) *response_length = response_bytes;
    return 0;
}

static int virtio_read_display(void) {
    gpu_ctrl_header_t request = {.type = GPU_CMD_GET_DISPLAY_INFO};
    gpu_display_info_response_t response;
    volatile u8 *response_bytes_ptr = (volatile u8 *)&response;
    for (u32 byte = 0; byte < sizeof(response); ++byte)
        response_bytes_ptr[byte] = 0;
    u32 response_bytes = 0;
    if (virtio_command(&request, sizeof(request), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(gpu_display_info_response_t) ||
        response.header.type != GPU_RESP_OK_DISPLAY_INFO)
        return -1;
    for (u32 i = 0; i < GPU_MAX_SCANOUTS; ++i) {
        const gpu_display_one_t *scanout = &response.scanouts[i];
        if (!scanout->enabled || !scanout->width || !scanout->height ||
            scanout->width > UINT32_MAX / 4U ||
            scanout->height > UINT32_MAX / (scanout->width * 4U))
            continue;
        u64 frame_bytes = (u64)scanout->width * scanout->height * 4U;
        if (frame_bytes > gpu.dma.capacity_bytes - 2U * GPU_PAGE_SIZE)
            continue;
        gpu.scanout_id = i;
        gpu.width = scanout->width;
        gpu.height = scanout->height;
        gpu.pitch = scanout->width * 4U;
        gpu.frame_bytes = frame_bytes;
        return 0;
    }
    return -1;
}

static int virtio_create_surface(void) {
    gpu_resource_create_2d_t create = {
        .header.type = GPU_CMD_RESOURCE_CREATE_2D,
        .resource_id = GPU_RESOURCE_ID,
        .format = GPU_FORMAT_B8G8R8X8_UNORM,
        .width = gpu.width,
        .height = gpu.height,
    };
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    if (virtio_command(&create, sizeof(create), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA)
        return -1;
    gpu.resource_created = 1;
    if (driver_dma_pool_alloc(&gpu.dma, gpu.frame_bytes, GPU_PAGE_SIZE,
                              &gpu.frame_region) != 0)
        return -1;
    u64 frame_iova = 0;
    if (driver_dma_iova_for_range(&gpu.dma.backing, gpu.frame_region.cpu_address,
                                  gpu.frame_bytes, &frame_iova) != 0)
        return -1;
    gpu_resource_attach_backing_t attach = {
        .header.type = GPU_CMD_RESOURCE_ATTACH_BACKING,
        .resource_id = GPU_RESOURCE_ID,
        .entries = 1,
        .address = frame_iova,
        .length = (u32)gpu.frame_bytes,
    };
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&attach, sizeof(attach), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA)
        return -1;
    gpu.backing_attached = 1;
    return 0;
}

static int virtio_select_scanout(void) {
    gpu_set_scanout_t request = {
        .header.type = GPU_CMD_SET_SCANOUT,
        .rect = {.x = 0, .y = 0, .width = gpu.width, .height = gpu.height},
        .scanout_id = gpu.scanout_id,
        .resource_id = GPU_RESOURCE_ID,
    };
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    if (virtio_command(&request, sizeof(request), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA)
        return -1;
    gpu.scanout_selected = 1;
    return 0;
}

static int virtio_transfer_and_flush(void) {
    gpu_rect_t full = {.x = 0, .y = 0, .width = gpu.width,
                       .height = gpu.height};
    gpu_transfer_2d_t transfer = {
        .header.type = GPU_CMD_TRANSFER_TO_HOST_2D,
        .rect = full,
        .offset = 0,
        .resource_id = GPU_RESOURCE_ID,
    };
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    if (gpu_dma_sync_range(gpu.frame_region.cpu_address, gpu.frame_bytes,
                           DMA_SYNC_FOR_DEVICE) != 0 ||
        virtio_command(&transfer, sizeof(transfer), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA)
        return -1;
    gpu_resource_flush_t flush = {
        .header.type = GPU_CMD_RESOURCE_FLUSH,
        .rect = full,
        .resource_id = GPU_RESOURCE_ID,
    };
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&flush, sizeof(flush), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA)
        return -1;
    if (!gpu.scanout_selected && virtio_select_scanout() != 0) return -1;
    return 0;
}

static int gpu_present_request(ipc_msg_t *request) {
    if (!request) return -1;
    uint64_t dimensions = request->data[0];
    uint64_t metadata = request->data[2];
    uint32_t width = os_gpu_output_width(dimensions);
    uint32_t height = os_gpu_output_height(dimensions);
    uint64_t stride = request->data[1];
    if (request->label != OS_GPU_OUTPUT_PRESENT_REQUEST_LABEL ||
        request->sender_group_id == 0 || request->cap_flags != IPC_CAP_PRESENT ||
        request->cap_handle < 0 ||
        request->cap_rights != CAP_READ || request->reserved ||
        width != gpu.width || height != gpu.height ||
        os_gpu_output_present_format(metadata) !=
            OS_GPU_OUTPUT_PIXEL_FORMAT_XRGB8888 ||
        os_gpu_output_present_flags(metadata) != 0U ||
        !os_gpu_output_present_sequence(metadata) ||
        width > UINT32_MAX / 4U || stride > UINT32_MAX ||
        gpu.pitch < width * 4U || stride < width * 4U ||
        height > UINT64_MAX / stride)
        return -1;
    u64 source_bytes = (u64)height * stride;
    u64 pages = syscall1(SYS_MEMOBJ_GET_PAGES,
                         (u64)(u32)request->cap_handle);
    if (pages == UINT64_MAX || pages > UINT64_MAX / GPU_PAGE_SIZE ||
        source_bytes > pages * GPU_PAGE_SIZE ||
        syscall3(SYS_MEMOBJ_MAP, (u64)(u32)request->cap_handle,
                 GPU_FRAME_SOURCE_VIRT, 0) != 0)
        return -1;
    const u8 *source = (const u8 *)(uintptr_t)GPU_FRAME_SOURCE_VIRT;
    u8 *destination = (u8 *)gpu.frame_region.cpu_address;
    u32 row_bytes = width * 4U;
    for (u32 y = 0; y < gpu.height; ++y) {
        const u8 *source_row = source + (u64)y * stride;
        u8 *destination_row = destination + (u64)y * gpu.pitch;
        for (u32 x = 0; x < row_bytes; ++x)
            destination_row[x] = source_row[x];
        for (u32 x = row_bytes; x < gpu.pitch; ++x)
            destination_row[x] = 0U;
    }
    int unmap_rc = (int)syscall2(SYS_MEMOBJ_UNMAP,
                                 (u64)(u32)request->cap_handle,
                                 GPU_FRAME_SOURCE_VIRT);
    if (unmap_rc != 0) return -1;
    return virtio_transfer_and_flush();
}

static int virtio_enable_device(void) {
    volatile u8 *common = (volatile u8 *)gpu.common;
    if (!common) return -1;
    mmio_write8(common + 20U, 0U);
    u64 deadline = gpu_ticks() + GPU_COMMAND_TIMEOUT_TICKS;
    while (mmio_read8(common + 20U) != 0U) {
        if (gpu_ticks() >= deadline) return -1;
        syscall1(SYS_YIELD, 0);
    }
    mmio_write8(common + 20U, VIRTIO_STATUS_ACKNOWLEDGE);
    mmio_write8(common + 20U,
                VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER);

    mmio_write32((volatile u32 *)(common + 0U), 0U);
    u32 features_low = mmio_read32((volatile u32 *)(common + 4U));
    mmio_write32((volatile u32 *)(common + 0U), 1U);
    u32 features_high = mmio_read32((volatile u32 *)(common + 4U));
    (void)features_low;
    if (!(features_high & (1U << (VIRTIO_F_VERSION_1 - 32U))) ||
        !(features_high & (1U << (VIRTIO_F_ACCESS_PLATFORM - 32U))))
        return -1;

    mmio_write32((volatile u32 *)(common + 8U), 0U);
    mmio_write32((volatile u32 *)(common + 12U), 0U);
    mmio_write32((volatile u32 *)(common + 8U), 1U);
    mmio_write32((volatile u32 *)(common + 12U),
                 (1U << (VIRTIO_F_VERSION_1 - 32U)) |
                 (1U << (VIRTIO_F_ACCESS_PLATFORM - 32U)));
    mmio_write8(common + 20U, VIRTIO_STATUS_ACKNOWLEDGE |
                              VIRTIO_STATUS_DRIVER |
                              VIRTIO_STATUS_FEATURES_OK);
    if (!(mmio_read8(common + 20U) & VIRTIO_STATUS_FEATURES_OK))
        return -1;
    return 0;
}

static int virtio_gpu_start(void) {
    kernel_device_info_t info = {0};
    if (driver_pci_get_info(GPU_DEVICE_CAP, &info) != 0 ||
        info.vendor_id != 0x1AF4U || info.device_id != 0x1050U ||
        info.class_code >> 16 != 0x03U ||
        !(info.bars[0].flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (info.bars[0].flags & KERNEL_DEVICE_BAR_IO) ||
        info.bars[0].size < GPU_MMIO_PAGES * GPU_PAGE_SIZE)
        return -1;

    /* Disable legacy INTx; all queue completions are polled in Ring 3. */
    if (driver_pci_command_update(GPU_DEVICE_CAP, 1U << 10U, 0U) != 0)
        return -1;
    virtio_caps_t caps = {0};
    if (virtio_find_caps(&caps) != 0 ||
        virtio_map_caps(&caps, &info) != 0)
        return -1;
    if (caps.common_length < 56U) return -1;

    if (driver_dma_pool_create(&gpu.dma, GPU_BROKER_CAP, GPU_DEVICE_CAP,
                               GPU_DMA_VIRT, GPU_DMA_PAGES, 512U,
                               DRIVER_DMA_BIDIRECTIONAL, 48U) != 0)
        return -1;
    if (virtio_enable_device() != 0 || virtqueue_init() != 0)
        return -1;
    if (syscall2(SYS_DEVICE_BUS_MASTER, GPU_DEVICE_CAP, 1U) != 0)
        return -1;
    gpu.device_started = 1;
    mmio_write8((volatile u8 *)gpu.common + 20U,
                VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER |
                VIRTIO_STATUS_FEATURES_OK | VIRTIO_STATUS_DRIVER_OK);
    if (wait_status_bit((volatile u8 *)gpu.common + 20U,
                        VIRTIO_STATUS_DRIVER_OK, 1) != 0)
        return -1;

    if (driver_dma_pool_alloc(&gpu.dma, GPU_PAGE_SIZE, GPU_PAGE_SIZE,
                              &gpu.command_region) != 0 ||
        virtio_read_display() != 0 || virtio_create_surface() != 0)
        return -1;
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: 2D control queue ready",
             ((u64)gpu.width << 32) | gpu.height);
    return 0;
}

static int gpu_shutdown(void) {
    int reset_confirmed = gpu.common == 0;
    if (gpu.common) {
        /* Reset before revoking DMA so the device stops consuming the queue. */
        mmio_write8((volatile u8 *)gpu.common + 20U, 0U);
        u64 deadline = gpu_ticks() + GPU_COMMAND_TIMEOUT_TICKS;
        while (mmio_read8((volatile u8 *)gpu.common + 20U) != 0U &&
               gpu_ticks() < deadline)
            syscall1(SYS_YIELD, 0);
        reset_confirmed = mmio_read8((volatile u8 *)gpu.common + 20U) == 0U;
    }
    if (gpu.device_started) {
        if (syscall2(SYS_DEVICE_BUS_MASTER, GPU_DEVICE_CAP, 0U) == 0)
            gpu.device_started = 0U;
    }
    if (!reset_confirmed || gpu.device_started) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: retaining DMA after failed quiescence", 0U);
        return -1;
    }
    if (gpu.dma.backing.object_cap != UINT64_MAX &&
        driver_dma_pool_destroy(GPU_DEVICE_CAP, &gpu.dma) != 0) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: DMA pool revoke failed; retaining MMIO", 0U);
        return -1;
    }
    if (gpu.mmio.mapped && driver_mmio_mapping_destroy(&gpu.mmio) != 0) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: MMIO unmap failed; retaining mapping", 0U);
        return -1;
    }
    gpu.common = 0;
    gpu.notify = 0;
    gpu.notify_length = 0;
    gpu.notify_multiplier = 0;
    return 0;
}

void _start(void) {
    int gpu_ready = virtio_gpu_start() == 0;
    if (!gpu_ready) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: initialization rejected",
                 0U);
        gpu_shutdown();
    }

    for (;;) {
        ipc_msg_t request = {0};
        request.cap_handle = -1;
        if (syscall2(SYS_EP_RECV, GPU_ENDPOINT_CAP,
                     (u64)(uintptr_t)&request) != 0) {
            syscall1(SYS_YIELD, 0U);
            continue;
        }
        u64 request_label = request.label;
        int query_opcode = request_label ==
            OS_GPU_OUTPUT_QUERY_REQUEST_LABEL;
        int query = query_opcode &&
            request.cap_handle == -1 && request.cap_flags == 0U &&
            request.cap_rights == 0U && request.reserved == 0U &&
            request.data[0] == os_gpu_output_query_request_data() &&
            request.data[1] == 0U && request.data[2] == 0U;
        int status = query_opcode ? (query && gpu_ready ? 0 : -1) :
            (gpu_ready ? gpu_present_request(&request) : -1);
        if (gpu_ready && gpu.queue_faulted) {
            gpu_ready = 0;
            (void)gpu_shutdown();
        }
        if (request.cap_handle >= 0)
            (void)syscall2(SYS_CAP_REVOKE,
                           (u64)(u32)request.cap_handle,
                           GPU_CAP_REVOKE_MASK);
        request.label = query_opcode ? OS_GPU_OUTPUT_QUERY_REPLY_LABEL
                                     : OS_GPU_OUTPUT_PRESENT_REPLY_LABEL;
        request.data[0] = os_gpu_output_pack_status(status);
        if (query_opcode) {
            request.data[1] = status == 0
                ? os_gpu_output_pack_dimensions(gpu.width, gpu.height) : 0U;
            request.data[2] = status == 0
                ? os_gpu_output_pack_format_limit(
                      OS_GPU_OUTPUT_PIXEL_FORMAT_XRGB8888,
                      gpu.dma.capacity_bytes - 2U * GPU_PAGE_SIZE)
                : 0U;
        } else {
            request.data[1] = os_gpu_output_present_sequence(request.data[2]);
            request.data[2] = 0U;
        }
        request.cap_handle = -1;
        request.cap_rights = 0;
        request.cap_flags = 0;
        request.reserved = 0;
        if (syscall2(SYS_EP_REPLY, GPU_ENDPOINT_CAP,
                     (u64)(uintptr_t)&request) != 0)
            syscall1(SYS_YIELD, 0U);
    }
}

_Static_assert(sizeof(gpu_ctrl_header_t) == 24,
               "VirtIO-GPU control header layout changed");
_Static_assert(sizeof(gpu_display_one_t) == 24,
               "VirtIO-GPU scanout descriptor layout changed");
_Static_assert(sizeof(virtq_desc_t) == 16,
               "VirtIO descriptor layout changed");
