#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "../kernel/user/desktop_window_transition.h"

int main(void) {
    desktop_window_transition_t state = {0};
    desktop_window_mode_t normal = {0};
    desktop_window_mode_t maximized = {.maximized = 1};
    desktop_window_mode_t fullscreen = {.fullscreen = 1};
    desktop_window_mode_t tiled = {.tiled_edge = 2};
    desktop_window_configure_t first, second;

    desktop_window_begin(&state, normal, 100, 80);
    desktop_window_stage(&state, maximized, 0, 32, 1280, 680);
    first = state.latest;
    assert(state.pending && desktop_window_mode_equal(state.visible, normal));
    desktop_window_begin(&state, maximized, 0, 32);
    desktop_window_stage(&state, fullscreen, 0, 0, 1280, 768);
    second = state.latest;
    assert(first.epoch == second.epoch && first.revision != second.revision);
    assert(desktop_window_commit(&state, &first));
    assert(state.pending && desktop_window_mode_equal(state.visible, maximized));
    assert(desktop_window_commit(&state, &second));
    assert(!state.pending && !desktop_window_commit(&state, &first));

    desktop_window_begin(&state, fullscreen, 0, 0);
    desktop_window_stage(&state, tiled, 640, 32, 640, 680);
    first = state.latest;
    desktop_window_stage(&state, tiled, 640, 32, 640, 680);
    assert(first.revision == state.latest.revision);
    desktop_window_cancel(&state);
    assert(!desktop_window_commit(&state, &first));
    desktop_window_begin(&state, tiled, 640, 32);
    desktop_window_stage(&state, normal, 100, 80, 400, 300);
    assert(!desktop_window_commit(&state, &first));
    assert(desktop_window_commit(&state, &state.latest));
    assert(!state.pending && desktop_window_next(UINT64_MAX) == 1);
    puts("Desktop window transition tests PASS");
    return 0;
}
