#ifndef OS_SETTINGS_UI_MODEL_H
#define OS_SETTINGS_UI_MODEL_H

/*
 * Android-Settings-inspired information architecture for the OS Settings app.
 *
 * The legacy Settings renderer used a flat 50-category directory with seven
 * rows per page at a 320x180 design size.  This model keeps the category
 * table that legacy code still reads (name/description/page) and adds the
 * modern metadata: title case labels, Android-style groups, availability,
 * panel identity, icon identity and colour.  It is header-only and has no
 * libc dependencies beyond the compiler, so the app and host tests share it.
 *
 * Category order is part of the legacy contract: compact-mode tests select
 * entries by keyboard position.  Do not reorder the table.  Navigation order
 * is a separate array that groups the same indices for the modern UI.
 */

#include <stdint.h>
#include <stddef.h>

/* Legacy page identity.  Compact mode and the Settings services depend on
 * these numbers; modern panels are a separate presentation layer. */
enum {
    SETTINGS_PAGE_DRIVERS = 0,
    SETTINGS_PAGE_APPS = 1,
    SETTINGS_PAGE_DESKTOP = 2,
    SETTINGS_PAGE_STORAGE = 3,
    SETTINGS_PAGE_SYSTEM_INFO = 4,
    SETTINGS_PAGE_WALLPAPER = 5,
    SETTINGS_PAGE_DOCK = 6,
    SETTINGS_PAGE_DATE_TIME = 7,
    SETTINGS_PAGE_SIDELOAD = 8,
    SETTINGS_PAGE_DISPLAY = 9,
    SETTINGS_PAGE_AUDIO = 10,
    SETTINGS_PAGE_SHORTCUTS = 11,
    SETTINGS_PAGE_WINDOW_BEHAVIOR = 12,
    SETTINGS_PAGE_SESSION_PASSWORD = 13,
    SETTINGS_PAGE_DEFAULT_APPS = 14,
    SETTINGS_PAGE_COLOR = 15,
    SETTINGS_PAGE_THEME = 16,
    SETTINGS_PAGE_LANGUAGE = 17,
    SETTINGS_PAGE_INPUT_METHOD = 18,
    SETTINGS_PAGE_UNIMPLEMENTED = 0xff,
    SETTINGS_CATEGORY_VISIBLE_COUNT = 7,
};

typedef enum {
    OS_SETTINGS_STATUS_PARTIAL = 0,
    OS_SETTINGS_STATUS_AVAILABLE = 1,
    OS_SETTINGS_STATUS_UNAVAILABLE = 2,
} os_settings_status_t;

typedef enum {
    OS_SETTINGS_PANEL_NONE = 0,
    OS_SETTINGS_PANEL_DISPLAY,
    OS_SETTINGS_PANEL_THEME,
    OS_SETTINGS_PANEL_WALLPAPER,
    OS_SETTINGS_PANEL_COLOR,
    OS_SETTINGS_PANEL_DOCK,
    OS_SETTINGS_PANEL_SOUND,
    OS_SETTINGS_PANEL_MOUSE,
    OS_SETTINGS_PANEL_KEYBOARD,
    OS_SETTINGS_PANEL_ACCESSIBILITY,
    OS_SETTINGS_PANEL_WINDOW,
    OS_SETTINGS_PANEL_DATE_TIME,
    OS_SETTINGS_PANEL_STORAGE,
    OS_SETTINGS_PANEL_SYSTEM_INFO,
    OS_SETTINGS_PANEL_DRIVERS,
    OS_SETTINGS_PANEL_APPS,
    OS_SETTINGS_PANEL_SIDELOAD,
    OS_SETTINGS_PANEL_DEFAULT_APPS,
    OS_SETTINGS_PANEL_SHORTCUTS,
    OS_SETTINGS_PANEL_SESSION_PASSWORD,
    OS_SETTINGS_PANEL_LANGUAGE,
    OS_SETTINGS_PANEL_INPUT_METHOD,
} os_settings_panel_t;

/* Android-style groups, ordered from connectivity through system. */
typedef enum {
    OS_SETTINGS_GROUP_NETWORK = 0,
    OS_SETTINGS_GROUP_CONNECTED,
    OS_SETTINGS_GROUP_APPS,
    OS_SETTINGS_GROUP_DISPLAY,
    OS_SETTINGS_GROUP_SOUND,
    OS_SETTINGS_GROUP_INPUT,
    OS_SETTINGS_GROUP_TIME,
    OS_SETTINGS_GROUP_PRIVACY,
    OS_SETTINGS_GROUP_POWER,
    OS_SETTINGS_GROUP_STORAGE,
    OS_SETTINGS_GROUP_SYSTEM,
    OS_SETTINGS_GROUP_COUNT,
} os_settings_group_t;

/* Which part of the shared application-permission page a category shows. */
enum {
    OS_SETTINGS_FOCUS_NONE = 0,
    OS_SETTINGS_FOCUS_NETWORK = 1U << 0,
    OS_SETTINGS_FOCUS_PRINTER = 1U << 1,
    OS_SETTINGS_FOCUS_NOTIFICATIONS = 1U << 2,
    OS_SETTINGS_FOCUS_CLIPBOARD = 1U << 3,
    OS_SETTINGS_FOCUS_PERMISSIONS = 1U << 4,
};

