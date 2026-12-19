#ifndef OS_ABI_DRIVER_CONTROL_H
#define OS_ABI_DRIVER_CONTROL_H

#include <stdint.h>

/* Kernel-only lifecycle messages delivered on a managed driver's private
 * service endpoint. Ordinary endpoint IPC always has a nonzero sender group. */
#define OS_DRIVER_CONTROL_LABEL 0x4F53445243544C31ULL

typedef enum {
    OS_DRIVER_CONTROL_ORDERLY_STOP = 1,
    OS_DRIVER_CONTROL_USER_GROUP_EXIT = 2,
    /* The managed Linux netdev has already received ADMIN_DOWN on its private
     * service endpoint. Stop the guest module only after ndo_stop succeeds. */
    OS_DRIVER_CONTROL_NETDEV_ADMIN_DOWN_AND_STOP = 3,
} os_driver_control_operation_t;

#endif
