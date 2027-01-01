#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/user/settings_modern_ui.h"

static os_settings_modern_view_t g_view;
static os_settings_page_t g_page;
static uint32_t g_pixels[960U * 620U];

static void sample_view(void) {
    memset(&g_view, 0, sizeof(g_view));
    g_view.width = 960;
    g_view.height = 620;
    g_view.dark = 0;
    g_view.accent_id = 0;
    g_view.pane = 0;
    g_view.selected_category = 0;
    g_view.search_query = "";
    g_view.theme_known = 1;
    g_view.theme = 0;
    g_view.dwm_dark_known = 1;
    g_view.dwm_dark = 0;
    g_view.accent_known = 1;
    g_view.accent = 0;
    g_view.wallpaper_known = 1;
    g_view.wallpaper = 1;
    g_view.dock_visibility_known = 1;
    g_view.dock_visible = 1;
    g_view.dock_auto_hide_known = 1;
    g_view.audio_volume_known = 1;
    g_view.audio_state_known = 1;
    g_view.audio_volume = 60;
    g_view.display_known = 1;
    g_view.display_mode_count = 5;
    g_view.display_current_index = 1;
    g_view.display_selected_index = 1;
    g_view.display_mode_width = 1920;
    g_view.display_mode_height = 1080;
    g_view.display_mode_refresh_millihz = 60000;
    g_view.pointer_known = 1;
    g_view.pointer_acceleration_known = 1;
    g_view.pointer_speed_percent = 100;
    g_view.pointer_scroll_speed_percent = 100;
    g_view.pointer_double_click_ms = 500;
    g_view.cursor_size_percent = 100;
    g_view.keyboard_layout = 0;
    g_view.keyboard_repeat_rate_hz = 25;
    g_view.keyboard_repeat_delay_ms = 400;
    g_view.time_format_known = 1;
    g_view.window_snap_known = 1;
    g_view.window_snap_distance = 12;
    g_view.workspace_count = 4;
    g_view.desktop_target_count = 1;
    g_view.desktop_target_title = "File Manager";
    g_view.has_desktop_target = 1;
    g_view.storage_data_known = 1;
    g_view.storage_data_total = 64ULL << 20;
    g_view.storage_data_available = 40ULL << 20;
    g_view.storage_ext_known = 1;
    g_view.storage_ext_total = 128ULL << 20;
    g_view.storage_ext_available = 100ULL << 20;
    g_view.info_memory_known = 1;
    g_view.info_total_memory = 512ULL << 20;
    g_view.info_available_memory = 300ULL << 20;
    g_view.info_display_known = 1;
    g_view.info_display_width = 1280;
    g_view.info_display_height = 720;
    g_view.info_abi_known = 1;
    g_view.info_abi_major = 1;
    g_view.info_abi_minor = 2;
    g_view.info_arch_name = "x86_64";
    g_view.info_online_cpus = 4;
    g_view.session_lock_known = 1;
    g_view.session_lock_state = OS_DESKTOP_SESSION_LOCK_UNCONFIGURED;
    g_view.driver_count = 2;
    g_view.driver_items[0].title = "virtio-gpu";
    g_view.driver_items[0].detail = "Running";
    g_view.driver_items[1].title = "virtio-input";
    g_view.driver_items[1].detail = "Stopped";
    g_view.app_count = 2;
    g_view.app_items[0].title = "File Manager";
    g_view.app_items[0].detail = "org.os.system.file-manager";
    g_view.app_items[1].title = "Clipboard Example";
    g_view.app_items[1].detail = "org.os.example.clipboard";
    g_view.permission_declared = OS_APP_CAPABILITY_NETWORK_CONNECT |
        OS_APP_CAPABILITY_NETWORK_LISTEN |
        OS_APP_CAPABILITY_PRINTER_SUBMIT |
        OS_APP_CAPABILITY_NOTIFICATION_SEND;
    g_view.permission_granted = OS_APP_CAPABILITY_NETWORK_CONNECT |
        OS_APP_CAPABILITY_NOTIFICATION_SEND;
    g_view.clipboard_ready = 1;
    g_view.clipboard_selection = 1;
    g_view.sideload_ready = 1;
    g_view.sideload_name = "Catalog Probe";
    g_view.sideload_application_id = "org.example.catalogprobe";
    g_view.sideload_sha256 =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    g_view.sideload_elf_size = 123456;
    g_view.installed_count = 1;
    g_view.installed_items[0].title = "org.example.catalogprobe";
    g_view.installed_items[0].detail = "Installed developer application";
    g_view.handler_known = 1;
    g_view.handler_type = OS_DESKTOP_DATA_TYPE_TEXT_PLAIN;
    g_view.handler_app_name = "Text Viewer";
    g_view.shortcut_known = 1;
    g_view.shortcut_slot = 1;
    g_view.shortcut_key = 57;
    g_view.shortcut_modifiers = DESKTOP_MOD_META;
    g_view.shortcut_action_name = "App launcher";
    g_view.shortcut_key_name = "SPACE";
}

