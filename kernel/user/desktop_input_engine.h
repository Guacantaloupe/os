#ifndef OS_DESKTOP_INPUT_ENGINE_H
#define OS_DESKTOP_INPUT_ENGINE_H

/*
 * Host-testable input-method engines used by wayland_input_method.c.
 *
 * The engines are local, open-data implementations; they are not Microsoft's
 * proprietary IMEs or dictionaries.  They provide composition, paging,
 * candidate selection, punctuation/width modes, user learning, and commit
 * for:
 *   - Simplified Chinese Pinyin (CC-CEDICT + jieba frequency ranked words)
 *   - Traditional Chinese Zhuyin (CC-CEDICT readings converted to Bopomofo)
 *   - Japanese romaji -> hiragana/katakana -> kanji (EDICT2 readings)
 *   - Korean 2-beolsik Hangul composition plus word candidates (open word list)
 *   - Vietnamese Telex composition plus word candidates (open word list)
 *
 * A compact dictionary file is loaded from /data/system/ime by the service.
 * The inline tables remain as a small fallback for host builds and for the
 * first boot before data files are present.  The wayland service translates
 * key events, calls this engine, and forwards preedit/commit/candidates
 * through the existing input-method v2 protocol and popup surface.  Direct
 * layouts (the other catalog entries plus legacy Dvorak) do not use this
 * engine.
 */

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../include/abi/desktop_language.h"
#include "desktop_ime_dictionary.h"
#include "desktop_ime_userdict.h"

#define OS_DESKTOP_IME_BODY_MAX 256U
#define OS_DESKTOP_IME_TEXT_MAX 512U
#define OS_DESKTOP_IME_CANDIDATE_MAX 64U
#define OS_DESKTOP_IME_CANDIDATE_BYTES 256U
#define OS_DESKTOP_IME_DEFAULT_PAGE_SIZE 7U

/* Candidate provenance.  Learning is deliberately conservative: a user
 * preference is learned when the user explicitly chooses a non-first
 * candidate, or when a candidate is already in the user dictionary (which is
 * boosted).  Literal readings are not copied back into the user dictionary. */
#define OS_DESKTOP_IME_CANDIDATE_BASE 0x01U
#define OS_DESKTOP_IME_CANDIDATE_USER 0x02U
#define OS_DESKTOP_IME_CANDIDATE_GENERATED 0x04U
#define OS_DESKTOP_IME_CANDIDATE_LITERAL 0x08U
#define OS_DESKTOP_IME_CANDIDATE_PREFIX 0x10U
#define OS_DESKTOP_IME_CANDIDATE_DP 0x20U

typedef struct {
    uint8_t engine;
    char body[OS_DESKTOP_IME_BODY_MAX]; /* raw keys for the current composition */
    char preedit[OS_DESKTOP_IME_TEXT_MAX];
    char commit[OS_DESKTOP_IME_TEXT_MAX];
    int commit_pending;
    char candidates[OS_DESKTOP_IME_CANDIDATE_MAX][OS_DESKTOP_IME_CANDIDATE_BYTES];
    uint16_t candidate_consumed[OS_DESKTOP_IME_CANDIDATE_MAX];
    uint8_t candidate_flags[OS_DESKTOP_IME_CANDIDATE_MAX];
    uint32_t candidate_count;
    uint32_t selected;
    uint32_t page_size;
    uint32_t english_mode;
    uint32_t fullwidth_mode;
    uint32_t punctuation_mode;
    uint32_t show_candidates;
    uint32_t userdict_enabled;
    os_ime_dictionary_t *dictionary;
    os_ime_userdict_t *userdict;
} os_desktop_ime_state_t;

static inline void os_desktop_ime_refresh(os_desktop_ime_state_t *state);

/* ---------------------------------------------------------------- helpers */

static inline uint32_t os_desktop_ime_strlen(const char *text) {
    return text ? (uint32_t)strlen(text) : 0U;
}

static inline void os_desktop_ime_copy(char *destination, size_t capacity,
                                       const char *source) {
    if (!destination || !capacity) return;
    if (!source) source = "";
    size_t length = strlen(source);
    if (length >= capacity) length = capacity - 1U;
    memcpy(destination, source, length);
    destination[length] = '\0';
}

static inline int os_desktop_ime_append(char *destination, size_t capacity,
                                        const char *source) {
    if (!destination || !capacity || !source) return 0;
    size_t used = strlen(destination);
    size_t length = strlen(source);
    if (used + length >= capacity) length = capacity - used - 1U;
    if (!length) return 0;
    memcpy(destination + used, source, length);
    destination[used + length] = '\0';
    return 1;
}

static inline int os_desktop_ime_append_cp(char *destination, size_t capacity,
                                           uint32_t codepoint) {
    char encoded[5];
    size_t length = 0;
    if (codepoint < 0x80U) {
        encoded[length++] = (char)codepoint;
    } else if (codepoint < 0x800U) {
        encoded[length++] = (char)(0xC0U | (codepoint >> 6));
        encoded[length++] = (char)(0x80U | (codepoint & 0x3FU));
    } else if (codepoint < 0x10000U) {
        encoded[length++] = (char)(0xE0U | (codepoint >> 12));
        encoded[length++] = (char)(0x80U | ((codepoint >> 6) & 0x3FU));
        encoded[length++] = (char)(0x80U | (codepoint & 0x3FU));
    } else if (codepoint <= 0x10FFFFU) {
        encoded[length++] = (char)(0xF0U | (codepoint >> 18));
        encoded[length++] = (char)(0x80U | ((codepoint >> 12) & 0x3FU));
        encoded[length++] = (char)(0x80U | ((codepoint >> 6) & 0x3FU));
        encoded[length++] = (char)(0x80U | (codepoint & 0x3FU));
    } else {
        return 0;
    }
    encoded[length] = '\0';
    return os_desktop_ime_append(destination, capacity, encoded);
}

