#include <stdint.h>

#include "app_manager.h"
#include "process_metrics.h"
#include "boot.h"
#include "drivers/manager.h"
#include "kprintf.h"
#include "mm/kmalloc.h"
#include "mm/pmm.h"
#include "mm/vmm.h"
#include "obj/cap.h"
#include "obj/memobj.h"
#include "rng.h"
#include "sched/sched.h"
#include "storage/vfs.h"
#include "syscall/syscall.h"
#include "string.h"
#include "../include/abi/app_manager.h"
#include "../include/abi/os_app_catalog.h"
#include "../include/abi/desktop_session.h"
#include "../include/abi/linux_ipc.h"
#include "../include/abi/usb_printer.h"
#include "../include/abi/usb_host.h"

/* One live manager record per possible user thread group. The scheduler is
 * still the final authority and may reject launches sooner when other user
 * threads consume its bounded table. */
#define APP_MANAGER_INSTANCE_LIMIT THREAD_USER_TABLE_LIMIT
#define APP_MANAGER_COMPLETED_LIMIT 64U
#define APP_MANAGER_INSTALLED_LIMIT OS_APP_MANAGER_INSTALLED_LIMIT
#define APP_MANAGER_INTERNAL_GROUP_EXIT_LABEL 0x4F53415050455831ULL
#define APP_MANAGER_INSTALL_ROOT "/data/system/apps"
#define APP_MANAGER_INSTALL_STAGING_ROOT "/data/system/apps/.staging"
#define APP_MANAGER_INSTALL_RECEIPT "receipt.v1"
#define APP_MANAGER_INSTALL_ELF "app.elf"
#define APP_MANAGER_INSTALL_RECORD_MAGIC 0x3152564e4953414fULL
#define APP_MANAGER_INSTALL_RECORD_VERSION 1U
#define APP_MANAGER_INSTALL_TRUST_USER_APPROVED 1U

typedef struct {
    uint64_t instance_id;
    uint64_t process_group_id;
    uint64_t app_entry_id;
} app_manager_instance_t;

typedef struct {
    uint64_t instance_id;
    uint64_t app_entry_id;
    int32_t exit_status;
    uint8_t exit_status_valid;
} app_manager_completed_instance_t;

typedef struct {
    uint64_t magic;
    uint32_t version;
    uint32_t record_size;
    uint64_t entry_id;
    uint64_t elf_size;
    uint8_t elf_sha256[32];
    char application_id[129];
    char display_name[129];
    uint8_t trust_class;
    uint8_t reserved[7];
    uint8_t record_sha256[32];
} app_manager_install_record_t;

typedef struct {
    uint8_t active;
    char application_id[129];
    char display_name[129];
    char image_path[256];
    char execfn[256];
    char thread_name[64];
    uint64_t elf_size;
    uint8_t elf_sha256[32];
    os_builtin_app_entry_v1_t entry;
} app_manager_installed_app_t;

typedef struct {
    uint64_t next_instance_id;
    int server_endpoint_handle;
    endpoint_t *server_endpoint;
    endpoint_t *driver_control_endpoint;
    endpoint_t *desktop_session_endpoint;
    endpoint_t *printer_service_endpoint;
    app_manager_instance_t instances[APP_MANAGER_INSTANCE_LIMIT];
    app_manager_completed_instance_t completed[APP_MANAGER_COMPLETED_LIMIT];
    app_manager_installed_app_t installed[APP_MANAGER_INSTALLED_LIMIT];
    uint64_t desktop_launcher_group_id;
    uint32_t installed_catalog_generation;
    uint32_t completed_cursor;
    uint8_t exit_wakeup_pending;
    /* Monotonic generation of live instance-table membership; written only
     * while holding the scheduler lock. */
    uint64_t instance_generation;
} app_manager_state_t;

/* Request caps are copied descendants of sender-held capabilities. All
 * user-visible capability mutation (cap_revoke/cap_transfer/thread exit) is
 * serialized by sched_lock, including the endpoint waiter hooks. Resolve and
 * retain the MemoryObject while that lock excludes a parent revoke; the
 * retained reference then keeps the object and its frames alive while the
 * server drops sched_lock for VFS, ELF loading, and IPC. Package installation
 * additionally takes a read-only content lease that refuses existing writable
 * CPU/DMA mappings and blocks new ones while the package is validated/written. */
typedef struct {
    memobj_t *object;
    uint64_t phys;
    uint64_t pages;
    uint8_t external_pages;
    uint8_t readonly_snapshot;
    uint32_t writable_mappings;
    uint32_t dma_mappings;
} app_manager_memobj_snapshot_t;

static int app_manager_memobj_snapshot(thread_t *manager, int handle,
                                       uint8_t required_rights,
                                       int readonly_contents,
                                       app_manager_memobj_snapshot_t *out) {
    if (!manager || !out || handle < 0) return -1;
    memset(out, 0, sizeof(*out));
    sched_lock();
    memobj_t *object = cap_resolve_rights(
        manager, handle, OBJ_MEMOBJ, required_rights);
    int result = -1;
    if (object) {
        memobj_retain(object);
        out->object = object;
        if (!readonly_contents ||
            memobj_readonly_snapshot_acquire(object) == 0) {
            out->readonly_snapshot = (uint8_t)(readonly_contents != 0);
            out->phys = object->phys;
            out->pages = object->pages;
            out->external_pages = object->external_pages;
            out->writable_mappings = object->writable_mappings;
            out->dma_mappings = object->dma_mappings;
            result = 0;
        }
    }
    sched_unlock();
    return result;
}

static void app_manager_memobj_snapshot_release(
    app_manager_memobj_snapshot_t *snapshot) {
    if (!snapshot) return;
    memobj_t *object = snapshot->object;
    if (object && snapshot->readonly_snapshot)
        memobj_readonly_snapshot_release(object);
    snapshot->object = NULL;
    snapshot->readonly_snapshot = 0;
    if (object) memobj_release(object);
}

/* Endpoint capability hooks mutate scheduler wait/caller lists, so a revoke
 * must be serialized with blocking and wakeup via the scheduler lock. */
static void app_manager_revoke_cap(thread_t *owner, int handle,
                                   uint8_t rights) {
    if (!owner || handle < 0) return;
    sched_lock();
    (void)cap_revoke(owner, handle, rights);
    sched_unlock();
}

_Static_assert(sizeof(app_manager_install_record_t) == 368,
               "installed app receipt layout changed");

static int app_manager_terminate_app_instances(
    app_manager_state_t *state, uint64_t app_entry_id);

static app_manager_state_t g_app_manager;

void app_manager_notify_group_exit_locked(uint64_t group_id) {
    if (!group_id || !g_app_manager.server_endpoint ||
        g_app_manager.exit_wakeup_pending)
        return;
    int tracked = 0;
    for (uint32_t i = 0; i < APP_MANAGER_INSTANCE_LIMIT; ++i)
        if (g_app_manager.instances[i].process_group_id == group_id) {
            tracked = 1;
            break;
        }
    if (!tracked) return;

    ipc_msg_t event = {0};
    event.label = APP_MANAGER_INTERNAL_GROUP_EXIT_LABEL;
    event.cap_handle = -1;
    g_app_manager.exit_wakeup_pending = 1U;
    /* Keep the pending bit if the endpoint queue is full. A full async queue
     * already has messages which will wake the server; it checks this bit
     * before handling each one. */
    (void)endpoint_notify_locked(g_app_manager.server_endpoint, &event);
}

#define OS_APP_CATALOG_ENTRY(id_value, app_id_value, display_name_value, \
                             module_tag_value, image_path_value, \
                             execfn_value, \
                             thread_name_value, runtime_value, caps_value, \
                             actions_value, action_count_value, \
                             data_types_value, data_type_count_value, \
                             permissions_value, permission_count_value) \
    { (id_value), (app_id_value), (display_name_value), (module_tag_value), \
      (image_path_value), (execfn_value), (thread_name_value), \
      (runtime_value), (caps_value), (actions_value), \
      (action_count_value), (data_types_value), (data_type_count_value), \
      (permissions_value), (permission_count_value) },
static const os_builtin_app_entry_v1_t g_builtin_apps[] = {
    OS_BUILTIN_APP_CATALOG_V1(OS_APP_CATALOG_ENTRY)
};
static const os_builtin_app_entry_v1_t g_builtin_services[] = {
    OS_BUILTIN_SERVICE_CATALOG_V1(OS_APP_CATALOG_ENTRY)
};
#undef OS_APP_CATALOG_ENTRY

#define OS_BUILTIN_APP_COUNT \
    (sizeof(g_builtin_apps) / sizeof(g_builtin_apps[0]))
#define OS_BUILTIN_SERVICE_COUNT \
    (sizeof(g_builtin_services) / sizeof(g_builtin_services[0]))

#define OS_APP_LAUNCH_POLICY_ENTRY(id_value, argv_value, argc_value, \
                                   envp_value, envc_value, read_value, \
                                   read_count_value, exec_value, \
                                   exec_count_value, write_value, \
                                   write_count_value) \
    { (id_value), (argv_value), (argc_value), (envp_value), (envc_value), \
      (read_value), (read_count_value), (exec_value), (exec_count_value), \
      (write_value), (write_count_value) },
static const os_builtin_app_launch_policy_v1_t g_builtin_launch_policies[] = {
    {0, NULL, 0U, NULL, 0U, NULL, 0U, NULL, 0U, NULL, 0U},
    OS_BUILTIN_APP_LAUNCH_POLICY_CATALOG_V1(OS_APP_LAUNCH_POLICY_ENTRY)
};
#undef OS_APP_LAUNCH_POLICY_ENTRY

#define OS_APP_LAUNCH_ARGV_CAPACITY 64U

static const os_builtin_app_launch_policy_v1_t *
app_manager_find_launch_policy(const os_builtin_app_entry_v1_t *app) {
    if (!app || !app->module_tag ||
        app->runtime != OS_APP_RUNTIME_LINUX_ELF)
        return NULL;
    const os_builtin_app_launch_policy_v1_t *found = NULL;
    for (uint32_t i = 0;
         i < sizeof(g_builtin_launch_policies) /
                 sizeof(g_builtin_launch_policies[0]);
         ++i) {
        const os_builtin_app_launch_policy_v1_t *policy =
            &g_builtin_launch_policies[i];
        if (policy->entry_id != app->entry_id) continue;
        if (found) return NULL;
        found = policy;
    }
    return found;
}

static int app_manager_policy_string_length(const char *value,
                                            size_t *length_out) {
    if (!value || !length_out) return -1;
    size_t length = 0;
    while (length < OS_APP_LAUNCH_STRING_MAX && value[length]) ++length;
    if (!length || length >= OS_APP_LAUNCH_STRING_MAX) return -1;
    *length_out = length;
    return 0;
}

static int app_manager_environment_item_valid(const char *value,
                                              size_t *length_out,
                                              size_t *name_length_out) {
    size_t length = 0;
    if (app_manager_policy_string_length(value, &length) != 0) return -1;
    size_t name_length = 0;
    while (name_length < length && value[name_length] != '=') ++name_length;
    if (!name_length || name_length == length ||
        !((value[0] >= 'A' && value[0] <= 'Z') ||
          (value[0] >= 'a' && value[0] <= 'z') || value[0] == '_'))
        return -1;
    for (size_t i = 1; i < name_length; ++i)
        if (!((value[i] >= 'A' && value[i] <= 'Z') ||
              (value[i] >= 'a' && value[i] <= 'z') ||
              (value[i] >= '0' && value[i] <= '9') || value[i] == '_'))
            return -1;
    *length_out = length;
    *name_length_out = name_length;
    return 0;
}

static int app_manager_launch_policy_valid(
    const os_builtin_app_launch_policy_v1_t *policy) {
    if (!policy || policy->extra_argc > OS_APP_LAUNCH_ARG_COUNT_MAX ||
        policy->extra_envc > OS_APP_LAUNCH_ENV_COUNT_MAX ||
        policy->read_root_count > OS_APP_LAUNCH_VFS_ROOT_COUNT_MAX ||
        policy->exec_root_count > OS_APP_LAUNCH_VFS_ROOT_COUNT_MAX ||
        policy->write_root_count > OS_APP_LAUNCH_VFS_ROOT_COUNT_MAX ||
        (policy->extra_argc && !policy->extra_argv) ||
        (policy->extra_envc && !policy->extra_envp) ||
        (policy->read_root_count && !policy->read_roots) ||
        (policy->exec_root_count && !policy->exec_roots) ||
        (policy->write_root_count && !policy->write_roots))
        return 0;

    size_t total_bytes = 0;
    for (uint32_t i = 0; i < policy->extra_argc; ++i) {
        size_t length = 0;
        if (app_manager_policy_string_length(policy->extra_argv[i],
                                             &length) != 0 ||
            length + 1U > OS_APP_LAUNCH_TOTAL_BYTES_MAX - total_bytes)
            return 0;
        total_bytes += length + 1U;
    }
    const char *environment_names[OS_APP_LAUNCH_ENV_COUNT_MAX] = {0};
    size_t environment_name_lengths[OS_APP_LAUNCH_ENV_COUNT_MAX] = {0};
    for (uint32_t i = 0; i < policy->extra_envc; ++i) {
        size_t length = 0, name_length = 0;
        if (app_manager_environment_item_valid(
                policy->extra_envp[i], &length, &name_length) != 0 ||
            length + 1U > OS_APP_LAUNCH_TOTAL_BYTES_MAX - total_bytes)
            return 0;
        for (uint32_t j = 0; j < i; ++j)
            if (environment_name_lengths[j] == name_length &&
                memcmp(environment_names[j], policy->extra_envp[i],
                       name_length) == 0)
                return 0;
        environment_names[i] = policy->extra_envp[i];
        environment_name_lengths[i] = name_length;
        total_bytes += length + 1U;
    }
    return 1;
}

