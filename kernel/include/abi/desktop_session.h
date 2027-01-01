#ifndef OS_ABI_DESKTOP_SESSION_H
#define OS_ABI_DESKTOP_SESSION_H

#include "ipc.h"
#include "os_app_catalog.h"
#include "desktop_keyboard_layouts.h"
#include <stdint.h>

/* Desktop Session is a user-space IPC service, not a syscall interface.
 * Possession of a service endpoint is the authority to request its operations.
 * The service must give shell/global rights only to catalogued OS system
 * applications that declare the matching immutable capability; each
 * operation still authenticates the caller's catalog identity. Ordinary
 * applications receive only the endpoint and operations restricted to their
 * own windows. */
#define OS_DESKTOP_SESSION_PROTOCOL_V2 2U
#define OS_DESKTOP_SESSION_REQUEST_LABEL 0x4F53445352513121ULL /* OSDSRQ1! */
#define OS_DESKTOP_SESSION_REPLY_LABEL   0x4F53445352503121ULL /* OSDSRP1! */
#define OS_DESKTOP_WORKSPACE_COUNT_V1 4U
/* One page was sufficient for the immutable boot catalog. Installed app
 * names extend the same snapshot, which is bounded to 16 KiB (four pages). */
#define OS_DESKTOP_APP_CATALOG_MAX_BYTES 16384U

