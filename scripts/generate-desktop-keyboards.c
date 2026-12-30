/*
 * Generate the embedded Unicode key tables and XKB keymaps for the 39 direct
 * desktop keyboard layouts.  This is a host tool: it links against the
 * system libxkbcommon and the system XKB data, and is not part of the guest.
 *
 * Usage:
 *   cc -O2 $(pkg-config --cflags --libs xkbcommon) \
 *      scripts/generate-desktop-keyboards.c -o build/generate-desktop-keyboards
 *   build/generate-desktop-keyboards kernel/user
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <xkbcommon/xkbcommon.h>

#include "../kernel/include/abi/desktop_keyboard_layouts.h"

typedef struct {
    uint32_t id;
    const char *name;
    const char *layout;
    const char *variant;
} layout_source_t;

static const layout_source_t g_sources[] = {
    { OS_DESKTOP_KEYBOARD_LAYOUT_US, "us", "us", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_DVORAK, "dvorak", "us", "dvorak" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_ARABIC, "arabic", "ara", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_BASQUE, "basque", "es", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_BULGARIAN, "bulgarian", "bg", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_CATALAN, "catalan", "es", "cat" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_CROATIAN, "croatian", "hr", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_CZECH, "czech", "cz", "winkeys" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_DANISH, "danish", "dk", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_DUTCH, "dutch", "us", "intl" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_ENGLISH_UK, "english_uk", "gb", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_ESTONIAN, "estonian", "ee", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_FINNISH, "finnish", "fi", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_FRENCH_CA, "french_ca", "ca", "fr" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_FRENCH, "french", "fr", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_GALICIAN, "galician", "es", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_GERMAN, "german", "de", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_GREEK, "greek", "gr", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_HEBREW, "hebrew", "il", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_HUNGARIAN, "hungarian", "hu", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_INDONESIAN, "indonesian", "us", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_ITALIAN, "italian", "it", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_LATVIAN, "latvian", "lv", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_LITHUANIAN, "lithuanian", "lt", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_NORWEGIAN, "norwegian", "no", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_POLISH, "polish", "pl", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_PORTUGUESE_BR, "portuguese_br", "br", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_PORTUGUESE_PT, "portuguese_pt", "pt", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_ROMANIAN, "romanian", "ro", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_RUSSIAN, "russian", "ru", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_SERBIAN_LATIN, "serbian_latin", "rs", "latin" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_SLOVAK, "slovak", "sk", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_SLOVENIAN, "slovenian", "si", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_SPANISH_MX, "spanish_mx", "latam", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_SPANISH, "spanish", "es", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_SWEDISH, "swedish", "se", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_THAI, "thai", "th", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_TURKISH, "turkish", "tr", "" },
    { OS_DESKTOP_KEYBOARD_LAYOUT_UKRAINIAN, "ukrainian", "ua", "" },
};

#define KEYCODE_COUNT 128U

static int is_letter(uint32_t cp) {
    return (cp >= 0x0041U && cp <= 0x005AU) ||
           (cp >= 0x0061U && cp <= 0x007AU) ||
           (cp >= 0x00C0U && cp <= 0x02AFU) ||
           (cp >= 0x0370U && cp <= 0x052FU) ||
           (cp >= 0x0590U && cp <= 0x06FFU) ||
           (cp >= 0x0E00U && cp <= 0x0E7FU) ||
           (cp >= 0x1E00U && cp <= 0x1EFFU) ||
           (cp >= 0x3040U && cp <= 0x30FFU) ||
           (cp >= 0x4E00U && cp <= 0x9FFFU) ||
           (cp >= 0xAC00U && cp <= 0xD7AFU);
}

static uint32_t keysym_unicode(xkb_keysym_t sym) {
    if (!sym) return 0;
    uint32_t cp = xkb_keysym_to_utf32(sym);
    if (cp < 32U || cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU))
        return 0;
    return cp;
}

static void emit_c_string(FILE *out, const char *name, const char *text) {
    fprintf(out, "static const char %s[] =\n", name);
    const char *cursor = text;
    while (*cursor) {
        const char *end = strchr(cursor, '\n');
        size_t length = end ? (size_t)(end - cursor) : strlen(cursor);
        fputc(' ', out);
        fputc(' ', out);
        fputc(' ', out);
        fputc(' ', out);
        fputc('"', out);
        for (size_t i = 0; i < length; ++i) {
            unsigned char c = (unsigned char)cursor[i];
            if (c == '\\') fputs("\\\\", out);
            else if (c == '"') fputs("\\\"", out);
            else if (c == '\t') fputs("\\t", out);
            else if (c == '\r') fputs("\\r", out);
            else if (c < 32U || c >= 127U) fprintf(out, "\\%03o", c);
            else fputc(c, out);
        }
        if (end) fputs("\\n", out);
        fputs("\"\n", out);
        if (!end) break;
        cursor = end + 1;
    }
    fprintf(out, ";\n");
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <kernel/user output directory>\n", argv[0]);
        return 2;
    }
    if (sizeof(g_sources) / sizeof(g_sources[0]) !=
        OS_DESKTOP_KEYBOARD_LAYOUT_COUNT) {
        fprintf(stderr, "layout source count does not match ABI enum\n");
        return 1;
    }
    for (size_t i = 0; i < sizeof(g_sources) / sizeof(g_sources[0]); ++i) {
        if (g_sources[i].id != i) {
            fprintf(stderr, "layout source IDs must be contiguous and ordered\n");
            return 1;
        }
    }

    struct xkb_context *context =
        xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (!context) {
        fprintf(stderr, "xkb_context_new failed\n");
        return 1;
    }
    xkb_context_set_log_level(context, XKB_LOG_LEVEL_ERROR);

    char table_path[4096];
    char map_path[4096];
    snprintf(table_path, sizeof(table_path), "%s/desktop_keyboard_layouts.h", argv[1]);
    snprintf(map_path, sizeof(map_path), "%s/desktop_xkb_keymaps.h", argv[1]);
    FILE *table = fopen(table_path, "wb");
    FILE *maps = fopen(map_path, "wb");
    if (!table || !maps) {
        fprintf(stderr, "cannot open output headers in %s\n", argv[1]);
        return 1;
    }

    int altgr_status[OS_DESKTOP_KEYBOARD_LAYOUT_COUNT] = {0};
    xkb_keysym_t level3_sym = xkb_keysym_from_name("ISO_Level3_Shift",
                                                   XKB_KEYSYM_CASE_INSENSITIVE);
    xkb_keysym_t mode_switch_sym = xkb_keysym_from_name("Mode_switch",
                                                        XKB_KEYSYM_CASE_INSENSITIVE);
    fprintf(table,
        "#ifndef OS_DESKTOP_KEYBOARD_LAYOUTS_GENERATED_H\n"
        "#define OS_DESKTOP_KEYBOARD_LAYOUTS_GENERATED_H\n\n"
        "/* Generated by scripts/generate-desktop-keyboards.c from the host\n"
        " * libxkbcommon and /usr/share/X11/xkb.  Do not edit by hand. */\n\n"
        "#include <stdint.h>\n"
        "#include \"../include/abi/desktop_keyboard_layouts.h\"\n\n"
        "typedef struct {\n"
        "    uint32_t cp[4]; /* base, Shift, AltGr, Shift+AltGr */\n"
        "    uint8_t case_pair; /* bit 0: base/Shift, bit 1: AltGr/Shift+AltGr */\n"
        "} os_desktop_key_char_t;\n\n"
        "static const os_desktop_key_char_t\n"
        "    os_desktop_keyboard_layouts[OS_DESKTOP_KEYBOARD_LAYOUT_COUNT]\n"
        "                                [%u] = {\n", KEYCODE_COUNT);
    fprintf(maps,
        "#ifndef OS_DESKTOP_XKB_KEYMAPS_GENERATED_H\n"
        "#define OS_DESKTOP_XKB_KEYMAPS_GENERATED_H\n\n"
        "/* Generated by scripts/generate-desktop-keyboards.c.  US and Dvorak use\n"
        " * the compositor's existing Compose-aware maps in wayland_keymap.h and\n"
        " * wayland_keymap_dvorak.h; every other layout is a complete keymap\n"
        " * serialized by libxkbcommon.  Do not edit by hand. */\n\n"
        "#include <stddef.h>\n"
        "#include \"../include/abi/desktop_keyboard_layouts.h\"\n\n");

    for (size_t i = 0; i < sizeof(g_sources) / sizeof(g_sources[0]); ++i) {
        const layout_source_t *source = &g_sources[i];
        struct xkb_rule_names names = {
            .rules = "evdev",
            .model = "pc105",
            .layout = source->layout,
            .variant = source->variant,
            .options = "",
        };
        struct xkb_keymap *keymap = xkb_keymap_new_from_names(
            context, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
        if (!keymap) {
            fprintf(stderr, "cannot build keymap %s (%s/%s)\n", source->name,
                    source->layout, source->variant);
            return 1;
        }
        if (source->id > 1U) {
            const xkb_keysym_t *right_alt_syms = NULL;
            int right_alt_count = xkb_keymap_key_get_syms_by_level(
                keymap, 100U + 8U, 0, 0, &right_alt_syms);
            if (right_alt_count == 1 && right_alt_syms &&
                (right_alt_syms[0] == level3_sym ||
                 right_alt_syms[0] == mode_switch_sym))
                altgr_status[source->id] = 1;
            char *serialized = xkb_keymap_get_as_string(
                keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
            if (!serialized) {
                fprintf(stderr, "cannot serialize keymap %s\n", source->name);
                return 1;
            }
            char symbol[96];
            snprintf(symbol, sizeof(symbol), "os_desktop_xkb_keymap_%u",
                     source->id);
            emit_c_string(maps, symbol, serialized);
            free(serialized);
        }
        fprintf(table, "    { /* %u %s */\n", source->id, source->name);
        for (uint32_t key = 0; key < KEYCODE_COUNT; ++key) {
            xkb_keycode_t xkb_key = (xkb_keycode_t)key + 8U;
            xkb_keysym_t symbols[4] = {0};
            uint32_t codepoints[4] = {0};
            int levels = xkb_keymap_num_levels_for_key(keymap, xkb_key, 0);
            if (levels > 4) levels = 4;
            for (int level = 0; level < levels; ++level) {
                const xkb_keysym_t *level_symbols = NULL;
                int count = xkb_keymap_key_get_syms_by_level(
                    keymap, xkb_key, 0, level, &level_symbols);
                if (count == 1 && level_symbols)
                    symbols[level] = level_symbols[0];
                codepoints[level] = keysym_unicode(symbols[level]);
            }
            uint8_t case_pair = 0;
            if (is_letter(codepoints[0]) && is_letter(codepoints[1]) &&
                codepoints[0] != codepoints[1])
                case_pair |= 1U;
            if (is_letter(codepoints[2]) && is_letter(codepoints[3]) &&
                codepoints[2] != codepoints[3])
                case_pair |= 2U;
            fprintf(table, "        { { 0x%04XU, 0x%04XU, 0x%04XU, 0x%04XU }, %u },\n",
                    codepoints[0], codepoints[1], codepoints[2],
                    codepoints[3], (unsigned)case_pair);
            if (key + 1U == KEYCODE_COUNT) fprintf(table, "    },\n");
        }
        printf("generated %-16s layout=%-6s variant=%s\n", source->name,
               source->layout, source->variant[0] ? source->variant : "-");
        xkb_keymap_unref(keymap);
    }
    fprintf(table, "};\n\n#endif\n");
    fprintf(maps, "static const char *const\n"
                  "    os_desktop_xkb_keymaps[OS_DESKTOP_KEYBOARD_LAYOUT_COUNT] = {\n");
    fprintf(maps, "    NULL, NULL,\n");
    for (size_t i = 0; i < sizeof(g_sources) / sizeof(g_sources[0]); ++i) {
        if (g_sources[i].id > 1U)
            fprintf(maps, "    os_desktop_xkb_keymap_%u,\n", g_sources[i].id);
    }
    fprintf(maps, "};\n\nstatic const size_t\n"
                  "    os_desktop_xkb_keymap_sizes[OS_DESKTOP_KEYBOARD_LAYOUT_COUNT] = {\n");
    fprintf(maps, "    0, 0,\n");
    for (size_t i = 0; i < sizeof(g_sources) / sizeof(g_sources[0]); ++i) {
        if (g_sources[i].id > 1U)
            fprintf(maps, "    sizeof(os_desktop_xkb_keymap_%u),\n",
                    g_sources[i].id);
    }
    fprintf(maps, "};\n\nstatic const uint8_t\n"
                  "    os_desktop_xkb_altgr[OS_DESKTOP_KEYBOARD_LAYOUT_COUNT] = {\n    ");
    for (size_t i = 0; i < sizeof(g_sources) / sizeof(g_sources[0]); ++i)
        fprintf(maps, "%u%s", g_sources[i].id <= 1U ? 0U
                            : (unsigned)altgr_status[g_sources[i].id],
                i + 1U == sizeof(g_sources) / sizeof(g_sources[0]) ? ",\n"
                                                                   : ", ");
    fprintf(maps, "};\n\n#endif\n");

    fclose(table);
    fclose(maps);
    xkb_context_unref(context);
    return 0;
}
