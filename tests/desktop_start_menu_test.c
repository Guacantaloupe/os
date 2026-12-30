#include <assert.h>
#include <stdio.h>
#include "../kernel/user/desktop_start_menu.h"

static void test_layout_home(void) {
    desktop_start_menu_layout_t layout;
    desktop_start_menu_layout(&layout, 1024, 768, 48, 3, 4, 0, 0, 3);

    assert(layout.x == 192 && layout.y == 112);
    assert(layout.width == 640 && layout.height == 600);
    assert(layout.search_x == 208 && layout.search_y == 128);
    assert(layout.search_width == 608 && layout.search_height == 40);
    assert(layout.content_x == 208 && layout.content_y == 184);
    assert(layout.content_width == 608 && layout.content_height == 480);
    assert(layout.footer_y == 664 && layout.footer_height == 48);
    assert(layout.pin_columns == 6 && layout.pin_cell_width == 101);
    assert(layout.pinned_rows == 1 && layout.pinned_visible == 3);
    assert(layout.pinned_top == 212);
    assert(layout.recommended_heading_y == 300);
    assert(layout.recommended_rows == 2 && layout.recommended_visible == 4);
    assert(layout.recommended_top == 328);
    assert(layout.list_visible_rows == 0);

    desktop_start_menu_hit_t hit;
    desktop_start_menu_hit(&layout, 258, 256, &hit);
    assert(hit.region == DESKTOP_START_MENU_HIT_PINNED && hit.index == 0);
    desktop_start_menu_hit(&layout, 460, 256, &hit);
    assert(hit.region == DESKTOP_START_MENU_HIT_PINNED && hit.index == 2);
    desktop_start_menu_hit(&layout, 561, 256, &hit);
    assert(hit.region == DESKTOP_START_MENU_HIT_PANEL);
    desktop_start_menu_hit(&layout, 612, 412, &hit);
    assert(hit.region == DESKTOP_START_MENU_HIT_RECOMMENDED && hit.index == 3);
    desktop_start_menu_hit(&layout, 270, 688, &hit);
    assert(hit.region == DESKTOP_START_MENU_HIT_ALL_APPS_BUTTON);
    desktop_start_menu_hit(&layout, 780, 688, &hit);
    assert(hit.region == DESKTOP_START_MENU_HIT_LOCK_BUTTON);
    desktop_start_menu_hit(&layout, 500, 688, &hit);
    assert(hit.region == DESKTOP_START_MENU_HIT_PANEL);
    desktop_start_menu_hit(&layout, 500, 148, &hit);
    assert(hit.region == DESKTOP_START_MENU_HIT_SEARCH);
    desktop_start_menu_hit(&layout, 0, 0, &hit);
    assert(hit.region == DESKTOP_START_MENU_HIT_OUTSIDE);

    /* A click in a cell that is not visible (the fourth pin) stays inert. */
    desktop_start_menu_hit(&layout, 258 + 3 * 101, 256, &hit);
    assert(hit.region == DESKTOP_START_MENU_HIT_PANEL);
}

static void test_layout_list_modes(void) {
    desktop_start_menu_layout_t layout;
    desktop_start_menu_layout(&layout, 1024, 768, 48, 3, 4, 5, 0, 7);
    assert(layout.list_top == 212 && layout.list_row_height == 44);
    assert(layout.list_visible_rows == 10 && layout.list_total == 7);
    assert(desktop_start_menu_list_mode(&layout));

    desktop_start_menu_hit_t hit;
    desktop_start_menu_hit(&layout, 300, 340, &hit);
    assert(hit.region == DESKTOP_START_MENU_HIT_LIST && hit.index == 2);
    /* The Pinned grid is replaced by search results while a query is active. */
    desktop_start_menu_hit(&layout, 258, 256, &hit);
    assert(hit.region == DESKTOP_START_MENU_HIT_LIST && hit.index == 1);

    desktop_start_menu_layout(&layout, 1024, 768, 48, 3, 4, 0, 1, 120);
    assert(desktop_start_menu_list_mode(&layout));
    assert(layout.list_visible_rows == 10);
    assert(layout.pinned_visible == 0 && layout.recommended_visible == 0);
    desktop_start_menu_hit(&layout, 300, 212, &hit);
    assert(hit.region == DESKTOP_START_MENU_HIT_LIST && hit.index == 0);
    desktop_start_menu_hit(&layout, 300, 212 + 10 * 44, &hit);
    assert(hit.region == DESKTOP_START_MENU_HIT_PANEL);
}