enum {
    OS_DESKTOP_OP_GET_APP_CATALOG = 1,
    OS_DESKTOP_OP_LAUNCH_APP = 2,
    OS_DESKTOP_OP_GET_WINDOW_CATALOG = 3,
    OS_DESKTOP_OP_ACTIVATE_WINDOW = 4,
    OS_DESKTOP_OP_CLOSE_WINDOW = 5,
    OS_DESKTOP_OP_GET_WORKSPACE_STATE = 6,
    OS_DESKTOP_OP_SWITCH_WORKSPACE = 7,
    OS_DESKTOP_OP_MOVE_WINDOW_TO_NEXT_WORKSPACE = 8,
    OS_DESKTOP_OP_GET_KEYBOARD_LAYOUT = 9,
    OS_DESKTOP_OP_SET_KEYBOARD_LAYOUT = 10,
    OS_DESKTOP_OP_GET_KEYBOARD_REPEAT = 11,
    OS_DESKTOP_OP_SET_KEYBOARD_REPEAT = 12,
    OS_DESKTOP_OP_GET_POINTER_SPEED = 13,
    OS_DESKTOP_OP_SET_POINTER_SPEED = 14,
    OS_DESKTOP_OP_GET_LAST_APP_STATUS = 15,
    OS_DESKTOP_OP_GET_CURSOR_SIZE = 16,
    OS_DESKTOP_OP_SET_CURSOR_SIZE = 17,
    OS_DESKTOP_OP_GET_APP_PERMISSION = 18,
    OS_DESKTOP_OP_SET_APP_PERMISSION = 19,
    OS_DESKTOP_OP_OPEN_SAMPLE_TEXT = 20,
    OS_DESKTOP_OP_GET_STORAGE_STATE = 21,
    OS_DESKTOP_OP_GET_DISPLAY_STATE = 22,
    OS_DESKTOP_OP_GET_WALLPAPER = 23,
    OS_DESKTOP_OP_SET_WALLPAPER = 24,
    OS_DESKTOP_OP_OPEN_DATA_HANDLER = 25,
    OS_DESKTOP_OP_GET_DOCK_VISIBILITY = 26,
    OS_DESKTOP_OP_SET_DOCK_VISIBILITY = 27,
    /* Restricted to the immutable Task Manager system app. */
    OS_DESKTOP_OP_TERMINATE_APP_INSTANCE = 28,
    OS_DESKTOP_OP_GET_TIME_FORMAT = 29,
    OS_DESKTOP_OP_SET_TIME_FORMAT = 30,
    OS_DESKTOP_OP_GET_DISPLAY_MODE_INFO = 31,
    OS_DESKTOP_OP_GET_DISPLAY_MODE = 32,
    OS_DESKTOP_OP_SET_DISPLAY_MODE = 33,
    OS_DESKTOP_OP_GET_AUDIO_STATE = 34,
    OS_DESKTOP_OP_SET_AUDIO_VOLUME = 35,
    OS_DESKTOP_OP_TEST_AUDIO_OUTPUT = 36,
    OS_DESKTOP_OP_IMPORT_WALLPAPER_BMP = 37,
    /* Notification send is a user-managed, per-app right. The center-only
     * read/dismiss/clear operations authenticate the immutable system app. */
    OS_DESKTOP_OP_POST_NOTIFICATION = 38,
    OS_DESKTOP_OP_GET_NOTIFICATION_SNAPSHOT = 39,
    OS_DESKTOP_OP_DISMISS_NOTIFICATION = 40,
    OS_DESKTOP_OP_CLEAR_NOTIFICATION_HISTORY = 41,
    OS_DESKTOP_OP_GET_SHORTCUT = 42,
    OS_DESKTOP_OP_SET_SHORTCUT = 43,
    OS_DESKTOP_OP_RESET_SHORTCUTS = 44,
    /* Settings-only taskbar auto-hide preference. data[1] is 0 or 1. */
    OS_DESKTOP_OP_GET_DOCK_AUTO_HIDE = 45,
    OS_DESKTOP_OP_SET_DOCK_AUTO_HIDE = 46,
    /* Settings-only window edge snapping. Zero disables attraction. */
    OS_DESKTOP_OP_GET_WINDOW_SNAP_DISTANCE = 47,
    OS_DESKTOP_OP_SET_WINDOW_SNAP_DISTANCE = 48,
    /* Settings only. Passwords are collected on the compositor's own screen. */
    OS_DESKTOP_OP_GET_SESSION_LOCK_STATE = 49,
    OS_DESKTOP_OP_CHANGE_SESSION_PASSWORD = 50,
    /* Settings-only default data handler selection. */
    OS_DESKTOP_OP_GET_DEFAULT_HANDLER = 51,
    OS_DESKTOP_OP_SET_DEFAULT_HANDLER = 52,
    /* Settings-only accent preset. data[1] is the preset index on SET. */
    OS_DESKTOP_OP_GET_ACCENT = 53,
    OS_DESKTOP_OP_SET_ACCENT = 54,
    /* File Manager retrieves a one-use desktop item for its own launch instance. */
    OS_DESKTOP_OP_GET_FILE_MANAGER_START_ITEM = 55,
    /* Settings-only DWM-style window treatment selection. */
    OS_DESKTOP_OP_GET_DWM_THEME = 56,
    OS_DESKTOP_OP_SET_DWM_THEME = 57,
    /* Settings-only DWM light/dark appearance selection. */
    OS_DESKTOP_OP_GET_DWM_DARK = 58,
    OS_DESKTOP_OP_SET_DWM_DARK = 59,
    /* Pointer settings: scroll scale in percent, primary button, double-click ms. */
    OS_DESKTOP_OP_GET_SCROLL_SPEED = 60,
    OS_DESKTOP_OP_SET_SCROLL_SPEED = 61,
    OS_DESKTOP_OP_GET_PRIMARY_BUTTON = 62,
    OS_DESKTOP_OP_SET_PRIMARY_BUTTON = 63,
    OS_DESKTOP_OP_GET_DOUBLE_CLICK_TIME = 64,
    OS_DESKTOP_OP_SET_DOUBLE_CLICK_TIME = 65,
    OS_DESKTOP_OP_GET_POINTER_STYLE = 66,
    OS_DESKTOP_OP_SET_POINTER_STYLE = 67,
    /* Pointer acceleration is opt-in; OFF preserves the legacy linear scale. */
    OS_DESKTOP_OP_GET_POINTER_ACCELERATION = 68,
    OS_DESKTOP_OP_SET_POINTER_ACCELERATION = 69,
    /* Settings-only language/input-method selection. data[1] is a catalog
     * index in [0, OS_DESKTOP_LANGUAGE_COUNT). GET replies with the active
     * index; SET applies and persists layout + IME engine, then replies with
     * the active index. Changing this state also updates the legacy keyboard
     * layout value (OS_DESKTOP_OP_GET_KEYBOARD_LAYOUT) because they share the
     * same persisted desktop profile. */
    OS_DESKTOP_OP_GET_INPUT_LANGUAGE = 70,
    OS_DESKTOP_OP_SET_INPUT_LANGUAGE = 71,
    /* Single local account (user_account.h) and session power actions.
     * Restricted to the trusted Settings process. GET_ACCOUNT_STATE returns
     * data[1] = OS_USER_ACCOUNT_FLAG_* | (persistent << 16) and data[2] =
     * session_lock_seconds. SET_ACCOUNT_AUTOLOGIN takes data[1] = 0 or 1.
     * REQUEST_POWER takes data[1] = OS_DESKTOP_POWER_*. */
    OS_DESKTOP_OP_GET_ACCOUNT_STATE = 72,
    OS_DESKTOP_OP_SET_ACCOUNT_AUTOLOGIN = 73,
    OS_DESKTOP_OP_REQUEST_POWER = 74,
    /* Settings-only input-method options (desktop_ime_preferences.h).
     * GET returns data[1] = page_size | (flags << 8) and data[2] = user
     * dictionary entry count. SET takes the same packed value in data[1].
     * CLEAR_IME_USER_DICTIONARY increments the clear generation and removes
     * the learned read-only user dictionary. */
    OS_DESKTOP_OP_GET_IME_PREFERENCES = 75,
    OS_DESKTOP_OP_SET_IME_PREFERENCES = 76,
    OS_DESKTOP_OP_CLEAR_IME_USER_DICTIONARY = 77,
};

