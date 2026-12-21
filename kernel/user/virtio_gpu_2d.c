/*
 * Capability-isolated VirtIO-GPU 2D service.
 *
 * The driver owns one uniquely matched VirtIO-GPU PCI function and its
 * four-page 64-bit BAR4, plus one Memory Broker and one private endpoint.
 * It uses the modern PCI capability table to locate control, notify, and
 * device-config subregions; only its control queue is exposed to users.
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
#include "virtio_split_queue.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long u64;

/* This freestanding service has no libc. LLVM may lower large aggregate
 * zero-initializers (such as the bounded EDID response) to this ABI routine. */
void *memset(void *destination, int value, u64 length) {
    volatile u8 *cursor = (volatile u8 *)destination;
    for (u64 i = 0; i < length; ++i) cursor[i] = (u8)value;
    return destination;
}

#define GPU_DEVICE_CAP 0U
#define GPU_CONTROL_MMIO_CAP 1U
#define GPU_BROKER_CAP 2U
#define GPU_ENDPOINT_CAP 3U

#define GPU_MMIO_VIRT 0x40000000ULL
#define GPU_DMA_VIRT 0x20000000ULL
#define GPU_FRAME_SOURCE_VIRT 0x30000000ULL
#define GPU_PAGE_SIZE 4096ULL
#define GPU_MMIO_PAGES 4ULL
#define GPU_CONTROL_BAR 4U
#define GPU_DMA_PAGES 4096ULL
#if defined(__aarch64__)
/* The current Arm SMMUv3 stage-2 domain accepts 39-bit input addresses. */
#define GPU_DMA_ADDRESS_BITS 39U
#else
#define GPU_DMA_ADDRESS_BITS 48U
#endif
#define GPU_QUEUE_MAX 16U
#define GPU_RESOURCE_ID 1U
#define GPU_MAX_SCANOUTS 16U
#define GPU_MAX_MODES 64U
#define GPU_EDID_BLOCK_BYTES 128U
#define GPU_EDID_MAX_BYTES 1024U
#define GPU_MODE_MAX_WIDTH 8192U
#define GPU_MODE_MAX_HEIGHT 8192U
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
#define VIRTIO_GPU_FLAG_FENCE 1U

#define VIRTIO_F_VERSION_1 32U
#define VIRTIO_F_ACCESS_PLATFORM 33U
#define VIRTIO_GPU_F_EDID 1U
#define VIRTIO_GPU_EVENT_DISPLAY (1U << 0)

#define GPU_CMD_GET_DISPLAY_INFO 0x0100U
#define GPU_CMD_RESOURCE_CREATE_2D 0x0101U
#define GPU_CMD_RESOURCE_UNREF 0x0102U
#define GPU_CMD_SET_SCANOUT 0x0103U
#define GPU_CMD_RESOURCE_FLUSH 0x0104U
#define GPU_CMD_TRANSFER_TO_HOST_2D 0x0105U
#define GPU_CMD_RESOURCE_ATTACH_BACKING 0x0106U
#define GPU_CMD_GET_EDID 0x010AU
#define GPU_RESP_OK_NODATA 0x1100U
#define GPU_RESP_OK_DISPLAY_INFO 0x1101U
#define GPU_RESP_OK_EDID 0x1104U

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
    u32 scanout;
    u32 padding;
} gpu_get_edid_t;

typedef struct {
    gpu_ctrl_header_t header;
    u32 size;
    u32 padding;
    u8 edid[GPU_EDID_MAX_BYTES];
} gpu_edid_response_t;

typedef struct {
    u32 width;
    u32 height;
    u32 flags;
} gpu_mode_t;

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

typedef os_virtq_desc_t virtq_desc_t;

typedef struct {
    u16 flags;
    u16 index;
    u16 ring[GPU_QUEUE_MAX];
} virtq_avail_t;

typedef os_virtq_used_element_t virtq_used_element_t;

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
    volatile u32 *device_config;
    u32 notify_length;
    u32 notify_multiplier;
    u16 queue_size;
    u16 queue_notify_offset;
    virtq_desc_t *descriptors;
    virtq_avail_t *available;
    virtq_used_t *used;
    os_virtq_t queue;
    driver_dma_pool_t dma;
    driver_dma_region_t queue_region;
    driver_dma_region_t command_region;
    driver_dma_region_t frame_region;
    driver_mmio_mapping_t mmio;
    u32 device_started;
    u32 queue_faulted;
    u32 provider_failed;
    u32 edid_enabled;
    u64 next_fence_id;
    u32 resource_created;
    u32 backing_attached;
    u32 scanout_selected;
    u32 current_resource_id;
    u32 next_resource_id;
    u32 scanout_id;
    u32 connected;
    u32 display_refresh_pending;
    u32 reported_width;
    u32 reported_height;
    u32 width;
    u32 height;
    u32 pitch;
    u64 frame_bytes;
    u64 max_frame_bytes;
    u32 output_generation;
    u64 topology_generation;
    u32 current_mode_index;
    u32 mode_count;
    u32 first_present_logged;
    gpu_mode_t modes[GPU_MAX_MODES];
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

#ifdef OS_VIRTIO_GPU_TEST_HOTPLUG
#include "../../tests/virtio_gpu_hotplug_simulation.h"
#endif

