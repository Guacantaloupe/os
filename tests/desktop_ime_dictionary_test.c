#include <stdio.h>
#include <string.h>

#include "desktop_input_engine.h"
#include "desktop_ime_font.h"
#include "abi/desktop_ime_preferences.h"

static int failures;

static void check(int condition, const char *message) {
    if (!condition) {
        printf("FAIL: %s\n", message);
        failures++;
    }
}

static void check_text(const char *actual, const char *expected,
                       const char *message) {
    if (!actual || !expected || strcmp(actual, expected) != 0) {
        printf("FAIL: %s (actual='%s' expected='%s')\n", message,
               actual ? actual : "(null)", expected ? expected : "(null)");
        failures++;
    }
}

static void type_ascii(os_desktop_ime_state_t *state, const char *text) {
    while (*text)
        (void)os_desktop_ime_char(state, (unsigned char)*text++);
}

static int take_commit(os_desktop_ime_state_t *state, char *commit,
                       size_t capacity) {
    commit[0] = '\0';
    return os_desktop_ime_take_commit(state, commit, capacity);
}

static int candidate_index(const os_desktop_ime_state_t *state,
                           const char *text) {
    for (uint32_t i = 0; i < state->candidate_count; ++i)
        if (strcmp(state->candidates[i], text) == 0) return (int)i;
    return -1;
}

static void load_all(os_ime_dictionary_t *pinyin, os_ime_dictionary_t *zhuyin,
                     os_ime_dictionary_t *japanese, os_ime_dictionary_t *korean,
                     os_ime_dictionary_t *vietnamese) {
    check(os_ime_dictionary_load(pinyin, "build/ime-dicts/pinyin.dict") == 0,
          "pinyin dictionary load");
    check(os_ime_dictionary_load(zhuyin, "build/ime-dicts/zhuyin.dict") == 0,
          "zhuyin dictionary load");
    check(os_ime_dictionary_load(japanese, "build/ime-dicts/japanese.dict") == 0,
          "japanese dictionary load");
    check(os_ime_dictionary_load(korean, "build/ime-dicts/korean.dict") == 0,
          "korean dictionary load");
    check(os_ime_dictionary_load(vietnamese,
                                 "build/ime-dicts/vietnamese.dict") == 0,
          "vietnamese dictionary load");
    check(pinyin->entry_count > 100000U, "pinyin dictionary is real-sized");
    check(zhuyin->entry_count > 100000U, "zhuyin dictionary is real-sized");
    check(japanese->entry_count > 200000U, "japanese dictionary is real-sized");
    check(korean->entry_count > 40000U, "korean dictionary is real-sized");
    check(vietnamese->entry_count > 40000U,
          "vietnamese dictionary is real-sized");
}

static void test_font(void) {
    os_ime_font_t font;
    check(os_ime_font_load(&font, "build/ime-dicts/font.bin") == 0,
          "popup font load");
    check(font.count > 10000U, "popup font has broad CJK/kana/Hangul coverage");
    if (font.loaded) {
        check(os_ime_font_lookup(&font, 0x4F60U) != NULL,
              "popup font has CJK ni");
        check(os_ime_font_lookup(&font, 0x3042U) != NULL,
              "popup font has hiragana a");
        check(os_ime_font_lookup(&font, 0xAC00U) != NULL,
              "popup font has Hangul ga");
        check(os_ime_font_lookup(&font, 0x1EC7U) != NULL,
              "popup font has Vietnamese e circumflex dot below");
    }
    os_ime_font_unload(&font);
}

