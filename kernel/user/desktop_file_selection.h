#ifndef OS_DESKTOP_FILE_SELECTION_H
#define OS_DESKTOP_FILE_SELECTION_H

#include <stdint.h>
#include <string.h>

#define OS_FILE_SELECTION_CAPACITY 256U

typedef struct {
    int32_t focus;
    int32_t anchor;
    uint8_t selected[OS_FILE_SELECTION_CAPACITY];
} os_file_selection_t;

static inline void os_file_selection_clear(os_file_selection_t *selection) {
    memset(selection->selected, 0, sizeof(selection->selected));
    selection->focus = selection->anchor = -1;
}

static inline int os_file_selection_contains(const os_file_selection_t *selection,
                                              uint32_t index) {
    return index < OS_FILE_SELECTION_CAPACITY && selection->selected[index];
}

static inline uint32_t os_file_selection_count(const os_file_selection_t *selection) {
    uint32_t count = 0;
    for (uint32_t i = 0; i < OS_FILE_SELECTION_CAPACITY; ++i)
        count += selection->selected[i] != 0;
    return count;
}

/* Extend selects the inclusive range from the last explicit anchor.
 * Toggle preserves other items, including when extending a range. */
static inline void os_file_selection_select(os_file_selection_t *selection,
                                            uint32_t index, int toggle, int extend) {
    if (index >= OS_FILE_SELECTION_CAPACITY) return;
    if (extend) {
        if (selection->anchor < 0) selection->anchor = (int32_t)index;
        if (!toggle) memset(selection->selected, 0, sizeof(selection->selected));
        uint32_t anchor = (uint32_t)selection->anchor;
        uint32_t first = anchor < index ? anchor : index;
        uint32_t last = anchor > index ? anchor : index;
        for (uint32_t i = first; i <= last; ++i) selection->selected[i] = 1;
    } else {
        if (!toggle) memset(selection->selected, 0, sizeof(selection->selected));
        selection->selected[index] = toggle ? !selection->selected[index] : 1;
        selection->anchor = (int32_t)index;
    }
    selection->focus = (int32_t)index;
    if (toggle && !extend && !selection->selected[index]) {
        selection->focus = -1;
        for (uint32_t i = 0; i < OS_FILE_SELECTION_CAPACITY; ++i) {
            if (selection->selected[i]) { selection->focus = (int32_t)i; break; }
        }
    }
}

static inline void os_file_selection_all(os_file_selection_t *selection, uint32_t count) {
    if (count > OS_FILE_SELECTION_CAPACITY) count = OS_FILE_SELECTION_CAPACITY;
    os_file_selection_clear(selection);
    if (!count) return;
    memset(selection->selected, 1, count);
    selection->focus = selection->anchor = 0;
}

#endif
