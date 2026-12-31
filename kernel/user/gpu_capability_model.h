#ifndef OS_GPU_CAPABILITY_MODEL_H
#define OS_GPU_CAPABILITY_MODEL_H

/*
 * Pure capability/status model shared by the GPU driver, the compositor and
 * Settings. This header has no kernel or libc dependency and is exercised by
 * host tests.
 *
 * Layers
 * ------
 * A capability layer is what one authority can prove about one capability
 * (driver, platform/compositor, userspace). A capability ID absent from a
 * layer is "no opinion"; it must not be read as UNSUPPORTED. Merging:
 *
 *   effective = weakest status reported by any layer.
 *
 * Severity order: UNSUPPORTED < UNVERIFIED < EXPERIMENTAL < SUPPORTED. The
 * merge result always covers every known capability ID. If no layer has an
 * opinion the result is UNVERIFIED/NOT_VALIDATED, never SUPPORTED. This is
 * the concrete "the driver exists" is not "everything is supported" rule.
 *
 * A SUPPORTED record must have reason NONE. Every other status must have a
 * non-NONE limitation reason. Providers use os_gpu_capability_layer_set() so
 * inconsistent claims never enter a layer.
 */

#include "../include/abi/gpu_info.h"

#define OS_GPU_MODEL_MAX_CAPABILITIES OS_GPU_INFO_MAX_CAPABILITIES

typedef struct {
    uint8_t id;
    uint8_t status;
    uint8_t reason;
    uint8_t flags;
    uint32_t detail;
} os_gpu_capability_t;

typedef struct {
    uint32_t count;
    os_gpu_capability_t entries[OS_GPU_MODEL_MAX_CAPABILITIES];
} os_gpu_capability_layer_t;

static inline void os_gpu_capability_layer_reset(
    os_gpu_capability_layer_t *layer) {
    if (!layer) return;
    layer->count = 0U;
    for (uint32_t i = 0; i < OS_GPU_MODEL_MAX_CAPABILITIES; ++i) {
        layer->entries[i].id = 0U;
        layer->entries[i].status = 0U;
        layer->entries[i].reason = 0U;
        layer->entries[i].flags = 0U;
        layer->entries[i].detail = 0U;
    }
}

static inline const os_gpu_capability_t *os_gpu_capability_layer_find(
    const os_gpu_capability_layer_t *layer, uint8_t capability_id) {
    if (!layer) return 0;
    for (uint32_t i = 0; i < layer->count && i < OS_GPU_MODEL_MAX_CAPABILITIES;
         ++i) {
        if (layer->entries[i].id == capability_id) return &layer->entries[i];
    }
    return 0;
}

/* Returns 0 on success, -1 on an invalid id/status/reason or a full layer.
 * A later set for the same id replaces the earlier record. */
static inline int os_gpu_capability_layer_set(
    os_gpu_capability_layer_t *layer, uint8_t capability_id, uint8_t status,
    uint8_t reason, uint8_t flags, uint32_t detail) {
    if (!layer || !os_gpu_info_capability_id_valid(capability_id) ||
        !os_gpu_info_capability_status_valid(status) ||
        !os_gpu_info_capability_consistent(status, reason))
        return -1;
    for (uint32_t i = 0; i < layer->count; ++i) {
        if (layer->entries[i].id == capability_id) {
            layer->entries[i].status = status;
            layer->entries[i].reason = reason;
            layer->entries[i].flags = flags;
            layer->entries[i].detail = detail;
            return 0;
        }
    }
    if (layer->count >= OS_GPU_MODEL_MAX_CAPABILITIES) return -1;
    os_gpu_capability_t *entry = &layer->entries[layer->count++];
    entry->id = capability_id;
    entry->status = status;
    entry->reason = reason;
    entry->flags = flags;
    entry->detail = detail;
    return 0;
}

static inline int os_gpu_capability_severity(uint8_t status) {
    switch (status) {
    case OS_GPU_CAP_STATUS_UNSUPPORTED: return 0;
    case OS_GPU_CAP_STATUS_UNVERIFIED: return 1;
    case OS_GPU_CAP_STATUS_EXPERIMENTAL: return 2;
    case OS_GPU_CAP_STATUS_SUPPORTED: return 3;
    default: return 0;
    }
}

