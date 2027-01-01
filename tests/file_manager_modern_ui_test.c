#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/user/file_manager_modern_ui.h"

static os_fm_modern_view_t g_view;
static uint32_t g_pixels[960U * 620U];

static void set_item(uint32_t index, const char *name, uint64_t size,
                     uint8_t flags) {
    os_fm_item_t *item = &g_view.items[index];
    item->name = name;
    item->size = size;
    item->source_index = index;
    item->flags = flags;
    item->kind = 0;
}

static void sample_view(void) {
    memset(&g_view, 0, sizeof(g_view));
    g_view.width = 960;
    g_view.height = 620;
    g_view.dark = 0;
    g_view.accent_id = 0;
    g_view.path = "/data/home";
    g_view.home_path = "/data/home";
    g_view.category = OS_FM_CATEGORY_ALL;
    g_view.selected_place = OS_FM_PLACE_RECENTS;
    g_view.search_query = "";
    g_view.search_edit = "";
    g_view.focus = -1;
    g_view.grid_view = 1;
    g_view.sort_label = "Name A-Z";
    g_view.data_available = 1;
    g_view.ext_available = 1;
    g_view.storage_known = 1;
    g_view.storage_total = 64ULL << 20;
    g_view.storage_available = 40ULL << 20;
    g_view.can_back = 1;
    g_view.can_forward = 1;
    g_view.can_up = 1;
    g_view.status = "8 ITEMS";
    g_view.item_count = 8;
    set_item(0, "Desktop", 0, OS_FM_ITEM_FLAG_DIRECTORY |
                              OS_FM_ITEM_FLAG_SELECTED);
    set_item(1, "Documents", 0, OS_FM_ITEM_FLAG_DIRECTORY);
    set_item(2, "notes.txt", 1234, 0);
    set_item(3, "Photo.bmp", 4096, 0);
    set_item(4, "clip.mp4", 8192, 0);
    set_item(5, "song.mp3", 2048, 0);
    set_item(6, "archive.zip", 512, 0);
    set_item(7, "readme.md", 100, 0);
}

static uint32_t build_and_first_source(void) {
    os_fm_item_t items[OS_FM_MAX_ENTRIES];
    uint32_t count = os_fm_items_build(&g_view, items, OS_FM_MAX_ENTRIES);
    return count ? items[0].source_index : 0xffffffffU;
}

static void test_filtering_and_kinds(void) {
    sample_view();
    os_fm_item_t items[OS_FM_MAX_ENTRIES];
    uint32_t count = os_fm_items_build(&g_view, items, OS_FM_MAX_ENTRIES);
    assert(count == 8);
    assert(items[0].kind == OS_FM_KIND_FOLDER);
    assert(items[2].kind == OS_FM_KIND_DOCUMENT);
    assert(items[3].kind == OS_FM_KIND_IMAGE);
    assert(items[4].kind == OS_FM_KIND_VIDEO);
    assert(items[5].kind == OS_FM_KIND_AUDIO);
    assert(items[6].kind == OS_FM_KIND_ARCHIVE);
    assert(items[7].kind == OS_FM_KIND_DOCUMENT);

    g_view.category = OS_FM_CATEGORY_IMAGES;
    count = os_fm_items_build(&g_view, items, OS_FM_MAX_ENTRIES);
    assert(count == 1);
    assert(items[0].source_index == 3);
    assert(!strcmp(items[0].name, "Photo.bmp"));
    assert(build_and_first_source() == 3);

    g_view.category = OS_FM_CATEGORY_VIDEOS;
    assert(os_fm_item_count(&g_view) == 1);
    g_view.category = OS_FM_CATEGORY_AUDIO;
    assert(os_fm_item_count(&g_view) == 1);
    g_view.category = OS_FM_CATEGORY_DOCUMENTS;
    count = os_fm_items_build(&g_view, items, OS_FM_MAX_ENTRIES);
    assert(count == 2);
    assert(items[0].source_index == 2);
    assert(items[1].source_index == 7);

    g_view.category = OS_FM_CATEGORY_ALL;
    g_view.search_query = "NOTE";
    count = os_fm_items_build(&g_view, items, OS_FM_MAX_ENTRIES);
    assert(count == 1);
    assert(items[0].source_index == 2);

    g_view.category = OS_FM_CATEGORY_IMAGES;
    g_view.search_query = "photo";
    assert(os_fm_item_count(&g_view) == 1);
    g_view.search_query = "does-not-exist";
    assert(os_fm_item_count(&g_view) == 0);
    g_view.category = OS_FM_CATEGORY_ALL;
    g_view.search_query = "";
}

