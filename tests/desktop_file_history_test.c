#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../kernel/user/desktop_file_history.h"

int main(void) {
    os_file_history_t history = {0};
    assert(!os_file_history_current(&history));
    assert(!os_file_history_step(&history, -1));
    assert(!os_file_history_visit(&history, "relative"));
    assert(os_file_history_visit(&history, "/data/home"));
    assert(os_file_history_visit(&history, "/data/home/a"));
    assert(os_file_history_visit(&history, "/data/home/b"));
    assert(os_file_history_step(&history, -1));
    assert(!strcmp(os_file_history_current(&history), "/data/home/a"));
    assert(os_file_history_visit(&history, os_file_history_current(&history)));
    assert(os_file_history_peek(&history, 1));
    assert(os_file_history_step(&history, 1));
    assert(os_file_history_step(&history, -1));
    assert(os_file_history_visit(&history, "/ext/home"));
    assert(!os_file_history_peek(&history, 1));
    assert(os_file_history_step(&history, -1));
    assert(os_file_history_visit(&history, history.paths[history.current + 1U]));
    assert(!strcmp(os_file_history_current(&history), "/ext/home"));
    char too_long[OS_FILE_HISTORY_PATH_CAPACITY + 1U];
    memset(too_long, 'x', sizeof(too_long));
    too_long[0] = '/';
    too_long[sizeof(too_long) - 1U] = 0;
    assert(!os_file_history_visit(&history, too_long));
    for (unsigned i = 0; i < 32U; ++i) {
        char path[32];
        snprintf(path, sizeof(path), "/folder/%u", i);
        assert(os_file_history_visit(&history, path));
    }
    assert(history.count == OS_FILE_HISTORY_CAPACITY);
    assert(!strcmp(history.paths[0], "/folder/16"));
    for (unsigned i = 1; i < OS_FILE_HISTORY_CAPACITY; ++i)
        assert(os_file_history_step(&history, -1));
    assert(!os_file_history_step(&history, -1));
    assert(!os_file_history_step(&history, 0));
    puts("Desktop file history tests PASS");
    return 0;
}
