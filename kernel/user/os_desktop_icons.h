#ifndef OS_DESKTOP_ICONS_H
#define OS_DESKTOP_ICONS_H

#include <stddef.h>
#include <stdint.h>
#include "../include/abi/os_app_catalog.h"
#include "os_desktop_icon_data.h"

/* Icon selection uses OS catalog entries. Client titles and app IDs are
 * presentation metadata and never select a system application's icon. */
static inline uint32_t os_desktop_icon_index(uint64_t entry) {
    switch (entry) {
    case OS_APP_ENTRY_WELCOME: return 1U;
    case OS_APP_ENTRY_SETTINGS: return 2U;
    case OS_APP_ENTRY_CLIPBOARD_EXAMPLE: return 3U;
    case OS_APP_ENTRY_TEXT_VIEWER: return 4U;
    case OS_APP_ENTRY_FILE_MANAGER: return 5U;
    case OS_APP_ENTRY_CLOCK: return 6U;
    case OS_APP_ENTRY_TASK_MANAGER: return 7U;
    case OS_APP_ENTRY_TERMINAL: return 8U;
    case OS_APP_ENTRY_NOTIFICATION_CENTER: return 9U;
    case OS_APP_ENTRY_IMAGE_VIEWER: return 11U;
#ifdef OS_APP_ENTRY_HELLO
    case OS_APP_ENTRY_HELLO: return 10U;
#endif
    default: return 0U;
    }
}

/* The atlas contains premultiplied ARGB pixels. Clip at framebuffer edges. */
static inline void os_desktop_icon_draw_index(uint32_t *pixels, uint32_t width,
                                        uint32_t height, uint32_t index,
                                        uint32_t x, uint32_t y, uint32_t size) {
    if (!pixels || !size || x >= width || y >= height) return;
    if (index >= sizeof(os_desktop_icon_pixels) / sizeof(os_desktop_icon_pixels[0])) index = 0;
    const uint32_t *source = os_desktop_icon_pixels[index];
    for (uint32_t dy = 0; dy < size && dy < height - y; ++dy) {
        uint32_t sy = (uint64_t)dy * OS_DESKTOP_ICON_SIZE / size;
        for (uint32_t dx = 0; dx < size && dx < width - x; ++dx) {
            uint32_t sx = (uint64_t)dx * OS_DESKTOP_ICON_SIZE / size;
            uint32_t icon = source[sy * OS_DESKTOP_ICON_SIZE + sx];
            uint32_t alpha = icon >> 24;
            if (!alpha) continue;
            size_t pos = (size_t)(y + dy) * width + x + dx;
            uint32_t below = pixels[pos], result = 0xff000000U;
            for (uint32_t shift = 0; shift <= 16U; shift += 8U) {
                uint32_t channel = ((icon >> shift) & 255U) +
                    (((below >> shift) & 255U) * (255U - alpha) + 127U) / 255U;
                if (channel > 255U) channel = 255U;
                result |= channel << shift;
            }
            pixels[pos] = result;
        }
    }
}

static inline void os_desktop_icon_draw(uint32_t *pixels, uint32_t width,
    uint32_t height, uint64_t entry, uint32_t x, uint32_t y, uint32_t size) {
    os_desktop_icon_draw_index(pixels, width, height, os_desktop_icon_index(entry), x, y, size);
}

static inline void os_desktop_file_icon_draw(uint32_t *pixels, uint32_t width,
    uint32_t height, int directory, uint32_t x, uint32_t y, uint32_t size) {
    os_desktop_icon_draw_index(pixels, width, height, directory ? 5U : 4U, x, y, size);
}

#endif
