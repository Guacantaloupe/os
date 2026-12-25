#include "driver_compat_windows_module.h"
#include "driver_compat_windows_srb.h"
#include "driver_compat_windows_storport_layout.h"
#include "../src/arch/x86_64/pe.h"

#include "driver_dma.h"

#define WINDOWS_STORPORT_CONFIG_INFO_SIZE \
    DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_SIZE
#define WINDOWS_STORPORT_AGAIN_OFFSET 0U
#define WINDOWS_STORPORT_RETURN_NOT_FOUND 0U
#define WINDOWS_STORPORT_RETURN_FOUND 1U
#define WINDOWS_STORPORT_RETURN_BAD_CONFIG 3U
#define WINDOWS_STORPORT_SRB_SIZE 0x58U
#define X64_RFLAGS_IF 0x200ULL

static int module_range_overlaps(const void *left, uint64_t left_size,
                                 const void *right, uint64_t right_size) {
    uintptr_t left_start = (uintptr_t)left;
    uintptr_t right_start = (uintptr_t)right;
    if (!left_size || !right_size) return 0;
    if (!left || !right || left_size > UINTPTR_MAX - left_start ||
        right_size > UINTPTR_MAX - right_start)
        return 1;
    return left_start < right_start + (uintptr_t)right_size &&
           right_start < left_start + (uintptr_t)left_size;
}

static int module_guest_ranges_overlap(uint64_t left, uint64_t left_size,
                                      uint64_t right, uint64_t right_size) {
    if (!left_size || !right_size) return 0;
    if (!left || !right || left > UINT64_MAX - left_size ||
        right > UINT64_MAX - right_size)
        return 1;
    return left < right + right_size && right < left + left_size;
}

static int binding_valid(const driver_compat_windows_shim_binding_t *binding) {
    return driver_compat_windows_shim_binding_validate(binding);
}

static int windows_module_ascii_equal(const char *value,
                                      const char *expected) {
    if (!value || !expected) return 0;
    for (uint32_t i = 0U;; ++i) {
        if (value[i] != expected[i]) return 0;
        if (!value[i]) return 1;
    }
}

typedef struct {
    int found;
} windows_module_se_exports_scan_t;

static int windows_module_se_exports_visitor(
    void *context, const char *module_name, const char *symbol_name,
    uint16_t ordinal, uint32_t iat_rva) {
    windows_module_se_exports_scan_t *scan = context;
    (void)ordinal;
    (void)iat_rva;
    if (scan && symbol_name &&
        windows_module_ascii_equal(symbol_name, "SeExports") &&
        driver_compat_windows_shim_kernel_module_name(module_name))
        scan->found = 1;
    return 0;
}

/* Return 1 when the validated image has an ntoskrnl.exe!SeExports import,
 * 0 when it does not, and -1 when the PE import walk fails. */
static int windows_module_se_exports_imported(const void *file_image,
                                              uint64_t file_size) {
    pe64_image_info_t info;
    windows_module_se_exports_scan_t scan = {0};
    if (!file_image || !file_size ||
        pe64_inspect_image(file_image, file_size, &info) != 0 ||
        pe64_visit_imports(file_image, file_size, &info,
                           windows_module_se_exports_visitor, &scan) != 0)
        return -1;
    return scan.found;
}

static int module_binding_valid(const driver_compat_windows_module_t *module) {
    return module && module->instance && binding_valid(&module->binding) &&
           module->instance->hostcall_profile_id == module->binding.profile_id;
}

static int module_guest_cstring_valid(
    const driver_compat_x64_instance_t *instance, uint64_t address,
    uint32_t *length_out) {
    if (length_out) *length_out = 0;
    if (!address) return 1;
    for (uint32_t i = 0; i < 256U; ++i) {
        uint8_t value;
        if (address > UINT64_MAX - i ||
            !driver_compat_x64_guest_range_accessible(
                instance, address + i, sizeof(value),
                DRIVER_COMPAT_X64_MEMORY_READ) ||
            driver_compat_x64_guest_copy_from(
                instance, address + i, &value, sizeof(value)) != 0)
            return 0;
        if (!value) {
            if (length_out) *length_out = i + 1U;
            return 1;
        }
    }
    return 0;
}

static int module_guest_dma_range_valid(
    const driver_compat_x64_instance_t *instance, uint64_t address,
    uint32_t length) {
    uint64_t end;
    if (!instance || !address || !length || address > UINT64_MAX - length ||
        instance->dma_region_count > DRIVER_COMPAT_X64_DMA_REGION_MAX)
        return 0;
    end = address + length;
    for (uint32_t i = 0; i < instance->dma_region_count; ++i) {
        const driver_compat_x64_dma_region_t *region =
            &instance->dma_regions[i];
        if (region->size && region->guest_base <= UINT64_MAX - region->size &&
            address >= region->guest_base &&
            end <= region->guest_base + region->size)
            return 1;
    }
    return 0;
}

static int module_instance_disjoint(const driver_compat_windows_module_t *module) {
    const driver_compat_x64_instance_t *instance;
    if (!module || !(instance = module->instance)) return 0;
    return !module_range_overlaps(module, sizeof(*module), instance,
                                  sizeof(*instance)) &&
           !module_range_overlaps(module, sizeof(*module),
                                  instance->external_guest_memory,
                                  instance->external_guest_memory_capacity) &&
           !module_range_overlaps(module, sizeof(*module),
                                  instance->external_instruction_boundaries,
                                  instance->external_instruction_boundary_capacity);
}

