/*
 * Capability-isolated Ring 3 VirtIO-input relative pointer service.
 *
 * This first slice binds one VirtIO PCI input mouse (vendor 0x1AF4,
 * device 0x1052, class 0x090200) and drives only its event queue. The event
 * queue is polled; PCI INTx is disabled and no MSI-X vector is used. Raw
 * events are accumulated until SYN_REPORT, converted to the bounded OS
 * input-event ABI by virtio_input_mouse.h, and submitted through
 * SYS_INPUT_INJECT using the manifest's CAP_INPUT Device capability.
 */

#include "../include/abi/syscall.h"
#include "../include/abi/linux_display.h"
#include "driver_dma_pool.h"
#include "driver_mmio.h"
#include "driver_pci.h"
#include "virtio_split_queue.h"
#include "virtio_input_mouse.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long u64;
typedef int s32;

/* This freestanding service has no libc. LLVM may lower aggregate
 * zero-initializers to this ABI routine. */
void *memset(void *destination, int value, u64 length) {
    volatile u8 *cursor = (volatile u8 *)destination;
    for (u64 i = 0; i < length; ++i) cursor[i] = (u8)value;
    return destination;
}

#define VINPUT_DEVICE_CAP 0U
#define VINPUT_MMIO_CAP 1U
#define VINPUT_BROKER_CAP 2U

#define VINPUT_VENDOR_ID 0x1AF4U
#define VINPUT_DEVICE_ID 0x1052U
#define VINPUT_CLASS_CODE 0x090200U
#define VINPUT_CONTROL_BAR 4U
#define VINPUT_MMIO_VIRT 0x40000000ULL
#define VINPUT_DMA_VIRT 0x20000000ULL
#define VINPUT_PAGE_SIZE 4096ULL
#define VINPUT_MMIO_PAGES 4ULL
#define VINPUT_DMA_PAGES 2ULL
#if defined(__aarch64__)
/* The current Arm SMMUv3 stage-2 domain accepts 39-bit input addresses. */
#define VINPUT_DMA_ADDRESS_BITS 39U
#else
#define VINPUT_DMA_ADDRESS_BITS 48U
#endif

#define VINPUT_QUEUE_INDEX 0U
#define VINPUT_QUEUE_MAX 64U
#define VINPUT_QUEUE_MIN 8U
#define VINPUT_TIMEOUT_TICKS 1200ULL
#define VINPUT_RETRY_TICKS 100U
#define VINPUT_POLL_SLEEP_TICKS 1U

#define VINPUT_QUEUE_DESCRIPTORS_OFFSET 0U
#define VINPUT_QUEUE_AVAILABLE_OFFSET 1024U
#define VINPUT_QUEUE_USED_OFFSET 2048U

#define PCI_CAP_VENDOR_SPECIFIC 0x09U
#define VIRTIO_PCI_CAP_COMMON 1U
#define VIRTIO_PCI_CAP_NOTIFY 2U
#define VIRTIO_PCI_CAP_DEVICE 4U

#define VIRTIO_STATUS_ACKNOWLEDGE 1U
#define VIRTIO_STATUS_DRIVER 2U
#define VIRTIO_STATUS_DRIVER_OK 4U
#define VIRTIO_STATUS_FEATURES_OK 8U
#define VIRTIO_STATUS_DEVICE_NEEDS_RESET 64U
#define VIRTIO_F_VERSION_1 32U
#define VIRTIO_F_ACCESS_PLATFORM 33U

#define VINPUT_CFG_ID_NAME 0x01U
#define VINPUT_CFG_EV_BITS 0x11U
#define VINPUT_CFG_UNION_OFFSET 8U
#define VINPUT_CFG_MAX_BYTES 128U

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
} vinput_caps_t;

typedef struct {
    driver_dma_pool_t dma;
    driver_mmio_mapping_t mmio;
    driver_dma_region_t queue_region;
    driver_dma_region_t event_region;
    volatile u8 *common;
    volatile u8 *notify;
    volatile u8 *device_config;
    u32 notify_length;
    u32 notify_multiplier;
    u32 queue_size;
    u32 notify_offset;
    os_virtq_t queue;
    os_virtq_desc_t *descriptors;
    volatile u16 *available;
    volatile u16 *used;
    vinput_mouse_t mouse;
    u8 mapped;
    u8 pool_created;
    u8 queue_region_live;
    u8 event_region_live;
    u8 queue_enabled;
    u8 driver_ok;
    u8 bus_master;
    u8 motion_delivered;
    u8 button_delivered;
    u8 wheel_delivered;
} vinput_state_t;

