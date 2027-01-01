#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../kernel/user/desktop_context_menu.h"

static os_menu_item_t items[OS_MENU_MAX_ITEMS];

static unsigned build(os_menu_kind_t kind, uint32_t flags) {
    memset(items, 0, sizeof(items));
    return os_menu_build(kind, flags, items, OS_MENU_MAX_ITEMS);
}

static void assert_unique(unsigned count) {
    for (unsigned i = 0; i < count; ++i)
        for (unsigned j = 0; j < i; ++j)
            assert(items[i].action != items[j].action);
}

int main(void) {
    unsigned count = build(OS_MENU_KIND_DESKTOP_BACKGROUND, 0);
    assert(count == 10);
    assert(os_menu_has(items, count, OS_MENU_ACTION_REFRESH));
    assert(os_menu_has(items, count, OS_MENU_ACTION_SYSTEM_SETTINGS));
    assert(os_menu_has(items, count, OS_MENU_ACTION_FILE_MANAGER));
    assert(os_menu_has(items, count, OS_MENU_ACTION_ADD_SHORTCUT));
    assert(os_menu_has(items, count, OS_MENU_ACTION_OPEN_DESKTOP_FOLDER));
    assert(os_menu_has(items, count, OS_MENU_ACTION_NEW_FOLDER));
    assert(os_menu_has(items, count, OS_MENU_ACTION_NEW_TEXT_DOCUMENT));
    assert(os_menu_has(items, count, OS_MENU_ACTION_OPEN_TERMINAL));
    assert(os_menu_has(items, count, OS_MENU_ACTION_ARRANGE_ICONS));
    assert(os_menu_has(items, count, OS_MENU_ACTION_PASTE));
    assert(!os_menu_enabled(items, count, OS_MENU_ACTION_PASTE));
    assert_unique(count);
    count = build(OS_MENU_KIND_DESKTOP_BACKGROUND, OS_MENU_FLAG_FILE_CLIPBOARD);
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_PASTE));
    /* No backend: view/sort and per-page Settings deep links are omitted. */
    assert(!os_menu_has(items, count, OS_MENU_ACTION_VIEW_TOGGLE));
    assert(!os_menu_has(items, count, OS_MENU_ACTION_SORT));

    count = build(OS_MENU_KIND_DESKTOP_APP, 0);
    assert(count == 3);
    assert(os_menu_has(items, count, OS_MENU_ACTION_OPEN));
    assert(os_menu_has(items, count, OS_MENU_ACTION_REMOVE_SHORTCUT));
    assert(os_menu_has(items, count, OS_MENU_ACTION_PIN_TO_DOCK));
    assert(!os_menu_has(items, count, OS_MENU_ACTION_UNPIN_FROM_DOCK));
    count = build(OS_MENU_KIND_DESKTOP_APP, OS_MENU_FLAG_PINNED);
    assert(os_menu_has(items, count, OS_MENU_ACTION_UNPIN_FROM_DOCK));
    assert(!os_menu_has(items, count, OS_MENU_ACTION_PIN_TO_DOCK));

    count = build(OS_MENU_KIND_DESKTOP_FILE,
                  OS_MENU_FLAG_WRITABLE | OS_MENU_FLAG_FILE_CLIPBOARD);
    assert(count == 8);
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_OPEN));
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_SHOW_IN_FILE_MANAGER));
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_MOVE_TO_TRASH));
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_CUT));
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_COPY));
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_PASTE));
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_RENAME));
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_PROPERTIES));
    assert_unique(count);
    count = build(OS_MENU_KIND_DESKTOP_FILE, 0);
    assert(!os_menu_enabled(items, count, OS_MENU_ACTION_CUT));
    assert(!os_menu_enabled(items, count, OS_MENU_ACTION_PASTE));
    assert(!os_menu_enabled(items, count, OS_MENU_ACTION_RENAME));

    /* The first nine File Manager rows are the legacy order used by existing
     * QMP keyboard and pointer tests; new actions append after them. */
    count = build(OS_MENU_KIND_FM_ITEM,
                  OS_MENU_FLAG_SELECTION | OS_MENU_FLAG_WRITABLE |
                  OS_MENU_FLAG_FILE_CLIPBOARD | OS_MENU_FLAG_OPEN_WITH);
    assert(count == 15);
    assert(items[0].action == OS_MENU_ACTION_NEW_FOLDER);
    assert(items[1].action == OS_MENU_ACTION_NEW_FILE);
    assert(items[2].action == OS_MENU_ACTION_RENAME);
    assert(items[3].action == OS_MENU_ACTION_MOVE_TO_TRASH);
    assert(items[4].action == OS_MENU_ACTION_COPY);
    assert(items[5].action == OS_MENU_ACTION_CUT);
    assert(items[6].action == OS_MENU_ACTION_PASTE);
    assert(items[7].action == OS_MENU_ACTION_OPEN_TRASH);
    assert(items[8].action == OS_MENU_ACTION_COMPRESS);
    assert(items[9].action == OS_MENU_ACTION_OPEN);
    assert(items[10].action == OS_MENU_ACTION_OPEN_WITH_DEFAULT);
    assert(items[11].action == OS_MENU_ACTION_REFRESH);
    assert(items[12].action == OS_MENU_ACTION_SORT);
    assert(items[13].action == OS_MENU_ACTION_VIEW_TOGGLE);
    assert(items[14].action == OS_MENU_ACTION_PROPERTIES);
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_OPEN));
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_OPEN_WITH_DEFAULT));
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_REFRESH));
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_SORT));
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_VIEW_TOGGLE));
    assert_unique(count);
    count = build(OS_MENU_KIND_FM_ITEM, OS_MENU_FLAG_SELECTION | OS_MENU_FLAG_MULTI);
    assert(!os_menu_enabled(items, count, OS_MENU_ACTION_RENAME));
    assert(!os_menu_enabled(items, count, OS_MENU_ACTION_PROPERTIES));
    assert(!os_menu_enabled(items, count, OS_MENU_ACTION_COMPRESS));
    assert(!os_menu_enabled(items, count, OS_MENU_ACTION_OPEN_WITH_DEFAULT));

    count = build(OS_MENU_KIND_FM_EMPTY, OS_MENU_FLAG_WRITABLE);
    assert(count == 6);
    assert(os_menu_has(items, count, OS_MENU_ACTION_NEW_FOLDER));
    assert(os_menu_has(items, count, OS_MENU_ACTION_NEW_FILE));
    assert(os_menu_has(items, count, OS_MENU_ACTION_REFRESH));
    assert(os_menu_has(items, count, OS_MENU_ACTION_SORT));
    assert(os_menu_has(items, count, OS_MENU_ACTION_VIEW_TOGGLE));
    assert(os_menu_has(items, count, OS_MENU_ACTION_PASTE));
    assert(!os_menu_has(items, count, OS_MENU_ACTION_OPEN));
    assert(!os_menu_has(items, count, OS_MENU_ACTION_RENAME));
    assert(!os_menu_has(items, count, OS_MENU_ACTION_MOVE_TO_TRASH));
    assert(!os_menu_enabled(items, count, OS_MENU_ACTION_PASTE));
    assert_unique(count);

    count = build(OS_MENU_KIND_FM_SIDEBAR,
                  OS_MENU_FLAG_WRITABLE | OS_MENU_FLAG_FILE_CLIPBOARD);
    assert(count == 4);
    assert(os_menu_has(items, count, OS_MENU_ACTION_OPEN));
    assert(os_menu_has(items, count, OS_MENU_ACTION_REFRESH));
    assert(os_menu_has(items, count, OS_MENU_ACTION_PASTE));
    assert(os_menu_has(items, count, OS_MENU_ACTION_NEW_FOLDER));
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_PASTE));
    assert_unique(count);

    count = build(OS_MENU_KIND_FM_TRASH, OS_MENU_FLAG_SELECTION);
    assert(count == 3);
    assert(os_menu_has(items, count, OS_MENU_ACTION_RESTORE));
    assert(os_menu_has(items, count, OS_MENU_ACTION_DELETE_PERMANENT));
    assert(os_menu_has(items, count, OS_MENU_ACTION_PROPERTIES));

    count = build(OS_MENU_KIND_DOCK_WINDOW,
                  OS_MENU_FLAG_MULTIPLE_WINDOWS | OS_MENU_FLAG_PINNED);
    assert(count == 5);
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_ACTIVATE_WINDOW));
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_MINIMIZE_WINDOW));
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_CLOSE_WINDOW));
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_SHOW_WINDOW_GROUP));
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_UNPIN_FROM_DOCK));
    assert_unique(count);
    count = build(OS_MENU_KIND_DOCK_WINDOW, OS_MENU_FLAG_WINDOW_MINIMIZED);
    assert(!os_menu_enabled(items, count, OS_MENU_ACTION_MINIMIZE_WINDOW));
    assert(!os_menu_enabled(items, count, OS_MENU_ACTION_SHOW_WINDOW_GROUP));

    count = build(OS_MENU_KIND_DOCK_APP, 0);
    assert(count == 3);
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_LAUNCH_APP));
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_PIN_TO_DOCK));
    assert(!os_menu_enabled(items, count, OS_MENU_ACTION_SHOW_WINDOW_GROUP));
    count = build(OS_MENU_KIND_DOCK_APP,
                  OS_MENU_FLAG_HAS_WINDOW | OS_MENU_FLAG_MULTIPLE_WINDOWS |
                  OS_MENU_FLAG_PINNED);
    assert(!os_menu_enabled(items, count, OS_MENU_ACTION_LAUNCH_APP));
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_SHOW_WINDOW_GROUP));
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_UNPIN_FROM_DOCK));

    count = build(OS_MENU_KIND_START_APP, OS_MENU_FLAG_PINNED);
    assert(count == 2);
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_OPEN));
    assert(os_menu_enabled(items, count, OS_MENU_ACTION_UNPIN_FROM_DOCK));

    /* Every menu kind must produce well-formed rows with a non-NONE action
     * and a non-empty label for both an empty and a fully populated context. */
    for (unsigned kind = OS_MENU_KIND_DESKTOP_BACKGROUND;
         kind <= OS_MENU_KIND_START_APP; ++kind) {
        uint32_t flags[] = {
            0U,
            OS_MENU_FLAG_SELECTION | OS_MENU_FLAG_DIRECTORY |
            OS_MENU_FLAG_MULTI | OS_MENU_FLAG_FILE_CLIPBOARD |
            OS_MENU_FLAG_WRITABLE | OS_MENU_FLAG_IN_TRASH |
            OS_MENU_FLAG_PINNED | OS_MENU_FLAG_HAS_WINDOW |
            OS_MENU_FLAG_MULTIPLE_WINDOWS | OS_MENU_FLAG_WINDOW_MINIMIZED |
            OS_MENU_FLAG_OPEN_WITH,
        };
        for (unsigned f = 0; f < sizeof(flags) / sizeof(flags[0]); ++f) {
            count = build((os_menu_kind_t)kind, flags[f]);
            assert(count > 0);
            assert_unique(count);
            for (unsigned i = 0; i < count; ++i) {
                assert(items[i].action != OS_MENU_ACTION_NONE);
                assert(items[i].label && items[i].label[0]);
            }
        }
    }

    puts("Desktop context menu model tests PASS");
    return 0;
}
