#include <assert.h>
#include <stdio.h>
#include "../kernel/user/desktop_launcher_sections.h"

int main(void) {
    desktop_launcher_sections_t sections;
    desktop_launcher_sections_build(&sections, NULL, 0, NULL, 0, 0);
    assert(desktop_launcher_sections_height(&sections) == 0);
    assert(desktop_launcher_sections_visible(&sections,
        DESKTOP_LAUNCHER_SECTION_PINNED) == 0);

    int32_t pinned[] = {6, 3, 9};
    int32_t recent[] = {1, 2, 3, 4, 5};
    desktop_launcher_sections_build(&sections, pinned, 3, recent, 5, 384);
    assert(sections.pinned_count == 3 && sections.pinned_rows == 1);
    assert(sections.recent_count == 5 && sections.recent_rows == 2);
    assert(sections.pinned_height == 112 && sections.recent_height == 196);
    assert(desktop_launcher_sections_height(&sections) == 308);
    assert(desktop_launcher_sections_visible(&sections,
        DESKTOP_LAUNCHER_SECTION_PINNED) == 3);
    assert(desktop_launcher_sections_visible(&sections,
        DESKTOP_LAUNCHER_SECTION_RECENT) == 5);
    assert(desktop_launcher_sections_visible(&sections,
        DESKTOP_LAUNCHER_SECTION_APPS) == 0);

    uint32_t section = 0, cell = 0;
    int32_t app = -1;
    assert(desktop_launcher_sections_hit(&sections, 20, 0, &section, &app, &cell) == 0);
    assert(desktop_launcher_sections_hit(&sections, 28, 0, &section, &app, &cell));
    assert(section == DESKTOP_LAUNCHER_SECTION_PINNED && app == 6 && cell == 0);
    assert(desktop_launcher_sections_hit(&sections, 110, 2, &section, &app, &cell));
    assert(section == DESKTOP_LAUNCHER_SECTION_PINNED && app == 9 && cell == 2);
    /* The recent heading precedes its cells. */
    assert(desktop_launcher_sections_hit(&sections, 120, 0, &section, &app, &cell) == 0);
    assert(desktop_launcher_sections_hit(&sections, 182, 3, &section, &app, &cell));
    assert(section == DESKTOP_LAUNCHER_SECTION_RECENT && app == 4 && cell == 3);
    assert(desktop_launcher_sections_hit(&sections, 234, 0, &section, &app, &cell));
    assert(section == DESKTOP_LAUNCHER_SECTION_RECENT && app == 5 && cell == 4);
    /* Columns past the fourth or cells past the stored count are rejected. */
    assert(desktop_launcher_sections_hit(&sections, 234, 1, &section, &app, &cell) == 0);
    assert(desktop_launcher_sections_hit(&sections, 234, 4, &section, &app, &cell) == 0);
    assert(desktop_launcher_sections_hit(&sections, 308, 0, &section, &app, &cell) == 0);
    assert(desktop_launcher_sections_find(&sections,
        DESKTOP_LAUNCHER_SECTION_PINNED, 3) == 1);
    assert(desktop_launcher_sections_find(&sections,
        DESKTOP_LAUNCHER_SECTION_RECENT, 5) == 4);
    assert(desktop_launcher_sections_find(&sections,
        DESKTOP_LAUNCHER_SECTION_PINNED, 7) == -1);

    /* With no room for the second recent row it is stored but not visible. */
    desktop_launcher_sections_build(&sections, pinned, 3, recent, 5, 300);
    assert(sections.pinned_height == 112 && sections.recent_rows == 1);
    assert(sections.recent_height == 112);
    assert(desktop_launcher_sections_visible(&sections,
        DESKTOP_LAUNCHER_SECTION_RECENT) == 4);
    assert(desktop_launcher_sections_hit(&sections, 234, 0, &section, &app, &cell) == 0);
    assert(desktop_launcher_sections_hit(&sections, 224, 0, &section, &app, &cell) == 0);

    /* Pinned entries win a tight budget; a partial row is never drawn. */
    desktop_launcher_sections_build(&sections, pinned, 3, recent, 5, 200);
    assert(sections.pinned_height == 112 && sections.recent_height == 0);
    assert(sections.recent_rows == 0);
    desktop_launcher_sections_build(&sections, pinned, 3, recent, 5, 100);
    assert(sections.pinned_height == 0 && sections.recent_height == 0);
    desktop_launcher_sections_build(&sections, pinned, 3, recent, 5, 111);
    assert(sections.pinned_height == 0);

    int32_t many_pinned[DESKTOP_DOCK_PIN_LIMIT];
    int32_t many_recent[DESKTOP_RECENT_APP_LIMIT];
    for (uint32_t i = 0; i < DESKTOP_DOCK_PIN_LIMIT; ++i)
        many_pinned[i] = (int32_t)i;
    for (uint32_t i = 0; i < DESKTOP_RECENT_APP_LIMIT; ++i)
        many_recent[i] = (int32_t)(100 + i);
    desktop_launcher_sections_build(&sections, many_pinned, DESKTOP_DOCK_PIN_LIMIT,
                                    many_recent, DESKTOP_RECENT_APP_LIMIT, 500);
    assert(sections.pinned_rows == 3 && sections.pinned_height == 280);
    assert(sections.recent_rows == 2 && sections.recent_height == 196);
    assert(desktop_launcher_sections_height(&sections) == 476);
    assert(desktop_launcher_sections_visible(&sections,
        DESKTOP_LAUNCHER_SECTION_RECENT) == 8);
    desktop_launcher_sections_build(&sections, many_pinned, DESKTOP_DOCK_PIN_LIMIT,
                                    many_recent, DESKTOP_RECENT_APP_LIMIT, 384);
    assert(sections.pinned_rows == 3 && sections.pinned_height == 280);
    assert(sections.recent_rows == 0 && sections.recent_height == 0);

    /* Bounds: extra passed entries are ignored, negative indices skipped. */
    int32_t extras[] = {-1, 2, -1, 3};
    desktop_launcher_sections_build(&sections, extras, 4, extras, 4, 300);
    assert(sections.pinned_count == 2 && sections.pinned[0] == 2 &&
           sections.pinned[1] == 3);
    assert(sections.recent_count == 2 && sections.recent_rows == 1);
    desktop_launcher_sections_build(&sections, many_pinned, 999,
                                    many_recent, 999, 500);
    assert(sections.pinned_count == DESKTOP_DOCK_PIN_LIMIT);
    assert(sections.recent_count == DESKTOP_RECENT_APP_LIMIT);
    desktop_launcher_sections_build(NULL, pinned, 3, recent, 5, 384);
    puts("Desktop launcher sections tests PASS");
    return 0;
}
