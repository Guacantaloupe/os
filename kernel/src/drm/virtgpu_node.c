#include "virtgpu_node.h"

#include "../kprintf.h"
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
#include "../syscall/linux_fd.h"
#include "../string.h"
#include "../../include/abi/drm_virtgpu.h"
#include "../../include/abi/gpu_3d.h"

#define VGPU_ENOENT 2
#define VGPU_EIO 5
#define VGPU_ENOMEM 12
#define VGPU_EFAULT 14
#define VGPU_EBUSY 16
#define VGPU_EEXIST 17
#define VGPU_ENODEV 19
#define VGPU_EINVAL 22
#define VGPU_ENOTTY 25
#define VGPU_ENOSPC 28

#define VGPU_NODE_QUOTA_PAGES 65536U
#define VGPU_NODE_MAX_CAPSET_BYTES OS_GPU_3D_MAX_CAPSET_BYTES
#define VGPU_NODE_MAX_RESOURCES OS_GPU_3D_MAX_RESOURCES

typedef struct {
    uint32_t in_use;
    uint32_t gem_handle;
    uint32_t host_id;
    uint32_t size;
    uint32_t stride;
    uint64_t resource_ref;
    memobj_t *backing;
    thread_t *backing_thread;
    int32_t backing_cap;
} vgpu_node_resource_t;

typedef struct {
    uint32_t flags;
    uint32_t next_gem_handle;
    uint64_t context_ref;
    vgpu_node_resource_t resources[VGPU_NODE_MAX_RESOURCES];
} virtgpu_node_file_t;

typedef struct {
    uint32_t cursor;
} vgpu_node_dir_t;

typedef struct {
    endpoint_t *render_endpoint;
    struct memobj_quota *quota;
} virtgpu_node_state_t;

static virtgpu_node_state_t virtgpu_node;
static spinlock_t virtgpu_node_endpoint_lock = SPINLOCK_INIT;

static int vgpu_node_provider_available(void) {
    uint32_t count = 0;
    if (driver_manager_gpu_render_provider_count(&count) != 0)
        return 0;
    return count > 0U;
}

