/*
 * HOST model test (not OS runtime evidence) for the WDM lifecycle fixture.
 * Executes the DBT guest inside a host user-mode test process and checks the
 * module state machine, DeviceExtension counters, IOCTL results and device
 * chain teardown before DriverUnload returns. QEMU OS evidence is produced by
 * scripts/test-windows-wdm-lifecycle-qemu.ps1.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver_compat_windows_module.h"
#include "../kernel/src/arch/x86_64/pe.h"

#define CHECK(e) do { if (!(e)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #e); return 1; \
} } while (0)

#define LIFE_DRIVER_PATH "build/windows-wdm-lifecycle-fixture/wdm_lifecycle.sys"
#define IOCTL_KWDM_ECHO 0x00222404U
#define IOCTL_KWDM_INFO 0x00222408U
#define IOCTL_KWDM_UNKNOWN 0x002227FCU
#define IOCTL_KWDM_METHOD_NEITHER 0x0022E005U
#define KWDM_MAGIC 0x4B57444DU
#define DO_BUFFERED_IO_U 0x00000004U
#define WDM_IRP_MJ_DEVICE_CONTROL 14U

static uint32_t read_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8U) |
           ((uint32_t)p[2] << 16U) | ((uint32_t)p[3] << 24U);
}

static int ascii_equal(const char *a, const char *b) {
    if (!a || !b) return 0;
    for (uint32_t i = 0;; ++i) {
        if (a[i] != b[i]) return 0;
        if (!a[i]) return 1;
    }
}

static int ascii_equal_ci(const char *a, const char *b) {
    if (!a || !b) return 0;
    for (uint32_t i = 0;; ++i) {
        char left = a[i], right = b[i];
        if (left >= 'A' && left <= 'Z') left = (char)(left + 32);
        if (right >= 'A' && right <= 'Z') right = (char)(right + 32);
        if (left != right) return 0;
        if (!left) return 1;
    }
}

static int count_import(void *context, const char *module_name,
                        const char *symbol_name, uint16_t ordinal,
                        uint32_t iat_rva) {
    int *found = (int *)context;
    (void)ordinal;
    (void)iat_rva;
    if (!module_name || !ascii_equal_ci(module_name, "ntoskrnl.exe")) return 0;
    if (ascii_equal(symbol_name, "IoCreateDevice") ||
        ascii_equal(symbol_name, "IoDeleteDevice") ||
        ascii_equal(symbol_name, "IofCompleteRequest"))
        *found += 1;
    return 0;
}

static int run_request(driver_compat_windows_module_t *module,
                       uint64_t device_object, uint64_t file_object,
                       uint32_t major_function, uint32_t control_code,
                       uint32_t input_bytes, uint32_t output_bytes,
                       uint64_t system_buffer,
                       driver_compat_windows_request_result_t *result) {
    uint64_t irp_address = 0;
    if (driver_compat_x64_guest_heap_alloc_quiescent(
            module->instance, 0x118U, &irp_address) != 0)
        return -1;
    if (driver_compat_windows_shim_prepare_dispatch_irp(
            module->instance, device_object, file_object, major_function,
            control_code, input_bytes, output_bytes, system_buffer,
            irp_address) != 0 ||
        driver_compat_windows_module_dispatch(
            module, major_function, device_object, irp_address,
            DRIVER_COMPAT_X64_FUEL_MAX) != 0) {
        (void)driver_compat_x64_guest_heap_free_quiescent(
            module->instance, irp_address);
        return -1;
    }
    for (uint32_t steps = 0;
         module->state == DRIVER_COMPAT_WINDOWS_MODULE_REQUEST_RUNNING;
         ++steps) {
        driver_compat_windows_module_step_result_t step =
            driver_compat_windows_module_step(module);
        if ((step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED &&
             step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_REQUEST_COMPLETE) ||
            steps >= 1000000U)
            return -1;
    }
    if (module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        driver_compat_windows_module_take_request_result(module, result) != 0)
        return -1;
    return driver_compat_x64_guest_heap_free_quiescent(module->instance,
                                                        irp_address);
}

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : LIFE_DRIVER_PATH;
    FILE *file = fopen(path, "rb");
    if (!file) {
        fprintf(stderr, "fixture missing (build it first): %s\n", path);
        return 1;
    }
    if (fseek(file, 0, SEEK_END) != 0) { fclose(file); CHECK(0); }
    long length = ftell(file);
    if (length <= 0 || fseek(file, 0, SEEK_SET) != 0) { fclose(file); CHECK(0); }
    uint8_t *image = malloc((size_t)length);
    CHECK(image != NULL);
    CHECK(fread(image, 1U, (size_t)length, file) == (size_t)length);
    fclose(file);

    pe64_image_info_t info;
    CHECK(pe64_inspect_image(image, (uint64_t)length, &info) == 0);
    CHECK(info.subsystem == PE64_SUBSYSTEM_NATIVE);
    int imports = 0;
    CHECK(pe64_visit_imports(image, (uint64_t)length, &info,
                             count_import, &imports) == 0);
    CHECK(imports == 3);

    driver_compat_windows_shim_binding_t binding;
    CHECK(driver_compat_windows_shim_binding_init(
              &binding,
              DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);

    uint64_t thunk_bytes = (uint64_t)DRIVER_COMPAT_X64_HOSTCALL_MAX *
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
    CHECK(guest_storage && boundaries && instance);

    driver_compat_windows_driver_context_t driver_context;
    memset(&driver_context, 0, sizeof(driver_context));
    driver_context.abi_version = DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION;
    driver_context.device_cap_handle = UINT32_MAX;
    driver_context.mmio_cap_handle = UINT32_MAX;
    driver_context.bar_index = UINT32_MAX;
    driver_context.dma_broker_cap_handle = UINT32_MAX;
    driver_context.dma_address_bits = 32U;
    CHECK(driver_compat_windows_shim_binding_set_driver_context(
              &binding, &driver_context) == 0);

    CHECK(driver_compat_windows_module_load(
              &module, &binding, instance, guest_storage,
              (uint32_t)storage_capacity, boundaries, boundary_capacity,
              image, (uint64_t)length) == 0);
    CHECK(driver_compat_windows_pe_initialize_security_cookie(
              module.instance, image, (uint64_t)length,
              0x000023456789ABCDULL) == 0);

    static const uint16_t service_name[] = {
        'K', 'i', 'm', 'i', 'W', 'd', 'm', 'L', 'i', 'f', 'e',
    };
    CHECK(driver_compat_windows_module_start(
              &module, service_name, 11U, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    for (uint32_t steps = 0; steps < 1000000U; ++steps) {
        driver_compat_windows_module_step_result_t step =
            driver_compat_windows_module_step(&module);
        CHECK(step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED &&
              step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR);
        if (module.state != DRIVER_COMPAT_WINDOWS_MODULE_ENTRY_RUNNING) break;
    }
    CHECK(module.state == DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE);
    CHECK(module.entry_status == 0);
    CHECK(module.entry_result.unload != 0);
    CHECK(module.entry_result.major_function[
              DRIVER_COMPAT_WINDOWS_MAJOR_CREATE] != 0);
    CHECK(module.entry_result.major_function[
              DRIVER_COMPAT_WINDOWS_MAJOR_CLEANUP] != 0);
    CHECK(module.entry_result.major_function[
              DRIVER_COMPAT_WINDOWS_MAJOR_CLOSE] != 0);
    CHECK(module.entry_result.major_function[
              DRIVER_COMPAT_WINDOWS_MAJOR_DEVICE_CONTROL] != 0);

    uint64_t device_object = 0;
    uint32_t device_count = 0, device_type = 0, characteristics = 0, flags = 0;
    CHECK(driver_compat_windows_shim_device_info(
              &module.binding, module.instance,
              module.entry_context.driver_object, 0U, &device_object,
              &device_count, &device_type, &characteristics, &flags) == 0);
    CHECK(device_count == 1U && device_type == 0x22U);
    CHECK((flags & DRIVER_COMPAT_WINDOWS_DO_DEVICE_INITIALIZING) == 0U);
    CHECK((flags & DO_BUFFERED_IO_U) != 0U);

    uint64_t file_object = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(
              module.instance, 0xD8U, &file_object) == 0);
    CHECK(driver_compat_windows_shim_prepare_file_object(
              module.instance, device_object, file_object) == 0);

    driver_compat_windows_request_result_t req;
    memset(&req, 0, sizeof(req));
    CHECK(run_request(&module, device_object, file_object,
                      DRIVER_COMPAT_WINDOWS_MAJOR_CREATE, 0U, 0U, 0U, 0U,
                      &req) == 0);
    CHECK(req.dispatch_status == 0 && req.io_status == 0);

    uint64_t data_buffer = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(
              module.instance, 64U, &data_buffer) == 0);
    uint8_t raw[64];
    for (uint32_t i = 0; i < 64U; ++i) raw[i] = (uint8_t)(i + 1U);
    CHECK(driver_compat_x64_guest_copy_to(module.instance, data_buffer,
                                          raw, 64U) == 0);

    CHECK(run_request(&module, device_object, file_object,
                      WDM_IRP_MJ_DEVICE_CONTROL, IOCTL_KWDM_ECHO,
                      16U, 32U, data_buffer, &req) == 0);
    CHECK(req.dispatch_status == 0 && req.io_status == 0 &&
          req.information == 16U);
    uint8_t out[64];
    CHECK(driver_compat_x64_guest_copy_from(module.instance, data_buffer,
                                            out, 64U) == 0);
    for (uint32_t i = 0; i < 16U; ++i) CHECK(out[i] == (raw[i] ^ 0xA5U));
    for (uint32_t i = 16U; i < 64U; ++i) CHECK(out[i] == raw[i]);

    CHECK(run_request(&module, device_object, file_object,
                      WDM_IRP_MJ_DEVICE_CONTROL, IOCTL_KWDM_INFO,
                      0U, 32U, data_buffer, &req) == 0);
    CHECK(req.dispatch_status == 0 && req.io_status == 0 &&
          req.information == 32U);
    CHECK(driver_compat_x64_guest_copy_from(module.instance, data_buffer,
                                            out, 32U) == 0);
    CHECK(read_u32(out) == KWDM_MAGIC && read_u32(out + 12) == 1U &&
          read_u32(out + 16) == 0U && read_u32(out + 20) == 0U);

    CHECK(run_request(&module, device_object, file_object,
                      WDM_IRP_MJ_DEVICE_CONTROL, IOCTL_KWDM_INFO,
                      0U, 8U, data_buffer, &req) == 0);
    CHECK((uint32_t)req.dispatch_status == 0xC0000023U &&
          (uint32_t)req.io_status == 0xC0000023U && req.information == 0U);

    CHECK(run_request(&module, device_object, file_object,
                      WDM_IRP_MJ_DEVICE_CONTROL, IOCTL_KWDM_UNKNOWN,
                      16U, 16U, data_buffer, &req) == 0);
    CHECK((uint32_t)req.dispatch_status == 0xC0000010U &&
          (uint32_t)req.io_status == 0xC0000010U && req.information == 0U);

    uint64_t irp_address = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(
              module.instance, 0x118U, &irp_address) == 0);
    CHECK(driver_compat_windows_shim_prepare_dispatch_irp(
              module.instance, device_object, file_object,
              WDM_IRP_MJ_DEVICE_CONTROL, IOCTL_KWDM_METHOD_NEITHER,
              16U, 16U, data_buffer, irp_address) != 0);
    CHECK(driver_compat_windows_module_dispatch(
              &module, DRIVER_COMPAT_WINDOWS_MAJOR_WRITE, device_object,
              irp_address, DRIVER_COMPAT_X64_FUEL_MAX) != 0);
    CHECK(driver_compat_x64_guest_heap_free_quiescent(module.instance,
                                                      irp_address) == 0);

    /* Simulate runner session teardown (CLEANUP then CLOSE) before stop. */
    memset(&req, 0, sizeof(req));
    CHECK(run_request(&module, device_object, file_object,
                      DRIVER_COMPAT_WINDOWS_MAJOR_CLEANUP, 0U, 0U, 0U, 0U,
                      &req) == 0);
    CHECK(req.dispatch_status == 0 && req.io_status == 0);
    CHECK(run_request(&module, device_object, file_object,
                      DRIVER_COMPAT_WINDOWS_MAJOR_CLOSE, 0U, 0U, 0U, 0U,
                      &req) == 0);
    CHECK(req.dispatch_status == 0 && req.io_status == 0);

    CHECK(driver_compat_x64_guest_heap_free_quiescent(module.instance,
                                                      data_buffer) == 0);
    CHECK(driver_compat_x64_guest_heap_free_quiescent(module.instance,
                                                      file_object) == 0);

    CHECK(driver_compat_windows_module_stop(
              &module, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    for (uint32_t steps = 0; steps < 1000000U &&
         module.state == DRIVER_COMPAT_WINDOWS_MODULE_UNLOAD_RUNNING;
         ++steps) {
        driver_compat_windows_module_step_result_t step =
            driver_compat_windows_module_step(&module);
        CHECK(step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED &&
              step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR);
    }
    CHECK(module.state == DRIVER_COMPAT_WINDOWS_MODULE_STOPPED);
    CHECK(module.instance->fault == DRIVER_COMPAT_X64_FAULT_NONE);

    uint8_t head_bytes[8] = {0};
    CHECK(driver_compat_x64_guest_copy_from(
              module.instance, module.entry_context.driver_object + 8U,
              head_bytes, sizeof(head_bytes)) == 0);
    uint64_t head = 0;
    for (uint32_t i = 0; i < 8U; ++i) head |= (uint64_t)head_bytes[i] << (8U * i);
    CHECK(head == 0U);
    CHECK(driver_compat_windows_module_destroy(&module) == 0);

    free(guest_storage);
    free(boundaries);
    free(instance);
    free(image);
    puts("PASS HOST MODEL WDM lifecycle fixture: PE32+/imports, named device + extension, "
         "CREATE/IOCTL/error paths/CLEANUP/CLOSE, DriverUnload/IoDeleteDevice (not OS evidence)");
    return 0;
}
