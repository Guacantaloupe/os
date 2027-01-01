#ifndef OS_FILE_MANAGER_MODERN_UI_H
#define OS_FILE_MANAGER_MODERN_UI_H

/*
 * Modern File Manager presentation layer.
 *
 * Android Files supplies the information architecture (a browse/storage
 * navigation rail, file categories, a search field, a storage usage card and
 * large list/grid targets); Fluent 2 supplies the surfaces, typography,
 * controls and light/dark/accent palette.  The header is compiled into the
 * File Manager application and into host tests, so filtering, layout, hit
 * testing and keyboard mapping are verifiable without Wayland or QEMU.
 *
 * The legacy compact File Manager UI stays in wayland_welcome.c and is only
 * used when the application is started with --compact-file-manager-ui.  This
 * file never changes the legacy behaviour, and the legacy context menu/action
 * dialogs remain the single implementation of those operations.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "fluent2_controls.h"
#include "fluent2_tokens.h"
#include "os_shell_font.h"
#include "desktop_accent.h"

/* ------------------------------------------------------------ navigation */

enum {
    OS_FM_PLACE_RECENTS = 0,
    OS_FM_PLACE_IMAGES,
    OS_FM_PLACE_VIDEOS,
    OS_FM_PLACE_AUDIO,
    OS_FM_PLACE_DOCUMENTS,
    OS_FM_PLACE_DOWNLOADS,
    OS_FM_PLACE_STORAGE,
    OS_FM_PLACE_EXTERNAL,
    OS_FM_PLACE_TRASH,
    OS_FM_PLACE_COUNT,
};

enum {
    OS_FM_CATEGORY_ALL = 0,
    OS_FM_CATEGORY_IMAGES,
    OS_FM_CATEGORY_VIDEOS,
    OS_FM_CATEGORY_AUDIO,
    OS_FM_CATEGORY_DOCUMENTS,
};

typedef enum {
    OS_FM_CMD_NONE = 0,
    OS_FM_CMD_ITEM_PRESS,       /* arg = source entry index */
    OS_FM_CMD_ITEM_MENU,        /* arg = source entry index */
    OS_FM_CMD_PLACE,            /* arg = OS_FM_PLACE_* */
    OS_FM_CMD_SEARCH_FOCUS,
    OS_FM_CMD_SEARCH_CLEAR,
    OS_FM_CMD_LOCATION_EDIT,
    OS_FM_CMD_NAV_BACK,
    OS_FM_CMD_NAV_FORWARD,
    OS_FM_CMD_NAV_UP,
    OS_FM_CMD_SORT,
    OS_FM_CMD_VIEW_TOGGLE,
    OS_FM_CMD_HIDDEN_TOGGLE,
    OS_FM_CMD_REFRESH,
    OS_FM_CMD_NEW_FOLDER,
    OS_FM_CMD_MENU,             /* arg = -2 overflow, -1 background, >=0 item */
    OS_FM_CMD_CLEAR_SELECTION,
    OS_FM_CMD_FOCUS_ITEM,       /* arg = source entry index (keyboard) */
    OS_FM_CMD_OPEN_FOCUS,       /* arg = source entry index (keyboard) */
    OS_FM_CMD_SELECT_ALL,
    OS_FM_CMD_RENAME,
    OS_FM_CMD_DELETE,
    OS_FM_CMD_ESCAPE,
    OS_FM_CMD_SIDEBAR_MENU,     /* arg = OS_FM_PLACE_* (right click) */
    OS_FM_CMD__COUNT,
} os_fm_command_t;

typedef enum {
    OS_FM_KIND_FOLDER = 0,
    OS_FM_KIND_IMAGE,
    OS_FM_KIND_VIDEO,
    OS_FM_KIND_AUDIO,
    OS_FM_KIND_DOCUMENT,
    OS_FM_KIND_ARCHIVE,
    OS_FM_KIND_OTHER,
} os_fm_kind_t;

enum {
    OS_FM_ITEM_FLAG_SELECTED = 1U << 0,
    OS_FM_ITEM_FLAG_DIRECTORY = 1U << 1,
};

#define OS_FM_MAX_ENTRIES 256U
#define OS_FM_PAGE_UNUSED 0U

typedef struct {
    const char *name;
    uint64_t size;
    uint32_t source_index;
    uint8_t flags;
    uint8_t kind;
    uint8_t reserved[2];
} os_fm_item_t;

/* Everything one paint or hit test needs.  The application fills this from
 * its existing File Manager state; host tests use small synthetic values. */
typedef struct {
    uint32_t width, height;
    int dark;
    uint32_t accent_id;
    const char *path;
    const char *home_path;       /* /data/home or /ext/home */
    uint32_t category;           /* OS_FM_CATEGORY_* */
    uint32_t selected_place;     /* OS_FM_PLACE_* */
    int search_active;           /* text box has keyboard focus */
    const char *search_query;    /* active filter */
    const char *search_edit;     /* text shown while editing */
    int location_editing;
    const char *location_edit;
    int32_t focus;               /* source entry index, or -1 */
    uint32_t scroll;
    uint32_t nav_scroll;
    int grid_view;
    const char *sort_label;
    int show_hidden;
    int data_available;
    int ext_available;
    int storage_known;
    uint64_t storage_total;
    uint64_t storage_available;
    int can_back;
    int can_forward;
    int can_up;
    const char *status;
    uint32_t item_count;
    os_fm_item_t items[OS_FM_MAX_ENTRIES];
    /* Drag feedback: the folder row or sidebar place under the pointer.  The
     * application resolves the target to a real path before moving files. */
    int drag_active;
    int32_t drop_source;         /* source entry index, or -1 */
    int32_t drop_place;          /* OS_FM_PLACE_*, or -1 */
    int drop_current;            /* pointer is over the current folder */
} os_fm_modern_view_t;

/* --------------------------------------------------------------- strings */

static inline const char *os_fm_place_label(uint32_t place) {
    switch (place) {
    case OS_FM_PLACE_RECENTS: return "Recents";
    case OS_FM_PLACE_IMAGES: return "Images";
    case OS_FM_PLACE_VIDEOS: return "Videos";
    case OS_FM_PLACE_AUDIO: return "Audio";
    case OS_FM_PLACE_DOCUMENTS: return "Documents";
    case OS_FM_PLACE_DOWNLOADS: return "Downloads";
    case OS_FM_PLACE_STORAGE: return "Internal storage";
    case OS_FM_PLACE_EXTERNAL: return "External storage";
    case OS_FM_PLACE_TRASH: return "Trash";
    default: return "Files";
    }
}

static inline const char *os_fm_category_label(uint32_t category) {
    switch (category) {
    case OS_FM_CATEGORY_IMAGES: return "Images";
    case OS_FM_CATEGORY_VIDEOS: return "Videos";
    case OS_FM_CATEGORY_AUDIO: return "Audio";
    case OS_FM_CATEGORY_DOCUMENTS: return "Documents";
    default: return "Recents";
    }
}

static inline uint32_t os_fm_category_for_place(uint32_t place) {
    switch (place) {
    case OS_FM_PLACE_IMAGES: return OS_FM_CATEGORY_IMAGES;
    case OS_FM_PLACE_VIDEOS: return OS_FM_CATEGORY_VIDEOS;
    case OS_FM_PLACE_AUDIO: return OS_FM_CATEGORY_AUDIO;
    case OS_FM_PLACE_DOCUMENTS: return OS_FM_CATEGORY_DOCUMENTS;
    default: return OS_FM_CATEGORY_ALL;
    }
}

static inline int os_fm_place_is_category(uint32_t place) {
    return place >= OS_FM_PLACE_IMAGES && place <= OS_FM_PLACE_DOCUMENTS;
}

static inline int os_fm_place_disabled(const os_fm_modern_view_t *view,
                                       uint32_t place) {
    if (!view) return 1;
    if (place == OS_FM_PLACE_STORAGE) return !view->data_available;
    if (place == OS_FM_PLACE_EXTERNAL) return !view->ext_available;
    if (place >= OS_FM_PLACE_COUNT) return 1;
    return 0;
}

static inline uint32_t os_fm_text_width(const char *text, uint32_t scale) {
    uint32_t width = 0;
    if (!text) return 0;
    while (*text) {
        width += (uint32_t)os_shell_font_glyph((unsigned char)*text)->advance *
                 (scale ? scale : 1U);
        ++text;
    }
    return width;
}

static inline uint32_t os_fm_strlen(const char *text) {
    uint32_t length = 0;
    if (!text) return 0;
    while (text[length]) ++length;
    return length;
}

static inline int os_fm_char_equal_ci(unsigned char a, unsigned char b) {
    if (a >= 'A' && a <= 'Z') a = (unsigned char)(a + ('a' - 'A'));
    if (b >= 'A' && b <= 'Z') b = (unsigned char)(b + ('a' - 'A'));
    return a == b;
}

static inline const char *os_fm_extension(const char *name) {
    const char *dot = 0;
    if (!name) return "";
    for (const char *cursor = name; *cursor; ++cursor)
        if (*cursor == '.') dot = cursor;
    return dot && dot != name ? dot + 1 : "";
}

static inline int os_fm_extension_is(const char *name, const char *a,
                                     const char *b) {
    const char *extension = os_fm_extension(name);
    if (!extension[0]) return 0;
    if (a && os_fm_strlen(extension) == os_fm_strlen(a)) {
        uint32_t i = 0;
        for (; i < os_fm_strlen(a); ++i)
            if (!os_fm_char_equal_ci((unsigned char)extension[i],
                                     (unsigned char)a[i])) break;
        if (i == os_fm_strlen(a)) return 1;
    }
    if (b && os_fm_strlen(extension) == os_fm_strlen(b)) {
        uint32_t i = 0;
        for (; i < os_fm_strlen(b); ++i)
            if (!os_fm_char_equal_ci((unsigned char)extension[i],
                                     (unsigned char)b[i])) break;
        if (i == os_fm_strlen(b)) return 1;
    }
    return 0;
}