static inline int os_desktop_ime_is_ascii_letter(uint32_t cp) {
    return (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z');
}

static inline uint32_t os_desktop_ime_ascii_lower(uint32_t cp) {
    return cp >= 'A' && cp <= 'Z' ? cp + ('a' - 'A') : cp;
}

static inline uint32_t os_desktop_ime_ascii_upper(uint32_t cp) {
    return cp >= 'a' && cp <= 'z' ? cp - ('a' - 'A') : cp;
}

static inline void os_desktop_ime_clear_candidates(os_desktop_ime_state_t *state) {
    if (!state) return;
    memset(state->candidates, 0, sizeof(state->candidates));
    memset(state->candidate_consumed, 0, sizeof(state->candidate_consumed));
    memset(state->candidate_flags, 0, sizeof(state->candidate_flags));
    state->candidate_count = 0;
    state->selected = 0;
}

static inline void os_desktop_ime_clear_composition(os_desktop_ime_state_t *state) {
    if (!state) return;
    state->body[0] = '\0';
    state->preedit[0] = '\0';
    os_desktop_ime_clear_candidates(state);
}

static inline void os_desktop_ime_set_commit(os_desktop_ime_state_t *state,
                                             const char *text) {
    if (!state) return;
    os_desktop_ime_copy(state->commit, sizeof(state->commit), text);
    state->commit_pending = 1;
    os_desktop_ime_clear_composition(state);
}

static inline void os_desktop_ime_set_commit_keep(
        os_desktop_ime_state_t *state, const char *text) {
    if (!state) return;
    os_desktop_ime_copy(state->commit, sizeof(state->commit), text);
    state->commit_pending = 1;
}

static inline void os_desktop_ime_set_defaults(os_desktop_ime_state_t *state) {
    if (!state) return;
    state->page_size = OS_DESKTOP_IME_DEFAULT_PAGE_SIZE;
    state->english_mode = 0;
    state->fullwidth_mode = 0;
    state->punctuation_mode = 0;
    state->show_candidates = 1;
    state->userdict_enabled = 1;
}

static inline void os_desktop_ime_reset(os_desktop_ime_state_t *state) {
    if (!state) return;
    uint8_t engine = state->engine;
    memset(state, 0, sizeof(*state));
    state->engine = engine;
    os_desktop_ime_set_defaults(state);
}

static inline void os_desktop_ime_init(os_desktop_ime_state_t *state,
                                       uint8_t engine) {
    if (!state) return;
    memset(state, 0, sizeof(*state));
    state->engine = engine;
    os_desktop_ime_set_defaults(state);
}

static inline void os_desktop_ime_set_engine(os_desktop_ime_state_t *state,
                                             uint8_t engine) {
    if (!state || state->engine == engine) return;
    int pending = state->commit_pending;
    char commit[OS_DESKTOP_IME_TEXT_MAX];
    os_desktop_ime_copy(commit, sizeof(commit), state->commit);
    uint32_t page_size = state->page_size;
    uint32_t fullwidth = state->fullwidth_mode;
    uint32_t punctuation = state->punctuation_mode;
    uint32_t show = state->show_candidates;
    uint32_t userdict_enabled = state->userdict_enabled;
    os_ime_userdict_t *userdict = state->userdict;
    memset(state, 0, sizeof(*state));
    state->engine = engine;
    state->page_size = page_size ? page_size : OS_DESKTOP_IME_DEFAULT_PAGE_SIZE;
    state->fullwidth_mode = fullwidth;
    state->punctuation_mode = punctuation;
    state->show_candidates = show;
    state->userdict_enabled = userdict_enabled;
    state->userdict = userdict;
    /* The service reloads the engine's dictionary after this call. */
    state->dictionary = NULL;
    if (pending) {
        os_desktop_ime_copy(state->commit, sizeof(state->commit), commit);
        state->commit_pending = 1;
    }
}

static inline int os_desktop_ime_take_commit(os_desktop_ime_state_t *state,
                                             char *out, size_t capacity) {
    if (!state || !state->commit_pending) return 0;
    if (out && capacity) os_desktop_ime_copy(out, capacity, state->commit);
    state->commit[0] = '\0';
    state->commit_pending = 0;
    return 1;
}

static inline void os_desktop_ime_set_preferences(
        os_desktop_ime_state_t *state, uint32_t page_size, int fullwidth,
        int punctuation, int show_candidates, int userdict_enabled) {
    if (!state) return;
    if (page_size < 3U) page_size = 3U;
    if (page_size > 9U) page_size = 9U;
    state->page_size = page_size;
    state->fullwidth_mode = fullwidth ? 1U : 0U;
    state->punctuation_mode = punctuation ? 1U : 0U;
    state->show_candidates = show_candidates ? 1U : 0U;
    state->userdict_enabled = userdict_enabled ? 1U : 0U;
}

static inline void os_desktop_ime_set_page_size(os_desktop_ime_state_t *state,
                                                uint32_t page_size) {
    if (!state) return;
    if (page_size < 3U) page_size = 3U;
    if (page_size > 9U) page_size = 9U;
    state->page_size = page_size;
}

static inline void os_desktop_ime_copy_utf8(char *destination, size_t capacity,
                                             const char *source) {
    if (!destination || !capacity) return;
    if (!source) source = "";
    size_t length = strlen(source);
    if (length >= capacity) {
        length = capacity - 1U;
        while (length > 0 &&
               ((unsigned char)source[length] & 0xC0U) == 0x80U)
            --length;
    }
    memcpy(destination, source, length);
    destination[length] = '\0';
}

static inline void os_desktop_ime_add_candidate_ex(
        os_desktop_ime_state_t *state, const char *text, uint32_t consumed,
        uint8_t flags) {
    if (!state || !text || !text[0]) return;
    for (uint32_t i = 0; i < state->candidate_count; ++i)
        if (strcmp(state->candidates[i], text) == 0) return;
    if (state->candidate_count >= OS_DESKTOP_IME_CANDIDATE_MAX) return;
    uint32_t index = state->candidate_count;
    os_desktop_ime_copy_utf8(state->candidates[index],
                             sizeof(state->candidates[index]), text);
    if (state->candidates[index][0] == '\0') return;
    uint32_t body_length = (uint32_t)strlen(state->body);
    if (consumed == 0 || consumed > body_length) consumed = body_length;
    state->candidate_consumed[index] = (uint16_t)consumed;
    state->candidate_flags[index] = flags;
    state->candidate_count++;
}

static inline void os_desktop_ime_add_candidate(os_desktop_ime_state_t *state,
                                                const char *text) {
    os_desktop_ime_add_candidate_ex(state, text, 0, 0);
}

static inline void os_desktop_ime_learning_key(
        const os_desktop_ime_state_t *state, char *out, size_t capacity) {
    if (!out || !capacity) return;
    out[0] = '\0';
    if (!state) return;
    if (state->engine == OS_DESKTOP_IME_ENGINE_JAPANESE ||
        state->engine == OS_DESKTOP_IME_ENGINE_HANGUL ||
        state->engine == OS_DESKTOP_IME_ENGINE_TELEX) {
        os_desktop_ime_copy(out, capacity, state->preedit);
    } else {
        os_desktop_ime_copy(out, capacity, state->body);
    }
}

static inline void os_desktop_ime_learn_candidate(
        os_desktop_ime_state_t *state, const char *key, const char *text,
        uint32_t index, uint8_t flags) {
    if (!state || !state->userdict || !state->userdict_enabled ||
        !key || !key[0] || !text || !text[0])
        return;
    if (flags & OS_DESKTOP_IME_CANDIDATE_LITERAL) return;
    if (flags & OS_DESKTOP_IME_CANDIDATE_PREFIX) return;
    if (flags & OS_DESKTOP_IME_CANDIDATE_USER) {
        os_ime_userdict_touch(state->userdict, state->engine, key, strlen(key),
                              text, strlen(text), 2U);
        return;
    }
    if (index == 0) return;
    os_ime_userdict_touch(state->userdict, state->engine, key, strlen(key),
                          text, strlen(text), 4U);
}

static inline void os_desktop_ime_commit_index(
        os_desktop_ime_state_t *state, uint32_t index, const char *suffix) {
    if (!state || !state->candidate_count) return;
    if (index >= state->candidate_count) index = 0;
    const char *base_text = state->candidates[index];
    uint32_t body_length = (uint32_t)strlen(state->body);
    uint32_t consumed = state->candidate_consumed[index];
    if (consumed == 0 || consumed > body_length) consumed = body_length;
    int has_suffix = suffix && suffix[0];
    if (has_suffix) consumed = body_length;
    char commit_text[OS_DESKTOP_IME_TEXT_MAX];
    os_desktop_ime_copy(commit_text, sizeof(commit_text), base_text);
    if (has_suffix) os_desktop_ime_append(commit_text, sizeof(commit_text), suffix);
    if (consumed == body_length) {
        char key[OS_DESKTOP_IME_BODY_MAX];
        os_desktop_ime_learning_key(state, key, sizeof(key));
        os_desktop_ime_learn_candidate(state, key, base_text, index,
                                        state->candidate_flags[index]);
    }
    if (consumed < body_length) {
        os_desktop_ime_set_commit_keep(state, commit_text);
        memmove(state->body, state->body + consumed,
                body_length - consumed + 1U);
        while (state->body[0] == '\'')
            memmove(state->body, state->body + 1U, strlen(state->body));
        os_desktop_ime_refresh(state);
    } else {
        os_desktop_ime_set_commit(state, commit_text);
    }
}

static inline void os_desktop_ime_commit_selected(os_desktop_ime_state_t *state) {
    if (!state || !state->candidate_count) return;
    uint32_t index = state->selected;
    if (index >= state->candidate_count) index = 0;
    os_desktop_ime_commit_index(state, index, "");
}

static inline void os_desktop_ime_commit_selected_suffix(
        os_desktop_ime_state_t *state, const char *suffix) {
    if (!state || !state->candidate_count) return;
    uint32_t index = state->selected;
    if (index >= state->candidate_count) index = 0;
    os_desktop_ime_commit_index(state, index, suffix);
}

static inline uint32_t os_desktop_ime_utf8_decode(const char *text,
                                                   size_t bytes) {
    if (!text || !bytes) return 0;
    const unsigned char *p = (const unsigned char *)text;
    if (p[0] < 0x80U) return p[0];
    if ((p[0] & 0xE0U) == 0xC0U && bytes >= 2U)
        return ((uint32_t)(p[0] & 0x1FU) << 6) | (p[1] & 0x3FU);
    if ((p[0] & 0xF0U) == 0xE0U && bytes >= 3U)
        return ((uint32_t)(p[0] & 0x0FU) << 12) |
               ((uint32_t)(p[1] & 0x3FU) << 6) | (p[2] & 0x3FU);
    if ((p[0] & 0xF8U) == 0xF0U && bytes >= 4U)
        return ((uint32_t)(p[0] & 0x07U) << 18) |
               ((uint32_t)(p[1] & 0x3FU) << 12) |
               ((uint32_t)(p[2] & 0x3FU) << 6) | (p[3] & 0x3FU);
    return 0;
}

static inline size_t os_desktop_ime_utf8_size(const char *text) {
    if (!text || !text[0]) return 0;
    const unsigned char *p = (const unsigned char *)text;
    if (p[0] < 0x80U) return 1;
    if ((p[0] & 0xE0U) == 0xC0U) return 2;
    if ((p[0] & 0xF0U) == 0xE0U) return 3;
    if ((p[0] & 0xF8U) == 0xF0U) return 4;
    return 1;
}


/* ------------------------------------------------------------ pinyin data */

typedef struct {
    const char *pinyin;
    const char *candidates[3];
} os_desktop_pinyin_syllable_t;

typedef struct {
    const char *pinyin;
    const char *candidates[4];
} os_desktop_pinyin_phrase_t;

static const os_desktop_pinyin_syllable_t g_os_desktop_pinyin[] = {
    {"a", {"啊", "阿", "呵"}}, {"ai", {"爱", "埃", "挨"}},
    {"an", {"安", "按", "暗"}}, {"ao", {"奥", "熬", "傲"}},
    {"ba", {"八", "把", "吧"}}, {"bai", {"白", "百", "摆"}},
    {"ban", {"办", "半", "班"}}, {"bao", {"包", "报", "保"}},
    {"bei", {"被", "北", "倍"}}, {"ben", {"本", "笨", "奔"}},
    {"bi", {"比", "必", "笔"}}, {"bian", {"变", "边", "便"}},
    {"bing", {"并", "病", "兵"}}, {"bo", {"波", "博", "播"}},
    {"bu", {"不", "部", "步"}}, {"cai", {"才", "采", "菜"}},
    {"can", {"参", "残", "餐"}}, {"cao", {"草", "操", "曹"}},
    {"ce", {"策", "测", "侧"}}, {"cha", {"差", "查", "茶"}},
    {"chan", {"产", "缠", "禅"}}, {"chang", {"长", "常", "场"}},
    {"chao", {"超", "朝", "潮"}}, {"che", {"车", "彻", "撤"}},
    {"chen", {"陈", "沉", "晨"}}, {"cheng", {"成", "城", "程"}},
    {"chi", {"吃", "持", "迟"}}, {"chu", {"出", "初", "处"}},
    {"ci", {"次", "词", "此"}}, {"cong", {"从", "聪", "葱"}},
    {"da", {"大", "达", "打"}}, {"dai", {"带", "代", "待"}},
    {"dan", {"但", "单", "弹"}}, {"dang", {"当", "党", "挡"}},
    {"dao", {"到", "道", "倒"}}, {"de", {"的", "得", "德"}},
    {"deng", {"等", "灯", "登"}}, {"di", {"地", "第", "低"}},
    {"dian", {"点", "电", "店"}}, {"ding", {"定", "顶", "订"}},
    {"dong", {"东", "动", "冬"}}, {"dou", {"都", "斗", "豆"}},
    {"du", {"读", "度", "独"}}, {"dui", {"对", "队", "堆"}},
    {"duo", {"多", "朵", "夺"}}, {"e", {"饿", "额", "鹅"}},
    {"er", {"二", "儿", "耳"}}, {"fa", {"发", "法", "罚"}},
    {"fan", {"反", "饭", "翻"}}, {"fang", {"方", "放", "房"}},
    {"fei", {"飞", "非", "费"}}, {"fen", {"分", "粉", "份"}},
    {"feng", {"风", "封", "峰"}}, {"fu", {"服", "夫", "福"}},
    {"gai", {"该", "改", "盖"}}, {"gan", {"干", "感", "敢"}},
    {"gang", {"刚", "港", "钢"}}, {"gao", {"高", "告", "搞"}},
    {"ge", {"个", "哥", "歌"}}, {"gei", {"给", "给", "给"}},
    {"gen", {"跟", "根", "亘"}}, {"geng", {"更", "耕", "庚"}},
    {"gong", {"工", "公", "功"}}, {"gou", {"够", "狗", "构"}},
    {"gu", {"古", "故", "姑"}}, {"guan", {"关", "管", "观"}},
    {"guang", {"光", "广", "逛"}}, {"gui", {"贵", "归", "鬼"}},
    {"guo", {"国", "过", "果"}}, {"ha", {"哈", "哈", "哈"}},
    {"hai", {"还", "海", "害"}}, {"han", {"汉", "含", "韩"}},
    {"hang", {"行", "航", "杭"}}, {"hao", {"好", "号", "豪"}},
    {"he", {"和", "何", "河"}}, {"hen", {"很", "恨", "狠"}},
    {"hong", {"红", "洪", "宏"}}, {"hou", {"后", "候", "厚"}},
    {"hu", {"湖", "户", "互"}}, {"hua", {"话", "化", "花"}},
    {"huan", {"换", "欢", "环"}}, {"hui", {"会", "回", "汇"}},
    {"huo", {"火", "活", "或"}}, {"ji", {"机", "几", "记"}},
    {"jia", {"家", "加", "价"}}, {"jian", {"见", "间", "建"}},
    {"jiang", {"将", "讲", "江"}}, {"jiao", {"叫", "教", "交"}},
    {"jie", {"姐", "界", "接"}}, {"jin", {"今", "进", "金"}},
    {"jing", {"经", "京", "精"}}, {"jiu", {"九", "就", "旧"}},
    {"ju", {"居", "局", "举"}}, {"jue", {"觉", "决", "绝"}},
    {"jun", {"军", "均", "君"}}, {"kai", {"开", "凯", "慨"}},
    {"kan", {"看", "刊", "砍"}}, {"ke", {"可", "科", "课"}},
    {"kong", {"空", "控", "孔"}}, {"kou", {"口", "扣", "寇"}},
    {"ku", {"苦", "库", "哭"}}, {"kuai", {"快", "块", "筷"}},
    {"kuan", {"宽", "款", "宽"}}, {"kui", {"亏", "愧", "魁"}},
    {"kun", {"困", "昆", "捆"}}, {"kuo", {"扩", "阔", "括"}},
    {"la", {"拉", "啦", "辣"}}, {"lai", {"来", "赖", "莱"}},
    {"lan", {"蓝", "览", "兰"}}, {"lang", {"浪", "狼", "朗"}},
    {"lao", {"老", "劳", "牢"}}, {"le", {"了", "乐", "勒"}},
    {"lei", {"类", "累", "雷"}}, {"leng", {"冷", "愣", "冷"}},
    {"li", {"里", "力", "理"}}, {"lian", {"连", "脸", "联"}},
    {"liang", {"两", "量", "亮"}}, {"liao", {"料", "聊", "疗"}},
    {"lin", {"林", "临", "邻"}}, {"ling", {"零", "令", "领"}},
    {"liu", {"六", "流", "留"}}, {"long", {"龙", "隆", "笼"}},
    {"lu", {"路", "录", "陆"}}, {"lv", {"绿", "旅", "律"}},
    {"luo", {"罗", "落", "洛"}}, {"ma", {"吗", "妈", "马"}},
    {"mai", {"买", "卖", "麦"}}, {"man", {"满", "慢", "曼"}},
    {"mang", {"忙", "盲", "芒"}}, {"mao", {"毛", "冒", "猫"}},
    {"me", {"么", "么", "么"}}, {"mei", {"没", "美", "每"}},
    {"men", {"们", "门", "闷"}}, {"meng", {"梦", "猛", "蒙"}},
    {"mi", {"米", "密", "迷"}}, {"mian", {"面", "免", "棉"}},
    {"miao", {"秒", "妙", "苗"}}, {"min", {"民", "敏", "闽"}},
    {"ming", {"名", "明", "命"}}, {"mo", {"末", "摸", "默"}},
    {"mu", {"目", "木", "母"}}, {"na", {"那", "拿", "哪"}},
    {"nai", {"奶", "耐", "乃"}}, {"nan", {"南", "难", "男"}},
    {"nao", {"脑", "闹", "恼"}}, {"ne", {"呢", "呢", "呢"}},
    {"nei", {"内", "那", "内"}}, {"neng", {"能", "能", "能"}},
    {"ni", {"你", "泥", "呢"}}, {"nian", {"年", "念", "粘"}},
    {"niang", {"娘", "酿", "娘"}}, {"niao", {"鸟", "尿", "鸟"}},
    {"nin", {"您", "您", "您"}}, {"ning", {"宁", "凝", "拧"}},
    {"niu", {"牛", "扭", "纽"}}, {"nong", {"农", "弄", "浓"}},
    {"nu", {"努", "怒", "奴"}}, {"nv", {"女", "女", "女"}},
    {"nuo", {"诺", "挪", "娜"}}, {"o", {"哦", "哦", "哦"}},
    {"ou", {"欧", "偶", "藕"}}, {"pa", {"怕", "爬", "趴"}},
    {"pai", {"拍", "排", "派"}}, {"pan", {"盘", "判", "盼"}},
    {"pang", {"旁", "胖", "庞"}}, {"pao", {"跑", "泡", "炮"}},
    {"pei", {"陪", "配", "赔"}}, {"pen", {"盆", "喷", "盆"}},
    {"peng", {"朋", "碰", "捧"}}, {"pi", {"皮", "批", "匹"}},
    {"pian", {"片", "篇", "骗"}}, {"piao", {"票", "飘", "漂"}},
    {"pin", {"品", "拼", "贫"}}, {"ping", {"平", "评", "瓶"}},
    {"po", {"破", "婆", "坡"}}, {"pu", {"普", "铺", "扑"}},
    {"qi", {"起", "其", "气"}}, {"qian", {"前", "钱", "千"}},
    {"qiang", {"强", "墙", "抢"}}, {"qiao", {"桥", "巧", "敲"}},
    {"qie", {"且", "切", "怯"}}, {"qin", {"亲", "勤", "琴"}},
    {"qing", {"请", "清", "情"}}, {"qiu", {"秋", "求", "球"}},
    {"qu", {"去", "区", "取"}}, {"quan", {"全", "权", "泉"}},
    {"que", {"却", "确", "缺"}}, {"qun", {"群", "裙", "群"}},
    {"ran", {"然", "燃", "染"}}, {"rang", {"让", "壤", "让"}},
    {"re", {"热", "惹", "热"}}, {"ren", {"人", "认", "任"}},
    {"reng", {"仍", "扔", "仍"}}, {"ri", {"日", "日", "日"}},
    {"rong", {"容", "荣", "融"}}, {"rou", {"肉", "柔", "肉"}},
    {"ru", {"如", "入", "乳"}}, {"ruan", {"软", "软", "软"}},
    {"rui", {"瑞", "锐", "瑞"}}, {"run", {"润", "闰", "润"}},
    {"ruo", {"若", "弱", "若"}}, {"sa", {"撒", "洒", "撒"}},
    {"sai", {"赛", "塞", "赛"}}, {"san", {"三", "散", "伞"}},
    {"sang", {"桑", "丧", "嗓"}}, {"sao", {"扫", "嫂", "扫"}},
    {"se", {"色", "涩", "色"}}, {"sha", {"沙", "杀", "傻"}},
    {"shan", {"山", "闪", "善"}}, {"shang", {"上", "商", "伤"}},
    {"shao", {"少", "烧", "稍"}}, {"she", {"社", "设", "蛇"}},
    {"shen", {"身", "深", "神"}}, {"sheng", {"生", "声", "省"}},
    {"shi", {"是", "时", "事"}}, {"shou", {"手", "收", "受"}},
    {"shu", {"书", "树", "数"}}, {"shua", {"刷", "耍", "刷"}},
    {"shuai", {"帅", "摔", "率"}}, {"shuan", {"栓", "涮", "栓"}},
    {"shuang", {"双", "爽", "双"}}, {"shui", {"水", "谁", "睡"}},
    {"shun", {"顺", "瞬", "顺"}}, {"shuo", {"说", "硕", "说"}},
    {"si", {"四", "思", "死"}}, {"song", {"送", "松", "宋"}},
    {"su", {"素", "速", "苏"}}, {"suan", {"算", "酸", "蒜"}},
    {"sui", {"虽", "岁", "随"}}, {"sun", {"孙", "损", "笋"}},
    {"suo", {"所", "锁", "缩"}}, {"ta", {"他", "她", "它"}},
    {"tai", {"台", "太", "抬"}}, {"tan", {"谈", "弹", "叹"}},
    {"tang", {"唐", "糖", "躺"}}, {"tao", {"逃", "讨", "套"}},
    {"te", {"特", "特", "特"}}, {"teng", {"疼", "腾", "疼"}},
    {"ti", {"提", "体", "题"}}, {"tian", {"天", "田", "甜"}},
    {"tiao", {"条", "跳", "调"}}, {"tie", {"铁", "贴", "铁"}},
    {"ting", {"听", "停", "庭"}}, {"tong", {"同", "通", "童"}},
    {"tou", {"头", "投", "透"}}, {"tu", {"图", "土", "涂"}},
    {"tuan", {"团", "团", "团"}}, {"tui", {"推", "退", "腿"}},
    {"tuo", {"拖", "脱", "托"}}, {"wa", {"挖", "娃", "瓦"}},
    {"wai", {"外", "歪", "外"}}, {"wan", {"完", "万", "晚"}},
    {"wang", {"王", "网", "往"}}, {"wei", {"为", "位", "未"}},
    {"wen", {"文", "问", "闻"}}, {"weng", {"翁", "嗡", "翁"}},
    {"wo", {"我", "握", "窝"}}, {"wu", {"无", "五", "物"}},
    {"xi", {"西", "喜", "系"}}, {"xia", {"下", "夏", "吓"}},
    {"xian", {"先", "现", "线"}}, {"xiang", {"想", "向", "相"}},
    {"xiao", {"小", "笑", "校"}}, {"xie", {"些", "写", "谢"}},
    {"xin", {"新", "心", "信"}}, {"xing", {"行", "星", "性"}},
    {"xiong", {"兄", "熊", "胸"}}, {"xiu", {"修", "休", "秀"}},
    {"xu", {"需", "许", "续"}}, {"xuan", {"选", "宣", "旋"}},
    {"xue", {"学", "雪", "血"}}, {"xun", {"寻", "训", "迅"}},
    {"ya", {"呀", "压", "牙"}}, {"yan", {"眼", "言", "研"}},
    {"yang", {"样", "阳", "养"}}, {"yao", {"要", "药", "摇"}},
    {"ye", {"也", "夜", "业"}}, {"yi", {"一", "以", "已"}},
    {"yin", {"音", "因", "引"}}, {"ying", {"应", "影", "英"}},
    {"yong", {"用", "永", "勇"}}, {"you", {"有", "又", "友"}},
    {"yu", {"与", "语", "雨"}}, {"yuan", {"远", "元", "原"}},
    {"yue", {"月", "越", "约"}}, {"yun", {"云", "运", "允"}},
    {"za", {"杂", "砸", "杂"}}, {"zai", {"在", "再", "载"}},
    {"zan", {"赞", "暂", "攒"}}, {"zang", {"藏", "脏", "藏"}},
    {"zao", {"早", "造", "遭"}}, {"ze", {"则", "责", "泽"}},
    {"zei", {"贼", "贼", "贼"}}, {"zen", {"怎", "怎", "怎"}},
    {"zeng", {"增", "赠", "曾"}}, {"zha", {"扎", "炸", "眨"}},
    {"zhai", {"摘", "窄", "债"}}, {"zhan", {"站", "战", "展"}},
    {"zhang", {"张", "长", "章"}}, {"zhao", {"找", "照", "招"}},
    {"zhe", {"这", "着", "者"}}, {"zhen", {"真", "针", "阵"}},
    {"zheng", {"正", "整", "争"}}, {"zhi", {"只", "知", "直"}},
    {"zhong", {"中", "种", "重"}}, {"zhou", {"周", "州", "舟"}},
    {"zhu", {"主", "住", "注"}}, {"zhua", {"抓", "抓", "抓"}},
    {"zhuan", {"专", "转", "赚"}}, {"zhuang", {"装", "状", "撞"}},
    {"zhui", {"追", "坠", "追"}}, {"zhun", {"准", "准", "准"}},
    {"zhuo", {"桌", "捉", "卓"}}, {"zi", {"字", "子", "自"}},
    {"zong", {"总", "宗", "纵"}}, {"zou", {"走", "奏", "揍"}},
    {"zu", {"组", "足", "租"}}, {"zuan", {"钻", "攥", "钻"}},
    {"zui", {"最", "嘴", "罪"}}, {"zun", {"尊", "遵", "尊"}},
    {"zuo", {"做", "作", "坐"}},
};

static const os_desktop_pinyin_phrase_t g_os_desktop_pinyin_phrases[] = {
    {"nihao", {"你好", "拟好", "", ""}},
    {"zhongguo", {"中国", "中国", "", ""}},
    {"shijie", {"世界", "世界", "", ""}},
    {"renmin", {"人民", "人民", "", ""}},
    {"xiexie", {"谢谢", "谢谢", "", ""}},
    {"zaijian", {"再见", "再见", "", ""}},
    {"diannao", {"电脑", "电脑", "", ""}},
    {"kaishi", {"开始", "开始", "", ""}},
    {"xuesheng", {"学生", "学生", "", ""}},
    {"laoshi", {"老师", "老师", "", ""}},
    {"pengyou", {"朋友", "朋友", "", ""}},
    {"zhongwen", {"中文", "中文", "", ""}},
    {"heping", {"和平", "和平", "", ""}},
    {"fazhan", {"发展", "发展", "", ""}},
    {"wenhua", {"文化", "文化", "", ""}},
    {"jiaoyu", {"教育", "教育", "", ""}},
    {"kexue", {"科学", "科学", "", ""}},
    {"jishu", {"技术", "技术", "", ""}},
    {"shehui", {"社会", "社会", "", ""}},
    {"ziran", {"自然", "自然", "", ""}},
    {"yanjiu", {"研究", "研究", "", ""}},
    {"gongzuo", {"工作", "工作", "", ""}},
    {"xihuan", {"喜欢", "喜欢", "", ""}},
    {"kuaile", {"快乐", "快乐", "", ""}},
    {"shengri", {"生日", "生日", "", ""}},
    {"xinnian", {"新年", "新年", "", ""}},
    {"mingtian", {"明天", "明天", "", ""}},
    {"tianqi", {"天气", "天气", "", ""}},
    {"renwen", {"人文", "人文", "", ""}},
};

static inline const os_desktop_pinyin_syllable_t *
os_desktop_ime_pinyin_syllable(const char *text, size_t length) {
    for (size_t i = 0;
         i < sizeof(g_os_desktop_pinyin) / sizeof(g_os_desktop_pinyin[0]); ++i) {
        if (strlen(g_os_desktop_pinyin[i].pinyin) == length &&
            memcmp(g_os_desktop_pinyin[i].pinyin, text, length) == 0)
            return &g_os_desktop_pinyin[i];
    }
    return NULL;
}

static inline void os_desktop_ime_pinyin_inline_refresh(os_desktop_ime_state_t *state) {
    os_desktop_ime_copy(state->preedit, sizeof(state->preedit), state->body);
    os_desktop_ime_clear_candidates(state);
    if (!state->body[0]) return;

    for (size_t i = 0;
         i < sizeof(g_os_desktop_pinyin_phrases) /
             sizeof(g_os_desktop_pinyin_phrases[0]); ++i) {
        if (strcmp(state->body, g_os_desktop_pinyin_phrases[i].pinyin) == 0) {
            for (size_t c = 0; c < 4; ++c)
                os_desktop_ime_add_candidate(
                    state, g_os_desktop_pinyin_phrases[i].candidates[c]);
            return;
        }
    }

    const os_desktop_pinyin_syllable_t *parts[16];
    uint32_t part_count = 0;
    size_t position = 0;
    size_t length = strlen(state->body);
    while (position < length) {
        size_t remaining = length - position;
        const os_desktop_pinyin_syllable_t *best = NULL;
        size_t best_length = 0;
        for (size_t i = 0;
             i < sizeof(g_os_desktop_pinyin) / sizeof(g_os_desktop_pinyin[0]);
             ++i) {
            size_t candidate_length = strlen(g_os_desktop_pinyin[i].pinyin);
            if (candidate_length <= remaining &&
                candidate_length > best_length &&
                memcmp(g_os_desktop_pinyin[i].pinyin,
                       state->body + position, candidate_length) == 0) {
                best = &g_os_desktop_pinyin[i];
                best_length = candidate_length;
            }
        }
        if (!best || part_count >= 16) return;
        parts[part_count++] = best;
        position += best_length;
    }
    if (!part_count) return;

    char base[OS_DESKTOP_IME_CANDIDATE_BYTES] = "";
    for (uint32_t i = 0; i < part_count; ++i) {
        if (!os_desktop_ime_append(base, sizeof(base),
                                   parts[i]->candidates[0]))
            return;
    }
    os_desktop_ime_add_candidate(state, base);

    for (uint32_t position_index = 0; position_index < part_count;
         ++position_index) {
        for (uint32_t alternative = 1; alternative < 3; ++alternative) {
            if (!parts[position_index]->candidates[alternative] ||
                !parts[position_index]->candidates[alternative][0])
                continue;
            char candidate[OS_DESKTOP_IME_CANDIDATE_BYTES] = "";
            for (uint32_t i = 0; i < part_count; ++i) {
                const char *text = i == position_index
                    ? parts[i]->candidates[alternative]
                    : parts[i]->candidates[0];
                if (!os_desktop_ime_append(candidate, sizeof(candidate),
                                           text)) {
                    candidate[0] = '\0';
                    break;
                }
            }
            if (candidate[0]) os_desktop_ime_add_candidate(state, candidate);
            if (state->candidate_count >= OS_DESKTOP_IME_CANDIDATE_MAX) return;
        }
    }
}

/* ------------------------------------------------------------ zhuyin data */

typedef struct {
    const char *bopomofo;
    const char *candidates[3];
} os_desktop_zhuyin_entry_t;

static const os_desktop_zhuyin_entry_t g_os_desktop_zhuyin[] = {
    {"ㄋㄧˇ", {"你", "尼", "擬"}}, {"ㄏㄠˇ", {"好", "號", "郝"}},
    {"ㄕˋ", {"是", "事", "市"}}, {"ㄓㄨㄥ", {"中", "鐘", "終"}},
    {"ㄍㄨㄛˊ", {"國", "郭", "幗"}}, {"ㄨㄣˊ", {"文", "聞", "紋"}},
    {"ㄗˋ", {"字", "自", "恣"}}, {"ㄉㄧㄢˋ", {"電", "店", "甸"}},
    {"ㄏㄨㄚˋ", {"話", "化", "畫"}}, {"ㄊㄞˊ", {"臺", "台", "抬"}},
    {"ㄨㄢ", {"灣", "彎", "豌"}}, {"ㄖㄣˊ", {"人", "仁", "任"}},
    {"ㄇㄧㄣˊ", {"民", "岷", "珉"}}, {"ㄍㄨㄥ", {"工", "公", "功"}},
    {"ㄏㄜˊ", {"和", "何", "河"}}, {"ㄉㄚˋ", {"大", "達", "大"}},
    {"ㄒㄩㄝˊ", {"學", "穴", "學"}}, {"ㄕㄥ", {"生", "聲", "升"}},
    {"ㄒㄧㄝˋ", {"謝", "洩", "謝"}}, {"ㄗㄞˋ", {"在", "再", "載"}},
    {"ㄐㄧㄢˋ", {"見", "建", "件"}}, {"ㄎㄞ", {"開", "開", "開"}},
    {"ㄌㄠˇ", {"老", "姥", "老"}}, {"ㄆㄥˊ", {"朋", "彭", "蓬"}},
    {"ㄧㄡˇ", {"有", "友", "酉"}}, {"ㄨㄛˇ", {"我", "我", "我"}},
    {"ㄊㄚ", {"他", "她", "它"}}, {"ㄉㄜ", {"的", "得", "德"}},
    {"ㄌㄜ", {"了", "了", "了"}}, {"ㄔㄤˊ", {"長", "常", "場"}},
    {"ㄢ", {"安", "按", "暗"}}, {"ㄑㄩㄢˊ", {"全", "權", "泉"}},
    {"ㄏㄨㄚ", {"花", "華", "花"}}, {"ㄐㄧ", {"機", "幾", "雞"}},
    {"ㄕㄨ", {"書", "樹", "數"}}, {"ㄒㄧˇ", {"喜", "洗", "喜"}},
    {"ㄏㄨㄢ", {"歡", "環", "歡"}}, {"ㄎㄨㄞˋ", {"快", "塊", "筷"}},
    {"ㄒㄧㄥ", {"星", "行", "性"}}, {"ㄈㄨˋ", {"父", "付", "富"}},
    {"ㄖ", {"日", "日", "日"}}, {"ㄒㄧㄣ", {"新", "心", "信"}},
    {"ㄋㄧㄢˊ", {"年", "粘", "年"}}, {"ㄩㄣˊ", {"雲", "云", "雲"}},
    {"ㄒㄧㄤˇ", {"想", "享", "想"}}, {"ㄔㄥˊ", {"成", "城", "程"}},
    {"ㄓㄣ", {"真", "針", "珍"}}, {"ㄒㄧㄢ", {"先", "仙", "先"}},
    {"ㄓㄜˋ", {"這", "著", "這"}}, {"ㄌㄧˇ", {"里", "理", "李"}},
    {"ㄍㄣ", {"跟", "根", "跟"}}, {"ㄕㄨㄛ", {"說", "說", "說"}},
    {"ㄊㄧㄥ", {"聽", "停", "聽"}}, {"ㄇㄚ", {"媽", "嗎", "媽"}},
    {"ㄉㄨㄟˋ", {"對", "隊", "對"}}, {"ㄅㄨˋ", {"不", "布", "部"}},
    {"ㄑㄧˇ", {"起", "啟", "起"}}, {"ㄑㄧㄥ", {"清", "青", "輕"}},
    {"ㄇㄟˊ", {"沒", "梅", "媒"}}, {"ㄍㄨㄢ", {"關", "觀", "官"}},
    {"ㄨㄟˋ", {"為", "位", "未"}}, {"ㄇㄣ", {"們", "門", "們"}},
    {"ㄧ", {"一", "衣", "醫"}}, {"ㄋㄩˇ", {"女", "女", "女"}},
    {"ㄇㄧㄥˊ", {"明", "名", "明"}}, {"ㄊㄧㄢ", {"天", "天", "天"}},
    {"ㄍㄥ", {"更", "耕", "更"}}, {"ㄐㄧㄠ", {"教", "交", "郊"}},
    {"ㄕㄣ", {"身", "深", "神"}}, {"ㄇㄜ", {"麼", "麼", "麼"}},
};

static const char *const g_os_desktop_zhuyin_keys[128] = {
    ['1'] = "ㄅ", ['2'] = "ㄉ", ['3'] = "ˇ", ['4'] = "ˋ",
    ['5'] = "ㄓ", ['6'] = "ˊ", ['7'] = "˙", ['8'] = "ㄚ",
    ['9'] = "ㄞ", ['0'] = "ㄢ", ['-'] = "ㄦ",
    ['q'] = "ㄆ", ['w'] = "ㄊ", ['e'] = "ㄍ", ['r'] = "ㄐ",
    ['t'] = "ㄔ", ['y'] = "ㄗ", ['u'] = "ㄧ", ['i'] = "ㄛ",
    ['o'] = "ㄟ", ['p'] = "ㄣ",
    ['a'] = "ㄇ", ['s'] = "ㄋ", ['d'] = "ㄎ", ['f'] = "ㄑ",
    ['g'] = "ㄕ", ['h'] = "ㄘ", ['j'] = "ㄨ", ['k'] = "ㄜ",
    ['l'] = "ㄠ", [';'] = "ㄤ",
    ['z'] = "ㄈ", ['x'] = "ㄌ", ['c'] = "ㄏ", ['v'] = "ㄒ",
    ['b'] = "ㄖ", ['n'] = "ㄙ", ['m'] = "ㄩ", [','] = "ㄝ",
    ['.'] = "ㄡ", ['/'] = "ㄥ",
};

static inline void os_desktop_ime_zhuyin_inline_refresh(os_desktop_ime_state_t *state) {
    os_desktop_ime_copy(state->preedit, sizeof(state->preedit), state->body);
    os_desktop_ime_clear_candidates(state);
    if (!state->body[0]) return;
    for (size_t i = 0;
         i < sizeof(g_os_desktop_zhuyin) / sizeof(g_os_desktop_zhuyin[0]);
         ++i) {
        if (strcmp(state->body, g_os_desktop_zhuyin[i].bopomofo) == 0) {
            for (size_t c = 0; c < 3; ++c)
                os_desktop_ime_add_candidate(
                    state, g_os_desktop_zhuyin[i].candidates[c]);
            return;
        }
    }
}

/* ----------------------------------------------------------- japanese data */

typedef struct {
    const char *romaji;
    const char *kana;
} os_desktop_romaji_entry_t;

static const os_desktop_romaji_entry_t g_os_desktop_romaji[] = {
    {"kya", "きゃ"}, {"kyu", "きゅ"}, {"kyo", "きょ"},
    {"sha", "しゃ"}, {"shu", "しゅ"}, {"sho", "しょ"},
    {"cha", "ちゃ"}, {"chu", "ちゅ"}, {"cho", "ちょ"},
    {"nya", "にゃ"}, {"nyu", "にゅ"}, {"nyo", "にょ"},
    {"hya", "ひゃ"}, {"hyu", "ひゅ"}, {"hyo", "ひょ"},
    {"mya", "みゃ"}, {"myu", "みゅ"}, {"myo", "みょ"},
    {"rya", "りゃ"}, {"ryu", "りゅ"}, {"ryo", "りょ"},
    {"gya", "ぎゃ"}, {"gyu", "ぎゅ"}, {"gyo", "ぎょ"},
    {"ja", "じゃ"}, {"ju", "じゅ"}, {"jo", "じょ"},
    {"bya", "びゃ"}, {"byu", "びゅ"}, {"byo", "びょ"},
    {"pya", "ぴゃ"}, {"pyu", "ぴゅ"}, {"pyo", "ぴょ"},
    {"ka", "か"}, {"ki", "き"}, {"ku", "く"}, {"ke", "け"}, {"ko", "こ"},
    {"sa", "さ"}, {"si", "し"}, {"shi", "し"}, {"su", "す"}, {"se", "せ"},
    {"so", "そ"}, {"ta", "た"}, {"ti", "ち"}, {"chi", "ち"}, {"tu", "つ"},
    {"tsu", "つ"}, {"te", "て"}, {"to", "と"}, {"na", "な"}, {"ni", "に"},
    {"nu", "ぬ"}, {"ne", "ね"}, {"no", "の"}, {"ha", "は"}, {"hi", "ひ"},
    {"hu", "ふ"}, {"fu", "ふ"}, {"he", "へ"}, {"ho", "ほ"}, {"ma", "ま"},
    {"mi", "み"}, {"mu", "む"}, {"me", "め"}, {"mo", "も"}, {"ya", "や"},
    {"yu", "ゆ"}, {"yo", "よ"}, {"ra", "ら"}, {"ri", "り"}, {"ru", "る"},
    {"re", "れ"}, {"ro", "ろ"}, {"wa", "わ"}, {"wo", "を"}, {"wi", "うぃ"},
    {"we", "うぇ"}, {"ga", "が"}, {"gi", "ぎ"}, {"gu", "ぐ"}, {"ge", "げ"},
    {"go", "ご"}, {"za", "ざ"}, {"zi", "じ"}, {"ji", "じ"}, {"zu", "ず"},
    {"ze", "ぜ"}, {"zo", "ぞ"}, {"da", "だ"}, {"di", "ぢ"}, {"du", "づ"},
    {"de", "で"}, {"do", "ど"}, {"ba", "ば"}, {"bi", "び"}, {"bu", "ぶ"},
    {"be", "べ"}, {"bo", "ぼ"}, {"pa", "ぱ"}, {"pi", "ぴ"}, {"pu", "ぷ"},
    {"pe", "ぺ"}, {"po", "ぽ"}, {"fa", "ふぁ"}, {"fi", "ふぃ"},
    {"fe", "ふぇ"}, {"fo", "ふぉ"},
};

static const char *os_desktop_ime_romaji_lookup(const char *text, size_t length) {
    for (size_t i = 0;
         i < sizeof(g_os_desktop_romaji) / sizeof(g_os_desktop_romaji[0]);
         ++i) {
        if (strlen(g_os_desktop_romaji[i].romaji) == length &&
            memcmp(g_os_desktop_romaji[i].romaji, text, length) == 0)
            return g_os_desktop_romaji[i].kana;
    }
    return NULL;
}

static inline int os_desktop_ime_is_vowel_ascii(char c) {
    return c == 'a' || c == 'i' || c == 'u' || c == 'e' || c == 'o';
}

static inline int os_desktop_ime_romaji_convert(const char *raw,
                                                char *output,
                                                size_t capacity,
                                                int *incomplete) {
    if (incomplete) *incomplete = 0;
    if (!output || !capacity) return 0;
    output[0] = '\0';
    size_t length = strlen(raw);
    size_t position = 0;
    while (position < length) {
        const char *match = NULL;
        size_t match_length = 0;
        for (size_t span = 3; span >= 2; --span) {
            if (position + span > length) continue;
            match = os_desktop_ime_romaji_lookup(raw + position, span);
            if (match) { match_length = span; break; }
        }
        if (!match && position + 1 <= length) {
            char one = raw[position];
            if (one == 'n') {
                /* n before a vowel/y is part of a syllable and is handled by
                 * the multi-character table; otherwise it is the moraic n. */
                match = "ん";
                match_length = 1;
            } else if (one == '-') {
                match = "ー";
                match_length = 1;
            } else if (one > 0 && strchr("aiueo", one)) {
                static const char *const vowels[5] = {"あ", "い", "う", "え", "お"};
                match = vowels[strchr("aiueo", one) - "aiueo"];
                match_length = 1;
            }
        }
        if (!match && position + 1 < length) {
            char one = raw[position];
            char next = raw[position + 1];
            if (one == next && one != 'n' && strchr("kstpgzdb", one)) {
                match = "っ";
                match_length = 1;
            }
        }
        if (match) {
            if (!os_desktop_ime_append(output, capacity, match)) break;
            position += match_length;
            continue;
        }
        /* Leave an unmatched tail visible instead of silently dropping it. */
        if (incomplete) *incomplete = 1;
        if (!os_desktop_ime_append_cp(output, capacity,
                                      (unsigned char)raw[position]))
            break;
        ++position;
    }
    return (int)strlen(output);
}

static inline void os_desktop_ime_hiragana_to_katakana(const char *input,
                                                       char *output,
                                                       size_t capacity) {
    if (!output || !capacity) return;
    output[0] = '\0';
    if (!input) return;
    const unsigned char *cursor = (const unsigned char *)input;
    while (*cursor) {
        unsigned char lead = *cursor++;
        uint32_t codepoint = lead;
        unsigned int extra = lead >= 0xF0 ? 3U : lead >= 0xE0 ? 2U
                            : lead >= 0xC0 ? 1U : 0U;
        if (extra) {
            codepoint = lead & (0x7FU >> (extra + 1U));
            for (unsigned int i = 0; i < extra; ++i) {
                if ((*cursor & 0xC0U) != 0x80U) { codepoint = '?'; break; }
                codepoint = (codepoint << 6) | (*cursor++ & 0x3FU);
            }
        }
        if (codepoint >= 0x3041U && codepoint <= 0x3096U)
            codepoint += 0x60U;
        os_desktop_ime_append_cp(output, capacity, codepoint);
    }
}

static inline void os_desktop_ime_japanese_inline_refresh(os_desktop_ime_state_t *state) {
    os_desktop_ime_clear_candidates(state);
    static const struct {
        const char *romaji;
        const char *hiragana;
        const char *katakana;
    } phrases[] = {
        {"konnichiwa", "こんにちは", "コンニチハ"},
        {"konbanwa", "こんばんは", "コンバンハ"},
        {"ohayou", "おはよう", "オハヨウ"},
        {"arigatou", "ありがとう", "アリガトウ"},
        {"sayounara", "さようなら", "サヨウナラ"},
        {"sumimasen", "すみません", "スミマセン"},
    };
    for (size_t i = 0; i < sizeof(phrases) / sizeof(phrases[0]); ++i) {
        if (strcmp(state->body, phrases[i].romaji) == 0) {
            os_desktop_ime_copy(state->preedit, sizeof(state->preedit),
                                phrases[i].hiragana);
            os_desktop_ime_add_candidate(state, phrases[i].hiragana);
            os_desktop_ime_add_candidate(state, phrases[i].katakana);
            return;
        }
    }
    int incomplete = 0;
    char hiragana[OS_DESKTOP_IME_TEXT_MAX];
    os_desktop_ime_romaji_convert(state->body, hiragana, sizeof(hiragana),
                                  &incomplete);
    os_desktop_ime_copy(state->preedit, sizeof(state->preedit), hiragana);
    if (!hiragana[0] || incomplete) return;
    os_desktop_ime_add_candidate(state, hiragana);
    char katakana[OS_DESKTOP_IME_TEXT_MAX];
    os_desktop_ime_hiragana_to_katakana(hiragana, katakana, sizeof(katakana));
    os_desktop_ime_add_candidate(state, katakana);
}

/* -------------------------------------------------------------- hangul data */

static const char *const g_os_desktop_hangul_cho[19] = {
    "ㄱ", "ㄲ", "ㄴ", "ㄷ", "ㄸ", "ㄹ", "ㅁ", "ㅂ", "ㅃ", "ㅅ",
    "ㅆ", "ㅇ", "ㅈ", "ㅉ", "ㅊ", "ㅋ", "ㅌ", "ㅍ", "ㅎ",
};
static const char *const g_os_desktop_hangul_jung[21] = {
    "ㅏ", "ㅐ", "ㅑ", "ㅒ", "ㅓ", "ㅔ", "ㅕ", "ㅖ", "ㅗ", "ㅘ", "ㅙ",
    "ㅚ", "ㅛ", "ㅜ", "ㅝ", "ㅞ", "ㅟ", "ㅠ", "ㅡ", "ㅢ", "ㅣ",
};
static const char *const g_os_desktop_hangul_jong[28] = {
    "", "ㄱ", "ㄲ", "ㄳ", "ㄴ", "ㄵ", "ㄶ", "ㄷ", "ㄹ", "ㄺ", "ㄻ",
    "ㄼ", "ㄽ", "ㄾ", "ㄿ", "ㅀ", "ㅁ", "ㅂ", "ㅄ", "ㅅ", "ㅆ", "ㅇ",
    "ㅈ", "ㅊ", "ㅋ", "ㅌ", "ㅍ", "ㅎ",
};

/* Dubeolsik key mapping.  Upper-case entries are the Shift layer. */
typedef struct {
    char key;
    const char *jamo;
} os_desktop_hangul_key_t;

static const os_desktop_hangul_key_t g_os_desktop_hangul_keys[] = {
    {'q', "ㅂ"}, {'w', "ㅈ"}, {'e', "ㄷ"}, {'r', "ㄱ"}, {'t', "ㅅ"},
    {'y', "ㅛ"}, {'u', "ㅕ"}, {'i', "ㅑ"}, {'o', "ㅐ"}, {'p', "ㅔ"},
    {'a', "ㅁ"}, {'s', "ㄴ"}, {'d', "ㅇ"}, {'f', "ㄹ"}, {'g', "ㅎ"},
    {'h', "ㅗ"}, {'j', "ㅓ"}, {'k', "ㅏ"}, {'l', "ㅣ"},
    {'z', "ㅋ"}, {'x', "ㅌ"}, {'c', "ㅊ"}, {'v', "ㅍ"}, {'b', "ㅠ"},
    {'n', "ㅜ"}, {'m', "ㅡ"},
    {'Q', "ㅃ"}, {'W', "ㅉ"}, {'E', "ㄸ"}, {'R', "ㄲ"}, {'T', "ㅆ"},
    {'O', "ㅒ"}, {'P', "ㅖ"},
};

static inline const char *os_desktop_ime_hangul_jamo(char key) {
    for (size_t i = 0;
         i < sizeof(g_os_desktop_hangul_keys) /
             sizeof(g_os_desktop_hangul_keys[0]); ++i)
        if (g_os_desktop_hangul_keys[i].key == key)
            return g_os_desktop_hangul_keys[i].jamo;
    return NULL;
}

static inline int os_desktop_ime_hangul_index(const char *const *table,
                                              size_t count,
                                              const char *jamo) {
    for (size_t i = 0; i < count; ++i)
        if (strcmp(table[i], jamo) == 0) return (int)i;
    return -1;
}

static inline int os_desktop_ime_hangul_cho_index(const char *jamo) {
    return os_desktop_ime_hangul_index(
        g_os_desktop_hangul_cho,
        sizeof(g_os_desktop_hangul_cho) / sizeof(g_os_desktop_hangul_cho[0]),
        jamo);
}

static inline int os_desktop_ime_hangul_jung_index(const char *jamo) {
    return os_desktop_ime_hangul_index(
        g_os_desktop_hangul_jung,
        sizeof(g_os_desktop_hangul_jung) / sizeof(g_os_desktop_hangul_jung[0]),
        jamo);
}

static inline int os_desktop_ime_hangul_jong_index(const char *jamo) {
    return os_desktop_ime_hangul_index(
        g_os_desktop_hangul_jong,
        sizeof(g_os_desktop_hangul_jong) / sizeof(g_os_desktop_hangul_jong[0]),
        jamo);
}

static inline int os_desktop_ime_hangul_combine_final(int first, int second) {
    static const int pairs[][3] = {
        {1, 19, 3}, {4, 22, 5}, {4, 27, 6}, {8, 1, 9}, {8, 16, 10},
        {8, 17, 11}, {8, 19, 12}, {8, 25, 13}, {8, 26, 14}, {8, 27, 15},
        {17, 19, 18},
    };
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i)
        if (pairs[i][0] == first && pairs[i][1] == second)
            return pairs[i][2];
    return 0;
}

