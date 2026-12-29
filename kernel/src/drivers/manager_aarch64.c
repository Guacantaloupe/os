#if defined(__aarch64__)

#include "manager_aarch64.h"
#include "manifest.h"
#include "firmware.h"

#include "../boot.h"
#include "../app_manager.h"
#include "../../include/abi/driver_control.h"
#include "../../include/abi/driver_manager_service.h"
#include "../kprintf.h"
#include "../mm/pmm.h"
#include "../mm/vmm.h"
#include "../obj/addrspace.h"
#include "../obj/cap.h"
#include "../obj/device.h"
#include "../obj/endpoint.h"
#include "../obj/irq.h"
#include "../obj/memobj.h"
#include "../obj/mmio.h"
#include "../arch/aarch64/pci.h"
#include "../sched/sched.h"
#include "../sched/thread.h"
#include "../storage/block.h"
#include "../net/netdev_endpoint.h"
#include "../string.h"

#define A64_DRIVER_MANIFEST_MAX 16U
#define A64_MODULE_TAG_MAX 128U
#define A64_IRQ_LIMIT 1020U

typedef struct {
    fdt_mmio_region_t region;
    uint32_t irq_line;
    uint8_t is_pci;
    uint8_t reserved[3];
    kernel_device_info_t pci_info;
} a64_platform_device_t;

typedef struct {
    driver_manifest_wire_t wire;
    driver_manifest_resource_t resources[DRIVER_MANIFEST_RESOURCE_MAX];
    a64_platform_device_t devices[DRIVER_MANIFEST_RESOURCE_MAX];
    char name[DRIVER_MANIFEST_NAME_MAX];
    char image[DRIVER_MANIFEST_IMAGE_TAG_MAX];
    endpoint_t *private_endpoints[DRIVER_MANIFEST_RESOURCE_MAX];
    struct memobj_quota *memory_quota;
    block_snapshot_authority_t block_snapshot_authority;
    uint64_t driver_group_id;
    int started;
    int launching;
    int stopping;
    uint32_t restart_count;
    uint64_t restart_attempt_ticks[3];
} a64_manifest_state_t;

static a64_manifest_state_t manifests[A64_DRIVER_MANIFEST_MAX];
static uint32_t manifest_count;
static int manager_prepared;
static int manager_started;
static uint8_t manager_object;
static fdt_view_t boot_dtb;
static fdt_gicv2_regs_t boot_gic;
static fdt_mmio_region_t kernel_uart;
static uint32_t kernel_uart_irq;
static endpoint_t *shared_echo_endpoint;
static endpoint_t *shared_printer_service_endpoint;

extern int aarch64_platform_authorize_spi(uint32_t line);
extern int aarch64_platform_spi_supported(uint32_t line);
extern uint64_t apic_ticks(void);

static int fixed_string_valid(const char *value, uint64_t capacity) {
    if (!value || !capacity || !value[0]) return 0;
    for (uint64_t i = 0; i < capacity; ++i) {
        if (!value[i]) {
            for (uint64_t j = i + 1; j < capacity; ++j)
                if (value[j]) return 0;
            return 1;
        }
    }
    return 0;
}

static int tag_has_manifest_prefix(const char *tag) {
    static const char prefix[] = DRIVER_MANIFEST_MODULE_PREFIX;
    return tag && memcmp(tag, prefix, sizeof(prefix) - 1U) == 0;
}

static int tag_equal(const char *a, const char *b) {
    if (!a || !b) return 0;
    for (uint32_t i = 0; i < A64_MODULE_TAG_MAX; ++i) {
        if (a[i] != b[i]) return 0;
        if (!a[i]) return 1;
    }
    return 0;
}

static int module_tag_is_unique(uint64_t index, const char *tag,
                                uint64_t module_count) {
    for (uint64_t i = 0; i < module_count; ++i) {
        if (i == index) continue;
        char other[A64_MODULE_TAG_MAX];
        const char *blob = 0;
        uint64_t size = 0;
        if (boot_module_get_info(i, other, sizeof(other), &blob, &size) == 0 &&
            tag_equal(tag, other)) return 0;
    }
    return 1;
}

static int ranges_overlap(uint64_t a, uint64_t a_size,
                          uint64_t b, uint64_t b_size) {
    if (!a_size || !b_size || a > UINT64_MAX - a_size ||
        b > UINT64_MAX - b_size) return 1;
    return a < b + b_size && b < a + a_size;
}

static int platform_device_resource_type(uint8_t type) {
    return type == DRIVER_RESOURCE_PLATFORM_DEVICE;
}

static int pci_device_resource_type(uint8_t type) {
    return type == DRIVER_RESOURCE_PCI_DEVICE ||
           type == DRIVER_RESOURCE_PCI_MATCH ||
           type == DRIVER_RESOURCE_PCI_MATCH_SUBSYSTEM;
}

static int device_resource_type(uint8_t type) {
    return platform_device_resource_type(type) ||
           pci_device_resource_type(type);
}

static int optional_irq_resource_type(uint8_t type) {
    return type == DRIVER_RESOURCE_IRQ_OPTIONAL;
}

static int resource_parent_is_optional_irq(
    const a64_manifest_state_t *state,
    const driver_manifest_resource_t *resource) {
    uint32_t parent;
    if (resource->type == DRIVER_RESOURCE_IRQ) {
        if (!resource->parent_resource) return 0;
        parent = resource->parent_resource - 1U;
    } else if (resource->type == DRIVER_RESOURCE_MMIO_REGION ||
               resource->type == DRIVER_RESOURCE_MMIO_BAR) {
        parent = resource->parent_resource;
    } else {
        return 0;
    }
    return parent < state->wire.resource_count &&
           optional_irq_resource_type(state->resources[parent].type);
}

static a64_manifest_state_t *manifest_find(uint64_t id) {
    for (uint32_t i = 0; i < manifest_count; ++i)
        if (manifests[i].wire.id == id) return &manifests[i];
    return 0;
}

int driver_manager_gpu_output_provider_count_aarch64(uint32_t *count_out) {
    if (!count_out) return -1;
    *count_out = 0;
    if (!manager_prepared || !manager_started) return -1;

    uint32_t count = 0;
    for (uint32_t i = 0; i < manifest_count; ++i) {
        const a64_manifest_state_t *state = &manifests[i];
        for (uint32_t r = 0; r < state->wire.resource_count; ++r) {
            const driver_manifest_resource_t *resource = &state->resources[r];
            if (resource->type != DRIVER_RESOURCE_ENDPOINT_PRIVATE ||
                !(resource->arg1 & DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT) ||
                (resource->rights & (CAP_READ | CAP_WRITE)) !=
                    (CAP_READ | CAP_WRITE))
                continue;
            if (++count > DRIVER_MANAGER_GPU_OUTPUT_PROVIDER_MAX) return -2;
        }
    }
    *count_out = count;
    return 0;
}

int driver_manager_pci_slot_reserved(uint8_t bus, uint8_t device) {
    if (!manager_prepared || !manager_started) return -1;
    for (uint32_t i = 0; i < manifest_count; ++i) {
        const a64_manifest_state_t *state = &manifests[i];
        for (uint32_t r = 0; r < state->wire.resource_count; ++r) {
            const a64_platform_device_t *target = &state->devices[r];
            if (target->is_pci && target->pci_info.bus == bus &&
                target->pci_info.device == device)
                return 1;
        }
    }
    return 0;
}

int driver_manager_gpu_output_provider_at_aarch64(
    uint32_t index, uint64_t *manifest_id_out, uint64_t *endpoint_slot_out) {
    if (!manifest_id_out || !endpoint_slot_out) return -1;
    *manifest_id_out = 0;
    *endpoint_slot_out = 0;
    uint32_t count = 0;
    int rc = driver_manager_gpu_output_provider_count_aarch64(&count);
    if (rc != 0) return rc;
    if (index >= count) return -2;

    uint32_t current = 0;
    for (uint32_t i = 0; i < manifest_count; ++i) {
        const a64_manifest_state_t *state = &manifests[i];
        for (uint32_t r = 0; r < state->wire.resource_count; ++r) {
            const driver_manifest_resource_t *resource = &state->resources[r];
            if (resource->type != DRIVER_RESOURCE_ENDPOINT_PRIVATE ||
                !(resource->arg1 & DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT) ||
                (resource->rights & (CAP_READ | CAP_WRITE)) !=
                    (CAP_READ | CAP_WRITE))
                continue;
            if (current++ != index) continue;
            *manifest_id_out = state->wire.id;
            *endpoint_slot_out = resource->arg0;
            return 0;
        }
    }
    return -1;
}