static int page_has_command(const os_settings_page_t *page, uint32_t command) {
    for (uint32_t i = 0; i < page->count; ++i)
        if (page->rows[i].command == command) return 1;
    return 0;
}

static int page_command_argument(const os_settings_page_t *page,
                                 uint32_t command) {
    for (uint32_t i = 0; i < page->count; ++i)
        if (page->rows[i].command == command) return page->rows[i].arg;
    return -9999;
}

static const char *page_command_value(const os_settings_page_t *page,
                                      uint32_t command) {
    for (uint32_t i = 0; i < page->count; ++i)
        if (page->rows[i].command == command) return page->rows[i].value;
    return NULL;
}

static const os_settings_row_t *page_row_with_title(
        const os_settings_page_t *page, const char *title) {
    for (uint32_t i = 0; i < page->count; ++i)
        if (page->rows[i].title && strcmp(page->rows[i].title, title) == 0)
            return &page->rows[i];
    return NULL;
}

static int page_value_in_pool(const os_settings_page_t *page,
                              const char *value) {
    uintptr_t begin = (uintptr_t)page->pool;
    uintptr_t end = begin + sizeof(page->pool);
    uintptr_t pointer = (uintptr_t)value;
    return pointer >= begin && pointer < end;
}

static void test_categories_and_search(void) {
    assert(SETTINGS_CATEGORY_COUNT == 50);
    assert(OS_SETTINGS_NAV_ORDER_COUNT == SETTINGS_CATEGORY_COUNT);
    assert(SETTINGS_CATEGORY_VISIBLE_COUNT == 7);
    assert((SETTINGS_CATEGORY_COUNT + SETTINGS_CATEGORY_VISIBLE_COUNT - 1U) /
           SETTINGS_CATEGORY_VISIBLE_COUNT == 8);
    uint8_t seen[SETTINGS_CATEGORY_COUNT];
    memset(seen, 0, sizeof(seen));
    uint32_t groups[OS_SETTINGS_GROUP_COUNT];
    memset(groups, 0, sizeof(groups));
    for (uint32_t i = 0; i < SETTINGS_CATEGORY_COUNT; ++i) {
        const os_settings_category_t *category = &g_settings_categories[i];
        assert(category->name && category->title && category->description);
        assert(category->icon < OS_SETTINGS_ICON_COUNT);
        assert(category->group < OS_SETTINGS_GROUP_COUNT);
        assert(category->panel < OS_SETTINGS_PANEL_INPUT_METHOD + 1);
        assert(category->status == (category->page == SETTINGS_PAGE_UNIMPLEMENTED
            ? OS_SETTINGS_STATUS_UNAVAILABLE : OS_SETTINGS_STATUS_PARTIAL));
    }
    for (uint32_t i = 0; i < OS_SETTINGS_NAV_ORDER_COUNT; ++i) {
        uint8_t category = g_os_settings_nav_order[i];
        assert(category < SETTINGS_CATEGORY_COUNT);
        assert(!seen[category]);
        seen[category] = 1;
        ++groups[g_settings_categories[category].group];
    }
    for (uint32_t i = 0; i < SETTINGS_CATEGORY_COUNT; ++i) assert(seen[i]);
    for (uint32_t i = 0; i < OS_SETTINGS_GROUP_COUNT; ++i) assert(groups[i] > 0);

    /* Compact-mode QEMU tests address these categories by index. */
    assert(strcmp(g_settings_categories[4].name, "THEME") == 0);
    assert(strcmp(g_settings_categories[6].name, "COLOR") == 0);
    assert(strcmp(g_settings_categories[7].name, "WINDOW BEHAVIOR") == 0);
    assert(strcmp(g_settings_categories[9].name, "NOTIFICATIONS") == 0);
    assert(strcmp(g_settings_categories[10].name, "CLIPBOARD") == 0);
    assert(strcmp(g_settings_categories[21].name, "MOUSE") == 0);
    assert(strcmp(g_settings_categories[37].name, "APP INSTALL REMOVE") == 0);
    assert(strcmp(g_settings_categories[47].name, "SESSION PASSWORD") == 0);
    assert(strcmp(g_settings_categories[48].name, "WINDOW SNAPPING") == 0);
    assert(strcmp(g_settings_categories[49].name, "GLOBAL SHORTCUTS") == 0);
    assert(g_settings_categories[4].page == SETTINGS_PAGE_THEME);
    assert(g_settings_categories[6].page == SETTINGS_PAGE_COLOR);
    assert(g_settings_categories[7].page == SETTINGS_PAGE_WINDOW_BEHAVIOR);
    assert(g_settings_categories[21].page == SETTINGS_PAGE_DESKTOP);
    assert(g_settings_categories[37].page == SETTINGS_PAGE_SIDELOAD);
    assert(g_settings_categories[48].page == SETTINGS_PAGE_WINDOW_BEHAVIOR);

    uint8_t results[SETTINGS_CATEGORY_COUNT];
    assert(os_settings_search("", results, SETTINGS_CATEGORY_COUNT) ==
           SETTINGS_CATEGORY_COUNT);
    for (uint32_t i = 0; i < SETTINGS_CATEGORY_COUNT; ++i)
        assert(results[i] == g_os_settings_nav_order[i]);
    assert(os_settings_search("mouse", results, SETTINGS_CATEGORY_COUNT) == 1);
    assert(results[0] == 21);
    assert(os_settings_search("MOUSE", results, SETTINGS_CATEGORY_COUNT) == 1);
    assert(os_settings_search("wifi", results, SETTINGS_CATEGORY_COUNT) >= 1);
    assert(os_settings_search("onscreen", results, SETTINGS_CATEGORY_COUNT) >= 1);
    assert(os_settings_search("region", results, SETTINGS_CATEGORY_COUNT) == 1);
    assert(results[0] == 27);
    /* The complete IME QMP opens this page through the search box. */
    assert(os_settings_search("open data", results, SETTINGS_CATEGORY_COUNT)
           == 1);
    assert(results[0] == 26);
    assert(os_settings_search("zzzz", results, SETTINGS_CATEGORY_COUNT) == 0);
    assert(os_settings_search("display mode", results,
                              SETTINGS_CATEGORY_COUNT) > 0);
    /* Results stay in grouped navigation order. */
    uint32_t previous = 0;
    uint32_t count = os_settings_search("display", results,
                                        SETTINGS_CATEGORY_COUNT);
    assert(count > 0);
    /* The modern QMP profile types "display" and presses Enter; the first
       result must remain the Display category. */
    assert(results[0] == 0);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t position = os_settings_nav_order_position(results[i]);
        if (i) assert(position > previous);
        previous = position;
    }
}