static inline int os_gpu_capability_layer_append(os_gpu_capability_layer_t *out,
                                                 const os_gpu_capability_t *entry) {
    if (!out || !entry || out->count >= OS_GPU_MODEL_MAX_CAPABILITIES)
        return -1;
    out->entries[out->count++] = *entry;
    return 0;
}

/* Merge one or more layers into out. out is fully populated for every known
 * capability ID; entries absent from all layers become UNVERIFIED with
 * reason NOT_VALIDATED. Returns 0, or -1 if an input layer is NULL. */
static inline int os_gpu_capability_merge(
    const os_gpu_capability_layer_t *const *layers, uint32_t layer_count,
    os_gpu_capability_layer_t *out) {
    if (!out || (layer_count && !layers)) return -1;
    os_gpu_capability_layer_reset(out);
    for (unsigned id = OS_GPU_CAP_DISPLAY; id <= OS_GPU_CAP_LAST; ++id) {
        const os_gpu_capability_t *best = 0;
        int best_severity = 100;
        uint8_t merged_flags = 0U;
        uint32_t detail = 0U;
        int opinions = 0;
        for (uint32_t layer_index = 0; layer_index < layer_count;
             ++layer_index) {
            const os_gpu_capability_layer_t *layer = layers[layer_index];
            if (!layer) return -1;
            const os_gpu_capability_t *entry =
                os_gpu_capability_layer_find(layer, (uint8_t)id);
            if (!entry) continue;
            opinions++;
            merged_flags |= entry->flags;
            int severity = os_gpu_capability_severity(entry->status);
            if (severity < best_severity) {
                best_severity = severity;
                best = entry;
                detail = entry->detail;
            }
        }
        os_gpu_capability_t merged;
        merged.id = (uint8_t)id;
        merged.flags = merged_flags;
        merged.detail = detail;
        if (!opinions) {
            merged.status = OS_GPU_CAP_STATUS_UNVERIFIED;
            merged.reason = OS_GPU_REASON_NOT_VALIDATED;
            merged.detail = 0U;
        } else {
            merged.status = best->status;
            merged.reason = best->reason;
        }
        if (os_gpu_capability_layer_append(out, &merged) != 0) return -1;
    }
    return 0;
}

static inline const os_gpu_capability_t *os_gpu_capability_find(
    const os_gpu_capability_layer_t *layer, uint8_t capability_id) {
    return os_gpu_capability_layer_find(layer, capability_id);
}

static inline uint8_t os_gpu_capability_status_or_unverified(
    const os_gpu_capability_layer_t *layer, uint8_t capability_id) {
    const os_gpu_capability_t *entry =
        os_gpu_capability_layer_find(layer, capability_id);
    return entry ? entry->status : OS_GPU_CAP_STATUS_UNVERIFIED;
}

static inline uint8_t os_gpu_capability_reason_or_unverified(
    const os_gpu_capability_layer_t *layer, uint8_t capability_id) {
    const os_gpu_capability_t *entry =
        os_gpu_capability_layer_find(layer, capability_id);
    return entry ? entry->reason : OS_GPU_REASON_NOT_VALIDATED;
}

static inline const char *os_gpu_capability_status_name(uint8_t status) {
    switch (status) {
    case OS_GPU_CAP_STATUS_UNSUPPORTED: return "unsupported";
    case OS_GPU_CAP_STATUS_SUPPORTED: return "supported";
    case OS_GPU_CAP_STATUS_EXPERIMENTAL: return "experimental";
    case OS_GPU_CAP_STATUS_UNVERIFIED: return "unverified";
    default: return "invalid";
    }
}

