#ifndef OS_DESKTOP_FILE_TRASH_H
#define OS_DESKTOP_FILE_TRASH_H

#include <stddef.h>

/* Entries belong to one home directory and stay on the same filesystem. */
int os_file_trash_prepare(const char *home);
int os_file_trash_move(const char *home, const char *source);
int os_file_trash_origin(const char *home, const char *entry,
                         char *origin, size_t capacity);
int os_file_trash_restore(const char *home, const char *entry);
int os_file_trash_purge(const char *home, const char *entry);

#endif
