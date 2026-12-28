#include "virtgpu_node.h"

#include "../drivers/manager.h"
#include "../linux_user_copy.h"
#include "../mm/kmalloc.h"
#include "../mm/pmm.h"
#include "../obj/cap.h"
#include "../obj/endpoint.h"
#include "../obj/memobj.h"
#include "../sched/sched.h"
#include "../sched/thread.h"
#include "../storage/vfs.h"
#include "../string.h"
#include "../../include/abi/drm_virtgpu.h"
#include "../../include/abi/gpu_3d.h"

#define VGPU_ENOENT 2
#define VGPU_EIO 5
#define VGPU_ENOMEM 12
#define VGPU_EFAULT 14
#define VGPU_EBUSY 16
#define VGPU_ENODEV 19
#define VGPU_EINVAL 22
#define VGPU_ENOTTY 25
#define VGPU_ENOSPC 28

#define VGPU_NODE_QUOTA_PAGES 8U
#define VGPU_NODE_MAX_CAPSET_BYTES OS_GPU_3D_MAX_CAPSET_BYTES

typedef struct {
    uint32_t flags;
} virtgpu_node_file_t;

typedef struct {
    endpoint_t *render_endpoint;
    struct memobj_quota *quota;
} virtgpu_node_state_t;

static virtgpu_node_state_t virtgpu_node;
static spinlock_t virtgpu_node_endpoint_lock = SPINLOCK_INIT;

static int vgpu_node_open(void *mount_context, const char *path,
                          uint32_t flags, void **private_file) {
    (void)mount_context;
    if (!path || !private_file || strcmp(path, "/renderD128") != 0)
        return -1;
    virtgpu_node_file_t *file = kmalloc(sizeof(*file));
    if (!file) return -1;
    file->flags = flags;
    *private_file = file;
    return 0;
}

static int vgpu_node_read(void *private_file, void *buffer, size_t length,
                          size_t *bytes_read) {
    (void)private_file;
    (void)buffer;
    (void)length;
    if (bytes_read) *bytes_read = 0;
    return -1;
}

static int vgpu_node_write(void *private_file, const void *buffer,
                           size_t length, size_t *bytes_written) {
    (void)private_file;
    (void)buffer;
    (void)length;
    if (bytes_written) *bytes_written = 0;
    return -1;
}

static int vgpu_node_seek(void *private_file, uint64_t offset) {
    (void)private_file;
    (void)offset;
    return -1;
}

static int vgpu_node_close(void *private_file) {
    if (!private_file) return -1;
    kfree(private_file);
    return 0;
}

static int vgpu_node_stat(void *mount_context, const char *path,
                          vfs_node_info_t *info) {
    (void)mount_context;
    (void)path;
    (void)info;
    /* Not discoverable through stat/readdir until PRIME and resource mmap are
     * complete. The Linux open path recognizes the exact render-node name. */
    return -1;
}

static int vgpu_node_fstat(void *private_file, vfs_node_info_t *info) {
    if (!private_file || !info) return -1;
    memset(info, 0, sizeof(*info));
    info->inode = 2U;
    info->mode = 0020000U | 0666U;
    info->flags = VFS_NODE_CHARACTER;
    info->rdev = ((uint64_t)226U << 8) | 128U;
    return 0;
}

static endpoint_t *vgpu_node_endpoint(void) {
    uint64_t flags = spin_lock_irqsave(&virtgpu_node_endpoint_lock);
    if (!virtgpu_node.render_endpoint)
        virtgpu_node.render_endpoint =
            driver_manager_gpu_render_endpoint_acquire();
    endpoint_t *endpoint = virtgpu_node.render_endpoint;
    spin_unlock_irqrestore(&virtgpu_node_endpoint_lock, flags);
    return endpoint;
}

static int vgpu_node_gpu_call(ipc_msg_t *msg) {
    endpoint_t *ep = vgpu_node_endpoint();
    if (!ep || !msg) return -VGPU_ENODEV;
    /* Match the trusted render client's blocking call: the provider may be
     * busy with mandatory startup selftests before it services the query. */
    if (endpoint_call_object(sched_current(), ep, msg) != 0)
        return -VGPU_EIO;
    return 0;
}

