#ifndef OS_FLUENT2_CONTROLS_H
#define OS_FLUENT2_CONTROLS_H

#include <stddef.h>
#include <stdint.h>

#include "fluent2_tokens.h"

/*
 * Fluent 2 control chrome for built-in apps.
 *
 * Header-only, allocation-free C11.  The same code can be compiled into the
 * kernel/user apps and into host tests.  A canvas is an opaque, row-major
 * 0xAARRGGBB framebuffer with exactly `width` pixels per row; the caller
 * owns the storage.  Every helper clips to the canvas, so partially
 * off-canvas rectangles are safe to pass.  Nothing here calls malloc or
 * keeps global state.
 *
 * Colours come from os_fluent2_palette() in fluent2_tokens.h.  Shapes are
 * sampled at 4x4 sub-pixel positions and blended with the resulting
 * coverage, so rounded corners, circles and line strokes are anti-aliased.
 * The alpha byte of the supplied colour is multiplied into that coverage,
 * which lets a translucent token (for example palette.shadow) blend over the
 * pixel already in the canvas.  Canvas pixels are always written opaque.
 *
 * Typography is deliberately not part of this file.  A button paints only
 * its fill and border; label it with os_fluent2_button_style().text and
 * os_shell_font_draw().  Controls take a top-left corner plus a size, so
 * Settings and other apps can scale them by passing a scaled rectangle.
 *
 * Typical use on a Settings row:
 *   os_fluent2_palette_t palette = os_fluent2_palette(dark);
 *   uint32_t flags = OS_FLUENT2_BUTTON_ACCENT | OS_FLUENT2_BUTTON_FOCUS;
 *   os_fluent2_button(&canvas, &palette, x, y, 96U,
 *                     OS_FLUENT2_BUTTON_HEIGHT, OS_FLUENT2_BUTTON_HOVER,
 *                     flags);
 *   os_fluent2_button_style_t style = os_fluent2_button_style(
 *       &palette, OS_FLUENT2_BUTTON_HOVER, flags);
 *   // draw the label with style.text and os_shell_font_draw()
 *
 * Recommended size tokens:
 *   button 32px high, toggle 40x20, checkbox/radio 20x20, slider 32px high,
 *   progress 4px high, progress ring 32px diameter.
 *
 * Geometry conventions:
 *   button       radius 4, 1px border, optional 2px focus ring with 2px gap
 *   toggle       pill track; thumb = 60% of the height, centred on the active
 *                track cap
 *   slider       horizontal; thumb = min(height, 20px), every thumb has a 1px
 *                outline and a dot of half the thumb diameter
 *   checkbox     radius = size / 5, 1px outline, check stroke = max(2, size/10)
 *   radio        outer diameter = size, 1px ring, dot diameter = size / 2
 *   progress     horizontal; indicator length = width * value / maximum
 *   progress ring  circular; thickness = diameter / 8 (min 2px); the brand arc
 *                starts at twelve o'clock and sweeps clockwise for
 *                value / maximum of the circle
 *   focus ring   2px brand stroke, 2px gap outside the supplied bounds
 *
 * Limitations: linear controls are horizontal only, no right-to-left
 * mirroring, no indeterminate progress animation, no high-contrast theme
 * mapping, and the toggle uses one thumb size for both the on and off states.
 * Anti-aliasing is an approximation, not a coverage-exact Fluent renderer.
 */

/* Suggested pixel sizes for the built-in Fluent 2 density. */
enum {
    OS_FLUENT2_BUTTON_HEIGHT = 32U,
    OS_FLUENT2_TOGGLE_WIDTH = 40U,
    OS_FLUENT2_TOGGLE_HEIGHT = 20U,
    OS_FLUENT2_CHECKBOX_SIZE = 20U,
    OS_FLUENT2_RADIO_SIZE = 20U,
    OS_FLUENT2_SLIDER_HEIGHT = 32U,
    OS_FLUENT2_SLIDER_THUMB = 20U,
    OS_FLUENT2_PROGRESS_HEIGHT = 4U,
    OS_FLUENT2_TEXTBOX_HEIGHT = 32U,
    OS_FLUENT2_COMBOBOX_HEIGHT = 32U,
    OS_FLUENT2_LIST_ITEM_HEIGHT = 32U,
    OS_FLUENT2_TOOLTIP_HEIGHT = 30U,
    OS_FLUENT2_FOCUS_RING_GAP = 2U,
    OS_FLUENT2_FOCUS_RING_WIDTH = 2U
};

/* Shared input-field flags for TextBox and ComboBox. */
enum {
    OS_FLUENT2_INPUT_FOCUS = 1U << 0,
    OS_FLUENT2_INPUT_ERROR = 1U << 1
};

typedef enum {
    OS_FLUENT2_LIST_ITEM_REST = 0,
    OS_FLUENT2_LIST_ITEM_HOVER,
    OS_FLUENT2_LIST_ITEM_SELECTED,
    OS_FLUENT2_LIST_ITEM_DISABLED
} os_fluent2_list_item_state_t;

typedef enum {
    OS_FLUENT2_INFOBAR_INFORMATIONAL = 0,
    OS_FLUENT2_INFOBAR_SUCCESS,
    OS_FLUENT2_INFOBAR_WARNING,
    OS_FLUENT2_INFOBAR_ERROR
} os_fluent2_infobar_severity_t;

enum {
    OS_FLUENT2_INFOBAR_CLOSABLE = 1U << 0
};

typedef struct {
    uint32_t *pixels; /* 0xAARRGGBB, row-major, `width` pixels per row */
    uint32_t width;
    uint32_t height;
} os_fluent2_canvas_t;

typedef enum {
    OS_FLUENT2_BUTTON_REST = 0,
    OS_FLUENT2_BUTTON_HOVER,
    OS_FLUENT2_BUTTON_PRESSED,
    OS_FLUENT2_BUTTON_DISABLED
} os_fluent2_button_state_t;

enum {
    OS_FLUENT2_BUTTON_ACCENT = 1U << 0, /* primary / accent filled button */
    OS_FLUENT2_BUTTON_FOCUS = 1U << 1   /* draw the keyboard focus ring */
};

typedef struct {
    uint32_t fill;
    uint32_t border;
    uint32_t text;
} os_fluent2_button_style_t;

typedef enum {
    OS_FLUENT2_CHECK_UNCHECKED = 0,
    OS_FLUENT2_CHECK_CHECKED,
    OS_FLUENT2_CHECK_MIXED
} os_fluent2_check_state_t;

/*
 * Internal helpers use the shorter os_f2_ prefix.  They are implementation
 * details and are not part of the integration surface.
 *
 * Fixed-point geometry works in 1/8 pixel units.  Rectangles outside this
 * range are ignored; no real framebuffer approaches it, but the limit keeps
 * every squared distance comfortably inside int64_t.
 */