int driver_manager_find_service_endpoint_aarch64(
    uint64_t service_flag, uint64_t *manifest_id_out,
    uint64_t *endpoint_slot_out) {
    if ((service_flag != DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT &&
         service_flag != DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT) ||
        !manifest_id_out || !endpoint_slot_out)
        return -1;
    if (!manager_prepared || !manager_started) return -1;
    uint32_t count = 0;
    uint64_t manifest_id = 0, endpoint_slot = 0;
    for (uint32_t i = 0; i < manifest_count; ++i) {
        const a64_manifest_state_t *state = &manifests[i];
        for (uint32_t r = 0; r < state->wire.resource_count; ++r) {
            const driver_manifest_resource_t *resource = &state->resources[r];
            if (resource->type != DRIVER_RESOURCE_ENDPOINT_PRIVATE ||
                !(resource->arg1 & service_flag) ||
                (resource->rights & (CAP_READ | CAP_WRITE)) !=
                    (CAP_READ | CAP_WRITE))
                continue;
            if (++count > 1U) return -1;
            manifest_id = state->wire.id;
            endpoint_slot = resource->arg0;
        }
    }
    if (count != 1U) return -1;
    *manifest_id_out = manifest_id;
    *endpoint_slot_out = endpoint_slot;
    return 0;
}

static int manifest_owns_rw_endpoint(const a64_manifest_state_t *state,
                                     uint64_t slot) {
    if (!state || slot >= DRIVER_MANIFEST_RESOURCE_MAX) return 0;
    for (uint32_t i = 0; i < state->wire.resource_count; ++i) {
        const driver_manifest_resource_t *r = &state->resources[i];
        if (r->type == DRIVER_RESOURCE_ENDPOINT_PRIVATE &&
            r->arg0 == slot &&
            !(r->arg1 & DRIVER_ENDPOINT_PRIVATE_GPU_RENDER) &&
            (r->rights & (CAP_READ | CAP_WRITE)) ==
                (CAP_READ | CAP_WRITE) &&
            !(r->rights & (CAP_GRANT | CAP_DMA))) return 1;
    }
    return 0;
}

static const char *platform_match_compatible(uint64_t match) {
    if (match == DRIVER_PLATFORM_MATCH_PL011) return "arm,pl011";
    if (match == DRIVER_PLATFORM_MATCH_PL031) return "arm,pl031";
    return 0;
}

