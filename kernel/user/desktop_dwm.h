#ifndef OS_DESKTOP_DWM_H
#define OS_DESKTOP_DWM_H

#include <stdint.h>
#include <string.h>

#include "fluent2_tokens.h"

/* The OS ships a small set of DWM-style window treatments.  The values are
 * deliberately kept as explicit palettes instead of relying on a Windows
 * theme service: the compositor can draw them without an ntoskrnl/DWM. */
typedef enum {
    OS_DESKTOP_DWM_WIN11 = 0,
    OS_DESKTOP_DWM_WIN10 = 1,
    OS_DESKTOP_DWM_WIN7 = 2,
    OS_DESKTOP_DWM_FLUENT2 = 3,
    OS_DESKTOP_DWM_COUNT = 4
} os_desktop_dwm_theme_t;

#define OS_DESKTOP_DWM_DEFAULT OS_DESKTOP_DWM_WIN11

typedef struct {
    uint32_t titlebar_height;
    uint32_t corner_radius;
    int caption_gradient;
    int use_accent_border;
    uint32_t caption_active_top;
    uint32_t caption_active_bottom;
    uint32_t caption_inactive_top;
    uint32_t caption_inactive_bottom;
    uint32_t border_active;
    uint32_t border_inactive;
    uint32_t text_active;
    uint32_t text_inactive;
    uint32_t close_hover;
    uint32_t close_pressed;
    uint32_t button_hover;
    uint32_t button_pressed;
    int mica_backdrop;
} os_desktop_dwm_style_t;

static inline const os_desktop_dwm_style_t *os_desktop_dwm_style_mode(uint32_t id, int dark) {
    static const os_desktop_dwm_style_t styles[OS_DESKTOP_DWM_COUNT] = {
        {
            /* Windows 11: light Mica-like caption, top-rounding and a
             * restrained red close button. */
            .titlebar_height = 32U,
            .corner_radius = 8U,
            .caption_gradient = 0,
            .use_accent_border = 0,
            .caption_active_top = 0xe6f3f3f3U,
            .caption_active_bottom = 0xe6f3f3f3U,
            .caption_inactive_top = 0xe6f3f3f3U,
            .caption_inactive_bottom = 0xe6f3f3f3U,
            .border_active = 0xffcfcfcfU,
            .border_inactive = 0xffe2e2e2U,
            .text_active = 0xff1a1a1aU,
            .text_inactive = 0xff6b6b6bU,
            .close_hover = 0xffc42b1cU,
            .close_pressed = 0xffa02a1eU,
            .button_hover = 0xffe5e5e5U,
            .button_pressed = 0xffd9d9d9U,
        },
        {
            /* Windows 10: flat square caption, accent-coloured active edge. */
            .titlebar_height = 32U,
            .corner_radius = 0U,
            .caption_gradient = 0,
            .use_accent_border = 1,
            .caption_active_top = 0xffffffffU,
            .caption_active_bottom = 0xffffffffU,
            .caption_inactive_top = 0xfff0f0f0U,
            .caption_inactive_bottom = 0xfff0f0f0U,
            .border_active = 0xff0078d4U,
            .border_inactive = 0xffccccccU,
            .text_active = 0xff000000U,
            .text_inactive = 0xff6e6e6eU,
            .close_hover = 0xffe81123U,
            .close_pressed = 0xfff1707aU,
            .button_hover = 0xffe5e5e5U,
            .button_pressed = 0xffd9d9d9U,
        },
        {
            /* Windows 7: Aero-style blue gradient glass and square glass
             * border. */
            .titlebar_height = 32U,
            .corner_radius = 0U,
            .caption_gradient = 1,
            .use_accent_border = 0,
            .caption_active_top = 0xffb8d4f0U,
            .caption_active_bottom = 0xff709ed2U,
            .caption_inactive_top = 0xffe0e8f0U,
            .caption_inactive_bottom = 0xffb8c6d6U,
            .border_active = 0xff527aa6U,
            .border_inactive = 0xffb4c1ceU,
            .text_active = 0xff0a1a2fU,
            .text_inactive = 0xff5f6b77U,
            .close_hover = 0xffe81123U,
            .close_pressed = 0xfff1707aU,
            .button_hover = 0x40ffffffU,
            .button_pressed = 0x20ffffffU,
        },
        {
            /* Fluent 2 light: neutral Mica-like caption, 8 px corners and
             * an accent frame for the active window. */
            .titlebar_height = 32U,
            .corner_radius = OS_FLUENT2_RADIUS_MEDIUM,
            .caption_gradient = 0,
            .use_accent_border = 1,
            .caption_active_top = 0xccf3f3f3U,
            .caption_active_bottom = 0xccf3f3f3U,
            .caption_inactive_top = 0xccf3f3f3U,
            .caption_inactive_bottom = 0xccf3f3f3U,
            .border_active = OS_FLUENT2_LIGHT_STROKE,
            .border_inactive = OS_FLUENT2_LIGHT_STROKE_SUBTLE,
            .text_active = OS_FLUENT2_LIGHT_TEXT,
            .text_inactive = 0xff6e6e6eU,
            .close_hover = 0xffc42b1cU,
            .close_pressed = 0xffa02a1eU,
            .button_hover = 0xffe5e5e5U,
            .button_pressed = 0xffd9d9d9U,
            .mica_backdrop = 1,
        },
    };
    static const os_desktop_dwm_style_t dark_styles[OS_DESKTOP_DWM_COUNT] = {
        {
            /* Windows 11 dark: opaque Mica-like dark caption, white text,
             * rounded top corners. */
            .titlebar_height = 32U,
            .corner_radius = 8U,
            .caption_gradient = 0,
            .use_accent_border = 0,
            .caption_active_top = 0xe6202020U,
            .caption_active_bottom = 0xe6202020U,
            .caption_inactive_top = 0xe62a2a2aU,
            .caption_inactive_bottom = 0xe62a2a2aU,
            .border_active = 0xff3a3a3aU,
            .border_inactive = 0xff2f2f2fU,
            .text_active = 0xfff3f3f3U,
            .text_inactive = 0xffa0a0a0U,
            .close_hover = 0xffc42b1cU,
            .close_pressed = 0xffa02a1eU,
            .button_hover = 0xff2e2e2eU,
            .button_pressed = 0xff383838U,
        },
        {
            /* Windows 10 dark: square dark caption with accent edge. */
            .titlebar_height = 32U,
            .corner_radius = 0U,
            .caption_gradient = 0,
            .use_accent_border = 1,
            .caption_active_top = 0xff1f1f1fU,
            .caption_active_bottom = 0xff1f1f1fU,
            .caption_inactive_top = 0xff2a2a2aU,
            .caption_inactive_bottom = 0xff2a2a2aU,
            .border_active = 0xff0078d4U,
            .border_inactive = 0xff3a3a3aU,
            .text_active = 0xffffffffU,
            .text_inactive = 0xffa0a0a0U,
            .close_hover = 0xffe81123U,
            .close_pressed = 0xfff1707aU,
            .button_hover = 0xff343434U,
            .button_pressed = 0xff404040U,
        },
        {
            /* Windows 7 dark: a dim Aero-blue gradient. */
            .titlebar_height = 32U,
            .corner_radius = 0U,
            .caption_gradient = 1,
            .use_accent_border = 0,
            .caption_active_top = 0xff244a6bU,
            .caption_active_bottom = 0xff0f2840U,
            .caption_inactive_top = 0xff3a4a58U,
            .caption_inactive_bottom = 0xff283845U,
            .border_active = 0xff4b6f8fU,
            .border_inactive = 0xff3a4a58U,
            .text_active = 0xffffffffU,
            .text_inactive = 0xffa8b8c8U,
            .close_hover = 0xffe81123U,
            .close_pressed = 0xfff1707aU,
            .button_hover = 0x40ffffffU,
            .button_pressed = 0x20ffffffU,
        },
        {
            /* Fluent 2 dark: neutral Mica-like caption, 8 px corners and
             * an accent frame for the active window. */
            .titlebar_height = 32U,
            .corner_radius = OS_FLUENT2_RADIUS_MEDIUM,
            .caption_gradient = 0,
            .use_accent_border = 1,
            .caption_active_top = 0xcc202020U,
            .caption_active_bottom = 0xcc202020U,
            .caption_inactive_top = 0xcc2a2a2aU,
            .caption_inactive_bottom = 0xcc2a2a2aU,
            .border_active = OS_FLUENT2_DARK_STROKE,
            .border_inactive = OS_FLUENT2_DARK_STROKE_SUBTLE,
            .text_active = OS_FLUENT2_DARK_TEXT,
            .text_inactive = 0xffa0a0a0U,
            .close_hover = 0xffc42b1cU,
            .close_pressed = 0xffa02a1eU,
            .button_hover = 0xff2e2e2eU,
            .button_pressed = 0xff383838U,
            .mica_backdrop = 1,
        },
    };
    const os_desktop_dwm_style_t *table = dark ? dark_styles : styles;
    return &table[id < OS_DESKTOP_DWM_COUNT ? id : OS_DESKTOP_DWM_DEFAULT];
}

