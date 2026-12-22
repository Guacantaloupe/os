#ifndef OS_ABI_GPU_OUTPUT_H
#define OS_ABI_GPU_OUTPUT_H

#include <stdint.h>
#include "ipc.h"

/* Versioned, vendor-neutral compositor-to-display-driver endpoint contract.
 * Hardware capabilities remain private to the display driver. A PRESENT call
 * transfers only a read-only frame MemoryObject capability. */
#define OS_GPU_OUTPUT_ABI_VERSION 1U
#define OS_GPU_OUTPUT_QUERY_REQUEST_LABEL 0x4F534750554F0100ULL
#define OS_GPU_OUTPUT_QUERY_REPLY_LABEL   0x4F534750554F0101ULL
#define OS_GPU_OUTPUT_PRESENT_REQUEST_LABEL 0x4F534750554F0200ULL
#define OS_GPU_OUTPUT_PRESENT_REPLY_LABEL   0x4F534750554F0201ULL
#define OS_GPU_OUTPUT_CALL_TIMEOUT_TICKS 1200ULL
#define OS_GPU_OUTPUT_SEQUENCE_MASK 0x0000FFFFFFFFFFFFULL
/* A resize keeps the old frame alive until the replacement is ready. */
#define OS_GPU_OUTPUT_FRAME_MAX_BYTES (16ULL * 1024ULL * 1024ULL)
#define OS_GPU_OUTPUT_FRAME_BROKER_PAGES \
    (2ULL * (OS_GPU_OUTPUT_FRAME_MAX_BYTES / 4096ULL))

/* QUERY requests carry no capability: data[0] is
 * (ABI_VERSION << 32) | sizeof(ipc_msg_t), data[1..2] are zero. Replies put
 * (ABI_VERSION << 32) | status in data[0], packed width/height in data[1],
 * and packed format/max-frame-bytes in data[2].
 *
 * PRESENT requests carry a read-only IPC_CAP_PRESENT MemoryObject capability.
 * data[0] packs width/height, data[1] is byte stride, and data[2] packs format,
 * flags, and request sequence. Replies pack version/status in data[0], echo
 * the sequence in data[1], and set data[2] to zero. */

enum {
    /* Pixel value 0xXXRRGGBB; the high X byte is ignored. */
    OS_GPU_OUTPUT_PIXEL_FORMAT_XRGB8888 = 1U,
};

static inline uint64_t os_gpu_output_query_request_data(void) {
    return ((uint64_t)OS_GPU_OUTPUT_ABI_VERSION << 32) |
           (uint32_t)sizeof(ipc_msg_t);
}

static inline uint64_t os_gpu_output_pack_status(int32_t status) {
    return ((uint64_t)OS_GPU_OUTPUT_ABI_VERSION << 32) | (uint32_t)status;
}

static inline uint32_t os_gpu_output_status_version(uint64_t value) {
    return (uint32_t)(value >> 32);
}

static inline int32_t os_gpu_output_status_value(uint64_t value) {
    return (int32_t)(uint32_t)value;
}

static inline uint64_t os_gpu_output_pack_dimensions(uint32_t width,
                                                     uint32_t height) {
    return ((uint64_t)width << 32) | height;
}

static inline uint32_t os_gpu_output_width(uint64_t dimensions) {
    return (uint32_t)(dimensions >> 32);
}

static inline uint32_t os_gpu_output_height(uint64_t dimensions) {
    return (uint32_t)dimensions;
}

/* Query data[2] packs the pixel format in bits 63..56 and maximum frame bytes
 * in bits 55..0. */
static inline uint64_t os_gpu_output_pack_format_limit(uint8_t format,
                                                       uint64_t max_bytes) {
    return ((uint64_t)format << 56) |
           (max_bytes & 0x00FFFFFFFFFFFFFFULL);
}

static inline uint8_t os_gpu_output_format(uint64_t value) {
    return (uint8_t)(value >> 56);
}

static inline uint64_t os_gpu_output_max_frame_bytes(uint64_t value) {
    return value & 0x00FFFFFFFFFFFFFFULL;
}

/* Present data[2] packs format in bits 63..56, flags in bits 55..48 and a
 * nonzero request sequence in bits 47..0. The endpoint echoes the sequence in
 * the reply; callers may increment it and wrap at OS_GPU_OUTPUT_SEQUENCE_MASK.
 * Version 1 defines no flags; senders must set them to zero. */
