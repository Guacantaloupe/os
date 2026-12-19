#include "driver_compat_linux_group.h"

#include "../include/abi/syscall.h"

/*
 * Disabled module-group implementation.
 *
 * This file is kept only to document the unfinished design and the invariants
 * a replacement must preserve.  It must not be linked into a group runner:
 *  - Each member has a disjoint external_guest_memory region, but Linux modules
 *    expect one shared address space.  group_export_dispatch() forwards raw
 *    pointers/structs between those regions without translation, so every
 *    cross-member aggregate and pointer is invalid.
 *  - The shared runner context is keyed by guest addresses and has single
 *    owner fields for PCI/MMIO/DMA/IRQ/work/locks/pages.  Multiple guest
 *    instances therefore alias each other's state and teardown has no owner.
 *  - Per-member heaps are not a shared allocator, and there is no accounting
 *    that attributes page/SG/DMA/work state to the member that created it.
 *
 * The exact symbol CRC/GPL/namespace checks and DBT W^X protections are
 * intentionally not weakened here.  Group packaging and execution are simply
 * rejected until a real shared VM and ownership-scoped accounting exist.
 */

#define LINUX_GROUP_PAGE_SIZE 4096U
#define LINUX_GROUP_CALLBACK_TICKS (1U * KERNEL_CLOCK_TICK_HZ)
#define LINUX_GROUP_CALLBACK_FUEL (1ULL << 24)
#define LINUX_GROUP_MAX_IMAGE_BYTES \
    DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX

static uint32_t group_align_page(uint64_t value) {
    if (value > UINT32_MAX - (LINUX_GROUP_PAGE_SIZE - 1U)) return 0;
    return (uint32_t)((value + LINUX_GROUP_PAGE_SIZE - 1U) &
                      ~(uint64_t)(LINUX_GROUP_PAGE_SIZE - 1U));
}

static int group_bytes_equal(const void *left, const void *right,
                             uint32_t length) {
    const uint8_t *a = left;
    const uint8_t *b = right;
    if (!length) return 1;
    if (!a || !b) return 0;
    for (uint32_t i = 0; i < length; ++i)
        if (a[i] != b[i]) return 0;
    return 1;
}

static int group_range_overlaps(const void *a, uint64_t a_size,
                                const void *b, uint64_t b_size) {
    uintptr_t a_start = (uintptr_t)a;
    uintptr_t b_start = (uintptr_t)b;
    if (!a_size || !b_size) return 0;
    if (!a || !b || a_size > UINTPTR_MAX - a_start ||
        b_size > UINTPTR_MAX - b_start)
        return 1;
    return a_start < b_start + (uintptr_t)b_size &&
           b_start < a_start + (uintptr_t)a_size;
}

static int group_string_valid(const char *value, uint32_t length,
                              uint32_t max_length) {
    if (!value || !length || length > max_length) return 0;
    for (uint32_t i = 0; i < length; ++i)
        if ((uint8_t)value[i] < 0x20U || (uint8_t)value[i] > 0x7EU)
            return 0;
    return 1;
}

static int group_namespace_valid(const char *value, uint32_t length) {
    static const char module_prefix[] = "module:";
    if (!value || length > DRIVER_COMPAT_LINUX_GROUP_NAMESPACE_MAX) return 0;
    if (length >= sizeof(module_prefix) - 1U &&
        group_bytes_equal(value, module_prefix,
                          (uint32_t)(sizeof(module_prefix) - 1U)))
        return 0;
    for (uint32_t i = 0; i < length; ++i)
        if ((uint8_t)value[i] < 0x21U || (uint8_t)value[i] > 0x7EU)
            return 0;
    return 1;
}

