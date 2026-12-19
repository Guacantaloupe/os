#include "netdev_endpoint.h"

#include <stddef.h>
#include <lwip/dhcp.h>
#include <lwip/err.h>
#include <lwip/etharp.h>
#include <lwip/ip4_addr.h>
#include <lwip/netif.h>
#include <lwip/pbuf.h>
#include <lwip/tcpip.h>
#include "../string.h"
#include "../obj/cap.h"
#include "../obj/device.h"
#include "../obj/endpoint.h"
#include "../drivers/manager.h"
#include "../sched/sched.h"
#include "../sched/thread.h"
#include "../sync.h"
#include "../kprintf.h"
#include "../../include/abi/syscall.h"
#include "../../include/abi/netdev.h"

#define NETDEV_ENDPOINT_MAX 16U
#define NETDEV_ATTACH_TIMEOUT_TICKS 500U

typedef struct {
    uint64_t sequence;
    uint64_t lease_thread_id;
    uint16_t length;
    uint8_t leased;
    uint8_t bytes[OS_NETDEV_ETHERNET_MAX_FRAME];
} netdev_tx_packet_t;

typedef struct {
    void *device;
    endpoint_t *endpoint;
    endpoint_t *control_endpoint;
    uint64_t guest_netdev_identity;
    uint64_t owner_group_id;
    uint64_t owner_thread_id;
    uint8_t bus;
    uint8_t pci_device;
    uint8_t function;
    uint8_t active;
    uint8_t netif_state;
    uint8_t netif_index;
    uint8_t attach_result;
    uint8_t attach_complete;
    uint8_t desired_link_up;
    uint8_t link_state_pending;
    uint8_t admin_up;
    uint64_t admin_sequence;
    uint8_t tx_head;
    uint8_t tx_count;
    uint32_t rx_inflight;
    uint8_t mac[6];
    struct netif netif;
    netdev_tx_packet_t tx[OS_NETDEV_TX_QUEUE_DEPTH];
} netdev_endpoint_t;

enum {
    NETDEV_NETIF_NONE = 0,
    NETDEV_NETIF_ATTACHING = 1,
    NETDEV_NETIF_ATTACHED = 2,
    NETDEV_NETIF_DETACH_PENDING = 3,
    NETDEV_NETIF_DETACHING = 4,
};

static netdev_endpoint_t netdev_endpoints[NETDEV_ENDPOINT_MAX];
static spinlock_t netdev_endpoint_lock = SPINLOCK_INIT;
static uint64_t netdev_tx_sequence;
static uint8_t native_pci_claimed;
static uint8_t native_pci_bus;
static uint8_t native_pci_device;
static uint8_t native_pci_function;
static volatile uint8_t netdev_lwip_ready;

static err_t netdev_netif_linkoutput(struct netif *netif,
                                     struct pbuf *packet) {
    netdev_endpoint_t *slot = netif ? netif->state : 0;
    if (!slot || !packet) return ERR_IF;
    int rc = netdev_endpoint_tx_enqueue_pbuf(
        slot->bus, slot->pci_device, slot->function, packet);
    if (rc == 0) return ERR_OK;
    if (rc == -1) return ERR_MEM;
    return rc == 1 ? ERR_IF : ERR_BUF;
}

static err_t netdev_netif_init(struct netif *netif) {
    if (!netif || !netif->state) return ERR_ARG;
    netdev_endpoint_t *slot = netif->state;
    netif->name[0] = 'n';
    netif->name[1] = 'd';
    netif->num = slot->netif_index;
    netif->mtu = 1500U;
    netif->hwaddr_len = sizeof(slot->mac);
    memcpy(netif->hwaddr, slot->mac, sizeof(slot->mac));
    netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP |
                   NETIF_FLAG_ETHERNET;
    netif->output = etharp_output;
    netif->linkoutput = netdev_netif_linkoutput;
    return ERR_OK;
}

static void netdev_netif_default_fallback(struct netif *retiring) {
    if (netif_default != retiring) return;
    struct netif *replacement = 0;
    for (struct netif *candidate = netif_list; candidate;
         candidate = candidate->next) {
        if (candidate != retiring && netif_is_up(candidate)) {
            replacement = candidate;
            break;
        }
    }
    netif_set_default(replacement);
}

