#ifndef OS_GPU_STATUS_PAGE_H
#define OS_GPU_STATUS_PAGE_H

/*
 * Pure Settings "Graphics" page model.
 *
 * The Settings application must not derive "GPU accelerated" from the mere
 * presence of a driver or a compositor provider. This model turns a device
 * snapshot, the merged capability layer and the compatibility row into
 * display rows: device identity, driver identity/state, display path and one
 * row per capability with a status and limitation reason.
 *
 * It intentionally performs no I/O and owns no strings: labels and values
 * point at static name tables or at caller-owned compat rows. A Settings page
 * can render these rows directly; the model is host-tested without a
 * framebuffer. Wiring it into the Settings UI is a separate change because
 * the query needs a Desktop Session operation that asks the compositor's GPU
 * provider for OS_GPU_INFO_* records.
 */

#include "gpu_capability_model.h"
#include "gpu_compat_table.h"

enum {
    OS_GPU_STATUS_SEVERITY_INFO = 0,
    OS_GPU_STATUS_SEVERITY_NOTICE = 1,
    OS_GPU_STATUS_SEVERITY_WARNING = 2,
    OS_GPU_STATUS_SEVERITY_ERROR = 3,
};

typedef struct {
    const char *label;
    const char *value;
    const char *detail;
    uint8_t severity;
} os_gpu_status_row_t;

#define OS_GPU_STATUS_MAX_ROWS (8U + OS_GPU_INFO_MAX_CAPABILITIES)

typedef struct {
    uint16_t vendor_id;
    uint16_t device_id;
    uint8_t bus_kind;
    uint8_t device_state;
    uint8_t driver_id;
    uint32_t driver_version;
    uint8_t display_path;
    uint8_t fallback_active;
    uint8_t fallback_reason;
    uint32_t width;
    uint32_t height;
    const os_gpu_capability_layer_t *capabilities;
    const os_gpu_compat_entry_t *compat;
} os_gpu_status_snapshot_t;

static inline uint8_t os_gpu_capability_status_severity(uint8_t status) {
    switch (status) {
    case OS_GPU_CAP_STATUS_SUPPORTED: return OS_GPU_STATUS_SEVERITY_INFO;
    case OS_GPU_CAP_STATUS_EXPERIMENTAL: return OS_GPU_STATUS_SEVERITY_NOTICE;
    case OS_GPU_CAP_STATUS_UNVERIFIED: return OS_GPU_STATUS_SEVERITY_WARNING;
    default: return OS_GPU_STATUS_SEVERITY_ERROR;
    }
}

static inline int os_gpu_status_push(os_gpu_status_row_t *rows,
                                     uint32_t max_rows, uint32_t *count,
                                     const char *label, const char *value,
                                     const char *detail, uint8_t severity) {
    if (*count >= max_rows) return -1;
    rows[*count].label = label;
    rows[*count].value = value;
    rows[*count].detail = detail;
    rows[*count].severity = severity;
    (*count)++;
    return 0;
}

/* Returns the number of rows written, or 0 for invalid arguments. */
static inline uint32_t os_gpu_status_build(const os_gpu_status_snapshot_t *snapshot,
                                           os_gpu_status_row_t *rows,
                                           uint32_t max_rows) {
    if (!snapshot || !rows || !max_rows) return 0U;
    uint32_t count = 0U;
    const char *device_name = snapshot->compat
        ? snapshot->compat->name
        : "Unrecognized GPU";
    uint8_t state_severity = OS_GPU_STATUS_SEVERITY_WARNING;
    if (snapshot->device_state == OS_GPU_DEVICE_STATE_INITIALIZED)
        state_severity = OS_GPU_STATUS_SEVERITY_INFO;
    else if (snapshot->device_state == OS_GPU_DEVICE_STATE_FAILED)
        state_severity = OS_GPU_STATUS_SEVERITY_ERROR;

    (void)os_gpu_status_push(rows, max_rows, &count, "Graphics device",
                             device_name,
                             os_gpu_bus_kind_name(snapshot->bus_kind),
                             snapshot->compat
                                 ? OS_GPU_STATUS_SEVERITY_INFO
                                 : OS_GPU_STATUS_SEVERITY_WARNING);
    (void)os_gpu_status_push(rows, max_rows, &count, "Driver",
                             os_gpu_driver_name(snapshot->driver_id),
                             os_gpu_device_state_name(snapshot->device_state),
                             state_severity);
    (void)os_gpu_status_push(rows, max_rows, &count, "Device state",
                             os_gpu_device_state_name(snapshot->device_state),
                             os_gpu_device_state_name(snapshot->device_state),
                             state_severity);
    (void)os_gpu_status_push(
        rows, max_rows, &count, "Display path",
        os_gpu_display_path_name(snapshot->display_path),
        snapshot->fallback_active
            ? os_gpu_display_reason_name(snapshot->fallback_reason)
            : "accelerated presentation path",
        snapshot->fallback_active ? OS_GPU_STATUS_SEVERITY_WARNING
                                  : OS_GPU_STATUS_SEVERITY_INFO);

    if (snapshot->capabilities) {
        for (unsigned id = OS_GPU_CAP_DISPLAY; id <= OS_GPU_CAP_LAST; ++id) {
            const os_gpu_capability_t *capability =
                os_gpu_capability_find(snapshot->capabilities, (uint8_t)id);
            if (!capability) continue;
            if (os_gpu_status_push(
                    rows, max_rows, &count, os_gpu_capability_name((uint8_t)id),
                    os_gpu_capability_status_name(capability->status),
                    os_gpu_capability_reason_name(capability->reason),
                    os_gpu_capability_status_severity(capability->status)) != 0)
                break;
        }
    }
    return count;
}

static inline const char *os_gpu_status_severity_name(uint8_t severity) {
    switch (severity) {
    case OS_GPU_STATUS_SEVERITY_INFO: return "info";
    case OS_GPU_STATUS_SEVERITY_NOTICE: return "notice";
    case OS_GPU_STATUS_SEVERITY_WARNING: return "warning";
    case OS_GPU_STATUS_SEVERITY_ERROR: return "error";
    default: return "unknown";
    }
}

#endif
