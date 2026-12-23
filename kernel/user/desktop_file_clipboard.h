#ifndef OS_DESKTOP_FILE_CLIPBOARD_H
#define OS_DESKTOP_FILE_CLIPBOARD_H

#include <stddef.h>

#define OS_FILE_CLIPBOARD_PATH_MAX 1024U
#define OS_FILE_CLIPBOARD_PAYLOAD_MAX (3U * OS_FILE_CLIPBOARD_PATH_MAX + 32U)
#define OS_FILE_CLIPBOARD_LIST_LIMIT 256U
#define OS_FILE_CLIPBOARD_LIST_PAYLOAD_MAX (OS_FILE_CLIPBOARD_LIST_LIMIT * OS_FILE_CLIPBOARD_PAYLOAD_MAX)
#define OS_FILE_CLIPBOARD_GNOME_MIME "x-special/gnome-copied-files"
#define OS_FILE_CLIPBOARD_URI_MIME "text/uri-list"

/* Paths are absolute and normalized. The GNOME format also carries the
 * requested copy or cut operation. Single-path and list helpers are provided. */
int os_file_clipboard_encode(const char *path, int cut, int gnome,
                             char *output, size_t capacity, size_t *length);
int os_file_clipboard_decode(const char *data, size_t length, int gnome,
                             char *path, size_t capacity, int *cut);

typedef char os_file_clipboard_path_t[OS_FILE_CLIPBOARD_PATH_MAX];
int os_file_clipboard_encode_list(const os_file_clipboard_path_t *paths, size_t count,
                                  int cut, int gnome, char *output, size_t capacity,
                                  size_t *length);
int os_file_clipboard_decode_list(const char *data, size_t length, int gnome,
                                  os_file_clipboard_path_t *paths, size_t capacity,
                                  size_t *count, int *cut);

#endif