static int module_pnp_irp_success(
    const driver_compat_windows_module_t *module) {
    uint8_t irp_header[0xD0U];
    uint8_t io_status[16];
    uint32_t status;
    uint64_t information;
    uint64_t current_stack = 0;
    if (!module || !module->instance ||
        module->io_context.irp_address > UINT64_MAX - sizeof(irp_header) ||
        !driver_compat_x64_guest_range_accessible(
            module->instance, module->io_context.irp_address,
            sizeof(irp_header), DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(
            module->instance, module->io_context.irp_address, irp_header,
            sizeof(irp_header)) != 0 ||
        !driver_compat_x64_guest_range_accessible(
            module->instance, module->io_context.irp_address + 0x30U,
            sizeof(io_status), DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_copy_from(
            module->instance, module->io_context.irp_address + 0x30U,
            io_status, sizeof(io_status)) != 0)
        return 0;
    for (uint32_t i = 0; i < sizeof(current_stack); ++i)
        current_stack |= (uint64_t)irp_header[0xB8U + i] << (8U * i);
    status = (uint32_t)io_status[0] |
             ((uint32_t)io_status[1] << 8U) |
             ((uint32_t)io_status[2] << 16U) |
             ((uint32_t)io_status[3] << 24U);
    information = (uint64_t)io_status[8] |
                  ((uint64_t)io_status[9] << 8U) |
                  ((uint64_t)io_status[10] << 16U) |
                  ((uint64_t)io_status[11] << 24U) |
                  ((uint64_t)io_status[12] << 32U) |
                  ((uint64_t)io_status[13] << 40U) |
                  ((uint64_t)io_status[14] << 48U) |
                  ((uint64_t)io_status[15] << 56U);
    return status == 0U && information == 0U &&
           irp_header[0x42U] == 2U && irp_header[0x43U] == 2U &&
           current_stack == module->io_context.irp_address + 0xD0U + 0x48U;
}

static int module_driver_has_device(
    const driver_compat_windows_module_t *module, uint64_t wanted) {
    for (uint32_t index = 0;
         index < DRIVER_COMPAT_X64_HEAP_ALLOCATION_MAX; ++index) {
        uint64_t device = 0;
        uint32_t count = 0, type = 0, characteristics = 0, flags = 0;
        int rc = driver_compat_windows_shim_device_info(
            &module->binding, module->instance,
            module->entry_context.driver_object, index,
            &device, &count, &type, &characteristics, &flags);
        (void)count;
        (void)type;
        (void)characteristics;
        (void)flags;
        if (rc < 0) return -1;
        if (rc > 0) return 0;
        if (device == wanted) return 1;
    }
    return -1;
}

/* Discovery may initialize adapter DPCs before reporting that no adapter was
 * found. Discard those registrations before a subsequent discovery attempt. */
static int module_discard_discovery_dpcs(
    driver_compat_windows_driver_context_t *context, uint64_t extension) {
    uint32_t kept = 0U;
    if (!context || !extension ||
        context->dpc_count > DRIVER_COMPAT_WINDOWS_DPC_MAX) return -1;
    for (uint32_t i = 0; i < context->dpc_count; ++i) {
        const driver_compat_windows_dpc_entry_t *entry = &context->dpcs[i];
        if (entry->kind == 1U && entry->deferred_context == extension &&
            (entry->pending || entry->running)) return -1;
    }
    for (uint32_t i = 0; i < context->dpc_count; ++i) {
        driver_compat_windows_dpc_entry_t entry = context->dpcs[i];
        if (entry.kind == 1U && entry.deferred_context == extension) continue;
        context->dpcs[kept++] = entry;
    }
    for (uint32_t i = kept; i < context->dpc_count; ++i)
        context->dpcs[i] = (driver_compat_windows_dpc_entry_t){0};
    context->dpc_count = kept;
    return 0;
}

static void module_mark_failed(driver_compat_windows_module_t *module) {
    if (!module) return;
    if (module->binding.driver_context) {
        driver_compat_windows_driver_context_t *context =
            module->binding.driver_context;
        context->storport_find_adapter_active = 0U;
        context->storport_adapter_extension = 0U;
        context->storport_find_adapter_device_extension = 0U;
        context->storport_find_adapter_config_information = 0U;
        context->storport_initialize_active = 0U;
        context->storport_active_srb = 0U;
        context->storport_request_active = 0U;
        context->storport_request_completed = 0U;
        context->storport_request_data_guest = 0U;
        context->storport_request_data_iova = 0U;
        context->storport_request_sg_list = 0U;
        context->storport_request_data_length = 0U;
        context->storport_request_extension_guest = 0U;
        context->storport_request_extension_iova = 0U;
        context->storport_request_extension_size = 0U;
        context->storport_request_physical_address_used = 0U;
    }
    if (module->io_context.major_function ==
            DRIVER_COMPAT_WINDOWS_MAJOR_PNP &&
        module->binding.driver_context) {
        driver_compat_windows_driver_context_t *context =
            module->binding.driver_context;
        context->pnp_started = context->attached_device_object ? 0U : 4U;
    }
    if (module->binding.operation_context == &module->io_context)
        module->binding.operation_context = 0;
    module->io_context.active = 0;
    module->state = DRIVER_COMPAT_WINDOWS_MODULE_FAILED;
}

int driver_compat_windows_module_load(
    driver_compat_windows_module_t *module,
    const driver_compat_windows_shim_binding_t *binding,
    driver_compat_x64_instance_t *instance,
    uint8_t *guest_storage, uint32_t guest_storage_capacity,
    uint8_t *boundary_storage, uint32_t boundary_storage_capacity,
    const void *file_image, uint64_t file_size) {
    driver_compat_windows_shim_binding_t binding_copy;
    uint32_t entry_rva = 0;

    if (!module || module->state != DRIVER_COMPAT_WINDOWS_MODULE_EMPTY ||
        module->instance || module->entry_rva || module->entry_status ||
        module->dispatch_status || module->dispatch_result_ready ||
        module->start_device_status || module->start_device_result_ready ||
        module->remove_device_status || module->remove_device_result_ready ||
        module->storport_find_adapter_status ||
        module->storport_find_adapter_result_ready ||
        module->storport_find_adapter_again_address ||
        module->storport_initialize_status ||
        module->storport_initialize_result_ready ||
        module->storport_initialize_irql ||
        module->storport_interrupt_status ||
        module->storport_interrupt_result_ready ||
        module->storport_interrupt_irql ||
        module->storport_control_status ||
        module->storport_control_result_ready ||
        module->storport_filter_active ||
        module->storport_start_io_status ||
        module->storport_start_io_result_ready ||
        module->storport_start_io_irql ||
        module->windows_se_exports_installed ||
        module->io_context.magic || module->binding.operation_context ||
        module->binding.profile_id || !binding_valid(binding) || !instance ||
        !guest_storage || !boundary_storage || !file_image || !file_size ||
        module_range_overlaps(module, sizeof(*module), binding,
                              sizeof(*binding)) ||
        module_range_overlaps(module, sizeof(*module), instance,
                              sizeof(*instance)) ||
        module_range_overlaps(module, sizeof(*module),
                              instance->external_guest_memory,
                              instance->external_guest_memory_capacity) ||
        module_range_overlaps(module, sizeof(*module),
                              instance->external_instruction_boundaries,
                              instance->external_instruction_boundary_capacity) ||
        module_range_overlaps(module, sizeof(*module), guest_storage,
                              guest_storage_capacity) ||
        module_range_overlaps(module, sizeof(*module), boundary_storage,
                              boundary_storage_capacity) ||
        module_range_overlaps(module, sizeof(*module), file_image, file_size))
        return -1;

    binding_copy = *binding;
    static const uint32_t mgsra_allowlist_shim_ids[] = {
        DRIVER_COMPAT_WINDOWS_SHIM_RTL_GET_VERSION,
        DRIVER_COMPAT_WINDOWS_SHIM_KE_GET_CURRENT_IRQL,
    };
    int use_mgsra_prealloc =
        binding_copy.profile_id ==
        DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2;
    if (driver_compat_windows_pe_load_ex(
            instance, guest_storage, guest_storage_capacity,
            boundary_storage, boundary_storage_capacity, file_image,
            file_size, binding_copy.profile_id,
            driver_compat_windows_shim_resolve, &binding_copy,
            &entry_rva,
            use_mgsra_prealloc ? mgsra_allowlist_shim_ids : NULL,
            use_mgsra_prealloc
                ? (uint32_t)(sizeof(mgsra_allowlist_shim_ids) /
                             sizeof(mgsra_allowlist_shim_ids[0]))
                : 0U) != 0)
        return -1;

    int se_exports_imported =
        windows_module_se_exports_imported(file_image, file_size);
    if (se_exports_imported < 0) return -1;
    if (se_exports_imported &&
        driver_compat_windows_se_exports_install(
            instance, module->windows_se_exports_data,
            (uint32_t)sizeof(module->windows_se_exports_data)) != 0)
        return -1;

    module->binding = binding_copy;
    module->instance = instance;
    module->entry_context = (driver_compat_windows_entry_context_t){0};
    module->entry_result =
        (driver_compat_windows_driver_entry_result_t){0};
    module->io_context = (driver_compat_windows_io_context_t){0};
    module->entry_rva = entry_rva;
    module->entry_status = 0;
    module->dispatch_status = 0;
    module->add_device_status = 0;
    module->dispatch_result_ready = 0;
    module->add_device_result_ready = 0;
    module->start_device_status = 0;
    module->start_device_result_ready = 0;
    module->remove_device_status = 0;
    module->remove_device_result_ready = 0;
    module->storport_find_adapter_status = 0;
    module->storport_find_adapter_result_ready = 0;
    module->storport_find_adapter_again_address = 0;
    module->storport_initialize_status = 0;
    module->storport_initialize_result_ready = 0;
    module->storport_initialize_irql = 0;
    module->storport_interrupt_status = 0;
    module->storport_interrupt_result_ready = 0;
    module->storport_interrupt_irql = 0;
    module->storport_control_status = 0;
    module->storport_control_result_ready = 0;
    module->storport_filter_active = 0;
    module->storport_start_io_status = 0;
    module->storport_start_io_result_ready = 0;
    module->storport_start_io_irql = 0;
    module->windows_se_exports_installed =
        (uint8_t)se_exports_imported;
    module->state = DRIVER_COMPAT_WINDOWS_MODULE_LOADED;
    return 0;
}

int driver_compat_windows_module_start(
    driver_compat_windows_module_t *module,
    const uint16_t *service_name, uint32_t service_name_chars,
    uint64_t fuel) {
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_LOADED ||
        module->instance->state != DRIVER_COMPAT_X64_READY ||
        !service_name || service_name_chars > UINT32_MAX / sizeof(uint16_t) ||
        module_range_overlaps(module, sizeof(*module), service_name,
            (uint64_t)service_name_chars * sizeof(uint16_t)))
        return -1;

    if (driver_compat_windows_pe_start_driver_entry(
            module->instance, module->entry_rva, service_name,
            service_name_chars, fuel, &module->entry_context) != 0) {
        if (module->instance->state == DRIVER_COMPAT_X64_EMPTY)
            module->state = DRIVER_COMPAT_WINDOWS_MODULE_FAILED;
        return -1;
    }
    module->state = DRIVER_COMPAT_WINDOWS_MODULE_ENTRY_RUNNING;
    return 0;
}

static driver_compat_windows_module_step_result_t windows_module_step_impl(
    driver_compat_windows_module_t *module, driver_compat_code_cache_t *cache,
    uint8_t *generated_buffer, uint32_t buffer_capacity,
    uint64_t broker_cap, uint64_t staging_address, uint64_t code_address,
    int use_native) {
    driver_compat_x64_step_t step_result;
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        (module->state != DRIVER_COMPAT_WINDOWS_MODULE_ENTRY_RUNNING &&
         module->state != DRIVER_COMPAT_WINDOWS_MODULE_UNLOAD_RUNNING &&
         module->state != DRIVER_COMPAT_WINDOWS_MODULE_REQUEST_RUNNING &&
         module->state != DRIVER_COMPAT_WINDOWS_MODULE_ADD_DEVICE_RUNNING &&
         module->state != DRIVER_COMPAT_WINDOWS_MODULE_START_DEVICE_RUNNING &&
         module->state != DRIVER_COMPAT_WINDOWS_MODULE_REMOVE_DEVICE_RUNNING &&
         module->state !=
             DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_FIND_ADAPTER_RUNNING &&
         module->state !=
             DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_INITIALIZE_RUNNING &&
         module->state !=
             DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_PASSIVE_INITIALIZE_RUNNING &&
         module->state !=
             DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_TIMER_RUNNING &&
         module->state !=
             DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_INTERRUPT_RUNNING &&
         module->state !=
             DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_START_IO_RUNNING &&
         module->state !=
             DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_BUILD_IO_RUNNING &&
         module->state != DRIVER_COMPAT_WINDOWS_MODULE_DPC_RUNNING &&
         module->state != DRIVER_COMPAT_WINDOWS_MODULE_WORK_ITEM_RUNNING &&
         module->state !=
             DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_CONTROL_RUNNING))
        return DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR;
    if (module->instance->state != DRIVER_COMPAT_X64_RUNNING) {
        module_mark_failed(module);
        return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
    }

    step_result = use_native
        ? driver_compat_x64_step_native(
              module->instance, cache, generated_buffer, buffer_capacity,
              broker_cap, staging_address, code_address)
        : driver_compat_x64_step(module->instance);
    if (step_result == DRIVER_COMPAT_X64_STEP_HOSTCALL) {
        if (driver_compat_windows_shim_dispatch_hostcall(
                &module->binding, module->instance) != 0) {
            module_mark_failed(module);
            return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
        }
        return DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED;
    }
    if (step_result == DRIVER_COMPAT_X64_STEP_BLOCK)
        return DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED;
    if (step_result == DRIVER_COMPAT_X64_STEP_HALTED) {
        if (module->state == DRIVER_COMPAT_WINDOWS_MODULE_ENTRY_RUNNING) {
            if (driver_compat_windows_pe_collect_driver_entry(
                    module->instance, &module->entry_context,
                    &module->entry_result) != 0) {
                module_mark_failed(module);
                return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
            }
            module->entry_status = module->entry_result.ntstatus;
            if (module->entry_status < 0) {
                module_mark_failed(module);
                return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
            }
            if (module->binding.profile_id ==
                    DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2 &&
                driver_compat_windows_shim_finalize_driver_entry_devices(
                    &module->binding, module->instance,
                    module->entry_context.driver_object) != 0) {
                module_mark_failed(module);
                return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
            }
            module->state = DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE;
            return DRIVER_COMPAT_WINDOWS_MODULE_STEP_ACTIVE;
        }
        if (module->state ==
            DRIVER_COMPAT_WINDOWS_MODULE_REQUEST_RUNNING) {
            module->dispatch_status = (int32_t)(uint32_t)
                module->instance->gpr[DRIVER_COMPAT_X64_RAX];
            if (!module->io_context.active ||
                !module->io_context.completed ||
                (uint32_t)module->dispatch_status == 0x00000103U) {
                module_mark_failed(module);
                return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
            }
            module->binding.operation_context = 0;
            module->io_context.active = 0;
            module->dispatch_result_ready = 1U;
            module->state = DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE;
            return DRIVER_COMPAT_WINDOWS_MODULE_STEP_REQUEST_COMPLETE;
        }
        if (module->state ==
            DRIVER_COMPAT_WINDOWS_MODULE_ADD_DEVICE_RUNNING) {
            module->add_device_status = (int32_t)(uint32_t)
                module->instance->gpr[DRIVER_COMPAT_X64_RAX];
            module->add_device_result_ready = 1U;
            module->state = DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE;
            return DRIVER_COMPAT_WINDOWS_MODULE_STEP_ADD_DEVICE_COMPLETE;
        }
        if (module->state ==
            DRIVER_COMPAT_WINDOWS_MODULE_START_DEVICE_RUNNING) {
            driver_compat_windows_driver_context_t *driver_context =
                module->binding.driver_context;
            module->start_device_status = (int32_t)(uint32_t)
                module->instance->gpr[DRIVER_COMPAT_X64_RAX];
            if (!module->io_context.active ||
                module->io_context.lower_call_count != 1U ||
                module->io_context.io_status != 0 ||
                (uint32_t)module->start_device_status == 0x00000103U ||
                !driver_context ||
                (module->start_device_status >= 0 &&
                 !module_pnp_irp_success(module))) {
                module_mark_failed(module);
                return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
            }
            module->binding.operation_context = 0;
            module->io_context.active = 0;
            driver_context->pnp_started =
                module->start_device_status >= 0 ? 1U : 0U;
            module->start_device_result_ready = 1U;
            module->state = DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE;
            return DRIVER_COMPAT_WINDOWS_MODULE_STEP_START_DEVICE_COMPLETE;
        }
        if (module->state ==
            DRIVER_COMPAT_WINDOWS_MODULE_REMOVE_DEVICE_RUNNING) {
            driver_compat_windows_driver_context_t *driver_context =
                module->binding.driver_context;
            int fdo_present = module_driver_has_device(
                module, module->io_context.device_object);
            module->remove_device_status = (int32_t)(uint32_t)
                module->instance->gpr[DRIVER_COMPAT_X64_RAX];
            if (!module->io_context.active ||
                module->io_context.lower_call_count != 1U ||
                module->io_context.io_status != 0 ||
                module->remove_device_status != 0 || !driver_context ||
                driver_context->pnp_started != 3U ||
                driver_context->lower_device_object ||
                driver_context->attached_device_object ||
                driver_context->active_mapping_count ||
                driver_context->current_irql ||
                driver_context->spinlock_depth || driver_context->irql_depth ||
                fdo_present != 0 || !module_pnp_irp_success(module)) {
                module_mark_failed(module);
                return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
            }
            module->binding.operation_context = 0;
            module->io_context.active = 0;
            driver_context->pnp_started = 4U;
            module->remove_device_result_ready = 1U;
            module->state = DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE;
            return DRIVER_COMPAT_WINDOWS_MODULE_STEP_REMOVE_DEVICE_COMPLETE;
        }
        if (module->state ==
            DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_FIND_ADAPTER_RUNNING) {
            driver_compat_windows_driver_context_t *driver_context =
                module->binding.driver_context;
            uint64_t message_interrupt = 0U;
            uint32_t interrupt_sync_mode = 0U;
            uint8_t again = 0xFFU;
            uint32_t status = (uint32_t)
                module->instance->gpr[DRIVER_COMPAT_X64_RAX];
            if (!driver_context || !driver_context->storport.registered ||
                status > WINDOWS_STORPORT_RETURN_BAD_CONFIG ||
                !driver_compat_x64_guest_range_accessible(
                    module->instance,
                    module->storport_find_adapter_again_address,
                    sizeof(again), DRIVER_COMPAT_X64_MEMORY_READ) ||
                driver_compat_x64_guest_copy_from(
                    module->instance,
                    module->storport_find_adapter_again_address,
                    &again, sizeof(again)) != 0 ||
                again != 0U || driver_context->current_irql != 0U ||
                driver_context->spinlock_depth || driver_context->irql_depth ||
                !(module->instance->rflags & X64_RFLAGS_IF)) {
                module_mark_failed(module);
                return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
            }
            if (status == WINDOWS_STORPORT_RETURN_FOUND &&
                (driver_compat_x64_guest_copy_from(module->instance,
                    driver_context->storport_find_adapter_config_information +
                        DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_MESSAGE_INTERRUPT,
                    &message_interrupt, sizeof(message_interrupt)) != 0 ||
                 driver_compat_x64_guest_copy_from(module->instance,
                    driver_context->storport_find_adapter_config_information +
                        DRIVER_COMPAT_WINDOWS_STORPORT_CONFIG_INTERRUPT_SYNC_MODE,
                    &interrupt_sync_mode, sizeof(interrupt_sync_mode)) != 0 ||
                 interrupt_sync_mode >
                     DRIVER_COMPAT_WINDOWS_STORPORT_INTERRUPT_SYNC_PER_MESSAGE ||
                 (message_interrupt &&
                  (message_interrupt > UINT32_MAX ||
                   (module->instance->hostcall_count &&
                    message_interrupt >= module->instance->hostcall_thunk_start) ||
                   !driver_compat_x64_is_verified_entry(module->instance,
                                                       message_interrupt))))) {
                module_mark_failed(module);
                return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
            }
            if (status != WINDOWS_STORPORT_RETURN_FOUND &&
                module_discard_discovery_dpcs(driver_context,
                    driver_context->storport_find_adapter_device_extension) != 0) {
                module_mark_failed(module);
                return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
            }
            module->storport_find_adapter_status = status;
            module->storport_message_interrupt = message_interrupt;
            driver_context->storport_interrupt_sync_mode = interrupt_sync_mode;
            module->storport_find_adapter_result_ready = 1U;
            module->storport_find_adapter_again_address = 0U;
            driver_context->storport_adapter_extension =
                status == WINDOWS_STORPORT_RETURN_FOUND
                    ? driver_context->storport_find_adapter_device_extension
                    : 0U;
            driver_context->storport_find_adapter_active = 0U;
            driver_context->storport_find_adapter_device_extension = 0U;
            driver_context->storport_find_adapter_config_information = 0U;
            module->state = DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE;
            return DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_FIND_ADAPTER_COMPLETE;
        }
        if (module->state ==
            DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_INITIALIZE_RUNNING) {
            driver_compat_windows_driver_context_t *driver_context =
                module->binding.driver_context;
            uint32_t initialized = (uint8_t)
                module->instance->gpr[DRIVER_COMPAT_X64_RAX];
            if (!driver_context || initialized > 1U ||
                module->storport_initialize_result_ready ||
                module->storport_initialize_irql <=
                    DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL ||
                driver_context->current_irql !=
                    module->storport_initialize_irql ||
                driver_context->spinlock_depth ||
                driver_context->irql_depth != 1U ||
                !(module->instance->rflags & X64_RFLAGS_IF)) {
                module_mark_failed(module);
                return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
            }
            driver_context->storport_initialize_active = 0U;
            if (driver_compat_windows_shim_leave_guest_irql(
                    driver_context,
                    (uint8_t)module->storport_initialize_irql) != 0) {
                module_mark_failed(module);
                return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
            }
            module->storport_initialize_status = initialized;
            module->storport_initialize_result_ready = 1U;
            module->storport_initialize_irql = 0U;
            module->state = DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE;
            return DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_INITIALIZE_COMPLETE;
        }
        if (module->state == DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_PASSIVE_INITIALIZE_RUNNING) {
            driver_compat_windows_driver_context_t *driver_context =
                module->binding.driver_context;
            uint32_t initialized = (uint8_t)
                module->instance->gpr[DRIVER_COMPAT_X64_RAX];
            if (!driver_context || initialized > 1U ||
                !driver_context->storport_passive_initialize_enabled ||
                driver_context->current_irql ||
                driver_context->spinlock_depth || driver_context->irql_depth ||
                module->storport_passive_initialize_result_ready ||
                !(module->instance->rflags & X64_RFLAGS_IF)) {
                module_mark_failed(module);
                return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
            }
            module->storport_passive_initialize_status = initialized;
            module->storport_passive_initialize_result_ready = 1U;
            module->state = DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE;
            return DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_PASSIVE_INITIALIZE_COMPLETE;
        }
        if (module->state ==
            DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_CONTROL_RUNNING) {
            driver_compat_windows_driver_context_t *driver_context =
                module->binding.driver_context;
            uint32_t status = (uint32_t)
                module->instance->gpr[DRIVER_COMPAT_X64_RAX];
            if (!driver_context || status > 1U ||
                module->storport_control_result_ready ||
                driver_context->current_irql ||
                driver_context->spinlock_depth || driver_context->irql_depth ||
                !(module->instance->rflags & X64_RFLAGS_IF)) {
                module_mark_failed(module);
                return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
            }
            module->storport_control_status = status;
            module->storport_control_result_ready = 1U;
            if (module->storport_filter_active) {
                driver_context->storport_adapter_extension = 0U;
                module->storport_filter_active = 0U;
            }
            module->state = DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE;
            return DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_CONTROL_COMPLETE;
        }
        if (module->state == DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_TIMER_RUNNING) {
            driver_compat_windows_driver_context_t *driver_context =
                module->binding.driver_context;
            uint32_t timer_index = module->storport_timer_index;
            if (!driver_context ||
                timer_index >= DRIVER_COMPAT_WINDOWS_STORPORT_TIMER_MAX ||
                !driver_context->storport_timers[timer_index].initialized ||
                !driver_context->storport_timers[timer_index].running ||
                driver_context->current_irql !=
                    DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL ||
                driver_context->spinlock_depth ||
                driver_context->irql_depth != 1U ||
                !(module->instance->rflags & X64_RFLAGS_IF) ||
                driver_compat_windows_shim_leave_guest_irql(
                    driver_context,
                    DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL) != 0) {
                module_mark_failed(module);
                return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
            }
            driver_context->storport_timers[timer_index].running = 0U;
            module->storport_timer_index = 0U;
            module->state = DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE;
            return DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_TIMER_COMPLETE;
        }
        if (module->state ==
            DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_INTERRUPT_RUNNING) {
            driver_compat_windows_driver_context_t *driver_context =
                module->binding.driver_context;
            uint32_t handled = (uint8_t)
                module->instance->gpr[DRIVER_COMPAT_X64_RAX];
            if (!driver_context || handled > 1U ||
                module->storport_interrupt_result_ready ||
                module->storport_interrupt_irql <=
                    DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL ||
                driver_context->current_irql !=
                    module->storport_interrupt_irql ||
                driver_context->spinlock_depth ||
                driver_context->irql_depth != 1U ||
                !(module->instance->rflags & X64_RFLAGS_IF)) {
                module_mark_failed(module);
                return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
            }
            driver_context->storport_active_message = 0U;
            if (driver_compat_windows_shim_leave_guest_irql(
                    driver_context,
                    (uint8_t)module->storport_interrupt_irql) != 0) {
                module_mark_failed(module);
                return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
            }
            module->storport_interrupt_status = handled;
            module->storport_interrupt_result_ready = 1U;
            module->storport_interrupt_irql = 0U;
            module->state = DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE;
            return DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_INTERRUPT_COMPLETE;
        }
        if (module->state == DRIVER_COMPAT_WINDOWS_MODULE_DPC_RUNNING) {
            driver_compat_windows_driver_context_t *driver_context =
                module->binding.driver_context;
            if (!driver_context ||
                driver_context->current_irql !=
                    DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL ||
                driver_context->spinlock_depth ||
                driver_context->irql_depth != 1U ||
                !(module->instance->rflags & X64_RFLAGS_IF) ||
                driver_compat_windows_shim_leave_guest_irql(
                    driver_context,
                    DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL) != 0) {
                module_mark_failed(module);
                return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
            }
            module->state = DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE;
            return DRIVER_COMPAT_WINDOWS_MODULE_STEP_DPC_COMPLETE;
        }
        if (module->state == DRIVER_COMPAT_WINDOWS_MODULE_WORK_ITEM_RUNNING) {
            driver_compat_windows_driver_context_t *driver_context =
                module->binding.driver_context;
            if (!driver_context || driver_context->current_irql != 0U ||
                driver_context->spinlock_depth ||
                driver_context->irql_depth ||
                !(module->instance->rflags & X64_RFLAGS_IF)) {
                module_mark_failed(module);
                return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
            }
            module->state = DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE;
            return DRIVER_COMPAT_WINDOWS_MODULE_STEP_WORK_ITEM_COMPLETE;
        }
        if (module->state ==
                DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_START_IO_RUNNING ||
            module->state ==
                DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_BUILD_IO_RUNNING) {
            driver_compat_windows_driver_context_t *driver_context =
                module->binding.driver_context;
            uint32_t started = (uint8_t)
                module->instance->gpr[DRIVER_COMPAT_X64_RAX];
            if (!driver_context || started > 1U ||
                module->storport_start_io_result_ready ||
                module->storport_start_io_irql !=
                    DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL ||
                driver_context->current_irql !=
                    DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL ||
                driver_context->spinlock_depth ||
                driver_context->irql_depth != 1U ||
                !driver_context->storport_request_active ||
                !(module->instance->rflags & X64_RFLAGS_IF)) {
                module_mark_failed(module);
                return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
            }
            if (module->state == DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_BUILD_IO_RUNNING) {
                module->storport_build_io_return = started;
                /* FALSE means BuildIo consumed the request. Completion may
                 * already be signaled or arrive later through IRQ/DPC. The
                 * runner retains the SRB and its DMA lease until completion
                 * or the request deadline, without invoking StartIo. */
                if (!started) {
                    started = 1U;
                } else {
                    uint64_t callback = driver_context->storport.hw_start_io;
                    if (driver_context->storport_request_completed ||
                        callback > UINT32_MAX ||
                        !driver_compat_x64_is_verified_entry(module->instance, callback) ||
                        driver_compat_x64_restart_windows_abi(
                            module->instance, (uint32_t)callback,
                            driver_context->storport_adapter_extension,
                            driver_context->storport_active_srb, 0U, 0U,
                            module->instance->fuel_remaining) != 0) {
                        module_mark_failed(module);
                        return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
                    }
                    module->storport_hw_start_io_invoked = 1U;
                    module->state = DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_START_IO_RUNNING;
                    return DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED;
                }
            } else {
                module->storport_hw_start_io_return = started;
                if (driver_context->storport_request_completed && !started) {
                    module_mark_failed(module);
                    return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
                }
            }
            if (driver_compat_windows_shim_leave_guest_irql(
                    driver_context, DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL) != 0) {
                module_mark_failed(module);
                return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
            }
            module->storport_start_io_status = started;
            module->storport_start_io_result_ready = 1U;
            module->storport_start_io_irql = 0U;
            module->state = DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE;
            return DRIVER_COMPAT_WINDOWS_MODULE_STEP_STORPORT_START_IO_COMPLETE;
        }
        if (module->state ==
                DRIVER_COMPAT_WINDOWS_MODULE_UNLOAD_RUNNING &&
            module->binding.driver_context &&
            (module->binding.driver_context->attached_device_object ||
             (module->binding.driver_context->bus_driver_object &&
              module->binding.driver_context->pnp_started != 4U))) {
            module_mark_failed(module);
            return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
        }
        module->binding.operation_context = 0;
        module->state = DRIVER_COMPAT_WINDOWS_MODULE_STOPPED;
        return DRIVER_COMPAT_WINDOWS_MODULE_STEP_STOPPED;
    }

    module_mark_failed(module);
    return DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED;
}

