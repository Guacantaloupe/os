#include <stdint.h>
#include <stdio.h>
#include <string.h>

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

    failures += check(sizeof(os_gpu_3d_resource_create_t) ==
                          OS_GPU_3D_RESOURCE_CREATE_DESCRIPTOR_BYTES &&
                      sizeof(os_gpu_3d_resource_info_t) ==
                          OS_GPU_3D_RESOURCE_INFO_BYTES &&
                      sizeof(os_gpu_3d_execbuffer_header_t) ==
                          OS_GPU_3D_EXECBUFFER_HEADER_BYTES &&
                      sizeof(os_gpu_3d_transfer_t) ==
                          OS_GPU_3D_TRANSFER_BYTES,
                      "general 3D descriptors remain fixed-size records");

    failures += check(
        OS_GPU_3D_CONTEXT_CREATE_REQUEST_LABEL !=
            OS_GPU_OUTPUT_QUERY_REQUEST_LABEL &&
        OS_GPU_3D_RESOURCE_CREATE_REPLY_LABEL !=
            OS_GPU_OUTPUT_V2_PRESENT_REQUEST_LABEL &&
        OS_GPU_3D_EXECBUFFER_REQUEST_LABEL !=
            OS_GPU_3D_CAPSET_INFO_REQUEST_LABEL &&
        OS_GPU_3D_FENCE_WAIT_REPLY_LABEL !=
            OS_GPU_3D_SESSION_CLOSE_REQUEST_LABEL &&
        OS_GPU_3D_TRANSFER_TO_HOST_REQUEST_LABEL !=
            OS_GPU_3D_TRANSFER_FROM_HOST_REPLY_LABEL &&
        OS_GPU_3D_TRANSFER_TO_HOST_REPLY_LABEL !=
            OS_GPU_3D_SESSION_CLOSE_REQUEST_LABEL,
        "general 3D labels are disjoint from query and display labels");

    uint64_t limit_status =
        os_gpu_3d_pack_status(OS_GPU_3D_STATUS_LIMIT);
    failures += check(os_gpu_3d_status_version(limit_status) ==
                          OS_GPU_3D_ABI_VERSION &&
                      os_gpu_3d_status_value(limit_status) ==
                          OS_GPU_3D_STATUS_LIMIT,
                      "new 3D statuses round-trip");

    uint64_t object_ref = os_gpu_3d_pack_object_ref(7U, 3U);
    failures += check(os_gpu_3d_object_ref_handle(object_ref) == 7U &&
                      os_gpu_3d_object_ref_generation(object_ref) == 3U,
                      "3D object reference round-trips handle and generation");

    os_gpu_3d_resource_create_t descriptor;
    memset(&descriptor, 0, sizeof(descriptor));
    descriptor.size = (uint32_t)sizeof(descriptor);
    descriptor.version = OS_GPU_3D_DESCRIPTOR_VERSION;
    descriptor.target = 1U;
    descriptor.format = 4U;
    descriptor.bind = 1U;
    descriptor.width = 64U;
    descriptor.height = 64U;
    descriptor.depth = 1U;
    descriptor.array_size = 1U;
    descriptor.size_bytes = 16384U;
    failures += check(os_gpu_3d_resource_create_descriptor_valid(
                          &descriptor, (uint32_t)sizeof(descriptor)),
                      "valid resource descriptor is accepted");
    failures += check(!os_gpu_3d_resource_create_descriptor_valid(
                          &descriptor,
                          (uint32_t)sizeof(descriptor) - 1U),
                      "truncated resource descriptor is rejected");
    descriptor.width = 0U;
    failures += check(!os_gpu_3d_resource_create_descriptor_valid(
                          &descriptor, (uint32_t)sizeof(descriptor)),
                      "zero-width resource descriptor is rejected");
    descriptor.width = 64U;
    descriptor.version = 2U;
    failures += check(!os_gpu_3d_resource_create_descriptor_valid(
                          &descriptor, (uint32_t)sizeof(descriptor)),
                      "unknown resource descriptor version is rejected");

    os_gpu_3d_transfer_t transfer;
    memset(&transfer, 0, sizeof(transfer));
    transfer.size = (uint32_t)sizeof(transfer);
    transfer.version = OS_GPU_3D_DESCRIPTOR_VERSION;
    transfer.w = 32U;
    transfer.h = 32U;
    transfer.d = 1U;
    failures += check(os_gpu_3d_transfer_valid(
                          &transfer, (uint32_t)sizeof(transfer)),
                      "valid transfer descriptor is accepted");
    failures += check(!os_gpu_3d_transfer_valid(
                          &transfer, (uint32_t)sizeof(transfer) - 1U),
                      "truncated transfer descriptor is rejected");
    transfer.w = 0U;
    failures += check(!os_gpu_3d_transfer_valid(
                          &transfer, (uint32_t)sizeof(transfer)),
                      "zero-width transfer descriptor is rejected");
    transfer.w = 32U;
    transfer.version = 2U;
    failures += check(!os_gpu_3d_transfer_valid(
                          &transfer, (uint32_t)sizeof(transfer)),
                      "unknown transfer descriptor version is rejected");

    os_gpu_3d_execbuffer_header_t header;
    memset(&header, 0, sizeof(header));
    header.size = (uint32_t)sizeof(header);
    header.version = OS_GPU_3D_DESCRIPTOR_VERSION;
    header.resource_count = 2U;
    header.command_offset = 40U;
    header.command_length = 16U;
    failures += check(os_gpu_3d_execbuffer_layout_valid(
                          56U, &header, OS_GPU_3D_MAX_RESOURCES,
                          OS_GPU_3D_MAX_COMMAND_BYTES),
                      "valid execbuffer layout is accepted");
    failures += check(!os_gpu_3d_execbuffer_layout_valid(
                          55U, &header, OS_GPU_3D_MAX_RESOURCES,
                          OS_GPU_3D_MAX_COMMAND_BYTES),
                      "execbuffer truncated at command bytes is rejected");
    header.command_offset = 41U;
    failures += check(!os_gpu_3d_execbuffer_layout_valid(
                          56U, &header, OS_GPU_3D_MAX_RESOURCES,
                          OS_GPU_3D_MAX_COMMAND_BYTES),
                      "misaligned execbuffer command offset is rejected");
    header.command_offset = 40U;
    header.command_length = 15U;
    failures += check(!os_gpu_3d_execbuffer_layout_valid(
                          55U, &header, OS_GPU_3D_MAX_RESOURCES,
                          OS_GPU_3D_MAX_COMMAND_BYTES),
                      "misaligned execbuffer command length is rejected");
    header.command_length = 16U;
    header.resource_count = OS_GPU_3D_MAX_RESOURCES + 1U;
    failures += check(!os_gpu_3d_execbuffer_layout_valid(
                          4096U, &header, OS_GPU_3D_MAX_RESOURCES,
                          OS_GPU_3D_MAX_COMMAND_BYTES),
                      "execbuffer resource limit is enforced");
    header.resource_count = 2U;
    header.reserved[0] = 1U;
    failures += check(!os_gpu_3d_execbuffer_layout_valid(
                          56U, &header, OS_GPU_3D_MAX_RESOURCES,
                          OS_GPU_3D_MAX_COMMAND_BYTES),
                      "execbuffer reserved fields must be zero");
    header.reserved[0] = 0U;
    header.flags = 1U;
    failures += check(!os_gpu_3d_execbuffer_layout_valid(
                          56U, &header, OS_GPU_3D_MAX_RESOURCES,
                          OS_GPU_3D_MAX_COMMAND_BYTES),
                      "unsupported v1 execbuffer flags are rejected");

    if (failures) {
        fprintf(stderr, "GPU 3D ABI: %d check(s) FAILED\n", failures);
        return 1;
    }
    puts("GPU 3D ABI PASS");
    return 0;
}