static int vgpu_node_open(void *mount_context, const char *path,
                          uint32_t flags, void **private_file) {
    (void)mount_context;
    if (!path || !private_file || strcmp(path, "/renderD128") != 0 ||
        !vgpu_node_provider_available())
        return -1;
    virtgpu_node_file_t *file = kmalloc(sizeof(*file));
    if (!file) return -1;
    memset(file, 0, sizeof(*file));
    file->flags = flags;
    file->next_gem_handle = 1U;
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

static int vgpu_node_send_context_destroy(uint64_t context_ref);

static int vgpu_node_close(void *private_file) {
    virtgpu_node_file_t *file = private_file;
    if (!file) return -1;
    if (file->context_ref)
        (void)vgpu_node_send_context_destroy(file->context_ref);
    /* GPU resources may remain retired in the provider until its lifetime
     * ends, matching the provider's deferred resource lifecycle. */
    for (uint32_t i = 0; i < VGPU_NODE_MAX_RESOURCES; ++i) {
        if (file->resources[i].in_use && file->resources[i].backing)
            memobj_release(file->resources[i].backing);
    }
    kfree(file);
    return 0;
}

static int vgpu_node_stat(void *mount_context, const char *path,
                          vfs_node_info_t *info) {
    (void)mount_context;
    if (!path || !info || !vgpu_node_provider_available()) return -1;
    memset(info, 0, sizeof(*info));
    if (strcmp(path, "/") == 0) {
        info->inode = 1U;
        info->mode = 0040000U | 0755U;
        info->flags = VFS_NODE_DIRECTORY;
        return 0;
    }
    if (strcmp(path, "/renderD128") == 0) {
        info->inode = 2U;
        info->mode = 0020000U | 0666U;
        info->flags = VFS_NODE_CHARACTER;
        info->rdev = ((uint64_t)226U << 8) | 128U;
        return 0;
    }
    return -1;
}

static int vgpu_node_opendir(void *mount_context, const char *path,
                             void **private_dir) {
    (void)mount_context;
    if (!path || !private_dir || strcmp(path, "/") != 0 ||
        !vgpu_node_provider_available())
        return -1;
    vgpu_node_dir_t *directory = kmalloc(sizeof(*directory));
    if (!directory) return -1;
    directory->cursor = 0U;
    *private_dir = directory;
    return 0;
}

static int vgpu_node_readdir(void *private_dir, vfs_dirent_t *entry) {
    vgpu_node_dir_t *directory = private_dir;
    if (!directory || !entry) return -1;
    if (directory->cursor != 0U) return 0;
    directory->cursor = 1U;
    if (!vgpu_node_provider_available()) return 0;
    memset(entry, 0, sizeof(*entry));
    const char *name = "renderD128";
    size_t length = strlen(name);
    memcpy(entry->name, name, length + 1U);
    entry->node.inode = 2U;
    entry->node.mode = 0020000U | 0666U;
    entry->node.flags = VFS_NODE_CHARACTER;
    entry->node.rdev = ((uint64_t)226U << 8) | 128U;
    return 1;
}

static int vgpu_node_closedir(void *private_dir) {
    if (!private_dir) return -1;
    kfree(private_dir);
    return 0;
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
    endpoint_t *ep = 0;
    for (uint32_t attempt = 0; attempt < 6000U; ++attempt) {
        ep = vgpu_node_endpoint();
        if (ep) break;
        sched_sleep_ticks(1);
    }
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
    case OS_DRM_VIRTGPU_PARAM_CONTEXT_INIT: {
        int rc = vgpu_node_info(&features, 0);
        if (rc != 0) return rc;
        *value = (features & OS_GPU_3D_FEATURE_CONTEXT_CREATE) ? 1U : 0U;
        return 0;
    }
    case OS_DRM_VIRTGPU_PARAM_RESOURCE_BLOB:
    case OS_DRM_VIRTGPU_PARAM_HOST_VISIBLE:
    case OS_DRM_VIRTGPU_PARAM_CROSS_DEVICE:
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

static vgpu_node_resource_t *vgpu_node_find_resource(
    virtgpu_node_file_t *file, uint32_t handle) {
    if (!file || !handle) return 0;
    for (uint32_t i = 0; i < VGPU_NODE_MAX_RESOURCES; ++i) {
        if (file->resources[i].in_use &&
            file->resources[i].gem_handle == handle)
            return &file->resources[i];
    }
    return 0;
}

static int vgpu_node_temp_object_pages(thread_t *thread, uint64_t pages,
                                       uint8_t cap_rights, memobj_t **mo_out,
                                       int *cap_out) {
    if (!virtgpu_node.quota || !mo_out || !cap_out || !pages)
        return -VGPU_ENODEV;
    memobj_t *mo = memobj_create_from_broker(virtgpu_node.quota, pages);
    if (!mo) return -VGPU_ENOMEM;
    int cap = cap_install(thread, OBJ_MEMOBJ, mo, cap_rights);
    if (cap < 0) {
        memobj_release(mo);
        return -VGPU_ENOMEM;
    }
    *mo_out = mo;
    *cap_out = cap;
    return 0;
}

static int vgpu_node_temp_object(thread_t *thread, uint8_t cap_rights,
                                 memobj_t **mo_out, int *cap_out) {
    return vgpu_node_temp_object_pages(thread, 1U, cap_rights, mo_out,
                                       cap_out);
}

static int vgpu_node_send_resource_destroy(thread_t *thread,
                                           uint64_t resource_ref) {
    (void)thread;
    ipc_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.label = OS_GPU_3D_RESOURCE_DESTROY_REQUEST_LABEL;
    msg.data[0] = resource_ref;
    if (vgpu_node_gpu_call(&msg) != 0) return -VGPU_EIO;
    if (msg.label != OS_GPU_3D_RESOURCE_DESTROY_REPLY_LABEL ||
        os_gpu_3d_status_version(msg.data[0]) != OS_GPU_3D_ABI_VERSION)
        return -VGPU_EIO;
    return vgpu_node_status_errno(os_gpu_3d_status_value(msg.data[0]));
}

static int vgpu_node_send_context_destroy(uint64_t context_ref) {
    ipc_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.label = OS_GPU_3D_CONTEXT_DESTROY_REQUEST_LABEL;
    msg.data[0] = context_ref;
    if (vgpu_node_gpu_call(&msg) != 0) return -VGPU_EIO;
    if (msg.label != OS_GPU_3D_CONTEXT_DESTROY_REPLY_LABEL ||
        os_gpu_3d_status_version(msg.data[0]) != OS_GPU_3D_ABI_VERSION)
        return -VGPU_EIO;
    return vgpu_node_status_errno(os_gpu_3d_status_value(msg.data[0]));
}

static int vgpu_node_resource_info_call(thread_t *thread,
                                        uint64_t resource_ref,
                                        os_gpu_3d_resource_info_t *info_out) {
    memobj_t *mo = 0;
    int cap = -1;
    int rc = vgpu_node_temp_object(thread,
                                   CAP_READ | CAP_WRITE | CAP_GRANT,
                                   &mo, &cap);
    if (rc != 0) return rc;
    ipc_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.label = OS_GPU_3D_RESOURCE_INFO_REQUEST_LABEL;
    msg.data[0] = resource_ref;
    msg.cap_handle = cap;
    msg.cap_rights = CAP_READ | CAP_WRITE;
    msg.cap_flags = IPC_CAP_PRESENT;
    rc = vgpu_node_gpu_call(&msg);
    if (rc == 0) {
        if (msg.label != OS_GPU_3D_RESOURCE_INFO_REPLY_LABEL ||
            os_gpu_3d_status_version(msg.data[0]) != OS_GPU_3D_ABI_VERSION) {
            rc = -VGPU_EIO;
        } else {
            rc = vgpu_node_status_errno(
                os_gpu_3d_status_value(msg.data[0]));
            if (rc == 0) {
                if (msg.data[1] != sizeof(*info_out)) {
                    rc = -VGPU_EIO;
                } else {
                    const uint8_t *source =
                        (const uint8_t *)pmm_phys_to_virt(mo->phys);
                    for (uint32_t i = 0; i < sizeof(*info_out); ++i)
                        ((uint8_t *)info_out)[i] = source[i];
                }
            }
        }
    }
    (void)cap_revoke(thread, cap, CAP_READ | CAP_WRITE | CAP_GRANT);
    memobj_release(mo);
    return rc;
}

static int vgpu_node_ioctl_resource_create(virtgpu_node_file_t *file,
                                           thread_t *thread,
                                           uint64_t argument) {
    os_drm_virtgpu_resource_create_t create;
    if (os_linux_copy_from_user(thread, argument, &create,
                                sizeof(create)) != 0)
        return -VGPU_EFAULT;
    if (!create.size || create.bo_handle)
        return -VGPU_EINVAL;
    uint64_t pages = ((uint64_t)create.size + 4095U) / 4096U;
    if (!pages || pages > VGPU_NODE_QUOTA_PAGES) {
        kprintf("vgpu-node: resource size quota fail pages=%lu limit=%lu\n",
                pages, (uint64_t)VGPU_NODE_QUOTA_PAGES);
        return -VGPU_ENOMEM;
    }
    uint32_t slot = VGPU_NODE_MAX_RESOURCES;
    for (uint32_t i = 0; i < VGPU_NODE_MAX_RESOURCES; ++i) {
        if (!file->resources[i].in_use) {
            slot = i;
            break;
        }
    }
    if (slot == VGPU_NODE_MAX_RESOURCES) {
        kprintf("vgpu-node: resource table full limit=%u\n",
                VGPU_NODE_MAX_RESOURCES);
        return -VGPU_ENOSPC;
    }
    uint32_t gem = 0;
    for (uint32_t attempt = 0; attempt < VGPU_NODE_MAX_RESOURCES * 2U;
         ++attempt) {
        uint32_t candidate = file->next_gem_handle++;
        if (!candidate) continue;
        if (!vgpu_node_find_resource(file, candidate)) {
            gem = candidate;
            break;
        }
    }
    if (!gem) return -VGPU_ENOSPC;

    memobj_t *backing = memobj_create_from_broker(virtgpu_node.quota, pages);
    if (!backing) {
        kprintf("vgpu-node: backing allocation fail pages=%lu\n", pages);
        return -VGPU_ENOMEM;
    }
    memobj_t *descriptor_mo = 0;
    int descriptor_cap = -1;
    int backing_cap = -1;
    uint64_t resource_ref = 0;
    uint32_t host_id = 0;
    int rc = vgpu_node_temp_object(thread, CAP_READ | CAP_GRANT,
                                   &descriptor_mo, &descriptor_cap);
    if (rc != 0) goto failure;
    os_gpu_3d_resource_create_t descriptor;
    memset(&descriptor, 0, sizeof(descriptor));
    descriptor.size = (uint32_t)sizeof(descriptor);
    descriptor.version = OS_GPU_3D_DESCRIPTOR_VERSION;
    descriptor.target = create.target;
    descriptor.format = create.format;
    descriptor.bind = create.bind;
    descriptor.width = create.width;
    descriptor.height = create.height;
    descriptor.depth = create.depth;
    descriptor.array_size = create.array_size;
    descriptor.last_level = create.last_level;
    descriptor.nr_samples = create.nr_samples;
    descriptor.flags = create.flags;
    descriptor.size_bytes = create.size;
    descriptor.stride = create.stride;
    if (!os_gpu_3d_resource_create_descriptor_valid(
            &descriptor, (uint32_t)sizeof(descriptor))) {
        rc = -VGPU_EINVAL;
        goto failure;
    }
    uint8_t *descriptor_bytes = (uint8_t *)pmm_phys_to_virt(
        descriptor_mo->phys);
    for (uint32_t i = 0; i < sizeof(descriptor); ++i)
        descriptor_bytes[i] = ((const uint8_t *)&descriptor)[i];
    ipc_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.label = OS_GPU_3D_RESOURCE_CREATE_REQUEST_LABEL;
    msg.data[0] = ((uint64_t)OS_GPU_3D_DESCRIPTOR_VERSION << 32) |
                  OS_GPU_3D_RESOURCE_CREATE_DESCRIPTOR_BYTES;
    msg.cap_handle = descriptor_cap;
    msg.cap_rights = CAP_READ;
    msg.cap_flags = IPC_CAP_PRESENT;
    rc = vgpu_node_gpu_call(&msg);
    if (rc == 0) {
        if (msg.label != OS_GPU_3D_RESOURCE_CREATE_REPLY_LABEL ||
            os_gpu_3d_status_version(msg.data[0]) != OS_GPU_3D_ABI_VERSION) {
            rc = -VGPU_EIO;
        } else {
            rc = vgpu_node_status_errno(
                os_gpu_3d_status_value(msg.data[0]));
            if (rc == 0) resource_ref = msg.data[1];
            if (rc == 0 && !resource_ref) rc = -VGPU_EIO;
        }
    }
    (void)cap_revoke(thread, descriptor_cap, CAP_READ | CAP_GRANT);
    descriptor_cap = -1;
    memobj_release(descriptor_mo);
    descriptor_mo = 0;
    if (rc != 0) goto failure;

    backing_cap = cap_install(thread, OBJ_MEMOBJ, backing,
                              CAP_READ | CAP_WRITE | CAP_GRANT);
    if (backing_cap < 0) {
        rc = -VGPU_ENOMEM;
        goto failure_with_resource;
    }
    memset(&msg, 0, sizeof(msg));
    msg.label = OS_GPU_3D_RESOURCE_ATTACH_REQUEST_LABEL;
    msg.data[0] = resource_ref;
    msg.cap_handle = backing_cap;
    msg.cap_rights = CAP_READ | CAP_WRITE;
    msg.cap_flags = IPC_CAP_PRESENT;
    rc = vgpu_node_gpu_call(&msg);
    if (rc == 0) {
        if (msg.label != OS_GPU_3D_RESOURCE_ATTACH_REPLY_LABEL ||
            os_gpu_3d_status_version(msg.data[0]) != OS_GPU_3D_ABI_VERSION) {
            rc = -VGPU_EIO;
        } else {
            rc = vgpu_node_status_errno(
                os_gpu_3d_status_value(msg.data[0]));
        }
    }
    if (rc != 0) goto failure_after_attach;

    os_gpu_3d_resource_info_t info;
    memset(&info, 0, sizeof(info));
    rc = vgpu_node_resource_info_call(thread, resource_ref, &info);
    if (rc != 0) goto failure_after_attach;
    host_id = info.resource_handle;
    if (!host_id) {
        rc = -VGPU_EIO;
        goto failure_after_attach;
    }

    vgpu_node_resource_t *entry = &file->resources[slot];
    memset(entry, 0, sizeof(*entry));
    entry->in_use = 1U;
    entry->gem_handle = gem;
    entry->host_id = host_id;
    entry->size = create.size;
    entry->stride = create.stride;
    entry->resource_ref = resource_ref;
    entry->backing = backing;
    entry->backing_thread = thread;
    entry->backing_cap = backing_cap;
    create.bo_handle = gem;
    create.res_handle = host_id;
    if (os_linux_copy_to_user(thread, argument, &create,
                              sizeof(create)) != 0) {
        memset(entry, 0, sizeof(*entry));
        rc = -VGPU_EFAULT;
        goto failure_after_attach;
    }
    return 0;

failure_after_attach:
    if (resource_ref)
        (void)vgpu_node_send_resource_destroy(thread, resource_ref);
    if (backing_cap >= 0)
        (void)cap_revoke(thread, backing_cap,
                         CAP_READ | CAP_WRITE | CAP_GRANT);
    backing_cap = -1;
    goto failure;
failure_with_resource:
    if (resource_ref)
        (void)vgpu_node_send_resource_destroy(thread, resource_ref);
failure:
    if (descriptor_cap >= 0)
        (void)cap_revoke(thread, descriptor_cap, CAP_READ | CAP_GRANT);
    if (descriptor_mo) memobj_release(descriptor_mo);
    if (backing_cap >= 0)
        (void)cap_revoke(thread, backing_cap,
                         CAP_READ | CAP_WRITE | CAP_GRANT);
    if (backing) memobj_release(backing);
    return rc;
}

static int vgpu_node_ioctl_resource_info(virtgpu_node_file_t *file,
                                         thread_t *thread,
                                         uint64_t argument) {
    os_drm_virtgpu_resource_info_t info;
    if (os_linux_copy_from_user(thread, argument, &info, sizeof(info)) != 0)
        return -VGPU_EFAULT;
    vgpu_node_resource_t *entry =
        vgpu_node_find_resource(file, info.bo_handle);
    if (!entry) return -VGPU_ENOENT;
    info.res_handle = entry->host_id;
    info.size = entry->size;
    info.blob_mem = 0;
    if (os_linux_copy_to_user(thread, argument, &info, sizeof(info)) != 0)
        return -VGPU_EFAULT;
    return 0;
}

static int vgpu_node_ioctl_map(virtgpu_node_file_t *file, thread_t *thread,
                               uint64_t argument) {
    os_drm_virtgpu_map_t map;
    if (os_linux_copy_from_user(thread, argument, &map, sizeof(map)) != 0)
        return -VGPU_EFAULT;
    vgpu_node_resource_t *entry =
        vgpu_node_find_resource(file, map.handle);
    if (!entry) return -VGPU_ENOENT;
    map.offset = ((uint64_t)entry->gem_handle) << 12;
    map.pad = 0;
    if (os_linux_copy_to_user(thread, argument, &map, sizeof(map)) != 0)
        return -VGPU_EFAULT;
    return 0;
}

static int vgpu_node_ioctl_gem_close(virtgpu_node_file_t *file,
                                     thread_t *thread, uint64_t argument) {
    os_drm_gem_close_t close;
    if (os_linux_copy_from_user(thread, argument, &close,
                                sizeof(close)) != 0)
        return -VGPU_EFAULT;
    vgpu_node_resource_t *entry =
        vgpu_node_find_resource(file, close.handle);
    if (!entry) return -VGPU_EINVAL;
    uint64_t resource_ref = entry->resource_ref;
    memobj_t *backing = entry->backing;
    memset(entry, 0, sizeof(*entry));
    if (resource_ref)
        (void)vgpu_node_send_resource_destroy(thread, resource_ref);
    /* The source backing capability remains in the creating thread so the
     * provider's retained DMA authority stays valid until group teardown. */
    if (backing) memobj_release(backing);
    return 0;
}

#define VGPU_NODE_MAX_CONTEXT_PARAMS 16U

static int vgpu_node_ioctl_context_init(virtgpu_node_file_t *file,
                                        thread_t *thread, uint64_t argument) {
    os_drm_virtgpu_context_init_t init;
    if (os_linux_copy_from_user(thread, argument, &init, sizeof(init)) != 0)
        return -VGPU_EFAULT;
    if (!init.num_params || init.num_params > VGPU_NODE_MAX_CONTEXT_PARAMS ||
        !init.ctx_set_params)
        return -VGPU_EINVAL;
    if (file->context_ref) return -VGPU_EEXIST;
    uint32_t capset_id = 0;
    for (uint32_t i = 0; i < init.num_params; ++i) {
        uint64_t address = init.ctx_set_params +
            (uint64_t)i * (uint64_t)sizeof(os_drm_virtgpu_context_set_param_t);
        if (address < init.ctx_set_params) return -VGPU_EFAULT;
        os_drm_virtgpu_context_set_param_t param;
        if (os_linux_copy_from_user(thread, address, &param,
                                    sizeof(param)) != 0)
            return -VGPU_EFAULT;
        switch (param.param) {
        case OS_DRM_VIRTGPU_CONTEXT_PARAM_CAPSET_ID:
            if (param.value > UINT32_MAX) return -VGPU_EINVAL;
            capset_id = (uint32_t)param.value;
            break;
        case OS_DRM_VIRTGPU_CONTEXT_PARAM_NUM_RINGS:
            if (param.value != 1U) return -VGPU_EINVAL;
            break;
        case OS_DRM_VIRTGPU_CONTEXT_PARAM_POLL_RINGS_MASK:
            if (param.value != 0U) return -VGPU_EINVAL;
            break;
        case OS_DRM_VIRTGPU_CONTEXT_PARAM_DEBUG_NAME:
            break;
        default:
            return -VGPU_EINVAL;
        }
    }
    if (!capset_id) return -VGPU_EINVAL;
    uint32_t version = 0;
    int rc = vgpu_node_capset_lookup(capset_id, 0, &version, 0);
    if (rc != 0) return rc;
    ipc_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.label = OS_GPU_3D_CONTEXT_CREATE_REQUEST_LABEL;
    msg.data[0] = os_gpu_3d_pack_capset_ref(capset_id, version);
    rc = vgpu_node_gpu_call(&msg);
    if (rc == 0) {
        if (msg.label != OS_GPU_3D_CONTEXT_CREATE_REPLY_LABEL ||
            os_gpu_3d_status_version(msg.data[0]) != OS_GPU_3D_ABI_VERSION) {
            rc = -VGPU_EIO;
        } else {
            rc = vgpu_node_status_errno(
                os_gpu_3d_status_value(msg.data[0]));
            if (rc == 0) {
                if (!msg.data[1]) rc = -VGPU_EIO;
                else file->context_ref = msg.data[1];
            }
        }
    }
    return rc;
}

static int vgpu_node_ioctl_execbuffer(virtgpu_node_file_t *file,
                                      thread_t *thread, uint64_t argument) {
    os_drm_virtgpu_execbuffer_t eb;
    if (os_linux_copy_from_user(thread, argument, &eb, sizeof(eb)) != 0)
        return -VGPU_EFAULT;
    if (!file->context_ref || eb.flags || eb.fence_fd != -1 ||
        eb.ring_idx || eb.syncobj_stride || eb.num_in_syncobjs ||
        eb.num_out_syncobjs || eb.in_syncobjs || eb.out_syncobjs)
        return -VGPU_EINVAL;
    if (!eb.command || !eb.size ||
        eb.size > OS_GPU_3D_MAX_COMMAND_BYTES || (eb.size & 3U) ||
        eb.num_bo_handles > OS_GPU_3D_MAX_RESOURCES ||
        (eb.num_bo_handles && !eb.bo_handles))
        return -VGPU_EINVAL;
    uint32_t handles[OS_GPU_3D_MAX_RESOURCES];
    for (uint32_t i = 0; i < OS_GPU_3D_MAX_RESOURCES; ++i) handles[i] = 0U;
    if (eb.num_bo_handles &&
        os_linux_copy_from_user(thread, eb.bo_handles, handles,
                                (uint64_t)eb.num_bo_handles * sizeof(uint32_t))
            != 0)
        return -VGPU_EFAULT;
    for (uint32_t i = 0; i < eb.num_bo_handles; ++i) {
        vgpu_node_resource_t *entry =
            vgpu_node_find_resource(file, handles[i]);
        if (!entry) return -VGPU_ENOENT;
        handles[i] = os_gpu_3d_object_ref_handle(entry->resource_ref);
    }
    os_gpu_3d_execbuffer_header_t header;
    memset(&header, 0, sizeof(header));
    header.size = (uint32_t)sizeof(header);
    header.version = OS_GPU_3D_DESCRIPTOR_VERSION;
    header.resource_count = eb.num_bo_handles;
    header.command_offset = (uint32_t)((sizeof(header) +
        (uint64_t)eb.num_bo_handles * sizeof(uint32_t) + 7U) & ~7ULL);
    header.command_length = eb.size;
    uint64_t total = (uint64_t)header.command_offset + eb.size;
    if (total > (uint64_t)OS_GPU_3D_MAX_COMMAND_BYTES + 512U)
        return -VGPU_EINVAL;
    uint64_t pages = (total + 4095U) / 4096U;
    memobj_t *mo = 0;
    int cap = -1;
    int rc = vgpu_node_temp_object_pages(thread, pages,
                                         CAP_READ | CAP_GRANT, &mo, &cap);
    if (rc != 0) return rc;
    uint8_t *buffer = (uint8_t *)pmm_phys_to_virt(mo->phys);
    for (uint32_t i = 0; i < total; ++i) buffer[i] = 0U;
    for (uint32_t i = 0; i < sizeof(header); ++i)
        buffer[i] = ((const uint8_t *)&header)[i];
    for (uint32_t i = 0; i < eb.num_bo_handles; ++i) {
        uint32_t offset = (uint32_t)sizeof(header) + i * 4U;
        buffer[offset] = (uint8_t)handles[i];
        buffer[offset + 1U] = (uint8_t)(handles[i] >> 8);
        buffer[offset + 2U] = (uint8_t)(handles[i] >> 16);
        buffer[offset + 3U] = (uint8_t)(handles[i] >> 24);
    }
    if (os_linux_copy_from_user(thread, eb.command,
                                buffer + header.command_offset,
                                eb.size) != 0) {
        (void)cap_revoke(thread, cap, CAP_READ | CAP_GRANT);
        memobj_release(mo);
        return -VGPU_EFAULT;
    }
    ipc_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.label = OS_GPU_3D_EXECBUFFER_REQUEST_LABEL;
    msg.data[0] = file->context_ref;
    msg.data[1] = total;
    msg.cap_handle = cap;
    msg.cap_rights = CAP_READ;
    msg.cap_flags = IPC_CAP_PRESENT;
    rc = vgpu_node_gpu_call(&msg);
    if (rc == 0) {
        if (msg.label != OS_GPU_3D_EXECBUFFER_REPLY_LABEL ||
            os_gpu_3d_status_version(msg.data[0]) != OS_GPU_3D_ABI_VERSION) {
            rc = -VGPU_EIO;
        } else {
            rc = vgpu_node_status_errno(
                os_gpu_3d_status_value(msg.data[0]));
        }
    }
    (void)cap_revoke(thread, cap, CAP_READ | CAP_GRANT);
    memobj_release(mo);
    return rc;
}

static int vgpu_node_ioctl_transfer(virtgpu_node_file_t *file,
                                    thread_t *thread, uint64_t argument,
                                    int from_host) {
    os_drm_virtgpu_3d_transfer_to_host_t request;
    if (os_linux_copy_from_user(thread, argument, &request,
                                sizeof(request)) != 0)
        return -VGPU_EFAULT;
    vgpu_node_resource_t *entry =
        vgpu_node_find_resource(file, request.bo_handle);
    if (!entry) return -VGPU_ENOENT;
    os_gpu_3d_transfer_t transfer;
    memset(&transfer, 0, sizeof(transfer));
    transfer.size = (uint32_t)sizeof(transfer);
    transfer.version = OS_GPU_3D_DESCRIPTOR_VERSION;
    transfer.x = request.box.x;
    transfer.y = request.box.y;
    transfer.z = request.box.z;
    transfer.w = request.box.w;
    transfer.h = request.box.h;
    transfer.d = request.box.d;
    transfer.level = request.level;
    transfer.offset = request.offset;
    transfer.stride = request.stride;
    transfer.layer_stride = request.layer_stride;
    if (!os_gpu_3d_transfer_valid(&transfer, (uint32_t)sizeof(transfer)))
        return -VGPU_EINVAL;
    memobj_t *mo = 0;
    int cap = -1;
    int rc = vgpu_node_temp_object(thread, CAP_READ | CAP_GRANT, &mo, &cap);
    if (rc != 0) return rc;
    uint8_t *buffer = (uint8_t *)pmm_phys_to_virt(mo->phys);
    for (uint32_t i = 0; i < sizeof(transfer); ++i)
        buffer[i] = ((const uint8_t *)&transfer)[i];
    ipc_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.label = from_host ? OS_GPU_3D_TRANSFER_FROM_HOST_REQUEST_LABEL
                          : OS_GPU_3D_TRANSFER_TO_HOST_REQUEST_LABEL;
    msg.data[0] = entry->resource_ref;
    msg.cap_handle = cap;
    msg.cap_rights = CAP_READ;
    msg.cap_flags = IPC_CAP_PRESENT;
    rc = vgpu_node_gpu_call(&msg);
    if (rc == 0) {
        const uint64_t expected = from_host
            ? OS_GPU_3D_TRANSFER_FROM_HOST_REPLY_LABEL
            : OS_GPU_3D_TRANSFER_TO_HOST_REPLY_LABEL;
        if (msg.label != expected ||
            os_gpu_3d_status_version(msg.data[0]) != OS_GPU_3D_ABI_VERSION) {
            rc = -VGPU_EIO;
        } else {
            rc = vgpu_node_status_errno(
                os_gpu_3d_status_value(msg.data[0]));
        }
    }
    (void)cap_revoke(thread, cap, CAP_READ | CAP_GRANT);
    memobj_release(mo);
    return rc;
}

static int vgpu_node_ioctl_wait(virtgpu_node_file_t *file, thread_t *thread,
                                uint64_t argument) {
    os_drm_virtgpu_3d_wait_t wait;
    if (os_linux_copy_from_user(thread, argument, &wait, sizeof(wait)) != 0)
        return -VGPU_EFAULT;
    if (wait.flags & ~OS_DRM_VIRTGPU_WAIT_NOWAIT) return -VGPU_EINVAL;
    if (!vgpu_node_find_resource(file, wait.handle)) return -VGPU_ENOENT;
    return 0;
}

static int vgpu_node_ioctl_prime_handle_to_fd(virtgpu_node_file_t *file,
                                              thread_t *thread,
                                              uint64_t argument) {
    os_drm_prime_handle_t prime;
    if (os_linux_copy_from_user(thread, argument, &prime,
                                sizeof(prime)) != 0)
        return -VGPU_EFAULT;
    if (prime.flags & ~(OS_DRM_PRIME_RDWR | OS_DRM_PRIME_CLOEXEC))
        return -VGPU_EINVAL;
    vgpu_node_resource_t *entry =
        vgpu_node_find_resource(file, prime.handle);
    if (!entry || !entry->backing) return -VGPU_ENOENT;
    uint64_t size = entry->backing->pages * 4096ULL;
    vfs_file_t *dmabuf = NULL;
    if (vfs_create_dmabuf_memobj(entry->backing, 0, size, &dmabuf) != 0)
        return -VGPU_ENOMEM;
    int fd = linux_install_vfs_file(
        thread, dmabuf, (prime.flags & OS_DRM_PRIME_RDWR) ? 2 : 0,
        (prime.flags & OS_DRM_PRIME_CLOEXEC) != 0);
    if (fd < 0) return fd;
    prime.fd = fd;
    if (os_linux_copy_to_user(thread, argument, &prime,
                              sizeof(prime)) != 0) {
        (void)linux_uninstall_vfs_file(thread, fd);
        return -VGPU_EFAULT;
    }
    return 0;
}

static int vgpu_node_shared_pages(void *private_file, uint64_t offset,
                                  uint64_t pages, uint64_t *physical_pages) {
    virtgpu_node_file_t *file = private_file;
    if (!file || !physical_pages || !pages || !virtgpu_node.quota ||
        (offset & 4095U))
        return -1;
    uint64_t handle = offset >> 12;
    if (!handle || handle > UINT32_MAX) return -1;
    vgpu_node_resource_t *entry =
        vgpu_node_find_resource(file, (uint32_t)handle);
    if (!entry || !entry->backing) return -1;
    uint64_t resource_pages =
        ((uint64_t)entry->size + 4095U) / 4096U;
    if (offset != (((uint64_t)entry->gem_handle) << 12) ||
        pages > resource_pages)
        return -1;
    for (uint64_t i = 0; i < pages; ++i)
        physical_pages[i] = entry->backing->phys + i * 4096U;
    return 0;
}

static int vgpu_node_ioctl(void *private_file, void *context,
                           uint64_t request, uint64_t argument) {
    virtgpu_node_file_t *file = private_file;
    thread_t *thread = context;
    if (!file || !thread || !thread->linux_process) return -VGPU_EFAULT;
    switch (request) {
    case OS_DRM_IOCTL_VERSION:
        return vgpu_node_ioctl_version(thread, argument);
    case OS_DRM_IOCTL_VIRTGPU_GETPARAM:
        return vgpu_node_ioctl_getparam(thread, argument);
    case OS_DRM_IOCTL_VIRTGPU_GET_CAPS:
        return vgpu_node_ioctl_getcaps(thread, argument);
    case OS_DRM_IOCTL_VIRTGPU_RESOURCE_CREATE:
        return vgpu_node_ioctl_resource_create(file, thread, argument);
    case OS_DRM_IOCTL_VIRTGPU_RESOURCE_INFO:
        return vgpu_node_ioctl_resource_info(file, thread, argument);
    case OS_DRM_IOCTL_VIRTGPU_MAP:
        return vgpu_node_ioctl_map(file, thread, argument);
    case OS_DRM_IOCTL_GEM_CLOSE:
        return vgpu_node_ioctl_gem_close(file, thread, argument);
    case OS_DRM_IOCTL_VIRTGPU_CONTEXT_INIT:
        return vgpu_node_ioctl_context_init(file, thread, argument);
    case OS_DRM_IOCTL_VIRTGPU_EXECBUFFER:
        return vgpu_node_ioctl_execbuffer(file, thread, argument);
    case OS_DRM_IOCTL_VIRTGPU_TRANSFER_TO_HOST:
        return vgpu_node_ioctl_transfer(file, thread, argument, 0);
    case OS_DRM_IOCTL_VIRTGPU_TRANSFER_FROM_HOST:
        return vgpu_node_ioctl_transfer(file, thread, argument, 1);
    case OS_DRM_IOCTL_VIRTGPU_WAIT:
        return vgpu_node_ioctl_wait(file, thread, argument);
    case OS_DRM_IOCTL_PRIME_HANDLE_TO_FD:
        return vgpu_node_ioctl_prime_handle_to_fd(file, thread, argument);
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
    .opendir = vgpu_node_opendir,
    .readdir = vgpu_node_readdir,
    .closedir = vgpu_node_closedir,
    .fstat = vgpu_node_fstat,
    .ioctl = vgpu_node_ioctl,
    .shared_pages = vgpu_node_shared_pages,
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
