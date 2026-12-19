#ifndef OS_ABI_INTEL_I915_GT_H
#define OS_ABI_INTEL_I915_GT_H

#include <stdint.h>
#include "ipc.h"

/* Private Intel-only endpoint ABI for the opt-in A7A8 GT management service.
 * Clients need an endpoint_manifest grant for manifest 23, private slot 1. */
#define OS_INTEL_I915_GT_ABI_VERSION 1U
#define OS_INTEL_I915_GT_STATUS_REQUEST_LABEL 0x4F53493139313501ULL
#define OS_INTEL_I915_GT_STATUS_REPLY_LABEL   0x4F53493139313502ULL

enum {
    OS_INTEL_I915_GT_STATUS_OK = 0,
    OS_INTEL_I915_GT_STATUS_DEVICE_MISMATCH = 1,
    OS_INTEL_I915_GT_STATUS_PCI_READ_FAILED = 2,
    OS_INTEL_I915_GT_STATUS_BAR_UNAVAILABLE = 3,
    OS_INTEL_I915_GT_STATUS_MMIO_MAP_FAILED = 4,
    OS_INTEL_I915_GT_STATUS_ACK_CLEAR_TIMEOUT = 5,
    OS_INTEL_I915_GT_STATUS_ACK_SET_TIMEOUT = 6,
    OS_INTEL_I915_GT_STATUS_REGISTER_READ_FAILED = 7,
    OS_INTEL_I915_GT_STATUS_FORCEWAKE_RELEASE_FAILED = 8,
    OS_INTEL_I915_GT_STATUS_MMIO_UNMAP_FAILED = 9,
    OS_INTEL_I915_GT_STATUS_PCI_RESTORE_FAILED = 10,
    OS_INTEL_I915_GT_STATUS_INVALID_REQUEST = 11,
};

enum {
    OS_INTEL_I915_GT_FLAG_ACTION_STARTED = 1U << 0,
    OS_INTEL_I915_GT_FLAG_FORCEWAKE_REQUESTED = 1U << 1,
    OS_INTEL_I915_GT_FLAG_FORCEWAKE_ACK_SET = 1U << 2,
    OS_INTEL_I915_GT_FLAG_FORCEWAKE_RELEASED = 1U << 3,
    OS_INTEL_I915_GT_FLAG_INSTDONE_VALID = 1U << 4,
    OS_INTEL_I915_GT_FLAG_FALLBACK_USED = 1U << 5,
    OS_INTEL_I915_GT_FLAG_MMIO_ACK_UNMAPPED = 1U << 6,
    OS_INTEL_I915_GT_FLAG_MMIO_STATUS_UNMAPPED = 1U << 7,
    /* Retained for wire compatibility; request MMIO is no longer mapped. */
    OS_INTEL_I915_GT_FLAG_MMIO_REQUEST_UNMAPPED = 1U << 8,
    OS_INTEL_I915_GT_FLAG_PCI_MSE_SET_AT_ENTRY = 1U << 9,
    OS_INTEL_I915_GT_FLAG_PCI_MSE_RESTORED = 1U << 10,
    OS_INTEL_I915_GT_FLAG_FALLBACK_ACK_CLEARED = 1U << 11,
};

/* STATUS request: data[0]=(ABI_VERSION<<32)|sizeof(ipc_msg_t), data[1..2]=0,
 * no capability. Reply: data[0]=(ABI_VERSION<<32)|status. data[1] packs the
 * PCI Command word observed at service entry in bits 63..48, the post-restore
 * Command word in bits 47..32, and RING_INSTDONE at bits 31..0
 * (0xffffffff if unavailable).
 * data[2] packs the startup action status in bits 23..16, final cleanup status
 * in bits 31..24, and the flags above in bits 15..0. A cleanup failure takes
 * precedence in data[0] while the startup action result remains available in
 * data[2].
 */
static inline uint64_t os_intel_i915_gt_status_request_data(void) {
    return ((uint64_t)OS_INTEL_I915_GT_ABI_VERSION << 32) |
           (uint32_t)sizeof(ipc_msg_t);
}

static inline uint64_t os_intel_i915_gt_pack_status(int32_t status) {
    return ((uint64_t)OS_INTEL_I915_GT_ABI_VERSION << 32) |
           (uint32_t)status;
}

#endif
