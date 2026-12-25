#ifndef KERNEL_PROCESS_METRICS_H
#define KERNEL_PROCESS_METRICS_H

#include "obj/endpoint.h"

/* Start the dedicated read-only process metrics service. The endpoint is
 * installed only into the immutable Task Manager by App Manager launch. */
int process_metrics_start(void);

/* Endpoint handed to Task Manager instances; NULL before a successful start. */
endpoint_t *process_metrics_endpoint(void);

#endif
