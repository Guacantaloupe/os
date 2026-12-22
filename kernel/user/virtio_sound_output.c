/*
 * Capability-isolated x86-64 VirtIO-Sound playback service.
 *
 * This first slice drives stream 0 only: interleaved stereo S16_LE at 48 kHz,
 * using the modern VirtIO PCI transport. The endpoint and Memory Broker are
 * installed only into the trusted compositor/audio service. Application PCM
 * objects are mapped read-only, copied into a device-read-only DMA pool, and
 * held until the TX descriptor completes.
 */

#include "../include/abi/syscall.h"
#include "../include/abi/audio_output.h"
#include "driver_dma_pool.h"
#include "driver_mmio.h"
#include "driver_pci.h"
#include "virtio_split_queue.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long u64;

#define SND_DEVICE_CAP 0U
#define SND_MMIO_CAP 1U
#define SND_CONTROL_BAR 4U
#define SND_BROKER_CAP 2U
#define SND_ENDPOINT_CAP 3U

#define SND_MMIO_VIRT 0x40000000ULL
#define SND_QUEUE_DMA_VIRT 0x20000000ULL
#define SND_PCM_DMA_VIRT 0x21000000ULL
#define SND_SOURCE_VIRT 0x30000000ULL
#define SND_PAGE_SIZE 4096ULL
#define SND_MMIO_PAGES 4ULL
#define SND_QUEUE_DMA_PAGES 8ULL
#define SND_PCM_DMA_PAGES 4ULL
#define SND_QUEUE_SIZE 4U
#define SND_QUEUE_COUNT 4U
#define SND_CONTROL_REQUEST_OFFSET 0U
#define SND_CONTROL_RESPONSE_OFFSET 2048U
#define SND_TX_HEADER_OFFSET 1024U
#define SND_TX_STATUS_OFFSET 1028U
#define SND_CONTROL_MAX_BYTES 1024U
#define SND_TIMEOUT_TICKS 1200ULL
#define SND_RECEIVED_CAP_REVOKE_MASK \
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

#define VIRTIO_SND_R_PCM_INFO 0x0100U
#define VIRTIO_SND_R_PCM_SET_PARAMS 0x0101U
#define VIRTIO_SND_R_PCM_PREPARE 0x0102U
#define VIRTIO_SND_R_PCM_RELEASE 0x0103U
#define VIRTIO_SND_R_PCM_START 0x0104U
#define VIRTIO_SND_R_PCM_STOP 0x0105U
#define VIRTIO_SND_S_OK 0x8000U
#define VIRTIO_SND_S_BAD_MSG 0x8001U
#define VIRTIO_SND_S_NOT_SUPP 0x8002U
#define VIRTIO_SND_S_IO_ERR 0x8003U
#define VIRTIO_SND_D_OUTPUT 0U
#define VIRTIO_SND_PCM_FMT_S16 5U
#define VIRTIO_SND_PCM_RATE_48000 7U
#define VIRTIO_SND_EVT_JACK_CONNECTED 0x1000U
#define VIRTIO_SND_EVT_JACK_DISCONNECTED 0x1001U
#define VIRTIO_SND_EVT_PCM_PERIOD_ELAPSED 0x1100U
#define VIRTIO_SND_EVT_PCM_XRUN 0x1101U
#define VIRTIO_SND_PCM_FEATURES_MASK 0x1FU
#define VIRTIO_SND_PCM_FORMATS_MASK 0x00FFFFFFULL
#define VIRTIO_SND_PCM_RATES_MASK 0x00003FFFULL

enum { VQ_DESC_NEXT = 1U, VQ_DESC_WRITE = 2U };

typedef os_virtq_desc_t virtq_desc_t;

typedef struct {
    u16 flags;
    u16 index;
    u16 ring[SND_QUEUE_SIZE];
} virtq_avail_t;

typedef os_virtq_used_element_t virtq_used_element_t;

typedef struct {
    u16 flags;
    u16 index;
    virtq_used_element_t ring[SND_QUEUE_SIZE];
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
    u32 index;
    u16 size;
    u16 notify_offset;
    virtq_desc_t *descriptors;
    virtq_avail_t *available;
    virtq_used_t *used;
    os_virtq_t ring;
    driver_dma_region_t region;
} snd_queue_t;

typedef struct {
    u32 code;
    u32 stream_id;
} snd_pcm_header_t;

typedef struct {
    u32 status;
    u32 latency_bytes;
} snd_pcm_status_t;

typedef struct {
    u32 code;
    u32 start_id;
    u32 count;
    u32 size;
} snd_query_info_t;

typedef struct {
    u32 hda_fn_nid;
    u32 features;
    u64 formats;
    u64 rates;
    u8 direction;
    u8 channels_min;
    u8 channels_max;
    u8 padding[5];
} snd_pcm_info_t;

typedef struct {
    snd_pcm_header_t hdr;
    u32 buffer_bytes;
    u32 period_bytes;
    u32 features;
    u8 channels;
    u8 format;
    u8 rate;
    /* The wire structure ends with one padding byte (24 bytes total). */
    u8 padding;
} snd_pcm_set_params_t;

typedef struct {
    volatile u8 *common;
    volatile u8 *notify;
    volatile u8 *device_config;
    u32 notify_length;
    u32 notify_multiplier;
    u32 streams;
    u32 jacks;
    u32 chmaps;
    driver_dma_pool_t queue_dma;
    driver_dma_pool_t pcm_dma;
    driver_mmio_mapping_t mmio;
    snd_queue_t queues[SND_QUEUE_COUNT];
    driver_dma_region_t control_region;
    driver_dma_region_t event_region;
    driver_dma_region_t pending_pcm;
    u32 control_region_live;
    u32 event_region_live;
    u32 pending_pcm_live;
    u32 device_bus_master;
    u32 driver_ok;
    u32 stream_prepared;
    u32 stream_running;
    u32 device_faulted;
    u32 queue_faulted;
} snd_state_t;

static snd_state_t snd = {
    .queue_dma = DRIVER_DMA_POOL_INITIALIZER,
    .pcm_dma = DRIVER_DMA_POOL_INITIALIZER,
    .mmio = DRIVER_MMIO_MAPPING_INITIALIZER,
    .control_region = DRIVER_DMA_REGION_INITIALIZER,
    .event_region = DRIVER_DMA_REGION_INITIALIZER,
    .pending_pcm = DRIVER_DMA_REGION_INITIALIZER,
};