static int app_manager_read_verified_vfs_image(
    const char *path, const char *trusted_image, uint64_t trusted_size,
    void **image_out) {
    if (!path || !trusted_image || !trusted_size || !image_out ||
        trusted_size > VFS_MEMFD_MAX_SIZE || trusted_size > SIZE_MAX)
        return -1;
    *image_out = NULL;
    if (syscall_vfs_lock_acquire_kernel() != 0) return -1;

    vfs_file_t *file = NULL;
    vfs_node_info_t info;
    void *image = NULL;
    int failed = vfs_open(path, VFS_OPEN_READ, &file) != 0 || !file;
    if (!failed && (vfs_fstat(file, &info) != 0 ||
                    (info.flags & (VFS_NODE_DIRECTORY |
                                   VFS_NODE_CHARACTER)) != 0 ||
                    info.size != trusted_size))
        failed = 1;
    if (!failed) {
        image = kmalloc((size_t)trusted_size);
        if (!image) failed = 1;
    }
    uint64_t offset = 0;
    while (!failed && offset < trusted_size) {
        size_t amount = (size_t)(trusted_size - offset);
        if (amount > 4096U) amount = 4096U;
        size_t received = 0;
        if (vfs_read(file, (uint8_t *)image + (size_t)offset,
                     amount, &received) != 0 || received != amount) {
            failed = 1;
            break;
        }
        offset += received;
    }
    if (file && vfs_close(file) != 0) failed = 1;
    syscall_vfs_lock_release_kernel();

    if (!failed && memcmp(image, trusted_image, (size_t)trusted_size) != 0)
        failed = 1;
    if (failed) {
        if (image) kfree(image);
        return -1;
    }
    *image_out = image;
    return 0;
}

static void app_manager_abort_process(thread_t *process) {
    if (!process) return;
    uint64_t group = process->group_id ? process->group_id : process->id;
    sched_lock();
    (void)sched_kill_user_group_locked(group);
    sched_unlock();
}

static const os_builtin_app_entry_v1_t *app_manager_find_entry(
    uint64_t entry_id) {
    for (uint32_t i = 0; i < OS_BUILTIN_APP_COUNT; ++i)
        if (g_builtin_apps[i].entry_id == entry_id)
            return &g_builtin_apps[i];
    for (uint32_t i = 0; i < OS_BUILTIN_SERVICE_COUNT; ++i)
        if (g_builtin_services[i].entry_id == entry_id)
            return &g_builtin_services[i];
    for (uint32_t i = 0; i < APP_MANAGER_INSTALLED_LIMIT; ++i)
        if (g_app_manager.installed[i].active &&
            g_app_manager.installed[i].entry.entry_id == entry_id)
            return &g_app_manager.installed[i].entry;
    return NULL;
}

static app_manager_installed_app_t *app_manager_find_installed_entry(
    app_manager_state_t *state, uint64_t entry_id) {
    if (!state || !entry_id) return NULL;
    for (uint32_t i = 0; i < APP_MANAGER_INSTALLED_LIMIT; ++i)
        if (state->installed[i].active &&
            state->installed[i].entry.entry_id == entry_id)
            return &state->installed[i];
    return NULL;
}

static int app_manager_application_id_valid(const char *text) {
    if (!text) return 0;
    size_t length = strlen(text);
    if (length < 3U || length > 128U) return 0;
    size_t label_length = 0;
    uint32_t labels = 0;
    char previous = '.';
    for (size_t i = 0; i <= length; ++i) {
        char ch = i == length ? '.' : text[i];
        if (ch == '.') {
            if (label_length == 0U || label_length > 63U ||
                previous == '-') return 0;
            ++labels;
            label_length = 0;
            previous = '.';
            continue;
        }
        if (!((ch >= 'a' && ch <= 'z') ||
              (ch >= '0' && ch <= '9') || ch == '-'))
            return 0;
        if (label_length == 0U && ch == '-') return 0;
        ++label_length;
        previous = ch;
    }
    return labels >= 2U;
}

static int app_manager_fixed_string_valid(const char *text, size_t capacity) {
    if (!text || !capacity) return 0;
    size_t length = 0;
    while (length < capacity && text[length] != '\0') ++length;
    if (length == capacity) return 0;
    for (size_t i = length + 1U; i < capacity; ++i)
        if (text[i] != '\0') return 0;
    return length != 0;
}

/* Directory entries are NUL terminated. Bytes after the terminator are not
 * part of the name and may retain data from a previous readdir call. */
static int app_manager_dirent_name_valid(const char *text, size_t capacity) {
    if (!text || !capacity || !text[0]) return 0;
    for (size_t i = 1; i < capacity; ++i)
        if (!text[i]) return 1;
    return 0;
}

static int app_manager_display_name_valid(const char *text) {
    if (!text) return 0;
    size_t length = strlen(text);
    if (!length || length > 128U) return 0;
    for (size_t i = 0; i < length; ++i) {
        unsigned char ch = (unsigned char)text[i];
        if (ch < 0x20U || ch > 0x7eU) return 0;
    }
    return 1;
}

static int app_manager_installed_snapshot_create(
    app_manager_state_t *state, thread_t *manager, ipc_msg_t *reply) {
    if (!state || !manager || !reply ||
        !state->installed_catalog_generation)
        return -1;
    uint32_t count = 0;
    uint64_t strings_size = 0;
    for (uint32_t i = 0; i < APP_MANAGER_INSTALLED_LIMIT; ++i) {
        const app_manager_installed_app_t *installed = &state->installed[i];
        if (!installed->active) continue;
        if (!app_manager_fixed_string_valid(installed->application_id,
                                            sizeof(installed->application_id)) ||
            !app_manager_fixed_string_valid(installed->display_name,
                                            sizeof(installed->display_name)) ||
            !app_manager_application_id_valid(installed->application_id) ||
            !app_manager_display_name_valid(installed->display_name) ||
            (installed->entry.entry_id & 0xC000000000000000ULL) !=
                OS_APP_MANAGER_INSTALLED_ENTRY_BASE ||
            installed->entry.capability_flags != 0 ||
            installed->entry.application_id != installed->application_id ||
            installed->entry.display_name != installed->display_name)
            return -1;
        uint64_t app_id_length = strlen(installed->application_id);
        uint64_t name_length = strlen(installed->display_name);
        if (strings_size > UINT32_MAX - app_id_length - name_length)
            return -1;
        strings_size += app_id_length + name_length;
        ++count;
    }
    uint64_t records_offset =
        sizeof(os_app_manager_installed_snapshot_v1_t);
    uint64_t strings_offset = records_offset + (uint64_t)count *
        sizeof(os_app_manager_installed_record_v1_t);
    uint64_t total_size = strings_offset + strings_size;
    uint64_t object_bytes =
        (uint64_t)OS_APP_MANAGER_INSTALLED_SNAPSHOT_PAGES * PAGE_SIZE;
    if (total_size > object_bytes || total_size > UINT32_MAX ||
        strings_offset > UINT32_MAX || strings_size > UINT32_MAX)
        return -1;

    memobj_t *object = memobj_create(
        OS_APP_MANAGER_INSTALLED_SNAPSHOT_PAGES);
    if (!object) return -1;
    uint8_t *bytes = (uint8_t *)pmm_phys_to_virt(object->phys);
    if (!bytes) {
        memobj_release(object);
        return -1;
    }
    memset(bytes, 0, (size_t)object_bytes);
    os_app_manager_installed_snapshot_v1_t *header =
        (os_app_manager_installed_snapshot_v1_t *)(void *)bytes;
    os_app_manager_installed_record_v1_t *records =
        (os_app_manager_installed_record_v1_t *)(void *)(
            bytes + records_offset);
    header->magic = OS_APP_MANAGER_INSTALLED_SNAPSHOT_MAGIC;
    header->version = 1U;
    header->header_size = sizeof(*header);
    header->total_size = (uint32_t)total_size;
    header->record_count = count;
    header->generation = state->installed_catalog_generation;
    header->records_offset = (uint32_t)records_offset;
    header->strings_offset = (uint32_t)strings_offset;
    header->strings_size = (uint32_t)strings_size;

    uint32_t cursor = (uint32_t)strings_offset;
    uint32_t record_index = 0;
    for (uint32_t i = 0; i < APP_MANAGER_INSTALLED_LIMIT; ++i) {
        const app_manager_installed_app_t *installed = &state->installed[i];
        if (!installed->active) continue;
        os_app_manager_installed_record_v1_t *record =
            &records[record_index++];
        size_t app_id_length = strlen(installed->application_id);
        size_t name_length = strlen(installed->display_name);
        record->entry_id = installed->entry.entry_id;
        record->application_id_offset = cursor;
        record->application_id_length = (uint32_t)app_id_length;
        memcpy(bytes + cursor, installed->application_id, app_id_length);
        cursor += (uint32_t)app_id_length;
        record->display_name_offset = cursor;
        record->display_name_length = (uint32_t)name_length;
        memcpy(bytes + cursor, installed->display_name, name_length);
        cursor += (uint32_t)name_length;
    }

    int handle = cap_install(manager, OBJ_MEMOBJ, object,
                             CAP_READ | CAP_GRANT);
    memobj_release(object);
    if (handle < 0) return -1;
    reply->data[0] = OS_APP_MANAGER_STATUS_OK;
    reply->data[1] = state->installed_catalog_generation;
    reply->data[2] = count;
    reply->cap_handle = handle;
    reply->cap_rights = CAP_READ | CAP_GRANT;
    reply->cap_flags = IPC_CAP_PRESENT | IPC_CAP_MOVE;
    return 0;
}

static uint64_t app_manager_installed_entry_id(const char *application_id) {
    return application_id ? os_app_manager_installed_entry_id(
        application_id, strlen(application_id)) : 0U;
}

static int app_manager_sender_is_settings(app_manager_state_t *state,
                                          uint64_t sender_group_id) {
    if (!state || !sender_group_id) return 0;
    int allowed = 0;
    sched_lock();
    for (uint32_t i = 0; i < APP_MANAGER_INSTANCE_LIMIT; ++i)
        if (state->instances[i].process_group_id == sender_group_id &&
            state->instances[i].app_entry_id == OS_APP_ENTRY_SETTINGS) {
            allowed = 1;
            break;
        }
    sched_unlock();
    return allowed;
}

static int app_manager_sender_is_desktop_launcher(
    const app_manager_state_t *state, uint64_t sender_group_id) {
    return state && state->desktop_launcher_group_id != 0 &&
        sender_group_id == state->desktop_launcher_group_id;
}

static void app_manager_installed_catalog_changed(
    app_manager_state_t *state) {
    if (!state) return;
    if (++state->installed_catalog_generation == 0)
        state->installed_catalog_generation = 1U;
}

static int app_manager_path_join(char *output, size_t capacity,
                                 const char *root, const char *id,
                                 const char *leaf) {
    if (!output || !capacity || !root || !id || !leaf) return -1;
    size_t root_length = strlen(root);
    size_t id_length = strlen(id);
    size_t leaf_length = strlen(leaf);
    if (root_length + 1U + id_length + 1U + leaf_length + 1U > capacity)
        return -1;
    memcpy(output, root, root_length);
    output[root_length] = '/';
    memcpy(output + root_length + 1U, id, id_length);
    output[root_length + 1U + id_length] = '/';
    memcpy(output + root_length + id_length + 2U, leaf, leaf_length);
    output[root_length + id_length + leaf_length + 2U] = '\0';
    return 0;
}

static int app_manager_single_path(char *output, size_t capacity,
                                   const char *root, const char *leaf) {
    if (!output || !capacity || !root || !leaf) return -1;
    size_t root_length = strlen(root);
    size_t leaf_length = strlen(leaf);
    if (root_length + 1U + leaf_length + 1U > capacity) return -1;
    memcpy(output, root, root_length);
    output[root_length] = '/';
    memcpy(output + root_length + 1U, leaf, leaf_length);
    output[root_length + leaf_length + 1U] = '\0';
    return 0;
}

static int app_manager_ensure_directory(const char *path) {
    vfs_node_info_t info;
    if (vfs_stat(path, &info) == 0)
        return (info.flags & VFS_NODE_DIRECTORY) ? 0 : -1;
    if (vfs_mkdir(path) != 0 || vfs_stat(path, &info) != 0 ||
        !(info.flags & VFS_NODE_DIRECTORY))
        return -1;
    return 0;
}

static int app_manager_read_file(const char *path, uint64_t maximum_size,
                                 uint64_t exact_size, void **bytes_out,
                                 uint64_t *size_out) {
    if (!path || !bytes_out || !size_out || !maximum_size ||
        maximum_size > SIZE_MAX)
        return -1;
    *bytes_out = NULL;
    *size_out = 0;
    vfs_file_t *file = NULL;
    vfs_node_info_t info;
    int failed = vfs_open(path, VFS_OPEN_READ, &file) != 0 || !file;
    if (!failed && (vfs_fstat(file, &info) != 0 ||
                    (info.flags & (VFS_NODE_DIRECTORY |
                                   VFS_NODE_CHARACTER)) != 0 ||
                    !info.size || info.size > maximum_size ||
                    (exact_size && info.size != exact_size)))
        failed = 1;
    void *bytes = NULL;
    if (!failed) {
        bytes = kmalloc((size_t)info.size);
        if (!bytes) failed = 1;
    }
    uint64_t offset = 0;
    while (!failed && offset < info.size) {
        size_t amount = (size_t)(info.size - offset);
        if (amount > 4096U) amount = 4096U;
        size_t received = 0;
        if (vfs_read(file, (uint8_t *)bytes + (size_t)offset,
                     amount, &received) != 0 || received != amount) {
            failed = 1;
            break;
        }
        offset += received;
    }
    if (file && vfs_close(file) != 0) failed = 1;
    if (failed) {
        if (bytes) kfree(bytes);
        return -1;
    }
    *bytes_out = bytes;
    *size_out = info.size;
    return 0;
}

static int app_manager_write_file(const char *path, const void *bytes,
                                  uint64_t size) {
    if (!path || (!bytes && size) || !size || size > SIZE_MAX) return -1;
    vfs_file_t *file = NULL;
    if (vfs_open(path, VFS_OPEN_WRITE | VFS_OPEN_CREATE |
                       VFS_OPEN_TRUNCATE, &file) != 0 || !file)
        return -1;
    uint64_t offset = 0;
    int failed = 0;
    while (offset < size) {
        size_t amount = (size_t)(size - offset);
        if (amount > 4096U) amount = 4096U;
        size_t written = 0;
        if (vfs_write(file, (const uint8_t *)bytes + (size_t)offset,
                      amount, &written) != 0 || written != amount) {
            failed = 1;
            break;
        }
        offset += written;
    }
    if (!failed && vfs_sync(file, 0) != 0) failed = 1;
    if (vfs_close(file) != 0) failed = 1;
    return failed ? -1 : 0;
}

