#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "abi/desktop_input_language_config.h"
#include "abi/desktop_language.h"
#include "desktop_input_engine.h"
#include "desktop_keyboard_input.h"

static int failures;

static void check(int condition, const char *label) {
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", label);
        ++failures;
    }
}

static void check_text(const char *actual, const char *expected,
                       const char *label) {
    if (!actual || !expected || strcmp(actual, expected) != 0) {
        fprintf(stderr, "FAIL: %s (got \"%s\", want \"%s\")\n", label,
                actual ? actual : "(null)", expected ? expected : "(null)");
        ++failures;
    }
}

static void check_cp(uint32_t layout, uint32_t key, int shift, int caps,
                     int altgr, uint32_t expected, const char *label) {
    uint32_t actual = os_desktop_keyboard_char(layout, key, shift, caps, altgr);
    if (actual != expected) {
        fprintf(stderr, "FAIL: %s (got U+%04X, want U+%04X)\n", label,
                actual, expected);
        ++failures;
    }
}

static void type_ascii(os_desktop_ime_state_t *state, const char *text) {
    for (const char *p = text; *p; ++p)
        (void)os_desktop_ime_char(state, (unsigned char)*p);
}

static void engine_begin(os_desktop_ime_state_t *state, uint8_t engine) {
    os_desktop_ime_init(state, engine);
}

static const char *const g_expected_locales[OS_DESKTOP_LANGUAGE_COUNT] = {
    "ar-SA", "eu-ES", "bg-BG", "ca-ES", "zh-CN", "zh-TW", "hr-HR",
    "cs-CZ", "da-DK", "nl-NL", "en-US", "en-GB", "et-EE", "fi-FI",
    "fr-CA", "fr-FR", "gl-ES", "de-DE", "el-GR", "he-IL", "hu-HU",
    "id-ID", "it-IT", "ja-JP", "ko-KR", "lv-LV", "lt-LT", "nb-NO",
    "pl-PL", "pt-BR", "pt-PT", "ro-RO", "ru-RU", "sr-Latn-RS",
    "sk-SK", "sl-SI", "es-MX", "es-ES", "sv-SE", "th-TH", "tr-TR",
    "uk-UA", "vi-VN",
};

