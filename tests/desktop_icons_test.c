#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "../kernel/user/os_desktop_icons.h"

int main(void) {
    uint32_t pixels[40U * 40U + 2U];
    const uint32_t background = 0xff172330U;
    for (size_t i = 0; i < sizeof(pixels) / sizeof(pixels[0]); ++i)
        pixels[i] = background;
    assert(os_desktop_icon_index(OS_APP_ENTRY_FILE_MANAGER) == 5U);
    assert(os_desktop_icon_index(OS_APP_ENTRY_SETTINGS) == 2U);
    assert(os_desktop_icon_index(OS_APP_ENTRY_IMAGE_VIEWER) == 11U);
    assert(os_desktop_icon_index(UINT64_MAX) == 0U);
    os_desktop_icon_draw(pixels + 1, 40, 40, OS_APP_ENTRY_FILE_MANAGER, 4, 4, 32);
    size_t changed = 0;
    for (size_t i = 1; i <= 40U * 40U; ++i) changed += pixels[i] != background;
    assert(changed > 500U && changed < 1024U);
    os_desktop_icon_draw(pixels + 1, 40, 40, OS_APP_ENTRY_CLOCK, 38, 38, 32);
    os_desktop_icon_draw(pixels + 1, 40, 40, UINT64_MAX, 40, 40, 0);
    assert(pixels[0] == background && pixels[40U * 40U + 1U] == background);
    puts("Desktop icon tests PASS");
    return 0;
}
