#ifndef OS_DESKTOP_SHORTCUTS_H
#define OS_DESKTOP_SHORTCUTS_H

#include "../include/abi/desktop_shortcut.h"

typedef struct {
    uint8_t consumed[DESKTOP_SHORTCUT_KEY_COUNT];
    desktop_shortcut_binding_t bindings[DESKTOP_SHORTCUT_BINDING_COUNT];
} desktop_shortcut_state_t;

static inline void desktop_shortcut_defaults(desktop_shortcut_state_t *state) {
    if (!state) return;
    for (unsigned i = 0; i < DESKTOP_SHORTCUT_BINDING_COUNT; ++i)
        state->bindings[i] = desktop_shortcut_default(i);
}

/* Validate an entire persisted map before making any binding live. */
static inline int desktop_shortcut_map_valid(
    const desktop_shortcut_binding_t *bindings) {
    if (!bindings) return 0;
    for (unsigned i = 0; i < DESKTOP_SHORTCUT_BINDING_COUNT; ++i) {
        desktop_shortcut_binding_t expected = desktop_shortcut_default(i);
        const desktop_shortcut_binding_t *b = &bindings[i];
        if (b->action != expected.action) return 0;
        if (i == DESKTOP_SHORTCUT_LOCK_SLOT) {
            if (b->key != expected.key || b->modifiers != expected.modifiers)
                return 0;
        } else if (b->key || b->modifiers) {
            if (!desktop_shortcut_chord_valid(b->key, b->modifiers)) return 0;
        }
        if (!b->key) continue;
        for (unsigned j = 0; j < i; ++j)
            if (bindings[j].key == b->key &&
                bindings[j].modifiers == b->modifiers) return 0;
    }
    return 1;
}

/* 0 succeeds, -1 is invalid, -2 is an occupied chord. */
static inline int desktop_shortcut_set(desktop_shortcut_state_t *state,
    unsigned slot, uint32_t key, uint32_t modifiers) {
    if (!state || slot >= DESKTOP_SHORTCUT_BINDING_COUNT ||
        slot == DESKTOP_SHORTCUT_LOCK_SLOT ||
        ((key || modifiers) && !desktop_shortcut_chord_valid(key, modifiers)))
        return -1;
    for (unsigned i = 0; key && i < DESKTOP_SHORTCUT_BINDING_COUNT; ++i)
        if (i != slot && state->bindings[i].key == key &&
            state->bindings[i].modifiers == modifiers) return -2;
    state->bindings[slot].key = (uint16_t)key;
    state->bindings[slot].modifiers = (uint8_t)modifiers;
    return 0;
}

static inline desktop_shortcut_action_t desktop_shortcut_match(
    const desktop_shortcut_state_t *state, uint32_t key, uint32_t modifiers) {
    if (!state || !key) return DESKTOP_SHORTCUT_NONE;
    for (unsigned i = 0; i < DESKTOP_SHORTCUT_BINDING_COUNT; ++i) {
        const desktop_shortcut_binding_t *b = &state->bindings[i];
        if (b->key == key && b->modifiers == modifiers)
            return (desktop_shortcut_action_t)b->action;
    }
    return DESKTOP_SHORTCUT_NONE;
}

static inline int desktop_shortcut_claim(desktop_shortcut_state_t *state,
    uint32_t key, desktop_shortcut_action_t action) {
    if (!state || key >= DESKTOP_SHORTCUT_KEY_COUNT ||
        action == DESKTOP_SHORTCUT_NONE || state->consumed[key]) return 0;
    state->consumed[key] = (uint8_t)action;
    return 1;
}

/* Release consumed presses even if focus, bindings or inhibition changed. */
static inline int desktop_shortcut_continue(desktop_shortcut_state_t *state,
    uint32_t key, uint32_t value, uint32_t modifiers, int inhibited,
    desktop_shortcut_action_t *action) {
    if (action) *action = DESKTOP_SHORTCUT_NONE;
    if (!state || key >= DESKTOP_SHORTCUT_KEY_COUNT || !state->consumed[key])
        return 0;
    desktop_shortcut_action_t held = (desktop_shortcut_action_t)state->consumed[key];
    if (value == 0) state->consumed[key] = 0;
    else if (value == 2 && !inhibited && action &&
             (held == DESKTOP_SHORTCUT_CYCLE_NEXT ||
              held == DESKTOP_SHORTCUT_CYCLE_PREVIOUS) &&
             desktop_shortcut_match(state, key, modifiers) == held)
        *action = held;
    return 1;
}

static inline void desktop_shortcut_reset(desktop_shortcut_state_t *state) {
    if (state)
        for (unsigned i = 0; i < DESKTOP_SHORTCUT_KEY_COUNT; ++i)
            state->consumed[i] = 0;
}

#endif
