#ifndef OS_SETTINGS_MODERN_UI_H
#define OS_SETTINGS_MODERN_UI_H

/*
 * Modern Settings presentation layer.
 *
 * Android Settings supplies the information architecture (grouped list with
 * coloured icons and a two-pane tablet/desktop layout); Fluent 2 supplies the
 * surfaces, typography, controls and light/dark/accent palette.  The same
 * header is compiled into the Settings application and into host tests, so
 * layout, row-to-command mapping, search and hit testing are verifiable
 * without QEMU or Wayland.
 *
 * The legacy compact Settings UI lives in wayland_welcome.c and is only used
 * when the application is started with --compact-settings-ui.  This file
 * never changes the legacy behaviour.
 */

#include <stdarg.h>
#include <stdio.h>

#include "settings_ui_model.h"
#include "fluent2_controls.h"
#include "fluent2_tokens.h"
#include "os_shell_font.h"
#include "desktop_accent.h"
#include "desktop_dwm.h"
#include "os_desktop_icons.h"
#include "../include/abi/desktop_session.h"
#include "../include/abi/desktop_language.h"
#include "../include/abi/desktop_ime_preferences.h"
#include "../include/abi/desktop_shortcut.h"
#include "../include/abi/os_app_catalog.h"
#include "../include/abi/user_account.h"

/* ---------------------------------------------------------------- commands */

typedef enum {
    OS_SETTINGS_CMD_NONE = 0,
    OS_SETTINGS_CMD_SELECT_CATEGORY,    /* arg = category index */
    OS_SETTINGS_CMD_SEARCH_FOCUS,
    OS_SETTINGS_CMD_SEARCH_CLEAR,
    OS_SETTINGS_CMD_BACK,
    OS_SETTINGS_CMD_THEME_SET,          /* arg = OS_DESKTOP_DWM_* */
    OS_SETTINGS_CMD_DARK_SET,           /* arg = 0 or 1 */
    OS_SETTINGS_CMD_ACCENT_SET,         /* arg = OS_DESKTOP_ACCENT_* */
    OS_SETTINGS_CMD_WALLPAPER_SET,      /* arg = OS_DESKTOP_WALLPAPER_* */
    OS_SETTINGS_CMD_DOCK_VISIBLE_SET,   /* arg = 0 or 1 */
    OS_SETTINGS_CMD_DOCK_AUTO_HIDE_SET, /* arg = 0 or 1 */
    OS_SETTINGS_CMD_AUDIO_VOLUME_STEP,  /* arg = -1 or +1 */
    OS_SETTINGS_CMD_AUDIO_TEST,
    OS_SETTINGS_CMD_DISPLAY_STEP,       /* arg = -1 or +1 */
    OS_SETTINGS_CMD_DISPLAY_APPLY,
    OS_SETTINGS_CMD_POINTER_SPEED_STEP, /* arg = -1 or +1 */
    OS_SETTINGS_CMD_POINTER_ACCEL_SET,  /* arg = 0 or 1 */
    OS_SETTINGS_CMD_POINTER_SCROLL_STEP,
    OS_SETTINGS_CMD_POINTER_PRIMARY_SET,/* arg = 0 or 1 */
    OS_SETTINGS_CMD_POINTER_DOUBLE_STEP,
    OS_SETTINGS_CMD_POINTER_STYLE_SET,  /* arg = 0 or 1 */
    OS_SETTINGS_CMD_CURSOR_SIZE_STEP,
    OS_SETTINGS_CMD_KEYBOARD_LAYOUT_SET,/* arg = layout id */
    OS_SETTINGS_CMD_KEYBOARD_REPEAT_STEP,
    OS_SETTINGS_CMD_TIME_FORMAT_SET,    /* arg = OS_DESKTOP_TIME_FORMAT_* */
    OS_SETTINGS_CMD_WINDOW_SNAP_STEP,   /* arg = -1, 0 (reset) or +1 */
    OS_SETTINGS_CMD_WORKSPACE_STEP,     /* arg = -1 or +1 */
    OS_SETTINGS_CMD_WINDOW_STEP,        /* arg = -1 or +1 */
    OS_SETTINGS_CMD_WINDOW_MOVE,
    OS_SETTINGS_CMD_STORAGE_REFRESH,
    OS_SETTINGS_CMD_SYSTEM_INFO_REFRESH,
    OS_SETTINGS_CMD_DRIVER_SELECT,      /* arg = driver index */
    OS_SETTINGS_CMD_DRIVER_START,
    OS_SETTINGS_CMD_DRIVER_STOP,
    OS_SETTINGS_CMD_DRIVER_REFRESH,
    OS_SETTINGS_CMD_APP_SELECT,         /* arg = app index */
    OS_SETTINGS_CMD_PERMISSION_TOGGLE,  /* arg = OS_SETTINGS_PERM_* */
    OS_SETTINGS_CMD_APP_REFRESH,
    OS_SETTINGS_CMD_CLIPBOARD_CLEAR,
    OS_SETTINGS_CMD_CLIPBOARD_TEST,
    OS_SETTINGS_CMD_SIDELOAD_INSTALL,
    OS_SETTINGS_CMD_SIDELOAD_SELECT,    /* arg = installed app index */
    OS_SETTINGS_CMD_SIDELOAD_LAUNCH,
    OS_SETTINGS_CMD_SIDELOAD_REMOVE,
    OS_SETTINGS_CMD_HANDLER_TYPE_STEP,  /* arg = -1 or +1 */
    OS_SETTINGS_CMD_HANDLER_APP_STEP,   /* arg = -1 or +1 */
    OS_SETTINGS_CMD_HANDLER_APPLY,
    OS_SETTINGS_CMD_HANDLER_RESET,
    OS_SETTINGS_CMD_SHORTCUT_SLOT_STEP, /* arg = -1 or +1 */
    OS_SETTINGS_CMD_SHORTCUT_KEY_STEP,  /* arg = -1 or +1 */
    OS_SETTINGS_CMD_SHORTCUT_MODIFIER,  /* arg = modifier index 0..3 */
    OS_SETTINGS_CMD_SHORTCUT_APPLY,
    OS_SETTINGS_CMD_SHORTCUT_CLEAR,
    OS_SETTINGS_CMD_SHORTCUT_RESET,
    OS_SETTINGS_CMD_SESSION_PASSWORD,
    OS_SETTINGS_CMD_ACCOUNT_AUTOLOGIN_TOGGLE,
    OS_SETTINGS_CMD_SIGN_OUT,
    OS_SETTINGS_CMD_RESTART,
    OS_SETTINGS_CMD_POWER_OFF,
    OS_SETTINGS_CMD_INPUT_LANGUAGE_SELECT, /* arg = catalog index */
    OS_SETTINGS_CMD_INPUT_LANGUAGE_APPLY,
    OS_SETTINGS_CMD_LANGUAGE_SEARCH_FOCUS,
    OS_SETTINGS_CMD_IME_PAGE_SIZE_STEP, /* arg = -1 or +1 */
    OS_SETTINGS_CMD_IME_FULLWIDTH_TOGGLE,
    OS_SETTINGS_CMD_IME_PUNCTUATION_TOGGLE,
    OS_SETTINGS_CMD_IME_SHOW_CANDIDATES_TOGGLE,
    OS_SETTINGS_CMD_IME_USER_DICTIONARY_TOGGLE,
    OS_SETTINGS_CMD_IME_USER_DICTIONARY_CLEAR,
    OS_SETTINGS_CMD__COUNT,
} os_settings_command_t;

enum {
    OS_SETTINGS_PERM_NETWORK_CONNECT = 0,
    OS_SETTINGS_PERM_NETWORK_LISTEN,
    OS_SETTINGS_PERM_PRINTER,
    OS_SETTINGS_PERM_NOTIFICATION,
    OS_SETTINGS_PERM_COUNT,
};

typedef enum {
    OS_SETTINGS_ROW_SECTION = 0,
    OS_SETTINGS_ROW_TOGGLE,
    OS_SETTINGS_ROW_CHOICE,
    OS_SETTINGS_ROW_STEPPER,
    OS_SETTINGS_ROW_ACTION,
    OS_SETTINGS_ROW_VALUE,
    OS_SETTINGS_ROW_PROGRESS,
    OS_SETTINGS_ROW_INFO,
    OS_SETTINGS_ROW_SELECTABLE,
} os_settings_row_kind_t;

enum {
    OS_SETTINGS_ROW_FLAG_DISABLED = 1U << 0,
    OS_SETTINGS_ROW_FLAG_ON = 1U << 1,
    OS_SETTINGS_ROW_FLAG_SELECTED = 1U << 2,
    OS_SETTINGS_ROW_FLAG_ACCENT = 1U << 3,
    OS_SETTINGS_ROW_FLAG_DANGER = 1U << 4,
    OS_SETTINGS_ROW_FLAG_WARNING = 1U << 5,
};

typedef struct {
    uint16_t command;
    int32_t arg;
    uint8_t kind;
    uint8_t flags;
    uint8_t option_count;
    uint8_t percent;
    const char *title;
    const char *description;
    const char *value;
    const char *action;
    const char *options[OS_SETTINGS_MAX_OPTIONS];
    uint32_t option_colors[OS_SETTINGS_MAX_OPTIONS];
} os_settings_row_t;

typedef struct {
    os_settings_row_t rows[OS_SETTINGS_MAX_ROWS];
    uint32_t count;
    char pool[16384];
    uint32_t pool_used;
} os_settings_page_t;

static inline const char *os_settings_pool_copy(os_settings_page_t *page,
                                                 const char *text) {
    if (!page || !text) return "";
    uint32_t length = 0;
    while (text[length]) ++length;
    if (page->pool_used + length + 1U > sizeof(page->pool)) return "";
    char *destination = page->pool + page->pool_used;
    for (uint32_t i = 0; i <= length; ++i) destination[i] = text[i];
    page->pool_used += length + 1U;
    return destination;
}

static inline const char *os_settings_pool_format(os_settings_page_t *page,
                                                  const char *format, ...) {
    if (!page || !format) return "";
    if (page->pool_used >= sizeof(page->pool)) return "";
    va_list arguments;
    va_start(arguments, format);
    int written = vsnprintf(page->pool + page->pool_used,
                            sizeof(page->pool) - page->pool_used, format,
                            arguments);
    va_end(arguments);
    if (written <= 0 ||
        page->pool_used + (uint32_t)written >= sizeof(page->pool))
        return "";
    const char *result = page->pool + page->pool_used;
    page->pool_used += (uint32_t)written + 1U;
    return result;
}

static inline os_settings_row_t *os_settings_page_push(os_settings_page_t *page) {
    if (!page || page->count >= OS_SETTINGS_MAX_ROWS) return NULL;
    os_settings_row_t *row = &page->rows[page->count++];
    for (uint32_t i = 0; i < sizeof(*row); ++i) ((uint8_t *)row)[i] = 0;
    return row;
}

static inline void os_settings_page_title(os_settings_row_t *row,
                                          const char *title,
                                          const char *description) {
    if (!row) return;
    row->title = title ? title : "";
    row->description = description ? description : "";
}

static inline void os_settings_page_section(os_settings_page_t *page,
                                            const char *title,
                                            const char *description) {
    os_settings_row_t *row = os_settings_page_push(page);
    if (!row) return;
    row->kind = OS_SETTINGS_ROW_SECTION;
    os_settings_page_title(row, title, description);
}

static inline void os_settings_page_toggle(os_settings_page_t *page,
                                           const char *title,
                                           const char *description, int on,
                                           uint32_t command, int32_t arg,
                                           uint32_t flags) {
    os_settings_row_t *row = os_settings_page_push(page);
    if (!row) return;
    row->kind = OS_SETTINGS_ROW_TOGGLE;
    row->flags = (uint8_t)(flags | (on ? OS_SETTINGS_ROW_FLAG_ON : 0U));
    row->command = (uint16_t)command;
    row->arg = arg;
    os_settings_page_title(row, title, description);
}

static inline void os_settings_page_choice(os_settings_page_t *page,
                                           const char *title,
                                           const char *description,
                                           uint32_t command, uint32_t current,
                                           const char *const *options,
                                           const uint32_t *colors,
                                           uint32_t count, uint32_t flags) {
    if (!page || !options || !count) return;
    if (count > OS_SETTINGS_MAX_OPTIONS) count = OS_SETTINGS_MAX_OPTIONS;
    os_settings_row_t *row = os_settings_page_push(page);
    if (!row) return;
    row->kind = OS_SETTINGS_ROW_CHOICE;
    row->flags = (uint8_t)flags;
    row->command = (uint16_t)command;
    row->arg = (int32_t)current;
    row->option_count = (uint8_t)count;
    for (uint32_t i = 0; i < count; ++i) {
        row->options[i] = options[i] ? options[i] : "";
        row->option_colors[i] = colors ? colors[i] : 0U;
    }
    os_settings_page_title(row, title, description);
}

static inline void os_settings_page_stepper(os_settings_page_t *page,
                                            const char *title,
                                            const char *description,
                                            const char *value,
                                            uint32_t command,
                                            uint32_t flags) {
    os_settings_row_t *row = os_settings_page_push(page);
    if (!row) return;
    row->kind = OS_SETTINGS_ROW_STEPPER;
    row->flags = (uint8_t)flags;
    row->command = (uint16_t)command;
    row->value = value ? value : "";
    os_settings_page_title(row, title, description);
}

static inline void os_settings_page_action(os_settings_page_t *page,
                                           const char *title,
                                           const char *description,
                                           const char *label,
                                           uint32_t command, int32_t arg,
                                           uint32_t flags) {
    os_settings_row_t *row = os_settings_page_push(page);
    if (!row) return;
    row->kind = OS_SETTINGS_ROW_ACTION;
    row->flags = (uint8_t)flags;
    row->command = (uint16_t)command;
    row->arg = arg;
    row->action = label ? label : "";
    os_settings_page_title(row, title, description);
}

static inline void os_settings_page_value(os_settings_page_t *page,
                                          const char *title,
                                          const char *description,
                                          const char *value) {
    os_settings_row_t *row = os_settings_page_push(page);
    if (!row) return;
    row->kind = OS_SETTINGS_ROW_VALUE;
    row->value = value ? value : "";
    os_settings_page_title(row, title, description);
}

static inline void os_settings_page_progress(os_settings_page_t *page,
                                             const char *title,
                                             const char *description,
                                             const char *value,
                                             uint32_t percent) {
    os_settings_row_t *row = os_settings_page_push(page);
    if (!row) return;
    row->kind = OS_SETTINGS_ROW_PROGRESS;
    row->value = value ? value : "";
    row->percent = (uint8_t)(percent > 100U ? 100U : percent);
    os_settings_page_title(row, title, description);
}

static inline void os_settings_page_info(os_settings_page_t *page,
                                         const char *text) {
    os_settings_row_t *row = os_settings_page_push(page);
    if (!row) return;
    row->kind = OS_SETTINGS_ROW_INFO;
    row->title = text ? text : "";
    row->description = "";
}

static inline void os_settings_page_selectable(os_settings_page_t *page,
                                               const char *title,
                                               const char *description,
                                               int selected,
                                               uint32_t command, int32_t arg) {
    os_settings_row_t *row = os_settings_page_push(page);
    if (!row) return;
    row->kind = OS_SETTINGS_ROW_SELECTABLE;
    row->flags = selected ? OS_SETTINGS_ROW_FLAG_SELECTED : 0U;
    row->command = (uint16_t)command;
    row->arg = arg;
    os_settings_page_title(row, title, description);
}

/* ----------------------------------------------------------- page builder */

static inline int os_settings_focus_has(uint32_t focus, uint32_t mask) {
    return (focus & mask) != 0;
}

static inline void os_settings_permission_row(os_settings_page_t *page,
                                              const os_settings_modern_view_t *v,
                                              const char *title,
                                              const char *description,
                                              uint32_t permission,
                                              uint32_t capability) {
    int declared = (v->permission_declared & capability) != 0;
    int granted = (v->permission_granted & capability) != 0;
    uint32_t flags = declared ? 0U : OS_SETTINGS_ROW_FLAG_DISABLED;
    if (declared)
        os_settings_page_toggle(page, title, description, granted,
                               OS_SETTINGS_CMD_PERMISSION_TOGGLE,
                               (int32_t)permission, flags);
}