static inline void gpu_fence(void) {
#if defined(__aarch64__)
    /* Order shared DMA rings and device register writes on Arm. */
    __asm__ volatile("dmb osh" ::: "memory");
#elif defined(__x86_64__)
    __asm__ volatile("mfence" ::: "memory");
#else
#error Unsupported VirtIO-GPU architecture
#endif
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
    int bar_rc = driver_pci_config_read(GPU_DEVICE_CAP, capability + 4U,
                                        8U, &bar);
    int offset_rc = driver_pci_config_read(GPU_DEVICE_CAP, capability + 8U,
                                           32U, &offset);
    int length_rc = driver_pci_config_read(GPU_DEVICE_CAP, capability + 12U,
                                           32U, &length);
    if (capability_length < 16U || bar_rc != 0 || offset_rc != 0 ||
        length_rc != 0 || !length || offset > UINT32_MAX - length) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: cap field status",
                 ((u64)(u32)bar_rc << 32) | ((u32)offset_rc << 16) |
                 ((u32)length_rc << 8) | capability_length);
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: cap bar/offset",
                 ((u64)bar << 32) | offset);
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: cap length", length);
        return -1;
    }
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
    if (found != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: vendor cap search failed",
                 (u64)(u32)found);
        return -1;
    }
    u8 visited[32] = {0};
    for (u32 count = 0; pointer && count < 48U; ++count) {
        if (pointer < 0x40U || pointer > 0xFCU || (pointer & 3U)) {
            syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: invalid PCI cap pointer",
                     pointer);
            return -1;
        }
        u32 slot = (pointer - 0x40U) / 4U;
        u8 mask = (u8)(1U << (slot & 7U));
        if (visited[slot >> 3] & mask) {
            syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: PCI cap loop", pointer);
            return -1;
        }
        visited[slot >> 3] |= mask;

        u32 id = 0, next = 0;
        if (driver_pci_config_read(GPU_DEVICE_CAP, pointer, 8U, &id) != 0 ||
            driver_pci_config_read(GPU_DEVICE_CAP, pointer + 1U, 8U,
                                   &next) != 0) {
            syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: invalid vendor cap header",
                     ((u64)pointer << 32) | ((u64)id << 16) | next);
            return -1;
        }
        if (id != PCI_CAP_VENDOR_SPECIFIC) {
            pointer = (u8)next;
            continue;
        }
        u32 capability_length = 0, type = 0;
        if (driver_pci_config_read(GPU_DEVICE_CAP, pointer + 2U, 8U,
                                   &capability_length) != 0 ||
            driver_pci_config_read(GPU_DEVICE_CAP, pointer + 3U, 8U,
                                   &type) != 0 ||
            capability_length < 3U ||
            pointer + capability_length > 0x100U) {
            syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: invalid vendor cap header",
                     ((u64)pointer << 32) | ((u64)type << 24) |
                     ((u64)capability_length << 16) | id);
            return -1;
        }
        if (type != VIRTIO_PCI_CAP_COMMON &&
            type != VIRTIO_PCI_CAP_NOTIFY &&
            type != VIRTIO_PCI_CAP_DEVICE) {
            pointer = (u8)next;
            continue;
        }
        if (capability_length < (type == VIRTIO_PCI_CAP_NOTIFY ? 20U : 16U))
            return -1;
        u8 bar = 0;
        u32 offset = 0, length = 0, extra = 0;
        if (virtio_cap_read(pointer, (u8)capability_length, &bar, &offset,
                            &length, &extra) != 0) {
            syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: PCI cap data read failed",
                     pointer);
            return -1;
        }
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
        !caps->device_length) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: incomplete PCI cap set",
                 ((u64)caps->common_length << 32) |
                 ((u64)caps->notify_length << 16) | caps->device_length);
        return -1;
    }
    return 0;
}

static int virtio_cap_in_bar(u8 bar, u32 offset, u32 length,
                             const kernel_device_info_t *device) {
    if (!device || bar >= 6U || !length ||
        !(device->bars[bar].flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (device->bars[bar].flags & KERNEL_DEVICE_BAR_IO) ||
        offset > device->bars[bar].size ||
        length > device->bars[bar].size - offset)
        return 0;
    return 1;
}

static int virtio_cap_in_grant(u8 bar, u32 offset, u32 length,
                               const kernel_device_info_t *device,
                               u8 granted_bar, u64 granted_pages) {
    if (!virtio_cap_in_bar(bar, offset, length, device) ||
        bar != granted_bar ||
        granted_pages > UINT64_MAX / GPU_PAGE_SIZE ||
        offset > granted_pages * GPU_PAGE_SIZE ||
        length > granted_pages * GPU_PAGE_SIZE - offset)
        return 0;
    return 1;
}

static int virtio_map_caps(const virtio_caps_t *caps,
                           const kernel_device_info_t *device) {
    if (!caps || !device || caps->common_bar != GPU_CONTROL_BAR ||
        caps->notify_bar != GPU_CONTROL_BAR ||
        caps->device_bar != GPU_CONTROL_BAR || caps->device_length < 16U ||
        (caps->device_offset & 3U) ||
        !virtio_cap_in_grant(caps->common_bar, caps->common_offset,
                             caps->common_length, device,
                             GPU_CONTROL_BAR, GPU_MMIO_PAGES) ||
        !virtio_cap_in_grant(caps->notify_bar, caps->notify_offset,
                             caps->notify_length, device,
                             GPU_CONTROL_BAR, GPU_MMIO_PAGES) ||
        !virtio_cap_in_grant(caps->device_bar, caps->device_offset,
                             caps->device_length, device,
                             GPU_CONTROL_BAR, GPU_MMIO_PAGES))
        return -1;
    if (driver_mmio_mapping_create(GPU_CONTROL_MMIO_CAP, GPU_MMIO_VIRT, 0,
                                   GPU_MMIO_PAGES, MMIO_MAP_WRITE,
                                   &gpu.mmio) != 0)
        return -1;
    volatile u8 *control_base =
        (volatile u8 *)(uintptr_t)GPU_MMIO_VIRT;
    gpu.common = (u8 *)(uintptr_t)(control_base + caps->common_offset);
    gpu.notify = (u8 *)(uintptr_t)(control_base + caps->notify_offset);
    gpu.notify_length = caps->notify_length;
    gpu.notify_multiplier = caps->notify_multiplier;
    gpu.device_config = (volatile u32 *)(control_base + caps->device_offset);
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
    if (device_queue_size < 2U ||
        (device_queue_size & (u16)(device_queue_size - 1U)) != 0U)
        return -1;
    u16 requested_queue_size = device_queue_size < GPU_QUEUE_MAX
        ? device_queue_size : GPU_QUEUE_MAX;
    mmio_write16((volatile u16 *)(common + 24U), requested_queue_size);
    /* queue_size is read/write and the device may report a smaller usable
     * queue. Every descriptor/ring index and sync length must use the
     * negotiated value; a value larger than the driver requested (or a
     * non-power-of-two size) means the queue layout cannot be trusted. */
    u16 negotiated_queue_size = mmio_read16((volatile u16 *)(common + 24U));
    if (negotiated_queue_size < 2U ||
        negotiated_queue_size > requested_queue_size ||
        (negotiated_queue_size &
         (u16)(negotiated_queue_size - 1U)) != 0U)
        return -1;
    gpu.queue_size = negotiated_queue_size;
    if (os_virtq_init(&gpu.queue, gpu.descriptors, gpu.available, gpu.used,
                      gpu.queue_size) != 0) return -1;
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
        if (mmio_read16((volatile u16 *)&gpu.used->index) != gpu.queue.used_index)
            break;
        if (gpu_ticks() >= deadline) return -1;
        syscall1(SYS_YIELD, 0);
    }
    u32 id = 0U, length = 0U;
    if (os_virtq_pop(&gpu.queue, &id, &length) != 1 || id != 0U || !length ||
        length > response_capacity || gpu.queue.used_index != expected_used ||
        gpu.queue.outstanding != 0U)
        return -1;
    if (used_length) *used_length = length;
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
    u64 fence_id = gpu.next_fence_id;
    if (gpu.queue_faulted || !gpu.common || !command ||
        command_length < sizeof(gpu_ctrl_header_t) ||
        command_length > 2048U || !response || !response_capacity ||
        response_capacity < sizeof(gpu_ctrl_header_t) ||
        response_capacity > 2048U || gpu.queue_size < 2U ||
        !fence_id || fence_id == UINT64_MAX)
        return -1;
    const gpu_ctrl_header_t *input_header =
        (const gpu_ctrl_header_t *)command;
    if (input_header->flags || input_header->fence_id ||
        input_header->context_id || input_header->padding)
        return -1;
    u8 *command_page = (u8 *)gpu.command_region.cpu_address;
    if (!command_page ||
        command_length > GPU_PAGE_SIZE / 2U ||
        response_capacity > GPU_PAGE_SIZE / 2U)
        return -1;
    for (u32 i = 0; i < command_length; ++i)
        command_page[i] = ((const u8 *)command)[i];
    gpu_ctrl_header_t *submitted_header =
        (gpu_ctrl_header_t *)command_page;
    submitted_header->flags |= VIRTIO_GPU_FLAG_FENCE;
    submitted_header->fence_id = fence_id;
    gpu.next_fence_id = fence_id + 1U;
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
        os_virtq_prepare(&gpu.queue, 0U) != 0 ||
        gpu_dma_sync_range(gpu.available,
                           4U + sizeof(u16) * gpu.queue_size,
                           DMA_SYNC_FOR_DEVICE) != 0) {
        gpu.queue_faulted = 1U;
        return -1;
    }
    if (os_virtq_commit(&gpu.queue) != 0 ||
        gpu_dma_sync_range(gpu.available,
                           4U + sizeof(u16) * gpu.queue_size,
                           DMA_SYNC_FOR_DEVICE) != 0) {
        gpu.queue_faulted = 1U;
        return -1;
    }
    if (virtio_notify_control_queue() != 0) {
        gpu.queue_faulted = 1U;
        return -1;
    }
    u16 expected_used = (u16)(gpu.queue.used_index + 1U);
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
    const gpu_ctrl_header_t *reply_header =
        (const gpu_ctrl_header_t *)response;
    if (response_bytes < sizeof(*reply_header) ||
        reply_header->flags != VIRTIO_GPU_FLAG_FENCE ||
        reply_header->fence_id != fence_id) {
        gpu.queue_faulted = 1U;
        return -1;
    }
    if (response_length) *response_length = response_bytes;
    return 0;
}

