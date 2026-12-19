#ifndef KERNEL_ABI_NETDEV_H
#define KERNEL_ABI_NETDEV_H

#include <stdint.h>

/* endpoint message produced when a bounded kernel TX packet is queued.
 * data[0] is the monotonically increasing sequence, data[1] is frame bytes. */
#define OS_NETDEV_TX_EVENT_LABEL UINT64_C(0x4F534E4554545801)

/* Kernel-to-isolated-runner administrative state transitions. data[0] is a
 * strictly increasing per-endpoint sequence, data[1] is the requested state,
 * and data[2] is the registered guest net_device identity. */
#define OS_NETDEV_ADMIN_EVENT_LABEL UINT64_C(0x4F534E4554414401)
typedef enum {
    OS_NETDEV_ADMIN_DOWN = 0,
    OS_NETDEV_ADMIN_UP = 1,
} os_netdev_admin_state_t;

#define OS_NETDEV_ETHERNET_MAX_FRAME 1518U /* 1500 MTU + Ethernet/VLAN hdrs */
#define OS_NETDEV_ETHERNET_MIN_FRAME 14U
#define OS_NETDEV_TX_QUEUE_DEPTH 8U

#endif