static int manifest_resolve_devices(a64_manifest_state_t *state) {
    uint32_t irq_lines[DRIVER_MANIFEST_RESOURCE_MAX];
    uint32_t irq_count = 0;
    uint8_t device_irq_caps[DRIVER_MANIFEST_RESOURCE_MAX] = {0};
    uint8_t device_mmio_caps[DRIVER_MANIFEST_RESOURCE_MAX] = {0};
    uint32_t device_count = 0;
    uint32_t mmio_count = 0;
    uint32_t irq_resource_count = 0;
    uint32_t broker_count = 0, snapshot_count = 0, firmware_count = 0;
    uint32_t driver_module_image_count = 0;
    for (uint32_t i = 0; i < state->wire.resource_count; ++i) {
        driver_manifest_resource_t *r = &state->resources[i];
        if (pci_device_resource_type(r->type)) {
            uint8_t bus, dev, fn;
            const uint8_t pci_rights = CAP_READ | CAP_WRITE | CAP_DMA |
                                       CAP_INPUT;
            if (!(r->rights & CAP_READ) ||
                (r->rights & (uint8_t)~pci_rights) || r->reserved ||
                ((r->rights & CAP_INPUT) && !(r->rights & CAP_WRITE)) ||
                r->parent_resource ||
                (r->type == DRIVER_RESOURCE_PCI_DEVICE &&
                 (r->arg0 > UINT8_MAX || r->arg1 >= 32U || r->arg2 >= 8U)) ||
                (r->type == DRIVER_RESOURCE_PCI_MATCH &&
                 ((r->arg0 != DRIVER_PCI_MATCH_ANY_ID &&
                   r->arg0 > UINT16_MAX) ||
                  (r->arg1 != DRIVER_PCI_MATCH_ANY_ID &&
                   r->arg1 > UINT16_MAX) ||
                  (r->arg2 != DRIVER_PCI_MATCH_ANY_CLASS &&
                   r->arg2 > 0xFFFFFFU) ||
                  (r->arg0 == DRIVER_PCI_MATCH_ANY_ID &&
                   r->arg1 == DRIVER_PCI_MATCH_ANY_ID &&
                   r->arg2 == DRIVER_PCI_MATCH_ANY_CLASS))) ||
                (r->type == DRIVER_RESOURCE_PCI_MATCH_SUBSYSTEM &&
                 ((r->rights & CAP_INPUT) || r->arg0 == 0U ||
                  r->arg0 >= UINT16_MAX ||
                  r->arg1 >= UINT16_MAX || r->arg2 > UINT32_MAX ||
                  (uint16_t)(r->arg2 >> 16) == 0U ||
                  (uint16_t)(r->arg2 >> 16) == UINT16_MAX ||
                  (uint16_t)r->arg2 == UINT16_MAX)) ||
                r->arg2 > UINT32_MAX) return -1;
            if (r->type == DRIVER_RESOURCE_PCI_MATCH ||
                r->type == DRIVER_RESOURCE_PCI_MATCH_SUBSYSTEM) {
                int match_rc = r->type == DRIVER_RESOURCE_PCI_MATCH
                    ? pci_aarch64_find_unique_match(
                        (uint16_t)r->arg0, (uint16_t)r->arg1,
                        (uint32_t)r->arg2, &bus, &dev, &fn)
                    : pci_aarch64_find_unique_subsystem_match(
                        (uint16_t)r->arg0, (uint16_t)r->arg1,
                        (uint16_t)(r->arg2 >> 16), (uint16_t)r->arg2,
                        &bus, &dev, &fn);
                if (match_rc != 0) return -1;
                r->type = DRIVER_RESOURCE_PCI_DEVICE;
                r->arg0 = bus;
                r->arg1 = dev;
                r->arg2 = fn;
            } else {
                bus = (uint8_t)r->arg0;
                dev = (uint8_t)r->arg1;
                fn = (uint8_t)r->arg2;
            }
            uint32_t identity, class_register, subsystem;
            uint8_t header;
            if (pci_aarch64_function_info(bus, dev, fn, &identity,
                                          &class_register, &header) != 0 ||
                header != 0U ||
                pci_segment_config_read(0, bus, dev, fn, 0x2CU, 32U,
                                        &subsystem) != 0) return -1;
            if ((r->rights & CAP_INPUT) &&
                !(((class_register >> 8U) & 0xFFFFFFU) == 0x0C0320U ||
                  ((uint16_t)identity == 0x1AF4U &&
                   (uint16_t)(identity >> 16) == 0x1052U &&
                   ((class_register >> 8U) & 0xFFFFFFU) == 0x090200U)))
                return -1;
            for (uint32_t j = 0; j < i; ++j) {
                const driver_manifest_resource_t *previous =
                    &state->resources[j];
                if (previous->type == DRIVER_RESOURCE_PCI_DEVICE &&
                    previous->arg0 == bus && previous->arg1 == dev &&
                    previous->arg2 == fn) return -1;
            }
            a64_platform_device_t *entry = &state->devices[i];
            entry->irq_line = UINT32_MAX;
            entry->is_pci = 1U;
            entry->pci_info = (kernel_device_info_t){
                .size = sizeof(kernel_device_info_t),
                .class_code = (class_register >> 8) & 0xFFFFFFU,
                .vendor_id = (uint16_t)identity,
                .device_id = (uint16_t)(identity >> 16),
                .bus = bus,
                .device = dev,
                .function = fn,
                .revision = (uint8_t)class_register,
                .programming_interface = (uint8_t)(class_register >> 8),
                .subclass = (uint8_t)(class_register >> 16),
                .base_class = (uint8_t)(class_register >> 24),
                .header_type = header,
                .reserved = 0U,
                .subsystem_vendor_id = (uint16_t)subsystem,
                .subsystem_device_id = (uint16_t)(subsystem >> 16),
                .reserved1 = 0U,
            };
            for (uint8_t bar = 0; bar < 6U; ++bar) {
                kernel_device_bar_info_t *bar_info =
                    &entry->pci_info.bars[bar];
                if (pci_aarch64_bar_info(bus, dev, fn, bar,
                                         &bar_info->base, &bar_info->size,
                                         &bar_info->flags) != 0) return -1;
            }
            ++device_count;
            continue;
        }
        if (r->type != DRIVER_RESOURCE_PLATFORM_DEVICE) continue;
        ++device_count;
        if (r->rights != (CAP_READ | CAP_WRITE) || r->reserved ||
            r->parent_resource || r->arg2 ||
            (r->arg0 && r->arg1) || (!r->arg0 && !r->arg1))
            return -1;
        uint32_t line;
        if (r->arg0) {
            if (r->arg0 > UINT32_MAX ||
                !fdt_root_device_is_dma_safe(&boot_dtb,
                                             (uint32_t)r->arg0) ||
                fdt_find_root_mmio_irq_phandle(
                    &boot_dtb, (uint32_t)r->arg0, &boot_gic,
                    &state->devices[i].region, &line) != 0)
                return -1;
        } else {
            const char *compatible = platform_match_compatible(r->arg1);
            if (!compatible ||
                !fdt_root_compatible_device_is_dma_safe(&boot_dtb,
                                                        compatible) ||
                fdt_find_root_mmio_irq_compatible(
                    &boot_dtb, compatible, &boot_gic,
                    &state->devices[i].region, &line) != 0)
                return -1;
        }
        if (line < 32U || line >= A64_IRQ_LIMIT) return -1;
        fdt_mmio_region_t *region = &state->devices[i].region;
        if ((region->base & (PAGE_SIZE - 1U)) ||
            (region->size & (PAGE_SIZE - 1U)) ||
            !pmm_phys_range_is_device_mmio(region->base,
                                           region->size / PAGE_SIZE) ||
            ranges_overlap(region->base, region->size,
                           kernel_uart.base, kernel_uart.size) ||
            ranges_overlap(region->base, region->size,
                           boot_gic.distributor_base,
                           boot_gic.distributor_size) ||
            ranges_overlap(region->base, region->size,
                           boot_gic.cpu_interface_base,
                           boot_gic.cpu_interface_size)) return -1;
        state->devices[i].irq_line = line;
        for (uint32_t j = 0; j < i; ++j) {
            if (platform_device_resource_type(state->resources[j].type) &&
                ranges_overlap(region->base, region->size,
                                state->devices[j].region.base,
                                state->devices[j].region.size)) return -1;
        }
    }

    for (uint32_t i = 0; i < state->wire.resource_count; ++i) {
        driver_manifest_resource_t *r = &state->resources[i];
        if (device_resource_type(r->type)) continue;
        if (resource_parent_is_optional_irq(state, r)) return -1;
        if (r->type == DRIVER_RESOURCE_IRQ_OPTIONAL) {
            if (r->rights || r->reserved || r->parent_resource ||
                r->arg0 || r->arg1 || r->arg2) return -1;
        } else if (r->type == DRIVER_RESOURCE_IRQ) {
            irq_resource_count++;
            if (!(r->rights & CAP_WRITE) ||
                (r->rights & (CAP_GRANT | CAP_DMA)) || r->reserved ||
                !r->parent_resource ||
                (r->arg0 && (r->arg0 < 32U || r->arg0 >= A64_IRQ_LIMIT)) ||
                r->arg1 || r->arg2) return -1;
            uint32_t parent = r->parent_resource - 1U;
            if (parent >= i ||
                !device_resource_type(state->resources[parent].type))
                return -1;
            uint32_t line = state->devices[parent].irq_line;
            if (pci_device_resource_type(state->resources[parent].type)) {
                const kernel_device_info_t *info =
                    &state->devices[parent].pci_info;
                if (pci_aarch64_intx_irq(info->bus, info->device,
                                         info->function, &line) != 0)
                    return -1;
            }
            if (line < 32U || line >= A64_IRQ_LIMIT ||
                (r->arg0 && r->arg0 != line)) return -1;
            r->arg0 = line;
            state->devices[parent].irq_line = line;
            if (++device_irq_caps[parent] != 1U) return -1;
            irq_lines[irq_count++] = line;
            for (uint32_t j = 0; j < i; ++j)
                if (state->resources[j].type == DRIVER_RESOURCE_IRQ &&
                    state->resources[j].arg0 == r->arg0) return -1;
        } else if (r->type == DRIVER_RESOURCE_MMIO_REGION) {
            if (r->parent_resource >= i || !(r->rights & CAP_READ) ||
                (r->rights & (CAP_GRANT | CAP_DMA)) || r->reserved ||
                r->arg2 || r->arg1 > 4096U ||
                ((!r->arg0 || !r->arg1) && (r->arg0 || r->arg1)) ||
                !platform_device_resource_type(
                    state->resources[r->parent_resource].type) ||
                !((state->resources[r->parent_resource].rights &
                   (CAP_READ | CAP_WRITE)) == (CAP_READ | CAP_WRITE)))
                return -1;
            const fdt_mmio_region_t *device =
                &state->devices[r->parent_resource].region;
            if (!r->arg0 && !r->arg1) {
                r->arg0 = device->base;
                r->arg1 = device->size / PAGE_SIZE;
            }
            if (!r->arg0 || !r->arg1) return -1;
            uint64_t bytes = r->arg1 * PAGE_SIZE;
            if ((r->arg0 & (PAGE_SIZE - 1U)) ||
                r->arg0 < device->base ||
                r->arg0 > UINT64_MAX - bytes ||
                r->arg0 + bytes > device->base + device->size)
                return -1;
            if (device_mmio_caps[r->parent_resource] == UINT8_MAX)
                return -1;
            device_mmio_caps[r->parent_resource]++;
            mmio_count++;
            for (uint32_t j = 0; j < i; ++j) {
                if (state->resources[j].type == DRIVER_RESOURCE_MMIO_REGION &&
                    ranges_overlap(r->arg0, bytes, state->resources[j].arg0,
                                   state->resources[j].arg1 * PAGE_SIZE))
                    return -1;
            }
        } else if (r->type == DRIVER_RESOURCE_MMIO_BAR) {
            if (r->parent_resource >= i || !(r->rights & CAP_READ) ||
                (r->rights & (CAP_GRANT | CAP_DMA | CAP_INPUT)) ||
                r->reserved || r->arg0 >= 6U ||
                r->arg1 > UINT64_MAX / PAGE_SIZE || !r->arg2 ||
                r->arg2 > 4096U ||
                !pci_device_resource_type(
                    state->resources[r->parent_resource].type) ||
                (state->resources[r->parent_resource].rights &
                 (CAP_READ | CAP_WRITE)) != (CAP_READ | CAP_WRITE) ||
                ((r->rights & CAP_WRITE) &&
                 !(state->resources[r->parent_resource].rights & CAP_WRITE)))
                return -1;
            uint8_t bar = (uint8_t)r->arg0;
            const kernel_device_bar_info_t *bar_info =
                &state->devices[r->parent_resource].pci_info.bars[bar];
            uint64_t size_pages = bar_info->size / PAGE_SIZE;
            if (!(bar_info->flags & KERNEL_DEVICE_BAR_PRESENT) ||
                (bar_info->flags & KERNEL_DEVICE_BAR_IO) ||
                (bar_info->base & (PAGE_SIZE - 1U)) ||
                (bar_info->size & (PAGE_SIZE - 1U)) ||
                r->arg1 > size_pages || r->arg2 > size_pages - r->arg1)
                return -1;
            if (device_mmio_caps[r->parent_resource] == UINT8_MAX)
                return -1;
            ++device_mmio_caps[r->parent_resource];
            ++mmio_count;
            for (uint32_t j = 0; j < i; ++j) {
                const driver_manifest_resource_t *previous =
                    &state->resources[j];
                if (previous->type != DRIVER_RESOURCE_MMIO_BAR ||
                    previous->parent_resource != r->parent_resource ||
                    previous->arg0 != r->arg0) continue;
                uint64_t r_end = r->arg1 + r->arg2;
                uint64_t previous_end = previous->arg1 + previous->arg2;
                if (r->arg1 < previous_end && previous->arg1 < r_end)
                    return -1;
            }
        } else if (r->type == DRIVER_RESOURCE_ENDPOINT_PRIVATE) {
            const uint64_t lifecycle_flags =
                DRIVER_ENDPOINT_PRIVATE_ORDERLY_STOP |
                DRIVER_ENDPOINT_PRIVATE_GROUP_EXIT_NOTIFY;
            const uint64_t service_flags =
                DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT |
                DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT |
                DRIVER_ENDPOINT_PRIVATE_NETDEV_CONTROL |
                DRIVER_ENDPOINT_PRIVATE_GPU_RENDER;
            if (!(r->rights & CAP_READ) ||
                (r->rights & (CAP_GRANT | CAP_DMA | CAP_INPUT)) || r->reserved ||
                r->parent_resource ||
                r->arg0 >= DRIVER_MANIFEST_RESOURCE_MAX ||
                (r->arg1 & ~(lifecycle_flags | service_flags)) ||
                ((r->arg1 &
                  (DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT |
                   DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT)) ==
                 (DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT |
                  DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT)) ||
                ((r->arg1 & lifecycle_flags) &&
                 (r->arg0 != DRIVER_MANIFEST_DRIVER_SERVICE_ENDPOINT_ID ||
                  (r->rights & (CAP_READ | CAP_WRITE)) !=
                      (CAP_READ | CAP_WRITE))) ||
                ((r->arg1 & DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT) &&
                 (r->rights & (CAP_READ | CAP_WRITE)) !=
                     (CAP_READ | CAP_WRITE)) ||
                ((r->arg1 & DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT) &&
                 (r->rights & (CAP_READ | CAP_WRITE)) !=
                     (CAP_READ | CAP_WRITE)) ||
                ((r->arg1 & DRIVER_ENDPOINT_PRIVATE_NETDEV_CONTROL) &&
                 (r->arg0 !=
                      DRIVER_MANIFEST_DRIVER_SERVICE_ENDPOINT_ID ||
                  (r->rights & (CAP_READ | CAP_WRITE)) !=
                      (CAP_READ | CAP_WRITE))) ||
                ((r->arg1 & DRIVER_ENDPOINT_PRIVATE_GPU_RENDER) &&
                 (r->arg0 ==
                      DRIVER_MANIFEST_DRIVER_SERVICE_ENDPOINT_ID ||
                  (r->arg1 &
                   (lifecycle_flags |
                    DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT |
                    DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT |
                    DRIVER_ENDPOINT_PRIVATE_NETDEV_CONTROL)) ||
                  (r->rights & (CAP_READ | CAP_WRITE)) !=
                      (CAP_READ | CAP_WRITE))) ||
                r->arg2)
                return -1;
            for (uint32_t j = 0; j < i; ++j)
                if (state->resources[j].type ==
                        DRIVER_RESOURCE_ENDPOINT_PRIVATE &&
                    state->resources[j].arg0 == r->arg0)
                    return -1;
        } else if (r->type == DRIVER_RESOURCE_ENDPOINT_MANIFEST) {
            if (r->rights != (CAP_READ | CAP_WRITE) || r->reserved ||
                r->parent_resource || !r->arg0 ||
                r->arg0 == state->wire.id ||
                r->arg1 >= DRIVER_MANIFEST_RESOURCE_MAX || r->arg2)
                return -1;
        } else if (r->type == DRIVER_RESOURCE_MEM_BROKER) {
            if ((r->rights & CAP_WRITE) == 0 ||
                (r->rights & (uint8_t)~(CAP_WRITE | CAP_GRANT)) ||
                r->reserved ||
                r->parent_resource || r->arg0 > MEMOBJ_MAX_BROKER_PAGES ||
                r->arg1 || r->arg2 || ++broker_count > 1U)
                return -1;
        } else if (r->type == DRIVER_RESOURCE_BLOCK_SNAPSHOT) {
            if (r->rights != CAP_WRITE || r->reserved ||
                r->parent_resource || r->arg0 < 2U ||
                r->arg0 >= BLOCK_DEVICE_MAX || r->arg1 || r->arg2 ||
                !broker_count || ++snapshot_count > 1U)
                return -1;
        } else if (r->type == DRIVER_RESOURCE_FIRMWARE_BLOB) {
            if (r->rights != CAP_READ || r->reserved ||
                r->parent_resource || r->arg0 > UINT32_MAX || !r->arg1 ||
                r->arg1 > DRIVER_FIRMWARE_MAX_BYTES || r->arg2 ||
                driver_firmware_blob_validate(r->arg0, r->arg1) != 0 ||
                ++firmware_count > DRIVER_MANIFEST_RESOURCE_MAX)
                return -1;
            for (uint32_t j = 0; j < i; ++j)
                if (state->resources[j].type ==
                        DRIVER_RESOURCE_FIRMWARE_BLOB &&
                    state->resources[j].arg0 == r->arg0)
                    return -1;
        } else if (r->type == DRIVER_RESOURCE_DRIVER_MODULE_IMAGE) {
            if (r->rights != CAP_READ || r->reserved ||
                r->parent_resource || !r->arg0 || r->arg0 > UINT32_MAX ||
                r->arg0 != state->wire.id || !r->arg1 ||
                r->arg1 > DRIVER_MODULE_IMAGE_MAX_BYTES || r->arg2 ||
                ++driver_module_image_count > 1U ||
                driver_module_image_validate(r->arg0, r->arg1) != 0)
                return -1;
        } else if (r->type == DRIVER_RESOURCE_ENDPOINT_SERVICE) {
            if ((r->arg0 != DRIVER_SERVICE_ECHO &&
                 r->arg0 != DRIVER_SERVICE_PRINTER &&
                 r->arg0 != DRIVER_SERVICE_USB_HOST) ||
                !(r->rights & CAP_READ) ||
                (r->rights & (CAP_GRANT | CAP_DMA)) || r->reserved ||
                r->parent_resource || r->arg1 || r->arg2)
                return -1;
            if ((r->arg0 == DRIVER_SERVICE_PRINTER ||
                 r->arg0 == DRIVER_SERVICE_USB_HOST) &&
                (r->rights & (CAP_READ | CAP_WRITE)) !=
                    (CAP_READ | CAP_WRITE))
                return -1;
        } else {
            /* PIO and direct DMA mappings remain outside the manifest
             * surface; PCI DMA still uses the explicit Memory Broker path. */
            return -1;
        }
    }

    /* A single GIC SPI has one endpoint owner in this kernel. Do not accept
     * manifests that could make interrupt ownership ambiguous. */
    for (uint32_t i = 0; i < irq_count; ++i) {
        for (uint32_t j = 0; j < i; ++j)
            if (irq_lines[i] == irq_lines[j]) return -1;
    }
    if (!device_count) {
        /* Pure software guests may receive one bounded memory broker and
         * manifest endpoint links. No hardware, IRQ, or snapshot authority. */
        if (broker_count != 1U || mmio_count || irq_resource_count ||
            snapshot_count) return -1;
        for (uint32_t i = 0; i < state->wire.resource_count; ++i) {
            uint8_t type = state->resources[i].type;
            if (type != DRIVER_RESOURCE_MEM_BROKER &&
                type != DRIVER_RESOURCE_ENDPOINT_PRIVATE &&
                type != DRIVER_RESOURCE_ENDPOINT_SERVICE &&
                type != DRIVER_RESOURCE_ENDPOINT_MANIFEST &&
                type != DRIVER_RESOURCE_FIRMWARE_BLOB &&
                type != DRIVER_RESOURCE_DRIVER_MODULE_IMAGE &&
                !optional_irq_resource_type(type)) return -1;
        }
        return 0;
    }
    if (!mmio_count) {
        for (uint32_t i = 0; i < state->wire.resource_count; ++i) {
            uint8_t type = state->resources[i].type;
            if (platform_device_resource_type(type) ||
                (type == DRIVER_RESOURCE_PCI_DEVICE &&
                 (state->resources[i].rights & CAP_WRITE)))
                return -1;
        }
    }
    uint32_t required_irq_count = 0;
    for (uint32_t i = 0; i < state->wire.resource_count; ++i) {
        uint8_t type = state->resources[i].type;
        if (platform_device_resource_type(type) &&
            (device_irq_caps[i] != 1U || !device_mmio_caps[i])) return -1;
        if (platform_device_resource_type(type)) required_irq_count++;
        if (type == DRIVER_RESOURCE_PCI_DEVICE) {
            if (state->resources[i].rights & CAP_WRITE) {
                if (device_irq_caps[i] > 1U || !device_mmio_caps[i])
                    return -1;
            } else if (device_irq_caps[i] || device_mmio_caps[i]) {
                return -1;
            }
        }
        if (type == DRIVER_RESOURCE_PCI_DEVICE && device_irq_caps[i])
            required_irq_count++;
    }
    if (irq_resource_count != required_irq_count) return -1;
    return 0;
}