driver_compat_windows_module_step_result_t
driver_compat_windows_module_step(driver_compat_windows_module_t *module) {
    return windows_module_step_impl(module, 0, 0, 0, 0, 0, 0, 0);
}

driver_compat_windows_module_step_result_t
driver_compat_windows_module_step_native(
    driver_compat_windows_module_t *module,
    driver_compat_code_cache_t *cache, uint8_t *generated_buffer,
    uint32_t buffer_capacity, uint64_t broker_cap,
    uint64_t staging_address, uint64_t code_address) {
    return windows_module_step_impl(module, cache, generated_buffer,
                                    buffer_capacity, broker_cap,
                                    staging_address, code_address, 1);
}

int driver_compat_windows_module_storport_find_adapter(
    driver_compat_windows_module_t *module, uint64_t device_extension,
    uint64_t argument_string, uint64_t configuration_information,
    uint64_t again, uint64_t fuel) {
    driver_compat_windows_driver_context_t *driver_context;
    const driver_compat_windows_storport_registration_t *registration;
    uint32_t device_extension_size, argument_string_length = 0;
    uint64_t callback;
    uint8_t zero = 0;

    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED || !fuel ||
        !device_extension || !configuration_information ||
        (configuration_information & 7U) || !again ||
        module->dispatch_result_ready || module->add_device_result_ready ||
        module->start_device_result_ready || module->remove_device_result_ready ||
        module->storport_find_adapter_result_ready ||
        module->storport_find_adapter_again_address ||
        module->io_context.magic || module->binding.operation_context ||
        !(driver_context = module->binding.driver_context) ||
        !(registration = &driver_context->storport)->registered ||
        registration->miniport_context || driver_context->bus_driver_object ||
        driver_context->physical_device_object ||
        driver_context->attached_device_object || driver_context->pnp_started ||
        driver_context->storport_adapter_extension ||
        driver_context->storport_find_adapter_active ||
        driver_context->storport_find_adapter_device_extension ||
        driver_context->storport_find_adapter_config_information ||
        driver_context->current_irql || driver_context->spinlock_depth ||
        driver_context->irql_depth)
        return -1;

    callback = registration->hw_find_adapter;
    device_extension_size = registration->device_extension_size
        ? registration->device_extension_size : 1U;
    if (callback > UINT32_MAX ||
        !driver_compat_x64_is_verified_entry(module->instance, callback) ||
        !driver_compat_x64_guest_range_accessible(
            module->instance, device_extension, device_extension_size,
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_range_accessible(
            module->instance, device_extension, device_extension_size,
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        !driver_compat_x64_guest_range_accessible(
            module->instance, configuration_information,
            WINDOWS_STORPORT_CONFIG_INFO_SIZE,
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_range_accessible(
            module->instance, configuration_information,
            WINDOWS_STORPORT_CONFIG_INFO_SIZE,
            DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        !driver_compat_x64_guest_range_accessible(
            module->instance, again, 1U, DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_range_accessible(
            module->instance, again, 1U, DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        !module_guest_cstring_valid(module->instance, argument_string,
                                    &argument_string_length) ||
        module_guest_ranges_overlap(device_extension, device_extension_size,
                                    configuration_information,
                                    WINDOWS_STORPORT_CONFIG_INFO_SIZE) ||
        module_guest_ranges_overlap(device_extension, device_extension_size,
                                    again, 1U) ||
        module_guest_ranges_overlap(configuration_information,
                                    WINDOWS_STORPORT_CONFIG_INFO_SIZE,
                                    again, 1U) ||
        (argument_string_length &&
         (module_guest_ranges_overlap(argument_string,
                                      argument_string_length,
                                      device_extension,
                                      device_extension_size) ||
          module_guest_ranges_overlap(argument_string,
                                      argument_string_length,
                                      configuration_information,
                                      WINDOWS_STORPORT_CONFIG_INFO_SIZE) ||
          module_guest_ranges_overlap(argument_string,
                                      argument_string_length,
                                      again, 1U))))
        return -1;

    driver_context->storport_find_adapter_active = 1U;
    driver_context->storport_feature_count = 0U;
    driver_context->storport_feature_mask = 0U;
    driver_context->storport_query_trace_count = 0U;
    driver_context->storport_query_trace_next = 0U;
    driver_context->storport_find_adapter_device_extension = device_extension;
    driver_context->storport_find_adapter_config_information =
        configuration_information;
    if (driver_compat_x64_guest_copy_to(
            module->instance, again, &zero, sizeof(zero)) != 0 ||
        driver_compat_x64_restart_windows_abi6(
            module->instance, (uint32_t)callback, device_extension, 0U, 0U,
            argument_string, configuration_information, again, fuel) != 0) {
        module_mark_failed(module);
        return -1;
    }

    module->storport_find_adapter_status = WINDOWS_STORPORT_RETURN_NOT_FOUND;
    module->storport_find_adapter_result_ready = 0U;
    module->storport_find_adapter_again_address = again;
    module->state =
        DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_FIND_ADAPTER_RUNNING;
    return 0;
}

int driver_compat_windows_module_take_storport_find_adapter_result(
    driver_compat_windows_module_t *module, uint32_t *status_out) {
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        !status_out ||
        module_range_overlaps(module, sizeof(*module), status_out,
                              sizeof(*status_out)) ||
        module_range_overlaps(module->instance, sizeof(*module->instance),
                              status_out, sizeof(*status_out)) ||
        module_range_overlaps(module->instance->external_guest_memory,
                              module->instance->external_guest_memory_capacity,
                              status_out, sizeof(*status_out)) ||
        module_range_overlaps(
            module->instance->external_instruction_boundaries,
            module->instance->external_instruction_boundary_capacity,
            status_out, sizeof(*status_out)) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED ||
        !module->storport_find_adapter_result_ready ||
        module->storport_find_adapter_again_address ||
        module->binding.operation_context)
        return -1;
    *status_out = module->storport_find_adapter_status;
    module->storport_find_adapter_status = 0U;
    module->storport_find_adapter_result_ready = 0U;
    return 0;
}

int driver_compat_windows_module_storport_initialize(
    driver_compat_windows_module_t *module, uint8_t device_irql,
    uint64_t fuel) {
    driver_compat_windows_driver_context_t *driver_context;
    uint64_t callback;
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED || !fuel ||
        device_irql <= DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL ||
        device_irql > DRIVER_COMPAT_WINDOWS_HIGH_LEVEL ||
        module->dispatch_result_ready || module->add_device_result_ready ||
        module->start_device_result_ready || module->remove_device_result_ready ||
        module->storport_find_adapter_result_ready ||
        module->storport_initialize_result_ready ||
        module->storport_initialize_status ||
        module->storport_initialize_irql || module->io_context.magic ||
        module->storport_interrupt_status ||
        module->storport_interrupt_result_ready ||
        module->storport_interrupt_irql ||
        module->storport_control_status ||
        module->storport_control_result_ready ||
        module->storport_start_io_status ||
        module->storport_start_io_result_ready ||
        module->storport_start_io_irql ||
        module->binding.operation_context ||
        !(driver_context = module->binding.driver_context) ||
        !driver_context->storport.registered ||
        !driver_context->storport_adapter_extension ||
        driver_context->current_irql || driver_context->spinlock_depth ||
        driver_context->irql_depth ||
        driver_context->storport_initialize_active ||
        driver_context->storport_request_active ||
        driver_context->storport_request_completed ||
        driver_context->storport_active_srb ||
        driver_context->storport_pause_active)
        return -1;

    callback = driver_context->storport.hw_initialize;
    if (callback > UINT32_MAX ||
        !driver_compat_x64_is_verified_entry(module->instance, callback) ||
        driver_compat_windows_shim_enter_guest_irql(
            driver_context, device_irql) != 0)
        return -1;
    driver_context->storport_initialize_active = 1U;

    if (driver_compat_x64_restart_windows_abi(
            module->instance, (uint32_t)callback,
            driver_context->storport_adapter_extension,
            0U, 0U, 0U, fuel) != 0) {
        (void)driver_compat_windows_shim_leave_guest_irql(
            driver_context, device_irql);
        driver_context->storport_initialize_active = 0U;
        module_mark_failed(module);
        return -1;
    }

    module->storport_initialize_status = 0U;
    module->storport_initialize_result_ready = 0U;
    module->storport_initialize_irql = device_irql;
    module->state = DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_INITIALIZE_RUNNING;
    return 0;
}

int driver_compat_windows_module_take_storport_initialize_result(
    driver_compat_windows_module_t *module, uint8_t *initialized_out) {
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        !initialized_out ||
        module_range_overlaps(module, sizeof(*module), initialized_out,
                              sizeof(*initialized_out)) ||
        module_range_overlaps(module->instance, sizeof(*module->instance),
                              initialized_out, sizeof(*initialized_out)) ||
        module_range_overlaps(module->instance->external_guest_memory,
                              module->instance->external_guest_memory_capacity,
                              initialized_out, sizeof(*initialized_out)) ||
        module_range_overlaps(
            module->instance->external_instruction_boundaries,
            module->instance->external_instruction_boundary_capacity,
            initialized_out, sizeof(*initialized_out)) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED ||
        !module->storport_initialize_result_ready ||
        module->storport_initialize_status > 1U ||
        module->storport_initialize_irql ||
        module->binding.operation_context)
        return -1;
    *initialized_out = (uint8_t)module->storport_initialize_status;
    module->storport_initialize_result_ready = 0U;
    return 0;
}

int driver_compat_windows_module_storport_passive_initialize(
    driver_compat_windows_module_t *module, uint64_t fuel) {
    driver_compat_windows_driver_context_t *driver_context;
    uint64_t callback;
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED || !fuel ||
        module->storport_initialize_status != 1U ||
        module->storport_passive_initialize_result_ready ||
        module->binding.operation_context ||
        !(driver_context = module->binding.driver_context) ||
        !driver_context->storport_passive_initialize_enabled ||
        !driver_context->storport_passive_initialize_callback ||
        !driver_context->storport_adapter_extension ||
        driver_context->storport_initialize_active ||
        driver_context->current_irql || driver_context->spinlock_depth ||
        driver_context->irql_depth || driver_context->storport_request_active ||
        driver_context->storport_request_completed ||
        driver_context->storport_active_srb)
        return -1;
    callback = driver_context->storport_passive_initialize_callback;
    if (callback > UINT32_MAX ||
        !driver_compat_x64_is_verified_entry(module->instance, callback) ||
        driver_compat_x64_restart_windows_abi(
            module->instance, (uint32_t)callback,
            driver_context->storport_adapter_extension,
            0U, 0U, 0U, fuel) != 0) {
        module_mark_failed(module);
        return -1;
    }
    module->storport_passive_initialize_status = 0U;
    module->storport_passive_initialize_result_ready = 0U;
    module->state =
        DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_PASSIVE_INITIALIZE_RUNNING;
    return 0;
}

int driver_compat_windows_module_take_storport_passive_initialize_result(
    driver_compat_windows_module_t *module, uint8_t *initialized_out) {
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        !initialized_out ||
        module_range_overlaps(module, sizeof(*module), initialized_out,
                              sizeof(*initialized_out)) ||
        module_range_overlaps(module->instance, sizeof(*module->instance),
                              initialized_out, sizeof(*initialized_out)) ||
        module_range_overlaps(module->instance->external_guest_memory,
                              module->instance->external_guest_memory_capacity,
                              initialized_out, sizeof(*initialized_out)) ||
        module_range_overlaps(
            module->instance->external_instruction_boundaries,
            module->instance->external_instruction_boundary_capacity,
            initialized_out, sizeof(*initialized_out)) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED ||
        !module->storport_passive_initialize_result_ready ||
        module->storport_passive_initialize_status > 1U ||
        module->binding.operation_context)
        return -1;
    *initialized_out = (uint8_t)module->storport_passive_initialize_status;
    module->storport_passive_initialize_result_ready = 0U;
    return 0;
}

