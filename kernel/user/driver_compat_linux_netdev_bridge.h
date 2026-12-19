#ifndef DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_H
#define DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_H

#include <stdint.h>
#include "../include/abi/ipc.h"

#define DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_EMPTY 0U
#define DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REGISTERING 1U
#define DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REGISTERED 2U
#define DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_UNREGISTERING 3U
#define DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REVOKE_PENDING 4U

/* Private endpoint state for one manifest-assigned Linux network driver.
 * The endpoint is never shared with IRQ delivery or another service. */
typedef struct {
    uint64_t netdev_identity;
    uint32_t assigned_device_cap_handle;
    uint32_t control_endpoint_cap_handle;
    int32_t endpoint_cap_handle;
    uint32_t state;
    uint32_t admin_state;
    uint32_t admin_sequence_reserved;
    uint32_t reserved;
    uint64_t admin_sequence;
    uint64_t integrity_seal;
} driver_compat_linux_netdev_bridge_t;

void driver_compat_linux_netdev_bridge_init(
    driver_compat_linux_netdev_bridge_t *bridge,
    uint32_t assigned_device_cap_handle,
    uint32_t control_endpoint_cap_handle);

/* Registers one guest net_device against the runner's assigned PCI device.
 * MAC must be a nonzero unicast address. Returns zero only after lwIP attach. */
int driver_compat_linux_netdev_bridge_register(
    driver_compat_linux_netdev_bridge_t *bridge, uint64_t netdev_identity,
    uint32_t assigned_device_cap_handle, const uint8_t mac[6]);

/* Submit a frame from a native runner buffer. Returns zero only if the kernel
 * RX syscall accepted the entire frame and lwIP took ownership of its copy. */
int driver_compat_linux_netdev_bridge_rx(
    driver_compat_linux_netdev_bridge_t *bridge, uint64_t netdev_identity,
    const void *staged_native_frame, uint32_t length);

/* Queue the assigned endpoint's physical link state into the kernel network
 * stack. State changes are identity-bound and coalesced by the endpoint. */
int driver_compat_linux_netdev_bridge_set_link_state(
    driver_compat_linux_netdev_bridge_t *bridge, uint64_t netdev_identity,
    uint32_t link_up);
/* Validate and commit the single kernel-issued admin-UP event. */
int driver_compat_linux_netdev_bridge_accept_admin_up(
    driver_compat_linux_netdev_bridge_t *bridge, const ipc_msg_t *event);
/* Validate/commit the manager's down-and-stop event. Returns 1 if ndo_stop
 * must run, 0 if UP was coalesced away before the runner started. */
int driver_compat_linux_netdev_bridge_accept_admin_down(
    driver_compat_linux_netdev_bridge_t *bridge, const ipc_msg_t *event);
int driver_compat_linux_netdev_bridge_mark_local_down(
    driver_compat_linux_netdev_bridge_t *bridge);
#ifdef DRIVER_COMPAT_LINUX_HOST_TEST
int driver_compat_linux_netdev_bridge_test_bind(
    driver_compat_linux_netdev_bridge_t *bridge, uint64_t netdev_identity,
    int32_t endpoint_cap_handle);
#endif

/* Failed unregister retains the registered state and endpoint cap. */
int driver_compat_linux_netdev_bridge_unregister(
    driver_compat_linux_netdev_bridge_t *bridge, uint64_t netdev_identity);

/* Idempotent once clean. A failed unregister/revoke preserves retry state. */
int driver_compat_linux_netdev_bridge_cleanup(
    driver_compat_linux_netdev_bridge_t *bridge);

#endif