static inline int os_desktop_ime_hangul_combine_vowel(int first, int second) {
    static const int pairs[][3] = {
        {8, 0, 9}, {8, 1, 10}, {8, 20, 11}, {13, 4, 14}, {13, 5, 15},
        {13, 20, 16}, {18, 20, 19},
    };
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i)
        if (pairs[i][0] == first && pairs[i][1] == second)
            return pairs[i][2];
    return -1;
}

/* What remains as a final when a compound final is split before a vowel. */
static inline int os_desktop_ime_hangul_split_final(int final,
                                                    int *next_cho) {
    static const int splits[][3] = {
        {3, 1, 9}, {5, 4, 12}, {6, 4, 18}, {9, 8, 0}, {10, 8, 6},
        {11, 8, 7}, {12, 8, 9}, {13, 8, 16}, {14, 8, 17}, {15, 8, 18},
        {18, 17, 9},
    };
    for (size_t i = 0; i < sizeof(splits) / sizeof(splits[0]); ++i) {
        if (splits[i][0] == final) {
            if (next_cho) *next_cho = splits[i][2];
            return splits[i][1];
        }
    }
    if (next_cho) *next_cho = 0;
    return 0;
}

static inline int os_desktop_ime_hangul_final_to_cho(int final) {
    static const int map[28] = {
        -1, 0, 1, -1, 2, -1, -1, 3, 5, -1, -1, -1, -1, -1, -1, -1,
        6, 7, -1, 9, 10, 11, 12, 14, 15, 16, 17, 18,
    };
    return final >= 0 && final < 28 ? map[final] : -1;
}

