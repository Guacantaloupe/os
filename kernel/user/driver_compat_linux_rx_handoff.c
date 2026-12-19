#include "driver_compat_linux_rx_handoff.h"

#include "../include/abi/netdev.h"

int driver_compat_linux_rx_handoff(
    const driver_compat_linux_rx_handoff_ops_t *ops, void *context,
    uint64_t skb) {
    uint8_t frame[OS_NETDEV_ETHERNET_MAX_FRAME];
    uint64_t data_address = 0U;
    uint32_t length = 0U;
    int accepted = 0;

    if (!ops || !ops->inspect_owned_skb || !ops->copy_guest ||
        !ops->submit_frame || !ops->consume_skb || !context || !skb)
        return -1;

    /* Inspect before touching guest payload. A failure means the runner has
     * no proof it owns a releasable skb, so it must not guess/free it. */
    if (ops->inspect_owned_skb(context, skb, &data_address, &length) != 0)
        return -1;

    if (length >= OS_NETDEV_ETHERNET_MIN_FRAME &&
        length <= OS_NETDEV_ETHERNET_MAX_FRAME && data_address &&
        data_address <= UINT64_MAX - length &&
        ops->copy_guest(context, data_address, frame, length) == 0) {
        int result = ops->submit_frame(context, frame, length);
        accepted = result == (int)length;
    }

    /* napi_gro_receive takes skb ownership even when the network stack drops
     * the packet. The bridge submits a private copy, so release the Linux skb
     * once whether copy/submit succeeds or drops. */
    int consumed = ops->consume_skb(context, skb);
    for (uint32_t i = 0U; i < sizeof(frame); ++i) frame[i] = 0U;
    if (consumed != 0) return -1;
    return accepted ? 1 : 0;
}