static inline uint8_t os_fm_kind_for_name(const char *name, int is_directory) {
    if (is_directory) return OS_FM_KIND_FOLDER;
    if (os_fm_extension_is(name, "bmp", "png") ||
        os_fm_extension_is(name, "jpg", "jpeg") ||
        os_fm_extension_is(name, "gif", "webp") ||
        os_fm_extension_is(name, "svg", "ico") ||
        os_fm_extension_is(name, "tif", "tiff"))
        return OS_FM_KIND_IMAGE;
    if (os_fm_extension_is(name, "mp4", "mkv") ||
        os_fm_extension_is(name, "webm", "avi") ||
        os_fm_extension_is(name, "mov", "m4v") ||
        os_fm_extension_is(name, "3gp", "mpg"))
        return OS_FM_KIND_VIDEO;
    if (os_fm_extension_is(name, "mp3", "wav") ||
        os_fm_extension_is(name, "flac", "ogg") ||
        os_fm_extension_is(name, "m4a", "aac") ||
        os_fm_extension_is(name, "opus", "mid"))
        return OS_FM_KIND_AUDIO;
    if (os_fm_extension_is(name, "txt", "md") ||
        os_fm_extension_is(name, "pdf", "doc") ||
        os_fm_extension_is(name, "docx", "odt") ||
        os_fm_extension_is(name, "rtf", "csv") ||
        os_fm_extension_is(name, "xls", "xlsx") ||
        os_fm_extension_is(name, "ppt", "pptx") ||
        os_fm_extension_is(name, "json", "xml") ||
        os_fm_extension_is(name, "log", "html"))
        return OS_FM_KIND_DOCUMENT;
    if (os_fm_extension_is(name, "zip", "gzip") ||
        os_fm_extension_is(name, "gz", "tar") ||
        os_fm_extension_is(name, "7z", "rar") ||
        os_fm_extension_is(name, "xz", "bz2"))
        return OS_FM_KIND_ARCHIVE;
    return OS_FM_KIND_OTHER;
}

static inline uint32_t os_fm_category_for_kind(uint8_t kind) {
    switch (kind) {
    case OS_FM_KIND_IMAGE: return OS_FM_CATEGORY_IMAGES;
    case OS_FM_KIND_VIDEO: return OS_FM_CATEGORY_VIDEOS;
    case OS_FM_KIND_AUDIO: return OS_FM_CATEGORY_AUDIO;
    case OS_FM_KIND_DOCUMENT: return OS_FM_CATEGORY_DOCUMENTS;
    default: return OS_FM_CATEGORY_ALL;
    }
}

static inline int os_fm_contains_ci(const char *text, const char *query) {
    if (!query || !query[0]) return 1;
    if (!text) return 0;
    uint32_t query_length = os_fm_strlen(query);
    uint32_t text_length = os_fm_strlen(text);
    if (!query_length) return 1;
    if (query_length > text_length) return 0;
    for (uint32_t start = 0; start + query_length <= text_length; ++start) {
        uint32_t i = 0;
        for (; i < query_length; ++i) {
            if (!os_fm_char_equal_ci((unsigned char)text[start + i],
                                     (unsigned char)query[i])) break;
        }
        if (i == query_length) return 1;
    }
    return 0;
}

/* Case-insensitive substring match shared by the modern field and the
 * legacy refresh (which already filtered, so this is idempotent). */
static inline int os_fm_item_matches(const os_fm_modern_view_t *view,
                                     const os_fm_item_t *item) {
    if (!view || !item) return 0;
    if (view->category != OS_FM_CATEGORY_ALL) {
        if (item->flags & OS_FM_ITEM_FLAG_DIRECTORY) return 0;
        if (os_fm_category_for_kind(item->kind) != view->category) return 0;
    }
    const char *query = view->search_query ? view->search_query : "";
    return os_fm_contains_ci(item->name, query);
}

/* Filters by category and the active search query while preserving the
 * order and source indices supplied by the application. */
static inline uint32_t os_fm_items_build(const os_fm_modern_view_t *view,
                                         os_fm_item_t *out,
                                         uint32_t capacity) {
    if (!view) return 0;
    uint32_t count = 0;
    for (uint32_t i = 0; i < view->item_count; ++i) {
        if (i >= OS_FM_MAX_ENTRIES) break;
        os_fm_item_t item = view->items[i];
        item.kind = os_fm_kind_for_name(
            item.name, (item.flags & OS_FM_ITEM_FLAG_DIRECTORY) != 0);
        if (!os_fm_item_matches(view, &item)) continue;
        if (out && count < capacity) out[count] = item;
        ++count;
    }
    return count;
}

/* ---------------------------------------------------------------- layout */

typedef struct {
    int32_t width, height;
    int32_t top_h;
    int32_t sidebar_x, sidebar_y, sidebar_w, sidebar_h;
    int32_t content_x, content_y, content_w, content_h;
    int32_t search_x, search_y, search_w, search_h;
    int32_t header_y, header_h;
    int32_t back_x, forward_x, up_x, nav_button_size;
    int32_t location_x, location_y, location_w, location_h;
    int32_t toolbar_y, toolbar_h;
    int32_t sort_x, view_x, hidden_x, refresh_x, tool_size;
    int32_t new_folder_x, new_folder_w, overflow_x;
    int32_t list_x, list_y, list_w, list_h;
    int32_t footer_y, footer_h;
    int32_t item_h, grid_cols, grid_gap, grid_h;
    int32_t place_y[OS_FM_PLACE_COUNT];
    int32_t place_h;
    int32_t group1_y, group2_y;
    int32_t nav_content_h, nav_scroll_max;
    int32_t storage_card_y, storage_card_h;
    int show_nav_groups, show_storage_card, compact_nav;
} os_fm_layout_t;

static inline int32_t os_fm_clamp_i32(int32_t value, int32_t low, int32_t high) {
    if (value < low) return low;
    if (value > high) return high;
    return value;
}

static inline void os_fm_layout(const os_fm_modern_view_t *view,
                                os_fm_layout_t *layout) {
    if (!layout) return;
    for (uint32_t i = 0; i < sizeof(*layout); ++i) ((uint8_t *)layout)[i] = 0;
    if (!view) return;
    int32_t width = view->width ? (int32_t)view->width : 960;
    int32_t height = view->height ? (int32_t)view->height : 620;
    layout->width = width;
    layout->height = height;
    layout->top_h = 64;
    layout->sidebar_x = 16;
    layout->sidebar_y = 72;
    layout->sidebar_w = os_fm_clamp_i32(width * 26 / 100, 200, 268);
    layout->sidebar_h = height - 72 - 8;
    layout->content_x = layout->sidebar_x + layout->sidebar_w + 12;
    layout->content_x = os_fm_clamp_i32(layout->content_x, 0, width);
    layout->content_y = 72;
    layout->content_w = width - layout->content_x - 16;
    if (layout->content_w < 0) layout->content_w = 0;
    layout->content_h = height - 72 - 8;
    layout->search_w = width >= 760 ? 300 : 200;
    layout->search_x = width - 16 - layout->search_w;
    layout->search_y = 14;
    layout->search_h = 36;
    layout->header_y = layout->content_y;
    layout->header_h = 48;
    layout->nav_button_size = 36;
    layout->back_x = layout->content_x;
    layout->forward_x = layout->back_x + 40;
    layout->up_x = layout->back_x + 80;
    layout->location_x = layout->content_x + 126;
    layout->location_y = layout->header_y + 4;
    layout->location_w = layout->content_w - 126;
    if (layout->location_w < 0) layout->location_w = 0;
    layout->location_h = 40;
    layout->toolbar_y = layout->header_y + layout->header_h;
    layout->toolbar_h = 44;
    layout->tool_size = 36;
    layout->sort_x = layout->content_x;
    layout->view_x = layout->sort_x + 40;
    layout->hidden_x = layout->sort_x + 80;
    layout->refresh_x = layout->sort_x + 120;
    layout->overflow_x = layout->content_x + layout->content_w - 36;
    layout->new_folder_w = 126;
    layout->new_folder_x = layout->overflow_x - 4 - layout->new_folder_w;
    layout->list_x = layout->content_x;
    layout->list_y = layout->toolbar_y + layout->toolbar_h + 4;
    layout->list_w = layout->content_w;
    layout->footer_h = 22;
    layout->footer_y = layout->content_y + layout->content_h - layout->footer_h;
    layout->list_h = layout->footer_y - 4 - layout->list_y;
    if (layout->list_h < 0) layout->list_h = 0;
    layout->item_h = 56;
    layout->grid_h = 116;
    layout->grid_gap = 12;
    layout->grid_cols = layout->content_w >= 600 ? 4
                      : layout->content_w >= 430 ? 3 : 2;
    layout->compact_nav = layout->sidebar_h < 430;
    layout->place_h = layout->compact_nav ? 38 : 46;
    layout->show_nav_groups = !layout->compact_nav;
    layout->show_storage_card = 0;
    int32_t y = layout->sidebar_y + 8;
    if (layout->show_nav_groups) {
        layout->group1_y = y;
        y += 22;
    } else {
        layout->group1_y = -1;
        y += 2;
    }
    for (uint32_t place = 0; place < 6U; ++place) {
        layout->place_y[place] = y;
        y += layout->place_h;
    }
    if (layout->show_nav_groups) {
        layout->group2_y = y + 2;
        y += 24;
    } else {
        layout->group2_y = -1;
        y += 6;
    }
    for (uint32_t place = 6U; place < OS_FM_PLACE_COUNT; ++place) {
        layout->place_y[place] = y;
        y += layout->place_h;
    }
    layout->nav_content_h = y - layout->sidebar_y + 8;
    layout->nav_scroll_max = layout->nav_content_h > layout->sidebar_h
        ? layout->nav_content_h - layout->sidebar_h : 0;
    /* Only reserve the bottom card when it does not cover the Trash row. */
    if (layout->sidebar_h >= 500 && view->storage_known &&
        layout->sidebar_y + layout->sidebar_h - 64 >= y) {
        layout->show_storage_card = 1;
        layout->storage_card_h = 56;
        layout->storage_card_y = layout->sidebar_y + layout->sidebar_h - 64;
    }
}