static void netdev_netif_attach_callback(void *context) {
    netdev_endpoint_t *slot = context;
    if (!slot) return;
    uint64_t flags = spin_lock_irqsave(&netdev_endpoint_lock);
    if (!slot->active || slot->netif_state != NETDEV_NETIF_ATTACHING) {
        if (slot->netif_state == NETDEV_NETIF_ATTACHING)
            slot->netif_state = NETDEV_NETIF_NONE;
        slot->attach_result = 1U;
        slot->attach_complete = 1U;
        spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
        return;
    }
    spin_unlock_irqrestore(&netdev_endpoint_lock, flags);

    ip4_addr_t address, netmask, gateway;
    IP4_ADDR(&address, 0, 0, 0, 0);
    IP4_ADDR(&netmask, 0, 0, 0, 0);
    IP4_ADDR(&gateway, 0, 0, 0, 0);
    memset(&slot->netif, 0, sizeof(slot->netif));
    if (!netif_add(&slot->netif, &address, &netmask, &gateway, slot,
                   netdev_netif_init, tcpip_input)) {
        flags = spin_lock_irqsave(&netdev_endpoint_lock);
        slot->netif_state = NETDEV_NETIF_NONE;
        slot->attach_result = 1U;
        slot->attach_complete = 1U;
        spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
        return;
    }
    netif_set_up(&slot->netif);
    if (slot->desired_link_up) netif_set_link_up(&slot->netif);
    else netif_set_link_down(&slot->netif);
    if (!netif_default || netif_default == netif_list)
        netif_set_default(&slot->netif);
    (void)dhcp_start(&slot->netif);

    flags = spin_lock_irqsave(&netdev_endpoint_lock);
    int still_active = slot->active &&
                       slot->netif_state == NETDEV_NETIF_ATTACHING;
    if (still_active) {
        slot->netif_state = NETDEV_NETIF_ATTACHED;
        slot->attach_result = 0U;
        slot->attach_complete = 1U;
    }
    spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
    if (!still_active) {
        netdev_netif_default_fallback(&slot->netif);
        (void)dhcp_stop(&slot->netif);
        netif_set_link_down(&slot->netif);
        netif_set_down(&slot->netif);
        netif_remove(&slot->netif);
        flags = spin_lock_irqsave(&netdev_endpoint_lock);
        slot->netif_state = NETDEV_NETIF_NONE;
        slot->attach_result = 1U;
        slot->attach_complete = 1U;
        spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
    }
}

static void netdev_netif_detach_callback(void *context) {
    netdev_endpoint_t *slot = context;
    if (!slot) return;
    netdev_netif_default_fallback(&slot->netif);
    (void)dhcp_stop(&slot->netif);
    netif_set_link_down(&slot->netif);
    netif_set_down(&slot->netif);
    netif_remove(&slot->netif);
    uint64_t flags = spin_lock_irqsave(&netdev_endpoint_lock);
    if (!slot->active && slot->netif_state == NETDEV_NETIF_DETACHING &&
        slot->rx_inflight == 0U)
        slot->netif_state = NETDEV_NETIF_NONE;
    spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
}

static void netdev_netif_link_state_callback(void *context) {
    netdev_endpoint_t *slot = context;
    if (!slot) return;
    uint64_t flags = spin_lock_irqsave(&netdev_endpoint_lock);
    if (!slot->active || slot->netif_state != NETDEV_NETIF_ATTACHED) {
        slot->link_state_pending = 0U;
        spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
        return;
    }
    uint8_t up = slot->desired_link_up;
    slot->link_state_pending = 0U;
    spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
    if (up) netif_set_link_up(&slot->netif);
    else netif_set_link_down(&slot->netif);
}

static void netdev_netif_retire_worker(void *unused) {
    (void)unused;
    for (;;) {
        for (uint32_t i = 0; i < NETDEV_ENDPOINT_MAX; ++i) {
            netdev_endpoint_t *slot = &netdev_endpoints[i];
            uint64_t flags = spin_lock_irqsave(&netdev_endpoint_lock);
            int retire = !slot->active &&
                slot->netif_state == NETDEV_NETIF_DETACH_PENDING &&
                slot->rx_inflight == 0U;
            if (retire) slot->netif_state = NETDEV_NETIF_DETACHING;
            spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
            if (!retire) continue;
            if (tcpip_callback(netdev_netif_detach_callback, slot) != ERR_OK) {
                flags = spin_lock_irqsave(&netdev_endpoint_lock);
                if (!slot->active &&
                    slot->netif_state == NETDEV_NETIF_DETACHING)
                    slot->netif_state = NETDEV_NETIF_DETACH_PENDING;
                spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
            }
        }
        sched_sleep_ticks(5U);
    }
}

int netdev_endpoint_lwip_service_start(void) {
    if (netdev_lwip_ready) return 0;
    thread_t *worker = thread_create("netdev-netif-retire",
                                     netdev_netif_retire_worker, 0);
    if (!worker || thread_start(worker) != 0) return -1;
    netdev_lwip_ready = 1U;
    return 0;
}