static int app_manager_remove_known_tree(const char *directory) {
    if (!directory) return -1;
    vfs_node_info_t info;
    if (vfs_stat(directory, &info) != 0) return 0;
    if (!(info.flags & VFS_NODE_DIRECTORY)) return -1;
    char path[512];
    const char *leaves[] = {APP_MANAGER_INSTALL_RECEIPT,
                            APP_MANAGER_INSTALL_ELF};
    for (uint32_t i = 0; i < sizeof(leaves) / sizeof(leaves[0]); ++i) {
        if (app_manager_single_path(path, sizeof(path), directory,
                                    leaves[i]) != 0)
            return -1;
        if (vfs_unlink(path) != 0 && vfs_stat(path, &info) == 0)
            return -1;
    }
    return vfs_unlink(directory);
}

static void app_manager_record_checksum(
    app_manager_install_record_t *record, uint8_t output[32]) {
    memset(record->record_sha256, 0, sizeof(record->record_sha256));
    (void)kernel_sha256_digest(record, sizeof(*record), output);
}

static int app_manager_record_valid(app_manager_install_record_t *record) {
    if (!record || record->magic != APP_MANAGER_INSTALL_RECORD_MAGIC ||
        record->version != APP_MANAGER_INSTALL_RECORD_VERSION ||
        record->record_size != sizeof(*record) ||
        record->trust_class != APP_MANAGER_INSTALL_TRUST_USER_APPROVED ||
        !record->elf_size ||
        record->elf_size > OS_APP_MANAGER_INSTALL_MAX_ELF_BYTES ||
        !app_manager_fixed_string_valid(record->application_id,
                                        sizeof(record->application_id)) ||
        !app_manager_fixed_string_valid(record->display_name,
                                        sizeof(record->display_name)) ||
        !app_manager_application_id_valid(record->application_id) ||
        !app_manager_display_name_valid(record->display_name))
        return 0;
    for (uint32_t i = 0; i < sizeof(record->reserved); ++i)
        if (record->reserved[i]) return 0;
    uint8_t expected[32];
    memcpy(expected, record->record_sha256, sizeof(expected));
    uint8_t computed[32];
    app_manager_record_checksum(record, computed);
    int matches = memcmp(expected, computed, sizeof(expected)) == 0;
    memcpy(record->record_sha256, expected, sizeof(expected));
    return matches;
}

static int app_manager_entry_id_conflicts(app_manager_state_t *state,
                                          uint64_t entry_id) {
    for (uint32_t i = 0; i < OS_BUILTIN_APP_COUNT; ++i)
        if (g_builtin_apps[i].entry_id == entry_id) return 1;
    for (uint32_t i = 0; i < OS_BUILTIN_SERVICE_COUNT; ++i)
        if (g_builtin_services[i].entry_id == entry_id) return 1;
    return app_manager_find_installed_entry(state, entry_id) != NULL;
}

static int app_manager_populate_installed_app(
    app_manager_installed_app_t *slot,
    const app_manager_install_record_t *record) {
    if (!slot || !record) return -1;
    memset(slot, 0, sizeof(*slot));
    memcpy(slot->application_id, record->application_id,
           sizeof(slot->application_id));
    memcpy(slot->display_name, record->display_name,
           sizeof(slot->display_name));
    if (app_manager_path_join(slot->image_path, sizeof(slot->image_path),
                              APP_MANAGER_INSTALL_ROOT,
                              slot->application_id,
                              APP_MANAGER_INSTALL_ELF) != 0)
        return -1;
    size_t exec_length = strlen("/apps/") +
                         strlen(slot->application_id);
    if (exec_length >= sizeof(slot->execfn)) return -1;
    memcpy(slot->execfn, "/apps/", strlen("/apps/"));
    memcpy(slot->execfn + strlen("/apps/"), slot->application_id,
           strlen(slot->application_id) + 1U);
    size_t thread_length = strlen("app-") +
                           strlen(slot->application_id);
    if (thread_length >= sizeof(slot->thread_name)) return -1;
    memcpy(slot->thread_name, "app-", strlen("app-"));
    memcpy(slot->thread_name + strlen("app-"), slot->application_id,
           strlen(slot->application_id) + 1U);
    slot->elf_size = record->elf_size;
    memcpy(slot->elf_sha256, record->elf_sha256,
           sizeof(slot->elf_sha256));
    slot->entry = (os_builtin_app_entry_v1_t){
        .entry_id = app_manager_installed_entry_id(record->application_id),
        .application_id = slot->application_id,
        .display_name = slot->display_name,
        .module_tag = NULL,
        .image_path = slot->image_path,
        .execfn = slot->execfn,
        .thread_name = slot->thread_name,
        .runtime = OS_APP_RUNTIME_OS_NATIVE_ELF,
        .capability_flags = 0,
        .actions = NULL,
        .action_count = 0,
        .data_types = NULL,
        .data_type_count = 0,
        .requested_permissions = NULL,
        .requested_permission_count = 0,
    };
    slot->active = 1;
    return 0;
}

static int app_manager_make_installed_entry(
    app_manager_state_t *state, const app_manager_install_record_t *record,
    app_manager_installed_app_t **installed_out) {
    if (!state || !record || !installed_out) return -1;
    *installed_out = NULL;
    uint64_t entry_id = app_manager_installed_entry_id(record->application_id);
    if ((entry_id & 0xC000000000000000ULL) !=
            OS_APP_MANAGER_INSTALLED_ENTRY_BASE ||
        app_manager_entry_id_conflicts(state, entry_id))
        return -1;
    app_manager_installed_app_t *slot = NULL;
    for (uint32_t i = 0; i < APP_MANAGER_INSTALLED_LIMIT; ++i)
        if (!state->installed[i].active) {
            slot = &state->installed[i];
            break;
        }
    if (!slot) return -1;
    if (app_manager_populate_installed_app(slot, record) != 0) return -1;
    *installed_out = slot;
    return 0;
}

static void app_manager_rebind_installed_entry(
    app_manager_installed_app_t *installed) {
    if (!installed) return;
    installed->entry.application_id = installed->application_id;
    installed->entry.display_name = installed->display_name;
    installed->entry.image_path = installed->image_path;
    installed->entry.execfn = installed->execfn;
    installed->entry.thread_name = installed->thread_name;
}

static int app_manager_validate_sideload_elf(
    const void *image, uint64_t image_size, const char *execfn) {
    if (!image || !image_size || !execfn) return -1;
    static const char abi_marker[] = "org.os.native.preview-1";
    int marker_found = 0;
    if (image_size >= sizeof(abi_marker)) {
        const uint8_t *bytes = image;
        for (uint64_t i = 0; i <= image_size - sizeof(abi_marker); ++i)
            if (memcmp(bytes + i, abi_marker, sizeof(abi_marker)) == 0) {
                marker_found = 1;
                break;
            }
    }
    if (!marker_found) return -1;
    const char *argv[] = {execfn, NULL};
    uint64_t entry = 0, stack = 0, brk_base = 0, brk_limit = 0;
#if defined(__x86_64__)
    uint64_t address_space = load_elf64_user_image_args(
        image, image_size, execfn, argv, 1U, NULL, 0,
        &entry, &stack, &brk_base, &brk_limit);
#elif defined(__aarch64__)
    uint64_t address_space = load_elf64_aarch64_image_args(
        image, image_size, execfn, argv, 1U, NULL, 0,
        AARCH64_ELF_LOAD_PROCESS_STACK,
        &entry, &stack, &brk_base, &brk_limit);
#else
    return -1;
#endif
    if (!address_space) return -1;
    vmm_destroy_addrspace(address_space);
    return 0;
}

static int app_manager_verify_installed_image(
    app_manager_installed_app_t *installed, void **image_out) {
    if (!installed || !installed->active || !image_out) return -1;
    *image_out = NULL;
    if (syscall_vfs_lock_acquire_kernel() != 0) return -1;
    void *image = NULL;
    uint64_t size = 0;
    int failed = app_manager_read_file(
        installed->image_path, OS_APP_MANAGER_INSTALL_MAX_ELF_BYTES,
        installed->elf_size, &image, &size) != 0;
    syscall_vfs_lock_release_kernel();
    uint8_t digest[32];
    if (!failed && (size != installed->elf_size ||
        kernel_sha256_digest(image, (size_t)size, digest) != 0 ||
        memcmp(digest, installed->elf_sha256, sizeof(digest)) != 0 ||
        app_manager_validate_sideload_elf(
            image, size, installed->execfn) != 0))
        failed = 1;
    if (failed) {
        if (image) kfree(image);
        return -1;
    }
    *image_out = image;
    return 0;
}

static int app_manager_restore_installed_apps(app_manager_state_t *state) {
    if (!state) return -1;
    if (syscall_vfs_lock_acquire_kernel() != 0) return -1;
    vfs_node_info_t root_info;
    if (vfs_stat(APP_MANAGER_INSTALL_ROOT, &root_info) != 0 ||
        !(root_info.flags & VFS_NODE_DIRECTORY)) {
        syscall_vfs_lock_release_kernel();
        return 0; /* /data is optional; a later install reports unavailable. */
    }
    vfs_dir_t *directory = NULL;
    if (vfs_opendir(APP_MANAGER_INSTALL_ROOT, &directory) != 0 || !directory) {
        syscall_vfs_lock_release_kernel();
        return -1;
    }
    int restored = 0;
    int scan_failed = 0;
    for (;;) {
        vfs_dirent_t entry;
        int next = vfs_readdir(directory, &entry);
        if (next < 0) {
            scan_failed = 1;
            break;
        }
        if (next == 0) break;
        if (!app_manager_dirent_name_valid(entry.name, sizeof(entry.name)) ||
            entry.name[0] == '.' ||
            !app_manager_application_id_valid(entry.name) ||
            !(entry.node.flags & VFS_NODE_DIRECTORY))
            continue;
        char receipt_path[512];
        if (app_manager_path_join(receipt_path, sizeof(receipt_path),
                                  APP_MANAGER_INSTALL_ROOT, entry.name,
                                  APP_MANAGER_INSTALL_RECEIPT) != 0)
            continue;
        void *bytes = NULL;
        uint64_t size = 0;
        if (app_manager_read_file(receipt_path, sizeof(app_manager_install_record_t),
                                  sizeof(app_manager_install_record_t),
                                  &bytes, &size) != 0)
            continue;
        app_manager_install_record_t record;
        memcpy(&record, bytes, sizeof(record));
        kfree(bytes);
        if (!app_manager_record_valid(&record) ||
            strcmp(record.application_id, entry.name) != 0 ||
            record.entry_id != app_manager_installed_entry_id(
                                   record.application_id) ||
            app_manager_entry_id_conflicts(
                state, record.entry_id))
            continue;
        app_manager_installed_app_t *installed = NULL;
        if (app_manager_make_installed_entry(state, &record,
                                             &installed) != 0)
            continue;
        syscall_vfs_lock_release_kernel();
        void *verified = NULL;
        int valid_image = app_manager_verify_installed_image(
            installed, &verified) == 0;
        if (verified) kfree(verified);
        if (!valid_image) memset(installed, 0, sizeof(*installed));
        else ++restored;
        if (syscall_vfs_lock_acquire_kernel() != 0) {
            (void)vfs_closedir(directory);
            return -1;
        }
    }
    if (vfs_closedir(directory) != 0) scan_failed = 1;
    syscall_vfs_lock_release_kernel();
    if (scan_failed) return -1;
    if (restored)
        kprintf("app-manager: restored %u user-approved sideload(s) with no extra app capabilities\n",
                (uint64_t)restored);
    return 0;
}