static inline uint32_t os_fm_item_count(const os_fm_modern_view_t *view) {
    return os_fm_items_build(view, 0, 0);
}

static inline uint32_t os_fm_scroll_max(const os_fm_modern_view_t *view) {
    os_fm_layout_t layout;
    os_fm_layout(view, &layout);
    uint32_t count = os_fm_item_count(view);
    uint32_t items_height;
    if (!count) return 0;
    if (view->grid_view) {
        uint32_t rows = (count + (uint32_t)layout.grid_cols - 1U) /
                        (uint32_t)layout.grid_cols;
        items_height = rows * (uint32_t)(layout.grid_h + layout.grid_gap) -
                       (uint32_t)layout.grid_gap;
    } else {
        items_height = count * (uint32_t)layout.item_h;
    }
    uint32_t wanted = 6U + items_height;
    return wanted > (uint32_t)layout.list_h
        ? wanted - (uint32_t)layout.list_h : 0;
}

static inline uint32_t os_fm_nav_scroll_max(const os_fm_modern_view_t *view) {
    os_fm_layout_t layout;
    os_fm_layout(view, &layout);
    return (uint32_t)layout.nav_scroll_max;
}

static inline uint32_t os_fm_scroll_for_focus(const os_fm_modern_view_t *view,
                                              uint32_t scroll) {
    if (!view) return scroll;
    os_fm_layout_t layout;
    os_fm_layout(view, &layout);
    os_fm_item_t items[OS_FM_MAX_ENTRIES];
    uint32_t count = os_fm_items_build(view, items, OS_FM_MAX_ENTRIES);
    uint32_t maximum = os_fm_scroll_max(view);
    if (!count) return 0;
    if (scroll > maximum) scroll = maximum;
    int32_t found = -1;
    for (uint32_t i = 0; i < count && i < OS_FM_MAX_ENTRIES; ++i) {
        if ((int32_t)items[i].source_index == view->focus) {
            found = (int32_t)i;
            break;
        }
    }
    if (found < 0) return scroll;
    int32_t row, y0, y1;
    if (view->grid_view) {
        row = found / layout.grid_cols;
        y0 = 6 + row * (layout.grid_h + layout.grid_gap);
        y1 = y0 + layout.grid_h;
    } else {
        y0 = 6 + found * layout.item_h;
        y1 = y0 + layout.item_h;
    }
    if (y0 < (int32_t)scroll) scroll = (uint32_t)y0;
    else if (y1 > (int32_t)scroll + layout.list_h)
        scroll = (uint32_t)(y1 - layout.list_h);
    if (scroll > maximum) scroll = maximum;
    return scroll;
}

/* Where a drag would land.  A directory card/row targets that folder, any
 * other point in the file list (including a file card) targets the current
 * folder, and an enabled non-trash sidebar place targets that place. */
typedef enum {
    OS_FM_DROP_NONE = 0,
    OS_FM_DROP_CURRENT,
    OS_FM_DROP_FOLDER,
    OS_FM_DROP_PLACE,
} os_fm_drop_kind_t;

typedef struct {
    uint8_t kind;
    int32_t source_index;
    uint32_t place;
} os_fm_drop_target_t;

static inline void os_fm_drop_target_at(const os_fm_modern_view_t *view,
                                        int32_t x, int32_t y,
                                        os_fm_drop_target_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->source_index = -1;
    out->place = OS_FM_PLACE_COUNT;
    if (!view || x < 0 || y < 0 || x >= (int32_t)view->width ||
        y >= (int32_t)view->height) return;
    os_fm_layout_t layout;
    os_fm_layout(view, &layout);
    if (x >= layout.sidebar_x && x < layout.sidebar_x + layout.sidebar_w &&
        y >= layout.sidebar_y && y < layout.sidebar_y + layout.sidebar_h) {
        int32_t nav_scroll = (int32_t)view->nav_scroll;
        if (nav_scroll > layout.nav_scroll_max)
            nav_scroll = layout.nav_scroll_max;
        if (nav_scroll < 0) nav_scroll = 0;
        for (uint32_t place = 0; place < OS_FM_PLACE_COUNT; ++place) {
            int32_t top = layout.place_y[place] - nav_scroll;
            if (y < top || y >= top + layout.place_h) continue;
            if (os_fm_place_disabled(view, place) ||
                place == OS_FM_PLACE_TRASH) return;
            out->kind = OS_FM_DROP_PLACE;
            out->place = place;
            return;
        }
        return;
    }
    if (y >= layout.header_y && y < layout.header_y + layout.header_h) {
        if (x >= layout.location_x &&
            x < layout.location_x + layout.location_w &&
            y >= layout.location_y &&
            y < layout.location_y + layout.location_h) {
            out->kind = OS_FM_DROP_CURRENT;
        }
        return;
    }
    if (y >= layout.toolbar_y && y < layout.toolbar_y + layout.toolbar_h)
        return;
    if (x >= layout.list_x && x < layout.list_x + layout.list_w &&
        y >= layout.list_y && y < layout.list_y + layout.list_h) {
        int32_t scroll = (int32_t)view->scroll;
        if (scroll < 0) scroll = 0;
        os_fm_item_t items[OS_FM_MAX_ENTRIES];
        uint32_t count = os_fm_items_build(view, items, OS_FM_MAX_ENTRIES);
        if (count > OS_FM_MAX_ENTRIES) count = OS_FM_MAX_ENTRIES;
        int32_t top = layout.list_y + 6 - scroll;
        for (uint32_t i = 0; i < count; ++i) {
            int32_t item_x = layout.list_x, item_y, item_w = layout.list_w, item_h;
            if (view->grid_view) {
                uint32_t col = i % (uint32_t)layout.grid_cols;
                uint32_t row = i / (uint32_t)layout.grid_cols;
                int32_t cell_w = (layout.list_w -
                    (layout.grid_cols - 1) * layout.grid_gap) /
                    layout.grid_cols;
                item_x = layout.list_x + (int32_t)col *
                         (cell_w + layout.grid_gap);
                item_y = top + (int32_t)row *
                         (layout.grid_h + layout.grid_gap);
                item_w = cell_w;
                item_h = layout.grid_h;
            } else {
                item_y = top + (int32_t)i * layout.item_h;
                item_h = layout.item_h;
            }
            if (y < item_y || y >= item_y + item_h) continue;
            if (x < item_x || x >= item_x + item_w) continue;
            if (view->category != OS_FM_CATEGORY_ALL &&
                !(items[i].flags & OS_FM_ITEM_FLAG_DIRECTORY)) break;
            if (items[i].flags & OS_FM_ITEM_FLAG_DIRECTORY) {
                out->kind = OS_FM_DROP_FOLDER;
                out->source_index = (int32_t)items[i].source_index;
            } else {
                out->kind = OS_FM_DROP_CURRENT;
            }
            return;
        }
        out->kind = OS_FM_DROP_CURRENT;
    }
}

static inline uint32_t os_fm_storage_used_percent(uint64_t total,
                                                  uint64_t available) {
    if (!total || available > total) return 0;
    uint64_t used = total - available;
    return (uint32_t)((used * 100U) / total);
}

static inline int os_fm_search_text_present(const os_fm_modern_view_t *view) {
    if (!view) return 0;
    if (view->search_active && view->search_edit && view->search_edit[0])
        return 1;
    return view->search_query && view->search_query[0];
}

/* "Internal storage / Documents"-style location text for the header field. */
static inline void os_fm_location_label(const os_fm_modern_view_t *view,
                                        char *buffer, uint32_t capacity) {
    if (!buffer || !capacity) return;
    buffer[0] = '\0';
    if (!view) return;
    const char *path = view->path ? view->path : "";
    const char *home = view->home_path ? view->home_path : "/data/home";
    char volume[32];
    const char *remainder = "";
    if (!strncmp(path, "/data/home", 10U)) {
        snprintf(volume, sizeof(volume), "Internal storage");
        remainder = path + 10;
    } else if (!strncmp(path, "/data", 5U) &&
               (path[5] == '\0' || path[5] == '/')) {
        snprintf(volume, sizeof(volume), "Internal storage");
        remainder = path + 5;
    } else if (!strncmp(path, "/ext/home", 9U)) {
        snprintf(volume, sizeof(volume), "External storage");
        remainder = path + 9;
    } else if (!strncmp(path, "/ext", 4U) &&
               (path[4] == '\0' || path[4] == '/')) {
        snprintf(volume, sizeof(volume), "External storage");
        remainder = path + 4;
    } else {
        snprintf(buffer, (size_t)capacity, "%s", path[0] ? path : "Files");
        return;
    }
    while (*remainder == '/') ++remainder;
    if (!strncmp(home, "/data/home/.os-trash", 20U) ||
        !strncmp(path, "/data/home/.os-trash", 20U) ||
        !strncmp(path, "/ext/home/.os-trash", 19U)) {
        snprintf(buffer, (size_t)capacity, "Trash");
        return;
    }
    if (view->category != OS_FM_CATEGORY_ALL && view->path &&
        !strcmp(view->path, home)) {
        snprintf(buffer, (size_t)capacity, "%s / %s", volume,
                 os_fm_category_label(view->category));
        return;
    }
    if (!remainder[0]) {
        snprintf(buffer, (size_t)capacity, "%s", volume);
        return;
    }
    snprintf(buffer, (size_t)capacity, "%s / %s", volume, remainder);
}

