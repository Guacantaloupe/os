#ifndef OS_DESKTOP_ACCENT_H
#define OS_DESKTOP_ACCENT_H

#include <stdint.h>
#include "../include/abi/desktop_session.h"
#include "fluent2_tokens.h"

typedef struct {
    uint32_t border;
    uint32_t caption;
    uint32_t selection;
    uint32_t highlight;
} os_desktop_accent_colors_t;

static inline os_desktop_accent_colors_t os_desktop_accent_colors(uint32_t id) {
    static const os_desktop_accent_colors_t colors[OS_DESKTOP_ACCENT_COUNT] = {
        {0xff4d8eb8U, 0xff29465fU, 0xff355d7cU, 0xff74c7f3U},
        {0xff439d91U, 0xff214b48U, 0xff28645dU, 0xff72dbc9U},
        {0xff947fc8U, 0xff41365dU, 0xff594779U, 0xffc3a8ffU},
        {0xffbd9149U, 0xff554322U, 0xff70572cU, 0xffffcf75U},
    };
    return colors[id < OS_DESKTOP_ACCENT_COUNT ? id : OS_DESKTOP_ACCENT_BLUE];
}

/* Fluent 2 app-control ramp.  The compositor's chrome colors above remain
 * separate; app controls use this ramp for brand and selected fills. */
typedef struct {
    uint32_t brand;
    uint32_t brand_hover;
    uint32_t brand_pressed;
    uint32_t selected;
    uint32_t on_brand;
    uint32_t on_selected;
} os_fluent2_accent_ramp_t;

static inline os_fluent2_accent_ramp_t
os_fluent2_accent_ramp(uint32_t accent) {
    static const os_fluent2_accent_ramp_t ramps[OS_DESKTOP_ACCENT_COUNT] = {
        {0xff0f6cbdU, 0xff115ea3U, 0xff0f548cU, 0xff115ea3U,
         0xffffffffU, 0xffffffffU},
        {0xff0e7c7bU, 0xff0b6867U, 0xff0a5857U, 0xff0b6867U,
         0xffffffffU, 0xffffffffU},
        {0xff7a5cc4U, 0xff6b4fb3U, 0xff5c429eU, 0xff6b4fb3U,
         0xffffffffU, 0xffffffffU},
        {0xff9a6700U, 0xff845800U, 0xff6e4900U, 0xff845800U,
         0xffffffffU, 0xffffffffU},
    };
    return ramps[accent < OS_DESKTOP_ACCENT_COUNT
                 ? accent : OS_DESKTOP_ACCENT_BLUE];
}

static inline os_fluent2_palette_t
os_fluent2_palette_accent(int dark, uint32_t accent) {
    os_fluent2_palette_t palette = os_fluent2_palette(dark);
    os_fluent2_accent_ramp_t ramp = os_fluent2_accent_ramp(accent);
    palette.brand = ramp.brand;
    palette.brand_hover = ramp.brand_hover;
    palette.brand_pressed = ramp.brand_pressed;
    palette.selected = ramp.selected;
    palette.selected_hover = ramp.brand_hover;
    palette.selected_pressed = ramp.brand_pressed;
    palette.on_brand = ramp.on_brand;
    palette.on_selected = ramp.on_selected;
    return palette;
}

/* Version 10 stores the accent in bits 16 through 17 of shell_preferences.
 * Older records leave these bits clear and consequently select blue. */
#define OS_DESKTOP_ACCENT_PREF_SHIFT 16U
#define OS_DESKTOP_ACCENT_PREF_MASK (3U << OS_DESKTOP_ACCENT_PREF_SHIFT)

static inline uint32_t os_desktop_accent_from_preferences(uint32_t preferences) {
    return (preferences & OS_DESKTOP_ACCENT_PREF_MASK) >>
           OS_DESKTOP_ACCENT_PREF_SHIFT;
}

#endif
