#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "../kernel/user/fluent2_controls.h"

enum {
    TEST_WIDTH = 160,
    TEST_HEIGHT = 96,
    TEST_GUARD = 8
};

static uint32_t g_pixels[(size_t)TEST_WIDTH * TEST_HEIGHT + TEST_GUARD];

static int check(int condition, const char *name) {
    if (!condition) {
        fprintf(stderr, "FAILED: %s\n", name);
        return 1;
    }
    return 0;
}

static uint32_t pixel_at(const os_fluent2_canvas_t *canvas, uint32_t x,
                         uint32_t y) {
    return canvas->pixels[(size_t)y * canvas->width + x];
}

static int expect_pixel(const os_fluent2_canvas_t *canvas, uint32_t x,
                        uint32_t y, uint32_t expected, const char *name) {
    uint32_t actual = pixel_at(canvas, x, y);
    if (actual == expected) return 0;
    fprintf(stderr, "FAILED: %s: pixel (%u,%u) = 0x%08x, expected 0x%08x\n",
            name, x, y, actual, expected);
    return 1;
}

static os_fluent2_canvas_t clear_canvas(uint32_t background) {
    size_t count = (size_t)TEST_WIDTH * TEST_HEIGHT;
    for (size_t i = 0; i < count; ++i) g_pixels[i] = background;
    for (size_t i = count; i < count + TEST_GUARD; ++i)
        g_pixels[i] = 0xdeadbeefU;
    os_fluent2_canvas_t canvas = {g_pixels, TEST_WIDTH, TEST_HEIGHT};
    return canvas;
}

static int region_has_color(const os_fluent2_canvas_t *canvas, uint32_t x0,
                            uint32_t y0, uint32_t x1, uint32_t y1,
                            uint32_t color) {
    for (uint32_t y = y0; y < y1 && y < canvas->height; ++y)
        for (uint32_t x = x0; x < x1 && x < canvas->width; ++x)
            if (pixel_at(canvas, x, y) == color) return 1;
    return 0;
}

static int region_has_color_other_than(const os_fluent2_canvas_t *canvas,
                                       uint32_t x0, uint32_t y0, uint32_t x1,
                                       uint32_t y1, uint32_t color) {
    for (uint32_t y = y0; y < y1 && y < canvas->height; ++y)
        for (uint32_t x = x0; x < x1 && x < canvas->width; ++x)
            if (pixel_at(canvas, x, y) != color) return 1;
    return 0;
}

static int expect_canvas_guard(const char *name) {
    size_t count = (size_t)TEST_WIDTH * TEST_HEIGHT;
    for (size_t i = count; i < count + TEST_GUARD; ++i) {
        if (g_pixels[i] != 0xdeadbeefU) {
            fprintf(stderr, "FAILED: %s: pixel guard at %zu was overwritten\n",
                    name, i);
            return 1;
        }
    }
    return 0;
}

static int test_primitives(const os_fluent2_palette_t *palette) {
    int failures = 0;
    uint32_t background = palette->canvas;
    uint32_t color = palette->brand;

    {
        uint32_t buffer[8 * 4 + 4];
        for (size_t i = 0; i < 32; ++i) buffer[i] = 0xff102030U;
        for (size_t i = 32; i < 36; ++i) buffer[i] = 0xdeadbeefU;
        os_fluent2_canvas_t canvas = {buffer, 8, 4};

        os_fluent2_fill_rect(&canvas, -2, -1, 5, 3, color);
        failures += expect_pixel(&canvas, 0, 0, color,
                                 "clipped fill covers (0,0)");
        failures += expect_pixel(&canvas, 2, 1, color,
                                 "clipped fill covers (2,1)");
        failures += expect_pixel(&canvas, 3, 0, 0xff102030U,
                                 "fill stops at its right edge");
        failures += expect_pixel(&canvas, 0, 2, 0xff102030U,
                                 "fill stops at its bottom edge");
        os_fluent2_fill_rect(&canvas, 6, 2, 10, 10, 0xff00ff00U);
        failures += expect_pixel(&canvas, 6, 2, 0xff00ff00U,
                                 "fill clipped at bottom-right");
        failures += expect_pixel(&canvas, 7, 3, 0xff00ff00U,
                                 "fill clipped at bottom-right corner");
        failures += expect_pixel(&canvas, 5, 2, 0xff102030U,
                                 "fill does not touch its left neighbour");
        failures += expect_pixel(&canvas, 6, 1, 0xff102030U,
                                 "fill does not touch its top neighbour");
        os_fluent2_blend_pixel(&canvas, -1, 0, color, 255U);
        os_fluent2_blend_pixel(&canvas, 8, 0, color, 255U);
        os_fluent2_blend_pixel(&canvas, 0, -1, color, 255U);
        os_fluent2_blend_pixel(&canvas, 0, 4, color, 255U);
        os_fluent2_fill_rect(&canvas, 0, 0, 0, 0, color);
        int guard = 1;
        for (size_t i = 32; i < 36; ++i)
            if (buffer[i] != 0xdeadbeefU) guard = 0;
        failures += check(guard, "primitive drawing keeps the buffer guard");
    }

    os_fluent2_canvas_t canvas = clear_canvas(background);
    os_fluent2_fill_round_rect(&canvas, 4, 4, 20, 20, OS_FLUENT2_RADIUS_SMALL,
                               color);
    failures += expect_pixel(&canvas, 14, 14, color, "round rect centre");
    failures += expect_pixel(&canvas, 8, 4, color,
                             "round rect straight top edge");
    failures += expect_pixel(&canvas, 4, 4, background,
                             "round rect corner is clipped");
    failures += expect_pixel(&canvas, 23, 23, background,
                             "round rect far corner is clipped");
    failures += expect_pixel(&canvas, 3, 10, background,
                             "round rect left bound");
    failures += expect_pixel(&canvas, 24, 10, background,
                             "round rect right bound");
    failures += expect_pixel(
        &canvas, 4, 5, os_fluent2_composite(color, background, 47U),
        "round rect antialiased corner pixel (3/16 coverage)");
    failures += expect_canvas_guard("round rect fill");

    canvas = clear_canvas(background);
    os_fluent2_fill_round_rect(&canvas, 10, 10, 40, 8, 100U, color);
    failures += expect_pixel(&canvas, 30, 14, color,
                             "oversized radius keeps the pill centre filled");
    failures += expect_pixel(&canvas, 10, 10, background,
                             "oversized radius still clips the pill corner");
    failures += expect_pixel(&canvas, 10, 14, color,
                             "pill reaches its left cap centre");
    failures += expect_canvas_guard("pill");

    canvas = clear_canvas(background);
    os_fluent2_stroke_round_rect(&canvas, 4, 4, 20, 20,
                                 OS_FLUENT2_RADIUS_SMALL, 1U, color);
    failures += expect_pixel(&canvas, 14, 4, color, "round stroke top edge");
    failures += expect_pixel(&canvas, 4, 14, color, "round stroke left edge");
    failures += expect_pixel(&canvas, 14, 5, background,
                             "round stroke inner edge");
    failures += expect_pixel(&canvas, 14, 14, background,
                             "round stroke centre stays empty");
    failures += expect_pixel(&canvas, 4, 4, background,
                             "round stroke corner stays empty");
    failures += expect_pixel(
        &canvas, 5, 5, os_fluent2_composite(color, background, 239U),
        "round stroke antialiased corner pixel (15/16 coverage)");
    failures += expect_canvas_guard("round rect stroke");

    canvas = clear_canvas(background);
    os_fluent2_fill_circle(&canvas, 4, 4, 12, color);
    failures += expect_pixel(&canvas, 10, 10, color, "circle centre");
    failures += expect_pixel(&canvas, 15, 10, color, "circle right interior");
    failures += expect_pixel(&canvas, 10, 4, color, "circle top interior");
    failures += expect_pixel(&canvas, 4, 4, background,
                             "circle bounding-box corner is empty");
    failures += expect_pixel(
        &canvas, 7, 4, os_fluent2_composite(color, background, 111U),
        "circle antialiased edge pixel (7/16 coverage)");
    failures += expect_canvas_guard("circle");

    canvas = clear_canvas(0xff000000U);
    os_fluent2_blend_pixel(&canvas, 1, 1, 0xffffffffU, 255U);
    failures += expect_pixel(&canvas, 1, 1, 0xffffffffU,
                             "opaque coverage replaces the pixel");
    os_fluent2_fill_rect(&canvas, 2, 2, 1, 1, 0x80000000U);
    failures += expect_pixel(
        &canvas, 2, 2, os_fluent2_composite(0x80000000U, 0xff000000U, 0x80U),
        "colour alpha blends over the destination");
    failures += expect_canvas_guard("alpha blend");

    canvas = clear_canvas(background);
    os_fluent2_draw_line(&canvas, 10, 20, 40, 20, 2U, color);
    failures += expect_pixel(&canvas, 25, 20, color, "line centre row");
    failures += expect_pixel(
        &canvas, 25, 19, os_fluent2_composite(color, background, 127U),
        "line antialiased lower edge (8/16 coverage)");
    failures += expect_pixel(
        &canvas, 25, 21, os_fluent2_composite(color, background, 127U),
        "line antialiased upper edge (8/16 coverage)");
    failures += expect_pixel(&canvas, 25, 18, background,
                             "line does not bleed above its band");
    failures += expect_pixel(&canvas, 25, 22, background,
                             "line does not bleed below its band");
    failures += expect_pixel(&canvas, 8, 20, background,
                             "line round cap does not extend past its radius");
    failures += expect_pixel(&canvas, 40, 20, color,
                             "line round cap covers its endpoint");
    failures += expect_canvas_guard("line");

    return failures;
}

