#include "pci.h"

#include "../../mm/pmm.h"
#include "../../mm/vmm.h"
#include "../../obj/mmio.h"
#include "../../kprintf.h"
#include "../../sync.h"
#include "../../string.h"

#define PCI_ECAM_BUS_SIZE (1ULL << 20)
#define PCI_EXT_CAP_ACS 0x000DU
#define PCI_EXT_CAP_ATS 0x000FU
#define PCI_EXT_CAP_PRI 0x0013U
#define PCI_EXT_CAP_PASID 0x001BU
#define PCI_ACS_SOURCE_VALIDATION (1U << 0)
#define PCI_ACS_P2P_REQUEST_REDIRECT (1U << 2)
#define PCI_ACS_P2P_COMPLETION_REDIRECT (1U << 3)
#define PCI_ACS_UPSTREAM_FORWARDING (1U << 4)
#define PCI_ACS_REQUIRED (PCI_ACS_SOURCE_VALIDATION | \
                          PCI_ACS_P2P_REQUEST_REDIRECT | \
                          PCI_ACS_P2P_COMPLETION_REDIRECT | \
                          PCI_ACS_UPSTREAM_FORWARDING)
#define PCI_ATS_CTRL_ENABLE (1U << 15)
#define PCI_PRI_CTRL_ENABLE (1U << 0)
#define PCI_PRI_STATUS_STOPPED_DWORD (1U << 24)
#define PCI_PASID_CTRL_ENABLE_MASK 0x0007U
#define PCI_PRI_STOP_POLL_LIMIT 100000U

typedef struct {
    uint8_t bus;
    uint8_t device;
    uint8_t function;
} aarch64_pci_bridge_ref_t;

static spinlock_t pci_config_lock = SPINLOCK_INIT;
static fdt_pci_ecam_t pci_ecam;
static fdt_view_t pci_dtb_view;
static fdt_gicv2_regs_t pci_gic;
static uint32_t pci_smmu_phandle;
static uint64_t pci_ecam_bus_virtual[256];
static aarch64_pci_bridge_ref_t pci_bus_parent_bridge[256];
static uint8_t pci_bus_parent_valid[256];
static uint8_t pci_bus_subordinate[256];
static uint8_t pci_reachable_buses[256];
static int pci_topology_valid;
static int pci_ecam_ready;

static int pci_build_topology(void);

/* pci_config_lock must be held. */
static uint64_t pci_ecam_bus_locked(uint8_t bus) {
    if (!pci_ecam_ready || bus < pci_ecam.start_bus ||
        bus > pci_ecam.end_bus || pci_ecam.size < PCI_ECAM_BUS_SIZE)
        return 0;
    if (pci_ecam_bus_virtual[bus]) return pci_ecam_bus_virtual[bus];
    uint64_t bus_index = (uint64_t)bus - pci_ecam.start_bus;
    if (bus_index > (UINT64_MAX - pci_ecam.base) / PCI_ECAM_BUS_SIZE)
        return 0;
    uint64_t physical = pci_ecam.base + bus_index * PCI_ECAM_BUS_SIZE;
    if (physical > pci_ecam.base + pci_ecam.size - PCI_ECAM_BUS_SIZE ||
        !pmm_phys_range_is_device_mmio(physical,
                                       PCI_ECAM_BUS_SIZE / PAGE_SIZE))
        return 0;
    uint64_t mapping = vmm_map_mmio_try(physical, PCI_ECAM_BUS_SIZE);
    if (!mapping) return 0;
    pci_ecam_bus_virtual[bus] = mapping;
    return mapping;
}

static int pci_quiesce_extended_dma_features(volatile uint8_t *config);

static int pci_quiesce_function(volatile uint8_t *config) {
    volatile uint16_t *command = (volatile uint16_t *)(config + 0x04);
    uint16_t initial = *command;
    *command = (uint16_t)((initial & ~(1U << 2)) | (1U << 10));
    __asm__ volatile("dsb sy" ::: "memory");
    uint16_t actual = *command;
    if ((actual & (1U << 2)) ||
        (!(actual & (1U << 10)) && config[0x3D] != 0))
        return -1;

    if (*(volatile uint16_t *)(config + 0x06) & (1U << 4)) {
        uint8_t header = config[0x0E] & 0x7FU;
        uint8_t pointer_offset;
        if (header == 0U || header == 1U) pointer_offset = 0x34U;
        else if (header == 2U) pointer_offset = 0x14U;
        else return -1;
        uint8_t pointer = config[pointer_offset];
        if (!pointer) return -1;
        uint64_t visited = 0;
        for (uint32_t count = 0; pointer && count < 48U; ++count) {
            if (pointer < 0x40U || pointer > 0xFCU || (pointer & 3U))
                return -1;
            uint32_t slot = (pointer - 0x40U) / 4U;
            uint64_t bit = 1ULL << slot;
            if (visited & bit) return -1;
            visited |= bit;
            uint8_t id = config[pointer];
            uint8_t next = config[pointer + 1U];
            volatile uint16_t *control =
                (volatile uint16_t *)(config + pointer + 2U);
            uint16_t value = *control;
            if (id == 0x05U && (value & 1U)) {
                *control = (uint16_t)(value & ~1U);
                __asm__ volatile("dsb sy" ::: "memory");
                if (*control & 1U) return -1;
            } else if (id == 0x11U) {
                uint16_t disabled = (uint16_t)((value | (1U << 14)) &
                                                ~(1U << 15));
                if (disabled != value) {
                    *control = disabled;
                    __asm__ volatile("dsb sy" ::: "memory");
                    actual = *control;
                    if ((actual & (1U << 15)) ||
                        !(actual & (1U << 14)))
                        return -1;
                }
            }
            pointer = next;
        }
        if (pointer) return -1;
    }
    return pci_quiesce_extended_dma_features(config);
}

static int pci_quiesce_extended_control(volatile uint8_t *config,
                                        uint16_t offset, uint16_t mask) {
    if (offset > 0xFF8U) return -1;
    volatile uint32_t *reg = (volatile uint32_t *)(config + offset + 4U);
    uint32_t value = *reg;
    uint16_t control = (uint16_t)(value >> 16);
    if (!(control & mask)) return 0;
    control = (uint16_t)(control & (uint16_t)~mask);
    *reg = (value & 0xFFFFU) | ((uint32_t)control << 16);
    __asm__ volatile("dsb sy" ::: "memory");
    value = *reg;
    return (((uint16_t)(value >> 16) & mask) == 0U) ? 0 : -1;
}