static void test_catalog(void) {
    check(OS_DESKTOP_LANGUAGE_COUNT == 43U, "catalog count is 43");
    check(os_desktop_language_count() == 43U, "catalog runtime count is 43");
    check(OS_DESKTOP_KEYBOARD_LAYOUT_COUNT == 39U,
          "39 direct layouts including US and Dvorak");
    uint32_t keyboard_entries = 0;
    uint32_t ime_entries = 0;
    int layouts_seen[OS_DESKTOP_KEYBOARD_LAYOUT_COUNT] = {0};
    for (uint32_t i = 0; i < OS_DESKTOP_LANGUAGE_COUNT; ++i) {
        const os_desktop_language_entry_t *entry = &g_os_desktop_languages[i];
        check_text(entry->locale, g_expected_locales[i], "locale order");
        if (!entry->locale || !entry->english_name || !entry->native_name ||
            !entry->keyboard_label || !entry->script) {
            fprintf(stderr, "FAIL: catalog entry %u has null field\n", i);
            ++failures;
        }
        check(entry->layout < OS_DESKTOP_KEYBOARD_LAYOUT_COUNT,
              "catalog layout valid");
        check(entry->ime_engine < OS_DESKTOP_IME_ENGINE_COUNT,
              "catalog engine valid");
        check(entry->input_kind == OS_DESKTOP_INPUT_KIND_KEYBOARD ||
              entry->input_kind == OS_DESKTOP_INPUT_KIND_IME,
              "catalog kind valid");
        if (entry->input_kind == OS_DESKTOP_INPUT_KIND_KEYBOARD) {
            ++keyboard_entries;
            check(entry->ime_engine == OS_DESKTOP_IME_ENGINE_NONE,
                  "keyboard locale has no IME engine");
        } else {
            ++ime_entries;
            check(entry->ime_engine != OS_DESKTOP_IME_ENGINE_NONE,
                  "IME locale has an engine");
            check(entry->layout == OS_DESKTOP_KEYBOARD_LAYOUT_US,
                  "IME locale uses US base layout");
        }
        if (!layouts_seen[entry->layout]) {
            layouts_seen[entry->layout] = 1;
        }
        for (uint32_t j = 0; j < i; ++j)
            if (strcmp(entry->locale, g_os_desktop_languages[j].locale) == 0) {
                fprintf(stderr, "FAIL: duplicate locale %s\n", entry->locale);
                ++failures;
            }
    }
    check(keyboard_entries == 38U, "38 non-IME catalog entries");
    check(ime_entries == 5U, "5 IME catalog entries");
    for (uint32_t layout = 0; layout < OS_DESKTOP_KEYBOARD_LAYOUT_COUNT;
         ++layout) {
        if (layout == OS_DESKTOP_KEYBOARD_LAYOUT_DVORAK) continue;
        check(layouts_seen[layout], "every non-Dvorak layout has a locale");
    }
    check(layouts_seen[OS_DESKTOP_KEYBOARD_LAYOUT_DVORAK] == 0,
          "Dvorak is not a catalog locale");
    check(os_desktop_language_find("en-US") == 10, "en-US index");
    check(os_desktop_language_find("fr-FR") == 15, "fr-FR index");
    check(os_desktop_language_find("zh-CN") == 4, "zh-CN index");
    check(os_desktop_language_find("zh-TW") == 5, "zh-TW index");
    check(os_desktop_language_find("ja-JP") == 23, "ja-JP index");
    check(os_desktop_language_find("ko-KR") == 24, "ko-KR index");
    check(os_desktop_language_find("vi-VN") == 42, "vi-VN index");
    check(os_desktop_language_find("xx-XX") < 0, "unknown locale");
    check(os_desktop_language_for_layout(OS_DESKTOP_KEYBOARD_LAYOUT_US) == 10,
          "US layout resolves to en-US");
    check(os_desktop_language_for_layout(OS_DESKTOP_KEYBOARD_LAYOUT_DVORAK) < 0,
          "Dvorak has no locale");
    check(os_desktop_language_matches(&g_os_desktop_languages[15], "French"),
          "catalog search French");
    check(os_desktop_language_matches(&g_os_desktop_languages[4], "pinyin"),
          "catalog search pinyin");
    check(!os_desktop_language_matches(&g_os_desktop_languages[4], "German"),
          "catalog search rejects unrelated text");
    check(g_os_desktop_languages[4].ime_engine == OS_DESKTOP_IME_ENGINE_PINYIN,
          "zh-CN engine");
    check(g_os_desktop_languages[5].ime_engine == OS_DESKTOP_IME_ENGINE_ZHUYIN,
          "zh-TW engine");
    check(g_os_desktop_languages[23].ime_engine == OS_DESKTOP_IME_ENGINE_JAPANESE,
          "ja-JP engine");
    check(g_os_desktop_languages[24].ime_engine == OS_DESKTOP_IME_ENGINE_HANGUL,
          "ko-KR engine");
    check(g_os_desktop_languages[42].ime_engine == OS_DESKTOP_IME_ENGINE_TELEX,
          "vi-VN engine");
}

