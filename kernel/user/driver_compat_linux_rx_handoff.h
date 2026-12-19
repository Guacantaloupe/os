#ifndef DRIVER_COMPAT_LINUX_RX_HANDOFF_H
#define DRIVER_COMPAT_LINUX_RX_HANDOFF_H

#include <stdint.h>

typedef struct {
    /* Must validate the pinned skb allocation, data pointer, linear length,
     * refcount/shared-info state, and backing page ownership, then atomically
     * claim this skb for its one permitted napi_gro_receive handoff. Reject a
     * second claim even when another skb reference keeps storage alive. */
    int (*inspect_owned_skb)(void *context, uint64_t skb,
                             uint64_t *data_address, uint32_t *length);
    /* Must enforce guest-readable range checks before copying. */
    int (*copy_guest)(void *context, uint64_t address,
                      void *destination, uint32_t length);
    /* Returns exactly length only when the OS network endpoint accepted the
     * complete private copy; all other results mean the packet was dropped. */
    int (*submit_frame)(void *context, const void *frame, uint32_t length);
    /* Must consume exactly one skb reference and reject double/stale release. */
    int (*consume_skb)(void *context, uint64_t skb);
} driver_compat_linux_rx_handoff_ops_t;

/* Consume an skb passed to napi_gro_receive. Return 1 when the OS endpoint
 * accepted the copied Ethernet frame, 0 when it was safely consumed/dropped,
 * and -1 when ownership could not be verified or the skb could not be
 * consumed. On -1, the caller must fail the runner closed. */
int driver_compat_linux_rx_handoff(
    const driver_compat_linux_rx_handoff_ops_t *ops, void *context,
    uint64_t skb);

#endif
