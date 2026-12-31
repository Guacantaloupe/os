#ifndef OS_ABI_GPU_INFO_H
#define OS_ABI_GPU_INFO_H

#include <stdint.h>
#include "ipc.h"

/*
 * Versioned, vendor-neutral GPU information and capability ABI.
 *
 * This is the query surface of the unified GPU driver interface. It is
 * deliberately separate from the display contract (gpu_output.h) and the 3D
 * execution contract (gpu_3d.h): a driver may answer queries even when it
 * cannot present a frame yet, and answering a query never grants authority to
 * touch MMIO, DMA, the display engine, or a render context.
 *
 * A provider (the GPU driver service) answers with what it can prove about
 * itself. It must not infer "supported" from "the device was discovered" or
 * "a driver binary exists". Capabilities the provider does not implement are
 * reported UNSUPPORTED with a reason, capabilities it cannot validate are
 * UNVERIFIED, and only paths with recorded evidence from the provider's own
 * validation are SUPPORTED. The platform/user-space layers describe the rest
 * (Mesa GL/GLES/EGL/Vulkan, the compositor fallback path, media userspace) and
 * consumers merge the layers with gpu_capability_model.h.
 *
 * Requests are fixed 48-byte ipc_msg_t values and carry no capability. Every
 * request starts with data[0]=(OS_GPU_INFO_ABI_VERSION << 32) |
 * sizeof(ipc_msg_t). Replies put the versioned status in data[0]. Unknown
 * labels, wrong versions, nonzero reserved words, no-capability violations,
 * and out-of-range indices are rejected with INVALID; an index that is in
 * range but has no object is NOT_FOUND. Client validation errors must never
 * fault the provider queue.
 *
 * Index-based query design:
 *
 *   INFO            data[1]=capability count; connector count; provider flags
 *                   and reset epoch.
 *   DEVICE          PCI/DT identity and discovery state (recognized, bound,
 *                   initialized, degraded, failed are distinct values).
 *   DRIVER          driver identity/version, driver state, firmware identity.
 *   MEMORY          per-kind total and used bytes; total 0 means "not exposed
 *                   by this provider", never "zero bytes installed".
 *   CAPABILITY_AT   one provider-layer capability record per ordinal.
 *   CONNECTOR_AT    one connector: type, connection flags, EDID byte count,
 *                   mode count, current mode index.
 *   DISPLAY_STATE   the active display path (GPU provider, firmware
 *                   framebuffer, software framebuffer, recovery) and the
 *                   provider's display dimensions. This is the provider's view;
 *                   the compositor owns the final fallback decision.
 *   LOCATION        bounded UTF-8 location string (PCI BDF or device-tree
 *                   path) in 8-byte chunks.
 *
 * A capability record describes one capability ID with a status and a
 * limitation reason. Enumeration order is provider-defined; callers use the
 * returned capability ID, not the ordinal. An absent capability ID means this
 * layer has no opinion, which is different from UNSUPPORTED.
 */

#define OS_GPU_INFO_ABI_VERSION 1U

#define OS_GPU_INFO_INFO_REQUEST_LABEL          0x4F534750554F3100ULL
#define OS_GPU_INFO_INFO_REPLY_LABEL            0x4F534750554F3101ULL
#define OS_GPU_INFO_DEVICE_REQUEST_LABEL        0x4F534750554F3200ULL
#define OS_GPU_INFO_DEVICE_REPLY_LABEL          0x4F534750554F3201ULL
#define OS_GPU_INFO_DRIVER_REQUEST_LABEL        0x4F534750554F3300ULL
#define OS_GPU_INFO_DRIVER_REPLY_LABEL          0x4F534750554F3301ULL
#define OS_GPU_INFO_MEMORY_REQUEST_LABEL        0x4F534750554F3400ULL
#define OS_GPU_INFO_MEMORY_REPLY_LABEL          0x4F534750554F3401ULL
#define OS_GPU_INFO_CAPABILITY_AT_REQUEST_LABEL 0x4F534750554F3500ULL
#define OS_GPU_INFO_CAPABILITY_AT_REPLY_LABEL   0x4F534750554F3501ULL
#define OS_GPU_INFO_CONNECTOR_AT_REQUEST_LABEL  0x4F534750554F3600ULL
#define OS_GPU_INFO_CONNECTOR_AT_REPLY_LABEL    0x4F534750554F3601ULL
#define OS_GPU_INFO_DISPLAY_STATE_REQUEST_LABEL 0x4F534750554F3700ULL
#define OS_GPU_INFO_DISPLAY_STATE_REPLY_LABEL   0x4F534750554F3701ULL
#define OS_GPU_INFO_LOCATION_REQUEST_LABEL      0x4F534750554F3800ULL
#define OS_GPU_INFO_LOCATION_REPLY_LABEL        0x4F534750554F3801ULL

