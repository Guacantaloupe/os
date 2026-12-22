#ifndef OS_PS2_MOUSE_H
#define OS_PS2_MOUSE_H

#include <stdint.h>

/* The PS/2 header carries the ninth bit of each signed displacement. */
static inline int32_t ps2_mouse_delta(uint8_t value, uint8_t flags,
                                      uint8_t sign_mask) {
    return (int32_t)value - ((flags & sign_mask) ? 256 : 0);
}

/* Overflow loses the exact displacement. Keep the direction and the other
 * axis, using the largest representable displacement for the overflowed axis. */
static inline int32_t ps2_mouse_axis_delta(uint8_t value, uint8_t flags,
                                           uint8_t sign_mask,
                                           uint8_t overflow_mask) {
    if (flags & overflow_mask)
        return (flags & sign_mask) ? -256 : 255;
    return ps2_mouse_delta(value, flags, sign_mask);
}

#endif