static void test_pinyin(os_ime_dictionary_t *dictionary) {
    os_desktop_ime_state_t state;
    char commit[OS_DESKTOP_IME_TEXT_MAX];
    os_desktop_ime_init(&state, OS_DESKTOP_IME_ENGINE_PINYIN);
    state.dictionary = dictionary;
    type_ascii(&state, "nihao");
    check_text(state.preedit, "nihao", "pinyin nihao preedit");
    check(state.candidate_count >= 10U, "pinyin nihao has paged candidates");
    check_text(state.candidates[0], "你好", "pinyin nihao top exact word");
    check(candidate_index(&state, "你号") > 0,
          "pinyin nihao has a DP alternative");
    check(os_desktop_ime_page(&state, 1) == 1, "candidate PageDown handled");
    check(state.selected == state.page_size, "PageDown selects next page start");
    check(os_desktop_ime_page(&state, -1) == 1, "candidate PageUp handled");
    check(state.selected == 0, "PageUp returns to first page");
    check(os_desktop_ime_move(&state, -1) == 1, "candidate Up/Left handled");
    check(state.selected == state.candidate_count - 1U,
          "candidate move wraps backwards");
    check(os_desktop_ime_move(&state, 1) == 1, "candidate Down/Right handled");
    check(state.selected == 0, "candidate move wraps forwards");

    os_desktop_ime_init(&state, OS_DESKTOP_IME_ENGINE_PINYIN);
    state.dictionary = dictionary;
    type_ascii(&state, "woxiangyaochifan");
    check(candidate_index(&state, "我想要吃饭") >= 0,
          "pinyin long sentence candidate");
    check(state.candidate_count >= 8U, "pinyin long sentence candidates paged");
    check(strlen(state.body) == 16U, "pinyin long buffer retained");

    os_desktop_ime_init(&state, OS_DESKTOP_IME_ENGINE_PINYIN);
    state.dictionary = dictionary;
    type_ascii(&state, "xi'an");
    check_text(state.preedit, "xi'an", "pinyin forced segmentation preedit");
    check_text(state.candidates[0], "西安", "pinyin xi'an forces 西安");
    check(candidate_index(&state, "先") < 0,
          "pinyin xi'an does not merge into xian");

    os_desktop_ime_init(&state, OS_DESKTOP_IME_ENGINE_PINYIN);
    state.dictionary = dictionary;
    type_ascii(&state, "xian");
    check(state.candidate_count > 4U, "pinyin xian polyphonic candidates");

    os_desktop_ime_init(&state, OS_DESKTOP_IME_ENGINE_PINYIN);
    state.dictionary = dictionary;
    type_ascii(&state, "nihaoma");
    int prefix = candidate_index(&state, "你好");
    check(prefix > 0, "pinyin nihaoma exposes a prefix word");
    if (prefix > 0) {
        check(state.candidate_consumed[prefix] < strlen(state.body),
              "prefix candidate consumes less than the whole buffer");
        state.selected = (uint32_t)prefix;
        os_desktop_ime_commit_selected(&state);
        check(take_commit(&state, commit, sizeof(commit)),
              "prefix selection produces a commit");
        check_text(commit, "你好", "prefix selection commits the word");
        check_text(state.preedit, "ma", "prefix selection leaves rest composing");
        check(state.candidate_count > 0U,
              "remaining composition has candidates");
        type_ascii(&state, "1");
        check(take_commit(&state, commit, sizeof(commit)),
              "continued word commits");
        check_text(commit, "吗", "prefix continuation commits next word");
    }

    os_desktop_ime_init(&state, OS_DESKTOP_IME_ENGINE_PINYIN);
    state.dictionary = dictionary;
    os_desktop_ime_set_preferences(&state, 7U, 0, 1, 1, 1);
    type_ascii(&state, "ni");
    check_text(state.candidates[0], "你", "pinyin ni first candidate");
    type_ascii(&state, ",");
    check(take_commit(&state, commit, sizeof(commit)),
          "pinyin punctuation commit");
    check_text(commit, "你，", "pinyin comma commits word plus Chinese comma");

    os_desktop_ime_init(&state, OS_DESKTOP_IME_ENGINE_PINYIN);
    state.dictionary = dictionary;
    check(os_desktop_ime_toggle_fullwidth(&state) == 1,
          "full-width mode toggles on");
    type_ascii(&state, "ni");
    type_ascii(&state, "!");
    check(take_commit(&state, commit, sizeof(commit)),
          "full-width punctuation commit");
    check_text(commit, "你！", "full-width exclamation commit");
    check(os_desktop_ime_toggle_fullwidth(&state) == 0,
          "full-width mode toggles off");

    os_desktop_ime_init(&state, OS_DESKTOP_IME_ENGINE_PINYIN);
    state.dictionary = dictionary;
    type_ascii(&state, "nihaonihaonihaonihaonihaonihaonihaonihaonihaonihao");
    check(strlen(state.body) == 50U, "long input buffer retained");
    check(state.candidate_count > 0U, "long input buffer generates candidates");
    check(state.candidate_count <= OS_DESKTOP_IME_CANDIDATE_MAX,
          "candidate count bounded");
    check(os_desktop_ime_backspace(&state), "long input backspace");
    check(os_desktop_ime_escape(&state), "long input escape");
    check_text(state.preedit, "", "escape clears pinyin composition");
}

