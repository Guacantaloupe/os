#ifndef OS_ABI_GPU_3D_H
#define OS_ABI_GPU_3D_H

#include <stdint.h>
#include "ipc.h"

/*
 * Versioned, vendor-neutral GPU 3D ABI.
 *
 * The initial query slice (INFO/CAPSET_INFO/CAPSET_BLOB) is frozen.  The
 * context, resource, execbuffer and fence labels below are additive and use
 * disjoint label families.  Messages are fixed 48-byte ipc_msg_t values; an
 * operation carries at most one MemoryObject capability.  Drivers must
 * validate every field and reject unknown versions with INVALID rather than
 * interpreting them as v1.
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
#define OS_GPU_3D_CONTEXT_CREATE_REQUEST_LABEL 0x4F534750554F2400ULL
#define OS_GPU_3D_CONTEXT_CREATE_REPLY_LABEL   0x4F534750554F2401ULL
#define OS_GPU_3D_CONTEXT_DESTROY_REQUEST_LABEL 0x4F534750554F2500ULL
#define OS_GPU_3D_CONTEXT_DESTROY_REPLY_LABEL   0x4F534750554F2501ULL
#define OS_GPU_3D_RESOURCE_CREATE_REQUEST_LABEL 0x4F534750554F2600ULL
#define OS_GPU_3D_RESOURCE_CREATE_REPLY_LABEL   0x4F534750554F2601ULL
#define OS_GPU_3D_RESOURCE_ATTACH_REQUEST_LABEL 0x4F534750554F2700ULL
#define OS_GPU_3D_RESOURCE_ATTACH_REPLY_LABEL   0x4F534750554F2701ULL
#define OS_GPU_3D_RESOURCE_INFO_REQUEST_LABEL 0x4F534750554F2800ULL
#define OS_GPU_3D_RESOURCE_INFO_REPLY_LABEL   0x4F534750554F2801ULL
#define OS_GPU_3D_RESOURCE_DESTROY_REQUEST_LABEL 0x4F534750554F2900ULL
#define OS_GPU_3D_RESOURCE_DESTROY_REPLY_LABEL   0x4F534750554F2901ULL
#define OS_GPU_3D_EXECBUFFER_REQUEST_LABEL 0x4F534750554F2A00ULL
#define OS_GPU_3D_EXECBUFFER_REPLY_LABEL   0x4F534750554F2A01ULL
#define OS_GPU_3D_FENCE_WAIT_REQUEST_LABEL 0x4F534750554F2B00ULL
#define OS_GPU_3D_FENCE_WAIT_REPLY_LABEL   0x4F534750554F2B01ULL
#define OS_GPU_3D_SESSION_CLOSE_REQUEST_LABEL 0x4F534750554F2C00ULL
#define OS_GPU_3D_SESSION_CLOSE_REPLY_LABEL   0x4F534750554F2C01ULL
#define OS_GPU_3D_TRANSFER_TO_HOST_REQUEST_LABEL 0x4F534750554F2D00ULL
#define OS_GPU_3D_TRANSFER_TO_HOST_REPLY_LABEL   0x4F534750554F2D01ULL
#define OS_GPU_3D_TRANSFER_FROM_HOST_REQUEST_LABEL 0x4F534750554F2E00ULL
#define OS_GPU_3D_TRANSFER_FROM_HOST_REPLY_LABEL   0x4F534750554F2E01ULL
#define OS_GPU_3D_CALL_TIMEOUT_TICKS 6000ULL

#define OS_GPU_3D_MAX_CAPSETS 8U
#define OS_GPU_3D_MAX_CAPSET_BYTES 2048U
/* Matches Mesa's VIRGL_MAX_CMDBUF_DWORDS (64 KiB + 1 KiB dwords). */
#define OS_GPU_3D_MAX_COMMAND_BYTES 266240U
#define OS_GPU_3D_MAX_RESOURCES 1024U

