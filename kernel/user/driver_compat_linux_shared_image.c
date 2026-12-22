#include "driver_compat_linux_shared_image.h"

static int overlaps(const void *a, uint64_t an, const void *b, uint64_t bn) {
    uintptr_t x = (uintptr_t)a, y = (uintptr_t)b;
    if (!an || !bn) return 0;
    if (!a || !b || an > UINTPTR_MAX - x || bn > UINTPTR_MAX - y) return 1;
    return x < y + (uintptr_t)bn && y < x + (uintptr_t)an;
}

static int range_overlaps(uint64_t a, uint64_t an, uint64_t b, uint64_t bn) {
    return an && bn && a < b + bn && b < a + an;
}

static void copy_bytes(uint8_t *destination, const uint8_t *source, uint32_t size) {
    for (uint32_t i = 0; i < size; ++i) destination[i] = source[i];
}

static void clear_bytes(uint8_t *destination, uint32_t size) {
    for (uint32_t i = 0; i < size; ++i) destination[i] = 0;
}

static void add_region(driver_compat_linux_shared_image_t *plan, uint32_t base,
                       uint32_t size, uint8_t permissions) {
    if (!size) return;
    plan->memory_regions[plan->memory_region_count++] =
        (driver_compat_x64_memory_region_t){base, size, permissions, {0}};
}