/* Simple monochrome pictograms painted inside a coloured rounded tile. */
typedef enum {
    OS_SETTINGS_ICON_MONITOR = 0,
    OS_SETTINGS_ICON_DISPLAYS,
    OS_SETTINGS_ICON_FONT,
    OS_SETTINGS_ICON_WINDOW,
    OS_SETTINGS_ICON_IMAGE,
    OS_SETTINGS_ICON_PALETTE,
    OS_SETTINGS_ICON_DOCK,
    OS_SETTINGS_ICON_BELL,
    OS_SETTINGS_ICON_CLIPBOARD,
    OS_SETTINGS_ICON_SPEAKER,
    OS_SETTINGS_ICON_GLOBE,
    OS_SETTINGS_ICON_WIFI,
    OS_SETTINGS_ICON_BLUETOOTH,
    OS_SETTINGS_ICON_PRINTER,
    OS_SETTINGS_ICON_USB,
    OS_SETTINGS_ICON_MOUSE,
    OS_SETTINGS_ICON_KEYBOARD,
    OS_SETTINGS_ICON_TOUCH,
    OS_SETTINGS_ICON_PEN,
    OS_SETTINGS_ICON_LANGUAGE,
    OS_SETTINGS_ICON_CLOCK,
    OS_SETTINGS_ICON_POWER,
    OS_SETTINGS_ICON_BATTERY,
    OS_SETTINGS_ICON_MOON,
    OS_SETTINGS_ICON_STORAGE,
    OS_SETTINGS_ICON_APPS,
    OS_SETTINGS_ICON_INSTALL,
    OS_SETTINGS_ICON_LINK,
    OS_SETTINGS_ICON_PLAY,
    OS_SETTINGS_ICON_UPDATE,
    OS_SETTINGS_ICON_SHIELD,
    OS_SETTINGS_ICON_ACCESS,
    OS_SETTINGS_ICON_BACKUP,
    OS_SETTINGS_ICON_RECOVERY,
    OS_SETTINGS_ICON_INFO,
    OS_SETTINGS_ICON_CHIP,
    OS_SETTINGS_ICON_LOCK,
    OS_SETTINGS_ICON_KEY,
    OS_SETTINGS_ICON_COUNT,
} os_settings_icon_t;

/* Tile colours: the same hue families Android Settings uses, tuned to work
 * against both Fluent 2 light and dark surfaces. */
#define OS_SETTINGS_COLOR_BLUE 0xff2b7bd6U
#define OS_SETTINGS_COLOR_TEAL 0xff0f8a8aU
#define OS_SETTINGS_COLOR_PURPLE 0xff7a5cc4U
#define OS_SETTINGS_COLOR_MAGENTA 0xffb23b78U
#define OS_SETTINGS_COLOR_AMBER 0xffc56a00U
#define OS_SETTINGS_COLOR_RED 0xffc0353bU
#define OS_SETTINGS_COLOR_GREEN 0xff2f8f4eU
#define OS_SETTINGS_COLOR_INDIGO 0xff4054b2U
#define OS_SETTINGS_COLOR_CYAN 0xff0a7ea4U
#define OS_SETTINGS_COLOR_BROWN 0xff8a5a2bU
#define OS_SETTINGS_COLOR_SLATE 0xff5f6368U
#define OS_SETTINGS_COLOR_LIME 0xff5f8f2fU

typedef struct {
    const char *name;        /* legacy upper-case search name */
    const char *description; /* honest availability description */
    uint8_t page;            /* legacy page */
    const char *title;       /* modern title-case label */
    uint8_t group;
    uint8_t panel;
    uint8_t status;
    uint8_t focus;
    uint8_t icon;
    uint32_t icon_color;
} os_settings_category_t;

static const char *const g_os_settings_group_titles[OS_SETTINGS_GROUP_COUNT] = {
    "Network and internet",
    "Connected devices",
    "Apps",
    "Display and wallpapers",
    "Sound",
    "Input and accessibility",
    "Time and language",
    "Privacy and security",
    "Power",
    "Storage",
    "System",
};

#define OS_SETTINGS_CATEGORY_ENTRY(name_, title_, description_, page_, group_, \
                                   panel_, focus_, icon_, color_)             \
    { name_, description_, page_, title_, group_, panel_,                     \
      ((page_) == SETTINGS_PAGE_UNIMPLEMENTED                                   \
           ? OS_SETTINGS_STATUS_UNAVAILABLE                                     \
           : OS_SETTINGS_STATUS_PARTIAL),                                       \
      focus_, icon_, color_ }

/* Original order is preserved.  The compact-mode keyboard tests address
 * categories by index. */
