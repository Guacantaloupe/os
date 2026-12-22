#include <assert.h>
#include <stdio.h>
#include "../kernel/user/desktop_dock_pins.h"

int main(void) {
    desktop_dock_pins_t pins = {0};
    assert(!desktop_dock_pins_valid(&pins));
    assert(desktop_dock_pins_toggle(&pins, 7) == 0);
    assert(desktop_dock_pins_valid(&pins) && pins.generation == 1);
    assert(desktop_dock_pins_toggle(&pins, 9) == 0);
    assert(desktop_dock_pins_toggle(&pins, 7) == 0);
    assert(pins.count == 1 && pins.entries[0] == 9 && !pins.entries[1]);
    assert(desktop_dock_pins_valid(&pins));
    desktop_dock_pins_t bad = pins;
    bad.entries[0] ^= 1;
    assert(!desktop_dock_pins_valid(&bad));
    bad = pins;
    bad.entries[1] = 9;
    bad.count = 2;
    bad.checksum = desktop_dock_pins_checksum(&bad);
    assert(!desktop_dock_pins_valid(&bad));
    for (uint64_t i = 100; pins.count < DESKTOP_DOCK_PIN_LIMIT; ++i)
        assert(desktop_dock_pins_toggle(&pins, i) == 0);
    assert(desktop_dock_pins_toggle(&pins, 999) == -1);
    assert(desktop_dock_pins_toggle(&pins, 0) == -1);
    pins.generation = UINT64_MAX;
    assert(desktop_dock_pins_toggle(&pins, 9) == -1);
    puts("Desktop dock pins tests PASS");
    return 0;
}