static void test_keyboard_tables(void) {
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_US, 30, 0, 0, 0, 'a', "US a");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_US, 30, 1, 0, 0, 'A', "US A");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_US, 30, 0, 1, 0, 'A', "US caps A");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_US, 3, 0, 0, 0, '2', "US 2");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_US, 3, 1, 0, 0, '@', "US @");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_US, 3, 0, 1, 0, '2',
             "US caps must not turn 2 into @");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_DVORAK, 16, 0, 0, 0, '\'', "Dvorak q");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_DVORAK, 30, 0, 0, 0, 'a', "Dvorak a");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_GERMAN, 26, 0, 0, 0, 0x00FC,
             "German ue");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_GERMAN, 26, 1, 0, 0, 0x00DC,
             "German UE");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_GERMAN, 12, 0, 0, 0, 0x00DF,
             "German sharp s");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_FRENCH, 3, 0, 0, 0, 0x00E9,
             "French e acute");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_FRENCH, 16, 0, 0, 0, 'a',
             "French AZERTY a");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_FRENCH, 30, 0, 0, 0, 'q',
             "French AZERTY q");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_SPANISH, 39, 0, 0, 0, 0x00F1,
             "Spanish n tilde");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_SPANISH_MX, 13, 0, 0, 0, 0x00BF,
             "Latin American inverted question");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_RUSSIAN, 30, 0, 0, 0, 0x0444,
             "Russian ef");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_RUSSIAN, 16, 0, 0, 0, 0x0439,
             "Russian short i");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_GREEK, 30, 0, 0, 0, 0x03B1,
             "Greek alpha");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_HEBREW, 30, 0, 0, 0, 0x05E9,
             "Hebrew shin");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_ARABIC, 30, 0, 0, 0, 0x0634,
             "Arabic sheen");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_THAI, 30, 0, 0, 0, 0x0E1F,
             "Thai fo");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_TURKISH, 39, 0, 0, 0, 0x015F,
             "Turkish s cedilla");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_TURKISH, 23, 0, 0, 0, 0x0131,
             "Turkish dotless i");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_POLISH, 30, 0, 0, 1, 0x0105,
             "Polish altgr a ogonek");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_CZECH, 3, 0, 0, 0, 0x011B,
             "Czech e caron");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_PORTUGUESE_BR, 39, 0, 0, 0, 0x00E7,
             "Brazilian cedilla");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_PORTUGUESE_PT, 13, 0, 0, 0, 0x00AB,
             "Portuguese guillemot");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_SERBIAN_LATIN, 26, 0, 0, 0, 0x0161,
             "Serbian Latin s caron");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_SLOVAK, 3, 0, 0, 0, 0x013E,
             "Slovak l caron");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_SLOVENIAN, 26, 0, 0, 0, 0x0161,
             "Slovenian s caron");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_UKRAINIAN, 16, 0, 0, 0, 0x0439,
             "Ukrainian short i");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_ROMANIAN, 30, 0, 0, 1, 0x0103,
             "Romanian altgr a breve");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_LATVIAN, 30, 0, 0, 1, 0x0101,
             "Latvian altgr a macron");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_HUNGARIAN, 11, 0, 0, 0, 0x00F6,
             "Hungarian o diaeresis");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_NORWEGIAN, 39, 0, 0, 0, 0x00F8,
             "Norwegian o stroke");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_DANISH, 39, 0, 0, 0, 0x00E6,
             "Danish ae");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_SWEDISH, 39, 0, 0, 0, 0x00F6,
             "Swedish o diaeresis");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_FINNISH, 39, 0, 0, 0, 0x00F6,
             "Finnish o diaeresis");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_ESTONIAN, 26, 0, 0, 0, 0x00FC,
             "Estonian u diaeresis");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_CROATIAN, 26, 0, 0, 0, 0x0161,
             "Croatian s caron");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_BULGARIAN, 17, 0, 0, 0, 0x0443,
             "Bulgarian u");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_ITALIAN, 13, 0, 0, 0, 0x00EC,
             "Italian i grave");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_DUTCH, 18, 0, 0, 1, 0x00E9,
             "Dutch altgr e acute");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_ENGLISH_UK, 4, 1, 0, 0, 0x00A3,
             "UK shift 3 pound");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_ENGLISH_UK, 43, 0, 0, 0, '#',
             "UK hash");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_FRENCH_CA, 53, 0, 0, 0, 0x00E9,
             "Canadian French e acute");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_BASQUE, 39, 0, 0, 0, 0x00F1,
             "Basque Spanish n tilde");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_GALICIAN, 39, 0, 0, 0, 0x00F1,
             "Galician Spanish n tilde");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_CATALAN, 43, 0, 0, 0, 0x00E7,
             "Catalan c cedilla");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_INDONESIAN, 30, 0, 0, 0, 'a',
             "Indonesian US a");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_INDONESIAN, 3, 1, 0, 0, '@',
             "Indonesian US at");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_RUSSIAN, 30, 0, 1, 0, 0x0424,
             "Russian caps ef");
    check_cp(OS_DESKTOP_KEYBOARD_LAYOUT_RUSSIAN, 30, 1, 0, 0, 0x0424,
             "Russian shift ef");
}

