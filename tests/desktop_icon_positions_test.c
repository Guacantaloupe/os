#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../kernel/user/desktop_icon_positions.h"

static desktop_icon_workarea_t workarea(int32_t width, int32_t height) {
    desktop_icon_workarea_t area = { 4, 4, width - 4, height - 4 };
    return area;
}

int main(void) {
    desktop_icon_position_t position;
    desktop_icon_workarea_t area = workarea(800, 600);

    assert(desktop_icon_position_columns(800) == 8);
    assert(desktop_icon_position_columns(100) == 0);
    assert(desktop_icon_position_default(0, 800, area, &position));
    assert(position.x == 12 && position.y == 8);
    assert(desktop_icon_position_default(1, 800, area, &position));
    assert(position.x == 100 && position.y == 8);
    assert(!desktop_icon_position_default(DESKTOP_ICON_POSITION_SLOTS, 800, area,
                                          &position));
    assert(desktop_icon_position_matches_default(position, 1, 800, area));
    assert(!desktop_icon_position_matches_default(position, 2, 800, area));
    position.x = 300;
    assert(!desktop_icon_position_matches_default(position, 1, 800, area));

    /* Clamping keeps an icon above the dock and inside the output. */
    desktop_icon_position_t clamped =
        desktop_icon_position_clamp((desktop_icon_position_t){ -50, 5000 }, area);
    assert(clamped.x == 4 && clamped.y == 600 - 4 - 88);
    clamped = desktop_icon_position_clamp(
        (desktop_icon_position_t){ 5000, -50 }, area);
    assert(clamped.x == 800 - 4 - 80 && clamped.y == 4);

    /* 8px snapping follows the legacy origin; 16px is the coarse lattice. */
    desktop_icon_position_t snapped = desktop_icon_position_snap(
        (desktop_icon_position_t){ 12 + 11, 8 + 19 }, 8);
    assert(snapped.x == 20 && snapped.y == 24);
    snapped = desktop_icon_position_snap(
        (desktop_icon_position_t){ 12 + 11, 8 + 19 }, 16);
    assert(snapped.x == 28 && snapped.y == 24);
    snapped = desktop_icon_position_snap(
        (desktop_icon_position_t){ 12 - 5, 8 - 5 }, 8);
    assert(snapped.x == 4 && snapped.y == 0);
    snapped = desktop_icon_position_snap(
        (desktop_icon_position_t){ 3, 700 }, 0);
    assert(snapped.x == 3 && snapped.y == 700);

    /* Hit testing uses the icon rectangle and ignores the old cell gaps. */
    assert(desktop_icon_position_hit((desktop_icon_position_t){ 12, 8 }, 12, 8));
    assert(desktop_icon_position_hit((desktop_icon_position_t){ 12, 8 }, 91, 95));
    assert(!desktop_icon_position_hit((desktop_icon_position_t){ 12, 8 }, 92, 95));
    assert(!desktop_icon_position_hit((desktop_icon_position_t){ 12, 8 }, 91, 96));

    desktop_icon_position_t positions[DESKTOP_ICON_POSITION_SLOTS];
    uint8_t occupied[DESKTOP_ICON_POSITION_SLOTS];
    memset(positions, 0, sizeof(positions));
    memset(occupied, 0, sizeof(occupied));
    positions[0] = (desktop_icon_position_t){ 12, 8 };
    positions[1] = (desktop_icon_position_t){ 100, 8 };
    occupied[0] = occupied[1] = 1;
    assert(!desktop_icon_rects_overlap(positions[0], positions[1]));
    positions[1].x = 60;
    assert(desktop_icon_rects_overlap(positions[0], positions[1]));
    positions[1].x = 92;
    assert(!desktop_icon_rects_overlap(positions[0], positions[1]));
    assert(desktop_icon_position_free((desktop_icon_position_t){ 12, 8 },
                                      positions, occupied, 2, 0));
    assert(!desktop_icon_position_free((desktop_icon_position_t){ 12, 8 },
                                       positions, occupied, 2, 1));
    positions[1] = (desktop_icon_position_t){ 100, 8 };
    assert(!desktop_icon_position_free((desktop_icon_position_t){ 13, 9 },
                                       positions, occupied, 2, 2));

    /* The nearest free position avoids both icons and stays on the lattice. */
    desktop_icon_position_t free_spot;
    assert(desktop_icon_position_find_free((desktop_icon_position_t){ 13, 9 },
        positions, occupied, 2, 2, area, 8, &free_spot));
    assert(!desktop_icon_rects_overlap(free_spot, positions[0]) &&
           !desktop_icon_rects_overlap(free_spot, positions[1]));
    assert((free_spot.x - 12) % 8 == 0 && (free_spot.y - 8) % 8 == 0);
    assert(desktop_icon_position_find_free((desktop_icon_position_t){ 700, 400 },
        positions, occupied, 2, 2, area, 8, &free_spot));
    assert(free_spot.x == 700 && free_spot.y == 400);

    /* Resolution fills legacy/default slots, clamps off-screen icons and
     * separates deliberately overlapping ones. */
    memset(positions, 0, sizeof(positions));
    memset(occupied, 0, sizeof(occupied));
    for (unsigned i = 0; i < 4; ++i) occupied[i] = 1;
    positions[0] = (desktop_icon_position_t){ DESKTOP_ICON_POSITION_UNSET,
                                              DESKTOP_ICON_POSITION_UNSET };
    positions[1] = (desktop_icon_position_t){ 5000, 5000 };
    positions[2] = (desktop_icon_position_t){ 14, 8 };
    positions[3] = (desktop_icon_position_t){ 14, 8 };
    desktop_icon_positions_resolve(positions, occupied, 4, 800, area, 8);
    for (unsigned i = 0; i < 4; ++i) {
        assert(desktop_icon_position_valid(positions[i]));
        assert(positions[i].x >= area.left &&
               positions[i].x <= area.right - DESKTOP_ICON_POSITION_WIDTH);
        assert(positions[i].y >= area.top &&
               positions[i].y <= area.bottom - DESKTOP_ICON_POSITION_HEIGHT);
        for (unsigned j = 0; j < i; ++j)
            assert(!desktop_icon_rects_overlap(positions[i], positions[j]));
    }

    puts("Desktop icon position tests PASS");
    return 0;
}