int netdev_endpoint_native_pci_claim(uint8_t bus, uint8_t device,
                                     uint8_t function) {
    /* Manifest reservations cover the complete PCI slot. Manager state is
     * required before native ownership can be claimed. */
    if (driver_manager_pci_slot_reserved(bus, device) != 0) return -1;
    uint64_t flags = spin_lock_irqsave(&netdev_endpoint_lock);
    if (native_pci_claimed) {
        int same = native_pci_bus == bus && native_pci_device == device &&
                   native_pci_function == function;
        spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
        return same ? 0 : -1;
    }
    for (uint32_t i = 0; i < NETDEV_ENDPOINT_MAX; ++i) {
        const netdev_endpoint_t *slot = &netdev_endpoints[i];
        if (slot->active && slot->bus == bus && slot->pci_device == device) {
            spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
            return -1;
        }
    }
    native_pci_bus = bus;
    native_pci_device = device;
    native_pci_function = function;
    native_pci_claimed = 1;
    spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
    return 0;
}

/* Called only with sched_lock held, including from capability hooks. */
static void netdev_endpoint_drop_queued_label_locked(
    endpoint_t *endpoint, uint64_t label) {
    if (!endpoint) return;
    uint8_t kept = 0;
    uint8_t original_count = endpoint->async_count;
    uint8_t original_head = endpoint->async_head;
    for (uint8_t read = 0; read < original_count; ++read) {
        uint8_t read_index = (uint8_t)(
            (original_head + read) % ENDPOINT_ASYNC_CAPACITY);
        ipc_msg_t message = endpoint->async_msgs[read_index];
        if (message.label == label &&
            message.cap_handle == -1 && message.cap_rights == 0U &&
            message.cap_flags == 0U && message.reserved == 0U &&
            message.sender_group_id == 0U)
            continue;
        uint8_t write_index = (uint8_t)(
            (original_head + kept) % ENDPOINT_ASYNC_CAPACITY);
        if (write_index != read_index)
            endpoint->async_msgs[write_index] = message;
        ++kept;
    }
    for (uint8_t clear = kept; clear < original_count; ++clear) {
        uint8_t index = (uint8_t)(
            (original_head + clear) % ENDPOINT_ASYNC_CAPACITY);
        endpoint->async_msgs[index] = (ipc_msg_t){0};
    }
    endpoint->async_count = kept;
    if (!kept) endpoint->async_head = 0;
}

static void netdev_endpoint_clear_locked(netdev_endpoint_t *slot) {
    if (!slot || !slot->active) return;
    uint64_t flags = spin_lock_irqsave(&netdev_endpoint_lock);
    endpoint_t *endpoint = slot->endpoint;
    endpoint_t *control_endpoint = slot->control_endpoint;
    void *device = slot->device;
    slot->active = 0;
    slot->endpoint = 0;
    slot->control_endpoint = 0;
    slot->guest_netdev_identity = 0U;
    slot->device = 0;
    slot->owner_group_id = 0;
    slot->owner_thread_id = 0;
    slot->admin_up = 0U;
    slot->admin_sequence = 0U;
    if (slot->netif_state == NETDEV_NETIF_ATTACHED)
        slot->netif_state = NETDEV_NETIF_DETACH_PENDING;
    slot->tx_head = 0;
    slot->tx_count = 0;
    memset(slot->tx, 0, sizeof(slot->tx));
    spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
    if (endpoint) {
        /* This may be a manifest-owned service endpoint shared with stop and
         * control traffic. Unregister only our queued TX notifications and
         * release our hold; never close the externally-owned endpoint. */
        netdev_endpoint_drop_queued_label_locked(
            endpoint, OS_NETDEV_TX_EVENT_LABEL);
        endpoint_release(endpoint);
    }
    if (control_endpoint && control_endpoint != endpoint) {
        netdev_endpoint_drop_queued_label_locked(
            control_endpoint, OS_NETDEV_ADMIN_EVENT_LABEL);
        endpoint_release(control_endpoint);
    }
    if (device) device_cap_release(OBJ_DEVICE, device);
}