int driver_compat_linux_shared_image_build(
    uint8_t *image, uint32_t image_capacity, uint32_t image_size,
    uint32_t percpu_guest_base, uint32_t percpu_size,
    const uint8_t *kernel_percpu_initial, uint32_t kernel_percpu_size,
    const driver_compat_linux_image_module_t *modules, uint32_t module_count,
    driver_compat_linux_shared_image_t *plan) {
    driver_compat_linux_shared_image_t result = {0};
    uint32_t slot_start[DRIVER_COMPAT_LINUX_IMAGE_MODULE_MAX] = {0};
    uint32_t slot_size[DRIVER_COMPAT_LINUX_IMAGE_MODULE_MAX] = {0};
    uint64_t previous_end = 0;
    if (!image || !plan || !modules || !module_count ||
        module_count > DRIVER_COMPAT_LINUX_IMAGE_MODULE_MAX || !image_size ||
        image_size > image_capacity || image_size > DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX ||
        kernel_percpu_size > percpu_size || (kernel_percpu_size && !kernel_percpu_initial) ||
        (percpu_size && ((uint64_t)percpu_guest_base + percpu_size > image_size)) ||
        overlaps(image, image_size, plan, sizeof(*plan)) ||
        overlaps(image, image_size, modules, (uint64_t)module_count * sizeof(*modules)) ||
        overlaps(plan, sizeof(*plan), modules, (uint64_t)module_count * sizeof(*modules)) ||
        overlaps(image, image_size, kernel_percpu_initial, kernel_percpu_size) ||
        overlaps(plan, sizeof(*plan), kernel_percpu_initial, kernel_percpu_size))
        return -1;
    result.image_size = image_size;
    result.percpu_guest_base = percpu_size ? percpu_guest_base : 0U;
    for (uint32_t i = 0; i < module_count; ++i) {
        const driver_compat_linux_image_module_t *module = &modules[i];
        const driver_compat_elf64_image_info_t *info = module->info;
        if (!info || !module->code || !info->code_size ||
            info->code_size > module->code_capacity ||
            info->data_size > module->data_capacity || (info->data_size && !module->data) ||
            info->readonly_data_size > info->data_size ||
            info->hostcall_count > DRIVER_COMPAT_X64_HOSTCALL_MAX ||
            module->guest_base < previous_end ||
            (uint64_t)module->guest_base + info->code_size + info->data_size > image_size ||
            overlaps(image, image_size, info, sizeof(*info)) ||
            overlaps(plan, sizeof(*plan), info, sizeof(*info)) ||
            overlaps(image, image_size, module->code, info->code_size) ||
            overlaps(plan, sizeof(*plan), module->code, info->code_size) ||
            overlaps(image, image_size, module->data, info->data_size) ||
            overlaps(plan, sizeof(*plan), module->data, info->data_size))
            return -1;
        previous_end = (uint64_t)module->guest_base + info->code_size + info->data_size;
        if (percpu_size && previous_end > percpu_guest_base) return -1;
        result.code_ranges[result.code_range_count++] =
            (driver_compat_x64_code_range_t){module->guest_base, info->code_size};
        add_region(&result, module->guest_base, info->code_size,
                   DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_EXECUTE);
        add_region(&result, module->guest_base + info->code_size,
                   info->readonly_data_size, DRIVER_COMPAT_X64_MEMORY_READ);
        add_region(&result, module->guest_base + info->code_size + info->readonly_data_size,
                   info->data_size - info->readonly_data_size,
                   DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE);
        if (info->module_percpu_size) {
            uint32_t alignment = info->module_percpu_alignment;
            if (!alignment || alignment > 4096U || (alignment & (alignment - 1U)) ||
                ((uint64_t)percpu_guest_base + module->percpu_base) % alignment ||
                !percpu_size || info->percpu_offset > info->data_size ||
                info->percpu_size > info->data_size - info->percpu_offset ||
                info->module_percpu_offset < info->percpu_offset ||
                info->module_percpu_offset - info->percpu_offset > info->percpu_size ||
                info->module_percpu_size > info->percpu_size -
                    (info->module_percpu_offset - info->percpu_offset)) return -1;
            uint64_t start = (uint64_t)module->percpu_base +
                             info->module_percpu_offset - info->percpu_offset;
            if (start < kernel_percpu_size || start + info->module_percpu_size > percpu_size)
                return -1;
            slot_start[i] = (uint32_t)start;
            slot_size[i] = info->module_percpu_size;
            for (uint32_t j = 0; j < i; ++j)
                if (range_overlaps(slot_start[i], slot_size[i], slot_start[j], slot_size[j]))
                    return -1;
        }
        for (uint32_t j = 0; j < info->hostcall_count; ++j) {
            uint32_t id = info->hostcall_ids[j], k = 0;
            if (id == DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID) return -1;
            for (uint32_t n = 0; n < j; ++n) if (info->hostcall_ids[n] == id) return -1;
            while (k < result.hostcall_count && result.hostcall_ids[k] != id) ++k;
            if (k == result.hostcall_count) {
                if (k == DRIVER_COMPAT_X64_HOSTCALL_MAX) return -1;
                result.hostcall_ids[result.hostcall_count++] = id;
            }
        }
    }
    if ((uint64_t)image_size + (uint64_t)result.hostcall_count *
            DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE > DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX)
        return -1;
    add_region(&result, percpu_guest_base, percpu_size,
               DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE);
    clear_bytes(image, image_size);
    if (kernel_percpu_size) copy_bytes(image + percpu_guest_base,
                                       kernel_percpu_initial, kernel_percpu_size);
    for (uint32_t i = 0; i < module_count; ++i) {
        const driver_compat_linux_image_module_t *module = &modules[i];
        const driver_compat_elf64_image_info_t *info = module->info;
        uint8_t *code = image + module->guest_base;
        copy_bytes(code, module->code, info->code_size);
        if (info->data_size) copy_bytes(code + info->code_size, module->data, info->data_size);
        if (driver_compat_elf64_link_hostcall_thunks(code, info->code_size,
                module->guest_base, info, image_size, result.hostcall_ids,
                result.hostcall_count) != 0) {
            clear_bytes(image, image_size);
            return -1;
        }
        if (slot_size[i]) copy_bytes(image + percpu_guest_base + slot_start[i],
            module->data + info->module_percpu_offset, slot_size[i]);
    }
    *plan = result;
    return 0;
}
