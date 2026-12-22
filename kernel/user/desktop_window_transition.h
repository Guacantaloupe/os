#ifndef OS_DESKTOP_WINDOW_TRANSITION_H
#define OS_DESKTOP_WINDOW_TRANSITION_H

#include <stdint.h>

typedef struct {
    uint32_t tiled_edge;
    int maximized;
    int fullscreen;
} desktop_window_mode_t;

typedef struct {
    uint64_t epoch;
    uint64_t revision;
    int64_t x, y; /* Screen coordinates of the window geometry origin. */
    int32_t width, height;
    desktop_window_mode_t mode;
} desktop_window_configure_t;

typedef struct {
    desktop_window_configure_t latest;
    desktop_window_mode_t visible;
    int pending;
} desktop_window_transition_t;

static inline int desktop_window_mode_equal(desktop_window_mode_t a,
                                             desktop_window_mode_t b) {
    return a.tiled_edge == b.tiled_edge && a.maximized == b.maximized &&
           a.fullscreen == b.fullscreen;
}

static inline uint64_t desktop_window_next(uint64_t value) {
    ++value;
    return value ? value : 1U;
}

/* Begin before changing the requested mode. The visible mode stays attached
 * to the currently displayed buffer until an acknowledged commit. */
static inline void desktop_window_begin(desktop_window_transition_t *state,
    desktop_window_mode_t mode, int64_t x, int64_t y) {
    if (!state || state->pending) return;
    state->latest.epoch = desktop_window_next(state->latest.epoch);
    state->latest.revision = desktop_window_next(state->latest.revision);
    state->latest.x = x;
    state->latest.y = y;
    state->latest.width = state->latest.height = 0;
    state->latest.mode = mode;
    state->visible = mode;
    state->pending = 1;
}

static inline void desktop_window_stage(desktop_window_transition_t *state,
    desktop_window_mode_t mode, int64_t x, int64_t y,
    int32_t width, int32_t height) {
    if (!state || !state->pending) return;
    desktop_window_configure_t *next = &state->latest;
    if (desktop_window_mode_equal(next->mode, mode) && next->x == x &&
        next->y == y && next->width == width && next->height == height) return;
    next->revision = desktop_window_next(next->revision);
    next->mode = mode;
    next->x = x;
    next->y = y;
    next->width = width;
    next->height = height;
}

static inline void desktop_window_cancel(desktop_window_transition_t *state) {
    if (!state) return;
    state->latest.epoch = desktop_window_next(state->latest.epoch);
    state->pending = 0;
}

/* An older acknowledged configure can become visible while a newer request
 * remains pending. A canceled configure can never move the window. */
static inline int desktop_window_commit(desktop_window_transition_t *state,
    const desktop_window_configure_t *ack) {
    if (!state || !state->pending || !ack || !ack->epoch ||
        ack->epoch != state->latest.epoch) return 0;
    state->visible = ack->mode;
    if (ack->revision == state->latest.revision)
        desktop_window_cancel(state);
    return 1;
}

#endif
