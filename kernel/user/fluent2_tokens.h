#ifndef OS_FLUENT2_TOKENS_H
#define OS_FLUENT2_TOKENS_H

#include <stdint.h>

/*
 * Fluent 2 design foundations used by the compositor and built-in apps.
 *
 * These are deliberately small C tokens rather than a theme service. They
 * provide a single source for neutral surfaces, brand fills, corner radii,
 * spacing and the type scale while the OS still owns its rendering.
 */

enum {
    OS_FLUENT2_RADIUS_SMALL = 4U,
    OS_FLUENT2_RADIUS_MEDIUM = 8U,
    OS_FLUENT2_RADIUS_LARGE = 12U,
};

enum {
    OS_FLUENT2_SPACING_2 = 2U,
    OS_FLUENT2_SPACING_4 = 4U,
    OS_FLUENT2_SPACING_8 = 8U,
    OS_FLUENT2_SPACING_12 = 12U,
    OS_FLUENT2_SPACING_16 = 16U,
    OS_FLUENT2_SPACING_24 = 24U,
};

enum {
    OS_FLUENT2_TYPE_CAPTION = 12U,
    OS_FLUENT2_TYPE_BODY = 14U,
    OS_FLUENT2_TYPE_SUBTITLE = 20U,
    OS_FLUENT2_TYPE_TITLE = 28U,
    OS_FLUENT2_TYPE_DISPLAY = 40U,
};

/* Light theme */
#define OS_FLUENT2_LIGHT_CANVAS 0xfff5f5f5U
#define OS_FLUENT2_LIGHT_LAYER 0xffffffffU
#define OS_FLUENT2_LIGHT_CARD 0xffffffffU
#define OS_FLUENT2_LIGHT_CONTROL 0xffffffffU
#define OS_FLUENT2_LIGHT_CONTROL_HOVER 0xfff5f5f5U
#define OS_FLUENT2_LIGHT_CONTROL_PRESSED 0xffebebebU
#define OS_FLUENT2_LIGHT_STROKE 0xffd1d1d1U
#define OS_FLUENT2_LIGHT_STROKE_SUBTLE 0xffe0e0e0U
#define OS_FLUENT2_LIGHT_TEXT 0xff242424U
#define OS_FLUENT2_LIGHT_TEXT_SECONDARY 0xff616161U
#define OS_FLUENT2_LIGHT_TEXT_TERTIARY 0xff707070U
#define OS_FLUENT2_LIGHT_BRAND 0xff0f6cbdU
#define OS_FLUENT2_LIGHT_BRAND_HOVER 0xff115ea3U
#define OS_FLUENT2_LIGHT_BRAND_PRESSED 0xff0f548cU
#define OS_FLUENT2_LIGHT_ON_BRAND 0xffffffffU
#define OS_FLUENT2_LIGHT_DANGER 0xffc50f1fU
#define OS_FLUENT2_LIGHT_DANGER_HOVER 0xffb10e1cU
#define OS_FLUENT2_LIGHT_SHADOW 0x40000000U
#define OS_FLUENT2_LIGHT_SELECTED 0xffe5f1fbU
#define OS_FLUENT2_LIGHT_SELECTED_HOVER 0xffd7eaf8U
#define OS_FLUENT2_LIGHT_SELECTED_PRESSED 0xffc7e0f6U
#define OS_FLUENT2_LIGHT_ON_SELECTED 0xff242424U
#define OS_FLUENT2_LIGHT_DISABLED 0xfff0f0f0U
#define OS_FLUENT2_LIGHT_ON_DISABLED 0xffbdbdbdU
#define OS_FLUENT2_LIGHT_DANGER_SURFACE 0xfffdf3f4U
#define OS_FLUENT2_LIGHT_ON_DANGER 0xffc50f1fU
#define OS_FLUENT2_LIGHT_WARNING 0xfffff4ceU
#define OS_FLUENT2_LIGHT_ON_WARNING 0xff5c4400U
#define OS_FLUENT2_LIGHT_SUCCESS 0xffdff6ddU
#define OS_FLUENT2_LIGHT_ON_SUCCESS 0xff0e5c1bU