enum {
    OS_GPU_3D_STATUS_OK = 0,
    OS_GPU_3D_STATUS_ERROR = -1,
    OS_GPU_3D_STATUS_UNSUPPORTED = -2,
    OS_GPU_3D_STATUS_STALE = -3,
    OS_GPU_3D_STATUS_NOT_FOUND = -4,
    OS_GPU_3D_STATUS_INVALID = -5,
    OS_GPU_3D_STATUS_LIMIT = -6,
    OS_GPU_3D_STATUS_BUSY = -7,
    OS_GPU_3D_STATUS_TIMEOUT = -8,
    OS_GPU_3D_STATUS_FAULT = -9,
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
    /* General context create/destroy is available. */
    OS_GPU_3D_FEATURE_CONTEXT_CREATE = 1U << 4,
    /* General resource create/info/destroy is available. */
    OS_GPU_3D_FEATURE_RESOURCE_CREATE = 1U << 5,
    /* A client MemoryObject can back a resource. */
    OS_GPU_3D_FEATURE_RESOURCE_ATTACH = 1U << 6,
    /* Arbitrary bounded command streams can be submitted. */
    OS_GPU_3D_FEATURE_EXECBUFFER = 1U << 7,
    /* FENCE_WAIT is available (v1 execbuffer is synchronous). */
    OS_GPU_3D_FEATURE_FENCE_WAIT = 1U << 8,
    /* SESSION_CLOSE releases per-sender 3D objects. */
    OS_GPU_3D_FEATURE_SESSION_CLOSE = 1U << 9,
    /* TRANSFER_TO_HOST/FROM_HOST move bounded rectangles through backing. */
    OS_GPU_3D_FEATURE_TRANSFER = 1U << 10,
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
 * writable MemoryObject capability (IPC_CAP_PRESENT, CAP_READ | CAP_WRITE;
 * the driver needs CAP_READ to validate the object's page count) that
 * receives the requested slice starting at byte 0 of the object.  Reply:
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

/*
 * General operation messages
 *
 * CONTEXT_CREATE: data[0]=capset reference from CAPSET_INFO; data[1]=flags (0);
 * data[2]=0.  Reply: data[0]=status; data[1]=context reference.
 *
 * CONTEXT_DESTROY: data[0]=context reference; data[1..2]=0.  Attached
 * resources are detached before the host context is destroyed.  Reply:
 * data[1]=1 if any attached resources were detached.
 *
 * RESOURCE_CREATE: data[0]=(descriptor version << 32) | descriptor byte size;
 * data[1..2]=0.  It carries one readable MemoryObject containing the fixed
 * os_gpu_3d_resource_create_t descriptor.  Reply: data[1]=resource reference.
 * The descriptor does not carry a backing; RESOURCE_ATTACH does.
 *
 * RESOURCE_ATTACH: data[0]=resource reference; data[1]=backing offset in pages;
 * data[2]=flags (0).  It carries one readable+writable MemoryObject backing.
 * The backing capability (and any authority it derives from) must remain
 * alive while the resource is in use: revoking it tears down the device DMA
 * mapping even though the host resource still exists. On coherent x86-64 the
 * driver maps this backing with DMA_DEVICE_SHARED, so the client may keep a
 * writable CPU mapping of the backing while the GPU uses it.
 *
 * RESOURCE_INFO: data[0]=resource reference; data[1..2]=0.  It carries one
 * readable+writable MemoryObject of os_gpu_3d_resource_info_t bytes (the
 * driver needs CAP_READ to validate the page count).  Reply:
 * data[1]=bytes written (72).
 *
 * RESOURCE_DESTROY: data[0]=resource reference; data[1..2]=0.  Reply:
 * data[1]=1 when destruction is deferred until the driver/device lifetime
 * ends.  The host's virgl RESOURCE_UNREF can stall while a backing is live;
 * v1 therefore retires the client reference without unmapping the backing.
 *
 * EXECBUFFER: data[0]=context reference; data[1]=buffer bytes; data[2]=flags
 * (0).  It carries one readable MemoryObject containing an execbuffer header,
 * padded resource handles, then command bytes.  Reply: data[1]=fence sequence.
 *
 * FENCE_WAIT: data[0]=context reference; data[1]=fence sequence;
 * data[2]=timeout ticks (0 polls, UINT64_MAX means no timeout).  Reply:
 * data[1]=0 for a signaled fence.  v1 execbuffer is synchronous, so every
 * valid returned sequence is already signaled; a sequence newer than the
 * context's last completed fence returns TIMEOUT (the timeout is not polled).
 *
 * SESSION_CLOSE: no object fields; data[0..2]=0.  Releases every 3D object
 * owned by the calling process group.  Reply: data[1]=number released.
 *
 * TRANSFER_TO_HOST/FROM_HOST: data[0]=resource reference; data[1..2]=0.  Each
 * carries one readable MemoryObject containing the fixed 48-byte
 * os_gpu_3d_transfer_t descriptor.  These mirror Mesa's DRM transfer ioctls
 * and do not need a context reference; the host transfer uses context 0.
 * Reply has no data.
 *
 * References are opaque 64-bit values scoped to the sender process group.
 * A reference is packed as a 32-bit handle with a 32-bit generation; a driver
 * must reject a stale generation with STALE and an object owned by another
 * process group with NOT_FOUND.  Only ERROR may quarantine the provider; all
 * validation failures must return a status reply and leave the queue healthy.
 */
#define OS_GPU_3D_DESCRIPTOR_VERSION 1U
#define OS_GPU_3D_RESOURCE_CREATE_DESCRIPTOR_BYTES 64U
#define OS_GPU_3D_RESOURCE_INFO_BYTES 72U
#define OS_GPU_3D_EXECBUFFER_HEADER_BYTES 32U
#define OS_GPU_3D_TRANSFER_BYTES 48U

typedef struct {
    uint32_t size;
    uint32_t version;
    uint32_t target;
    uint32_t format;
    uint32_t bind;
    uint32_t width;
    uint32_t height;
    uint32_t depth;
    uint32_t array_size;
    uint32_t last_level;
    uint32_t nr_samples;
    uint32_t flags;
    uint64_t size_bytes;
    uint32_t stride;
    uint32_t reserved;
} os_gpu_3d_resource_create_t;

typedef struct {
    uint32_t size;
    uint32_t version;
    uint32_t target;
    uint32_t format;
    uint32_t bind;
    uint32_t width;
    uint32_t height;
    uint32_t depth;
    uint32_t array_size;
    uint32_t last_level;
    uint32_t nr_samples;
    uint32_t flags;
    uint64_t size_bytes;
    uint32_t stride;
    uint32_t resource_handle;
    uint32_t reserved[2];
} os_gpu_3d_resource_info_t;

typedef struct {
    uint32_t size;
    uint32_t version;
    uint32_t resource_count;
    uint32_t command_offset;
    uint32_t command_length;
    uint32_t flags;
    uint32_t reserved[2];
} os_gpu_3d_execbuffer_header_t;

typedef struct {
    uint32_t size;
    uint32_t version;
    uint32_t x;
    uint32_t y;
    uint32_t z;
    uint32_t w;
    uint32_t h;
    uint32_t d;
    uint32_t level;
    uint32_t offset;
    uint32_t stride;
    uint32_t layer_stride;
} os_gpu_3d_transfer_t;

_Static_assert(sizeof(os_gpu_3d_resource_create_t) ==
                   OS_GPU_3D_RESOURCE_CREATE_DESCRIPTOR_BYTES,
               "GPU 3D resource descriptor size changed");
_Static_assert(sizeof(os_gpu_3d_resource_info_t) ==
                   OS_GPU_3D_RESOURCE_INFO_BYTES,
               "GPU 3D resource info size changed");
_Static_assert(sizeof(os_gpu_3d_execbuffer_header_t) ==
                   OS_GPU_3D_EXECBUFFER_HEADER_BYTES,
               "GPU 3D execbuffer header size changed");
_Static_assert(sizeof(os_gpu_3d_transfer_t) == OS_GPU_3D_TRANSFER_BYTES,
               "GPU 3D transfer descriptor size changed");

static inline uint64_t os_gpu_3d_pack_object_ref(uint32_t handle,
                                                 uint32_t generation) {
    return ((uint64_t)handle << 32) | generation;
}

static inline uint32_t os_gpu_3d_object_ref_handle(uint64_t value) {
    return (uint32_t)(value >> 32);
}

static inline uint32_t os_gpu_3d_object_ref_generation(uint64_t value) {
    return (uint32_t)value;
}

static inline int os_gpu_3d_resource_create_descriptor_valid(
    const os_gpu_3d_resource_create_t *descriptor, uint32_t bytes) {
    if (!descriptor || bytes != sizeof(*descriptor) ||
        descriptor->size != sizeof(*descriptor) ||
        descriptor->version != OS_GPU_3D_DESCRIPTOR_VERSION)
        return 0;
    if (!descriptor->width || !descriptor->height || !descriptor->depth ||
        !descriptor->array_size || !descriptor->size_bytes)
        return 0;
    return 1;
}

static inline int os_gpu_3d_transfer_valid(const os_gpu_3d_transfer_t *transfer,
                                           uint32_t bytes) {
    if (!transfer || bytes != sizeof(*transfer) ||
        transfer->size != sizeof(*transfer) ||
        transfer->version != OS_GPU_3D_DESCRIPTOR_VERSION)
        return 0;
    return transfer->w && transfer->h && transfer->d;
}

static inline int os_gpu_3d_execbuffer_layout_valid(
    uint32_t total_bytes, const os_gpu_3d_execbuffer_header_t *header,
    uint32_t max_resources, uint32_t max_command_bytes) {
    if (!header || header->size != sizeof(*header) ||
        header->version != OS_GPU_3D_DESCRIPTOR_VERSION ||
        header->reserved[0] || header->reserved[1] ||
        header->resource_count > max_resources ||
        header->flags != 0U ||
        header->command_length > max_command_bytes ||
        (header->command_offset & 3U) || (header->command_length & 3U))
        return 0;
    uint64_t handles = (uint64_t)header->resource_count * 4U;
    uint64_t handles_padded = (handles + 7U) & ~7ULL;
    uint64_t minimum = (uint64_t)sizeof(*header) + handles_padded;
    uint64_t end = (uint64_t)header->command_offset +
                   (uint64_t)header->command_length;
    if ((uint64_t)header->command_offset < minimum || end > total_bytes)
        return 0;
    return 1;
}

#endif