static void test_pinyin_userdict(os_ime_dictionary_t *dictionary) {
    os_ime_userdict_t userdict;
    os_desktop_ime_state_t state;
    char commit[OS_DESKTOP_IME_TEXT_MAX];
    os_ime_userdict_init(&userdict);
    os_desktop_ime_init(&state, OS_DESKTOP_IME_ENGINE_PINYIN);
    state.dictionary = dictionary;
    state.userdict = &userdict;
    type_ascii(&state, "nihao");
    type_ascii(&state, "2");
    check(take_commit(&state, commit, sizeof(commit)),
          "user dictionary learning commit");
    check_text(commit, "你号", "user dictionary learns second candidate");
    check(userdict.count == 1U, "user dictionary gained an entry");
    check(os_ime_userdict_save_file(&userdict,
                                    "build/tests/ime-userdict-test.bin") == 0,
          "user dictionary save");
    os_ime_userdict_t reloaded;
    check(os_ime_userdict_load_file(&reloaded,
                                    "build/tests/ime-userdict-test.bin") == 0,
          "user dictionary reload");
    check(reloaded.count == 1U, "user dictionary count survives reload");
    os_desktop_ime_init(&state, OS_DESKTOP_IME_ENGINE_PINYIN);
    state.dictionary = dictionary;
    state.userdict = &reloaded;
    type_ascii(&state, "nihao");
    check_text(state.candidates[0], "你号",
               "learned candidate is first after reload");
    check(os_ime_userdict_remove(&reloaded, OS_DESKTOP_IME_ENGINE_PINYIN,
                                 "nihao", 5U, "你号", strlen("你号")),
          "user dictionary delete entry");
    check(reloaded.count == 0U, "user dictionary entry removed");
    check(os_ime_userdict_touch(&reloaded, OS_DESKTOP_IME_ENGINE_PINYIN,
                                "ceshi", 5U, "测试", strlen("测试"), 3U),
          "user dictionary touch");
    os_ime_userdict_clear(&reloaded, 0xFFU);
    check(reloaded.count == 0U, "user dictionary clear");
}

