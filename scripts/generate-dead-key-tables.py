#!/usr/bin/env python3
"""Generate dead-key level tables and the single-mark composition table.

The full XKB keymaps were already serialized by scripts/generate-desktop-keyboards.c
(US and Dvorak keep the compositor's Compose-aware maps).  This script parses
those generated keymap strings, records which (layout, keycode, level) entries
are dead keys, and derives the dead-key + base-character composition table from
Python's Unicode character database.  It does not contact the network or require
libxkbcommon, so it can run on hosts where the original XKB generator cannot.

Inputs:
  kernel/user/desktop_xkb_keymaps.h  (generated XKB keymaps, layouts 2..38)
  kernel/include/abi/desktop_dead_keys.h
  Python unicodedata (Unicode Consortium character database)

Outputs:
  kernel/user/desktop_keyboard_dead.h
  kernel/user/desktop_dead_key_compositions.h
"""

from __future__ import annotations

import ast
import pathlib
import re
import unicodedata
from collections import Counter

ROOT = pathlib.Path(__file__).resolve().parent.parent
KEYMAPS = ROOT / "kernel/user/desktop_xkb_keymaps.h"
DEAD_OUT = ROOT / "kernel/user/desktop_keyboard_dead.h"
COMPOSE_OUT = ROOT / "kernel/user/desktop_dead_key_compositions.h"

# Keep these values in sync with kernel/include/abi/desktop_dead_keys.h.
DEAD = {
    "dead_grave": 1,
    "dead_acute": 2,
    "dead_circumflex": 3,
    "dead_tilde": 4,
    "dead_macron": 5,
    "dead_breve": 6,
    "dead_abovedot": 7,
    "dead_diaeresis": 8,
    "dead_abovecomma": 9,
    "dead_abovereversedcomma": 10,
    "dead_greek": 11,
    "dead_hook": 12,
    "dead_abovering": 13,
    "dead_doubleacute": 14,
    "dead_caron": 15,
    "dead_doublegrave": 16,
    "dead_iota": 17,
    "dead_horn": 18,
    "dead_belowdot": 19,
    "dead_belowcomma": 20,
    "dead_cedilla": 21,
    "dead_ogonek": 22,
    "dead_belowmacron": 23,
    "dead_stroke": 24,
    "dead_currency": 25,
}

COMBINING = {
    1: 0x0300,   # grave
    2: 0x0301,   # acute
    3: 0x0302,   # circumflex
    4: 0x0303,   # tilde
    5: 0x0304,   # macron
    6: 0x0306,   # breve
    7: 0x0307,   # dot above
    8: 0x0308,   # diaeresis
    9: 0x0313,   # comma above
    10: 0x0314,  # reversed comma above
    11: 0x0301,  # dead_greek maps to tonos/acute
    12: 0x0309,  # hook above
    13: 0x030A,  # ring above
    14: 0x030B,  # double acute
    15: 0x030C,  # caron
    16: 0x030F,  # double grave
    17: 0x0345,  # iota subscript
    18: 0x031B,  # horn
    19: 0x0323,  # dot below
    20: 0x0326,  # comma below
    21: 0x0327,  # cedilla
    22: 0x0328,  # ogonek
    23: 0x0331,  # macron below
    24: 0x0338,  # long solidus overlay (stroke)
}

SPACING = {
    1: "`", 2: "´", 3: "^", 4: "~", 5: "¯", 6: "˘", 7: "˙", 8: "¨",
    9: "ʼ", 10: "ʽ", 11: "΄", 12: "̉", 13: "˚", 14: "˝", 15: "ˇ",
    16: "̏", 17: "ͅ", 18: "̛", 19: ".", 20: ",", 21: "¸", 22: "˛",
    23: "_", 24: "/", 25: "¤",
}
DEAD_NAMES = {
    1: "GRAVE", 2: "ACUTE", 3: "CIRCUMFLEX", 4: "TILDE", 5: "MACRON",
    6: "BREVE", 7: "ABOVE DOT", 8: "DIAERESIS", 9: "ABOVE COMMA",
    10: "ABOVE REVERSED COMMA", 11: "GREEK", 12: "HOOK", 13: "ABOVE RING",
    14: "DOUBLE ACUTE", 15: "CARON", 16: "DOUBLE GRAVE", 17: "IOTA",
    18: "HORN", 19: "BELOW DOT", 20: "BELOW COMMA", 21: "CEDILLA",
    22: "OGONEK", 23: "BELOW MACRON", 24: "STROKE", 25: "CURRENCY",
}