static void test_labels_and_storage(void) {
    sample_view();
    char label[320];
    os_fm_location_label(&g_view, label, sizeof(label));
    assert(!strcmp(label, "Internal storage"));
    g_view.path = "/data/home/Documents";
    os_fm_location_label(&g_view, label, sizeof(label));
    assert(!strcmp(label, "Internal storage / Documents"));
    g_view.path = "/data";
    os_fm_location_label(&g_view, label, sizeof(label));
    assert(!strcmp(label, "Internal storage"));
    g_view.path = "/ext/home";
    os_fm_location_label(&g_view, label, sizeof(label));
    assert(!strcmp(label, "External storage"));
    g_view.path = "/data/home/.os-trash";
    os_fm_location_label(&g_view, label, sizeof(label));
    assert(!strcmp(label, "Trash"));
    g_view.path = "/data/home";
    g_view.category = OS_FM_CATEGORY_IMAGES;
    os_fm_location_label(&g_view, label, sizeof(label));
    assert(!strcmp(label, "Internal storage / Images"));
    g_view.category = OS_FM_CATEGORY_ALL;

    assert(os_fm_storage_used_percent(100, 25) == 75);
    assert(os_fm_storage_used_percent(0, 0) == 0);
    assert(os_fm_storage_used_percent(100, 101) == 0);
    char size[32];
    os_fm_format_size(0, size, sizeof(size));
    assert(!strcmp(size, "0 B"));
    os_fm_format_size(1024, size, sizeof(size));
    assert(!strcmp(size, "1.0 KB"));
    os_fm_format_size(1048576, size, sizeof(size));
    assert(!strcmp(size, "1.0 MB"));
}

static void test_layout(void) {
    sample_view();
    os_fm_layout_t layout;
    os_fm_layout(&g_view, &layout);
    assert(layout.width == 960 && layout.height == 620);
    assert(layout.grid_cols == 4);
    assert(layout.sidebar_x == 16);
    assert(layout.content_x > layout.sidebar_x + layout.sidebar_w);
    assert(layout.content_x + layout.content_w <= layout.width - 16);
    assert(layout.list_y > layout.toolbar_y);
    assert(layout.list_w == layout.content_w);
    assert(layout.list_h > 200);
    assert(layout.show_storage_card);
    assert(layout.place_y[OS_FM_PLACE_IMAGES] > layout.place_y[OS_FM_PLACE_RECENTS]);
    assert(layout.place_y[OS_FM_PLACE_TRASH] > layout.place_y[OS_FM_PLACE_STORAGE]);
    assert(layout.nav_scroll_max == 0);
    assert(os_fm_nav_scroll_max(&g_view) == 0);

    /* Short non-compact heights hide the storage card instead of covering
     * the Trash row. */
    g_view.width = 960;
    g_view.height = 580;
    os_fm_layout(&g_view, &layout);
    assert(layout.show_nav_groups);
    assert(!layout.show_storage_card);
    assert(layout.place_y[OS_FM_PLACE_TRASH] + layout.place_h <=
           layout.sidebar_y + layout.sidebar_h);

    g_view.width = 640;
    g_view.height = 440;
    os_fm_layout(&g_view, &layout);
    assert(layout.grid_cols == 2);
    assert(layout.compact_nav);
    assert(layout.content_x > layout.sidebar_x + layout.sidebar_w);
    assert(layout.content_x + layout.content_w <= layout.width - 16);
    assert(layout.list_h > 100);
    assert(layout.place_y[OS_FM_PLACE_TRASH] + layout.place_h <=
           layout.sidebar_y + layout.sidebar_h + 8);
    assert(os_fm_scroll_max(&g_view) > 0);

    sample_view();
    for (uint32_t i = 8; i < 64; ++i) {
        g_view.items[i].name = "extra.txt";
        g_view.items[i].size = i;
        g_view.items[i].source_index = i;
        g_view.items[i].flags = 0;
    }
    g_view.item_count = 64;
    assert(os_fm_scroll_max(&g_view) > 0);
    g_view.focus = 63;
    uint32_t scroll = os_fm_scroll_for_focus(&g_view, 0);
    assert(scroll > 0);
    assert(scroll <= os_fm_scroll_max(&g_view));
    g_view.grid_view = 0;
    assert(os_fm_scroll_max(&g_view) > 0);
    assert(os_fm_scroll_for_focus(&g_view, 0) > 0);
    g_view.focus = 0;
    assert(os_fm_scroll_for_focus(&g_view, 0) == 0);
}

