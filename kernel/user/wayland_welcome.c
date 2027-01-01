#define _GNU_SOURCE
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <wayland-client-core.h>
#include <wayland-client-protocol.h>
#include "xdg-shell-client-header.h"
#include "xdg-decoration-client-header.h"
#include "ext-data-control-v1-client-header.h"
#include "text-input-unstable-v3-client-header.h"
#include "../include/abi/linux_ipc.h"
#include "../include/abi/linux_display.h"
#include "../include/abi/app_manager.h"
#include "../include/abi/user_account.h"
#include "../include/abi/process_metrics.h"
#include "process_metrics_format.h"
#include "process_metrics_snapshot.h"
#include "../include/abi/desktop_session.h"
#include "../include/abi/desktop_language.h"
#include "../include/abi/desktop_ime_preferences.h"
#include "../include/abi/desktop_shortcut.h"
#include "../include/abi/audio_output.h"
#include "../include/abi/driver_manager_service.h"
#include "../include/abi/gpu_output.h"
#include "os_ui_font.h"
#include "fluent2_controls.h"
#include "os_desktop_icons.h"
#include "desktop_file_history.h"
#include "desktop_file_transfer.h"
#include "desktop_file_trash.h"
#include "desktop_file_clipboard.h"
#include "desktop_file_drag.h"
#include "desktop_file_selection.h"
#include "desktop_file_location.h"
#include "desktop_file_icons.h"
#include "desktop_context_menu.h"
#include "desktop_file_properties.h"
#include "desktop_data_handlers.h"
#include "desktop_accent.h"
#include "desktop_dwm.h"
#include "desktop_zip.h"
#include "os_bmp24.h"
#include "os_image_view.h"
#include "settings_modern_ui.h"
#include "file_manager_modern_ui.h"

typedef os_settings_category_t welcome_settings_category_t;

#define WAYLAND_SOCKET_PATH "/os-wayland-0"
#define WINDOW_WIDTH 320U
#define WINDOW_HEIGHT 180U
#define WINDOW_MIN_WIDTH 240U
#define WINDOW_MIN_HEIGHT 144U
#define WINDOW_MAX_WIDTH 2048U
#define WINDOW_MAX_HEIGHT 1536U
#define BUTTON_LEFT 0x110U
#define BUTTON_RIGHT 0x111U
#define SETTINGS_DRIVER_LIMIT 16U
#define FILE_MANAGER_ENTRY_LIMIT 256U
#define FILE_MANAGER_VISIBLE_ENTRY_COUNT 7U
#define FILE_MANAGER_GRID_COMPACT_COLUMNS 3U
#define FILE_MANAGER_GRID_WIDE_COLUMNS 4U
#define FILE_MANAGER_GRID_ROWS 3U
#define FILE_MANAGER_PATH_LIMIT OS_FILE_HISTORY_PATH_CAPACITY
#define FILE_MANAGER_WALLPAPER_MAX_BYTES (8U * 1024U * 1024U)
#define TASK_MANAGER_ENTRY_LIMIT 48U
#define TASK_MANAGER_VISIBLE_ENTRY_COUNT 5U
#define TERMINAL_LINE_LIMIT 12U
#define TERMINAL_VISIBLE_LINES 8U
#define TERMINAL_LINE_LENGTH 64U
#define SETTINGS_INSTALLED_APP_LIMIT 32U
#define SETTINGS_SIDELOAD_PATH "/data/system/sideload.osbin"

typedef struct {
    pthread_t thread;
    int state;
    int cancel_requested;
    int result;
    int error;
    int cleanup_failed;
    int create;
    char archive[FILE_MANAGER_PATH_LIMIT + 257U];
    char parent[FILE_MANAGER_PATH_LIMIT];
    char destination[256];
} welcome_zip_job_t;

typedef struct {
    pthread_t thread;
    int state;
    int cancel_requested;
    int result;
    int error;
    int cleanup_failed;
    int cut;
    int source_cleanup_failed;
    int local_selection;
    uint64_t clipboard_generation;
    os_file_clipboard_path_t *sources;
    size_t count, completed, failed;
    char directory[FILE_MANAGER_PATH_LIMIT];
} welcome_transfer_job_t;

typedef struct {
    uint64_t inode;
    int64_t offset;
    uint16_t record_length;
    uint8_t type;
    char name[];
} __attribute__((packed)) welcome_linux_dirent64_t;

typedef struct {
    char name[256];
    char display_name[256];
    uint8_t is_directory;
    uint8_t type;
    uint16_t size_reserved;
    uint64_t size;
    uint64_t mtime;
    uint16_t archive_method;
    uint32_t archive_uncompressed_size;
} welcome_file_entry_t;

typedef struct {
    uint64_t instance_id;
    uint64_t window_id;
    uint64_t process_group_id;
    uint64_t app_entry_id;
    uint64_t cpu_ticks;
    uint64_t memory_pages;
    uint32_t thread_count;
    uint32_t state_flags;
    uint32_t process_state;
    uint32_t metric_flags;
    uint32_t has_process;
    uint32_t has_window;
    char title[48];
    char process_name[64];
} welcome_task_record_t;

typedef struct {
    uint64_t total_bytes;
    uint64_t available_bytes;
    int available;
} welcome_storage_volume_t;

typedef struct {
    uint64_t total_memory_bytes;
    uint64_t available_memory_bytes;
    uint64_t display_width;
    uint64_t display_height;
    uint32_t kernel_abi_major;
    uint32_t kernel_abi_minor;
    uint32_t architecture;
    uint32_t online_cpu_count;
    int memory_available;
    int display_available;
    int abi_available;
} welcome_system_info_t;

#define OS_APP_CATALOG_ENTRY(id_value, app_id_value, display_name_value, \
                             module_tag_value, image_path_value, \
                             execfn_value, \
                             thread_name_value, runtime_value, caps_value, \
                             actions_value, action_count_value, \
                             data_types_value, data_type_count_value, \
                             permissions_value, permission_count_value) \
    { (id_value), (app_id_value), (display_name_value), (module_tag_value), \
      (image_path_value), (execfn_value), (thread_name_value), \
      (runtime_value), (caps_value), (actions_value), \
      (action_count_value), (data_types_value), (data_type_count_value), \
      (permissions_value), (permission_count_value) },
static const os_builtin_app_entry_v1_t g_builtin_apps[] = {
    OS_BUILTIN_APP_CATALOG_V1(OS_APP_CATALOG_ENTRY)
};
#undef OS_APP_CATALOG_ENTRY

#define OS_BUILTIN_APP_COUNT \
    (sizeof(g_builtin_apps) / sizeof(g_builtin_apps[0]))
#define WELCOME_APP_DIRECTORY_LIMIT \
    (OS_BUILTIN_APP_COUNT + OS_APP_MANAGER_INSTALLED_LIMIT)

typedef struct welcome_app welcome_app_t;

typedef struct welcome_buffer {
    welcome_app_t *owner;
    struct wl_buffer *proxy;
    uint32_t *pixels;
    size_t bytes;
    uint32_t width;
    uint32_t height;
    int busy;
    int retired;
    struct welcome_buffer *next;
} welcome_buffer_t;

struct welcome_app {
    struct wl_display *display;
    struct wl_display *auxiliary_display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct wl_seat *seat;
    struct wl_pointer *pointer;
    struct wl_keyboard *keyboard;
    struct zwp_text_input_manager_v3 *text_input_manager;
    struct zwp_text_input_v3 *text_input;
    struct wl_data_device_manager *clipboard_manager;
    struct wl_data_device *clipboard_device;
    struct wl_data_source *clipboard_source;
    struct wl_data_source *file_drag_source;
    struct wl_data_offer *file_clipboard_pending_offer;
    struct wl_data_offer *file_clipboard_offer;
    struct wl_data_offer *file_drag_offer;
    int file_drag_active;
    int file_drag_press_valid;
    int32_t file_drag_press_x, file_drag_press_y;
    uint32_t file_drag_press_serial;
    uint32_t file_drag_enter_serial;
    int32_t file_drag_x, file_drag_y;
    uint32_t file_drag_action;
    unsigned file_drag_offer_types;
    os_file_clipboard_path_t *file_drag_paths;
    size_t file_drag_count;
    int file_drag_receive;
    int file_drag_receive_move;
    int file_drag_pending_finish;
    struct wl_data_offer *file_drag_finish_offer;
    int file_clipboard_receive_drag;
    uint64_t file_drag_last_ms;
    unsigned file_clipboard_pending_types;
    unsigned file_clipboard_types;
    uint32_t file_clipboard_input_serial;
    int file_clipboard_read_fd;
    int file_clipboard_receive_gnome;
    uint64_t file_clipboard_deadline;
    size_t file_clipboard_received;
    char *file_clipboard_buffer;
    char file_clipboard_destination[FILE_MANAGER_PATH_LIMIT];
    struct xdg_wm_base *wm_base;
    struct zxdg_decoration_manager_v1 *decoration_manager;
    struct zxdg_toplevel_decoration_v1 *decoration;
    struct ext_data_control_manager_v1 *control_manager;
    struct ext_data_control_device_v1 *control_device;
    struct ext_data_control_source_v1 *control_probe_source;
    struct ext_data_control_offer_v1 *control_pending_offer;
    struct ext_data_control_offer_v1 *control_selection_offer;
    struct ext_data_control_offer_v1 *control_primary_offer;
    uint32_t control_selection_events;
    uint32_t control_primary_selection_events;
    uint32_t control_mime_events;
    int control_selection_available;
    int control_primary_selection_available;
    int control_probe_failed;
    struct ext_data_control_source_v1 *control_test_sources[2];
    uint32_t control_test_send_events;
    int control_test_send_failed;
    int control_test_requested;
    struct wl_surface *surface;
    struct xdg_surface *xdg_surface;
    struct xdg_toplevel *toplevel;
    welcome_buffer_t *buffer;
    welcome_buffer_t *buffers;
    uint32_t width;
    uint32_t height;
    int32_t configure_width;
    int32_t configure_height;
    int dirty;
    int buffer_error;
    int configured;
    int close_requested;
    int maximized;
    int dock_focus_test;
    int dock_secondary;
    uint32_t dock_primary_focus_enters;
    uint32_t dock_focus_enter_count;
    int launch_smoke;
    int launch_settings_smoke;
    int settings_mode;
    int clipboard_provider_mode;
    int notification_center_mode;
    int text_viewer_mode;
    int image_viewer_mode;
    uint32_t image_viewer_zoom;
    int32_t image_viewer_pan_x, image_viewer_pan_y;
    int file_manager_mode;
    int file_manager_compact_ui;
    int file_manager_modern_ui;
    int file_manager_modern_ui_reported;
    int file_manager_has_ext;
    uint32_t file_manager_category;
    uint32_t file_manager_modern_scroll;
    uint32_t file_manager_modern_nav_scroll;
    int file_manager_menu_sidebar;
    uint32_t file_manager_menu_place;
    int clock_mode;
    int task_manager_mode;
    int terminal_mode;
    int clock_time_valid;
    int clock_unavailable;
    time_t clock_second;
    char clock_time[16];
    char clock_date[32];
    char text_viewer_document[OS_APP_DATA_TEXT_MAX_BYTES + 1U];
    char file_manager_path[FILE_MANAGER_PATH_LIMIT];
    int file_manager_has_data;
    os_file_clipboard_path_t *file_manager_transfer_paths;
    size_t file_manager_transfer_count;
    uint64_t file_manager_clipboard_generation;
    int file_manager_transfer_cut;
    os_file_history_t file_manager_history;
    int alt_down;
    int control_down;
    char file_manager_preview_name[256];
    char file_manager_preview_path[FILE_MANAGER_PATH_LIMIT + 257U];
    uint8_t *file_manager_bmp_bytes;
    os_bmp24_info_t file_manager_bmp;
    int file_manager_bmp_reported;
    char archive_path[FILE_MANAGER_PATH_LIMIT + 257U];
    welcome_file_entry_t *file_manager_entries;
    uint32_t file_manager_entry_count;
    uint32_t file_manager_page;
    int file_manager_icon_view;
    int32_t file_manager_last_click_index;
    uint32_t file_manager_last_click_time;
    int file_manager_more_entries;
    int file_manager_preview;
    os_file_selection_t file_selection;
    int file_location_editing, file_location_select_all;
    size_t file_location_cursor;
    char file_location_edit[FILE_MANAGER_PATH_LIMIT];
    int file_search_editing, file_search_select_all;
    size_t file_search_cursor;
    char file_search_query[FILE_MANAGER_PATH_LIMIT];
    char file_search_edit[FILE_MANAGER_PATH_LIMIT];
    uint8_t file_sort_mode;
    uint8_t file_show_hidden;
    uint32_t file_manager_action;
    int32_t file_menu_anchor_x;
    int32_t file_menu_anchor_y;
    int settings_menu_open;
    int32_t settings_menu_anchor_x;
    int32_t settings_menu_anchor_y;
    desktop_file_properties_t file_properties;
    char file_manager_edit[256];
    size_t file_manager_edit_length;
    int archive_mode;
    int archive_extract_confirm;
    welcome_zip_job_t archive_job;
    welcome_transfer_job_t transfer_job;
    int clipboard_selection_published;
    int clipboard_provider_privileged_global_seen;
    int clipboard_external_pending;
    int clipboard_external_verified;
    int keyboard_layout_toggle_pending;
    uint32_t keyboard_keymap_event_count;
    uint32_t settings_page;
    uint32_t settings_selected_category;
    int settings_category_directory;
    int settings_category_controls;
    int settings_compact_ui;
    int settings_modern_ui;
    int settings_modern_start_pending;
    int settings_pane;
    int settings_search_active;
    uint32_t settings_nav_scroll;
    uint32_t settings_content_scroll;
    uint32_t settings_search_selected;
    char settings_search[64];
    uint32_t shortcut_slot;
    uint32_t handler_type;
    uint64_t handler_entry_id;
    int handler_known;
    uint32_t shortcut_key;
    uint32_t shortcut_modifiers;
    int shortcut_known;
    uint32_t keyboard_layout;
    uint32_t input_language;
    int input_language_known;
    uint32_t input_language_pending;
    char language_query[32];
    int language_search_active;
    int ime_preferences_known;
    uint32_t ime_page_size;
    uint32_t ime_preferences_flags;
    uint32_t ime_user_dictionary_count;
    uint32_t keyboard_repeat_rate_hz;
    uint32_t keyboard_repeat_delay_ms;
    uint32_t pointer_speed_percent;
    uint32_t cursor_size_percent;
    uint32_t pointer_scroll_speed_percent;
    uint32_t pointer_primary_button;
    uint32_t pointer_double_click_ms;
    uint32_t pointer_style;
    uint32_t pointer_acceleration;
    int pointer_acceleration_known;
    uint32_t wallpaper_id;
    uint32_t wallpaper_custom;
    uint32_t dock_visible;
    int dock_visibility_known;
    uint32_t dock_auto_hide;
    int dock_auto_hide_known;
    uint32_t window_snap_distance;
    int window_snap_known;
    uint32_t desktop_accent;
    int desktop_accent_known;
    uint32_t dwm_theme;
    int dwm_theme_known;
    int dwm_dark;
    int dwm_dark_known;
    uint32_t session_lock_state;
    int session_lock_known;
    /* Single local account projection (no secrets). */
    int account_info_known;
    int account_state_known;
    uint32_t account_flags;
    char account_username[OS_USER_ACCOUNT_USERNAME_MAX];
    char account_display_name[OS_USER_ACCOUNT_DISPLAY_NAME_MAX];
    uint32_t power_confirm_action;
    uint32_t time_format;
    int time_format_known;
    uint64_t display_output_ref;
    uint32_t display_mode_count;
    uint32_t display_current_mode_index;
    uint32_t display_selected_mode_index;
    uint32_t display_mode_width;
    uint32_t display_mode_height;
    uint32_t display_mode_refresh_millihz;
    uint32_t display_mode_flags;
    int display_mode_known;
    uint32_t audio_volume;
    uint64_t audio_output_format;
    int audio_volume_known;
    int audio_state_known;
    uint32_t active_workspace;
    uint32_t selected_app_index;
    uint32_t app_directory_count;
    int session_bootstrap_pending;
    uint64_t session_bootstrap_retry_ms;
    uint64_t app_directory_generation;
    uint64_t app_directory_entry_ids[WELCOME_APP_DIRECTORY_LIMIT];
    char app_directory_names[WELCOME_APP_DIRECTORY_LIMIT][129];
    welcome_storage_volume_t storage_volumes[2];
    welcome_system_info_t system_info;
    int desktop_endpoint_handle;
    int time_format_endpoint_handle;
    int appearance_endpoint_handle;
    int file_data_broker_handle;
    int notification_endpoint_handle;
    int notification_broker_handle;
    int driver_control_endpoint_handle;
    int app_manager_endpoint_handle;
    int app_install_broker_handle;
    int sideload_ready;
    int sideload_confirm_pending;
    int sideload_installed;
    int installed_remove_pending;
    uint64_t sideload_entry_id;
    uint64_t sideload_elf_size;
    uint8_t sideload_elf_sha256[32];
    char sideload_application_id[129];
    char sideload_display_name[129];
    uint64_t installed_entry_ids[SETTINGS_INSTALLED_APP_LIMIT];
    char installed_application_ids[SETTINGS_INSTALLED_APP_LIMIT][129];
    uint32_t installed_app_count;
    uint32_t installed_selected;
    uint64_t settings_catalog_generation;
    uint32_t settings_app_count;
    uint32_t settings_app_capabilities[OS_BUILTIN_APP_COUNT];
    uint32_t settings_app_network_granted[OS_BUILTIN_APP_COUNT];
    uint32_t settings_app_network_declared[OS_BUILTIN_APP_COUNT];
    os_desktop_notification_record_v1_t notification_records[
        OS_DESKTOP_NOTIFICATION_HISTORY_MAX];
    uint32_t notification_record_count;
    uint32_t notification_selected;
    uint64_t notification_generation;
    char settings_last_app_summary[40];
    uint64_t driver_ids[SETTINGS_DRIVER_LIMIT];
    uint32_t driver_state_flags[SETTINGS_DRIVER_LIMIT];
    char driver_names[SETTINGS_DRIVER_LIMIT][32];
    uint32_t driver_count;
    uint32_t driver_selected;
    int highlighted;
    uint64_t desktop_generation;
    uint64_t desktop_target_generation;
    uint64_t desktop_target_window;
    uint64_t desktop_target_instance_id;
    uint32_t desktop_window_count;
    welcome_task_record_t task_records[TASK_MANAGER_ENTRY_LIMIT];
    uint32_t task_record_count;
    uint32_t task_selected;
    uint64_t task_confirm_instance_id;
    int process_metrics_endpoint_handle;
    uint64_t task_process_generation;
    uint32_t task_process_count;
    uint32_t task_process_flags;
    uint32_t task_cpu_tick_hz;
    int task_process_available;
    char terminal_lines[TERMINAL_LINE_LIMIT][TERMINAL_LINE_LENGTH];
    uint32_t terminal_line_count;
    uint32_t terminal_scroll_offset;
    uint32_t desktop_target_count;
    uint32_t desktop_selection_index;
    uint32_t desktop_target_workspace;
    char desktop_status[40];
    char desktop_target_title[40];
    int shift_down;
    int caps_locked;
    char typed[128];
    size_t typed_length;
    char preedit[64];
    char pending_preedit[64];
    char pending_commit[64];
    uint32_t pending_delete_before;
    uint32_t pending_delete_after;
    int pending_preedit_set;
    int pending_commit_set;
    int pending_delete_set;
    int text_input_entered;
    int text_input_enabled;
    int text_input_compose_started;
    int32_t pointer_x;
    int32_t pointer_y;
};

static int welcome_settings_clipboard_roundtrip_test(welcome_app_t *app);
static int welcome_settings_receive_external_clipboard(welcome_app_t *app);
static void welcome_present(welcome_app_t *app);
static int welcome_file_manager_drop_resolve(welcome_app_t *app, int32_t x,
                                             int32_t y, char *path,
                                             size_t capacity,
                                             const char **label);
static void welcome_text_input_send_state(welcome_app_t *app, int enabled);
static char welcome_key_character(uint32_t key, int shifted, int caps);

static int welcome_time_format_request(welcome_app_t *app,
                                       uint32_t operation,
                                       uint32_t time_format) {
    if (!app ||
        (operation != OS_DESKTOP_OP_GET_TIME_FORMAT &&
         operation != OS_DESKTOP_OP_SET_TIME_FORMAT) ||
        (operation == OS_DESKTOP_OP_SET_TIME_FORMAT &&
         (!app->settings_mode ||
          time_format >= OS_DESKTOP_TIME_FORMAT_COUNT)))
        return -1;
    int endpoint_handle = app->clock_mode
        ? app->time_format_endpoint_handle : app->desktop_endpoint_handle;
    if (endpoint_handle < 0) return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = operation;
    if (operation == OS_DESKTOP_OP_SET_TIME_FORMAT)
        request.data[1] = time_format;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags != 0 || request.cap_handle >= 0 ||
        request.cap_rights != 0 || request.reserved != 0 ||
        request.data[0] != OS_DESKTOP_STATUS_OK ||
        request.data[1] >= OS_DESKTOP_TIME_FORMAT_COUNT ||
        request.data[2] != 0) {
        app->time_format_known = 0;
        if (app->settings_mode)
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "TIME FORMAT UNAVAILABLE");
        return -1;
    }
    app->time_format = (uint32_t)request.data[1];
    app->time_format_known = 1;
    if (app->settings_mode)
        snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
                 operation == OS_DESKTOP_OP_SET_TIME_FORMAT
                     ? "TIME FORMAT UPDATED" : "TIME FORMAT READY");
    return 0;
}

static int welcome_time_format_toggle(welcome_app_t *app) {
    if (!app || !app->time_format_known) {
        if (app)
            (void)welcome_time_format_request(
                app, OS_DESKTOP_OP_GET_TIME_FORMAT, 0);
        return -1;
    }
    uint32_t next = app->time_format == OS_DESKTOP_TIME_FORMAT_24_HOUR
        ? OS_DESKTOP_TIME_FORMAT_12_HOUR
        : OS_DESKTOP_TIME_FORMAT_24_HOUR;
    return welcome_time_format_request(
        app, OS_DESKTOP_OP_SET_TIME_FORMAT, next);
}

static int welcome_clock_refresh(welcome_app_t *app) {
    if (!app || !app->clock_mode) return 0;
    uint32_t previous_format = app->time_format;
    int format_known = welcome_time_format_request(
        app, OS_DESKTOP_OP_GET_TIME_FORMAT, 0) == 0;
    int format_changed = format_known &&
        (!app->clock_time_valid || previous_format != app->time_format);
    struct timespec now;
    struct tm utc;
    if (clock_gettime(CLOCK_REALTIME, &now) != 0) {
        if (app->clock_unavailable) return 0;
        snprintf(app->clock_time, sizeof(app->clock_time), "--:--:--");
        snprintf(app->clock_date, sizeof(app->clock_date), "TIME UNAVAILABLE");
        app->clock_time_valid = 0;
        app->clock_unavailable = 1;
        return 1;
    }
    if (!format_changed && app->clock_time_valid && !app->clock_unavailable &&
        app->clock_second == now.tv_sec)
        return 0;
    const char *time_pattern = app->time_format ==
            OS_DESKTOP_TIME_FORMAT_12_HOUR
        ? "%I:%M:%S %p" : "%H:%M:%S";
    if (!gmtime_r(&now.tv_sec, &utc) ||
        !strftime(app->clock_time, sizeof(app->clock_time), time_pattern,
                  &utc) ||
        !strftime(app->clock_date, sizeof(app->clock_date), "%Y-%m-%d",
                  &utc)) {
        if (app->clock_unavailable) return 0;
        snprintf(app->clock_time, sizeof(app->clock_time), "--:--:--");
        snprintf(app->clock_date, sizeof(app->clock_date), "TIME UNAVAILABLE");
        app->clock_time_valid = 0;
        app->clock_unavailable = 1;
        return 1;
    }
    app->clock_second = now.tv_sec;
    app->clock_time_valid = 1;
    app->clock_unavailable = 0;
    return 1;
}

static size_t welcome_utf8_character_size(const unsigned char *text) {
    if (!text || !text[0]) return 0;
    if (text[0] < 0x80U) return 1;
    if (text[0] >= 0xc2U && text[0] <= 0xdfU &&
        (text[1] & 0xc0U) == 0x80U)
        return 2;
    if (text[0] >= 0xe0U && text[0] <= 0xefU && text[1] && text[2] &&
        (text[1] & 0xc0U) == 0x80U && (text[2] & 0xc0U) == 0x80U &&
        !(text[0] == 0xe0U && text[1] < 0xa0U) &&
        !(text[0] == 0xedU && text[1] >= 0xa0U))
        return 3;
    if (text[0] >= 0xf0U && text[0] <= 0xf4U && text[1] && text[2] &&
        text[3] && (text[1] & 0xc0U) == 0x80U &&
        (text[2] & 0xc0U) == 0x80U && (text[3] & 0xc0U) == 0x80U &&
        !(text[0] == 0xf0U && text[1] < 0x90U) &&
        !(text[0] == 0xf4U && text[1] >= 0x90U))
        return 4;
    return 0;
}

static size_t welcome_utf8_prefix(const char *text, size_t limit) {
    if (!text) return 0;
    size_t offset = 0;
    while (offset < limit && text[offset]) {
        size_t length = welcome_utf8_character_size(
            (const unsigned char *)text + offset);
        if (!length || length > limit - offset) break;
        offset += length;
    }
    return offset;
}

static const uint8_t welcome_clipboard_example_payload[] =
    "OS unprivileged clipboard example";

static void welcome_clipboard_provider_send(void *data,
        struct wl_data_source *source, const char *mime_type, int32_t fd) {
    welcome_app_t *app = data;
    (void)source;
    if (!app || fd < 0 || !mime_type ||
        strcmp(mime_type, "text/plain;charset=utf-8") != 0) {
        if (fd >= 0) close(fd);
        return;
    }
    size_t offset = 0;
    size_t length = sizeof(welcome_clipboard_example_payload) - 1U;
    while (offset < length) {
        ssize_t written = write(fd, welcome_clipboard_example_payload + offset,
                                length - offset);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) break;
        offset += (size_t)written;
    }
    close(fd);
    if (offset == length) {
        puts("Clipboard Example: sent selected text to another client");
    } else {
        printf("Clipboard Example: text transfer failed after %zu/%zu bytes errno=%d\n",
               offset, length, errno);
    }
    fflush(stdout);
}

static void welcome_clipboard_provider_target(void *data,
        struct wl_data_source *source, const char *mime_type) {
    (void)data; (void)source; (void)mime_type;
}

static void welcome_clipboard_provider_cancelled(void *data,
        struct wl_data_source *source) {
    welcome_app_t *app = data;
    if (!app || app->clipboard_source != source) return;
    app->clipboard_source = NULL;
    app->clipboard_selection_published = 0;
    if (app->file_manager_mode) {
        free(app->file_manager_transfer_paths);
        app->file_manager_transfer_paths = NULL;
        app->file_manager_transfer_count = 0;
        ++app->file_manager_clipboard_generation;
        app->file_manager_transfer_cut = 0;
    }
    wl_data_source_destroy(source);
}

static void welcome_clipboard_provider_drop_performed(void *data,
        struct wl_data_source *source) {
    (void)data; (void)source;
}

static void welcome_clipboard_provider_dnd_finished(void *data,
        struct wl_data_source *source) {
    (void)data; (void)source;
}

static void welcome_clipboard_provider_action(void *data,
        struct wl_data_source *source, uint32_t action) {
    (void)data; (void)source; (void)action;
}

static const struct wl_data_source_listener
welcome_clipboard_provider_listener = {
    .target = welcome_clipboard_provider_target,
    .send = welcome_clipboard_provider_send,
    .cancelled = welcome_clipboard_provider_cancelled,
    .dnd_drop_performed = welcome_clipboard_provider_drop_performed,
    .dnd_finished = welcome_clipboard_provider_dnd_finished,
    .action = welcome_clipboard_provider_action,
};

static int welcome_clipboard_provider_publish(welcome_app_t *app,
                                              uint32_t serial) {
    if (!app || !app->clipboard_provider_mode || !serial ||
        !app->clipboard_manager || !app->clipboard_device)
        return -1;
    if (app->clipboard_selection_published) return 0;
    if (!app->clipboard_source) {
        app->clipboard_source =
            wl_data_device_manager_create_data_source(app->clipboard_manager);
        if (!app->clipboard_source || wl_data_source_add_listener(
                app->clipboard_source,
                &welcome_clipboard_provider_listener, app) != 0) {
            if (app->clipboard_source)
                wl_data_source_destroy(app->clipboard_source);
            app->clipboard_source = NULL;
            return -1;
        }
        wl_data_source_offer(app->clipboard_source,
                             "text/plain;charset=utf-8");
    }
    wl_data_device_set_selection(app->clipboard_device,
                                 app->clipboard_source, serial);
    if (wl_display_flush(app->display) < 0) return -1;
    app->clipboard_selection_published = 1;
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             "TEXT READY TO SHARE");
    puts("Clipboard Example: standard wl_data_device selection offered after user input");
    fflush(stdout);
    welcome_present(app);
    return 0;
}

static int welcome_parse_named_handle(const char *argument,
                                      const char *prefix,
                                      int *handle_out) {
    if (!argument || !handle_out ||
        !prefix) return 0;
    size_t prefix_length = strlen(prefix);
    if (strncmp(argument, prefix, prefix_length) != 0 ||
        !argument[prefix_length]) return 0;
    unsigned value = 0;
    for (const char *cursor = argument + prefix_length; *cursor; ++cursor) {
        if (*cursor < '0' || *cursor > '9') return 0;
        unsigned digit = (unsigned)(*cursor - '0');
        if (digit >= OS_LINUX_CAP_HANDLE_LIMIT ||
            value > (OS_LINUX_CAP_HANDLE_LIMIT - 1U - digit) / 10U)
            return 0;
        value = value * 10U + digit;
    }
    *handle_out = (int)value;
    return 1;
}

static int welcome_parse_named_u32(const char *argument, const char *prefix,
                                   uint32_t maximum, uint32_t *value_out) {
    if (!argument || !prefix || !value_out) return 0;
    size_t prefix_length = strlen(prefix);
    if (strncmp(argument, prefix, prefix_length) != 0 ||
        !argument[prefix_length])
        return 0;
    uint32_t value = 0;
    for (const char *cursor = argument + prefix_length; *cursor; ++cursor) {
        if (*cursor < '0' || *cursor > '9') return 0;
        uint32_t digit = (uint32_t)(*cursor - '0');
        if (digit > maximum || value > (maximum - digit) / 10U) return 0;
        value = value * 10U + digit;
    }
    *value_out = value;
    return 1;
}

static int welcome_text_viewer_load(welcome_app_t *app, int cap_handle,
                                    uint32_t byte_count,
                                    uint32_t data_type_index) {
    if (!app || cap_handle < 0 ||
        cap_handle >= OS_LINUX_CAP_HANDLE_LIMIT || byte_count == 0 ||
        byte_count > OS_APP_DATA_TEXT_MAX_BYTES ||
        data_type_index != 0)
        return -1;
    long pages = syscall(OS_LINUX_SYS_MEMOBJ_GET_PAGES,
                         (uint64_t)cap_handle);
    if (pages != (long)(((uint64_t)byte_count + 4095U) / 4096U))
        return -1;
    if (syscall(OS_LINUX_SYS_MEMOBJ_MAP, (uint64_t)cap_handle,
                OS_LINUX_MEMOBJ_MAP_BASE, 0) != 0)
        return -1;
    const unsigned char *source =
        (const unsigned char *)(uintptr_t)OS_LINUX_MEMOBJ_MAP_BASE;
    size_t output = 0;
    for (uint32_t i = 0; i < byte_count &&
         output + 1U < sizeof(app->text_viewer_document); ++i) {
        unsigned char ch = source[i];
        if (ch == '\r') continue;
        if (ch == '\n') {
            app->text_viewer_document[output++] = '\n';
        } else if (ch == '\t') {
            app->text_viewer_document[output++] = ' ';
        } else if (ch >= 32U && ch <= 126U) {
            app->text_viewer_document[output++] = (char)ch;
        } else {
            app->text_viewer_document[output++] = '?';
        }
    }
    app->text_viewer_document[output] = '\0';
    int unmapped = syscall(OS_LINUX_SYS_MEMOBJ_UNMAP, (uint64_t)cap_handle,
                           OS_LINUX_MEMOBJ_MAP_BASE, 0) == 0;
    (void)syscall(OS_LINUX_SYS_CAP_REVOKE, (uint64_t)cap_handle,
                  OS_LINUX_CAP_READ | OS_LINUX_CAP_WRITE |
                      OS_LINUX_CAP_GRANT);
    if (unmapped) {
        printf("Text Viewer: loaded %u bytes\n", byte_count);
        fflush(stdout);
    }
    return unmapped ? 0 : -1;
}

static int welcome_image_viewer_load(welcome_app_t *app, int cap_handle,
                                     uint32_t byte_count, uint32_t type_index) {
    if (!app || cap_handle < 0 || cap_handle >= OS_LINUX_CAP_HANDLE_LIMIT ||
        !byte_count || byte_count > OS_APP_DATA_BMP_MAX_BYTES || type_index != 0)
        return -1;
    long pages = syscall(OS_LINUX_SYS_MEMOBJ_GET_PAGES, (uint64_t)cap_handle);
    if (pages != (long)(((uint64_t)byte_count + 4095U) / 4096U) ||
        syscall(OS_LINUX_SYS_MEMOBJ_MAP, (uint64_t)cap_handle,
                OS_LINUX_MEMOBJ_MAP_BASE, 0) != 0) return -1;
    uint8_t *bytes = malloc(byte_count);
    if (bytes) memcpy(bytes, (const void *)(uintptr_t)OS_LINUX_MEMOBJ_MAP_BASE,
                      byte_count);
    int unmapped = syscall(OS_LINUX_SYS_MEMOBJ_UNMAP, (uint64_t)cap_handle,
                           OS_LINUX_MEMOBJ_MAP_BASE, 0) == 0;
    (void)syscall(OS_LINUX_SYS_CAP_REVOKE, (uint64_t)cap_handle,
                  OS_LINUX_CAP_READ | OS_LINUX_CAP_WRITE | OS_LINUX_CAP_GRANT);
    os_bmp24_info_t image;
    if (!bytes || !unmapped || !os_bmp24_parse(bytes, byte_count, &image)) {
        free(bytes);
        return -1;
    }
    app->file_manager_bmp_bytes = bytes;
    app->file_manager_bmp = image;
    return 0;
}

static const char *welcome_file_manager_trash_home(const welcome_app_t *app) {
    if (!app) return NULL;
    if (!strncmp(app->file_manager_path, "/ext", 4U) &&
        (!app->file_manager_path[4] || app->file_manager_path[4] == '/'))
        return "/ext/home";
    return app->file_manager_has_data ? "/data/home" : "/ext/home";
}

static const char *welcome_file_manager_trash_path(const welcome_app_t *app) {
    const char *home = welcome_file_manager_trash_home(app);
    return home && !strcmp(home, "/data/home") ? "/data/home/.os-trash"
                                               : "/ext/home/.os-trash";
}

static int welcome_file_manager_in_trash(const welcome_app_t *app) {
    return app && !strcmp(app->file_manager_path, welcome_file_manager_trash_path(app));
}

static int welcome_file_manager_search_matches(const char *name,
                                                const char *query) {
    if (!query || !query[0]) return 1;
    if (!name) return 0;
    size_t name_length = strlen(name);
    size_t query_length = strlen(query);
    if (!query_length) return 1;
    if (query_length > name_length) return 0;
    for (size_t start = 0; start + query_length <= name_length; ++start) {
        size_t i = 0;
        for (; i < query_length; ++i) {
            unsigned char a = (unsigned char)name[start + i];
            unsigned char b = (unsigned char)query[i];
            if (a >= 'A' && a <= 'Z')
                a = (unsigned char)(a + ('a' - 'A'));
            if (b >= 'A' && b <= 'Z')
                b = (unsigned char)(b + ('a' - 'A'));
            if (a != b) break;
        }
        if (i == query_length) return 1;
    }
    return 0;
}

/* File Manager sort modes: 0 = directory order, 1 = name ascending,
 * 2 = name descending, 3 = size ascending, 4 = size descending,
 * 5 = extension ascending, 6 = extension descending, 7 = modification time
 * ascending, 8 = modification time descending. Directories stay ahead of files
 * in every sorted mode. Name/extension modes compare ASCII case-insensitively;
 * size modes compare st_size, time modes compare st_mtime, then fall back to
 * name. */
static int welcome_file_manager_compare_text(const char *left_name,
    const char *right_name, int descending) {
    size_t index = 0;
    while (left_name[index] && right_name[index]) {
        unsigned char a = (unsigned char)left_name[index];
        unsigned char b = (unsigned char)right_name[index];
        if (a >= 'A' && a <= 'Z')
            a = (unsigned char)(a + ('a' - 'A'));
        if (b >= 'A' && b <= 'Z')
            b = (unsigned char)(b + ('a' - 'A'));
        if (a != b) {
            int result = a < b ? -1 : 1;
            return descending ? -result : result;
        }
        ++index;
    }
    if (left_name[index] != right_name[index]) {
        int result = (unsigned char)left_name[index] <
                (unsigned char)right_name[index] ? -1 : 1;
        return descending ? -result : result;
    }
    int result = strcmp(left_name, right_name);
    return descending ? -result : result;
}

static const char *welcome_file_manager_extension(const char *name) {
    if (!name) return "";
    const char *dot = 0;
    for (const char *cursor = name; *cursor; ++cursor) {
        if (*cursor == '.') dot = cursor;
    }
    return dot && dot != name ? dot + 1 : "";
}

static int welcome_file_manager_sort_compare(const welcome_file_entry_t *left,
    const welcome_file_entry_t *right, uint8_t mode) {
    if (left->is_directory != right->is_directory)
        return left->is_directory ? -1 : 1;
    if (mode == 3U || mode == 4U) {
        if (left->size != right->size) {
            int result = left->size < right->size ? -1 : 1;
            return mode == 4U ? -result : result;
        }
    }
    if (mode == 5U || mode == 6U) {
        int result = welcome_file_manager_compare_text(
            welcome_file_manager_extension(left->display_name),
            welcome_file_manager_extension(right->display_name),
            mode == 6U);
        if (result != 0) return result;
    }
    if (mode == 7U || mode == 8U) {
        if (left->mtime != right->mtime) {
            int result = left->mtime < right->mtime ? -1 : 1;
            return mode == 8U ? -result : result;
        }
    }
    return welcome_file_manager_compare_text(
        left->display_name, right->display_name, mode == 2U);
}

static void welcome_file_manager_sort_entries(welcome_app_t *app) {
    if (!app || app->file_sort_mode == 0U) return;
    for (uint32_t i = 1U; i < app->file_manager_entry_count; ++i) {
        welcome_file_entry_t entry = app->file_manager_entries[i];
        uint32_t j = i;
        while (j > 0U && welcome_file_manager_sort_compare(
                &entry, &app->file_manager_entries[j - 1U],
                app->file_sort_mode) < 0) {
            app->file_manager_entries[j] = app->file_manager_entries[j - 1U];
            --j;
        }
        app->file_manager_entries[j] = entry;
    }
}

static const char *welcome_file_manager_sort_label(const welcome_app_t *app) {
    if (!app) return "Sort";
    if (app->file_sort_mode == 1U) return "Name A-Z";
    if (app->file_sort_mode == 2U) return "Name Z-A";
    if (app->file_sort_mode == 3U) return "Size 0-9";
    if (app->file_sort_mode == 4U) return "Size 9-0";
    if (app->file_sort_mode == 5U) return "Ext A-Z";
    if (app->file_sort_mode == 6U) return "Ext Z-A";
    if (app->file_sort_mode == 7U) return "Date 0-1";
    if (app->file_sort_mode == 8U) return "Date 1-0";
    return "Sort";
}

static const char *welcome_file_manager_hidden_label(const welcome_app_t *app) {
    if (!app) return "Hidden";
    return app->file_show_hidden ? "Hidden*" : "Hidden";
}

static int welcome_file_manager_refresh(welcome_app_t *app) {
    if (!app || !app->file_manager_path[0] ||
        !app->file_manager_entries) return -1;
    free(app->file_manager_bmp_bytes);
    app->file_manager_bmp_bytes = NULL;
    app->file_manager_entry_count = 0;
    app->file_manager_more_entries = 0;
    app->file_manager_preview = 0;
    app->file_manager_page = 0;
    app->file_manager_modern_scroll = 0;
    os_file_selection_clear(&app->file_selection);
    app->file_manager_action = 0;
    int fd = open(app->file_manager_path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "DIRECTORY UNAVAILABLE");
        return -1;
    }
    uint64_t records[512];
    int parse_error = 0;
    for (;;) {
        ssize_t byte_count = getdents64(fd, records, sizeof(records));
        if (byte_count < 0 || (uint64_t)byte_count > sizeof(records)) {
            app->file_manager_entry_count = 0;
            app->file_manager_more_entries = 0;
            (void)close(fd);
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "DIRECTORY READ FAILED");
            return -1;
        }
        if (!byte_count) break;
        size_t offset = 0;
        while (offset < (size_t)byte_count) {
            const welcome_linux_dirent64_t *entry =
                (const welcome_linux_dirent64_t *)((const uint8_t *)records +
                                                    offset);
            size_t minimum = offsetof(welcome_linux_dirent64_t, name) + 1U;
            if (entry->record_length < minimum ||
                entry->record_length > (size_t)byte_count - offset) {
                parse_error = 1;
                break;
            }
            size_t name_capacity = entry->record_length -
                offsetof(welcome_linux_dirent64_t, name);
            size_t name_length = 0;
            while (name_length < name_capacity && entry->name[name_length])
                ++name_length;
            if (name_length == name_capacity ||
                name_length >= sizeof(app->file_manager_entries[0].name)) {
                parse_error = 1;
                break;
            }
            int is_dotdir =
                (name_length == 1U && entry->name[0] == '.') ||
                (name_length == 2U && entry->name[0] == '.' &&
                 entry->name[1] == '.');
            int is_hidden = name_length > 0U && entry->name[0] == '.';
            if (!is_dotdir && (!is_hidden || app->file_show_hidden)) {
                if (app->file_manager_entry_count ==
                    FILE_MANAGER_ENTRY_LIMIT) {
                    app->file_manager_more_entries = 1;
                    offset = (size_t)byte_count;
                    break;
                }
                welcome_file_entry_t *target = &app->file_manager_entries[
                    app->file_manager_entry_count++];
                memcpy(target->name, entry->name, name_length);
                target->name[name_length] = '\0';
                for (size_t i = 0; i < name_length; ++i) {
                    unsigned char ch = (unsigned char)entry->name[i];
                    target->display_name[i] = ch >= 32U && ch <= 126U
                        ? (char)ch : '?';
                }
                target->display_name[name_length] = '\0';
                target->type = entry->type;
                target->is_directory = entry->type == 4U;
                target->size = 0;
                target->mtime = 0;
                char entry_path[FILE_MANAGER_PATH_LIMIT + 257U];
                int entry_path_length = snprintf(
                    entry_path, sizeof(entry_path), "%s/%s",
                    app->file_manager_path, target->name);
                if (entry_path_length > 0 &&
                    (size_t)entry_path_length < sizeof(entry_path)) {
                    struct stat entry_info;
                    if (stat(entry_path, &entry_info) == 0) {
                        target->size = (uint64_t)entry_info.st_size;
                        target->mtime = (uint64_t)entry_info.st_mtime;
                    }
                }
                if (welcome_file_manager_in_trash(app)) {
                    char origin[FILE_MANAGER_PATH_LIMIT];
                    if (os_file_trash_origin(welcome_file_manager_trash_home(app),
                            target->name, origin, sizeof(origin)) == 0) {
                        const char *name = strrchr(origin, '/');
                        if (name) {
                            size_t n = strlen(name + 1);
                            if (n < sizeof(target->display_name)) {
                                for (size_t j = 0; j < n; ++j) {
                                    unsigned char ch = (unsigned char)name[1U + j];
                                    target->display_name[j] = ch >= 32U && ch <= 126U
                                        ? (char)ch : '?';
                                }
                                target->display_name[n] = '\0';
                            }
                        }
                    }
                }
            }
            offset += entry->record_length;
        }
        if (app->file_manager_entry_count == FILE_MANAGER_ENTRY_LIMIT &&
            app->file_manager_more_entries) {
            break;
        }
        if (parse_error) break;
        if (offset < (size_t)byte_count) break;
    }
    int close_result = close(fd);
    if (close_result != 0) {
        app->file_manager_entry_count = 0;
        app->file_manager_more_entries = 0;
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "DIRECTORY CLOSE FAILED");
        return -1;
    }
    if (parse_error) {
        app->file_manager_entry_count = 0;
        app->file_manager_more_entries = 0;
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "DIRECTORY ENTRY INVALID");
        return -1;
    }
    if (app->file_search_query[0]) {
        uint32_t kept = 0;
        for (uint32_t i = 0; i < app->file_manager_entry_count; ++i) {
            welcome_file_entry_t *entry = &app->file_manager_entries[i];
            if (!welcome_file_manager_search_matches(
                    entry->name, app->file_search_query) &&
                !welcome_file_manager_search_matches(
                    entry->display_name, app->file_search_query))
                continue;
            if (kept != i)
                app->file_manager_entries[kept] = *entry;
            ++kept;
        }
        app->file_manager_entry_count = kept;
    }
    welcome_file_manager_sort_entries(app);
    if (app->file_search_query[0]) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 app->file_manager_more_entries
                     ? "FIRST %u MATCHES (MORE HIDDEN)" : "%u MATCHES",
                 app->file_manager_entry_count);
    } else {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 app->file_manager_more_entries ? "FIRST %u ITEMS (MORE HIDDEN)"
                                               : "%u ITEMS",
                 app->file_manager_entry_count);
    }
    return 0;
}

static void welcome_file_manager_toggle_sort(welcome_app_t *app) {
    if (!app || app->archive_mode || app->file_manager_preview) return;
    app->file_sort_mode = (uint8_t)((app->file_sort_mode + 1U) % 9U);
    app->file_manager_page = 0;
    os_file_selection_clear(&app->file_selection);
    if (welcome_file_manager_refresh(app) != 0) return;
    static const char *const modes[] = {
        "off", "name_asc", "name_desc", "size_asc", "size_desc",
        "ext_asc", "ext_desc", "date_asc", "date_desc"
    };
    const char *first = app->file_manager_entry_count
        ? app->file_manager_entries[0].display_name : "";
    const char *last = app->file_manager_entry_count
        ? app->file_manager_entries[app->file_manager_entry_count - 1U].display_name
        : "";
    printf("File Manager: sort mode=%s path=%s entries=%u first=%s last=%s\n",
           modes[app->file_sort_mode], app->file_manager_path,
           app->file_manager_entry_count, first, last);
    fflush(stdout);
}

static void welcome_file_manager_toggle_hidden(welcome_app_t *app) {
    if (!app || app->archive_mode || app->file_manager_preview) return;
    app->file_show_hidden = (uint8_t)!app->file_show_hidden;
    app->file_manager_page = 0;
    os_file_selection_clear(&app->file_selection);
    if (welcome_file_manager_refresh(app) != 0) return;
    const char *first = app->file_manager_entry_count
        ? app->file_manager_entries[0].display_name : "";
    const char *last = app->file_manager_entry_count
        ? app->file_manager_entries[app->file_manager_entry_count - 1U].display_name
        : "";
    printf("File Manager: hidden mode=%s path=%s entries=%u first=%s last=%s\n",
           app->file_show_hidden ? "shown" : "hidden",
           app->file_manager_path, app->file_manager_entry_count, first, last);
    fflush(stdout);
}

/* Change history only after the destination has been read successfully. */
static int welcome_file_manager_navigate(welcome_app_t *app, const char *path,
                                          int direction) {
    if (!app || !path || !path[0] || strlen(path) >= sizeof(app->file_manager_path))
        return 0;
    app->file_manager_last_click_index = -1;
    if ((!strcmp(path, "/data/home/.os-trash") &&
         os_file_trash_prepare("/data/home") != 0) ||
        (!strcmp(path, "/ext/home/.os-trash") &&
         os_file_trash_prepare("/ext/home") != 0)) {
        snprintf(app->desktop_status, sizeof(app->desktop_status), "TRASH UNAVAILABLE");
        return 0;
    }
    char previous[FILE_MANAGER_PATH_LIMIT], destination[FILE_MANAGER_PATH_LIMIT];
    char previous_search[sizeof(app->file_search_query)];
    int had_search = app->file_search_query[0] != 0;
    memcpy(previous, app->file_manager_path, sizeof(previous));
    memcpy(previous_search, app->file_search_query, sizeof(previous_search));
    app->file_search_query[0] = '\0';
    app->file_search_editing = 0;
    app->file_search_select_all = 0;
    app->file_search_cursor = 0;
    snprintf(destination, sizeof(destination), "%s", path);
    snprintf(app->file_manager_path, sizeof(app->file_manager_path), "%s", destination);
    if (welcome_file_manager_refresh(app) != 0) {
        memcpy(app->file_manager_path, previous, sizeof(previous));
        memcpy(app->file_search_query, previous_search, sizeof(previous_search));
        (void)welcome_file_manager_refresh(app);
        snprintf(app->desktop_status, sizeof(app->desktop_status), "DIRECTORY UNAVAILABLE");
        return 0;
    }
    if (direction) (void)os_file_history_step(&app->file_manager_history, direction);
    else (void)os_file_history_visit(&app->file_manager_history, destination);
    if (app->file_manager_modern_ui) {
        app->file_manager_category = OS_FM_CATEGORY_ALL;
        app->file_manager_modern_scroll = 0;
    }
    printf("File Manager: history %s path=%s\n",
           direction < 0 ? "back" : direction > 0 ? "forward" : "visit", destination);
    if (had_search) {
        printf("File Manager: search cleared path=%s\n", destination);
    }
    fflush(stdout);
    return 1;
}

static void welcome_file_manager_history_move(welcome_app_t *app, int direction) {
    const char *path = os_file_history_peek(&app->file_manager_history, direction);
    if (path) (void)welcome_file_manager_navigate(app, path, direction);
}

static void welcome_file_manager_location_begin(welcome_app_t *app) {
    snprintf(app->file_location_edit, sizeof(app->file_location_edit), "%s", app->file_manager_path);
    app->file_location_cursor = strlen(app->file_location_edit);
    app->file_location_select_all = 1;
    app->file_location_editing = 1;
    app->file_search_editing = 0;
    app->file_manager_last_click_index = -1;
}

static void welcome_file_manager_search_begin(welcome_app_t *app) {
    snprintf(app->file_search_edit, sizeof(app->file_search_edit), "%s",
             app->file_search_query);
    app->file_search_cursor = strlen(app->file_search_edit);
    app->file_search_select_all = 1;
    app->file_search_editing = 1;
    app->file_location_editing = 0;
    app->file_manager_last_click_index = -1;
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             "SEARCH: TYPE NAME, ENTER TO APPLY");
}

enum {
    FILE_ACTION_NONE,
    FILE_ACTION_MENU,
    FILE_ACTION_NEW_FOLDER,
    FILE_ACTION_NEW_FILE,
    FILE_ACTION_RENAME,
    FILE_ACTION_DELETE,
    FILE_ACTION_COPY,
    FILE_ACTION_CUT,
    FILE_ACTION_PASTE,
    FILE_ACTION_OPEN_TRASH,
    FILE_ACTION_RESTORE,
    FILE_ACTION_COMPRESS,
    FILE_ACTION_PROPERTIES
};

/* Only the two home directories are writable for this application. */
static int welcome_file_manager_writable_path(const char *path) {
    if (!path) return 0;
    const char *roots[] = {"/data/home", "/ext/home"};
    for (size_t i = 0; i < sizeof(roots) / sizeof(roots[0]); ++i) {
        size_t n = strlen(roots[i]);
        if (strncmp(path, roots[i], n) == 0 &&
            (path[n] == '\0' || path[n] == '/')) {
            const char *relative = path + n;
            if (*relative == '/') ++relative;
            return strncmp(relative, ".os-trash", 9U) ||
                (relative[9] && relative[9] != '/');
        }
    }
    return 0;
}

static int welcome_file_manager_writable(const welcome_app_t *app) {
    return app && !app->archive_mode &&
        welcome_file_manager_writable_path(app->file_manager_path);
}

static int welcome_file_manager_name_valid(const char *name) {
    if (!name || !*name || strcmp(name, ".") == 0 ||
        strcmp(name, "..") == 0) return 0;
    for (size_t i = 0; name[i]; ++i) {
        unsigned char ch = (unsigned char)name[i];
        if (i >= 255U || ch < 32U || ch == 127U ||
            ch == '/' || ch == '\\') return 0;
    }
    return 1;
}

static int welcome_file_manager_join(const welcome_app_t *app,
                                     const char *name, char *path,
                                     size_t capacity) {
    if (!welcome_file_manager_name_valid(name)) return -1;
    int n = snprintf(path, capacity, "%s/%s", app->file_manager_path, name);
    return n > 0 && (size_t)n < capacity ? 0 : -1;
}

static int welcome_file_manager_selected_valid(const welcome_app_t *app) {
    return app->file_selection.focus >= 0 &&
        (uint32_t)app->file_selection.focus < app->file_manager_entry_count;
}

static void welcome_file_manager_select(welcome_app_t *app, uint32_t index,
                                        int toggle, int extend) {
    if (index >= app->file_manager_entry_count) return;
    os_file_selection_select(&app->file_selection, index, toggle, extend);
    uint32_t count = os_file_selection_count(&app->file_selection);
    if (count > 1U) {
        printf("File Manager: selection count=%u\n", count);
        fflush(stdout);
    }
}

static void welcome_file_manager_report_selection(const welcome_app_t *app) {
    if (welcome_file_manager_selected_valid(app)) {
        printf("File Manager: selection index=%u name=%s\n",
            (unsigned)app->file_selection.focus,
            app->file_manager_entries[app->file_selection.focus].name);
        fflush(stdout);
    }
}

enum { FILE_CLIPBOARD_GNOME = 1U, FILE_CLIPBOARD_URI = 2U };

static uint64_t welcome_file_clipboard_now(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return 0;
    return (uint64_t)now.tv_sec * 1000U + (uint64_t)now.tv_nsec / 1000000U;
}

typedef struct {
    int fd;
    size_t length;
    char payload[];
} welcome_clipboard_write_t;

static void *welcome_file_clipboard_write(void *context) {
    welcome_clipboard_write_t *job = context;
    sigset_t blocked;
    sigemptyset(&blocked);
    sigaddset(&blocked, SIGPIPE);
    (void)pthread_sigmask(SIG_BLOCK, &blocked, NULL);
    int flags = fcntl(job->fd, F_GETFL);
    if (flags >= 0) (void)fcntl(job->fd, F_SETFL, flags | O_NONBLOCK);
    uint64_t deadline = welcome_file_clipboard_now() + 5000U;
    size_t offset = 0;
    while (offset < job->length && welcome_file_clipboard_now() < deadline) {
        struct pollfd out = { .fd = job->fd, .events = POLLOUT };
        int ready = poll(&out, 1, 100);
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0 || (out.revents & (POLLERR | POLLHUP | POLLNVAL))) break;
        if (!ready || !(out.revents & POLLOUT)) continue;
        ssize_t n = write(job->fd, job->payload + offset, job->length - offset);
        if (n > 0) offset += (size_t)n;
        else if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        else break;
    }
    if (offset == job->length) {
        puts("File Manager: clipboard source sent file URI");
        fflush(stdout);
    }
    close(job->fd);
    free(job);
    return NULL;
}

static void welcome_file_clipboard_send(void *data, struct wl_data_source *source,
                                         const char *mime_type, int32_t fd) {
    welcome_app_t *app = data;
    int gnome = mime_type && !strcmp(mime_type, OS_FILE_CLIPBOARD_GNOME_MIME);
    int uri = mime_type && !strcmp(mime_type, OS_FILE_CLIPBOARD_URI_MIME);
    if (fd < 0) return;
    int drag = app && source == app->file_drag_source;
    const os_file_clipboard_path_t *paths = drag
        ? app->file_drag_paths : (app ? app->file_manager_transfer_paths : NULL);
    size_t count = drag ? app->file_drag_count
        : (app ? app->file_manager_transfer_count : 0);
    int cut = drag ? 0 : (app ? app->file_manager_transfer_cut : 0);
    size_t capacity = app && count <= OS_FILE_CLIPBOARD_LIST_LIMIT
        ? count * OS_FILE_CLIPBOARD_PAYLOAD_MAX : 0;
    welcome_clipboard_write_t *job = capacity ? malloc(sizeof(*job) + capacity) : NULL;
    if (!job || !app || (source != app->clipboard_source && !drag) ||
        (!gnome && !uri) ||
        os_file_clipboard_encode_list(paths, count, cut, gnome,
            job->payload, capacity, &job->length) != 0) {
        free(job);
        close(fd);
        return;
    }
    job->fd = fd;
    pthread_t thread;
    if (pthread_create(&thread, NULL, welcome_file_clipboard_write, job) != 0) {
        close(fd);
        free(job);
    } else (void)pthread_detach(thread);
}

static const struct wl_data_source_listener welcome_file_clipboard_source_listener = {
    .target = welcome_clipboard_provider_target,
    .send = welcome_file_clipboard_send,
    .cancelled = welcome_clipboard_provider_cancelled,
    .dnd_drop_performed = welcome_clipboard_provider_drop_performed,
    .dnd_finished = welcome_clipboard_provider_dnd_finished,
    .action = welcome_clipboard_provider_action,
};

static void welcome_file_drag_source_target(void *data,
        struct wl_data_source *source, const char *mime_type) {
    (void)data;
    (void)source;
    (void)mime_type;
}

static void welcome_file_drag_source_cleanup(welcome_app_t *app,
        struct wl_data_source *source, const char *reason) {
    if (!app) return;
    if (source && source == app->file_drag_source) {
        app->file_drag_source = NULL;
        wl_data_source_destroy(source);
    }
    free(app->file_drag_paths);
    app->file_drag_paths = NULL;
    app->file_drag_count = 0;
    app->file_drag_press_valid = 0;
    app->file_drag_active = app->file_drag_offer != NULL;
    if (app->file_manager_mode) {
        (void)welcome_file_manager_refresh(app);
        printf("File Manager: drag %s\n", reason);
        fflush(stdout);
        snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
                 !strcmp(reason, "finished") ? "DRAG FINISHED" :
                 "DRAG CANCELLED");
    }
    welcome_present(app);
}

static void welcome_file_drag_source_cancelled(void *data,
        struct wl_data_source *source) {
    welcome_app_t *app = data;
    if (!app || source != app->file_drag_source) return;
    welcome_file_drag_source_cleanup(app, source, "cancelled");
}

static void welcome_file_drag_source_drop_performed(void *data,
        struct wl_data_source *source) {
    welcome_app_t *app = data;
    if (app && source == app->file_drag_source)
        printf("File Manager: drag drop performed\n");
}

static void welcome_file_drag_source_dnd_finished(void *data,
        struct wl_data_source *source) {
    welcome_app_t *app = data;
    if (!app || source != app->file_drag_source) return;
    welcome_file_drag_source_cleanup(app, source, "finished");
}

static void welcome_file_drag_source_action(void *data,
        struct wl_data_source *source, uint32_t action) {
    welcome_app_t *app = data;
    if (app && source == app->file_drag_source)
        app->file_drag_action = action;
}

static const struct wl_data_source_listener welcome_file_drag_source_listener = {
    .target = welcome_file_drag_source_target,
    .send = welcome_file_clipboard_send,
    .cancelled = welcome_file_drag_source_cancelled,
    .dnd_drop_performed = welcome_file_drag_source_drop_performed,
    .dnd_finished = welcome_file_drag_source_dnd_finished,
    .action = welcome_file_drag_source_action,
};

static void welcome_file_clipboard_offer_mime(void *data,
        struct wl_data_offer *offer, const char *mime_type) {
    welcome_app_t *app = data;
    if (!app || !mime_type ||
        (offer != app->file_clipboard_pending_offer &&
         offer != app->file_drag_offer)) return;
    if (!strcmp(mime_type, OS_FILE_CLIPBOARD_GNOME_MIME))
        app->file_clipboard_pending_types |= FILE_CLIPBOARD_GNOME;
    if (!strcmp(mime_type, OS_FILE_CLIPBOARD_URI_MIME))
        app->file_clipboard_pending_types |= FILE_CLIPBOARD_URI;
}

static void welcome_file_clipboard_offer_source_actions(void *data,
        struct wl_data_offer *offer, uint32_t actions) {
    (void)data; (void)offer; (void)actions;
}

static void welcome_file_clipboard_offer_action(void *data,
        struct wl_data_offer *offer, uint32_t action) {
    welcome_app_t *app = data;
    if (!app) return;
    if (offer == app->file_drag_offer ||
        offer == app->file_clipboard_pending_offer)
        app->file_drag_action = action;
}

static const struct wl_data_offer_listener welcome_file_clipboard_offer_listener = {
    .offer = welcome_file_clipboard_offer_mime,
    .source_actions = welcome_file_clipboard_offer_source_actions,
    .action = welcome_file_clipboard_offer_action,
};

static void welcome_file_clipboard_data_offer(void *data,
        struct wl_data_device *device, struct wl_data_offer *offer) {
    welcome_app_t *app = data;
    (void)device;
    if (app->file_clipboard_pending_offer)
        wl_data_offer_destroy(app->file_clipboard_pending_offer);
    app->file_clipboard_pending_offer = offer;
    app->file_clipboard_pending_types = 0;
    if (wl_data_offer_add_listener(offer, &welcome_file_clipboard_offer_listener,
                                   app) != 0) {
        wl_data_offer_destroy(offer);
        app->file_clipboard_pending_offer = NULL;
    }
}

static int welcome_file_drag_has_uri(const welcome_app_t *app) {
    return app && app->file_drag_offer &&
        (app->file_drag_offer_types & FILE_CLIPBOARD_URI) != 0;
}

static void welcome_file_manager_drag_present(welcome_app_t *app) {
    if (app && app->file_manager_mode && app->file_manager_modern_ui)
        welcome_present(app);
}

static void welcome_file_clipboard_enter(void *data, struct wl_data_device *device,
        uint32_t serial, struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y,
        struct wl_data_offer *offer) {
    welcome_app_t *app = data;
    (void)device; (void)surface;
    app->file_drag_enter_serial = serial;
    app->file_drag_x = wl_fixed_to_int(x);
    app->file_drag_y = wl_fixed_to_int(y);
    if (offer) {
        if (app->file_drag_offer && app->file_drag_offer != offer)
            wl_data_offer_destroy(app->file_drag_offer);
        app->file_drag_offer = offer;
        if (app->file_clipboard_pending_offer == offer) {
            app->file_drag_offer_types = app->file_clipboard_pending_types;
            app->file_clipboard_pending_offer = NULL;
            app->file_clipboard_pending_types = 0;
        }
        if (welcome_file_drag_has_uri(app)) {
            uint32_t preferred = (app->control_down
                ? WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY
                : WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE);
            wl_data_offer_set_actions(offer,
                WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE |
                WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY, preferred);
            wl_data_offer_accept(offer, serial, OS_FILE_CLIPBOARD_URI_MIME);
        }
    }
    app->file_drag_active = 1;
    welcome_file_manager_drag_present(app);
}

static void welcome_file_clipboard_leave(void *data, struct wl_data_device *device) {
    welcome_app_t *app = data;
    (void)device;
    if (app->file_drag_offer) {
        wl_data_offer_destroy(app->file_drag_offer);
        app->file_drag_offer = NULL;
    }
    app->file_drag_x = -1;
    app->file_drag_y = -1;
    app->file_drag_offer_types = 0;
    if (!app->file_drag_source) app->file_drag_active = 0;
    welcome_file_manager_drag_present(app);
}

static void welcome_file_clipboard_motion(void *data, struct wl_data_device *device,
        uint32_t time, wl_fixed_t x, wl_fixed_t y) {
    welcome_app_t *app = data;
    (void)device; (void)time;
    int32_t px = wl_fixed_to_int(x), py = wl_fixed_to_int(y);
    int changed = px != app->file_drag_x || py != app->file_drag_y;
    app->file_drag_x = px;
    app->file_drag_y = py;
    if (welcome_file_drag_has_uri(app)) {
        uint32_t preferred = (app->control_down
            ? WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY
            : WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE);
        wl_data_offer_set_actions(app->file_drag_offer,
            WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE |
            WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY, preferred);
        wl_data_offer_accept(app->file_drag_offer, app->file_drag_enter_serial,
                             OS_FILE_CLIPBOARD_URI_MIME);
    }
    if (changed) welcome_file_manager_drag_present(app);
}

static void welcome_file_clipboard_drop(void *data, struct wl_data_device *device) {
    welcome_app_t *app = data;
    (void)device;
    struct wl_data_offer *offer = app->file_drag_offer;
    if (!offer) return;
    char destination[FILE_MANAGER_PATH_LIMIT];
    const char *label = NULL;
    if (!welcome_file_drag_has_uri(app) ||
        welcome_file_manager_drop_resolve(app, app->file_drag_x,
            app->file_drag_y, destination, sizeof(destination), &label) != 0) {
        printf("File Manager: drag drop rejected at=%d,%d\n",
               app->file_drag_x, app->file_drag_y);
        fflush(stdout);
        wl_data_offer_destroy(offer);
        app->file_drag_offer = NULL;
        app->file_drag_active = app->file_drag_source != NULL;
        welcome_present(app);
        return;
    }
    if (app->file_clipboard_read_fd >= 0) {
        printf("File Manager: drag drop ignored, clipboard read busy\n");
        fflush(stdout);
        return;
    }
    if (!app->file_clipboard_buffer)
        app->file_clipboard_buffer = malloc(OS_FILE_CLIPBOARD_LIST_PAYLOAD_MAX);
    int fds[2];
    if (!app->file_clipboard_buffer ||
        pipe2(fds, O_CLOEXEC | O_NONBLOCK) != 0) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "DRAG DROP UNAVAILABLE");
        wl_data_offer_destroy(offer);
        app->file_drag_offer = NULL;
        app->file_drag_active = app->file_drag_source != NULL;
        welcome_present(app);
        return;
    }
    app->file_clipboard_receive_gnome = 0;
    app->file_clipboard_receive_drag = 1;
    app->file_clipboard_read_fd = fds[0];
    app->file_clipboard_received = 0;
    app->file_clipboard_deadline = welcome_file_clipboard_now() + 5000U;
    snprintf(app->file_clipboard_destination,
             sizeof(app->file_clipboard_destination), "%s", destination);
    app->file_drag_receive_move =
        app->file_drag_action != WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY;
    app->file_drag_finish_offer = offer;
    app->file_drag_offer = NULL;
    wl_data_offer_receive(offer, OS_FILE_CLIPBOARD_URI_MIME, fds[1]);
    close(fds[1]);
    printf("File Manager: drag drop requesting files target=%s (%s) action=%s\n",
           destination, label ? label : "current",
           app->file_drag_receive_move ? "move" : "copy");
    fflush(stdout);
    snprintf(app->desktop_status, sizeof(app->desktop_status), "READING DRAG DATA");
    welcome_present(app);
}

static void welcome_file_clipboard_selection(void *data,
        struct wl_data_device *device, struct wl_data_offer *offer) {
    welcome_app_t *app = data;
    (void)device;
    if (app->file_clipboard_offer && app->file_clipboard_offer != offer)
        wl_data_offer_destroy(app->file_clipboard_offer);
    app->file_clipboard_offer = offer;
    app->file_clipboard_types = offer && offer == app->file_clipboard_pending_offer
        ? app->file_clipboard_pending_types : 0U;
    if (offer == app->file_clipboard_pending_offer) {
        app->file_clipboard_pending_offer = NULL;
        app->file_clipboard_pending_types = 0;
    }
}

static const struct wl_data_device_listener welcome_file_clipboard_device_listener = {
    .data_offer = welcome_file_clipboard_data_offer,
    .enter = welcome_file_clipboard_enter,
    .leave = welcome_file_clipboard_leave,
    .motion = welcome_file_clipboard_motion,
    .drop = welcome_file_clipboard_drop,
    .selection = welcome_file_clipboard_selection,
};

static int welcome_file_clipboard_start(welcome_app_t *app) {
    if (!app->file_manager_mode) return 0;
    if (!app->clipboard_manager || !app->seat) return -1;
    app->clipboard_device = wl_data_device_manager_get_data_device(
        app->clipboard_manager, app->seat);
    return app->clipboard_device && wl_data_device_add_listener(app->clipboard_device,
        &welcome_file_clipboard_device_listener, app) == 0 ? 0 : -1;
}

static int welcome_file_clipboard_publish(welcome_app_t *app,
        os_file_clipboard_path_t *paths, size_t count, int cut) {
    char check[OS_FILE_CLIPBOARD_PAYLOAD_MAX];
    size_t length;
    if (!app->clipboard_manager || !app->clipboard_device ||
        !app->file_clipboard_input_serial || !paths || !count ||
        count > OS_FILE_CLIPBOARD_LIST_LIMIT) return -1;
    for (size_t i = 0; i < count; ++i)
        if (os_file_clipboard_encode(paths[i], cut, 1, check, sizeof(check), &length) != 0)
            return -1;
    struct wl_data_source *source =
        wl_data_device_manager_create_data_source(app->clipboard_manager);
    if (!source || wl_data_source_add_listener(source,
            &welcome_file_clipboard_source_listener, app) != 0) {
        if (source) wl_data_source_destroy(source);
        return -1;
    }
    wl_data_source_offer(source, OS_FILE_CLIPBOARD_GNOME_MIME);
    wl_data_source_offer(source, OS_FILE_CLIPBOARD_URI_MIME);
    struct wl_data_source *old = app->clipboard_source;
    app->clipboard_source = source;
    free(app->file_manager_transfer_paths);
    app->file_manager_transfer_paths = paths;
    app->file_manager_transfer_count = count;
    ++app->file_manager_clipboard_generation;
    app->file_manager_transfer_cut = cut;
    wl_data_device_set_selection(app->clipboard_device, source, app->file_clipboard_input_serial);
    if (old) wl_data_source_destroy(old);
    app->clipboard_selection_published = 1;
    return 0;
}

/* Start a real data-device drag for the selected entries.  The compositor
 * routes it to another File Manager window (drop target), to the desktop
 * (the compositor itself receives the uri-list), or cancels it. */
static int welcome_file_manager_drag_begin(welcome_app_t *app, uint32_t serial) {
    if (!app || !app->file_manager_mode || !app->clipboard_manager ||
        !app->clipboard_device || !app->surface || !serial ||
        app->file_drag_active || app->file_manager_action ||
        welcome_file_manager_in_trash(app)) return -1;
    size_t count = os_file_selection_count(&app->file_selection);
    if (!count || count > OS_FILE_CLIPBOARD_LIST_LIMIT) return -1;
    os_file_clipboard_path_t *paths = calloc(count, sizeof(*paths));
    if (!paths) return -1;
    size_t n = 0;
    for (uint32_t i = 0; i < app->file_manager_entry_count; ++i) {
        if (!os_file_selection_contains(&app->file_selection, i)) continue;
        if (n >= count ||
            welcome_file_manager_join(app, app->file_manager_entries[i].name,
                                      paths[n], sizeof(paths[n])) != 0) {
            free(paths);
            return -1;
        }
        ++n;
    }
    if (!n) { free(paths); return -1; }
    struct wl_data_source *source =
        wl_data_device_manager_create_data_source(app->clipboard_manager);
    if (!source) { free(paths); return -1; }
    if (wl_data_source_add_listener(source, &welcome_file_drag_source_listener,
                                    app) != 0) {
        wl_data_source_destroy(source);
        free(paths);
        return -1;
    }
    wl_data_source_offer(source, OS_FILE_CLIPBOARD_GNOME_MIME);
    wl_data_source_offer(source, OS_FILE_CLIPBOARD_URI_MIME);
    wl_data_source_set_actions(source, WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE |
                                       WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
    free(app->file_drag_paths);
    app->file_drag_paths = paths;
    app->file_drag_count = n;
    app->file_drag_source = source;
    app->file_drag_action = 0;
    app->file_drag_active = 1;
    app->file_drag_press_valid = 0;
    wl_data_device_start_drag(app->clipboard_device, source, app->surface,
                              NULL, serial);
    printf("File Manager: drag started count=%zu path=%s\n", n, paths[0]);
    fflush(stdout);
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             "DRAGGING %zu ITEM%s", n, n == 1 ? "" : "S");
    return 0;
}

static void welcome_file_manager_transfer_select(welcome_app_t *app, int cut) {
    if (welcome_file_manager_in_trash(app) || !welcome_file_manager_selected_valid(app) ||
        (cut && !welcome_file_manager_writable(app))) {
        snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
                 cut ? "SELECT A WRITABLE ITEM" : "SELECT AN ITEM TO COPY");
        return;
    }
    size_t count = os_file_selection_count(&app->file_selection);
    os_file_clipboard_path_t *paths = count ? calloc(count, sizeof(*paths)) : NULL;
    if (!paths) return;
    size_t n = 0;
    for (uint32_t i = 0; i < app->file_manager_entry_count; ++i) {
        if (!os_file_selection_contains(&app->file_selection, i)) continue;
        if (welcome_file_manager_join(app, app->file_manager_entries[i].name,
                                      paths[n], sizeof(paths[n])) != 0) {
            free(paths);
            return;
        }
        ++n;
    }
    if (!n || welcome_file_clipboard_publish(app, paths, n, cut) != 0) {
        free(paths);
        snprintf(app->desktop_status, sizeof(app->desktop_status), "CLIPBOARD UNAVAILABLE");
        return;
    }
    snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
             cut ? "CUT READY - PASTE TO MOVE" : "COPY READY - PASTE TO COPY");
    printf("File Manager: transfer %s ready path=%s count=%zu\n",
           cut ? "cut" : "copy", paths[0], n);
    fflush(stdout);
}

static void *welcome_file_manager_transfer_worker(void *context) {
    welcome_transfer_job_t *job = context;
    job->result = 0;
    job->error = 0;
    job->completed = job->failed = 0;
    for (size_t i = 0; i < job->count; ++i) {
        if (__atomic_load_n(&job->cancel_requested, __ATOMIC_ACQUIRE)) {
            job->result = -1;
            if (!job->error) job->error = ECANCELED;
            job->failed += job->count - i;
            break;
        }
        const char *source = job->sources[i];
        const char *name = strrchr(source, '/');
        char destination[OS_FILE_CLIPBOARD_PATH_MAX + 257U];
        int n = name ? snprintf(destination, sizeof(destination), "%s/%s",
                                job->directory, name + 1) : -1;
        int cleanup_failed = 0, source_cleanup_failed = 0;
        int result = n > 0 && (size_t)n < sizeof(destination)
            ? (job->cut ? os_file_transfer_move_cancelable(source, destination,
                   &cleanup_failed, &source_cleanup_failed, &job->cancel_requested)
                        : os_file_transfer_copy_cancelable(source, destination,
                   &cleanup_failed, &job->cancel_requested)) : -1;
        if (result == 0) ++job->completed;
        else {
            job->result = -1;
            ++job->failed;
            if (!job->error) job->error = n <= 0 || (size_t)n >= sizeof(destination)
                ? EINVAL : errno;
        }
        if (cleanup_failed) job->cleanup_failed = 1;
        if (source_cleanup_failed) job->source_cleanup_failed = 1;
    }
    __atomic_store_n(&job->state, 2, __ATOMIC_RELEASE);
    return NULL;
}

static void welcome_file_manager_poll_transfer(welcome_app_t *app) {
    welcome_transfer_job_t *job = &app->transfer_job;
    if (__atomic_load_n(&job->state, __ATOMIC_ACQUIRE) != 2) return;
    (void)pthread_join(job->thread, NULL);
    int result = job->result, error = job->error;
    free(job->sources);
    job->sources = NULL;
    __atomic_store_n(&job->state, 0, __ATOMIC_RELEASE);
    printf("File Manager: transfer paste %s (errno=%d cleanup=%d)\n",
           result == 0 ? "PASS" : "FAIL", result == 0 ? 0 : error,
           job->cleanup_failed);
    printf("File Manager: transfer batch completed=%zu failed=%zu\n",
           job->completed, job->failed);
    fflush(stdout);
    if (job->cut && job->local_selection && job->completed &&
        app->clipboard_selection_published && app->file_manager_transfer_cut &&
        app->file_manager_clipboard_generation == job->clipboard_generation) {
        if (app->clipboard_source) wl_data_source_destroy(app->clipboard_source);
        app->clipboard_source = NULL;
        app->clipboard_selection_published = 0;
        free(app->file_manager_transfer_paths);
        app->file_manager_transfer_paths = NULL;
        app->file_manager_transfer_count = 0;
        app->file_manager_transfer_cut = 0;
        ++app->file_manager_clipboard_generation;
    }
    if (job->completed || job->source_cleanup_failed)
        (void)welcome_file_manager_refresh(app);
    if (result == 0) {
        snprintf(app->desktop_status, sizeof(app->desktop_status), "TRANSFER COMPLETE");
    } else if (job->source_cleanup_failed) {
        snprintf(app->desktop_status, sizeof(app->desktop_status), "MOVE PARTIAL - CHECK SOURCE");
    } else if (job->cleanup_failed) {
        snprintf(app->desktop_status, sizeof(app->desktop_status), "TRANSFER FAILED - TEMP LEFT");
    } else if (job->count > 1U) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "TRANSFER: %zu OK, %zu FAILED", job->completed, job->failed);
    } else {
        snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
            error == ECANCELED ? "TRANSFER CANCELLED" :
            error == EEXIST ? "NAME ALREADY EXISTS" :
            error == EBUSY ? "SOURCE CHANGED - TRANSFER STOPPED" :
            error == EINVAL ? "INVALID TRANSFER DESTINATION" : "TRANSFER FAILED");
    }
    welcome_present(app);
}

static void welcome_file_manager_transfer_execute(welcome_app_t *app,
        const os_file_clipboard_path_t *sources, size_t count, int cut,
        const char *directory, int local_selection) {
    welcome_transfer_job_t *job = &app->transfer_job;
    if (__atomic_load_n(&job->state, __ATOMIC_ACQUIRE)) {
        snprintf(app->desktop_status, sizeof(app->desktop_status), "TRANSFER ALREADY RUNNING");
        return;
    }
    if (!sources || !count || count > OS_FILE_CLIPBOARD_LIST_LIMIT ||
        !directory || strlen(directory) >= sizeof(job->directory) ||
        !welcome_file_manager_writable_path(directory)) {
        snprintf(app->desktop_status, sizeof(app->desktop_status), "TRANSFER NOT PERMITTED");
        return;
    }
    for (size_t i = 0; i < count; ++i) {
        const char *source = sources[i];
        const char *name = strrchr(source, '/');
        char destination[OS_FILE_CLIPBOARD_PATH_MAX + 257U];
        int n = name ? snprintf(destination, sizeof(destination), "%s/%s",
                                 directory, name + 1) : -1;
        if (!name || !welcome_file_manager_name_valid(name + 1) ||
            n <= 0 || (size_t)n >= sizeof(destination) ||
            !welcome_file_manager_writable_path(destination) ||
            (cut && (!welcome_file_manager_writable_path(source) ||
                     !strcmp(source, "/data/home") || !strcmp(source, "/ext/home")))) {
            snprintf(app->desktop_status, sizeof(app->desktop_status), "TRANSFER NOT PERMITTED");
            return;
        }
    }
    job->sources = malloc(count * sizeof(*job->sources));
    if (!job->sources) {
        snprintf(app->desktop_status, sizeof(app->desktop_status), "OUT OF MEMORY");
        return;
    }
    memcpy(job->sources, sources, count * sizeof(*job->sources));
    snprintf(job->directory, sizeof(job->directory), "%s", directory);
    job->count = count;
    job->cut = cut;
    job->local_selection = local_selection;
    job->clipboard_generation = app->file_manager_clipboard_generation;
    job->cleanup_failed = job->source_cleanup_failed = 0;
    __atomic_store_n(&job->cancel_requested, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&job->state, 1, __ATOMIC_RELEASE);
    int error = pthread_create(&job->thread, NULL,
                               welcome_file_manager_transfer_worker, job);
    if (error) {
        __atomic_store_n(&job->state, 0, __ATOMIC_RELEASE);
        free(job->sources);
        job->sources = NULL;
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "CANNOT START TRANSFER (ERR %d)", error);
        return;
    }
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             cut ? "MOVING... ESC TO CANCEL" : "COPYING... ESC TO CANCEL");
}

static void welcome_file_manager_transfer_paste(welcome_app_t *app) {
    if (!welcome_file_manager_writable(app)) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "PASTE REQUIRES A WRITABLE FOLDER");
        return;
    }
    if (app->clipboard_selection_published && app->clipboard_source &&
        app->file_manager_transfer_count) {
        welcome_file_manager_transfer_execute(app, app->file_manager_transfer_paths,
            app->file_manager_transfer_count, app->file_manager_transfer_cut,
            app->file_manager_path, 1);
        return;
    }
    if (app->file_clipboard_read_fd >= 0) return;
    if (!app->file_clipboard_offer || !app->file_clipboard_types) {
        snprintf(app->desktop_status, sizeof(app->desktop_status), "NO FILES IN CLIPBOARD");
        return;
    }
    if (!app->file_clipboard_buffer)
        app->file_clipboard_buffer = malloc(OS_FILE_CLIPBOARD_LIST_PAYLOAD_MAX);
    if (!app->file_clipboard_buffer) {
        snprintf(app->desktop_status, sizeof(app->desktop_status), "OUT OF MEMORY");
        return;
    }
    int fds[2];
    if (pipe2(fds, O_CLOEXEC | O_NONBLOCK) != 0) {
        snprintf(app->desktop_status, sizeof(app->desktop_status), "CLIPBOARD UNAVAILABLE");
        return;
    }
    app->file_clipboard_receive_gnome = (app->file_clipboard_types & FILE_CLIPBOARD_GNOME) != 0;
    app->file_clipboard_read_fd = fds[0];
    app->file_clipboard_received = 0;
    app->file_clipboard_deadline = welcome_file_clipboard_now() + 5000U;
    snprintf(app->file_clipboard_destination, sizeof(app->file_clipboard_destination),
             "%s", app->file_manager_path);
    wl_data_offer_receive(app->file_clipboard_offer, app->file_clipboard_receive_gnome
        ? OS_FILE_CLIPBOARD_GNOME_MIME : OS_FILE_CLIPBOARD_URI_MIME, fds[1]);
    close(fds[1]);
    puts("File Manager: requesting external file clipboard");
    fflush(stdout);
    snprintf(app->desktop_status, sizeof(app->desktop_status), "READING CLIPBOARD");
}

static void welcome_file_clipboard_read(welcome_app_t *app, short events) {
    if (app->file_clipboard_read_fd < 0) return;
    int done = 0, failed = 0;
    if (events & (POLLERR | POLLNVAL)) failed = 1;
    /* Some pipe implementations do not report a separate hangup after the
     * last writer closes. The descriptor is nonblocking, so also drain it on
     * poll timeouts. */
    while (!failed) {
        size_t available = OS_FILE_CLIPBOARD_LIST_PAYLOAD_MAX - app->file_clipboard_received;
        if (!available) { failed = 1; break; }
        if (available > 4096U) available = 4096U;
        ssize_t count = read(app->file_clipboard_read_fd,
            app->file_clipboard_buffer + app->file_clipboard_received, available);
        if (count > 0) { app->file_clipboard_received += (size_t)count; continue; }
        if (!count) { done = 1; break; }
        if (errno == EINTR) continue;
        if (errno != EAGAIN && errno != EWOULDBLOCK) failed = 1;
        break;
    }
    if (!done && !failed && welcome_file_clipboard_now() < app->file_clipboard_deadline) return;
    close(app->file_clipboard_read_fd);
    app->file_clipboard_read_fd = -1;
    os_file_clipboard_path_t *paths = calloc(OS_FILE_CLIPBOARD_LIST_LIMIT, sizeof(*paths));
    size_t count = 0;
    int cut = 0;
    int drag = app->file_clipboard_receive_drag;
    struct wl_data_offer *drag_offer = app->file_drag_finish_offer;
    app->file_clipboard_receive_drag = 0;
    app->file_drag_finish_offer = NULL;
    int decoded = done && !failed && paths &&
        os_file_clipboard_decode_list(app->file_clipboard_buffer,
            app->file_clipboard_received, app->file_clipboard_receive_gnome,
            paths, OS_FILE_CLIPBOARD_LIST_LIMIT, &count, &cut) == 0;
    if (drag && decoded) cut = app->file_drag_receive_move;
    if (!decoded) {
        snprintf(app->desktop_status, sizeof(app->desktop_status), "INVALID FILE CLIPBOARD");
        printf("File Manager: %s read failed done=%d error=%d bytes=%zu gnome=%d\n",
               drag ? "drag" : "clipboard", done, failed,
               app->file_clipboard_received, app->file_clipboard_receive_gnome);
        fflush(stdout);
    } else {
        printf("File Manager: %s decoded count=%zu cut=%d target=%s\n",
               drag ? "drag" : "clipboard", count, cut,
               app->file_clipboard_destination);
        fflush(stdout);
        int drag_rejected = 0;
        if (drag) {
            /* The pure policy rejects conflicts and folders moved into
             * themselves, skips a drop on the same directory and never
             * overwrites an existing name. */
            size_t kept = 0;
            int copy_requested = cut == 0;
            int target_writable = welcome_file_manager_writable_path(
                app->file_clipboard_destination);
            for (size_t i = 0; i < count; ++i) {
                char destination[OS_FILE_DRAG_PATH_MAX];
                struct stat info;
                int exists = os_file_drag_destination(paths[i],
                    app->file_clipboard_destination, destination,
                    sizeof(destination)) == 0 && lstat(destination, &info) == 0;
                int source_writable = welcome_file_manager_writable_path(paths[i]) &&
                    strcmp(paths[i], "/data/home") != 0 &&
                    strcmp(paths[i], "/ext/home") != 0;
                os_file_drag_action_t action = os_file_drag_classify(paths[i],
                    app->file_clipboard_destination, exists, copy_requested,
                    source_writable, target_writable);
                if (action == OS_FILE_DRAG_ACTION_NO_OP) continue;
                if (action == OS_FILE_DRAG_ACTION_MOVE ||
                    action == OS_FILE_DRAG_ACTION_COPY) {
                    if (kept != i)
                        memcpy(paths[kept], paths[i], sizeof(paths[kept]));
                    ++kept;
                    continue;
                }
                drag_rejected = 1;
                snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
                    action == OS_FILE_DRAG_ACTION_CONFLICT ? "NAME ALREADY EXISTS" :
                    action == OS_FILE_DRAG_ACTION_DESCENDANT ? "CANNOT MOVE INTO ITSELF" :
                    action == OS_FILE_DRAG_ACTION_NOT_PERMITTED ? "MOVE NOT PERMITTED" :
                    "INVALID DRAG DESTINATION");
                printf("File Manager: drag rejected action=%d source=%s\n",
                       (int)action, paths[i]);
                fflush(stdout);
                break;
            }
            if (drag_rejected) {
                printf("File Manager: drag drop rejected before transfer\n");
                fflush(stdout);
                count = 0;
            } else {
                count = kept;
                if (!count) {
                    snprintf(app->desktop_status, sizeof(app->desktop_status),
                             "SAME FOLDER - NO ACTION");
                    printf("File Manager: drag drop same directory\n");
                    fflush(stdout);
                }
            }
        }
        if (drag && drag_offer) {
            /* Data has been read completely; tell the source the drop
             * finished, then let the transfer worker publish the new files. */
            wl_data_offer_finish(drag_offer);
            wl_data_offer_destroy(drag_offer);
        }
        if (count)
            welcome_file_manager_transfer_execute(app, paths, count, cut,
                                                 app->file_clipboard_destination, 0);
    }
    if (drag && drag_offer && !decoded)
        wl_data_offer_destroy(drag_offer);
    if (drag) {
        app->file_drag_active = app->file_drag_source != NULL;
        app->file_drag_action = 0;
    }
    free(paths);
    welcome_present(app);
}

static void *welcome_zip_worker(void *context);

static void welcome_file_manager_create_zip(welcome_app_t *app) {
    welcome_zip_job_t *job = &app->archive_job;
    if (__atomic_load_n(&job->state, __ATOMIC_ACQUIRE)) return;
    if (!welcome_file_manager_writable(app) || welcome_file_manager_in_trash(app) ||
        !welcome_file_manager_selected_valid(app)) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "SELECT AN ITEM IN A WRITABLE FOLDER");
        return;
    }
    const char *name = app->file_manager_entries[app->file_selection.focus].name;
    int n = snprintf(job->destination, sizeof(job->destination), "%s.zip", name);
    if (n < 0 || (size_t)n >= sizeof(job->destination) ||
        welcome_file_manager_join(app, name, job->archive, sizeof(job->archive)) != 0) {
        snprintf(app->desktop_status, sizeof(app->desktop_status), "NAME TOO LONG");
        return;
    }
    job->create = 1;
    job->cleanup_failed = 0;
    __atomic_store_n(&job->cancel_requested, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&job->state, 1, __ATOMIC_RELEASE);
    int error = pthread_create(&job->thread, NULL, welcome_zip_worker, job);
    if (error) {
        __atomic_store_n(&job->state, 0, __ATOMIC_RELEASE);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "CANNOT START COMPRESSION (ERR %d)", error);
        return;
    }
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             "COMPRESSING... ESC TO CANCEL");
    puts("File Manager: archive create started");
    fflush(stdout);
}

static void welcome_file_manager_close_action(welcome_app_t *app) {
    if (!app) return;
    if (app->file_manager_action == FILE_ACTION_PROPERTIES) {
        printf("File Manager: properties closed\n");
        fflush(stdout);
    } else if (app->file_manager_action == FILE_ACTION_MENU) {
        puts("File Manager: context menu closed");
        fflush(stdout);
    }
    app->file_manager_action = FILE_ACTION_NONE;
    app->file_manager_menu_sidebar = 0;
}

static void welcome_file_manager_begin_action(welcome_app_t *app,
                                               uint32_t action) {
    app->file_manager_action = FILE_ACTION_NONE;
    if (action != FILE_ACTION_MENU) app->file_manager_menu_sidebar = 0;
    uint32_t selected_count = os_file_selection_count(&app->file_selection);
    if (selected_count > 1U && (action == FILE_ACTION_RENAME || action == FILE_ACTION_COMPRESS)) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "SELECT ONE ITEM FOR THIS ACTION");
        return;
    }
    if (action == FILE_ACTION_PROPERTIES) {
        if (selected_count != 1U || !welcome_file_manager_selected_valid(app)) {
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "SELECT ONE ITEM FOR PROPERTIES");
            return;
        }
        const welcome_file_entry_t *entry =
            &app->file_manager_entries[app->file_selection.focus];
        char path[FILE_MANAGER_PATH_LIMIT + 257U];
        if (welcome_file_manager_join(app, entry->name, path, sizeof(path)) != 0) {
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "PATH TOO LONG");
            return;
        }
        struct stat info;
        int have_info = stat(path, &info) == 0;
        desktop_file_properties_build(
            &app->file_properties, entry->name, path, entry->is_directory,
            have_info ? (uint64_t)info.st_size : entry->size,
            have_info ? (uint64_t)info.st_mtime : entry->mtime,
            have_info ? (uint32_t)info.st_mode : 0U, have_info);
        app->file_manager_action = action;
        app->file_manager_edit[0] = '\0';
        app->file_manager_edit_length = 0;
        printf("File Manager: properties name=%s type=%s size=%s modified=%s attributes=%s\n",
               app->file_properties.name, app->file_properties.type,
               app->file_properties.size, app->file_properties.modified,
               app->file_properties.attributes);
        printf("File Manager: properties path=%s\n", app->file_properties.location);
        fflush(stdout);
        return;
    }
    if (action == FILE_ACTION_OPEN_TRASH) {
        (void)welcome_file_manager_navigate(app, welcome_file_manager_trash_path(app), 0);
        return;
    }
    if (action == FILE_ACTION_COPY || action == FILE_ACTION_CUT) {
        welcome_file_manager_transfer_select(app, action == FILE_ACTION_CUT);
        return;
    }
    if (action == FILE_ACTION_PASTE) {
        welcome_file_manager_transfer_paste(app);
        return;
    }
    if (action == FILE_ACTION_COMPRESS) {
        app->file_manager_action = FILE_ACTION_NONE;
        welcome_file_manager_create_zip(app);
        return;
    }
    int trash_action = welcome_file_manager_in_trash(app) &&
        (action == FILE_ACTION_RESTORE || action == FILE_ACTION_DELETE);
    if (action == FILE_ACTION_RESTORE && !trash_action) return;
    if (action != FILE_ACTION_MENU && !trash_action && !welcome_file_manager_writable(app)) {
        app->file_manager_action = FILE_ACTION_NONE;
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "READ ONLY - OPEN HOME TO EDIT");
        return;
    }
    if ((action == FILE_ACTION_RENAME || action == FILE_ACTION_DELETE ||
         action == FILE_ACTION_RESTORE) &&
        !welcome_file_manager_selected_valid(app)) {
        app->file_manager_action = FILE_ACTION_NONE;
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "SELECT AN ITEM WITH ARROWS OR RIGHT CLICK");
        return;
    }
    app->file_manager_action = action;
    app->file_manager_edit[0] = '\0';
    app->file_manager_edit_length = 0;
    if (action == FILE_ACTION_RENAME) {
        const char *name = app->file_manager_entries[
            app->file_selection.focus].name;
        snprintf(app->file_manager_edit, sizeof(app->file_manager_edit),
                 "%s", name);
        app->file_manager_edit_length = strlen(app->file_manager_edit);
    }
}

static void welcome_file_manager_commit_action(welcome_app_t *app) {
    uint32_t action = app->file_manager_action;
    if (action == FILE_ACTION_PROPERTIES) {
        welcome_file_manager_close_action(app);
        return;
    }
    char old_path[FILE_MANAGER_PATH_LIMIT + 257U];
    char new_path[FILE_MANAGER_PATH_LIMIT + 257U];
    int rc = -1;
    int in_trash = welcome_file_manager_in_trash(app);
    if (!welcome_file_manager_writable(app) &&
        !(in_trash && (action == FILE_ACTION_DELETE || action == FILE_ACTION_RESTORE))) return;
    if ((action == FILE_ACTION_DELETE || action == FILE_ACTION_RESTORE) &&
        os_file_selection_count(&app->file_selection) > 1U) {
        uint32_t completed = 0, failed = 0;
        const char *home = welcome_file_manager_trash_home(app);
        for (uint32_t i = 0; i < app->file_manager_entry_count; ++i) {
            if (!os_file_selection_contains(&app->file_selection, i)) continue;
            const char *entry = app->file_manager_entries[i].name;
            int result = -1;
            if (in_trash) {
                result = action == FILE_ACTION_RESTORE ? os_file_trash_restore(home, entry)
                                                      : os_file_trash_purge(home, entry);
            } else if (welcome_file_manager_join(app, entry, old_path, sizeof(old_path)) == 0) {
                result = os_file_trash_move(home, old_path);
            }
            if (result == 0) ++completed;
            else ++failed;
        }
        (void)welcome_file_manager_refresh(app);
        app->file_manager_action = FILE_ACTION_NONE;
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "BATCH COMPLETE: %u OK, %u FAILED", completed, failed);
        printf("File Manager: batch trash action=%u completed=%u failed=%u\n",
               action, completed, failed);
        fflush(stdout);
        return;
    }
    if (action == FILE_ACTION_RENAME || action == FILE_ACTION_DELETE ||
        action == FILE_ACTION_RESTORE) {
        if (!welcome_file_manager_selected_valid(app) ||
            welcome_file_manager_join(app, app->file_manager_entries[
                app->file_selection.focus].name, old_path,
                sizeof(old_path)) != 0) return;
    }
    if (action == FILE_ACTION_DELETE || action == FILE_ACTION_RESTORE) {
        const char *entry = app->file_manager_entries[app->file_selection.focus].name;
        const char *home = welcome_file_manager_trash_home(app);
        rc = in_trash
            ? (action == FILE_ACTION_RESTORE ? os_file_trash_restore(home, entry)
                                             : os_file_trash_purge(home, entry))
            : os_file_trash_move(home, old_path);
    } else {
        if (welcome_file_manager_join(app, app->file_manager_edit,
                                      new_path, sizeof(new_path)) != 0 ||
            !welcome_file_manager_writable_path(new_path)) {
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "INVALID NAME");
            return;
        }
        if (action == FILE_ACTION_NEW_FOLDER) {
            rc = mkdir(new_path, 0700);
        } else if (action == FILE_ACTION_NEW_FILE) {
            int fd = open(new_path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC,
                          0600);
            if (fd >= 0) rc = close(fd);
        } else if (action == FILE_ACTION_RENAME) {
            rc = renameat2(AT_FDCWD, old_path, AT_FDCWD, new_path, 1U);
        }
    }
    int error = errno;
    if (action == FILE_ACTION_DELETE || action == FILE_ACTION_RESTORE) {
        printf("File Manager: trash %s %s (errno=%d)\n",
            !in_trash ? "move" : action == FILE_ACTION_RESTORE ? "restore" : "purge",
            rc == 0 ? "PASS" : "FAIL", rc == 0 ? 0 : error);
    }
    printf("File Manager: operation %u %s (errno=%d)\n",
           action, rc == 0 ? "PASS" : "FAIL", rc == 0 ? 0 : error);
    fflush(stdout);
    if (rc == 0) {
        (void)welcome_file_manager_refresh(app);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "OPERATION COMPLETE");
    } else {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 error == EEXIST ? "NAME ALREADY EXISTS" :
                 "OPERATION FAILED (ERR %d)", error);
    }
    app->file_manager_action = FILE_ACTION_NONE;
}

static uint16_t welcome_zip_u16(const uint8_t *bytes) {
    return (uint16_t)((uint16_t)bytes[0] | ((uint16_t)bytes[1] << 8));
}

static uint32_t welcome_zip_u32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static int welcome_zip_read_at(int fd, uint64_t offset, void *destination,
                               size_t length) {
    if (!destination || offset > INT64_MAX ||
        lseek(fd, (off_t)offset, SEEK_SET) != (off_t)offset)
        return -1;
    uint8_t *bytes = (uint8_t *)destination;
    size_t completed = 0;
    while (completed < length) {
        ssize_t amount = read(fd, bytes + completed, length - completed);
        if (amount < 0 && errno == EINTR) continue;
        if (amount <= 0) return -1;
        completed += (size_t)amount;
    }
    return 0;
}

static int welcome_zip_member_path_safe(const uint8_t *name, size_t length) {
    return os_zip_member_path_valid(name, length);
}

static int welcome_file_manager_open_zip(welcome_app_t *app,
                                         const char *path) {
    if (!app || !path || !app->file_manager_entries) return -1;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "ARCHIVE CANNOT BE OPENED");
        return -1;
    }
    struct stat info;
    if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) ||
        info.st_size < 22 || (uint64_t)info.st_size > UINT32_MAX) {
        (void)close(fd);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "UNSUPPORTED ZIP SIZE OR TYPE");
        return -1;
    }
    welcome_file_entry_t *entries = (welcome_file_entry_t *)calloc(
        FILE_MANAGER_ENTRY_LIMIT, sizeof(*entries));
    if (!entries) {
        (void)close(fd);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "ARCHIVE MEMORY UNAVAILABLE");
        return -1;
    }

    uint64_t file_size = (uint64_t)info.st_size;
    size_t tail_size = file_size < 65557U ? (size_t)file_size : 65557U;
    uint8_t *tail = (uint8_t *)malloc(tail_size);
    if (!tail || welcome_zip_read_at(fd, file_size - tail_size, tail,
                                     tail_size) != 0) {
        free(tail);
        free(entries);
        (void)close(fd);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "ARCHIVE READ FAILED");
        return -1;
    }

    size_t eocd_index = SIZE_MAX;
    for (size_t i = tail_size - 22U;; --i) {
        if (welcome_zip_u32(tail + i) == 0x06054b50U &&
            (uint64_t)i + 22U + welcome_zip_u16(tail + i + 20U) ==
                tail_size) {
            eocd_index = i;
            break;
        }
        if (!i) break;
    }
    if (eocd_index == SIZE_MAX) {
        free(tail);
        free(entries);
        (void)close(fd);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "INVALID OR UNSUPPORTED ZIP");
        return -1;
    }
    const uint8_t *eocd = tail + eocd_index;
    uint64_t eocd_offset = file_size - tail_size + eocd_index;
    uint16_t disk_number = welcome_zip_u16(eocd + 4U);
    uint16_t directory_disk = welcome_zip_u16(eocd + 6U);
    uint16_t entries_on_disk = welcome_zip_u16(eocd + 8U);
    uint16_t entry_count = welcome_zip_u16(eocd + 10U);
    uint32_t directory_size = welcome_zip_u32(eocd + 12U);
    uint32_t directory_offset = welcome_zip_u32(eocd + 16U);
    free(tail);

    uint64_t directory_end = (uint64_t)directory_offset + directory_size;
    if (disk_number || directory_disk || entries_on_disk != entry_count ||
        entry_count > FILE_MANAGER_ENTRY_LIMIT ||
        directory_size > 1024U * 1024U || directory_end != eocd_offset) {
        free(entries);
        (void)close(fd);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "MULTI-DISK/ZIP64/LARGE ZIP N/A");
        return -1;
    }

    uint64_t cursor = directory_offset;
    for (uint32_t i = 0; i < entry_count; ++i) {
        uint8_t header[46];
        if (cursor + sizeof(header) > directory_end ||
            welcome_zip_read_at(fd, cursor, header, sizeof(header)) != 0 ||
            welcome_zip_u32(header) != 0x02014b50U) {
            free(entries);
            (void)close(fd);
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "INVALID ZIP DIRECTORY");
            return -1;
        }
        uint16_t made_by = welcome_zip_u16(header + 4U);
        uint16_t flags = welcome_zip_u16(header + 8U);
        uint16_t method = welcome_zip_u16(header + 10U);
        uint32_t compressed_size = welcome_zip_u32(header + 20U);
        uint32_t expanded_size = welcome_zip_u32(header + 24U);
        uint16_t name_length = welcome_zip_u16(header + 28U);
        uint16_t extra_length = welcome_zip_u16(header + 30U);
        uint16_t comment_length = welcome_zip_u16(header + 32U);
        uint16_t start_disk = welcome_zip_u16(header + 34U);
        uint32_t external_attributes = welcome_zip_u32(header + 38U);
        uint32_t local_header_offset = welcome_zip_u32(header + 42U);
        uint64_t record_size = sizeof(header) + (uint64_t)name_length +
                               extra_length + comment_length;
        uint16_t allowed_flags = (uint16_t)(0x0008U | 0x0800U |
            (method == 8U ? 0x0006U : 0U));
        if (!name_length || name_length > 255U ||
            record_size > directory_end - cursor || start_disk ||
            (flags & (uint16_t)~allowed_flags) ||
            (method != 0U && method != 8U) ||
            compressed_size == UINT32_MAX || expanded_size == UINT32_MAX ||
            local_header_offset >= file_size) {
            free(entries);
            (void)close(fd);
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "UNSUPPORTED ZIP ENTRY");
            return -1;
        }
        uint8_t member_name[256];
        if (welcome_zip_read_at(fd, cursor + sizeof(header), member_name,
                                name_length) != 0 ||
            !welcome_zip_member_path_safe(member_name, name_length)) {
            free(entries);
            (void)close(fd);
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "UNSAFE OR INVALID ARCHIVE PATH");
            return -1;
        }
        int is_directory = member_name[name_length - 1U] == '/';
        uint16_t unix_mode = (uint16_t)(external_attributes >> 16);
        uint16_t unix_type = (uint16_t)(unix_mode & 0170000U);
        if ((made_by >> 8U) == 3U && unix_type &&
            !((is_directory && unix_type == 0040000U) ||
              (!is_directory && unix_type == 0100000U))) {
            free(entries);
            (void)close(fd);
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "SPECIAL ARCHIVE ENTRY REJECTED");
            return -1;
        }
        welcome_file_entry_t *entry = &entries[i];
        memset(entry, 0, sizeof(*entry));
        memcpy(entry->name, member_name, name_length);
        entry->name[name_length] = '\0';
        for (uint32_t n = 0; n < name_length; ++n) {
            uint8_t ch = member_name[n];
            entry->display_name[n] = ch >= 32U && ch <= 126U
                ? (char)ch : '?';
        }
        entry->display_name[name_length] = '\0';
        entry->is_directory = (uint8_t)is_directory;
        entry->type = is_directory ? 4U : 8U;
        entry->archive_method = method;
        entry->archive_uncompressed_size = expanded_size;
        cursor += record_size;
    }
    int close_result = close(fd);
    if (close_result != 0 || cursor != directory_end ||
        strlen(path) >= sizeof(app->archive_path)) {
        free(entries);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "ZIP DIRECTORY CHECK FAILED");
        return -1;
    }
    memcpy(app->file_manager_entries, entries,
           (size_t)entry_count * sizeof(*entries));
    free(entries);
    app->file_manager_entry_count = entry_count;
    app->file_manager_more_entries = 0;
    app->file_manager_page = 0;
    memcpy(app->archive_path, path, strlen(path) + 1U);
    app->archive_mode = 1;
    app->file_manager_preview = 0;
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             "ZIP: %u ITEMS; SIZE META",
             app->file_manager_entry_count);
    return 0;
}

static void welcome_file_manager_close_zip(welcome_app_t *app) {
    if (!app || !app->archive_mode) return;
    app->archive_mode = 0;
    app->archive_extract_confirm = 0;
    app->archive_path[0] = '\0';
    app->file_manager_page = 0;
    (void)welcome_file_manager_refresh(app);
}

static void *welcome_zip_worker(void *context) {
    welcome_zip_job_t *job = context;
    job->result = job->create
        ? os_zip_create_archive(job->archive, job->destination,
                                &job->cancel_requested, &job->cleanup_failed)
        : os_zip_extract_archive(job->archive, job->parent, job->destination,
                                 &job->cancel_requested, &job->cleanup_failed);
    job->error = job->result == 0 ? 0 : errno;
    __atomic_store_n(&job->state, 2, __ATOMIC_RELEASE);
    return NULL;
}

static void welcome_file_manager_extract_zip(welcome_app_t *app) {
    if (!app || !app->archive_mode) return;
    welcome_zip_job_t *job = &app->archive_job;
    if (__atomic_load_n(&job->state, __ATOMIC_ACQUIRE)) return;
    app->archive_extract_confirm = 0;
    if (!welcome_file_manager_writable_path(app->file_manager_path)) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "DESTINATION IS READ ONLY");
        return;
    }
    const char *name = strrchr(app->archive_path, '/');
    name = name ? name + 1 : app->archive_path;
    int n = snprintf(job->destination, sizeof(job->destination), "%s.extracted", name);
    if (n < 0 || (size_t)n >= sizeof(job->destination)) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "ARCHIVE NAME TOO LONG");
        return;
    }
    memcpy(job->archive, app->archive_path, strlen(app->archive_path) + 1U);
    memcpy(job->parent, app->file_manager_path, strlen(app->file_manager_path) + 1U);
    job->create = 0;
    job->cleanup_failed = 0;
    __atomic_store_n(&job->cancel_requested, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&job->state, 1, __ATOMIC_RELEASE);
    int error = pthread_create(&job->thread, NULL, welcome_zip_worker, job);
    if (error) {
        __atomic_store_n(&job->state, 0, __ATOMIC_RELEASE);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "CANNOT START EXTRACTION (ERR %d)", error);
        return;
    }
    puts("File Manager: archive extract started");
    fflush(stdout);
}

/* Only the UI thread updates Wayland objects and the file-manager model. */
static void welcome_file_manager_poll_zip(welcome_app_t *app) {
    welcome_zip_job_t *job = &app->archive_job;
    if (__atomic_load_n(&job->state, __ATOMIC_ACQUIRE) != 2) return;
    (void)pthread_join(job->thread, NULL);
    int result = job->result, error = job->error, cleanup_failed = job->cleanup_failed;
    __atomic_store_n(&job->state, 0, __ATOMIC_RELEASE);
    printf("File Manager: archive %s %s (errno=%d cleanup=%d)\n",
           job->create ? "create" : "extract", result == 0 ? "PASS" : "FAIL",
           result == 0 ? 0 : error, cleanup_failed);
    fflush(stdout);
    if (result == 0) {
        if (job->create) (void)welcome_file_manager_refresh(app);
        else welcome_file_manager_close_zip(app);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "%s", job->create ? "ARCHIVE CREATED" : "ARCHIVE EXTRACTED");
    } else {
        if (job->create) {
            snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
                     cleanup_failed ? "COMPRESSION FAILED; CLEANUP INCOMPLETE" :
                     error == ECANCELED ? "COMPRESSION CANCELLED" :
                     error == EEXIST ? "ARCHIVE ALREADY EXISTS" : "COMPRESSION FAILED");
            welcome_present(app);
            return;
        }
        if (cleanup_failed)
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "EXTRACTION FAILED; CLEANUP INCOMPLETE");
        else if (error == ECANCELED)
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "EXTRACTION CANCELLED");
        else if (error == EEXIST)
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "DESTINATION ALREADY EXISTS");
        else
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "EXTRACTION FAILED (ERR %d)", error);
    }
    welcome_present(app);
}

static int welcome_file_manager_is_zip_path(const char *path) {
    if (!path) return 0;
    const char *base = strrchr(path, '/');
    const char *extension = strrchr(base ? base + 1U : path, '.');
    if (!extension || strlen(extension) != 4U || extension[0] != '.')
        return 0;
    return (extension[1] == 'z' || extension[1] == 'Z') &&
           (extension[2] == 'i' || extension[2] == 'I') &&
           (extension[3] == 'p' || extension[3] == 'P');
}

static int welcome_file_manager_is_bmp_path(const char *path) {
    if (!path) return 0;
    const char *base = strrchr(path, '/');
    const char *extension = strrchr(base ? base + 1U : path, '.');
    if (!extension || strlen(extension) != 4U || extension[0] != '.')
        return 0;
    return (extension[1] == 'b' || extension[1] == 'B') &&
           (extension[2] == 'm' || extension[2] == 'M') &&
           (extension[3] == 'p' || extension[3] == 'P');
}

static int welcome_file_manager_load_bmp(welcome_app_t *app, const char *path) {
    if (!app || !path) return -1;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    struct stat info;
    int failed = fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) ||
        info.st_size < 54 || (uint64_t)info.st_size > OS_BMP24_MAX_BYTES;
    size_t size = failed ? 0U : (size_t)info.st_size;
    uint8_t *bytes = failed ? NULL : malloc(size);
    if (!bytes) failed = 1;
    size_t offset = 0;
    while (!failed && offset < size) {
        ssize_t count = read(fd, bytes + offset, size - offset);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) failed = 1;
        else offset += (size_t)count;
    }
    uint8_t extra;
    ssize_t tail = -1;
    if (!failed) {
        do { tail = read(fd, &extra, 1U); } while (tail < 0 && errno == EINTR);
        if (tail != 0) failed = 1;
    }
    if (close(fd) != 0) failed = 1;
    os_bmp24_info_t image;
    if (!failed && !os_bmp24_parse(bytes, size, &image)) failed = 1;
    if (failed) { free(bytes); return -1; }
    free(app->file_manager_bmp_bytes);
    app->file_manager_bmp_bytes = bytes;
    app->file_manager_bmp = image;
    app->file_manager_bmp_reported = 0;
    return 0;
}

static void welcome_file_manager_close_preview(welcome_app_t *app) {
    app->file_manager_preview = 0;
    free(app->file_manager_bmp_bytes);
    app->file_manager_bmp_bytes = NULL;
}

static void welcome_file_manager_open(welcome_app_t *app, uint32_t index) {
    if (!app || index >= app->file_manager_entry_count) return;
    if (welcome_file_manager_in_trash(app)) {
        welcome_file_manager_select(app, index, 0, 0);
        welcome_file_manager_begin_action(app, FILE_ACTION_RESTORE);
        return;
    }
    const welcome_file_entry_t *entry = &app->file_manager_entries[index];
    size_t path_length = strlen(app->file_manager_path);
    size_t name_length = strlen(entry->name);
    if (entry->is_directory) {
        if (path_length + name_length + 2U >=
            sizeof(app->file_manager_path)) {
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "PATH IS TOO LONG");
            return;
        }
        char destination[FILE_MANAGER_PATH_LIMIT];
        snprintf(destination, sizeof(destination), "%s/%s", app->file_manager_path,
                 entry->name);
        (void)welcome_file_manager_navigate(app, destination, 0);
        return;
    }
    if (entry->type != 8U) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "UNSUPPORTED FILE TYPE");
        return;
    }

    char path[sizeof(app->file_manager_path) + 257U];
    if (path_length + name_length + 2U > sizeof(path)) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "PATH IS TOO LONG");
        return;
    }
    snprintf(path, sizeof(path), "%s/%s", app->file_manager_path,
             entry->name);
    if (welcome_file_manager_is_zip_path(path)) {
        int result = welcome_file_manager_open_zip(app, path);
        printf("File Manager: archive open %s (%s)\n",
               result == 0 ? "PASS" : "FAIL", app->desktop_status);
        fflush(stdout);
        return;
    }
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "FILE CANNOT BE OPENED");
        return;
    }
    char contents[2048];
    ssize_t count = read(fd, contents, sizeof(contents) - 1U);
    int close_result = close(fd);
    if (count < 0 || close_result != 0) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "FILE READ FAILED");
        return;
    }
    snprintf(app->file_manager_preview_path,
             sizeof(app->file_manager_preview_path), "%s", path);
    if (welcome_file_manager_is_bmp_path(path)) {
        if (welcome_file_manager_load_bmp(app, path) != 0) {
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "UNSUPPORTED OR INVALID BMP");
            return;
        }
        snprintf(app->text_viewer_document,
                 sizeof(app->text_viewer_document),
                 "24-BIT BMP");
    } else {
        free(app->file_manager_bmp_bytes);
        app->file_manager_bmp_bytes = NULL;
        size_t output = 0;
        for (ssize_t i = 0; i < count &&
             output + 1U < sizeof(app->text_viewer_document); ++i) {
            unsigned char ch = (unsigned char)contents[i];
            if (ch == '\r') continue;
            app->text_viewer_document[output++] =
                (ch == '\n' || ch == '\t' ||
                 (ch >= 32U && ch <= 126U))
                    ? (char)(ch == '\t' ? ' ' : ch) : '?';
        }
        app->text_viewer_document[output] = '\0';
    }
    memcpy(app->file_manager_preview_name, entry->display_name,
           strlen(entry->display_name) + 1U);
    app->file_manager_preview = 1;
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             count == (ssize_t)(sizeof(contents) - 1U)
                 ? "PREVIEW TRUNCATED TO 2 KB" : "READ ONLY PREVIEW");
}

static int welcome_file_manager_text_type_supported(const char *path) {
    if (!path) return 0;
    const char *base = strrchr(path, '/');
    const char *extension = strrchr(base ? base + 1 : path, '.');
    if (!extension || !extension[1]) return 0;
    static const char *const supported[] = {
        "txt", "md", "log", "ini", "conf", "c", "h",
    };
    for (size_t i = 0; i < sizeof(supported) / sizeof(supported[0]); ++i) {
        const char *candidate = supported[i];
        size_t length = strlen(candidate);
        if (strlen(extension + 1) != length) continue;
        size_t offset = 0;
        for (; offset < length; ++offset) {
            unsigned char actual = (unsigned char)extension[offset + 1U];
            if (actual >= 'A' && actual <= 'Z')
                actual = (unsigned char)(actual + ('a' - 'A'));
            if (actual != (unsigned char)candidate[offset]) break;
        }
        if (offset == length) return 1;
    }
    return 0;
}

static int welcome_file_manager_open_with_default(welcome_app_t *app) {
    if (!app || !app->file_manager_mode || !app->file_manager_preview ||
        !app->file_manager_preview_path[0] ||
        app->desktop_endpoint_handle < 0 ||
        app->file_data_broker_handle < 0) {
        if (app)
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "FILE OPEN SERVICE UNAVAILABLE");
        puts("File Manager: default handler unavailable");
        fflush(stdout);
        return -1;
    }
    int is_bmp = welcome_file_manager_is_bmp_path(app->file_manager_preview_path);
    if (!is_bmp && !welcome_file_manager_text_type_supported(
            app->file_manager_preview_path)) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "NO HANDLER FOR THIS TYPE");
        return -1;
    }

    int fd = open(app->file_manager_preview_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "FILE CANNOT BE OPENED");
        return -1;
    }
    struct stat info;
    int failed = fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) ||
        info.st_size <= 0 || (uint64_t)info.st_size >
            (is_bmp ? OS_APP_DATA_BMP_MAX_BYTES : OS_APP_DATA_TEXT_MAX_BYTES);
    uint32_t byte_count = failed ? 0U : (uint32_t)info.st_size;
    long raw_handle = failed ? -1 : syscall(
        OS_LINUX_SYS_MEMOBJ_CREATE,
        (uint64_t)app->file_data_broker_handle, (byte_count + 4095U) / 4096U);
    int cap_handle = raw_handle >= 0 &&
                     raw_handle < OS_LINUX_CAP_HANDLE_LIMIT
        ? (int)raw_handle : -1;
    if (cap_handle < 0) failed = 1;
    int mapped = 0;
    if (!failed && syscall(OS_LINUX_SYS_MEMOBJ_MAP,
                           (uint64_t)cap_handle,
                           OS_LINUX_MEMOBJ_MAP_BASE,
                           OS_LINUX_MEMOBJ_MAP_WRITE) != 0)
        failed = 1;
    else if (!failed)
        mapped = 1;
    uint32_t offset = 0;
    while (!failed && offset < byte_count) {
        ssize_t amount = read(
            fd, (uint8_t *)(uintptr_t)OS_LINUX_MEMOBJ_MAP_BASE + offset,
            byte_count - offset);
        if (amount < 0 && errno == EINTR) continue;
        if (amount <= 0) {
            failed = 1;
            break;
        }
        offset += (uint32_t)amount;
    }
    uint8_t trailing_byte = 0;
    ssize_t trailing_count = 0;
    if (!failed) {
        do {
            trailing_count = read(fd, &trailing_byte, sizeof(trailing_byte));
        } while (trailing_count < 0 && errno == EINTR);
        if (trailing_count != 0) failed = 1;
    }
    if (close(fd) != 0) failed = 1;
    if (mapped && syscall(OS_LINUX_SYS_MEMOBJ_UNMAP,
                          (uint64_t)cap_handle,
                          OS_LINUX_MEMOBJ_MAP_BASE, 0) != 0)
        failed = 1;
    if (!failed && syscall(OS_LINUX_SYS_CAP_REVOKE,
                           (uint64_t)cap_handle,
                           OS_LINUX_CAP_WRITE) != 0)
        failed = 1;
    if (failed) {
        if (cap_handle >= 0)
            (void)syscall(OS_LINUX_SYS_CAP_REVOKE,
                          (uint64_t)cap_handle,
                          OS_LINUX_CAP_READ | OS_LINUX_CAP_WRITE |
                              OS_LINUX_CAP_GRANT);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "FILE DATA PREPARATION FAILED");
        printf("File Manager: handler data preparation failed bytes=%u errno=%d\n",
               byte_count, errno);
        fflush(stdout);
        return -1;
    }

    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = OS_DESKTOP_OP_OPEN_DATA_HANDLER;
    request.data[1] = is_bmp ? OS_DESKTOP_DATA_TYPE_IMAGE_BMP
                             : OS_DESKTOP_DATA_TYPE_TEXT_PLAIN;
    request.data[2] = byte_count;
    request.cap_handle = cap_handle;
    request.cap_rights = OS_LINUX_CAP_READ | OS_LINUX_CAP_GRANT;
    request.cap_flags = OS_LINUX_IPC_CAP_PRESENT | OS_LINUX_IPC_CAP_MOVE;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags != 0 || request.cap_handle >= 0 ||
        request.cap_rights != 0 || request.reserved != 0 ||
        request.data[0] != OS_DESKTOP_STATUS_OK || !request.data[1]) {
        if (rc != 0)
            (void)syscall(OS_LINUX_SYS_CAP_REVOKE,
                          (uint64_t)cap_handle,
                          OS_LINUX_CAP_READ | OS_LINUX_CAP_WRITE |
                              OS_LINUX_CAP_GRANT);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 request.data[0] == OS_DESKTOP_STATUS_NOT_FOUND
                     ? "NO REGISTERED HANDLER"
                     : "OPEN WITH HANDLER FAILED");
        printf("File Manager: handler request failed rc=%ld status=%llu\n",
               rc, (unsigned long long)request.data[0]);
        fflush(stdout);
        return -1;
    }
    snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
             is_bmp ? "IMAGE VIEWER STARTED" : "TEXT VIEWER STARTED");
    return 0;
}

static void welcome_file_manager_start_item(welcome_app_t *app) {
    if (!app || !app->file_manager_mode || app->desktop_endpoint_handle < 0) return;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = OS_DESKTOP_OP_GET_FILE_MANAGER_START_ITEM;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL, (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL) return;
    if (request.data[0] != OS_DESKTOP_STATUS_OK) return;
    int handle = request.cap_handle;
    if (handle < 0 || request.data[1] != sizeof(desktop_file_item_t) ||
        request.cap_flags != OS_LINUX_IPC_CAP_PRESENT ||
        request.cap_rights != (OS_LINUX_CAP_READ | OS_LINUX_CAP_GRANT) ||
        syscall(OS_LINUX_SYS_MEMOBJ_GET_PAGES, (uint64_t)handle) != 1 ||
        syscall(OS_LINUX_SYS_MEMOBJ_MAP, (uint64_t)handle, OS_LINUX_MEMOBJ_MAP_BASE, 0) != 0) {
        if (handle >= 0) (void)syscall(OS_LINUX_SYS_CAP_REVOKE, (uint64_t)handle,
                                      OS_LINUX_CAP_READ | OS_LINUX_CAP_GRANT);
        return;
    }
    desktop_file_item_t item;
    memcpy(&item, (const void *)(uintptr_t)OS_LINUX_MEMOBJ_MAP_BASE, sizeof(item));
    (void)syscall(OS_LINUX_SYS_MEMOBJ_UNMAP, (uint64_t)handle, OS_LINUX_MEMOBJ_MAP_BASE, 0);
    (void)syscall(OS_LINUX_SYS_CAP_REVOKE, (uint64_t)handle,
                  OS_LINUX_CAP_READ | OS_LINUX_CAP_GRANT);
    if (!desktop_file_item_valid(&item)) return;
    const char *root = item.volume == DESKTOP_FILE_VOLUME_DATA
        ? "/data/home/Desktop" : "/ext/home/Desktop";
    if (item.action >= DESKTOP_FILE_OPEN_ROOT && mkdir(root, 0700) != 0 && errno != EEXIST)
        return;
    int directory = open(root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (directory < 0) return;
    (void)close(directory);
    if (!welcome_file_manager_navigate(app, root, 0)) return;
    if (item.action == DESKTOP_FILE_NEW_FOLDER) {
        welcome_file_manager_begin_action(app, FILE_ACTION_NEW_FOLDER);
    } else if (item.action == DESKTOP_FILE_NEW_FILE) {
        welcome_file_manager_begin_action(app, FILE_ACTION_NEW_FILE);
    } else if (item.action != DESKTOP_FILE_OPEN_ROOT) {
        for (uint32_t i = 0; i < app->file_manager_entry_count; ++i) {
            if (strcmp(app->file_manager_entries[i].name, item.name)) continue;
            welcome_file_manager_select(app, i, 0, 0);
            if (item.action == DESKTOP_FILE_TRASH) {
                welcome_file_manager_begin_action(app, FILE_ACTION_DELETE);
            } else if (item.action == DESKTOP_FILE_OPEN) {
                int supported = welcome_file_manager_is_bmp_path(item.name) ||
                    welcome_file_manager_text_type_supported(item.name);
                if (app->file_manager_entries[i].is_directory || supported ||
                    welcome_file_manager_is_zip_path(item.name)) {
                    welcome_file_manager_open(app, i);
                    if (supported && app->file_manager_preview)
                        (void)welcome_file_manager_open_with_default(app);
                }
            } else if (item.action == DESKTOP_FILE_CUT ||
                       item.action == DESKTOP_FILE_COPY) {
                welcome_file_manager_begin_action(app,
                    item.action == DESKTOP_FILE_CUT ? FILE_ACTION_CUT
                                                    : FILE_ACTION_COPY);
            } else if (item.action == DESKTOP_FILE_RENAME) {
                welcome_file_manager_begin_action(app, FILE_ACTION_RENAME);
            } else if (item.action == DESKTOP_FILE_PROPERTIES) {
                welcome_file_manager_begin_action(app, FILE_ACTION_PROPERTIES);
            }
            break;
        }
    }
    printf("File Manager: desktop item action=%u name=%s\n", item.action, item.name);
    fflush(stdout);
}

static int welcome_file_manager_set_wallpaper(welcome_app_t *app) {
    if (!app || !app->file_manager_mode || !app->file_manager_preview ||
        !welcome_file_manager_is_bmp_path(app->file_manager_preview_path) ||
        app->desktop_endpoint_handle < 0 ||
        app->file_data_broker_handle < 0) {
        if (app)
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "SELECT A BMP IMAGE FIRST");
        return -1;
    }

    int fd = open(app->file_manager_preview_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "IMAGE CANNOT BE OPENED");
        return -1;
    }
    struct stat info;
    int failed = fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) ||
        info.st_size < 54 ||
        (uint64_t)info.st_size > FILE_MANAGER_WALLPAPER_MAX_BYTES;
    uint32_t byte_count = failed ? 0U : (uint32_t)info.st_size;
    uint32_t page_count = failed ? 0U : (byte_count + 4095U) / 4096U;
    long raw_handle = failed ? -1 : syscall(
        OS_LINUX_SYS_MEMOBJ_CREATE,
        (uint64_t)app->file_data_broker_handle, page_count);
    int cap_handle = raw_handle >= 0 &&
                     raw_handle < OS_LINUX_CAP_HANDLE_LIMIT
        ? (int)raw_handle : -1;
    if (cap_handle < 0) failed = 1;
    int mapped = 0;
    if (!failed && syscall(OS_LINUX_SYS_MEMOBJ_MAP,
                           (uint64_t)cap_handle,
                           OS_LINUX_MEMOBJ_MAP_BASE,
                           OS_LINUX_MEMOBJ_MAP_WRITE) != 0)
        failed = 1;
    else if (!failed)
        mapped = 1;
    uint32_t offset = 0;
    while (!failed && offset < byte_count) {
        ssize_t amount = read(
            fd, (uint8_t *)(uintptr_t)OS_LINUX_MEMOBJ_MAP_BASE + offset,
            byte_count - offset);
        if (amount < 0 && errno == EINTR) continue;
        if (amount <= 0) {
            failed = 1;
            break;
        }
        offset += (uint32_t)amount;
    }
    uint8_t trailing_byte = 0;
    ssize_t trailing_count = 0;
    if (!failed) {
        do {
            trailing_count = read(fd, &trailing_byte, sizeof(trailing_byte));
        } while (trailing_count < 0 && errno == EINTR);
        if (trailing_count != 0) failed = 1;
    }
    if (close(fd) != 0) failed = 1;
    if (mapped && syscall(OS_LINUX_SYS_MEMOBJ_UNMAP,
                          (uint64_t)cap_handle,
                          OS_LINUX_MEMOBJ_MAP_BASE, 0) != 0)
        failed = 1;
    if (!failed && syscall(OS_LINUX_SYS_CAP_REVOKE,
                           (uint64_t)cap_handle,
                           OS_LINUX_CAP_WRITE) != 0)
        failed = 1;
    if (failed) {
        if (cap_handle >= 0)
            (void)syscall(OS_LINUX_SYS_CAP_REVOKE,
                          (uint64_t)cap_handle,
                          OS_LINUX_CAP_READ | OS_LINUX_CAP_WRITE |
                              OS_LINUX_CAP_GRANT);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "IMAGE READ FAILED OR EXCEEDS 8 MB");
        return -1;
    }

    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = OS_DESKTOP_OP_IMPORT_WALLPAPER_BMP;
    request.data[1] = byte_count;
    request.cap_handle = cap_handle;
    request.cap_rights = OS_LINUX_CAP_READ | OS_LINUX_CAP_GRANT;
    request.cap_flags = OS_LINUX_IPC_CAP_PRESENT;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    (void)syscall(OS_LINUX_SYS_CAP_REVOKE, (uint64_t)cap_handle,
                  OS_LINUX_CAP_READ | OS_LINUX_CAP_WRITE |
                      OS_LINUX_CAP_GRANT);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags != 0 || request.cap_handle >= 0 ||
        request.cap_rights != 0 || request.reserved != 0 ||
        request.data[0] != OS_DESKTOP_STATUS_OK) {
        snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
            request.data[0] == OS_DESKTOP_STATUS_INVALID
                ? "UNSUPPORTED OR INVALID BMP"
                : "WALLPAPER IMPORT FAILED");
        return -1;
    }
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             "CUSTOM WALLPAPER APPLIED");
    puts("File Manager: wallpaper import PASS");
    fflush(stdout);
    return 0;
}

static void welcome_file_manager_parent(welcome_app_t *app) {
    if (!app || !app->file_manager_path[0]) return;
    const int data_root =
        strncmp(app->file_manager_path, "/data", 5U) == 0 &&
        (app->file_manager_path[5] == '\0' ||
         app->file_manager_path[5] == '/');
    const char *root = data_root ? "/data" : "/ext";
    if (strcmp(app->file_manager_path, root) == 0) return;
    char destination[FILE_MANAGER_PATH_LIMIT];
    snprintf(destination, sizeof(destination), "%s", app->file_manager_path);
    char *slash = strrchr(destination, '/');
    if (!slash || slash <= destination + strlen(root)) {
        snprintf(destination, sizeof(destination), "%s", root);
    } else {
        *slash = '\0';
    }
    (void)welcome_file_manager_navigate(app, destination, 0);
}

static int welcome_file_manager_data_available(void) {
    struct stat info;
    return stat("/data/home", &info) == 0 && S_ISDIR(info.st_mode);
}

static int welcome_file_manager_ext_available(void) {
    struct stat info;
    return stat("/ext/home", &info) == 0 && S_ISDIR(info.st_mode);
}

static int welcome_file_manager_show_places(const welcome_app_t *app) {
    return app && app->file_manager_mode && !app->archive_mode &&
        !app->file_manager_preview && !app->file_manager_action &&
        app->width >= 560U && app->height >= 260U;
}

static int welcome_file_manager_grid(const welcome_app_t *app) {
    return app && app->file_manager_mode && app->file_manager_icon_view &&
        !app->archive_mode && !app->file_manager_preview &&
        app->width >= 480U && app->height >= 270U;
}

static uint32_t welcome_file_manager_grid_columns(const welcome_app_t *app) {
    return app->width >= 800U ? FILE_MANAGER_GRID_WIDE_COLUMNS
                              : FILE_MANAGER_GRID_COMPACT_COLUMNS;
}

static uint32_t welcome_file_manager_page_size(const welcome_app_t *app) {
    return welcome_file_manager_grid(app)
        ? welcome_file_manager_grid_columns(app) * FILE_MANAGER_GRID_ROWS
                                          : FILE_MANAGER_VISIBLE_ENTRY_COUNT;
}

static int welcome_file_manager_grid_cell(const welcome_app_t *app, uint32_t left,
                                          uint32_t x, uint32_t y) {
    if (x < left || x >= 312U || y < 60U || y >= 150U) return -1;
    uint32_t columns = welcome_file_manager_grid_columns(app);
    uint32_t column = (x - left) * columns / (312U - left);
    return (int)(((y - 60U) / 30U) * columns + column);
}

static void welcome_file_manager_set_view(welcome_app_t *app, int icons) {
    if (!app || !app->file_manager_mode || app->archive_mode) return;
    uint32_t first = app->file_manager_page * welcome_file_manager_page_size(app);
    if (app->file_selection.focus >= 0) first = (uint32_t)app->file_selection.focus;
    app->file_manager_icon_view = icons != 0;
    app->file_manager_page = first / welcome_file_manager_page_size(app);
    printf("File Manager: view %s\n", welcome_file_manager_grid(app) ? "icons" : "list");
    fflush(stdout);
}

static const char *welcome_file_manager_place_path(const welcome_app_t *app,
                                                  uint32_t place) {
    if (!app) return NULL;
    switch (place) {
    case 0U: return app->file_manager_has_data ? "/data/home" : "/ext/home";
    case 1U: return app->file_manager_has_data ? "/data" : NULL;
    case 2U: return "/ext";
    case 3U: return welcome_file_manager_trash_path(app);
    default: return NULL;
    }
}

static const uint32_t g_file_manager_place_rows[4] = {74U, 123U, 142U, 94U};

static int welcome_file_manager_place_at(int32_t x, int32_t y) {
    if (x < 20 || x >= 94 || y < 0) return -1;
    for (uint32_t i = 0; i < 4U; ++i)
        if ((uint32_t)y >= g_file_manager_place_rows[i] &&
            (uint32_t)y < g_file_manager_place_rows[i] + 18U) return (int)i;
    return -1;
}

static int welcome_file_manager_place_selected(const welcome_app_t *app,
                                                uint32_t place) {
    const char *path = welcome_file_manager_place_path(app, place);
    if (!path) return 0;
    if (welcome_file_manager_in_trash(app)) return place == 3U;
    size_t length = strlen(path);
    if (strncmp(app->file_manager_path, path, length) != 0 ||
        (app->file_manager_path[length] && app->file_manager_path[length] != '/'))
        return 0;
    if (place != 0U && welcome_file_manager_place_selected(app, 0U)) return 0;
    return 1;
}

static void welcome_file_manager_switch_volume(welcome_app_t *app) {
    if (!app) return;
    const int on_data =
        strncmp(app->file_manager_path, "/data", 5U) == 0 &&
        (app->file_manager_path[5] == '\0' ||
         app->file_manager_path[5] == '/');
    const char *destination;
    if (on_data) destination = "/ext/home";
    else if (welcome_file_manager_data_available()) destination = "/data/home";
    else {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "DATA VOLUME NOT AVAILABLE");
        return;
    }
    (void)welcome_file_manager_navigate(app, destination, 0);
}

static int welcome_driver_control_call(welcome_app_t *app,
                                       ipc_msg_t *message,
                                       uint64_t operation,
                                       uint64_t argument,
                                       uint64_t argument2) {
    if (!app || !message || app->driver_control_endpoint_handle < 0)
        return -1;
    *message = (ipc_msg_t){0};
    message->label = OS_DRIVER_MANAGER_REQUEST_LABEL;
    message->data[0] = operation;
    message->data[1] = argument;
    message->data[2] = argument2;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->driver_control_endpoint_handle,
                      (uintptr_t)message);
    if (rc != 0 || message->label != OS_DRIVER_MANAGER_REPLY_LABEL ||
        message->data[0] != operation || message->cap_flags != 0 ||
        message->cap_handle >= 0 || message->cap_rights != 0 ||
        message->reserved != 0)
        return -1;
    return 0;
}

static int welcome_driver_refresh(welcome_app_t *app) {
    if (!app || !app->settings_mode ||
        app->driver_control_endpoint_handle < 0) {
        if (app) snprintf(app->desktop_status, sizeof(app->desktop_status),
                          "DRIVER CONTROL OFFLINE");
        return -1;
    }
    app->driver_count = 0;
    for (uint32_t index = 0; index < SETTINGS_DRIVER_LIMIT; ++index) {
        ipc_msg_t reply;
        if (welcome_driver_control_call(app, &reply,
                OS_DRIVER_MANAGER_OP_ENUM, index, 0) != 0) {
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "DRIVER QUERY FAILED");
            return -1;
        }
        if (!reply.data[1]) break;
        uint32_t flags = (uint32_t)reply.data[2];
        const uint32_t known_flags = OS_DRIVER_MANAGER_ENTRY_PRESENT |
            OS_DRIVER_MANAGER_ENTRY_RUNNING |
            OS_DRIVER_MANAGER_ENTRY_STARTING |
            OS_DRIVER_MANAGER_ENTRY_STOPPING;
        if (reply.data[2] > UINT32_MAX ||
            (flags & ~known_flags) != 0 ||
            !(flags & OS_DRIVER_MANAGER_ENTRY_PRESENT)) {
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "DRIVER LIST INVALID");
            return -1;
        }
        app->driver_ids[app->driver_count] = reply.data[1];
        app->driver_state_flags[app->driver_count] = flags;
        char *name = app->driver_names[app->driver_count];
        memset(name, 0, sizeof(app->driver_names[app->driver_count]));
        int name_finished = 0;
        for (uint64_t chunk = 0; chunk < 4U && !name_finished; ++chunk) {
            ipc_msg_t name_reply;
            if (welcome_driver_control_call(app, &name_reply,
                    OS_DRIVER_MANAGER_OP_NAME_CHUNK, index, chunk) != 0 ||
                (int64_t)name_reply.data[1] != 0) {
                snprintf(app->desktop_status,
                         sizeof(app->desktop_status),
                         "DRIVER NAME QUERY FAILED");
                return -1;
            }
            for (uint64_t byte = 0; byte < 8U; ++byte) {
                uint64_t offset = chunk * 8U + byte;
                char ch = (char)(name_reply.data[2] >> (byte * 8U));
                name[offset] = ch;
                if (!ch) {
                    name_finished = 1;
                    break;
                }
            }
        }
        name[sizeof(app->driver_names[app->driver_count]) - 1U] = '\0';
        app->driver_count++;
    }
    if (app->driver_selected >= app->driver_count)
        app->driver_selected = 0;
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             app->driver_count ? "DRIVER LIST UPDATED" : "NO DRIVERS FOUND");
    return 0;
}

static int welcome_driver_lifecycle(welcome_app_t *app, uint64_t operation) {
    if (!app || app->driver_selected >= app->driver_count) {
        if (app) snprintf(app->desktop_status, sizeof(app->desktop_status),
                          "SELECT A DRIVER");
        return -1;
    }
    uint64_t manifest_id = app->driver_ids[app->driver_selected];
    ipc_msg_t reply;
    if (welcome_driver_control_call(app, &reply, operation, manifest_id, 0) != 0 ||
        (int64_t)reply.data[1] != 0) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 operation == OS_DRIVER_MANAGER_OP_START
                     ? "START REQUEST FAILED" : "STOP REQUEST FAILED");
        return -1;
    }
    (void)welcome_driver_refresh(app);
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             operation == OS_DRIVER_MANAGER_OP_START
                 ? "START REQUEST ACCEPTED" : "STOP REQUEST ACCEPTED");
    return 0;
}

static int welcome_snapshot_drop_grant(int handle) {
    return syscall(OS_LINUX_SYS_CAP_REVOKE, (uint64_t)handle,
                   OS_LINUX_CAP_GRANT) == 0;
}

static int welcome_app_catalog_snapshot_valid(
    const uint8_t *bytes, const os_desktop_snapshot_header_v2_t *header);
static int welcome_app_directory_store(
    welcome_app_t *app, const uint8_t *bytes,
    const os_desktop_snapshot_header_v2_t *header);

static int welcome_session_query(welcome_app_t *app, uint64_t operation,
                                 int quiet) {
    if (!app || app->desktop_endpoint_handle < 0) return -1;
    ipc_msg_t message = {0};
    message.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    message.data[0] = operation;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&message);
    if (rc != 0 || message.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        message.data[0] != OS_DESKTOP_STATUS_OK ||
        message.cap_flags != OS_LINUX_IPC_CAP_PRESENT ||
        message.cap_handle < 0 ||
        message.cap_rights != (OS_LINUX_CAP_READ | OS_LINUX_CAP_GRANT)) {
        if (!quiet && !app->session_bootstrap_pending)
            printf("Welcome: desktop session query failed\n");
        return -1;
    }
    int snapshot_handle = message.cap_handle;
    if (!welcome_snapshot_drop_grant(snapshot_handle)) {
        (void)syscall(OS_LINUX_SYS_CAP_REVOKE,
                      (uint64_t)snapshot_handle,
                      OS_LINUX_CAP_READ | OS_LINUX_CAP_GRANT);
        return -1;
    }
    if (syscall(OS_LINUX_SYS_MEMOBJ_MAP, (uint64_t)snapshot_handle,
                OS_LINUX_MEMOBJ_MAP_BASE, 0) != 0) {
        (void)syscall(OS_LINUX_SYS_CAP_REVOKE,
                      (uint64_t)snapshot_handle, OS_LINUX_CAP_READ);
        return -1;
    }
    const os_desktop_snapshot_header_v2_t *header =
        (const os_desktop_snapshot_header_v2_t *)(uintptr_t)
            OS_LINUX_MEMOBJ_MAP_BASE;
    uint16_t expected_kind = operation == OS_DESKTOP_OP_GET_APP_CATALOG
        ? OS_DESKTOP_SNAPSHOT_APPLICATIONS : OS_DESKTOP_SNAPSHOT_WINDOWS;
    int valid = header->magic == OS_DESKTOP_SNAPSHOT_MAGIC &&
        header->version == OS_DESKTOP_SESSION_PROTOCOL_V2 &&
        header->kind == expected_kind &&
        header->header_size == sizeof(*header) &&
        header->record_size != 0 && header->total_size >= sizeof(*header) &&
        header->total_size <=
            (operation == OS_DESKTOP_OP_GET_APP_CATALOG
                ? OS_DESKTOP_APP_CATALOG_MAX_BYTES : 4096U) &&
        header->records_offset <= header->total_size &&
        header->record_count <=
            (header->total_size - header->records_offset) /
                header->record_size &&
        header->strings_offset <= header->total_size &&
        header->strings_size <= header->total_size - header->strings_offset;
    if (valid && operation == OS_DESKTOP_OP_GET_APP_CATALOG) {
        const uint8_t *bytes = (const uint8_t *)(const void *)header;
        valid = message.data[1] == header->generation &&
            message.data[2] == header->record_count &&
            welcome_app_catalog_snapshot_valid(bytes, header) &&
            welcome_app_directory_store(app, bytes, header) == 0;
    }
    if (valid) {
        if (!quiet)
            printf("Welcome: desktop catalog returned %u entries\n",
                   header->record_count);
    } else {
        if (!quiet && !app->session_bootstrap_pending)
            printf("Welcome: desktop catalog snapshot was malformed\n");
    }
    (void)syscall(OS_LINUX_SYS_MEMOBJ_UNMAP,
                  (uint64_t)snapshot_handle, OS_LINUX_MEMOBJ_MAP_BASE, 0);
    (void)syscall(OS_LINUX_SYS_CAP_REVOKE,
                  (uint64_t)snapshot_handle, OS_LINUX_CAP_READ);
    return valid ? 0 : -1;
}

static int welcome_snapshot_string_inside(
    const os_desktop_snapshot_header_v2_t *header,
    uint32_t offset, uint32_t length) {
    if (!header || !length || offset < header->strings_offset ||
        offset > header->total_size || length > header->total_size - offset)
        return 0;
    uint32_t relative = offset - header->strings_offset;
    return relative <= header->strings_size &&
        length <= header->strings_size - relative;
}

static int welcome_app_catalog_snapshot_valid(
    const uint8_t *bytes, const os_desktop_snapshot_header_v2_t *header) {
    if (!bytes || !header ||
        header->magic != OS_DESKTOP_SNAPSHOT_MAGIC ||
        header->version != OS_DESKTOP_SESSION_PROTOCOL_V2 ||
        header->kind != OS_DESKTOP_SNAPSHOT_APPLICATIONS ||
        header->header_size != sizeof(*header) ||
        header->record_size != sizeof(os_desktop_app_record_v2_t) ||
        (header->generation != OS_APP_CATALOG_GENERATION_V1 &&
         ((uint32_t)(header->generation >> 32) !=
              (uint32_t)OS_APP_CATALOG_GENERATION_V1 ||
          (uint32_t)header->generation == 0)) ||
        header->record_count < OS_BUILTIN_APP_COUNT ||
        header->record_count > WELCOME_APP_DIRECTORY_LIMIT ||
        header->total_size < sizeof(*header) ||
        header->total_size > OS_DESKTOP_APP_CATALOG_MAX_BYTES ||
        header->records_offset < header->header_size ||
        header->records_offset > header->total_size ||
        header->record_count > (header->total_size - header->records_offset) /
            sizeof(os_desktop_app_record_v2_t) ||
        header->reserved != 0)
        return 0;

    uint64_t records_end = (uint64_t)header->records_offset +
        (uint64_t)header->record_count * sizeof(os_desktop_app_record_v2_t);
    uint64_t actions_end = (uint64_t)header->actions_offset +
        (uint64_t)header->actions_count *
            sizeof(os_desktop_action_record_v1_t);
    uint64_t data_types_end = (uint64_t)header->data_types_offset +
        (uint64_t)header->data_types_count *
            sizeof(os_desktop_data_type_record_v1_t);
    uint64_t permissions_end = (uint64_t)header->permissions_offset +
        (uint64_t)header->permissions_count *
            sizeof(os_desktop_permission_request_record_v1_t);
    if (records_end != header->actions_offset ||
        actions_end != header->data_types_offset ||
        data_types_end != header->permissions_offset ||
        permissions_end != header->strings_offset ||
        header->strings_offset > header->total_size ||
        header->strings_size > header->total_size - header->strings_offset ||
        permissions_end > header->total_size)
        return 0;

    const os_desktop_app_record_v2_t *records =
        (const os_desktop_app_record_v2_t *)(const void *)(
            bytes + header->records_offset);
    const os_desktop_action_record_v1_t *actions =
        (const os_desktop_action_record_v1_t *)(const void *)(
            bytes + header->actions_offset);
    const os_desktop_data_type_record_v1_t *data_types =
        (const os_desktop_data_type_record_v1_t *)(const void *)(
            bytes + header->data_types_offset);
    const os_desktop_permission_request_record_v1_t *permissions =
        (const os_desktop_permission_request_record_v1_t *)(const void *)(
            bytes + header->permissions_offset);
    uint32_t expected_action_index = 0;
    uint32_t expected_data_type_index = 0;
    uint32_t expected_permission_index = 0;
    for (uint32_t i = 0; i < header->record_count; ++i) {
        const os_desktop_app_record_v2_t *record = &records[i];
        if (i >= OS_BUILTIN_APP_COUNT) {
            if ((record->entry_id & 0xC000000000000000ULL) !=
                    OS_APP_MANAGER_INSTALLED_ENTRY_BASE ||
                record->flags != 0 || record->reserved != 0 ||
                record->icon_asset_offset != 0 ||
                record->icon_asset_length != 0 || record->icon_width != 0 ||
                record->icon_height != 0 ||
                record->first_action != expected_action_index ||
                record->action_count != 0 ||
                record->first_data_type != expected_data_type_index ||
                record->data_type_count != 0 ||
                record->first_permission != expected_permission_index ||
                record->permission_count != 0 ||
                record->app_id_length < 3U ||
                record->app_id_length > 128U ||
                record->display_name_length == 0 ||
                record->display_name_length > 128U ||
                !welcome_snapshot_string_inside(
                    header, record->app_id_offset, record->app_id_length) ||
                !welcome_snapshot_string_inside(
                    header, record->display_name_offset,
                    record->display_name_length))
                return 0;
            for (uint32_t j = 0; j < record->display_name_length; ++j) {
                uint8_t ch = bytes[record->display_name_offset + j];
                if (ch < 0x20U || ch > 0x7eU) return 0;
            }
            for (uint32_t j = 0; j < i; ++j)
                if (records[j].entry_id == record->entry_id)
                    return 0;
            continue;
        }
        const os_builtin_app_entry_v1_t *expected = &g_builtin_apps[i];
        size_t app_id_length = strnlen(expected->application_id, 129U);
        size_t display_name_length = strnlen(expected->display_name, 129U);
        if (!app_id_length || app_id_length > 128U ||
            !display_name_length || display_name_length > 128U ||
            expected->action_count > 32U ||
            expected->data_type_count > 128U ||
            expected->requested_permission_count > 64U ||
            (expected->action_count && !expected->actions) ||
            (expected->data_type_count && !expected->data_types) ||
            (expected->requested_permission_count &&
             !expected->requested_permissions) ||
            record->entry_id != expected->entry_id ||
            record->app_id_length != app_id_length ||
            record->display_name_length != display_name_length ||
            record->flags != expected->capability_flags ||
            record->reserved != 0 || record->icon_asset_offset != 0 ||
            record->icon_asset_length != 0 || record->icon_width != 0 ||
            record->icon_height != 0 ||
            record->first_action != expected_action_index ||
            record->action_count != expected->action_count ||
            record->first_data_type != expected_data_type_index ||
            record->data_type_count != expected->data_type_count ||
            record->first_permission != expected_permission_index ||
            record->permission_count !=
                expected->requested_permission_count ||
            !welcome_snapshot_string_inside(
                header, record->app_id_offset, record->app_id_length) ||
            !welcome_snapshot_string_inside(
                header, record->display_name_offset,
                record->display_name_length) ||
            memcmp(bytes + record->app_id_offset,
                   expected->application_id, app_id_length) != 0 ||
            memcmp(bytes + record->display_name_offset,
                   expected->display_name, display_name_length) != 0)
            return 0;

        for (uint32_t j = 0; j < expected->action_count; ++j) {
            const os_app_action_v1_t *expected_action =
                &expected->actions[j];
            const os_desktop_action_record_v1_t *action =
                &actions[expected_action_index++];
            size_t id_length = strnlen(expected_action->id, 65U);
            size_t label_length = strnlen(expected_action->label, 129U);
            if (!id_length || id_length > 64U || !label_length ||
                label_length > 128U || action->id_length != id_length ||
                action->label_length != label_length ||
                !welcome_snapshot_string_inside(
                    header, action->id_offset, action->id_length) ||
                !welcome_snapshot_string_inside(
                    header, action->label_offset, action->label_length) ||
                memcmp(bytes + action->id_offset,
                       expected_action->id, id_length) != 0 ||
                memcmp(bytes + action->label_offset,
                       expected_action->label, label_length) != 0)
                return 0;
        }
        for (uint32_t j = 0; j < expected->data_type_count; ++j) {
            const os_desktop_data_type_record_v1_t *data_type =
                &data_types[expected_data_type_index++];
            size_t mime_length = strnlen(expected->data_types[j], 129U);
            if (!mime_length || mime_length > 128U ||
                data_type->mime_length != mime_length ||
                !welcome_snapshot_string_inside(
                    header, data_type->mime_offset,
                    data_type->mime_length) ||
                memcmp(bytes + data_type->mime_offset,
                       expected->data_types[j], mime_length) != 0)
                return 0;
        }
        for (uint32_t j = 0; j < expected->requested_permission_count; ++j) {
            const os_app_permission_request_v1_t *permission =
                &expected->requested_permissions[j];
            const os_desktop_permission_request_record_v1_t *request =
                &permissions[expected_permission_index++];
            if (!permission->name || !permission->scope ||
                !permission->reason)
                return 0;
            size_t name_length = strnlen(permission->name, 97U);
            size_t scope_length = strnlen(permission->scope, 33U);
            size_t reason_length = strnlen(permission->reason, 513U);
            size_t data_type_length = permission->data_type
                ? strnlen(permission->data_type, 129U) : 0U;
            if (!name_length || name_length > 96U || !scope_length ||
                scope_length > 32U || !reason_length ||
                reason_length > 512U ||
                (permission->data_type &&
                 (!data_type_length || data_type_length > 128U)))
                return 0;
            if (request->name_length != name_length ||
                request->scope_length != scope_length ||
                request->reason_length != reason_length ||
                !welcome_snapshot_string_inside(
                    header, request->name_offset, request->name_length) ||
                !welcome_snapshot_string_inside(
                    header, request->scope_offset, request->scope_length) ||
                !welcome_snapshot_string_inside(
                    header, request->reason_offset, request->reason_length) ||
                memcmp(bytes + request->name_offset,
                       permission->name, name_length) != 0 ||
                memcmp(bytes + request->scope_offset,
                       permission->scope, scope_length) != 0 ||
                memcmp(bytes + request->reason_offset,
                       permission->reason, reason_length) != 0)
                return 0;
            if (permission->data_type) {
                if (request->data_type_length != data_type_length ||
                    !welcome_snapshot_string_inside(
                        header, request->data_type_offset,
                        request->data_type_length) ||
                    memcmp(bytes + request->data_type_offset,
                           permission->data_type, data_type_length) != 0)
                    return 0;
            } else if (request->data_type_offset != 0 ||
                       request->data_type_length != 0) {
                return 0;
            }
        }
    }
    return expected_action_index == header->actions_count &&
        expected_data_type_index == header->data_types_count &&
        expected_permission_index == header->permissions_count;
}

static int welcome_app_directory_store(
    welcome_app_t *app, const uint8_t *bytes,
    const os_desktop_snapshot_header_v2_t *header) {
    if (!app || !bytes || !header ||
        header->record_count > WELCOME_APP_DIRECTORY_LIMIT)
        return -1;
    const os_desktop_app_record_v2_t *records =
        (const os_desktop_app_record_v2_t *)(const void *)(
            bytes + header->records_offset);
    memset(app->app_directory_entry_ids, 0,
           sizeof(app->app_directory_entry_ids));
    memset(app->app_directory_names, 0,
           sizeof(app->app_directory_names));
    for (uint32_t i = 0; i < header->record_count; ++i) {
        const os_desktop_app_record_v2_t *record = &records[i];
        memcpy(app->app_directory_names[i],
               bytes + record->display_name_offset,
               record->display_name_length);
        app->app_directory_names[i][record->display_name_length] = '\0';
        app->app_directory_entry_ids[i] = record->entry_id;
    }
    app->app_directory_count = header->record_count;
    app->app_directory_generation = header->generation;
    if (app->selected_app_index >= app->app_directory_count)
        app->selected_app_index = 0;
    return 0;
}

static int welcome_settings_permission_query(welcome_app_t *app,
                                            uint32_t app_index,
                                            uint32_t *granted_out,
                                            uint32_t *declared_out) {
    if (!app || !app->settings_mode || app->desktop_endpoint_handle < 0 ||
        !app->settings_catalog_generation ||
        app_index >= OS_BUILTIN_APP_COUNT || !granted_out || !declared_out)
        return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = OS_DESKTOP_OP_GET_APP_PERMISSION;
    request.data[1] = app->settings_catalog_generation;
    request.data[2] = app_index;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.data[0] != OS_DESKTOP_STATUS_OK || request.cap_flags != 0 ||
        request.cap_handle >= 0 || request.cap_rights != 0 ||
        request.reserved != 0 || request.data[1] > UINT32_MAX ||
        request.data[2] > UINT32_MAX ||
        ((uint32_t)request.data[1] &
         ~(uint32_t)OS_APP_CAPABILITY_USER_MANAGED_MASK) != 0 ||
        ((uint32_t)request.data[2] &
         ~(uint32_t)OS_APP_CAPABILITY_USER_MANAGED_MASK) != 0 ||
        (((uint32_t)request.data[1] & (uint32_t)request.data[2]) !=
         (uint32_t)request.data[1]))
        return -1;
    *granted_out = (uint32_t)request.data[1];
    *declared_out = (uint32_t)request.data[2];
    return 0;
}

static int welcome_settings_permission_set(welcome_app_t *app,
                                           uint32_t app_index,
                                           uint32_t granted) {
    if (!app || !app->settings_mode || app->desktop_endpoint_handle < 0 ||
        !app->settings_catalog_generation ||
        app_index >= OS_BUILTIN_APP_COUNT ||
        (granted & ~(uint32_t)OS_APP_CAPABILITY_USER_MANAGED_MASK) != 0 ||
        (granted & ~app->settings_app_network_declared[app_index]) != 0)
        return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = OS_DESKTOP_OP_SET_APP_PERMISSION;
    request.data[1] = app->settings_catalog_generation;
    request.data[2] = ((uint64_t)granted << 32) | app_index;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.data[0] != OS_DESKTOP_STATUS_OK || request.data[1] != granted ||
        request.cap_flags != 0 || request.cap_handle >= 0 ||
        request.cap_rights != 0 || request.reserved != 0)
        return -1;
    app->settings_app_network_granted[app_index] = granted;
    return 0;
}

static int welcome_settings_permission_toggle(welcome_app_t *app,
                                              uint32_t permission) {
    if (!app || app->selected_app_index >= app->settings_app_count ||
        (permission != OS_APP_CAPABILITY_NETWORK_CONNECT &&
         permission != OS_APP_CAPABILITY_NETWORK_LISTEN &&
         permission != OS_APP_CAPABILITY_PRINTER_SUBMIT &&
         permission != OS_APP_CAPABILITY_NOTIFICATION_SEND))
        return -1;
    uint32_t index = app->selected_app_index;
    uint32_t declared = app->settings_app_network_declared[index];
    if (!(declared & permission)) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "APP DID NOT REQUEST THIS RIGHT");
        return -1;
    }
    uint32_t granted = app->settings_app_network_granted[index] ^ permission;
    if (welcome_settings_permission_set(app, index, granted) != 0) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "PERMISSION CHANGE FAILED");
        return -1;
    }
    const char *permission_name =
        permission == OS_APP_CAPABILITY_NETWORK_CONNECT
            ? "network.connect"
        : permission == OS_APP_CAPABILITY_NETWORK_LISTEN
            ? "network.listen"
        : permission == OS_APP_CAPABILITY_PRINTER_SUBMIT
            ? "printer.submit" : "notifications.send";
    snprintf(app->desktop_status, sizeof(app->desktop_status), "%s %s",
             (granted & permission) ? "RIGHT GRANTED:" : "RIGHT REVOKED:",
             permission_name);
    printf("Settings Permission Broker: %s %s\n",
           g_builtin_apps[index].application_id,
           permission_name);
    fflush(stdout);
    return 0;
}

static int welcome_notification_fixed_text_valid(const char *text,
                                                 uint32_t capacity,
                                                 uint16_t length) {
    if (!text || !length || length >= capacity || text[length] != '\0')
        return 0;
    for (uint32_t i = 0; i < length; ++i) {
        unsigned char ch = (unsigned char)text[i];
        if (ch < 0x20U || ch > 0x7eU) return 0;
    }
    for (uint32_t i = (uint32_t)length + 1U; i < capacity; ++i)
        if (text[i] != '\0') return 0;
    return 1;
}

static int welcome_notification_center_refresh(welcome_app_t *app) {
    if (!app || !app->notification_center_mode ||
        app->desktop_endpoint_handle < 0)
        return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = OS_DESKTOP_OP_GET_NOTIFICATION_SNAPSHOT;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.data[0] != OS_DESKTOP_STATUS_OK ||
        request.cap_flags != OS_LINUX_IPC_CAP_PRESENT ||
        request.cap_handle < 0 ||
        request.cap_rights != (OS_LINUX_CAP_READ | OS_LINUX_CAP_GRANT) ||
        request.reserved != 0 || request.data[2] >
            OS_DESKTOP_NOTIFICATION_HISTORY_MAX) {
        if (request.cap_flags == OS_LINUX_IPC_CAP_PRESENT &&
            request.cap_handle >= 0)
            (void)syscall(OS_LINUX_SYS_CAP_REVOKE,
                          (uint64_t)request.cap_handle,
                          OS_LINUX_CAP_READ | OS_LINUX_CAP_GRANT);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "NOTIFICATION HISTORY UNAVAILABLE");
        return -1;
    }
    int handle = request.cap_handle;
    if (!welcome_snapshot_drop_grant(handle) ||
        syscall(OS_LINUX_SYS_MEMOBJ_MAP, (uint64_t)handle,
                OS_LINUX_MEMOBJ_MAP_BASE, 0) != 0) {
        (void)syscall(OS_LINUX_SYS_CAP_REVOKE, (uint64_t)handle,
                      OS_LINUX_CAP_READ | OS_LINUX_CAP_GRANT);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "NOTIFICATION SNAPSHOT MAP FAILED");
        return -1;
    }
    const uint8_t *bytes = (const uint8_t *)(uintptr_t)
        OS_LINUX_MEMOBJ_MAP_BASE;
    os_desktop_notification_snapshot_v1_t header;
    memcpy(&header, bytes, sizeof(header));
    uint32_t count = header.record_count;
    uint32_t expected_size = (uint32_t)sizeof(header) + count *
        (uint32_t)sizeof(os_desktop_notification_record_v1_t);
    int valid = header.magic == OS_DESKTOP_NOTIFICATION_MAGIC &&
        header.version == 1U && header.header_size == sizeof(header) &&
        header.reserved == 0 && count <=
            OS_DESKTOP_NOTIFICATION_HISTORY_MAX &&
        header.total_size == expected_size && expected_size <= 4096U &&
        request.data[1] == header.generation &&
        request.data[2] == header.record_count;
    os_desktop_notification_record_v1_t records[
        OS_DESKTOP_NOTIFICATION_HISTORY_MAX] = {0};
    for (uint32_t i = 0; valid && i < count; ++i) {
        memcpy(&records[i], bytes + sizeof(header) + i * sizeof(records[i]),
               sizeof(records[i]));
        int known_app = 0;
        for (uint32_t app_index = 0; app_index < OS_BUILTIN_APP_COUNT;
             ++app_index)
            if (records[i].app_entry_id ==
                g_builtin_apps[app_index].entry_id) {
                known_app = 1;
                break;
            }
        if (!records[i].id || !known_app || records[i].flags != 0 ||
            !welcome_notification_fixed_text_valid(
                records[i].title, sizeof(records[i].title),
                records[i].title_length) ||
            !welcome_notification_fixed_text_valid(
                records[i].body, sizeof(records[i].body),
                records[i].body_length))
            valid = 0;
    }
    int unmap_ok = syscall(OS_LINUX_SYS_MEMOBJ_UNMAP, (uint64_t)handle,
                           OS_LINUX_MEMOBJ_MAP_BASE, 0) == 0;
    (void)syscall(OS_LINUX_SYS_CAP_REVOKE, (uint64_t)handle,
                  OS_LINUX_CAP_READ);
    if (!valid || !unmap_ok) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "NOTIFICATION SNAPSHOT INVALID");
        return -1;
    }
    memcpy(app->notification_records, records, sizeof(records));
    app->notification_record_count = count;
    app->notification_generation = header.generation;
    if (app->notification_selected >= count)
        app->notification_selected = count ? count - 1U : 0U;
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             "NOTIFICATIONS: %u", count);
    return 0;
}

static int welcome_notification_center_action(welcome_app_t *app,
                                               uint32_t operation,
                                               uint64_t notification_id) {
    if (!app || !app->notification_center_mode ||
        app->desktop_endpoint_handle < 0 ||
        (operation != OS_DESKTOP_OP_DISMISS_NOTIFICATION &&
         operation != OS_DESKTOP_OP_CLEAR_NOTIFICATION_HISTORY) ||
        (operation == OS_DESKTOP_OP_DISMISS_NOTIFICATION &&
         !notification_id))
        return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = operation;
    request.data[1] = operation == OS_DESKTOP_OP_DISMISS_NOTIFICATION
        ? notification_id : 0U;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags != 0 || request.cap_handle >= 0 ||
        request.cap_rights != 0 || request.reserved != 0 ||
        request.data[0] != OS_DESKTOP_STATUS_OK) {
        const char *failure = request.data[0] == OS_DESKTOP_STATUS_NOT_FOUND
            ? "NOTIFICATION EXPIRED" : "NOTIFICATION ACTION FAILED";
        (void)welcome_notification_center_refresh(app);
        snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
                 failure);
        return -1;
    }
    app->notification_selected = 0;
    return welcome_notification_center_refresh(app);
}

static int welcome_notification_post_sample(welcome_app_t *app) {
    if (!app || !app->clipboard_provider_mode ||
        app->notification_endpoint_handle < 0 ||
        app->notification_broker_handle < 0) {
        if (app) snprintf(app->desktop_status, sizeof(app->desktop_status),
                          "GRANT IN SETTINGS, THEN RELAUNCH");
        return -1;
    }
    long handle = syscall(OS_LINUX_SYS_MEMOBJ_CREATE,
                          (uint64_t)app->notification_broker_handle, 1U);
    if (handle < 0 || syscall(OS_LINUX_SYS_MEMOBJ_MAP, (uint64_t)handle,
            OS_LINUX_MEMOBJ_MAP_BASE, OS_LINUX_MEMOBJ_MAP_WRITE) != 0) {
        if (handle >= 0)
            (void)syscall(OS_LINUX_SYS_CAP_REVOKE, (uint64_t)handle,
                          OS_LINUX_CAP_READ | OS_LINUX_CAP_WRITE |
                              OS_LINUX_CAP_GRANT);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "NOTIFICATION BUFFER UNAVAILABLE");
        return -1;
    }
    os_desktop_notification_request_v1_t payload = {0};
    static const char title[] = "Clipboard Example";
    static const char body[] = "A notification from an approved app.";
    payload.magic = OS_DESKTOP_NOTIFICATION_MAGIC;
    payload.version = 1U;
    payload.size = sizeof(payload);
    payload.title_length = sizeof(title) - 1U;
    payload.body_length = sizeof(body) - 1U;
    memcpy(payload.title, title, sizeof(title));
    memcpy(payload.body, body, sizeof(body));
    memcpy((void *)(uintptr_t)OS_LINUX_MEMOBJ_MAP_BASE, &payload,
           sizeof(payload));
    if (syscall(OS_LINUX_SYS_MEMOBJ_UNMAP, (uint64_t)handle,
                OS_LINUX_MEMOBJ_MAP_BASE, 0) != 0 ||
        syscall(OS_LINUX_SYS_CAP_REVOKE, (uint64_t)handle,
                OS_LINUX_CAP_WRITE) != 0) {
        (void)syscall(OS_LINUX_SYS_CAP_REVOKE, (uint64_t)handle,
                      OS_LINUX_CAP_READ | OS_LINUX_CAP_WRITE |
                          OS_LINUX_CAP_GRANT);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "NOTIFICATION BUFFER FINALIZE FAILED");
        return -1;
    }
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = OS_DESKTOP_OP_POST_NOTIFICATION;
    request.cap_handle = (int32_t)handle;
    request.cap_rights = OS_LINUX_CAP_READ | OS_LINUX_CAP_GRANT;
    request.cap_flags = OS_LINUX_IPC_CAP_PRESENT | OS_LINUX_IPC_CAP_MOVE;
    /* App Manager installs this shared endpoint with CAP_WRITE only. */
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL_WRITE,
                      (uint64_t)app->notification_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags != 0 || request.cap_handle >= 0 ||
        request.cap_rights != 0 || request.reserved != 0 ||
        request.data[0] != OS_DESKTOP_STATUS_OK) {
        (void)syscall(OS_LINUX_SYS_CAP_REVOKE, (uint64_t)handle,
                      OS_LINUX_CAP_READ | OS_LINUX_CAP_GRANT);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 request.data[0] == OS_DESKTOP_STATUS_NOT_AUTHORIZED
                    ? "GRANT IN SETTINGS, THEN RELAUNCH"
                    : "NOTIFICATION POST FAILED");
        return -1;
    }
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             "NOTIFICATION POSTED (%llu)",
             (unsigned long long)request.data[1]);
    return 0;
}

static int welcome_settings_app_id_valid(const char *text) {
    if (!text) return 0;
    size_t length = strnlen(text, 129U);
    if (length < 3U || length > 128U) return 0;
    size_t label_length = 0;
    uint32_t labels = 0;
    char previous = '.';
    for (size_t i = 0; i <= length; ++i) {
        char ch = i == length ? '.' : text[i];
        if (ch == '.') {
            if (!label_length || label_length > 63U || previous == '-')
                return 0;
            ++labels;
            label_length = 0;
            previous = '.';
        } else {
            if (!((ch >= 'a' && ch <= 'z') ||
                  (ch >= '0' && ch <= '9') || ch == '-') ||
                (!label_length && ch == '-'))
                return 0;
            ++label_length;
            previous = ch;
        }
    }
    return labels >= 2U;
}

static int welcome_settings_display_name_valid(const char *text) {
    if (!text) return 0;
    size_t length = strnlen(text, 129U);
    if (!length || length > 128U) return 0;
    for (size_t i = 0; i < length; ++i)
        if ((unsigned char)text[i] < 0x20U ||
            (unsigned char)text[i] > 0x7eU)
            return 0;
    return 1;
}

static int welcome_settings_fixed_field_valid(const char *text,
                                             size_t capacity) {
    if (!text || !capacity) return 0;
    const char *terminator = memchr(text, '\0', capacity);
    if (!terminator) return 0;
    size_t length = (size_t)(terminator - text);
    if (!length) return 0;
    for (size_t i = length + 1U; i < capacity; ++i)
        if (text[i] != '\0') return 0;
    return 1;
}

static uint64_t welcome_settings_installed_entry_id(const char *application_id) {
    return application_id ? os_app_manager_installed_entry_id(
        application_id, strlen(application_id)) : 0U;
}

static int welcome_settings_app_manager_rpc(welcome_app_t *app,
                                           ipc_msg_t *request) {
    if (!app || !request || !app->settings_mode ||
        app->app_manager_endpoint_handle < 0)
        return -1;
    request->label = OS_APP_MANAGER_REQUEST_LABEL;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->app_manager_endpoint_handle,
                      (uintptr_t)request);
    if (rc != 0 || request->label != OS_APP_MANAGER_REPLY_LABEL ||
        request->cap_flags != 0 || request->cap_handle >= 0 ||
        request->cap_rights != 0 || request->reserved != 0)
        return -1;
    return 0;
}

static int welcome_settings_query_installed(welcome_app_t *app,
                                            uint64_t entry_id,
                                            uint64_t *size_out) {
    if (!app || !entry_id || !size_out) return -1;
    *size_out = 0;
    ipc_msg_t request = {0};
    request.data[0] = OS_APP_MANAGER_OP_QUERY_INSTALLED;
    request.data[1] = entry_id;
    request.cap_handle = -1;
    if (welcome_settings_app_manager_rpc(app, &request) != 0) return -1;
    if (request.data[0] == OS_APP_MANAGER_STATUS_NOT_FOUND) return 0;
    if (request.data[0] != OS_APP_MANAGER_STATUS_OK ||
        request.data[1] != entry_id || !request.data[2])
        return -1;
    *size_out = request.data[2];
    return 1;
}

static void welcome_settings_installed_refresh(welcome_app_t *app) {
    if (!app || !app->settings_mode) return;
    char selected_id[129] = {0};
    if (app->installed_selected < app->installed_app_count)
        snprintf(selected_id, sizeof(selected_id), "%s",
                 app->installed_application_ids[app->installed_selected]);
    app->installed_app_count = 0;
    app->installed_selected = 0;
    DIR *directory = opendir("/data/system/apps");
    if (!directory) return;
    struct dirent *item;
    while ((item = readdir(directory)) != NULL &&
           app->installed_app_count < SETTINGS_INSTALLED_APP_LIMIT) {
        if (!welcome_settings_app_id_valid(item->d_name)) continue;
        char path[320];
        int length = snprintf(path, sizeof(path), "/data/system/apps/%s",
                              item->d_name);
        if (length <= 0 || (size_t)length >= sizeof(path)) continue;
        struct stat info;
        if (stat(path, &info) != 0 || !S_ISDIR(info.st_mode)) continue;
        uint64_t entry_id =
            welcome_settings_installed_entry_id(item->d_name);
        uint64_t elf_size = 0;
        int installed = welcome_settings_query_installed(
            app, entry_id, &elf_size);
        if (installed != 1) continue;
        uint32_t index = app->installed_app_count++;
        snprintf(app->installed_application_ids[index],
                 sizeof(app->installed_application_ids[index]), "%s",
                 item->d_name);
        app->installed_entry_ids[index] = entry_id;
        if (selected_id[0] && strcmp(selected_id, item->d_name) == 0)
            app->installed_selected = index;
    }
    closedir(directory);
}

static void welcome_settings_sideload_refresh(welcome_app_t *app) {
    if (!app || !app->settings_mode) return;
    app->sideload_ready = 0;
    app->sideload_installed = 0;
    app->sideload_confirm_pending = 0;
    app->sideload_entry_id = 0;
    app->sideload_elf_size = 0;
    memset(app->sideload_elf_sha256, 0,
           sizeof(app->sideload_elf_sha256));
    memset(app->sideload_application_id, 0,
           sizeof(app->sideload_application_id));
    memset(app->sideload_display_name, 0,
           sizeof(app->sideload_display_name));
    int fd = open(SETTINGS_SIDELOAD_PATH, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "NO CAPSULE AT /DATA/SYSTEM/SIDELOAD.OSBIN");
        return;
    }
    struct stat info;
    os_app_manager_sideload_v1_t header;
    int failed = fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) ||
        info.st_size < (off_t)sizeof(header) ||
        (uint64_t)info.st_size > sizeof(header) +
            OS_APP_MANAGER_INSTALL_MAX_ELF_BYTES;
    ssize_t received = failed ? -1 : read(fd, &header, sizeof(header));
    if (received != (ssize_t)sizeof(header)) failed = 1;
    if (close(fd) != 0) failed = 1;
    if (!failed && (header.magic != OS_APP_MANAGER_SIDELOAD_MAGIC ||
        header.version != 1U || header.header_size != sizeof(header) ||
        header.total_size != (uint64_t)info.st_size ||
        header.elf_size == 0 ||
        header.elf_size > OS_APP_MANAGER_INSTALL_MAX_ELF_BYTES ||
        header.total_size != sizeof(header) + header.elf_size ||
        !welcome_settings_fixed_field_valid(header.application_id,
                                            sizeof(header.application_id)) ||
        !welcome_settings_fixed_field_valid(header.display_name,
                                            sizeof(header.display_name)) ||
        !welcome_settings_app_id_valid(header.application_id) ||
        !welcome_settings_display_name_valid(header.display_name)))
        failed = 1;
    if (failed) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "SIDELOAD CAPSULE INVALID");
        return;
    }
    snprintf(app->sideload_application_id,
             sizeof(app->sideload_application_id), "%s",
             header.application_id);
    snprintf(app->sideload_display_name,
             sizeof(app->sideload_display_name), "%s",
             header.display_name);
    app->sideload_elf_size = header.elf_size;
    memcpy(app->sideload_elf_sha256, header.elf_sha256,
           sizeof(app->sideload_elf_sha256));
    app->sideload_entry_id = welcome_settings_installed_entry_id(
        app->sideload_application_id);
    uint64_t installed_size = 0;
    int installed = welcome_settings_query_installed(
        app, app->sideload_entry_id, &installed_size);
    if (installed < 0) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "APP MANAGER QUERY FAILED");
        return;
    }
    app->sideload_installed = installed == 1;
    app->sideload_ready = 1;
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             "PUBLISHER NOT VERIFIED; NO EXTRA APP CAPS");
}

static int welcome_settings_sideload_call(welcome_app_t *app) {
    if (!app || !app->sideload_ready ||
        app->app_manager_endpoint_handle < 0 ||
        app->app_install_broker_handle < 0)
        return -1;
    int fd = open(SETTINGS_SIDELOAD_PATH, O_RDONLY | O_CLOEXEC);
    if (fd < 0) goto failed;
    struct stat info;
    if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) ||
        info.st_size != (off_t)(sizeof(os_app_manager_sideload_v1_t) +
                                app->sideload_elf_size) ||
        (uint64_t)info.st_size > sizeof(os_app_manager_sideload_v1_t) +
            OS_APP_MANAGER_INSTALL_MAX_ELF_BYTES) {
        close(fd);
        goto failed;
    }
    uint64_t payload_bytes = (uint64_t)info.st_size;
    os_app_manager_sideload_v1_t header;
    ssize_t header_read = read(fd, &header, sizeof(header));
    if (header_read != (ssize_t)sizeof(header) ||
        header.magic != OS_APP_MANAGER_SIDELOAD_MAGIC ||
        header.version != 1U || header.header_size != sizeof(header) ||
        header.total_size != payload_bytes ||
        header.elf_size != app->sideload_elf_size ||
        !welcome_settings_fixed_field_valid(header.application_id,
                                             sizeof(header.application_id)) ||
        !welcome_settings_fixed_field_valid(header.display_name,
                                             sizeof(header.display_name)) ||
        strcmp(header.application_id, app->sideload_application_id) != 0 ||
        strcmp(header.display_name, app->sideload_display_name) != 0 ||
        memcmp(header.elf_sha256, app->sideload_elf_sha256,
               sizeof(app->sideload_elf_sha256)) != 0 ||
        lseek(fd, 0, SEEK_SET) != 0) {
        close(fd);
        goto failed;
    }
    uint64_t pages = payload_bytes / 4096U +
                     (payload_bytes % 4096U != 0U);
    if (!pages || pages > OS_APP_MANAGER_INSTALL_MAX_PAGES) {
        close(fd);
        goto failed;
    }
    long raw_handle = syscall(OS_LINUX_SYS_MEMOBJ_CREATE,
                              (uint64_t)app->app_install_broker_handle,
                              pages);
    int cap_handle = raw_handle >= 0 &&
                     raw_handle < OS_LINUX_CAP_HANDLE_LIMIT
        ? (int)raw_handle : -1;
    if (cap_handle < 0) {
        close(fd);
        goto failed;
    }
    if (syscall(OS_LINUX_SYS_MEMOBJ_MAP, (uint64_t)cap_handle,
                OS_LINUX_MEMOBJ_MAP_BASE,
                OS_LINUX_MEMOBJ_MAP_WRITE) != 0) {
        close(fd);
        (void)syscall(OS_LINUX_SYS_CAP_REVOKE, (uint64_t)cap_handle,
                      OS_LINUX_CAP_READ | OS_LINUX_CAP_WRITE |
                          OS_LINUX_CAP_GRANT);
        goto failed;
    }
    uint64_t offset = 0;
    int failed_read = 0;
    while (offset < payload_bytes) {
        ssize_t amount = read(
            fd, (uint8_t *)(uintptr_t)OS_LINUX_MEMOBJ_MAP_BASE + offset,
            (size_t)(payload_bytes - offset));
        if (amount < 0 && errno == EINTR) continue;
        if (amount <= 0) {
            failed_read = 1;
            break;
        }
        offset += (uint64_t)amount;
    }
    uint8_t trailing = 0;
    ssize_t trailing_count = 0;
    if (!failed_read) {
        do {
            trailing_count = read(fd, &trailing, sizeof(trailing));
        } while (trailing_count < 0 && errno == EINTR);
        if (trailing_count != 0) failed_read = 1;
    }
    if (close(fd) != 0) failed_read = 1;
    if (syscall(OS_LINUX_SYS_MEMOBJ_UNMAP, (uint64_t)cap_handle,
                OS_LINUX_MEMOBJ_MAP_BASE, 0) != 0)
        failed_read = 1;
    if (!failed_read && syscall(OS_LINUX_SYS_CAP_REVOKE,
            (uint64_t)cap_handle, OS_LINUX_CAP_WRITE) != 0)
        failed_read = 1;
    if (failed_read) {
        (void)syscall(OS_LINUX_SYS_CAP_REVOKE, (uint64_t)cap_handle,
                      OS_LINUX_CAP_READ | OS_LINUX_CAP_WRITE |
                          OS_LINUX_CAP_GRANT);
        goto failed;
    }
    ipc_msg_t request = {0};
    request.data[0] = OS_APP_MANAGER_OP_INSTALL_PACKAGE;
    request.data[1] = payload_bytes;
    request.data[2] = OS_APP_MANAGER_INSTALL_USER_CONFIRMED;
    request.cap_handle = cap_handle;
    request.cap_rights = OS_LINUX_CAP_READ | OS_LINUX_CAP_GRANT;
    request.cap_flags = OS_LINUX_IPC_CAP_PRESENT | OS_LINUX_IPC_CAP_MOVE;
    if (welcome_settings_app_manager_rpc(app, &request) != 0) {
        /* A failed call can occur before the MOVE is consumed. If the local
         * handle still exists, drop every right so retries do not leak it. */
        (void)syscall(OS_LINUX_SYS_CAP_REVOKE, (uint64_t)cap_handle,
                      OS_LINUX_CAP_READ | OS_LINUX_CAP_WRITE |
                          OS_LINUX_CAP_GRANT);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "APP MANAGER INSTALL RPC FAILED");
        return -1;
    }
    if (request.data[0] != OS_APP_MANAGER_STATUS_OK ||
        request.data[1] != app->sideload_entry_id) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "SIDELOAD REJECTED OR STORAGE UNAVAILABLE");
        return -1;
    }
    app->sideload_installed = 1;
    app->sideload_confirm_pending = 0;
    welcome_settings_installed_refresh(app);
    printf("Settings: installed %s\n", app->sideload_application_id);
    fflush(stdout);
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             "INSTALLED; PUBLISHER UNVERIFIED; NO EXTRA CAPS");
    return 0;

failed:
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             "SIDELOAD FILE OR MEMORY PREP FAILED");
    return -1;
}

static int welcome_settings_sideload_launch(welcome_app_t *app) {
    if (!app || !app->installed_app_count ||
        app->installed_selected >= app->installed_app_count)
        return -1;
    ipc_msg_t request = {0};
    request.data[0] = OS_APP_MANAGER_OP_LAUNCH;
    request.data[1] = app->installed_entry_ids[app->installed_selected];
    request.cap_handle = -1;
    if (welcome_settings_app_manager_rpc(app, &request) != 0 ||
        request.data[0] != OS_APP_MANAGER_STATUS_OK) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "INSTALLED APP LAUNCH FAILED");
        return -1;
    }
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             "STARTED SIDELOAD INSTANCE %llu",
             (unsigned long long)request.data[1]);
    return 0;
}

static int welcome_settings_sideload_uninstall(welcome_app_t *app) {
    if (!app || !app->installed_app_count ||
        app->installed_selected >= app->installed_app_count)
        return -1;
    uint64_t entry_id = app->installed_entry_ids[app->installed_selected];
    ipc_msg_t request = {0};
    request.data[0] = OS_APP_MANAGER_OP_UNINSTALL_PACKAGE;
    request.data[1] = entry_id;
    request.cap_handle = -1;
    if (welcome_settings_app_manager_rpc(app, &request) != 0 ||
        request.data[0] != OS_APP_MANAGER_STATUS_OK) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "REMOVE REJECTED OR INSTANCE STILL ACTIVE");
        return -1;
    }
    app->installed_remove_pending = 0;
    welcome_settings_installed_refresh(app);
    printf("Settings: removed installed entry %llu\n", (unsigned long long)entry_id);
    fflush(stdout);
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             "APPLICATION REMOVED");
    return 0;
}

static void welcome_settings_sideload_install_action(welcome_app_t *app) {
    if (!app || !app->sideload_ready) {
        if (app)
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "NO VALID CAPSULE AT STAGING PATH");
        return;
    }
    /* Reinstalling the same application ID is an in-place upgrade: the
     * App Manager validates the new image, stops old instances and swaps the
     * directories with rollback, so the review/confirm step is still required. */
    if (!app->sideload_confirm_pending) {
        app->sideload_confirm_pending = 1;
        app->installed_remove_pending = 0;
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "REVIEW HASH THEN CONFIRM INSTALL");
        return;
    }
    (void)welcome_settings_sideload_call(app);
}

static void welcome_settings_sideload_remove_action(welcome_app_t *app) {
    if (!app || !app->installed_app_count ||
        app->installed_selected >= app->installed_app_count) {
        if (app)
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "NO INSTALLED APP SELECTED");
        return;
    }
    app->sideload_confirm_pending = 0;
    if (!app->installed_remove_pending) {
        app->installed_remove_pending = 1;
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "CLICK REMOVE AGAIN TO CONFIRM");
        return;
    }
    (void)welcome_settings_sideload_uninstall(app);
}

static int welcome_settings_catalog_refresh(welcome_app_t *app) {
    if (!app || !app->settings_mode || app->desktop_endpoint_handle < 0) {
        if (app) snprintf(app->desktop_status, sizeof(app->desktop_status),
                          "DESKTOP CATALOG OFFLINE");
        return -1;
    }
    app->settings_catalog_generation = 0;
    app->settings_app_count = 0;
    memset(app->settings_app_capabilities, 0,
           sizeof(app->settings_app_capabilities));
    memset(app->settings_app_network_granted, 0,
           sizeof(app->settings_app_network_granted));
    memset(app->settings_app_network_declared, 0,
           sizeof(app->settings_app_network_declared));

    ipc_msg_t catalog = {0};
    catalog.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    catalog.data[0] = OS_DESKTOP_OP_GET_APP_CATALOG;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&catalog);
    if (rc != 0 || catalog.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        catalog.data[0] != OS_DESKTOP_STATUS_OK ||
        catalog.cap_flags != OS_LINUX_IPC_CAP_PRESENT ||
        catalog.cap_handle < 0 ||
        catalog.cap_rights != (OS_LINUX_CAP_READ | OS_LINUX_CAP_GRANT)) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "APP CATALOG UNAVAILABLE");
        return -1;
    }

    int snapshot_handle = catalog.cap_handle;
    if (!welcome_snapshot_drop_grant(snapshot_handle)) {
        (void)syscall(OS_LINUX_SYS_CAP_REVOKE,
                      (uint64_t)snapshot_handle,
                      OS_LINUX_CAP_READ | OS_LINUX_CAP_GRANT);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "CATALOG AUTHORITY FAILED");
        return -1;
    }
    if (syscall(OS_LINUX_SYS_MEMOBJ_MAP, (uint64_t)snapshot_handle,
                OS_LINUX_MEMOBJ_MAP_BASE, 0) != 0) {
        (void)syscall(OS_LINUX_SYS_CAP_REVOKE,
                      (uint64_t)snapshot_handle, OS_LINUX_CAP_READ);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "CATALOG MAP FAILED");
        return -1;
    }

    const uint8_t *bytes = (const uint8_t *)(uintptr_t)
        OS_LINUX_MEMOBJ_MAP_BASE;
    const os_desktop_snapshot_header_v2_t *header =
        (const os_desktop_snapshot_header_v2_t *)(const void *)bytes;
    uint32_t capabilities[OS_BUILTIN_APP_COUNT] = {0};
    int valid = welcome_app_catalog_snapshot_valid(bytes, header) &&
        catalog.data[1] == header->generation &&
        catalog.data[2] == header->record_count &&
        welcome_app_directory_store(app, bytes, header) == 0;
    for (uint32_t i = 0; valid && i < OS_BUILTIN_APP_COUNT; ++i) {
        const os_desktop_app_record_v2_t *record =
            (const os_desktop_app_record_v2_t *)(const void *)(
                bytes + header->records_offset +
                i * sizeof(os_desktop_app_record_v2_t));
        capabilities[i] = record->flags;
    }
    (void)syscall(OS_LINUX_SYS_MEMOBJ_UNMAP,
                  (uint64_t)snapshot_handle, OS_LINUX_MEMOBJ_MAP_BASE, 0);
    (void)syscall(OS_LINUX_SYS_CAP_REVOKE,
                  (uint64_t)snapshot_handle, OS_LINUX_CAP_READ);
    if (!valid) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "APP CATALOG INVALID");
        return -1;
    }

    memcpy(app->settings_app_capabilities, capabilities,
           sizeof(capabilities));
    app->settings_catalog_generation = OS_APP_CATALOG_GENERATION_V1;
    app->settings_app_count = OS_BUILTIN_APP_COUNT;
    for (uint32_t i = 0; i < app->settings_app_count; ++i)
        (void)welcome_settings_permission_query(
            app, i, &app->settings_app_network_granted[i],
            &app->settings_app_network_declared[i]);
    if (app->selected_app_index >= app->settings_app_count)
        app->selected_app_index = 0;
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             "APP POLICY LOADED");
    return 0;
}

static int welcome_settings_last_app_refresh(welcome_app_t *app) {
    if (!app || !app->settings_mode || app->desktop_endpoint_handle < 0) {
        if (app)
            snprintf(app->settings_last_app_summary,
                     sizeof(app->settings_last_app_summary),
                     "APP STATUS OFFLINE");
        return -1;
    }
    ipc_msg_t status = {0};
    status.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    status.data[0] = OS_DESKTOP_OP_GET_LAST_APP_STATUS;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&status);
    if (rc != 0 || status.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        status.cap_flags != 0 || status.cap_handle >= 0) {
        snprintf(app->settings_last_app_summary,
                 sizeof(app->settings_last_app_summary),
                 "APP STATUS UNAVAILABLE");
        return -1;
    }
    if (status.data[0] == OS_DESKTOP_STATUS_NOT_FOUND) {
        snprintf(app->settings_last_app_summary,
                 sizeof(app->settings_last_app_summary), "NO RECENT APP");
        return 0;
    }
    if (status.data[0] == OS_DESKTOP_STATUS_EXPIRED) {
        snprintf(app->settings_last_app_summary,
                 sizeof(app->settings_last_app_summary),
                 "APP STATUS EXPIRED");
        return -1;
    }
    if (status.data[0] != OS_DESKTOP_STATUS_OK) {
        snprintf(app->settings_last_app_summary,
                 sizeof(app->settings_last_app_summary),
                 "APP STATUS UNAVAILABLE");
        return -1;
    }
    uint32_t app_index = OS_DESKTOP_LAST_APP_STATUS_INDEX(status.data[1]);
    uint32_t manager_status =
        OS_DESKTOP_LAST_APP_STATUS_MANAGER_STATUS(status.data[1]);
    if (app_index >= app->app_directory_count ||
        (manager_status != OS_APP_MANAGER_STATUS_RUNNING &&
         manager_status != OS_APP_MANAGER_STATUS_OK &&
         manager_status != OS_APP_MANAGER_STATUS_EXITED)) {
        snprintf(app->settings_last_app_summary,
                 sizeof(app->settings_last_app_summary),
                 "APP STATUS INVALID");
        return -1;
    }
    const char *display_name = app_index < OS_BUILTIN_APP_COUNT
        ? g_builtin_apps[app_index].display_name
        : app->app_directory_names[app_index];
    if (manager_status == OS_APP_MANAGER_STATUS_RUNNING) {
        snprintf(app->settings_last_app_summary,
                 sizeof(app->settings_last_app_summary),
                 "LAST %.14s: RUNNING", display_name);
    } else if (manager_status == OS_APP_MANAGER_STATUS_OK) {
        snprintf(app->settings_last_app_summary,
                 sizeof(app->settings_last_app_summary),
                 "LAST %.10s: EXIT %d", display_name,
                 (int)(int32_t)status.data[2]);
    } else {
        snprintf(app->settings_last_app_summary,
                 sizeof(app->settings_last_app_summary),
                 "LAST %.14s: EXITED", display_name);
    }
    return 0;
}

static int welcome_session_launch(welcome_app_t *app,
                                  uint32_t selected_index) {
    if (!app || app->desktop_endpoint_handle < 0) return -1;
    ipc_msg_t catalog = {0};
    catalog.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    catalog.data[0] = OS_DESKTOP_OP_GET_APP_CATALOG;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&catalog);
    if (rc != 0 || catalog.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        catalog.data[0] != OS_DESKTOP_STATUS_OK ||
        catalog.cap_flags != OS_LINUX_IPC_CAP_PRESENT ||
        catalog.cap_handle < 0 ||
        catalog.cap_rights != (OS_LINUX_CAP_READ | OS_LINUX_CAP_GRANT)) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "CATALOG UNAVAILABLE");
        return -1;
    }

    int snapshot_handle = catalog.cap_handle;
    if (!welcome_snapshot_drop_grant(snapshot_handle)) {
        (void)syscall(OS_LINUX_SYS_CAP_REVOKE,
                      (uint64_t)snapshot_handle,
                      OS_LINUX_CAP_READ | OS_LINUX_CAP_GRANT);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "CATALOG AUTHORITY FAILED");
        return -1;
    }
    if (syscall(OS_LINUX_SYS_MEMOBJ_MAP, (uint64_t)snapshot_handle,
                OS_LINUX_MEMOBJ_MAP_BASE, 0) != 0) {
        (void)syscall(OS_LINUX_SYS_CAP_REVOKE,
                      (uint64_t)snapshot_handle, OS_LINUX_CAP_READ);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "CATALOG MAP FAILED");
        return -1;
    }

    const uint8_t *bytes = (const uint8_t *)(uintptr_t)
        OS_LINUX_MEMOBJ_MAP_BASE;
    const os_desktop_snapshot_header_v2_t *header =
        (const os_desktop_snapshot_header_v2_t *)(const void *)bytes;
    uint64_t generation = 0;
    uint64_t entry_id = 0;
    uint32_t entry_index = selected_index;
    int valid = welcome_app_catalog_snapshot_valid(bytes, header) &&
        selected_index < header->record_count &&
        catalog.data[1] == header->generation &&
        catalog.data[2] == header->record_count;
    if (valid) {
        generation = header->generation;
        const os_desktop_app_record_v2_t *records =
            (const os_desktop_app_record_v2_t *)(const void *)(
                bytes + header->records_offset);
        entry_id = records[selected_index].entry_id;
        (void)welcome_app_directory_store(app, bytes, header);
    }
    (void)syscall(OS_LINUX_SYS_MEMOBJ_UNMAP,
                  (uint64_t)snapshot_handle, OS_LINUX_MEMOBJ_MAP_BASE, 0);
    (void)syscall(OS_LINUX_SYS_CAP_REVOKE,
                  (uint64_t)snapshot_handle, OS_LINUX_CAP_READ);
    if (!valid || !generation || !entry_id) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 valid ? "APP NOT INSTALLED" : "CATALOG INVALID");
        return -1;
    }

    ipc_msg_t launch = {0};
    launch.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    launch.data[0] = OS_DESKTOP_OP_LAUNCH_APP;
    launch.data[1] = generation;
    launch.data[2] = entry_index;
    rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                 (uint64_t)app->desktop_endpoint_handle,
                 (uintptr_t)&launch);
    if (rc != 0 || launch.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        launch.data[0] != OS_DESKTOP_STATUS_OK || launch.cap_flags != 0 ||
        launch.cap_handle >= 0 || !launch.data[1]) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 launch.data[0] == OS_DESKTOP_STATUS_STALE_SNAPSHOT
                     ? "APP LIST CHANGED" : "LAUNCH FAILED");
        return -1;
    }
    snprintf(app->desktop_status, sizeof(app->desktop_status), "APP STARTED");
    printf("Desktop Session: launched application instance %llu\n",
           (unsigned long long)launch.data[1]);
    fflush(stdout);
    return 0;
}

static int welcome_session_open_sample_text(welcome_app_t *app) {
    if (!app || app->desktop_endpoint_handle < 0) return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = OS_DESKTOP_OP_OPEN_SAMPLE_TEXT;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.data[0] != OS_DESKTOP_STATUS_OK || request.cap_flags != 0 ||
        request.cap_handle >= 0 || request.cap_rights != 0 ||
        request.reserved != 0 || !request.data[1]) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "OPEN TEXT FAILED");
        return -1;
    }
    snprintf(app->desktop_status, sizeof(app->desktop_status), "TEXT OPENED");
    printf("Desktop Session: opened built-in text via declared handler\n");
    fflush(stdout);
    return 0;
}

static int welcome_range_inside(uint32_t offset, uint32_t length,
                                uint32_t total_size) {
    return offset <= total_size && length <= total_size - offset;
}

/* action: 0 only refresh, 1 activate the first inactive window, 2 request its
 * orderly close through the compositor's xdg_toplevel interface. */
static int welcome_session_refresh(welcome_app_t *app, int action) {
    if (!app || app->desktop_endpoint_handle < 0) {
        if (app) snprintf(app->desktop_status, sizeof(app->desktop_status),
                          "SESSION OFFLINE");
        return -1;
    }
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = OS_DESKTOP_OP_GET_WINDOW_CATALOG;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.data[0] != OS_DESKTOP_STATUS_OK ||
        request.cap_flags != OS_LINUX_IPC_CAP_PRESENT ||
        request.cap_handle < 0 ||
        request.cap_rights != (OS_LINUX_CAP_READ | OS_LINUX_CAP_GRANT)) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "CATALOG UNAVAILABLE");
        return -1;
    }

    int snapshot_handle = request.cap_handle;
    if (!welcome_snapshot_drop_grant(snapshot_handle)) {
        (void)syscall(OS_LINUX_SYS_CAP_REVOKE,
                      (uint64_t)snapshot_handle,
                      OS_LINUX_CAP_READ | OS_LINUX_CAP_GRANT);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "CATALOG AUTHORITY FAILED");
        return -1;
    }
    int mapped = syscall(OS_LINUX_SYS_MEMOBJ_MAP,
                         (uint64_t)snapshot_handle,
                         OS_LINUX_MEMOBJ_MAP_BASE, 0) == 0;
    uint64_t generation = 0;
    uint64_t target_window = 0;
    uint32_t window_count = 0;
    uint32_t target_workspace = 0;
    char target_title[sizeof(app->desktop_target_title)] = {0};
    int valid = 0;
    if (mapped) {
        const uint8_t *snapshot =
            (const uint8_t *)(uintptr_t)OS_LINUX_MEMOBJ_MAP_BASE;
        const os_desktop_snapshot_header_v2_t *header =
            (const os_desktop_snapshot_header_v2_t *)(const void *)snapshot;
        valid = header->magic == OS_DESKTOP_SNAPSHOT_MAGIC &&
            header->version == OS_DESKTOP_SESSION_PROTOCOL_V2 &&
            header->kind == OS_DESKTOP_SNAPSHOT_WINDOWS &&
            header->header_size == sizeof(*header) &&
            header->record_size == sizeof(os_desktop_window_record_v1_t) &&
            header->total_size >= sizeof(*header) &&
            header->total_size <= 4096U &&
            header->records_offset >= sizeof(*header) &&
            header->records_offset <= header->total_size &&
            header->record_count <= (header->total_size -
                header->records_offset) /
                sizeof(os_desktop_window_record_v1_t) &&
            welcome_range_inside(header->strings_offset,
                header->strings_size, header->total_size);
        if (valid) {
            generation = header->generation;
            window_count = header->record_count;
            const os_desktop_window_record_v1_t *records =
                (const os_desktop_window_record_v1_t *)(const void *)(
                    snapshot + header->records_offset);
            uint32_t target_count = 0;
            for (uint32_t i = 0; i < header->record_count; ++i) {
                uint32_t title_end = header->strings_offset +
                                     header->strings_size;
                if (records[i].title_offset < header->strings_offset ||
                    records[i].title_offset > title_end ||
                    records[i].title_length >
                        title_end - records[i].title_offset) {
                    valid = 0;
                    break;
                }
                if (records[i].window_id &&
                    !(records[i].state_flags & OS_DESKTOP_WINDOW_ACTIVE)) {
                    if (target_count == app->desktop_selection_index) {
                        target_window = records[i].window_id;
                        target_workspace =
                            (records[i].state_flags &
                             OS_DESKTOP_WINDOW_WORKSPACE_MASK) >>
                            OS_DESKTOP_WINDOW_WORKSPACE_SHIFT;
                        size_t copy_length = records[i].title_length;
                        if (copy_length >= sizeof(target_title))
                            copy_length = sizeof(target_title) - 1U;
                        memcpy(target_title,
                               snapshot + records[i].title_offset,
                               copy_length);
                        target_title[copy_length] = '\0';
                    }
                    ++target_count;
                }
            }
            if (valid && target_count &&
                app->desktop_selection_index >= target_count) {
                app->desktop_selection_index = 0;
                target_window = 0;
                memset(target_title, 0, sizeof(target_title));
                for (uint32_t i = 0; i < header->record_count; ++i) {
                    if (!records[i].window_id ||
                        (records[i].state_flags & OS_DESKTOP_WINDOW_ACTIVE))
                        continue;
                    target_window = records[i].window_id;
                    target_workspace =
                        (records[i].state_flags &
                         OS_DESKTOP_WINDOW_WORKSPACE_MASK) >>
                        OS_DESKTOP_WINDOW_WORKSPACE_SHIFT;
                    size_t copy_length = records[i].title_length;
                    if (copy_length >= sizeof(target_title))
                        copy_length = sizeof(target_title) - 1U;
                    memcpy(target_title, snapshot + records[i].title_offset,
                           copy_length);
                    target_title[copy_length] = '\0';
                    break;
                }
            }
            app->desktop_target_count = target_count;
        }
        if (syscall(OS_LINUX_SYS_MEMOBJ_UNMAP,
                    (uint64_t)snapshot_handle,
                    OS_LINUX_MEMOBJ_MAP_BASE, 0) != 0)
            valid = 0;
    }
    if (syscall(OS_LINUX_SYS_CAP_REVOKE, (uint64_t)snapshot_handle,
                OS_LINUX_CAP_READ) != 0)
        valid = 0;
    if (!valid) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "BAD WINDOW CATALOG");
        return -1;
    }

    app->desktop_generation = generation;
    app->desktop_target_generation = generation;
    app->desktop_target_window = target_window;
    app->desktop_target_workspace = target_workspace;
    app->desktop_window_count = window_count;
    memcpy(app->desktop_target_title, target_title, sizeof(target_title));
    if (app->settings_mode && target_window) {
        printf("Settings Desktop: selected window %llu workspace %u\n",
               (unsigned long long)target_window,
               target_workspace + 1U);
        fflush(stdout);
    }
    if (!target_window) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 window_count > 1U ? "NO INACTIVE WINDOW" : "ONLY ONE WINDOW");
        return 0;
    }
    if (!action) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "FOCUS: %.31s", target_title);
        return 0;
    }

    request = (ipc_msg_t){0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = action == 2 ? OS_DESKTOP_OP_CLOSE_WINDOW
                                  : OS_DESKTOP_OP_ACTIVATE_WINDOW;
    request.data[1] = generation;
    request.data[2] = target_window;
    rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                 (uint64_t)app->desktop_endpoint_handle,
                 (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.data[0] != OS_DESKTOP_STATUS_OK) {
        snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
                 request.data[0] == OS_DESKTOP_STATUS_STALE_SNAPSHOT
                     ? "WINDOW LIST CHANGED"
                     : action == 2 ? "CLOSE FAILED" : "FOCUS FAILED");
        app->desktop_target_window = 0;
        return -1;
    }
    snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
             action == 2 ? "CLOSE SENT" : "FOCUS SENT");
    if (action == 2) app->desktop_target_window = 0;
    printf("Desktop Session: %s window %llu (%s)\n",
           action == 2 ? "requested close for" : "activated",
           (unsigned long long)target_window, target_title);
    fflush(stdout);
    return 0;
}

static void welcome_terminal_append(welcome_app_t *app, const char *line) {
    if (!app || !app->terminal_mode || !line) return;
    if (app->terminal_line_count == TERMINAL_LINE_LIMIT) {
        memmove(app->terminal_lines[0], app->terminal_lines[1],
                (TERMINAL_LINE_LIMIT - 1U) *
                    sizeof(app->terminal_lines[0]));
        --app->terminal_line_count;
    }
    snprintf(app->terminal_lines[app->terminal_line_count],
             sizeof(app->terminal_lines[0]), "%s", line);
    ++app->terminal_line_count;
    app->terminal_scroll_offset = 0;
}

static void welcome_terminal_execute(welcome_app_t *app) {
    if (!app || !app->terminal_mode) return;
    char command[sizeof(app->typed)];
    while (app->typed_length &&
           (app->typed[app->typed_length - 1U] == '\n' ||
            app->typed[app->typed_length - 1U] == '\r' ||
            app->typed[app->typed_length - 1U] == ' '))
        app->typed[--app->typed_length] = '\0';
    snprintf(command, sizeof(command), "%s", app->typed);
    app->typed_length = 0;
    app->typed[0] = '\0';
    if (!command[0]) return;

    char echoed[TERMINAL_LINE_LENGTH];
    snprintf(echoed, sizeof(echoed), "os> %.58s", command);
    welcome_terminal_append(app, echoed);
    if (strcmp(command, "help") == 0) {
        welcome_terminal_append(app, "help  apps  launch <number>");
        welcome_terminal_append(app, "windows  focus  close  time");
        welcome_terminal_append(app, "clear  echo <text>  exit");
        welcome_terminal_append(app, "App/window actions use Desktop Session.");
    } else if (strcmp(command, "apps") == 0) {
        char line[TERMINAL_LINE_LENGTH];
        welcome_terminal_append(app, "Desktop application directory:");
        uint32_t app_count = app->app_directory_count
            ? app->app_directory_count : (uint32_t)OS_BUILTIN_APP_COUNT;
        for (uint32_t i = 0; i < app_count; ++i) {
            snprintf(line, sizeof(line), "%u  %.54s", i + 1U,
                     app->app_directory_count
                         ? app->app_directory_names[i]
                         : g_builtin_apps[i].display_name);
            welcome_terminal_append(app, line);
        }
    } else if (strncmp(command, "launch ", 7U) == 0) {
        char *end = NULL;
        unsigned long number = strtoul(command + 7U, &end, 10);
        if (end == command + 7U || !end || *end || number == 0 ||
            number > (app->app_directory_count
                ? app->app_directory_count : OS_BUILTIN_APP_COUNT)) {
            welcome_terminal_append(app, "usage: launch <app number>");
        } else if (welcome_session_launch(app, (uint32_t)number - 1U) == 0) {
            char line[TERMINAL_LINE_LENGTH];
            snprintf(line, sizeof(line), "Started: %.52s",
                     app->app_directory_count
                         ? app->app_directory_names[number - 1U]
                         : g_builtin_apps[number - 1U].display_name);
            welcome_terminal_append(app, line);
        } else {
            welcome_terminal_append(app, app->desktop_status[0]
                ? app->desktop_status : "Launch failed");
        }
    } else if (strcmp(command, "windows") == 0) {
        (void)welcome_session_refresh(app, 0);
        char line[TERMINAL_LINE_LENGTH];
        snprintf(line, sizeof(line), "Visible windows: %u",
                 app->desktop_window_count);
        welcome_terminal_append(app, line);
        if (app->desktop_target_window) {
            snprintf(line, sizeof(line), "Selected: %.53s",
                     app->desktop_target_title);
            welcome_terminal_append(app, line);
        } else {
            welcome_terminal_append(app, app->desktop_status);
        }
    } else if (strcmp(command, "focus") == 0) {
        (void)welcome_session_refresh(app, 1);
        welcome_terminal_append(app, app->desktop_status[0]
            ? app->desktop_status : "Focus request finished");
    } else if (strcmp(command, "close") == 0) {
        (void)welcome_session_refresh(app, 2);
        welcome_terminal_append(app, app->desktop_status[0]
            ? app->desktop_status : "Close request finished");
    } else if (strcmp(command, "time") == 0) {
        struct timespec now;
        struct tm utc;
        char time_text[24];
        (void)welcome_time_format_request(
            app, OS_DESKTOP_OP_GET_TIME_FORMAT, 0);
        const char *time_pattern = app->time_format ==
                OS_DESKTOP_TIME_FORMAT_12_HOUR
            ? "%Y-%m-%d %I:%M:%S %p UTC"
            : "%Y-%m-%d %H:%M:%S UTC";
        if (clock_gettime(CLOCK_REALTIME, &now) == 0 &&
            gmtime_r(&now.tv_sec, &utc) &&
            strftime(time_text, sizeof(time_text), time_pattern, &utc)) {
            welcome_terminal_append(app, time_text);
        } else {
            welcome_terminal_append(app, "System clock unavailable");
        }
    } else if (strncmp(command, "echo ", 5U) == 0) {
        welcome_terminal_append(app, command + 5U);
    } else if (strcmp(command, "clear") == 0) {
        app->terminal_line_count = 0;
        app->terminal_scroll_offset = 0;
    } else if (strcmp(command, "exit") == 0) {
        app->close_requested = 1;
    } else {
        welcome_terminal_append(app,
            "Unknown command; try help (no external shell yet).");
    }
}

/* Ask the dedicated Task Manager metrics service for the App Manager instance
 * list. The endpoint is optional so an older kernel or a launch without the
 * endpoint still shows compositor-visible windows. */
static int welcome_task_manager_process_query(
    welcome_app_t *app, process_metrics_process_t *processes,
    uint32_t *count_out, uint32_t *flags_out, uint32_t *tick_hz_out,
    uint64_t *generation_out) {
    if (!app || !processes || !count_out || !flags_out || !tick_hz_out ||
        !generation_out)
        return -1;
    *count_out = 0;
    *flags_out = 0;
    *tick_hz_out = 0;
    *generation_out = 0;
    if (app->process_metrics_endpoint_handle < 0) return -1;
    ipc_msg_t request = {0};
    request.label = OS_PROCESS_METRICS_REQUEST_LABEL;
    request.data[0] = OS_PROCESS_METRICS_OP_GET_SNAPSHOT;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->process_metrics_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_PROCESS_METRICS_REPLY_LABEL ||
        request.data[0] != OS_PROCESS_METRICS_STATUS_OK ||
        request.cap_flags != OS_LINUX_IPC_CAP_PRESENT ||
        request.cap_handle < 0 ||
        request.cap_rights != (OS_LINUX_CAP_READ | OS_LINUX_CAP_GRANT))
        return -1;
    int snapshot_handle = request.cap_handle;
    if (!welcome_snapshot_drop_grant(snapshot_handle)) {
        (void)syscall(OS_LINUX_SYS_CAP_REVOKE, (uint64_t)snapshot_handle,
                      OS_LINUX_CAP_READ | OS_LINUX_CAP_GRANT);
        return -1;
    }
    int mapped = syscall(OS_LINUX_SYS_MEMOBJ_MAP,
                         (uint64_t)snapshot_handle,
                         OS_LINUX_MEMOBJ_MAP_BASE, 0) == 0;
    int valid = 0;
    if (mapped) {
        const uint8_t *bytes =
            (const uint8_t *)(uintptr_t)OS_LINUX_MEMOBJ_MAP_BASE;
        const os_process_metrics_snapshot_v1_t *header =
            (const os_process_metrics_snapshot_v1_t *)(const void *)bytes;
        valid = process_metrics_snapshot_decode(
            bytes, (size_t)OS_PROCESS_METRICS_SNAPSHOT_PAGES * 4096U,
            request.data[1], request.data[2],
            OS_PROCESS_METRICS_CPU_TICK_HZ, processes) == 0;
        if (valid) {
            *count_out = header->record_count;
            *flags_out = header->snapshot_flags;
            *tick_hz_out = header->cpu_tick_hz;
            *generation_out = header->generation;
        }
        if (syscall(OS_LINUX_SYS_MEMOBJ_UNMAP,
                    (uint64_t)snapshot_handle,
                    OS_LINUX_MEMOBJ_MAP_BASE, 0) != 0)
            valid = 0;
    }
    if (syscall(OS_LINUX_SYS_CAP_REVOKE, (uint64_t)snapshot_handle,
                OS_LINUX_CAP_READ) != 0)
        valid = 0;
    return valid ? 0 : -1;
}

/* Installed-app names are never copied from the mutable App Manager registry
 * by the kernel snapshot; resolve them through the Desktop Session catalog. */
static void welcome_task_manager_resolve_process_name(
    welcome_app_t *app, welcome_task_record_t *record) {
    if (!app || !record || record->process_name[0] ||
        !record->app_entry_id)
        return;
    for (uint32_t i = 0; i < app->app_directory_count; ++i) {
        if (app->app_directory_entry_ids[i] != record->app_entry_id) continue;
        snprintf(record->process_name, sizeof(record->process_name), "%s",
                 app->app_directory_names[i]);
        return;
    }
    snprintf(record->process_name, sizeof(record->process_name), "APP %lu",
             record->app_entry_id);
}

static const char *welcome_task_manager_record_name(
    const welcome_task_record_t *record) {
    if (!record) return "UNKNOWN";
    if (record->process_name[0]) return record->process_name;
    if (record->title[0]) return record->title;
    return "UNKNOWN PROCESS";
}

static int welcome_task_manager_metrics_known(
    const welcome_task_record_t *records, uint32_t count) {
    for (uint32_t i = 0; i < count; ++i)
        if (records[i].metric_flags &
            (OS_PROCESS_METRICS_RECORD_CPU_TICKS_VALID |
             OS_PROCESS_METRICS_RECORD_THREAD_COUNT_VALID |
             OS_PROCESS_METRICS_RECORD_MEMORY_PAGES_VALID))
            return 1;
    return 0;
}

static void welcome_task_manager_system_refresh(welcome_app_t *app) {
    if (!app) return;
    app->system_info.memory_available = 0;
    os_linux_system_info_t kernel_info = {
        .size = sizeof(kernel_info),
        .version = OS_LINUX_SYSTEM_INFO_VERSION,
    };
    long rc = syscall(OS_LINUX_SYS_SYSTEM_INFO, (uintptr_t)&kernel_info,
                      sizeof(kernel_info));
    if (rc == (long)sizeof(kernel_info) &&
        kernel_info.size == sizeof(kernel_info) &&
        kernel_info.version == OS_LINUX_SYSTEM_INFO_VERSION &&
        kernel_info.total_ram_bytes != 0 &&
        kernel_info.available_ram_bytes <= kernel_info.total_ram_bytes) {
        app->system_info.online_cpu_count = kernel_info.online_cpu_count;
        app->system_info.total_memory_bytes = kernel_info.total_ram_bytes;
        app->system_info.available_memory_bytes =
            kernel_info.available_ram_bytes;
        app->system_info.memory_available = 1;
    }
}

static int welcome_task_manager_refresh(welcome_app_t *app) {
    if (!app || !app->task_manager_mode ||
        app->desktop_endpoint_handle < 0) {
        if (app) snprintf(app->desktop_status, sizeof(app->desktop_status),
                          "SESSION OFFLINE");
        return -1;
    }
    uint64_t previous_selection = app->task_record_count &&
        app->task_selected < app->task_record_count
        ? app->task_records[app->task_selected].instance_id : 0;
    (void)welcome_session_query(app, OS_DESKTOP_OP_GET_APP_CATALOG, 1);
    welcome_task_manager_system_refresh(app);
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = OS_DESKTOP_OP_GET_WINDOW_CATALOG;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.data[0] != OS_DESKTOP_STATUS_OK ||
        request.cap_flags != OS_LINUX_IPC_CAP_PRESENT ||
        request.cap_handle < 0 ||
        request.cap_rights != (OS_LINUX_CAP_READ | OS_LINUX_CAP_GRANT)) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "CATALOG UNAVAILABLE");
        return -1;
    }

    int snapshot_handle = request.cap_handle;
    if (!welcome_snapshot_drop_grant(snapshot_handle)) {
        (void)syscall(OS_LINUX_SYS_CAP_REVOKE,
                      (uint64_t)snapshot_handle,
                      OS_LINUX_CAP_READ | OS_LINUX_CAP_GRANT);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "CATALOG AUTHORITY FAILED");
        return -1;
    }
    int mapped = syscall(OS_LINUX_SYS_MEMOBJ_MAP,
                         (uint64_t)snapshot_handle,
                         OS_LINUX_MEMOBJ_MAP_BASE, 0) == 0;
    welcome_task_record_t records[TASK_MANAGER_ENTRY_LIMIT] = {0};
    uint32_t record_count = 0;
    uint64_t generation = 0;
    int truncated = 0;
    int valid = 0;
    if (mapped) {
        const uint8_t *snapshot =
            (const uint8_t *)(uintptr_t)OS_LINUX_MEMOBJ_MAP_BASE;
        const os_desktop_snapshot_header_v2_t *header =
            (const os_desktop_snapshot_header_v2_t *)(const void *)snapshot;
        valid = header->magic == OS_DESKTOP_SNAPSHOT_MAGIC &&
            header->version == OS_DESKTOP_SESSION_PROTOCOL_V2 &&
            header->kind == OS_DESKTOP_SNAPSHOT_WINDOWS &&
            header->header_size == sizeof(*header) &&
            header->record_size == sizeof(os_desktop_window_record_v1_t) &&
            header->total_size >= sizeof(*header) &&
            header->total_size <= 4096U &&
            header->records_offset >= sizeof(*header) &&
            header->records_offset <= header->total_size &&
            header->record_count <= (header->total_size -
                header->records_offset) /
                sizeof(os_desktop_window_record_v1_t) &&
            welcome_range_inside(header->strings_offset,
                header->strings_size, header->total_size);
        if (valid) {
            generation = header->generation;
            uint32_t title_end = header->strings_offset +
                                 header->strings_size;
            const os_desktop_window_record_v1_t *source =
                (const os_desktop_window_record_v1_t *)(const void *)(
                    snapshot + header->records_offset);
            for (uint32_t i = 0; i < header->record_count; ++i) {
                if (source[i].title_offset < header->strings_offset ||
                    source[i].title_offset > title_end ||
                    source[i].title_length >
                        title_end - source[i].title_offset) {
                    valid = 0;
                    break;
                }
                if (!source[i].window_id || !source[i].app_instance_id)
                    continue;
                uint32_t existing = 0;
                while (existing < record_count &&
                       records[existing].instance_id !=
                           source[i].app_instance_id)
                    ++existing;
                if (existing < record_count) {
                    if (source[i].state_flags & OS_DESKTOP_WINDOW_ACTIVE) {
                        records[existing].state_flags |=
                            OS_DESKTOP_WINDOW_ACTIVE;
                        records[existing].window_id = source[i].window_id;
                    }
                    continue;
                }
                if (record_count == TASK_MANAGER_ENTRY_LIMIT) {
                    truncated = 1;
                    continue;
                }
                welcome_task_record_t *record = &records[record_count++];
                record->instance_id = source[i].app_instance_id;
                record->window_id = source[i].window_id;
                record->state_flags = source[i].state_flags;
                size_t title_length = source[i].title_length;
                if (title_length >= sizeof(record->title))
                    title_length = sizeof(record->title) - 1U;
                memcpy(record->title,
                       snapshot + source[i].title_offset, title_length);
                record->title[title_length] = '\0';
                if (!record->title[0])
                    snprintf(record->title, sizeof(record->title),
                             "UNTITLED APP");
            }
        }
        if (syscall(OS_LINUX_SYS_MEMOBJ_UNMAP,
                    (uint64_t)snapshot_handle,
                    OS_LINUX_MEMOBJ_MAP_BASE, 0) != 0)
            valid = 0;
    }
    if (syscall(OS_LINUX_SYS_CAP_REVOKE, (uint64_t)snapshot_handle,
                OS_LINUX_CAP_READ) != 0)
        valid = 0;
    if (!valid) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "BAD WINDOW CATALOG");
        return -1;
    }

    process_metrics_process_t processes[OS_PROCESS_METRICS_RECORD_LIMIT];
    memset(processes, 0, sizeof(processes));
    uint32_t process_count = 0;
    uint32_t process_flags = 0;
    uint32_t process_tick_hz = 0;
    uint64_t process_generation = 0;
    int have_processes = welcome_task_manager_process_query(
        app, processes, &process_count, &process_flags, &process_tick_hz,
        &process_generation) == 0;
    app->task_process_available = have_processes;
    app->task_process_count = have_processes ? process_count : 0;
    app->task_process_flags = have_processes ? process_flags : 0;
    app->task_cpu_tick_hz = have_processes ? process_tick_hz : 0;
    app->task_process_generation = have_processes ? process_generation : 0;
    if (have_processes &&
        (process_flags & OS_PROCESS_METRICS_SNAPSHOT_TRUNCATED))
        truncated = 1;

    /* Process instances come first so headless processes remain visible; the
     * window catalog is then attached by App Manager instance ID. Windows
     * without a live process record (for example a snapshot race) are kept as
     * window-only rows. */
    welcome_task_record_t merged[TASK_MANAGER_ENTRY_LIMIT] = {0};
    uint32_t merged_count = 0;
    if (have_processes) {
        for (uint32_t i = 0; i < process_count; ++i) {
            if (merged_count == TASK_MANAGER_ENTRY_LIMIT) {
                truncated = 1;
                break;
            }
            const process_metrics_process_t *process = &processes[i];
            welcome_task_record_t *record = &merged[merged_count++];
            record->instance_id = process->instance_id;
            record->process_group_id = process->process_group_id;
            record->app_entry_id = process->app_entry_id;
            record->cpu_ticks = process->cpu_ticks;
            record->memory_pages = process->memory_pages;
            record->thread_count = process->thread_count;
            record->process_state = process->state;
            record->metric_flags = process->metric_flags;
            record->has_process = 1;
            const char *name = process->display_name[0]
                ? process->display_name : process->application_id;
            snprintf(record->process_name, sizeof(record->process_name),
                     "%s", name);
            welcome_task_manager_resolve_process_name(app, record);
            for (uint32_t w = 0; w < record_count; ++w) {
                if (records[w].instance_id != process->instance_id) continue;
                record->window_id = records[w].window_id;
                record->state_flags |= records[w].state_flags;
                memcpy(record->title, records[w].title,
                       sizeof(record->title));
                record->has_window = 1;
                break;
            }
        }
        for (uint32_t w = 0; w < record_count; ++w) {
            if (merged_count == TASK_MANAGER_ENTRY_LIMIT) {
                truncated = 1;
                break;
            }
            int present = 0;
            for (uint32_t i = 0; i < merged_count; ++i)
                if (merged[i].instance_id == records[w].instance_id) {
                    present = 1;
                    break;
                }
            if (present) continue;
            merged[merged_count] = records[w];
            merged[merged_count].has_window = 1;
            ++merged_count;
        }
    } else {
        for (uint32_t i = 0; i < record_count; ++i) {
            if (i == TASK_MANAGER_ENTRY_LIMIT) {
                truncated = 1;
                break;
            }
            merged[i] = records[i];
            merged[i].has_window = 1;
        }
        merged_count = record_count > TASK_MANAGER_ENTRY_LIMIT
            ? TASK_MANAGER_ENTRY_LIMIT : record_count;
    }

    memset(app->task_records, 0, sizeof(app->task_records));
    memcpy(app->task_records, merged,
           (size_t)merged_count * sizeof(merged[0]));
    app->task_record_count = merged_count;
    app->task_selected = 0;
    int selection_restored = 0;
    for (uint32_t i = 0; i < merged_count; ++i) {
        if (merged[i].instance_id == previous_selection) {
            app->task_selected = i;
            selection_restored = 1;
            break;
        }
    }
    if (!selection_restored) {
        for (uint32_t i = 0; i < merged_count; ++i) {
            if (merged[i].has_process &&
                !(merged[i].state_flags & OS_DESKTOP_WINDOW_ACTIVE)) {
                app->task_selected = i;
                break;
            }
        }
    }
    app->desktop_generation = generation;
    app->desktop_target_generation = generation;
    app->desktop_window_count = request.data[2] > UINT32_MAX
        ? UINT32_MAX : (uint32_t)request.data[2];
    app->task_confirm_instance_id = 0;
    if (merged_count) {
        const welcome_task_record_t *selected =
            &app->task_records[app->task_selected];
        app->desktop_target_window = selected->window_id;
        app->desktop_target_instance_id = selected->instance_id;
        app->desktop_target_workspace = 0;
        snprintf(app->desktop_target_title,
                 sizeof(app->desktop_target_title), "%.39s",
                 selected->title[0] ? selected->title
                                    : welcome_task_manager_record_name(selected));
        if (have_processes) {
            int metrics_known =
                welcome_task_manager_metrics_known(merged, merged_count);
            if (truncated && metrics_known)
                snprintf(app->desktop_status, sizeof(app->desktop_status),
                         "PROCS: %u+ TRUNCATED", merged_count);
            else if (truncated)
                snprintf(app->desktop_status, sizeof(app->desktop_status),
                         "PROCS: %u+ METRICS N/A", merged_count);
            else if (metrics_known)
                snprintf(app->desktop_status, sizeof(app->desktop_status),
                         "PROCS: %u", merged_count);
            else
                snprintf(app->desktop_status, sizeof(app->desktop_status),
                         "PROCS: %u METRICS N/A", merged_count);
        } else {
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     truncated ? "WINDOWS: %u+ PROC N/A"
                               : "WINDOWS: %u PROC N/A",
                     merged_count);
        }
    } else {
        app->desktop_target_window = 0;
        app->desktop_target_instance_id = 0;
        app->desktop_target_title[0] = '\0';
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 have_processes ? "NO PROCESSES" : "NO GUI APPLICATIONS");
    }
    if (have_processes) {
        /* Stable per-row observation line for the Task Manager QEMU gate.
         * CPU ticks are scheduler ticks, pages are present user mappings. */
        for (uint32_t i = 0; i < merged_count; ++i) {
            const welcome_task_record_t *record = &app->task_records[i];
            if (!record->has_process) continue;
            printf("Task Manager: metrics instance=%lu cpu_ticks=%lu "
                   "threads=%u pages=%lu flags=%u name=%s\n",
                   record->instance_id, record->cpu_ticks,
                   record->thread_count, record->memory_pages,
                   record->metric_flags,
                   welcome_task_manager_record_name(record));
        }
        fflush(stdout);
    }
    return 0;
}

static void welcome_task_manager_select(welcome_app_t *app,
                                       uint32_t index) {
    if (!app || index >= app->task_record_count) return;
    app->task_selected = index;
    app->task_confirm_instance_id = 0;
    const welcome_task_record_t *record = &app->task_records[index];
    app->desktop_target_window = record->window_id;
    app->desktop_target_instance_id = record->instance_id;
    app->desktop_target_generation = app->desktop_generation;
    app->desktop_target_workspace = 0;
    snprintf(app->desktop_target_title, sizeof(app->desktop_target_title),
             "%.39s", record->title[0]
                 ? record->title
                 : welcome_task_manager_record_name(record));
}

static int welcome_task_manager_activate(welcome_app_t *app) {
    if (!app || !app->task_manager_mode ||
        app->task_selected >= app->task_record_count ||
        app->desktop_endpoint_handle < 0)
        return -1;
    const welcome_task_record_t *record =
        &app->task_records[app->task_selected];
    if (!record->has_window || !record->window_id) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "NO WINDOW TO ACTIVATE");
        return -1;
    }
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = OS_DESKTOP_OP_ACTIVATE_WINDOW;
    request.data[1] = app->desktop_target_generation;
    request.data[2] = record->window_id;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.data[0] != OS_DESKTOP_STATUS_OK) {
        snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
                 request.data[0] == OS_DESKTOP_STATUS_STALE_SNAPSHOT
                     ? "LIST CHANGED - REFRESH" : "ACTIVATE FAILED");
        (void)welcome_task_manager_refresh(app);
        return -1;
    }
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             "ACTIVATED: %.24s", welcome_task_manager_record_name(record));
    return 0;
}

/* Termination for instances without a compositor window: the App Manager
 * instance table is the authority boundary, so the request names only the
 * opaque instance ID validated by the dedicated metrics service. */
static int welcome_task_manager_process_terminate(
    welcome_app_t *app, const welcome_task_record_t *record) {
    if (!app || !record || !record->instance_id ||
        app->process_metrics_endpoint_handle < 0) {
        if (app) snprintf(app->desktop_status,
                          sizeof(app->desktop_status),
                          "NO PROCESS AUTHORITY");
        return -1;
    }
    ipc_msg_t request = {0};
    request.label = OS_PROCESS_METRICS_REQUEST_LABEL;
    request.data[0] = OS_PROCESS_METRICS_OP_TERMINATE_INSTANCE;
    request.data[1] = record->instance_id;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->process_metrics_endpoint_handle,
                      (uintptr_t)&request);
    app->task_confirm_instance_id = 0;
    if (rc != 0 || request.label != OS_PROCESS_METRICS_REPLY_LABEL) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "END PROCESS FAILED");
        return -1;
    }
    if (request.data[0] != OS_PROCESS_METRICS_STATUS_OK) {
        uint64_t status = request.data[0];
        (void)welcome_task_manager_refresh(app);
        snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
                 status == OS_PROCESS_METRICS_STATUS_NOT_FOUND
                     ? "PROCESS ALREADY EXITED"
                     : status == OS_PROCESS_METRICS_STATUS_NOT_AUTHORIZED
                         ? "PROCESS IS PROTECTED" : "END PROCESS FAILED");
        return -1;
    }
    (void)welcome_task_manager_refresh(app);
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             "PROCESS ENDED");
    puts("Task Manager: process ended");
    fflush(stdout);
    return 0;
}

static int welcome_task_manager_force_quit(welcome_app_t *app) {
    if (!app || !app->task_manager_mode ||
        app->task_selected >= app->task_record_count ||
        app->desktop_endpoint_handle < 0)
        return -1;
    const welcome_task_record_t *record =
        &app->task_records[app->task_selected];
    if (record->process_group_id &&
        record->process_group_id == (uint64_t)(uint32_t)getpid()) {
        app->task_confirm_instance_id = 0;
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "CANNOT END TASK MANAGER");
        puts("Task Manager: termination refused self");
        fflush(stdout);
        return -1;
    }
    if (record->has_process &&
        (record->app_entry_id & 0x8000000000000000ULL)) {
        app->task_confirm_instance_id = 0;
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "SYSTEM SERVICE PROTECTED");
        puts("Task Manager: termination refused service");
        fflush(stdout);
        return -1;
    }
    if (app->task_confirm_instance_id != record->instance_id) {
        app->task_confirm_instance_id = record->instance_id;
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "PRESS AGAIN TO END");
        return 0;
    }
    if (!record->has_window || !record->window_id) {
        if (record->has_process && app->process_metrics_endpoint_handle >= 0)
            return welcome_task_manager_process_terminate(app, record);
        app->task_confirm_instance_id = 0;
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "NO PROCESS AUTHORITY");
        return -1;
    }

    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = OS_DESKTOP_OP_TERMINATE_APP_INSTANCE;
    request.data[1] = app->desktop_target_generation;
    request.data[2] = record->instance_id;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    app->task_confirm_instance_id = 0;
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.data[0] != OS_DESKTOP_STATUS_OK) {
        uint64_t status = request.data[0];
        (void)welcome_task_manager_refresh(app);
        snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
                 status == OS_DESKTOP_STATUS_STALE_SNAPSHOT
                     ? "LIST CHANGED - SELECT AGAIN"
                     : status == OS_DESKTOP_STATUS_NOT_AUTHORIZED
                         ? "CANNOT END TASK MANAGER" : "END APP FAILED");
        return -1;
    }
    (void)welcome_task_manager_refresh(app);
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             "APP FORCE QUIT");
    puts("Task Manager: app force quit");
    fflush(stdout);
    return 0;
}

static int welcome_workspace_request(welcome_app_t *app,
                                    uint64_t operation,
                                    int direction,
                                    uint64_t window_id) {
    if (!app || !app->settings_mode ||
        app->desktop_endpoint_handle < 0) {
        if (app) snprintf(app->desktop_status, sizeof(app->desktop_status),
                          "DESKTOP CONTROL OFFLINE");
        return -1;
    }

    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = OS_DESKTOP_OP_GET_WORKSPACE_STATE;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.data[0] != OS_DESKTOP_STATUS_OK ||
        request.cap_flags != 0 || request.cap_handle >= 0 ||
        request.cap_rights != 0 || request.reserved != 0 ||
        request.data[2] >= OS_DESKTOP_WORKSPACE_COUNT_V1) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "WORKSPACE QUERY FAILED");
        return -1;
    }
    app->desktop_generation = request.data[1];
    app->active_workspace = (uint32_t)request.data[2];
    if (operation == OS_DESKTOP_OP_GET_WORKSPACE_STATE) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "WORKSPACE STATE UPDATED");
        return 0;
    }
    if ((operation != OS_DESKTOP_OP_SWITCH_WORKSPACE &&
         operation != OS_DESKTOP_OP_MOVE_WINDOW_TO_NEXT_WORKSPACE) ||
        (operation == OS_DESKTOP_OP_SWITCH_WORKSPACE && direction == 0) ||
        (operation == OS_DESKTOP_OP_MOVE_WINDOW_TO_NEXT_WORKSPACE &&
         !window_id)) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "INVALID WORKSPACE REQUEST");
        return -1;
    }
    if (operation == OS_DESKTOP_OP_MOVE_WINDOW_TO_NEXT_WORKSPACE &&
        app->desktop_target_generation != app->desktop_generation) {
        (void)welcome_session_refresh(app, 0);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "WINDOW LIST CHANGED");
        return -1;
    }
    uint32_t workspace_id = (app->active_workspace +
        (direction < 0 ? OS_DESKTOP_WORKSPACE_COUNT_V1 - 1U : 1U)) %
        OS_DESKTOP_WORKSPACE_COUNT_V1;

    request = (ipc_msg_t){0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = operation;
    request.data[1] = app->desktop_generation;
    request.data[2] = operation == OS_DESKTOP_OP_SWITCH_WORKSPACE
        ? workspace_id : window_id;
    rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                 (uint64_t)app->desktop_endpoint_handle,
                 (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags != 0 || request.cap_handle >= 0 ||
        request.cap_rights != 0 || request.reserved != 0 ||
        request.data[0] != OS_DESKTOP_STATUS_OK ||
        request.data[2] >= OS_DESKTOP_WORKSPACE_COUNT_V1) {
        if (operation == OS_DESKTOP_OP_MOVE_WINDOW_TO_NEXT_WORKSPACE) {
            printf("Settings Desktop: move request failed status=%llu rc=%ld\n",
                   (unsigned long long)request.data[0], rc);
            fflush(stdout);
        }
        if (request.data[0] == OS_DESKTOP_STATUS_STALE_SNAPSHOT) {
            (void)welcome_workspace_request(
                app, OS_DESKTOP_OP_GET_WORKSPACE_STATE, 0, 0);
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "WORKSPACE LIST CHANGED");
        } else if (request.data[0] == OS_DESKTOP_STATUS_NOT_FOUND) {
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "WINDOW NOT FOUND");
        } else if (request.data[0] == OS_DESKTOP_STATUS_INVALID) {
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "INVALID WORKSPACE REQUEST");
        } else {
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "WORKSPACE ACTION FAILED");
        }
        return -1;
    }
    app->desktop_generation = request.data[1];
    app->active_workspace = (uint32_t)request.data[2];
    (void)welcome_session_refresh(app, 0);
    snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
             operation == OS_DESKTOP_OP_SWITCH_WORKSPACE
                 ? "WORKSPACE SWITCHED" : "WINDOW MOVED TO NEXT WS");
    if (operation == OS_DESKTOP_OP_MOVE_WINDOW_TO_NEXT_WORKSPACE) {
        printf("Settings Desktop: move request accepted window=%llu workspace=%u\n",
               (unsigned long long)window_id, app->active_workspace + 1U);
        fflush(stdout);
    }
    return 0;
}

static int welcome_keyboard_layout_request(welcome_app_t *app,
                                          uint32_t operation,
                                          uint32_t layout) {
    if (!app || !app->settings_mode || app->desktop_endpoint_handle < 0 ||
        (operation != OS_DESKTOP_OP_GET_KEYBOARD_LAYOUT &&
         operation != OS_DESKTOP_OP_SET_KEYBOARD_LAYOUT))
        return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = operation;
    if (operation == OS_DESKTOP_OP_SET_KEYBOARD_LAYOUT)
        request.data[1] = layout;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags != 0 || request.cap_handle >= 0 ||
        request.cap_rights != 0 || request.reserved != 0 ||
        request.data[0] != OS_DESKTOP_STATUS_OK ||
        request.data[1] >= OS_DESKTOP_KEYBOARD_LAYOUT_COUNT) {
        snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
                 request.data[0] == OS_DESKTOP_STATUS_UNAVAILABLE
                     ? "RELEASE KEYS" : "LAYOUT FAILED");
        return -1;
    }
    app->keyboard_layout = (uint32_t)request.data[1];
    snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
             operation == OS_DESKTOP_OP_SET_KEYBOARD_LAYOUT
                 ? "LAYOUT UPDATED" : "LAYOUT READY");
    return 0;
}

static int welcome_input_language_request(welcome_app_t *app,
                                          uint32_t operation,
                                          uint32_t locale_id) {
    if (!app || !app->settings_mode || app->desktop_endpoint_handle < 0 ||
        (operation != OS_DESKTOP_OP_GET_INPUT_LANGUAGE &&
         operation != OS_DESKTOP_OP_SET_INPUT_LANGUAGE))
        return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = operation;
    if (operation == OS_DESKTOP_OP_SET_INPUT_LANGUAGE)
        request.data[1] = locale_id;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags != 0 || request.cap_handle >= 0 ||
        request.cap_rights != 0 || request.reserved != 0 ||
        request.data[0] != OS_DESKTOP_STATUS_OK ||
        request.data[1] >= OS_DESKTOP_LANGUAGE_COUNT ||
        request.data[2] >= OS_DESKTOP_KEYBOARD_LAYOUT_COUNT) {
        snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
                 request.data[0] == OS_DESKTOP_STATUS_UNAVAILABLE
                     ? "LANGUAGE UPDATE FAILED" : "LANGUAGE READ FAILED");
        return -1;
    }
    app->input_language = (uint32_t)request.data[1];
    app->input_language_pending = app->input_language;
    app->input_language_known = 1;
    app->keyboard_layout = (uint32_t)request.data[2];
    snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
             operation == OS_DESKTOP_OP_SET_INPUT_LANGUAGE
                 ? "LANGUAGE UPDATED" : "LANGUAGE READY");
    if (operation == OS_DESKTOP_OP_SET_INPUT_LANGUAGE) {
        printf("Settings language selected: %s\n",
               g_os_desktop_languages[app->input_language].locale);
        fflush(stdout);
    }
    return 0;
}

static int welcome_ime_preferences_request(welcome_app_t *app,
                                           uint32_t operation,
                                           uint32_t page_size,
                                           uint32_t flags) {
    if (!app || !app->settings_mode || app->desktop_endpoint_handle < 0 ||
        (operation != OS_DESKTOP_OP_GET_IME_PREFERENCES &&
         operation != OS_DESKTOP_OP_SET_IME_PREFERENCES &&
         operation != OS_DESKTOP_OP_CLEAR_IME_USER_DICTIONARY))
        return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = operation;
    if (operation == OS_DESKTOP_OP_SET_IME_PREFERENCES)
        request.data[1] = page_size | (flags << 8);
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    uint32_t packed = (uint32_t)request.data[1];
    uint32_t reply_page = packed & 0xFFU;
    uint32_t reply_flags = (packed >> 8) & 0xFFU;
    uint32_t reply_count = (uint32_t)request.data[2];
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags != 0 || request.cap_handle >= 0 ||
        request.cap_rights != 0 || request.reserved != 0 ||
        request.data[0] != OS_DESKTOP_STATUS_OK ||
        reply_page < OS_DESKTOP_IME_PAGE_SIZE_MIN ||
        reply_page > OS_DESKTOP_IME_PAGE_SIZE_MAX ||
        (reply_page & 1U) == 0U ||
        (reply_flags & ~OS_DESKTOP_IME_PREF_ALL_MASK) != 0 ||
        reply_count > 512U) {
        snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
                 "IME OPTIONS FAILED");
        return -1;
    }
    app->ime_page_size = reply_page;
    app->ime_preferences_flags = reply_flags;
    app->ime_user_dictionary_count = reply_count;
    app->ime_preferences_known = 1;
    if (operation == OS_DESKTOP_OP_GET_IME_PREFERENCES) {
        snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
                 "IME OPTIONS READY");
        printf("Settings IME preferences read: page=%u flags=%u userdict=%u\n",
               reply_page, reply_flags, reply_count);
    } else if (operation == OS_DESKTOP_OP_SET_IME_PREFERENCES) {
        snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
                 "IME OPTIONS UPDATED");
        printf("Settings IME preferences set: page=%u flags=%u userdict=%u\n",
               reply_page, reply_flags, reply_count);
    } else {
        snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
                 "USER DICTIONARY CLEARED");
        printf("Settings IME user dictionary cleared: userdict=%u\n",
               reply_count);
    }
    fflush(stdout);
    return 0;
}

static int welcome_keyboard_repeat_request(welcome_app_t *app,
                                           uint32_t operation,
                                           uint32_t rate_hz,
                                           uint32_t delay_ms) {
    if (!app || !app->settings_mode || app->desktop_endpoint_handle < 0 ||
        (operation != OS_DESKTOP_OP_GET_KEYBOARD_REPEAT &&
         operation != OS_DESKTOP_OP_SET_KEYBOARD_REPEAT))
        return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = operation;
    if (operation == OS_DESKTOP_OP_SET_KEYBOARD_REPEAT) {
        request.data[1] = rate_hz;
        request.data[2] = delay_ms;
    }
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags != 0 || request.cap_handle >= 0 ||
        request.cap_rights != 0 || request.reserved != 0 ||
        request.data[0] != OS_DESKTOP_STATUS_OK ||
        request.data[1] > OS_DESKTOP_KEYBOARD_REPEAT_MAX_RATE_HZ ||
        request.data[2] < OS_DESKTOP_KEYBOARD_REPEAT_MIN_DELAY_MS ||
        request.data[2] > OS_DESKTOP_KEYBOARD_REPEAT_MAX_DELAY_MS) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "REPEAT UPDATE FAILED");
        return -1;
    }
    app->keyboard_repeat_rate_hz = (uint32_t)request.data[1];
    app->keyboard_repeat_delay_ms = (uint32_t)request.data[2];
    snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
             operation == OS_DESKTOP_OP_SET_KEYBOARD_REPEAT
                 ? "REPEAT UPDATED" : "REPEAT READY");
    return 0;
}

static int welcome_keyboard_repeat_step(welcome_app_t *app, int direction) {
    static const uint32_t rates[] = {
        OS_DESKTOP_KEYBOARD_REPEAT_DEFAULT_RATE_HZ, 40U, 15U, 0U,
    };
    static const uint32_t delays[] = {
        OS_DESKTOP_KEYBOARD_REPEAT_DEFAULT_DELAY_MS, 250U, 800U,
        OS_DESKTOP_KEYBOARD_REPEAT_DEFAULT_DELAY_MS,
    };
    size_t count = sizeof(rates) / sizeof(rates[0]);
    size_t selected = 0;
    for (size_t i = 0; i < count; ++i) {
        if (app->keyboard_repeat_rate_hz == rates[i] &&
            app->keyboard_repeat_delay_ms == delays[i]) {
            selected = i;
            break;
        }
    }
    size_t next = direction < 0
        ? (selected + count - 1U) % count : (selected + 1U) % count;
    if (direction == 0) next = 0;
    return welcome_keyboard_repeat_request(
        app, OS_DESKTOP_OP_SET_KEYBOARD_REPEAT, rates[next], delays[next]);
}

static int welcome_keyboard_repeat_advance(welcome_app_t *app) {
    return welcome_keyboard_repeat_step(app, 1);
}

static int welcome_pointer_speed_request(welcome_app_t *app,
                                         uint32_t operation,
                                         uint32_t speed_percent) {
    if (!app || !app->settings_mode || app->desktop_endpoint_handle < 0 ||
        (operation != OS_DESKTOP_OP_GET_POINTER_SPEED &&
         operation != OS_DESKTOP_OP_SET_POINTER_SPEED))
        return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = operation;
    if (operation == OS_DESKTOP_OP_SET_POINTER_SPEED)
        request.data[1] = speed_percent;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags != 0 || request.cap_handle >= 0 ||
        request.cap_rights != 0 || request.reserved != 0 ||
        request.data[0] != OS_DESKTOP_STATUS_OK ||
        request.data[1] < OS_DESKTOP_POINTER_SPEED_MIN_PERCENT ||
        request.data[1] > OS_DESKTOP_POINTER_SPEED_MAX_PERCENT) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "POINTER SPEED UPDATE FAILED");
        return -1;
    }
    app->pointer_speed_percent = (uint32_t)request.data[1];
    snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
             operation == OS_DESKTOP_OP_SET_POINTER_SPEED
                 ? "POINTER SPEED UPDATED" : "POINTER SPEED READY");
    return 0;
}

static int welcome_pointer_speed_step(welcome_app_t *app, int direction) {
    static const uint32_t levels[] = {50U, 75U, 100U, 125U, 150U, 200U};
    size_t count = sizeof(levels) / sizeof(levels[0]);
    size_t selected = 0;
    for (size_t i = 0; i < count; ++i) {
        if (app && app->pointer_speed_percent == levels[i]) {
            selected = i;
            break;
        }
    }
    size_t next = direction < 0
        ? (selected + count - 1U) % count : (selected + 1U) % count;
    return welcome_pointer_speed_request(
        app, OS_DESKTOP_OP_SET_POINTER_SPEED, levels[next]);
}

static int welcome_pointer_speed_advance(welcome_app_t *app) {
    return welcome_pointer_speed_step(app, 1);
}

static int welcome_cursor_size_request(welcome_app_t *app,
                                       uint32_t operation,
                                       uint32_t size_percent) {
    if (!app || !app->settings_mode || app->desktop_endpoint_handle < 0 ||
        (operation != OS_DESKTOP_OP_GET_CURSOR_SIZE &&
         operation != OS_DESKTOP_OP_SET_CURSOR_SIZE))
        return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = operation;
    if (operation == OS_DESKTOP_OP_SET_CURSOR_SIZE)
        request.data[1] = size_percent;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags != 0 || request.cap_handle >= 0 ||
        request.cap_rights != 0 || request.reserved != 0 ||
        request.data[0] != OS_DESKTOP_STATUS_OK ||
        request.data[1] < OS_DESKTOP_CURSOR_SIZE_MIN_PERCENT ||
        request.data[1] > OS_DESKTOP_CURSOR_SIZE_MAX_PERCENT) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "CURSOR SIZE UPDATE FAILED");
        return -1;
    }
    app->cursor_size_percent = (uint32_t)request.data[1];
    snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
             operation == OS_DESKTOP_OP_SET_CURSOR_SIZE
                 ? "CURSOR SIZE UPDATED" : "CURSOR SIZE READY");
    return 0;
}

static int welcome_cursor_size_step(welcome_app_t *app, int direction) {
    static const uint32_t levels[] = {100U, 150U, 200U, 300U};
    size_t count = sizeof(levels) / sizeof(levels[0]);
    size_t selected = 0;
    for (size_t i = 0; i < count; ++i) {
        if (app && app->cursor_size_percent == levels[i]) {
            selected = i;
            break;
        }
    }
    size_t next = direction < 0
        ? (selected + count - 1U) % count : (selected + 1U) % count;
    return welcome_cursor_size_request(
        app, OS_DESKTOP_OP_SET_CURSOR_SIZE, levels[next]);
}

static int welcome_cursor_size_advance(welcome_app_t *app) {
    return welcome_cursor_size_step(app, 1);
}

static const uint32_t welcome_pointer_double_click_levels[] = {
    OS_DESKTOP_POINTER_DOUBLE_CLICK_MIN_MS,
    OS_DESKTOP_POINTER_DOUBLE_CLICK_DEFAULT_MS,
    750U,
    OS_DESKTOP_POINTER_DOUBLE_CLICK_MAX_MS,
};

static int welcome_pointer_extra_request(welcome_app_t *app,
                                         uint32_t operation,
                                         uint32_t value) {
    if (!app || app->desktop_endpoint_handle < 0)
        return -1;
    uint32_t minimum = 0;
    uint32_t maximum = 0;
    const char *label = NULL;
    if (operation == OS_DESKTOP_OP_GET_SCROLL_SPEED ||
        operation == OS_DESKTOP_OP_SET_SCROLL_SPEED) {
        minimum = OS_DESKTOP_POINTER_SCROLL_MIN_PERCENT;
        maximum = OS_DESKTOP_POINTER_SCROLL_MAX_PERCENT;
        label = "SCROLL SPEED";
    } else if (operation == OS_DESKTOP_OP_GET_PRIMARY_BUTTON ||
               operation == OS_DESKTOP_OP_SET_PRIMARY_BUTTON) {
        minimum = OS_DESKTOP_POINTER_PRIMARY_LEFT;
        maximum = OS_DESKTOP_POINTER_PRIMARY_RIGHT;
        label = "PRIMARY BUTTON";
    } else if (operation == OS_DESKTOP_OP_GET_DOUBLE_CLICK_TIME ||
               operation == OS_DESKTOP_OP_SET_DOUBLE_CLICK_TIME) {
        minimum = OS_DESKTOP_POINTER_DOUBLE_CLICK_MIN_MS;
        maximum = OS_DESKTOP_POINTER_DOUBLE_CLICK_MAX_MS;
        label = "DOUBLE CLICK";
    } else if (operation == OS_DESKTOP_OP_GET_POINTER_STYLE ||
               operation == OS_DESKTOP_OP_SET_POINTER_STYLE) {
        minimum = OS_DESKTOP_POINTER_STYLE_CLASSIC;
        maximum = OS_DESKTOP_POINTER_STYLE_COUNT - 1U;
        label = "POINTER STYLE";
    } else if (operation == OS_DESKTOP_OP_GET_POINTER_ACCELERATION ||
               operation == OS_DESKTOP_OP_SET_POINTER_ACCELERATION) {
        minimum = OS_DESKTOP_POINTER_ACCELERATION_OFF;
        maximum = OS_DESKTOP_POINTER_ACCELERATION_COUNT - 1U;
        label = "POINTER ACCELERATION";
    } else {
        return -1;
    }
    int is_set = (operation == OS_DESKTOP_OP_SET_SCROLL_SPEED ||
                  operation == OS_DESKTOP_OP_SET_PRIMARY_BUTTON ||
                  operation == OS_DESKTOP_OP_SET_DOUBLE_CLICK_TIME ||
                  operation == OS_DESKTOP_OP_SET_POINTER_STYLE ||
                  operation == OS_DESKTOP_OP_SET_POINTER_ACCELERATION);
    if (is_set && !app->settings_mode)
        return -1;
    if (is_set && (value < minimum || value > maximum))
        return -1;
    if (is_set && operation == OS_DESKTOP_OP_SET_DOUBLE_CLICK_TIME) {
        int supported = 0;
        for (size_t i = 0; i <
             sizeof(welcome_pointer_double_click_levels) /
                 sizeof(welcome_pointer_double_click_levels[0]); ++i) {
            if (welcome_pointer_double_click_levels[i] == value) {
                supported = 1;
                break;
            }
        }
        if (!supported) return -1;
    }
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = operation;
    if (is_set) request.data[1] = value;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags != 0 || request.cap_handle >= 0 ||
        request.cap_rights != 0 || request.reserved != 0 ||
        request.data[0] != OS_DESKTOP_STATUS_OK ||
        request.data[1] < minimum || request.data[1] > maximum) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "%s UPDATE FAILED", label);
        return -1;
    }
    if (operation == OS_DESKTOP_OP_GET_SCROLL_SPEED ||
        operation == OS_DESKTOP_OP_SET_SCROLL_SPEED) {
        app->pointer_scroll_speed_percent = (uint32_t)request.data[1];
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "SCROLL %u%%", app->pointer_scroll_speed_percent);
    } else if (operation == OS_DESKTOP_OP_GET_PRIMARY_BUTTON ||
               operation == OS_DESKTOP_OP_SET_PRIMARY_BUTTON) {
        app->pointer_primary_button = (uint32_t)request.data[1];
        snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
                 app->pointer_primary_button ==
                            OS_DESKTOP_POINTER_PRIMARY_RIGHT
                     ? "PRIMARY RIGHT" : "PRIMARY LEFT");
    } else if (operation == OS_DESKTOP_OP_GET_POINTER_STYLE ||
               operation == OS_DESKTOP_OP_SET_POINTER_STYLE) {
        app->pointer_style = (uint32_t)request.data[1];
        snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
                 app->pointer_style == OS_DESKTOP_POINTER_STYLE_INVERTED
                     ? "STYLE INVERTED" : "STYLE CLASSIC");
    } else if (operation == OS_DESKTOP_OP_GET_POINTER_ACCELERATION ||
               operation == OS_DESKTOP_OP_SET_POINTER_ACCELERATION) {
        app->pointer_acceleration = (uint32_t)request.data[1];
        app->pointer_acceleration_known = 1;
        snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
                 app->pointer_acceleration ==
                             OS_DESKTOP_POINTER_ACCELERATION_ON
                     ? "ACCEL ON (A)" : "ACCEL OFF (A)");
    } else {
        app->pointer_double_click_ms = (uint32_t)request.data[1];
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "DOUBLE %u MS", app->pointer_double_click_ms);
    }
    return 0;
}

static int welcome_pointer_scroll_step(welcome_app_t *app, int direction) {
    static const uint32_t levels[] = {50U, 75U, 100U, 125U, 150U, 200U};
    size_t count = sizeof(levels) / sizeof(levels[0]);
    size_t selected = 0;
    for (size_t i = 0; i < count; ++i) {
        if (app && app->pointer_scroll_speed_percent == levels[i]) {
            selected = i;
            break;
        }
    }
    size_t next = direction < 0
        ? (selected + count - 1U) % count : (selected + 1U) % count;
    return welcome_pointer_extra_request(
        app, OS_DESKTOP_OP_SET_SCROLL_SPEED, levels[next]);
}

static int welcome_pointer_scroll_advance(welcome_app_t *app) {
    return welcome_pointer_scroll_step(app, 1);
}

static int welcome_pointer_primary_toggle(welcome_app_t *app) {
    uint32_t next = app &&
        app->pointer_primary_button == OS_DESKTOP_POINTER_PRIMARY_LEFT
        ? OS_DESKTOP_POINTER_PRIMARY_RIGHT
        : OS_DESKTOP_POINTER_PRIMARY_LEFT;
    return welcome_pointer_extra_request(
        app, OS_DESKTOP_OP_SET_PRIMARY_BUTTON, next);
}

static int welcome_pointer_double_click_step(welcome_app_t *app,
                                              int direction) {
    size_t count = sizeof(welcome_pointer_double_click_levels) /
                   sizeof(welcome_pointer_double_click_levels[0]);
    size_t selected = 0;
    for (size_t i = 0; i < count; ++i) {
        if (app && app->pointer_double_click_ms ==
                    welcome_pointer_double_click_levels[i]) {
            selected = i;
            break;
        }
    }
    size_t next = direction < 0
        ? (selected + count - 1U) % count : (selected + 1U) % count;
    return welcome_pointer_extra_request(
        app, OS_DESKTOP_OP_SET_DOUBLE_CLICK_TIME,
        welcome_pointer_double_click_levels[next]);
}

static int welcome_pointer_double_click_advance(welcome_app_t *app) {
    return welcome_pointer_double_click_step(app, 1);
}

static int welcome_pointer_style_step(welcome_app_t *app, int direction) {
    uint32_t current = app && app->pointer_style <
        OS_DESKTOP_POINTER_STYLE_COUNT ? app->pointer_style : 0U;
    uint32_t next = direction < 0
        ? (current + OS_DESKTOP_POINTER_STYLE_COUNT - 1U) %
              OS_DESKTOP_POINTER_STYLE_COUNT
        : (current + 1U) % OS_DESKTOP_POINTER_STYLE_COUNT;
    return welcome_pointer_extra_request(
        app, OS_DESKTOP_OP_SET_POINTER_STYLE, next);
}

static int welcome_pointer_style_advance(welcome_app_t *app) {
    return welcome_pointer_style_step(app, 1);
}

static int welcome_pointer_acceleration_toggle(welcome_app_t *app) {
    if (app && !app->pointer_acceleration_known)
        (void)welcome_pointer_extra_request(
            app, OS_DESKTOP_OP_GET_POINTER_ACCELERATION, 0);
    uint32_t next = app &&
            app->pointer_acceleration == OS_DESKTOP_POINTER_ACCELERATION_ON
        ? OS_DESKTOP_POINTER_ACCELERATION_OFF
        : OS_DESKTOP_POINTER_ACCELERATION_ON;
    return welcome_pointer_extra_request(
        app, OS_DESKTOP_OP_SET_POINTER_ACCELERATION, next);
}

static uint32_t welcome_pointer_double_click_ms(welcome_app_t *app) {
    if (app && !app->pointer_double_click_ms)
        (void)welcome_pointer_extra_request(
            app, OS_DESKTOP_OP_GET_DOUBLE_CLICK_TIME, 0);
    return app && app->pointer_double_click_ms
        ? app->pointer_double_click_ms
        : OS_DESKTOP_POINTER_DOUBLE_CLICK_DEFAULT_MS;
}

static int welcome_wallpaper_request(welcome_app_t *app, uint32_t operation,
                                     uint32_t wallpaper_id) {
    if (!app || !app->settings_mode || app->desktop_endpoint_handle < 0 ||
        (operation != OS_DESKTOP_OP_GET_WALLPAPER &&
         operation != OS_DESKTOP_OP_SET_WALLPAPER))
        return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = operation;
    if (operation == OS_DESKTOP_OP_SET_WALLPAPER)
        request.data[1] = wallpaper_id;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags != 0 || request.cap_handle >= 0 ||
        request.cap_rights != 0 || request.reserved != 0 ||
        request.data[0] != OS_DESKTOP_STATUS_OK ||
        request.data[1] >= OS_DESKTOP_WALLPAPER_COUNT ||
        (operation == OS_DESKTOP_OP_GET_WALLPAPER &&
         ((request.data[2] >> 32U) > 1U ||
          (uint32_t)request.data[2] != OS_DESKTOP_WALLPAPER_COUNT))) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "WALLPAPER UPDATE FAILED");
        return -1;
    }
    app->wallpaper_id = (uint32_t)request.data[1];
    app->wallpaper_custom = operation == OS_DESKTOP_OP_GET_WALLPAPER
        ? (uint32_t)(request.data[2] >> 32U) : 0U;
    snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
             operation == OS_DESKTOP_OP_SET_WALLPAPER
                 ? "WALLPAPER UPDATED"
                 : app->wallpaper_custom
                     ? "CUSTOM IMAGE ACTIVE" : "WALLPAPER READY");
    return 0;
}

static int welcome_wallpaper_advance(welcome_app_t *app, int direction) {
    if (!app || direction == 0) return -1;
    uint32_t next = direction < 0
        ? (app->wallpaper_id + OS_DESKTOP_WALLPAPER_COUNT - 1U) %
              OS_DESKTOP_WALLPAPER_COUNT
        : (app->wallpaper_id + 1U) % OS_DESKTOP_WALLPAPER_COUNT;
    return welcome_wallpaper_request(
        app, OS_DESKTOP_OP_SET_WALLPAPER, next);
}

static int welcome_dock_visibility_request(welcome_app_t *app,
                                          uint32_t operation,
                                          uint32_t visible) {
    if (!app || !app->settings_mode || app->desktop_endpoint_handle < 0 ||
        (operation != OS_DESKTOP_OP_GET_DOCK_VISIBILITY &&
         operation != OS_DESKTOP_OP_SET_DOCK_VISIBILITY) ||
        (operation == OS_DESKTOP_OP_SET_DOCK_VISIBILITY && visible > 1U))
        return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = operation;
    if (operation == OS_DESKTOP_OP_SET_DOCK_VISIBILITY)
        request.data[1] = visible;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags != 0 || request.cap_handle >= 0 ||
        request.cap_rights != 0 || request.reserved != 0 ||
        request.data[0] != OS_DESKTOP_STATUS_OK ||
        request.data[1] > 1U || request.data[2] != 0 ||
        (operation == OS_DESKTOP_OP_SET_DOCK_VISIBILITY &&
         request.data[1] != visible)) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "DOCK VISIBILITY UPDATE FAILED");
        return -1;
    }
    app->dock_visible = (uint32_t)request.data[1];
    app->dock_visibility_known = 1;
    snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
             operation == OS_DESKTOP_OP_SET_DOCK_VISIBILITY
                 ? "DOCK VISIBILITY SAVED" : "DOCK VISIBILITY READY");
    return 0;
}

static int welcome_dock_visibility_toggle(welcome_app_t *app) {
    if (!app || !app->dock_visibility_known) {
        if (app)
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "DOCK VISIBILITY UNAVAILABLE");
        return -1;
    }
    return welcome_dock_visibility_request(
        app, OS_DESKTOP_OP_SET_DOCK_VISIBILITY,
        app->dock_visible ? 0U : 1U);
}

static int welcome_dock_auto_hide_request(welcome_app_t *app,
                                          uint32_t operation,
                                          uint32_t enabled) {
    if (!app || !app->settings_mode || app->desktop_endpoint_handle < 0 ||
        (operation != OS_DESKTOP_OP_GET_DOCK_AUTO_HIDE &&
         operation != OS_DESKTOP_OP_SET_DOCK_AUTO_HIDE) ||
        (operation == OS_DESKTOP_OP_SET_DOCK_AUTO_HIDE && enabled > 1U))
        return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = operation;
    if (operation == OS_DESKTOP_OP_SET_DOCK_AUTO_HIDE)
        request.data[1] = enabled;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags != 0 || request.cap_handle >= 0 ||
        request.cap_rights != 0 || request.reserved != 0 ||
        request.data[0] != OS_DESKTOP_STATUS_OK ||
        request.data[1] > 1U || request.data[2] != 0 ||
        (operation == OS_DESKTOP_OP_SET_DOCK_AUTO_HIDE &&
         request.data[1] != enabled)) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "DOCK AUTO-HIDE UPDATE FAILED");
        return -1;
    }
    app->dock_auto_hide = (uint32_t)request.data[1];
    app->dock_auto_hide_known = 1;
    snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
             operation == OS_DESKTOP_OP_SET_DOCK_AUTO_HIDE
                 ? "DOCK AUTO-HIDE SAVED" : "DOCK AUTO-HIDE READY");
    return 0;
}

static int welcome_window_snap_request(welcome_app_t *app, uint32_t operation,
                                       uint32_t distance) {
    if (!app || !app->settings_mode || app->desktop_endpoint_handle < 0 ||
        (operation != OS_DESKTOP_OP_GET_WINDOW_SNAP_DISTANCE &&
         operation != OS_DESKTOP_OP_SET_WINDOW_SNAP_DISTANCE) ||
        distance > OS_DESKTOP_WINDOW_SNAP_MAX_DISTANCE) return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = operation;
    if (operation == OS_DESKTOP_OP_SET_WINDOW_SNAP_DISTANCE)
        request.data[1] = distance;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags != 0 || request.cap_handle >= 0 ||
        request.cap_rights != 0 || request.reserved != 0 ||
        request.data[0] != OS_DESKTOP_STATUS_OK ||
        request.data[1] > OS_DESKTOP_WINDOW_SNAP_MAX_DISTANCE || request.data[2] != 0 ||
        (operation == OS_DESKTOP_OP_SET_WINDOW_SNAP_DISTANCE &&
         request.data[1] != distance)) {
        snprintf(app->desktop_status, sizeof(app->desktop_status), "SNAP UPDATE FAILED");
        return -1;
    }
    app->window_snap_distance = (uint32_t)request.data[1];
    app->window_snap_known = 1;
    if (operation == OS_DESKTOP_OP_GET_WINDOW_SNAP_DISTANCE) {
        printf("Settings window snap: loaded distance=%u\n", app->window_snap_distance);
        fflush(stdout);
    }
    snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
        operation == OS_DESKTOP_OP_SET_WINDOW_SNAP_DISTANCE ? "SNAP SETTINGS SAVED" : "SNAP SETTINGS READY");
    return 0;
}

static int welcome_desktop_capability(const welcome_app_t *app) {
    if (!app) return -1;
    if (app->desktop_endpoint_handle >= 0)
        return app->desktop_endpoint_handle;
    if (app->appearance_endpoint_handle >= 0)
        return app->appearance_endpoint_handle;
    return app->time_format_endpoint_handle;
}

static int welcome_accent_request(welcome_app_t *app, uint32_t operation,
                                  uint32_t accent) {
    if (!app || welcome_desktop_capability(app) < 0 ||
        (operation != OS_DESKTOP_OP_GET_ACCENT && operation != OS_DESKTOP_OP_SET_ACCENT) ||
        (operation == OS_DESKTOP_OP_SET_ACCENT && !app->settings_mode) ||
        accent >= OS_DESKTOP_ACCENT_COUNT) return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = operation;
    if (operation == OS_DESKTOP_OP_SET_ACCENT) request.data[1] = accent;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)welcome_desktop_capability(app),
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags || request.cap_handle >= 0 || request.cap_rights ||
        request.reserved || request.data[0] != OS_DESKTOP_STATUS_OK ||
        request.data[1] >= OS_DESKTOP_ACCENT_COUNT || request.data[2] ||
        (operation == OS_DESKTOP_OP_SET_ACCENT && request.data[1] != accent)) {
        app->desktop_accent_known = 0;
        if (app->settings_mode)
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "COLOR UPDATE FAILED");
        return -1;
    }
    app->desktop_accent = (uint32_t)request.data[1];
    app->desktop_accent_known = 1;
    if (app->settings_mode)
        snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
                 operation == OS_DESKTOP_OP_SET_ACCENT ? "COLOR SAVED" : "COLOR READY");
    if (operation == OS_DESKTOP_OP_GET_ACCENT && app->settings_mode) {
        printf("Settings desktop accent: loaded=%u\n", app->desktop_accent);
        fflush(stdout);
    }
    return 0;
}

static void welcome_accent_step(welcome_app_t *app, int direction) {
    if (!app) return;
    if (!app->desktop_accent_known) {
        (void)welcome_accent_request(app, OS_DESKTOP_OP_GET_ACCENT, 0);
        return;
    }
    uint32_t next = (app->desktop_accent + OS_DESKTOP_ACCENT_COUNT + direction) %
                    OS_DESKTOP_ACCENT_COUNT;
    (void)welcome_accent_request(app, OS_DESKTOP_OP_SET_ACCENT, next);
}

static int welcome_dwm_theme_request(welcome_app_t *app, uint32_t operation,
                                     uint32_t theme) {
    if (!app || !app->settings_mode || app->desktop_endpoint_handle < 0 ||
        (operation != OS_DESKTOP_OP_GET_DWM_THEME &&
         operation != OS_DESKTOP_OP_SET_DWM_THEME) ||
        theme >= OS_DESKTOP_DWM_COUNT) return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = operation;
    if (operation == OS_DESKTOP_OP_SET_DWM_THEME) request.data[1] = theme;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle, (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags || request.cap_handle >= 0 || request.cap_rights ||
        request.reserved || request.data[0] != OS_DESKTOP_STATUS_OK ||
        request.data[1] >= OS_DESKTOP_DWM_COUNT || request.data[2] ||
        (operation == OS_DESKTOP_OP_SET_DWM_THEME && request.data[1] != theme)) {
        app->dwm_theme_known = 0;
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "THEME UPDATE FAILED");
        return -1;
    }
    app->dwm_theme = (uint32_t)request.data[1];
    app->dwm_theme_known = 1;
    snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
             operation == OS_DESKTOP_OP_SET_DWM_THEME
                 ? "THEME SAVED" : "THEME READY");
    if (operation == OS_DESKTOP_OP_GET_DWM_THEME) {
        printf("Settings DWM theme: loaded=%s (%u)\n",
               os_desktop_dwm_name(app->dwm_theme), app->dwm_theme);
        fflush(stdout);
    }
    return 0;
}

static void welcome_dwm_theme_step(welcome_app_t *app, int direction) {
    if (!app) return;
    if (!app->dwm_theme_known) {
        (void)welcome_dwm_theme_request(app, OS_DESKTOP_OP_GET_DWM_THEME, 0);
        return;
    }
    uint32_t next = (app->dwm_theme + OS_DESKTOP_DWM_COUNT + direction) %
                    OS_DESKTOP_DWM_COUNT;
    (void)welcome_dwm_theme_request(app, OS_DESKTOP_OP_SET_DWM_THEME, next);
}

static int welcome_dwm_dark_request(welcome_app_t *app, uint32_t operation,
                                    int dark) {
    if (!app || welcome_desktop_capability(app) < 0 ||
        (operation != OS_DESKTOP_OP_GET_DWM_DARK &&
         operation != OS_DESKTOP_OP_SET_DWM_DARK) ||
        (operation == OS_DESKTOP_OP_SET_DWM_DARK && !app->settings_mode) ||
        (dark != 0 && dark != 1)) return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = operation;
    if (operation == OS_DESKTOP_OP_SET_DWM_DARK) request.data[1] = (uint32_t)dark;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)welcome_desktop_capability(app),
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags || request.cap_handle >= 0 || request.cap_rights ||
        request.reserved || request.data[0] != OS_DESKTOP_STATUS_OK ||
        request.data[1] > 1U || request.data[2] ||
        (operation == OS_DESKTOP_OP_SET_DWM_DARK &&
         request.data[1] != (uint32_t)dark)) {
        app->dwm_dark_known = 0;
        if (app->settings_mode)
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "APPEARANCE UPDATE FAILED");
        return -1;
    }
    app->dwm_dark = (int)request.data[1];
    app->dwm_dark_known = 1;
    if (app->settings_mode)
        snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
                 operation == OS_DESKTOP_OP_SET_DWM_DARK
                     ? "APPEARANCE SAVED" : "APPEARANCE READY");
    if (operation == OS_DESKTOP_OP_GET_DWM_DARK && app->settings_mode) {
        printf("Settings DWM mode: loaded=%s\n",
               os_desktop_dwm_mode_name(app->dwm_dark));
        fflush(stdout);
    }
    return 0;
}

static int welcome_session_password_request(welcome_app_t *app, int change) {
    if (!app || !app->settings_mode || app->desktop_endpoint_handle < 0) return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = change ? OS_DESKTOP_OP_CHANGE_SESSION_PASSWORD :
                               OS_DESKTOP_OP_GET_SESSION_LOCK_STATE;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle, (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags || request.cap_handle >= 0 || request.cap_rights ||
        request.reserved || request.data[0] != OS_DESKTOP_STATUS_OK ||
        request.data[1] > OS_DESKTOP_SESSION_LOCK_STORAGE_ERROR || request.data[2]) {
        app->session_lock_known = 0;
        snprintf(app->desktop_status, sizeof(app->desktop_status), "PASSWORD SERVICE UNAVAILABLE");
        return -1;
    }
    app->session_lock_state = (uint32_t)request.data[1];
    app->session_lock_known = 1;
    if (!change) {
        printf("Settings: session password state=%u\n", app->session_lock_state);
        fflush(stdout);
    }
    snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
             change ? "CHANGE REQUESTED" : "SESSION PASSWORD READY");
    return 0;
}

/* The compositor publishes only non-secret account fields at
 * OS_USER_ACCOUNT_INFO_PATH.  The record itself stays behind its kernel gate. */
static int welcome_account_info_refresh(welcome_app_t *app) {
    if (!app) return -1;
    app->account_info_known = 0;
    int fd = open(OS_USER_ACCOUNT_INFO_PATH, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    char buffer[512];
    ssize_t count = read(fd, buffer, sizeof(buffer) - 1U);
    (void)close(fd);
    if (count <= 0) return -1;
    buffer[count] = '\0';
    char username[sizeof(app->account_username)] = {0};
    char display[sizeof(app->account_display_name)] = {0};
    uint32_t flags = app->account_flags;
    int have_user = 0, have_display = 0, have_flags = 0;
    char *cursor = buffer;
    while (*cursor) {
        char *line = cursor;
        char *newline = strchr(cursor, '\n');
        if (newline) { *newline = '\0'; cursor = newline + 1; }
        else cursor += strlen(cursor);
        if (!strncmp(line, "username=", 9)) {
            snprintf(username, sizeof(username), "%s", line + 9);
            have_user = 1;
        } else if (!strncmp(line, "display_name=", 13)) {
            snprintf(display, sizeof(display), "%s", line + 13);
            have_display = 1;
        } else if (!strncmp(line, "flags=", 6)) {
            flags = (uint32_t)strtoul(line + 6, NULL, 10);
            have_flags = 1;
        }
    }
    if (!have_user || !have_display || !have_flags) return -1;
    memcpy(app->account_username, username, sizeof(username));
    memcpy(app->account_display_name, display, sizeof(display));
    app->account_flags = flags;
    app->account_info_known = 1;
    return 0;
}

static int welcome_account_state_request(welcome_app_t *app) {
    if (!app || !app->settings_mode || app->desktop_endpoint_handle < 0) return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = OS_DESKTOP_OP_GET_ACCOUNT_STATE;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags || request.cap_handle >= 0 || request.cap_rights ||
        request.reserved || request.data[0] != OS_DESKTOP_STATUS_OK) {
        app->account_state_known = 0;
        return -1;
    }
    app->account_flags = (uint32_t)(request.data[1] & 0xffffU);
    app->account_state_known = 1;
    return 0;
}

static int welcome_account_autologin_set(welcome_app_t *app, int enable) {
    if (!app || !app->settings_mode || app->desktop_endpoint_handle < 0) return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = OS_DESKTOP_OP_SET_ACCOUNT_AUTOLOGIN;
    request.data[1] = enable ? 1U : 0U;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags || request.cap_handle >= 0 || request.cap_rights ||
        request.reserved || request.data[0] != OS_DESKTOP_STATUS_OK) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "AUTOMATIC SIGN-IN NOT SAVED");
        return -1;
    }
    if (enable) app->account_flags |= OS_USER_ACCOUNT_FLAG_AUTOLOGIN;
    else app->account_flags &= ~OS_USER_ACCOUNT_FLAG_AUTOLOGIN;
    printf("Settings: automatic sign-in %s\n", enable ? "enabled" : "disabled");
    fflush(stdout);
    snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
             enable ? "AUTOMATIC SIGN-IN ENABLED"
                    : "AUTOMATIC SIGN-IN DISABLED");
    return 0;
}

static int welcome_power_request(welcome_app_t *app, uint32_t action) {
    if (!app || !app->settings_mode || app->desktop_endpoint_handle < 0) return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = OS_DESKTOP_OP_REQUEST_POWER;
    request.data[1] = action;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags || request.cap_handle >= 0 || request.cap_rights ||
        request.reserved || request.data[0] != OS_DESKTOP_STATUS_OK) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "POWER ACTION REJECTED");
        return -1;
    }
    snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
             action == OS_DESKTOP_POWER_SIGN_OUT ? "SIGNING OUT" :
             action == OS_DESKTOP_POWER_RESTART ? "RESTARTING" : "POWERING OFF");
    return 0;
}

static void welcome_window_snap_step(welcome_app_t *app, int direction) {
    if (!app) return;
    if (!app->window_snap_known) {
        (void)welcome_window_snap_request(app, OS_DESKTOP_OP_GET_WINDOW_SNAP_DISTANCE, 0);
        return;
    }
    uint32_t distance = app->window_snap_distance;
    if (direction < 0) distance = distance > 4U ? distance - 4U : 0U;
    else if (direction > 0) {
        distance += 4U;
        if (distance > OS_DESKTOP_WINDOW_SNAP_MAX_DISTANCE)
            distance = OS_DESKTOP_WINDOW_SNAP_MAX_DISTANCE;
    } else distance = OS_DESKTOP_WINDOW_SNAP_DEFAULT_DISTANCE;
    (void)welcome_window_snap_request(app, OS_DESKTOP_OP_SET_WINDOW_SNAP_DISTANCE, distance);
}

static int welcome_dock_auto_hide_toggle(welcome_app_t *app) {
    if (!app) return -1;
    if (!app->dock_auto_hide_known)
        return welcome_dock_auto_hide_request(
            app, OS_DESKTOP_OP_GET_DOCK_AUTO_HIDE, 0);
    return welcome_dock_auto_hide_request(
        app, OS_DESKTOP_OP_SET_DOCK_AUTO_HIDE,
        app->dock_auto_hide ? 0U : 1U);
}

static int welcome_audio_ipc_call(welcome_app_t *app, uint32_t operation,
                                  uint32_t volume, ipc_msg_t *reply) {
    if (!app || !reply || !app->settings_mode ||
        app->desktop_endpoint_handle < 0 ||
        (operation != OS_DESKTOP_OP_GET_AUDIO_STATE &&
         operation != OS_DESKTOP_OP_SET_AUDIO_VOLUME &&
         operation != OS_DESKTOP_OP_TEST_AUDIO_OUTPUT) ||
        (operation == OS_DESKTOP_OP_SET_AUDIO_VOLUME &&
         volume > OS_DESKTOP_AUDIO_VOLUME_MAX) ||
        (operation != OS_DESKTOP_OP_SET_AUDIO_VOLUME && volume != 0U)) {
        if (app)
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "AUDIO SETTINGS UNAVAILABLE");
        return -1;
    }

    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = operation;
    if (operation == OS_DESKTOP_OP_SET_AUDIO_VOLUME)
        request.data[1] = volume;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "AUDIO IPC CALL FAILED");
        return -1;
    }
    if (request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags != 0 || request.cap_handle >= 0 ||
        request.cap_rights != 0 || request.reserved != 0) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "AUDIO IPC REPLY INVALID");
        return -1;
    }
    if (request.data[0] != OS_DESKTOP_STATUS_OK) {
        switch (request.data[0]) {
        case OS_DESKTOP_STATUS_UNAVAILABLE:
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "AUDIO SERVICE UNAVAILABLE");
            break;
        case OS_DESKTOP_STATUS_NOT_AUTHORIZED:
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "AUDIO ACCESS DENIED");
            break;
        case OS_DESKTOP_STATUS_INVALID:
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "AUDIO REQUEST REJECTED");
            break;
        default:
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "AUDIO IPC STATUS %llu",
                     (unsigned long long)request.data[0]);
            break;
        }
        return -1;
    }
    *reply = request;
    return 0;
}

static int welcome_audio_state_refresh(welcome_app_t *app) {
    if (!app) return -1;
    app->audio_state_known = 0;
    app->audio_volume_known = 0;
    ipc_msg_t reply;
    if (welcome_audio_ipc_call(app, OS_DESKTOP_OP_GET_AUDIO_STATE, 0,
                               &reply) != 0)
        return -1;
    if (reply.data[1] > OS_DESKTOP_AUDIO_VOLUME_MAX) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "AUDIO STATE REPLY INVALID");
        return -1;
    }
    app->audio_volume = (uint32_t)reply.data[1];
    app->audio_output_format = reply.data[2];
    app->audio_volume_known = 1;
    app->audio_state_known = 1;
    snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
             app->audio_output_format
                 ? "AUDIO OUTPUT READY" : "AUDIO OUTPUT UNAVAILABLE");
    return 0;
}

static int welcome_audio_volume_set(welcome_app_t *app, uint32_t volume) {
    if (!app) return -1;
    ipc_msg_t reply;
    if (welcome_audio_ipc_call(app, OS_DESKTOP_OP_SET_AUDIO_VOLUME,
                               volume, &reply) != 0) {
        app->audio_volume_known = 0;
        return -1;
    }
    if (reply.data[1] != volume || reply.data[2] != 0) {
        app->audio_volume_known = 0;
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "AUDIO VOLUME REPLY INVALID");
        return -1;
    }
    app->audio_volume = volume;
    app->audio_volume_known = 1;
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             "AUDIO VOLUME SAVED");
    return 0;
}

static int welcome_audio_volume_adjust(welcome_app_t *app, int direction) {
    if (!app || !direction) return -1;
    if (!app->audio_volume_known) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "AUDIO VOLUME UNAVAILABLE");
        return -1;
    }
    uint32_t volume = app->audio_volume;
    if (direction < 0)
        volume = volume > 5U ? volume - 5U : 0U;
    else
        volume = volume <= OS_DESKTOP_AUDIO_VOLUME_MAX - 5U
            ? volume + 5U : OS_DESKTOP_AUDIO_VOLUME_MAX;
    if (volume == app->audio_volume) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "AUDIO VOLUME AT LIMIT");
        return 0;
    }
    return welcome_audio_volume_set(app, volume);
}

static int welcome_audio_test_output(welcome_app_t *app) {
    ipc_msg_t reply;
    if (welcome_audio_ipc_call(app, OS_DESKTOP_OP_TEST_AUDIO_OUTPUT, 0,
                               &reply) != 0)
        return -1;
    if (reply.data[1] != 0 || reply.data[2] != 0) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "AUDIO TEST REPLY INVALID");
        return -1;
    }
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             "AUDIO TEST TONE PLAYED");
    return 0;
}

static int welcome_display_mode_request(welcome_app_t *app,
                                       uint32_t operation,
                                       uint32_t mode_index) {
    if (!app || !app->settings_mode || app->desktop_endpoint_handle < 0 ||
        (operation != OS_DESKTOP_OP_GET_DISPLAY_MODE_INFO &&
         operation != OS_DESKTOP_OP_GET_DISPLAY_MODE &&
         operation != OS_DESKTOP_OP_SET_DISPLAY_MODE))
        return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = operation;
    if (operation != OS_DESKTOP_OP_GET_DISPLAY_MODE_INFO) {
        if (!app->display_output_ref ||
            mode_index >= app->display_mode_count) {
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "DISPLAY MODES UNAVAILABLE");
            return -1;
        }
        request.data[1] = app->display_output_ref;
        request.data[2] = mode_index;
    }
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags != 0 || request.cap_handle >= 0 ||
        request.cap_rights != 0 || request.reserved != 0) {
        app->display_mode_known = 0;
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "DISPLAY MODE SERVICE FAILED");
        return -1;
    }
    if (request.data[0] != OS_DESKTOP_STATUS_OK) {
        if (request.data[0] == OS_DESKTOP_STATUS_STALE_SNAPSHOT) {
            app->display_mode_known = 0;
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "DISPLAY CHANGED - REFRESH");
        } else if (request.data[0] == OS_DESKTOP_STATUS_UNAVAILABLE) {
            app->display_mode_known = 0;
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "DISPLAY MODE SETTING UNAVAILABLE");
        } else if (request.data[0] == OS_DESKTOP_STATUS_NOT_FOUND) {
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "DISPLAY MODE NOT FOUND");
        } else {
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "DISPLAY MODE REQUEST REJECTED");
        }
        return -1;
    }
    if (operation == OS_DESKTOP_OP_GET_DISPLAY_MODE_INFO) {
        uint64_t output_ref = request.data[1];
        uint32_t mode_count = OS_DESKTOP_DISPLAY_MODE_INFO_COUNT(
            request.data[2]);
        uint32_t current_index =
            OS_DESKTOP_DISPLAY_MODE_INFO_CURRENT_INDEX(request.data[2]);
        if (!output_ref ||
            !os_gpu_output_v2_output_generation(output_ref) ||
            !mode_count || mode_count > OS_DESKTOP_DISPLAY_MODE_MAX ||
            current_index >= mode_count) {
            app->display_mode_known = 0;
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "DISPLAY MODE INFO INVALID");
            return -1;
        }
        app->display_output_ref = output_ref;
        app->display_mode_count = mode_count;
        app->display_current_mode_index = current_index;
        if (operation == OS_DESKTOP_OP_GET_DISPLAY_MODE_INFO)
            app->display_selected_mode_index = current_index;
    } else if (operation == OS_DESKTOP_OP_GET_DISPLAY_MODE) {
        uint32_t width = os_gpu_output_width(request.data[1]);
        uint32_t height = os_gpu_output_height(request.data[1]);
        uint32_t refresh = os_gpu_output_v2_mode_refresh_millihz(
            request.data[2]);
        uint32_t flags = os_gpu_output_v2_mode_flags(request.data[2]);
        if (!width || !height || width > 8192U || height > 8192U ||
            (flags & ~(OS_GPU_OUTPUT_V2_MODE_FLAG_CURRENT |
                       OS_GPU_OUTPUT_V2_MODE_FLAG_PREFERRED |
                       OS_GPU_OUTPUT_V2_MODE_FLAG_INTERLACED))) {
            app->display_mode_known = 0;
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "DISPLAY MODE DATA INVALID");
            return -1;
        }
        app->display_selected_mode_index = mode_index;
        app->display_mode_width = width;
        app->display_mode_height = height;
        app->display_mode_refresh_millihz = refresh;
        app->display_mode_flags = flags;
        app->display_mode_known = 1;
    } else {
        uint64_t output_ref = request.data[1];
        uint32_t active_index = (uint32_t)request.data[2];
        if (!output_ref ||
            !os_gpu_output_v2_output_generation(output_ref) ||
            (request.data[2] >> 32) || active_index >= app->display_mode_count) {
            app->display_mode_known = 0;
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "DISPLAY MODE REPLY INVALID");
            return -1;
        }
        app->display_output_ref = output_ref;
        app->display_current_mode_index = active_index;
        app->display_selected_mode_index = active_index;
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "DISPLAY MODE APPLIED");
    }
    return 0;
}

static int welcome_display_mode_get_selected(welcome_app_t *app) {
    if (!app || !app->display_mode_count) return -1;
    return welcome_display_mode_request(
        app, OS_DESKTOP_OP_GET_DISPLAY_MODE,
        app->display_selected_mode_index);
}

static int welcome_display_mode_refresh(welcome_app_t *app) {
    if (!app || welcome_display_mode_request(
            app, OS_DESKTOP_OP_GET_DISPLAY_MODE_INFO, 0U) != 0)
        return -1;
    if (welcome_display_mode_get_selected(app) != 0) return -1;
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             "DISPLAY MODES READY");
    return 0;
}

static int welcome_display_mode_select(welcome_app_t *app, int direction) {
    if (!app || !app->display_mode_known || !app->display_mode_count ||
        !direction)
        return -1;
    uint32_t index = app->display_selected_mode_index;
    index = direction < 0
        ? (index + app->display_mode_count - 1U) % app->display_mode_count
        : (index + 1U) % app->display_mode_count;
    return welcome_display_mode_request(
        app, OS_DESKTOP_OP_GET_DISPLAY_MODE, index);
}

static int welcome_display_mode_apply(welcome_app_t *app) {
    if (!app || !app->display_mode_known ||
        app->display_selected_mode_index == app->display_current_mode_index) {
        if (app) snprintf(app->desktop_status, sizeof(app->desktop_status),
                          "SELECT A DIFFERENT DISPLAY MODE");
        return -1;
    }
    int rc = welcome_display_mode_request(
        app, OS_DESKTOP_OP_SET_DISPLAY_MODE,
        app->display_selected_mode_index);
    if (rc == 0 && welcome_display_mode_get_selected(app) == 0)
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "DISPLAY MODE APPLIED");
    return rc;
}

static uint32_t welcome_wallpaper_preview_color(uint32_t wallpaper_id,
                                               uint32_t offset_y) {
    static const uint32_t top_colors[OS_DESKTOP_WALLPAPER_COUNT] = {
        0xff101018U, 0xff0c2038U, 0xff10182bU, 0xff20192dU,
    };
    static const uint32_t bottom_colors[OS_DESKTOP_WALLPAPER_COUNT] = {
        0xff101018U, 0xff287daaU, 0xff405c89U, 0xffa64b45U,
    };
    if (wallpaper_id >= OS_DESKTOP_WALLPAPER_COUNT)
        wallpaper_id = OS_DESKTOP_WALLPAPER_DEFAULT;
    const uint32_t top = top_colors[wallpaper_id];
    const uint32_t bottom = bottom_colors[wallpaper_id];
    const uint32_t extent = 47U;
    if (offset_y > extent) offset_y = extent;
    uint32_t inverse = extent - offset_y;
    uint32_t red = ((((top >> 16) & 0xffU) * inverse) +
                    (((bottom >> 16) & 0xffU) * offset_y)) / extent;
    uint32_t green = ((((top >> 8) & 0xffU) * inverse) +
                      (((bottom >> 8) & 0xffU) * offset_y)) / extent;
    uint32_t blue = (((top & 0xffU) * inverse) +
                     ((bottom & 0xffU) * offset_y)) / extent;
    return 0xff000000U | (red << 16) | (green << 8) | blue;
}

static int welcome_settings_storage_query(welcome_app_t *app,
                                         uint32_t volume_id) {
    if (!app || !(app->settings_mode || app->file_manager_mode) ||
        app->desktop_endpoint_handle < 0 ||
        volume_id > OS_DESKTOP_STORAGE_VOLUME_DATA)
        return -1;
    welcome_storage_volume_t *volume = &app->storage_volumes[volume_id];
    memset(volume, 0, sizeof(*volume));
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = OS_DESKTOP_OP_GET_STORAGE_STATE;
    request.data[1] = volume_id;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags != 0 || request.cap_handle >= 0 ||
        request.cap_rights != 0 || request.reserved != 0) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "STORAGE QUERY FAILED");
        return -1;
    }
    if (request.data[0] == OS_DESKTOP_STATUS_UNAVAILABLE &&
        request.data[1] == 0 && request.data[2] == 0)
        return 0;
    if (request.data[0] != OS_DESKTOP_STATUS_OK ||
        !request.data[1] || request.data[2] > request.data[1]) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "STORAGE REPLY INVALID");
        return -1;
    }
    volume->total_bytes = request.data[1];
    volume->available_bytes = request.data[2];
    volume->available = 1;
    return 0;
}

static int welcome_settings_storage_refresh(welcome_app_t *app) {
    if (welcome_settings_storage_query(
            app, OS_DESKTOP_STORAGE_VOLUME_DATA) != 0 ||
        welcome_settings_storage_query(
            app, OS_DESKTOP_STORAGE_VOLUME_EXT) != 0)
        return -1;
    if (app->settings_mode)
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "STORAGE STATE UPDATED");
    return 0;
}

static int welcome_settings_system_info_refresh(welcome_app_t *app) {
    if (!app || !app->settings_mode ||
        app->desktop_endpoint_handle < 0)
        return -1;
    memset(&app->system_info, 0, sizeof(app->system_info));
    os_linux_system_info_t kernel_info = {
        .size = sizeof(kernel_info),
        .version = OS_LINUX_SYSTEM_INFO_VERSION,
    };
    long system_info_rc = syscall(OS_LINUX_SYS_SYSTEM_INFO,
                                  (uintptr_t)&kernel_info,
                                  sizeof(kernel_info));
    if (system_info_rc == (long)sizeof(kernel_info) &&
        kernel_info.size == sizeof(kernel_info) &&
        kernel_info.version == OS_LINUX_SYSTEM_INFO_VERSION &&
        kernel_info.online_cpu_count != 0 &&
        kernel_info.total_ram_bytes != 0 &&
        kernel_info.available_ram_bytes <= kernel_info.total_ram_bytes &&
        (kernel_info.architecture == OS_LINUX_SYSTEM_ARCH_X86_64 ||
         kernel_info.architecture == OS_LINUX_SYSTEM_ARCH_AARCH64)) {
        app->system_info.kernel_abi_major = kernel_info.kernel_abi_major;
        app->system_info.kernel_abi_minor = kernel_info.kernel_abi_minor;
        app->system_info.architecture = kernel_info.architecture;
        app->system_info.online_cpu_count = kernel_info.online_cpu_count;
        app->system_info.total_memory_bytes = kernel_info.total_ram_bytes;
        app->system_info.available_memory_bytes =
            kernel_info.available_ram_bytes;
        app->system_info.memory_available = 1;
        app->system_info.abi_available = 1;
    }

    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = OS_DESKTOP_OP_GET_DISPLAY_STATE;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags != 0 || request.cap_handle >= 0 ||
        request.cap_rights != 0 || request.reserved != 0) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "DISPLAY INFO QUERY FAILED");
        return -1;
    }
    if (request.data[0] == OS_DESKTOP_STATUS_OK &&
        request.data[1] > 0 && request.data[1] <= 8192U &&
        request.data[2] > 0 && request.data[2] <= 8192U) {
        app->system_info.display_width = request.data[1];
        app->system_info.display_height = request.data[2];
        app->system_info.display_available = 1;
    } else if (request.data[0] != OS_DESKTOP_STATUS_UNAVAILABLE ||
               request.data[1] != 0 || request.data[2] != 0) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "DISPLAY INFO REPLY INVALID");
        return -1;
    }
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             "SYSTEM INFO UPDATED");
    return 0;
}

static int welcome_handler_request(welcome_app_t *app, uint32_t operation,
                                   uint64_t id, uint64_t *result) {
    if (!app || !app->settings_mode || app->desktop_endpoint_handle < 0 ||
        !desktop_handler_mime(app->handler_type)) return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = operation;
    request.data[1] = app->handler_type;
    request.data[2] = id;
    request.cap_handle = -1;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags || request.cap_handle >= 0 || request.cap_rights ||
        request.reserved || request.data[0] != OS_DESKTOP_STATUS_OK ||
        request.data[2] || !desktop_handler_by_id(g_builtin_apps,
            sizeof(g_builtin_apps) / sizeof(g_builtin_apps[0]), app->handler_type,
            request.data[1], NULL)) return -1;
    if (result) *result = request.data[1];
    return 0;
}

static void welcome_handler_load(welcome_app_t *app) {
    if (!app) return;
    if (!desktop_handler_mime(app->handler_type))
        app->handler_type = OS_DESKTOP_DATA_TYPE_TEXT_PLAIN;
    app->handler_known = welcome_handler_request(app,
        OS_DESKTOP_OP_GET_DEFAULT_HANDLER, 0, &app->handler_entry_id) == 0;
    snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
             app->handler_known ? "DEFAULT HANDLER LOADED" : "HANDLER UNAVAILABLE");
    if (app->handler_known)
        printf("Settings default handler: loaded type=%u entry=%llu\n",
               app->handler_type, (unsigned long long)app->handler_entry_id);
    else puts("Settings default handler: load failed");
    fflush(stdout);
}

static void welcome_handler_control(welcome_app_t *app, unsigned control) {
    if (!app) return;
    size_t count = sizeof(g_builtin_apps) / sizeof(g_builtin_apps[0]);
    if (control == 4U || control == 5U) {
        uint32_t count_types = OS_DESKTOP_DATA_TYPE_COUNT - 1U;
        uint32_t index = app->handler_type ? app->handler_type - 1U : 0U;
        app->handler_type = 1U + (index + (control == 5U ? 1U : count_types - 1U)) % count_types;
        welcome_handler_load(app);
    } else if (control < 2U) {
        if (!app->handler_known) return;
        size_t total = 0, selected = 0;
        const os_builtin_app_entry_v1_t *handler;
        while ((handler = desktop_handler_at(g_builtin_apps, count,
                                              app->handler_type, total))) {
            if (handler->entry_id == app->handler_entry_id) selected = total;
            ++total;
        }
        if (!total) return;
        selected = (selected + (control ? 1U : total - 1U)) % total;
        handler = desktop_handler_at(g_builtin_apps, count, app->handler_type, selected);
        if (handler) app->handler_entry_id = handler->entry_id;
        snprintf(app->desktop_status, sizeof(app->desktop_status), "SELECTION READY; APPLY TO SAVE");
    } else if (control == 2U || control == 3U) {
        if (control == 2U && !app->handler_known) return;
        uint64_t id = control == 3U ? 0 : app->handler_entry_id;
        if (welcome_handler_request(app, OS_DESKTOP_OP_SET_DEFAULT_HANDLER,
                                    id, &app->handler_entry_id) == 0) {
            app->handler_known = 1;
            snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
                     control == 3U ? "DEFAULT RESTORED" : "DEFAULT HANDLER SAVED");
            printf("Settings default handler: %s type=%u entry=%llu\n",
                   control == 3U ? "reset" : "saved", app->handler_type,
                   (unsigned long long)app->handler_entry_id);
            fflush(stdout);
        } else {
            welcome_handler_load(app);
            snprintf(app->desktop_status, sizeof(app->desktop_status), "HANDLER SAVE FAILED");
        }
    }
}

static const char *welcome_shortcut_action_name(uint32_t slot) {
    static const char *const names[DESKTOP_SHORTCUT_BINDING_COUNT] = {
        "LOCK SCREEN", "APP LAUNCHER", "APP LAUNCHER (2)", "NEXT WINDOW",
        "PREVIOUS WINDOW", "CLOSE WINDOW", "MAXIMIZE WINDOW", "WINDOW MENU",
        "MOVE WINDOW", "RESIZE WINDOW", "TILE LEFT", "TILE RIGHT",
        "PREVIOUS WORKSPACE", "NEXT WORKSPACE", "MOVE TO PREVIOUS WORKSPACE",
        "MOVE TO NEXT WORKSPACE", "FILE MANAGER", "SHOW DESKTOP",
    };
    return slot < DESKTOP_SHORTCUT_BINDING_COUNT ? names[slot] : "";
}

static const char *welcome_shortcut_key_name(uint32_t key, char *buffer,
                                             size_t size) {
    if (!key) return "DISABLED";
    const char *letters = NULL;
    unsigned index = 0;
    if (key >= 16U && key <= 25U) { letters = "QWERTYUIOP"; index = key - 16U; }
    else if (key >= 30U && key <= 38U) { letters = "ASDFGHJKL"; index = key - 30U; }
    else if (key >= 44U && key <= 50U) { letters = "ZXCVBNM"; index = key - 44U; }
    if (letters) { snprintf(buffer, size, "%c", letters[index]); return buffer; }
    if (key >= 2U && key <= 11U) {
        snprintf(buffer, size, "%u", (key - 1U) % 10U); return buffer;
    }
    if (key >= 59U && key <= 68U) {
        snprintf(buffer, size, "F%u", key - 58U); return buffer;
    }
    switch (key) {
    case 15: return "TAB"; case 28: return "ENTER"; case 57: return "SPACE";
    case 87: return "F11"; case 88: return "F12";
    case 102: return "HOME"; case 103: return "UP"; case 104: return "PAGE UP";
    case 105: return "LEFT"; case 106: return "RIGHT"; case 107: return "END";
    case 108: return "DOWN"; case 109: return "PAGE DOWN";
    case 110: return "INSERT"; case 111: return "DELETE";
    default: snprintf(buffer, size, "KEY %u", key); return buffer;
    }
}

static int welcome_shortcut_rpc(welcome_app_t *app, uint32_t operation,
                                 uint32_t slot, uint32_t chord,
                                 uint32_t *result) {
    if (!app || !app->settings_mode || app->desktop_endpoint_handle < 0)
        return -1;
    ipc_msg_t request = {0};
    request.label = OS_DESKTOP_SESSION_REQUEST_LABEL;
    request.data[0] = operation;
    request.data[1] = slot;
    request.data[2] = chord;
    request.cap_handle = -1;
    long rc = syscall(OS_LINUX_SYS_ENDPOINT_CALL,
                      (uint64_t)app->desktop_endpoint_handle,
                      (uintptr_t)&request);
    if (rc != 0 || request.label != OS_DESKTOP_SESSION_REPLY_LABEL ||
        request.cap_flags || request.cap_handle >= 0 || request.cap_rights ||
        request.reserved || request.data[0] > OS_DESKTOP_STATUS_CONFLICT ||
        request.data[1] > UINT32_MAX || request.data[2] != 0) return -1;
    if (result) *result = (uint32_t)request.data[1];
    return (int)request.data[0];
}

static void welcome_shortcut_load(welcome_app_t *app) {
    uint32_t chord = 0;
    app->shortcut_known = 0;
    if (welcome_shortcut_rpc(app, OS_DESKTOP_OP_GET_SHORTCUT,
            app->shortcut_slot, 0, &chord) != OS_DESKTOP_STATUS_OK) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "SHORTCUT SERVICE UNAVAILABLE");
        return;
    }
    uint32_t key = DESKTOP_SHORTCUT_CHORD_KEY(chord);
    uint32_t mods = DESKTOP_SHORTCUT_CHORD_MODS(chord);
    desktop_shortcut_binding_t lock = desktop_shortcut_default(0);
    if (app->shortcut_slot == DESKTOP_SHORTCUT_LOCK_SLOT
        ? (key != lock.key || mods != lock.modifiers)
        : ((key || mods) && !desktop_shortcut_chord_valid(key, mods))) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "INVALID SHORTCUT RESPONSE");
        return;
    }
    app->shortcut_key = key;
    app->shortcut_modifiers = mods;
    app->shortcut_known = 1;
    printf("Settings shortcut: loaded slot=%u key=%u modifiers=%u\n",
           app->shortcut_slot, key, mods);
    fflush(stdout);
    snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
             app->shortcut_slot == DESKTOP_SHORTCUT_LOCK_SLOT
                 ? "LOCK SHORTCUT IS RESERVED" : "SHORTCUT LOADED");
}

/* Controls are shared by pointer and keyboard input. */
static void welcome_shortcut_control(welcome_app_t *app, unsigned control) {
    if (control < 2U) {
        unsigned count = DESKTOP_SHORTCUT_BINDING_COUNT;
        app->shortcut_slot = (app->shortcut_slot + (control ? 1U : count - 1U)) % count;
        welcome_shortcut_load(app);
        return;
    }
    if (control == 10U) {
        int status = welcome_shortcut_rpc(app, OS_DESKTOP_OP_RESET_SHORTCUTS,
                                          0, 0, NULL);
        if (status == OS_DESKTOP_STATUS_OK) {
            welcome_shortcut_load(app);
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "ALL SHORTCUTS RESET");
        } else snprintf(app->desktop_status, sizeof(app->desktop_status),
                        "SHORTCUT RESET FAILED");
        return;
    }
    if (!app->shortcut_known || app->shortcut_slot == DESKTOP_SHORTCUT_LOCK_SLOT)
        return;
    if (control == 2U || control == 3U) {
        if (!app->shortcut_key) {
            app->shortcut_key = desktop_shortcut_default(app->shortcut_slot).key;
            app->shortcut_modifiers = DESKTOP_MOD_ALT;
        } else {
            uint32_t key = app->shortcut_key;
            do {
                key = control == 3U ? (key >= 127U ? 2U : key + 1U)
                                    : (key <= 2U ? 127U : key - 1U);
            } while (!desktop_shortcut_chord_valid(key, DESKTOP_MOD_ALT));
            app->shortcut_key = key;
        }
    } else if (control >= 4U && control <= 7U) {
        if (!app->shortcut_key)
            app->shortcut_key = desktop_shortcut_default(app->shortcut_slot).key;
        app->shortcut_modifiers ^= 1U << (control - 4U);
    } else if (control == 8U || control == 9U) {
        uint32_t key = control == 9U ? 0 : app->shortcut_key;
        uint32_t mods = control == 9U ? 0 : app->shortcut_modifiers;
        int status = welcome_shortcut_rpc(app, OS_DESKTOP_OP_SET_SHORTCUT,
            app->shortcut_slot, DESKTOP_SHORTCUT_CHORD(key, mods), NULL);
        if (status == OS_DESKTOP_STATUS_OK) {
            welcome_shortcut_load(app);
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "SHORTCUT SAVED");
        } else snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
            status == OS_DESKTOP_STATUS_CONFLICT ? "CHORD ALREADY IN USE" :
            status == OS_DESKTOP_STATUS_INVALID ? "INVALID OR RESERVED CHORD" :
            "SHORTCUT SAVE FAILED");
        printf("Settings shortcut: %s\n", app->desktop_status);
        fflush(stdout);
        return;
    } else return;
    snprintf(app->desktop_status, sizeof(app->desktop_status), "EDITED; APPLY TO SAVE");
}

static void welcome_settings_page_refresh(welcome_app_t *app) {
    if (!app || !app->settings_mode) return;
    if (app->settings_page == 0U) {
        (void)welcome_driver_refresh(app);
    } else if (app->settings_page == 1U) {
        (void)welcome_settings_catalog_refresh(app);
        (void)welcome_settings_last_app_refresh(app);
    } else if (app->settings_page == 2U) {
        (void)welcome_session_refresh(app, 0);
        (void)welcome_workspace_request(
            app, OS_DESKTOP_OP_GET_WORKSPACE_STATE, 0, 0);
        (void)welcome_keyboard_layout_request(
            app, OS_DESKTOP_OP_GET_KEYBOARD_LAYOUT,
            OS_DESKTOP_KEYBOARD_LAYOUT_US);
        (void)welcome_keyboard_repeat_request(
            app, OS_DESKTOP_OP_GET_KEYBOARD_REPEAT, 0, 0);
        (void)welcome_pointer_speed_request(
            app, OS_DESKTOP_OP_GET_POINTER_SPEED, 0);
        (void)welcome_cursor_size_request(
            app, OS_DESKTOP_OP_GET_CURSOR_SIZE, 0);
        (void)welcome_pointer_extra_request(
            app, OS_DESKTOP_OP_GET_SCROLL_SPEED, 0);
        (void)welcome_pointer_extra_request(
            app, OS_DESKTOP_OP_GET_PRIMARY_BUTTON, 0);
        (void)welcome_pointer_extra_request(
            app, OS_DESKTOP_OP_GET_DOUBLE_CLICK_TIME, 0);
        (void)welcome_pointer_extra_request(
            app, OS_DESKTOP_OP_GET_POINTER_STYLE, 0);
        (void)welcome_pointer_extra_request(
            app, OS_DESKTOP_OP_GET_POINTER_ACCELERATION, 0);
    } else if (app->settings_page == 3U) {
        (void)welcome_settings_storage_refresh(app);
    } else if (app->settings_page == 4U) {
        (void)welcome_settings_system_info_refresh(app);
    } else if (app->settings_page == SETTINGS_PAGE_WALLPAPER) {
        (void)welcome_wallpaper_request(
            app, OS_DESKTOP_OP_GET_WALLPAPER, 0);
    } else if (app->settings_page == SETTINGS_PAGE_COLOR) {
        (void)welcome_accent_request(app, OS_DESKTOP_OP_GET_ACCENT, 0);
    } else if (app->settings_page == SETTINGS_PAGE_THEME) {
        (void)welcome_dwm_theme_request(app, OS_DESKTOP_OP_GET_DWM_THEME, 0);
        (void)welcome_dwm_dark_request(app, OS_DESKTOP_OP_GET_DWM_DARK, 0);
        (void)welcome_accent_request(app, OS_DESKTOP_OP_GET_ACCENT, 0);
    } else if (app->settings_page == SETTINGS_PAGE_DOCK) {
        (void)welcome_dock_visibility_request(
            app, OS_DESKTOP_OP_GET_DOCK_VISIBILITY, 0);
        (void)welcome_dock_auto_hide_request(
            app, OS_DESKTOP_OP_GET_DOCK_AUTO_HIDE, 0);
        (void)welcome_accent_request(app, OS_DESKTOP_OP_GET_ACCENT, 0);
    } else if (app->settings_page == SETTINGS_PAGE_WINDOW_BEHAVIOR) {
        (void)welcome_window_snap_request(app, OS_DESKTOP_OP_GET_WINDOW_SNAP_DISTANCE, 0);
    } else if (app->settings_page == SETTINGS_PAGE_SESSION_PASSWORD) {
        (void)welcome_session_password_request(app, 0);
        (void)welcome_account_info_refresh(app);
        (void)welcome_account_state_request(app);
        app->power_confirm_action = 0;
    } else if (app->settings_page == SETTINGS_PAGE_DATE_TIME) {
        (void)welcome_time_format_request(
            app, OS_DESKTOP_OP_GET_TIME_FORMAT, 0);
    } else if (app->settings_page == SETTINGS_PAGE_SIDELOAD) {
        welcome_settings_sideload_refresh(app);
        welcome_settings_installed_refresh(app);
    } else if (app->settings_page == SETTINGS_PAGE_DISPLAY) {
        (void)welcome_display_mode_refresh(app);
    } else if (app->settings_page == SETTINGS_PAGE_AUDIO) {
        (void)welcome_audio_state_refresh(app);
    } else if (app->settings_page == SETTINGS_PAGE_SHORTCUTS) {
        welcome_shortcut_load(app);
    } else if (app->settings_page == SETTINGS_PAGE_DEFAULT_APPS) {
        welcome_handler_load(app);
    } else if (app->settings_page == SETTINGS_PAGE_LANGUAGE ||
               app->settings_page == SETTINGS_PAGE_INPUT_METHOD) {
        (void)welcome_input_language_request(
            app, OS_DESKTOP_OP_GET_INPUT_LANGUAGE, 0);
        if (app->settings_page == SETTINGS_PAGE_INPUT_METHOD)
            (void)welcome_ime_preferences_request(
                app, OS_DESKTOP_OP_GET_IME_PREFERENCES, 0, 0);
    }
}

static uint32_t welcome_settings_category_page_count(void) {
    return (SETTINGS_CATEGORY_COUNT +
            SETTINGS_CATEGORY_VISIBLE_COUNT - 1U) /
        SETTINGS_CATEGORY_VISIBLE_COUNT;
}

static uint32_t welcome_settings_category_list_page(
        const welcome_app_t *app) {
    if (!app || !SETTINGS_CATEGORY_COUNT) return 0;
    uint32_t selected = app->settings_selected_category;
    if (selected >= SETTINGS_CATEGORY_COUNT)
        selected = SETTINGS_CATEGORY_COUNT - 1U;
    return selected / SETTINGS_CATEGORY_VISIBLE_COUNT;
}

static void welcome_settings_category_move(welcome_app_t *app, int direction) {
    if (!app || !SETTINGS_CATEGORY_COUNT || direction == 0) return;
    if (app->settings_selected_category >= SETTINGS_CATEGORY_COUNT)
        app->settings_selected_category = 0;
    if (direction < 0) {
        app->settings_selected_category =
            app->settings_selected_category == 0
                ? SETTINGS_CATEGORY_COUNT - 1U
                : app->settings_selected_category - 1U;
    } else {
        app->settings_selected_category =
            app->settings_selected_category + 1U == SETTINGS_CATEGORY_COUNT
                ? 0U : app->settings_selected_category + 1U;
    }
}

static void welcome_settings_category_page_move(welcome_app_t *app,
                                                int direction) {
    if (!app || direction == 0) return;
    uint32_t page_count = welcome_settings_category_page_count();
    if (!page_count) return;
    uint32_t page = welcome_settings_category_list_page(app);
    if (direction < 0) {
        if (page == 0) return;
        --page;
    } else {
        if (page + 1U >= page_count) return;
        ++page;
    }
    app->settings_selected_category =
        page * SETTINGS_CATEGORY_VISIBLE_COUNT;
}

static void welcome_settings_category_open(welcome_app_t *app) {
    if (!app || !app->settings_mode) return;
    if (app->settings_selected_category >= SETTINGS_CATEGORY_COUNT)
        app->settings_selected_category = 0;
    const welcome_settings_category_t *category =
        &g_settings_categories[app->settings_selected_category];
    printf("Settings category opened index=%u page=%u\n",
           app->settings_selected_category, category->page);
    fflush(stdout);
    app->settings_page = category->page;
    app->settings_category_directory = 0;
    app->settings_category_controls = 0;
    if (category->page == SETTINGS_PAGE_UNIMPLEMENTED) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "NOT IMPLEMENTED");
    } else {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "PARTIAL SETTINGS");
    }
}

static void welcome_settings_open_controls(welcome_app_t *app) {
    if (!app || app->settings_category_directory ||
        app->settings_page >= SETTINGS_PAGE_UNIMPLEMENTED)
        return;
    app->settings_category_controls = 1;
    welcome_settings_page_refresh(app);
}

static void welcome_settings_go_back(welcome_app_t *app) {
    if (!app || !app->settings_mode) return;
    app->sideload_confirm_pending = 0;
    app->installed_remove_pending = 0;
    if (app->settings_category_directory) return;
    if (app->settings_category_controls) {
        app->settings_category_controls = 0;
    } else {
        app->settings_category_directory = 1;
    }
}

static int welcome_settings_clear_clipboard(welcome_app_t *app) {
    if (!app || !app->settings_mode || !app->control_device) {
        if (app)
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "CLIPBOARD SERVICE OFFLINE");
        return -1;
    }
    ext_data_control_device_v1_set_selection(app->control_device, NULL);
    ext_data_control_device_v1_set_primary_selection(
        app->control_device, NULL);
    if (wl_display_roundtrip(app->display) < 0) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "CLIPBOARD CLEAR FAILED");
        return -1;
    }
    if (app->control_selection_offer || app->control_primary_offer) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "CLIPBOARD CLEAR FAILED");
        return -1;
    }
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             "CLIPBOARD CLEARED");
    puts("Settings Clipboard: cleared regular and primary selections without serial PASS");
    fflush(stdout);
    return 0;
}

/* ------------------------------------------------ modern Settings shell */

static void welcome_settings_modern_fill_view(welcome_app_t *app,
                                              os_settings_modern_view_t *view) {
    static char hash_text[65];
    static char shortcut_key_text[24];
    if (!app || !view) return;
    memset(view, 0, sizeof(*view));
    view->width = app->width;
    view->height = app->height;
    view->dark = (app->dwm_dark_known && !app->dwm_dark) ? 0 : 1;
    view->accent_id = app->desktop_accent_known ? app->desktop_accent
                                                : OS_DESKTOP_ACCENT_BLUE;
    view->selected_category = app->settings_selected_category;
    if (view->selected_category >= SETTINGS_CATEGORY_COUNT)
        view->selected_category = 0;
    view->pane = app->settings_pane;
    view->nav_scroll = app->settings_nav_scroll;
    view->content_scroll = app->settings_content_scroll;
    view->search_active = app->settings_search_active;
    view->search_query = app->settings_search;
    view->search_selected = app->settings_search_selected;
    view->status = app->desktop_status;
    view->theme_known = app->dwm_theme_known;
    view->theme = app->dwm_theme;
    view->dwm_dark_known = app->dwm_dark_known;
    view->dwm_dark = app->dwm_dark;
    view->accent_known = app->desktop_accent_known;
    view->accent = app->desktop_accent;
    view->wallpaper_known = 1;
    view->wallpaper = app->wallpaper_id;
    view->wallpaper_custom = app->wallpaper_custom;
    view->dock_visibility_known = app->dock_visibility_known;
    view->dock_visible = app->dock_visible;
    view->dock_auto_hide_known = app->dock_auto_hide_known;
    view->dock_auto_hide = app->dock_auto_hide;
    view->audio_volume_known = app->audio_volume_known;
    view->audio_volume = app->audio_volume;
    view->audio_state_known = app->audio_state_known &&
        app->audio_output_format != 0;
    view->display_known = app->display_mode_known;
    view->display_mode_count = app->display_mode_count;
    view->display_current_index = app->display_current_mode_index;
    view->display_selected_index = app->display_selected_mode_index;
    view->display_mode_width = app->display_mode_width;
    view->display_mode_height = app->display_mode_height;
    view->display_mode_refresh_millihz = app->display_mode_refresh_millihz;
    view->pointer_known = 1;
    view->pointer_acceleration_known = app->pointer_acceleration_known;
    view->pointer_speed_percent = app->pointer_speed_percent;
    view->pointer_scroll_speed_percent = app->pointer_scroll_speed_percent;
    view->pointer_primary_button = app->pointer_primary_button;
    view->pointer_double_click_ms = app->pointer_double_click_ms;
    view->pointer_style = app->pointer_style;
    view->pointer_acceleration = app->pointer_acceleration;
    view->cursor_size_percent = app->cursor_size_percent;
    view->keyboard_layout = app->keyboard_layout;
    view->keyboard_repeat_rate_hz = app->keyboard_repeat_rate_hz;
    view->keyboard_repeat_delay_ms = app->keyboard_repeat_delay_ms;
    view->input_language_known = app->input_language_known;
    view->input_language = app->input_language;
    view->input_language_pending = app->input_language_pending;
    view->language_query = app->language_query;
    view->language_search_active = app->language_search_active;
    view->ime_preferences_known = app->ime_preferences_known;
    view->ime_page_size = app->ime_page_size;
    view->ime_preferences_flags = app->ime_preferences_flags;
    view->ime_user_dictionary_count = app->ime_user_dictionary_count;
    view->time_format_known = app->time_format_known;
    view->time_format = app->time_format;
    view->window_snap_known = app->window_snap_known;
    view->window_snap_distance = app->window_snap_distance;
    view->active_workspace = app->active_workspace;
    view->workspace_count = OS_DESKTOP_WORKSPACE_COUNT_V1;
    view->desktop_target_count = app->desktop_target_count;
    view->desktop_selection_index = app->desktop_selection_index;
    view->desktop_target_title = app->desktop_target_title;
    view->desktop_target_workspace = app->desktop_target_workspace;
    view->has_desktop_target = app->desktop_target_window != 0;
    view->storage_data_known =
        app->storage_volumes[OS_DESKTOP_STORAGE_VOLUME_DATA].available;
    view->storage_data_total =
        app->storage_volumes[OS_DESKTOP_STORAGE_VOLUME_DATA].total_bytes;
    view->storage_data_available =
        app->storage_volumes[OS_DESKTOP_STORAGE_VOLUME_DATA].available_bytes;
    view->storage_ext_known =
        app->storage_volumes[OS_DESKTOP_STORAGE_VOLUME_EXT].available;
    view->storage_ext_total =
        app->storage_volumes[OS_DESKTOP_STORAGE_VOLUME_EXT].total_bytes;
    view->storage_ext_available =
        app->storage_volumes[OS_DESKTOP_STORAGE_VOLUME_EXT].available_bytes;
    view->info_memory_known = app->system_info.memory_available;
    view->info_total_memory = app->system_info.total_memory_bytes;
    view->info_available_memory = app->system_info.available_memory_bytes;
    view->info_display_known = app->system_info.display_available;
    view->info_display_width = app->system_info.display_width;
    view->info_display_height = app->system_info.display_height;
    view->info_abi_known = app->system_info.abi_available;
    view->info_abi_major = app->system_info.kernel_abi_major;
    view->info_abi_minor = app->system_info.kernel_abi_minor;
    view->info_architecture = app->system_info.architecture;
    view->info_arch_name = app->system_info.architecture ==
            OS_LINUX_SYSTEM_ARCH_X86_64 ? "x86_64"
        : app->system_info.architecture == OS_LINUX_SYSTEM_ARCH_AARCH64
            ? "aarch64" : "Unavailable";
    view->info_online_cpus = app->system_info.online_cpu_count;
    view->session_lock_known = app->session_lock_known;
    view->session_lock_state = app->session_lock_state;
    view->account_info_known = app->account_info_known && app->account_state_known;
    view->account_flags = app->account_flags;
    view->account_username = app->account_username;
    view->account_display_name = app->account_display_name;
    uint32_t driver_count = app->driver_count;
    if (driver_count > OS_SETTINGS_MAX_DRIVERS)
        driver_count = OS_SETTINGS_MAX_DRIVERS;
    view->driver_count = driver_count;
    view->driver_selected = app->driver_selected;
    for (uint32_t i = 0; i < driver_count; ++i) {
        view->driver_items[i].title = app->driver_names[i];
        view->driver_items[i].detail =
            (app->driver_state_flags[i] & OS_DRIVER_MANAGER_ENTRY_RUNNING)
                ? "Running" : "Stopped";
        view->driver_items[i].selected = i == app->driver_selected;
    }
    uint32_t app_count = app->settings_app_count;
    if (app_count > OS_BUILTIN_APP_COUNT) app_count = OS_BUILTIN_APP_COUNT;
    if (app_count > OS_SETTINGS_MAX_APPS) app_count = OS_SETTINGS_MAX_APPS;
    view->app_count = app_count;
    view->app_selected = app->selected_app_index;
    for (uint32_t i = 0; i < app_count; ++i) {
        view->app_items[i].title = g_builtin_apps[i].display_name;
        view->app_items[i].detail = g_builtin_apps[i].application_id;
        view->app_items[i].selected = i == app->selected_app_index;
    }
    if (app->selected_app_index < app->settings_app_count) {
        view->permission_declared =
            app->settings_app_network_declared[app->selected_app_index];
        view->permission_granted =
            app->settings_app_network_granted[app->selected_app_index];
    }
    view->clipboard_ready = app->control_device != NULL;
    view->clipboard_selection = app->control_selection_available;
    view->clipboard_primary = app->control_primary_selection_available;
    view->sideload_ready = app->sideload_ready;
    view->sideload_installed = app->sideload_installed;
    view->sideload_confirm_pending = app->sideload_confirm_pending;
    view->sideload_remove_pending = app->installed_remove_pending;
    view->sideload_name = app->sideload_display_name;
    view->sideload_application_id = app->sideload_application_id;
    view->sideload_elf_size = app->sideload_elf_size;
    static const char hex_digits[] = "0123456789abcdef";
    for (uint32_t i = 0; i < 32U; ++i) {
        hash_text[i * 2U] = hex_digits[(app->sideload_elf_sha256[i] >> 4) & 15U];
        hash_text[i * 2U + 1U] = hex_digits[app->sideload_elf_sha256[i] & 15U];
    }
    hash_text[64] = '\0';
    view->sideload_sha256 = hash_text;
    uint32_t installed_count = app->installed_app_count;
    if (installed_count > OS_SETTINGS_MAX_INSTALLED)
        installed_count = OS_SETTINGS_MAX_INSTALLED;
    view->installed_count = installed_count;
    view->installed_selected = app->installed_selected;
    for (uint32_t i = 0; i < installed_count; ++i) {
        view->installed_items[i].title = app->installed_application_ids[i];
        view->installed_items[i].detail = "Installed developer application";
        view->installed_items[i].selected = i == app->installed_selected;
    }
    view->handler_known = app->handler_known;
    view->handler_type = app->handler_type;
    const os_builtin_app_entry_v1_t *handler = desktop_handler_by_id(
        g_builtin_apps, OS_BUILTIN_APP_COUNT, app->handler_type,
        app->handler_entry_id, NULL);
    view->handler_app_name = handler ? handler->display_name : "";
    view->shortcut_known = app->shortcut_known;
    view->shortcut_slot = app->shortcut_slot;
    view->shortcut_key = app->shortcut_key;
    view->shortcut_modifiers = app->shortcut_modifiers;
    view->shortcut_locked = app->shortcut_slot == DESKTOP_SHORTCUT_LOCK_SLOT;
    view->shortcut_action_name =
        welcome_shortcut_action_name(app->shortcut_slot);
    view->shortcut_key_name = welcome_shortcut_key_name(app->shortcut_key,
        shortcut_key_text, sizeof(shortcut_key_text));
}

static void welcome_settings_modern_ensure_visible(welcome_app_t *app) {
    if (!app || !app->settings_modern_ui) return;
    os_settings_modern_view_t view;
    welcome_settings_modern_fill_view(app, &view);
    app->settings_nav_scroll = os_settings_nav_scroll_for_selection(
        &view, app->settings_nav_scroll);
    printf("Settings modern nav scroll=%u selected=%u source=ensure\n",
           app->settings_nav_scroll, app->settings_selected_category);
    fflush(stdout);
}

static void welcome_settings_modern_paint(welcome_app_t *app) {
    if (!app || !app->settings_modern_ui || !app->buffer ||
        !app->buffer->pixels)
        return;
    os_settings_modern_view_t view;
    welcome_settings_modern_fill_view(app, &view);
    os_settings_modern_render(&view, app->buffer->pixels);
}

static void welcome_settings_modern_show(welcome_app_t *app,
                                         uint32_t category) {
    if (!app || !app->settings_modern_ui) return;
    if (category >= SETTINGS_CATEGORY_COUNT) category = 0;
    app->settings_selected_category = category;
    app->settings_content_scroll = 0;
    welcome_settings_category_open(app);
    if (app->settings_page != SETTINGS_PAGE_UNIMPLEMENTED)
        (void)welcome_settings_page_refresh(app);
    if (app->settings_page == SETTINGS_PAGE_WINDOW_BEHAVIOR) {
        (void)welcome_session_refresh(app, 0);
        (void)welcome_workspace_request(
            app, OS_DESKTOP_OP_GET_WORKSPACE_STATE, 0, 0);
    }
    welcome_settings_modern_ensure_visible(app);
}

static void welcome_settings_modern_open(welcome_app_t *app,
                                         uint32_t category) {
    if (!app || !app->settings_modern_ui) return;
    app->settings_pane = 1;
    app->settings_search_active = 0;
    app->settings_search[0] = '\0';
    app->settings_search_selected = 0;
    app->language_search_active = 0;
    app->language_query[0] = '\0';
    welcome_settings_modern_show(app, category);
}

static void welcome_settings_modern_start(welcome_app_t *app) {
    if (!app || !app->settings_modern_ui) return;
    app->settings_pane = 0;
    app->settings_nav_scroll = 0;
    app->settings_content_scroll = 0;
    app->settings_search_active = 0;
    app->settings_search[0] = '\0';
    app->settings_search_selected = 0;
    app->language_search_active = 0;
    app->language_query[0] = '\0';
    app->input_language_known = 0;
    app->input_language = 0;
    app->input_language_pending = 0;
    welcome_settings_modern_show(app, 0);
    app->settings_modern_start_pending = 0;
}

static uint32_t welcome_settings_permission_capability(int32_t permission) {
    switch (permission) {
    case OS_SETTINGS_PERM_NETWORK_CONNECT:
        return OS_APP_CAPABILITY_NETWORK_CONNECT;
    case OS_SETTINGS_PERM_NETWORK_LISTEN:
        return OS_APP_CAPABILITY_NETWORK_LISTEN;
    case OS_SETTINGS_PERM_PRINTER:
        return OS_APP_CAPABILITY_PRINTER_SUBMIT;
    case OS_SETTINGS_PERM_NOTIFICATION:
        return OS_APP_CAPABILITY_NOTIFICATION_SEND;
    default:
        return 0;
    }
}

static void welcome_settings_modern_command(welcome_app_t *app,
                                            uint32_t command, int32_t arg) {
    if (!app || !app->settings_modern_ui) return;
    if (command != OS_SETTINGS_CMD_RESTART &&
        command != OS_SETTINGS_CMD_POWER_OFF)
        app->power_confirm_action = 0;
    switch (command) {
    case OS_SETTINGS_CMD_SELECT_CATEGORY:
        welcome_settings_modern_open(app, (uint32_t)arg);
        break;
    case OS_SETTINGS_CMD_SEARCH_FOCUS:
        app->settings_search_active = 1;
        break;
    case OS_SETTINGS_CMD_SEARCH_CLEAR:
        app->settings_search[0] = '\0';
        app->settings_search_selected = 0;
        app->settings_nav_scroll = 0;
        app->settings_search_active = 1;
        welcome_settings_modern_ensure_visible(app);
        break;
    case OS_SETTINGS_CMD_BACK:
        app->settings_pane = 0;
        app->settings_content_scroll = 0;
        app->settings_search_active = 0;
        app->language_search_active = 0;
        app->language_query[0] = '\0';
        welcome_settings_modern_ensure_visible(app);
        break;
    case OS_SETTINGS_CMD_THEME_SET:
        (void)welcome_dwm_theme_request(app, OS_DESKTOP_OP_SET_DWM_THEME,
                                        (uint32_t)arg);
        break;
    case OS_SETTINGS_CMD_DARK_SET:
        (void)welcome_dwm_dark_request(app, OS_DESKTOP_OP_SET_DWM_DARK, arg);
        break;
    case OS_SETTINGS_CMD_ACCENT_SET:
        (void)welcome_accent_request(app, OS_DESKTOP_OP_SET_ACCENT,
                                     (uint32_t)arg);
        break;
    case OS_SETTINGS_CMD_WALLPAPER_SET:
        (void)welcome_wallpaper_request(app, OS_DESKTOP_OP_SET_WALLPAPER,
                                        (uint32_t)arg);
        break;
    case OS_SETTINGS_CMD_DOCK_VISIBLE_SET:
        (void)welcome_dock_visibility_request(
            app, OS_DESKTOP_OP_SET_DOCK_VISIBILITY, (uint32_t)arg);
        break;
    case OS_SETTINGS_CMD_DOCK_AUTO_HIDE_SET:
        (void)welcome_dock_auto_hide_request(
            app, OS_DESKTOP_OP_SET_DOCK_AUTO_HIDE, (uint32_t)arg);
        break;
    case OS_SETTINGS_CMD_AUDIO_VOLUME_STEP:
        (void)welcome_audio_volume_adjust(app, arg < 0 ? -1 : 1);
        break;
    case OS_SETTINGS_CMD_AUDIO_TEST:
        (void)welcome_audio_test_output(app);
        break;
    case OS_SETTINGS_CMD_DISPLAY_STEP:
        (void)welcome_display_mode_select(app, arg < 0 ? -1 : 1);
        break;
    case OS_SETTINGS_CMD_DISPLAY_APPLY:
        (void)welcome_display_mode_apply(app);
        break;
    case OS_SETTINGS_CMD_POINTER_SPEED_STEP:
        (void)welcome_pointer_speed_step(app, arg < 0 ? -1 : 1);
        break;
    case OS_SETTINGS_CMD_POINTER_ACCEL_SET:
        (void)welcome_pointer_extra_request(app,
            OS_DESKTOP_OP_SET_POINTER_ACCELERATION,
            arg ? OS_DESKTOP_POINTER_ACCELERATION_ON
                : OS_DESKTOP_POINTER_ACCELERATION_OFF);
        break;
    case OS_SETTINGS_CMD_POINTER_SCROLL_STEP:
        (void)welcome_pointer_scroll_step(app, arg < 0 ? -1 : 1);
        break;
    case OS_SETTINGS_CMD_POINTER_PRIMARY_SET:
        (void)welcome_pointer_extra_request(
            app, OS_DESKTOP_OP_SET_PRIMARY_BUTTON,
            arg ? OS_DESKTOP_POINTER_PRIMARY_RIGHT
                : OS_DESKTOP_POINTER_PRIMARY_LEFT);
        break;
    case OS_SETTINGS_CMD_POINTER_DOUBLE_STEP:
        (void)welcome_pointer_double_click_step(app, arg < 0 ? -1 : 1);
        break;
    case OS_SETTINGS_CMD_POINTER_STYLE_SET:
        (void)welcome_pointer_extra_request(
            app, OS_DESKTOP_OP_SET_POINTER_STYLE, (uint32_t)arg);
        break;
    case OS_SETTINGS_CMD_CURSOR_SIZE_STEP:
        (void)welcome_cursor_size_step(app, arg < 0 ? -1 : 1);
        break;
    case OS_SETTINGS_CMD_KEYBOARD_LAYOUT_SET:
        (void)welcome_keyboard_layout_request(
            app, OS_DESKTOP_OP_SET_KEYBOARD_LAYOUT, (uint32_t)arg);
        break;
    case OS_SETTINGS_CMD_KEYBOARD_REPEAT_STEP:
        (void)welcome_keyboard_repeat_step(app, arg < 0 ? -1 : arg > 0 ? 1 : 0);
        break;
    case OS_SETTINGS_CMD_TIME_FORMAT_SET:
        (void)welcome_time_format_request(
            app, OS_DESKTOP_OP_SET_TIME_FORMAT, (uint32_t)arg);
        break;
    case OS_SETTINGS_CMD_WINDOW_SNAP_STEP:
        welcome_window_snap_step(app, arg < 0 ? -1 : arg > 0 ? 1 : 0);
        break;
    case OS_SETTINGS_CMD_WORKSPACE_STEP:
        (void)welcome_workspace_request(
            app, OS_DESKTOP_OP_SWITCH_WORKSPACE, arg < 0 ? -1 : 1, 0);
        break;
    case OS_SETTINGS_CMD_WINDOW_STEP:
        if (app->desktop_target_count) {
            uint32_t count = app->desktop_target_count;
            app->desktop_selection_index = arg < 0
                ? (app->desktop_selection_index + count - 1U) % count
                : (app->desktop_selection_index + 1U) % count;
            (void)welcome_session_refresh(app, 0);
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "WINDOW SELECTED");
        } else {
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "NO WINDOW AVAILABLE");
        }
        break;
    case OS_SETTINGS_CMD_WINDOW_MOVE:
        if (app->desktop_target_window)
            (void)welcome_workspace_request(app,
                OS_DESKTOP_OP_MOVE_WINDOW_TO_NEXT_WORKSPACE, 0,
                app->desktop_target_window);
        else
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "NO WINDOW SELECTED");
        break;
    case OS_SETTINGS_CMD_STORAGE_REFRESH:
        (void)welcome_settings_storage_refresh(app);
        break;
    case OS_SETTINGS_CMD_SYSTEM_INFO_REFRESH:
        (void)welcome_settings_system_info_refresh(app);
        break;
    case OS_SETTINGS_CMD_DRIVER_SELECT:
        if (app->driver_count) {
            app->driver_selected = (uint32_t)arg % app->driver_count;
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "DRIVER SELECTED");
        }
        break;
    case OS_SETTINGS_CMD_DRIVER_START:
        (void)welcome_driver_lifecycle(app, OS_DRIVER_MANAGER_OP_START);
        break;
    case OS_SETTINGS_CMD_DRIVER_STOP:
        (void)welcome_driver_lifecycle(app, OS_DRIVER_MANAGER_OP_STOP);
        break;
    case OS_SETTINGS_CMD_DRIVER_REFRESH:
        (void)welcome_driver_refresh(app);
        break;
    case OS_SETTINGS_CMD_APP_SELECT:
        if (app->settings_app_count) {
            app->selected_app_index = (uint32_t)arg %
                app->settings_app_count;
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "APP SELECTED");
        }
        break;
    case OS_SETTINGS_CMD_PERMISSION_TOGGLE: {
        uint32_t capability = welcome_settings_permission_capability(arg);
        if (capability &&
            app->selected_app_index < app->settings_app_count)
            (void)welcome_settings_permission_toggle(app, capability);
        break;
    }
    case OS_SETTINGS_CMD_APP_REFRESH:
        (void)welcome_settings_catalog_refresh(app);
        (void)welcome_settings_last_app_refresh(app);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "APP LIST REFRESHED");
        break;
    case OS_SETTINGS_CMD_CLIPBOARD_CLEAR:
        (void)welcome_settings_clear_clipboard(app);
        break;
    case OS_SETTINGS_CMD_CLIPBOARD_TEST:
        app->control_test_requested = 1;
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "CLIPBOARD TEST QUEUED");
        break;
    case OS_SETTINGS_CMD_SIDELOAD_INSTALL:
        welcome_settings_sideload_install_action(app);
        break;
    case OS_SETTINGS_CMD_SIDELOAD_SELECT:
        app->sideload_confirm_pending = 0;
        app->installed_remove_pending = 0;
        if (app->installed_app_count) {
            app->installed_selected = (uint32_t)arg %
                app->installed_app_count;
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "INSTALLED APP SELECTED");
        }
        break;
    case OS_SETTINGS_CMD_SIDELOAD_LAUNCH:
        (void)welcome_settings_sideload_launch(app);
        break;
    case OS_SETTINGS_CMD_SIDELOAD_REMOVE:
        welcome_settings_sideload_remove_action(app);
        break;
    case OS_SETTINGS_CMD_HANDLER_TYPE_STEP:
        welcome_handler_control(app, arg < 0 ? 4U : 5U);
        break;
    case OS_SETTINGS_CMD_HANDLER_APP_STEP:
        welcome_handler_control(app, arg < 0 ? 0U : 1U);
        break;
    case OS_SETTINGS_CMD_HANDLER_APPLY:
        welcome_handler_control(app, 2U);
        break;
    case OS_SETTINGS_CMD_HANDLER_RESET:
        welcome_handler_control(app, 3U);
        break;
    case OS_SETTINGS_CMD_SHORTCUT_SLOT_STEP:
        welcome_shortcut_control(app, arg < 0 ? 0U : 1U);
        break;
    case OS_SETTINGS_CMD_SHORTCUT_KEY_STEP:
        welcome_shortcut_control(app, arg < 0 ? 2U : 3U);
        break;
    case OS_SETTINGS_CMD_SHORTCUT_MODIFIER:
        if (arg >= 0 && arg < 4)
            welcome_shortcut_control(app, 4U + (unsigned)arg);
        break;
    case OS_SETTINGS_CMD_SHORTCUT_APPLY:
        welcome_shortcut_control(app, 8U);
        break;
    case OS_SETTINGS_CMD_SHORTCUT_CLEAR:
        welcome_shortcut_control(app, 9U);
        break;
    case OS_SETTINGS_CMD_SHORTCUT_RESET:
        welcome_shortcut_control(app, 10U);
        break;
    case OS_SETTINGS_CMD_SESSION_PASSWORD:
        if (app->session_lock_known &&
            (app->session_lock_state == OS_DESKTOP_SESSION_LOCK_PERSISTENT ||
             app->session_lock_state == OS_DESKTOP_SESSION_LOCK_TEMPORARY))
            (void)welcome_session_password_request(app, 1);
        else
            (void)welcome_session_password_request(app, 0);
        break;
    case OS_SETTINGS_CMD_ACCOUNT_AUTOLOGIN_TOGGLE:
        (void)welcome_account_autologin_set(app,
            (app->account_flags & OS_USER_ACCOUNT_FLAG_AUTOLOGIN) == 0);
        break;
    case OS_SETTINGS_CMD_SIGN_OUT:
        (void)welcome_power_request(app, OS_DESKTOP_POWER_SIGN_OUT);
        break;
    case OS_SETTINGS_CMD_RESTART:
    case OS_SETTINGS_CMD_POWER_OFF: {
        uint32_t action = command == OS_SETTINGS_CMD_RESTART
            ? OS_DESKTOP_POWER_RESTART : OS_DESKTOP_POWER_OFF;
        if (app->power_confirm_action != action) {
            app->power_confirm_action = action;
            snprintf(app->desktop_status, sizeof(app->desktop_status), "%s",
                     action == OS_DESKTOP_POWER_RESTART
                         ? "PRESS RESTART AGAIN TO CONFIRM"
                         : "PRESS POWER OFF AGAIN TO CONFIRM");
        } else {
            app->power_confirm_action = 0;
            (void)welcome_power_request(app, action);
        }
        break;
    }
    case OS_SETTINGS_CMD_INPUT_LANGUAGE_SELECT:
        if (arg >= 0 && (uint32_t)arg < OS_DESKTOP_LANGUAGE_COUNT) {
            app->input_language_pending = (uint32_t)arg;
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "LANGUAGE SELECTED: %s",
                     g_os_desktop_languages[app->input_language_pending].locale);
        }
        break;
    case OS_SETTINGS_CMD_INPUT_LANGUAGE_APPLY:
        if (app->input_language_known)
            (void)welcome_input_language_request(
                app, OS_DESKTOP_OP_SET_INPUT_LANGUAGE,
                app->input_language_pending);
        else
            (void)welcome_input_language_request(
                app, OS_DESKTOP_OP_GET_INPUT_LANGUAGE, 0);
        break;
    case OS_SETTINGS_CMD_LANGUAGE_SEARCH_FOCUS:
        app->language_search_active = 1;
        app->settings_search_active = 0;
        break;
    case OS_SETTINGS_CMD_IME_PAGE_SIZE_STEP: {
        uint32_t page = app->ime_page_size ? app->ime_page_size
                                           : OS_DESKTOP_IME_PAGE_SIZE_DEFAULT;
        if (arg < 0)
            page = page <= OS_DESKTOP_IME_PAGE_SIZE_MIN
                ? OS_DESKTOP_IME_PAGE_SIZE_MAX : page - 2U;
        else
            page = page >= OS_DESKTOP_IME_PAGE_SIZE_MAX
                ? OS_DESKTOP_IME_PAGE_SIZE_MIN : page + 2U;
        (void)welcome_ime_preferences_request(
            app, OS_DESKTOP_OP_SET_IME_PREFERENCES, page,
            app->ime_preferences_flags);
        break;
    }
    case OS_SETTINGS_CMD_IME_FULLWIDTH_TOGGLE:
        (void)welcome_ime_preferences_request(
            app, OS_DESKTOP_OP_SET_IME_PREFERENCES, app->ime_page_size,
            app->ime_preferences_flags ^ OS_DESKTOP_IME_PREF_FULLWIDTH);
        break;
    case OS_SETTINGS_CMD_IME_PUNCTUATION_TOGGLE:
        (void)welcome_ime_preferences_request(
            app, OS_DESKTOP_OP_SET_IME_PREFERENCES, app->ime_page_size,
            app->ime_preferences_flags ^ OS_DESKTOP_IME_PREF_PUNCTUATION);
        break;
    case OS_SETTINGS_CMD_IME_SHOW_CANDIDATES_TOGGLE:
        (void)welcome_ime_preferences_request(
            app, OS_DESKTOP_OP_SET_IME_PREFERENCES, app->ime_page_size,
            app->ime_preferences_flags ^ OS_DESKTOP_IME_PREF_SHOW_CANDIDATES);
        break;
    case OS_SETTINGS_CMD_IME_USER_DICTIONARY_TOGGLE:
        (void)welcome_ime_preferences_request(
            app, OS_DESKTOP_OP_SET_IME_PREFERENCES, app->ime_page_size,
            app->ime_preferences_flags ^ OS_DESKTOP_IME_PREF_USER_DICTIONARY);
        break;
    case OS_SETTINGS_CMD_IME_USER_DICTIONARY_CLEAR:
        (void)welcome_ime_preferences_request(
            app, OS_DESKTOP_OP_CLEAR_IME_USER_DICTIONARY, 0, 0);
        break;
    default:
        break;
    }
}

static void welcome_settings_modern_pointer_event(welcome_app_t *app) {
    if (!app || !app->settings_modern_ui) return;
    os_settings_modern_view_t view;
    welcome_settings_modern_fill_view(app, &view);
    int32_t argument = 0;
    os_settings_command_t command = os_settings_modern_pointer(&view,
        app->pointer_x, app->pointer_y, &argument);
    if (command != OS_SETTINGS_CMD_NONE)
        welcome_settings_modern_command(app, (uint32_t)command, argument);
}

static void welcome_settings_modern_highlight(welcome_app_t *app,
                                              uint32_t category) {
    if (!app) return;
    if (category >= SETTINGS_CATEGORY_COUNT) category = 0;
    if (app->width >= 840U) {
        welcome_settings_modern_show(app, category);
    } else {
        app->settings_selected_category = category;
        app->settings_pane = 0;
        welcome_settings_modern_ensure_visible(app);
    }
}

static int welcome_settings_is_language_page(const welcome_app_t *app) {
    if (!app || app->settings_selected_category >= SETTINGS_CATEGORY_COUNT)
        return 0;
    uint8_t panel = g_settings_categories[app->settings_selected_category].panel;
    return panel == OS_SETTINGS_PANEL_LANGUAGE ||
           panel == OS_SETTINGS_PANEL_INPUT_METHOD;
}

static int welcome_settings_is_input_method_page(const welcome_app_t *app) {
    if (!app || app->settings_selected_category >= SETTINGS_CATEGORY_COUNT)
        return 0;
    return g_settings_categories[app->settings_selected_category].panel ==
           OS_SETTINGS_PANEL_INPUT_METHOD;
}

static int welcome_settings_modern_key(welcome_app_t *app, uint32_t key) {
    if (!app || !app->settings_modern_ui) return 0;
    os_settings_modern_view_t view;
    welcome_settings_modern_fill_view(app, &view);
    os_settings_layout_t layout;
    os_settings_layout(&view, &layout);
    if (app->language_search_active) {
        if (key == 1U) {
            if (app->language_query[0]) {
                app->language_query[0] = '\0';
                app->settings_content_scroll = 0;
            } else {
                app->language_search_active = 0;
            }
            return 1;
        }
        if (key == 14U) {
            size_t length = strlen(app->language_query);
            if (length) {
                app->language_query[length - 1U] = '\0';
                app->settings_content_scroll = 0;
            }
            return 1;
        }
        if (key == 28U || key == 96U) {
            app->language_search_active = 0;
            return 1;
        }
        if (!app->control_down && !app->alt_down) {
            char ch = welcome_key_character(key, app->shift_down,
                                            app->caps_locked);
            if (ch >= 32 && ch < 127) {
                size_t length = strlen(app->language_query);
                if (length + 1U < sizeof(app->language_query)) {
                    app->language_query[length] = ch;
                    app->language_query[length + 1U] = '\0';
                    app->settings_content_scroll = 0;
                }
            }
            return 1;
        }
        return 1;
    }
    if (app->control_down && welcome_settings_is_language_page(app)) {
        if (key == 103U || key == 108U) {
            uint32_t selected = app->input_language_pending;
            if (selected >= OS_DESKTOP_LANGUAGE_COUNT) selected = 0;
            for (uint32_t attempt = 0; attempt < OS_DESKTOP_LANGUAGE_COUNT;
                 ++attempt) {
                selected = key == 103U
                    ? (selected + OS_DESKTOP_LANGUAGE_COUNT - 1U) %
                          OS_DESKTOP_LANGUAGE_COUNT
                    : (selected + 1U) % OS_DESKTOP_LANGUAGE_COUNT;
                if (os_desktop_language_matches(
                        &g_os_desktop_languages[selected],
                        app->language_query))
                    break;
            }
            app->input_language_pending = selected;
            return 1;
        }
        if (key == 28U || key == 96U) {
            if (app->input_language_known)
                (void)welcome_input_language_request(
                    app, OS_DESKTOP_OP_SET_INPUT_LANGUAGE,
                    app->input_language_pending);
            return 1;
        }
        if (key == 33U || key == 53U) {
            app->language_search_active = 1;
            app->settings_search_active = 0;
            return 1;
        }
        if (welcome_settings_is_input_method_page(app) &&
            app->ime_preferences_known && key >= 2U && key <= 7U) {
            uint32_t command = 0;
            int32_t argument = 0;
            switch (key) {
            case 2U: command = OS_SETTINGS_CMD_IME_FULLWIDTH_TOGGLE; break;
            case 3U: command = OS_SETTINGS_CMD_IME_PUNCTUATION_TOGGLE; break;
            case 4U: command = OS_SETTINGS_CMD_IME_SHOW_CANDIDATES_TOGGLE; break;
            case 5U: command = OS_SETTINGS_CMD_IME_USER_DICTIONARY_TOGGLE; break;
            case 6U: command = OS_SETTINGS_CMD_IME_PAGE_SIZE_STEP; argument = 1; break;
            case 7U: command = OS_SETTINGS_CMD_IME_USER_DICTIONARY_CLEAR; break;
            default: break;
            }
            if (command) {
                welcome_settings_modern_command(app, command, argument);
                return 1;
            }
        }
    }
    if (app->settings_search_active) {
        if (key == 1U) {
            if (app->settings_search[0]) {
                app->settings_search[0] = '\0';
                app->settings_search_selected = 0;
                app->settings_nav_scroll = 0;
                welcome_settings_modern_ensure_visible(app);
            } else {
                app->settings_search_active = 0;
            }
            return 1;
        }
        if (key == 14U) {
            size_t length = strlen(app->settings_search);
            if (length) {
                app->settings_search[length - 1U] = '\0';
                app->settings_search_selected = 0;
                app->settings_nav_scroll = 0;
                welcome_settings_modern_ensure_visible(app);
            }
            return 1;
        }
        if (key == 28U) {
            if (app->settings_search[0]) {
                uint8_t results[SETTINGS_CATEGORY_COUNT];
                uint32_t count = os_settings_search(app->settings_search,
                    results, SETTINGS_CATEGORY_COUNT);
                if (count) {
                    uint32_t selected = app->settings_search_selected;
                    if (selected >= count) selected = 0;
                    welcome_settings_modern_open(app, results[selected]);
                }
            } else {
                welcome_settings_modern_open(app,
                    app->settings_selected_category);
            }
            return 1;
        }
        if (key == 103U || key == 108U) {
            if (app->settings_search[0]) {
                uint8_t results[SETTINGS_CATEGORY_COUNT];
                uint32_t count = os_settings_search(app->settings_search,
                    results, SETTINGS_CATEGORY_COUNT);
                if (count) {
                    if (key == 103U)
                        app->settings_search_selected =
                            app->settings_search_selected
                                ? app->settings_search_selected - 1U
                                : count - 1U;
                    else
                        app->settings_search_selected =
                            (app->settings_search_selected + 1U) % count;
                    welcome_settings_modern_ensure_visible(app);
                }
            } else {
                uint32_t position = os_settings_nav_order_position(
                    app->settings_selected_category);
                if (key == 103U)
                    position = position ? position - 1U
                                        : OS_SETTINGS_NAV_ORDER_COUNT - 1U;
                else
                    position = (position + 1U) % OS_SETTINGS_NAV_ORDER_COUNT;
                welcome_settings_modern_highlight(app,
                    g_os_settings_nav_order[position]);
            }
            return 1;
        }
        if (key == 102U || key == 107U) {
            if (app->settings_search[0]) {
                uint8_t results[SETTINGS_CATEGORY_COUNT];
                uint32_t count = os_settings_search(app->settings_search,
                    results, SETTINGS_CATEGORY_COUNT);
                if (count) {
                    app->settings_search_selected = key == 102U ? 0 : count - 1U;
                    welcome_settings_modern_ensure_visible(app);
                }
            } else {
                welcome_settings_modern_highlight(app,
                    g_os_settings_nav_order[key == 102U ? 0
                        : OS_SETTINGS_NAV_ORDER_COUNT - 1U]);
            }
            return 1;
        }
        if (!app->control_down && !app->alt_down) {
            char ch = welcome_key_character(key, app->shift_down,
                                            app->caps_locked);
            if (ch >= 32 && ch < 127) {
                size_t length = strlen(app->settings_search);
                if (length + 1U < sizeof(app->settings_search)) {
                    app->settings_search[length] = ch;
                    app->settings_search[length + 1U] = '\0';
                    app->settings_search_selected = 0;
                    app->settings_nav_scroll = 0;
                    welcome_settings_modern_ensure_visible(app);
                }
                return 1;
            }
        }
        return 1;
    }
    if (key == 53U || (app->control_down && key == 33U)) {
        app->settings_search_active = 1;
        return 1;
    }
    if (key == 103U || key == 108U) {
        uint32_t position = os_settings_nav_order_position(
            app->settings_selected_category);
        if (key == 103U)
            position = position ? position - 1U
                                : OS_SETTINGS_NAV_ORDER_COUNT - 1U;
        else
            position = (position + 1U) % OS_SETTINGS_NAV_ORDER_COUNT;
        welcome_settings_modern_highlight(app, g_os_settings_nav_order[position]);
        return 1;
    }
    if (key == 102U || key == 107U) {
        welcome_settings_modern_highlight(app, g_os_settings_nav_order[
            key == 102U ? 0 : OS_SETTINGS_NAV_ORDER_COUNT - 1U]);
        return 1;
    }
    if (key == 28U) {
        if (!layout.two_pane && app->settings_pane == 0)
            welcome_settings_modern_open(app,
                app->settings_selected_category);
        else
            (void)welcome_settings_page_refresh(app);
        return 1;
    }
    if (key == 1U) {
        if (!layout.two_pane && app->settings_pane == 1) {
            app->settings_pane = 0;
            app->settings_content_scroll = 0;
            app->settings_search_active = 0;
            welcome_settings_modern_ensure_visible(app);
        }
        return 1;
    }
    if (key == 104U || key == 109U) {
        if (!layout.two_pane && app->settings_pane == 0) {
            uint32_t maximum = os_settings_nav_scroll_max(&view);
            uint32_t step = layout.list_h > 56 ? (uint32_t)layout.list_h - 56U
                                               : 56U;
            uint32_t scroll = app->settings_nav_scroll;
            if (key == 104U)
                scroll = scroll > step ? scroll - step : 0;
            else
                scroll = scroll + step < maximum ? scroll + step : maximum;
            app->settings_nav_scroll = scroll;
        } else if (layout.content_visible) {
            os_settings_content_layout_t content;
            os_settings_content_layout(&view, &layout, &content);
            uint32_t maximum = os_settings_modern_page_scroll_max(&view);
            uint32_t step = content.body_h > 160
                ? (uint32_t)content.body_h / 4U : 48U;
            uint32_t scroll = app->settings_content_scroll;
            if (key == 104U)
                scroll = scroll > step ? scroll - step : 0;
            else
                scroll = scroll + step < maximum ? scroll + step : maximum;
            app->settings_content_scroll = scroll;
        }
        return 1;
    }
    if (!app->control_down && !app->alt_down) {
        char ch = welcome_key_character(key, app->shift_down,
                                        app->caps_locked);
        if (ch >= 32 && ch < 127 && ch != ' ') {
            app->settings_search_active = 1;
            app->settings_search[0] = ch;
            app->settings_search[1] = '\0';
            app->settings_search_selected = 0;
            app->settings_nav_scroll = 0;
            if (!layout.two_pane && app->settings_pane == 1)
                app->settings_pane = 0;
            welcome_settings_modern_ensure_visible(app);
            return 1;
        }
    }
    return 0;
}

static void welcome_settings_modern_wheel(welcome_app_t *app, int direction) {
    if (!app || !app->settings_modern_ui || direction == 0) return;
    os_settings_modern_view_t view;
    welcome_settings_modern_fill_view(app, &view);
    os_settings_layout_t layout;
    os_settings_layout(&view, &layout);
    int32_t pointer_x = app->pointer_x;
    int32_t pointer_y = app->pointer_y;
    if (layout.nav_visible && pointer_x >= layout.nav_x &&
        pointer_x < layout.nav_x + layout.nav_w &&
        pointer_y >= layout.nav_y &&
        pointer_y < layout.nav_y + layout.nav_h) {
        uint32_t maximum = os_settings_nav_scroll_max(&view);
        int64_t next = (int64_t)app->settings_nav_scroll +
            (direction > 0 ? 56 : -56);
        if (next < 0) next = 0;
        if ((uint64_t)next > maximum) next = maximum;
        app->settings_nav_scroll = (uint32_t)next;
        printf("Settings modern nav scroll=%u selected=%u source=wheel direction=%d pointer=%d,%d\n",
               app->settings_nav_scroll, app->settings_selected_category,
               direction, pointer_x, pointer_y);
        fflush(stdout);
        return;
    }
    if (layout.content_visible) {
        uint32_t maximum = os_settings_modern_page_scroll_max(&view);
        int64_t next = (int64_t)app->settings_content_scroll +
            (direction > 0 ? 72 : -72);
        if (next < 0) next = 0;
        if ((uint64_t)next > maximum) next = maximum;
        app->settings_content_scroll = (uint32_t)next;
    }
}

/* --------------------------------------------- modern File Manager shell */

static uint32_t welcome_file_manager_modern_selected_place(
    const welcome_app_t *app) {
    if (!app) return OS_FM_PLACE_RECENTS;
    if (welcome_file_manager_in_trash(app)) return OS_FM_PLACE_TRASH;
    if (app->file_manager_category != 0U) {
        switch (app->file_manager_category) {
        case OS_FM_CATEGORY_IMAGES: return OS_FM_PLACE_IMAGES;
        case OS_FM_CATEGORY_VIDEOS: return OS_FM_PLACE_VIDEOS;
        case OS_FM_CATEGORY_AUDIO: return OS_FM_PLACE_AUDIO;
        case OS_FM_CATEGORY_DOCUMENTS: return OS_FM_PLACE_DOCUMENTS;
        default: return OS_FM_PLACE_RECENTS;
        }
    }
    if (!strcmp(app->file_manager_path, "/data"))
        return OS_FM_PLACE_STORAGE;
    if (!strcmp(app->file_manager_path, "/ext"))
        return OS_FM_PLACE_EXTERNAL;
    const char *home = welcome_file_manager_trash_home(app);
    if (home) {
        char downloads[FILE_MANAGER_PATH_LIMIT];
        snprintf(downloads, sizeof(downloads), "%s/Downloads", home);
        size_t length = strlen(downloads);
        if (!strncmp(app->file_manager_path, downloads, length) &&
            (app->file_manager_path[length] == '\0' ||
             app->file_manager_path[length] == '/'))
            return OS_FM_PLACE_DOWNLOADS;
    }
    return OS_FM_PLACE_RECENTS;
}

static void welcome_file_manager_modern_fill_view(welcome_app_t *app,
                                                  os_fm_modern_view_t *view) {
    if (!app || !view) return;
    memset(view, 0, sizeof(*view));
    view->width = app->width;
    view->height = app->height;
    view->dark = (app->dwm_dark_known && !app->dwm_dark) ? 0 : 1;
    view->accent_id = app->desktop_accent_known ? app->desktop_accent
                                                : OS_DESKTOP_ACCENT_BLUE;
    view->path = app->file_manager_path;
    view->home_path = welcome_file_manager_trash_home(app);
    view->category = app->file_manager_category;
    view->selected_place = welcome_file_manager_modern_selected_place(app);
    view->search_active = app->file_search_editing;
    view->search_query = app->file_search_query;
    view->search_edit = app->file_search_editing
        ? app->file_search_edit : app->file_search_query;
    view->location_editing = app->file_location_editing;
    view->location_edit = app->file_location_edit;
    view->focus = app->file_selection.focus;
    view->scroll = app->file_manager_modern_scroll;
    view->nav_scroll = app->file_manager_modern_nav_scroll;
    view->grid_view = app->file_manager_icon_view;
    view->sort_label = welcome_file_manager_sort_label(app);
    view->show_hidden = app->file_show_hidden;
    view->data_available = app->file_manager_has_data;
    view->ext_available = app->file_manager_has_ext;
    const welcome_storage_volume_t *volume =
        &app->storage_volumes[OS_DESKTOP_STORAGE_VOLUME_DATA];
    view->storage_known = app->file_manager_has_data && volume->available;
    view->storage_total = volume->total_bytes;
    view->storage_available = volume->available_bytes;
    view->can_back = os_file_history_peek(&app->file_manager_history, -1) != 0;
    view->can_forward = os_file_history_peek(&app->file_manager_history, 1) != 0;
    const char *root = app->file_manager_has_data ? "/data" : "/ext";
    view->can_up = app->file_manager_path[0] != '\0' &&
                   strcmp(app->file_manager_path, root) != 0;
    view->status = app->desktop_status;
    uint32_t entry_count = app->file_manager_entry_count;
    if (entry_count > OS_FM_MAX_ENTRIES) entry_count = OS_FM_MAX_ENTRIES;
    view->item_count = entry_count;
    for (uint32_t i = 0; i < entry_count; ++i) {
        const welcome_file_entry_t *entry = &app->file_manager_entries[i];
        os_fm_item_t *item = &view->items[i];
        item->name = entry->display_name;
        item->size = entry->size;
        item->source_index = i;
        item->flags = (uint8_t)((entry->is_directory
                                 ? OS_FM_ITEM_FLAG_DIRECTORY : 0U) |
            (os_file_selection_contains(&app->file_selection, i)
                ? OS_FM_ITEM_FLAG_SELECTED : 0U));
        item->kind = os_fm_kind_for_name(item->name,
                                         entry->is_directory != 0);
    }
    if (app->file_drag_active && app->file_drag_offer) {
        os_fm_drop_target_t target;
        os_fm_drop_target_at(view, app->file_drag_x, app->file_drag_y, &target);
        view->drag_active = 1;
        view->drop_source = target.kind == OS_FM_DROP_FOLDER
            ? target.source_index : -1;
        view->drop_place = target.kind == OS_FM_DROP_PLACE
            ? (int32_t)target.place : -1;
        view->drop_current = target.kind == OS_FM_DROP_CURRENT;
    }
}

/* Resolve a File Manager drag target to the real destination directory.  The
 * pure hit test lives in file_manager_modern_ui.h; this wrapper rejects the
 * trash, selected folders (moving a folder into itself) and non-writable
 * locations before any file operation is started. */
static int welcome_file_manager_drop_resolve(welcome_app_t *app,
                                             int32_t x, int32_t y,
                                             char *path, size_t capacity,
                                             const char **label) {
    if (!app || !path || !capacity) return -1;
    os_fm_modern_view_t view;
    welcome_file_manager_modern_fill_view(app, &view);
    os_fm_drop_target_t target;
    os_fm_drop_target_at(&view, x, y, &target);
    const char *destination = NULL;
    if (target.kind == OS_FM_DROP_CURRENT) {
        if (welcome_file_manager_in_trash(app)) return -1;
        destination = app->file_manager_path;
    } else if (target.kind == OS_FM_DROP_FOLDER) {
        if (target.source_index < 0 ||
            (uint32_t)target.source_index >= app->file_manager_entry_count)
            return -1;
        if (!app->file_manager_entries[target.source_index].is_directory ||
            os_file_selection_contains(&app->file_selection,
                                       (uint32_t)target.source_index))
            return -1;
        if (welcome_file_manager_join(app,
                app->file_manager_entries[target.source_index].name, path,
                capacity) != 0) return -1;
        destination = path;
    } else if (target.kind == OS_FM_DROP_PLACE) {
        if (target.place == OS_FM_PLACE_TRASH ||
            target.place >= OS_FM_PLACE_COUNT) return -1;
        destination = welcome_file_manager_place_path(app, target.place);
    } else {
        return -1;
    }
    if (!destination || !welcome_file_manager_writable_path(destination))
        return -1;
    struct stat target_info;
    if (stat(destination, &target_info) != 0 ||
        !S_ISDIR(target_info.st_mode)) return -1;
    if (destination != path)
        snprintf(path, capacity, "%s", destination);
    if (label) *label = target.kind == OS_FM_DROP_FOLDER ? "folder" :
                        target.kind == OS_FM_DROP_PLACE ? "place" : "current";
    return 0;
}

static void welcome_file_manager_modern_ensure_visible(welcome_app_t *app) {
    if (!app || !app->file_manager_modern_ui) return;
    os_fm_modern_view_t view;
    welcome_file_manager_modern_fill_view(app, &view);
    app->file_manager_modern_scroll = os_fm_scroll_for_focus(
        &view, app->file_manager_modern_scroll);
}

static void welcome_file_manager_modern_paint(welcome_app_t *app) {
    if (!app || !app->file_manager_modern_ui || !app->buffer ||
        !app->buffer->pixels)
        return;
    os_fm_modern_view_t view;
    welcome_file_manager_modern_fill_view(app, &view);
    if (!app->file_manager_modern_ui_reported) {
        printf("File Manager modern UI ready: window=%ux%u layout=%s\n",
               app->width, app->height, "two-pane");
        uint32_t items = os_fm_item_count(&view);
        printf("File Manager modern first frame: place=%s path=%s view=%s items=%u\n",
               os_fm_place_label(view.selected_place),
               view.path ? view.path : "",
               view.grid_view ? "grid" : "list", items);
        fflush(stdout);
        app->file_manager_modern_ui_reported = 1;
    }
    os_fm_modern_render(&view, app->buffer->pixels);
}

static void welcome_file_manager_modern_start(welcome_app_t *app) {
    if (!app || !app->file_manager_modern_ui) return;
    app->file_manager_category = OS_FM_CATEGORY_ALL;
    app->file_manager_modern_scroll = 0;
    app->file_manager_modern_nav_scroll = 0;
    (void)welcome_settings_storage_refresh(app);
    printf("File Manager modern start path=%s items=%u\n",
           app->file_manager_path, app->file_manager_entry_count);
    fflush(stdout);
}

static void welcome_file_manager_modern_place(welcome_app_t *app,
                                              uint32_t place) {
    if (!app || place >= OS_FM_PLACE_COUNT) return;
    const char *home = welcome_file_manager_trash_home(app);
    uint32_t category = OS_FM_CATEGORY_ALL;
    char downloads[FILE_MANAGER_PATH_LIMIT];
    const char *destination = NULL;
    switch (place) {
    case OS_FM_PLACE_RECENTS:
        destination = home;
        break;
    case OS_FM_PLACE_IMAGES:
    case OS_FM_PLACE_VIDEOS:
    case OS_FM_PLACE_AUDIO:
    case OS_FM_PLACE_DOCUMENTS:
        destination = home;
        category = os_fm_category_for_place(place);
        break;
    case OS_FM_PLACE_DOWNLOADS:
        if (home) {
            snprintf(downloads, sizeof(downloads), "%s/Downloads", home);
            destination = downloads;
        }
        break;
    case OS_FM_PLACE_STORAGE:
        destination = app->file_manager_has_data ? "/data" : "/ext";
        break;
    case OS_FM_PLACE_EXTERNAL:
        destination = "/ext";
        break;
    case OS_FM_PLACE_TRASH:
        destination = welcome_file_manager_trash_path(app);
        break;
    default:
        break;
    }
    if (destination) {
        (void)welcome_file_manager_navigate(app, destination, 0);
        if (category != OS_FM_CATEGORY_ALL && app->file_manager_path[0] &&
            !strcmp(app->file_manager_path, home))
            app->file_manager_category = category;
    }
    if (app->file_manager_category != 0U)
        app->file_manager_modern_scroll = 0;
    printf("File Manager modern place=%s path=%s\n",
           os_fm_place_label(place), app->file_manager_path);
    fflush(stdout);
}

static void welcome_file_manager_modern_clear_search(welcome_app_t *app) {
    if (!app) return;
    app->file_search_query[0] = '\0';
    app->file_search_edit[0] = '\0';
    app->file_search_editing = 0;
    app->file_search_select_all = 0;
    app->file_search_cursor = 0;
    app->file_manager_modern_scroll = 0;
    (void)welcome_file_manager_refresh(app);
    printf("File Manager: search cleared path=%s\n", app->file_manager_path);
    fflush(stdout);
}

static void welcome_file_manager_modern_select_all(welcome_app_t *app) {
    if (!app) return;
    os_fm_modern_view_t view;
    welcome_file_manager_modern_fill_view(app, &view);
    os_fm_item_t items[OS_FM_MAX_ENTRIES];
    uint32_t count = os_fm_items_build(&view, items, OS_FM_MAX_ENTRIES);
    if (count > OS_FM_MAX_ENTRIES) count = OS_FM_MAX_ENTRIES;
    os_file_selection_clear(&app->file_selection);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t source = items[i].source_index;
        if (source < OS_FILE_SELECTION_CAPACITY)
            app->file_selection.selected[source] = 1;
    }
    if (count) {
        app->file_selection.focus = (int32_t)items[0].source_index;
        app->file_selection.anchor = (int32_t)items[0].source_index;
        welcome_file_manager_modern_ensure_visible(app);
    }
    printf("File Manager: selected all %u\n", count);
    fflush(stdout);
}

static void welcome_file_manager_modern_menu_anchor(welcome_app_t *app) {
    if (!app) return;
    if (app->pointer_x >= 0 && app->pointer_y >= 0 && app->width &&
        app->height) {
        app->file_menu_anchor_x = (int32_t)(
            ((int64_t)app->pointer_x * WINDOW_WIDTH) / app->width) + 8;
        app->file_menu_anchor_y = (int32_t)(
            ((int64_t)app->pointer_y * WINDOW_HEIGHT) / app->height) + 8;
    } else {
        app->file_menu_anchor_x = -1;
        app->file_menu_anchor_y = -1;
    }
}

static void welcome_file_manager_modern_command(welcome_app_t *app,
                                                uint32_t command, int32_t arg,
                                                uint32_t time) {
    if (!app || !app->file_manager_modern_ui) return;
    if (command != OS_FM_CMD_ITEM_PRESS) app->file_drag_press_valid = 0;
    switch (command) {
    case OS_FM_CMD_ITEM_PRESS:
        if (arg < 0 || (uint32_t)arg >= app->file_manager_entry_count) break;
        if (app->control_down || app->shift_down) {
            welcome_file_manager_select(app, (uint32_t)arg,
                                        app->control_down, app->shift_down);
            app->file_manager_last_click_index = -1;
            welcome_file_manager_report_selection(app);
        } else if (app->file_manager_last_click_index == arg &&
                   (uint32_t)(time - app->file_manager_last_click_time) <=
                       welcome_pointer_double_click_ms(app)) {
            app->file_manager_last_click_index = -1;
            welcome_file_manager_open(app, (uint32_t)arg);
            app->file_drag_press_valid = 0;
            break;
        } else {
            welcome_file_manager_select(app, (uint32_t)arg, 0, 0);
            app->file_manager_last_click_index = arg;
            app->file_manager_last_click_time = time;
            welcome_file_manager_report_selection(app);
        }
        app->file_drag_press_valid = 1;
        app->file_drag_press_x = app->pointer_x;
        app->file_drag_press_y = app->pointer_y;
        app->file_drag_press_serial = app->file_clipboard_input_serial;
        break;
    case OS_FM_CMD_ITEM_MENU:
        if (arg < 0 || (uint32_t)arg >= app->file_manager_entry_count) break;
        if (!os_file_selection_contains(&app->file_selection, (uint32_t)arg))
            welcome_file_manager_select(app, (uint32_t)arg, 0, 0);
        else
            app->file_selection.focus = arg;
        app->file_manager_menu_sidebar = 0;
        welcome_file_manager_modern_menu_anchor(app);
        welcome_file_manager_begin_action(app, FILE_ACTION_MENU);
        puts("File Manager: context menu opened");
        fflush(stdout);
        break;
    case OS_FM_CMD_MENU:
        if (arg == -1 && !app->control_down && !app->shift_down) {
            os_file_selection_clear(&app->file_selection);
            app->file_manager_last_click_index = -1;
        }
        app->file_manager_menu_sidebar = 0;
        welcome_file_manager_modern_menu_anchor(app);
        welcome_file_manager_begin_action(app, FILE_ACTION_MENU);
        puts("File Manager: context menu opened");
        fflush(stdout);
        break;
    case OS_FM_CMD_SIDEBAR_MENU:
        if (arg < 0 || (uint32_t)arg >= OS_FM_PLACE_COUNT) break;
        app->file_manager_menu_sidebar = 1;
        app->file_manager_menu_place = (uint32_t)arg;
        welcome_file_manager_modern_menu_anchor(app);
        welcome_file_manager_begin_action(app, FILE_ACTION_MENU);
        puts("File Manager: sidebar context menu opened");
        fflush(stdout);
        break;
    case OS_FM_CMD_PLACE:
        welcome_file_manager_modern_place(app, (uint32_t)arg);
        break;
    case OS_FM_CMD_SEARCH_FOCUS:
        welcome_file_manager_search_begin(app);
        break;
    case OS_FM_CMD_SEARCH_CLEAR:
        welcome_file_manager_modern_clear_search(app);
        break;
    case OS_FM_CMD_LOCATION_EDIT:
        welcome_file_manager_location_begin(app);
        break;
    case OS_FM_CMD_NAV_BACK:
        welcome_file_manager_history_move(app, -1);
        break;
    case OS_FM_CMD_NAV_FORWARD:
        welcome_file_manager_history_move(app, 1);
        break;
    case OS_FM_CMD_NAV_UP:
        welcome_file_manager_parent(app);
        break;
    case OS_FM_CMD_SORT:
        welcome_file_manager_toggle_sort(app);
        break;
    case OS_FM_CMD_VIEW_TOGGLE:
        welcome_file_manager_set_view(app, !welcome_file_manager_grid(app));
        break;
    case OS_FM_CMD_HIDDEN_TOGGLE:
        welcome_file_manager_toggle_hidden(app);
        break;
    case OS_FM_CMD_REFRESH:
        (void)welcome_file_manager_refresh(app);
        printf("File Manager: refreshed path=%s items=%u\n",
               app->file_manager_path, app->file_manager_entry_count);
        fflush(stdout);
        break;
    case OS_FM_CMD_NEW_FOLDER:
        welcome_file_manager_begin_action(app, FILE_ACTION_NEW_FOLDER);
        break;
    case OS_FM_CMD_CLEAR_SELECTION:
        os_file_selection_clear(&app->file_selection);
        app->file_manager_last_click_index = -1;
        break;
    case OS_FM_CMD_FOCUS_ITEM:
        if (arg < 0 || (uint32_t)arg >= app->file_manager_entry_count) break;
        welcome_file_manager_select(app, (uint32_t)arg, 0, app->shift_down);
        welcome_file_manager_modern_ensure_visible(app);
        welcome_file_manager_report_selection(app);
        break;
    case OS_FM_CMD_OPEN_FOCUS:
        if (arg < 0 || (uint32_t)arg >= app->file_manager_entry_count) break;
        welcome_file_manager_open(app, (uint32_t)arg);
        break;
    case OS_FM_CMD_SELECT_ALL:
        welcome_file_manager_modern_select_all(app);
        break;
    case OS_FM_CMD_RENAME:
        welcome_file_manager_begin_action(app, FILE_ACTION_RENAME);
        break;
    case OS_FM_CMD_DELETE:
        welcome_file_manager_begin_action(app, FILE_ACTION_DELETE);
        break;
    case OS_FM_CMD_ESCAPE:
        if (app->file_search_query[0]) {
            welcome_file_manager_modern_clear_search(app);
        } else if (app->file_manager_category != 0U) {
            app->file_manager_category = OS_FM_CATEGORY_ALL;
            app->file_manager_modern_scroll = 0;
            printf("File Manager modern place=%s path=%s\n",
                   os_fm_place_label(OS_FM_PLACE_RECENTS),
                   app->file_manager_path);
            fflush(stdout);
        } else {
            welcome_file_manager_parent(app);
        }
        break;
    default:
        break;
    }
}

static void welcome_file_manager_modern_pointer(welcome_app_t *app,
                                                uint32_t button,
                                                uint32_t time) {
    if (!app || !app->file_manager_modern_ui) return;
    os_fm_modern_view_t view;
    welcome_file_manager_modern_fill_view(app, &view);
    int32_t argument = 0;
    os_fm_command_t command = os_fm_pointer(&view, app->pointer_x,
        app->pointer_y, button == BUTTON_RIGHT ? 2 : 1, &argument);
    if (command != OS_FM_CMD_NONE)
        welcome_file_manager_modern_command(app, (uint32_t)command, argument,
                                            time);
}

static int welcome_file_manager_modern_key(welcome_app_t *app, uint32_t key) {
    if (!app || !app->file_manager_modern_ui) return 0;
    os_fm_modern_view_t view;
    welcome_file_manager_modern_fill_view(app, &view);
    int32_t argument = 0;
    os_fm_command_t command = os_fm_key(&view, key, app->control_down,
        app->shift_down, app->alt_down, &argument);
    if (command == OS_FM_CMD_NONE) return 0;
    welcome_file_manager_modern_command(app, (uint32_t)command, argument, 0);
    return 1;
}

static void welcome_file_manager_modern_wheel(welcome_app_t *app,
                                              int direction) {
    if (!app || !app->file_manager_modern_ui || !direction) return;
    os_fm_modern_view_t view;
    welcome_file_manager_modern_fill_view(app, &view);
    os_fm_layout_t layout;
    os_fm_layout(&view, &layout);
    if (app->pointer_x >= layout.sidebar_x &&
        app->pointer_x < layout.sidebar_x + layout.sidebar_w &&
        app->pointer_y >= layout.sidebar_y &&
        app->pointer_y < layout.sidebar_y + layout.sidebar_h) {
        int64_t next = (int64_t)app->file_manager_modern_nav_scroll +
                       (direction > 0 ? layout.place_h : -layout.place_h);
        if (next < 0) next = 0;
        if (next > layout.nav_scroll_max) next = layout.nav_scroll_max;
        app->file_manager_modern_nav_scroll = (uint32_t)next;
        printf("File Manager modern nav scroll=%u source=wheel\n",
               app->file_manager_modern_nav_scroll);
        fflush(stdout);
        return;
    }
    uint32_t maximum = os_fm_scroll_max(&view);
    int32_t step = view.grid_view ? layout.grid_h + layout.grid_gap
                                  : layout.item_h;
    int64_t next = (int64_t)app->file_manager_modern_scroll +
                   (direction > 0 ? step : -step);
    if (next < 0) next = 0;
    if ((uint64_t)next > maximum) next = maximum;
    app->file_manager_modern_scroll = (uint32_t)next;
    printf("File Manager modern scroll=%u source=wheel\n",
           app->file_manager_modern_scroll);
    fflush(stdout);
}

static uint32_t welcome_scale_x(const welcome_app_t *app, uint32_t x) {
    return (uint32_t)(((uint64_t)x * app->width) / WINDOW_WIDTH);
}

static uint32_t welcome_scale_y(const welcome_app_t *app, uint32_t y) {
    return (uint32_t)(((uint64_t)y * app->height) / WINDOW_HEIGHT);
}

static int welcome_rounded_contains(uint32_t x, uint32_t y, uint32_t left,
                                    uint32_t top, uint32_t right, uint32_t bottom,
                                    uint32_t radius) {
    if (x < left || x >= right || y < top || y >= bottom) return 0;
    if (right - left < 2U * radius || bottom - top < 2U * radius) return 1;
    uint32_t cx = x < left + radius ? left + radius :
                  x >= right - radius ? right - radius - 1U : x;
    uint32_t cy = y < top + radius ? top + radius :
                  y >= bottom - radius ? bottom - radius - 1U : y;
    int32_t dx = (int32_t)x - (int32_t)cx;
    int32_t dy = (int32_t)y - (int32_t)cy;
    return dx * dx + dy * dy <= (int32_t)(radius * radius);
}

/* Draw a folder at its requested size, with a tab and a shaded front. */
static void welcome_draw_folder(welcome_app_t *app, uint32_t x, uint32_t y,
                                uint32_t size) {
    if (!app || !app->buffer || !app->buffer->pixels || !size ||
        x >= app->width || y >= app->height) return;
    for (uint32_t dy = 0; dy < size && dy < app->height - y; ++dy) {
        uint32_t iy = dy * 32U / size;
        for (uint32_t dx = 0; dx < size && dx < app->width - x; ++dx) {
            uint32_t ix = dx * 32U / size;
            int back = welcome_rounded_contains(ix, iy, 2U, 5U, 17U, 15U, 3U) ||
                       welcome_rounded_contains(ix, iy, 2U, 9U, 30U, 27U, 3U);
            int front = welcome_rounded_contains(ix, iy, 2U, 12U, 30U, 28U, 3U);
            if (!back && !front) continue;
            uint32_t color = front
                ? (0xff000000U | ((62U - (iy - 12U)) << 16) |
                   ((166U - (iy - 12U) * 2U) << 8) | (252U - (iy - 12U)))
                : 0xff277fd6U;
            app->buffer->pixels[(size_t)(y + dy) * app->width + x + dx] = color;
        }
    }
}

static void welcome_image_viewer_zoom(welcome_app_t *app, int direction) {
    if (!app || !app->image_viewer_mode || !app->file_manager_bmp_bytes) return;
    uint32_t zoom = app->image_viewer_zoom ? app->image_viewer_zoom : 1U;
    zoom = direction == 0 ? 1U : direction > 0
        ? (zoom < 8U ? zoom * 2U : 8U) : (zoom > 1U ? zoom / 2U : 1U);
    app->image_viewer_zoom = zoom;
    app->image_viewer_pan_x = app->image_viewer_pan_y = 0;
    printf("Image Viewer: zoom %u\n", zoom);
    fflush(stdout);
}

static void welcome_image_viewer_pan(welcome_app_t *app, int dx, int dy) {
    if (!app || !app->image_viewer_mode || app->image_viewer_zoom <= 1U) return;
    /* A layout pass clamps the result to the visible image bounds. */
    int64_t x = (int64_t)app->image_viewer_pan_x + dx * (int32_t)(app->width / 8U);
    int64_t y = (int64_t)app->image_viewer_pan_y + dy * (int32_t)(app->height / 8U);
    app->image_viewer_pan_x = (int32_t)(x < -131072 ? -131072 : x > 131072 ? 131072 : x);
    app->image_viewer_pan_y = (int32_t)(y < -131072 ? -131072 : y > 131072 ? 131072 : y);
    printf("Image Viewer: pan %d %d\n", app->image_viewer_pan_x,
           app->image_viewer_pan_y);
    fflush(stdout);
}

static void welcome_draw_bmp_preview(welcome_app_t *app) {
    if (!app || !app->buffer || !app->buffer->pixels ||
        !app->file_manager_bmp_bytes) return;
    uint32_t left = welcome_scale_x(app, app->image_viewer_mode ? 12U : 24U);
    uint32_t top = welcome_scale_y(app, app->image_viewer_mode ? 30U : 64U);
    uint32_t right = welcome_scale_x(app, app->image_viewer_mode ? 308U : 296U);
    uint32_t bottom = welcome_scale_y(app, app->image_viewer_mode ? 150U : 142U);
    if (left >= right || top >= bottom || right > app->width || bottom > app->height)
        return;
    const os_bmp24_info_t *image = &app->file_manager_bmp;
    os_image_view_layout_t view;
    uint32_t zoom = app->image_viewer_mode && app->image_viewer_zoom
        ? app->image_viewer_zoom : 1U;
    if (!os_image_view_layout(image->width, image->height, right - left, bottom - top,
            zoom, app->image_viewer_mode ? app->image_viewer_pan_x : 0,
            app->image_viewer_mode ? app->image_viewer_pan_y : 0, &view)) return;
    if (app->image_viewer_mode) {
        app->image_viewer_pan_x = view.pan_x;
        app->image_viewer_pan_y = view.pan_y;
    }
    for (uint32_t y = view.clip_y; y < view.clip_y + view.clip_height; ++y) {
        uint32_t source_y = os_image_view_source(y, view.y, view.height, image->height);
        uint32_t *row = app->buffer->pixels + (size_t)(top + y) * app->width + left;
        for (uint32_t x = view.clip_x; x < view.clip_x + view.clip_width; ++x) {
            uint32_t source_x = os_image_view_source(x, view.x, view.width, image->width);
            row[x] = os_bmp24_pixel(app->file_manager_bmp_bytes, image, source_x, source_y);
        }
    }
    if (!app->file_manager_bmp_reported) {
        app->file_manager_bmp_reported = 1;
        printf(app->image_viewer_mode ? "Image Viewer: BMP rendered %ux%u\n"
                                     : "File Manager: BMP preview rendered %ux%u\n",
               image->width, image->height);
        fflush(stdout);
    }
}

static int welcome_light_mode(const welcome_app_t *app) {
    return app && app->dwm_dark_known && !app->dwm_dark;
}

static uint32_t welcome_color_luma(uint32_t color) {
    return (((color >> 16) & 255U) * 77U +
            ((color >> 8) & 255U) * 150U +
            (color & 255U) * 29U) >> 8;
}

static uint32_t welcome_light_background(const welcome_app_t *app,
                                         uint32_t color) {
    if (!welcome_light_mode(app)) return color;
    switch (color) {
    case OS_FLUENT2_DARK_CANVAS: return OS_FLUENT2_LIGHT_CANVAS;
    case OS_FLUENT2_DARK_LAYER: return OS_FLUENT2_LIGHT_LAYER;
    case OS_FLUENT2_DARK_CONTROL: return OS_FLUENT2_LIGHT_CONTROL;
    case OS_FLUENT2_DARK_CONTROL_HOVER: return OS_FLUENT2_LIGHT_CONTROL_HOVER;
    case OS_FLUENT2_DARK_CONTROL_PRESSED:
        return OS_FLUENT2_LIGHT_CONTROL_PRESSED;
    case OS_FLUENT2_DARK_STROKE: return OS_FLUENT2_LIGHT_STROKE;
    case OS_FLUENT2_DARK_STROKE_SUBTLE: return OS_FLUENT2_LIGHT_STROKE_SUBTLE;
    case OS_FLUENT2_DARK_BRAND: return OS_FLUENT2_LIGHT_BRAND;
    case OS_FLUENT2_DARK_DANGER: return OS_FLUENT2_LIGHT_DANGER;
    case OS_FLUENT2_DARK_DANGER_HOVER:
        return OS_FLUENT2_LIGHT_DANGER_HOVER;
    case OS_FLUENT2_DARK_DANGER_SURFACE:
        return OS_FLUENT2_LIGHT_DANGER_SURFACE;
    case OS_FLUENT2_DARK_DISABLED: return OS_FLUENT2_LIGHT_DISABLED;
    case OS_FLUENT2_DARK_SELECTED: return OS_FLUENT2_LIGHT_SELECTED;
    case OS_FLUENT2_DARK_SELECTED_HOVER:
        return OS_FLUENT2_LIGHT_SELECTED_HOVER;
    case OS_FLUENT2_DARK_SELECTED_PRESSED:
        return OS_FLUENT2_LIGHT_SELECTED_PRESSED;
    case OS_FLUENT2_DARK_SHADOW: return OS_FLUENT2_LIGHT_SHADOW;
    case 0xff805a22U: return OS_FLUENT2_LIGHT_WARNING;
    case 0xff7b3038U: return OS_FLUENT2_LIGHT_DANGER_SURFACE;
    case 0xff202c39U: case 0xff26313dU: case 0xff304153U:
    case 0xff30485fU: case 0xff192b3dU: return OS_FLUENT2_LIGHT_CONTROL;
    case 0xff365b80U: return OS_FLUENT2_LIGHT_SELECTED;
    case 0xff243142U: return OS_FLUENT2_LIGHT_LAYER;
    default: return color;
    }
}

static int welcome_text_bright_background(const welcome_app_t *app,
                                          uint32_t x, uint32_t y) {
    uint32_t cell = app->width >= 480U && app->height >= 270U
        ? OS_SHELL_FONT_HEIGHT : OS_UI_FONT_HEIGHT;
    uint32_t sum = 0, count = 0;
    for (uint32_t row = 0; row < 3U; ++row) {
        uint32_t py = y + (cell * (row * 2U + 1U)) / 6U;
        if (py >= app->height) continue;
        for (uint32_t col = 0; col < 8U; ++col) {
            uint32_t px = x + 2U + col * 6U;
            if (px >= app->width) continue;
            uint32_t pixel = app->buffer->pixels[
                (size_t)py * app->width + px];
            sum += welcome_color_luma(pixel);
            ++count;
        }
    }
    return count && sum / count > 127U;
}

static uint32_t welcome_light_text_color(const welcome_app_t *app,
                                         uint32_t color, uint32_t x,
                                         uint32_t y) {
    if (!welcome_light_mode(app) ||
        !welcome_text_bright_background(app, x, y))
        return color;
    switch (color) {
    case OS_FLUENT2_DARK_TEXT: return OS_FLUENT2_LIGHT_TEXT;
    case OS_FLUENT2_DARK_TEXT_SECONDARY:
        return OS_FLUENT2_LIGHT_TEXT_SECONDARY;
    case OS_FLUENT2_DARK_TEXT_TERTIARY:
        return OS_FLUENT2_LIGHT_TEXT_TERTIARY;
    case 0xffffd28aU: case 0xffffd166U: return OS_FLUENT2_LIGHT_ON_WARNING;
    case 0xffa9c5b0U: return OS_FLUENT2_LIGHT_ON_SUCCESS;
    case 0xfff4e5e8U: return OS_FLUENT2_LIGHT_ON_DANGER;
    default: break;
    }
    if (welcome_color_luma(color) >= 190U) return OS_FLUENT2_LIGHT_TEXT;
    return color;
}

static uint32_t welcome_accent_background(const welcome_app_t *app,
                                          uint32_t color) {
    uint32_t accent_id = app && app->desktop_accent_known
        ? app->desktop_accent : OS_DESKTOP_ACCENT_BLUE;
    if (color == OS_FLUENT2_DARK_BRAND || color == OS_FLUENT2_LIGHT_BRAND)
        return os_fluent2_accent_ramp(accent_id).brand;
    if (color == OS_FLUENT2_DARK_BRAND_HOVER ||
        color == OS_FLUENT2_LIGHT_BRAND_HOVER)
        return os_fluent2_accent_ramp(accent_id).brand_hover;
    if (color == OS_FLUENT2_DARK_BRAND_PRESSED ||
        color == OS_FLUENT2_LIGHT_BRAND_PRESSED)
        return os_fluent2_accent_ramp(accent_id).brand_pressed;
    if (color == OS_FLUENT2_DARK_SELECTED ||
        color == OS_FLUENT2_LIGHT_SELECTED)
        return os_fluent2_accent_ramp(accent_id).selected;
    if (color == OS_FLUENT2_DARK_SELECTED_HOVER ||
        color == OS_FLUENT2_LIGHT_SELECTED_HOVER)
        return os_fluent2_accent_ramp(accent_id).brand_hover;
    if (color == OS_FLUENT2_DARK_SELECTED_PRESSED ||
        color == OS_FLUENT2_LIGHT_SELECTED_PRESSED)
        return os_fluent2_accent_ramp(accent_id).brand_pressed;
    return color;
}

static os_fluent2_palette_t welcome_ui_palette(const welcome_app_t *app) {
    uint32_t accent = app && app->desktop_accent_known
        ? app->desktop_accent : OS_DESKTOP_ACCENT_BLUE;
    return os_fluent2_palette_accent(welcome_light_mode(app) ? 0 : 1, accent);
}

#define FILE_MENU_WIDTH 204U
#define FILE_MENU_ROW_HEIGHT 12U
#define FILE_MENU_PADDING 4U

/* The modern 15-row menu must fit the 320x180 design canvas scaled to the
 * 960x620 window; the compact legacy menu keeps its accepted 12-unit rows. */
static uint32_t welcome_file_manager_menu_row_height(const welcome_app_t *app) {
    return app && app->file_manager_modern_ui ? 10U : FILE_MENU_ROW_HEIGHT;
}

static int welcome_file_manager_file_clipboard_available(
    const welcome_app_t *app) {
    if (!app) return 0;
    if (app->file_manager_transfer_count > 0) return 1;
    return app->file_clipboard_offer &&
        (app->file_clipboard_types & (FILE_CLIPBOARD_GNOME |
                                      FILE_CLIPBOARD_URI)) != 0;
}

static unsigned welcome_file_manager_modern_menu_build(
    const welcome_app_t *app, os_menu_item_t *items, unsigned capacity) {
    if (!app || !items) return 0;
    uint32_t flags = 0;
    if (welcome_file_manager_file_clipboard_available(app))
        flags |= OS_MENU_FLAG_FILE_CLIPBOARD;
    if (app->file_manager_menu_sidebar) {
        const char *path = welcome_file_manager_place_path(
            app, app->file_manager_menu_place);
        if (path && welcome_file_manager_writable_path(path))
            flags |= OS_MENU_FLAG_WRITABLE;
        return os_menu_build(OS_MENU_KIND_FM_SIDEBAR, flags, items,
                             capacity);
    }
    size_t selected = os_file_selection_count(&app->file_selection);
    if (selected) flags |= OS_MENU_FLAG_SELECTION;
    if (selected > 1U) flags |= OS_MENU_FLAG_MULTI;
    if (welcome_file_manager_file_clipboard_available(app))
        flags |= OS_MENU_FLAG_FILE_CLIPBOARD;
    if (welcome_file_manager_writable(app)) flags |= OS_MENU_FLAG_WRITABLE;
    if (welcome_file_manager_in_trash(app)) {
        flags &= ~(uint32_t)OS_MENU_FLAG_WRITABLE;
        return os_menu_build(OS_MENU_KIND_FM_TRASH, flags, items, capacity);
    }
    if (selected == 1U && welcome_file_manager_selected_valid(app)) {
        const welcome_file_entry_t *entry =
            &app->file_manager_entries[app->file_selection.focus];
        if (entry->is_directory) {
            flags |= OS_MENU_FLAG_DIRECTORY;
        } else {
            char path[FILE_MANAGER_PATH_LIMIT + 257U];
            if (welcome_file_manager_join(app, entry->name, path,
                                          sizeof(path)) == 0 &&
                (welcome_file_manager_is_bmp_path(path) ||
                 welcome_file_manager_text_type_supported(path)))
                flags |= OS_MENU_FLAG_OPEN_WITH;
        }
    }
    return os_menu_build(selected ? OS_MENU_KIND_FM_ITEM
                                  : OS_MENU_KIND_FM_EMPTY,
                         flags, items, capacity);
}

static uint32_t welcome_file_manager_menu_action_count(
    const welcome_app_t *app) {
    if (!app) return 0;
    if (app->file_manager_modern_ui) {
        os_menu_item_t items[OS_MENU_MAX_ITEMS];
        unsigned count = welcome_file_manager_modern_menu_build(app, items,
                                                               OS_MENU_MAX_ITEMS);
        if (count && items[count - 1U].action == OS_MENU_ACTION_PROPERTIES)
            return count - 1U;
        return count;
    }
    return welcome_file_manager_in_trash(app) ? 2U : 9U;
}

static uint32_t welcome_file_manager_menu_row_count(
    const welcome_app_t *app) {
    if (app && app->file_manager_modern_ui) {
        os_menu_item_t items[OS_MENU_MAX_ITEMS];
        return welcome_file_manager_modern_menu_build(app, items,
                                                      OS_MENU_MAX_ITEMS);
    }
    return welcome_file_manager_menu_action_count(app) + 1U;
}

static const char *welcome_file_manager_menu_label(
    const welcome_app_t *app, uint32_t row) {
    static const char *const normal[] = {
        "NEW FOLDER", "NEW FILE", "RENAME", "MOVE TO TRASH", "COPY",
        "CUT", "PASTE", "OPEN TRASH", "COMPRESS TO ZIP", "PROPERTIES",
    };
    static const char *const trash[] = {
        "RESTORE", "DELETE PERMANENTLY", "PROPERTIES",
    };
    if (app && app->file_manager_modern_ui) {
        os_menu_item_t items[OS_MENU_MAX_ITEMS];
        unsigned count = welcome_file_manager_modern_menu_build(app, items,
                                                               OS_MENU_MAX_ITEMS);
        if (row < count) return items[row].label;
        return "";
    }
    uint32_t actions = welcome_file_manager_menu_action_count(app);
    if (row < actions)
        return welcome_file_manager_in_trash(app) ? trash[row] : normal[row];
    return "PROPERTIES";
}

static uint16_t welcome_file_manager_menu_action_at(const welcome_app_t *app,
                                                    uint32_t row) {
    if (!app) return OS_MENU_ACTION_NONE;
    if (app->file_manager_modern_ui) {
        os_menu_item_t items[OS_MENU_MAX_ITEMS];
        unsigned count = welcome_file_manager_modern_menu_build(app, items,
                                                               OS_MENU_MAX_ITEMS);
        return row < count ? items[row].action : OS_MENU_ACTION_NONE;
    }
    if (welcome_file_manager_in_trash(app)) {
        static const uint16_t trash_actions[] = {
            OS_MENU_ACTION_RESTORE, OS_MENU_ACTION_DELETE_PERMANENT,
            OS_MENU_ACTION_PROPERTIES,
        };
        return row < sizeof(trash_actions) / sizeof(trash_actions[0])
            ? trash_actions[row] : OS_MENU_ACTION_NONE;
    }
    static const uint16_t normal_actions[] = {
        OS_MENU_ACTION_NEW_FOLDER, OS_MENU_ACTION_NEW_FILE,
        OS_MENU_ACTION_RENAME, OS_MENU_ACTION_MOVE_TO_TRASH,
        OS_MENU_ACTION_COPY, OS_MENU_ACTION_CUT, OS_MENU_ACTION_PASTE,
        OS_MENU_ACTION_OPEN_TRASH, OS_MENU_ACTION_COMPRESS,
        OS_MENU_ACTION_PROPERTIES,
    };
    return row < sizeof(normal_actions) / sizeof(normal_actions[0])
        ? normal_actions[row] : OS_MENU_ACTION_NONE;
}

static int welcome_file_manager_menu_row_enabled(const welcome_app_t *app,
                                                 uint32_t row) {
    if (!app) return 0;
    if (!app->file_manager_modern_ui) return 1;
    os_menu_item_t items[OS_MENU_MAX_ITEMS];
    unsigned count = welcome_file_manager_modern_menu_build(app, items,
                                                           OS_MENU_MAX_ITEMS);
    return row < count && (items[row].flags & OS_MENU_ITEM_ENABLED) != 0;
}

static int welcome_file_manager_menu_last_is_properties(
    const welcome_app_t *app) {
    uint32_t rows = welcome_file_manager_menu_row_count(app);
    return rows &&
        welcome_file_manager_menu_action_at(app, rows - 1U) ==
            OS_MENU_ACTION_PROPERTIES;
}

static int welcome_file_manager_menu_has_action(const welcome_app_t *app,
                                                uint16_t action) {
    uint32_t rows = welcome_file_manager_menu_row_count(app);
    for (uint32_t row = 0; row < rows; ++row)
        if (welcome_file_manager_menu_action_at(app, row) == action) return 1;
    return 0;
}

static void welcome_file_manager_menu_dispatch(welcome_app_t *app,
                                               uint16_t action) {
    if (!app || !app->file_manager_mode) return;
    app->file_manager_action = FILE_ACTION_NONE;
    if (app->file_manager_menu_sidebar) {
        uint32_t place = app->file_manager_menu_place;
        app->file_manager_menu_sidebar = 0;
        const char *path = welcome_file_manager_place_path(app, place);
        if (!path || !welcome_file_manager_navigate(app, path, 0)) return;
        if (action == OS_MENU_ACTION_PASTE &&
            welcome_file_manager_writable_path(path))
            welcome_file_manager_transfer_paste(app);
        else if (action == OS_MENU_ACTION_NEW_FOLDER &&
                 welcome_file_manager_writable_path(path))
            welcome_file_manager_begin_action(app, FILE_ACTION_NEW_FOLDER);
        return;
    }
    switch (action) {
    case OS_MENU_ACTION_NEW_FOLDER:
        welcome_file_manager_begin_action(app, FILE_ACTION_NEW_FOLDER);
        break;
    case OS_MENU_ACTION_NEW_FILE:
        welcome_file_manager_begin_action(app, FILE_ACTION_NEW_FILE);
        break;
    case OS_MENU_ACTION_RENAME:
        welcome_file_manager_begin_action(app, FILE_ACTION_RENAME);
        break;
    case OS_MENU_ACTION_MOVE_TO_TRASH:
        welcome_file_manager_begin_action(app, FILE_ACTION_DELETE);
        break;
    case OS_MENU_ACTION_RESTORE:
        welcome_file_manager_begin_action(app, FILE_ACTION_RESTORE);
        break;
    case OS_MENU_ACTION_DELETE_PERMANENT:
        welcome_file_manager_begin_action(app, FILE_ACTION_DELETE);
        break;
    case OS_MENU_ACTION_COPY:
        welcome_file_manager_begin_action(app, FILE_ACTION_COPY);
        break;
    case OS_MENU_ACTION_CUT:
        welcome_file_manager_begin_action(app, FILE_ACTION_CUT);
        break;
    case OS_MENU_ACTION_PASTE:
        welcome_file_manager_begin_action(app, FILE_ACTION_PASTE);
        break;
    case OS_MENU_ACTION_OPEN_TRASH:
        welcome_file_manager_begin_action(app, FILE_ACTION_OPEN_TRASH);
        break;
    case OS_MENU_ACTION_COMPRESS:
        welcome_file_manager_begin_action(app, FILE_ACTION_COMPRESS);
        break;
    case OS_MENU_ACTION_PROPERTIES:
        welcome_file_manager_begin_action(app, FILE_ACTION_PROPERTIES);
        break;
    case OS_MENU_ACTION_OPEN:
        if (welcome_file_manager_selected_valid(app))
            welcome_file_manager_open(app,
                (uint32_t)app->file_selection.focus);
        break;
    case OS_MENU_ACTION_OPEN_WITH_DEFAULT:
        if (welcome_file_manager_selected_valid(app)) {
            uint32_t index = (uint32_t)app->file_selection.focus;
            const char *name = app->file_manager_entries[index].name;
            if (welcome_file_manager_is_bmp_path(name) ||
                welcome_file_manager_text_type_supported(name)) {
                welcome_file_manager_open(app, index);
                if (app->file_manager_preview &&
                    !app->file_manager_entries[index].is_directory)
                    (void)welcome_file_manager_open_with_default(app);
            }
        }
        break;
    case OS_MENU_ACTION_REFRESH:
        (void)welcome_file_manager_refresh(app);
        printf("File Manager: refreshed path=%s items=%u\n",
               app->file_manager_path, app->file_manager_entry_count);
        fflush(stdout);
        break;
    case OS_MENU_ACTION_SORT:
        welcome_file_manager_toggle_sort(app);
        break;
    case OS_MENU_ACTION_VIEW_TOGGLE:
        welcome_file_manager_set_view(app, !welcome_file_manager_grid(app));
        break;
    default:
        break;
    }
}

static void welcome_file_manager_menu_geometry(const welcome_app_t *app,
                                                int32_t *x, int32_t *y,
                                                uint32_t *width,
                                                uint32_t *height) {
    uint32_t rows = welcome_file_manager_menu_row_count(app);
    uint32_t w = FILE_MENU_WIDTH;
    uint32_t h = FILE_MENU_PADDING * 2U +
                 rows * welcome_file_manager_menu_row_height(app);
    int32_t ax = app->file_menu_anchor_x;
    int32_t ay = app->file_menu_anchor_y;
    if (ax < 0 || ay < 0) {
        ax = (int32_t)(WINDOW_WIDTH - w) / 2;
        ay = (int32_t)(WINDOW_HEIGHT - h) / 2;
    }
    if (ax + (int32_t)w + 4 > (int32_t)WINDOW_WIDTH)
        ax = (int32_t)WINDOW_WIDTH - (int32_t)w - 4;
    if (ax < 4) ax = 4;
    if (ay + (int32_t)h + 4 > (int32_t)WINDOW_HEIGHT)
        ay = (int32_t)WINDOW_HEIGHT - (int32_t)h - 4;
    if (ay < 4) ay = 4;
    *x = ax;
    *y = ay;
    *width = w;
    *height = h;
}

static void welcome_draw_fluent2_file_manager_menu(welcome_app_t *app) {
    if (!app || !app->file_manager_mode || app->archive_mode ||
        app->file_manager_action != FILE_ACTION_MENU || !app->buffer ||
        !app->buffer->pixels || !app->width || !app->height)
        return;
    os_fluent2_canvas_t canvas = {
        .pixels = app->buffer->pixels,
        .width = app->width,
        .height = app->height,
    };
    os_fluent2_palette_t palette = welcome_ui_palette(app);
    int32_t mx, my;
    uint32_t mw, mh;
    welcome_file_manager_menu_geometry(app, &mx, &my, &mw, &mh);
    int32_t px = -1, py = -1;
    if (app->pointer_x >= 0 && app->pointer_y >= 0) {
        px = app->width
            ? (int32_t)(((int64_t)app->pointer_x * WINDOW_WIDTH) /
                        app->width)
            : app->pointer_x;
        py = app->height
            ? (int32_t)(((int64_t)app->pointer_y * WINDOW_HEIGHT) /
                        app->height)
            : app->pointer_y;
    }
    int32_t panel_x0 = (int32_t)welcome_scale_x(app, (uint32_t)mx);
    int32_t panel_y0 = (int32_t)welcome_scale_y(app, (uint32_t)my);
    int32_t panel_x1 = (int32_t)welcome_scale_x(
        app, (uint32_t)(mx + (int32_t)mw));
    int32_t panel_y1 = (int32_t)welcome_scale_y(
        app, (uint32_t)(my + (int32_t)mh));
    if (panel_x1 <= panel_x0 || panel_y1 <= panel_y0) return;
    os_fluent2_menu_flyout(&canvas, &palette, panel_x0, panel_y0,
                           (uint32_t)(panel_x1 - panel_x0),
                           (uint32_t)(panel_y1 - panel_y0));
    uint32_t rows = welcome_file_manager_menu_row_count(app);
    uint32_t row_h = welcome_file_manager_menu_row_height(app);
    for (uint32_t row = 0; row < rows; ++row) {
        int32_t x0d = mx + (int32_t)FILE_MENU_PADDING;
        int32_t y0d = my + (int32_t)FILE_MENU_PADDING +
                      (int32_t)(row * row_h);
        int32_t x1d = mx + (int32_t)mw - (int32_t)FILE_MENU_PADDING;
        int32_t y1d = y0d + (int32_t)row_h;
        int hovered = welcome_file_manager_menu_row_enabled(app, row) &&
            px >= x0d && px < x1d && py >= y0d && py < y1d;
        int32_t x0 = (int32_t)welcome_scale_x(app, (uint32_t)x0d);
        int32_t y0 = (int32_t)welcome_scale_y(app, (uint32_t)y0d);
        int32_t x1 = (int32_t)welcome_scale_x(app, (uint32_t)x1d);
        int32_t y1 = (int32_t)welcome_scale_y(app, (uint32_t)y1d);
        if (x1 <= x0 || y1 <= y0) continue;
        os_fluent2_menu_item(&canvas, &palette, x0, y0,
                             (uint32_t)(x1 - x0), (uint32_t)(y1 - y0),
                             hovered ? OS_FLUENT2_LIST_ITEM_HOVER
                                     : OS_FLUENT2_LIST_ITEM_REST);
    }
    uint32_t action_rows = welcome_file_manager_menu_action_count(app);
    int32_t separator_y = my + (int32_t)FILE_MENU_PADDING +
        (int32_t)(action_rows * row_h) - 1;
    if (mw > 16U &&
        action_rows < welcome_file_manager_menu_row_count(app)) {
        int32_t sep_x0 = (int32_t)welcome_scale_x(app, (uint32_t)(mx + 8));
        int32_t sep_x1 = (int32_t)welcome_scale_x(
            app, (uint32_t)(mx + (int32_t)mw - 8));
        int32_t sep_y = (int32_t)welcome_scale_y(
            app, (uint32_t)separator_y);
        if (sep_x1 > sep_x0)
            os_fluent2_fill_rect(&canvas, sep_x0, sep_y,
                                 (uint32_t)(sep_x1 - sep_x0), 1U,
                                 palette.stroke_subtle);
    }
}

static void welcome_draw_text(welcome_app_t *app, const char *text,
                              uint32_t x, uint32_t y, uint32_t color);

#define SETTINGS_MENU_WIDTH 200U
#define SETTINGS_MENU_ROW_HEIGHT 16U
#define SETTINGS_MENU_PADDING 4U

static uint32_t welcome_settings_menu_item_count(
    const welcome_app_t *app) {
    return app && app->settings_category_directory ? 2U : 3U;
}

static const char *welcome_settings_menu_label(const welcome_app_t *app,
                                                uint32_t row) {
    int dark = app && app->dwm_dark_known && app->dwm_dark;
    if (app && app->settings_category_directory) {
        if (row == 0U) return "OPEN SELECTED";
        return dark ? "SWITCH TO LIGHT" : "SWITCH TO DARK";
    }
    if (row == 0U) return "BACK";
    if (row == 1U) return "REFRESH";
    return dark ? "SWITCH TO LIGHT" : "SWITCH TO DARK";
}

static void welcome_settings_menu_close(welcome_app_t *app) {
    if (!app || !app->settings_menu_open) return;
    app->settings_menu_open = 0;
    puts("Settings: context menu closed");
    fflush(stdout);
}

static void welcome_settings_menu_geometry(const welcome_app_t *app,
                                            int32_t *x, int32_t *y,
                                            uint32_t *width, uint32_t *height) {
    uint32_t rows = welcome_settings_menu_item_count(app);
    uint32_t w = SETTINGS_MENU_WIDTH;
    uint32_t h = SETTINGS_MENU_PADDING * 2U + rows * SETTINGS_MENU_ROW_HEIGHT;
    int32_t ax = app->settings_menu_anchor_x;
    int32_t ay = app->settings_menu_anchor_y;
    if (ax < 0 || ay < 0) {
        ax = (int32_t)(WINDOW_WIDTH - w) / 2;
        ay = (int32_t)(WINDOW_HEIGHT - h) / 2;
    }
    if (ax + (int32_t)w + 4 > (int32_t)WINDOW_WIDTH)
        ax = (int32_t)WINDOW_WIDTH - (int32_t)w - 4;
    if (ax < 4) ax = 4;
    if (ay + (int32_t)h + 4 > (int32_t)WINDOW_HEIGHT)
        ay = (int32_t)WINDOW_HEIGHT - (int32_t)h - 4;
    if (ay < 4) ay = 4;
    *x = ax;
    *y = ay;
    *width = w;
    *height = h;
}

static void welcome_draw_fluent2_settings_menu(welcome_app_t *app) {
    if (!app || !app->settings_mode || !app->settings_menu_open ||
        !app->buffer || !app->buffer->pixels || !app->width || !app->height)
        return;
    os_fluent2_canvas_t canvas = {
        .pixels = app->buffer->pixels,
        .width = app->width,
        .height = app->height,
    };
    os_fluent2_palette_t palette = welcome_ui_palette(app);
    int32_t mx, my;
    uint32_t mw, mh;
    welcome_settings_menu_geometry(app, &mx, &my, &mw, &mh);
    int32_t px = -1, py = -1;
    if (app->pointer_x >= 0 && app->pointer_y >= 0) {
        px = app->width
            ? (int32_t)(((int64_t)app->pointer_x * WINDOW_WIDTH) /
                        app->width)
            : app->pointer_x;
        py = app->height
            ? (int32_t)(((int64_t)app->pointer_y * WINDOW_HEIGHT) /
                        app->height)
            : app->pointer_y;
    }
    int32_t panel_x0 = (int32_t)welcome_scale_x(app, (uint32_t)mx);
    int32_t panel_y0 = (int32_t)welcome_scale_y(app, (uint32_t)my);
    int32_t panel_x1 = (int32_t)welcome_scale_x(
        app, (uint32_t)(mx + (int32_t)mw));
    int32_t panel_y1 = (int32_t)welcome_scale_y(
        app, (uint32_t)(my + (int32_t)mh));
    if (panel_x1 <= panel_x0 || panel_y1 <= panel_y0) return;
    os_fluent2_menu_flyout(&canvas, &palette, panel_x0, panel_y0,
                           (uint32_t)(panel_x1 - panel_x0),
                           (uint32_t)(panel_y1 - panel_y0));
    uint32_t rows = welcome_settings_menu_item_count(app);
    for (uint32_t row = 0; row < rows; ++row) {
        int32_t x0d = mx + (int32_t)SETTINGS_MENU_PADDING;
        int32_t y0d = my + (int32_t)SETTINGS_MENU_PADDING +
                      (int32_t)(row * SETTINGS_MENU_ROW_HEIGHT);
        int32_t x1d = mx + (int32_t)mw - (int32_t)SETTINGS_MENU_PADDING;
        int32_t y1d = y0d + (int32_t)SETTINGS_MENU_ROW_HEIGHT;
        int hovered = px >= x0d && px < x1d && py >= y0d && py < y1d;
        int32_t x0 = (int32_t)welcome_scale_x(app, (uint32_t)x0d);
        int32_t y0 = (int32_t)welcome_scale_y(app, (uint32_t)y0d);
        int32_t x1 = (int32_t)welcome_scale_x(app, (uint32_t)x1d);
        int32_t y1 = (int32_t)welcome_scale_y(app, (uint32_t)y1d);
        if (x1 <= x0 || y1 <= y0) continue;
        os_fluent2_menu_item(&canvas, &palette, x0, y0,
                             (uint32_t)(x1 - x0), (uint32_t)(y1 - y0),
                             hovered ? OS_FLUENT2_LIST_ITEM_HOVER
                                     : OS_FLUENT2_LIST_ITEM_REST);
    }
    for (uint32_t row = 0; row < rows; ++row)
        welcome_draw_text(app, welcome_settings_menu_label(app, row),
            welcome_scale_x(app,
                (uint32_t)(mx + (int32_t)SETTINGS_MENU_PADDING + 4)),
            welcome_scale_y(app,
                (uint32_t)(my + (int32_t)SETTINGS_MENU_PADDING +
                           (int32_t)(row * SETTINGS_MENU_ROW_HEIGHT) + 2)),
            OS_FLUENT2_DARK_TEXT);
}

static void welcome_draw_text(welcome_app_t *app, const char *text,
                              uint32_t x, uint32_t y, uint32_t color) {
    if (!app || !app->buffer || !app->buffer->pixels) return;
    uint32_t margin = welcome_scale_x(app, 24U);
    if (margin >= app->width) return;
    int large = app->width >= 480U && app->height >= 270U;
    color = welcome_light_text_color(app, color, x, y);
    os_ui_font_draw(app->buffer->pixels, app->width, app->height, text,
                    x, y, app->width - margin, color, large);
}

static void welcome_draw_file_manager_menu_overlay(welcome_app_t *app) {
    if (!app || !app->file_manager_mode || app->archive_mode ||
        app->file_manager_action != FILE_ACTION_MENU)
        return;
    welcome_draw_fluent2_file_manager_menu(app);
    int32_t mx, my;
    uint32_t mw, mh;
    welcome_file_manager_menu_geometry(app, &mx, &my, &mw, &mh);
    (void)mw;
    (void)mh;
    uint32_t rows = welcome_file_manager_menu_row_count(app);
    uint32_t row_h = welcome_file_manager_menu_row_height(app);
    int properties_last = welcome_file_manager_menu_last_is_properties(app);
    for (uint32_t row = 0; row < rows; ++row) {
        int enabled = welcome_file_manager_menu_row_enabled(app, row);
        int tertiary = !enabled || (properties_last && row + 1U == rows);
        welcome_draw_text(app, welcome_file_manager_menu_label(app, row),
            welcome_scale_x(app, (uint32_t)(mx + 10)),
            welcome_scale_y(app, (uint32_t)(my + (int32_t)FILE_MENU_PADDING +
                (int32_t)(row * row_h) + (int32_t)(row_h > 10U ? 2U : 1U))),
            tertiary ? OS_FLUENT2_DARK_TEXT_TERTIARY
                     : OS_FLUENT2_DARK_TEXT);
    }
}

static void welcome_draw_text_line(welcome_app_t *app, const char *text,
                                   uint32_t x, uint32_t y, uint32_t color) {
    if (!app || !app->buffer || !app->buffer->pixels || y >= app->height) return;
    uint32_t margin = welcome_scale_x(app, 24U);
    if (margin >= app->width) return;
    int large = app->width >= 480U && app->height >= 270U;
    uint32_t cell = large ? OS_SHELL_FONT_HEIGHT : OS_UI_FONT_HEIGHT;
    uint32_t bottom = app->height - y < cell ? app->height : y + cell;
    color = welcome_light_text_color(app, color, x, y);
    os_ui_font_draw(app->buffer->pixels, app->width, bottom, text,
                    x, y, app->width - margin, color, large);
}

static void welcome_file_manager_edit_draw(welcome_app_t *app, const char *text,
                                            size_t cursor, int select_all) {
    uint32_t left = welcome_scale_x(app, 80U), right = welcome_scale_x(app, 312U);
    uint32_t y = welcome_scale_y(app, 24U);
    if (!app->buffer || !app->buffer->pixels || left >= right || right > app->width ||
        y >= app->height) return;
    const char *value = text ? text : "";
    size_t value_length = strlen(value);
    if (cursor > value_length) cursor = value_length;
    size_t start = 0;
    char prefix[FILE_MANAGER_PATH_LIMIT];
    while (1) {
        size_t length = cursor - start;
        memcpy(prefix, value + start, length);
        prefix[length] = '\0';
        if (select_all || os_shell_font_measure(prefix) < right - left - 4U ||
            start == cursor) break;
        ++start;
    }
    uint32_t text_color = welcome_light_text_color(app, 0xfff1f6ffU, left, y);
    os_ui_font_draw(app->buffer->pixels, app->width, app->height,
        value + start, left, y, right, text_color,
        app->width >= 480U && app->height >= 270U);
    if (!select_all) {
        uint32_t caret = left + os_shell_font_measure(prefix);
        uint32_t cell = app->width >= 480U && app->height >= 270U
            ? OS_SHELL_FONT_HEIGHT : OS_UI_FONT_HEIGHT;
        if (caret >= right) return;
        uint32_t caret_color = welcome_light_text_color(
            app, OS_FLUENT2_DARK_TEXT, left, y);
        for (uint32_t row = y; row < app->height && row < y + cell; ++row)
            app->buffer->pixels[(size_t)row * app->width + caret] = caret_color;
    }
}

static void welcome_file_manager_location_draw(welcome_app_t *app) {
    welcome_file_manager_edit_draw(app, app->file_location_edit,
        app->file_location_cursor, app->file_location_select_all);
}

static void welcome_file_manager_search_draw(welcome_app_t *app) {
    welcome_file_manager_edit_draw(app, app->file_search_edit,
        app->file_search_cursor, app->file_search_select_all);
}

static int welcome_text_input_client_mode(const welcome_app_t *app) {
    return app && !app->settings_mode && !app->clipboard_provider_mode &&
        !app->notification_center_mode && !app->file_manager_mode &&
        !app->text_viewer_mode && !app->image_viewer_mode && !app->clock_mode &&
        !app->task_manager_mode && !app->terminal_mode &&
        !app->dock_focus_test && !app->dock_secondary;
}

static void welcome_text_input_send_state(welcome_app_t *app, int enabled) {
    if (!app || !app->text_input) return;
    if (enabled != app->text_input_enabled) {
        if (enabled)
            zwp_text_input_v3_enable(app->text_input);
        else
            zwp_text_input_v3_disable(app->text_input);
        app->text_input_enabled = enabled;
    }
    if (enabled) {
        zwp_text_input_v3_set_surrounding_text(app->text_input, app->typed,
            (uint32_t)app->typed_length, (uint32_t)app->typed_length);
        zwp_text_input_v3_set_content_type(app->text_input, 0U, 0U);
        zwp_text_input_v3_set_cursor_rectangle(app->text_input,
            (int32_t)welcome_scale_x(app, 34U),
            (int32_t)welcome_scale_y(app, 116U),
            (int32_t)welcome_scale_x(app, 252U),
            (int32_t)welcome_scale_y(app, 12U));
    }
    zwp_text_input_v3_commit(app->text_input);
}

static void welcome_text_input_enter(void *data,
        struct zwp_text_input_v3 *text_input, struct wl_surface *surface) {
    welcome_app_t *app = data;
    (void)text_input;
    if (!app || surface != app->surface) return;
    app->text_input_entered = 1;
    welcome_text_input_send_state(app, 1);
    puts("Welcome text-input v3 focus entered");
    fflush(stdout);
    welcome_present(app);
}

static void welcome_text_input_leave(void *data,
        struct zwp_text_input_v3 *text_input, struct wl_surface *surface) {
    welcome_app_t *app = data;
    (void)text_input;
    if (!app || surface != app->surface) return;
    app->text_input_entered = 0;
    app->preedit[0] = '\0';
    app->text_input_compose_started = 0;
    welcome_text_input_send_state(app, 0);
    welcome_present(app);
}

static void welcome_text_input_preedit(void *data,
        struct zwp_text_input_v3 *text_input, const char *text,
        int32_t cursor_begin, int32_t cursor_end) {
    welcome_app_t *app = data;
    (void)text_input;
    (void)cursor_begin;
    (void)cursor_end;
    if (!app) return;
    size_t length = text ? welcome_utf8_prefix(text,
        sizeof(app->pending_preedit) - 1U) : 0;
    if (length) memcpy(app->pending_preedit, text, length);
    app->pending_preedit[length] = '\0';
    app->pending_preedit_set = 1;
}

static void welcome_text_input_commit(void *data,
        struct zwp_text_input_v3 *text_input, const char *text) {
    welcome_app_t *app = data;
    (void)text_input;
    if (!app) return;
    size_t length = text ? welcome_utf8_prefix(text,
        sizeof(app->pending_commit) - 1U) : 0;
    if (length) memcpy(app->pending_commit, text, length);
    app->pending_commit[length] = '\0';
    app->pending_commit_set = 1;
}

static void welcome_text_input_delete(void *data,
        struct zwp_text_input_v3 *text_input, uint32_t before_length,
        uint32_t after_length) {
    welcome_app_t *app = data;
    (void)text_input;
    if (!app) return;
    app->pending_delete_before = before_length;
    app->pending_delete_after = after_length;
    app->pending_delete_set = 1;
}

static void welcome_text_input_done(void *data,
        struct zwp_text_input_v3 *text_input, uint32_t serial) {
    welcome_app_t *app = data;
    (void)text_input;
    (void)serial;
    if (!app) return;
    int content_changed = 0;
    if (app->pending_delete_set && app->pending_delete_after == 0U &&
        app->pending_delete_before <= app->typed_length) {
        size_t start = app->typed_length - app->pending_delete_before;
        if (start == app->typed_length ||
            (((unsigned char)app->typed[start] & 0xc0U) != 0x80U)) {
            memmove(app->typed + start, app->typed + app->typed_length,
                    sizeof(app->typed) - start);
            app->typed_length = start;
            content_changed = 1;
        }
    }
    app->pending_delete_set = 0;
    app->pending_delete_before = 0;
    app->pending_delete_after = 0;
    int committed_acute_e = 0;
    if (app->pending_commit_set) {
        size_t available = sizeof(app->typed) - 1U - app->typed_length;
        size_t length = welcome_utf8_prefix(app->pending_commit, available);
        if (length) {
            memcpy(app->typed + app->typed_length,
                   app->pending_commit, length);
            app->typed_length += length;
            app->typed[app->typed_length] = '\0';
            content_changed = 1;
        }
        committed_acute_e = strcmp(app->pending_commit, "\xc3\xa9") == 0;
        if (app->pending_commit[0]) {
            printf("Welcome text-input commit bytes=");
            for (size_t i = 0; app->pending_commit[i] && i < 64U; ++i)
                printf("%02x", (unsigned char)app->pending_commit[i]);
            printf("\n");
            fflush(stdout);
        }
    }
    app->pending_commit_set = 0;
    app->pending_commit[0] = '\0';
    if (app->pending_preedit_set) {
        memcpy(app->preedit, app->pending_preedit,
               sizeof(app->preedit));
        app->preedit[sizeof(app->preedit) - 1U] = '\0';
        app->pending_preedit_set = 0;
        app->pending_preedit[0] = '\0';
        if (strcmp(app->preedit, "Compose") == 0) {
            app->text_input_compose_started = 1;
            puts("Welcome text-input Compose preedit PASS");
            fflush(stdout);
        } else if (app->text_input_compose_started &&
                   strcmp(app->preedit, "'") == 0) {
            puts("Welcome text-input Compose first-key preedit PASS");
            fflush(stdout);
        } else if (!app->preedit[0]) {
            app->text_input_compose_started = 0;
        }
    }
    if (content_changed && app->text_input_entered &&
        app->text_input_enabled)
        welcome_text_input_send_state(app, 1);
    if (committed_acute_e) {
        puts("Welcome text-input committed UTF-8 acute-e PASS");
        fflush(stdout);
    }
    welcome_present(app);
}

static const struct zwp_text_input_v3_listener welcome_text_input_listener = {
    .enter = welcome_text_input_enter,
    .leave = welcome_text_input_leave,
    .preedit_string = welcome_text_input_preedit,
    .commit_string = welcome_text_input_commit,
    .delete_surrounding_text = welcome_text_input_delete,
    .done = welcome_text_input_done,
};

static int welcome_text_input_start(welcome_app_t *app) {
    if (!welcome_text_input_client_mode(app) ||
        !app->text_input_manager || !app->seat || !app->surface)
        return 0;
    app->text_input = zwp_text_input_manager_v3_get_text_input(
        app->text_input_manager, app->seat);
    if (!app->text_input || zwp_text_input_v3_add_listener(
            app->text_input, &welcome_text_input_listener, app) != 0 ||
        wl_display_roundtrip(app->display) < 0) {
        if (app->text_input) {
            zwp_text_input_v3_destroy(app->text_input);
            app->text_input = NULL;
        }
        puts("Welcome text-input v3 unavailable; keyboard fallback remains active");
        fflush(stdout);
        return 0;
    }
    puts("Welcome text-input v3 client ready");
    fflush(stdout);
    return 0;
}

static void welcome_draw_fluent2_theme_buttons(welcome_app_t *app) {
    if (!app || !app->settings_mode ||
        app->settings_page != SETTINGS_PAGE_THEME || !app->buffer ||
        !app->buffer->pixels || !app->width || !app->height)
        return;
    os_fluent2_canvas_t canvas = {
        .pixels = app->buffer->pixels,
        .width = app->width,
        .height = app->height,
    };
    os_fluent2_palette_t palette = welcome_ui_palette(app);
    for (uint32_t i = 0; i < OS_DESKTOP_DWM_COUNT; ++i) {
        int32_t x0 = (int32_t)welcome_scale_x(app, 24U + 68U * i);
        int32_t y0 = (int32_t)welcome_scale_y(app, 72U);
        int32_t x1 = (int32_t)welcome_scale_x(app, 24U + 68U * i + 64U);
        int32_t y1 = (int32_t)welcome_scale_y(app, 104U);
        if (x1 <= x0 || y1 <= y0) continue;
        int selected = app->dwm_theme_known && app->dwm_theme == i;
        os_fluent2_button(&canvas, &palette, x0, y0,
                          (uint32_t)(x1 - x0), (uint32_t)(y1 - y0),
                          OS_FLUENT2_BUTTON_REST,
                          selected ? OS_FLUENT2_BUTTON_ACCENT : 0U);
    }
    for (uint32_t i = 0; i < 2U; ++i) {
        int32_t x0 = (int32_t)welcome_scale_x(app, i == 0U ? 24U : 162U);
        int32_t y0 = (int32_t)welcome_scale_y(app, 110U);
        int32_t x1 = (int32_t)welcome_scale_x(app, i == 0U ? 158U : 296U);
        int32_t y1 = (int32_t)welcome_scale_y(app, 142U);
        if (x1 <= x0 || y1 <= y0) continue;
        int selected = app->dwm_dark_known && app->dwm_dark == (int)i;
        os_fluent2_button(&canvas, &palette, x0, y0,
                          (uint32_t)(x1 - x0), (uint32_t)(y1 - y0),
                          OS_FLUENT2_BUTTON_REST,
                          selected ? OS_FLUENT2_BUTTON_ACCENT : 0U);
    }
}

static void welcome_draw_fluent2_color_buttons(welcome_app_t *app) {
    if (!app || !app->settings_mode ||
        app->settings_page != SETTINGS_PAGE_COLOR || !app->buffer ||
        !app->buffer->pixels || !app->width || !app->height)
        return;
    os_fluent2_canvas_t canvas = {
        .pixels = app->buffer->pixels,
        .width = app->width,
        .height = app->height,
    };
    for (uint32_t i = 0; i < OS_DESKTOP_ACCENT_COUNT; ++i) {
        int32_t x0 = (int32_t)welcome_scale_x(app, 24U + 68U * i);
        int32_t y0 = (int32_t)welcome_scale_y(app, 72U);
        int32_t x1 = (int32_t)welcome_scale_x(app, 24U + 68U * i + 64U);
        int32_t y1 = (int32_t)welcome_scale_y(app, 104U);
        if (x1 <= x0 || y1 <= y0) continue;
        os_fluent2_palette_t palette = welcome_ui_palette(app);
        int selected = app->desktop_accent_known && app->desktop_accent == i;
        os_fluent2_button(&canvas, &palette, x0, y0,
                          (uint32_t)(x1 - x0), (uint32_t)(y1 - y0),
                          OS_FLUENT2_BUTTON_REST,
                          selected ? OS_FLUENT2_BUTTON_ACCENT : 0U);
    }
}

static void welcome_draw_fluent2_settings_directory(welcome_app_t *app) {
    if (!app || !app->settings_mode || !app->settings_category_directory ||
        !app->buffer || !app->buffer->pixels || !app->width || !app->height)
        return;
    os_fluent2_canvas_t canvas = {
        .pixels = app->buffer->pixels,
        .width = app->width,
        .height = app->height,
    };
    os_fluent2_palette_t palette = welcome_ui_palette(app);
    for (uint32_t i = 0; i < 2U; ++i) {
        int32_t x0 = (int32_t)welcome_scale_x(app, i == 0U ? 24U : 240U);
        int32_t y0 = (int32_t)welcome_scale_y(app, 30U);
        int32_t x1 = (int32_t)welcome_scale_x(app, i == 0U ? 80U : 296U);
        int32_t y1 = (int32_t)welcome_scale_y(app, 45U);
        if (x1 <= x0 || y1 <= y0) continue;
        os_fluent2_button(&canvas, &palette, x0, y0,
                          (uint32_t)(x1 - x0), (uint32_t)(y1 - y0),
                          OS_FLUENT2_BUTTON_REST, 0U);
    }
    uint32_t page = welcome_settings_category_list_page(app);
    uint32_t first = page * SETTINGS_CATEGORY_VISIBLE_COUNT;
    int32_t pane_x0 = (int32_t)welcome_scale_x(app, 18U);
    int32_t pane_x1 = (int32_t)welcome_scale_x(app, 302U);
    int32_t pane_y0 = (int32_t)welcome_scale_y(app, 46U);
    int32_t pane_y1 = (int32_t)welcome_scale_y(app, 148U);
    if (pane_x1 > pane_x0 && pane_y1 > pane_y0)
        os_fluent2_navigation_view(&canvas, &palette, pane_x0, pane_y0,
                                   (uint32_t)(pane_x1 - pane_x0),
                                   (uint32_t)(pane_y1 - pane_y0));
    if (app->settings_selected_category < first ||
        app->settings_selected_category >=
            first + SETTINGS_CATEGORY_VISIBLE_COUNT)
        return;
    uint32_t row = app->settings_selected_category - first;
    int32_t y0 = (int32_t)welcome_scale_y(app, 48U + row * 14U);
    int32_t y1 = (int32_t)welcome_scale_y(app, 48U + row * 14U + 14U);
    int32_t x0 = (int32_t)welcome_scale_x(app, 24U);
    int32_t x1 = (int32_t)welcome_scale_x(app, 296U);
    if (x1 <= x0 || y1 <= y0) return;
    os_fluent2_navigation_item(&canvas, &palette, x0, y0,
                               (uint32_t)(x1 - x0),
                               (uint32_t)(y1 - y0),
                               OS_FLUENT2_LIST_ITEM_SELECTED);
}

static void welcome_draw_fluent2_sideload_infobar(welcome_app_t *app) {
    if (!app || !app->settings_mode ||
        app->settings_page != SETTINGS_PAGE_SIDELOAD || !app->buffer ||
        !app->buffer->pixels || !app->width || !app->height)
        return;
    os_fluent2_canvas_t canvas = {
        .pixels = app->buffer->pixels,
        .width = app->width,
        .height = app->height,
    };
    os_fluent2_palette_t palette = welcome_ui_palette(app);
    int32_t x0 = (int32_t)welcome_scale_x(app, 20U);
    int32_t x1 = (int32_t)welcome_scale_x(app, 300U);
    int32_t y0 = (int32_t)welcome_scale_y(app, 45U);
    int32_t y1 = (int32_t)welcome_scale_y(app, 57U);
    if (x1 <= x0 || y1 <= y0) return;
    os_fluent2_infobar(&canvas, &palette, x0, y0,
                       (uint32_t)(x1 - x0), (uint32_t)(y1 - y0),
                       OS_FLUENT2_INFOBAR_WARNING, 0U);
}

static void welcome_draw_fluent2_filemanager_textbox(welcome_app_t *app) {
    if (!app || !app->file_manager_mode || app->archive_mode ||
        app->file_manager_preview || app->file_manager_action ||
        app->width < 480U || app->height < 270U ||
        app->file_location_editing || app->file_search_editing ||
        !app->buffer || !app->buffer->pixels)
        return;
    os_fluent2_canvas_t canvas = {
        .pixels = app->buffer->pixels,
        .width = app->width,
        .height = app->height,
    };
    os_fluent2_palette_t palette = welcome_ui_palette(app);
    int32_t x0 = (int32_t)welcome_scale_x(app, 74U);
    int32_t x1 = (int32_t)welcome_scale_x(app, 312U);
    int32_t y0 = (int32_t)welcome_scale_y(app, 22U);
    int32_t y1 = (int32_t)welcome_scale_y(app, 38U);
    if (x1 <= x0 || y1 <= y0) return;
    os_fluent2_textbox(&canvas, &palette, x0, y0,
                       (uint32_t)(x1 - x0), (uint32_t)(y1 - y0),
                       OS_FLUENT2_BUTTON_REST, 0U);
}

static void welcome_draw_fluent2_datetime_combo(welcome_app_t *app) {
    if (!app || !app->settings_mode ||
        app->settings_page != SETTINGS_PAGE_DATE_TIME || !app->buffer ||
        !app->buffer->pixels || !app->width || !app->height)
        return;
    os_fluent2_canvas_t canvas = {
        .pixels = app->buffer->pixels,
        .width = app->width,
        .height = app->height,
    };
    os_fluent2_palette_t palette = welcome_ui_palette(app);
    int32_t x0 = (int32_t)welcome_scale_x(app, 24U);
    int32_t x1 = (int32_t)welcome_scale_x(app, 296U);
    int32_t y0 = (int32_t)welcome_scale_y(app, 102U);
    int32_t y1 = (int32_t)welcome_scale_y(app, 128U);
    if (x1 <= x0 || y1 <= y0) return;
    os_fluent2_combobox(&canvas, &palette, x0, y0,
                        (uint32_t)(x1 - x0), (uint32_t)(y1 - y0),
                        app->time_format_known ? OS_FLUENT2_BUTTON_REST
                                               : OS_FLUENT2_BUTTON_DISABLED,
                        0U);
}

static void welcome_draw_fluent2_dock_buttons(welcome_app_t *app) {
    if (!app || !app->settings_mode ||
        app->settings_page != SETTINGS_PAGE_DOCK || !app->buffer ||
        !app->buffer->pixels || !app->width || !app->height)
        return;
    os_fluent2_canvas_t canvas = {
        .pixels = app->buffer->pixels,
        .width = app->width,
        .height = app->height,
    };
    os_fluent2_palette_t palette = welcome_ui_palette(app);
    for (uint32_t i = 0; i < 2U; ++i) {
        int known = i == 0U ? app->dock_visibility_known
                            : app->dock_auto_hide_known;
        int selected = i == 0U ? app->dock_visible : app->dock_auto_hide;
        int32_t x0 = (int32_t)welcome_scale_x(app, 24U);
        int32_t x1 = (int32_t)welcome_scale_x(app, 296U);
        int32_t y0 = (int32_t)welcome_scale_y(app, i == 0U ? 94U : 126U);
        int32_t y1 = (int32_t)welcome_scale_y(app, i == 0U ? 124U : 150U);
        if (x1 <= x0 || y1 <= y0) continue;
        os_fluent2_button(&canvas, &palette, x0, y0,
                          (uint32_t)(x1 - x0), (uint32_t)(y1 - y0),
                          known ? OS_FLUENT2_BUTTON_REST
                                : OS_FLUENT2_BUTTON_DISABLED,
                          known && selected ? OS_FLUENT2_BUTTON_ACCENT : 0U);
    }
}

static void welcome_draw_fluent2_system_ram_ring(welcome_app_t *app) {
    if (!app || !app->settings_mode ||
        app->settings_page != SETTINGS_PAGE_SYSTEM_INFO || !app->buffer ||
        !app->buffer->pixels || !app->width || !app->height ||
        !app->system_info.memory_available ||
        !app->system_info.total_memory_bytes ||
        app->system_info.available_memory_bytes >
            app->system_info.total_memory_bytes)
        return;
    os_fluent2_canvas_t canvas = {
        .pixels = app->buffer->pixels,
        .width = app->width,
        .height = app->height,
    };
    os_fluent2_palette_t palette = welcome_ui_palette(app);
    uint64_t used = app->system_info.total_memory_bytes -
                    app->system_info.available_memory_bytes;
    uint32_t percent = (uint32_t)((used * 100U) /
                                  app->system_info.total_memory_bytes);
    uint32_t diameter = welcome_scale_x(app, 20U);
    if (!diameter) return;
    os_fluent2_progress_ring(&canvas, &palette,
                             (int32_t)welcome_scale_x(app, 272U),
                             (int32_t)welcome_scale_y(app, 78U),
                             diameter, percent, 100U);
}

static void welcome_paint(welcome_app_t *app) {
    static int light_mode_reported;
    static int settings_ui_reported;
    if (app->settings_mode && !settings_ui_reported) {
        if (app->settings_modern_ui) {
            printf("Settings modern UI ready: window=%ux%u layout=%s\n",
                   app->width, app->height,
                   app->width >= 840U ? "two-pane" : "single-pane");
            printf("Settings modern first frame: nav_scroll=%u selected=%u\n",
                   app->settings_nav_scroll,
                   app->settings_selected_category);
        } else {
            printf("Settings compact UI ready: window=%ux%u\n",
                   app->width, app->height);
        }
        fflush(stdout);
        settings_ui_reported = 1;
    }
    if (welcome_light_mode(app) && !light_mode_reported) {
        const char *mode = app->settings_mode ? "Settings" :
            app->file_manager_mode ? "File Manager" :
            app->task_manager_mode ? "Task Manager" :
            app->terminal_mode ? "Terminal" :
            app->notification_center_mode ? "Notification Center" :
            app->clipboard_provider_mode ? "Clipboard Example" :
            app->clock_mode ? "Clock" :
            app->image_viewer_mode ? "Image Viewer" :
            app->text_viewer_mode ? "Text Viewer" : "Welcome";
        printf("Wayland app: light palette active (%s)\n", mode);
        fflush(stdout);
        light_mode_reported = 1;
    }
    if (app->settings_mode && app->settings_modern_ui) {
        welcome_settings_modern_paint(app);
        return;
    }
    if (app->file_manager_mode && app->file_manager_modern_ui) {
        int job_active =
            __atomic_load_n(&app->archive_job.state, __ATOMIC_ACQUIRE) != 0 ||
            __atomic_load_n(&app->transfer_job.state, __ATOMIC_ACQUIRE) != 0;
        if (!app->archive_mode && !app->file_manager_preview && !job_active &&
            (app->file_manager_action == FILE_ACTION_NONE ||
             app->file_manager_action == FILE_ACTION_MENU)) {
            welcome_file_manager_modern_paint(app);
            if (app->file_manager_action == FILE_ACTION_MENU)
                welcome_draw_file_manager_menu_overlay(app);
            return;
        }
    }
    uint32_t settings_list_page =
        welcome_settings_category_list_page(app);
    int file_places = welcome_file_manager_show_places(app);
    uint32_t place_selection_mask = 0U;
    if (file_places)
        for (uint32_t i = 0; i < 3U; ++i)
            if (welcome_file_manager_place_selected(app, i))
                place_selection_mask |= 1U << i;
    for (uint32_t y = 0; y < app->height; ++y) {
        uint32_t design_y = (uint32_t)(((uint64_t)y * WINDOW_HEIGHT) /
                                       app->height);
        int row_place = file_places
            ? welcome_file_manager_place_at(20, (int32_t)design_y) : -1;
        for (uint32_t x = 0; x < app->width; ++x) {
            uint32_t design_x = (uint32_t)(((uint64_t)x * WINDOW_WIDTH) /
                                           app->width);
            uint32_t color = design_y < 38U
                ? OS_FLUENT2_DARK_LAYER : OS_FLUENT2_DARK_CANVAS;
            if (app->notification_center_mode) {
                if (design_x >= 20U && design_x < 100U &&
                    design_y >= 28U && design_y < 44U)
                    color = OS_FLUENT2_DARK_CONTROL;
                else if (design_x >= 20U && design_x < 300U &&
                         design_y >= 48U && design_y < 160U) {
                    uint32_t row = (design_y - 48U) / 14U;
                    if (row < app->notification_record_count &&
                        row == app->notification_selected)
                        color = OS_FLUENT2_DARK_BRAND;
                } else if (design_y >= 160U && design_y < 176U &&
                           design_x >= 24U && design_x < 296U) {
                    color = app->notification_record_count
                        ? (design_x < 160U ? OS_FLUENT2_DARK_CONTROL : OS_FLUENT2_DARK_DANGER_SURFACE)
                        : OS_FLUENT2_DARK_DISABLED;
                }
            } else if (app->settings_mode && app->settings_category_directory) {
                if (design_y >= 30U && design_y < 45U &&
                    ((design_x >= 24U && design_x < 80U) ||
                     (design_x >= 240U && design_x < 296U)))
                    color = OS_FLUENT2_DARK_CONTROL;
                else if (design_y >= 48U && design_y < 146U &&
                         design_x >= 24U && design_x < 296U) {
                    uint32_t row = (design_y - 48U) / 14U;
                    uint32_t visible_category =
                        settings_list_page * SETTINGS_CATEGORY_VISIBLE_COUNT +
                        row;
                    if (row < SETTINGS_CATEGORY_VISIBLE_COUNT &&
                        visible_category ==
                            app->settings_selected_category)
                        color = OS_FLUENT2_DARK_SELECTED;
                }
            } else if (app->settings_mode &&
                       !app->settings_category_controls) {
                if (design_x >= 24U && design_x < 80U &&
                    design_y >= 30U && design_y < 45U)
                    color = OS_FLUENT2_DARK_CONTROL;
                else if (app->settings_page !=
                             SETTINGS_PAGE_UNIMPLEMENTED &&
                         design_x >= 24U && design_x < 296U &&
                         design_y >= 118U && design_y < 142U)
                    color = OS_FLUENT2_DARK_BRAND;
            } else if (app->settings_mode) {
                if (design_x >= 24U && design_x < 80U &&
                    design_y >= 30U && design_y < 45U)
                    color = OS_FLUENT2_DARK_CONTROL;
                else if (app->settings_page == SETTINGS_PAGE_DEFAULT_APPS &&
                         design_x >= 24U && design_x < 296U &&
                         ((design_y >= 84U && design_y < 104U) ||
                          (design_y >= 116U && design_y < 140U)))
                    color = OS_FLUENT2_DARK_CONTROL;
                else if (app->settings_page == SETTINGS_PAGE_SHORTCUTS &&
                         design_x >= 24U && design_x < 296U &&
                         ((design_y >= 68U && design_y < 84U) ||
                          (design_y >= 88U && design_y < 104U) ||
                          (design_y >= 110U && design_y < 126U) ||
                          (design_y >= 132U && design_y < 148U))) {
                    color = OS_FLUENT2_DARK_CONTROL;
                    if (design_y >= 88U && design_y < 104U &&
                        (app->shortcut_modifiers &
                         (1U << ((design_x - 24U) / 68U))))
                        color = OS_FLUENT2_DARK_BRAND;
                }
                else if (app->settings_page == 0 &&
                         design_x >= 24U && design_x < 112U &&
                         design_y >= 96U && design_y < 132U)
                    color = OS_FLUENT2_DARK_SELECTED;
                else if (app->settings_page == 0 &&
                         design_x >= 112U && design_x < 204U &&
                         design_y >= 96U && design_y < 132U)
                    color = OS_FLUENT2_DARK_DANGER_SURFACE;
                else if (app->settings_page == 0 &&
                         design_x >= 204U && design_x < 296U &&
                         design_y >= 96U && design_y < 132U)
                    color = OS_FLUENT2_DARK_CONTROL;
                else if (app->settings_page == 0 &&
                         design_x >= 24U && design_x < 296U &&
                         design_y >= 138U && design_y < 166U)
                    color = OS_FLUENT2_DARK_BRAND;
                else if (app->settings_page == 1 &&
                         design_x >= 24U && design_x < 92U &&
                         design_y >= 130U && design_y < 143U)
                    color = OS_FLUENT2_DARK_CONTROL;
                else if (app->settings_page == 1 &&
                         design_x >= 92U && design_x < 160U &&
                         design_y >= 130U && design_y < 143U)
                    color = OS_FLUENT2_DARK_CONTROL;
                else if (app->settings_page == 1 &&
                         design_x >= 160U && design_x < 228U &&
                         design_y >= 130U && design_y < 143U)
                    color = OS_FLUENT2_DARK_DANGER_SURFACE;
                else if (app->settings_page == 1 &&
                         design_x >= 228U && design_x < 296U &&
                         design_y >= 130U && design_y < 143U)
                    color = OS_FLUENT2_DARK_BRAND;
                else if (app->settings_page == 2 &&
                         design_x >= 24U && design_x < 158U &&
                         design_y >= 82U && design_y < 106U)
                    color = OS_FLUENT2_DARK_CONTROL;
                else if (app->settings_page == 2 &&
                         design_x >= 162U && design_x < 296U &&
                         design_y >= 82U && design_y < 106U)
                    color = OS_FLUENT2_DARK_CONTROL;
                else if (app->settings_page == 2 &&
                         design_x >= 24U && design_x < 112U &&
                         design_y >= 108U && design_y < 138U)
                    color = OS_FLUENT2_DARK_CONTROL;
                else if (app->settings_page == 2 &&
                         design_x >= 112U && design_x < 204U &&
                         design_y >= 108U && design_y < 138U)
                    color = OS_FLUENT2_DARK_CONTROL;
                else if (app->settings_page == 2 &&
                         design_x >= 204U && design_x < 296U &&
                         design_y >= 108U && design_y < 138U)
                    color = OS_FLUENT2_DARK_BRAND;
                else if (app->settings_page == 2 &&
                         design_x >= 24U && design_x < 158U &&
                         design_y >= 140U && design_y < 166U)
                    color = OS_FLUENT2_DARK_BRAND;
                else if (app->settings_page == 2 &&
                         design_x >= 162U && design_x < 296U &&
                         design_y >= 140U && design_y < 166U)
                    color = OS_FLUENT2_DARK_CONTROL;
                else if (app->settings_page == 2 &&
                         design_x >= 24U && design_x < 158U &&
                         design_y >= 155U && design_y < 166U)
                    color = OS_FLUENT2_DARK_CONTROL;
                else if (app->settings_page == 2 &&
                         design_x >= 24U && design_x < 158U &&
                         design_y >= 166U && design_y < 180U)
                    color = OS_FLUENT2_DARK_BRAND;
                else if (app->settings_page == 2 &&
                         design_x >= 162U && design_x < 296U &&
                         design_y >= 166U && design_y < 180U)
                    color = OS_FLUENT2_DARK_BRAND;
                else if (app->settings_page == 3 &&
                         design_x >= 24U && design_x < 296U &&
                         design_y >= 120U && design_y < 144U)
                    color = OS_FLUENT2_DARK_BRAND;
                else if (app->settings_page == 4 &&
                         design_x >= 24U && design_x < 296U &&
                         design_y >= 126U && design_y < 144U)
                    color = OS_FLUENT2_DARK_BRAND;
                else if (app->settings_page == SETTINGS_PAGE_DISPLAY &&
                         design_x >= 24U && design_x < 144U &&
                         design_y >= 110U && design_y < 132U)
                    color = OS_FLUENT2_DARK_CONTROL;
                else if (app->settings_page == SETTINGS_PAGE_DISPLAY &&
                         design_x >= 160U && design_x < 296U &&
                         design_y >= 110U && design_y < 132U)
                    color = OS_FLUENT2_DARK_CONTROL;
                else if (app->settings_page == SETTINGS_PAGE_DISPLAY &&
                         design_x >= 24U && design_x < 296U &&
                         design_y >= 136U && design_y < 156U)
                    color = OS_FLUENT2_DARK_BRAND;
                else if (app->settings_page == SETTINGS_PAGE_AUDIO &&
                         design_x >= 24U && design_x < 96U &&
                         design_y >= 108U && design_y < 132U)
                    color = app->audio_volume_known
                        ? OS_FLUENT2_DARK_CONTROL : OS_FLUENT2_DARK_DISABLED;
                else if (app->settings_page == SETTINGS_PAGE_AUDIO &&
                         design_x >= 100U && design_x < 172U &&
                         design_y >= 108U && design_y < 132U)
                    color = app->audio_volume_known
                        ? OS_FLUENT2_DARK_CONTROL : OS_FLUENT2_DARK_DISABLED;
                else if (app->settings_page == SETTINGS_PAGE_AUDIO &&
                         design_x >= 24U && design_x < 296U &&
                         design_y >= 136U && design_y < 156U)
                    color = OS_FLUENT2_DARK_BRAND;
                else if (app->settings_page == SETTINGS_PAGE_WALLPAPER &&
                         design_x >= 24U && design_x < 296U &&
                         design_y >= 68U && design_y < 116U) {
                    color = welcome_wallpaper_preview_color(
                        app->wallpaper_id, design_y - 68U);
                } else if (app->settings_page == SETTINGS_PAGE_WALLPAPER &&
                           design_x >= 24U && design_x < 296U &&
                           design_y >= 122U && design_y < 146U)
                    color = OS_FLUENT2_DARK_BRAND;
                else if (app->settings_page == SETTINGS_PAGE_COLOR &&
                         design_x >= 24U && design_x < 296U &&
                         design_y >= 72U && design_y < 104U) {
                    uint32_t id = (design_x - 24U) / 68U;
                    os_fluent2_accent_ramp_t accent =
                        os_fluent2_accent_ramp(id);
                    color = app->desktop_accent_known && app->desktop_accent == id
                        ? accent.selected : accent.brand_pressed;
                } else if (app->settings_page == SETTINGS_PAGE_THEME &&
                           design_x >= 24U && design_x < 296U &&
                           design_y >= 72U && design_y < 104U) {
                    uint32_t id = (design_x - 24U) / 68U;
                    if (id >= OS_DESKTOP_DWM_COUNT) id = OS_DESKTOP_DWM_DEFAULT;
                    color = app->dwm_theme_known && app->dwm_theme == id
                        ? OS_FLUENT2_DARK_BRAND : OS_FLUENT2_DARK_CONTROL;
                } else if (app->settings_page == SETTINGS_PAGE_THEME &&
                           design_x >= 24U && design_x < 296U &&
                           design_y >= 110U && design_y < 142U) {
                    int selected = design_x >= 160U ? 1 : 0;
                    color = app->dwm_dark_known && app->dwm_dark == selected
                        ? OS_FLUENT2_DARK_BRAND : OS_FLUENT2_DARK_CONTROL;
                }
                else if (app->settings_page == SETTINGS_PAGE_WINDOW_BEHAVIOR &&
                         ((design_y >= 102U && design_y < 130U) ||
                          (design_y >= 136U && design_y < 156U)) &&
                         design_x >= 24U && design_x < 296U)
                    color = app->window_snap_known ? OS_FLUENT2_DARK_CONTROL : OS_FLUENT2_DARK_DISABLED;
                else if (app->settings_page == SETTINGS_PAGE_SESSION_PASSWORD &&
                         design_x >= 24U && design_x < 296U &&
                         design_y >= 108U && design_y < 140U)
                    color = app->session_lock_known &&
                            (app->session_lock_state == OS_DESKTOP_SESSION_LOCK_PERSISTENT ||
                             app->session_lock_state == OS_DESKTOP_SESSION_LOCK_TEMPORARY)
                        ? OS_FLUENT2_DARK_BRAND : OS_FLUENT2_DARK_DISABLED;
                else if (app->settings_page == SETTINGS_PAGE_DOCK &&
                         design_x >= 24U && design_x < 296U &&
                         design_y >= 94U && design_y < 124U)
                    color = app->dock_visibility_known
                        ? (app->dock_visible ? OS_FLUENT2_DARK_SELECTED : OS_FLUENT2_DARK_DANGER_SURFACE)
                        : OS_FLUENT2_DARK_CONTROL;
                else if (app->settings_page == SETTINGS_PAGE_DOCK &&
                         design_x >= 24U && design_x < 296U &&
                         design_y >= 126U && design_y < 150U)
                    color = app->dock_auto_hide_known
                        ? (app->dock_auto_hide ? OS_FLUENT2_DARK_SELECTED : OS_FLUENT2_DARK_CONTROL)
                        : OS_FLUENT2_DARK_DISABLED;
                else if (app->settings_page == SETTINGS_PAGE_DATE_TIME &&
                         design_x >= 24U && design_x < 296U &&
                         design_y >= 102U && design_y < 128U)
                    color = app->time_format_known
                        ? OS_FLUENT2_DARK_BRAND : OS_FLUENT2_DARK_CONTROL;
                else if (app->settings_page == SETTINGS_PAGE_SIDELOAD &&
                         design_x >= 24U && design_x < 296U &&
                         design_y >= 107U && design_y < 123U)
                    color = app->sideload_confirm_pending
                        ? 0xff805a22U : OS_FLUENT2_DARK_SELECTED;
                else if (app->settings_page == SETTINGS_PAGE_SIDELOAD &&
                         design_x >= 24U && design_x < 296U &&
                         design_y >= 124U && design_y < 143U)
                    color = OS_FLUENT2_DARK_LAYER;
                else if (app->settings_page == SETTINGS_PAGE_SIDELOAD &&
                         design_y >= 145U && design_y < 163U &&
                         design_x >= 24U && design_x < 296U)
                    color = design_x < 88U ||
                            (design_x >= 88U && design_x < 152U)
                        ? OS_FLUENT2_DARK_CONTROL
                        : design_x < 224U ? OS_FLUENT2_DARK_BRAND : OS_FLUENT2_DARK_DANGER_SURFACE;
            } else if (app->terminal_mode) {
                if (design_y >= 144U && design_y < 166U &&
                    design_x >= 16U && design_x < 304U)
                    color = OS_FLUENT2_DARK_LAYER;
            } else if (app->task_manager_mode) {
                if (design_y >= 30U && design_y < 47U &&
                    design_x >= 24U && design_x < 92U)
                    color = OS_FLUENT2_DARK_CONTROL;
                else if (design_y >= 52U && design_y < 122U &&
                         design_x >= 24U && design_x < 296U) {
                    uint32_t row = (design_y - 52U) / 14U;
                    if (row < TASK_MANAGER_VISIBLE_ENTRY_COUNT &&
                        row + (app->task_selected >=
                                   TASK_MANAGER_VISIBLE_ENTRY_COUNT
                                   ? app->task_selected -
                                         TASK_MANAGER_VISIBLE_ENTRY_COUNT + 1U
                                   : 0U) == app->task_selected)
                        color = OS_FLUENT2_DARK_SELECTED;
                } else if (design_y >= 144U && design_y < 166U &&
                           design_x >= 24U && design_x < 154U)
                    color = OS_FLUENT2_DARK_BRAND;
                else if (design_y >= 144U && design_y < 166U &&
                         design_x >= 160U && design_x < 296U)
                    color = app->task_confirm_instance_id
                        ? 0xff7b3038U : OS_FLUENT2_DARK_DANGER_SURFACE;
            } else if (app->file_manager_mode) {
                if (!app->archive_mode && !app->file_manager_preview &&
                    !app->file_manager_action && app->width >= 480U && app->height >= 270U &&
                    design_y >= 3U && design_y < 20U &&
                    design_x >= 240U && design_x < 312U)
                    color = welcome_rounded_contains(design_x, design_y,
                        240U, 3U, 312U, 20U, 5U) ? 0xff30485fU : OS_FLUENT2_DARK_LAYER;
                else if (!app->archive_mode && !app->file_manager_preview &&
                    design_y >= 22U && design_y < 38U &&
                    design_x >= 20U && design_x < 312U) {
                    if (design_x < 47U)
                        color = os_file_history_peek(&app->file_manager_history, -1)
                            ? OS_FLUENT2_DARK_CONTROL : 0xff26313dU;
                    else if (design_x < 74U)
                        color = os_file_history_peek(&app->file_manager_history, 1)
                            ? OS_FLUENT2_DARK_CONTROL : 0xff26313dU;
                    else color = ((app->file_location_editing && app->file_location_select_all) ||
                                  (app->file_search_editing && app->file_search_select_all))
                        ? 0xff365b80U : (app->file_location_editing || app->file_search_editing)
                        ? 0xff192b3dU : 0xff202c39U;
                } else if (file_places && design_y >= 60U && design_y < 160U &&
                           design_x >= 20U && design_x < 94U) {
                    color = row_place >= 0 &&
                        (place_selection_mask & (1U << (uint32_t)row_place)) &&
                        welcome_rounded_contains(design_x, design_y, 20U,
                            g_file_manager_place_rows[row_place], 94U,
                            g_file_manager_place_rows[row_place] + 12U, 4U)
                        ? 0xff365b80U : 0xff202c39U;
                } else if (app->file_manager_preview && design_x >= 96U &&
                    design_x < 224U && design_y >= 144U && design_y < 164U)
                    color = OS_FLUENT2_DARK_BRAND;
                else if (design_y >= 38U && design_y < 58U &&
                         design_x >= 20U && design_x < 312U) {
                    uint32_t left = design_x < 76U ? 20U : design_x < 156U ? 76U :
                                    design_x < 212U ? 156U : design_x < 266U ? 212U : 266U;
                    uint32_t right = left == 20U ? 74U : left == 76U ? 154U :
                                     left == 156U ? 210U : left == 212U ? 264U : 312U;
                    color = welcome_rounded_contains(design_x, design_y,
                        left, 38U, right, 58U, 4U) ? 0xff304153U : OS_FLUENT2_DARK_CANVAS;
                } else if (welcome_file_manager_grid(app) &&
                           design_y >= 60U && design_y < 150U &&
                           design_x >= (file_places ? 100U : 20U) && design_x < 312U) {
                    int cell = welcome_file_manager_grid_cell(app, file_places ? 100U : 20U,
                                                               design_x, design_y);
                    uint32_t columns = welcome_file_manager_grid_columns(app);
                    uint32_t index = app->file_manager_page * welcome_file_manager_page_size(app) +
                                     (uint32_t)cell;
                    uint32_t left = file_places ? 100U : 20U;
                    uint32_t span = 312U - left;
                    uint32_t col = cell >= 0 ? (uint32_t)cell % columns : 0U;
                    uint32_t x0 = left + (span * col + columns - 1U) / columns;
                    uint32_t x1 = left + (span * (col + 1U) + columns - 1U) / columns;
                    uint32_t y0 = 60U + ((uint32_t)cell / columns) * 30U;
                    color = cell >= 0 && index < app->file_manager_entry_count &&
                            os_file_selection_contains(&app->file_selection, index) &&
                            welcome_rounded_contains(design_x, design_y,
                                x0 + 2U, y0 + 1U, x1 - 2U, y0 + 29U, 4U)
                        ? 0xff365b80U : 0xff202c39U;
                } else if (design_y >= 60U && design_y < 151U &&
                           design_x >= (file_places ? 100U : 20U) && design_x < 312U) {
                    uint32_t row = (design_y - 60U) / 13U;
                    uint32_t index = app->file_manager_page *
                        welcome_file_manager_page_size(app) + row;
                    color = index < app->file_manager_entry_count &&
                            os_file_selection_contains(&app->file_selection, index)
                        ? 0xff365b80U : 0xff202c39U;
                }
            } else if (app->text_viewer_mode || app->image_viewer_mode || app->clock_mode) {
                /* A document window has no shell controls behind its text. */
            } else {
                if (design_x >= 24U && design_x < 296U &&
                    design_y >= 92U && design_y < 148U)
                    color = app->highlighted ? 0xff34a878U : OS_FLUENT2_DARK_BRAND;
                else if (design_x >= 24U && design_x < 92U &&
                         design_y >= 46U && design_y < 86U)
                    color = OS_FLUENT2_DARK_SELECTED;
                else if (design_x >= 92U && design_x < 160U &&
                         design_y >= 46U && design_y < 86U)
                    color = OS_FLUENT2_DARK_CONTROL;
                else if (design_x >= 160U && design_x < 228U &&
                         design_y >= 46U && design_y < 86U)
                    color = OS_FLUENT2_DARK_CONTROL;
                else if (design_x >= 228U && design_x < 296U &&
                         design_y >= 46U && design_y < 86U)
                    color = OS_FLUENT2_DARK_DANGER_SURFACE;
            }
            app->buffer->pixels[(size_t)y * app->width + x] =
                welcome_light_background(
                    app, welcome_accent_background(app, color));
        }
    }
    welcome_draw_fluent2_theme_buttons(app);
    welcome_draw_fluent2_color_buttons(app);
    welcome_draw_fluent2_settings_directory(app);
    welcome_draw_fluent2_sideload_infobar(app);
    welcome_draw_fluent2_filemanager_textbox(app);
    welcome_draw_fluent2_datetime_combo(app);
    welcome_draw_fluent2_dock_buttons(app);
    welcome_draw_fluent2_system_ram_ring(app);
    welcome_draw_fluent2_file_manager_menu(app);
    if (app->settings_mode) {
        welcome_draw_text(app, "SYSTEM SETTINGS", welcome_scale_x(app, 16U),
                          welcome_scale_y(app, 14U), OS_FLUENT2_DARK_TEXT);
        if (app->settings_category_directory) {
            uint32_t page = welcome_settings_category_list_page(app);
            uint32_t page_count = welcome_settings_category_page_count();
            uint32_t first = page * SETTINGS_CATEGORY_VISIBLE_COUNT;
            char page_label[32];
            welcome_draw_text(app, "PREV", welcome_scale_x(app, 34U),
                              welcome_scale_y(app, 34U), OS_FLUENT2_DARK_TEXT);
            snprintf(page_label, sizeof(page_label), "PAGE %u OF %u",
                     page + 1U, page_count);
            welcome_draw_text(app, page_label, welcome_scale_x(app, 111U),
                              welcome_scale_y(app, 34U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            welcome_draw_text(app, "NEXT", welcome_scale_x(app, 250U),
                              welcome_scale_y(app, 34U), OS_FLUENT2_DARK_TEXT);
            for (uint32_t row = 0;
                 row < SETTINGS_CATEGORY_VISIBLE_COUNT; ++row) {
                uint32_t index = first + row;
                if (index >= SETTINGS_CATEGORY_COUNT) break;
                const welcome_settings_category_t *category =
                    &g_settings_categories[index];
                const char *state = category->page ==
                        SETTINGS_PAGE_UNIMPLEMENTED
                    ? "UNIMPLEMENTED" : "PARTIAL";
                uint32_t y = 50U + row * 14U;
                welcome_draw_text(app, category->name,
                                  welcome_scale_x(app, 34U),
                                  welcome_scale_y(app, y),
                                  OS_FLUENT2_DARK_TEXT);
                welcome_draw_text(app, state, welcome_scale_x(app, 218U),
                                  welcome_scale_y(app, y),
                                  category->page ==
                                          SETTINGS_PAGE_UNIMPLEMENTED
                                      ? 0xffffd28aU : 0xffa9c5b0U);
            }
            welcome_draw_text(app, "UP/DOWN SELECT  ENTER OPEN",
                              welcome_scale_x(app, 31U),
                              welcome_scale_y(app, 152U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            welcome_draw_fluent2_settings_menu(app);
            return;
        }

        if (app->settings_selected_category >= SETTINGS_CATEGORY_COUNT)
            app->settings_selected_category = 0;
        const welcome_settings_category_t *category =
            &g_settings_categories[app->settings_selected_category];
        welcome_draw_text(app, "BACK", welcome_scale_x(app, 35U),
                          welcome_scale_y(app, 34U), OS_FLUENT2_DARK_TEXT);
        welcome_draw_text(app, category->name, welcome_scale_x(app, 91U),
                          welcome_scale_y(app, 34U), OS_FLUENT2_DARK_TEXT);
        if (!app->settings_category_controls) {
            welcome_draw_text(app,
                category->page == SETTINGS_PAGE_UNIMPLEMENTED
                    ? "NOT IMPLEMENTED" : "PARTIAL",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 55U),
                category->page == SETTINGS_PAGE_UNIMPLEMENTED
                    ? 0xffffd28aU : 0xffa9c5b0U);
            welcome_draw_text(app, category->description,
                              welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 72U), OS_FLUENT2_DARK_TEXT_SECONDARY);
            if (category->page == SETTINGS_PAGE_UNIMPLEMENTED) {
                welcome_draw_text(app, "NO CONTROLS ARE AVAILABLE",
                                  welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 119U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            } else {
                welcome_draw_text(app, "OPEN AVAILABLE CONTROLS",
                                  welcome_scale_x(app, 64U),
                                  welcome_scale_y(app, 126U), OS_FLUENT2_DARK_TEXT);
            }
            welcome_draw_text(app, "ESC TO RETURN TO CATEGORIES",
                              welcome_scale_x(app, 31U),
                              welcome_scale_y(app, 146U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            return;
        }
        if (app->settings_page == 1) {
            char value[40];
            if (app->settings_app_count &&
                app->selected_app_index < app->settings_app_count) {
                uint32_t flags = app->settings_app_capabilities[
                    app->selected_app_index];
                snprintf(value, sizeof(value), "APP %u OF %u - SYSTEM POLICY",
                         app->selected_app_index + 1U,
                         app->settings_app_count);
                welcome_draw_text(app, value, welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 54U), OS_FLUENT2_DARK_TEXT_TERTIARY);
                welcome_draw_text(app,
                    g_builtin_apps[app->selected_app_index].display_name,
                    welcome_scale_x(app, 24U), welcome_scale_y(app, 67U),
                    OS_FLUENT2_DARK_TEXT);
                welcome_draw_text(app,
                    g_builtin_apps[app->selected_app_index].application_id,
                    welcome_scale_x(app, 24U), welcome_scale_y(app, 79U),
                    OS_FLUENT2_DARK_TEXT_TERTIARY);
                const os_builtin_app_entry_v1_t *selected_app =
                    &g_builtin_apps[app->selected_app_index];
                if (flags & OS_APP_CAPABILITY_DRIVER_CONTROL)
                    welcome_draw_text(app, "DRIVER CONTROL",
                        welcome_scale_x(app, 24U),
                        welcome_scale_y(app, 88U), 0xffffd28aU);
                if (flags & OS_APP_CAPABILITY_DESKTOP_CONTROL)
                    welcome_draw_text(app, "DESKTOP CONTROL",
                        welcome_scale_x(app, 158U),
                        welcome_scale_y(app, 88U), 0xffffd28aU);
                if (flags & OS_APP_CAPABILITY_INPUT_METHOD)
                    welcome_draw_text(app, "INPUT METHOD",
                        welcome_scale_x(app, 24U),
                        welcome_scale_y(app, 88U), 0xffffd28aU);
                if (flags & OS_APP_CAPABILITY_NETWORK_CONNECT)
                    welcome_draw_text(app, "NETWORK OUTBOUND",
                        welcome_scale_x(app, 24U),
                        welcome_scale_y(app, 88U), 0xffffd28aU);
                if (flags & OS_APP_CAPABILITY_NETWORK_LISTEN)
                    welcome_draw_text(app, "NETWORK LISTEN",
                        welcome_scale_x(app, 158U),
                        welcome_scale_y(app, 88U), 0xffffd28aU);
                uint32_t declared = app->settings_app_network_declared[
                    app->selected_app_index];
                uint32_t granted = app->settings_app_network_granted[
                    app->selected_app_index];
                if (declared & OS_APP_CAPABILITY_NETWORK_CONNECT) {
                    welcome_draw_text(app,
                        (granted & OS_APP_CAPABILITY_NETWORK_CONNECT)
                            ? "OUTBOUND IPV4: APPROVED (CLICK/G)"
                            : "OUTBOUND IPV4: BLOCKED (CLICK/G)",
                        welcome_scale_x(app, 24U),
                        welcome_scale_y(app, 96U), 0xffffd28aU);
                }
                if (declared & OS_APP_CAPABILITY_NETWORK_LISTEN) {
                    welcome_draw_text(app,
                        (granted & OS_APP_CAPABILITY_NETWORK_LISTEN)
                            ? "LISTEN IPV4: APPROVED (CLICK/G)"
                            : "LISTEN IPV4: BLOCKED (CLICK/G)",
                        welcome_scale_x(app, 24U),
                        welcome_scale_y(app, 104U), 0xffffd28aU);
                }
                if (declared & OS_APP_CAPABILITY_PRINTER_SUBMIT) {
                    welcome_draw_text(app,
                        (granted & OS_APP_CAPABILITY_PRINTER_SUBMIT)
                            ? "PRINT JOBS: APPROVED (CLICK/G)"
                            : "PRINT JOBS: BLOCKED (CLICK/G)",
                        welcome_scale_x(app, 24U),
                        welcome_scale_y(app, 112U), 0xffffd28aU);
                }
                if (declared & OS_APP_CAPABILITY_NOTIFICATION_SEND) {
                    welcome_draw_text(app,
                        (granted & OS_APP_CAPABILITY_NOTIFICATION_SEND)
                            ? "NOTIFICATIONS: APPROVED (CLICK/G)"
                            : "NOTIFICATIONS: BLOCKED (CLICK/G)",
                        welcome_scale_x(app, 24U),
                        welcome_scale_y(app, 120U), 0xffffd28aU);
                }
                if (!declared && selected_app->requested_permission_count) {
                    const os_app_permission_request_v1_t *request =
                        &selected_app->requested_permissions[0];
                    char request_label[48];
                    snprintf(request_label, sizeof(request_label),
                             "REQUEST: %.31s", request->name);
                    welcome_draw_text(app, request_label,
                        welcome_scale_x(app, 24U),
                        welcome_scale_y(app, 96U), 0xffffd28aU);
                    welcome_draw_text(app,
                        "NO USER GRANT HANDLER FOR THIS PERMISSION",
                        welcome_scale_x(app, 24U),
                        welcome_scale_y(app, 104U), OS_FLUENT2_DARK_TEXT_TERTIARY);
                } else if (!declared) {
                    welcome_draw_text(app, "NO APP PERMISSION REQUESTS",
                        welcome_scale_x(app, 24U),
                        welcome_scale_y(app, 96U), 0xffa9c5b0U);
                }
                if (!flags)
                    welcome_draw_text(app, "NO EXTRA SYSTEM RIGHTS",
                        welcome_scale_x(app, 24U),
                        welcome_scale_y(app, 88U), 0xffa9c5b0U);
            } else {
                welcome_draw_text(app, "APP CATALOG UNAVAILABLE",
                                  welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 65U), OS_FLUENT2_DARK_TEXT);
            }
            welcome_draw_text(app, "PREV", welcome_scale_x(app, 31U),
                              welcome_scale_y(app, 130U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "NEXT", welcome_scale_x(app, 85U),
                              welcome_scale_y(app, 130U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "CLEAR", welcome_scale_x(app, 133U),
                              welcome_scale_y(app, 130U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "TEST", welcome_scale_x(app, 193U),
                              welcome_scale_y(app, 130U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "REFRESH", welcome_scale_x(app, 242U),
                              welcome_scale_y(app, 130U), OS_FLUENT2_DARK_TEXT);
            snprintf(value, sizeof(value), "CLIP:%s PRI:%s C:CLEAR T:TEST",
                     app->control_selection_available ? "SET" : "EMPTY",
                     app->control_primary_selection_available
                         ? "SET" : "EMPTY");
            welcome_draw_text(app, value, welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 158U), OS_FLUENT2_DARK_TEXT_SECONDARY);
            welcome_draw_text(app, app->settings_last_app_summary,
                              welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 145U), OS_FLUENT2_DARK_TEXT_TERTIARY);
        } else if (app->settings_page == 2) {
            char value[40];
            snprintf(value, sizeof(value), "WORKSPACE %u OF %u",
                     app->active_workspace + 1U,
                     OS_DESKTOP_WORKSPACE_COUNT_V1);
            welcome_draw_text(app, value, welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 57U), OS_FLUENT2_DARK_TEXT);
            if (app->desktop_target_window)
                snprintf(value, sizeof(value), "W%u: %.31s",
                         app->desktop_target_workspace + 1U,
                         app->desktop_target_title);
            else
                snprintf(value, sizeof(value), "WINDOW: NONE");
            welcome_draw_text(app, value, welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 72U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            welcome_draw_text(app, "PREV WINDOW",
                              welcome_scale_x(app, 33U),
                              welcome_scale_y(app, 90U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "NEXT WINDOW",
                              welcome_scale_x(app, 183U),
                              welcome_scale_y(app, 90U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "PREV", welcome_scale_x(app, 50U),
                              welcome_scale_y(app, 119U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "NEXT", welcome_scale_x(app, 143U),
                              welcome_scale_y(app, 119U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "MOVE NEXT", welcome_scale_x(app, 218U),
                              welcome_scale_y(app, 119U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app,
                app->keyboard_layout == OS_DESKTOP_KEYBOARD_LAYOUT_DVORAK
                    ? "KEYBOARD DVORAK (L)" : "KEYBOARD US (L)",
                welcome_scale_x(app, 27U), welcome_scale_y(app, 149U),
                OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, app->desktop_status[0]
                ? app->desktop_status : "DESKTOP CONTROL READY",
                welcome_scale_x(app, 164U), welcome_scale_y(app, 149U),
                OS_FLUENT2_DARK_TEXT_SECONDARY);
            if (app->keyboard_repeat_rate_hz) {
                snprintf(value, sizeof(value), "REPEAT %u HZ / %u MS",
                         app->keyboard_repeat_rate_hz,
                         app->keyboard_repeat_delay_ms);
            } else {
                snprintf(value, sizeof(value), "REPEAT OFF / %u MS",
                         app->keyboard_repeat_delay_ms);
            }
            welcome_draw_text(app, value, welcome_scale_x(app, 27U),
                              welcome_scale_y(app, 158U), OS_FLUENT2_DARK_TEXT);
            snprintf(value, sizeof(value), "SPEED %u%% (M)",
                     app->pointer_speed_percent);
            welcome_draw_text(app, value, welcome_scale_x(app, 27U),
                              welcome_scale_y(app, 168U), OS_FLUENT2_DARK_TEXT);
            snprintf(value, sizeof(value), "SIZE %u%% (C)",
                     app->cursor_size_percent);
            welcome_draw_text(app, value, welcome_scale_x(app, 165U),
                              welcome_scale_y(app, 168U), OS_FLUENT2_DARK_TEXT);
        } else if (app->settings_page == 3) {
            const welcome_storage_volume_t *data =
                &app->storage_volumes[OS_DESKTOP_STORAGE_VOLUME_DATA];
            const welcome_storage_volume_t *ext =
                &app->storage_volumes[OS_DESKTOP_STORAGE_VOLUME_EXT];
            char value[64];
            welcome_draw_text(app, "DATA (PERSISTENT)",
                              welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 54U), OS_FLUENT2_DARK_TEXT);
            if (data->available) {
                snprintf(value, sizeof(value), "FREE %llu MB / %llu MB TOTAL",
                         (unsigned long long)(data->available_bytes >> 20),
                         (unsigned long long)(data->total_bytes >> 20));
                welcome_draw_text(app, value, welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 68U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            } else {
                welcome_draw_text(app, "VOLUME NOT MOUNTED",
                                  welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 68U), 0xffffd28aU);
            }
            welcome_draw_text(app, "EXT (VOLATILE RAM)",
                              welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 87U), OS_FLUENT2_DARK_TEXT);
            if (ext->available) {
                snprintf(value, sizeof(value), "FREE %llu MB / %llu MB TOTAL",
                         (unsigned long long)(ext->available_bytes >> 20),
                         (unsigned long long)(ext->total_bytes >> 20));
                welcome_draw_text(app, value, welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 101U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            } else {
                welcome_draw_text(app, "CAPACITY UNAVAILABLE",
                                  welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 101U), 0xffffd28aU);
            }
            welcome_draw_text(app, "REFRESH STORAGE",
                              welcome_scale_x(app, 102U),
                              welcome_scale_y(app, 129U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, app->desktop_status[0]
                ? app->desktop_status : "STORAGE STATUS",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 146U),
                OS_FLUENT2_DARK_TEXT_SECONDARY);
        } else if (app->settings_page == 4) {
            char value[64];
            const char *architecture =
                app->system_info.architecture == OS_LINUX_SYSTEM_ARCH_X86_64
                    ? "X86_64"
                    : app->system_info.architecture ==
                              OS_LINUX_SYSTEM_ARCH_AARCH64
                        ? "AARCH64" : "UNAVAILABLE";
            welcome_draw_text(app, "PRODUCT: OS",
                              welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 52U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "PRODUCT VERSION: UNSET",
                              welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 61U), 0xffffd28aU);
            snprintf(value, sizeof(value), "ARCHITECTURE: %s", architecture);
            welcome_draw_text(app, value, welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 70U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            if (app->system_info.abi_available) {
                snprintf(value, sizeof(value), "KERNEL ABI %u.%u",
                         app->system_info.kernel_abi_major,
                         app->system_info.kernel_abi_minor);
                welcome_draw_text(app, value, welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 79U), OS_FLUENT2_DARK_TEXT_TERTIARY);
                snprintf(value, sizeof(value), "ONLINE CPU CORES: %u",
                         app->system_info.online_cpu_count);
                welcome_draw_text(app, value, welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 88U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            } else {
                welcome_draw_text(app, "KERNEL ABI: UNAVAILABLE",
                                  welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 79U), 0xffffd28aU);
                welcome_draw_text(app, "CPU CORES: UNAVAILABLE",
                                  welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 88U), 0xffffd28aU);
            }
            if (app->system_info.memory_available) {
                snprintf(value, sizeof(value), "RAM %llu MB FREE / %llu MB",
                         (unsigned long long)(
                             app->system_info.available_memory_bytes >> 20),
                         (unsigned long long)(
                             app->system_info.total_memory_bytes >> 20));
                welcome_draw_text(app, value, welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 99U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            } else {
                welcome_draw_text(app, "RAM CAPACITY UNAVAILABLE",
                                  welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 99U), 0xffffd28aU);
            }
            if (app->system_info.display_available) {
                snprintf(value, sizeof(value), "FRAMEBUFFER %llu X %llu",
                         (unsigned long long)
                             app->system_info.display_width,
                         (unsigned long long)
                             app->system_info.display_height);
                welcome_draw_text(app, value, welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 109U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            } else {
                welcome_draw_text(app, "DISPLAY INFO UNAVAILABLE",
                                  welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 109U), 0xffffd28aU);
            }
            welcome_draw_text(app, "CPU MODEL: NOT EXPOSED",
                              welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 119U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            welcome_draw_text(app, "REFRESH INFO",
                              welcome_scale_x(app, 126U),
                              welcome_scale_y(app, 132U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, app->desktop_status[0]
                ? app->desktop_status : "SYSTEM INFO",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 146U),
                OS_FLUENT2_DARK_TEXT_SECONDARY);
        } else if (app->settings_page == SETTINGS_PAGE_DISPLAY) {
            char mode_text[64];
            if (!app->display_mode_known || !app->display_mode_count) {
                welcome_draw_text(app, "DISPLAY MODE SERVICE UNAVAILABLE",
                                  welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 60U), 0xffffd28aU);
            } else {
                snprintf(mode_text, sizeof(mode_text), "MODE %u OF %u",
                         app->display_selected_mode_index + 1U,
                         app->display_mode_count);
                welcome_draw_text(app, mode_text,
                                  welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 51U), OS_FLUENT2_DARK_TEXT_TERTIARY);
                snprintf(mode_text, sizeof(mode_text), "%ux%u",
                         app->display_mode_width,
                         app->display_mode_height);
                welcome_draw_text(app, mode_text,
                                  welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 68U), OS_FLUENT2_DARK_TEXT);
                if (app->display_mode_refresh_millihz) {
                    uint32_t hz_whole =
                        app->display_mode_refresh_millihz / 1000U;
                    uint32_t hz_fraction =
                        (app->display_mode_refresh_millihz % 1000U) / 10U;
                    snprintf(mode_text, sizeof(mode_text),
                             "REFRESH %u.%02u HZ",
                             hz_whole, hz_fraction);
                } else {
                    snprintf(mode_text, sizeof(mode_text),
                             "REFRESH RATE UNKNOWN");
                }
                welcome_draw_text(app, mode_text,
                                  welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 84U), OS_FLUENT2_DARK_TEXT_TERTIARY);
                welcome_draw_text(app,
                    app->display_selected_mode_index ==
                            app->display_current_mode_index
                        ? "CURRENT MODE"
                        : (app->display_mode_flags &
                               OS_GPU_OUTPUT_V2_MODE_FLAG_PREFERRED)
                            ? "PREFERRED MODE" : "SUPPORTED MODE",
                    welcome_scale_x(app, 24U),
                    welcome_scale_y(app, 98U), OS_FLUENT2_DARK_TEXT_TERTIARY);
                welcome_draw_text(app, "PREVIOUS",
                                  welcome_scale_x(app, 42U),
                                  welcome_scale_y(app, 119U), OS_FLUENT2_DARK_TEXT);
                welcome_draw_text(app, "NEXT",
                                  welcome_scale_x(app, 213U),
                                  welcome_scale_y(app, 119U), OS_FLUENT2_DARK_TEXT);
                welcome_draw_text(app, "APPLY DISPLAY MODE",
                                  welcome_scale_x(app, 82U),
                                  welcome_scale_y(app, 143U), OS_FLUENT2_DARK_TEXT);
            }
            welcome_draw_text(app, "LEFT/RIGHT SELECT  ENTER APPLY",
                              welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 158U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            welcome_draw_text(app, app->desktop_status[0]
                ? app->desktop_status : "MODE APPLIES TO THIS OUTPUT",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 173U),
                OS_FLUENT2_DARK_TEXT_SECONDARY);
        } else if (app->settings_page == SETTINGS_PAGE_DEFAULT_APPS) {
            const os_builtin_app_entry_v1_t *handler = desktop_handler_by_id(
                g_builtin_apps, sizeof(g_builtin_apps) / sizeof(g_builtin_apps[0]),
                app->handler_type, app->handler_entry_id, NULL);
            char label[64];
            snprintf(label, sizeof(label), "TYPE  %s", desktop_handler_mime(
                app->handler_type) ? desktop_handler_mime(app->handler_type) : "UNKNOWN");
            welcome_draw_text(app, label, welcome_scale_x(app, 48U),
                              welcome_scale_y(app, 54U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "<", welcome_scale_x(app, 30U),
                              welcome_scale_y(app, 54U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, ">", welcome_scale_x(app, 278U),
                              welcome_scale_y(app, 54U), OS_FLUENT2_DARK_TEXT);
            snprintf(label, sizeof(label), "%.42s", handler ? handler->display_name : "UNAVAILABLE");
            welcome_draw_text(app, label, welcome_scale_x(app, 48U),
                              welcome_scale_y(app, 89U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "<", welcome_scale_x(app, 30U),
                              welcome_scale_y(app, 89U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, ">", welcome_scale_x(app, 278U),
                              welcome_scale_y(app, 89U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "APPLY", welcome_scale_x(app, 48U),
                              welcome_scale_y(app, 121U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "RESTORE DEFAULT", welcome_scale_x(app, 168U),
                              welcome_scale_y(app, 121U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "UP/DOWN TYPE  LEFT/RIGHT APP  ENTER APPLY",
                              welcome_scale_x(app, 24U), welcome_scale_y(app, 149U),
                              OS_FLUENT2_DARK_TEXT_TERTIARY);
            welcome_draw_text(app, app->desktop_status, welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 166U), OS_FLUENT2_DARK_TEXT_SECONDARY);
        } else if (app->settings_page == SETTINGS_PAGE_SHORTCUTS) {
            char label[64], key_name[20];
            snprintf(label, sizeof(label), "%u/%u  %s", app->shortcut_slot + 1U,
                     DESKTOP_SHORTCUT_BINDING_COUNT,
                     welcome_shortcut_action_name(app->shortcut_slot));
            welcome_draw_text(app, label, welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 52U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "<", welcome_scale_x(app, 35U),
                              welcome_scale_y(app, 71U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, app->shortcut_known
                ? welcome_shortcut_key_name(app->shortcut_key, key_name,
                                             sizeof(key_name))
                : "UNAVAILABLE", welcome_scale_x(app, 120U),
                welcome_scale_y(app, 71U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, ">", welcome_scale_x(app, 275U),
                              welcome_scale_y(app, 71U), OS_FLUENT2_DARK_TEXT);
            static const char *const modifiers[4] = {"SHIFT", "CTRL", "ALT", "META"};
            for (unsigned i = 0; i < 4; ++i)
                welcome_draw_text(app, modifiers[i],
                    welcome_scale_x(app, 32U + i * 68U),
                    welcome_scale_y(app, 91U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "PREVIOUS ACTION", welcome_scale_x(app, 35U),
                              welcome_scale_y(app, 113U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "NEXT ACTION", welcome_scale_x(app, 177U),
                              welcome_scale_y(app, 113U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "APPLY", welcome_scale_x(app, 34U),
                              welcome_scale_y(app, 135U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "DISABLE", welcome_scale_x(app, 124U),
                              welcome_scale_y(app, 135U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "RESET ALL", welcome_scale_x(app, 213U),
                              welcome_scale_y(app, 135U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "UP/DOWN ACTION  LEFT/RIGHT KEY  1-4 MOD",
                              welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 155U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            welcome_draw_text(app, app->desktop_status, welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 169U), OS_FLUENT2_DARK_TEXT_SECONDARY);
        } else if (app->settings_page == SETTINGS_PAGE_AUDIO) {
            char value[40];
            const uint64_t expected_format =
                ((uint64_t)OS_AUDIO_OUTPUT_RATE_HZ << 32) |
                ((uint64_t)OS_AUDIO_OUTPUT_CHANNELS << 16) |
                OS_AUDIO_OUTPUT_FRAME_BYTES;
            welcome_draw_text(app,
                app->audio_state_known && app->audio_output_format
                    ? "OUTPUT DEVICE READY"
                    : "OUTPUT DEVICE UNAVAILABLE",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 53U),
                app->audio_state_known && app->audio_output_format
                    ? OS_FLUENT2_DARK_TEXT : 0xffffd28aU);
            welcome_draw_text(app,
                app->audio_state_known &&
                        app->audio_output_format == expected_format
                    ? "48 KHZ STEREO S16LE" : "FORMAT UNAVAILABLE",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 69U),
                app->audio_state_known &&
                        app->audio_output_format == expected_format
                    ? OS_FLUENT2_DARK_TEXT_TERTIARY : 0xffffd28aU);
            if (app->audio_volume_known) {
                snprintf(value, sizeof(value), "MASTER VOLUME %u%%",
                         app->audio_volume);
                welcome_draw_text(app, value,
                                  welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 88U), OS_FLUENT2_DARK_TEXT);
            } else {
                welcome_draw_text(app, "MASTER VOLUME UNAVAILABLE",
                                  welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 88U), 0xffffd28aU);
            }
            welcome_draw_text(app, "- 5%",
                              welcome_scale_x(app, 47U),
                              welcome_scale_y(app, 123U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "+ 5%",
                              welcome_scale_x(app, 121U),
                              welcome_scale_y(app, 123U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "TEST OUTPUT",
                              welcome_scale_x(app, 115U),
                              welcome_scale_y(app, 151U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "LEFT / RIGHT VOLUME  ENTER TEST",
                              welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 165U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            welcome_draw_text(app, app->desktop_status[0]
                ? app->desktop_status : "AUDIO SETTINGS",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 173U),
                OS_FLUENT2_DARK_TEXT_SECONDARY);
        } else if (app->settings_page == SETTINGS_PAGE_WALLPAPER) {
            static const char *const names[OS_DESKTOP_WALLPAPER_COUNT] = {
                "DEFAULT", "BLUE HORIZON", "AURORA", "DUSK",
            };
            uint32_t id = app->wallpaper_id < OS_DESKTOP_WALLPAPER_COUNT
                ? app->wallpaper_id : OS_DESKTOP_WALLPAPER_DEFAULT;
            welcome_draw_text(app,
                              app->wallpaper_custom
                                  ? "CUSTOM WALLPAPER ACTIVE"
                                  : "BUILT-IN GRADIENT PRESET",
                              welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 53U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            welcome_draw_text(app,
                              app->wallpaper_custom
                                  ? "CUSTOM BMP IMAGE" : names[id],
                              welcome_scale_x(app, 30U),
                              welcome_scale_y(app, 88U), 0xffffffffU);
            welcome_draw_text(app,
                              app->wallpaper_custom
                                  ? "CHOOSE A PRESET TO REPLACE"
                                  : "NEXT PRESET (CLICK / RIGHT)",
                              welcome_scale_x(app, 53U),
                              welcome_scale_y(app, 130U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app,
                              app->wallpaper_custom
                                  ? "IMPORT BMP IN FILE MANAGER"
                                  : "LEFT / RIGHT TO CHANGE",
                              welcome_scale_x(app, 73U),
                              welcome_scale_y(app, 151U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            welcome_draw_text(app, app->desktop_status[0]
                ? app->desktop_status : "CUSTOM IMAGE IMPORT UNAVAILABLE",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 169U),
                OS_FLUENT2_DARK_TEXT_SECONDARY);
        } else if (app->settings_page == SETTINGS_PAGE_COLOR) {
            static const char *const names[OS_DESKTOP_ACCENT_COUNT] = {
                "BLUE", "TEAL", "VIOLET", "AMBER",
            };
            welcome_draw_text(app, "DESKTOP ACCENT COLOR", welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 53U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            for (uint32_t i = 0; i < OS_DESKTOP_ACCENT_COUNT; ++i)
                welcome_draw_text(app, names[i], welcome_scale_x(app, 30U + 68U * i),
                                  welcome_scale_y(app, 84U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, !app->desktop_accent_known ? "COLOR UNAVAILABLE" :
                              "SELECT A COLOR OR USE LEFT / RIGHT",
                              welcome_scale_x(app, 24U), welcome_scale_y(app, 119U),
                              OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, app->desktop_status, welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 169U), OS_FLUENT2_DARK_TEXT_SECONDARY);
        } else if (app->settings_page == SETTINGS_PAGE_THEME) {
            static const char *const names[OS_DESKTOP_DWM_COUNT] = {
                "WIN 11", "WIN 10", "WIN 7", "FLUENT 2",
            };
            welcome_draw_text(app, "DWM WINDOW STYLE", welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 53U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            for (uint32_t i = 0; i < OS_DESKTOP_DWM_COUNT; ++i)
                welcome_draw_text(app, names[i], welcome_scale_x(app, 30U + 68U * i),
                                  welcome_scale_y(app, 84U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "LIGHT", welcome_scale_x(app, 70U),
                              welcome_scale_y(app, 119U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "DARK", welcome_scale_x(app, 208U),
                              welcome_scale_y(app, 119U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, app->desktop_status, welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 169U), OS_FLUENT2_DARK_TEXT_SECONDARY);
        } else if (app->settings_page == SETTINGS_PAGE_SESSION_PASSWORD) {
            welcome_draw_text(app, "SESSION LOCK PASSWORD", welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 55U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            welcome_draw_text(app, !app->session_lock_known ? "SERVICE UNAVAILABLE" :
                app->session_lock_state == OS_DESKTOP_SESSION_LOCK_PERSISTENT ? "PASSWORD SAVED TO DATA" :
                app->session_lock_state == OS_DESKTOP_SESSION_LOCK_TEMPORARY ? "PASSWORD LASTS UNTIL RESTART" :
                app->session_lock_state == OS_DESKTOP_SESSION_LOCK_STORAGE_ERROR ? "STORAGE ERROR" : "PRESS SUPER+L TO SET A PASSWORD",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 77U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "CHANGE PASSWORD", welcome_scale_x(app, 99U),
                              welcome_scale_y(app, 119U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "VERIFY CURRENT PASSWORD TO CONTINUE", welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 151U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            welcome_draw_text(app, app->desktop_status, welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 169U), OS_FLUENT2_DARK_TEXT_SECONDARY);
        } else if (app->settings_page == SETTINGS_PAGE_WINDOW_BEHAVIOR) {
            char value[64];
            welcome_draw_text(app, "WINDOW EDGE SNAPPING", welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 55U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            if (!app->window_snap_known) snprintf(value, sizeof(value), "SETTINGS UNAVAILABLE");
            else if (!app->window_snap_distance) snprintf(value, sizeof(value), "SNAPPING OFF");
            else snprintf(value, sizeof(value), "CAPTURE %u PX / RELEASE %u PX",
                app->window_snap_distance, 2U * app->window_snap_distance);
            welcome_draw_text(app, value, welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 76U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "-  DECREASE", welcome_scale_x(app, 32U),
                              welcome_scale_y(app, 111U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "+  INCREASE", welcome_scale_x(app, 170U),
                              welcome_scale_y(app, 111U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "D  RESET TO DEFAULT", welcome_scale_x(app, 32U),
                              welcome_scale_y(app, 141U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, app->desktop_status, welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 169U), OS_FLUENT2_DARK_TEXT_SECONDARY);
        } else if (app->settings_page == SETTINGS_PAGE_DOCK) {
            welcome_draw_text(app, "TASKBAR / DOCK",
                              welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 55U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            welcome_draw_text(app,
                !app->dock_visibility_known ? "VISIBILITY UNAVAILABLE"
                : app->dock_visible ? "DOCK IS VISIBLE" : "DOCK IS HIDDEN",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 76U),
                app->dock_visibility_known ? OS_FLUENT2_DARK_TEXT : 0xffffd28aU);
            welcome_draw_text(app,
                !app->dock_visibility_known ? "REFRESH DOCK STATE"
                : app->dock_visible ? "HIDE DOCK" : "SHOW DOCK",
                welcome_scale_x(app, 112U), welcome_scale_y(app, 111U),
                OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app,
                !app->dock_auto_hide_known ? "A  REFRESH AUTO-HIDE"
                : app->dock_auto_hide ? "A  DISABLE AUTO-HIDE"
                                      : "A  ENABLE AUTO-HIDE",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 139U),
                OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, app->desktop_status[0]
                ? app->desktop_status : "META + SPACE OPENS APP LAUNCHER",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 169U),
                OS_FLUENT2_DARK_TEXT_SECONDARY);
        } else if (app->settings_page == SETTINGS_PAGE_DATE_TIME) {
            welcome_draw_text(app, "TIME ZONE: UTC (FIXED)",
                              welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 58U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            welcome_draw_text(app, "CLOCK FORMAT",
                              welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 78U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            welcome_draw_text(app,
                !app->time_format_known ? "FORMAT UNAVAILABLE"
                : app->time_format == OS_DESKTOP_TIME_FORMAT_12_HOUR
                    ? "12 HOUR" : "24 HOUR",
                welcome_scale_x(app, 38U), welcome_scale_y(app, 110U),
                app->time_format_known ? OS_FLUENT2_DARK_TEXT : 0xffffd28aU);
            welcome_draw_text(app, "NETWORK TIME SYNC UNAVAILABLE",
                              welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 139U), 0xffffd28aU);
            welcome_draw_text(app, app->desktop_status[0]
                ? app->desktop_status : "SYSTEM TIME PREFERENCE",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 162U),
                OS_FLUENT2_DARK_TEXT_SECONDARY);
        } else if (app->settings_page == SETTINGS_PAGE_SIDELOAD) {
            char line[72];
            char digest[65];
            for (size_t i = 0; i < sizeof(app->sideload_elf_sha256); ++i)
                snprintf(digest + i * 2U, sizeof(digest) - i * 2U,
                         "%02X", app->sideload_elf_sha256[i]);
            digest[sizeof(digest) - 1U] = '\0';
            welcome_draw_text(app,
                "PRECOMPILED ELF; PUBLISHER NOT VERIFIED",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 49U),
                0xffffd28aU);
            welcome_draw_text(app,
                "DEV COPY TO /DATA/SYSTEM/SIDELOAD.OSBIN",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 58U),
                OS_FLUENT2_DARK_TEXT_TERTIARY);
            snprintf(line, sizeof(line), "APP: %.34s",
                     app->sideload_application_id[0]
                         ? app->sideload_application_id : "NO VALID CAPSULE");
            welcome_draw_text(app, line, welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 68U), OS_FLUENT2_DARK_TEXT);
            snprintf(line, sizeof(line), "NAME: %.34s",
                     app->sideload_display_name[0]
                         ? app->sideload_display_name : "-" );
            welcome_draw_text(app, line, welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 77U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            welcome_draw_text(app,
                "PACKAGE CLAIM SHA256; MANAGER REHASHES",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 83U),
                OS_FLUENT2_DARK_TEXT_TERTIARY);
            snprintf(line, sizeof(line), "%.32s", digest);
            welcome_draw_text(app, line, welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 91U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            snprintf(line, sizeof(line), "%.32s", digest + 32U);
            welcome_draw_text(app, line, welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 99U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            welcome_draw_text(app,
                app->sideload_installed ? "ID ALREADY INSTALLED"
                : app->sideload_confirm_pending ? "CONFIRM INSTALL (CLICK / ENTER)"
                : "REVIEW INSTALL (CLICK / ENTER)",
                welcome_scale_x(app, 55U), welcome_scale_y(app, 118U),
                OS_FLUENT2_DARK_TEXT);
            if (app->installed_app_count) {
                snprintf(line, sizeof(line), "INSTALLED %u OF %u",
                         app->installed_selected + 1U,
                         app->installed_app_count);
                welcome_draw_text(app, line, welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 126U), OS_FLUENT2_DARK_TEXT_TERTIARY);
                snprintf(line, sizeof(line), "%.42s",
                         app->installed_application_ids[
                             app->installed_selected]);
                welcome_draw_text(app, line, welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 138U), OS_FLUENT2_DARK_TEXT);
            } else {
                welcome_draw_text(app, "NO REGISTERED LOCAL APPS",
                                  welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 131U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            }
            welcome_draw_text(app, "PREV", welcome_scale_x(app, 40U),
                              welcome_scale_y(app, 157U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "NEXT", welcome_scale_x(app, 103U),
                              welcome_scale_y(app, 157U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "LAUNCH", welcome_scale_x(app, 165U),
                              welcome_scale_y(app, 157U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app,
                app->installed_remove_pending ? "CONFIRM REMOVE" : "REMOVE",
                welcome_scale_x(app, 229U), welcome_scale_y(app, 157U),
                0xfff4e5e8U);
            welcome_draw_text(app, app->desktop_status[0]
                ? app->desktop_status : "ARROWS SELECT; L LAUNCH; DEL REMOVE",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 171U),
                OS_FLUENT2_DARK_TEXT_SECONDARY);
        } else if (app->settings_page == SETTINGS_PAGE_LANGUAGE ||
                   app->settings_page == SETTINGS_PAGE_INPUT_METHOD) {
            char line[88];
            welcome_draw_text(app,
                app->settings_page == SETTINGS_PAGE_INPUT_METHOD
                    ? "INPUT METHOD" : "LANGUAGE AND REGION",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 58U),
                OS_FLUENT2_DARK_TEXT_TERTIARY);
            if (app->input_language_known &&
                app->input_language < OS_DESKTOP_LANGUAGE_COUNT) {
                const os_desktop_language_entry_t *entry =
                    &g_os_desktop_languages[app->input_language];
                snprintf(line, sizeof(line), "CURRENT: %s  %s",
                         entry->locale, entry->keyboard_label);
                welcome_draw_text(app, line, welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 78U),
                                  OS_FLUENT2_DARK_TEXT);
                snprintf(line, sizeof(line), "SCRIPT: %s", entry->script);
                welcome_draw_text(app, line, welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 94U),
                                  OS_FLUENT2_DARK_TEXT_TERTIARY);
            } else {
                welcome_draw_text(app, "LANGUAGE INFORMATION UNAVAILABLE",
                                  welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 78U), 0xffffd28aU);
            }
            welcome_draw_text(app,
                "ALL 43 LANGUAGES: USE MODERN SETTINGS (SEARCH, SELECT, APPLY)",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 118U),
                OS_FLUENT2_DARK_TEXT_TERTIARY);
            welcome_draw_text(app,
                "CTRL + ALT + SPACE CYCLES THE ACTIVE LANGUAGE",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 134U),
                OS_FLUENT2_DARK_TEXT_TERTIARY);
            welcome_draw_text(app, app->desktop_status[0]
                ? app->desktop_status : "LANGUAGE PAGE READY",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 162U),
                OS_FLUENT2_DARK_TEXT_SECONDARY);
        } else if (app->driver_count) {
            char value[40];
            snprintf(value, sizeof(value), "DRIVER %u OF %u",
                     app->driver_selected + 1U, app->driver_count);
            welcome_draw_text(app, value, welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 46U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            welcome_draw_text(app,
                              app->driver_names[app->driver_selected],
                              welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 62U), OS_FLUENT2_DARK_TEXT);
            snprintf(value, sizeof(value), "ID %llu",
                     (unsigned long long)
                         app->driver_ids[app->driver_selected]);
            welcome_draw_text(app, value, welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 75U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            uint32_t flags = app->driver_state_flags[app->driver_selected];
            const char *state = (flags & OS_DRIVER_MANAGER_ENTRY_STOPPING)
                ? "STATE STOPPING"
                : (flags & OS_DRIVER_MANAGER_ENTRY_STARTING)
                    ? "STATE STARTING"
                    : (flags & OS_DRIVER_MANAGER_ENTRY_RUNNING)
                        ? "STATE RUNNING" : "STATE STOPPED";
            welcome_draw_text(app, state, welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 87U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "START", welcome_scale_x(app, 47U),
                              welcome_scale_y(app, 110U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "STOP", welcome_scale_x(app, 143U),
                              welcome_scale_y(app, 110U), 0xfff4e5e8U);
            welcome_draw_text(app, "NEXT", welcome_scale_x(app, 235U),
                              welcome_scale_y(app, 110U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, app->desktop_status[0]
                ? app->desktop_status : "DRIVER CONTROL READY",
                welcome_scale_x(app, 34U), welcome_scale_y(app, 148U),
                OS_FLUENT2_DARK_TEXT_SECONDARY);
        } else {
            welcome_draw_text(app, "NO REGISTERED DRIVERS",
                              welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 60U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "START", welcome_scale_x(app, 47U),
                              welcome_scale_y(app, 110U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "STOP", welcome_scale_x(app, 143U),
                              welcome_scale_y(app, 110U), 0xfff4e5e8U);
            welcome_draw_text(app, "NEXT", welcome_scale_x(app, 235U),
                              welcome_scale_y(app, 110U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, app->desktop_status[0]
                ? app->desktop_status : "DRIVER CONTROL READY",
                welcome_scale_x(app, 34U), welcome_scale_y(app, 148U),
                OS_FLUENT2_DARK_TEXT_SECONDARY);
        }
        if (app->settings_page == 1)
            welcome_draw_text(app, app->desktop_status[0]
                ? app->desktop_status : "SYSTEM CATALOG",
                welcome_scale_x(app, 34U), welcome_scale_y(app, 153U),
                OS_FLUENT2_DARK_TEXT_SECONDARY);
        welcome_draw_fluent2_settings_menu(app);
        return;
    }
    if (app->terminal_mode) {
        welcome_draw_text(app, "OS TERMINAL",
                          welcome_scale_x(app, 16U),
                          welcome_scale_y(app, 14U), OS_FLUENT2_DARK_TEXT);
        uint32_t end = app->terminal_line_count >
                app->terminal_scroll_offset
            ? app->terminal_line_count - app->terminal_scroll_offset : 0U;
        uint32_t first = end > TERMINAL_VISIBLE_LINES
            ? end - TERMINAL_VISIBLE_LINES : 0U;
        for (uint32_t row = 0; row < end - first; ++row) {
            welcome_draw_text(app, app->terminal_lines[first + row],
                welcome_scale_x(app, 18U),
                welcome_scale_y(app, 32U + row * 13U),
                OS_FLUENT2_DARK_TEXT_SECONDARY);
        }
        char prompt[sizeof(app->typed) + 8U];
        snprintf(prompt, sizeof(prompt), "os> %.120s", app->typed);
        welcome_draw_text(app, prompt, welcome_scale_x(app, 22U),
                          welcome_scale_y(app, 151U), OS_FLUENT2_DARK_TEXT);
        welcome_draw_text(app, "OS COMMANDS ONLY",
                          welcome_scale_x(app, 18U),
                          welcome_scale_y(app, 170U), 0xffa9c5b0U);
        return;
    }
    if (app->task_manager_mode) {
        welcome_draw_text(app, "TASK MANAGER", welcome_scale_x(app, 16U),
                          welcome_scale_y(app, 14U), OS_FLUENT2_DARK_TEXT);
        char memory_summary[40];
        if (app->system_info.memory_available &&
            app->system_info.total_memory_bytes >=
                app->system_info.available_memory_bytes) {
            uint64_t total_mb = app->system_info.total_memory_bytes /
                (1024U * 1024U);
            uint64_t used_mb = (app->system_info.total_memory_bytes -
                app->system_info.available_memory_bytes) / (1024U * 1024U);
            snprintf(memory_summary, sizeof(memory_summary),
                     "RAM %lu/%luM CPU %u", used_mb, total_mb,
                     app->system_info.online_cpu_count);
        } else {
            snprintf(memory_summary, sizeof(memory_summary), "RAM n/a");
        }
        welcome_draw_text(app, memory_summary, welcome_scale_x(app, 140U),
                          welcome_scale_y(app, 14U), OS_FLUENT2_DARK_TEXT_TERTIARY);
        welcome_draw_text(app, "REFRESH", welcome_scale_x(app, 34U),
                          welcome_scale_y(app, 35U), OS_FLUENT2_DARK_TEXT);
        welcome_draw_text(app, app->task_process_available
                ? "PROCESSES" : "WINDOWS (NO PROC API)",
            welcome_scale_x(app, 112U), welcome_scale_y(app, 35U),
            OS_FLUENT2_DARK_TEXT_TERTIARY);
        uint32_t first = app->task_selected >=
                TASK_MANAGER_VISIBLE_ENTRY_COUNT
            ? app->task_selected - TASK_MANAGER_VISIBLE_ENTRY_COUNT + 1U
            : 0U;
        uint32_t visible = app->task_record_count > first
            ? app->task_record_count - first : 0U;
        if (visible > TASK_MANAGER_VISIBLE_ENTRY_COUNT)
            visible = TASK_MANAGER_VISIBLE_ENTRY_COUNT;
        for (uint32_t row = 0; row < visible; ++row) {
            uint32_t index = first + row;
            char label[64];
            snprintf(label, sizeof(label), "%c %02u %.22s",
                     app->task_records[index].state_flags &
                             OS_DESKTOP_WINDOW_ACTIVE ? '*' : ' ',
                     index + 1U,
                     welcome_task_manager_record_name(&app->task_records[index]));
            welcome_draw_text(app, label, welcome_scale_x(app, 30U),
                welcome_scale_y(app, 55U + row * 14U),
                index == app->task_selected
                    ? OS_FLUENT2_DARK_TEXT : OS_FLUENT2_DARK_TEXT_TERTIARY);
        }
        if (app->task_selected < app->task_record_count) {
            const welcome_task_record_t *record =
                &app->task_records[app->task_selected];
            char id_line[64];
            if (record->has_process)
                snprintf(id_line, sizeof(id_line), "ID %lu  PID %lu  %s",
                         record->instance_id, record->process_group_id,
                         record->process_state ==
                                 OS_PROCESS_METRICS_STATE_EXITED
                             ? "EXIT" : "RUN");
            else
                snprintf(id_line, sizeof(id_line), "ID %lu  WINDOW ONLY",
                         record->instance_id);
            welcome_draw_text(app, id_line, welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 126U), OS_FLUENT2_DARK_TEXT_SECONDARY);
            char metric_line[80];
            process_metrics_format_line(record->cpu_ticks,
                record->thread_count, record->memory_pages,
                record->metric_flags, app->task_cpu_tick_hz,
                metric_line, sizeof(metric_line));
            welcome_draw_text(app, metric_line, welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 135U), OS_FLUENT2_DARK_TEXT_TERTIARY);
        }
        welcome_draw_text(app, "ACTIVATE", welcome_scale_x(app, 56U),
                          welcome_scale_y(app, 151U), OS_FLUENT2_DARK_TEXT);
        welcome_draw_text(app, app->task_confirm_instance_id
                ? "CONFIRM END" : "END PROCESS",
            welcome_scale_x(app, 190U), welcome_scale_y(app, 151U),
            OS_FLUENT2_DARK_TEXT);
        welcome_draw_text(app, app->desktop_status[0]
                ? app->desktop_status : "PROCESS VIEW",
            welcome_scale_x(app, 24U), welcome_scale_y(app, 168U),
            0xffa9c5b0U);
        return;
    }
    if (app->notification_center_mode) {
        welcome_draw_text(app, "NOTIFICATION CENTER",
                          welcome_scale_x(app, 16U),
                          welcome_scale_y(app, 14U), OS_FLUENT2_DARK_TEXT);
        welcome_draw_text(app, "REFRESH", welcome_scale_x(app, 24U),
                          welcome_scale_y(app, 34U), OS_FLUENT2_DARK_TEXT);
        welcome_draw_text(app, app->desktop_status[0]
                ? app->desktop_status : "ARROWS SELECT",
            welcome_scale_x(app, 108U), welcome_scale_y(app, 34U),
            OS_FLUENT2_DARK_TEXT_SECONDARY);
        for (uint32_t i = 0; i < app->notification_record_count; ++i) {
            const os_desktop_notification_record_v1_t *record =
                &app->notification_records[i];
            const char *sender = "Application";
            for (uint32_t app_index = 0; app_index < OS_BUILTIN_APP_COUNT;
                 ++app_index)
                if (g_builtin_apps[app_index].entry_id ==
                    record->app_entry_id) {
                    sender = g_builtin_apps[app_index].display_name;
                    break;
                }
            uint32_t y = 48U + i * 14U;
            char line[64];
            snprintf(line, sizeof(line), "%c %.18s: %.27s",
                     i == app->notification_selected ? '>' : ' ', sender,
                     record->title);
            welcome_draw_text(app, line, welcome_scale_x(app, 24U),
                              welcome_scale_y(app, y),
                              i == app->notification_selected
                                  ? OS_FLUENT2_DARK_TEXT : OS_FLUENT2_DARK_TEXT_TERTIARY);
            snprintf(line, sizeof(line), "  %.48s", record->body);
            welcome_draw_text(app, line, welcome_scale_x(app, 30U),
                              welcome_scale_y(app, y + 8U), 0xff9eb3c6U);
        }
        if (!app->notification_record_count)
            welcome_draw_text(app, "NO NOTIFICATIONS",
                              welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 66U), OS_FLUENT2_DARK_TEXT_TERTIARY);
        welcome_draw_text(app, "DISMISS", welcome_scale_x(app, 45U),
                          welcome_scale_y(app, 163U), OS_FLUENT2_DARK_TEXT);
        welcome_draw_text(app, "CLEAR ALL", welcome_scale_x(app, 188U),
                          welcome_scale_y(app, 163U), 0xfff4e5e8U);
        return;
    }
    if (app->file_manager_mode) {
        welcome_draw_text(app, app->archive_mode ? "Archive Manager" : "Files",
                          welcome_scale_x(app, 16U),
                          welcome_scale_y(app, 6U), OS_FLUENT2_DARK_TEXT);
        if (!app->archive_mode && !app->file_manager_preview &&
            !app->file_manager_action && app->width >= 480U && app->height >= 270U) {
            welcome_draw_text(app, welcome_file_manager_grid(app) ? "Icons" : "List",
                welcome_scale_x(app, 260U), welcome_scale_y(app, 6U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, welcome_file_manager_sort_label(app),
                welcome_scale_x(app, 324U), welcome_scale_y(app, 6U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, welcome_file_manager_hidden_label(app),
                welcome_scale_x(app, 400U), welcome_scale_y(app, 6U),
                app->file_show_hidden ? 0xffffd166U : OS_FLUENT2_DARK_TEXT);
        }
        if (!app->archive_mode && !app->file_manager_preview) {
            welcome_draw_text(app, "Back", welcome_scale_x(app, 23U),
                welcome_scale_y(app, 24U),
                os_file_history_peek(&app->file_manager_history, -1)
                    ? OS_FLUENT2_DARK_TEXT : 0xff728294U);
            welcome_draw_text(app, "Fwd", welcome_scale_x(app, 51U),
                welcome_scale_y(app, 24U),
                os_file_history_peek(&app->file_manager_history, 1)
                    ? OS_FLUENT2_DARK_TEXT : 0xff728294U);
        }
        if (app->file_search_editing && !app->archive_mode && !app->file_manager_preview)
            welcome_file_manager_search_draw(app);
        else if (app->file_location_editing && !app->archive_mode && !app->file_manager_preview)
            welcome_file_manager_location_draw(app);
        else if (app->file_search_query[0] && !app->archive_mode && !app->file_manager_preview) {
            char search_text[FILE_MANAGER_PATH_LIMIT + 10U];
            snprintf(search_text, sizeof(search_text), "Search: %s",
                     app->file_search_query);
            welcome_draw_text_line(app, search_text, welcome_scale_x(app, 80U),
                                   welcome_scale_y(app, 24U), OS_FLUENT2_DARK_TEXT_TERTIARY);
        } else welcome_draw_text_line(app, app->archive_mode ? app->archive_path
                                                      : app->file_manager_path,
            welcome_scale_x(app, app->archive_mode || app->file_manager_preview
                ? 24U : 80U), welcome_scale_y(app, 24U), OS_FLUENT2_DARK_TEXT_TERTIARY);
        if ((app->archive_mode || app->archive_job.create) &&
            __atomic_load_n(&app->archive_job.state, __ATOMIC_ACQUIRE)) {
            welcome_draw_text(app, app->archive_job.create ? "CREATING ARCHIVE..." :
                "EXTRACTING ARCHIVE...",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 63U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "ESC: CANCEL",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 120U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            return;
        }
        if (app->archive_mode && app->archive_extract_confirm) {
            welcome_draw_text(app, "EXTRACT ALL FILES?",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 63U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "A NEW FOLDER WILL BE CREATED HERE",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 85U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            welcome_draw_text(app, "ENTER: EXTRACT",
                welcome_scale_x(app, 24U), welcome_scale_y(app, 120U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "ESC: CANCEL",
                welcome_scale_x(app, 168U), welcome_scale_y(app, 120U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            return;
        }
        if (app->file_manager_action && !app->archive_mode) {
            if (app->file_manager_action == FILE_ACTION_MENU) {
                int32_t mx, my;
                uint32_t mw, mh;
                welcome_file_manager_menu_geometry(app, &mx, &my, &mw, &mh);
                (void)mw;
                (void)mh;
                uint32_t rows = welcome_file_manager_menu_row_count(app);
                for (uint32_t row = 0; row < rows; ++row)
                    welcome_draw_text(app,
                        welcome_file_manager_menu_label(app, row),
                        welcome_scale_x(app,
                            (uint32_t)(mx + 10)),
                        welcome_scale_y(app,
                            (uint32_t)(my + (int32_t)FILE_MENU_PADDING +
                                       (int32_t)(row * FILE_MENU_ROW_HEIGHT) +
                                       2)),
                        row + 1U == rows ? OS_FLUENT2_DARK_TEXT_TERTIARY
                                        : OS_FLUENT2_DARK_TEXT);
            } else if (app->file_manager_action == FILE_ACTION_PROPERTIES) {
                char line[384];
                welcome_draw_text(app, "PROPERTIES", welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 63U), OS_FLUENT2_DARK_TEXT);
                snprintf(line, sizeof(line), "NAME: %s", app->file_properties.name);
                welcome_draw_text_line(app, line, welcome_scale_x(app, 24U),
                                       welcome_scale_y(app, 84U), OS_FLUENT2_DARK_TEXT);
                snprintf(line, sizeof(line), "LOCATION: %s",
                         app->file_properties.location);
                welcome_draw_text_line(app, line, welcome_scale_x(app, 24U),
                                       welcome_scale_y(app, 98U), OS_FLUENT2_DARK_TEXT_TERTIARY);
                snprintf(line, sizeof(line), "TYPE: %s", app->file_properties.type);
                welcome_draw_text_line(app, line, welcome_scale_x(app, 24U),
                                       welcome_scale_y(app, 112U), OS_FLUENT2_DARK_TEXT);
                snprintf(line, sizeof(line), "SIZE: %s", app->file_properties.size);
                welcome_draw_text_line(app, line, welcome_scale_x(app, 24U),
                                       welcome_scale_y(app, 126U), OS_FLUENT2_DARK_TEXT);
                snprintf(line, sizeof(line), "MODIFIED: %s",
                         app->file_properties.modified);
                welcome_draw_text_line(app, line, welcome_scale_x(app, 24U),
                                       welcome_scale_y(app, 140U), OS_FLUENT2_DARK_TEXT);
                snprintf(line, sizeof(line), "ATTRIBUTES: %s",
                         app->file_properties.attributes);
                welcome_draw_text_line(app, line, welcome_scale_x(app, 24U),
                                       welcome_scale_y(app, 154U), OS_FLUENT2_DARK_TEXT);
                welcome_draw_text(app, "ENTER / ESC: CLOSE",
                                  welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 174U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            } else {
                const char *title = app->file_manager_action == FILE_ACTION_NEW_FOLDER
                    ? "NEW FOLDER NAME" : app->file_manager_action == FILE_ACTION_NEW_FILE
                    ? "NEW FILE NAME" : app->file_manager_action == FILE_ACTION_RENAME
                    ? "RENAME ITEM" : app->file_manager_action == FILE_ACTION_RESTORE
                    ? "RESTORE SELECTED ITEM?" : welcome_file_manager_in_trash(app)
                    ? "DELETE PERMANENTLY?" : "MOVE TO TRASH?";
                welcome_draw_text(app, title, welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 63U), OS_FLUENT2_DARK_TEXT);
                char selection_label[48];
                uint32_t selection_count = os_file_selection_count(&app->file_selection);
                snprintf(selection_label, sizeof(selection_label), "%u ITEMS SELECTED", selection_count);
                welcome_draw_text(app, selection_count > 1U &&
                    (app->file_manager_action == FILE_ACTION_DELETE ||
                     app->file_manager_action == FILE_ACTION_RESTORE) ? selection_label :
                    (app->file_manager_action == FILE_ACTION_DELETE ||
                    app->file_manager_action == FILE_ACTION_RESTORE) &&
                    welcome_file_manager_selected_valid(app)
                    ? app->file_manager_entries[app->file_selection.focus].display_name
                    : app->file_manager_edit, welcome_scale_x(app, 24U),
                    welcome_scale_y(app, 84U), OS_FLUENT2_DARK_TEXT);
                welcome_draw_text(app, "ENTER: CONFIRM", welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 120U), OS_FLUENT2_DARK_TEXT);
                welcome_draw_text(app, "ESC: CANCEL", welcome_scale_x(app, 168U),
                                  welcome_scale_y(app, 120U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            }
        } else if (app->file_manager_preview && !app->archive_mode) {
            welcome_draw_text(app, "BACK", welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 47U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, app->file_manager_preview_name,
                              welcome_scale_x(app, 82U),
                              welcome_scale_y(app, 47U), OS_FLUENT2_DARK_TEXT);
            if (app->file_manager_bmp_bytes)
                welcome_draw_bmp_preview(app);
            else
                welcome_draw_text(app, app->text_viewer_document,
                                  welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 64U), OS_FLUENT2_DARK_TEXT);
            if (welcome_file_manager_is_bmp_path(app->file_manager_preview_path))
                welcome_draw_text(app, "OPEN VIEWER (O)", welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 150U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app,
                              welcome_file_manager_is_bmp_path(
                                  app->file_manager_preview_path)
                                  ? "SET AS WALLPAPER"
                                  : "OPEN WITH TEXT VIEWER",
                              welcome_scale_x(app, 106U),
                              welcome_scale_y(app, 150U), OS_FLUENT2_DARK_TEXT);
        } else {
            if (app->archive_mode) {
                welcome_draw_text(app, "BACK TO FOLDER",
                                  welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 47U), OS_FLUENT2_DARK_TEXT);
            } else {
                welcome_draw_text(app, "Up", welcome_scale_x(app, 24U),
                                  welcome_scale_y(app, 47U), OS_FLUENT2_DARK_TEXT);
                welcome_draw_text(app, "Refresh", welcome_scale_x(app, 84U),
                                  welcome_scale_y(app, 47U), OS_FLUENT2_DARK_TEXT);
                welcome_draw_text(app, "Vol", welcome_scale_x(app, 132U),
                                  welcome_scale_y(app, 47U), OS_FLUENT2_DARK_TEXT);
            }
            uint32_t page_size = welcome_file_manager_page_size(app);
            uint32_t page_count = (app->file_manager_entry_count + page_size - 1U) /
                page_size;
            if (!page_count) page_count = 1U;
            welcome_draw_text(app, "Prev", welcome_scale_x(app, 164U),
                              welcome_scale_y(app, 47U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "Next", welcome_scale_x(app, 224U),
                              welcome_scale_y(app, 47U), OS_FLUENT2_DARK_TEXT);
            char page_label[32];
            snprintf(page_label, sizeof(page_label), "%u/%u",
                     app->file_manager_page + 1U, page_count);
            welcome_draw_text(app, app->archive_mode ? page_label : "Actions",
                              welcome_scale_x(app, 270U),
                              welcome_scale_y(app, 47U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            if (app->archive_mode)
                welcome_draw_text(app, "EXTRACT ALL (E)", welcome_scale_x(app, 24U),
                    welcome_scale_y(app, 154U), OS_FLUENT2_DARK_TEXT);
            uint32_t first = app->file_manager_page * page_size;
            uint32_t visible = app->file_manager_entry_count > first
                ? app->file_manager_entry_count - first : 0U;
            if (visible > page_size) visible = page_size;
            if (file_places) {
                static const char *const labels[4] = {"Home", "Data disk", "Local disk", "Trash"};
                welcome_draw_text(app, "Places", welcome_scale_x(app, 23U),
                    welcome_scale_y(app, 63U), OS_FLUENT2_DARK_TEXT_TERTIARY);
                welcome_draw_text(app, "Volumes", welcome_scale_x(app, 23U),
                    welcome_scale_y(app, 113U), OS_FLUENT2_DARK_TEXT_TERTIARY);
                for (uint32_t place = 0; place < 4U; ++place) {
                    uint32_t row = g_file_manager_place_rows[place];
                    uint32_t icon_size = welcome_scale_y(app, 10U);
                    if (icon_size > 24U) icon_size = 24U;
                    if (welcome_file_manager_place_path(app, place))
                        os_desktop_icon_draw(app->buffer->pixels, app->width, app->height,
                            OS_APP_ENTRY_FILE_MANAGER, welcome_scale_x(app, 23U),
                            welcome_scale_y(app, row + 3U), icon_size);
                    welcome_draw_text(app, labels[place], welcome_scale_x(app, 38U),
                        welcome_scale_y(app, row + 5U),
                        welcome_file_manager_place_path(app, place)
                            ? OS_FLUENT2_DARK_TEXT : 0xff728294U);
                }
            }
            if (!visible && !app->archive_mode) {
                uint32_t icon_size = welcome_scale_y(app, 20U);
                if (icon_size > 48U) icon_size = 48U;
                uint32_t center_x = file_places ? welcome_scale_x(app, 206U)
                                                : app->width / 2U;
                os_desktop_icon_draw(app->buffer->pixels, app->width, app->height,
                    OS_APP_ENTRY_FILE_MANAGER, center_x > icon_size / 2U
                        ? center_x - icon_size / 2U : 0U,
                    welcome_scale_y(app, 78U), icon_size);
                const char *empty = "This folder is empty";
                uint32_t text_width = os_shell_font_measure(empty);
                welcome_draw_text(app, empty,
                    center_x > text_width / 2U ? center_x - text_width / 2U : 0U,
                    welcome_scale_y(app, 103U), OS_FLUENT2_DARK_TEXT_TERTIARY);
            }
            for (uint32_t row = 0; row < visible; ++row) {
                uint32_t i = first + row;
                char label[288];
                const welcome_file_entry_t *entry =
                    &app->file_manager_entries[i];
                if (welcome_file_manager_grid(app)) {
                    uint32_t left = file_places ? 100U : 20U;
                    uint32_t span = 312U - left;
                    uint32_t columns = welcome_file_manager_grid_columns(app);
                    uint32_t col = row % columns;
                    uint32_t x0 = left + (span * col + columns - 1U) / columns;
                    uint32_t x1 = left + (span * (col + 1U) + columns - 1U) / columns;
                    uint32_t y0 = 60U + (row / columns) * 30U;
                    uint32_t px0 = welcome_scale_x(app, x0 + 3U);
                    uint32_t px1 = welcome_scale_x(app, x1 - 3U);
                    uint32_t icon_y = welcome_scale_y(app, y0 + 2U);
                    uint32_t cell_bottom = welcome_scale_y(app, y0 + 30U);
                    uint32_t label_y = cell_bottom > OS_SHELL_FONT_HEIGHT + 2U
                        ? cell_bottom - OS_SHELL_FONT_HEIGHT - 2U : icon_y;
                    uint32_t size = label_y > icon_y + 2U ? label_y - icon_y - 2U : 0U;
                    if (size > 64U) size = 64U;
                    uint32_t icon_x = px0 + (px1 - px0 - size) / 2U;
                    if (entry->is_directory) welcome_draw_folder(app, icon_x, icon_y, size);
                    else os_desktop_icon_draw(app->buffer->pixels, app->width, app->height,
                        OS_APP_ENTRY_TEXT_VIEWER, icon_x, icon_y, size);
                    uint32_t label_width = px1 - px0;
                    snprintf(label, sizeof(label), "%s", entry->display_name);
                    uint32_t measured = os_shell_font_measure(label);
                    if (measured > label_width) {
                        size_t length = strlen(label);
                        if (length > sizeof(label) - 4U) length = sizeof(label) - 4U;
                        while (length && os_shell_font_measure(label) > label_width) {
                            length = welcome_utf8_prefix(label, length - 1U);
                            memcpy(label + length, "...", 4U);
                        }
                        measured = os_shell_font_measure(label);
                    }
                    uint32_t label_x = px0 + (measured < label_width
                        ? (label_width - measured) / 2U : 0U);
                    uint32_t label_bottom = app->height - label_y < OS_SHELL_FONT_HEIGHT
                        ? app->height : label_y + OS_SHELL_FONT_HEIGHT;
                    uint32_t label_color = welcome_light_text_color(
                        app, OS_FLUENT2_DARK_TEXT, label_x, label_y);
                    os_ui_font_draw(app->buffer->pixels, app->width, label_bottom,
                        label, label_x, label_y,
                        px1, label_color, 1);
                    continue;
                }
                uint32_t icon_size = welcome_scale_y(app, 10U);
                if (icon_size > 22U) icon_size = 22U;
                os_desktop_icon_draw(app->buffer->pixels, app->width, app->height,
                    entry->is_directory ? OS_APP_ENTRY_FILE_MANAGER
                                        : OS_APP_ENTRY_TEXT_VIEWER,
                    welcome_scale_x(app, file_places ? 104U : 24U),
                    welcome_scale_y(app, 61U + row * 13U),
                    icon_size);
                if (app->archive_mode) {
                    snprintf(label, sizeof(label), "%.220s  %u B", entry->display_name,
                             entry->archive_uncompressed_size);
                } else {
                    snprintf(label, sizeof(label), "%s", entry->display_name);
                }
                welcome_draw_text_line(app, label,
                    welcome_scale_x(app, file_places ? 120U : 40U),
                    welcome_scale_y(app, 63U + row * 13U),
                    entry->is_directory
                        ? 0xffa9c5b0U : OS_FLUENT2_DARK_TEXT);
            }
        }
        int transfer_active = __atomic_load_n(&app->transfer_job.state,
                                               __ATOMIC_ACQUIRE) != 0;
        char selection_label[48];
        uint32_t selection_count = os_file_selection_count(&app->file_selection);
        snprintf(selection_label, sizeof(selection_label), "%u items selected", selection_count);
        welcome_draw_text(app, transfer_active
            ? (app->transfer_job.cut ? "Moving..." : "Copying...")
            : selection_count > 1U ? selection_label
            : app->desktop_status[0] ? app->desktop_status : "READ ONLY SYSTEM VOLUME",
            welcome_scale_x(app, 24U), welcome_scale_y(app, 168U),
            0xffa9c5b0U);
        if (transfer_active)
            welcome_draw_text(app, "Cancel", welcome_scale_x(app, 262U),
                              welcome_scale_y(app, 168U), OS_FLUENT2_DARK_TEXT);
        return;
    }
    if (app->image_viewer_mode) {
        welcome_draw_text(app, "IMAGE VIEWER", welcome_scale_x(app, 16U),
                          welcome_scale_y(app, 8U), OS_FLUENT2_DARK_TEXT);
        if (app->file_manager_bmp_bytes) welcome_draw_bmp_preview(app);
        else welcome_draw_text(app, "OPEN A BMP FILE FROM FILE MANAGER",
                               welcome_scale_x(app, 24U), welcome_scale_y(app, 48U),
                               OS_FLUENT2_DARK_TEXT_TERTIARY);
        if (app->file_manager_bmp_bytes) {
            char zoom_label[16];
            snprintf(zoom_label, sizeof(zoom_label), "FIT %uX", app->image_viewer_zoom
                ? app->image_viewer_zoom : 1U);
            welcome_draw_text(app, "- ZOOM", welcome_scale_x(app, 24U),
                              welcome_scale_y(app, 159U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, zoom_label, welcome_scale_x(app, 104U),
                              welcome_scale_y(app, 159U), OS_FLUENT2_DARK_TEXT);
            welcome_draw_text(app, "+ ZOOM", welcome_scale_x(app, 192U),
                              welcome_scale_y(app, 159U), OS_FLUENT2_DARK_TEXT);
        }
        return;
    }
    if (app->text_viewer_mode) {
        welcome_draw_text(app, "TEXT VIEWER", welcome_scale_x(app, 16U),
                          welcome_scale_y(app, 14U), OS_FLUENT2_DARK_TEXT);
        welcome_draw_text(app, app->text_viewer_document[0]
            ? app->text_viewer_document : "NO DOCUMENT WAS PASSED",
            welcome_scale_x(app, 24U), welcome_scale_y(app, 48U),
            OS_FLUENT2_DARK_TEXT);
        return;
    }
    if (app->clock_mode) {
        welcome_draw_text(app, "Clock", welcome_scale_x(app, 16U),
                          welcome_scale_y(app, 14U), OS_FLUENT2_DARK_TEXT);
        uint32_t scale = app->width >= 640U && app->height >= 360U ? 3U : 2U;
        uint32_t middle = app->height / 2U;
        uint32_t time_top = middle > 15U * scale ? middle - 15U * scale : 0U;
        uint32_t label_x = app->width / 2U;
        uint32_t time_color = welcome_light_text_color(
            app, OS_FLUENT2_DARK_TEXT, label_x, time_top);
        os_ui_font_centered(app->buffer->pixels, app->width, app->height,
            app->clock_time[0] ? app->clock_time : "--:--:--",
            time_top, time_color, scale);
        uint32_t date_y = middle + 10U * scale;
        uint32_t date_color = welcome_light_text_color(
            app, OS_FLUENT2_DARK_TEXT_TERTIARY, label_x, date_y);
        os_ui_font_centered(app->buffer->pixels, app->width, app->height,
            app->clock_date[0] ? app->clock_date : "Time unavailable",
            date_y, date_color, 1U);
        uint32_t utc_y = date_y + 24U;
        uint32_t utc_color = welcome_light_text_color(
            app, 0xffffd28aU, label_x, utc_y);
        os_ui_font_centered(app->buffer->pixels, app->width, app->height,
            "UTC", utc_y, utc_color, 1U);
        return;
    }
    if (app->clipboard_provider_mode) {
        welcome_draw_text(app, "CLIPBOARD EXAMPLE",
                          welcome_scale_x(app, 16U),
                          welcome_scale_y(app, 14U), OS_FLUENT2_DARK_TEXT);
        welcome_draw_text(app, "CLICK TO SHARE SAMPLE TEXT",
                          welcome_scale_x(app, 24U),
                          welcome_scale_y(app, 58U), OS_FLUENT2_DARK_TEXT);
        welcome_draw_text(app, "POST NOTIFICATION (CLICK / N)",
                          welcome_scale_x(app, 24U),
                          welcome_scale_y(app, 82U), 0xffffd28aU);
        welcome_draw_text(app, app->desktop_status[0]
            ? app->desktop_status : "NO EXTRA SYSTEM RIGHTS",
            welcome_scale_x(app, 24U), welcome_scale_y(app, 92U),
            0xffa9c5b0U);
        welcome_draw_text(app, "ORDINARY WAYLAND SELECTION",
                          welcome_scale_x(app, 24U),
                          welcome_scale_y(app, 124U), OS_FLUENT2_DARK_TEXT_TERTIARY);
        return;
    }
    welcome_draw_text(app, "WELCOME", welcome_scale_x(app, 16U),
                      welcome_scale_y(app, 14U), OS_FLUENT2_DARK_TEXT);
    welcome_draw_text(app, "LAUNCH", welcome_scale_x(app, 50U),
                      welcome_scale_y(app, 51U), OS_FLUENT2_DARK_TEXT);
    welcome_draw_text(app, "OPEN", welcome_scale_x(app, 112U),
                      welcome_scale_y(app, 51U), OS_FLUENT2_DARK_TEXT);
    welcome_draw_text(app, "FOCUS", welcome_scale_x(app, 171U),
                      welcome_scale_y(app, 51U), OS_FLUENT2_DARK_TEXT);
    welcome_draw_text(app, "CLOSE", welcome_scale_x(app, 237U),
                      welcome_scale_y(app, 51U), 0xfff4e5e8U);
    welcome_draw_text(app, app->desktop_status[0]
        ? app->desktop_status : "SESSION OFFLINE",
        welcome_scale_x(app, 34U), welcome_scale_y(app, 68U),
        OS_FLUENT2_DARK_TEXT_TERTIARY);
    const char *selected_name = app->app_directory_count
        ? (app->selected_app_index < app->app_directory_count
            ? app->app_directory_names[app->selected_app_index] : "INVALID")
        : (app->selected_app_index < OS_BUILTIN_APP_COUNT
            ? g_builtin_apps[app->selected_app_index].display_name
            : "INVALID");
    welcome_draw_text(app, "APP:", welcome_scale_x(app, 34U),
                      welcome_scale_y(app, 100U), OS_FLUENT2_DARK_TEXT_TERTIARY);
    welcome_draw_text(app, selected_name, welcome_scale_x(app, 70U),
                      welcome_scale_y(app, 100U), OS_FLUENT2_DARK_TEXT);
    welcome_draw_text(app,
        app->typed_length ? app->typed : "TYPE TO CHECK KEYBOARD",
        welcome_scale_x(app, 34U), welcome_scale_y(app, 124U),
        OS_FLUENT2_DARK_TEXT);
    if (app->preedit[0]) {
        char preedit[sizeof(app->preedit) + 10U];
        snprintf(preedit, sizeof(preedit), "PREEDIT: %s", app->preedit);
        welcome_draw_text(app, preedit, welcome_scale_x(app, 34U),
                          welcome_scale_y(app, 142U), 0xffffd28aU);
    } else if (app->text_input_enabled) {
        welcome_draw_text(app, "OS TEXT INPUT READY",
                          welcome_scale_x(app, 34U),
                          welcome_scale_y(app, 142U), 0xffa9c5b0U);
    }
}

static void welcome_buffer_unlink(welcome_app_t *app,
                                  welcome_buffer_t *buffer) {
    welcome_buffer_t **cursor = &app->buffers;
    while (*cursor && *cursor != buffer) cursor = &(*cursor)->next;
    if (*cursor == buffer) *cursor = buffer->next;
}

static void welcome_buffer_dispose(welcome_buffer_t *buffer) {
    if (!buffer) return;
    welcome_app_t *app = buffer->owner;
    welcome_buffer_unlink(app, buffer);
    if (buffer->retired) {
        printf("Wayland welcome: retired SHM buffer reclaimed %ux%u\n",
               buffer->width, buffer->height);
        fflush(stdout);
    }
    if (buffer->proxy) wl_buffer_destroy(buffer->proxy);
    if (buffer->pixels && buffer->pixels != MAP_FAILED)
        munmap(buffer->pixels, buffer->bytes);
    free(buffer);
}

static void welcome_present(welcome_app_t *app);

static void welcome_buffer_release(void *data, struct wl_buffer *proxy) {
    welcome_buffer_t *buffer = data;
    if (!buffer || buffer->proxy != proxy) return;
    buffer->busy = 0;
    if (buffer->retired) {
        welcome_buffer_dispose(buffer);
        return;
    }
    if (buffer->owner->dirty) welcome_present(buffer->owner);
}

static const struct wl_buffer_listener welcome_buffer_listener = {
    .release = welcome_buffer_release,
};

static welcome_buffer_t *welcome_buffer_create(welcome_app_t *app,
                                                uint32_t width,
                                                uint32_t height) {
    if (!app || !width || !height || width > WINDOW_MAX_WIDTH ||
        height > WINDOW_MAX_HEIGHT)
        return NULL;
    size_t bytes = (size_t)width * height * sizeof(uint32_t);
    if (bytes > INT32_MAX) return NULL;

    welcome_buffer_t *buffer = calloc(1, sizeof(*buffer));
    if (!buffer) return NULL;
    buffer->owner = app;
    buffer->width = width;
    buffer->height = height;
    buffer->bytes = bytes;

    int shm_fd = memfd_create("os-wayland-welcome", MFD_CLOEXEC);
    if (shm_fd < 0) goto failed;
    if (ftruncate(shm_fd, (off_t)bytes) != 0) {
        close(shm_fd);
        goto failed;
    }
    buffer->pixels = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED,
                          shm_fd, 0);
    if (buffer->pixels == MAP_FAILED) {
        buffer->pixels = NULL;
        close(shm_fd);
        goto failed;
    }
    struct wl_shm_pool *pool = wl_shm_create_pool(
        app->shm, shm_fd, (int32_t)bytes);
    close(shm_fd);
    if (!pool) goto failed;
    buffer->proxy = wl_shm_pool_create_buffer(
        pool, 0, (int32_t)width, (int32_t)height,
        (int32_t)(width * sizeof(uint32_t)), WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
    if (!buffer->proxy || wl_buffer_add_listener(
            buffer->proxy, &welcome_buffer_listener, buffer) != 0)
        goto failed;
    buffer->next = app->buffers;
    app->buffers = buffer;
    return buffer;

failed:
    if (buffer->proxy) wl_buffer_destroy(buffer->proxy);
    if (buffer->pixels && buffer->pixels != MAP_FAILED)
        munmap(buffer->pixels, buffer->bytes);
    free(buffer);
    return NULL;
}

static uint32_t welcome_clamp_dimension(int32_t value, uint32_t fallback,
                                        uint32_t minimum, uint32_t maximum) {
    if (value <= 0) return fallback;
    uint32_t dimension = (uint32_t)value;
    if (dimension < minimum) return minimum;
    if (dimension > maximum) return maximum;
    return dimension;
}

static uint32_t welcome_min_width(const welcome_app_t *app) {
    return app && (app->settings_modern_ui || app->file_manager_modern_ui)
        ? 640U : WINDOW_MIN_WIDTH;
}

static uint32_t welcome_min_height(const welcome_app_t *app) {
    return app && (app->settings_modern_ui || app->file_manager_modern_ui)
        ? 440U : WINDOW_MIN_HEIGHT;
}

static int welcome_resize_buffer(welcome_app_t *app, uint32_t width,
                                 uint32_t height) {
    width = welcome_clamp_dimension((int32_t)width, WINDOW_WIDTH,
                                    welcome_min_width(app), WINDOW_MAX_WIDTH);
    height = welcome_clamp_dimension((int32_t)height, WINDOW_HEIGHT,
                                     welcome_min_height(app), WINDOW_MAX_HEIGHT);
    if (app->buffer && app->buffer->width == width &&
        app->buffer->height == height)
        return 0;
    welcome_buffer_t *replacement = welcome_buffer_create(app, width, height);
    if (!replacement) return -1;
    welcome_buffer_t *previous = app->buffer;
    uint32_t first_file = app->file_manager_page * welcome_file_manager_page_size(app);
    if (welcome_file_manager_selected_valid(app))
        first_file = (uint32_t)app->file_selection.focus;
    app->buffer = replacement;
    app->width = width;
    app->height = height;
    if (app->file_manager_mode)
        app->file_manager_page = first_file / welcome_file_manager_page_size(app);
    if (previous) {
        printf("Wayland welcome: resized SHM buffer to %ux%u\n",
               width, height);
        fflush(stdout);
    }
    if (previous) {
        previous->retired = 1;
        if (!previous->busy) welcome_buffer_dispose(previous);
    }
    if (app->configured) welcome_present(app);
    return 0;
}

static void welcome_present(welcome_app_t *app) {
    if (app->settings_modern_start_pending) return;
    if (!app->surface || !app->buffer || !app->configured) return;
    if (app->buffer->busy) {
        app->dirty = 1;
        return;
    }
    welcome_paint(app);
    app->dirty = 0;
    app->buffer->busy = 1;
    wl_surface_attach(app->surface, app->buffer->proxy, 0, 0);
    wl_surface_damage(app->surface, 0, 0, (int32_t)app->width,
                      (int32_t)app->height);
    wl_surface_commit(app->surface);
    (void)wl_display_flush(app->display);
}

static void wm_ping(void *data, struct xdg_wm_base *wm_base,
                    uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(wm_base, serial);
}

static const struct xdg_wm_base_listener wm_listener = {
    .ping = wm_ping,
};

static void surface_configure(void *data, struct xdg_surface *surface,
                              uint32_t serial) {
    welcome_app_t *app = data;
    xdg_surface_ack_configure(surface, serial);
    app->configured = 1;
    uint32_t width = welcome_clamp_dimension(app->configure_width,
        app->width ? app->width : WINDOW_WIDTH,
        welcome_min_width(app), WINDOW_MAX_WIDTH);
    uint32_t height = welcome_clamp_dimension(app->configure_height,
        app->height ? app->height : WINDOW_HEIGHT,
        welcome_min_height(app), WINDOW_MAX_HEIGHT);
    app->configure_width = 0;
    app->configure_height = 0;
    if (welcome_resize_buffer(app, width, height) != 0)
        app->buffer_error = 1;
}

static const struct xdg_surface_listener xdg_surface_listener = {
    .configure = surface_configure,
};

static void toplevel_configure(void *data, struct xdg_toplevel *toplevel,
                               int32_t width, int32_t height,
                               struct wl_array *states) {
    welcome_app_t *app = data;
    (void)toplevel;
    int maximized = 0;
    uint32_t *state;
    if (states) {
        wl_array_for_each(state, states) {
            if (*state == XDG_TOPLEVEL_STATE_MAXIMIZED) {
                maximized = 1;
                break;
            }
        }
    }
    if (maximized != app->maximized) {
        app->maximized = maximized;
        printf("Wayland welcome: window %s\n",
               maximized ? "maximized" : "restored");
        fflush(stdout);
    }
    app->configure_width = width;
    app->configure_height = height;
}

static void toplevel_close(void *data, struct xdg_toplevel *toplevel) {
    welcome_app_t *app = data;
    (void)toplevel;
    puts("Wayland welcome: toplevel close received");
    fflush(stdout);
    if (app->dock_focus_test) {
        puts(app->dock_secondary
            ? "Wayland Dock secondary received close request"
            : "Wayland Dock primary received close request");
        fflush(stdout);
    }
    app->close_requested = 1;
}

static const struct xdg_toplevel_listener toplevel_listener = {
    .configure = toplevel_configure,
    .close = toplevel_close,
};

static void welcome_decoration_configure(void *data,
        struct zxdg_toplevel_decoration_v1 *decoration, uint32_t mode) {
    (void)data;
    (void)decoration;
    (void)mode;
}

static const struct zxdg_toplevel_decoration_v1_listener welcome_decoration_listener = {
    .configure = welcome_decoration_configure,
};

static void pointer_enter(void *data, struct wl_pointer *pointer,
                          uint32_t serial, struct wl_surface *surface,
                          wl_fixed_t x, wl_fixed_t y) {
    (void)pointer;
    (void)serial;
    (void)surface;
    welcome_app_t *app = data;
    app->pointer_x = wl_fixed_to_int(x);
    app->pointer_y = wl_fixed_to_int(y);
}

static void pointer_leave(void *data, struct wl_pointer *pointer,
                          uint32_t serial, struct wl_surface *surface) {
    (void)pointer;
    (void)serial;
    (void)surface;
    welcome_app_t *app = data;
    app->pointer_x = -1;
    app->pointer_y = -1;
}

static void pointer_motion(void *data, struct wl_pointer *pointer,
                           uint32_t time, wl_fixed_t x, wl_fixed_t y) {
    (void)pointer;
    (void)time;
    welcome_app_t *app = data;
    app->pointer_x = wl_fixed_to_int(x);
    app->pointer_y = wl_fixed_to_int(y);
    if (app->file_manager_mode && app->file_manager_modern_ui &&
        app->file_drag_press_valid && !app->file_drag_active &&
        app->file_drag_press_serial) {
        int32_t dx = app->pointer_x - app->file_drag_press_x;
        int32_t dy = app->pointer_y - app->file_drag_press_y;
        if (dx < -8 || dx > 8 || dy < -8 || dy > 8) {
            uint32_t serial = app->file_drag_press_serial;
            app->file_drag_press_valid = 0;
            (void)welcome_file_manager_drag_begin(app, serial);
        }
    }
    if ((app->file_manager_mode &&
         app->file_manager_action == FILE_ACTION_MENU) ||
        (app->settings_mode && app->settings_menu_open))
        welcome_present(app);
}

static void pointer_button(void *data, struct wl_pointer *pointer,
                           uint32_t serial, uint32_t time, uint32_t button,
                           uint32_t state) {
    (void)pointer;
    welcome_app_t *app = data;
    if (app->file_manager_mode && state == WL_POINTER_BUTTON_STATE_PRESSED)
        app->file_clipboard_input_serial = serial;
    if (app->file_manager_mode && state == WL_POINTER_BUTTON_STATE_RELEASED &&
        button == BUTTON_LEFT)
        app->file_drag_press_valid = 0;
    int32_t design_x = app->width
        ? (int32_t)(((int64_t)app->pointer_x * WINDOW_WIDTH) / app->width)
        : app->pointer_x;
    int32_t design_y = app->height
        ? (int32_t)(((int64_t)app->pointer_y * WINDOW_HEIGHT) / app->height)
        : app->pointer_y;
    if (app->settings_mode && app->settings_modern_ui) {
        if (button == BUTTON_LEFT &&
            state == WL_POINTER_BUTTON_STATE_PRESSED) {
            welcome_settings_modern_pointer_event(app);
            welcome_present(app);
        }
        return;
    }
    if (app->file_manager_mode && !app->archive_mode && !app->file_manager_preview &&
        !app->file_manager_action && state == WL_POINTER_BUTTON_STATE_PRESSED) {
        if (button == BUTTON_LEFT && design_y >= 22 && design_y < 38 &&
            design_x >= 74 && design_x < 312) {
            welcome_file_manager_location_begin(app);
            welcome_present(app);
            return;
        }
        if (app->file_location_editing || app->file_search_editing) {
            app->file_location_editing = 0;
            app->file_search_editing = 0;
        }
    }
    if (app->image_viewer_mode) {
        if (button == BUTTON_LEFT && state == WL_POINTER_BUTTON_STATE_PRESSED &&
            design_y >= 152 && design_y < 178 && design_x >= 20 && design_x < 280) {
            welcome_image_viewer_zoom(app, design_x < 96 ? -1 : design_x < 176 ? 0 : 1);
            welcome_present(app);
        }
        return;
    }
    if (app->clipboard_provider_mode && button == BUTTON_LEFT &&
        state == WL_POINTER_BUTTON_STATE_PRESSED) {
        printf("Clipboard Example: pointer press received x=%d y=%d serial=%u\n",
               design_x, design_y, serial);
        fflush(stdout);
        if (design_y >= 78 && design_y < 104) {
            (void)welcome_notification_post_sample(app);
            welcome_present(app);
        } else if (welcome_clipboard_provider_publish(app, serial) != 0) {
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "CLIPBOARD SERVICE ERROR");
            welcome_present(app);
        }
        return;
    }
    if (app->notification_center_mode) {
        if (button == BUTTON_LEFT &&
            state == WL_POINTER_BUTTON_STATE_PRESSED) {
            if (design_y >= 28 && design_y < 44 &&
                design_x >= 20 && design_x < 100) {
                (void)welcome_notification_center_refresh(app);
            } else if (design_y >= 48 && design_y < 160 &&
                       design_x >= 20 && design_x < 300) {
                uint32_t selected = (uint32_t)(design_y - 48) / 14U;
                if (selected < app->notification_record_count)
                    app->notification_selected = selected;
            } else if (design_y >= 160 && design_y < 176) {
                if (design_x < 160 && app->notification_record_count &&
                    app->notification_selected <
                        app->notification_record_count)
                    (void)welcome_notification_center_action(
                        app, OS_DESKTOP_OP_DISMISS_NOTIFICATION,
                        app->notification_records[
                            app->notification_selected].id);
                else if (design_x >= 160)
                    (void)welcome_notification_center_action(
                        app, OS_DESKTOP_OP_CLEAR_NOTIFICATION_HISTORY, 0);
            }
            welcome_present(app);
        }
        return;
    }
    if (app->task_manager_mode && button == BUTTON_LEFT &&
        state == WL_POINTER_BUTTON_STATE_PRESSED) {
        if (design_y >= 30 && design_y < 47 &&
            design_x >= 24 && design_x < 92) {
            (void)welcome_task_manager_refresh(app);
        } else if (design_y >= 52 && design_y < 122 &&
                   design_x >= 24 && design_x < 296) {
            uint32_t first = app->task_selected >=
                    TASK_MANAGER_VISIBLE_ENTRY_COUNT
                ? app->task_selected - TASK_MANAGER_VISIBLE_ENTRY_COUNT + 1U
                : 0U;
            uint32_t selected = first + (uint32_t)(design_y - 52) / 14U;
            if (selected < app->task_record_count)
                welcome_task_manager_select(app, selected);
        } else if (design_y >= 144 && design_y < 166) {
            if (design_x >= 24 && design_x < 154)
                (void)welcome_task_manager_activate(app);
            else if (design_x >= 160 && design_x < 296)
                (void)welcome_task_manager_force_quit(app);
        }
        welcome_present(app);
        return;
    }
    if (app->terminal_mode) return;
    if (app->file_manager_mode && app->file_manager_modern_ui &&
        state == WL_POINTER_BUTTON_STATE_PRESSED &&
        (button == BUTTON_LEFT || button == BUTTON_RIGHT) &&
        !app->archive_mode && !app->file_manager_preview &&
        app->file_manager_action == FILE_ACTION_NONE &&
        __atomic_load_n(&app->archive_job.state, __ATOMIC_ACQUIRE) == 0 &&
        __atomic_load_n(&app->transfer_job.state, __ATOMIC_ACQUIRE) == 0) {
        welcome_file_manager_modern_pointer(app, button, time);
        welcome_present(app);
        return;
    }
    if (welcome_file_manager_show_places(app) && design_x >= 20 && design_x < 100 &&
        design_y >= 60 && design_y < 160 &&
        state == WL_POINTER_BUTTON_STATE_PRESSED &&
        (button == BUTTON_LEFT || button == BUTTON_RIGHT)) {
        int place = welcome_file_manager_place_at(design_x, design_y);
        if (button == BUTTON_LEFT && place >= 0) {
            const char *path = welcome_file_manager_place_path(app, (uint32_t)place);
            if (path && welcome_file_manager_navigate(app, path, 0)) {
                printf("File Manager: place selected=%d path=%s\n", place, path);
                fflush(stdout);
            }
        }
        welcome_present(app);
        return;
    }
    if (app->file_manager_mode && !app->archive_mode &&
        state == WL_POINTER_BUTTON_STATE_PRESSED && button == BUTTON_RIGHT &&
        !app->file_manager_preview && !app->file_manager_action &&
        design_y >= 60 && design_y < 151 &&
        design_x >= (welcome_file_manager_show_places(app) ? 100 : 20) && design_x < 312) {
        int cell = welcome_file_manager_grid(app)
            ? welcome_file_manager_grid_cell(app, welcome_file_manager_show_places(app) ? 100U : 20U,
                (uint32_t)design_x, (uint32_t)design_y)
            : (design_y - 60) / 13;
        uint32_t index = app->file_manager_page * welcome_file_manager_page_size(app) +
                         (uint32_t)cell;
        if (cell >= 0 && index < app->file_manager_entry_count) {
            if (!os_file_selection_contains(&app->file_selection, index))
                welcome_file_manager_select(app, index, 0, 0);
            else app->file_selection.focus = (int32_t)index;
        } else {
            os_file_selection_clear(&app->file_selection);
        }
        app->file_menu_anchor_x = design_x + 8;
        app->file_menu_anchor_y = design_y + 8;
        welcome_file_manager_begin_action(app, FILE_ACTION_MENU);
        puts("File Manager: context menu opened");
        fflush(stdout);
        welcome_present(app);
        return;
    }
    if (app->file_manager_mode && button == BUTTON_LEFT &&
        state == WL_POINTER_BUTTON_STATE_PRESSED) {
        if (app->archive_job.create &&
            __atomic_load_n(&app->archive_job.state, __ATOMIC_ACQUIRE)) {
            if (design_x >= 20 && design_x < 150 && design_y >= 112 && design_y < 138)
                __atomic_store_n(&app->archive_job.cancel_requested, 1, __ATOMIC_RELEASE);
            welcome_present(app);
            return;
        }
        if (__atomic_load_n(&app->transfer_job.state, __ATOMIC_ACQUIRE) &&
            design_x >= 240 && design_x < 312 &&
            design_y >= 158 && design_y < 180) {
            __atomic_store_n(&app->transfer_job.cancel_requested, 1,
                             __ATOMIC_RELEASE);
            welcome_present(app);
            return;
        }
        if (app->file_manager_action) {
            if (app->file_manager_action == FILE_ACTION_PROPERTIES) {
                welcome_file_manager_close_action(app);
                welcome_present(app);
                return;
            }
            if (app->file_manager_action == FILE_ACTION_MENU) {
                int32_t mx, my;
                uint32_t mw, mh;
                welcome_file_manager_menu_geometry(app, &mx, &my, &mw, &mh);
                if (design_x >= mx && design_x < mx + (int32_t)mw &&
                    design_y >= my && design_y < my + (int32_t)mh) {
                    uint32_t rows = welcome_file_manager_menu_row_count(app);
                    if (design_y >= my + (int32_t)FILE_MENU_PADDING) {
                        uint32_t row = (uint32_t)(
                            design_y - my - (int32_t)FILE_MENU_PADDING) /
                            welcome_file_manager_menu_row_height(app);
                        if (row < rows &&
                            welcome_file_manager_menu_row_enabled(app, row)) {
                            uint16_t action =
                                welcome_file_manager_menu_action_at(app, row);
                            if (action != OS_MENU_ACTION_NONE)
                                welcome_file_manager_menu_dispatch(app, action);
                        }
                    }
                } else {
                    app->file_manager_action = FILE_ACTION_NONE;
                }
            } else if (design_y >= 112 && design_y < 141) {
                if (design_x >= 20 && design_x < 152)
                    welcome_file_manager_commit_action(app);
                else if (design_x >= 160 && design_x < 300)
                    app->file_manager_action = FILE_ACTION_NONE;
            }
            welcome_present(app);
            return;
        }
        if (app->file_manager_preview && !app->archive_mode) {
            if (design_y >= 38 && design_y < 58 &&
                design_x >= 20 && design_x < 72) {
                welcome_file_manager_close_preview(app);
                welcome_present(app);
            } else if (design_y >= 144 && design_y < 164 && design_x >= 24 &&
                       design_x < 96 && welcome_file_manager_is_bmp_path(
                           app->file_manager_preview_path)) {
                (void)welcome_file_manager_open_with_default(app);
                welcome_present(app);
            } else if (design_y >= 144 && design_y < 164 &&
                       design_x >= 96 && design_x < 224) {
                if (welcome_file_manager_is_bmp_path(
                        app->file_manager_preview_path))
                    (void)welcome_file_manager_set_wallpaper(app);
                else
                    (void)welcome_file_manager_open_with_default(app);
                welcome_present(app);
            }
            return;
        }
        if (!app->archive_mode && !app->file_manager_preview &&
            design_y >= 3 && design_y < 20 &&
            design_x >= 324 && design_x < 392 &&
            app->width >= 480U && app->height >= 270U) {
            welcome_file_manager_toggle_sort(app);
            welcome_present(app);
            return;
        }
        if (!app->archive_mode && !app->file_manager_preview &&
            design_y >= 3 && design_y < 20 &&
            design_x >= 400 && design_x < 468 &&
            app->width >= 480U && app->height >= 270U) {
            welcome_file_manager_toggle_hidden(app);
            welcome_present(app);
            return;
        }
        if (!app->archive_mode && design_y >= 3 && design_y < 20 &&
            design_x >= 240 && design_x < 312 &&
            app->width >= 480U && app->height >= 270U) {
            welcome_file_manager_set_view(app, !welcome_file_manager_grid(app));
            welcome_present(app);
            return;
        }
        if (app->archive_mode) {
            if (__atomic_load_n(&app->archive_job.state, __ATOMIC_ACQUIRE)) {
                if (design_y >= 112 && design_y < 138 && design_x >= 20 && design_x < 150)
                    __atomic_store_n(&app->archive_job.cancel_requested, 1, __ATOMIC_RELEASE);
            } else if (app->archive_extract_confirm) {
                if (design_y >= 112 && design_y < 138) {
                    if (design_x >= 20 && design_x < 150)
                        welcome_file_manager_extract_zip(app);
                    else if (design_x >= 160 && design_x < 285)
                        app->archive_extract_confirm = 0;
                }
            } else if (design_y >= 150 && design_y < 166 &&
                       design_x >= 20 && design_x < 170) {
                app->archive_extract_confirm = 1;
            } else if (design_y >= 38 && design_y < 58 &&
                design_x >= 20 && design_x < 154) {
                welcome_file_manager_close_zip(app);
            } else if (design_y >= 38 && design_y < 58 &&
                       design_x >= 156 && design_x < 210) {
                if (app->file_manager_page) --app->file_manager_page;
            } else if (design_y >= 38 && design_y < 58 &&
                       design_x >= 212 && design_x < 264) {
                uint32_t page_count = (app->file_manager_entry_count +
                    FILE_MANAGER_VISIBLE_ENTRY_COUNT - 1U) /
                    FILE_MANAGER_VISIBLE_ENTRY_COUNT;
                if (page_count && app->file_manager_page + 1U < page_count)
                    ++app->file_manager_page;
            } else if (design_y >= 60 && design_y < 151 &&
                       design_x >= 20 && design_x < 300) {
                uint32_t index = app->file_manager_page *
                    FILE_MANAGER_VISIBLE_ENTRY_COUNT +
                    (uint32_t)(design_y - 60) / 13U;
                if (index < app->file_manager_entry_count) {
                    const welcome_file_entry_t *entry =
                        &app->file_manager_entries[index];
                    if (entry->is_directory)
                        snprintf(app->desktop_status,
                                 sizeof(app->desktop_status),
                                 "DIRECTORY; NESTED VIEW N/A");
                    else
                        snprintf(app->desktop_status,
                                 sizeof(app->desktop_status),
                                 "%s  %u BYTES",
                                 entry->archive_method == 0U
                                     ? "STORED" : "DEFLATE",
                                 entry->archive_uncompressed_size);
                }
            } else {
                return;
            }
            welcome_present(app);
            return;
        }
        if (design_y >= 22 && design_y < 38 && design_x >= 20 && design_x < 74) {
            welcome_file_manager_history_move(app, design_x < 47 ? -1 : 1);
            welcome_present(app);
            return;
        }
        if (design_y >= 38 && design_y < 58 &&
            design_x >= 20 && design_x < 74) {
            welcome_file_manager_parent(app);
        } else if (design_y >= 38 && design_y < 58 &&
                   design_x >= 76 && design_x < 130) {
            (void)welcome_file_manager_refresh(app);
        } else if (design_y >= 38 && design_y < 58 &&
                   design_x >= 130 && design_x < 154) {
            welcome_file_manager_switch_volume(app);
        } else if (design_y >= 38 && design_y < 58 &&
                   design_x >= 156 && design_x < 210) {
            if (app->file_manager_page) --app->file_manager_page;
        } else if (design_y >= 38 && design_y < 58 &&
                   design_x >= 212 && design_x < 264) {
            uint32_t page_size = welcome_file_manager_page_size(app);
            uint32_t page_count = (app->file_manager_entry_count + page_size - 1U) / page_size;
            if (page_count && app->file_manager_page + 1U < page_count)
                ++app->file_manager_page;
        } else if (design_y >= 38 && design_y < 58 &&
                   design_x >= 264 && design_x < 312) {
            welcome_file_manager_begin_action(app, FILE_ACTION_MENU);
        } else if (design_y >= 60 && design_y < 151 &&
                   design_x >= (welcome_file_manager_show_places(app) ? 100 : 20) &&
                   design_x < 312) {
            int cell = welcome_file_manager_grid(app)
                ? welcome_file_manager_grid_cell(app, welcome_file_manager_show_places(app) ? 100U : 20U,
                    (uint32_t)design_x, (uint32_t)design_y)
                : (design_y - 60) / 13;
            if (cell >= 0) {
                uint32_t index = app->file_manager_page * welcome_file_manager_page_size(app) +
                                 (uint32_t)cell;
                if (index < app->file_manager_entry_count &&
                    (app->control_down || app->shift_down)) {
                    welcome_file_manager_select(app, index, app->control_down, app->shift_down);
                    app->file_manager_last_click_index = -1;
                    welcome_file_manager_report_selection(app);
                } else if (index < app->file_manager_entry_count) {
                    if (app->file_manager_last_click_index == (int32_t)index &&
                        (uint32_t)(time - app->file_manager_last_click_time) <=
                            welcome_pointer_double_click_ms(app)) {
                        app->file_manager_last_click_index = -1;
                        welcome_file_manager_open(app, index);
                    } else {
                        welcome_file_manager_select(app, index, 0, 0);
                        app->file_manager_last_click_index = (int32_t)index;
                        app->file_manager_last_click_time = time;
                        welcome_file_manager_report_selection(app);
                    }
                } else if (!app->control_down && !app->shift_down) {
                    os_file_selection_clear(&app->file_selection);
                    app->file_manager_last_click_index = -1;
                }
            }
        } else {
            return;
        }
        welcome_present(app);
        return;
    }
    if (app->text_viewer_mode || app->image_viewer_mode || app->clock_mode) return;
    if (app->settings_mode && button == BUTTON_RIGHT &&
        state == WL_POINTER_BUTTON_STATE_PRESSED) {
        if (app->settings_menu_open) {
            welcome_settings_menu_close(app);
            welcome_present(app);
            return;
        }
        if (app->settings_category_directory &&
            design_y >= 48 && design_y < 146 &&
            design_x >= 24 && design_x < 296) {
            uint32_t row = (uint32_t)(design_y - 48) / 14U;
            uint32_t first = welcome_settings_category_list_page(app) *
                SETTINGS_CATEGORY_VISIBLE_COUNT;
            uint32_t index = first + row;
            if (row < SETTINGS_CATEGORY_VISIBLE_COUNT &&
                index < SETTINGS_CATEGORY_COUNT)
                app->settings_selected_category = index;
        }
        app->settings_menu_anchor_x = design_x + 8;
        app->settings_menu_anchor_y = design_y + 8;
        app->settings_menu_open = 1;
        puts("Settings: context menu opened");
        fflush(stdout);
        welcome_present(app);
        return;
    }
    if (app->settings_mode && button == BUTTON_LEFT &&
        state == WL_POINTER_BUTTON_STATE_PRESSED) {
        printf("Settings UI: pointer press page=%u x=%d y=%d\n",
               app->settings_page, design_x, design_y);
        fflush(stdout);
        if (app->settings_menu_open) {
            int32_t mx, my;
            uint32_t mw, mh;
            welcome_settings_menu_geometry(app, &mx, &my, &mw, &mh);
            if (design_x >= mx && design_x < mx + (int32_t)mw &&
                design_y >= my && design_y < my + (int32_t)mh) {
                uint32_t rows = welcome_settings_menu_item_count(app);
                uint32_t row = design_y >= my + (int32_t)SETTINGS_MENU_PADDING
                    ? (uint32_t)(design_y - my -
                        (int32_t)SETTINGS_MENU_PADDING) /
                        SETTINGS_MENU_ROW_HEIGHT
                    : rows;
                welcome_settings_menu_close(app);
                if (row < rows) {
                    if (app->settings_category_directory) {
                        if (row == 0U)
                            welcome_settings_category_open(app);
                        else if (app->dwm_dark_known)
                            welcome_dwm_dark_request(app,
                                                     OS_DESKTOP_OP_SET_DWM_DARK,
                                                     !app->dwm_dark);
                        else
                            welcome_dwm_dark_request(
                                app, OS_DESKTOP_OP_GET_DWM_DARK, 0);
                    } else if (row == 0U) {
                        welcome_settings_go_back(app);
                    } else if (row == 1U) {
                        welcome_settings_page_refresh(app);
                        snprintf(app->desktop_status,
                                 sizeof(app->desktop_status),
                                 "SETTINGS REFRESHED");
                        puts("Settings: context menu refreshed");
                        fflush(stdout);
                    } else if (app->dwm_dark_known) {
                        welcome_dwm_dark_request(
                            app, OS_DESKTOP_OP_SET_DWM_DARK, !app->dwm_dark);
                    } else {
                        welcome_dwm_dark_request(
                            app, OS_DESKTOP_OP_GET_DWM_DARK, 0);
                    }
                }
            } else {
                welcome_settings_menu_close(app);
            }
            welcome_present(app);
            return;
        }
        if (app->settings_category_directory) {
            if (design_y >= 30 && design_y < 45 &&
                design_x >= 24 && design_x < 80) {
                welcome_settings_category_page_move(app, -1);
            } else if (design_y >= 30 && design_y < 45 &&
                       design_x >= 240 && design_x < 296) {
                welcome_settings_category_page_move(app, 1);
            } else if (design_y >= 48 && design_y < 146 &&
                       design_x >= 24 && design_x < 296) {
                uint32_t row = (uint32_t)(design_y - 48) / 14U;
                uint32_t first =
                    welcome_settings_category_list_page(app) *
                    SETTINGS_CATEGORY_VISIBLE_COUNT;
                uint32_t index = first + row;
                if (row < SETTINGS_CATEGORY_VISIBLE_COUNT &&
                    index < SETTINGS_CATEGORY_COUNT) {
                    app->settings_selected_category = index;
                    welcome_settings_category_open(app);
                }
            }
            welcome_present(app);
            return;
        }
        if (design_y >= 30 && design_y < 45 &&
            design_x >= 24 && design_x < 80) {
            if (app->settings_category_controls)
                welcome_settings_go_back(app);
            else
                app->settings_category_directory = 1;
            welcome_present(app);
            return;
        }
        if (!app->settings_category_controls) {
            if (app->settings_page != SETTINGS_PAGE_UNIMPLEMENTED &&
                design_y >= 118 && design_y < 142 &&
                design_x >= 24 && design_x < 296)
                welcome_settings_open_controls(app);
            welcome_present(app);
            return;
        } else if (app->settings_page == SETTINGS_PAGE_DEFAULT_APPS) {
            if (design_x >= 24 && design_x < 296) {
                if (design_y >= 48 && design_y < 68)
                    welcome_handler_control(app, design_x < 160 ? 4U : 5U);
                else if (design_y >= 84 && design_y < 104)
                    welcome_handler_control(app, design_x < 160 ? 0U : 1U);
                else if (design_y >= 116 && design_y < 140)
                    welcome_handler_control(app, design_x < 160 ? 2U : 3U);
            }
        } else if (app->settings_page == SETTINGS_PAGE_SHORTCUTS) {
            if (design_x >= 24 && design_x < 296) {
                if (design_y >= 68 && design_y < 84) {
                    if (design_x < 92) welcome_shortcut_control(app, 2);
                    else if (design_x >= 228) welcome_shortcut_control(app, 3);
                } else if (design_y >= 88 && design_y < 104) {
                    welcome_shortcut_control(app, 4U + (design_x - 24U) / 68U);
                } else if (design_y >= 110 && design_y < 126) {
                    welcome_shortcut_control(app, design_x < 160 ? 0 : 1);
                } else if (design_y >= 132 && design_y < 148) {
                    welcome_shortcut_control(app, design_x < 114 ? 8 :
                                                   design_x < 205 ? 9 : 10);
                }
            }
        } else if (app->settings_page == SETTINGS_PAGE_SIDELOAD) {
            if (design_y >= 107 && design_y < 123 &&
                design_x >= 24 && design_x < 296) {
                welcome_settings_sideload_install_action(app);
            } else if (design_y >= 145 && design_y < 163 &&
                       design_x >= 24 && design_x < 296) {
                app->sideload_confirm_pending = 0;
                if (design_x < 88 ||
                    (design_x >= 88 && design_x < 152)) {
                    app->installed_remove_pending = 0;
                    if (app->installed_app_count) {
                        uint32_t count = app->installed_app_count;
                        app->installed_selected = design_x < 88
                            ? (app->installed_selected + count - 1U) % count
                            : (app->installed_selected + 1U) % count;
                        snprintf(app->desktop_status,
                                 sizeof(app->desktop_status),
                                 "INSTALLED APP SELECTED");
                    }
                } else if (design_x < 224) {
                    app->installed_remove_pending = 0;
                    (void)welcome_settings_sideload_launch(app);
                } else {
                    welcome_settings_sideload_remove_action(app);
                }
            }
        } else if (app->settings_page == SETTINGS_PAGE_AUDIO &&
                   design_y >= 108 && design_y < 132 &&
                   design_x >= 24 && design_x < 96) {
            (void)welcome_audio_volume_adjust(app, -1);
        } else if (app->settings_page == SETTINGS_PAGE_AUDIO &&
                   design_y >= 108 && design_y < 132 &&
                   design_x >= 100 && design_x < 172) {
            (void)welcome_audio_volume_adjust(app, 1);
        } else if (app->settings_page == SETTINGS_PAGE_AUDIO &&
                   design_y >= 136 && design_y < 156 &&
                   design_x >= 24 && design_x < 296) {
            (void)welcome_audio_test_output(app);
        } else if (app->settings_page == SETTINGS_PAGE_DISPLAY &&
                   design_y >= 110 && design_y < 132 &&
                   design_x >= 24 && design_x < 296) {
            (void)welcome_display_mode_select(
                app, design_x < 160 ? -1 : 1);
        } else if (app->settings_page == SETTINGS_PAGE_DISPLAY &&
                   design_y >= 136 && design_y < 156 &&
                   design_x >= 24 && design_x < 296) {
            (void)welcome_display_mode_apply(app);
        } else if (app->settings_page == 0 &&
                   design_y >= 96 && design_y < 132 &&
                   design_x >= 24 && design_x < 296) {
            if (design_x < 112) {
                (void)welcome_driver_lifecycle(
                    app, OS_DRIVER_MANAGER_OP_START);
            } else if (design_x < 204) {
                (void)welcome_driver_lifecycle(
                    app, OS_DRIVER_MANAGER_OP_STOP);
            } else if (app->driver_count) {
                app->driver_selected =
                    (app->driver_selected + 1U) % app->driver_count;
                snprintf(app->desktop_status,
                         sizeof(app->desktop_status), "DRIVER SELECTED");
            }
        } else if (app->settings_page == 0 &&
                   design_y >= 138 && design_y < 166 &&
                   design_x >= 24 && design_x < 296) {
            (void)welcome_driver_refresh(app);
        } else if (app->settings_page == 1 &&
                   design_y >= 96 && design_y < 104 &&
                   design_x >= 24 && design_x < 296 &&
                   app->selected_app_index < app->settings_app_count &&
                   (app->settings_app_network_declared[
                        app->selected_app_index] &
                    OS_APP_CAPABILITY_NETWORK_CONNECT)) {
            (void)welcome_settings_permission_toggle(
                app, OS_APP_CAPABILITY_NETWORK_CONNECT);
        } else if (app->settings_page == 1 &&
                   design_y >= 104 && design_y < 112 &&
                   design_x >= 24 && design_x < 296 &&
                   app->selected_app_index < app->settings_app_count &&
                   (app->settings_app_network_declared[
                        app->selected_app_index] &
                    OS_APP_CAPABILITY_NETWORK_LISTEN)) {
            (void)welcome_settings_permission_toggle(
                app, OS_APP_CAPABILITY_NETWORK_LISTEN);
        } else if (app->settings_page == 1 &&
                   design_y >= 112 && design_y < 119 &&
                   design_x >= 24 && design_x < 296 &&
                   app->selected_app_index < app->settings_app_count &&
                   (app->settings_app_network_declared[
                        app->selected_app_index] &
                    OS_APP_CAPABILITY_PRINTER_SUBMIT)) {
            (void)welcome_settings_permission_toggle(
                app, OS_APP_CAPABILITY_PRINTER_SUBMIT);
        } else if (app->settings_page == 1 &&
                   design_y >= 119 && design_y < 128 &&
                   design_x >= 24 && design_x < 296 &&
                   app->selected_app_index < app->settings_app_count &&
                   (app->settings_app_network_declared[
                        app->selected_app_index] &
                    OS_APP_CAPABILITY_NOTIFICATION_SEND)) {
            (void)welcome_settings_permission_toggle(
                app, OS_APP_CAPABILITY_NOTIFICATION_SEND);
        } else if (app->settings_page == 1 &&
                   design_y >= 130 && design_y < 143 &&
                   design_x >= 24 && design_x < 296) {
            if (design_x < 78 && app->settings_app_count) {
                uint32_t count = app->settings_app_count;
                app->selected_app_index =
                    (app->selected_app_index + count - 1U) % count;
            } else if (design_x < 132 && app->settings_app_count) {
                app->selected_app_index =
                    (app->selected_app_index + 1U) %
                    app->settings_app_count;
            } else if (design_x < 186) {
                (void)welcome_settings_clear_clipboard(app);
            } else if (design_x < 240) {
                app->control_test_requested = 1;
                snprintf(app->desktop_status, sizeof(app->desktop_status),
                         "CLIPBOARD TEST QUEUED");
            } else {
                (void)welcome_settings_catalog_refresh(app);
                (void)welcome_settings_last_app_refresh(app);
            }
        } else if (app->settings_page == 2 &&
                   design_y >= 82 && design_y < 106 &&
                   design_x >= 24 && design_x < 296) {
            if (app->desktop_target_count) {
                if (design_x < 158) {
                    app->desktop_selection_index =
                        (app->desktop_selection_index +
                         app->desktop_target_count - 1U) %
                        app->desktop_target_count;
                } else {
                    app->desktop_selection_index =
                        (app->desktop_selection_index + 1U) %
                        app->desktop_target_count;
                }
            }
            (void)welcome_session_refresh(app, 0);
        } else if (app->settings_page == 2 &&
                   design_y >= 108 && design_y < 138 &&
                   design_x >= 24 && design_x < 296) {
            if (design_x < 112) {
                (void)welcome_workspace_request(
                    app, OS_DESKTOP_OP_SWITCH_WORKSPACE, -1, 0);
            } else if (design_x < 204) {
                (void)welcome_workspace_request(
                    app, OS_DESKTOP_OP_SWITCH_WORKSPACE, 1, 0);
            } else {
                if (app->desktop_target_window) {
                    (void)welcome_workspace_request(
                        app,
                        OS_DESKTOP_OP_MOVE_WINDOW_TO_NEXT_WORKSPACE, 0,
                        app->desktop_target_window);
                } else {
                    snprintf(app->desktop_status,
                             sizeof(app->desktop_status),
                             "NO WINDOW SELECTED");
                }
            }
        } else if (app->settings_page == 2 &&
                   design_y >= 140 && design_y < 155 &&
                   design_x >= 24 && design_x < 158) {
            uint32_t next_layout = (app->keyboard_layout + 1U) %
                OS_DESKTOP_KEYBOARD_LAYOUT_COUNT;
            (void)welcome_keyboard_layout_request(
                app, OS_DESKTOP_OP_SET_KEYBOARD_LAYOUT, next_layout);
        } else if (app->settings_page == 2 &&
                   design_y >= 155 && design_y < 166 &&
                   design_x >= 24 && design_x < 158) {
            (void)welcome_keyboard_repeat_advance(app);
        } else if (app->settings_page == 2 &&
                   design_y >= 166 && design_y < 180 &&
                   design_x >= 24 && design_x < 296) {
            if (design_x < 160)
                (void)welcome_pointer_speed_advance(app);
            else if (design_x >= 162)
                (void)welcome_cursor_size_advance(app);
        } else if (app->settings_page == 3 &&
                   design_y >= 120 && design_y < 144 &&
                   design_x >= 24 && design_x < 296) {
            (void)welcome_settings_storage_refresh(app);
        } else if (app->settings_page == 4 &&
                   design_y >= 126 && design_y < 144 &&
                   design_x >= 24 && design_x < 296) {
            (void)welcome_settings_system_info_refresh(app);
        } else if (app->settings_page == SETTINGS_PAGE_WALLPAPER &&
                   design_y >= 122 && design_y < 146 &&
                   design_x >= 24 && design_x < 296) {
            (void)welcome_wallpaper_advance(app, 1);
        } else if (app->settings_page == SETTINGS_PAGE_COLOR &&
                   design_x >= 24 && design_x < 296 && design_y >= 72 && design_y < 104) {
            if (app->desktop_accent_known)
                (void)welcome_accent_request(app, OS_DESKTOP_OP_SET_ACCENT,
                                             (design_x - 24U) / 68U);
            else (void)welcome_accent_request(app, OS_DESKTOP_OP_GET_ACCENT, 0);
        } else if (app->settings_page == SETTINGS_PAGE_COLOR &&
                   design_x >= 24 && design_x < 296 && design_y >= 110 && design_y < 142) {
            welcome_accent_step(app, design_x < 160 ? -1 : 1);
        } else if (app->settings_page == SETTINGS_PAGE_THEME &&
                   design_x >= 24 && design_x < 296 && design_y >= 72 && design_y < 104) {
            uint32_t id = (design_x - 24U) / 68U;
            if (app->dwm_theme_known && id < OS_DESKTOP_DWM_COUNT)
                (void)welcome_dwm_theme_request(app, OS_DESKTOP_OP_SET_DWM_THEME, id);
            else
                (void)welcome_dwm_theme_request(app, OS_DESKTOP_OP_GET_DWM_THEME, 0);
        } else if (app->settings_page == SETTINGS_PAGE_THEME &&
                   design_x >= 24 && design_x < 296 && design_y >= 110 && design_y < 142) {
            int dark = design_x >= 160 ? 1 : 0;
            if (app->dwm_dark_known)
                (void)welcome_dwm_dark_request(app, OS_DESKTOP_OP_SET_DWM_DARK, dark);
            else
                (void)welcome_dwm_dark_request(app, OS_DESKTOP_OP_GET_DWM_DARK, 0);
        } else if (app->settings_page == SETTINGS_PAGE_SESSION_PASSWORD &&
                   design_x >= 24 && design_x < 296 && design_y >= 108 && design_y < 140) {
            if (app->session_lock_known &&
                (app->session_lock_state == OS_DESKTOP_SESSION_LOCK_PERSISTENT ||
                 app->session_lock_state == OS_DESKTOP_SESSION_LOCK_TEMPORARY))
                (void)welcome_session_password_request(app, 1);
            else (void)welcome_session_password_request(app, 0);
        } else if (app->settings_page == SETTINGS_PAGE_WINDOW_BEHAVIOR &&
                   design_x >= 24 && design_x < 296 && design_y >= 102 && design_y < 130) {
            welcome_window_snap_step(app, design_x < 160 ? -1 : 1);
        } else if (app->settings_page == SETTINGS_PAGE_WINDOW_BEHAVIOR &&
                   design_x >= 24 && design_x < 296 && design_y >= 136 && design_y < 156) {
            welcome_window_snap_step(app, 0);
        } else if (app->settings_page == SETTINGS_PAGE_DOCK &&
                   design_y >= 94 && design_y < 124 &&
                   design_x >= 24 && design_x < 296) {
            if (app->dock_visibility_known)
                (void)welcome_dock_visibility_toggle(app);
            else
                (void)welcome_dock_visibility_request(
                    app, OS_DESKTOP_OP_GET_DOCK_VISIBILITY, 0);
        } else if (app->settings_page == SETTINGS_PAGE_DOCK &&
                   design_y >= 126 && design_y < 150 &&
                   design_x >= 24 && design_x < 296) {
            (void)welcome_dock_auto_hide_toggle(app);
        } else if (app->settings_page == SETTINGS_PAGE_DATE_TIME &&
                   design_y >= 102 && design_y < 128 &&
                   design_x >= 24 && design_x < 296) {
            (void)welcome_time_format_toggle(app);
        }
        welcome_present(app);
        return;
    }
    if (button == BUTTON_LEFT &&
        state == WL_POINTER_BUTTON_STATE_PRESSED &&
        design_x >= 24 && design_x < 296 &&
        design_y >= 46 && design_y < 86) {
        if (design_x < 92) {
            (void)welcome_session_launch(app, app->selected_app_index);
        } else if (design_x < 160) {
            (void)welcome_session_open_sample_text(app);
        } else {
            (void)welcome_session_refresh(app,
                design_x < 228 ? 1 : 2);
        }
        welcome_present(app);
        return;
    }
    if (button != BUTTON_LEFT || state != WL_POINTER_BUTTON_STATE_PRESSED ||
        design_x < 24 || design_x >= 296 ||
        design_y < 92 || design_y >= 148)
        return;
    app->highlighted = !app->highlighted;
    uint32_t app_count = app->app_directory_count
        ? app->app_directory_count : (uint32_t)OS_BUILTIN_APP_COUNT;
    app->selected_app_index = (app->selected_app_index + 1U) % app_count;
    welcome_present(app);
}

static void pointer_axis(void *data, struct wl_pointer *pointer,
                         uint32_t time, uint32_t axis, wl_fixed_t value) {
    (void)pointer;
    (void)time;
    welcome_app_t *app = data;
    if (app && app->settings_mode && app->settings_modern_ui &&
        axis == WL_POINTER_AXIS_VERTICAL_SCROLL && value) {
        welcome_settings_modern_wheel(app, value > 0 ? 1 : -1);
        welcome_present(app);
        return;
    }
    if (app && app->file_manager_mode && app->file_manager_modern_ui &&
        axis == WL_POINTER_AXIS_VERTICAL_SCROLL && value &&
        !app->archive_mode && !app->file_manager_preview &&
        app->file_manager_action == FILE_ACTION_NONE &&
        __atomic_load_n(&app->archive_job.state, __ATOMIC_ACQUIRE) == 0 &&
        __atomic_load_n(&app->transfer_job.state, __ATOMIC_ACQUIRE) == 0) {
        welcome_file_manager_modern_wheel(app, value > 0 ? 1 : -1);
        welcome_present(app);
        return;
    }
    if (app && app->image_viewer_mode && axis == WL_POINTER_AXIS_VERTICAL_SCROLL && value) {
        welcome_image_viewer_zoom(app, value < 0 ? 1 : -1);
        welcome_present(app);
    }
}

static const struct wl_pointer_listener pointer_listener = {
    .enter = pointer_enter,
    .leave = pointer_leave,
    .motion = pointer_motion,
    .button = pointer_button,
    .axis = pointer_axis,
};

static char welcome_key_character(uint32_t key, int shifted, int caps) {
    char ch = 0;
    switch (key) {
    case 16: ch = 'q'; break; case 17: ch = 'w'; break;
    case 18: ch = 'e'; break; case 19: ch = 'r'; break;
    case 20: ch = 't'; break; case 21: ch = 'y'; break;
    case 22: ch = 'u'; break; case 23: ch = 'i'; break;
    case 24: ch = 'o'; break; case 25: ch = 'p'; break;
    case 30: ch = 'a'; break; case 31: ch = 's'; break;
    case 32: ch = 'd'; break; case 33: ch = 'f'; break;
    case 34: ch = 'g'; break; case 35: ch = 'h'; break;
    case 36: ch = 'j'; break; case 37: ch = 'k'; break;
    case 38: ch = 'l'; break; case 44: ch = 'z'; break;
    case 45: ch = 'x'; break; case 46: ch = 'c'; break;
    case 47: ch = 'v'; break; case 48: ch = 'b'; break;
    case 49: ch = 'n'; break; case 50: ch = 'm'; break;
    case 2: ch = shifted ? '!' : '1'; break;
    case 3: ch = shifted ? '@' : '2'; break;
    case 4: ch = shifted ? '#' : '3'; break;
    case 5: ch = shifted ? '$' : '4'; break;
    case 6: ch = shifted ? '%' : '5'; break;
    case 7: ch = shifted ? '^' : '6'; break;
    case 8: ch = shifted ? '&' : '7'; break;
    case 9: ch = shifted ? '*' : '8'; break;
    case 10: ch = shifted ? '(' : '9'; break;
    case 11: ch = shifted ? ')' : '0'; break;
    case 12: ch = shifted ? '_' : '-'; break;
    case 13: ch = shifted ? '+' : '='; break;
    case 26: ch = shifted ? '{' : '['; break;
    case 27: ch = shifted ? '}' : ']'; break;
    case 39: ch = shifted ? ':' : ';'; break;
    case 40: ch = shifted ? '"' : '\''; break;
    case 41: ch = shifted ? '~' : '`'; break;
    case 43: ch = shifted ? '|' : '\\'; break;
    case 51: ch = shifted ? '<' : ','; break;
    case 52: ch = shifted ? '>' : '.'; break;
    case 53: ch = shifted ? '?' : '/'; break;
    case 57: ch = ' '; break;
    default: return 0;
    }
    if (ch >= 'a' && ch <= 'z' && (shifted != caps))
        ch = (char)(ch - 'a' + 'A');
    return ch;
}

static void keyboard_keymap(void *data, struct wl_keyboard *keyboard,
                            uint32_t format, int32_t fd, uint32_t size) {
    welcome_app_t *app = data;
    (void)keyboard;
    if (fd < 0) return;
    if (!app || !app->settings_mode ||
        format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || size == 0 ||
        size >= 8192U || lseek(fd, 0, SEEK_SET) < 0) {
        close(fd);
        return;
    }
    char keymap[8192];
    size_t offset = 0;
    while (offset < size) {
        ssize_t amount = read(fd, keymap + offset, size - offset);
        if (amount < 0 && errno == EINTR) continue;
        if (amount <= 0) break;
        offset += (size_t)amount;
    }
    close(fd);
    if (offset != size) return;
    keymap[offset] = '\0';
    const char *layout_name = NULL;
    if (strstr(keymap, "English (US, Dvorak)")) {
        app->keyboard_layout = OS_DESKTOP_KEYBOARD_LAYOUT_DVORAK;
        layout_name = "US-Dvorak";
    } else if (strstr(keymap, "English (US)")) {
        app->keyboard_layout = OS_DESKTOP_KEYBOARD_LAYOUT_US;
        layout_name = "US";
    }
    if (layout_name) {
        ++app->keyboard_keymap_event_count;
        printf("Settings Wayland XKB keymap received: %s PASS (event=%u)\n",
               layout_name, app->keyboard_keymap_event_count);
        fflush(stdout);
    }
}

static void keyboard_enter(void *data, struct wl_keyboard *keyboard,
                           uint32_t serial, struct wl_surface *surface,
                           struct wl_array *keys) {
    welcome_app_t *app = data;
    (void)keyboard;
    (void)serial;
    (void)surface;
    (void)keys;
    if (app->file_manager_mode) {
        puts("File Manager: keyboard focus entered");
        fflush(stdout);
    }
    if (app->settings_mode) {
        puts("Settings keyboard focus entered");
        fflush(stdout);
    }
    if (app->notification_center_mode) {
        puts("Notification Center: keyboard focus entered");
        fflush(stdout);
    }
    if (app->dock_focus_test) {
        uint32_t enter_count = ++app->dock_focus_enter_count;
        printf("Wayland task switcher client focus enter: role=%s count=%u\n",
               app->dock_secondary ? "secondary" : "primary", enter_count);
        fflush(stdout);
        if (app->dock_secondary) {
            puts("Wayland Dock secondary keyboard focus PASS");
        } else if (++app->dock_primary_focus_enters == 1U) {
            puts("Wayland Dock primary keyboard focus PASS");
        } else if (app->dock_primary_focus_enters >= 2U &&
                   welcome_session_refresh(app, 0) == 0 &&
                   app->desktop_window_count == 1U) {
            puts("Wayland Alt+F4 close and focus restore PASS");
        }
        fflush(stdout);
    }
}

static void keyboard_leave(void *data, struct wl_keyboard *keyboard,
                           uint32_t serial, struct wl_surface *surface) {
    welcome_app_t *app = data;
    (void)keyboard;
    (void)serial;
    (void)surface;
    app->shift_down = 0;
    app->keyboard_layout_toggle_pending = 0;
    if (app->settings_mode) {
        puts("Settings keyboard focus left");
        fflush(stdout);
    }
}

static int welcome_settings_keyboard_action(welcome_app_t *app,
                                           uint32_t key) {
    if (!app || !app->settings_mode) return 0;
    if (app->settings_menu_open) {
        if (key == 1U) welcome_settings_menu_close(app);
        return 1;
    }
    if (key == 1U) {
        welcome_settings_go_back(app);
        return 1;
    }
    if (key == 15U) {
        if (app->settings_category_directory) {
            welcome_settings_category_move(
                app, app->shift_down ? -1 : 1);
        } else if (app->settings_category_controls) {
            app->settings_category_controls = 0;
        } else {
            app->settings_category_directory = 1;
        }
        return 1;
    }
    if (app->settings_category_directory) {
        if (key == 103U || key == 105U) {
            welcome_settings_category_move(app, -1);
            return 1;
        }
        if (key == 108U || key == 106U) {
            welcome_settings_category_move(app, 1);
            return 1;
        }
        if (key == 104U) {
            welcome_settings_category_page_move(app, -1);
            return 1;
        }
        if (key == 109U) {
            welcome_settings_category_page_move(app, 1);
            return 1;
        }
        if (key == 102U) {
            app->settings_selected_category = 0;
            return 1;
        }
        if (key == 107U) {
            app->settings_selected_category = SETTINGS_CATEGORY_COUNT - 1U;
            return 1;
        }
        if (key == 28U) {
            welcome_settings_category_open(app);
            return 1;
        }
        return key == 19U;
    }
    if (!app->settings_category_controls) {
        if (key == 28U &&
            app->settings_page != SETTINGS_PAGE_UNIMPLEMENTED)
            welcome_settings_open_controls(app);
        return key == 19U || key == 28U;
    }
    if (key == 19U) {
        welcome_settings_page_refresh(app);
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "SETTINGS REFRESHED");
        printf("Settings keyboard: refreshed category %u\n",
               app->settings_selected_category + 1U);
        return 1;
    }
    if (app->settings_page == SETTINGS_PAGE_DEFAULT_APPS) {
        if (key == 103U || key == 108U)
            welcome_handler_control(app, key == 103U ? 4U : 5U);
        else if (key == 105U || key == 106U)
            welcome_handler_control(app, key == 105U ? 0U : 1U);
        else if (key == 28U) welcome_handler_control(app, 2U);
        else if (key == 32U) welcome_handler_control(app, 3U);
        else return 0;
        return 1;
    }
    if (app->settings_page == SETTINGS_PAGE_SHORTCUTS) {
        if (key == 103U || key == 108U)
            welcome_shortcut_control(app, key == 103U ? 0 : 1);
        else if (key == 105U || key == 106U)
            welcome_shortcut_control(app, key == 105U ? 2 : 3);
        else if (key >= 2U && key <= 5U)
            welcome_shortcut_control(app, 4U + key - 2U);
        else if (key == 28U) welcome_shortcut_control(app, 8);
        else if (key == 32U) welcome_shortcut_control(app, 9);
        else if (key == 44U) welcome_shortcut_control(app, 10);
        else return 0;
        return 1;
    }
    if (app->settings_page == SETTINGS_PAGE_SIDELOAD) {
        if (key == 28U || key == 57U) {
            welcome_settings_sideload_install_action(app);
            return 1;
        }
        if (key == 105U || key == 106U) {
            app->sideload_confirm_pending = 0;
            app->installed_remove_pending = 0;
            if (app->installed_app_count) {
                uint32_t count = app->installed_app_count;
                app->installed_selected = key == 105U
                    ? (app->installed_selected + count - 1U) % count
                    : (app->installed_selected + 1U) % count;
                snprintf(app->desktop_status, sizeof(app->desktop_status),
                         "INSTALLED APP SELECTED");
            }
            return 1;
        }
        if (key == 38U) {
            (void)welcome_settings_sideload_launch(app);
            return 1;
        }
        if (key == 111U) {
            welcome_settings_sideload_remove_action(app);
            return 1;
        }
        return 0;
    }
    if (app->settings_page == SETTINGS_PAGE_APPS && key == 46U) {
        (void)welcome_settings_clear_clipboard(app);
        puts("Settings keyboard: cleared regular and primary clipboard");
        fflush(stdout);
        return 1;
    }
    if (app->settings_page == SETTINGS_PAGE_APPS && key == 20U) {
        app->control_test_requested = 1;
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "CLIPBOARD TEST QUEUED");
        return 1;
    }
    if (app->settings_page == SETTINGS_PAGE_AUDIO) {
        if (key == 105U || key == 106U) {
            (void)welcome_audio_volume_adjust(app,
                                               key == 105U ? -1 : 1);
            return 1;
        }
        if (key == 28U || key == 57U) {
            (void)welcome_audio_test_output(app);
            return 1;
        }
        return 0;
    }
    if (app->settings_page == SETTINGS_PAGE_DISPLAY) {
        if (key == 105U || key == 106U) {
            (void)welcome_display_mode_select(app,
                                               key == 105U ? -1 : 1);
            return 1;
        }
        if (key == 28U || key == 57U) {
            (void)welcome_display_mode_apply(app);
            return 1;
        }
        return 0;
    }
    if (app->settings_page == SETTINGS_PAGE_WALLPAPER) {
        if (key == 105U || key == 106U) {
            (void)welcome_wallpaper_advance(app, key == 105U ? -1 : 1);
            return 1;
        }
        return 0;
    }
    if (app->settings_page == SETTINGS_PAGE_COLOR && (key == 105U || key == 106U)) {
        welcome_accent_step(app, key == 105U ? -1 : 1);
        return 1;
    }
    if (app->settings_page == SETTINGS_PAGE_THEME && (key == 105U || key == 106U)) {
        welcome_dwm_theme_step(app, key == 105U ? -1 : 1);
        return 1;
    }
    if (app->settings_page == SETTINGS_PAGE_SESSION_PASSWORD &&
        (key == 28U || key == 57U)) {
        if (app->session_lock_known &&
            (app->session_lock_state == OS_DESKTOP_SESSION_LOCK_PERSISTENT ||
             app->session_lock_state == OS_DESKTOP_SESSION_LOCK_TEMPORARY))
            (void)welcome_session_password_request(app, 1);
        else (void)welcome_session_password_request(app, 0);
        return 1;
    }
    if (app->settings_page == SETTINGS_PAGE_WINDOW_BEHAVIOR) {
        if (key == 105U || key == 106U || key == 32U) {
            welcome_window_snap_step(app, key == 105U ? -1 : key == 106U ? 1 : 0);
            return 1;
        }
        return 0;
    }
    if (app->settings_page == SETTINGS_PAGE_DOCK && key == 30U) {
        (void)welcome_dock_auto_hide_toggle(app);
        return 1;
    }
    if (app->settings_page == SETTINGS_PAGE_DOCK &&
        (key == 28U || key == 57U)) {
        if (app->dock_visibility_known)
            (void)welcome_dock_visibility_toggle(app);
        else
            (void)welcome_dock_visibility_request(
                app, OS_DESKTOP_OP_GET_DOCK_VISIBILITY, 0);
        return 1;
    }
    if (app->settings_page == SETTINGS_PAGE_DATE_TIME &&
        (key == 28U || key == 57U)) {
        (void)welcome_time_format_toggle(app);
        return 1;
    }
    if (app->settings_page == 2U) {
        if (key == 38U) {
            app->keyboard_layout_toggle_pending = 1;
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "LAYOUT AFTER RELEASE");
            puts("Settings keyboard: layout change queued until key release");
            fflush(stdout);
            return 1;
        }
        if (key == 25U) {
            (void)welcome_keyboard_repeat_advance(app);
            puts("Settings keyboard: changed system key-repeat profile");
            fflush(stdout);
            return 1;
        }
        if (key == 50U) {
            (void)welcome_pointer_speed_advance(app);
            puts("Settings keyboard: changed system pointer speed");
            fflush(stdout);
            return 1;
        }
        if (key == 46U) {
            (void)welcome_cursor_size_advance(app);
            puts("Settings keyboard: changed system cursor size");
            fflush(stdout);
            return 1;
        }
        if (key == 31U) {
            (void)welcome_pointer_scroll_advance(app);
            puts("Settings keyboard: changed system scroll speed");
            fflush(stdout);
            return 1;
        }
        if (key == 48U) {
            (void)welcome_pointer_primary_toggle(app);
            puts("Settings keyboard: changed primary pointer button");
            fflush(stdout);
            return 1;
        }
        if (key == 32U) {
            (void)welcome_pointer_double_click_advance(app);
            puts("Settings keyboard: changed double-click time");
            fflush(stdout);
            return 1;
        }
        if (key == 20U) {
            (void)welcome_pointer_style_advance(app);
            puts("Settings keyboard: changed pointer style");
            fflush(stdout);
            return 1;
        }
        if (key == 30U) {
            (void)welcome_pointer_acceleration_toggle(app);
            puts("Settings keyboard: toggled pointer acceleration");
            fflush(stdout);
            return 1;
        }
        if (key == 103U || key == 108U) {
            if (app->desktop_target_count) {
                if (key == 103U) {
                    app->desktop_selection_index =
                        (app->desktop_selection_index +
                         app->desktop_target_count - 1U) %
                        app->desktop_target_count;
                } else {
                    app->desktop_selection_index =
                        (app->desktop_selection_index + 1U) %
                        app->desktop_target_count;
                }
                (void)welcome_session_refresh(app, 0);
                snprintf(app->desktop_status, sizeof(app->desktop_status),
                         "WINDOW SELECTED");
            } else {
                snprintf(app->desktop_status, sizeof(app->desktop_status),
                         "NO WINDOW AVAILABLE");
            }
            printf("Settings keyboard: window selection moved %s\n",
                   key == 103U ? "previous" : "next");
            return 1;
        }
        if (key == 105U || key == 106U) {
            (void)welcome_workspace_request(
                app, OS_DESKTOP_OP_SWITCH_WORKSPACE,
                key == 105U ? -1 : 1, 0);
            printf("Settings keyboard: switched workspace %s\n",
                   key == 105U ? "previous" : "next");
            return 1;
        }
        if (key == 28U) {
            if (app->desktop_target_window) {
                (void)welcome_workspace_request(
                    app, OS_DESKTOP_OP_MOVE_WINDOW_TO_NEXT_WORKSPACE, 0,
                    app->desktop_target_window);
            } else {
                snprintf(app->desktop_status, sizeof(app->desktop_status),
                         "NO WINDOW SELECTED");
            }
            puts("Settings keyboard: move selected window to next workspace");
            fflush(stdout);
            return 1;
        }
    } else if (app->settings_page == 1U && key == 34U) {
        if (app->selected_app_index < app->settings_app_count) {
            uint32_t declared = app->settings_app_network_declared[
                app->selected_app_index];
            uint32_t permission =
                (declared & OS_APP_CAPABILITY_NETWORK_CONNECT)
                    ? OS_APP_CAPABILITY_NETWORK_CONNECT
                    : (declared & OS_APP_CAPABILITY_NETWORK_LISTEN)
                        ? OS_APP_CAPABILITY_NETWORK_LISTEN
                        : (declared & OS_APP_CAPABILITY_PRINTER_SUBMIT)
                            ? OS_APP_CAPABILITY_PRINTER_SUBMIT : 0U;
            if (!permission &&
                (declared & OS_APP_CAPABILITY_NOTIFICATION_SEND))
                permission = OS_APP_CAPABILITY_NOTIFICATION_SEND;
            if (permission)
                (void)welcome_settings_permission_toggle(app, permission);
            else
                snprintf(app->desktop_status, sizeof(app->desktop_status),
                         "APP HAS NO USER-MANAGED REQUEST");
        }
        return 1;
    } else if (app->settings_page == 1U &&
               (key == 105U || key == 106U)) {
        if (app->settings_app_count) {
            uint32_t count = app->settings_app_count;
            app->selected_app_index = key == 105U
                ? (app->selected_app_index + count - 1U) % count
                : (app->selected_app_index + 1U) % count;
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "APP SELECTED");
        }
        return 1;
    } else if (app->settings_page == 0U &&
               (key == 105U || key == 106U)) {
        if (app->driver_count) {
            app->driver_selected = key == 105U
                ? (app->driver_selected + app->driver_count - 1U) %
                    app->driver_count
                : (app->driver_selected + 1U) % app->driver_count;
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "DRIVER SELECTED");
        }
        return 1;
    }
    return key == 28U;
}

static void welcome_file_manager_location_key(welcome_app_t *app, uint32_t key) {
    char *edit = app->file_location_edit;
    size_t length = strlen(edit), cursor = app->file_location_cursor;
    if (key == 1U) {
        app->file_location_editing = 0;
        app->desktop_status[0] = '\0';
        return;
    }
    if (key == 28U) {
        char path[FILE_MANAGER_PATH_LIMIT];
        if (!os_file_location_normalize(edit, path, sizeof(path))) {
            snprintf(app->desktop_status, sizeof(app->desktop_status), "ENTER A /DATA OR /EXT PATH");
            puts("File Manager: location invalid");
            fflush(stdout);
        } else if (welcome_file_manager_navigate(app, path, 0)) {
            app->file_location_editing = 0;
        }
        return;
    }
    if (app->control_down && (key == 30U || key == 38U)) {
        app->file_location_select_all = 1;
        return;
    }
    if (key == 102U || key == 107U || key == 105U || key == 106U) {
        if (key == 102U) cursor = 0;
        else if (key == 107U) cursor = length;
        else if (key == 105U) cursor = app->file_location_select_all ? 0 : cursor ? cursor - 1U : 0;
        else if (key == 106U) cursor = app->file_location_select_all ? length : cursor < length ? cursor + 1U : length;
        app->file_location_select_all = 0;
        app->file_location_cursor = cursor;
        return;
    }
    if (key == 14U || key == 111U) {
        if (app->file_location_select_all) { edit[0] = '\0'; cursor = 0; }
        else if (key == 14U && cursor) {
            memmove(edit + cursor - 1U, edit + cursor, length - cursor + 1U);
            --cursor;
        } else if (key == 111U && cursor < length) {
            memmove(edit + cursor, edit + cursor + 1U, length - cursor);
        }
        app->file_location_select_all = 0;
        app->file_location_cursor = cursor;
        return;
    }
    if (app->control_down || app->alt_down) return;
    char ch = welcome_key_character(key, app->shift_down, app->caps_locked);
    if (ch < 32 || ch == '\\' || ch == 127) return;
    if (app->file_location_select_all) { edit[0] = '\0'; length = cursor = 0; }
    app->file_location_select_all = 0;
    if (length + 1U >= sizeof(app->file_location_edit)) return;
    memmove(edit + cursor + 1U, edit + cursor, length - cursor + 1U);
    edit[cursor++] = ch;
    app->file_location_cursor = cursor;
}

static void welcome_file_manager_search_key(welcome_app_t *app, uint32_t key) {
    char *edit = app->file_search_edit;
    size_t length = strlen(edit), cursor = app->file_search_cursor;
    if (key == 1U) {
        app->file_search_editing = 0;
        app->desktop_status[0] = '\0';
        return;
    }
    if (key == 28U) {
        snprintf(app->file_search_query, sizeof(app->file_search_query), "%s",
                 edit);
        app->file_search_editing = 0;
        app->file_search_select_all = 0;
        app->file_search_cursor = 0;
        (void)welcome_file_manager_refresh(app);
        printf("File Manager: search query=%s path=%s matches=%u\n",
               app->file_search_query, app->file_manager_path,
               app->file_manager_entry_count);
        fflush(stdout);
        return;
    }
    if (app->control_down && key == 30U) {
        app->file_search_select_all = 1;
        return;
    }
    if (key == 102U || key == 107U || key == 105U || key == 106U) {
        if (key == 102U) cursor = 0;
        else if (key == 107U) cursor = length;
        else if (key == 105U) cursor = app->file_search_select_all ? 0 :
            cursor ? cursor - 1U : 0;
        else cursor = app->file_search_select_all ? length :
            cursor < length ? cursor + 1U : length;
        app->file_search_select_all = 0;
        app->file_search_cursor = cursor;
        return;
    }
    if (key == 14U || key == 111U) {
        if (app->file_search_select_all) { edit[0] = '\0'; cursor = 0; }
        else if (key == 14U && cursor) {
            memmove(edit + cursor - 1U, edit + cursor, length - cursor + 1U);
            --cursor;
        } else if (key == 111U && cursor < length) {
            memmove(edit + cursor, edit + cursor + 1U, length - cursor);
        }
        app->file_search_select_all = 0;
        app->file_search_cursor = cursor;
        return;
    }
    if (app->control_down || app->alt_down) return;
    char ch = welcome_key_character(key, app->shift_down, app->caps_locked);
    if (ch < 32 || ch == 127) return;
    if (app->file_search_select_all) { edit[0] = '\0'; length = cursor = 0; }
    app->file_search_select_all = 0;
    if (length + 1U >= sizeof(app->file_search_edit)) return;
    memmove(edit + cursor + 1U, edit + cursor, length - cursor + 1U);
    edit[cursor++] = ch;
    app->file_search_cursor = cursor;
}

static void keyboard_key(void *data, struct wl_keyboard *keyboard,
                         uint32_t serial, uint32_t time, uint32_t key,
                         uint32_t key_state) {
    welcome_app_t *app = data;
    if (app->file_manager_mode && key_state == WL_KEYBOARD_KEY_STATE_PRESSED)
        app->file_clipboard_input_serial = serial;
    (void)keyboard;
    (void)time;
    if (app && app->settings_mode && key == 38U &&
        key_state == WL_KEYBOARD_KEY_STATE_RELEASED &&
        app->keyboard_layout_toggle_pending) {
        app->keyboard_layout_toggle_pending = 0;
        uint32_t next_layout = (app->keyboard_layout + 1U) %
            OS_DESKTOP_KEYBOARD_LAYOUT_COUNT;
        int rc = welcome_keyboard_layout_request(
            app, OS_DESKTOP_OP_SET_KEYBOARD_LAYOUT, next_layout);
        printf("Settings keyboard: layout switch after key release %s\n",
               rc == 0 ? "PASS" : "FAILED");
        fflush(stdout);
        welcome_present(app);
        return;
    }
    if (key_state != WL_KEYBOARD_KEY_STATE_PRESSED) return;
    if (app->file_manager_mode && app->file_location_editing) {
        welcome_file_manager_location_key(app, key);
        welcome_present(app);
        return;
    }
    if (app->file_manager_mode && app->file_search_editing) {
        welcome_file_manager_search_key(app, key);
        welcome_present(app);
        return;
    }
    if (app->image_viewer_mode) {
        if (key == 13U || key == 78U) welcome_image_viewer_zoom(app, 1);
        else if (key == 12U || key == 74U) welcome_image_viewer_zoom(app, -1);
        else if (key == 11U) welcome_image_viewer_zoom(app, 0);
        else if (key == 105U) welcome_image_viewer_pan(app, 1, 0);
        else if (key == 106U) welcome_image_viewer_pan(app, -1, 0);
        else if (key == 103U) welcome_image_viewer_pan(app, 0, 1);
        else if (key == 108U) welcome_image_viewer_pan(app, 0, -1);
        else return;
        welcome_present(app);
        return;
    }
    if (app->clipboard_provider_mode) {
        if (key == 49U) {
            (void)welcome_notification_post_sample(app);
            welcome_present(app);
        } else if (welcome_clipboard_provider_publish(app, serial) != 0) {
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "CLIPBOARD SERVICE ERROR");
            welcome_present(app);
        }
        return;
    }
    if (app->notification_center_mode) {
        if (app->notification_record_count &&
            (key == 103U || key == 108U)) {
            if (key == 103U)
                app->notification_selected = app->notification_selected
                    ? app->notification_selected - 1U
                    : app->notification_record_count - 1U;
            else
                app->notification_selected =
                    (app->notification_selected + 1U) %
                    app->notification_record_count;
        } else if (key == 111U && app->notification_record_count &&
                   app->notification_selected <
                       app->notification_record_count) {
            (void)welcome_notification_center_action(
                app, OS_DESKTOP_OP_DISMISS_NOTIFICATION,
                app->notification_records[app->notification_selected].id);
        } else if (key == 46U) {
            int result = welcome_notification_center_action(
                app, OS_DESKTOP_OP_CLEAR_NOTIFICATION_HISTORY, 0);
            printf("Notification Center: clear %s\n", result == 0 ? "PASS" : "FAILED");
            fflush(stdout);
        } else if (key == 63U) {
            (void)welcome_notification_center_refresh(app);
        } else if (key == 28U && app->notification_record_count &&
                   app->notification_selected <
                       app->notification_record_count) {
            (void)welcome_notification_center_action(
                app, OS_DESKTOP_OP_DISMISS_NOTIFICATION,
                app->notification_records[app->notification_selected].id);
        }
        welcome_present(app);
        return;
    }
    if (app->task_manager_mode) {
        if (app->task_record_count && (key == 103U || key == 108U)) {
            uint32_t next = app->task_selected;
            if (key == 103U)
                next = next ? next - 1U : app->task_record_count - 1U;
            else
                next = (next + 1U) % app->task_record_count;
            welcome_task_manager_select(app, next);
        } else if (key == 28U) {
            (void)welcome_task_manager_activate(app);
        } else if (key == 111U) {
            (void)welcome_task_manager_force_quit(app);
        } else if (key == 63U) {
            (void)welcome_task_manager_refresh(app);
        }
        welcome_present(app);
        return;
    }
    if (app->terminal_mode) {
        if (!app->typed_length && key == 103U) {
            uint32_t max_scroll = app->terminal_line_count >
                    TERMINAL_VISIBLE_LINES
                ? app->terminal_line_count - TERMINAL_VISIBLE_LINES : 0U;
            if (app->terminal_scroll_offset < max_scroll)
                ++app->terminal_scroll_offset;
        } else if (!app->typed_length && key == 108U) {
            if (app->terminal_scroll_offset)
                --app->terminal_scroll_offset;
        } else if (key == 1U) {
            app->typed_length = 0;
            app->typed[0] = '\0';
        } else if (key == 14U) {
            if (app->typed_length)
                app->typed[--app->typed_length] = '\0';
        } else if (key == 28U) {
            welcome_terminal_execute(app);
        } else {
            char ch = welcome_key_character(key, app->shift_down,
                                            app->caps_locked);
            if (ch && app->typed_length + 1U < sizeof(app->typed)) {
                app->typed[app->typed_length++] = ch;
                app->typed[app->typed_length] = '\0';
            }
        }
        welcome_present(app);
        return;
    }
    if (app->file_manager_mode) {
        if (app->archive_job.create &&
            __atomic_load_n(&app->archive_job.state, __ATOMIC_ACQUIRE)) {
            if (key == 1U)
                __atomic_store_n(&app->archive_job.cancel_requested, 1, __ATOMIC_RELEASE);
            welcome_present(app);
            return;
        }
        if (key == 1U && __atomic_load_n(&app->transfer_job.state,
                                         __ATOMIC_ACQUIRE)) {
            __atomic_store_n(&app->transfer_job.cancel_requested, 1,
                             __ATOMIC_RELEASE);
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "CANCELLING TRANSFER...");
            welcome_present(app);
            return;
        }
        if (!app->archive_mode && app->file_manager_action) {
            if (key == 1U) {
                welcome_file_manager_close_action(app);
            } else if (app->file_manager_action == FILE_ACTION_MENU) {
                uint32_t rows = welcome_file_manager_menu_row_count(app);
                if (key >= 2U && key <= 10U) {
                    uint32_t row = key - 2U;
                    if (row < rows &&
                        welcome_file_manager_menu_row_enabled(app, row)) {
                        uint16_t action =
                            welcome_file_manager_menu_action_at(app, row);
                        if (action != OS_MENU_ACTION_NONE)
                            welcome_file_manager_menu_dispatch(app, action);
                    }
                } else if (key == 25U &&
                           welcome_file_manager_menu_has_action(
                               app, OS_MENU_ACTION_PROPERTIES)) {
                    welcome_file_manager_menu_dispatch(app,
                                                       OS_MENU_ACTION_PROPERTIES);
                } else if (app->file_manager_modern_ui) {
                    uint16_t action = OS_MENU_ACTION_NONE;
                    if (key == 24U) action = OS_MENU_ACTION_OPEN;
                    else if (key == 17U) action = OS_MENU_ACTION_OPEN_WITH_DEFAULT;
                    else if (key == 19U) action = OS_MENU_ACTION_REFRESH;
                    else if (key == 31U) action = OS_MENU_ACTION_SORT;
                    else if (key == 47U) action = OS_MENU_ACTION_VIEW_TOGGLE;
                    if (action != OS_MENU_ACTION_NONE &&
                        welcome_file_manager_menu_has_action(app, action))
                        welcome_file_manager_menu_dispatch(app, action);
                }
            } else if (app->file_manager_action == FILE_ACTION_PROPERTIES) {
                if (key == 28U) welcome_file_manager_close_action(app);
            } else if (key == 28U) {
                welcome_file_manager_commit_action(app);
            } else if (key == 14U && app->file_manager_edit_length) {
                app->file_manager_edit[--app->file_manager_edit_length] = '\0';
            } else if (app->file_manager_action != FILE_ACTION_DELETE &&
                       app->file_manager_action != FILE_ACTION_RESTORE &&
                       app->file_manager_action != FILE_ACTION_PROPERTIES) {
                char ch = welcome_key_character(key, app->shift_down, app->caps_locked);
                if (ch && ch != '/' && ch != '\\' &&
                    app->file_manager_edit_length + 1U < sizeof(app->file_manager_edit)) {
                    app->file_manager_edit[app->file_manager_edit_length++] = ch;
                    app->file_manager_edit[app->file_manager_edit_length] = '\0';
                }
            }
            welcome_present(app);
            return;
        }
        if (!app->archive_mode && !app->file_manager_preview) {
            if (app->file_manager_modern_ui &&
                welcome_file_manager_modern_key(app, key)) {
                welcome_present(app);
                return;
            }
            if (app->control_down && app->shift_down && key == 31U) {
                welcome_file_manager_toggle_sort(app);
            } else if (app->control_down && key == 35U) {
                welcome_file_manager_toggle_hidden(app);
            } else if (app->control_down && key == 33U) {
                welcome_file_manager_search_begin(app);
            } else if ((app->control_down && key == 38U) || (app->alt_down && key == 32U)) {
                welcome_file_manager_location_begin(app);
            } else if (app->control_down && key == 30U) {
                os_file_selection_all(&app->file_selection, app->file_manager_entry_count);
                app->file_manager_page = 0;
                printf("File Manager: selected all %u\n", app->file_manager_entry_count);
                fflush(stdout);
            } else if (app->control_down && (key == 2U || key == 3U) &&
                app->width >= 480U && app->height >= 270U) {
                welcome_file_manager_set_view(app, key == 3U);
            } else if (app->control_down && (key == 46U || key == 45U || key == 47U)) {
                welcome_file_manager_begin_action(app, key == 46U ? FILE_ACTION_COPY :
                    key == 45U ? FILE_ACTION_CUT : FILE_ACTION_PASTE);
            } else if (app->alt_down && key == 102U) {
                (void)welcome_file_manager_navigate(app,
                    welcome_file_manager_place_path(app, 0U), 0);
            } else if (app->alt_down && (key == 105U || key == 106U)) {
                welcome_file_manager_history_move(app, key == 105U ? -1 : 1);
            } else if ((key == 102U || key == 107U) && app->file_manager_entry_count) {
                welcome_file_manager_select(app, key == 102U ? 0U :
                    app->file_manager_entry_count - 1U, 0, app->shift_down);
                app->file_manager_page = (uint32_t)app->file_selection.focus /
                    welcome_file_manager_page_size(app);
                welcome_file_manager_report_selection(app);
            } else if ((key == 103U || key == 108U ||
                        (welcome_file_manager_grid(app) && (key == 105U || key == 106U))) &&
                       app->file_manager_entry_count) {
                int32_t selected = app->file_selection.focus;
                if (selected < 0) selected = (key == 103U || key == 105U)
                    ? (int32_t)app->file_manager_entry_count - 1 : 0;
                else {
                    int32_t step = welcome_file_manager_grid(app) && (key == 103U || key == 108U)
                        ? (int32_t)welcome_file_manager_grid_columns(app) : 1;
                    if (key == 103U || key == 105U) step = -step;
                    int32_t next = selected + step;
                    if (next >= 0 && (uint32_t)next < app->file_manager_entry_count)
                        selected = next;
                }
                welcome_file_manager_select(app, (uint32_t)selected, 0, app->shift_down);
                app->file_manager_page = (uint32_t)selected / welcome_file_manager_page_size(app);
                welcome_file_manager_report_selection(app);
            } else if (key == 28U && welcome_file_manager_selected_valid(app)) {
                welcome_file_manager_open(app, (uint32_t)app->file_selection.focus);
            } else if (key == 60U) {
                welcome_file_manager_begin_action(app, FILE_ACTION_RENAME);
            } else if (key == 111U) {
                welcome_file_manager_begin_action(app, FILE_ACTION_DELETE);
            } else if (key == 50U) {
                welcome_file_manager_begin_action(app, FILE_ACTION_MENU);
            } else return;
            welcome_present(app);
            return;
        }
        if (app->archive_mode) {
            if (__atomic_load_n(&app->archive_job.state, __ATOMIC_ACQUIRE)) {
                if (key == 1U)
                    __atomic_store_n(&app->archive_job.cancel_requested, 1, __ATOMIC_RELEASE);
            } else if (app->archive_extract_confirm) {
                if (key == 1U) app->archive_extract_confirm = 0;
                else if (key == 28U) welcome_file_manager_extract_zip(app);
            } else if (key == 1U) welcome_file_manager_close_zip(app);
            else if (key == 18U) app->archive_extract_confirm = 1;
            welcome_present(app);
        } else if (app->file_manager_preview && key == 1U) {
            welcome_file_manager_close_preview(app);
            welcome_present(app);
        } else if (app->file_manager_preview && key == 24U &&
                   welcome_file_manager_is_bmp_path(app->file_manager_preview_path)) {
            (void)welcome_file_manager_open_with_default(app);
            welcome_present(app);
        } else if (app->file_manager_preview && key == 28U) {
            if (welcome_file_manager_is_bmp_path(
                    app->file_manager_preview_path))
                (void)welcome_file_manager_set_wallpaper(app);
            else
                (void)welcome_file_manager_open_with_default(app);
            welcome_present(app);
        }
        return;
    }
    if (app->settings_mode) {
        if (app->settings_modern_ui) {
            if (welcome_settings_modern_key(app, key))
                welcome_present(app);
            return;
        }
        if (welcome_settings_keyboard_action(app, key))
            welcome_present(app);
        return;
    }
    if (key == 1U) {
        app->typed_length = 0;
        app->typed[0] = '\0';
    } else if (key == 14U) {
        if (app->typed_length) app->typed[--app->typed_length] = '\0';
    } else if (key == 28U) {
        if (app->typed_length + 1U < sizeof(app->typed)) {
            app->typed[app->typed_length++] = '\n';
            app->typed[app->typed_length] = '\0';
        }
    } else {
        char ch = welcome_key_character(key, app->shift_down,
                                        app->caps_locked);
        if (ch && app->typed_length + 1U < sizeof(app->typed)) {
            app->typed[app->typed_length++] = ch;
            app->typed[app->typed_length] = '\0';
        }
    }
    welcome_present(app);
}

static void keyboard_modifiers(void *data, struct wl_keyboard *keyboard,
                               uint32_t serial, uint32_t depressed,
                               uint32_t latched, uint32_t locked,
                               uint32_t group) {
    welcome_app_t *app = data;
    (void)keyboard;
    (void)serial;
    (void)latched;
    (void)group;
    app->shift_down = (depressed & 1U) != 0;
    app->control_down = (depressed & 4U) != 0;
    app->alt_down = (depressed & 8U) != 0;
    app->caps_locked = (locked & 2U) != 0;
}

static void keyboard_repeat_info(void *data, struct wl_keyboard *keyboard,
                                 int32_t rate, int32_t delay) {
    (void)data;
    (void)keyboard;
    (void)rate;
    (void)delay;
}

static const struct wl_keyboard_listener keyboard_listener = {
    .keymap = keyboard_keymap,
    .enter = keyboard_enter,
    .leave = keyboard_leave,
    .key = keyboard_key,
    .modifiers = keyboard_modifiers,
    .repeat_info = keyboard_repeat_info,
};

static void seat_capabilities(void *data, struct wl_seat *seat,
                              uint32_t capabilities) {
    welcome_app_t *app = data;
    if ((capabilities & WL_SEAT_CAPABILITY_POINTER) && !app->pointer) {
        app->pointer = wl_seat_get_pointer(seat);
        if (!app->pointer ||
            wl_pointer_add_listener(app->pointer, &pointer_listener, app) != 0)
            app->close_requested = 1;
    } else if (!(capabilities & WL_SEAT_CAPABILITY_POINTER) && app->pointer) {
        wl_pointer_destroy(app->pointer);
        app->pointer = NULL;
    }
    if ((capabilities & WL_SEAT_CAPABILITY_KEYBOARD) && !app->keyboard) {
        app->keyboard = wl_seat_get_keyboard(seat);
        if (!app->keyboard || wl_keyboard_add_listener(
                app->keyboard, &keyboard_listener, app) != 0)
            app->close_requested = 1;
    } else if (!(capabilities & WL_SEAT_CAPABILITY_KEYBOARD) &&
               app->keyboard) {
        wl_keyboard_destroy(app->keyboard);
        app->keyboard = NULL;
    }
}

static const struct wl_seat_listener seat_listener = {
    .capabilities = seat_capabilities,
};

static void welcome_control_offer_mime(void *data,
        struct ext_data_control_offer_v1 *offer, const char *mime_type) {
    welcome_app_t *app = data;
    if (app && mime_type) ++app->control_mime_events;
    (void)offer;
}

static const struct ext_data_control_offer_v1_listener
    welcome_control_offer_listener = {
        .offer = welcome_control_offer_mime,
    };

static void welcome_control_offer_destroy(welcome_app_t *app,
        struct ext_data_control_offer_v1 *offer) {
    if (!app || !offer) return;
    if (app->control_pending_offer == offer)
        app->control_pending_offer = NULL;
    if (app->control_selection_offer == offer)
        app->control_selection_offer = NULL;
    if (app->control_primary_offer == offer)
        app->control_primary_offer = NULL;
    ext_data_control_offer_v1_destroy(offer);
}

static void welcome_control_data_offer(void *data,
        struct ext_data_control_device_v1 *device,
        struct ext_data_control_offer_v1 *offer) {
    welcome_app_t *app = data;
    if (!app || !offer || app->control_pending_offer ||
        ext_data_control_offer_v1_add_listener(
            offer, &welcome_control_offer_listener, app) != 0) {
        if (app) app->control_probe_failed = 1;
        if (offer) ext_data_control_offer_v1_destroy(offer);
        (void)device;
        return;
    }
    app->control_pending_offer = offer;
}

static void welcome_control_selection(void *data,
        struct ext_data_control_device_v1 *device,
        struct ext_data_control_offer_v1 *offer) {
    welcome_app_t *app = data;
    if (!app) return;
    ++app->control_selection_events;
    if (app->control_selection_offer != offer)
        welcome_control_offer_destroy(app, app->control_selection_offer);
    if (offer && app->control_pending_offer != offer)
        app->control_probe_failed = 1;
    app->control_selection_offer = offer;
    app->control_selection_available = offer != NULL;
    if (offer && !app->clipboard_external_verified &&
        !app->control_test_sources[0])
        app->clipboard_external_pending = 1;
    if (app->control_pending_offer == offer)
        app->control_pending_offer = NULL;
    welcome_present(app);
    (void)device;
}

static void welcome_control_primary_selection(void *data,
        struct ext_data_control_device_v1 *device,
        struct ext_data_control_offer_v1 *offer) {
    welcome_app_t *app = data;
    if (!app) return;
    ++app->control_primary_selection_events;
    if (app->control_primary_offer != offer)
        welcome_control_offer_destroy(app, app->control_primary_offer);
    if (offer && app->control_pending_offer != offer)
        app->control_probe_failed = 1;
    app->control_primary_offer = offer;
    app->control_primary_selection_available = offer != NULL;
    if (app->control_pending_offer == offer)
        app->control_pending_offer = NULL;
    welcome_present(app);
    (void)device;
}

static void welcome_control_finished(void *data,
        struct ext_data_control_device_v1 *device) {
    welcome_app_t *app = data;
    if (app) app->control_probe_failed = 1;
    (void)device;
}

static const struct ext_data_control_device_v1_listener
    welcome_control_device_listener = {
        .data_offer = welcome_control_data_offer,
        .selection = welcome_control_selection,
        .finished = welcome_control_finished,
        .primary_selection = welcome_control_primary_selection,
    };

static const uint8_t welcome_control_test_payload[] =
    "OS Settings clipboard roundtrip";

static void welcome_control_test_source_send(void *data,
        struct ext_data_control_source_v1 *source, const char *mime_type,
        int32_t fd) {
    welcome_app_t *app = data;
    (void)source;
    if (!app) {
        if (fd >= 0) close(fd);
        return;
    }
    ++app->control_test_send_events;
    if (fd < 0 || !mime_type ||
        strcmp(mime_type, "text/plain;charset=utf-8") != 0) {
        printf("Settings clipboard diagnostic: source send has fd=%d MIME=%s\n",
               fd, mime_type ? mime_type : "(null)");
        app->control_test_send_failed = 1;
        if (fd >= 0) close(fd);
        return;
    }
    size_t offset = 0;
    size_t length = sizeof(welcome_control_test_payload) - 1U;
    while (offset < length) {
        ssize_t written = write(fd, welcome_control_test_payload + offset,
                                length - offset);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) {
            printf("Settings clipboard diagnostic: source write failed errno=%d fd=%d offset=%zu length=%zu\n",
                   errno, fd, offset, length);
            app->control_test_send_failed = 1;
            break;
        }
        offset += (size_t)written;
    }
    close(fd);
}

static void welcome_control_test_source_cancelled(void *data,
        struct ext_data_control_source_v1 *source) {
    (void)data;
    (void)source;
}

static const struct ext_data_control_source_v1_listener
    welcome_control_test_source_listener = {
        .send = welcome_control_test_source_send,
        .cancelled = welcome_control_test_source_cancelled,
    };

static int welcome_control_test_transfer(welcome_app_t *app,
                                         uint32_t source_index,
                                         int primary) {
    if (!app || source_index >= 2U || !app->control_manager ||
        !app->control_device)
        return -1;
    struct ext_data_control_source_v1 *source =
        ext_data_control_manager_v1_create_data_source(app->control_manager);
    if (!source) {
        puts("Settings clipboard diagnostic: data source creation failed");
        return -1;
    }
    app->control_test_sources[source_index] = source;
    if (ext_data_control_source_v1_add_listener(
            source, &welcome_control_test_source_listener, app) != 0) {
        puts("Settings clipboard diagnostic: source listener failed");
        return -1;
    }
    uint32_t mime_before = app->control_mime_events;
    ext_data_control_source_v1_offer(source, "text/plain;charset=utf-8");
    if (primary)
        ext_data_control_device_v1_set_primary_selection(
            app->control_device, source);
    else
        ext_data_control_device_v1_set_selection(app->control_device, source);
    if (wl_display_roundtrip(app->display) < 0 || app->control_probe_failed) {
        printf("Settings clipboard diagnostic: set %s roundtrip failed errno=%d probe=%d\n",
               primary ? "primary" : "regular", errno,
               app->control_probe_failed);
        return -1;
    }

    struct ext_data_control_offer_v1 *offer = primary
        ? app->control_primary_offer : app->control_selection_offer;
    int available = primary ? app->control_primary_selection_available
                            : app->control_selection_available;
    if (!available || !offer || app->control_pending_offer ||
        app->control_probe_failed || app->control_mime_events <= mime_before) {
        printf("Settings clipboard diagnostic: %s offer state available=%d offer=%p pending=%p mime=%u probe=%d\n",
               primary ? "primary" : "regular", available, (void *)offer,
               (void *)app->control_pending_offer, app->control_mime_events,
               app->control_probe_failed);
        return -1;
    }

    int fd = memfd_create("os-settings-clipboard-test", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, 0) != 0) {
        if (fd >= 0) close(fd);
        printf("Settings clipboard diagnostic: memfd setup failed errno=%d\n",
               errno);
        return -1;
    }
    uint32_t sends_before = app->control_test_send_events;
    app->control_test_send_failed = 0;
    int transfer_fd = fcntl(fd, F_DUPFD_CLOEXEC, 3);
    if (transfer_fd < 0) {
        close(fd);
        printf("Settings clipboard diagnostic: transfer FD duplicate failed errno=%d\n",
               errno);
        return -1;
    }
    ext_data_control_offer_v1_receive(offer, "text/plain;charset=utf-8",
                                      transfer_fd);
    int roundtrip_result = wl_display_roundtrip(app->display);
    int roundtrip_errno = errno;
    close(transfer_fd);
    if (roundtrip_result < 0) {
        errno = roundtrip_errno;
        printf("Settings clipboard diagnostic: receive %s roundtrip failed errno=%d\n",
               primary ? "primary" : "regular", errno);
        close(fd);
        return -1;
    }
    struct stat status;
    int stat_rc = fstat(fd, &status);
    off_t size_after_send = stat_rc == 0 ? status.st_size : -1;
    off_t seek_after_send = lseek(fd, 0, SEEK_SET);
    int valid = !app->control_test_send_failed &&
        app->control_test_send_events == sends_before + 1U &&
        stat_rc == 0 &&
        size_after_send == (off_t)(sizeof(welcome_control_test_payload) - 1U) &&
        seek_after_send == 0;
    uint8_t received[sizeof(welcome_control_test_payload)];
    size_t offset = 0;
    while (valid && offset < sizeof(welcome_control_test_payload) - 1U) {
        ssize_t count = read(fd, received + offset,
                             sizeof(welcome_control_test_payload) - 1U - offset);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            printf("Settings clipboard diagnostic: read returned %lld errno=%d position=%lld size=%lld\n",
                   (long long)count, errno,
                   (long long)lseek(fd, 0, SEEK_CUR),
                   (long long)status.st_size);
            valid = 0;
            break;
        }
        offset += (size_t)count;
    }
    close(fd);
    if (offset != sizeof(welcome_control_test_payload) - 1U ||
        (offset == sizeof(welcome_control_test_payload) - 1U &&
         memcmp(received, welcome_control_test_payload,
                sizeof(welcome_control_test_payload) - 1U) != 0))
        valid = 0;
    if (!valid)
        printf("Settings clipboard diagnostic: %s payload bytes=%zu expected=%zu sends=%u/%u MIME=%u/%u callback_failed=%d errno=%d\n",
               primary ? "primary" : "regular", offset,
               sizeof(welcome_control_test_payload) - 1U,
               app->control_test_send_events - sends_before,
               app->control_test_send_events, app->control_mime_events,
               mime_before, app->control_test_send_failed, errno);
    if (!valid)
        printf("Settings clipboard diagnostic: stat_rc=%d size=%lld seek=%lld request_fd=%d\n",
               stat_rc, (long long)size_after_send,
               (long long)seek_after_send, transfer_fd);
    return valid ? 0 : -1;
}

static int welcome_settings_receive_external_clipboard(welcome_app_t *app) {
    if (!app || !app->settings_mode || !app->control_selection_available ||
        !app->control_selection_offer)
        return 1;

    const uint32_t max_receive_attempts = 3U;
    for (uint32_t receive_attempt = 0;
         receive_attempt < max_receive_attempts; ++receive_attempt) {
        struct ext_data_control_offer_v1 *offer =
            app->control_selection_offer;
        if (!app->control_selection_available || !offer) return 1;
        int fd = memfd_create("os-settings-external-clipboard", MFD_CLOEXEC);
        if (fd < 0 || ftruncate(fd, 0) != 0) {
            if (fd >= 0) close(fd);
            printf("Settings external clipboard: memfd setup failed errno=%d\n",
                   errno);
            return -1;
        }
        int transfer_fd = fcntl(fd, F_DUPFD_CLOEXEC, 3);
        if (transfer_fd < 0) {
            close(fd);
            printf("Settings external clipboard: FD duplicate failed errno=%d\n",
                   errno);
            return -1;
        }
        ext_data_control_offer_v1_receive(offer,
                                          "text/plain;charset=utf-8",
                                          transfer_fd);
        int roundtrip_result = wl_display_roundtrip(app->display);
        int roundtrip_errno = errno;
        close(transfer_fd);
        if (roundtrip_result < 0) {
            errno = roundtrip_errno;
            printf("Settings external clipboard: receive roundtrip failed errno=%d\n",
                   errno);
            close(fd);
            return -1;
        }

        struct stat status;
        int stat_rc = -1;
        const uint32_t clipboard_wait_attempts =
#if defined(__aarch64__)
            200U;
#else
            500U;
#endif
        for (uint32_t poll_attempt = 0;
             poll_attempt < clipboard_wait_attempts; ++poll_attempt) {
            stat_rc = fstat(fd, &status);
            if (stat_rc == 0 && status.st_size > 0) break;
            struct timespec pause = { .tv_sec = 0, .tv_nsec = 10000000L };
            while (nanosleep(&pause, &pause) != 0 && errno == EINTR) { }
        }
        off_t size = stat_rc == 0 ? status.st_size : -1;
        int valid = stat_rc == 0 &&
            size == (off_t)(sizeof(welcome_clipboard_example_payload) - 1U) &&
            lseek(fd, 0, SEEK_SET) == 0;
        uint8_t received[sizeof(welcome_clipboard_example_payload)] = {0};
        size_t offset = 0;
        while (valid && offset < sizeof(welcome_clipboard_example_payload) - 1U) {
            ssize_t count = read(fd, received + offset,
                sizeof(welcome_clipboard_example_payload) - 1U - offset);
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) {
                valid = 0;
                break;
            }
            offset += (size_t)count;
        }
        close(fd);
        if (valid && offset == sizeof(welcome_clipboard_example_payload) - 1U &&
            memcmp(received, welcome_clipboard_example_payload,
                   sizeof(welcome_clipboard_example_payload) - 1U) == 0) {
            app->clipboard_external_verified = 1;
            snprintf(app->desktop_status, sizeof(app->desktop_status),
                     "UNPRIVILEGED CLIPBOARD PASS");
            puts("Wayland ext_data_control_v1 Settings received ordinary clipboard data from an unprivileged Linux app PASS");
            fflush(stdout);
            return 0;
        }
        if (stat_rc == 0 && size > 0) {
            printf("Settings external clipboard: unrecognized payload bytes=%zu size=%lld; selection preserved\n",
                   offset, (long long)size);
            return 1;
        }
        if (receive_attempt + 1U < max_receive_attempts &&
            app->control_selection_available &&
            app->control_selection_offer) {
            printf("Settings external clipboard: no payload on receive attempt %u/%u; retrying current selection\n",
                   receive_attempt + 1U, max_receive_attempts);
            struct timespec retry_pause = {
                .tv_sec = 0, .tv_nsec = 50000000L,
            };
            while (nanosleep(&retry_pause, &retry_pause) != 0 &&
                   errno == EINTR) { }
            continue;
        }
        printf("Wayland ext_data_control_v1 unprivileged clipboard receive FAIL bytes=%zu errno=%d\n",
               offset, errno);
        fflush(stdout);
        return -1;
    }
    return -1;
}

static int welcome_settings_clipboard_roundtrip_test(welcome_app_t *app) {
    if (!app || !app->settings_mode || !app->control_device) return -1;
    if (app->control_selection_available ||
        app->control_primary_selection_available) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "TEST BLOCKED: CLIPBOARD NOT EMPTY");
        puts("Wayland ext_data_control_v1 Settings roundtrip SKIP (existing selection preserved)");
        fflush(stdout);
        return -1;
    }

    app->control_probe_failed = 0;
    int result = welcome_control_test_transfer(app, 0U, 0);
    if (result == 0) result = welcome_control_test_transfer(app, 1U, 1);
    int clear_result = welcome_settings_clear_clipboard(app);
    if (clear_result == 0) {
        for (size_t i = 0; i < 2U; ++i) {
            if (app->control_test_sources[i])
                ext_data_control_source_v1_destroy(
                    app->control_test_sources[i]);
            app->control_test_sources[i] = NULL;
        }
        if (wl_display_roundtrip(app->display) < 0) clear_result = -1;
    }
    if (result == 0 && clear_result == 0 &&
        !app->control_selection_available &&
        !app->control_primary_selection_available &&
        !app->control_selection_offer && !app->control_primary_offer) {
        snprintf(app->desktop_status, sizeof(app->desktop_status),
                 "CLIPBOARD ROUNDTRIP PASS");
        puts("Wayland ext_data_control_v1 regular/primary source transfer/receive/clear PASS");
        fflush(stdout);
        return 0;
    }
    snprintf(app->desktop_status, sizeof(app->desktop_status),
             "CLIPBOARD ROUNDTRIP FAILED");
    puts("Wayland ext_data_control_v1 Settings regular/primary roundtrip FAIL");
    fflush(stdout);
    return -1;
}

static void registry_global(void *data, struct wl_registry *registry,
                            uint32_t name, const char *interface,
                            uint32_t version) {
    welcome_app_t *app = data;
    if (strcmp(interface, wl_compositor_interface.name) == 0 &&
        !app->compositor) {
        app->compositor = wl_registry_bind(registry, name,
            &wl_compositor_interface, version < 4U ? version : 4U);
    } else if (strcmp(interface, wl_shm_interface.name) == 0 && !app->shm) {
        app->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
    } else if (strcmp(interface, wl_seat_interface.name) == 0 && !app->seat) {
        app->seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
        if (!app->seat || wl_seat_add_listener(
                app->seat, &seat_listener, app) != 0)
            app->close_requested = 1;
    } else if (strcmp(interface,
                      zwp_text_input_manager_v3_interface.name) == 0 &&
               welcome_text_input_client_mode(app) &&
               !app->text_input_manager) {
        app->text_input_manager = wl_registry_bind(registry, name,
            &zwp_text_input_manager_v3_interface, 1U);
    } else if (strcmp(interface, wl_data_device_manager_interface.name) == 0 &&
               (app->clipboard_provider_mode || app->file_manager_mode) &&
               !app->clipboard_manager) {
        app->clipboard_manager = wl_registry_bind(
            registry, name, &wl_data_device_manager_interface,
            version < 3U ? version : 3U);
        if (!app->clipboard_manager) app->close_requested = 1;
    } else if (strcmp(interface,
                      ext_data_control_manager_v1_interface.name) == 0 &&
               app->clipboard_provider_mode) {
        app->clipboard_provider_privileged_global_seen = 1;
    } else if (strcmp(interface, xdg_wm_base_interface.name) == 0 &&
               !app->wm_base) {
        app->wm_base = wl_registry_bind(registry, name,
            &xdg_wm_base_interface, 1);
        if (!app->wm_base || xdg_wm_base_add_listener(
                app->wm_base, &wm_listener, app) != 0)
            app->close_requested = 1;
    } else if (strcmp(interface, zxdg_decoration_manager_v1_interface.name) == 0 &&
               !app->decoration_manager) {
        app->decoration_manager = wl_registry_bind(registry, name,
            &zxdg_decoration_manager_v1_interface, 1U);
    } else if (strcmp(interface,
                      ext_data_control_manager_v1_interface.name) == 0 &&
               app->settings_mode && !app->control_manager) {
        app->control_manager = wl_registry_bind(registry, name,
            &ext_data_control_manager_v1_interface, 1);
    }
}

static void registry_global_remove(void *data, struct wl_registry *registry,
                                   uint32_t name) {
    (void)data;
    (void)registry;
    (void)name;
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

static int welcome_settings_control_start(welcome_app_t *app) {
    if (!app || !app->settings_mode) return 0;
    if (!app->control_manager || !app->seat) return -1;
    app->control_probe_source =
        ext_data_control_manager_v1_create_data_source(app->control_manager);
    if (!app->control_probe_source) return -1;
    ext_data_control_source_v1_offer(app->control_probe_source,
                                      "text/plain;charset=utf-8");
    app->control_device =
        ext_data_control_manager_v1_get_data_device(
            app->control_manager, app->seat);
    if (!app->control_device ||
        ext_data_control_device_v1_add_listener(
            app->control_device, &welcome_control_device_listener, app) != 0 ||
        wl_display_roundtrip(app->display) < 0 ||
        app->control_probe_failed || app->control_selection_events == 0U ||
        app->control_primary_selection_events == 0U)
        return -1;
    ext_data_control_source_v1_destroy(app->control_probe_source);
    app->control_probe_source = NULL;
    if (wl_display_roundtrip(app->display) < 0) return -1;
    printf("Wayland ext_data_control_v1 Settings catalog capability bind/source/device/selection lifecycle PASS\n");
    fflush(stdout);
    return 0;
}

static int welcome_clipboard_provider_start(welcome_app_t *app) {
    if (!app || !app->clipboard_provider_mode) return 0;
    if (!app->clipboard_manager || !app->seat) return -1;
    app->clipboard_device = wl_data_device_manager_get_data_device(
        app->clipboard_manager, app->seat);
    if (!app->clipboard_device || wl_display_roundtrip(app->display) < 0)
        return -1;
    if (app->clipboard_provider_privileged_global_seen) {
        puts("Clipboard Example: privileged ext_data_control_v1 leaked to an unprivileged app FAIL");
        fflush(stdout);
        return -1;
    }
    puts("Clipboard Example: unprivileged standard Wayland data device ready");
    puts("Clipboard Example: privileged clipboard-control global withheld PASS");
    fflush(stdout);
    return 0;
}

static int welcome_connect(welcome_app_t *app) {
    for (unsigned attempt = 0; attempt < 2000U; ++attempt) {
        app->display = wl_display_connect(WAYLAND_SOCKET_PATH);
        if (app->display) return 0;
        if (errno != ENOENT && errno != ECONNREFUSED && errno != EINTR)
            return -1;
        sched_yield();
    }
    return -1;
}

static int welcome_clipboard_auxiliary_connect(welcome_app_t *app) {
    if (!app || !app->clipboard_provider_mode) return 0;
    for (unsigned attempt = 0; attempt < 2000U; ++attempt) {
        app->auxiliary_display = wl_display_connect(WAYLAND_SOCKET_PATH);
        if (app->auxiliary_display) break;
        if (errno != ENOENT && errno != ECONNREFUSED && errno != EINTR)
            return -1;
        sched_yield();
    }
    if (!app->auxiliary_display ||
        wl_display_roundtrip(app->auxiliary_display) < 0)
        return -1;
    puts("Clipboard Example: secondary Wayland connection ready");
    fflush(stdout);
    return 0;
}

static int welcome_initialize(welcome_app_t *app) {
    if ((app->settings_mode && app->settings_modern_ui) ||
        (app->file_manager_mode && app->file_manager_modern_ui)) {
        app->width = 960U;
        app->height = 620U;
    } else if (app->file_manager_mode) {
        app->width = 800U;
        app->height = 480U;
    } else {
        app->width = WINDOW_WIDTH;
        app->height = WINDOW_HEIGHT;
    }
    app->registry = wl_display_get_registry(app->display);
    if (!app->registry ||
        wl_registry_add_listener(app->registry, &registry_listener, app) != 0 ||
        wl_display_roundtrip(app->display) < 0 || !app->compositor ||
        !app->shm || !app->seat || !app->wm_base)
        goto registry_failed;
    if (welcome_settings_control_start(app) != 0)
        goto registry_failed;
    if (welcome_clipboard_provider_start(app) != 0)
        goto registry_failed;
    if (welcome_file_clipboard_start(app) != 0)
        goto registry_failed;
    if (app->close_requested) goto seat_failed;
    app->surface = wl_compositor_create_surface(app->compositor);
    if (!app->surface) goto surface_failed;
    app->xdg_surface = xdg_wm_base_get_xdg_surface(app->wm_base, app->surface);
    if (!app->xdg_surface || xdg_surface_add_listener(
            app->xdg_surface, &xdg_surface_listener, app) != 0)
        goto xdg_surface_failed;
    app->toplevel = xdg_surface_get_toplevel(app->xdg_surface);
    if (!app->toplevel || xdg_toplevel_add_listener(
            app->toplevel, &toplevel_listener, app) != 0)
        goto toplevel_failed;
    if (app->decoration_manager) {
        app->decoration = zxdg_decoration_manager_v1_get_toplevel_decoration(
            app->decoration_manager, app->toplevel);
        if (!app->decoration || zxdg_toplevel_decoration_v1_add_listener(
                app->decoration, &welcome_decoration_listener, app) != 0)
            goto toplevel_failed;
        zxdg_toplevel_decoration_v1_set_mode(app->decoration,
            ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    }
    xdg_toplevel_set_title(app->toplevel, app->settings_mode
        ? "System Settings" : app->notification_center_mode
            ? "Notification Center" : app->clipboard_provider_mode
            ? "Clipboard Example" : app->image_viewer_mode ? "Image Viewer" : app->text_viewer_mode
                ? "Text Viewer" : app->file_manager_mode
                    ? "File Manager" : app->clock_mode
                        ? "Clock" : app->task_manager_mode
                            ? "Task Manager" : app->terminal_mode
                                ? "Terminal" : app->dock_secondary
                                    ? "Welcome secondary"
                                    : "Welcome to your OS");
    xdg_toplevel_set_app_id(app->toplevel, app->settings_mode
        ? "org.os.system.settings" : app->notification_center_mode
            ? "org.os.system.notification-center"
            : app->clipboard_provider_mode
            ? "org.os.example.clipboard" : app->image_viewer_mode
                ? "org.os.system.image-viewer" : app->text_viewer_mode
                ? "org.os.system.text-viewer" : app->file_manager_mode
                    ? "org.os.system.file-manager" : app->clock_mode
                        ? "org.os.system.clock" : app->task_manager_mode
                            ? "org.os.system.task-manager"
                            : app->terminal_mode
                                ? "org.os.system.terminal"
                                : app->dock_secondary
                                    ? "org.os.system.welcome.secondary"
                                    : "org.os.system.welcome");
    xdg_toplevel_set_min_size(app->toplevel, (int32_t)welcome_min_width(app),
                              (int32_t)welcome_min_height(app));
    xdg_toplevel_set_max_size(app->toplevel, (int32_t)WINDOW_MAX_WIDTH,
                              (int32_t)WINDOW_MAX_HEIGHT);
    wl_surface_commit(app->surface);
    if (wl_display_roundtrip(app->display) < 0 || !app->configured ||
        !app->buffer || app->buffer_error)
        goto configure_failed;
    if (welcome_text_input_start(app) != 0)
        goto configure_failed;
    welcome_present(app);
    return 0;

registry_failed:
    printf("Wayland welcome init failed at registry errno=%d\n", errno);
    return -1;
seat_failed:
    printf("Wayland welcome init failed at seat capabilities errno=%d\n",
           errno);
    return -1;
surface_failed:
    printf("Wayland welcome init failed at surface errno=%d\n", errno);
    return -1;
xdg_surface_failed:
    printf("Wayland welcome init failed at xdg surface errno=%d\n", errno);
    return -1;
toplevel_failed:
    printf("Wayland welcome init failed at toplevel errno=%d\n", errno);
    return -1;
configure_failed:
    printf("Wayland welcome init failed at configure errno=%d configured=%d buffer=%p buffer_error=%d\n",
           errno, app->configured, (void *)app->buffer, app->buffer_error);
    return -1;
}

static void welcome_cleanup(welcome_app_t *app) {
    if (app->file_clipboard_read_fd >= 0) close(app->file_clipboard_read_fd);
    if (app->file_clipboard_pending_offer)
        wl_data_offer_destroy(app->file_clipboard_pending_offer);
    if (app->file_clipboard_offer) wl_data_offer_destroy(app->file_clipboard_offer);
    if (app->file_drag_offer) wl_data_offer_destroy(app->file_drag_offer);
    if (app->file_drag_finish_offer)
        wl_data_offer_destroy(app->file_drag_finish_offer);
    if (app->file_drag_source)
        wl_data_source_destroy(app->file_drag_source);
    if (app->text_input) {
        zwp_text_input_v3_disable(app->text_input);
        zwp_text_input_v3_commit(app->text_input);
        zwp_text_input_v3_destroy(app->text_input);
    }
    if (app->text_input_manager)
        zwp_text_input_manager_v3_destroy(app->text_input_manager);
    if (app->clipboard_source)
        wl_data_source_destroy(app->clipboard_source);
    if (app->clipboard_device) wl_data_device_destroy(app->clipboard_device);
    if (app->clipboard_manager)
        wl_data_device_manager_destroy(app->clipboard_manager);
    if (app->control_probe_source)
        ext_data_control_source_v1_destroy(app->control_probe_source);
    for (size_t i = 0; i < 2U; ++i)
        if (app->control_test_sources[i])
            ext_data_control_source_v1_destroy(app->control_test_sources[i]);
    welcome_control_offer_destroy(app, app->control_pending_offer);
    welcome_control_offer_destroy(app, app->control_selection_offer);
    welcome_control_offer_destroy(app, app->control_primary_offer);
    if (app->control_device)
        ext_data_control_device_v1_destroy(app->control_device);
    if (app->control_manager)
        ext_data_control_manager_v1_destroy(app->control_manager);
    if (app->pointer) wl_pointer_destroy(app->pointer);
    if (app->keyboard) wl_keyboard_destroy(app->keyboard);
    if (app->seat) wl_seat_destroy(app->seat);
    for (welcome_buffer_t *buffer = app->buffers; buffer;
         buffer = buffer->next)
        if (buffer->proxy) wl_buffer_destroy(buffer->proxy);
    if (app->decoration) zxdg_toplevel_decoration_v1_destroy(app->decoration);
    if (app->decoration_manager)
        zxdg_decoration_manager_v1_destroy(app->decoration_manager);
    if (app->toplevel) xdg_toplevel_destroy(app->toplevel);
    if (app->xdg_surface) xdg_surface_destroy(app->xdg_surface);
    if (app->surface) wl_surface_destroy(app->surface);
    if (app->wm_base) xdg_wm_base_destroy(app->wm_base);
    if (app->shm) wl_shm_destroy(app->shm);
    if (app->compositor) wl_compositor_destroy(app->compositor);
    if (app->registry) wl_registry_destroy(app->registry);
    if (app->display) wl_display_disconnect(app->display);
    if (app->auxiliary_display)
        wl_display_disconnect(app->auxiliary_display);
    while (app->buffers) {
        welcome_buffer_t *buffer = app->buffers;
        app->buffers = buffer->next;
        if (buffer->pixels && buffer->pixels != MAP_FAILED)
            munmap(buffer->pixels, buffer->bytes);
        free(buffer);
    }
}

int main(int argc, char **argv) {
    welcome_app_t app = {0};
    app.file_menu_anchor_x = -1;
    app.file_menu_anchor_y = -1;
    app.settings_menu_anchor_x = -1;
    app.settings_menu_anchor_y = -1;
    app.file_clipboard_read_fd = -1;
    app.file_drag_x = -1;
    app.file_drag_y = -1;
    app.desktop_endpoint_handle = -1;
    app.time_format_endpoint_handle = -1;
    app.appearance_endpoint_handle = -1;
    app.file_data_broker_handle = -1;
    app.notification_endpoint_handle = -1;
    app.notification_broker_handle = -1;
    app.driver_control_endpoint_handle = -1;
    app.app_manager_endpoint_handle = -1;
    app.app_install_broker_handle = -1;
    app.process_metrics_endpoint_handle = -1;
    app.settings_mode = argc > 0 && argv[0] &&
                        strcmp(argv[0], "/system/apps/settings") == 0;
    app.settings_category_directory = app.settings_mode;
    app.clock_mode = argc > 0 && argv[0] &&
                     strcmp(argv[0], "/system/apps/clock") == 0;
    app.clipboard_provider_mode = argc > 0 && argv[0] &&
        strcmp(argv[0], "/system/apps/clipboard-example") == 0;
    app.text_viewer_mode = argc > 0 && argv[0] &&
        strcmp(argv[0], "/system/apps/text-viewer") == 0;
    app.image_viewer_mode = argc > 0 && argv[0] &&
        strcmp(argv[0], "/system/apps/image-viewer") == 0;
    app.file_manager_mode = argc > 0 && argv[0] &&
        strcmp(argv[0], "/system/apps/file-manager") == 0;
    app.task_manager_mode = argc > 0 && argv[0] &&
        strcmp(argv[0], "/system/apps/task-manager") == 0;
    app.terminal_mode = argc > 0 && argv[0] &&
        strcmp(argv[0], "/system/apps/terminal") == 0;
    app.notification_center_mode = argc > 0 && argv[0] &&
        strcmp(argv[0], "/system/apps/notification-center") == 0;
    int data_cap_handle = -1;
    uint32_t data_size = 0;
    uint32_t data_type = 0;
    int data_size_seen = 0;
    int data_type_seen = 0;
    int saw_dock_mode = 0;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--dock-smoke-primary") == 0 &&
            !saw_dock_mode) {
            app.dock_focus_test = 1;
            saw_dock_mode = 1;
        } else if (strcmp(argv[i], "--dock-smoke-secondary") == 0 &&
                   !saw_dock_mode) {
            app.dock_focus_test = 1;
            app.dock_secondary = 1;
            saw_dock_mode = 1;
        } else if (strcmp(argv[i], "--launch-smoke") == 0 &&
                   !app.launch_smoke) {
            app.launch_smoke = 1;
        } else if (strcmp(argv[i], "--launch-settings-smoke") == 0 &&
                   !app.launch_settings_smoke) {
            app.launch_settings_smoke = 1;
        } else if (strcmp(argv[i], "--compact-settings-ui") == 0 &&
                   !app.settings_compact_ui) {
            app.settings_compact_ui = 1;
        } else if (strcmp(argv[i], "--compact-file-manager-ui") == 0 &&
                   !app.file_manager_compact_ui) {
            app.file_manager_compact_ui = 1;
        } else if (app.desktop_endpoint_handle < 0 &&
                   welcome_parse_named_handle(
                       argv[i], "--desktop-endpoint=",
                       &app.desktop_endpoint_handle)) {
        } else if (app.time_format_endpoint_handle < 0 &&
                   welcome_parse_named_handle(
                       argv[i], "--time-format-endpoint=",
                       &app.time_format_endpoint_handle)) {
        } else if (app.appearance_endpoint_handle < 0 &&
                   welcome_parse_named_handle(
                       argv[i], "--appearance-endpoint=",
                       &app.appearance_endpoint_handle)) {
        } else if (app.file_data_broker_handle < 0 &&
                   welcome_parse_named_handle(
                       argv[i], "--file-data-broker=",
                       &app.file_data_broker_handle)) {
        } else if (app.notification_endpoint_handle < 0 &&
                   welcome_parse_named_handle(
                       argv[i], "--notification-endpoint=",
                       &app.notification_endpoint_handle)) {
        } else if (app.notification_broker_handle < 0 &&
                   welcome_parse_named_handle(
                       argv[i], "--notification-broker=",
                       &app.notification_broker_handle)) {
        } else if (app.driver_control_endpoint_handle < 0 &&
                   welcome_parse_named_handle(
                       argv[i], "--driver-control-endpoint=",
                       &app.driver_control_endpoint_handle)) {
        } else if (app.app_manager_endpoint_handle < 0 &&
                   welcome_parse_named_handle(
                       argv[i], "--app-manager-endpoint=",
                       &app.app_manager_endpoint_handle)) {
        } else if (app.app_install_broker_handle < 0 &&
                   welcome_parse_named_handle(
                       argv[i], "--app-install-broker=",
                       &app.app_install_broker_handle)) {
        } else if (app.process_metrics_endpoint_handle < 0 &&
                   welcome_parse_named_handle(
                       argv[i], "--process-metrics-endpoint=",
                       &app.process_metrics_endpoint_handle)) {
        } else if ((app.text_viewer_mode || app.image_viewer_mode) && data_cap_handle < 0 &&
                   welcome_parse_named_handle(
                       argv[i], "--os-app-data-cap=", &data_cap_handle)) {
        } else if ((app.text_viewer_mode || app.image_viewer_mode) && !data_size_seen &&
                   welcome_parse_named_u32(
                       argv[i], "--os-app-data-size=", OS_APP_DATA_BMP_MAX_BYTES,
                       &data_size)) {
            data_size_seen = 1;
        } else if ((app.text_viewer_mode || app.image_viewer_mode) && !data_type_seen &&
                   welcome_parse_named_u32(
                       argv[i], "--os-app-data-type=", 0U, &data_type)) {
            data_type_seen = 1;
        } else {
            printf("Wayland system app: unsupported argument\n");
            return 2;
        }
    }
    app.settings_modern_ui = app.settings_mode && !app.settings_compact_ui;
    app.file_manager_modern_ui =
        app.file_manager_mode && !app.file_manager_compact_ui;
    /* An initial xdg configure can arrive before the Settings startup
       refresh and category selection.  Do not publish that first frame:
       it would show an unselected navigation list and stale page data. */
    app.settings_modern_start_pending = app.settings_modern_ui;
    if (app.settings_mode && app.driver_control_endpoint_handle < 0) {
        printf("Settings: driver-control capability is missing\n");
        return 2;
    }
    if (app.settings_mode && app.desktop_endpoint_handle < 0) {
        printf("Settings: desktop-session capability is missing\n");
        return 2;
    }
    if (app.settings_mode &&
        (app.app_manager_endpoint_handle < 0 ||
         app.app_install_broker_handle < 0)) {
        printf("Settings: app installation service is missing\n");
        return 2;
    }
    if (app.file_manager_mode &&
        (app.desktop_endpoint_handle < 0 ||
         app.file_data_broker_handle < 0)) {
        puts("File Manager: data handler authority is missing");
        return 2;
    }
    if (app.task_manager_mode && app.desktop_endpoint_handle < 0) {
        puts("Task Manager: desktop-session capability is missing");
        return 2;
    }
    if (app.task_manager_mode && app.process_metrics_endpoint_handle < 0)
        puts("Task Manager: process metrics service unavailable; "
             "showing compositor windows only");
    if (app.terminal_mode && app.desktop_endpoint_handle < 0) {
        puts("Terminal: desktop-session capability is missing");
        return 2;
    }
    if (app.notification_center_mode &&
        app.desktop_endpoint_handle < 0) {
        puts("Notification Center: desktop-session capability is missing");
        return 2;
    }
    if ((app.notification_endpoint_handle >= 0) !=
        (app.notification_broker_handle >= 0) ||
        ((app.notification_endpoint_handle >= 0) &&
         !app.clipboard_provider_mode)) {
        puts("Clipboard Example: incomplete notification capability");
        return 2;
    }
    if ((app.text_viewer_mode || app.image_viewer_mode) &&
        (data_cap_handle >= 0 || data_size_seen || data_type_seen)) {
        if (data_cap_handle < 0 || !data_size_seen || !data_type_seen ||
            (app.image_viewer_mode
                ? welcome_image_viewer_load(&app, data_cap_handle, data_size, data_type)
                : welcome_text_viewer_load(&app, data_cap_handle, data_size, data_type)) != 0) {
            if (data_cap_handle >= 0)
                (void)syscall(OS_LINUX_SYS_CAP_REVOKE,
                              (uint64_t)data_cap_handle,
                              OS_LINUX_CAP_READ | OS_LINUX_CAP_WRITE |
                                  OS_LINUX_CAP_GRANT);
            puts("Viewer: invalid or unreadable data capability");
            return 2;
        }
    }
    if (app.file_manager_mode) {
        app.file_manager_icon_view = 1;
        app.file_manager_last_click_index = -1;
        app.file_manager_has_data = welcome_file_manager_data_available();
        app.file_manager_has_ext = welcome_file_manager_ext_available();
        snprintf(app.file_manager_path, sizeof(app.file_manager_path),
                 "%s", app.file_manager_has_data
                     ? "/data/home" : "/ext/home");
        (void)os_file_history_visit(&app.file_manager_history, app.file_manager_path);
        app.file_manager_entries = calloc(
            FILE_MANAGER_ENTRY_LIMIT, sizeof(*app.file_manager_entries));
        if (!app.file_manager_entries) {
            printf("File Manager: entry table allocation failed\n");
            return 1;
        }
        (void)welcome_file_manager_refresh(&app);
        welcome_file_manager_start_item(&app);
    }
    app.pointer_x = -1;
    app.pointer_y = -1;
    snprintf(app.desktop_status, sizeof(app.desktop_status),
             "SESSION OFFLINE");
    if (welcome_connect(&app) != 0) {
        printf("Wayland welcome: compositor connection failed (errno=%d)\n",
               errno);
        free(app.file_manager_entries);
        return 1;
    }
    if (welcome_clipboard_auxiliary_connect(&app) != 0) {
        printf("Clipboard Example: secondary Wayland connection failed (errno=%d)\n",
               errno);
        welcome_cleanup(&app);
        free(app.file_manager_entries);
        return 1;
    }
    if (app.clock_mode) (void)welcome_clock_refresh(&app);
    if (welcome_initialize(&app) != 0) {
        printf("Wayland welcome: window setup failed (errno=%d)\n", errno);
        welcome_cleanup(&app);
        free(app.file_manager_entries);
        return 1;
    }
    if (app.settings_mode) {
        (void)welcome_driver_refresh(&app);
        (void)welcome_settings_catalog_refresh(&app);
        (void)welcome_settings_last_app_refresh(&app);
        (void)welcome_settings_installed_refresh(&app);
        (void)welcome_session_refresh(&app, 0);
        (void)welcome_workspace_request(
            &app, OS_DESKTOP_OP_GET_WORKSPACE_STATE, 0, 0);
        (void)welcome_accent_request(&app, OS_DESKTOP_OP_GET_ACCENT, 0);
        if (app.settings_modern_ui) welcome_settings_modern_start(&app);
    } else if (app.file_manager_mode) {
        if (app.file_manager_modern_ui)
            welcome_file_manager_modern_start(&app);
    } else if (app.task_manager_mode) {
        (void)welcome_task_manager_refresh(&app);
    } else if (app.notification_center_mode) {
        (void)welcome_notification_center_refresh(&app);
    } else if (app.terminal_mode) {
        app.session_bootstrap_pending = app.desktop_endpoint_handle >= 0 &&
            welcome_session_query(&app, OS_DESKTOP_OP_GET_APP_CATALOG, 0) != 0;
        welcome_terminal_append(&app, "OS Terminal ready.");
        welcome_terminal_append(&app, "Type help for available commands.");
    } else if (!app.text_viewer_mode && !app.image_viewer_mode && !app.file_manager_mode &&
               !app.clock_mode) {
        app.session_bootstrap_pending = app.desktop_endpoint_handle >= 0 &&
            welcome_session_query(&app, OS_DESKTOP_OP_GET_APP_CATALOG, 0) != 0;
        (void)welcome_session_refresh(&app, 0);
    }
    (void)welcome_dwm_dark_request(&app, OS_DESKTOP_OP_GET_DWM_DARK, 0);
    if (app.launch_settings_smoke) {
        for (uint32_t i = 0; i < OS_BUILTIN_APP_COUNT; ++i) {
            if (g_builtin_apps[i].entry_id != OS_APP_ENTRY_SETTINGS) continue;
            int rc = welcome_session_launch(&app, i);
            printf("Welcome: Settings input smoke launch rc=%d\n", rc);
            fflush(stdout);
            break;
        }
    }
    if (app.launch_smoke) {
        int passed = 1;
        for (uint32_t i = 0; i < OS_BUILTIN_APP_COUNT; ++i) {
            printf("Welcome: launch smoke requesting catalog index %u\n", i);
            fflush(stdout);
            int launch_rc = welcome_session_launch(&app, i);
            printf("Welcome: launch smoke request index %u returned rc=%d\n",
                   i, launch_rc);
            fflush(stdout);
            if (launch_rc != 0) {
                passed = 0;
                break;
            }
        }
        if (passed) {
            app.selected_app_index = 0;
            printf("Welcome: application launch smoke PASS\n");
        } else {
            printf("Welcome: application launch smoke FAIL (%s)\n",
                   app.desktop_status);
        }
        fflush(stdout);
    }
    welcome_present(&app);
    if (app.file_manager_mode)
        printf("File Manager: ready path=%s items=%u\n",
               app.file_manager_path, app.file_manager_entry_count);
    printf("Wayland welcome: separate client connected; type to check the keyboard or click the panel\n");
    fflush(stdout);
    while (!app.close_requested) {
        welcome_file_manager_poll_zip(&app);
        welcome_file_manager_poll_transfer(&app);
        if (__atomic_load_n(&app.archive_job.state, __ATOMIC_ACQUIRE) ||
            __atomic_load_n(&app.transfer_job.state, __ATOMIC_ACQUIRE)) {
            if (wl_display_dispatch_pending(app.display) < 0 || app.close_requested) break;
            int display_fd = wl_display_get_fd(app.display);
            if (display_fd < 0) break;
            int flush = wl_display_flush(app.display);
            if (flush < 0 && errno != EAGAIN) break;
            struct pollfd display_poll = {
                .fd = display_fd, .events = (short)(POLLIN | (flush < 0 ? POLLOUT : 0)),
            };
            int ready;
            do { ready = poll(&display_poll, 1, 100); } while (ready < 0 && errno == EINTR);
            if (ready < 0 || (display_poll.revents & (POLLERR | POLLHUP | POLLNVAL))) break;
            if ((display_poll.revents & POLLIN) && wl_display_dispatch(app.display) < 0) break;
            continue;
        }
        if (app.file_clipboard_read_fd >= 0) {
            if (wl_display_dispatch_pending(app.display) < 0 || app.close_requested) break;
            int display_fd = wl_display_get_fd(app.display);
            if (display_fd < 0) break;
            int flush = wl_display_flush(app.display);
            if (flush < 0 && errno != EAGAIN) break;
            struct pollfd fds[2] = {
                { .fd = display_fd, .events = (short)(POLLIN | (flush < 0 ? POLLOUT : 0)) },
                { .fd = app.file_clipboard_read_fd, .events = POLLIN },
            };
            int ready;
            do { ready = poll(fds, 2, 100); } while (ready < 0 && errno == EINTR);
            if (ready < 0 || (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL))) break;
            if ((fds[0].revents & POLLIN) && wl_display_dispatch(app.display) < 0) break;
            welcome_file_clipboard_read(&app, fds[1].revents);
            continue;
        }
        if (app.session_bootstrap_pending) {
            if (wl_display_dispatch_pending(app.display) < 0) break;
            if (app.close_requested) break;
            int display_fd = wl_display_get_fd(app.display);
            if (display_fd < 0) break;
            (void)wl_display_flush(app.display);
            struct pollfd display_poll = {.fd = display_fd, .events = POLLIN};
            int ready;
            do { ready = poll(&display_poll, 1, 1000); }
            while (ready < 0 && errno == EINTR);
            if (ready < 0 || (ready > 0 &&
                (display_poll.revents & (POLLERR | POLLHUP | POLLNVAL)))) break;
            if (ready > 0 && (display_poll.revents & POLLIN) &&
                wl_display_dispatch(app.display) < 0) break;
            struct timespec now;
            uint64_t now_ms = clock_gettime(CLOCK_MONOTONIC, &now) == 0
                ? (uint64_t)now.tv_sec * 1000U + (uint64_t)now.tv_nsec / 1000000U
                : app.session_bootstrap_retry_ms;
            if (now_ms < app.session_bootstrap_retry_ms) continue;
            app.session_bootstrap_retry_ms = now_ms + 1000U;
            if (welcome_session_query(&app, OS_DESKTOP_OP_GET_APP_CATALOG, 0) == 0) {
                app.session_bootstrap_pending = 0;
                if (!app.terminal_mode) (void)welcome_session_refresh(&app, 0);
                welcome_present(&app);
            }
            continue;
        }
        if (app.clock_mode) {
            if (wl_display_dispatch_pending(app.display) < 0) break;
            if (app.close_requested) break;
            int display_fd = wl_display_get_fd(app.display);
            if (display_fd < 0) break;
            (void)wl_display_flush(app.display);
            struct pollfd display_poll = {
                .fd = display_fd,
                .events = POLLIN,
            };
            int ready;
            do {
                ready = poll(&display_poll, 1, 1000);
            } while (ready < 0 && errno == EINTR);
            if (ready < 0 ||
                (ready > 0 && (display_poll.revents &
                    (POLLERR | POLLHUP | POLLNVAL))))
                break;
            if (ready > 0 && (display_poll.revents & POLLIN) &&
                wl_display_dispatch(app.display) < 0)
                break;
            if (welcome_clock_refresh(&app)) welcome_present(&app);
            continue;
        }
        if (wl_display_dispatch(app.display) < 0) break;
        if (app.clipboard_external_pending) {
            app.clipboard_external_pending = 0;
            (void)welcome_settings_receive_external_clipboard(&app);
            welcome_present(&app);
        }
        if (app.control_test_requested) {
            app.control_test_requested = 0;
            (void)welcome_settings_clipboard_roundtrip_test(&app);
            welcome_present(&app);
        }
    }
    if (__atomic_load_n(&app.archive_job.state, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&app.archive_job.cancel_requested, 1, __ATOMIC_RELEASE);
        (void)pthread_join(app.archive_job.thread, NULL);
    }
    if (__atomic_load_n(&app.transfer_job.state, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&app.transfer_job.cancel_requested, 1, __ATOMIC_RELEASE);
        (void)pthread_join(app.transfer_job.thread, NULL);
    }
    free(app.transfer_job.sources);
    welcome_cleanup(&app);
    free(app.file_manager_transfer_paths);
    free(app.file_drag_paths);
    free(app.file_clipboard_buffer);
    free(app.file_manager_bmp_bytes);
    free(app.file_manager_entries);
    return 0;
}