static int group_profile_valid(const driver_compat_linux_group_profile_t *p) {
    if (!p || p->struct_size != sizeof(*p) ||
        p->abi_version != DRIVER_COMPAT_LINUX_GROUP_PROFILE_ABI_VERSION ||
        p->group_id == 0 || !p->modules || !p->module_count ||
        p->module_count > DRIVER_COMPAT_LINUX_GROUP_MODULE_MAX ||
        p->export_count > DRIVER_COMPAT_LINUX_GROUP_EXPORT_MAX ||
        (p->export_count && !p->exports) || p->reserved || p->reserved2)
        return 0;
    for (uint32_t i = 0; i < p->module_count; ++i) {
        const driver_compat_linux_group_module_profile_t *module =
            &p->modules[i];
        if (!group_string_valid(module->role, module->role_length,
                                DRIVER_COMPAT_LINUX_GROUP_ROLE_MAX) ||
            (module->flags & ~DRIVER_COMPAT_LINUX_GROUP_MODULE_REQUIRED) ||
            module->reserved || !module->size ||
            module->size > DRIVER_COMPAT_ELF64_FILE_MAX ||
            !module->image_capacity ||
            module->image_capacity < DRIVER_COMPAT_X64_CODE_MAX ||
            module->image_capacity > LINUX_GROUP_MAX_IMAGE_BYTES ||
            (module->image_capacity & (LINUX_GROUP_PAGE_SIZE - 1U)) ||
            module->offset > UINT64_MAX - module->size ||
            module->expected_version_length >=
                DRIVER_COMPAT_LINUX_GROUP_VERSION_MAX ||
            (module->expected_version_length &&
             !group_string_valid(module->expected_version,
                                 module->expected_version_length,
                                 DRIVER_COMPAT_LINUX_GROUP_VERSION_MAX - 1U)))
            return 0;
        for (uint32_t j = 0; j < i; ++j)
            if (p->modules[j].role_length == module->role_length &&
                group_bytes_equal(p->modules[j].role, module->role,
                                  module->role_length))
                return 0;
    }
    for (uint32_t i = 0; i < p->export_count; ++i) {
        const driver_compat_linux_group_export_profile_t *entry =
            &p->exports[i];
        if (!group_string_valid(entry->name, entry->name_length,
                                DRIVER_COMPAT_LINUX_GROUP_NAME_MAX - 1U) ||
            entry->provider_index >= p->module_count ||
            (entry->flags & ~DRIVER_COMPAT_LINUX_GROUP_EXPORT_GPL_ONLY) ||
            (entry->symbol_type != DRIVER_COMPAT_LINUX_GROUP_SYMBOL_OBJECT &&
             entry->symbol_type !=
                DRIVER_COMPAT_LINUX_GROUP_SYMBOL_FUNCTION) ||
            !group_namespace_valid(entry->name_space,
                                   entry->namespace_length))
            return 0;
        if (entry->symbol_type ==
                DRIVER_COMPAT_LINUX_GROUP_SYMBOL_FUNCTION) {
            if (entry->symbol_size || entry->shared_data_offset ||
                entry->shared_data_permissions ||
                entry->shared_data_alignment)
                return 0;
        } else if (!entry->symbol_size ||
                   !entry->shared_data_alignment ||
                   entry->shared_data_alignment > LINUX_GROUP_PAGE_SIZE ||
                   (entry->shared_data_alignment &
                    (entry->shared_data_alignment - 1U)) ||
                   (entry->shared_data_offset &
                    (entry->shared_data_alignment - 1U)) ||
                   (entry->shared_data_permissions !=
                        DRIVER_COMPAT_X64_MEMORY_READ &&
                    entry->shared_data_permissions !=
                        (DRIVER_COMPAT_X64_MEMORY_READ |
                         DRIVER_COMPAT_X64_MEMORY_WRITE)) ||
                   entry->shared_data_offset >
                       DRIVER_COMPAT_LINUX_GROUP_SHARED_DATA_MAX_BYTES ||
                   entry->symbol_size >
                       DRIVER_COMPAT_LINUX_GROUP_SHARED_DATA_MAX_BYTES -
                           entry->shared_data_offset)
            return 0;
        if ((entry->name_length == sizeof("init_module") - 1U &&
             group_bytes_equal(entry->name, "init_module",
                               entry->name_length)) ||
            (entry->name_length == sizeof("cleanup_module") - 1U &&
             group_bytes_equal(entry->name, "cleanup_module",
                               entry->name_length)))
            return 0;
        for (uint32_t j = 0; j < i; ++j)
            if ((p->exports[j].name_length == entry->name_length &&
                 group_bytes_equal(p->exports[j].name, entry->name,
                                   entry->name_length)) ||
                (entry->symbol_type ==
                     DRIVER_COMPAT_LINUX_GROUP_SYMBOL_OBJECT &&
                 p->exports[j].symbol_type ==
                     DRIVER_COMPAT_LINUX_GROUP_SYMBOL_OBJECT &&
                 entry->shared_data_offset <
                     p->exports[j].shared_data_offset +
                         p->exports[j].symbol_size &&
                 p->exports[j].shared_data_offset <
                     entry->shared_data_offset + entry->symbol_size))
                return 0;
    }
    return 1;
}

static int group_bundle_layout_valid(
    const driver_compat_linux_group_t *group) {
    if (!group || !group->profile || !group->bundle ||
        !group->bundle_size ||
        group->bundle_size > DRIVER_COMPAT_ELF64_FILE_MAX)
        return 0;
    for (uint32_t i = 0; i < group->profile->module_count; ++i) {
        const driver_compat_linux_group_module_profile_t *left =
            &group->profile->modules[i];
        if (left->offset > group->bundle_size ||
            left->size > group->bundle_size - left->offset)
            return 0;
        for (uint32_t j = 0; j < i; ++j) {
            const driver_compat_linux_group_module_profile_t *right =
                &group->profile->modules[j];
            if (left->offset < right->offset + right->size &&
                right->offset < left->offset + left->size)
                return 0;
        }
    }
    return 1;
}

static int group_module_version_matches(
    const driver_compat_linux_group_module_profile_t *profile,
    const driver_compat_linux_module_t *module) {
    if (!profile || !module) return 0;
    if (profile->expected_version_length !=
        module->image_info.module_version_length)
        return 0;
    return group_bytes_equal(profile->expected_version,
                             module->image_info.module_version,
                             profile->expected_version_length);
}

