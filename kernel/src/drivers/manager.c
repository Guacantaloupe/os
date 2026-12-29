#include "manager.h"
#include "manifest.h"
#include "firmware.h"

#include "../boot.h"
#include "../app_manager.h"
#include "../../include/abi/driver_control.h"
#include "../../include/abi/driver_manager_service.h"
#include "../arch/x86_64/acpi.h"
#include "../arch/x86_64/apic.h"
#include "../arch/x86_64/pci.h"
#include "../kprintf.h"
#include "../mm/pmm.h"
#include "../mm/vmm.h"
#include "../obj/cap.h"
#include "../obj/addrspace.h"
#include "../obj/device.h"
#include "../obj/endpoint.h"
#include "../obj/irq.h"
#include "../obj/memobj.h"
#include "../obj/mmio.h"
#include "../sched/sched.h"
#include "../sched/thread.h"
#include "../storage/block.h"
#include "../net/netdev_endpoint.h"
#include "../string.h"

#if defined(__x86_64__)

#define DRIVER_MANIFEST_MAX 16
#define BOOT_MODULE_TAG_MAX 128
#define BOOT_MODULE_COUNT_MAX 64
#define MANIFEST_IRQ_MAX 24

typedef driver_manifest_resource_t manifest_resource_t;

typedef struct {
    uint64_t id;
    const char *name;
    const char *image_module;
    uint64_t entry;
    uint64_t user_stack;
    uint16_t io_port_base;
    uint16_t io_port_count;
    uint32_t restart_irq;
    uint32_t restart_limit;
    uint64_t restart_window_ticks;
    const manifest_resource_t *resources;
    uint32_t resource_count;
} driver_manifest_t;

typedef struct {
    const driver_manifest_t *manifest;
    endpoint_t *private_endpoints[DRIVER_MANIFEST_RESOURCE_MAX];
    block_snapshot_authority_t block_snapshot_authority;
    struct memobj_quota *memory_quota;
    uint64_t restart_window_start;
    uint64_t driver_group_id;
    uint32_t restart_count;
    int started;
    int launching;
    int stopping;
} manifest_state_t;

typedef struct {
    driver_manifest_t manifest;
    manifest_resource_t resources[DRIVER_MANIFEST_RESOURCE_MAX];
    char name[DRIVER_MANIFEST_NAME_MAX];
    char image_module[DRIVER_MANIFEST_IMAGE_TAG_MAX];
} external_manifest_t;

static external_manifest_t external_manifests[DRIVER_MANIFEST_MAX];
static manifest_state_t manifest_states[DRIVER_MANIFEST_MAX];
static uint32_t manifest_count;
static uint8_t manager_object;
static endpoint_t *echo_endpoint;
static endpoint_t *printer_service_endpoint;
static int manager_initialized;

typedef struct {
    uint16_t first;
    uint16_t last;
} protected_io_range_t;

/* Keep legacy platform control out of user-driver I/O bitmaps. Non-legacy
 * ports are admitted only after a manifest range matches an owned PCI I/O BAR. */
static const protected_io_range_t protected_io_ranges[] = {
    {0x0000, 0x000F}, /* DMA controller */
    {0x0020, 0x0021}, /* master PIC */
    {0x0040, 0x0043}, /* PIT */
    {0x0060, 0x0064}, /* keyboard controller */
    {0x0070, 0x0077}, /* RTC / CMOS */
    {0x0080, 0x0080}, /* POST / DMA page register */
    {0x00A0, 0x00A1}, /* slave PIC */
    {0x00C0, 0x00DF}, /* second DMA controller */
    {0x00F0, 0x00FF}, /* legacy coprocessor control */
    {0x03F8, 0x03FF}, /* COM1: kernel serial console */
    {0x0CF8, 0x0CFF}, /* PCI configuration mechanism #1 */
};

static int manifest_legacy_serial_range(uint16_t first, uint16_t count);

static int manifest_io_range_allowed(uint16_t first, uint16_t count) {
    if (!count) return 1;
    uint32_t end = (uint32_t)first + count;
    if (end > 0x10000U) return 0;
    for (uint32_t i = 0;
         i < sizeof(protected_io_ranges) / sizeof(protected_io_ranges[0]);
         ++i) {
        if ((uint32_t)first <= protected_io_ranges[i].last &&
            end > protected_io_ranges[i].first) return 0;
    }
    int acpi_reserved = acpi_io_range_reserved(first, count);
    if (acpi_reserved > 0 ||
        (acpi_reserved < 0 &&
         !manifest_legacy_serial_range(first, count))) return 0;
    return 1;
}

static int manifest_legacy_serial_range(uint16_t first, uint16_t count) {
    uint32_t end = (uint32_t)first + count;
    return count && end <= 0x10000U &&
           first >= 0x2F8 && end <= 0x300;
}

static int manifest_legacy_irq_matches_port(const driver_manifest_t *manifest,
                                            uint32_t line) {
    if (!manifest || !manifest->io_port_count) return 0;
    uint32_t end = (uint32_t)manifest->io_port_base +
                   manifest->io_port_count;
    if (line == 3)
        return manifest->io_port_base >= 0x2F8 && end <= 0x300;
    return 0;
}

static int manifest_irq_allowed(uint32_t line) {
    /* IRQ0 is the PIT source. IRQ2 is its legacy PIC cascade alias; firmware
     * commonly routes IRQ0 to GSI2, so compare the resolved GSI as well. */
    if (line == 0 || line == 2) return 0;
    uint32_t line_gsi, pit_gsi;
    uint8_t line_flags, pit_flags;
    if (acpi_irq_route(line, &line_gsi, &line_flags) != 0 ||
        acpi_irq_route(0, &pit_gsi, &pit_flags) != 0) return 0;
    (void)line_flags;
    (void)pit_flags;
    return line_gsi != pit_gsi;
}

static int manifest_irq_same_gsi(uint32_t a, uint32_t b) {
    uint32_t a_gsi, b_gsi;
    uint8_t a_flags, b_flags;
    return acpi_irq_route(a, &a_gsi, &a_flags) == 0 &&
           acpi_irq_route(b, &b_gsi, &b_flags) == 0 && a_gsi == b_gsi;
}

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

static int manifest_parse_external(const char *blob, uint64_t size,
                                   external_manifest_t *out) {
    if (!blob || !out || size < sizeof(driver_manifest_wire_t) ||
        size > sizeof(driver_manifest_wire_t) +
                   DRIVER_MANIFEST_RESOURCE_MAX * sizeof(manifest_resource_t))
        return -1;
    driver_manifest_wire_t wire;
    memcpy(&wire, blob, sizeof(wire));
    if (wire.magic != DRIVER_MANIFEST_WIRE_MAGIC ||
        wire.version != DRIVER_MANIFEST_WIRE_VERSION ||
        wire.header_size != sizeof(wire) || wire.total_size != size ||
        wire.reserved0 || wire.reserved1 || wire.reserved2 ||
        wire.resource_count > DRIVER_MANIFEST_RESOURCE_MAX ||
        !fixed_string_valid(wire.name, sizeof(wire.name)) ||
        !fixed_string_valid(wire.image_module, sizeof(wire.image_module)))
        return -1;
    uint64_t expected_size = sizeof(wire) +
        (uint64_t)wire.resource_count * sizeof(manifest_resource_t);
    if (expected_size != size) return -1;

    memset(out, 0, sizeof(*out));
    memcpy(out->name, wire.name, sizeof(out->name));
    memcpy(out->image_module, wire.image_module, sizeof(out->image_module));
    if (wire.resource_count) {
        memcpy(out->resources, blob + sizeof(wire),
               wire.resource_count * sizeof(manifest_resource_t));
    }
    out->manifest.id = wire.id;
    out->manifest.name = out->name;
    out->manifest.image_module = out->image_module;
    out->manifest.entry = wire.entry;
    out->manifest.user_stack = wire.user_stack;
    out->manifest.io_port_base = wire.io_port_base;
    out->manifest.io_port_count = wire.io_port_count;
    out->manifest.restart_irq = wire.restart_irq;
    out->manifest.restart_limit = wire.restart_limit;
    out->manifest.restart_window_ticks = wire.restart_window_ticks;
    out->manifest.resources = out->resources;
    out->manifest.resource_count = wire.resource_count;
    return 0;
}

static int module_tag_has_manifest_prefix(const char *tag) {
    static const char prefix[] = DRIVER_MANIFEST_MODULE_PREFIX;
    return tag && memcmp(tag, prefix, sizeof(prefix) - 1) == 0;
}

static int module_tag_equal(const char *a, const char *b) {
    if (!a || !b) return 0;
    for (uint32_t i = 0; i < BOOT_MODULE_TAG_MAX; ++i) {
        if (a[i] != b[i]) return 0;
        if (a[i] == '\0') return 1;
    }
    return 0;
}

