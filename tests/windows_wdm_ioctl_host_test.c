/*
 * Host acceptance test for the OS-authored WDM compatibility fixture built by
 * scripts/build-windows-wdm-ioctl-fixture.ps1. Runs the DBT guest in the host
 * user process; the host Windows kernel is not used as runtime evidence.
 *
 * The fixture is a PE32+ AMD64 Native image built from the MinGW-w64 DDK
 * headers. It provides a non-PnP device with CREATE/CLOSE/DEVICE_CONTROL and
 * DriverUnload, plus one buffered IOCTL that XORs eight bytes with 0x5A.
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

#define WDM_DRIVER_PATH "build/windows-wdm-ioctl-fixture/wdm_ioctl.sys"
#define WDM_IOCTL_XOR 0x00222004U
#define WDM_IOCTL_UNKNOWN 0x00222008U
/* Same device/function as XOR but METHOD_NEITHER (bits 0..1 = 3). */
#define WDM_IOCTL_METHOD_NEITHER 0x00222007U
#define WDM_IOCTL_XOR_INPUT_BYTES 8U
#define WDM_IOCTL_XOR_MASK 0x5AU
#define WDM_IRP_MJ_DEVICE_CONTROL 14U

typedef struct {
    int found;
    uint32_t iat_rva;
} import_scan_t;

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

