#ifndef OS_ABI_DRM_VIRTGPU_H
#define OS_ABI_DRM_VIRTGPU_H

#include <stdint.h>

/*
 * Minimal Linux DRM/VirtGPU UAPI subset used by the OS render node.
 *
 * Field layouts and ioctl numbers match the Linux UAPI. The node is not
 * discoverable through VFS yet; the Linux open path recognizes the render
 * node name explicitly while discovery and the remaining ioctls are incomplete.
 */

#define OS_DRM_IOCTL_VERSION 0xC0406400ULL
#define OS_DRM_IOCTL_GEM_CLOSE 0x40086409ULL
#define OS_DRM_IOCTL_VIRTGPU_GETPARAM 0xC0106443ULL
#define OS_DRM_IOCTL_VIRTGPU_GET_CAPS 0xC0186449ULL
#define OS_DRM_IOCTL_VIRTGPU_MAP 0xC0106441ULL
#define OS_DRM_IOCTL_VIRTGPU_EXECBUFFER 0xC0406442ULL
#define OS_DRM_IOCTL_VIRTGPU_RESOURCE_CREATE 0xC0386444ULL
#define OS_DRM_IOCTL_VIRTGPU_RESOURCE_INFO 0xC0106445ULL
#define OS_DRM_IOCTL_VIRTGPU_TRANSFER_FROM_HOST 0xC02C6446ULL
#define OS_DRM_IOCTL_VIRTGPU_TRANSFER_TO_HOST 0xC02C6447ULL
#define OS_DRM_IOCTL_VIRTGPU_WAIT 0xC0086448ULL
#define OS_DRM_IOCTL_VIRTGPU_CONTEXT_INIT 0xC010644BULL
#define OS_DRM_IOCTL_PRIME_HANDLE_TO_FD 0xC00C642DULL

#define OS_DRM_PRIME_RDWR 2U
#define OS_DRM_PRIME_CLOEXEC 0x80000U

typedef struct {
    uint32_t handle;
    uint32_t flags;
    int32_t fd;
} os_drm_prime_handle_t;

#define OS_DRM_VIRTGPU_PARAM_3D_FEATURES 1U
#define OS_DRM_VIRTGPU_PARAM_CAPSET_QUERY_FIX 2U
#define OS_DRM_VIRTGPU_PARAM_RESOURCE_BLOB 3U
#define OS_DRM_VIRTGPU_PARAM_HOST_VISIBLE 4U
#define OS_DRM_VIRTGPU_PARAM_CROSS_DEVICE 5U
#define OS_DRM_VIRTGPU_PARAM_CONTEXT_INIT 6U
#define OS_DRM_VIRTGPU_PARAM_SUPPORTED_CAPSET_IDS 7U
#define OS_DRM_VIRTGPU_PARAM_EXPLICIT_DEBUG_NAME 8U

#define OS_DRM_VIRTGPU_CAPSET_VIRGL 1U
#define OS_DRM_VIRTGPU_CAPSET_VIRGL2 2U

typedef struct {
    int32_t version_major;
    int32_t version_minor;
    int32_t version_patchlevel;
    uint32_t reserved0;
    uint64_t name_len;
    char *name;
    uint64_t date_len;
    char *date;
    uint64_t desc_len;
    char *desc;
} os_drm_version_t;

typedef struct {
    uint64_t param;
    uint64_t value;
} os_drm_virtgpu_getparam_t;

typedef struct {
    uint32_t cap_set_id;
    uint32_t cap_set_ver;
    uint64_t addr;
    uint32_t size;
    uint32_t pad;
} os_drm_virtgpu_get_caps_t;

typedef struct {
    uint32_t handle;
    uint32_t pad;
} os_drm_gem_close_t;

typedef struct {
    uint64_t offset;
    uint32_t handle;
    uint32_t pad;
} os_drm_virtgpu_map_t;

typedef struct {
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
    uint32_t bo_handle;
    uint32_t res_handle;
    uint32_t size;
    uint32_t stride;
} os_drm_virtgpu_resource_create_t;

