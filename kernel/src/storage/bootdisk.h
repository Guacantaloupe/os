#ifndef KERNEL_STORAGE_BOOTDISK_H
#define KERNEL_STORAGE_BOOTDISK_H

#include <stdint.h>

/* Copy a bounded boot module into kernel-owned RAM and publish it as a
 * writable 512-byte-sector block device. The device remains registered for
 * the kernel lifetime. */
int bootdisk_register_module(const char *tag, uint32_t device_id);

#endif
