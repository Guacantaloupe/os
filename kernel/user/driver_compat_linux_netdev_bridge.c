#include "driver_compat_linux_netdev_bridge.h"

#include <stddef.h>
#include <stdint.h>

#include "../include/abi/netdev.h"
#include "../include/abi/driver_control.h"
#include "../include/abi/syscall.h"

#define LINUX_NETDEV_BRIDGE_NO_CAP (-1)
#define LINUX_NETDEV_BRIDGE_ENDPOINT_REVOKE_RIGHTS \
    (CAP_READ | CAP_WRITE | CAP_GRANT)

static uint64_t linux_netdev_bridge_expected_seal(
    const driver_compat_linux_netdev_bridge_t *bridge) {
    uint64_t value = UINT64_C(0x4e45544445564252);
    value ^= bridge->netdev_identity * UINT64_C(0x9e3779b185ebca87);
    value ^= (uint64_t)bridge->assigned_device_cap_handle *
        UINT64_C(0xc2b2ae3d27d4eb4f);
    value ^= (uint64_t)bridge->control_endpoint_cap_handle *
        UINT64_C(0x27d4eb2f165667c5);
    value ^= (uint64_t)(uint32_t)bridge->endpoint_cap_handle *
        UINT64_C(0x165667b19e3779f9);
    value ^= (uint64_t)bridge->state * UINT64_C(0x85ebca77c2b2ae63);
    value ^= (uint64_t)bridge->admin_state * UINT64_C(0x9e3779b185ebca87);
    value ^= bridge->admin_sequence * UINT64_C(0xd6e8feb86659fd93);
    value ^= value >> 30;
    value *= UINT64_C(0xbf58476d1ce4e5b9);
    value ^= value >> 27;
    value *= UINT64_C(0x94d049bb133111eb);
    value ^= value >> 31;
    return value ? value : UINT64_C(0x4e45544445564252);
}

static void linux_netdev_bridge_seal(
    driver_compat_linux_netdev_bridge_t *bridge) {
    bridge->integrity_seal = linux_netdev_bridge_expected_seal(bridge);
}

static void linux_netdev_bridge_set_state(
    driver_compat_linux_netdev_bridge_t *bridge, uint32_t state) {
    bridge->state = state;
    linux_netdev_bridge_seal(bridge);
}

static int linux_netdev_bridge_valid(
    const driver_compat_linux_netdev_bridge_t *bridge) {
    if (!bridge || bridge->reserved != 0U ||
        bridge->admin_sequence_reserved != 0U ||
        bridge->assigned_device_cap_handle >= CAP_HANDLE_LIMIT ||
        (bridge->control_endpoint_cap_handle >= CAP_HANDLE_LIMIT &&
         bridge->control_endpoint_cap_handle != UINT32_MAX) ||
        bridge->admin_state > OS_NETDEV_ADMIN_UP ||
        bridge->state > DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REVOKE_PENDING ||
        bridge->integrity_seal !=
            linux_netdev_bridge_expected_seal(bridge))
        return 0;
    switch (bridge->state) {
    case DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_EMPTY:
        return bridge->netdev_identity == 0U &&
            bridge->endpoint_cap_handle == LINUX_NETDEV_BRIDGE_NO_CAP &&
            bridge->admin_state == OS_NETDEV_ADMIN_DOWN &&
            bridge->admin_sequence == 0U;
    case DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REGISTERED:
        return bridge->netdev_identity != 0U &&
            bridge->endpoint_cap_handle >= 0 &&
            (uint32_t)bridge->endpoint_cap_handle < CAP_HANDLE_LIMIT;
    case DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REVOKE_PENDING:
        /* Registration is already absent; only this module's endpoint cap
         * remains to be revoked. */
        return bridge->netdev_identity != 0U &&
            bridge->endpoint_cap_handle >= 0 &&
            (uint32_t)bridge->endpoint_cap_handle < CAP_HANDLE_LIMIT;
    case DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REGISTERING:
    case DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_UNREGISTERING:
    default:
        /* These are private in-call transition states, never stable states. */
        return 0;
    }
}

static void linux_netdev_bridge_reset(
    driver_compat_linux_netdev_bridge_t *bridge) {
    uint32_t assigned_device_cap_handle =
        bridge->assigned_device_cap_handle;
    uint32_t control_endpoint_cap_handle =
        bridge->control_endpoint_cap_handle;
    *bridge = (driver_compat_linux_netdev_bridge_t){
        .assigned_device_cap_handle = assigned_device_cap_handle,
        .control_endpoint_cap_handle = control_endpoint_cap_handle,
        .endpoint_cap_handle = LINUX_NETDEV_BRIDGE_NO_CAP,
        .state = DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_EMPTY,
    };
    linux_netdev_bridge_seal(bridge);
}

static int linux_netdev_bridge_revoke_endpoint(
    driver_compat_linux_netdev_bridge_t *bridge) {
    if (!linux_netdev_bridge_valid(bridge) ||
        bridge->state != DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REVOKE_PENDING)
        return -1;
    if ((int64_t)syscall2(
            SYS_CAP_REVOKE, (uint32_t)bridge->endpoint_cap_handle,
            LINUX_NETDEV_BRIDGE_ENDPOINT_REVOKE_RIGHTS) != 0)
        return -1;
    linux_netdev_bridge_reset(bridge);
    return 0;
}

