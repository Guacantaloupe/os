#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/include/abi/gpu_3d.h"
#include "../kernel/include/abi/gpu_info.h"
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
                      "GPU info messages remain 48-byte IPC messages");
    failures += check(os_gpu_info_request_data() ==
                          (((uint64_t)OS_GPU_INFO_ABI_VERSION << 32) |
                           (uint32_t)sizeof(ipc_msg_t)),
                      "INFO request word carries version and message size");

    const uint64_t labels[] = {
        OS_GPU_INFO_INFO_REQUEST_LABEL,
        OS_GPU_INFO_INFO_REPLY_LABEL,
        OS_GPU_INFO_DEVICE_REQUEST_LABEL,
        OS_GPU_INFO_DEVICE_REPLY_LABEL,
        OS_GPU_INFO_DRIVER_REQUEST_LABEL,
        OS_GPU_INFO_DRIVER_REPLY_LABEL,
        OS_GPU_INFO_MEMORY_REQUEST_LABEL,
        OS_GPU_INFO_MEMORY_REPLY_LABEL,
        OS_GPU_INFO_CAPABILITY_AT_REQUEST_LABEL,
        OS_GPU_INFO_CAPABILITY_AT_REPLY_LABEL,
        OS_GPU_INFO_CONNECTOR_AT_REQUEST_LABEL,
        OS_GPU_INFO_CONNECTOR_AT_REPLY_LABEL,
        OS_GPU_INFO_DISPLAY_STATE_REQUEST_LABEL,
        OS_GPU_INFO_DISPLAY_STATE_REPLY_LABEL,
        OS_GPU_INFO_LOCATION_REQUEST_LABEL,
        OS_GPU_INFO_LOCATION_REPLY_LABEL,
    };
    for (unsigned i = 0; i < sizeof(labels) / sizeof(labels[0]); ++i) {
        failures += check(labels[i] != OS_GPU_OUTPUT_QUERY_REQUEST_LABEL &&
                              labels[i] != OS_GPU_OUTPUT_V2_INFO_REQUEST_LABEL &&
                              labels[i] != OS_GPU_OUTPUT_V2_PRESENT_REPLY_LABEL &&
                              labels[i] != OS_GPU_3D_INFO_REQUEST_LABEL &&
                              labels[i] != OS_GPU_3D_EXECBUFFER_REPLY_LABEL,
                          "GPU info labels are disjoint from display/3D labels");
        for (unsigned j = i + 1U; j < sizeof(labels) / sizeof(labels[0]); ++j)
            failures += check(labels[i] != labels[j],
                              "GPU info labels are unique");
    }

    uint64_t status = os_gpu_info_pack_status(OS_GPU_INFO_STATUS_NOT_FOUND);
    failures += check(os_gpu_info_status_version(status) ==
                          OS_GPU_INFO_ABI_VERSION &&
                      os_gpu_info_status_value(status) ==
                          OS_GPU_INFO_STATUS_NOT_FOUND &&
                      os_gpu_info_status_valid(status),
                      "versioned status round-trips");
    failures += check(!os_gpu_info_status_valid(
                          ((uint64_t)2U << 32) | OS_GPU_INFO_STATUS_OK),
                      "unknown ABI version status is rejected");

    uint64_t identity = os_gpu_info_pack_identity(0x1AF4U, 0x1050U, 0x1AF4U,
                                                  0x0001U);
    failures += check(os_gpu_info_identity_vendor(identity) == 0x1AF4U &&
                          os_gpu_info_identity_device(identity) == 0x1050U &&
                          os_gpu_info_identity_subsystem_vendor(identity) ==
                              0x1AF4U &&
                          os_gpu_info_identity_subsystem_device(identity) ==
                              0x0001U,
                      "PCI identity round-trips vendor/device/subsystem");

    uint64_t bus = os_gpu_info_pack_bus(0xA1U, OS_GPU_BUS_PCI,
                                        OS_GPU_DEVICE_STATE_DEGRADED, 3U,
                                        0U, 0x12U, 0x34U);
    failures += check(os_gpu_info_bus_revision(bus) == 0xA1U &&
                          os_gpu_info_bus_kind(bus) == OS_GPU_BUS_PCI &&
                          os_gpu_info_bus_device_state(bus) ==
                              OS_GPU_DEVICE_STATE_DEGRADED &&
                          os_gpu_info_bus_function(bus) == 3U &&
                          os_gpu_info_bus_domain(bus) == 0U &&
                          os_gpu_info_bus_bus(bus) == 0x12U &&
                          os_gpu_info_bus_device(bus) == 0x34U,
                      "bus/state/revision pack round-trips");

    uint64_t counts = os_gpu_info_pack_counts(25U, 1U);
    failures += check(os_gpu_info_capability_count(counts) == 25U &&
                          os_gpu_info_connector_count(counts) == 1U,
                      "INFO counts round-trip");
    uint64_t provider = os_gpu_info_pack_provider(
        OS_GPU_INFO_PROVIDER_FLAG_DISPLAY | OS_GPU_INFO_PROVIDER_FLAG_RESET,
        7U);
    failures += check(os_gpu_info_provider_flags(provider) ==
                          (OS_GPU_INFO_PROVIDER_FLAG_DISPLAY |
                           OS_GPU_INFO_PROVIDER_FLAG_RESET) &&
                      os_gpu_info_provider_reset_epoch(provider) == 7U,
                      "provider flags and reset epoch round-trip");

    uint64_t driver = os_gpu_info_pack_driver(
        OS_GPU_DRIVER_VIRTIO_GPU, 0x00010000U,
        OS_GPU_DEVICE_STATE_INITIALIZED,
        OS_GPU_INFO_DRIVER_FLAG_NATIVE | OS_GPU_INFO_DRIVER_FLAG_STUB);
    failures += check(os_gpu_info_driver_id(driver) == OS_GPU_DRIVER_VIRTIO_GPU &&
                          os_gpu_info_driver_version(driver) == 0x00010000U &&
                          os_gpu_info_driver_state(driver) ==
                              OS_GPU_DEVICE_STATE_INITIALIZED &&
                          os_gpu_info_driver_flags(driver) ==
                              (OS_GPU_INFO_DRIVER_FLAG_NATIVE |
                               OS_GPU_INFO_DRIVER_FLAG_STUB),
                      "driver identity/version/state round-trip");
    uint64_t firmware = os_gpu_info_pack_firmware(0x12U, 0x0007000AU);
    failures += check(os_gpu_info_firmware_id(firmware) == 0x12U &&
                          os_gpu_info_firmware_version(firmware) == 0x0007000AU,
                      "firmware identity round-trips");

    uint64_t cap = os_gpu_info_capability_head(
        OS_GPU_CAP_RENDER_3D, OS_GPU_CAP_STATUS_EXPERIMENTAL,
        OS_GPU_REASON_PARTIAL_IMPLEMENTATION, OS_GPU_INFO_CAP_FLAG_RUNTIME);
    failures += check(os_gpu_info_capability_id(cap) == OS_GPU_CAP_RENDER_3D &&
                          os_gpu_info_capability_status(cap) ==
                              OS_GPU_CAP_STATUS_EXPERIMENTAL &&
                          os_gpu_info_capability_reason(cap) ==
                              OS_GPU_REASON_PARTIAL_IMPLEMENTATION &&
                          os_gpu_info_capability_flags(cap) ==
                              OS_GPU_INFO_CAP_FLAG_RUNTIME,
                      "capability head round-trips");

    uint64_t connector = os_gpu_info_pack_connector(
        0U, OS_GPU_CONNECTOR_TYPE_VIRTUAL,
        OS_GPU_CONNECTOR_FLAG_CONNECTED | OS_GPU_CONNECTOR_FLAG_PRIMARY);
    failures += check(os_gpu_info_connector_id(connector) == 0U &&
                          os_gpu_info_connector_type(connector) ==
                              OS_GPU_CONNECTOR_TYPE_VIRTUAL &&
                          os_gpu_info_connector_flags(connector) ==
                              (OS_GPU_CONNECTOR_FLAG_CONNECTED |
                               OS_GPU_CONNECTOR_FLAG_PRIMARY),
                      "connector identity/flags round-trip");
    uint64_t modes = os_gpu_info_pack_connector_modes(12U, 256U, 3U);
    failures += check(os_gpu_info_connector_mode_count(modes) == 12U &&
                          os_gpu_info_connector_edid_bytes(modes) == 256U &&
                          os_gpu_info_connector_current_mode(modes) == 3U,
                      "connector mode/EDID metadata round-trips");

    uint64_t dimensions = os_gpu_info_pack_dimensions(1920U, 1080U);
    failures += check(os_gpu_info_width(dimensions) == 1920U &&
                          os_gpu_info_height(dimensions) == 1080U,
                      "display dimensions round-trip");
    uint64_t display = os_gpu_info_pack_display_state(
        OS_GPU_DISPLAY_PATH_FIRMWARE_FRAMEBUFFER, 1U,
        OS_GPU_DISPLAY_REASON_GPU_INIT_FAILED,
        OS_GPU_INFO_PROVIDER_FLAG_DISPLAY);
    failures += check(os_gpu_info_display_path(display) ==
                          OS_GPU_DISPLAY_PATH_FIRMWARE_FRAMEBUFFER &&
                          os_gpu_info_display_fallback_active(display) == 1U &&
                          os_gpu_info_display_fallback_reason(display) ==
                              OS_GPU_DISPLAY_REASON_GPU_INIT_FAILED &&
                          os_gpu_info_display_provider_flags(display) ==
                              OS_GPU_INFO_PROVIDER_FLAG_DISPLAY,
                      "display path/fallback state round-trips");

    uint64_t location = os_gpu_info_pack_location(20U, 8U);
    failures += check(os_gpu_info_location_total(location) == 20U &&
                          os_gpu_info_location_written(location) == 8U,
                      "location chunk metadata round-trips");

    failures += check(os_gpu_info_capability_id_valid(OS_GPU_CAP_DISPLAY) &&
                          os_gpu_info_capability_id_valid(OS_GPU_CAP_LAST) &&
                          !os_gpu_info_capability_id_valid(0U) &&
                          !os_gpu_info_capability_id_valid(
                              OS_GPU_CAP_LAST + 1U),
                      "capability ID bounds are enforced");
    failures += check(OS_GPU_CAP_LAST < OS_GPU_INFO_MAX_CAPABILITIES,
                      "capability list fits the published bound");
    failures += check(os_gpu_info_capability_consistent(
                          OS_GPU_CAP_STATUS_SUPPORTED, OS_GPU_REASON_NONE) &&
                          !os_gpu_info_capability_consistent(
                              OS_GPU_CAP_STATUS_SUPPORTED,
                              OS_GPU_REASON_NOT_IMPLEMENTED) &&
                          os_gpu_info_capability_consistent(
                              OS_GPU_CAP_STATUS_UNSUPPORTED,
                              OS_GPU_REASON_NOT_IMPLEMENTED) &&
                          !os_gpu_info_capability_consistent(
                              OS_GPU_CAP_STATUS_UNSUPPORTED,
                              OS_GPU_REASON_NONE),
                      "supported/unsupported records require consistent reasons");
    failures += check(os_gpu_info_device_state_valid(
                          OS_GPU_DEVICE_STATE_DISCOVERED) &&
                          os_gpu_info_device_state_valid(
                              OS_GPU_DEVICE_STATE_INITIALIZED) &&
                          os_gpu_info_device_state_valid(
                              OS_GPU_DEVICE_STATE_DEGRADED) &&
                          !os_gpu_info_device_state_valid(6U),
                      "device discovery states are bounded");

    if (failures) {
        fprintf(stderr, "GPU info ABI: %d check(s) FAILED\n", failures);
        return 1;
    }
    puts("GPU info ABI PASS");
    return 0;
}