static void test_layout(void) {
    sample_view();
    os_settings_layout_t layout;
    os_settings_layout(&g_view, &layout);
    assert(layout.two_pane);
    assert(layout.nav_visible && layout.content_visible);
    assert(layout.nav_w >= 300 && layout.nav_w <= 380);
    assert(layout.nav_x == layout.margin && layout.nav_y == layout.margin);
    assert(layout.content_x == layout.nav_x + layout.nav_w + layout.margin);
    assert(layout.content_x + layout.content_w ==
           layout.width - layout.margin);
    assert(layout.content_y + layout.content_h ==
           layout.height - layout.margin);
    assert(layout.search_w > 0 && layout.list_h > 0);

    os_settings_content_layout_t content;
    os_settings_content_layout(&g_view, &layout, &content);
    assert(content.title_w > 0);
    assert(content.title_lines >= 1);
    assert(content.chip_h == 28);
    assert(content.body_w > 200 && content.body_h > 100);
    assert(!content.has_back);
    assert(content.body_y + content.body_h <= layout.content_y +
           layout.content_h);

    g_view.width = 839;
    g_view.pane = 0;
    os_settings_layout(&g_view, &layout);
    assert(!layout.two_pane && layout.nav_visible && !layout.content_visible);
    g_view.pane = 1;
    os_settings_layout(&g_view, &layout);
    assert(!layout.two_pane && !layout.nav_visible && layout.content_visible);
    os_settings_content_layout(&g_view, &layout, &content);
    assert(content.has_back);
    assert(content.chip_h == 28);
    assert(content.body_h > 0);

    g_view.width = 640;
    g_view.height = 440;
    g_view.pane = 0;
    os_settings_layout(&g_view, &layout);
    assert(!layout.two_pane && layout.nav_visible);
    assert(layout.list_h > 0 && layout.search_w > 0);
    g_view.pane = 1;
    os_settings_layout(&g_view, &layout);
    os_settings_content_layout(&g_view, &layout, &content);
    assert(content.body_w > 100 && content.body_h > 0);

    g_view.width = 960;
    g_view.height = 620;
    g_view.pane = 0;
    g_view.status = NULL;
    os_settings_layout(&g_view, &layout);
    os_settings_content_layout(&g_view, &layout, &content);
    int without_status = content.body_h;
    g_view.status = "DISPLAY MODE READY";
    os_settings_layout(&g_view, &layout);
    assert(layout.status_h == 36);
    os_settings_content_layout(&g_view, &layout, &content);
    assert(content.show_status);
    assert(content.body_h == without_status - 36);
}

