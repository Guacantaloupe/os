#include <assert.h>
#include <stdio.h>
#include "../kernel/user/desktop_icon_layout.h"

int main(void) {
    desktop_icon_layout_t layout = {0};
    assert(!desktop_icon_layout_valid(&layout));
    assert(desktop_icon_add(&layout, 6) == 0);
    assert(desktop_icon_add(&layout, 8) == 0);
    assert(desktop_icon_layout_valid(&layout) && layout.generation == 2);
    assert(desktop_icon_add(&layout, 6) == -1);
    assert(desktop_icon_move(&layout, 1, 4) == 0);
    assert(desktop_icon_find(&layout, 8) == 4 && !layout.entries[1]);
    assert(desktop_icon_move(&layout, 4, 0) == 0);
    assert(layout.entries[0] == 8 && layout.entries[4] == 6);
    assert(desktop_icon_remove(&layout, 4) == 0);
    assert(desktop_icon_remove(&layout, 4) == -1);
    assert(desktop_icon_layout_valid(&layout));
    desktop_icon_layout_t bad = layout;
    bad.entries[0] ^= 1;
    assert(!desktop_icon_layout_valid(&bad));
    bad = layout;
    bad.entries[3] = bad.entries[0];
    bad.checksum = desktop_icon_checksum(&bad);
    assert(!desktop_icon_layout_valid(&bad));
    for (uint64_t id = 100; ; ++id) {
        if (desktop_icon_add(&layout, id) != 0) break;
    }
    assert(desktop_icon_layout_valid(&layout));
    assert(desktop_icon_add(&layout, 9999) == -1);
    assert(desktop_icon_move(&layout, DESKTOP_ICON_SLOTS, 0) == -1);
    layout.generation = UINT64_MAX;
    assert(desktop_icon_remove(&layout, 0) == -1);
    puts("Desktop icon layout tests PASS");
    return 0;
}