int netdev_endpoint_register(struct thread *caller, int device_handle,
                             int endpoint_handle, int control_endpoint_handle,
                             uint64_t guest_netdev_identity,
                             const uint8_t mac[6]) {
    if (!caller || device_handle < 0 || endpoint_handle < 0 ||
        ((control_endpoint_handle >= 0) !=
         (guest_netdev_identity != 0U)) || !mac ||
        !netdev_lwip_ready)
        return -1;
    uint8_t mac_or = 0;
    for (uint32_t i = 0; i < 6; ++i) mac_or |= mac[i];
    if (!mac_or || (mac[0] & 1U)) return -1;

    kernel_device_info_t info;
    if (device_get_info(caller, device_handle, &info) != 0 ||
        info.base_class != 0x02U || info.subclass != 0U ||
        info.programming_interface != 0U)
        return -1;

    sched_lock();
    void *device = cap_resolve_rights(caller, device_handle, OBJ_DEVICE,
                                      CAP_READ | CAP_WRITE);
    endpoint_t *endpoint = cap_resolve_rights(
        caller, endpoint_handle, OBJ_ENDPOINT, CAP_READ | CAP_WRITE);
    endpoint_t *control_endpoint = control_endpoint_handle >= 0
        ? cap_resolve_rights(caller, control_endpoint_handle, OBJ_ENDPOINT,
                             CAP_READ | CAP_WRITE)
        : 0;
    uint64_t group_id = caller->group_id ? caller->group_id : caller->id;
    if (!device || !endpoint || endpoint->closed ||
        (control_endpoint_handle >= 0 &&
         (!control_endpoint || control_endpoint->closed ||
          endpoint == control_endpoint ||
          driver_manager_authorize_netdev_control_endpoint_locked(
              group_id, control_endpoint) != 0))) {
        sched_unlock();
        return -1;
    }

    uint64_t netdev_flags = spin_lock_irqsave(&netdev_endpoint_lock);
    int native_conflict = native_pci_claimed && native_pci_bus == info.bus &&
        native_pci_device == info.device;
    if (native_conflict) {
        spin_unlock_irqrestore(&netdev_endpoint_lock, netdev_flags);
        sched_unlock();
        return -1;
    }

    netdev_endpoint_t *free_slot = 0;
    for (uint32_t i = 0; i < NETDEV_ENDPOINT_MAX; ++i) {
        netdev_endpoint_t *slot = &netdev_endpoints[i];
        if (!slot->active && slot->netif_state == NETDEV_NETIF_NONE) {
            if (!free_slot) free_slot = slot;
            continue;
        }
        if ((slot->active && slot->bus == info.bus &&
             slot->pci_device == info.device) ||
            slot->device == device || slot->endpoint == endpoint ||
            (control_endpoint &&
             slot->control_endpoint == control_endpoint)) {
            spin_unlock_irqrestore(&netdev_endpoint_lock, netdev_flags);
            sched_unlock();
            return -1;
        }
    }
    if (!free_slot) {
        spin_unlock_irqrestore(&netdev_endpoint_lock, netdev_flags);
        sched_unlock();
        return -1;
    }

    endpoint_hold(endpoint);
    if (control_endpoint) endpoint_hold(control_endpoint);
    device_cap_acquire(OBJ_DEVICE, device);
    *free_slot = (netdev_endpoint_t){
        .device = device,
        .endpoint = endpoint,
        .control_endpoint = control_endpoint,
        .guest_netdev_identity = guest_netdev_identity,
        .owner_group_id = caller->group_id ? caller->group_id : caller->id,
        .owner_thread_id = caller->id,
        .bus = info.bus,
        .pci_device = info.device,
        .function = info.function,
        .active = 1,
        .netif_state = NETDEV_NETIF_ATTACHING,
        .netif_index = (uint8_t)(free_slot - netdev_endpoints),
        .attach_result = 0U,
        .attach_complete = 0U,
        .desired_link_up = 1U,
    };
    memcpy(free_slot->mac, mac, sizeof(free_slot->mac));
    spin_unlock_irqrestore(&netdev_endpoint_lock, netdev_flags);
    sched_unlock();

    /* netif_add and DHCP must run in lwIP's tcpip thread. This can block, so
     * it is deliberately outside both the scheduler and registry locks. */
    if (tcpip_callback(netdev_netif_attach_callback, free_slot) != ERR_OK) {
        netdev_flags = spin_lock_irqsave(&netdev_endpoint_lock);
        if (free_slot->active &&
            free_slot->netif_state == NETDEV_NETIF_ATTACHING)
            free_slot->netif_state = NETDEV_NETIF_NONE;
        free_slot->attach_complete = 1U;
        spin_unlock_irqrestore(&netdev_endpoint_lock, netdev_flags);
        goto attach_failed;
    }
    for (uint32_t waited = 0; waited < NETDEV_ATTACH_TIMEOUT_TICKS; ++waited) {
        netdev_flags = spin_lock_irqsave(&netdev_endpoint_lock);
        int complete = free_slot->attach_complete;
        int attached = free_slot->active &&
            free_slot->netif_state == NETDEV_NETIF_ATTACHED &&
            free_slot->attach_result == 0U;
        spin_unlock_irqrestore(&netdev_endpoint_lock, netdev_flags);
        if (complete) {
            if (attached && !control_endpoint) return 0;
            if (attached) {
                ipc_msg_t admin_event = {0};
                admin_event.label = OS_NETDEV_ADMIN_EVENT_LABEL;
                admin_event.data[0] = 1U;
                admin_event.data[1] = OS_NETDEV_ADMIN_UP;
                admin_event.data[2] = guest_netdev_identity;
                admin_event.cap_handle = -1;
                sched_lock();
                netdev_flags = spin_lock_irqsave(&netdev_endpoint_lock);
                int event_ready = free_slot->active &&
                    free_slot->netif_state == NETDEV_NETIF_ATTACHED &&
                    free_slot->control_endpoint == control_endpoint &&
                    free_slot->admin_sequence == 0U &&
                    !free_slot->admin_up && !control_endpoint->closed;
                int event_result = event_ready
                    ? endpoint_notify_locked(control_endpoint, &admin_event)
                    : -1;
                if (event_result == 0) {
                    free_slot->admin_sequence = 1U;
                    free_slot->admin_up = 1U;
                }
                spin_unlock_irqrestore(&netdev_endpoint_lock, netdev_flags);
                sched_unlock();
                if (event_result == 0) return 0;
                /* Never leave a visible OS netif without its driver open
                 * transition queued. Teardown remains retryable via the
                 * normal deferred netif detach state machine. */
                goto attach_failed;
            }
            goto attach_failed;
        }
        sched_sleep_ticks(1U);
    }

attach_failed:
    sched_lock();
        if (free_slot->active) netdev_endpoint_clear_locked(free_slot);
    sched_unlock();
    return -1;
}

