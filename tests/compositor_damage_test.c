#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../kernel/user/compositor_damage.h"

#define WIDTH 31U
#define HEIGHT 19U

static uint32_t random_state = 0x317ab42U;
static uint32_t next_random(void) {
    random_state = random_state * 1664525U + 1013904223U;
    return random_state;
}

int main(void) {
    uint32_t previous[HEIGHT][WIDTH] = {{0}};
    uint32_t output[HEIGHT][WIDTH] = {{0}};
    uint32_t expected[HEIGHT][WIDTH] = {{0}};
    for (unsigned frame = 0; frame < 1000U; ++frame) {
        os_compositor_damage_t damage = {0};
        uint32_t left = WIDTH, top = HEIGHT, right = 0, bottom = 0;
        for (uint32_t y = 0; y < HEIGHT; ++y) {
            for (uint32_t x = 0; x < WIDTH; ++x) {
                uint32_t pixel = expected[y][x];
                if (frame && next_random() % (frame % 23U + 1U) == 0)
                    pixel = next_random();
                if (pixel != expected[y][x]) {
                    if (x < left) left = x;
                    if (y < top) top = y;
                    if (x + 1U > right) right = x + 1U;
                    if (y + 1U > bottom) bottom = y + 1U;
                }
                expected[y][x] = pixel;
                os_compositor_damage_update(&damage, &previous[y][x], pixel, x, y);
            }
        }
        assert(!!damage.changed == (right != 0));
        if (damage.changed) {
            assert(damage.left == left && damage.top == top);
            assert(damage.right == right && damage.bottom == bottom);
            for (uint32_t y = damage.top; y < damage.bottom; ++y)
                memcpy(&output[y][damage.left], &previous[y][damage.left],
                    (damage.right - damage.left) * sizeof(uint32_t));
        }
        assert(!memcmp(output, expected, sizeof(output)));
    }
    puts("Compositor damage bounds and framebuffer replay PASS");
    return 0;
}
