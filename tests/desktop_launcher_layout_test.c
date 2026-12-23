#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "../kernel/user/desktop_launcher_layout.h"

int main(void) {
    assert(os_launcher_grid_capacity_rows(480, 48, 48) == 4);
    assert(os_launcher_wide_height(800, 48, 48, 11) == 332);
    assert(os_launcher_wide_height(800, 48, 48, 0) == 164);
    assert(os_launcher_wide_height(800, 48, 48, 4) == 164);
    assert(os_launcher_wide_height(800, 48, 48, 5) == 248);
    for (uint32_t height = 480; height <= 2160; ++height) {
        for (uint32_t count = 0; count < 100; ++count) {
            uint32_t panel = os_launcher_wide_height(height, 48, 48, count);
            assert(panel + 48 + 4 <= height);
            assert((panel - 4 - 48) / 36 > 0);
            assert(os_launcher_grid_capacity_rows(height, 48, 48) <= 4);
        }
    }
    puts("Desktop launcher layout PASS");
    return 0;
}
