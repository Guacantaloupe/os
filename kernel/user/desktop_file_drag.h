#ifndef OS_DESKTOP_FILE_DRAG_H
#define OS_DESKTOP_FILE_DRAG_H

/*
 * Pure drag-to-move/copy policy shared by the File Manager and the desktop
 * drop handler.  Filesystem work (rename or cross-volume copy+delete) still
 * goes through desktop_file_transfer.c; this header decides whether a drop
 * is legal and whether it is a move, copy, no-op, conflict or permission
 * failure before any bytes are touched.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define OS_FILE_DRAG_PATH_MAX 1024U
#define OS_FILE_DRAG_NAME_MAX 256U

typedef enum {
    OS_FILE_DRAG_ACTION_MOVE = 0,
    OS_FILE_DRAG_ACTION_COPY,
    OS_FILE_DRAG_ACTION_NO_OP,
    OS_FILE_DRAG_ACTION_CONFLICT,
    OS_FILE_DRAG_ACTION_INVALID,
    OS_FILE_DRAG_ACTION_NOT_PERMITTED,
    OS_FILE_DRAG_ACTION_DESCENDANT,
} os_file_drag_action_t;

static inline int os_file_drag_name_valid(const char *name) {
    if (!name || !name[0] || (name[0] == '.' &&
        (!name[1] || (name[1] == '.' && !name[2])))) return 0;
    for (size_t i = 0; i < OS_FILE_DRAG_NAME_MAX; ++i) {
        unsigned char ch = (unsigned char)name[i];
        if (!ch) return i != 0;
        if (ch < 32U || ch == 127U || ch == '/' || ch == '\\') return 0;
    }
    return 0;
}

/* Absolute, normalized path: no empty, "." or ".." components. */
static inline int os_file_drag_path_valid(const char *path) {
    if (!path || path[0] != '/') return 0;
    size_t length = strlen(path);
    if (length >= OS_FILE_DRAG_PATH_MAX) return 0;
    if (length == 1U) return 1;
    const char *part = path + 1;
    for (const char *cursor = part;; ++cursor) {
        unsigned char ch = (unsigned char)*cursor;
        if (ch && ch < 32U) return 0;
        if (ch == 127U || ch == '\\') return 0;
        if (ch && ch != '/') continue;
        size_t n = (size_t)(cursor - part);
        if (!n || (n == 1U && part[0] == '.') ||
            (n == 2U && part[0] == '.' && part[1] == '.')) return 0;
        if (!ch) return 1;
        part = cursor + 1;
    }
}

static inline const char *os_file_drag_basename(const char *path) {
    if (!path) return "";
    const char *slash = NULL;
    for (const char *cursor = path; *cursor; ++cursor)
        if (*cursor == '/') slash = cursor;
    return slash ? slash + 1 : path;
}

/* Build <directory>/<basename of source>.  Returns 0 on success. */
static inline int os_file_drag_destination(const char *source,
                                           const char *directory,
                                           char *output, size_t capacity) {
    if (!os_file_drag_path_valid(source) ||
        !os_file_drag_path_valid(directory) || !output || !capacity) return -1;
    const char *name = os_file_drag_basename(source);
    if (!os_file_drag_name_valid(name)) return -1;
    int written = 0;
    size_t directory_length = strlen(directory);
    if (directory_length == 1U && directory[0] == '/')
        written = snprintf(output, capacity, "/%s", name);
    else
        written = snprintf(output, capacity, "%s/%s", directory, name);
    return written > 0 && (size_t)written < capacity ? 0 : -1;
}

static inline int os_file_drag_same_directory(const char *source,
                                              const char *directory) {
    if (!source || !directory) return 0;
    const char *name = os_file_drag_basename(source);
    if (!name || name == source) return 0;
    size_t parent_length = (size_t)(name - source - 1);
    if (parent_length == 0) parent_length = 1U; /* source under "/" */
    if (strlen(directory) != parent_length) return 0;
    if (parent_length == 1U && source[0] == '/' && directory[0] == '/')
        return 1;
    return strncmp(source, directory, parent_length) == 0;
}

/* True when directory is the source folder itself or lives below it. */
static inline int os_file_drag_descendant(const char *source,
                                          const char *directory) {
    if (!source || !directory) return 0;
    size_t length = strlen(source);
    if (!strcmp(source, directory)) return 1;
    return !strncmp(directory, source, length) && directory[length] == '/';
}

/*
 * Classify one drop.  `destination_exists` must be true when the target
 * directory already contains an entry with the source basename; the policy is
 * always to report a conflict rather than overwrite.  `copy_requested` is the
 * Ctrl modifier.  A same-directory drop is a no-op even when the destination
 * "exists" because it is the source itself.
 */
static inline os_file_drag_action_t os_file_drag_classify(
    const char *source, const char *directory, int destination_exists,
    int copy_requested, int source_writable, int target_writable) {
    if (!os_file_drag_path_valid(source) ||
        !os_file_drag_path_valid(directory) ||
        !os_file_drag_name_valid(os_file_drag_basename(source)))
        return OS_FILE_DRAG_ACTION_INVALID;
    if (os_file_drag_descendant(source, directory))
        return OS_FILE_DRAG_ACTION_DESCENDANT;
    if (!source_writable || !target_writable)
        return OS_FILE_DRAG_ACTION_NOT_PERMITTED;
    if (os_file_drag_same_directory(source, directory))
        return OS_FILE_DRAG_ACTION_NO_OP;
    if (destination_exists) return OS_FILE_DRAG_ACTION_CONFLICT;
    return copy_requested ? OS_FILE_DRAG_ACTION_COPY : OS_FILE_DRAG_ACTION_MOVE;
}

#endif