static inline void os_desktop_ime_hangul_flush(int *ini, int *med, int *fin,
                                               char *output, size_t capacity) {
    if (*ini < 0) return;
    if (*med < 0) {
        os_desktop_ime_append(output, capacity, g_os_desktop_hangul_cho[*ini]);
    } else {
        uint32_t syllable = 0xAC00U +
            (uint32_t)((*ini * 21) + *med) * 28U + (uint32_t)*fin;
        os_desktop_ime_append_cp(output, capacity, syllable);
    }
    *ini = -1; *med = -1; *fin = 0;
}

static inline void os_desktop_ime_hangul_compose(const char *body,
                                                 char *output,
                                                 size_t capacity) {
    if (!output || !capacity) return;
    output[0] = '\0';
    int ini = -1, med = -1, fin = 0;
    for (size_t i = 0; body[i]; ++i) {
        const char *jamo = os_desktop_ime_hangul_jamo(body[i]);
        if (!jamo) {
            os_desktop_ime_hangul_flush(&ini, &med, &fin, output, capacity);
            if ((unsigned char)body[i] >= 32U)
                os_desktop_ime_append_cp(output, capacity,
                                         (unsigned char)body[i]);
            continue;
        }
        int cho = os_desktop_ime_hangul_cho_index(jamo);
        int jung = os_desktop_ime_hangul_jung_index(jamo);
        int jong = os_desktop_ime_hangul_jong_index(jamo);
        if (jung >= 0) {
            if (ini < 0) {
                ini = 11; /* ㅇ */
                med = jung;
                fin = 0;
            } else if (med < 0) {
                med = jung;
                fin = 0;
            } else if (fin == 0) {
                int combined = os_desktop_ime_hangul_combine_vowel(med, jung);
                if (combined >= 0) {
                    med = combined;
                } else {
                    os_desktop_ime_hangul_flush(&ini, &med, &fin, output,
                                                capacity);
                    ini = 11;
                    med = jung;
                    fin = 0;
                }
            } else {
                /* A vowel after a final moves that consonant into the next
                 * syllable.  A compound final keeps its first component and
                 * moves the second one. */
                int next_cho = os_desktop_ime_hangul_final_to_cho(fin);
                if (next_cho >= 0) {
                    fin = 0;
                } else {
                    int moved_cho = 0;
                    int kept_final =
                        os_desktop_ime_hangul_split_final(fin, &moved_cho);
                    fin = kept_final;
                    next_cho = moved_cho;
                }
                os_desktop_ime_hangul_flush(&ini, &med, &fin, output,
                                            capacity);
                ini = next_cho;
                med = jung;
                fin = 0;
            }
        } else {
            /* Consonant. */
            if (ini < 0) {
                ini = cho;
                med = -1;
                fin = 0;
            } else if (med < 0) {
                os_desktop_ime_hangul_flush(&ini, &med, &fin, output, capacity);
                ini = cho;
                med = -1;
                fin = 0;
            } else if (fin == 0) {
                if (jong > 0) {
                    fin = jong;
                } else {
                    os_desktop_ime_hangul_flush(&ini, &med, &fin, output,
                                                capacity);
                    ini = cho;
                    med = -1;
                    fin = 0;
                }
            } else {
                int combined = os_desktop_ime_hangul_combine_final(fin, jong);
                if (combined > 0) {
                    fin = combined;
                } else {
                    os_desktop_ime_hangul_flush(&ini, &med, &fin, output,
                                                capacity);
                    ini = cho;
                    med = -1;
                    fin = 0;
                }
            }
        }
    }
    os_desktop_ime_hangul_flush(&ini, &med, &fin, output, capacity);
}

