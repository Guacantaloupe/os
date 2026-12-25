#include <stdint.h>

#include "process_metrics.h"
#include "app_manager.h"
#include "kprintf.h"
#include "mm/kmalloc.h"
#include "mm/pmm.h"
#include "obj/cap.h"
#include "obj/endpoint.h"
#include "obj/memobj.h"
#include "sched/sched.h"
#include "string.h"
#include "../include/abi/app_manager.h"
#include "../include/abi/ipc.h"
#include "../include/abi/os_app_catalog.h"
#include "../include/abi/process_metrics.h"
#include "../include/abi/syscall.h"

/* Dedicated Task Manager service. It reads only the App Manager live instance
 * table and immutable boot catalogs; installed-app strings are resolved by the
 * Task Manager through the Desktop Session app catalog. Termination uses the
 * App Manager's opaque instance table as the authority boundary, so callers
 * cannot name arbitrary PIDs or process groups. */

static endpoint_t *g_process_metrics_endpoint;
static int g_process_metrics_handle = -1;

_Static_assert(OS_PROCESS_METRICS_CPU_TICK_HZ == KERNEL_CLOCK_TICK_HZ,
               "process metrics tick rate must match the scheduler clock");

endpoint_t *process_metrics_endpoint(void) {
    return g_process_metrics_endpoint;
}

static void process_metrics_revoke_cap(thread_t *owner, int handle,
                                       uint8_t rights) {
    if (!owner || handle < 0) return;
    sched_lock();
    (void)cap_revoke(owner, handle, rights);
    sched_unlock();
}

static int process_metrics_snapshot_create(thread_t *requester,
                                           ipc_msg_t *reply) {
    if (!requester || !reply) return -1;
    uint32_t capacity = OS_PROCESS_METRICS_RECORD_LIMIT;
    app_manager_process_snapshot_entry_t *entries =
        kmalloc((size_t)capacity * sizeof(*entries));
    if (!entries) return -1;
    uint32_t count = 0;
    int truncated = 0;
    uint64_t generation = 0;
    if (app_manager_process_snapshot(entries, capacity, &count, &truncated,
                                     &generation) != 0) {
        kfree(entries);
        return -1;
    }
    if (count > capacity) {
        kfree(entries);
        return -1;
    }

    uint64_t strings_size = 0;
    for (uint32_t i = 0; i < count; ++i) {
        size_t app_id_length = strlen(entries[i].application_id);
        size_t name_length = strlen(entries[i].display_name);
        if (app_id_length > OS_PROCESS_METRICS_NAME_MAX ||
            name_length > OS_PROCESS_METRICS_NAME_MAX ||
            strings_size > UINT32_MAX - app_id_length - name_length) {
            kfree(entries);
            return -1;
        }
        strings_size += app_id_length + name_length;
    }
    uint64_t records_offset = sizeof(os_process_metrics_snapshot_v1_t);
    uint64_t strings_offset = records_offset +
        (uint64_t)count * sizeof(os_process_metrics_record_v1_t);
    uint64_t total_size = strings_offset + strings_size;
    uint64_t object_bytes =
        (uint64_t)OS_PROCESS_METRICS_SNAPSHOT_PAGES * PAGE_SIZE;
    if (total_size > object_bytes || total_size > UINT32_MAX ||
        strings_offset > UINT32_MAX || strings_size > UINT32_MAX) {
        kfree(entries);
        return -1;
    }

    memobj_t *object = memobj_create(OS_PROCESS_METRICS_SNAPSHOT_PAGES);
    if (!object) {
        kfree(entries);
        return -1;
    }
    uint8_t *bytes = (uint8_t *)pmm_phys_to_virt(object->phys);
    if (!bytes) {
        memobj_release(object);
        kfree(entries);
        return -1;
    }
    memset(bytes, 0, (size_t)object_bytes);
    os_process_metrics_snapshot_v1_t *header =
        (os_process_metrics_snapshot_v1_t *)(void *)bytes;
    os_process_metrics_record_v1_t *records =
        (os_process_metrics_record_v1_t *)(void *)(bytes + records_offset);
    header->magic = OS_PROCESS_METRICS_SNAPSHOT_MAGIC;
    header->version = OS_PROCESS_METRICS_SNAPSHOT_VERSION;
    header->header_size = sizeof(*header);
    header->total_size = (uint32_t)total_size;
    header->record_count = count;
    header->generation = generation;
    header->records_offset = (uint32_t)records_offset;
    header->strings_offset = (uint32_t)strings_offset;
    header->strings_size = (uint32_t)strings_size;
    header->cpu_tick_hz = KERNEL_CLOCK_TICK_HZ;
    header->snapshot_flags = truncated
        ? OS_PROCESS_METRICS_SNAPSHOT_TRUNCATED : 0U;

    uint32_t cursor = (uint32_t)strings_offset;
    for (uint32_t i = 0; i < count; ++i) {
        const app_manager_process_snapshot_entry_t *entry = &entries[i];
        os_process_metrics_record_v1_t *record = &records[i];
        size_t app_id_length = strlen(entry->application_id);
        size_t name_length = strlen(entry->display_name);
        record->instance_id = entry->instance_id;
        record->process_group_id = entry->process_group_id;
        record->app_entry_id = entry->app_entry_id;
        record->cpu_ticks = entry->cpu_ticks;
        record->memory_pages = entry->memory_pages;
        record->thread_count = entry->thread_count;
        record->state = entry->state;
        record->metric_flags = entry->metric_flags;
        record->application_id_offset = cursor;
        record->application_id_length = (uint32_t)app_id_length;
        memcpy(bytes + cursor, entry->application_id, app_id_length);
        cursor += (uint32_t)app_id_length;
        record->display_name_offset = cursor;
        record->display_name_length = (uint32_t)name_length;
        memcpy(bytes + cursor, entry->display_name, name_length);
        cursor += (uint32_t)name_length;
    }
    kfree(entries);

    int handle = cap_install(requester, OBJ_MEMOBJ, object,
                             CAP_READ | CAP_GRANT);
    memobj_release(object);
    if (handle < 0) return -1;
    reply->data[0] = OS_PROCESS_METRICS_STATUS_OK;
    reply->data[1] = generation;
    reply->data[2] = count;
    reply->cap_handle = handle;
    reply->cap_rights = CAP_READ | CAP_GRANT;
    reply->cap_flags = IPC_CAP_PRESENT | IPC_CAP_MOVE;
    return 0;
}