static int test_button(const os_fluent2_palette_t *palette,
                       const os_fluent2_palette_t *dark) {
    int failures = 0;
    uint32_t background = palette->canvas;

    os_fluent2_canvas_t canvas = clear_canvas(background);
    os_fluent2_button(&canvas, palette, 20, 20, 80, 32,
                      OS_FLUENT2_BUTTON_REST, 0U);
    failures += expect_pixel(&canvas, 60, 36, palette->control,
                             "button rest fill");
    failures += expect_pixel(&canvas, 60, 20, palette->stroke,
                             "button rest top border");
    failures += expect_pixel(&canvas, 60, 51, palette->stroke,
                             "button rest bottom border");
    failures += expect_pixel(&canvas, 24, 20, palette->stroke,
                             "button straight top border");
    failures += expect_pixel(&canvas, 20, 20, background,
                             "button rounded corner is clipped");
    failures += expect_pixel(&canvas, 60, 52, background,
                             "button does not bleed below its bounds");
    failures += expect_canvas_guard("button rest");

    canvas = clear_canvas(background);
    os_fluent2_button(&canvas, palette, 20, 20, 80, 32,
                      OS_FLUENT2_BUTTON_HOVER, 0U);
    failures += expect_pixel(&canvas, 60, 36, palette->control_hover,
                             "button hover fill");
    failures += expect_pixel(&canvas, 60, 20, palette->stroke,
                             "button hover border");

    canvas = clear_canvas(background);
    os_fluent2_button(&canvas, palette, 20, 20, 80, 32,
                      OS_FLUENT2_BUTTON_PRESSED, 0U);
    failures += expect_pixel(&canvas, 60, 36, palette->control_pressed,
                             "button pressed fill");

    canvas = clear_canvas(background);
    os_fluent2_button(&canvas, palette, 20, 20, 80, 32,
                      OS_FLUENT2_BUTTON_DISABLED, 0U);
    failures += expect_pixel(&canvas, 60, 36, palette->control,
                             "button disabled fill");
    failures += expect_pixel(&canvas, 60, 20, palette->stroke_subtle,
                             "button disabled border");

    canvas = clear_canvas(background);
    os_fluent2_button(&canvas, palette, 20, 20, 80, 32,
                      OS_FLUENT2_BUTTON_REST, OS_FLUENT2_BUTTON_ACCENT);
    failures += expect_pixel(&canvas, 60, 36, palette->brand,
                             "accent button rest fill");
    failures += expect_pixel(&canvas, 60, 20, palette->brand,
                             "accent button rest border");

    canvas = clear_canvas(background);
    os_fluent2_button(&canvas, palette, 20, 20, 80, 32,
                      OS_FLUENT2_BUTTON_HOVER, OS_FLUENT2_BUTTON_ACCENT);
    failures += expect_pixel(&canvas, 60, 36, palette->brand_hover,
                             "accent button hover fill");

    canvas = clear_canvas(background);
    os_fluent2_button(&canvas, palette, 20, 20, 80, 32,
                      OS_FLUENT2_BUTTON_PRESSED, OS_FLUENT2_BUTTON_ACCENT);
    failures += expect_pixel(&canvas, 60, 36, palette->brand_pressed,
                             "accent button pressed fill");

    canvas = clear_canvas(background);
    os_fluent2_button(&canvas, palette, 20, 20, 80, 32,
                      OS_FLUENT2_BUTTON_DISABLED, OS_FLUENT2_BUTTON_ACCENT);
    failures += expect_pixel(&canvas, 60, 36, palette->stroke,
                             "accent button disabled fill");
    failures += expect_pixel(&canvas, 60, 20, palette->stroke,
                             "accent button disabled border");
    failures += expect_canvas_guard("accent button states");

    os_fluent2_button_style_t style =
        os_fluent2_button_style(palette, OS_FLUENT2_BUTTON_REST, 0U);
    failures += check(style.fill == palette->control &&
                          style.border == palette->stroke &&
                          style.text == palette->text_primary,
                      "button style rest");
    style = os_fluent2_button_style(palette, OS_FLUENT2_BUTTON_HOVER, 0U);
    failures += check(style.fill == palette->control_hover &&
                          style.border == palette->stroke &&
                          style.text == palette->text_primary,
                      "button style hover");
    style = os_fluent2_button_style(palette, OS_FLUENT2_BUTTON_PRESSED, 0U);
    failures += check(style.fill == palette->control_pressed &&
                          style.text == palette->text_primary,
                      "button style pressed");
    style = os_fluent2_button_style(palette, OS_FLUENT2_BUTTON_DISABLED, 0U);
    failures += check(style.fill == palette->control &&
                          style.border == palette->stroke_subtle &&
                          style.text == palette->text_tertiary,
                      "button style disabled");
    style = os_fluent2_button_style(palette, OS_FLUENT2_BUTTON_REST,
                                    OS_FLUENT2_BUTTON_ACCENT);
    failures += check(style.fill == palette->brand &&
                          style.border == palette->brand &&
                          style.text == palette->on_brand,
                      "button style accent rest");
    style = os_fluent2_button_style(
        palette, OS_FLUENT2_BUTTON_HOVER,
        OS_FLUENT2_BUTTON_ACCENT | OS_FLUENT2_BUTTON_FOCUS);
    failures += check(style.fill == palette->brand_hover &&
                          style.border == palette->brand_hover &&
                          style.text == palette->on_brand,
                      "button style accent hover with focus flag");
    style = os_fluent2_button_style(palette, OS_FLUENT2_BUTTON_DISABLED,
                                    OS_FLUENT2_BUTTON_ACCENT);
    failures += check(style.fill == palette->stroke &&
                          style.border == palette->stroke &&
                          style.text == palette->text_tertiary,
                      "button style accent disabled");
    style = os_fluent2_button_style(dark, OS_FLUENT2_BUTTON_REST,
                                    OS_FLUENT2_BUTTON_ACCENT);
    failures += check(style.fill == dark->brand &&
                          style.text == dark->on_brand,
                      "button style uses the dark palette tokens");
    style = os_fluent2_button_style(NULL, OS_FLUENT2_BUTTON_REST, 0U);
    failures += check(style.fill == 0U && style.border == 0U &&
                          style.text == 0U,
                      "button style tolerates a null palette");

    canvas = clear_canvas(background);
    os_fluent2_button(&canvas, palette, 30, 30, 80, 32,
                      OS_FLUENT2_BUTTON_REST, OS_FLUENT2_BUTTON_FOCUS);
    failures += expect_pixel(&canvas, 70, 26, palette->brand,
                             "focus ring outer top row");
    failures += expect_pixel(&canvas, 70, 27, palette->brand,
                             "focus ring inner top row");
    failures += expect_pixel(&canvas, 70, 28, background,
                             "focus ring top gap row 1");
    failures += expect_pixel(&canvas, 70, 29, background,
                             "focus ring top gap row 2");
    failures += expect_pixel(&canvas, 70, 30, palette->stroke,
                             "button border sits below the focus gap");
    failures += expect_pixel(&canvas, 26, 46, palette->brand,
                             "focus ring outer left column");
    failures += expect_pixel(&canvas, 27, 46, palette->brand,
                             "focus ring inner left column");
    failures += expect_pixel(&canvas, 28, 46, background,
                             "focus ring left gap 1");
    failures += expect_pixel(&canvas, 29, 46, background,
                             "focus ring left gap 2");
    failures += expect_pixel(&canvas, 30, 46, palette->stroke,
                             "button border sits right of the focus gap");
    failures += expect_pixel(&canvas, 26, 26, background,
                             "focus ring outer corner is clipped");
    failures += expect_canvas_guard("focus ring button");

    canvas = clear_canvas(background);
    os_fluent2_button(&canvas, palette, 30, 30, 80, 32,
                      OS_FLUENT2_BUTTON_DISABLED, OS_FLUENT2_BUTTON_FOCUS);
    failures += expect_pixel(&canvas, 70, 26, background,
                             "disabled button suppresses the focus ring");
    failures += expect_pixel(&canvas, 70, 30, palette->stroke_subtle,
                             "disabled button still draws its border");

    canvas = clear_canvas(background);
    os_fluent2_button(&canvas, palette, 30, 30, 80, 32,
                      OS_FLUENT2_BUTTON_REST, 0U);
    failures += expect_pixel(&canvas, 70, 26, background,
                             "button without the focus flag has no ring");
    failures += expect_canvas_guard("button focus suppression");

    canvas = clear_canvas(background);
    os_fluent2_focus_ring(&canvas, palette, 30, 30, 80, 32,
                          OS_FLUENT2_RADIUS_SMALL);
    failures += expect_pixel(&canvas, 70, 26, palette->brand,
                             "standalone focus ring top row");
    failures += expect_pixel(&canvas, 70, 27, palette->brand,
                             "standalone focus ring second row");
    failures += expect_pixel(&canvas, 70, 30, background,
                             "standalone focus ring leaves the interior alone");
    failures += expect_canvas_guard("standalone focus ring");

    canvas = clear_canvas(dark->canvas);
    os_fluent2_button(&canvas, dark, 20, 20, 80, 32,
                      OS_FLUENT2_BUTTON_REST, 0U);
    failures += expect_pixel(&canvas, 60, 36, dark->control,
                             "dark button rest fill");
    failures += expect_pixel(&canvas, 60, 20, dark->stroke,
                             "dark button rest border");
    canvas = clear_canvas(dark->canvas);
    os_fluent2_button(&canvas, dark, 20, 20, 80, 32,
                      OS_FLUENT2_BUTTON_REST, OS_FLUENT2_BUTTON_ACCENT);
    failures += expect_pixel(&canvas, 60, 36, dark->brand,
                             "dark accent button fill");
    failures += expect_canvas_guard("dark button");

    return failures;
}

