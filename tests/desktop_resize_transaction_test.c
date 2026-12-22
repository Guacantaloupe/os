#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "../kernel/user/desktop_resize_transaction.h"

int main(void) {
    desktop_resize_transaction_t state = {0};
    int64_t x = 100, y = 80;
    desktop_resize_anchor_t first, second;
    desktop_resize_request(&state, DESKTOP_RESIZE_ANCHOR_RIGHT |
        DESKTOP_RESIZE_ANCHOR_BOTTOM, 500, 380);
    first = state.latest;
    desktop_resize_request(&state, DESKTOP_RESIZE_ANCHOR_RIGHT |
        DESKTOP_RESIZE_ANCHOR_BOTTOM, 500, 380);
    second = state.latest;
    assert(first.epoch == second.epoch && first.revision != second.revision);
    /* An intermediate buffer can have a size different from the suggestion. */
    assert(desktop_resize_commit(&state, &first, 350, 250, &x, &y));
    assert(x == 150 && y == 130 && state.pending);
    assert(desktop_resize_commit(&state, &second, 320, 230, &x, &y));
    assert(x == 180 && y == 150 && !state.pending);
    assert(!desktop_resize_commit(&state, &first, 300, 200, &x, &y));

    desktop_resize_request(&state, DESKTOP_RESIZE_ANCHOR_RIGHT, 500, 380);
    first = state.latest;
    desktop_resize_cancel(&state); /* Move or maximize supersedes resize. */
    assert(!desktop_resize_commit(&state, &first, 300, 200, &x, &y));
    desktop_resize_request(&state, DESKTOP_RESIZE_ANCHOR_BOTTOM, 500, 380);
    second = state.latest;
    x = 17; y = 19;
    assert(!desktop_resize_commit(&state, &first, 300, 200, &x, &y));
    assert(desktop_resize_commit(&state, &second, 300, 200, &x, &y));
    assert(x == 17 && y == 180);
    desktop_resize_request(&state, DESKTOP_RESIZE_ANCHOR_RIGHT, INT64_MIN, 0);
    first = state.latest;
    assert(!desktop_resize_commit(&state, &first, 1, 1, &x, &y));
    assert(!desktop_resize_commit(&state, &first, 0, 1, &x, &y));
    assert(desktop_resize_next(UINT64_MAX) == 1);
    puts("Desktop resize transaction tests PASS");
    return 0;
}