int driver_manager_gpu_render_provider_count_aarch64(uint32_t *count_out) {
    if (!count_out) return -1;
    *count_out = 0;
    if (!manager_prepared || !manager_started) return -1;

    uint32_t count = 0;
    for (uint32_t i = 0; i < manifest_count; ++i) {
        const a64_manifest_state_t *state = &manifests[i];
        for (uint32_t r = 0; r < state->wire.resource_count; ++r) {
            const driver_manifest_resource_t *resource = &state->resources[r];
            if (resource->type != DRIVER_RESOURCE_ENDPOINT_PRIVATE ||
                !(resource->arg1 & DRIVER_ENDPOINT_PRIVATE_GPU_RENDER) ||
                (resource->rights & (CAP_READ | CAP_WRITE)) !=
                    (CAP_READ | CAP_WRITE))
                continue;
            if (++count > DRIVER_MANAGER_GPU_RENDER_PROVIDER_MAX) return -2;
        }
    }
    *count_out = count;
    return 0;
}

int driver_manager_install_service_endpoint_aarch64(
    struct thread *target, uint64_t manifest_id, uint64_t endpoint_slot,
    uint64_t service_flag, uint8_t rights) {
    if (!manager_prepared || !manager_started || !target ||
        !target->user_rip || endpoint_slot >= DRIVER_MANIFEST_RESOURCE_MAX ||
        (service_flag != DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT &&
         service_flag != DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT) || !rights ||
        (rights & (uint8_t)~(CAP_READ | CAP_WRITE)))
        return -1;
    a64_manifest_state_t *state = manifest_find(manifest_id);
    if (!state) return -1;
    int handle = -1;
    sched_lock();
    if (manager_started && state->started && !state->launching &&
        !state->stopping && state->private_endpoints[endpoint_slot] &&
        target->state != THREAD_DEAD) {
        for (uint32_t i = 0; i < state->wire.resource_count; ++i) {
            const driver_manifest_resource_t *resource =
                &state->resources[i];
            if (resource->type != DRIVER_RESOURCE_ENDPOINT_PRIVATE ||
                resource->arg0 != endpoint_slot ||
                !(resource->arg1 & service_flag) ||
                (resource->rights & rights) != rights)
                continue;
            handle = cap_install(target, OBJ_ENDPOINT,
                                 state->private_endpoints[endpoint_slot],
                                 rights);
            break;
        }
    }
    sched_unlock();
    return handle;
}