static int test_toggle(const os_fluent2_palette_t *palette,
                       const os_fluent2_palette_t *dark) {
    int failures = 0;
    uint32_t background = palette->canvas;

    os_fluent2_canvas_t canvas = clear_canvas(background);
    os_fluent2_toggle(&canvas, palette, 10, 10, OS_FLUENT2_TOGGLE_WIDTH,
                      OS_FLUENT2_TOGGLE_HEIGHT, 0, 0);
    failures += expect_pixel(&canvas, 20, 20, palette->text_primary,
                             "toggle off thumb");
    failures += expect_pixel(&canvas, 40, 20, palette->control,
                             "toggle off track fill");
    failures += expect_pixel(&canvas, 30, 10, palette->text_tertiary,
                             "toggle off track outline");
    failures += expect_pixel(&canvas, 30, 11, palette->control,
                             "toggle off interior below the outline");
    failures += expect_pixel(&canvas, 10, 10, background,
                             "toggle pill corner is clipped");
    failures += expect_pixel(&canvas, 30, 30, background,
                             "toggle does not bleed below its bounds");
    failures += expect_canvas_guard("toggle off");

    canvas = clear_canvas(background);
    os_fluent2_toggle(&canvas, palette, 10, 10, OS_FLUENT2_TOGGLE_WIDTH,
                      OS_FLUENT2_TOGGLE_HEIGHT, 1, 0);
    failures += expect_pixel(&canvas, 40, 20, palette->on_brand,
                             "toggle on thumb");
    failures += expect_pixel(&canvas, 30, 20, palette->brand,
                             "toggle on track fill");
    failures += expect_pixel(&canvas, 20, 20, palette->brand,
                             "toggle on clears the off thumb position");
    failures += expect_pixel(&canvas, 50, 20, background,
                             "toggle on is clipped at its right bound");
    failures += expect_pixel(&canvas, 48, 10, background,
                             "toggle pill top-right corner is clipped");
    failures += expect_canvas_guard("toggle on");

    canvas = clear_canvas(background);
    os_fluent2_toggle(&canvas, palette, 10, 10, 40, 20, 0, 1);
    failures += expect_pixel(&canvas, 20, 20, palette->text_tertiary,
                             "disabled off thumb");
    failures += expect_pixel(&canvas, 40, 20, palette->control,
                             "disabled off track fill");
    failures += expect_pixel(&canvas, 30, 10, palette->stroke,
                             "disabled off track outline");

    canvas = clear_canvas(background);
    os_fluent2_toggle(&canvas, palette, 10, 10, 40, 20, 1, 1);
    failures += expect_pixel(&canvas, 30, 20, palette->stroke,
                             "disabled on track fill");
    failures += expect_pixel(&canvas, 40, 20, palette->on_brand,
                             "disabled on thumb");
    failures += expect_canvas_guard("disabled toggle");

    canvas = clear_canvas(dark->canvas);
    os_fluent2_toggle(&canvas, dark, 10, 10, 40, 20, 0, 0);
    failures += expect_pixel(&canvas, 20, 20, dark->text_primary,
                             "dark toggle off thumb");
    failures += expect_pixel(&canvas, 40, 20, dark->control,
                             "dark toggle off track fill");
    failures += expect_pixel(&canvas, 30, 10, dark->text_tertiary,
                             "dark toggle off track outline");
    failures += expect_canvas_guard("dark toggle");

    return failures;
}