static int group_export_resolve(
    driver_compat_linux_group_t *group, uint32_t module_index) {
    if (!group || module_index >= group->profile->module_count) return -1;
    const driver_compat_linux_module_t *module =
        &group->members[module_index].module;
    for (uint32_t i = 0; i < group->profile->export_count; ++i) {
        const driver_compat_linux_group_export_profile_t *profile =
            &group->profile->exports[i];
        driver_compat_linux_group_export_t *runtime = &group->exports[i];
        uint32_t matches = 0;
        if (profile->provider_index != module_index) continue;
        for (uint32_t j = 0; j < module->image_info.export_count; ++j) {
            const driver_compat_elf64_export_t *symbol =
                &module->image_info.exports[j];
            if (symbol->name_length != profile->name_length ||
                !group_bytes_equal(symbol->name, profile->name,
                                   profile->name_length))
                continue;
            if (symbol->symbol_type != profile->symbol_type) return -1;
            if (symbol->symbol_type ==
                    DRIVER_COMPAT_LINUX_GROUP_SYMBOL_FUNCTION) {
                if (symbol->guest_offset >= module->instance->code_size)
                    return -1;
                runtime->guest_offset = symbol->guest_offset;
            } else {
                uint64_t image_end = (uint64_t)module->instance->code_size +
                                     module->instance->data_size;
                if (!group->shared_data ||
                    symbol->symbol_size != profile->symbol_size ||
                    symbol->guest_offset < module->instance->code_size ||
                    (symbol->guest_offset &
                     (profile->shared_data_alignment - 1U)) ||
                    symbol->guest_offset > image_end ||
                    symbol->symbol_size > image_end - symbol->guest_offset ||
                    profile->shared_data_offset >
                        group->shared_data_capacity ||
                    profile->symbol_size > group->shared_data_capacity -
                        profile->shared_data_offset ||
                    driver_compat_x64_guest_copy_from(
                        module->instance, symbol->guest_offset,
                        group->shared_data + profile->shared_data_offset,
                        profile->symbol_size) != 0)
                    return -1;
                runtime->shared_data_offset =
                    profile->shared_data_offset;
                runtime->shared_guest_address =
                    DRIVER_COMPAT_LINUX_GROUP_SHARED_DATA_GUEST_BASE +
                    profile->shared_data_offset;
                runtime->symbol_size = profile->symbol_size;
                runtime->shared_data_permissions =
                    profile->shared_data_permissions;
            }
            runtime->symbol_type = symbol->symbol_type;
            runtime->resolved = 1U;
            ++matches;
        }
        if (matches != 1U) return -1;
    }
    return 0;
}

static int group_map_segment(driver_compat_linux_group_t *group,
                             uint32_t pages, uint64_t *base_out) {
    uint64_t virtual_base = DRIVER_COMPAT_LINUX_GROUP_MEMORY_BASE;
    uint32_t segment_index;
    uint32_t total_pages = pages;
    uint64_t cap;
    if (!group || !base_out || !pages ||
        pages > DRIVER_COMPAT_LINUX_GROUP_MEMORY_SEGMENT_PAGES ||
        group->segment_count >= DRIVER_COMPAT_LINUX_GROUP_MEMORY_SEGMENT_MAX)
        return -1;
    for (uint32_t i = 0; i < group->segment_count; ++i) {
        if (group->segments[i].pages >
            DRIVER_COMPAT_LINUX_GROUP_MAX_TOTAL_PAGES - total_pages)
            return -1;
        total_pages += group->segments[i].pages;
    }
    for (uint32_t i = 0; i < group->segment_count; ++i) {
        const driver_compat_linux_group_segment_t *segment =
            &group->segments[i];
        uint64_t end = segment->virtual_base +
            (uint64_t)segment->pages * LINUX_GROUP_PAGE_SIZE;
        if (end > virtual_base) virtual_base = end;
    }
    if (virtual_base & (LINUX_GROUP_PAGE_SIZE - 1U) ||
        virtual_base > UINT64_MAX - (uint64_t)pages * LINUX_GROUP_PAGE_SIZE)
        return -1;
    cap = syscall2(SYS_MEMOBJ_CREATE, group->guest_memory_broker_cap, pages);
    if (cap >= CAP_HANDLE_LIMIT) return -1;
    segment_index = group->segment_count;
    group->segments[segment_index] = (driver_compat_linux_group_segment_t){
        .virtual_base = virtual_base,
        .cap_handle = (uint32_t)cap,
        .pages = pages,
    };
    group->segment_count++;
    if ((int64_t)syscall3(SYS_MEMOBJ_MAP, cap, virtual_base,
                          MEMOBJ_MAP_WRITE) != 0) {
        (void)syscall2(SYS_CAP_REVOKE, (uint32_t)cap,
                       CAP_READ | CAP_WRITE | CAP_GRANT);
        group->segments[segment_index] =
            (driver_compat_linux_group_segment_t){0};
        group->segment_count--;
        return -1;
    }
    group->segments[segment_index].mapped = 1U;
    *base_out = virtual_base;
    return 0;
}

