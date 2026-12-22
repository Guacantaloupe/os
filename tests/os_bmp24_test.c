#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../kernel/user/os_bmp24.h"
#include "../kernel/user/os_image_cover.h"

static void le32(uint8_t *p, uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (i * 8U));
}

int main(void) {
    uint8_t bmp[70] = {0};
    bmp[0] = 'B'; bmp[1] = 'M'; le32(bmp + 2, sizeof(bmp));
    le32(bmp + 10, 54); le32(bmp + 14, 40); le32(bmp + 18, 2);
    le32(bmp + 22, 2); bmp[26] = 1; bmp[28] = 24;
    /* Two padded BGR rows, stored bottom first. */
    bmp[54] = 255; bmp[58] = 255;
    bmp[62 + 2] = 255; bmp[65 + 1] = 255;
    os_bmp24_info_t image;
    assert(os_bmp24_parse(bmp, sizeof(bmp), &image));
    assert(image.width == 2 && image.height == 2 && image.row_stride == 8);
    assert(!image.top_down);
    assert(os_bmp24_pixel(bmp, &image, 0, 0) == 0xffff0000U);
    assert(os_bmp24_pixel(bmp, &image, 1, 0) == 0xff00ff00U);
    assert(os_bmp24_pixel(bmp, &image, 0, 1) == 0xff0000ffU);
    assert(os_bmp24_pixel(bmp, &image, 1, 1) == 0xff00ff00U);
    le32(bmp + 22, (uint32_t)-2);
    assert(os_bmp24_parse(bmp, sizeof(bmp), &image) && image.top_down);
    assert(os_bmp24_pixel(bmp, &image, 0, 0) == 0xff0000ffU);
    assert(!os_bmp24_parse(bmp, sizeof(bmp) - 1U, &image));
    le32(bmp + 10, 69);
    assert(!os_bmp24_parse(bmp, sizeof(bmp), &image));
    le32(bmp + 10, 54); le32(bmp + 18, 0xffffffffU);
    assert(!os_bmp24_parse(bmp, sizeof(bmp), &image));
    le32(bmp + 18, 2); le32(bmp + 22, 0x80000000U);
    assert(!os_bmp24_parse(bmp, sizeof(bmp), &image));
    le32(bmp + 22, 2); le32(bmp + 30, 1);
    assert(!os_bmp24_parse(bmp, sizeof(bmp), &image));
    assert(!os_bmp24_parse(NULL, sizeof(bmp), &image));
    os_image_cover_t cover;
    assert(!os_image_cover_init(&cover, 0, 2, 1280, 800));
    assert(os_image_cover_init(&cover, 2, 2, 1280, 800));
    assert(os_image_cover_x(&cover, 0) == 0 && os_image_cover_x(&cover, 1279) == 1);
    assert(os_image_cover_y(&cover, 0) == 0 && os_image_cover_y(&cover, 799) == 1);
    for (uint32_t sw = 1; sw <= 64; ++sw)
        for (uint32_t sh = 1; sh <= 64; ++sh) {
            assert(os_image_cover_init(&cover, sw, sh, 113, 79));
            for (uint32_t x = 0; x < 113; ++x) assert(os_image_cover_x(&cover, x) < sw);
            for (uint32_t y = 0; y < 79; ++y) assert(os_image_cover_y(&cover, y) < sh);
        }
    puts("BMP validation, orientation and pixel decoding PASS");
    return 0;
}