static int test_slider(const os_fluent2_palette_t *palette) {
    int failures = 0;
    uint32_t background = palette->canvas;

    os_fluent2_canvas_t canvas = clear_canvas(background);
    os_fluent2_slider(&canvas, palette, 10, 10, 100, 32, 50, 100, 0);
    failures += expect_pixel(&canvas, 15, 26, palette->brand,
                             "slider filled track");
    failures += expect_pixel(&canvas, 40, 26, palette->brand,
                             "slider filled track reaches the thumb");
    failures += expect_pixel(&canvas, 80, 26, palette->stroke,
                             "slider unfilled track");
    failures += expect_pixel(&canvas, 60, 26, palette->brand,
                             "slider thumb dot at the midpoint");
    failures += expect_pixel(&canvas, 55, 26, palette->brand,
                             "slider thumb dot edge");
    failures += expect_pixel(&canvas, 54, 26, palette->control,
                             "slider thumb interior outside the dot");
    failures += expect_pixel(&canvas, 50, 26, palette->stroke,
                             "slider thumb outline");
    failures += expect_pixel(&canvas, 60, 16, palette->stroke,
                             "slider thumb top outline");
    failures += expect_pixel(&canvas, 60, 17, palette->control,
                             "slider thumb top interior");
    failures += expect_pixel(&canvas, 60, 46, background,
                             "slider does not bleed below the thumb");
    failures += expect_canvas_guard("slider midpoint");

    canvas = clear_canvas(background);
    os_fluent2_slider(&canvas, palette, 10, 10, 100, 32, 0, 100, 0);
    failures += expect_pixel(&canvas, 20, 26, palette->brand,
                             "slider minimum puts the thumb at the left cap");
    failures += expect_pixel(&canvas, 40, 26, palette->stroke,
                             "slider minimum leaves the rest unfilled");

    canvas = clear_canvas(background);
    os_fluent2_slider(&canvas, palette, 10, 10, 100, 32, 100, 100, 0);
    failures += expect_pixel(&canvas, 85, 26, palette->brand,
                             "slider maximum fills the track");
    failures += expect_pixel(&canvas, 100, 26, palette->brand,
                             "slider maximum puts the thumb at the right cap");
    failures += expect_canvas_guard("slider endpoints");

    canvas = clear_canvas(background);
    os_fluent2_slider(&canvas, palette, 10, 10, 100, 32, 50, 100, 1);
    failures += expect_pixel(&canvas, 40, 26, palette->stroke,
                             "disabled slider filled track");
    failures += expect_pixel(&canvas, 80, 26, palette->stroke_subtle,
                             "disabled slider unfilled track");
    failures += expect_pixel(&canvas, 60, 26, palette->stroke,
                             "disabled slider thumb dot");
    failures += expect_pixel(&canvas, 52, 26, palette->control,
                             "disabled slider thumb interior");
    failures += expect_canvas_guard("disabled slider");

    return failures;
}

static int test_checkbox(const os_fluent2_palette_t *palette,
                         const os_fluent2_palette_t *dark) {
    int failures = 0;
    uint32_t background = palette->canvas;

    os_fluent2_canvas_t canvas = clear_canvas(background);
    os_fluent2_checkbox(&canvas, palette, 10, 10,
                        OS_FLUENT2_CHECKBOX_SIZE,
                        OS_FLUENT2_CHECK_UNCHECKED, 0);
    failures += expect_pixel(&canvas, 20, 20, palette->control,
                             "checkbox unchecked fill");
    failures += expect_pixel(&canvas, 20, 10, palette->text_tertiary,
                             "checkbox unchecked top outline");
    failures += expect_pixel(&canvas, 10, 20, palette->text_tertiary,
                             "checkbox unchecked left outline");
    failures += expect_pixel(&canvas, 20, 29, palette->text_tertiary,
                             "checkbox unchecked bottom outline");
    failures += expect_pixel(&canvas, 10, 10, background,
                             "checkbox rounded corner is clipped");
    failures += expect_pixel(&canvas, 29, 29, background,
                             "checkbox far rounded corner is clipped");
    failures += expect_pixel(&canvas, 30, 20, background,
                             "checkbox does not bleed past its right bound");
    failures += expect_canvas_guard("checkbox unchecked");

    canvas = clear_canvas(background);
    os_fluent2_checkbox(&canvas, palette, 10, 10, OS_FLUENT2_CHECKBOX_SIZE,
                        OS_FLUENT2_CHECK_CHECKED, 0);
    failures += expect_pixel(&canvas, 18, 18, palette->brand,
                             "checked checkbox fill");
    failures += expect_pixel(&canvas, 15, 20, palette->on_brand,
                             "checked checkbox mark start");
    failures += expect_pixel(&canvas, 18, 23, palette->on_brand,
                             "checked checkbox mark elbow");
    failures += expect_pixel(&canvas, 24, 16, palette->on_brand,
                             "checked checkbox mark end");
    failures += expect_pixel(&canvas, 20, 10, palette->brand,
                             "checked checkbox outline uses the brand colour");
    failures += expect_canvas_guard("checkbox checked");

    canvas = clear_canvas(background);
    os_fluent2_checkbox(&canvas, palette, 10, 10, OS_FLUENT2_CHECKBOX_SIZE,
                        OS_FLUENT2_CHECK_MIXED, 0);
    failures += expect_pixel(&canvas, 20, 20, palette->on_brand,
                             "mixed checkbox dash");
    failures += expect_pixel(&canvas, 20, 14, palette->brand,
                             "mixed checkbox has no check above the dash");
    failures += expect_pixel(&canvas, 18, 23, palette->brand,
                             "mixed checkbox has no elbow below the dash");
    failures += expect_canvas_guard("checkbox mixed");

    canvas = clear_canvas(background);
    os_fluent2_checkbox(&canvas, palette, 10, 10, OS_FLUENT2_CHECKBOX_SIZE,
                        OS_FLUENT2_CHECK_CHECKED, 1);
    failures += expect_pixel(&canvas, 18, 18, palette->stroke,
                             "disabled checked checkbox fill");
    failures += expect_pixel(&canvas, 18, 23, palette->text_tertiary,
                             "disabled checked checkbox mark");
    failures += expect_pixel(&canvas, 20, 10, palette->stroke,
                             "disabled checked checkbox outline");

    canvas = clear_canvas(background);
    os_fluent2_checkbox(&canvas, palette, 10, 10, OS_FLUENT2_CHECKBOX_SIZE,
                        OS_FLUENT2_CHECK_UNCHECKED, 1);
    failures += expect_pixel(&canvas, 20, 10, palette->stroke_subtle,
                             "disabled unchecked checkbox outline");
    failures += expect_pixel(&canvas, 20, 20, palette->control,
                             "disabled unchecked checkbox fill");
    failures += expect_canvas_guard("disabled checkbox");

    canvas = clear_canvas(dark->canvas);
    os_fluent2_checkbox(&canvas, dark, 10, 10, OS_FLUENT2_CHECKBOX_SIZE,
                        OS_FLUENT2_CHECK_CHECKED, 0);
    failures += expect_pixel(&canvas, 18, 18, dark->brand,
                             "dark checked checkbox fill");
    failures += expect_pixel(&canvas, 18, 23, dark->on_brand,
                             "dark checked checkbox mark");
    failures += expect_canvas_guard("dark checkbox");

    return failures;
}

static int test_radio(const os_fluent2_palette_t *palette) {
    int failures = 0;
    uint32_t background = palette->canvas;

    os_fluent2_canvas_t canvas = clear_canvas(background);
    os_fluent2_radio(&canvas, palette, 10, 10, OS_FLUENT2_RADIO_SIZE, 0, 0);
    failures += expect_pixel(&canvas, 10, 20, palette->text_tertiary,
                             "radio outline left");
    failures += expect_pixel(&canvas, 29, 20, palette->text_tertiary,
                             "radio outline right");
    failures += expect_pixel(&canvas, 20, 29, palette->text_tertiary,
                             "radio outline bottom");
    failures += expect_pixel(&canvas, 20, 20, palette->control,
                             "radio unselected centre");
    failures += expect_pixel(&canvas, 10, 10, background,
                             "radio bounding-box corner is empty");
    failures += expect_pixel(&canvas, 20, 30, background,
                             "radio does not bleed below its bounds");
    failures += expect_canvas_guard("radio unselected");

    canvas = clear_canvas(background);
    os_fluent2_radio(&canvas, palette, 10, 10, OS_FLUENT2_RADIO_SIZE, 1, 0);
    failures += expect_pixel(&canvas, 10, 20, palette->brand,
                             "selected radio outline");
    failures += expect_pixel(&canvas, 11, 20, palette->control,
                             "selected radio inner gap");
    failures += expect_pixel(&canvas, 14, 20, palette->control,
                             "selected radio between dot and outline");
    failures += expect_pixel(&canvas, 20, 20, palette->brand,
                             "selected radio dot");
    failures += expect_pixel(&canvas, 20, 14, palette->control,
                             "selected radio above the dot");
    failures += expect_canvas_guard("radio selected");

    canvas = clear_canvas(background);
    os_fluent2_radio(&canvas, palette, 10, 10, OS_FLUENT2_RADIO_SIZE, 1, 1);
    failures += expect_pixel(&canvas, 10, 20, palette->stroke,
                             "disabled selected radio outline");
    failures += expect_pixel(&canvas, 20, 20, palette->stroke,
                             "disabled selected radio dot");

    canvas = clear_canvas(background);
    os_fluent2_radio(&canvas, palette, 10, 10, OS_FLUENT2_RADIO_SIZE, 0, 1);
    failures += expect_pixel(&canvas, 10, 20, palette->stroke_subtle,
                             "disabled unselected radio outline");
    failures += expect_pixel(&canvas, 20, 20, palette->control,
                             "disabled unselected radio centre");
    failures += expect_canvas_guard("disabled radio");

    return failures;
}

