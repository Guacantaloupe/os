#include "pci.h"

#include "acpi.h"
#include "apic.h"
#include "../../io.h"
#include "../../iommu/dma.h"
#include "../../mm/pmm.h"
#include "../../mm/vmm.h"
#include "../../obj/mmio.h"
#include "../../kprintf.h"
#include "../../string.h"
#include "../../sync.h"

#define PCI_ADDR_PORT 0xCF8
#define PCI_DATA_PORT 0xCFC
#define PCI_ECAM_BUS_SIZE (1ULL << 20)
#define PCI_ECAM_MAX_REGIONS 16U
#define PCI_PHYS_LIMIT (1ULL << 52)
#define PCI_EXT_CAP_ATS 0x000FU
#define PCI_EXT_CAP_PRI 0x0013U
#define PCI_EXT_CAP_PASID 0x001BU
#define PCI_ATS_CTRL_ENABLE (1U << 15)
#define PCI_PRI_CTRL_ENABLE (1U << 0)
#define PCI_PRI_STATUS_STOPPED_DWORD (1U << 24)
#define PCI_PASID_CTRL_ENABLE_MASK 0x0007U
#define PCI_PRI_STOP_POLL_LIMIT 100000U

typedef struct {
    uint64_t base;
    uint16_t segment;
    uint8_t start_bus;
    uint8_t end_bus;
} pci_ecam_region_t;

typedef struct {
    uint8_t bus;
    uint8_t dev;
    uint8_t fn;
} pci_bridge_ref_t;

static pci_ecam_region_t ecam_regions[PCI_ECAM_MAX_REGIONS];
static uint32_t ecam_region_count;
static uint64_t ecam_bus_virtual[256];
static int ecam_initialized;
static pci_bridge_ref_t bus_parent_bridge[256];
static uint8_t bus_parent_valid[256];
static uint8_t pci_bus_subordinate[256];
static uint8_t pci_reachable_buses[256];
static int pci_topology_valid;

static spinlock_t pci_config_lock = SPINLOCK_INIT;

typedef struct {
    uint8_t valid;
    uint8_t bus, dev, fn, cap_offset;
    uint32_t identity;
    uint32_t entries;
    uint64_t phys;
    uint64_t pba_phys;
    uint64_t pba_bytes;
    volatile uint32_t *table;
} pci_msix_state_t;

static pci_msix_state_t pci_msix_states[PCI_MSI_VECTOR_COUNT];
static spinlock_t pci_msix_state_lock = SPINLOCK_INIT;

static uint32_t pci_read32_locked(uint8_t bus, uint8_t dev, uint8_t fn,
                                  uint8_t off);
static uint16_t pci_read16_locked(uint8_t bus, uint8_t dev, uint8_t fn,
                                  uint8_t off);
static void pci_write32_locked(uint8_t bus, uint8_t dev, uint8_t fn,
                               uint8_t off, uint32_t value);
static void pci_write16_locked(uint8_t bus, uint8_t dev, uint8_t fn,
                               uint8_t off, uint16_t value);

/* pci_config_lock must be held. */
static int pci_msix_cap_info_locked(uint8_t bus, uint8_t dev, uint8_t fn,
                                    uint8_t *cap_out, uint8_t *bir_out,
                                    uint32_t *offset_out,
                                    uint32_t *entries_out,
                                    uint8_t *pba_bir_out,
                                    uint32_t *pba_offset_out) {
    if (!(pci_read16_locked(bus, dev, fn, 0x06) & (1U << 4))) return 0;
    uint8_t pointer = (uint8_t)pci_read16_locked(bus, dev, fn, 0x34);
    uint64_t visited = 0;
    for (uint32_t count = 0; pointer && count < 48; ++count) {
        if (pointer < 0x40 || pointer > 0xFC || (pointer & 3)) return -1;
        uint32_t slot = (pointer - 0x40) / 4;
        uint64_t bit = 1ULL << slot;
        if (visited & bit) return -1;
        visited |= bit;
        uint16_t capability = pci_read16_locked(bus, dev, fn, pointer);
        if ((uint8_t)capability == 0x11) {
            /* MSI-X is 12 bytes long; keep the PBA dword wholly inside the
             * 256-byte PCI configuration space. */
            if (pointer > 0xF4U) return -1;
            uint16_t control = pci_read16_locked(bus, dev, fn, pointer + 2);
            uint32_t table = pci_read32_locked(bus, dev, fn, pointer + 4);
            uint32_t pba = pci_read32_locked(bus, dev, fn, pointer + 8);
            *cap_out = pointer;
            *bir_out = (uint8_t)(table & 7U);
            *offset_out = table & ~7U;
            *entries_out = (uint32_t)(control & 0x7FFU) + 1U;
            *pba_bir_out = (uint8_t)(pba & 7U);
            *pba_offset_out = pba & ~7U;
            return 1;
        }
        pointer = (uint8_t)(capability >> 8);
    }
    return pointer ? -1 : 0;
}

static uint64_t pci_read_u64(const uint8_t *p) {
    uint64_t value = 0;
    for (uint32_t i = 0; i < 8; ++i) value |= (uint64_t)p[i] << (i * 8);
    return value;
}

static uint16_t pci_read_u16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static int pci_quiesce_ecam_function(volatile uint8_t *config) {
    volatile uint16_t *command = (volatile uint16_t *)(config + 0x04);
    uint16_t initial = *command;
    *command = (uint16_t)((initial & ~(1U << 2)) | (1U << 10));
    uint16_t actual = *command;
    if (actual & (1U << 2)) return -1;
    if (!(actual & (1U << 10)) && config[0x3D] != 0) return -1;

    volatile uint16_t *status = (volatile uint16_t *)(config + 0x06);
    if (!(*status & (1U << 4))) return 0;
    uint8_t header = config[0x0E] & 0x7F;
    uint8_t pointer_offset;
    if (header == 0 || header == 1) pointer_offset = 0x34;
    else if (header == 2) pointer_offset = 0x14;
    else return -1;

    uint8_t pointer = config[pointer_offset];
    if (!pointer) return -1;
    uint64_t visited = 0;
    for (uint32_t count = 0; pointer && count < 48; ++count) {
        if (pointer < 0x40 || pointer > 0xFC || (pointer & 3)) return -1;
        uint32_t slot = (pointer - 0x40) / 4;
        uint64_t bit = 1ULL << slot;
        if (visited & bit) return -1;
        visited |= bit;

        uint8_t id = config[pointer];
        uint8_t next = config[pointer + 1];
        volatile uint16_t *control =
            (volatile uint16_t *)(config + pointer + 2);
        uint16_t value = *control;
        if (id == 0x05) { /* MSI */
            if (value & 1U) {
                *control = (uint16_t)(value & ~1U);
                if (*control & 1U) return -1;
            }
        } else if (id == 0x11) { /* MSI-X */
            uint16_t disabled = (uint16_t)((value | (1U << 14)) &
                                            ~(1U << 15));
            if (disabled != value) {
                *control = disabled;
                actual = *control;
                if ((actual & (1U << 15)) || !(actual & (1U << 14)))
                    return -1;
            }
        }
        pointer = next;
    }
    return pointer ? -1 : 0;
}

static int pci_quiesce_ecam_ext_control(volatile uint8_t *config,
                                       uint16_t cap_offset,
                                       uint16_t mask) {
    if (cap_offset > 0xFF8) return -1;
    volatile uint32_t *reg = (volatile uint32_t *)(config + cap_offset + 4);
    uint32_t value = *reg;
    uint16_t control = (uint16_t)(value >> 16);
    if (!(control & mask)) return 0;
    uint16_t updated_control = (uint16_t)(control & (uint16_t)~mask);
    *reg = (value & 0xFFFFU) | ((uint32_t)updated_control << 16);
    value = *reg;
    return (((uint16_t)(value >> 16) & mask) == 0) ? 0 : -1;
}

static int pci_quiesce_ecam_pri(volatile uint8_t *config,
                                uint16_t cap_offset) {
    if (cap_offset > 0xFF8) return -1;
    volatile uint32_t *reg = (volatile uint32_t *)(config + cap_offset + 4);
    uint32_t value = *reg;
    uint16_t control = (uint16_t)value;
    if (control & PCI_PRI_CTRL_ENABLE) {
        *reg = (uint32_t)(control & (uint16_t)~PCI_PRI_CTRL_ENABLE);
        value = *reg;
        if ((uint16_t)value & PCI_PRI_CTRL_ENABLE) return -1;
    }
    for (uint32_t i = 0; i < PCI_PRI_STOP_POLL_LIMIT; ++i) {
        if (*reg & PCI_PRI_STATUS_STOPPED_DWORD) return 0;
        cpu_pause();
    }
    return -1;
}

static int pci_quiesce_ecam_dma_extensions(volatile uint8_t *config) {
    uint8_t visited[128] = {0};
    uint16_t offset = 0x100;
    for (uint32_t count = 0; count < 960; ++count) {
        uint32_t header = *(volatile uint32_t *)(config + offset);
        /* QEMU and some real PCIe functions return zero rather than all ones
         * when the first extended-capability slot is unimplemented. Either
         * value means there is no chain only at the initial offset; a zero or
         * all-ones link after a nonzero header remains malformed. */
        if (count == 0 && (header == 0 || header == UINT32_MAX)) return 0;
        if (header == 0 || header == UINT32_MAX) return -1;
        uint32_t index = offset >> 2;
        uint8_t bit = (uint8_t)(1U << (index & 7));
        if (visited[index >> 3] & bit) return -1;
        visited[index >> 3] |= bit;

        uint16_t id = (uint16_t)header;
        if (id == PCI_EXT_CAP_ATS &&
            pci_quiesce_ecam_ext_control(config, offset,
                                         PCI_ATS_CTRL_ENABLE) != 0) return -1;
        if (id == PCI_EXT_CAP_PRI &&
            pci_quiesce_ecam_pri(config, offset) != 0) return -1;
        if (id == PCI_EXT_CAP_PASID &&
            pci_quiesce_ecam_ext_control(config, offset,
                                         PCI_PASID_CTRL_ENABLE_MASK) != 0)
            return -1;

        uint16_t next = (uint16_t)((header >> 20) & 0xFFFU);
        if (!next) return 0;
        if (next < 0x100 || next > 0xFFC || (next & 3)) return -1;
        offset = next;
    }
    return -1;
}

int pci_ecam_init(uint64_t hhdm) {
    if (ecam_initialized) return -1;
    const uint8_t *mcfg = acpi_find_table("MCFG", hhdm);
    if (!mcfg) return -1;
    uint32_t length = (uint32_t)mcfg[4] | ((uint32_t)mcfg[5] << 8) |
                      ((uint32_t)mcfg[6] << 16) |
                      ((uint32_t)mcfg[7] << 24);
    if (length < 44 || ((length - 44) % 16) != 0) return -1;
    uint32_t entries = (length - 44) / 16;
    if (!entries) return -1;

    ecam_region_count = 0;
    for (uint32_t i = 0; i < entries; ++i) {
        const uint8_t *entry = mcfg + 44 + (uint64_t)i * 16;
        uint64_t base = pci_read_u64(entry);
        uint16_t segment = pci_read_u16(entry + 8);
        uint8_t start_bus = entry[10];
        uint8_t end_bus = entry[11];
        uint32_t reserved = (uint32_t)entry[12] |
                            ((uint32_t)entry[13] << 8) |
                            ((uint32_t)entry[14] << 16) |
                            ((uint32_t)entry[15] << 24);
        if (!base || (base & (PCI_ECAM_BUS_SIZE - 1)) ||
            start_bus > end_bus || reserved) return -1;
        if (ecam_region_count >= PCI_ECAM_MAX_REGIONS) return -1;

        uint64_t bus_count = (uint64_t)end_bus - start_bus + 1;
        uint64_t span = bus_count * PCI_ECAM_BUS_SIZE;
        if (base >= PCI_PHYS_LIMIT || span > PCI_PHYS_LIMIT - base ||
            !pmm_phys_range_is_reserved(base, bus_count * 256)) return -1;
        for (uint32_t j = 0; j < ecam_region_count; ++j) {
            pci_ecam_region_t *prior = &ecam_regions[j];
            uint64_t prior_span =
                ((uint64_t)prior->end_bus - prior->start_bus + 1) *
                PCI_ECAM_BUS_SIZE;
            if ((segment == prior->segment && start_bus <= prior->end_bus &&
                 prior->start_bus <= end_bus) ||
                (base < prior->base + prior_span &&
                 prior->base < base + span)) return -1;
        }
        ecam_regions[ecam_region_count++] = (pci_ecam_region_t){
            .base = base, .segment = segment,
            .start_bus = start_bus, .end_bus = end_bus,
        };
    }
    if (!ecam_region_count) return -1;
    for (uint32_t i = 0; i < ecam_region_count; ++i) {
        pci_ecam_region_t *region = &ecam_regions[i];
        uint64_t pages = ((uint64_t)region->end_bus - region->start_bus + 1) * 256;
        if (mmio_protect_phys_range(region->base, pages) != 0) {
            ecam_region_count = 0;
            return -1;
        }
    }
    /* MCFG may describe segments or buses this kernel cannot expose to
     * drivers. Quiesce every declared function before enabling any driver;
     * nonzero segments remain read-only until they have an isolation path. */
    int all_functions_quiesced = 1;
    for (uint32_t i = 0; i < ecam_region_count; ++i) {
        pci_ecam_region_t *region = &ecam_regions[i];
        for (uint32_t bus = region->start_bus; bus <= region->end_bus; ++bus) {
            uint64_t phys = region->base +
                            ((uint64_t)bus - region->start_bus) * PCI_ECAM_BUS_SIZE;
            uint64_t virt = vmm_map_mmio(phys, PCI_ECAM_BUS_SIZE);
            if (!virt) {
                all_functions_quiesced = 0;
                continue;
            }
            for (uint32_t dev = 0; dev < 32; ++dev) {
                for (uint32_t fn = 0; fn < 8; ++fn) {
                    volatile uint8_t *config = (volatile uint8_t *)(virt +
                        ((uint64_t)dev << 15) + ((uint64_t)fn << 12));
                    uint16_t vendor = *(volatile uint16_t *)config;
                    if (vendor == 0xFFFFU || vendor == 0) continue;
                    if (pci_quiesce_ecam_function(config) != 0) {
                        kprintf("pci: failed to quiesce MCFG function %lu:%lu.%lu vendor/device %04x:%04x\n",
                                (uint64_t)bus, (uint64_t)dev, (uint64_t)fn,
                                (uint64_t)vendor,
                                (uint64_t)*(volatile uint16_t *)(config + 2));
                        all_functions_quiesced = 0;
                    }
                    /* ATS/PRI/PASID must also be disabled on devices outside
                     * the driver-visible topology and unsupported segments. */
                    if (pci_quiesce_ecam_dma_extensions(config) != 0) {
                        kprintf("pci: failed to quiesce DMA extensions on MCFG function %lu:%lu.%lu vendor/device %04x:%04x\n",
                                (uint64_t)bus, (uint64_t)dev, (uint64_t)fn,
                                (uint64_t)vendor,
                                (uint64_t)*(volatile uint16_t *)(config + 2));
                        all_functions_quiesced = 0;
                    }
                }
            }
        }
    }
    if (!all_functions_quiesced) {
        ecam_region_count = 0;
        return -1;
    }
    ecam_initialized = 1;
    uint32_t nonzero_segment_regions = 0;
    for (uint32_t i = 0; i < ecam_region_count; ++i)
        if (ecam_regions[i].segment != 0) ++nonzero_segment_regions;
    kprintf("pci: MCFG validated %lu regions; %lu nonzero-segment regions are read-only\n",
            (uint64_t)ecam_region_count,
            (uint64_t)nonzero_segment_regions);
    return 0;
}