static void test_navigation(void) {
    sample_view();
    g_view.selected_category = 0;
    os_settings_layout_t layout;
    os_settings_layout(&g_view, &layout);
    os_settings_nav_row_t rows[OS_SETTINGS_NAV_ROWS_MAX];
    uint32_t count = os_settings_nav_rows_build(&g_view, rows,
                                                OS_SETTINGS_NAV_ROWS_MAX);
    assert(count == SETTINGS_CATEGORY_COUNT + OS_SETTINGS_GROUP_COUNT);
    uint32_t items = 0, headers = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (rows[i].kind == 0) ++headers; else ++items;
    }
    assert(items == SETTINGS_CATEGORY_COUNT);
    assert(headers == OS_SETTINGS_GROUP_COUNT);
    assert(os_settings_nav_content_height(&g_view) > (uint32_t)layout.list_h);
    assert(os_settings_nav_scroll_max(&g_view) > 0);
    /* The modern QEMU acceptance profile drives these exact 960x620 client
       coordinates. Keep them locked to the shared layout code. */
    assert(layout.nav_w == 326);
    assert(layout.list_x == 28 && layout.list_y == 152);
    assert(layout.list_h == 440 && layout.list_w == 302);
    assert(layout.search_x + layout.search_w / 2 == 179);
    assert(layout.search_y + layout.search_h / 2 == 116);

    g_view.nav_scroll = os_settings_nav_scroll_for_selection(&g_view, 0);
    assert(g_view.nav_scroll == 600);
    count = os_settings_nav_rows_build(&g_view, rows, OS_SETTINGS_NAV_ROWS_MAX);
    int found = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (rows[i].kind != 1 || rows[i].category != 0) continue;
        int32_t top = layout.list_y + rows[i].y - (int32_t)g_view.nav_scroll;
        assert(top >= layout.list_y);
        assert(top + (int32_t)rows[i].height <=
               layout.list_y + layout.list_h + 8);
        int32_t arg = 0;
        os_settings_command_t command = os_settings_modern_pointer(&g_view,
            layout.list_x + 100, top + (int32_t)rows[i].height / 2, &arg);
        assert(command == OS_SETTINGS_CMD_SELECT_CATEGORY);
        assert(arg == 0);
        found = 1;
        break;
    }
    assert(found);

    /* Scroll 824 (four 56-px steps from the initial 600) brings Theme to
       y=528..584. The QMP profile drives the wheel to this state using
       runtime scroll markers so a dropped input event cannot pick the wrong
       row. */
    g_view.nav_scroll = 600 + 4 * 56;
    assert(g_view.nav_scroll <= os_settings_nav_scroll_max(&g_view));
    count = os_settings_nav_rows_build(&g_view, rows, OS_SETTINGS_NAV_ROWS_MAX);
    found = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (rows[i].kind != 1 || rows[i].category != 4) continue;
        int32_t top = layout.list_y + rows[i].y - (int32_t)g_view.nav_scroll;
        assert(top == 528);
        assert(rows[i].height == 56);
        assert(top + (int32_t)rows[i].height == 584);
        int32_t arg = 0;
        os_settings_command_t command = os_settings_modern_pointer(&g_view,
            layout.list_x + 100, top + (int32_t)rows[i].height / 2, &arg);
        assert(command == OS_SETTINGS_CMD_SELECT_CATEGORY && arg == 4);
        found = 1;
        break;
    }
    assert(found);

    g_view.search_query = "mouse";
    g_view.search_selected = 0;
    g_view.nav_scroll = 0;
    count = os_settings_nav_rows_build(&g_view, rows, OS_SETTINGS_NAV_ROWS_MAX);
    assert(count == 2);
    assert(rows[0].kind == 0 && rows[1].kind == 1);
    assert(rows[1].category == 21);
    assert(rows[1].result_index == 0);
    {
        int32_t top = layout.list_y + rows[1].y;
        int32_t arg = 0;
        os_settings_command_t command = os_settings_modern_pointer(&g_view,
            layout.list_x + 100, top + 20, &arg);
        assert(command == OS_SETTINGS_CMD_SELECT_CATEGORY && arg == 21);
    }
    {
        int32_t arg = 0;
        os_settings_command_t command = os_settings_modern_pointer(&g_view,
            layout.search_x + layout.search_w / 2,
            layout.search_y + layout.search_h / 2, &arg);
        assert(command == OS_SETTINGS_CMD_SEARCH_FOCUS);
        command = os_settings_modern_pointer(&g_view,
            layout.search_x + layout.search_w - 24,
            layout.search_y + 24, &arg);
        assert(command == OS_SETTINGS_CMD_SEARCH_CLEAR);
    }
    g_view.search_query = "";
    {
        int32_t arg = 0;
        os_settings_command_t command = os_settings_modern_pointer(&g_view,
            layout.search_x + layout.search_w / 2,
            layout.search_y + layout.search_h / 2, &arg);
        assert(command == OS_SETTINGS_CMD_SEARCH_FOCUS);
    }
}