int driver_compat_windows_module_storport_timer(
    driver_compat_windows_module_t *module, uint32_t timer_index,
    uint64_t fuel) {
    driver_compat_windows_driver_context_t *driver_context;
    driver_compat_windows_storport_timer_t *timer;
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED || !fuel ||
        module->binding.operation_context ||
        module->storport_timer_index ||
        !(driver_context = module->binding.driver_context) ||
        timer_index >= DRIVER_COMPAT_WINDOWS_STORPORT_TIMER_MAX ||
        !(timer = &driver_context->storport_timers[timer_index])->initialized ||
        !timer->pending || timer->running || !timer->callback ||
        timer->callback > UINT32_MAX ||
        !driver_context->storport_adapter_extension ||
        driver_context->current_irql || driver_context->spinlock_depth ||
        driver_context->irql_depth ||
        !driver_compat_x64_is_verified_entry(
            module->instance, timer->callback) ||
        driver_compat_windows_shim_enter_guest_irql(
            driver_context, DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL) != 0)
        return -1;
    timer->pending = 0U;
    timer->deadline_ticks = 0U;
    timer->running = 1U;
    module->storport_timer_index = timer_index;
    if (driver_compat_x64_restart_windows_abi(
            module->instance, (uint32_t)timer->callback,
            driver_context->storport_adapter_extension,
            timer->callback_context, 0U, 0U, fuel) != 0) {
        timer->running = 0U;
        module->storport_timer_index = 0U;
        (void)driver_compat_windows_shim_leave_guest_irql(
            driver_context, DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL);
        module_mark_failed(module);
        return -1;
    }
    module->state = DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_TIMER_RUNNING;
    return 0;
}