static inline void os_settings_build_apps_page(os_settings_page_t *page,
                                               const os_settings_modern_view_t *v,
                                               uint32_t focus) {
    const os_settings_list_item_t *app = v->app_selected < v->app_count
        ? &v->app_items[v->app_selected] : NULL;
    if (os_settings_focus_has(focus, OS_SETTINGS_FOCUS_CLIPBOARD)) {
        os_settings_page_section(page, "Clipboard service",
            "The service shares the current selections with applications.");
        os_settings_page_value(page, "Clipboard service",
            "Regular and primary selections are managed separately.",
            !v->clipboard_ready ? "Unavailable"
            : (v->clipboard_selection || v->clipboard_primary) ? "Active"
            : "Empty");
        os_settings_page_value(page, "Regular selection", "",
            v->clipboard_selection ? "Set" : "Empty");
        os_settings_page_value(page, "Primary selection", "",
            v->clipboard_primary ? "Set" : "Empty");
        os_settings_page_action(page, "Clear clipboard",
            "Clear both the regular and primary selections.",
            "Clear", OS_SETTINGS_CMD_CLIPBOARD_CLEAR, 0,
            v->clipboard_ready ? 0U : OS_SETTINGS_ROW_FLAG_DISABLED);
        os_settings_page_action(page, "Test clipboard round trip",
            "Publish a small sample and verify the clipboard service.",
            "Run test", OS_SETTINGS_CMD_CLIPBOARD_TEST, 0,
            v->clipboard_ready ? 0U : OS_SETTINGS_ROW_FLAG_DISABLED);
        os_settings_page_info(page,
            "Clipboard history, retention and per-application controls are "
            "not available.");
        return;
    }

    os_settings_page_section(page, "Application permissions",
        "Choose an application and manage the rights it requested at install.");
    if (!v->app_count) {
        os_settings_page_info(page, "No applications are available.");
        return;
    }
    os_settings_page_stepper(page, "Application",
        "The selected application receives or loses the rights below.",
        app ? app->title : "Unavailable",
        OS_SETTINGS_CMD_APP_SELECT, 0);
    if (app) os_settings_page_value(page, "Application ID", "", app->detail);
    os_settings_page_action(page, "Refresh application list",
        "Re-read the application catalog and permission records.",
        "Refresh", OS_SETTINGS_CMD_APP_REFRESH, 0, 0);

    int shown = 0;
    if (os_settings_focus_has(focus, OS_SETTINGS_FOCUS_NETWORK)) {
        if (v->permission_declared & OS_APP_CAPABILITY_NETWORK_CONNECT) {
            os_settings_permission_row(page, v, "Outbound network access",
                "Allow this application to open IPv4 connections.",
                OS_SETTINGS_PERM_NETWORK_CONNECT,
                OS_APP_CAPABILITY_NETWORK_CONNECT);
            ++shown;
        }
        if (v->permission_declared & OS_APP_CAPABILITY_NETWORK_LISTEN) {
            os_settings_permission_row(page, v, "Listen for network connections",
                "Allow this application to bind and accept IPv4 connections.",
                OS_SETTINGS_PERM_NETWORK_LISTEN,
                OS_APP_CAPABILITY_NETWORK_LISTEN);
            ++shown;
        }
    }
    if (os_settings_focus_has(focus, OS_SETTINGS_FOCUS_PRINTER)) {
        if (v->permission_declared & OS_APP_CAPABILITY_PRINTER_SUBMIT) {
            os_settings_permission_row(page, v, "Print documents",
                "Allow this application to submit bounded print jobs.",
                OS_SETTINGS_PERM_PRINTER, OS_APP_CAPABILITY_PRINTER_SUBMIT);
            ++shown;
        }
    }
    if (os_settings_focus_has(focus, OS_SETTINGS_FOCUS_NOTIFICATIONS)) {
        if (v->permission_declared & OS_APP_CAPABILITY_NOTIFICATION_SEND) {
            os_settings_permission_row(page, v, "Send notifications",
                "Allow this application to post notifications to the desktop.",
                OS_SETTINGS_PERM_NOTIFICATION,
                OS_APP_CAPABILITY_NOTIFICATION_SEND);
            ++shown;
        }
    }
    if (os_settings_focus_has(focus, OS_SETTINGS_FOCUS_PERMISSIONS)) {
        if (v->permission_declared & OS_APP_CAPABILITY_NETWORK_CONNECT) {
            os_settings_permission_row(page, v, "Outbound network access",
                "Allow this application to open IPv4 connections.",
                OS_SETTINGS_PERM_NETWORK_CONNECT,
                OS_APP_CAPABILITY_NETWORK_CONNECT);
            ++shown;
        }
        if (v->permission_declared & OS_APP_CAPABILITY_NETWORK_LISTEN) {
            os_settings_permission_row(page, v, "Listen for network connections",
                "Allow this application to bind and accept IPv4 connections.",
                OS_SETTINGS_PERM_NETWORK_LISTEN,
                OS_APP_CAPABILITY_NETWORK_LISTEN);
            ++shown;
        }
        if (v->permission_declared & OS_APP_CAPABILITY_PRINTER_SUBMIT) {
            os_settings_permission_row(page, v, "Print documents",
                "Allow this application to submit bounded print jobs.",
                OS_SETTINGS_PERM_PRINTER, OS_APP_CAPABILITY_PRINTER_SUBMIT);
            ++shown;
        }
        if (v->permission_declared & OS_APP_CAPABILITY_NOTIFICATION_SEND) {
            os_settings_permission_row(page, v, "Send notifications",
                "Allow this application to post notifications to the desktop.",
                OS_SETTINGS_PERM_NOTIFICATION,
                OS_APP_CAPABILITY_NOTIFICATION_SEND);
            ++shown;
        }
    }
    if (!shown)
        os_settings_page_info(page,
            "This application did not request a permission managed here.");
    if (os_settings_focus_has(focus, OS_SETTINGS_FOCUS_NOTIFICATIONS))
        os_settings_page_info(page,
            "Notification history is available in Notification Center. "
            "Permissions are applied when the application is next started.");
    else if (os_settings_focus_has(focus, OS_SETTINGS_FOCUS_NETWORK))
        os_settings_page_info(page,
            "Network interface, address and proxy configuration are not "
            "available.");
    else if (os_settings_focus_has(focus, OS_SETTINGS_FOCUS_PRINTER))
        os_settings_page_info(page,
            "Printer discovery, setup and scanning are not available.");
    else if (os_settings_focus_has(focus, OS_SETTINGS_FOCUS_PERMISSIONS))
        os_settings_page_info(page,
            "User accounts, roles and system-wide permission policy are not "
            "available.");
}

static inline void os_settings_build_language_page(
        os_settings_page_t *page, const os_settings_modern_view_t *v,
        int input_method_page) {
    if (!page || !v) return;
    uint32_t current = v->input_language_known &&
            v->input_language < OS_DESKTOP_LANGUAGE_COUNT
        ? v->input_language : 0U;
    uint32_t pending = v->input_language_pending < OS_DESKTOP_LANGUAGE_COUNT
        ? v->input_language_pending : current;
    const char *query = v->language_query ? v->language_query : "";
    const os_desktop_language_entry_t *current_entry =
        &g_os_desktop_languages[current];
    const char *current_detail =
        v->keyboard_layout == OS_DESKTOP_KEYBOARD_LAYOUT_DVORAK
            ? "English (US, Dvorak)  |  legacy layout, no catalog locale"
            : os_settings_pool_format(page, "%s  |  %s  |  %s",
                  current_entry->locale, current_entry->keyboard_label,
                  current_entry->script);
    os_settings_page_section(page,
        input_method_page ? "Input methods" : "Languages",
        input_method_page
            ? "All 43 languages are listed. 38 use a direct keyboard layout; "
              "five use open-data IME engines."
            : "All 43 languages are listed. Choosing one also chooses its "
              "keyboard layout or input method.");
    os_settings_page_value(page, "Current selection",
        "The active desktop language, keyboard layout and input method.",
        current_detail);
    if (input_method_page) {
        uint32_t unavailable = v->ime_preferences_known
            ? 0U : OS_SETTINGS_ROW_FLAG_DISABLED;
        const char *page_value = os_settings_pool_format(page, "%u",
                 v->ime_page_size ? v->ime_page_size
                                  : OS_DESKTOP_IME_PAGE_SIZE_DEFAULT);
        os_settings_page_section(page, "Input method options",
            "Candidate window and punctuation behavior. Changes are applied "
            "to the input-method service and persisted under /data/system.");
        os_settings_page_stepper(page, "Candidates per page",
            "Candidate window page size (5, 7 or 9). PageUp/PageDown move "
            "between pages.", page_value,
            OS_SETTINGS_CMD_IME_PAGE_SIZE_STEP, unavailable);
        os_settings_page_toggle(page, "Full-width punctuation",
            "Shift+Space toggles the live width mode. This persisted option "
            "maps ASCII punctuation to full-width forms.",
            (v->ime_preferences_flags & OS_DESKTOP_IME_PREF_FULLWIDTH) != 0,
            OS_SETTINGS_CMD_IME_FULLWIDTH_TOGGLE, 0, unavailable);
        os_settings_page_toggle(page, "Chinese punctuation",
            "Map , . ? ! : ; ( ) [ ] to Chinese full-width punctuation.",
            (v->ime_preferences_flags & OS_DESKTOP_IME_PREF_PUNCTUATION) != 0,
            OS_SETTINGS_CMD_IME_PUNCTUATION_TOGGLE, 0, unavailable);
        os_settings_page_toggle(page, "Show candidate window",
            "Show candidate pages and the current preedit near the caret. "
            "Turn off for direct text input only.",
            (v->ime_preferences_flags &
             OS_DESKTOP_IME_PREF_SHOW_CANDIDATES) != 0,
            OS_SETTINGS_CMD_IME_SHOW_CANDIDATES_TOGGLE, 0, unavailable);
        os_settings_page_toggle(page, "Learn user words",
            "Automatically remember selected non-first candidates and merge "
            "them into future candidate lists.",
            (v->ime_preferences_flags &
             OS_DESKTOP_IME_PREF_USER_DICTIONARY) != 0,
            OS_SETTINGS_CMD_IME_USER_DICTIONARY_TOGGLE, 0, unavailable);
        const char *count_value = os_settings_pool_format(page,
                 "%u learned entries", v->ime_user_dictionary_count);
        os_settings_page_value(page, "User dictionary",
            "Saved under /data/system/ime and preserved across reboot.",
            count_value);
        os_settings_page_action(page, "Clear user dictionary",
            "Delete all learned entries for every input method.",
            "Clear", OS_SETTINGS_CMD_IME_USER_DICTIONARY_CLEAR, 0,
            unavailable | (v->ime_user_dictionary_count
                ? OS_SETTINGS_ROW_FLAG_DANGER : OS_SETTINGS_ROW_FLAG_DISABLED));
        os_settings_page_info(page,
            "Settings shortcuts on this page: Ctrl+1 full-width punctuation, "
            "Ctrl+2 Chinese punctuation, Ctrl+3 candidate window, Ctrl+4 user "
            "learning, Ctrl+5 page size, Ctrl+6 clear user dictionary.");
    }
    os_settings_page_action(page, "Search languages",
        "Type a locale, language name, keyboard label or script to filter "
        "the 43 entries.",
        "Search", OS_SETTINGS_CMD_LANGUAGE_SEARCH_FOCUS, 0, 0);
    os_settings_page_value(page, "Filter",
        v->language_search_active
            ? "Typing now edits this filter. Press Enter or Escape to finish."
            : "Press Search to type a filter.",
        query[0] ? query : "All 43 languages");
    os_settings_page_action(page, "Apply selected language",
        "Applies the selected language to the whole desktop and notifies the "
        "input-method service immediately.",
        "Apply", OS_SETTINGS_CMD_INPUT_LANGUAGE_APPLY, 0,
        v->input_language_known &&
                pending < OS_DESKTOP_LANGUAGE_COUNT
            ? OS_SETTINGS_ROW_FLAG_ACCENT
            : OS_SETTINGS_ROW_FLAG_DISABLED);
    uint32_t shown = 0;
    for (uint32_t i = 0; i < OS_DESKTOP_LANGUAGE_COUNT; ++i) {
        const os_desktop_language_entry_t *entry = &g_os_desktop_languages[i];
        if (!os_desktop_language_matches(entry, query)) continue;
        os_settings_page_selectable(page, entry->english_name,
            os_settings_pool_format(page, "%s  |  %s  |  %s",
                entry->locale, entry->keyboard_label, entry->script),
            i == pending, OS_SETTINGS_CMD_INPUT_LANGUAGE_SELECT, (int32_t)i);
        ++shown;
    }
    if (!shown)
        os_settings_page_info(page,
            "No languages match the current filter. Press Escape and clear "
            "the filter.");
    os_settings_page_action(page, "Apply language",
        "Applies the selected language to the whole desktop and notifies the "
        "input-method service immediately.",
        "Apply", OS_SETTINGS_CMD_INPUT_LANGUAGE_APPLY, 0,
        v->input_language_known &&
                pending < OS_DESKTOP_LANGUAGE_COUNT
            ? OS_SETTINGS_ROW_FLAG_ACCENT
            : OS_SETTINGS_ROW_FLAG_DISABLED);
    if (input_method_page)
        os_settings_page_info(page,
            "The five IMEs use open lexical data: CC-CEDICT and jieba for "
            "Pinyin, CC-CEDICT readings for Zhuyin, EDICT2 for Japanese, and "
            "open frequency word lists for Korean and Vietnamese. They are "
            "not Microsoft's proprietary IMEs or dictionaries.");
    else
        os_settings_page_info(page,
            "The locale selects the keyboard layout or open-data input "
            "method. Interface text remains English; full UI localization is "
            "a separate feature.");
}

