#ifndef KERNEL_USER_DRIVER_PCI_H
#define KERNEL_USER_DRIVER_PCI_H

/* Capability-scoped PCI discovery helpers for isolated user-mode drivers. */
#include "../include/abi/syscall.h"

static inline int driver_pci_config_read(uint64_t device_cap,
                                         uint16_t offset, uint8_t width,
                                         uint32_t *value_out) {
    if (!value_out || (width != 8 && width != 16 && width != 32)) return -1;
    return syscall4(SYS_DEVICE_PCI_CONFIG_READ, device_cap, offset, width,
                    (uint64_t)value_out) == 0 ? 0 : -1;
}

/* Kernel permits only PCI Command Memory Space Enable and INTx Disable bits;
 * Bus Master and message interrupts remain under their dedicated APIs. */
static inline int driver_pci_command_update(uint64_t device_cap,
                                            uint16_t set_mask,
                                            uint16_t clear_mask) {
    return syscall3(SYS_DEVICE_PCI_COMMAND_UPDATE, device_cap, set_mask,
                    clear_mask) == 0 ? 0 : -1;
}

/* Change only PCI Command Memory Write and Invalidate (bit 4) on the exact
 * Device capability. The kernel keeps Bus Master Enable out of this API. */
static inline int driver_pci_mwi_update(uint64_t device_cap, int enable) {
    if (enable != 0 && enable != 1) return -1;
    return (int64_t)syscall2(SYS_DEVICE_PCI_MWI_UPDATE, device_cap,
                             (uint64_t)enable);
}

/* Query PCI-X MMRBC with requested_bytes=0, or request a safe reduction. */
static inline int driver_pci_pcix_mmrbc(uint64_t device_cap,
                                        uint32_t requested_bytes) {
    return (int64_t)syscall2(SYS_DEVICE_PCIX_MMRBC_UPDATE, device_cap,
                             requested_bytes);
}

static inline int driver_pci_get_info(uint64_t device_cap,
                                      kernel_device_info_t *info) {
    if (!info) return -1;
    uint64_t size = syscall3(SYS_DEVICE_INFO, device_cap, 0, 0);
    if (size < KERNEL_DEVICE_INFO_LEGACY_SIZE) return -1;
    uint64_t capacity = size < sizeof(*info) ? size : sizeof(*info);
    *info = (kernel_device_info_t){0};
    uint64_t copied = syscall3(SYS_DEVICE_INFO, device_cap,
                               (uint64_t)info, capacity);
    return copied == capacity && info->size == capacity ? 0 : -1;
}

/* Find a conventional capability. Returns 0/found, 1/not found, or -1 for
 * malformed configuration space or a failed capability-scoped read. */
static inline int driver_pci_find_capability(uint64_t device_cap,
                                             uint8_t capability_id,
                                             uint8_t *offset_out) {
    if (!offset_out || !capability_id) return -1;
    uint32_t status = 0;
    if (driver_pci_config_read(device_cap, 0x06, 16, &status) != 0) return -1;
    if (!(status & (1U << 4))) return 1;
    uint32_t pointer = 0;
    if (driver_pci_config_read(device_cap, 0x34, 8, &pointer) != 0) return -1;
    uint64_t visited = 0;
    for (uint32_t count = 0; pointer && count < 48; ++count) {
        if (pointer < 0x40 || pointer > 0xFC || (pointer & 3U)) return -1;
        uint32_t slot = (pointer - 0x40) / 4U;
        uint64_t bit = 1ULL << slot;
        if (visited & bit) return -1;
        visited |= bit;
        uint32_t id = 0, next = 0;
        if (driver_pci_config_read(device_cap, (uint16_t)pointer, 8,
                                   &id) != 0 ||
            driver_pci_config_read(device_cap, (uint16_t)(pointer + 1U), 8,
                                   &next) != 0) return -1;
        if ((uint8_t)id == capability_id) {
            *offset_out = (uint8_t)pointer;
            return 0;
        }
        pointer = next;
    }
    return pointer ? -1 : 1;
}

/* Find a PCIe extended capability. Returns 0/found, 1/not found, or -1 for
 * malformed/cyclic lists or a failed capability-scoped configuration read. */
static inline int driver_pci_find_extended_capability(
    uint64_t device_cap, uint16_t capability_id, uint16_t *offset_out) {
    if (!offset_out || !capability_id || capability_id == UINT16_MAX)
        return -1;
    uint8_t visited[128] = {0}; /* 1024 dword offsets in 4 KiB ECAM. */
    uint16_t offset = 0x100;
    for (uint32_t count = 0; count < 960; ++count) {
        if (offset < 0x100 || offset > 0xFFC || (offset & 3U)) return -1;
        uint32_t slot = offset >> 2;
        uint8_t mask = (uint8_t)(1U << (slot & 7U));
        if (visited[slot >> 3] & mask) return -1;
        visited[slot >> 3] |= mask;
        uint32_t header = 0;
        if (driver_pci_config_read(device_cap, offset, 32, &header) != 0)
            return -1;
        if (!header || header == UINT32_MAX) return 1;
        if ((uint16_t)header == capability_id) {
            *offset_out = offset;
            return 0;
        }
        uint16_t next = (uint16_t)((header >> 20) & 0xFFFU);
        if (!next) return 1;
        offset = next;
    }
    return -1;
}

#endif
