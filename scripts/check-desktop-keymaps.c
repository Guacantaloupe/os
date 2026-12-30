/*
 * Host verification for the generated desktop keyboard artifacts.
 * Requires libxkbcommon and the system XKB data.  Run on a Linux host (WSL):
 *   cc -std=c11 -I. scripts/check-desktop-keymaps.c -lxkbcommon -o check &&
 *   ./check
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <xkbcommon/xkbcommon.h>

#include "../kernel/user/desktop_keyboard_layouts.h"
#include "../kernel/user/desktop_xkb_keymaps.h"
#include "../kernel/user/wayland_keymap.h"
#include "../kernel/user/wayland_keymap_dvorak.h"

static uint32_t unicode_of(xkb_keysym_t symbol) {
    if (!symbol) return 0;
    uint32_t cp = xkb_keysym_to_utf32(symbol);
    if (cp < 32U || cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU))
        return 0;
    return cp;
}

int main(void) {
    struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (!context) return 1;
    xkb_context_set_log_level(context, XKB_LOG_LEVEL_ERROR);
    xkb_keysym_t level3 = xkb_keysym_from_name("ISO_Level3_Shift",
                                                XKB_KEYSYM_CASE_INSENSITIVE);
    xkb_keysym_t mode_switch = xkb_keysym_from_name("Mode_switch",
                                                     XKB_KEYSYM_CASE_INSENSITIVE);
    int failures = 0;
    for (uint32_t layout = 0; layout < OS_DESKTOP_KEYBOARD_LAYOUT_COUNT;
         ++layout) {
        const char *text = NULL;
        if (layout == OS_DESKTOP_KEYBOARD_LAYOUT_US)
            text = os_wayland_xkb_keymap;
        else if (layout == OS_DESKTOP_KEYBOARD_LAYOUT_DVORAK)
            text = os_wayland_xkb_dvorak_keymap;
        else
            text = os_desktop_xkb_keymaps[layout];
        if (!text) {
            fprintf(stderr, "layout %u has no keymap\n", layout);
            ++failures;
            continue;
        }
        struct xkb_keymap *keymap = xkb_keymap_new_from_string(
            context, text, XKB_KEYMAP_FORMAT_TEXT_V1,
            XKB_KEYMAP_COMPILE_NO_FLAGS);
        if (!keymap) {
            fprintf(stderr, "layout %u keymap does not compile\n", layout);
            ++failures;
            continue;
        }
        const xkb_keysym_t *right_alt = NULL;
        int right_alt_count = xkb_keymap_key_get_syms_by_level(
            keymap, 100U + 8U, 0, 0, &right_alt);
        int uses_level3 = right_alt_count == 1 && right_alt &&
            (right_alt[0] == level3 || right_alt[0] == mode_switch);
        if (layout > OS_DESKTOP_KEYBOARD_LAYOUT_DVORAK &&
            (int)os_desktop_xkb_altgr[layout] != uses_level3) {
            fprintf(stderr, "layout %u AltGr flag %u does not match keymap %d\n",
                    layout, (unsigned)os_desktop_xkb_altgr[layout],
                    uses_level3);
            ++failures;
        }
        if (layout > OS_DESKTOP_KEYBOARD_LAYOUT_DVORAK) {
            for (uint32_t key = 0; key < 128U; ++key) {
                for (int level = 0; level < 4; ++level) {
                    const xkb_keysym_t *symbols = NULL;
                    int count = xkb_keymap_key_get_syms_by_level(
                        keymap, key + 8U, 0, level, &symbols);
                    xkb_keysym_t symbol = count == 1 && symbols ? symbols[0] : 0;
                    uint32_t expected = unicode_of(symbol);
                    uint32_t actual =
                        os_desktop_keyboard_layouts[layout][key].cp[level];
                    if (expected != actual) {
                        fprintf(stderr,
                                "layout %u key %u level %d: table U+%04X "
                                "keymap U+%04X\n",
                                layout, key, level, actual, expected);
                        ++failures;
                        break;
                    }
                }
                if (failures > 20) break;
            }
        }
        xkb_keymap_unref(keymap);
    }
    xkb_context_unref(context);
    if (failures) {
        fprintf(stderr, "desktop keymap check: %d failure(s)\n", failures);
        return 1;
    }
    printf("desktop keymap check PASS: 39 XKB maps compile; 37 generated "
           "key tables match their keymaps; AltGr flags match\n");
    return 0;
}