static inline void os_settings_build_page(os_settings_page_t *page,
                                          const os_settings_modern_view_t *v,
                                          uint32_t category_index) {
    if (!page || !v) return;
    page->count = 0;
    page->pool_used = 0;
    if (category_index >= SETTINGS_CATEGORY_COUNT) category_index = 0;
    const os_settings_category_t *category = &g_settings_categories[category_index];
    if (category->panel == OS_SETTINGS_PANEL_NONE) return;

    switch (category->panel) {
    case OS_SETTINGS_PANEL_DISPLAY:
        if (!v->display_known || !v->display_mode_count) {
            os_settings_page_info(page,
                "No display mode information is available from the active "
                "output.");
        } else {
            uint32_t hz = v->display_mode_refresh_millihz;
            const char *mode = hz
                ? os_settings_pool_format(page, "%u x %u at %u.%02u Hz",
                      v->display_mode_width, v->display_mode_height,
                      hz / 1000U, (hz % 1000U) / 10U)
                : os_settings_pool_format(page, "%u x %u",
                      v->display_mode_width, v->display_mode_height);
            os_settings_page_stepper(page, "Display mode",
                os_settings_pool_format(page, "Mode %u of %u for the active output.",
                    v->display_selected_index + 1U, v->display_mode_count),
                mode, OS_SETTINGS_CMD_DISPLAY_STEP,
                v->display_mode_count > 1U ? 0U
                                           : OS_SETTINGS_ROW_FLAG_DISABLED);
            os_settings_page_value(page, "Current mode",
                v->display_selected_index == v->display_current_index
                    ? "The selected mode is already active."
                    : "Applying a different mode keeps the desktop running.",
                os_settings_pool_format(page, "Mode %u of %u",
                    v->display_current_index + 1U, v->display_mode_count));
            os_settings_page_action(page, "Apply display mode",
                "The compositor keeps the current mode if the switch fails.",
                "Apply", OS_SETTINGS_CMD_DISPLAY_APPLY, 0,
                (v->display_selected_index == v->display_current_index)
                    ? OS_SETTINGS_ROW_FLAG_DISABLED | OS_SETTINGS_ROW_FLAG_ACCENT
                    : OS_SETTINGS_ROW_FLAG_ACCENT);
            os_settings_page_info(page,
                "Only the active output is supported. Multi-display layout, "
                "scaling and persistence are not available.");
        }
        break;
    case OS_SETTINGS_PANEL_THEME: {
        static const char *const names[OS_DESKTOP_DWM_COUNT] = {
            "Windows 11", "Windows 10", "Windows 7", "Fluent 2",
        };
        os_settings_page_choice(page, "Window style",
            "Choose the decoration and control style used by system windows.",
            OS_SETTINGS_CMD_THEME_SET, v->theme, names, NULL,
            OS_DESKTOP_DWM_COUNT,
            v->theme_known ? 0U : OS_SETTINGS_ROW_FLAG_DISABLED);
        os_settings_page_toggle(page, "Dark mode",
            "Use dark surfaces for system windows and applications.",
            v->dwm_dark, OS_SETTINGS_CMD_DARK_SET, v->dwm_dark ? 0 : 1,
            v->dwm_dark_known ? 0U : OS_SETTINGS_ROW_FLAG_DISABLED);
        os_settings_page_info(page,
            "Light and dark appearance is shared by system windows. "
            "Per-application themes are not available.");
        break;
    }
    case OS_SETTINGS_PANEL_COLOR: {
        static const char *const names[OS_DESKTOP_ACCENT_COUNT] = {
            "Blue", "Teal", "Violet", "Amber",
        };
        static const uint32_t swatches[OS_DESKTOP_ACCENT_COUNT] = {
            0xff0f6cbdU, 0xff0e7c7bU, 0xff7a5cc4U, 0xff9a6700U,
        };
        os_settings_page_choice(page, "Desktop accent color",
            "Used by system windows, selected controls and the taskbar.",
            OS_SETTINGS_CMD_ACCENT_SET, v->accent, names, swatches,
            OS_DESKTOP_ACCENT_COUNT,
            v->accent_known ? 0U : OS_SETTINGS_ROW_FLAG_DISABLED);
        os_settings_page_toggle(page, "Dark mode",
            "Use dark surfaces for system windows and applications.",
            v->dwm_dark, OS_SETTINGS_CMD_DARK_SET, v->dwm_dark ? 0 : 1,
            v->dwm_dark_known ? 0U : OS_SETTINGS_ROW_FLAG_DISABLED);
        break;
    }
    case OS_SETTINGS_PANEL_WALLPAPER: {
        static const char *const names[OS_DESKTOP_WALLPAPER_COUNT] = {
            "Default", "Blue Horizon", "Aurora", "Dusk",
        };
        static const uint32_t swatches[OS_DESKTOP_WALLPAPER_COUNT] = {
            0xff101018U, 0xff287daaU, 0xff405c89U, 0xffa64b45U,
        };
        os_settings_page_choice(page, "Wallpaper",
            "Choose a built-in background. Presets are stored with the desktop.",
            OS_SETTINGS_CMD_WALLPAPER_SET, v->wallpaper, names, swatches,
            OS_DESKTOP_WALLPAPER_COUNT,
            v->wallpaper_known ? 0U : OS_SETTINGS_ROW_FLAG_DISABLED);
        os_settings_page_value(page, "Custom image",
            "A custom BMP replaces the selected preset.",
            v->wallpaper_custom ? "Custom BMP active" : "None");
        os_settings_page_info(page,
            "Import a 24-bit uncompressed BMP (up to 8 MiB) from File Manager "
            "to use a custom wallpaper. Image fit and crop controls are not "
            "available.");
        break;
    }
    case OS_SETTINGS_PANEL_DOCK:
        os_settings_page_toggle(page, "Show taskbar",
            "The taskbar stays visible unless it is hidden automatically.",
            v->dock_visible, OS_SETTINGS_CMD_DOCK_VISIBLE_SET,
            v->dock_visible ? 0 : 1,
            v->dock_visibility_known ? 0U : OS_SETTINGS_ROW_FLAG_DISABLED);
        os_settings_page_toggle(page, "Hide the taskbar automatically",
            "Reveal the taskbar by moving the pointer to the screen edge.",
            v->dock_auto_hide, OS_SETTINGS_CMD_DOCK_AUTO_HIDE_SET,
            v->dock_auto_hide ? 0 : 1,
            v->dock_auto_hide_known ? 0U : OS_SETTINGS_ROW_FLAG_DISABLED);
        os_settings_page_info(page,
            "When the taskbar is hidden, Windows + Space still opens the "
            "application launcher. Taskbar position is not configurable.");
        break;
    case OS_SETTINGS_PANEL_SOUND:
        if (!v->audio_volume_known && !v->audio_state_known) {
            os_settings_page_info(page,
                "Audio output information is unavailable from the desktop "
                "session service.");
        } else {
            os_settings_page_stepper(page, "Master volume",
                "Adjusts the volume of the Settings test tone.",
                os_settings_pool_format(page, "%u%%", v->audio_volume),
                OS_SETTINGS_CMD_AUDIO_VOLUME_STEP,
                v->audio_volume_known ? 0U : OS_SETTINGS_ROW_FLAG_DISABLED);
            os_settings_page_action(page, "Test sound",
                "Play a short tone on the available output.",
                "Play test tone", OS_SETTINGS_CMD_AUDIO_TEST, 0,
                v->audio_state_known ? 0U : OS_SETTINGS_ROW_FLAG_DISABLED);
            os_settings_page_info(page,
                "The volume preference currently scales the test tone only. "
                "Application audio mixing and device selection are not "
                "available.");
        }
        break;
    case OS_SETTINGS_PANEL_MOUSE:
        os_settings_page_stepper(page, "Pointer speed",
            "Scale the distance the pointer travels.",
            os_settings_pool_format(page, "%u%%", v->pointer_speed_percent),
            OS_SETTINGS_CMD_POINTER_SPEED_STEP,
            v->pointer_known ? 0U : OS_SETTINGS_ROW_FLAG_DISABLED);
        os_settings_page_toggle(page, "Pointer acceleration",
            "Speed the pointer up at high movement rates.",
            v->pointer_acceleration, OS_SETTINGS_CMD_POINTER_ACCEL_SET,
            v->pointer_acceleration ? 0 : 1,
            v->pointer_acceleration_known ? 0U
                                          : OS_SETTINGS_ROW_FLAG_DISABLED);
        os_settings_page_stepper(page, "Scroll speed",
            "Scale wheel and touchpad scrolling.",
            os_settings_pool_format(page, "%u%%",
                v->pointer_scroll_speed_percent),
            OS_SETTINGS_CMD_POINTER_SCROLL_STEP,
            v->pointer_known ? 0U : OS_SETTINGS_ROW_FLAG_DISABLED);
        {
            static const char *const names[2] = {"Left", "Right"};
            os_settings_page_choice(page, "Primary button",
                "Choose which mouse button performs the primary action.",
                OS_SETTINGS_CMD_POINTER_PRIMARY_SET,
                v->pointer_primary_button, names, NULL, 2,
                v->pointer_known ? 0U : OS_SETTINGS_ROW_FLAG_DISABLED);
        }
        os_settings_page_stepper(page, "Double-click speed",
            "Maximum time between two clicks that count as a double-click.",
            os_settings_pool_format(page, "%u ms", v->pointer_double_click_ms),
            OS_SETTINGS_CMD_POINTER_DOUBLE_STEP,
            v->pointer_known ? 0U : OS_SETTINGS_ROW_FLAG_DISABLED);
        {
            static const char *const names[2] = {"Classic", "Inverted"};
            os_settings_page_choice(page, "Pointer style",
                "Choose the pointer outline shown by the desktop.",
                OS_SETTINGS_CMD_POINTER_STYLE_SET, v->pointer_style,
                names, NULL, OS_DESKTOP_POINTER_STYLE_COUNT,
                v->pointer_known ? 0U : OS_SETTINGS_ROW_FLAG_DISABLED);
        }
        os_settings_page_stepper(page, "Cursor size",
            "Scale the system pointer.",
            os_settings_pool_format(page, "%u%%", v->cursor_size_percent),
            OS_SETTINGS_CMD_CURSOR_SIZE_STEP,
            v->pointer_known ? 0U : OS_SETTINGS_ROW_FLAG_DISABLED);
        os_settings_page_info(page,
            "Touchpad, touchscreen and stylus settings are not available.");
        break;
    case OS_SETTINGS_PANEL_KEYBOARD: {
        static const char *const names[2] = {"US", "Dvorak"};
        const char *current_layout = "Unavailable";
        if (v->keyboard_layout == OS_DESKTOP_KEYBOARD_LAYOUT_DVORAK) {
            current_layout = "English (US, Dvorak)";
        } else {
            int index = os_desktop_language_for_layout(v->keyboard_layout);
            if (index >= 0)
                current_layout = os_settings_pool_format(page, "%s  |  %s",
                    g_os_desktop_languages[index].locale,
                    g_os_desktop_languages[index].keyboard_label);
        }
        os_settings_page_value(page, "Current layout",
            "The active physical keyboard layout.",
            current_layout);
        os_settings_page_choice(page, "Layout",
            "Legacy quick choice; the Language and region page selects any "
            "of the 39 direct layouts or an open-data IME.",
            OS_SETTINGS_CMD_KEYBOARD_LAYOUT_SET, v->keyboard_layout,
            names, NULL, 2, 0);
        os_settings_page_stepper(page, "Key repeat",
            "Hold a key to repeat it at this rate after the delay.",
            v->keyboard_repeat_rate_hz
                ? os_settings_pool_format(page, "%u Hz after %u ms",
                      v->keyboard_repeat_rate_hz,
                      v->keyboard_repeat_delay_ms)
                : os_settings_pool_format(page, "Off, delay %u ms",
                      v->keyboard_repeat_delay_ms),
            OS_SETTINGS_CMD_KEYBOARD_REPEAT_STEP, 0);
        os_settings_page_info(page,
            "Per-device keyboard settings and custom shortcut capture are not "
            "available. Global shortcuts are configured in their own page.");
        break;
    }
    case OS_SETTINGS_PANEL_LANGUAGE:
        os_settings_build_language_page(page, v, 0);
        break;
    case OS_SETTINGS_PANEL_INPUT_METHOD:
        os_settings_build_language_page(page, v, 1);
        break;
    case OS_SETTINGS_PANEL_ACCESSIBILITY:
        os_settings_page_stepper(page, "Cursor size",
            "Scale the system pointer for easier targeting.",
            os_settings_pool_format(page, "%u%%", v->cursor_size_percent),
            OS_SETTINGS_CMD_CURSOR_SIZE_STEP,
            v->pointer_known ? 0U : OS_SETTINGS_ROW_FLAG_DISABLED);
        os_settings_page_info(page,
            "A screen reader, magnifier, high contrast and reduced animation "
            "are not available.");
        break;
    case OS_SETTINGS_PANEL_WINDOW: {
        if (!v->window_snap_known) {
            os_settings_page_info(page,
                "Window behaviour is not available from the desktop session "
                "service.");
        } else {
            os_settings_page_section(page, "Windows",
                "Select an inactive window and move it between workspaces.");
            if (v->desktop_target_count) {
                os_settings_page_stepper(page, "Selected window",
                    os_settings_pool_format(page, "Window %u of %u, workspace %u",
                        v->desktop_selection_index + 1U,
                        v->desktop_target_count,
                        v->desktop_target_workspace + 1U),
                    v->desktop_target_title && v->desktop_target_title[0]
                        ? v->desktop_target_title : "Untitled window",
                    OS_SETTINGS_CMD_WINDOW_STEP, 0);
            } else {
                os_settings_page_value(page, "Selected window", "",
                    "No inactive window");
            }
            os_settings_page_action(page, "Move to next workspace",
                "Move the selected window without changing its contents.",
                "Move window", OS_SETTINGS_CMD_WINDOW_MOVE, 0,
                v->has_desktop_target ? OS_SETTINGS_ROW_FLAG_ACCENT
                                      : OS_SETTINGS_ROW_FLAG_DISABLED);
            os_settings_page_section(page, "Workspaces",
                "Each workspace keeps its own set of windows.");
            os_settings_page_stepper(page, "Switch workspace",
                "Show another workspace.",
                os_settings_pool_format(page, "%u of %u",
                    v->active_workspace + 1U,
                    v->workspace_count ? v->workspace_count
                                       : OS_DESKTOP_WORKSPACE_COUNT_V1),
                OS_SETTINGS_CMD_WORKSPACE_STEP, 0);
            os_settings_page_section(page, "Window snapping",
                "Zero disables snapping. Release distance is twice the capture "
                "distance.");
            os_settings_page_stepper(page, "Snap distance",
                "How close a window must be to another window to snap.",
                v->window_snap_distance
                    ? os_settings_pool_format(page, "%u px",
                          v->window_snap_distance)
                    : "Off",
                OS_SETTINGS_CMD_WINDOW_SNAP_STEP, 0);
            os_settings_page_action(page, "Reset snap distance",
                "Restore the default capture distance.",
                "Reset", OS_SETTINGS_CMD_WINDOW_SNAP_STEP, 0, 0);
        }
        break;
    }
    case OS_SETTINGS_PANEL_DATE_TIME: {
        static const char *const names[OS_DESKTOP_TIME_FORMAT_COUNT] = {
            "24-hour", "12-hour",
        };
        os_settings_page_choice(page, "Clock format",
            "Used by the Clock application and other system surfaces.",
            OS_SETTINGS_CMD_TIME_FORMAT_SET, v->time_format, names, NULL,
            OS_DESKTOP_TIME_FORMAT_COUNT,
            v->time_format_known ? 0U : OS_SETTINGS_ROW_FLAG_DISABLED);
        os_settings_page_info(page,
            "The clock is shown in UTC. Time zones, automatic time and local "
            "date formats are not available.");
        break;
    }
    case OS_SETTINGS_PANEL_STORAGE: {
        if (v->storage_data_known && v->storage_data_total) {
            uint64_t used = v->storage_data_total > v->storage_data_available
                ? v->storage_data_total - v->storage_data_available : 0;
            os_settings_page_progress(page, "Internal storage (/data)",
                "Persistent volume for settings, applications and files.",
                os_settings_pool_format(page, "%llu MB free of %llu MB",
                    (unsigned long long)(v->storage_data_available >> 20),
                    (unsigned long long)(v->storage_data_total >> 20)),
                v->storage_data_total
                    ? (uint32_t)((used * 100U) / v->storage_data_total) : 0);
        } else {
            os_settings_page_value(page, "Internal storage (/data)",
                "Persistent volume", "Not mounted");
        }
        if (v->storage_ext_known && v->storage_ext_total) {
            uint64_t used = v->storage_ext_total > v->storage_ext_available
                ? v->storage_ext_total - v->storage_ext_available : 0;
            os_settings_page_progress(page, "System RAM volume (/ext)",
                "Volatile volume rebuilt at each boot.",
                os_settings_pool_format(page, "%llu MB free of %llu MB",
                    (unsigned long long)(v->storage_ext_available >> 20),
                    (unsigned long long)(v->storage_ext_total >> 20)),
                v->storage_ext_total
                    ? (uint32_t)((used * 100U) / v->storage_ext_total) : 0);
        } else {
            os_settings_page_value(page, "System RAM volume (/ext)",
                "Volatile volume", "Capacity unavailable");
        }
        os_settings_page_action(page, "Refresh storage information",
            "Read the capacity of both system volumes again.",
            "Refresh", OS_SETTINGS_CMD_STORAGE_REFRESH, 0,
            OS_SETTINGS_ROW_FLAG_ACCENT);
        os_settings_page_info(page,
            "Per-folder usage, cleanup and volume formatting are not "
            "available.");
        break;
    }
    case OS_SETTINGS_PANEL_SYSTEM_INFO: {
        os_settings_page_section(page, "System information",
            "Read-only values reported by the kernel and desktop session.");
        os_settings_page_value(page, "Kernel ABI",
            "Linux system call ABI exposed to applications.",
            v->info_abi_known
                ? os_settings_pool_format(page, "%u.%u",
                      v->info_abi_major, v->info_abi_minor)
                : "Unavailable");
        os_settings_page_value(page, "Architecture", "",
            v->info_arch_name && v->info_arch_name[0]
                ? v->info_arch_name : "Unavailable");
        os_settings_page_value(page, "Online CPU cores", "",
            os_settings_pool_format(page, "%u", v->info_online_cpus));
        if (v->info_memory_known && v->info_total_memory) {
            uint64_t used = v->info_total_memory > v->info_available_memory
                ? v->info_total_memory - v->info_available_memory : 0;
            os_settings_page_progress(page, "Memory",
                "Total and available physical memory reported by the kernel.",
                os_settings_pool_format(page, "%llu MB available of %llu MB",
                    (unsigned long long)(v->info_available_memory >> 20),
                    (unsigned long long)(v->info_total_memory >> 20)),
                (uint32_t)((used * 100U) / v->info_total_memory));
        } else {
            os_settings_page_value(page, "Memory", "", "Unavailable");
        }
        os_settings_page_value(page, "Framebuffer", "",
            v->info_display_known && v->info_display_width &&
            v->info_display_height
                ? os_settings_pool_format(page, "%u x %u",
                      v->info_display_width, v->info_display_height)
                : "Unavailable");
        os_settings_page_action(page, "Refresh system information",
            "Read the kernel values again.", "Refresh",
            OS_SETTINGS_CMD_SYSTEM_INFO_REFRESH, 0, 0);
        os_settings_page_info(page,
            "Product release, CPU model and firmware identification are not "
            "available.");
        break;
    }
    case OS_SETTINGS_PANEL_DRIVERS:
        os_settings_page_section(page, "Managed drivers",
            "Start and stop drivers managed by the Driver Manager service.");
        if (!v->driver_count) {
            os_settings_page_info(page,
                "No managed drivers are available.");
        } else {
            for (uint32_t i = 0; i < v->driver_count &&
                                 i < OS_SETTINGS_MAX_DRIVERS; ++i) {
                const os_settings_list_item_t *driver = &v->driver_items[i];
                os_settings_page_selectable(page,
                    driver->title && driver->title[0] ? driver->title : "Driver",
                    driver->detail ? driver->detail : "",
                    i == v->driver_selected, OS_SETTINGS_CMD_DRIVER_SELECT,
                    (int32_t)i);
            }
        }
        os_settings_page_action(page, "Start selected driver",
            "Request the Driver Manager to start the selected driver.",
            "Start", OS_SETTINGS_CMD_DRIVER_START, 0,
            v->driver_count ? OS_SETTINGS_ROW_FLAG_ACCENT
                            : (OS_SETTINGS_ROW_FLAG_DISABLED |
                               OS_SETTINGS_ROW_FLAG_ACCENT));
        os_settings_page_action(page, "Stop selected driver",
            "Request the Driver Manager to stop the selected driver.",
            "Stop", OS_SETTINGS_CMD_DRIVER_STOP, 0,
            v->driver_count ? OS_SETTINGS_ROW_FLAG_DANGER
                            : (OS_SETTINGS_ROW_FLAG_DISABLED |
                               OS_SETTINGS_ROW_FLAG_DANGER));
        os_settings_page_action(page, "Refresh driver list",
            "Read the driver list and states again.", "Refresh",
            OS_SETTINGS_CMD_DRIVER_REFRESH, 0, 0);
        os_settings_page_info(page,
            "Hardware matching, binding and detailed device properties are not "
            "available.");
        break;
    case OS_SETTINGS_PANEL_APPS:
        os_settings_build_apps_page(page, v, category->focus);
        break;
    case OS_SETTINGS_PANEL_SIDELOAD:
        os_settings_page_section(page, "Developer installation",
            "Capsules are read from the fixed path /data/system/sideload.osbin.");
        if (v->sideload_ready) {
            os_settings_page_value(page, "Capsule application",
                v->sideload_application_id ? v->sideload_application_id : "",
                v->sideload_name ? v->sideload_name : "Unnamed");
            if (v->sideload_elf_size)
                os_settings_page_value(page, "ELF size", "",
                    os_settings_pool_format(page, "%llu bytes",
                        (unsigned long long)v->sideload_elf_size));
            if (v->sideload_sha256 && v->sideload_sha256[0])
                os_settings_page_value(page, "ELF SHA-256",
                    "The App Manager verifies this digest before installing.",
                    v->sideload_sha256);
        } else {
            os_settings_page_info(page,
                "No valid developer capsule is available at the staging path.");
        }
        os_settings_page_action(page, "Install capsule",
            "The first press reviews the capsule; the second press installs "
            "it. Reinstalling the same application ID replaces the installed "
            "copy as one verified transaction and keeps the old version if "
            "the swap fails.",
            v->sideload_installed
                ? (v->sideload_confirm_pending ? "Confirm upgrade"
                                               : "Review upgrade")
            : (v->sideload_confirm_pending ? "Confirm install"
                                           : "Review and install"),
            OS_SETTINGS_CMD_SIDELOAD_INSTALL, 0,
            !v->sideload_ready
                ? OS_SETTINGS_ROW_FLAG_DISABLED
                : OS_SETTINGS_ROW_FLAG_ACCENT);
        os_settings_page_section(page, "Installed applications",
            "Applications installed by the App Manager from approved capsules.");
        if (!v->installed_count) {
            os_settings_page_info(page,
                "No sideloaded applications are installed.");
        } else {
            for (uint32_t i = 0; i < v->installed_count &&
                                 i < OS_SETTINGS_MAX_INSTALLED; ++i) {
                const os_settings_list_item_t *app = &v->installed_items[i];
                os_settings_page_selectable(page,
                    app->title && app->title[0] ? app->title : "Installed app",
                    app->detail ? app->detail : "",
                    i == v->installed_selected,
                    OS_SETTINGS_CMD_SIDELOAD_SELECT, (int32_t)i);
            }
        }
        os_settings_page_action(page, "Launch selected application",
            "Start the selected installed application.",
            "Launch", OS_SETTINGS_CMD_SIDELOAD_LAUNCH, 0,
            v->installed_count ? OS_SETTINGS_ROW_FLAG_ACCENT
                               : (OS_SETTINGS_ROW_FLAG_DISABLED |
                                  OS_SETTINGS_ROW_FLAG_ACCENT));
        os_settings_page_action(page, "Remove selected application",
            "The first press asks for confirmation; the second removes it.",
            v->sideload_remove_pending ? "Confirm removal" : "Remove",
            OS_SETTINGS_CMD_SIDELOAD_REMOVE, 0,
            v->installed_count ? OS_SETTINGS_ROW_FLAG_DANGER
                               : (OS_SETTINGS_ROW_FLAG_DISABLED |
                                  OS_SETTINGS_ROW_FLAG_DANGER));
        os_settings_page_info(page,
            "Publisher authenticity is not verified. Source packages, "
            "signatures and an app store are not supported.");
        break;
    case OS_SETTINGS_PANEL_DEFAULT_APPS:
        os_settings_page_section(page, "Default applications",
            "The selected application opens files of the chosen type.");
        os_settings_page_stepper(page, "File type",
            "Supported data types are text/plain and image/bmp.",
            v->handler_type == OS_DESKTOP_DATA_TYPE_TEXT_PLAIN
                ? "Text (text/plain)" : "Image (image/bmp)",
            OS_SETTINGS_CMD_HANDLER_TYPE_STEP, 0);
        os_settings_page_stepper(page, "Open with",
            "Only applications that declare the open action for this type are "
            "offered.",
            v->handler_known && v->handler_app_name && v->handler_app_name[0]
                ? v->handler_app_name : "Unavailable",
            OS_SETTINGS_CMD_HANDLER_APP_STEP,
            v->handler_known ? 0U : OS_SETTINGS_ROW_FLAG_DISABLED);
        os_settings_page_action(page, "Set as default",
            "Save the selected handler for this data type.", "Apply",
            OS_SETTINGS_CMD_HANDLER_APPLY, 0,
            v->handler_known ? OS_SETTINGS_ROW_FLAG_ACCENT
                             : (OS_SETTINGS_ROW_FLAG_DISABLED |
                                OS_SETTINGS_ROW_FLAG_ACCENT));
        os_settings_page_action(page, "Restore system default",
            "Return to the built-in handler for this data type.", "Reset",
            OS_SETTINGS_CMD_HANDLER_RESET, 0,
            v->handler_known ? 0U : OS_SETTINGS_ROW_FLAG_DISABLED);
        break;
    case OS_SETTINGS_PANEL_SHORTCUTS: {
        const char *slot_name = v->shortcut_action_name &&
                                v->shortcut_action_name[0]
            ? v->shortcut_action_name : "Unavailable";
        os_settings_page_section(page, "Shortcut",
            "Choose an action, a key and its modifiers, then apply.");
        os_settings_page_stepper(page, "Action",
            "The lock screen shortcut is reserved and cannot be edited.",
            os_settings_pool_format(page, "%u of %u: %s",
                v->shortcut_slot + 1U, DESKTOP_SHORTCUT_BINDING_COUNT,
                slot_name),
            OS_SETTINGS_CMD_SHORTCUT_SLOT_STEP, 0);
        os_settings_page_stepper(page, "Key",
            "Move through supported physical Linux key codes.",
            v->shortcut_key_name && v->shortcut_key_name[0]
                ? v->shortcut_key_name : "Unavailable",
            OS_SETTINGS_CMD_SHORTCUT_KEY_STEP,
            (!v->shortcut_known || v->shortcut_locked)
                ? OS_SETTINGS_ROW_FLAG_DISABLED : 0U);
        {
            static const char *const modifiers[4] = {
                "Shift", "Ctrl", "Alt", "Windows key",
            };
            for (uint32_t i = 0; i < 4; ++i) {
                os_settings_page_toggle(page, modifiers[i],
                    "Hold this modifier together with the chosen key.",
                    (v->shortcut_modifiers & (1U << i)) != 0,
                    OS_SETTINGS_CMD_SHORTCUT_MODIFIER, (int32_t)i,
                    (!v->shortcut_known || v->shortcut_locked)
                        ? OS_SETTINGS_ROW_FLAG_DISABLED : 0U);
            }
        }
        os_settings_page_action(page, "Save shortcut",
            "Ask the desktop session to bind this chord.", "Apply",
            OS_SETTINGS_CMD_SHORTCUT_APPLY, 0,
            (!v->shortcut_known || v->shortcut_locked)
                ? (OS_SETTINGS_ROW_FLAG_DISABLED | OS_SETTINGS_ROW_FLAG_ACCENT)
                : OS_SETTINGS_ROW_FLAG_ACCENT);
        os_settings_page_action(page, "Clear shortcut",
            "Remove the binding for this action.", "Clear",
            OS_SETTINGS_CMD_SHORTCUT_CLEAR, 0,
            (!v->shortcut_known || v->shortcut_locked)
                ? OS_SETTINGS_ROW_FLAG_DISABLED
                : OS_SETTINGS_ROW_FLAG_DANGER);
        os_settings_page_action(page, "Reset all shortcuts",
            "Restore every configurable shortcut to its default.", "Reset all",
            OS_SETTINGS_CMD_SHORTCUT_RESET, 0,
            v->shortcut_known ? 0U : OS_SETTINGS_ROW_FLAG_DISABLED);
        break;
    }
    case OS_SETTINGS_PANEL_SESSION_PASSWORD: {
        const char *state = "Unavailable";
        if (v->session_lock_known) {
            switch (v->session_lock_state) {
            case OS_DESKTOP_SESSION_LOCK_PERSISTENT:
                state = "Saved to /data"; break;
            case OS_DESKTOP_SESSION_LOCK_TEMPORARY:
                state = "Stored until restart"; break;
            case OS_DESKTOP_SESSION_LOCK_STORAGE_ERROR:
                state = "Storage error"; break;
            case OS_DESKTOP_SESSION_LOCK_UNCONFIGURED:
                state = "Not set"; break;
            default: state = "Not set"; break;
            }
        }
        os_settings_page_value(page, "Password status",
            "The lock screen verifies the current password and saves the new "
            "one.", state);
        os_settings_page_action(page, "Change session password",
            "Continue in the secure lock screen.", "Change password",
            OS_SETTINGS_CMD_SESSION_PASSWORD, 0,
            v->session_lock_known ? OS_SETTINGS_ROW_FLAG_ACCENT
                                  : (OS_SETTINGS_ROW_FLAG_DISABLED |
                                     OS_SETTINGS_ROW_FLAG_ACCENT));
        if (v->account_info_known) {
            os_settings_page_value(page, "Account",
                "This is the only local account on this device.",
                v->account_display_name && v->account_display_name[0]
                    ? v->account_display_name : "Local user");
            os_settings_page_value(page, "Username", "", v->account_username &&
                v->account_username[0] ? v->account_username : "user");
            int autologin = (v->account_flags &
                OS_USER_ACCOUNT_FLAG_AUTOLOGIN) != 0;
            os_settings_page_value(page, "Automatic sign-in",
                "Skip the password prompt after restart. Lock, sign out and "
                "password changes still return to the sign-in screen.",
                autologin ? "On" : "Off");
            os_settings_page_action(page, "Automatic sign-in",
                autologin ? "Require the password after restart."
                          : "Sign in to this account without a password.",
                autologin ? "Turn off" : "Turn on",
                OS_SETTINGS_CMD_ACCOUNT_AUTOLOGIN_TOGGLE, 0,
                OS_SETTINGS_ROW_FLAG_ACCENT);
        }
        os_settings_page_action(page, "Sign out",
            "Return to this account's sign-in screen and lock the session. "
            "Applications keep running.",
            "Sign out", OS_SETTINGS_CMD_SIGN_OUT, 0, 0);
        os_settings_page_action(page, "Restart",
            "Close the session, flush storage and restart the computer.",
            "Restart", OS_SETTINGS_CMD_RESTART, 0, OS_SETTINGS_ROW_FLAG_WARNING);
        os_settings_page_action(page, "Power off",
            "Flush storage and turn the computer off.",
            "Power off", OS_SETTINGS_CMD_POWER_OFF, 0,
            OS_SETTINGS_ROW_FLAG_DANGER);
        os_settings_page_info(page,
            "Press Windows + L to open the lock screen. Password changes are "
            "never handled by this Settings page directly.");
        break;
    }
    default:
        break;
    }
}