static const os_settings_category_t g_settings_categories[] = {
    OS_SETTINGS_CATEGORY_ENTRY("DISPLAY", "Display",
        "Choose the mode used by the active display output.",
        SETTINGS_PAGE_DISPLAY, OS_SETTINGS_GROUP_DISPLAY,
        OS_SETTINGS_PANEL_DISPLAY, 0, OS_SETTINGS_ICON_MONITOR,
        OS_SETTINGS_COLOR_BLUE),
    OS_SETTINGS_CATEGORY_ENTRY("MULTI DISPLAY", "Multiple displays",
        "Arrange displays, choose a primary output and handle hotplug.",
        SETTINGS_PAGE_UNIMPLEMENTED, OS_SETTINGS_GROUP_DISPLAY,
        OS_SETTINGS_PANEL_NONE, 0, OS_SETTINGS_ICON_DISPLAYS,
        OS_SETTINGS_COLOR_BLUE),
    OS_SETTINGS_CATEGORY_ENTRY("RESOLUTION RATE", "Resolution and refresh rate",
        "Review the resolution and refresh modes offered by the active output.",
        SETTINGS_PAGE_DISPLAY, OS_SETTINGS_GROUP_DISPLAY,
        OS_SETTINGS_PANEL_DISPLAY, 0, OS_SETTINGS_ICON_DISPLAYS,
        OS_SETTINGS_COLOR_BLUE),
    OS_SETTINGS_CATEGORY_ENTRY("FONTS", "Fonts",
        "Install fonts and choose families and rendering preferences.",
        SETTINGS_PAGE_UNIMPLEMENTED, OS_SETTINGS_GROUP_DISPLAY,
        OS_SETTINGS_PANEL_NONE, 0, OS_SETTINGS_ICON_FONT,
        OS_SETTINGS_COLOR_PURPLE),
    OS_SETTINGS_CATEGORY_ENTRY("THEME", "Theme",
        "Choose the window style and light or dark appearance.",
        SETTINGS_PAGE_THEME, OS_SETTINGS_GROUP_DISPLAY,
        OS_SETTINGS_PANEL_THEME, 0, OS_SETTINGS_ICON_WINDOW,
        OS_SETTINGS_COLOR_PURPLE),
    OS_SETTINGS_CATEGORY_ENTRY("WALLPAPER", "Wallpaper",
        "Choose a built-in background. Import a 24-bit BMP from File Manager "
        "for a custom image.",
        SETTINGS_PAGE_WALLPAPER, OS_SETTINGS_GROUP_DISPLAY,
        OS_SETTINGS_PANEL_WALLPAPER, 0, OS_SETTINGS_ICON_IMAGE,
        OS_SETTINGS_COLOR_TEAL),
    OS_SETTINGS_CATEGORY_ENTRY("COLOR", "Accent color",
        "Choose the desktop accent color used by system windows and controls.",
        SETTINGS_PAGE_COLOR, OS_SETTINGS_GROUP_DISPLAY,
        OS_SETTINGS_PANEL_COLOR, 0, OS_SETTINGS_ICON_PALETTE,
        OS_SETTINGS_COLOR_MAGENTA),
    OS_SETTINGS_CATEGORY_ENTRY("WINDOW BEHAVIOR", "Window behavior",
        "Switch workspaces, select a window and move it to another workspace.",
        SETTINGS_PAGE_WINDOW_BEHAVIOR, OS_SETTINGS_GROUP_DISPLAY,
        OS_SETTINGS_PANEL_WINDOW, 0, OS_SETTINGS_ICON_WINDOW,
        OS_SETTINGS_COLOR_INDIGO),
    OS_SETTINGS_CATEGORY_ENTRY("TASKBAR", "Taskbar",
        "Show or hide the taskbar and enable automatic hiding.",
        SETTINGS_PAGE_DOCK, OS_SETTINGS_GROUP_DISPLAY,
        OS_SETTINGS_PANEL_DOCK, 0, OS_SETTINGS_ICON_DOCK,
        OS_SETTINGS_COLOR_INDIGO),
    OS_SETTINGS_CATEGORY_ENTRY("NOTIFICATIONS", "Notifications",
        "Review notification history in Notification Center and manage "
        "notification permission for apps.",
        SETTINGS_PAGE_APPS, OS_SETTINGS_GROUP_APPS,
        OS_SETTINGS_PANEL_APPS, OS_SETTINGS_FOCUS_NOTIFICATIONS,
        OS_SETTINGS_ICON_BELL, OS_SETTINGS_COLOR_AMBER),
    OS_SETTINGS_CATEGORY_ENTRY("CLIPBOARD", "Clipboard",
        "Clear the current selections and check the clipboard service. "
        "History and retention are unavailable.",
        SETTINGS_PAGE_APPS, OS_SETTINGS_GROUP_PRIVACY,
        OS_SETTINGS_PANEL_APPS, OS_SETTINGS_FOCUS_CLIPBOARD,
        OS_SETTINGS_ICON_CLIPBOARD, OS_SETTINGS_COLOR_SLATE),
    OS_SETTINGS_CATEGORY_ENTRY("AUDIO", "Sound",
        "Set the test-tone volume and check the audio output. Application "
        "mixing is unavailable.",
        SETTINGS_PAGE_AUDIO, OS_SETTINGS_GROUP_SOUND,
        OS_SETTINGS_PANEL_SOUND, 0, OS_SETTINGS_ICON_SPEAKER,
        OS_SETTINGS_COLOR_RED),
    OS_SETTINGS_CATEGORY_ENTRY("NETWORK", "App network access",
        "Manage app IPv4 connect and listen permissions. Interface "
        "configuration is unavailable.",
        SETTINGS_PAGE_APPS, OS_SETTINGS_GROUP_PRIVACY,
        OS_SETTINGS_PANEL_APPS, OS_SETTINGS_FOCUS_NETWORK,
        OS_SETTINGS_ICON_GLOBE, OS_SETTINGS_COLOR_BLUE),
    OS_SETTINGS_CATEGORY_ENTRY("WI FI", "Wi-Fi",
        "Scan for wireless networks, manage credentials and connect.",
        SETTINGS_PAGE_UNIMPLEMENTED, OS_SETTINGS_GROUP_NETWORK,
        OS_SETTINGS_PANEL_NONE, 0, OS_SETTINGS_ICON_WIFI,
        OS_SETTINGS_COLOR_BLUE),
    OS_SETTINGS_CATEGORY_ENTRY("ETHERNET", "Ethernet",
        "View the wired link, addresses and routes.",
        SETTINGS_PAGE_UNIMPLEMENTED, OS_SETTINGS_GROUP_NETWORK,
        OS_SETTINGS_PANEL_NONE, 0, OS_SETTINGS_ICON_GLOBE,
        OS_SETTINGS_COLOR_BLUE),
    OS_SETTINGS_CATEGORY_ENTRY("BLUETOOTH", "Bluetooth",
        "Pair Bluetooth devices and manage their permissions.",
        SETTINGS_PAGE_UNIMPLEMENTED, OS_SETTINGS_GROUP_CONNECTED,
        OS_SETTINGS_PANEL_NONE, 0, OS_SETTINGS_ICON_BLUETOOTH,
        OS_SETTINGS_COLOR_BLUE),
    OS_SETTINGS_CATEGORY_ENTRY("VPN", "VPN",
        "Configure VPN connections and protect stored credentials.",
        SETTINGS_PAGE_UNIMPLEMENTED, OS_SETTINGS_GROUP_NETWORK,
        OS_SETTINGS_PANEL_NONE, 0, OS_SETTINGS_ICON_LOCK,
        OS_SETTINGS_COLOR_INDIGO),
    OS_SETTINGS_CATEGORY_ENTRY("PROXY", "Proxy",
        "Set system proxy endpoints and app policy.",
        SETTINGS_PAGE_UNIMPLEMENTED, OS_SETTINGS_GROUP_NETWORK,
        OS_SETTINGS_PANEL_NONE, 0, OS_SETTINGS_ICON_GLOBE,
        OS_SETTINGS_COLOR_SLATE),
    OS_SETTINGS_CATEGORY_ENTRY("DNS", "DNS",
        "Configure resolver addresses, search domains and policy.",
        SETTINGS_PAGE_UNIMPLEMENTED, OS_SETTINGS_GROUP_NETWORK,
        OS_SETTINGS_PANEL_NONE, 0, OS_SETTINGS_ICON_GLOBE,
        OS_SETTINGS_COLOR_CYAN),
    OS_SETTINGS_CATEGORY_ENTRY("FIREWALL", "Firewall",
        "Review and change system traffic rules.",
        SETTINGS_PAGE_UNIMPLEMENTED, OS_SETTINGS_GROUP_NETWORK,
        OS_SETTINGS_PANEL_NONE, 0, OS_SETTINGS_ICON_SHIELD,
        OS_SETTINGS_COLOR_RED),
    OS_SETTINGS_CATEGORY_ENTRY("ACCOUNT PERMISSIONS", "App permissions",
        "Review app permissions. User accounts and roles are unavailable.",
        SETTINGS_PAGE_APPS, OS_SETTINGS_GROUP_PRIVACY,
        OS_SETTINGS_PANEL_APPS, OS_SETTINGS_FOCUS_PERMISSIONS,
        OS_SETTINGS_ICON_SHIELD, OS_SETTINGS_COLOR_RED),
    OS_SETTINGS_CATEGORY_ENTRY("MOUSE", "Mouse",
        "Adjust pointer speed, acceleration, scrolling, primary button, "
        "double-click time, style and cursor size.",
        SETTINGS_PAGE_DESKTOP, OS_SETTINGS_GROUP_INPUT,
        OS_SETTINGS_PANEL_MOUSE, 0, OS_SETTINGS_ICON_MOUSE,
        OS_SETTINGS_COLOR_GREEN),
    OS_SETTINGS_CATEGORY_ENTRY("KEYBOARD", "Keyboard",
        "Choose the legacy US or Dvorak layout and the key-repeat profile; "
        "the Language page selects all 39 layouts.",
        SETTINGS_PAGE_DESKTOP, OS_SETTINGS_GROUP_INPUT,
        OS_SETTINGS_PANEL_KEYBOARD, 0, OS_SETTINGS_ICON_KEYBOARD,
        OS_SETTINGS_COLOR_CYAN),
    OS_SETTINGS_CATEGORY_ENTRY("TOUCHPAD", "Touchpad",
        "Configure gestures, speed, click and palm rejection.",
        SETTINGS_PAGE_UNIMPLEMENTED, OS_SETTINGS_GROUP_INPUT,
        OS_SETTINGS_PANEL_NONE, 0, OS_SETTINGS_ICON_TOUCH,
        OS_SETTINGS_COLOR_GREEN),
    OS_SETTINGS_CATEGORY_ENTRY("TOUCHSCREEN", "Touchscreen",
        "Calibrate touch input and configure orientation.",
        SETTINGS_PAGE_UNIMPLEMENTED, OS_SETTINGS_GROUP_INPUT,
        OS_SETTINGS_PANEL_NONE, 0, OS_SETTINGS_ICON_TOUCH,
        OS_SETTINGS_COLOR_GREEN),
    OS_SETTINGS_CATEGORY_ENTRY("STYLUS", "Stylus",
        "Configure pen buttons, pressure, tilt and palm rejection.",
        SETTINGS_PAGE_UNIMPLEMENTED, OS_SETTINGS_GROUP_INPUT,
        OS_SETTINGS_PANEL_NONE, 0, OS_SETTINGS_ICON_PEN,
        OS_SETTINGS_COLOR_PURPLE),
    OS_SETTINGS_CATEGORY_ENTRY("INPUT METHOD", "Input method",
        "Choose one of 43 languages and keyboards or an open-data IME.",
        SETTINGS_PAGE_INPUT_METHOD, OS_SETTINGS_GROUP_INPUT,
        OS_SETTINGS_PANEL_INPUT_METHOD, 0, OS_SETTINGS_ICON_KEYBOARD,
        OS_SETTINGS_COLOR_CYAN),
    OS_SETTINGS_CATEGORY_ENTRY("LANGUAGE REGION", "Language and region",
        "Choose one of 43 languages and the keyboard or input method it uses.",
        SETTINGS_PAGE_LANGUAGE, OS_SETTINGS_GROUP_TIME,
        OS_SETTINGS_PANEL_LANGUAGE, 0, OS_SETTINGS_ICON_LANGUAGE,
        OS_SETTINGS_COLOR_GREEN),
    OS_SETTINGS_CATEGORY_ENTRY("DATE TIME", "Date and time",
        "Choose a 12 or 24 hour clock. Time zones and network time are "
        "unavailable.",
        SETTINGS_PAGE_DATE_TIME, OS_SETTINGS_GROUP_TIME,
        OS_SETTINGS_PANEL_DATE_TIME, 0, OS_SETTINGS_ICON_CLOCK,
        OS_SETTINGS_COLOR_INDIGO),
    OS_SETTINGS_CATEGORY_ENTRY("ON-SCREEN KEYBOARD", "On-screen keyboard",
        "Configure the system keyboard shown on screen.",
        SETTINGS_PAGE_UNIMPLEMENTED, OS_SETTINGS_GROUP_INPUT,
        OS_SETTINGS_PANEL_NONE, 0, OS_SETTINGS_ICON_KEYBOARD,
        OS_SETTINGS_COLOR_CYAN),
    OS_SETTINGS_CATEGORY_ENTRY("POWER", "Power",
        "Choose the power policy and device power behavior.",
        SETTINGS_PAGE_UNIMPLEMENTED, OS_SETTINGS_GROUP_POWER,
        OS_SETTINGS_PANEL_NONE, 0, OS_SETTINGS_ICON_POWER,
        OS_SETTINGS_COLOR_GREEN),
    OS_SETTINGS_CATEGORY_ENTRY("BATTERY", "Battery",
        "View battery charge, capacity, health and charging state.",
        SETTINGS_PAGE_UNIMPLEMENTED, OS_SETTINGS_GROUP_POWER,
        OS_SETTINGS_PANEL_NONE, 0, OS_SETTINGS_ICON_BATTERY,
        OS_SETTINGS_COLOR_GREEN),
    OS_SETTINGS_CATEGORY_ENTRY("SLEEP", "Sleep",
        "Configure sleep behavior, wake sources and session restore.",
        SETTINGS_PAGE_UNIMPLEMENTED, OS_SETTINGS_GROUP_POWER,
        OS_SETTINGS_PANEL_NONE, 0, OS_SETTINGS_ICON_MOON,
        OS_SETTINGS_COLOR_INDIGO),
    OS_SETTINGS_CATEGORY_ENTRY("STORAGE", "Storage",
        "View /data and /ext capacity. Per-folder usage and cleanup are "
        "unavailable.",
        SETTINGS_PAGE_STORAGE, OS_SETTINGS_GROUP_STORAGE,
        OS_SETTINGS_PANEL_STORAGE, 0, OS_SETTINGS_ICON_STORAGE,
        OS_SETTINGS_COLOR_BROWN),
    OS_SETTINGS_CATEGORY_ENTRY("PRINTER SCANNER", "Printers and scanners",
        "Review app print permission. Printer setup and scanning are "
        "unavailable.",
        SETTINGS_PAGE_APPS, OS_SETTINGS_GROUP_CONNECTED,
        OS_SETTINGS_PANEL_APPS, OS_SETTINGS_FOCUS_PRINTER,
        OS_SETTINGS_ICON_PRINTER, OS_SETTINGS_COLOR_SLATE),
    OS_SETTINGS_CATEGORY_ENTRY("EXTERNAL DEVICES", "External devices",
        "View connected devices and safe-removal controls.",
        SETTINGS_PAGE_UNIMPLEMENTED, OS_SETTINGS_GROUP_CONNECTED,
        OS_SETTINGS_PANEL_NONE, 0, OS_SETTINGS_ICON_USB,
        OS_SETTINGS_COLOR_TEAL),
    OS_SETTINGS_CATEGORY_ENTRY("DRIVERS", "Drivers",
        "View managed drivers and start or stop them. Hardware matching is "
        "unavailable.",
        SETTINGS_PAGE_DRIVERS, OS_SETTINGS_GROUP_SYSTEM,
        OS_SETTINGS_PANEL_DRIVERS, 0, OS_SETTINGS_ICON_CHIP,
        OS_SETTINGS_COLOR_PURPLE),
    OS_SETTINGS_CATEGORY_ENTRY("APP INSTALL REMOVE", "Install and remove apps",
        "Install a developer capsule from the fixed sideload path and manage "
        "installed apps. Publisher authenticity is not verified.",
        SETTINGS_PAGE_SIDELOAD, OS_SETTINGS_GROUP_APPS,
        OS_SETTINGS_PANEL_SIDELOAD, 0, OS_SETTINGS_ICON_INSTALL,
        OS_SETTINGS_COLOR_AMBER),
    OS_SETTINGS_CATEGORY_ENTRY("DEFAULT APPS", "Default apps",
        "Choose a registered application for each supported data type.",
        SETTINGS_PAGE_DEFAULT_APPS, OS_SETTINGS_GROUP_APPS,
        OS_SETTINGS_PANEL_DEFAULT_APPS, 0, OS_SETTINGS_ICON_LINK,
        OS_SETTINGS_COLOR_TEAL),
    OS_SETTINGS_CATEGORY_ENTRY("FILE ASSOCIATIONS", "File associations",
        "Choose the default open handler for supported file types.",
        SETTINGS_PAGE_DEFAULT_APPS, OS_SETTINGS_GROUP_APPS,
        OS_SETTINGS_PANEL_DEFAULT_APPS, 0, OS_SETTINGS_ICON_LINK,
        OS_SETTINGS_COLOR_TEAL),
    OS_SETTINGS_CATEGORY_ENTRY("STARTUP APPS", "Startup apps",
        "Review and manage applications launched at sign-in.",
        SETTINGS_PAGE_UNIMPLEMENTED, OS_SETTINGS_GROUP_APPS,
        OS_SETTINGS_PANEL_NONE, 0, OS_SETTINGS_ICON_PLAY,
        OS_SETTINGS_COLOR_GREEN),
    OS_SETTINGS_CATEGORY_ENTRY("BACKGROUND APPS", "Background apps",
        "Review running apps and manage background activity.",
        SETTINGS_PAGE_UNIMPLEMENTED, OS_SETTINGS_GROUP_APPS,
        OS_SETTINGS_PANEL_NONE, 0, OS_SETTINGS_ICON_APPS,
        OS_SETTINGS_COLOR_SLATE),
    OS_SETTINGS_CATEGORY_ENTRY("SYSTEM UPDATES", "System updates",
        "Review, install, verify and roll back system updates.",
        SETTINGS_PAGE_UNIMPLEMENTED, OS_SETTINGS_GROUP_SYSTEM,
        OS_SETTINGS_PANEL_NONE, 0, OS_SETTINGS_ICON_UPDATE,
        OS_SETTINGS_COLOR_BLUE),
    OS_SETTINGS_CATEGORY_ENTRY("ACCESSIBILITY", "Accessibility",
        "Adjust the cursor size. Screen reader, magnifier and display aids "
        "are unavailable.",
        SETTINGS_PAGE_DESKTOP, OS_SETTINGS_GROUP_INPUT,
        OS_SETTINGS_PANEL_ACCESSIBILITY, 0, OS_SETTINGS_ICON_ACCESS,
        OS_SETTINGS_COLOR_CYAN),
    OS_SETTINGS_CATEGORY_ENTRY("SYSTEM BACKUP", "System backup",
        "Choose backup targets and verify saved user data.",
        SETTINGS_PAGE_UNIMPLEMENTED, OS_SETTINGS_GROUP_SYSTEM,
        OS_SETTINGS_PANEL_NONE, 0, OS_SETTINGS_ICON_BACKUP,
        OS_SETTINGS_COLOR_TEAL),
    OS_SETTINGS_CATEGORY_ENTRY("SYSTEM RECOVERY", "System recovery",
        "Manage restore points and recovery after a boot failure.",
        SETTINGS_PAGE_UNIMPLEMENTED, OS_SETTINGS_GROUP_SYSTEM,
        OS_SETTINGS_PANEL_NONE, 0, OS_SETTINGS_ICON_RECOVERY,
        OS_SETTINGS_COLOR_AMBER),
    OS_SETTINGS_CATEGORY_ENTRY("SYSTEM HARDWARE INFO", "System information",
        "Show the ABI, architecture, CPU cores, RAM and framebuffer. Product "
        "release and CPU model are unavailable.",
        SETTINGS_PAGE_SYSTEM_INFO, OS_SETTINGS_GROUP_SYSTEM,
        OS_SETTINGS_PANEL_SYSTEM_INFO, 0, OS_SETTINGS_ICON_INFO,
        OS_SETTINGS_COLOR_SLATE),
    OS_SETTINGS_CATEGORY_ENTRY("SESSION PASSWORD", "Session password",
        "Change the session lock password through the secure lock screen.",
        SETTINGS_PAGE_SESSION_PASSWORD, OS_SETTINGS_GROUP_PRIVACY,
        OS_SETTINGS_PANEL_SESSION_PASSWORD, 0, OS_SETTINGS_ICON_LOCK,
        OS_SETTINGS_COLOR_RED),
    OS_SETTINGS_CATEGORY_ENTRY("WINDOW SNAPPING", "Window snapping",
        "Adjust how close a window must be to snap to another window.",
        SETTINGS_PAGE_WINDOW_BEHAVIOR, OS_SETTINGS_GROUP_DISPLAY,
        OS_SETTINGS_PANEL_WINDOW, 0, OS_SETTINGS_ICON_WINDOW,
        OS_SETTINGS_COLOR_INDIGO),
    OS_SETTINGS_CATEGORY_ENTRY("GLOBAL SHORTCUTS", "Global shortcuts",
        "Configure desktop and window shortcuts. The lock shortcut is reserved.",
        SETTINGS_PAGE_SHORTCUTS, OS_SETTINGS_GROUP_INPUT,
        OS_SETTINGS_PANEL_SHORTCUTS, 0, OS_SETTINGS_ICON_KEY,
        OS_SETTINGS_COLOR_BROWN),
};

