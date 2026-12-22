#ifndef OS_COMPOSITOR_DAMAGE_H
#define OS_COMPOSITOR_DAMAGE_H

#include <stdint.h>

/* Half-open bounds of changed pixels in a single output frame. */
typedef struct {
    uint32_t left, top, right, bottom;
    int changed;
} os_compositor_damage_t;

static inline void os_compositor_damage_add(os_compositor_damage_t *damage,
                                             uint32_t x, uint32_t y) {
    if (!damage->changed) {
        damage->left = x;
        damage->top = y;
        damage->right = x + 1U;
        damage->bottom = y + 1U;
        damage->changed = 1;
        return;
    }
    if (x < damage->left) damage->left = x;
    if (y < damage->top) damage->top = y;
    if (x >= damage->right) damage->right = x + 1U;
    if (y >= damage->bottom) damage->bottom = y + 1U;
}

static inline void os_compositor_damage_update(os_compositor_damage_t *damage,
        uint32_t *destination, uint32_t pixel, uint32_t x, uint32_t y) {
    if (*destination == pixel) return;
    *destination = pixel;
    os_compositor_damage_add(damage, x, y);
}

#endif