static int vgpu_node_status_errno(int32_t status) {
    switch (status) {
    case OS_GPU_3D_STATUS_OK: return 0;
    case OS_GPU_3D_STATUS_NOT_FOUND: return -VGPU_ENOENT;
    case OS_GPU_3D_STATUS_UNSUPPORTED: return -VGPU_EINVAL;
    case OS_GPU_3D_STATUS_STALE: return -VGPU_EINVAL;
    case OS_GPU_3D_STATUS_INVALID: return -VGPU_EINVAL;
    case OS_GPU_3D_STATUS_LIMIT: return -VGPU_ENOSPC;
    case OS_GPU_3D_STATUS_BUSY: return -VGPU_EBUSY;
    case OS_GPU_3D_STATUS_TIMEOUT: return -VGPU_EIO;
    case OS_GPU_3D_STATUS_FAULT: return -VGPU_EIO;
    default: return -VGPU_EIO;
    }
}

static int vgpu_node_info(uint32_t *features, uint32_t *capsets) {
    ipc_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.label = OS_GPU_3D_INFO_REQUEST_LABEL;
    msg.data[0] = os_gpu_3d_info_request_data();
    int rc = vgpu_node_gpu_call(&msg);
    if (rc != 0) return rc;
    if (msg.label != OS_GPU_3D_INFO_REPLY_LABEL ||
        os_gpu_3d_status_version(msg.data[0]) != OS_GPU_3D_ABI_VERSION)
        return -VGPU_EIO;
    int32_t status = os_gpu_3d_status_value(msg.data[0]);
    rc = vgpu_node_status_errno(status);
    if (rc != 0) return rc;
    if (features) *features = os_gpu_3d_info_feature_flags(msg.data[1]);
    if (capsets) *capsets = os_gpu_3d_info_capset_count(msg.data[1]);
    return 0;
}

static int vgpu_node_capset_info(uint32_t ordinal, uint32_t *id,
                                 uint32_t *version, uint32_t *max_size) {
    ipc_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.label = OS_GPU_3D_CAPSET_INFO_REQUEST_LABEL;
    msg.data[0] = ordinal;
    int rc = vgpu_node_gpu_call(&msg);
    if (rc != 0) return rc;
    if (msg.label != OS_GPU_3D_CAPSET_INFO_REPLY_LABEL ||
        os_gpu_3d_status_version(msg.data[0]) != OS_GPU_3D_ABI_VERSION)
        return -VGPU_EIO;
    rc = vgpu_node_status_errno(os_gpu_3d_status_value(msg.data[0]));
    if (rc != 0) return rc;
    if (id) *id = os_gpu_3d_capset_info_id(msg.data[1]);
    if (version) *version = os_gpu_3d_capset_info_max_version(msg.data[1]);
    if (max_size) *max_size = (uint32_t)msg.data[2];
    return 0;
}

static int vgpu_node_capset_lookup(uint32_t capset_id, uint32_t requested,
                                   uint32_t *version, uint32_t *max_size) {
    uint32_t features = 0, capsets = 0;
    int rc = vgpu_node_info(&features, &capsets);
    if (rc != 0) return rc;
    if (!(features & OS_GPU_3D_FEATURE_CAPSET_BLOB))
        return -VGPU_EINVAL;
    for (uint32_t i = 0; i < capsets; ++i) {
        uint32_t id = 0, max_version = 0, size = 0;
        rc = vgpu_node_capset_info(i, &id, &max_version, &size);
        if (rc != 0) return rc;
        if (id != capset_id) continue;
        if (requested && requested > max_version) return -VGPU_EINVAL;
        if (version) *version = requested ? requested : max_version;
        if (max_size) *max_size = size;
        return 0;
    }
    return -VGPU_ENOENT;
}

static int vgpu_node_supported_capsets(uint64_t *mask_out) {
    uint32_t features = 0, capsets = 0;
    int rc = vgpu_node_info(&features, &capsets);
    if (rc != 0) return rc;
    if (!(features & OS_GPU_3D_FEATURE_CAPSET_BLOB)) {
        *mask_out = 0;
        return 0;
    }
    uint64_t mask = 0;
    for (uint32_t i = 0; i < capsets; ++i) {
        uint32_t id = 0;
        rc = vgpu_node_capset_info(i, &id, 0, 0);
        if (rc != 0) return rc;
        if (id < 64U) mask |= 1ULL << id;
    }
    *mask_out = mask;
    return 0;
}

