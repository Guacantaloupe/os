/* Opt-in PCI/MMIO hardware-inventory probe for a vendor GPU. This is not a
 * graphics driver: it does not initialize the GPU, set display modes, or
 * provide DRM/KMS/3D services.
 * The manifest grants the limited PCI command-control authority needed by the
 * manager to enable memory decode, plus a read-only, single-page BAR0 cap.
 * The NVIDIA build reads PMC_BOOT_0 and PMC_BOOT_42 at BAR0+0/0xA00 through
 * the read-only mapping, and rejects a chip identity that does not match the
 * bound AD107 model; the Intel build only maps and unmaps BAR0. Neither
 * build writes a GPU register or receives interrupt, Memory Broker, or DMA
 * authority. */

#include "../include/abi/syscall.h"
#include "driver_pci.h"
#include "driver_mmio.h"

#ifndef GPU_PROBE_EXPECTED_VENDOR
#error GPU_PROBE_EXPECTED_VENDOR must be supplied by the probe build
#endif
#ifndef GPU_PROBE_EXPECTED_DEVICE
#error GPU_PROBE_EXPECTED_DEVICE must be supplied by the probe build
#endif
#ifndef GPU_PROBE_EXPECTED_ARCH
#define GPU_PROBE_EXPECTED_ARCH 0U
#endif
#if GPU_PROBE_EXPECTED_VENDOR == 0x10DE && GPU_PROBE_EXPECTED_ARCH == 0
#error GPU_PROBE_EXPECTED_ARCH must be supplied for the NVIDIA probe build
#endif
#if GPU_PROBE_EXPECTED_VENDOR == 0x10DE && GPU_PROBE_EXPECTED_DEVICE == 0x28A0
#define GPU_PROBE_EXPECTED_CHIP_ID 0x197U /* AD107 */
#elif GPU_PROBE_EXPECTED_VENDOR == 0x10DE
#error GPU_PROBE_EXPECTED_CHIP_ID must be defined for this NVIDIA model
#endif

#define GPU_PROBE_MMIO_CAP_HANDLE 1U
#define GPU_PROBE_MMIO_VIRT 0x40000000ULL
#define GPU_PROBE_BAR_PAGES 1U
#define U64(x) ((uint64_t)(x))

static void log_value(const char *label, uint64_t value) {
    (void)syscall2(SYS_DEBUG_U64, U64(label), value);
}

static void stop_probe(void) {
    (void)syscall1(SYS_THREAD_EXIT, 0);
    for (;;) { }
}

static int log_pci_capability(const char *label, uint8_t capability_id,
                              uint8_t *offset_out) {
    uint8_t offset = 0;
    int rc = driver_pci_find_capability(0, capability_id, &offset);
    if (rc < 0) return -1;
    if (offset_out) *offset_out = rc == 0 ? offset : 0;
    log_value(label, rc == 0 ? (1ULL << 32) | offset : 0U);
    return rc;
}

static int log_pcie_extended_capability(const char *label,
                                        uint16_t capability_id) {
    uint16_t offset = 0;
    int rc = driver_pci_find_extended_capability(0, capability_id, &offset);
    if (rc < 0) return -1;
    log_value(label, rc == 0 ? (1ULL << 32) | offset : 0U);
    return 0;
}

static int read_capability_field(uint8_t capability_offset,
                                 uint8_t relative_offset, uint8_t width,
                                 uint32_t *value_out) {
    if (!value_out || capability_offset < 0x40U ||
        capability_offset > 0xFCU ||
        (width != 8U && width != 16U && width != 32U))
        return -1;
    uint32_t absolute_offset = (uint32_t)capability_offset + relative_offset;
    uint32_t byte_count = width / 8U;
    if (absolute_offset >= 0x100U ||
        byte_count > 0x100U - absolute_offset)
        return -1;
    return driver_pci_config_read(0, (uint16_t)absolute_offset, width,
                                  value_out);
}

