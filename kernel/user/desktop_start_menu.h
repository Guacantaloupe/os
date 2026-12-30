#ifndef OS_DESKTOP_START_MENU_H
#define OS_DESKTOP_START_MENU_H

#include <stdint.h>

/* Windows 11-style Start menu layout. This header intentionally contains no
 * compositor or Wayland dependencies so the geometry, hit testing and keyboard
 * navigation can be verified by the host-desktop gate. */

#define DESKTOP_START_MENU_WIDTH 640U
#define DESKTOP_START_MENU_HEIGHT 600U
#define DESKTOP_START_MENU_MARGIN 8U
#define DESKTOP_START_MENU_MIN_WIDTH 320U
#define DESKTOP_START_MENU_MIN_HEIGHT 280U
#define DESKTOP_START_MENU_MIN_AVAILABLE_HEIGHT 300U
#define DESKTOP_START_MENU_HEADER_HEIGHT 72U
#define DESKTOP_START_MENU_SEARCH_TOP 16U
#define DESKTOP_START_MENU_SEARCH_HEIGHT 40U
#define DESKTOP_START_MENU_FOOTER_HEIGHT 48U
#define DESKTOP_START_MENU_PADDING 16U
#define DESKTOP_START_MENU_PIN_HEADING_HEIGHT 28U
#define DESKTOP_START_MENU_RECOMMENDED_HEADING_HEIGHT 28U
#define DESKTOP_START_MENU_PIN_CELL_HEIGHT 88U
#define DESKTOP_START_MENU_RECOMMENDED_ROW_HEIGHT 56U
#define DESKTOP_START_MENU_RECOMMENDED_COLUMNS 2U
#define DESKTOP_START_MENU_LIST_HEADING_HEIGHT 28U
#define DESKTOP_START_MENU_LIST_ROW_HEIGHT 44U
#define DESKTOP_START_MENU_PIN_MAX_ROWS 2U
#define DESKTOP_START_MENU_RECOMMENDED_MAX_ROWS 3U
#define DESKTOP_START_MENU_ALL_APPS_BUTTON_WIDTH 140U
#define DESKTOP_START_MENU_LOCK_BUTTON_WIDTH 88U

#define DESKTOP_START_MENU_HIT_NONE 0U
#define DESKTOP_START_MENU_HIT_OUTSIDE 1U
#define DESKTOP_START_MENU_HIT_PANEL 2U
#define DESKTOP_START_MENU_HIT_SEARCH 3U
#define DESKTOP_START_MENU_HIT_PINNED 4U
#define DESKTOP_START_MENU_HIT_RECOMMENDED 5U
#define DESKTOP_START_MENU_HIT_LIST 6U
#define DESKTOP_START_MENU_HIT_ALL_APPS_BUTTON 7U
#define DESKTOP_START_MENU_HIT_LOCK_BUTTON 8U

#define DESKTOP_START_MENU_SECTION_NONE 0U
#define DESKTOP_START_MENU_SECTION_PINNED 1U
#define DESKTOP_START_MENU_SECTION_RECOMMENDED 2U

/* Start menu key codes use Linux evdev KEY_* values, matching the compositor. */
#define DESKTOP_START_MENU_KEY_UP 103U
#define DESKTOP_START_MENU_KEY_DOWN 108U
#define DESKTOP_START_MENU_KEY_LEFT 105U
#define DESKTOP_START_MENU_KEY_RIGHT 106U

typedef struct {
    uint32_t region;
    uint32_t index;
} desktop_start_menu_hit_t;