static int count_import(void *context, const char *module_name,
                        const char *symbol_name, uint16_t ordinal,
                        uint32_t iat_rva) {
    import_scan_t *scan = context;
    (void)ordinal;
    (void)iat_rva;
    if (!scan || !symbol_name ||
        !ascii_equal_ci(module_name, "ntoskrnl.exe"))
        return 0;
    if (ascii_equal(symbol_name, "IoCreateDevice") ||
        ascii_equal(symbol_name, "IoDeleteDevice") ||
        ascii_equal(symbol_name, "IofCompleteRequest"))
        scan->found++;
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
        !module->dispatch_result_ready ||
        driver_compat_windows_module_take_request_result(module, result) != 0)
        return -1;
    return driver_compat_x64_guest_heap_free_quiescent(
        module->instance, irp_address);
}

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : WDM_DRIVER_PATH;
    FILE *file = fopen(path, "rb");
    if (!file) {
        printf("SKIP Windows WDM IOCTL host check: %s is unavailable\n", path);
        return 0;
    }
    if (fseek(file, 0, SEEK_END) != 0) { fclose(file); CHECK(0); }
    long length = ftell(file);
    if (length <= 0 || fseek(file, 0, SEEK_SET) != 0) { fclose(file); CHECK(0); }
    uint8_t *driver_image = malloc((size_t)length);
    if (!driver_image) { fclose(file); CHECK(0); }
    size_t read_bytes = fread(driver_image, 1U, (size_t)length, file);
    fclose(file);
    CHECK(read_bytes == (size_t)length);

    /*
     * PE validation contract: this fixture is PE32+ AMD64 Native; an image
     * whose machine field claims i386 (PE32) must be rejected by the shared
     * PE32+ inspector instead of being mapped by the Windows driver path.
     */
    pe64_image_info_t info;
    CHECK(pe64_inspect_image(driver_image, (uint64_t)length, &info) == 0);
    CHECK(info.subsystem == PE64_SUBSYSTEM_NATIVE);
    CHECK(info.entry_rva != 0);
    {
        uint8_t *i386_copy = malloc((size_t)length);
        CHECK(i386_copy != NULL);
        memcpy(i386_copy, driver_image, (size_t)length);
        uint32_t pe_offset = (uint32_t)i386_copy[0x3CU] |
            ((uint32_t)i386_copy[0x3DU] << 8U) |
            ((uint32_t)i386_copy[0x3EU] << 16U) |
            ((uint32_t)i386_copy[0x3FU] << 24U);
        CHECK(pe_offset <= (uint32_t)length - 6U);
        i386_copy[pe_offset + 4U] = 0x4CU;
        i386_copy[pe_offset + 5U] = 0x01U; /* IMAGE_FILE_MACHINE_I386 */
        pe64_image_info_t rejected;
        CHECK(pe64_inspect_image(i386_copy, (uint64_t)length, &rejected) != 0);
        free(i386_copy);
    }

    import_scan_t scan = {0};
    CHECK(pe64_visit_imports(driver_image, (uint64_t)length, &info,
                             count_import, &scan) == 0);
    CHECK(scan.found == 3);

    driver_compat_windows_shim_binding_t binding;
    CHECK(driver_compat_windows_shim_binding_init(
              &binding,
              DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2) == 0);
    for (uint32_t i = 0; i < 3U; ++i) {
        static const char *const names[] = {
            "IoCreateDevice", "IoDeleteDevice", "IofCompleteRequest",
        };
        uint32_t shim_id = 0;
        CHECK(driver_compat_windows_shim_resolve(
                  &binding, "ntoskrnl.exe", names[i], 0U, 0, &shim_id) == 0);
    }

    uint64_t thunk_bytes =
        (uint64_t)DRIVER_COMPAT_X64_HOSTCALL_MAX *
        DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
    uint64_t storage_capacity = (uint64_t)info.image_size + thunk_bytes +
        DRIVER_COMPAT_X64_HEAP_SIZE + DRIVER_COMPAT_X64_STACK_SIZE + 32U + 15U;
    uint32_t boundary_capacity = (uint32_t)((info.image_size + thunk_bytes + 7U) / 8U);
    uint8_t *guest_storage = calloc(1U, (size_t)storage_capacity);
    uint8_t *boundaries = calloc(1U, boundary_capacity);
    driver_compat_x64_instance_t *instance = calloc(1U, sizeof(*instance));
    driver_compat_windows_module_t module = DRIVER_COMPAT_WINDOWS_MODULE_INIT;
    if (!guest_storage || !boundaries || !instance) {
        free(guest_storage); free(boundaries); free(instance);
        free(driver_image);
        CHECK(0);
    }

    driver_compat_windows_driver_context_t driver_context = {0};
    driver_context.abi_version = DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION;
    driver_context.device_cap_handle = UINT32_MAX;
    driver_context.mmio_cap_handle = UINT32_MAX;
    driver_context.bar_index = UINT32_MAX;
    driver_context.dma_broker_cap_handle = UINT32_MAX;
    driver_context.dma_address_bits = 32U;
    CHECK(driver_compat_windows_shim_binding_set_driver_context(
              &binding, &driver_context) == 0);

    CHECK(driver_compat_windows_module_load(
              &module, &binding, instance,
              guest_storage, (uint32_t)storage_capacity,
              boundaries, boundary_capacity,
              driver_image, (uint64_t)length) == 0);
    CHECK(module.state == DRIVER_COMPAT_WINDOWS_MODULE_LOADED);
    CHECK(module.windows_se_exports_installed == 0U);

    /* The fixture has no load-config cookie; zero means "field absent". */
    CHECK(driver_compat_windows_pe_initialize_security_cookie(
              module.instance, driver_image, (uint64_t)length,
              0x000023456789ABCDULL) == 0);

    static const uint16_t service_name[] = {
        'W', 'd', 'm', 'I', 'o', 'c', 't', 'l',
    };
    CHECK(driver_compat_windows_module_start(
              &module, service_name, 8U, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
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

    /* Minimal DRIVER_OBJECT: unload + create/close/device-control callbacks. */
    CHECK(module.entry_result.add_device == 0U);
    CHECK(module.entry_result.unload != 0U);
    CHECK(module.entry_result.major_function[
              DRIVER_COMPAT_WINDOWS_MAJOR_CREATE] != 0U);
    CHECK(module.entry_result.major_function[
              DRIVER_COMPAT_WINDOWS_MAJOR_CLOSE] != 0U);
    CHECK(module.entry_result.major_function[WDM_IRP_MJ_DEVICE_CONTROL] != 0U);
    driver_context.driver_object = module.entry_context.driver_object;

    uint64_t device_object = 0;
    uint32_t device_count = 0, device_type = 0, characteristics = 0, flags = 0;
    CHECK(driver_compat_windows_shim_device_info(
              &module.binding, module.instance,
              module.entry_context.driver_object, 0U, &device_object,
              &device_count, &device_type, &characteristics, &flags) == 0);
    CHECK(device_object != 0);
    CHECK(device_count == 1U);
    CHECK(device_type == 0x22U); /* FILE_DEVICE_UNKNOWN */
    CHECK(characteristics == 0U);
    CHECK((flags & DRIVER_COMPAT_WINDOWS_DO_DEVICE_INITIALIZING) == 0U);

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
    CHECK(request.dispatch_status == 0);
    CHECK(request.io_status == 0);

    uint64_t data_buffer = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(
              module.instance, 8U, &data_buffer) == 0);
    uint8_t xor_input[WDM_IOCTL_XOR_INPUT_BYTES];
    for (uint32_t i = 0; i < WDM_IOCTL_XOR_INPUT_BYTES; ++i)
        xor_input[i] = (uint8_t)(0x40U + i);
    CHECK(driver_compat_x64_guest_copy_to(
              module.instance, data_buffer, xor_input,
              WDM_IOCTL_XOR_INPUT_BYTES) == 0);

    /* Buffered IOCTL: SystemBuffer is both input and output. */
    memset(&request, 0, sizeof(request));
    CHECK(run_request(&module, device_object, file_object,
                      WDM_IRP_MJ_DEVICE_CONTROL, WDM_IOCTL_XOR,
                      WDM_IOCTL_XOR_INPUT_BYTES, WDM_IOCTL_XOR_INPUT_BYTES,
                      data_buffer, &request) == 0);
    CHECK(request.major_function == WDM_IRP_MJ_DEVICE_CONTROL);
    CHECK(request.dispatch_status == 0);
    CHECK(request.io_status == 0);
    CHECK(request.information == WDM_IOCTL_XOR_INPUT_BYTES);
    CHECK(request.system_buffer == data_buffer);
    uint8_t xor_output[WDM_IOCTL_XOR_INPUT_BYTES];
    CHECK(driver_compat_x64_guest_copy_from(
              module.instance, data_buffer, xor_output,
              WDM_IOCTL_XOR_INPUT_BYTES) == 0);
    for (uint32_t i = 0; i < WDM_IOCTL_XOR_INPUT_BYTES; ++i)
        CHECK(xor_output[i] == (uint8_t)(xor_input[i] ^ WDM_IOCTL_XOR_MASK));

    /* Unknown control code: driver returns STATUS_INVALID_DEVICE_REQUEST. */
    memset(&request, 0, sizeof(request));
    CHECK(run_request(&module, device_object, file_object,
                      WDM_IRP_MJ_DEVICE_CONTROL, WDM_IOCTL_UNKNOWN,
                      WDM_IOCTL_XOR_INPUT_BYTES, WDM_IOCTL_XOR_INPUT_BYTES,
                      data_buffer, &request) == 0);
    CHECK((uint32_t)request.dispatch_status == 0xC0000010U);
    CHECK((uint32_t)request.io_status == 0xC0000010U);
    CHECK(request.information == 0U);

    /* Only METHOD_BUFFERED is admitted; direct/neither are rejected pre-entry. */
    uint64_t rejected_irp = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(
              module.instance, 0x118U, &rejected_irp) == 0);
    CHECK(driver_compat_windows_shim_prepare_dispatch_irp(
              module.instance, device_object, file_object,
              WDM_IRP_MJ_DEVICE_CONTROL, WDM_IOCTL_METHOD_NEITHER,
              WDM_IOCTL_XOR_INPUT_BYTES, WDM_IOCTL_XOR_INPUT_BYTES,
              data_buffer, rejected_irp) != 0);
    CHECK(driver_compat_x64_guest_heap_free_quiescent(
              module.instance, rejected_irp) == 0);

    memset(&request, 0, sizeof(request));
    CHECK(run_request(&module, device_object, file_object,
                      DRIVER_COMPAT_WINDOWS_MAJOR_CLOSE, 0U, 0U, 0U, 0U,
                      &request) == 0);
    CHECK(request.dispatch_status == 0);
    CHECK(request.io_status == 0);

    CHECK(driver_compat_x64_guest_heap_free_quiescent(
              module.instance, data_buffer) == 0);

    /*
     * DriverUnload deletes the device through IoDeleteDevice. Verify the
     * driver-object device chain is empty afterwards and the guest stopped
     * cleanly at the synthetic unload return.
     */
    CHECK(driver_compat_windows_module_stop(
              &module, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    driver_compat_windows_module_step_result_t unload_step =
        DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED;
    for (uint32_t steps = 0; steps < 1000000U; ++steps) {
        unload_step = driver_compat_windows_module_step(&module);
        if (unload_step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_YIELDED ||
            module.state != DRIVER_COMPAT_WINDOWS_MODULE_UNLOAD_RUNNING)
            break;
    }
    CHECK(unload_step == DRIVER_COMPAT_WINDOWS_MODULE_STEP_STOPPED);
    CHECK(module.state == DRIVER_COMPAT_WINDOWS_MODULE_STOPPED);
    CHECK(module.instance->fault == DRIVER_COMPAT_X64_FAULT_NONE);
    uint64_t remaining_device = 1U;
    CHECK(read_guest_u64(module.instance,
                         module.entry_context.driver_object + 8U,
                         &remaining_device) == 0);
    CHECK(remaining_device == 0U);

    CHECK(driver_compat_x64_guest_heap_free_quiescent(
              module.instance, file_object) == 0);
    CHECK(driver_compat_windows_module_destroy(&module) == 0);
    free(guest_storage);
    free(boundaries);
    free(instance);
    free(driver_image);
    puts("PASS WDM PE32+ Native fixture: PE validation, ntoskrnl import resolution, "
         "DriverEntry/DRIVER_OBJECT, CREATE/DEVICE_CONTROL buffered IOCTL/CLOSE, "
         "DriverUnload cleanup, and PE32 machine rejection");
    return 0;
}