int driver_manager_authorize_netdev_control_endpoint_locked(
    uint64_t group_id, struct endpoint *endpoint) {
    if (!manager_started || !group_id || !endpoint) return -1;
    for (uint32_t i = 0; i < manifest_count; ++i) {
        a64_manifest_state_t *state = &manifests[i];
        if ((!state->started && !state->launching) || state->stopping ||
            state->driver_group_id != group_id ||
            state->private_endpoints[
                DRIVER_MANIFEST_DRIVER_SERVICE_ENDPOINT_ID] != endpoint)
            continue;
        for (uint32_t r = 0; r < state->wire.resource_count; ++r) {
            const driver_manifest_resource_t *resource =
                &state->resources[r];
            if (resource->type == DRIVER_RESOURCE_ENDPOINT_PRIVATE &&
                resource->arg0 ==
                    DRIVER_MANIFEST_DRIVER_SERVICE_ENDPOINT_ID &&
                (resource->arg1 & DRIVER_ENDPOINT_PRIVATE_NETDEV_CONTROL) &&
                (resource->rights & (CAP_READ | CAP_WRITE)) ==
                    (CAP_READ | CAP_WRITE))
                return 0;
        }
        return -1;
    }
    return -1;
}

static int aarch64_pci_info_matches_snapshot(
    const kernel_device_info_t *expected,
    const kernel_device_info_t *actual) {
    if (!expected || !actual || expected->size != sizeof(*expected) ||
        actual->size != sizeof(*actual) ||
        expected->vendor_id != actual->vendor_id ||
        expected->device_id != actual->device_id ||
        expected->subsystem_vendor_id != actual->subsystem_vendor_id ||
        expected->subsystem_device_id != actual->subsystem_device_id ||
        expected->class_code != actual->class_code ||
        expected->bus != actual->bus ||
        expected->device != actual->device ||
        expected->function != actual->function ||
        expected->revision != actual->revision ||
        expected->programming_interface != actual->programming_interface ||
        expected->subclass != actual->subclass ||
        expected->base_class != actual->base_class ||
        expected->header_type != actual->header_type) return 0;
    for (uint32_t bar = 0; bar < 6U; ++bar) {
        if (expected->bars[bar].base != actual->bars[bar].base ||
            expected->bars[bar].size != actual->bars[bar].size ||
            expected->bars[bar].flags != actual->bars[bar].flags)
            return 0;
    }
    return 1;
}

static int manifest_parse(const char *blob, uint64_t size,
                          a64_manifest_state_t *state) {
    if (!blob || !state || size < sizeof(driver_manifest_wire_t) ||
        size > sizeof(driver_manifest_wire_t) +
                   DRIVER_MANIFEST_RESOURCE_MAX *
                       sizeof(driver_manifest_resource_t)) return -1;
    driver_manifest_wire_t wire;
    memcpy(&wire, blob, sizeof(wire));
    if (wire.magic != DRIVER_MANIFEST_WIRE_MAGIC ||
        wire.version != DRIVER_MANIFEST_WIRE_VERSION ||
        wire.header_size != sizeof(wire) || wire.total_size != size ||
        wire.reserved0 || wire.reserved1 || wire.reserved2 ||
        wire.resource_count > DRIVER_MANIFEST_RESOURCE_MAX ||
        !wire.resource_count ||
        wire.io_port_base || wire.io_port_count ||
        (wire.restart_limit == 0 &&
         (wire.restart_irq != UINT32_MAX || wire.restart_window_ticks)) ||
        (wire.restart_limit &&
         (wire.restart_limit > 3U || wire.restart_irq < 32U ||
          wire.restart_irq >= A64_IRQ_LIMIT ||
          !wire.restart_window_ticks || wire.restart_window_ticks > 6000U)) ||
        !fixed_string_valid(wire.name, sizeof(wire.name)) ||
        !fixed_string_valid(wire.image_module, sizeof(wire.image_module)) ||
        tag_has_manifest_prefix(wire.image_module)) return -1;
    uint64_t expected = sizeof(wire) +
        (uint64_t)wire.resource_count * sizeof(driver_manifest_resource_t);
    if (expected != size || !wire.id || wire.entry < 0x400000ULL ||
        wire.entry >= (1ULL << 47) || wire.user_stack != 0x80000000ULL)
        return -1;
    memset(state, 0, sizeof(*state));
    state->wire = wire;
    memcpy(state->name, wire.name, sizeof(state->name));
    memcpy(state->image, wire.image_module, sizeof(state->image));
    memcpy(state->resources, blob + sizeof(wire),
           wire.resource_count * sizeof(driver_manifest_resource_t));
    if (wire.restart_limit) {
        int matching_irq = 0;
        for (uint32_t i = 0; i < wire.resource_count; ++i)
            if (state->resources[i].type == DRIVER_RESOURCE_IRQ &&
                state->resources[i].arg0 == wire.restart_irq)
                matching_irq = 1;
        if (!matching_irq) return -1;
    }
    return 0;
}

static int manifest_conflicts(const a64_manifest_state_t *candidate) {
    for (uint32_t i = 0; i < manifest_count; ++i) {
        const a64_manifest_state_t *active = &manifests[i];
        if (candidate->wire.id == active->wire.id) return 1;
        for (uint32_t a = 0; a < candidate->wire.resource_count; ++a) {
            if (candidate->resources[a].type != DRIVER_RESOURCE_IRQ) continue;
            for (uint32_t b = 0; b < active->wire.resource_count; ++b)
                if (active->resources[b].type == DRIVER_RESOURCE_IRQ &&
                    candidate->resources[a].arg0 ==
                        active->resources[b].arg0) return 1;
        }
        for (uint32_t a = 0; a < candidate->wire.resource_count; ++a) {
            if (candidate->resources[a].type !=
                DRIVER_RESOURCE_BLOCK_SNAPSHOT) continue;
            for (uint32_t b = 0; b < active->wire.resource_count; ++b) {
                if (active->resources[b].type ==
                        DRIVER_RESOURCE_BLOCK_SNAPSHOT &&
                    candidate->resources[a].arg0 ==
                        active->resources[b].arg0) return 1;
            }
        }
        for (uint32_t a = 0; a < candidate->wire.resource_count; ++a) {
            if (!device_resource_type(candidate->resources[a].type)) continue;
            for (uint32_t b = 0; b < active->wire.resource_count; ++b) {
                if (!device_resource_type(active->resources[b].type)) continue;
                const a64_platform_device_t *left = &candidate->devices[a];
                const a64_platform_device_t *right = &active->devices[b];
                if (!left->is_pci && !right->is_pci) {
                    if (left->irq_line == right->irq_line ||
                        ranges_overlap(left->region.base, left->region.size,
                                       right->region.base,
                                       right->region.size)) return 1;
                    continue;
                }
                if (left->is_pci && right->is_pci &&
                    left->pci_info.bus == right->pci_info.bus &&
                    left->pci_info.device == right->pci_info.device)
                    return 1; /* Cross-driver multifunction-slot lease. */
                for (uint32_t lb = 0; lb < 6U; ++lb) {
                    uint64_t left_base, left_size;
                    if (left->is_pci) {
                        const kernel_device_bar_info_t *bar =
                            &left->pci_info.bars[lb];
                        if (!(bar->flags & KERNEL_DEVICE_BAR_PRESENT) ||
                            (bar->flags & KERNEL_DEVICE_BAR_IO)) continue;
                        left_base = bar->base;
                        left_size = bar->size;
                    } else {
                        if (lb) continue;
                        left_base = left->region.base;
                        left_size = left->region.size;
                    }
                    for (uint32_t rb = 0; rb < 6U; ++rb) {
                        uint64_t right_base, right_size;
                        if (right->is_pci) {
                            const kernel_device_bar_info_t *bar =
                                &right->pci_info.bars[rb];
                            if (!(bar->flags & KERNEL_DEVICE_BAR_PRESENT) ||
                                (bar->flags & KERNEL_DEVICE_BAR_IO)) continue;
                            right_base = bar->base;
                            right_size = bar->size;
                        } else {
                            if (rb) continue;
                            right_base = right->region.base;
                            right_size = right->region.size;
                        }
                        if (left_size && right_size &&
                            ranges_overlap(left_base, left_size,
                                           right_base, right_size)) return 1;
                    }
                }
            }
        }
    }
    return 0;
}

static int manifest_firmware_ids_conflict(
    const a64_manifest_state_t *candidate) {
    if (!candidate) return 0;
    for (uint32_t i = 0; i < manifest_count; ++i) {
        const a64_manifest_state_t *active = &manifests[i];
        for (uint32_t a = 0; a < candidate->wire.resource_count; ++a) {
            const driver_manifest_resource_t *left =
                &candidate->resources[a];
            if (left->type != DRIVER_RESOURCE_FIRMWARE_BLOB) continue;
            for (uint32_t b = 0; b < active->wire.resource_count; ++b) {
                const driver_manifest_resource_t *right =
                    &active->resources[b];
                if (right->type == DRIVER_RESOURCE_FIRMWARE_BLOB &&
                    left->arg0 == right->arg0) return 1;
            }
        }
    }
    return 0;
}