static uint64_t pci_ecam_bus(uint8_t bus) {
    if (ecam_bus_virtual[bus]) return ecam_bus_virtual[bus];
    for (uint32_t i = 0; i < ecam_region_count; ++i) {
        pci_ecam_region_t *region = &ecam_regions[i];
        if (region->segment != 0 || bus < region->start_bus ||
            bus > region->end_bus) continue;
        uint64_t phys = region->base +
                        ((uint64_t)bus - region->start_bus) *
                            PCI_ECAM_BUS_SIZE;
        ecam_bus_virtual[bus] = vmm_map_mmio(phys, PCI_ECAM_BUS_SIZE);
        return ecam_bus_virtual[bus];
    }
    return 0;
}

static uint64_t pci_ecam_segment_bus(uint16_t segment, uint8_t bus) {
    if (!ecam_initialized) return 0;
    if (segment == 0) return pci_ecam_bus(bus);
    for (uint32_t i = 0; i < ecam_region_count; ++i) {
        pci_ecam_region_t *region = &ecam_regions[i];
        if (region->segment != segment || bus < region->start_bus ||
            bus > region->end_bus) continue;
        uint64_t phys = region->base +
            ((uint64_t)bus - region->start_bus) * PCI_ECAM_BUS_SIZE;
        return vmm_map_mmio(phys, PCI_ECAM_BUS_SIZE);
    }
    return 0;
}

static int pci_segment_config_access(uint16_t segment, uint8_t bus,
                                     uint8_t dev, uint8_t fn, uint16_t off,
                                     uint32_t width, uint32_t *value,
                                     int write) {
    if (!value || dev >= 32 || fn >= 8 ||
        (width != 8 && width != 16 && width != 32)) return -1;
    uint32_t bytes = width / 8U;
    if ((off & (bytes - 1U)) || off > 4096U - bytes) return -1;
    if (segment == 0)
        return write ? pci_config_write(bus, dev, fn, off, width, *value)
                     : pci_config_read(bus, dev, fn, off, width, value);
    /* Nonzero segments are ACPI-readable after boot quiescence. Keep firmware
     * AML from re-enabling bus mastering or device interrupts there until the
     * segment has an isolated driver/IOMMU domain. */
    if (write) return -1;

    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    uint64_t mapping = pci_ecam_segment_bus(segment, bus);
    int rc = mapping ? 0 : -1;
    if (mapping) {
        uint64_t index = ((uint64_t)dev << 15) |
                         ((uint64_t)fn << 12) | off;
        if (write) {
            if (width == 8) *(volatile uint8_t *)(mapping + index) = (uint8_t)*value;
            else if (width == 16) *(volatile uint16_t *)(mapping + index) = (uint16_t)*value;
            else *(volatile uint32_t *)(mapping + index) = *value;
        } else {
            if (width == 8) *value = *(volatile uint8_t *)(mapping + index);
            else if (width == 16) *value = *(volatile uint16_t *)(mapping + index);
            else *value = *(volatile uint32_t *)(mapping + index);
        }
    }
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return rc;
}

int pci_segment_config_read(uint16_t segment, uint8_t bus, uint8_t dev,
                            uint8_t fn, uint16_t off, uint32_t width,
                            uint32_t *value) {
    return pci_segment_config_access(segment, bus, dev, fn, off, width,
                                     value, 0);
}

int pci_segment_config_write(uint16_t segment, uint8_t bus, uint8_t dev,
                             uint8_t fn, uint16_t off, uint32_t width,
                             uint32_t value) {
    return pci_segment_config_access(segment, bus, dev, fn, off, width,
                                     &value, 1);
}

static int pci_ext_access_locked(uint8_t bus, uint8_t dev, uint8_t fn,
                                 uint16_t off, uint32_t *value, int write) {
    if (!value || dev >= 32 || fn >= 8 || off < 0x100 || off > 0xFFC ||
        (off & 3) || !ecam_initialized) return -1;
    uint64_t mapping = pci_ecam_bus(bus);
    if (!mapping) return -1;
    uint64_t offset = ((uint64_t)dev << 15) | ((uint64_t)fn << 12) | off;
    volatile uint32_t *reg = (volatile uint32_t *)(mapping + offset);
    if (write) *reg = *value;
    else *value = *reg;
    return 0;
}

int pci_read_ext32(uint8_t bus, uint8_t dev, uint8_t fn, uint16_t off,
                   uint32_t *value) {
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    int rc = pci_ext_access_locked(bus, dev, fn, off, value, 0);
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return rc;
}

int pci_write_ext32(uint8_t bus, uint8_t dev, uint8_t fn, uint16_t off,
                    uint32_t value) {
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    int rc = pci_ext_access_locked(bus, dev, fn, off, &value, 1);
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return rc;
}

static int pci_clear_ext_control(uint8_t bus, uint8_t dev, uint8_t fn,
                                 uint16_t cap_offset, uint16_t mask) {
    if (cap_offset > 0xFF8) return -1;
    uint32_t value;
    if (pci_read_ext32(bus, dev, fn, cap_offset + 4, &value) != 0)
        return -1;
    uint16_t control = (uint16_t)(value >> 16);
    if (!(control & mask)) return 0;
    uint16_t updated_control = (uint16_t)(control & (uint16_t)~mask);
    uint32_t updated = (value & 0xFFFFU) | ((uint32_t)updated_control << 16);
    if (pci_write_ext32(bus, dev, fn, cap_offset + 4, updated) != 0 ||
        pci_read_ext32(bus, dev, fn, cap_offset + 4, &value) != 0)
        return -1;
    return (((uint16_t)(value >> 16) & mask) == 0) ? 0 : -1;
}

static int pci_disable_pri(uint8_t bus, uint8_t dev, uint8_t fn,
                           uint16_t cap_offset) {
    if (cap_offset > 0xFF8) return -1;
    uint32_t value;
    if (pci_read_ext32(bus, dev, fn, cap_offset + 4, &value) != 0)
        return -1;

    /* PRI Control is the low halfword; the high halfword is Status. Do not
     * echo status bits back because some of them are write-one-to-clear. */
    uint16_t control = (uint16_t)value;
    if (control & PCI_PRI_CTRL_ENABLE) {
        uint32_t updated = (uint32_t)(control & (uint16_t)~PCI_PRI_CTRL_ENABLE);
        if (pci_write_ext32(bus, dev, fn, cap_offset + 4, updated) != 0 ||
            pci_read_ext32(bus, dev, fn, cap_offset + 4, &value) != 0 ||
            ((uint16_t)value & PCI_PRI_CTRL_ENABLE) != 0) return -1;
    }

    /* Disabling PRI is asynchronous while page requests are outstanding.
     * Do not let a device regain Bus Master until the interface is stopped. */
    for (uint32_t i = 0; i < PCI_PRI_STOP_POLL_LIMIT; ++i) {
        if (pci_read_ext32(bus, dev, fn, cap_offset + 4, &value) != 0)
            return -1;
        if (value & PCI_PRI_STATUS_STOPPED_DWORD) return 0;
        cpu_pause();
    }
    return -1;
}

static int pci_disable_dma_extensions(uint8_t bus, uint8_t dev, uint8_t fn) {
    if (!ecam_initialized) return -1;
    uint8_t visited[128] = {0};
    uint16_t offset = 0x100;
    for (uint32_t count = 0; count < 960; ++count) {
        uint32_t header;
        if (pci_read_ext32(bus, dev, fn, offset, &header) != 0) return -1;
        /* An unimplemented first extended-capability header may read as zero
         * or all ones. Once a chain starts, either value is malformed. */
        if (count == 0 && (header == 0 || header == UINT32_MAX)) return 0;
        if (header == 0 || header == UINT32_MAX) return -1;
        uint32_t index = offset >> 2;
        uint8_t bit = (uint8_t)(1U << (index & 7));
        if (visited[index >> 3] & bit) return -1;
        visited[index >> 3] |= bit;

        uint16_t id = (uint16_t)header;
        if (id == PCI_EXT_CAP_ATS &&
            pci_clear_ext_control(bus, dev, fn, offset,
                                  PCI_ATS_CTRL_ENABLE) != 0) return -1;
        if (id == PCI_EXT_CAP_PRI &&
            pci_disable_pri(bus, dev, fn, offset) != 0) return -1;
        if (id == PCI_EXT_CAP_PASID &&
            pci_clear_ext_control(bus, dev, fn, offset,
                                  PCI_PASID_CTRL_ENABLE_MASK) != 0) return -1;

        uint16_t next = (uint16_t)((header >> 20) & 0xFFFU);
        if (!next) return 0;
        if (next < 0x100 || next > 0xFFC || (next & 3)) return -1;
        offset = next;
    }
    return -1;
}

static uint32_t pci_read32_locked(uint8_t bus, uint8_t dev, uint8_t fn,
                                  uint8_t off) {
    uint32_t addr = 0x80000000U | ((uint32_t)bus << 16) |
                    ((uint32_t)dev << 11) | ((uint32_t)fn << 8) |
                    (off & 0xFC);
    outl(PCI_ADDR_PORT, addr);
    return inl(PCI_DATA_PORT);
}

static uint16_t pci_read16_locked(uint8_t bus, uint8_t dev, uint8_t fn,
                                  uint8_t off) {
    uint32_t value = pci_read32_locked(bus, dev, fn, off & 0xFC);
    return (uint16_t)(value >> ((off & 2) * 8));
}

static void pci_write32_locked(uint8_t bus, uint8_t dev, uint8_t fn,
                               uint8_t off, uint32_t value) {
    uint32_t addr = 0x80000000U | ((uint32_t)bus << 16) |
                    ((uint32_t)dev << 11) | ((uint32_t)fn << 8) |
                    (off & 0xFC);
    outl(PCI_ADDR_PORT, addr);
    outl(PCI_DATA_PORT, value);
}

static void pci_write16_locked(uint8_t bus, uint8_t dev, uint8_t fn,
                               uint8_t off, uint16_t value) {
    uint32_t addr = 0x80000000U | ((uint32_t)bus << 16) |
                    ((uint32_t)dev << 11) | ((uint32_t)fn << 8) |
                    (off & 0xFC);
    outl(PCI_ADDR_PORT, addr);
    outw((uint16_t)(PCI_DATA_PORT + (off & 2)), value);
}

static void pci_write8_locked(uint8_t bus, uint8_t dev, uint8_t fn,
                              uint8_t off, uint8_t value) {
    uint32_t addr = 0x80000000U | ((uint32_t)bus << 16) |
                    ((uint32_t)dev << 11) | ((uint32_t)fn << 8) |
                    (off & 0xFCU);
    outl(PCI_ADDR_PORT, addr);
    outb((uint16_t)(PCI_DATA_PORT + (off & 3U)), value);
}

uint32_t pci_read32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) {
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    uint32_t value = pci_read32_locked(bus, dev, fn, off);
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return value;
}

uint16_t pci_read16(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) {
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    uint16_t value = pci_read16_locked(bus, dev, fn, off);
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return value;
}

int pci_config_read(uint8_t bus, uint8_t dev, uint8_t fn, uint16_t off,
                    uint32_t width, uint32_t *value) {
    if (!value || dev >= 32 || fn >= 8 ||
        (width != 8 && width != 16 && width != 32)) return -1;
    uint32_t bytes = width / 8;
    if ((off & (bytes - 1)) || off > 4096 - bytes) return -1;
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    int rc = 0;
    if (off < 0x100) {
        if (off > 0x100 - bytes) rc = -1;
        else {
            uint32_t addr = 0x80000000U | ((uint32_t)bus << 16) |
                            ((uint32_t)dev << 11) | ((uint32_t)fn << 8) |
                            (off & 0xFC);
            outl(PCI_ADDR_PORT, addr);
            if (width == 8) *value = inb((uint16_t)(PCI_DATA_PORT + (off & 3)));
            else if (width == 16)
                *value = inw((uint16_t)(PCI_DATA_PORT + (off & 2)));
            else *value = inl(PCI_DATA_PORT);
        }
    } else if (!ecam_initialized) {
        rc = -1;
    } else {
        uint64_t mapping = pci_ecam_bus(bus);
        if (!mapping) rc = -1;
        else {
            uint64_t index = ((uint64_t)dev << 15) |
                             ((uint64_t)fn << 12) | off;
            if (width == 8) *value = *(volatile uint8_t *)(mapping + index);
            else if (width == 16)
                *value = *(volatile uint16_t *)(mapping + index);
            else *value = *(volatile uint32_t *)(mapping + index);
        }
    }
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return rc;
}

int pci_config_write(uint8_t bus, uint8_t dev, uint8_t fn, uint16_t off,
                     uint32_t width, uint32_t value) {
    if (dev >= 32 || fn >= 8 ||
        (width != 8 && width != 16 && width != 32)) return -1;
    uint32_t bytes = width / 8;
    if ((off & (bytes - 1)) || off > 4096 - bytes) return -1;
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    int rc = 0;
    if (off < 0x100) {
        if (off > 0x100 - bytes) rc = -1;
        else {
            uint32_t addr = 0x80000000U | ((uint32_t)bus << 16) |
                            ((uint32_t)dev << 11) | ((uint32_t)fn << 8) |
                            (off & 0xFC);
            outl(PCI_ADDR_PORT, addr);
            if (width == 8) outb((uint16_t)(PCI_DATA_PORT + (off & 3)),
                                 (uint8_t)value);
            else if (width == 16)
                outw((uint16_t)(PCI_DATA_PORT + (off & 2)), (uint16_t)value);
            else outl(PCI_DATA_PORT, value);
        }
    } else if (!ecam_initialized) {
        rc = -1;
    } else {
        uint64_t mapping = pci_ecam_bus(bus);
        if (!mapping) rc = -1;
        else {
            uint64_t index = ((uint64_t)dev << 15) |
                             ((uint64_t)fn << 12) | off;
            if (width == 8) *(volatile uint8_t *)(mapping + index) = (uint8_t)value;
            else if (width == 16)
                *(volatile uint16_t *)(mapping + index) = (uint16_t)value;
            else *(volatile uint32_t *)(mapping + index) = value;
        }
    }
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return rc;
}

