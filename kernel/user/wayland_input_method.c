#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include <wayland-client-core.h>
#include <wayland-client-protocol.h>

#include "input-method-unstable-v2-client-header.h"
#include "wayland_compose.h"
#include "abi/desktop_input_language_config.h"
#include "abi/desktop_ime_preferences.h"
#include "abi/desktop_language.h"
#include "desktop_input_engine.h"
#include "desktop_ime_font.h"
#include "desktop_keyboard_input.h"

#define OS_WAYLAND_SOCKET "/os-wayland-0"
#define SURROUNDING_TEXT_CAPACITY 4096U
#define KEYMAP_CAPACITY 32768U
#define POPUP_WIDTH 720U
#define POPUP_HEIGHT 260U
#define POPUP_TEXT_CAPACITY 2048U
#define POPUP_BUFFER_COUNT 3U
#define IME_DATA_DIR "/data/system/ime"
#define IME_DATA_DIR_FALLBACK "/ext/system/ime"
#define IME_USERDICT_NAME "user-dictionary-v1"
#define IME_FONT_NAME "font.bin"

typedef struct input_method_state input_method_state_t;

typedef struct {
    input_method_state_t *owner;
    struct wl_buffer *proxy;
    uint32_t *pixels;
    size_t bytes;
    int busy;
} input_method_popup_buffer_t;

struct input_method_state {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct wl_seat *seat;
    struct zwp_input_method_manager_v2 *manager;
    struct zwp_input_method_v2 *input_method;
    struct zwp_input_method_keyboard_grab_v2 *keyboard_grab;
    struct wl_surface *popup_surface;
    struct zwp_input_popup_surface_v2 *popup_role;
    input_method_popup_buffer_t popup_buffers[POPUP_BUFFER_COUNT];
    char popup_text[POPUP_TEXT_CAPACITY];
    uint32_t done_serial;
    uint32_t modifiers_depressed;
    uint32_t modifiers_latched;
    uint32_t modifiers_locked;
    uint32_t content_hint;
    uint32_t content_purpose;
    int dvorak;
    int active;
    uint32_t language_layout;
    uint64_t language_generation;
    int language_config_loaded;
    os_desktop_ime_state_t ime;
    os_ime_dictionary_t dictionary;
    uint8_t dictionary_engine;
    os_ime_userdict_t userdict;
    int userdict_loaded;
    os_ime_font_t font;
    int font_loaded;
    uint32_t ime_preferences_generation;
    uint32_t ime_preferences_loaded;
    uint32_t userdict_clear_generation;
    uint8_t compose_stage;
    char compose_first;
    uint8_t dead_code;
    int surrounding_valid;
    uint32_t surrounding_length;
    uint32_t surrounding_cursor;
    uint32_t surrounding_anchor;
    uint32_t preceding_character_bytes;
    int popup_mapped;
    int popup_dirty;
};

static const uint8_t g_input_method_font_5x7[36][5] = {
    {0x7e,0x11,0x11,0x11,0x7e}, {0x7f,0x49,0x49,0x49,0x36},
    {0x3e,0x41,0x41,0x41,0x22}, {0x7f,0x41,0x41,0x22,0x1c},
    {0x7f,0x49,0x49,0x49,0x41}, {0x7f,0x09,0x09,0x09,0x01},
    {0x3e,0x41,0x49,0x49,0x7a}, {0x7f,0x08,0x08,0x08,0x7f},
    {0x00,0x41,0x7f,0x41,0x00}, {0x20,0x40,0x41,0x3f,0x01},
    {0x7f,0x08,0x14,0x22,0x41}, {0x7f,0x40,0x40,0x40,0x40},
    {0x7f,0x02,0x0c,0x02,0x7f}, {0x7f,0x04,0x08,0x10,0x7f},
    {0x3e,0x41,0x41,0x41,0x3e}, {0x7f,0x09,0x09,0x09,0x06},
    {0x3e,0x41,0x51,0x21,0x5e}, {0x7f,0x09,0x19,0x29,0x46},
    {0x46,0x49,0x49,0x49,0x31}, {0x01,0x01,0x7f,0x01,0x01},
    {0x3f,0x40,0x40,0x40,0x3f}, {0x1f,0x20,0x40,0x20,0x1f},
    {0x3f,0x40,0x38,0x40,0x3f}, {0x63,0x14,0x08,0x14,0x63},
    {0x07,0x08,0x70,0x08,0x07}, {0x61,0x51,0x49,0x45,0x43},
    {0x3e,0x51,0x49,0x45,0x3e}, {0x00,0x42,0x7f,0x40,0x00},
    {0x62,0x51,0x49,0x49,0x46}, {0x22,0x49,0x49,0x49,0x36},
    {0x18,0x14,0x12,0x7f,0x10}, {0x2f,0x49,0x49,0x49,0x31},
    {0x3e,0x49,0x49,0x49,0x32}, {0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36}, {0x26,0x49,0x49,0x49,0x3e},
};

static void input_method_popup_update(input_method_state_t *state);

static const uint8_t *input_method_popup_glyph(unsigned char character,
                                               uint8_t punctuation[5]) {
    if (character >= 'a' && character <= 'z')
        character -= (unsigned char)('a' - 'A');
    if (character >= 'A' && character <= 'Z')
        return g_input_method_font_5x7[character - 'A'];
    if (character >= '0' && character <= '9')
        return g_input_method_font_5x7[26U + character - '0'];
    if (character == '-') {
        for (uint32_t i = 0; i < 5U; ++i) punctuation[i] = 0x08;
        return punctuation;
    }
    if (character == '.') {
        punctuation[1] = punctuation[2] = 0x60;
        return punctuation;
    }
    if (character == ':') {
        punctuation[1] = punctuation[2] = 0x24;
        return punctuation;
    }
    if (character == '/') {
        punctuation[0] = 0x20; punctuation[1] = 0x10;
        punctuation[2] = 0x08; punctuation[3] = 0x04;
        punctuation[4] = 0x02;
        return punctuation;
    }
    if (character == '>') {
        punctuation[0] = 0x02; punctuation[1] = 0x04;
        punctuation[2] = 0x08; punctuation[3] = 0x04;
        punctuation[4] = 0x02;
        return punctuation;
    }
    if (character == '\'') {
        punctuation[2] = 0x04; punctuation[3] = 0x03;
        return punctuation;
    }
    return NULL;
}

static void input_method_popup_rectangle_event(
    void *data, struct zwp_input_popup_surface_v2 *popup,
    int32_t x, int32_t y, int32_t width, int32_t height) {
    (void)data;
    (void)popup;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
}

static const struct zwp_input_popup_surface_v2_listener
    g_input_method_popup_listener = {
        .text_input_rectangle = input_method_popup_rectangle_event,
    };

static void input_method_popup_buffer_release(void *data,
                                              struct wl_buffer *proxy) {
    input_method_popup_buffer_t *buffer = data;
    if (!buffer || buffer->proxy != proxy) return;
    buffer->busy = 0;
    if (buffer->owner && buffer->owner->popup_dirty &&
        buffer->owner->active && buffer->owner->popup_text[0])
        input_method_popup_update(buffer->owner);
}

static const struct wl_buffer_listener g_input_method_popup_buffer_listener = {
    .release = input_method_popup_buffer_release,
};

