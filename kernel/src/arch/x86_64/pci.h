#ifndef KERNEL_PCI_H
#define KERNEL_PCI_H

#include <stdint.h>

#define PCI_MSI_VECTOR_BASE 0x60U
#define PCI_MSI_VECTOR_COUNT 8U
#define PCI_DISPLAY_DEVICE_SNAPSHOT_MAX 16U
#define PCI_DISPLAY_BAR_SLOTS 6U

enum {
    PCI_DISPLAY_BAR_ASSIGNED = 1U << 0,
    PCI_DISPLAY_BAR_IO = 1U << 1,
    PCI_DISPLAY_BAR_PREFETCHABLE = 1U << 2,
    PCI_DISPLAY_BAR_64BIT = 1U << 3,
    PCI_DISPLAY_BAR_UPPER_64BIT = 1U << 4,
};

typedef struct {
    uint16_t vendor_id;
    uint16_t device_id;
    uint16_t subsystem_vendor_id;
    uint16_t subsystem_device_id;
    uint8_t bus;
    uint8_t device;
    uint8_t function;
    uint8_t base_class;
    uint8_t subclass;
    uint8_t programming_interface;
    uint8_t revision_id;
    uint8_t header_type;
    uint64_t bar_base[PCI_DISPLAY_BAR_SLOTS];
    uint32_t bar_flags[PCI_DISPLAY_BAR_SLOTS];
} pci_display_device_info_t;

enum {
    PCI_FRAMEBUFFER_BAR_MATCH_UNKNOWN = 0,
    PCI_FRAMEBUFFER_BAR_MATCH_UNIQUE = 1,
};

typedef struct {
    uint32_t state;
    uint32_t match_count;
    uint32_t scan_complete;
    uint8_t bus;
    uint8_t device;
    uint8_t function;
    uint8_t bar;
    uint64_t framebuffer_phys;
    uint64_t framebuffer_bytes;
    uint64_t bar_base;
    uint64_t bar_bytes;
} pci_framebuffer_bar_match_t;

/* Minimal PCI config space access (legacy 0xCF8/0xCFC mechanism). */

/* Initialize optional segment-0 ECAM access from the validated ACPI MCFG. */
int pci_ecam_init(uint64_t hhdm);
/* Best-effort, allocator-free segment-0 quiescence via legacy config ports.
 * The later MCFG/ECAM pass remains authoritative and scans every segment. */
int pci_early_quiesce_legacy(uint32_t *functions_seen,
                             uint32_t *functions_failed);
/* Recheck ATS/PRI/PASID on the validated, driver-visible topology. */
int pci_quiesce_extended_dma_features(void);
/* Read PCIe extended configuration space (0x100..0xFFF). */
int pci_read_ext32(uint8_t bus, uint8_t dev, uint8_t fn, uint16_t off,
                   uint32_t *value);
int pci_write_ext32(uint8_t bus, uint8_t dev, uint8_t fn, uint16_t off,
                    uint32_t value);
/* Enable/verify ACS on every discovered upstream bridge before bus mastering. */
int pci_requester_dma_isolation_ready(uint8_t bus, uint8_t dev, uint8_t fn);

uint32_t pci_read32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off);
uint16_t pci_read16(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off);
void pci_write32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off,
                 uint32_t value);
void pci_write16(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off,
                 uint16_t value);
/* Width-exact PCI config access for ACPICA: width is 8, 16 or 32 bits. */
int pci_config_read(uint8_t bus, uint8_t dev, uint8_t fn, uint16_t off,
                    uint32_t width, uint32_t *value);
int pci_config_write(uint8_t bus, uint8_t dev, uint8_t fn, uint16_t off,
                     uint32_t width, uint32_t value);
/* Atomically update only the PCI Command Memory Space Enable and INTx Disable
 * bits. Bus Master and all other command bits remain kernel-controlled. */
int pci_command_update(uint8_t bus, uint8_t dev, uint8_t fn,
                       uint16_t set, uint16_t clear);
/* Narrow, serialized PCI Command MWI-bit update; preserves every other bit. */
int pci_mwi_update(uint8_t bus, uint8_t dev, uint8_t fn, int enable);
int pci_pcix_mmrbc_update(uint8_t bus, uint8_t dev, uint8_t fn,
                          uint32_t identity, uint32_t class_register,
                          uint32_t requested_bytes);
/* Segment-aware PCI configuration access through validated MCFG ECAM.
 * Segment 0 may also use legacy mechanism 1. Other segments are read-only
 * until their devices have a driver and IOMMU isolation path. */
int pci_segment_config_read(uint16_t segment, uint8_t bus, uint8_t dev,
                            uint8_t fn, uint16_t off, uint32_t width,
                            uint32_t *value);
int pci_segment_config_write(uint16_t segment, uint8_t bus, uint8_t dev,
                             uint8_t fn, uint16_t off, uint32_t width,
                             uint32_t value);

/* Disable firmware-enabled bus mastering, INTx, MSI, and MSI-X on every
 * reachable device in segment 0. Driver interrupt enables are only accepted
 * through kernel-owned IRQ capabilities. */
int pci_quiesce_all_devices(uint32_t *bus_master_count,
                            uint32_t *message_interrupt_count);

/* Match segment-0 functions by vendor/device/class. 0xffff vendor/device and
 * 0xffffffff class are wildcards; searches only the validated reachable
 * topology and succeeds only for one unique function. */
int pci_find_unique_match(uint16_t vendor_id, uint16_t device_id,
                          uint32_t class_code, uint8_t *bus, uint8_t *dev,
                          uint8_t *fn);