/* --------------------------------------------------------------- text */

#define OS_SETTINGS_TEXT_LINES_MAX 16U

typedef struct {
    uint32_t start;
    uint32_t length;
} os_settings_text_line_t;

static inline uint32_t os_settings_decode_utf8(const unsigned char **cursor,
                                               const unsigned char *end) {
    const unsigned char *p = *cursor;
    if (p >= end) return 0;
    unsigned char lead = *p++;
    if (lead < 0x80U) {
        *cursor = p;
        return lead;
    }
    unsigned int count = lead >= 0xc2U && lead <= 0xdfU ? 1U
        : lead >= 0xe0U && lead <= 0xefU ? 2U
        : lead >= 0xf0U && lead <= 0xf4U ? 3U : 0U;
    if (!count || p + count > end) {
        *cursor = p;
        return '?';
    }
    uint32_t value = lead & (0x7fU >> (count + 1U));
    for (unsigned int i = 0; i < count; ++i) {
        if ((p[i] & 0xc0U) != 0x80U) {
            *cursor = p;
            return '?';
        }
        value = (value << 6) | (p[i] & 0x3fU);
    }
    *cursor = p + count;
    if ((count == 2U && value < 800U) ||
        (count == 3U && value < 0x10000U) ||
        (value >= 0xd800U && value <= 0xdfffU) || value > 0x10ffffU)
        return '?';
    return value;
}

static inline uint32_t os_settings_measure_text(const char *text,
                                                uint32_t scale) {
    if (!text) return 0;
    const unsigned char *cursor = (const unsigned char *)text;
    const unsigned char *end = cursor;
    while (*end) ++end;
    uint32_t width = 0;
    while (cursor < end && width < 65536U) {
        uint32_t codepoint = os_settings_decode_utf8(&cursor, end);
        if (!codepoint) break;
        width += (uint32_t)os_shell_font_glyph(codepoint)->advance * scale;
    }
    return width;
}

/* Greedy character wrap with break opportunities at spaces.  Computes the
 * same line breaks for layout and rendering.  Returns the unbounded line
 * count; only `capacity` line descriptors are written. */
static inline uint32_t os_settings_text_wrap(const char *text,
                                             int32_t max_width,
                                             uint32_t scale,
                                             os_settings_text_line_t *lines,
                                             uint32_t capacity) {
    if (!text || max_width <= 0) return 0;
    const unsigned char *begin = (const unsigned char *)text;
    const unsigned char *end = begin;
    while (*end) ++end;
    const unsigned char *cursor = begin;
    uint32_t count = 0;
    uint32_t limit = (uint32_t)max_width;
    while (cursor < end) {
        if (*cursor == '\n') {
            if (lines && count < capacity) {
                lines[count].start = (uint32_t)(cursor - begin);
                lines[count].length = 0;
            }
            ++count;
            ++cursor;
            continue;
        }
        while (cursor < end && (*cursor == ' ' || *cursor == '\t'))
            ++cursor;
        if (cursor >= end) break;
        const unsigned char *line_start = cursor;
        const unsigned char *scan = cursor;
        const unsigned char *line_end = cursor;
        const unsigned char *break_start = cursor;
        const unsigned char *break_line_end = cursor;
        int overflow = 0;
        uint32_t width = 0;
        while (scan < end && *scan != '\n') {
            const unsigned char *character_start = scan;
            uint32_t codepoint = os_settings_decode_utf8(&scan, end);
            if (!codepoint) break;
            int is_space = codepoint == ' ' || codepoint == '\t';
            uint32_t advance =
                (uint32_t)os_shell_font_glyph(codepoint)->advance * scale;
            if (width + advance > limit && character_start > line_start) {
                overflow = 1;
                break;
            }
            width += advance;
            if (is_space) {
                break_start = scan;
                break_line_end = character_start;
            } else {
                line_end = scan;
            }
        }
        if (overflow) {
            if (break_start > line_start) {
                scan = break_start;
                line_end = break_line_end;
            } else {
                scan = line_end;
            }
        }
        if (line_end < line_start) line_end = line_start;
        if (lines && count < capacity) {
            lines[count].start = (uint32_t)(line_start - begin);
            lines[count].length = (uint32_t)(line_end - line_start);
        }
        ++count;
        cursor = scan;
        if (overflow) continue;
        if (cursor < end && *cursor == '\n') ++cursor;
        if (cursor <= line_start) break;
    }
    return count;
}

static inline uint32_t os_settings_wrapped_line_count(const char *text,
                                                      int32_t max_width,
                                                      uint32_t scale) {
    uint32_t count = os_settings_text_wrap(text, max_width, scale, NULL, 0);
    return count > OS_SETTINGS_TEXT_LINES_MAX ? OS_SETTINGS_TEXT_LINES_MAX
                                              : count;
}

static inline void os_settings_draw_text_range(os_fluent2_canvas_t *canvas,
                                               const char *text,
                                               uint32_t start, uint32_t length,
                                               int32_t x, int32_t y,
                                               uint32_t scale, uint32_t color,
                                               int32_t clip_y0, int32_t clip_y1,
                                               int32_t clip_x1) {
    if (!canvas || !canvas->pixels || !text || !scale) return;
    if (clip_y0 < 0) clip_y0 = 0;
    if (clip_y1 > (int32_t)canvas->height) clip_y1 = (int32_t)canvas->height;
    if (clip_x1 > (int32_t)canvas->width) clip_x1 = (int32_t)canvas->width;
    if (clip_y0 >= clip_y1 || x >= clip_x1) return;
    const unsigned char *begin = (const unsigned char *)text + start;
    const unsigned char *end = begin + length;
    uint32_t cell = OS_SHELL_FONT_HEIGHT * scale;
    if (y + (int32_t)cell <= clip_y0 || y >= clip_y1) return;
    const unsigned char *cursor = begin;
    int32_t pen = x;
    while (cursor < end && pen < clip_x1) {
        uint32_t codepoint = os_settings_decode_utf8(&cursor, end);
        if (!codepoint) break;
        const os_shell_glyph_t *glyph = os_shell_font_glyph(codepoint);
        int32_t glyph_x = pen + (int32_t)glyph->left * (int32_t)scale;
        for (uint32_t row = 0; row < OS_SHELL_FONT_HEIGHT; ++row) {
            for (uint32_t col = 0; col < glyph->width; ++col) {
                uint32_t sample = row * glyph->width + col;
                uint8_t packed =
                    os_shell_glyph_coverage[glyph->offset + sample / 2U];
                uint32_t coverage =
                    ((packed >> ((sample & 1U) * 4U)) & 15U) * 17U;
                if (!coverage) continue;
                for (uint32_t sy = 0; sy < scale; ++sy) {
                    int32_t py = y + (int32_t)(row * scale + sy);
                    if (py < clip_y0 || py >= clip_y1) continue;
                    for (uint32_t sx = 0; sx < scale; ++sx) {
                        int32_t px = glyph_x +
                            (int32_t)(col * scale + sx);
                        if (px < 0 || px >= clip_x1) continue;
                        os_fluent2_blend_pixel(canvas, px, py, color,
                                               coverage);
                    }
                }
            }
        }
        pen += (int32_t)glyph->advance * (int32_t)scale;
    }
}

static inline uint32_t os_settings_draw_wrapped(os_fluent2_canvas_t *canvas,
                                                const char *text, int32_t x,
                                                int32_t y, int32_t max_width,
                                                uint32_t scale, uint32_t color,
                                                int32_t clip_y0, int32_t clip_y1,
                                                int32_t clip_x1) {
    if (!text || max_width <= 0) return 0;
    os_settings_text_line_t lines[OS_SETTINGS_TEXT_LINES_MAX];
    uint32_t count = os_settings_text_wrap(text, max_width, scale, lines,
        OS_SETTINGS_TEXT_LINES_MAX);
    if (count > OS_SETTINGS_TEXT_LINES_MAX) count = OS_SETTINGS_TEXT_LINES_MAX;
    for (uint32_t i = 0; i < count; ++i)
        os_settings_draw_text_range(canvas, text, lines[i].start,
            lines[i].length, x,
            y + (int32_t)(i * OS_SHELL_FONT_HEIGHT * scale),
            scale, color, clip_y0, clip_y1, clip_x1);
    return count;
}

/* ----------------------------------------------------------- row layout */

typedef struct {
    uint32_t height;
    int is_card;
    int32_t x, y, w, h;
    int32_t pad;
    int32_t title_x, title_y, title_w;
    int32_t title_h;
    int32_t desc_x, desc_y, desc_w;
    int32_t desc_h;
    int32_t text_x, text_y, text_w, text_h, text_bottom;
    int32_t value_x, value_y, value_w;
    int32_t value_h;
    int32_t control_x, control_y, control_w, control_h;
    int32_t stepper_x, stepper_y, stepper_w, stepper_h;
    int32_t choice_y;
    int32_t progress_y;
    int controls_right;
    uint32_t title_lines, desc_lines, value_lines;
} os_settings_row_layout_t;

static inline int32_t os_settings_width_measure(const char *text,
                                                int32_t fallback) {
    int32_t width = (int32_t)os_settings_measure_text(text, 1);
    return width > 0 ? width : fallback;
}