static int manifest_module_tag_is_unique(uint64_t index, const char *tag,
                                         uint64_t module_count) {
    for (uint64_t i = 0; i < module_count; ++i) {
        if (i == index) continue;
        char other_tag[BOOT_MODULE_TAG_MAX];
        const char *blob = 0;
        uint64_t blob_size = 0;
        if (boot_module_get_info(i, other_tag, sizeof(other_tag), &blob,
                                 &blob_size) != 0 ||
            !module_tag_has_manifest_prefix(other_tag)) continue;
        if (module_tag_equal(tag, other_tag)) return 0;
    }
    return 1;
}

static manifest_state_t *manifest_find(uint64_t id) {
    for (uint32_t i = 0; i < manifest_count; ++i) {
        if (manifest_states[i].manifest->id == id) return &manifest_states[i];
    }
    return 0;
}

static uint32_t manifest_snapshot_device_id(const driver_manifest_t *manifest) {
    if (!manifest) return UINT32_MAX;
    for (uint32_t i = 0; i < manifest->resource_count; ++i) {
        if (manifest->resources[i].type ==
            DRIVER_RESOURCE_BLOCK_SNAPSHOT)
            return (uint32_t)manifest->resources[i].arg0;
    }
    return UINT32_MAX;
}

static int manifest_resource_is_pci_device(uint8_t type) {
    return type == DRIVER_RESOURCE_PCI_DEVICE ||
           type == DRIVER_RESOURCE_PCI_MATCH ||
           type == DRIVER_RESOURCE_PCI_MATCH_SUBSYSTEM;
}

static int manifest_resource_is_optional_irq(uint8_t type) {
    return type == DRIVER_RESOURCE_IRQ_OPTIONAL;
}

/* Optional-IRQ slots intentionally own no capability. They must never be
 * accepted as an IRQ or MMIO parent, because the encoded parent is a resource
 * index, not a capability handle. */
static int manifest_parent_is_optional_irq(
    const driver_manifest_t *manifest, const manifest_resource_t *resource) {
    uint32_t parent;
    if (resource->type == DRIVER_RESOURCE_IRQ) {
        if (!resource->parent_resource) return 0;
        parent = resource->parent_resource - 1;
    } else if (resource->type == DRIVER_RESOURCE_MMIO_REGION ||
               resource->type == DRIVER_RESOURCE_MMIO_BAR) {
        parent = resource->parent_resource;
    } else {
        return 0;
    }
    return parent < manifest->resource_count &&
           manifest_resource_is_optional_irq(
               manifest->resources[parent].type);
}

static int manifest_mmio_rights_allowed(uint8_t child, uint8_t parent) {
    const uint8_t data_rights = CAP_READ | CAP_WRITE;
    return (child & CAP_READ) &&
           !(child & CAP_INPUT) &&
           !(child & data_rights & (uint8_t)~parent) &&
           (!(child & CAP_GRANT) || (parent & CAP_GRANT));
}

static int manifest_ranges_overlap(uint64_t a, uint64_t a_size,
                                  uint64_t b, uint64_t b_size) {
    if (!a_size || !b_size || a > UINT64_MAX - a_size ||
        b > UINT64_MAX - b_size) return 1;
    return a < b + b_size && b < a + a_size;
}

static int manifest_mmio_resources_overlap(const manifest_resource_t *a,
                                           const manifest_resource_t *b) {
    if (a->type == DRIVER_RESOURCE_MMIO_REGION &&
        b->type == DRIVER_RESOURCE_MMIO_REGION) {
        return manifest_ranges_overlap(a->arg0, a->arg1 * PAGE_SIZE,
                                      b->arg0, b->arg1 * PAGE_SIZE);
    }
    if (a->type == DRIVER_RESOURCE_MMIO_BAR &&
        b->type == DRIVER_RESOURCE_MMIO_BAR &&
        a->parent_resource == b->parent_resource &&
        a->arg0 == b->arg0) {
        return manifest_ranges_overlap(a->arg1 * PAGE_SIZE,
                                      a->arg2 * PAGE_SIZE,
                                      b->arg1 * PAGE_SIZE,
                                      b->arg2 * PAGE_SIZE);
    }
    return 0;
}

static int manifest_has_overlapping_mmio(const driver_manifest_t *manifest,
                                         uint32_t index) {
    const manifest_resource_t *resource = &manifest->resources[index];
    if (resource->type != DRIVER_RESOURCE_MMIO_REGION &&
        resource->type != DRIVER_RESOURCE_MMIO_BAR) return 0;
    for (uint32_t j = 0; j < index; ++j) {
        const manifest_resource_t *previous = &manifest->resources[j];
        if ((previous->type == DRIVER_RESOURCE_MMIO_REGION ||
             previous->type == DRIVER_RESOURCE_MMIO_BAR) &&
            manifest_mmio_resources_overlap(resource, previous)) return 1;
    }
    return 0;
}

