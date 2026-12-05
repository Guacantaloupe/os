#include <stdint.h>

#include "app_manager.h"
#include "boot.h"
#include "drivers/manager.h"
#include "kprintf.h"
#include "mm/kmalloc.h"
#include "mm/vmm.h"
#include "obj/cap.h"
#include "obj/memobj.h"
#include "sched/sched.h"
#include "storage/vfs.h"
#include "syscall/syscall.h"
#include "string.h"
#include "../include/abi/app_manager.h"
#include "../include/abi/os_app_catalog.h"
#include "../include/abi/desktop_session.h"
#include "../include/abi/linux_ipc.h"
#include "../include/abi/usb_printer.h"

/* One live manager record per possible user thread group. The scheduler is
 * still the final authority and may reject launches sooner when other user
 * threads consume its bounded table. */
#define APP_MANAGER_INSTANCE_LIMIT THREAD_USER_TABLE_LIMIT
#define APP_MANAGER_COMPLETED_LIMIT 64U
#define APP_MANAGER_INTERNAL_GROUP_EXIT_LABEL 0x4F53415050455831ULL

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
    uint64_t next_instance_id;
    int server_endpoint_handle;
    endpoint_t *server_endpoint;
    endpoint_t *driver_control_endpoint;
    endpoint_t *desktop_session_endpoint;
    endpoint_t *printer_service_endpoint;
    app_manager_instance_t instances[APP_MANAGER_INSTANCE_LIMIT];
    app_manager_completed_instance_t completed[APP_MANAGER_COMPLETED_LIMIT];
    uint32_t completed_cursor;
    uint8_t exit_wakeup_pending;
} app_manager_state_t;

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
    return NULL;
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

