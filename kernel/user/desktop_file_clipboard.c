#include "desktop_file_clipboard.h"

#include <string.h>

static int valid_path(const char *path) {
    if (!path || path[0] != '/' || !path[1] ||
        strlen(path) >= OS_FILE_CLIPBOARD_PATH_MAX) return 0;
    const char *part = path + 1;
    for (const char *p = part;; ++p) {
        unsigned char ch = (unsigned char)*p;
        if ((ch && ch < 32U) || ch == 127U || ch == '\\') return 0;
        if (ch && ch != '/') continue;
        size_t n = (size_t)(p - part);
        if (!n || (n == 1U && part[0] == '.') ||
            (n == 2U && part[0] == '.' && part[1] == '.')) return 0;
        if (!ch) return 1;
        part = p + 1;
    }
}

static int uri_plain(unsigned char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
        (ch >= '0' && ch <= '9') || ch == '/' || ch == '-' || ch == '_' ||
        ch == '.' || ch == '~';
}

int os_file_clipboard_encode(const char *path, int cut, int gnome,
                             char *output, size_t capacity, size_t *length) {
    static const char hex[] = "0123456789ABCDEF";
    if (!valid_path(path) || !output || !length) return -1;
    const char *prefix = gnome ? (cut ? "cut\nfile://" : "copy\nfile://") : "file://";
    size_t n = strlen(prefix);
    if (n >= capacity) return -1;
    memcpy(output, prefix, n);
    for (const unsigned char *p = (const unsigned char *)path; *p; ++p) {
        size_t count = uri_plain(*p) ? 1U : 3U;
        if (count >= capacity - n) return -1;
        if (count == 1U) output[n++] = (char)*p;
        else {
            output[n++] = '%';
            output[n++] = hex[*p >> 4];
            output[n++] = hex[*p & 15U];
        }
    }
    if (capacity - n < 2U) return -1;
    output[n++] = '\n';
    output[n] = '\0';
    *length = n;
    return 0;
}

static int hex_value(unsigned char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

int os_file_clipboard_decode(const char *data, size_t length, int gnome,
                             char *path, size_t capacity, int *cut) {
    if (!data || !path || !capacity || !cut || !length ||
        length > OS_FILE_CLIPBOARD_PAYLOAD_MAX) return -1;
    size_t pos = 0;
    *cut = 0;
    if (gnome) {
        if (length >= 4U && !memcmp(data, "cut\n", 4U)) { *cut = 1; pos = 4U; }
        else if (length >= 5U && !memcmp(data, "copy\n", 5U)) pos = 5U;
        else return -1;
    }
    int seen = 0;
    while (pos < length) {
        size_t end = pos;
        while (end < length && data[end] != '\n') ++end;
        size_t line_end = end;
        if (line_end > pos && data[line_end - 1U] == '\r') --line_end;
        if (line_end > pos && data[pos] != '#') {
            if (seen || line_end - pos < 8U || memcmp(data + pos, "file:///", 8U))
                return -1;
            pos += 7U; /* Keep the leading slash. */
            size_t n = 0;
            while (pos < line_end) {
                unsigned char ch = (unsigned char)data[pos++];
                if (ch == '%') {
                    if (line_end - pos < 2U) return -1;
                    int hi = hex_value((unsigned char)data[pos++]);
                    int lo = hex_value((unsigned char)data[pos++]);
                    if (hi < 0 || lo < 0) return -1;
                    ch = (unsigned char)((hi << 4) | lo);
                } else if (!uri_plain(ch)) return -1;
                if (!ch || n + 1U >= capacity) return -1;
                path[n++] = (char)ch;
            }
            path[n] = '\0';
            if (!valid_path(path)) return -1;
            seen = 1;
        } else if (gnome) return -1;
        pos = end < length ? end + 1U : length;
    }
    return seen ? 0 : -1;
}

int os_file_clipboard_encode_list(const os_file_clipboard_path_t *paths, size_t count,
                                  int cut, int gnome, char *output, size_t capacity,
                                  size_t *length) {
    if (!paths || !count || count > OS_FILE_CLIPBOARD_LIST_LIMIT || !output || !length)
        return -1;
    size_t used = 0;
    for (size_t i = 0; i < count; ++i) {
        size_t written = 0;
        if (os_file_clipboard_encode(paths[i], cut, gnome && i == 0,
                output + used, capacity - used, &written) != 0) return -1;
        used += written;
    }
    *length = used;
    return 0;
}

int os_file_clipboard_decode_list(const char *data, size_t length, int gnome,
                                  os_file_clipboard_path_t *paths, size_t capacity,
                                  size_t *count, int *cut) {
    if (!data || !length || length > OS_FILE_CLIPBOARD_LIST_PAYLOAD_MAX || !paths ||
        !capacity || !count || !cut) return -1;
    *count = 0;
    *cut = 0;
    size_t pos = 0, found = 0;
    if (gnome) {
        if (length >= 4U && !memcmp(data, "cut\n", 4U)) { *cut = 1; pos = 4U; }
        else if (length >= 5U && !memcmp(data, "copy\n", 5U)) pos = 5U;
        else return -1;
    }
    while (pos < length) {
        size_t end = pos;
        while (end < length && data[end] != '\n') ++end;
        size_t line_end = end;
        if (line_end > pos && data[line_end - 1U] == '\r') --line_end;
        if (line_end == pos || data[pos] == '#') {
            if (gnome) return -1;
        } else {
            if (found >= capacity || found >= OS_FILE_CLIPBOARD_LIST_LIMIT) return -1;
            int ignored_cut;
            if (os_file_clipboard_decode(data + pos, line_end - pos, 0,
                    paths[found], sizeof(paths[found]), &ignored_cut) != 0) return -1;
            for (size_t i = 0; i < found; ++i)
                if (!strcmp(paths[i], paths[found])) return -1;
            ++found;
        }
        pos = end < length ? end + 1U : length;
    }
    if (!found) return -1;
    *count = found;
    return 0;
}