static int vgpu_node_query_param(uint64_t param, uint64_t *value) {
    uint32_t features = 0;
    switch (param) {
    case OS_DRM_VIRTGPU_PARAM_3D_FEATURES: {
        int rc = vgpu_node_info(&features, 0);
        if (rc != 0) return rc;
        *value = (features & (OS_GPU_3D_FEATURE_VIRGL |
                              OS_GPU_3D_FEATURE_VIRGL2)) ? 1U : 0U;
        return 0;
    }
    case OS_DRM_VIRTGPU_PARAM_CAPSET_QUERY_FIX: {
        int rc = vgpu_node_info(0, 0);
        if (rc != 0) return rc;
        *value = 1U;
        return 0;
    }
    case OS_DRM_VIRTGPU_PARAM_SUPPORTED_CAPSET_IDS: {
        uint64_t mask = 0;
        int rc = vgpu_node_supported_capsets(&mask);
        if (rc != 0) return rc;
        *value = mask;
        return 0;
    }
    case OS_DRM_VIRTGPU_PARAM_RESOURCE_BLOB:
    case OS_DRM_VIRTGPU_PARAM_HOST_VISIBLE:
    case OS_DRM_VIRTGPU_PARAM_CROSS_DEVICE:
    case OS_DRM_VIRTGPU_PARAM_CONTEXT_INIT:
    case OS_DRM_VIRTGPU_PARAM_EXPLICIT_DEBUG_NAME:
        *value = 0U;
        return 0;
    default:
        return -VGPU_EINVAL;
    }
}

static int vgpu_node_ioctl_version(thread_t *thread, uint64_t argument) {
    os_drm_version_t version;
    if (os_linux_copy_from_user(thread, argument, &version,
                                sizeof(version)) != 0)
        return -VGPU_EFAULT;
    static const char name[] = "os-virtgpu";
    static const char date[] = "20261228";
    static const char desc[] = "OS VirtIO-GPU render node";
    uint64_t name_capacity = version.name_len;
    uint64_t date_capacity = version.date_len;
    uint64_t desc_capacity = version.desc_len;
    uint64_t name_len = sizeof(name) - 1U;
    uint64_t date_len = sizeof(date) - 1U;
    uint64_t desc_len = sizeof(desc) - 1U;
    if (name_capacity && !version.name) return -VGPU_EFAULT;
    if (date_capacity && !version.date) return -VGPU_EFAULT;
    if (desc_capacity && !version.desc) return -VGPU_EFAULT;
    uint64_t copy_name = name_capacity < name_len ? name_capacity : name_len;
    uint64_t copy_date = date_capacity < date_len ? date_capacity : date_len;
    uint64_t copy_desc = desc_capacity < desc_len ? desc_capacity : desc_len;
    if (copy_name && os_linux_copy_to_user(thread, (uint64_t)version.name,
                                           name, copy_name) != 0)
        return -VGPU_EFAULT;
    if (copy_date && os_linux_copy_to_user(thread, (uint64_t)version.date,
                                           date, copy_date) != 0)
        return -VGPU_EFAULT;
    if (copy_desc && os_linux_copy_to_user(thread, (uint64_t)version.desc,
                                           desc, copy_desc) != 0)
        return -VGPU_EFAULT;
    version.version_major = 0;
    version.version_minor = 0;
    version.version_patchlevel = 0;
    version.name_len = name_len;
    version.date_len = date_len;
    version.desc_len = desc_len;
    if (os_linux_copy_to_user(thread, argument, &version,
                              sizeof(version)) != 0)
        return -VGPU_EFAULT;
    return 0;
}

static int vgpu_node_ioctl_getparam(thread_t *thread, uint64_t argument) {
    os_drm_virtgpu_getparam_t param;
    if (os_linux_copy_from_user(thread, argument, &param,
                                sizeof(param)) != 0)
        return -VGPU_EFAULT;
    uint64_t value = 0;
    int rc = vgpu_node_query_param(param.param, &value);
    if (rc != 0) return rc;
    if (os_linux_copy_to_user(thread, param.value, &value,
                              sizeof(value)) != 0)
        return -VGPU_EFAULT;
    return 0;
}

