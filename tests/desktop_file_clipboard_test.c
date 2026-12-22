#include "../kernel/user/desktop_file_clipboard.h"

#include <assert.h>
#include <stdio.h>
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
    puts("Desktop file clipboard codec PASS");
    return 0;
}
