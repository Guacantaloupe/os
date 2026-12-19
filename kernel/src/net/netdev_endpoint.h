#ifndef KERNEL_NET_NETDEV_ENDPOINT_H
#define KERNEL_NET_NETDEV_ENDPOINT_H

#include <stdint.h>

struct thread;
struct endpoint;
struct pbuf;

typedef int (*netdev_copyout_fn)(struct thread *thread, uint64_t user_address,
                                const void *source, uint64_t length);
typedef int (*netdev_copyin_fn)(struct thread *thread, uint64_t user_address,
                               void *destination, uint64_t length);

/* Bind an assigned Ethernet Device capability to a live endpoint. The slot is
 * owned by the caller's thread group and revoked on teardown. Caller holds no
 * scheduler lock. */
int netdev_endpoint_register(struct thread *caller, int device_handle,
                             int endpoint_handle, int control_endpoint_handle,
                             uint64_t guest_netdev_identity,
                             const uint8_t mac[6]);
/* Marks a running group's assigned network interface administratively down.
 * Returns 1 when a transition was made, 0 when no interface is registered or
 * the interface was already down, and -1 for corrupt/ambiguous state. */
int netdev_endpoint_admin_down_group_locked(uint64_t group_id,
                                            struct endpoint *control_endpoint,
                                            uint64_t *guest_netdev_identity);
void netdev_endpoint_admin_rollback_down_group_locked(
    uint64_t group_id, uint64_t guest_netdev_identity);
int netdev_endpoint_unregister(struct thread *caller, int device_handle);
int netdev_endpoint_set_link_state(struct thread *caller, int device_handle,
                                   int endpoint_handle, uint32_t link_up);
/* The native kernel NIC driver must claim its PCI slot before touching
 * MMIO/DMA. A native claim is intentionally permanent until reboot. */
int netdev_endpoint_native_pci_claim(uint8_t bus, uint8_t device,
                                     uint8_t function);
/* Returns 1 if this PCI function has no endpoint and the native NIC path may
 * proceed, 0 if queued, -1 for queue backpressure, -2 for invalid frame. */
int netdev_endpoint_tx_enqueue_pbuf(uint8_t bus, uint8_t device,
                                    uint8_t function,
                                    const struct pbuf *packet);
/* Dequeue copies the immutable kernel-owned frame to user memory and leases
 * its queue slot until the same group acknowledges that sequence. */
int netdev_endpoint_tx_dequeue(struct thread *caller, int device_handle,
                               int endpoint_handle, uint64_t frame_user_ptr,
                               uint32_t capacity, uint64_t sequence_user_ptr,
                               netdev_copyout_fn copyout);
int netdev_endpoint_tx_ack(struct thread *caller, int device_handle,
                           int endpoint_handle, uint64_t sequence);
int netdev_endpoint_rx_submit(struct thread *caller, int device_handle,
                              int endpoint_handle, uint64_t frame_user_ptr,
                              uint32_t length, netdev_copyin_fn copyin);
/* Called once lwIP's tcpip thread is ready; starts deferred netif teardown. */
int netdev_endpoint_lwip_service_start(void);

/* Teardown hooks. The scheduler lock must be held. */
void netdev_endpoint_thread_exit_locked(struct thread *thread);
void netdev_endpoint_device_revoke_locked(void *device, uint8_t rights);

#endif
