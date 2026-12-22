#ifndef OS_DESKTOP_WINDOW_LAYOUT_H
#define OS_DESKTOP_WINDOW_LAYOUT_H

#include <stdint.h>

enum {
    WINDOW_TILE_NONE = 0,
    WINDOW_TILE_LEFT = 1,
    WINDOW_TILE_RIGHT = 2,
    WINDOW_TILE_TOP_LEFT = 3,
    WINDOW_TILE_TOP_RIGHT = 4,
    WINDOW_TILE_BOTTOM_LEFT = 5,
    WINDOW_TILE_BOTTOM_RIGHT = 6,
    WINDOW_SNAP_MAXIMIZE = 7,
};

typedef struct { uint32_t x, y, width, height; } os_window_bounds_t;

/* Bounds include the server caption. Odd pixels belong to the right/bottom. */
static inline int os_window_tile_bounds_at(uint32_t tile, uint32_t width,
        uint32_t height, uint32_t split, os_window_bounds_t *bounds) {
    if (!bounds || width < 2U || height < 2U || tile < WINDOW_TILE_LEFT ||
        tile > WINDOW_TILE_BOTTOM_RIGHT) return 0;
    int right = tile == WINDOW_TILE_RIGHT || tile == WINDOW_TILE_TOP_RIGHT ||
                tile == WINDOW_TILE_BOTTOM_RIGHT;
    int top = tile == WINDOW_TILE_TOP_LEFT || tile == WINDOW_TILE_TOP_RIGHT;
    int bottom = tile == WINDOW_TILE_BOTTOM_LEFT || tile == WINDOW_TILE_BOTTOM_RIGHT;
    uint32_t middle_x = width / 2U, middle_y = height / 2U;
    if (tile == WINDOW_TILE_LEFT || tile == WINDOW_TILE_RIGHT) {
        if (split) {
            if (split >= width) return 0;
            middle_x = split;
        }
    }
    bounds->x = right ? middle_x : 0U;
    bounds->width = right ? width - middle_x : middle_x;
    bounds->y = bottom ? middle_y : 0U;
    bounds->height = top ? middle_y : bottom ? height - middle_y : height;
    return 1;
}

static inline int os_window_tile_bounds(uint32_t tile, uint32_t width,
        uint32_t height, os_window_bounds_t *bounds) {
    return os_window_tile_bounds_at(tile, width, height, 0U, bounds);
}

/* A split must satisfy both clients' size constraints. A zero maximum is
 * unbounded. Return zero when no division can satisfy both windows. */
static inline int os_window_split_clamp(uint32_t width, uint32_t left_min,
        uint32_t left_max, uint32_t right_min, uint32_t right_max,
        int64_t requested, uint32_t *split) {
    if (!split || width < 2U) return 0;
    if (!left_min) left_min = 1U;
    if (!right_min) right_min = 1U;
    if (left_min >= width || right_min >= width) return 0;
    uint32_t low = left_min, high = width - right_min;
    if (right_max && right_max < width && width - right_max > low)
        low = width - right_max;
    if (left_max && left_max < high) high = left_max;
    if (low > high) return 0;
    if (requested < (int64_t)low) requested = low;
    if (requested > (int64_t)high) requested = high;
    *split = (uint32_t)requested;
    return 1;
}

static inline uint32_t os_window_snap_target(int32_t x, int32_t y,
        uint32_t width, uint32_t height, uint32_t distance) {
    if (!width || !height || x < 0 || y < 0 || (uint32_t)x >= width ||
        (uint32_t)y >= height || !distance) return WINDOW_TILE_NONE;
    int left = (uint32_t)x < distance;
    int right = width - 1U - (uint32_t)x < distance;
    int top = (uint32_t)y < distance;
    int bottom = height - 1U - (uint32_t)y < distance;
    if (left && top) return WINDOW_TILE_TOP_LEFT;
    if (right && top) return WINDOW_TILE_TOP_RIGHT;
    if (left && bottom) return WINDOW_TILE_BOTTOM_LEFT;
    if (right && bottom) return WINDOW_TILE_BOTTOM_RIGHT;
    if (top) return WINDOW_SNAP_MAXIMIZE;
    if (left) return WINDOW_TILE_LEFT;
    if (right) return WINDOW_TILE_RIGHT;
    return WINDOW_TILE_NONE;
}

#endif
