#ifndef OS_DESKTOP_CONTEXT_MENU_H
#define OS_DESKTOP_CONTEXT_MENU_H

/*
 * Host-testable context-menu model.
 *
 * The compositor and the File Manager keep their existing pointer hit testing
 * and drawing, but menu entries, ordering, labels and enabled state come from
 * this table.  Host tests can therefore verify that every menu item has a real
 * backend action (and that unavailable actions are disabled/omitted) without a
 * framebuffer or QEMU.
 */

#include <stddef.h>
#include <stdint.h>

typedef enum {
    OS_MENU_ACTION_NONE = 0,
    OS_MENU_ACTION_OPEN,
    OS_MENU_ACTION_OPEN_WITH_DEFAULT,
    OS_MENU_ACTION_SHOW_IN_FILE_MANAGER,
    OS_MENU_ACTION_CUT,
    OS_MENU_ACTION_COPY,
    OS_MENU_ACTION_PASTE,
    OS_MENU_ACTION_RENAME,
    OS_MENU_ACTION_MOVE_TO_TRASH,
    OS_MENU_ACTION_RESTORE,
    OS_MENU_ACTION_DELETE_PERMANENT,
    OS_MENU_ACTION_PROPERTIES,
    OS_MENU_ACTION_COMPRESS,
    OS_MENU_ACTION_OPEN_TRASH,
    OS_MENU_ACTION_NEW_FOLDER,
    OS_MENU_ACTION_NEW_FILE,
    OS_MENU_ACTION_NEW_TEXT_DOCUMENT,
    OS_MENU_ACTION_REFRESH,
    OS_MENU_ACTION_SORT,
    OS_MENU_ACTION_VIEW_TOGGLE,
    OS_MENU_ACTION_OPEN_TERMINAL,
    OS_MENU_ACTION_SYSTEM_SETTINGS,
    OS_MENU_ACTION_FILE_MANAGER,
    OS_MENU_ACTION_ADD_SHORTCUT,
    OS_MENU_ACTION_OPEN_DESKTOP_FOLDER,
    OS_MENU_ACTION_ARRANGE_ICONS,
    OS_MENU_ACTION_PIN_TO_DOCK,
    OS_MENU_ACTION_UNPIN_FROM_DOCK,
    OS_MENU_ACTION_REMOVE_SHORTCUT,
    OS_MENU_ACTION_ACTIVATE_WINDOW,
    OS_MENU_ACTION_MINIMIZE_WINDOW,
    OS_MENU_ACTION_CLOSE_WINDOW,
    OS_MENU_ACTION_SHOW_WINDOW_GROUP,
    OS_MENU_ACTION_LAUNCH_APP,
} os_menu_action_t;

typedef enum {
    OS_MENU_KIND_DESKTOP_BACKGROUND = 0,
    OS_MENU_KIND_DESKTOP_APP,
    OS_MENU_KIND_DESKTOP_FILE,
    OS_MENU_KIND_FM_ITEM,
    OS_MENU_KIND_FM_EMPTY,
    OS_MENU_KIND_FM_SIDEBAR,
    OS_MENU_KIND_FM_TRASH,
    OS_MENU_KIND_DOCK_WINDOW,
    OS_MENU_KIND_DOCK_APP,
    OS_MENU_KIND_START_APP,
} os_menu_kind_t;

enum {
    OS_MENU_FLAG_SELECTION = 1U << 0,
    OS_MENU_FLAG_DIRECTORY = 1U << 1,
    OS_MENU_FLAG_MULTI = 1U << 2,
    OS_MENU_FLAG_FILE_CLIPBOARD = 1U << 3,
    OS_MENU_FLAG_WRITABLE = 1U << 4,
    OS_MENU_FLAG_IN_TRASH = 1U << 5,
    OS_MENU_FLAG_PINNED = 1U << 6,
    OS_MENU_FLAG_HAS_WINDOW = 1U << 7,
    OS_MENU_FLAG_MULTIPLE_WINDOWS = 1U << 8,
    OS_MENU_FLAG_WINDOW_MINIMIZED = 1U << 9,
    OS_MENU_FLAG_OPEN_WITH = 1U << 10,
};