void pci_write32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off,
                 uint32_t value) {
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    pci_write32_locked(bus, dev, fn, off, value);
    spin_unlock_irqrestore(&pci_config_lock, flags);
}

void pci_write16(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off,
                 uint16_t value) {
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    pci_write16_locked(bus, dev, fn, off, value);
    spin_unlock_irqrestore(&pci_config_lock, flags);
}

int pci_early_quiesce_legacy(uint32_t *functions_seen,
                             uint32_t *functions_failed) {
    if (!functions_seen || !functions_failed) return -1;
    *functions_seen = 0;
    *functions_failed = 0;

    /* This runs before PMM, ACPI, and ECAM setup. Probe every conventional
     * segment-0 bus without allocating memory, clearing Bus Master on each
     * responding function. The later MCFG pass covers all declared segments,
     * performs full interrupt/capability quiescence, and decides if boot may
     * continue. */
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    for (uint32_t bus = 0; bus < 256; ++bus) {
        for (uint32_t dev = 0; dev < 32; ++dev) {
            uint32_t id = pci_read32_locked((uint8_t)bus, (uint8_t)dev, 0,
                                            0x00);
            uint16_t vendor = (uint16_t)id;
            if (vendor == 0 || vendor == UINT16_MAX) continue;

            uint32_t header_reg = pci_read32_locked((uint8_t)bus,
                                                    (uint8_t)dev, 0, 0x0C);
            uint32_t function_limit =
                ((header_reg >> 16) & 0x80U) ? 8U : 1U;
            for (uint32_t fn = 0; fn < function_limit; ++fn) {
                if (fn != 0) {
                    id = pci_read32_locked((uint8_t)bus, (uint8_t)dev,
                                           (uint8_t)fn, 0x00);
                    vendor = (uint16_t)id;
                    if (vendor == 0 || vendor == UINT16_MAX) continue;
                }

                (*functions_seen)++;
                uint16_t command = pci_read16_locked((uint8_t)bus,
                                                     (uint8_t)dev,
                                                     (uint8_t)fn, 0x04);
                uint16_t quiet =
                    (uint16_t)((command & ~(1U << 2)) | (1U << 10));
                if (quiet != command)
                    pci_write16_locked((uint8_t)bus, (uint8_t)dev,
                                       (uint8_t)fn, 0x04, quiet);
                uint16_t actual = pci_read16_locked((uint8_t)bus,
                                                    (uint8_t)dev,
                                                    (uint8_t)fn, 0x04);
                if (actual & (1U << 2)) (*functions_failed)++;
            }
        }
    }
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return *functions_failed ? -1 : 0;
}

#define PCI_EXT_CAP_ACS 0x000DU
#define PCI_ACS_SOURCE_VALIDATION (1U << 0)
#define PCI_ACS_P2P_REQUEST_REDIRECT (1U << 2)
#define PCI_ACS_P2P_COMPLETION_REDIRECT (1U << 3)
#define PCI_ACS_UPSTREAM_FORWARDING (1U << 4)
#define PCI_ACS_REQUIRED (PCI_ACS_SOURCE_VALIDATION | \
                          PCI_ACS_P2P_REQUEST_REDIRECT | \
                          PCI_ACS_P2P_COMPLETION_REDIRECT | \
                          PCI_ACS_UPSTREAM_FORWARDING)

static int pci_enable_bridge_acs(uint8_t bus, uint8_t dev, uint8_t fn) {
    uint8_t visited[128] = {0};
    uint16_t offset = 0x100;
    for (uint32_t count = 0; count < 960; ++count) {
        if (offset < 0x100 || offset > 0xFFC || (offset & 3)) return 0;
        uint32_t index = offset >> 2;
        uint8_t bit = (uint8_t)(1U << (index & 7));
        if (visited[index >> 3] & bit) return 0;
        visited[index >> 3] |= bit;

        uint32_t header;
        if (pci_read_ext32(bus, dev, fn, offset, &header) != 0 ||
            header == 0 || header == UINT32_MAX) return 0;
        if ((header & 0xFFFFU) == PCI_EXT_CAP_ACS) {
            uint32_t acs;
            if (pci_read_ext32(bus, dev, fn, offset + 4, &acs) != 0 ||
                ((acs & 0xFFFFU) & PCI_ACS_REQUIRED) != PCI_ACS_REQUIRED)
                return 0;
            uint16_t control = (uint16_t)(acs >> 16);
            uint16_t enabled = control | PCI_ACS_REQUIRED;
            if (enabled != control) {
                uint32_t updated = (acs & 0xFFFFU) | ((uint32_t)enabled << 16);
                if (pci_write_ext32(bus, dev, fn, offset + 4, updated) != 0 ||
                    pci_read_ext32(bus, dev, fn, offset + 4, &acs) != 0)
                    return 0;
            }
            return (((acs >> 16) & PCI_ACS_REQUIRED) == PCI_ACS_REQUIRED);
        }
        uint16_t next = (uint16_t)((header >> 20) & 0xFFFU);
        if (!next) return 0;
        offset = next;
    }
    return 0;
}

int pci_function_reachable(uint8_t bus, uint8_t dev, uint8_t fn) {
    if (dev >= 32 || fn >= 8 || !pci_topology_valid ||
        !pci_reachable_buses[bus]) return 0;
    uint16_t vendor = pci_read16(bus, dev, fn, 0x00);
    if (vendor == 0 || vendor == UINT16_MAX) return 0;
    if (bus == 0) return 1;

    /* Validate every live bridge register on the cached route. Ancestors must
     * still cover the complete downstream window; this catches narrowed or
     * widened ranges and changed secondary bus numbers. */
    uint8_t seen[32] = {0};
    uint8_t child_bus = bus;
    uint8_t required_subordinate = bus;
    for (uint32_t depth = 0; depth < 255 && child_bus != 0; ++depth) {
        uint8_t byte = child_bus >> 3;
        uint8_t bit = (uint8_t)(1U << (child_bus & 7));
        if (seen[byte] & bit || !bus_parent_valid[child_bus]) return 0;
        seen[byte] |= bit;

        pci_bridge_ref_t parent = bus_parent_bridge[child_bus];
        uint16_t parent_vendor = pci_read16(parent.bus, parent.dev,
                                            parent.fn, 0x00);
        uint8_t header = (uint8_t)pci_read16(parent.bus, parent.dev,
                                              parent.fn, 0x0E) & 0x7F;
        uint32_t class_reg = pci_read32(parent.bus, parent.dev,
                                        parent.fn, 0x08);
        uint32_t bus_numbers = pci_read32(parent.bus, parent.dev,
                                          parent.fn, 0x18);
        uint8_t primary = (uint8_t)bus_numbers;
        uint8_t secondary = (uint8_t)(bus_numbers >> 8);
        uint8_t subordinate = (uint8_t)(bus_numbers >> 16);
        if (parent_vendor == 0 || parent_vendor == UINT16_MAX ||
            header != 1 || ((class_reg >> 16) & 0xFFFFU) != 0x0604U ||
            primary != parent.bus || secondary != child_bus ||
            subordinate != pci_bus_subordinate[child_bus] ||
            subordinate < secondary || subordinate < required_subordinate)
            return 0;
        required_subordinate = subordinate;
        child_bus = parent.bus;
    }
    return child_bus == 0;
}

int pci_resolve_device_scope(uint8_t start_bus, const uint8_t *path,
                             uint32_t path_bytes, int bridge_scope,
                             uint8_t *bus_out, uint8_t *dev_out,
                             uint8_t *fn_out) {
    if (!path || !path_bytes || (path_bytes & 1U) || !bus_out ||
        !dev_out || !fn_out) return -1;
    uint8_t bus = start_bus;
    uint32_t components = path_bytes / 2;
    for (uint32_t i = 0; i < components; ++i) {
        uint8_t dev = path[i * 2];
        uint8_t fn = path[i * 2 + 1];
        if (dev >= 32 || fn >= 8 ||
            !pci_function_reachable(bus, dev, fn)) return -1;
        uint8_t header = (uint8_t)pci_read16(bus, dev, fn, 0x0E) & 0x7FU;
        uint32_t class_reg = pci_read32(bus, dev, fn, 0x08);
        int is_bridge = header == 1 &&
                        ((class_reg >> 16) & 0xFFFFU) == 0x0604U;
        if (i + 1 < components) {
            if (!is_bridge) return -1;
            uint32_t bus_numbers = pci_read32(bus, dev, fn, 0x18);
            uint8_t primary = (uint8_t)bus_numbers;
            uint8_t secondary = (uint8_t)(bus_numbers >> 8);
            uint8_t subordinate = (uint8_t)(bus_numbers >> 16);
            if (primary != bus || !secondary || subordinate < secondary ||
                subordinate != pci_bus_subordinate[secondary] ||
                !bus_parent_valid[secondary] ||
                bus_parent_bridge[secondary].bus != bus ||
                bus_parent_bridge[secondary].dev != dev ||
                bus_parent_bridge[secondary].fn != fn) return -1;
            bus = secondary;
            continue;
        }
        if (bridge_scope != is_bridge) return -1;
        *bus_out = bus;
        *dev_out = dev;
        *fn_out = fn;
        return 0;
    }
    return -1;
}

int pci_function_below_bridge(uint8_t bus, uint8_t dev, uint8_t fn,
                              uint8_t bridge_bus, uint8_t bridge_dev,
                              uint8_t bridge_fn) {
    if (!pci_function_reachable(bus, dev, fn) ||
        !pci_function_reachable(bridge_bus, bridge_dev, bridge_fn)) return 0;
    uint8_t bridge_header =
        (uint8_t)pci_read16(bridge_bus, bridge_dev, bridge_fn, 0x0E) & 0x7FU;
    uint32_t bridge_class = pci_read32(bridge_bus, bridge_dev, bridge_fn, 0x08);
    if (bridge_header != 1 ||
        ((bridge_class >> 16) & 0xFFFFU) != 0x0604U) return 0;
    if (bus == bridge_bus && dev == bridge_dev && fn == bridge_fn) return 1;

    uint8_t visited[32] = {0};
    uint8_t child_bus = bus;
    for (uint32_t depth = 0; depth < 255 && child_bus != 0; ++depth) {
        uint8_t byte = child_bus >> 3;
        uint8_t bit = (uint8_t)(1U << (child_bus & 7));
        if (visited[byte] & bit || !bus_parent_valid[child_bus]) return 0;
        visited[byte] |= bit;
        pci_bridge_ref_t parent = bus_parent_bridge[child_bus];
        if (parent.bus == bridge_bus && parent.dev == bridge_dev &&
            parent.fn == bridge_fn) return 1;
        child_bus = parent.bus;
    }
    return 0;
}

int pci_requester_dma_isolation_ready(uint8_t bus, uint8_t dev, uint8_t fn) {
    if (dev >= 32 || fn >= 8 || !pci_topology_valid) return 0;
    uint16_t vendor = pci_read16(bus, dev, fn, 0x00);
    uint8_t header = (uint8_t)pci_read16(bus, dev, fn, 0x0E) & 0x7F;
    if (vendor == 0 || vendor == UINT16_MAX || header != 0 ||
        !pci_function_reachable(bus, dev, fn) || !ecam_initialized ||
        pci_disable_dma_extensions(bus, dev, fn) != 0) return 0;

    /* Bus-0 endpoints have no enumerable upstream PCIe bridge on which ACS
     * can prove that peer-to-peer traffic is redirected through the IOMMU.
     * Root-complex P2P routing is platform-specific, so fail closed until a
     * platform-specific isolation guarantee can be validated. */
    if (bus == 0) return 0;
    uint8_t visited[32] = {0};
    uint8_t child_bus = bus;
    uint8_t required_subordinate = bus;
    for (uint32_t depth = 0; depth < 255 && child_bus != 0; ++depth) {
        uint8_t byte = child_bus >> 3;
        uint8_t bit = (uint8_t)(1U << (child_bus & 7));
        if (visited[byte] & bit) return 0;
        visited[byte] |= bit;
        if (!bus_parent_valid[child_bus]) return 0;

        pci_bridge_ref_t parent = bus_parent_bridge[child_bus];
        uint16_t parent_vendor = pci_read16(parent.bus, parent.dev,
                                             parent.fn, 0x00);
        uint8_t parent_header =
            (uint8_t)pci_read16(parent.bus, parent.dev, parent.fn, 0x0E) & 0x7F;
        uint32_t class_reg = pci_read32(parent.bus, parent.dev,
                                        parent.fn, 0x08);
        uint32_t bus_numbers = pci_read32(parent.bus, parent.dev,
                                          parent.fn, 0x18);
        uint8_t primary = (uint8_t)bus_numbers;
        uint8_t secondary = (uint8_t)(bus_numbers >> 8);
        uint8_t subordinate = (uint8_t)(bus_numbers >> 16);
        if (parent_vendor == 0 || parent_vendor == UINT16_MAX ||
            parent_header != 1 || ((class_reg >> 16) & 0xFFFFU) != 0x0604U ||
            primary != parent.bus || secondary != child_bus ||
            subordinate != pci_bus_subordinate[child_bus] ||
            subordinate < secondary || subordinate < required_subordinate ||
            !pci_enable_bridge_acs(parent.bus, parent.dev, parent.fn))
            return 0;
        required_subordinate = subordinate;
        child_bus = parent.bus;
    }
    return child_bus == 0;
}

static int pci_update_command(uint8_t bus, uint8_t dev, uint8_t fn,
                              uint16_t set, uint16_t clear,
                              uint16_t verify_mask, uint16_t expected) {
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    uint16_t command = pci_read16_locked(bus, dev, fn, 0x04);
    command = (uint16_t)((command | set) & (uint16_t)~clear);
    pci_write16_locked(bus, dev, fn, 0x04, command);
    uint16_t actual = pci_read16_locked(bus, dev, fn, 0x04);
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return (actual & verify_mask) == expected ? 0 : -1;
}