static inline void os_desktop_ime_hangul_inline_refresh(os_desktop_ime_state_t *state) {
    os_desktop_ime_clear_candidates(state);
    os_desktop_ime_hangul_compose(state->body, state->preedit,
                                  sizeof(state->preedit));
}

/* --------------------------------------------------------------- telex data */

static const uint32_t g_os_desktop_viet_plain_lower[12] = {
    'a', 0x0103U, 0x00E2U, 'e', 0x00EAU, 'i', 'o', 0x00F4U, 0x01A1U,
    'u', 0x01B0U, 'y',
};
static const uint32_t g_os_desktop_viet_plain_upper[12] = {
    'A', 0x0102U, 0x00C2U, 'E', 0x00CAU, 'I', 'O', 0x00D4U, 0x01A0U,
    'U', 0x01AFU, 'Y',
};
static const uint32_t g_os_desktop_viet_lower[12][5] = {
    {0x00E1U, 0x00E0U, 0x1EA3U, 0x00E3U, 0x1EA1U},
    {0x1EAFU, 0x1EB1U, 0x1EB3U, 0x1EB5U, 0x1EB7U},
    {0x1EA5U, 0x1EA7U, 0x1EA9U, 0x1EABU, 0x1EADU},
    {0x00E9U, 0x00E8U, 0x1EBBU, 0x1EBDU, 0x1EB9U},
    {0x1EBFU, 0x1EC1U, 0x1EC3U, 0x1EC5U, 0x1EC7U},
    {0x00EDU, 0x00ECU, 0x1EC9U, 0x0129U, 0x1ECBU},
    {0x00F3U, 0x00F2U, 0x1ECFU, 0x00F5U, 0x1ECDU},
    {0x1ED1U, 0x1ED3U, 0x1ED5U, 0x1ED7U, 0x1ED9U},
    {0x1EDBU, 0x1EDDU, 0x1EDFU, 0x1EE1U, 0x1EE3U},
    {0x00FAU, 0x00F9U, 0x1EE7U, 0x0169U, 0x1EE5U},
    {0x1EE9U, 0x1EEBU, 0x1EEDU, 0x1EEFU, 0x1EF1U},
    {0x00FDU, 0x1EF3U, 0x1EF7U, 0x1EF9U, 0x1EF5U},
};
static const uint32_t g_os_desktop_viet_upper[12][5] = {
    {0x00C1U, 0x00C0U, 0x1EA2U, 0x00C3U, 0x1EA0U},
    {0x1EAEU, 0x1EB0U, 0x1EB2U, 0x1EB4U, 0x1EB6U},
    {0x1EA4U, 0x1EA6U, 0x1EA8U, 0x1EAAU, 0x1EACU},
    {0x00C9U, 0x00C8U, 0x1EBAU, 0x1EBCU, 0x1EB8U},
    {0x1EBEU, 0x1EC0U, 0x1EC2U, 0x1EC4U, 0x1EC6U},
    {0x00CDU, 0x00CCU, 0x1EC8U, 0x0128U, 0x1ECAU},
    {0x00D3U, 0x00D2U, 0x1ECEU, 0x00D5U, 0x1ECCU},
    {0x1ED0U, 0x1ED2U, 0x1ED4U, 0x1ED6U, 0x1ED8U},
    {0x1EDAU, 0x1EDCU, 0x1EDEU, 0x1EE0U, 0x1EE2U},
    {0x00DAU, 0x00D9U, 0x1EE6U, 0x0168U, 0x1EE4U},
    {0x1EE8U, 0x1EEAU, 0x1EECU, 0x1EEEU, 0x1EF0U},
    {0x00DDU, 0x1EF2U, 0x1EF6U, 0x1EF8U, 0x1EF4U},
};