static int manifest_validate(const driver_manifest_t *manifest) {
    const uint8_t valid_rights =
        CAP_READ | CAP_WRITE | CAP_GRANT | CAP_DMA | CAP_INPUT;
    if (!manifest || !manifest->id || !manifest->name ||
        !manifest->image_module ||
        module_tag_has_manifest_prefix(manifest->image_module) ||
        manifest->entry < 0x400000ULL || manifest->entry >= (1ULL << 47) ||
        manifest->user_stack != 0x80000000ULL ||
        manifest->resource_count > CAP_TABLE_SIZE ||
        (manifest->resource_count && !manifest->resources) ||
        manifest->io_port_count > THREAD_IO_PORT_LIMIT ||
        !manifest_io_range_allowed(manifest->io_port_base,
                                   manifest->io_port_count))
        return -1;

    int restart_irq_found = manifest->restart_irq == UINT32_MAX;
    uint32_t module_image_count = 0;
    for (uint32_t i = 0; i < manifest->resource_count; ++i) {
        const manifest_resource_t *resource = &manifest->resources[i];
        if ((resource->rights == 0 &&
             !manifest_resource_is_optional_irq(resource->type)) ||
            (resource->rights & ~valid_rights))
            return -1;
        if (manifest_parent_is_optional_irq(manifest, resource)) return -1;
        if (manifest_has_overlapping_mmio(manifest, i)) return -1;
        switch (resource->type) {
        case DRIVER_RESOURCE_IRQ_OPTIONAL:
            if (resource->rights || resource->reserved ||
                resource->parent_resource || resource->arg0 ||
                resource->arg1 || resource->arg2) return -1;
            break;
        case DRIVER_RESOURCE_ENDPOINT_PRIVATE:
        case DRIVER_RESOURCE_ENDPOINT_SERVICE:
            if (!(resource->rights & CAP_READ) ||
                (resource->rights & (CAP_GRANT | CAP_DMA | CAP_INPUT)))
                return -1;
            if (resource->reserved || resource->parent_resource ||
                resource->arg2)
                return -1;
            if (resource->type == DRIVER_RESOURCE_ENDPOINT_PRIVATE) {
                const uint64_t lifecycle_flags =
                    DRIVER_ENDPOINT_PRIVATE_ORDERLY_STOP |
                    DRIVER_ENDPOINT_PRIVATE_GROUP_EXIT_NOTIFY;
                const uint64_t service_flags =
                    DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT |
                    DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT |
                    DRIVER_ENDPOINT_PRIVATE_NETDEV_CONTROL |
                    DRIVER_ENDPOINT_PRIVATE_GPU_RENDER;
                if (resource->arg0 >= DRIVER_MANIFEST_RESOURCE_MAX ||
                    (resource->arg1 & ~(lifecycle_flags | service_flags)) ||
                    ((resource->arg1 &
                      (DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT |
                       DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT)) ==
                     (DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT |
                      DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT)) ||
                    ((resource->arg1 & lifecycle_flags) &&
                     (resource->arg0 !=
                          DRIVER_MANIFEST_DRIVER_SERVICE_ENDPOINT_ID ||
                      (resource->rights & (CAP_READ | CAP_WRITE)) !=
                          (CAP_READ | CAP_WRITE))))
                    return -1;
                if ((resource->arg1 & DRIVER_ENDPOINT_PRIVATE_NETDEV_CONTROL) &&
                    (resource->arg0 !=
                         DRIVER_MANIFEST_DRIVER_SERVICE_ENDPOINT_ID ||
                     (resource->rights & (CAP_READ | CAP_WRITE)) !=
                         (CAP_READ | CAP_WRITE)))
                    return -1;
                if ((resource->arg1 & DRIVER_ENDPOINT_PRIVATE_GPU_RENDER) &&
                    (resource->arg0 ==
                         DRIVER_MANIFEST_DRIVER_SERVICE_ENDPOINT_ID ||
                     (resource->arg1 &
                      (lifecycle_flags |
                       DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT |
                       DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT |
                       DRIVER_ENDPOINT_PRIVATE_NETDEV_CONTROL)) ||
                     (resource->rights & (CAP_READ | CAP_WRITE)) !=
                         (CAP_READ | CAP_WRITE)))
                    return -1;
                if ((resource->arg1 & DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT) &&
                    (resource->rights & (CAP_READ | CAP_WRITE)) !=
                        (CAP_READ | CAP_WRITE))
                    return -1;
                if ((resource->arg1 & DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT) &&
                    (resource->rights & (CAP_READ | CAP_WRITE)) !=
                        (CAP_READ | CAP_WRITE))
                    return -1;
                for (uint32_t j = 0; j < i; ++j)
                    if (manifest->resources[j].type ==
                            DRIVER_RESOURCE_ENDPOINT_PRIVATE &&
                        manifest->resources[j].arg0 == resource->arg0)
                        return -1;
            } else if (resource->arg1) return -1;
            if (resource->type == DRIVER_RESOURCE_ENDPOINT_SERVICE) {
                if (resource->arg0 != DRIVER_SERVICE_ECHO &&
                    resource->arg0 != DRIVER_SERVICE_PRINTER &&
                    resource->arg0 != DRIVER_SERVICE_USB_HOST)
                    return -1;
                if ((resource->arg0 == DRIVER_SERVICE_PRINTER ||
                     resource->arg0 == DRIVER_SERVICE_USB_HOST) &&
                    (resource->rights & (CAP_READ | CAP_WRITE)) !=
                        (CAP_READ | CAP_WRITE))
                    return -1;
            }
            break;
        case DRIVER_RESOURCE_ENDPOINT_MANIFEST:
            if (resource->rights != (CAP_READ | CAP_WRITE) ||
                resource->reserved || resource->parent_resource ||
                !resource->arg0 || resource->arg0 == manifest->id ||
                resource->arg1 >= DRIVER_MANIFEST_RESOURCE_MAX ||
                resource->arg2) return -1;
            break;
        case DRIVER_RESOURCE_IRQ:
            if (!(resource->rights & CAP_WRITE) || resource->reserved ||
                resource->arg0 >= MANIFEST_IRQ_MAX || resource->arg0 == 0 ||
                !manifest_irq_allowed((uint32_t)resource->arg0) ||
                resource->arg1 ||
                resource->arg2 ||
                (resource->rights & (CAP_GRANT | CAP_DMA | CAP_INPUT)))
                return -1;
            if (resource->parent_resource == 0) {
                if (!manifest_legacy_irq_matches_port(
                        manifest, (uint32_t)resource->arg0)) return -1;
            } else {
                uint32_t parent = resource->parent_resource - 1;
                if (resource->arg0 >= MANIFEST_IRQ_MAX || parent >= i ||
                    !manifest_resource_is_pci_device(
                        manifest->resources[parent].type) ||
                    (manifest->resources[parent].rights &
                     (CAP_READ | CAP_WRITE)) != (CAP_READ | CAP_WRITE))
                    return -1;
            }
            for (uint32_t j = 0; j < i; ++j) {
                if (manifest->resources[j].type == DRIVER_RESOURCE_IRQ &&
                    manifest_irq_same_gsi(
                        (uint32_t)manifest->resources[j].arg0,
                        (uint32_t)resource->arg0))
                    return -1;
            }
            if (resource->arg0 == manifest->restart_irq)
                restart_irq_found = 1;
            break;
        case DRIVER_RESOURCE_PCI_DEVICE:
            if (!(resource->rights & CAP_READ) ||
                (resource->rights & (CAP_GRANT | CAP_INPUT)) ||
                resource->reserved || resource->parent_resource ||
                resource->arg0 > UINT8_MAX ||
                resource->arg1 >= 32 || resource->arg2 >= 8) return -1;
            break;
        case DRIVER_RESOURCE_PCI_MATCH:
            if (!(resource->rights & CAP_READ) || resource->reserved ||
                (resource->rights & CAP_GRANT) ||
                ((resource->rights & CAP_INPUT) &&
                 !(resource->rights & CAP_WRITE)) ||
                resource->parent_resource ||
                (resource->arg0 != DRIVER_PCI_MATCH_ANY_ID &&
                 resource->arg0 > UINT16_MAX) ||
                (resource->arg1 != DRIVER_PCI_MATCH_ANY_ID &&
                 resource->arg1 > UINT16_MAX) ||
                (resource->arg2 != DRIVER_PCI_MATCH_ANY_CLASS &&
                 resource->arg2 > 0xFFFFFFU) ||
                (resource->arg0 == DRIVER_PCI_MATCH_ANY_ID &&
                 resource->arg1 == DRIVER_PCI_MATCH_ANY_ID &&
                 resource->arg2 == DRIVER_PCI_MATCH_ANY_CLASS) ||
                ((resource->rights & CAP_INPUT) &&
                 !(resource->arg2 == 0x0C0320U ||
                   (resource->arg0 == 0x1AF4U &&
                    resource->arg1 == 0x1052U &&
                    resource->arg2 == 0x090200U)))) return -1;
            break;
        case DRIVER_RESOURCE_PCI_MATCH_SUBSYSTEM:
            if (!(resource->rights & CAP_READ) || resource->reserved ||
                (resource->rights & (CAP_GRANT | CAP_INPUT)) ||
                resource->parent_resource || resource->arg0 == 0 ||
                resource->arg0 >= UINT16_MAX ||
                resource->arg1 >= UINT16_MAX ||
                resource->arg2 > UINT32_MAX ||
                (uint16_t)(resource->arg2 >> 16) == 0 ||
                (uint16_t)(resource->arg2 >> 16) == UINT16_MAX ||
                (uint16_t)resource->arg2 == UINT16_MAX) return -1;
            break;
        case DRIVER_RESOURCE_MMIO_REGION:
            if (resource->parent_resource >= i ||
                (resource->rights & (CAP_GRANT | CAP_DMA | CAP_INPUT)) ||
                resource->reserved || resource->arg2 ||
                !manifest_resource_is_pci_device(
                    manifest->resources[resource->parent_resource].type) ||
                (manifest->resources[resource->parent_resource].rights &
                 (CAP_READ | CAP_WRITE)) != (CAP_READ | CAP_WRITE) ||
                !manifest_mmio_rights_allowed(
                    resource->rights,
                    manifest->resources[resource->parent_resource].rights) ||
                !resource->arg1 ||
                resource->arg1 > 4096) return -1;
            break;
        case DRIVER_RESOURCE_MMIO_BAR:
            if (resource->parent_resource >= i || resource->reserved ||
                (resource->rights & (CAP_GRANT | CAP_DMA)) ||
                resource->arg0 >= 6 || resource->arg1 > UINT64_MAX / 4096 ||
                !resource->arg2 || resource->arg2 > 4096 ||
                !manifest_resource_is_pci_device(
                    manifest->resources[resource->parent_resource].type) ||
                (manifest->resources[resource->parent_resource].rights &
                 (CAP_READ | CAP_WRITE)) != (CAP_READ | CAP_WRITE) ||
                !manifest_mmio_rights_allowed(
                    resource->rights,
                    manifest->resources[resource->parent_resource].rights))
                return -1;
            break;
        case DRIVER_RESOURCE_MEM_BROKER:
            if ((resource->rights & CAP_WRITE) == 0 ||
                (resource->rights & (uint8_t)~(CAP_WRITE | CAP_GRANT)) ||
                resource->reserved ||
                resource->parent_resource ||
                resource->arg0 > MEMOBJ_MAX_BROKER_PAGES ||
                resource->arg1 || resource->arg2) return -1;
            for (uint32_t j = 0; j < i; ++j) {
                if (manifest->resources[j].type ==
                    DRIVER_RESOURCE_MEM_BROKER) return -1;
            }
            break;
        case DRIVER_RESOURCE_BLOCK_SNAPSHOT: {
            int has_broker = 0;
            if (resource->rights != CAP_WRITE || resource->reserved ||
                resource->parent_resource || resource->arg0 < 2U ||
                resource->arg0 >= BLOCK_DEVICE_MAX || resource->arg1 ||
                resource->arg2) return -1;
            for (uint32_t j = 0; j < i; ++j) {
                if (manifest->resources[j].type ==
                    DRIVER_RESOURCE_MEM_BROKER) has_broker = 1;
                if (manifest->resources[j].type ==
                    DRIVER_RESOURCE_BLOCK_SNAPSHOT) return -1;
            }
            if (!has_broker) return -1;
            break;
        }
        case DRIVER_RESOURCE_FIRMWARE_BLOB:
            if (resource->rights != CAP_READ || resource->reserved ||
                resource->parent_resource || resource->arg0 > UINT32_MAX ||
                !resource->arg1 ||
                resource->arg1 > DRIVER_FIRMWARE_MAX_BYTES ||
                resource->arg2 ||
                driver_firmware_blob_validate(resource->arg0,
                                              resource->arg1) != 0)
                return -1;
            for (uint32_t j = 0; j < i; ++j)
                if (manifest->resources[j].type ==
                        DRIVER_RESOURCE_FIRMWARE_BLOB &&
                    manifest->resources[j].arg0 == resource->arg0)
                    return -1;
            break;
        case DRIVER_RESOURCE_DRIVER_MODULE_IMAGE:
            if (resource->rights != CAP_READ || resource->reserved ||
                resource->parent_resource || resource->arg2 ||
                manifest->id > UINT32_MAX ||
                resource->arg0 != manifest->id || !resource->arg1 ||
                resource->arg1 > DRIVER_MODULE_IMAGE_MAX_BYTES ||
                ++module_image_count != 1U ||
                driver_module_image_validate(resource->arg0,
                                             resource->arg1) != 0)
                return -1;
            break;
        default:
            return -1;
        }
    }
    if (manifest->restart_limit &&
        (manifest->restart_irq == UINT32_MAX ||
         !manifest->restart_window_ticks || !restart_irq_found)) return -1;
    if (!manifest->restart_limit &&
        (manifest->restart_irq != UINT32_MAX ||
         manifest->restart_window_ticks != 0)) return -1;
    return 0;
}

