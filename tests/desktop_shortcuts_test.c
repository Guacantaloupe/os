#include <assert.h>
#include <stdio.h>
#include "../kernel/user/desktop_shortcuts.h"

int main(void) {
    desktop_shortcut_state_t state = {0};
    desktop_shortcut_action_t action = DESKTOP_SHORTCUT_NONE;
    desktop_shortcut_defaults(&state);
    assert(desktop_shortcut_map_valid(state.bindings));
    for (unsigned i = 0; i < DESKTOP_SHORTCUT_BINDING_COUNT; ++i) {
        desktop_shortcut_binding_t b = desktop_shortcut_default(i);
        assert(desktop_shortcut_match(&state, b.key, b.modifiers) == b.action);
    }
    assert(desktop_shortcut_match(&state, 18, DESKTOP_MOD_META)
           == DESKTOP_SHORTCUT_FILE_MANAGER);
    assert(desktop_shortcut_match(&state, 32, DESKTOP_MOD_META)
           == DESKTOP_SHORTCUT_SHOW_DESKTOP);
    assert(desktop_shortcut_default(DESKTOP_SHORTCUT_BINDING_COUNT - 2U).action
           == DESKTOP_SHORTCUT_FILE_MANAGER);
    assert(desktop_shortcut_default(DESKTOP_SHORTCUT_BINDING_COUNT - 1U).action
           == DESKTOP_SHORTCUT_SHOW_DESKTOP);
    assert(desktop_shortcut_match(&state, 62, DESKTOP_MOD_ALT | DESKTOP_MOD_CTRL)
           == DESKTOP_SHORTCUT_NONE);
    assert(desktop_shortcut_set(&state, 0, 0, 0) == -1);
    assert(desktop_shortcut_set(&state, 1, 38, DESKTOP_MOD_META) == -1);
    assert(desktop_shortcut_set(&state, 1, 1, DESKTOP_MOD_ALT) == -1);
    assert(desktop_shortcut_set(&state, 1, 29, DESKTOP_MOD_ALT) == -1);
    assert(desktop_shortcut_set(&state, 1, 99, DESKTOP_MOD_ALT) == -1);
    assert(desktop_shortcut_set(&state, 1, 84, DESKTOP_MOD_ALT) == -1);
    assert(desktop_shortcut_set(&state, 1, 30, 0) == -1);
    assert(desktop_shortcut_set(&state, 1, 30, 16) == -1);
    assert(desktop_shortcut_set(&state, 1, 57, DESKTOP_MOD_ALT) == -2);
    assert(desktop_shortcut_set(&state, 1, 30, DESKTOP_MOD_META) == 0);
    assert(desktop_shortcut_match(&state, 30, DESKTOP_MOD_META)
           == DESKTOP_SHORTCUT_LAUNCHER);
    assert(desktop_shortcut_match(&state, 57, DESKTOP_MOD_META)
           == DESKTOP_SHORTCUT_NONE);
    assert(desktop_shortcut_set(&state, 1, 0, 0) == 0);
    assert(desktop_shortcut_map_valid(state.bindings));
    state.bindings[1].action = DESKTOP_SHORTCUT_CLOSE;
    assert(!desktop_shortcut_map_valid(state.bindings));
    desktop_shortcut_defaults(&state);
    state.bindings[1].key = state.bindings[2].key;
    state.bindings[1].modifiers = state.bindings[2].modifiers;
    assert(!desktop_shortcut_map_valid(state.bindings));
    desktop_shortcut_defaults(&state);
    assert(desktop_shortcut_claim(&state, 15, DESKTOP_SHORTCUT_CYCLE_NEXT));
    assert(!desktop_shortcut_claim(&state, 15, DESKTOP_SHORTCUT_CYCLE_NEXT));
    assert(desktop_shortcut_continue(&state, 15, 2, DESKTOP_MOD_ALT, 0, &action));
    assert(action == DESKTOP_SHORTCUT_CYCLE_NEXT);
    assert(desktop_shortcut_continue(&state, 15, 2, DESKTOP_MOD_ALT, 1, &action));
    assert(action == DESKTOP_SHORTCUT_NONE);
    assert(desktop_shortcut_set(&state, 3, 0, 0) == 0);
    assert(desktop_shortcut_continue(&state, 15, 2, DESKTOP_MOD_ALT, 0, &action));
    assert(action == DESKTOP_SHORTCUT_NONE);
    assert(desktop_shortcut_continue(&state, 15, 0, 0, 1, &action));
    assert(!desktop_shortcut_continue(&state, 15, 0, 0, 0, &action));
    assert(desktop_shortcut_claim(&state, 62, DESKTOP_SHORTCUT_CLOSE));
    assert(desktop_shortcut_continue(&state, 62, 2, DESKTOP_MOD_ALT, 0, &action));
    assert(action == DESKTOP_SHORTCUT_NONE);
    assert(!desktop_shortcut_claim(&state, DESKTOP_SHORTCUT_KEY_COUNT,
                                   DESKTOP_SHORTCUT_CLOSE));
    desktop_shortcut_reset(&state);
    assert(!desktop_shortcut_continue(&state, 62, 0, 0, 0, &action));
    assert(state.bindings[3].key == 0);
    puts("Desktop shortcut tests PASS");
    return 0;
}