static void test_geometry_bounds(void) {
    desktop_start_menu_layout_t layout;
    desktop_start_menu_hit_t hit;
    desktop_start_menu_layout(&layout, 640, 480, 48, 3, 4, 0, 0, 3);
    assert(layout.x == 8 && layout.y == 8);
    assert(layout.width == 624 && layout.height == 416);
    assert(layout.y + layout.height == 424);
    assert(layout.y + layout.height <= 480 - 48);

    /* The QEMU acceptance display is 1280x800. The footer All apps centre
     * (398,720) must remain inside the button even though the 960x620 File
     * Manager window underneath also covers that point. */
    desktop_start_menu_layout(&layout, 1280, 800, 48, 3, 1, 0, 0, 12);
    assert(layout.x == 320 && layout.y == 144);
    assert(layout.width == 640 && layout.height == 600);
    assert(layout.footer_y == 696);
    assert(layout.all_apps_x == 328 && layout.all_apps_y == 696);
    assert(layout.all_apps_width == 140);
    desktop_start_menu_hit(&layout, 398, 720, &hit);
    assert(hit.region == DESKTOP_START_MENU_HIT_ALL_APPS_BUTTON);

    desktop_start_menu_layout(&layout, 800, 600, 48, 12, 8, 0, 0, 20);
    assert(layout.x == 80 && layout.width == 640);
    assert(layout.height == 536 && layout.y == 8);
    assert(layout.pinned_rows <= DESKTOP_START_MENU_PIN_MAX_ROWS);
    assert(layout.recommended_rows <= DESKTOP_START_MENU_RECOMMENDED_MAX_ROWS);
    assert(layout.pinned_visible <= 12);
    assert(layout.recommended_visible <= 8);

    desktop_start_menu_layout(&layout, 1024, 768, 48, 0, 0, 0, 0, 0);
    assert(layout.pinned_rows == 0 && layout.pinned_visible == 0);
    assert(layout.recommended_rows == 0);
    assert(layout.recommended_heading_y == layout.pinned_top);

    assert(desktop_start_menu_supported(1024, 768, 48));
    assert(desktop_start_menu_supported(640, 480, 48));
    assert(!desktop_start_menu_supported(320, 240, 48));
    assert(!desktop_start_menu_supported(1024, 768, 768));
}

static void test_grid_and_home_navigation(void) {
    assert(desktop_start_menu_grid_step(-1, 6, 3,
        DESKTOP_START_MENU_KEY_DOWN) == 0);
    assert(desktop_start_menu_grid_step(-1, 6, 3,
        DESKTOP_START_MENU_KEY_UP) == 5);
    assert(desktop_start_menu_grid_step(0, 6, 3,
        DESKTOP_START_MENU_KEY_UP) == -1);
    assert(desktop_start_menu_grid_step(4, 6, 3,
        DESKTOP_START_MENU_KEY_DOWN) == -1);
    assert(desktop_start_menu_grid_step(1, 6, 3,
        DESKTOP_START_MENU_KEY_RIGHT) == 2);
    assert(desktop_start_menu_grid_step(2, 6, 3,
        DESKTOP_START_MENU_KEY_RIGHT) == -1);
    assert(desktop_start_menu_grid_step(3, 6, 3,
        DESKTOP_START_MENU_KEY_LEFT) == -1);
    assert(desktop_start_menu_grid_step(0, 6, 3,
        DESKTOP_START_MENU_KEY_LEFT) == -1);

    uint32_t section = DESKTOP_START_MENU_SECTION_NONE;
    int32_t index = -1;
    assert(desktop_start_menu_home_step(6, 3, 4, 2, section, index,
        DESKTOP_START_MENU_KEY_DOWN, &section, &index));
    assert(section == DESKTOP_START_MENU_SECTION_PINNED && index == 0);
    assert(!desktop_start_menu_home_step(6, 3, 4, 2, section, index,
        DESKTOP_START_MENU_KEY_UP, &section, &index));
    assert(section == DESKTOP_START_MENU_SECTION_PINNED && index == 0);
    assert(desktop_start_menu_home_step(6, 3, 4, 2, section, index,
        DESKTOP_START_MENU_KEY_DOWN, &section, &index));
    assert(section == DESKTOP_START_MENU_SECTION_PINNED && index == 3);
    assert(desktop_start_menu_home_step(6, 3, 4, 2, section, index,
        DESKTOP_START_MENU_KEY_DOWN, &section, &index));
    assert(section == DESKTOP_START_MENU_SECTION_RECOMMENDED && index == 0);
    assert(desktop_start_menu_home_step(6, 3, 4, 2, section, index,
        DESKTOP_START_MENU_KEY_UP, &section, &index));
    assert(section == DESKTOP_START_MENU_SECTION_PINNED && index == 3);
    assert(desktop_start_menu_home_step(6, 3, 4, 2, section, index,
        DESKTOP_START_MENU_KEY_UP, &section, &index));
    assert(section == DESKTOP_START_MENU_SECTION_PINNED && index == 0);
    /* Up at the top of Pinned stays on the first item. */
    assert(!desktop_start_menu_home_step(6, 3, 4, 2, section, index,
        DESKTOP_START_MENU_KEY_UP, &section, &index));
    assert(section == DESKTOP_START_MENU_SECTION_PINNED && index == 0);
    assert(desktop_start_menu_home_step(6, 3, 4, 2, section, index,
        DESKTOP_START_MENU_KEY_DOWN, &section, &index));
    assert(section == DESKTOP_START_MENU_SECTION_PINNED && index == 3);

    /* With no pinned entries, Down lands directly in Recommended. */
    section = DESKTOP_START_MENU_SECTION_NONE;
    index = -1;
    assert(desktop_start_menu_home_step(0, 3, 4, 2, section, index,
        DESKTOP_START_MENU_KEY_DOWN, &section, &index));
    assert(section == DESKTOP_START_MENU_SECTION_RECOMMENDED && index == 0);
    assert(desktop_start_menu_home_step(0, 3, 4, 2, section, index,
        DESKTOP_START_MENU_KEY_DOWN, &section, &index));
    assert(section == DESKTOP_START_MENU_SECTION_RECOMMENDED && index == 2);
}

int main(void) {
    test_layout_home();
    test_layout_list_modes();
    test_geometry_bounds();
    test_grid_and_home_navigation();
    puts("Windows-style Start menu layout, search/list hit tests and keyboard navigation PASS");
    return 0;
}