/* Dark theme */
#define OS_FLUENT2_DARK_CANVAS 0xff1f1f1fU
#define OS_FLUENT2_DARK_LAYER 0xff292929U
#define OS_FLUENT2_DARK_CARD 0xff292929U
#define OS_FLUENT2_DARK_CONTROL 0xff333333U
#define OS_FLUENT2_DARK_CONTROL_HOVER 0xff3d3d3dU
#define OS_FLUENT2_DARK_CONTROL_PRESSED 0xff474747U
#define OS_FLUENT2_DARK_STROKE 0xff4d4d4dU
#define OS_FLUENT2_DARK_STROKE_SUBTLE 0xff3a3a3aU
#define OS_FLUENT2_DARK_TEXT 0xffffffffU
#define OS_FLUENT2_DARK_TEXT_SECONDARY 0xffd6d6d6U
#define OS_FLUENT2_DARK_TEXT_TERTIARY 0xffadadadU
#define OS_FLUENT2_DARK_BRAND 0xff0f6cbdU
#define OS_FLUENT2_DARK_BRAND_HOVER 0xff115ea3U
#define OS_FLUENT2_DARK_BRAND_PRESSED 0xff0f548cU
#define OS_FLUENT2_DARK_ON_BRAND 0xffffffffU
#define OS_FLUENT2_DARK_DANGER 0xffc50f1fU
#define OS_FLUENT2_DARK_DANGER_HOVER 0xffb10e1cU
#define OS_FLUENT2_DARK_DANGER_SURFACE 0xff442726U
#define OS_FLUENT2_DARK_DISABLED 0xff2b2b2bU
#define OS_FLUENT2_DARK_SELECTED 0xff115ea3U
#define OS_FLUENT2_DARK_SHADOW 0x80000000U
#define OS_FLUENT2_DARK_SELECTED_HOVER 0xff146eb4U
#define OS_FLUENT2_DARK_SELECTED_PRESSED 0xff0f548cU
#define OS_FLUENT2_DARK_ON_SELECTED 0xffffffffU
#define OS_FLUENT2_DARK_ON_DISABLED 0xff6e6e6eU
#define OS_FLUENT2_DARK_ON_DANGER 0xffff99a4U
#define OS_FLUENT2_DARK_WARNING 0xff4d3e14U
#define OS_FLUENT2_DARK_ON_WARNING 0xffffd966U
#define OS_FLUENT2_DARK_SUCCESS 0xff1e3a1eU
#define OS_FLUENT2_DARK_ON_SUCCESS 0xffa7e3a7U

typedef struct {
    uint32_t canvas;
    uint32_t layer;
    uint32_t card;
    uint32_t control;
    uint32_t control_hover;
    uint32_t control_pressed;
    uint32_t stroke;
    uint32_t stroke_subtle;
    uint32_t text_primary;
    uint32_t text_secondary;
    uint32_t text_tertiary;
    uint32_t brand;
    uint32_t brand_hover;
    uint32_t brand_pressed;
    uint32_t on_brand;
    uint32_t danger;
    uint32_t danger_hover;
    uint32_t selected;
    uint32_t selected_hover;
    uint32_t selected_pressed;
    uint32_t on_selected;
    uint32_t disabled;
    uint32_t on_disabled;
    uint32_t danger_surface;
    uint32_t on_danger;
    uint32_t warning;
    uint32_t on_warning;
    uint32_t success;
    uint32_t on_success;
    uint32_t shadow;
} os_fluent2_palette_t;