static inline u64 snd_ticks(void) {
    return syscall1(SYS_CLOCK_TICKS, 0);
}

static inline void snd_fence(void) {
    __asm__ volatile("mfence" ::: "memory");
}

static u32 snd_read_le32(const u8 *bytes) {
    return (u32)bytes[0] | ((u32)bytes[1] << 8) |
        ((u32)bytes[2] << 16) | ((u32)bytes[3] << 24);
}

static u64 snd_read_le64(const u8 *bytes) {
    return (u64)snd_read_le32(bytes) |
        ((u64)snd_read_le32(bytes + 4U) << 32);
}

static inline u8 mmio_read8(const volatile u8 *address) {
    return *address;
}

static inline u16 mmio_read16(const volatile u16 *address) {
    return *address;
}

static inline u32 mmio_read32(const volatile u32 *address) {
    return *address;
}

static inline void mmio_write8(volatile u8 *address, u8 value) {
    *address = value;
    snd_fence();
}

static inline void mmio_write16(volatile u16 *address, u16 value) {
    *address = value;
    snd_fence();
}

static inline void mmio_write32(volatile u32 *address, u32 value) {
    *address = value;
    snd_fence();
}

static inline void mmio_write64(volatile u64 *address, u64 value) {
    address[0] = value;
    snd_fence();
}

static int snd_dma_sync(driver_dma_pool_t *pool, const void *address,
                        u64 length, u64 direction) {
    u64 iova = 0;
    /* Validate against the live lease, not merely the backing object: a
     * pointer in unallocated pool space or spanning two leases must never be
     * translated into a device address or synchronized. */
    if (!pool || !address || !length ||
        driver_dma_pool_iova_for_range(pool, address, length, &iova) != 0 ||
        iova < pool->backing.iova)
        return -1;
    u64 offset = iova - pool->backing.iova;
    if (offset > pool->capacity_bytes ||
        length > pool->capacity_bytes - offset)
        return -1;
    return syscall5(SYS_DMA_SYNC, SND_DEVICE_CAP, pool->backing.iova,
                    offset, length, direction) == 0 ? 0 : -1;
}

static int virtio_cap_read(u8 capability, u8 capability_length,
                           u8 *bar_out, u32 *offset_out,
                           u32 *length_out, u32 *extra_out) {
    u32 bar = 0, offset = 0, length = 0, extra = 0;
    if (capability_length < 16U ||
        driver_pci_config_read(SND_DEVICE_CAP, capability + 4U, 8U,
                               &bar) != 0 ||
        driver_pci_config_read(SND_DEVICE_CAP, capability + 8U, 32U,
                               &offset) != 0 ||
        driver_pci_config_read(SND_DEVICE_CAP, capability + 12U, 32U,
                               &length) != 0 ||
        !length || offset > UINT32_MAX - length)
        return -1;
    if (capability_length >= 20U &&
        driver_pci_config_read(SND_DEVICE_CAP, capability + 16U, 32U,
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
    if (driver_pci_find_capability(SND_DEVICE_CAP,
                                   PCI_CAP_VENDOR_SPECIFIC,
                                   &pointer) != 0)
        return -1;
    u8 visited[32] = {0};
    for (u32 count = 0; pointer && count < 48U; ++count) {
        if (pointer < 0x40U || pointer > 0xFCU || (pointer & 3U))
            return -1;
        u32 slot = (pointer - 0x40U) / 4U;
        u8 mask = (u8)(1U << (slot & 7U));
        if (visited[slot >> 3] & mask) return -1;
        visited[slot >> 3] |= mask;

        u32 id = 0, next = 0, capability_length = 0, type = 0;
        if (driver_pci_config_read(SND_DEVICE_CAP, pointer, 8U, &id) != 0 ||
            driver_pci_config_read(SND_DEVICE_CAP, pointer + 1U, 8U,
                                   &next) != 0)
            return -1;
        if (id != PCI_CAP_VENDOR_SPECIFIC) {
            pointer = (u8)next;
            continue;
        }
        if (driver_pci_config_read(SND_DEVICE_CAP, pointer + 2U, 8U,
                                   &capability_length) != 0 ||
            driver_pci_config_read(SND_DEVICE_CAP, pointer + 3U, 8U,
                                   &type) != 0)
            return -1;
        if (capability_length < 3U ||
            pointer + capability_length > 0x100U)
            return -1;
        if (type != VIRTIO_PCI_CAP_COMMON && type != VIRTIO_PCI_CAP_NOTIFY &&
            type != VIRTIO_PCI_CAP_DEVICE) {
            pointer = (u8)next;
            continue;
        }
        if (capability_length < (type == VIRTIO_PCI_CAP_NOTIFY ? 20U : 16U))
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
    if (!device || bar != SND_CONTROL_BAR || !length ||
        !(device->bars[bar].flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (device->bars[bar].flags & KERNEL_DEVICE_BAR_IO) ||
        offset > device->bars[bar].size ||
        length > device->bars[bar].size - offset ||
        offset > SND_MMIO_PAGES * SND_PAGE_SIZE ||
        length > SND_MMIO_PAGES * SND_PAGE_SIZE - offset)
        return 0;
    return 1;
}

static int virtio_map_caps(const virtio_caps_t *caps,
                           const kernel_device_info_t *device) {
    if (!caps || !device || caps->common_bar != SND_CONTROL_BAR ||
        caps->notify_bar != SND_CONTROL_BAR || caps->device_bar != SND_CONTROL_BAR ||
        !virtio_cap_in_grant(caps->common_bar, caps->common_offset,
                             caps->common_length, device) ||
        !virtio_cap_in_grant(caps->notify_bar, caps->notify_offset,
                             caps->notify_length, device) ||
        !virtio_cap_in_grant(caps->device_bar, caps->device_offset,
                             caps->device_length, device)) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-sound: capability exceeds BAR grant",
                 device ? device->bars[SND_CONTROL_BAR].size : 0U);
        return -1;
    }
    if (driver_mmio_mapping_create(SND_MMIO_CAP, SND_MMIO_VIRT, 0,
                                   SND_MMIO_PAGES, MMIO_MAP_WRITE,
                                   &snd.mmio) != 0) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-sound: MMIO map failed",
                 snd.mmio.object_cap);
        return -1;
    }
    volatile u8 *base = (volatile u8 *)(uintptr_t)SND_MMIO_VIRT;
    snd.common = base + caps->common_offset;
    snd.notify = base + caps->notify_offset;
    snd.device_config = base + caps->device_offset;
    snd.notify_length = caps->notify_length;
    snd.notify_multiplier = caps->notify_multiplier;
    return 0;
}

