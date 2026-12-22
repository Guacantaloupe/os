#ifndef OS_DRIVER_COMPAT_LINUX_SHARED_IMAGE_H
#define OS_DRIVER_COMPAT_LINUX_SHARED_IMAGE_H

#include "driver_compat_elf64_loader.h"

#define DRIVER_COMPAT_LINUX_IMAGE_MODULE_MAX 4U
#define DRIVER_COMPAT_LINUX_IMAGE_REGION_MAX (3U * DRIVER_COMPAT_LINUX_IMAGE_MODULE_MAX + 1U)

typedef struct {
    uint32_t guest_base;
    uint32_t percpu_base;
    const uint8_t *code;
    uint32_t code_capacity;
    const uint8_t *data;
    uint32_t data_capacity;
    const driver_compat_elf64_image_info_t *info;
} driver_compat_linux_image_module_t;

typedef struct {
    uint32_t image_size;
    uint32_t percpu_guest_base;
    uint32_t code_range_count;
    uint32_t memory_region_count;
    uint32_t hostcall_count;
    driver_compat_x64_code_range_t code_ranges[DRIVER_COMPAT_LINUX_IMAGE_MODULE_MAX];
    driver_compat_x64_memory_region_t memory_regions[DRIVER_COMPAT_LINUX_IMAGE_REGION_MAX];
    uint32_t hostcall_ids[DRIVER_COMPAT_X64_HOSTCALL_MAX];
} driver_compat_linux_shared_image_t;

/* Compose already-linked modules into one DBT image. Modules must be ordered
 * by guest_base, with disjoint code/data and per-CPU slots. The caller supplies
 * the kernel's per-CPU initial bytes, the full image buffer, and the location
 * of the per-CPU area after all modules. Pass the resulting ranges, regions and
 * hostcalls to driver_compat_x64_init_mapped[_with_storage](), then set GS to
 * percpu_guest_base. This function grants no device or runner authority. */
int driver_compat_linux_shared_image_build(
    uint8_t *image, uint32_t image_capacity, uint32_t image_size,
    uint32_t percpu_guest_base, uint32_t percpu_size,
    const uint8_t *kernel_percpu_initial, uint32_t kernel_percpu_size,
    const driver_compat_linux_image_module_t *modules, uint32_t module_count,
    driver_compat_linux_shared_image_t *plan);

#endif
