/*
 * Compact 16-pixel bitmap fallback font for the IME candidate popup.
 *
 * Built from GNU Unifont (SIL OFL 1.1 / GPLv2+ with font-embedding
 * exception) by scripts/build-ime-dictionaries.py.  The file is staged at
 * /data/system/ime/font.bin.  ASCII is drawn by the service's tiny 5x7 font;
 * this file supplies CJK, kana, Hangul, Bopomofo and Vietnamese glyphs.
 *
 * Layout: 32-byte header, then fixed 40-byte records
 *   { codepoint u32, width u16, height u16, bitmap[32] }
 * where bitmap is 16 rows of two bytes.  For a 16-wide glyph the two bytes
 * are the 16 pixels (MSB left); for an 8-wide glyph the first byte is zero
 * and the second byte holds the 8 pixels.
 */
#ifndef OS_DESKTOP_IME_FONT_H
#define OS_DESKTOP_IME_FONT_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OS_IME_FONT_MAGIC "OSFNT1"
#define OS_IME_FONT_VERSION 1U
#define OS_IME_FONT_HEADER_BYTES 32U
#define OS_IME_FONT_RECORD_BYTES 40U
#define OS_IME_FONT_MAX_GLYPHS 65536U

typedef struct __attribute__((packed)) {
    uint32_t codepoint;
    uint16_t width;
    uint16_t height;
    uint8_t bitmap[32];
} os_ime_font_glyph_t;

typedef struct {
    int loaded;
    char path[512];
    uint32_t count;
    os_ime_font_glyph_t *glyphs;
} os_ime_font_t;

static inline uint32_t os_ime_font_read_u32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static inline void os_ime_font_unload(os_ime_font_t *font) {
    if (!font) return;
    free(font->glyphs);
    memset(font, 0, sizeof(*font));
}

static inline int os_ime_font_load(os_ime_font_t *font, const char *path) {
    if (!font || !path) return -1;
    memset(font, 0, sizeof(*font));
    FILE *file = fopen(path, "rb");
    if (!file) return -1;
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return -1;
    }
    long length = ftell(file);
    if (length < (long)OS_IME_FONT_HEADER_BYTES || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return -1;
    }
    uint8_t header[OS_IME_FONT_HEADER_BYTES];
    if (fread(header, 1, sizeof(header), file) != sizeof(header) ||
        memcmp(header, OS_IME_FONT_MAGIC, 6) != 0 || header[6] != 0 ||
        header[7] != 0) {
        fclose(file);
        return -1;
    }
    uint32_t version = os_ime_font_read_u32(header + 8);
    uint32_t count = os_ime_font_read_u32(header + 12);
    uint32_t record_bytes = os_ime_font_read_u32(header + 16);
    if (version != OS_IME_FONT_VERSION || record_bytes != OS_IME_FONT_RECORD_BYTES ||
        count == 0 || count > OS_IME_FONT_MAX_GLYPHS ||
        (uint64_t)length != (uint64_t)OS_IME_FONT_HEADER_BYTES +
            (uint64_t)count * OS_IME_FONT_RECORD_BYTES) {
        fclose(file);
        return -1;
    }
    os_ime_font_glyph_t *glyphs = (os_ime_font_glyph_t *)malloc(
        (size_t)count * sizeof(*glyphs));
    if (!glyphs) {
        fclose(file);
        return -1;
    }
    if (fread(glyphs, 1, (size_t)count * sizeof(*glyphs), file) !=
        (size_t)count * sizeof(*glyphs)) {
        free(glyphs);
        fclose(file);
        return -1;
    }
    fclose(file);
    for (uint32_t i = 0; i < count; ++i) {
        if (glyphs[i].height != 16U ||
            (glyphs[i].width != 8U && glyphs[i].width != 16U) ||
            (i && glyphs[i - 1U].codepoint >= glyphs[i].codepoint)) {
            free(glyphs);
            return -1;
        }
    }
    font->loaded = 1;
    font->count = count;
    font->glyphs = glyphs;
    snprintf(font->path, sizeof(font->path), "%s", path);
    return 0;
}

static inline const os_ime_font_glyph_t *os_ime_font_lookup(
        const os_ime_font_t *font, uint32_t codepoint) {
    if (!font || !font->loaded) return NULL;
    uint32_t low = 0;
    uint32_t high = font->count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2U;
        uint32_t value = font->glyphs[middle].codepoint;
        if (value < codepoint) low = middle + 1U;
        else high = middle;
    }
    if (low < font->count && font->glyphs[low].codepoint == codepoint)
        return &font->glyphs[low];
    return NULL;
}

#endif