typedef struct {
    uint32_t screen_width;
    uint32_t screen_height;
    uint32_t dock_height;

    uint32_t x;
    uint32_t y;
    uint32_t width;
    uint32_t height;

    uint32_t search_x;
    uint32_t search_y;
    uint32_t search_width;
    uint32_t search_height;

    uint32_t content_x;
    uint32_t content_y;
    uint32_t content_width;
    uint32_t content_height;

    uint32_t footer_y;
    uint32_t footer_height;
    uint32_t all_apps_x;
    uint32_t all_apps_y;
    uint32_t all_apps_width;
    uint32_t all_apps_height;
    uint32_t lock_x;
    uint32_t lock_y;
    uint32_t lock_width;
    uint32_t lock_height;

    uint32_t pin_columns;
    uint32_t pin_cell_width;
    uint32_t pin_cell_height;
    uint32_t pin_heading_height;
    uint32_t pinned_rows;
    uint32_t pinned_visible;
    uint32_t pinned_top;

    uint32_t recommended_heading_y;
    uint32_t recommended_top;
    uint32_t recommended_cell_width;
    uint32_t recommended_cell_height;
    uint32_t recommended_rows;
    uint32_t recommended_visible;

    uint32_t list_top;
    uint32_t list_row_height;
    uint32_t list_visible_rows;
    uint32_t list_total;

    uint32_t query_length;
    uint32_t all_apps_page;
} desktop_start_menu_layout_t;

static inline uint32_t desktop_start_menu_list_mode(
    const desktop_start_menu_layout_t *layout) {
    return layout && (layout->query_length || layout->all_apps_page);
}

/* A Windows-style panel needs enough room for the search header, a content
 * area and the footer. Smaller displays keep the legacy compact launcher. */
static inline int desktop_start_menu_supported(uint32_t screen_width,
                                                uint32_t screen_height,
                                                uint32_t dock_height) {
    if (screen_width < DESKTOP_START_MENU_MIN_WIDTH ||
        screen_height < DESKTOP_START_MENU_MIN_HEIGHT ||
        dock_height >= screen_height)
        return 0;
    uint32_t margins = 2U * DESKTOP_START_MENU_MARGIN;
    if (screen_height < dock_height + margins) return 0;
    uint32_t available = screen_height - dock_height - margins;
    return available >= DESKTOP_START_MENU_MIN_AVAILABLE_HEIGHT;
}