typedef struct {
    uint32_t bo_handle;
    uint32_t res_handle;
    uint32_t size;
    uint32_t blob_mem;
} os_drm_virtgpu_resource_info_t;

#define OS_DRM_VIRTGPU_CONTEXT_PARAM_CAPSET_ID 0x0001U
#define OS_DRM_VIRTGPU_CONTEXT_PARAM_NUM_RINGS 0x0002U
#define OS_DRM_VIRTGPU_CONTEXT_PARAM_POLL_RINGS_MASK 0x0003U
#define OS_DRM_VIRTGPU_CONTEXT_PARAM_DEBUG_NAME 0x0004U

#define OS_DRM_VIRTGPU_WAIT_NOWAIT 0x1U

typedef struct {
    uint64_t param;
    uint64_t value;
} os_drm_virtgpu_context_set_param_t;

typedef struct {
    uint32_t num_params;
    uint32_t pad;
    uint64_t ctx_set_params;
} os_drm_virtgpu_context_init_t;

typedef struct {
    uint32_t flags;
    uint32_t size;
    uint64_t command;
    uint64_t bo_handles;
    uint32_t num_bo_handles;
    int32_t fence_fd;
    uint32_t ring_idx;
    uint32_t syncobj_stride;
    uint32_t num_in_syncobjs;
    uint32_t num_out_syncobjs;
    uint64_t in_syncobjs;
    uint64_t out_syncobjs;
} os_drm_virtgpu_execbuffer_t;

typedef struct {
    uint32_t x;
    uint32_t y;
    uint32_t z;
    uint32_t w;
    uint32_t h;
    uint32_t d;
} os_drm_virtgpu_3d_box_t;

typedef struct {
    uint32_t bo_handle;
    os_drm_virtgpu_3d_box_t box;
    uint32_t level;
    uint32_t offset;
    uint32_t stride;
    uint32_t layer_stride;
} os_drm_virtgpu_3d_transfer_to_host_t;

typedef struct {
    uint32_t bo_handle;
    os_drm_virtgpu_3d_box_t box;
    uint32_t level;
    uint32_t offset;
    uint32_t stride;
    uint32_t layer_stride;
} os_drm_virtgpu_3d_transfer_from_host_t;

typedef struct {
    uint32_t handle;
    uint32_t flags;
} os_drm_virtgpu_3d_wait_t;

_Static_assert(sizeof(os_drm_version_t) == 64U,
               "DRM version ioctl layout changed");
_Static_assert(sizeof(os_drm_virtgpu_getparam_t) == 16U,
               "DRM getparam ioctl layout changed");
_Static_assert(sizeof(os_drm_virtgpu_get_caps_t) == 24U,
               "DRM getcaps ioctl layout changed");
_Static_assert(sizeof(os_drm_gem_close_t) == 8U,
               "DRM gem close layout changed");
_Static_assert(sizeof(os_drm_virtgpu_map_t) == 16U,
               "DRM map ioctl layout changed");
_Static_assert(sizeof(os_drm_virtgpu_resource_create_t) == 56U,
               "DRM resource create layout changed");
_Static_assert(sizeof(os_drm_virtgpu_resource_info_t) == 16U,
               "DRM resource info layout changed");
_Static_assert(sizeof(os_drm_virtgpu_context_set_param_t) == 16U,
               "DRM context set-param layout changed");
_Static_assert(sizeof(os_drm_virtgpu_context_init_t) == 16U,
               "DRM context init layout changed");
_Static_assert(sizeof(os_drm_virtgpu_execbuffer_t) == 64U,
               "DRM execbuffer layout changed");
_Static_assert(sizeof(os_drm_virtgpu_3d_box_t) == 24U,
               "DRM 3D box layout changed");
_Static_assert(sizeof(os_drm_virtgpu_3d_transfer_to_host_t) == 44U,
               "DRM transfer-to-host layout changed");
_Static_assert(sizeof(os_drm_virtgpu_3d_transfer_from_host_t) == 44U,
               "DRM transfer-from-host layout changed");
_Static_assert(sizeof(os_drm_virtgpu_3d_wait_t) == 8U,
               "DRM wait layout changed");

#endif