enum { OS_F2_COORDINATE_LIMIT = 1 << 26 };

#if defined(__SIZEOF_INT128__)
__extension__ typedef __int128 os_f2_i128_t;
enum { OS_F2_LINE_LIMIT = 1048576 };
#else
enum { OS_F2_LINE_LIMIT = 2048 };
#endif

static inline int os_f2_valid_rect(int32_t x, int32_t y, uint32_t width,
                                   uint32_t height) {
    return width > 0U && height > 0U &&
           width <= (uint32_t)OS_F2_COORDINATE_LIMIT &&
           height <= (uint32_t)OS_F2_COORDINATE_LIMIT &&
           x >= -OS_F2_COORDINATE_LIMIT && x <= OS_F2_COORDINATE_LIMIT &&
           y >= -OS_F2_COORDINATE_LIMIT && y <= OS_F2_COORDINATE_LIMIT;
}

/* Intersect a drawing rectangle with the canvas.  Returns 0 when the
 * rectangle is empty, invalid, or completely off-canvas. */
static inline int os_f2_clip_bounds(const os_fluent2_canvas_t *canvas,
                                    int32_t x, int32_t y, uint32_t width,
                                    uint32_t height, int64_t *left,
                                    int64_t *top, int64_t *right,
                                    int64_t *bottom) {
    if (!os_f2_valid_rect(x, y, width, height)) return 0;
    int64_t l = x, t = y;
    int64_t r = l + (int64_t)width;
    int64_t b = t + (int64_t)height;
    if (r <= 0 || b <= 0 || l >= (int64_t)canvas->width ||
        t >= (int64_t)canvas->height) return 0;
    if (l < 0) l = 0;
    if (t < 0) t = 0;
    if (r > (int64_t)canvas->width) r = (int64_t)canvas->width;
    if (b > (int64_t)canvas->height) b = (int64_t)canvas->height;
    *left = l;
    *top = t;
    *right = r;
    *bottom = b;
    return 1;
}

/* 1/8-pixel sample test for a rounded rectangle. */
static inline int os_f2_round_hit(int64_t sx, int64_t sy, int64_t left,
                                  int64_t top, int64_t right, int64_t bottom,
                                  int64_t radius) {
    if (sx < left || sx >= right || sy < top || sy >= bottom) return 0;
    int64_t dx = 0, dy = 0;
    if (sx < left + radius) dx = left + radius - sx;
    else if (sx >= right - radius) dx = sx - (right - radius);
    if (sy < top + radius) dy = top + radius - sy;
    else if (sy >= bottom - radius) dy = sy - (bottom - radius);
    return dx * dx + dy * dy <= radius * radius;
}

/*
 * Blend one colour into one pixel.  `coverage` is 0..255 and is multiplied
 * by the colour's alpha byte.  Coordinates outside the canvas are ignored.
 */
static inline void os_fluent2_blend_pixel(os_fluent2_canvas_t *canvas,
                                          int32_t x, int32_t y, uint32_t color,
                                          uint32_t coverage) {
    if (!canvas || !canvas->pixels || x < 0 || y < 0) return;
    if ((uint32_t)x >= canvas->width || (uint32_t)y >= canvas->height) return;
    if (coverage > 255U) coverage = 255U;
    uint32_t alpha = ((color >> 24) & 255U) * coverage / 255U;
    if (!alpha) return;
    size_t index = (size_t)(uint32_t)y * (size_t)canvas->width +
                   (size_t)(uint32_t)x;
    canvas->pixels[index] = os_fluent2_composite(color, canvas->pixels[index],
                                                 alpha);
}

/* Fill an axis-aligned rectangle.  A translucent colour blends over the
 * existing pixels. */
static inline void os_fluent2_fill_rect(os_fluent2_canvas_t *canvas, int32_t x,
                                        int32_t y, uint32_t width,
                                        uint32_t height, uint32_t color) {
    if (!canvas || !canvas->pixels) return;
    int64_t left, top, right, bottom;
    if (!os_f2_clip_bounds(canvas, x, y, width, height, &left, &top, &right,
                           &bottom)) return;
    for (int64_t py = top; py < bottom; ++py)
        for (int64_t px = left; px < right; ++px)
            os_fluent2_blend_pixel(canvas, (int32_t)px, (int32_t)py, color,
                                   255U);
}

/* Fill a rounded rectangle.  `radius` is clamped to half of the shorter
 * side, so an oversized radius produces a pill.  Coverage is anti-aliased. */
static inline void os_fluent2_fill_round_rect(os_fluent2_canvas_t *canvas,
                                              int32_t x, int32_t y,
                                              uint32_t width, uint32_t height,
                                              uint32_t radius,
                                              uint32_t color) {
    if (!canvas || !canvas->pixels || !width || !height) return;
    uint32_t limit = width < height ? width : height;
    if (radius > limit / 2U) radius = limit / 2U;
    if (!radius) {
        os_fluent2_fill_rect(canvas, x, y, width, height, color);
        return;
    }
    int64_t left, top, right, bottom;
    if (!os_f2_clip_bounds(canvas, x, y, width, height, &left, &top, &right,
                           &bottom)) return;
    int64_t left8 = (int64_t)x * 8;
    int64_t top8 = (int64_t)y * 8;
    int64_t right8 = left8 + (int64_t)width * 8;
    int64_t bottom8 = top8 + (int64_t)height * 8;
    int64_t radius8 = (int64_t)radius * 8;
    for (int64_t py = top; py < bottom; ++py) {
        for (int64_t px = left; px < right; ++px) {
            uint32_t hits = 0;
            for (uint32_t sy = 0; sy < 4U; ++sy) {
                int64_t sample_y = py * 8 + (int64_t)sy * 2 + 1;
                for (uint32_t sx = 0; sx < 4U; ++sx) {
                    int64_t sample_x = px * 8 + (int64_t)sx * 2 + 1;
                    hits += (uint32_t)os_f2_round_hit(
                        sample_x, sample_y, left8, top8, right8, bottom8,
                        radius8);
                }
            }
            if (hits)
                os_fluent2_blend_pixel(canvas, (int32_t)px, (int32_t)py, color,
                                       hits * 255U / 16U);
        }
    }
}

/* Stroke a rounded rectangle inside its bounds.  If twice `thickness` is at
 * least the shorter side the shape is filled completely; a thickness of 0
 * draws nothing. */