static inline const char *os_gpu_capability_reason_name(uint8_t reason) {
    switch (reason) {
    case OS_GPU_REASON_NONE: return "none";
    case OS_GPU_REASON_NOT_IMPLEMENTED: return "not implemented";
    case OS_GPU_REASON_DRIVER_MISSING: return "driver missing";
    case OS_GPU_REASON_PROBE_ONLY: return "probe only";
    case OS_GPU_REASON_FIRMWARE_MISSING: return "firmware missing";
    case OS_GPU_REASON_USERSPACE_MISSING: return "userspace missing";
    case OS_GPU_REASON_PARTIAL_IMPLEMENTATION: return "partial implementation";
    case OS_GPU_REASON_NOT_VALIDATED: return "not validated";
    case OS_GPU_REASON_QEMU_ONLY: return "QEMU only, not validated on hardware";
    case OS_GPU_REASON_NEEDS_PHYSICAL_HARDWARE: return "needs physical hardware";
    case OS_GPU_REASON_DISABLED_BY_POLICY: return "disabled by policy";
    case OS_GPU_REASON_IOMMU_REQUIRED: return "IOMMU required";
    case OS_GPU_REASON_DEVICE_UNSUPPORTED: return "device cannot do this";
    case OS_GPU_REASON_RESOURCE_LIMIT: return "resource limit";
    case OS_GPU_REASON_EDID_UNAVAILABLE: return "EDID unavailable";
    case OS_GPU_REASON_NOT_EXPOSED: return "not exposed by this interface";
    case OS_GPU_REASON_DRIVER_FAILED: return "driver failed";
    case OS_GPU_REASON_BLOCKED: return "blocked";
    case OS_GPU_REASON_SIMULATION_ONLY: return "simulation only";
    default: return "unknown reason";
    }
}

static inline const char *os_gpu_capability_name(uint8_t capability_id) {
    switch (capability_id) {
    case OS_GPU_CAP_DISPLAY: return "Display output";
    case OS_GPU_CAP_RENDER_2D_ACCEL: return "2D acceleration";
    case OS_GPU_CAP_RENDER_3D: return "3D rendering";
    case OS_GPU_CAP_OPENGL: return "OpenGL";
    case OS_GPU_CAP_OPENGLES: return "OpenGL ES";
    case OS_GPU_CAP_VULKAN: return "Vulkan";
    case OS_GPU_CAP_EGL: return "EGL";
    case OS_GPU_CAP_DMABUF: return "DMA-BUF sharing";
    case OS_GPU_CAP_VSYNC: return "VSync";
    case OS_GPU_CAP_PAGE_FLIP: return "Page flip";
    case OS_GPU_CAP_MULTI_OUTPUT: return "Multiple outputs";
    case OS_GPU_CAP_HOTPLUG: return "Display hotplug";
    case OS_GPU_CAP_EDID: return "EDID";
    case OS_GPU_CAP_ROTATION: return "Rotation";
    case OS_GPU_CAP_SCALING: return "Hardware scaling";
    case OS_GPU_CAP_BRIGHTNESS: return "Brightness";
    case OS_GPU_CAP_COLOR_MANAGEMENT: return "Color management";
    case OS_GPU_CAP_HARDWARE_CURSOR: return "Hardware cursor";
    case OS_GPU_CAP_RESET: return "GPU reset";
    case OS_GPU_CAP_POWER_MANAGEMENT: return "GPU power management";
    case OS_GPU_CAP_HYBRID_GRAPHICS: return "Hybrid graphics";
    case OS_GPU_CAP_PROCESS_ISOLATION: return "Process isolation";
    case OS_GPU_CAP_SHARED_MEMORY: return "Shared GPU memory";
    case OS_GPU_CAP_DMA_IOMMU: return "DMA/IOMMU";
    case OS_GPU_CAP_VIDEO_DECODE: return "Video decode";
    case OS_GPU_CAP_VIDEO_ENCODE: return "Video encode";
    case OS_GPU_CAP_FENCE_TIMEOUT: return "Fence timeout";
    case OS_GPU_CAP_KMS_MODESET: return "KMS modesetting";
    case OS_GPU_CAP_SOFTWARE_FALLBACK: return "Software fallback";
    default: return "Unknown capability";
    }
}

static inline const char *os_gpu_device_state_name(uint8_t state) {
    switch (state) {
    case OS_GPU_DEVICE_STATE_UNKNOWN: return "unknown";
    case OS_GPU_DEVICE_STATE_DISCOVERED: return "recognized";
    case OS_GPU_DEVICE_STATE_BOUND: return "bound";
    case OS_GPU_DEVICE_STATE_INITIALIZED: return "initialized";
    case OS_GPU_DEVICE_STATE_DEGRADED: return "degraded";
    case OS_GPU_DEVICE_STATE_FAILED: return "failed";
    default: return "invalid";
    }
}

