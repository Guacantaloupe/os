#ifndef OS_DESKTOP_KEYBOARD_INPUT_H
#define OS_DESKTOP_KEYBOARD_INPUT_H

#include "desktop_keyboard_layouts.h"
#include "desktop_keyboard_dead.h"
#include "desktop_dead_key_compositions.h"

/*
 * Translate one evdev keycode plus the desktop's modifier state into the
 * Unicode character produced by the selected direct layout.  The table is
 * generated from libxkbcommon (see scripts/generate-desktop-keyboards.c) and
 * contains four levels: base, Shift, AltGr and Shift+AltGr.
 *
 * Caps Lock toggles case only when the two levels being compared form a
 * letter pair.  This keeps US Caps Lock from turning "2" into "@" while still
 * producing "É" from the French é key and "Ф" from the Russian ф key.
 */
static inline uint32_t os_desktop_keyboard_char(uint32_t layout, uint32_t key,
                                                int shift, int caps,
                                                int altgr) {
    if (layout >= OS_DESKTOP_KEYBOARD_LAYOUT_COUNT || key >= 128U)
        return 0;
    const os_desktop_key_char_t *entry =
        &os_desktop_keyboard_layouts[layout][key];
    int case_pair = (entry->case_pair >> (altgr ? 1U : 0U)) & 1U;
    int use_shift = shift != 0;
    if (caps && case_pair) use_shift = !use_shift;
    int level = (altgr ? 2 : 0) + (use_shift ? 1 : 0);
    return entry->cp[level];
}

static inline uint8_t os_desktop_keyboard_dead(uint32_t layout, uint32_t key,
                                               int shift, int caps,
                                               int altgr) {
    if (layout >= OS_DESKTOP_KEYBOARD_LAYOUT_COUNT || key >= 128U)
        return 0;
    const os_desktop_key_char_t *entry =
        &os_desktop_keyboard_layouts[layout][key];
    int case_pair = (entry->case_pair >> (altgr ? 1U : 0U)) & 1U;
    int use_shift = shift != 0;
    if (caps && case_pair) use_shift = !use_shift;
    int level = (altgr ? 2 : 0) + (use_shift ? 1 : 0);
    return os_desktop_keyboard_dead_codes[layout][key][level];
}

#endif
