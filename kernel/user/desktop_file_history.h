#ifndef OS_DESKTOP_FILE_HISTORY_H
#define OS_DESKTOP_FILE_HISTORY_H

#include <stddef.h>
#include <string.h>

#define OS_FILE_HISTORY_CAPACITY 16U
#define OS_FILE_HISTORY_PATH_CAPACITY 256U

typedef struct {
    size_t count;
    size_t current;
    char paths[OS_FILE_HISTORY_CAPACITY][OS_FILE_HISTORY_PATH_CAPACITY];
} os_file_history_t;

static inline const char *os_file_history_current(const os_file_history_t *history) {
    return history && history->count && history->current < history->count
        ? history->paths[history->current] : NULL;
}

static inline const char *os_file_history_peek(const os_file_history_t *history,
                                               int direction) {
    if (!os_file_history_current(history)) return NULL;
    if (direction == -1 && history->current)
        return history->paths[history->current - 1U];
    if (direction == 1 && history->current + 1U < history->count)
        return history->paths[history->current + 1U];
    return NULL;
}

static inline int os_file_history_step(os_file_history_t *history, int direction) {
    if (!os_file_history_peek(history, direction)) return 0;
    if (direction < 0) --history->current;
    else ++history->current;
    return 1;
}

/* Visiting a new location discards forward history. At capacity, drop the
 * oldest location. Copy first so callers may pass a path from this history. */
static inline int os_file_history_visit(os_file_history_t *history, const char *path) {
    if (!history || !path || path[0] != '/') return 0;
    size_t length = strlen(path);
    if (length >= OS_FILE_HISTORY_PATH_CAPACITY) return 0;
    char copy[OS_FILE_HISTORY_PATH_CAPACITY];
    memcpy(copy, path, length + 1U);
    const char *current = os_file_history_current(history);
    if (current && strcmp(current, copy) == 0) return 1;
    size_t count = current ? history->current + 1U : 0U;
    if (count == OS_FILE_HISTORY_CAPACITY) {
        memmove(history->paths, history->paths + 1U,
                (count - 1U) * sizeof(history->paths[0]));
        --count;
    }
    memcpy(history->paths[count], copy, length + 1U);
    history->current = count;
    history->count = count + 1U;
    return 1;
}

#endif
