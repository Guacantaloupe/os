#ifndef OS_DESKTOP_FILE_CLIPBOARD_H
#define OS_DESKTOP_FILE_CLIPBOARD_H

#include <stddef.h>

#define OS_FILE_CLIPBOARD_PATH_MAX 1024U
#define OS_FILE_CLIPBOARD_PAYLOAD_MAX (3U * OS_FILE_CLIPBOARD_PATH_MAX + 32U)
#define OS_FILE_CLIPBOARD_GNOME_MIME "x-special/gnome-copied-files"
#define OS_FILE_CLIPBOARD_URI_MIME "text/uri-list"

/* A single local file URI is supported. The GNOME format also carries the
 * requested copy or cut operation. Paths are absolute and normalized. */
int os_file_clipboard_encode(const char *path, int cut, int gnome,
                             char *output, size_t capacity, size_t *length);
int os_file_clipboard_decode(const char *data, size_t length, int gnome,
                             char *path, size_t capacity, int *cut);

#endif