enum {
    OS_MENU_ITEM_ENABLED = 1U << 0,
};

typedef struct {
    uint16_t action;
    uint16_t flags;
    const char *label;
} os_menu_item_t;

#define OS_MENU_MAX_ITEMS 20U

static inline int os_menu_has(const os_menu_item_t *items, unsigned count,
                              uint16_t action) {
    if (!items) return 0;
    for (unsigned i = 0; i < count; ++i)
        if (items[i].action == action) return 1;
    return 0;
}

static inline int os_menu_enabled(const os_menu_item_t *items, unsigned count,
                                  uint16_t action) {
    if (!items) return 0;
    for (unsigned i = 0; i < count; ++i)
        if (items[i].action == action)
            return (items[i].flags & OS_MENU_ITEM_ENABLED) != 0;
    return 0;
}

static inline unsigned os_menu_add(os_menu_item_t *items, unsigned count,
                                   unsigned capacity, uint16_t action,
                                   const char *label, int enabled) {
    if (!items || count >= capacity) return count;
    items[count].action = action;
    items[count].label = label;
    items[count].flags = enabled ? OS_MENU_ITEM_ENABLED : 0;
    return count + 1U;
}

static inline unsigned os_menu_build(os_menu_kind_t kind, uint32_t flags,
                                     os_menu_item_t *items, unsigned capacity) {
    if (!items || !capacity) return 0;
    unsigned n = 0;
    int selection = (flags & OS_MENU_FLAG_SELECTION) != 0;
    int multi = (flags & OS_MENU_FLAG_MULTI) != 0;
    int clipboard = (flags & OS_MENU_FLAG_FILE_CLIPBOARD) != 0;
    int writable = (flags & OS_MENU_FLAG_WRITABLE) != 0;
    int pinned = (flags & OS_MENU_FLAG_PINNED) != 0;
    switch (kind) {
    case OS_MENU_KIND_DESKTOP_BACKGROUND:
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_REFRESH,
                        "Refresh desktop", 1);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_SYSTEM_SETTINGS,
                        "System Settings", 1);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_FILE_MANAGER,
                        "File Manager", 1);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_ADD_SHORTCUT,
                        "Add app shortcut", 1);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_OPEN_DESKTOP_FOLDER,
                        "Open desktop folder", 1);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_NEW_FOLDER,
                        "New folder", 1);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_ARRANGE_ICONS,
                        "Arrange desktop icons", 1);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_PASTE,
                        "Paste", clipboard);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_NEW_TEXT_DOCUMENT,
                        "New text document", 1);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_OPEN_TERMINAL,
                        "Open Terminal", 1);
        break;
    case OS_MENU_KIND_DESKTOP_APP:
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_OPEN, "Open", 1);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_REMOVE_SHORTCUT,
                        "Remove shortcut", 1);
        n = os_menu_add(items, n, capacity,
                        pinned ? OS_MENU_ACTION_UNPIN_FROM_DOCK
                               : OS_MENU_ACTION_PIN_TO_DOCK,
                        pinned ? "Unpin from Dock" : "Pin to Dock", 1);
        break;
    case OS_MENU_KIND_DESKTOP_FILE:
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_OPEN, "Open", 1);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_SHOW_IN_FILE_MANAGER,
                        "Show in File Manager", 1);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_MOVE_TO_TRASH,
                        "Move to Trash", 1);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_CUT, "Cut",
                        writable);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_COPY, "Copy", 1);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_PASTE, "Paste",
                        clipboard);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_RENAME, "Rename",
                        writable);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_PROPERTIES,
                        "Properties", 1);
        break;
    case OS_MENU_KIND_FM_ITEM:
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_NEW_FOLDER,
                        "NEW FOLDER", writable);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_NEW_FILE,
                        "NEW FILE", writable);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_RENAME, "RENAME",
                        selection && !multi);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_MOVE_TO_TRASH,
                        "MOVE TO TRASH", selection);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_COPY, "COPY",
                        selection);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_CUT, "CUT",
                        selection && writable);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_PASTE, "PASTE",
                        clipboard && writable);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_OPEN_TRASH,
                        "OPEN TRASH", 1);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_COMPRESS,
                        "COMPRESS TO ZIP", selection && !multi);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_OPEN, "OPEN",
                        selection);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_OPEN_WITH_DEFAULT,
                        "OPEN WITH DEFAULT APP",
                        selection && (flags & OS_MENU_FLAG_OPEN_WITH));
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_REFRESH, "REFRESH",
                        1);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_SORT, "SORT", 1);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_VIEW_TOGGLE, "VIEW",
                        1);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_PROPERTIES,
                        "PROPERTIES", selection && !multi);
        break;
    case OS_MENU_KIND_FM_EMPTY:
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_NEW_FOLDER,
                        "NEW FOLDER", writable);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_NEW_FILE,
                        "NEW FILE", writable);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_REFRESH, "REFRESH",
                        1);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_SORT, "SORT", 1);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_VIEW_TOGGLE, "VIEW",
                        1);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_PASTE, "PASTE",
                        clipboard && writable);
        break;
    case OS_MENU_KIND_FM_SIDEBAR:
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_OPEN, "OPEN", 1);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_REFRESH, "REFRESH",
                        1);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_PASTE, "PASTE",
                        clipboard && writable);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_NEW_FOLDER,
                        "NEW FOLDER", writable);
        break;
    case OS_MENU_KIND_FM_TRASH:
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_RESTORE, "RESTORE",
                        selection);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_DELETE_PERMANENT,
                        "DELETE PERMANENTLY", selection);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_PROPERTIES,
                        "PROPERTIES", selection && !multi);
        break;
    case OS_MENU_KIND_DOCK_WINDOW:
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_ACTIVATE_WINDOW,
                        "ACTIVATE WINDOW", 1);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_MINIMIZE_WINDOW,
                        "MINIMIZE WINDOW",
                        (flags & OS_MENU_FLAG_WINDOW_MINIMIZED) == 0);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_CLOSE_WINDOW,
                        "CLOSE WINDOW", 1);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_SHOW_WINDOW_GROUP,
                        "SHOW WINDOW GROUP",
                        (flags & OS_MENU_FLAG_MULTIPLE_WINDOWS) != 0);
        n = os_menu_add(items, n, capacity,
                        pinned ? OS_MENU_ACTION_UNPIN_FROM_DOCK
                               : OS_MENU_ACTION_PIN_TO_DOCK,
                        pinned ? "UNPIN APP" : "PIN APP", 1);
        break;
    case OS_MENU_KIND_DOCK_APP:
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_LAUNCH_APP,
                        "LAUNCH APP", (flags & OS_MENU_FLAG_HAS_WINDOW) == 0);
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_SHOW_WINDOW_GROUP,
                        "SHOW WINDOW GROUP",
                        (flags & OS_MENU_FLAG_MULTIPLE_WINDOWS) != 0);
        n = os_menu_add(items, n, capacity,
                        pinned ? OS_MENU_ACTION_UNPIN_FROM_DOCK
                               : OS_MENU_ACTION_PIN_TO_DOCK,
                        pinned ? "UNPIN APP" : "PIN APP", 1);
        break;
    case OS_MENU_KIND_START_APP:
        n = os_menu_add(items, n, capacity, OS_MENU_ACTION_OPEN, "OPEN", 1);
        n = os_menu_add(items, n, capacity,
                        pinned ? OS_MENU_ACTION_UNPIN_FROM_DOCK
                               : OS_MENU_ACTION_PIN_TO_DOCK,
                        pinned ? "UNPIN FROM DOCK" : "PIN TO DOCK", 1);
        break;
    default:
        break;
    }
    return n;
}

#endif