static void test_pinyin(void) {
    os_desktop_ime_state_t state;
    char commit[OS_DESKTOP_IME_TEXT_MAX];
    engine_begin(&state, OS_DESKTOP_IME_ENGINE_PINYIN);
    type_ascii(&state, "ni");
    check_text(state.preedit, "ni", "pinyin preedit");
    check(state.candidate_count >= 1, "pinyin ni candidates");
    check_text(state.candidates[0], "你", "pinyin ni first candidate");
    check(os_desktop_ime_space(&state), "pinyin space handled");
    check(os_desktop_ime_take_commit(&state, commit, sizeof(commit)),
          "pinyin commit pending");
    check_text(commit, "你", "pinyin space commits first");
    check_text(state.preedit, "", "pinyin preedit cleared");

    engine_begin(&state, OS_DESKTOP_IME_ENGINE_PINYIN);
    type_ascii(&state, "nihao");
    check(state.candidate_count >= 1, "pinyin nihao candidates");
    check_text(state.candidates[0], "你好", "pinyin nihao first candidate");
    check(os_desktop_ime_enter(&state), "pinyin enter handled");
    check(os_desktop_ime_take_commit(&state, commit, sizeof(commit)),
          "pinyin enter commit");
    check_text(commit, "你好", "pinyin enter commits candidate");

    engine_begin(&state, OS_DESKTOP_IME_ENGINE_PINYIN);
    type_ascii(&state, "zhong");
    check(state.candidate_count >= 1, "pinyin zhong candidates");
    type_ascii(&state, "1");
    check(os_desktop_ime_take_commit(&state, commit, sizeof(commit)),
          "pinyin digit commit");
    check_text(commit, "中", "pinyin digit selects first");

    engine_begin(&state, OS_DESKTOP_IME_ENGINE_PINYIN);
    type_ascii(&state, "xiexie");
    check(state.candidate_count >= 1, "pinyin xiexie candidates");
    check_text(state.candidates[0], "谢谢", "pinyin xiexie phrase");

    engine_begin(&state, OS_DESKTOP_IME_ENGINE_PINYIN);
    type_ascii(&state, "ni");
    check(os_desktop_ime_backspace(&state), "pinyin backspace handled");
    check_text(state.preedit, "n", "pinyin backspace preedit");
    check(os_desktop_ime_escape(&state), "pinyin escape handled");
    check(!os_desktop_ime_take_commit(&state, commit, sizeof(commit)),
          "pinyin escape does not commit");

    engine_begin(&state, OS_DESKTOP_IME_ENGINE_PINYIN);
    type_ascii(&state, "zzz");
    check(state.candidate_count == 0, "pinyin unknown has no candidates");
    check(os_desktop_ime_enter(&state), "pinyin raw enter handled");
    check(os_desktop_ime_take_commit(&state, commit, sizeof(commit)),
          "pinyin raw commit");
    check_text(commit, "zzz", "pinyin raw commit text");
}

