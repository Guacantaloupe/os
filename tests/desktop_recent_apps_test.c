#include <assert.h>
#include <stdio.h>
#include "../kernel/user/desktop_recent_apps.h"

int main(void) {
    desktop_recent_apps_t recent = {0};
    assert(!desktop_recent_apps_valid(&recent));
    assert(desktop_recent_apps_record(&recent, 0) == -1);
    assert(desktop_recent_apps_record(NULL, 7) == -1);
    assert(desktop_recent_apps_record(&recent, 7) == 0);
    assert(desktop_recent_apps_valid(&recent) && recent.generation == 1);
    assert(recent.count == 1 && recent.entries[0] == 7 && !recent.entries[1]);
    assert(desktop_recent_apps_record(&recent, 9) == 0);
    assert(desktop_recent_apps_record(&recent, 7) == 0);
    assert(recent.count == 2 && recent.entries[0] == 7 &&
           recent.entries[1] == 9 && !recent.entries[2]);
    assert(recent.generation == 3);
    assert(desktop_recent_apps_index(&recent, 9) == 1);
    assert(desktop_recent_apps_index(&recent, 8) == -1);
    assert(desktop_recent_apps_index(&recent, 0) == -1);

    /* A full list evicts the least recent entry and never exceeds its bound. */
    for (uint64_t i = 100; recent.count < DESKTOP_RECENT_APP_LIMIT; ++i)
        assert(desktop_recent_apps_record(&recent, i) == 0);
    assert(recent.count == DESKTOP_RECENT_APP_LIMIT);
    assert(desktop_recent_apps_record(&recent, 1000) == 0);
    assert(recent.count == DESKTOP_RECENT_APP_LIMIT);
    assert(recent.entries[0] == 1000 && recent.entries[1] == 105);
    for (uint32_t i = 1; i < recent.count; ++i)
        assert(recent.entries[i] != 9);
    assert(desktop_recent_apps_valid(&recent));

    /* Repeating the newest entry keeps its generation but not its count. */
    uint32_t count = recent.count;
    desktop_recent_apps_t duplicate = recent;
    assert(desktop_recent_apps_record(&duplicate, 1000) == 0);
    assert(duplicate.count == count && duplicate.entries[0] == 1000);
    assert(duplicate.generation == recent.generation + 1U);
    assert(desktop_recent_apps_valid(&duplicate));

    desktop_recent_apps_t bad = recent;
    bad.entries[0] ^= 1;
    assert(!desktop_recent_apps_valid(&bad));
    bad = recent;
    bad.count = DESKTOP_RECENT_APP_LIMIT + 1U;
    bad.checksum = desktop_recent_apps_checksum(&bad);
    assert(!desktop_recent_apps_valid(&bad));
    bad = recent;
    bad.entries[1] = bad.entries[0];
    bad.checksum = desktop_recent_apps_checksum(&bad);
    assert(!desktop_recent_apps_valid(&bad));
    bad = recent;
    bad.reserved = 1;
    bad.checksum = desktop_recent_apps_checksum(&bad);
    assert(!desktop_recent_apps_valid(&bad));
    desktop_recent_apps_t small = {0};
    assert(desktop_recent_apps_record(&small, 1) == 0);
    small.entries[small.count] = 123;
    small.checksum = desktop_recent_apps_checksum(&small);
    assert(!desktop_recent_apps_valid(&small));

    recent.generation = UINT64_MAX;
    assert(desktop_recent_apps_record(&recent, 5) == -1);
    puts("Desktop recent apps tests PASS");
    return 0;
}
