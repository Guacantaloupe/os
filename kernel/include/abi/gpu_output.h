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

#endif