/* Match one reachable type-0 PCI function by all four exact hardware IDs. */
int pci_find_unique_subsystem_match(uint16_t vendor_id, uint16_t device_id,
                                    uint16_t subsystem_vendor_id,
                                    uint16_t subsystem_device_id,
                                    uint8_t *bus, uint8_t *dev, uint8_t *fn);
/* Read-only snapshot of reachable PCI display-class functions (base class
 * 0x03). Includes revision/subsystem identity and firmware-assigned BAR bases
 * from config-space reads only; it does not size BARs, toggle decode, map MMIO,
 * or change device configuration. Returns total count and copies at most
 * capacity entries. Requires the boot-validated PCI topology. */
int pci_enumerate_display_devices(pci_display_device_info_t *devices,
                                  uint32_t capacity,
                                  uint32_t *count_out);
/* Scan the boot-validated segment-0 topology for assigned memory BARs whose
 * sized ranges completely contain [framebuffer_phys, framebuffer_phys+bytes).
 * Only a complete scan with exactly one match reports UNIQUE; no match,
 * ambiguity, unsupported coverage, or a failed BAR restore reports UNKNOWN.
 * BAR sizing may briefly disable PCI I/O/memory decode on candidate functions;
 * original config state is restored before returning. A match is aperture
 * evidence, not proof that the function currently drives scanout. */
int pci_find_unique_framebuffer_bar_match(
    uint64_t framebuffer_phys, uint64_t framebuffer_bytes,
    pci_framebuffer_bar_match_t *match_out);
/* Revalidate that the function still lies on its boot-validated bridge path. */
int pci_function_reachable(uint8_t bus, uint8_t dev, uint8_t fn);
/* Resolve and validate an ACPI DMAR PCI device path. bridge_scope is true for
 * a PCI sub-hierarchy scope; otherwise the final function must be an endpoint. */
int pci_resolve_device_scope(uint8_t start_bus, const uint8_t *path,
                             uint32_t path_bytes, int bridge_scope,
                             uint8_t *bus_out, uint8_t *dev_out,
                             uint8_t *fn_out);
/* True when a requester is the given bridge or lies downstream from it. */
int pci_function_below_bridge(uint8_t bus, uint8_t dev, uint8_t fn,
                              uint8_t bridge_bus, uint8_t bridge_dev,
                              uint8_t bridge_fn);
/* True only when the complete page range belongs to a memory BAR on this
 * function. BAR sizing is done with decoding disabled and values restored. */
int pci_mmio_range_is_bar(uint8_t bus, uint8_t dev, uint8_t fn,
                          uint64_t phys, uint64_t pages);
/* Resolve a page range relative to a memory BAR after validating the complete
 * range against its probed size. `bar` is the BAR slot number, not an address. */
int pci_mmio_bar_range(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t bar,
                       uint64_t offset_pages, uint64_t pages,
                       uint64_t *phys_out);
/* Probe one standard header BAR while decode is disabled, restoring the
 * original value and command register before returning. */
enum {
    PCI_BAR_PRESENT = 1U << 0,
    PCI_BAR_IO = 1U << 1,
    PCI_BAR_PREFETCHABLE = 1U << 2,
    PCI_BAR_64BIT = 1U << 3,
};
int pci_bar_info(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t bar,
                 uint64_t *base_out, uint64_t *size_out,
                 uint32_t *flags_out);
/* Compare an already-probed BAR assignment without writing PCI config space. */
int pci_bar_assignment_matches(uint8_t bus, uint8_t dev, uint8_t fn,
                               uint8_t bar, uint64_t expected_base,
                               uint32_t expected_flags);
int pci_io_range_is_bar(uint8_t bus, uint8_t dev, uint8_t fn,
                        uint16_t first, uint16_t count);
int pci_enable_io_space_checked(uint8_t bus, uint8_t dev, uint8_t fn,
                               uint32_t identity,
                               uint32_t class_register);
int pci_disable_io_space(uint8_t bus, uint8_t dev, uint8_t fn);
int pci_enable_memory_space_checked(uint8_t bus, uint8_t dev, uint8_t fn,
                                    uint32_t identity,
                                    uint32_t class_register);
int pci_disable_memory_space(uint8_t bus, uint8_t dev, uint8_t fn);
int pci_disable_bus_master(uint8_t bus, uint8_t dev, uint8_t fn);
/* Disable INTx, MSI, and MSI-X for this function and confirm readback. */
int pci_disable_function_interrupts(uint8_t bus, uint8_t dev, uint8_t fn);
/* Program the function's single-vector MSI message to a kernel-reserved APIC
 * vector. MSI-X remains disabled and multiple-message enable stays at one. */
int pci_msi_set_enabled(uint8_t bus, uint8_t dev, uint8_t fn,
                        uint32_t identity, uint8_t vector, int enabled);
/* Discover and kernel-initialize a validated MSI-X table; 0 means absent,
 * 1 means available, and -1 means malformed or inaccessible. */
int pci_msix_prepare(uint8_t bus, uint8_t dev, uint8_t fn,
                     uint32_t identity, uint64_t *table_phys,
                     uint32_t *table_entries, uint64_t *pba_phys,
                     uint64_t *pba_bytes);
/* Mask/unmask one kernel-owned MSI-X table entry. */
int pci_msix_set_enabled(uint8_t bus, uint8_t dev, uint8_t fn,
                         uint32_t identity, uint64_t table_phys,
                         uint32_t table_entries, uint32_t table_index,
                         uint8_t vector, int enabled);
/* Only succeeds when an IOMMU has an active context and verified ACS path. */
int pci_enable_bus_master(uint8_t bus, uint8_t dev, uint8_t fn);

#endif