enum {
    OS_DESKTOP_ACCENT_BLUE = 0,
    OS_DESKTOP_ACCENT_TEAL = 1,
    OS_DESKTOP_ACCENT_VIOLET = 2,
    OS_DESKTOP_ACCENT_AMBER = 3,
    OS_DESKTOP_ACCENT_COUNT = 4,
};

enum {
    OS_DESKTOP_SESSION_LOCK_UNCONFIGURED = 0,
    OS_DESKTOP_SESSION_LOCK_TEMPORARY = 1,
    OS_DESKTOP_SESSION_LOCK_PERSISTENT = 2,
    OS_DESKTOP_SESSION_LOCK_STORAGE_ERROR = 3,
};

/* OS_DESKTOP_OP_REQUEST_POWER actions.  Sign out returns to the only local
 * account's sign-in screen and locks the session; applications keep running
 * and are reachable again after sign-in.  Restart and power off are real
 * platform actions performed after the reply is sent. */
enum {
    OS_DESKTOP_POWER_SIGN_OUT = 0,
    OS_DESKTOP_POWER_RESTART = 1,
    OS_DESKTOP_POWER_OFF = 2,
};

#define OS_DESKTOP_WINDOW_SNAP_DEFAULT_DISTANCE 12U
#define OS_DESKTOP_WINDOW_SNAP_MAX_DISTANCE 48U

#define OS_DESKTOP_NOTIFICATION_MAGIC 0x314E534FU /* OSN1 */
#define OS_DESKTOP_NOTIFICATION_HISTORY_MAX 8U
#define OS_DESKTOP_NOTIFICATION_TITLE_MAX 64U
#define OS_DESKTOP_NOTIFICATION_BODY_MAX 192U

/* POST_NOTIFICATION passes one read-only, one-page MemoryObject. Strings are
 * printable ASCII, length excludes the required NUL, and trailing bytes must
 * be zero. The compositor copies the content and never retains sender caps. */
typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t size;
    uint16_t title_length;
    uint16_t body_length;
    uint32_t reserved;
    char title[OS_DESKTOP_NOTIFICATION_TITLE_MAX];
    char body[OS_DESKTOP_NOTIFICATION_BODY_MAX];
} os_desktop_notification_request_v1_t;

typedef struct __attribute__((packed)) {
    uint64_t id;
    uint64_t app_entry_id;
    uint64_t created_ticks;
    uint16_t title_length;
    uint16_t body_length;
    uint32_t flags;
    char title[OS_DESKTOP_NOTIFICATION_TITLE_MAX];
    char body[OS_DESKTOP_NOTIFICATION_BODY_MAX];
} os_desktop_notification_record_v1_t;

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t header_size;
    uint32_t total_size;
    uint32_t record_count;
    uint64_t generation;
    uint64_t reserved;
} os_desktop_notification_snapshot_v1_t;

_Static_assert(sizeof(os_desktop_notification_request_v1_t) == 272,
               "notification request layout changed");
_Static_assert(sizeof(os_desktop_notification_record_v1_t) == 288,
               "notification record layout changed");
_Static_assert(sizeof(os_desktop_notification_snapshot_v1_t) == 32,
               "notification snapshot layout changed");

#define OS_DESKTOP_AUDIO_VOLUME_MAX 100U

#define OS_DESKTOP_DISPLAY_MODE_MAX 256U
#define OS_DESKTOP_DISPLAY_MODE_INFO_COUNT(value) ((uint32_t)((value) >> 32))
#define OS_DESKTOP_DISPLAY_MODE_INFO_CURRENT_INDEX(value) ((uint32_t)(value))

/* Display-mode operations use the existing fixed-size Desktop Session IPC
 * message. They are authorized only for the trusted Settings catalog entry;
 * callers never receive the private GPU Output provider capability.
 *
 * GET_DISPLAY_MODE_INFO takes data[1]=data[2]=0. On success, data[1] is the
 * provider-scoped output reference and data[2] packs mode_count in its upper
 * 32 bits and current_mode_index in its lower 32 bits. The service bounds the
 * list to OS_DESKTOP_DISPLAY_MODE_MAX entries.
 *
 * GET_DISPLAY_MODE and SET_DISPLAY_MODE take data[1]=output_ref and
 * data[2]=zero-based mode index. GET replies pack width/height in data[1] and
 * refresh millihertz/mode flags in data[2]; zero refresh means unknown. SET
 * replies with the new output_ref in data[1] and active mode index in data[2].
 * STALE_SNAPSHOT means the output generation changed and callers must reload
 * the list. UNSUPPORTED providers return UNAVAILABLE. Requests carry no
 * capabilities; the compositor privately brokers the corresponding GPU
 * Output ABI v2 calls and retains firmware-framebuffer presentation as a
 * fallback if applying or presenting a mode fails. */