static int pci_quiesce_pri(volatile uint8_t *config, uint16_t offset) {
    if (offset > 0xFF8U) return -1;
    volatile uint32_t *reg = (volatile uint32_t *)(config + offset + 4U);
    uint32_t value = *reg;
    if ((uint16_t)value & PCI_PRI_CTRL_ENABLE) {
        *reg = (uint16_t)((uint16_t)value &
                          (uint16_t)~PCI_PRI_CTRL_ENABLE);
        __asm__ volatile("dsb sy" ::: "memory");
        value = *reg;
        if ((uint16_t)value & PCI_PRI_CTRL_ENABLE) return -1;
    }
    for (uint32_t i = 0; i < PCI_PRI_STOP_POLL_LIMIT; ++i) {
        if (*reg & PCI_PRI_STATUS_STOPPED_DWORD) return 0;
        __asm__ volatile("yield");
    }
    return -1;
}

static int pci_quiesce_extended_dma_features(volatile uint8_t *config) {
    uint8_t visited[128] = {0};
    uint16_t offset = 0x100U;
    for (uint32_t count = 0; count < 960U; ++count) {
        uint32_t header = *(volatile uint32_t *)(config + offset);
        if (count == 0U && (header == 0U || header == UINT32_MAX)) return 0;
        if (header == 0U || header == UINT32_MAX) return -1;
        uint32_t index = offset >> 2;
        uint8_t bit = (uint8_t)(1U << (index & 7U));
        if (visited[index >> 3] & bit) return -1;
        visited[index >> 3] |= bit;
        uint16_t id = (uint16_t)header;
        if (id == PCI_EXT_CAP_ATS &&
            pci_quiesce_extended_control(config, offset,
                                          PCI_ATS_CTRL_ENABLE) != 0)
            return -1;
        if (id == PCI_EXT_CAP_PRI && pci_quiesce_pri(config, offset) != 0)
            return -1;
        if (id == PCI_EXT_CAP_PASID &&
            pci_quiesce_extended_control(config, offset,
                                          PCI_PASID_CTRL_ENABLE_MASK) != 0)
            return -1;
        uint16_t next = (uint16_t)((header >> 20) & 0x0FFFU);
        if (!next) return 0;
        if (next < 0x100U || next > 0xFFCU || (next & 3U)) return -1;
        offset = next;
    }
    return -1;
}

static int pci_quiesce_all_functions(uint32_t *count_out) {
    uint32_t count = 0;
    for (uint32_t bus = pci_ecam.start_bus; bus <= pci_ecam.end_bus; ++bus) {
        uint64_t flags = spin_lock_irqsave(&pci_config_lock);
        uint64_t mapping = pci_ecam_bus_locked((uint8_t)bus);
        if (!mapping) {
            spin_unlock_irqrestore(&pci_config_lock, flags);
            kprintf("aarch64 pci: cannot map ECAM bus %lu; PCI stays unavailable\n",
                    (uint64_t)bus);
            return -1;
        }
        for (uint32_t device = 0; device < 32U; ++device) {
            volatile uint8_t *function0 = (volatile uint8_t *)(mapping +
                ((uint64_t)device << 15));
            /* Probe all eight function numbers even if function zero omits
             * the multifunction bit; broken or hostile firmware must not
             * hide a bus master from the boot-time quiesce pass. */
            for (uint32_t function = 0; function < 8U; ++function) {
                volatile uint8_t *config = function0 +
                    ((uint64_t)function << 12);
                uint16_t vendor = *(volatile uint16_t *)config;
                if (vendor == 0xFFFFU || vendor == 0U) continue;
                if (pci_quiesce_function(config) != 0) {
                    uint16_t device_id =
                        *(volatile uint16_t *)(config + 2U);
                    spin_unlock_irqrestore(&pci_config_lock, flags);
                    kprintf("aarch64 pci: quiesce failed at %lu:%lu.%lu %04x:%04x; PCI stays unavailable\n",
                            (uint64_t)bus, (uint64_t)device,
                            (uint64_t)function, (uint64_t)vendor,
                            (uint64_t)device_id);
                    return -1;
                }
                ++count;
            }
        }
        spin_unlock_irqrestore(&pci_config_lock, flags);
    }
    if (count_out) *count_out = count;
    return 0;
}

int pci_aarch64_init(const fdt_view_t *dtb) {
    fdt_pci_ecam_t candidate;
    fdt_gicv2_regs_t gic_candidate;
    uint32_t smmu_phandle = 0;
    if (dtb) (void)fdt_find_unique_smmuv3_phandle(dtb, &smmu_phandle);
    if (fdt_find_pci_host_ecam(dtb, &candidate) != 0 ||
        fdt_find_gicv2_regs(dtb, &gic_candidate) != 0 ||
        candidate.segment != 0U || (candidate.base & (PAGE_SIZE - 1ULL)) ||
        (candidate.size & (PAGE_SIZE - 1ULL)) ||
        !pmm_phys_range_is_device_mmio(candidate.base,
                                       candidate.size / PAGE_SIZE) ||
        mmio_protect_phys_range(candidate.base,
                                candidate.size / PAGE_SIZE) != 0)
        return -1;

    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    pci_ecam = candidate;
    pci_dtb_view = *dtb;
    pci_gic = gic_candidate;
    pci_smmu_phandle = smmu_phandle;
    for (uint32_t bus = 0; bus < 256U; ++bus)
        pci_ecam_bus_virtual[bus] = 0;
    pci_ecam_ready = 1;
    spin_unlock_irqrestore(&pci_config_lock, flags);
    uint32_t function_count = 0;
    if (pci_quiesce_all_functions(&function_count) != 0) {
        flags = spin_lock_irqsave(&pci_config_lock);
        pci_ecam_ready = 0;
        pci_smmu_phandle = 0;
        for (uint32_t bus = 0; bus < 256U; ++bus)
            pci_ecam_bus_virtual[bus] = 0;
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    if (pci_build_topology() != 0)
        kprintf("aarch64 pci: topology validation failed; DMA requester isolation unavailable\n");
    kprintf("aarch64 pci: quiesced %lu functions across buses %lu-%lu; ACPICA config access is read-only\n",
            (uint64_t)function_count, (uint64_t)pci_ecam.start_bus,
            (uint64_t)pci_ecam.end_bus);
    return 0;
}

int pci_aarch64_requester_smmu_stream_id(uint8_t bus, uint8_t device,
                                         uint8_t function,
                                         uint32_t *smmu_phandle,
                                         uint32_t *stream_id) {
    if (!smmu_phandle || !stream_id || device >= 32U || function >= 8U)
        return -1;
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    if (!pci_ecam_ready || bus < pci_ecam.start_bus ||
        bus > pci_ecam.end_bus) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    fdt_view_t dtb = pci_dtb_view;
    uint16_t segment = pci_ecam.segment;
    uint32_t active_smmu_phandle = pci_smmu_phandle;
    spin_unlock_irqrestore(&pci_config_lock, flags);

    uint16_t requester_id = (uint16_t)(((uint16_t)bus << 8) |
                                       ((uint16_t)device << 3) | function);
    uint32_t mapped_phandle = 0, mapped_stream_id = 0;
    if (!active_smmu_phandle ||
        fdt_pci_requester_smmu_stream_id(
            &dtb, segment, requester_id, &mapped_phandle,
            &mapped_stream_id) != 0 ||
        mapped_phandle != active_smmu_phandle)
        return -1;
    *smmu_phandle = mapped_phandle;
    *stream_id = mapped_stream_id;
    return 0;
}

int pci_segment_config_read(uint16_t segment, uint8_t bus, uint8_t device,
                            uint8_t function, uint16_t offset,
                            uint32_t width, uint32_t *value) {
    if (!value || segment != 0U || device >= 32U || function >= 8U ||
        (width != 8U && width != 16U && width != 32U))
        return -1;
    uint32_t bytes = width / 8U;
    if ((offset & (bytes - 1U)) || offset > 4096U - bytes) return -1;

    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    if (!pci_ecam_ready || bus < pci_ecam.start_bus ||
        bus > pci_ecam.end_bus) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }

    uint64_t bus_index = (uint64_t)bus - pci_ecam.start_bus;
    if (bus_index > (UINT64_MAX - pci_ecam.base) / PCI_ECAM_BUS_SIZE) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    uint64_t physical = pci_ecam.base + bus_index * PCI_ECAM_BUS_SIZE;
    if (physical > pci_ecam.base + pci_ecam.size - PCI_ECAM_BUS_SIZE ||
        !pmm_phys_range_is_device_mmio(physical,
                                       PCI_ECAM_BUS_SIZE / PAGE_SIZE)) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }

    uint64_t mapping = pci_ecam_bus_virtual[bus];
    if (!mapping) {
        mapping = vmm_map_mmio_try(physical, PCI_ECAM_BUS_SIZE);
        if (!mapping) {
            spin_unlock_irqrestore(&pci_config_lock, flags);
            return -1;
        }
        pci_ecam_bus_virtual[bus] = mapping;
    }

    uint64_t index = ((uint64_t)device << 15) |
                     ((uint64_t)function << 12) | offset;
    if (index > PCI_ECAM_BUS_SIZE - bytes) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    volatile uint8_t *config = (volatile uint8_t *)(mapping + index);
    if (width == 8U) *value = *config;
    else if (width == 16U)
        *value = *(volatile uint16_t *)config;
    else
        *value = *(volatile uint32_t *)config;

    spin_unlock_irqrestore(&pci_config_lock, flags);
    return 0;
}