static inline void desktop_start_menu_layout(
    desktop_start_menu_layout_t *out,
    uint32_t screen_width, uint32_t screen_height, uint32_t dock_height,
    uint32_t pinned_count, uint32_t recent_count,
    uint32_t query_length, uint32_t all_apps_page, uint32_t list_count) {
    if (!out) return;
    *out = (desktop_start_menu_layout_t){0};
    out->screen_width = screen_width;
    out->screen_height = screen_height;
    out->dock_height = dock_height;

    uint32_t margins = 2U * DESKTOP_START_MENU_MARGIN;
    out->width = screen_width > margins ? screen_width - margins : screen_width;
    if (out->width > DESKTOP_START_MENU_WIDTH)
        out->width = DESKTOP_START_MENU_WIDTH;
    uint32_t available = screen_height > dock_height + margins
        ? screen_height - dock_height - margins : 0U;
    out->height = available < DESKTOP_START_MENU_HEIGHT
        ? available : DESKTOP_START_MENU_HEIGHT;
    out->x = screen_width > out->width ? (screen_width - out->width) / 2U : 0U;
    uint32_t dock_top = screen_height > dock_height
        ? screen_height - dock_height : 0U;
    out->y = dock_top > out->height + DESKTOP_START_MENU_MARGIN
        ? dock_top - DESKTOP_START_MENU_MARGIN - out->height : 0U;

    out->search_x = out->x + DESKTOP_START_MENU_PADDING;
    out->search_y = out->y + DESKTOP_START_MENU_SEARCH_TOP;
    out->search_width = out->width > 2U * DESKTOP_START_MENU_PADDING
        ? out->width - 2U * DESKTOP_START_MENU_PADDING : 0U;
    out->search_height = DESKTOP_START_MENU_SEARCH_HEIGHT;

    out->content_x = out->x + DESKTOP_START_MENU_PADDING;
    out->content_y = out->y + DESKTOP_START_MENU_HEADER_HEIGHT;
    out->content_width = out->width > 2U * DESKTOP_START_MENU_PADDING
        ? out->width - 2U * DESKTOP_START_MENU_PADDING : 0U;
    out->footer_height = DESKTOP_START_MENU_FOOTER_HEIGHT;
    out->footer_y = out->height > out->footer_height
        ? out->y + out->height - out->footer_height : out->y;
    out->content_height = out->footer_y > out->content_y
        ? out->footer_y - out->content_y : 0U;

    out->all_apps_x = out->x + 8U;
    out->all_apps_y = out->footer_y;
    out->all_apps_width = out->width > DESKTOP_START_MENU_LOCK_BUTTON_WIDTH + 24U
        ? (DESKTOP_START_MENU_ALL_APPS_BUTTON_WIDTH <
               out->width - DESKTOP_START_MENU_LOCK_BUTTON_WIDTH - 24U
               ? DESKTOP_START_MENU_ALL_APPS_BUTTON_WIDTH
               : out->width - DESKTOP_START_MENU_LOCK_BUTTON_WIDTH - 24U)
        : 0U;
    out->all_apps_height = out->footer_height;
    out->lock_width = out->width > DESKTOP_START_MENU_LOCK_BUTTON_WIDTH + 16U
        ? DESKTOP_START_MENU_LOCK_BUTTON_WIDTH : 0U;
    out->lock_x = out->lock_width
        ? out->x + out->width - 8U - out->lock_width : out->x;
    out->lock_y = out->footer_y;
    out->lock_height = out->footer_height;

    out->pin_columns = out->width >= 560U ? 6U : out->width >= 420U ? 4U : 2U;
    out->pin_cell_width = out->content_width / out->pin_columns;
    out->pin_cell_height = DESKTOP_START_MENU_PIN_CELL_HEIGHT;
    out->pin_heading_height = DESKTOP_START_MENU_PIN_HEADING_HEIGHT;
    out->recommended_cell_width =
        out->content_width / DESKTOP_START_MENU_RECOMMENDED_COLUMNS;
    out->recommended_cell_height = DESKTOP_START_MENU_RECOMMENDED_ROW_HEIGHT;
    out->query_length = query_length;
    out->all_apps_page = all_apps_page ? 1U : 0U;

    if (query_length || all_apps_page) {
        out->list_top = out->content_y + DESKTOP_START_MENU_LIST_HEADING_HEIGHT;
        out->list_row_height = DESKTOP_START_MENU_LIST_ROW_HEIGHT;
        uint32_t list_bottom = out->content_y + out->content_height;
        uint32_t list_height = list_bottom > out->list_top
            ? list_bottom - out->list_top : 0U;
        out->list_visible_rows = list_height / out->list_row_height;
        if (!out->list_visible_rows) out->list_visible_rows = 1U;
        out->list_total = list_count;
        return;
    }

    uint32_t reserve_recent = recent_count
        ? DESKTOP_START_MENU_RECOMMENDED_HEADING_HEIGHT +
          DESKTOP_START_MENU_RECOMMENDED_ROW_HEIGHT : 0U;
    uint32_t pin_area = out->content_height >
            out->pin_heading_height + reserve_recent
        ? out->content_height - out->pin_heading_height - reserve_recent : 0U;
    uint32_t wanted_rows = pinned_count
        ? (pinned_count + out->pin_columns - 1U) / out->pin_columns : 0U;
    uint32_t fit_rows = pin_area / DESKTOP_START_MENU_PIN_CELL_HEIGHT;
    if (fit_rows > DESKTOP_START_MENU_PIN_MAX_ROWS)
        fit_rows = DESKTOP_START_MENU_PIN_MAX_ROWS;
    if (wanted_rows < fit_rows) fit_rows = wanted_rows;
    out->pinned_rows = fit_rows;
    uint32_t pin_capacity = fit_rows * out->pin_columns;
    out->pinned_visible = pinned_count < pin_capacity ? pinned_count : pin_capacity;
    out->pinned_top = out->content_y + out->pin_heading_height;

    out->recommended_heading_y =
        out->pinned_top + out->pinned_rows * out->pin_cell_height;
    uint32_t recommended_area = out->content_height >
            out->pin_heading_height + out->pinned_rows * out->pin_cell_height +
                DESKTOP_START_MENU_RECOMMENDED_HEADING_HEIGHT
        ? out->content_height - (out->pin_heading_height +
              out->pinned_rows * out->pin_cell_height +
              DESKTOP_START_MENU_RECOMMENDED_HEADING_HEIGHT) : 0U;
    uint32_t recent_rows_wanted = recent_count
        ? (recent_count + DESKTOP_START_MENU_RECOMMENDED_COLUMNS - 1U) /
          DESKTOP_START_MENU_RECOMMENDED_COLUMNS : 0U;
    uint32_t recent_rows_fit = recommended_area /
        DESKTOP_START_MENU_RECOMMENDED_ROW_HEIGHT;
    if (recent_rows_fit > DESKTOP_START_MENU_RECOMMENDED_MAX_ROWS)
        recent_rows_fit = DESKTOP_START_MENU_RECOMMENDED_MAX_ROWS;
    if (recent_rows_wanted < recent_rows_fit)
        recent_rows_fit = recent_rows_wanted;
    out->recommended_rows = recent_rows_fit;
    uint32_t recent_capacity = recent_rows_fit *
        DESKTOP_START_MENU_RECOMMENDED_COLUMNS;
    out->recommended_visible = recent_count < recent_capacity
        ? recent_count : recent_capacity;
    out->recommended_top = out->recommended_heading_y +
        DESKTOP_START_MENU_RECOMMENDED_HEADING_HEIGHT;
}