int netdev_endpoint_tx_enqueue_pbuf(uint8_t bus, uint8_t pci_device,
                                    uint8_t function,
                                    const struct pbuf *packet) {
    if (!packet) return -2;
    endpoint_t *notify_endpoint = 0;
    uint64_t sequence = 0;
    uint16_t length = packet->tot_len;
    uint64_t flags = spin_lock_irqsave(&netdev_endpoint_lock);
    netdev_endpoint_t *slot = 0;
    for (uint32_t i = 0; i < NETDEV_ENDPOINT_MAX; ++i) {
        netdev_endpoint_t *candidate = &netdev_endpoints[i];
        if (candidate->active && candidate->bus == bus &&
            candidate->pci_device == pci_device &&
            candidate->function == function) {
            slot = candidate;
            break;
        }
    }
    if (!slot) {
        spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
        return 1;
    }
    if (packet->tot_len < 14U ||
        packet->tot_len > OS_NETDEV_ETHERNET_MAX_FRAME) {
        spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
        return -2;
    }
    if (slot->tx_count == OS_NETDEV_TX_QUEUE_DEPTH) {
        spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
        return -1;
    }
    uint32_t tail = (slot->tx_head + slot->tx_count) %
                    OS_NETDEV_TX_QUEUE_DEPTH;
    netdev_tx_packet_t *queued = &slot->tx[tail];
    uint16_t copied = pbuf_copy_partial((struct pbuf *)packet, queued->bytes,
                                        length, 0);
    if (copied != length) {
        memset(queued, 0, sizeof(*queued));
        spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
        return -2;
    }
    sequence = ++netdev_tx_sequence;
    if (!sequence) sequence = ++netdev_tx_sequence;
    queued->sequence = sequence;
    queued->length = length;
    slot->tx_count++;
    notify_endpoint = slot->endpoint;
    endpoint_hold(notify_endpoint);
    spin_unlock_irqrestore(&netdev_endpoint_lock, flags);

    ipc_msg_t event = {0};
    event.label = OS_NETDEV_TX_EVENT_LABEL;
    event.data[0] = sequence;
    event.data[1] = length;
    event.cap_handle = -1;
    sched_lock();
    flags = spin_lock_irqsave(&netdev_endpoint_lock);
    int still_queued = slot->active && slot->endpoint == notify_endpoint;
    if (still_queued) {
        still_queued = 0;
        for (uint32_t i = 0; i < slot->tx_count; ++i) {
            const netdev_tx_packet_t *pending = &slot->tx[
                (slot->tx_head + i) % OS_NETDEV_TX_QUEUE_DEPTH];
            if (pending->sequence == sequence) {
                still_queued = 1;
                break;
            }
        }
    }
    spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
    if (still_queued && !notify_endpoint->closed)
        (void)endpoint_notify_locked(notify_endpoint, &event);
    sched_unlock();
    endpoint_release(notify_endpoint);
    return 0;
}

