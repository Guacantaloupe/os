#ifndef OS_DESKTOP_LAUNCHER_SECTIONS_H
#define OS_DESKTOP_LAUNCHER_SECTIONS_H

#include <stdint.h>
#include <string.h>
#include "desktop_dock_pins.h"
#include "desktop_launcher_layout.h"
#include "desktop_recent_apps.h"

/* Start menu sections shown above the application grid. Pinned entries are
 * resolved catalog indices from the real Dock pin store; recent entries come
 * from the bounded launcher history. Both lists only hold validated indices. */
#define DESKTOP_LAUNCHER_SECTION_NONE 0U
#define DESKTOP_LAUNCHER_SECTION_PINNED 1U
#define DESKTOP_LAUNCHER_SECTION_RECENT 2U
#define DESKTOP_LAUNCHER_SECTION_APPS 3U

typedef struct {
    int32_t pinned[DESKTOP_DOCK_PIN_LIMIT];
    int32_t recent[DESKTOP_RECENT_APP_LIMIT];
    uint32_t pinned_count;
    uint32_t recent_count;
    uint32_t pinned_rows;
    uint32_t recent_rows;
    uint32_t pinned_height;
    uint32_t recent_height;
} desktop_launcher_sections_t;

static inline uint32_t desktop_launcher_section_rows(uint32_t count) {
    return count ? (count + WL_DEMO_APP_GRID_COLUMNS - 1U) /
        WL_DEMO_APP_GRID_COLUMNS : 0U;
}

static inline uint32_t desktop_launcher_section_height(uint32_t rows) {
    return rows ? WL_DEMO_APP_GRID_HEADING_HEIGHT +
        rows * WL_DEMO_APP_GRID_CELL_HEIGHT : 0U;
}

/* Budget is the pixel height available above the application grid. Pinned
 * entries are placed first; remaining space is used by recent entries. A
 * section is omitted when its heading and first row do not fit. */
static inline void desktop_launcher_sections_build(
    desktop_launcher_sections_t *sections,
    const int32_t *pinned, uint32_t pinned_count,
    const int32_t *recent, uint32_t recent_count,
    uint32_t budget_height) {
    if (!sections) return;
    memset(sections, 0, sizeof(*sections));
    for (uint32_t i = 0; pinned && i < pinned_count &&
         i < DESKTOP_DOCK_PIN_LIMIT; ++i)
        if (pinned[i] >= 0)
            sections->pinned[sections->pinned_count++] = pinned[i];
    for (uint32_t i = 0; recent && i < recent_count &&
         i < DESKTOP_RECENT_APP_LIMIT; ++i)
        if (recent[i] >= 0)
            sections->recent[sections->recent_count++] = recent[i];

    uint32_t remaining = budget_height;
    for (uint32_t section = 0; section < 2U; ++section) {
        uint32_t wanted = desktop_launcher_section_rows(
            section ? sections->recent_count : sections->pinned_count);
        uint32_t fit = remaining >= WL_DEMO_APP_GRID_HEADING_HEIGHT
            ? (remaining - WL_DEMO_APP_GRID_HEADING_HEIGHT) /
                WL_DEMO_APP_GRID_CELL_HEIGHT : 0U;
        uint32_t rows = wanted < fit ? wanted : fit;
        uint32_t height = desktop_launcher_section_height(rows);
        if (section) {
            sections->recent_rows = rows;
            sections->recent_height = height;
        } else {
            sections->pinned_rows = rows;
            sections->pinned_height = height;
        }
        remaining -= height;
    }
}

static inline uint32_t desktop_launcher_sections_height(
    const desktop_launcher_sections_t *sections) {
    return sections ? sections->pinned_height + sections->recent_height : 0U;
}

static inline uint32_t desktop_launcher_sections_visible(
    const desktop_launcher_sections_t *sections, uint32_t section) {
    if (!sections) return 0U;
    uint32_t rows = section == DESKTOP_LAUNCHER_SECTION_PINNED
        ? sections->pinned_rows
        : section == DESKTOP_LAUNCHER_SECTION_RECENT ? sections->recent_rows : 0U;
    uint32_t count = section == DESKTOP_LAUNCHER_SECTION_PINNED
        ? sections->pinned_count
        : section == DESKTOP_LAUNCHER_SECTION_RECENT ? sections->recent_count : 0U;
    uint32_t cells = rows * WL_DEMO_APP_GRID_COLUMNS;
    return cells < count ? cells : count;
}

static inline const int32_t *desktop_launcher_section_items(
    const desktop_launcher_sections_t *sections, uint32_t section) {
    if (!sections) return NULL;
    return section == DESKTOP_LAUNCHER_SECTION_PINNED ? sections->pinned :
           section == DESKTOP_LAUNCHER_SECTION_RECENT ? sections->recent : NULL;
}

/* y is relative to the top of the section region. Returns the resolved
 * catalog index when the point names a visible pinned/recent cell. Headings
 * and unused cells return zero. */
static inline int desktop_launcher_sections_hit(
    const desktop_launcher_sections_t *sections, uint32_t y, uint32_t column,
    uint32_t *section_out, int32_t *app_index_out, uint32_t *cell_out) {
    if (!sections || column >= WL_DEMO_APP_GRID_COLUMNS) return 0;
    uint32_t base = 0;
    for (uint32_t section = DESKTOP_LAUNCHER_SECTION_PINNED;
         section <= DESKTOP_LAUNCHER_SECTION_RECENT; ++section) {
        uint32_t height = section == DESKTOP_LAUNCHER_SECTION_PINNED
            ? sections->pinned_height : sections->recent_height;
        if (!height) continue;
        if (y < base + height) {
            if (y < base || y - base < WL_DEMO_APP_GRID_HEADING_HEIGHT)
                return 0;
            uint32_t row = (y - base - WL_DEMO_APP_GRID_HEADING_HEIGHT) /
                WL_DEMO_APP_GRID_CELL_HEIGHT;
            uint32_t cell = row * WL_DEMO_APP_GRID_COLUMNS + column;
            uint32_t visible = desktop_launcher_sections_visible(sections,
                                                                 section);
            if (row >= (section == DESKTOP_LAUNCHER_SECTION_PINNED
                        ? sections->pinned_rows : sections->recent_rows) ||
                cell >= visible)
                return 0;
            if (section_out) *section_out = section;
            if (app_index_out)
                *app_index_out = desktop_launcher_section_items(sections,
                    section)[cell];
            if (cell_out) *cell_out = cell;
            return 1;
        }
        base += height;
    }
    return 0;
}

static inline int desktop_launcher_sections_find(
    const desktop_launcher_sections_t *sections, uint32_t section,
    int32_t app_index) {
    if (!sections || app_index < 0) return -1;
    uint32_t visible = desktop_launcher_sections_visible(sections, section);
    const int32_t *items = desktop_launcher_section_items(sections, section);
    if (!items) return -1;
    for (uint32_t i = 0; i < visible; ++i)
        if (items[i] == app_index) return (int)i;
    return -1;
}

#endif