static void kill_unstarted_driver(thread_t *driver) {
    if (!driver) return;
    sched_lock();
    (void)sched_kill_user_thread_locked(driver->id);
    sched_unlock();
}

static int manifests_share_irq(const driver_manifest_t *a,
                               const driver_manifest_t *b) {
    for (uint32_t i = 0; i < a->resource_count; ++i) {
        if (a->resources[i].type != DRIVER_RESOURCE_IRQ) continue;
        for (uint32_t j = 0; j < b->resource_count; ++j) {
            if (b->resources[j].type == DRIVER_RESOURCE_IRQ &&
                manifest_irq_same_gsi((uint32_t)a->resources[i].arg0,
                                      (uint32_t)b->resources[j].arg0))
                return 1;
        }
    }
    return 0;
}

static int manifests_share_io_ports(const driver_manifest_t *a,
                                    const driver_manifest_t *b) {
    if (!a->io_port_count || !b->io_port_count) return 0;
    uint32_t a_start = a->io_port_base;
    uint32_t b_start = b->io_port_base;
    uint32_t a_end = a_start + a->io_port_count;
    uint32_t b_end = b_start + b->io_port_count;
    return a_start < b_end && b_start < a_end;
}

static int manifest_pci_resource_target(const manifest_resource_t *resource,
                                       uint8_t *bus, uint8_t *dev,
                                       uint8_t *fn) {
    if (resource->type == DRIVER_RESOURCE_PCI_DEVICE) {
        *bus = (uint8_t)resource->arg0;
        *dev = (uint8_t)resource->arg1;
        *fn = (uint8_t)resource->arg2;
        return 1;
    }
    if (resource->type == DRIVER_RESOURCE_PCI_MATCH_SUBSYSTEM)
        return pci_find_unique_subsystem_match(
            (uint16_t)resource->arg0, (uint16_t)resource->arg1,
            (uint16_t)(resource->arg2 >> 16), (uint16_t)resource->arg2,
            bus, dev, fn) == 0;
    if (resource->type != DRIVER_RESOURCE_PCI_MATCH) return 0;
    return pci_find_unique_match((uint16_t)resource->arg0,
                                 (uint16_t)resource->arg1,
                                 (uint32_t)resource->arg2,
                                 bus, dev, fn) == 0;
}

static int manifest_pci_resources_overlap(const manifest_resource_t *a,
                                          const manifest_resource_t *b) {
    if (!manifest_resource_is_pci_device(a->type) ||
        !manifest_resource_is_pci_device(b->type)) return 0;
    if (a->type == DRIVER_RESOURCE_PCI_DEVICE &&
        b->type == DRIVER_RESOURCE_PCI_DEVICE)
        return a->arg0 == b->arg0 && a->arg1 == b->arg1 &&
               a->arg2 == b->arg2;

    uint8_t a_bus, a_dev, a_fn, b_bus, b_dev, b_fn;
    return manifest_pci_resource_target(a, &a_bus, &a_dev, &a_fn) &&
           manifest_pci_resource_target(b, &b_bus, &b_dev, &b_fn) &&
           a_bus == b_bus && a_dev == b_dev && a_fn == b_fn;
}

static int manifest_has_duplicate_pci_target(const driver_manifest_t *manifest) {
    for (uint32_t i = 0; i < manifest->resource_count; ++i) {
        for (uint32_t j = 0; j < i; ++j) {
            if (manifest_pci_resources_overlap(&manifest->resources[i],
                                               &manifest->resources[j]))
                return 1;
        }
    }
    return 0;
}

static int manifests_share_pci_target(const driver_manifest_t *a,
                                      const driver_manifest_t *b) {
    for (uint32_t i = 0; i < a->resource_count; ++i) {
        for (uint32_t j = 0; j < b->resource_count; ++j) {
            if (manifest_pci_resources_overlap(&a->resources[i],
                                               &b->resources[j]))
                return 1;
        }
    }
    return 0;
}

/* Resolve the physical pages that a manifest would expose to a driver.
 * Resolve BAR children from the already validated parent selector so that
 * two distinct PCI functions cannot accidentally receive aliased MMIO pages. */
static int manifest_mmio_physical_range(const driver_manifest_t *manifest,
                                        const manifest_resource_t *resource,
                                        uint64_t *base_out,
                                        uint64_t *size_out) {
    if (!manifest || !resource || !base_out || !size_out) return -1;
    uint64_t base;
    uint64_t pages;
    if (resource->type == DRIVER_RESOURCE_MMIO_REGION) {
        base = resource->arg0;
        pages = resource->arg1;
    } else if (resource->type == DRIVER_RESOURCE_MMIO_BAR) {
        if (resource->parent_resource >= manifest->resource_count)
            return -1;
        const manifest_resource_t *parent =
            &manifest->resources[resource->parent_resource];
        uint8_t bus, dev, fn;
        if (!manifest_pci_resource_target(parent, &bus, &dev, &fn) ||
            !pci_mmio_bar_range(bus, dev, fn, (uint8_t)resource->arg0,
                                resource->arg1, resource->arg2, &base))
            return -1;
        pages = resource->arg2;
    } else {
        return 0;
    }
    if (!pages || pages > UINT64_MAX / PAGE_SIZE) return -1;
    uint64_t size = pages * PAGE_SIZE;
    if ((base & (PAGE_SIZE - 1)) || base > UINT64_MAX - size) return -1;
    *base_out = base;
    *size_out = size;
    return 1;
}

static int manifests_share_mmio(const driver_manifest_t *a,
                                const driver_manifest_t *b) {
    for (uint32_t i = 0; i < a->resource_count; ++i) {
        uint64_t a_base, a_size;
        int a_result = manifest_mmio_physical_range(
            a, &a->resources[i], &a_base, &a_size);
        if (a_result < 0) {
            kprintf("driver-manager: invalid MMIO range in %s resource %u\n",
                    a->name, i);
            return 1;
        }
        if (!a_result) continue;
        for (uint32_t j = 0; j < b->resource_count; ++j) {
            uint64_t b_base, b_size;
            int b_result = manifest_mmio_physical_range(
                b, &b->resources[j], &b_base, &b_size);
            if (b_result < 0) {
                kprintf("driver-manager: invalid MMIO range in %s resource %u\n",
                        b->name, j);
                return 1;
            }
            if (b_result && manifest_ranges_overlap(
                    a_base, a_size, b_base, b_size)) {
                kprintf("driver-manager: MMIO overlap %s[%u]=%lx+%lx %s[%u]=%lx+%lx\n",
                        a->name, i, a_base, a_size,
                        b->name, j, b_base, b_size);
                return 1;
            }
        }
    }
    return 0;
}

static int manifests_share_firmware_id(const driver_manifest_t *a,
                                       const driver_manifest_t *b) {
    if (!a || !b) return 0;
    for (uint32_t i = 0; i < a->resource_count; ++i) {
        const manifest_resource_t *left = &a->resources[i];
        if (left->type != DRIVER_RESOURCE_FIRMWARE_BLOB) continue;
        for (uint32_t j = 0; j < b->resource_count; ++j) {
            const manifest_resource_t *right = &b->resources[j];
            if (right->type == DRIVER_RESOURCE_FIRMWARE_BLOB &&
                left->arg0 == right->arg0) return 1;
        }
    }
    return 0;
}

static int manifest_mmio_runtime_overlaps(
    thread_t *driver, const manifest_state_t *state, const int *handles,
    uint32_t index, uint64_t base, uint64_t size) {
    const driver_manifest_t *manifest = state->manifest;
    for (uint32_t i = 0; i < index; ++i) {
        const manifest_resource_t *previous = &manifest->resources[i];
        uint64_t previous_base, previous_size;
        if (previous->type == DRIVER_RESOURCE_MMIO_REGION) {
            previous_base = previous->arg0;
            previous_size = previous->arg1 * PAGE_SIZE;
        } else if (previous->type == DRIVER_RESOURCE_MMIO_BAR) {
            if (device_mmio_bar_range_authorized(
                    driver, handles[previous->parent_resource],
                    (uint8_t)previous->arg0, previous->arg1,
                    previous->arg2, &previous_base) != 0) return -1;
            previous_size = previous->arg2 * PAGE_SIZE;
        } else {
            continue;
        }
        if (manifest_ranges_overlap(base, size, previous_base,
                                    previous_size)) return 1;
    }
    return 0;
}

