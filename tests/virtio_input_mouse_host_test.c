#include <stdio.h>
#include <string.h>
#include "../kernel/user/virtio_input_mouse.h"

#define CHECK(e) do { if (!(e)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #e); return 1; \
} } while (0)

typedef struct {
    os_linux_input_event_t events[VINPUT_MAX_REPORT_EVENTS];
    size_t count;
} batch_t;

static int feed(vinput_mouse_t *mouse, uint16_t type, uint16_t code,
                int32_t value, batch_t *batch) {
    size_t count = 0;
    batch->count = 0;
    int rc = vinput_mouse_feed(mouse, type, code, value, batch->events,
                               VINPUT_MAX_REPORT_EVENTS, &count);
    batch->count = count;
    return rc;
}

/* Mirror the kernel's input_event_valid() contract for generated events. */
static int event_is_valid(const os_linux_input_event_t *event) {
    if (!event || event->reserved) return 0;
    switch (event->type) {
    case OS_LINUX_INPUT_EVENT_MOUSE_MOTION:
        return event->code == 0 && event->value == 0 &&
               event->x >= -4096 && event->x <= 4096 &&
               event->y >= -4096 && event->y <= 4096;
    case OS_LINUX_INPUT_EVENT_MOUSE_BUTTON:
        return event->code >= OS_LINUX_MOUSE_BUTTON_LEFT &&
               event->code <= OS_LINUX_MOUSE_BUTTON_EXTRA &&
               (event->value == 0 || event->value == 1) &&
               event->x == 0 && event->y == 0;
    case OS_LINUX_INPUT_EVENT_MOUSE_AXIS:
        return event->code <= OS_LINUX_MOUSE_AXIS_HORIZONTAL &&
               event->value >= -16 && event->value <= 16 &&
               event->x == 0 && event->y == 0;
    default:
        return 0;
    }
}

static int all_valid(const batch_t *batch) {
    for (size_t i = 0; i < batch->count; ++i)
        if (!event_is_valid(&batch->events[i])) return 0;
    return 1;
}

static int count_type(const batch_t *batch, uint32_t type) {
    int count = 0;
    for (size_t i = 0; i < batch->count; ++i)
        if (batch->events[i].type == type) ++count;
    return count;
}

static int test_motion_and_wheel(void) {
    vinput_mouse_t mouse;
    vinput_mouse_reset(&mouse);
    batch_t batch;

    CHECK(feed(&mouse, VINPUT_EV_REL, VINPUT_REL_X, 200, &batch) == 0 &&
          batch.count == 0);
    CHECK(feed(&mouse, VINPUT_EV_REL, VINPUT_REL_Y, 50, &batch) == 0);
    CHECK(feed(&mouse, VINPUT_EV_REL, VINPUT_REL_WHEEL, 3, &batch) == 0);
    CHECK(feed(&mouse, VINPUT_EV_REL, VINPUT_REL_HWHEEL, -2, &batch) == 0);
    CHECK(feed(&mouse, VINPUT_EV_SYN, VINPUT_SYN_REPORT, 0, &batch) == 1);
    CHECK(batch.count == 3U && all_valid(&batch));
    CHECK(batch.events[0].type == OS_LINUX_INPUT_EVENT_MOUSE_MOTION &&
          batch.events[0].x == 200 && batch.events[0].y == 50);
    CHECK(batch.events[1].type == OS_LINUX_INPUT_EVENT_MOUSE_AXIS &&
          batch.events[1].code == OS_LINUX_MOUSE_AXIS_VERTICAL &&
          batch.events[1].value == 3);
    CHECK(batch.events[2].type == OS_LINUX_INPUT_EVENT_MOUSE_AXIS &&
          batch.events[2].code == OS_LINUX_MOUSE_AXIS_HORIZONTAL &&
          batch.events[2].value == -2);

    /* A positive REL_Y is screen-down positive; do not negate it. */
    CHECK(feed(&mouse, VINPUT_EV_REL, VINPUT_REL_Y, 1, &batch) == 0);
    CHECK(feed(&mouse, VINPUT_EV_SYN, VINPUT_SYN_REPORT, 0, &batch) == 1);
    CHECK(batch.count == 1U && batch.events[0].x == 0 &&
          batch.events[0].y == 1);
    return 0;
}