/* Bounded response sizes. Providers must not report larger values. */
#define OS_GPU_INFO_MAX_CAPABILITIES 64U
#define OS_GPU_INFO_MAX_CONNECTORS   16U
#define OS_GPU_INFO_MAX_MODES        256U
#define OS_GPU_INFO_MAX_LOCATION_BYTES 64U

enum {
    OS_GPU_INFO_STATUS_OK = 0,
    OS_GPU_INFO_STATUS_ERROR = -1,
    OS_GPU_INFO_STATUS_UNSUPPORTED = -2,
    OS_GPU_INFO_STATUS_STALE = -3,
    OS_GPU_INFO_STATUS_NOT_FOUND = -4,
    OS_GPU_INFO_STATUS_INVALID = -5,
    OS_GPU_INFO_STATUS_LIMIT = -6,
    OS_GPU_INFO_STATUS_BUSY = -7,
    OS_GPU_INFO_STATUS_TIMEOUT = -8,
    OS_GPU_INFO_STATUS_FAULT = -9,
};

/* How the device reached the OS. ACPI is a platform-description source like
 * device-tree; UEFI_GOP describes a boot framebuffer with no bound driver. */
enum {
    OS_GPU_BUS_UNKNOWN = 0,
    OS_GPU_BUS_PCI = 1,
    OS_GPU_BUS_PLATFORM_DT = 2,
    OS_GPU_BUS_ACPI = 3,
    OS_GPU_BUS_UEFI_GOP = 4,
};

/* Device discovery is stateful. "Recognized" alone is never "bound" or
 * "initialized". A device that cannot complete initialization is FAILED and
 * must leave the firmware framebuffer path usable. DEGRADED means the driver
 * is active with a documented loss of function (for example no connected
 * output, no 3D, or no EDID). */
enum {
    OS_GPU_DEVICE_STATE_UNKNOWN = 0,
    OS_GPU_DEVICE_STATE_DISCOVERED = 1,
    OS_GPU_DEVICE_STATE_BOUND = 2,
    OS_GPU_DEVICE_STATE_INITIALIZED = 3,
    OS_GPU_DEVICE_STATE_DEGRADED = 4,
    OS_GPU_DEVICE_STATE_FAILED = 5,
};

/* Stable driver identities. A driver that is only a probe, firmware stager or
 * compatibility wrapper has its own value and must not report the vendor's
 * production driver identity. */
enum {
    OS_GPU_DRIVER_NONE = 0,
    OS_GPU_DRIVER_VIRTIO_GPU = 1,
    OS_GPU_DRIVER_UEFI_GOP = 2,
    OS_GPU_DRIVER_SIMPLE_FRAMEBUFFER = 3,
    OS_GPU_DRIVER_I915 = 4,
    OS_GPU_DRIVER_XE = 5,
    OS_GPU_DRIVER_AMDGPU = 6,
    OS_GPU_DRIVER_NOUVEAU = 7,
    OS_GPU_DRIVER_NOVA = 8,
    OS_GPU_DRIVER_PANFROST = 9,
    OS_GPU_DRIVER_PANTHOR = 10,
    OS_GPU_DRIVER_FREEDRENO = 11,
    OS_GPU_DRIVER_MSM = 12,
    OS_GPU_DRIVER_VC4 = 13,
    OS_GPU_DRIVER_V3D = 14,
    OS_GPU_DRIVER_TEGRA = 15,
    OS_GPU_DRIVER_AMD_LEASE_STUB = 16,
    OS_GPU_DRIVER_INTEL_STAGING_STUB = 17,
    OS_GPU_DRIVER_NVIDIA_STAGING_STUB = 18,
};