static int test_progress(const os_fluent2_palette_t *palette) {
    int failures = 0;
    uint32_t background = palette->canvas;

    os_fluent2_canvas_t canvas = clear_canvas(background);
    os_fluent2_progress(&canvas, palette, 10, 10, 100, 4, 50, 100);
    failures += expect_pixel(&canvas, 35, 11, palette->brand,
                             "progress indicator");
    failures += expect_pixel(&canvas, 58, 11, palette->brand,
                             "progress indicator right edge");
    failures += expect_pixel(&canvas, 60, 11, palette->stroke_subtle,
                             "progress track after the indicator");
    failures += expect_pixel(&canvas, 75, 11, palette->stroke_subtle,
                             "progress track");
    failures += expect_pixel(&canvas, 10, 9, background,
                             "progress does not bleed above its bounds");
    failures += expect_pixel(&canvas, 35, 14, background,
                             "progress does not bleed below its bounds");
    failures += expect_canvas_guard("progress half");

    canvas = clear_canvas(background);
    os_fluent2_progress(&canvas, palette, 10, 10, 100, 4, 0, 100);
    failures += expect_pixel(&canvas, 35, 11, palette->stroke_subtle,
                             "progress zero leaves only the track");
    failures += expect_pixel(&canvas, 75, 11, palette->stroke_subtle,
                             "progress zero keeps the track across its width");

    canvas = clear_canvas(background);
    os_fluent2_progress(&canvas, palette, 10, 10, 100, 4, 100, 100);
    failures += expect_pixel(&canvas, 75, 11, palette->brand,
                             "progress full covers the track");
    failures += expect_pixel(&canvas, 35, 11, palette->brand,
                             "progress full indicator");
    failures += expect_canvas_guard("progress endpoints");

    return failures;
}

static int test_progress_ring(const os_fluent2_palette_t *palette,
                              const os_fluent2_palette_t *dark) {
    int failures = 0;
    uint32_t background = palette->canvas;
    os_fluent2_canvas_t canvas;

    canvas = clear_canvas(background);
    os_fluent2_progress_ring(&canvas, palette, 20, 20, 48, 50, 100);
    failures += expect_pixel(&canvas, 44, 44, background,
                             "progress ring centre hole");
    failures += expect_pixel(&canvas, 34, 44, background,
                             "progress ring hole left of centre");
    failures += expect_pixel(&canvas, 62, 43, palette->brand,
                             "progress ring brand arc right of centre");
    failures += expect_pixel(&canvas, 62, 44, palette->brand,
                             "progress ring brand arc lower right of centre");
    failures += expect_pixel(&canvas, 25, 43, palette->stroke_subtle,
                             "progress ring track left of centre");
    failures += expect_pixel(&canvas, 43, 64, palette->stroke_subtle,
                             "progress ring track below centre");
    failures += expect_pixel(&canvas, 19, 43, background,
                             "progress ring does not paint outside its circle");
    failures += expect_canvas_guard("progress ring half");

    canvas = clear_canvas(background);
    os_fluent2_progress_ring(&canvas, palette, 20, 20, 48, 10, 100);
    failures += expect_pixel(&canvas, 45, 25, palette->brand,
                             "progress ring small arc starts at twelve o'clock");
    failures += expect_pixel(&canvas, 43, 25, palette->stroke_subtle,
                             "progress ring small arc does not wrap left of top");
    failures += expect_pixel(&canvas, 62, 43, palette->stroke_subtle,
                             "progress ring small arc stays above the right side");
    failures += expect_canvas_guard("progress ring small arc");

    canvas = clear_canvas(background);
    os_fluent2_progress_ring(&canvas, palette, 20, 20, 48, 25, 100);
    failures += expect_pixel(&canvas, 62, 43, palette->brand,
                             "progress ring quarter arc above the chord");
    failures += expect_pixel(&canvas, 62, 44, palette->stroke_subtle,
                             "progress ring quarter arc stops at the chord");
    failures += expect_pixel(&canvas, 43, 64, palette->stroke_subtle,
                             "progress ring quarter leaves the lower track");
    failures += expect_canvas_guard("progress ring quarter");

    canvas = clear_canvas(background);
    os_fluent2_progress_ring(&canvas, palette, 20, 20, 48, 75, 100);
    failures += expect_pixel(&canvas, 25, 43, palette->stroke_subtle,
                             "progress ring three-quarter arc ends above the left chord");
    failures += expect_pixel(&canvas, 25, 44, palette->brand,
                             "progress ring three-quarter arc includes below the left chord");
    failures += expect_pixel(&canvas, 43, 25, palette->stroke_subtle,
                             "progress ring three-quarter arc leaves the top-left track");
    failures += expect_pixel(&canvas, 43, 64, palette->brand,
                             "progress ring three-quarter arc covers the bottom track");
    failures += expect_canvas_guard("progress ring three-quarter");

    canvas = clear_canvas(background);
    os_fluent2_progress_ring(&canvas, palette, 20, 20, 48, 0, 100);
    failures += expect_pixel(&canvas, 62, 43, palette->stroke_subtle,
                             "progress ring zero keeps the right track");
    failures += expect_pixel(&canvas, 25, 43, palette->stroke_subtle,
                             "progress ring zero keeps the left track");
    failures += expect_pixel(&canvas, 44, 44, background,
                             "progress ring zero keeps the centre hole");
    failures += expect_canvas_guard("progress ring zero");

    canvas = clear_canvas(background);
    os_fluent2_progress_ring(&canvas, palette, 20, 20, 48, 100, 100);
    failures += expect_pixel(&canvas, 25, 43, palette->brand,
                             "progress ring full covers the left track");
    failures += expect_pixel(&canvas, 43, 64, palette->brand,
                             "progress ring full covers the bottom track");
    failures += expect_pixel(&canvas, 44, 44, background,
                             "progress ring full keeps the centre hole");
    failures += expect_canvas_guard("progress ring full");

    canvas = clear_canvas(background);
    os_fluent2_progress_ring(&canvas, palette, 20, 20, 48, 150, 100);
    failures += expect_pixel(&canvas, 25, 43, palette->brand,
                             "progress ring clamps value above maximum");
    failures += expect_canvas_guard("progress ring clamp");

    canvas = clear_canvas(background);
    os_fluent2_progress_ring(&canvas, palette, 20, 20, 48, 50, 0);
    failures += expect_pixel(&canvas, 62, 43, background,
                             "progress ring zero maximum draws nothing");
    failures += expect_pixel(&canvas, 25, 43, background,
                             "progress ring zero maximum leaves the canvas");
    failures += expect_canvas_guard("progress ring zero maximum");

    canvas = clear_canvas(background);
    os_fluent2_progress_ring(&canvas, palette, 0, 0, 20, 100, 100);
    /* The track and the full arc each cover 10 of the 16 samples here. */
    failures += expect_pixel(
        &canvas, 17, 3,
        os_fluent2_composite(
            palette->brand,
            os_fluent2_composite(palette->stroke_subtle, background, 159U),
            159U),
        "progress ring antialiased outer edge (10/16 coverage)");
    failures += expect_pixel(&canvas, 10, 10, background,
                             "progress ring small centre hole");
    failures += expect_canvas_guard("progress ring antialiasing");

    canvas = clear_canvas(dark->canvas);
    os_fluent2_progress_ring(&canvas, dark, 20, 20, 48, 50, 100);
    failures += expect_pixel(&canvas, 62, 43, dark->brand,
                             "dark progress ring brand arc");
    failures += expect_pixel(&canvas, 25, 43, dark->stroke_subtle,
                             "dark progress ring track");
    failures += expect_pixel(&canvas, 44, 44, dark->canvas,
                             "dark progress ring centre hole");
    failures += expect_canvas_guard("dark progress ring");

    {
        enum { WIDTH = 16, HEIGHT = 12, GUARD = 4 };
        uint32_t buffer[WIDTH * HEIGHT + GUARD];
        for (size_t i = 0; i < (size_t)WIDTH * HEIGHT; ++i)
            buffer[i] = palette->canvas;
        for (size_t i = (size_t)WIDTH * HEIGHT;
             i < (size_t)WIDTH * HEIGHT + GUARD; ++i)
            buffer[i] = 0xdeadbeefU;
        os_fluent2_canvas_t clipped = {buffer, WIDTH, HEIGHT};
        os_fluent2_progress_ring(&clipped, palette, -8, -8, 24, 25, 100);
        failures += expect_pixel(&clipped, 13, 0, palette->brand,
                                 "clipped progress ring paints its brand arc");
        failures += expect_pixel(&clipped, 12, 9, palette->stroke_subtle,
                                 "clipped progress ring paints its track");
        failures += expect_pixel(&clipped, 4, 4, palette->canvas,
                                 "clipped progress ring keeps its centre hole");
        failures += expect_pixel(
            &clipped, 15, 11, palette->canvas,
            "clipped progress ring stays inside its circle");
        int guard = 1;
        for (size_t i = (size_t)WIDTH * HEIGHT;
             i < (size_t)WIDTH * HEIGHT + GUARD; ++i)
            if (buffer[i] != 0xdeadbeefU) guard = 0;
        failures += check(guard, "clipped progress ring keeps the buffer guard");
    }

    return failures;
}