static int input_method_popup_buffer_create(input_method_state_t *state,
                                             input_method_popup_buffer_t *buffer) {
    if (!state || !state->shm || !buffer) return -1;
    if (buffer->proxy && buffer->pixels) return 0;
    const size_t bytes = (size_t)POPUP_WIDTH * POPUP_HEIGHT * sizeof(uint32_t);
    int fd = memfd_create("os-input-method-popup", MFD_CLOEXEC);
    if (fd < 0) return -1;
    if (ftruncate(fd, (off_t)bytes) != 0) {
        close(fd);
        return -1;
    }
    void *pixels = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (pixels == MAP_FAILED) {
        close(fd);
        return -1;
    }
    struct wl_shm_pool *pool = wl_shm_create_pool(
        state->shm, fd, (int32_t)bytes);
    close(fd);
    if (!pool) {
        munmap(pixels, bytes);
        return -1;
    }
    struct wl_buffer *proxy = wl_shm_pool_create_buffer(
        pool, 0, POPUP_WIDTH, POPUP_HEIGHT,
        (int32_t)(POPUP_WIDTH * sizeof(uint32_t)), WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
    if (!proxy || wl_buffer_add_listener(
            proxy, &g_input_method_popup_buffer_listener, buffer) != 0) {
        if (proxy) wl_buffer_destroy(proxy);
        munmap(pixels, bytes);
        return -1;
    }
    buffer->owner = state;
    buffer->proxy = proxy;
    buffer->pixels = pixels;
    buffer->bytes = bytes;
    return 0;
}

static void input_method_popup_draw(input_method_popup_buffer_t *buffer,
                                    const char *text,
                                    const os_ime_font_t *font) {
    if (!buffer || !buffer->pixels || !text) return;
    const uint32_t background = 0xff202938U;
    const uint32_t border = 0xff63758cU;
    const uint32_t foreground = 0xfff3f7fcU;
    for (uint32_t y = 0; y < POPUP_HEIGHT; ++y) {
        for (uint32_t x = 0; x < POPUP_WIDTH; ++x) {
            int edge = x < 1U || y < 1U || x + 1U >= POPUP_WIDTH ||
                       y + 1U >= POPUP_HEIGHT;
            buffer->pixels[(size_t)y * POPUP_WIDTH + x] =
                edge ? border : background;
        }
    }
    const uint32_t line_height = 20U;
    uint32_t x = 8U;
    uint32_t y = 10U;
    int line_full = 0;
    const unsigned char *cursor = (const unsigned char *)text;
    while (*cursor) {
        size_t step = os_desktop_ime_utf8_size((const char *)cursor);
        if (!step) break;
        uint32_t codepoint = os_desktop_ime_utf8_decode((const char *)cursor,
                                                         step);
        if (codepoint == '\n') {
            x = 8U;
            y += line_height;
            line_full = 0;
            if (y + 1U >= POPUP_HEIGHT) break;
            cursor += step;
            continue;
        }
        if (codepoint == '\r') {
            cursor += step;
            continue;
        }
        if (line_full) {
            cursor += step;
            continue;
        }
        if (codepoint == ' ') {
            x += 6U;
        } else if (codepoint < 0x80U) {
            uint8_t punctuation[5] = {0};
            const uint8_t *glyph = input_method_popup_glyph(
                (unsigned char)codepoint, punctuation);
            if (!glyph) {
                x += 6U;
            } else if (x + 6U >= POPUP_WIDTH - 1U) {
                line_full = 1;
            } else {
                for (uint32_t column = 0; column < 5U; ++column)
                    for (uint32_t row = 0; row < 7U; ++row)
                        if (glyph[column] & (1U << row))
                            buffer->pixels[(size_t)(y + row) * POPUP_WIDTH +
                                           x + column] = foreground;
                x += 6U;
            }
        } else {
            const os_ime_font_glyph_t *glyph =
                font && font->loaded ? os_ime_font_lookup(font, codepoint)
                                     : NULL;
            if (!glyph) {
                x += 8U;
            } else if (x + glyph->width + 1U >= POPUP_WIDTH - 1U) {
                line_full = 1;
            } else {
                for (uint32_t row = 0; row < 16U; ++row) {
                    if (glyph->width == 16U) {
                        uint16_t bits = (uint16_t)((uint16_t)glyph->bitmap[row * 2U]
                                          << 8) |
                                        glyph->bitmap[row * 2U + 1U];
                        for (uint32_t column = 0; column < 16U; ++column)
                            if (bits & (uint16_t)(0x8000U >> column))
                                buffer->pixels[(size_t)(y + row) * POPUP_WIDTH +
                                               x + column] = foreground;
                    } else {
                        uint8_t bits = glyph->bitmap[row * 2U + 1U];
                        for (uint32_t column = 0; column < 8U; ++column)
                            if (bits & (uint8_t)(0x80U >> column))
                                buffer->pixels[(size_t)(y + row) * POPUP_WIDTH +
                                               x + column] = foreground;
                    }
                }
                x += glyph->width + 1U;
            }
        }
        if (x + 8U >= POPUP_WIDTH - 1U) line_full = 1;
        cursor += step;
    }
}

static int input_method_popup_ensure(input_method_state_t *state) {
    if (!state || !state->active || !state->input_method ||
        !state->compositor || !state->shm)
        return -1;
    if (state->popup_surface && state->popup_role) return 0;
    state->popup_surface = wl_compositor_create_surface(state->compositor);
    if (!state->popup_surface) return -1;
    state->popup_role = zwp_input_method_v2_get_input_popup_surface(
        state->input_method, state->popup_surface);
    if (!state->popup_role ||
        zwp_input_popup_surface_v2_add_listener(
            state->popup_role, &g_input_method_popup_listener, state) != 0) {
        if (state->popup_role) {
            zwp_input_popup_surface_v2_destroy(state->popup_role);
            state->popup_role = NULL;
        }
        wl_surface_destroy(state->popup_surface);
        state->popup_surface = NULL;
        return -1;
    }
    return 0;
}

static void input_method_popup_update(input_method_state_t *state) {
    if (!state || !state->active || !state->popup_text[0] ||
        input_method_popup_ensure(state) != 0)
        return;
    input_method_popup_buffer_t *buffer = NULL;
    for (uint32_t i = 0; i < POPUP_BUFFER_COUNT; ++i) {
        if (!state->popup_buffers[i].busy) {
            buffer = &state->popup_buffers[i];
            break;
        }
    }
    if (!buffer) {
        state->popup_dirty = 1;
        return;
    }
    if (input_method_popup_buffer_create(state, buffer) != 0) {
        state->popup_dirty = 0;
        return;
    }
    input_method_popup_draw(buffer, state->popup_text,
                            state->font_loaded ? &state->font : NULL);
    buffer->busy = 1;
    state->popup_dirty = 0;
    wl_surface_attach(state->popup_surface, buffer->proxy, 0, 0);
    wl_surface_damage(state->popup_surface, 0, 0, POPUP_WIDTH, POPUP_HEIGHT);
    wl_surface_commit(state->popup_surface);
    state->popup_mapped = 1;
}

static void input_method_popup_show(input_method_state_t *state,
                                    const char *text) {
    if (!state || !text) return;
    size_t length = strnlen(text, sizeof(state->popup_text));
    if (length >= sizeof(state->popup_text))
        length = sizeof(state->popup_text) - 1U;
    memcpy(state->popup_text, text, length);
    state->popup_text[length] = '\0';
    state->popup_dirty = 1;
    input_method_popup_update(state);
}

static void input_method_popup_hide(input_method_state_t *state) {
    if (!state) return;
    state->popup_text[0] = '\0';
    state->popup_dirty = 0;
    if (state->popup_surface && state->popup_mapped) {
        wl_surface_attach(state->popup_surface, NULL, 0, 0);
        wl_surface_commit(state->popup_surface);
        state->popup_mapped = 0;
    }
}

static void input_method_popup_cleanup(input_method_state_t *state) {
    if (!state) return;
    if (state->popup_role) {
        zwp_input_popup_surface_v2_destroy(state->popup_role);
        state->popup_role = NULL;
    }
    if (state->popup_surface) {
        wl_surface_destroy(state->popup_surface);
        state->popup_surface = NULL;
    }
    for (uint32_t i = 0; i < POPUP_BUFFER_COUNT; ++i) {
        input_method_popup_buffer_t *buffer = &state->popup_buffers[i];
        if (buffer->proxy) wl_buffer_destroy(buffer->proxy);
        if (buffer->pixels) munmap(buffer->pixels, buffer->bytes);
        memset(buffer, 0, sizeof(*buffer));
    }
}

static void input_method_send_commit(input_method_state_t *state,
                                     const char *text) {
    if (!state || !state->active || !state->input_method) return;
    input_method_popup_hide(state);
    zwp_input_method_v2_set_preedit_string(state->input_method, "", 0, 0);
    zwp_input_method_v2_commit_string(state->input_method, text);
    zwp_input_method_v2_commit(state->input_method, state->done_serial);
}

static void input_method_send_delete(input_method_state_t *state,
                                     uint32_t before, uint32_t after) {
    if (!state || !state->active || !state->input_method ||
        (!before && !after))
        return;
    input_method_popup_hide(state);
    zwp_input_method_v2_delete_surrounding_text(state->input_method,
                                                 before, after);
    zwp_input_method_v2_set_preedit_string(state->input_method, "", 0, 0);
    zwp_input_method_v2_commit(state->input_method, state->done_serial);
}

static void input_method_send_preedit(input_method_state_t *state,
                                      const char *text,
                                      int32_t cursor_begin,
                                      int32_t cursor_end) {
    if (!state || !state->active || !state->input_method) return;
    zwp_input_method_v2_set_preedit_string(state->input_method, text,
                                            cursor_begin, cursor_end);
    zwp_input_method_v2_commit(state->input_method, state->done_serial);
    if (!text || !text[0]) {
        input_method_popup_hide(state);
    } else if (state->compose_stage == 1U) {
        input_method_popup_show(state, "COMPOSE");
    } else if (state->compose_stage == 2U) {
        char label[24] = "COMPOSE ";
        char character = state->compose_first;
        if (character >= 'a' && character <= 'z')
            character -= (char)('a' - 'A');
        label[8] = character;
        label[9] = '\0';
        input_method_popup_show(state, label);
    }
}

/* Load the small shared input-language record written by the compositor.  The
 * input-method service polls it so Settings and the quick-switch shortcut take
 * effect without restarting either process. */
static int input_method_language_config_read(
        os_desktop_input_language_config_t *config) {
    int fd = open(OS_DESKTOP_INPUT_LANGUAGE_CONFIG_PATH,
                  O_RDONLY | O_CLOEXEC);
    if (fd < 0 && errno == ENOENT)
        fd = open(OS_DESKTOP_INPUT_LANGUAGE_CONFIG_FALLBACK_PATH,
                  O_RDONLY | O_CLOEXEC);
    if (fd < 0) return errno == ENOENT ? 0 : -1;
    struct stat info;
    int status = 0;
    if (fstat(fd, &info) == 0 && info.st_size == (off_t)sizeof(*config)) {
        ssize_t count = read(fd, config, sizeof(*config));
        if (count == (ssize_t)sizeof(*config) &&
            os_desktop_input_language_config_valid(config))
            status = 1;
    }
    (void)close(fd);
    return status;
}

static const char *input_method_ime_dictionary_name(uint8_t engine) {
    switch (engine) {
    case OS_DESKTOP_IME_ENGINE_PINYIN: return "pinyin.dict";
    case OS_DESKTOP_IME_ENGINE_ZHUYIN: return "zhuyin.dict";
    case OS_DESKTOP_IME_ENGINE_JAPANESE: return "japanese.dict";
    case OS_DESKTOP_IME_ENGINE_HANGUL: return "korean.dict";
    case OS_DESKTOP_IME_ENGINE_TELEX: return "vietnamese.dict";
    default: return NULL;
    }
}

static void input_method_ime_data_path(const char *name, int fallback,
                                       char *path, size_t capacity) {
    snprintf(path, capacity, "%s/%s", fallback ? IME_DATA_DIR_FALLBACK
                                               : IME_DATA_DIR, name);
}

static void input_method_ime_load_dictionary(input_method_state_t *state) {
    if (!state) return;
    uint8_t engine = state->ime.engine;
    if (state->dictionary_engine == engine &&
        ((engine == OS_DESKTOP_IME_ENGINE_NONE && state->ime.dictionary == NULL) ||
         (state->dictionary.loaded && state->ime.dictionary == &state->dictionary)))
        return;
    if (state->ime.dictionary == &state->dictionary ||
        state->dictionary.loaded)
        os_ime_dictionary_unload(&state->dictionary);
    state->ime.dictionary = NULL;
    state->dictionary_engine = engine;
    const char *name = input_method_ime_dictionary_name(engine);
    if (!name) return;
    char path[256];
    input_method_ime_data_path(name, 0, path, sizeof(path));
    if (os_ime_dictionary_load(&state->dictionary, path) != 0) {
        input_method_ime_data_path(name, 1, path, sizeof(path));
        if (os_ime_dictionary_load(&state->dictionary, path) != 0) {
            printf("Input method dictionary missing: engine=%u name=%s\n",
                   (unsigned)engine, name);
            fflush(stdout);
            return;
        }
    }
    state->ime.dictionary = &state->dictionary;
    printf("Input method dictionary loaded: engine=%u entries=%u bytes=%u path=%s\n",
           (unsigned)engine, state->dictionary.entry_count,
           (unsigned)(OS_IME_DICTIONARY_HEADER_BYTES +
                      state->dictionary.entry_count * OS_IME_DICTIONARY_ENTRY_BYTES +
                      state->dictionary.string_pool_size),
           state->dictionary.path);
    fflush(stdout);
}

static void input_method_ime_load_userdict(input_method_state_t *state) {
    if (!state) return;
    char path[256];
    input_method_ime_data_path(IME_USERDICT_NAME, 0, path, sizeof(path));
    if (os_ime_userdict_load_file(&state->userdict, path) != 0) {
        input_method_ime_data_path(IME_USERDICT_NAME, 1, path, sizeof(path));
        if (os_ime_userdict_load_file(&state->userdict, path) != 0) {
            os_ime_userdict_init(&state->userdict);
            printf("Input method user dictionary empty\n");
            fflush(stdout);
            state->userdict_loaded = 1;
            return;
        }
    }
    state->userdict_loaded = 1;
    printf("Input method user dictionary loaded: entries=%u path=%s\n",
           state->userdict.count, path);
    fflush(stdout);
}

static void input_method_ime_save_userdict(input_method_state_t *state) {
    if (!state || !state->userdict.dirty) return;
    char path[256];
    input_method_ime_data_path(IME_USERDICT_NAME, 0, path, sizeof(path));
    if (os_ime_userdict_save_file(&state->userdict, path) != 0) {
        input_method_ime_data_path(IME_USERDICT_NAME, 1, path, sizeof(path));
        if (os_ime_userdict_save_file(&state->userdict, path) != 0) {
            puts("Input method user dictionary save failed");
            fflush(stdout);
            return;
        }
    }
    int sync_fd = open(path, O_RDONLY | O_CLOEXEC);
    if (sync_fd >= 0) {
        (void)fsync(sync_fd);
        (void)close(sync_fd);
    }
    printf("Input method user dictionary saved: entries=%u\n",
           state->userdict.count);
    fflush(stdout);
}

static void input_method_ime_load_font(input_method_state_t *state) {
    if (!state) return;
    char path[256];
    input_method_ime_data_path(IME_FONT_NAME, 0, path, sizeof(path));
    if (os_ime_font_load(&state->font, path) != 0) {
        input_method_ime_data_path(IME_FONT_NAME, 1, path, sizeof(path));
        if (os_ime_font_load(&state->font, path) != 0) {
            state->font_loaded = 0;
            puts("Input method popup font missing");
            fflush(stdout);
            return;
        }
    }
    state->font_loaded = 1;
    printf("Input method popup font loaded: glyphs=%u path=%s\n",
           state->font.count, state->font.path);
    fflush(stdout);
}

static void input_method_ime_apply_preferences(
        input_method_state_t *state, uint32_t page_size, uint32_t flags) {
    if (!state) return;
    os_desktop_ime_set_preferences(
        &state->ime, page_size,
        (flags & OS_DESKTOP_IME_PREF_FULLWIDTH) != 0,
        (flags & OS_DESKTOP_IME_PREF_PUNCTUATION) != 0,
        (flags & OS_DESKTOP_IME_PREF_SHOW_CANDIDATES) != 0,
        (flags & OS_DESKTOP_IME_PREF_USER_DICTIONARY) != 0);
}

static void input_method_ime_load_preferences_file(input_method_state_t *state) {
    if (!state) return;
    os_desktop_ime_preferences_t preferences;
    int status = -1;
    int fd = open(OS_DESKTOP_IME_PREFERENCES_PATH,
                  O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        fd = open(OS_DESKTOP_IME_PREFERENCES_FALLBACK_PATH,
                  O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        struct stat info;
        if (fstat(fd, &info) == 0 && info.st_size == (off_t)sizeof(preferences) &&
            read(fd, &preferences, sizeof(preferences)) ==
                (ssize_t)sizeof(preferences) &&
            os_desktop_ime_preferences_valid(&preferences))
            status = 0;
        (void)close(fd);
    }
    if (status == 0) {
        input_method_ime_apply_preferences(state, preferences.page_size,
                                           preferences.flags);
        state->ime_preferences_generation = preferences.generation;
        state->ime_preferences_loaded = 1;
        state->userdict_clear_generation =
            preferences.userdict_clear_generation;
        printf("Input method preferences restored: generation=%llu page=%u flags=%u\n",
               (unsigned long long)preferences.generation,
               preferences.page_size, preferences.flags);
        fflush(stdout);
    }
}

static void input_method_ime_initialize_data(input_method_state_t *state) {
    if (!state) return;
    os_desktop_ime_init(&state->ime, OS_DESKTOP_IME_ENGINE_NONE);
    os_ime_userdict_init(&state->userdict);
    state->userdict_loaded = 0;
    state->dictionary_engine = 0xFFU;
    input_method_ime_load_userdict(state);
    input_method_ime_load_font(state);
    input_method_ime_load_preferences_file(state);
    state->ime.userdict = &state->userdict;
    input_method_ime_load_dictionary(state);
}

static void input_method_language_apply(input_method_state_t *state,
                                        uint32_t locale_id, uint32_t layout,
                                        uint8_t engine, uint64_t generation) {
    if (!state || layout >= OS_DESKTOP_KEYBOARD_LAYOUT_COUNT) return;
    state->language_layout = layout;
    state->language_generation = generation;
    state->dead_code = 0;
    os_desktop_ime_set_engine(&state->ime, engine);
    input_method_ime_load_dictionary(state);
    state->ime.userdict = &state->userdict;
    state->language_config_loaded = 1;
    if (state->active) input_method_send_preedit(state, "", 0, 0);
    const char *locale = locale_id < OS_DESKTOP_LANGUAGE_COUNT
        ? g_os_desktop_languages[locale_id].locale
        : "dvorak";
    printf("Input method language applied: %s layout=%u engine=%u\n",
           locale, layout, (unsigned)engine);
    fflush(stdout);
}

static void input_method_language_apply_marker(input_method_state_t *state,
                                               uint64_t generation,
                                               uint32_t locale, uint32_t layout,
                                               uint32_t engine) {
    if (!state || layout >= OS_DESKTOP_KEYBOARD_LAYOUT_COUNT ||
        engine >= OS_DESKTOP_IME_ENGINE_COUNT)
        return;
    if (generation < state->language_generation) return;
    if (generation == state->language_generation &&
        state->language_config_loaded &&
        state->language_layout == layout &&
        state->ime.engine == (uint8_t)engine)
        return;
    input_method_language_apply(state, locale, layout, (uint8_t)engine,
                                generation);
}

static void input_method_language_marker(input_method_state_t *state,
                                         const char *keymap) {
    if (!state || !keymap) return;
    const char *marker = strstr(keymap, "OS_INPUT_LANGUAGE");
    if (!marker) return;
    unsigned long long generation = 0;
    unsigned int locale = 0, layout = 0, engine = 0;
    if (sscanf(marker, "OS_INPUT_LANGUAGE generation=%llu locale=%u "
               "layout=%u engine=%u", &generation, &locale, &layout,
               &engine) == 4)
        input_method_language_apply_marker(state, generation, locale, layout,
                                           engine);
}

static void input_method_ime_preferences_marker(input_method_state_t *state,
                                                 const char *keymap) {
    if (!state || !keymap) return;
    const char *marker = strstr(keymap, "OS_IME_PREFERENCES");
    if (!marker) return;
    unsigned long long generation = 0;
    unsigned int page = 0, flags = 0, cleargen = 0;
    if (sscanf(marker, "OS_IME_PREFERENCES generation=%llu page=%u "
               "flags=%u cleargen=%u",
               &generation, &page, &flags, &cleargen) != 4)
        return;
    if (page < OS_DESKTOP_IME_PAGE_SIZE_MIN ||
        page > OS_DESKTOP_IME_PAGE_SIZE_MAX || (page & 1U) == 0U ||
        (flags & ~OS_DESKTOP_IME_PREF_ALL_MASK) != 0)
        return;
    if (!state->ime_preferences_loaded ||
        generation > state->ime_preferences_generation) {
        input_method_ime_apply_preferences(state, page, flags);
        state->ime_preferences_generation = generation;
        state->ime_preferences_loaded = 1;
        printf("Input method preferences applied: generation=%llu page=%u flags=%u\n",
               generation, page, flags);
        fflush(stdout);
    }
    if (cleargen > state->userdict_clear_generation) {
        os_ime_userdict_clear(&state->userdict, 0xFFU);
        state->userdict_clear_generation = cleargen;
        input_method_ime_save_userdict(state);
        printf("Input method user dictionary cleared: generation=%u\n",
               cleargen);
        fflush(stdout);
    }
}

static int input_method_language_poll(input_method_state_t *state) {
    if (!state) return 0;
    os_desktop_input_language_config_t config;
    int status = input_method_language_config_read(&config);
    if (status > 0) {
        if (!state->language_config_loaded ||
            config.generation > state->language_generation) {
            input_method_language_apply(state, config.locale_id, config.layout,
                                        (uint8_t)config.ime_engine,
                                        config.generation);
            return 1;
        }
        return 0;
    }
    if (!state->language_config_loaded) {
        input_method_language_apply(state, os_desktop_language_find("en-US"),
                                    OS_DESKTOP_KEYBOARD_LAYOUT_US,
                                    OS_DESKTOP_IME_ENGINE_NONE, 0);
        return 1;
    }
    return 0;
}

static void input_method_cancel_compose(input_method_state_t *state,
                                        int notify) {
    int pending = state && (state->compose_stage || state->dead_code);
    if (!state) return;
    state->compose_stage = 0;
    state->compose_first = '\0';
    state->dead_code = 0;
    if (pending && notify)
        input_method_send_preedit(state, "", 0, 0);
}

static int input_method_is_shifted(const input_method_state_t *state) {
    int shift = ((state->modifiers_depressed | state->modifiers_latched) & 1U)
        != 0;
    int caps = (state->modifiers_locked & 2U) != 0;
    return shift ^ caps;
}

static char input_method_ascii_key(const input_method_state_t *state,
                                   uint32_t key) {
    const int shifted = input_method_is_shifted(state);
    char base = 0;
    char shifted_value = 0;
    int letter = 0;
    if (key >= 2U && key <= 11U) {
        static const char digits[] = "1234567890";
        static const char symbols[] = "!@#$%^&*()";
        base = digits[key - 2U];
        shifted_value = symbols[key - 2U];
    } else if (key == 57U) {
        base = ' ';
    } else if (!state->dvorak) {
        switch (key) {
        case 12: base = '-'; shifted_value = '_'; break;
        case 13: base = '='; shifted_value = '+'; break;
        case 16: base = 'q'; letter = 1; break;
        case 17: base = 'w'; letter = 1; break;
        case 18: base = 'e'; letter = 1; break;
        case 19: base = 'r'; letter = 1; break;
        case 20: base = 't'; letter = 1; break;
        case 21: base = 'y'; letter = 1; break;
        case 22: base = 'u'; letter = 1; break;
        case 23: base = 'i'; letter = 1; break;
        case 24: base = 'o'; letter = 1; break;
        case 25: base = 'p'; letter = 1; break;
        case 26: base = '['; shifted_value = '{'; break;
        case 27: base = ']'; shifted_value = '}'; break;
        case 30: base = 'a'; letter = 1; break;
        case 31: base = 's'; letter = 1; break;
        case 32: base = 'd'; letter = 1; break;
        case 33: base = 'f'; letter = 1; break;
        case 34: base = 'g'; letter = 1; break;
        case 35: base = 'h'; letter = 1; break;
        case 36: base = 'j'; letter = 1; break;
        case 37: base = 'k'; letter = 1; break;
        case 38: base = 'l'; letter = 1; break;
        case 39: base = ';'; shifted_value = ':'; break;
        case 40: base = '\''; shifted_value = '"'; break;
        case 41: base = '`'; shifted_value = '~'; break;
        case 43: base = '\\'; shifted_value = '|'; break;
        case 44: base = 'z'; letter = 1; break;
        case 45: base = 'x'; letter = 1; break;
        case 46: base = 'c'; letter = 1; break;
        case 47: base = 'v'; letter = 1; break;
        case 48: base = 'b'; letter = 1; break;
        case 49: base = 'n'; letter = 1; break;
        case 50: base = 'm'; letter = 1; break;
        case 51: base = ','; shifted_value = '<'; break;
        case 52: base = '.'; shifted_value = '>'; break;
        case 53: base = '/'; shifted_value = '?'; break;
        default: break;
        }
    } else {
        switch (key) {
        case 12: base = '['; shifted_value = '{'; break;
        case 13: base = ']'; shifted_value = '}'; break;
        case 16: base = '\''; shifted_value = '"'; break;
        case 17: base = ','; shifted_value = '<'; break;
        case 18: base = '.'; shifted_value = '>'; break;
        case 19: base = 'p'; letter = 1; break;
        case 20: base = 'y'; letter = 1; break;
        case 21: base = 'f'; letter = 1; break;
        case 22: base = 'g'; letter = 1; break;
        case 23: base = 'c'; letter = 1; break;
        case 24: base = 'r'; letter = 1; break;
        case 25: base = 'l'; letter = 1; break;
        case 26: base = '/'; shifted_value = '?'; break;
        case 27: base = '='; shifted_value = '+'; break;
        case 30: base = 'a'; letter = 1; break;
        case 31: base = 'o'; letter = 1; break;
        case 32: base = 'e'; letter = 1; break;
        case 33: base = 'u'; letter = 1; break;
        case 34: base = 'i'; letter = 1; break;
        case 35: base = 'd'; letter = 1; break;
        case 36: base = 'h'; letter = 1; break;
        case 37: base = 't'; letter = 1; break;
        case 38: base = 'n'; letter = 1; break;
        case 39: base = 's'; letter = 1; break;
        case 40: base = '-'; shifted_value = '_'; break;
        case 41: base = '`'; shifted_value = '~'; break;
        case 43: base = '\\'; shifted_value = '|'; break;
        case 44: base = ';'; shifted_value = ':'; break;
        case 45: base = 'q'; letter = 1; break;
        case 46: base = 'j'; letter = 1; break;
        case 47: base = 'k'; letter = 1; break;
        case 48: base = 'x'; letter = 1; break;
        case 49: base = 'b'; letter = 1; break;
        case 50: base = 'm'; letter = 1; break;
        case 51: base = 'w'; letter = 1; break;
        case 52: base = 'v'; letter = 1; break;
        case 53: base = 'z'; letter = 1; break;
        default: break;
        }
    }
    if (letter) return shifted ? (char)(base - 'a' + 'A') : base;
    return shifted && shifted_value ? shifted_value : base;
}

static void input_method_backspace(input_method_state_t *state) {
    uint32_t before = 0;
    uint32_t after = 0;
    if (state->surrounding_valid &&
        state->surrounding_cursor <= state->surrounding_length &&
        state->surrounding_anchor <= state->surrounding_length) {
        if (state->surrounding_anchor < state->surrounding_cursor) {
            before = state->surrounding_cursor - state->surrounding_anchor;
        } else if (state->surrounding_anchor > state->surrounding_cursor) {
            after = state->surrounding_anchor - state->surrounding_cursor;
        } else if (state->surrounding_cursor) {
            before = state->preceding_character_bytes
                ? state->preceding_character_bytes : 1U;
        }
    } else {
        before = 1;
    }
    input_method_send_delete(state, before, after);
}

static int input_method_shift_down(const input_method_state_t *state) {
    return ((state->modifiers_depressed | state->modifiers_latched) & 1U) != 0;
}

static int input_method_caps_on(const input_method_state_t *state) {
    return (state->modifiers_locked & 2U) != 0;
}

static int input_method_altgr_down(const input_method_state_t *state) {
    return ((state->modifiers_depressed | state->modifiers_latched) & 128U) != 0;
}

static void input_method_send_codepoint(input_method_state_t *state,
                                        uint32_t codepoint) {
    char text[8] = "";
    if (os_desktop_ime_append_cp(text, sizeof(text), codepoint))
        input_method_send_commit(state, text);
}

static void input_method_ime_popup_text(input_method_state_t *state,
                                        char *text, size_t capacity) {
    if (!state || !text || !capacity) return;
    text[0] = '\0';
    if (!state->ime.show_candidates || !state->ime.candidate_count) return;
    uint32_t page_size = state->ime.page_size ? state->ime.page_size : 7U;
    uint32_t page = state->ime.selected / page_size;
    uint32_t pages = (state->ime.candidate_count + page_size - 1U) / page_size;
    os_desktop_ime_append(text, capacity, "CAND ");
    char numbers[32];
    snprintf(numbers, sizeof(numbers), "%u/%u", page + 1U, pages);
    os_desktop_ime_append(text, capacity, numbers);
    os_desktop_ime_append(text, capacity, "  ");
    os_desktop_ime_append(text, capacity, state->ime.preedit[0]
        ? state->ime.preedit : state->ime.body);
    uint32_t start = page * page_size;
    uint32_t end = start + page_size;
    if (end > state->ime.candidate_count) end = state->ime.candidate_count;
    for (uint32_t i = start; i < end; ++i) {
        os_desktop_ime_append(text, capacity, "\n");
        os_desktop_ime_append(text, capacity,
                              i == state->ime.selected ? ">" : " ");
        snprintf(numbers, sizeof(numbers), "%u. ", i - start + 1U);
        os_desktop_ime_append(text, capacity, numbers);
        os_desktop_ime_append(text, capacity, state->ime.candidates[i]);
    }
}

static void input_method_send_commit_preedit(input_method_state_t *state,
                                              const char *commit,
                                              const char *preedit) {
    if (!state || !state->active || !state->input_method) return;
    size_t length = preedit ? strlen(preedit) : 0;
    zwp_input_method_v2_set_preedit_string(state->input_method,
        preedit ? preedit : "", (int32_t)length, (int32_t)length);
    zwp_input_method_v2_commit_string(state->input_method, commit);
    zwp_input_method_v2_commit(state->input_method, state->done_serial);
}

static void input_method_ime_publish(input_method_state_t *state) {
    if (!state) return;
    char commit[OS_DESKTOP_IME_TEXT_MAX];
    int has_commit = os_desktop_ime_take_commit(&state->ime, commit,
                                                sizeof(commit));
    const char *preedit = state->ime.preedit;
    int has_preedit = preedit[0] != '\0';
    if (!has_commit && !has_preedit) {
        input_method_send_preedit(state, "", 0, 0);
        input_method_popup_hide(state);
        return;
    }
    if (has_commit && !has_preedit) {
        input_method_send_commit(state, commit);
        return;
    }
    if (has_commit) {
        printf("Input method partial commit: preedit=%s\n", preedit);
        fflush(stdout);
        input_method_send_commit_preedit(state, commit, preedit);
    } else {
        int32_t length = (int32_t)strlen(preedit);
        input_method_send_preedit(state, preedit, length, length);
    }
    char popup[POPUP_TEXT_CAPACITY];
    input_method_ime_popup_text(state, popup, sizeof(popup));
    if (popup[0]) input_method_popup_show(state, popup);
    else input_method_popup_hide(state);
}

static void input_method_ime_key_inner(input_method_state_t *state,
                                        uint32_t key) {
    if (!state) return;
    uint32_t codepoint = os_desktop_keyboard_char(
        state->language_layout, key, input_method_shift_down(state),
        input_method_caps_on(state), input_method_altgr_down(state));
    int handled = 0;
    if (key == 14U) {
        if (os_desktop_ime_backspace(&state->ime)) {
            input_method_ime_publish(state);
        } else {
            input_method_backspace(state);
        }
        return;
    }
    if (key == 111U) {
        if (os_desktop_ime_backspace(&state->ime))
            input_method_ime_publish(state);
        else
            input_method_backspace(state);
        return;
    }
    if (key == 104U || key == 109U) {
        if (os_desktop_ime_page(&state->ime, key == 104U ? -1 : 1)) {
            printf("Input method candidate page: selected=%u count=%u\n",
                   state->ime.selected, state->ime.candidate_count);
            fflush(stdout);
            input_method_ime_publish(state);
        }
        return;
    }
    if (key == 103U || key == 105U) {
        if (os_desktop_ime_move(&state->ime, -1)) {
            printf("Input method candidate move: selected=%u count=%u\n",
                   state->ime.selected, state->ime.candidate_count);
            fflush(stdout);
            input_method_ime_publish(state);
        }
        return;
    }
    if (key == 108U || key == 106U) {
        if (os_desktop_ime_move(&state->ime, 1)) {
            printf("Input method candidate move: selected=%u count=%u\n",
                   state->ime.selected, state->ime.candidate_count);
            fflush(stdout);
            input_method_ime_publish(state);
        }
        return;
    }
    if (key == 57U) {
        handled = os_desktop_ime_space(&state->ime);
    } else if (key == 28U || key == 96U) {
        handled = os_desktop_ime_enter(&state->ime);
    } else if (key == 1U) {
        handled = os_desktop_ime_escape(&state->ime);
    } else if (key == 15U) {
        if (state->ime.preedit[0]) {
            char text[OS_DESKTOP_IME_TEXT_MAX];
            os_desktop_ime_copy(text, sizeof(text), state->ime.preedit);
            os_desktop_ime_append(text, sizeof(text), "\t");
            os_desktop_ime_set_commit(&state->ime, text);
            handled = 1;
        } else {
            input_method_send_commit(state, "\t");
            return;
        }
    } else if (codepoint && codepoint <= 126U) {
        handled = os_desktop_ime_char(&state->ime, codepoint);
    }
    if (handled) {
        input_method_ime_publish(state);
    } else if (key == 28U || key == 96U) {
        if ((state->content_hint & 0x200U) || state->content_purpose == 13U)
            input_method_send_commit(state, "\n");
    } else if (codepoint) {
        input_method_send_codepoint(state, codepoint);
    }
}

static void input_method_ime_key(input_method_state_t *state, uint32_t key) {
    input_method_ime_key_inner(state, key);
    input_method_ime_save_userdict(state);
}

static void input_method_direct_key(input_method_state_t *state,
                                    uint32_t key) {
    int shift = input_method_shift_down(state);
    int caps = input_method_caps_on(state);
    int altgr = input_method_altgr_down(state);
    uint32_t codepoint = os_desktop_keyboard_char(
        state->language_layout, key, shift, caps, altgr);
    uint8_t dead = os_desktop_keyboard_dead(
        state->language_layout, key, shift, caps, altgr);
    if (dead) {
        if (state->dead_code) {
            const char *previous =
                os_desktop_dead_spacing(state->dead_code);
            if (previous && previous[0] && strcmp(previous, "?") != 0)
                input_method_send_commit(state, previous);
            else
                input_method_send_preedit(state, "", 0, 0);
        }
        state->dead_code = dead;
        const char *spacing = os_desktop_dead_spacing(dead);
        if (spacing && spacing[0])
            input_method_send_preedit(state, spacing,
                                      (int32_t)strlen(spacing),
                                      (int32_t)strlen(spacing));
        else
            input_method_send_preedit(state, "", 0, 0);
        printf("Dead key armed: %s\n", os_desktop_dead_name(dead));
        fflush(stdout);
        return;
    }
    if (state->dead_code) {
        uint32_t composed = codepoint
            ? os_desktop_dead_compose(codepoint, state->dead_code) : 0;
        const char *spacing = os_desktop_dead_spacing(state->dead_code);
        if (composed) {
            state->dead_code = 0;
            input_method_send_codepoint(state, composed);
            return;
        }
        if (codepoint) {
            char text[32] = "";
            if (spacing && spacing[0] && strcmp(spacing, "?") != 0)
                os_desktop_ime_append(text, sizeof(text), spacing);
            os_desktop_ime_append_cp(text, sizeof(text), codepoint);
            state->dead_code = 0;
            input_method_send_commit(state, text);
            return;
        }
    }
    if (codepoint) input_method_send_codepoint(state, codepoint);
}

static void input_method_grab_keymap(
    void *data, struct zwp_input_method_keyboard_grab_v2 *grab,
    uint32_t format, int32_t fd, uint32_t size) {
    (void)grab;
    input_method_state_t *state = data;
    state->dvorak = 0;
    if (format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 && fd >= 0 && size > 0) {
        char keymap[KEYMAP_CAPACITY];
        size_t wanted = size < KEYMAP_CAPACITY ? size : KEYMAP_CAPACITY - 1U;
        size_t used = 0;
        while (used < wanted) {
            ssize_t amount = read(fd, keymap + used, wanted - used);
            if (amount > 0) {
                used += (size_t)amount;
            } else if (amount < 0 && errno == EINTR) {
                continue;
            } else {
                break;
            }
        }
        keymap[used] = '\0';
        /* The compositor prefixes the input-method grab keymap with a
         * valid XKB comment carrying the selected locale/layout/engine.
         * This is the live, immediate control channel; the on-disk record
         * remains the persistence and reboot fallback. */
        input_method_language_marker(state, keymap);
        input_method_ime_preferences_marker(state, keymap);
        state->dvorak = state->language_layout ==
                OS_DESKTOP_KEYBOARD_LAYOUT_DVORAK ||
            (used && strstr(keymap, "Dvorak") != NULL);
    }
    if (fd >= 0) close(fd);
}

static void input_method_grab_key(
    void *data, struct zwp_input_method_keyboard_grab_v2 *grab,
    uint32_t serial, uint32_t time, uint32_t key, uint32_t key_state) {
    (void)grab;
    (void)serial;
    (void)time;
    input_method_state_t *state = data;
    if (!state->active || key_state != WL_KEYBOARD_KEY_STATE_PRESSED)
        return;
    /* Also apply a pending language change before this key.  This keeps the
     * first character after a Settings or shortcut switch on the new layout
     * even if a scheduler stall delayed the periodic 100 ms poll. */
    (void)input_method_language_poll(state);
    uint32_t modifiers = state->modifiers_depressed |
        state->modifiers_latched | state->modifiers_locked;
    int shift_down = (state->modifiers_depressed |
                      state->modifiers_latched) & 1U;
    if (state->ime.engine != OS_DESKTOP_IME_ENGINE_NONE) {
        /* Ctrl+Space is the standard native/English mode toggle and
         * Shift+Space toggles full-width punctuation.  They are intercepted
         * before the modified-chord filter. */
        if (key == 57U && (modifiers & 4U)) {
            state->dead_code = 0;
            os_desktop_ime_toggle_english(&state->ime);
            printf("Input method mode: %s\n",
                   state->ime.english_mode ? "English" : "Native");
            fflush(stdout);
            input_method_ime_publish(state);
            return;
        }
        if (key == 57U && shift_down) {
            state->dead_code = 0;
            int full = os_desktop_ime_toggle_fullwidth(&state->ime);
            printf("Input method width: %s\n", full ? "full" : "half");
            fflush(stdout);
            input_method_ime_publish(state);
            return;
        }
        if (state->ime.engine == OS_DESKTOP_IME_ENGINE_ZHUYIN &&
            shift_down && key >= 2U && key <= 10U &&
            state->ime.candidate_count) {
            if (os_desktop_ime_select_digit(&state->ime, key - 1U)) {
                printf("Input method candidate digit: %u\n", key - 1U);
                fflush(stdout);
                input_method_ime_publish(state);
                input_method_ime_save_userdict(state);
                return;
            }
        }
    }
    /* System-wide shortcuts are handled by the compositor before this grab.
     * Keep modified key chords out of text insertion. */
    if (modifiers & (4U | 8U | 64U)) {
        input_method_cancel_compose(state, 1);
        return;
    }
    if (state->ime.engine != OS_DESKTOP_IME_ENGINE_NONE &&
        !state->ime.english_mode) {
        input_method_ime_key(state, key);
        return;
    }
    if (state->dead_code && (key == 1U || key == 14U || key == 111U)) {
        state->dead_code = 0;
        input_method_send_preedit(state, "", 0, 0);
        return;
    }
    if (key == 127U) {
        puts("Wayland input method Compose key received");
        fflush(stdout);
        state->dead_code = 0;
        state->compose_stage = 1U;
        state->compose_first = '\0';
        input_method_send_preedit(state, "Compose", 7, 7);
        return;
    }
    if (state->compose_stage) {
        if (key == 1U || key == 14U) {
            input_method_cancel_compose(state, 1);
            return;
        }
        char typed;
        if (state->language_layout <= OS_DESKTOP_KEYBOARD_LAYOUT_DVORAK) {
            typed = input_method_ascii_key(state, key);
        } else {
            uint32_t compose_cp = os_desktop_keyboard_char(
                state->language_layout, key, input_method_shift_down(state),
                input_method_caps_on(state), input_method_altgr_down(state));
            typed = compose_cp >= 32U && compose_cp < 127U
                ? (char)compose_cp : 0;
        }
        if (!typed) {
            input_method_cancel_compose(state, 1);
            return;
        }
        if (state->compose_stage == 1U) {
            state->compose_stage = 2U;
            state->compose_first = typed;
            char preedit[2] = { typed, '\0' };
            input_method_send_preedit(state, preedit, 1, 1);
            return;
        }
        char fallback[3] = { state->compose_first, typed, '\0' };
        const char *composed = os_wayland_compose_lookup(
            state->compose_first, typed);
        state->compose_stage = 0;
        state->compose_first = '\0';
        input_method_popup_hide(state);
        zwp_input_method_v2_commit_string(state->input_method,
            composed ? composed : fallback);
        zwp_input_method_v2_set_preedit_string(state->input_method, "", 0, 0);
        zwp_input_method_v2_commit(state->input_method, state->done_serial);
        return;
    }
    if (key == 14U) {
        input_method_backspace(state);
    } else if (key == 15U) {
        input_method_send_commit(state, "\t");
    } else if (key == 28U || key == 96U) {
        if ((state->content_hint & 0x200U) || state->content_purpose == 13U)
            input_method_send_commit(state, "\n");
    } else {
        input_method_direct_key(state, key);
    }
}

static void input_method_grab_modifiers(
    void *data, struct zwp_input_method_keyboard_grab_v2 *grab,
    uint32_t serial, uint32_t depressed, uint32_t latched,
    uint32_t locked, uint32_t group) {
    (void)grab;
    (void)serial;
    (void)group;
    input_method_state_t *state = data;
    state->modifiers_depressed = depressed;
    state->modifiers_latched = latched;
    state->modifiers_locked = locked;
}

static void input_method_grab_repeat_info(
    void *data, struct zwp_input_method_keyboard_grab_v2 *grab,
    int32_t rate, int32_t delay) {
    (void)data;
    (void)grab;
    (void)rate;
    (void)delay;
}

static const struct zwp_input_method_keyboard_grab_v2_listener
    g_keyboard_grab_listener = {
        .keymap = input_method_grab_keymap,
        .key = input_method_grab_key,
        .modifiers = input_method_grab_modifiers,
        .repeat_info = input_method_grab_repeat_info,
    };

static void input_method_activate_event(
    void *data, struct zwp_input_method_v2 *input_method) {
    input_method_state_t *state = data;
    state->active = 1;
    state->surrounding_valid = 0;
    state->compose_stage = 0;
    state->dead_code = 0;
    puts("Wayland input method service activated");
    fflush(stdout);
    /* Keep the grab object across focus changes. The compositor forwards
     * events only while this input method is active. */
    if (!state->keyboard_grab) {
        state->keyboard_grab = zwp_input_method_v2_grab_keyboard(input_method);
        if (state->keyboard_grab &&
            zwp_input_method_keyboard_grab_v2_add_listener(
                state->keyboard_grab, &g_keyboard_grab_listener, state) != 0) {
            zwp_input_method_keyboard_grab_v2_release(state->keyboard_grab);
            state->keyboard_grab = NULL;
        }
    }
}

static void input_method_deactivate_event(
    void *data, struct zwp_input_method_v2 *input_method) {
    (void)input_method;
    input_method_state_t *state = data;
    input_method_popup_hide(state);
    state->active = 0;
    state->surrounding_valid = 0;
    state->compose_stage = 0;
    state->dead_code = 0;
}

static void input_method_surrounding_text_event(
    void *data, struct zwp_input_method_v2 *input_method, const char *text,
    uint32_t cursor, uint32_t anchor) {
    (void)input_method;
    input_method_state_t *state = data;
    size_t length = text ? strnlen(text, SURROUNDING_TEXT_CAPACITY) : 0;
    state->surrounding_valid = text &&
        length < SURROUNDING_TEXT_CAPACITY && cursor <= length &&
        anchor <= length;
    if (!state->surrounding_valid) {
        state->surrounding_length = 0;
        state->surrounding_cursor = 0;
        state->surrounding_anchor = 0;
        state->preceding_character_bytes = 0;
        return;
    }
    state->surrounding_length = (uint32_t)length;
    state->surrounding_cursor = cursor;
    state->surrounding_anchor = anchor;
    state->preceding_character_bytes = 0;
    if (cursor) {
        size_t start = cursor - 1U;
        while (start && (((uint8_t)text[start] & 0xc0U) == 0x80U))
            --start;
        state->preceding_character_bytes = cursor - (uint32_t)start;
    }
}

static void input_method_content_type_event(
    void *data, struct zwp_input_method_v2 *input_method,
    uint32_t hint, uint32_t purpose) {
    (void)input_method;
    input_method_state_t *state = data;
    state->content_hint = hint;
    state->content_purpose = purpose;
}

static void input_method_text_change_cause_event(
    void *data, struct zwp_input_method_v2 *input_method, uint32_t cause) {
    (void)input_method;
    if (cause == 1U) input_method_cancel_compose(data, 1);
}

static void input_method_done_event(
    void *data, struct zwp_input_method_v2 *input_method) {
    (void)input_method;
    input_method_state_t *state = data;
    ++state->done_serial;
}

static void input_method_unavailable_event(
    void *data, struct zwp_input_method_v2 *input_method) {
    input_method_state_t *state = data;
    state->active = 0;
    if (state->keyboard_grab) {
        zwp_input_method_keyboard_grab_v2_release(state->keyboard_grab);
        state->keyboard_grab = NULL;
    }
    zwp_input_method_v2_destroy(input_method);
    state->input_method = NULL;
}

static const struct zwp_input_method_v2_listener g_input_method_listener = {
    .activate = input_method_activate_event,
    .deactivate = input_method_deactivate_event,
    .surrounding_text = input_method_surrounding_text_event,
    .text_change_cause = input_method_text_change_cause_event,
    .content_type = input_method_content_type_event,
    .done = input_method_done_event,
    .unavailable = input_method_unavailable_event,
};

static void input_method_registry_global(void *data,
                                        struct wl_registry *registry,
                                        uint32_t name, const char *interface,
                                        uint32_t version) {
    input_method_state_t *state = data;
    if (!strcmp(interface, wl_seat_interface.name) && !state->seat) {
        uint32_t bind_version = version < 1U ? version : 1U;
        state->seat = wl_registry_bind(registry, name, &wl_seat_interface,
                                       bind_version);
    } else if (!strcmp(interface, wl_compositor_interface.name) &&
               !state->compositor) {
        uint32_t bind_version = version < 1U ? version : 1U;
        state->compositor = wl_registry_bind(
            registry, name, &wl_compositor_interface, bind_version);
    } else if (!strcmp(interface, wl_shm_interface.name) && !state->shm) {
        uint32_t bind_version = version < 1U ? version : 1U;
        state->shm = wl_registry_bind(registry, name, &wl_shm_interface,
                                      bind_version);
    } else if (!strcmp(interface,
                       zwp_input_method_manager_v2_interface.name) &&
               !state->manager) {
        uint32_t bind_version = version < 1U ? version : 1U;
        state->manager = wl_registry_bind(
            registry, name, &zwp_input_method_manager_v2_interface,
            bind_version);
    }
}

static void input_method_registry_global_remove(
    void *data, struct wl_registry *registry, uint32_t name) {
    (void)data;
    (void)registry;
    (void)name;
}

static const struct wl_registry_listener g_registry_listener = {
    .global = input_method_registry_global,
    .global_remove = input_method_registry_global_remove,
};

static void input_method_pause(void) {
    struct timespec pause = { .tv_sec = 0, .tv_nsec = 250000000L };
    while (nanosleep(&pause, &pause) != 0 && errno == EINTR) { }
}

static void input_method_run_connection(void) {
    input_method_state_t state = {0};
    state.display = wl_display_connect(OS_WAYLAND_SOCKET);
    if (!state.display) return;
    state.registry = wl_display_get_registry(state.display);
    if (!state.registry ||
        wl_registry_add_listener(state.registry, &g_registry_listener,
                                 &state) != 0 ||
        wl_display_roundtrip(state.display) < 0 ||
        !state.seat || !state.manager) {
        goto cleanup;
    }

    state.input_method = zwp_input_method_manager_v2_get_input_method(
        state.manager, state.seat);
    if (!state.input_method ||
        zwp_input_method_v2_add_listener(state.input_method,
            &g_input_method_listener, &state) != 0 ||
        wl_display_roundtrip(state.display) < 0)
        goto cleanup;

    input_method_ime_initialize_data(&state);
    (void)input_method_language_poll(&state);
    for (;;) {
        (void)input_method_language_poll(&state);
        if (wl_display_dispatch_pending(state.display) < 0) break;
        if (wl_display_prepare_read(state.display) != 0) continue;
        (void)wl_display_flush(state.display);
        struct pollfd descriptor = {
            .fd = wl_display_get_fd(state.display),
            .events = POLLIN,
        };
        int ready = poll(&descriptor, 1, 100);
        if (ready > 0 &&
            (descriptor.revents & (POLLIN | POLLERR | POLLHUP))) {
            if (wl_display_read_events(state.display) < 0) break;
        } else {
            wl_display_cancel_read(state.display);
            if (ready < 0 && errno != EINTR) break;
        }
        if (wl_display_dispatch_pending(state.display) < 0) break;
    }

cleanup:
    input_method_ime_save_userdict(&state);
    input_method_popup_cleanup(&state);
    os_ime_dictionary_unload(&state.dictionary);
    os_ime_font_unload(&state.font);
    if (state.keyboard_grab)
        zwp_input_method_keyboard_grab_v2_release(state.keyboard_grab);
    if (state.input_method)
        zwp_input_method_v2_destroy(state.input_method);
    if (state.manager) zwp_input_method_manager_v2_destroy(state.manager);
    if (state.seat) wl_seat_destroy(state.seat);
    if (state.shm) wl_shm_destroy(state.shm);
    if (state.compositor) wl_compositor_destroy(state.compositor);
    if (state.registry) wl_registry_destroy(state.registry);
    wl_display_disconnect(state.display);
}

int main(void) {
    for (;;) {
        input_method_run_connection();
        input_method_pause();
    }
}
