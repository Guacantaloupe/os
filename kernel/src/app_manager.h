#ifndef KERNEL_APP_MANAGER_H
#define KERNEL_APP_MANAGER_H

#include <stdint.h>
#include "obj/endpoint.h"
#include "../include/abi/process_metrics.h"

#define APP_MANAGER_PROCESS_NAME_CAPACITY (OS_PROCESS_METRICS_NAME_MAX + 1U)

/* One live App Manager process instance as read by the dedicated Task Manager
 * metrics service. Names are copied only from the immutable boot catalog and
 * service catalog; installed-app names stay empty and are resolved by the
 * caller through the Desktop Session app catalog by app_entry_id. */
typedef struct {
    uint64_t instance_id;
    uint64_t process_group_id;
    uint64_t app_entry_id;
    uint64_t cpu_ticks;
    uint64_t memory_pages;
    uint32_t thread_count;
    uint32_t state;
    uint32_t metric_flags;
    char application_id[APP_MANAGER_PROCESS_NAME_CAPACITY];
    char display_name[APP_MANAGER_PROCESS_NAME_CAPACITY];
} app_manager_process_snapshot_entry_t;

/* Start the capability-gated app launch service. Endpoints are granted only
 * to catalogued apps with the matching capability or user-approved right. */
endpoint_t *app_manager_start(endpoint_t *driver_control_endpoint,
                              endpoint_t *desktop_session_endpoint,
                              endpoint_t *printer_service_endpoint,
                              uint64_t desktop_launcher_group_id);

/* Wake App Manager when a tracked group exits. Caller holds scheduler lock. */
void app_manager_notify_group_exit_locked(uint64_t group_id);

/* Retry retained exit cleanup when a subscribed runner frees queue space.
 * Caller holds scheduler lock. */
void app_manager_retry_group_exit_notifications_locked(void);

/* Read-only snapshot of live tracked instances for the Task Manager process
 * metrics service. The caller must not hold the scheduler lock. Returns 0 on
 * success; names come only from immutable boot catalogs. */
int app_manager_process_snapshot(
    app_manager_process_snapshot_entry_t *entries, uint32_t capacity,
    uint32_t *count_out, int *truncated_out, uint64_t *generation_out);

/* True when sender_group_id belongs to a live App Manager instance of the
 * given immutable catalog entry; writes its opaque instance ID. */
int app_manager_sender_instance_for_entry(uint64_t sender_group_id,
                                          uint64_t app_entry_id,
                                          uint64_t *instance_id_out);

/* Terminate one tracked instance by its opaque App Manager instance ID.
 * Returns OS_APP_MANAGER_STATUS_*; no caller-supplied PID or group is used. */
int app_manager_terminate_tracked_instance(uint64_t instance_id);

#endif