#define SETTINGS_CATEGORY_COUNT \
    ((uint32_t)(sizeof(g_settings_categories) / sizeof(g_settings_categories[0])))

/* Grouped navigation order.  Every category index appears exactly once. */
static const uint8_t g_os_settings_nav_order[] = {
    13, 14, 16, 17, 18, 19,                   /* network */
    15, 34, 35,                               /* connected devices */
    37, 9, 38, 39, 40, 41,                    /* apps */
    0, 2, 1, 5, 4, 6, 8, 7, 48, 3,            /* display and wallpapers */
    11,                                        /* sound */
    21, 22, 43, 23, 24, 25, 26, 29, 49,       /* input and accessibility */
    28, 27,                                    /* time and language */
    12, 10, 20, 47,                            /* privacy and security */
    30, 31, 32,                                /* power */
    33,                                        /* storage */
    46, 36, 42, 44, 45,                        /* system */
};

#define OS_SETTINGS_NAV_ORDER_COUNT \
    ((uint32_t)(sizeof(g_os_settings_nav_order) / sizeof(g_os_settings_nav_order[0])))

/* ---------------------------------------------------------------- search */

static inline int os_settings_char_equal_ci(unsigned char a, unsigned char b) {
    if (a >= 'A' && a <= 'Z') a = (unsigned char)(a + ('a' - 'A'));
    if (b >= 'A' && b <= 'Z') b = (unsigned char)(b + ('a' - 'A'));
    return a == b;
}