static inline const char *os_gpu_bus_kind_name(uint8_t bus_kind) {
    switch (bus_kind) {
    case OS_GPU_BUS_PCI: return "PCI";
    case OS_GPU_BUS_PLATFORM_DT: return "device-tree";
    case OS_GPU_BUS_ACPI: return "ACPI";
    case OS_GPU_BUS_UEFI_GOP: return "UEFI GOP";
    default: return "unknown";
    }
}

static inline const char *os_gpu_driver_name(uint8_t driver_id) {
    switch (driver_id) {
    case OS_GPU_DRIVER_NONE: return "none";
    case OS_GPU_DRIVER_VIRTIO_GPU: return "virtio-gpu";
    case OS_GPU_DRIVER_UEFI_GOP: return "UEFI GOP";
    case OS_GPU_DRIVER_SIMPLE_FRAMEBUFFER: return "simple framebuffer";
    case OS_GPU_DRIVER_I915: return "i915";
    case OS_GPU_DRIVER_XE: return "xe";
    case OS_GPU_DRIVER_AMDGPU: return "amdgpu";
    case OS_GPU_DRIVER_NOUVEAU: return "nouveau";
    case OS_GPU_DRIVER_NOVA: return "nova";
    case OS_GPU_DRIVER_PANFROST: return "panfrost";
    case OS_GPU_DRIVER_PANTHOR: return "panthor";
    case OS_GPU_DRIVER_FREEDRENO: return "freedreno";
    case OS_GPU_DRIVER_MSM: return "msm";
    case OS_GPU_DRIVER_VC4: return "vc4";
    case OS_GPU_DRIVER_V3D: return "v3d";
    case OS_GPU_DRIVER_TEGRA: return "tegra";
    case OS_GPU_DRIVER_AMD_LEASE_STUB: return "amdgpu lease stub";
    case OS_GPU_DRIVER_INTEL_STAGING_STUB: return "intel staging stub";
    case OS_GPU_DRIVER_NVIDIA_STAGING_STUB: return "nvidia staging stub";
    default: return "unknown driver";
    }
}

/* Device discovery state machine. Recognized -> bound -> initialized is the
 * only normal startup path; a bind or init failure leaves FAILED, and a
 * device reset returns to DISCOVERED for re-enumeration. DEGRADED may return
 * to INITIALIZED after recovery. */
static inline int os_gpu_device_state_transition_valid(uint8_t from,
                                                       uint8_t to) {
    if (!os_gpu_info_device_state_valid(from) ||
        !os_gpu_info_device_state_valid(to))
        return 0;
    switch (from) {
    case OS_GPU_DEVICE_STATE_UNKNOWN:
        return to == OS_GPU_DEVICE_STATE_DISCOVERED;
    case OS_GPU_DEVICE_STATE_DISCOVERED:
        return to == OS_GPU_DEVICE_STATE_BOUND ||
               to == OS_GPU_DEVICE_STATE_FAILED;
    case OS_GPU_DEVICE_STATE_BOUND:
        return to == OS_GPU_DEVICE_STATE_INITIALIZED ||
               to == OS_GPU_DEVICE_STATE_DEGRADED ||
               to == OS_GPU_DEVICE_STATE_FAILED;
    case OS_GPU_DEVICE_STATE_INITIALIZED:
        return to == OS_GPU_DEVICE_STATE_DEGRADED ||
               to == OS_GPU_DEVICE_STATE_FAILED ||
               to == OS_GPU_DEVICE_STATE_DISCOVERED;
    case OS_GPU_DEVICE_STATE_DEGRADED:
        return to == OS_GPU_DEVICE_STATE_INITIALIZED ||
               to == OS_GPU_DEVICE_STATE_FAILED ||
               to == OS_GPU_DEVICE_STATE_DISCOVERED;
    case OS_GPU_DEVICE_STATE_FAILED:
        return to == OS_GPU_DEVICE_STATE_DISCOVERED;
    default:
        return 0;
    }
}

typedef struct {
    uint8_t path;
    uint8_t fallback_active;
    uint8_t reason;
    uint8_t usable;
} os_gpu_display_decision_t;

/* Final display path decision. The GPU provider is selected only when the
 * driver reports INITIALIZED and is ready to present. Any other state falls
 * back to the firmware framebuffer (if it survived) or to a software
 * framebuffer. RECOVERY_ONLY means neither a GPU nor any framebuffer path is
 * available; callers must keep a recovery/console surface reachable. */