static void test_zhuyin(void) {
    os_desktop_ime_state_t state;
    char commit[OS_DESKTOP_IME_TEXT_MAX];
    engine_begin(&state, OS_DESKTOP_IME_ENGINE_ZHUYIN);
    type_ascii(&state, "su3");
    check_text(state.preedit, "ㄋㄧˇ", "zhuyin preedit");
    check(state.candidate_count >= 1, "zhuyin candidates");
    check_text(state.candidates[0], "你", "zhuyin ni first candidate");
    check(os_desktop_ime_space(&state), "zhuyin space handled");
    check(os_desktop_ime_take_commit(&state, commit, sizeof(commit)),
          "zhuyin commit pending");
    check_text(commit, "你", "zhuyin space commits 你");

    engine_begin(&state, OS_DESKTOP_IME_ENGINE_ZHUYIN);
    type_ascii(&state, "cl3");
    check_text(state.preedit, "ㄏㄠˇ", "zhuyin hao preedit");
    check(state.candidate_count >= 1, "zhuyin hao candidates");
    check_text(state.candidates[0], "好", "zhuyin hao first candidate");
    type_ascii(&state, "1");
    check(os_desktop_ime_take_commit(&state, commit, sizeof(commit)),
          "zhuyin digit commit");
    check_text(commit, "好", "zhuyin digit selects first");

    engine_begin(&state, OS_DESKTOP_IME_ENGINE_ZHUYIN);
    type_ascii(&state, "su3");
    check(os_desktop_ime_backspace(&state), "zhuyin backspace");
    check_text(state.preedit, "ㄋㄧ", "zhuyin backspace removes tone");
    check(os_desktop_ime_escape(&state), "zhuyin escape");
    check_text(state.preedit, "", "zhuyin escape clears");
}

static void test_japanese(void) {
    os_desktop_ime_state_t state;
    char commit[OS_DESKTOP_IME_TEXT_MAX];
    engine_begin(&state, OS_DESKTOP_IME_ENGINE_JAPANESE);
    type_ascii(&state, "konnichiwa");
    check_text(state.preedit, "こんにちは", "japanese konnichiwa preedit");
    check(state.candidate_count >= 2, "japanese candidates");
    check_text(state.candidates[0], "こんにちは", "japanese hiragana candidate");
    check_text(state.candidates[1], "コンニチハ", "japanese katakana candidate");
    check(os_desktop_ime_space(&state), "japanese space handled");
    check(os_desktop_ime_take_commit(&state, commit, sizeof(commit)),
          "japanese commit pending");
    check_text(commit, "こんにちは", "japanese space commits hiragana");

    engine_begin(&state, OS_DESKTOP_IME_ENGINE_JAPANESE);
    type_ascii(&state, "nihongo");
    check_text(state.preedit, "にほんご", "japanese nihongo preedit");

    engine_begin(&state, OS_DESKTOP_IME_ENGINE_JAPANESE);
    type_ascii(&state, "ka");
    type_ascii(&state, "2");
    check(os_desktop_ime_take_commit(&state, commit, sizeof(commit)),
          "japanese digit commit");
    check_text(commit, "カ", "japanese digit selects katakana");

    engine_begin(&state, OS_DESKTOP_IME_ENGINE_JAPANESE);
    type_ascii(&state, "ka");
    check_text(state.preedit, "か", "japanese ka preedit");
    check(os_desktop_ime_backspace(&state), "japanese backspace");
    check_text(state.preedit, "k", "japanese incomplete tail remains");
    check(state.candidate_count == 0, "japanese incomplete has no candidates");
}

static void test_hangul(void) {
    os_desktop_ime_state_t state;
    char commit[OS_DESKTOP_IME_TEXT_MAX];
    engine_begin(&state, OS_DESKTOP_IME_ENGINE_HANGUL);
    type_ascii(&state, "gksrmf");
    check_text(state.preedit, "한글", "hangul gksrmf");
    check(os_desktop_ime_space(&state), "hangul space handled");
    check(os_desktop_ime_take_commit(&state, commit, sizeof(commit)),
          "hangul commit pending");
    check_text(commit, "한글 ", "hangul space commits with separator");

    engine_begin(&state, OS_DESKTOP_IME_ENGINE_HANGUL);
    type_ascii(&state, "dkssud");
    check_text(state.preedit, "안녕", "hangul dkssud");
    check(os_desktop_ime_enter(&state), "hangul enter handled");
    check(os_desktop_ime_take_commit(&state, commit, sizeof(commit)),
          "hangul enter commit");
    check_text(commit, "안녕", "hangul enter commits");

    engine_begin(&state, OS_DESKTOP_IME_ENGINE_HANGUL);
    type_ascii(&state, "rksk");
    check_text(state.preedit, "가나", "hangul final moves to next syllable");

    engine_begin(&state, OS_DESKTOP_IME_ENGINE_HANGUL);
    type_ascii(&state, "gksrmf");
    check(os_desktop_ime_backspace(&state), "hangul backspace");
    check_text(state.preedit, "한그", "hangul backspace recomposes");

    engine_begin(&state, OS_DESKTOP_IME_ENGINE_HANGUL);
    type_ascii(&state, "rkqt");
    check_text(state.preedit, "값", "hangul compound final");
    type_ascii(&state, "dl");
    check_text(state.preedit, "값이", "hangul compound final followed by syllable");
}