static int app_manager_install_sideload(
    app_manager_state_t *state, const void *payload, uint64_t payload_size,
    uint64_t *entry_id_out) {
    if (!state || !payload || !entry_id_out ||
        payload_size < sizeof(os_app_manager_sideload_v1_t) ||
        payload_size > sizeof(os_app_manager_sideload_v1_t) +
                           OS_APP_MANAGER_INSTALL_MAX_ELF_BYTES)
        return OS_APP_MANAGER_STATUS_INVALID;
    os_app_manager_sideload_v1_t header;
    memcpy(&header, payload, sizeof(header));
    if (header.magic != OS_APP_MANAGER_SIDELOAD_MAGIC ||
        header.version != 1U || header.header_size != sizeof(header) ||
        header.total_size != payload_size || !header.elf_size ||
        header.elf_size > OS_APP_MANAGER_INSTALL_MAX_ELF_BYTES ||
        header.total_size != sizeof(header) + header.elf_size ||
        !app_manager_fixed_string_valid(header.application_id,
                                        sizeof(header.application_id)) ||
        !app_manager_fixed_string_valid(header.display_name,
                                        sizeof(header.display_name)) ||
        !app_manager_application_id_valid(header.application_id) ||
        !app_manager_display_name_valid(header.display_name))
        return OS_APP_MANAGER_STATUS_INVALID;
    const uint8_t *image = (const uint8_t *)payload + sizeof(header);
    uint8_t digest[32];
    if (kernel_sha256_digest(image, (size_t)header.elf_size, digest) != 0 ||
        memcmp(digest, header.elf_sha256, sizeof(digest)) != 0)
        return OS_APP_MANAGER_STATUS_INVALID;
    uint64_t entry_id = app_manager_installed_entry_id(header.application_id);
    /* Reinstalling the same application ID is an upgrade.  Built-in/service
     * collisions and unrelated installed IDs are still rejected. */
    app_manager_installed_app_t *existing =
        app_manager_find_installed_entry(state, entry_id);
    if (!existing && app_manager_entry_id_conflicts(state, entry_id))
        return OS_APP_MANAGER_STATUS_INVALID;
    app_manager_install_record_t record;
    memset(&record, 0, sizeof(record));
    record.magic = APP_MANAGER_INSTALL_RECORD_MAGIC;
    record.version = APP_MANAGER_INSTALL_RECORD_VERSION;
    record.record_size = sizeof(record);
    record.entry_id = entry_id;
    record.elf_size = header.elf_size;
    memcpy(record.elf_sha256, digest, sizeof(digest));
    memcpy(record.application_id, header.application_id,
           sizeof(record.application_id));
    memcpy(record.display_name, header.display_name,
           sizeof(record.display_name));
    record.trust_class = APP_MANAGER_INSTALL_TRUST_USER_APPROVED;
    app_manager_record_checksum(&record, record.record_sha256);
    app_manager_installed_app_t candidate;
    if (app_manager_populate_installed_app(&candidate, &record) != 0)
        return OS_APP_MANAGER_STATUS_UNAVAILABLE;
    if (app_manager_validate_sideload_elf(
            image, header.elf_size, candidate.execfn) != 0)
        return OS_APP_MANAGER_STATUS_INVALID;
    app_manager_installed_app_t *free_slot = existing;
    if (!free_slot) {
        for (uint32_t i = 0; i < APP_MANAGER_INSTALLED_LIMIT; ++i)
            if (!state->installed[i].active) {
                free_slot = &state->installed[i];
                break;
            }
        if (!free_slot) return OS_APP_MANAGER_STATUS_UNAVAILABLE;
    }
    /* Stop live instances of the old image before its directory is replaced.
     * A failure here leaves the previous version installed and runnable. */
    if (existing) {
        int terminated = app_manager_terminate_app_instances(state, entry_id);
        if (terminated == OS_APP_MANAGER_STATUS_UNAVAILABLE)
            return terminated;
    }
    if (syscall_vfs_lock_acquire_kernel() != 0)
        return OS_APP_MANAGER_STATUS_UNAVAILABLE;
    int storage_ready = app_manager_ensure_directory("/data/system") == 0 &&
        app_manager_ensure_directory(APP_MANAGER_INSTALL_ROOT) == 0;
    char final_directory[256];
    int path_valid = app_manager_single_path(
        final_directory, sizeof(final_directory), APP_MANAGER_INSTALL_ROOT,
        header.application_id) == 0;
    vfs_node_info_t info;
    int final_exists = path_valid && vfs_stat(final_directory, &info) == 0;
    if (!storage_ready || !path_valid ||
        (existing ? !final_exists : final_exists)) {
        syscall_vfs_lock_release_kernel();
        return storage_ready && path_valid
            ? OS_APP_MANAGER_STATUS_INVALID
            : OS_APP_MANAGER_STATUS_UNAVAILABLE;
    }
    (void)app_manager_remove_known_tree(APP_MANAGER_INSTALL_STAGING_ROOT);
    if (vfs_mkdir(APP_MANAGER_INSTALL_STAGING_ROOT) != 0 ||
        vfs_stat(APP_MANAGER_INSTALL_STAGING_ROOT, &info) != 0 ||
        !(info.flags & VFS_NODE_DIRECTORY)) {
        syscall_vfs_lock_release_kernel();
        return OS_APP_MANAGER_STATUS_UNAVAILABLE;
    }
    char receipt_path[512], image_path[512];
    int staged_paths_valid = app_manager_single_path(
        receipt_path, sizeof(receipt_path), APP_MANAGER_INSTALL_STAGING_ROOT,
        APP_MANAGER_INSTALL_RECEIPT) == 0 &&
        app_manager_single_path(image_path, sizeof(image_path),
                                APP_MANAGER_INSTALL_STAGING_ROOT,
                                APP_MANAGER_INSTALL_ELF) == 0;
    int failed = !staged_paths_valid ||
        app_manager_write_file(receipt_path, &record, sizeof(record)) != 0 ||
        app_manager_write_file(image_path, image, header.elf_size) != 0;
    char previous_directory[256];
    int have_previous = 0;
    if (!failed && existing) {
        char previous_leaf[145];
        size_t id_length = strlen(header.application_id);
        if (id_length + strlen(".previous-") + 1U > sizeof(previous_leaf)) {
            failed = 1;
        } else {
            memcpy(previous_leaf, ".previous-", strlen(".previous-"));
            memcpy(previous_leaf + strlen(".previous-"), header.application_id,
                   id_length + 1U);
            if (app_manager_single_path(previous_directory,
                    sizeof(previous_directory), APP_MANAGER_INSTALL_ROOT,
                    previous_leaf) != 0)
                failed = 1;
        }
    }
    if (!failed) {
        if (!existing) {
            if (vfs_rename(APP_MANAGER_INSTALL_STAGING_ROOT,
                           final_directory) != 0)
                failed = 1;
        } else {
            /* Keep the previous version until the new tree is live. */
            (void)app_manager_remove_known_tree(previous_directory);
            if (vfs_rename(final_directory, previous_directory) != 0) {
                failed = 1;
            } else if (vfs_rename(APP_MANAGER_INSTALL_STAGING_ROOT,
                                  final_directory) != 0) {
                /* Roll the previous version back into place. */
                (void)vfs_rename(previous_directory, final_directory);
                failed = 1;
            } else {
                have_previous = 1;
            }
        }
    }
    if (failed) {
        (void)app_manager_remove_known_tree(APP_MANAGER_INSTALL_STAGING_ROOT);
        syscall_vfs_lock_release_kernel();
        return OS_APP_MANAGER_STATUS_UNAVAILABLE;
    }
    if (have_previous &&
        app_manager_remove_known_tree(previous_directory) != 0)
        kprintf("app-manager: previous version retained for cleanup\n");
    syscall_vfs_lock_release_kernel();
    *free_slot = candidate;
    app_manager_rebind_installed_entry(free_slot);
    free_slot->active = 1;
    *entry_id_out = entry_id;
    if (existing)
        kprintf("app-manager: upgraded %s in place with a verified image\n",
                header.application_id);
    return OS_APP_MANAGER_STATUS_OK;
}

static int app_manager_uninstall_sideload(app_manager_state_t *state,
                                          uint64_t entry_id) {
    app_manager_installed_app_t *installed =
        app_manager_find_installed_entry(state, entry_id);
    if (!installed ||
        (entry_id & 0xC000000000000000ULL) !=
            OS_APP_MANAGER_INSTALLED_ENTRY_BASE)
        return OS_APP_MANAGER_STATUS_NOT_FOUND;
    int terminated = app_manager_terminate_app_instances(state, entry_id);
    if (terminated == OS_APP_MANAGER_STATUS_UNAVAILABLE)
        return terminated;
    if (syscall_vfs_lock_acquire_kernel() != 0)
        return OS_APP_MANAGER_STATUS_UNAVAILABLE;
    char final_directory[256], removed_directory[256];
    char removed_leaf[145];
    size_t id_length = strlen(installed->application_id);
    if (id_length + strlen(".removed-") + 1U > sizeof(removed_leaf)) {
        syscall_vfs_lock_release_kernel();
        return OS_APP_MANAGER_STATUS_INVALID;
    }
    memcpy(removed_leaf, ".removed-", strlen(".removed-"));
    memcpy(removed_leaf + strlen(".removed-"), installed->application_id,
           id_length + 1U);
    if (app_manager_single_path(final_directory, sizeof(final_directory),
                                APP_MANAGER_INSTALL_ROOT,
                                installed->application_id) != 0 ||
        app_manager_single_path(removed_directory, sizeof(removed_directory),
                                APP_MANAGER_INSTALL_ROOT,
                                removed_leaf) != 0 ||
        vfs_rename(final_directory, removed_directory) != 0) {
        syscall_vfs_lock_release_kernel();
        return OS_APP_MANAGER_STATUS_UNAVAILABLE;
    }
    if (app_manager_remove_known_tree(removed_directory) != 0) {
        /* Keep the registry entry reachable so cleanup can be retried. */
        if (vfs_rename(removed_directory, final_directory) != 0) {
            memset(installed, 0, sizeof(*installed));
            app_manager_installed_catalog_changed(state);
        }
        syscall_vfs_lock_release_kernel();
        return OS_APP_MANAGER_STATUS_UNAVAILABLE;
    }
    memset(installed, 0, sizeof(*installed));
    app_manager_installed_catalog_changed(state);
    syscall_vfs_lock_release_kernel();
    return OS_APP_MANAGER_STATUS_OK;
}

static int app_manager_mime_type_valid(const char *mime_type) {
    if (!mime_type) return 0;
    uint32_t length = 0;
    uint32_t slash = UINT32_MAX;
    for (; mime_type[length]; ++length) {
        if (length >= 127U) return 0;
        unsigned char ch = (unsigned char)mime_type[length];
        if (ch == '/') {
            if (slash != UINT32_MAX || length == 0U) return 0;
            slash = length;
            continue;
        }
        if (!((ch >= 'a' && ch <= 'z') ||
              (ch >= 'A' && ch <= 'Z') ||
              (ch >= '0' && ch <= '9') ||
              strchr("!#$&^_.+-", (int)ch)))
            return 0;
    }
    return slash != UINT32_MAX && slash != 0U &&
           slash + 1U < length;
}

static int app_manager_entry_handles_data(
    const os_builtin_app_entry_v1_t *app, uint32_t data_type_index) {
    if (!app || app->action_count > 32U || app->data_type_count > 32U ||
        !app->actions || !app->data_types ||
        data_type_index >= app->data_type_count ||
        !app_manager_mime_type_valid(app->data_types[data_type_index]))
        return 0;
    for (uint32_t i = 0; i < app->action_count; ++i)
        if (app->actions[i].id &&
            strcmp(app->actions[i].id, "open") == 0)
            return 1;
    return 0;
}

static uint32_t app_manager_data_limit(const os_builtin_app_entry_v1_t *app,
                                       uint32_t data_type_index) {
    if (!app_manager_entry_handles_data(app, data_type_index)) return 0;
    const char *type = app->data_types[data_type_index];
    if (strcmp(type, "text/plain") == 0) return OS_APP_DATA_TEXT_MAX_BYTES;
    if (strcmp(type, "image/bmp") == 0) return OS_APP_DATA_BMP_MAX_BYTES;
    return 0;
}

static uint32_t app_manager_declared_permissions(
    const os_builtin_app_entry_v1_t *app) {
    if (!app || app->runtime != OS_APP_RUNTIME_LINUX_ELF ||
        app->requested_permission_count > 64U ||
        (app->requested_permission_count && !app->requested_permissions))
        return 0;
    uint32_t declared = 0;
    for (uint32_t i = 0; i < app->requested_permission_count; ++i) {
        const os_app_permission_request_v1_t *request =
            &app->requested_permissions[i];
        if (!request->name || !request->scope) continue;
        if (strcmp(request->name, "network.connect") == 0 &&
            strcmp(request->scope, "system-policy") == 0)
            declared |= OS_APP_CAPABILITY_NETWORK_CONNECT;
        else if (strcmp(request->name, "network.listen") == 0 &&
                 strcmp(request->scope, "system-policy") == 0)
            declared |= OS_APP_CAPABILITY_NETWORK_LISTEN;
        else if (strcmp(request->name, "printer.submit") == 0 &&
                 strcmp(request->scope, "system-policy") == 0)
            declared |= OS_APP_CAPABILITY_PRINTER_SUBMIT;
        else if (strcmp(request->name, "notifications.send") == 0 &&
                 strcmp(request->scope, "system-policy") == 0)
            declared |= OS_APP_CAPABILITY_NOTIFICATION_SEND;
        else if (strcmp(request->name, "usb.device-access") == 0 &&
                 strcmp(request->scope,
                        "all-connected-unbound-interfaces") == 0)
            declared |= OS_APP_CAPABILITY_USB_ACCESS;
    }
    return declared;
}

static int app_manager_format_cap_argument(char *buffer, size_t capacity,
                                           const char *prefix,
                                           uint32_t handle) {
    if (!buffer || !capacity || !prefix) return -1;
    size_t prefix_length = strlen(prefix);
    if (prefix_length >= capacity) return -1;
    char digits[10];
    size_t digit_count = 0;
    do {
        digits[digit_count++] = (char)('0' + handle % 10U);
        handle /= 10U;
    } while (handle && digit_count < sizeof(digits));
    if (handle || digit_count > capacity - prefix_length - 1U) return -1;
    memcpy(buffer, prefix, prefix_length);
    for (size_t i = 0; i < digit_count; ++i)
        buffer[prefix_length + i] = digits[digit_count - i - 1U];
    buffer[prefix_length + digit_count] = '\0';
    return 0;
}

static void app_manager_prune_instances_locked(app_manager_state_t *state) {
    for (uint32_t i = 0; i < APP_MANAGER_INSTANCE_LIMIT; ++i) {
        app_manager_instance_t *instance = &state->instances[i];
        if (!instance->process_group_id ||
            !sched_user_thread_quiesced_locked(instance->process_group_id))
            continue;
        if (driver_manager_notify_user_group_exit_locked(
                instance->process_group_id) != 0) {
            /* Keep the exited group until every opted-in runner accepts the
             * event; a runner queue drain triggers an immediate retry. */
            continue;
        }
        app_manager_completed_instance_t *completed =
            &state->completed[state->completed_cursor++ %
                              APP_MANAGER_COMPLETED_LIMIT];
        int32_t exit_status = 0;
        int exited = 0;
        int exit_status_valid = sched_user_group_exit_status_locked(
            instance->process_group_id, &exited, &exit_status);
        *completed = (app_manager_completed_instance_t){
            .instance_id = instance->instance_id,
            .app_entry_id = instance->app_entry_id,
            .exit_status = exit_status,
            .exit_status_valid = (uint8_t)(exited && exit_status_valid),
        };
        sched_clear_user_group_exit_status_locked(instance->process_group_id);
        if (instance->process_group_id)
            memset(instance, 0, sizeof(*instance));
        if (++state->instance_generation == 0)
            state->instance_generation = 1U;
    }
}

void app_manager_retry_group_exit_notifications_locked(void) {
    if (!g_app_manager.server_endpoint) return;
    app_manager_prune_instances_locked(&g_app_manager);
}

static void app_manager_service_pending_exit_wakeup(
    app_manager_state_t *state) {
    sched_lock();
    if (!state->exit_wakeup_pending) {
        sched_unlock();
        return;
    }
    state->exit_wakeup_pending = 0U;
    /* If a group is still switching out, the scheduler sends another wake
     * when its final dead thread becomes quiescent. Keep this service pass
     * bounded and return to endpoint_recv() instead of polling with yield. */
    app_manager_prune_instances_locked(state);
    sched_unlock();
}