static void test_pages(void) {
    sample_view();
    for (uint32_t i = 0; i < SETTINGS_CATEGORY_COUNT; ++i) {
        const os_settings_category_t *category = &g_settings_categories[i];
        os_settings_build_page(&g_page, &g_view, i);
        if (category->panel == OS_SETTINGS_PANEL_NONE) {
            assert(g_page.count == 0);
            continue;
        }
        assert(g_page.count > 0);
        for (uint32_t r = 0; r < g_page.count; ++r) {
            const os_settings_row_t *row = &g_page.rows[r];
            assert(row->kind <= OS_SETTINGS_ROW_SELECTABLE);
            assert(row->title != NULL);
            if (row->kind == OS_SETTINGS_ROW_TOGGLE ||
                row->kind == OS_SETTINGS_ROW_CHOICE ||
                row->kind == OS_SETTINGS_ROW_STEPPER ||
                row->kind == OS_SETTINGS_ROW_ACTION ||
                row->kind == OS_SETTINGS_ROW_SELECTABLE) {
                assert(row->command > OS_SETTINGS_CMD_NONE);
                assert(row->command < OS_SETTINGS_CMD__COUNT);
            } else {
                assert(row->command == OS_SETTINGS_CMD_NONE);
            }
            if (row->kind == OS_SETTINGS_ROW_CHOICE) {
                assert(row->option_count > 0);
                assert(row->option_count <= OS_SETTINGS_MAX_OPTIONS);
                for (uint32_t o = 0; o < row->option_count; ++o)
                    assert(row->options[o] != NULL);
            }
            if (row->kind == OS_SETTINGS_ROW_STEPPER)
                assert(row->value != NULL);
        }
    }

    os_settings_build_page(&g_page, &g_view, 4);
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_THEME_SET));
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_DARK_SET));
    for (uint32_t i = 0; i < g_page.count; ++i)
        if (g_page.rows[i].command == OS_SETTINGS_CMD_THEME_SET) {
            assert(g_page.rows[i].kind == OS_SETTINGS_ROW_CHOICE);
            assert(g_page.rows[i].option_count == OS_DESKTOP_DWM_COUNT);
        }

    os_settings_build_page(&g_page, &g_view, 21);
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_POINTER_SPEED_STEP));
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_POINTER_ACCEL_SET));
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_POINTER_SCROLL_STEP));
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_POINTER_PRIMARY_SET));
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_POINTER_DOUBLE_STEP));
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_POINTER_STYLE_SET));
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_CURSOR_SIZE_STEP));

    os_settings_build_page(&g_page, &g_view, 22);
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_KEYBOARD_LAYOUT_SET));
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_KEYBOARD_REPEAT_STEP));
    os_settings_build_page(&g_page, &g_view, 43);
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_CURSOR_SIZE_STEP));
    os_settings_build_page(&g_page, &g_view, 0);
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_DISPLAY_STEP));
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_DISPLAY_APPLY));
    os_settings_build_page(&g_page, &g_view, 8);
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_DOCK_VISIBLE_SET));
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_DOCK_AUTO_HIDE_SET));
    os_settings_build_page(&g_page, &g_view, 11);
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_AUDIO_VOLUME_STEP));
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_AUDIO_TEST));
    os_settings_build_page(&g_page, &g_view, 28);
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_TIME_FORMAT_SET));
    os_settings_build_page(&g_page, &g_view, 7);
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_WINDOW_STEP));
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_WINDOW_MOVE));
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_WORKSPACE_STEP));
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_WINDOW_SNAP_STEP));
    os_settings_build_page(&g_page, &g_view, 36);
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_DRIVER_SELECT));
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_DRIVER_START));
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_DRIVER_STOP));
    os_settings_build_page(&g_page, &g_view, 49);
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_SHORTCUT_SLOT_STEP));
    for (uint32_t i = 0; i < g_page.count; ++i)
        if (g_page.rows[i].command == OS_SETTINGS_CMD_SHORTCUT_MODIFIER) {
            assert(g_page.rows[i].kind == OS_SETTINGS_ROW_TOGGLE);
            assert(g_page.rows[i].arg >= 0 && g_page.rows[i].arg < 4);
        }

    os_settings_build_page(&g_page, &g_view, 9);
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_PERMISSION_TOGGLE));
    assert(page_command_argument(&g_page,
        OS_SETTINGS_CMD_PERMISSION_TOGGLE) == OS_SETTINGS_PERM_NOTIFICATION);
    os_settings_build_page(&g_page, &g_view, 12);
    for (uint32_t i = 0; i < g_page.count; ++i)
        if (g_page.rows[i].command == OS_SETTINGS_CMD_PERMISSION_TOGGLE)
            assert(g_page.rows[i].arg == OS_SETTINGS_PERM_NETWORK_CONNECT ||
                   g_page.rows[i].arg == OS_SETTINGS_PERM_NETWORK_LISTEN);
    os_settings_build_page(&g_page, &g_view, 10);
    assert(!page_has_command(&g_page, OS_SETTINGS_CMD_PERMISSION_TOGGLE));
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_CLIPBOARD_CLEAR));
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_CLIPBOARD_TEST));
    os_settings_build_page(&g_page, &g_view, 34);
    assert(page_command_argument(&g_page,
        OS_SETTINGS_CMD_PERMISSION_TOGGLE) == OS_SETTINGS_PERM_PRINTER);
    os_settings_build_page(&g_page, &g_view, 20);
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_PERMISSION_TOGGLE));
    os_settings_build_page(&g_page, &g_view, 37);
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_SIDELOAD_INSTALL));
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_SIDELOAD_LAUNCH));
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_SIDELOAD_REMOVE));
    os_settings_build_page(&g_page, &g_view, 38);
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_HANDLER_TYPE_STEP));
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_HANDLER_APPLY));
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_HANDLER_RESET));
    os_settings_build_page(&g_page, &g_view, 47);
    assert(page_has_command(&g_page, OS_SETTINGS_CMD_SESSION_PASSWORD));

    /* Language and regional pages are real pages with all 43 catalog rows. */
    for (uint32_t category = 26; category <= 27; ++category) {
        g_view.input_language_known = 1;
        g_view.input_language = 10;
        g_view.input_language_pending = 10;
        g_view.language_query = "";
        g_view.language_search_active = 0;
        if (category == 26) {
            g_view.ime_preferences_known = 1;
            g_view.ime_page_size = 9;
            g_view.ime_preferences_flags = 15;
            g_view.ime_user_dictionary_count = 2;
        }
        os_settings_build_page(&g_page, &g_view, category);
        assert(g_settings_categories[category].panel ==
               (category == 26 ? OS_SETTINGS_PANEL_INPUT_METHOD
                               : OS_SETTINGS_PANEL_LANGUAGE));
        assert(page_has_command(&g_page,
                                OS_SETTINGS_CMD_INPUT_LANGUAGE_SELECT));
        assert(page_has_command(&g_page, OS_SETTINGS_CMD_INPUT_LANGUAGE_APPLY));
        assert(page_has_command(&g_page,
                                OS_SETTINGS_CMD_LANGUAGE_SEARCH_FOCUS));
        if (category == 26) {
            assert(page_has_command(&g_page,
                OS_SETTINGS_CMD_IME_PAGE_SIZE_STEP));
            assert(page_has_command(&g_page,
                OS_SETTINGS_CMD_IME_FULLWIDTH_TOGGLE));
            assert(page_has_command(&g_page,
                OS_SETTINGS_CMD_IME_PUNCTUATION_TOGGLE));
            assert(page_has_command(&g_page,
                OS_SETTINGS_CMD_IME_SHOW_CANDIDATES_TOGGLE));
            assert(page_has_command(&g_page,
                OS_SETTINGS_CMD_IME_USER_DICTIONARY_TOGGLE));
            assert(page_has_command(&g_page,
                OS_SETTINGS_CMD_IME_USER_DICTIONARY_CLEAR));
            const char *page_value = page_command_value(&g_page,
                OS_SETTINGS_CMD_IME_PAGE_SIZE_STEP);
            assert(page_value && strcmp(page_value, "9") == 0);
            assert(page_value_in_pool(&g_page, page_value));
            const os_settings_row_t *dictionary_row =
                page_row_with_title(&g_page, "User dictionary");
            assert(dictionary_row && dictionary_row->value);
            assert(strcmp(dictionary_row->value, "2 learned entries") == 0);
            assert(page_value_in_pool(&g_page, dictionary_row->value));
        }
        assert(g_page.count <= OS_SETTINGS_MAX_ROWS);
        uint32_t selectable = 0;
        for (uint32_t r = 0; r < g_page.count; ++r)
            if (g_page.rows[r].kind == OS_SETTINGS_ROW_SELECTABLE)
                ++selectable;
        assert(selectable == OS_DESKTOP_LANGUAGE_COUNT);
    }
    g_view.input_language_known = 1;
    g_view.input_language = 10;
    g_view.input_language_pending = 10;
    g_view.language_query = "French";
    os_settings_build_page(&g_page, &g_view, 27);
    {
        uint32_t selectable = 0;
        for (uint32_t r = 0; r < g_page.count; ++r)
            if (g_page.rows[r].kind == OS_SETTINGS_ROW_SELECTABLE) {
                ++selectable;
                assert(g_page.rows[r].arg == 14 || g_page.rows[r].arg == 15);
            }
        assert(selectable == 2);
    }
    g_view.language_query = "";
    g_view.input_language_known = 0;

    /* An unavailable category must never expose an action. */
    os_settings_build_page(&g_page, &g_view, 13);
    assert(g_page.count == 0);

    /* Maximum list sizes must not overflow the fixed row table. */
    g_view.driver_count = OS_SETTINGS_MAX_DRIVERS;
    for (uint32_t i = 0; i < OS_SETTINGS_MAX_DRIVERS; ++i) {
        g_view.driver_items[i].title = "Driver";
        g_view.driver_items[i].detail = "Stopped";
    }
    os_settings_build_page(&g_page, &g_view, 36);
    assert(g_page.count <= OS_SETTINGS_MAX_ROWS);
    assert(g_page.count >= OS_SETTINGS_MAX_DRIVERS + 4U);
    g_view.installed_count = OS_SETTINGS_MAX_INSTALLED;
    for (uint32_t i = 0; i < OS_SETTINGS_MAX_INSTALLED; ++i) {
        g_view.installed_items[i].title = "Installed application";
        g_view.installed_items[i].detail = "Installed developer application";
    }
    os_settings_build_page(&g_page, &g_view, 37);
    assert(g_page.count <= OS_SETTINGS_MAX_ROWS);
    assert(g_page.count > OS_SETTINGS_MAX_INSTALLED);
}