static netdev_endpoint_t *netdev_endpoint_resolve_locked(
    thread_t *caller, int device_handle, int endpoint_handle) {
    void *device = cap_resolve_rights(caller, device_handle, OBJ_DEVICE,
                                      CAP_READ | CAP_WRITE);
    endpoint_t *endpoint = cap_resolve_rights(
        caller, endpoint_handle, OBJ_ENDPOINT, CAP_READ | CAP_WRITE);
    uint64_t group_id = caller->group_id ? caller->group_id : caller->id;
    if (!device || !endpoint) return 0;
    for (uint32_t i = 0; i < NETDEV_ENDPOINT_MAX; ++i) {
        netdev_endpoint_t *slot = &netdev_endpoints[i];
        if (slot->active && slot->device == device &&
            slot->endpoint == endpoint && slot->owner_group_id == group_id)
            return slot;
    }
    return 0;
}

int netdev_endpoint_set_link_state(struct thread *raw_caller,
                                   int device_handle, int endpoint_handle,
                                   uint32_t link_up) {
    thread_t *caller = raw_caller;
    netdev_endpoint_t *slot;
    uint8_t previous;
    int schedule = 0;
    if (!caller || device_handle < 0 || endpoint_handle < 0 || link_up > 1U)
        return -1;
    sched_lock();
    slot = netdev_endpoint_resolve_locked(
        caller, device_handle, endpoint_handle);
    if (!slot) {
        sched_unlock();
        return -1;
    }
    uint64_t flags = spin_lock_irqsave(&netdev_endpoint_lock);
    if (!slot->active || slot->netif_state != NETDEV_NETIF_ATTACHED) {
        spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
        sched_unlock();
        return -1;
    }
    previous = slot->desired_link_up;
    if (previous == (uint8_t)link_up && !slot->link_state_pending) {
        spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
        sched_unlock();
        return 0;
    }
    slot->desired_link_up = (uint8_t)link_up;
    if (!slot->link_state_pending) {
        slot->link_state_pending = 1U;
        schedule = 1;
    }
    spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
    sched_unlock();

    if (!schedule) return 0; /* one callback coalesces to the latest state */
    if (tcpip_callback(netdev_netif_link_state_callback, slot) == ERR_OK)
        return 0;

    flags = spin_lock_irqsave(&netdev_endpoint_lock);
    if (slot->active && slot->link_state_pending &&
        slot->desired_link_up == (uint8_t)link_up) {
        slot->desired_link_up = previous;
        slot->link_state_pending = 0U;
    }
    spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
    return -1;
}

int netdev_endpoint_tx_dequeue(struct thread *raw_caller, int device_handle,
                               int endpoint_handle, uint64_t frame_user_ptr,
                               uint32_t capacity, uint64_t sequence_user_ptr,
                               netdev_copyout_fn copyout) {
    thread_t *caller = raw_caller;
    if (!caller || device_handle < 0 || endpoint_handle < 0 ||
        !frame_user_ptr || !sequence_user_ptr || !copyout)
        return -1;
    if (capacity > OS_NETDEV_ETHERNET_MAX_FRAME ||
        frame_user_ptr > UINT64_MAX - capacity ||
        sequence_user_ptr > UINT64_MAX - sizeof(uint64_t) ||
        (capacity && frame_user_ptr < sequence_user_ptr + sizeof(uint64_t) &&
         sequence_user_ptr < frame_user_ptr + capacity))
        return -1;
    uint8_t frame[OS_NETDEV_ETHERNET_MAX_FRAME];
    uint64_t sequence = 0;
    uint16_t length = 0;
    uint64_t lease_thread = caller->id;
    sched_lock();
    netdev_endpoint_t *slot = netdev_endpoint_resolve_locked(
        caller, device_handle, endpoint_handle);
    if (!slot) {
        sched_unlock();
        return -1;
    }
    uint64_t flags = spin_lock_irqsave(&netdev_endpoint_lock);
    if (!slot->active || !slot->tx_count) {
        spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
        sched_unlock();
        return -11; /* EAGAIN */
    }
    netdev_tx_packet_t *queued = &slot->tx[slot->tx_head];
    if (queued->leased && queued->lease_thread_id != caller->id) {
        spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
        sched_unlock();
        return -11;
    }
    if (capacity < queued->length) {
        spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
        sched_unlock();
        return -90; /* EMSGSIZE */
    }
    queued->leased = 1;
    queued->lease_thread_id = lease_thread;
    sequence = queued->sequence;
    length = queued->length;
    memcpy(frame, queued->bytes, length);
    spin_unlock_irqrestore(&netdev_endpoint_lock, flags);

    int copied = copyout(caller, frame_user_ptr, frame, length) == 0 &&
                 copyout(caller, sequence_user_ptr, &sequence,
                         sizeof(sequence)) == 0;
    if (!copied) {
        flags = spin_lock_irqsave(&netdev_endpoint_lock);
        if (slot->active && slot->tx_count) {
            queued = &slot->tx[slot->tx_head];
            if (queued->sequence == sequence && queued->leased &&
                queued->lease_thread_id == lease_thread) {
                queued->leased = 0;
                queued->lease_thread_id = 0;
            }
        }
        spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
        sched_unlock();
        return -14; /* EFAULT */
    }
    sched_unlock();
    return (int)length;
}