int pci_command_update(uint8_t bus, uint8_t dev, uint8_t fn,
                       uint16_t set, uint16_t clear) {
    const uint16_t allowed = (1U << 1) | (1U << 10);
    if (dev >= 32 || fn >= 8 || ((set | clear) & (uint16_t)~allowed) ||
        (set & clear)) return -1;
    uint16_t expected = (uint16_t)(set & (uint16_t)~clear);
    return pci_update_command(bus, dev, fn, set, clear,
                              (uint16_t)(set | clear), expected);
}

static int pci_mwi_host_cacheline_dwords(void) {
    uint32_t eax = 0U, ebx = 0U, ecx = 0U, edx = 0U;
    __asm__ volatile("cpuid"
                     : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                     : "a"(0U), "c"(0U));
    if (eax < 1U) return -95;
    __asm__ volatile("cpuid"
                     : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                     : "a"(1U), "c"(0U));
    uint32_t clflush_units_8_bytes = (ebx >> 8) & 0xFFU;
    if (!(edx & (1U << 19)) || !clflush_units_8_bytes) return -95;
    uint32_t dwords = clflush_units_8_bytes * 2U;
    if (dwords > UINT8_MAX || (dwords & (dwords - 1U))) return -95;
    return (int)dwords;
}

static int pci_mwi_conventional_locked(uint8_t bus, uint8_t dev,
                                       uint8_t fn) {
    uint32_t header = pci_read32_locked(bus, dev, fn, 0x0CU);
    uint16_t status = pci_read16_locked(bus, dev, fn, 0x06U);
    if (((header >> 16) & 0x7FU) != 0U) return -95;
    if (!(status & (1U << 4))) return 0;
    uint8_t pointer = (uint8_t)(pci_read32_locked(bus, dev, fn, 0x34U) &
                                0xFCU);
    uint64_t visited = 0U;
    for (uint32_t count = 0U; pointer && count < 48U; ++count) {
        if (pointer < 0x40U || pointer > 0xFCU || (pointer & 3U))
            return -22;
        uint32_t bit = pointer >> 2;
        if (visited & (UINT64_C(1) << bit)) return -22;
        visited |= UINT64_C(1) << bit;
        uint16_t capability = pci_read16_locked(bus, dev, fn, pointer);
        if ((capability & 0xFFU) == 0x10U) return -95;
        pointer = (uint8_t)((capability >> 8) & 0xFCU);
    }
    return pointer ? -22 : 0;
}

int pci_mwi_update(uint8_t bus, uint8_t dev, uint8_t fn, int enable) {
    const uint16_t mwi = 1U << 4;
    int host_dwords = 0;
    int rc = 0;
    if (dev >= 32U || fn >= 8U || (enable != 0 && enable != 1)) return -22;
    if (enable && (host_dwords = pci_mwi_host_cacheline_dwords()) < 1)
        return host_dwords;
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    uint32_t identity = pci_read32_locked(bus, dev, fn, 0x00U);
    uint32_t class_register = pci_read32_locked(bus, dev, fn, 0x08U);
    if (identity == UINT32_MAX || (uint16_t)identity == 0U ||
        (uint16_t)identity == UINT16_MAX) {
        rc = -19;
        goto out;
    }
    if (enable) {
        rc = pci_mwi_conventional_locked(bus, dev, fn);
        if (rc != 0) goto out;
        uint32_t header = pci_read32_locked(bus, dev, fn, 0x0CU);
        uint8_t cacheline = (uint8_t)header;
        if (cacheline < (uint8_t)host_dwords ||
            (cacheline % (uint8_t)host_dwords) != 0U) {
            pci_write8_locked(bus, dev, fn, 0x0CU, (uint8_t)host_dwords);
            if (pci_read32_locked(bus, dev, fn, 0x00U) != identity ||
                pci_read32_locked(bus, dev, fn, 0x08U) != class_register) {
                rc = -19;
                goto out;
            }
            cacheline = (uint8_t)pci_read32_locked(bus, dev, fn, 0x0CU);
            if (cacheline != (uint8_t)host_dwords) {
                rc = -22;
                goto out;
            }
        }
    }
    uint16_t before = pci_read16_locked(bus, dev, fn, 0x04U);
    uint16_t updated = enable ? (uint16_t)(before | mwi)
                              : (uint16_t)(before & (uint16_t)~mwi);
    pci_write16_locked(bus, dev, fn, 0x04U, updated);
    uint16_t actual = pci_read16_locked(bus, dev, fn, 0x04U);
    if (actual != updated ||
        pci_read32_locked(bus, dev, fn, 0x00U) != identity ||
        pci_read32_locked(bus, dev, fn, 0x08U) != class_register) {
        if (actual & mwi)
            pci_write16_locked(bus, dev, fn, 0x04U,
                               (uint16_t)(actual & (uint16_t)~mwi));
        rc = -5;
    }
out:
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return rc;
}

int pci_pcix_mmrbc_update(uint8_t bus, uint8_t dev, uint8_t fn,
                          uint32_t identity, uint32_t class_register,
                          uint32_t requested_bytes) {
    uint32_t requested_code = 0U;
    if (dev >= 32U || fn >= 8U) return -22;
    if (requested_bytes) {
        switch (requested_bytes) {
        case 512U: requested_code = 0U; break;
        case 1024U: requested_code = 1U; break;
        case 2048U: requested_code = 2U; break;
        case 4096U: requested_code = 3U; break;
        default: return -22;
        }
    }
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    if (pci_read32_locked(bus, dev, fn, 0x00U) != identity ||
        pci_read32_locked(bus, dev, fn, 0x08U) != class_register) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -19;
    }
    if (((pci_read32_locked(bus, dev, fn, 0x0CU) >> 16) & 0x7FU) != 0U) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -95;
    }
    if (!(pci_read16_locked(bus, dev, fn, 0x06U) & (1U << 4))) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -22;
    }
    uint8_t pointer = (uint8_t)(pci_read32_locked(bus, dev, fn, 0x34U) &
                                0xFCU);
    uint64_t visited = 0U;
    uint32_t capability_position = 0U;
    for (uint32_t count = 0U; pointer && count < 48U; ++count) {
        if (pointer < 0x40U || pointer > 0xFCU || (pointer & 3U)) {
            spin_unlock_irqrestore(&pci_config_lock, flags);
            return -22;
        }
        uint32_t bit = pointer >> 2;
        if (visited & (UINT64_C(1) << bit)) {
            spin_unlock_irqrestore(&pci_config_lock, flags);
            return -22;
        }
        visited |= UINT64_C(1) << bit;
        uint16_t header = pci_read16_locked(bus, dev, fn, pointer);
        if ((header & 0xFFU) == 0x07U) {
            if (pointer > 0xF8U) {
                spin_unlock_irqrestore(&pci_config_lock, flags);
                return -22;
            }
            capability_position = pointer;
            break;
        }
        pointer = (uint8_t)((header >> 8) & 0xFCU);
    }
    if (!capability_position) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -22; /* -EINVAL: no valid PCI-X endpoint capability. */
    }
    uint32_t status = pci_read32_locked(
        bus, dev, fn, (uint8_t)(capability_position + 4U));
    uint16_t command = pci_read16_locked(
        bus, dev, fn, (uint8_t)(capability_position + 2U));
    uint32_t maximum_code = (status >> 21) & 3U;
    uint32_t current_code = (command >> 2) & 3U;
    if (!requested_bytes) {
        int result = (int)(512U << current_code);
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return result;
    }
    if (requested_code > maximum_code) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -7; /* -E2BIG */
    }
    /* The Linux bridge NO_MMRBC quirk is not represented in this profile.
     * Permit only equal or lower settings; never increase bus transactions. */
    if (requested_code > current_code) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -5; /* -EIO */
    }
    if (requested_code != current_code) {
        uint16_t updated = (uint16_t)((command & (uint16_t)~0x000CU) |
                                      (uint16_t)(requested_code << 2));
        pci_write16_locked(bus, dev, fn,
                           (uint8_t)(capability_position + 2U), updated);
        uint16_t actual = pci_read16_locked(
            bus, dev, fn, (uint8_t)(capability_position + 2U));
        if ((actual & 0x000CU) != (updated & 0x000CU) ||
            pci_read32_locked(bus, dev, fn, 0x00U) != identity ||
            pci_read32_locked(bus, dev, fn, 0x08U) != class_register) {
            spin_unlock_irqrestore(&pci_config_lock, flags);
            return -5;
        }
    }
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return 0;
}

static int pci_enable_decode_checked(uint8_t bus, uint8_t dev, uint8_t fn,
                                     uint32_t identity,
                                     uint32_t class_register,
                                     uint16_t decode_bit) {
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    uint32_t actual_identity = pci_read32_locked(bus, dev, fn, 0x00);
    uint32_t actual_class = pci_read32_locked(bus, dev, fn, 0x08);
    uint32_t actual_header = pci_read32_locked(bus, dev, fn, 0x0C);
    if (actual_identity != identity || actual_class != class_register ||
        ((actual_header >> 16) & 0x7FU) != 0) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }

    uint16_t command = pci_read16_locked(bus, dev, fn, 0x04);
    pci_write16_locked(bus, dev, fn, 0x04,
                       (uint16_t)(command | decode_bit));
    uint16_t actual_command = pci_read16_locked(bus, dev, fn, 0x04);
    actual_identity = pci_read32_locked(bus, dev, fn, 0x00);
    actual_class = pci_read32_locked(bus, dev, fn, 0x08);
    actual_header = pci_read32_locked(bus, dev, fn, 0x0C);

    if (actual_identity != identity || actual_class != class_register ||
        ((actual_header >> 16) & 0x7FU) != 0) {
        /* Do not leave a replacement function decoding the old capability. */
        pci_write16_locked(bus, dev, fn, 0x04,
                           (uint16_t)(actual_command &
                                      ~(decode_bit | (1U << 2))));
        (void)pci_read16_locked(bus, dev, fn, 0x04);
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return (actual_command & decode_bit) ? 0 : -1;
}

static int pci_quiesce_function_interrupts_locked(uint8_t bus, uint8_t dev,
                                                  uint8_t fn,
                                                  uint32_t *disabled_count) {
    const uint16_t intx_disable = 1U << 10;
    uint16_t command = pci_read16_locked(bus, dev, fn, 0x04);
    if (!(command & intx_disable)) {
        pci_write16_locked(bus, dev, fn, 0x04,
                           (uint16_t)(command | intx_disable));
        if (!(pci_read16_locked(bus, dev, fn, 0x04) & intx_disable)) {
            /* Some functions hardwire INTx Disable low because they expose
             * no pin-based interrupt. If a pin exists, fail closed. */
            uint8_t interrupt_pin = (uint8_t)(
                pci_read16_locked(bus, dev, fn, 0x3C) >> 8);
            if (interrupt_pin != 0) return -1;
        }
    }
    if (!(pci_read16_locked(bus, dev, fn, 0x06) & (1U << 4))) return 0;

    uint8_t header = (uint8_t)pci_read16_locked(bus, dev, fn, 0x0E) & 0x7F;
    uint8_t pointer_offset;
    if (header == 0 || header == 1) pointer_offset = 0x34;
    else if (header == 2) pointer_offset = 0x14;
    else return -1;

    uint8_t pointer = (uint8_t)pci_read16_locked(bus, dev, fn,
                                                 pointer_offset);
    if (!pointer) return -1;
    uint64_t visited = 0;
    for (uint32_t count = 0; pointer && count < 48; ++count) {
        if (pointer < 0x40 || pointer > 0xFC || (pointer & 3)) return -1;
        uint32_t slot = (pointer - 0x40) / 4;
        uint64_t bit = 1ULL << slot;
        if (visited & bit) return -1;
        visited |= bit;

        uint16_t capability = pci_read16_locked(bus, dev, fn, pointer);
        uint8_t id = (uint8_t)capability;
        uint8_t next = (uint8_t)(capability >> 8);
        if (id == 0x05) { /* MSI */
            uint16_t control = pci_read16_locked(bus, dev, fn,
                                                  pointer + 2);
            if (control & 1U) {
                pci_write16_locked(bus, dev, fn, pointer + 2,
                                   (uint16_t)(control & ~1U));
                if (pci_read16_locked(bus, dev, fn, pointer + 2) & 1U)
                    return -1;
                (*disabled_count)++;
            }
        } else if (id == 0x11) { /* MSI-X */
            uint16_t control = pci_read16_locked(bus, dev, fn,
                                                  pointer + 2);
            uint16_t disabled = (uint16_t)((control | (1U << 14)) &
                                            ~(1U << 15));
            if (disabled != control) {
                pci_write16_locked(bus, dev, fn, pointer + 2, disabled);
                uint16_t actual = pci_read16_locked(bus, dev, fn,
                                                     pointer + 2);
                if ((actual & (1U << 15)) || !(actual & (1U << 14)))
                    return -1;
                (*disabled_count)++;
            }
        }
        pointer = next;
    }
    return pointer ? -1 : 0;
}

int pci_disable_function_interrupts(uint8_t bus, uint8_t dev, uint8_t fn) {
    uint32_t disabled_count = 0;
    if (dev >= 32 || fn >= 8) return -1;
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    int result = pci_quiesce_function_interrupts_locked(
        bus, dev, fn, &disabled_count);
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return result;
}

