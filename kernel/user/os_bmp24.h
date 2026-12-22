#ifndef OS_BMP24_H
#define OS_BMP24_H

#include <stddef.h>
#include <stdint.h>

#define OS_BMP24_MAX_BYTES (8U * 1024U * 1024U)
#define OS_BMP24_MAX_PIXELS (2U * 1024U * 1024U)

typedef struct {
    uint32_t width, height, row_stride, pixel_offset;
    int top_down;
} os_bmp24_info_t;

static inline uint16_t os_bmp24_le16(const uint8_t *p) {
    return (uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8U);
}

static inline uint32_t os_bmp24_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8U) |
        ((uint32_t)p[2] << 16U) | ((uint32_t)p[3] << 24U);
}

/* Accept uncompressed 24-bit Windows BMPs with a complete pixel array. */
static inline int os_bmp24_parse(const uint8_t *bytes, size_t size,
                                  os_bmp24_info_t *info) {
    if (!bytes || !info || size < 54U || size > OS_BMP24_MAX_BYTES ||
        bytes[0] != 'B' || bytes[1] != 'M' || os_bmp24_le32(bytes + 2U) != size)
        return 0;
    uint32_t offset = os_bmp24_le32(bytes + 10U);
    uint32_t dib = os_bmp24_le32(bytes + 14U);
    uint32_t width = os_bmp24_le32(bytes + 18U);
    uint32_t raw_height = os_bmp24_le32(bytes + 22U);
    int64_t height = raw_height & 0x80000000U
        ? (int64_t)raw_height - 0x100000000LL : (int64_t)raw_height;
    if (dib < 40U || (uint64_t)14U + dib > offset || offset > size ||
        !width || width > 8192U || !height || height < -8192 || height > 8192 ||
        os_bmp24_le16(bytes + 26U) != 1U || os_bmp24_le16(bytes + 28U) != 24U ||
        os_bmp24_le32(bytes + 30U) != 0U)
        return 0;
    uint32_t rows = (uint32_t)(height < 0 ? -height : height);
    uint64_t stride = ((uint64_t)width * 3U + 3U) & ~3ULL;
    if ((uint64_t)width * rows > OS_BMP24_MAX_PIXELS ||
        stride * rows > size - offset)
        return 0;
    info->width = width;
    info->height = rows;
    info->row_stride = (uint32_t)stride;
    info->pixel_offset = offset;
    info->top_down = height < 0;
    return 1;
}

/* The coordinates must be within a successfully parsed image. */
static inline uint32_t os_bmp24_pixel(const uint8_t *bytes,
        const os_bmp24_info_t *info, uint32_t x, uint32_t y) {
    uint32_t row = info->top_down ? y : info->height - 1U - y;
    const uint8_t *bgr = bytes + info->pixel_offset +
        (size_t)row * info->row_stride + (size_t)x * 3U;
    return 0xff000000U | ((uint32_t)bgr[2] << 16U) |
        ((uint32_t)bgr[1] << 8U) | bgr[0];
}

#endif