static int manifest_driver_module_ids_conflict(
    const a64_manifest_state_t *candidate) {
    if (!candidate) return 0;
    for (uint32_t i = 0; i < manifest_count; ++i) {
        const a64_manifest_state_t *active = &manifests[i];
        for (uint32_t a = 0; a < candidate->wire.resource_count; ++a) {
            const driver_manifest_resource_t *left =
                &candidate->resources[a];
            if (left->type != DRIVER_RESOURCE_DRIVER_MODULE_IMAGE) continue;
            for (uint32_t b = 0; b < active->wire.resource_count; ++b) {
                const driver_manifest_resource_t *right =
                    &active->resources[b];
                if (right->type == DRIVER_RESOURCE_DRIVER_MODULE_IMAGE &&
                    left->arg0 == right->arg0) return 1;
            }
        }
    }
    return 0;
}

int driver_manager_prepare_aarch64(const fdt_view_t *dtb,
                                   const fdt_gicv2_regs_t *gic,
                                   const fdt_mmio_region_t *uart,
                                   uint32_t uart_irq) {
    if (manager_prepared || !dtb || !gic || !uart ||
        !gic->interrupt_phandle || gic->interrupt_cells != 3U) return -1;
    boot_dtb = *dtb;
    boot_gic = *gic;
    kernel_uart = *uart;
    kernel_uart_irq = uart_irq;
    manifest_count = 0;
    uint64_t module_count = 0;
    if (boot_module_list_count(&module_count) != 0) return -1;

    for (uint64_t i = 0; i < module_count; ++i) {
        char tag[A64_MODULE_TAG_MAX];
        const char *blob = 0;
        uint64_t size = 0;
        if (boot_module_get_info(i, tag, sizeof(tag), &blob, &size) != 0 ||
            !tag_has_manifest_prefix(tag)) continue;
        if (!module_tag_is_unique(i, tag, module_count) ||
            manifest_count >= A64_DRIVER_MANIFEST_MAX) {
            kprintf("a64-driver-manager: rejecting duplicate/excess manifest %s\n",
                    tag);
            continue;
        }
        a64_manifest_state_t candidate;
        int valid = manifest_parse(blob, size, &candidate) == 0;
        /* Reject a global firmware ID collision before device resolution
         * hashes/caches the candidate's firmware payloads. */
        if (valid && (manifest_firmware_ids_conflict(&candidate) ||
                      manifest_driver_module_ids_conflict(&candidate)))
            valid = 0;
        if (valid) {
            const char *image = 0;
            uint64_t image_size = 0;
            if (boot_module_find(candidate.image, &image, &image_size) != 0 ||
                !image_size ||
                (uintptr_t)image > UINTPTR_MAX - image_size ||
                image_size > UINT64_MAX - 0x400000ULL ||
                candidate.wire.entry >= 0x400000ULL + image_size)
                valid = 0;
        }
        if (valid) valid = manifest_resolve_devices(&candidate) == 0;
        if (valid && manifest_conflicts(&candidate)) valid = 0;
        for (uint32_t r = 0; valid && r < candidate.wire.resource_count; ++r) {
            if (candidate.resources[r].type == DRIVER_RESOURCE_IRQ) {
                uint32_t parent = candidate.resources[r].parent_resource - 1U;
                if (parent >= r ||
                    candidate.devices[parent].irq_line == kernel_uart_irq)
                    valid = 0;
            }
        }
        if (!valid) {
            kprintf("a64-driver-manager: rejecting invalid manifest %s\n",
                    tag);
            continue;
        }
        /* Authorize only validated, non-console SPI lines before GIC setup. */
        for (uint32_t r = 0; r < candidate.wire.resource_count; ++r) {
            if (candidate.resources[r].type != DRIVER_RESOURCE_IRQ) continue;
            uint32_t parent = candidate.resources[r].parent_resource - 1U;
            uint32_t line = candidate.devices[parent].irq_line;
            if (aarch64_platform_authorize_spi(line) != 0) {
                valid = 0;
                break;
            }
        }
        if (!valid) {
            kprintf("a64-driver-manager: rejected un-authorizable manifest %s\n",
                    tag);
            continue;
        }
        manifests[manifest_count++] = candidate;
        kprintf("a64-driver-manager: accepted %s (id %lu)\n",
                tag, candidate.wire.id);
    }
    manager_prepared = 1;
    return 0;
}

static void kill_unstarted_driver(thread_t *driver) {
    if (!driver) return;
    sched_lock();
    (void)sched_kill_user_thread_locked(driver->id);
    sched_unlock();
}

static int install_resource(thread_t *driver,
                            a64_manifest_state_t *state,
                            const driver_manifest_resource_t *r,
                            const a64_platform_device_t *device,
                            int *handles, uint32_t index) {
    if (r->type == DRIVER_RESOURCE_PLATFORM_DEVICE) {
        uint64_t pages = device->region.size / PAGE_SIZE;
        return device_install_platform_cap(
            driver, device->region.base, pages, device->irq_line,
            CAP_READ | CAP_WRITE | CAP_GRANT);
    }
    if (r->type == DRIVER_RESOURCE_PCI_DEVICE) {
        if (!device->is_pci || r->arg0 != device->pci_info.bus ||
            r->arg1 != device->pci_info.device ||
            r->arg2 != device->pci_info.function) return -1;
        uint8_t rights = r->rights;
        if (rights & CAP_WRITE) rights |= CAP_GRANT;
        int handle = device_install_pci_cap_with_irq(
            driver, device->pci_info.bus, device->pci_info.device,
            device->pci_info.function, device->irq_line,
            rights);
        if (handle < 0) return handle;
        kernel_device_info_t actual = {0};
        if (device_get_info(driver, handle, &actual) != 0) return -1;
        if (aarch64_pci_info_matches_snapshot(&device->pci_info, &actual))
            return handle;
        sched_lock();
        (void)cap_revoke(driver, handle,
                         CAP_READ | CAP_WRITE | CAP_GRANT | CAP_DMA |
                             CAP_INPUT);
        sched_unlock();
        return -1;
    }
    if (r->type == DRIVER_RESOURCE_IRQ) {
        uint32_t parent = r->parent_resource - 1U;
        if (parent >= index || handles[parent] == (int)UINT32_MAX) return -1;
        return irq_cap_install_for_device(driver, handles[parent],
                                          state->devices[parent].irq_line,
                                          r->rights);
    }
    if (r->type == DRIVER_RESOURCE_MMIO_REGION) {
        uint32_t parent = r->parent_resource;
        if (parent >= index || handles[parent] == (int)UINT32_MAX ||
            device_mmio_range_authorized(driver, handles[parent], r->arg0,
                                         r->arg1) != 0) return -1;
        if (state->resources[parent].type ==
            DRIVER_RESOURCE_PLATFORM_DEVICE)
            return mmio_cap_install_for_platform_device(
                driver, handles[parent], r->arg0, r->arg1,
                r->rights | CAP_GRANT);
        return mmio_cap_install_for_device(
            driver, handles[parent], r->arg0, r->arg1,
            r->rights | CAP_GRANT);
    }
    if (r->type == DRIVER_RESOURCE_MMIO_BAR) {
        uint32_t parent = r->parent_resource;
        uint64_t phys;
        if (parent >= index || handles[parent] == (int)UINT32_MAX ||
            device_mmio_bar_range_authorized(
                driver, handles[parent], (uint8_t)r->arg0, r->arg1, r->arg2,
                &phys) != 0) return -1;
        int handle = mmio_cap_install_for_device(
            driver, handles[parent], phys, r->arg2,
            r->rights | CAP_GRANT);
        if (handle < 0)
            kprintf("a64-driver-manager: BAR MMIO cap creation failed for %s bar=%lu phys=%lx pages=%lu\n",
                    state->name, r->arg0, phys, r->arg2);
        return handle;
    }
    if (r->type == DRIVER_RESOURCE_ENDPOINT_PRIVATE) {
        /* Reuse each manifest endpoint across bounded restarts. */
        if (r->arg0 >= DRIVER_MANIFEST_RESOURCE_MAX) return -1;
        if (!state->private_endpoints[r->arg0])
            state->private_endpoints[r->arg0] = endpoint_create();
        return state->private_endpoints[r->arg0]
                   ? cap_install(driver, OBJ_ENDPOINT,
                                 state->private_endpoints[r->arg0], r->rights)
                   : -1;
    }
    if (r->type == DRIVER_RESOURCE_ENDPOINT_SERVICE)
        return r->arg0 == DRIVER_SERVICE_ECHO && shared_echo_endpoint
                   ? cap_install(driver, OBJ_ENDPOINT, shared_echo_endpoint,
                                 r->rights)
               : r->arg0 == DRIVER_SERVICE_PRINTER &&
                         shared_printer_service_endpoint
                   ? cap_install(driver, OBJ_ENDPOINT,
                                 shared_printer_service_endpoint, r->rights)
               : r->arg0 == DRIVER_SERVICE_USB_HOST &&
                         shared_printer_service_endpoint
                   ? cap_install(driver, OBJ_ENDPOINT,
                                 shared_printer_service_endpoint, r->rights)
                   : -1;
    if (r->type == DRIVER_RESOURCE_ENDPOINT_MANIFEST) {
        a64_manifest_state_t *target = manifest_find(r->arg0);
        if (!target || target == state ||
            !manifest_owns_rw_endpoint(target, r->arg1)) return -1;
        if (!target->private_endpoints[r->arg1])
            target->private_endpoints[r->arg1] = endpoint_create();
        return target->private_endpoints[r->arg1]
                   ? cap_install(driver, OBJ_ENDPOINT,
                                 target->private_endpoints[r->arg1],
                                 r->rights)
                   : -1;
    }
    if (r->type == DRIVER_RESOURCE_MEM_BROKER) {
        if (!state->memory_quota)
            state->memory_quota = memobj_broker_create(r->arg0);
        return state->memory_quota
                   ? memobj_broker_install_existing_rights(
                         driver, state->memory_quota, r->rights)
                   : -1;
    }
    if (r->type == DRIVER_RESOURCE_BLOCK_SNAPSHOT) {
        state->block_snapshot_authority.device_id = (uint32_t)r->arg0;
        return cap_install(driver, OBJ_BLOCK_SNAPSHOT,
                           &state->block_snapshot_authority, CAP_WRITE);
    }
    if (r->type == DRIVER_RESOURCE_FIRMWARE_BLOB)
        return driver_firmware_blob_install(driver, r->arg0, r->arg1);
    if (r->type == DRIVER_RESOURCE_DRIVER_MODULE_IMAGE)
        return driver_module_image_install(driver, r->arg0, r->arg1);
    return -1;
}