static int module_storport_interrupt(
    driver_compat_windows_module_t *module, uint32_t message_id, uint8_t device_irql,
    uint64_t fuel, driver_compat_x64_interrupt_frame_t *frame) {
    driver_compat_windows_driver_context_t *driver_context;
    uint64_t callback;
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        module->state != (frame
            ? DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_PASSIVE_INITIALIZE_RUNNING
            : DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE) ||
        module->instance->state != (frame
            ? DRIVER_COMPAT_X64_RUNNING : DRIVER_COMPAT_X64_HALTED) || !fuel ||
        device_irql <= DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL ||
        device_irql > DRIVER_COMPAT_WINDOWS_HIGH_LEVEL ||
        module->dispatch_result_ready || module->add_device_result_ready ||
        module->start_device_result_ready || module->remove_device_result_ready ||
        module->storport_initialize_status != 1U ||
        module->storport_initialize_result_ready ||
        module->storport_initialize_irql ||
        module->storport_interrupt_result_ready ||
        module->storport_interrupt_irql || module->io_context.magic ||
        module->storport_control_status ||
        module->storport_control_result_ready ||
        module->binding.operation_context ||
        !(driver_context = module->binding.driver_context) ||
        !driver_context->storport.registered ||
        !driver_context->storport_adapter_extension ||
        (!module->storport_message_interrupt && !driver_context->storport.hw_interrupt) ||
        (module->storport_message_interrupt && driver_context->storport_msi_count &&
         device_irql != DRIVER_COMPAT_WINDOWS_STORPORT_MESSAGE_IRQL) ||
        (message_id && (!module->storport_message_interrupt ||
                        message_id >= driver_context->storport_msi_count)) ||
        driver_context->current_irql || driver_context->spinlock_depth ||
        driver_context->irql_depth)
        return -1;

    /* Legacy miniports use HwInterrupt. Message callbacks receive the actual
     * PCI message ID in their second Windows ABI argument. */
    callback = module->storport_message_interrupt
        ? module->storport_message_interrupt : driver_context->storport.hw_interrupt;
    if (callback > UINT32_MAX ||
        !driver_compat_x64_is_verified_entry(module->instance, callback) ||
        driver_compat_windows_shim_enter_guest_irql(
            driver_context, device_irql) != 0)
        return -1;

    if ((frame ? driver_compat_x64_interrupt_enter(
            module->instance, frame, (uint32_t)callback,
            driver_context->storport_adapter_extension, fuel) :
         driver_compat_x64_restart_windows_abi(
            module->instance, (uint32_t)callback,
            driver_context->storport_adapter_extension,
            message_id, 0U, 0U, fuel)) != 0) {
        (void)driver_compat_windows_shim_leave_guest_irql(
            driver_context, device_irql);
        module_mark_failed(module);
        return -1;
    }
    if (frame)
        module->instance->gpr[DRIVER_COMPAT_X64_RDX] = message_id;
    if (module->storport_message_interrupt && driver_context->storport_msi_count)
        driver_context->storport_active_message = message_id + 1U;

    module->storport_interrupt_status = 0U;
    module->storport_interrupt_result_ready = 0U;
    module->storport_interrupt_irql = device_irql;
    module->state = DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_INTERRUPT_RUNNING;
    return 0;
}

int driver_compat_windows_module_storport_interrupt(
    driver_compat_windows_module_t *module, uint32_t message_id, uint8_t device_irql,
    uint64_t fuel) {
    return module_storport_interrupt(module, message_id, device_irql, fuel, NULL);
}

int driver_compat_windows_module_storport_interrupt_passive(
    driver_compat_windows_module_t *module, uint32_t message_id, uint8_t device_irql,
    uint64_t fuel, driver_compat_x64_interrupt_frame_t *frame) {
    if (!frame) return -1;
    return module_storport_interrupt(module, message_id, device_irql, fuel, frame);
}

int driver_compat_windows_module_take_storport_interrupt_result(
    driver_compat_windows_module_t *module, uint8_t *handled_out) {
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        !handled_out ||
        module_range_overlaps(module, sizeof(*module), handled_out,
                              sizeof(*handled_out)) ||
        module_range_overlaps(module->instance, sizeof(*module->instance),
                              handled_out, sizeof(*handled_out)) ||
        module_range_overlaps(module->instance->external_guest_memory,
                              module->instance->external_guest_memory_capacity,
                              handled_out, sizeof(*handled_out)) ||
        module_range_overlaps(
            module->instance->external_instruction_boundaries,
            module->instance->external_instruction_boundary_capacity,
            handled_out, sizeof(*handled_out)) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED ||
        !module->storport_interrupt_result_ready ||
        module->storport_interrupt_status > 1U ||
        module->storport_interrupt_irql ||
        module->binding.operation_context)
        return -1;
    *handled_out = (uint8_t)module->storport_interrupt_status;
    module->storport_interrupt_status = 0U;
    module->storport_interrupt_result_ready = 0U;
    return 0;
}

int driver_compat_windows_module_storport_filter_resources(
    driver_compat_windows_module_t *module, uint64_t device_extension,
    uint64_t parameters, uint32_t parameters_size, uint64_t fuel) {
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        !module->binding.driver_context || module->storport_filter_active)
        return -1;
    driver_compat_windows_driver_context_t *context = module->binding.driver_context;
    uint32_t size = context->storport.device_extension_size;
    if (!size) size = 1U;
    if (!(context->storport.feature_support & 0x100U) ||
        !device_extension || (device_extension & 7U) ||
        context->storport_adapter_extension || context->storport_find_adapter_active ||
        !driver_compat_x64_guest_unaliased_range_accessible(module->instance,
            device_extension, size, DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_unaliased_range_accessible(module->instance,
            device_extension, size, DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        module_guest_ranges_overlap(device_extension, size, parameters, parameters_size))
        return -1;
    context->storport_adapter_extension = device_extension;
    if (driver_compat_windows_module_storport_control(
            module, 0U, 13U, parameters, parameters_size, fuel) != 0) {
        context->storport_adapter_extension = 0U;
        return -1;
    }
    module->storport_filter_active = 1U;
    return 0;
}

int driver_compat_windows_module_storport_control(
    driver_compat_windows_module_t *module, uint8_t unit_control,
    uint32_t control_type, uint64_t parameters,
    uint32_t parameters_size, uint64_t fuel) {
    driver_compat_windows_driver_context_t *driver_context;
    uint64_t callback;
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED || !fuel ||
        unit_control > 1U || !parameters || !parameters_size ||
        parameters > UINT64_MAX - parameters_size ||
        module->binding.operation_context ||
        module->storport_control_result_ready ||
        !(driver_context = module->binding.driver_context) ||
        !driver_context->storport.registered ||
        !driver_context->storport_adapter_extension ||
        driver_context->current_irql || driver_context->spinlock_depth ||
        driver_context->irql_depth || driver_context->storport_request_active ||
        driver_context->storport_request_completed ||
        driver_context->storport_active_srb ||
        !driver_compat_x64_guest_range_accessible(
            module->instance, parameters, parameters_size,
            DRIVER_COMPAT_X64_MEMORY_READ) ||
        !driver_compat_x64_guest_range_accessible(
            module->instance, parameters, parameters_size,
            DRIVER_COMPAT_X64_MEMORY_WRITE))
        return -1;
    callback = unit_control ? driver_context->storport.hw_unit_control
                            : driver_context->storport.hw_adapter_control;
    if (!callback) return -1;
    if (callback > UINT32_MAX ||
        !driver_compat_x64_is_verified_entry(module->instance, callback) ||
        driver_compat_x64_restart_windows_abi(
            module->instance, (uint32_t)callback,
            driver_context->storport_adapter_extension,
            control_type, parameters, 0U, fuel) != 0) {
        module_mark_failed(module);
        return -1;
    }
    module->storport_control_status = 0U;
    module->storport_control_result_ready = 0U;
    module->state =
        DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_CONTROL_RUNNING;
    return 0;
}

int driver_compat_windows_module_take_storport_control_result(
    driver_compat_windows_module_t *module, uint32_t *status_out) {
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        !status_out ||
        module_range_overlaps(module, sizeof(*module), status_out,
                              sizeof(*status_out)) ||
        module_range_overlaps(module->instance, sizeof(*module->instance),
                              status_out, sizeof(*status_out)) ||
        module_range_overlaps(module->instance->external_guest_memory,
                              module->instance->external_guest_memory_capacity,
                              status_out, sizeof(*status_out)) ||
        module_range_overlaps(
            module->instance->external_instruction_boundaries,
            module->instance->external_instruction_boundary_capacity,
            status_out, sizeof(*status_out)) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED ||
        !module->storport_control_result_ready ||
        module->storport_control_status > 1U ||
        module->binding.operation_context)
        return -1;
    *status_out = module->storport_control_status;
    module->storport_control_status = 0U;
    module->storport_control_result_ready = 0U;
    return 0;
}

