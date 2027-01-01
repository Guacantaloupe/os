#ifndef OS_ABI_OS_APP_CATALOG_H
#define OS_ABI_OS_APP_CATALOG_H

#include <stdint.h>

/* IDs are stable within the immutable boot catalog. Adding installed apps
 * requires a versioned package/catalog service, not new kernel privileges. */
enum {
    OS_APP_ENTRY_WELCOME = 1,
    OS_APP_ENTRY_SETTINGS = 3,
    OS_APP_ENTRY_CLIPBOARD_EXAMPLE = 4,
    OS_APP_ENTRY_TEXT_VIEWER = 5,
    OS_APP_ENTRY_FILE_MANAGER = 6,
    OS_APP_ENTRY_CLOCK = 7,
    OS_APP_ENTRY_TASK_MANAGER = 8,
    OS_APP_ENTRY_TERMINAL = 9,
    OS_APP_ENTRY_NOTIFICATION_CENTER = 10,
    OS_APP_ENTRY_IMAGE_VIEWER = 11,
};

/* Bounded, read-only data passed to declared open handlers. */
#define OS_APP_DATA_TEXT_MAX_BYTES 4096U
#define OS_APP_DATA_BMP_MAX_BYTES (8U * 1024U * 1024U)

/* System services share the immutable launch catalog, but are kept out of the
 * user-visible application list. Keep the high bit set to avoid app ID clashes. */
#define OS_SERVICE_ENTRY_WAYLAND_INPUT_METHOD 0x8000000000000001ULL

enum {
    OS_APP_CAPABILITY_DRIVER_CONTROL = 1U << 0,
    /* Grants catalogued OS system apps authority over desktop-session actions. */
    OS_APP_CAPABILITY_DESKTOP_CONTROL = 1U << 1,
    /* Grants access to the OS input-method seat and keyboard-grab protocol. */
    OS_APP_CAPABILITY_INPUT_METHOD = 1U << 2,
    /* Allows a Linux ABI application to initiate IPv4 connections. */
    OS_APP_CAPABILITY_NETWORK_CONNECT = 1U << 3,
    /* Allows a Linux ABI application to bind/listen/accept IPv4 sockets. */
    OS_APP_CAPABILITY_NETWORK_LISTEN = 1U << 4,
    /* Allows bounded print-job submission to the OS printing service. */
    OS_APP_CAPABILITY_PRINTER_SUBMIT = 1U << 5,
    /* Grants the built-in File Manager read-only /ext and /data roots. */
    OS_APP_CAPABILITY_FILE_BROWSE = 1U << 6,
    /* Lets File Manager hand one bounded data object to the desktop broker. */
    OS_APP_CAPABILITY_FILE_DATA_HANDOFF = 1U << 7,
    /* Lets the built-in Clock read the system time display preference only. */
    OS_APP_CAPABILITY_TIME_FORMAT_READ = 1U << 8,
    OS_APP_CAPABILITY_APPEARANCE_READ = 1U << 11,
    /* Allows a Linux ABI application to post bounded desktop notifications. */
    OS_APP_CAPABILITY_NOTIFICATION_SEND = 1U << 9,
    /* Allows bounded raw transfers to unbound USB interfaces. */
    OS_APP_CAPABILITY_USB_ACCESS = 1U << 10,
    OS_APP_CAPABILITY_USER_MANAGED_MASK =
        OS_APP_CAPABILITY_NETWORK_CONNECT |
        OS_APP_CAPABILITY_NETWORK_LISTEN |
        OS_APP_CAPABILITY_PRINTER_SUBMIT |
        OS_APP_CAPABILITY_NOTIFICATION_SEND |
        OS_APP_CAPABILITY_USB_ACCESS,
};

enum {
    OS_APP_RUNTIME_OS_NATIVE_ELF = 1,
    OS_APP_RUNTIME_LINUX_ELF = 2,
};

typedef struct {
    const char *id;
    const char *label;
} os_app_action_v1_t;

typedef struct {
    const char *name;
    const char *scope;
    const char *reason;
    const char *data_type;
} os_app_permission_request_v1_t;

static const os_app_permission_request_v1_t os_usb_access_permissions[] = {
    {"usb.device-access", "all-connected-unbound-interfaces",
     "Enumerate USB devices and transfer data through unbound interfaces",
     NULL},
};