static vinput_state_t vinput = {
    .dma = DRIVER_DMA_POOL_INITIALIZER,
    .mmio = DRIVER_MMIO_MAPPING_INITIALIZER,
    .queue_region = DRIVER_DMA_REGION_INITIALIZER,
    .event_region = DRIVER_DMA_REGION_INITIALIZER,
};

static inline u64 vinput_ticks(void) {
    return syscall1(SYS_CLOCK_TICKS, 0);
}

static void vinput_log(const char *message) {
    if (message) (void)syscall1(SYS_DEBUG_LOG, (u64)(uintptr_t)message);
}

static int vinput_start_fail(const char *stage) {
    vinput_log(stage);
    return -1;
}

static inline u8 vinput_mmio_read8(const volatile u8 *address) {
    return *address;
}

static inline u16 vinput_mmio_read16(const volatile u16 *address) {
    return *address;
}

static inline u32 vinput_mmio_read32(const volatile u32 *address) {
    return *address;
}

static inline void vinput_mmio_write8(volatile u8 *address, u8 value) {
    *address = value;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

static inline void vinput_mmio_write16(volatile u16 *address, u16 value) {
    *address = value;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

static inline void vinput_mmio_write32(volatile u32 *address, u32 value) {
    *address = value;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

static inline void vinput_mmio_write64(volatile u64 *address, u64 value) {
    *address = value;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

static u16 vinput_read_le16(const u8 *bytes) {
    return (u16)((u16)bytes[0] | ((u16)bytes[1] << 8U));
}

static u32 vinput_read_le32(const u8 *bytes) {
    return (u32)bytes[0] | ((u32)bytes[1] << 8U) |
           ((u32)bytes[2] << 16U) | ((u32)bytes[3] << 24U);
}

static int vinput_dma_sync(const void *address, u64 length, u64 direction) {
    u64 iova = 0;
    if (!address || !length || direction > DMA_SYNC_FOR_DEVICE ||
        vinput.dma.backing.object_cap == UINT64_MAX)
        return -1;
    /* Validate against the live lease, not the backing object alone. */
    if (driver_dma_pool_iova_for_range(&vinput.dma, address, length, &iova) != 0 ||
        iova < vinput.dma.backing.iova)
        return -1;
    u64 offset = iova - vinput.dma.backing.iova;
    if (offset > vinput.dma.capacity_bytes ||
        length > vinput.dma.capacity_bytes - offset)
        return -1;
    return syscall5(SYS_DMA_SYNC, VINPUT_DEVICE_CAP, vinput.dma.backing.iova,
                    offset, length, direction) == 0 ? 0 : -1;
}

static int vinput_cap_read(u8 capability, u8 capability_length,
                           u8 *bar_out, u32 *offset_out, u32 *length_out,
                           u32 *extra_out) {
    u32 bar = 0, offset = 0, length = 0, extra = 0;
    if (!bar_out || !offset_out || !length_out || !capability ||
        capability_length < 16U ||
        driver_pci_config_read(VINPUT_DEVICE_CAP,
                               (u16)(capability + 4U), 8U, &bar) != 0 ||
        driver_pci_config_read(VINPUT_DEVICE_CAP,
                               (u16)(capability + 8U), 32U, &offset) != 0 ||
        driver_pci_config_read(VINPUT_DEVICE_CAP,
                               (u16)(capability + 12U), 32U, &length) != 0 ||
        !length || (bar & ~0xFFU) || offset > UINT32_MAX - length)
        return -1;
    if (capability_length >= 20U &&
        driver_pci_config_read(VINPUT_DEVICE_CAP,
                               (u16)(capability + 16U), 32U, &extra) != 0)
        return -1;
    *bar_out = (u8)bar;
    *offset_out = offset;
    *length_out = length;
    if (extra_out) *extra_out = extra;
    return 0;
}

static int vinput_find_caps(vinput_caps_t *caps) {
    if (!caps) return -1;
    *caps = (vinput_caps_t){0};
    u8 pointer = 0;
    if (driver_pci_find_capability(VINPUT_DEVICE_CAP,
                                   PCI_CAP_VENDOR_SPECIFIC, &pointer) != 0)
        return -1;
    u8 visited[32] = {0};
    for (u32 count = 0; pointer && count < 48U; ++count) {
        if (pointer < 0x40U || pointer > 0xFCU || (pointer & 3U)) return -1;
        u32 slot = (u32)(pointer - 0x40U) / 4U;
        u8 mask = (u8)(1U << (slot & 7U));
        if (visited[slot >> 3] & mask) return -1;
        visited[slot >> 3] |= mask;

        u32 id = 0, next = 0, capability_length = 0, type = 0;
        if (driver_pci_config_read(VINPUT_DEVICE_CAP, (u16)pointer, 8U,
                                   &id) != 0 ||
            driver_pci_config_read(VINPUT_DEVICE_CAP, (u16)(pointer + 1U), 8U,
                                   &next) != 0)
            return -1;
        if (id != PCI_CAP_VENDOR_SPECIFIC) {
            pointer = (u8)next;
            continue;
        }
        if (driver_pci_config_read(VINPUT_DEVICE_CAP,
                                   (u16)(pointer + 2U), 8U,
                                   &capability_length) != 0 ||
            driver_pci_config_read(VINPUT_DEVICE_CAP,
                                   (u16)(pointer + 3U), 8U, &type) != 0)
            return -1;
        if (capability_length < 3U ||
            (u32)pointer + capability_length > 0x100U)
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
        if (vinput_cap_read(pointer, (u8)capability_length, &bar, &offset,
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

static int vinput_cap_in_grant(u8 bar, u32 offset, u32 length,
                               const kernel_device_info_t *device) {
    if (!device || bar != VINPUT_CONTROL_BAR || !length ||
        offset > UINT32_MAX - length)
        return 0;
    const kernel_device_bar_info_t *info = &device->bars[bar];
    if (!(info->flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (info->flags & KERNEL_DEVICE_BAR_IO) ||
        offset > info->size || length > info->size - offset ||
        (u64)offset > VINPUT_MMIO_PAGES * VINPUT_PAGE_SIZE ||
        (u64)length > VINPUT_MMIO_PAGES * VINPUT_PAGE_SIZE - offset)
        return 0;
    return 1;
}

static int vinput_map_caps(const vinput_caps_t *caps,
                           const kernel_device_info_t *device) {
    if (!caps || !device || caps->common_bar != VINPUT_CONTROL_BAR ||
        caps->notify_bar != VINPUT_CONTROL_BAR ||
        caps->device_bar != VINPUT_CONTROL_BAR ||
        !vinput_cap_in_grant(caps->common_bar, caps->common_offset,
                             caps->common_length, device) ||
        !vinput_cap_in_grant(caps->notify_bar, caps->notify_offset,
                             caps->notify_length, device) ||
        !vinput_cap_in_grant(caps->device_bar, caps->device_offset,
                             caps->device_length, device) ||
        caps->common_length < 56U || caps->device_length < 136U)
        return -1;
    if (driver_mmio_mapping_create(VINPUT_MMIO_CAP, VINPUT_MMIO_VIRT, 0,
                                   VINPUT_MMIO_PAGES, MMIO_MAP_WRITE,
                                   &vinput.mmio) != 0)
        return -1;
    volatile u8 *base = (volatile u8 *)(uintptr_t)VINPUT_MMIO_VIRT;
    vinput.common = base + caps->common_offset;
    vinput.notify = base + caps->notify_offset;
    vinput.device_config = base + caps->device_offset;
    vinput.notify_length = caps->notify_length;
    vinput.notify_multiplier = caps->notify_multiplier;
    vinput.mapped = 1U;
    return 0;
}

static int vinput_device_reset(void) {
    if (!vinput.common) return -1;
    vinput_mmio_write8(vinput.common + 20U, 0U);
    u64 deadline = vinput_ticks() + VINPUT_TIMEOUT_TICKS;
    while (vinput_mmio_read8(vinput.common + 20U) != 0U) {
        if (vinput_ticks() >= deadline) return -1;
        (void)syscall1(SYS_YIELD, 0U);
    }
    return 0;
}

static int vinput_negotiate(void) {
    if (!vinput.common) return -1;
    vinput_mmio_write8(vinput.common + 20U, VIRTIO_STATUS_ACKNOWLEDGE);
    vinput_mmio_write8(vinput.common + 20U,
                       VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER);

    vinput_mmio_write32((volatile u32 *)(vinput.common + 0U), 0U);
    u32 features_low = vinput_mmio_read32(
        (volatile u32 *)(vinput.common + 4U));
    vinput_mmio_write32((volatile u32 *)(vinput.common + 0U), 1U);
    u32 features_high = vinput_mmio_read32(
        (volatile u32 *)(vinput.common + 4U));
    (void)features_low;
    if (!(features_high & (1U << (VIRTIO_F_VERSION_1 - 32U))) ||
        !(features_high & (1U << (VIRTIO_F_ACCESS_PLATFORM - 32U))))
        return -1;

    vinput_mmio_write32((volatile u32 *)(vinput.common + 8U), 0U);
    vinput_mmio_write32((volatile u32 *)(vinput.common + 12U), 0U);
    vinput_mmio_write32((volatile u32 *)(vinput.common + 8U), 1U);
    vinput_mmio_write32((volatile u32 *)(vinput.common + 12U),
                        (1U << (VIRTIO_F_VERSION_1 - 32U)) |
                        (1U << (VIRTIO_F_ACCESS_PLATFORM - 32U)));
    vinput_mmio_write8(vinput.common + 20U,
                       VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER |
                       VIRTIO_STATUS_FEATURES_OK);
    if (!(vinput_mmio_read8(vinput.common + 20U) &
          VIRTIO_STATUS_FEATURES_OK))
        return -1;
    return 0;
}

/* QEMU and the virtio-input specification expose a selectable device-config
 * window: write select/subsel, then read a size byte and the data union. */
static int vinput_config_read(u8 select, u8 subsel, u8 *data, u32 capacity,
                              u32 *size_out) {
    if (!vinput.device_config || !data || !capacity || !size_out) return -1;
    vinput_mmio_write8(vinput.device_config + 0U, select);
    vinput_mmio_write8(vinput.device_config + 1U, subsel);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (vinput_mmio_read8(vinput.device_config + 0U) != select ||
        vinput_mmio_read8(vinput.device_config + 1U) != subsel)
        return -1;
    u8 size = vinput_mmio_read8(vinput.device_config + 2U);
    if (!size || size > capacity || size > VINPUT_CFG_MAX_BYTES) return -1;
    for (u32 i = 0; i < (u32)size; ++i)
        data[i] = vinput_mmio_read8(vinput.device_config +
                                    VINPUT_CFG_UNION_OFFSET + i);
    *size_out = (u32)size;
    return 0;
}

static int vinput_identify(void) {
    u8 name[VINPUT_CFG_MAX_BYTES + 1U];
    u8 bits[VINPUT_CFG_MAX_BYTES];
    u32 name_size = 0, bits_size = 0;
    for (u32 i = 0; i < sizeof(name); ++i) name[i] = 0U;
    if (vinput_config_read(VINPUT_CFG_ID_NAME, 0U, name,
                           VINPUT_CFG_MAX_BYTES, &name_size) != 0 ||
        name_size == 0U)
        return -1;
    name[VINPUT_CFG_MAX_BYTES] = 0U;

    if (vinput_config_read(VINPUT_CFG_EV_BITS, VINPUT_EV_REL, bits,
                           VINPUT_CFG_MAX_BYTES, &bits_size) != 0 ||
        bits_size < 1U ||
        !(bits[0] & (1U << VINPUT_REL_X)) ||
        !(bits[0] & (1U << VINPUT_REL_Y)))
        return -1;

    if (vinput_config_read(VINPUT_CFG_EV_BITS, VINPUT_EV_KEY, bits,
                           VINPUT_CFG_MAX_BYTES, &bits_size) != 0 ||
        bits_size <= (VINPUT_BTN_LEFT / 8U) ||
        !(bits[VINPUT_BTN_LEFT / 8U] &
          (1U << (VINPUT_BTN_LEFT % 8U))))
        return -1;

    vinput_log("virtio-input: device name");
    vinput_log((const char *)name);
    return 0;
}

static int vinput_dma_setup(void) {
    if (driver_dma_pool_create(&vinput.dma, VINPUT_BROKER_CAP,
                               VINPUT_DEVICE_CAP, VINPUT_DMA_VIRT,
                               VINPUT_DMA_PAGES, 1U,
                               DRIVER_DMA_BIDIRECTIONAL,
                               VINPUT_DMA_ADDRESS_BITS) != 0)
        return -1;
    vinput.pool_created = 1U;
    if (driver_dma_pool_alloc(&vinput.dma, VINPUT_PAGE_SIZE,
                              VINPUT_PAGE_SIZE, &vinput.queue_region) != 0)
        return -1;
    vinput.queue_region_live = 1U;
    if (driver_dma_pool_alloc(&vinput.dma, VINPUT_PAGE_SIZE,
                              VINPUT_PAGE_SIZE, &vinput.event_region) != 0)
        return -1;
    vinput.event_region_live = 1U;
    vinput.descriptors = (os_virtq_desc_t *)
        (vinput.queue_region.cpu_address + VINPUT_QUEUE_DESCRIPTORS_OFFSET);
    vinput.available = (volatile u16 *)
        ((u8 *)vinput.queue_region.cpu_address +
         VINPUT_QUEUE_AVAILABLE_OFFSET);
    vinput.used = (volatile u16 *)
        ((u8 *)vinput.queue_region.cpu_address + VINPUT_QUEUE_USED_OFFSET);
    return 0;
}

static int vinput_notify(void) {
    if (!vinput.notify || !vinput.notify_multiplier || !vinput.queue_size)
        return -1;
    u64 byte_offset = (u64)vinput.notify_offset * vinput.notify_multiplier;
    if (byte_offset > vinput.notify_length ||
        sizeof(u16) > vinput.notify_length - byte_offset)
        return -1;
    vinput_mmio_write16((volatile u16 *)(vinput.notify + byte_offset),
                        (u16)VINPUT_QUEUE_INDEX);
    return 0;
}

static int vinput_setup_queue(void) {
    if (!vinput.common || !vinput.descriptors || !vinput.available ||
        !vinput.used)
        return -1;
    if (vinput_mmio_read16((volatile u16 *)(vinput.common + 18U)) < 1U)
        return -1;
    vinput_mmio_write16((volatile u16 *)(vinput.common + 22U),
                        (u16)VINPUT_QUEUE_INDEX);
    u16 maximum = vinput_mmio_read16((volatile u16 *)(vinput.common + 24U));
    u32 size = 1U;
    while (size < VINPUT_QUEUE_MAX && size * 2U <= (u32)maximum)
        size *= 2U;
    if (size < VINPUT_QUEUE_MIN) return -1;
    if (vinput_mmio_read16((volatile u16 *)(vinput.common + 28U)) != 0U)
        return -1;

    vinput_mmio_write16((volatile u16 *)(vinput.common + 24U), (u16)size);
    if (vinput_mmio_read16((volatile u16 *)(vinput.common + 24U)) !=
        (u16)size)
        return -1;
    u16 notify_offset = vinput_mmio_read16(
        (volatile u16 *)(vinput.common + 30U));
    u64 notify_byte_offset = (u64)notify_offset * vinput.notify_multiplier;
    if (!vinput.notify || !vinput.notify_multiplier ||
        notify_byte_offset > vinput.notify_length ||
        sizeof(u16) > vinput.notify_length - notify_byte_offset)
        return -1;
    vinput.queue_size = size;
    vinput.notify_offset = notify_offset;

    if (os_virtq_init(&vinput.queue, vinput.descriptors,
                      (void *)vinput.available, (void *)vinput.used,
                      (u16)size) != 0)
        return -1;
    for (u32 i = 0; i < size; ++i) {
        vinput.descriptors[i] = (os_virtq_desc_t){
            .address = vinput.event_region.iova +
                       (u64)i * sizeof(vinput_wire_event_t),
            .length = (u32)sizeof(vinput_wire_event_t),
            .flags = OS_VIRTQ_DESC_WRITE,
            .next = 0U,
        };
    }
    if (vinput_dma_sync(vinput.event_region.cpu_address,
                        (u64)size * sizeof(vinput_wire_event_t),
                        DMA_SYNC_FOR_DEVICE) != 0)
        return -1;
    for (u32 i = 0; i < size; ++i) {
        if (os_virtq_prepare(&vinput.queue, (u16)i) != 0 ||
            os_virtq_commit(&vinput.queue) != 0)
            return -1;
    }
    if (vinput_dma_sync(vinput.descriptors,
                        (u64)size * sizeof(os_virtq_desc_t),
                        DMA_SYNC_FOR_DEVICE) != 0 ||
        vinput_dma_sync((const void *)vinput.available,
                        4U + (u64)size * sizeof(u16),
                        DMA_SYNC_FOR_DEVICE) != 0)
        return -1;

    vinput_mmio_write64((volatile u64 *)(vinput.common + 32U),
                        vinput.queue_region.iova +
                        VINPUT_QUEUE_DESCRIPTORS_OFFSET);
    vinput_mmio_write64((volatile u64 *)(vinput.common + 40U),
                        vinput.queue_region.iova +
                        VINPUT_QUEUE_AVAILABLE_OFFSET);
    vinput_mmio_write64((volatile u64 *)(vinput.common + 48U),
                        vinput.queue_region.iova +
                        VINPUT_QUEUE_USED_OFFSET);
    vinput_mmio_write16((volatile u16 *)(vinput.common + 28U), 1U);
    if (vinput_mmio_read16((volatile u16 *)(vinput.common + 28U)) != 1U)
        return -1;
    vinput.queue_enabled = 1U;
    return 0;
}

static int vinput_driver_ok(void) {
    if (!vinput.common) return -1;
    vinput_mmio_write8(vinput.common + 20U,
                       VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER |
                       VIRTIO_STATUS_FEATURES_OK | VIRTIO_STATUS_DRIVER_OK);
    u64 deadline = vinput_ticks() + VINPUT_TIMEOUT_TICKS;
    while (!(vinput_mmio_read8(vinput.common + 20U) &
             VIRTIO_STATUS_DRIVER_OK)) {
        if (vinput_ticks() >= deadline) return -1;
        (void)syscall1(SYS_YIELD, 0U);
    }
    return 0;
}

static int vinput_start(void) {
    kernel_device_info_t info = {0};
    if (driver_pci_get_info(VINPUT_DEVICE_CAP, &info) != 0 ||
        info.vendor_id != VINPUT_VENDOR_ID ||
        info.device_id != VINPUT_DEVICE_ID ||
        info.class_code != VINPUT_CLASS_CODE ||
        !(info.bars[VINPUT_CONTROL_BAR].flags &
          KERNEL_DEVICE_BAR_PRESENT) ||
        (info.bars[VINPUT_CONTROL_BAR].flags & KERNEL_DEVICE_BAR_IO) ||
        info.bars[VINPUT_CONTROL_BAR].size <
            VINPUT_MMIO_PAGES * VINPUT_PAGE_SIZE)
        return vinput_start_fail(
            "virtio-input: invalid PCI device or BAR");

    /* Disable legacy INTx; the event queue is polled in Ring 3. */
    if (driver_pci_command_update(VINPUT_DEVICE_CAP,
                                  (u16)((1U << 1U) | (1U << 10U)),
                                  0U) != 0)
        return vinput_start_fail(
            "virtio-input: PCI command update failed");

    vinput_caps_t caps = {0};
    if (vinput_find_caps(&caps) != 0)
        return vinput_start_fail(
            "virtio-input: PCI capability discovery failed");
    if (vinput_map_caps(&caps, &info) != 0)
        return vinput_start_fail(
            "virtio-input: PCI capability mapping failed");
    if (vinput_device_reset() != 0)
        return vinput_start_fail("virtio-input: device reset timeout");
    if (vinput_negotiate() != 0)
        return vinput_start_fail(
            "virtio-input: feature negotiation failed");
    if (vinput_identify() != 0)
        return vinput_start_fail(
            "virtio-input: device is not a relative pointer");
    if (vinput_dma_setup() != 0)
        return vinput_start_fail("virtio-input: DMA pool setup failed");
    if (vinput_setup_queue() != 0)
        return vinput_start_fail("virtio-input: virtqueue setup failed");
    if (syscall2(SYS_DEVICE_BUS_MASTER, VINPUT_DEVICE_CAP, 1U) != 0)
        return vinput_start_fail("virtio-input: bus master enable failed");
    vinput.bus_master = 1U;
    if (vinput_driver_ok() != 0)
        return vinput_start_fail("virtio-input: DRIVER_OK failed");
    if (vinput_notify() != 0)
        return vinput_start_fail("virtio-input: notify failed");
    vinput.driver_ok = 1U;
    (void)syscall2(SYS_DEBUG_U64, (u64)(uintptr_t)"virtio-input: pointer ready",
                   (u64)vinput.queue_size);
    return 0;
}

static int vinput_inject_events(const os_linux_input_event_t *events,
                                u32 count) {
    if (!events || !count || count > VINPUT_MAX_REPORT_EVENTS) return -1;
    u64 result = syscall3(SYS_INPUT_INJECT, VINPUT_DEVICE_CAP,
                          (u64)(uintptr_t)events, (u64)count);
    if (result != (u64)count) return -1;
    for (u32 i = 0; i < count; ++i) {
        if (events[i].type == OS_LINUX_INPUT_EVENT_MOUSE_MOTION &&
            !vinput.motion_delivered) {
            vinput.motion_delivered = 1U;
            vinput_log("virtio-input: pointer motion delivered");
        } else if (events[i].type == OS_LINUX_INPUT_EVENT_MOUSE_BUTTON &&
                   !vinput.button_delivered) {
            vinput.button_delivered = 1U;
            vinput_log("virtio-input: pointer button delivered");
        } else if (events[i].type == OS_LINUX_INPUT_EVENT_MOUSE_AXIS &&
                   !vinput.wheel_delivered) {
            vinput.wheel_delivered = 1U;
            vinput_log("virtio-input: pointer wheel delivered");
        }
    }
    return 0;
}

static int vinput_inject_state_reset(void) {
    os_linux_input_event_t reset = {
        .type = OS_LINUX_INPUT_EVENT_STATE_RESET,
    };
    return syscall3(SYS_INPUT_INJECT, VINPUT_DEVICE_CAP,
                    (u64)(uintptr_t)&reset, 1U) == 1U ? 0 : -1;
}

static int vinput_poll_once(u32 *processed_out) {
    if (!processed_out) return -1;
    *processed_out = 0U;
    u64 used_bytes = 4U + (u64)vinput.queue_size *
                              sizeof(os_virtq_used_element_t);
    if (vinput_dma_sync((const void *)vinput.used, used_bytes,
                        DMA_SYNC_FOR_CPU) != 0)
        return -1;
    u16 used_index = vinput_mmio_read16(vinput.used + 1U);
    u16 pending = (u16)(used_index - vinput.queue.used_index);
    if (!pending) return 0;
    if (pending > vinput.queue.outstanding) return -1;
    if (vinput_dma_sync(vinput.event_region.cpu_address,
                        (u64)vinput.queue_size *
                            sizeof(vinput_wire_event_t),
                        DMA_SYNC_FOR_CPU) != 0)
        return -1;

    u32 processed = 0U;
    for (u32 i = 0; i < (u32)pending; ++i) {
        u32 id = 0U, length = 0U;
        if (os_virtq_pop(&vinput.queue, &id, &length) != 1) return -1;
        if (id >= vinput.queue_size ||
            length != sizeof(vinput_wire_event_t))
            return -1;
        u8 *wire = (u8 *)vinput.event_region.cpu_address +
                   (u64)id * sizeof(vinput_wire_event_t);
        u16 type = vinput_read_le16(wire);
        u16 code = vinput_read_le16(wire + 2U);
        s32 value = (s32)vinput_read_le32(wire + 4U);
        os_linux_input_event_t events[VINPUT_MAX_REPORT_EVENTS];
        size_t count = 0U;
        int rc = vinput_mouse_feed(&vinput.mouse, type, code, value,
                                   events, VINPUT_MAX_REPORT_EVENTS, &count);
        if (rc < 0) return -1;
        if (rc == 1 && count &&
            vinput_inject_events(events, (u32)count) != 0)
            return -1;
        if (os_virtq_prepare(&vinput.queue, (u16)id) != 0 ||
            os_virtq_commit(&vinput.queue) != 0)
            return -1;
        ++processed;
    }
    if (processed) {
        if (vinput_dma_sync(vinput.event_region.cpu_address,
                            (u64)vinput.queue_size *
                                sizeof(vinput_wire_event_t),
                            DMA_SYNC_FOR_DEVICE) != 0 ||
            vinput_dma_sync(vinput.descriptors,
                            (u64)vinput.queue_size *
                                sizeof(os_virtq_desc_t),
                            DMA_SYNC_FOR_DEVICE) != 0 ||
            vinput_dma_sync((const void *)vinput.available,
                            4U + (u64)vinput.queue_size * sizeof(u16),
                            DMA_SYNC_FOR_DEVICE) != 0 ||
            vinput_notify() != 0)
            return -1;
    }
    *processed_out = processed;
    return 0;
}

static int vinput_run(void) {
    for (;;) {
        u8 status = vinput_mmio_read8(vinput.common + 20U);
        if ((status & (VIRTIO_STATUS_FEATURES_OK | VIRTIO_STATUS_DRIVER_OK)) !=
                (VIRTIO_STATUS_FEATURES_OK | VIRTIO_STATUS_DRIVER_OK) ||
            (status & VIRTIO_STATUS_DEVICE_NEEDS_RESET))
            return -1;
        u32 processed = 0U;
        if (vinput_poll_once(&processed) != 0) return -1;
        if (!processed)
            (void)syscall1(SYS_SLEEP_TICKS, VINPUT_POLL_SLEEP_TICKS);
    }
}

/* Fully quiesce the device before releasing DMA/MMIO. If either the status
 * reset or Bus Master disable cannot be confirmed, mappings are retained and
 * the service stops retrying rather than reusing memory the device may still
 * access. */
static int vinput_shutdown(void) {
    int quiesced = 1;
    if (vinput.common) {
        vinput_mmio_write8(vinput.common + 20U, 0U);
        u64 deadline = vinput_ticks() + VINPUT_TIMEOUT_TICKS;
        while (vinput_mmio_read8(vinput.common + 20U) != 0U) {
            if (vinput_ticks() >= deadline) {
                quiesced = 0;
                break;
            }
            (void)syscall1(SYS_YIELD, 0U);
        }
    }
    if (vinput.common) {
        if (syscall2(SYS_DEVICE_BUS_MASTER, VINPUT_DEVICE_CAP, 0U) == 0)
            vinput.bus_master = 0U;
        else
            quiesced = 0;
    }
    if (!quiesced) return -1;
    if (vinput.queue_region_live &&
        driver_dma_pool_free(&vinput.dma, &vinput.queue_region) != 0)
        return -1;
    vinput.queue_region_live = 0U;
    if (vinput.event_region_live &&
        driver_dma_pool_free(&vinput.dma, &vinput.event_region) != 0)
        return -1;
    vinput.event_region_live = 0U;
    if (vinput.pool_created &&
        driver_dma_pool_destroy(VINPUT_DEVICE_CAP, &vinput.dma) != 0)
        return -1;
    vinput.pool_created = 0U;
    if (vinput.mmio.mapped &&
        driver_mmio_mapping_destroy(&vinput.mmio) != 0)
        return -1;
    vinput.common = 0;
    vinput.notify = 0;
    vinput.device_config = 0;
    vinput.descriptors = 0;
    vinput.available = 0;
    vinput.used = 0;
    vinput.notify_length = 0U;
    vinput.notify_multiplier = 0U;
    vinput.queue_size = 0U;
    vinput.queue_enabled = 0U;
    vinput.driver_ok = 0U;
    vinput.mapped = 0U;
    return 0;
}

void _start(void) {
    for (;;) {
        int started = vinput_start();
        if (started == 0) {
            vinput_mouse_reset(&vinput.mouse);
            if (vinput_run() != 0) {
                vinput_log("virtio-input: device fault; resetting");
                (void)vinput_inject_state_reset();
                vinput_mouse_reset(&vinput.mouse);
            }
        } else {
            vinput_log("virtio-input: initialization rejected");
            vinput_mouse_reset(&vinput.mouse);
        }
        if (vinput_shutdown() != 0) {
            vinput_log(
                "virtio-input: DMA quiescence failed; retaining mappings");
            for (;;) (void)syscall1(SYS_SLEEP_TICKS, 100U);
        }
        (void)syscall1(SYS_SLEEP_TICKS, VINPUT_RETRY_TICKS);
    }
}

_Static_assert(sizeof(os_virtq_desc_t) == 16U,
               "VirtIO descriptor layout changed");
_Static_assert(sizeof(vinput_wire_event_t) == 8U,
               "VirtIO-input event layout changed");
_Static_assert(VINPUT_QUEUE_MAX * 16U <= VINPUT_QUEUE_AVAILABLE_OFFSET,
               "VirtIO-input descriptor table overlaps the available ring");
_Static_assert(4U + VINPUT_QUEUE_MAX * 2U <=
                   VINPUT_QUEUE_USED_OFFSET - VINPUT_QUEUE_AVAILABLE_OFFSET,
               "VirtIO-input available ring overlaps the used ring");
_Static_assert(VINPUT_QUEUE_USED_OFFSET + 4U +
                       VINPUT_QUEUE_MAX * sizeof(os_virtq_used_element_t) <=
                   VINPUT_PAGE_SIZE,
               "VirtIO-input queue rings exceed one DMA page");