static inline void os_fluent2_stroke_round_rect(os_fluent2_canvas_t *canvas,
                                                int32_t x, int32_t y,
                                                uint32_t width, uint32_t height,
                                                uint32_t radius,
                                                uint32_t thickness,
                                                uint32_t color) {
    if (!canvas || !canvas->pixels || !width || !height || !thickness) return;
    uint32_t limit = width < height ? width : height;
    if (radius > limit / 2U) radius = limit / 2U;
    int64_t left, top, right, bottom;
    if (!os_f2_clip_bounds(canvas, x, y, width, height, &left, &top, &right,
                           &bottom)) return;
    int64_t outer_left = (int64_t)x * 8;
    int64_t outer_top = (int64_t)y * 8;
    int64_t outer_right = outer_left + (int64_t)width * 8;
    int64_t outer_bottom = outer_top + (int64_t)height * 8;
    int64_t outer_radius = (int64_t)radius * 8;
    int64_t inset = (int64_t)thickness * 8;
    int64_t inner_left = outer_left + inset;
    int64_t inner_top = outer_top + inset;
    int64_t inner_right = outer_right - inset;
    int64_t inner_bottom = outer_bottom - inset;
    int inner_valid = inner_right > inner_left && inner_bottom > inner_top;
    int64_t inner_radius = 0;
    if (inner_valid && radius > thickness)
        inner_radius = ((int64_t)radius - (int64_t)thickness) * 8;
    for (int64_t py = top; py < bottom; ++py) {
        for (int64_t px = left; px < right; ++px) {
            uint32_t hits = 0;
            for (uint32_t sy = 0; sy < 4U; ++sy) {
                int64_t sample_y = py * 8 + (int64_t)sy * 2 + 1;
                for (uint32_t sx = 0; sx < 4U; ++sx) {
                    int64_t sample_x = px * 8 + (int64_t)sx * 2 + 1;
                    if (!os_f2_round_hit(sample_x, sample_y, outer_left,
                                         outer_top, outer_right, outer_bottom,
                                         outer_radius))
                        continue;
                    if (inner_valid &&
                        os_f2_round_hit(sample_x, sample_y, inner_left,
                                        inner_top, inner_right, inner_bottom,
                                        inner_radius))
                        continue;
                    ++hits;
                }
            }
            if (hits)
                os_fluent2_blend_pixel(canvas, (int32_t)px, (int32_t)py, color,
                                       hits * 255U / 16U);
        }
    }
}

/* Fill a circle inscribed in the square (x, y, diameter, diameter).  A
 * diameter of 0 draws nothing. */
static inline void os_fluent2_fill_circle(os_fluent2_canvas_t *canvas,
                                          int32_t x, int32_t y,
                                          uint32_t diameter, uint32_t color) {
    if (!canvas || !canvas->pixels || !diameter) return;
    int64_t left, top, right, bottom;
    if (!os_f2_clip_bounds(canvas, x, y, diameter, diameter, &left, &top,
                           &right, &bottom)) return;
    int64_t diameter8 = (int64_t)diameter * 8;
    int64_t center_x8 = (int64_t)x * 8 + diameter8 / 2;
    int64_t center_y8 = (int64_t)y * 8 + diameter8 / 2;
    int64_t radius8 = diameter8 / 2;
    int64_t radius_squared = radius8 * radius8;
    for (int64_t py = top; py < bottom; ++py) {
        for (int64_t px = left; px < right; ++px) {
            uint32_t hits = 0;
            for (uint32_t sy = 0; sy < 4U; ++sy) {
                int64_t sample_y = py * 8 + (int64_t)sy * 2 + 1;
                int64_t dy = sample_y - center_y8;
                for (uint32_t sx = 0; sx < 4U; ++sx) {
                    int64_t sample_x = px * 8 + (int64_t)sx * 2 + 1;
                    int64_t dx = sample_x - center_x8;
                    if (dx * dx + dy * dy <= radius_squared) ++hits;
                }
            }
            if (hits)
                os_fluent2_blend_pixel(canvas, (int32_t)px, (int32_t)py, color,
                                       hits * 255U / 16U);
        }
    }
}

/*
 * Stroke a round-capped line segment.  Endpoints are pixel centres.  Useful
 * for check marks and simple glyphs; `thickness` is clamped to 1024px and
 * coordinates beyond the OS_F2_LINE_LIMIT range draw nothing.  The 128-bit
 * path is used when the compiler provides it; otherwise the accepted
 * coordinate range shrinks to OS_F2_LINE_LIMIT = 2048px.
 */
static inline void os_fluent2_draw_line(os_fluent2_canvas_t *canvas,
                                        int32_t x0, int32_t y0, int32_t x1,
                                        int32_t y1, uint32_t thickness,
                                        uint32_t color) {
    if (!canvas || !canvas->pixels || !thickness) return;
    if (x0 < -OS_F2_LINE_LIMIT || x0 > OS_F2_LINE_LIMIT ||
        y0 < -OS_F2_LINE_LIMIT || y0 > OS_F2_LINE_LIMIT ||
        x1 < -OS_F2_LINE_LIMIT || x1 > OS_F2_LINE_LIMIT ||
        y1 < -OS_F2_LINE_LIMIT || y1 > OS_F2_LINE_LIMIT) return;
    if (thickness > 1024U) thickness = 1024U;
    int64_t ax = (int64_t)x0 * 8 + 4;
    int64_t ay = (int64_t)y0 * 8 + 4;
    int64_t bx = (int64_t)x1 * 8 + 4;
    int64_t by = (int64_t)y1 * 8 + 4;
    int64_t dx = bx - ax;
    int64_t dy = by - ay;
    int64_t length_squared = dx * dx + dy * dy;
    int64_t radius8 = (int64_t)thickness * 4;
    int64_t radius_squared = radius8 * radius8;
    int64_t margin = ((int64_t)thickness + 1) / 2 + 1;
    int64_t left = (x0 < x1 ? x0 : x1) - margin;
    int64_t top = (y0 < y1 ? y0 : y1) - margin;
    int64_t right = (x0 > x1 ? x0 : x1) + margin + 1;
    int64_t bottom = (y0 > y1 ? y0 : y1) + margin + 1;
    if (right <= 0 || bottom <= 0 || left >= (int64_t)canvas->width ||
        top >= (int64_t)canvas->height) return;
    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (right > (int64_t)canvas->width) right = (int64_t)canvas->width;
    if (bottom > (int64_t)canvas->height) bottom = (int64_t)canvas->height;
    for (int64_t py = top; py < bottom; ++py) {
        for (int64_t px = left; px < right; ++px) {
            uint32_t hits = 0;
            for (uint32_t sy = 0; sy < 4U; ++sy) {
                int64_t sample_y = py * 8 + (int64_t)sy * 2 + 1;
                for (uint32_t sx = 0; sx < 4U; ++sx) {
                    int64_t sample_x = px * 8 + (int64_t)sx * 2 + 1;
                    int64_t qx = sample_x - ax;
                    int64_t qy = sample_y - ay;
                    int inside;
                    if (!length_squared) {
                        inside = qx * qx + qy * qy <= radius_squared;
                    } else {
                        int64_t dot = qx * dx + qy * dy;
                        if (dot <= 0) {
                            inside = qx * qx + qy * qy <= radius_squared;
                        } else if (dot >= length_squared) {
                            int64_t rx = sample_x - bx;
                            int64_t ry = sample_y - by;
                            inside = rx * rx + ry * ry <= radius_squared;
                        } else {
#if defined(__SIZEOF_INT128__)
                            os_f2_i128_t cross =
                                (os_f2_i128_t)dx * qy -
                                (os_f2_i128_t)dy * qx;
                            inside = cross * cross <=
                                     (os_f2_i128_t)radius_squared *
                                         length_squared;
#else
                            int64_t cross = dx * qy - dy * qx;
                            inside = cross * cross <=
                                     radius_squared * length_squared;
#endif
                        }
                    }
                    hits += (uint32_t)inside;
                }
            }
            if (hits)
                os_fluent2_blend_pixel(canvas, (int32_t)px, (int32_t)py, color,
                                       hits * 255U / 16U);
        }
    }
}