/* --------------------------------------------------------------- pointer */

static inline os_fm_command_t os_fm_pointer(const os_fm_modern_view_t *view,
                                            int32_t x, int32_t y,
                                            int button, int32_t *argument) {
    if (argument) *argument = 0;
    if (!view || x < 0 || y < 0 || x >= (int32_t)view->width ||
        y >= (int32_t)view->height)
        return OS_FM_CMD_NONE;
    os_fm_layout_t layout;
    os_fm_layout(view, &layout);
    if (button != 2 &&
        x >= layout.search_x && x < layout.search_x + layout.search_w &&
        y >= layout.search_y && y < layout.search_y + layout.search_h) {
        if (os_fm_search_text_present(view) &&
            x >= layout.search_x + layout.search_w - 40)
            return OS_FM_CMD_SEARCH_CLEAR;
        return OS_FM_CMD_SEARCH_FOCUS;
    }
    if (x >= layout.sidebar_x && x < layout.sidebar_x + layout.sidebar_w &&
        y >= layout.sidebar_y && y < layout.sidebar_y + layout.sidebar_h) {
        int32_t nav_scroll = (int32_t)view->nav_scroll;
        if (nav_scroll > layout.nav_scroll_max)
            nav_scroll = layout.nav_scroll_max;
        if (nav_scroll < 0) nav_scroll = 0;
        for (uint32_t place = 0; place < OS_FM_PLACE_COUNT; ++place) {
            int32_t top = layout.place_y[place] - nav_scroll;
            if (y >= top && y < top + layout.place_h) {
                if (os_fm_place_disabled(view, place))
                    return OS_FM_CMD_NONE;
                if (argument) *argument = (int32_t)place;
                return button == 2 ? OS_FM_CMD_SIDEBAR_MENU
                                   : OS_FM_CMD_PLACE;
            }
        }
        return OS_FM_CMD_NONE;
    }
    if (button != 2 &&
        y >= layout.header_y && y < layout.header_y + layout.header_h) {
        if (x >= layout.back_x &&
            x < layout.back_x + layout.nav_button_size)
            return OS_FM_CMD_NAV_BACK;
        if (x >= layout.forward_x &&
            x < layout.forward_x + layout.nav_button_size)
            return OS_FM_CMD_NAV_FORWARD;
        if (x >= layout.up_x && x < layout.up_x + layout.nav_button_size)
            return OS_FM_CMD_NAV_UP;
        if (x >= layout.location_x &&
            x < layout.location_x + layout.location_w &&
            y >= layout.location_y &&
            y < layout.location_y + layout.location_h)
            return OS_FM_CMD_LOCATION_EDIT;
        return OS_FM_CMD_NONE;
    }
    if (button != 2 &&
        y >= layout.toolbar_y && y < layout.toolbar_y + layout.toolbar_h) {
        if (x >= layout.sort_x && x < layout.sort_x + layout.tool_size)
            return OS_FM_CMD_SORT;
        if (x >= layout.view_x && x < layout.view_x + layout.tool_size)
            return OS_FM_CMD_VIEW_TOGGLE;
        if (x >= layout.hidden_x && x < layout.hidden_x + layout.tool_size)
            return OS_FM_CMD_HIDDEN_TOGGLE;
        if (x >= layout.refresh_x &&
            x < layout.refresh_x + layout.tool_size)
            return OS_FM_CMD_REFRESH;
        if (x >= layout.new_folder_x &&
            x < layout.new_folder_x + layout.new_folder_w)
            return OS_FM_CMD_NEW_FOLDER;
        if (x >= layout.overflow_x &&
            x < layout.overflow_x + layout.tool_size) {
            if (argument) *argument = -2;
            return OS_FM_CMD_MENU;
        }
        return OS_FM_CMD_NONE;
    }
    if (x >= layout.list_x && x < layout.list_x + layout.list_w &&
        y >= layout.list_y && y < layout.list_y + layout.list_h) {
        int32_t scroll = (int32_t)view->scroll;
        uint32_t maximum = os_fm_scroll_max(view);
        if (scroll < 0) scroll = 0;
        if ((uint32_t)scroll > maximum) scroll = (int32_t)maximum;
        os_fm_item_t items[OS_FM_MAX_ENTRIES];
        uint32_t count = os_fm_items_build(view, items, OS_FM_MAX_ENTRIES);
        if (count > OS_FM_MAX_ENTRIES) count = OS_FM_MAX_ENTRIES;
        int32_t top = layout.list_y + 6 - scroll;
        for (uint32_t i = 0; i < count; ++i) {
            int32_t item_x, item_y, item_w, item_h;
            if (view->grid_view) {
                uint32_t col = i % (uint32_t)layout.grid_cols;
                uint32_t row = i / (uint32_t)layout.grid_cols;
                int32_t cell_w = (layout.list_w -
                    (layout.grid_cols - 1) * layout.grid_gap) /
                    layout.grid_cols;
                item_x = layout.list_x + (int32_t)col *
                         (cell_w + layout.grid_gap);
                item_y = top + (int32_t)row *
                         (layout.grid_h + layout.grid_gap);
                item_w = cell_w;
                item_h = layout.grid_h;
            } else {
                item_x = layout.list_x;
                item_y = top + (int32_t)i * layout.item_h;
                item_w = layout.list_w;
                item_h = layout.item_h;
            }
            if (y < item_y || y >= item_y + item_h) continue;
            if (x < item_x || x >= item_x + item_w) {
                continue;
            }
            if (argument) *argument = (int32_t)items[i].source_index;
            return button == 2 ? OS_FM_CMD_ITEM_MENU : OS_FM_CMD_ITEM_PRESS;
        }
        if (button == 2) {
            if (argument) *argument = -1;
            return OS_FM_CMD_MENU;
        }
        return OS_FM_CMD_CLEAR_SELECTION;
    }
    return OS_FM_CMD_NONE;
}

/* -------------------------------------------------------------- keyboard */

/* Maps the File Manager navigation keys to the same commands the pointer
 * path uses.  Shortcut chords that the legacy handler already implements
 * (view switch, sort, hidden, clipboard, properties) return NONE and fall
 * through unchanged. */
static inline os_fm_command_t os_fm_key(const os_fm_modern_view_t *view,
                                        uint32_t key, int ctrl, int shift,
                                        int alt, int32_t *argument) {
    (void)shift;
    if (argument) *argument = 0;
    if (!view) return OS_FM_CMD_NONE;
    os_fm_layout_t layout;
    os_fm_layout(view, &layout);
    os_fm_item_t items[OS_FM_MAX_ENTRIES];
    uint32_t count = os_fm_items_build(view, items, OS_FM_MAX_ENTRIES);
    if (count > OS_FM_MAX_ENTRIES) count = OS_FM_MAX_ENTRIES;
    int32_t found = -1;
    for (uint32_t i = 0; i < count; ++i) {
        if ((int32_t)items[i].source_index == view->focus) {
            found = (int32_t)i;
            break;
        }
    }
    if (!ctrl && !alt && (key == 103U || key == 108U || key == 105U ||
                          key == 106U)) {
        if (!count) return OS_FM_CMD_NONE;
        if (!view->grid_view && (key == 105U || key == 106U))
            return OS_FM_CMD_NONE;
        int32_t target = found;
        int32_t step = 1;
        if (view->grid_view) {
            if (key == 103U || key == 108U) step = layout.grid_cols;
            if (key == 103U || key == 105U) step = -step;
        } else if (key == 103U) {
            step = -1;
        }
        if (target < 0)
            target = (key == 103U || key == 105U) ? (int32_t)count - 1 : 0;
        else
            target += step;
        if (target < 0) target = 0;
        if (target >= (int32_t)count) target = (int32_t)count - 1;
        if (argument) *argument = (int32_t)items[target].source_index;
        return OS_FM_CMD_FOCUS_ITEM;
    }
    if (!ctrl && !alt && (key == 102U || key == 107U)) {
        if (!count) return OS_FM_CMD_NONE;
        int32_t target = key == 102U ? 0 : (int32_t)count - 1;
        if (argument) *argument = (int32_t)items[target].source_index;
        return OS_FM_CMD_FOCUS_ITEM;
    }
    if (!ctrl && !alt && key == 28U) {
        if (found < 0) return OS_FM_CMD_NONE;
        if (argument) *argument = (int32_t)items[found].source_index;
        return OS_FM_CMD_OPEN_FOCUS;
    }
    if (!ctrl && !alt && key == 50U) {
        if (argument) *argument = -2;
        return OS_FM_CMD_MENU;
    }
    if (!ctrl && !alt && key == 60U) return OS_FM_CMD_RENAME;
    if (!ctrl && !alt && key == 111U) return OS_FM_CMD_DELETE;
    if (!ctrl && !alt && key == 1U) return OS_FM_CMD_ESCAPE;
    if (!ctrl && !alt && key == 14U) return OS_FM_CMD_NAV_UP;
    if (ctrl && !alt && key == 30U) return OS_FM_CMD_SELECT_ALL;
    if (ctrl && !alt && key == 33U) return OS_FM_CMD_SEARCH_FOCUS;
    if ((ctrl && !alt && key == 38U) || (alt && !ctrl && key == 32U))
        return OS_FM_CMD_LOCATION_EDIT;
    if (alt && !ctrl && key == 33U) {
        if (argument) *argument = OS_FM_PLACE_RECENTS;
        return OS_FM_CMD_PLACE;
    }
    if (alt && !ctrl && key == 105U) return OS_FM_CMD_NAV_BACK;
    if (alt && !ctrl && key == 106U) return OS_FM_CMD_NAV_FORWARD;
    return OS_FM_CMD_NONE;
}

/* --------------------------------------------------------------- drawing */

