#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver_compat_windows_module.h"
#include "../kernel/src/arch/x86_64/pe.h"

#define CHECK(e) do { if (!(e)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #e); return 1; \
} } while (0)

#define NULL_DRIVER_PATH "C:\\Windows\\System32\\drivers\\Null.sys"

typedef struct {
    int found;
    uint32_t iat_rva;
} se_exports_import_scan_t;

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
        char left = a[i];
        char right = b[i];
        if (left >= 'A' && left <= 'Z') left = (char)(left + 32);
        if (right >= 'A' && right <= 'Z') right = (char)(right + 32);
        if (left != right) return 0;
        if (!left) return 1;
    }
}

static int find_se_exports_import(void *context, const char *module_name,
                                  const char *symbol_name, uint16_t ordinal,
                                  uint32_t iat_rva) {
    se_exports_import_scan_t *scan = context;
    (void)ordinal;
    if (scan && symbol_name &&
        ascii_equal_ci(module_name, "ntoskrnl.exe") &&
        ascii_equal(symbol_name, "SeExports")) {
        scan->found = 1;
        scan->iat_rva = iat_rva;
    }
    return 0;
}

static int read_guest_u64(const driver_compat_x64_instance_t *instance,
                          uint64_t guest_address, uint64_t *value_out) {
    uint8_t bytes[8];
    if (!instance || !value_out ||
        driver_compat_x64_guest_copy_from(instance, guest_address, bytes,
                                          sizeof(bytes)) != 0)
        return -1;
    uint64_t value = 0;
    for (uint32_t i = 0; i < 8U; ++i)
        value |= (uint64_t)bytes[i] << (i * 8U);
    *value_out = value;
    return 0;
}

static int run_request(driver_compat_windows_module_t *module,
                       uint64_t device_object, uint64_t file_object,
                       uint32_t major_function, uint32_t control_code,
                       uint32_t input_bytes, uint32_t output_bytes,
                       uint64_t system_buffer,
                       driver_compat_windows_request_result_t *result) {
    uint64_t irp_address = 0;
    if (!module || !device_object || !file_object || !result)
        return -1;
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
    uint32_t steps = 0;
    while (module->state == DRIVER_COMPAT_WINDOWS_MODULE_REQUEST_RUNNING) {
        driver_compat_windows_module_step_result_t step =
            driver_compat_windows_module_step(module);
        if ((step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED &&
             step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_REQUEST_COMPLETE) ||
            ++steps >= 1000000U)
            return -1;
    }
    if (module->state != DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE ||
        !module->dispatch_result_ready ||
        driver_compat_windows_module_take_request_result(module, result) != 0)
        return -1;
    return driver_compat_x64_guest_heap_free_quiescent(
        module->instance, irp_address);
}