/*
 * Resolve the fill, border and label colours for a button state.  Callers
 * that draw their own label should use the returned `text` colour.
 * OS_FLUENT2_BUTTON_FOCUS does not affect the colours.
 */
static inline os_fluent2_button_style_t os_fluent2_button_style(
    const os_fluent2_palette_t *palette, os_fluent2_button_state_t state,
    uint32_t flags) {
    os_fluent2_button_style_t style = {0U, 0U, 0U};
    if (!palette) return style;
    if (flags & OS_FLUENT2_BUTTON_ACCENT) {
        switch (state) {
        case OS_FLUENT2_BUTTON_HOVER:
            style.fill = palette->brand_hover;
            break;
        case OS_FLUENT2_BUTTON_PRESSED:
            style.fill = palette->brand_pressed;
            break;
        case OS_FLUENT2_BUTTON_DISABLED:
            style.fill = palette->stroke;
            break;
        case OS_FLUENT2_BUTTON_REST:
        default:
            style.fill = palette->brand;
            break;
        }
        style.border = style.fill;
        style.text = state == OS_FLUENT2_BUTTON_DISABLED
                         ? palette->text_tertiary
                         : palette->on_brand;
    } else {
        switch (state) {
        case OS_FLUENT2_BUTTON_HOVER:
            style.fill = palette->control_hover;
            break;
        case OS_FLUENT2_BUTTON_PRESSED:
            style.fill = palette->control_pressed;
            break;
        case OS_FLUENT2_BUTTON_DISABLED:
        case OS_FLUENT2_BUTTON_REST:
        default:
            style.fill = palette->control;
            break;
        }
        style.border = state == OS_FLUENT2_BUTTON_DISABLED
                           ? palette->stroke_subtle
                           : palette->stroke;
        style.text = state == OS_FLUENT2_BUTTON_DISABLED
                         ? palette->text_tertiary
                         : palette->text_primary;
    }
    return style;
}

/*
 * Draw a focus ring around the control bounds (x, y, width, height).  The
 * interior is left untouched: the ring is a brand stroke grown by the gap
 * and ring width, with the control's corner radius carried outwards.
 */
static inline void os_fluent2_focus_ring(os_fluent2_canvas_t *canvas,
                                         const os_fluent2_palette_t *palette,
                                         int32_t x, int32_t y, uint32_t width,
                                         uint32_t height, uint32_t radius) {
    if (!canvas || !canvas->pixels || !palette) return;
    if (!os_f2_valid_rect(x, y, width, height)) return;
    uint32_t offset = OS_FLUENT2_FOCUS_RING_GAP + OS_FLUENT2_FOCUS_RING_WIDTH;
    os_fluent2_stroke_round_rect(
        canvas, x - (int32_t)offset, y - (int32_t)offset,
        width + offset * 2U, height + offset * 2U, radius + offset,
        OS_FLUENT2_FOCUS_RING_WIDTH, palette->brand);
}

/*
 * Draw button chrome (fill and 1px border, corner radius 4).  No label is
 * drawn.  With OS_FLUENT2_BUTTON_FOCUS set, an enabled button also gets the
 * 2px focus ring; disabled buttons never show a focus ring.
 */
static inline void os_fluent2_button(os_fluent2_canvas_t *canvas,
                                     const os_fluent2_palette_t *palette,
                                     int32_t x, int32_t y, uint32_t width,
                                     uint32_t height,
                                     os_fluent2_button_state_t state,
                                     uint32_t flags) {
    if (!canvas || !canvas->pixels || !palette) return;
    if (!os_f2_valid_rect(x, y, width, height)) return;
    uint32_t limit = width < height ? width : height;
    uint32_t radius = OS_FLUENT2_RADIUS_SMALL;
    if (radius > limit / 2U) radius = limit / 2U;
    if (state != OS_FLUENT2_BUTTON_DISABLED &&
        (flags & OS_FLUENT2_BUTTON_FOCUS))
        os_fluent2_focus_ring(canvas, palette, x, y, width, height, radius);
    os_fluent2_button_style_t style =
        os_fluent2_button_style(palette, state, flags);
    os_fluent2_fill_round_rect(canvas, x, y, width, height, radius,
                               style.fill);
    os_fluent2_stroke_round_rect(canvas, x, y, width, height, radius, 1U,
                                 style.border);
}

/*
 * Draw a toggle switch.  The track is a pill spanning the full rectangle;
 * the thumb (60% of the height) is centred on the left track cap when off
 * and on the right track cap when on.  `width` must be at least `height` or
 * nothing is drawn.  The off track is control-filled with a strong outline,
 * the on track is brand-filled with an on-brand thumb, per Fluent 2.
 */
static inline void os_fluent2_toggle(os_fluent2_canvas_t *canvas,
                                     const os_fluent2_palette_t *palette,
                                     int32_t x, int32_t y, uint32_t width,
                                     uint32_t height, int on, int disabled) {
    if (!canvas || !canvas->pixels || !palette) return;
    if (!os_f2_valid_rect(x, y, width, height) || width < height) return;
    uint32_t radius = height / 2U;
    uint32_t thumb = height * 3U / 5U;
    if (!thumb) thumb = 1U;
    uint32_t track_fill, track_border, thumb_color;
    if (on) {
        track_fill = disabled ? palette->stroke : palette->brand;
        track_border = track_fill;
        thumb_color = palette->on_brand;
    } else {
        track_fill = palette->control;
        track_border = disabled ? palette->stroke : palette->text_tertiary;
        thumb_color = disabled ? palette->text_tertiary : palette->text_primary;
    }
    os_fluent2_fill_round_rect(canvas, x, y, width, height, radius,
                               track_fill);
    os_fluent2_stroke_round_rect(canvas, x, y, width, height, radius, 1U,
                                 track_border);
    uint32_t half = height / 2U;
    int32_t center_x = on ? x + (int32_t)(width - half) : x + (int32_t)half;
    int32_t center_y = y + (int32_t)half;
    os_fluent2_fill_circle(canvas, center_x - (int32_t)(thumb / 2U),
                           center_y - (int32_t)(thumb / 2U), thumb,
                           thumb_color);
}