static volatile uint8_t *pci_function_config_locked(uint8_t bus,
                                                    uint8_t device,
                                                    uint8_t function) {
    uint64_t mapping = pci_ecam_bus_locked(bus);
    if (!mapping) return 0;
    return (volatile uint8_t *)(mapping + ((uint64_t)device << 15) +
                                ((uint64_t)function << 12));
}

static int pci_function_info_locked(volatile uint8_t *config,
                                    uint32_t *identity,
                                    uint32_t *class_register,
                                    uint8_t *header_type) {
    if (!config) return -1;
    uint32_t id = *(volatile uint32_t *)(config + 0x00U);
    if (id == UINT32_MAX || (uint16_t)id == 0U ||
        (uint16_t)id == UINT16_MAX) return -1;
    if (identity) *identity = id;
    if (class_register)
        *class_register = *(volatile uint32_t *)(config + 0x08U);
    if (header_type) *header_type = config[0x0EU] & 0x7FU;
    return 0;
}

static int pci_build_topology(void) {
    uint8_t root_bus, first_bus, last_bus;
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    if (!pci_ecam_ready) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    root_bus = pci_ecam.start_bus;
    first_bus = pci_ecam.start_bus;
    last_bus = pci_ecam.end_bus;
    memset(pci_bus_parent_valid, 0, sizeof(pci_bus_parent_valid));
    memset(pci_bus_subordinate, 0, sizeof(pci_bus_subordinate));
    memset(pci_reachable_buses, 0, sizeof(pci_reachable_buses));
    pci_topology_valid = 0;
    spin_unlock_irqrestore(&pci_config_lock, flags);

    uint8_t buses[256];
    uint8_t visited[256] = {0};
    uint8_t queued[256] = {0};
    uint16_t head = 0U, tail = 0U;
    buses[tail++] = root_bus;
    queued[root_bus] = 1U;
    pci_bus_subordinate[root_bus] = last_bus;

    while (head < tail) {
        uint8_t bus = buses[head++];
        if (visited[bus]) continue;
        visited[bus] = 1U;
        pci_reachable_buses[bus] = 1U;

        flags = spin_lock_irqsave(&pci_config_lock);
        uint64_t mapping = pci_ecam_bus_locked(bus);
        if (!mapping) {
            spin_unlock_irqrestore(&pci_config_lock, flags);
            goto topology_fail;
        }
        for (uint8_t device = 0U; device < 32U; ++device) {
            volatile uint8_t *function0 = (volatile uint8_t *)(mapping +
                ((uint64_t)device << 15));
            for (uint8_t function = 0U; function < 8U; ++function) {
                volatile uint8_t *config = function0 +
                    ((uint64_t)function << 12);
                uint32_t class_register;
                uint8_t header;
                if (pci_function_info_locked(config, 0,
                                             &class_register, &header) != 0)
                    continue;
                if (header != 1U ||
                    ((class_register >> 16) & 0xFFFFU) != 0x0604U)
                    continue;

                uint32_t bus_numbers =
                    *(volatile uint32_t *)(config + 0x18U);
                uint8_t primary = (uint8_t)bus_numbers;
                uint8_t secondary = (uint8_t)(bus_numbers >> 8);
                uint8_t subordinate = (uint8_t)(bus_numbers >> 16);
                if (!secondary && !subordinate) continue;
                if (primary != bus || secondary == bus ||
                    secondary == root_bus ||
                    secondary < first_bus || secondary > last_bus ||
                    subordinate < secondary || subordinate > last_bus ||
                    (bus != root_bus &&
                     (!pci_bus_parent_valid[bus] ||
                      subordinate > pci_bus_subordinate[bus])) ||
                    pci_bus_parent_valid[secondary]) {
                    spin_unlock_irqrestore(&pci_config_lock, flags);
                    goto topology_fail;
                }
                for (uint16_t child = first_bus; child <= last_bus; ++child) {
                    if (!pci_bus_parent_valid[child] ||
                        pci_bus_parent_bridge[child].bus != bus) continue;
                    uint8_t prior_subordinate = pci_bus_subordinate[child];
                    if (secondary <= prior_subordinate &&
                        child <= subordinate) {
                        spin_unlock_irqrestore(&pci_config_lock, flags);
                        goto topology_fail;
                    }
                }
                pci_bus_parent_bridge[secondary] =
                    (aarch64_pci_bridge_ref_t){
                        .bus = bus, .device = device, .function = function,
                    };
                pci_bus_subordinate[secondary] = subordinate;
                pci_bus_parent_valid[secondary] = 1U;
                if (!queued[secondary]) {
                    if (tail >= 256U) {
                        spin_unlock_irqrestore(&pci_config_lock, flags);
                        goto topology_fail;
                    }
                    buses[tail++] = secondary;
                    queued[secondary] = 1U;
                }
            }
        }
        spin_unlock_irqrestore(&pci_config_lock, flags);
    }

    pci_topology_valid = 1;
    return 0;

topology_fail:
    memset(pci_bus_parent_valid, 0, sizeof(pci_bus_parent_valid));
    memset(pci_bus_subordinate, 0, sizeof(pci_bus_subordinate));
    memset(pci_reachable_buses, 0, sizeof(pci_reachable_buses));
    pci_topology_valid = 0;
    return -1;
}

