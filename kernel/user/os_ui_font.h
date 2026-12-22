#ifndef OS_UI_FONT_H
#define OS_UI_FONT_H

#include "os_shell_font.h"
#include "os_ui_font_data.h"

#include "os_clock_font_data.h"

static inline uint32_t os_ui_clock_index(unsigned char character) {
    for (uint32_t i = 0; os_clock_characters[i]; ++i)
        if ((unsigned char)os_clock_characters[i] == character) return i;
    return 11U;
}

/* Draw centered clock digits at their native raster size. */
static inline void os_ui_font_centered(uint32_t *pixels, uint32_t width,
                                       uint32_t height, const char *text,
                                       uint32_t y, uint32_t color,
                                       uint32_t scale) {
    if (!pixels || !text || !width || y >= height || !scale || scale > 3U) return;
    if (scale == 1U) {
        uint32_t text_width = os_shell_font_measure(text);
        int32_t x = text_width < width ? (int32_t)((width - text_width) / 2U) : 0;
        os_shell_font_draw(pixels, width, height, text, x, (int32_t)y, width - (uint32_t)x, color);
        return;
    }
    const os_clock_glyph_t *glyphs = scale == 2U ? os_clock_small_glyphs : os_clock_large_glyphs;
    const uint8_t *coverage = scale == 2U ? os_clock_small_glyph_coverage : os_clock_large_glyph_coverage;
    uint32_t cell_height = scale == 2U ? OS_CLOCK_SMALL_HEIGHT : OS_CLOCK_LARGE_HEIGHT;
    uint64_t text_width = 0;
    for (const unsigned char *p = (const unsigned char *)text; *p && text_width <= width; ++p)
        text_width += glyphs[os_ui_clock_index(*p)].advance;
    int64_t pen = text_width < width ? (int64_t)(width - text_width) / 2 : 0;
    for (const unsigned char *p = (const unsigned char *)text; *p && pen < width; ++p) {
        const os_clock_glyph_t *glyph = &glyphs[os_ui_clock_index(*p)];
        for (uint32_t row = 0; row < cell_height && row < height - y; ++row) {
            for (uint32_t col = 0; col < glyph->width; ++col) {
                int64_t out_x = pen + glyph->left + col;
                if (out_x < 0 || out_x >= width) continue;
                size_t sample = (size_t)row * glyph->width + col;
                uint8_t packed = coverage[glyph->offset + sample / 2U];
                uint32_t alpha = ((packed >> ((sample & 1U) * 4U)) & 15U) * 17U;
                if (!alpha) continue;
                size_t position = (size_t)(y + row) * width + (size_t)out_x;
                uint32_t below = pixels[position], result = 0xff000000U;
                for (uint32_t shift = 0; shift <= 16U; shift += 8U) {
                    uint32_t channel = (((color >> shift) & 255U) * alpha +
                        ((below >> shift) & 255U) * (255U - alpha) + 127U) / 255U;
                    result |= channel << shift;
                }
                pixels[position] = result;
            }
        }
        pen += glyph->advance;
    }
}

/* Render application labels at the compact size or at the shell font size. */
static inline void os_ui_font_draw(uint32_t *pixels, uint32_t width,
                                   uint32_t height, const char *text,
                                   uint32_t x, uint32_t y, uint32_t right,
                                   uint32_t color, int large) {
    if (!pixels || !text || x >= right || right > width || y >= height) return;
    const unsigned char *cursor = (const unsigned char *)text;
    uint32_t origin = x, cell_height = large ? OS_SHELL_FONT_HEIGHT : OS_UI_FONT_HEIGHT;
    while (*cursor && y < height) {
        uint32_t codepoint = os_shell_font_next(&cursor);
        if (codepoint == '\n') {
            x = origin;
            if (height - y <= cell_height) break;
            y += cell_height;
            continue;
        }
        uint32_t index = codepoint >= 32U && codepoint <= 126U ? codepoint - 32U
            : codepoint >= 160U && codepoint <= 255U ? 95U + codepoint - 160U
            : (uint32_t)'?' - 32U;
        uint32_t offset, glyph_width, advance;
        int32_t left;
        const uint8_t *coverage;
        if (large) {
            const os_shell_glyph_t *glyph = &os_shell_glyphs[index];
            offset = glyph->offset; glyph_width = glyph->width;
            advance = glyph->advance; left = glyph->left;
            coverage = os_shell_glyph_coverage;
        } else {
            const os_ui_glyph_t *glyph = &os_ui_glyphs[index];
            offset = glyph->offset; glyph_width = glyph->width;
            advance = glyph->advance; left = glyph->left;
            coverage = os_ui_glyph_coverage;
        }
        if (advance > right - x && x != origin) {
            x = origin;
            if (height - y <= cell_height) break;
            y += cell_height;
        }
        for (uint32_t row = 0; row < cell_height && row < height - y; ++row) {
            for (uint32_t col = 0; col < glyph_width; ++col) {
                int64_t out_x = (int64_t)x + left + col;
                if (out_x < origin || out_x >= right) continue;
                size_t sample = (size_t)row * glyph_width + col;
                uint8_t packed = coverage[offset + sample / 2U];
                uint32_t alpha = ((packed >> ((sample & 1U) * 4U)) & 15U) * 17U;
                if (!alpha) continue;
                size_t position = (size_t)(y + row) * width + (size_t)out_x;
                uint32_t below = pixels[position], result = 0xff000000U;
                for (uint32_t shift = 0; shift <= 16U; shift += 8U) {
                    uint32_t channel = (((color >> shift) & 255U) * alpha +
                        ((below >> shift) & 255U) * (255U - alpha) + 127U) / 255U;
                    result |= channel << shift;
                }
                pixels[position] = result;
            }
        }
        if (advance > right - x) break;
        x += advance;
    }
}

#endif