static int group_map_range(driver_compat_linux_group_t *group,
                           uint64_t bytes, uint8_t **base_out) {
    uint64_t pages64;
    uint64_t offset = 0;
    uint64_t first_base = 0;
    if (!group || !base_out || !bytes ||
        bytes > (uint64_t)DRIVER_COMPAT_LINUX_GROUP_MAX_TOTAL_PAGES *
                    LINUX_GROUP_PAGE_SIZE)
        return -1;
    pages64 = (bytes + LINUX_GROUP_PAGE_SIZE - 1U) / LINUX_GROUP_PAGE_SIZE;
    if (!pages64 || pages64 > UINT32_MAX) return -1;
    while (offset < pages64) {
        uint32_t pages = (uint32_t)(pages64 - offset);
        uint64_t segment_base;
        if (pages > DRIVER_COMPAT_LINUX_GROUP_MEMORY_SEGMENT_PAGES)
            pages = DRIVER_COMPAT_LINUX_GROUP_MEMORY_SEGMENT_PAGES;
        if (group_map_segment(group, pages, &segment_base) != 0) return -1;
        if (!first_base) first_base = segment_base;
        if (segment_base != first_base + offset * LINUX_GROUP_PAGE_SIZE)
            return -1;
        offset += pages;
    }
    *base_out = (uint8_t *)(uintptr_t)first_base;
    return 0;
}

static int group_allocate_guest_memory(driver_compat_linux_group_t *group) {
    uint32_t max_image_capacity = 0;
    uint64_t scratch_bytes;
    if (!group || !group->profile || group->segment_count) return -1;
    for (uint32_t i = 0; i < group->profile->module_count; ++i) {
        const driver_compat_linux_group_module_profile_t *profile =
            &group->profile->modules[i];
        driver_compat_linux_group_member_t *member = &group->members[i];
        uint64_t image_bytes = profile->image_capacity;
        uint64_t storage_bytes;
        uint64_t boundary_bytes;
        uint64_t total_bytes;
        uint8_t *region;
        if (image_bytes <
            (uint64_t)DRIVER_COMPAT_X64_CODE_MAX +
                DRIVER_COMPAT_X64_DATA_MAX)
            image_bytes = (uint64_t)DRIVER_COMPAT_X64_CODE_MAX +
                          DRIVER_COMPAT_X64_DATA_MAX;
        storage_bytes = image_bytes + group->guest_heap_size +
            DRIVER_COMPAT_X64_STACK_SIZE + 15U;
        boundary_bytes = (profile->image_capacity + 7U) / 8U;
        total_bytes = (uint64_t)group_align_page(storage_bytes) +
                      boundary_bytes;
        if (!total_bytes || total_bytes > UINT32_MAX ||
            group_map_range(group, total_bytes, &region) != 0)
            return -1;
        member->profile = profile;
        member->image_capacity = profile->image_capacity;
        member->guest_memory = region;
        member->guest_memory_capacity = (uint32_t)storage_bytes;
        member->instruction_boundaries =
            region + group_align_page(storage_bytes);
        member->instruction_boundary_capacity = (uint32_t)boundary_bytes;
        member->instance.external_guest_memory = region;
        member->instance.external_guest_memory_capacity =
            (uint32_t)storage_bytes;
        member->instance.external_instruction_boundaries =
            member->instruction_boundaries;
        member->instance.external_instruction_boundary_capacity =
            member->instruction_boundary_capacity;
        if (driver_compat_x64_set_guest_heap_size(
                &member->instance, group->guest_heap_size) != 0)
            return -1;
        if (profile->image_capacity > max_image_capacity)
            max_image_capacity = profile->image_capacity;
    }
    if (!max_image_capacity || max_image_capacity > UINT32_MAX / 2U)
        return -1;
    scratch_bytes = (uint64_t)max_image_capacity * 2U;
    if (group_map_range(group, scratch_bytes, &group->scratch_code) != 0)
        return -1;
    group->scratch_data = group->scratch_code + max_image_capacity;
    group->scratch_capacity = max_image_capacity;
    uint32_t shared_data_bytes = 0U;
    for (uint32_t i = 0; i < group->profile->export_count; ++i) {
        const driver_compat_linux_group_export_profile_t *entry =
            &group->profile->exports[i];
        if (entry->symbol_type !=
            DRIVER_COMPAT_LINUX_GROUP_SYMBOL_OBJECT)
            continue;
        uint32_t end = entry->shared_data_offset + entry->symbol_size;
        if (end > shared_data_bytes) shared_data_bytes = end;
    }
    if (shared_data_bytes) {
        if (shared_data_bytes > DRIVER_COMPAT_LINUX_GROUP_SHARED_DATA_MAX_BYTES ||
            group_map_range(group, shared_data_bytes, &group->shared_data) != 0)
            return -1;
        group->shared_data_capacity = shared_data_bytes;
        group->shared_data_guest_base =
            (uint32_t)DRIVER_COMPAT_LINUX_GROUP_SHARED_DATA_GUEST_BASE;
        for (uint32_t i = 0; i < shared_data_bytes; ++i)
            group->shared_data[i] = 0U;
    }
    return 0;
}