static int test_text_input(const os_fluent2_palette_t *palette) {
    int failures = 0;
    uint32_t background = palette->canvas;

    os_fluent2_canvas_t canvas = clear_canvas(background);
    os_fluent2_textbox(&canvas, palette, 20, 20, 80,
                       OS_FLUENT2_TEXTBOX_HEIGHT,
                       OS_FLUENT2_BUTTON_REST, 0U);
    failures += expect_pixel(&canvas, 60, 36, palette->control,
                             "textbox rest fill");
    failures += expect_pixel(&canvas, 60, 20, palette->stroke,
                             "textbox rest top border");
    failures += expect_pixel(&canvas, 60, 51, palette->stroke,
                             "textbox rest bottom border");
    failures += expect_pixel(&canvas, 20, 20, background,
                             "textbox rounded corner is clipped");
    failures += expect_pixel(&canvas, 60, 52, background,
                             "textbox does not bleed below its bounds");
    failures += expect_canvas_guard("textbox rest");

    canvas = clear_canvas(background);
    os_fluent2_textbox(&canvas, palette, 20, 20, 80,
                       OS_FLUENT2_TEXTBOX_HEIGHT,
                       OS_FLUENT2_BUTTON_HOVER, 0U);
    failures += expect_pixel(&canvas, 60, 36, palette->control_hover,
                             "textbox hover fill");

    canvas = clear_canvas(background);
    os_fluent2_textbox(&canvas, palette, 20, 20, 80,
                       OS_FLUENT2_TEXTBOX_HEIGHT,
                       OS_FLUENT2_BUTTON_REST, OS_FLUENT2_INPUT_ERROR);
    failures += expect_pixel(&canvas, 60, 20, palette->danger,
                             "textbox error border");
    failures += expect_pixel(&canvas, 60, 36, palette->control,
                             "textbox error keeps the field fill");

    canvas = clear_canvas(background);
    os_fluent2_textbox(&canvas, palette, 20, 20, 80,
                       OS_FLUENT2_TEXTBOX_HEIGHT,
                       OS_FLUENT2_BUTTON_REST, OS_FLUENT2_INPUT_FOCUS);
    failures += expect_pixel(&canvas, 60, 16, palette->brand,
                             "textbox focus ring outer top row");
    failures += expect_pixel(&canvas, 60, 17, palette->brand,
                             "textbox focus ring inner top row");
    failures += expect_pixel(&canvas, 60, 18, background,
                             "textbox focus ring top gap");
    failures += expect_pixel(&canvas, 60, 20, palette->brand,
                             "textbox focused border uses brand");
    failures += expect_canvas_guard("textbox focused");

    canvas = clear_canvas(background);
    os_fluent2_textbox(&canvas, palette, 20, 20, 80,
                       OS_FLUENT2_TEXTBOX_HEIGHT,
                       OS_FLUENT2_BUTTON_DISABLED,
                       OS_FLUENT2_INPUT_FOCUS | OS_FLUENT2_INPUT_ERROR);
    failures += expect_pixel(&canvas, 60, 20, palette->stroke_subtle,
                             "disabled textbox ignores error/focus border");
    failures += expect_pixel(&canvas, 60, 36, palette->control,
                             "disabled textbox fill");
    failures += expect_pixel(&canvas, 60, 16, background,
                             "disabled textbox draws no focus ring");
    failures += expect_canvas_guard("textbox disabled");

    canvas = clear_canvas(background);
    os_fluent2_combobox(&canvas, palette, 20, 20, 80,
                        OS_FLUENT2_COMBOBOX_HEIGHT,
                        OS_FLUENT2_BUTTON_REST, 0U);
    failures += expect_pixel(&canvas, 60, 36, palette->control,
                             "combobox rest fill");
    failures += expect_pixel(&canvas, 60, 20, palette->stroke,
                             "combobox rest top border");
    failures += expect_pixel(&canvas, 60, 51, palette->stroke,
                             "combobox rest bottom border");
    failures += check(region_has_color(&canvas, 78, 29, 96, 44,
                                       palette->text_secondary),
                      "combobox draws a chevron");
    failures += expect_canvas_guard("combobox rest");

    canvas = clear_canvas(background);
    os_fluent2_combobox(&canvas, palette, 20, 20, 80,
                        OS_FLUENT2_COMBOBOX_HEIGHT,
                        OS_FLUENT2_BUTTON_REST, OS_FLUENT2_INPUT_FOCUS);
    failures += expect_pixel(&canvas, 60, 16, palette->brand,
                             "combobox focus ring outer top");
    failures += expect_pixel(&canvas, 60, 20, palette->brand,
                             "combobox focus border uses brand");
    failures += expect_canvas_guard("combobox focused");

    canvas = clear_canvas(background);
    os_fluent2_combobox(&canvas, palette, 20, 20, 80,
                        OS_FLUENT2_COMBOBOX_HEIGHT,
                        OS_FLUENT2_BUTTON_DISABLED, 0U);
    failures += expect_pixel(&canvas, 60, 20, palette->stroke_subtle,
                             "disabled combobox border");
    failures += check(region_has_color(&canvas, 78, 29, 96, 44,
                                       palette->text_tertiary),
                      "disabled combobox uses a muted chevron");

    return failures;
}