static int module_invoke_dpc(
    driver_compat_windows_module_t *module,
    const driver_compat_windows_dpc_entry_t *dpc, uint64_t fuel,
    driver_compat_x64_interrupt_frame_t *frame) {
    driver_compat_windows_driver_context_t *driver_context;
    uint8_t trusted_pending = 0U;
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        !dpc || !fuel ||
        module->state != (frame
            ? DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_PASSIVE_INITIALIZE_RUNNING
            : DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE) ||
        module->instance->state != (frame
            ? DRIVER_COMPAT_X64_RUNNING : DRIVER_COMPAT_X64_HALTED) ||
        module->dispatch_result_ready || module->add_device_result_ready ||
        module->start_device_result_ready || module->remove_device_result_ready ||
        module->storport_find_adapter_result_ready ||
        module->storport_initialize_result_ready ||
        module->storport_interrupt_result_ready ||
        module->storport_start_io_result_ready || module->io_context.magic ||
        module->binding.operation_context ||
        !(driver_context = module->binding.driver_context) ||
        driver_context->current_irql || driver_context->spinlock_depth ||
        driver_context->irql_depth || !dpc->initialized || !dpc->pending ||
        dpc->running || dpc->kind > 1U || !dpc->guest_address ||
        dpc->guest_address > UINT32_MAX ||
        !dpc->deferred_routine || dpc->deferred_routine > UINT32_MAX)
        return -1;
    if (module->instance->hostcall_count &&
        dpc->deferred_routine >= module->instance->hostcall_thunk_start)
        return -1;
    for (uint32_t i = 0; i < driver_context->dpc_count; ++i) {
        const driver_compat_windows_dpc_entry_t *registered =
            &driver_context->dpcs[i];
        if (registered->guest_address == dpc->guest_address &&
            registered->initialized && !registered->pending &&
            registered->running &&
            registered->deferred_routine == dpc->deferred_routine &&
            registered->deferred_context == dpc->deferred_context &&
            registered->kind == dpc->kind) {
            trusted_pending = 1U;
            break;
        }
    }
    if (!trusted_pending ||
        !driver_compat_x64_is_verified_entry(
            module->instance, dpc->deferred_routine) ||
        driver_compat_windows_shim_enter_guest_irql(
            driver_context, DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL) != 0)
        return -1;

    int enter_result = frame
        ? driver_compat_x64_interrupt_enter(module->instance, frame,
              (uint32_t)dpc->deferred_routine, dpc->guest_address, fuel)
        : driver_compat_x64_restart_windows_abi(module->instance,
              (uint32_t)dpc->deferred_routine, dpc->guest_address,
              dpc->deferred_context, dpc->system_argument1,
              dpc->system_argument2, fuel);
    if (enter_result != 0) {
        (void)driver_compat_windows_shim_leave_guest_irql(
            driver_context, DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL);
        module_mark_failed(module);
        return -1;
    }
    if (frame) {
        module->instance->gpr[DRIVER_COMPAT_X64_RDX] = dpc->deferred_context;
        module->instance->gpr[DRIVER_COMPAT_X64_R8] = dpc->system_argument1;
        module->instance->gpr[DRIVER_COMPAT_X64_R9] = dpc->system_argument2;
    }
    module->state = DRIVER_COMPAT_WINDOWS_MODULE_DPC_RUNNING;
    return 0;
}

int driver_compat_windows_module_invoke_dpc(
    driver_compat_windows_module_t *module,
    const driver_compat_windows_dpc_entry_t *dpc, uint64_t fuel) {
    return module_invoke_dpc(module, dpc, fuel, NULL);
}

int driver_compat_windows_module_invoke_dpc_passive(
    driver_compat_windows_module_t *module,
    const driver_compat_windows_dpc_entry_t *dpc, uint64_t fuel,
    driver_compat_x64_interrupt_frame_t *frame) {
    if (!frame) return -1;
    return module_invoke_dpc(module, dpc, fuel, frame);
}

int driver_compat_windows_module_invoke_work_item(
    driver_compat_windows_module_t *module, uint64_t routine,
    uint64_t device_object, uint64_t context_arg, uint64_t fuel) {
    driver_compat_windows_driver_context_t *driver_context;
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED ||
        module->dispatch_result_ready || module->add_device_result_ready ||
        module->start_device_result_ready || module->remove_device_result_ready ||
        module->storport_find_adapter_result_ready ||
        module->storport_initialize_result_ready ||
        module->storport_interrupt_result_ready ||
        module->storport_start_io_result_ready || module->io_context.magic ||
        module->binding.operation_context || !fuel || !device_object ||
        device_object > UINT32_MAX || !routine || routine > UINT32_MAX ||
        !(driver_context = module->binding.driver_context) ||
        driver_context->current_irql || driver_context->spinlock_depth ||
        driver_context->irql_depth)
        return -1;
    if (module->instance->hostcall_count &&
        routine >= module->instance->hostcall_thunk_start)
        return -1;
    if (!driver_compat_x64_is_verified_entry(module->instance,
                                             (uint32_t)routine))
        return -1;
    if (driver_compat_x64_restart_windows_abi(
            module->instance, (uint32_t)routine, device_object, context_arg,
            0U, 0U, fuel) != 0) {
        module_mark_failed(module);
        return -1;
    }
    module->state = DRIVER_COMPAT_WINDOWS_MODULE_WORK_ITEM_RUNNING;
    return 0;
}

int driver_compat_windows_module_storport_start_io(
    driver_compat_windows_module_t *module, uint64_t srb_address,
    uint64_t data_guest_address, uint64_t data_iova,
    uint32_t data_length, uint64_t fuel) {
    driver_compat_windows_driver_context_t *driver_context;
    os_windows_srb_view_t srb;
    uint32_t srb_data_length;
    uint64_t srb_data_address = 0U;
    uint64_t callback;
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED || !fuel ||
        !srb_address || (srb_address & 7U) ||
        os_windows_srb_read(module->instance, srb_address, &srb, 1) != 0 ||
        module->dispatch_result_ready || module->add_device_result_ready ||
        module->start_device_result_ready || module->remove_device_result_ready ||
        module->storport_find_adapter_result_ready ||
        module->storport_initialize_status != 1U ||
        module->storport_initialize_result_ready ||
        module->storport_initialize_irql ||
        module->storport_interrupt_result_ready ||
        module->storport_interrupt_irql ||
        module->storport_control_status ||
        module->storport_control_result_ready ||
        module->storport_start_io_result_ready ||
        module->storport_start_io_status || module->storport_start_io_irql ||
        module->io_context.magic || module->binding.operation_context ||
        !(driver_context = module->binding.driver_context) ||
        !driver_context->storport.registered ||
        !driver_context->storport_adapter_extension ||
        !driver_context->storport.hw_start_io ||
        driver_context->storport_request_active ||
        driver_context->storport_request_completed ||
        driver_context->storport_active_srb ||
        driver_context->storport_request_data_guest ||
        driver_context->storport_request_data_iova ||
        driver_context->storport_request_sg_list ||
        driver_context->storport_request_data_length ||
        driver_context->storport_request_physical_address_used ||
        driver_context->current_irql || driver_context->spinlock_depth ||
        driver_context->irql_depth)
        return -1;

    if (!(driver_context->storport.srb_type_flags &
          (srb.extended
               ? DRIVER_COMPAT_WINDOWS_STORPORT_SRB_TYPE_STORAGE
               : DRIVER_COMPAT_WINDOWS_STORPORT_SRB_TYPE_SCSI)))
        return -1;
    srb_data_length = srb.transfer_length;
    srb_data_address = srb.data_buffer;
    uint32_t data_guest_access = os_windows_srb_data_guest_access(srb.flags);
    if (driver_context->storport.srb_extension_size &&
        (!srb.miniport_context ||
         !driver_compat_x64_guest_range_accessible(
             module->instance, srb.miniport_context,
             driver_context->storport.srb_extension_size,
             DRIVER_COMPAT_X64_MEMORY_WRITE) ||
         module_guest_ranges_overlap(
             srb_address, srb.packet_size, srb.miniport_context,
             driver_context->storport.srb_extension_size)))
        return -1;
    if (srb_data_length != data_length ||
        (!data_length && (data_guest_address || data_iova)) ||
        (!data_length && (srb.flags & OS_WINDOWS_SRB_FLAGS_DATA_MASK)) ||
        (data_length && (!data_guest_address || !data_iova)) ||
        (data_length &&
         (!data_guest_access ||
          data_length > DRIVER_COMPAT_WINDOWS_STORPORT_REQUEST_MAX_BYTES ||
          srb_data_address !=
              (os_windows_srb_scsi_buffer_mapped(
                   driver_context->storport.map_buffers, srb.cdb)
                   ? data_guest_address : 0U) ||
          (data_guest_address & (DRIVER_DMA_PAGE_SIZE - 1U)) ||
          (data_iova & (DRIVER_DMA_PAGE_SIZE - 1U)) ||
          data_iova > UINT64_MAX - data_length ||
          !driver_context->dma_page_quota ||
          data_iova >= (1ULL << driver_context->dma_address_bits) ||
          data_length > (1ULL << driver_context->dma_address_bits) -
                            data_iova ||
          !module_guest_dma_range_valid(
              module->instance, data_guest_address, data_length) ||
          !driver_compat_x64_guest_range_accessible(
              module->instance, data_guest_address, data_length,
              DRIVER_COMPAT_X64_MEMORY_READ) ||
          ((data_guest_access & DRIVER_COMPAT_X64_MEMORY_WRITE) &&
           !driver_compat_x64_guest_range_accessible(
               module->instance, data_guest_address, data_length,
               DRIVER_COMPAT_X64_MEMORY_WRITE)))))
        return -1;

    callback = driver_context->storport.hw_build_io
        ? driver_context->storport.hw_build_io
        : driver_context->storport.hw_start_io;
    if (callback > UINT32_MAX ||
        !driver_compat_x64_is_verified_entry(module->instance, callback) ||
        driver_compat_windows_shim_enter_guest_irql(
            driver_context, DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL) != 0)
        return -1;

    driver_context->storport_active_srb = srb_address;
    driver_context->storport_request_active = 1U;
    driver_context->storport_request_completed = 0U;
    driver_context->storport_notification_trace_count = 0U;
    driver_context->storport_notification_trace_reserved = 0U;
    driver_context->storport_request_data_guest = data_guest_address;
    driver_context->storport_request_data_iova = data_iova;
    driver_context->storport_request_sg_list = 0U;
    driver_context->storport_request_data_length = data_length;
    driver_context->storport_request_physical_address_used = 0U;
    if (driver_compat_x64_restart_windows_abi(
            module->instance, (uint32_t)callback,
            driver_context->storport_adapter_extension, srb_address,
            0U, 0U, fuel) != 0) {
        (void)driver_compat_windows_shim_leave_guest_irql(
            driver_context, DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL);
        module_mark_failed(module);
        return -1;
    }

    module->storport_start_io_status = 0U;
    module->storport_start_io_result_ready = 0U;
    module->storport_start_io_irql =
        DRIVER_COMPAT_WINDOWS_DISPATCH_LEVEL;
    module->storport_build_io_return = UINT32_MAX;
    module->storport_hw_start_io_return = UINT32_MAX;
    module->storport_hw_start_io_invoked = 0U;
    if (!driver_context->storport.hw_build_io)
        module->storport_hw_start_io_invoked = 1U;
    module->state = driver_context->storport.hw_build_io
        ? DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_BUILD_IO_RUNNING
        : DRIVER_COMPAT_WINDOWS_MODULE_STORPORT_START_IO_RUNNING;
    return 0;
}

int driver_compat_windows_module_take_storport_start_io_result(
    driver_compat_windows_module_t *module, uint8_t *started_out) {
    driver_compat_windows_driver_context_t *driver_context;
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        !started_out ||
        module_range_overlaps(module, sizeof(*module), started_out,
                              sizeof(*started_out)) ||
        module_range_overlaps(module->instance, sizeof(*module->instance),
                              started_out, sizeof(*started_out)) ||
        module_range_overlaps(module->instance->external_guest_memory,
                              module->instance->external_guest_memory_capacity,
                              started_out, sizeof(*started_out)) ||
        module_range_overlaps(
            module->instance->external_instruction_boundaries,
            module->instance->external_instruction_boundary_capacity,
            started_out, sizeof(*started_out)) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED ||
        !module->storport_start_io_result_ready ||
        module->storport_start_io_status > 1U ||
        module->storport_start_io_irql ||
        module->binding.operation_context ||
        !(driver_context = module->binding.driver_context) ||
        !driver_context->storport_request_active ||
        !driver_context->storport_active_srb)
        return -1;

    *started_out = (uint8_t)module->storport_start_io_status;
    module->storport_start_io_result_ready = 0U;
    if (!module->storport_start_io_status) {
        if (driver_context->storport_request_completed) {
            module_mark_failed(module);
            return -1;
        }
        if (driver_context->storport_request_sg_list &&
            driver_compat_x64_guest_heap_free_quiescent(
                module->instance,
                driver_context->storport_request_sg_list) != 0) {
            module_mark_failed(module);
            return -1;
        }
        driver_context->storport_active_srb = 0U;
        driver_context->storport_request_active = 0U;
        driver_context->storport_request_data_guest = 0U;
        driver_context->storport_request_data_iova = 0U;
        driver_context->storport_request_sg_list = 0U;
        driver_context->storport_request_data_length = 0U;
        driver_context->storport_request_extension_guest = 0U;
        driver_context->storport_request_extension_iova = 0U;
        driver_context->storport_request_extension_size = 0U;
        driver_context->storport_request_physical_address_used = 0U;
        module->storport_start_io_status = 0U;
    }
    return 0;
}

