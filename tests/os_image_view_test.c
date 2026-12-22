#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include "../kernel/user/os_image_view.h"

int main(void) {
    os_image_view_layout_t v;
    assert(os_image_view_layout(128, 64, 296, 120, 1, 50, -50, &v));
    assert(v.width == 240 && v.height == 120 && v.x == 28 && v.y == 0);
    assert(v.pan_x == 0 && v.pan_y == 0 && v.clip_width == 240);
    assert(os_image_view_layout(128, 64, 296, 120, 2, 0, 0, &v));
    assert(v.width == 480 && v.height == 240 && v.x == -92 && v.y == -60);
    assert(v.clip_x == 0 && v.clip_y == 0 && v.clip_width == 296 && v.clip_height == 120);
    assert(os_image_view_source(0, v.x, v.width, 128) == 24);
    assert(os_image_view_source(295, v.x, v.width, 128) == 103);
    assert(os_image_view_layout(128, 64, 296, 120, 8, INT_MIN, INT_MAX, &v));
    assert(v.x == 296 - (int32_t)v.width && v.y == 0);
    assert(os_image_view_source(295, v.x, v.width, 128) == 127);
    assert(os_image_view_layout(1, 8192, 240, 100, 8, 50, 0, &v));
    assert(v.width == 8 && v.x == 116 && v.clip_width == 8);
    assert(!os_image_view_layout(0, 1, 1, 1, 1, 0, 0, &v));
    assert(!os_image_view_layout(1, 1, 1, 1, 3, 0, 0, &v));
    assert(!os_image_view_layout(1, 1, 16385, 1, 1, 0, 0, &v));
    puts("Image view layout PASS");
    return 0;
}
