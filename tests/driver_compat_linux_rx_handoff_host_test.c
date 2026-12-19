#include "../kernel/user/driver_compat_linux_rx_handoff.h"
#include "../kernel/include/abi/netdev.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    uint8_t guest_frame[OS_NETDEV_ETHERNET_MAX_FRAME];
    uint8_t submitted_frame[OS_NETDEV_ETHERNET_MAX_FRAME];
    uint64_t data_address;
    uint32_t length;
    uint32_t refs;
    uint32_t inspect_count;
    uint32_t copy_count;
    uint32_t submit_count;
    uint32_t consume_count;
    uint32_t release_count;
    uint32_t claimed;
    int inspect_ok;
    int copy_ok;
    int submit_ok;
    int consume_ok;
} fixture_t;

static int inspect(void *opaque, uint64_t skb, uint64_t *data,
                   uint32_t *length) {
    fixture_t *f = opaque;
    ++f->inspect_count;
    if (skb != UINT64_C(0x1000) || !f->inspect_ok || !f->refs ||
        f->claimed) return -1;
    f->claimed = 1U;
    *data = f->data_address;
    *length = f->length;
    return 0;
}

static int copy_guest(void *opaque, uint64_t address, void *destination,
                      uint32_t length) {
    fixture_t *f = opaque;
    ++f->copy_count;
    if (!f->copy_ok || address != f->data_address ||
        length > sizeof(f->guest_frame)) return -1;
    memcpy(destination, f->guest_frame, length);
    return 0;
}

static int submit_frame(void *opaque, const void *frame, uint32_t length) {
    fixture_t *f = opaque;
    ++f->submit_count;
    if (!f->submit_ok || length > sizeof(f->submitted_frame)) return -1;
    memcpy(f->submitted_frame, frame, length);
    return (int)length;
}

static int consume_skb(void *opaque, uint64_t skb) {
    fixture_t *f = opaque;
    ++f->consume_count;
    if (skb != UINT64_C(0x1000) || !f->consume_ok || !f->refs) return -1;
    --f->refs;
    if (!f->refs) ++f->release_count;
    return 0;
}

static const driver_compat_linux_rx_handoff_ops_t ops = {
    .inspect_owned_skb = inspect,
    .copy_guest = copy_guest,
    .submit_frame = submit_frame,
    .consume_skb = consume_skb,
};

static void init(fixture_t *f) {
    memset(f, 0, sizeof(*f));
    f->data_address = UINT64_C(0xffff888000001000);
    f->length = 64U;
    f->refs = 1U;
    f->inspect_ok = 1;
    f->copy_ok = 1;
    f->submit_ok = 1;
    f->consume_ok = 1;
    for (uint32_t i = 0; i < sizeof(f->guest_frame); ++i)
        f->guest_frame[i] = (uint8_t)(i * 13U + 7U);
}

static int expect(int condition, const char *name) {
    if (condition) return 0;
    fprintf(stderr, "FAIL %s\n", name);
    return 1;
}

int main(void) {
    fixture_t f;
    int failures = 0;

    init(&f);
    failures += expect(driver_compat_linux_rx_handoff(&ops, &f, 0x1000U) == 1,
                       "accepted frame result");
    failures += expect(f.inspect_count == 1U && f.copy_count == 1U &&
                       f.submit_count == 1U && f.consume_count == 1U &&
                       f.release_count == 1U,
                       "accepted frame copy/submit/consume exactly once");
    failures += expect(memcmp(f.guest_frame, f.submitted_frame,
                              f.length) == 0,
                       "payload copied unchanged");
    failures += expect(driver_compat_linux_rx_handoff(&ops, &f, 0x1000U) == -1 &&
                       f.submit_count == 1U && f.consume_count == 1U,
                       "duplicate skb handoff rejected without double release");

    init(&f);
    f.copy_ok = 0;
    failures += expect(driver_compat_linux_rx_handoff(&ops, &f, 0x1000U) == 0 &&
                       f.submit_count == 0U && f.consume_count == 1U &&
                       f.release_count == 1U,
                       "bad guest range drops and consumes once");

    init(&f);
    f.length = OS_NETDEV_ETHERNET_MAX_FRAME + 1U;
    failures += expect(driver_compat_linux_rx_handoff(&ops, &f, 0x1000U) == 0 &&
                       f.copy_count == 0U && f.submit_count == 0U &&
                       f.consume_count == 1U,
                       "oversized skb drops without copy and consumes");

    init(&f);
    f.submit_ok = 0;
    failures += expect(driver_compat_linux_rx_handoff(&ops, &f, 0x1000U) == 0 &&
                       f.submit_count == 1U && f.consume_count == 1U &&
                       f.release_count == 1U,
                       "RX_SUBMIT failure drops and consumes once");

    init(&f);
    f.refs = 2U;
    failures += expect(driver_compat_linux_rx_handoff(&ops, &f, 0x1000U) == 1 &&
                       f.refs == 1U && f.release_count == 0U &&
                       f.consume_count == 1U,
                       "shared skb reference decremented, backing retained");
    failures += expect(driver_compat_linux_rx_handoff(&ops, &f, 0x1000U) == -1 &&
                       f.submit_count == 1U && f.consume_count == 1U &&
                       f.refs == 1U,
                       "shared skb cannot be submitted/released twice");

    init(&f);
    f.data_address = UINT64_MAX - 31U;
    failures += expect(driver_compat_linux_rx_handoff(&ops, &f, 0x1000U) == 0 &&
                       f.copy_count == 0U && f.submit_count == 0U &&
                       f.consume_count == 1U,
                       "overflowing guest payload span drops and consumes");

    init(&f);
    f.consume_ok = 0;
    failures += expect(driver_compat_linux_rx_handoff(&ops, &f, 0x1000U) == -1 &&
                       f.consume_count == 1U,
                       "consume failure fails closed after submit");

    init(&f);
    f.inspect_ok = 0;
    failures += expect(driver_compat_linux_rx_handoff(&ops, &f, 0x1000U) == -1 &&
                       f.copy_count == 0U && f.submit_count == 0U &&
                       f.consume_count == 0U,
                       "unowned skb is neither copied nor released");

    return failures ? 1 : 0;
}