static int app_manager_query_exit_status(app_manager_state_t *state,
                                         uint64_t instance_id,
                                         int32_t *exit_status_out,
                                         uint64_t *app_entry_id_out) {
    if (!state || !instance_id || !exit_status_out || !app_entry_id_out)
        return OS_APP_MANAGER_STATUS_INVALID;
    *exit_status_out = 0;
    *app_entry_id_out = 0;
    int result = OS_APP_MANAGER_STATUS_NOT_FOUND;
    sched_lock();
    app_manager_prune_instances_locked(state);
    for (uint32_t i = 0; i < APP_MANAGER_INSTANCE_LIMIT; ++i) {
        if (state->instances[i].instance_id != instance_id ||
            !state->instances[i].process_group_id)
            continue;
        *app_entry_id_out = state->instances[i].app_entry_id;
        int exited = 0;
        int32_t exit_status = 0;
        int exit_status_valid = sched_user_group_exit_status_locked(
            state->instances[i].process_group_id, &exited, &exit_status);
        if (!exited) {
            result = OS_APP_MANAGER_STATUS_RUNNING;
        } else if (exit_status_valid) {
            *exit_status_out = exit_status;
            result = OS_APP_MANAGER_STATUS_OK;
        } else {
            result = OS_APP_MANAGER_STATUS_EXITED;
        }
        goto done;
    }
    for (uint32_t i = 0; i < APP_MANAGER_COMPLETED_LIMIT; ++i) {
        const app_manager_completed_instance_t *completed =
            &state->completed[i];
        if (completed->instance_id != instance_id) continue;
        *app_entry_id_out = completed->app_entry_id;
        if (completed->exit_status_valid) {
            *exit_status_out = completed->exit_status;
            result = OS_APP_MANAGER_STATUS_OK;
        } else {
            result = OS_APP_MANAGER_STATUS_EXITED;
        }
        break;
    }
done:
    sched_unlock();
    return result;
}

static int app_manager_record_instance(app_manager_state_t *state,
                                       uint64_t instance_id,
                                       uint64_t process_group_id,
                                       uint64_t app_entry_id) {
    if (!state || !instance_id || !process_group_id ||
        !app_manager_find_entry(app_entry_id))
        return -1;
    sched_lock();
    app_manager_prune_instances_locked(state);
    for (uint32_t i = 0; i < APP_MANAGER_INSTANCE_LIMIT; ++i) {
        if (state->instances[i].process_group_id) continue;
        if (sched_track_user_group_exit_status_locked(process_group_id) != 0) {
            sched_unlock();
            return -1;
        }
        state->instances[i] = (app_manager_instance_t){
            .instance_id = instance_id,
            .process_group_id = process_group_id,
            .app_entry_id = app_entry_id,
        };
        if (++state->instance_generation == 0)
            state->instance_generation = 1U;
        int exited = 0;
        int32_t exit_status = 0;
        (void)sched_user_group_exit_status_locked(
            process_group_id, &exited, &exit_status);
        if (exited || sched_user_thread_quiesced_locked(process_group_id))
            sched_mark_user_group_exited_locked(process_group_id);
        sched_unlock();
        return 0;
    }
    sched_unlock();
    return -1;
}

static void app_manager_forget_instance(app_manager_state_t *state,
                                        uint64_t process_group_id) {
    if (!state || !process_group_id) return;
    sched_lock();
    for (uint32_t i = 0; i < APP_MANAGER_INSTANCE_LIMIT; ++i)
        if (state->instances[i].process_group_id == process_group_id) {
            sched_clear_user_group_exit_status_locked(process_group_id);
            memset(&state->instances[i], 0, sizeof(state->instances[i]));
        }
    sched_unlock();
}

static uint64_t app_manager_find_instance_for_process(
    app_manager_state_t *state, uint64_t process_group_id) {
    if (!state || !process_group_id) return 0;
    uint64_t instance_id = 0;
    sched_lock();
    app_manager_prune_instances_locked(state);
    for (uint32_t i = 0; i < APP_MANAGER_INSTANCE_LIMIT; ++i) {
        if (state->instances[i].process_group_id == process_group_id) {
            instance_id = state->instances[i].instance_id;
            break;
        }
    }
    sched_unlock();
    return instance_id;
}

static int app_manager_find_instance_app_for_process(
    app_manager_state_t *state, uint64_t process_group_id,
    uint64_t *instance_id_out, uint64_t *app_entry_id_out) {
    if (!state || !process_group_id || !instance_id_out ||
        !app_entry_id_out)
        return -1;
    *instance_id_out = 0;
    *app_entry_id_out = 0;
    sched_lock();
    app_manager_prune_instances_locked(state);
    for (uint32_t i = 0; i < APP_MANAGER_INSTANCE_LIMIT; ++i) {
        app_manager_instance_t *instance = &state->instances[i];
        if (instance->process_group_id != process_group_id) continue;
        *instance_id_out = instance->instance_id;
        *app_entry_id_out = instance->app_entry_id;
        break;
    }
    sched_unlock();
    return *instance_id_out && *app_entry_id_out ? 0 : -1;
}

static int app_manager_terminate_instance(app_manager_state_t *state,
                                          uint64_t instance_id) {
    if (!state || !instance_id) return OS_APP_MANAGER_STATUS_INVALID;

    int status = OS_APP_MANAGER_STATUS_NOT_FOUND;
    sched_lock();
    app_manager_prune_instances_locked(state);
    for (uint32_t i = 0; i < APP_MANAGER_INSTANCE_LIMIT; ++i) {
        app_manager_instance_t *instance = &state->instances[i];
        if (instance->instance_id != instance_id ||
            !instance->process_group_id)
            continue;

        /* The instance table is the authority boundary: callers cannot pass
         * arbitrary PIDs or process-group IDs to the scheduler. Keep the
         * record until every thread has completed exit cleanup and quiesced. */
        if (sched_kill_user_group_locked(instance->process_group_id) == 0)
            status = OS_APP_MANAGER_STATUS_OK;
        break;
    }
    sched_unlock();
    return status;
}

static int app_manager_terminate_app_instances(
    app_manager_state_t *state, uint64_t app_entry_id) {
    if (!state || !app_entry_id) return OS_APP_MANAGER_STATUS_INVALID;
    int found = 0;
    int failed = 0;
    sched_lock();
    app_manager_prune_instances_locked(state);
    for (uint32_t i = 0; i < APP_MANAGER_INSTANCE_LIMIT; ++i) {
        app_manager_instance_t *instance = &state->instances[i];
        if (instance->app_entry_id != app_entry_id ||
            !instance->process_group_id)
            continue;
        found = 1;
        if (sched_kill_user_group_locked(instance->process_group_id) != 0)
            failed = 1;
    }
    sched_unlock();
    if (failed) return OS_APP_MANAGER_STATUS_UNAVAILABLE;
    return found ? OS_APP_MANAGER_STATUS_OK : OS_APP_MANAGER_STATUS_NOT_FOUND;
}

/* Immutable boot application/service lookup used by the Task Manager process
 * snapshot. Installed-app names are deliberately not read here: the installed
 * registry is mutated only by the App Manager server thread, so the snapshot
 * leaves those names empty for the caller to resolve through the Desktop
 * Session app catalog by entry ID. */
static const os_builtin_app_entry_v1_t *app_manager_find_builtin_entry(
    uint64_t entry_id) {
    for (uint32_t i = 0; i < OS_BUILTIN_APP_COUNT; ++i)
        if (g_builtin_apps[i].entry_id == entry_id)
            return &g_builtin_apps[i];
    for (uint32_t i = 0; i < OS_BUILTIN_SERVICE_COUNT; ++i)
        if (g_builtin_services[i].entry_id == entry_id)
            return &g_builtin_services[i];
    return NULL;
}

int app_manager_sender_instance_for_entry(uint64_t sender_group_id,
                                          uint64_t app_entry_id,
                                          uint64_t *instance_id_out) {
    if (instance_id_out) *instance_id_out = 0;
    if (!sender_group_id || !app_entry_id || !instance_id_out ||
        app_entry_id >= 0x8000000000000000ULL)
        return 0;
    int allowed = 0;
    sched_lock();
    for (uint32_t i = 0; i < APP_MANAGER_INSTANCE_LIMIT; ++i) {
        const app_manager_instance_t *instance = &g_app_manager.instances[i];
        if (instance->process_group_id == sender_group_id &&
            instance->app_entry_id == app_entry_id) {
            *instance_id_out = instance->instance_id;
            allowed = 1;
            break;
        }
    }
    sched_unlock();
    return allowed;
}

int app_manager_terminate_tracked_instance(uint64_t instance_id) {
    if (!instance_id) return OS_APP_MANAGER_STATUS_INVALID;
    int status = OS_APP_MANAGER_STATUS_NOT_FOUND;
    sched_lock();
    app_manager_prune_instances_locked(&g_app_manager);
    for (uint32_t i = 0; i < APP_MANAGER_INSTANCE_LIMIT; ++i) {
        const app_manager_instance_t *instance = &g_app_manager.instances[i];
        if (instance->instance_id != instance_id ||
            !instance->process_group_id)
            continue;
        /* System services use the high entry-ID range. The Task Manager may
         * inspect them but may not stop kernel-launched session services. */
        status = (instance->app_entry_id & 0x8000000000000000ULL)
            ? OS_APP_MANAGER_STATUS_NOT_AUTHORIZED
            : OS_APP_MANAGER_STATUS_OK;
        break;
    }
    sched_unlock();
    if (status != OS_APP_MANAGER_STATUS_OK) return status;
    return app_manager_terminate_instance(&g_app_manager, instance_id);
}

int app_manager_process_snapshot(app_manager_process_snapshot_entry_t *entries,
                                 uint32_t capacity, uint32_t *count_out,
                                 int *truncated_out, uint64_t *generation_out) {
    if (!entries || !capacity || !count_out || !truncated_out ||
        !generation_out)
        return -1;
    *count_out = 0;
    *truncated_out = 0;
    *generation_out = 0;
    uint32_t count = 0;
    int truncated = 0;
    sched_lock();
    app_manager_prune_instances_locked(&g_app_manager);
    for (uint32_t i = 0; i < APP_MANAGER_INSTANCE_LIMIT; ++i) {
        const app_manager_instance_t *instance = &g_app_manager.instances[i];
        if (!instance->instance_id || !instance->process_group_id) continue;
        if (count == capacity) {
            truncated = 1;
            continue;
        }
        app_manager_process_snapshot_entry_t *entry = &entries[count++];
        memset(entry, 0, sizeof(*entry));
        entry->instance_id = instance->instance_id;
        entry->process_group_id = instance->process_group_id;
        entry->app_entry_id = instance->app_entry_id;
        entry->state = sched_user_thread_quiesced_locked(
                            instance->process_group_id)
            ? OS_PROCESS_METRICS_STATE_EXITED
            : OS_PROCESS_METRICS_STATE_RUNNING;
        /* Real scheduler/address-space accounting: group CPU ticks, live user
         * thread count, and present user pages in a live member's address
         * space. The scheduler lock keeps the group and its page tables alive
         * while the vmm walk runs. */
        sched_user_group_metrics_t stats;
        if (sched_user_group_metrics_locked(instance->process_group_id,
                                            &stats) == 0) {
            entry->cpu_ticks = stats.cpu_ticks;
            entry->thread_count = stats.thread_count;
            entry->metric_flags |=
                OS_PROCESS_METRICS_RECORD_CPU_TICKS_VALID |
                OS_PROCESS_METRICS_RECORD_THREAD_COUNT_VALID;
            if (stats.pml4) {
                entry->memory_pages = vmm_user_mapped_pages(stats.pml4);
                entry->metric_flags |=
                    OS_PROCESS_METRICS_RECORD_MEMORY_PAGES_VALID;
            }
        }
        const os_builtin_app_entry_v1_t *builtin =
            app_manager_find_builtin_entry(instance->app_entry_id);
        if (builtin) {
            size_t app_id_length = builtin->application_id
                ? strlen(builtin->application_id) : 0U;
            size_t name_length = builtin->display_name
                ? strlen(builtin->display_name) : 0U;
            if (app_id_length > OS_PROCESS_METRICS_NAME_MAX)
                app_id_length = OS_PROCESS_METRICS_NAME_MAX;
            if (name_length > OS_PROCESS_METRICS_NAME_MAX)
                name_length = OS_PROCESS_METRICS_NAME_MAX;
            if (app_id_length)
                memcpy(entry->application_id, builtin->application_id,
                       app_id_length);
            if (name_length)
                memcpy(entry->display_name, builtin->display_name,
                       name_length);
        }
    }
    *generation_out = g_app_manager.instance_generation;
    sched_unlock();
    *count_out = count;
    *truncated_out = truncated;
    return 0;
}