/* Audio settings are restricted to the trusted Settings catalog identity.
 * GET_AUDIO_STATE requires zero inputs and returns the persisted master
 * volume in data[1]. data[2] is the output driver's packed rate/channels/frame
 * bytes (as returned by OS_AUDIO_OUTPUT_OP_INFO), or zero when no output
 * device is ready. SET_AUDIO_VOLUME takes data[1] in [0, 100], data[2]=0;
 * it atomically persists the value and replies with the selected volume.
 * TEST_AUDIO_OUTPUT takes zero inputs and asks the compositor's trusted audio
 * path to play a short test tone using the current master volume. Requests
 * carry no capabilities; device and Memory Broker capabilities remain private
 * to the compositor. */

enum {
    OS_DESKTOP_TIME_FORMAT_24_HOUR = 0,
    OS_DESKTOP_TIME_FORMAT_12_HOUR = 1,
    OS_DESKTOP_TIME_FORMAT_COUNT = 2,
};

enum {
    OS_DESKTOP_WALLPAPER_DEFAULT = 0,
    OS_DESKTOP_WALLPAPER_BLUE_HORIZON = 1,
    OS_DESKTOP_WALLPAPER_AURORA = 2,
    OS_DESKTOP_WALLPAPER_DUSK = 3,
    OS_DESKTOP_WALLPAPER_COUNT = 4,
};

enum {
    OS_DESKTOP_DATA_TYPE_TEXT_PLAIN = 1,
    OS_DESKTOP_DATA_TYPE_IMAGE_BMP,
    OS_DESKTOP_DATA_TYPE_COUNT,
};

enum {
    OS_DESKTOP_STORAGE_VOLUME_EXT = 0,
    OS_DESKTOP_STORAGE_VOLUME_DATA = 1,
};

/* GET_LAST_APP_STATUS takes data[1]=data[2]=0. On success, data[1] packs the
 * App Manager status in its high 32 bits and the immutable catalog index in
 * its low 32 bits; data[2] is the signed exit code when status is OK. The
 * Desktop Session service exposes only its most recent launch. NOT_FOUND means
 * no app has been launched through this service; EXPIRED means the App Manager
 * has evicted that instance from its bounded completion history. */
#define OS_DESKTOP_LAST_APP_STATUS_PACK(index, status) \
    ((((uint64_t)(uint32_t)(status)) << 32) | (uint32_t)(index))
#define OS_DESKTOP_LAST_APP_STATUS_INDEX(value) ((uint32_t)(value))
#define OS_DESKTOP_LAST_APP_STATUS_MANAGER_STATUS(value) \
    ((uint32_t)((uint64_t)(value) >> 32))

/* OS_DESKTOP_KEYBOARD_LAYOUT_* and COUNT are defined in
 * desktop_keyboard_layouts.h (39 direct layouts: US, legacy Dvorak, and one
 * physical layout for each non-IME locale). */

enum {
    OS_DESKTOP_KEYBOARD_REPEAT_DEFAULT_RATE_HZ = 25,
    OS_DESKTOP_KEYBOARD_REPEAT_DEFAULT_DELAY_MS = 600,
    OS_DESKTOP_KEYBOARD_REPEAT_MIN_DELAY_MS = 100,
    OS_DESKTOP_KEYBOARD_REPEAT_MAX_DELAY_MS = 2000,
    OS_DESKTOP_KEYBOARD_REPEAT_MAX_RATE_HZ = 60,
};

enum {
    OS_DESKTOP_POINTER_SPEED_DEFAULT_PERCENT = 100,
    OS_DESKTOP_POINTER_SPEED_MIN_PERCENT = 25,
    OS_DESKTOP_POINTER_SPEED_MAX_PERCENT = 300,
};

enum {
    OS_DESKTOP_CURSOR_SIZE_DEFAULT_PERCENT = 100,
    OS_DESKTOP_CURSOR_SIZE_MIN_PERCENT = 100,
    OS_DESKTOP_CURSOR_SIZE_MAX_PERCENT = 300,
};