static inline void desktop_start_menu_hit(
    const desktop_start_menu_layout_t *layout, int32_t x, int32_t y,
    desktop_start_menu_hit_t *out) {
    if (!out) return;
    out->region = DESKTOP_START_MENU_HIT_NONE;
    out->index = 0;
    if (!layout) return;
    if (x < (int32_t)layout->x || y < (int32_t)layout->y ||
        x >= (int32_t)(layout->x + layout->width) ||
        y >= (int32_t)(layout->y + layout->height)) {
        out->region = DESKTOP_START_MENU_HIT_OUTSIDE;
        return;
    }
    if (layout->search_width &&
        x >= (int32_t)layout->search_x &&
        x < (int32_t)(layout->search_x + layout->search_width) &&
        y >= (int32_t)layout->search_y &&
        y < (int32_t)(layout->search_y + layout->search_height)) {
        out->region = DESKTOP_START_MENU_HIT_SEARCH;
        return;
    }
    if (layout->all_apps_width &&
        x >= (int32_t)layout->all_apps_x &&
        x < (int32_t)(layout->all_apps_x + layout->all_apps_width) &&
        y >= (int32_t)layout->all_apps_y &&
        y < (int32_t)(layout->all_apps_y + layout->all_apps_height)) {
        out->region = DESKTOP_START_MENU_HIT_ALL_APPS_BUTTON;
        return;
    }
    if (layout->lock_width &&
        x >= (int32_t)layout->lock_x &&
        x < (int32_t)(layout->lock_x + layout->lock_width) &&
        y >= (int32_t)layout->lock_y &&
        y < (int32_t)(layout->lock_y + layout->lock_height)) {
        out->region = DESKTOP_START_MENU_HIT_LOCK_BUTTON;
        return;
    }
    if (y >= (int32_t)layout->footer_y) {
        out->region = DESKTOP_START_MENU_HIT_PANEL;
        return;
    }
    if (x < (int32_t)layout->content_x ||
        x >= (int32_t)(layout->content_x + layout->content_width) ||
        y < (int32_t)layout->content_y ||
        y >= (int32_t)(layout->content_y + layout->content_height)) {
        out->region = DESKTOP_START_MENU_HIT_PANEL;
        return;
    }
    if (desktop_start_menu_list_mode(layout)) {
        if (y < (int32_t)layout->list_top) {
            out->region = DESKTOP_START_MENU_HIT_PANEL;
            return;
        }
        uint32_t row = ((uint32_t)y - layout->list_top) /
            layout->list_row_height;
        if (row >= layout->list_visible_rows) {
            out->region = DESKTOP_START_MENU_HIT_PANEL;
            return;
        }
        out->region = DESKTOP_START_MENU_HIT_LIST;
        out->index = row;
        return;
    }
    uint32_t relative_y = (uint32_t)y - layout->content_y;
    if (layout->pinned_rows &&
        relative_y >= layout->pin_heading_height) {
        uint32_t grid_y = relative_y - layout->pin_heading_height;
        uint32_t rows_height = layout->pinned_rows * layout->pin_cell_height;
        if (grid_y < rows_height) {
            uint32_t row = grid_y / layout->pin_cell_height;
            uint32_t column = ((uint32_t)x - layout->content_x) /
                layout->pin_cell_width;
            if (column < layout->pin_columns) {
                uint32_t cell = row * layout->pin_columns + column;
                if (cell < layout->pinned_visible) {
                    out->region = DESKTOP_START_MENU_HIT_PINNED;
                    out->index = cell;
                    return;
                }
            }
            out->region = DESKTOP_START_MENU_HIT_PANEL;
            return;
        }
    }
    if (layout->recommended_rows &&
        (uint32_t)y >= layout->recommended_top) {
        uint32_t grid_y = (uint32_t)y - layout->recommended_top;
        uint32_t rows_height =
            layout->recommended_rows * layout->recommended_cell_height;
        if (grid_y < rows_height) {
            uint32_t row = grid_y / layout->recommended_cell_height;
            uint32_t column = ((uint32_t)x - layout->content_x) /
                layout->recommended_cell_width;
            if (column < DESKTOP_START_MENU_RECOMMENDED_COLUMNS) {
                uint32_t cell =
                    row * DESKTOP_START_MENU_RECOMMENDED_COLUMNS + column;
                if (cell < layout->recommended_visible) {
                    out->region = DESKTOP_START_MENU_HIT_RECOMMENDED;
                    out->index = cell;
                    return;
                }
            }
        }
    }
    out->region = DESKTOP_START_MENU_HIT_PANEL;
}