static int launch_manifest(a64_manifest_state_t *state,
                           const char **failure_stage) {
    if (failure_stage) *failure_stage = "unknown";
    const char *image = 0;
    uint64_t image_size = 0;
    if (boot_module_find(state->image, &image, &image_size) != 0 ||
        !image_size || (uintptr_t)image > UINTPTR_MAX - image_size)
    {
        if (failure_stage) *failure_stage = "image module lookup";
        return -1;
    }
    uint64_t entry = 0, stack = 0;
    uint64_t pml4 = load_elf64_aarch64_driver(
        image, image_size, state->name, 0, &entry, &stack, NULL, NULL);
    if (!pml4) {
        if (failure_stage) *failure_stage = "ELF load/validation";
        return -1;
    }
    if (pml4 && (entry != state->wire.entry ||
                 stack != state->wire.user_stack)) {
        vmm_destroy_addrspace(pml4);
        pml4 = 0;
        if (failure_stage) *failure_stage = "manifest entry/stack mismatch";
    }
    if (!pml4) return -1;
    thread_t *driver = thread_create_user(state->name, entry, stack,
                                         pml4, 0, 0);
    if (!driver) {
        vmm_destroy_addrspace(pml4);
        if (failure_stage) *failure_stage = "thread creation";
        return -1;
    }
    addrspace_t *driver_as = addrspace_wrap_root(driver->group_id, pml4);
    if (!driver_as) {
        kill_unstarted_driver(driver);
        if (failure_stage) *failure_stage = "address-space object creation";
        return -1;
    }
    driver->address_space = driver_as;

    int handles[DRIVER_MANIFEST_RESOURCE_MAX];
    for (uint32_t i = 0; i < state->wire.resource_count; ++i) {
        kprintf("a64-driver-manager: installing resource %s index=%u type=%u\n",
                state->name, i, state->resources[i].type);
        if (optional_irq_resource_type(state->resources[i].type)) {
            /* Preserve later resource and capability indices without granting
             * authority. Parent validation already rejects this no-cap slot. */
            int reserved = cap_reserve(driver);
            if (reserved < 0 || reserved != (int)i) {
                kill_unstarted_driver(driver);
                if (failure_stage)
                    *failure_stage = "optional IRQ slot reservation";
                return -1;
            }
            handles[i] = (int)UINT32_MAX;
            continue;
        }
        int handle = install_resource(driver, state, &state->resources[i],
                                      &state->devices[i], handles, i);
        if (handle < 0) {
            const driver_manifest_resource_t *resource =
                &state->resources[i];
            kprintf("a64-driver-manager: resource install failed for %s index=%u type=%u parent=%u arg0=%lu arg1=%lu arg2=%lu\n",
                    state->name, i, resource->type,
                    resource->parent_resource, resource->arg0,
                    resource->arg1, resource->arg2);
            kill_unstarted_driver(driver);
            if (failure_stage) *failure_stage = "resource capability installation";
            return -1;
        }
        handles[i] = handle;
        kprintf("a64-driver-manager: installed resource %s index=%u cap=%d\n",
                state->name, i, handle);
    }
    for (uint32_t i = 0; i < state->wire.resource_count; ++i) {
        if (state->resources[i].type == DRIVER_RESOURCE_IRQ &&
            irq_driver_starting(driver, handles[i]) != 0) {
            for (uint32_t j = 0; j < state->wire.resource_count; ++j)
                if (state->resources[j].type == DRIVER_RESOURCE_IRQ)
                    irq_driver_start_cancel(driver, handles[j]);
            kill_unstarted_driver(driver);
            if (failure_stage) *failure_stage = "IRQ startup arm";
            return -1;
        }
    }
    /* Install the group identity before the thread can issue its first
     * syscall on another CPU (private service authorization reads it). */
    state->driver_group_id = driver->group_id;
    state->stopping = 0;
    if (thread_start(driver) != 0) {
        for (uint32_t i = 0; i < state->wire.resource_count; ++i)
            if (state->resources[i].type == DRIVER_RESOURCE_IRQ)
                irq_driver_start_cancel(driver, handles[i]);
        state->driver_group_id = 0U;
        kill_unstarted_driver(driver);
        if (failure_stage) *failure_stage = "thread start";
        return -1;
    }
    kprintf("a64-driver-manager: started driver thread %s tid=%lu group=%lu\n",
            state->name, driver->id, driver->group_id);
    return 0;
}

int driver_manager_install_aarch64(struct thread *supervisor,
                                   struct endpoint *events,
                                   struct endpoint *echo_endpoint,
                                   struct endpoint *printer_endpoint) {
    if (!manager_prepared || manager_started || !supervisor || !events ||
        !echo_endpoint || !printer_endpoint ||
        !supervisor->user_rip || supervisor->group_id != supervisor->id)
        return -1;
    int manager_handle = cap_install(supervisor, OBJ_DRIVER_MANAGER,
                                     &manager_object, CAP_WRITE);
    if (manager_handle < 0) return manager_handle;
    shared_echo_endpoint = echo_endpoint;
    shared_printer_service_endpoint = printer_endpoint;
    irq_set_supervisor(events);
    manager_started = 1;
    return manager_handle;
}

int driver_manager_install_service_cap_aarch64(struct thread *service) {
    if (!manager_prepared || !manager_started || !service ||
        !service->user_rip || service->group_id != service->id)
        return -1;
    return cap_install(service, OBJ_DRIVER_MANAGER, &manager_object,
                       CAP_WRITE);
}

int driver_manager_query_aarch64(
    struct thread *caller, int manager_handle, uint32_t index,
    struct os_driver_manager_entry_info *entry_out) {
    if (!caller || !entry_out || !manager_prepared || !manager_started)
        return -1;
    sched_lock();
    if (cap_resolve_rights(caller, manager_handle, OBJ_DRIVER_MANAGER,
                           CAP_WRITE) != &manager_object) {
        sched_unlock();
        return -1;
    }
    if (index >= manifest_count) {
        sched_unlock();
        return -2;
    }
    const a64_manifest_state_t *state = &manifests[index];
    uint32_t flags = OS_DRIVER_MANAGER_ENTRY_PRESENT;
    if (state->started) flags |= OS_DRIVER_MANAGER_ENTRY_RUNNING;
    if (state->launching) flags |= OS_DRIVER_MANAGER_ENTRY_STARTING;
    if (state->stopping) flags |= OS_DRIVER_MANAGER_ENTRY_STOPPING;
    *entry_out = (struct os_driver_manager_entry_info){
        .manifest_id = state->wire.id,
        .state_flags = flags,
        .reserved = 0,
    };
    size_t name_size = 0;
    while (name_size + 1U < sizeof(entry_out->name) &&
           state->name[name_size])
        name_size++;
    memcpy(entry_out->name, state->name, name_size);
    entry_out->name[name_size] = '\0';
    sched_unlock();
    return 0;
}

void driver_manager_start_aarch64(void) {
    if (!manager_prepared || !manager_started) return;
    for (uint32_t i = 0; i < manifest_count; ++i) {
        a64_manifest_state_t *state = &manifests[i];
        if (state->started) continue;
        int supported = 1;
        for (uint32_t r = 0; r < state->wire.resource_count; ++r) {
            if (state->resources[r].type == DRIVER_RESOURCE_IRQ &&
                !aarch64_platform_spi_supported(
                    (uint32_t)state->resources[r].arg0)) {
                supported = 0;
                break;
            }
        }
        if (!supported) {
            kprintf("a64-driver-manager: platform IRQ outside GIC hardware range for %s\n",
                    state->name);
            continue;
        }
        const char *failure_stage = 0;
        int rc = launch_manifest(state, &failure_stage);
        if (rc == 0) {
            state->started = 1;
        }
        else kprintf("a64-driver-manager: launch failed at %s for %s (id %lu)\n",
                     failure_stage ? failure_stage : "unknown",
                     state->name, state->wire.id);
    }
}