static inline uint32_t os_settings_strlen(const char *text) {
    size_t length = 0;
    if (!text) return 0;
    while (text[length]) ++length;
    return (uint32_t)length;
}

static inline int os_settings_contains_ci(const char *text,
                                          const char *token,
                                          uint32_t token_length) {
    if (!text || !token || !token_length) return 0;
    uint32_t length = os_settings_strlen(text);
    if (token_length > length) return 0;
    for (uint32_t i = 0; i + token_length <= length; ++i) {
        uint32_t j = 0;
        for (; j < token_length; ++j) {
            if (!os_settings_char_equal_ci((unsigned char)text[i + j],
                                           (unsigned char)token[j]))
                break;
        }
        if (j == token_length) return 1;
    }
    return 0;
}

/* Like os_settings_contains_ci, but spaces, hyphens, underscores and slashes
 * in the haystack are optional.  This makes a typed "wifi" find "Wi-Fi" and
 * "onscreen" find "On-screen keyboard" without adding a fuzzy-search engine. */
static inline int os_settings_contains_ci_loose(const char *text,
                                                const char *token,
                                                uint32_t token_length) {
    if (!text || !token || !token_length) return 0;
    uint32_t length = os_settings_strlen(text);
    for (uint32_t start = 0; start < length; ++start) {
        uint32_t i = start, j = 0;
        while (i < length && j < token_length) {
            unsigned char c = (unsigned char)text[i++];
            if (c == ' ' || c == '-' || c == '_' || c == '/' || c == '.')
                continue;
            if (!os_settings_char_equal_ci(c, (unsigned char)token[j])) break;
            ++j;
        }
        if (j == token_length) return 1;
    }
    return 0;
}