/* Returns the next linear grid cell, or -1 when the key leaves that grid.
 * Pinned and Recommended each form their own grid; the compositor decides
 * which grid receives a boundary crossing. */
static inline int32_t desktop_start_menu_grid_step(int32_t current,
                                                    uint32_t count,
                                                    uint32_t columns,
                                                    uint32_t code) {
    if (!count || !columns) return -1;
    if (current < 0) {
        if (code == DESKTOP_START_MENU_KEY_UP ||
            code == DESKTOP_START_MENU_KEY_LEFT)
            return (int32_t)count - 1;
        if (code == DESKTOP_START_MENU_KEY_DOWN ||
            code == DESKTOP_START_MENU_KEY_RIGHT)
            return 0;
        return -1;
    }
    if ((uint32_t)current >= count) return -1;
    uint32_t row = (uint32_t)current / columns;
    uint32_t column = (uint32_t)current % columns;
    (void)row;
    if (code == DESKTOP_START_MENU_KEY_UP)
        return (uint32_t)current >= columns ? current - (int32_t)columns : -1;
    if (code == DESKTOP_START_MENU_KEY_DOWN)
        return (uint32_t)current + columns < count
            ? current + (int32_t)columns : -1;
    if (code == DESKTOP_START_MENU_KEY_LEFT)
        return column ? current - 1 : -1;
    if (code == DESKTOP_START_MENU_KEY_RIGHT)
        return column + 1U < columns && (uint32_t)current + 1U < count
            ? current + 1 : -1;
    return -1;
}