static int gpu_mode_add(u32 width, u32 height, u32 flags) {
    if (width < 320U || height < 200U ||
        width > GPU_MODE_MAX_WIDTH || height > GPU_MODE_MAX_HEIGHT ||
        width > UINT32_MAX / 4U)
        return -1;
    u64 bytes = (u64)width * height * 4U;
    if (!gpu.max_frame_bytes || bytes > gpu.max_frame_bytes)
        return -1;
    for (u32 i = 0; i < gpu.mode_count; ++i) {
        if (gpu.modes[i].width == width && gpu.modes[i].height == height) {
            gpu.modes[i].flags |= flags;
            return (int)i;
        }
    }
    if (gpu.mode_count >= GPU_MAX_MODES) return -1;
    u32 index = gpu.mode_count++;
    gpu.modes[index] = (gpu_mode_t){
        .width = width,
        .height = height,
        .flags = flags,
    };
    return (int)index;
}

static int gpu_edid_checksum_valid(const u8 *block) {
    if (!block) return 0;
    u32 sum = 0;
    for (u32 i = 0; i < GPU_EDID_BLOCK_BYTES; ++i)
        sum = (sum + block[i]) & 0xFFU;
    return sum == 0U;
}

static int gpu_edid_timing_add(const u8 *descriptor, u32 preferred) {
    if (!descriptor) return -1;
    u32 clock_10khz = (u32)descriptor[0] |
                      ((u32)descriptor[1] << 8);
    if (!clock_10khz || (descriptor[17] & 0x80U)) return 0;
    u32 h_active = (u32)descriptor[2] |
                   (((u32)descriptor[4] & 0xF0U) << 4);
    u32 h_blank = (u32)descriptor[3] |
                  (((u32)descriptor[4] & 0x0FU) << 8);
    u32 v_active = (u32)descriptor[5] |
                   (((u32)descriptor[7] & 0xF0U) << 4);
    u32 v_blank = (u32)descriptor[6] |
                  (((u32)descriptor[7] & 0x0FU) << 8);
    if (!h_active || !h_blank || !v_active || !v_blank ||
        h_active > UINT32_MAX - h_blank ||
        v_active > UINT32_MAX - v_blank)
        return 0;
    return gpu_mode_add(h_active, v_active,
        preferred ? OS_GPU_OUTPUT_V2_MODE_FLAG_PREFERRED : 0U);
}

static int gpu_edid_cta_vic_add(u32 vic, u32 preferred) {
    u32 width = 0U, height = 0U;
    switch (vic) {
    case 1U: width = 640U; height = 480U; break;
    case 2U: case 3U: width = 720U; height = 480U; break;
    case 4U: case 19U: width = 1280U; height = 720U; break;
    case 16U: case 31U: case 32U: case 33U: case 34U:
        width = 1920U; height = 1080U; break;
    case 17U: case 18U: width = 720U; height = 576U; break;
    default:
        /* Interlaced formats, ultrawide/4K timings, and unknown VICs are
         * excluded from this bounded 2D framebuffer profile. */
        return 0;
    }
    return gpu_mode_add(width, height,
        preferred ? OS_GPU_OUTPUT_V2_MODE_FLAG_PREFERRED : 0U);
}

static int gpu_edid_cta_parse_modes(const u8 *extension) {
    if (!extension || extension[0] != 0x02U) return -1;
    u32 dtd_offset = extension[2];
    if (dtd_offset && (dtd_offset < 4U || dtd_offset > 127U)) return -1;
    u32 data_end = dtd_offset ? dtd_offset : 127U;
    u32 cursor = 4U;
    while (cursor < data_end) {
        u32 block_header = extension[cursor++];
        u32 tag = block_header >> 5;
        u32 length = block_header & 0x1FU;
        if (length > data_end - cursor) return -1;
        if (tag == 2U) {
            for (u32 i = 0; i < length; ++i) {
                u32 svd = extension[cursor + i];
                u32 vic = svd & 0x7FU;
                (void)gpu_edid_cta_vic_add(vic, svd >> 7);
            }
        }
        cursor += length;
    }
    if (dtd_offset) {
        for (u32 offset = dtd_offset; offset + 18U <= 127U;
             offset += 18U)
            (void)gpu_edid_timing_add(extension + offset, 0U);
    }
    return 0;
}

