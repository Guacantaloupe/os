#ifndef OS_DESKTOP_ZIP_H
#define OS_DESKTOP_ZIP_H

#include <stddef.h>

/* Extract a supported ZIP into a new directory under parent. Existing
 * destinations are never replaced. The optional cancellation flag is read
 * atomically. cleanup_failed reports an abandoned stage. */
int os_zip_extract_archive(const char *archive, const char *parent,
                           const char *destination_name, const int *cancel_requested,
                           int *cleanup_failed);

/* Create a compressed ZIP beside source. The destination is a single leaf
 * name and is published without replacing an existing file. */
int os_zip_create_archive(const char *source, const char *destination_name,
                          const int *cancel_requested, int *cleanup_failed);

/* Validate a ZIP member name, including the optional trailing directory slash. */
int os_zip_member_path_valid(const unsigned char *name, size_t length);

#endif