static void test_pointer(void) {
    sample_view();
    os_fm_layout_t layout;
    os_fm_layout(&g_view, &layout);
    int32_t arg = 0;
    os_fm_command_t command;

    command = os_fm_pointer(&g_view, layout.search_x + 10,
                            layout.search_y + 10, 1, &arg);
    assert(command == OS_FM_CMD_SEARCH_FOCUS);
    g_view.search_query = "notes";
    command = os_fm_pointer(&g_view, layout.search_x + layout.search_w - 20,
                            layout.search_y + 10, 1, &arg);
    assert(command == OS_FM_CMD_SEARCH_CLEAR);
    g_view.search_query = "";

    command = os_fm_pointer(&g_view, layout.sidebar_x + 60,
        layout.place_y[OS_FM_PLACE_IMAGES] + layout.place_h / 2, 1, &arg);
    assert(command == OS_FM_CMD_PLACE);
    assert(arg == OS_FM_PLACE_IMAGES);
    arg = 0;
    command = os_fm_pointer(&g_view, layout.sidebar_x + 60,
        layout.place_y[OS_FM_PLACE_IMAGES] + layout.place_h / 2, 2, &arg);
    assert(command == OS_FM_CMD_SIDEBAR_MENU);
    assert(arg == OS_FM_PLACE_IMAGES);
    g_view.data_available = 0;
    arg = 0;
    command = os_fm_pointer(&g_view, layout.sidebar_x + 60,
        layout.place_y[OS_FM_PLACE_STORAGE] + layout.place_h / 2, 2, &arg);
    assert(command == OS_FM_CMD_NONE);
    assert(arg == 0);
    command = os_fm_pointer(&g_view, layout.sidebar_x + 60,
        layout.place_y[OS_FM_PLACE_STORAGE] + layout.place_h / 2, 1, &arg);
    assert(command == OS_FM_CMD_NONE);
    g_view.data_available = 1;

    command = os_fm_pointer(&g_view, layout.back_x + 10,
                            layout.header_y + 10, 1, &arg);
    assert(command == OS_FM_CMD_NAV_BACK);
    command = os_fm_pointer(&g_view, layout.forward_x + 10,
                            layout.header_y + 10, 1, &arg);
    assert(command == OS_FM_CMD_NAV_FORWARD);
    command = os_fm_pointer(&g_view, layout.up_x + 10,
                            layout.header_y + 10, 1, &arg);
    assert(command == OS_FM_CMD_NAV_UP);
    command = os_fm_pointer(&g_view, layout.location_x + 40,
                            layout.location_y + 10, 1, &arg);
    assert(command == OS_FM_CMD_LOCATION_EDIT);

    command = os_fm_pointer(&g_view, layout.sort_x + 10,
                            layout.toolbar_y + 10, 1, &arg);
    assert(command == OS_FM_CMD_SORT);
    command = os_fm_pointer(&g_view, layout.view_x + 10,
                            layout.toolbar_y + 10, 1, &arg);
    assert(command == OS_FM_CMD_VIEW_TOGGLE);
    command = os_fm_pointer(&g_view, layout.hidden_x + 10,
                            layout.toolbar_y + 10, 1, &arg);
    assert(command == OS_FM_CMD_HIDDEN_TOGGLE);
    command = os_fm_pointer(&g_view, layout.refresh_x + 10,
                            layout.toolbar_y + 10, 1, &arg);
    assert(command == OS_FM_CMD_REFRESH);
    command = os_fm_pointer(&g_view, layout.new_folder_x + 10,
                            layout.toolbar_y + 10, 1, &arg);
    assert(command == OS_FM_CMD_NEW_FOLDER);
    command = os_fm_pointer(&g_view, layout.overflow_x + 10,
                            layout.toolbar_y + 10, 1, &arg);
    assert(command == OS_FM_CMD_MENU);
    assert(arg == -2);
    /* Right clicks on the app bar and toolbar are not action clicks. */
    assert(os_fm_pointer(&g_view, layout.sort_x + 10,
                         layout.toolbar_y + 10, 2, &arg) == OS_FM_CMD_NONE);
    assert(os_fm_pointer(&g_view, layout.search_x + 10,
                         layout.search_y + 10, 2, &arg) == OS_FM_CMD_NONE);
    arg = 0;
    assert(os_fm_pointer(&g_view, layout.sidebar_x + 60,
                         layout.place_y[OS_FM_PLACE_IMAGES] + 10, 2, &arg) ==
           OS_FM_CMD_SIDEBAR_MENU);
    assert(arg == OS_FM_PLACE_IMAGES);

    /* First grid item. */
    int32_t item_x = layout.list_x + 10;
    int32_t item_y = layout.list_y + 10;
    command = os_fm_pointer(&g_view, item_x, item_y, 1, &arg);
    assert(command == OS_FM_CMD_ITEM_PRESS);
    assert(arg == 0);
    command = os_fm_pointer(&g_view, item_x, item_y, 2, &arg);
    assert(command == OS_FM_CMD_ITEM_MENU);
    assert(arg == 0);

    /* Right click below the last grid row opens the menu with no selection. */
    command = os_fm_pointer(&g_view, layout.list_x + 10,
                            layout.list_y + layout.list_h - 4, 2, &arg);
    assert(command == OS_FM_CMD_MENU);
    assert(arg == -1);

    g_view.item_count = 2;
    g_view.grid_view = 0;
    command = os_fm_pointer(&g_view, layout.list_x + 10,
                            layout.list_y + 10 + layout.item_h + 10, 1, &arg);
    assert(command == OS_FM_CMD_ITEM_PRESS);
    assert(arg == 1);
    command = os_fm_pointer(&g_view, layout.list_x + 10,
                            layout.list_y + 10 + 3 * layout.item_h, 1, &arg);
    assert(command == OS_FM_CMD_CLEAR_SELECTION);
}