/* Every whitespace-separated token must match the title, legacy name,
 * description or group title.  This lets "display mode" narrow the list
 * instead of only supporting exact category names. */
static inline int os_settings_category_matches(
        const os_settings_category_t *category, const char *query) {
    if (!category || !query) return 0;
    const char *cursor = query;
    uint32_t matched_tokens = 0;
    while (*cursor) {
        while (*cursor == ' ' || *cursor == '\t' || *cursor == '\n') ++cursor;
        if (!*cursor) break;
        const char *start = cursor;
        while (*cursor && *cursor != ' ' && *cursor != '\t' &&
               *cursor != '\n')
            ++cursor;
        uint32_t length = (uint32_t)(cursor - start);
        if (!length) continue;
        if (!os_settings_contains_ci_loose(category->title, start, length) &&
            !os_settings_contains_ci_loose(category->name, start, length) &&
            !os_settings_contains_ci_loose(category->description, start,
                                           length) &&
            !os_settings_contains_ci_loose(
                g_os_settings_group_titles[category->group], start, length))
            return 0;
        ++matched_tokens;
    }
    return matched_tokens != 0;
}

/* Returns the number of matches.  Results are written in grouped navigation
 * order, capped at capacity (which may be zero when the caller only needs a
 * count).  An empty or missing query lists every category in nav order. */