static int app_manager_launch_entry(app_manager_state_t *state,
                                    const os_builtin_app_entry_v1_t *app,
                                    uint32_t requested_app_permissions,
                                    int data_cap_handle,
                                    memobj_t *data_object,
                                    uint32_t data_bytes,
                                    uint32_t data_type_index,
                                    uint64_t *instance_id_out,
                                    uint64_t *process_group_id_out) {
    if (!state || !app || !instance_id_out || !process_group_id_out ||
        (requested_app_permissions &
         ~OS_APP_CAPABILITY_USER_MANAGED_MASK) != 0 ||
        (requested_app_permissions &
         ~app_manager_declared_permissions(app)) != 0 ||
        (app->capability_flags &
         ~(OS_APP_CAPABILITY_DRIVER_CONTROL |
           OS_APP_CAPABILITY_DESKTOP_CONTROL |
           OS_APP_CAPABILITY_INPUT_METHOD |
           OS_APP_CAPABILITY_NETWORK_CONNECT |
           OS_APP_CAPABILITY_NETWORK_LISTEN |
           OS_APP_CAPABILITY_FILE_BROWSE |
           OS_APP_CAPABILITY_FILE_DATA_HANDOFF |
           OS_APP_CAPABILITY_TIME_FORMAT_READ |
           OS_APP_CAPABILITY_APPEARANCE_READ)) != 0 ||
        ((app->capability_flags & OS_APP_CAPABILITY_FILE_BROWSE) &&
         (app->entry_id != OS_APP_ENTRY_FILE_MANAGER ||
          app->runtime != OS_APP_RUNTIME_LINUX_ELF)) ||
        ((app->capability_flags & OS_APP_CAPABILITY_FILE_DATA_HANDOFF) &&
         (app->entry_id != OS_APP_ENTRY_FILE_MANAGER ||
          app->runtime != OS_APP_RUNTIME_LINUX_ELF ||
          !(app->capability_flags & OS_APP_CAPABILITY_FILE_BROWSE) ||
          !(app->capability_flags & OS_APP_CAPABILITY_DESKTOP_CONTROL))) ||
        ((app->capability_flags & OS_APP_CAPABILITY_TIME_FORMAT_READ) &&
         (app->entry_id != OS_APP_ENTRY_CLOCK ||
          app->runtime != OS_APP_RUNTIME_LINUX_ELF ||
          app->capability_flags != OS_APP_CAPABILITY_TIME_FORMAT_READ)) ||
        ((app->capability_flags & OS_APP_CAPABILITY_APPEARANCE_READ) &&
         (app->runtime != OS_APP_RUNTIME_LINUX_ELF ||
          (app->entry_id != OS_APP_ENTRY_CLIPBOARD_EXAMPLE &&
           app->entry_id != OS_APP_ENTRY_TEXT_VIEWER &&
           app->entry_id != OS_APP_ENTRY_IMAGE_VIEWER))) ||
        (app->runtime != OS_APP_RUNTIME_LINUX_ELF &&
         app->runtime != OS_APP_RUNTIME_OS_NATIVE_ELF) ||
        (((app->capability_flags | requested_app_permissions) &
          (OS_APP_CAPABILITY_NETWORK_CONNECT |
           OS_APP_CAPABILITY_NETWORK_LISTEN)) &&
         app->runtime != OS_APP_RUNTIME_LINUX_ELF) ||
        ((requested_app_permissions & OS_APP_CAPABILITY_PRINTER_SUBMIT) &&
         (app->runtime != OS_APP_RUNTIME_LINUX_ELF ||
          !state->printer_service_endpoint)) ||
        ((requested_app_permissions & OS_APP_CAPABILITY_USB_ACCESS) &&
         (app->runtime != OS_APP_RUNTIME_LINUX_ELF ||
          !state->printer_service_endpoint)) ||
        ((app->capability_flags & OS_APP_CAPABILITY_DRIVER_CONTROL) != 0 &&
         !state->driver_control_endpoint) ||
        ((app->capability_flags &
          (OS_APP_CAPABILITY_DESKTOP_CONTROL |
           OS_APP_CAPABILITY_TIME_FORMAT_READ |
           OS_APP_CAPABILITY_APPEARANCE_READ)) != 0 &&
         !state->desktop_session_endpoint) ||
        (data_cap_handle >= 0 &&
         (!data_object ||
          app->runtime != OS_APP_RUNTIME_LINUX_ELF ||
          (app->capability_flags & ~OS_APP_CAPABILITY_APPEARANCE_READ) != 0 ||
          requested_app_permissions != 0 ||
          data_bytes == 0 ||
          data_bytes > app_manager_data_limit(app, data_type_index))))
        return -1;
    const os_builtin_app_launch_policy_v1_t *launch_policy =
        app_manager_find_launch_policy(app);
    if (launch_policy && !app_manager_launch_policy_valid(launch_policy))
        return -1;
    const char *trusted_image = NULL;
    uint64_t image_size = 0;
    const void *image = NULL;
    void *vfs_image = NULL;
    if (!app->module_tag) {
        app_manager_installed_app_t *installed =
            app_manager_find_installed_entry(state, app->entry_id);
        if (!installed || app->runtime != OS_APP_RUNTIME_OS_NATIVE_ELF ||
            app_manager_verify_installed_image(installed, &vfs_image) != 0)
            return -1;
        image = vfs_image;
        image_size = installed->elf_size;
    } else {
        if (boot_module_find(app->module_tag, &trusted_image,
                             &image_size) != 0 || !trusted_image ||
            !image_size ||
            (uintptr_t)trusted_image > UINTPTR_MAX - image_size)
            return -1;
        image = trusted_image;
    }
    if (app->module_tag && app->image_path) {
        if (app->runtime != OS_APP_RUNTIME_OS_NATIVE_ELF ||
            app_manager_read_verified_vfs_image(
                app->image_path, trusted_image, image_size,
                &vfs_image) != 0)
            return -1;
        image = vfs_image;
    }

    const char *argv[OS_APP_LAUNCH_ARGV_CAPACITY] = { app->execfn };
    const char *envp[OS_APP_LAUNCH_ENV_COUNT_MAX] = {0};
    uint64_t envc = launch_policy ? launch_policy->extra_envc : 0U;
    for (uint64_t i = 0; i < envc; ++i)
        envp[i] = launch_policy->extra_envp[i];
    uint64_t argc = 1;
    int settings_installer = app->entry_id == OS_APP_ENTRY_SETTINGS &&
        app->runtime == OS_APP_RUNTIME_LINUX_ELF;
    /* Boot-image-only test marker: legacy QEMU coordinate/keyboard acceptance
     * drives the compact Settings UI. Normal images do not carry this marker,
     * so user launches keep the modern default. The marker grants no
     * capability and only selects an alternate presentation. */
    int settings_compact_ui_test_marker = 0;
    if (settings_installer) {
        const char *marker = 0;
        uint64_t marker_size = 0;
        settings_compact_ui_test_marker =
            boot_module_find("test:settings-compact-ui", &marker,
                             &marker_size) == 0;
    }
    /* Same boot-image-only contract for the legacy File Manager coordinate
     * tests: only a launch of the File Manager receives the compact flag,
     * normal images and launches keep the modern Android-style default. */
    int file_manager_compact_ui_test_marker = 0;
    if (app->entry_id == OS_APP_ENTRY_FILE_MANAGER &&
        app->runtime == OS_APP_RUNTIME_LINUX_ELF) {
        const char *marker = 0;
        uint64_t marker_size = 0;
        file_manager_compact_ui_test_marker =
            boot_module_find("test:file-manager-compact-ui", &marker,
                             &marker_size) == 0;
    }
    int data_handler = data_cap_handle >= 0;
    /* The immutable Task Manager receives the dedicated process metrics
     * endpoint; no other application can inherit it from this launch. */
    int task_manager_metrics =
        app->entry_id == OS_APP_ENTRY_TASK_MANAGER &&
        app->runtime == OS_APP_RUNTIME_LINUX_ELF;
    uint32_t process_metrics_handle = UINT32_MAX;
    char process_metrics_arg[48];
    uint32_t appearance_handle = UINT32_MAX;
    char appearance_arg[48];
    uint32_t base_capability_count =
        (uint32_t)((app->capability_flags &
                    OS_APP_CAPABILITY_DRIVER_CONTROL) != 0) +
        (uint32_t)((app->capability_flags &
                    OS_APP_CAPABILITY_DESKTOP_CONTROL) != 0) +
        (uint32_t)((app->capability_flags &
                    OS_APP_CAPABILITY_TIME_FORMAT_READ) != 0) +
        (uint32_t)((app->capability_flags &
                    OS_APP_CAPABILITY_APPEARANCE_READ) != 0 && !data_handler);
    if (app->capability_flags & OS_APP_CAPABILITY_DRIVER_CONTROL)
        argv[argc++] = "--driver-control-endpoint=0";
    if (app->capability_flags & OS_APP_CAPABILITY_DESKTOP_CONTROL)
        argv[argc++] = (app->capability_flags &
                        OS_APP_CAPABILITY_DRIVER_CONTROL)
            ? "--desktop-endpoint=1" : "--desktop-endpoint=0";
    if (app->capability_flags & OS_APP_CAPABILITY_TIME_FORMAT_READ)
        argv[argc++] = "--time-format-endpoint=0";
    if (app->capability_flags & OS_APP_CAPABILITY_APPEARANCE_READ) {
        appearance_handle = data_handler ? 1U : base_capability_count - 1U;
        if (app_manager_format_cap_argument(
                appearance_arg, sizeof(appearance_arg),
                "--appearance-endpoint=", appearance_handle) != 0 ||
            argc + 1U >= sizeof(argv) / sizeof(argv[0]))
            return -1;
        argv[argc++] = appearance_arg;
    }
    uint32_t settings_manager_handle = UINT32_MAX;
    uint32_t settings_install_broker_handle = UINT32_MAX;
    char settings_manager_arg[48];
    char settings_broker_arg[48];
    if (settings_installer) {
        settings_manager_handle = base_capability_count++;
        settings_install_broker_handle = base_capability_count++;
        if (app_manager_format_cap_argument(
                settings_manager_arg, sizeof(settings_manager_arg),
                "--app-manager-endpoint=", settings_manager_handle) != 0 ||
            app_manager_format_cap_argument(
                settings_broker_arg, sizeof(settings_broker_arg),
                "--app-install-broker=", settings_install_broker_handle) != 0 ||
            argc + 2U >= sizeof(argv) / sizeof(argv[0]))
            return -1;
        argv[argc++] = settings_manager_arg;
        argv[argc++] = settings_broker_arg;
    }
    if (settings_compact_ui_test_marker) {
        if (argc + 1U >= sizeof(argv) / sizeof(argv[0])) return -1;
        argv[argc++] = "--compact-settings-ui";
    }
    if (file_manager_compact_ui_test_marker) {
        if (argc + 1U >= sizeof(argv) / sizeof(argv[0])) return -1;
        argv[argc++] = "--compact-file-manager-ui";
    }
    if (task_manager_metrics && process_metrics_endpoint()) {
        /* Keep this handle assignment in the same order as the capability
         * installation below (after the base and settings handles). */
        process_metrics_handle = base_capability_count++;
        if (app_manager_format_cap_argument(
                process_metrics_arg, sizeof(process_metrics_arg),
                "--process-metrics-endpoint=", process_metrics_handle) != 0 ||
            argc + 1U >= sizeof(argv) / sizeof(argv[0]))
            return -1;
        argv[argc++] = process_metrics_arg;
    }
    uint32_t file_data_broker_handle = UINT32_MAX;
    char file_data_broker_arg[40];
    if (app->capability_flags & OS_APP_CAPABILITY_FILE_DATA_HANDOFF) {
        file_data_broker_handle = base_capability_count++;
        if (app_manager_format_cap_argument(
                file_data_broker_arg, sizeof(file_data_broker_arg),
                "--file-data-broker=", file_data_broker_handle) != 0 ||
            argc + 1U >= sizeof(argv) / sizeof(argv[0]))
            return -1;
        argv[argc++] = file_data_broker_arg;
    }
    uint32_t notification_endpoint_handle = UINT32_MAX;
    uint32_t notification_broker_handle = UINT32_MAX;
    char notification_endpoint_arg[48];
    char notification_broker_arg[48];
    if (requested_app_permissions & OS_APP_CAPABILITY_NOTIFICATION_SEND) {
        if (app->runtime != OS_APP_RUNTIME_LINUX_ELF ||
            !state->desktop_session_endpoint)
            return -1;
        notification_endpoint_handle = base_capability_count++;
        notification_broker_handle = base_capability_count++;
        if (app_manager_format_cap_argument(
                notification_endpoint_arg, sizeof(notification_endpoint_arg),
                "--notification-endpoint=",
                notification_endpoint_handle) != 0 ||
            app_manager_format_cap_argument(
                notification_broker_arg, sizeof(notification_broker_arg),
                "--notification-broker=", notification_broker_handle) != 0 ||
            argc + 2U >= sizeof(argv) / sizeof(argv[0]))
            return -1;
        argv[argc++] = notification_endpoint_arg;
        argv[argc++] = notification_broker_arg;
    }
    uint32_t print_endpoint_handle = UINT32_MAX;
    uint32_t print_broker_handle = UINT32_MAX;
    char print_endpoint_arg[40];
    char print_broker_arg[44];
    char data_cap_arg[40];
    char data_size_arg[44];
    char data_type_arg[44];
    if (requested_app_permissions & OS_APP_CAPABILITY_PRINTER_SUBMIT) {
        print_endpoint_handle = base_capability_count;
        print_broker_handle = print_endpoint_handle + 1U;
        if (app_manager_format_cap_argument(
                print_endpoint_arg, sizeof(print_endpoint_arg),
                "--printer-endpoint=", print_endpoint_handle) != 0 ||
            app_manager_format_cap_argument(
                print_broker_arg, sizeof(print_broker_arg),
                "--printer-memory-broker=", print_broker_handle) != 0)
            return -1;
        if (argc + 2U >= sizeof(argv) / sizeof(argv[0])) return -1;
        argv[argc++] = print_endpoint_arg;
        argv[argc++] = print_broker_arg;
        base_capability_count += 2U;
    }
    uint32_t usb_endpoint_handle = UINT32_MAX;
    uint32_t usb_broker_handle = UINT32_MAX;
    char usb_endpoint_arg[40];
    char usb_broker_arg[44];
    if (requested_app_permissions & OS_APP_CAPABILITY_USB_ACCESS) {
        usb_endpoint_handle = base_capability_count;
        usb_broker_handle = usb_endpoint_handle + 1U;
        if (app_manager_format_cap_argument(
                usb_endpoint_arg, sizeof(usb_endpoint_arg),
                "--usb-endpoint=", usb_endpoint_handle) != 0 ||
            app_manager_format_cap_argument(
                usb_broker_arg, sizeof(usb_broker_arg),
                "--usb-memory-broker=", usb_broker_handle) != 0 ||
            argc + 2U >= sizeof(argv) / sizeof(argv[0]))
            return -1;
        argv[argc++] = usb_endpoint_arg;
        argv[argc++] = usb_broker_arg;
        base_capability_count += 2U;
    }
    if (data_cap_handle >= 0) {
        if (app_manager_format_cap_argument(
                data_cap_arg, sizeof(data_cap_arg),
                "--os-app-data-cap=", 0U) != 0 ||
            app_manager_format_cap_argument(
                data_size_arg, sizeof(data_size_arg),
                "--os-app-data-size=", data_bytes) != 0 ||
            app_manager_format_cap_argument(
                data_type_arg, sizeof(data_type_arg),
                "--os-app-data-type=", data_type_index) != 0 ||
            argc + 3U >= sizeof(argv) / sizeof(argv[0]))
            return -1;
        argv[argc++] = data_cap_arg;
        argv[argc++] = data_size_arg;
        argv[argc++] = data_type_arg;
    }
    if (launch_policy) {
        if (argc + launch_policy->extra_argc >=
            OS_APP_LAUNCH_ARGV_CAPACITY)
            return -1;
        for (uint32_t i = 0; i < launch_policy->extra_argc; ++i)
            argv[argc++] = launch_policy->extra_argv[i];
    }
    uint64_t entry = 0, stack = 0, brk_base = 0, brk_limit = 0;
#if defined(__x86_64__)
    uint64_t address_space = load_elf64_user_image_args(
        image, image_size, app->execfn, argv, argc,
        envc ? envp : NULL, envc,
        &entry, &stack, &brk_base, &brk_limit);
#elif defined(__aarch64__)
    uint64_t address_space = load_elf64_aarch64_image_args(
        image, image_size, app->execfn, argv, argc,
        envc ? envp : NULL, envc,
        app->runtime == OS_APP_RUNTIME_LINUX_ELF
            ? AARCH64_ELF_LOAD_LINUX_PROCESS
            : AARCH64_ELF_LOAD_PROCESS_STACK,
        &entry, &stack, &brk_base, &brk_limit);
#else
    if (vfs_image) kfree(vfs_image);
    return -1;
#endif
    if (vfs_image) kfree(vfs_image);
    if (!address_space) return -1;

    thread_t *process = thread_create_user(
        app->thread_name, entry, stack, address_space, 0, 0);
    if (!process) {
        vmm_destroy_addrspace(address_space);
        return -1;
    }
    int configured = 1;
    if (app->runtime == OS_APP_RUNTIME_LINUX_ELF) {
        /* The File Manager can browse volumes and write only to home.
         * Other applications receive files through capabilities. */
        int file_browse = app->entry_id == OS_APP_ENTRY_FILE_MANAGER &&
            (app->capability_flags & OS_APP_CAPABILITY_FILE_BROWSE) != 0;
#if defined(__x86_64__)
        configured = configured &&
            thread_set_linux_x86_64_abi(process) == 0 &&
            thread_set_linux_x86_64_brk(process, brk_base, brk_limit) == 0 &&
            thread_set_linux_x86_64_vfs_path_root(process, "/lib") == 0 &&
            thread_set_linux_x86_64_vfs_rights(
                process, THREAD_LINUX_VFS_READ) == 0;
#elif defined(__aarch64__)
        configured = configured &&
            thread_set_linux_aarch64_abi(process) == 0 &&
            thread_set_linux_aarch64_brk(process, brk_base, brk_limit) == 0 &&
            thread_set_linux_aarch64_vfs_path_root(process, "/lib") == 0 &&
            thread_set_linux_aarch64_vfs_rights(
                process, THREAD_LINUX_VFS_READ) == 0;
#endif
        if (configured) {
            configured = thread_set_linux_exec_path(process, app->execfn) == 0;
        }
        if (configured && file_browse) {
            static const char *const read_roots[] = {"/lib", "/ext", "/data"};
            static const char *const exec_roots[] = {"/lib"};
            static const char *const write_roots[] = {"/ext/home", "/data/home"};
            configured = thread_set_linux_vfs_scoped_roots(
                process, read_roots, 3, exec_roots, 1, write_roots, 2) == 0;
        } else if (configured && settings_installer)
            configured = thread_set_linux_vfs_data_root(
                process, 0, "/data") == 0;
        if (configured && launch_policy &&
            (launch_policy->read_root_count ||
             launch_policy->exec_root_count ||
             launch_policy->write_root_count))
            configured = thread_set_linux_vfs_scoped_roots(
                process, launch_policy->read_roots,
                launch_policy->read_root_count, launch_policy->exec_roots,
                launch_policy->exec_root_count, launch_policy->write_roots,
                launch_policy->write_root_count) == 0;
        configured = configured &&
            thread_set_linux_wayland_socket_rights(
                process, THREAD_LINUX_WAYLAND_CONNECT) == 0;
        uint32_t effective_flags =
            app->capability_flags | requested_app_permissions;
        uint8_t network_rights = 0;
        if (effective_flags & OS_APP_CAPABILITY_NETWORK_CONNECT)
            network_rights |= THREAD_LINUX_NETWORK_CONNECT;
        if (effective_flags & OS_APP_CAPABILITY_NETWORK_LISTEN)
            network_rights |= THREAD_LINUX_NETWORK_LISTEN;
        if (configured && network_rights)
            configured = thread_set_linux_network_rights(
                process, network_rights) == 0;
    }
    int next_cap_handle = 0;
    if (configured &&
        (app->capability_flags & OS_APP_CAPABILITY_DRIVER_CONTROL)) {
        int control_handle = cap_install(
            process, OBJ_ENDPOINT, state->driver_control_endpoint,
            CAP_READ | CAP_WRITE);
        configured = control_handle == next_cap_handle++;
    }
    if (configured &&
        (app->capability_flags & OS_APP_CAPABILITY_DESKTOP_CONTROL)) {
        int desktop_handle = cap_install(
            process, OBJ_ENDPOINT, state->desktop_session_endpoint,
            CAP_READ | CAP_WRITE);
        configured = desktop_handle == next_cap_handle++;
    }
    if (configured &&
        (app->capability_flags & OS_APP_CAPABILITY_TIME_FORMAT_READ)) {
        int time_format_handle = cap_install(
            process, OBJ_ENDPOINT, state->desktop_session_endpoint,
            CAP_READ | CAP_WRITE);
        configured = time_format_handle == next_cap_handle++;
    }
    if (configured && !data_handler &&
        (app->capability_flags & OS_APP_CAPABILITY_APPEARANCE_READ)) {
        int appearance_handle_installed = cap_install(
            process, OBJ_ENDPOINT, state->desktop_session_endpoint,
            CAP_READ | CAP_WRITE);
        configured = appearance_handle_installed == (int)appearance_handle &&
                     appearance_handle_installed == next_cap_handle++;
    }
    if (configured && settings_installer) {
        int manager_handle = cap_install(
            process, OBJ_ENDPOINT, state->server_endpoint,
            CAP_READ | CAP_WRITE);
        configured = manager_handle == (int)settings_manager_handle &&
                     manager_handle == next_cap_handle++;
        if (configured) {
            struct memobj_quota *quota = memobj_broker_create(
                MEMOBJ_MAX_OBJECT_PAGES);
            if (!quota) {
                configured = 0;
            } else {
                int broker_handle = cap_install(
                    process, OBJ_MEM_BROKER, quota, CAP_WRITE);
                memobj_broker_release(quota);
                configured = broker_handle ==
                                 (int)settings_install_broker_handle &&
                             broker_handle == next_cap_handle++;
            }
        }
    }
    if (configured && task_manager_metrics &&
        process_metrics_handle != UINT32_MAX && process_metrics_endpoint()) {
        int metrics_handle = cap_install(
            process, OBJ_ENDPOINT, process_metrics_endpoint(),
            CAP_READ | CAP_WRITE);
        configured = metrics_handle == (int)process_metrics_handle &&
                     metrics_handle == next_cap_handle++;
    }
    if (configured &&
        (app->capability_flags & OS_APP_CAPABILITY_FILE_DATA_HANDOFF)) {
        /* The trusted File Manager uses this broker for bounded text handoff
         * and for importing up to 8 MiB of a validated wallpaper BMP. The
         * Desktop Session service still enforces the exact import limit. */
        struct memobj_quota *quota = memobj_broker_create(2048U);
        if (!quota) {
            configured = 0;
        } else {
            int broker_handle = cap_install(
                process, OBJ_MEM_BROKER, quota, CAP_WRITE);
            memobj_broker_release(quota);
            configured = broker_handle == (int)file_data_broker_handle &&
                         broker_handle == next_cap_handle++;
        }
    }
    if (configured &&
        (requested_app_permissions & OS_APP_CAPABILITY_NOTIFICATION_SEND)) {
        int endpoint_handle = cap_install(
            process, OBJ_ENDPOINT, state->desktop_session_endpoint,
            CAP_WRITE);
        configured = endpoint_handle ==
                         (int)notification_endpoint_handle &&
                     endpoint_handle == next_cap_handle++;
        if (configured) {
            struct memobj_quota *quota = memobj_broker_create(1U);
            if (!quota) {
                configured = 0;
            } else {
                int broker_handle = cap_install(
                    process, OBJ_MEM_BROKER, quota, CAP_WRITE);
                memobj_broker_release(quota);
                configured = broker_handle ==
                                 (int)notification_broker_handle &&
                             broker_handle == next_cap_handle++;
            }
        }
    }
    if (configured &&
        (requested_app_permissions & OS_APP_CAPABILITY_PRINTER_SUBMIT)) {
        int endpoint_handle = cap_install(
            process, OBJ_ENDPOINT, state->printer_service_endpoint, CAP_WRITE);
        configured = endpoint_handle == (int)print_endpoint_handle;
        if (configured) {
            struct memobj_quota *quota = memobj_broker_create(
                OS_PRINTER_MEMORY_QUOTA_PAGES);
            if (!quota) {
                configured = 0;
            } else {
                int broker_handle = cap_install(
                    process, OBJ_MEM_BROKER, quota, CAP_WRITE);
                memobj_broker_release(quota);
                configured = broker_handle == (int)print_broker_handle;
            }
        }
    }
    if (configured &&
        (requested_app_permissions & OS_APP_CAPABILITY_USB_ACCESS)) {
        int endpoint_handle = cap_install(
            process, OBJ_ENDPOINT, state->printer_service_endpoint,
            CAP_READ | CAP_WRITE);
        configured = endpoint_handle == (int)usb_endpoint_handle &&
                     endpoint_handle == next_cap_handle++;
        if (configured) {
            struct memobj_quota *quota = memobj_broker_create(
                OS_USB_HOST_MEMORY_QUOTA_PAGES);
            if (!quota) {
                configured = 0;
            } else {
                int broker_handle = cap_install(
                    process, OBJ_MEM_BROKER, quota, CAP_WRITE);
                memobj_broker_release(quota);
                configured = broker_handle == (int)usb_broker_handle &&
                             broker_handle == next_cap_handle++;
            }
        }
    }
    if (configured && data_cap_handle >= 0) {
        thread_t *manager = sched_current();
        /* Keep the resolve/revoke/transfer transaction atomic against a
         * concurrent parent revoke. The caller's retained data_object pins
         * the frames across this function's earlier unlocked VFS/ELF work. */
        sched_lock();
        memobj_t *current = cap_resolve_rights(
            manager, data_cap_handle, OBJ_MEMOBJ, CAP_READ | CAP_GRANT);
        configured = current == data_object;
        /* Move requires GRANT and an exact rights match. Remove WRITE first,
         * move READ|GRANT, then remove GRANT in the destination before it
         * starts. The move preserves the capability tree under sched_lock. */
        if (configured)
            configured = cap_revoke(manager, data_cap_handle, CAP_WRITE) == 0;
        if (configured) {
            int destination_handle = cap_transfer(manager, process,
                data_cap_handle, CAP_READ | CAP_GRANT, 1);
            /* The data capability is installed at handle 0; a data handler
             * may additionally receive only an appearance endpoint at
             * handle 1. */
            configured = destination_handle == 0 &&
                cap_revoke(process, destination_handle, CAP_GRANT) == 0;
        }
        sched_unlock();
    }
    if (configured && data_handler &&
        (app->capability_flags & OS_APP_CAPABILITY_APPEARANCE_READ)) {
        int appearance_handle_installed = cap_install(
            process, OBJ_ENDPOINT, state->desktop_session_endpoint,
            CAP_READ | CAP_WRITE);
        configured = appearance_handle_installed == (int)appearance_handle &&
                     appearance_handle_installed == 1;
        if (configured) next_cap_handle = 2;
    }
    if (!configured) {
        app_manager_abort_process(process);
        return -1;
    }

    uint64_t instance_id = state->next_instance_id++;
    if (instance_id == 0) {
        instance_id = state->next_instance_id++;
    }
    if (state->next_instance_id == 0) state->next_instance_id = 1;
    uint64_t process_group_id = process->group_id
        ? process->group_id : process->id;
    if (process_group_id > INT32_MAX ||
        app_manager_record_instance(state, instance_id,
                                    process_group_id, app->entry_id) != 0) {
        app_manager_abort_process(process);
        return -1;
    }
    if (thread_start(process) != 0) {
        app_manager_forget_instance(state, process_group_id);
        app_manager_abort_process(process);
        return -1;
    }
    *instance_id_out = instance_id;
    *process_group_id_out = process_group_id;
    kprintf("app-manager: launched %s instance %lu (thread %lu)\n",
            app->application_id, instance_id, process->id);
    return 0;
}