enum {
    OS_DESKTOP_POINTER_SCROLL_DEFAULT_PERCENT = 100,
    OS_DESKTOP_POINTER_SCROLL_MIN_PERCENT = 50,
    OS_DESKTOP_POINTER_SCROLL_MAX_PERCENT = 200,
};

enum {
    OS_DESKTOP_POINTER_PRIMARY_LEFT = 0,
    OS_DESKTOP_POINTER_PRIMARY_RIGHT = 1,
};

enum {
    OS_DESKTOP_POINTER_DOUBLE_CLICK_DEFAULT_MS = 500,
    OS_DESKTOP_POINTER_DOUBLE_CLICK_MIN_MS = 250,
    OS_DESKTOP_POINTER_DOUBLE_CLICK_MAX_MS = 1000,
    OS_DESKTOP_POINTER_DOUBLE_CLICK_LEVEL_COUNT = 4,
};

enum {
    OS_DESKTOP_POINTER_STYLE_CLASSIC = 0,
    OS_DESKTOP_POINTER_STYLE_INVERTED = 1,
    OS_DESKTOP_POINTER_STYLE_DEFAULT = OS_DESKTOP_POINTER_STYLE_CLASSIC,
    OS_DESKTOP_POINTER_STYLE_COUNT = 2,
};

/* Opt-in pointer acceleration. OFF keeps the exact linear pointer-speed scale
 * and its fractional remainder. ON applies one bounded, speed-based factor
 * shared by both axes to the raw motion before the pointer-speed scale:
 * 1.0x at or below 1000 px/s, rising linearly to 2.0x at or above 5000 px/s.
 * Zero motion, zero elapsed time and non-monotonic timestamps use 1.0x. */
enum {
    OS_DESKTOP_POINTER_ACCELERATION_OFF = 0,
    OS_DESKTOP_POINTER_ACCELERATION_ON = 1,
    OS_DESKTOP_POINTER_ACCELERATION_DEFAULT =
        OS_DESKTOP_POINTER_ACCELERATION_OFF,
    OS_DESKTOP_POINTER_ACCELERATION_COUNT = 2,
};

enum {
    OS_DESKTOP_STATUS_OK = 0,
    OS_DESKTOP_STATUS_INVALID = 1,
    OS_DESKTOP_STATUS_STALE_SNAPSHOT = 2,
    OS_DESKTOP_STATUS_NOT_AUTHORIZED = 3,
    OS_DESKTOP_STATUS_NOT_FOUND = 4,
    OS_DESKTOP_STATUS_UNAVAILABLE = 5,
    OS_DESKTOP_STATUS_EXPIRED = 6,
    OS_DESKTOP_STATUS_CONFLICT = 7,
};

#define OS_DESKTOP_SNAPSHOT_MAGIC 0x44534331U /* DSC1 */

enum {
    OS_DESKTOP_SNAPSHOT_APPLICATIONS = 1,
    OS_DESKTOP_SNAPSHOT_WINDOWS = 2,
};

/* Snapshot version is OS_DESKTOP_SESSION_PROTOCOL_V2. Application action IDs,
 * labels, data types, and permission requests are declarative package
 * metadata; they do not grant authority or imply that the OS has dispatched
 * an action. Snapshot structs contain offsets, never process-local pointers. String
 * offsets address UTF-8 byte ranges inside [strings_offset,
 * strings_offset+strings_size); lengths exclude any terminator. Application
 * icon assets are tightly packed RGBA8 pixels; zero dimensions mean no icon.
 * For nonzero dimensions, icon_asset_length must equal width*height*4.
 * Readers must bounds-check every range and validate total_size. */
typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t kind;
    uint32_t header_size;
    uint32_t record_size;
    uint64_t generation;
    uint32_t record_count;
    uint32_t records_offset;
    uint32_t actions_count;
    uint32_t actions_offset;
    uint32_t data_types_count;
    uint32_t data_types_offset;
    uint32_t permissions_count;
    uint32_t permissions_offset;
    uint32_t strings_offset;
    uint32_t strings_size;
    uint32_t total_size;
    uint32_t reserved;
} os_desktop_snapshot_header_v2_t;

typedef struct {
    uint64_t entry_id;
    uint32_t app_id_offset;
    uint32_t app_id_length;
    uint32_t display_name_offset;
    uint32_t display_name_length;
    uint32_t icon_asset_offset;
    uint32_t icon_asset_length;
    uint32_t icon_width;
    uint32_t icon_height;
    uint32_t first_action;
    uint32_t action_count;
    uint32_t first_data_type;
    uint32_t data_type_count;
    uint32_t first_permission;
    uint32_t permission_count;
    /* Informational copy of OS_APP_CAPABILITY_* bits from boot policy.
     * Reading this snapshot does not grant those capabilities. */
    uint32_t flags;
    uint32_t reserved;
} os_desktop_app_record_v2_t;