static int group_install_shared_aliases(
    driver_compat_linux_group_t *group,
    driver_compat_linux_group_member_t *member) {
    if (!group || !member || !member->loaded) return -1;
    for (uint32_t i = 0; i < group->profile->export_count; ++i) {
        const driver_compat_linux_group_export_profile_t *entry =
            &group->profile->exports[i];
        if (entry->symbol_type !=
            DRIVER_COMPAT_LINUX_GROUP_SYMBOL_OBJECT)
            continue;
        if (!group->shared_data ||
            driver_compat_x64_shared_data_region_install(
                &member->instance,
                DRIVER_COMPAT_LINUX_GROUP_SHARED_DATA_GUEST_BASE +
                    entry->shared_data_offset,
                entry->symbol_size,
                group->shared_data + entry->shared_data_offset,
                (uint8_t)entry->shared_data_permissions) != 0)
            return -1;
        group->shared_data_alias_count++;
    }
    return 0;
}

static int group_release_memory(driver_compat_linux_group_t *group) {
    int failed = 0;
    if (!group) return -1;
    if (group->segment_count > DRIVER_COMPAT_LINUX_GROUP_MEMORY_SEGMENT_MAX)
        return -1;
    for (uint32_t i = group->segment_count; i > 0; --i) {
        driver_compat_linux_group_segment_t *segment =
            &group->segments[i - 1U];
        if (!segment->mapped) {
            if (segment->virtual_base || segment->cap_handle ||
                segment->pages)
                failed = 1;
            continue;
        }
        if (segment->mapped != 1U || !segment->virtual_base ||
            (int64_t)syscall2(SYS_MEMOBJ_UNMAP, segment->cap_handle,
                              segment->virtual_base) != 0) {
            failed = 1;
            continue;
        }
        segment->mapped = 0;
        if ((int64_t)syscall2(SYS_CAP_REVOKE, segment->cap_handle,
                              CAP_READ | CAP_WRITE | CAP_GRANT) != 0) {
            failed = 1;
            continue;
        }
        *segment = (driver_compat_linux_group_segment_t){0};
    }
    if (!failed) group->segment_count = 0;
    group->scratch_code = 0;
    group->scratch_data = 0;
    group->scratch_capacity = 0;
    group->shared_data = 0;
    group->shared_data_capacity = 0;
    group->shared_data_guest_base = 0;
    group->shared_data_alias_count = 0;
    uint32_t member_count = group->profile
        ? group->profile->module_count : 0U;
    for (uint32_t i = 0; i < member_count; ++i) {
        group->members[i].guest_memory = 0;
        group->members[i].guest_memory_capacity = 0;
        group->members[i].instruction_boundaries = 0;
        group->members[i].instruction_boundary_capacity = 0;
    }
    return failed ? -1 : 0;
}

static int group_export_dispatch(void *context, uint32_t shim_id,
                                 const driver_compat_x64_instance_t *guest,
                                 uint64_t *return_value) {
    driver_compat_linux_group_t *group =
        (driver_compat_linux_group_t *)context;
    driver_compat_linux_group_export_t *export_entry = 0;
    driver_compat_linux_group_member_t *target;
    driver_compat_linux_module_t *target_module;
    uint64_t arguments[6] = {0};
    uint64_t deadline;
    uint64_t result = 0;
    int failed = 0;
    if (!group || !guest || !return_value || !group->profile ||
        group->callback_depth >= DRIVER_COMPAT_LINUX_GROUP_CALLBACK_MAX_DEPTH ||
        !group->step)
        return -1;
    for (uint32_t i = 0; i < group->profile->export_count; ++i) {
        if (group->exports[i].shim_id == shim_id) {
            export_entry = &group->exports[i];
            break;
        }
    }
    if (!export_entry || !export_entry->resolved ||
        export_entry->provider_index >= group->profile->module_count)
        return -1;
    target = &group->members[export_entry->provider_index];
    target_module = &target->module;
    if (!target->loaded ||
        target_module->state != DRIVER_COMPAT_LINUX_MODULE_ACTIVE ||
        target_module->instance != &target->instance ||
        target->instance.state != DRIVER_COMPAT_X64_HALTED ||
        export_entry->symbol_type !=
            DRIVER_COMPAT_LINUX_GROUP_SYMBOL_FUNCTION ||
        !export_entry->guest_offset)
        return -1;
    arguments[0] = guest->gpr[DRIVER_COMPAT_X64_RDI];
    arguments[1] = guest->gpr[DRIVER_COMPAT_X64_RSI];
    arguments[2] = guest->gpr[DRIVER_COMPAT_X64_RDX];
    arguments[3] = guest->gpr[DRIVER_COMPAT_X64_RCX];
    arguments[4] = guest->gpr[DRIVER_COMPAT_X64_R8];
    arguments[5] = guest->gpr[DRIVER_COMPAT_X64_R9];
    deadline = syscall1(SYS_CLOCK_TICKS, 0U);
    deadline = deadline > UINT64_MAX - LINUX_GROUP_CALLBACK_TICKS
        ? UINT64_MAX : deadline + LINUX_GROUP_CALLBACK_TICKS;
    group->callback_depth++;
    if (driver_compat_linux_module_invoke_callback(
            target_module, export_entry->guest_offset, arguments,
            LINUX_GROUP_CALLBACK_FUEL) != 0)
        failed = 1;
    while (!failed &&
           target_module->state ==
               DRIVER_COMPAT_LINUX_MODULE_CALLBACK_RUNNING) {
        if (syscall1(SYS_CLOCK_TICKS, 0U) >= deadline) {
            failed = 1;
            break;
        }
        driver_compat_linux_module_step_result_t step_result =
            group->step(group->step_context, target_module);
        if (syscall1(SYS_CLOCK_TICKS, 0U) >= deadline) {
            failed = 1;
            break;
        }
        if (step_result == DRIVER_COMPAT_LINUX_MODULE_STEP_FAILED ||
            step_result == DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR) {
            failed = 1;
            break;
        }
        if (step_result != DRIVER_COMPAT_LINUX_MODULE_STEP_CALLBACK_COMPLETE)
            (void)syscall1(SYS_YIELD, 0);
    }
    if (!failed &&
        driver_compat_linux_module_take_callback_result(
            target_module, &result) != 0)
        failed = 1;
    group->callback_depth--;
    if (failed) return -1;
    *return_value = result;
    return 0;
}

