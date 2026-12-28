#include <stdint.h>
#include <stdio.h>

#include "../kernel/include/abi/gpu_3d.h"
#include "../kernel/include/abi/gpu_output.h"

static int check(int condition, const char *name) {
    if (!condition) {
        fprintf(stderr, "FAILED: %s\n", name);
        return 1;
    }
    return 0;
}

int main(void) {
    int failures = 0;

    failures += check(sizeof(ipc_msg_t) == 48,
                      "GPU 3D messages remain 48-byte IPC messages");
    failures += check(OS_GPU_3D_INFO_REQUEST_LABEL !=
                          OS_GPU_OUTPUT_QUERY_REQUEST_LABEL &&
                      OS_GPU_3D_CAPSET_INFO_REQUEST_LABEL !=
                          OS_GPU_OUTPUT_V2_PRESENT_REQUEST_LABEL &&
                      OS_GPU_3D_CAPSET_BLOB_REPLY_LABEL !=
                          OS_GPU_OUTPUT_V2_INFO_REPLY_LABEL,
                      "GPU 3D labels are disjoint from display labels");

    uint64_t request = os_gpu_3d_info_request_data();
    failures += check((uint32_t)(request >> 32) == OS_GPU_3D_ABI_VERSION &&
                      (uint32_t)request == (uint32_t)sizeof(ipc_msg_t),
                      "INFO request carries version and message size");

    uint64_t status = os_gpu_3d_pack_status(OS_GPU_3D_STATUS_INVALID);
    failures += check(os_gpu_3d_status_version(status) ==
                          OS_GPU_3D_ABI_VERSION &&
                      os_gpu_3d_status_value(status) ==
                          OS_GPU_3D_STATUS_INVALID,
                      "versioned invalid status round-trips");

    uint64_t info = os_gpu_3d_pack_info(
        OS_GPU_3D_FEATURE_VIRGL | OS_GPU_3D_FEATURE_VIRGL2 |
            OS_GPU_3D_FEATURE_CAPSET_BLOB | OS_GPU_3D_FEATURE_SYNCHRONOUS,
        2U);
    failures += check(os_gpu_3d_info_feature_flags(info) ==
                          (OS_GPU_3D_FEATURE_VIRGL |
                           OS_GPU_3D_FEATURE_VIRGL2 |
                           OS_GPU_3D_FEATURE_CAPSET_BLOB |
                           OS_GPU_3D_FEATURE_SYNCHRONOUS) &&
                      os_gpu_3d_info_capset_count(info) == 2U,
                      "INFO metadata round-trips");

    uint64_t limits = os_gpu_3d_pack_limits(OS_GPU_3D_MAX_COMMAND_BYTES,
                                            OS_GPU_3D_MAX_RESOURCES);
    failures += check(os_gpu_3d_limits_max_command_bytes(limits) ==
                          OS_GPU_3D_MAX_COMMAND_BYTES &&
                      os_gpu_3d_limits_max_resources(limits) ==
                          OS_GPU_3D_MAX_RESOURCES,
                      "INFO limits round-trip");

    uint64_t ref = os_gpu_3d_pack_capset_ref(2U, 1U);
    failures += check(os_gpu_3d_capset_ref_id(ref) == 2U &&
                      os_gpu_3d_capset_ref_version(ref) == 1U,
                      "CAPSET_BLOB capset reference round-trips");

    uint64_t meta = os_gpu_3d_pack_capset_info(1U, 1U);
    failures += check(os_gpu_3d_capset_info_id(meta) == 1U &&
                      os_gpu_3d_capset_info_max_version(meta) == 1U,
                      "CAPSET_INFO metadata round-trips");

    if (failures) {
        fprintf(stderr, "GPU 3D ABI: %d check(s) FAILED\n", failures);
        return 1;
    }
    puts("GPU 3D ABI PASS");
    return 0;
}