static inline void os_fm_draw_text(os_fluent2_canvas_t *canvas,
                                   const char *text, int32_t x, int32_t y,
                                   uint32_t scale, uint32_t color,
                                   int32_t max_width) {
    if (!canvas || !canvas->pixels || !text || !scale) return;
    int32_t limit = max_width > 0 ? x + max_width : (int32_t)canvas->width;
    if (limit > (int32_t)canvas->width) limit = (int32_t)canvas->width;
    if (x >= limit) return;
    int32_t pen = x;
    const unsigned char *cursor = (const unsigned char *)text;
    while (*cursor && pen < limit) {
        const os_shell_glyph_t *glyph =
            os_shell_font_glyph(*cursor++);
        int32_t glyph_x = pen + (int32_t)glyph->left * (int32_t)scale;
        for (uint32_t row = 0; row < OS_SHELL_FONT_HEIGHT; ++row) {
            for (uint32_t col = 0; col < glyph->width; ++col) {
                uint32_t sample = row * glyph->width + col;
                uint8_t packed = os_shell_glyph_coverage[
                    glyph->offset + sample / 2U];
                uint32_t coverage =
                    ((packed >> ((sample & 1U) * 4U)) & 15U) * 17U;
                if (!coverage) continue;
                for (uint32_t sy = 0; sy < scale; ++sy) {
                    int32_t py = y + (int32_t)(row * scale + sy);
                    if (py < 0 || py >= (int32_t)canvas->height) continue;
                    for (uint32_t sx = 0; sx < scale; ++sx) {
                        int32_t px = glyph_x + (int32_t)(col * scale + sx);
                        if (px < 0 || px >= limit) continue;
                        os_fluent2_blend_pixel(canvas, px, py, color,
                                               coverage);
                    }
                }
            }
        }
        pen += (int32_t)glyph->advance * (int32_t)scale;
    }
}

static inline void os_fm_draw_text_centered(os_fluent2_canvas_t *canvas,
                                            const char *text, int32_t cx,
                                            int32_t y, uint32_t scale,
                                            uint32_t color,
                                            int32_t max_width) {
    if (!text) return;
    uint32_t width = os_fm_text_width(text, scale);
    int32_t x = cx - (int32_t)(width / 2U);
    if (max_width > 0 && x + (int32_t)width > cx + max_width / 2)
        x = cx + max_width / 2 - (int32_t)width;
    if (max_width > 0 && x < cx - max_width / 2)
        x = cx - max_width / 2;
    os_fm_draw_text(canvas, text, x, y, scale, color, max_width);
}

static inline void os_fm_draw_icon_tile(os_fluent2_canvas_t *canvas,
                                        int32_t x, int32_t y, int32_t size,
                                        uint32_t color) {
    os_fluent2_fill_round_rect(canvas, x, y, (uint32_t)size,
                               (uint32_t)size, (uint32_t)(size / 4), color);
}

/* Shared Android-style glyphs, drawn white on a coloured tile. */
static inline void os_fm_draw_glyph(os_fluent2_canvas_t *canvas, uint32_t kind,
                                    int32_t cx, int32_t cy, int32_t g,
                                    uint32_t color) {
    int32_t t = g >= 7 ? 2 : 1;
    switch (kind) {
    case OS_FM_KIND_FOLDER:
        os_fluent2_fill_rect(canvas, cx - g, cy - g / 2, (uint32_t)g,
                             (uint32_t)(g / 2), color);
        os_fluent2_fill_rect(canvas, cx - g, cy - g / 3, (uint32_t)(2 * g),
                             (uint32_t)(g + g / 3), color);
        break;
    case OS_FM_KIND_IMAGE:
        os_fluent2_stroke_round_rect(canvas, cx - g, cy - (g * 3) / 4,
            (uint32_t)(2 * g), (uint32_t)((g * 3) / 2), 3, (uint32_t)t,
            color);
        os_fluent2_fill_circle(canvas, cx + g / 2, cy - g / 3, 2, color);
        os_fluent2_draw_line(canvas, cx - g + 2, cy + g / 2, cx - g / 4,
                             cy, t, color);
        os_fluent2_draw_line(canvas, cx - g / 4, cy, cx + g / 2, cy + g / 2,
                             t, color);
        break;
    case OS_FM_KIND_VIDEO:
        os_fluent2_stroke_round_rect(canvas, cx - g, cy - (g * 3) / 4,
            (uint32_t)(2 * g), (uint32_t)((g * 3) / 2), 3, (uint32_t)t,
            color);
        for (int32_t i = 0; i < g / 2 + 1; ++i)
            os_fluent2_fill_rect(canvas, cx - g / 4 + i, cy - g / 2 + i,
                1U, (uint32_t)(g - 2 * i), color);
        break;
    case OS_FM_KIND_AUDIO:
        os_fluent2_fill_circle(canvas, cx - g / 2, cy + g / 2, (uint32_t)(g / 2),
                               color);
        os_fluent2_fill_rect(canvas, cx, cy - g, (uint32_t)(t + 1),
                             (uint32_t)(g + g / 2), color);
        os_fluent2_fill_rect(canvas, cx, cy - g, (uint32_t)(g), (uint32_t)(t + 1),
                             color);
        break;
    case OS_FM_KIND_DOCUMENT:
        os_fluent2_stroke_round_rect(canvas, cx - g / 2, cy - g,
            (uint32_t)g, (uint32_t)(2 * g), 2, (uint32_t)t, color);
        for (int32_t i = 0; i < 3; ++i)
            os_fluent2_draw_line(canvas, cx - g / 2 + 2, cy - g / 2 + i * g / 2,
                cx + g / 2 - 2, cy - g / 2 + i * g / 2, t, color);
        break;
    case OS_FM_KIND_ARCHIVE:
        os_fluent2_stroke_round_rect(canvas, cx - g, cy - g,
            (uint32_t)(2 * g), (uint32_t)(2 * g), 2, (uint32_t)t, color);
        os_fluent2_draw_line(canvas, cx, cy - g, cx, cy + g, t, color);
        for (int32_t i = -g + 2; i < g; i += 4)
            os_fluent2_draw_line(canvas, cx - 1, cy + i, cx + 1, cy + i, t,
                                 color);
        break;
    default:
        os_fluent2_stroke_round_rect(canvas, cx - g * 3 / 4, cy - g,
            (uint32_t)((g * 3) / 2), (uint32_t)(2 * g), 2, (uint32_t)t,
            color);
        os_fluent2_draw_line(canvas, cx - g / 3, cy - g / 3, cx + g / 3,
                             cy - g / 3, t, color);
        break;
    }
}

static inline void os_fm_draw_place_glyph(os_fluent2_canvas_t *canvas,
                                          uint32_t place, int32_t cx,
                                          int32_t cy, int32_t g,
                                          uint32_t color) {
    int32_t t = g >= 7 ? 2 : 1;
    switch (place) {
    case OS_FM_PLACE_RECENTS:
        os_fluent2_stroke_round_rect(canvas, cx - g, cy - g, (uint32_t)(2 * g),
            (uint32_t)(2 * g), (uint32_t)g, (uint32_t)t, color);
        os_fluent2_draw_line(canvas, cx, cy, cx, cy - g / 2, t, color);
        os_fluent2_draw_line(canvas, cx, cy, cx + g / 2, cy + g / 4, t, color);
        break;
    case OS_FM_PLACE_IMAGES:
        os_fm_draw_glyph(canvas, OS_FM_KIND_IMAGE, cx, cy, g, color);
        break;
    case OS_FM_PLACE_VIDEOS:
        os_fm_draw_glyph(canvas, OS_FM_KIND_VIDEO, cx, cy, g, color);
        break;
    case OS_FM_PLACE_AUDIO:
        os_fm_draw_glyph(canvas, OS_FM_KIND_AUDIO, cx, cy, g, color);
        break;
    case OS_FM_PLACE_DOCUMENTS:
        os_fm_draw_glyph(canvas, OS_FM_KIND_DOCUMENT, cx, cy, g, color);
        break;
    case OS_FM_PLACE_DOWNLOADS:
        os_fluent2_draw_line(canvas, cx, cy - g, cx, cy + g / 3, t, color);
        os_fluent2_draw_line(canvas, cx, cy + g / 3, cx - g / 2, cy - g / 4,
                             t, color);
        os_fluent2_draw_line(canvas, cx, cy + g / 3, cx + g / 2, cy - g / 4,
                             t, color);
        os_fluent2_draw_line(canvas, cx - g, cy + g, cx + g, cy + g, t, color);
        break;
    case OS_FM_PLACE_STORAGE:
    case OS_FM_PLACE_EXTERNAL:
        os_fluent2_stroke_round_rect(canvas, cx - g, cy - g, (uint32_t)(2 * g),
            (uint32_t)(g + g / 2), 2, (uint32_t)t, color);
        os_fluent2_stroke_round_rect(canvas, cx - g, cy + g / 2, (uint32_t)(2 * g),
            (uint32_t)(g / 2), 2, (uint32_t)t, color);
        os_fluent2_fill_circle(canvas, cx + g / 2, cy - g / 2, 2, color);
        break;
    case OS_FM_PLACE_TRASH:
        os_fluent2_draw_line(canvas, cx - g, cy - g * 3 / 4, cx + g,
                             cy - g * 3 / 4, t, color);
        os_fluent2_draw_line(canvas, cx - g / 2, cy - g, cx + g / 2, cy - g,
                             t, color);
        os_fluent2_stroke_round_rect(canvas, cx - g * 3 / 4, cy - g * 3 / 4,
            (uint32_t)((g * 3) / 2), (uint32_t)(g + g * 3 / 4), 2,
            (uint32_t)t, color);
        os_fluent2_draw_line(canvas, cx - g / 3, cy - g / 4, cx - g / 3,
                             cy + g / 2, t, color);
        os_fluent2_draw_line(canvas, cx + g / 3, cy - g / 4, cx + g / 3,
                             cy + g / 2, t, color);
        break;
    default:
        break;
    }
}

