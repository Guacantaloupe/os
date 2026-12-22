#ifndef OS_IMAGE_COVER_H
#define OS_IMAGE_COVER_H

#include <stdint.h>

/* Centered cover sampling for bounded image and display dimensions. */
typedef struct {
    uint64_t denominator, step, x_offset, y_offset;
} os_image_cover_t;

static inline int os_image_cover_init(os_image_cover_t *cover,
        uint32_t source_width, uint32_t source_height,
        uint32_t width, uint32_t height) {
    if (!cover || !source_width || !source_height || source_width > 8192U ||
        source_height > 8192U || !width || !height) return 0;
    uint64_t sw = (uint64_t)source_width * height;
    uint64_t sh = (uint64_t)source_height * width;
    cover->x_offset = cover->y_offset = 0;
    if (sw > sh) {
        cover->denominator = (uint64_t)height * 2U;
        cover->step = source_height;
        cover->x_offset = sw - sh;
    } else {
        cover->denominator = (uint64_t)width * 2U;
        cover->step = source_width;
        cover->y_offset = sh - sw;
    }
    return 1;
}

static inline uint32_t os_image_cover_x(const os_image_cover_t *cover, uint32_t x) {
    return (uint32_t)((cover->x_offset + ((uint64_t)x * 2U + 1U) * cover->step) /
                      cover->denominator);
}

static inline uint32_t os_image_cover_y(const os_image_cover_t *cover, uint32_t y) {
    return (uint32_t)((cover->y_offset + ((uint64_t)y * 2U + 1U) * cover->step) /
                      cover->denominator);
}

#endif