static int virtio_enable_device(void) {
    volatile u8 *common = (volatile u8 *)snd.common;
    if (!common) return -1;
    mmio_write8(common + 20U, 0U);
    u64 deadline = snd_ticks() + SND_TIMEOUT_TICKS;
    while (mmio_read8(common + 20U) != 0U) {
        if (snd_ticks() >= deadline) return -1;
        syscall1(SYS_YIELD, 0);
    }
    mmio_write8(common + 20U, VIRTIO_STATUS_ACKNOWLEDGE);
    mmio_write8(common + 20U,
                VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER);

    mmio_write32((volatile u32 *)(common + 0U), 1U);
    u32 features_high = mmio_read32((volatile u32 *)(common + 4U));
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

static int snd_dma_address(driver_dma_pool_t *pool, const void *address,
                           u64 length, u64 *iova_out) {
    if (!pool || !address || !length || !iova_out ||
        driver_dma_pool_iova_for_range(pool, address, length, iova_out) != 0)
        return -1;
    return 0;
}

static int virtio_queue_configure(u32 index) {
    volatile u8 *common = (volatile u8 *)snd.common;
    snd_queue_t *queue = &snd.queues[index];
    mmio_write16((volatile u16 *)(common + 22U), (u16)index);
    u16 maximum = mmio_read16((volatile u16 *)(common + 24U));
    if (maximum < SND_QUEUE_SIZE) return -1;
    queue->size = SND_QUEUE_SIZE;
    if (os_virtq_init(&queue->ring, queue->descriptors, queue->available,
                      queue->used, queue->size) != 0) return -1;
    mmio_write16((volatile u16 *)(common + 24U), queue->size);
    if (mmio_read16((volatile u16 *)(common + 24U)) != queue->size)
        return -1;
    mmio_write16((volatile u16 *)(common + 26U), UINT16_MAX);
    queue->notify_offset = mmio_read16((volatile u16 *)(common + 30U));

    u64 descriptor_iova = 0, available_iova = 0, used_iova = 0;
    if (snd_dma_address(&snd.queue_dma, queue->descriptors,
                        sizeof(virtq_desc_t) * queue->size,
                        &descriptor_iova) != 0 ||
        snd_dma_address(&snd.queue_dma, queue->available,
                        4U + sizeof(u16) * queue->size,
                        &available_iova) != 0 ||
        snd_dma_address(&snd.queue_dma, queue->used,
                        4U + sizeof(virtq_used_element_t) * queue->size,
                        &used_iova) != 0 ||
        (descriptor_iova & 15U) || (available_iova & 1U) ||
        (used_iova & 3U))
        return -1;
    if (snd_dma_sync(&snd.queue_dma, queue->region.cpu_address,
                     SND_PAGE_SIZE, DMA_SYNC_FOR_DEVICE) != 0)
        return -1;
    mmio_write64((volatile u64 *)(common + 32U), descriptor_iova);
    mmio_write64((volatile u64 *)(common + 40U), available_iova);
    mmio_write64((volatile u64 *)(common + 48U), used_iova);
    mmio_write16((volatile u16 *)(common + 28U), 1U);
    if (mmio_read16((volatile u16 *)(common + 28U)) != 1U) return -1;
    queue->index = index;
    return 0;
}

static int virtio_notify_queue(const snd_queue_t *queue) {
    u64 byte_offset = (u64)queue->notify_offset * snd.notify_multiplier;
    if (!snd.notify || byte_offset > snd.notify_length ||
        sizeof(u16) > snd.notify_length - byte_offset)
        return -1;
    mmio_write16((volatile u16 *)(snd.notify + byte_offset),
                 (u16)queue->index);
    return 0;
}

static int virtio_queue_publish(snd_queue_t *queue, u16 head) {
    if (!queue || head >= queue->size || queue->ring.outstanding != 0U)
        return -1;
    if (snd_dma_sync(&snd.queue_dma, queue->descriptors,
                     sizeof(virtq_desc_t) * queue->size,
                     DMA_SYNC_FOR_DEVICE) != 0)
        return -1;
    if (os_virtq_prepare(&queue->ring, head) != 0 ||
        snd_dma_sync(&snd.queue_dma, queue->available,
                     4U + sizeof(u16) * queue->size,
                     DMA_SYNC_FOR_DEVICE) != 0)
        return -1;
    if (os_virtq_commit(&queue->ring) != 0 ||
        snd_dma_sync(&snd.queue_dma, queue->available,
                     4U + sizeof(u16) * queue->size,
                     DMA_SYNC_FOR_DEVICE) != 0 ||
        virtio_notify_queue(queue) != 0)
        return -1;
    return 0;
}

static int snd_event_poll_internal(void);

static int virtio_queue_wait(snd_queue_t *queue, u16 expected_id,
                             u32 minimum_length, u32 maximum_length,
                             u32 *length_out) {
    if (!queue || !queue->used || !minimum_length ||
        maximum_length < minimum_length)
        return -1;
    u64 used_bytes = 4U + sizeof(virtq_used_element_t) * queue->size;
    u64 deadline = snd_ticks() + SND_TIMEOUT_TICKS;
    u16 expected_index = (u16)(queue->ring.used_index + 1U);
    for (;;) {
        if (snd_dma_sync(&snd.queue_dma, queue->used, used_bytes,
                         DMA_SYNC_FOR_CPU) != 0)
            return -1;
        u16 actual_index = mmio_read16(&queue->used->index);
        if (actual_index == expected_index) break;
        if (actual_index != queue->ring.used_index || snd_ticks() >= deadline)
            return -1;
        syscall1(SYS_YIELD, 0);
        if ((queue == &snd.queues[0] || queue == &snd.queues[2]) &&
            snd_event_poll_internal() != 0) {
            snd.device_faulted = 1U;
            return -1;
        }
    }
    u32 id = 0U, length = 0U;
    if (os_virtq_pop(&queue->ring, &id, &length) != 1 || id != expected_id ||
        length < minimum_length || length > maximum_length ||
        queue->ring.used_index != expected_index || queue->ring.outstanding) {
        return -1;
    }
    if (length_out) *length_out = length;
    return 0;
}

static int snd_event_poll_internal(void) {
    snd_queue_t *queue = &snd.queues[1];
    u64 used_bytes = 4U + sizeof(virtq_used_element_t) * queue->size;
    if (!snd.driver_ok || !queue->used ||
        snd_dma_sync(&snd.queue_dma, queue->used, used_bytes,
                     DMA_SYNC_FOR_CPU) != 0)
        return -1;
    u16 actual_index = mmio_read16(&queue->used->index);
    if (actual_index == queue->ring.used_index) return 0;
    u16 expected_index = (u16)(queue->ring.used_index + 1U);
    if (actual_index != expected_index) return -1;
    u32 id = 0U, length = 0U;
    if (os_virtq_pop(&queue->ring, &id, &length) != 1 || id != 0U || length != 8U ||
        queue->ring.outstanding ||
        !snd.event_region_live ||
        snd_dma_sync(&snd.queue_dma, snd.event_region.cpu_address, 8U,
                     DMA_SYNC_FOR_CPU) != 0)
        return -1;
    const u32 *event = (const u32 *)snd.event_region.cpu_address;
    u32 code = event[0], data = event[1];
    if ((code == VIRTIO_SND_EVT_JACK_CONNECTED ||
         code == VIRTIO_SND_EVT_JACK_DISCONNECTED) && data >= snd.jacks)
        return -1;
    if ((code == VIRTIO_SND_EVT_PCM_PERIOD_ELAPSED ||
         code == VIRTIO_SND_EVT_PCM_XRUN) && data >= snd.streams)
        return -1;
    if (code != VIRTIO_SND_EVT_JACK_CONNECTED &&
        code != VIRTIO_SND_EVT_JACK_DISCONNECTED &&
        code != VIRTIO_SND_EVT_PCM_PERIOD_ELAPSED &&
        code != VIRTIO_SND_EVT_PCM_XRUN)
        return -1;
    if (snd_dma_sync(&snd.queue_dma, snd.event_region.cpu_address, 8U,
                     DMA_SYNC_FOR_DEVICE) != 0)
        return -1;
    if (virtio_queue_publish(queue, 0U) != 0) return -1;
    return 0;
}

static int virtio_control_request(const void *request, u32 request_length,
                                  void *response, u32 response_capacity,
                                  u32 *response_length) {
    snd_queue_t *queue = &snd.queues[0];
    if (!snd.driver_ok || snd.queue_faulted || !request || !response ||
        !request_length || request_length > SND_CONTROL_MAX_BYTES ||
        !response_capacity || response_capacity > SND_CONTROL_MAX_BYTES)
        return -1;
    u8 *page = (u8 *)snd.control_region.cpu_address;
    u8 *response_page = page + SND_CONTROL_RESPONSE_OFFSET;
    for (u32 i = 0; i < request_length; ++i)
        page[SND_CONTROL_REQUEST_OFFSET + i] = ((const u8 *)request)[i];
    for (u32 i = 0; i < response_capacity; ++i) response_page[i] = 0;

    u64 request_iova = 0, response_iova = 0;
    if (snd_dma_address(&snd.queue_dma,
                        page + SND_CONTROL_REQUEST_OFFSET,
                        request_length, &request_iova) != 0 ||
        snd_dma_address(&snd.queue_dma, response_page, response_capacity,
                        &response_iova) != 0)
        goto fault;
    if (snd_dma_sync(&snd.queue_dma,
                     page + SND_CONTROL_REQUEST_OFFSET,
                     request_length, DMA_SYNC_FOR_DEVICE) != 0 ||
        snd_dma_sync(&snd.queue_dma, response_page,
                     response_capacity, DMA_SYNC_FOR_DEVICE) != 0)
        goto fault;
    queue->descriptors[0] = (virtq_desc_t){
        .address = request_iova,
        .length = request_length,
        .flags = VQ_DESC_NEXT,
        .next = 1U,
    };
    queue->descriptors[1] = (virtq_desc_t){
        .address = response_iova,
        .length = response_capacity,
        .flags = VQ_DESC_WRITE,
        .next = 0U,
    };
    if (virtio_queue_publish(queue, 0U) != 0) goto fault;
    u32 completed_bytes = 0;
    if (virtio_queue_wait(queue, 0U, sizeof(u32), response_capacity,
                          &completed_bytes) != 0 ||
        snd_dma_sync(&snd.queue_dma, response_page, completed_bytes,
                     DMA_SYNC_FOR_CPU) != 0)
        goto fault;
    for (u32 i = 0; i < completed_bytes; ++i)
        ((u8 *)response)[i] = response_page[i];
    if (response_length) *response_length = completed_bytes;
    return 0;

fault:
    snd.queue_faulted = 1U;
    return -1;
}

static int snd_pcm_command(u32 code) {
    snd_pcm_header_t request = {.code = code, .stream_id = 0U};
    u32 response = 0, response_length = 0;
    if (virtio_control_request(&request, sizeof(request), &response,
                               sizeof(response), &response_length) != 0 ||
        response_length != sizeof(response) || response != VIRTIO_SND_S_OK)
        return -1;
    return 0;
}

static int snd_query_stream_zero(void) {
    snd_query_info_t request = {
        .code = VIRTIO_SND_R_PCM_INFO,
        .start_id = 0U,
        .count = 1U,
        .size = sizeof(snd_pcm_info_t),
    };
    u8 response[sizeof(u32) + sizeof(snd_pcm_info_t)] = {0};
    u32 response_length = 0;
    if (virtio_control_request(&request, sizeof(request), response,
                               sizeof(response), &response_length) != 0 ||
        response_length != sizeof(response) ||
        snd_read_le32(response) != VIRTIO_SND_S_OK)
        return -1;
    const u8 *info = response + sizeof(u32);
    u32 features = snd_read_le32(info + 4U);
    u64 formats = snd_read_le64(info + 8U);
    u64 rates = snd_read_le64(info + 16U);
    u8 channels_min = info[25U];
    u8 channels_max = info[26U];
    if (info[24U] != VIRTIO_SND_D_OUTPUT ||
        (features & ~VIRTIO_SND_PCM_FEATURES_MASK) ||
        (formats & ~VIRTIO_SND_PCM_FORMATS_MASK) ||
        (rates & ~VIRTIO_SND_PCM_RATES_MASK) ||
        !channels_min || channels_max < channels_min ||
        channels_min > OS_AUDIO_OUTPUT_CHANNELS ||
        channels_max < OS_AUDIO_OUTPUT_CHANNELS ||
        !(formats & (1ULL << VIRTIO_SND_PCM_FMT_S16)) ||
        !(rates & (1ULL << VIRTIO_SND_PCM_RATE_48000)))
        return -1;
    for (u32 i = 27U; i < 32U; ++i)
        if (info[i]) return -1;
    return 0;
}

static int snd_configure_stream(void) {
    snd_pcm_set_params_t request = {
        .hdr = {.code = VIRTIO_SND_R_PCM_SET_PARAMS, .stream_id = 0U},
        .buffer_bytes = OS_AUDIO_OUTPUT_MAX_FRAMES *
                        OS_AUDIO_OUTPUT_FRAME_BYTES,
        .period_bytes = OS_AUDIO_OUTPUT_MAX_FRAMES *
                        OS_AUDIO_OUTPUT_FRAME_BYTES,
        .features = 0U,
        .channels = OS_AUDIO_OUTPUT_CHANNELS,
        .format = VIRTIO_SND_PCM_FMT_S16,
        .rate = VIRTIO_SND_PCM_RATE_48000,
        .padding = 0,
    };
    u32 response = 0, response_length = 0;
    if (virtio_control_request(&request, sizeof(request), &response,
                               sizeof(response), &response_length) != 0 ||
        response_length != sizeof(response) || response != VIRTIO_SND_S_OK ||
        snd_pcm_command(VIRTIO_SND_R_PCM_PREPARE) != 0)
        return -1;
    snd.stream_prepared = 1U;
    if (snd_pcm_command(VIRTIO_SND_R_PCM_START) != 0) return -1;
    snd.stream_running = 1U;
    return 0;
}

static int snd_event_queue_arm(void) {
    snd_queue_t *queue = &snd.queues[1];
    u64 event_iova = 0;
    if (!snd.event_region_live ||
        snd_dma_address(&snd.queue_dma, snd.event_region.cpu_address, 8U,
                        &event_iova) != 0 ||
        snd_dma_sync(&snd.queue_dma, snd.event_region.cpu_address, 8U,
                     DMA_SYNC_FOR_DEVICE) != 0)
        return -1;
    queue->descriptors[0] = (virtq_desc_t){
        .address = event_iova,
        .length = 8U,
        .flags = VQ_DESC_WRITE,
        .next = 0U,
    };
    return virtio_queue_publish(queue, 0U);
}

static int snd_start_error(const char *stage) {
    syscall2(SYS_DEBUG_U64, (u64)(uintptr_t)stage, 0U);
    return -1;
}

static int virtio_sound_start(void) {
    kernel_device_info_t info = {0};
    if (driver_pci_get_info(SND_DEVICE_CAP, &info) != 0 ||
        info.vendor_id != 0x1AF4U || info.device_id != 0x1059U ||
        info.class_code != 0x040100U ||
        !(info.bars[SND_CONTROL_BAR].flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (info.bars[SND_CONTROL_BAR].flags & KERNEL_DEVICE_BAR_IO) ||
        info.bars[SND_CONTROL_BAR].size < SND_MMIO_PAGES * SND_PAGE_SIZE)
        return snd_start_error("virtio-sound: invalid PCI device or BAR");

    if (driver_pci_command_update(SND_DEVICE_CAP, 1U << 10U, 0U) != 0)
        return snd_start_error("virtio-sound: PCI command failed");
    virtio_caps_t caps = {0};
    if (virtio_find_caps(&caps) != 0)
        return snd_start_error("virtio-sound: PCI capability discovery failed");
    if (virtio_map_caps(&caps, &info) != 0 ||
        caps.common_length < 56U || caps.device_length < 12U) {
        syscall2(SYS_DEBUG_U64, (u64)"virtio-sound: capability BARs",
                 ((u64)caps.common_bar << 16) | ((u64)caps.notify_bar << 8) |
                 caps.device_bar);
        syscall2(SYS_DEBUG_U64, (u64)"virtio-sound: common offset/length",
                 ((u64)caps.common_offset << 32) | caps.common_length);
        syscall2(SYS_DEBUG_U64, (u64)"virtio-sound: notify offset/length",
                 ((u64)caps.notify_offset << 32) | caps.notify_length);
        syscall2(SYS_DEBUG_U64, (u64)"virtio-sound: device offset/length",
                 ((u64)caps.device_offset << 32) | caps.device_length);
        return snd_start_error("virtio-sound: PCI capability mapping failed");
    }
    volatile u8 *common = (volatile u8 *)snd.common;
    if (mmio_read16((volatile u16 *)(common + 18U)) < SND_QUEUE_COUNT)
        return snd_start_error("virtio-sound: insufficient queues");

    if (driver_dma_pool_create(&snd.queue_dma, SND_BROKER_CAP,
                               SND_DEVICE_CAP, SND_QUEUE_DMA_VIRT,
                               SND_QUEUE_DMA_PAGES, 1U,
                               DRIVER_DMA_BIDIRECTIONAL, 48U) != 0 ||
        driver_dma_pool_create(&snd.pcm_dma, SND_BROKER_CAP,
                               SND_DEVICE_CAP, SND_PCM_DMA_VIRT,
                               SND_PCM_DMA_PAGES, 1U,
                               DRIVER_DMA_TO_DEVICE, 48U) != 0)
        return snd_start_error("virtio-sound: DMA pool creation failed");

    for (u32 i = 0; i < SND_QUEUE_COUNT; ++i) {
        snd_queue_t *queue = &snd.queues[i];
        if (driver_dma_pool_alloc(&snd.queue_dma, SND_PAGE_SIZE,
                                  SND_PAGE_SIZE, &queue->region) != 0)
            return snd_start_error("virtio-sound: queue allocation failed");
        queue->descriptors = (virtq_desc_t *)queue->region.cpu_address;
        queue->available = (virtq_avail_t *)((u8 *)queue->region.cpu_address +
                                              256U);
        queue->used = (virtq_used_t *)((u8 *)queue->region.cpu_address +
                                       512U);
    }
    if (driver_dma_pool_alloc(&snd.queue_dma, SND_PAGE_SIZE, SND_PAGE_SIZE,
                              &snd.control_region) != 0)
        return snd_start_error("virtio-sound: control allocation failed");
    snd.control_region_live = 1U;
    if (driver_dma_pool_alloc(&snd.queue_dma, SND_PAGE_SIZE, SND_PAGE_SIZE,
                              &snd.event_region) != 0)
        return snd_start_error("virtio-sound: event allocation failed");
    snd.event_region_live = 1U;

    if (virtio_enable_device() != 0)
        return snd_start_error("virtio-sound: feature negotiation failed");
    for (u32 i = 0; i < SND_QUEUE_COUNT; ++i)
        if (virtio_queue_configure(i) != 0)
            return snd_start_error("virtio-sound: queue configuration failed");
    if (syscall2(SYS_DEVICE_BUS_MASTER, SND_DEVICE_CAP, 1U) != 0)
        return snd_start_error("virtio-sound: bus mastering failed");
    snd.device_bus_master = 1U;
    mmio_write8((volatile u8 *)snd.common + 20U,
                VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER |
                VIRTIO_STATUS_FEATURES_OK | VIRTIO_STATUS_DRIVER_OK);
    u64 deadline = snd_ticks() + SND_TIMEOUT_TICKS;
    while (!(mmio_read8((volatile u8 *)snd.common + 20U) &
             VIRTIO_STATUS_DRIVER_OK)) {
        if (snd_ticks() >= deadline)
            return snd_start_error("virtio-sound: DRIVER_OK timeout");
        syscall1(SYS_YIELD, 0);
    }
    snd.driver_ok = 1U;

    u32 config_generation = mmio_read8((volatile u8 *)snd.common + 21U);
    snd.jacks = mmio_read32((volatile u32 *)snd.device_config);
    snd.streams = mmio_read32((volatile u32 *)(snd.device_config + 4U));
    snd.chmaps = mmio_read32((volatile u32 *)(snd.device_config + 8U));
    if (config_generation !=
            mmio_read8((volatile u8 *)snd.common + 21U) ||
        !snd.streams || snd.streams > 256U || snd.jacks > 256U ||
        snd.chmaps > 256U)
        return snd_start_error("virtio-sound: invalid device configuration");
    if (snd_event_queue_arm() != 0)
        return snd_start_error("virtio-sound: event queue failed");
    if (snd_query_stream_zero() != 0)
        return snd_start_error("virtio-sound: PCM_INFO failed");
    if (snd_configure_stream() != 0)
        return snd_start_error("virtio-sound: stream configuration failed");
    syscall2(SYS_DEBUG_U64,
             (u64)"virtio-sound: stereo S16/48 kHz TX stream ready",
             snd.streams);
    return 0;
}

static int snd_submit_pcm(const ipc_msg_t *request) {
    if (!request) return OS_AUDIO_OUTPUT_STATUS_INVALID;
    if (!snd.driver_ok || !snd.stream_running || snd.device_faulted ||
        snd.queue_faulted)
        return OS_AUDIO_OUTPUT_STATUS_NOT_READY;
    if (request->data[1] == 0U ||
        request->data[1] > OS_AUDIO_OUTPUT_MAX_FRAMES ||
        request->data[1] > UINT64_MAX / OS_AUDIO_OUTPUT_FRAME_BYTES)
        return OS_AUDIO_OUTPUT_STATUS_INVALID;
    u64 bytes = request->data[1] * OS_AUDIO_OUTPUT_FRAME_BYTES;
    if (bytes > OS_AUDIO_OUTPUT_MAX_FRAMES *
                    OS_AUDIO_OUTPUT_FRAME_BYTES ||
        request->cap_handle < 0 || request->cap_flags != IPC_CAP_PRESENT ||
        request->cap_rights != CAP_READ)
        return OS_AUDIO_OUTPUT_STATUS_INVALID;

    u64 pages = syscall1(SYS_MEMOBJ_GET_PAGES,
                         (u64)(u32)request->cap_handle);
    if (!pages || pages == UINT64_MAX || pages > 32U ||
        pages > UINT64_MAX / SND_PAGE_SIZE ||
        bytes > pages * SND_PAGE_SIZE)
        return OS_AUDIO_OUTPUT_STATUS_INVALID;
    if (syscall3(SYS_MEMOBJ_MAP, (u64)(u32)request->cap_handle,
                 SND_SOURCE_VIRT, 0U) != 0)
        return OS_AUDIO_OUTPUT_STATUS_ERROR;

    int stage_ok = driver_dma_pool_stage_to_device(
        &snd.pcm_dma, (const void *)(uintptr_t)SND_SOURCE_VIRT, bytes,
        4U, &snd.pending_pcm) == 0;
    int unmap_ok = syscall2(SYS_MEMOBJ_UNMAP,
                            (u64)(u32)request->cap_handle,
                            SND_SOURCE_VIRT) == 0;
    if (!stage_ok || !unmap_ok) {
        if (stage_ok) {
            if (unmap_ok)
                (void)driver_dma_pool_free(&snd.pcm_dma, &snd.pending_pcm);
            else
                snd.pending_pcm_live = 1U;
        }
        if (!unmap_ok) snd.device_faulted = 1U;
        return OS_AUDIO_OUTPUT_STATUS_ERROR;
    }
    snd.pending_pcm_live = 1U;

    u64 data_iova = 0;
    if (snd_dma_address(&snd.pcm_dma, snd.pending_pcm.cpu_address,
                        bytes, &data_iova) != 0 ||
        snd_dma_sync(&snd.pcm_dma, snd.pending_pcm.cpu_address, bytes,
                     DMA_SYNC_FOR_DEVICE) != 0) {
        snd.queue_faulted = 1U;
        return OS_AUDIO_OUTPUT_STATUS_IO_ERROR;
    }
    u8 *control_page = (u8 *)snd.control_region.cpu_address;
    u32 *stream_header = (u32 *)(control_page + SND_TX_HEADER_OFFSET);
    snd_pcm_status_t *status =
        (snd_pcm_status_t *)(control_page + SND_TX_STATUS_OFFSET);
    *stream_header = 0U;
    *status = (snd_pcm_status_t){0};
    u64 header_iova = 0, status_iova = 0;
    if (snd_dma_address(&snd.queue_dma, stream_header, sizeof(*stream_header),
                        &header_iova) != 0 ||
        snd_dma_address(&snd.queue_dma, status, sizeof(*status),
                        &status_iova) != 0 ||
        snd_dma_sync(&snd.queue_dma, stream_header, sizeof(*stream_header),
                     DMA_SYNC_FOR_DEVICE) != 0 ||
        snd_dma_sync(&snd.queue_dma, status, sizeof(*status),
                     DMA_SYNC_FOR_DEVICE) != 0) {
        snd.queue_faulted = 1U;
        return OS_AUDIO_OUTPUT_STATUS_IO_ERROR;
    }

    snd_queue_t *queue = &snd.queues[2];
    queue->descriptors[0] = (virtq_desc_t){
        .address = header_iova,
        .length = sizeof(*stream_header),
        .flags = VQ_DESC_NEXT,
        .next = 1U,
    };
    queue->descriptors[1] = (virtq_desc_t){
        .address = data_iova,
        .length = (u32)bytes,
        .flags = VQ_DESC_NEXT,
        .next = 2U,
    };
    queue->descriptors[2] = (virtq_desc_t){
        .address = status_iova,
        .length = sizeof(*status),
        .flags = VQ_DESC_WRITE,
        .next = 0U,
    };
    if (virtio_queue_publish(queue, 0U) != 0) {
        snd.queue_faulted = 1U;
        return OS_AUDIO_OUTPUT_STATUS_IO_ERROR;
    }
    u32 completed_bytes = 0;
    if (virtio_queue_wait(queue, 0U, sizeof(*status), sizeof(*status),
                          &completed_bytes) != 0 ||
        snd_dma_sync(&snd.queue_dma, status, sizeof(*status),
                     DMA_SYNC_FOR_CPU) != 0) {
        /* The device may still own this chain. Fault the queue and let
         * shutdown reset the device before the PCM lease is reclaimed; never
         * republish head 0 or reuse the staging buffer here. */
        snd.queue_faulted = 1U;
        return OS_AUDIO_OUTPUT_STATUS_IO_ERROR;
    }
    if (status->status != VIRTIO_SND_S_OK) {
        snd.device_faulted = 1U;
        return OS_AUDIO_OUTPUT_STATUS_IO_ERROR;
    }
    if (driver_dma_pool_free(&snd.pcm_dma, &snd.pending_pcm) != 0) {
        snd.device_faulted = 1U;
        return OS_AUDIO_OUTPUT_STATUS_IO_ERROR;
    }
    snd.pending_pcm_live = 0U;
    return OS_AUDIO_OUTPUT_STATUS_OK;
}

static int snd_shutdown(void) {
    int reset_confirmed = snd.common == 0;
    if (snd.common) {
        if (snd.driver_ok && snd.stream_running && !snd.queue_faulted) {
            if (snd_pcm_command(VIRTIO_SND_R_PCM_STOP) == 0) {
                snd.stream_running = 0U;
                if (snd_pcm_command(VIRTIO_SND_R_PCM_RELEASE) == 0)
                    snd.stream_prepared = 0U;
            }
        }
        mmio_write8((volatile u8 *)snd.common + 20U, 0U);
        u64 deadline = snd_ticks() + SND_TIMEOUT_TICKS;
        while (mmio_read8((volatile u8 *)snd.common + 20U) != 0U &&
               snd_ticks() < deadline)
            syscall1(SYS_YIELD, 0);
        reset_confirmed = mmio_read8((volatile u8 *)snd.common + 20U) == 0U;
        snd.driver_ok = 0U;
        snd.stream_running = 0U;
        snd.stream_prepared = 0U;
    }
    int bus_master_disabled = !snd.device_bus_master;
    if (snd.device_bus_master &&
        syscall2(SYS_DEVICE_BUS_MASTER, SND_DEVICE_CAP, 0U) == 0) {
        snd.device_bus_master = 0U;
        bus_master_disabled = 1;
    }
    if (!reset_confirmed || !bus_master_disabled) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-sound: retaining DMA after failed quiescence",
                 0U);
        return -1;
    }
    if (snd.pending_pcm_live) {
        if (driver_dma_pool_free(&snd.pcm_dma, &snd.pending_pcm) != 0)
            return -1;
        snd.pending_pcm_live = 0U;
    }
    if (snd.pcm_dma.backing.object_cap != UINT64_MAX &&
        driver_dma_pool_destroy(SND_DEVICE_CAP, &snd.pcm_dma) != 0)
        return -1;
    if (snd.queue_dma.backing.object_cap != UINT64_MAX &&
        driver_dma_pool_destroy(SND_DEVICE_CAP, &snd.queue_dma) != 0)
        return -1;
    if (snd.mmio.mapped && driver_mmio_mapping_destroy(&snd.mmio) != 0)
        return -1;
    snd.common = 0;
    snd.notify = 0;
    snd.device_config = 0;
    snd.notify_length = 0;
    snd.notify_multiplier = 0;
    return 0;
}

