#ifndef OS_ABI_DESKTOP_SHORTCUT_H
#define OS_ABI_DESKTOP_SHORTCUT_H

#include <stdint.h>

/* Physical Linux input key codes and exact modifier masks. */
enum {
    DESKTOP_MOD_SHIFT = 1U << 0,
    DESKTOP_MOD_CTRL = 1U << 1,
    DESKTOP_MOD_ALT = 1U << 2,
    DESKTOP_MOD_META = 1U << 3,
    DESKTOP_MOD_MASK = 15U,
};

typedef enum {
    DESKTOP_SHORTCUT_NONE,
    DESKTOP_SHORTCUT_LAUNCHER,
    DESKTOP_SHORTCUT_CYCLE_NEXT,
    DESKTOP_SHORTCUT_CYCLE_PREVIOUS,
    DESKTOP_SHORTCUT_CLOSE,
    DESKTOP_SHORTCUT_MAXIMIZE,
    DESKTOP_SHORTCUT_WINDOW_MENU,
    DESKTOP_SHORTCUT_MOVE,
    DESKTOP_SHORTCUT_RESIZE,
    DESKTOP_SHORTCUT_TILE_LEFT,
    DESKTOP_SHORTCUT_TILE_RIGHT,
    DESKTOP_SHORTCUT_WORKSPACE_LEFT,
    DESKTOP_SHORTCUT_WORKSPACE_RIGHT,
    DESKTOP_SHORTCUT_MOVE_WORKSPACE_LEFT,
    DESKTOP_SHORTCUT_MOVE_WORKSPACE_RIGHT,
    DESKTOP_SHORTCUT_LOCK,
    DESKTOP_SHORTCUT_FILE_MANAGER,
    DESKTOP_SHORTCUT_SHOW_DESKTOP,
    /* Reserved built-in action; not yet a configurable shortcut slot. */
    DESKTOP_SHORTCUT_MINIMIZE,
    /* Reserved Meta+I fallback; not a configurable shortcut slot. */
    DESKTOP_SHORTCUT_SETTINGS,
    /* Reserved Meta+A fallback; not a configurable shortcut slot. */
    DESKTOP_SHORTCUT_NOTIFICATION_CENTER,
    /* Reserved Ctrl+Alt+Space fallback for cycling input languages. */
    DESKTOP_SHORTCUT_INPUT_LANGUAGE,
} desktop_shortcut_action_t;

typedef struct {
    uint16_t key;
    uint8_t modifiers;
    uint8_t action;
} desktop_shortcut_binding_t;

#define DESKTOP_SHORTCUT_KEY_COUNT 768U
#define DESKTOP_SHORTCUT_BINDING_COUNT 18U
#define DESKTOP_SHORTCUT_LOCK_SLOT 0U
#define DESKTOP_SHORTCUT_CHORD(key, mods) \
    ((uint32_t)(key) | ((uint32_t)(mods) << 16))
#define DESKTOP_SHORTCUT_CHORD_KEY(chord) ((uint16_t)(chord))
#define DESKTOP_SHORTCUT_CHORD_MODS(chord) ((uint32_t)(chord) >> 16)

static inline desktop_shortcut_binding_t desktop_shortcut_default(unsigned slot) {
    static const desktop_shortcut_binding_t defaults[DESKTOP_SHORTCUT_BINDING_COUNT] = {
        {38, DESKTOP_MOD_META, DESKTOP_SHORTCUT_LOCK},
        {57, DESKTOP_MOD_META, DESKTOP_SHORTCUT_LAUNCHER},
        {57, DESKTOP_MOD_ALT, DESKTOP_SHORTCUT_LAUNCHER},
        {15, DESKTOP_MOD_ALT, DESKTOP_SHORTCUT_CYCLE_NEXT},
        {15, DESKTOP_MOD_ALT | DESKTOP_MOD_SHIFT, DESKTOP_SHORTCUT_CYCLE_PREVIOUS},
        {62, DESKTOP_MOD_ALT, DESKTOP_SHORTCUT_CLOSE},
        {68, DESKTOP_MOD_ALT, DESKTOP_SHORTCUT_MAXIMIZE},
        {61, DESKTOP_MOD_ALT, DESKTOP_SHORTCUT_WINDOW_MENU},
        {65, DESKTOP_MOD_ALT, DESKTOP_SHORTCUT_MOVE},
        {66, DESKTOP_MOD_ALT, DESKTOP_SHORTCUT_RESIZE},
        {105, DESKTOP_MOD_META, DESKTOP_SHORTCUT_TILE_LEFT},
        {106, DESKTOP_MOD_META, DESKTOP_SHORTCUT_TILE_RIGHT},
        {105, DESKTOP_MOD_CTRL | DESKTOP_MOD_ALT, DESKTOP_SHORTCUT_WORKSPACE_LEFT},
        {106, DESKTOP_MOD_CTRL | DESKTOP_MOD_ALT, DESKTOP_SHORTCUT_WORKSPACE_RIGHT},
        {105, DESKTOP_MOD_CTRL | DESKTOP_MOD_ALT | DESKTOP_MOD_SHIFT,
         DESKTOP_SHORTCUT_MOVE_WORKSPACE_LEFT},
        {106, DESKTOP_MOD_CTRL | DESKTOP_MOD_ALT | DESKTOP_MOD_SHIFT,
         DESKTOP_SHORTCUT_MOVE_WORKSPACE_RIGHT},
        {18, DESKTOP_MOD_META, DESKTOP_SHORTCUT_FILE_MANAGER},
        {32, DESKTOP_MOD_META, DESKTOP_SHORTCUT_SHOW_DESKTOP},
    };
    return slot < DESKTOP_SHORTCUT_BINDING_COUNT ? defaults[slot] :
        (desktop_shortcut_binding_t){0, 0, DESKTOP_SHORTCUT_NONE};
}

static inline int desktop_shortcut_key_supported(uint32_t key) {
    return (key >= 2U && key <= 83U) || (key >= 86U && key <= 88U) ||
           key == 96U || key == 98U || (key >= 102U && key <= 111U) ||
           key == 117U || key == 127U;
}

static inline int desktop_shortcut_chord_valid(uint32_t key, uint32_t mods) {
    if (!desktop_shortcut_key_supported(key) || !mods ||
        (mods & ~DESKTOP_MOD_MASK)) return 0;
    /* Escape, modifiers, lock keys and Print Screen are owned by the system. */
    switch (key) {
    case 1: case 29: case 42: case 54: case 56: case 58: case 69: case 70:
    case 97: case 99: case 100: case 125: case 126: return 0;
    default: break;
    }
    /* Meta+L and Ctrl+Alt+Space are reserved system fallbacks. */
    return !(key == 38U && mods == DESKTOP_MOD_META) &&
           !(key == 57U && mods == (DESKTOP_MOD_CTRL | DESKTOP_MOD_ALT));
}

#endif