int main(void) {
    FILE *file = fopen(NULL_DRIVER_PATH, "rb");
    if (!file) {
        puts("SKIP Null.sys SeExports host check: local Null.sys is unavailable");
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
    se_exports_import_scan_t scan = {0};
    CHECK(pe64_visit_imports(driver_image, (uint64_t)length, &info,
                             find_se_exports_import, &scan) == 0);
    if (!scan.found) {
        puts("SKIP Null.sys SeExports host check: this image does not import SeExports");
        free(driver_image);
        return 0;
    }

    driver_compat_windows_shim_binding_t binding;
    CHECK(driver_compat_windows_shim_binding_init(
              &binding,
              DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);
    uint32_t se_exports_shim = 0;
    CHECK(driver_compat_windows_shim_resolve(
              &binding, "ntoskrnl.exe", "SeExports", 0U, 0,
              &se_exports_shim) == 0);
    CHECK((se_exports_shim & DRIVER_COMPAT_WINDOWS_IMPORT_DATA_FLAG) != 0);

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
    CHECK(module.windows_se_exports_installed == 1U);

    uint64_t iat_value = 0;
    CHECK(read_guest_u64(instance, scan.iat_rva, &iat_value) == 0);
    CHECK(iat_value == DRIVER_COMPAT_WINDOWS_DATA_GUEST_BASE);

    uint64_t table_address = 0;
    CHECK(read_guest_u64(instance, DRIVER_COMPAT_WINDOWS_DATA_GUEST_BASE,
                         &table_address) == 0);
    CHECK(table_address > DRIVER_COMPAT_WINDOWS_DATA_GUEST_BASE &&
          table_address < DRIVER_COMPAT_WINDOWS_DATA_GUEST_BASE +
              DRIVER_COMPAT_WINDOWS_SE_EXPORTS_DATA_SIZE);

    static const uint32_t fields[] = {
        0xC0U, 0x108U, 0x110U, 0x158U, 0x1E0U, 0x208U, 0x258U,
    };
    for (uint32_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) {
        uint64_t sid_address = 0;
        CHECK(read_guest_u64(instance, table_address + fields[i],
                             &sid_address) == 0);
        CHECK(sid_address >= DRIVER_COMPAT_WINDOWS_DATA_GUEST_BASE &&
              sid_address + 8U <= DRIVER_COMPAT_WINDOWS_DATA_GUEST_BASE +
                  DRIVER_COMPAT_WINDOWS_SE_EXPORTS_DATA_SIZE);
        uint8_t sid_header[8];
        CHECK(driver_compat_x64_guest_copy_from(
                  instance, sid_address, sid_header, sizeof(sid_header)) == 0);
        CHECK(sid_header[0] == 1U && sid_header[1] >= 1U &&
              sid_header[1] <= 15U);
    }

    CHECK(driver_compat_windows_pe_initialize_security_cookie(
              module.instance, driver_image, (uint64_t)length,
              0x0000123456789ABCULL) == 1);
    static const uint16_t service_name[] = {'N', 'u', 'l', 'l'};
    CHECK(driver_compat_windows_module_start(
              &module, service_name, 4U, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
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
    CHECK(module.entry_result.add_device == 0);
    CHECK(module.entry_result.unload != 0);
    CHECK(module.entry_result.major_function[
              DRIVER_COMPAT_WINDOWS_MAJOR_CREATE] != 0);
    CHECK(module.entry_result.major_function[
              DRIVER_COMPAT_WINDOWS_MAJOR_CLOSE] != 0);
    /* Null.sys installs READ/WRITE callbacks; capture is checked even though
     * the current bounded I/O service does not dispatch those majors yet. */
    enum { NULL_IRP_MJ_READ = 3, NULL_IRP_MJ_WRITE = 4 };
    CHECK(module.entry_result.major_function[NULL_IRP_MJ_READ] != 0);
    CHECK(module.entry_result.major_function[NULL_IRP_MJ_WRITE] != 0);
    CHECK(module.entry_result.major_function[
              DRIVER_COMPAT_WINDOWS_MAJOR_QUERY_INFORMATION] != 0);
    uint64_t device_object = 0;
    uint32_t device_count = 0, device_type = 0, characteristics = 0, flags = 0;
    CHECK(driver_compat_windows_shim_device_info(
              &module.binding, module.instance,
              module.entry_context.driver_object, 0U, &device_object,
              &device_count, &device_type, &characteristics, &flags) == 0);
    CHECK(device_object != 0);
    CHECK(device_count == 1U);
    CHECK((flags & DRIVER_COMPAT_WINDOWS_DO_DEVICE_INITIALIZING) == 0);
    driver_compat_windows_shim_binding_t generic;
    CHECK(driver_compat_windows_shim_binding_init(
              &generic, DRIVER_COMPAT_WINDOWS_PROFILE_NT_BASE_V1) == 0);
    CHECK(driver_compat_windows_shim_finalize_driver_entry_devices(
              &generic, module.instance,
              module.entry_context.driver_object) != 0);
    CHECK(driver_compat_windows_shim_finalize_driver_entry_devices(
              &module.binding, module.instance, 0) != 0);
    uint64_t original_next = 0, original_driver = 0, broken = 0;
    CHECK(read_guest_u64(module.instance, device_object + 0x10U,
                         &original_next) == 0);
    CHECK(read_guest_u64(module.instance, device_object + 8U,
                         &original_driver) == 0);
    CHECK(original_driver == module.entry_context.driver_object);
    broken = device_object;
    CHECK(driver_compat_x64_guest_copy_to(
              module.instance, device_object + 0x10U, &broken,
              sizeof(broken)) == 0);
    CHECK(driver_compat_windows_shim_finalize_driver_entry_devices(
              &module.binding, module.instance,
              module.entry_context.driver_object) != 0);
    CHECK(driver_compat_x64_guest_copy_to(
              module.instance, device_object + 0x10U, &original_next,
              sizeof(original_next)) == 0);
    broken = 0;
    CHECK(driver_compat_x64_guest_copy_to(
              module.instance, device_object + 8U, &broken,
              sizeof(broken)) == 0);
    CHECK(driver_compat_windows_shim_finalize_driver_entry_devices(
              &module.binding, module.instance,
              module.entry_context.driver_object) != 0);
    CHECK(driver_compat_x64_guest_copy_to(
              module.instance, device_object + 8U, &original_driver,
              sizeof(original_driver)) == 0);

    uint64_t file_object = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(
              module.instance, 0xD8U, &file_object) == 0);
    CHECK(driver_compat_windows_shim_prepare_file_object(
              module.instance, device_object, file_object) == 0);
    driver_compat_windows_request_result_t request = {0};
    CHECK(run_request(&module, device_object, file_object,
                      DRIVER_COMPAT_WINDOWS_MAJOR_CREATE, 0U, 0U, 0U, 0U,
                      &request) == 0);
    CHECK(request.major_function == DRIVER_COMPAT_WINDOWS_MAJOR_CREATE);
    CHECK(request.dispatch_status >= 0);
    CHECK(request.io_status >= 0);

    uint64_t data_buffer = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(
              module.instance, 24U, &data_buffer) == 0);
    static const uint8_t write_pattern[8] = {
        0x4E, 0x55, 0x4C, 0x4C, 0x24, 0x00, 0x00, 0x00,
    };
    CHECK(driver_compat_x64_guest_copy_to(
              module.instance, data_buffer, write_pattern,
              sizeof(write_pattern)) == 0);
    uint64_t invalid_irp = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(
              module.instance, 0x118U, &invalid_irp) == 0);
    CHECK(driver_compat_windows_shim_prepare_dispatch_irp(
              module.instance, device_object, file_object,
              DRIVER_COMPAT_WINDOWS_MAJOR_READ, 0U, 0U, 8U, 0U,
              invalid_irp) != 0);
    CHECK(driver_compat_windows_shim_prepare_dispatch_irp(
              module.instance, device_object, file_object,
              DRIVER_COMPAT_WINDOWS_MAJOR_READ, 0U, 0U, 0U, data_buffer,
              invalid_irp) != 0);
    CHECK(driver_compat_windows_shim_prepare_dispatch_irp(
              module.instance, device_object, file_object,
              DRIVER_COMPAT_WINDOWS_MAJOR_READ, 0U, 1U, 8U, data_buffer,
              invalid_irp) != 0);
    CHECK(driver_compat_windows_shim_prepare_dispatch_irp(
              module.instance, device_object, file_object,
              DRIVER_COMPAT_WINDOWS_MAJOR_WRITE, 0U, 8U, 0U, 0U,
              invalid_irp) != 0);
    CHECK(driver_compat_windows_shim_prepare_dispatch_irp(
              module.instance, device_object, file_object,
              DRIVER_COMPAT_WINDOWS_MAJOR_WRITE, 0U, 8U, 8U, data_buffer,
              invalid_irp) != 0);
    CHECK(driver_compat_windows_shim_prepare_dispatch_irp(
              module.instance, device_object, file_object,
              DRIVER_COMPAT_WINDOWS_MAJOR_WRITE, 0x222000U, 8U, 0U,
              data_buffer, invalid_irp) != 0);
    CHECK(driver_compat_windows_shim_prepare_dispatch_irp(
              module.instance, device_object, file_object,
              DRIVER_COMPAT_WINDOWS_MAJOR_WRITE, 0U, 8U, 0U, data_buffer,
              invalid_irp) == 0);
    CHECK(driver_compat_windows_shim_prepare_dispatch_irp(
              module.instance, device_object, file_object,
              DRIVER_COMPAT_WINDOWS_MAJOR_QUERY_INFORMATION, 5U, 0U, 24U, 0U,
              invalid_irp) != 0);
    CHECK(driver_compat_windows_shim_prepare_dispatch_irp(
              module.instance, device_object, file_object,
              DRIVER_COMPAT_WINDOWS_MAJOR_QUERY_INFORMATION, 5U, 0U, 0U,
              data_buffer, invalid_irp) != 0);
    CHECK(driver_compat_windows_shim_prepare_dispatch_irp(
              module.instance, device_object, file_object,
              DRIVER_COMPAT_WINDOWS_MAJOR_QUERY_INFORMATION, 5U, 1U, 24U,
              data_buffer, invalid_irp) != 0);
    CHECK(driver_compat_windows_shim_prepare_dispatch_irp(
              module.instance, device_object, file_object,
              DRIVER_COMPAT_WINDOWS_MAJOR_QUERY_INFORMATION, 5U, 0U, 24U,
              data_buffer, invalid_irp) == 0);
    CHECK(driver_compat_x64_guest_heap_free_quiescent(
              module.instance, invalid_irp) == 0);
    memset(&request, 0, sizeof(request));
    CHECK(run_request(&module, device_object, file_object,
                      DRIVER_COMPAT_WINDOWS_MAJOR_WRITE, 0U, 8U, 0U,
                      data_buffer, &request) == 0);
    CHECK(request.major_function == DRIVER_COMPAT_WINDOWS_MAJOR_WRITE);
    CHECK(request.dispatch_status == 0);
    CHECK(request.io_status == 0);
    CHECK(request.information == 8U);
    CHECK(request.system_buffer == data_buffer);

    memset(&request, 0, sizeof(request));
    CHECK(run_request(&module, device_object, file_object,
                      DRIVER_COMPAT_WINDOWS_MAJOR_READ, 0U, 0U, 8U,
                      data_buffer, &request) == 0);
    CHECK(request.major_function == DRIVER_COMPAT_WINDOWS_MAJOR_READ);
    CHECK((uint32_t)request.dispatch_status == 0xC0000011U);
    CHECK((uint32_t)request.io_status == 0xC0000011U);
    CHECK(request.information == 0U);
    CHECK(request.system_buffer == data_buffer);

    uint8_t query_fill[24];
    for (uint32_t i = 0; i < sizeof(query_fill); ++i)
        query_fill[i] = 0xEEU;
    CHECK(driver_compat_x64_guest_copy_to(
              module.instance, data_buffer, query_fill,
              sizeof(query_fill)) == 0);
    memset(&request, 0, sizeof(request));
    CHECK(run_request(&module, device_object, file_object,
                      DRIVER_COMPAT_WINDOWS_MAJOR_QUERY_INFORMATION, 5U,
                      0U, 24U, data_buffer, &request) == 0);
    CHECK(request.major_function ==
          DRIVER_COMPAT_WINDOWS_MAJOR_QUERY_INFORMATION);
    CHECK(request.dispatch_status == 0);
    CHECK(request.io_status == 0);
    CHECK(request.information == 24U);
    CHECK(request.system_buffer == data_buffer);
    uint8_t query_output[24];
    CHECK(driver_compat_x64_guest_copy_from(
              module.instance, data_buffer, query_output,
              sizeof(query_output)) == 0);
    for (uint32_t i = 0; i < 16U; ++i)
        CHECK(query_output[i] == 0U);
    CHECK(query_output[16] == 1U);
    for (uint32_t i = 17U; i < 22U; ++i)
        CHECK(query_output[i] == 0U);

    memset(&request, 0, sizeof(request));
    CHECK(run_request(&module, device_object, file_object,
                      DRIVER_COMPAT_WINDOWS_MAJOR_CLOSE, 0U, 0U, 0U, 0U,
                      &request) == 0);
    CHECK(request.major_function == DRIVER_COMPAT_WINDOWS_MAJOR_CLOSE);
    CHECK(request.dispatch_status >= 0);
    CHECK(request.io_status >= 0);
    CHECK(driver_compat_x64_guest_heap_free_quiescent(
              module.instance, data_buffer) == 0);
    CHECK(driver_compat_x64_guest_heap_free_quiescent(
              module.instance, file_object) == 0);

    CHECK(driver_compat_windows_module_abort(&module) == 0);
    free(guest_storage);
    free(boundaries);
    free(instance);
    free(driver_image);
    puts("PASS Null.sys SeExports + DriverEntry: data slot, named device, zero-tag free, callback capture, device finalization, and CREATE/WRITE/READ/QUERY_INFORMATION/CLOSE dispatch");
    return 0;
}
