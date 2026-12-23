#ifndef OS_DESKTOP_LAUNCHER_LAYOUT_H
#define OS_DESKTOP_LAUNCHER_LAYOUT_H

#include <stdint.h>

#define WL_DEMO_APP_GRID_WIDTH 520U
#define WL_DEMO_APP_GRID_COLUMNS 4U
#define WL_DEMO_APP_GRID_CELL_HEIGHT 84U
#define WL_DEMO_APP_GRID_HEADING_HEIGHT 28U

/* Keep the wide launcher's search field stationary as results change. */
static inline uint32_t os_launcher_grid_capacity_rows(uint32_t height,
        uint32_t dock, uint32_t header) {
    uint32_t reserved = dock + header + WL_DEMO_APP_GRID_HEADING_HEIGHT + 12U;
    uint32_t rows = height > reserved ?
        (height - reserved) / WL_DEMO_APP_GRID_CELL_HEIGHT : 1U;
    if (rows > 4U) rows = 4U;
    return rows ? rows : 1U;
}

static inline uint32_t os_launcher_wide_height(uint32_t height,
        uint32_t dock, uint32_t header, uint32_t count) {
    uint32_t capacity = os_launcher_grid_capacity_rows(height, dock, header);
    uint32_t rows = count / WL_DEMO_APP_GRID_COLUMNS +
        (count % WL_DEMO_APP_GRID_COLUMNS != 0U);
    if (!rows) rows = 1U;
    if (rows > capacity) rows = capacity;
    return 4U + header + WL_DEMO_APP_GRID_HEADING_HEIGHT +
        rows * WL_DEMO_APP_GRID_CELL_HEIGHT;
}

#endif