typedef struct {
    uint64_t entry_id;
    const char *application_id;
    const char *display_name;
    const char *module_tag;
    /* Optional VFS image path; the kernel verifies it against module_tag. */
    const char *image_path;
    const char *execfn;
    const char *thread_name;
    uint32_t runtime;
    /* Kernel-granted authority declared by the immutable system catalog. */
    uint32_t capability_flags;
    /* Declarative actions/data interfaces from app metadata; they grant no
     * authority. Kernel capability_flags remain a separate system policy. */
    const os_app_action_v1_t *actions;
    uint32_t action_count;
    const char *const *data_types;
    uint32_t data_type_count;
    /* Package requests are descriptive only; they do not grant capabilities. */
    const os_app_permission_request_v1_t *requested_permissions;
    uint32_t requested_permission_count;
} os_builtin_app_entry_v1_t;

#include "os_app_catalog_generated.h"

#define OS_APP_CATALOG_GENERATION_V1 15ULL

/* Optional immutable launch policy associated with a boot-catalog entry.
 * Keeping it in a separate catalog preserves the V1 entry macro ABI used by
 * user-space catalog consumers. A policy only affects boot-verified entries;
 * installed package records cannot supply these fields. */
#define OS_APP_LAUNCH_ARG_COUNT_MAX 16U
#define OS_APP_LAUNCH_ENV_COUNT_MAX 16U
#define OS_APP_LAUNCH_STRING_MAX 256U
#define OS_APP_LAUNCH_TOTAL_BYTES_MAX 4096U
#define OS_APP_LAUNCH_VFS_ROOT_COUNT_MAX 8U

typedef struct {
    uint64_t entry_id;
    const char *const *extra_argv;
    uint32_t extra_argc;
    const char *const *extra_envp;
    uint32_t extra_envc;
    const char *const *read_roots;
    uint32_t read_root_count;
    const char *const *exec_roots;
    uint32_t exec_root_count;
    const char *const *write_roots;
    uint32_t write_root_count;
} os_builtin_app_launch_policy_v1_t;

/* Add only trusted, built-in applications here. The zero sentinel keeps an
 * empty policy catalog valid C and grants no additional arguments or roots.
 *
 * The input-method service is launched through the immutable service catalog.
 * It needs to read the staged IME dictionaries and the shared language
 * selection from /data/system, and to own its per-user dictionary under
 * /data/system/ime.  Grant only those roots (plus the mlibc runtime at /lib);
 * no other application receives these paths. */
#define OS_BUILTIN_APP_LAUNCH_POLICY_CATALOG_V1(ENTRY) \
    ENTRY(OS_SERVICE_ENTRY_WAYLAND_INPUT_METHOD, NULL, 0U, NULL, 0U, \
          ((const char *const []){"/lib", "/data/system", "/ext/system"}), 3U, \
          ((const char *const []){"/lib"}), 1U, \
          ((const char *const []){"/data/system/ime", "/ext/system/ime"}), 2U)

/* Keep the launch registry and the compositor's user-visible catalog derived
 * from the same boot-verified entries. The generated package entries come
 * from verified manifests, but remain immutable boot entries, not installs. */
