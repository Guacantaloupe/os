#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/user/gpu_status_page.h"

static int check(int condition, const char *name) {
    if (!condition) {
        fprintf(stderr, "FAILED: %s\n", name);
        return 1;
    }
    return 0;
}

static int string_equal(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

static const os_gpu_status_row_t *find_row(const os_gpu_status_row_t *rows,
                                           uint32_t count, const char *label) {
    for (uint32_t i = 0; i < count; ++i) {
        if (string_equal(rows[i].label, label)) return &rows[i];
    }
    return 0;
}

int main(void) {
    int failures = 0;

    os_gpu_capability_layer_t driver, userspace, platform, merged;
    os_gpu_capability_layer_reset(&driver);
    os_gpu_capability_layer_reset(&userspace);
    os_gpu_capability_layer_reset(&platform);
    os_gpu_capability_layer_reset(&merged);

    failures += check(os_gpu_capability_layer_set(
                          &driver, OS_GPU_CAP_DISPLAY,
                          OS_GPU_CAP_STATUS_UNSUPPORTED,
                          OS_GPU_REASON_DRIVER_FAILED, 0U, 0U) == 0 &&
                          os_gpu_capability_layer_set(
                              &driver, OS_GPU_CAP_RENDER_3D,
                              OS_GPU_CAP_STATUS_UNSUPPORTED,
                              OS_GPU_REASON_NOT_IMPLEMENTED, 0U, 0U) == 0 &&
                          os_gpu_capability_layer_set(
                              &driver, OS_GPU_CAP_VULKAN,
                              OS_GPU_CAP_STATUS_UNSUPPORTED,
                              OS_GPU_REASON_NOT_IMPLEMENTED, 0U, 0U) == 0,
                      "build the failed-GPU driver layer");
    failures += check(os_gpu_capability_layer_set(
                          &userspace, OS_GPU_CAP_OPENGL,
                          OS_GPU_CAP_STATUS_UNVERIFIED,
                          OS_GPU_REASON_NOT_VALIDATED, 0U, 0U) == 0 &&
                          os_gpu_capability_layer_set(
                              &userspace, OS_GPU_CAP_VULKAN,
                              OS_GPU_CAP_STATUS_SUPPORTED, OS_GPU_REASON_NONE,
                              0U, 0U) == 0 &&
                          os_gpu_capability_layer_set(
                              &userspace, OS_GPU_CAP_SOFTWARE_FALLBACK,
                              OS_GPU_CAP_STATUS_SUPPORTED, OS_GPU_REASON_NONE,
                              0U, 0U) == 0,
                      "build the userspace layer");
    failures += check(os_gpu_capability_layer_set(
                          &platform, OS_GPU_CAP_SOFTWARE_FALLBACK,
                          OS_GPU_CAP_STATUS_SUPPORTED, OS_GPU_REASON_NONE, 0U,
                          0U) == 0,
                      "build the platform layer");
    const os_gpu_capability_layer_t *const layers[] = {
        &driver, &userspace, &platform,
    };
    failures += check(os_gpu_capability_merge(layers, 3U, &merged) == 0,
                      "merge the Settings capability layers");

    const os_gpu_compat_entry_t *amd = os_gpu_compat_by_pci(0x1002U, 0x73BFU);
    os_gpu_status_snapshot_t snapshot;
    memset(&snapshot, 0, sizeof(snapshot));
    snapshot.bus_kind = OS_GPU_BUS_PCI;
    snapshot.device_state = OS_GPU_DEVICE_STATE_FAILED;
    snapshot.driver_id = OS_GPU_DRIVER_AMDGPU;
    snapshot.display_path = OS_GPU_DISPLAY_PATH_FIRMWARE_FRAMEBUFFER;
    snapshot.fallback_active = 1U;
    snapshot.fallback_reason = OS_GPU_DISPLAY_REASON_GPU_INIT_FAILED;
    snapshot.capabilities = &merged;
    snapshot.compat = amd;

    os_gpu_status_row_t rows[OS_GPU_STATUS_MAX_ROWS];
    uint32_t count = os_gpu_status_build(&snapshot, rows,
                                         OS_GPU_STATUS_MAX_ROWS);
    failures += check(count > 8U && count <= OS_GPU_STATUS_MAX_ROWS,
                      "the Settings page produces a bounded row set");
    const os_gpu_status_row_t *row =
        find_row(rows, count, "Graphics device");
    failures += check(row && string_equal(row->value, amd->name) &&
                          row->severity == OS_GPU_STATUS_SEVERITY_INFO,
                      "the page names the recognized GPU");
    row = find_row(rows, count, "Driver");
    failures += check(row && string_equal(row->value, "amdgpu") &&
                          string_equal(row->detail, "failed") &&
                          row->severity == OS_GPU_STATUS_SEVERITY_ERROR,
                      "the page exposes driver identity and failure state");
    row = find_row(rows, count, "Display path");
    failures += check(row &&
                          string_equal(row->value, "firmware framebuffer") &&
                          string_equal(row->detail,
                                       "GPU initialization failed") &&
                          row->severity == OS_GPU_STATUS_SEVERITY_WARNING,
                      "the page shows the firmware-fallback path and reason");
    row = find_row(rows, count, "OpenGL");
    failures += check(row && string_equal(row->value, "unverified") &&
                          string_equal(row->detail, "not validated") &&
                          row->severity == OS_GPU_STATUS_SEVERITY_WARNING,
                      "an unverified userspace API is not shown as supported");
    row = find_row(rows, count, "Vulkan");
    failures += check(row && string_equal(row->value, "unsupported") &&
                          string_equal(row->detail, "not implemented") &&
                          row->severity == OS_GPU_STATUS_SEVERITY_ERROR,
                      "the driver's unsupported Vulkan dominates userspace");
    row = find_row(rows, count, "Software fallback");
    failures += check(row && string_equal(row->value, "supported"),
                      "the page shows the software fallback");
    uint32_t limited = os_gpu_status_build(&snapshot, rows, 10U);
    failures += check(limited == 10U,
                      "the row builder respects the caller's bound");
    failures += check(os_gpu_status_build(&snapshot, rows, 0U) == 0U &&
                          os_gpu_status_build(0, rows, 8U) == 0U &&
                          os_gpu_status_build(&snapshot, 0, 8U) == 0U,
                      "invalid page arguments are rejected");

    os_gpu_capability_layer_reset(&driver);
    os_gpu_capability_layer_reset(&userspace);
    os_gpu_capability_layer_reset(&platform);
    failures += check(os_gpu_capability_layer_set(
                          &driver, OS_GPU_CAP_DISPLAY,
                          OS_GPU_CAP_STATUS_SUPPORTED, OS_GPU_REASON_NONE, 0U,
                          1U) == 0 &&
                          os_gpu_capability_layer_set(
                              &driver, OS_GPU_CAP_RENDER_3D,
                              OS_GPU_CAP_STATUS_EXPERIMENTAL,
                              OS_GPU_REASON_PARTIAL_IMPLEMENTATION, 0U, 1U) ==
                              0 &&
                          os_gpu_capability_layer_set(
                              &driver, OS_GPU_CAP_VULKAN,
                              OS_GPU_CAP_STATUS_UNSUPPORTED,
                              OS_GPU_REASON_NOT_IMPLEMENTED, 0U, 0U) == 0 &&
                          os_gpu_capability_layer_set(
                              &userspace, OS_GPU_CAP_OPENGL,
                              OS_GPU_CAP_STATUS_SUPPORTED, OS_GPU_REASON_NONE,
                              0U, 0U) == 0,
                      "build the initialized VirtIO layers");
    const os_gpu_capability_layer_t *const virtio_layers[] = {
        &driver, &userspace,
    };
    failures += check(os_gpu_capability_merge(virtio_layers, 2U, &merged) == 0,
                      "merge the initialized VirtIO layers");
    memset(&snapshot, 0, sizeof(snapshot));
    snapshot.bus_kind = OS_GPU_BUS_PCI;
    snapshot.device_state = OS_GPU_DEVICE_STATE_INITIALIZED;
    snapshot.driver_id = OS_GPU_DRIVER_VIRTIO_GPU;
    snapshot.display_path = OS_GPU_DISPLAY_PATH_GPU_PROVIDER;
    snapshot.capabilities = &merged;
    snapshot.compat = os_gpu_compat_by_pci(0x1AF4U, 0x1050U);
    count = os_gpu_status_build(&snapshot, rows, OS_GPU_STATUS_MAX_ROWS);
    row = find_row(rows, count, "Driver");
    failures += check(row && string_equal(row->value, "virtio-gpu") &&
                          string_equal(row->detail, "initialized") &&
                          row->severity == OS_GPU_STATUS_SEVERITY_INFO,
                      "an initialized driver is shown as initialized");
    row = find_row(rows, count, "Display path");
    failures += check(row && string_equal(row->value, "GPU provider") &&
                          !string_equal(row->detail,
                                        "GPU initialization failed") &&
                          row->severity == OS_GPU_STATUS_SEVERITY_INFO,
                      "the active GPU provider path is shown");
    row = find_row(rows, count, "3D rendering");
    failures += check(row && string_equal(row->value, "experimental") &&
                          string_equal(row->detail,
                                       "partial implementation") &&
                          row->severity == OS_GPU_STATUS_SEVERITY_NOTICE,
                      "experimental 3D is not shown as fully supported");
    row = find_row(rows, count, "OpenGL");
    failures += check(row && string_equal(row->value, "supported"),
                      "a validated userspace OpenGL layer can be supported");
    row = find_row(rows, count, "Vulkan");
    failures += check(row && string_equal(row->value, "unsupported"),
                      "Vulkan stays unsupported without a driver path");

    if (failures) {
        fprintf(stderr, "GPU status page: %d check(s) FAILED\n", failures);
        return 1;
    }
    puts("GPU status page PASS");
    return 0;
}
