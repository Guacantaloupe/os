#ifndef KERNEL_DRIVER_FIRMWARE_H
#define KERNEL_DRIVER_FIRMWARE_H

#include <stdint.h>

struct thread;

#define DRIVER_FIRMWARE_MAX_BYTES (64ULL * 1024ULL * 1024ULL)
#define DRIVER_MODULE_IMAGE_MAX_BYTES (64ULL * 1024ULL * 1024ULL)

/* Firmware modules use the exact tag format
 * firmware:<8 lowercase hex ID>:<64 lowercase SHA-256 hex digits>. */
int driver_firmware_blob_validate(uint64_t firmware_id,
                                  uint64_t expected_size);
/* Copy a validated boot firmware module into a new, read-only MemoryObject
 * capability owned only by the target driver. */
int driver_firmware_blob_install(struct thread *driver,
                                 uint64_t firmware_id,
                                 uint64_t expected_size);

/* Driver images use the exact tag format
 * driver-module:<8 lowercase hex ID>:<64 lowercase SHA-256 hex digits>. */
int driver_module_image_validate(uint64_t module_id,
                                 uint64_t expected_size);
/* Copy a validated driver image into a private, read-only MemoryObject cap. */
int driver_module_image_install(struct thread *driver, uint64_t module_id,
                                uint64_t expected_size);

#endif