int pci_msi_set_enabled(uint8_t bus, uint8_t dev, uint8_t fn,
                        uint32_t identity, uint8_t vector, int enabled) {
    if (dev >= 32 || fn >= 8 || (enabled != 0 && enabled != 1) ||
        identity == UINT32_MAX ||
        vector < PCI_MSI_VECTOR_BASE ||
        vector >= PCI_MSI_VECTOR_BASE + PCI_MSI_VECTOR_COUNT ||
        !pci_function_reachable(bus, dev, fn)) return -1;

    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    if (pci_read32_locked(bus, dev, fn, 0x00) != identity ||
        (pci_read16_locked(bus, dev, fn, 0x0E) & 0x7FU) != 0 ||
        !(pci_read16_locked(bus, dev, fn, 0x06) & (1U << 4))) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }

    uint8_t pointer = (uint8_t)pci_read16_locked(bus, dev, fn, 0x34);
    uint64_t visited = 0;
    uint8_t msi = 0;
    for (uint32_t count = 0; pointer && count < 48; ++count) {
        if (pointer < 0x40 || pointer > 0xFC || (pointer & 3)) {
            spin_unlock_irqrestore(&pci_config_lock, flags);
            return -1;
        }
        uint32_t slot = (pointer - 0x40) / 4;
        uint64_t bit = 1ULL << slot;
        if (visited & bit) {
            spin_unlock_irqrestore(&pci_config_lock, flags);
            return -1;
        }
        visited |= bit;
        uint16_t capability = pci_read16_locked(bus, dev, fn, pointer);
        if ((uint8_t)capability == 0x05) {
            msi = pointer;
            break;
        }
        pointer = (uint8_t)(capability >> 8);
    }
    if (!msi) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }

    uint16_t control = pci_read16_locked(bus, dev, fn, msi + 2);
    uint32_t required_end = (uint32_t)msi +
        ((control & (1U << 7)) ? 14U : 10U);
    if (required_end > 0x100U) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    if (!enabled) {
        pci_write16_locked(bus, dev, fn, msi + 2,
                           (uint16_t)(control & ~1U));
        int ok = !(pci_read16_locked(bus, dev, fn, msi + 2) & 1U);
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return ok ? 0 : -1;
    }

    /* Quiesce INTx, MSI-X, and inherited MSI before installing the one-vector
     * message. This function is called only after a Device-derived IRQ cap has
     * been validated by the object layer. */
    uint32_t disabled = 0;
    if (pci_quiesce_function_interrupts_locked(bus, dev, fn,
                                                &disabled) != 0) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    control = pci_read16_locked(bus, dev, fn, msi + 2);
    uint32_t apic_id = apic_current_lapic_id();
    if (apic_id > 0xFFU) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    uint32_t address_low = 0xFEE00000U | (apic_id << 12);
    pci_write32_locked(bus, dev, fn, msi + 4, address_low);
    if (control & (1U << 7)) {
        pci_write32_locked(bus, dev, fn, msi + 8, 0);
        pci_write16_locked(bus, dev, fn, msi + 12, vector);
    } else {
        pci_write16_locked(bus, dev, fn, msi + 8, vector);
    }
    uint16_t command = pci_read16_locked(bus, dev, fn, 0x04);
    pci_write16_locked(bus, dev, fn, 0x04,
                       (uint16_t)(command | (1U << 10)));
    control = (uint16_t)((control & ~(7U << 4)) | 1U);
    pci_write16_locked(bus, dev, fn, msi + 2, control);

    uint16_t actual_data = (control & (1U << 7))
        ? pci_read16_locked(bus, dev, fn, msi + 12)
        : pci_read16_locked(bus, dev, fn, msi + 8);
    uint32_t address_high = (control & (1U << 7))
        ? pci_read32_locked(bus, dev, fn, msi + 8) : 0;
    int ok = pci_read32_locked(bus, dev, fn, msi + 4) == address_low &&
        address_high == 0 && actual_data == vector &&
        (pci_read16_locked(bus, dev, fn, msi + 2) & 0x71U) ==
            (control & 0x71U) &&
        (pci_read16_locked(bus, dev, fn, 0x04) & (1U << 10));
    if (!ok) {
        uint16_t actual = pci_read16_locked(bus, dev, fn, msi + 2);
        pci_write16_locked(bus, dev, fn, msi + 2,
                           (uint16_t)(actual & ~1U));
        (void)pci_read16_locked(bus, dev, fn, msi + 2);
    }
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return ok ? 0 : -1;
}

int pci_msix_prepare(uint8_t bus, uint8_t dev, uint8_t fn,
                     uint32_t identity, uint64_t *table_phys_out,
                     uint32_t *table_entries_out, uint64_t *pba_phys_out,
                     uint64_t *pba_bytes_out) {
    if (!table_phys_out || !table_entries_out || !pba_phys_out ||
        !pba_bytes_out || dev >= 32 || fn >= 8 ||
        identity == UINT32_MAX || !pci_function_reachable(bus, dev, fn))
        return -1;

    *table_phys_out = 0U;
    *table_entries_out = 0U;
    *pba_phys_out = 0U;
    *pba_bytes_out = 0U;
    uint8_t cap = 0, bir = 0, pba_bir = 0;
    uint32_t offset = 0, entries = 0, pba_offset = 0;
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    if (pci_read32_locked(bus, dev, fn, 0x00) != identity ||
        (pci_read16_locked(bus, dev, fn, 0x0E) & 0x7FU) != 0) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    int found = pci_msix_cap_info_locked(bus, dev, fn, &cap, &bir,
                                         &offset, &entries, &pba_bir,
                                         &pba_offset);
    spin_unlock_irqrestore(&pci_config_lock, flags);
    if (found <= 0) {
        if (found < 0)
            kprintf("pci: malformed MSI-X capability chain at %u:%u.%u\n",
                    bus, dev, fn);
        return found;
    }
    if (bir >= 6 || pba_bir >= 6 || !entries || entries > 2048 ||
        entries > UINT32_MAX / 16U || (offset & 7U) ||
        (pba_offset & 7U)) {
        kprintf("pci: invalid MSI-X table geometry at %u:%u.%u bir %u entries %u\n",
                bus, dev, fn, bir, entries);
        return -1;
    }

    uint64_t bar_base, bar_size;
    uint32_t bar_flags;
    if (pci_bar_info(bus, dev, fn, bir, &bar_base, &bar_size,
                     &bar_flags) != 0 ||
        !(bar_flags & PCI_BAR_PRESENT) || (bar_flags & PCI_BAR_IO) ||
        bar_base > UINT64_MAX - bar_size ||
        offset > bar_size ||
        (uint64_t)entries * 16U > bar_size - offset ||
        bar_base > UINT64_MAX - offset) {
        kprintf("pci: MSI-X table outside BAR at %u:%u.%u bir %u off %x entries %u base %lx size %lx flags %x\n",
                bus, dev, fn, bir, offset, entries, bar_base, bar_size,
                bar_flags);
        return -1;
    }
    uint64_t phys = bar_base + offset;
    uint64_t bytes = (uint64_t)entries * 16U;
    uint64_t pba_base = 0U, pba_bar_size = 0U;
    uint32_t pba_bar_flags = 0U;
    const uint64_t pba_bytes = (((uint64_t)entries + 63U) / 64U) * 8U;
    if (pci_bar_info(bus, dev, fn, pba_bir, &pba_base, &pba_bar_size,
                     &pba_bar_flags) != 0 ||
        !(pba_bar_flags & PCI_BAR_PRESENT) ||
        (pba_bar_flags & PCI_BAR_IO) ||
        pba_base > UINT64_MAX - pba_bar_size ||
        pba_offset > pba_bar_size ||
        pba_bytes > pba_bar_size - pba_offset ||
        pba_base > UINT64_MAX - pba_offset) {
        kprintf("pci: MSI-X PBA outside BAR at %u:%u.%u bir %u off %x bytes %lu base %lx size %lx flags %x\n",
                bus, dev, fn, pba_bir, pba_offset, pba_bytes, pba_base,
                pba_bar_size, pba_bar_flags);
        return -1;
    }
    const uint64_t pba_phys = pba_base + pba_offset;
    if (!pmm_phys_range_is_device_mmio(phys & ~0xFFFULL,
            ((phys & 0xFFFULL) + bytes + 0xFFFULL) / 0x1000ULL)) {
        kprintf("pci: MSI-X table BAR overlaps non-MMIO memory at %u:%u.%u phys %lx bytes %lx\n",
                bus, dev, fn, phys, bytes);
        return -1;
    }
    if (!pmm_phys_range_is_device_mmio(pba_phys & ~0xFFFULL,
            ((pba_phys & 0xFFFULL) + pba_bytes + 0xFFFULL) / 0x1000ULL)) {
        kprintf("pci: MSI-X PBA BAR overlaps non-MMIO memory at %u:%u.%u phys %lx bytes %lx\n",
                bus, dev, fn, pba_phys, pba_bytes);
        return -1;
    }
    uint32_t class_register = pci_read32(bus, dev, fn, 0x08);
    if (pci_enable_memory_space_checked(bus, dev, fn, identity,
                                        class_register) != 0) {
        kprintf("pci: MSI-X BAR memory decode failed at %u:%u.%u\n",
                bus, dev, fn);
        return -1;
    }

    uint64_t state_flags = spin_lock_irqsave(&pci_msix_state_lock);
    pci_msix_state_t *state = 0;
    for (uint32_t i = 0; i < PCI_MSI_VECTOR_COUNT; ++i) {
        pci_msix_state_t *candidate = &pci_msix_states[i];
        if (candidate->valid && candidate->bus == bus &&
            candidate->dev == dev && candidate->fn == fn) {
            int same = candidate->valid == 1 &&
                candidate->identity == identity &&
                candidate->phys == phys && candidate->entries == entries &&
                candidate->pba_phys == pba_phys &&
                candidate->pba_bytes == pba_bytes &&
                candidate->cap_offset == cap && candidate->table;
            if (!same) {
                kprintf("pci: changed MSI-X table metadata at %u:%u.%u\n",
                        bus, dev, fn);
                spin_unlock_irqrestore(&pci_msix_state_lock, state_flags);
                return -1;
            }
            uint64_t config_flags =
                spin_lock_irqsave(&pci_config_lock);
            uint32_t disabled_count = 0;
            uint16_t control = pci_read16_locked(
                bus, dev, fn, candidate->cap_offset + 2);
            pci_write16_locked(bus, dev, fn, candidate->cap_offset + 2,
                (uint16_t)((control | (1U << 14)) & ~(1U << 15)));
            int reset_ok =
                pci_read32_locked(bus, dev, fn, 0x00) == identity &&
                pci_quiesce_function_interrupts_locked(
                    bus, dev, fn, &disabled_count) == 0;
            spin_unlock_irqrestore(&pci_config_lock, config_flags);
            if (!reset_ok) {
                kprintf("pci: MSI-X reset failed at %u:%u.%u\n",
                        bus, dev, fn);
                spin_unlock_irqrestore(&pci_msix_state_lock, state_flags);
                return -1;
            }
            for (uint32_t i = 0; i < candidate->entries; ++i) {
                volatile uint32_t *vector_control =
                    &candidate->table[i * 4U + 3U];
                *vector_control = *vector_control | 1U;
                if (!(*vector_control & 1U)) {
                    spin_unlock_irqrestore(&pci_msix_state_lock,
                                           state_flags);
                    return -1;
                }
            }
            *table_phys_out = phys;
            *table_entries_out = entries;
            *pba_phys_out = pba_phys;
            *pba_bytes_out = pba_bytes;
            spin_unlock_irqrestore(&pci_msix_state_lock, state_flags);
            return 1;
        }
        if (!candidate->valid && !state) state = candidate;
    }
    if (!state) {
        kprintf("pci: MSI-X state table exhausted at %u:%u.%u\n",
                bus, dev, fn);
        spin_unlock_irqrestore(&pci_msix_state_lock, state_flags);
        return -1;
    }
    *state = (pci_msix_state_t){
        .valid = 2,
        .bus = bus, .dev = dev, .fn = fn,
        .cap_offset = cap,
        .identity = identity,
        .entries = entries,
        .phys = phys,
        .pba_phys = pba_phys,
        .pba_bytes = pba_bytes,
    };

    /* All device vectors are disabled while the table is mapped and every
     * table entry is masked. A driver never receives a mapping of this page. */
    uint64_t config_flags = spin_lock_irqsave(&pci_config_lock);
    uint32_t disabled_count = 0;
    uint8_t check_cap = 0, check_bir = 0, check_pba_bir = 0;
    uint32_t check_offset = 0, check_entries = 0, check_pba_offset = 0;
    int still_same = pci_read32_locked(bus, dev, fn, 0x00) == identity &&
        pci_msix_cap_info_locked(bus, dev, fn, &check_cap, &check_bir,
                                 &check_offset, &check_entries,
                                 &check_pba_bir, &check_pba_offset) == 1 &&
        check_cap == cap && check_bir == bir && check_offset == offset &&
        check_entries == entries && check_pba_bir == pba_bir &&
        check_pba_offset == pba_offset &&
        pci_quiesce_function_interrupts_locked(bus, dev, fn,
                                               &disabled_count) == 0;
    if (!still_same) {
        kprintf("pci: MSI-X capability changed during quiesce at %u:%u.%u\n",
                bus, dev, fn);
        spin_unlock_irqrestore(&pci_config_lock, config_flags);
        state->valid = 0;
        spin_unlock_irqrestore(&pci_msix_state_lock, state_flags);
        return -1;
    }
    uint16_t control = pci_read16_locked(bus, dev, fn, cap + 2);
    uint16_t disabled_control =
        (uint16_t)((control | (1U << 14)) & ~(1U << 15));
    pci_write16_locked(bus, dev, fn, cap + 2, disabled_control);
    int config_ok =
        (pci_read16_locked(bus, dev, fn, cap + 2) & ((1U << 15) |
                                                       (1U << 14))) ==
        (1U << 14);
    spin_unlock_irqrestore(&pci_config_lock, config_flags);
    if (!config_ok) {
        kprintf("pci: MSI-X could not be left masked at %u:%u.%u\n",
                bus, dev, fn);
        state->valid = 0;
        spin_unlock_irqrestore(&pci_msix_state_lock, state_flags);
        return -1;
    }

    volatile uint32_t *table = (volatile uint32_t *)
        vmm_map_mmio_try(phys, bytes);
    if (!table) {
        kprintf("pci: MSI-X table MMIO mapping failed at %u:%u.%u\n",
                bus, dev, fn);
        state->valid = 0;
        spin_unlock_irqrestore(&pci_msix_state_lock, state_flags);
        return -1;
    }
    state->table = table;
    for (uint32_t i = 0; i < entries; ++i) {
        volatile uint32_t *vector_control = &table[i * 4U + 3U];
        uint32_t value = *vector_control | 1U;
        *vector_control = value;
        if (!(*vector_control & 1U)) {
            kprintf("pci: MSI-X vector %u mask failed at %u:%u.%u\n",
                    i, bus, dev, fn);
            state->valid = 0;
            spin_unlock_irqrestore(&pci_msix_state_lock, state_flags);
            return -1;
        }
    }
    state->valid = 1;
    *table_phys_out = phys;
    *table_entries_out = entries;
    *pba_phys_out = pba_phys;
    *pba_bytes_out = pba_bytes;
    spin_unlock_irqrestore(&pci_msix_state_lock, state_flags);
    return 1;
}

