#ifndef OS_IMAGE_VIEW_H
#define OS_IMAGE_VIEW_H

#include <stdint.h>

typedef struct {
    int32_t x, y, pan_x, pan_y;
    uint32_t width, height;
    uint32_t clip_x, clip_y, clip_width, clip_height;
} os_image_view_layout_t;

/* Coordinates are relative to the viewport. Pan is measured in display pixels. */
static inline int os_image_view_layout(uint32_t image_width, uint32_t image_height,
    uint32_t viewport_width, uint32_t viewport_height, uint32_t zoom,
    int32_t pan_x, int32_t pan_y, os_image_view_layout_t *out) {
    if (!out || !image_width || !image_height || !viewport_width || !viewport_height ||
        viewport_width > 16384U || viewport_height > 16384U ||
        (zoom != 1U && zoom != 2U && zoom != 4U && zoom != 8U)) return 0;
    uint32_t width = viewport_width, height = viewport_height;
    if ((uint64_t)width * image_height > (uint64_t)height * image_width)
        width = (uint32_t)((uint64_t)height * image_width / image_height);
    else
        height = (uint32_t)((uint64_t)width * image_height / image_width);
    if (!width) width = 1;
    if (!height) height = 1;
    width *= zoom;
    height *= zoom;
    int32_t center_x = ((int32_t)viewport_width - (int32_t)width) / 2;
    int32_t center_y = ((int32_t)viewport_height - (int32_t)height) / 2;
    int32_t min_x = width > viewport_width ? (int32_t)viewport_width - (int32_t)width : center_x;
    int32_t min_y = height > viewport_height ? (int32_t)viewport_height - (int32_t)height : center_y;
    int32_t max_x = width > viewport_width ? 0 : center_x;
    int32_t max_y = height > viewport_height ? 0 : center_y;
    int64_t x = (int64_t)center_x + pan_x, y = (int64_t)center_y + pan_y;
    if (x < min_x) x = min_x;
    if (x > max_x) x = max_x;
    if (y < min_y) y = min_y;
    if (y > max_y) y = max_y;
    out->x = (int32_t)x;
    out->y = (int32_t)y;
    out->pan_x = out->x - center_x;
    out->pan_y = out->y - center_y;
    out->width = width;
    out->height = height;
    out->clip_x = x < 0 ? 0U : (uint32_t)x;
    out->clip_y = y < 0 ? 0U : (uint32_t)y;
    int64_t right = x + width, bottom = y + height;
    if (right > viewport_width) right = viewport_width;
    if (bottom > viewport_height) bottom = viewport_height;
    out->clip_width = (uint32_t)right - out->clip_x;
    out->clip_height = (uint32_t)bottom - out->clip_y;
    return 1;
}

static inline uint32_t os_image_view_source(uint32_t coordinate, int32_t origin,
    uint32_t display_size, uint32_t image_size) {
    return (uint32_t)((uint64_t)((int64_t)coordinate - origin) * image_size / display_size);
}

#endif