static int gpu_edid_parse_modes(const u8 *edid, u32 edid_bytes) {
    static const u8 header[8] = {0x00U, 0xFFU, 0xFFU, 0xFFU,
                                 0xFFU, 0xFFU, 0xFFU, 0x00U};
    if (!edid || edid_bytes < GPU_EDID_BLOCK_BYTES ||
        edid_bytes > GPU_EDID_MAX_BYTES ||
        (edid_bytes % GPU_EDID_BLOCK_BYTES))
        return -1;
    for (u32 i = 0; i < sizeof(header); ++i)
        if (edid[i] != header[i]) return -1;
    if (edid[18] != 1U || edid[19] > 4U) return -1;

    u32 block_count = 1U + edid[126];
    if (block_count > GPU_EDID_MAX_BYTES / GPU_EDID_BLOCK_BYTES ||
        edid_bytes != block_count * GPU_EDID_BLOCK_BYTES)
        return -1;
    for (u32 block = 0; block < block_count; ++block)
        if (!gpu_edid_checksum_valid(
                edid + block * GPU_EDID_BLOCK_BYTES))
            return -1;

    u32 first_dtd_preferred = edid[19] >= 3U && (edid[24] & 0x02U);
    for (u32 offset = 54U; offset + 18U <= 126U; offset += 18U) {
        int rc = gpu_edid_timing_add(edid + offset,
                                     offset == 54U && first_dtd_preferred);
        if (rc < 0 && gpu.mode_count >= GPU_MAX_MODES) break;
    }

    static const struct {
        u8 byte_offset;
        u8 mask;
        u16 width;
        u16 height;
    } established[] = {
        {35U, 0x80U, 720U, 400U}, {35U, 0x20U, 640U, 480U},
        {35U, 0x10U, 640U, 480U}, {35U, 0x08U, 640U, 480U},
        {35U, 0x04U, 640U, 480U}, {35U, 0x02U, 800U, 600U},
        {35U, 0x01U, 800U, 600U}, {36U, 0x80U, 800U, 600U},
        {36U, 0x40U, 800U, 600U}, {36U, 0x20U, 832U, 624U},
        {36U, 0x08U, 1024U, 768U}, {36U, 0x04U, 1024U, 768U},
        {36U, 0x02U, 1024U, 768U}, {36U, 0x01U, 1280U, 1024U},
        {37U, 0x80U, 1152U, 870U},
    };
    for (u32 i = 0; i < sizeof(established) / sizeof(established[0]); ++i)
        if (edid[established[i].byte_offset] & established[i].mask)
            (void)gpu_mode_add(established[i].width,
                               established[i].height, 0U);

    for (u32 i = 38U; i + 1U < 54U; i += 2U) {
        u32 encoded_width = edid[i];
        u32 encoded_aspect = (u32)edid[i + 1U] >> 6;
        u32 width, height;
        if ((encoded_width == 0x01U && edid[i + 1U] == 0x01U) ||
            encoded_width < 7U)
            continue;
        width = (encoded_width + 31U) * 8U;
        switch (encoded_aspect) {
        case 0U:
            height = edid[19] >= 3U ? width * 10U / 16U : width;
            break;
        case 1U: height = width * 3U / 4U; break;
        case 2U: height = width * 4U / 5U; break;
        default: height = width * 9U / 16U; break;
        }
        (void)gpu_mode_add(width, height, 0U);
    }

    for (u32 block = 1U; block < block_count; ++block) {
        const u8 *extension = edid + block * GPU_EDID_BLOCK_BYTES;
        if (extension[0] != 0x02U) continue;
        if (gpu_edid_cta_parse_modes(extension) != 0) return -1;
    }
    return 0;
}

static int virtio_read_edid_modes(void) {
    gpu.mode_count = 0U;
    if (gpu.edid_enabled) {
        gpu_get_edid_t request = {
            .header.type = GPU_CMD_GET_EDID,
            .scanout = gpu.scanout_id,
        };
        gpu_edid_response_t response = {0};
        u32 response_bytes = 0U;
        if (virtio_command(&request, sizeof(request), &response,
                           sizeof(response), &response_bytes) == 0 &&
            response.header.type == GPU_RESP_OK_EDID && !response.padding &&
            response.size >= GPU_EDID_BLOCK_BYTES &&
            response.size <= GPU_EDID_MAX_BYTES &&
            response_bytes >= sizeof(gpu_ctrl_header_t) + 2U * sizeof(u32) &&
            response.size <= response_bytes -
                (u32)sizeof(gpu_ctrl_header_t) - 2U * sizeof(u32)) {
            if (gpu_edid_parse_modes(response.edid, response.size) != 0)
                gpu.mode_count = 0U;
        } else if (gpu.queue_faulted) {
            return -1;
        }
    }

    int current = -1;
    for (u32 i = 0; i < gpu.mode_count; ++i) {
        if (gpu.modes[i].width == gpu.width &&
            gpu.modes[i].height == gpu.height) {
            current = (int)i;
            break;
        }
    }
    if (current < 0) {
        current = gpu_mode_add(gpu.width, gpu.height,
            OS_GPU_OUTPUT_V2_MODE_FLAG_PREFERRED);
        if (current < 0) return -1;
    }
    gpu.current_mode_index = (u32)current;
    gpu.modes[current].flags |= OS_GPU_OUTPUT_V2_MODE_FLAG_CURRENT;
    u32 has_preferred = 0U;
    for (u32 i = 0; i < gpu.mode_count; ++i)
        has_preferred |= (gpu.modes[i].flags &
                          OS_GPU_OUTPUT_V2_MODE_FLAG_PREFERRED) != 0U;
    if (!has_preferred)
        gpu.modes[current].flags |= OS_GPU_OUTPUT_V2_MODE_FLAG_PREFERRED;
    return 0;
}

static int virtio_query_display(gpu_display_info_response_t *response) {
    gpu_ctrl_header_t request = {.type = GPU_CMD_GET_DISPLAY_INFO};
    volatile u8 *response_bytes_ptr = (volatile u8 *)response;
    for (u32 byte = 0; byte < sizeof(*response); ++byte)
        response_bytes_ptr[byte] = 0;
    u32 response_bytes = 0;
    if (virtio_command(&request, sizeof(request), response,
                       sizeof(*response), &response_bytes) != 0 ||
        response_bytes < sizeof(*response) ||
        response->header.type != GPU_RESP_OK_DISPLAY_INFO)
        return -1;
#ifdef OS_VIRTIO_GPU_TEST_HOTPLUG
    gpu_test_hotplug_display(response);
#endif
    return 0;
}

static int gpu_scanout_valid(const gpu_display_one_t *scanout) {
    if (!scanout->enabled || scanout->width < 320U ||
        scanout->height < 200U || scanout->width > GPU_MODE_MAX_WIDTH ||
        scanout->height > GPU_MODE_MAX_HEIGHT ||
        gpu.dma.capacity_bytes <= 2U * GPU_PAGE_SIZE)
        return 0;
    return (u64)scanout->width * scanout->height * 4U <=
        gpu.dma.capacity_bytes - 2U * GPU_PAGE_SIZE;
}