static inline uint64_t os_gpu_output_pack_present_meta(uint8_t format,
                                                       uint8_t flags,
                                                       uint64_t sequence) {
    return ((uint64_t)format << 56) | ((uint64_t)flags << 48) |
           (sequence & OS_GPU_OUTPUT_SEQUENCE_MASK);
}

static inline uint8_t os_gpu_output_present_format(uint64_t value) {
    return (uint8_t)(value >> 56);
}

static inline uint8_t os_gpu_output_present_flags(uint64_t value) {
    return (uint8_t)(value >> 48);
}

static inline uint64_t os_gpu_output_present_sequence(uint64_t value) {
    return value & OS_GPU_OUTPUT_SEQUENCE_MASK;
}

/* ABI v2 uses a disjoint label family so existing v1 clients and providers
 * retain their exact wire format and behavior. All messages still use the
 * fixed 48-byte ipc_msg_t; only PRESENT carries a read-only frame capability. */
#define OS_GPU_OUTPUT_ABI_V2_VERSION 2U
#define OS_GPU_OUTPUT_V2_INFO_REQUEST_LABEL       0x4F534750554F1100ULL
#define OS_GPU_OUTPUT_V2_INFO_REPLY_LABEL         0x4F534750554F1101ULL
#define OS_GPU_OUTPUT_V2_OUTPUT_AT_REQUEST_LABEL  0x4F534750554F1200ULL
#define OS_GPU_OUTPUT_V2_OUTPUT_AT_REPLY_LABEL    0x4F534750554F1201ULL
#define OS_GPU_OUTPUT_V2_MODE_AT_REQUEST_LABEL    0x4F534750554F1300ULL
#define OS_GPU_OUTPUT_V2_MODE_AT_REPLY_LABEL      0x4F534750554F1301ULL
#define OS_GPU_OUTPUT_V2_SET_MODE_REQUEST_LABEL   0x4F534750554F1400ULL
#define OS_GPU_OUTPUT_V2_SET_MODE_REPLY_LABEL     0x4F534750554F1401ULL
#define OS_GPU_OUTPUT_V2_PRESENT_REQUEST_LABEL    0x4F534750554F1500ULL
#define OS_GPU_OUTPUT_V2_PRESENT_REPLY_LABEL      0x4F534750554F1501ULL

/* Enumeration is deliberately bounded. Index requests outside these limits
 * are invalid; providers must not report larger lists. */
#define OS_GPU_OUTPUT_V2_MAX_OUTPUTS 16U
#define OS_GPU_OUTPUT_V2_MAX_MODES   256U

enum {
    OS_GPU_OUTPUT_V2_STATUS_OK = 0,
    OS_GPU_OUTPUT_V2_STATUS_ERROR = -1,
    OS_GPU_OUTPUT_V2_STATUS_UNSUPPORTED = -2,
    OS_GPU_OUTPUT_V2_STATUS_STALE = -3,
    OS_GPU_OUTPUT_V2_STATUS_NOT_FOUND = -4,
    OS_GPU_OUTPUT_V2_STATUS_INVALID = -5,
};

enum {
    OS_GPU_OUTPUT_V2_PROVIDER_FLAG_HOTPLUG = 1U << 0,
    OS_GPU_OUTPUT_V2_PROVIDER_FLAG_MODESET = 1U << 1,
};

enum {
    OS_GPU_OUTPUT_V2_OUTPUT_FLAG_CONNECTED = 1U << 0,
    OS_GPU_OUTPUT_V2_OUTPUT_FLAG_PRIMARY = 1U << 1,
};

enum {
    OS_GPU_OUTPUT_V2_MODE_FLAG_CURRENT = 1U << 0,
    OS_GPU_OUTPUT_V2_MODE_FLAG_PREFERRED = 1U << 1,
    OS_GPU_OUTPUT_V2_MODE_FLAG_INTERLACED = 1U << 2,
};