static int pci_enable_bridge_acs(uint8_t bus, uint8_t device,
                                uint8_t function) {
    if (device >= 32U || function >= 8U) return 0;
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    volatile uint8_t *config = pci_function_config_locked(bus, device,
                                                          function);
    uint32_t class_register;
    uint8_t header_type;
    if (pci_function_info_locked(config, 0, &class_register,
                                 &header_type) != 0 ||
        header_type != 1U ||
        ((class_register >> 16) & 0xFFFFU) != 0x0604U) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return 0;
    }

    uint8_t visited[128] = {0};
    uint16_t offset = 0x100U;
    int ready = 0;
    for (uint32_t count = 0U; count < 960U; ++count) {
        if (offset < 0x100U || offset > 0xFFCU || (offset & 3U)) break;
        uint32_t index = offset >> 2;
        uint8_t bit = (uint8_t)(1U << (index & 7U));
        if (visited[index >> 3] & bit) break;
        visited[index >> 3] |= bit;

        uint32_t header = *(volatile uint32_t *)(config + offset);
        if (header == 0U || header == UINT32_MAX) break;
        if ((header & 0xFFFFU) == PCI_EXT_CAP_ACS) {
            if (offset > 0xFF8U) break;
            volatile uint32_t *acs_register =
                (volatile uint32_t *)(config + offset + 4U);
            uint32_t acs = *acs_register;
            if (((acs & 0xFFFFU) & PCI_ACS_REQUIRED) != PCI_ACS_REQUIRED)
                break;
            uint16_t control = (uint16_t)(acs >> 16);
            uint16_t enabled = control | PCI_ACS_REQUIRED;
            if (enabled != control) {
                *acs_register = (acs & 0xFFFFU) |
                                ((uint32_t)enabled << 16);
                __asm__ volatile("dsb sy" ::: "memory");
                acs = *acs_register;
            }
            ready = (((acs >> 16) & PCI_ACS_REQUIRED) == PCI_ACS_REQUIRED);
            break;
        }
        uint16_t next = (uint16_t)((header >> 20) & 0x0FFFU);
        if (!next) break;
        offset = next;
    }
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return ready;
}

int pci_aarch64_requester_dma_isolation_ready(uint8_t bus, uint8_t device,
                                               uint8_t function) {
    if (device >= 32U || function >= 8U || !pci_topology_valid ||
        !pci_reachable_buses[bus] ||
        bus == pci_ecam.start_bus) {
        kprintf("aarch64 pci: DMA requester %u:%u.%u is not behind an enumerated bridge\n",
                bus, device, function);
        return 0;
    }

    uint8_t header_type;
    if (pci_aarch64_function_info(bus, device, function, 0, 0,
                                  &header_type) != 0 ||
        header_type != 0U)
        return 0;
    uint32_t phandle, stream_id;
    if (pci_aarch64_requester_smmu_stream_id(
            bus, device, function, &phandle, &stream_id) != 0 ||
        phandle != pci_smmu_phandle) {
        kprintf("aarch64 pci: DMA requester %u:%u.%u has no unique active SMMU StreamID\n",
                bus, device, function);
        return 0;
    }
    (void)stream_id;

    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    volatile uint8_t *config = pci_function_config_locked(bus, device,
                                                          function);
    int dma_extensions_disabled = config &&
        pci_quiesce_extended_dma_features(config) == 0;
    spin_unlock_irqrestore(&pci_config_lock, flags);
    if (!dma_extensions_disabled) {
        kprintf("aarch64 pci: DMA requester %u:%u.%u has ATS/PRI/PASID enabled or unreadable\n",
                bus, device, function);
        return 0;
    }

    uint8_t root_bus = pci_ecam.start_bus;
    uint8_t child_bus = bus;
    uint8_t required_subordinate = bus;
    uint8_t visited[32] = {0};
    for (uint32_t depth = 0U; depth < 255U && child_bus != root_bus;
         ++depth) {
        uint8_t byte = child_bus >> 3;
        uint8_t bit = (uint8_t)(1U << (child_bus & 7U));
        if ((visited[byte] & bit) || !pci_bus_parent_valid[child_bus])
            return 0;
        visited[byte] |= bit;

        aarch64_pci_bridge_ref_t parent =
            pci_bus_parent_bridge[child_bus];
        uint32_t parent_identity, parent_class;
        uint8_t parent_header;
        uint32_t bus_numbers;
        flags = spin_lock_irqsave(&pci_config_lock);
        volatile uint8_t *parent_config = pci_function_config_locked(
            parent.bus, parent.device, parent.function);
        int parent_valid =
            pci_function_info_locked(parent_config, &parent_identity,
                                     &parent_class, &parent_header) == 0;
        bus_numbers = parent_valid
            ? *(volatile uint32_t *)(parent_config + 0x18U) : 0U;
        spin_unlock_irqrestore(&pci_config_lock, flags);

        uint8_t primary = (uint8_t)bus_numbers;
        uint8_t secondary = (uint8_t)(bus_numbers >> 8);
        uint8_t subordinate = (uint8_t)(bus_numbers >> 16);
        if (!parent_valid || (uint16_t)parent_identity == 0U ||
            (uint16_t)parent_identity == UINT16_MAX ||
            parent_header != 1U ||
            ((parent_class >> 16) & 0xFFFFU) != 0x0604U ||
            primary != parent.bus || secondary != child_bus ||
            subordinate != pci_bus_subordinate[child_bus] ||
            subordinate < secondary ||
            subordinate < required_subordinate) {
            kprintf("aarch64 pci: DMA requester %u:%u.%u has an invalid upstream bridge at %u:%u.%u\n",
                    bus, device, function, parent.bus, parent.device,
                    parent.function);
            return 0;
        }
        if (!pci_enable_bridge_acs(parent.bus, parent.device,
                                   parent.function)) {
            kprintf("aarch64 pci: DMA requester %u:%u.%u upstream bridge %u:%u.%u lacks ACS isolation\n",
                    bus, device, function, parent.bus, parent.device,
                    parent.function);
            return 0;
        }
        required_subordinate = subordinate;
        child_bus = parent.bus;
    }
    return child_bus == root_bus;
}