typedef struct {
    uint32_t id_offset;
    uint32_t id_length;
    uint32_t label_offset;
    uint32_t label_length;
} os_desktop_action_record_v1_t;

typedef struct {
    uint32_t mime_offset;
    uint32_t mime_length;
} os_desktop_data_type_record_v1_t;

typedef struct {
    uint32_t name_offset;
    uint32_t name_length;
    uint32_t scope_offset;
    uint32_t scope_length;
    uint32_t reason_offset;
    uint32_t reason_length;
    uint32_t data_type_offset;
    uint32_t data_type_length;
} os_desktop_permission_request_record_v1_t;

typedef struct {
    uint64_t window_id;
    uint64_t app_instance_id;
    uint32_t title_offset;
    uint32_t title_length;
    int32_t x;
    int32_t y;
    uint32_t width;
    uint32_t height;
    uint32_t state_flags;
    uint32_t reserved;
} os_desktop_window_record_v1_t;

_Static_assert(sizeof(os_desktop_snapshot_header_v2_t) == 72,
               "desktop snapshot header layout changed");
_Static_assert(sizeof(os_desktop_app_record_v2_t) == 72,
               "desktop application record layout changed");
_Static_assert(sizeof(os_desktop_action_record_v1_t) == 16,
               "desktop action record layout changed");
_Static_assert(sizeof(os_desktop_data_type_record_v1_t) == 8,
               "desktop data-type record layout changed");
_Static_assert(sizeof(os_desktop_permission_request_record_v1_t) == 32,
               "desktop permission request layout changed");
_Static_assert(sizeof(os_desktop_window_record_v1_t) == 48,
               "desktop window record layout changed");

enum {
    OS_DESKTOP_WINDOW_ACTIVE = 1U << 0,
    OS_DESKTOP_WINDOW_MINIMIZED = 1U << 1,
    OS_DESKTOP_WINDOW_MAXIMIZED = 1U << 2,
    OS_DESKTOP_WINDOW_FULLSCREEN = 1U << 3,
    OS_DESKTOP_WINDOW_WORKSPACE_SHIFT = 4,
    OS_DESKTOP_WINDOW_WORKSPACE_MASK = 3U << OS_DESKTOP_WINDOW_WORKSPACE_SHIFT,
};