static int vgpu_node_ioctl_getcaps(thread_t *thread, uint64_t argument) {
    os_drm_virtgpu_get_caps_t caps;
    if (os_linux_copy_from_user(thread, argument, &caps, sizeof(caps)) != 0)
        return -VGPU_EFAULT;
    if (!caps.cap_set_id || !caps.addr || !caps.size ||
        caps.size > VGPU_NODE_MAX_CAPSET_BYTES)
        return -VGPU_EINVAL;
    uint32_t version = 0, max_size = 0;
    int rc = vgpu_node_capset_lookup(caps.cap_set_id, caps.cap_set_ver,
                                     &version, &max_size);
    if (rc != 0) return rc;
    uint32_t bytes = caps.size < max_size ? caps.size : max_size;
    if (!bytes) return -VGPU_EINVAL;
    uint64_t pages = (bytes + 4095U) / 4096U;
    if (!virtgpu_node.quota) return -VGPU_ENODEV;
    memobj_t *mo = memobj_create_from_broker(virtgpu_node.quota, pages);
    if (!mo) return -VGPU_ENOMEM;
    int cap_handle = cap_install(thread, OBJ_MEMOBJ, mo,
                                 CAP_READ | CAP_WRITE | CAP_GRANT);
    if (cap_handle < 0) {
        memobj_release(mo);
        return -VGPU_ENOMEM;
    }
    ipc_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.label = OS_GPU_3D_CAPSET_BLOB_REQUEST_LABEL;
    msg.data[0] = os_gpu_3d_pack_capset_ref(caps.cap_set_id, version);
    msg.data[1] = 0U;
    msg.data[2] = bytes;
    msg.cap_handle = cap_handle;
    msg.cap_rights = CAP_READ | CAP_WRITE;
    msg.cap_flags = IPC_CAP_PRESENT;
    rc = vgpu_node_gpu_call(&msg);
    if (rc == 0) {
        if (msg.label != OS_GPU_3D_CAPSET_BLOB_REPLY_LABEL ||
            os_gpu_3d_status_version(msg.data[0]) != OS_GPU_3D_ABI_VERSION) {
            rc = -VGPU_EIO;
        } else {
            rc = vgpu_node_status_errno(os_gpu_3d_status_value(msg.data[0]));
            if (rc == 0) {
                if (msg.data[1] > bytes) {
                    rc = -VGPU_EIO;
                } else if (os_linux_copy_to_user(
                               thread, caps.addr,
                               (const void *)pmm_phys_to_virt(mo->phys),
                               msg.data[1]) != 0) {
                    rc = -VGPU_EFAULT;
                }
            }
        }
    }
    (void)cap_revoke(thread, cap_handle,
                     CAP_READ | CAP_WRITE | CAP_GRANT);
    memobj_release(mo);
    return rc;
}

static int vgpu_node_ioctl(void *private_file, void *context,
                           uint64_t request, uint64_t argument) {
    (void)private_file;
    thread_t *thread = context;
    if (!thread || !thread->linux_process) return -VGPU_EFAULT;
    switch (request) {
    case OS_DRM_IOCTL_VERSION:
        return vgpu_node_ioctl_version(thread, argument);
    case OS_DRM_IOCTL_VIRTGPU_GETPARAM:
        return vgpu_node_ioctl_getparam(thread, argument);
    case OS_DRM_IOCTL_VIRTGPU_GET_CAPS:
        return vgpu_node_ioctl_getcaps(thread, argument);
    default:
        return -VGPU_ENOTTY;
    }
}

static const vfs_backend_t virtgpu_node_backend = {
    .open = vgpu_node_open,
    .read = vgpu_node_read,
    .write = vgpu_node_write,
    .seek = vgpu_node_seek,
    .close = vgpu_node_close,
    .stat = vgpu_node_stat,
    .fstat = vgpu_node_fstat,
    .ioctl = vgpu_node_ioctl,
};

int virtgpu_node_mount(void) {
    if (virtgpu_node.quota) return 0;
    virtgpu_node.quota = memobj_broker_create(VGPU_NODE_QUOTA_PAGES);
    if (!virtgpu_node.quota) return -1;
    if (vfs_mount("/dev/dri", &virtgpu_node_backend, 0) != 0) {
        memobj_broker_release(virtgpu_node.quota);
        virtgpu_node.quota = 0;
        return -1;
    }
    return 0;
}
