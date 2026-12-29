#include <math.h>
#include <stdint.h>
#include <stdio.h>

#include "../kernel/user/fluent2_shell.h"

static double srgb_linear(uint32_t component) {
    double value = (double)(component & 255U) / 255.0;
    return value <= 0.04045 ? value / 12.92
                            : pow((value + 0.055) / 1.055, 2.4);
}

static double relative_luminance(uint32_t color) {
    return 0.2126 * srgb_linear(color >> 16) +
           0.7152 * srgb_linear(color >> 8) +
           0.0722 * srgb_linear(color);
}

static double contrast_ratio(uint32_t a, uint32_t b) {
    double la = relative_luminance(a), lb = relative_luminance(b);
    if (la < lb) {
        double swap = la;
        la = lb;
        lb = swap;
    }
    return (la + 0.05) / (lb + 0.05);
}

static int check(int condition, const char *name) {
    if (!condition) {
        fprintf(stderr, "FAILED: %s\n", name);
        return 1;
    }
    return 0;
}

/* Fluent 2 shell style layers are unpremultiplied AARRGGBB.  Composite a
 * material layer over an opaque scene pixel the same way the compositor does. */
static uint32_t shell_surface(uint32_t layer, uint32_t backdrop) {
    return os_fluent2_composite(layer & 0x00ffffffU, backdrop, layer >> 24);
}

static int check_contrast(uint32_t foreground, uint32_t background,
                          double minimum, const char *mode, const char *role) {
    double ratio = contrast_ratio(foreground, background);
    if (ratio + 1e-9 < minimum) {
        fprintf(stderr, "FAILED: %s %s contrast %.2f < %.2f\n",
                mode, role, ratio, minimum);
        return 1;
    }
    return 0;
}

int main(void) {
    int failures = 0;
    os_fluent2_palette_t light_palette = os_fluent2_palette(0);
    os_fluent2_palette_t dark_palette = os_fluent2_palette(1);
    os_fluent2_shell_menu_style_t light =
        os_fluent2_shell_menu_style(0, OS_DESKTOP_ACCENT_BLUE);
    os_fluent2_shell_menu_style_t dark =
        os_fluent2_shell_menu_style(1, OS_DESKTOP_ACCENT_BLUE);

    failures += check(light.border == light_palette.stroke,
                      "light border uses light stroke");
    failures += check(light.tint == OS_FLUENT2_SHELL_LIGHT_TINT,
                      "light Acrylic tint");
    failures += check(light.shadow == OS_FLUENT2_SHELL_LIGHT_SHADOW,
                      "light shadow");
    failures += check(light.text_primary == light_palette.text_primary,
                      "light primary text");
    failures += check(light.text_danger == OS_FLUENT2_LIGHT_DANGER,
                      "light danger text");
    failures += check(light.text_disabled == light_palette.text_tertiary,
                      "light disabled text");

    failures += check(dark.border == dark_palette.stroke,
                      "dark border uses dark stroke");
    failures += check(dark.tint == OS_FLUENT2_SHELL_DARK_TINT,
                      "dark Acrylic tint");
    failures += check(dark.shadow == OS_FLUENT2_SHELL_DARK_SHADOW,
                      "dark shadow");
    failures += check(dark.text_primary == OS_FLUENT2_SHELL_DARK_TEXT,
                      "dark primary text preserved");
    failures += check(dark.text_danger == OS_FLUENT2_SHELL_DARK_DANGER_TEXT,
                      "dark danger text preserved");
    failures += check(dark.text_disabled ==
                          OS_FLUENT2_SHELL_DARK_DISABLED_TEXT,
                      "dark disabled text preserved");

    failures += check((light.tint >> 24) == 0xccU &&
                      (light.shadow >> 24) == 0x55U,
                      "light tint and shadow alpha");
    failures += check((dark.tint >> 24) == 0xccU &&
                      (dark.shadow >> 24) == 0x80U,
                      "dark tint and shadow alpha");
    failures += check(light.tint != dark.tint &&
                      light.border != dark.border &&
                      light.shadow != dark.shadow &&
                      light.text_primary != dark.text_primary,
                      "light and dark shell styles differ");

    /* The Acrylic tint is translucent over the blurred scene, so primary
     * text must remain readable over dark, mid and bright backdrops, not
     * only over the nominal canvas color. */
    static const uint32_t backdrops[] = {
        0xff000000U, 0xff808080U, 0xffffffffU,
    };
    for (int dark_mode = 0; dark_mode < 2; ++dark_mode) {
        const char *mode = dark_mode ? "dark" : "light";
        os_fluent2_shell_menu_style_t style =
            os_fluent2_shell_menu_style(dark_mode, OS_DESKTOP_ACCENT_BLUE);
        for (size_t i = 0; i < sizeof(backdrops) / sizeof(backdrops[0]); ++i) {
            uint32_t surface = shell_surface(style.tint, backdrops[i]);
            failures += check_contrast(style.text_primary, surface, 4.5,
                                       mode, "primary text over scene");
        }
        uint32_t canvas = dark_mode ? OS_FLUENT2_DARK_CANVAS
                                    : OS_FLUENT2_LIGHT_CANVAS;
        uint32_t surface = shell_surface(style.tint, canvas);
        failures += check_contrast(style.text_primary, surface, 4.5,
                                   mode, "primary text on own canvas");
        failures += check_contrast(style.text_danger, surface, 4.5,
                                   mode, "danger text on own canvas");
        failures += check_contrast(style.text_disabled, surface, 3.0,
                                   mode, "disabled text on own canvas");
    }

    /* Hover rows follow the shell accent chrome selection in both modes;
     * white on-selected text must stay readable for every accent and for
     * the out-of-range fallback. */
    for (uint32_t accent = 0; accent <= OS_DESKTOP_ACCENT_COUNT; ++accent) {
        os_desktop_accent_colors_t chrome = os_desktop_accent_colors(accent);
        os_fluent2_accent_ramp_t ramp = os_fluent2_accent_ramp(accent);
        for (int dark_mode = 0; dark_mode < 2; ++dark_mode) {
            os_fluent2_shell_menu_style_t style =
                os_fluent2_shell_menu_style(dark_mode, accent);
            failures += check(style.row_hover == chrome.selection,
                              "hover row uses accent chrome selection");
            failures += check(style.row_hover_text == ramp.on_selected,
                              "hover text uses accent on-selected");
            failures += check_contrast(style.row_hover_text,
                                       style.row_hover, 4.5,
                                       dark_mode ? "dark" : "light",
                                       "hover row");
        }
    }
    os_fluent2_shell_menu_style_t fallback =
        os_fluent2_shell_menu_style(0, 99U);
    failures += check(fallback.row_hover ==
                          os_desktop_accent_colors(OS_DESKTOP_ACCENT_BLUE).selection,
                      "out-of-range accent falls back to blue");

    if (failures) {
        fprintf(stderr, "Fluent 2 shell menu style: %d check(s) FAILED\n",
                failures);
        return 1;
    }
    puts("Fluent 2 shell menu style PASS");
    return 0;
}