static void test_telex(void) {
    os_desktop_ime_state_t state;
    char commit[OS_DESKTOP_IME_TEXT_MAX];
    engine_begin(&state, OS_DESKTOP_IME_ENGINE_TELEX);
    type_ascii(&state, "vieetj");
    check_text(state.preedit, "việt", "telex viet");
    check(os_desktop_ime_space(&state), "telex space handled");
    check(os_desktop_ime_take_commit(&state, commit, sizeof(commit)),
          "telex commit pending");
    check_text(commit, "việt ", "telex space commits with separator");

    engine_begin(&state, OS_DESKTOP_IME_ENGINE_TELEX);
    type_ascii(&state, "dduwowngf");
    check_text(state.preedit, "đường", "telex duong");

    engine_begin(&state, OS_DESKTOP_IME_ENGINE_TELEX);
    type_ascii(&state, "tieengs");
    check_text(state.preedit, "tiếng", "telex tieng");

    engine_begin(&state, OS_DESKTOP_IME_ENGINE_TELEX);
    type_ascii(&state, "toois");
    check_text(state.preedit, "tối", "telex toi");

    engine_begin(&state, OS_DESKTOP_IME_ENGINE_TELEX);
    type_ascii(&state, "hoas");
    check_text(state.preedit, "hoá", "telex hoa");

    engine_begin(&state, OS_DESKTOP_IME_ENGINE_TELEX);
    type_ascii(&state, "mas");
    check_text(state.preedit, "má", "telex ma acute");
    type_ascii(&state, "z");
    check_text(state.preedit, "ma", "telex z removes tone");

    engine_begin(&state, OS_DESKTOP_IME_ENGINE_TELEX);
    type_ascii(&state, "vl");
    check_text(state.preedit, "vl", "telex plain letters");
    check(os_desktop_ime_backspace(&state), "telex backspace");
    check_text(state.preedit, "v", "telex backspace text");
    check(os_desktop_ime_escape(&state), "telex escape");
    check_text(state.preedit, "", "telex escape clears");
}

static void test_dead_keys(void) {
    check(os_desktop_dead_compose('e', OS_DESKTOP_DEAD_ACUTE) == 0x00E9U,
          "dead acute composes e acute");
    check(os_desktop_dead_compose('E', OS_DESKTOP_DEAD_ACUTE) == 0x00C9U,
          "dead acute composes E acute");
    check(os_desktop_dead_compose('n', OS_DESKTOP_DEAD_TILDE) == 0x00F1U,
          "dead tilde composes n tilde");
    check(os_desktop_dead_compose('c', OS_DESKTOP_DEAD_CEDILLA) == 0x00E7U,
          "dead cedilla composes c cedilla");
    check(os_desktop_dead_compose('o', OS_DESKTOP_DEAD_DIAERESIS) == 0x00F6U,
          "dead diaeresis composes o diaeresis");
    check(os_desktop_dead_compose('u', OS_DESKTOP_DEAD_CIRCUMFLEX) == 0x00FBU,
          "dead circumflex composes u circumflex");
    check(os_desktop_dead_compose('A', OS_DESKTOP_DEAD_ABOVE_RING) == 0x00C5U,
          "dead ring composes A ring");
    check(os_desktop_dead_compose('x', OS_DESKTOP_DEAD_ACUTE) == 0U,
          "dead acute has no x composition");
    check_text(os_desktop_dead_spacing(OS_DESKTOP_DEAD_ACUTE), "´",
               "dead acute spacing glyph");
    check(os_desktop_dead_spacing(OS_DESKTOP_DEAD_GRAVE)[0] == '`',
          "dead grave spacing glyph");
    check(os_desktop_keyboard_dead(OS_DESKTOP_KEYBOARD_LAYOUT_FRENCH_CA,
                                   26U, 0, 0, 0) ==
              OS_DESKTOP_DEAD_CIRCUMFLEX,
          "French Canadian key 26 is dead circumflex");
    check(os_desktop_keyboard_dead(OS_DESKTOP_KEYBOARD_LAYOUT_US,
                                   26U, 0, 0, 0) == OS_DESKTOP_DEAD_NONE,
          "US layout keeps no dead-key transformation");
    check(os_desktop_keyboard_dead(OS_DESKTOP_KEYBOARD_LAYOUT_DVORAK,
                                   26U, 0, 0, 0) == OS_DESKTOP_DEAD_NONE,
          "Dvorak layout keeps no dead-key transformation");
}

