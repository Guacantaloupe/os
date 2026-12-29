#ifndef OS_KERNEL_USER_VIRTIO_INPUT_MOUSE_H
#define OS_KERNEL_USER_VIRTIO_INPUT_MOUSE_H

/* Bounded, host-testable mapping from VirtIO-input relative-pointer events
 * to the OS input-event ABI. Only the relative mouse subset is handled:
 * REL_X/REL_Y, REL_WHEEL/REL_HWHEEL and BTN_LEFT..BTN_EXTRA. Keyboard,
 * absolute-pointer and touch events stay unhandled and are ignored. */
#include <stddef.h>
#include <stdint.h>
#include "../include/abi/linux_display.h"

/* Linux input-event-codes.h values used by the VirtIO-input mouse. */
#define VINPUT_EV_SYN 0U
#define VINPUT_EV_KEY 1U
#define VINPUT_EV_REL 2U
#define VINPUT_SYN_REPORT 0U
#define VINPUT_REL_X 0U
#define VINPUT_REL_Y 1U
#define VINPUT_REL_HWHEEL 6U
#define VINPUT_REL_WHEEL 8U
#define VINPUT_REL_WHEEL_HI_RES 11U
#define VINPUT_REL_HWHEEL_HI_RES 12U
#define VINPUT_BTN_LEFT 0x110U
#define VINPUT_BTN_RIGHT 0x111U
#define VINPUT_BTN_MIDDLE 0x112U
#define VINPUT_BTN_SIDE 0x113U
#define VINPUT_BTN_EXTRA 0x114U

/* VirtIO-input reports events as { type, code, value } with little-endian
 * fields. Both supported targets are little-endian. */
typedef struct {
    uint16_t type;
    uint16_t code;
    int32_t value;
} vinput_wire_event_t;

_Static_assert(sizeof(vinput_wire_event_t) == 8U,
               "VirtIO-input event wire layout changed");

/* The OS input queue accepts at most 32 validated events per injection. */
#define VINPUT_MAX_REPORT_EVENTS 32U
#define VINPUT_MAX_BUTTON_TRANSITIONS 8U
#define VINPUT_MAX_REPORT_RAW_EVENTS 256U
#define VINPUT_MOTION_REPORT_MAX 32768
#define VINPUT_MOTION_STEP_MAX 4096
#define VINPUT_WHEEL_REPORT_MAX 128
#define VINPUT_WHEEL_STEP_MAX 16

_Static_assert(VINPUT_MOTION_REPORT_MAX >= VINPUT_MOTION_STEP_MAX &&
                   VINPUT_MOTION_REPORT_MAX % VINPUT_MOTION_STEP_MAX == 0 &&
                   VINPUT_MOTION_REPORT_MAX / VINPUT_MOTION_STEP_MAX <= 8,
               "VirtIO-input motion split bound changed");
_Static_assert(VINPUT_WHEEL_REPORT_MAX >= VINPUT_WHEEL_STEP_MAX &&
                   VINPUT_WHEEL_REPORT_MAX % VINPUT_WHEEL_STEP_MAX == 0 &&
                   VINPUT_WHEEL_REPORT_MAX / VINPUT_WHEEL_STEP_MAX <= 8,
               "VirtIO-input wheel split bound changed");
_Static_assert(VINPUT_MOTION_REPORT_MAX / VINPUT_MOTION_STEP_MAX +
                       (VINPUT_WHEEL_REPORT_MAX / VINPUT_WHEEL_STEP_MAX) * 2U +
                       VINPUT_MAX_BUTTON_TRANSITIONS <=
                   VINPUT_MAX_REPORT_EVENTS,
               "A single report can exceed the OS injection batch limit");

typedef struct {
    /* Per-report accumulation; reset on SYN_REPORT or state reset. */
    int64_t motion_x, motion_y;
    int64_t wheel_vertical, wheel_horizontal;
    uint8_t buttons;          /* committed button state */
    uint8_t pending_buttons;  /* state after queued transitions */
    uint8_t button_code[VINPUT_MAX_BUTTON_TRANSITIONS];
    uint8_t button_value[VINPUT_MAX_BUTTON_TRANSITIONS];
    uint8_t button_count;
    uint32_t raw_events;      /* raw events since the last SYN_REPORT */
    uint32_t reports;
    uint32_t ignored_events;
    uint32_t invalid_events;
    uint32_t saturated_axes;
    uint32_t emitted_events;
} vinput_mouse_t;

static inline void vinput_mouse_reset(vinput_mouse_t *mouse) {
    if (mouse) *mouse = (vinput_mouse_t){0};
}

