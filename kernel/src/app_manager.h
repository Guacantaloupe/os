#ifndef KERNEL_APP_MANAGER_H
#define KERNEL_APP_MANAGER_H

#include "obj/endpoint.h"

/* Start the capability-gated app launch service. The manager keeps the
 * driver-control endpoint alive and grants it only to catalog entries whose
 * immutable capability_flags request that authority. */
endpoint_t *app_manager_start(endpoint_t *driver_control_endpoint,
                               endpoint_t *desktop_session_endpoint);

/* Wake App Manager when a tracked group exits. Caller holds scheduler lock. */
void app_manager_notify_group_exit_locked(uint64_t group_id);

/* Retry retained exit cleanup when a subscribed runner frees queue space.
 * Caller holds scheduler lock. */
void app_manager_retry_group_exit_notifications_locked(void);

#endif