static int snd_handle_request(ipc_msg_t *request) {
    if (!request || request->label != OS_AUDIO_OUTPUT_REQUEST_LABEL ||
        request->reserved || request->sender_group_id == 0)
        return OS_AUDIO_OUTPUT_STATUS_INVALID;
    if (request->data[0] == OS_AUDIO_OUTPUT_OP_INFO) {
        if (request->cap_handle >= 0 || request->cap_flags ||
            request->cap_rights || request->data[1] || request->data[2])
            return OS_AUDIO_OUTPUT_STATUS_INVALID;
        return snd.driver_ok && !snd.device_faulted && !snd.queue_faulted
            ? OS_AUDIO_OUTPUT_STATUS_OK : OS_AUDIO_OUTPUT_STATUS_NOT_READY;
    }
    if (request->data[0] == OS_AUDIO_OUTPUT_OP_WRITE_PCM) {
        return snd_submit_pcm(request);
    }
    return OS_AUDIO_OUTPUT_STATUS_UNSUPPORTED;
}

#ifdef OS_VIRTIO_SOUND_TX_TEST
/* QEMU-only smoke test. Exercise the same staging and TX path as WRITE_PCM.
 * The test creates its own source object and never runs in the normal driver. */
static int snd_test_tx(void) {
    u64 object = syscall2(SYS_MEMOBJ_CREATE, SND_BROKER_CAP, 1U);
    if (object >= CAP_HANDLE_LIMIT) return -1;
    u64 revoke_all = CAP_READ | CAP_WRITE | CAP_GRANT;
    if (syscall3(SYS_MEMOBJ_MAP, object, SND_SOURCE_VIRT, MEMOBJ_MAP_WRITE) != 0) {
        (void)syscall2(SYS_CAP_REVOKE, object, revoke_all);
        return -1;
    }
    volatile u16 *samples = (volatile u16 *)(uintptr_t)SND_SOURCE_VIRT;
    for (u32 i = 0; i < 2048U; ++i)
        samples[i] = (u16)((i & 32U) ? 1000 : -1000);
    if (syscall2(SYS_MEMOBJ_UNMAP, object, SND_SOURCE_VIRT) != 0 ||
        syscall2(SYS_CAP_REVOKE, object, CAP_WRITE | CAP_GRANT) != 0) {
        (void)syscall2(SYS_CAP_REVOKE, object, revoke_all);
        return -1;
    }
    ipc_msg_t request = {0};
    request.data[1] = 1024U;
    request.cap_handle = (int32_t)object;
    request.cap_flags = IPC_CAP_PRESENT;
    request.cap_rights = CAP_READ;
    int result = 0;
    for (u32 i = 0; i < 3U; ++i) {
        if (snd_submit_pcm(&request) != OS_AUDIO_OUTPUT_STATUS_OK) {
            result = -1;
            break;
        }
    }
    if (syscall2(SYS_CAP_REVOKE, object, CAP_READ) != 0) result = -1;
    return result;
}
#endif