int driver_compat_linux_group_prepare(
    driver_compat_linux_group_t *group,
    const driver_compat_linux_group_profile_t *profile,
    driver_compat_linux_shim_binding_t *binding,
    driver_compat_linux_runner_context_t *runner,
    const uint8_t *bundle, uint64_t bundle_size,
    uint32_t guest_heap_size, uint32_t guest_memory_broker_cap,
    driver_compat_linux_group_step_fn_t step, void *step_context) {
    /* Fail closed before reading the profile or mutating the shared binding and
     * runner context.  See the file header for the unresolved shared-VM and
     * ownership work; group packaging is rejected by the build scripts. */
    (void)group;
    (void)profile;
    (void)binding;
    (void)runner;
    (void)bundle;
    (void)bundle_size;
    (void)guest_heap_size;
    (void)guest_memory_broker_cap;
    (void)step;
    (void)step_context;
    return -1;

    if (!group || group->state != DRIVER_COMPAT_LINUX_GROUP_EMPTY ||
        !binding || !runner || !profile || !group_profile_valid(profile) ||
        guest_memory_broker_cap >= CAP_HANDLE_LIMIT ||
        guest_heap_size < DRIVER_COMPAT_X64_HEAP_SIZE ||
        guest_heap_size > DRIVER_COMPAT_X64_HEAP_MAX || !step ||
        group_range_overlaps(group, sizeof(*group), profile,
                             sizeof(*profile)) ||
        group_range_overlaps(group, sizeof(*group), profile->modules,
                             (uint64_t)profile->module_count *
                                 sizeof(*profile->modules)) ||
        group_range_overlaps(group, sizeof(*group), profile->exports,
                             (uint64_t)profile->export_count *
                                 sizeof(*profile->exports)) ||
        group_range_overlaps(group, sizeof(*group), binding,
                             sizeof(*binding)) ||
        group_range_overlaps(group, sizeof(*group), runner,
                             sizeof(*runner)) ||
        group_range_overlaps(group, sizeof(*group), bundle, bundle_size))
        return -1;
    *group = (driver_compat_linux_group_t)DRIVER_COMPAT_LINUX_GROUP_INIT;
    group->profile = profile;
    group->binding = binding;
    group->runner = runner;
    group->bundle = bundle;
    group->bundle_size = bundle_size;
    group->guest_memory_broker_cap = guest_memory_broker_cap;
    group->guest_heap_size = guest_heap_size;
    group->step = step;
    group->step_context = step_context;
    group->state = DRIVER_COMPAT_LINUX_GROUP_LOADING;
    if (!group_bundle_layout_valid(group) ||
        group_allocate_guest_memory(group) != 0)
        goto fail;
    for (uint32_t i = 0; i < profile->export_count; ++i) {
        group->exports[i] = (driver_compat_linux_group_export_t){
            .name = profile->exports[i].name,
            .name_length = profile->exports[i].name_length,
            .provider_index = profile->exports[i].provider_index,
            .crc = profile->exports[i].crc,
            .flags = profile->exports[i].flags,
            .name_space = profile->exports[i].name_space,
            .namespace_length = profile->exports[i].namespace_length,
            .shim_id = DRIVER_COMPAT_LINUX_GROUP_SHIM_ID_BASE + i,
            .symbol_type = profile->exports[i].symbol_type,
            .symbol_size = profile->exports[i].symbol_size,
            .shared_data_alignment =
                profile->exports[i].shared_data_alignment,
            .shared_data_offset = profile->exports[i].shared_data_offset,
            .shared_data_permissions =
                profile->exports[i].shared_data_permissions,
            .shared_guest_address =
                profile->exports[i].symbol_type ==
                    DRIVER_COMPAT_LINUX_GROUP_SYMBOL_OBJECT
                    ? DRIVER_COMPAT_LINUX_GROUP_SHARED_DATA_GUEST_BASE +
                          profile->exports[i].shared_data_offset
                    : 0U,
        };
    }
    binding->group_module_count = profile->module_count;
    binding->group_exports = group->exports;
    binding->group_export_count = profile->export_count;
    binding->group_export_handler = group_export_dispatch;
    binding->group_export_context = group;
    for (uint32_t i = 0; i < profile->module_count; ++i) {
        const driver_compat_linux_group_module_profile_t *module_profile =
            &profile->modules[i];
        driver_compat_linux_group_member_t *member = &group->members[i];
        binding->group_module_index = i;
        member->profile = module_profile;
        member->image_capacity = module_profile->image_capacity;
        member->instance.external_guest_memory =
            member->guest_memory;
        member->instance.external_guest_memory_capacity =
            member->guest_memory_capacity;
        member->instance.external_instruction_boundaries =
            member->instruction_boundaries;
        member->instance.external_instruction_boundary_capacity =
            member->instruction_boundary_capacity;
        if (driver_compat_linux_module_load(
                &member->module, binding, &member->instance,
                bundle + module_profile->offset, module_profile->size,
                group->scratch_code, member->image_capacity,
                group->scratch_data, member->image_capacity) != 0)
            goto fail;
        member->loaded = 1U;
        group->loaded_count++;
        if (group_install_shared_aliases(group, member) != 0 ||
            member->module.image_info.code_size >
                member->image_capacity ||
            member->module.image_info.data_size >
                member->image_capacity ||
            (uint64_t)member->module.image_info.code_size +
                    member->module.image_info.data_size >
                member->image_capacity ||
            !group_module_version_matches(module_profile,
                                          &member->module) ||
            group_export_resolve(group, i) != 0)
            goto fail;
    }
    group->state = DRIVER_COMPAT_LINUX_GROUP_LOADED;
    return 0;

fail:
    binding->group_module_index = 0;
    binding->group_module_count = 0;
    binding->group_exports = 0;
    binding->group_export_count = 0;
    binding->group_export_handler = 0;
    binding->group_export_context = 0;
    (void)driver_compat_linux_group_destroy(group);
    group->state = DRIVER_COMPAT_LINUX_GROUP_FAILED;
    return -1;
}