static void test_zhuyin(os_ime_dictionary_t *dictionary) {
    os_desktop_ime_state_t state;
    char commit[OS_DESKTOP_IME_TEXT_MAX];
    os_desktop_ime_init(&state, OS_DESKTOP_IME_ENGINE_ZHUYIN);
    state.dictionary = dictionary;
    type_ascii(&state, "su3");
    check_text(state.preedit, "ㄋㄧˇ", "zhuyin tone preedit");
    check(state.candidate_count > 1U, "zhuyin dictionary candidates");
    check_text(state.candidates[0], "你", "zhuyin ni top candidate");
    type_ascii(&state, "cl3");
    check_text(state.preedit, "ㄋㄧˇㄏㄠˇ", "zhuyin multi-syllable preedit");
    check_text(state.candidates[0], "你好", "zhuyin multi-syllable phrase");
    check(os_desktop_ime_space(&state), "zhuyin space");
    check(take_commit(&state, commit, sizeof(commit)), "zhuyin commit");
    check_text(commit, "你好", "zhuyin commits the phrase");

    os_desktop_ime_init(&state, OS_DESKTOP_IME_ENGINE_ZHUYIN);
    state.dictionary = dictionary;
    type_ascii(&state, "su3");
    check(os_desktop_ime_select_digit(&state, 1U),
          "zhuyin Shift+digit candidate selection");
    check(take_commit(&state, commit, sizeof(commit)),
          "zhuyin digit selection commit");
    check_text(commit, "你", "zhuyin digit selection picks first candidate");
}

static void test_japanese(os_ime_dictionary_t *dictionary) {
    os_desktop_ime_state_t state;
    char commit[OS_DESKTOP_IME_TEXT_MAX];
    os_desktop_ime_init(&state, OS_DESKTOP_IME_ENGINE_JAPANESE);
    state.dictionary = dictionary;
    type_ascii(&state, "nihongo");
    check_text(state.preedit, "にほんご", "japanese nihongo preedit");
    check_text(state.candidates[0], "日本語", "japanese nihongo kanji top");
    check(candidate_index(&state, "にほんご") >= 0,
          "japanese literal hiragana candidate");
    check(candidate_index(&state, "ニホンゴ") >= 0,
          "japanese literal katakana candidate");
    check(os_desktop_ime_space(&state), "japanese space");
    check(take_commit(&state, commit, sizeof(commit)), "japanese commit");
    check_text(commit, "日本語", "japanese commit conversion");

    os_desktop_ime_init(&state, OS_DESKTOP_IME_ENGINE_JAPANESE);
    state.dictionary = dictionary;
    type_ascii(&state, "benkyou");
    check_text(state.preedit, "べんきょう", "japanese benkyou preedit");
    check_text(state.candidates[0], "勉強", "japanese benkyou kanji top");

    os_desktop_ime_init(&state, OS_DESKTOP_IME_ENGINE_JAPANESE);
    state.dictionary = dictionary;
    type_ascii(&state, "konnichiwa");
    check_text(state.preedit, "こんにちは", "japanese phrase spelling");
    check(state.candidate_count > 0U, "japanese phrase candidates");
}

static void test_hangul(os_ime_dictionary_t *dictionary) {
    os_desktop_ime_state_t state;
    char commit[OS_DESKTOP_IME_TEXT_MAX];
    os_desktop_ime_init(&state, OS_DESKTOP_IME_ENGINE_HANGUL);
    state.dictionary = dictionary;
    type_ascii(&state, "gksrmf");
    check_text(state.preedit, "한글", "hangul gksrmf preedit");
    check_text(state.candidates[0], "한글", "hangul literal candidate");
    check(state.candidate_count >= 2U, "hangul word candidates");
    check(os_desktop_ime_space(&state), "hangul space");
    check(take_commit(&state, commit, sizeof(commit)), "hangul commit");
    check_text(commit, "한글 ", "hangul space commits with separator");

    os_desktop_ime_init(&state, OS_DESKTOP_IME_ENGINE_HANGUL);
    state.dictionary = dictionary;
    type_ascii(&state, "gksrmf");
    type_ascii(&state, "2");
    check(take_commit(&state, commit, sizeof(commit)),
          "hangul word candidate commit");
    check(strcmp(commit, "한글자막") == 0, "hangul selects a word completion");

    os_desktop_ime_init(&state, OS_DESKTOP_IME_ENGINE_HANGUL);
    state.dictionary = dictionary;
    type_ascii(&state, "rkqt");
    check_text(state.preedit, "값", "hangul compound final");
    type_ascii(&state, "dl");
    check_text(state.preedit, "값이", "hangul compound final continues");
}