static inline int os_desktop_ime_viet_lookup(uint32_t cp, int *base,
                                             int *tone, int *upper) {
    for (int b = 0; b < 12; ++b) {
        if (cp == g_os_desktop_viet_plain_lower[b]) {
            if (base) *base = b;
            if (tone) *tone = -1;
            if (upper) *upper = 0;
            return 1;
        }
        if (cp == g_os_desktop_viet_plain_upper[b]) {
            if (base) *base = b;
            if (tone) *tone = -1;
            if (upper) *upper = 1;
            return 1;
        }
        for (int t = 0; t < 5; ++t) {
            if (cp == g_os_desktop_viet_lower[b][t]) {
                if (base) *base = b;
                if (tone) *tone = t;
                if (upper) *upper = 0;
                return 1;
            }
            if (cp == g_os_desktop_viet_upper[b][t]) {
                if (base) *base = b;
                if (tone) *tone = t;
                if (upper) *upper = 1;
                return 1;
            }
        }
    }
    return 0;
}

static inline uint32_t os_desktop_ime_viet_plain(int base, int upper) {
    if (base < 0 || base >= 12) return 0;
    return upper ? g_os_desktop_viet_plain_upper[base]
                 : g_os_desktop_viet_plain_lower[base];
}

static inline uint32_t os_desktop_ime_viet_toned(int base, int tone,
                                                  int upper) {
    if (base < 0 || base >= 12 || tone < 0 || tone >= 5) return 0;
    return upper ? g_os_desktop_viet_upper[base][tone]
                 : g_os_desktop_viet_lower[base][tone];
}

static inline int os_desktop_ime_viet_has_vowel(const uint32_t *text,
                                                 int length) {
    for (int i = 0; i < length; ++i)
        if (os_desktop_ime_viet_lookup(text[i], NULL, NULL, NULL)) return 1;
    return 0;
}

static inline void os_desktop_ime_viet_remove_tone(uint32_t *text, int length) {
    for (int i = 0; i < length; ++i) {
        int base = 0, tone = -1, upper = 0;
        if (os_desktop_ime_viet_lookup(text[i], &base, &tone, &upper) &&
            tone >= 0)
            text[i] = os_desktop_ime_viet_plain(base, upper);
    }
}

static inline int os_desktop_ime_viet_tone_target(const uint32_t *text,
                                                   int length) {
    int vowel_count = 0;
    int vowel_positions[8];
    for (int i = 0; i < length; ++i) {
        if (!os_desktop_ime_viet_lookup(text[i], NULL, NULL, NULL)) continue;
        if (vowel_count < 8) vowel_positions[vowel_count] = i;
        ++vowel_count;
    }
    if (!vowel_count) return -1;
    int final_consonant = 0;
    int last = length - 1;
    while (last >= 0 && (text[last] == ' ' || text[last] == '\t')) --last;
    if (last >= 0 && !os_desktop_ime_viet_lookup(text[last], NULL, NULL, NULL))
        final_consonant = 1;
    if (final_consonant) return vowel_positions[vowel_count < 8
        ? vowel_count - 1 : 7];
    if (vowel_count == 1) return vowel_positions[0];
    if (vowel_count == 2) {
        int first_base = 0, second_base = 0;
        os_desktop_ime_viet_lookup(text[vowel_positions[0]], &first_base,
                                   NULL, NULL);
        os_desktop_ime_viet_lookup(text[vowel_positions[1]], &second_base,
                                   NULL, NULL);
        /* oa, oe and uy carry the tone on the second vowel when open. */
        if ((first_base == 6 || first_base == 9) &&
            (second_base == 0 || second_base == 3 || second_base == 11))
            return vowel_positions[1];
        return vowel_positions[0];
    }
    /* For three-vowel nuclei the middle vowel is the usual carrier. */
    return vowel_positions[1];
}

static inline void os_desktop_ime_viet_apply_tone(uint32_t *text,
                                                   int length,
                                                   int tone) {
    int target = os_desktop_ime_viet_tone_target(text, length);
    if (target < 0) return;
    int base = 0, current = -1, upper = 0;
    os_desktop_ime_viet_lookup(text[target], &base, &current, &upper);
    if (tone < 0 || current == tone) {
        text[target] = os_desktop_ime_viet_plain(base, upper);
    } else {
        text[target] = os_desktop_ime_viet_toned(base, tone, upper);
    }
}

static inline uint32_t os_desktop_ime_viet_base_diacritic(uint32_t cp,
                                                          char key) {
    int base = 0, tone = -1, upper = 0;
    if (!os_desktop_ime_viet_lookup(cp, &base, &tone, &upper)) return 0;
    int new_base = -1;
    if (key == 'w') {
        if (base == 0) new_base = 1;      /* a -> ă */
        else if (base == 6) new_base = 8; /* o -> ơ */
        else if (base == 9) new_base = 10;/* u -> ư */
    } else if (key == 'a' && base == 0) new_base = 2; /* a -> â */
    else if (key == 'e' && base == 3) new_base = 4;   /* e -> ê */
    else if (key == 'o' && base == 6) new_base = 7;   /* o -> ô */
    if (new_base < 0) return 0;
    return tone >= 0 ? os_desktop_ime_viet_toned(new_base, tone, upper)
                     : os_desktop_ime_viet_plain(new_base, upper);
}

static inline void os_desktop_ime_telex_convert(const char *raw, char *output,
                                                size_t capacity) {
    if (!output || !capacity) return;
    output[0] = '\0';
    if (!raw) return;
    uint32_t text[OS_DESKTOP_IME_BODY_MAX];
    int length = 0;
    for (size_t i = 0; raw[i] && length < (int)OS_DESKTOP_IME_BODY_MAX; ++i) {
        unsigned char byte = (unsigned char)raw[i];
        char key = (char)os_desktop_ime_ascii_lower(byte);
        int upper = byte >= 'A' && byte <= 'Z';
        if (key == 'z' && os_desktop_ime_viet_has_vowel(text, length)) {
            os_desktop_ime_viet_remove_tone(text, length);
            continue;
        }
        if (strchr("sfrxj", key) &&
            os_desktop_ime_viet_has_vowel(text, length)) {
            static const char *const tones = "sfrxj";
            int tone = (int)(strchr(tones, key) - tones);
            os_desktop_ime_viet_apply_tone(text, length, tone);
            continue;
        }
        if (key == 'w') {
            uint32_t replacement = length ? os_desktop_ime_viet_base_diacritic(
                text[length - 1], 'w') : 0;
            if (replacement) {
                text[length - 1] = replacement;
            } else {
                text[length++] = upper ? 0x01AFU : 0x01B0U; /* Ư / ư */
            }
            continue;
        }
        if ((key == 'a' || key == 'e' || key == 'o') && length &&
            os_desktop_ime_viet_base_diacritic(text[length - 1], key)) {
            text[length - 1] =
                os_desktop_ime_viet_base_diacritic(text[length - 1], key);
            continue;
        }
        if (key == 'd' && length) {
            uint32_t previous = text[length - 1];
            if (previous == 'd' || previous == 'D') {
                text[length - 1] = previous == 'D' ? 0x0110U : 0x0111U;
                continue;
            }
        }
        text[length++] = upper ? (uint32_t)os_desktop_ime_ascii_upper(byte)
                               : (uint32_t)byte;
    }
    for (int i = 0; i < length; ++i)
        os_desktop_ime_append_cp(output, capacity, text[i]);
}

static inline void os_desktop_ime_telex_inline_refresh(os_desktop_ime_state_t *state) {
    os_desktop_ime_clear_candidates(state);
    os_desktop_ime_telex_convert(state->body, state->preedit,
                                 sizeof(state->preedit));
}

/* ------------------------------------------- dictionary/user candidates */

static inline void os_desktop_ime_add_dict_entry(
        os_desktop_ime_state_t *state, const os_ime_dictionary_t *dictionary,
        const os_ime_dictionary_entry_t *entry, uint32_t consumed,
        uint8_t flags) {
    if (!state || !dictionary || !entry) return;
    char text[OS_DESKTOP_IME_CANDIDATE_BYTES];
    if (entry->text_length >= sizeof(text)) return;
    memcpy(text, os_ime_dictionary_text(dictionary, entry), entry->text_length);
    text[entry->text_length] = '\0';
    os_desktop_ime_add_candidate_ex(state, text, consumed,
                                     (uint8_t)(flags | OS_DESKTOP_IME_CANDIDATE_BASE));
}

static inline void os_desktop_ime_add_dict_exact(
        os_desktop_ime_state_t *state, const os_ime_dictionary_t *dictionary,
        const char *key, size_t key_length, uint32_t consumed, uint8_t flags,
        uint32_t limit) {
    if (!state || !dictionary || !dictionary->loaded || !key || !key_length ||
        !limit)
        return;
    uint32_t count = 0;
    uint32_t index = os_ime_dictionary_find(dictionary, key, key_length, &count);
    for (uint32_t i = 0; i < count && i < limit; ++i)
        os_desktop_ime_add_dict_entry(state, dictionary,
                                      &dictionary->entries[index + i], consumed,
                                      flags);
}

static inline void os_desktop_ime_top_insert(
        const os_ime_dictionary_entry_t *top[], uint32_t *count, uint32_t limit,
        const os_ime_dictionary_entry_t *entry) {
    if (!top || !count || !limit || !entry) return;
    uint32_t position = 0;
    while (position < *count && top[position]->frequency >= entry->frequency)
        ++position;
    if (position >= limit) return;
    if (*count < limit) ++*count;
    for (uint32_t i = *count - 1U; i > position; --i)
        top[i] = top[i - 1U];
    top[position] = entry;
}

static inline void os_desktop_ime_add_dict_prefix(
        os_desktop_ime_state_t *state, const os_ime_dictionary_t *dictionary,
        const char *prefix, size_t prefix_length, uint32_t consumed,
        uint8_t flags, uint32_t limit) {
    if (!state || !dictionary || !dictionary->loaded || !prefix ||
        !prefix_length || !limit)
        return;
    if (limit > 16U) limit = 16U;
    const os_ime_dictionary_entry_t *top[16];
    uint32_t top_count = 0;
    uint32_t start = os_ime_dictionary_prefix_start(dictionary, prefix,
                                                     prefix_length);
    /* Keep the scan bounded; a prefix such as a single Korean syllable can
     * match thousands of words in an installed dictionary. */
    for (uint32_t i = start;
         i < dictionary->entry_count && i < start + 4096U; ++i) {
        const os_ime_dictionary_entry_t *entry = &dictionary->entries[i];
        if (!os_ime_dictionary_key_has_prefix(dictionary, entry, prefix,
                                               prefix_length))
            break;
        os_desktop_ime_top_insert(top, &top_count, limit, entry);
    }
    for (uint32_t i = 0; i < top_count; ++i)
        os_desktop_ime_add_dict_entry(state, dictionary, top[i], consumed,
                                      flags);
}

static inline void os_desktop_ime_add_user_matches(
        os_desktop_ime_state_t *state, uint8_t engine, const char *key,
        size_t key_length, int prefix, uint32_t consumed, uint8_t flags,
        uint32_t limit) {
    if (!state || !state->userdict || !state->userdict_enabled || !key ||
        !key_length || !limit)
        return;
    if (limit > 16U) limit = 16U;
    const os_ime_userdict_entry_t *matches[16];
    uint32_t count = 0;
    for (uint32_t i = 0; i < state->userdict->count; ++i) {
        const os_ime_userdict_entry_t *entry = &state->userdict->entries[i];
        if (entry->engine != engine) continue;
        if (prefix) {
            if (entry->key_length < key_length ||
                memcmp(entry->key, key, key_length) != 0)
                continue;
        } else {
            if (entry->key_length != key_length ||
                memcmp(entry->key, key, key_length) != 0)
                continue;
        }
        uint32_t position = 0;
        while (position < count &&
               matches[position]->frequency >= entry->frequency)
            ++position;
        if (position >= limit) continue;
        if (count < limit) ++count;
        for (uint32_t j = count - 1U; j > position; --j)
            matches[j] = matches[j - 1U];
        matches[position] = entry;
    }
    for (uint32_t i = 0; i < count; ++i)
        os_desktop_ime_add_candidate_ex(
            state, matches[i]->text, consumed,
            (uint8_t)(flags | OS_DESKTOP_IME_CANDIDATE_USER));
}

/* ------------------------------------------------------ beam DP (pinyin) */

#define OS_DESKTOP_IME_DP_BEAM 8U
#define OS_DESKTOP_IME_DP_ENTRIES_PER_KEY 4U
#define OS_DESKTOP_IME_DP_MAX_INPUT 192U
#define OS_DESKTOP_IME_DP_PENALTY 12.0f

typedef struct {
    float score;
    uint16_t words;
    char text[OS_DESKTOP_IME_CANDIDATE_BYTES];
} os_desktop_ime_dp_state_t;