static int app_manager_launch_entry(app_manager_state_t *state,
                                    const os_builtin_app_entry_v1_t *app,
                                    uint32_t requested_app_permissions,
                                    int data_cap_handle,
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
           OS_APP_CAPABILITY_TIME_FORMAT_READ)) != 0 ||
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
        (app->runtime != OS_APP_RUNTIME_LINUX_ELF &&
         app->runtime != OS_APP_RUNTIME_OS_NATIVE_ELF) ||
        (((app->capability_flags | requested_app_permissions) &
          (OS_APP_CAPABILITY_NETWORK_CONNECT |
           OS_APP_CAPABILITY_NETWORK_LISTEN)) &&
         app->runtime != OS_APP_RUNTIME_LINUX_ELF) ||
        ((requested_app_permissions & OS_APP_CAPABILITY_PRINTER_SUBMIT) &&
         (app->runtime != OS_APP_RUNTIME_LINUX_ELF ||
          !state->printer_service_endpoint)) ||
        ((app->capability_flags & OS_APP_CAPABILITY_DRIVER_CONTROL) != 0 &&
         !state->driver_control_endpoint) ||
        ((app->capability_flags &
          (OS_APP_CAPABILITY_DESKTOP_CONTROL |
           OS_APP_CAPABILITY_TIME_FORMAT_READ)) != 0 &&
         !state->desktop_session_endpoint) ||
        (data_cap_handle >= 0 &&
         (app->runtime != OS_APP_RUNTIME_LINUX_ELF ||
          app->capability_flags != 0 || requested_app_permissions != 0 ||
          data_bytes == 0 || data_bytes > 4096U ||
          !app_manager_entry_handles_data(app, data_type_index))))
        return -1;
    const char *trusted_image = NULL;
    uint64_t image_size = 0;
    if (boot_module_find(app->module_tag, &trusted_image,
                         &image_size) != 0 || !trusted_image || !image_size ||
        (uintptr_t)trusted_image > UINTPTR_MAX - image_size)
        return -1;
    const char *image = trusted_image;
    void *vfs_image = NULL;
    if (app->image_path) {
        if (app->runtime != OS_APP_RUNTIME_OS_NATIVE_ELF ||
            app_manager_read_verified_vfs_image(
                app->image_path, trusted_image, image_size,
                &vfs_image) != 0)
            return -1;
        image = vfs_image;
    }

    const char *argv[8] = { app->execfn, NULL, NULL, NULL,
                            NULL, NULL, NULL, NULL };
    uint64_t argc = 1;
    uint32_t base_capability_count =
        (uint32_t)((app->capability_flags &
                    OS_APP_CAPABILITY_DRIVER_CONTROL) != 0) +
        (uint32_t)((app->capability_flags &
                    OS_APP_CAPABILITY_DESKTOP_CONTROL) != 0) +
        (uint32_t)((app->capability_flags &
                    OS_APP_CAPABILITY_TIME_FORMAT_READ) != 0);
    if (app->capability_flags & OS_APP_CAPABILITY_DRIVER_CONTROL)
        argv[argc++] = "--driver-control-endpoint=0";
    if (app->capability_flags & OS_APP_CAPABILITY_DESKTOP_CONTROL)
        argv[argc++] = (app->capability_flags &
                        OS_APP_CAPABILITY_DRIVER_CONTROL)
            ? "--desktop-endpoint=1" : "--desktop-endpoint=0";
    if (app->capability_flags & OS_APP_CAPABILITY_TIME_FORMAT_READ)
        argv[argc++] = "--time-format-endpoint=0";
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
        argv[argc++] = print_endpoint_arg;
        argv[argc++] = print_broker_arg;
    }
    if (data_cap_handle >= 0) {
        if (app_manager_format_cap_argument(
                data_cap_arg, sizeof(data_cap_arg),
                "--os-app-data-cap=", (uint32_t)data_cap_handle) != 0 ||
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
    uint64_t entry = 0, stack = 0, brk_base = 0, brk_limit = 0;
#if defined(__x86_64__)
    uint64_t address_space = load_elf64_user_image_args(
        image, image_size, app->execfn, argv, argc, NULL, 0,
        &entry, &stack, &brk_base, &brk_limit);
#elif defined(__aarch64__)
    uint64_t address_space = load_elf64_aarch64_image_args(
        image, image_size, app->execfn, argv, argc, NULL, 0,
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
        /* App Manager children need dynamic runtime files, not broad VFS
         * path access. Only the built-in File Manager receives read-only
         * /ext and /data roots for browsing; other files are passed as caps. */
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
        if (configured && file_browse)
            configured = thread_set_linux_vfs_data_root(
                process, 0, "/ext") == 0 &&
                thread_set_linux_vfs_data_root(
                    process, 1, "/data") == 0;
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
    if (configured &&
        (app->capability_flags & OS_APP_CAPABILITY_FILE_DATA_HANDOFF)) {
        struct memobj_quota *quota = memobj_broker_create(1U);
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
    if (configured && data_cap_handle >= 0) {
        thread_t *manager = sched_current();
        /* First remove all delegation and write authority. Moving the
         * remaining read-only root capability avoids a revoke path from the
         * compositor's writable snapshot into the handler's capability. */
        configured = cap_revoke(manager, data_cap_handle,
                                CAP_WRITE | CAP_GRANT) == 0;
        if (configured)
            configured = cap_transfer(manager, process, data_cap_handle,
                                      CAP_READ, 1) == 0;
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
            int valid_cap = request.cap_flags == IPC_CAP_PRESENT &&
                request.cap_handle >= 0 &&
                (uint32_t)request.cap_handle < CAP_HANDLE_LIMIT &&
                request.cap_rights == (CAP_READ | CAP_GRANT) &&
                request.reserved == 0 &&
                cap_resolve_rights(manager, request.cap_handle, OBJ_MEMOBJ,
                                   CAP_READ | CAP_GRANT) != NULL;
            if (!valid_cap || !app || !data_bytes || data_bytes > 4096U ||
                !app_manager_entry_handles_data(app, data_type_index)) {
                reply.data[0] = app ? OS_APP_MANAGER_STATUS_INVALID
                                    : OS_APP_MANAGER_STATUS_NOT_FOUND;
            } else {
                memobj_t *object = cap_resolve_rights(
                    manager, request.cap_handle, OBJ_MEMOBJ,
                    CAP_READ | CAP_GRANT);
                if (!object || !object->pages || object->pages > 1U ||
                    data_bytes > object->pages * 4096U) {
                    reply.data[0] = OS_APP_MANAGER_STATUS_INVALID;
                } else {
                    uint64_t instance_id = 0;
                    uint64_t process_group_id = 0;
                    if (app_manager_launch_entry(
                            state, app, 0, request.cap_handle, data_bytes,
                            data_type_index, &instance_id,
                            &process_group_id) == 0) {
                        reply.data[0] = OS_APP_MANAGER_STATUS_OK;
                        reply.data[1] = instance_id;
                        reply.data[2] = process_group_id;
                    } else {
                        reply.data[0] = OS_APP_MANAGER_STATUS_UNAVAILABLE;
                    }
                }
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
                                                 -1, 0, 0,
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
            (void)cap_revoke(sched_current(), request.cap_handle,
                             CAP_READ | CAP_WRITE | CAP_GRANT |
                                 CAP_DMA | CAP_INPUT);
        long reply_rc = endpoint_reply(sched_current(),
                                       state->server_endpoint_handle,
                                       &reply);
        if (reply_rc != 0) {
            kprintf("app-manager: endpoint reply failed op=%lu status=%lu rc=%ld\n",
                    request.data[0], reply.data[0], reply_rc);
        }
    }
}

endpoint_t *app_manager_start(endpoint_t *driver_control_endpoint,
                              endpoint_t *desktop_session_endpoint,
                              endpoint_t *printer_service_endpoint) {
    if (!driver_control_endpoint || !desktop_session_endpoint ||
        !printer_service_endpoint) return NULL;
    endpoint_t *manager_endpoint = endpoint_create();
    if (!manager_endpoint) return NULL;

    memset(&g_app_manager, 0, sizeof(g_app_manager));
    g_app_manager.next_instance_id = 1;
    g_app_manager.server_endpoint_handle = -1;
    g_app_manager.server_endpoint = manager_endpoint;
    g_app_manager.driver_control_endpoint = driver_control_endpoint;
    g_app_manager.desktop_session_endpoint = desktop_session_endpoint;
    g_app_manager.printer_service_endpoint = printer_service_endpoint;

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
                                     0, -1, 0, 0,
                                     &instance_id, &process_group_id) != 0)
            kprintf("app-manager: system service %s unavailable\n",
                    g_builtin_services[i].application_id);
    }
    return manager_endpoint;
}
