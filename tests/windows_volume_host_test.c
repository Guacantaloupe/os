#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver_compat_windows_module.h"
#include "../kernel/src/arch/x86_64/pe.h"

#define CHECK(e) do { if (!(e)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #e); return 1; \
} } while (0)

#define VOLUME_DRIVER_PATH "C:\\Windows\\System32\\drivers\\volume.sys"

int main(void) {
    FILE *file = fopen(VOLUME_DRIVER_PATH, "rb");
    if (!file) {
        puts("SKIP volume.sys host check: local volume.sys is unavailable");
        return 0;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        CHECK(0);
    }
    long length = ftell(file);
    if (length <= 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        CHECK(0);
    }
    uint8_t *driver_image = malloc((size_t)length);
    if (!driver_image) {
        fclose(file);
        CHECK(0);
    }
    size_t read_bytes = fread(driver_image, 1U, (size_t)length, file);
    fclose(file);
    CHECK(read_bytes == (size_t)length);

    pe64_image_info_t info;
    CHECK(pe64_inspect_image(driver_image, (uint64_t)length, &info) == 0);

    driver_compat_windows_shim_binding_t binding;
    CHECK(driver_compat_windows_shim_binding_init(
              &binding,
              DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);
    uint32_t forward_shim = 0;
    CHECK(driver_compat_windows_shim_resolve(
              &binding, "ntoskrnl.exe", "IoForwardIrpSynchronously", 0U, 0,
              &forward_shim) == 0);
    CHECK(forward_shim ==
          DRIVER_COMPAT_WINDOWS_SHIM_IO_FORWARD_IRP_SYNCHRONOUS);

    uint64_t thunk_bytes =
        (uint64_t)DRIVER_COMPAT_X64_HOSTCALL_MAX *
        DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
    uint64_t storage_capacity = (uint64_t)info.image_size + thunk_bytes +
        DRIVER_COMPAT_X64_HEAP_SIZE + DRIVER_COMPAT_X64_STACK_SIZE + 32U + 15U;
    uint32_t boundary_capacity =
        (uint32_t)((info.image_size + thunk_bytes + 7U) / 8U);
    uint8_t *guest_storage = calloc(1U, (size_t)storage_capacity);
    uint8_t *boundaries = calloc(1U, boundary_capacity);
    driver_compat_x64_instance_t *instance =
        calloc(1U, sizeof(*instance));
    driver_compat_windows_module_t module = DRIVER_COMPAT_WINDOWS_MODULE_INIT;
    if (!guest_storage || !boundaries || !instance) {
        free(guest_storage);
        free(boundaries);
        free(instance);
        free(driver_image);
        CHECK(0);
    }

    CHECK(driver_compat_windows_module_load(
              &module, &binding, instance,
              guest_storage, (uint32_t)storage_capacity,
              boundaries, boundary_capacity,
              driver_image, (uint64_t)length) == 0);
    CHECK(module.state == DRIVER_COMPAT_WINDOWS_MODULE_LOADED);
    CHECK(module.windows_se_exports_installed == 0U);

    CHECK(driver_compat_windows_pe_initialize_security_cookie(
              module.instance, driver_image, (uint64_t)length,
              0x000023456789ABCDULL) == 1);
    static const uint16_t service_name[] = {
        'v', 'o', 'l', 'u', 'm', 'e',
    };
    CHECK(driver_compat_windows_module_start(
              &module, service_name, 6U,
              DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    driver_compat_windows_module_step_result_t step_result =
        DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED;
    for (uint32_t steps = 0; steps < 1000000U; ++steps) {
        step_result = driver_compat_windows_module_step(&module);
        if (step_result != DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED ||
            module.state != DRIVER_COMPAT_WINDOWS_MODULE_ENTRY_RUNNING)
            break;
    }
    CHECK(step_result == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ACTIVE);
    CHECK(module.state == DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE);
    CHECK(module.entry_status == 0);
    CHECK(module.instance->fault == DRIVER_COMPAT_X64_FAULT_NONE);
    CHECK(module.entry_result.add_device != 0);
    CHECK(module.entry_result.unload != 0);
    CHECK(module.entry_result.major_function[
              DRIVER_COMPAT_WINDOWS_MAJOR_CREATE] != 0);
    CHECK(module.entry_result.major_function[
              DRIVER_COMPAT_WINDOWS_MAJOR_DEVICE_CONTROL] != 0);
    CHECK(module.entry_result.major_function[
              DRIVER_COMPAT_WINDOWS_MAJOR_PNP] != 0);

    driver_compat_windows_driver_context_t context = {0};
    context.abi_version = DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION;
    context.driver_object = module.entry_context.driver_object;
    context.device_cap_handle = UINT32_MAX;
    context.mmio_cap_handle = UINT32_MAX;
    context.bar_index = UINT32_MAX;
    context.dma_broker_cap_handle = UINT32_MAX;
    context.dma_address_bits = 32U;
    CHECK(driver_compat_windows_shim_binding_set_driver_context(
              &module.binding, &context) == 0);
    CHECK(driver_compat_windows_shim_binding_validate(&module.binding) == 1);
    CHECK(module.instance->state == DRIVER_COMPAT_X64_HALTED);
    CHECK(module.entry_context.driver_object != 0);
    uint64_t tagged_probe = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_tagged_quiescent(
              module.instance, 0x20U, 0x12345678U, &tagged_probe) == 0);
    CHECK(driver_compat_x64_guest_heap_free_tagged_quiescent(
              module.instance, tagged_probe, 0x12345678U) == 0);

    uint64_t physical_device = 0;
    CHECK(driver_compat_windows_shim_prepare_physical_device(
              &module.binding, module.instance, &physical_device) == 0);
    CHECK(driver_compat_windows_module_add_device(
              &module, physical_device, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    driver_compat_windows_module_step_result_t pnp_step =
        DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED;
    for (uint32_t steps = 0; steps < 1000000U; ++steps) {
        pnp_step = driver_compat_windows_module_step(&module);
        if (pnp_step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
            pnp_step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR)
            break;
        if (pnp_step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ADD_DEVICE_COMPLETE)
            break;
    }
    CHECK(pnp_step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ADD_DEVICE_COMPLETE);
    int32_t add_device_status = -1;
    CHECK(module.state == DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE);
    CHECK(driver_compat_windows_module_take_add_device_result(
              &module, &add_device_status) == 0);
    CHECK(add_device_status == 0);
    CHECK(context.lower_device_object == physical_device);
    CHECK(context.attached_device_object != 0);

    context.pnp_started = 2U;
    uint64_t start_irp = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(
              module.instance, 0x1A8U, &start_irp) == 0);
    CHECK(driver_compat_windows_shim_prepare_pnp_start_request(
              &module.binding, module.instance, context.attached_device_object,
              start_irp) == 0);
    CHECK(driver_compat_windows_module_start_device(
              &module, start_irp, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    for (uint32_t steps = 0; steps < 1000000U; ++steps) {
        pnp_step = driver_compat_windows_module_step(&module);
        if (pnp_step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
            pnp_step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR)
            break;
        if (pnp_step ==
            DRIVER_COMPAT_WINDOWS_MODULE_STEP_START_DEVICE_COMPLETE)
            break;
    }
    CHECK(pnp_step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_START_DEVICE_COMPLETE);
    int32_t start_device_status = -1;
    CHECK(module.state == DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE);
    CHECK(driver_compat_windows_module_take_start_device_result(
              &module, &start_device_status) == 0);
    CHECK(start_device_status == 0);
    CHECK(context.pnp_started == 1U);
    uint32_t fdo_flags = 0;
    CHECK(driver_compat_x64_guest_copy_from(
              module.instance, context.attached_device_object + 0x30U,
              &fdo_flags, sizeof(fdo_flags)) == 0);
    CHECK((fdo_flags & DRIVER_COMPAT_WINDOWS_DO_DEVICE_INITIALIZING) == 0);
    CHECK(driver_compat_x64_guest_heap_free_quiescent(
              module.instance, start_irp) == 0);

    uint64_t remove_irp = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(
              module.instance, 0x1A8U, &remove_irp) == 0);
    CHECK(driver_compat_windows_module_remove_device(
              &module, remove_irp, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    for (uint32_t steps = 0; steps < 1000000U; ++steps) {
        pnp_step = driver_compat_windows_module_step(&module);
        if (pnp_step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
            pnp_step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR)
            break;
        if (pnp_step ==
            DRIVER_COMPAT_WINDOWS_MODULE_STEP_REMOVE_DEVICE_COMPLETE)
            break;
    }
    CHECK(pnp_step ==
          DRIVER_COMPAT_WINDOWS_MODULE_STEP_REMOVE_DEVICE_COMPLETE);
    int32_t remove_device_status = -1;
    CHECK(module.state == DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE);
    CHECK(driver_compat_windows_module_take_remove_device_result(
              &module, &remove_device_status) == 0);
    CHECK(remove_device_status == 0);
    CHECK(context.pnp_started == 4U);
    CHECK(driver_compat_x64_guest_heap_free_quiescent(
              module.instance, remove_irp) == 0);

    CHECK(driver_compat_windows_module_stop(
              &module, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    driver_compat_windows_module_step_result_t unload_step =
        DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED;
    for (uint32_t steps = 0; steps < 1000000U; ++steps) {
        unload_step = driver_compat_windows_module_step(&module);
        if (unload_step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED ||
            unload_step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR)
            break;
        if (unload_step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_STOPPED)
            break;
    }
    CHECK(unload_step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_STOPPED);
    CHECK(module.state == DRIVER_COMPAT_WINDOWS_MODULE_STOPPED);
    CHECK(module.instance->fault == DRIVER_COMPAT_X64_FAULT_NONE);
    CHECK(driver_compat_windows_module_destroy(&module) == 0);

    free(guest_storage);
    free(boundaries);
    free(instance);
    free(driver_image);
    puts("PASS volume.sys: DriverEntry ACTIVE, AddDevice, software-only PnP START via IoForwardIrpSynchronously, PnP REMOVE and DriverUnload");
    return 0;
}