static inline const os_desktop_dwm_style_t *os_desktop_dwm_style(uint32_t id) {
    return os_desktop_dwm_style_mode(id, 0);
}

static inline const char *os_desktop_dwm_mode_name(int dark) {
    return dark ? "dark" : "light";
}

static inline int os_desktop_dwm_mode_from_name(const char *name) {
    if (!name) return 0;
    if (name[0] == 'd' || name[0] == 'D' || name[0] == '1') return 1;
    return 0;
}

static inline const char *os_desktop_dwm_name(uint32_t id) {
    switch (id) {
    case OS_DESKTOP_DWM_WIN10: return "win10";
    case OS_DESKTOP_DWM_WIN7: return "win7";
    case OS_DESKTOP_DWM_FLUENT2: return "fluent2";
    default: return "win11";
    }
}

static inline uint32_t os_desktop_dwm_from_name(const char *name) {
    if (!name) return OS_DESKTOP_DWM_DEFAULT;
    if (strncmp(name, "fluent2", 7) == 0) return OS_DESKTOP_DWM_FLUENT2;
    if (strncmp(name, "win10", 5) == 0) return OS_DESKTOP_DWM_WIN10;
    if (strncmp(name, "win7", 4) == 0) return OS_DESKTOP_DWM_WIN7;
    if (strncmp(name, "win11", 5) == 0) return OS_DESKTOP_DWM_WIN11;
    if (strcmp(name, "10") == 0) return OS_DESKTOP_DWM_WIN10;
    if (strcmp(name, "7") == 0) return OS_DESKTOP_DWM_WIN7;
    if (strcmp(name, "11") == 0) return OS_DESKTOP_DWM_WIN11;
    if (strcmp(name, "2") == 0) return OS_DESKTOP_DWM_FLUENT2;
    return OS_DESKTOP_DWM_DEFAULT;
}

#endif