int pci_aarch64_function_info(uint8_t bus, uint8_t device, uint8_t function,
                              uint32_t *identity, uint32_t *class_register,
                              uint8_t *header_type) {
    if (device >= 32U || function >= 8U) return -1;
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    volatile uint8_t *config = pci_function_config_locked(bus, device,
                                                          function);
    int rc = pci_function_info_locked(config, identity, class_register,
                                      header_type);
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return rc;
}

int pci_aarch64_intx_irq(uint8_t bus, uint8_t device, uint8_t function,
                         uint32_t *irq_line) {
    if (!irq_line || device >= 32U || function >= 8U) return -1;
    uint8_t root_bus, root_device = device, root_function = function;
    uint8_t pin;
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    if (!pci_ecam_ready || !pci_topology_valid ||
        !pci_reachable_buses[bus] || bus < pci_ecam.start_bus ||
        bus > pci_ecam.end_bus) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    root_bus = pci_ecam.start_bus;
    volatile uint8_t *config = pci_function_config_locked(bus, device,
                                                          function);
    uint8_t header;
    if (pci_function_info_locked(config, 0, 0, &header) != 0 || header != 0U) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    pin = config[0x3DU];
    if (!pin || pin > 4U) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    uint8_t child_bus = bus;
    for (uint32_t depth = 0; child_bus != root_bus; ++depth) {
        if (depth >= 255U || !pci_bus_parent_valid[child_bus]) {
            spin_unlock_irqrestore(&pci_config_lock, flags);
            return -1;
        }
        aarch64_pci_bridge_ref_t parent = pci_bus_parent_bridge[child_bus];
        volatile uint8_t *bridge = pci_function_config_locked(
            parent.bus, parent.device, parent.function);
        uint32_t class_register, bus_numbers;
        uint8_t bridge_header;
        if (pci_function_info_locked(bridge, 0, &class_register,
                                     &bridge_header) != 0 ||
            bridge_header != 1U ||
            ((class_register >> 8U) & 0xFFFFFFU) != 0x060400U) {
            spin_unlock_irqrestore(&pci_config_lock, flags);
            return -1;
        }
        bus_numbers = *(volatile uint32_t *)(bridge + 0x18U);
        if ((uint8_t)bus_numbers != parent.bus ||
            (uint8_t)(bus_numbers >> 8U) != child_bus ||
            (uint8_t)(bus_numbers >> 16U) !=
                pci_bus_subordinate[child_bus]) {
            spin_unlock_irqrestore(&pci_config_lock, flags);
            return -1;
        }
        pin = (uint8_t)(((pin - 1U + root_device) % 4U) + 1U);
        child_bus = parent.bus;
        root_device = parent.device;
        root_function = parent.function;
    }
    fdt_view_t dtb = pci_dtb_view;
    fdt_gicv2_regs_t gic = pci_gic;
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return fdt_pci_intx_irq(&dtb, &gic, root_bus, root_device,
                            root_function, pin, irq_line);
}

int pci_aarch64_set_intx_enabled(uint8_t bus, uint8_t device,
                                 uint8_t function, uint32_t expected_identity,
                                 uint32_t expected_class, int enabled) {
    if (device >= 32U || function >= 8U ||
        (enabled != 0 && enabled != 1)) return -1;
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    volatile uint8_t *config = pci_function_config_locked(bus, device,
                                                          function);
    uint32_t identity, class_register;
    uint8_t header;
    if (pci_function_info_locked(config, &identity, &class_register,
                                 &header) != 0 ||
        identity != expected_identity || class_register != expected_class ||
        header != 0U || config[0x3DU] < 1U || config[0x3DU] > 4U) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    volatile uint16_t *command = (volatile uint16_t *)(config + 0x04U);
    uint16_t updated = *command;
    if (enabled) updated &= (uint16_t)~(1U << 10);
    else updated |= (uint16_t)(1U << 10);
    *command = updated;
    __asm__ volatile("dsb sy" ::: "memory");
    int rc = *command == updated &&
        *(volatile uint32_t *)(config + 0x00U) == expected_identity &&
        *(volatile uint32_t *)(config + 0x08U) == expected_class ? 0 : -1;
    if (rc != 0) {
        *command |= (uint16_t)(1U << 10);
        __asm__ volatile("dsb sy" ::: "memory");
    }
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return rc;
}

int pci_aarch64_find_unique_match(uint16_t vendor_id, uint16_t device_id,
                                  uint32_t class_code, uint8_t *bus_out,
                                  uint8_t *device_out,
                                  uint8_t *function_out) {
    if (!bus_out || !device_out || !function_out ||
        (vendor_id == UINT16_MAX && device_id == UINT16_MAX &&
         class_code == UINT32_MAX)) return -1;
    uint16_t first_bus, last_bus;
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    if (!pci_ecam_ready || !pci_topology_valid) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    first_bus = pci_ecam.start_bus;
    last_bus = pci_ecam.end_bus;
    spin_unlock_irqrestore(&pci_config_lock, flags);

    int found = 0;
    uint8_t found_bus = 0, found_device = 0, found_function = 0;
    for (uint16_t bus = first_bus; bus <= last_bus; ++bus) {
        flags = spin_lock_irqsave(&pci_config_lock);
        if (!pci_topology_valid || !pci_reachable_buses[bus]) {
            spin_unlock_irqrestore(&pci_config_lock, flags);
            continue;
        }
        uint64_t mapping = pci_ecam_bus_locked((uint8_t)bus);
        if (!mapping) {
            spin_unlock_irqrestore(&pci_config_lock, flags);
            return -1;
        }
        for (uint8_t device = 0; device < 32U; ++device) {
            volatile uint8_t *function0 = (volatile uint8_t *)(mapping +
                ((uint64_t)device << 15));
            for (uint8_t function = 0; function < 8U; ++function) {
                volatile uint8_t *config = function0 +
                    ((uint64_t)function << 12);
                uint32_t id;
                uint32_t class_register;
                uint8_t header;
                if (pci_function_info_locked(config, &id, &class_register,
                                             &header) != 0 || header != 0U)
                    continue;
                uint16_t vendor = (uint16_t)id;
                uint16_t product = (uint16_t)(id >> 16);
                if ((vendor_id != UINT16_MAX && vendor != vendor_id) ||
                    (device_id != UINT16_MAX && product != device_id) ||
                    (class_code != UINT32_MAX &&
                     (class_register >> 8) != class_code)) continue;
                if (found) {
                    spin_unlock_irqrestore(&pci_config_lock, flags);
                    return -1;
                }
                found = 1;
                found_bus = (uint8_t)bus;
                found_device = device;
                found_function = function;
            }
        }
        spin_unlock_irqrestore(&pci_config_lock, flags);
    }
    if (!found) return -1;
    *bus_out = found_bus;
    *device_out = found_device;
    *function_out = found_function;
    return 0;
}