/* V2 message data fields (all reserved fields and unused data words are zero):
 *
 * INFO request: data[0]=(2<<32)|sizeof(ipc_msg_t). Reply: data[0]=v2 status,
 * data[1]=64-bit topology generation, data[2]=provider flags in bits 63..32
 * and output count in bits 31..0.
 *
 * OUTPUT_AT request: data[0]=expected topology generation, data[1]=ordinal.
 * Reply: data[1]=output_id in bits 63..32 and output_generation in bits 31..0;
 * data[2]=mode count in bits 63..32 and output flags in bits 31..0.
 *
 * MODE_AT and SET_MODE requests: data[0]=output_id in bits 63..32 and its
 * output_generation in bits 31..0; data[1]=mode index. MODE_AT reply: data[1]
 * is packed width/height; data[2]=refresh rate in millihertz in bits 63..32
 * and mode flags in bits 31..0. A zero refresh rate means unknown or not
 * selectable by that provider. SET_MODE reply: data[1]=new output_generation
 * (upper 32 bits zero), data[2]=selected mode index (upper 32 bits zero).
 *
 * PRESENT request: data[0]=output_id/output_generation as above, data[1]=byte
 * stride, and data[2] uses the v1 format/flags/sequence encoding. Dimensions
 * are taken from the active mode. It carries one read-only IPC_CAP_PRESENT
 * MemoryObject; reply data[1] echoes the sequence and data[2] is zero.
 *
 * topology_generation changes when the provider's output topology or a mode
 * list changes. output_generation changes when that output is disconnected,
 * its mode list changes, or its active mode changes. Generations are nonzero;
 * callers re-enumerate on STALE. A provider endpoint identifies the provider,
 * so output_id only needs to be unique within that endpoint. */
static inline uint64_t os_gpu_output_v2_info_request_data(void) {
    return ((uint64_t)OS_GPU_OUTPUT_ABI_V2_VERSION << 32) |
           (uint32_t)sizeof(ipc_msg_t);
}

static inline uint64_t os_gpu_output_v2_pack_status(int32_t status) {
    return ((uint64_t)OS_GPU_OUTPUT_ABI_V2_VERSION << 32) |
           (uint32_t)status;
}

static inline uint32_t os_gpu_output_v2_status_version(uint64_t value) {
    return (uint32_t)(value >> 32);
}

static inline int32_t os_gpu_output_v2_status_value(uint64_t value) {
    return (int32_t)(uint32_t)value;
}

static inline uint64_t os_gpu_output_v2_pack_info_metadata(
    uint32_t output_count, uint32_t provider_flags) {
    return ((uint64_t)provider_flags << 32) | output_count;
}

static inline uint32_t os_gpu_output_v2_info_output_count(uint64_t value) {
    return (uint32_t)value;
}

static inline uint32_t os_gpu_output_v2_info_provider_flags(uint64_t value) {
    return (uint32_t)(value >> 32);
}

static inline uint64_t os_gpu_output_v2_pack_output_ref(uint32_t output_id,
                                                        uint32_t generation) {
    return ((uint64_t)output_id << 32) | generation;
}

static inline uint32_t os_gpu_output_v2_output_id(uint64_t value) {
    return (uint32_t)(value >> 32);
}

static inline uint32_t os_gpu_output_v2_output_generation(uint64_t value) {
    return (uint32_t)value;
}

static inline uint64_t os_gpu_output_v2_pack_output_info(uint32_t mode_count,
                                                        uint32_t output_flags) {
    return ((uint64_t)mode_count << 32) | output_flags;
}

static inline uint32_t os_gpu_output_v2_output_mode_count(uint64_t value) {
    return (uint32_t)(value >> 32);
}

static inline uint32_t os_gpu_output_v2_output_flags(uint64_t value) {
    return (uint32_t)value;
}

static inline uint64_t os_gpu_output_v2_pack_mode_info(
    uint32_t refresh_millihz, uint32_t mode_flags) {
    return ((uint64_t)refresh_millihz << 32) | mode_flags;
}

static inline uint32_t os_gpu_output_v2_mode_refresh_millihz(uint64_t value) {
    return (uint32_t)(value >> 32);
}

static inline uint32_t os_gpu_output_v2_mode_flags(uint64_t value) {
    return (uint32_t)value;
}

static inline uint32_t os_gpu_output_v2_set_mode_generation(uint64_t value) {
    return (uint32_t)value;
}

static inline uint32_t os_gpu_output_v2_set_mode_index(uint64_t value) {
    return (uint32_t)value;
}

#endif
