#ifndef OS_ABI_DESKTOP_LANGUAGE_H
#define OS_ABI_DESKTOP_LANGUAGE_H

/*
 * Desktop language and keyboard/input-method catalog.
 *
 * This is the single source of truth shared by the compositor, the Settings
 * application, the input-method service and host tests.  The catalog contains
 * exactly the 43 locales requested for the international input feature.  The
 * order is stable and is used as the persisted selection ID.
 *
 * The five IME entries describe open-data engines.  Their labels name the
 * data source; they are not presented as Microsoft's proprietary IMEs or
 * dictionaries.  Text committed by these engines is ordinary UTF-8.  The
 * compact dictionaries and the popup fallback font are generated from the
 * open lexical data in scripts/build-ime-dictionaries.py and staged under
 * /data/system/ime.  The small inline tables in desktop_input_engine.h are
 * only a fallback for hosts that do not load the data files.
 */

#include <stddef.h>
#include <stdint.h>

#include "desktop_keyboard_layouts.h"

#define OS_DESKTOP_LANGUAGE_COUNT 43U

enum {
    OS_DESKTOP_INPUT_KIND_KEYBOARD = 0,
    OS_DESKTOP_INPUT_KIND_IME = 1,
};

enum {
    OS_DESKTOP_IME_ENGINE_NONE = 0,
    OS_DESKTOP_IME_ENGINE_PINYIN = 1,
    OS_DESKTOP_IME_ENGINE_ZHUYIN = 2,
    OS_DESKTOP_IME_ENGINE_JAPANESE = 3,
    OS_DESKTOP_IME_ENGINE_HANGUL = 4,
    OS_DESKTOP_IME_ENGINE_TELEX = 5,
    OS_DESKTOP_IME_ENGINE_COUNT = 6,
};

typedef struct {
    const char *locale;          /* BCP-47 tag, unique in the catalog */
    const char *english_name;    /* English display name */
    const char *native_name;     /* Endonym, UTF-8 */
    const char *keyboard_label;  /* Keyboard/IME label shown in Settings */
    const char *script;          /* Dominant script, English name */
    uint8_t input_kind;          /* OS_DESKTOP_INPUT_KIND_* */
    uint8_t layout;              /* OS_DESKTOP_KEYBOARD_LAYOUT_* base layout */
    uint8_t ime_engine;          /* OS_DESKTOP_IME_ENGINE_* */
} os_desktop_language_entry_t;