static inline os_fluent2_palette_t os_fluent2_palette(int dark) {
    static const os_fluent2_palette_t light_palette = {
        .canvas = OS_FLUENT2_LIGHT_CANVAS,
        .layer = OS_FLUENT2_LIGHT_LAYER,
        .card = OS_FLUENT2_LIGHT_CARD,
        .control = OS_FLUENT2_LIGHT_CONTROL,
        .control_hover = OS_FLUENT2_LIGHT_CONTROL_HOVER,
        .control_pressed = OS_FLUENT2_LIGHT_CONTROL_PRESSED,
        .stroke = OS_FLUENT2_LIGHT_STROKE,
        .stroke_subtle = OS_FLUENT2_LIGHT_STROKE_SUBTLE,
        .text_primary = OS_FLUENT2_LIGHT_TEXT,
        .text_secondary = OS_FLUENT2_LIGHT_TEXT_SECONDARY,
        .text_tertiary = OS_FLUENT2_LIGHT_TEXT_TERTIARY,
        .brand = OS_FLUENT2_LIGHT_BRAND,
        .brand_hover = OS_FLUENT2_LIGHT_BRAND_HOVER,
        .brand_pressed = OS_FLUENT2_LIGHT_BRAND_PRESSED,
        .on_brand = OS_FLUENT2_LIGHT_ON_BRAND,
        .danger = OS_FLUENT2_LIGHT_DANGER,
        .danger_hover = OS_FLUENT2_LIGHT_DANGER_HOVER,
        .selected = OS_FLUENT2_LIGHT_SELECTED,
        .selected_hover = OS_FLUENT2_LIGHT_SELECTED_HOVER,
        .selected_pressed = OS_FLUENT2_LIGHT_SELECTED_PRESSED,
        .on_selected = OS_FLUENT2_LIGHT_ON_SELECTED,
        .disabled = OS_FLUENT2_LIGHT_DISABLED,
        .on_disabled = OS_FLUENT2_LIGHT_ON_DISABLED,
        .danger_surface = OS_FLUENT2_LIGHT_DANGER_SURFACE,
        .on_danger = OS_FLUENT2_LIGHT_ON_DANGER,
        .warning = OS_FLUENT2_LIGHT_WARNING,
        .on_warning = OS_FLUENT2_LIGHT_ON_WARNING,
        .success = OS_FLUENT2_LIGHT_SUCCESS,
        .on_success = OS_FLUENT2_LIGHT_ON_SUCCESS,
        .shadow = OS_FLUENT2_LIGHT_SHADOW,
    };
    static const os_fluent2_palette_t dark_palette = {
        .canvas = OS_FLUENT2_DARK_CANVAS,
        .layer = OS_FLUENT2_DARK_LAYER,
        .card = OS_FLUENT2_DARK_CARD,
        .control = OS_FLUENT2_DARK_CONTROL,
        .control_hover = OS_FLUENT2_DARK_CONTROL_HOVER,
        .control_pressed = OS_FLUENT2_DARK_CONTROL_PRESSED,
        .stroke = OS_FLUENT2_DARK_STROKE,
        .stroke_subtle = OS_FLUENT2_DARK_STROKE_SUBTLE,
        .text_primary = OS_FLUENT2_DARK_TEXT,
        .text_secondary = OS_FLUENT2_DARK_TEXT_SECONDARY,
        .text_tertiary = OS_FLUENT2_DARK_TEXT_TERTIARY,
        .brand = OS_FLUENT2_DARK_BRAND,
        .brand_hover = OS_FLUENT2_DARK_BRAND_HOVER,
        .brand_pressed = OS_FLUENT2_DARK_BRAND_PRESSED,
        .on_brand = OS_FLUENT2_DARK_ON_BRAND,
        .danger = OS_FLUENT2_DARK_DANGER,
        .danger_hover = OS_FLUENT2_DARK_DANGER_HOVER,
        .selected = OS_FLUENT2_DARK_SELECTED,
        .selected_hover = OS_FLUENT2_DARK_SELECTED_HOVER,
        .selected_pressed = OS_FLUENT2_DARK_SELECTED_PRESSED,
        .on_selected = OS_FLUENT2_DARK_ON_SELECTED,
        .disabled = OS_FLUENT2_DARK_DISABLED,
        .on_disabled = OS_FLUENT2_DARK_ON_DISABLED,
        .danger_surface = OS_FLUENT2_DARK_DANGER_SURFACE,
        .on_danger = OS_FLUENT2_DARK_ON_DANGER,
        .warning = OS_FLUENT2_DARK_WARNING,
        .on_warning = OS_FLUENT2_DARK_ON_WARNING,
        .success = OS_FLUENT2_DARK_SUCCESS,
        .on_success = OS_FLUENT2_DARK_ON_SUCCESS,
        .shadow = OS_FLUENT2_DARK_SHADOW,
    };
    return dark ? dark_palette : light_palette;
}

static inline uint32_t os_fluent2_composite(uint32_t foreground,
                                             uint32_t background,
                                             uint32_t alpha) {
    if (alpha > 255U) alpha = 255U;
    uint32_t inverse = 255U - alpha;
    uint32_t result = 0xff000000U;
    for (uint32_t shift = 0; shift <= 16U; shift += 8U) {
        uint32_t channel =
            (((foreground >> shift) & 255U) * alpha +
             ((background >> shift) & 255U) * inverse + 127U) / 255U;
        result |= channel << shift;
    }
    return result;
}

#endif