void driver_compat_linux_netdev_bridge_init(
    driver_compat_linux_netdev_bridge_t *bridge,
    uint32_t assigned_device_cap_handle,
    uint32_t control_endpoint_cap_handle) {
    if (!bridge || assigned_device_cap_handle >= CAP_HANDLE_LIMIT) return;
    *bridge = (driver_compat_linux_netdev_bridge_t){
        .assigned_device_cap_handle = assigned_device_cap_handle,
        .control_endpoint_cap_handle = control_endpoint_cap_handle,
        .endpoint_cap_handle = LINUX_NETDEV_BRIDGE_NO_CAP,
        .state = DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_EMPTY,
    };
    linux_netdev_bridge_seal(bridge);
}

int driver_compat_linux_netdev_bridge_register(
    driver_compat_linux_netdev_bridge_t *bridge, uint64_t netdev_identity,
    uint32_t assigned_device_cap_handle, const uint8_t mac[6]) {
    uint8_t mac_or = 0U;
    int64_t endpoint;
    if (!linux_netdev_bridge_valid(bridge) ||
        bridge->state != DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_EMPTY ||
        !netdev_identity || !mac ||
        assigned_device_cap_handle != bridge->assigned_device_cap_handle ||
        assigned_device_cap_handle >= CAP_HANDLE_LIMIT ||
        bridge->control_endpoint_cap_handle >= CAP_HANDLE_LIMIT)
        return -1;
    for (uint32_t i = 0; i < 6U; ++i) mac_or |= mac[i];
    if (!mac_or || (mac[0] & 1U)) return -1;

    bridge->netdev_identity = netdev_identity;
    linux_netdev_bridge_set_state(
        bridge, DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REGISTERING);
    endpoint = (int64_t)syscall0(SYS_EP_CREATE);
    if (endpoint < 0 || endpoint >= (int64_t)CAP_HANDLE_LIMIT) {
        linux_netdev_bridge_reset(bridge);
        return -1;
    }
        bridge->endpoint_cap_handle = (int32_t)endpoint;
    linux_netdev_bridge_seal(bridge);
    if ((int64_t)syscall5(
            SYS_NETDEV_REGISTER_ENDPOINT_V2, assigned_device_cap_handle,
            (uint32_t)endpoint, bridge->control_endpoint_cap_handle,
            netdev_identity, (uint64_t)(uintptr_t)mac) != 0) {
        linux_netdev_bridge_set_state(
            bridge, DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REVOKE_PENDING);
        (void)linux_netdev_bridge_revoke_endpoint(bridge);
        return -1;
    }
    linux_netdev_bridge_set_state(
        bridge, DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REGISTERED);
    return 0;
}

int driver_compat_linux_netdev_bridge_accept_admin_up(
    driver_compat_linux_netdev_bridge_t *bridge, const ipc_msg_t *event) {
    if (!linux_netdev_bridge_valid(bridge) || !event ||
        bridge->state != DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REGISTERED ||
        event->label != OS_NETDEV_ADMIN_EVENT_LABEL ||
        event->data[0] != bridge->admin_sequence + 1U ||
        event->data[1] != OS_NETDEV_ADMIN_UP ||
        event->data[2] != bridge->netdev_identity ||
        event->cap_handle != -1 || event->cap_rights || event->cap_flags ||
        event->reserved || event->sender_group_id ||
        bridge->admin_sequence != 0U ||
        bridge->admin_state != OS_NETDEV_ADMIN_DOWN)
        return -1;
    bridge->admin_sequence = event->data[0];
    bridge->admin_state = OS_NETDEV_ADMIN_UP;
    linux_netdev_bridge_seal(bridge);
    return 0;
}

int driver_compat_linux_netdev_bridge_accept_admin_down(
    driver_compat_linux_netdev_bridge_t *bridge, const ipc_msg_t *event) {
    if (!linux_netdev_bridge_valid(bridge) || !event ||
        bridge->state != DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REGISTERED ||
        event->label != OS_DRIVER_CONTROL_LABEL ||
        event->data[0] != OS_DRIVER_CONTROL_NETDEV_ADMIN_DOWN_AND_STOP ||
        event->data[2] != bridge->netdev_identity ||
        event->cap_handle != -1 || event->cap_rights || event->cap_flags ||
        event->reserved || event->sender_group_id ||
        (bridge->admin_state == OS_NETDEV_ADMIN_DOWN &&
         bridge->admin_sequence != 0U) ||
        bridge->admin_sequence > 1U)
        return -1;
    int stop_required = bridge->admin_state == OS_NETDEV_ADMIN_UP;
    bridge->admin_state = OS_NETDEV_ADMIN_DOWN;
    bridge->admin_sequence = 2U;
    linux_netdev_bridge_seal(bridge);
    return stop_required;
}