static const os_desktop_language_entry_t g_os_desktop_languages[] = {
    { "ar-SA", "Arabic (Saudi Arabia)", "العربية",
      "Arabic (101)", "Arabic", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_ARABIC, OS_DESKTOP_IME_ENGINE_NONE },
    { "eu-ES", "Basque (Spain)", "euskara",
      "Spanish", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_BASQUE, OS_DESKTOP_IME_ENGINE_NONE },
    { "bg-BG", "Bulgarian (Bulgaria)", "български",
      "Bulgarian", "Cyrillic", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_BULGARIAN, OS_DESKTOP_IME_ENGINE_NONE },
    { "ca-ES", "Catalan (Spain)", "català",
      "Spanish (Catalan)", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_CATALAN, OS_DESKTOP_IME_ENGINE_NONE },
    { "zh-CN", "Chinese (Simplified, China)", "简体中文",
      "Pinyin (open dictionary)", "Chinese", OS_DESKTOP_INPUT_KIND_IME,
      OS_DESKTOP_KEYBOARD_LAYOUT_US, OS_DESKTOP_IME_ENGINE_PINYIN },
    { "zh-TW", "Chinese (Traditional, Taiwan)", "繁體中文",
      "Zhuyin (open dictionary)", "Chinese", OS_DESKTOP_INPUT_KIND_IME,
      OS_DESKTOP_KEYBOARD_LAYOUT_US, OS_DESKTOP_IME_ENGINE_ZHUYIN },
    { "hr-HR", "Croatian (Croatia)", "hrvatski",
      "Croatian", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_CROATIAN, OS_DESKTOP_IME_ENGINE_NONE },
    { "cs-CZ", "Czech (Czechia)", "čeština",
      "Czech", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_CZECH, OS_DESKTOP_IME_ENGINE_NONE },
    { "da-DK", "Danish (Denmark)", "dansk",
      "Danish", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_DANISH, OS_DESKTOP_IME_ENGINE_NONE },
    { "nl-NL", "Dutch (Netherlands)", "Nederlands",
      "US International", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_DUTCH, OS_DESKTOP_IME_ENGINE_NONE },
    { "en-US", "English (United States)", "English (United States)",
      "US", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_US, OS_DESKTOP_IME_ENGINE_NONE },
    { "en-GB", "English (United Kingdom)", "English (United Kingdom)",
      "UK", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_ENGLISH_UK, OS_DESKTOP_IME_ENGINE_NONE },
    { "et-EE", "Estonian (Estonia)", "eesti",
      "Estonian", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_ESTONIAN, OS_DESKTOP_IME_ENGINE_NONE },
    { "fi-FI", "Finnish (Finland)", "suomi",
      "Finnish", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_FINNISH, OS_DESKTOP_IME_ENGINE_NONE },
    { "fr-CA", "French (Canada)", "français (Canada)",
      "Canadian French", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_FRENCH_CA, OS_DESKTOP_IME_ENGINE_NONE },
    { "fr-FR", "French (France)", "français",
      "French", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_FRENCH, OS_DESKTOP_IME_ENGINE_NONE },
    { "gl-ES", "Galician (Spain)", "galego",
      "Spanish", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_GALICIAN, OS_DESKTOP_IME_ENGINE_NONE },
    { "de-DE", "German (Germany)", "Deutsch",
      "German", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_GERMAN, OS_DESKTOP_IME_ENGINE_NONE },
    { "el-GR", "Greek (Greece)", "Ελληνικά",
      "Greek", "Greek", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_GREEK, OS_DESKTOP_IME_ENGINE_NONE },
    { "he-IL", "Hebrew (Israel)", "עברית",
      "Hebrew", "Hebrew", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_HEBREW, OS_DESKTOP_IME_ENGINE_NONE },
    { "hu-HU", "Hungarian (Hungary)", "magyar",
      "Hungarian", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_HUNGARIAN, OS_DESKTOP_IME_ENGINE_NONE },
    { "id-ID", "Indonesian (Indonesia)", "Bahasa Indonesia",
      "US", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_INDONESIAN, OS_DESKTOP_IME_ENGINE_NONE },
    { "it-IT", "Italian (Italy)", "italiano",
      "Italian", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_ITALIAN, OS_DESKTOP_IME_ENGINE_NONE },
    { "ja-JP", "Japanese (Japan)", "日本語",
      "Japanese Romaji (EDICT2)", "Japanese", OS_DESKTOP_INPUT_KIND_IME,
      OS_DESKTOP_KEYBOARD_LAYOUT_US, OS_DESKTOP_IME_ENGINE_JAPANESE },
    { "ko-KR", "Korean (Korea)", "한국어",
      "Korean 2-Beolsik (word list)", "Korean", OS_DESKTOP_INPUT_KIND_IME,
      OS_DESKTOP_KEYBOARD_LAYOUT_US, OS_DESKTOP_IME_ENGINE_HANGUL },
    { "lv-LV", "Latvian (Latvia)", "latviešu",
      "Latvian", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_LATVIAN, OS_DESKTOP_IME_ENGINE_NONE },
    { "lt-LT", "Lithuanian (Lithuania)", "lietuvių",
      "Lithuanian", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_LITHUANIAN, OS_DESKTOP_IME_ENGINE_NONE },
    { "nb-NO", "Norwegian Bokmål (Norway)", "norsk bokmål",
      "Norwegian", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_NORWEGIAN, OS_DESKTOP_IME_ENGINE_NONE },
    { "pl-PL", "Polish (Poland)", "polski",
      "Polish (Programmers)", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_POLISH, OS_DESKTOP_IME_ENGINE_NONE },
    { "pt-BR", "Portuguese (Brazil)", "português (Brasil)",
      "Brazilian ABNT2", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_PORTUGUESE_BR, OS_DESKTOP_IME_ENGINE_NONE },
    { "pt-PT", "Portuguese (Portugal)", "português",
      "Portuguese", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_PORTUGUESE_PT, OS_DESKTOP_IME_ENGINE_NONE },
    { "ro-RO", "Romanian (Romania)", "română",
      "Romanian (Standard)", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_ROMANIAN, OS_DESKTOP_IME_ENGINE_NONE },
    { "ru-RU", "Russian (Russia)", "русский",
      "Russian", "Cyrillic", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_RUSSIAN, OS_DESKTOP_IME_ENGINE_NONE },
    { "sr-Latn-RS", "Serbian (Latin, Serbia)", "srpski (latinica)",
      "Serbian (Latin)", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_SERBIAN_LATIN, OS_DESKTOP_IME_ENGINE_NONE },
    { "sk-SK", "Slovak (Slovakia)", "slovenčina",
      "Slovak", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_SLOVAK, OS_DESKTOP_IME_ENGINE_NONE },
    { "sl-SI", "Slovenian (Slovenia)", "slovenščina",
      "Slovenian", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_SLOVENIAN, OS_DESKTOP_IME_ENGINE_NONE },
    { "es-MX", "Spanish (Mexico)", "español (México)",
      "Latin American", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_SPANISH_MX, OS_DESKTOP_IME_ENGINE_NONE },
    { "es-ES", "Spanish (Spain)", "español",
      "Spanish", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_SPANISH, OS_DESKTOP_IME_ENGINE_NONE },
    { "sv-SE", "Swedish (Sweden)", "svenska",
      "Swedish", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_SWEDISH, OS_DESKTOP_IME_ENGINE_NONE },
    { "th-TH", "Thai (Thailand)", "ไทย",
      "Thai Kedmanee", "Thai", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_THAI, OS_DESKTOP_IME_ENGINE_NONE },
    { "tr-TR", "Turkish (Turkey)", "Türkçe",
      "Turkish Q", "Latin", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_TURKISH, OS_DESKTOP_IME_ENGINE_NONE },
    { "uk-UA", "Ukrainian (Ukraine)", "українська",
      "Ukrainian (Enhanced)", "Cyrillic", OS_DESKTOP_INPUT_KIND_KEYBOARD,
      OS_DESKTOP_KEYBOARD_LAYOUT_UKRAINIAN, OS_DESKTOP_IME_ENGINE_NONE },
    { "vi-VN", "Vietnamese (Vietnam)", "Tiếng Việt",
      "Vietnamese Telex (word list)", "Latin", OS_DESKTOP_INPUT_KIND_IME,
      OS_DESKTOP_KEYBOARD_LAYOUT_US, OS_DESKTOP_IME_ENGINE_TELEX },
};