static int test_buttons(void) {
    vinput_mouse_t mouse;
    vinput_mouse_reset(&mouse);
    batch_t batch;
    static const uint32_t linux_codes[5] = {
        VINPUT_BTN_LEFT, VINPUT_BTN_RIGHT, VINPUT_BTN_MIDDLE,
        VINPUT_BTN_SIDE, VINPUT_BTN_EXTRA,
    };
    static const uint32_t os_codes[5] = {
        OS_LINUX_MOUSE_BUTTON_LEFT, OS_LINUX_MOUSE_BUTTON_RIGHT,
        OS_LINUX_MOUSE_BUTTON_MIDDLE, OS_LINUX_MOUSE_BUTTON_SIDE,
        OS_LINUX_MOUSE_BUTTON_EXTRA,
    };

    for (uint32_t i = 0; i < 5U; ++i) {
        CHECK(feed(&mouse, VINPUT_EV_KEY, (uint16_t)linux_codes[i], 1,
                   &batch) == 0);
    }
    CHECK(feed(&mouse, VINPUT_EV_SYN, VINPUT_SYN_REPORT, 0, &batch) == 1);
    CHECK(batch.count == 5U && all_valid(&batch));
    for (uint32_t i = 0; i < 5U; ++i) {
        CHECK(batch.events[i].type == OS_LINUX_INPUT_EVENT_MOUSE_BUTTON);
        CHECK(batch.events[i].code == os_codes[i]);
        CHECK(batch.events[i].value == 1);
    }
    for (uint32_t i = 0; i < 5U; ++i) {
        CHECK(feed(&mouse, VINPUT_EV_KEY, (uint16_t)linux_codes[i], 0,
                   &batch) == 0);
    }
    CHECK(feed(&mouse, VINPUT_EV_SYN, VINPUT_SYN_REPORT, 0, &batch) == 1);
    CHECK(batch.count == 5U && all_valid(&batch));
    for (uint32_t i = 0; i < 5U; ++i)
        CHECK(batch.events[i].code == os_codes[i] &&
              batch.events[i].value == 0);

    /* Duplicate state changes are not forwarded. */
    CHECK(feed(&mouse, VINPUT_EV_KEY, VINPUT_BTN_LEFT, 1, &batch) == 0);
    CHECK(feed(&mouse, VINPUT_EV_KEY, VINPUT_BTN_LEFT, 1, &batch) == 0);
    CHECK(feed(&mouse, VINPUT_EV_SYN, VINPUT_SYN_REPORT, 0, &batch) == 1);
    CHECK(batch.count == 1U && batch.events[0].code ==
          OS_LINUX_MOUSE_BUTTON_LEFT && batch.events[0].value == 1);

    /* Press and release inside one report keep both transitions in order. */
    CHECK(feed(&mouse, VINPUT_EV_KEY, VINPUT_BTN_LEFT, 0, &batch) == 0);
    CHECK(feed(&mouse, VINPUT_EV_SYN, VINPUT_SYN_REPORT, 0, &batch) == 1);
    CHECK(batch.count == 1U && batch.events[0].value == 0);
    CHECK(feed(&mouse, VINPUT_EV_KEY, VINPUT_BTN_LEFT, 1, &batch) == 0);
    CHECK(feed(&mouse, VINPUT_EV_KEY, VINPUT_BTN_LEFT, 0, &batch) == 0);
    CHECK(feed(&mouse, VINPUT_EV_SYN, VINPUT_SYN_REPORT, 0, &batch) == 1);
    CHECK(batch.count == 2U);
    CHECK(batch.events[0].code == OS_LINUX_MOUSE_BUTTON_LEFT &&
          batch.events[0].value == 1);
    CHECK(batch.events[1].code == OS_LINUX_MOUSE_BUTTON_LEFT &&
          batch.events[1].value == 0);
    return 0;
}

