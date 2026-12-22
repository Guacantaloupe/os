#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include "../kernel/user/desktop_window_layout.h"

int main(void) {
    os_window_bounds_t b[7];
    assert(!os_window_tile_bounds(WINDOW_TILE_NONE, 801, 601, &b[0]));
    assert(!os_window_tile_bounds(WINDOW_SNAP_MAXIMIZE, 801, 601, &b[0]));
    for (uint32_t tile = WINDOW_TILE_LEFT; tile <= WINDOW_TILE_BOTTOM_RIGHT; ++tile) {
        assert(os_window_tile_bounds(tile, 801, 601, &b[tile]));
        assert(b[tile].x + b[tile].width <= 801 && b[tile].y + b[tile].height <= 601);
    }
    assert(b[1].width + b[2].width == 801 && b[2].x == b[1].width);
    assert(b[3].height + b[5].height == 601 && b[5].y == b[3].height);
    assert(b[4].width == b[2].width && b[6].x == b[2].x);
    assert(os_window_tile_bounds_at(WINDOW_TILE_LEFT, 801, 601, 317, &b[1]));
    assert(os_window_tile_bounds_at(WINDOW_TILE_RIGHT, 801, 601, 317, &b[2]));
    assert(b[1].x == 0 && b[1].width == 317 && b[1].height == 601);
    assert(b[2].x == 317 && b[2].width == 484 && b[2].height == 601);
    assert(!os_window_tile_bounds_at(WINDOW_TILE_LEFT, 801, 601, 801, &b[1]));
    assert(os_window_tile_bounds_at(WINDOW_TILE_TOP_RIGHT, 801, 601, 317, &b[3]));
    assert(b[3].x == 400 && b[3].width == 401 && b[3].height == 300);
    uint32_t split = 0;
    assert(os_window_split_clamp(801, 200, 550, 250, 500, 0, &split) && split == 301);
    assert(os_window_split_clamp(801, 200, 550, 250, 500, 9999, &split) && split == 550);
    assert(os_window_split_clamp(801, 0, 0, 0, 0, 400, &split) && split == 400);
    assert(!os_window_split_clamp(801, 500, 0, 400, 0, 400, &split));
    assert(!os_window_split_clamp(801, 200, 250, 200, 500, 400, &split));
    assert(!os_window_split_clamp(1, 0, 0, 0, 0, 0, &split));
    assert(os_window_split_clamp(801, 200, 550, 250, 500, INT64_MIN, &split) && split == 301);
    assert(os_window_split_clamp(801, 200, 550, 250, 500, INT64_MAX, &split) && split == 550);
    for (uint32_t width = 2; width <= 25; ++width)
        for (uint32_t lmin = 0; lmin <= 8; ++lmin)
            for (uint32_t lmax = 0; lmax <= 8; ++lmax)
                for (uint32_t rmin = 0; rmin <= 8; ++rmin)
                    for (uint32_t rmax = 0; rmax <= 8; ++rmax) {
                        uint32_t first = 0, last = 0;
                        for (uint32_t x = 1; x < width; ++x) {
                            uint32_t right = width - x;
                            if (x < lmin || (lmax && x > lmax) || right < rmin ||
                                (rmax && right > rmax)) continue;
                            if (!first) first = x;
                            last = x;
                        }
                        int ok = os_window_split_clamp(width, lmin, lmax, rmin, rmax,
                                                       width / 2, &split);
                        assert(ok == (first != 0));
                        if (ok) {
                            uint32_t expected = width / 2;
                            if (expected < first) expected = first;
                            if (expected > last) expected = last;
                            assert(split == expected);
                        }
                    }
    assert(os_window_snap_target(0, 0, 801, 601, 13) == WINDOW_TILE_TOP_LEFT);
    assert(os_window_snap_target(800, 0, 801, 601, 13) == WINDOW_TILE_TOP_RIGHT);
    assert(os_window_snap_target(0, 600, 801, 601, 13) == WINDOW_TILE_BOTTOM_LEFT);
    assert(os_window_snap_target(800, 600, 801, 601, 13) == WINDOW_TILE_BOTTOM_RIGHT);
    assert(os_window_snap_target(0, 300, 801, 601, 13) == WINDOW_TILE_LEFT);
    assert(os_window_snap_target(800, 300, 801, 601, 13) == WINDOW_TILE_RIGHT);
    assert(os_window_snap_target(400, 0, 801, 601, 13) == WINDOW_SNAP_MAXIMIZE);
    assert(os_window_snap_target(400, 600, 801, 601, 13) == WINDOW_TILE_NONE);
    assert(os_window_snap_target(-1, 0, 801, 601, 13) == WINDOW_TILE_NONE);
    assert(os_window_snap_target(801, 0, 801, 601, 13) == WINDOW_TILE_NONE);
    puts("Window tile bounds and snap targets PASS");
    return 0;
}
