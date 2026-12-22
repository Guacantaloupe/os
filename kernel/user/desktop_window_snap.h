#ifndef OS_DESKTOP_WINDOW_SNAP_H
#define OS_DESKTOP_WINDOW_SNAP_H

#include <stdint.h>

#define OS_WINDOW_SNAP_DISTANCE 12U
#define OS_WINDOW_SNAP_RELEASE_DISTANCE 24U

typedef struct { int64_t x, y, width, height; } os_window_snap_rect_t;
typedef struct { int active; int64_t position; } os_window_snap_latch_t;
typedef struct { os_window_snap_latch_t x, y; } os_window_snap_state_t;

typedef struct {
    int64_t raw, minimum, maximum, best, held;
    uint64_t best_distance;
    os_window_snap_latch_t previous;
    int found, holding;
} os_window_snap_axis_t;

static inline uint64_t os_window_snap_distance(int64_t a, int64_t b) {
    return a >= b ? (uint64_t)a - (uint64_t)b : (uint64_t)b - (uint64_t)a;
}

static inline void os_window_snap_candidate(os_window_snap_axis_t *axis,
        int64_t position, uint32_t acquire, uint32_t release) {
    if (position < axis->minimum || position > axis->maximum) return;
    uint64_t distance = os_window_snap_distance(axis->raw, position);
    if (axis->previous.active && axis->previous.position == position &&
        distance <= release) {
        axis->holding = 1;
        axis->held = position;
    }
    if (distance <= acquire && (!axis->found || distance < axis->best_distance)) {
        axis->found = 1;
        axis->best = position;
        axis->best_distance = distance;
    }
}

/* Rectangles use half-open screen coordinates, including window decorations.
 * Only nearby projections participate, so distant windows cannot pull a drag. */
static inline int os_window_snap_near_span(int64_t a, int64_t a_end,
        int64_t b, int64_t b_end, uint32_t distance) {
    if (a > b_end) return os_window_snap_distance(a, b_end) <= distance;
    if (b > a_end) return os_window_snap_distance(b, a_end) <= distance;
    return 1;
}

static inline void os_window_snap_consider(os_window_snap_axis_t *x,
        os_window_snap_axis_t *y, os_window_snap_rect_t moving,
        os_window_snap_rect_t other, uint32_t acquire, uint32_t release) {
    if (moving.width <= 0 || moving.height <= 0 ||
        other.width <= 0 || other.height <= 0) return;
    int64_t mr = moving.x + moving.width, mb = moving.y + moving.height;
    int64_t oright = other.x + other.width, ob = other.y + other.height;
    if (os_window_snap_near_span(moving.y, mb, other.y, ob, acquire)) {
        os_window_snap_candidate(x, other.x - moving.width, acquire, release);
        os_window_snap_candidate(x, oright, acquire, release);
        os_window_snap_candidate(x, other.x, acquire, release);
        os_window_snap_candidate(x, oright - moving.width, acquire, release);
    }
    if (os_window_snap_near_span(moving.x, mr, other.x, oright, acquire)) {
        os_window_snap_candidate(y, other.y - moving.height, acquire, release);
        os_window_snap_candidate(y, ob, acquire, release);
        os_window_snap_candidate(y, other.y, acquire, release);
        os_window_snap_candidate(y, ob - moving.height, acquire, release);
    }
}

static inline int64_t os_window_snap_finish(os_window_snap_axis_t *axis,
        os_window_snap_latch_t *latch) {
    latch->active = axis->holding || axis->found;
    latch->position = axis->holding ? axis->held : axis->found ? axis->best : 0;
    return latch->active ? latch->position : axis->raw;
}

#endif