def c_string(text: str) -> str:
    out = ['"']
    for character in text:
        codepoint = ord(character)
        if character == "\\":
            out.append("\\\\")
        elif character == '"':
            out.append('\\"')
        elif character == "\n":
            out.append("\\n")
        elif character == "\r":
            out.append("\\r")
        elif character == "\t":
            out.append("\\t")
        elif codepoint < 32 or codepoint >= 127:
            for byte in character.encode("utf-8"):
                out.append("\\%03o" % byte)
        else:
            out.append(character)
    out.append('"')
    return "".join(out)


def load_keymaps() -> dict[int, str]:
    text = KEYMAPS.read_text(encoding="utf-8")
    pattern = re.compile(
        r"static const char (os_desktop_xkb_keymap_\d+)\[\]\s*=(.*?);\n", re.S)
    result: dict[int, str] = {}
    for name, body in pattern.findall(text):
        parts = []
        for literal in re.findall(r'"(?:[^"\\]|\\.)*"', body):
            parts.append(ast.literal_eval(literal))
        result[int(name.rsplit("_", 1)[1])] = "".join(parts)
    return result


def build_dead_table(keymaps: dict[int, str]):
    table = [[[0, 0, 0, 0] for _ in range(128)] for _ in range(39)]
    counts = Counter()
    unknown = Counter()
    for layout, keymap in keymaps.items():
        keycodes: dict[str, int] = {}
        for match in re.finditer(r"<([^>]+)>\s*=\s*(\d+)\s*;", keymap):
            keycodes[match.group(1)] = int(match.group(2))
        # The serialized keymap can repeat key definitions in override
        # sections; the last definition for a key is the effective one.
        effective: dict[int, list[str]] = {}
        for match in re.finditer(r"key\s+<([^>]+)>\s*\{(.*?)\}\s*;", keymap, re.S):
            keyname = match.group(1)
            body = match.group(2)
            arrays = re.findall(r"\[(.*?)\]", body, re.S)
            if not arrays:
                continue
            symbols = [part.strip() for part in arrays[-1].split(",")]
            xkb_keycode = keycodes.get(keyname)
            if xkb_keycode is None:
                continue
            key = xkb_keycode - 8
            if 0 <= key < 128:
                effective[key] = symbols
        for key, symbols in effective.items():
            for level, symbol in enumerate(symbols[:4]):
                if symbol in DEAD:
                    table[layout][key][level] = DEAD[symbol]
                    counts[layout] += 1
                elif symbol.startswith("dead_"):
                    unknown[symbol] += 1
    return table, counts, unknown


def build_compositions():
    combining_to_dead: dict[int, list[int]] = {}
    for dead, mark in COMBINING.items():
        combining_to_dead.setdefault(mark, []).append(dead)
    compositions: dict[tuple[int, int], int] = {}
    for codepoint in range(0x110000):
        character = chr(codepoint)
        if unicodedata.combining(character) != 0:
            continue
        decomposition = unicodedata.normalize("NFD", character)
        if len(decomposition) != 2:
            continue
        mark = ord(decomposition[1])
        if not mark:
            continue
        for dead in combining_to_dead.get(mark, []):
            base = ord(decomposition[0])
            compositions.setdefault((base, dead), codepoint)
    return sorted((base, dead, composed)
                  for (base, dead), composed in compositions.items())


def write_dead_table(table):
    lines = [
        "#ifndef OS_DESKTOP_KEYBOARD_DEAD_GENERATED_H",
        "#define OS_DESKTOP_KEYBOARD_DEAD_GENERATED_H",
        "",
        "/* Generated by scripts/generate-dead-key-tables.py from the already",
        " * serialized XKB keymaps.  US and Dvorak keep no dead-key levels so",
        " * their existing Compose behavior is unchanged.  Do not edit by hand. */",
        "",
        "#include <stdint.h>",
        '#include "../include/abi/desktop_keyboard_layouts.h"',
        '#include "../include/abi/desktop_dead_keys.h"',
        "",
        "static const uint8_t",
        "    os_desktop_keyboard_dead_codes[OS_DESKTOP_KEYBOARD_LAYOUT_COUNT]",
        "                                    [128][4] = {",
    ]
    for layout in range(39):
        lines.append("    {")
        for key in range(128):
            values = table[layout][key]
            lines.append("        { 0x%02XU, 0x%02XU, 0x%02XU, 0x%02XU }," %
                         tuple(values))
        lines.append("    },")
    lines += ["};", "", "#endif", ""]
    DEAD_OUT.write_text("\n".join(lines), encoding="utf-8")