/* Search field, clear, navigation, toolbar, selection and empty-state
 * glyphs.  These are intentionally simple so they render in every theme. */
static inline void os_fm_draw_ui_glyph(os_fluent2_canvas_t *canvas,
                                       uint32_t glyph, int32_t cx, int32_t cy,
                                       int32_t g, uint32_t color) {
    int32_t t = 2;
    switch (glyph) {
    case 0: /* search */
        os_fluent2_stroke_round_rect(canvas, cx - g, cy - g, (uint32_t)(g + g / 2),
            (uint32_t)(g + g / 2), (uint32_t)((g + g / 2) / 2), (uint32_t)t,
            color);
        os_fluent2_draw_line(canvas, cx + g / 4, cy + g / 4, cx + g,
                             cy + g, t, color);
        break;
    case 1: /* clear */
        os_fluent2_draw_line(canvas, cx - g + 2, cy - g + 2, cx + g - 2,
                             cy + g - 2, t, color);
        os_fluent2_draw_line(canvas, cx + g - 2, cy - g + 2, cx - g + 2,
                             cy + g - 2, t, color);
        break;
    case 2: /* back */
        os_fluent2_draw_line(canvas, cx + g / 2, cy - g, cx - g / 2, cy, t,
                             color);
        os_fluent2_draw_line(canvas, cx - g / 2, cy, cx + g / 2, cy + g, t,
                             color);
        break;
    case 3: /* forward */
        os_fluent2_draw_line(canvas, cx - g / 2, cy - g, cx + g / 2, cy, t,
                             color);
        os_fluent2_draw_line(canvas, cx + g / 2, cy, cx - g / 2, cy + g, t,
                             color);
        break;
    case 4: /* up */
        os_fluent2_draw_line(canvas, cx, cy + g, cx, cy - g, t, color);
        os_fluent2_draw_line(canvas, cx, cy - g, cx - g * 3 / 4, cy - g / 4,
                             t, color);
        os_fluent2_draw_line(canvas, cx, cy - g, cx + g * 3 / 4, cy - g / 4,
                             t, color);
        break;
    case 5: /* sort */
        for (int32_t i = 0; i < 3; ++i)
            os_fluent2_draw_line(canvas, cx - g, cy - g + i * g, cx + g / 2,
                                 cy - g + i * g, t, color);
        os_fluent2_draw_line(canvas, cx + g, cy - g, cx + g, cy + g, t,
                             color);
        os_fluent2_draw_line(canvas, cx + g, cy + g, cx + g / 2, cy + g / 2,
                             t, color);
        break;
    case 6: /* list */
        for (int32_t i = 0; i < 3; ++i) {
            os_fluent2_fill_rect(canvas, cx - g, cy - g + i * g, 3, 2, color);
            os_fluent2_draw_line(canvas, cx - g + g / 2, cy - g + i * g + 1,
                                 cx + g, cy - g + i * g + 1, t, color);
        }
        break;
    case 7: /* grid */
        for (int32_t row = 0; row < 2; ++row)
            for (int32_t col = 0; col < 2; ++col)
                os_fluent2_fill_round_rect(canvas,
                    cx - g + col * (g + 2), cy - g + row * (g + 2),
                    (uint32_t)(g - 2), (uint32_t)(g - 2), 2, color);
        break;
    case 8: /* hidden/eye */
        os_fluent2_draw_line(canvas, cx - g, cy, cx, cy - g / 2, t, color);
        os_fluent2_draw_line(canvas, cx, cy - g / 2, cx + g, cy, t, color);
        os_fluent2_draw_line(canvas, cx - g, cy, cx, cy + g / 2, t, color);
        os_fluent2_draw_line(canvas, cx, cy + g / 2, cx + g, cy, t, color);
        os_fluent2_fill_circle(canvas, cx, cy, 3, color);
        break;
    case 9: /* refresh */
        os_fluent2_stroke_round_rect(canvas, cx - g, cy - g, (uint32_t)(2 * g),
            (uint32_t)(2 * g), (uint32_t)g, (uint32_t)t, color);
        os_fluent2_draw_line(canvas, cx + g, cy - g, cx + g / 2, cy - g, t,
                             color);
        os_fluent2_draw_line(canvas, cx + g, cy - g, cx + g, cy - g / 2, t,
                             color);
        break;
    case 10: /* plus */
        os_fluent2_draw_line(canvas, cx - g, cy, cx + g, cy, t, color);
        os_fluent2_draw_line(canvas, cx, cy - g, cx, cy + g, t, color);
        break;
    case 11: /* overflow */
        os_fluent2_fill_circle(canvas, cx, cy - g, 2, color);
        os_fluent2_fill_circle(canvas, cx, cy, 2, color);
        os_fluent2_fill_circle(canvas, cx, cy + g, 2, color);
        break;
    case 12: /* selection check */
        os_fluent2_draw_line(canvas, cx - g, cy, cx - g / 3, cy + g * 2 / 3,
                             2, color);
        os_fluent2_draw_line(canvas, cx - g / 3, cy + g * 2 / 3, cx + g,
                             cy - g * 2 / 3, 2, color);
        break;
    default:
        break;
    }
}

static inline uint32_t os_fm_kind_color(uint8_t kind) {
    switch (kind) {
    case OS_FM_KIND_FOLDER: return 0xfff2b01eU;
    case OS_FM_KIND_IMAGE: return 0xff34a853U;
    case OS_FM_KIND_VIDEO: return 0xffe8453cU;
    case OS_FM_KIND_AUDIO: return 0xffef7f1aU;
    case OS_FM_KIND_DOCUMENT: return 0xff1a73e8U;
    case OS_FM_KIND_ARCHIVE: return 0xff8e44adU;
    default: return 0xff5f6368U;
    }
}

static inline uint32_t os_fm_place_color(uint32_t place) {
    switch (place) {
    case OS_FM_PLACE_RECENTS: return 0xff1a73e8U;
    case OS_FM_PLACE_IMAGES: return 0xff34a853U;
    case OS_FM_PLACE_VIDEOS: return 0xffe8453cU;
    case OS_FM_PLACE_AUDIO: return 0xffef7f1aU;
    case OS_FM_PLACE_DOCUMENTS: return 0xff4285f4U;
    case OS_FM_PLACE_DOWNLOADS: return 0xff0f9d58U;
    case OS_FM_PLACE_STORAGE: return 0xff7b61ffU;
    case OS_FM_PLACE_EXTERNAL: return 0xff00a3a3U;
    case OS_FM_PLACE_TRASH: return 0xffd93025U;
    default: return 0xff5f6368U;
    }
}

/* --------------------------------------------------------------- renderer */

static inline void os_fm_format_size(uint64_t bytes, char *out,
                                     uint32_t capacity) {
    if (!out || !capacity) return;
    static const char *const units[] = {"B", "KB", "MB", "GB", "TB"};
    uint64_t unit = 1;
    uint32_t index = 0;
    while (index < 4U && bytes / unit >= 1024U) {
        unit *= 1024U;
        ++index;
    }
    if (!index)
        snprintf(out, (size_t)capacity, "%llu B", (unsigned long long)bytes);
    else
        snprintf(out, (size_t)capacity, "%llu.%llu %s",
                 (unsigned long long)(bytes / unit),
                 (unsigned long long)(((bytes % unit) * 10U) / unit),
                 units[index]);
}

/* Shared rounded surface for sidebar/selection/action-button looks. */
static inline void os_fm_draw_toolbar_button(os_fluent2_canvas_t *canvas,
                                             const os_fluent2_palette_t *palette,
                                             int32_t x, int32_t y, uint32_t glyph,
                                             int enabled) {
    os_fluent2_button(canvas, palette, x, y, 36, 36,
        enabled ? OS_FLUENT2_BUTTON_REST : OS_FLUENT2_BUTTON_DISABLED, 0);
    os_fm_draw_ui_glyph(canvas, glyph, x + 18, y + 18, 6,
        enabled ? palette->text_primary : palette->text_tertiary);
}