/*
 * Draw a horizontal slider.  `value` is clamped to [0, maximum]; `maximum`
 * must be non-zero.  The thumb centre travels between the track caps and
 * the brand-filled track ends at the thumb centre.  The thumb is a control
 * coloured disc with a 1px outline and a brand dot of half its diameter.
 * `width` must be at least min(height, 20px) or nothing is drawn.
 */
static inline void os_fluent2_slider(os_fluent2_canvas_t *canvas,
                                     const os_fluent2_palette_t *palette,
                                     int32_t x, int32_t y, uint32_t width,
                                     uint32_t height, uint32_t value,
                                     uint32_t maximum, int disabled) {
    if (!canvas || !canvas->pixels || !palette || !maximum) return;
    if (!os_f2_valid_rect(x, y, width, height)) return;
    uint32_t thumb =
        height < OS_FLUENT2_SLIDER_THUMB ? height : OS_FLUENT2_SLIDER_THUMB;
    if (width < thumb) return;
    if (value > maximum) value = maximum;
    uint32_t track_thickness = thumb / 5U;
    if (track_thickness < 2U) track_thickness = 2U;
    if (track_thickness > height) track_thickness = height;
    uint32_t filled = disabled ? palette->stroke : palette->brand;
    uint32_t unfilled = disabled ? palette->stroke_subtle : palette->stroke;
    uint32_t dot_color = disabled ? palette->stroke : palette->brand;
    int32_t center_y = y + (int32_t)(height / 2U);
    int32_t track_y = center_y - (int32_t)(track_thickness / 2U);
    uint32_t track_radius = track_thickness / 2U;
    int32_t thumb_x =
        x + (int32_t)(thumb / 2U) +
        (int32_t)((uint64_t)(width - thumb) * value / maximum);
    int32_t thumb_left = thumb_x - (int32_t)(thumb / 2U);
    int32_t thumb_top = center_y - (int32_t)(thumb / 2U);
    os_fluent2_fill_round_rect(canvas, x, track_y, width, track_thickness,
                               track_radius, unfilled);
    os_fluent2_fill_round_rect(canvas, x, track_y,
                               (uint32_t)(thumb_x - x), track_thickness,
                               track_radius, filled);
    os_fluent2_fill_circle(canvas, thumb_left, thumb_top, thumb,
                           palette->stroke);
    if (thumb > 2U)
        os_fluent2_fill_circle(canvas, thumb_left + 1, thumb_top + 1,
                               thumb - 2U, palette->control);
    uint32_t dot = thumb / 2U;
    if (dot < 2U) dot = 2U;
    if (dot > thumb) dot = thumb;
    if (dot > 2U)
        os_fluent2_fill_circle(canvas, thumb_x - (int32_t)(dot / 2U),
                               center_y - (int32_t)(dot / 2U), dot, dot_color);
}

/*
 * Draw a checkbox.  The box is a square of `size` pixels; the check stroke
 * and the mixed-state dash use the on-brand colour.  MIXED draws the
 * horizontal indeterminate mark instead of a check.
 */
static inline void os_fluent2_checkbox(os_fluent2_canvas_t *canvas,
                                       const os_fluent2_palette_t *palette,
                                       int32_t x, int32_t y, uint32_t size,
                                       os_fluent2_check_state_t state,
                                       int disabled) {
    if (!canvas || !canvas->pixels || !palette || !size) return;
    if (!os_f2_valid_rect(x, y, size, size)) return;
    int marked = state != OS_FLUENT2_CHECK_UNCHECKED;
    uint32_t radius = size / 5U;
    uint32_t fill, border, glyph = 0U;
    if (marked) {
        fill = disabled ? palette->stroke : palette->brand;
        border = fill;
        glyph = disabled ? palette->text_tertiary : palette->on_brand;
    } else {
        fill = palette->control;
        border = disabled ? palette->stroke_subtle : palette->text_tertiary;
    }
    os_fluent2_fill_round_rect(canvas, x, y, size, size, radius, fill);
    os_fluent2_stroke_round_rect(canvas, x, y, size, size, radius, 1U,
                                 border);
    uint32_t thickness = size / 10U;
    if (thickness < 2U) thickness = 2U;
    if (state == OS_FLUENT2_CHECK_CHECKED) {
        int32_t p0x = x + (int32_t)((uint64_t)size * 28U / 100U);
        int32_t p0y = y + (int32_t)((uint64_t)size * 52U / 100U);
        int32_t p1x = x + (int32_t)((uint64_t)size * 44U / 100U);
        int32_t p1y = y + (int32_t)((uint64_t)size * 68U / 100U);
        int32_t p2x = x + (int32_t)((uint64_t)size * 72U / 100U);
        int32_t p2y = y + (int32_t)((uint64_t)size * 34U / 100U);
        os_fluent2_draw_line(canvas, p0x, p0y, p1x, p1y, thickness, glyph);
        os_fluent2_draw_line(canvas, p1x, p1y, p2x, p2y, thickness, glyph);
    } else if (state == OS_FLUENT2_CHECK_MIXED) {
        int32_t dash_y = y + (int32_t)(size / 2U);
        int32_t dash_x0 = x + (int32_t)((uint64_t)size * 25U / 100U);
        int32_t dash_x1 = x + (int32_t)((uint64_t)size * 75U / 100U);
        os_fluent2_draw_line(canvas, dash_x0, dash_y, dash_x1, dash_y,
                             thickness, glyph);
    }
}

/*
 * Draw a radio button.  The outer circle is the size of the control; when
 * selected the brand outline encloses a control-coloured gap and a brand
 * dot of half the diameter.  Unselected controls show the strong outline.
 */
