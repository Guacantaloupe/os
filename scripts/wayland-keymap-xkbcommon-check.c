#include <stdio.h>

#include <xkbcommon/xkbcommon.h>

#include "../kernel/user/wayland_keymap.h"
#include "../kernel/user/wayland_keymap_dvorak.h"

static int
expect_keysym(struct xkb_state *state, xkb_keycode_t key,
              xkb_keysym_t expected, const char *label)
{
    xkb_keysym_t actual = xkb_state_key_get_one_sym(state, key);

    if (actual != expected) {
        fprintf(stderr, "%s: expected keysym 0x%x, got 0x%x\n",
                label, expected, actual);
        return 0;
    }
    return 1;
}

int
main(void)
{
    struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    struct xkb_keymap *keymap;
    struct xkb_keymap *dvorak_keymap;
    struct xkb_state *state;
    struct xkb_state *dvorak_state;
    xkb_keycode_t a_key;
    xkb_keycode_t compose_key;
    xkb_keycode_t shift_key;
    int result = 1;

    if (!context) {
        fprintf(stderr, "xkb_context_new failed\n");
        return 1;
    }

    xkb_context_set_log_level(context, XKB_LOG_LEVEL_WARNING);
    keymap = xkb_keymap_new_from_string(
        context, os_wayland_xkb_keymap, XKB_KEYMAP_FORMAT_TEXT_V1,
        XKB_KEYMAP_COMPILE_NO_FLAGS);
    if (!keymap) {
        fprintf(stderr, "libxkbcommon rejected the compositor XKB v1 map\n");
        goto out_context;
    }

    a_key = xkb_keymap_key_by_name(keymap, "AC01");
    compose_key = xkb_keymap_key_by_name(keymap, "COMP");
    shift_key = xkb_keymap_key_by_name(keymap, "LFSH");
    if (a_key == XKB_KEYCODE_INVALID ||
        compose_key == XKB_KEYCODE_INVALID ||
        shift_key == XKB_KEYCODE_INVALID) {
        fprintf(stderr, "compiled keymap is missing AC01, COMP, or LFSH\n");
        goto out_keymap;
    }

    state = xkb_state_new(keymap);
    if (!state) {
        fprintf(stderr, "xkb_state_new failed\n");
        goto out_keymap;
    }

    if (!expect_keysym(state, a_key, XKB_KEY_a, "AC01") ||
        xkb_state_update_key(state, shift_key, XKB_KEY_DOWN) == 0 ||
        !expect_keysym(state, a_key, XKB_KEY_A, "Shift+AC01") ||
        !expect_keysym(state, compose_key, XKB_KEY_Multi_key, "COMP")) {
        goto out_state;
    }

    dvorak_keymap = xkb_keymap_new_from_string(
        context, os_wayland_xkb_dvorak_keymap, XKB_KEYMAP_FORMAT_TEXT_V1,
        XKB_KEYMAP_COMPILE_NO_FLAGS);
    if (!dvorak_keymap) {
        fprintf(stderr, "libxkbcommon rejected the compositor Dvorak map\n");
        goto out_state;
    }
    dvorak_state = xkb_state_new(dvorak_keymap);
    if (!dvorak_state ||
        !expect_keysym(dvorak_state,
            xkb_keymap_key_by_name(dvorak_keymap, "COMP"),
            XKB_KEY_Multi_key, "Dvorak COMP")) {
        if (dvorak_state) xkb_state_unref(dvorak_state);
        xkb_keymap_unref(dvorak_keymap);
        goto out_state;
    }
    xkb_state_unref(dvorak_state);
    xkb_keymap_unref(dvorak_keymap);

    result = 0;
    printf("Wayland US/Dvorak XKB maps, Compose key, and A/Shift+A PASS\n");

out_state:
    xkb_state_unref(state);
out_keymap:
    xkb_keymap_unref(keymap);
out_context:
    xkb_context_unref(context);
    return result;
}