int pci_aarch64_find_unique_subsystem_match(
    uint16_t vendor_id, uint16_t device_id, uint16_t subsystem_vendor_id,
    uint16_t subsystem_device_id, uint8_t *bus_out, uint8_t *device_out,
    uint8_t *function_out) {
    if (!bus_out || !device_out || !function_out || vendor_id == 0U ||
        vendor_id == UINT16_MAX || device_id == UINT16_MAX ||
        subsystem_vendor_id == 0U || subsystem_vendor_id == UINT16_MAX ||
        subsystem_device_id == UINT16_MAX) return -1;

    uint16_t first_bus, last_bus;
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    if (!pci_ecam_ready || !pci_topology_valid) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    first_bus = pci_ecam.start_bus;
    last_bus = pci_ecam.end_bus;
    spin_unlock_irqrestore(&pci_config_lock, flags);

    int found = 0;
    uint8_t found_bus = 0, found_device = 0, found_function = 0;
    for (uint16_t bus = first_bus; bus <= last_bus; ++bus) {
        flags = spin_lock_irqsave(&pci_config_lock);
        if (!pci_topology_valid || !pci_reachable_buses[bus]) {
            spin_unlock_irqrestore(&pci_config_lock, flags);
            continue;
        }
        uint64_t mapping = pci_ecam_bus_locked((uint8_t)bus);
        if (!mapping) {
            spin_unlock_irqrestore(&pci_config_lock, flags);
            return -1;
        }
        for (uint8_t device = 0; device < 32U; ++device) {
            volatile uint8_t *function0 = (volatile uint8_t *)(mapping +
                ((uint64_t)device << 15));
            for (uint8_t function = 0; function < 8U; ++function) {
                volatile uint8_t *config = function0 +
                    ((uint64_t)function << 12);
                uint32_t id, class_register, subsystem;
                uint8_t header;
                if (pci_function_info_locked(config, &id, &class_register,
                                             &header) != 0 || header != 0U)
                    continue;
                (void)class_register;
                if ((uint16_t)id != vendor_id ||
                    (uint16_t)(id >> 16) != device_id) continue;
                subsystem = *(volatile uint32_t *)(config + 0x2CU);
                if ((uint16_t)subsystem != subsystem_vendor_id ||
                    (uint16_t)(subsystem >> 16) != subsystem_device_id)
                    continue;
                if (found) {
                    spin_unlock_irqrestore(&pci_config_lock, flags);
                    return -1;
                }
                found = 1;
                found_bus = (uint8_t)bus;
                found_device = device;
                found_function = function;
            }
        }
        spin_unlock_irqrestore(&pci_config_lock, flags);
    }
    if (!found) return -1;
    *bus_out = found_bus;
    *device_out = found_device;
    *function_out = found_function;
    return 0;
}

int pci_aarch64_bar_info(uint8_t bus, uint8_t device, uint8_t function,
                         uint8_t bar, uint64_t *base_out, uint64_t *size_out,
                         uint32_t *flags_out) {
    if (device >= 32U || function >= 8U || bar >= 6U || !base_out ||
        !size_out || !flags_out) return -1;
    *base_out = 0;
    *size_out = 0;
    *flags_out = 0;
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    volatile uint8_t *config = pci_function_config_locked(bus, device,
                                                          function);
    uint32_t identity;
    uint32_t class_register;
    uint8_t header;
    if (pci_function_info_locked(config, &identity, &class_register,
                                 &header) != 0 ||
        (header != 0U && header != 1U)) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    uint32_t bar_count = header == 0U ? 6U : 2U;
    if (bar >= bar_count) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    uint16_t *command = (uint16_t *)(config + 0x04U);
    uint16_t original_command = *command;
    if (original_command & (1U << 2)) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    uint8_t offset = (uint8_t)(0x10U + bar * 4U);
    uint32_t low_original = *(volatile uint32_t *)(config + offset);
    if (bar > 0U) {
        uint32_t previous = *(volatile uint32_t *)(config + offset - 4U);
        if (!(previous & 1U) && (((previous >> 1) & 3U) == 2U)) {
            spin_unlock_irqrestore(&pci_config_lock, flags);
            return 0;
        }
    }
    uint32_t type = (low_original >> 1) & 3U;
    int is_io = (low_original & 1U) != 0;
    int is_64 = !is_io && type == 2U;
    if ((!is_io && (type == 1U || type == 3U)) ||
        (is_io && (low_original & 2U)) ||
        (is_64 && bar + 1U >= bar_count)) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    uint32_t high_original = is_64
        ? *(volatile uint32_t *)(config + offset + 4U) : 0U;
    *command = (uint16_t)(original_command & (uint16_t)~3U);
    __asm__ volatile("dsb sy" ::: "memory");
    if ((*command & 3U) != 0U || (*command & (1U << 2))) {
        *command = original_command;
        __asm__ volatile("dsb sy" ::: "memory");
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }

    *(volatile uint32_t *)(config + offset) = UINT32_MAX;
    if (is_64) *(volatile uint32_t *)(config + offset + 4U) = UINT32_MAX;
    __asm__ volatile("dsb sy" ::: "memory");
    uint32_t low_mask = *(volatile uint32_t *)(config + offset);
    uint32_t high_mask = is_64
        ? *(volatile uint32_t *)(config + offset + 4U) : 0U;
    if (is_64) *(volatile uint32_t *)(config + offset + 4U) = high_original;
    *(volatile uint32_t *)(config + offset) = low_original;
    __asm__ volatile("dsb sy" ::: "memory");
    int restored = *(volatile uint32_t *)(config + offset) == low_original &&
        (!is_64 || *(volatile uint32_t *)(config + offset + 4U) ==
                       high_original);
    *command = original_command;
    __asm__ volatile("dsb sy" ::: "memory");
    restored = restored && *command == original_command &&
        *(volatile uint32_t *)(config + 0x00U) == identity &&
        *(volatile uint32_t *)(config + 0x08U) == class_register &&
        (config[0x0EU] & 0x7FU) == header;
    if (!restored) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }

    if (!low_original && !low_mask &&
        (!is_64 || (!high_original && !high_mask))) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return 0;
    }
    uint64_t base;
    uint64_t size;
    if (is_io) {
        uint32_t mask = low_mask & ~3U;
        base = low_original & ~3U;
        size = ((~(uint64_t)mask) & UINT32_MAX) + 1U;
    } else if (is_64) {
        uint64_t mask = ((uint64_t)high_mask << 32) |
                        (uint64_t)(low_mask & ~0xFU);
        base = ((uint64_t)high_original << 32) | (low_original & ~0xFU);
        size = ~mask + 1U;
    } else {
        uint32_t mask = low_mask & ~0xFU;
        base = low_original & ~0xFU;
        size = ((~(uint64_t)mask) & UINT32_MAX) + 1U;
    }
    if (!size || (size & (size - 1U)) || base > UINT64_MAX - size) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    uint32_t bar_flags = AARCH64_PCI_BAR_PRESENT;
    if (is_io) bar_flags |= AARCH64_PCI_BAR_IO;
    if (!is_io && (low_original & 8U))
        bar_flags |= AARCH64_PCI_BAR_PREFETCHABLE;
    if (is_64) bar_flags |= AARCH64_PCI_BAR_64BIT;
    spin_unlock_irqrestore(&pci_config_lock, flags);
    *base_out = base;
    *size_out = size;
    *flags_out = bar_flags;
    return 0;
}

