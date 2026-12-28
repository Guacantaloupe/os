#ifndef OS_ABI_GPU_3D_H
#define OS_ABI_GPU_3D_H

#include <stdint.h>
#include "ipc.h"

/*
 * Versioned, vendor-neutral GPU 3D query ABI.
 *
 * This is the first slice of the user-facing 3D contract: capability and
 * capset discovery.  Context, resource and execbuffer operations are separate
 * future operations and must not reuse these labels.  Messages are fixed
 * 48-byte ipc_msg_t values; only CAPSET_BLOB carries a MemoryObject
 * capability.  Drivers must validate every field and reject unknown versions
 * with INVALID rather than interpreting them as v1.
 *
 * Existing display ABIs (gpu_output.h v1/v2) stay byte-for-byte unchanged.
 */
#define OS_GPU_3D_ABI_VERSION 1U
#define OS_GPU_3D_INFO_REQUEST_LABEL        0x4F534750554F2100ULL
#define OS_GPU_3D_INFO_REPLY_LABEL          0x4F534750554F2101ULL
#define OS_GPU_3D_CAPSET_INFO_REQUEST_LABEL 0x4F534750554F2200ULL
#define OS_GPU_3D_CAPSET_INFO_REPLY_LABEL   0x4F534750554F2201ULL
#define OS_GPU_3D_CAPSET_BLOB_REQUEST_LABEL 0x4F534750554F2300ULL
#define OS_GPU_3D_CAPSET_BLOB_REPLY_LABEL   0x4F534750554F2301ULL
#define OS_GPU_3D_CALL_TIMEOUT_TICKS 6000ULL

#define OS_GPU_3D_MAX_CAPSETS 8U
#define OS_GPU_3D_MAX_CAPSET_BYTES 2048U
#define OS_GPU_3D_MAX_COMMAND_BYTES 4096U
#define OS_GPU_3D_MAX_RESOURCES 64U

enum {
    OS_GPU_3D_STATUS_OK = 0,
    OS_GPU_3D_STATUS_ERROR = -1,
    OS_GPU_3D_STATUS_UNSUPPORTED = -2,
    OS_GPU_3D_STATUS_STALE = -3,
    OS_GPU_3D_STATUS_NOT_FOUND = -4,
    OS_GPU_3D_STATUS_INVALID = -5,
};

enum {
    /* A v1 VIRGL (capset id 1) blob is available. */
    OS_GPU_3D_FEATURE_VIRGL = 1U << 0,
    /* A VIRGL2 (capset id 2) blob is available. */
    OS_GPU_3D_FEATURE_VIRGL2 = 1U << 1,
    /* CAPSET_BLOB can copy a bounded slice into a writable MemoryObject. */
    OS_GPU_3D_FEATURE_CAPSET_BLOB = 1U << 2,
    /* A request completes before its reply; no fence object is implied. */
    OS_GPU_3D_FEATURE_SYNCHRONOUS = 1U << 3,
};

/*
 * Message data fields:
 *
 * INFO request: data[0]=(version << 32) | sizeof(ipc_msg_t); data[1..2]=0.
 * INFO reply: data[0]=versioned status;
 * data[1]=capset_count in bits 63..32 and feature flags in bits 31..0;
 * data[2]=max_command_bytes in bits 63..32 and max_resources in bits 31..0.
 *
 * CAPSET_INFO request: data[0]=capset ordinal (0 .. count-1); data[1..2]=0.
 * Reply: data[0]=versioned status; data[1]=capset_id in bits 63..32 and
 * max_version in bits 31..0; data[2]=max_size in bits 31..0.
 *
 * CAPSET_BLOB request: data[0]=capset_id in bits 63..32 and version in bits
 * 31..0; data[1]=byte offset; data[2]=byte length.  It carries exactly one
 * writable MemoryObject capability (IPC_CAP_PRESENT, CAP_WRITE) that receives
 * the requested slice starting at byte 0 of the object.  Reply:
 * data[0]=versioned status; data[1]=bytes copied; data[2]=0.  Out-of-range
 * offsets and lengths are INVALID; a
 * capset id/version not advertised by CAPSET_INFO is NOT_FOUND.
 *
 * CAPSET_INFO and CAPSET_BLOB expose only driver-validated metadata and blob
 * bytes.  Host device ids and raw ioctls never cross this contract.
 */
static inline uint64_t os_gpu_3d_info_request_data(void) {
    return ((uint64_t)OS_GPU_3D_ABI_VERSION << 32) |
           (uint32_t)sizeof(ipc_msg_t);
}

static inline uint64_t os_gpu_3d_pack_status(int32_t status) {
    return ((uint64_t)OS_GPU_3D_ABI_VERSION << 32) | (uint32_t)status;
}

static inline uint32_t os_gpu_3d_status_version(uint64_t value) {
    return (uint32_t)(value >> 32);
}

static inline int32_t os_gpu_3d_status_value(uint64_t value) {
    return (int32_t)(uint32_t)value;
}

static inline uint64_t os_gpu_3d_pack_info(uint32_t feature_flags,
                                          uint32_t capset_count) {
    return ((uint64_t)capset_count << 32) | feature_flags;
}

static inline uint32_t os_gpu_3d_info_feature_flags(uint64_t value) {
    return (uint32_t)value;
}

static inline uint32_t os_gpu_3d_info_capset_count(uint64_t value) {
    return (uint32_t)(value >> 32);
}

static inline uint64_t os_gpu_3d_pack_limits(uint32_t max_command_bytes,
                                             uint32_t max_resources) {
    return ((uint64_t)max_command_bytes << 32) | max_resources;
}

static inline uint32_t os_gpu_3d_limits_max_command_bytes(uint64_t value) {
    return (uint32_t)(value >> 32);
}

static inline uint32_t os_gpu_3d_limits_max_resources(uint64_t value) {
    return (uint32_t)value;
}

static inline uint64_t os_gpu_3d_pack_capset_ref(uint32_t capset_id,
                                                 uint32_t version) {
    return ((uint64_t)capset_id << 32) | version;
}

static inline uint32_t os_gpu_3d_capset_ref_id(uint64_t value) {
    return (uint32_t)(value >> 32);
}

static inline uint32_t os_gpu_3d_capset_ref_version(uint64_t value) {
    return (uint32_t)value;
}

static inline uint64_t os_gpu_3d_pack_capset_info(uint32_t capset_id,
                                                  uint32_t max_version) {
    return ((uint64_t)capset_id << 32) | max_version;
}

static inline uint32_t os_gpu_3d_capset_info_id(uint64_t value) {
    return (uint32_t)(value >> 32);
}

static inline uint32_t os_gpu_3d_capset_info_max_version(uint64_t value) {
    return (uint32_t)value;
}

#endif