static inline void os_fluent2_radio(os_fluent2_canvas_t *canvas,
                                    const os_fluent2_palette_t *palette,
                                    int32_t x, int32_t y, uint32_t size,
                                    int selected, int disabled) {
    if (!canvas || !canvas->pixels || !palette || !size) return;
    if (!os_f2_valid_rect(x, y, size, size)) return;
    uint32_t ring = size / 20U;
    if (!ring) ring = 1U;
    if (ring > size / 2U) ring = size / 2U;
    uint32_t outline =
        disabled ? palette->stroke_subtle : palette->text_tertiary;
    uint32_t dot_color = disabled ? palette->stroke : palette->brand;
    if (selected) outline = dot_color;
    os_fluent2_fill_circle(canvas, x, y, size, outline);
    if (!ring || size <= ring * 2U) return;
    uint32_t inner = size - ring * 2U;
    os_fluent2_fill_circle(canvas, x + (int32_t)ring, y + (int32_t)ring, inner,
                           palette->control);
    if (!selected) return;
    uint32_t dot = size / 2U;
    if (dot < 2U) dot = 2U;
    if (dot > inner) dot = inner;
    if (dot)
        os_fluent2_fill_circle(canvas, x + (int32_t)((size - dot) / 2U),
                               y + (int32_t)((size - dot) / 2U), dot,
                               dot_color);
}

/*
 * Draw a horizontal progress bar.  The track is the full rectangle
 * (stroke-subtle) and the brand indicator occupies width * value / maximum
 * pixels, rounded to at least one pixel when value is non-zero.  A zero
 * `maximum` draws nothing; `value` is clamped to `maximum`.
 */
static inline void os_fluent2_progress(os_fluent2_canvas_t *canvas,
                                       const os_fluent2_palette_t *palette,
                                       int32_t x, int32_t y, uint32_t width,
                                       uint32_t height, uint32_t value,
                                       uint32_t maximum) {
    if (!canvas || !canvas->pixels || !palette || !maximum) return;
    if (!os_f2_valid_rect(x, y, width, height)) return;
    if (value > maximum) value = maximum;
    uint32_t radius = height / 2U;
    os_fluent2_fill_round_rect(canvas, x, y, width, height, radius,
                               palette->stroke_subtle);
    if (value) {
        uint32_t fill = (uint32_t)((uint64_t)width * value / maximum);
        if (!fill) fill = 1U;
        os_fluent2_fill_round_rect(canvas, x, y, fill, height, radius,
                                   palette->brand);
    }
}

/*
 * Quarter sine in fixed point for the progress-ring arc endpoint.  The input
 * is a fraction of a quarter turn in OS_F2_SINE_ONE units; the result is
 * sin(fraction * pi / 2) in the same units.  An eleventh-order Taylor
 * polynomial avoids a libm dependency and keeps the endpoint error well below
 * one 1/8-pixel sample at realistic framebuffer sizes.
 */
enum { OS_F2_SINE_ONE = 1 << 20 };

static inline int32_t os_f2_quarter_sine(uint32_t fraction) {
    int64_t x = ((int64_t)fraction * 1647099) >> 20; /* (pi / 2) * 2^20 */
    int64_t x2 = (x * x) >> 20;
    int64_t x3 = (x2 * x) >> 20;
    int64_t x5 = (x3 * x2) >> 20;
    int64_t x7 = (x5 * x2) >> 20;
    int64_t x9 = (x7 * x2) >> 20;
    int64_t x11 = (x9 * x2) >> 20;
    return (int32_t)(x - x3 / 6 + x5 / 120 - x7 / 5040 + x9 / 362880 -
                     x11 / 39916800);
}

/*
 * Draw a circular determinate progress ring inscribed in the square
 * (x, y, diameter, diameter).  A full stroke-subtle track is drawn first and
 * a brand arc starts at twelve o'clock and sweeps clockwise for
 * value / maximum of the circle.  `value` is clamped to `maximum`; a zero
 * `maximum` draws nothing and a zero `value` leaves only the track.  The ring
 * is static: there is no animation phase or global state, so callers can
 * pass a fixed partial value for an indeterminate-looking ring.  Thickness is
 * diameter / 8, at least 2px and at most half the diameter; diameters below
 * 2px draw nothing.  Edges use the same 4x4 subpixel coverage as the other
 * controls.
 */
static inline void os_fluent2_progress_ring(os_fluent2_canvas_t *canvas,
                                            const os_fluent2_palette_t *palette,
                                            int32_t x, int32_t y,
                                            uint32_t diameter, uint32_t value,
                                            uint32_t maximum) {
    if (!canvas || !canvas->pixels || !palette || !maximum) return;
    if (!os_f2_valid_rect(x, y, diameter, diameter)) return;
    uint32_t thickness = diameter / 8U;
    if (thickness < 2U) thickness = 2U;
    if (thickness > diameter / 2U) thickness = diameter / 2U;
    if (!thickness) return;
    if (value > maximum) value = maximum;
    int full = value == maximum;
    int sweep_half = 0;
    int32_t target_x = 0, target_y = 0;
    if (value && !full) {
        uint64_t turns = (uint64_t)value * 4U;
        uint32_t quarter = (uint32_t)(turns / maximum);
        uint32_t remainder = (uint32_t)(turns % maximum);
        uint32_t fraction = (uint32_t)((uint64_t)remainder * OS_F2_SINE_ONE /
                                       maximum);
        int32_t sin_t = os_f2_quarter_sine(fraction);
        int32_t cos_t = os_f2_quarter_sine(OS_F2_SINE_ONE - fraction);
        int32_t sin_s, cos_s;
        switch (quarter) {
        case 0:
            sin_s = sin_t;
            cos_s = cos_t;
            break;
        case 1:
            sin_s = cos_t;
            cos_s = -sin_t;
            break;
        case 2:
            sin_s = -sin_t;
            cos_s = -cos_t;
            break;
        default:
            sin_s = -cos_t;
            cos_s = sin_t;
            break;
        }
        target_x = sin_s;
        target_y = -cos_s;
        sweep_half = (uint64_t)value * 2U <= maximum;
    }
    int64_t left, top, right, bottom;
    if (!os_f2_clip_bounds(canvas, x, y, diameter, diameter, &left, &top,
                           &right, &bottom))
        return;
    int64_t diameter8 = (int64_t)diameter * 8;
    int64_t center_x8 = (int64_t)x * 8 + diameter8 / 2;
    int64_t center_y8 = (int64_t)y * 8 + diameter8 / 2;
    int64_t outer_radius8 = diameter8 / 2;
    int64_t inner_radius8 = outer_radius8 - (int64_t)thickness * 8;
    int64_t outer_squared = outer_radius8 * outer_radius8;
    int64_t inner_squared = inner_radius8 * inner_radius8;
    for (int64_t py = top; py < bottom; ++py) {
        for (int64_t px = left; px < right; ++px) {
            uint32_t hits = 0, arc_hits = 0;
            for (uint32_t sy = 0; sy < 4U; ++sy) {
                int64_t sample_y = py * 8 + (int64_t)sy * 2 + 1;
                int64_t dy = sample_y - center_y8;
                for (uint32_t sx = 0; sx < 4U; ++sx) {
                    int64_t sample_x = px * 8 + (int64_t)sx * 2 + 1;
                    int64_t dx = sample_x - center_x8;
                    int64_t distance_squared = dx * dx + dy * dy;
                    if (distance_squared > outer_squared ||
                        distance_squared <= inner_squared)
                        continue;
                    ++hits;
                    if (!value) continue;
                    if (full) {
                        ++arc_hits;
                        continue;
                    }
                    int64_t cross =
                        (int64_t)target_x * dy - (int64_t)target_y * dx;
                    if (sweep_half) {
                        if (dx >= 0 && cross <= 0) ++arc_hits;
                    } else if (dx >= 0 || cross <= 0) {
                        ++arc_hits;
                    }
                }
            }
            if (hits)
                os_fluent2_blend_pixel(canvas, (int32_t)px, (int32_t)py,
                                       palette->stroke_subtle,
                                       hits * 255U / 16U);
            if (arc_hits)
                os_fluent2_blend_pixel(canvas, (int32_t)px, (int32_t)py,
                                       palette->brand, arc_hits * 255U / 16U);
        }
    }
}