static inline uint32_t os_settings_search(const char *query, uint8_t *results,
                                          uint32_t capacity) {
    uint32_t count = 0;
    int empty = !query;
    if (!empty) {
        const char *cursor = query;
        while (*cursor == ' ' || *cursor == '\t' || *cursor == '\n') ++cursor;
        empty = *cursor == '\0';
    }
    for (uint32_t i = 0; i < OS_SETTINGS_NAV_ORDER_COUNT; ++i) {
        uint8_t index = g_os_settings_nav_order[i];
        if (index >= SETTINGS_CATEGORY_COUNT) continue;
        if (!empty && !os_settings_category_matches(
                &g_settings_categories[index], query))
            continue;
        if (results && count < capacity) results[count] = index;
        ++count;
    }
    return count;
}

/* ---------------------------------------------------------------- view */

#define OS_SETTINGS_MAX_DRIVERS 16U
#define OS_SETTINGS_MAX_APPS 16U
#define OS_SETTINGS_MAX_INSTALLED 32U
#define OS_SETTINGS_MAX_ROWS 64U
#define OS_SETTINGS_MAX_OPTIONS 6U

typedef struct {
    const char *title;
    const char *detail;
    uint8_t selected;
    uint8_t flags;
} os_settings_list_item_t;

/* All data the modern settings renderer needs for one paint or hit test.
 * The wayland application fills this from its existing Settings state; the
 * pure host tests fill it with small synthetic values. */
typedef struct {
    /* window + theme */
    uint32_t width, height;
    int dark;
    uint32_t accent_id;
    /* navigation */
    uint32_t selected_category;
    int pane;                    /* 0 = list, 1 = detail (single-pane) */
    uint32_t nav_scroll;
    uint32_t content_scroll;
    int search_active;
    const char *search_query;
    uint32_t search_selected;    /* index into the filtered result list */
    const char *status;
    /* appearance */
    int theme_known;
    uint32_t theme;
    int dwm_dark_known;
    int dwm_dark;
    int accent_known;
    uint32_t accent;
    int wallpaper_known;
    uint32_t wallpaper;
    int wallpaper_custom;
    /* taskbar */
    int dock_visibility_known;
    int dock_visible;
    int dock_auto_hide_known;
    int dock_auto_hide;
    /* sound */
    int audio_volume_known;
    int audio_state_known;
    uint32_t audio_volume;
    /* display */
    int display_known;
    uint32_t display_mode_count;
    uint32_t display_current_index;
    uint32_t display_selected_index;
    uint32_t display_mode_width;
    uint32_t display_mode_height;
    uint32_t display_mode_refresh_millihz;
    /* pointer */
    int pointer_known;
    int pointer_acceleration_known;
    uint32_t pointer_speed_percent;
    uint32_t pointer_scroll_speed_percent;
    uint32_t pointer_primary_button;
    uint32_t pointer_double_click_ms;
    uint32_t pointer_style;
    uint32_t pointer_acceleration;
    uint32_t cursor_size_percent;
    /* keyboard */
    uint32_t keyboard_layout;
    uint32_t keyboard_repeat_rate_hz;
    uint32_t keyboard_repeat_delay_ms;
    /* language / input method */
    int input_language_known;
    uint32_t input_language;
    uint32_t input_language_pending;
    const char *language_query;
    int language_search_active;
    int ime_preferences_known;
    uint32_t ime_page_size;
    uint32_t ime_preferences_flags;
    uint32_t ime_user_dictionary_count;
    /* time */
    int time_format_known;
    uint32_t time_format;
    /* desktop + window behavior */
    int window_snap_known;
    uint32_t window_snap_distance;
    uint32_t active_workspace;
    uint32_t workspace_count;
    uint32_t desktop_target_count;
    uint32_t desktop_selection_index;
    const char *desktop_target_title;
    uint32_t desktop_target_workspace;
    int has_desktop_target;
    /* storage */
    int storage_data_known;
    uint64_t storage_data_total;
    uint64_t storage_data_available;
    int storage_ext_known;
    uint64_t storage_ext_total;
    uint64_t storage_ext_available;
    /* system information */
    int info_memory_known;
    uint64_t info_total_memory;
    uint64_t info_available_memory;
    int info_display_known;
    uint32_t info_display_width;
    uint32_t info_display_height;
    int info_abi_known;
    uint32_t info_abi_major;
    uint32_t info_abi_minor;
    uint32_t info_architecture;
    const char *info_arch_name;
    uint32_t info_online_cpus;
    /* session lock */
    int session_lock_known;
    uint32_t session_lock_state;
    /* single local account (the OS has exactly one; there is no user list) */
    int account_info_known;
    uint32_t account_flags;
    const char *account_username;
    const char *account_display_name;
    /* drivers */
    os_settings_list_item_t driver_items[OS_SETTINGS_MAX_DRIVERS];
    uint32_t driver_count;
    uint32_t driver_selected;
    /* application permissions */
    os_settings_list_item_t app_items[OS_SETTINGS_MAX_APPS];
    uint32_t app_count;
    uint32_t app_selected;
    uint32_t permission_declared;
    uint32_t permission_granted;
    int clipboard_ready;
    int clipboard_selection;
    int clipboard_primary;
    /* developer sideload */
    int sideload_ready;
    int sideload_installed;
    int sideload_confirm_pending;
    int sideload_remove_pending;
    const char *sideload_name;
    const char *sideload_application_id;
    const char *sideload_sha256;
    uint64_t sideload_elf_size;
    os_settings_list_item_t installed_items[OS_SETTINGS_MAX_INSTALLED];
    uint32_t installed_count;
    uint32_t installed_selected;
    /* default handlers */
    int handler_known;
    uint32_t handler_type;
    const char *handler_app_name;
    /* shortcuts */
    int shortcut_known;
    uint32_t shortcut_slot;
    uint32_t shortcut_key;
    uint32_t shortcut_modifiers;
    const char *shortcut_action_name;
    const char *shortcut_key_name;
    int shortcut_locked;
} os_settings_modern_view_t;