static int test_list_item(const os_fluent2_palette_t *palette,
                          const os_fluent2_palette_t *dark) {
    int failures = 0;
    uint32_t background = palette->canvas;

    os_fluent2_canvas_t canvas = clear_canvas(background);
    os_fluent2_list_item(&canvas, palette, 20, 20, 80, 32,
                         OS_FLUENT2_LIST_ITEM_REST);
    failures += expect_pixel(&canvas, 60, 36, background,
                             "list item rest leaves the surface visible");

    canvas = clear_canvas(background);
    os_fluent2_list_item(&canvas, palette, 20, 20, 80, 32,
                         OS_FLUENT2_LIST_ITEM_HOVER);
    failures += expect_pixel(&canvas, 60, 36, palette->control_hover,
                             "list item hover fill");
    failures += expect_canvas_guard("list item hover");

    canvas = clear_canvas(background);
    os_fluent2_list_item(&canvas, palette, 20, 20, 80, 32,
                         OS_FLUENT2_LIST_ITEM_SELECTED);
    failures += expect_pixel(&canvas, 60, 36, palette->selected,
                             "list item selected fill");
    failures += expect_pixel(&canvas, 24, 36, palette->brand,
                             "list item selected brand indicator");
    failures += expect_pixel(&canvas, 26, 36, palette->selected,
                             "list item selected indicator has a right edge");
    failures += expect_pixel(&canvas, 20, 20, background,
                             "list item selected rounded corner is clipped");
    failures += expect_canvas_guard("list item selected");

    canvas = clear_canvas(background);
    os_fluent2_list_item(&canvas, palette, 20, 20, 80, 32,
                         OS_FLUENT2_LIST_ITEM_DISABLED);
    failures += expect_pixel(&canvas, 60, 36, background,
                             "list item disabled leaves the surface visible");

    canvas = clear_canvas(dark->canvas);
    os_fluent2_list_item(&canvas, dark, 20, 20, 80, 32,
                         OS_FLUENT2_LIST_ITEM_SELECTED);
    failures += expect_pixel(&canvas, 60, 36, dark->selected,
                             "dark list item selected fill");
    failures += expect_pixel(&canvas, 24, 36, dark->brand,
                             "dark list item selected indicator");
    failures += expect_canvas_guard("dark list item selected");

    return failures;
}

static int test_tooltip(const os_fluent2_palette_t *palette,
                        const os_fluent2_palette_t *dark) {
    int failures = 0;
    uint32_t background = palette->canvas;

    os_fluent2_canvas_t canvas = clear_canvas(background);
    os_fluent2_tooltip(&canvas, palette, 20, 20, 80,
                       OS_FLUENT2_TOOLTIP_HEIGHT);
    failures += expect_pixel(&canvas, 60, 35, palette->card,
                             "tooltip card fill");
    failures += expect_pixel(&canvas, 60, 20, palette->stroke_subtle,
                             "tooltip top outline");
    failures += expect_pixel(&canvas, 20, 20, background,
                             "tooltip rounded corner is clipped");
    failures += check(pixel_at(&canvas, 60, 50) != background,
                      "tooltip draws a shadow below the card");
    failures += expect_canvas_guard("tooltip");

    canvas = clear_canvas(dark->canvas);
    os_fluent2_tooltip(&canvas, dark, 20, 20, 80,
                       OS_FLUENT2_TOOLTIP_HEIGHT);
    failures += expect_pixel(&canvas, 60, 35, dark->card,
                             "dark tooltip card fill");
    failures += expect_canvas_guard("dark tooltip");

    return failures;
}

static int test_infobar(const os_fluent2_palette_t *palette,
                        const os_fluent2_palette_t *dark) {
    int failures = 0;
    uint32_t background = palette->canvas;

    os_fluent2_canvas_t canvas = clear_canvas(background);
    os_fluent2_infobar(&canvas, palette, 20, 20, 100, 24,
                       OS_FLUENT2_INFOBAR_INFORMATIONAL, 0U);
    failures += expect_pixel(&canvas, 70, 32, palette->card,
                             "infobar informational fill");
    failures += expect_pixel(&canvas, 21, 32, palette->brand,
                             "infobar informational stripe");
    failures += expect_pixel(&canvas, 19, 20, background,
                             "infobar does not paint left of its corner");
    failures += expect_pixel(&canvas, 20, 19, background,
                             "infobar does not paint above its corner");
    failures += expect_canvas_guard("infobar informational");

    canvas = clear_canvas(background);
    os_fluent2_infobar(&canvas, palette, 20, 20, 100, 24,
                       OS_FLUENT2_INFOBAR_WARNING, 0U);
    failures += expect_pixel(&canvas, 70, 32, palette->warning,
                             "infobar warning fill");
    failures += expect_pixel(&canvas, 21, 32, palette->on_warning,
                             "infobar warning stripe");

    canvas = clear_canvas(background);
    os_fluent2_infobar(&canvas, palette, 20, 20, 100, 24,
                       OS_FLUENT2_INFOBAR_ERROR,
                       OS_FLUENT2_INFOBAR_CLOSABLE);
    failures += expect_pixel(&canvas, 70, 32, palette->danger_surface,
                             "infobar error fill");
    failures += expect_pixel(&canvas, 21, 32, palette->danger,
                             "infobar error stripe");
    failures += check(region_has_color_other_than(&canvas, 96, 22, 114, 42,
                                                  palette->danger_surface),
                      "infobar closable draws an X");
    failures += expect_canvas_guard("infobar error");

    canvas = clear_canvas(dark->canvas);
    os_fluent2_infobar(&canvas, dark, 20, 20, 100, 24,
                       OS_FLUENT2_INFOBAR_SUCCESS, 0U);
    failures += expect_pixel(&canvas, 70, 32, dark->success,
                             "dark infobar success fill");
    failures += expect_pixel(&canvas, 21, 32, dark->on_success,
                             "dark infobar success stripe");

    return failures;
}

static int test_menu_flyout(const os_fluent2_palette_t *palette) {
    int failures = 0;
    uint32_t background = palette->canvas;

    os_fluent2_canvas_t canvas = clear_canvas(background);
    os_fluent2_menu_flyout(&canvas, palette, 20, 20, 100, 60);
    failures += expect_pixel(&canvas, 70, 50, palette->layer,
                             "menu flyout layer fill");
    failures += expect_pixel(&canvas, 70, 20, palette->stroke_subtle,
                             "menu flyout top outline");
    failures += expect_pixel(&canvas, 20, 20, background,
                             "menu flyout rounded corner is clipped");
    failures += check(pixel_at(&canvas, 70, 80) != background,
                      "menu flyout draws a shadow below the panel");
    failures += expect_canvas_guard("menu flyout");

    canvas = clear_canvas(background);
    os_fluent2_menu_item(&canvas, palette, 30, 30, 80, 24,
                         OS_FLUENT2_LIST_ITEM_REST);
    failures += expect_pixel(&canvas, 70, 42, background,
                             "menu item rest leaves the panel visible");
    os_fluent2_menu_item(&canvas, palette, 30, 30, 80, 24,
                         OS_FLUENT2_LIST_ITEM_HOVER);
    failures += expect_pixel(&canvas, 70, 42, palette->control_hover,
                             "menu item hover fill");
    os_fluent2_menu_item(&canvas, palette, 30, 30, 80, 24,
                         OS_FLUENT2_LIST_ITEM_SELECTED);
    failures += expect_pixel(&canvas, 70, 42, palette->selected,
                             "menu item selected fill");
    failures += expect_canvas_guard("menu item states");

    canvas = clear_canvas(background);
    os_fluent2_menu_item(&canvas, palette, 30, 30, 80, 24,
                         OS_FLUENT2_LIST_ITEM_DISABLED);
    failures += expect_pixel(&canvas, 70, 42, background,
                             "menu item disabled leaves the panel visible");
    failures += expect_canvas_guard("menu item disabled");

    return failures;
}