static _Noreturn void app_manager_server(void *argument) {
    app_manager_state_t *state = argument;
    if (!state || state->server_endpoint_handle < 0)
        kpanic("app-manager: invalid server state");

    for (;;) {
        ipc_msg_t request = {0};
        if (endpoint_recv(sched_current(), state->server_endpoint_handle,
                          &request) != 0)
            thread_exit();
        int kernel_exit_wakeup =
            request.label == APP_MANAGER_INTERNAL_GROUP_EXIT_LABEL &&
            request.sender_group_id == 0 && request.cap_handle == -1 &&
            request.cap_rights == 0 && request.cap_flags == 0 &&
            request.reserved == 0;
        app_manager_service_pending_exit_wakeup(state);
        if (kernel_exit_wakeup) continue;
        ipc_msg_t reply = {0};
        reply.label = OS_APP_MANAGER_REPLY_LABEL;
        reply.cap_handle = -1;
        reply.data[0] = OS_APP_MANAGER_STATUS_INVALID;

        if (request.label == OS_APP_MANAGER_REQUEST_LABEL &&
            request.data[0] == OS_APP_MANAGER_OP_LAUNCH_DATA_HANDLER) {
            uint32_t data_type_index = (uint32_t)(request.data[2] >> 32);
            uint32_t data_bytes = (uint32_t)request.data[2];
            const os_builtin_app_entry_v1_t *app =
                app_manager_find_entry(request.data[1]);
            thread_t *manager = sched_current();
            app_manager_memobj_snapshot_t data_snapshot = {0};
            int valid_cap = request.cap_flags == IPC_CAP_PRESENT &&
                request.cap_handle >= 0 &&
                (uint32_t)request.cap_handle < CAP_HANDLE_LIMIT &&
                request.cap_rights == (CAP_READ | CAP_GRANT) &&
                request.reserved == 0;
            if (valid_cap)
                valid_cap = app_manager_memobj_snapshot(
                    manager, request.cap_handle, CAP_READ | CAP_GRANT, 0,
                    &data_snapshot) == 0;
            if (!valid_cap || !app || !data_bytes ||
                data_bytes > app_manager_data_limit(app, data_type_index)) {
                reply.data[0] = app ? OS_APP_MANAGER_STATUS_INVALID
                                    : OS_APP_MANAGER_STATUS_NOT_FOUND;
            } else if (data_snapshot.pages != ((uint64_t)data_bytes + 4095U) / 4096U) {
                reply.data[0] = OS_APP_MANAGER_STATUS_INVALID;
            } else {
                uint64_t instance_id = 0;
                uint64_t process_group_id = 0;
                if (app_manager_launch_entry(
                        state, app, 0, request.cap_handle,
                        data_snapshot.object, data_bytes, data_type_index,
                        &instance_id, &process_group_id) == 0) {
                    reply.data[0] = OS_APP_MANAGER_STATUS_OK;
                    reply.data[1] = instance_id;
                    reply.data[2] = process_group_id;
                } else {
                    reply.data[0] = OS_APP_MANAGER_STATUS_UNAVAILABLE;
                }
            }
            app_manager_memobj_snapshot_release(&data_snapshot);
        } else if (request.label == OS_APP_MANAGER_REQUEST_LABEL &&
                   request.data[0] == OS_APP_MANAGER_OP_INSTALL_PACKAGE) {
            thread_t *manager = sched_current();
            app_manager_memobj_snapshot_t package_snapshot = {0};
            int valid_cap = request.cap_flags == IPC_CAP_PRESENT &&
                request.cap_handle >= 0 &&
                (uint32_t)request.cap_handle < CAP_HANDLE_LIMIT &&
                request.cap_rights == (CAP_READ | CAP_GRANT) &&
                request.reserved == 0 &&
                request.data[1] >= sizeof(os_app_manager_sideload_v1_t) &&
                request.data[1] <= sizeof(os_app_manager_sideload_v1_t) +
                    OS_APP_MANAGER_INSTALL_MAX_ELF_BYTES &&
                request.data[2] ==
                    OS_APP_MANAGER_INSTALL_USER_CONFIRMED &&
                app_manager_sender_is_settings(
                    state, request.sender_group_id);
            if (valid_cap)
                valid_cap = app_manager_memobj_snapshot(
                    manager, request.cap_handle, CAP_READ | CAP_GRANT, 1,
                    &package_snapshot) == 0;
            if (!valid_cap || !package_snapshot.object ||
                package_snapshot.external_pages ||
                package_snapshot.writable_mappings ||
                package_snapshot.dma_mappings ||
                package_snapshot.pages == 0 ||
                package_snapshot.pages > MEMOBJ_MAX_OBJECT_PAGES ||
                request.data[1] > package_snapshot.pages * PAGE_SIZE) {
                reply.data[0] = OS_APP_MANAGER_STATUS_INVALID;
            } else {
                size_t payload_size = (size_t)request.data[1];
                const void *payload = (const void *)pmm_phys_to_virt(
                    package_snapshot.phys);
                uint64_t entry_id = 0;
                reply.data[0] = app_manager_install_sideload(
                    state, payload, payload_size, &entry_id);
                if (reply.data[0] == OS_APP_MANAGER_STATUS_OK) {
                    app_manager_installed_catalog_changed(state);
                    reply.data[1] = entry_id;
                }
            }
            app_manager_memobj_snapshot_release(&package_snapshot);
        } else if (request.label == OS_APP_MANAGER_REQUEST_LABEL &&
                   request.data[0] ==
                       OS_APP_MANAGER_OP_UNINSTALL_PACKAGE) {
            if (request.cap_flags != 0 || request.cap_rights != 0 ||
                request.cap_handle >= 0 || request.reserved != 0 ||
                request.data[1] == 0 || request.data[2] != 0 ||
                !app_manager_sender_is_settings(
                    state, request.sender_group_id)) {
                reply.data[0] = OS_APP_MANAGER_STATUS_INVALID;
            } else {
                reply.data[0] = app_manager_uninstall_sideload(
                    state, request.data[1]);
                if (reply.data[0] == OS_APP_MANAGER_STATUS_OK) {
                    reply.data[1] = request.data[1];
                }
            }
        } else if (request.label == OS_APP_MANAGER_REQUEST_LABEL &&
                   request.data[0] ==
                       OS_APP_MANAGER_OP_ENUMERATE_INSTALLED) {
            if (request.cap_flags != 0 || request.cap_rights != 0 ||
                request.cap_handle >= 0 || request.reserved != 0 ||
                request.data[1] != 0 || request.data[2] != 0 ||
                !app_manager_sender_is_desktop_launcher(
                    state, request.sender_group_id)) {
                reply.data[0] = OS_APP_MANAGER_STATUS_INVALID;
            } else if (app_manager_installed_snapshot_create(
                           state, sched_current(), &reply) != 0) {
                reply.data[0] = OS_APP_MANAGER_STATUS_UNAVAILABLE;
            }
        } else if (request.label == OS_APP_MANAGER_REQUEST_LABEL &&
                   request.data[0] ==
                       OS_APP_MANAGER_OP_QUERY_INSTALLED) {
            app_manager_installed_app_t *installed =
                app_manager_find_installed_entry(state, request.data[1]);
            if (request.cap_flags != 0 || request.cap_rights != 0 ||
                request.cap_handle >= 0 || request.reserved != 0 ||
                request.data[1] == 0 || request.data[2] != 0 ||
                !app_manager_sender_is_settings(
                    state, request.sender_group_id)) {
                reply.data[0] = OS_APP_MANAGER_STATUS_INVALID;
            } else if (!installed) {
                reply.data[0] = OS_APP_MANAGER_STATUS_NOT_FOUND;
            } else {
                reply.data[0] = OS_APP_MANAGER_STATUS_OK;
                reply.data[1] = installed->entry.entry_id;
                reply.data[2] = installed->elf_size;
            }
        } else if (request.label == OS_APP_MANAGER_REQUEST_LABEL &&
                   request.cap_flags == 0 && request.cap_rights == 0 &&
                   request.cap_handle < 0) {
            if (request.data[0] == OS_APP_MANAGER_OP_LAUNCH) {
                if (request.data[2] > UINT32_MAX) {
                    reply.data[0] = OS_APP_MANAGER_STATUS_INVALID;
                } else if (!app_manager_find_entry(request.data[1])) {
                    reply.data[0] = OS_APP_MANAGER_STATUS_NOT_FOUND;
                } else {
                    uint64_t instance_id = 0;
                    uint64_t process_group_id = 0;
                    const os_builtin_app_entry_v1_t *app =
                        app_manager_find_entry(request.data[1]);
                    if (app_manager_launch_entry(state, app,
                                                 (uint32_t)request.data[2],
                                                 -1, NULL, 0, 0,
                                                 &instance_id,
                                                 &process_group_id) == 0) {
                        reply.data[0] = OS_APP_MANAGER_STATUS_OK;
                        reply.data[1] = instance_id;
                        reply.data[2] = process_group_id;
                    } else {
                        reply.data[0] = OS_APP_MANAGER_STATUS_UNAVAILABLE;
                    }
                }
            } else if (request.data[0] ==
                       OS_APP_MANAGER_OP_LOOKUP_INSTANCE) {
                uint64_t process_group_id = request.data[1];
                if (request.data[2] != 0 || !process_group_id ||
                    process_group_id > INT32_MAX) {
                    reply.data[0] = OS_APP_MANAGER_STATUS_INVALID;
                } else {
                    uint64_t instance_id =
                        app_manager_find_instance_for_process(
                            state, process_group_id);
                    if (instance_id) {
                        reply.data[0] = OS_APP_MANAGER_STATUS_OK;
                        reply.data[1] = instance_id;
                        reply.data[2] = process_group_id;
                    } else {
                        reply.data[0] = OS_APP_MANAGER_STATUS_NOT_FOUND;
                    }
                }
            } else if (request.data[0] ==
                       OS_APP_MANAGER_OP_LOOKUP_INSTANCE_APP) {
                uint64_t process_group_id = request.data[1];
                if (request.data[2] != 0 || !process_group_id ||
                    process_group_id > INT32_MAX) {
                    reply.data[0] = OS_APP_MANAGER_STATUS_INVALID;
                } else {
                    uint64_t instance_id = 0;
                    uint64_t app_entry_id = 0;
                    if (app_manager_find_instance_app_for_process(
                            state, process_group_id, &instance_id,
                            &app_entry_id) == 0) {
                        reply.data[0] = OS_APP_MANAGER_STATUS_OK;
                        reply.data[1] = instance_id;
                        reply.data[2] = app_entry_id;
                    } else {
                        reply.data[0] = OS_APP_MANAGER_STATUS_NOT_FOUND;
                    }
                }
            } else if (request.data[0] ==
                       OS_APP_MANAGER_OP_TERMINATE_INSTANCE) {
                reply.data[0] = request.data[2] == 0
                    ? app_manager_terminate_instance(state, request.data[1])
                    : OS_APP_MANAGER_STATUS_INVALID;
                if (reply.data[0] == OS_APP_MANAGER_STATUS_OK)
                    reply.data[1] = request.data[1];
            } else if (request.data[0] ==
                       OS_APP_MANAGER_OP_TERMINATE_APP_INSTANCES) {
                const os_builtin_app_entry_v1_t *app =
                    app_manager_find_entry(request.data[1]);
                if (request.data[2] != 0 || !app ||
                    app->entry_id != request.data[1] ||
                    app->entry_id >= 0x8000000000000000ULL) {
                    reply.data[0] = OS_APP_MANAGER_STATUS_INVALID;
                } else {
                    reply.data[0] = app_manager_terminate_app_instances(
                        state, request.data[1]);
                }
            } else if (request.data[0] ==
                       OS_APP_MANAGER_OP_QUERY_EXIT_STATUS) {
                int32_t exit_status = 0;
                uint64_t app_entry_id = 0;
                reply.data[0] = request.data[2] == 0
                    ? app_manager_query_exit_status(
                          state, request.data[1], &exit_status,
                          &app_entry_id)
                    : OS_APP_MANAGER_STATUS_INVALID;
                if (reply.data[0] == OS_APP_MANAGER_STATUS_OK) {
                    reply.data[1] = (uint64_t)(int64_t)exit_status;
                    reply.data[2] = app_entry_id;
                } else if (reply.data[0] == OS_APP_MANAGER_STATUS_RUNNING ||
                           reply.data[0] == OS_APP_MANAGER_STATUS_EXITED) {
                    reply.data[1] = 0;
                    reply.data[2] = app_entry_id;
                }
            }
        }
        if ((request.cap_flags & IPC_CAP_PRESENT) && request.cap_handle >= 0)
            app_manager_revoke_cap(sched_current(), request.cap_handle,
                                   CAP_READ | CAP_WRITE | CAP_GRANT |
                                       CAP_DMA | CAP_INPUT);
        long reply_rc = endpoint_reply(sched_current(),
                                       state->server_endpoint_handle,
                                       &reply);
        if (reply_rc != 0) {
            if ((reply.cap_flags & IPC_CAP_PRESENT) &&
                reply.cap_handle >= 0)
                app_manager_revoke_cap(sched_current(), reply.cap_handle,
                                       CAP_READ | CAP_GRANT);
            kprintf("app-manager: endpoint reply failed op=%lu status=%lu rc=%ld\n",
                    request.data[0], reply.data[0], reply_rc);
        }
    }
}