static int virtio_read_display(void) {
    gpu_display_info_response_t response;
    if (virtio_query_display(&response) != 0 ||
        gpu.dma.capacity_bytes <= 2U * GPU_PAGE_SIZE)
        return -1;
    gpu.max_frame_bytes = gpu.dma.capacity_bytes - 2U * GPU_PAGE_SIZE;
    gpu.output_generation = 1U;
    gpu.topology_generation = 1U;
    for (u32 i = 0; i < GPU_MAX_SCANOUTS; ++i) {
        const gpu_display_one_t *scanout = &response.scanouts[i];
        if (!gpu_scanout_valid(scanout)) continue;
        gpu.connected = 1U;
        gpu.scanout_id = i;
        gpu.width = gpu.reported_width = scanout->width;
        gpu.height = gpu.reported_height = scanout->height;
        gpu.pitch = scanout->width * 4U;
        gpu.frame_bytes = (u64)gpu.pitch * gpu.height;
        return 0;
    }
    /* Keep the service alive so a later display event can connect a head. */
    gpu.scanout_id = UINT32_MAX;
    return 0;
}

static int virtio_resource_create(u32 resource_id, u32 width, u32 height,
                                 u32 frame_bytes, int *created_out) {
    if (!resource_id || !width || !height || !frame_bytes || !created_out ||
        frame_bytes > gpu.frame_region.length)
        return -1;
    *created_out = 0;
    gpu_resource_create_2d_t create = {
        .header.type = GPU_CMD_RESOURCE_CREATE_2D,
        .resource_id = resource_id,
        .format = GPU_FORMAT_B8G8R8X8_UNORM,
        .width = width,
        .height = height,
    };
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    if (virtio_command(&create, sizeof(create), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA)
        return -1;
    *created_out = 1;
    if (frame_bytes > UINT32_MAX) return -1;
    gpu_resource_attach_backing_t attach = {
        .header.type = GPU_CMD_RESOURCE_ATTACH_BACKING,
        .resource_id = resource_id,
        .entries = 1,
        .address = gpu.frame_region.iova,
        .length = frame_bytes,
    };
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&attach, sizeof(attach), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA)
        return -1;
    return 0;
}