static int find_row_layout(const os_settings_modern_view_t *view,
                           uint32_t category, uint32_t command, uint8_t kind,
                           os_settings_row_layout_t *result) {
    os_settings_layout_t layout;
    os_settings_content_layout_t content;
    os_settings_layout(view, &layout);
    os_settings_content_layout(view, &layout, &content);
    os_settings_build_page(&g_page, view, category);
    int32_t y = content.body_y - (int32_t)view->content_scroll + 4;
    for (uint32_t i = 0; i < g_page.count; ++i) {
        os_settings_row_layout_t row_layout;
        os_settings_row_layout(&g_page.rows[i], content.body_x, y,
                               content.body_w, &row_layout);
        if (g_page.rows[i].kind == kind &&
            g_page.rows[i].command == command) {
            if (result) *result = row_layout;
            return 1;
        }
        y += row_layout.height + 8;
    }
    return 0;
}

static void test_pointer_mapping(void) {
    sample_view();
    g_view.status = NULL;
    g_view.pane = 1;
    g_view.dark = 0;
    g_view.theme = 0;
    g_view.dwm_dark = 0;
    g_view.selected_category = 4;

    os_settings_row_layout_t row;
    assert(find_row_layout(&g_view, 4, OS_SETTINGS_CMD_THEME_SET,
                           OS_SETTINGS_ROW_CHOICE, &row));
    {
        int32_t arg = 0;
        int32_t x = row.x + 100;
        int32_t y = row.choice_y + 2 * 44 + 22;
        os_settings_command_t command = os_settings_modern_pointer(&g_view,
            x, y, &arg);
        assert(command == OS_SETTINGS_CMD_THEME_SET && arg == 2);
    }
    assert(find_row_layout(&g_view, 4, OS_SETTINGS_CMD_DARK_SET,
                           OS_SETTINGS_ROW_TOGGLE, &row));
    {
        int32_t arg = 0;
        int32_t x = row.x + 20;
        int32_t y = row.y + row.h / 2;
        os_settings_command_t command = os_settings_modern_pointer(&g_view,
            x, y, &arg);
        assert(command == OS_SETTINGS_CMD_DARK_SET && arg == 1);
    }

    g_view.selected_category = 21;
    g_view.pointer_speed_percent = 100;
    assert(find_row_layout(&g_view, 21, OS_SETTINGS_CMD_POINTER_SPEED_STEP,
                           OS_SETTINGS_ROW_STEPPER, &row));
    {
        int32_t arg = 0;
        int32_t x = row.stepper_x + row.stepper_w - 20;
        int32_t y = row.stepper_y + 22;
        os_settings_command_t command = os_settings_modern_pointer(&g_view,
            x, y, &arg);
        assert(command == OS_SETTINGS_CMD_POINTER_SPEED_STEP && arg == 1);
        x = row.stepper_x + 20;
        command = os_settings_modern_pointer(&g_view, x, y, &arg);
        assert(command == OS_SETTINGS_CMD_POINTER_SPEED_STEP && arg == -1);
    }
    g_view.pointer_acceleration = 0;
    g_view.pointer_acceleration_known = 1;
    assert(find_row_layout(&g_view, 21, OS_SETTINGS_CMD_POINTER_ACCEL_SET,
                           OS_SETTINGS_ROW_TOGGLE, &row));
    {
        int32_t arg = 0;
        int32_t x = row.x + row.w - 20;
        int32_t y = row.y + row.h / 2;
        os_settings_command_t command = os_settings_modern_pointer(&g_view,
            x, y, &arg);
        assert(command == OS_SETTINGS_CMD_POINTER_ACCEL_SET && arg == 1);
    }

    g_view.selected_category = 0;
    g_view.display_selected_index = g_view.display_current_index;
    assert(find_row_layout(&g_view, 0, OS_SETTINGS_CMD_DISPLAY_APPLY,
                           OS_SETTINGS_ROW_ACTION, &row));
    {
        int32_t arg = 0;
        int32_t x = row.x + row.w - 20;
        int32_t y = row.y + row.h / 2;
        os_settings_command_t command = os_settings_modern_pointer(&g_view,
            x, y, &arg);
        assert(command == OS_SETTINGS_CMD_NONE);
    }
    g_view.display_selected_index = 2;
    assert(find_row_layout(&g_view, 0, OS_SETTINGS_CMD_DISPLAY_APPLY,
                           OS_SETTINGS_ROW_ACTION, &row));
    {
        int32_t arg = 0;
        int32_t x = row.x + 20;
        int32_t y = row.y + row.h / 2;
        os_settings_command_t command = os_settings_modern_pointer(&g_view,
            x, y, &arg);
        assert(command == OS_SETTINGS_CMD_DISPLAY_APPLY);
    }

    g_view.pane = 1;
    g_view.width = 700;
    g_view.height = 560;
    os_settings_layout_t layout;
    os_settings_layout(&g_view, &layout);
    {
        int32_t arg = 0;
        os_settings_command_t command = os_settings_modern_pointer(&g_view,
            layout.back_x + 20, layout.back_y + 20, &arg);
        assert(command == OS_SETTINGS_CMD_BACK);
    }
}