int pci_msix_set_enabled(uint8_t bus, uint8_t dev, uint8_t fn,
                         uint32_t identity, uint64_t table_phys,
                         uint32_t table_entries, uint32_t table_index,
                         uint8_t vector, int enabled) {
    if (dev >= 32 || fn >= 8 || identity == UINT32_MAX ||
        (enabled != 0 && enabled != 1) ||
        vector < PCI_MSI_VECTOR_BASE ||
        vector >= PCI_MSI_VECTOR_BASE + PCI_MSI_VECTOR_COUNT ||
        !table_entries || table_index >= table_entries ||
        !pci_function_reachable(bus, dev, fn)) return -1;

    uint64_t flags = spin_lock_irqsave(&pci_msix_state_lock);
    pci_msix_state_t *state = 0;
    for (uint32_t i = 0; i < PCI_MSI_VECTOR_COUNT; ++i) {
        pci_msix_state_t *candidate = &pci_msix_states[i];
        if (candidate->valid == 1 && candidate->bus == bus &&
            candidate->dev == dev && candidate->fn == fn &&
            candidate->identity == identity &&
            candidate->phys == table_phys &&
            candidate->entries == table_entries) {
            state = candidate;
            break;
        }
    }
    if (!state || pci_read32(bus, dev, fn, 0x00) != identity) {
        spin_unlock_irqrestore(&pci_msix_state_lock, flags);
        return -1;
    }

    volatile uint32_t *entry = &state->table[table_index * 4U];
    volatile uint32_t *vector_control = entry + 3;
    uint32_t control = *vector_control | 1U;
    *vector_control = control;
    if (!(*vector_control & 1U)) {
        spin_unlock_irqrestore(&pci_msix_state_lock, flags);
        return -1;
    }
    uint32_t apic_id = apic_current_lapic_id();
    if (enabled && apic_id > 0xFFU) {
        spin_unlock_irqrestore(&pci_msix_state_lock, flags);
        return -1;
    }
    if (enabled) {
        uint32_t address_low = 0xFEE00000U | (apic_id << 12);
        entry[0] = address_low;
        entry[1] = 0;
        entry[2] = vector;
        int data_ok = entry[0] == address_low && entry[1] == 0 &&
                      entry[2] == vector;
        if (!data_ok) {
            spin_unlock_irqrestore(&pci_msix_state_lock, flags);
            return -1;
        }
        *vector_control = control & ~1U;
        if (*vector_control & 1U) {
            spin_unlock_irqrestore(&pci_msix_state_lock, flags);
            return -1;
        }

        uint64_t config_flags = spin_lock_irqsave(&pci_config_lock);
        uint16_t msix_control = pci_read16_locked(
            bus, dev, fn, state->cap_offset + 2);
        uint16_t enabled_control =
            (uint16_t)((msix_control | (1U << 15)) & ~(1U << 14));
        pci_write16_locked(bus, dev, fn, state->cap_offset + 2,
                           enabled_control);
        int config_ok =
            (pci_read32_locked(bus, dev, fn, 0x00) == identity) &&
            (pci_read16_locked(bus, dev, fn, state->cap_offset + 2) &
                ((1U << 15) | (1U << 14))) == (1U << 15);
        if (!config_ok) {
            uint32_t vector_mask = *vector_control | 1U;
            *vector_control = vector_mask;
            uint32_t disabled_count = 0;
            (void)pci_quiesce_function_interrupts_locked(
                bus, dev, fn, &disabled_count);
        }
        spin_unlock_irqrestore(&pci_config_lock, config_flags);
        if (!config_ok) {
            spin_unlock_irqrestore(&pci_msix_state_lock, flags);
            return -1;
        }
    }
    spin_unlock_irqrestore(&pci_msix_state_lock, flags);
    return 0;
}

int pci_quiesce_all_devices(uint32_t *bus_master_count,
                            uint32_t *message_interrupt_count) {
    if (!bus_master_count || !message_interrupt_count) return -1;
    pci_topology_valid = 0;
    memset(bus_parent_valid, 0, sizeof(bus_parent_valid));
    memset(pci_bus_subordinate, 0, sizeof(pci_bus_subordinate));
    memset(pci_reachable_buses, 0, sizeof(pci_reachable_buses));
    uint8_t buses[256];
    uint8_t visited[256] = {0};
    uint8_t queued[256] = {0};
    unsigned head = 0, tail = 0;
    uint32_t bus_master_disabled = 0;
    uint32_t message_interrupts_disabled = 0;
    buses[tail++] = 0;
    queued[0] = 1;

    while (head < tail) {
        uint8_t bus = buses[head++];
        if (visited[bus]) continue;
        visited[bus] = 1;
        pci_reachable_buses[bus] = 1;

        for (uint8_t dev = 0; dev < 32; ++dev) {
            uint16_t vendor0 = pci_read16(bus, dev, 0, 0x00);
            if (vendor0 == 0xFFFF || vendor0 == 0) continue;
            uint8_t header0 = (uint8_t)pci_read16(bus, dev, 0, 0x0E);
            uint8_t functions = (header0 & 0x80) ? 8 : 1;

            for (uint8_t fn = 0; fn < functions; ++fn) {
                uint16_t vendor = pci_read16(bus, dev, fn, 0x00);
                if (vendor == 0xFFFF || vendor == 0) continue;

                uint64_t flags = spin_lock_irqsave(&pci_config_lock);
                uint16_t command = pci_read16_locked(bus, dev, fn, 0x04);
                if (command & (1U << 2)) {
                    pci_write16_locked(bus, dev, fn, 0x04,
                                       (uint16_t)(command & ~(1U << 2)));
                    if (pci_read16_locked(bus, dev, fn, 0x04) & (1U << 2)) {
                        spin_unlock_irqrestore(&pci_config_lock, flags);
                        return -1;
                    }
                    bus_master_disabled++;
                }
                if (pci_quiesce_function_interrupts_locked(
                        bus, dev, fn, &message_interrupts_disabled) != 0) {
                    spin_unlock_irqrestore(&pci_config_lock, flags);
                    return -1;
                }
                spin_unlock_irqrestore(&pci_config_lock, flags);

                uint8_t header = (uint8_t)pci_read16(bus, dev, fn, 0x0E);
                uint32_t class_reg = pci_read32(bus, dev, fn, 0x08);
                if ((header & 0x7F) == 1 &&
                    ((class_reg >> 16) & 0xFFFF) == 0x0604) {
                    uint32_t bus_numbers = pci_read32(bus, dev, fn, 0x18);
                    uint8_t primary = (uint8_t)bus_numbers;
                    uint8_t secondary = (uint8_t)(bus_numbers >> 8);
                    uint8_t subordinate = (uint8_t)(bus_numbers >> 16);
                    if (secondary != 0) {
                        if (primary != bus || secondary == bus ||
                            subordinate < secondary ||
                            bus_parent_valid[secondary] ||
                            (bus != 0 &&
                             (!bus_parent_valid[bus] ||
                              subordinate > pci_bus_subordinate[bus])))
                            return -1;
                        /* Sibling bridges must have disjoint routing windows.
                         * Overlap makes a bus/device identity ambiguous and
                         * invalidates the cached upstream ACS path. A child
                         * window must also stay inside its parent's window. */
                        for (uint32_t child = 1; child < 256; ++child) {
                            if (!bus_parent_valid[child] ||
                                bus_parent_bridge[child].bus != bus) continue;
                            uint8_t prior_subordinate =
                                pci_bus_subordinate[child];
                            if (secondary <= prior_subordinate &&
                                child <= subordinate) return -1;
                        }
                        bus_parent_bridge[secondary] = (pci_bridge_ref_t){
                            .bus = bus, .dev = dev, .fn = fn,
                        };
                        pci_bus_subordinate[secondary] = subordinate;
                        bus_parent_valid[secondary] = 1;
                        if (!queued[secondary]) {
                            if (tail >= 256) return -1;
                            buses[tail++] = secondary;
                            queued[secondary] = 1;
                        }
                    }
                }
            }
        }
    }
    pci_topology_valid = 1;
    *bus_master_count = bus_master_disabled;
    *message_interrupt_count = message_interrupts_disabled;
    return 0;
}

int pci_quiesce_extended_dma_features(void) {
    if (!ecam_initialized || !pci_topology_valid) return -1;
    for (uint32_t bus = 0; bus < 256; ++bus) {
        if (!pci_reachable_buses[bus]) continue;
        for (uint8_t dev = 0; dev < 32; ++dev) {
            uint16_t vendor0 = pci_read16((uint8_t)bus, dev, 0, 0x00);
            if (vendor0 == 0 || vendor0 == UINT16_MAX) continue;
            uint8_t header0 = (uint8_t)pci_read16((uint8_t)bus, dev, 0, 0x0E);
            uint8_t functions = (header0 & 0x80) ? 8 : 1;
            for (uint8_t fn = 0; fn < functions; ++fn) {
                uint16_t vendor = pci_read16((uint8_t)bus, dev, fn, 0x00);
                if (vendor == 0 || vendor == UINT16_MAX) continue;
                if (pci_disable_dma_extensions((uint8_t)bus, dev, fn) != 0)
                    return -1;
            }
        }
    }
    return 0;
}

int pci_find_unique_match(uint16_t vendor_id, uint16_t device_id,
                          uint32_t class_code, uint8_t *bus, uint8_t *dev,
                          uint8_t *fn) {
    if (!pci_topology_valid || !bus || !dev || !fn ||
        (vendor_id == UINT16_MAX && device_id == UINT16_MAX &&
         class_code == UINT32_MAX)) return -1;

    int found = 0;
    uint8_t match_bus = 0, match_dev = 0, match_fn = 0;
    for (uint16_t bus_number = 0; bus_number < 256; ++bus_number) {
        if (!pci_reachable_buses[bus_number]) continue;
        uint8_t b = (uint8_t)bus_number;
        for (uint8_t d = 0; d < 32; ++d) {
            uint32_t id0 = pci_read32(b, d, 0, 0x00);
            uint16_t first_vendor = (uint16_t)id0;
            if (id0 == UINT32_MAX || first_vendor == 0) continue;
            uint8_t header = (uint8_t)(
                pci_read32(b, d, 0, 0x0C) >> 16);
            uint8_t functions = (header & 0x80U) ? 8 : 1;
            for (uint8_t f = 0; f < functions; ++f) {
                uint32_t id = f == 0 ? id0 :
                    pci_read32(b, d, f, 0x00);
                uint16_t vendor = (uint16_t)id;
                uint16_t device = (uint16_t)(id >> 16);
                if (id == UINT32_MAX || vendor == 0) continue;
                uint32_t class_reg = pci_read32(b, d, f, 0x08);
                if ((vendor_id == UINT16_MAX || vendor == vendor_id) &&
                    (device_id == UINT16_MAX || device == device_id) &&
                    (class_code == UINT32_MAX ||
                     (class_reg >> 8) == class_code) &&
                    pci_function_reachable(b, d, f)) {
                    if (found)
                        return -1; /* Never choose an ambiguous requester. */
                    found = 1;
                    match_bus = b;
                    match_dev = d;
                    match_fn = f;
                }
            }
        }
    }
    if (!found) return -1;
    *bus = match_bus;
    *dev = match_dev;
    *fn = match_fn;
    return 0;
}

int pci_find_unique_subsystem_match(uint16_t vendor_id, uint16_t device_id,
                                    uint16_t subsystem_vendor_id,
                                    uint16_t subsystem_device_id,
                                    uint8_t *bus_out, uint8_t *dev_out,
                                    uint8_t *fn_out) {
    if (!bus_out || !dev_out || !fn_out || !pci_topology_valid ||
        vendor_id == 0 || vendor_id == UINT16_MAX ||
        device_id == UINT16_MAX || subsystem_vendor_id == 0 ||
        subsystem_vendor_id == UINT16_MAX ||
        subsystem_device_id == UINT16_MAX) return -1;

    int found = 0;
    uint8_t match_bus = 0, match_dev = 0, match_fn = 0;
    for (uint16_t bus_number = 0; bus_number < 256; ++bus_number) {
        if (!pci_reachable_buses[bus_number]) continue;
        uint8_t bus = (uint8_t)bus_number;
        for (uint8_t dev = 0; dev < 32; ++dev) {
            uint32_t id0 = pci_read32(bus, dev, 0, 0x00);
            uint16_t vendor0 = (uint16_t)id0;
            if (id0 == UINT32_MAX || vendor0 == 0) continue;
            uint8_t header = (uint8_t)(pci_read32(bus, dev, 0, 0x0C) >> 16);
            uint8_t functions = (header & 0x80U) ? 8U : 1U;
            for (uint8_t fn = 0; fn < functions; ++fn) {
                uint32_t identity = fn == 0 ? id0 :
                    pci_read32(bus, dev, fn, 0x00);
                if (identity == UINT32_MAX || (uint16_t)identity != vendor_id ||
                    (uint16_t)(identity >> 16) != device_id)
                    continue;
                uint8_t function_header = (uint8_t)(
                    (pci_read32(bus, dev, fn, 0x0C) >> 16) & 0x7FU);
                if (function_header != 0U) continue;
                uint32_t subsystem = pci_read32(bus, dev, fn, 0x2C);
                if ((uint16_t)subsystem != subsystem_vendor_id ||
                    (uint16_t)(subsystem >> 16) != subsystem_device_id ||
                    !pci_function_reachable(bus, dev, fn)) continue;
                if (found) return -1;
                found = 1;
                match_bus = bus;
                match_dev = dev;
                match_fn = fn;
            }
        }
    }
    if (!found) return -1;
    *bus_out = match_bus;
    *dev_out = match_dev;
    *fn_out = match_fn;
    return 0;
}

