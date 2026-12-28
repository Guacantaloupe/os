#ifndef OS_ABI_DRM_VIRTGPU_H
#define OS_ABI_DRM_VIRTGPU_H

#include <stdint.h>

/*
 * Minimal Linux DRM/VirtGPU UAPI subset used by the OS render node.
 *
 * Field layouts and ioctl numbers match the Linux UAPI. The node is not
 * discoverable through VFS yet; the Linux open path recognizes the render
 * node name explicitly while query/resource bring-up is incomplete.
 */

#define OS_DRM_IOCTL_VERSION 0xC0406400ULL
#define OS_DRM_IOCTL_VIRTGPU_GETPARAM 0xC0106443ULL
#define OS_DRM_IOCTL_VIRTGPU_GET_CAPS 0xC0186449ULL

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

_Static_assert(sizeof(os_drm_version_t) == 64U,
               "DRM version ioctl layout changed");
_Static_assert(sizeof(os_drm_virtgpu_getparam_t) == 16U,
               "DRM getparam ioctl layout changed");
_Static_assert(sizeof(os_drm_virtgpu_get_caps_t) == 24U,
               "DRM getcaps ioctl layout changed");

#endif