static int install_manifest_resource(thread_t *driver,
                                     manifest_state_t *state,
                                     const manifest_resource_t *resource,
                                     int *handles, uint32_t index) {
    switch (resource->type) {
    case DRIVER_RESOURCE_ENDPOINT_PRIVATE:
        if (resource->arg0 >= DRIVER_MANIFEST_RESOURCE_MAX) return -1;
        if (!state->private_endpoints[resource->arg0])
            return -1;
        return cap_install(driver, OBJ_ENDPOINT,
                           state->private_endpoints[resource->arg0],
                           resource->rights);
    case DRIVER_RESOURCE_ENDPOINT_SERVICE:
        if (resource->arg0 == DRIVER_SERVICE_ECHO && echo_endpoint)
            return cap_install(driver, OBJ_ENDPOINT, echo_endpoint,
                               resource->rights);
        if (resource->arg0 == DRIVER_SERVICE_PRINTER &&
            printer_service_endpoint)
            return cap_install(driver, OBJ_ENDPOINT,
                               printer_service_endpoint, resource->rights);
        if (resource->arg0 == DRIVER_SERVICE_USB_HOST &&
            printer_service_endpoint)
            return cap_install(driver, OBJ_ENDPOINT,
                               printer_service_endpoint, resource->rights);
        return -1;
    case DRIVER_RESOURCE_ENDPOINT_MANIFEST: {
        manifest_state_t *target = manifest_find(resource->arg0);
        if (!target || target == state ||
            resource->arg1 >= DRIVER_MANIFEST_RESOURCE_MAX ||
            !target->private_endpoints[resource->arg1]) return -1;
        int authorized = 0;
        for (uint32_t i = 0; i < target->manifest->resource_count; ++i) {
            const manifest_resource_t *target_resource =
                &target->manifest->resources[i];
            if (target_resource->type == DRIVER_RESOURCE_ENDPOINT_PRIVATE &&
                target_resource->arg0 == resource->arg1 &&
                (!(target_resource->arg1 &
                   DRIVER_ENDPOINT_PRIVATE_GPU_RENDER) ||
                 state->manifest->id ==
                     DRIVER_MANIFEST_GPU_RENDER_CLIENT_ID) &&
                (target_resource->rights & (CAP_READ | CAP_WRITE)) ==
                    (CAP_READ | CAP_WRITE) &&
                !(target_resource->rights & (CAP_GRANT | CAP_DMA))) {
                authorized = 1;
                break;
            }
        }
        return authorized
            ? cap_install(driver, OBJ_ENDPOINT,
                          target->private_endpoints[resource->arg1],
                          resource->rights)
            : -1;
    }
    case DRIVER_RESOURCE_IRQ:
        if (resource->parent_resource) {
            uint32_t parent = resource->parent_resource - 1;
            if (parent >= index ||
                handles[parent] == (int)UINT32_MAX) return -1;
            return irq_cap_install_for_device(
                driver, handles[parent], (uint32_t)resource->arg0,
                resource->rights);
        }
        return irq_cap_install(driver, (uint32_t)resource->arg0,
                               resource->rights);
    case DRIVER_RESOURCE_PCI_DEVICE: {
        /* Delegate only within this driver's isolated thread group. Device
         * entry points and cap_transfer enforce the same owner-group check.
         * Read-only PCI config access does not receive delegation authority. */
        uint8_t rights = resource->rights;
        if (rights & CAP_WRITE) rights |= CAP_GRANT;
        return device_install_pci_cap(driver, (uint8_t)resource->arg0,
                                      (uint8_t)resource->arg1,
                                      (uint8_t)resource->arg2,
                                      rights);
    }
    case DRIVER_RESOURCE_PCI_MATCH: {
        uint8_t rights = resource->rights;
        if (rights & CAP_WRITE) rights |= CAP_GRANT;
        return device_install_pci_match_cap(
            driver, (uint16_t)resource->arg0, (uint16_t)resource->arg1,
            (uint32_t)resource->arg2, rights);
    }
    case DRIVER_RESOURCE_PCI_MATCH_SUBSYSTEM: {
        uint8_t rights = resource->rights;
        if (rights & CAP_WRITE) rights |= CAP_GRANT;
        return device_install_pci_match_subsystem_cap(
            driver, (uint16_t)resource->arg0, (uint16_t)resource->arg1,
            (uint16_t)(resource->arg2 >> 16), (uint16_t)resource->arg2,
            rights);
    }
    case DRIVER_RESOURCE_MMIO_REGION:
        if (resource->parent_resource >= index) return -1;
        if (handles[resource->parent_resource] == (int)UINT32_MAX) return -1;
        if (device_mmio_range_authorized(
                driver, handles[resource->parent_resource], resource->arg0,
                resource->arg1) != 0) return -1;
        if (manifest_mmio_runtime_overlaps(
                driver, state, handles, index, resource->arg0,
                resource->arg1 * PAGE_SIZE) != 0) return -1;
        return mmio_cap_install_for_device(
            driver, handles[resource->parent_resource], resource->arg0,
            resource->arg1, resource->rights | CAP_GRANT);
    case DRIVER_RESOURCE_MMIO_BAR: {
        if (resource->parent_resource >= index) return -1;
        if (handles[resource->parent_resource] == (int)UINT32_MAX) return -1;
        uint64_t phys = 0;
        if (device_mmio_bar_range_authorized(
                driver, handles[resource->parent_resource],
                (uint8_t)resource->arg0, resource->arg1, resource->arg2,
                &phys) != 0) {
            kprintf("driver-manager: %s BAR%lu range rejected\n",
                    state->manifest->name, resource->arg0);
            return -1;
        }
        if (manifest_mmio_runtime_overlaps(
                driver, state, handles, index, phys,
                resource->arg2 * PAGE_SIZE) != 0) {
            kprintf("driver-manager: %s BAR%lu overlaps another MMIO grant\n",
                    state->manifest->name, resource->arg0);
            return -1;
        }
        int handle = mmio_cap_install_for_device(
            driver, handles[resource->parent_resource], phys,
            resource->arg2, resource->rights | CAP_GRANT);
        if (handle < 0)
            kprintf("driver-manager: %s BAR%lu MMIO cap creation failed\n",
                    state->manifest->name, resource->arg0);
        return handle;
    }
    case DRIVER_RESOURCE_MEM_BROKER:
        if (!state->memory_quota)
            state->memory_quota = memobj_broker_create(resource->arg0);
        return state->memory_quota
            ? memobj_broker_install_existing_rights(
                  driver, state->memory_quota, resource->rights)
            : -1;
    case DRIVER_RESOURCE_BLOCK_SNAPSHOT:
        state->block_snapshot_authority.device_id =
            (uint32_t)resource->arg0;
        return cap_install(driver, OBJ_BLOCK_SNAPSHOT,
                           &state->block_snapshot_authority, CAP_WRITE);
    case DRIVER_RESOURCE_FIRMWARE_BLOB:
        return driver_firmware_blob_install(driver, resource->arg0,
                                            resource->arg1);
    case DRIVER_RESOURCE_DRIVER_MODULE_IMAGE:
        return driver_module_image_install(driver, resource->arg0,
                                           resource->arg1);
    default:
        return -1;
    }
}