int netdev_endpoint_tx_ack(struct thread *raw_caller, int device_handle,
                           int endpoint_handle, uint64_t sequence) {
    thread_t *caller = raw_caller;
    if (!caller || device_handle < 0 || endpoint_handle < 0 || !sequence)
        return -1;
    sched_lock();
    netdev_endpoint_t *slot = netdev_endpoint_resolve_locked(
        caller, device_handle, endpoint_handle);
    if (!slot) {
        sched_unlock();
        return -1;
    }
    uint64_t flags = spin_lock_irqsave(&netdev_endpoint_lock);
    if (!slot->active || !slot->tx_count) {
        spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
        sched_unlock();
        return -11;
    }
    netdev_tx_packet_t *queued = &slot->tx[slot->tx_head];
    if (!queued->leased || queued->lease_thread_id != caller->id ||
        queued->sequence != sequence) {
        spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
        sched_unlock();
        return -1;
    }
    memset(queued, 0, sizeof(*queued));
    slot->tx_head = (slot->tx_head + 1U) % OS_NETDEV_TX_QUEUE_DEPTH;
    slot->tx_count--;
    spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
    sched_unlock();
    return 0;
}

int netdev_endpoint_rx_submit(struct thread *raw_caller, int device_handle,
                              int endpoint_handle, uint64_t frame_user_ptr,
                              uint32_t length, netdev_copyin_fn copyin) {
    thread_t *caller = raw_caller;
    if (!caller || device_handle < 0 || endpoint_handle < 0 ||
        !frame_user_ptr || !copyin ||
        length < OS_NETDEV_ETHERNET_MIN_FRAME ||
        length > OS_NETDEV_ETHERNET_MAX_FRAME ||
        frame_user_ptr > UINT64_MAX - length)
        return -1;

    uint8_t frame[OS_NETDEV_ETHERNET_MAX_FRAME];
    sched_lock();
    netdev_endpoint_t *slot = netdev_endpoint_resolve_locked(
        caller, device_handle, endpoint_handle);
    if (!slot) {
        sched_unlock();
        return -1;
    }
    uint64_t flags = spin_lock_irqsave(&netdev_endpoint_lock);
    if (!slot->active || slot->netif_state != NETDEV_NETIF_ATTACHED ||
        slot->rx_inflight == UINT32_MAX) {
        spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
        sched_unlock();
        return -19; /* ENODEV */
    }
    ++slot->rx_inflight;
    spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
    sched_unlock();

    if (copyin(caller, frame_user_ptr, frame, length) != 0) {
        flags = spin_lock_irqsave(&netdev_endpoint_lock);
        if (!slot->rx_inflight) {
            spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
            kpanic("netdev RX in-flight accounting underflow");
        }
        --slot->rx_inflight;
        spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
        return -14; /* EFAULT */
    }

    struct pbuf *packet = pbuf_alloc(PBUF_RAW, (u16_t)length, PBUF_RAM);
    if (!packet || pbuf_take(packet, frame, (u16_t)length) != ERR_OK) {
        if (packet) pbuf_free(packet);
        flags = spin_lock_irqsave(&netdev_endpoint_lock);
        if (!slot->rx_inflight) {
            spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
            kpanic("netdev RX in-flight accounting underflow");
        }
        --slot->rx_inflight;
        spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
        return -12; /* ENOMEM */
    }

    flags = spin_lock_irqsave(&netdev_endpoint_lock);
    int still_active = slot->active &&
        slot->netif_state == NETDEV_NETIF_ATTACHED;
    spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
    err_t input_result = still_active && slot->netif.input
        ? slot->netif.input(packet, &slot->netif) : ERR_IF;

    flags = spin_lock_irqsave(&netdev_endpoint_lock);
    if (!slot->rx_inflight) {
        spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
        kpanic("netdev RX in-flight accounting underflow");
    }
    --slot->rx_inflight;
    spin_unlock_irqrestore(&netdev_endpoint_lock, flags);

    if (input_result != ERR_OK) {
        pbuf_free(packet);
        return input_result == ERR_MEM ? -12 : -5; /* ENOMEM / EIO */
    }
    /* tcpip_input now owns the pbuf; the input queue is bounded and may return
     * ERR_MEM instead of accepting when it is saturated. */
    return (int)length;
}