/* Windows Start keyboard navigation across the Pinned grid and the two-column
 * Recommended grid. Returns 1 and writes the new selection when it changes.
 * Arrow keys wrap at the ends of the Section stack but never wrap Left/Right
 * across a grid edge, matching the Windows 11 Start menu. */
static inline int desktop_start_menu_home_step(
    uint32_t pinned_visible, uint32_t pinned_columns,
    uint32_t recent_visible, uint32_t recent_columns,
    uint32_t section, int32_t index, uint32_t code,
    uint32_t *section_out, int32_t *index_out) {
    if (!section_out || !index_out) return 0;
    *section_out = section;
    *index_out = index;
    if (code != DESKTOP_START_MENU_KEY_UP &&
        code != DESKTOP_START_MENU_KEY_DOWN &&
        code != DESKTOP_START_MENU_KEY_LEFT &&
        code != DESKTOP_START_MENU_KEY_RIGHT) return 0;
    if (!pinned_visible && !recent_visible) return 0;

    if (section != DESKTOP_START_MENU_SECTION_PINNED &&
        section != DESKTOP_START_MENU_SECTION_RECOMMENDED) {
        int backwards = code == DESKTOP_START_MENU_KEY_UP ||
            code == DESKTOP_START_MENU_KEY_LEFT;
        if (backwards) {
            if (recent_visible) {
                *section_out = DESKTOP_START_MENU_SECTION_RECOMMENDED;
                *index_out = (int32_t)recent_visible - 1;
            } else {
                *section_out = DESKTOP_START_MENU_SECTION_PINNED;
                *index_out = (int32_t)pinned_visible - 1;
            }
        } else {
            if (pinned_visible) {
                *section_out = DESKTOP_START_MENU_SECTION_PINNED;
                *index_out = 0;
            } else {
                *section_out = DESKTOP_START_MENU_SECTION_RECOMMENDED;
                *index_out = 0;
            }
        }
        return 1;
    }

    uint32_t visible = section == DESKTOP_START_MENU_SECTION_PINNED
        ? pinned_visible : recent_visible;
    uint32_t columns = section == DESKTOP_START_MENU_SECTION_PINNED
        ? pinned_columns : recent_columns;
    if (!visible) {
        *section_out = DESKTOP_START_MENU_SECTION_NONE;
        *index_out = 0;
        return 0;
    }
    if (index < 0 || (uint32_t)index >= visible)
        index = 0;
    int32_t next = desktop_start_menu_grid_step(index, visible, columns, code);
    if (next >= 0) {
        *index_out = next;
        return next != index;
    }
    if (code == DESKTOP_START_MENU_KEY_DOWN) {
        if (section == DESKTOP_START_MENU_SECTION_PINNED && recent_visible) {
            uint32_t column = (uint32_t)index % pinned_columns;
            uint32_t target = column % recent_columns;
            if (target >= recent_visible) target = recent_visible - 1U;
            *section_out = DESKTOP_START_MENU_SECTION_RECOMMENDED;
            *index_out = (int32_t)target;
            return 1;
        }
        if (section == DESKTOP_START_MENU_SECTION_RECOMMENDED && pinned_visible) {
            *section_out = DESKTOP_START_MENU_SECTION_PINNED;
            *index_out = 0;
            return 1;
        }
        *index_out = 0;
        return index != 0;
    }
    if (code == DESKTOP_START_MENU_KEY_UP) {
        if (section == DESKTOP_START_MENU_SECTION_RECOMMENDED && pinned_visible) {
            uint32_t column = (uint32_t)index % recent_columns;
            uint32_t last_row = (pinned_visible - 1U) / pinned_columns;
            uint32_t target = last_row * pinned_columns + column;
            if (target >= pinned_visible) target = pinned_visible - 1U;
            *section_out = DESKTOP_START_MENU_SECTION_PINNED;
            *index_out = (int32_t)target;
            return 1;
        }
        /* The Pinned grid sits at the top of the panel; Up stays there. */
        return 0;
    }
    return 0;
}

#endif