static int launch_manifest(manifest_state_t *state) {
    const driver_manifest_t *manifest = state->manifest;
    if (!manifest || manifest->resource_count > CAP_TABLE_SIZE ||
        manifest->entry < 0x400000ULL ||
        manifest->user_stack != 0x80000000ULL) return -1;

    const char *image_start = 0;
    uint64_t image_size = 0;
    if (boot_module_find(manifest->image_module, &image_start,
                         &image_size) != 0 || !image_size ||
        (uintptr_t)image_start > UINTPTR_MAX - image_size) return -1;
    uint64_t entry = 0, stack = 0, brk_base = 0, brk_limit = 0;
    uint64_t pml4 = load_elf64_user_image(
        image_start, image_size, manifest->name, &entry, &stack,
        &brk_base, &brk_limit);
    (void)brk_base;
    (void)brk_limit;
    if (pml4 && entry != manifest->entry) {
        vmm_destroy_addrspace(pml4);
        pml4 = 0;
    }
    if (!pml4) {
        kprintf("driver-manager: ELF load failed for %s\n", manifest->name);
        return -1;
    }
    thread_t *driver = thread_create_user(
        manifest->name, entry, stack, pml4,
        manifest->io_port_base, manifest->io_port_count);
    if (!driver) {
        vmm_destroy_addrspace(pml4);
        kprintf("driver-manager: thread allocation failed for %s\n",
                manifest->name);
        return -1;
    }
    addrspace_t *driver_as = addrspace_wrap_root(driver->group_id, pml4);
    if (!driver_as) {
        kill_unstarted_driver(driver);
        return -1;
    }
    driver->address_space = driver_as;

    int handles[CAP_TABLE_SIZE];
    for (uint32_t i = 0; i < manifest->resource_count; ++i) {
        if (manifest_resource_is_optional_irq(
                manifest->resources[i].type)) {
            /* Keep the manifest layout fixed without installing a capability.
             * Reserve the handle index so later firmware/MMIO handles stay
             * aligned with their manifest resource slots. Parent validation
             * already rejects references to this no-cap slot. */
            int reserved = cap_reserve(driver);
            if (reserved < 0 || reserved != (int)i) {
                kill_unstarted_driver(driver);
                return -1;
            }
            handles[i] = (int)UINT32_MAX;
            continue;
        }
        int handle = install_manifest_resource(driver, state,
                                               &manifest->resources[i],
                                               handles, i);
        if (handle < 0) {
            kprintf("driver-manager: %s resource %u type %u grant failed\n",
                    manifest->name, i,
                    (unsigned)manifest->resources[i].type);
            kill_unstarted_driver(driver);
            return -1;
        }
        handles[i] = handle;
    }
    /* Keep manifest resource handles stable. Drivers may request their own
     * address-space capability lazily with SYS_ADDRSPACE_SELF. */
    if (cap_install(driver, OBJ_ADDRSPACE, driver_as,
                    CAP_READ | CAP_WRITE) < 0) {
        kill_unstarted_driver(driver);
        return -1;
    }
    if (manifest->io_port_count &&
        !manifest_legacy_serial_range(manifest->io_port_base,
                                      manifest->io_port_count)) {
        int authorized = 0;
        for (uint32_t i = 0; i < manifest->resource_count; ++i) {
            if (manifest_resource_is_pci_device(
                    manifest->resources[i].type) &&
                device_io_range_authorized(driver, handles[i],
                                           manifest->io_port_base,
                                           manifest->io_port_count) == 0) {
                authorized = 1;
                break;
            }
        }
        if (!authorized) {
            kill_unstarted_driver(driver);
            return -1;
        }
    }
    for (uint32_t i = 0; i < manifest->resource_count; ++i) {
        if (manifest->resources[i].type == DRIVER_RESOURCE_IRQ &&
            irq_driver_starting(driver, handles[i]) != 0) {
            for (uint32_t j = 0; j < manifest->resource_count; ++j)
                if (manifest->resources[j].type == DRIVER_RESOURCE_IRQ)
                    irq_driver_start_cancel(driver, handles[j]);
            kill_unstarted_driver(driver);
            return -1;
        }
    }
    /* Publish the group identity before the runnable thread can execute. A
     * managed service capability (such as netdev control) may be validated
     * during its first syscall on another CPU. */
    state->driver_group_id = driver->group_id;
    state->stopping = 0;
    if (thread_start(driver) != 0) {
        for (uint32_t i = 0; i < manifest->resource_count; ++i)
            if (manifest->resources[i].type == DRIVER_RESOURCE_IRQ)
                irq_driver_start_cancel(driver, handles[i]);
        state->driver_group_id = 0U;
        kill_unstarted_driver(driver);
        return -1;
    }
    return 0;
}

int driver_manager_install(struct thread *supervisor,
                           struct endpoint *echo_ep,
                           struct endpoint *printer_ep) {
    if (!supervisor || !echo_ep || !printer_ep || manager_initialized)
        return -1;
    manifest_count = 0;

    uint64_t module_count = 0;
    if (boot_module_list_count(&module_count) != 0) return -1;
    for (uint64_t i = 0; i < module_count; ++i) {
        char tag[BOOT_MODULE_TAG_MAX];
        const char *blob = 0;
        uint64_t blob_size = 0;
        if (boot_module_get_info(i, tag, sizeof(tag), &blob, &blob_size) != 0 ||
            !module_tag_has_manifest_prefix(tag)) continue;
        if (!manifest_module_tag_is_unique(i, tag, module_count)) {
            kprintf("driver-manager: rejecting duplicate manifest module tag %s\n",
                    tag);
            continue;
        }
        if (manifest_count >= DRIVER_MANIFEST_MAX) {
            kprintf("driver-manager: manifest limit reached; ignoring %s\n",
                    tag);
            continue;
        }
        external_manifest_t *external = &external_manifests[manifest_count];
        int valid = manifest_parse_external(blob, blob_size, external) == 0;
        const char *reject_reason = valid ? NULL : "wire parse";
        /* Firmware IDs identify boot blobs globally, not just within one
         * manifest. Check against already accepted policies before manifest
         * validation can populate the ID-keyed immutable-blob cache. */
        for (uint32_t j = 0; valid && j < manifest_count; ++j) {
            if (manifests_share_firmware_id(
                    manifest_states[j].manifest, &external->manifest)) {
                valid = 0;
                reject_reason = "firmware ID collision";
            }
        }
        if (valid && manifest_validate(&external->manifest) != 0) {
            valid = 0;
            reject_reason = "policy validation";
        }
        if (valid && manifest_has_duplicate_pci_target(&external->manifest)) {
            valid = 0;
            reject_reason = "duplicate PCI target in manifest";
        }
        uint32_t snapshot_id = valid
            ? manifest_snapshot_device_id(&external->manifest) : UINT32_MAX;
        for (uint32_t j = 0; valid && j < manifest_count; ++j) {
            uint32_t existing_snapshot_id = manifest_snapshot_device_id(
                manifest_states[j].manifest);
            const char *conflict = NULL;
            if (manifest_states[j].manifest->id == external->manifest.id) {
                conflict = "manifest ID collision";
            } else if (manifests_share_irq(manifest_states[j].manifest,
                                           &external->manifest)) {
                conflict = "overlapping IRQ";
            } else if (manifests_share_io_ports(manifest_states[j].manifest,
                                                &external->manifest)) {
                conflict = "overlapping I/O ports";
            } else if (manifests_share_pci_target(
                           manifest_states[j].manifest,
                           &external->manifest)) {
                conflict = "overlapping PCI target";
            } else if (manifests_share_mmio(manifest_states[j].manifest,
                                            &external->manifest)) {
                conflict = "overlapping or invalid MMIO range";
            } else if (snapshot_id != UINT32_MAX &&
                       existing_snapshot_id == snapshot_id) {
                conflict = "block snapshot ID collision";
            }
            if (conflict) {
                valid = 0;
                reject_reason = conflict;
            }
        }
        if (!valid) {
            kprintf("driver-manager: rejecting manifest module %s (%s)\n",
                    tag, reject_reason ? reject_reason : "unknown reason");
            continue;
        }
        manifest_states[manifest_count++].manifest = &external->manifest;
        kprintf("driver-manager: accepted boot manifest %s (id %lu)\n",
                tag, external->manifest.id);
    }

    echo_endpoint = echo_ep;
    printer_service_endpoint = printer_ep;
    for (uint32_t i = 0; i < manifest_count; ++i) {
        const driver_manifest_t *manifest = manifest_states[i].manifest;
        for (uint32_t r = 0; r < manifest->resource_count; ++r) {
            const manifest_resource_t *resource = &manifest->resources[r];
            if (resource->type != DRIVER_RESOURCE_ENDPOINT_PRIVATE ||
                resource->arg0 >= DRIVER_MANIFEST_RESOURCE_MAX ||
                manifest_states[i].private_endpoints[resource->arg0])
                continue;
            manifest_states[i].private_endpoints[resource->arg0] =
                endpoint_create();
            if (!manifest_states[i].private_endpoints[resource->arg0])
                return -1;
        }
    }
    int handle = cap_install(supervisor, OBJ_DRIVER_MANAGER,
                             &manager_object, CAP_WRITE);
    if (handle < 0) return handle;
    manager_initialized = 1;

    return handle;
}

int driver_manager_pci_bdf_reserved(uint8_t bus, uint8_t device,
                                    uint8_t function) {
    if (!manager_initialized) return -1;
    for (uint32_t i = 0; i < manifest_count; ++i) {
        const driver_manifest_t *manifest = manifest_states[i].manifest;
        if (!manifest) continue;
        for (uint32_t r = 0; r < manifest->resource_count; ++r) {
            uint8_t target_bus, target_device, target_function;
            if (manifest_pci_resource_target(&manifest->resources[r],
                                             &target_bus, &target_device,
                                             &target_function) &&
                target_bus == bus && target_device == device &&
                target_function == function)
                return 1;
        }
    }
    return 0;
}