def write_compositions(compositions):
    lines = [
        "#ifndef OS_DESKTOP_DEAD_KEY_COMPOSITIONS_H",
        "#define OS_DESKTOP_DEAD_KEY_COMPOSITIONS_H",
        "",
        "/* Generated by scripts/generate-dead-key-tables.py from the Unicode",
        " * character database plus the dead-key enumeration.  Every entry is a",
        " * single precomposed character whose NFD form is base + one combining",
        " * mark.  Do not edit by hand. */",
        "",
        "#include <stddef.h>",
        "#include <stdint.h>",
        '#include "../include/abi/desktop_dead_keys.h"',
        "",
        "typedef struct {",
        "    uint32_t base;",
        "    uint8_t dead;",
        "    uint32_t composed;",
        "} os_desktop_dead_composition_t;",
        "",
        "static const os_desktop_dead_composition_t",
        "    os_desktop_dead_compositions[] = {",
    ]
    for base, dead, composed in compositions:
        dead_name = "OS_DESKTOP_DEAD_%s" % DEAD_NAMES[dead].replace(" ", "_")
        lines.append(
            "    { 0x%04XU, %s, 0x%04XU }," % (base, dead_name, composed))
    lines += [
        "};",
        "",
        "static inline uint32_t os_desktop_dead_compose(uint32_t base,",
        "                                                uint8_t dead) {",
        "    if (!base || !dead) return 0;",
        "    size_t low = 0;",
        "    size_t high = sizeof(os_desktop_dead_compositions) /",
        "                  sizeof(os_desktop_dead_compositions[0]);",
        "    while (low < high) {",
        "        size_t middle = low + (high - low) / 2U;",
        "        const os_desktop_dead_composition_t *entry =",
        "            &os_desktop_dead_compositions[middle];",
        "        if (entry->base < base ||",
        "            (entry->base == base && entry->dead < dead))",
        "            low = middle + 1U;",
        "        else",
        "            high = middle;",
        "    }",
        "    if (low < sizeof(os_desktop_dead_compositions) /",
        "                  sizeof(os_desktop_dead_compositions[0]) &&",
        "        os_desktop_dead_compositions[low].base == base &&",
        "        os_desktop_dead_compositions[low].dead == dead)",
        "        return os_desktop_dead_compositions[low].composed;",
        "    return 0;",
        "}",
        "",
        "static inline const char *os_desktop_dead_spacing(uint8_t dead) {",
        "    switch (dead) {",
    ]
    for dead in sorted(SPACING):
        dead_name = "OS_DESKTOP_DEAD_%s" % DEAD_NAMES[dead].replace(" ", "_")
        lines.append("    case %s: return %s;" % (dead_name, c_string(SPACING[dead])))
    lines += [
        "    default: return \"?\";",
        "    }",
        "}",
        "",
        "static inline const char *os_desktop_dead_name(uint8_t dead) {",
        "    switch (dead) {",
    ]
    for dead in sorted(DEAD_NAMES):
        dead_name = "OS_DESKTOP_DEAD_%s" % DEAD_NAMES[dead].replace(" ", "_")
        lines.append("    case %s: return %s;" % (dead_name, c_string(DEAD_NAMES[dead])))
    lines += [
        "    default: return \"\";",
        "    }",
        "}",
        "",
        "#endif",
        "",
    ]
    COMPOSE_OUT.write_text("\n".join(lines), encoding="utf-8")


def main() -> int:
    keymaps = load_keymaps()
    if sorted(keymaps) != list(range(2, 39)):
        raise SystemExit("unexpected generated keymap set: %s" % sorted(keymaps))
    table, counts, unknown = build_dead_table(keymaps)
    compositions = build_compositions()
    write_dead_table(table)
    write_compositions(compositions)
    print("dead-key layouts:", sum(1 for c in counts.values() if c))
    print("dead-key levels:", sum(counts.values()))
    print("unknown dead symbols:", sorted(unknown))
    print("composition entries:", len(compositions))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