int driver_manager_restart_irq_aarch64(struct thread *caller,
                                       int manager_handle,
                                       uint32_t irq_line) {
    if (!caller || irq_line >= A64_IRQ_LIMIT) return -1;
    a64_manifest_state_t *state = 0;
    for (uint32_t i = 0; i < manifest_count; ++i) {
        a64_manifest_state_t *candidate = &manifests[i];
        if (!candidate->wire.restart_limit ||
            candidate->wire.restart_irq != irq_line) continue;
        if (state) return -1;
        state = candidate;
    }
    if (!state) return -1;

    uint64_t now = apic_ticks();
    sched_lock();
    if (cap_resolve_rights(caller, manager_handle, OBJ_DRIVER_MANAGER,
                           CAP_WRITE) != &manager_object ||
        !manager_started || !state->started || state->launching ||
        state->stopping ||
        !irq_restart_ready_locked(irq_line)) {
        sched_unlock();
        return -1;
    }
    uint32_t recent = 0;
    for (uint32_t i = 0; i < state->restart_count; ++i) {
        uint64_t attempted = state->restart_attempt_ticks[i];
        /* If the clock ever moves backward or wraps, keep the attempt charged
         * rather than accidentally opening a fresh restart budget. */
        if (now < attempted ||
            now - attempted < state->wire.restart_window_ticks)
            state->restart_attempt_ticks[recent++] = attempted;
    }
    state->restart_count = recent;
    if (state->restart_count >= state->wire.restart_limit) {
        sched_unlock();
        kprintf("a64-driver-manager: restart limit reached for %s; IRQ remains quarantined\n",
                state->name);
        return -2;
    }
    state->restart_attempt_ticks[state->restart_count++] = now;
    state->launching = 1;
    sched_unlock();

    const char *failure_stage = 0;
    int rc = launch_manifest(state, &failure_stage);

    sched_lock();
    state->launching = 0;
    if (rc != 0) irq_restart_failed_locked(irq_line);
    sched_unlock();
    if (rc == 0) {
        kprintf("a64-driver-manager: restarted %s (attempt %lu/%lu)\n",
                state->name, (uint64_t)state->restart_count,
                (uint64_t)state->wire.restart_limit);
    } else {
        kprintf("a64-driver-manager: restart failed at %s for %s; IRQ remains quarantined\n",
                failure_stage ? failure_stage : "unknown", state->name);
    }
    return rc;
}

int driver_manager_start_manifest_aarch64(struct thread *caller,
                                          int manager_handle,
                                          uint64_t manifest_id) {
    a64_manifest_state_t *state = manifest_find(manifest_id);
    if (!caller || !state || !manifest_id) return -1;
    for (uint32_t i = 0; i < state->wire.resource_count; ++i) {
        if (state->resources[i].type == DRIVER_RESOURCE_IRQ &&
            !aarch64_platform_spi_supported(
                (uint32_t)state->resources[i].arg0))
            return -1;
    }

    sched_lock();
    if (cap_resolve_rights(caller, manager_handle, OBJ_DRIVER_MANAGER,
                           CAP_WRITE) != &manager_object ||
        !manager_started || state->launching) {
        sched_unlock();
        return -1;
    }
    if (state->started && !state->stopping) {
        sched_unlock();
        return 0;
    }
    if (state->stopping) {
        if (!state->started || !state->driver_group_id) {
            sched_unlock();
            return -1;
        }
        int quiesced = sched_user_thread_quiesced_locked(
            state->driver_group_id);
        endpoint_t *service_endpoint = state->private_endpoints[
            DRIVER_MANIFEST_DRIVER_SERVICE_ENDPOINT_ID];
        int reopened = quiesced && service_endpoint
            ? endpoint_reopen_locked(service_endpoint) : -1;
        if (!quiesced || reopened != 0) {
            sched_unlock();
            return -1;
        }
        state->started = 0;
        app_manager_retry_group_exit_notifications_locked();
        state->stopping = 0;
        state->driver_group_id = 0;
    } else if (state->started || state->driver_group_id) {
        sched_unlock();
        return -1;
    }
    state->launching = 1;
    sched_unlock();

    const char *failure_stage = 0;
    int rc = launch_manifest(state, &failure_stage);

    sched_lock();
    state->launching = 0;
    if (rc == 0) state->started = 1;
    sched_unlock();
    if (rc == 0)
        kprintf("a64-driver-manager: started manifest %lu (%s)\n",
                manifest_id, state->name);
    else
        kprintf("a64-driver-manager: start failed at %s for %s\n",
                failure_stage ? failure_stage : "unknown", state->name);
    return rc;
}

int driver_manager_request_stop_aarch64(struct thread *caller,
                                        int manager_handle,
                                        uint64_t manifest_id) {
    a64_manifest_state_t *state = manifest_find(manifest_id);
    if (!caller || !state || !manifest_id) return -1;

    int stop_supported = 0;
    int netdev_control_supported = 0;
    for (uint32_t i = 0; i < state->wire.resource_count; ++i) {
        const driver_manifest_resource_t *resource = &state->resources[i];
        if (resource->type == DRIVER_RESOURCE_ENDPOINT_PRIVATE &&
            resource->arg0 == DRIVER_MANIFEST_DRIVER_SERVICE_ENDPOINT_ID &&
            (resource->arg1 & DRIVER_ENDPOINT_PRIVATE_ORDERLY_STOP) &&
            (resource->rights & (CAP_READ | CAP_WRITE)) ==
                (CAP_READ | CAP_WRITE)) {
            stop_supported = 1;
        }
        if (resource->type == DRIVER_RESOURCE_ENDPOINT_PRIVATE &&
            resource->arg0 == DRIVER_MANIFEST_DRIVER_SERVICE_ENDPOINT_ID &&
            (resource->arg1 & DRIVER_ENDPOINT_PRIVATE_NETDEV_CONTROL) &&
            (resource->rights & (CAP_READ | CAP_WRITE)) ==
                (CAP_READ | CAP_WRITE))
            netdev_control_supported = 1;
    }
    endpoint_t *service_endpoint = state->private_endpoints[
        DRIVER_MANIFEST_DRIVER_SERVICE_ENDPOINT_ID];
    if (!stop_supported || !service_endpoint || !state->driver_group_id)
        return -1;

    ipc_msg_t control = {0};
    control.label = OS_DRIVER_CONTROL_LABEL;
    control.data[1] = manifest_id;
    control.cap_handle = -1;

    sched_lock();
    if (cap_resolve_rights(caller, manager_handle, OBJ_DRIVER_MANAGER,
                           CAP_WRITE) != &manager_object ||
        !manager_started || !state->started || state->launching ||
        state->stopping) {
        sched_unlock();
        return -1;
    }
    uint64_t netdev_identity = 0U;
    int netdev_down = 0;
    if (netdev_control_supported) {
        netdev_down = netdev_endpoint_admin_down_group_locked(
            state->driver_group_id, service_endpoint, &netdev_identity);
        if (netdev_down < 0) {
            sched_unlock();
            return -1;
        }
    }
    control.data[0] = netdev_down
        ? OS_DRIVER_CONTROL_NETDEV_ADMIN_DOWN_AND_STOP
        : OS_DRIVER_CONTROL_ORDERLY_STOP;
    control.data[2] = netdev_down ? netdev_identity : 0U;
    state->stopping = 1;
    if (endpoint_shutdown_locked(service_endpoint, &control) != 0) {
        if (netdev_down > 0)
            netdev_endpoint_admin_rollback_down_group_locked(
                state->driver_group_id, netdev_identity);
        state->stopping = 0;
        sched_unlock();
        return -1;
    }
    app_manager_retry_group_exit_notifications_locked();
    sched_unlock();
    kprintf("a64-driver-manager: orderly stop requested for %s (id %lu)\n",
            state->name, manifest_id);
    return 0;
}

int driver_manager_notify_user_group_exit_locked(uint64_t group_id) {
    if (!group_id) return -1;
    if (!manager_started) return 0;

    int failed = 0;
    for (uint32_t i = 0; i < manifest_count; ++i) {
        a64_manifest_state_t *state = &manifests[i];
        if (!state->started || state->stopping || !state->driver_group_id)
            continue;
        if (sched_user_thread_quiesced_locked(state->driver_group_id))
            continue; /* A dead runner has already lost all guest sessions. */
        int subscribed = 0;
        for (uint32_t r = 0; r < state->wire.resource_count; ++r) {
            const driver_manifest_resource_t *resource = &state->resources[r];
            if (resource->type == DRIVER_RESOURCE_ENDPOINT_PRIVATE &&
                resource->arg0 ==
                    DRIVER_MANIFEST_DRIVER_SERVICE_ENDPOINT_ID &&
                (resource->arg1 &
                 DRIVER_ENDPOINT_PRIVATE_GROUP_EXIT_NOTIFY)) {
                subscribed = 1;
                break;
            }
        }
        if (!subscribed) continue;
        endpoint_t *endpoint = state->private_endpoints[
            DRIVER_MANIFEST_DRIVER_SERVICE_ENDPOINT_ID];
        if (!endpoint || endpoint_notify_user_group_exit_locked(
                             endpoint, group_id) != 0)
            failed = 1;
    }
    return failed ? -1 : 0;
}

#endif