int driver_manager_pci_slot_reserved(uint8_t bus, uint8_t device) {
    if (!manager_initialized) return -1;
    for (uint32_t i = 0; i < manifest_count; ++i) {
        const driver_manifest_t *manifest = manifest_states[i].manifest;
        if (!manifest) continue;
        for (uint32_t r = 0; r < manifest->resource_count; ++r) {
            uint8_t target_bus, target_device, target_function;
            if (manifest_pci_resource_target(&manifest->resources[r],
                                             &target_bus, &target_device,
                                             &target_function) &&
                target_bus == bus && target_device == device)
                return 1;
        }
    }
    return 0;
}

int driver_manager_install_service_cap(struct thread *service) {
    if (!manager_initialized || !service || !service->user_rip ||
        service->group_id != service->id)
        return -1;
    return cap_install(service, OBJ_DRIVER_MANAGER, &manager_object,
                       CAP_WRITE);
}

int driver_manager_query(struct thread *caller, int manager_handle,
                         uint32_t index,
                         struct os_driver_manager_entry_info *entry_out) {
    if (!caller || !entry_out || !manager_initialized) return -1;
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
    const manifest_state_t *state = &manifest_states[index];
    uint32_t flags = OS_DRIVER_MANAGER_ENTRY_PRESENT;
    if (state->started) flags |= OS_DRIVER_MANAGER_ENTRY_RUNNING;
    if (state->launching) flags |= OS_DRIVER_MANAGER_ENTRY_STARTING;
    if (state->stopping) flags |= OS_DRIVER_MANAGER_ENTRY_STOPPING;
    *entry_out = (struct os_driver_manager_entry_info){
        .manifest_id = state->manifest->id,
        .state_flags = flags,
        .reserved = 0,
    };
    size_t name_size = 0;
    while (name_size + 1U < sizeof(entry_out->name) &&
           state->manifest->name[name_size])
        name_size++;
    memcpy(entry_out->name, state->manifest->name, name_size);
    entry_out->name[name_size] = '\0';
    sched_unlock();
    return 0;
}

void driver_manager_start_external_manifests(void) {
    if (!manager_initialized) return;
    /* Called after the IRQ supervisor and shared services are running. */
    for (uint32_t i = 0; i < manifest_count; ++i) {
        manifest_state_t *state = &manifest_states[i];
        if (state->started || state->launching) continue;
        state->launching = 1;
        int rc = launch_manifest(state);
        state->launching = 0;
        if (rc == 0) state->started = 1;
        else kprintf("driver-manager: boot launch failed for %s (id %lu)\n",
                     state->manifest->name, state->manifest->id);
    }
}