static int group_stop_module(driver_compat_linux_group_t *group,
                             uint32_t index, uint64_t fuel,
                             uint64_t deadline_ticks,
                             driver_compat_linux_group_step_fn_t step,
                             void *step_context) {
    driver_compat_linux_group_member_t *member;
    if (!group || !group->profile || !step ||
        index >= group->profile->module_count)
        return -1;
    member = &group->members[index];
    if (!member->loaded ||
        member->module.state != DRIVER_COMPAT_LINUX_MODULE_ACTIVE)
        return -1;
    if (driver_compat_linux_module_stop(&member->module, fuel) != 0)
        return -1;
    while (member->module.state == DRIVER_COMPAT_LINUX_MODULE_STOPPING) {
        if (syscall1(SYS_CLOCK_TICKS, 0U) >= deadline_ticks) return -1;
        driver_compat_linux_module_step_result_t result =
            step(step_context, &member->module);
        if (syscall1(SYS_CLOCK_TICKS, 0U) >= deadline_ticks) return -1;
        if (result == DRIVER_COMPAT_LINUX_MODULE_STEP_FAILED ||
            result == DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR)
            return -1;
        if (result == DRIVER_COMPAT_LINUX_MODULE_STEP_STOPPED) break;
        if (result != DRIVER_COMPAT_LINUX_MODULE_STEP_YIELDED)
            return -1;
        (void)syscall1(SYS_YIELD, 0);
    }
    return member->module.state == DRIVER_COMPAT_LINUX_MODULE_STOPPED
        ? 0 : -1;
}

int driver_compat_linux_group_initialize(
    driver_compat_linux_group_t *group, uint64_t fuel,
    uint64_t deadline_ticks, driver_compat_linux_group_step_fn_t step,
    void *step_context) {
    if (!group || group->state != DRIVER_COMPAT_LINUX_GROUP_LOADED ||
        !group->profile || !step)
        return -1;
    group->step = step;
    group->step_context = step_context;
    group->failed_index = 0;
    group->state = DRIVER_COMPAT_LINUX_GROUP_INITIALIZING;
    for (uint32_t i = 0; i < group->profile->module_count; ++i) {
        driver_compat_linux_group_member_t *member = &group->members[i];
        if (!member->loaded ||
            member->module.state != DRIVER_COMPAT_LINUX_MODULE_LOADED)
            goto fail;
        group->failed_index = i;
        if (driver_compat_linux_module_start(&member->module, fuel) != 0)
            goto fail;
        while (member->module.state ==
               DRIVER_COMPAT_LINUX_MODULE_INITIALIZING) {
            if (syscall1(SYS_CLOCK_TICKS, 0U) >= deadline_ticks)
                goto fail;
            driver_compat_linux_module_step_result_t result =
                step(step_context, &member->module);
            if (syscall1(SYS_CLOCK_TICKS, 0U) >= deadline_ticks)
                goto fail;
            if (result == DRIVER_COMPAT_LINUX_MODULE_STEP_FAILED ||
                result == DRIVER_COMPAT_LINUX_MODULE_STEP_ERROR)
                goto fail;
            if (result == DRIVER_COMPAT_LINUX_MODULE_STEP_INITIALIZED)
                break;
            if (result != DRIVER_COMPAT_LINUX_MODULE_STEP_YIELDED)
                goto fail;
            (void)syscall1(SYS_YIELD, 0);
        }
        if (member->module.state != DRIVER_COMPAT_LINUX_MODULE_ACTIVE)
            goto fail;
        group->initialized_count++;
    }
    group->state = DRIVER_COMPAT_LINUX_GROUP_ACTIVE;
    return 0;

fail:
    group->state = DRIVER_COMPAT_LINUX_GROUP_FAILED;
    return -1;
}

