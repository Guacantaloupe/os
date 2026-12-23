#include "../kernel/user/desktop_file_clipboard.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void rejected(const char *data, int gnome) {
    char path[OS_FILE_CLIPBOARD_PATH_MAX];
    int cut;
    assert(os_file_clipboard_decode(data, strlen(data), gnome,
                                    path, sizeof(path), &cut) != 0);
}

int main(void) {
    const char *original = "/data/home/a b/%23-\xe4\xb8\xad.txt";
    char payload[OS_FILE_CLIPBOARD_PAYLOAD_MAX];
    char path[OS_FILE_CLIPBOARD_PATH_MAX];
    size_t length;
    int cut;
    for (int gnome = 0; gnome <= 1; ++gnome) {
        assert(os_file_clipboard_encode(original, 1, gnome, payload,
                                       sizeof(payload), &length) == 0);
        assert(os_file_clipboard_decode(payload, length, gnome,
                                       path, sizeof(path), &cut) == 0);
        assert(!strcmp(path, original) && cut == gnome);
    }
    assert(os_file_clipboard_encode("/data/home/../bad", 0, 1, payload,
                                    sizeof(payload), &length) != 0);
    assert(os_file_clipboard_encode(original, 0, 1, payload, 5, &length) != 0);
    assert(os_file_clipboard_decode("# comment\r\nfile:///data/home/a\r\n", 32, 0,
                                    path, sizeof(path), &cut) == 0);
    rejected("file:///data/home/a\nfile:///data/home/b\n", 0);
    rejected("file://host/data/home/a\n", 0);
    rejected("file:///data/home/%2e%2e/secret\n", 0);
    rejected("file:///data/home/%00bad\n", 0);
    rejected("file:///data/home/%xx\n", 0);
    rejected("file:///data/home/a%5cb\n", 0);
    rejected("move\nfile:///data/home/a\n", 1);
    rejected("cut\nfile:///data/home/a\nfile:///data/home/b\n", 1);
    os_file_clipboard_path_t paths[3] = {"/data/home/a b", "/data/home/%two"};
    os_file_clipboard_path_t decoded[3];
    size_t count = 0;
    for (int gnome = 0; gnome <= 1; ++gnome) {
        assert(os_file_clipboard_encode_list(paths, 2, 1, gnome, payload,
                                             sizeof(payload), &length) == 0);
        assert(os_file_clipboard_decode_list(payload, length, gnome, decoded, 3,
                                             &count, &cut) == 0);
        assert(count == 2 && cut == gnome);
        assert(!strcmp(paths[0], decoded[0]) && !strcmp(paths[1], decoded[1]));
    }
    const char *duplicate = "copy\nfile:///data/home/a\nfile:///data/home/a\n";
    assert(os_file_clipboard_decode_list(duplicate, strlen(duplicate), 1, decoded, 3,
                                         &count, &cut) != 0);
    const char *unsafe = "copy\nfile:///data/home/a\nfile:///data/home/../b\n";
    assert(os_file_clipboard_decode_list(unsafe, strlen(unsafe), 1, decoded, 3,
                                         &count, &cut) != 0);
    os_file_clipboard_path_t *many = calloc(OS_FILE_CLIPBOARD_LIST_LIMIT, sizeof(*many));
    os_file_clipboard_path_t *roundtrip = calloc(OS_FILE_CLIPBOARD_LIST_LIMIT, sizeof(*roundtrip));
    char *large = malloc(OS_FILE_CLIPBOARD_LIST_PAYLOAD_MAX);
    assert(many && roundtrip && large);
    for (size_t i = 0; i < OS_FILE_CLIPBOARD_LIST_LIMIT; ++i)
        snprintf(many[i], sizeof(many[i]), "/data/home/item %zu", i);
    assert(os_file_clipboard_encode_list(many, OS_FILE_CLIPBOARD_LIST_LIMIT, 1, 1,
                large, OS_FILE_CLIPBOARD_LIST_PAYLOAD_MAX, &length) == 0);
    assert(length > OS_FILE_CLIPBOARD_PAYLOAD_MAX);
    assert(os_file_clipboard_decode_list(large, length, 1, roundtrip,
                OS_FILE_CLIPBOARD_LIST_LIMIT, &count, &cut) == 0);
    assert(count == OS_FILE_CLIPBOARD_LIST_LIMIT && cut == 1);
    assert(!memcmp(many, roundtrip, count * sizeof(*many)));
    assert(os_file_clipboard_decode_list(large, length, 1, roundtrip,
                OS_FILE_CLIPBOARD_LIST_LIMIT - 1U, &count, &cut) != 0);
    free(large);
    free(roundtrip);
    free(many);
    puts("Desktop file clipboard codec PASS");
    return 0;
}