/*
 * Text input and combo box chrome.  Both use a 4px corner radius, a 1px
 * outline, the shared button state enum and the OS_FLUENT2_INPUT_* flags.
 * Focused controls get the standard focus ring; errors use the danger color.
 * No text, caret, or popup is drawn.
 */
static inline void os_fluent2_textbox(os_fluent2_canvas_t *canvas,
                                      const os_fluent2_palette_t *palette,
                                      int32_t x, int32_t y, uint32_t width,
                                      uint32_t height,
                                      os_fluent2_button_state_t state,
                                      uint32_t flags) {
    if (!canvas || !canvas->pixels || !palette) return;
    if (!os_f2_valid_rect(x, y, width, height)) return;
    uint32_t limit = width < height ? width : height;
    uint32_t radius = OS_FLUENT2_RADIUS_SMALL;
    if (radius > limit / 2U) radius = limit / 2U;
    int disabled = state == OS_FLUENT2_BUTTON_DISABLED;
    int focus = !disabled && (flags & OS_FLUENT2_INPUT_FOCUS) != 0U;
    int error = (flags & OS_FLUENT2_INPUT_ERROR) != 0U;
    if (focus)
        os_fluent2_focus_ring(canvas, palette, x, y, width, height, radius);
    uint32_t fill = palette->control;
    if (state == OS_FLUENT2_BUTTON_HOVER) fill = palette->control_hover;
    else if (state == OS_FLUENT2_BUTTON_PRESSED) fill = palette->control_pressed;
    uint32_t border = disabled ? palette->stroke_subtle :
        error ? palette->danger :
        focus ? palette->brand : palette->stroke;
    os_fluent2_fill_round_rect(canvas, x, y, width, height, radius, fill);
    os_fluent2_stroke_round_rect(canvas, x, y, width, height, radius, 1U,
                                 border);
}

static inline void os_fluent2_combobox(os_fluent2_canvas_t *canvas,
                                       const os_fluent2_palette_t *palette,
                                       int32_t x, int32_t y, uint32_t width,
                                       uint32_t height,
                                       os_fluent2_button_state_t state,
                                       uint32_t flags) {
    if (!canvas || !canvas->pixels || !palette) return;
    if (!os_f2_valid_rect(x, y, width, height)) return;
    os_fluent2_textbox(canvas, palette, x, y, width, height, state, flags);
    if (width < 28U || height < 12U) return;
    int disabled = state == OS_FLUENT2_BUTTON_DISABLED;
    uint32_t chevron = disabled ? palette->text_tertiary :
        palette->text_secondary;
    int32_t cx = x + (int32_t)width - 14;
    int32_t cy = y + (int32_t)height / 2;
    os_fluent2_draw_line(canvas, cx - 4, cy - 2, cx, cy + 2, 2U, chevron);
    os_fluent2_draw_line(canvas, cx, cy + 2, cx + 4, cy - 2, 2U, chevron);
}

/*
 * List item background.  Rest and disabled states draw nothing so the caller's
 * surface remains visible; hover uses the control hover color; selected uses
 * the selected surface and a 2px brand indicator.  Labels are caller-owned.
 */
static inline void os_fluent2_list_item(os_fluent2_canvas_t *canvas,
                                        const os_fluent2_palette_t *palette,
                                        int32_t x, int32_t y, uint32_t width,
                                        uint32_t height,
                                        os_fluent2_list_item_state_t state) {
    if (!canvas || !canvas->pixels || !palette) return;
    if (!os_f2_valid_rect(x, y, width, height)) return;
    if (state == OS_FLUENT2_LIST_ITEM_REST ||
        state == OS_FLUENT2_LIST_ITEM_DISABLED)
        return;
    uint32_t limit = width < height ? width : height;
    uint32_t radius = OS_FLUENT2_RADIUS_SMALL;
    if (radius > limit / 2U) radius = limit / 2U;
    uint32_t fill = state == OS_FLUENT2_LIST_ITEM_SELECTED ?
        palette->selected : palette->control_hover;
    os_fluent2_fill_round_rect(canvas, x, y, width, height, radius, fill);
    if (state == OS_FLUENT2_LIST_ITEM_SELECTED && width >= 12U &&
        height >= 12U)
        os_fluent2_fill_rect(canvas, x + 4, y + 6, 2U, height - 12U,
                             palette->brand);
}

/*
 * Tooltip surface.  A two-pixel-offset shadow is drawn from palette->shadow
 * (which carries its own alpha), then a rounded card and a subtle outline.
 * The caller draws the label above this chrome.
 */
static inline void os_fluent2_tooltip(os_fluent2_canvas_t *canvas,
                                      const os_fluent2_palette_t *palette,
                                      int32_t x, int32_t y, uint32_t width,
                                      uint32_t height) {
    if (!canvas || !canvas->pixels || !palette) return;
    if (!os_f2_valid_rect(x, y, width, height)) return;
    uint32_t limit = width < height ? width : height;
    uint32_t radius = OS_FLUENT2_RADIUS_SMALL;
    if (radius > limit / 2U) radius = limit / 2U;
    os_fluent2_fill_round_rect(canvas, x, y + 2, width, height, radius,
                               palette->shadow);
    os_fluent2_fill_round_rect(canvas, x, y, width, height, radius,
                               palette->card);
    os_fluent2_stroke_round_rect(canvas, x, y, width, height, radius, 1U,
                                 palette->stroke_subtle);
}