static inline int vinput_mouse_append(os_linux_input_event_t *out,
                                      size_t capacity, size_t *count,
                                      uint32_t type, uint32_t code,
                                      int32_t value, int32_t x, int32_t y) {
    if (!out || !count || *count >= capacity) return -1;
    out[*count] = (os_linux_input_event_t){
        .type = type,
        .code = code,
        .value = value,
        .reserved = 0U,
        .x = x,
        .y = y,
    };
    ++*count;
    return 0;
}

static inline int64_t vinput_mouse_saturate_add(int64_t current,
                                                int32_t delta,
                                                int64_t limit,
                                                uint32_t *saturated) {
    int64_t sum = current + (int64_t)delta;
    if (sum > limit) {
        if (saturated) ++*saturated;
        return limit;
    }
    if (sum < -limit) {
        if (saturated) ++*saturated;
        return -limit;
    }
    return sum;
}

static inline uint8_t vinput_mouse_os_button_code(uint8_t bit) {
    switch (bit) {
    case 0U: return OS_LINUX_MOUSE_BUTTON_LEFT;
    case 1U: return OS_LINUX_MOUSE_BUTTON_RIGHT;
    case 2U: return OS_LINUX_MOUSE_BUTTON_MIDDLE;
    case 3U: return OS_LINUX_MOUSE_BUTTON_SIDE;
    case 4U: return OS_LINUX_MOUSE_BUTTON_EXTRA;
    default: return 0U;
    }
}

static inline int vinput_mouse_button_bit(uint16_t code, uint8_t *bit_out) {
    if (!bit_out) return -1;
    switch (code) {
    case VINPUT_BTN_LEFT: *bit_out = 0U; return 0;
    case VINPUT_BTN_RIGHT: *bit_out = 1U; return 0;
    case VINPUT_BTN_MIDDLE: *bit_out = 2U; return 0;
    case VINPUT_BTN_SIDE: *bit_out = 3U; return 0;
    case VINPUT_BTN_EXTRA: *bit_out = 4U; return 0;
    default: return -1;
    }
}

static inline int vinput_mouse_emit_motion(vinput_mouse_t *mouse,
                                           os_linux_input_event_t *out,
                                           size_t capacity, size_t *count) {
    int64_t x = mouse->motion_x, y = mouse->motion_y;
    int64_t ax = x < 0 ? -x : x;
    int64_t ay = y < 0 ? -y : y;
    uint32_t x_chunks = (uint32_t)((ax + VINPUT_MOTION_STEP_MAX - 1) /
                                   VINPUT_MOTION_STEP_MAX);
    uint32_t y_chunks = (uint32_t)((ay + VINPUT_MOTION_STEP_MAX - 1) /
                                   VINPUT_MOTION_STEP_MAX);
    uint32_t chunks = x_chunks > y_chunks ? x_chunks : y_chunks;
    for (uint32_t i = 0; i < chunks; ++i) {
        int32_t step_x = x > VINPUT_MOTION_STEP_MAX
            ? VINPUT_MOTION_STEP_MAX
            : x < -VINPUT_MOTION_STEP_MAX ? -VINPUT_MOTION_STEP_MAX : (int32_t)x;
        int32_t step_y = y > VINPUT_MOTION_STEP_MAX
            ? VINPUT_MOTION_STEP_MAX
            : y < -VINPUT_MOTION_STEP_MAX ? -VINPUT_MOTION_STEP_MAX : (int32_t)y;
        if (vinput_mouse_append(out, capacity, count,
                                OS_LINUX_INPUT_EVENT_MOUSE_MOTION, 0U, 0,
                                step_x, step_y) != 0)
            return -1;
        x -= step_x;
        y -= step_y;
    }
    return 0;
}

static inline int vinput_mouse_emit_wheel(os_linux_input_event_t *out,
                                          size_t capacity, size_t *count,
                                          int64_t *wheel, uint32_t axis) {
    while (*wheel) {
        int32_t step = *wheel > VINPUT_WHEEL_STEP_MAX
            ? VINPUT_WHEEL_STEP_MAX
            : *wheel < -VINPUT_WHEEL_STEP_MAX
                ? -VINPUT_WHEEL_STEP_MAX : (int32_t)*wheel;
        if (vinput_mouse_append(out, capacity, count,
                                OS_LINUX_INPUT_EVENT_MOUSE_AXIS, axis, step,
                                0, 0) != 0)
            return -1;
        *wheel -= step;
    }
    return 0;
}

