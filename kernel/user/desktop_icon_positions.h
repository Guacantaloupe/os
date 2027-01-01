#ifndef OS_DESKTOP_ICON_POSITIONS_H
#define OS_DESKTOP_ICON_POSITIONS_H

/*
 * Free desktop icon placement.
 *
 * The compositor stores one top-left position per desktop slot.  A position
 * with x or y equal to DESKTOP_ICON_POSITION_UNSET means "no saved position"
 * and is resolved to the legacy first-free grid cell when the desktop is
 * loaded.  All geometry and collision rules live here so host tests can
 * exercise them without a framebuffer or a mounted data volume.
 */

#include <stdint.h>
#include <stddef.h>

#define DESKTOP_ICON_POSITION_SLOTS 64U
#define DESKTOP_ICON_POSITION_WIDTH 80
#define DESKTOP_ICON_POSITION_HEIGHT 88
#define DESKTOP_ICON_POSITION_PITCH_X 88
#define DESKTOP_ICON_POSITION_PITCH_Y 96
#define DESKTOP_ICON_POSITION_ORIGIN_X 12
#define DESKTOP_ICON_POSITION_ORIGIN_Y 8
#define DESKTOP_ICON_POSITION_UNSET (-1)
#define DESKTOP_ICON_POSITION_LIMIT 32768
#define DESKTOP_ICON_POSITION_SNAP_DEFAULT 8U

typedef struct {
    int32_t x, y;
} desktop_icon_position_t;

/* The icon's top-left must stay inside [left, right - width] x
 * [top, bottom - height].  right and bottom are exclusive edges. */
typedef struct {
    int32_t left, top, right, bottom;
} desktop_icon_workarea_t;

static inline desktop_icon_position_t desktop_icon_position_unset(void) {
    desktop_icon_position_t position = {
        DESKTOP_ICON_POSITION_UNSET, DESKTOP_ICON_POSITION_UNSET
    };
    return position;
}

static inline int desktop_icon_position_valid(desktop_icon_position_t position) {
    return position.x >= 0 && position.y >= 0 &&
        position.x < DESKTOP_ICON_POSITION_LIMIT &&
        position.y < DESKTOP_ICON_POSITION_LIMIT;
}

static inline int desktop_icon_position_equal(desktop_icon_position_t a,
                                               desktop_icon_position_t b) {
    return a.x == b.x && a.y == b.y;
}

static inline unsigned desktop_icon_position_columns(uint32_t width) {
    if (width < (uint32_t)(DESKTOP_ICON_POSITION_ORIGIN_X +
                           DESKTOP_ICON_POSITION_WIDTH + 12))
        return 0U;
    unsigned columns = (width - 16U) / DESKTOP_ICON_POSITION_PITCH_X;
    return columns;
}

static inline uint32_t desktop_icon_position_clamp_i32(int32_t value,
                                                       int32_t low,
                                                       int32_t high) {
    if (high < low) return (uint32_t)low;
    if (value < low) return (uint32_t)low;
    if (value > high) return (uint32_t)high;
    return (uint32_t)value;
}

/* A saved desktop icon never leaves the usable area above the dock. */
static inline desktop_icon_position_t desktop_icon_position_clamp(
    desktop_icon_position_t position, desktop_icon_workarea_t workarea) {
    position.x = (int32_t)desktop_icon_position_clamp_i32(position.x,
        workarea.left, workarea.right - DESKTOP_ICON_POSITION_WIDTH);
    position.y = (int32_t)desktop_icon_position_clamp_i32(position.y,
        workarea.top, workarea.bottom - DESKTOP_ICON_POSITION_HEIGHT);
    return position;
}

/* Snap to the configured lattice relative to the legacy grid origin.  Snap
 * values of 0 or 1 disable snapping.  Eight pixels matches the legacy grid
 * (whose 88/96 pitches are multiples of eight); sixteen is the coarse option
 * exposed to the settings and tests. */
static inline desktop_icon_position_t desktop_icon_position_snap(
    desktop_icon_position_t position, uint32_t snap) {
    if (snap < 2U) return position;
    int32_t step = (int32_t)snap;
    int32_t dx = position.x - DESKTOP_ICON_POSITION_ORIGIN_X;
    int32_t dy = position.y - DESKTOP_ICON_POSITION_ORIGIN_Y;
    if (dx >= 0) dx = ((dx + step / 2) / step) * step;
    else dx = -(((-dx) + step / 2) / step) * step;
    if (dy >= 0) dy = ((dy + step / 2) / step) * step;
    else dy = -(((-dy) + step / 2) / step) * step;
    position.x = DESKTOP_ICON_POSITION_ORIGIN_X + dx;
    position.y = DESKTOP_ICON_POSITION_ORIGIN_Y + dy;
    return position;
}

static inline desktop_icon_position_t desktop_icon_position_place(
    desktop_icon_position_t position, uint32_t snap,
    desktop_icon_workarea_t workarea) {
    return desktop_icon_position_clamp(
        desktop_icon_position_snap(position, snap), workarea);
}

/* The classic grid cell used for first-run icons, new files and migrated
 * position-less layouts.  Positions are clamped so a narrow/tall output never
 * produces an invisible icon. */
static inline int desktop_icon_position_default(unsigned slot, uint32_t width,
                                                desktop_icon_workarea_t workarea,
                                                desktop_icon_position_t *out) {
    if (!out || slot >= DESKTOP_ICON_POSITION_SLOTS) return 0;
    unsigned columns = desktop_icon_position_columns(width);
    if (!columns) columns = 1U;
    desktop_icon_position_t position = {
        DESKTOP_ICON_POSITION_ORIGIN_X +
            (int32_t)(slot % columns) * DESKTOP_ICON_POSITION_PITCH_X,
        DESKTOP_ICON_POSITION_ORIGIN_Y +
            (int32_t)(slot / columns) * DESKTOP_ICON_POSITION_PITCH_Y,
    };
    *out = desktop_icon_position_clamp(position, workarea);
    return 1;
}