enum {
    OS_GPU_INFO_DRIVER_FLAG_FIRMWARE_PRESENT = 1U << 0,
    OS_GPU_INFO_DRIVER_FLAG_FIRMWARE_LOADED = 1U << 1,
    OS_GPU_INFO_DRIVER_FLAG_FIRMWARE_READ_ONLY = 1U << 2,
    OS_GPU_INFO_DRIVER_FLAG_STUB = 1U << 3,
    OS_GPU_INFO_DRIVER_FLAG_NATIVE = 1U << 4,
};

/* Capability IDs. New IDs append; existing numeric values are frozen. */
enum {
    OS_GPU_CAP_DISPLAY = 1,          /* basic scanout / framebuffer output */
    OS_GPU_CAP_RENDER_2D_ACCEL,      /* accelerated 2D blit/fill */
    OS_GPU_CAP_RENDER_3D,            /* general 3D command submission */
    OS_GPU_CAP_OPENGL,
    OS_GPU_CAP_OPENGLES,
    OS_GPU_CAP_VULKAN,
    OS_GPU_CAP_EGL,
    OS_GPU_CAP_DMABUF,               /* PRIME/linux-dmabuf export and import */
    OS_GPU_CAP_VSYNC,                /* vblank-synchronised presentation */
    OS_GPU_CAP_PAGE_FLIP,            /* queued, vblank-safe page flip */
    OS_GPU_CAP_MULTI_OUTPUT,         /* independent outputs / multi-monitor */
    OS_GPU_CAP_HOTPLUG,
    OS_GPU_CAP_EDID,
    OS_GPU_CAP_ROTATION,
    OS_GPU_CAP_SCALING,
    OS_GPU_CAP_BRIGHTNESS,
    OS_GPU_CAP_COLOR_MANAGEMENT,
    OS_GPU_CAP_HARDWARE_CURSOR,
    OS_GPU_CAP_RESET,                /* device reset and post-reset recovery */
    OS_GPU_CAP_POWER_MANAGEMENT,     /* runtime power states / suspend-resume */
    OS_GPU_CAP_HYBRID_GRAPHICS,
    OS_GPU_CAP_PROCESS_ISOLATION,    /* per-process ownership and isolation */
    OS_GPU_CAP_SHARED_MEMORY,        /* CPU/GPU shared buffer coherence */
    OS_GPU_CAP_DMA_IOMMU,            /* device access through an IOMMU domain */
    OS_GPU_CAP_VIDEO_DECODE,
    OS_GPU_CAP_VIDEO_ENCODE,
    OS_GPU_CAP_FENCE_TIMEOUT,        /* timeout and faulted-fence reporting */
    OS_GPU_CAP_KMS_MODESET,          /* general connector/mode management */
    OS_GPU_CAP_SOFTWARE_FALLBACK,    /* software rendering/presentation path */
    OS_GPU_CAP_LAST = OS_GPU_CAP_SOFTWARE_FALLBACK,
};

/* Severity order used by the merge model:
 * UNSUPPORTED < UNVERIFIED < EXPERIMENTAL < SUPPORTED.
 * The effective state is the weakest state any authoritative layer reports. */
enum {
    OS_GPU_CAP_STATUS_UNSUPPORTED = 0,
    OS_GPU_CAP_STATUS_SUPPORTED = 1,
    OS_GPU_CAP_STATUS_EXPERIMENTAL = 2,
    OS_GPU_CAP_STATUS_UNVERIFIED = 3,
};

/* Reason values are stable numeric values. A human-readable explanation is
 * produced by the model's name table; providers with a device-specific detail
 * can carry it in the capability record's detail word. */
