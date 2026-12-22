#ifndef OS_DESKTOP_RESIZE_TRANSACTION_H
#define OS_DESKTOP_RESIZE_TRANSACTION_H

#include <stdint.h>

enum {
    DESKTOP_RESIZE_ANCHOR_RIGHT = 1U,
    DESKTOP_RESIZE_ANCHOR_BOTTOM = 2U,
};

typedef struct {
    uint64_t epoch;
    uint64_t revision;
    int64_t right;
    int64_t bottom;
    uint32_t axes;
} desktop_resize_anchor_t;

typedef struct {
    desktop_resize_anchor_t latest;
    int pending;
} desktop_resize_transaction_t;

static inline uint64_t desktop_resize_next(uint64_t value) {
    ++value;
    return value ? value : 1U;
}

/* Invalidate any outstanding configure records when another action takes
 * ownership of the window position. */
static inline void desktop_resize_cancel(desktop_resize_transaction_t *state) {
    if (!state) return;
    state->latest.epoch = desktop_resize_next(state->latest.epoch);
    state->pending = 0;
}

static inline void desktop_resize_request(desktop_resize_transaction_t *state,
    uint32_t axes, int64_t right, int64_t bottom) {
    if (!state) return;
    axes &= DESKTOP_RESIZE_ANCHOR_RIGHT | DESKTOP_RESIZE_ANCHOR_BOTTOM;
    if (!axes) {
        desktop_resize_cancel(state);
        return;
    }
    if (!state->pending || state->latest.axes != axes ||
        state->latest.right != right || state->latest.bottom != bottom) {
        state->latest.epoch = desktop_resize_next(state->latest.epoch);
    }
    state->latest.revision = desktop_resize_next(state->latest.revision);
    state->latest.axes = axes;
    state->latest.right = right;
    state->latest.bottom = bottom;
    state->pending = 1;
}

/* A configure carries a snapshot. Older acknowledged revisions may commit
 * while a newer resize remains pending. Coordinates use the actual committed
 * window geometry, which can differ from the suggested size. */
static inline int desktop_resize_commit(desktop_resize_transaction_t *state,
    const desktop_resize_anchor_t *anchor, int32_t width, int32_t height,
    int64_t *x, int64_t *y) {
    if (!state || !state->pending || !anchor || !x || !y || !anchor->epoch ||
        anchor->epoch != state->latest.epoch || width <= 0 || height <= 0 ||
        !anchor->axes ||
        ((anchor->axes & DESKTOP_RESIZE_ANCHOR_RIGHT) &&
         anchor->right < INT64_MIN + width) ||
        ((anchor->axes & DESKTOP_RESIZE_ANCHOR_BOTTOM) &&
         anchor->bottom < INT64_MIN + height)) return 0;
    if (anchor->axes & DESKTOP_RESIZE_ANCHOR_RIGHT)
        *x = anchor->right - width;
    if (anchor->axes & DESKTOP_RESIZE_ANCHOR_BOTTOM)
        *y = anchor->bottom - height;
    if (anchor->revision == state->latest.revision)
        desktop_resize_cancel(state);
    return 1;
}

#endif