typedef struct {
    uint32_t count;
    os_desktop_ime_dp_state_t states[OS_DESKTOP_IME_DP_BEAM];
} os_desktop_ime_dp_bucket_t;

static inline void os_desktop_ime_dp_bucket_add(
        os_desktop_ime_dp_bucket_t *bucket, float score, const char *text,
        uint16_t words) {
    if (!bucket || !text) return;
    for (uint32_t i = 0; i < bucket->count; ++i) {
        if (strcmp(bucket->states[i].text, text) == 0) {
            if (score > bucket->states[i].score) {
                bucket->states[i].score = score;
                bucket->states[i].words = words;
                /* Restore the descending-score invariant after an update. */
                for (uint32_t a = 1; a < bucket->count; ++a) {
                    os_desktop_ime_dp_state_t moved = bucket->states[a];
                    uint32_t j = a;
                    while (j > 0 &&
                           bucket->states[j - 1U].score < moved.score) {
                        bucket->states[j] = bucket->states[j - 1U];
                        --j;
                    }
                    bucket->states[j] = moved;
                }
            }
            return;
        }
    }
    uint32_t position = 0;
    while (position < bucket->count &&
           bucket->states[position].score >= score)
        ++position;
    if (bucket->count < OS_DESKTOP_IME_DP_BEAM) {
        bucket->count++;
    } else if (position >= OS_DESKTOP_IME_DP_BEAM) {
        return;
    }
    for (uint32_t i = bucket->count - 1U; i > position; --i)
        bucket->states[i] = bucket->states[i - 1U];
    bucket->states[position].score = score;
    bucket->states[position].words = words;
    os_desktop_ime_copy_utf8(bucket->states[position].text,
                             sizeof(bucket->states[position].text), text);
}

static inline uint32_t os_desktop_ime_dp_segment(
        const os_ime_dictionary_t *dictionary, const char *input,
        size_t input_length, int utf8, os_desktop_ime_dp_state_t *out,
        uint32_t max_out) {
    if (!dictionary || !dictionary->loaded || !input || !input_length ||
        input_length > OS_DESKTOP_IME_DP_MAX_INPUT || !out || !max_out)
        return 0;
    size_t bucket_count = input_length + 1U;
    os_desktop_ime_dp_bucket_t *buckets =
        (os_desktop_ime_dp_bucket_t *)calloc(bucket_count, sizeof(*buckets));
    if (!buckets) return 0;
    buckets[0].count = 1;
    buckets[0].states[0].score = 0.0f;
    buckets[0].states[0].words = 0;
    buckets[0].states[0].text[0] = '\0';
    for (size_t position = 0; position < input_length; ++position) {
        if (utf8 && position > 0 &&
            (((unsigned char)input[position] & 0xC0U) == 0x80U))
            continue;
        os_desktop_ime_dp_bucket_t *bucket = &buckets[position];
        if (!bucket->count) continue;
        for (uint32_t s = 0; s < bucket->count; ++s) {
            const os_desktop_ime_dp_state_t *state = &bucket->states[s];
            size_t end = position;
            while (end < input_length) {
                size_t step = utf8 ? os_desktop_ime_utf8_size(input + end) : 1U;
                if (!step || end + step > input_length) break;
                end += step;
                if (end - position > dictionary->max_key_length) break;
                uint32_t count = 0;
                uint32_t index = os_ime_dictionary_find(
                    dictionary, input + position, end - position, &count);
                if (!count) continue;
                for (uint32_t e = 0; e < count &&
                     e < OS_DESKTOP_IME_DP_ENTRIES_PER_KEY; ++e) {
                    const os_ime_dictionary_entry_t *entry =
                        &dictionary->entries[index + e];
                    size_t used = strlen(state->text);
                    if (used + entry->text_length >=
                        OS_DESKTOP_IME_CANDIDATE_BYTES)
                        continue;
                    char text[OS_DESKTOP_IME_CANDIDATE_BYTES];
                    memcpy(text, state->text, used);
                    memcpy(text + used,
                           os_ime_dictionary_text(dictionary, entry),
                           entry->text_length);
                    text[used + entry->text_length] = '\0';
                    float score = state->score +
                        logf((float)entry->frequency + 1.0f) -
                        OS_DESKTOP_IME_DP_PENALTY;
                    os_desktop_ime_dp_bucket_add(
                        &buckets[end], score, text,
                        (uint16_t)(state->words + 1U));
                }
            }
        }
    }
    os_desktop_ime_dp_bucket_t *final = &buckets[input_length];
    uint32_t result_count = final->count < max_out ? final->count : max_out;
    for (uint32_t i = 0; i < result_count; ++i)
        out[i] = final->states[i];
    free(buckets);
    return result_count;
}

static inline uint32_t os_desktop_ime_split_pinyin(
        const char *body, size_t *starts, size_t *lengths, uint32_t max_parts) {
    uint32_t count = 0;
    size_t length = strlen(body);
    size_t start = 0;
    for (size_t i = 0; i <= length; ++i) {
        if (i == length || body[i] == '\'') {
            if (i > start) {
                if (count >= max_parts) return count;
                starts[count] = start;
                lengths[count] = i - start;
                ++count;
            }
            start = i + 1U;
        }
    }
    return count;
}

static inline void os_desktop_ime_add_pinyin_dp_candidates(
        os_desktop_ime_state_t *state, const os_ime_dictionary_t *dictionary) {
    if (!state || !dictionary) return;
    size_t starts[32];
    size_t lengths[32];
    uint32_t parts = os_desktop_ime_split_pinyin(state->body, starts, lengths,
                                                 32U);
    if (!parts) return;
    os_desktop_ime_dp_bucket_t combined;
    memset(&combined, 0, sizeof(combined));
    os_desktop_ime_dp_bucket_add(&combined, 0.0f, "", 0);
    for (uint32_t part = 0; part < parts; ++part) {
        os_desktop_ime_dp_state_t results[OS_DESKTOP_IME_DP_BEAM];
        uint32_t result_count = os_desktop_ime_dp_segment(
            dictionary, state->body + starts[part], lengths[part], 0, results,
            parts == 1U ? OS_DESKTOP_IME_DP_BEAM : 4U);
        if (!result_count) return;
        os_desktop_ime_dp_bucket_t next;
        memset(&next, 0, sizeof(next));
        for (uint32_t c = 0; c < combined.count; ++c) {
            for (uint32_t r = 0; r < result_count; ++r) {
                size_t used = strlen(combined.states[c].text);
                size_t add = strlen(results[r].text);
                if (used + add >= OS_DESKTOP_IME_CANDIDATE_BYTES) continue;
                char text[OS_DESKTOP_IME_CANDIDATE_BYTES];
                memcpy(text, combined.states[c].text, used);
                memcpy(text + used, results[r].text, add);
                text[used + add] = '\0';
                os_desktop_ime_dp_bucket_add(
                    &next, combined.states[c].score + results[r].score, text,
                    (uint16_t)(combined.states[c].words + results[r].words));
            }
        }
        combined = next;
        if (!combined.count) return;
    }
    for (uint32_t i = 0; i < combined.count; ++i)
        os_desktop_ime_add_candidate_ex(
            state, combined.states[i].text, 0,
            OS_DESKTOP_IME_CANDIDATE_DP |
                OS_DESKTOP_IME_CANDIDATE_GENERATED);
}

/* ------------------------------------------- dictionary-backed refreshes */

static inline int os_desktop_ime_pinyin_prefix_candidates(
        os_desktop_ime_state_t *state, const os_ime_dictionary_t *dictionary) {
    if (!state || !dictionary || !state->body[0]) return 0;
    size_t body_length = strlen(state->body);
    if (body_length < 4U) return 0;
    size_t prefix_length = 0;
    size_t first_apostrophe = 0;
    while (first_apostrophe < body_length &&
           state->body[first_apostrophe] != '\'')
        ++first_apostrophe;
    if (first_apostrophe < body_length) {
        prefix_length = first_apostrophe;
    } else {
        for (size_t candidate = body_length - 1U; candidate >= 2U; --candidate) {
            uint32_t count = 0;
            (void)os_ime_dictionary_find(dictionary, state->body, candidate,
                                         &count);
            if (count) {
                prefix_length = candidate;
                break;
            }
            if (candidate == 2U) break;
        }
    }
    if (prefix_length < 2U || prefix_length >= body_length) return 0;
    os_desktop_ime_add_dict_exact(
        state, dictionary, state->body, prefix_length,
        (uint32_t)prefix_length,
        OS_DESKTOP_IME_CANDIDATE_PREFIX, 8U);
    os_desktop_ime_add_user_matches(
        state, OS_DESKTOP_IME_ENGINE_PINYIN, state->body, prefix_length, 0,
        (uint32_t)prefix_length,
        OS_DESKTOP_IME_CANDIDATE_PREFIX, 4U);
    return 1;
}

static inline void os_desktop_ime_pinyin_dictionary_refresh(
        os_desktop_ime_state_t *state) {
    if (!state || !state->dictionary) return;
    os_desktop_ime_clear_candidates(state);
    os_desktop_ime_copy(state->preedit, sizeof(state->preedit), state->body);
    if (!state->body[0]) return;
    if (state->userdict_enabled)
        os_desktop_ime_add_user_matches(
            state, OS_DESKTOP_IME_ENGINE_PINYIN, state->body,
            strlen(state->body), 0, 0, 0, 8U);
    os_desktop_ime_add_dict_exact(
        state, state->dictionary, state->body, strlen(state->body), 0, 0, 16U);
    os_desktop_ime_add_pinyin_dp_candidates(state, state->dictionary);
    (void)os_desktop_ime_pinyin_prefix_candidates(state, state->dictionary);
}

static inline void os_desktop_ime_zhuyin_dictionary_refresh(
        os_desktop_ime_state_t *state) {
    if (!state || !state->dictionary) return;
    os_desktop_ime_clear_candidates(state);
    os_desktop_ime_copy(state->preedit, sizeof(state->preedit), state->body);
    if (!state->body[0]) return;
    if (state->userdict_enabled)
        os_desktop_ime_add_user_matches(
            state, OS_DESKTOP_IME_ENGINE_ZHUYIN, state->body,
            strlen(state->body), 0, 0, 0, 8U);
    os_desktop_ime_add_dict_exact(
        state, state->dictionary, state->body, strlen(state->body), 0, 0, 16U);
    os_desktop_ime_dp_state_t results[OS_DESKTOP_IME_DP_BEAM];
    uint32_t result_count = os_desktop_ime_dp_segment(
        state->dictionary, state->body, strlen(state->body), 1, results,
        OS_DESKTOP_IME_DP_BEAM);
    for (uint32_t i = 0; i < result_count; ++i)
        os_desktop_ime_add_candidate_ex(
            state, results[i].text, 0,
            OS_DESKTOP_IME_CANDIDATE_DP |
                OS_DESKTOP_IME_CANDIDATE_GENERATED);
}

static inline void os_desktop_ime_japanese_dictionary_refresh(
        os_desktop_ime_state_t *state) {
    if (!state || !state->dictionary) return;
    os_desktop_ime_clear_candidates(state);
    int incomplete = 0;
    char hiragana[OS_DESKTOP_IME_TEXT_MAX];
    static const struct {
        const char *romaji;
        const char *hiragana;
    } phrases[] = {
        {"konnichiwa", "こんにちは"},
        {"konbanwa", "こんばんは"},
        {"ohayou", "おはよう"},
        {"arigatou", "ありがとう"},
        {"sayounara", "さようなら"},
        {"sumimasen", "すみません"},
    };
    const char *override_hiragana = NULL;
    for (size_t i = 0; i < sizeof(phrases) / sizeof(phrases[0]); ++i) {
        if (strcmp(state->body, phrases[i].romaji) == 0) {
            override_hiragana = phrases[i].hiragana;
            break;
        }
    }
    if (override_hiragana)
        os_desktop_ime_copy(hiragana, sizeof(hiragana), override_hiragana);
    else
        os_desktop_ime_romaji_convert(state->body, hiragana, sizeof(hiragana),
                                      &incomplete);
    os_desktop_ime_copy(state->preedit, sizeof(state->preedit), hiragana);
    if (!hiragana[0] || incomplete) return;
    if (state->userdict_enabled)
        os_desktop_ime_add_user_matches(
            state, OS_DESKTOP_IME_ENGINE_JAPANESE, hiragana, strlen(hiragana),
            0, 0, 0, 8U);
    os_desktop_ime_add_dict_exact(
        state, state->dictionary, hiragana, strlen(hiragana), 0, 0, 16U);
    os_desktop_ime_add_candidate_ex(state, hiragana, 0,
                                     OS_DESKTOP_IME_CANDIDATE_LITERAL);
    char katakana[OS_DESKTOP_IME_TEXT_MAX];
    os_desktop_ime_hiragana_to_katakana(hiragana, katakana, sizeof(katakana));
    os_desktop_ime_add_candidate_ex(state, katakana, 0,
                                     OS_DESKTOP_IME_CANDIDATE_LITERAL);
}

static inline void os_desktop_ime_hangul_dictionary_refresh(
        os_desktop_ime_state_t *state) {
    if (!state || !state->dictionary) return;
    os_desktop_ime_clear_candidates(state);
    os_desktop_ime_hangul_compose(state->body, state->preedit,
                                  sizeof(state->preedit));
    if (!state->preedit[0]) return;
    os_desktop_ime_add_candidate_ex(state, state->preedit, 0,
                                     OS_DESKTOP_IME_CANDIDATE_LITERAL);
    if (state->userdict_enabled)
        os_desktop_ime_add_user_matches(
            state, OS_DESKTOP_IME_ENGINE_HANGUL, state->preedit,
            strlen(state->preedit), 1, 0, 0, 8U);
    os_desktop_ime_add_dict_prefix(
        state, state->dictionary, state->preedit, strlen(state->preedit), 0, 0,
        16U);
}