enum {
    OS_GPU_REASON_NONE = 0,
    OS_GPU_REASON_NOT_IMPLEMENTED = 1,
    OS_GPU_REASON_DRIVER_MISSING = 2,
    OS_GPU_REASON_PROBE_ONLY = 3,
    OS_GPU_REASON_FIRMWARE_MISSING = 4,
    OS_GPU_REASON_USERSPACE_MISSING = 5,
    OS_GPU_REASON_PARTIAL_IMPLEMENTATION = 6,
    OS_GPU_REASON_NOT_VALIDATED = 7,
    OS_GPU_REASON_QEMU_ONLY = 8,
    OS_GPU_REASON_NEEDS_PHYSICAL_HARDWARE = 9,
    OS_GPU_REASON_DISABLED_BY_POLICY = 10,
    OS_GPU_REASON_IOMMU_REQUIRED = 11,
    OS_GPU_REASON_DEVICE_UNSUPPORTED = 12,
    OS_GPU_REASON_RESOURCE_LIMIT = 13,
    OS_GPU_REASON_EDID_UNAVAILABLE = 14,
    OS_GPU_REASON_NOT_EXPOSED = 15,
    OS_GPU_REASON_DRIVER_FAILED = 16,
    OS_GPU_REASON_BLOCKED = 17,
    OS_GPU_REASON_SIMULATION_ONLY = 18,
};

enum {
    OS_GPU_INFO_PROVIDER_FLAG_DISPLAY = 1U << 0,
    OS_GPU_INFO_PROVIDER_FLAG_MODESET = 1U << 1,
    OS_GPU_INFO_PROVIDER_FLAG_EDID = 1U << 2,
    OS_GPU_INFO_PROVIDER_FLAG_HOTPLUG = 1U << 3,
    OS_GPU_INFO_PROVIDER_FLAG_RESET = 1U << 4,
    OS_GPU_INFO_PROVIDER_FLAG_SHARED_DMA = 1U << 5,
    OS_GPU_INFO_PROVIDER_FLAG_3D_ENDPOINT = 1U << 6,
    OS_GPU_INFO_PROVIDER_FLAG_FALLBACK_READY = 1U << 7,
};

enum {
    OS_GPU_INFO_CAP_FLAG_RUNTIME = 1U << 0,  /* recomputed at query time */
    OS_GPU_INFO_CAP_FLAG_RESTRICTED = 1U << 1,
};

enum {
    OS_GPU_MEMORY_VRAM = 1,
    OS_GPU_MEMORY_SYSTEM = 2,
    OS_GPU_MEMORY_GPU_VISIBLE = 3,
    OS_GPU_MEMORY_SHARED = 4,
};

enum {
    OS_GPU_CONNECTOR_TYPE_UNKNOWN = 0,
    OS_GPU_CONNECTOR_TYPE_VIRTUAL = 1,
    OS_GPU_CONNECTOR_TYPE_HDMI = 2,
    OS_GPU_CONNECTOR_TYPE_DISPLAYPORT = 3,
    OS_GPU_CONNECTOR_TYPE_EMBEDDED = 4,
    OS_GPU_CONNECTOR_TYPE_VGA = 5,
    OS_GPU_CONNECTOR_TYPE_DVI = 6,
    OS_GPU_CONNECTOR_TYPE_LVDS = 7,
    OS_GPU_CONNECTOR_TYPE_EDP = 8,
};

enum {
    OS_GPU_CONNECTOR_FLAG_CONNECTED = 1U << 0,
    OS_GPU_CONNECTOR_FLAG_PRIMARY = 1U << 1,
    OS_GPU_CONNECTOR_FLAG_EDID_VALID = 1U << 2,
    OS_GPU_CONNECTOR_FLAG_HOTPLUGGABLE = 1U << 3,
    OS_GPU_CONNECTOR_FLAG_INTERNAL = 1U << 4,
};

/* Display path reported by the platform/compositor layer. The provider's
 * DISPLAY_STATE answer uses GPU_PROVIDER when it owns a usable scanout, and
 * NONE otherwise. Firmware/software/recovery are decided by the platform,
 * which knows whether the firmware framebuffer survived. */