endpoint_t *app_manager_start(endpoint_t *driver_control_endpoint,
                              endpoint_t *desktop_session_endpoint,
                              endpoint_t *printer_service_endpoint,
                              uint64_t desktop_launcher_group_id) {
    if (!driver_control_endpoint || !desktop_session_endpoint ||
        !printer_service_endpoint || !desktop_launcher_group_id)
        return NULL;
    endpoint_t *manager_endpoint = endpoint_create();
    if (!manager_endpoint) return NULL;

    memset(&g_app_manager, 0, sizeof(g_app_manager));
    g_app_manager.next_instance_id = 1;
    g_app_manager.server_endpoint_handle = -1;
    g_app_manager.server_endpoint = manager_endpoint;
    g_app_manager.driver_control_endpoint = driver_control_endpoint;
    g_app_manager.desktop_session_endpoint = desktop_session_endpoint;
    g_app_manager.printer_service_endpoint = printer_service_endpoint;
    g_app_manager.desktop_launcher_group_id = desktop_launcher_group_id;
    g_app_manager.installed_catalog_generation = 1U;
    g_app_manager.instance_generation = 1U;
    if (process_metrics_start() != 0)
        kprintf("app-manager: process metrics service unavailable\n");
    if (app_manager_restore_installed_apps(&g_app_manager) != 0)
        kprintf("app-manager: installed app registry could not be restored\n");

    thread_t *server = thread_create("os-app-manager", app_manager_server,
                                     &g_app_manager);
    if (!server) {
        endpoint_release(manager_endpoint);
        return NULL;
    }
    g_app_manager.server_endpoint_handle = cap_install(
        server, OBJ_ENDPOINT, manager_endpoint, CAP_READ | CAP_WRITE);
    int control_endpoint_handle = cap_install(
        server, OBJ_ENDPOINT, driver_control_endpoint, CAP_READ | CAP_WRITE);
    /* Pin the desktop endpoint for the kernel-side app launcher, which keeps
     * its endpoint object pointer in g_app_manager for future launches. */
    int desktop_endpoint_handle = cap_install(
        server, OBJ_ENDPOINT, desktop_session_endpoint,
        CAP_READ | CAP_WRITE);
    int printer_endpoint_handle = cap_install(
        server, OBJ_ENDPOINT, printer_service_endpoint,
        CAP_READ | CAP_WRITE);
    if (g_app_manager.server_endpoint_handle != 0 ||
        control_endpoint_handle != 1 ||
        desktop_endpoint_handle != 2 ||
        printer_endpoint_handle != 3 ||
        thread_start(server) != 0) {
        endpoint_release(manager_endpoint);
        return NULL;
    }
    for (uint32_t i = 0; i < OS_BUILTIN_SERVICE_COUNT; ++i) {
        uint64_t instance_id = 0;
        uint64_t process_group_id = 0;
        if (app_manager_launch_entry(&g_app_manager, &g_builtin_services[i],
                                     0, -1, NULL, 0, 0,
                                     &instance_id, &process_group_id) != 0)
            kprintf("app-manager: system service %s unavailable\n",
                    g_builtin_services[i].application_id);
    }
    return manager_endpoint;
}