void _start(void) {
    int snd_ready = virtio_sound_start() == 0;
#ifdef OS_VIRTIO_SOUND_TX_TEST
    if (snd_ready) {
        int tx_test = snd_test_tx();
        syscall2(SYS_DEBUG_U64, (u64)(uintptr_t)(tx_test == 0
            ? "virtio-sound: PCM TX smoke PASS"
            : "virtio-sound: PCM TX smoke FAIL"), 0U);
    }
#endif
    if (!snd_ready) {
        syscall2(SYS_DEBUG_U64,
                 (u64)"virtio-sound: initialization rejected", 0U);
        (void)snd_shutdown();
    }

    for (;;) {
        if (snd_ready && !snd.queue_faulted && snd_event_poll_internal() != 0)
            snd.device_faulted = 1U;
        if (snd_ready && (snd.queue_faulted || snd.device_faulted)) {
            snd_ready = 0;
            (void)snd_shutdown();
        }
        ipc_msg_t request = {0};
        request.cap_handle = -1;
        if (syscall2(SYS_EP_RECV, SND_ENDPOINT_CAP,
                     (u64)(uintptr_t)&request) != 0) {
            syscall1(SYS_YIELD, 0U);
            continue;
        }
        int32_t received_cap = request.cap_handle;
        u64 opcode = request.data[0];
        u64 frame_count = request.data[1];
        u64 sequence = request.data[2];
        int status = snd_handle_request(&request);
        if (snd_ready && (snd.queue_faulted || snd.device_faulted)) {
            snd_ready = 0;
            (void)snd_shutdown();
        }
        if (received_cap >= 0)
            (void)syscall2(SYS_CAP_REVOKE,
                           (u64)(u32)received_cap,
                           SND_RECEIVED_CAP_REVOKE_MASK);
        request.label = OS_AUDIO_OUTPUT_REPLY_LABEL;
        request.data[0] = (u64)(long)status;
        request.data[1] = 0U;
        request.data[2] = 0U;
        if (opcode == OS_AUDIO_OUTPUT_OP_INFO &&
            status == OS_AUDIO_OUTPUT_STATUS_OK) {
            request.data[1] = OS_AUDIO_OUTPUT_MAX_FRAMES;
            request.data[2] = ((u64)OS_AUDIO_OUTPUT_RATE_HZ << 32) |
                ((u64)OS_AUDIO_OUTPUT_CHANNELS << 16) |
                OS_AUDIO_OUTPUT_FRAME_BYTES;
        } else if (opcode == OS_AUDIO_OUTPUT_OP_WRITE_PCM) {
            request.data[1] = status == OS_AUDIO_OUTPUT_STATUS_OK
                ? frame_count : 0U;
            request.data[2] = sequence;
        }
        request.cap_handle = -1;
        request.cap_rights = 0U;
        request.cap_flags = 0U;
        request.reserved = 0U;
        if (syscall2(SYS_EP_REPLY, SND_ENDPOINT_CAP,
                     (u64)(uintptr_t)&request) != 0)
            syscall1(SYS_YIELD, 0U);
    }
}

_Static_assert(sizeof(virtq_desc_t) == 16,
               "VirtIO descriptor layout changed");
_Static_assert(sizeof(snd_pcm_header_t) == 8,
               "VirtIO-Sound PCM header layout changed");
_Static_assert(sizeof(snd_pcm_status_t) == 8,
               "VirtIO-Sound PCM status layout changed");
_Static_assert(sizeof(snd_query_info_t) == 16,
               "VirtIO-Sound query layout changed");
_Static_assert(sizeof(snd_pcm_info_t) == 32,
               "VirtIO-Sound PCM info layout changed");
_Static_assert(sizeof(snd_pcm_set_params_t) == 24,
               "VirtIO-Sound SET_PARAMS layout changed");