enum {
    OS_GPU_DISPLAY_PATH_NONE = 0,
    OS_GPU_DISPLAY_PATH_GPU_PROVIDER = 1,
    OS_GPU_DISPLAY_PATH_FIRMWARE_FRAMEBUFFER = 2,
    OS_GPU_DISPLAY_PATH_SOFTWARE_FRAMEBUFFER = 3,
    OS_GPU_DISPLAY_PATH_RECOVERY_ONLY = 4,
};

enum {
    OS_GPU_DISPLAY_REASON_NONE = 0,
    OS_GPU_DISPLAY_REASON_GPU_NOT_PRESENT = 1,
    OS_GPU_DISPLAY_REASON_GPU_NOT_BOUND = 2,
    OS_GPU_DISPLAY_REASON_GPU_NOT_INITIALIZED = 3,
    OS_GPU_DISPLAY_REASON_GPU_INIT_FAILED = 4,
    OS_GPU_DISPLAY_REASON_GPU_DEGRADED = 5,
    OS_GPU_DISPLAY_REASON_PROVIDER_LOST = 6,
    OS_GPU_DISPLAY_REASON_USER_REQUEST = 7,
    OS_GPU_DISPLAY_REASON_NO_MEMORY = 8,
    OS_GPU_DISPLAY_REASON_FIRMWARE_FRAMEBUFFER_UNAVAILABLE = 9,
};

#define OS_GPU_INFO_PACK_FAILED 0ULL

static inline uint64_t os_gpu_info_request_data(void) {
    return ((uint64_t)OS_GPU_INFO_ABI_VERSION << 32) |
           (uint32_t)sizeof(ipc_msg_t);
}

static inline uint64_t os_gpu_info_pack_status(int32_t status) {
    return ((uint64_t)OS_GPU_INFO_ABI_VERSION << 32) | (uint32_t)status;
}

static inline uint32_t os_gpu_info_status_version(uint64_t value) {
    return (uint32_t)(value >> 32);
}

static inline int32_t os_gpu_info_status_value(uint64_t value) {
    return (int32_t)(uint32_t)value;
}

static inline uint64_t os_gpu_info_pack_identity(uint16_t vendor,
                                                 uint16_t device,
                                                 uint16_t subsystem_vendor,
                                                 uint16_t subsystem_device) {
    return ((uint64_t)vendor << 48) | ((uint64_t)device << 32) |
           ((uint64_t)subsystem_vendor << 16) | subsystem_device;
}

static inline uint16_t os_gpu_info_identity_vendor(uint64_t value) {
    return (uint16_t)(value >> 48);
}

static inline uint16_t os_gpu_info_identity_device(uint64_t value) {
    return (uint16_t)(value >> 32);
}

static inline uint16_t os_gpu_info_identity_subsystem_vendor(uint64_t value) {
    return (uint16_t)(value >> 16);
}

static inline uint16_t os_gpu_info_identity_subsystem_device(uint64_t value) {
    return (uint16_t)value;
}

static inline uint64_t os_gpu_info_pack_bus(uint8_t revision,
                                            uint8_t bus_kind,
                                            uint8_t device_state,
                                            uint8_t function,
                                            uint16_t domain,
                                            uint8_t bus,
                                            uint8_t device) {
    return ((uint64_t)revision << 56) | ((uint64_t)bus_kind << 48) |
           ((uint64_t)device_state << 40) | ((uint64_t)function << 32) |
           ((uint64_t)domain << 16) | ((uint64_t)bus << 8) | device;
}

static inline uint8_t os_gpu_info_bus_revision(uint64_t value) {
    return (uint8_t)(value >> 56);
}

static inline uint8_t os_gpu_info_bus_kind(uint64_t value) {
    return (uint8_t)(value >> 48);
}

static inline uint8_t os_gpu_info_bus_device_state(uint64_t value) {
    return (uint8_t)(value >> 40);
}

static inline uint8_t os_gpu_info_bus_function(uint64_t value) {
    return (uint8_t)(value >> 32);
}

static inline uint16_t os_gpu_info_bus_domain(uint64_t value) {
    return (uint16_t)(value >> 16);
}