static void test_text_and_render(void) {
    os_settings_text_line_t lines[OS_SETTINGS_TEXT_LINES_MAX];
    const char *text =
        "The quick brown fox jumps over the lazy dog and keeps running until "
        "the line wraps around the content card.";
    uint32_t count = os_settings_text_wrap(text, 200, 1, lines,
                                           OS_SETTINGS_TEXT_LINES_MAX);
    assert(count > 1);
    for (uint32_t i = 0; i < count && i < OS_SETTINGS_TEXT_LINES_MAX; ++i) {
        char buffer[256];
        assert(lines[i].length < sizeof(buffer));
        memcpy(buffer, text + lines[i].start, lines[i].length);
        buffer[lines[i].length] = '\0';
        assert(os_settings_measure_text(buffer, 1) <= 200);
    }
    count = os_settings_text_wrap("SUPERCALIFRAGILISTICEXPIALIDOCIOUS", 80, 1,
                                  lines, OS_SETTINGS_TEXT_LINES_MAX);
    assert(count > 1);

    sample_view();
    g_view.selected_category = 0;
    g_view.status = NULL;
    g_view.pane = 0;
    g_view.nav_scroll = os_settings_nav_scroll_for_selection(&g_view, 0);
    os_fluent2_palette_t palette = os_fluent2_palette_accent(0, 0);
    memset(g_pixels, 0, sizeof(g_pixels));
    os_settings_modern_render(&g_view, g_pixels);
    assert(g_pixels[0] == palette.canvas);
    uint32_t background = 0, card = 0, selected = 0;
    for (uint32_t i = 0; i < 960U * 620U; ++i) {
        if (g_pixels[i] == palette.canvas) ++background;
        if (g_pixels[i] == palette.card) ++card;
        if (g_pixels[i] == palette.selected) ++selected;
    }
    assert(background > 1000);
    assert(card > 1000);
    assert(selected > 100);

    os_settings_layout_t layout;
    os_settings_layout(&g_view, &layout);
    os_settings_nav_row_t rows[OS_SETTINGS_NAV_ROWS_MAX];
    uint32_t row_count = os_settings_nav_rows_build(&g_view, rows,
                                                    OS_SETTINGS_NAV_ROWS_MAX);
    int selected_row_found = 0;
    for (uint32_t i = 0; i < row_count; ++i) {
        if (rows[i].kind != 1 || rows[i].category != 0) continue;
        int32_t top = layout.list_y + rows[i].y - (int32_t)g_view.nav_scroll;
        uint32_t pixel = g_pixels[(size_t)(top + 24) * 960U +
                                  (size_t)(layout.list_x + 8)];
        assert(pixel == palette.selected);
        selected_row_found = 1;
        break;
    }
    assert(selected_row_found);

    g_view.dark = 1;
    g_view.accent_id = 2;
    g_view.width = 700;
    g_view.height = 560;
    g_view.pane = 0;
    g_view.status = "AUDIO SETTINGS";
    g_view.nav_scroll = 0;
    os_settings_modern_render(&g_view, g_pixels);
    palette = os_fluent2_palette_accent(1, 2);
    assert(g_pixels[0] == palette.canvas);
    g_view.pane = 1;
    g_view.selected_category = 21;
    os_settings_modern_render(&g_view, g_pixels);
    assert(g_pixels[0] == palette.canvas);
}

int main(void) {
    test_categories_and_search();
    test_layout();
    test_navigation();
    test_pages();
    test_pointer_mapping();
    test_text_and_render();
    puts("Modern Settings host tests PASS");
    return 0;
}