static int test_navigation(const os_fluent2_palette_t *palette) {
    int failures = 0;
    uint32_t background = palette->canvas;

    os_fluent2_canvas_t canvas = clear_canvas(background);
    os_fluent2_navigation_view(&canvas, palette, 20, 20, 100, 60);
    failures += expect_pixel(&canvas, 70, 50, palette->layer,
                             "navigation view pane fill");
    failures += expect_pixel(&canvas, 70, 20, palette->stroke_subtle,
                             "navigation view top outline");
    failures += expect_pixel(&canvas, 20, 20, background,
                             "navigation view rounded corner is clipped");
    failures += expect_canvas_guard("navigation view");

    canvas = clear_canvas(background);
    os_fluent2_navigation_item(&canvas, palette, 30, 30, 80, 24,
                               OS_FLUENT2_LIST_ITEM_HOVER);
    failures += expect_pixel(&canvas, 70, 42, palette->control_hover,
                             "navigation item hover fill");
    os_fluent2_navigation_item(&canvas, palette, 30, 30, 80, 24,
                               OS_FLUENT2_LIST_ITEM_SELECTED);
    failures += expect_pixel(&canvas, 70, 42, palette->selected,
                             "navigation item selected fill");
    failures += expect_pixel(&canvas, 35, 42, palette->brand,
                             "navigation item selected brand marker");
    failures += expect_pixel(&canvas, 37, 42, palette->selected,
                             "navigation item marker has a right edge");
    failures += expect_canvas_guard("navigation item states");

    return failures;
}

static int test_degenerate(const os_fluent2_palette_t *palette) {
    int failures = 0;

    os_fluent2_canvas_t canvas = clear_canvas(palette->canvas);
    os_fluent2_fill_round_rect(NULL, 0, 0, 10, 10, 4, 0xffffffffU);
    os_fluent2_fill_rect(&canvas, 0, 0, 0, 0, 0xffffffffU);
    os_fluent2_blend_pixel(NULL, 0, 0, 0xffffffffU, 255U);
    os_fluent2_button(&canvas, NULL, 10, 10, 40, 32,
                      OS_FLUENT2_BUTTON_REST, 0U);
    os_fluent2_button(&canvas, palette, 10, 10, 0, 0,
                      OS_FLUENT2_BUTTON_REST, 0U);
    os_fluent2_toggle(&canvas, palette, 10, 10, 10, 20, 1, 0);
    os_fluent2_slider(&canvas, palette, 10, 10, 100, 32, 5, 0, 0);
    os_fluent2_checkbox(&canvas, palette, 10, 10, 0,
                        OS_FLUENT2_CHECK_CHECKED, 0);
    os_fluent2_radio(&canvas, palette, 10, 10, 0, 1, 0);
    os_fluent2_progress(&canvas, palette, 10, 10, 100, 4, 0, 0);
    os_fluent2_progress_ring(&canvas, palette, 10, 10, 32, 50, 0);
    os_fluent2_progress_ring(&canvas, palette, 10, 10, 0, 50, 100);
    os_fluent2_progress_ring(&canvas, palette, 10, 10, 1, 50, 100);
    os_fluent2_progress_ring(&canvas, NULL, 10, 10, 32, 50, 100);
    os_fluent2_progress_ring(NULL, palette, 10, 10, 32, 50, 100);
    os_fluent2_textbox(&canvas, NULL, 10, 10, 80, 32,
                       OS_FLUENT2_BUTTON_REST, 0U);
    os_fluent2_textbox(&canvas, palette, 10, 10, 0, 0,
                       OS_FLUENT2_BUTTON_REST, 0U);
    os_fluent2_combobox(&canvas, palette, 10, 10, 0, 0,
                        OS_FLUENT2_BUTTON_REST, 0U);
    os_fluent2_list_item(&canvas, palette, 10, 10, 0, 0,
                         OS_FLUENT2_LIST_ITEM_SELECTED);
    os_fluent2_tooltip(&canvas, palette, 10, 10, 0, 0);
    os_fluent2_infobar(&canvas, palette, 10, 10, 0, 0,
                       OS_FLUENT2_INFOBAR_ERROR, 0U);
    os_fluent2_menu_flyout(&canvas, palette, 10, 10, 0, 0);
    os_fluent2_menu_item(&canvas, palette, 10, 10, 0, 0,
                         OS_FLUENT2_LIST_ITEM_SELECTED);
    os_fluent2_navigation_view(&canvas, palette, 10, 10, 0, 0);
    os_fluent2_navigation_item(&canvas, palette, 10, 10, 0, 0,
                               OS_FLUENT2_LIST_ITEM_SELECTED);
    failures += expect_pixel(&canvas, 10, 10, palette->canvas,
                             "degenerate calls leave the canvas untouched");
    failures += expect_pixel(&canvas, 20, 20, palette->canvas,
                             "degenerate calls do not draw controls");
    failures += expect_canvas_guard("degenerate calls");

    return failures;
}

static int test_clipping(const os_fluent2_palette_t *palette) {
    int failures = 0;
    enum { WIDTH = 16, HEIGHT = 12, GUARD = 4 };
    uint32_t buffer[WIDTH * HEIGHT + GUARD];
    for (size_t i = 0; i < (size_t)WIDTH * HEIGHT; ++i)
        buffer[i] = palette->canvas;
    for (size_t i = (size_t)WIDTH * HEIGHT;
         i < (size_t)WIDTH * HEIGHT + GUARD; ++i)
        buffer[i] = 0xdeadbeefU;
    os_fluent2_canvas_t canvas = {buffer, WIDTH, HEIGHT};

    os_fluent2_button(&canvas, palette, -8, -8, 20, 20,
                      OS_FLUENT2_BUTTON_REST, OS_FLUENT2_BUTTON_ACCENT);
    failures += expect_pixel(&canvas, 0, 0, palette->brand,
                             "off-canvas button still paints visible pixels");
    failures += expect_pixel(&canvas, 0, 11, palette->brand,
                             "off-canvas button paints its left column");
    failures += expect_pixel(&canvas, 11, 11, palette->canvas,
                             "off-canvas button keeps its rounded corner");
    failures += expect_pixel(&canvas, 15, 0, palette->canvas,
                             "off-canvas button does not paint past its right edge");
    failures += expect_pixel(&canvas, 15, 11, palette->canvas,
                             "off-canvas button leaves the far column untouched");
    os_fluent2_checkbox(&canvas, palette, -6, -6, OS_FLUENT2_CHECKBOX_SIZE,
                        OS_FLUENT2_CHECK_UNCHECKED, 0);
    failures += expect_pixel(&canvas, 9, 9, palette->control,
                             "off-canvas checkbox still paints visible pixels");
    failures += expect_pixel(&canvas, 14, 9, palette->canvas,
                             "off-canvas checkbox stops at its right bound");
    int guard = 1;
    for (size_t i = (size_t)WIDTH * HEIGHT;
         i < (size_t)WIDTH * HEIGHT + GUARD; ++i)
        if (buffer[i] != 0xdeadbeefU) guard = 0;
    failures += check(guard, "off-canvas drawing keeps the buffer guard");

    return failures;
}

int main(void) {
    os_fluent2_palette_t light = os_fluent2_palette(0);
    os_fluent2_palette_t dark = os_fluent2_palette(1);
    int failures = 0;

    failures += test_primitives(&light);
    failures += test_button(&light, &dark);
    failures += test_toggle(&light, &dark);
    failures += test_slider(&light);
    failures += test_checkbox(&light, &dark);
    failures += test_radio(&light);
    failures += test_progress(&light);
    failures += test_progress_ring(&light, &dark);
    failures += test_text_input(&light);
    failures += test_list_item(&light, &dark);
    failures += test_tooltip(&light, &dark);
    failures += test_infobar(&light, &dark);
    failures += test_menu_flyout(&light);
    failures += test_navigation(&light);
    failures += test_degenerate(&light);
    failures += test_clipping(&light);

    if (failures) {
        fprintf(stderr, "Fluent 2 controls: %d check(s) FAILED\n", failures);
        return 1;
    }
    puts("Fluent 2 controls PASS");
    return 0;
}