static inline uint8_t os_gpu_info_bus_bus(uint64_t value) {
    return (uint8_t)(value >> 8);
}

static inline uint8_t os_gpu_info_bus_device(uint64_t value) {
    return (uint8_t)value;
}

/* INFO reply: data[1]=packed counts, data[2]=packed flags/epoch. */
static inline uint64_t os_gpu_info_pack_counts(uint32_t capability_count,
                                               uint32_t connector_count) {
    return ((uint64_t)capability_count << 32) | connector_count;
}

static inline uint32_t os_gpu_info_capability_count(uint64_t value) {
    return (uint32_t)(value >> 32);
}

static inline uint32_t os_gpu_info_connector_count(uint64_t value) {
    return (uint32_t)value;
}

static inline uint64_t os_gpu_info_pack_provider(uint32_t flags,
                                                 uint32_t reset_epoch) {
    return ((uint64_t)reset_epoch << 32) | flags;
}

static inline uint32_t os_gpu_info_provider_flags(uint64_t value) {
    return (uint32_t)value;
}

static inline uint32_t os_gpu_info_provider_reset_epoch(uint64_t value) {
    return (uint32_t)(value >> 32);
}

/* DRIVER reply: data[1]=identity/state, data[2]=firmware. */
static inline uint64_t os_gpu_info_pack_driver(uint8_t driver_id,
                                               uint32_t driver_version,
                                               uint8_t driver_state,
                                               uint8_t flags) {
    return ((uint64_t)driver_id << 48) | ((uint64_t)driver_state << 40) |
           ((uint64_t)flags << 32) | driver_version;
}

static inline uint8_t os_gpu_info_driver_id(uint64_t value) {
    return (uint8_t)(value >> 48);
}

static inline uint8_t os_gpu_info_driver_state(uint64_t value) {
    return (uint8_t)(value >> 40);
}

static inline uint8_t os_gpu_info_driver_flags(uint64_t value) {
    return (uint8_t)(value >> 32);
}

static inline uint32_t os_gpu_info_driver_version(uint64_t value) {
    return (uint32_t)value;
}

static inline uint64_t os_gpu_info_pack_firmware(uint32_t firmware_id,
                                                 uint32_t firmware_version) {
    return ((uint64_t)firmware_id << 32) | firmware_version;
}

static inline uint32_t os_gpu_info_firmware_id(uint64_t value) {
    return (uint32_t)(value >> 32);
}

static inline uint32_t os_gpu_info_firmware_version(uint64_t value) {
    return (uint32_t)value;
}

/* MEMORY reply: data[1]=total_bytes, data[2]=used_bytes. total==0 means the
 * provider does not expose that memory kind, never a size of zero bytes. */

/* CAPABILITY_AT reply: data[1]=head, data[2]=provider-defined detail. */
static inline uint64_t os_gpu_info_capability_head(uint8_t capability_id,
                                                   uint8_t status,
                                                   uint8_t reason,
                                                   uint8_t flags) {
    return ((uint64_t)capability_id << 32) | ((uint64_t)reason << 16) |
           ((uint64_t)status << 8) | flags;
}

static inline uint8_t os_gpu_info_capability_id(uint64_t head) {
    return (uint8_t)(head >> 32);
}

static inline uint8_t os_gpu_info_capability_status(uint64_t head) {
    return (uint8_t)(head >> 8);
}

static inline uint8_t os_gpu_info_capability_reason(uint64_t head) {
    return (uint8_t)(head >> 16);
}

static inline uint8_t os_gpu_info_capability_flags(uint64_t head) {
    return (uint8_t)head;
}

static inline uint64_t os_gpu_info_pack_connector(uint32_t connector_id,
                                                  uint8_t connector_type,
                                                  uint8_t flags) {
    return ((uint64_t)connector_id << 32) | ((uint64_t)connector_type << 24) |
           ((uint64_t)flags << 16);
}

static inline uint64_t os_gpu_info_pack_connector_modes(uint32_t mode_count,
                                                        uint16_t edid_bytes,
                                                        uint32_t current_mode) {
    return ((uint64_t)mode_count << 48) | ((uint64_t)edid_bytes << 32) |
           current_mode;
}