int driver_compat_windows_module_take_storport_request_completion(
    driver_compat_windows_module_t *module, uint64_t *srb_address_out) {
    driver_compat_windows_driver_context_t *driver_context;
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        !srb_address_out ||
        module_range_overlaps(module, sizeof(*module), srb_address_out,
                              sizeof(*srb_address_out)) ||
        module_range_overlaps(module->instance, sizeof(*module->instance),
                              srb_address_out, sizeof(*srb_address_out)) ||
        module_range_overlaps(module->instance->external_guest_memory,
                              module->instance->external_guest_memory_capacity,
                              srb_address_out, sizeof(*srb_address_out)) ||
        module_range_overlaps(
            module->instance->external_instruction_boundaries,
            module->instance->external_instruction_boundary_capacity,
            srb_address_out, sizeof(*srb_address_out)) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED ||
        module->storport_start_io_result_ready ||
        module->storport_start_io_status != 1U ||
        module->storport_start_io_irql ||
        module->binding.operation_context ||
        !(driver_context = module->binding.driver_context) ||
        !driver_context->storport_request_active ||
        !driver_context->storport_active_srb)
        return -1;
    if (!driver_context->storport_request_completed) return 1;

    if (driver_context->storport_request_sg_list &&
        driver_compat_x64_guest_heap_free_quiescent(
            module->instance,
            driver_context->storport_request_sg_list) != 0) {
        module_mark_failed(module);
        return -1;
    }

    *srb_address_out = driver_context->storport_active_srb;
    driver_context->storport_active_srb = 0U;
    driver_context->storport_request_active = 0U;
    driver_context->storport_request_completed = 0U;
    driver_context->storport_request_data_guest = 0U;
    driver_context->storport_request_data_iova = 0U;
    driver_context->storport_request_sg_list = 0U;
    driver_context->storport_request_data_length = 0U;
    driver_context->storport_request_extension_guest = 0U;
    driver_context->storport_request_extension_iova = 0U;
    driver_context->storport_request_extension_size = 0U;
    driver_context->storport_request_physical_address_used = 0U;
    module->storport_start_io_status = 0U;
    return 0;
}

int driver_compat_windows_module_storport_mark_quiesced(
    driver_compat_windows_module_t *module) {
    driver_compat_windows_driver_context_t *driver_context;
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED ||
        module->storport_initialize_status != 1U ||
        module->storport_initialize_result_ready ||
        module->storport_initialize_irql ||
        module->storport_interrupt_status ||
        module->storport_interrupt_result_ready ||
        module->storport_interrupt_irql ||
        module->storport_control_status ||
        module->storport_control_result_ready ||
        module->storport_start_io_status ||
        module->storport_start_io_result_ready ||
        module->storport_start_io_irql ||
        module->binding.operation_context ||
        !(driver_context = module->binding.driver_context) ||
        !driver_context->storport.registered ||
        !driver_context->storport_adapter_extension ||
        driver_context->current_irql || driver_context->spinlock_depth ||
        driver_context->irql_depth ||
        driver_context->storport_request_active ||
        driver_context->storport_request_completed ||
        driver_context->storport_active_srb)
        return -1;
    module->storport_initialize_status = 0U;
    return 0;
}

int driver_compat_windows_module_add_device(
    driver_compat_windows_module_t *module,
    uint64_t physical_device_object, uint64_t fuel) {
    driver_compat_windows_driver_context_t *driver_context;
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED ||
        !module->entry_result.add_device ||
        module->entry_result.add_device > UINT32_MAX ||
        !driver_compat_x64_is_verified_entry(
            module->instance, module->entry_result.add_device) ||
        !physical_device_object || !fuel ||
        module->dispatch_result_ready || module->add_device_result_ready ||
        module->start_device_result_ready || module->remove_device_result_ready ||
        module->io_context.magic || module->binding.operation_context ||
        !(driver_context = module->binding.driver_context) ||
        !driver_context->bus_driver_object ||
        driver_context->driver_object != module->entry_context.driver_object ||
        driver_context->physical_device_object != physical_device_object ||
        driver_context->current_irql != 0U ||
        driver_context->spinlock_depth || driver_context->irql_depth)
        return -1;
    if (driver_compat_x64_restart_windows_abi(
            module->instance, (uint32_t)module->entry_result.add_device,
            module->entry_context.driver_object, physical_device_object,
            0U, 0U, fuel) != 0) {
        module_mark_failed(module);
        return -1;
    }
    module->add_device_status = 0;
    module->add_device_result_ready = 0;
    module->state = DRIVER_COMPAT_WINDOWS_MODULE_ADD_DEVICE_RUNNING;
    return 0;
}

int driver_compat_windows_module_take_add_device_result(
    driver_compat_windows_module_t *module, int32_t *status_out) {
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        !status_out ||
        module_range_overlaps(module, sizeof(*module), status_out,
                              sizeof(*status_out)) ||
        module_range_overlaps(module->instance, sizeof(*module->instance),
                              status_out, sizeof(*status_out)) ||
        module_range_overlaps(module->instance->external_guest_memory,
                              module->instance->external_guest_memory_capacity,
                              status_out, sizeof(*status_out)) ||
        module_range_overlaps(
            module->instance->external_instruction_boundaries,
            module->instance->external_instruction_boundary_capacity,
            status_out, sizeof(*status_out)) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED ||
        !module->add_device_result_ready)
        return -1;
    *status_out = module->add_device_status;
    module->add_device_status = 0;
    module->add_device_result_ready = 0;
    return 0;
}

int driver_compat_windows_module_start_device(
    driver_compat_windows_module_t *module, uint64_t irp_address,
    uint64_t fuel) {
    driver_compat_windows_driver_context_t *driver_context;
    uint64_t dispatch_entry;
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED ||
        !module->entry_result.add_device ||
        !module->entry_result.major_function[
            DRIVER_COMPAT_WINDOWS_MAJOR_PNP] ||
        !irp_address || !fuel || module->dispatch_result_ready ||
        module->add_device_result_ready ||
        module->start_device_result_ready || module->remove_device_result_ready ||
        module->io_context.magic ||
        module->binding.operation_context ||
        !(driver_context = module->binding.driver_context) ||
        !driver_context->bus_driver_object ||
        !driver_context->physical_device_object ||
        driver_context->pnp_started != 2U ||
        driver_context->current_irql != 0U ||
        driver_context->spinlock_depth || driver_context->irql_depth)
        return -1;
    /* Value 2 is the trusted runner's one-shot start transition. */
    dispatch_entry = module->entry_result.major_function[
        DRIVER_COMPAT_WINDOWS_MAJOR_PNP];
    if (dispatch_entry > UINT32_MAX ||
        !driver_compat_x64_is_verified_entry(module->instance,
                                             dispatch_entry) ||
        driver_compat_windows_shim_validate_pnp_start_request(
            &module->binding, module->instance,
            module->entry_context.driver_object,
            driver_context->attached_device_object,
            driver_context->physical_device_object, irp_address,
            &module->io_context) != 0) {
        driver_context->pnp_started = 0U;
        return -1;
    }
    module->io_context.active = 1U;
    module->binding.operation_context = &module->io_context;
    if (driver_compat_x64_restart_windows_abi(
            module->instance, (uint32_t)dispatch_entry,
            driver_context->attached_device_object, irp_address,
            0U, 0U, fuel) != 0) {
        module->binding.operation_context = 0;
        module->io_context = (driver_compat_windows_io_context_t){0};
        driver_context->pnp_started = 0U;
        module_mark_failed(module);
        return -1;
    }
    module->start_device_status = 0;
    module->start_device_result_ready = 0U;
    module->state = DRIVER_COMPAT_WINDOWS_MODULE_START_DEVICE_RUNNING;
    return 0;
}

int driver_compat_windows_module_take_start_device_result(
    driver_compat_windows_module_t *module, int32_t *status_out) {
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        !status_out ||
        module_range_overlaps(module, sizeof(*module), status_out,
                              sizeof(*status_out)) ||
        module_range_overlaps(module->instance, sizeof(*module->instance),
                              status_out, sizeof(*status_out)) ||
        module_range_overlaps(module->instance->external_guest_memory,
                              module->instance->external_guest_memory_capacity,
                              status_out, sizeof(*status_out)) ||
        module_range_overlaps(
            module->instance->external_instruction_boundaries,
            module->instance->external_instruction_boundary_capacity,
            status_out, sizeof(*status_out)) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED ||
        !module->start_device_result_ready ||
        module->binding.operation_context)
        return -1;
    *status_out = module->start_device_status;
    module->start_device_status = 0;
    module->start_device_result_ready = 0U;
    module->io_context = (driver_compat_windows_io_context_t){0};
    return 0;
}

int driver_compat_windows_module_remove_device(
    driver_compat_windows_module_t *module, uint64_t irp_address,
    uint64_t fuel) {
    driver_compat_windows_driver_context_t *driver_context;
    uint32_t prior_pnp_state;
    uint64_t dispatch_entry;
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED ||
        !module->entry_result.add_device ||
        !module->entry_result.major_function[
            DRIVER_COMPAT_WINDOWS_MAJOR_PNP] ||
        !irp_address || !fuel || module->dispatch_result_ready ||
        module->add_device_result_ready ||
        module->start_device_result_ready ||
        module->remove_device_result_ready || module->io_context.magic ||
        module->binding.operation_context ||
        !(driver_context = module->binding.driver_context) ||
        !driver_context->bus_driver_object ||
        !driver_context->physical_device_object ||
        !driver_context->attached_device_object ||
        driver_context->lower_device_object !=
            driver_context->physical_device_object ||
        (driver_context->pnp_started != 0U &&
         driver_context->pnp_started != 1U) ||
        driver_context->current_irql != 0U ||
        driver_context->spinlock_depth || driver_context->irql_depth)
        return -1;
    prior_pnp_state = driver_context->pnp_started;
    driver_context->pnp_started = 3U;
    if (driver_compat_windows_shim_prepare_pnp_remove_request(
            &module->binding, module->instance,
            driver_context->attached_device_object, irp_address) != 0 ||
        driver_compat_windows_shim_validate_pnp_remove_request(
            &module->binding, module->instance,
            module->entry_context.driver_object,
            driver_context->attached_device_object,
            driver_context->physical_device_object, irp_address,
            &module->io_context) != 0) {
        driver_context->pnp_started = prior_pnp_state;
        module->io_context = (driver_compat_windows_io_context_t){0};
        return -1;
    }
    dispatch_entry = module->entry_result.major_function[
        DRIVER_COMPAT_WINDOWS_MAJOR_PNP];
    if (dispatch_entry > UINT32_MAX ||
        !driver_compat_x64_is_verified_entry(module->instance,
                                             dispatch_entry)) {
        driver_context->pnp_started = prior_pnp_state;
        module->io_context = (driver_compat_windows_io_context_t){0};
        return -1;
    }
    module->io_context.active = 1U;
    module->binding.operation_context = &module->io_context;
    if (driver_compat_x64_restart_windows_abi(
            module->instance, (uint32_t)dispatch_entry,
            driver_context->attached_device_object, irp_address,
            0U, 0U, fuel) != 0) {
        module->binding.operation_context = 0;
        module->io_context = (driver_compat_windows_io_context_t){0};
        module_mark_failed(module);
        return -1;
    }
    module->remove_device_status = 0;
    module->remove_device_result_ready = 0U;
    module->state = DRIVER_COMPAT_WINDOWS_MODULE_REMOVE_DEVICE_RUNNING;
    return 0;
}

int driver_compat_windows_module_take_remove_device_result(
    driver_compat_windows_module_t *module, int32_t *status_out) {
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        !status_out ||
        module_range_overlaps(module, sizeof(*module), status_out,
                              sizeof(*status_out)) ||
        module_range_overlaps(module->instance, sizeof(*module->instance),
                              status_out, sizeof(*status_out)) ||
        module_range_overlaps(module->instance->external_guest_memory,
                              module->instance->external_guest_memory_capacity,
                              status_out, sizeof(*status_out)) ||
        module_range_overlaps(
            module->instance->external_instruction_boundaries,
            module->instance->external_instruction_boundary_capacity,
            status_out, sizeof(*status_out)) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED ||
        !module->remove_device_result_ready ||
        module->binding.operation_context)
        return -1;
    *status_out = module->remove_device_status;
    module->remove_device_status = 0;
    module->remove_device_result_ready = 0U;
    module->io_context = (driver_compat_windows_io_context_t){0};
    return 0;
}

