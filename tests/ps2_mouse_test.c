#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "../kernel/src/input/ps2_mouse.h"

int main(void) {
    const int32_t expected[] = {0, 1, 127, 128, 255, -1, -128, -129, -256};
    for (unsigned i = 0; i < sizeof(expected) / sizeof(expected[0]); ++i) {
        int32_t delta = expected[i];
        uint8_t value = (uint8_t)delta;
        uint8_t x_flags = delta < 0 ? 0x10U : 0;
        uint8_t y_flags = delta < 0 ? 0x20U : 0;
        assert(ps2_mouse_delta(value, x_flags, 0x10U) == delta);
        assert(-ps2_mouse_delta(value, y_flags, 0x20U) == -delta);
    }
    assert(ps2_mouse_axis_delta(0, 0x40U, 0x10U, 0x40U) == 255);
    assert(ps2_mouse_axis_delta(0, 0x50U, 0x10U, 0x40U) == -256);
    assert(ps2_mouse_axis_delta(17, 0x40U, 0x20U, 0x80U) == 17);
    puts("PS/2 mouse displacement PASS");
    return 0;
}