static int driver_manager_start_manifest_internal(
    struct thread *caller, int manager_handle, uint64_t manifest_id,
    int require_manager_capability) {
    manifest_state_t *state = manifest_find(manifest_id);
    if (!manager_initialized || !state) return -1;

    sched_lock();
    if ((require_manager_capability &&
         (!caller || cap_resolve_rights(caller, manager_handle,
                                        OBJ_DRIVER_MANAGER, CAP_WRITE) !=
                        &manager_object)) ||
        state->launching) {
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

    int rc = launch_manifest(state);

    sched_lock();
    state->launching = 0;
    if (rc == 0) state->started = 1;
    sched_unlock();
    if (rc == 0)
        kprintf("driver-manager: started manifest %lu (%s)\n",
                manifest_id, state->manifest->name);
    return rc;
}

int driver_manager_start_manifest(uint64_t manifest_id) {
    return driver_manager_start_manifest_internal(0, -1, manifest_id, 0);
}

int driver_manager_install_manifest_endpoint(
    struct thread *target, uint64_t manifest_id, uint64_t endpoint_slot,
    uint8_t rights) {
    if (!manager_initialized || !target || !target->user_rip ||
        !target->linux_process || endpoint_slot >= DRIVER_MANIFEST_RESOURCE_MAX ||
        !rights || (rights & (uint8_t)~(CAP_READ | CAP_WRITE)))
        return -1;
    manifest_state_t *state = manifest_find(manifest_id);
    if (!state || !state->started || state->launching ||
        !state->private_endpoints[endpoint_slot])
        return -1;
    int declared = 0;
    for (uint32_t i = 0; i < state->manifest->resource_count; ++i) {
        const manifest_resource_t *resource = &state->manifest->resources[i];
        if (resource->type == DRIVER_RESOURCE_ENDPOINT_PRIVATE &&
            resource->arg0 == endpoint_slot &&
            (resource->rights & rights) == rights) {
            declared = 1;
            break;
        }
    }
    if (!declared) return -1;
    sched_lock();
    int handle = target->state == THREAD_DEAD ? -1 :
        cap_install(target, OBJ_ENDPOINT,
                    state->private_endpoints[endpoint_slot], rights);
    sched_unlock();
    return handle;
}

int driver_manager_authorize_netdev_control_endpoint_locked(
    uint64_t group_id, struct endpoint *endpoint) {
    if (!manager_initialized || !group_id || !endpoint) return -1;
    for (uint32_t i = 0; i < manifest_count; ++i) {
        manifest_state_t *state = &manifest_states[i];
        if ((!state->started && !state->launching) || state->stopping ||
            state->driver_group_id != group_id ||
            state->private_endpoints[
                DRIVER_MANIFEST_DRIVER_SERVICE_ENDPOINT_ID] != endpoint)
            continue;
        for (uint32_t r = 0; r < state->manifest->resource_count; ++r) {
            const manifest_resource_t *resource =
                &state->manifest->resources[r];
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

int driver_manager_gpu_output_provider_count(uint32_t *count_out) {
    if (!count_out) return -1;
    *count_out = 0;
    if (!manager_initialized) return -1;

    uint32_t count = 0;
    for (uint32_t i = 0; i < manifest_count; ++i) {
        const driver_manifest_t *manifest = manifest_states[i].manifest;
        if (!manifest) continue;
        for (uint32_t r = 0; r < manifest->resource_count; ++r) {
            const manifest_resource_t *resource = &manifest->resources[r];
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

int driver_manager_gpu_output_provider_at(uint32_t index,
                                          uint64_t *manifest_id_out,
                                          uint64_t *endpoint_slot_out) {
    if (!manifest_id_out || !endpoint_slot_out) return -1;
    *manifest_id_out = 0;
    *endpoint_slot_out = 0;
    uint32_t count = 0;
    int rc = driver_manager_gpu_output_provider_count(&count);
    if (rc != 0) return rc;
    if (index >= count) return -2;

    uint32_t current = 0;
    for (uint32_t i = 0; i < manifest_count; ++i) {
        const driver_manifest_t *manifest = manifest_states[i].manifest;
        if (!manifest) continue;
        for (uint32_t r = 0; r < manifest->resource_count; ++r) {
            const manifest_resource_t *resource = &manifest->resources[r];
            if (resource->type != DRIVER_RESOURCE_ENDPOINT_PRIVATE ||
                !(resource->arg1 & DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT) ||
                (resource->rights & (CAP_READ | CAP_WRITE)) !=
                    (CAP_READ | CAP_WRITE))
                continue;
            if (current++ != index) continue;
            *manifest_id_out = manifest->id;
            *endpoint_slot_out = resource->arg0;
            return 0;
        }
    }
    return -1;
}

int driver_manager_find_service_endpoint(uint64_t service_flag,
                                         uint64_t *manifest_id_out,
                                         uint64_t *endpoint_slot_out) {
    if ((service_flag != DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT &&
         service_flag != DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT) ||
        !manifest_id_out || !endpoint_slot_out)
        return -1;
    if (!manager_initialized) return -1;
    uint32_t count = 0;
    uint64_t manifest_id = 0, endpoint_slot = 0;
    for (uint32_t i = 0; i < manifest_count; ++i) {
        const driver_manifest_t *manifest = manifest_states[i].manifest;
        if (!manifest) continue;
        for (uint32_t r = 0; r < manifest->resource_count; ++r) {
            const manifest_resource_t *resource = &manifest->resources[r];
            if (resource->type != DRIVER_RESOURCE_ENDPOINT_PRIVATE ||
                !(resource->arg1 & service_flag) ||
                (resource->rights & (CAP_READ | CAP_WRITE)) !=
                    (CAP_READ | CAP_WRITE))
                continue;
            if (++count > 1U) return -1;
            manifest_id = manifest->id;
            endpoint_slot = resource->arg0;
        }
    }
    if (count != 1U) return -1;
    *manifest_id_out = manifest_id;
    *endpoint_slot_out = endpoint_slot;
    return 0;
}

int driver_manager_gpu_render_provider_count(uint32_t *count_out) {
    if (!count_out) return -1;
    *count_out = 0;
    if (!manager_initialized) return -1;

    uint32_t count = 0;
    for (uint32_t i = 0; i < manifest_count; ++i) {
        const driver_manifest_t *manifest = manifest_states[i].manifest;
        if (!manifest) continue;
        for (uint32_t r = 0; r < manifest->resource_count; ++r) {
            const manifest_resource_t *resource = &manifest->resources[r];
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

int driver_manager_gpu_render_provider_at(uint32_t index,
                                          uint64_t *manifest_id_out,
                                          uint64_t *endpoint_slot_out) {
    if (!manifest_id_out || !endpoint_slot_out) return -1;
    *manifest_id_out = 0;
    *endpoint_slot_out = 0;
    uint32_t count = 0;
    int rc = driver_manager_gpu_render_provider_count(&count);
    if (rc != 0) return rc;
    if (index >= count) return -2;

    uint32_t current = 0;
    for (uint32_t i = 0; i < manifest_count; ++i) {
        const driver_manifest_t *manifest = manifest_states[i].manifest;
        if (!manifest) continue;
        for (uint32_t r = 0; r < manifest->resource_count; ++r) {
            const manifest_resource_t *resource = &manifest->resources[r];
            if (resource->type != DRIVER_RESOURCE_ENDPOINT_PRIVATE ||
                !(resource->arg1 & DRIVER_ENDPOINT_PRIVATE_GPU_RENDER) ||
                (resource->rights & (CAP_READ | CAP_WRITE)) !=
                    (CAP_READ | CAP_WRITE))
                continue;
            if (current++ != index) continue;
            *manifest_id_out = manifest->id;
            *endpoint_slot_out = resource->arg0;
            return 0;
        }
    }
    return -1;
}

endpoint_t *driver_manager_gpu_render_endpoint_acquire(void) {
    if (!manager_initialized) return 0;
    endpoint_t *found = 0;
    uint32_t count = 0;
    for (uint32_t i = 0; i < manifest_count; ++i) {
        manifest_state_t *state = &manifest_states[i];
        const driver_manifest_t *manifest = state->manifest;
        if (!manifest) continue;
        for (uint32_t r = 0; r < manifest->resource_count; ++r) {
            const manifest_resource_t *resource = &manifest->resources[r];
            if (resource->type != DRIVER_RESOURCE_ENDPOINT_PRIVATE ||
                !(resource->arg1 & DRIVER_ENDPOINT_PRIVATE_GPU_RENDER) ||
                (resource->rights & (CAP_READ | CAP_WRITE)) !=
                    (CAP_READ | CAP_WRITE))
                continue;
            if (++count > DRIVER_MANAGER_GPU_RENDER_PROVIDER_MAX) {
                if (found) endpoint_release(found);
                return 0;
            }
            if (!state->started || state->launching || state->stopping ||
                resource->arg0 >= DRIVER_MANIFEST_RESOURCE_MAX ||
                !state->private_endpoints[resource->arg0])
                continue;
            if (found) {
                endpoint_release(found);
                return 0;
            }
            found = state->private_endpoints[resource->arg0];
        }
    }
    if (count != 1U || !found) return 0;
    endpoint_hold(found);
    return found;
}

int driver_manager_install_service_endpoint(
    struct thread *target, uint64_t manifest_id, uint64_t endpoint_slot,
    uint64_t service_flag, uint8_t rights) {
    if (!manager_initialized || !target || !target->user_rip ||
        !target->linux_process || endpoint_slot >= DRIVER_MANIFEST_RESOURCE_MAX ||
        (service_flag != DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT &&
         service_flag != DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT) ||
        !rights || (rights & (uint8_t)~(CAP_READ | CAP_WRITE)))
        return -1;
    manifest_state_t *state = manifest_find(manifest_id);
    if (!state) return -1;
    int handle = -1;
    sched_lock();
    if (state->started && !state->launching && !state->stopping &&
        state->private_endpoints[endpoint_slot] &&
        target->state != THREAD_DEAD) {
        for (uint32_t i = 0; i < state->manifest->resource_count; ++i) {
            const manifest_resource_t *resource =
                &state->manifest->resources[i];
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

int driver_manager_start_authorized(struct thread *caller, int manager_handle,
                                    uint64_t manifest_id) {
    return driver_manager_start_manifest_internal(caller, manager_handle,
                                                  manifest_id, 1);
}

int driver_manager_restart(struct thread *caller, int manager_handle,
                           uint64_t manifest_id) {
    manifest_state_t *state = manifest_find(manifest_id);
    if (!caller || !state || !manager_initialized) return -1;
    const driver_manifest_t *manifest = state->manifest;
    uint64_t now = apic_ticks();

    sched_lock();
    if (cap_resolve_rights(caller, manager_handle, OBJ_DRIVER_MANAGER,
                           CAP_WRITE) != &manager_object ||
        !state->started || state->launching || state->stopping ||
        manifest->restart_limit == 0 ||
        manifest->restart_irq == UINT32_MAX ||
        !irq_restart_ready_locked(manifest->restart_irq)) {
        sched_unlock();
        return -1;
    }
    if (state->restart_count == 0 ||
        (now >= state->restart_window_start &&
         now - state->restart_window_start >= manifest->restart_window_ticks)) {
        state->restart_window_start = now;
        state->restart_count = 0;
    }
    if (state->restart_count >= manifest->restart_limit) {
        sched_unlock();
        kprintf("driver-manager: manifest %lu restart limit reached; IRQ remains quarantined\n",
                manifest_id);
        return -2;
    }
    state->restart_count++;
    state->launching = 1;
    sched_unlock();

    int rc = launch_manifest(state);

    sched_lock();
    state->launching = 0;
    if (rc != 0) irq_restart_failed_locked(manifest->restart_irq);
    sched_unlock();
    if (rc == 0) {
        kprintf("driver-manager: restarted manifest %lu (%s, attempt %lu/%lu)\n",
                manifest_id, manifest->name, (uint64_t)state->restart_count,
                (uint64_t)manifest->restart_limit);
    } else {
        kprintf("driver-manager: manifest %lu restart failed; IRQ remains quarantined\n",
                manifest_id);
    }
    return rc;
}

int driver_manager_restart_irq(struct thread *caller, int manager_handle,
                               uint32_t irq_line) {
    if (irq_line >= MANIFEST_IRQ_MAX) return -1;
    manifest_state_t *match = 0;
    for (uint32_t i = 0; i < manifest_count; ++i) {
        const driver_manifest_t *manifest = manifest_states[i].manifest;
        if (!manifest->restart_limit || manifest->restart_irq != irq_line)
            continue;
        if (match) return -1; /* Ambiguous policy must fail closed. */
        match = &manifest_states[i];
    }
    if (!match) return -1;
    return driver_manager_restart(caller, manager_handle,
                                  match->manifest->id);
}

int driver_manager_request_stop(struct thread *caller, int manager_handle,
                                uint64_t manifest_id) {
    manifest_state_t *state = manifest_find(manifest_id);
    if (!caller || !state || !manager_initialized) return -1;
    endpoint_t *service_endpoint = state->private_endpoints[
        DRIVER_MANIFEST_DRIVER_SERVICE_ENDPOINT_ID];
    int stop_supported = 0;
    int netdev_control_supported = 0;
    for (uint32_t i = 0; i < state->manifest->resource_count; ++i) {
        const manifest_resource_t *resource =
            &state->manifest->resources[i];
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
    if (!stop_supported || !service_endpoint || !state->driver_group_id)
        return -1;

    ipc_msg_t control = {0};
    control.label = OS_DRIVER_CONTROL_LABEL;
    control.data[1] = manifest_id;
    control.cap_handle = -1;

    sched_lock();
    if (cap_resolve_rights(caller, manager_handle, OBJ_DRIVER_MANAGER,
                           CAP_WRITE) != &manager_object ||
        !state->started || state->launching || state->stopping) {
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
    if (endpoint_shutdown_locked(service_endpoint, &control) != 0) {
        if (netdev_down > 0)
            netdev_endpoint_admin_rollback_down_group_locked(
                state->driver_group_id, netdev_identity);
        sched_unlock();
        return -1;
    }
    state->stopping = 1;
    app_manager_retry_group_exit_notifications_locked();
    int quiesced = sched_user_thread_quiesced_locked(
        state->driver_group_id);
    sched_unlock();
    kprintf("driver-manager: orderly stop requested for %s (id %lu)%s\n",
            state->manifest->name, manifest_id,
            quiesced ? "; driver already quiesced" : "");
    return 0;
}

int driver_manager_notify_user_group_exit_locked(uint64_t group_id) {
    if (!group_id) return -1;
    if (!manager_initialized) return 0;

    int failed = 0;
    for (uint32_t i = 0; i < manifest_count; ++i) {
        manifest_state_t *state = &manifest_states[i];
        if (!state->started || state->stopping || !state->driver_group_id)
            continue;
        if (sched_user_thread_quiesced_locked(state->driver_group_id))
            continue; /* A dead runner has already lost all guest sessions. */
        const driver_manifest_t *manifest = state->manifest;
        int subscribed = 0;
        for (uint32_t r = 0; r < manifest->resource_count; ++r) {
            const manifest_resource_t *resource = &manifest->resources[r];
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