int pci_aarch64_bar_assignment_matches(uint8_t bus, uint8_t device,
                                       uint8_t function, uint8_t bar,
                                       uint32_t expected_identity,
                                       uint64_t expected_base,
                                       uint32_t expected_flags) {
    if (device >= 32U || function >= 8U || bar >= 6U ||
        (expected_flags & ~(AARCH64_PCI_BAR_PRESENT | AARCH64_PCI_BAR_IO |
                            AARCH64_PCI_BAR_PREFETCHABLE |
                            AARCH64_PCI_BAR_64BIT))) return 0;
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    volatile uint8_t *config = pci_function_config_locked(bus, device,
                                                          function);
    uint32_t identity;
    uint8_t header;
    if (pci_function_info_locked(config, &identity, 0, &header) != 0 ||
        identity != expected_identity ||
        (header != 0U && header != 1U) ||
        bar >= (header == 0U ? 6U : 2U)) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return 0;
    }
    uint32_t offset = 0x10U + (uint32_t)bar * 4U;
    uint32_t low = *(volatile uint32_t *)(config + offset);
    if (bar > 0U) {
        uint32_t previous = *(volatile uint32_t *)(config + offset - 4U);
        if (!(previous & 1U) && (((previous >> 1) & 3U) == 2U)) {
            int matches_upper = expected_base == 0U && expected_flags == 0U;
            spin_unlock_irqrestore(&pci_config_lock, flags);
            return matches_upper;
        }
    }
    if (!(expected_flags & AARCH64_PCI_BAR_PRESENT)) {
        int absent = low == 0U && expected_base == 0U && expected_flags == 0U;
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return absent;
    }
    uint32_t live_flags = AARCH64_PCI_BAR_PRESENT;
    uint64_t live_base;
    if (low & 1U) {
        live_flags |= AARCH64_PCI_BAR_IO;
        live_base = low & ~3U;
    } else {
        uint32_t type = (low >> 1) & 3U;
        if (type == 1U || type == 3U) {
            spin_unlock_irqrestore(&pci_config_lock, flags);
            return 0;
        }
        if (type == 2U && bar + 1U >= (header == 0U ? 6U : 2U)) {
            spin_unlock_irqrestore(&pci_config_lock, flags);
            return 0;
        }
        live_base = low & ~0xFU;
        if (low & 8U) live_flags |= AARCH64_PCI_BAR_PREFETCHABLE;
        if (type == 2U) {
            live_flags |= AARCH64_PCI_BAR_64BIT;
            live_base |= (uint64_t)*(volatile uint32_t *)(config + offset + 4U)
                         << 32;
        }
    }
    int matches = live_base == expected_base && live_flags == expected_flags;
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return matches;
}

int pci_aarch64_quiesce_requester(uint8_t bus, uint8_t device,
                                 uint8_t function) {
    if (device >= 32U || function >= 8U) return -1;
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    volatile uint8_t *config = pci_function_config_locked(bus, device,
                                                          function);
    if (pci_function_info_locked(config, 0, 0, 0) != 0 ||
        pci_quiesce_function(config) != 0) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    volatile uint16_t *command = (volatile uint16_t *)(config + 0x04U);
    uint16_t value = *command;
    value = (uint16_t)((value & (uint16_t)~7U) | (1U << 10));
    *command = value;
    __asm__ volatile("dsb sy" ::: "memory");
    uint16_t actual = *command;
    int rc = ((actual & 7U) == 0U && (actual & (1U << 10))) ? 0 : -1;
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return rc;
}

int pci_aarch64_disable_bus_master(uint8_t bus, uint8_t device,
                                   uint8_t function, uint32_t expected_id,
                                   uint32_t expected_class) {
    if (device >= 32U || function >= 8U) return -1;
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    volatile uint8_t *config = pci_function_config_locked(bus, device,
                                                          function);
    uint32_t identity, class_register;
    uint8_t header;
    if (pci_function_info_locked(config, &identity, &class_register,
                                 &header) != 0 ||
        identity != expected_id || class_register != expected_class ||
        header != 0U) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    volatile uint16_t *command = (volatile uint16_t *)(config + 0x04U);
    *command = (uint16_t)(*command & (uint16_t)~(1U << 2));
    __asm__ volatile("dsb sy" ::: "memory");
    int rc = !(*command & (1U << 2)) &&
        *(volatile uint32_t *)(config + 0x00U) == expected_id &&
        *(volatile uint32_t *)(config + 0x08U) == expected_class ? 0 : -1;
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return rc;
}

int pci_aarch64_enable_bus_master(uint8_t bus, uint8_t device,
                                  uint8_t function, uint32_t expected_id,
                                  uint32_t expected_class) {
    if (device >= 32U || function >= 8U ||
        !pci_aarch64_requester_dma_isolation_ready(bus, device, function))
        return -1;
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    volatile uint8_t *config = pci_function_config_locked(bus, device,
                                                          function);
    uint32_t identity, class_register;
    uint8_t header;
    if (pci_function_info_locked(config, &identity, &class_register,
                                 &header) != 0 || identity != expected_id ||
        class_register != expected_class || header != 0U) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    volatile uint16_t *command = (volatile uint16_t *)(config + 0x04U);
    *command = (uint16_t)(*command | (1U << 2));
    __asm__ volatile("dsb sy" ::: "memory");
    int rc = (*command & (1U << 2)) &&
        *(volatile uint32_t *)(config + 0x00U) == expected_id &&
        *(volatile uint32_t *)(config + 0x08U) == expected_class ? 0 : -1;
    if (rc != 0) {
        *command = (uint16_t)(*command & (uint16_t)~(1U << 2));
        __asm__ volatile("dsb sy" ::: "memory");
    }
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return rc;
}