static _Noreturn void process_metrics_server(void *argument) {
    (void)argument;
    if (g_process_metrics_handle < 0) kpanic("process-metrics: no endpoint");
    for (;;) {
        ipc_msg_t request = {0};
        if (endpoint_recv(sched_current(), g_process_metrics_handle,
                          &request) != 0)
            thread_exit();
        ipc_msg_t reply = {0};
        reply.label = OS_PROCESS_METRICS_REPLY_LABEL;
        reply.cap_handle = -1;
        reply.data[0] = OS_PROCESS_METRICS_STATUS_INVALID;

        uint64_t caller_instance_id = 0;
        int authorized = request.label == OS_PROCESS_METRICS_REQUEST_LABEL &&
            request.cap_flags == 0 && request.cap_rights == 0 &&
            request.cap_handle < 0 && request.reserved == 0 &&
            app_manager_sender_instance_for_entry(
                request.sender_group_id, OS_APP_ENTRY_TASK_MANAGER,
                &caller_instance_id);
        if (!authorized) {
            reply.data[0] = OS_PROCESS_METRICS_STATUS_NOT_AUTHORIZED;
        } else if (request.data[0] == OS_PROCESS_METRICS_OP_GET_SNAPSHOT) {
            if (request.data[1] != 0 || request.data[2] != 0) {
                reply.data[0] = OS_PROCESS_METRICS_STATUS_INVALID;
            } else if (process_metrics_snapshot_create(sched_current(),
                                                       &reply) != 0) {
                reply.data[0] = OS_PROCESS_METRICS_STATUS_UNAVAILABLE;
                reply.cap_handle = -1;
                reply.cap_rights = 0;
                reply.cap_flags = 0;
            }
        } else if (request.data[0] ==
                   OS_PROCESS_METRICS_OP_TERMINATE_INSTANCE) {
            uint64_t instance_id = request.data[1];
            if (!instance_id || request.data[2] != 0) {
                reply.data[0] = OS_PROCESS_METRICS_STATUS_INVALID;
            } else if (instance_id == caller_instance_id) {
                /* The Task Manager cannot terminate the instance that holds
                 * this endpoint; the UI also refuses this locally. */
                reply.data[0] = OS_PROCESS_METRICS_STATUS_NOT_AUTHORIZED;
            } else {
                int status = app_manager_terminate_tracked_instance(instance_id);
                if (status == OS_APP_MANAGER_STATUS_OK) {
                    reply.data[0] = OS_PROCESS_METRICS_STATUS_OK;
                    reply.data[1] = instance_id;
                } else if (status == OS_APP_MANAGER_STATUS_NOT_FOUND) {
                    reply.data[0] = OS_PROCESS_METRICS_STATUS_NOT_FOUND;
                } else if (status == OS_APP_MANAGER_STATUS_INVALID) {
                    reply.data[0] = OS_PROCESS_METRICS_STATUS_INVALID;
                } else if (status == OS_APP_MANAGER_STATUS_NOT_AUTHORIZED) {
                    reply.data[0] = OS_PROCESS_METRICS_STATUS_NOT_AUTHORIZED;
                } else {
                    reply.data[0] = OS_PROCESS_METRICS_STATUS_UNAVAILABLE;
                }
            }
        }

        if ((request.cap_flags & IPC_CAP_PRESENT) && request.cap_handle >= 0)
            process_metrics_revoke_cap(sched_current(), request.cap_handle,
                                       CAP_READ | CAP_WRITE | CAP_GRANT |
                                           CAP_DMA | CAP_INPUT);
        long reply_rc = endpoint_reply(sched_current(),
                                       g_process_metrics_handle, &reply);
        if (reply_rc != 0) {
            if ((reply.cap_flags & IPC_CAP_PRESENT) && reply.cap_handle >= 0)
                process_metrics_revoke_cap(sched_current(), reply.cap_handle,
                                           CAP_READ | CAP_GRANT);
            kprintf("process-metrics: reply failed op=%lu status=%lu rc=%ld\n",
                    request.data[0], reply.data[0], reply_rc);
        }
    }
}

int process_metrics_start(void) {
    if (g_process_metrics_endpoint) return 0;
    endpoint_t *endpoint = endpoint_create();
    if (!endpoint) return -1;
    thread_t *server = thread_create("os-process-metrics",
                                     process_metrics_server, NULL);
    if (!server) {
        endpoint_release(endpoint);
        return -1;
    }
    int handle = cap_install(server, OBJ_ENDPOINT, endpoint,
                             CAP_READ | CAP_WRITE);
    if (handle != 0) {
        endpoint_release(endpoint);
        return -1;
    }
    g_process_metrics_endpoint = endpoint;
    g_process_metrics_handle = handle;
    if (thread_start(server) != 0) {
        g_process_metrics_endpoint = NULL;
        g_process_metrics_handle = -1;
        endpoint_release(endpoint);
        return -1;
    }
    return 0;
}
