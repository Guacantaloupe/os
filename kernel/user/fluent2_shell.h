#ifndef OS_FLUENT2_SHELL_H
#define OS_FLUENT2_SHELL_H

#include "desktop_accent.h"
#include "fluent2_tokens.h"

/*
 * Shared appearance for Fluent 2 shell surfaces.
 *
 * The desktop context menu and window actions menu are Acrylic: the
 * compositor blurs a scene snapshot and then composites these
 * unpremultiplied AARRGGBB layers over it.  Their single style resolver keeps
 * both surfaces on the same light/dark and accent contract; light values match
 * the Dock and launcher materials while dark values preserve the existing dark
 * shell menu surface and text roles.  Hover rows follow the shell accent
 * selection in both modes so the menus agree with the Dock and launcher.
 *
 * The task switcher and keyboard interaction hint are opaque shell overlays
 * with fixed square geometry.  Their resolver keeps the legacy dark slate
 * surface and text roles in dark mode, follows the desktop accent for the
 * active row, and selects the Fluent 2 light layer/stroke/text roles in light
 * mode.  Non-Fluent themes keep the legacy fixed colours.  These are not
 * Acrylic panels.
 *
 * The resolvers are pure so the host test can lock the surface tokens,
 * accent-aware rows and contrast without building the compositor.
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

/* Opaque shell overlays.  Dark mode preserves the legacy slate surface and
 * text values used by the previous task switcher and keyboard hint while the
 * selection follows the desktop accent; light mode chooses the Fluent 2 light
 * layer, stroke and text roles.  The shadow value is unpremultiplied AARRGGBB
 * and is composited over the scene, so light mode can use the shared
 * translucent shell shadow while the legacy dark shadow stays opaque. */
#define OS_FLUENT2_SHELL_OVERLAY_DARK_SHADOW 0xff080b10U
#define OS_FLUENT2_SHELL_OVERLAY_DARK_BORDER 0xff718196U
#define OS_FLUENT2_SHELL_OVERLAY_DARK_FILL 0xff1c232dU
#define OS_FLUENT2_SHELL_OVERLAY_DARK_HEADER_TEXT 0xffa9c8dfU
#define OS_FLUENT2_SHELL_OVERLAY_DARK_ITEM_TEXT 0xffd1dbe6U
#define OS_FLUENT2_SHELL_OVERLAY_DARK_MUTED_TEXT 0xff838d99U
#define OS_FLUENT2_SHELL_OVERLAY_DARK_HINT_TEXT 0xffedf4fbU

typedef struct {
    uint32_t shadow;       /* unpremultiplied AARRGGBB, may be translucent */
    uint32_t border;
    uint32_t fill;
    uint32_t header_text;
    uint32_t item_text;
    uint32_t item_muted;
    uint32_t hint_text;
    uint32_t selection;    /* opaque accent selection fill */
    uint32_t selection_text;
} os_fluent2_shell_overlay_style_t;

static inline os_fluent2_shell_overlay_style_t
os_fluent2_shell_overlay_style(int dark, uint32_t accent) {
    os_fluent2_shell_overlay_style_t style;
    style.selection = os_desktop_accent_colors(accent).selection;
    style.selection_text = os_fluent2_accent_ramp(accent).on_selected;
    if (dark) {
        style.shadow = OS_FLUENT2_SHELL_OVERLAY_DARK_SHADOW;
        style.border = OS_FLUENT2_SHELL_OVERLAY_DARK_BORDER;
        style.fill = OS_FLUENT2_SHELL_OVERLAY_DARK_FILL;
        style.header_text = OS_FLUENT2_SHELL_OVERLAY_DARK_HEADER_TEXT;
        style.item_text = OS_FLUENT2_SHELL_OVERLAY_DARK_ITEM_TEXT;
        style.item_muted = OS_FLUENT2_SHELL_OVERLAY_DARK_MUTED_TEXT;
        style.hint_text = OS_FLUENT2_SHELL_OVERLAY_DARK_HINT_TEXT;
    } else {
        style.shadow = OS_FLUENT2_SHELL_LIGHT_SHADOW;
        style.border = OS_FLUENT2_LIGHT_STROKE;
        style.fill = OS_FLUENT2_LIGHT_LAYER;
        style.header_text = OS_FLUENT2_LIGHT_TEXT_SECONDARY;
        style.item_text = OS_FLUENT2_LIGHT_TEXT;
        style.item_muted = OS_FLUENT2_LIGHT_TEXT_TERTIARY;
        style.hint_text = OS_FLUENT2_LIGHT_TEXT;
    }
    return style;
}

#endif