static void test_telex(os_ime_dictionary_t *dictionary) {
    os_desktop_ime_state_t state;
    char commit[OS_DESKTOP_IME_TEXT_MAX];
    os_desktop_ime_init(&state, OS_DESKTOP_IME_ENGINE_TELEX);
    state.dictionary = dictionary;
    type_ascii(&state, "tieengs");
    check_text(state.preedit, "tiếng", "vietnamese tieng");
    check_text(state.candidates[0], "tiếng", "vietnamese literal candidate");
    check(os_desktop_ime_space(&state), "vietnamese space");
    check(take_commit(&state, commit, sizeof(commit)), "vietnamese commit");
    check_text(commit, "tiếng ", "vietnamese space commits with separator");
    type_ascii(&state, "vieetj");
    check_text(state.preedit, "việt", "vietnamese second syllable");
    check(os_desktop_ime_space(&state), "vietnamese second space");
    check(take_commit(&state, commit, sizeof(commit)),
          "vietnamese second commit");
    check_text(commit, "việt ", "vietnamese multi-syllable commit");

    os_desktop_ime_init(&state, OS_DESKTOP_IME_ENGINE_TELEX);
    state.dictionary = dictionary;
    type_ascii(&state, "hoas");
    check_text(state.preedit, "hoá", "vietnamese tone movement");
    type_ascii(&state, "z");
    check_text(state.preedit, "hoa", "vietnamese remove tone");
    os_desktop_ime_init(&state, OS_DESKTOP_IME_ENGINE_TELEX);
    state.dictionary = dictionary;
    type_ascii(&state, "Tieengs");
    check_text(state.preedit, "Tiếng", "vietnamese uppercase tone");
}

static void test_preferences(void) {
    os_desktop_ime_preferences_t preferences;
    check(os_desktop_ime_preferences_build(
              &preferences, 1U, 7U,
              OS_DESKTOP_IME_PREF_SHOW_CANDIDATES |
              OS_DESKTOP_IME_PREF_USER_DICTIONARY, 0U) == 0,
          "IME preferences build");
    check(os_desktop_ime_preferences_valid(&preferences),
          "IME preferences validate");
    check(preferences.generation == 1U && preferences.page_size == 7U,
          "IME preferences fields");
    check(os_desktop_ime_preferences_build(
              &preferences, 2U, 6U, 0U, 0U) != 0,
          "IME preferences reject even page size");
    check(os_desktop_ime_preferences_build(
              &preferences, 2U, 7U, 0x80U, 0U) != 0,
          "IME preferences reject unknown flags");
    preferences.checksum ^= 1U;
    check(!os_desktop_ime_preferences_valid(&preferences),
          "IME preferences checksum");
}

int main(void) {
    os_ime_dictionary_t pinyin, zhuyin, japanese, korean, vietnamese;
    load_all(&pinyin, &zhuyin, &japanese, &korean, &vietnamese);
    test_font();
    test_pinyin(&pinyin);
    test_pinyin_userdict(&pinyin);
    test_zhuyin(&zhuyin);
    test_japanese(&japanese);
    test_hangul(&korean);
    test_telex(&vietnamese);
    test_preferences();
    os_ime_dictionary_unload(&pinyin);
    os_ime_dictionary_unload(&zhuyin);
    os_ime_dictionary_unload(&japanese);
    os_ime_dictionary_unload(&korean);
    os_ime_dictionary_unload(&vietnamese);
    if (failures) {
        printf("IME dictionary host tests FAIL: %d failures\n", failures);
        return 1;
    }
    printf("IME dictionary host tests PASS: dictionaries, paging, userdict, "
           "Pinyin/Zhuyin/Japanese/Korean/Vietnamese, preferences\n");
    return 0;
}