int netdev_endpoint_admin_down_group_locked(
    uint64_t group_id, endpoint_t *control_endpoint,
    uint64_t *guest_netdev_identity) {
    netdev_endpoint_t *match = 0;
    if (!group_id || !control_endpoint || !guest_netdev_identity) return -1;
    *guest_netdev_identity = 0U;
    for (uint32_t i = 0; i < NETDEV_ENDPOINT_MAX; ++i) {
        netdev_endpoint_t *slot = &netdev_endpoints[i];
        if (!slot->active || slot->owner_group_id != group_id) continue;
        if (match) return -1; /* One isolated group may own one netif only. */
        match = slot;
    }
    if (!match) return 0;
    if (match->control_endpoint != control_endpoint ||
        !match->guest_netdev_identity ||
        match->admin_sequence == 0U || match->admin_sequence == UINT64_MAX)
        return -1;
    uint64_t flags = spin_lock_irqsave(&netdev_endpoint_lock);
    if (!match->active || match->owner_group_id != group_id ||
        !match->admin_up ||
        match->control_endpoint->closed) {
        spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
        return -1;
    }
    match->admin_up = 0U;
    match->admin_sequence++;
    *guest_netdev_identity = match->guest_netdev_identity;
    spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
    return 1;
}

void netdev_endpoint_admin_rollback_down_group_locked(
    uint64_t group_id, uint64_t guest_netdev_identity) {
    if (!group_id || !guest_netdev_identity) return;
    for (uint32_t i = 0; i < NETDEV_ENDPOINT_MAX; ++i) {
        netdev_endpoint_t *slot = &netdev_endpoints[i];
        if (!slot->active || slot->owner_group_id != group_id ||
            slot->guest_netdev_identity != guest_netdev_identity)
            continue;
        uint64_t flags = spin_lock_irqsave(&netdev_endpoint_lock);
        if (slot->active && slot->owner_group_id == group_id &&
            slot->guest_netdev_identity == guest_netdev_identity &&
            !slot->admin_up && slot->admin_sequence == 2U) {
            slot->admin_up = 1U;
            slot->admin_sequence = 1U;
        }
        spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
        return;
    }
}

int netdev_endpoint_unregister(struct thread *caller, int device_handle) {
    if (!caller || device_handle < 0) return -1;
    sched_lock();
    void *device = cap_resolve_rights(caller, device_handle, OBJ_DEVICE,
                                      CAP_READ);
    uint64_t group_id = caller->group_id ? caller->group_id : caller->id;
    if (!device) {
        sched_unlock();
        return -1;
    }
    for (uint32_t i = 0; i < NETDEV_ENDPOINT_MAX; ++i) {
        netdev_endpoint_t *slot = &netdev_endpoints[i];
        if (slot->active && slot->device == device &&
            slot->owner_group_id == group_id) {
            netdev_endpoint_clear_locked(slot);
            sched_unlock();
            return 0;
        }
    }
    sched_unlock();
    return -1;
}

void netdev_endpoint_thread_exit_locked(struct thread *thread) {
    if (!thread) return;
    for (uint32_t i = 0; i < NETDEV_ENDPOINT_MAX; ++i) {
        netdev_endpoint_t *slot = &netdev_endpoints[i];
        if (slot->active && slot->owner_thread_id == thread->id)
            netdev_endpoint_clear_locked(slot);
        else if (slot->active) {
            uint64_t flags = spin_lock_irqsave(&netdev_endpoint_lock);
            for (uint32_t j = 0; j < slot->tx_count; ++j) {
                netdev_tx_packet_t *packet = &slot->tx[
                    (slot->tx_head + j) % OS_NETDEV_TX_QUEUE_DEPTH];
                if (packet->leased &&
                    packet->lease_thread_id == thread->id) {
                    packet->leased = 0;
                    packet->lease_thread_id = 0;
                }
            }
            spin_unlock_irqrestore(&netdev_endpoint_lock, flags);
        }
    }
}

void netdev_endpoint_device_revoke_locked(void *device, uint8_t rights) {
    if (!device || !(rights & (CAP_READ | CAP_WRITE))) return;
    for (uint32_t i = 0; i < NETDEV_ENDPOINT_MAX; ++i) {
        netdev_endpoint_t *slot = &netdev_endpoints[i];
        if (slot->active && slot->device == device)
            netdev_endpoint_clear_locked(slot);
    }
}