static void test_keyboard(void) {
    sample_view();
    g_view.focus = 0;
    int32_t arg = 0;
    os_fm_command_t command = os_fm_key(&g_view, 106U, 0, 0, 0, &arg);
    assert(command == OS_FM_CMD_FOCUS_ITEM);
    assert(arg == 1);
    assert(os_fm_key(&g_view, 108U, 0, 0, 0, &arg) == OS_FM_CMD_FOCUS_ITEM);
    assert(arg == 4);
    g_view.focus = 4;
    assert(os_fm_key(&g_view, 103U, 0, 0, 0, &arg) == OS_FM_CMD_FOCUS_ITEM);
    assert(arg == 0);
    g_view.focus = 7;
    assert(os_fm_key(&g_view, 106U, 0, 0, 0, &arg) == OS_FM_CMD_FOCUS_ITEM);
    assert(arg == 7);
    g_view.focus = 2;
    command = os_fm_key(&g_view, 28U, 0, 0, 0, &arg);
    assert(command == OS_FM_CMD_OPEN_FOCUS);
    assert(arg == 2);
    command = os_fm_key(&g_view, 50U, 0, 0, 0, &arg);
    assert(command == OS_FM_CMD_MENU);
    assert(arg == -2);
    assert(os_fm_key(&g_view, 60U, 0, 0, 0, &arg) == OS_FM_CMD_RENAME);
    assert(os_fm_key(&g_view, 111U, 0, 0, 0, &arg) == OS_FM_CMD_DELETE);
    assert(os_fm_key(&g_view, 1U, 0, 0, 0, &arg) == OS_FM_CMD_ESCAPE);
    assert(os_fm_key(&g_view, 14U, 0, 0, 0, &arg) == OS_FM_CMD_NAV_UP);
    assert(os_fm_key(&g_view, 30U, 1, 0, 0, &arg) == OS_FM_CMD_SELECT_ALL);
    assert(os_fm_key(&g_view, 33U, 1, 0, 0, &arg) == OS_FM_CMD_SEARCH_FOCUS);
    assert(os_fm_key(&g_view, 38U, 1, 0, 0, &arg) == OS_FM_CMD_LOCATION_EDIT);
    assert(os_fm_key(&g_view, 32U, 0, 0, 1, &arg) == OS_FM_CMD_LOCATION_EDIT);
    command = os_fm_key(&g_view, 33U, 0, 0, 1, &arg);
    assert(command == OS_FM_CMD_PLACE);
    assert(arg == OS_FM_PLACE_RECENTS);
    assert(os_fm_key(&g_view, 105U, 0, 0, 1, &arg) == OS_FM_CMD_NAV_BACK);
    assert(os_fm_key(&g_view, 106U, 0, 0, 1, &arg) == OS_FM_CMD_NAV_FORWARD);
    assert(os_fm_key(&g_view, 31U, 1, 1, 0, &arg) == OS_FM_CMD_NONE);
    assert(os_fm_key(&g_view, 43U, 0, 0, 0, &arg) == OS_FM_CMD_NONE);

    g_view.grid_view = 0;
    g_view.focus = 0;
    assert(os_fm_key(&g_view, 105U, 0, 0, 0, &arg) == OS_FM_CMD_NONE);
    assert(os_fm_key(&g_view, 106U, 0, 0, 0, &arg) == OS_FM_CMD_NONE);
    assert(os_fm_key(&g_view, 102U, 0, 0, 0, &arg) == OS_FM_CMD_FOCUS_ITEM);
    assert(arg == 0);
    assert(os_fm_key(&g_view, 107U, 0, 0, 0, &arg) == OS_FM_CMD_FOCUS_ITEM);
    assert(arg == 7);

    g_view.category = OS_FM_CATEGORY_IMAGES;
    g_view.focus = 3;
    command = os_fm_key(&g_view, 28U, 0, 0, 0, &arg);
    assert(command == OS_FM_CMD_OPEN_FOCUS);
    assert(arg == 3);
}

