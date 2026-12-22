#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "../kernel/user/desktop_window_snap.h"

static os_window_snap_rect_t move(os_window_snap_state_t *state,
        os_window_snap_rect_t moving, os_window_snap_rect_t other,
        int64_t min_x, int64_t max_x) {
    os_window_snap_axis_t x = {.raw = moving.x, .minimum = min_x,
        .maximum = max_x, .previous = state->x};
    os_window_snap_axis_t y = {.raw = moving.y, .minimum = -1000,
        .maximum = 1000, .previous = state->y};
    os_window_snap_consider(&x, &y, moving, other,
        OS_WINDOW_SNAP_DISTANCE, OS_WINDOW_SNAP_RELEASE_DISTANCE);
    moving.x = os_window_snap_finish(&x, &state->x);
    moving.y = os_window_snap_finish(&y, &state->y);
    return moving;
}

int main(void) {
    os_window_snap_state_t state = {0};
    os_window_snap_rect_t other = {300, 90, 120, 100};
    os_window_snap_rect_t result = move(&state, (os_window_snap_rect_t){197, 100, 100, 80},
                                       other, 0, 900);
    assert(result.x == 200 && state.x.active);
    result = move(&state, (os_window_snap_rect_t){223, 100, 100, 80}, other, 0, 900);
    assert(result.x == 200 && state.x.active);
    result = move(&state, (os_window_snap_rect_t){225, 100, 100, 80}, other, 0, 900);
    assert(result.x == 225 && !state.x.active);
    result = move(&state, (os_window_snap_rect_t){197, 100, 100, 80}, other, 195, 199);
    assert(result.x == 197 && !state.x.active);
    result = move(&state, (os_window_snap_rect_t){197, 300, 100, 80}, other, 0, 900);
    assert(result.x == 197 && !state.x.active);
    result = move(&state, (os_window_snap_rect_t){110, 8, 100, 80},
                  (os_window_snap_rect_t){100, 100, 100, 100}, 0, 900);
    assert(result.y == 20 && state.y.active);
    result = move(&state, (os_window_snap_rect_t){110, 45, 100, 80},
                  (os_window_snap_rect_t){100, 100, 100, 100}, 0, 900);
    assert(result.y == 45 && !state.y.active);
    state.x = (os_window_snap_latch_t){1, 200};
    result = move(&state, (os_window_snap_rect_t){218, 100, 100, 80}, other, 0, 900);
    assert(result.x == 200);
    result = move(&state, (os_window_snap_rect_t){218, 100, 100, 80},
                  (os_window_snap_rect_t){500, 90, 120, 100}, 0, 900);
    assert(result.x == 218 && !state.x.active);
    /* A held edge wins over a closer edge until the release distance. */
    os_window_snap_axis_t axis = {.raw = 218, .minimum = 0, .maximum = 900,
        .previous = {1, 200}};
    os_window_snap_candidate(&axis, 220, 12, 24);
    os_window_snap_candidate(&axis, 200, 12, 24);
    assert(os_window_snap_finish(&axis, &state.x) == 200 && state.x.active);
    axis = (os_window_snap_axis_t){.raw = 218, .minimum = 0, .maximum = 900};
    os_window_snap_candidate(&axis, 209, 4, 8);
    os_window_snap_candidate(&axis, 220, 4, 8);
    assert(os_window_snap_finish(&axis, &state.x) == 220);
    result = move(&state, (os_window_snap_rect_t){197, 100, 0, 80}, other, 0, 900);
    assert(result.x == 197 && !state.x.active && !state.y.active);
    assert(os_window_snap_distance(INT64_MIN, INT64_MAX) == UINT64_MAX);
    puts("Desktop window sibling snap tests PASS");
    return 0;
}
