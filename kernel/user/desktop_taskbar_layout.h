#ifndef OS_DESKTOP_TASKBAR_LAYOUT_H
#define OS_DESKTOP_TASKBAR_LAYOUT_H

#include <stdint.h>

/* Keep the launcher and workspace control on the left and the status area on
 * the right. Center the application buttons in the remaining space. */
static inline int os_taskbar_compact_layout(uint32_t width, uint32_t height,
        uint32_t count, uint32_t *start, uint32_t *button_width, uint32_t *gap) {
    if (width < 640U || height < 240U || !start || !button_width || !gap)
        return 0;
    const uint32_t left = 96U, right = width - 152U;
    *start = left;
    *button_width = 0;
    *gap = count > 1U ? 4U : 0U;
    if (!count) return 1;
    uint64_t gaps = (uint64_t)(count - 1U) * *gap;
    uint32_t available = right - left;
    if (gaps >= available) return 1;
    *button_width = (available - (uint32_t)gaps) / count;
    if (*button_width > 48U) *button_width = 48U;
    uint32_t total = count * *button_width + (uint32_t)gaps;
    uint32_t centered = (width - total) / 2U;
    if (centered < left) centered = left;
    if (centered > right - total) centered = right - total;
    *start = centered;
    return 1;
}

#endif