int driver_compat_linux_netdev_bridge_mark_local_down(
    driver_compat_linux_netdev_bridge_t *bridge) {
    if (!linux_netdev_bridge_valid(bridge) ||
        bridge->state != DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REGISTERED)
        return -1;
    if (bridge->admin_state == OS_NETDEV_ADMIN_DOWN) return 0;
    if (bridge->admin_state != OS_NETDEV_ADMIN_UP ||
        bridge->admin_sequence != 1U)
        return -1;
    bridge->admin_state = OS_NETDEV_ADMIN_DOWN;
    bridge->admin_sequence = 2U;
    linux_netdev_bridge_seal(bridge);
    return 1;
}

int driver_compat_linux_netdev_bridge_rx(
    driver_compat_linux_netdev_bridge_t *bridge, uint64_t netdev_identity,
    const void *staged_native_frame, uint32_t length) {
    uint64_t result;
    uintptr_t frame_address = (uintptr_t)staged_native_frame;
    if (!linux_netdev_bridge_valid(bridge) ||
        bridge->state != DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REGISTERED ||
        !netdev_identity || bridge->netdev_identity != netdev_identity ||
        !staged_native_frame ||
        length < OS_NETDEV_ETHERNET_MIN_FRAME ||
        length > OS_NETDEV_ETHERNET_MAX_FRAME ||
        frame_address > UINTPTR_MAX - length)
        return -1;
    result = syscall4(
        SYS_NETDEV_RX_SUBMIT, bridge->assigned_device_cap_handle,
        (uint32_t)bridge->endpoint_cap_handle,
        (uint64_t)frame_address, length);
    return result == (uint64_t)length ? 0 : -1;
}

int driver_compat_linux_netdev_bridge_set_link_state(
    driver_compat_linux_netdev_bridge_t *bridge, uint64_t netdev_identity,
    uint32_t link_up) {
    if (!linux_netdev_bridge_valid(bridge) ||
        bridge->state != DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REGISTERED ||
        !netdev_identity || bridge->netdev_identity != netdev_identity ||
        link_up > 1U)
        return -1;
#ifdef DRIVER_COMPAT_LINUX_HOST_TEST
    extern uint64_t driver_compat_linux_host_netdev_link_syscall(
        uint64_t, uint64_t, uint64_t, uint64_t);
    return (int64_t)driver_compat_linux_host_netdev_link_syscall(
        SYS_NETDEV_SET_LINK_STATE, bridge->assigned_device_cap_handle,
        (uint32_t)bridge->endpoint_cap_handle, link_up) == 0 ? 0 : -1;
#else
    return (int64_t)syscall3(
        SYS_NETDEV_SET_LINK_STATE, bridge->assigned_device_cap_handle,
        (uint32_t)bridge->endpoint_cap_handle, link_up) == 0 ? 0 : -1;
#endif
}

#ifdef DRIVER_COMPAT_LINUX_HOST_TEST
int driver_compat_linux_netdev_bridge_test_bind(
    driver_compat_linux_netdev_bridge_t *bridge, uint64_t netdev_identity,
    int32_t endpoint_cap_handle) {
    if (!linux_netdev_bridge_valid(bridge) ||
        bridge->state != DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_EMPTY ||
        !netdev_identity || endpoint_cap_handle < 0 ||
        (uint32_t)endpoint_cap_handle >= CAP_HANDLE_LIMIT)
        return -1;
    bridge->netdev_identity = netdev_identity;
    bridge->endpoint_cap_handle = endpoint_cap_handle;
    linux_netdev_bridge_set_state(
        bridge, DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REGISTERED);
    return 0;
}
#endif

int driver_compat_linux_netdev_bridge_unregister(
    driver_compat_linux_netdev_bridge_t *bridge, uint64_t netdev_identity) {
    if (!linux_netdev_bridge_valid(bridge) || !netdev_identity ||
        bridge->netdev_identity != netdev_identity)
        return -1;
    if (bridge->state == DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REVOKE_PENDING)
        return linux_netdev_bridge_revoke_endpoint(bridge);
    if (bridge->state != DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REGISTERED)
        return -1;

    linux_netdev_bridge_set_state(
        bridge, DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_UNREGISTERING);
    if ((int64_t)syscall1(
            SYS_NETDEV_UNREGISTER_ENDPOINT,
            bridge->assigned_device_cap_handle) != 0) {
        linux_netdev_bridge_set_state(
            bridge, DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REGISTERED);
        return -1;
    }
    linux_netdev_bridge_set_state(
        bridge, DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REVOKE_PENDING);
    return linux_netdev_bridge_revoke_endpoint(bridge);
}

int driver_compat_linux_netdev_bridge_cleanup(
    driver_compat_linux_netdev_bridge_t *bridge) {
    if (!linux_netdev_bridge_valid(bridge)) return -1;
    if (bridge->state == DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_EMPTY) return 0;
    if (bridge->state == DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REVOKE_PENDING)
        return linux_netdev_bridge_revoke_endpoint(bridge);
    if (bridge->state != DRIVER_COMPAT_LINUX_NETDEV_BRIDGE_REGISTERED)
        return -1;
    return driver_compat_linux_netdev_bridge_unregister(
        bridge, bridge->netdev_identity);
}