static inline int vinput_mouse_commit(vinput_mouse_t *mouse,
                                      os_linux_input_event_t *out,
                                      size_t capacity, size_t *out_count) {
    size_t count = 0U;
    if (vinput_mouse_emit_motion(mouse, out, capacity, &count) != 0 ||
        vinput_mouse_emit_wheel(out, capacity, &count,
                                &mouse->wheel_vertical,
                                OS_LINUX_MOUSE_AXIS_VERTICAL) != 0 ||
        vinput_mouse_emit_wheel(out, capacity, &count,
                                &mouse->wheel_horizontal,
                                OS_LINUX_MOUSE_AXIS_HORIZONTAL) != 0)
        return -1;
    for (uint8_t i = 0; i < mouse->button_count; ++i) {
        if (vinput_mouse_append(out, capacity, &count,
                                OS_LINUX_INPUT_EVENT_MOUSE_BUTTON,
                                mouse->button_code[i],
                                (int32_t)mouse->button_value[i], 0, 0) != 0)
            return -1;
    }
    mouse->buttons = mouse->pending_buttons;
    mouse->motion_x = 0;
    mouse->motion_y = 0;
    mouse->wheel_vertical = 0;
    mouse->wheel_horizontal = 0;
    mouse->button_count = 0U;
    mouse->raw_events = 0U;
    if (count) ++mouse->reports;
    mouse->emitted_events += (uint32_t)count;
    *out_count = count;
    return 1;
}

/* Feed one decoded VirtIO-input event.
 * Return 1 when SYN_REPORT committed a report (out_count may be zero),
 * 0 when the event was accepted without a commit, or -1 for a protocol
 * fault (report/button/raw-event bound exceeded). Individual malformed or
 * unhandled events are counted and ignored instead of being forwarded. */
static inline int vinput_mouse_feed(vinput_mouse_t *mouse, uint16_t type,
                                    uint16_t code, int32_t value,
                                    os_linux_input_event_t *out,
                                    size_t capacity, size_t *out_count) {
    if (!mouse || !out || !out_count) return -1;
    *out_count = 0U;
    if (mouse->raw_events >= VINPUT_MAX_REPORT_RAW_EVENTS) return -1;
    ++mouse->raw_events;
    switch (type) {
    case VINPUT_EV_SYN:
        if (code == VINPUT_SYN_REPORT && value == 0)
            return vinput_mouse_commit(mouse, out, capacity, out_count);
        if (code == VINPUT_SYN_REPORT) ++mouse->invalid_events;
        else ++mouse->ignored_events;
        return 0;
    case VINPUT_EV_REL:
        switch (code) {
        case VINPUT_REL_X:
            mouse->motion_x = vinput_mouse_saturate_add(
                mouse->motion_x, value, VINPUT_MOTION_REPORT_MAX,
                &mouse->saturated_axes);
            return 0;
        case VINPUT_REL_Y:
            mouse->motion_y = vinput_mouse_saturate_add(
                mouse->motion_y, value, VINPUT_MOTION_REPORT_MAX,
                &mouse->saturated_axes);
            return 0;
        case VINPUT_REL_WHEEL:
            mouse->wheel_vertical = vinput_mouse_saturate_add(
                mouse->wheel_vertical, value, VINPUT_WHEEL_REPORT_MAX,
                &mouse->saturated_axes);
            return 0;
        case VINPUT_REL_HWHEEL:
            mouse->wheel_horizontal = vinput_mouse_saturate_add(
                mouse->wheel_horizontal, value, VINPUT_WHEEL_REPORT_MAX,
                &mouse->saturated_axes);
            return 0;
        case VINPUT_REL_WHEEL_HI_RES:
        case VINPUT_REL_HWHEEL_HI_RES:
            ++mouse->ignored_events;
            return 0;
        default:
            ++mouse->ignored_events;
            return 0;
        }
    case VINPUT_EV_KEY: {
        uint8_t bit = 0U;
        if (vinput_mouse_button_bit(code, &bit) != 0) {
            ++mouse->ignored_events;
            return 0;
        }
        if (value != 0 && value != 1) {
            ++mouse->invalid_events;
            return 0;
        }
        uint8_t mask = (uint8_t)(1U << bit);
        int pressed = (mouse->pending_buttons & mask) != 0U;
        if ((value != 0) == pressed) return 0; /* no state transition */
        if (mouse->button_count >= VINPUT_MAX_BUTTON_TRANSITIONS)
            return -1;
        uint8_t os_code = vinput_mouse_os_button_code(bit);
        if (!os_code) return -1;
        mouse->button_code[mouse->button_count] = os_code;
        mouse->button_value[mouse->button_count] =
            (uint8_t)(value != 0 ? 1U : 0U);
        ++mouse->button_count;
        if (value != 0) mouse->pending_buttons |= mask;
        else mouse->pending_buttons &= (uint8_t)~mask;
        return 0;
    }
    default:
        ++mouse->ignored_events;
        return 0;
    }
}

#endif