static inline void os_settings_row_layout(const os_settings_row_t *row,
                                          int32_t x, int32_t y, uint32_t width,
                                          os_settings_row_layout_t *out) {
    if (!out) return;
    for (uint32_t i = 0; i < sizeof(*out); ++i) ((uint8_t *)out)[i] = 0;
    if (!row) return;
    const uint32_t pad = row->kind == OS_SETTINGS_ROW_SECTION ? 0U
                        : row->kind == OS_SETTINGS_ROW_INFO ? 12U : 16U;
    const int is_card = row->kind != OS_SETTINGS_ROW_SECTION;
    out->is_card = is_card;
    out->x = x;
    out->y = y;
    out->w = (int32_t)width;
    out->pad = (int32_t)pad;
    out->title_x = x + (is_card ? (int32_t)pad : 4);
    out->text_x = out->title_x;
    out->title_w = (int32_t)width - (is_card ? (int32_t)(2 * pad) : 8);
    out->title_y = y + (is_card ? (int32_t)pad : 10);
    out->text_y = out->title_y;

    uint32_t title_scale = 1U;
    int32_t title_width = out->title_w;
    int32_t control_w = 0;
    int32_t control_h = 0;
    int controls_right = 0;

    if (row->kind == OS_SETTINGS_ROW_TOGGLE) {
        control_w = 48;
        control_h = 26;
        controls_right = 1;
    } else if (row->kind == OS_SETTINGS_ROW_ACTION) {
        const char *label = row->action && row->action[0]
            ? row->action : row->title;
        int32_t button_w = os_settings_width_measure(label, 48) + 32;
        if (button_w < 96) button_w = 96;
        if (button_w > 200) button_w = 200;
        if (button_w > out->title_w - 80) button_w = out->title_w - 80;
        if (button_w < 72) button_w = 72;
        control_w = button_w;
        control_h = 40;
        controls_right = 1;
    } else if (row->kind == OS_SETTINGS_ROW_SELECTABLE) {
        control_w = 24;
        control_h = 20;
        controls_right = 1;
    } else if (row->kind == OS_SETTINGS_ROW_STEPPER) {
        int32_t value_w = os_settings_width_measure(row->value, 48);
        if (value_w < 72) value_w = 72;
        if (value_w > 200) value_w = 200;
        control_w = 40 + 8 + value_w + 8 + 40;
        control_h = 44;
        controls_right = (int32_t)width >= 520;
    }
    if (controls_right) title_width -= control_w + 16;
    if (title_width < 80) title_width = 80;
    out->title_w = title_width;

    uint32_t title_lines = os_settings_wrapped_line_count(
        row->title, title_width, title_scale);
    uint32_t desc_lines = os_settings_wrapped_line_count(
        row->description, title_width, 1U);
    out->title_lines = title_lines;
    out->desc_lines = desc_lines;
    out->title_h = (int32_t)(title_lines * OS_SHELL_FONT_HEIGHT);
    out->desc_y = out->title_y + out->title_h + (title_lines ? 2 : 0);
    out->desc_h = (int32_t)(desc_lines * OS_SHELL_FONT_HEIGHT);
    out->desc_x = out->title_x;
    out->desc_w = title_width;
    out->text_h = out->title_h + (title_lines ? 2 : 0) + out->desc_h;
    out->text_bottom = out->text_y + out->text_h;

    if (row->kind == OS_SETTINGS_ROW_SECTION) {
        out->height = (uint32_t)(10 + out->text_h + 6);
        out->h = (int32_t)out->height;
        return;
    }
    if (row->kind == OS_SETTINGS_ROW_INFO) {
        int32_t info_width = (int32_t)width - 28;
        if (info_width < 60) info_width = 60;
        uint32_t info_lines = os_settings_wrapped_line_count(
            row->title, info_width, 1U);
        out->title_x = x + 16;
        out->title_w = info_width;
        out->text_x = out->title_x;
        out->title_lines = info_lines;
        out->title_h = (int32_t)(info_lines * OS_SHELL_FONT_HEIGHT);
        out->text_h = out->title_h;
        out->text_bottom = out->text_y + out->text_h;
        out->height = (uint32_t)(out->title_h + 24);
        out->h = (int32_t)out->height;
        return;
    }

    out->control_w = control_w;
    out->control_h = control_h;
    out->controls_right = controls_right;

    if (row->kind == OS_SETTINGS_ROW_TOGGLE) {
        out->control_x = x + (int32_t)width - out->pad - control_w;
        out->control_y = out->text_y +
            (out->text_h > control_h ? (out->text_h - control_h) / 2 : 0);
        out->height = (uint32_t)(2 * pad +
            (out->text_h > control_h ? out->text_h : control_h));
    } else if (row->kind == OS_SETTINGS_ROW_ACTION) {
        out->control_x = x + (int32_t)width - out->pad - control_w;
        out->control_y = out->text_y +
            (out->text_h > control_h ? (out->text_h - control_h) / 2 : 0);
        out->height = (uint32_t)(2 * pad +
            (out->text_h > control_h ? out->text_h : control_h));
    } else if (row->kind == OS_SETTINGS_ROW_SELECTABLE) {
        out->control_x = x + (int32_t)width - out->pad - control_w;
        out->control_y = out->text_y +
            (out->text_h > control_h ? (out->text_h - control_h) / 2 : 0);
        out->height = (uint32_t)(2 * pad +
            (out->text_h > control_h ? out->text_h : control_h));
    } else if (row->kind == OS_SETTINGS_ROW_STEPPER) {
        out->control_w = control_w;
        if (controls_right) {
            out->stepper_x = x + (int32_t)width - out->pad - control_w;
            out->stepper_y = out->text_y +
                (out->text_h > 44 ? (out->text_h - 44) / 2 : 0);
            out->stepper_w = control_w;
            out->stepper_h = 44;
            out->height = (uint32_t)(2 * pad +
                (out->text_h > 44 ? out->text_h : 44));
        } else {
            out->stepper_x = x + out->pad;
            out->stepper_y = out->text_y + out->text_h + 8;
            out->stepper_w = (int32_t)width - 2 * out->pad;
            out->stepper_h = 44;
            out->height = (uint32_t)(2 * pad + out->text_h + 8 + 44);
        }
        out->control_x = out->stepper_x;
        out->control_y = out->stepper_y;
        out->control_w = out->stepper_w;
        out->control_h = 44;
    } else if (row->kind == OS_SETTINGS_ROW_CHOICE) {
        uint32_t choices = row->option_count;
        if (choices > OS_SETTINGS_MAX_OPTIONS) choices = OS_SETTINGS_MAX_OPTIONS;
        out->choice_y = out->text_y + out->text_h + 8;
        out->height = (uint32_t)(2 * pad + out->text_h + 8 +
                                 (int32_t)(choices * 44));
    } else if (row->kind == OS_SETTINGS_ROW_VALUE) {
        uint32_t value_lines = os_settings_wrapped_line_count(
            row->value, out->title_w, 1U);
        out->value_lines = value_lines;
        out->value_x = out->text_x;
        out->value_y = out->text_y + out->text_h + 4;
        out->value_w = out->title_w;
        out->value_h = (int32_t)(value_lines * OS_SHELL_FONT_HEIGHT);
        out->height = (uint32_t)(2 * pad + out->text_h + 4 + out->value_h);
    } else if (row->kind == OS_SETTINGS_ROW_PROGRESS) {
        uint32_t value_lines = os_settings_wrapped_line_count(
            row->value, out->title_w, 1U);
        out->value_lines = value_lines;
        out->value_x = out->text_x;
        out->value_y = out->text_y + out->text_h + 4;
        out->value_w = out->title_w;
        out->value_h = (int32_t)(value_lines * OS_SHELL_FONT_HEIGHT);
        out->progress_y = out->value_y + out->value_h + 6;
        out->height = (uint32_t)(2 * pad + out->text_h + 4 + out->value_h +
                                 6 + 4);
    } else {
        out->height = (uint32_t)(2 * pad + out->text_h);
    }
    out->h = (int32_t)out->height;
}

static inline int os_settings_row_fully_visible(
        const os_settings_row_layout_t *layout, int32_t clip_y0,
        int32_t clip_y1) {
    if (!layout) return 0;
    return layout->y >= clip_y0 && layout->y + layout->h <= clip_y1;
}

/* ------------------------------------------------------------- icons */

static inline void os_settings_icon_ring(os_fluent2_canvas_t *canvas,
                                         int32_t cx, int32_t cy,
                                         int32_t diameter, uint32_t thickness,
                                         uint32_t color, uint32_t hole) {
    if (diameter <= (int32_t)(2 * thickness)) return;
    os_fluent2_fill_circle(canvas, cx - diameter / 2, cy - diameter / 2,
                           (uint32_t)diameter, color);
    os_fluent2_fill_circle(canvas, cx - diameter / 2 + (int32_t)thickness,
                           cy - diameter / 2 + (int32_t)thickness,
                           (uint32_t)(diameter - 2 * (int32_t)thickness), hole);
}

