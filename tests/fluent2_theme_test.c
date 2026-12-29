#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/user/desktop_dwm.h"
#include "../kernel/user/desktop_accent.h"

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

static uint32_t luma(uint32_t color) {
    uint32_t red = (color >> 16) & 255U;
    uint32_t green = (color >> 8) & 255U;
    uint32_t blue = color & 255U;
    return (299U * red + 587U * green + 114U * blue) / 1000U;
}

static int check(int condition, const char *name) {
    if (!condition) {
        fprintf(stderr, "PASS FAILED: %s\n", name);
        return 1;
    }
    return 0;
}

int main(void) {
    int failures = 0;
    failures += check(OS_DESKTOP_DWM_COUNT == 4U, "theme count");
    failures += check(OS_DESKTOP_DWM_FLUENT2 == 3U, "fluent2 id");
    failures += check(strcmp(os_desktop_dwm_name(OS_DESKTOP_DWM_FLUENT2),
                             "fluent2") == 0, "fluent2 name");
    failures += check(os_desktop_dwm_from_name("fluent2") ==
                      OS_DESKTOP_DWM_FLUENT2, "fluent2 parse");

    const os_desktop_dwm_style_t *light =
        os_desktop_dwm_style_mode(OS_DESKTOP_DWM_FLUENT2, 0);
    const os_desktop_dwm_style_t *dark =
        os_desktop_dwm_style_mode(OS_DESKTOP_DWM_FLUENT2, 1);
    failures += check(light && light->titlebar_height == 32U &&
                      light->corner_radius == OS_FLUENT2_RADIUS_MEDIUM &&
                      light->use_accent_border && light->mica_backdrop,
                      "fluent2 light chrome");
    failures += check(dark && dark->titlebar_height == 32U &&
                      dark->corner_radius == OS_FLUENT2_RADIUS_MEDIUM &&
                      dark->use_accent_border && dark->mica_backdrop,
                      "fluent2 dark chrome");
    failures += check(OS_FLUENT2_RADIUS_SMALL == 4U &&
                      OS_FLUENT2_RADIUS_MEDIUM == 8U &&
                      OS_FLUENT2_RADIUS_LARGE == 12U, "radii tokens");
    failures += check(OS_FLUENT2_TYPE_CAPTION == 12U &&
                      OS_FLUENT2_TYPE_BODY == 14U &&
                      OS_FLUENT2_TYPE_SUBTITLE == 20U &&
                      OS_FLUENT2_TYPE_TITLE == 28U &&
                      OS_FLUENT2_TYPE_DISPLAY == 40U, "type scale");

    os_fluent2_palette_t light_palette = os_fluent2_palette(0);
    os_fluent2_palette_t dark_palette = os_fluent2_palette(1);
    failures += check(light_palette.canvas != light_palette.text_primary &&
                      luma(light_palette.text_primary) + 120U <
                          luma(light_palette.canvas), "light text contrast");
    failures += check(dark_palette.canvas != dark_palette.text_primary &&
                      luma(dark_palette.text_primary) >
                          luma(dark_palette.canvas) + 120U,
                      "dark text contrast");
    failures += check(light_palette.brand == OS_FLUENT2_LIGHT_BRAND &&
                      dark_palette.brand == OS_FLUENT2_DARK_BRAND &&
                      light_palette.danger == OS_FLUENT2_LIGHT_DANGER &&
                      dark_palette.danger == OS_FLUENT2_DARK_DANGER,
                      "brand and danger tokens");
    failures += check(light_palette.selected == OS_FLUENT2_LIGHT_SELECTED &&
                      dark_palette.selected == OS_FLUENT2_DARK_SELECTED &&
                      light_palette.disabled == OS_FLUENT2_LIGHT_DISABLED &&
                      dark_palette.disabled == OS_FLUENT2_DARK_DISABLED &&
                      light_palette.danger_surface ==
                          OS_FLUENT2_LIGHT_DANGER_SURFACE &&
                      dark_palette.danger_surface ==
                          OS_FLUENT2_DARK_DANGER_SURFACE &&
                      light_palette.warning == OS_FLUENT2_LIGHT_WARNING &&
                      dark_palette.success == OS_FLUENT2_DARK_SUCCESS,
                      "semantic surface tokens");
    failures += check(luma(light_palette.on_selected) + 120U <
                          luma(light_palette.selected) &&
                      luma(dark_palette.on_selected) >
                          luma(dark_palette.selected) + 120U &&
                      luma(light_palette.on_danger) + 80U <
                          luma(light_palette.danger_surface) &&
                      luma(dark_palette.on_danger) >
                          luma(dark_palette.danger_surface) + 40U,
                      "selected and danger contrast");
    failures += check(os_fluent2_composite(0xffffffffU, 0xff000000U, 255U) ==
                          0xffffffffU &&
                      os_fluent2_composite(0xffffffffU, 0xff000000U, 0U) ==
                          0xff000000U, "token alpha composition");

    for (uint32_t accent = 0; accent < OS_DESKTOP_ACCENT_COUNT; ++accent) {
        os_fluent2_accent_ramp_t ramp = os_fluent2_accent_ramp(accent);
        failures += check(ramp.on_brand == 0xffffffffU &&
                              ramp.on_selected == 0xffffffffU,
                          "accent on roles");
        failures += check(contrast_ratio(ramp.on_brand, ramp.brand) >= 4.5 &&
                              contrast_ratio(ramp.on_selected, ramp.selected) >= 4.5,
                          "accent fill text contrast");
        for (int dark = 0; dark < 2; ++dark) {
            os_fluent2_palette_t palette =
                os_fluent2_palette_accent(dark, accent);
            failures += check(palette.brand == ramp.brand &&
                                  palette.brand_hover == ramp.brand_hover &&
                                  palette.brand_pressed == ramp.brand_pressed &&
                                  palette.selected == ramp.selected &&
                                  palette.selected_hover == ramp.brand_hover &&
                                  palette.selected_pressed == ramp.brand_pressed &&
                                  palette.on_brand == ramp.on_brand &&
                                  palette.on_selected == ramp.on_selected,
                              "accent palette roles");
            failures += check(contrast_ratio(ramp.brand, palette.canvas) >= 3.0,
                              "accent brand canvas contrast");
        }
    }
    os_fluent2_accent_ramp_t fallback =
        os_fluent2_accent_ramp(OS_DESKTOP_ACCENT_COUNT + 7U);
    os_fluent2_accent_ramp_t blue =
        os_fluent2_accent_ramp(OS_DESKTOP_ACCENT_BLUE);
    failures += check(fallback.brand == blue.brand &&
                          fallback.selected == blue.selected,
                      "accent out-of-range fallback");

    if (failures) return 1;
    puts("Fluent 2 design tokens and window theme PASS");
    return 0;
}