static inline void os_desktop_ime_telex_dictionary_refresh(
        os_desktop_ime_state_t *state) {
    if (!state || !state->dictionary) return;
    os_desktop_ime_clear_candidates(state);
    os_desktop_ime_telex_convert(state->body, state->preedit,
                                  sizeof(state->preedit));
    if (!state->preedit[0]) return;
    os_desktop_ime_add_candidate_ex(state, state->preedit, 0,
                                     OS_DESKTOP_IME_CANDIDATE_LITERAL);
    if (state->userdict_enabled)
        os_desktop_ime_add_user_matches(
            state, OS_DESKTOP_IME_ENGINE_TELEX, state->preedit,
            strlen(state->preedit), 1, 0, 0, 8U);
    os_desktop_ime_add_dict_prefix(
        state, state->dictionary, state->preedit, strlen(state->preedit), 0, 0,
        16U);
}

static inline void os_desktop_ime_pinyin_refresh(os_desktop_ime_state_t *state) {
    if (state && state->dictionary && state->dictionary->loaded)
        os_desktop_ime_pinyin_dictionary_refresh(state);
    else
        os_desktop_ime_pinyin_inline_refresh(state);
}

static inline void os_desktop_ime_zhuyin_refresh(os_desktop_ime_state_t *state) {
    if (state && state->dictionary && state->dictionary->loaded)
        os_desktop_ime_zhuyin_dictionary_refresh(state);
    else
        os_desktop_ime_zhuyin_inline_refresh(state);
}

static inline void os_desktop_ime_japanese_refresh(os_desktop_ime_state_t *state) {
    if (state && state->dictionary && state->dictionary->loaded)
        os_desktop_ime_japanese_dictionary_refresh(state);
    else
        os_desktop_ime_japanese_inline_refresh(state);
}

static inline void os_desktop_ime_hangul_refresh(os_desktop_ime_state_t *state) {
    if (state && state->dictionary && state->dictionary->loaded)
        os_desktop_ime_hangul_dictionary_refresh(state);
    else
        os_desktop_ime_hangul_inline_refresh(state);
}

static inline void os_desktop_ime_telex_refresh(os_desktop_ime_state_t *state) {
    if (state && state->dictionary && state->dictionary->loaded)
        os_desktop_ime_telex_dictionary_refresh(state);
    else
        os_desktop_ime_telex_inline_refresh(state);
}

/* ------------------------------------------------------------- public API */

static inline void os_desktop_ime_refresh(os_desktop_ime_state_t *state) {
    if (!state) return;
    switch (state->engine) {
    case OS_DESKTOP_IME_ENGINE_PINYIN:
        os_desktop_ime_pinyin_refresh(state);
        break;
    case OS_DESKTOP_IME_ENGINE_ZHUYIN:
        os_desktop_ime_zhuyin_refresh(state);
        break;
    case OS_DESKTOP_IME_ENGINE_JAPANESE:
        os_desktop_ime_japanese_refresh(state);
        break;
    case OS_DESKTOP_IME_ENGINE_HANGUL:
        os_desktop_ime_hangul_refresh(state);
        break;
    case OS_DESKTOP_IME_ENGINE_TELEX:
        os_desktop_ime_telex_refresh(state);
        break;
    default:
        os_desktop_ime_clear_candidates(state);
        state->preedit[0] = '\0';
        break;
    }
}

/* Returns 1 when the key was consumed.  Space commits the first/selected
 * candidate when candidates exist; otherwise it commits the composition and
 * adds a separating space (except for Chinese/Japanese raw preedit, which is
 * committed without a space). */
static inline int os_desktop_ime_space(os_desktop_ime_state_t *state) {
    if (!state) return 0;
    if (state->candidate_count) {
        if (state->engine == OS_DESKTOP_IME_ENGINE_HANGUL ||
            state->engine == OS_DESKTOP_IME_ENGINE_TELEX)
            os_desktop_ime_commit_selected_suffix(state, " ");
        else
            os_desktop_ime_commit_selected(state);
        return 1;
    }
    if (!state->preedit[0] && !state->body[0]) {
        os_desktop_ime_set_commit(state, " ");
        return 1;
    }
    if (state->engine == OS_DESKTOP_IME_ENGINE_HANGUL ||
        state->engine == OS_DESKTOP_IME_ENGINE_TELEX) {
        char text[OS_DESKTOP_IME_TEXT_MAX];
        os_desktop_ime_copy(text, sizeof(text), state->preedit);
        os_desktop_ime_append(text, sizeof(text), " ");
        os_desktop_ime_set_commit(state, text);
    } else {
        os_desktop_ime_set_commit(state, state->preedit);
    }
    return 1;
}

static inline int os_desktop_ime_enter(os_desktop_ime_state_t *state) {
    if (!state) return 0;
    if (state->candidate_count) {
        os_desktop_ime_commit_selected(state);
        return 1;
    }
    if (state->preedit[0] || state->body[0]) {
        os_desktop_ime_set_commit(state,
            state->preedit[0] ? state->preedit : state->body);
        return 1;
    }
    return 0;
}

static inline int os_desktop_ime_backspace(os_desktop_ime_state_t *state) {
    if (!state || !state->body[0]) return 0;
    if (state->engine == OS_DESKTOP_IME_ENGINE_ZHUYIN) {
        size_t length = strlen(state->body);
        size_t start = length - 1U;
        while (start && (((unsigned char)state->body[start] & 0xC0U) == 0x80U))
            --start;
        state->body[start] = '\0';
    } else {
        size_t length = strlen(state->body);
        state->body[length - 1U] = '\0';
    }
    os_desktop_ime_refresh(state);
    return 1;
}

static inline int os_desktop_ime_escape(os_desktop_ime_state_t *state) {
    if (!state) return 0;
    if (!state->body[0] && !state->preedit[0] && !state->candidate_count)
        return 0;
    os_desktop_ime_clear_composition(state);
    return 1;
}

static inline uint32_t os_desktop_ime_map_punctuation(
        uint32_t codepoint, int punctuation, int fullwidth) {
    if (punctuation) {
        switch (codepoint) {
        case '!': return 0xFF01U;
        case ',': return 0xFF0CU;
        case '.': return 0x3002U;
        case ':': return 0xFF1AU;
        case ';': return 0xFF1BU;
        case '?': return 0xFF1FU;
        case '(': return 0xFF08U;
        case ')': return 0xFF09U;
        case '[': return 0x3010U;
        case ']': return 0x3011U;
        case '<': return 0x300AU;
        case '>': return 0x300BU;
        case '"': return 0x201CU;
        case '\'': return 0x2018U;
        case '`': return 0x2018U;
        case '~': return 0xFF5EU;
        case '-': return 0xFF0DU;
        default: break;
        }
    }
    if (fullwidth && codepoint >= 0x21U && codepoint <= 0x7EU)
        return codepoint + 0xFEE0U;
    return codepoint;
}

static inline int os_desktop_ime_select_digit(os_desktop_ime_state_t *state,
                                               uint32_t digit) {
    if (!state || !state->candidate_count || digit < 1U || digit > 9U)
        return 0;
    uint32_t page_size = state->page_size ? state->page_size : 7U;
    uint32_t page = state->selected / page_size;
    uint32_t index = page * page_size + digit - 1U;
    if (index < state->candidate_count) {
        state->selected = index;
        os_desktop_ime_commit_selected(state);
    }
    return 1;
}

static inline int os_desktop_ime_page(os_desktop_ime_state_t *state,
                                      int delta) {
    if (!state || !state->candidate_count) return 0;
    uint32_t page_size = state->page_size ? state->page_size : 7U;
    uint32_t pages = (state->candidate_count + page_size - 1U) / page_size;
    uint32_t page = state->selected / page_size;
    int next = (int)page + delta;
    if (next < 0) next = 0;
    if (next >= (int)pages) next = (int)pages - 1;
    state->selected = (uint32_t)next * page_size;
    return 1;
}

static inline int os_desktop_ime_move(os_desktop_ime_state_t *state,
                                      int delta) {
    if (!state || !state->candidate_count) return 0;
    int64_t next = (int64_t)state->selected + delta;
    if (next < 0) next = (int64_t)state->candidate_count - 1;
    if (next >= (int64_t)state->candidate_count) next = 0;
    state->selected = (uint32_t)next;
    return 1;
}

static inline void os_desktop_ime_toggle_english(
        os_desktop_ime_state_t *state) {
    if (!state) return;
    state->english_mode = state->english_mode ? 0U : 1U;
    if (state->english_mode) os_desktop_ime_clear_composition(state);
}

static inline int os_desktop_ime_toggle_fullwidth(
        os_desktop_ime_state_t *state) {
    if (!state) return 0;
    state->fullwidth_mode = state->fullwidth_mode ? 0U : 1U;
    return state->fullwidth_mode;
}

static inline int os_desktop_ime_char(os_desktop_ime_state_t *state,
                                      uint32_t codepoint) {
    if (!state || state->engine == OS_DESKTOP_IME_ENGINE_NONE) return 0;
    if (codepoint < 32U || codepoint > 126U) return 0;

    /* Zhuyin uses the digit row as Bopomofo symbols.  When a full dictionary
     * is active, plain digits must stay Bopomofo input; the service maps
     * Shift+digit to candidate selection for that engine.  The small inline
     * fallback keeps the historical plain-digit selection behavior. */
    if (codepoint >= '1' && codepoint <= '9' && state->candidate_count &&
        (state->engine != OS_DESKTOP_IME_ENGINE_ZHUYIN ||
         !(state->dictionary && state->dictionary->loaded))) {
        if (os_desktop_ime_select_digit(
                state, (uint32_t)(codepoint - '0')))
            return 1;
    }

    if (state->engine == OS_DESKTOP_IME_ENGINE_ZHUYIN) {
        codepoint = os_desktop_ime_ascii_lower(codepoint);
        const char *symbol = g_os_desktop_zhuyin_keys[(unsigned)codepoint];
        if (!symbol) return 0;
        if (!os_desktop_ime_append(state->body, sizeof(state->body), symbol))
            return 1;
        os_desktop_ime_zhuyin_refresh(state);
        return 1;
    }

    int is_letter = os_desktop_ime_is_ascii_letter(codepoint);
    if (state->engine == OS_DESKTOP_IME_ENGINE_PINYIN) {
        if (is_letter || codepoint == '\'') {
            if (!os_desktop_ime_append_cp(state->body, sizeof(state->body),
                     os_desktop_ime_ascii_lower(codepoint)))
                return 1;
            os_desktop_ime_pinyin_refresh(state);
            return 1;
        }
    } else if (state->engine == OS_DESKTOP_IME_ENGINE_JAPANESE) {
        if (is_letter || codepoint == '-' || codepoint == '\'') {
            if (!os_desktop_ime_append_cp(state->body, sizeof(state->body),
                     os_desktop_ime_ascii_lower(codepoint)))
                return 1;
            os_desktop_ime_japanese_refresh(state);
            return 1;
        }
    } else if (state->engine == OS_DESKTOP_IME_ENGINE_HANGUL) {
        if (is_letter) {
            if (!os_desktop_ime_append_cp(state->body, sizeof(state->body),
                                          codepoint))
                return 1;
            os_desktop_ime_hangul_refresh(state);
            return 1;
        }
    } else if (state->engine == OS_DESKTOP_IME_ENGINE_TELEX) {
        if (is_letter) {
            if (!os_desktop_ime_append_cp(state->body, sizeof(state->body),
                                          codepoint))
                return 1;
            os_desktop_ime_telex_refresh(state);
            return 1;
        }
    }
    uint32_t mapped = os_desktop_ime_map_punctuation(
        codepoint, state->punctuation_mode, state->fullwidth_mode);
    if (state->preedit[0]) {
        const char *base = state->preedit;
        if (state->candidate_count) {
            uint32_t index = state->selected;
            if (index >= state->candidate_count) index = 0;
            if (state->candidate_flags[index] &
                OS_DESKTOP_IME_CANDIDATE_PREFIX)
                index = 0;
            base = state->candidates[index];
            uint32_t consumed = state->candidate_consumed[index];
            uint32_t body_length = (uint32_t)strlen(state->body);
            if (consumed == 0 || consumed > body_length)
                consumed = body_length;
            if (consumed == body_length) {
                char key[OS_DESKTOP_IME_BODY_MAX];
                os_desktop_ime_learning_key(state, key, sizeof(key));
                os_desktop_ime_learn_candidate(
                    state, key, base, index, state->candidate_flags[index]);
            }
        }
        char text[OS_DESKTOP_IME_TEXT_MAX];
        os_desktop_ime_copy(text, sizeof(text), base);
        os_desktop_ime_append_cp(text, sizeof(text), mapped);
        os_desktop_ime_set_commit(state, text);
        return 1;
    }
    if (mapped != codepoint || state->punctuation_mode ||
        state->fullwidth_mode) {
        char text[8] = "";
        if (os_desktop_ime_append_cp(text, sizeof(text), mapped)) {
            os_desktop_ime_set_commit(state, text);
            return 1;
        }
    }
    return 0;
}

#endif