/* ---------------------------------------------------------------- layout */

typedef struct {
    int two_pane;
    int nav_visible;
    int content_visible;
    int32_t width, height, margin;
    int32_t nav_x, nav_y, nav_w, nav_h;
    int32_t nav_pad;
    int32_t title_x, title_y;
    int32_t app_icon_x, app_icon_y, app_icon_size;
    int32_t search_x, search_y, search_w, search_h;
    int32_t list_x, list_y, list_w, list_h;
    int32_t back_x, back_y, back_size;
    int32_t content_x, content_y, content_w, content_h;
    int32_t header_x, header_y, header_w;
    int32_t status_h;
} os_settings_layout_t;

static inline int32_t os_settings_clamp_i32(int32_t value, int32_t low,
                                            int32_t high) {
    if (value < low) return low;
    if (value > high) return high;
    return value;
}

/* Desktop/tablet two-pane layout at 840px and wider; a single pane below
 * that, like Android Settings on a phone.  The breakpoint leaves roughly
 * 340px for the detail pane at its narrowest two-pane width. */
static inline void os_settings_layout(const os_settings_modern_view_t *view,
                                      os_settings_layout_t *layout) {
    if (!view || !layout) return;
    const int32_t width = view->width ? (int32_t)view->width : 960;
    const int32_t height = view->height ? (int32_t)view->height : 620;
    layout->width = width;
    layout->height = height;
    layout->two_pane = width >= 840;
    layout->margin = layout->two_pane ? 16 : 8;
    layout->nav_pad = layout->two_pane ? 16 : 8;
    layout->status_h = view->status && view->status[0] ? 36 : 0;
    layout->nav_visible = 0;
    layout->content_visible = 0;
    if (layout->two_pane || view->pane == 0) {
        layout->nav_visible = 1;
        if (layout->two_pane) {
            int32_t nav_w = (width * 34) / 100;
            nav_w = os_settings_clamp_i32(nav_w, 300, 380);
            layout->nav_x = layout->margin;
            layout->nav_y = layout->margin;
            layout->nav_w = nav_w;
            layout->nav_h = height - 2 * layout->margin;
            layout->content_x = layout->nav_x + nav_w + layout->margin;
            layout->content_y = layout->margin;
            layout->content_w = width - layout->content_x - layout->margin;
            layout->content_h = height - 2 * layout->margin;
            layout->content_visible = 1;
        } else {
            layout->nav_x = layout->margin;
            layout->nav_y = layout->margin;
            layout->nav_w = width - 2 * layout->margin;
            layout->nav_h = height - 2 * layout->margin;
            layout->content_x = layout->margin;
            layout->content_y = layout->margin;
            layout->content_w = width - 2 * layout->margin;
            layout->content_h = height - 2 * layout->margin;
        }
    } else {
        layout->nav_x = layout->margin;
        layout->nav_y = layout->margin;
        layout->nav_w = 0;
        layout->nav_h = 0;
        layout->content_x = layout->margin;
        layout->content_y = layout->margin;
        layout->content_w = width - 2 * layout->margin;
        layout->content_h = height - 2 * layout->margin;
        layout->content_visible = 1;
    }
    layout->title_x = layout->nav_x + (layout->two_pane ? 20 : 16);
    layout->title_y = layout->nav_y + (layout->two_pane ? 20 : 12);
    layout->app_icon_size = layout->two_pane ? 36 : 32;
    layout->app_icon_x = layout->title_x;
    layout->app_icon_y = layout->title_y + 2;
    /* The title label starts to the right of the app icon. */
    layout->search_x = layout->nav_x + layout->nav_pad;
    layout->search_y = layout->title_y + 40 + 16;
    layout->search_w = layout->nav_visible
        ? (uint32_t)(layout->nav_x + layout->nav_w - layout->nav_pad -
                     layout->search_x)
        : 0;
    layout->search_h = 48;
    layout->list_x = layout->nav_x + (layout->two_pane ? 12 : 4);
    layout->list_y = layout->search_y + layout->search_h + 12;
    layout->list_w = layout->nav_visible
        ? (uint32_t)(layout->nav_x + layout->nav_w -
                     (layout->two_pane ? 12 : 4) - layout->list_x)
        : 0;
    int32_t list_bottom = layout->nav_y + layout->nav_h -
                          (layout->two_pane ? 12 : 4);
    layout->list_h = layout->nav_visible && list_bottom > layout->list_y
        ? (uint32_t)(list_bottom - layout->list_y) : 0;
    layout->back_x = layout->content_x + 4;
    layout->back_y = layout->content_y + 4;
    layout->back_size = 40;
    layout->header_x = layout->content_x + 8;
    layout->header_y = layout->content_y + 12;
    layout->header_w = layout->content_w > 16
        ? (uint32_t)(layout->content_w - 16) : 0;
}

static inline uint32_t os_settings_nav_order_position(uint32_t category) {
    for (uint32_t i = 0; i < OS_SETTINGS_NAV_ORDER_COUNT; ++i)
        if (g_os_settings_nav_order[i] == category) return i;
    return 0;
}

#endif
