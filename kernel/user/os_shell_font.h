#ifndef OS_SHELL_FONT_H
#define OS_SHELL_FONT_H

#include <stddef.h>
#include <stdint.h>
#include "os_shell_font_data.h"

/* Decode one UTF-8 character. Unsupported or malformed input uses '?'. */
static inline uint32_t os_shell_font_next(const unsigned char **cursor) {
    const unsigned char *p = *cursor;
    uint32_t c = *p++;
    if (c < 0x80U) { *cursor = p; return c; }
    unsigned int count = c >= 0xc2U && c <= 0xdfU ? 1U :
        c >= 0xe0U && c <= 0xefU ? 2U : c >= 0xf0U && c <= 0xf4U ? 3U : 0U;
    if (!count) { *cursor = p; return '?'; }
    uint32_t value = c & (0x7fU >> (count + 1U));
    for (unsigned int i = 0; i < count; ++i) {
        if ((p[i] & 0xc0U) != 0x80U) { *cursor = p; return '?'; }
        value = (value << 6) | (p[i] & 0x3fU);
    }
    *cursor = p + count;
    if ((count == 2U && value < 0x800U) || (count == 3U && value < 0x10000U) ||
        (value >= 0xd800U && value <= 0xdfffU) || value > 0x10ffffU) return '?';
    return value;
}

static inline const os_shell_glyph_t *os_shell_font_glyph(uint32_t codepoint) {
    if (codepoint >= 32U && codepoint <= 126U) return &os_shell_glyphs[codepoint - 32U];
    if (codepoint >= 160U && codepoint <= 255U) return &os_shell_glyphs[95U + codepoint - 160U];
    return &os_shell_glyphs['?' - 32U];
}

static inline uint32_t os_shell_font_measure(const char *text) {
    if (!text) return 0;
    const unsigned char *p = (const unsigned char *)text;
    uint32_t width = 0;
    while (*p && width < 65536U)
        width += os_shell_font_glyph(os_shell_font_next(&p))->advance;
    return width;
}

/* Draw into an opaque ARGB framebuffer, clipping to the requested width. */
static inline void os_shell_font_draw(uint32_t *pixels, uint32_t screen_width,
                               uint32_t screen_height, const char *text,
                               int32_t x, int32_t y, uint32_t max_width,
                               uint32_t color) {
    if (!pixels || !text || !max_width || !screen_width || !screen_height) return;
    int64_t pen = x, clip_right = (int64_t)x + max_width;
    const unsigned char *p = (const unsigned char *)text;
    while (*p && pen < clip_right) {
        const os_shell_glyph_t *glyph = os_shell_font_glyph(os_shell_font_next(&p));
        for (uint32_t row = 0; row < OS_SHELL_FONT_HEIGHT; ++row) {
            int64_t out_y = (int64_t)y + row;
            if (out_y < 0 || out_y >= screen_height) continue;
            for (uint32_t col = 0; col < glyph->width; ++col) {
                int64_t out_x = pen + glyph->left + col;
                if (out_x < x || out_x < 0 || out_x >= screen_width || out_x >= clip_right)
                    continue;
                size_t sample = (size_t)row * glyph->width + col;
                uint8_t packed = os_shell_glyph_coverage[glyph->offset + sample / 2U];
                uint32_t alpha = ((packed >> ((sample & 1U) * 4U)) & 15U) * 17U;
                if (!alpha) continue;
                size_t index = (size_t)out_y * screen_width + (size_t)out_x;
                uint32_t below = pixels[index], result = 0xff000000U;
                for (uint32_t shift = 0; shift <= 16U; shift += 8U) {
                    uint32_t channel = (((color >> shift) & 255U) * alpha +
                        ((below >> shift) & 255U) * (255U - alpha) + 127U) / 255U;
                    result |= channel << shift;
                }
                pixels[index] = result;
            }
        }
        pen += glyph->advance;
    }
}

#endif