#define OS_BUILTIN_APP_CATALOG_V1(ENTRY) \
    ENTRY(OS_APP_ENTRY_WELCOME, "org.os.system.welcome", "Welcome", \
          "user:os-wayland-welcome", NULL, "/system/apps/welcome", \
          "wayland-welcome-launched", OS_APP_RUNTIME_LINUX_ELF, \
          OS_APP_CAPABILITY_DESKTOP_CONTROL, NULL, 0U, NULL, 0U, \
          NULL, 0U) \
    OS_GENERATED_OSAPP_CATALOG_V1(ENTRY) \
    ENTRY(OS_APP_ENTRY_SETTINGS, "org.os.system.settings", "Settings", \
          "user:os-wayland-welcome", NULL, "/system/apps/settings", \
          "os-settings", OS_APP_RUNTIME_LINUX_ELF, \
          OS_APP_CAPABILITY_DRIVER_CONTROL | \
              OS_APP_CAPABILITY_DESKTOP_CONTROL, NULL, 0U, NULL, 0U, \
          NULL, 0U) \
    ENTRY(OS_APP_ENTRY_CLIPBOARD_EXAMPLE, "org.os.example.clipboard", \
          "Clipboard Example", "user:os-wayland-welcome", NULL, \
          "/system/apps/clipboard-example", "os-clipboard-example", \
          OS_APP_RUNTIME_LINUX_ELF, OS_APP_CAPABILITY_APPEARANCE_READ, \
          NULL, 0U, NULL, 0U, os_clipboard_example_permissions, 1U) \
    ENTRY(OS_APP_ENTRY_TEXT_VIEWER, "org.os.system.text-viewer", \
          "Text Viewer", "user:os-wayland-welcome", NULL, \
          "/system/apps/text-viewer", "os-text-viewer", \
          OS_APP_RUNTIME_LINUX_ELF, OS_APP_CAPABILITY_APPEARANCE_READ, \
          os_text_viewer_actions, 1U, os_text_viewer_data_types, 1U, \
          NULL, 0U) \
    ENTRY(OS_APP_ENTRY_FILE_MANAGER, "org.os.system.file-manager", \
          "File Manager", "user:os-wayland-welcome", NULL, \
          "/system/apps/file-manager", "os-file-manager", \
          OS_APP_RUNTIME_LINUX_ELF, \
          OS_APP_CAPABILITY_FILE_BROWSE | \
              OS_APP_CAPABILITY_DESKTOP_CONTROL | \
              OS_APP_CAPABILITY_FILE_DATA_HANDOFF, \
          NULL, 0U, NULL, 0U, NULL, 0U) \
    ENTRY(OS_APP_ENTRY_CLOCK, "org.os.system.clock", "Clock", \
          "user:os-wayland-welcome", NULL, "/system/apps/clock", \
          "os-clock", OS_APP_RUNTIME_LINUX_ELF, \
          OS_APP_CAPABILITY_TIME_FORMAT_READ, NULL, 0U, NULL, 0U, \
          NULL, 0U) \
    ENTRY(OS_APP_ENTRY_TASK_MANAGER, "org.os.system.task-manager", \
          "Task Manager", "user:os-wayland-welcome", NULL, \
          "/system/apps/task-manager", "os-task-manager", \
          OS_APP_RUNTIME_LINUX_ELF, OS_APP_CAPABILITY_DESKTOP_CONTROL, \
          NULL, 0U, NULL, 0U, NULL, 0U) \
    ENTRY(OS_APP_ENTRY_TERMINAL, "org.os.system.terminal", "Terminal", \
          "user:os-wayland-welcome", NULL, "/system/apps/terminal", \
          "os-terminal", OS_APP_RUNTIME_LINUX_ELF, \
          OS_APP_CAPABILITY_DESKTOP_CONTROL, NULL, 0U, NULL, 0U, \
          NULL, 0U) \
    ENTRY(OS_APP_ENTRY_NOTIFICATION_CENTER, \
          "org.os.system.notification-center", "Notification Center", \
          "user:os-wayland-welcome", NULL, \
          "/system/apps/notification-center", "os-notification-center", \
          OS_APP_RUNTIME_LINUX_ELF, OS_APP_CAPABILITY_DESKTOP_CONTROL, \
          NULL, 0U, NULL, 0U, NULL, 0U) \
    ENTRY(OS_APP_ENTRY_IMAGE_VIEWER, "org.os.system.image-viewer", "Image Viewer", \
          "user:os-wayland-welcome", NULL, "/system/apps/image-viewer", \
          "os-image-viewer", OS_APP_RUNTIME_LINUX_ELF, \
          OS_APP_CAPABILITY_APPEARANCE_READ, \
          os_image_viewer_actions, 1U, os_image_viewer_data_types, 1U, NULL, 0U)

static const os_app_action_v1_t os_text_viewer_actions[] = {
    {"open", "Open"},
};
static const char *const os_text_viewer_data_types[] = {"text/plain"};
static const os_app_action_v1_t os_image_viewer_actions[] = {{"open", "Open"}};
static const char *const os_image_viewer_data_types[] = {"image/bmp"};
static const os_app_permission_request_v1_t
    os_clipboard_example_permissions[] = {
        {"notifications.send", "system-policy",
         "Show notification messages", NULL},
    };

#define OS_BUILTIN_SERVICE_CATALOG_V1(ENTRY) \
    ENTRY(OS_SERVICE_ENTRY_WAYLAND_INPUT_METHOD, \
          "org.os.system.input-method", "System Input Method", \
          "user:os-wayland-input-method", NULL, \
          "/system/services/input-method", "os-wayland-input-method", \
          OS_APP_RUNTIME_LINUX_ELF, OS_APP_CAPABILITY_INPUT_METHOD, \
          NULL, 0U, NULL, 0U, NULL, 0U)

#endif