_Static_assert(sizeof(g_os_desktop_languages) /
               sizeof(g_os_desktop_languages[0]) == OS_DESKTOP_LANGUAGE_COUNT,
               "language catalog must contain exactly 43 entries");

static inline uint32_t os_desktop_language_count(void) {
    return (uint32_t)(sizeof(g_os_desktop_languages) /
                      sizeof(g_os_desktop_languages[0]));
}

static inline int os_desktop_language_ascii_equal_ci(unsigned char a,
                                                     unsigned char b) {
    if (a >= 'A' && a <= 'Z') a = (unsigned char)(a + ('a' - 'A'));
    if (b >= 'A' && b <= 'Z') b = (unsigned char)(b + ('a' - 'A'));
    return a == b;
}

static inline int os_desktop_language_strcmp(const char *a, const char *b) {
    if (!a || !b) return a == b ? 0 : (a ? 1 : -1);
    while (*a && *b && *a == *b) { ++a; ++b; }
    return (unsigned char)*a - (unsigned char)*b;
}

/* Exact, case-sensitive BCP-47 lookup.  Returns the catalog index or -1. */
static inline int os_desktop_language_find(const char *locale) {
    if (!locale) return -1;
    for (uint32_t i = 0; i < OS_DESKTOP_LANGUAGE_COUNT; ++i) {
        if (os_desktop_language_strcmp(g_os_desktop_languages[i].locale,
                                       locale) == 0)
            return (int)i;
    }
    return -1;
}

/* Case-insensitive ASCII substring search over the fields a person can type.
 * Native names are not ASCII-searchable by design; the UI shows English names
 * and keyboard labels because the system bitmap font only covers Latin-1. */
static inline int os_desktop_language_matches(
        const os_desktop_language_entry_t *entry, const char *query) {
    if (!entry) return 0;
    if (!query || !query[0]) return 1;
    const char *fields[] = { entry->locale, entry->english_name,
                             entry->keyboard_label, entry->script };
    size_t qlen = 0;
    while (query[qlen]) ++qlen;
    for (size_t f = 0; f < sizeof(fields) / sizeof(fields[0]); ++f) {
        const char *text = fields[f];
        if (!text) continue;
        size_t tlen = 0;
        while (text[tlen]) ++tlen;
        if (qlen > tlen) continue;
        for (size_t i = 0; i + qlen <= tlen; ++i) {
            size_t j = 0;
            for (; j < qlen; ++j) {
                if (!os_desktop_language_ascii_equal_ci(
                        (unsigned char)text[i + j],
                        (unsigned char)query[j]))
                    break;
            }
            if (j == qlen) return 1;
        }
    }
    return 0;
}

/* Layout -> preferred locale.  US resolves to en-US rather than an IME locale
 * that happens to share the US base layout.  Dvorak has no catalog locale. */
static inline int os_desktop_language_for_layout(uint32_t layout) {
    if (layout == OS_DESKTOP_KEYBOARD_LAYOUT_DVORAK) return -1;
    if (layout == OS_DESKTOP_KEYBOARD_LAYOUT_US) {
        int index = os_desktop_language_find("en-US");
        return index >= 0 ? index : -1;
    }
    for (uint32_t i = 0; i < OS_DESKTOP_LANGUAGE_COUNT; ++i) {
        const os_desktop_language_entry_t *entry = &g_os_desktop_languages[i];
        if (entry->input_kind == OS_DESKTOP_INPUT_KIND_KEYBOARD &&
            entry->layout == layout)
            return (int)i;
    }
    return -1;
}

/* Selection ID 0 always means the first catalog entry; a missing or invalid
 * ID is normalized to whatever the caller supplies as fallback. */
static inline uint32_t os_desktop_language_normalize(uint32_t id,
                                                     uint32_t fallback) {
    return id < OS_DESKTOP_LANGUAGE_COUNT ? id : fallback;
}

#endif