static inline uint32_t os_gpu_info_connector_id(uint64_t value) {
    return (uint32_t)(value >> 32);
}

static inline uint8_t os_gpu_info_connector_type(uint64_t value) {
    return (uint8_t)(value >> 24);
}

static inline uint8_t os_gpu_info_connector_flags(uint64_t value) {
    return (uint8_t)(value >> 16);
}

static inline uint16_t os_gpu_info_connector_mode_count(uint64_t value) {
    return (uint16_t)(value >> 48);
}

static inline uint16_t os_gpu_info_connector_edid_bytes(uint64_t value) {
    return (uint16_t)(value >> 32);
}

static inline uint32_t os_gpu_info_connector_current_mode(uint64_t value) {
    return (uint32_t)value;
}

/* DISPLAY_STATE reply: data[1]=width<<32|height,
 * data[2]=path<<56|fallback<<48|reason<<32|provider flags. */
static inline uint64_t os_gpu_info_pack_dimensions(uint32_t width,
                                                   uint32_t height) {
    return ((uint64_t)width << 32) | height;
}

static inline uint32_t os_gpu_info_width(uint64_t value) {
    return (uint32_t)(value >> 32);
}

static inline uint32_t os_gpu_info_height(uint64_t value) {
    return (uint32_t)value;
}

static inline uint64_t os_gpu_info_pack_display_state(uint8_t path,
                                                      uint8_t fallback_active,
                                                      uint8_t fallback_reason,
                                                      uint32_t provider_flags) {
    return ((uint64_t)path << 56) | ((uint64_t)fallback_active << 48) |
           ((uint64_t)fallback_reason << 32) | provider_flags;
}

static inline uint8_t os_gpu_info_display_path(uint64_t value) {
    return (uint8_t)(value >> 56);
}

static inline uint8_t os_gpu_info_display_fallback_active(uint64_t value) {
    return (uint8_t)(value >> 48);
}

static inline uint8_t os_gpu_info_display_fallback_reason(uint64_t value) {
    return (uint8_t)(value >> 32);
}

static inline uint32_t os_gpu_info_display_provider_flags(uint64_t value) {
    return (uint32_t)value;
}

/* LOCATION reply: data[1]=total_length<<32|bytes_written; data[2]=the chunk.
 * Chunks are 8 bytes and the string is bounded to 64 bytes including NUL. */
static inline uint64_t os_gpu_info_pack_location(uint32_t total_length,
                                                 uint32_t bytes_written) {
    return ((uint64_t)total_length << 32) | bytes_written;
}

static inline uint32_t os_gpu_info_location_total(uint64_t value) {
    return (uint32_t)(value >> 32);
}

static inline uint32_t os_gpu_info_location_written(uint64_t value) {
    return (uint32_t)value;
}

static inline int os_gpu_info_status_valid(uint64_t status) {
    return os_gpu_info_status_version(status) == OS_GPU_INFO_ABI_VERSION &&
           os_gpu_info_status_value(status) <= OS_GPU_INFO_STATUS_OK;
}

static inline int os_gpu_info_capability_id_valid(uint8_t capability_id) {
    return capability_id >= OS_GPU_CAP_DISPLAY &&
           capability_id <= OS_GPU_CAP_LAST;
}

static inline int os_gpu_info_capability_status_valid(uint8_t status) {
    return status <= OS_GPU_CAP_STATUS_UNVERIFIED;
}

/* SUPPORTED is only valid without a limitation reason. Every non-supported
 * state must name its limitation; this is the "driver exists means all
 * supported" guard exercised by the host model tests. */
static inline int os_gpu_info_capability_consistent(uint8_t status,
                                                    uint8_t reason) {
    if (status == OS_GPU_CAP_STATUS_SUPPORTED)
        return reason == OS_GPU_REASON_NONE;
    return reason != OS_GPU_REASON_NONE;
}

static inline int os_gpu_info_device_state_valid(uint8_t state) {
    return state <= OS_GPU_DEVICE_STATE_FAILED;
}

#endif
