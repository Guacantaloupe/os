#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "../kernel/user/desktop_taskbar_layout.h"

int main(void) {
    uint32_t start, button, gap;
    assert(!os_taskbar_compact_layout(639, 800, 1, &start, &button, &gap));
    assert(!os_taskbar_compact_layout(1280, 239, 1, &start, &button, &gap));
    assert(!os_taskbar_compact_layout(1280, 800, 1, NULL, &button, &gap));
    assert(os_taskbar_compact_layout(1280, 800, 3, &start, &button, &gap));
    assert(start == 564 && button == 48 && gap == 4);
    for (uint32_t width = 640; width <= 3840; width += 40) {
        for (uint32_t count = 1; count <= 32; ++count) {
            assert(os_taskbar_compact_layout(width, 800, count, &start, &button, &gap));
            uint32_t end = start + count * button + (count - 1) * gap;
            assert(start >= 96 && end <= width - 152 && button > 0 && button <= 48);
        }
    }
    assert(os_taskbar_compact_layout(640, 240, 0, &start, &button, &gap));
    assert(!button && !gap);
    assert(os_taskbar_compact_layout(640, 240, UINT32_MAX, &start, &button, &gap));
    assert(!button);
    puts("Desktop taskbar layout PASS");
    return 0;
}