int driver_compat_windows_module_dispatch(
    driver_compat_windows_module_t *module, uint32_t major_function,
    uint64_t device_object, uint64_t irp_address, uint64_t fuel) {
    uint64_t dispatch_entry;
    int request_valid;

    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED ||
        (module->entry_result.add_device &&
         (!module->binding.driver_context ||
          module->binding.driver_context->pnp_started != 1U)) ||
        major_function >= DRIVER_COMPAT_WINDOWS_MAJOR_FUNCTION_COUNT ||
        module->dispatch_result_ready || module->add_device_result_ready ||
        module->start_device_result_ready || module->remove_device_result_ready ||
        module->io_context.magic ||
        module->binding.operation_context)
        return -1;
    dispatch_entry = module->entry_result.major_function[major_function];
    request_valid = major_function == DRIVER_COMPAT_WINDOWS_MAJOR_POWER
        ? (module->binding.driver_context
            ? driver_compat_windows_shim_validate_power_dispatch_request(
              &module->binding, module->instance,
              module->entry_context.driver_object, device_object,
              module->binding.driver_context->physical_device_object,
              irp_address, &module->io_context)
            : -1)
        : driver_compat_windows_shim_validate_dispatch_request(
              &module->binding, module->instance,
              module->entry_context.driver_object, device_object,
              irp_address, major_function, &module->io_context);
    if (!dispatch_entry || dispatch_entry > UINT32_MAX ||
        !driver_compat_x64_is_verified_entry(module->instance,
                                             dispatch_entry) ||
        request_valid != 0) {
        module->io_context = (driver_compat_windows_io_context_t){0};
        return -1;
    }

    module->io_context.active = 1U;
    module->binding.operation_context = &module->io_context;
    if (driver_compat_x64_restart_windows_abi(
            module->instance, (uint32_t)dispatch_entry,
            device_object, irp_address, 0U, 0U, fuel) != 0) {
        module->binding.operation_context = 0;
        module->io_context = (driver_compat_windows_io_context_t){0};
        module_mark_failed(module);
        return -1;
    }
    module->dispatch_status = 0;
    module->state = DRIVER_COMPAT_WINDOWS_MODULE_REQUEST_RUNNING;
    return 0;
}

int driver_compat_windows_module_take_request_result(
    driver_compat_windows_module_t *module,
    driver_compat_windows_request_result_t *result_out) {
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        !result_out ||
        module_range_overlaps(module, sizeof(*module), result_out,
                              sizeof(*result_out)) ||
        module_range_overlaps(module->instance, sizeof(*module->instance),
                              result_out, sizeof(*result_out)) ||
        module_range_overlaps(module->instance->external_guest_memory,
                              module->instance->external_guest_memory_capacity,
                              result_out, sizeof(*result_out)) ||
        module_range_overlaps(
            module->instance->external_instruction_boundaries,
            module->instance->external_instruction_boundary_capacity,
            result_out, sizeof(*result_out)) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        !module->dispatch_result_ready || !module->io_context.completed ||
        module->io_context.active || module->binding.operation_context)
        return -1;

    *result_out = (driver_compat_windows_request_result_t){
        .struct_size = sizeof(*result_out),
        .major_function = module->io_context.major_function,
        .dispatch_status = module->dispatch_status,
        .io_status = module->io_context.io_status,
        .information = module->io_context.information,
        .system_buffer = module->io_context.system_buffer,
    };
    module->io_context = (driver_compat_windows_io_context_t){0};
    module->dispatch_status = 0;
    module->dispatch_result_ready = 0;
    return 0;
}

int driver_compat_windows_module_stop(
    driver_compat_windows_module_t *module, uint64_t fuel) {
    if (!module_binding_valid(module) || !module_instance_disjoint(module) ||
        module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        module->instance->state != DRIVER_COMPAT_X64_HALTED ||
        module->dispatch_result_ready || module->add_device_result_ready ||
        module->start_device_result_ready || module->remove_device_result_ready ||
        module->storport_initialize_result_ready ||
        module->storport_interrupt_result_ready ||
        module->storport_interrupt_irql ||
        module->storport_control_status ||
        module->storport_control_result_ready ||
        module->storport_start_io_status ||
        module->storport_start_io_result_ready ||
        module->storport_start_io_irql ||
        module->io_context.magic ||
        module->binding.operation_context)
        return -1;
    if (module->binding.driver_context &&
        module->storport_initialize_status == 1U)
        return -1;
    if (module->binding.driver_context &&
        (module->binding.driver_context->storport_request_active ||
         module->binding.driver_context->storport_request_completed ||
         module->binding.driver_context->storport_active_srb ||
         module->binding.driver_context->storport_pause_active))
        return -1;
    if (module->binding.driver_context &&
        module->binding.driver_context->bus_driver_object &&
        module->binding.driver_context->pnp_started != 4U)
        return -1;
    if (!module->entry_result.unload) {
        module->state = DRIVER_COMPAT_WINDOWS_MODULE_STOPPED;
        return 0;
    }
    if (driver_compat_x64_restart_windows_abi(
            module->instance, (uint32_t)module->entry_result.unload,
            module->entry_context.driver_object, 0U, 0U, 0U, fuel) != 0) {
        module->state = DRIVER_COMPAT_WINDOWS_MODULE_FAILED;
        return -1;
    }
    module->state = DRIVER_COMPAT_WINDOWS_MODULE_UNLOAD_RUNNING;
    return 0;
}

static int module_quiescent(const driver_compat_windows_module_t *module) {
    return module && module->instance &&
           module->instance->state != DRIVER_COMPAT_X64_RUNNING &&
           module->instance->state != DRIVER_COMPAT_X64_SERVICING_HOSTCALL &&
           (module->state == DRIVER_COMPAT_WINDOWS_MODULE_LOADED ||
            module->state == DRIVER_COMPAT_WINDOWS_MODULE_STOPPED ||
            module->state == DRIVER_COMPAT_WINDOWS_MODULE_FAILED);
}

static int module_mmio_quiescent(
    const driver_compat_windows_driver_context_t *context) {
    if (!context) return 1;
    if (context->active_mapping_count) return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_MMIO_MAPPING_MAX; ++i) {
        const driver_compat_windows_mmio_mapping_t *mapping =
            &context->mappings[i];
        if (mapping->requested_physical || mapping->requested_size ||
            mapping->guest_pointer || mapping->mapped_pages ||
            mapping->reference_count || mapping->active || mapping->reserved)
            return 0;
    }
    return 1;
}

static void module_clear_driver_context(driver_compat_windows_module_t *module) {
    driver_compat_windows_driver_context_t *context =
        module ? module->binding.driver_context : 0;
    if (!context || context->abi_version !=
                        DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION)
        return;
    context->driver_object = 0;
    context->bus_driver_object = 0;
    context->physical_device_object = 0;
    context->lower_device_object = 0;
    context->attached_device_object = 0;
    context->pnp_started = 0U;
    context->current_irql = 0U;
    context->spinlock_depth = 0U;
    context->irql_depth = 0U;
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_SPINLOCK_DEPTH_MAX; ++i)
        context->spinlock_stack[i] =
            (driver_compat_windows_spinlock_frame_t){0};
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_IRQL_DEPTH_MAX; ++i)
        context->irql_stack[i] = 0U;
    context->storport_find_adapter_active = 0U;
    context->storport_adapter_extension = 0U;
    context->storport_msi_count = 0U;
    context->storport_msi_reserved = 0U;
    context->storport_interrupt_sync_mode = 0U;
    context->storport_active_message = 0U;
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_STORPORT_MSI_MAX; ++i)
        context->storport_msi[i] = (os_irq_msi_info_t){0};
    context->storport_feature_count = 0U;
    context->storport_feature_mask = 0U;
    context->storport_find_adapter_device_extension = 0U;
    context->storport_find_adapter_config_information = 0U;
    context->storport_active_srb = 0U;
    context->storport_request_active = 0U;
    context->storport_request_completed = 0U;
    context->storport_request_data_guest = 0U;
    context->storport_request_data_iova = 0U;
    context->storport_request_sg_list = 0U;
    context->storport_request_data_length = 0U;
    context->storport_request_extension_guest = 0U;
    context->storport_request_extension_iova = 0U;
    context->storport_request_extension_size = 0U;
    context->storport_request_physical_address_used = 0U;
    context->storport_pause_active = 0U;
    context->storport_pause_reserved = 0U;
    context->storport_pause_deadline_ticks = 0U;
    context->storport =
        (driver_compat_windows_storport_registration_t){0};
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_NAMESPACE_DEVICE_MAX; ++i)
        context->namespace_devices[i] =
            (driver_compat_windows_device_name_entry_t){0};
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_NAMESPACE_LINK_MAX; ++i)
        context->namespace_links[i] =
            (driver_compat_windows_symbolic_link_entry_t){0};
    for (uint32_t i = 0;
         i < DRIVER_COMPAT_WINDOWS_KEY_HANDLE_MAX; ++i)
        context->registry_key_handles[i] =
            (driver_compat_windows_registry_key_handle_t){0};
    for (uint32_t i = 0;
         i < DRIVER_COMPAT_WINDOWS_ETW_REG_MAX; ++i)
        context->etw_registrations[i] =
            (driver_compat_windows_etw_registration_t){0};
    context->dbg_trace_head = 0U;
    context->dbg_trace_count = 0U;
    context->dbg_trace_accepted_total = 0U;
    context->dbg_trace_reserved = 0U;
    for (uint32_t i = 0;
         i < DRIVER_COMPAT_WINDOWS_DBG_TRACE_SLOTS; ++i)
        context->dbg_trace[i] =
            (driver_compat_windows_dbg_trace_entry_t){0};
    context->critical_region_depth = 0U;
    context->critical_region_reserved = 0U;
    context->work_item_count = 0U;
    context->work_item_reserved = 0U;
    context->work_item_queue_order = 0U;
    context->active_work_item_handle = 0U;
    context->work_item_quiescing = 0U;
    context->work_item_quiescing_reserved = 0U;
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_WORK_ITEM_MAX; ++i)
        context->work_items[i] =
            (driver_compat_windows_work_item_entry_t){0};
}

static int module_namespace_links_present(
    const driver_compat_windows_driver_context_t *context) {
    if (!context) return 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_WINDOWS_NAMESPACE_LINK_MAX; ++i)
        if (context->namespace_links[i].active) return 1;
    return 0;
}

int driver_compat_windows_module_destroy(
    driver_compat_windows_module_t *module) {
    if (!module_quiescent(module) || !module_instance_disjoint(module))
        return -1;
    if (module->binding.driver_context &&
        (module->binding.driver_context->attached_device_object ||
         (module->binding.driver_context->bus_driver_object &&
          module->binding.driver_context->pnp_started != 4U) ||
         module->binding.driver_context->work_item_count != 0U ||
         module_namespace_links_present(module->binding.driver_context) ||
         !module_mmio_quiescent(module->binding.driver_context)))
        return -1;
    driver_compat_x64_destroy(module->instance);
    module_clear_driver_context(module);
    *module = (driver_compat_windows_module_t)
        DRIVER_COMPAT_WINDOWS_MODULE_INIT;
    return 0;
}

int driver_compat_windows_module_abort(
    driver_compat_windows_module_t *module) {
    if (!module || !module->instance ||
        module->state == DRIVER_COMPAT_WINDOWS_MODULE_EMPTY ||
        !module_instance_disjoint(module))
        return -1;
    driver_compat_x64_destroy(module->instance);
    module_clear_driver_context(module);
    *module = (driver_compat_windows_module_t)
        DRIVER_COMPAT_WINDOWS_MODULE_INIT;
    return 0;
}
