/* Opt-in, read-only PCI identity probe for a vendor GPU.
 * The manifest grants only a Device CAP_READ: no PCI control, BAR mapping,
 * interrupt, Memory Broker, or DMA authority is installed. */

#include "../include/abi/syscall.h"
#include "driver_pci.h"

#ifndef GPU_PROBE_EXPECTED_VENDOR
#error GPU_PROBE_EXPECTED_VENDOR must be supplied by the probe build
#endif
#ifndef GPU_PROBE_EXPECTED_DEVICE
#error GPU_PROBE_EXPECTED_DEVICE must be supplied by the probe build
#endif

#define U64(x) ((uint64_t)(x))

static void log_value(const char *label, uint64_t value) {
    (void)syscall2(SYS_DEBUG_U64, U64(label), value);
}

static void stop_probe(void) {
    (void)syscall1(SYS_THREAD_EXIT, 0);
    for (;;) { }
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
        info.base_class != 0x03U || info.size < sizeof(info)) {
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
    (void)syscall1(
        SYS_DEBUG_LOG,
        U64("gpu-pci-probe: identity verified; no MMIO or DMA authority used"));
    stop_probe();
}
