#ifndef OS_DESKTOP_LAUNCHER_SEARCH_H
#define OS_DESKTOP_LAUNCHER_SEARCH_H

#include <stddef.h>

#define DESKTOP_LAUNCHER_QUERY_CAPACITY 64U

typedef struct {
    char text[DESKTOP_LAUNCHER_QUERY_CAPACITY];
    size_t length;
} desktop_launcher_query_t;

static inline char desktop_launcher_ascii_lower(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c + ('a' - 'A')) : c;
}

static inline void desktop_launcher_query_clear(desktop_launcher_query_t *query) {
    query->length = 0;
    query->text[0] = '\0';
}

static inline int desktop_launcher_query_append(desktop_launcher_query_t *query,
                                                 char c) {
    if (c < ' ' || c > '~' ||
        query->length >= sizeof(query->text) - 1U) return 0;
    query->text[query->length++] = c;
    query->text[query->length] = '\0';
    return 1;
}

static inline int desktop_launcher_query_backspace(desktop_launcher_query_t *query) {
    if (!query->length) return 0;
    query->text[--query->length] = '\0';
    return 1;
}

static inline int desktop_launcher_contains(const char *text,
                                             const desktop_launcher_query_t *query) {
    if (!text) return 0;
    if (!query->length) return 1;
    for (; *text; ++text) {
        size_t i = 0;
        while (i < query->length && text[i] &&
               desktop_launcher_ascii_lower(text[i]) ==
                   desktop_launcher_ascii_lower(query->text[i])) ++i;
        if (i == query->length) return 1;
    }
    return 0;
}

#endif