static inline void os_settings_draw_icon_tile(os_fluent2_canvas_t *canvas,
                                              int32_t x, int32_t y,
                                              uint32_t size, uint32_t tile_color,
                                              uint32_t icon) {
    if (!canvas || !size) return;
    os_fluent2_fill_circle(canvas, x, y, size, tile_color);
    int32_t cx = x + (int32_t)size / 2;
    int32_t cy = y + (int32_t)size / 2;
    int32_t g = (int32_t)(size * 10U / 36U);
    if (g < 6) g = 6;
    uint32_t t = size >= 34U ? 3U : 2U;
    const uint32_t white = 0xffffffffU;
    switch (icon) {
    case OS_SETTINGS_ICON_MONITOR:
        os_fluent2_stroke_round_rect(canvas, cx - g, cy - g, (uint32_t)(2 * g),
            (uint32_t)((g * 3) / 2), 2, t, white);
        os_fluent2_draw_line(canvas, cx, cy - g + (g * 3) / 2, cx, cy + g - 2,
                             t, white);
        os_fluent2_draw_line(canvas, cx - g / 2, cy + g - 1, cx + g / 2,
                             cy + g - 1, t, white);
        break;
    case OS_SETTINGS_ICON_DISPLAYS:
        os_fluent2_stroke_round_rect(canvas, cx - g, cy - g + 2,
            (uint32_t)((g * 3) / 2), (uint32_t)g, 2, t, white);
        os_fluent2_stroke_round_rect(canvas, cx - g / 2, cy - g,
            (uint32_t)((g * 3) / 2), (uint32_t)g, 2, t, white);
        break;
    case OS_SETTINGS_ICON_FONT:
    case OS_SETTINGS_ICON_LANGUAGE: {
        const char *letter = "A";
        int32_t width = (int32_t)os_settings_measure_text(letter, 1);
        os_settings_draw_text_range(canvas, letter, 0, 1, cx - width / 2,
            cy - (int32_t)OS_SHELL_FONT_HEIGHT / 2, 1, white,
            cy - g - 6, cy + g + 6, cx + g + 6);
        break;
    }
    case OS_SETTINGS_ICON_WINDOW:
        os_fluent2_stroke_round_rect(canvas, cx - g, cy - g, (uint32_t)(2 * g),
            (uint32_t)(2 * g), 2, t, white);
        os_fluent2_fill_rect(canvas, cx - g + (int32_t)t, cy - g + 2 * (int32_t)t,
            (uint32_t)(2 * g - 2 * (int32_t)t), t, white);
        break;
    case OS_SETTINGS_ICON_IMAGE:
        os_fluent2_stroke_round_rect(canvas, cx - g, cy - g, (uint32_t)(2 * g),
            (uint32_t)(2 * g), 2, t, white);
        os_fluent2_fill_circle(canvas, cx + g / 2, cy - g / 2, t * 2, white);
        os_fluent2_draw_line(canvas, cx - g + 3, cy + g - 3, cx - 2, cy - g / 2,
                             t, white);
        os_fluent2_draw_line(canvas, cx - 2, cy - g / 2, cx + g - 3,
                             cy + g - 3, t, white);
        break;
    case OS_SETTINGS_ICON_PALETTE:
        os_settings_icon_ring(canvas, cx, cy, 2 * g, t, white, tile_color);
        os_fluent2_fill_circle(canvas, cx - g / 2, cy - g / 3, t * 2, white);
        os_fluent2_fill_circle(canvas, cx + g / 3, cy - g / 2, t * 2, white);
        os_fluent2_fill_circle(canvas, cx + g / 2, cy + g / 3, t * 2, white);
        break;
    case OS_SETTINGS_ICON_DOCK:
        os_fluent2_stroke_round_rect(canvas, cx - g, cy - g, (uint32_t)(2 * g),
            (uint32_t)(2 * g), 2, t, white);
        os_fluent2_fill_rect(canvas, cx - g + (int32_t)t, cy + g - 3 * (int32_t)t,
            (uint32_t)(2 * g - 2 * (int32_t)t), 2 * t, white);
        break;
    case OS_SETTINGS_ICON_BELL:
        os_fluent2_fill_round_rect(canvas, cx - g / 2, cy - g, (uint32_t)g,
            (uint32_t)((g * 3) / 2), (uint32_t)(g / 2), white);
        os_fluent2_fill_rect(canvas, cx - g, cy + g / 2, (uint32_t)(2 * g), t,
                             white);
        os_fluent2_fill_circle(canvas, cx - t, cy + g / 2 + (int32_t)t,
                               2 * t, white);
        os_fluent2_fill_circle(canvas, cx - t, cy - g - (int32_t)t, 2 * t,
                               white);
        break;
    case OS_SETTINGS_ICON_CLIPBOARD:
        os_fluent2_stroke_round_rect(canvas, cx - g, cy - g, (uint32_t)(2 * g),
            (uint32_t)(2 * g), 2, t, white);
        os_fluent2_fill_rect(canvas, cx - g / 2, cy - g - (int32_t)t,
            (uint32_t)g, 2 * t, white);
        os_fluent2_draw_line(canvas, cx - g / 2, cy, cx + g / 2, cy, t, white);
        os_fluent2_draw_line(canvas, cx - g / 2, cy + g / 2, cx + g / 2,
                             cy + g / 2, t, white);
        break;
    case OS_SETTINGS_ICON_SPEAKER:
        os_fluent2_fill_rect(canvas, cx - g, cy - g / 3, (uint32_t)g,
            (uint32_t)((2 * g) / 3), white);
        os_fluent2_fill_rect(canvas, cx - g / 2, cy - (2 * g) / 3, 2 * t,
            (uint32_t)((4 * g) / 3), white);
        os_fluent2_fill_rect(canvas, cx + g / 2, cy - g / 3, t,
            (uint32_t)((2 * g) / 3), white);
        os_fluent2_fill_rect(canvas, cx + g - (int32_t)t, cy - (2 * g) / 3, t,
            (uint32_t)((4 * g) / 3), white);
        break;
    case OS_SETTINGS_ICON_GLOBE:
        os_settings_icon_ring(canvas, cx, cy, 2 * g, t, white, tile_color);
        os_fluent2_fill_rect(canvas, cx - g + (int32_t)t, cy - (int32_t)(t / 2),
            (uint32_t)(2 * g - 2 * (int32_t)t), t, white);
        os_fluent2_fill_rect(canvas, cx - (int32_t)(t / 2), cy - g + (int32_t)t,
            t, (uint32_t)(2 * g - 2 * (int32_t)t), white);
        break;
    case OS_SETTINGS_ICON_WIFI:
        os_fluent2_fill_round_rect(canvas, cx - g, cy - g, (uint32_t)(2 * g),
                                   t + 1, t, white);
        os_fluent2_fill_round_rect(canvas, cx - (g * 2) / 3, cy - g / 2,
                                   (uint32_t)((g * 4) / 3), t + 1, t, white);
        os_fluent2_fill_round_rect(canvas, cx - g / 3, cy, (uint32_t)((g * 2) / 3),
                                   t + 1, t, white);
        os_fluent2_fill_circle(canvas, cx - (int32_t)t, cy + g / 2, 2 * t, white);
        break;
    case OS_SETTINGS_ICON_BLUETOOTH:
        os_fluent2_draw_line(canvas, cx, cy - g, cx, cy + g, t, white);
        os_fluent2_draw_line(canvas, cx, cy - g, cx + g / 2, cy - g / 2, t, white);
        os_fluent2_draw_line(canvas, cx + g / 2, cy - g / 2, cx, cy, t, white);
        os_fluent2_draw_line(canvas, cx, cy, cx + g / 2, cy + g / 2, t, white);
        os_fluent2_draw_line(canvas, cx + g / 2, cy + g / 2, cx, cy + g, t, white);
        break;
    case OS_SETTINGS_ICON_PRINTER:
        os_fluent2_stroke_round_rect(canvas, cx - g, cy - g / 3,
            (uint32_t)(2 * g), (uint32_t)g, 2, t, white);
        os_fluent2_fill_rect(canvas, cx - g / 2, cy - g, (uint32_t)g,
            (uint32_t)((2 * g) / 3), white);
        os_fluent2_fill_rect(canvas, cx - g / 2, cy + (g * 2) / 3, (uint32_t)g,
            (uint32_t)((2 * g) / 3), white);
        os_fluent2_fill_circle(canvas, cx + g / 2, cy + g / 6, 2 * t, white);
        break;
    case OS_SETTINGS_ICON_USB:
        os_fluent2_draw_line(canvas, cx, cy - g, cx, cy + g, t, white);
        os_fluent2_draw_line(canvas, cx, cy - g, cx + g / 2, cy - g / 2, t, white);
        os_fluent2_draw_line(canvas, cx, cy - g, cx - g / 2, cy - g / 2, t, white);
        os_fluent2_fill_circle(canvas, cx - t, cy + g - t, 2 * t, white);
        break;
    case OS_SETTINGS_ICON_MOUSE:
        os_fluent2_stroke_round_rect(canvas, cx - g / 2, cy - g, (uint32_t)g,
            (uint32_t)(2 * g), (uint32_t)(g / 2), t, white);
        os_fluent2_draw_line(canvas, cx, cy - g + 3, cx, cy, t, white);
        break;
    case OS_SETTINGS_ICON_KEYBOARD:
        os_fluent2_stroke_round_rect(canvas, cx - g, cy - g / 2,
            (uint32_t)(2 * g), (uint32_t)g, 2, t, white);
        for (uint32_t row = 0; row < 2; ++row)
            for (uint32_t column = 0; column < 3; ++column)
                os_fluent2_fill_rect(canvas,
                    cx - g + 3 + (int32_t)(column * (g - 1)),
                    cy - g / 2 + 3 + (int32_t)(row * (g / 2)),
                    t, t, white);
        break;
    case OS_SETTINGS_ICON_TOUCH:
        os_settings_icon_ring(canvas, cx, cy, 2 * g, t, white, tile_color);
        os_fluent2_fill_circle(canvas, cx - (int32_t)t, cy - (int32_t)t, 2 * t,
                               white);
        break;
    case OS_SETTINGS_ICON_PEN:
        os_fluent2_draw_line(canvas, cx - g / 2, cy + g, cx + g / 2, cy - g,
                             t + 1, white);
        os_fluent2_draw_line(canvas, cx + g / 2, cy - g, cx + g, cy - g, t,
                             white);
        os_fluent2_draw_line(canvas, cx - g / 2, cy + g, cx - g, cy + g / 3, t,
                             white);
        break;
    case OS_SETTINGS_ICON_CLOCK:
        os_settings_icon_ring(canvas, cx, cy, 2 * g, t, white, tile_color);
        os_fluent2_draw_line(canvas, cx, cy, cx, cy - g / 2, t, white);
        os_fluent2_draw_line(canvas, cx, cy, cx + g / 3, cy, t, white);
        break;
    case OS_SETTINGS_ICON_POWER:
        os_settings_icon_ring(canvas, cx, cy, 2 * g, t, white, tile_color);
        os_fluent2_fill_rect(canvas, cx - (int32_t)(t / 2), cy - g - 1,
                             t, t * 2 + 2, tile_color);
        os_fluent2_draw_line(canvas, cx, cy - g, cx, cy - g / 3, t, white);
        break;
    case OS_SETTINGS_ICON_BATTERY:
        os_fluent2_stroke_round_rect(canvas, cx - g, cy - g / 2,
            (uint32_t)(2 * g), (uint32_t)g, 2, t, white);
        os_fluent2_fill_rect(canvas, cx - g + 2 * (int32_t)t,
            cy - g / 2 + (int32_t)t, (uint32_t)g,
            (uint32_t)(g - 2 * (int32_t)t), white);
        os_fluent2_fill_rect(canvas, cx + g, cy - g / 4, 2 * t, (uint32_t)(g / 2),
                             white);
        break;
    case OS_SETTINGS_ICON_MOON:
        os_fluent2_fill_circle(canvas, cx - g, cy - g, (uint32_t)(2 * g), white);
        os_fluent2_fill_circle(canvas, cx - g / 2, cy - g - g / 3,
                               (uint32_t)((g * 3) / 2), tile_color);
        break;
    case OS_SETTINGS_ICON_STORAGE:
        os_fluent2_stroke_round_rect(canvas, cx - g, cy - (g * 3) / 4,
            (uint32_t)(2 * g), (uint32_t)((g * 3) / 2), 2, t, white);
        os_fluent2_draw_line(canvas, cx - g + (int32_t)t, cy, cx + g - (int32_t)t,
                             cy, t, white);
        os_fluent2_fill_circle(canvas, cx + g - 3 * (int32_t)t, cy + g / 3,
                               2 * t, white);
        break;
    case OS_SETTINGS_ICON_APPS: {
        int32_t side = g - (int32_t)t;
        if (side < 3) side = 3;
        os_fluent2_fill_round_rect(canvas, cx - g, cy - g, (uint32_t)side,
                                   (uint32_t)side, 2, white);
        os_fluent2_fill_round_rect(canvas, cx - g + side + (int32_t)t, cy - g,
                                   (uint32_t)side, (uint32_t)side, 2, white);
        os_fluent2_fill_round_rect(canvas, cx - g, cy - g + side + (int32_t)t,
                                   (uint32_t)side, (uint32_t)side, 2, white);
        os_fluent2_fill_round_rect(canvas, cx - g + side + (int32_t)t,
                                   cy - g + side + (int32_t)t, (uint32_t)side,
                                   (uint32_t)side, 2, white);
        break;
    }
    case OS_SETTINGS_ICON_INSTALL:
        os_fluent2_draw_line(canvas, cx, cy - g, cx, cy + g / 2, t, white);
        os_fluent2_draw_line(canvas, cx, cy + g / 2, cx - g / 2, cy, t, white);
        os_fluent2_draw_line(canvas, cx, cy + g / 2, cx + g / 2, cy, t, white);
        os_fluent2_draw_line(canvas, cx - g, cy + g, cx + g, cy + g, t, white);
        break;
    case OS_SETTINGS_ICON_LINK:
        os_fluent2_stroke_round_rect(canvas, cx - g, cy - g / 2,
            (uint32_t)((g * 4) / 3), (uint32_t)((g * 3) / 4),
            (uint32_t)((g * 3) / 8), t, white);
        os_fluent2_stroke_round_rect(canvas, cx - g / 3, cy - g / 2,
            (uint32_t)((g * 4) / 3), (uint32_t)((g * 3) / 4),
            (uint32_t)((g * 3) / 8), t, white);
        break;
    case OS_SETTINGS_ICON_PLAY:
        for (int32_t i = 0; i < 2 * g; ++i)
            os_fluent2_fill_rect(canvas, cx - g + i,
                cy - ((2 * g - i) / 2), 1, (uint32_t)(2 * g - i), white);
        break;
    case OS_SETTINGS_ICON_UPDATE:
        os_fluent2_draw_line(canvas, cx - g / 2, cy - g, cx - g / 2, cy + g,
                             t, white);
        os_fluent2_draw_line(canvas, cx - g / 2, cy - g, cx - g, cy - g / 2, t,
                             white);
        os_fluent2_draw_line(canvas, cx - g / 2, cy - g, cx, cy - g / 2, t,
                             white);
        os_fluent2_draw_line(canvas, cx + g / 2, cy + g, cx + g / 2, cy - g,
                             t, white);
        os_fluent2_draw_line(canvas, cx + g / 2, cy + g, cx + g, cy + g / 2, t,
                             white);
        os_fluent2_draw_line(canvas, cx + g / 2, cy + g, cx, cy + g / 2, t,
                             white);
        break;
    case OS_SETTINGS_ICON_SHIELD:
        os_fluent2_fill_round_rect(canvas, cx - g, cy - g, (uint32_t)(2 * g),
            (uint32_t)((g * 4) / 3), 3, white);
        for (int32_t i = 0; i < g; ++i)
            os_fluent2_fill_rect(canvas, cx - (g - i), cy + g / 3 + i,
                (uint32_t)(2 * (g - i)), 1, white);
        break;
    case OS_SETTINGS_ICON_ACCESS:
        os_fluent2_fill_circle(canvas, cx - g / 3, cy - g, (uint32_t)((g * 2) / 3),
                               white);
        os_fluent2_fill_round_rect(canvas, cx - g / 2, cy - g / 2,
            (uint32_t)g, (uint32_t)g, 2, white);
        os_fluent2_draw_line(canvas, cx - g / 3, cy, cx - g, cy + g / 3, t,
                             white);
        os_fluent2_draw_line(canvas, cx + g / 3, cy, cx + g, cy + g / 3, t,
                             white);
        break;
    case OS_SETTINGS_ICON_BACKUP:
        os_fluent2_stroke_round_rect(canvas, cx - g, cy - g / 3,
            (uint32_t)(2 * g), (uint32_t)((g * 4) / 3), 2, t, white);
        os_fluent2_draw_line(canvas, cx, cy + g / 2, cx, cy - g / 2, t, white);
        os_fluent2_draw_line(canvas, cx, cy - g / 2, cx - g / 2, cy, t, white);
        os_fluent2_draw_line(canvas, cx, cy - g / 2, cx + g / 2, cy, t, white);
        break;
    case OS_SETTINGS_ICON_RECOVERY:
        os_settings_icon_ring(canvas, cx, cy, 2 * g, t, white, tile_color);
        os_fluent2_fill_rect(canvas, cx - (int32_t)(t / 2), cy - g - 1,
                             t, t * 2 + 2, tile_color);
        os_fluent2_draw_line(canvas, cx, cy - g, cx, cy - g / 2, t, white);
        os_fluent2_draw_line(canvas, cx, cy - g, cx - g / 3, cy - g / 2, t,
                             white);
        break;
    case OS_SETTINGS_ICON_INFO:
        os_settings_icon_ring(canvas, cx, cy, 2 * g, t, white, tile_color);
        os_fluent2_fill_rect(canvas, cx - (int32_t)(t / 2), cy - g / 4, t,
                             (uint32_t)((g * 3) / 4), white);
        os_fluent2_fill_circle(canvas, cx - (int32_t)t, cy - g / 2, 2 * t,
                               white);
        break;
    case OS_SETTINGS_ICON_CHIP:
        os_fluent2_stroke_round_rect(canvas, cx - (g * 3) / 4, cy - (g * 3) / 4,
            (uint32_t)((g * 3) / 2), (uint32_t)((g * 3) / 2), 2, t, white);
        os_fluent2_fill_rect(canvas, cx - g / 4, cy - g / 4, (uint32_t)(g / 2),
                             (uint32_t)(g / 2), white);
        for (int32_t i = -1; i <= 1; ++i) {
            os_fluent2_draw_line(canvas, cx + i * (g / 2), cy - (g * 3) / 4,
                                 cx + i * (g / 2), cy - g, t, white);
            os_fluent2_draw_line(canvas, cx + i * (g / 2), cy + (g * 3) / 4,
                                 cx + i * (g / 2), cy + g, t, white);
            os_fluent2_draw_line(canvas, cx - (g * 3) / 4, cy + i * (g / 2),
                                 cx - g, cy + i * (g / 2), t, white);
            os_fluent2_draw_line(canvas, cx + (g * 3) / 4, cy + i * (g / 2),
                                 cx + g, cy + i * (g / 2), t, white);
        }
        break;
    case OS_SETTINGS_ICON_LOCK:
        os_settings_icon_ring(canvas, cx, cy - g / 2, g + (int32_t)t, t, white,
                              tile_color);
        os_fluent2_fill_round_rect(canvas, cx - (g * 3) / 4, cy,
            (uint32_t)((g * 3) / 2), (uint32_t)g, 2, white);
        break;
    case OS_SETTINGS_ICON_KEY:
        os_settings_icon_ring(canvas, cx - g / 2, cy - g / 2, g, t, white,
                              tile_color);
        os_fluent2_fill_rect(canvas, cx, cy - (int32_t)(t / 2),
                             (uint32_t)((g * 4) / 3), t, white);
        os_fluent2_fill_rect(canvas, cx + g / 3, cy, t, (uint32_t)(g / 2), white);
        os_fluent2_fill_rect(canvas, cx + (g * 2) / 3, cy, t,
                             (uint32_t)(g / 3), white);
        break;
    default:
        os_fluent2_fill_circle(canvas, cx - (int32_t)t, cy - (int32_t)t, 2 * t,
                               white);
        break;
    }
}

/* ------------------------------------------------------ navigation rows */

#define OS_SETTINGS_NAV_ITEM_HEIGHT 56U
#define OS_SETTINGS_NAV_GROUP_HEIGHT 34U
#define OS_SETTINGS_NAV_ROWS_MAX 64U

typedef struct {
    uint8_t kind;            /* 0 = group header, 1 = category */
    uint8_t category;
    uint8_t group;
    int16_t result_index;    /* index in filtered results, or -1 */
    int32_t y;
    uint32_t height;
} os_settings_nav_row_t;

static inline int os_settings_query_is_empty(const char *query) {
    if (!query) return 1;
    while (*query == ' ' || *query == '\t' || *query == '\n') ++query;
    return *query == '\0';
}

static inline uint32_t os_settings_nav_rows_build(
        const os_settings_modern_view_t *view, os_settings_nav_row_t *rows,
        uint32_t capacity) {
    if (!view) return 0;
    uint8_t results[SETTINGS_CATEGORY_COUNT];
    uint32_t result_count = os_settings_search(view->search_query, results,
                                              SETTINGS_CATEGORY_COUNT);
    int empty = os_settings_query_is_empty(view->search_query);
    uint32_t count = 0;
    int32_t y = 0;
    uint32_t last_group = UINT32_MAX;
    for (uint32_t i = 0; i < result_count; ++i) {
        uint32_t category_index = results[i];
        if (category_index >= SETTINGS_CATEGORY_COUNT) continue;
        const os_settings_category_t *category =
            &g_settings_categories[category_index];
        if (category->group != last_group) {
            last_group = category->group;
            os_settings_nav_row_t row;
            for (uint32_t b = 0; b < sizeof(row); ++b) ((uint8_t *)&row)[b] = 0;
            row.kind = 0;
            row.group = category->group;
            row.result_index = -1;
            row.y = y;
            row.height = OS_SETTINGS_NAV_GROUP_HEIGHT;
            if (rows && count < capacity) rows[count] = row;
            ++count;
            y += (int32_t)OS_SETTINGS_NAV_GROUP_HEIGHT;
        }
        os_settings_nav_row_t row;
        for (uint32_t b = 0; b < sizeof(row); ++b) ((uint8_t *)&row)[b] = 0;
        row.kind = 1;
        row.category = (uint8_t)category_index;
        row.group = category->group;
        row.result_index = empty ? -1 : (int16_t)i;
        row.y = y;
        row.height = OS_SETTINGS_NAV_ITEM_HEIGHT;
        if (rows && count < capacity) rows[count] = row;
        ++count;
        y += (int32_t)OS_SETTINGS_NAV_ITEM_HEIGHT;
    }
    return count;
}

static inline uint32_t os_settings_nav_content_height(
        const os_settings_modern_view_t *view) {
    os_settings_nav_row_t rows[OS_SETTINGS_NAV_ROWS_MAX];
    uint32_t count = os_settings_nav_rows_build(view, rows,
                                                OS_SETTINGS_NAV_ROWS_MAX);
    if (!count) return 0;
    return (uint32_t)(rows[count - 1].y + (int32_t)rows[count - 1].height);
}

static inline uint32_t os_settings_nav_scroll_max(
        const os_settings_modern_view_t *view) {
    os_settings_layout_t layout;
    os_settings_layout(view, &layout);
    if (!layout.nav_visible || !layout.list_h) return 0;
    uint32_t content = os_settings_nav_content_height(view);
    return content > (uint32_t)layout.list_h
        ? content - (uint32_t)layout.list_h : 0;
}

static inline int os_settings_nav_row_selected(
        const os_settings_modern_view_t *view,
        const os_settings_nav_row_t *row) {
    if (!view || !row || row->kind != 1) return 0;
    if (os_settings_query_is_empty(view->search_query))
        return row->category == view->selected_category;
    return row->result_index >= 0 &&
           (uint32_t)row->result_index == view->search_selected;
}

/* Returns a scroll offset that keeps the highlighted navigation row inside
 * the list viewport.  The application stores the result in its view state. */
static inline uint32_t os_settings_nav_scroll_for_selection(
        const os_settings_modern_view_t *view, uint32_t scroll) {
    os_settings_layout_t layout;
    os_settings_layout(view, &layout);
    if (!view || !layout.nav_visible || layout.list_h <= 0) return scroll;
    uint32_t content = os_settings_nav_content_height(view);
    uint32_t maximum = content > (uint32_t)layout.list_h
        ? content - (uint32_t)layout.list_h : 0;
    if (scroll > maximum) scroll = maximum;
    os_settings_nav_row_t rows[OS_SETTINGS_NAV_ROWS_MAX];
    uint32_t count = os_settings_nav_rows_build(view, rows,
                                                OS_SETTINGS_NAV_ROWS_MAX);
    for (uint32_t i = 0; i < count; ++i) {
        if (!os_settings_nav_row_selected(view, &rows[i])) continue;
        int32_t top = rows[i].y - 8;
        int32_t bottom = rows[i].y + (int32_t)rows[i].height + 8;
        if (top < 0) top = 0;
        if ((int32_t)scroll > top) scroll = (uint32_t)top;
        else if (bottom > (int32_t)scroll + layout.list_h)
            scroll = (uint32_t)(bottom - layout.list_h);
        break;
    }
    if (scroll > maximum) scroll = maximum;
    return scroll;
}

/* -------------------------------------------------------- content layout */

typedef struct {
    int has_back;
    int show_status;
    int32_t header_x, header_y;
    int32_t title_x, title_y, title_w;
    uint32_t title_lines;
    int32_t title_h;
    int32_t desc_x, desc_y, desc_w;
    uint32_t desc_lines;
    int32_t desc_h;
    int32_t chip_x, chip_y, chip_w, chip_h;
    int32_t header_bottom;
    int32_t body_x, body_y, body_w, body_h;
    int32_t status_x, status_y;
} os_settings_content_layout_t;

static inline const char *os_settings_status_label(uint8_t status) {
    if (status == OS_SETTINGS_STATUS_UNAVAILABLE) return "Not available";
    if (status == OS_SETTINGS_STATUS_AVAILABLE) return "Available";
    return "Partial";
}