int pci_aarch64_command_update(uint8_t bus, uint8_t device,
                               uint8_t function, uint32_t expected_identity,
                               uint32_t expected_class, uint16_t set,
                               uint16_t clear) {
    const uint16_t allowed = (1U << 1) | (1U << 10);
    if (device >= 32U || function >= 8U || ((set | clear) & ~allowed) ||
        (set & clear) || (clear & (1U << 10))) return -1;
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    volatile uint8_t *config = pci_function_config_locked(bus, device,
                                                          function);
    uint32_t identity;
    uint32_t class_register;
    uint8_t header;
    if (pci_function_info_locked(config, &identity, &class_register,
                                 &header) != 0 ||
        identity != expected_identity || class_register != expected_class ||
        header != 0U) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    volatile uint16_t *command = (volatile uint16_t *)(config + 0x04U);
    uint16_t updated = (uint16_t)((*command | set) & (uint16_t)~clear);
    if (updated & (1U << 2)) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -1;
    }
    *command = updated;
    __asm__ volatile("dsb sy" ::: "memory");
    uint16_t actual = *command;
    int rc = (actual == updated && !(actual & (1U << 2)) &&
              *(volatile uint32_t *)(config + 0x00U) == expected_identity &&
              *(volatile uint32_t *)(config + 0x08U) == expected_class) ? 0 : -1;
    if (rc != 0) {
        *command = (uint16_t)(actual & (uint16_t)~(1U << 2));
        __asm__ volatile("dsb sy" ::: "memory");
    }
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return rc;
}

int pci_aarch64_mwi_update(uint8_t bus, uint8_t device, uint8_t function,
                           uint32_t expected_identity,
                           uint32_t expected_class, int enable) {
    const uint16_t mwi = 1U << 4;
    if (device >= 32U || function >= 8U ||
        (enable != 0 && enable != 1)) return -22;
    uint32_t host_dwords = 0U;
    if (enable) {
        uint64_t ctr;
        __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
        uint32_t dminline = (uint32_t)((ctr >> 16) & 0xFU);
        if (dminline < 2U || dminline > 7U) return -95;
        host_dwords = 1U << dminline;
    }
    uint64_t flags = spin_lock_irqsave(&pci_config_lock);
    volatile uint8_t *config = pci_function_config_locked(bus, device,
                                                          function);
    uint32_t identity;
    uint32_t class_register;
    uint8_t header;
    if (pci_function_info_locked(config, &identity, &class_register,
                                 &header) != 0 ||
        identity != expected_identity || class_register != expected_class ||
        header != 0U) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -19;
    }
    if (enable) {
        if (header != 0U) {
            spin_unlock_irqrestore(&pci_config_lock, flags);
            return -95;
        }
        uint16_t status = *(volatile uint16_t *)(config + 0x06U);
        if (status & (1U << 4)) {
            uint8_t pointer = config[0x34U] & 0xFCU;
            uint64_t visited = 0U;
            uint32_t count = 0U;
            while (pointer && count < 48U) {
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
                uint16_t capability =
                    *(volatile uint16_t *)(config + pointer);
                if ((capability & 0xFFU) == 0x10U) {
                    spin_unlock_irqrestore(&pci_config_lock, flags);
                    return -95;
                }
                pointer = (uint8_t)((capability >> 8) & 0xFCU);
                count++;
            }
            if (pointer) {
                spin_unlock_irqrestore(&pci_config_lock, flags);
                return -22;
            }
        }
        uint8_t cacheline = config[0x0CU];
        if (cacheline < host_dwords || (cacheline % host_dwords) != 0U) {
            config[0x0CU] = (uint8_t)host_dwords;
            __asm__ volatile("dsb sy" ::: "memory");
            cacheline = config[0x0CU];
            if (*(volatile uint32_t *)(config + 0x00U) !=
                    expected_identity ||
                *(volatile uint32_t *)(config + 0x08U) != expected_class) {
                spin_unlock_irqrestore(&pci_config_lock, flags);
                return -19;
            }
            if (cacheline != (uint8_t)host_dwords) {
                spin_unlock_irqrestore(&pci_config_lock, flags);
                return -22;
            }
        }
    }
    volatile uint16_t *command = (volatile uint16_t *)(config + 0x04U);
    uint16_t before = *command;
    uint16_t updated = enable ? (uint16_t)(before | mwi)
                              : (uint16_t)(before & (uint16_t)~mwi);
    *command = updated;
    __asm__ volatile("dsb sy" ::: "memory");
    uint16_t actual = *command;
    int rc = actual == updated &&
        *(volatile uint32_t *)(config + 0x00U) == expected_identity &&
        *(volatile uint32_t *)(config + 0x08U) == expected_class ? 0 : -1;
    if (rc != 0 && (actual & mwi)) {
        *command = (uint16_t)(actual & (uint16_t)~mwi);
        __asm__ volatile("dsb sy" ::: "memory");
    }
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return rc == 0 ? 0 : -5;
}

int pci_aarch64_pcix_mmrbc_update(uint8_t bus, uint8_t device,
                                  uint8_t function, uint32_t expected_identity,
                                  uint32_t expected_class,
                                  uint32_t requested_bytes) {
    uint32_t requested_code = 0U;
    if (device >= 32U || function >= 8U) return -22;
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
    volatile uint8_t *config = pci_function_config_locked(bus, device,
                                                          function);
    uint32_t identity, class_register;
    uint8_t header_type;
    if (pci_function_info_locked(config, &identity, &class_register,
                                 &header_type) != 0 ||
        identity != expected_identity || class_register != expected_class) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -19;
    }
    if (header_type != 0U) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -95;
    }
    if (!(*(volatile uint16_t *)(config + 0x06U) & (1U << 4))) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -22;
    }
    uint8_t pointer = config[0x34U] & 0xFCU;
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
        uint16_t capability = *(volatile uint16_t *)(config + pointer);
        if ((capability & 0xFFU) == 0x07U) {
            if (pointer > 0xF8U) {
                spin_unlock_irqrestore(&pci_config_lock, flags);
                return -22;
            }
            capability_position = pointer;
            break;
        }
        pointer = (uint8_t)((capability >> 8) & 0xFCU);
    }
    if (!capability_position) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -22;
    }
    uint32_t status = *(volatile uint32_t *)(config + capability_position + 4U);
    volatile uint16_t *command =
        (volatile uint16_t *)(config + capability_position + 2U);
    uint32_t maximum_code = (status >> 21) & 3U;
    uint32_t current_code = (*command >> 2) & 3U;
    if (!requested_bytes) {
        int result = (int)(512U << current_code);
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return result;
    }
    if (requested_code > maximum_code) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -7;
    }
    if (requested_code > current_code) {
        spin_unlock_irqrestore(&pci_config_lock, flags);
        return -5;
    }
    if (requested_code != current_code) {
        uint16_t old = *command;
        uint16_t updated = (uint16_t)((old & (uint16_t)~0x000CU) |
                                      (uint16_t)(requested_code << 2));
        *command = updated;
        __asm__ volatile("dsb sy" ::: "memory");
        uint16_t actual = *command;
        if ((actual & 0x000CU) != (updated & 0x000CU) ||
            *(volatile uint32_t *)(config + 0x00U) != expected_identity ||
            *(volatile uint32_t *)(config + 0x08U) != expected_class) {
            spin_unlock_irqrestore(&pci_config_lock, flags);
            return -5;
        }
    }
    spin_unlock_irqrestore(&pci_config_lock, flags);
    return 0;
}