/* ipc_msg_t request fields:
 *   label   = OS_DESKTOP_SESSION_REQUEST_LABEL
 *   data[0] = OS_DESKTOP_OP_*
 *   GET_APP_CATALOG: no remaining arguments. The directory contains the
 *                    immutable boot rows followed by persisted OS-native
 *                    installed rows; callers must validate the generation.
 *   LAUNCH_APP: data[1] = catalog generation, data[2] = entry index. Installed
 *               rows launch with zero optional capabilities.
 *   GET_WINDOW_CATALOG: data[1]=data[2]=0 to request all compositor windows.
 *   TERMINATE_APP_INSTANCE: data[1] = window catalog generation,
 *                           data[2] = app instance ID. This force-terminates
 *                           one tracked app-manager instance and is available
 *                           only to the immutable Task Manager system app.
 *   ACTIVATE_WINDOW/CLOSE_WINDOW: data[1] = catalog generation,
 *                                 data[2] = opaque window ID
 *   GET_WORKSPACE_STATE: no remaining arguments
 *   GET_SHORTCUT: data[1] = binding slot, data[2] = 0.
 *   SET_SHORTCUT: data[1] = binding slot, data[2] = packed chord.
 *   RESET_SHORTCUTS: no remaining arguments.
 *   Shortcut operations require the trusted System Settings application.
 *   SWITCH_WORKSPACE: data[1] = window catalog generation,
 *                     data[2] = zero-based workspace ID
 *   MOVE_WINDOW_TO_NEXT_WORKSPACE: data[1] = window catalog generation,
 *                                  data[2] = opaque window ID
 *   GET_KEYBOARD_LAYOUT: no remaining arguments
 *   SET_KEYBOARD_LAYOUT: data[1] = OS_DESKTOP_KEYBOARD_LAYOUT_*
 *   GET_INPUT_LANGUAGE: data[1] = data[2] = 0. Settings only. Replies with the
 *                       active catalog index in data[1] and the active direct
 *                       layout in data[2].
 *   SET_INPUT_LANGUAGE: data[1] = language catalog index, data[2] = 0.
 *                       Settings only. Applies the locale's direct layout or
 *                       built-in IME engine, persists it, and replies with the
 *                       active catalog index in data[1] and layout in data[2].
 *   GET_KEYBOARD_REPEAT: no remaining arguments
 *   SET_KEYBOARD_REPEAT: data[1] = repeat rate in keys/second (0 disables
 *                        client-side repeat), data[2] = initial delay ms
 *   GET_POINTER_SPEED: no remaining arguments
 *   SET_POINTER_SPEED: data[1] = pointer motion scale in percent
 *   GET_CURSOR_SIZE: no remaining arguments
 *   SET_CURSOR_SIZE: data[1] = compositor-owned cursor size in percent
 *   GET_SCROLL_SPEED: no remaining arguments
 *   SET_SCROLL_SPEED: data[1] = wheel scale in percent (50..200)
 *   GET_PRIMARY_BUTTON: no remaining arguments
 *   SET_PRIMARY_BUTTON: data[1] = 0 left primary, 1 right primary
 *   GET_DOUBLE_CLICK_TIME: no remaining arguments, data[1] in milliseconds
 *   SET_DOUBLE_CLICK_TIME: data[1] = 250, 500, 750 or 1000 ms
 *   GET_POINTER_STYLE: no remaining arguments
 *   SET_POINTER_STYLE: data[1] = OS_DESKTOP_POINTER_STYLE_*
 *   GET_POINTER_ACCELERATION: no remaining arguments
 *   SET_POINTER_ACCELERATION: data[1] = OS_DESKTOP_POINTER_ACCELERATION_*
 *   GET_WINDOW_SNAP_DISTANCE: no arguments
 *   SET_WINDOW_SNAP_DISTANCE: data[1] = capture distance in pixels, 0 disables.
 *                            Settings only. Release distance is twice capture.
 *   GET_APP_PERMISSION: data[1] = app catalog generation,
 *                       data[2] = zero-based app catalog index
 *   SET_APP_PERMISSION: data[1] = app catalog generation,
 *                       data[2] = (granted user-managed permission mask <<
 *                                  32) | zero-based app catalog index
 *   OPEN_SAMPLE_TEXT: data[1]=data[2]=0. Available to the trusted Welcome
 *                     system app; asks the OS to resolve and open its built-in
 *                     text/plain sample using a declared handler.
 *   GET_STORAGE_STATE: data[1] = OS_DESKTOP_STORAGE_VOLUME_*, data[2] = 0.
 *                      Available to the trusted Settings app only.
 *   GET_DISPLAY_STATE: data[1]=data[2]=0. Available to trusted Settings only.
 *   GET_DISPLAY_MODE_INFO: data[1]=data[2]=0. Available to trusted Settings
 *                          only; requires a live ABI v2 output provider.
 *   GET_DISPLAY_MODE: data[1]=output_id/output_generation, data[2]=mode index.
 *                     Available to trusted Settings only.
 *   SET_DISPLAY_MODE: data[1]=output_id/output_generation, data[2]=mode index.
 *                     Available to trusted Settings only. A stale output
 *                     generation returns STALE_SNAPSHOT for re-enumeration.
 *   GET_WALLPAPER: data[1]=data[2]=0. Available to trusted Settings only.
 *   SET_WALLPAPER: data[1] = OS_DESKTOP_WALLPAPER_*, data[2] = 0.
 *                   Available to trusted Settings only.
 *   IMPORT_WALLPAPER_BMP: data[1] = exact payload byte length (54..8 MiB),
 *                         data[2] = 0, and a read/grant MemoryObject
 *                         capability with PRESENT (not MOVE). Accepts only
 *                         bounded, uncompressed 24-bit BMP. Available to
 *                         the trusted File Manager only.
 *   GET_DOCK_VISIBILITY: data[1]=data[2]=0. Available to trusted Settings.
 *   SET_DOCK_VISIBILITY: data[1]=0 (hidden) or 1 (visible), data[2]=0.
 *                        Available to trusted Settings only.
 *   OPEN_DATA_HANDLER: data[1] = OS_DESKTOP_DATA_TYPE_*, data[2] = exact
 *                      payload byte length (bounded by type); takes a read/grant
 *                      MemoryObject capability with PRESENT|MOVE. Available
 *                      to the trusted File Manager only.
 *   GET_DEFAULT_HANDLER: data[1] = data type, data[2] = 0. Settings only.
 *   SET_DEFAULT_HANDLER: data[1] = data type, data[2] = catalog entry ID or
 *                        zero to restore the catalog default. Settings only.
 *                        Replies return the effective handler in data[1].
 *   cap_handle is absent unless a future operation explicitly defines a
 *   capability-bearing payload.
 *
 * Reply fields:
 *   label   = OS_DESKTOP_SESSION_REPLY_LABEL
 *   GET/SET_DOCK_VISIBILITY: data[1] = 0 (hidden) or 1 (visible).
 *   data[0] = OS_DESKTOP_STATUS_*
 *   GET_*_CATALOG: data[1] = generation, data[2] = entry count, and a
 *                  read-only MemoryObject snapshot capability
 *   LAUNCH_APP: data[1] = opaque application instance ID,
 *               data[2] = initial window ID (0 if no window yet)
 *   window operations: data[1] = affected window ID
 *   GET_WORKSPACE_STATE and workspace operations: data[1] = current window
 *                  catalog generation, data[2] = active zero-based workspace
 *   keyboard layout operations: data[1] = active keyboard layout ID
 *   GET/SET_INPUT_LANGUAGE: data[1] = active 43-language catalog index,
 *                           data[2] = active keyboard layout ID
 *   Shortcut queries and changes return the packed chord in data[1].
 *   keyboard repeat operations: data[1] = repeat rate in keys/second,
 *                               data[2] = initial delay in milliseconds
 *   pointer speed operations: data[1] = pointer motion scale in percent
 *   pointer acceleration operations: data[1] = OS_DESKTOP_POINTER_ACCELERATION_*
 *   cursor size operations: data[1] = compositor-owned cursor size in percent
 *   GET_APP_PERMISSION: data[1] = granted user-managed permission mask,
 *                       data[2] = manifest-declared user-managed permission
 *                                 mask. Current bits are IPv4 connect/listen
 *                                 and bounded printer.submit.
 *   SET_APP_PERMISSION: data[1] = new granted user-managed permission mask
 *   OPEN_SAMPLE_TEXT: data[1]=launched App Manager instance ID
 *   GET_STORAGE_STATE: data[1] = total bytes, data[2] = available bytes;
 *                      UNAVAILABLE means the volume is not mounted or cannot
 *                      report valid capacity.
 *   GET_DISPLAY_STATE: data[1] = framebuffer width, data[2] = height.
 *   GET_DISPLAY_MODE_INFO: data[1]=output_id/output_generation;
 *                          data[2]=mode count in bits 63..32 and current
 *                          mode index in bits 31..0.
 *   GET_DISPLAY_MODE: data[1]=width in bits 63..32 and height in bits 31..0;
 *                     data[2]=refresh millihertz in bits 63..32 and mode
 *                     flags in bits 31..0. Zero refresh means unknown.
 *   SET_DISPLAY_MODE: data[1]=new output_id/output_generation;
 *                     data[2]=active mode index.
 *   wallpaper operations: data[1] = selected wallpaper preset ID;
 *                         GET_WALLPAPER data[2] packs wallpaper count in the
 *                         low 32 bits and custom-image-active (0 or 1) in
 *                         the high 32 bits.
 *   IMPORT_WALLPAPER_BMP: data[1] = current built-in preset ID,
 *                         data[2] = 1 after the custom image is activated.
 *   OPEN_DATA_HANDLER: data[1] = launched App Manager instance ID.
 *
 * App catalog generation is the immutable boot-catalog generation in its high
 * 32 bits and the App Manager installed-registry generation in its low 32
 * bits. A catalog without an App Manager uses the legacy boot generation.
 * App catalog snapshots are bounded to OS_DESKTOP_APP_CATALOG_MAX_BYTES.
 * The first OS_BUILTIN_APP_COUNT records are immutable boot entries; remaining
 * rows contain installed entry ID, app ID, and display name only, with flags,
 * actions, data types, and permission requests all zero. Installed metadata
 * does not grant capabilities. Catalog snapshots use
 * os_desktop_snapshot_header_v2_t. App record indices
 * refer to the app table; first_action and first_data_type index the matching
 * header tables. Window IDs and app instance IDs are opaque, generation-scoped
 * identifiers, not process handles. app_instance_id is zero when the
 * compositor cannot resolve the Wayland peer to an App Manager launch. A
 * snapshot consumer must not use IDs after a catalog generation changes. A
 * snapshot capability is read-only and remains valid only for that immutable
 * generation. In window records, bits selected by
 * OS_DESKTOP_WINDOW_WORKSPACE_MASK encode a zero-based workspace ID. Unknown
 * state flag bits must be ignored. The workspace operations are available
 * only to clients holding the trusted global Desktop Session endpoint;
 * MOVE_WINDOW_TO_NEXT_WORKSPACE moves the identified toplevel and its
 * transient group to the next workspace after the window's current one.
 * App permission operations are restricted to the trusted Settings app;
 * only manifest-declared user-managed permissions can be changed. Current
 * permissions are IPv4 network connect/listen and bounded printer.submit.
 * Revoking a permission terminates existing instances of that app before
 * returning. */

#endif