static inline os_gpu_display_decision_t os_gpu_display_choose(
    uint8_t device_state, int provider_ready, int firmware_fb_available,
    int software_available) {
    os_gpu_display_decision_t decision;
    decision.path = OS_GPU_DISPLAY_PATH_RECOVERY_ONLY;
    decision.fallback_active = 1U;
    decision.reason = OS_GPU_DISPLAY_REASON_NONE;
    decision.usable = 0U;
    if (provider_ready && device_state == OS_GPU_DEVICE_STATE_INITIALIZED) {
        decision.path = OS_GPU_DISPLAY_PATH_GPU_PROVIDER;
        decision.fallback_active = 0U;
        decision.reason = OS_GPU_DISPLAY_REASON_NONE;
        decision.usable = 1U;
        return decision;
    }
    switch (device_state) {
    case OS_GPU_DEVICE_STATE_UNKNOWN:
        decision.reason = OS_GPU_DISPLAY_REASON_GPU_NOT_PRESENT;
        break;
    case OS_GPU_DEVICE_STATE_DISCOVERED:
        decision.reason = OS_GPU_DISPLAY_REASON_GPU_NOT_BOUND;
        break;
    case OS_GPU_DEVICE_STATE_BOUND:
        decision.reason = OS_GPU_DISPLAY_REASON_GPU_NOT_INITIALIZED;
        break;
    case OS_GPU_DEVICE_STATE_INITIALIZED:
        decision.reason = OS_GPU_DISPLAY_REASON_PROVIDER_LOST;
        break;
    case OS_GPU_DEVICE_STATE_DEGRADED:
        decision.reason = OS_GPU_DISPLAY_REASON_GPU_DEGRADED;
        break;
    case OS_GPU_DEVICE_STATE_FAILED:
        decision.reason = OS_GPU_DISPLAY_REASON_GPU_INIT_FAILED;
        break;
    default:
        decision.reason = OS_GPU_DISPLAY_REASON_GPU_NOT_PRESENT;
        break;
    }
    if (firmware_fb_available) {
        decision.path = OS_GPU_DISPLAY_PATH_FIRMWARE_FRAMEBUFFER;
        decision.usable = 1U;
    } else if (software_available) {
        decision.path = OS_GPU_DISPLAY_PATH_SOFTWARE_FRAMEBUFFER;
        decision.usable = 1U;
    }
    return decision;
}

static inline const char *os_gpu_display_path_name(uint8_t path) {
    switch (path) {
    case OS_GPU_DISPLAY_PATH_GPU_PROVIDER: return "GPU provider";
    case OS_GPU_DISPLAY_PATH_FIRMWARE_FRAMEBUFFER:
        return "firmware framebuffer";
    case OS_GPU_DISPLAY_PATH_SOFTWARE_FRAMEBUFFER:
        return "software framebuffer";
    case OS_GPU_DISPLAY_PATH_RECOVERY_ONLY: return "recovery only";
    default: return "none";
    }
}

static inline const char *os_gpu_display_reason_name(uint8_t reason) {
    switch (reason) {
    case OS_GPU_DISPLAY_REASON_GPU_NOT_PRESENT: return "no GPU device";
    case OS_GPU_DISPLAY_REASON_GPU_NOT_BOUND: return "GPU recognized, not bound";
    case OS_GPU_DISPLAY_REASON_GPU_NOT_INITIALIZED:
        return "GPU bound, not initialized";
    case OS_GPU_DISPLAY_REASON_GPU_INIT_FAILED: return "GPU initialization failed";
    case OS_GPU_DISPLAY_REASON_GPU_DEGRADED: return "GPU degraded";
    case OS_GPU_DISPLAY_REASON_PROVIDER_LOST: return "display provider lost";
    case OS_GPU_DISPLAY_REASON_USER_REQUEST: return "user request";
    case OS_GPU_DISPLAY_REASON_NO_MEMORY: return "out of memory";
    case OS_GPU_DISPLAY_REASON_FIRMWARE_FRAMEBUFFER_UNAVAILABLE:
        return "firmware framebuffer unavailable";
    default: return "none";
    }
}

#endif
