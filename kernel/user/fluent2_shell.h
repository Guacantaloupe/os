#ifndef OS_FLUENT2_SHELL_H
#define OS_FLUENT2_SHELL_H

#include "desktop_accent.h"
#include "fluent2_tokens.h"

/*
 * Shared appearance for Fluent 2 shell flyout menus (the desktop context
 * menu and the window actions menu).
 *
 * Both menus are Acrylic: the compositor blurs a scene snapshot and then
 * composites these unpremultiplied AARRGGBB layers over it.  A single style
 * resolver keeps the two surfaces on the same light/dark and accent contract.
 * The light values match the Dock and launcher materials; the dark values
 * preserve the existing dark shell menu surface and text roles.  Hover rows
 * follow the shell accent selection in both modes so the menus agree with the
 * Dock and launcher selection.
 *
 * The resolver is pure so the host test can lock the surface tokens,
 * accent-aware hover rows and contrast without building the compositor.
 */

#define OS_FLUENT2_SHELL_LIGHT_TINT 0xccf3f3f3U
#define OS_FLUENT2_SHELL_DARK_TINT 0xcc202020U
#define OS_FLUENT2_SHELL_LIGHT_SHADOW 0x55000000U
#define OS_FLUENT2_SHELL_DARK_SHADOW 0x80000000U

/* Existing dark shell menu text roles.  The light variants use the Fluent 2
 * light palette roles directly. */
#define OS_FLUENT2_SHELL_DARK_TEXT 0xffedf4fbU
#define OS_FLUENT2_SHELL_DARK_DANGER_TEXT 0xffffc6c6U
#define OS_FLUENT2_SHELL_DARK_DISABLED_TEXT 0xff7f8b98U

typedef struct {
    uint32_t shadow;       /* unpremultiplied AARRGGBB */
    uint32_t tint;         /* unpremultiplied AARRGGBB Acrylic tint */
    uint32_t border;
    uint32_t text_primary;
    uint32_t text_danger;
    uint32_t text_disabled;
    uint32_t row_hover;    /* opaque accent selection fill */
    uint32_t row_hover_text;
} os_fluent2_shell_menu_style_t;

static inline os_fluent2_shell_menu_style_t
os_fluent2_shell_menu_style(int dark, uint32_t accent) {
    os_fluent2_shell_menu_style_t style;
    style.row_hover = os_desktop_accent_colors(accent).selection;
    style.row_hover_text = os_fluent2_accent_ramp(accent).on_selected;
    if (dark) {
        style.shadow = OS_FLUENT2_SHELL_DARK_SHADOW;
        style.tint = OS_FLUENT2_SHELL_DARK_TINT;
        style.border = OS_FLUENT2_DARK_STROKE;
        style.text_primary = OS_FLUENT2_SHELL_DARK_TEXT;
        style.text_danger = OS_FLUENT2_SHELL_DARK_DANGER_TEXT;
        style.text_disabled = OS_FLUENT2_SHELL_DARK_DISABLED_TEXT;
    } else {
        style.shadow = OS_FLUENT2_SHELL_LIGHT_SHADOW;
        style.tint = OS_FLUENT2_SHELL_LIGHT_TINT;
        style.border = OS_FLUENT2_LIGHT_STROKE;
        style.text_primary = OS_FLUENT2_LIGHT_TEXT;
        style.text_danger = OS_FLUENT2_LIGHT_DANGER;
        style.text_disabled = OS_FLUENT2_LIGHT_TEXT_TERTIARY;
    }
    return style;
}

#endif