static int test_splitting(void) {
    vinput_mouse_t mouse;
    vinput_mouse_reset(&mouse);
    batch_t batch;
    int64_t sx = 0, sy = 0;

    CHECK(feed(&mouse, VINPUT_EV_REL, VINPUT_REL_X, 5000, &batch) == 0);
    CHECK(feed(&mouse, VINPUT_EV_REL, VINPUT_REL_Y, -10000, &batch) == 0);
    CHECK(feed(&mouse, VINPUT_EV_SYN, VINPUT_SYN_REPORT, 0, &batch) == 1);
    CHECK(batch.count == 3U && all_valid(&batch));
    for (size_t i = 0; i < batch.count; ++i) {
        CHECK(batch.events[i].type ==
              OS_LINUX_INPUT_EVENT_MOUSE_MOTION);
        CHECK(batch.events[i].x >= -4096 && batch.events[i].x <= 4096);
        CHECK(batch.events[i].y >= -4096 && batch.events[i].y <= 4096);
        sx += batch.events[i].x;
        sy += batch.events[i].y;
    }
    CHECK(sx == 5000 && sy == -10000);

    CHECK(feed(&mouse, VINPUT_EV_REL, VINPUT_REL_WHEEL, 100, &batch) == 0);
    CHECK(feed(&mouse, VINPUT_EV_REL, VINPUT_REL_HWHEEL, -100, &batch) == 0);
    CHECK(feed(&mouse, VINPUT_EV_SYN, VINPUT_SYN_REPORT, 0, &batch) == 1);
    CHECK(batch.count == 14U && all_valid(&batch));
    sx = 0; sy = 0;
    for (size_t i = 0; i < batch.count; ++i) {
        CHECK(batch.events[i].type == OS_LINUX_INPUT_EVENT_MOUSE_AXIS);
        if (batch.events[i].code == OS_LINUX_MOUSE_AXIS_VERTICAL)
            sx += batch.events[i].value;
        else if (batch.events[i].code == OS_LINUX_MOUSE_AXIS_HORIZONTAL)
            sy += batch.events[i].value;
        else
            return 1;
    }
    CHECK(sx == 100 && sy == -100);
    return 0;
}

static int test_saturation_and_limits(void) {
    vinput_mouse_t mouse;
    vinput_mouse_reset(&mouse);
    batch_t batch;

    /* One maximal report exactly fills the 32-event injection batch. */
    CHECK(feed(&mouse, VINPUT_EV_REL, VINPUT_REL_X, 100000, &batch) == 0);
    CHECK(feed(&mouse, VINPUT_EV_REL, VINPUT_REL_Y, -100000, &batch) == 0);
    CHECK(feed(&mouse, VINPUT_EV_REL, VINPUT_REL_WHEEL, 100000, &batch) == 0);
    CHECK(feed(&mouse, VINPUT_EV_REL, VINPUT_REL_HWHEEL, -100000,
               &batch) == 0);
    (void)feed(&mouse, VINPUT_EV_KEY, VINPUT_BTN_LEFT, 1, &batch);
    (void)feed(&mouse, VINPUT_EV_KEY, VINPUT_BTN_LEFT, 0, &batch);
    (void)feed(&mouse, VINPUT_EV_KEY, VINPUT_BTN_LEFT, 1, &batch);
    (void)feed(&mouse, VINPUT_EV_KEY, VINPUT_BTN_RIGHT, 1, &batch);
    (void)feed(&mouse, VINPUT_EV_KEY, VINPUT_BTN_MIDDLE, 1, &batch);
    (void)feed(&mouse, VINPUT_EV_KEY, VINPUT_BTN_SIDE, 1, &batch);
    (void)feed(&mouse, VINPUT_EV_KEY, VINPUT_BTN_EXTRA, 1, &batch);
    (void)feed(&mouse, VINPUT_EV_KEY, VINPUT_BTN_RIGHT, 0, &batch);
    CHECK(feed(&mouse, VINPUT_EV_SYN, VINPUT_SYN_REPORT, 0, &batch) == 1);
    CHECK(batch.count == VINPUT_MAX_REPORT_EVENTS && all_valid(&batch));
    CHECK(count_type(&batch, OS_LINUX_INPUT_EVENT_MOUSE_MOTION) == 8);
    CHECK(count_type(&batch, OS_LINUX_INPUT_EVENT_MOUSE_AXIS) == 16);
    CHECK(count_type(&batch, OS_LINUX_INPUT_EVENT_MOUSE_BUTTON) == 8);
    CHECK(mouse.saturated_axes > 0U);
    int vsum = 0, hsum = 0;
    int64_t mx = 0, my = 0;
    for (size_t i = 0; i < batch.count; ++i) {
        if (batch.events[i].type == OS_LINUX_INPUT_EVENT_MOUSE_MOTION) {
            mx += batch.events[i].x;
            my += batch.events[i].y;
        }
        if (batch.events[i].type != OS_LINUX_INPUT_EVENT_MOUSE_AXIS) continue;
        if (batch.events[i].code == OS_LINUX_MOUSE_AXIS_VERTICAL)
            vsum += batch.events[i].value;
        else
            hsum += batch.events[i].value;
    }
    CHECK(mx == 32768 && my == -32768);
    CHECK(vsum == 128 && hsum == -128);

    /* A ninth button transition in one report is a protocol fault. */
    vinput_mouse_reset(&mouse);
    (void)feed(&mouse, VINPUT_EV_KEY, VINPUT_BTN_LEFT, 1, &batch);
    (void)feed(&mouse, VINPUT_EV_KEY, VINPUT_BTN_LEFT, 0, &batch);
    (void)feed(&mouse, VINPUT_EV_KEY, VINPUT_BTN_LEFT, 1, &batch);
    (void)feed(&mouse, VINPUT_EV_KEY, VINPUT_BTN_RIGHT, 1, &batch);
    (void)feed(&mouse, VINPUT_EV_KEY, VINPUT_BTN_RIGHT, 0, &batch);
    (void)feed(&mouse, VINPUT_EV_KEY, VINPUT_BTN_RIGHT, 1, &batch);
    (void)feed(&mouse, VINPUT_EV_KEY, VINPUT_BTN_MIDDLE, 1, &batch);
    (void)feed(&mouse, VINPUT_EV_KEY, VINPUT_BTN_MIDDLE, 0, &batch);
    CHECK(feed(&mouse, VINPUT_EV_KEY, VINPUT_BTN_LEFT, 0, &batch) == -1);
    return 0;
}

