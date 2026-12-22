#include <assert.h>
#include <stdio.h>
#include "../kernel/user/desktop_launcher_search.h"

int main(void) {
    desktop_launcher_query_t query = {0};
    desktop_launcher_query_clear(&query);
    assert(desktop_launcher_contains("System Settings", &query));
    assert(!desktop_launcher_contains(NULL, &query));
    for (const char *p = "sETtInGs"; *p; ++p)
        assert(desktop_launcher_query_append(&query, *p));
    assert(desktop_launcher_contains("System Settings", &query));
    assert(desktop_launcher_contains("org.os.system.settings", &query));
    assert(!desktop_launcher_contains("File Manager", &query));
    assert(desktop_launcher_query_backspace(&query));
    assert(desktop_launcher_contains("Settings", &query));
    desktop_launcher_query_clear(&query);
    assert(!desktop_launcher_query_backspace(&query));
    assert(!desktop_launcher_query_append(&query, '\n'));
    for (size_t i = 0; i < DESKTOP_LAUNCHER_QUERY_CAPACITY - 1U; ++i)
        assert(desktop_launcher_query_append(&query, 'a'));
    assert(!desktop_launcher_query_append(&query, 'b'));
    assert(query.text[query.length] == '\0');
    assert(!desktop_launcher_contains("aaa", &query));
    puts("Desktop launcher search tests PASS");
    return 0;
}