static int log_standard_capability_details(uint8_t pm_offset,
                                           uint8_t msi_offset,
                                           uint8_t pcie_offset,
                                           uint8_t msix_offset) {
    uint32_t first = 0;
    uint32_t second = 0;
    if (pm_offset) {
        if (read_capability_field(pm_offset, 0x02U, 16U, &first) != 0 ||
            read_capability_field(pm_offset, 0x04U, 16U, &second) != 0)
            return -1;
        log_value("gpu-pci-probe: PM capability bits", first);
        log_value("gpu-pci-probe: PM control/status", second);
    }
    if (msi_offset) {
        if (read_capability_field(msi_offset, 0x02U, 16U, &first) != 0)
            return -1;
        log_value("gpu-pci-probe: MSI control bits", first);
    }
    if (pcie_offset) {
        if (read_capability_field(pcie_offset, 0x02U, 16U, &first) != 0)
            return -1;
        uint32_t pcie_type = (first >> 4) & 0x0FU;
        log_value("gpu-pci-probe: PCIe version/type", first);
        /* PCIe RC integrated endpoints and event collectors do not expose a
         * PCIe link. For the other defined port types, record link capability
         * and current link status without touching control registers. */
        int has_pcie_link = pcie_type == 0x00U || pcie_type == 0x01U ||
                            (pcie_type >= 0x04U && pcie_type <= 0x08U);
        if (has_pcie_link) {
            uint32_t link_capabilities = 0;
            uint32_t link_status = 0;
            if (read_capability_field(pcie_offset, 0x0CU, 32U,
                                      &link_capabilities) != 0 ||
                read_capability_field(pcie_offset, 0x12U, 16U,
                                      &link_status) != 0)
                return -1;
            uint64_t link_summary =
                (link_capabilities & 0x0FU) |
                (((link_capabilities >> 4) & 0x3FU) << 8) |
                ((uint64_t)(link_status & 0x0FU) << 16) |
                ((uint64_t)((link_status >> 4) & 0x3FU) << 24) |
                ((uint64_t)((link_status >> 11) & 1U) << 32) |
                ((uint64_t)((link_status >> 13) & 1U) << 33);
            log_value("gpu-pci-probe: PCIe link max/current speed-width flags",
                      link_summary);
        }
    }
    if (msix_offset) {
        uint32_t table = 0;
        uint32_t pending = 0;
        if (read_capability_field(msix_offset, 0x02U, 16U, &first) != 0 ||
            read_capability_field(msix_offset, 0x04U, 32U, &table) != 0 ||
            read_capability_field(msix_offset, 0x08U, 32U, &pending) != 0)
            return -1;
        log_value("gpu-pci-probe: MSI-X control/table-size", first);
        log_value("gpu-pci-probe: MSI-X table BIR/offset", table);
        log_value("gpu-pci-probe: MSI-X PBA BIR/offset", pending);
    }
    return 0;
}

