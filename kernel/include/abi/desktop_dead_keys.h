#ifndef OS_ABI_DESKTOP_DEAD_KEYS_H
#define OS_ABI_DESKTOP_DEAD_KEYS_H

/*
 * Dead-key identifiers shared by the direct keyboard table, the dead-key
 * composition table and the input-method service.
 *
 * The keymap generator leaves dead-key levels without a Unicode codepoint.
 * scripts/generate-dead-key-tables.py parses the already-generated XKB
 * keymaps and records these identifiers for every level, then derives the
 * single-mark composition table from the Unicode character database.
 */
enum {
    OS_DESKTOP_DEAD_NONE = 0,
    OS_DESKTOP_DEAD_GRAVE = 1,
    OS_DESKTOP_DEAD_ACUTE = 2,
    OS_DESKTOP_DEAD_CIRCUMFLEX = 3,
    OS_DESKTOP_DEAD_TILDE = 4,
    OS_DESKTOP_DEAD_MACRON = 5,
    OS_DESKTOP_DEAD_BREVE = 6,
    OS_DESKTOP_DEAD_ABOVE_DOT = 7,
    OS_DESKTOP_DEAD_DIAERESIS = 8,
    OS_DESKTOP_DEAD_ABOVE_COMMA = 9,
    OS_DESKTOP_DEAD_ABOVE_REVERSED_COMMA = 10,
    OS_DESKTOP_DEAD_GREEK = 11,
    OS_DESKTOP_DEAD_HOOK = 12,
    OS_DESKTOP_DEAD_ABOVE_RING = 13,
    OS_DESKTOP_DEAD_DOUBLE_ACUTE = 14,
    OS_DESKTOP_DEAD_CARON = 15,
    OS_DESKTOP_DEAD_DOUBLE_GRAVE = 16,
    OS_DESKTOP_DEAD_IOTA = 17,
    OS_DESKTOP_DEAD_HORN = 18,
    OS_DESKTOP_DEAD_BELOW_DOT = 19,
    OS_DESKTOP_DEAD_BELOW_COMMA = 20,
    OS_DESKTOP_DEAD_CEDILLA = 21,
    OS_DESKTOP_DEAD_OGONEK = 22,
    OS_DESKTOP_DEAD_BELOW_MACRON = 23,
    OS_DESKTOP_DEAD_STROKE = 24,
    OS_DESKTOP_DEAD_CURRENCY = 25,
    OS_DESKTOP_DEAD_COUNT
};

#endif