int driver_compat_linux_group_stop_all(
    driver_compat_linux_group_t *group, uint64_t fuel,
    uint64_t deadline_ticks, driver_compat_linux_group_step_fn_t step,
    void *step_context) {
    int failed = 0;
    if (!group || !group->profile || !step ||
        (group->state != DRIVER_COMPAT_LINUX_GROUP_ACTIVE &&
         group->state != DRIVER_COMPAT_LINUX_GROUP_STOPPED))
        return -1;
    group->state = DRIVER_COMPAT_LINUX_GROUP_STOPPING;
    for (uint32_t i = group->profile->module_count; i > 0; --i) {
        driver_compat_linux_group_member_t *member =
            &group->members[i - 1U];
        if (member->module.state == DRIVER_COMPAT_LINUX_MODULE_ACTIVE) {
            if (group_stop_module(group, i - 1U, fuel, deadline_ticks,
                                  step, step_context) != 0) {
                failed = 1;
                break;
            }
        } else if (member->module.state !=
                       DRIVER_COMPAT_LINUX_MODULE_STOPPED &&
                   member->module.state !=
                       DRIVER_COMPAT_LINUX_MODULE_LOADED &&
                   member->module.state !=
                       DRIVER_COMPAT_LINUX_MODULE_FAILED) {
            failed = 1;
            break;
        }
    }
    group->state = failed ? DRIVER_COMPAT_LINUX_GROUP_FAILED
                          : DRIVER_COMPAT_LINUX_GROUP_STOPPED;
    return failed ? -1 : 0;
}

int driver_compat_linux_group_stop_active(
    driver_compat_linux_group_t *group, uint64_t fuel,
    uint64_t deadline_ticks, driver_compat_linux_group_step_fn_t step,
    void *step_context) {
    int failed = 0;
    if (!group || !group->profile || !step) return -1;
    for (uint32_t i = group->profile->module_count; i > 0; --i) {
        driver_compat_linux_group_member_t *member =
            &group->members[i - 1U];
        if (member->module.state != DRIVER_COMPAT_LINUX_MODULE_ACTIVE)
            continue;
        if (group_stop_module(group, i - 1U, fuel, deadline_ticks,
                              step, step_context) != 0) {
            failed = 1;
            break;
        }
    }
    return failed ? -1 : 0;
}

int driver_compat_linux_group_destroy(driver_compat_linux_group_t *group) {
    int failed = 0;
    uint32_t member_count;
    if (!group || !group->profile) return group ? 0 : -1;
    member_count = group->profile->module_count;
    if (member_count > DRIVER_COMPAT_LINUX_GROUP_MODULE_MAX ||
        group->profile->export_count >
            DRIVER_COMPAT_LINUX_GROUP_EXPORT_MAX)
        return -1;
    for (uint32_t i = member_count; i > 0; --i) {
        driver_compat_linux_group_member_t *member =
            &group->members[i - 1U];
        if (!member->loaded &&
            member->module.state == DRIVER_COMPAT_LINUX_MODULE_EMPTY)
            continue;
        if (member->module.state == DRIVER_COMPAT_LINUX_MODULE_ACTIVE ||
            member->module.state ==
                DRIVER_COMPAT_LINUX_MODULE_INITIALIZING ||
            member->module.state ==
                DRIVER_COMPAT_LINUX_MODULE_STOPPING ||
            member->module.state ==
                DRIVER_COMPAT_LINUX_MODULE_CALLBACK_RUNNING) {
            if (driver_compat_linux_module_abort(&member->module) != 0)
                failed = 1;
        } else if (driver_compat_linux_module_destroy(
                       &member->module) != 0) {
            failed = 1;
        }
        member->loaded = 0;
    }
    if (group->binding) {
        group->binding->group_module_index = 0;
        group->binding->group_module_count = 0;
        group->binding->group_exports = 0;
        group->binding->group_export_count = 0;
        group->binding->group_export_handler = 0;
        group->binding->group_export_context = 0;
    }
    if (group_release_memory(group) != 0) failed = 1;
    if (!failed) *group = (driver_compat_linux_group_t)
        DRIVER_COMPAT_LINUX_GROUP_INIT;
    return failed ? -1 : 0;
}

const driver_compat_linux_module_t *driver_compat_linux_group_module_at(
    const driver_compat_linux_group_t *group, uint32_t index) {
    if (!group || !group->profile ||
        index >= group->profile->module_count)
        return 0;
    return &group->members[index].module;
}

driver_compat_x64_instance_t *driver_compat_linux_group_instance_at(
    driver_compat_linux_group_t *group, uint32_t index) {
    if (!group || !group->profile ||
        index >= group->profile->module_count)
        return 0;
    return &group->members[index].instance;
}