static inline void os_settings_content_layout(
        const os_settings_modern_view_t *view,
        const os_settings_layout_t *layout,
        os_settings_content_layout_t *out) {
    if (!out) return;
    for (uint32_t i = 0; i < sizeof(*out); ++i) ((uint8_t *)out)[i] = 0;
    if (!view || !layout) return;
    uint32_t category_index = view->selected_category;
    if (category_index >= SETTINGS_CATEGORY_COUNT) category_index = 0;
    const os_settings_category_t *category =
        &g_settings_categories[category_index];
    out->has_back = !layout->two_pane && view->pane == 1;
    out->show_status = layout->status_h > 0;
    out->header_x = layout->header_x;
    out->header_y = layout->header_y;
    int32_t back_offset = out->has_back ? layout->back_size + 8 : 0;
    out->title_x = out->header_x + back_offset;
    out->title_y = out->header_y;
    out->title_w = (int32_t)layout->header_w > back_offset
        ? (int32_t)((int32_t)layout->header_w - back_offset) : 80;
    if (out->title_w < 80) out->title_w = 80;
    uint32_t title_lines = os_settings_text_wrap(category->title, out->title_w,
                                                 2U, NULL, 0);
    if (title_lines > OS_SETTINGS_TEXT_LINES_MAX)
        title_lines = OS_SETTINGS_TEXT_LINES_MAX;
    out->title_lines = title_lines;
    out->title_h = (int32_t)(title_lines * OS_SHELL_FONT_HEIGHT * 2U);
    out->desc_x = out->title_x;
    out->desc_y = out->title_y + out->title_h + 8;
    out->desc_w = out->title_w;
    uint32_t desc_lines = os_settings_text_wrap(category->description,
                                                out->desc_w, 1U, NULL, 0);
    if (desc_lines > OS_SETTINGS_TEXT_LINES_MAX)
        desc_lines = OS_SETTINGS_TEXT_LINES_MAX;
    out->desc_lines = desc_lines;
    out->desc_h = (int32_t)(desc_lines * OS_SHELL_FONT_HEIGHT);
    const char *status = os_settings_status_label(category->status);
    out->chip_h = 28;
    out->chip_w = (int32_t)os_settings_measure_text(status, 1U) + 24;
    out->chip_x = out->title_x;
    out->chip_y = out->desc_y + out->desc_h + 8;
    out->header_bottom = out->chip_y + out->chip_h;
    out->body_x = layout->content_x + 8;
    out->body_y = out->header_bottom + 12;
    int32_t content_bottom = layout->content_y + layout->content_h;
    if (out->show_status) {
        out->status_x = layout->content_x + 8;
        out->status_y = content_bottom - layout->status_h;
        content_bottom = out->status_y - 12;
    } else {
        content_bottom = content_bottom - 12;
    }
    out->body_w = layout->content_w > 24 ? layout->content_w - 24U : 0;
    out->body_h = content_bottom > out->body_y
        ? content_bottom - out->body_y : 0;
}

static inline uint32_t os_settings_page_height(const os_settings_page_t *page,
                                               int32_t card_w) {
    if (!page) return 0;
    uint32_t height = 4;
    for (uint32_t i = 0; i < page->count; ++i) {
        os_settings_row_layout_t layout;
        os_settings_row_layout(&page->rows[i], 0, 0, (uint32_t)card_w, &layout);
        height += layout.height + 8U;
    }
    return height;
}

static inline uint32_t os_settings_modern_page_scroll_max(
        const os_settings_modern_view_t *view) {
    os_settings_layout_t layout;
    os_settings_content_layout_t content;
    os_settings_layout(view, &layout);
    os_settings_content_layout(view, &layout, &content);
    if (!layout.content_visible || !content.body_w || !content.body_h) return 0;
    os_settings_page_t page;
    uint32_t category_index = view->selected_category;
    if (category_index >= SETTINGS_CATEGORY_COUNT) category_index = 0;
    os_settings_build_page(&page, view, category_index);
    uint32_t height = os_settings_page_height(&page, (int32_t)content.body_w);
    return height > (uint32_t)content.body_h
        ? height - (uint32_t)content.body_h : 0;
}

/* ------------------------------------------------------------- renderer */

static inline void os_settings_draw_scrollbar(os_fluent2_canvas_t *canvas,
                                              const os_fluent2_palette_t *palette,
                                              int32_t x, int32_t y, int32_t w,
                                              int32_t h, uint32_t content_h,
                                              uint32_t scroll) {
    if (content_h <= (uint32_t)h || h <= 0 || w <= 0) return;
    uint32_t maximum = content_h - (uint32_t)h;
    uint32_t thumb = (uint32_t)(((uint64_t)h * (uint64_t)h) / content_h);
    if (thumb < 24U) thumb = 24U;
    if (thumb > (uint32_t)h) thumb = (uint32_t)h;
    uint32_t travel = (uint32_t)h - thumb;
    if (scroll > maximum) scroll = maximum;
    int32_t thumb_y = y + (int32_t)(maximum
        ? ((uint64_t)travel * (uint64_t)scroll) / maximum : 0U);
    os_fluent2_fill_round_rect(canvas, x, thumb_y, (uint32_t)w, thumb,
                               (uint32_t)(w / 2), palette->text_tertiary);
}

static inline void os_settings_draw_action_button(
        os_fluent2_canvas_t *canvas, const os_fluent2_palette_t *palette,
        const os_settings_row_t *row, const os_settings_row_layout_t *layout,
        int32_t clip_y0, int32_t clip_y1) {
    if (!row || !layout || !layout->control_w || !layout->control_h) return;
    if (layout->control_y < clip_y0 ||
        layout->control_y + layout->control_h > clip_y1) return;
    int disabled = (row->flags & OS_SETTINGS_ROW_FLAG_DISABLED) != 0;
    os_fluent2_palette_t local = *palette;
    if (row->flags & OS_SETTINGS_ROW_FLAG_DANGER) {
        local.brand = palette->danger;
        local.brand_hover = palette->danger_hover;
        local.brand_pressed = palette->danger;
        local.on_brand = 0xffffffffU;
    }
    uint32_t flags = (row->flags &
        (OS_SETTINGS_ROW_FLAG_ACCENT | OS_SETTINGS_ROW_FLAG_DANGER))
        ? OS_FLUENT2_BUTTON_ACCENT : 0U;
    os_fluent2_button_state_t state = disabled
        ? OS_FLUENT2_BUTTON_DISABLED : OS_FLUENT2_BUTTON_REST;
    os_fluent2_button(canvas, &local, layout->control_x, layout->control_y,
        (uint32_t)layout->control_w, (uint32_t)layout->control_h, state,
        flags);
    os_fluent2_button_style_t style =
        os_fluent2_button_style(&local, state, flags);
    const char *label = row->action && row->action[0]
        ? row->action : row->title;
    if (!label) label = "";
    uint32_t length = os_settings_strlen(label);
    int32_t text_w = (int32_t)os_settings_measure_text(label, 1U);
    int32_t text_x = layout->control_x +
                     (layout->control_w - text_w) / 2;
    if (text_x < layout->control_x + 8)
        text_x = layout->control_x + 8;
    os_settings_draw_text_range(canvas, label, 0, length, text_x,
        layout->control_y + (layout->control_h - (int32_t)OS_SHELL_FONT_HEIGHT) / 2,
        1U, style.text, clip_y0, clip_y1,
        layout->control_x + layout->control_w - 8);
}

static inline void os_settings_draw_stepper(
        os_fluent2_canvas_t *canvas, const os_fluent2_palette_t *palette,
        const os_settings_row_t *row, const os_settings_row_layout_t *layout,
        int32_t clip_y0, int32_t clip_y1) {
    if (!row || !layout || !layout->stepper_w) return;
    if (layout->stepper_y < clip_y0 ||
        layout->stepper_y + layout->stepper_h > clip_y1) return;
    int disabled = (row->flags & OS_SETTINGS_ROW_FLAG_DISABLED) != 0;
    os_fluent2_button_state_t state = disabled
        ? OS_FLUENT2_BUTTON_DISABLED : OS_FLUENT2_BUTTON_REST;
    int32_t button_y = layout->stepper_y + 2;
    int32_t left_x = layout->stepper_x;
    int32_t right_x = layout->stepper_x + layout->stepper_w - 40;
    os_fluent2_button(canvas, palette, left_x, button_y, 40, 40, state, 0);
    os_fluent2_button(canvas, palette, right_x, button_y, 40, 40, state, 0);
    os_fluent2_button_style_t style =
        os_fluent2_button_style(palette, state, 0);
    int32_t left_cx = left_x + 20;
    int32_t left_cy = button_y + 20;
    os_fluent2_draw_line(canvas, left_cx - 7, left_cy, left_cx + 7, left_cy,
                         2, style.text);
    int32_t right_cx = right_x + 20;
    int32_t right_cy = button_y + 20;
    os_fluent2_draw_line(canvas, right_cx - 7, right_cy, right_cx + 7,
                         right_cy, 2, style.text);
    os_fluent2_draw_line(canvas, right_cx, right_cy - 7, right_cx,
                         right_cy + 7, 2, style.text);
    const char *value = row->value ? row->value : "";
    uint32_t length = os_settings_strlen(value);
    int32_t value_w = (int32_t)os_settings_measure_text(value, 1U);
    int32_t start = layout->stepper_x + 46;
    int32_t end = layout->stepper_x + layout->stepper_w - 46;
    if (end <= start) return;
    int32_t value_x = start + (end - start - value_w) / 2;
    if (value_x < start) value_x = start;
    os_settings_draw_text_range(canvas, value, 0, length, value_x,
        layout->stepper_y + (layout->stepper_h - (int32_t)OS_SHELL_FONT_HEIGHT) / 2,
        1U, disabled ? palette->text_tertiary : palette->text_primary,
        clip_y0, clip_y1, end);
}

static inline void os_settings_draw_choice(
        os_fluent2_canvas_t *canvas, const os_fluent2_palette_t *palette,
        const os_settings_row_t *row, const os_settings_row_layout_t *layout,
        int32_t clip_y0, int32_t clip_y1) {
    if (!row || !layout || !row->option_count) return;
    int disabled = (row->flags & OS_SETTINGS_ROW_FLAG_DISABLED) != 0;
    int32_t option_x = layout->x + 8;
    int32_t option_w = layout->w - 16;
    for (uint32_t i = 0; i < row->option_count &&
                         i < OS_SETTINGS_MAX_OPTIONS; ++i) {
        int32_t option_y = layout->choice_y + (int32_t)(i * 44U);
        if (option_y < clip_y0 || option_y + 44 > clip_y1) continue;
        int32_t label_x = option_x + 12;
        if (row->option_colors[i]) {
            os_fluent2_fill_circle(canvas, option_x + 10, option_y + 12, 20,
                                   row->option_colors[i]);
            label_x = option_x + 40;
        }
        int32_t radio_x = option_x + option_w - 32;
        os_fluent2_radio(canvas, palette, radio_x, option_y + 12, 20,
                         (int32_t)i == row->arg, disabled);
        os_settings_draw_text_range(canvas, row->options[i], 0,
            os_settings_strlen(row->options[i]), label_x, option_y + 12, 1U,
            disabled ? palette->text_tertiary : palette->text_primary,
            clip_y0, clip_y1, radio_x - 8);
    }
}

static inline void os_settings_draw_nav(os_fluent2_canvas_t *canvas,
                                        const os_fluent2_palette_t *palette,
                                        const os_settings_modern_view_t *view,
                                        const os_settings_layout_t *layout) {
    os_fluent2_navigation_view(canvas, palette, layout->nav_x, layout->nav_y,
        (uint32_t)layout->nav_w, (uint32_t)layout->nav_h);
    if (layout->app_icon_size)
        os_desktop_icon_draw(canvas->pixels, canvas->width, canvas->height,
            OS_APP_ENTRY_SETTINGS, (uint32_t)layout->app_icon_x,
            (uint32_t)layout->app_icon_y, layout->app_icon_size);
    int32_t title_x = layout->app_icon_x + (int32_t)layout->app_icon_size + 10;
    os_settings_draw_text_range(canvas, "Settings", 0, 8, title_x,
        layout->title_y, 2U, palette->text_primary, layout->nav_y,
        layout->nav_y + layout->nav_h,
        layout->nav_x + layout->nav_w - 12);

    os_fluent2_textbox(canvas, palette, layout->search_x, layout->search_y,
        (uint32_t)layout->search_w, (uint32_t)layout->search_h,
        OS_FLUENT2_BUTTON_REST,
        view->search_active ? OS_FLUENT2_INPUT_FOCUS : 0U);
    int32_t magnifier_x = layout->search_x + 16;
    int32_t magnifier_y = layout->search_y + 14;
    os_fluent2_fill_circle(canvas, magnifier_x, magnifier_y, 16,
                           palette->text_secondary);
    os_fluent2_fill_circle(canvas, magnifier_x + 3, magnifier_y + 3, 10,
                           palette->control);
    os_fluent2_draw_line(canvas, magnifier_x + 14, magnifier_y + 14,
                         magnifier_x + 22, magnifier_y + 22, 2,
                         palette->text_secondary);
    const char *query = view->search_query ? view->search_query : "";
    int query_empty = query[0] == '\0';
    int32_t text_x = layout->search_x + 40;
    int32_t text_y = layout->search_y +
                     (layout->search_h - (int32_t)OS_SHELL_FONT_HEIGHT) / 2;
    int32_t text_clip = layout->search_x + layout->search_w -
                        (query_empty ? 12 : 48);
    if (query_empty)
        os_settings_draw_text_range(canvas, "Search settings", 0, 15, text_x,
            text_y, 1U, palette->text_tertiary, layout->search_y,
            layout->search_y + layout->search_h, text_clip);
    else {
        uint32_t length = os_settings_strlen(query);
        os_settings_draw_text_range(canvas, query, 0, length, text_x, text_y,
            1U, palette->text_primary, layout->search_y,
            layout->search_y + layout->search_h, text_clip);
        if (view->search_active) {
            int32_t caret = text_x + (int32_t)os_settings_measure_text(query, 1U);
            if (caret < text_clip)
                os_fluent2_fill_rect(canvas, caret, text_y - 2, 2, 24,
                                     palette->text_primary);
        }
        int32_t clear_x = layout->search_x + layout->search_w - 40;
        int32_t clear_y = layout->search_y + 10;
        os_fluent2_fill_circle(canvas, clear_x, clear_y, 28,
                               palette->control_hover);
        os_fluent2_draw_line(canvas, clear_x + 9, clear_y + 9,
                             clear_x + 19, clear_y + 19, 2,
                             palette->text_secondary);
        os_fluent2_draw_line(canvas, clear_x + 19, clear_y + 9,
                             clear_x + 9, clear_y + 19, 2,
                             palette->text_secondary);
    }
    (void)query_empty;

    os_settings_nav_row_t rows[OS_SETTINGS_NAV_ROWS_MAX];
    uint32_t count = os_settings_nav_rows_build(view, rows,
                                                OS_SETTINGS_NAV_ROWS_MAX);
    uint32_t content_height = 0;
    if (count) content_height = (uint32_t)(rows[count - 1].y +
                                            (int32_t)rows[count - 1].height);
    uint32_t scroll = view->nav_scroll;
    if (content_height > (uint32_t)layout->list_h &&
        scroll > content_height - (uint32_t)layout->list_h)
        scroll = content_height - (uint32_t)layout->list_h;
    if (content_height <= (uint32_t)layout->list_h) scroll = 0;
    int32_t list_bottom = layout->list_y + layout->list_h;
    for (uint32_t i = 0; i < count; ++i) {
        int32_t row_y = layout->list_y + rows[i].y - (int32_t)scroll;
        if (rows[i].kind == 0) {
            const char *group = g_os_settings_group_titles[rows[i].group];
            os_settings_draw_text_range(canvas, group, 0,
                os_settings_strlen(group), layout->list_x + 8, row_y + 7, 1U,
                palette->text_secondary, layout->list_y, list_bottom,
                layout->list_x + layout->list_w - 8);
            continue;
        }
        if (row_y < layout->list_y ||
            row_y + (int32_t)rows[i].height > list_bottom)
            continue;
        const os_settings_category_t *category =
            &g_settings_categories[rows[i].category];
        int selected = os_settings_nav_row_selected(view, &rows[i]);
        if (selected)
            os_fluent2_fill_round_rect(canvas, layout->list_x + 4, row_y + 4,
                (uint32_t)(layout->list_w - 8),
                rows[i].height - 8U, 8, palette->selected);
        os_settings_draw_icon_tile(canvas, layout->list_x + 12, row_y + 10, 36,
                                   category->icon_color, category->icon);
        os_settings_draw_text_range(canvas, category->title, 0,
            os_settings_strlen(category->title), layout->list_x + 60,
            row_y + 18, 1U,
            selected ? palette->on_selected : palette->text_primary,
            layout->list_y, list_bottom, layout->list_x + layout->list_w - 12);
    }
    if (!count && !os_settings_query_is_empty(view->search_query)) {
        const char *empty_title = "No settings found";
        const char *empty_hint = "Try another search.";
        os_settings_draw_text_range(canvas, empty_title, 0,
            os_settings_strlen(empty_title), layout->list_x + 8,
            layout->list_y + 10, 1U, palette->text_secondary,
            layout->list_y, list_bottom, layout->list_x + layout->list_w - 8);
        os_settings_draw_text_range(canvas, empty_hint, 0,
            os_settings_strlen(empty_hint), layout->list_x + 8,
            layout->list_y + 34, 1U, palette->text_tertiary,
            layout->list_y, list_bottom, layout->list_x + layout->list_w - 8);
    }
    os_settings_draw_scrollbar(canvas, palette,
        layout->list_x + layout->list_w - 4, layout->list_y, 3,
        layout->list_h, content_height, scroll);
}

static inline void os_settings_draw_empty_state(
        os_fluent2_canvas_t *canvas, const os_fluent2_palette_t *palette,
        const os_settings_modern_view_t *view,
        const os_settings_content_layout_t *content,
        const os_settings_category_t *category) {
    int32_t card_h = content->body_h < 230 ? content->body_h : 230;
    if (card_h < 90 || content->body_w < 120) return;
    os_fluent2_fill_round_rect(canvas, content->body_x, content->body_y,
        (uint32_t)content->body_w, (uint32_t)card_h, 12, palette->card);
    os_fluent2_stroke_round_rect(canvas, content->body_x, content->body_y,
        (uint32_t)content->body_w, (uint32_t)card_h, 12, 1,
        palette->stroke_subtle);
    int32_t icon_size = card_h >= 170 ? 64 : 44;
    int32_t icon_x = content->body_x + (content->body_w - icon_size) / 2;
    int32_t icon_y = content->body_y + (card_h >= 170 ? 28 : 14);
    os_settings_draw_icon_tile(canvas, icon_x, icon_y, (uint32_t)icon_size,
                               category->icon_color, category->icon);
    const char *title = "Not available yet";
    int32_t title_w = (int32_t)os_settings_measure_text(title, 1U);
    int32_t title_y = icon_y + icon_size + 12;
    os_settings_draw_text_range(canvas, title, 0, os_settings_strlen(title),
        content->body_x + (content->body_w - title_w) / 2, title_y, 1U,
        palette->text_primary, content->body_y,
        content->body_y + card_h,
        content->body_x + content->body_w - 12);
    if (card_h >= 170) {
        const char *hint = "Support for this setting is not implemented.";
        int32_t hint_w = (int32_t)os_settings_measure_text(hint, 1U);
        os_settings_draw_text_range(canvas, hint, 0, os_settings_strlen(hint),
            content->body_x + (content->body_w - hint_w) / 2, title_y + 28, 1U,
            palette->text_secondary, content->body_y,
            content->body_y + card_h,
            content->body_x + content->body_w - 12);
    }
    (void)view;
}