int pci_enumerate_display_devices(pci_display_device_info_t *devices,
                                  uint32_t capacity,
                                  uint32_t *count_out) {
    if (!count_out || (capacity && !devices) || !pci_topology_valid)
        return -1;

    uint32_t count = 0;
    for (uint16_t bus_number = 0; bus_number < 256; ++bus_number) {
        if (!pci_reachable_buses[bus_number]) continue;
        uint8_t bus = (uint8_t)bus_number;
        for (uint8_t device = 0; device < 32; ++device) {
            uint32_t id0 = pci_read32(bus, device, 0, 0x00);
            uint16_t vendor0 = (uint16_t)id0;
            if (id0 == UINT32_MAX || vendor0 == 0) continue;

            uint8_t header =
                (uint8_t)(pci_read32(bus, device, 0, 0x0C) >> 16);
            uint8_t function_count = (header & 0x80U) ? 8U : 1U;
            for (uint8_t function = 0; function < function_count;
                 ++function) {
                uint32_t identity = function == 0
                    ? id0 : pci_read32(bus, device, function, 0x00);
                uint16_t vendor = (uint16_t)identity;
                if (identity == UINT32_MAX || vendor == 0) continue;

                uint32_t class_register =
                    pci_read32(bus, device, function, 0x08);
                if ((uint8_t)(class_register >> 24) != 0x03U ||
                    !pci_function_reachable(bus, device, function))
                    continue;
                if (count < capacity) {
                    pci_display_device_info_t *info = &devices[count];
                    uint8_t header_type = (uint8_t)(
                        (pci_read32(bus, device, function, 0x0C) >> 16) &
                        0x7FU);
                    uint32_t subsystem = header_type == 0
                        ? pci_read32(bus, device, function, 0x2C) : 0;
                    *info = (pci_display_device_info_t){
                        .vendor_id = vendor,
                        .device_id = (uint16_t)(identity >> 16),
                        .subsystem_vendor_id = (uint16_t)subsystem,
                        .subsystem_device_id = (uint16_t)(subsystem >> 16),
                        .bus = bus,
                        .device = device,
                        .function = function,
                        .base_class = (uint8_t)(class_register >> 24),
                        .subclass = (uint8_t)(class_register >> 16),
                        .programming_interface =
                            (uint8_t)(class_register >> 8),
                        .revision_id = (uint8_t)class_register,
                        .header_type = header_type,
                    };

                    /* Preserve the firmware's current BAR assignment for
                     * device matching and diagnostics. This intentionally
                     * avoids destructive BAR sizing or decode changes. */
                    uint8_t bar_count = header_type == 0 ? 6U :
                                        header_type == 1 ? 2U : 0U;
                    for (uint8_t bar = 0; bar < bar_count; ++bar) {
                        uint8_t offset = (uint8_t)(0x10U + bar * 4U);
                        uint32_t low = pci_read32(bus, device, function,
                                                  offset);
                        if (!low) continue;
                        if (low & 1U) {
                            info->bar_base[bar] = low & ~3ULL;
                            info->bar_flags[bar] = PCI_DISPLAY_BAR_ASSIGNED |
                                                   PCI_DISPLAY_BAR_IO;
                            continue;
                        }

                        uint32_t type = (low >> 1) & 3U;
                        if (type == 0U) {
                            info->bar_base[bar] = low & ~0xFULL;
                            info->bar_flags[bar] = PCI_DISPLAY_BAR_ASSIGNED |
                                ((low & 8U) ?
                                    PCI_DISPLAY_BAR_PREFETCHABLE : 0U);
                        } else if (type == 2U && bar + 1U < bar_count) {
                            uint32_t high = pci_read32(
                                bus, device, function,
                                (uint8_t)(offset + 4U));
                            info->bar_base[bar] = ((uint64_t)high << 32) |
                                                  (low & ~0xFULL);
                            info->bar_flags[bar] = PCI_DISPLAY_BAR_ASSIGNED |
                                PCI_DISPLAY_BAR_64BIT |
                                ((low & 8U) ?
                                    PCI_DISPLAY_BAR_PREFETCHABLE : 0U);
                            info->bar_flags[bar + 1U] =
                                PCI_DISPLAY_BAR_UPPER_64BIT;
                            ++bar;
                        }
                    }
                }
                if (count == UINT32_MAX) return -1;
                ++count;
            }
        }
    }

    *count_out = count;
    return 0;
}

int pci_find_unique_framebuffer_bar_match(
    uint64_t framebuffer_phys, uint64_t framebuffer_bytes,
    pci_framebuffer_bar_match_t *match_out) {
    if (!match_out) return -1;
    *match_out = (pci_framebuffer_bar_match_t){
        .state = PCI_FRAMEBUFFER_BAR_MATCH_UNKNOWN,
        .framebuffer_phys = framebuffer_phys,
        .framebuffer_bytes = framebuffer_bytes,
    };
    if (!ecam_initialized || !pci_topology_valid || !framebuffer_bytes ||
        framebuffer_phys > UINT64_MAX - framebuffer_bytes)
        return -1;

    /* Segment 0 is the validated/reachable topology. The current kernel does
     * not establish bridge reachability or size BARs for nonzero ECAM
     * segments, so their presence prevents a global uniqueness claim. */
    int scan_complete = 1;
    for (uint32_t region = 0; region < ecam_region_count; ++region) {
        if (ecam_regions[region].segment != 0U) scan_complete = 0;
    }

    uint64_t framebuffer_end = framebuffer_phys + framebuffer_bytes;
    uint32_t match_count = 0U;
    pci_framebuffer_bar_match_t unique = {0};

    for (uint16_t bus_number = 0; bus_number < 256; ++bus_number) {
        if (!pci_reachable_buses[bus_number]) continue;
        uint8_t bus = (uint8_t)bus_number;
        for (uint8_t device = 0; device < 32; ++device) {
            uint32_t id0 = pci_read32(bus, device, 0, 0x00);
            if (id0 == UINT32_MAX || (uint16_t)id0 == 0U) continue;

            uint32_t header_reg = pci_read32(bus, device, 0, 0x0C);
            uint8_t header0 = (uint8_t)(header_reg >> 16);
            uint8_t function_count = (header0 & 0x80U) ? 8U : 1U;
            for (uint8_t function = 0; function < function_count;
                 ++function) {
                uint32_t identity = function == 0U
                    ? id0 : pci_read32(bus, device, function, 0x00);
                if (identity == UINT32_MAX || (uint16_t)identity == 0U)
                    continue;
                if (!pci_function_reachable(bus, device, function)) {
                    scan_complete = 0;
                    continue;
                }

                uint8_t header_type = (uint8_t)(
                    pci_read32(bus, device, function, 0x0C) >> 16) & 0x7FU;
                uint8_t bar_count = header_type == 0U ? 6U :
                                    header_type == 1U ? 2U : 0U;
                if (!bar_count) {
                    /* Unhandled PCI header types may expose other BAR
                     * layouts; they cannot be silently excluded. */
                    scan_complete = 0;
                    continue;
                }

                for (uint8_t bar = 0; bar < bar_count; ++bar) {
                    uint8_t offset = (uint8_t)(0x10U + bar * 4U);
                    uint32_t low = pci_read32(bus, device, function, offset);
                    if (low & 1U) continue; /* I/O BAR */

                    uint32_t type = (low >> 1) & 3U;
                    if (type == 1U || type == 3U) {
                        scan_complete = 0;
                        continue;
                    }
                    int is_64 = type == 2U;
                    if (is_64 && bar + 1U >= bar_count) {
                        scan_complete = 0;
                        continue;
                    }

                    uint64_t assigned_base = (uint64_t)(low & ~0xFU);
                    if (is_64) {
                        uint32_t high = pci_read32(bus, device, function,
                                                   (uint8_t)(offset + 4U));
                        assigned_base |= (uint64_t)high << 32;
                    }

                    /* A BAR starting above the framebuffer cannot contain
                     * the complete range. Avoid sizing unrelated BARs. */
                    if (assigned_base > framebuffer_phys) {
                        if (is_64) ++bar;
                        continue;
                    }

                    uint64_t probed_base = 0U;
                    uint64_t probed_bytes = 0U;
                    uint32_t flags = 0U;
                    if (pci_bar_info(bus, device, function, bar,
                                     &probed_base, &probed_bytes,
                                     &flags) != 0) {
                        scan_complete = 0;
                        kprintf("pci: framebuffer BAR size/restore failed %02x:%02x.%x BAR%lu; framebuffer association UNKNOWN\n",
                                (unsigned)bus, (unsigned)device,
                                (unsigned)function, (unsigned long)bar);
                        if (is_64) ++bar;
                        continue;
                    }

                    if (!(flags & PCI_BAR_PRESENT) ||
                        (flags & PCI_BAR_IO) || !probed_bytes ||
                        probed_base != assigned_base ||
                        probed_base > UINT64_MAX - probed_bytes) {
                        /* An unassigned zero-base BAR could still decode a
                         * range starting at zero; do not use it to certify
                         * uniqueness when it could cover this framebuffer. */
                        if (assigned_base == 0U && probed_bytes &&
                            probed_bytes >= framebuffer_end) {
                            scan_complete = 0;
                        }
                        if ((flags & PCI_BAR_PRESENT) &&
                            !(flags & PCI_BAR_IO) && probed_bytes &&
                            (probed_base != assigned_base ||
                             probed_base > UINT64_MAX - probed_bytes))
                            scan_complete = 0;
                        if (is_64) ++bar;
                        continue;
                    }

                    uint64_t bar_end = probed_base + probed_bytes;
                    if (probed_base <= framebuffer_phys &&
                        framebuffer_end <= bar_end) {
                        if (assigned_base == 0U) {
                            scan_complete = 0;
                        } else {
                            if (match_count != UINT32_MAX) ++match_count;
                            unique = (pci_framebuffer_bar_match_t){
                                .state = PCI_FRAMEBUFFER_BAR_MATCH_UNIQUE,
                                .match_count = 1U,
                                .scan_complete = 1U,
                                .bus = bus,
                                .device = device,
                                .function = function,
                                .bar = bar,
                                .framebuffer_phys = framebuffer_phys,
                                .framebuffer_bytes = framebuffer_bytes,
                                .bar_base = probed_base,
                                .bar_bytes = probed_bytes,
                            };
                        }
                    }
                    if (is_64) ++bar;
                }
            }
        }
    }

    match_out->scan_complete = scan_complete ? 1U : 0U;
    match_out->match_count = match_count;
    if (!scan_complete || match_count != 1U) return 0;
    *match_out = unique;
    return 0;
}

int pci_mmio_range_is_bar(uint8_t bus, uint8_t dev, uint8_t fn,
                          uint64_t phys, uint64_t pages) {
    if (dev >= 32 || fn >= 8 || !pages ||
        (phys & (PAGE_SIZE - 1)) || pages > UINT64_MAX / PAGE_SIZE)
        return 0;
    uint64_t bytes = pages * PAGE_SIZE;
    if (phys > UINT64_MAX - bytes) return 0;
    uint64_t end = phys + bytes;

    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    uint16_t vendor = (uint16_t)pci_read32_locked(bus, dev, fn, 0x00);
    if (vendor == 0xFFFF || vendor == 0) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return 0;
    }

    uint8_t header = (uint8_t)(pci_read32_locked(bus, dev, fn, 0x0C) >> 16);
    uint32_t bar_count = (header & 0x7F) == 0 ? 6 :
                         (header & 0x7F) == 1 ? 2 : 0;
    if (!bar_count) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return 0;
    }

    uint32_t command_status = pci_read32_locked(bus, dev, fn, 0x04);
    uint16_t command = (uint16_t)command_status;
    pci_write16_locked(bus, dev, fn, 0x04,
                       (uint16_t)(command & ~3U)); /* disable IO + MEM decode */
    if (pci_read32_locked(bus, dev, fn, 0x04) & 3U) {
        pci_write16_locked(bus, dev, fn, 0x04, command);
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return 0;
    }

    int allowed = 0;
    for (uint32_t i = 0; i < bar_count && !allowed; ++i) {
        uint8_t off = (uint8_t)(0x10 + i * 4);
        uint32_t low_orig = pci_read32_locked(bus, dev, fn, off);
        if (low_orig & 1U) continue; /* I/O BAR */
        uint32_t type = (low_orig >> 1) & 3U;
        if (type == 1U || type == 3U) continue; /* legacy/reserved */
        int is_64 = type == 2U;
        if (is_64 && i + 1 >= bar_count) continue;

        uint32_t high_orig = is_64
            ? pci_read32_locked(bus, dev, fn, (uint8_t)(off + 4)) : 0;
        pci_write32_locked(bus, dev, fn, off, UINT32_MAX);
        if (is_64)
            pci_write32_locked(bus, dev, fn, (uint8_t)(off + 4), UINT32_MAX);
        uint32_t low_mask = pci_read32_locked(bus, dev, fn, off);
        uint32_t high_mask = is_64
            ? pci_read32_locked(bus, dev, fn, (uint8_t)(off + 4)) : 0;
        if (is_64)
            pci_write32_locked(bus, dev, fn, (uint8_t)(off + 4), high_orig);
        pci_write32_locked(bus, dev, fn, off, low_orig);

        uint64_t base = (uint64_t)(low_orig & ~0xFU);
        uint64_t size;
        if (is_64) {
            base |= (uint64_t)high_orig << 32;
            uint64_t mask = ((uint64_t)high_mask << 32) |
                            (uint64_t)(low_mask & ~0xFU);
            size = ~mask + 1;
            ++i; /* BAR consumes the following slot */
        } else {
            uint32_t mask = low_mask & ~0xFU;
            size = (uint32_t)(~mask + 1U);
        }
        if (!size || (size & (size - 1)) || base > UINT64_MAX - size)
            continue;
        if (phys >= base && end <= base + size) allowed = 1;
    }

    /* Restore command after every BAR has its original value again. */
    pci_write16_locked(bus, dev, fn, 0x04, command);
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return allowed;
}

int pci_mmio_bar_range(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t bar,
                       uint64_t offset_pages, uint64_t pages,
                       uint64_t *phys_out) {
    if (dev >= 32 || fn >= 8 || bar >= 6 || !pages || !phys_out ||
        offset_pages > UINT64_MAX / PAGE_SIZE ||
        pages > UINT64_MAX / PAGE_SIZE) return 0;

    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    uint16_t vendor = (uint16_t)pci_read32_locked(bus, dev, fn, 0x00);
    if (vendor == 0xFFFF || vendor == 0) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return 0;
    }

    uint8_t header = (uint8_t)(pci_read32_locked(bus, dev, fn, 0x0C) >> 16);
    uint32_t bar_count = (header & 0x7F) == 0 ? 6 :
                         (header & 0x7F) == 1 ? 2 : 0;
    if (!bar_count || bar >= bar_count) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return 0;
    }
    if (bar > 0) {
        uint32_t previous = pci_read32_locked(
            bus, dev, fn, (uint8_t)(0x10 + (bar - 1) * 4));
        if (!(previous & 1U) && (((previous >> 1) & 3U) == 2U)) {
            spin_unlock_irqrestore(&pci_config_lock, flags);
            return 0; /* `bar` is the upper half of a preceding 64-bit BAR. */
        }
    }

    uint16_t command = pci_read16_locked(bus, dev, fn, 0x04);
    pci_write16_locked(bus, dev, fn, 0x04, (uint16_t)(command & ~3U));
    if (pci_read16_locked(bus, dev, fn, 0x04) & 3U) {
        pci_write16_locked(bus, dev, fn, 0x04, command);
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return 0;
    }

    int allowed = 0;
    uint8_t off = (uint8_t)(0x10 + bar * 4);
    uint32_t low_orig = pci_read32_locked(bus, dev, fn, off);
    uint32_t type = (low_orig >> 1) & 3U;
    int is_64 = type == 2U;
    if (!(low_orig & 1U) && type != 1U && type != 3U &&
        (!is_64 || bar + 1 < bar_count)) {
        uint32_t high_orig = is_64
            ? pci_read32_locked(bus, dev, fn, (uint8_t)(off + 4)) : 0;
        pci_write32_locked(bus, dev, fn, off, UINT32_MAX);
        if (is_64)
            pci_write32_locked(bus, dev, fn, (uint8_t)(off + 4), UINT32_MAX);
        uint32_t low_mask = pci_read32_locked(bus, dev, fn, off);
        uint32_t high_mask = is_64
            ? pci_read32_locked(bus, dev, fn, (uint8_t)(off + 4)) : 0;
        if (is_64)
            pci_write32_locked(bus, dev, fn, (uint8_t)(off + 4), high_orig);
        pci_write32_locked(bus, dev, fn, off, low_orig);

        uint64_t base = (uint64_t)(low_orig & ~0xFU);
        uint64_t size = 0;
        if (is_64) {
            base |= (uint64_t)high_orig << 32;
            uint64_t mask = ((uint64_t)high_mask << 32) |
                            (uint64_t)(low_mask & ~0xFU);
            size = ~mask + 1;
        } else {
            uint32_t mask = low_mask & ~0xFU;
            size = (uint32_t)(~mask + 1U);
        }
        uint64_t offset = offset_pages * PAGE_SIZE;
        uint64_t bytes = pages * PAGE_SIZE;
        if (size && !(size & (size - 1)) && base <= UINT64_MAX - size &&
            offset <= size && bytes <= size - offset &&
            base <= UINT64_MAX - offset &&
            ((base + offset) & (PAGE_SIZE - 1)) == 0) {
            *phys_out = base + offset;
            allowed = 1;
        }
    }

    pci_write16_locked(bus, dev, fn, 0x04, command);
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return allowed;
}