void _start(void) {
    kernel_device_info_t info = {0};
    (void)syscall1(SYS_DEBUG_LOG,
                   U64("gpu-pci-probe: querying read-only Device capability"));
    if (driver_pci_get_info(0, &info) != 0) {
        (void)syscall1(SYS_DEBUG_LOG,
                       U64("gpu-pci-probe: SYS_DEVICE_INFO failed"));
        stop_probe();
    }
    if (info.vendor_id != GPU_PROBE_EXPECTED_VENDOR ||
        info.device_id != GPU_PROBE_EXPECTED_DEVICE ||
        info.base_class != 0x03U || info.class_code != 0x030000U ||
        info.size < sizeof(info)) {
        log_value("gpu-pci-probe: unexpected identity",
                  ((uint64_t)info.vendor_id << 48) |
                  ((uint64_t)info.device_id << 32) | info.class_code);
        stop_probe();
    }

    log_value("gpu-pci-probe: vendor/device",
              (uint64_t)info.vendor_id | ((uint64_t)info.device_id << 16));
    log_value("gpu-pci-probe: subsystem vendor/device",
              (uint64_t)info.subsystem_vendor_id |
                  ((uint64_t)info.subsystem_device_id << 16));
    log_value("gpu-pci-probe: class/revision",
              ((uint64_t)info.class_code << 8) | info.revision);
    log_value("gpu-pci-probe: bus/device/function",
              ((uint64_t)info.bus << 16) |
                  ((uint64_t)info.device << 8) | info.function);
    /* These helpers only read capability headers through the read-only PCI
     * Device capability. They do not enable interrupts or change device state. */
    uint8_t pm_offset = 0;
    uint8_t msi_offset = 0;
    uint8_t pcie_offset = 0;
    uint8_t msix_offset = 0;
    if (log_pci_capability("gpu-pci-probe: PM capability (found|offset)",
                           0x01U, &pm_offset) < 0 ||
        log_pci_capability("gpu-pci-probe: MSI capability (found|offset)",
                           0x05U, &msi_offset) < 0 ||
        log_pci_capability("gpu-pci-probe: PCIe capability (found|offset)",
                           0x10U, &pcie_offset) < 0 ||
        log_pci_capability("gpu-pci-probe: MSI-X capability (found|offset)",
                           0x11U, &msix_offset) < 0 ||
        log_pcie_extended_capability(
            "gpu-pci-probe: AER extended capability (found|offset)",
            0x0001U) != 0 ||
        log_pcie_extended_capability(
            "gpu-pci-probe: Resizable BAR extended capability (found|offset)",
            0x0015U) != 0) {
        (void)syscall1(SYS_DEBUG_LOG,
                       U64("gpu-pci-probe: malformed PCI capability list"));
        stop_probe();
    }
    if (log_standard_capability_details(pm_offset, msi_offset,
                                        pcie_offset, msix_offset) != 0) {
        (void)syscall1(SYS_DEBUG_LOG,
                       U64("gpu-pci-probe: invalid standard capability bounds"));
        stop_probe();
    }
    for (uint32_t i = 0; i < 6U; ++i) {
        const kernel_device_bar_info_t *bar = &info.bars[i];
        if (!(bar->flags & KERNEL_DEVICE_BAR_PRESENT)) continue;
        log_value("gpu-pci-probe: BAR index/base", ((uint64_t)i << 56) |
                      (bar->base & 0x00FFFFFFFFFFFFFFULL));
        log_value("gpu-pci-probe: BAR index/size", ((uint64_t)i << 56) |
                      (bar->size & 0x00FFFFFFFFFFFFFFULL));
        log_value("gpu-pci-probe: BAR flags", ((uint64_t)i << 32) |
                      bar->flags);
    }
    const kernel_device_bar_info_t *bar0 = &info.bars[0];
    if (!(bar0->flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (bar0->flags & KERNEL_DEVICE_BAR_IO) ||
        bar0->size < (uint64_t)GPU_PROBE_BAR_PAGES *
                         DRIVER_MMIO_PAGE_SIZE) {
        (void)syscall1(
            SYS_DEBUG_LOG,
            U64("gpu-pci-probe: BAR0 cannot cover the bounded mapping"));
        stop_probe();
    }
    driver_mmio_mapping_t mapping = DRIVER_MMIO_MAPPING_INITIALIZER;
    if (driver_mmio_mapping_create(
            GPU_PROBE_MMIO_CAP_HANDLE, GPU_PROBE_MMIO_VIRT, 0,
            GPU_PROBE_BAR_PAGES, 0, &mapping) != 0) {
        (void)syscall1(
            SYS_DEBUG_LOG,
            U64("gpu-pci-probe: read-only BAR0 map rejected"));
        stop_probe();
    }
    log_value("gpu-pci-probe: BAR0 read-only page mapping established",
              GPU_PROBE_BAR_PAGES);
#if GPU_PROBE_EXPECTED_VENDOR == 0x10DE
    /* PMC_BOOT_0 carries NVIDIA's stable architecture/revision fields.
     * PMC_BOOT_42 gives the precise chipset and stepping for Turing and later;
     * the open NVIDIA module uses it to select a chipset HAL. Both registers
     * are read-only, and this probe does not run any engine or submit work. */
    uint32_t pmc_boot_0 = *(volatile const uint32_t *)(uintptr_t)
        (GPU_PROBE_MMIO_VIRT + 0U);
    uint32_t architecture = (((pmc_boot_0 >> 8) & 1U) << 5) |
                            ((pmc_boot_0 >> 24) & 0x1FU);
    uint32_t implementation = (pmc_boot_0 >> 20) & 0x0FU;
    uint32_t major_revision = (pmc_boot_0 >> 4) & 0x0FU;
    uint32_t minor_revision = pmc_boot_0 & 0x0FU;
    log_value("gpu-pci-probe: NVIDIA PMC_BOOT_0 raw", pmc_boot_0);
    log_value("gpu-pci-probe: NVIDIA PMC_BOOT_0 architecture/implementation",
              ((uint64_t)architecture << 32) | implementation);
    log_value("gpu-pci-probe: NVIDIA PMC_BOOT_0 major/minor revision",
              ((uint64_t)major_revision << 32) | minor_revision);
    if (pmc_boot_0 == 0U || pmc_boot_0 == UINT32_MAX) {
        (void)syscall1(
            SYS_DEBUG_LOG,
            U64("gpu-pci-probe: NVIDIA PMC_BOOT_0 is not responsive"));
        stop_probe();
    }
    /* The PCI IDs bind one model, so a PMC architecture from a different
     * generation means the read did not come from the expected GPU (for
     * example, an aliased BAR). Do not report inventory for a mismatched
     * chip merely because the IDs matched. */
    if (architecture != (uint32_t)GPU_PROBE_EXPECTED_ARCH) {
        log_value(
            "gpu-pci-probe: NVIDIA PMC_BOOT_0 architecture mismatch (actual|expected)",
            ((uint64_t)architecture << 32) |
                (uint64_t)GPU_PROBE_EXPECTED_ARCH);
        stop_probe();
    }
    log_value("gpu-pci-probe: NVIDIA PMC_BOOT_0 matches the bound architecture",
              architecture);
    uint32_t pmc_boot_42 = *(volatile const uint32_t *)(uintptr_t)
        (GPU_PROBE_MMIO_VIRT + 0xA00U);
    uint32_t boot_42_architecture = (pmc_boot_42 >> 24) & 0x3FU;
    uint32_t chip_id = (pmc_boot_42 >> 20) & 0x3FFU;
    uint32_t chip_implementation = (pmc_boot_42 >> 20) & 0x0FU;
    uint32_t chip_major_revision = (pmc_boot_42 >> 16) & 0x0FU;
    uint32_t chip_minor_revision = (pmc_boot_42 >> 12) & 0x0FU;
    log_value("gpu-pci-probe: NVIDIA PMC_BOOT_42 raw", pmc_boot_42);
    log_value("gpu-pci-probe: NVIDIA PMC_BOOT_42 architecture/chip ID",
              ((uint64_t)boot_42_architecture << 32) | chip_id);
    log_value("gpu-pci-probe: NVIDIA AD107 implementation/major/minor",
              ((uint64_t)chip_implementation << 32) |
                  ((uint64_t)chip_major_revision << 16) |
                  chip_minor_revision);
    if (pmc_boot_42 == 0U || pmc_boot_42 == UINT32_MAX) {
        (void)syscall1(
            SYS_DEBUG_LOG,
            U64("gpu-pci-probe: NVIDIA PMC_BOOT_42 is not responsive"));
        stop_probe();
    }
    if (boot_42_architecture != (uint32_t)GPU_PROBE_EXPECTED_ARCH ||
        chip_id != (uint32_t)GPU_PROBE_EXPECTED_CHIP_ID) {
        log_value(
            "gpu-pci-probe: NVIDIA chipset mismatch (actual architecture|chip ID)",
            ((uint64_t)boot_42_architecture << 32) | chip_id);
        log_value(
            "gpu-pci-probe: NVIDIA chipset expected (architecture|chip ID)",
            ((uint64_t)GPU_PROBE_EXPECTED_ARCH << 32) |
                (uint64_t)GPU_PROBE_EXPECTED_CHIP_ID);
        stop_probe();
    }
    log_value("gpu-pci-probe: NVIDIA AD107 identity verified", chip_id);
#else
    /* The Intel probe does not access a BAR register. */
#endif
    if (driver_mmio_mapping_destroy(&mapping) != 0) {
        (void)syscall1(
            SYS_DEBUG_LOG,
            U64("gpu-pci-probe: BAR0 unmap failed"));
        stop_probe();
    }
#if GPU_PROBE_EXPECTED_VENDOR == 0x10DE
    (void)syscall1(SYS_DEBUG_LOG,
        U64("gpu-pci-probe: read-only PMC_BOOT_0/42 chipset identity verified; no writes or DMA"));
#else
    (void)syscall1(SYS_DEBUG_LOG,
        U64("gpu-pci-probe: identity and read-only BAR mapping verified; no register access or DMA"));
#endif
    stop_probe();
}