/*
 * InfoBar surface.  The severity selects the fill and the left 4px accent
 * stripe; informational uses the neutral card.  A closable bar draws a small
 * X at the right edge.  The caller supplies the message and any action text.
 */
static inline void os_fluent2_infobar(os_fluent2_canvas_t *canvas,
                                      const os_fluent2_palette_t *palette,
                                      int32_t x, int32_t y, uint32_t width,
                                      uint32_t height,
                                      os_fluent2_infobar_severity_t severity,
                                      uint32_t flags) {
    if (!canvas || !canvas->pixels || !palette) return;
    if (!os_f2_valid_rect(x, y, width, height)) return;
    uint32_t limit = width < height ? width : height;
    uint32_t radius = OS_FLUENT2_RADIUS_SMALL;
    if (radius > limit / 2U) radius = limit / 2U;
    uint32_t fill = palette->card;
    uint32_t stripe = palette->brand;
    switch (severity) {
    case OS_FLUENT2_INFOBAR_SUCCESS:
        fill = palette->success;
        stripe = palette->on_success;
        break;
    case OS_FLUENT2_INFOBAR_WARNING:
        fill = palette->warning;
        stripe = palette->on_warning;
        break;
    case OS_FLUENT2_INFOBAR_ERROR:
        fill = palette->danger_surface;
        stripe = palette->danger;
        break;
    default:
        break;
    }
    os_fluent2_fill_round_rect(canvas, x, y, width, height, radius, fill);
    if (width >= 4U)
        os_fluent2_fill_round_rect(canvas, x, y, 4U, height, radius, stripe);
    os_fluent2_stroke_round_rect(canvas, x, y, width, height, radius, 1U,
                                 palette->stroke_subtle);
    if ((flags & OS_FLUENT2_INFOBAR_CLOSABLE) != 0U && width >= 28U &&
        height >= 8U) {
        int32_t cx = x + (int32_t)width - 14;
        int32_t cy = y + (int32_t)height / 2;
        uint32_t color = palette->text_secondary;
        os_fluent2_draw_line(canvas, cx - 4, cy - 4, cx + 4, cy + 4, 1U,
                             color);
        os_fluent2_draw_line(canvas, cx + 4, cy - 4, cx - 4, cy + 4, 1U,
                             color);
    }
}

/*
 * Flyout panel chrome: rounded 8px layer surface, subtle outline and a
 * two-pixel shadow offset.  It is the neutral base for MenuFlyout and similar
 * panels; callers draw rows and text on top.
 */
static inline void os_fluent2_menu_flyout(os_fluent2_canvas_t *canvas,
                                          const os_fluent2_palette_t *palette,
                                          int32_t x, int32_t y, uint32_t width,
                                          uint32_t height) {
    if (!canvas || !canvas->pixels || !palette) return;
    if (!os_f2_valid_rect(x, y, width, height)) return;
    uint32_t limit = width < height ? width : height;
    uint32_t radius = OS_FLUENT2_RADIUS_MEDIUM;
    if (radius > limit / 2U) radius = limit / 2U;
    os_fluent2_fill_round_rect(canvas, x, y + 2, width, height, radius,
                               palette->shadow);
    os_fluent2_fill_round_rect(canvas, x, y, width, height, radius,
                               palette->layer);
    os_fluent2_stroke_round_rect(canvas, x, y, width, height, radius, 1U,
                                 palette->stroke_subtle);
}

/*
 * Flyout menu row.  Rest and disabled leave the panel visible; hover uses the
 * control hover fill; selected uses the selected surface.  The caller owns
 * labels and icons.
 */
static inline void os_fluent2_menu_item(os_fluent2_canvas_t *canvas,
                                        const os_fluent2_palette_t *palette,
                                        int32_t x, int32_t y, uint32_t width,
                                        uint32_t height,
                                        os_fluent2_list_item_state_t state) {
    if (!canvas || !canvas->pixels || !palette) return;
    if (!os_f2_valid_rect(x, y, width, height)) return;
    if (state == OS_FLUENT2_LIST_ITEM_REST ||
        state == OS_FLUENT2_LIST_ITEM_DISABLED)
        return;
    uint32_t limit = width < height ? width : height;
    uint32_t radius = OS_FLUENT2_RADIUS_SMALL;
    if (radius > limit / 2U) radius = limit / 2U;
    uint32_t fill = state == OS_FLUENT2_LIST_ITEM_SELECTED ?
        palette->selected : palette->control_hover;
    os_fluent2_fill_round_rect(canvas, x, y, width, height, radius, fill);
}

/*
 * NavigationView pane and item chrome.  The pane is an 8px layer card with a
 * subtle outline.  Items use the same state model as list items, plus a 3px
 * brand marker on the selected row.  Text and icons remain caller-owned.
 */
static inline void os_fluent2_navigation_view(os_fluent2_canvas_t *canvas,
                                              const os_fluent2_palette_t *palette,
                                              int32_t x, int32_t y,
                                              uint32_t width, uint32_t height) {
    if (!canvas || !canvas->pixels || !palette) return;
    if (!os_f2_valid_rect(x, y, width, height)) return;
    uint32_t limit = width < height ? width : height;
    uint32_t radius = OS_FLUENT2_RADIUS_MEDIUM;
    if (radius > limit / 2U) radius = limit / 2U;
    os_fluent2_fill_round_rect(canvas, x, y, width, height, radius,
                               palette->layer);
    os_fluent2_stroke_round_rect(canvas, x, y, width, height, radius, 1U,
                                 palette->stroke_subtle);
}

static inline void os_fluent2_navigation_item(os_fluent2_canvas_t *canvas,
                                              const os_fluent2_palette_t *palette,
                                              int32_t x, int32_t y,
                                              uint32_t width, uint32_t height,
                                              os_fluent2_list_item_state_t state) {
    if (!canvas || !canvas->pixels || !palette) return;
    if (!os_f2_valid_rect(x, y, width, height)) return;
    if (state == OS_FLUENT2_LIST_ITEM_REST ||
        state == OS_FLUENT2_LIST_ITEM_DISABLED)
        return;
    uint32_t limit = width < height ? width : height;
    uint32_t radius = OS_FLUENT2_RADIUS_SMALL;
    if (radius > limit / 2U) radius = limit / 2U;
    uint32_t fill = state == OS_FLUENT2_LIST_ITEM_SELECTED ?
        palette->selected : palette->control_hover;
    os_fluent2_fill_round_rect(canvas, x, y, width, height, radius, fill);
    if (state == OS_FLUENT2_LIST_ITEM_SELECTED && width >= 14U &&
        height >= 12U)
        os_fluent2_fill_rect(canvas, x + 4, y + 6, 3U, height - 12U,
                             palette->brand);
}

#endif
