/*
 * HOST model test (not OS runtime evidence) for the IOCTL access/method fixture.
 * Verifies a full 4x4 (Method 0..3 x Access 0..3) matrix on prepare_dispatch_irp,
 * plus positive access-bit IOCTLs reaching the guest callback, guest-reached
 * unknown buffered status 0xC0000010, and guest counter accounting.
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

#define ACC_IOCTL_CODE(dt, fn, method, access) \
    (((uint32_t)(dt) << 16U) | ((uint32_t)(access) << 14U) | \
     ((uint32_t)(fn) << 2U) | (uint32_t)(method))
#define IOCTL_ACC_STATS ACC_IOCTL_CODE(0x22, 0xB00, 0U, 0U)
#define IOCTL_ACC_XOR_READ ACC_IOCTL_CODE(0x22, 0xB01, 0U, 1U)
#define IOCTL_ACC_XOR_WRITE ACC_IOCTL_CODE(0x22, 0xB01, 0U, 2U)
#define IOCTL_ACC_XOR_RW ACC_IOCTL_CODE(0x22, 0xB01, 0U, 3U)
#define IOCTL_ACC_UNKNOWN_BUF_R ACC_IOCTL_CODE(0x22, 0xB99, 0U, 1U)

_Static_assert(IOCTL_ACC_XOR_READ == 0x00226C04U, "compile-time CTL_CODE check R");
_Static_assert(IOCTL_ACC_XOR_WRITE == 0x0022AC04U, "compile-time CTL_CODE check W");
_Static_assert(IOCTL_ACC_XOR_RW == 0x0022EC04U, "compile-time CTL_CODE check RW");
_Static_assert(IOCTL_ACC_STATS == 0x00222C00U, "compile-time CTL_CODE check stats");

static uint32_t read_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8U) |
           ((uint32_t)p[2] << 16U) | ((uint32_t)p[3] << 24U);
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
    return driver_compat_x64_guest_heap_free_quiescent(module->instance, irp_address);
}

static uint32_t guest_stats_count(driver_compat_windows_module_t *module,
                                  uint64_t device_object, uint64_t file_object,
                                  uint64_t data_buffer) {
    driver_compat_windows_request_result_t req;
    memset(&req, 0, sizeof(req));
    uint8_t raw[32];
    memset(raw, 0, sizeof(raw));
    if (driver_compat_x64_guest_copy_to(module->instance, data_buffer,
                                        raw, 32) != 0) exit(3);
    if (run_request(module, device_object, file_object,
                    DRIVER_COMPAT_WINDOWS_MAJOR_DEVICE_CONTROL, IOCTL_ACC_STATS,
                    0U, 32U, data_buffer, &req) != 0) exit(4);
    if (req.dispatch_status != 0 || req.io_status != 0 || req.information != 32) exit(5);
    if (driver_compat_x64_guest_copy_from(module->instance, data_buffer,
                                          raw, 32) != 0) exit(6);
    if (read_u32(raw) != 0x49414343U) exit(7);
    return read_u32(raw + 4);
}

int main(int argc, char **argv) {
    const char *path = argc > 1
        ? argv[1] : "build/windows-ioctl-access-fixture/ioctl_access.sys";
    FILE *file = fopen(path, "rb");
    if (!file) { fprintf(stderr, "fixture missing: %s\n", path); return 1; }
    if (fseek(file, 0, SEEK_END) != 0) { fclose(file); return 1; }
    long length = ftell(file);
    if (length <= 0 || fseek(file, 0, SEEK_SET) != 0) { fclose(file); return 1; }
    uint8_t *image = malloc((size_t)length);
    CHECK(image != NULL && fread(image, 1U, (size_t)length, file) == (size_t)length);
    fclose(file);

    pe64_image_info_t info;
    CHECK(pe64_inspect_image(image, (uint64_t)length, &info) == 0);
    CHECK(info.subsystem == PE64_SUBSYSTEM_NATIVE);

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
    driver_compat_x64_instance_t *instance = calloc(1U, sizeof(*instance));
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
        'W', 'd', 'm', 'I', 'o', 'c', 't', 'l', 'A', 'c', 'c',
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
    CHECK(module.state == DRIVER_COMPAT_WINDOWS_MODULE_ACTIVE && module.entry_status == 0);

    uint64_t device_object = 0;
    uint32_t count = 0, type = 0, chars = 0, flags = 0;
    CHECK(driver_compat_windows_shim_device_info(
              &module.binding, module.instance,
              module.entry_context.driver_object, 0U, &device_object,
              &count, &type, &chars, &flags) == 0 && device_object != 0);

    uint64_t file_object = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(
              module.instance, 0xD8U, &file_object) == 0);
    CHECK(driver_compat_windows_shim_prepare_file_object(
              module.instance, device_object, file_object) == 0);

    driver_compat_windows_request_result_t req;
    memset(&req, 0, sizeof(req));
    CHECK(run_request(&module, device_object, file_object,
                      DRIVER_COMPAT_WINDOWS_MAJOR_CREATE, 0, 0, 0, 0, &req) == 0);
    CHECK(req.dispatch_status == 0 && req.io_status == 0);

    /* Full 4x4 CTL_CODE Method x Access matrix on prepare_dispatch_irp. */
    uint64_t matrix_irp = 0, matrix_buf = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(
              module.instance, 0x118U, &matrix_irp) == 0);
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(
              module.instance, 64U, &matrix_buf) == 0);
    for (uint32_t method = 0; method < 4U; ++method) {
        for (uint32_t access = 0; access < 4U; ++access) {
            uint32_t code = ACC_IOCTL_CODE(0x22U, 0xB01U, method, access);
            int prc = driver_compat_windows_shim_prepare_dispatch_irp(
                module.instance, device_object, file_object,
                DRIVER_COMPAT_WINDOWS_MAJOR_DEVICE_CONTROL, code,
                16U, 16U, matrix_buf, matrix_irp);
            if (method == 0U) {
                CHECK(prc == 0);
            } else {
                CHECK(prc != 0);
            }
        }
    }
    CHECK(driver_compat_x64_guest_heap_free_quiescent(module.instance,
                                                      matrix_irp) == 0);
    CHECK(driver_compat_x64_guest_heap_free_quiescent(module.instance,
                                                      matrix_buf) == 0);
    puts("PASS HOST MODEL 4x4 Method/Access prepare_dispatch_irp matrix");

    uint64_t data_buffer = 0;
    CHECK(driver_compat_x64_guest_heap_alloc_quiescent(
              module.instance, 64U, &data_buffer) == 0);
    uint32_t base = guest_stats_count(&module, device_object, file_object, data_buffer);

    uint32_t codes[3] = {IOCTL_ACC_XOR_READ, IOCTL_ACC_XOR_WRITE, IOCTL_ACC_XOR_RW};
    uint8_t masks[3] = {0x33U, 0x77U, 0x55U};
    for (int k = 0; k < 3; ++k) {
        uint8_t in[64], out[64];
        for (int i = 0; i < 64; ++i) in[i] = (i < 8) ? (uint8_t)(0x10 + i) : 0xEEU;
        CHECK(driver_compat_x64_guest_copy_to(module.instance, data_buffer,
                                              in, 64) == 0);
        memset(&req, 0, sizeof(req));
        CHECK(run_request(&module, device_object, file_object,
                          DRIVER_COMPAT_WINDOWS_MAJOR_DEVICE_CONTROL, codes[k],
                          8U, 32U, data_buffer, &req) == 0);
        CHECK(req.dispatch_status == 0 && req.io_status == 0 && req.information == 8U);
        CHECK(driver_compat_x64_guest_copy_from(module.instance, data_buffer,
                                                out, 64) == 0);
        for (int i = 0; i < 8; ++i) CHECK(out[i] == (uint8_t)(in[i] ^ masks[k]));
        for (int i = 8; i < 64; ++i) CHECK(out[i] == 0xEEU);
    }

    memset(&req, 0, sizeof(req));
    CHECK(run_request(&module, device_object, file_object,
                      DRIVER_COMPAT_WINDOWS_MAJOR_DEVICE_CONTROL,
                      IOCTL_ACC_UNKNOWN_BUF_R, 8U, 16U, data_buffer, &req) == 0);
    CHECK((uint32_t)req.dispatch_status == 0xC0000010U &&
          (uint32_t)req.io_status == 0xC0000010U && req.information == 0U);

    uint32_t after = guest_stats_count(&module, device_object, file_object, data_buffer);
    CHECK(after == base + 4U);
    printf("PASS HOST MODEL guest access-bit counter delta=%u (3 positive + 1 unknown)\n",
           after - base);

    CHECK(run_request(&module, device_object, file_object,
                      DRIVER_COMPAT_WINDOWS_MAJOR_CLOSE, 0, 0, 0, 0, &req) == 0);
    CHECK(driver_compat_x64_guest_heap_free_quiescent(module.instance,
                                                      data_buffer) == 0);
    CHECK(driver_compat_x64_guest_heap_free_quiescent(module.instance,
                                                      file_object) == 0);
    CHECK(driver_compat_windows_module_stop(
              &module, DRIVER_COMPAT_X64_FUEL_MAX) == 0);
    for (uint32_t steps = 0; steps < 1000000U &&
         module.state == DRIVER_COMPAT_WINDOWS_MODULE_UNLOAD_RUNNING; ++steps) {
        driver_compat_windows_module_step_result_t step =
            driver_compat_windows_module_step(&module);
        CHECK(step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_FAILED &&
              step != DRIVER_COMPAT_WINDOWS_MODULE_STEP_ERROR);
    }
    CHECK(module.state == DRIVER_COMPAT_WINDOWS_MODULE_STOPPED);
    CHECK(driver_compat_windows_module_destroy(&module) == 0);

    free(guest_storage);
    free(boundaries);
    free(instance);
    free(image);
    puts("PASS HOST MODEL IOCTL access/method fixture (not OS runtime evidence)");
    return 0;
}