static inline void os_settings_draw_content(os_fluent2_canvas_t *canvas,
                                            const os_fluent2_palette_t *palette,
                                            const os_settings_modern_view_t *view,
                                            const os_settings_layout_t *layout) {
    os_settings_content_layout_t content;
    os_settings_content_layout(view, layout, &content);
    uint32_t category_index = view->selected_category;
    if (category_index >= SETTINGS_CATEGORY_COUNT) category_index = 0;
    const os_settings_category_t *category =
        &g_settings_categories[category_index];
    if (content.has_back) {
        os_fluent2_button(canvas, palette, layout->back_x, layout->back_y, 40,
                          40, OS_FLUENT2_BUTTON_REST, 0);
        int32_t cx = layout->back_x + 20;
        int32_t cy = layout->back_y + 20;
        os_fluent2_draw_line(canvas, cx + 6, cy - 8, cx - 2, cy, 2,
                             palette->text_primary);
        os_fluent2_draw_line(canvas, cx - 2, cy, cx + 6, cy + 8, 2,
                             palette->text_primary);
        os_fluent2_draw_line(canvas, cx - 2, cy, cx + 10, cy, 2,
                             palette->text_primary);
    }
    int32_t clip_y0 = layout->content_y;
    int32_t clip_y1 = layout->content_y + layout->content_h;
    os_settings_draw_wrapped(canvas, category->title, content.title_x,
        content.title_y, content.title_w, 2U, palette->text_primary,
        clip_y0, clip_y1, content.title_x + content.title_w);
    os_settings_draw_wrapped(canvas, category->description, content.desc_x,
        content.desc_y, content.desc_w, 1U, palette->text_secondary,
        clip_y0, clip_y1, content.desc_x + content.desc_w);
    const char *status = os_settings_status_label(category->status);
    uint32_t chip_fill = palette->success;
    uint32_t chip_text = palette->on_success;
    if (category->status == OS_SETTINGS_STATUS_PARTIAL) {
        chip_fill = palette->warning;
        chip_text = palette->on_warning;
    } else if (category->status == OS_SETTINGS_STATUS_UNAVAILABLE) {
        chip_fill = palette->danger_surface;
        chip_text = palette->on_danger;
    }
    os_fluent2_fill_round_rect(canvas, content.chip_x, content.chip_y,
        (uint32_t)content.chip_w, (uint32_t)content.chip_h, 14, chip_fill);
    os_settings_draw_text_range(canvas, status, 0, os_settings_strlen(status),
        content.chip_x + 12, content.chip_y + 4, 1U, chip_text,
        content.chip_y, content.chip_y + content.chip_h,
        content.chip_x + content.chip_w - 12);

    int32_t body_bottom = content.body_y + content.body_h;
    if (category->panel == OS_SETTINGS_PANEL_NONE) {
        os_settings_draw_empty_state(canvas, palette, view, &content, category);
    } else if (content.body_w > 0 && content.body_h > 0) {
        os_settings_page_t page;
        os_settings_build_page(&page, view, category_index);
        uint32_t total = os_settings_page_height(&page, content.body_w);
        uint32_t scroll = view->content_scroll;
        if (total > (uint32_t)content.body_h &&
            scroll > total - (uint32_t)content.body_h)
            scroll = total - (uint32_t)content.body_h;
        if (total <= (uint32_t)content.body_h) scroll = 0;
        int32_t y = content.body_y - (int32_t)scroll + 4;
        for (uint32_t i = 0; i < page.count; ++i) {
            os_settings_row_layout_t row_layout;
            os_settings_row_layout(&page.rows[i], content.body_x, y,
                                   (uint32_t)content.body_w, &row_layout);
            if (row_layout.y >= body_bottom) break;
            int visible = row_layout.y + row_layout.h > content.body_y;
            if (visible) {
                os_settings_row_t *row = &page.rows[i];
                int disabled =
                    (row->flags & OS_SETTINGS_ROW_FLAG_DISABLED) != 0;
                uint32_t title_color = disabled ? palette->text_tertiary
                                                : palette->text_primary;
                uint32_t desc_color = disabled ? palette->text_tertiary
                                               : palette->text_secondary;
                if (row->kind == OS_SETTINGS_ROW_SECTION) {
                    os_settings_draw_wrapped(canvas, row->title,
                        row_layout.title_x, row_layout.title_y,
                        row_layout.title_w, 1U, title_color,
                        content.body_y, body_bottom,
                        content.body_x + content.body_w);
                    os_settings_draw_wrapped(canvas, row->description,
                        row_layout.desc_x, row_layout.desc_y,
                        row_layout.desc_w, 1U, desc_color,
                        content.body_y, body_bottom,
                        content.body_x + content.body_w);
                } else if (row->kind == OS_SETTINGS_ROW_INFO) {
                    if (row_layout.y >= content.body_y &&
                        row_layout.y + row_layout.h <= body_bottom)
                        os_fluent2_infobar(canvas, palette, row_layout.x,
                            row_layout.y, (uint32_t)row_layout.w,
                            (uint32_t)row_layout.h,
                            OS_FLUENT2_INFOBAR_INFORMATIONAL, 0);
                    else {
                        int32_t top = row_layout.y > content.body_y
                            ? row_layout.y : content.body_y;
                        int32_t bottom = row_layout.y + row_layout.h < body_bottom
                            ? row_layout.y + row_layout.h : body_bottom;
                        if (bottom > top)
                            os_fluent2_fill_rect(canvas, row_layout.x, top,
                                (uint32_t)row_layout.w,
                                (uint32_t)(bottom - top), palette->card);
                    }
                    os_settings_draw_wrapped(canvas, row->title,
                        row_layout.title_x, row_layout.title_y,
                        row_layout.title_w, 1U, palette->text_primary,
                        content.body_y, body_bottom,
                        content.body_x + content.body_w);
                } else {
                    if (row_layout.y >= content.body_y &&
                        row_layout.y + row_layout.h <= body_bottom) {
                        os_fluent2_fill_round_rect(canvas, row_layout.x,
                            row_layout.y, (uint32_t)row_layout.w,
                            (uint32_t)row_layout.h, 12, palette->card);
                        os_fluent2_stroke_round_rect(canvas, row_layout.x,
                            row_layout.y, (uint32_t)row_layout.w,
                            (uint32_t)row_layout.h, 12, 1,
                            palette->stroke_subtle);
                    } else {
                        int32_t top = row_layout.y > content.body_y
                            ? row_layout.y : content.body_y;
                        int32_t bottom = row_layout.y + row_layout.h < body_bottom
                            ? row_layout.y + row_layout.h : body_bottom;
                        if (bottom > top)
                            os_fluent2_fill_rect(canvas, row_layout.x, top,
                                (uint32_t)row_layout.w,
                                (uint32_t)(bottom - top), palette->card);
                    }
                    os_settings_draw_wrapped(canvas, row->title,
                        row_layout.title_x, row_layout.title_y,
                        row_layout.title_w, 1U, title_color,
                        content.body_y, body_bottom,
                        content.body_x + content.body_w);
                    os_settings_draw_wrapped(canvas, row->description,
                        row_layout.desc_x, row_layout.desc_y,
                        row_layout.desc_w, 1U, desc_color,
                        content.body_y, body_bottom,
                        content.body_x + content.body_w);
                    if (row->kind == OS_SETTINGS_ROW_TOGGLE) {
                        if (row_layout.control_x >= content.body_x &&
                            row_layout.control_y >= content.body_y &&
                            row_layout.control_y + row_layout.control_h <= body_bottom)
                            os_fluent2_toggle(canvas, palette,
                                row_layout.control_x, row_layout.control_y,
                                48, 26,
                                (row->flags & OS_SETTINGS_ROW_FLAG_ON) != 0,
                                disabled);
                    } else if (row->kind == OS_SETTINGS_ROW_ACTION) {
                        os_settings_draw_action_button(canvas, palette, row,
                            &row_layout, content.body_y, body_bottom);
                    } else if (row->kind == OS_SETTINGS_ROW_SELECTABLE) {
                        if (row_layout.control_x >= content.body_x &&
                            row_layout.control_y >= content.body_y &&
                            row_layout.control_y + row_layout.control_h <= body_bottom)
                            os_fluent2_radio(canvas, palette,
                                row_layout.control_x + 2,
                                row_layout.control_y, 20,
                                (row->flags & OS_SETTINGS_ROW_FLAG_SELECTED) != 0,
                                disabled);
                    } else if (row->kind == OS_SETTINGS_ROW_STEPPER) {
                        os_settings_draw_stepper(canvas, palette, row,
                            &row_layout, content.body_y, body_bottom);
                    } else if (row->kind == OS_SETTINGS_ROW_CHOICE) {
                        os_settings_draw_choice(canvas, palette, row,
                            &row_layout, content.body_y, body_bottom);
                    } else if (row->kind == OS_SETTINGS_ROW_VALUE ||
                               row->kind == OS_SETTINGS_ROW_PROGRESS) {
                        uint32_t length = os_settings_strlen(row->value);
                        os_settings_draw_wrapped(canvas, row->value,
                            row_layout.value_x, row_layout.value_y,
                            row_layout.value_w, 1U,
                            disabled ? palette->text_tertiary
                                     : palette->text_secondary,
                            content.body_y, body_bottom,
                            content.body_x + content.body_w);
                        if (row->kind == OS_SETTINGS_ROW_PROGRESS &&
                            row_layout.progress_y + 4 <= body_bottom &&
                            row_layout.text_w > 0)
                            os_fluent2_progress(canvas, palette,
                                row_layout.text_x, row_layout.progress_y,
                                (uint32_t)row_layout.text_w, 4,
                                row->percent, 100);
                        (void)length;
                    }
                }
            }
            y += row_layout.height + 8;
        }
        os_settings_draw_scrollbar(canvas, palette,
            content.body_x + content.body_w + 4, content.body_y, 4,
            content.body_h, total, scroll);
    }
    if (content.show_status && view->status && view->status[0]) {
        os_fluent2_fill_rect(canvas, layout->content_x + 8, content.status_y,
            (uint32_t)(layout->content_w - 16), 1, palette->stroke_subtle);
        os_settings_draw_text_range(canvas, view->status, 0,
            os_settings_strlen(view->status), content.status_x,
            content.status_y + 8, 1U, palette->text_secondary,
            content.status_y, content.status_y + layout->status_h,
            layout->content_x + layout->content_w - 8);
    }
}

static inline void os_settings_modern_render(
        const os_settings_modern_view_t *view, uint32_t *pixels) {
    if (!view || !pixels || !view->width || !view->height) return;
    os_fluent2_canvas_t canvas = {
        .pixels = pixels,
        .width = view->width,
        .height = view->height,
    };
    os_fluent2_palette_t palette =
        os_fluent2_palette_accent(view->dark, view->accent_id);
    os_fluent2_fill_rect(&canvas, 0, 0, view->width, view->height,
                         palette.canvas);
    os_settings_layout_t layout;
    os_settings_layout(view, &layout);
    if (layout.nav_visible)
        os_settings_draw_nav(&canvas, &palette, view, &layout);
    if (layout.content_visible)
        os_settings_draw_content(&canvas, &palette, view, &layout);
}

/* -------------------------------------------------------- pointer input */

static inline os_settings_command_t os_settings_modern_pointer(
        const os_settings_modern_view_t *view, int32_t x, int32_t y,
        int32_t *argument) {
    if (argument) *argument = 0;
    if (!view || x < 0 || y < 0 ||
        x >= (int32_t)view->width || y >= (int32_t)view->height)
        return OS_SETTINGS_CMD_NONE;
    os_settings_layout_t layout;
    os_settings_layout(view, &layout);
    if (layout.nav_visible) {
        if (x >= layout.search_x &&
            x < layout.search_x + layout.search_w &&
            y >= layout.search_y &&
            y < layout.search_y + layout.search_h) {
            const char *query = view->search_query ? view->search_query : "";
            if (query[0] && x >= layout.search_x + layout.search_w - 44 &&
                x < layout.search_x + layout.search_w - 8 &&
                y >= layout.search_y + 6 &&
                y < layout.search_y + layout.search_h - 2)
                return OS_SETTINGS_CMD_SEARCH_CLEAR;
            return OS_SETTINGS_CMD_SEARCH_FOCUS;
        }
        if (x >= layout.list_x &&
            x < layout.list_x + layout.list_w &&
            y >= layout.list_y &&
            y < layout.list_y + layout.list_h) {
            os_settings_nav_row_t rows[OS_SETTINGS_NAV_ROWS_MAX];
            uint32_t count = os_settings_nav_rows_build(view, rows,
                                                        OS_SETTINGS_NAV_ROWS_MAX);
            uint32_t content_height = count ? (uint32_t)(rows[count - 1].y +
                (int32_t)rows[count - 1].height) : 0;
            uint32_t scroll = view->nav_scroll;
            uint32_t maximum = content_height > (uint32_t)layout.list_h
                ? content_height - (uint32_t)layout.list_h : 0;
            if (scroll > maximum) scroll = maximum;
            for (uint32_t i = 0; i < count; ++i) {
                if (rows[i].kind != 1) continue;
                int32_t top = layout.list_y + rows[i].y - (int32_t)scroll;
                if (y >= top && y < top + (int32_t)rows[i].height) {
                    if (argument) *argument = rows[i].category;
                    return OS_SETTINGS_CMD_SELECT_CATEGORY;
                }
            }
        }
    }
    if (layout.content_visible) {
        os_settings_content_layout_t content;
        os_settings_content_layout(view, &layout, &content);
        if (content.has_back &&
            x >= layout.back_x && x < layout.back_x + layout.back_size &&
            y >= layout.back_y && y < layout.back_y + layout.back_size)
            return OS_SETTINGS_CMD_BACK;
        if (content.body_w > 0 && content.body_h > 0 &&
            x >= content.body_x && x < content.body_x + content.body_w &&
            y >= content.body_y && y < content.body_y + content.body_h) {
            uint32_t category_index = view->selected_category;
            if (category_index >= SETTINGS_CATEGORY_COUNT) category_index = 0;
            if (g_settings_categories[category_index].panel ==
                OS_SETTINGS_PANEL_NONE)
                return OS_SETTINGS_CMD_NONE;
            os_settings_page_t page;
            os_settings_build_page(&page, view, category_index);
            uint32_t total = os_settings_page_height(&page, content.body_w);
            uint32_t maximum = total > (uint32_t)content.body_h
                ? total - (uint32_t)content.body_h : 0;
            uint32_t scroll = view->content_scroll;
            if (scroll > maximum) scroll = maximum;
            int32_t row_y = content.body_y - (int32_t)scroll + 4;
            for (uint32_t i = 0; i < page.count; ++i) {
                os_settings_row_layout_t row_layout;
                os_settings_row_layout(&page.rows[i], content.body_x, row_y,
                                       (uint32_t)content.body_w, &row_layout);
                const os_settings_row_t *row = &page.rows[i];
                if (y >= row_layout.y &&
                    y < row_layout.y + row_layout.h &&
                    x >= row_layout.x && x < row_layout.x + row_layout.w) {
                    if (row->flags & OS_SETTINGS_ROW_FLAG_DISABLED)
                        return OS_SETTINGS_CMD_NONE;
                    if (row->kind == OS_SETTINGS_ROW_TOGGLE ||
                        row->kind == OS_SETTINGS_ROW_ACTION ||
                        row->kind == OS_SETTINGS_ROW_SELECTABLE) {
                        if (argument) *argument = row->arg;
                        return (os_settings_command_t)row->command;
                    }
                    if (row->kind == OS_SETTINGS_ROW_STEPPER) {
                        if (row_layout.stepper_w <= 0) return OS_SETTINGS_CMD_NONE;
                        int32_t button_y = row_layout.stepper_y + 2;
                        if (y >= button_y && y < button_y + 40) {
                            if (x >= row_layout.stepper_x &&
                                x < row_layout.stepper_x + 40) {
                                if (argument) *argument = -1;
                                return (os_settings_command_t)row->command;
                            }
                            if (x >= row_layout.stepper_x +
                                         row_layout.stepper_w - 40 &&
                                x < row_layout.stepper_x +
                                        row_layout.stepper_w) {
                                if (argument) *argument = 1;
                                return (os_settings_command_t)row->command;
                            }
                        }
                        return OS_SETTINGS_CMD_NONE;
                    }
                    if (row->kind == OS_SETTINGS_ROW_CHOICE) {
                        if (row->option_count &&
                            (int32_t)y >= row_layout.choice_y) {
                            int32_t option =
                                (y - row_layout.choice_y) / 44;
                            if (option >= 0 &&
                                option < (int32_t)row->option_count) {
                                if (argument) *argument = option;
                                return (os_settings_command_t)row->command;
                            }
                        }
                        return OS_SETTINGS_CMD_NONE;
                    }
                    return OS_SETTINGS_CMD_NONE;
                }
                row_y += row_layout.height + 8;
            }
        }
    }
    return OS_SETTINGS_CMD_NONE;
}

#endif