static void test_render(void) {
    sample_view();
    for (uint32_t i = 0; i < sizeof(g_pixels) / sizeof(g_pixels[0]); ++i)
        g_pixels[i] = 0xff123456U;
    os_fm_modern_render(&g_view, g_pixels);
    uint32_t changed = 0;
    for (uint32_t i = 0; i < 960U * 620U; ++i)
        if (g_pixels[i] != 0xff123456U) ++changed;
    assert(changed > 200000U);

    uint32_t light_first = g_pixels[0];
    g_view.dark = 1;
    memset(g_pixels, 0, sizeof(g_pixels));
    os_fm_modern_render(&g_view, g_pixels);
    assert(g_pixels[0] != light_first);

    g_view.width = 640;
    g_view.height = 440;
    g_view.dark = 0;
    memset(g_pixels, 0, sizeof(g_pixels));
    os_fm_modern_render(&g_view, g_pixels);
    assert(g_pixels[0] != 0);

    g_view.category = OS_FM_CATEGORY_IMAGES;
    g_view.search_query = "nothing";
    g_view.item_count = 0;
    memset(g_pixels, 0, sizeof(g_pixels));
    os_fm_modern_render(&g_view, g_pixels);
}

static void test_drop_targets(void) {
    sample_view();
    os_fm_layout_t layout;
    os_fm_layout(&g_view, &layout);
    os_fm_drop_target_t target;
    /* First card is a folder. */
    os_fm_drop_target_at(&g_view, layout.list_x + 12,
                         layout.list_y + 16, &target);
    assert(target.kind == OS_FM_DROP_FOLDER && target.source_index == 0);
    /* Third card is a file: the drop belongs to the current folder. */
    int32_t cell_w = (layout.list_w - (layout.grid_cols - 1) * layout.grid_gap) /
                     layout.grid_cols;
    os_fm_drop_target_at(&g_view,
        layout.list_x + 2 * (cell_w + layout.grid_gap) + 12,
        layout.list_y + 16, &target);
    assert(target.kind == OS_FM_DROP_CURRENT);
    /* Empty list background targets the current folder. */
    os_fm_drop_target_at(&g_view, layout.list_x + 8,
                         layout.list_y + layout.list_h - 8, &target);
    assert(target.kind == OS_FM_DROP_CURRENT);
    /* Sidebar rows target their place; Trash and the toolbar do not. */
    os_fm_drop_target_at(&g_view, layout.sidebar_x + 60,
                         layout.place_y[OS_FM_PLACE_DOCUMENTS] + 8, &target);
    assert(target.kind == OS_FM_DROP_PLACE &&
           target.place == OS_FM_PLACE_DOCUMENTS);
    os_fm_drop_target_at(&g_view, layout.sidebar_x + 60,
                         layout.place_y[OS_FM_PLACE_TRASH] + 8, &target);
    assert(target.kind == OS_FM_DROP_NONE);
    os_fm_drop_target_at(&g_view, layout.sort_x + 8,
                         layout.toolbar_y + 8, &target);
    assert(target.kind == OS_FM_DROP_NONE);
    os_fm_drop_target_at(&g_view, layout.location_x + 10,
                         layout.location_y + 10, &target);
    assert(target.kind == OS_FM_DROP_CURRENT);
    /* Drag feedback paints without corrupting the frame. */
    g_view.drag_active = 1;
    g_view.drop_source = 0;
    g_view.drop_place = OS_FM_PLACE_DOCUMENTS;
    g_view.drop_current = 1;
    memset(g_pixels, 0, sizeof(g_pixels));
    os_fm_modern_render(&g_view, g_pixels);
    assert(g_pixels[0] != 0);
}

int main(void) {
    test_filtering_and_kinds();
    test_labels_and_storage();
    test_layout();
    test_pointer();
    test_keyboard();
    test_render();
    test_drop_targets();
    puts("File Manager modern UI host test PASS");
    return 0;
}
