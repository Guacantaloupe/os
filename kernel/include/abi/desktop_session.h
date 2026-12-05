#ifndef OS_ABI_DESKTOP_SESSION_H
#define OS_ABI_DESKTOP_SESSION_H

#include "ipc.h"
#include "os_app_catalog.h"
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
};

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

enum {
    OS_DESKTOP_KEYBOARD_LAYOUT_US = 0,
    OS_DESKTOP_KEYBOARD_LAYOUT_DVORAK = 1,
    OS_DESKTOP_KEYBOARD_LAYOUT_COUNT = 2,
};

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
    OS_DESKTOP_STATUS_OK = 0,
    OS_DESKTOP_STATUS_INVALID = 1,
    OS_DESKTOP_STATUS_STALE_SNAPSHOT = 2,
    OS_DESKTOP_STATUS_NOT_AUTHORIZED = 3,
    OS_DESKTOP_STATUS_NOT_FOUND = 4,
    OS_DESKTOP_STATUS_UNAVAILABLE = 5,
    OS_DESKTOP_STATUS_EXPIRED = 6,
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
 *   GET_APP_CATALOG: no remaining arguments
 *   LAUNCH_APP: data[1] = catalog generation, data[2] = entry index
 *   GET_WINDOW_CATALOG: data[1]=data[2]=0 to request all compositor windows.
 *   TERMINATE_APP_INSTANCE: data[1] = window catalog generation,
 *                           data[2] = app instance ID. This force-terminates
 *                           one tracked app-manager instance and is available
 *                           only to the immutable Task Manager system app.
 *   ACTIVATE_WINDOW/CLOSE_WINDOW: data[1] = catalog generation,
 *                                 data[2] = opaque window ID
 *   GET_WORKSPACE_STATE: no remaining arguments
 *   SWITCH_WORKSPACE: data[1] = window catalog generation,
 *                     data[2] = zero-based workspace ID
 *   MOVE_WINDOW_TO_NEXT_WORKSPACE: data[1] = window catalog generation,
 *                                  data[2] = opaque window ID
 *   GET_KEYBOARD_LAYOUT: no remaining arguments
 *   SET_KEYBOARD_LAYOUT: data[1] = OS_DESKTOP_KEYBOARD_LAYOUT_*
 *   GET_KEYBOARD_REPEAT: no remaining arguments
 *   SET_KEYBOARD_REPEAT: data[1] = repeat rate in keys/second (0 disables
 *                        client-side repeat), data[2] = initial delay ms
 *   GET_POINTER_SPEED: no remaining arguments
 *   SET_POINTER_SPEED: data[1] = pointer motion scale in percent
 *   GET_CURSOR_SIZE: no remaining arguments
 *   SET_CURSOR_SIZE: data[1] = compositor-owned cursor size in percent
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
 *   GET_WALLPAPER: data[1]=data[2]=0. Available to trusted Settings only.
 *   SET_WALLPAPER: data[1] = OS_DESKTOP_WALLPAPER_*, data[2] = 0.
 *                   Available to trusted Settings only.
 *   GET_DOCK_VISIBILITY: data[1]=data[2]=0. Available to trusted Settings.
 *   SET_DOCK_VISIBILITY: data[1]=0 (hidden) or 1 (visible), data[2]=0.
 *                        Available to trusted Settings only.
 *   OPEN_DATA_HANDLER: data[1] = OS_DESKTOP_DATA_TYPE_*, data[2] = exact
 *                      payload byte length (1..4096); takes a read/grant
 *                      MemoryObject capability with PRESENT|MOVE. Available
 *                      to the trusted File Manager only.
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
 *   keyboard repeat operations: data[1] = repeat rate in keys/second,
 *                               data[2] = initial delay in milliseconds
 *   pointer speed operations: data[1] = pointer motion scale in percent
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
 *   wallpaper operations: data[1] = selected wallpaper preset ID.
 *   OPEN_DATA_HANDLER: data[1] = launched App Manager instance ID.
 *
 * Catalog snapshots use os_desktop_snapshot_header_v2_t. App record indices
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
