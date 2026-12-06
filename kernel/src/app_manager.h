#ifndef KERNEL_APP_MANAGER_H
#define KERNEL_APP_MANAGER_H

#include <stdint.h>
#include "obj/endpoint.h"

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

#endif