static inline int desktop_icon_position_matches_default(
    desktop_icon_position_t position, unsigned slot, uint32_t width,
    desktop_icon_workarea_t workarea) {
    desktop_icon_position_t expected;
    if (!desktop_icon_position_default(slot, width, workarea, &expected))
        return 0;
    return desktop_icon_position_equal(position, expected);
}

static inline int desktop_icon_rects_overlap(desktop_icon_position_t a,
                                             desktop_icon_position_t b) {
    return a.x < b.x + DESKTOP_ICON_POSITION_WIDTH &&
           b.x < a.x + DESKTOP_ICON_POSITION_WIDTH &&
           a.y < b.y + DESKTOP_ICON_POSITION_HEIGHT &&
           b.y < a.y + DESKTOP_ICON_POSITION_HEIGHT;
}

static inline int desktop_icon_position_hit(desktop_icon_position_t position,
                                            int32_t x, int32_t y) {
    return x >= position.x && x < position.x + DESKTOP_ICON_POSITION_WIDTH &&
           y >= position.y && y < position.y + DESKTOP_ICON_POSITION_HEIGHT;
}

/* Return 1 when the wanted top-left does not collide with any occupied slot
 * except `ignore`. */
static inline int desktop_icon_position_free(
    desktop_icon_position_t wanted, const desktop_icon_position_t *positions,
    const uint8_t *occupied, unsigned count, unsigned ignore) {
    for (unsigned i = 0; i < count; ++i) {
        if (i == ignore || !occupied || !occupied[i]) continue;
        if (desktop_icon_rects_overlap(wanted, positions[i])) return 0;
    }
    return 1;
}

/* Find a non-overlapping position closest to `wanted`.  The desired position
 * is snapped and clamped first; when it collides, candidate latices are
 * scanned from the work area's top-left so the result is deterministic. */
static inline int desktop_icon_position_find_free(
    desktop_icon_position_t wanted, const desktop_icon_position_t *positions,
    const uint8_t *occupied, unsigned count, unsigned ignore,
    desktop_icon_workarea_t workarea, uint32_t snap,
    desktop_icon_position_t *out) {
    if (!out || count > DESKTOP_ICON_POSITION_SLOTS) return 0;
    wanted = desktop_icon_position_place(wanted, snap, workarea);
    if (wanted.x >= 0 && wanted.y >= 0 &&
        desktop_icon_position_free(wanted, positions, occupied, count, ignore)) {
        *out = wanted;
        return 1;
    }
    int32_t step = snap >= 2U ? (int32_t)snap
                              : (int32_t)DESKTOP_ICON_POSITION_SNAP_DEFAULT;
    int32_t max_x = workarea.right - DESKTOP_ICON_POSITION_WIDTH;
    int32_t max_y = workarea.bottom - DESKTOP_ICON_POSITION_HEIGHT;
    if (max_x < workarea.left) max_x = workarea.left;
    if (max_y < workarea.top) max_y = workarea.top;
    int32_t start_x = workarea.left;
    int32_t start_y = workarea.top;
    if (snap >= 2U) {
        desktop_icon_position_t start = desktop_icon_position_snap(
            (desktop_icon_position_t){workarea.left, workarea.top}, snap);
        while (start.x < workarea.left) start.x += step;
        while (start.y < workarea.top) start.y += step;
        start_x = start.x;
        start_y = start.y;
    }
    int found = 0;
    int64_t best_distance = 0;
    desktop_icon_position_t best = wanted;
    for (int32_t y = start_y; y <= max_y; y += step) {
        for (int32_t x = start_x; x <= max_x; x += step) {
            desktop_icon_position_t candidate = { x, y };
            if (!desktop_icon_position_free(candidate, positions, occupied,
                                            count, ignore))
                continue;
            int64_t dx = (int64_t)candidate.x - wanted.x;
            int64_t dy = (int64_t)candidate.y - wanted.y;
            int64_t distance = dx * dx + dy * dy;
            if (!found || distance < best_distance ||
                (distance == best_distance &&
                 (candidate.y < best.y ||
                  (candidate.y == best.y && candidate.x < best.x)))) {
                found = 1;
                best_distance = distance;
                best = candidate;
            }
        }
    }
    if (found) *out = best;
    return found;
}

/* Clamp every occupied icon after a resolution/work-area change, assign grid
 * defaults to icons without saved positions, then push overlapping icons to
 * the nearest free lattice point.  Slot order is stable, so the result is
 * deterministic and icons keep their relative priority. */
static inline void desktop_icon_positions_resolve(
    desktop_icon_position_t *positions, const uint8_t *occupied, unsigned count,
    uint32_t width, desktop_icon_workarea_t workarea, uint32_t snap) {
    if (!positions || !occupied || count > DESKTOP_ICON_POSITION_SLOTS) return;
    for (unsigned i = 0; i < count; ++i) {
        if (!occupied[i]) continue;
        desktop_icon_position_t wanted = positions[i];
        if (!desktop_icon_position_valid(wanted)) {
            if (!desktop_icon_position_default(i, width, workarea, &wanted))
                continue;
        }
        wanted = desktop_icon_position_place(wanted, snap, workarea);
        if (!desktop_icon_position_free(wanted, positions, occupied, count, i)) {
            desktop_icon_position_t resolved;
            if (desktop_icon_position_find_free(wanted, positions, occupied,
                                                count, i, workarea, snap,
                                                &resolved))
                wanted = resolved;
        }
        positions[i] = wanted;
    }
}

#endif