static inline void os_fm_modern_render(const os_fm_modern_view_t *view,
                                       uint32_t *pixels) {
    if (!view || !pixels || !view->width || !view->height) return;
    os_fluent2_canvas_t canvas = {
        .pixels = pixels,
        .width = view->width,
        .height = view->height,
    };
    os_fluent2_palette_t palette =
        os_fluent2_palette_accent(view->dark, view->accent_id);
    os_fm_layout_t layout;
    os_fm_layout(view, &layout);
    os_fm_item_t items[OS_FM_MAX_ENTRIES];
    uint32_t count = os_fm_items_build(view, items, OS_FM_MAX_ENTRIES);
    if (count > OS_FM_MAX_ENTRIES) count = OS_FM_MAX_ENTRIES;
    uint32_t selected_count = 0;
    for (uint32_t i = 0; i < count; ++i)
        if (items[i].flags & OS_FM_ITEM_FLAG_SELECTED) ++selected_count;
    int32_t scroll = (int32_t)view->scroll;
    uint32_t scroll_max = os_fm_scroll_max(view);
    if (scroll < 0) scroll = 0;
    if ((uint32_t)scroll > scroll_max) scroll = (int32_t)scroll_max;

    os_fluent2_fill_rect(&canvas, 0, 0, view->width, view->height,
                         palette.canvas);
    os_fluent2_fill_rect(&canvas, 0, 0, view->width, (uint32_t)layout.top_h,
                         palette.layer);
    os_fluent2_fill_rect(&canvas, 0, layout.top_h - 1,
                         view->width, 1U, palette.stroke_subtle);

    /* App icon, title and search field. */
    os_fm_draw_icon_tile(&canvas, 16, 14, 36, palette.brand);
    os_fm_draw_glyph(&canvas, OS_FM_KIND_FOLDER, 34, 32, 8, 0xffffffffU);
    os_fm_draw_text(&canvas, "Files", 64, 12, 2U, palette.text_primary, 220);
    os_fluent2_fill_round_rect(&canvas, layout.search_x, layout.search_y,
        (uint32_t)layout.search_w, (uint32_t)layout.search_h, 18,
        palette.card);
    os_fluent2_stroke_round_rect(&canvas, layout.search_x, layout.search_y,
        (uint32_t)layout.search_w, (uint32_t)layout.search_h, 18, 1U,
        palette.stroke);
    os_fm_draw_ui_glyph(&canvas, 0, layout.search_x + 20,
        layout.search_y + 18, 6, palette.text_tertiary);
    const char *search_text = "";
    int search_placeholder = 0;
    const char *search_hint = "Search in this folder";
    if (view->search_active) {
        search_text = view->search_edit ? view->search_edit : "";
    } else if (view->search_query && view->search_query[0]) {
        search_text = view->search_query;
    } else {
        search_text = search_hint;
        search_placeholder = 1;
    }
    os_fm_draw_text(&canvas, search_text, layout.search_x + 40,
        layout.search_y + 8, 1U,
        search_placeholder ? palette.text_tertiary : palette.text_primary,
        layout.search_w - 80);
    if (os_fm_search_text_present(view)) {
        os_fluent2_fill_circle(&canvas, layout.search_x + layout.search_w - 22,
            layout.search_y + 18, 12, palette.control_hover);
        os_fm_draw_ui_glyph(&canvas, 1, layout.search_x + layout.search_w - 22,
            layout.search_y + 18, 5, palette.text_secondary);
    }

    /* Android-style browse/storage rail. */
    os_fluent2_fill_round_rect(&canvas, layout.sidebar_x, layout.sidebar_y,
        (uint32_t)layout.sidebar_w, (uint32_t)layout.sidebar_h, 14,
        palette.layer);
    os_fluent2_stroke_round_rect(&canvas, layout.sidebar_x, layout.sidebar_y,
        (uint32_t)layout.sidebar_w, (uint32_t)layout.sidebar_h, 14, 1U,
        palette.stroke_subtle);
    int32_t nav_scroll = (int32_t)view->nav_scroll;
    if (nav_scroll > layout.nav_scroll_max) nav_scroll = layout.nav_scroll_max;
    if (nav_scroll < 0) nav_scroll = 0;
    if (layout.show_nav_groups) {
        os_fm_draw_text(&canvas, "Browse", layout.sidebar_x + 16,
            layout.group1_y, 1U, palette.text_tertiary,
            layout.sidebar_w - 32);
        os_fm_draw_text(&canvas, "Storage", layout.sidebar_x + 16,
            layout.group2_y, 1U, palette.text_tertiary,
            layout.sidebar_w - 32);
    }
    for (uint32_t place = 0; place < OS_FM_PLACE_COUNT; ++place) {
        int32_t top = layout.place_y[place] - nav_scroll;
        if (top < layout.sidebar_y + 4 ||
            top + layout.place_h > layout.sidebar_y + layout.sidebar_h)
            continue;
        int disabled = os_fm_place_disabled(view, place);
        int selected = (uint32_t)place == view->selected_place && !disabled;
        if (selected)
            os_fluent2_fill_round_rect(&canvas, layout.sidebar_x + 8, top + 2,
                (uint32_t)(layout.sidebar_w - 16),
                (uint32_t)(layout.place_h - 4), 9, palette.selected);
        if (view->drag_active && !disabled &&
            view->drop_place == (int32_t)place) {
            os_fluent2_fill_round_rect(&canvas, layout.sidebar_x + 8, top + 2,
                (uint32_t)(layout.sidebar_w - 16),
                (uint32_t)(layout.place_h - 4), 9, palette.control_hover);
            os_fluent2_stroke_round_rect(&canvas, layout.sidebar_x + 8, top + 2,
                (uint32_t)(layout.sidebar_w - 16),
                (uint32_t)(layout.place_h - 4), 9, 2U, palette.brand);
        }
        int32_t tile_x = layout.sidebar_x + 20;
        int32_t tile_y = top + (layout.place_h - 32) / 2;
        os_fm_draw_icon_tile(&canvas, tile_x, tile_y, 32,
            disabled ? palette.stroke : os_fm_place_color(place));
        os_fm_draw_place_glyph(&canvas, place, tile_x + 16, tile_y + 16, 7,
            disabled ? palette.text_tertiary : 0xffffffffU);
        os_fm_draw_text(&canvas, os_fm_place_label(place),
            layout.sidebar_x + 62, top + (layout.place_h - 20) / 2, 1U,
            disabled ? palette.text_tertiary
                     : selected ? palette.on_selected : palette.text_primary,
            layout.sidebar_w - 74);
    }
    if (layout.show_storage_card) {
        int32_t card_x = layout.sidebar_x + 10;
        int32_t card_y = layout.storage_card_y;
        int32_t card_w = layout.sidebar_w - 20;
        os_fluent2_fill_round_rect(&canvas, card_x, card_y, (uint32_t)card_w,
            (uint32_t)layout.storage_card_h, 10, palette.card);
        os_fluent2_stroke_round_rect(&canvas, card_x, card_y, (uint32_t)card_w,
            (uint32_t)layout.storage_card_h, 10, 1U, palette.stroke_subtle);
        os_fm_draw_place_glyph(&canvas, OS_FM_PLACE_STORAGE, card_x + 18,
            card_y + 18, 7, palette.brand);
        os_fm_draw_text(&canvas, "Internal storage", card_x + 34, card_y + 6,
            1U, palette.text_primary, card_w - 42);
        char total[24], available[24], detail[64];
        os_fm_format_size(view->storage_total, total, sizeof(total));
        os_fm_format_size(view->storage_available, available,
                          sizeof(available));
        snprintf(detail, sizeof(detail), "%s free of %s", available, total);
        os_fm_draw_text(&canvas, detail, card_x + 10, card_y + 26, 1U,
            palette.text_tertiary, card_w - 20);
        uint32_t used = os_fm_storage_used_percent(view->storage_total,
                                                   view->storage_available);
        os_fluent2_fill_round_rect(&canvas, card_x + 10, card_y + 46,
            (uint32_t)(card_w - 20), 6, 3, palette.control);
        if (used) {
            uint32_t fill_w = (uint32_t)(((card_w - 20) * (int32_t)used) / 100);
            if (!fill_w) fill_w = 1;
            os_fluent2_fill_round_rect(&canvas, card_x + 10, card_y + 46,
                fill_w, 6, 3, palette.brand);
        }
    }

    /* Breadcrumb/location row with back, forward and up controls. */
    int32_t nav_y = layout.header_y + 6;
    int32_t nav_cx = layout.back_x + 18;
    os_fm_draw_toolbar_button(&canvas, &palette, layout.back_x, nav_y, 2,
                              view->can_back);
    os_fm_draw_toolbar_button(&canvas, &palette, layout.forward_x, nav_y, 3,
                              view->can_forward);
    os_fm_draw_toolbar_button(&canvas, &palette, layout.up_x, nav_y, 4,
                              view->can_up);
    (void)nav_cx;
    os_fluent2_fill_round_rect(&canvas, layout.location_x, layout.location_y,
        (uint32_t)layout.location_w, (uint32_t)layout.location_h, 8,
        palette.control);
    os_fluent2_stroke_round_rect(&canvas, layout.location_x, layout.location_y,
        (uint32_t)layout.location_w, (uint32_t)layout.location_h, 8, 1U,
        view->location_editing ? palette.brand : palette.stroke_subtle);
    os_fm_draw_glyph(&canvas, OS_FM_KIND_FOLDER, layout.location_x + 20,
        layout.location_y + 20, 6, palette.text_tertiary);
    char location[320];
    if (view->location_editing) {
        snprintf(location, sizeof(location), "%s",
                 view->location_edit ? view->location_edit : "");
        size_t length = strlen(location);
        if (length + 2U < sizeof(location)) {
            location[length] = '|';
            location[length + 1U] = '\0';
        }
    } else {
        os_fm_location_label(view, location, sizeof(location));
    }
    os_fm_draw_text(&canvas, location, layout.location_x + 40,
        layout.location_y + 10, 1U, palette.text_primary,
        layout.location_w - 52);

    /* Toolbar: sort/view/hidden/refresh, New folder and overflow. */
    int32_t tool_y = layout.toolbar_y + 4;
    os_fm_draw_toolbar_button(&canvas, &palette, layout.sort_x, tool_y, 5, 1);
    os_fm_draw_toolbar_button(&canvas, &palette, layout.view_x, tool_y,
                              view->grid_view ? 6 : 7, 1);
    os_fm_draw_toolbar_button(&canvas, &palette, layout.hidden_x, tool_y,
                              view->show_hidden ? 8 : 8, 1);
    os_fm_draw_toolbar_button(&canvas, &palette, layout.refresh_x, tool_y,
                              9, 1);
    os_fluent2_button(&canvas, &palette, layout.new_folder_x, tool_y,
        (uint32_t)layout.new_folder_w, 36, OS_FLUENT2_BUTTON_REST,
        OS_FLUENT2_BUTTON_ACCENT);
    os_fm_draw_ui_glyph(&canvas, 10, layout.new_folder_x + 16, tool_y + 18,
                        4, palette.on_brand);
    os_fm_draw_text(&canvas, "New folder", layout.new_folder_x + 30,
        tool_y + 8, 1U, palette.on_brand, layout.new_folder_w - 34);
    os_fm_draw_toolbar_button(&canvas, &palette, layout.overflow_x, tool_y,
                              11, 1);

    /* File list or grid. */
    if (!count) {
        int32_t cx = layout.list_x + layout.list_w / 2;
        int32_t cy = layout.list_y + layout.list_h / 2 - 24;
        int32_t tile = 64;
        if (cy - tile > layout.list_y) {
            os_fluent2_fill_circle(&canvas, cx, cy - 32, 32, palette.layer);
            os_fluent2_stroke_round_rect(&canvas, cx - 32, cy - 64, 64, 64,
                32, 1U, palette.stroke_subtle);
            os_fm_draw_place_glyph(&canvas,
                view->category == OS_FM_CATEGORY_IMAGES
                    ? OS_FM_PLACE_IMAGES
                    : view->category == OS_FM_CATEGORY_VIDEOS
                        ? OS_FM_PLACE_VIDEOS
                        : view->category == OS_FM_CATEGORY_AUDIO
                            ? OS_FM_PLACE_AUDIO
                            : view->category == OS_FM_CATEGORY_DOCUMENTS
                                ? OS_FM_PLACE_DOCUMENTS
                                : OS_FM_PLACE_RECENTS,
                cx, cy - 28, 13, palette.text_tertiary);
        }
        int filtering = (view->category != OS_FM_CATEGORY_ALL) ||
                        (view->search_query && view->search_query[0]);
        os_fm_draw_text_centered(&canvas,
            filtering ? "No files match this view" : "This folder is empty",
            cx, cy + 16, 1U, palette.text_primary, layout.list_w - 16);
        os_fm_draw_text_centered(&canvas,
            filtering ? "Try another category or search"
                      : "Use New folder to add something here",
            cx, cy + 40, 1U, palette.text_tertiary, layout.list_w - 16);
    } else {
        int32_t top = layout.list_y + 6 - scroll;
        for (uint32_t i = 0; i < count; ++i) {
            int32_t x, y, w, h;
            if (view->grid_view) {
                uint32_t col = i % (uint32_t)layout.grid_cols;
                uint32_t row = i / (uint32_t)layout.grid_cols;
                int32_t cell_w = (layout.list_w -
                    (layout.grid_cols - 1) * layout.grid_gap) /
                    layout.grid_cols;
                x = layout.list_x + (int32_t)col *
                    (cell_w + layout.grid_gap);
                w = cell_w;
                h = layout.grid_h;
                y = top + (int32_t)row *
                    (layout.grid_h + layout.grid_gap);
                if (y + h <= layout.list_y) continue;
                if (y >= layout.list_y + layout.list_h) break;
            } else {
                x = layout.list_x;
                w = layout.list_w;
                h = layout.item_h;
                y = top + (int32_t)i * layout.item_h;
                if (y + h <= layout.list_y) continue;
                if (y >= layout.list_y + layout.list_h) break;
            }
            int selected = (items[i].flags & OS_FM_ITEM_FLAG_SELECTED) != 0;
            int32_t clip_x0 = layout.list_x;
            int32_t clip_x1 = layout.list_x + layout.list_w;
            int32_t clip_y0 = layout.list_y;
            int32_t clip_y1 = layout.list_y + layout.list_h;
            int32_t draw_x = x < clip_x0 ? clip_x0 : x;
            int32_t draw_y = y < clip_y0 ? clip_y0 : y;
            int32_t draw_x1 = x + w > clip_x1 ? clip_x1 : x + w;
            int32_t draw_y1 = y + h > clip_y1 ? clip_y1 : y + h;
            if (draw_x1 <= draw_x || draw_y1 <= draw_y) continue;
            if (view->grid_view) {
                os_fluent2_fill_round_rect(&canvas, draw_x, draw_y,
                    (uint32_t)(draw_x1 - draw_x),
                    (uint32_t)(draw_y1 - draw_y), 14,
                    selected ? palette.selected : palette.card);
                os_fluent2_stroke_round_rect(&canvas, draw_x, draw_y,
                    (uint32_t)(draw_x1 - draw_x),
                    (uint32_t)(draw_y1 - draw_y), 14, 1U,
                    selected ? palette.brand : palette.stroke_subtle);
                if (view->drag_active && view->drop_source >= 0 &&
                    (int32_t)items[i].source_index == view->drop_source &&
                    (items[i].flags & OS_FM_ITEM_FLAG_DIRECTORY)) {
                    os_fluent2_fill_round_rect(&canvas, draw_x, draw_y,
                        (uint32_t)(draw_x1 - draw_x),
                        (uint32_t)(draw_y1 - draw_y), 14,
                        palette.control_hover);
                    os_fluent2_stroke_round_rect(&canvas, draw_x, draw_y,
                        (uint32_t)(draw_x1 - draw_x),
                        (uint32_t)(draw_y1 - draw_y), 14, 3U, palette.brand);
                }
                if (y >= layout.list_y && y + h <= layout.list_y + layout.list_h) {
                    int32_t tile = 48;
                    int32_t tile_x = x + (w - tile) / 2;
                    int32_t tile_y = y + 14;
                    os_fm_draw_icon_tile(&canvas, tile_x, tile_y, tile,
                        os_fm_kind_color(items[i].kind));
                    os_fm_draw_glyph(&canvas, items[i].kind, tile_x + 24,
                        tile_y + 24, 12, 0xffffffffU);
                    os_fm_draw_text_centered(&canvas, items[i].name, x + w / 2,
                        y + 70, 1U,
                        selected ? palette.on_selected : palette.text_primary,
                        w - 12);
                    char meta[40];
                    if (items[i].flags & OS_FM_ITEM_FLAG_DIRECTORY)
                        snprintf(meta, sizeof(meta), "Folder");
                    else
                        os_fm_format_size(items[i].size, meta, sizeof(meta));
                    os_fm_draw_text_centered(&canvas, meta, x + w / 2, y + 90,
                        1U,
                        selected ? palette.on_selected : palette.text_tertiary,
                        w - 12);
                    if (selected)
                        os_fm_draw_ui_glyph(&canvas, 12, x + w - 18, y + 18,
                            5, palette.on_selected);
                }
            } else {
                os_fluent2_fill_round_rect(&canvas, draw_x, draw_y,
                    (uint32_t)(draw_x1 - draw_x),
                    (uint32_t)(draw_y1 - draw_y), 10,
                    selected ? palette.selected : palette.card);
                os_fluent2_stroke_round_rect(&canvas, draw_x, draw_y,
                    (uint32_t)(draw_x1 - draw_x),
                    (uint32_t)(draw_y1 - draw_y), 10, 1U,
                    selected ? palette.brand : palette.stroke_subtle);
                if (view->drag_active && view->drop_source >= 0 &&
                    (int32_t)items[i].source_index == view->drop_source &&
                    (items[i].flags & OS_FM_ITEM_FLAG_DIRECTORY)) {
                    os_fluent2_fill_round_rect(&canvas, draw_x, draw_y,
                        (uint32_t)(draw_x1 - draw_x),
                        (uint32_t)(draw_y1 - draw_y), 10,
                        palette.control_hover);
                    os_fluent2_stroke_round_rect(&canvas, draw_x, draw_y,
                        (uint32_t)(draw_x1 - draw_x),
                        (uint32_t)(draw_y1 - draw_y), 10, 3U, palette.brand);
                }
                if (y >= layout.list_y && y + h <= layout.list_y + layout.list_h) {
                    os_fm_draw_icon_tile(&canvas, x + 8, y + 10, 36,
                        os_fm_kind_color(items[i].kind));
                    os_fm_draw_glyph(&canvas, items[i].kind, x + 26, y + 28, 9,
                        0xffffffffU);
                    os_fm_draw_text(&canvas, items[i].name, x + 54, y + 8, 1U,
                        selected ? palette.on_selected : palette.text_primary,
                        w - 96);
                    char meta[40];
                    if (items[i].flags & OS_FM_ITEM_FLAG_DIRECTORY)
                        snprintf(meta, sizeof(meta), "Folder");
                    else
                        os_fm_format_size(items[i].size, meta, sizeof(meta));
                    os_fm_draw_text(&canvas, meta, x + 54, y + 30, 1U,
                        selected ? palette.on_selected : palette.text_tertiary,
                        w - 96);
                    if (selected)
                        os_fm_draw_ui_glyph(&canvas, 12, x + w - 24, y + 28,
                            6, palette.on_selected);
                }
            }
        }
    }

    /* Dropping on the list background or the location field moves into the
     * current folder. */
    if (view->drag_active && view->drop_current)
        os_fluent2_stroke_round_rect(&canvas, layout.list_x, layout.list_y,
            (uint32_t)layout.list_w, (uint32_t)layout.list_h, 12, 3U,
            palette.brand);

    /* Status/footer line.  Counts reflect the filtered view; non-count
     * application status (errors, search editing) takes precedence. */
    os_fluent2_fill_rect(&canvas, layout.content_x, layout.footer_y,
        (uint32_t)layout.content_w, 1U, palette.stroke_subtle);
    char left[160];
    const char *status = view->status ? view->status : "";
    int numeric_status = status[0] >= '0' && status[0] <= '9';
    if (status[0] && !numeric_status)
        snprintf(left, sizeof(left), "%s", status);
    else if (selected_count)
        snprintf(left, sizeof(left), "%u selected / %u item%s",
                 selected_count, count, count == 1 ? "" : "s");
    else
        snprintf(left, sizeof(left), "%u item%s", count,
                 count == 1 ? "" : "s");
    char right[96];
    snprintf(right, sizeof(right), "%s%s",
             view->sort_label && view->sort_label[0]
                 ? view->sort_label : "Sort",
             view->show_hidden ? " / hidden" : "");
    int32_t right_w = (int32_t)os_fm_text_width(right, 1U);
    int32_t left_max = layout.content_w - right_w - 16;
    if (left_max < 0) left_max = 0;
    os_fm_draw_text(&canvas, left, layout.content_x, layout.footer_y + 3,
        1U, palette.text_secondary, left_max);
    os_fm_draw_text(&canvas, right,
        layout.content_x + layout.content_w - right_w, layout.footer_y + 3,
        1U, palette.text_tertiary, right_w + 2);
}

#endif
