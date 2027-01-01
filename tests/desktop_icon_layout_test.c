#include <assert.h>
#include <stdio.h>
#include <string.h>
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

    /* Free positions travel with the identity when slots are exchanged. */
    desktop_icon_layout_t positioned = {0};
    assert(desktop_icon_add(&positioned, 6) == 0);
    assert(desktop_icon_add(&positioned, 8) == 0);
    desktop_icon_position_t first = { 260, 44 };
    desktop_icon_position_t second = { 40, 300 };
    assert(desktop_icon_position_set(&positioned, 0, first) == 0);
    assert(desktop_icon_position_set(&positioned, 1, second) == 0);
    assert(desktop_icon_position_set(&positioned, 2, first) == -1);
    desktop_icon_position_t read = {0};
    assert(desktop_icon_position_get(&positioned, 0, &read) && read.x == 260);
    assert(desktop_icon_move(&positioned, 0, 1) == 0);
    assert(desktop_icon_position_get(&positioned, 1, &read) && read.x == 260);
    assert(positioned.entries[1] == 6 && desktop_icon_layout_valid(&positioned));
    assert(desktop_icon_remove(&positioned, 1) == 0);
    assert(positioned.pos_x[1] == DESKTOP_ICON_POSITION_UNSET);

    /* A version 1 slot layout gains unset positions without losing entries. */
    desktop_icon_layout_v1_t legacy;
    memset(&legacy, 0, sizeof(legacy));
    legacy.magic = DESKTOP_ICON_LAYOUT_MAGIC;
    legacy.version = 1;
    legacy.generation = 7;
    legacy.entries[0] = 6;
    legacy.entries[3] = 8;
    legacy.checksum = desktop_icon_v1_checksum(&legacy);
    assert(desktop_icon_layout_valid_v1(&legacy));
    desktop_icon_layout_t migrated;
    assert(desktop_icon_layout_migrate_v1(&legacy, &migrated) == 0);
    assert(desktop_icon_layout_valid(&migrated));
    assert(migrated.entries[0] == 6 && migrated.entries[3] == 8);
    assert(migrated.pos_x[0] == DESKTOP_ICON_POSITION_UNSET);
    assert(migrated.generation == 7);
    legacy.entries[1] = 6;
    legacy.checksum = desktop_icon_v1_checksum(&legacy);
    assert(!desktop_icon_layout_valid_v1(&legacy));
    assert(desktop_icon_layout_migrate_v1(&legacy, &migrated) == -1);

    layout.generation = UINT64_MAX;
    assert(desktop_icon_remove(&layout, 0) == -1);
    puts("Desktop icon layout tests PASS");
    return 0;
}
