#ifndef OS_DESKTOP_FILE_LOCATION_H
#define OS_DESKTOP_FILE_LOCATION_H

#include <stddef.h>
#include <string.h>

/* Accept absolute paths on the two browsable volumes. Reject traversal and
 * empty components before passing a path to the file manager. */
static inline int os_file_location_normalize(const char *input, char *output,
                                             size_t capacity) {
    if (!input || !output || !capacity) return 0;
    size_t length = strlen(input);
    if (!length || length >= capacity) return 0;
    if (input[length - 1U] == '/') --length;
    if (length < 4U ||
        !((length >= 5U && !memcmp(input, "/data", 5U) &&
           (length == 5U || input[5] == '/')) ||
          (!memcmp(input, "/ext", 4U) && (length == 4U || input[4] == '/')))) return 0;
    size_t start = 1U;
    for (size_t i = 1U; i <= length; ++i) {
        unsigned char ch = i == length ? '/' : (unsigned char)input[i];
        if (ch < 32U || ch == 127U || ch == '\\') return 0;
        if (ch != '/') continue;
        size_t size = i - start;
        if (!size || (size == 1U && input[start] == '.') ||
            (size == 2U && input[start] == '.' && input[start + 1U] == '.')) return 0;
        start = i + 1U;
    }
    memmove(output, input, length);
    output[length] = '\0';
    return 1;
}

#endif
