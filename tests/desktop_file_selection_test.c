#include "../kernel/user/desktop_file_selection.h"
#include "../kernel/user/desktop_file_location.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
    os_file_selection_t s;
    os_file_selection_clear(&s);
    assert(s.focus == -1 && os_file_selection_count(&s) == 0);
    os_file_selection_select(&s, 4, 0, 0);
    os_file_selection_select(&s, 7, 1, 0);
    assert(os_file_selection_count(&s) == 2 && s.focus == 7);
    os_file_selection_select(&s, 7, 1, 0);
    assert(os_file_selection_count(&s) == 1 && s.focus == 4);
    os_file_selection_select(&s, 2, 0, 0);
    os_file_selection_select(&s, 5, 0, 1);
    assert(os_file_selection_count(&s) == 4);
    for (uint32_t i = 2; i <= 5; ++i) assert(os_file_selection_contains(&s, i));
    os_file_selection_select(&s, 0, 1, 1);
    assert(os_file_selection_count(&s) == 6);
    os_file_selection_all(&s, OS_FILE_SELECTION_CAPACITY + 10U);
    assert(os_file_selection_count(&s) == OS_FILE_SELECTION_CAPACITY);
    os_file_selection_all(&s, 0);
    assert(s.focus == -1 && os_file_selection_count(&s) == 0);
    char path[256];
    assert(os_file_location_normalize("/data/home/", path, sizeof(path)));
    assert(!strcmp(path, "/data/home"));
    assert(os_file_location_normalize("/ext", path, sizeof(path)) && !strcmp(path, "/ext"));
    assert(!os_file_location_normalize("/data/home/../system", path, sizeof(path)));
    assert(!os_file_location_normalize("/data//home", path, sizeof(path)));
    assert(!os_file_location_normalize("/datax/home", path, sizeof(path)));
    assert(!os_file_location_normalize("/ext/./home", path, sizeof(path)));
    assert(!os_file_location_normalize("/ext/home\\bad", path, sizeof(path)));
    assert(!os_file_location_normalize("/data/home", path, 5));
    puts("Desktop file selection PASS");
    return 0;
}