int pci_bar_info(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t bar,
                 uint64_t *base_out, uint64_t *size_out,
                 uint32_t *flags_out) {
    if (dev >= 32 || fn >= 8 || bar >= 6 || !base_out || !size_out ||
        !flags_out) return -1;
    *base_out = 0;
    *size_out = 0;
    *flags_out = 0;

    uint64_t lock_flags = spin_lock_irqsave(&pci_config_lock);
    uint32_t identity = pci_read32_locked(bus, dev, fn, 0x00);
    if (identity == UINT32_MAX || (uint16_t)identity == 0) {
        spin_unlock_irqrestore(&pci_config_lock, lock_flags);
        return -1;
    }
    uint32_t class_register = pci_read32_locked(bus, dev, fn, 0x08);
    uint8_t header = (uint8_t)(pci_read32_locked(bus, dev, fn, 0x0C) >> 16);
    uint32_t bar_count = (header & 0x7FU) == 0 ? 6 :
                         (header & 0x7FU) == 1 ? 2 : 0;
    if (!bar_count || bar >= bar_count) {
        spin_unlock_irqrestore(&pci_config_lock, lock_flags);
        return -1;
    }
    if (bar > 0) {
        uint32_t previous = pci_read32_locked(
            bus, dev, fn, (uint8_t)(0x10 + (bar - 1) * 4));
        if (!(previous & 1U) && (((previous >> 1) & 3U) == 2U)) {
            spin_unlock_irqrestore(&pci_config_lock, lock_flags);
            return 0; /* upper dword of a 64-bit BAR */
        }
    }

    uint8_t offset = (uint8_t)(0x10 + bar * 4);
    uint32_t low_original = pci_read32_locked(bus, dev, fn, offset);
    uint32_t type = (low_original >> 1) & 3U;
    int is_io = (low_original & 1U) != 0;
    int is_64 = !is_io && type == 2U;
    if ((!is_io && (type == 1U || type == 3U)) ||
        (is_64 && bar + 1 >= bar_count) ||
        (is_io && (low_original & 2U))) {
        spin_unlock_irqrestore(&pci_config_lock, lock_flags);
        return -1;
    }

    uint32_t high_original = is_64
        ? pci_read32_locked(bus, dev, fn, (uint8_t)(offset + 4)) : 0;
    uint16_t command = pci_read16_locked(bus, dev, fn, 0x04);
    pci_write16_locked(bus, dev, fn, 0x04, (uint16_t)(command & ~3U));
    if (pci_read16_locked(bus, dev, fn, 0x04) & 3U) {
        pci_write16_locked(bus, dev, fn, 0x04, command);
        int command_restored =
            pci_read16_locked(bus, dev, fn, 0x04) == command;
        spin_unlock_irqrestore(&pci_config_lock, lock_flags);
        if (!command_restored)
            kprintf("pci: BAR sizing could not restore PCI command %02x:%02x.%x BAR%u; ownership scan must remain UNKNOWN\n",
                    (unsigned)bus, (unsigned)dev, (unsigned)fn,
                    (unsigned)bar);
        return -1;
    }

    pci_write32_locked(bus, dev, fn, offset, UINT32_MAX);
    if (is_64)
        pci_write32_locked(bus, dev, fn, (uint8_t)(offset + 4), UINT32_MAX);
    uint32_t low_mask = pci_read32_locked(bus, dev, fn, offset);
    uint32_t high_mask = is_64
        ? pci_read32_locked(bus, dev, fn, (uint8_t)(offset + 4)) : 0;
    if (is_64)
        pci_write32_locked(bus, dev, fn, (uint8_t)(offset + 4), high_original);
    pci_write32_locked(bus, dev, fn, offset, low_original);

    if (!low_original && !low_mask &&
        (!is_64 || (!high_original && !high_mask))) {
        int restored_empty =
            pci_read32_locked(bus, dev, fn, offset) == low_original &&
            (!is_64 || pci_read32_locked(bus, dev, fn,
                                        (uint8_t)(offset + 4)) == high_original);
        pci_write16_locked(bus, dev, fn, 0x04, command);
        int same_device = pci_read32_locked(bus, dev, fn, 0x00) == identity &&
            pci_read32_locked(bus, dev, fn, 0x08) == class_register &&
            (uint8_t)(pci_read32_locked(bus, dev, fn, 0x0C) >> 16) == header &&
            pci_read16_locked(bus, dev, fn, 0x04) == command;
        spin_unlock_irqrestore(&pci_config_lock, lock_flags);
        if (!restored_empty || !same_device) {
            kprintf("pci: empty BAR sizing restore failed %02x:%02x.%x BAR%u; ownership scan must remain UNKNOWN\n",
                    (unsigned)bus, (unsigned)dev, (unsigned)fn,
                    (unsigned)bar);
            return -1;
        }
        return 0;
    }

    int restored = pci_read32_locked(bus, dev, fn, offset) == low_original &&
        (!is_64 || pci_read32_locked(bus, dev, fn,
                                    (uint8_t)(offset + 4)) == high_original);
    uint64_t base = 0, size = 0;
    if (is_io) {
        uint32_t mask = low_mask & ~3U;
        base = low_original & ~3U;
        size = ((~(uint64_t)mask) & UINT32_MAX) + 1;
    } else if (is_64) {
        uint64_t mask = ((uint64_t)high_mask << 32) |
                        (uint64_t)(low_mask & ~0xFU);
        base = ((uint64_t)high_original << 32) | (low_original & ~0xFU);
        size = ~mask + 1;
    } else {
        uint32_t mask = low_mask & ~0xFU;
        base = low_original & ~0xFU;
        size = ((~(uint64_t)mask) & UINT32_MAX) + 1;
    }
    uint32_t bar_flags = PCI_BAR_PRESENT;
    if (is_io) bar_flags |= PCI_BAR_IO;
    if (!is_io && (low_original & 8U))
        bar_flags |= PCI_BAR_PREFETCHABLE;
    if (is_64) bar_flags |= PCI_BAR_64BIT;
    if (!size || (size & (size - 1)) || base > UINT64_MAX - size)
        restored = 0;

    pci_write16_locked(bus, dev, fn, 0x04, command);
    int same_device = pci_read32_locked(bus, dev, fn, 0x00) == identity &&
        pci_read32_locked(bus, dev, fn, 0x08) == class_register &&
        (uint8_t)(pci_read32_locked(bus, dev, fn, 0x0C) >> 16) == header &&
        pci_read16_locked(bus, dev, fn, 0x04) == command;
    spin_unlock_irqrestore(&pci_config_lock, lock_flags);
    if (!restored || !same_device) {
        kprintf("pci: BAR sizing restore verification failed %02x:%02x.%x BAR%u (bar=%u command/device=%u); ownership scan must remain UNKNOWN\n",
                (unsigned)bus, (unsigned)dev, (unsigned)fn,
                (unsigned)bar, (unsigned)restored, (unsigned)same_device);
        return -1;
    }

    *base_out = base;
    *size_out = size;
    *flags_out = bar_flags;
    return 0;
}

int pci_bar_assignment_matches(uint8_t bus, uint8_t dev, uint8_t fn,
                               uint8_t bar, uint64_t expected_base,
                               uint32_t expected_flags) {
    if (dev >= 32 || fn >= 8 || bar >= 6 ||
        (expected_flags & ~(PCI_BAR_PRESENT | PCI_BAR_IO |
                            PCI_BAR_PREFETCHABLE | PCI_BAR_64BIT)))
        return 0;
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    uint32_t identity = pci_read32_locked(bus, dev, fn, 0x00);
    uint8_t header = (uint8_t)(pci_read32_locked(bus, dev, fn, 0x0C) >> 16);
    uint32_t bar_count = (header & 0x7FU) == 0 ? 6 :
                         (header & 0x7FU) == 1 ? 2 : 0;
    if (identity == UINT32_MAX || (uint16_t)identity == 0 ||
        !bar_count || bar >= bar_count) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return 0;
    }
    if (bar > 0) {
        uint32_t previous = pci_read32_locked(
            bus, dev, fn, (uint8_t)(0x10 + (bar - 1) * 4));
        if (!(previous & 1U) && (((previous >> 1) & 3U) == 2U)) {
            int matches_upper = expected_base == 0 && expected_flags == 0;
            spin_unlock_irqrestore(&pci_config_lock, flags);
            return matches_upper;
        }
    }

    uint32_t low = pci_read32_locked(bus, dev, fn,
                                     (uint8_t)(0x10 + bar * 4));
    if (!(expected_flags & PCI_BAR_PRESENT)) {
        int matches_absent = low == 0 && expected_base == 0 &&
                             expected_flags == 0;
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return matches_absent;
    }

    uint32_t live_flags = PCI_BAR_PRESENT;
    uint64_t live_base;
    if (low & 1U) {
        live_flags |= PCI_BAR_IO;
        live_base = low & ~3U;
    } else {
        uint32_t type = (low >> 1) & 3U;
        if (type == 1U || type == 3U) {
            spin_unlock_irqrestore(&pci_config_lock, flags);
            return 0;
        }
        live_base = low & ~0xFU;
        if (type == 2U) {
            if (bar + 1 >= bar_count) {
                spin_unlock_irqrestore(&pci_config_lock, flags);
                return 0;
            }
            uint32_t high = pci_read32_locked(
                bus, dev, fn, (uint8_t)(0x14 + bar * 4));
            live_base |= (uint64_t)high << 32;
            live_flags |= PCI_BAR_64BIT;
        }
        if (low & 8U) live_flags |= PCI_BAR_PREFETCHABLE;
    }
    int matches = live_base == expected_base && live_flags == expected_flags;
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return matches;
}

int pci_io_range_is_bar(uint8_t bus, uint8_t dev, uint8_t fn,
                        uint16_t first, uint16_t count) {
    uint32_t end = (uint32_t)first + count;
    if (dev >= 32 || fn >= 8 || !count || end > 0x10000U) return 0;

    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    uint16_t vendor = (uint16_t)pci_read32_locked(bus, dev, fn, 0x00);
    if (vendor == 0xFFFF || vendor == 0) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return 0;
    }
    uint8_t header = (uint8_t)(pci_read32_locked(bus, dev, fn, 0x0C) >> 16);
    uint32_t bar_count = (header & 0x7F) == 0 ? 6 :
                         (header & 0x7F) == 1 ? 2 : 0;
    if (!bar_count) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return 0;
    }

    uint16_t command = pci_read16_locked(bus, dev, fn, 0x04);
    pci_write16_locked(bus, dev, fn, 0x04,
                       (uint16_t)(command & ~3U));
    if (pci_read16_locked(bus, dev, fn, 0x04) & 3U) {
        pci_write16_locked(bus, dev, fn, 0x04, command);
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return 0;
    }

    int allowed = 0;
    for (uint32_t i = 0; i < bar_count && !allowed; ++i) {
        uint8_t off = (uint8_t)(0x10 + i * 4);
        uint32_t original = pci_read32_locked(bus, dev, fn, off);
        if (!(original & 1U)) {
            /* The upper dword of a 64-bit memory BAR is data, not another
             * BAR. Its low bit may be set by the address and must never be
             * mistaken for an I/O-space BAR. */
            if (((original >> 1) & 3U) == 2U && i + 1 < bar_count) ++i;
            continue;
        }
        if (original & 2U) continue; /* reserved in an I/O BAR */
        pci_write32_locked(bus, dev, fn, off, UINT32_MAX);
        uint32_t mask = pci_read32_locked(bus, dev, fn, off) & ~3U;
        pci_write32_locked(bus, dev, fn, off, original);

        uint32_t base = original & ~3U;
        uint32_t size = ~mask + 1U;
        if (!size || (size & (size - 1U)) || base > 0x10000U ||
            size > 0x10000U - base) continue;
        if (first >= base && end <= base + size) allowed = 1;
    }

    pci_write16_locked(bus, dev, fn, 0x04, command);
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return allowed;
}

int pci_enable_memory_space_checked(uint8_t bus, uint8_t dev, uint8_t fn,
                                    uint32_t identity,
                                    uint32_t class_register) {
    return pci_enable_decode_checked(bus, dev, fn, identity, class_register,
                                     1U << 1);
}

int pci_disable_memory_space(uint8_t bus, uint8_t dev, uint8_t fn) {
    return pci_update_command(bus, dev, fn, 0, 1U << 1, 1U << 1, 0);
}

int pci_enable_io_space_checked(uint8_t bus, uint8_t dev, uint8_t fn,
                                uint32_t identity,
                                uint32_t class_register) {
    return pci_enable_decode_checked(bus, dev, fn, identity, class_register,
                                     1U);
}

int pci_disable_io_space(uint8_t bus, uint8_t dev, uint8_t fn) {
    return pci_update_command(bus, dev, fn, 0, 1U, 1U, 0);
}

int pci_enable_bus_master(uint8_t bus, uint8_t dev, uint8_t fn) {
    if (!iommu_device_translation_ready(bus, dev, fn) ||
        !pci_requester_dma_isolation_ready(bus, dev, fn)) return -1;
    return pci_update_command(bus, dev, fn, (1U << 1) | (1U << 2), 0,
                              1U << 2, 1U << 2);
}

int pci_disable_bus_master(uint8_t bus, uint8_t dev, uint8_t fn) {
    return pci_update_command(bus, dev, fn, 0, 1U << 2, 1U << 2, 0);
}