static int virtio_resource_unref(u32 resource_id) {
    if (!resource_id) return -1;
    struct {
        gpu_ctrl_header_t header;
        u32 resource_id;
        u32 padding;
    } request = {
        .header.type = GPU_CMD_RESOURCE_UNREF,
        .resource_id = resource_id,
    };
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    if (virtio_command(&request, sizeof(request), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA)
        return -1;
    return 0;
}

static void virtio_discard_resource(u32 resource_id, int created) {
    if (!created) return;
    if (gpu.queue_faulted || virtio_resource_unref(resource_id) != 0)
        gpu.provider_failed = 1U;
}

static int virtio_create_surface(void) {
    int created = 0;
    if (!gpu.max_frame_bytes || gpu.max_frame_bytes > UINT32_MAX ||
        driver_dma_pool_alloc(&gpu.dma, gpu.max_frame_bytes, GPU_PAGE_SIZE,
                              &gpu.frame_region) != 0)
        return -1;
    gpu.next_resource_id = GPU_RESOURCE_ID;
    if (!gpu.connected) return 0;
    if (virtio_resource_create(GPU_RESOURCE_ID, gpu.width, gpu.height,
                               (u32)gpu.frame_bytes,
                               &created) != 0) {
        virtio_discard_resource(GPU_RESOURCE_ID, created);
        return -1;
    }
    gpu.resource_created = 1U;
    gpu.backing_attached = 1U;
    gpu.current_resource_id = GPU_RESOURCE_ID;
    gpu.next_resource_id = GPU_RESOURCE_ID + 1U;
    return 0;
}

static int virtio_select_scanout(u32 resource_id, u32 width, u32 height) {
    gpu_set_scanout_t request = {
        .header.type = GPU_CMD_SET_SCANOUT,
        .rect = {.x = 0, .y = 0, .width = width, .height = height},
        .scanout_id = gpu.scanout_id,
        .resource_id = resource_id,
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

static int virtio_transfer_and_flush(u32 resource_id, u32 width, u32 height,
                                    u32 pitch, u64 frame_bytes) {
    gpu_rect_t full = {.x = 0, .y = 0, .width = width,
                       .height = height};
    gpu_transfer_2d_t transfer = {
        .header.type = GPU_CMD_TRANSFER_TO_HOST_2D,
        .rect = full,
        .offset = 0,
        .resource_id = resource_id,
    };
    gpu_ctrl_header_t response = {0};
    u32 response_bytes = 0;
    if (frame_bytes > gpu.frame_region.length || pitch < width * 4U ||
        gpu_dma_sync_range(gpu.frame_region.cpu_address, frame_bytes,
                           DMA_SYNC_FOR_DEVICE) != 0 ||
        virtio_command(&transfer, sizeof(transfer), &response,
                       sizeof(response), &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA)
        return -1;
    gpu_resource_flush_t flush = {
        .header.type = GPU_CMD_RESOURCE_FLUSH,
        .rect = full,
        .resource_id = resource_id,
    };
    response = (gpu_ctrl_header_t){0};
    if (virtio_command(&flush, sizeof(flush), &response, sizeof(response),
                       &response_bytes) != 0 ||
        response_bytes < sizeof(response) ||
        response.type != GPU_RESP_OK_NODATA)
        return -1;
    return 0;
}

static int virtio_set_mode(u32 mode_index) {
    if (mode_index >= gpu.mode_count)
        return -1;
    const gpu_mode_t *mode = &gpu.modes[mode_index];
    u32 width = mode->width;
    u32 height = mode->height;
    u64 frame_bytes = (u64)width * height * 4U;
    if (!width || !height || frame_bytes > gpu.max_frame_bytes ||
        frame_bytes > gpu.frame_region.length)
        return -1;
    if (gpu.current_resource_id && width == gpu.width && height == gpu.height) {
        gpu.current_mode_index = mode_index;
        for (u32 i = 0; i < gpu.mode_count; ++i)
            gpu.modes[i].flags &= ~OS_GPU_OUTPUT_V2_MODE_FLAG_CURRENT;
        gpu.modes[mode_index].flags |= OS_GPU_OUTPUT_V2_MODE_FLAG_CURRENT;
        return 0;
    }
    if (!gpu.next_resource_id || gpu.output_generation == UINT32_MAX)
        return -1;

    u32 new_resource_id = gpu.next_resource_id++;
    int created = 0;
    if (virtio_resource_create(new_resource_id, width, height,
                               (u32)frame_bytes, &created) != 0) {
        virtio_discard_resource(new_resource_id, created);
        return -1;
    }
    u8 *frame = (u8 *)gpu.frame_region.cpu_address;
    for (u64 i = 0; i < frame_bytes; ++i) frame[i] = 0U;
    if (virtio_transfer_and_flush(new_resource_id, width, height,
                                 width * 4U, frame_bytes) != 0 ||
        virtio_select_scanout(new_resource_id, width, height) != 0) {
        virtio_discard_resource(new_resource_id, created);
        return -1;
    }

    u32 old_resource_id = gpu.current_resource_id;
    gpu.current_resource_id = new_resource_id;
    gpu.current_mode_index = mode_index;
    gpu.width = width;
    gpu.height = height;
    gpu.pitch = width * 4U;
    gpu.frame_bytes = frame_bytes;
    gpu.output_generation++;
    gpu.scanout_selected = 1U;
    for (u32 i = 0; i < gpu.mode_count; ++i)
        gpu.modes[i].flags &= ~OS_GPU_OUTPUT_V2_MODE_FLAG_CURRENT;
    gpu.modes[mode_index].flags |= OS_GPU_OUTPUT_V2_MODE_FLAG_CURRENT;
    if (old_resource_id && virtio_resource_unref(old_resource_id) != 0)
        gpu.provider_failed = 1U;
    return gpu.provider_failed ? -1 : 0;
}

/* The device may change its display configuration at any time. Clear the
 * event before querying so a change during the query remains pending. This
 * provider exposes the selected scanout and switches to another connected
 * scanout when the selected one disappears. */
static int virtio_refresh_display(void) {
    gpu_display_info_response_t display;
    if (!gpu.device_config) return -1;
    if (mmio_read32(gpu.device_config) & VIRTIO_GPU_EVENT_DISPLAY) {
        mmio_write32(gpu.device_config + 1U, VIRTIO_GPU_EVENT_DISPLAY);
        gpu.display_refresh_pending = 1U;
    }
    if (!gpu.display_refresh_pending) return 0;
    if (virtio_query_display(&display) != 0) return -1;
    u32 selected = UINT32_MAX;
    if (gpu.connected && gpu.scanout_id < GPU_MAX_SCANOUTS &&
        gpu_scanout_valid(&display.scanouts[gpu.scanout_id]))
        selected = gpu.scanout_id;
    if (selected == UINT32_MAX)
        for (u32 i = 0; i < GPU_MAX_SCANOUTS; ++i)
            if (gpu_scanout_valid(&display.scanouts[i])) {
                selected = i;
                break;
            }
    if (selected == UINT32_MAX && !gpu.connected) {
        gpu.display_refresh_pending = 0U;
        return 0;
    }
    if (gpu.output_generation == UINT32_MAX ||
        gpu.topology_generation == UINT64_MAX) {
        gpu.provider_failed = 1U;
        return -1;
    }
    if (selected == UINT32_MAX) {
        gpu.connected = 0U;
        gpu.scanout_selected = 0U;
        gpu.mode_count = 0U;
        ++gpu.output_generation;
        ++gpu.topology_generation;
        gpu.display_refresh_pending = 0U;
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: display disconnected", 0U);
        return 0;
    }

    u32 old_id = gpu.scanout_id, was_connected = gpu.connected;
    u32 old_width = gpu.width, old_height = gpu.height;
    u32 old_count = gpu.mode_count, old_index = gpu.current_mode_index;
    gpu_mode_t old_modes[GPU_MAX_MODES];
    for (u32 i = 0; i < old_count; ++i) old_modes[i] = gpu.modes[i];
    u32 reported_width = display.scanouts[selected].width;
    u32 reported_height = display.scanouts[selected].height;
    int adopt_reported = !was_connected || selected != old_id ||
        reported_width != gpu.reported_width ||
        reported_height != gpu.reported_height;
    gpu.scanout_id = selected;
    if (adopt_reported) {
        gpu.width = reported_width;
        gpu.height = reported_height;
    }
    int result = virtio_read_edid_modes();
    u32 target_index = gpu.current_mode_index;
    gpu.width = old_width;
    gpu.height = old_height;
    if (result != 0) goto rollback;
    int changed = !was_connected || selected != old_id ||
        reported_width != gpu.reported_width ||
        reported_height != gpu.reported_height || old_count != gpu.mode_count;
    if (!changed)
        for (u32 i = 0; i < old_count; ++i)
            if (old_modes[i].width != gpu.modes[i].width ||
                old_modes[i].height != gpu.modes[i].height ||
                old_modes[i].flags != gpu.modes[i].flags) {
                changed = 1;
                break;
            }
    if (!changed) {
        gpu.display_refresh_pending = 0U;
        return 0;
    }
    u32 old_generation = gpu.output_generation;
    if (virtio_set_mode(target_index) != 0) goto rollback;
    if ((!was_connected || selected != old_id) &&
        old_width == gpu.width && old_height == gpu.height &&
        virtio_select_scanout(gpu.current_resource_id, gpu.width,
                              gpu.height) != 0)
        goto rollback;
    if (gpu.output_generation == old_generation) ++gpu.output_generation;
    ++gpu.topology_generation;
    gpu.connected = 1U;
    gpu.reported_width = reported_width;
    gpu.reported_height = reported_height;
    gpu.display_refresh_pending = 0U;
    syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: display configuration changed",
             ((u64)gpu.width << 32) | gpu.height);
    return 0;

rollback:
    gpu.scanout_id = old_id;
    gpu.width = old_width;
    gpu.height = old_height;
    gpu.mode_count = old_count;
    gpu.current_mode_index = old_index;
    for (u32 i = 0; i < old_count; ++i) gpu.modes[i] = old_modes[i];
    return -1;
}

static int gpu_present_request(ipc_msg_t *request) {
    if (!request || !gpu.connected || !gpu.current_resource_id) return -1;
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
    if (virtio_transfer_and_flush(gpu.current_resource_id, gpu.width,
                                  gpu.height, gpu.pitch,
                                  gpu.frame_bytes) != 0)
        return -1;
    if (!gpu.scanout_selected &&
        virtio_select_scanout(gpu.current_resource_id, gpu.width,
                              gpu.height) != 0)
        return -1;
    if (!gpu.first_present_logged) {
        gpu.first_present_logged = 1U;
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-gpu: first frame presented",
                 ((u64)gpu.width << 32) | gpu.height);
    }
    return 0;
}

static int gpu_v2_control_request(ipc_msg_t *request, int gpu_ready) {
    if (!request || request->cap_handle != -1 || request->cap_rights ||
        request->cap_flags || request->reserved)
        return OS_GPU_OUTPUT_V2_STATUS_INVALID;
    if (!gpu_ready) return OS_GPU_OUTPUT_V2_STATUS_ERROR;

    if (request->label == OS_GPU_OUTPUT_V2_INFO_REQUEST_LABEL) {
        if (request->data[0] != os_gpu_output_v2_info_request_data() ||
            request->data[1] || request->data[2])
            return OS_GPU_OUTPUT_V2_STATUS_INVALID;
        request->data[1] = gpu.topology_generation;
        request->data[2] = os_gpu_output_v2_pack_info_metadata(
            gpu.connected ? 1U : 0U, OS_GPU_OUTPUT_V2_PROVIDER_FLAG_HOTPLUG |
            (gpu.mode_count > 1U ? OS_GPU_OUTPUT_V2_PROVIDER_FLAG_MODESET : 0U));
        return OS_GPU_OUTPUT_V2_STATUS_OK;
    }

    if (request->label == OS_GPU_OUTPUT_V2_OUTPUT_AT_REQUEST_LABEL) {
        if (request->data[1] > UINT32_MAX || request->data[2])
            return OS_GPU_OUTPUT_V2_STATUS_INVALID;
        if (request->data[0] != gpu.topology_generation)
            return OS_GPU_OUTPUT_V2_STATUS_STALE;
        if (!gpu.connected || request->data[1] != 0U)
            return OS_GPU_OUTPUT_V2_STATUS_NOT_FOUND;
        request->data[1] = os_gpu_output_v2_pack_output_ref(
            gpu.scanout_id, gpu.output_generation);
        u32 output_flags = OS_GPU_OUTPUT_V2_OUTPUT_FLAG_CONNECTED |
                           OS_GPU_OUTPUT_V2_OUTPUT_FLAG_PRIMARY;
        request->data[2] = os_gpu_output_v2_pack_output_info(
            gpu.mode_count, output_flags);
        return OS_GPU_OUTPUT_V2_STATUS_OK;
    }

    if (request->label == OS_GPU_OUTPUT_V2_MODE_AT_REQUEST_LABEL ||
        request->label == OS_GPU_OUTPUT_V2_SET_MODE_REQUEST_LABEL) {
        uint64_t output_ref = request->data[0];
        uint32_t mode_index = (uint32_t)request->data[1];
        if ((request->data[1] >> 32) || request->data[2])
            return OS_GPU_OUTPUT_V2_STATUS_INVALID;
        if (!gpu.connected) return OS_GPU_OUTPUT_V2_STATUS_STALE;
        if (os_gpu_output_v2_output_id(output_ref) != gpu.scanout_id)
            return OS_GPU_OUTPUT_V2_STATUS_NOT_FOUND;
        if (os_gpu_output_v2_output_generation(output_ref) !=
            gpu.output_generation)
            return OS_GPU_OUTPUT_V2_STATUS_STALE;
        if (mode_index >= gpu.mode_count)
            return OS_GPU_OUTPUT_V2_STATUS_NOT_FOUND;
        if (request->label == OS_GPU_OUTPUT_V2_MODE_AT_REQUEST_LABEL) {
            request->data[1] = os_gpu_output_pack_dimensions(
                gpu.modes[mode_index].width, gpu.modes[mode_index].height);
            request->data[2] = os_gpu_output_v2_pack_mode_info(
                0U, gpu.modes[mode_index].flags);
        } else {
            if (virtio_set_mode(mode_index) != 0)
                return gpu.provider_failed || gpu.queue_faulted
                    ? OS_GPU_OUTPUT_V2_STATUS_ERROR
                    : OS_GPU_OUTPUT_V2_STATUS_UNSUPPORTED;
            request->data[1] = gpu.output_generation;
            request->data[2] = mode_index;
        }
        return OS_GPU_OUTPUT_V2_STATUS_OK;
    }

    return OS_GPU_OUTPUT_V2_STATUS_INVALID;
}

static int gpu_v2_present_request(ipc_msg_t *request) {
    if (!request || request->label !=
                        OS_GPU_OUTPUT_V2_PRESENT_REQUEST_LABEL ||
        os_gpu_output_v2_output_id(request->data[0]) != gpu.scanout_id)
        return OS_GPU_OUTPUT_V2_STATUS_NOT_FOUND;
    if (!gpu.connected || os_gpu_output_v2_output_generation(request->data[0]) !=
        gpu.output_generation)
        return OS_GPU_OUTPUT_V2_STATUS_STALE;

    ipc_msg_t v1_request = *request;
    v1_request.label = OS_GPU_OUTPUT_PRESENT_REQUEST_LABEL;
    v1_request.data[0] = os_gpu_output_pack_dimensions(gpu.width,
                                                        gpu.height);
    v1_request.data[1] = request->data[1];
    return gpu_present_request(&v1_request) == 0
        ? OS_GPU_OUTPUT_V2_STATUS_OK : OS_GPU_OUTPUT_V2_STATUS_ERROR;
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
    if (!(features_high & (1U << (VIRTIO_F_VERSION_1 - 32U))) ||
        !(features_high & (1U << (VIRTIO_F_ACCESS_PLATFORM - 32U))))
        return -1;

    u32 selected_features_low = 0U;
    if (features_low & (1U << VIRTIO_GPU_F_EDID)) {
        selected_features_low |= 1U << VIRTIO_GPU_F_EDID;
        gpu.edid_enabled = 1U;
    }

    mmio_write32((volatile u32 *)(common + 8U), 0U);
    mmio_write32((volatile u32 *)(common + 12U), selected_features_low);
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
        info.class_code >> 16 != 0x03U) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: PCI identity rejected", 0U);
        return -1;
    }

    /* Disable legacy INTx; all queue completions are polled in Ring 3. */
    if (driver_pci_command_update(GPU_DEVICE_CAP, 1U << 10U, 0U) != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: PCI command update failed", 0U);
        return -1;
    }
    virtio_caps_t caps = {0};
    if (virtio_find_caps(&caps) != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: PCI capabilities rejected", 0U);
        return -1;
    }
    if (virtio_map_caps(&caps, &info) != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: capability mapping rejected", 0U);
        return -1;
    }
    if (caps.common_length < 56U) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: common cap too short",
                 caps.common_length);
        return -1;
    }

    if (driver_dma_pool_create(&gpu.dma, GPU_BROKER_CAP, GPU_DEVICE_CAP,
                               GPU_DMA_VIRT, GPU_DMA_PAGES, 512U,
                               DRIVER_DMA_BIDIRECTIONAL,
                               GPU_DMA_ADDRESS_BITS) != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: DMA pool setup failed", 0U);
        return -1;
    }
    gpu.next_fence_id = 1U;
    if (virtio_enable_device() != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: feature negotiation failed", 0U);
        return -1;
    }
    if (virtqueue_init() != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: queue setup failed", 0U);
        return -1;
    }
    if (syscall2(SYS_DEVICE_BUS_MASTER, GPU_DEVICE_CAP, 1U) != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: bus mastering denied", 0U);
        return -1;
    }
    gpu.device_started = 1;
    mmio_write8((volatile u8 *)gpu.common + 20U,
                VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER |
                VIRTIO_STATUS_FEATURES_OK | VIRTIO_STATUS_DRIVER_OK);
    if (wait_status_bit((volatile u8 *)gpu.common + 20U,
                        VIRTIO_STATUS_DRIVER_OK, 1) != 0)
        return -1;

    if (driver_dma_pool_alloc(&gpu.dma, GPU_PAGE_SIZE, GPU_PAGE_SIZE,
                              &gpu.command_region) != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: command buffer allocation failed", 0U);
        return -1;
    }
    if (virtio_read_display() != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: display info request failed", 0U);
        return -1;
    }
    if (gpu.connected && virtio_read_edid_modes() != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: EDID mode request failed", 0U);
        return -1;
    }
    if (virtio_create_surface() != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-gpu: surface setup failed", 0U);
        return -1;
    }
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
    gpu.device_config = 0;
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
        if (gpu_ready) {
#ifdef OS_VIRTIO_GPU_TEST_HOTPLUG
            gpu_test_hotplug_poll();
#endif
            (void)virtio_refresh_display();
            if (gpu.queue_faulted || gpu.provider_failed) {
                gpu_ready = 0;
                (void)gpu_shutdown();
            }
        }
        int64_t receive = (int64_t)syscall2(SYS_EP_TRY_RECV, GPU_ENDPOINT_CAP,
                                           (u64)(uintptr_t)&request);
        if (receive != 0) {
            /* Poll device configuration at most once per tick while idle.
             * The endpoint remains available for all existing clients. */
            (void)syscall1(SYS_SLEEP_TICKS, receive == -2 ? 1U : 10U);
            continue;
        }
        u64 request_label = request.label;
        int query_opcode = request_label ==
            OS_GPU_OUTPUT_QUERY_REQUEST_LABEL;
        int present_opcode = request_label ==
            OS_GPU_OUTPUT_PRESENT_REQUEST_LABEL;
        int v2_info_opcode = request_label ==
            OS_GPU_OUTPUT_V2_INFO_REQUEST_LABEL;
        int v2_output_opcode = request_label ==
            OS_GPU_OUTPUT_V2_OUTPUT_AT_REQUEST_LABEL;
        int v2_mode_opcode = request_label ==
            OS_GPU_OUTPUT_V2_MODE_AT_REQUEST_LABEL;
        int v2_set_mode_opcode = request_label ==
            OS_GPU_OUTPUT_V2_SET_MODE_REQUEST_LABEL;
        int v2_present_opcode = request_label ==
            OS_GPU_OUTPUT_V2_PRESENT_REQUEST_LABEL;
        int v2_control_opcode = v2_info_opcode || v2_output_opcode ||
            v2_mode_opcode || v2_set_mode_opcode;
        int query = query_opcode &&
            request.cap_handle == -1 && request.cap_flags == 0U &&
            request.cap_rights == 0U && request.reserved == 0U &&
            request.data[0] == os_gpu_output_query_request_data() &&
            request.data[1] == 0U && request.data[2] == 0U;
        int status = OS_GPU_OUTPUT_V2_STATUS_INVALID;
        if (query_opcode) {
            status = query && gpu_ready && gpu.connected ? 0 : -1;
        } else if (present_opcode) {
            status = gpu_ready ? gpu_present_request(&request) : -1;
        } else if (v2_control_opcode) {
            status = gpu_v2_control_request(&request, gpu_ready);
        } else if (v2_present_opcode) {
            status = gpu_ready ? gpu_v2_present_request(&request)
                               : OS_GPU_OUTPUT_V2_STATUS_ERROR;
        }
        if (gpu_ready && (gpu.queue_faulted || gpu.provider_failed)) {
            gpu_ready = 0;
            (void)gpu_shutdown();
        }
        if (request.cap_handle >= 0)
            (void)syscall2(SYS_CAP_REVOKE,
                           (u64)(u32)request.cap_handle,
                           GPU_CAP_REVOKE_MASK);
        if (query_opcode) {
            request.label = OS_GPU_OUTPUT_QUERY_REPLY_LABEL;
        } else if (present_opcode) {
            request.label = OS_GPU_OUTPUT_PRESENT_REPLY_LABEL;
        } else if (v2_info_opcode) {
            request.label = OS_GPU_OUTPUT_V2_INFO_REPLY_LABEL;
        } else if (v2_output_opcode) {
            request.label = OS_GPU_OUTPUT_V2_OUTPUT_AT_REPLY_LABEL;
        } else if (v2_mode_opcode) {
            request.label = OS_GPU_OUTPUT_V2_MODE_AT_REPLY_LABEL;
        } else if (v2_set_mode_opcode) {
            request.label = OS_GPU_OUTPUT_V2_SET_MODE_REPLY_LABEL;
        } else if (v2_present_opcode) {
            request.label = OS_GPU_OUTPUT_V2_PRESENT_REPLY_LABEL;
        }
        request.data[0] = v2_control_opcode || v2_present_opcode
            ? os_gpu_output_v2_pack_status(status)
            : os_gpu_output_pack_status(status);
        if (query_opcode) {
            request.data[1] = status == 0
                ? os_gpu_output_pack_dimensions(gpu.width, gpu.height) : 0U;
            request.data[2] = status == 0
                ? os_gpu_output_pack_format_limit(
                      OS_GPU_OUTPUT_PIXEL_FORMAT_XRGB8888,
                      gpu.dma.capacity_bytes - 2U * GPU_PAGE_SIZE)
                : 0U;
        } else if (present_opcode) {
            request.data[1] = os_gpu_output_present_sequence(request.data[2]);
            request.data[2] = 0U;
        } else if (v2_present_opcode) {
            request.data[1] = os_gpu_output_present_sequence(request.data[2]);
            request.data[2] = 0U;
        } else if (v2_info_opcode && status == OS_GPU_OUTPUT_V2_STATUS_OK) {
            /* data[1..2] were populated by gpu_v2_control_request(). */
        } else if (v2_output_opcode &&
                   status == OS_GPU_OUTPUT_V2_STATUS_OK) {
            /* data[1..2] were populated by gpu_v2_control_request(). */
        } else if ((v2_mode_opcode || v2_set_mode_opcode) &&
                   status == OS_GPU_OUTPUT_V2_STATUS_OK) {
            /* data[1..2] were populated by gpu_v2_control_request(). */
        } else if (v2_control_opcode) {
            request.data[1] = 0U;
            request.data[2] = 0U;
        } else if (!query_opcode) {
            request.data[1] = 0U;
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
_Static_assert(sizeof(gpu_mode_t) == 12,
               "VirtIO-GPU mode table layout changed");
_Static_assert(GPU_MAX_MODES <= OS_GPU_OUTPUT_V2_MAX_MODES,
               "VirtIO-GPU mode count exceeds GPU Output ABI v2");
_Static_assert(sizeof(gpu_get_edid_t) == 32,
               "VirtIO-GPU EDID request layout changed");
_Static_assert(sizeof(gpu_edid_response_t) == 1056,
               "VirtIO-GPU EDID response layout changed");
_Static_assert(sizeof(gpu_display_one_t) == 24,
               "VirtIO-GPU scanout descriptor layout changed");
_Static_assert(sizeof(virtq_desc_t) == 16,
               "VirtIO descriptor layout changed");