static void test_config_serialization(void) {
    os_desktop_input_language_config_t config;
    check(sizeof(config) == 32, "config record serialized size");
    check(os_desktop_input_language_config_build(
              &config, 1, 4, OS_DESKTOP_KEYBOARD_LAYOUT_US,
              OS_DESKTOP_IME_ENGINE_PINYIN) == 0,
          "build zh-CN config");
    check(os_desktop_input_language_config_valid(&config),
          "zh-CN config validates");
    check(config.locale_id == 4 && config.ime_engine == OS_DESKTOP_IME_ENGINE_PINYIN,
          "config fields");
    os_desktop_input_language_config_t copy = config;
    check(memcmp(&copy, &config, sizeof(config)) == 0,
          "config is plain serializable bytes");
    copy.locale_id = 5;
    check(!os_desktop_input_language_config_valid(&copy),
          "changed locale without checksum fails");
    os_desktop_input_language_config_t generated;
    check(os_desktop_input_language_config_build(
              &generated, 2, 10, OS_DESKTOP_KEYBOARD_LAYOUT_US,
              OS_DESKTOP_IME_ENGINE_NONE) == 0,
          "build en-US config");
    check(os_desktop_input_language_config_valid(&generated),
          "en-US config validates");
    check(os_desktop_input_language_config_build(
              &generated, 3, 10, OS_DESKTOP_KEYBOARD_LAYOUT_US,
              OS_DESKTOP_IME_ENGINE_PINYIN) != 0,
          "inconsistent locale/engine rejected");
    check(os_desktop_input_language_config_build(
              &generated, 4, OS_DESKTOP_INPUT_LANGUAGE_LEGACY_LOCALE,
              OS_DESKTOP_KEYBOARD_LAYOUT_DVORAK,
              OS_DESKTOP_IME_ENGINE_NONE) == 0,
          "build legacy Dvorak config");
    check(os_desktop_input_language_config_valid(&generated),
          "Dvorak config validates");
    check(os_desktop_input_language_config_build(
              &generated, 5, OS_DESKTOP_INPUT_LANGUAGE_LEGACY_LOCALE,
              OS_DESKTOP_KEYBOARD_LAYOUT_US, OS_DESKTOP_IME_ENGINE_NONE) != 0,
          "legacy locale only valid with Dvorak");
    check(os_desktop_input_language_config_build(
              &generated, 0, 10, OS_DESKTOP_KEYBOARD_LAYOUT_US,
              OS_DESKTOP_IME_ENGINE_NONE) != 0,
          "generation zero rejected");
    check(!os_desktop_input_language_config_valid(NULL),
          "null config rejected");
}

int main(void) {
    test_catalog();
    test_keyboard_tables();
    test_dead_keys();
    test_pinyin();
    test_zhuyin();
    test_japanese();
    test_hangul();
    test_telex();
    test_config_serialization();
    if (failures) {
        fprintf(stderr, "desktop language host tests: %d failure(s)\n",
                failures);
        return 1;
    }
    printf("desktop language host tests PASS: 43 locales, 39 layouts, "
           "5 open-data IME engines, config serialization\n");
    return 0;
}