static int test_invalid_and_report_bounds(void) {
    vinput_mouse_t mouse;
    vinput_mouse_reset(&mouse);
    batch_t batch;

    CHECK(feed(&mouse, 99U, 0U, 0, &batch) == 0);
    CHECK(feed(&mouse, VINPUT_EV_KEY, 0x1EU /* KEY_A */, 1, &batch) == 0);
    CHECK(feed(&mouse, VINPUT_EV_KEY, VINPUT_BTN_LEFT, 2, &batch) == 0);
    CHECK(feed(&mouse, VINPUT_EV_REL, VINPUT_REL_WHEEL_HI_RES, 5,
               &batch) == 0);
    CHECK(feed(&mouse, VINPUT_EV_REL, 99U, 1, &batch) == 0);
    CHECK(feed(&mouse, VINPUT_EV_SYN, 1U, 0, &batch) == 0);
    CHECK(mouse.invalid_events == 1U && mouse.ignored_events == 5U);
    CHECK(feed(&mouse, VINPUT_EV_SYN, VINPUT_SYN_REPORT, 0, &batch) == 1);
    CHECK(batch.count == 0U);

    /* A report may contain 256 raw events including SYN_REPORT. */
    vinput_mouse_reset(&mouse);
    for (uint32_t i = 0; i < 255U; ++i)
        CHECK(feed(&mouse, VINPUT_EV_REL, VINPUT_REL_X, 0, &batch) == 0);
    CHECK(feed(&mouse, VINPUT_EV_SYN, VINPUT_SYN_REPORT, 0, &batch) == 1);
    CHECK(batch.count == 0U);

    /* The 257th raw event, or a SYN after 256 others, is a protocol fault. */
    vinput_mouse_reset(&mouse);
    for (uint32_t i = 0; i < 256U; ++i)
        CHECK(feed(&mouse, VINPUT_EV_REL, VINPUT_REL_X, 0, &batch) == 0);
    CHECK(feed(&mouse, VINPUT_EV_SYN, VINPUT_SYN_REPORT, 0, &batch) == -1);

    vinput_mouse_reset(&mouse);
    CHECK(feed(&mouse, VINPUT_EV_SYN, VINPUT_SYN_REPORT, 0, &batch) == 1);
    CHECK(batch.count == 0U);
    return 0;
}

int main(void) {
    if (test_motion_and_wheel() != 0) return 1;
    if (test_buttons() != 0) return 1;
    if (test_splitting() != 0) return 1;
    if (test_saturation_and_limits() != 0) return 1;
    if (test_invalid_and_report_bounds() != 0) return 1;
    puts("PASS virtio-input mouse motion/buttons/wheel mapping");
    puts("PASS virtio-input mouse split, saturation and batch bounds");
    puts("PASS virtio-input mouse invalid-event and report bounds");
    return 0;
}
