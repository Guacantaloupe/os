/*
 * Auto-ensure the Krita A2 software-rendering configuration.
 *
 * The GUI launcher calls this before starting Krita.  It is intentionally
 * line-preserving and idempotent:
 *   - every OpenGLRenderer key is normalized to "none";
 *   - if [General] has no such key, one is inserted;
 *   - a missing file is created with [General]/OpenGLRenderer=none;
 *   - the original file is backed up to <name>.os-raster-backup once, before
 *     the first rewrite.  If the backup cannot be written, the file is not
 *     modified.
 */

#include "linux_krita_raster_config.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define RASTER_KEY "OpenGLRenderer"
#define RASTER_VALUE "none"
#define LEGACY_KEY "useOpenGL"
#define LEGACY_VALUE "false"
#define BACKUP_SUFFIX ".os-raster-backup"
#define PATH_BUFFER 4096

struct text_buffer {
    char *data;
    size_t length;
    size_t capacity;
};

struct line_info {
    size_t content;
    size_t newline;
};

static int buffer_reserve(struct text_buffer *buffer, size_t extra)
{
    size_t needed;
    size_t capacity;
    char *next;

    if (extra > (size_t)-1 - buffer->length - 1) return -1;
    needed = buffer->length + extra + 1;
    if (needed <= buffer->capacity) return 0;
    capacity = buffer->capacity ? buffer->capacity : 256;
    while (capacity < needed) {
        if (capacity > (size_t)-1 / 2) return -1;
        capacity *= 2;
    }
    next = realloc(buffer->data, capacity);
    if (!next) return -1;
    buffer->data = next;
    buffer->capacity = capacity;
    return 0;
}

static int buffer_append(struct text_buffer *buffer, const char *data,
                         size_t length)
{
    if (buffer_reserve(buffer, length) != 0) return -1;
    if (length) memcpy(buffer->data + buffer->length, data, length);
    buffer->length += length;
    buffer->data[buffer->length] = '\0';
    return 0;
}

static void buffer_release(struct text_buffer *buffer)
{
    free(buffer->data);
    buffer->data = NULL;
    buffer->length = 0;
    buffer->capacity = 0;
}

static struct line_info line_lengths(const char *line, size_t remaining)
{
    struct line_info info;
    const char *newline = memchr(line, '\n', remaining);
    size_t total = newline ? (size_t)(newline - line) + 1 : remaining;

    info.newline = 0;
    info.content = total;
    if (info.content && line[info.content - 1] == '\n') {
        info.content--;
        info.newline++;
    }
    if (info.content && line[info.content - 1] == '\r') {
        info.content--;
        info.newline++;
    }
    return info;
}

static int section_kind(const char *line, size_t length, int *general)
{
    size_t start = 0;
    size_t end = length;

    while (start < end && (line[start] == ' ' || line[start] == '\t')) start++;
    while (end > start && (line[end - 1] == ' ' || line[end - 1] == '\t')) end--;
    if (end - start < 2 || line[start] != '[' || line[end - 1] != ']') return 0;
    *general = (end - start == 9 &&
                strncasecmp(line + start, "[General]", 9) == 0);
    return 1;
}

static int line_has_key(const char *line, size_t length, const char *key)
{
    size_t index = 0;
    size_t key_length = strlen(key);

    while (index < length && (line[index] == ' ' || line[index] == '\t'))
        index++;
    if (length - index < key_length) return 0;
    if (memcmp(line + index, key, key_length) != 0) return 0;
    index += key_length;
    while (index < length && (line[index] == ' ' || line[index] == '\t'))
        index++;
    return index < length && line[index] == '=';
}

static void analyze_general(const char *text, size_t length, int *has_general,
                            int *has_general_key)
{
    const char *cursor = text;
    const char *end = text + length;
    int in_general = 0;

    *has_general = 0;
    *has_general_key = 0;
    while (cursor < end) {
        struct line_info info = line_lengths(cursor, (size_t)(end - cursor));
        int general = 0;

        if (section_kind(cursor, info.content, &general)) {
            in_general = general;
            if (general) *has_general = 1;
        } else if (in_general && line_has_key(cursor, info.content, RASTER_KEY)) {
            *has_general_key = 1;
        }
        cursor += info.content + info.newline;
    }
}

static int has_crlf(const char *text, size_t length)
{
    size_t index;
    for (index = 0; index + 1 < length; ++index) {
        if (text[index] == '\r' && text[index + 1] == '\n') return 1;
    }
    return 0;
}

static int insert_general_key(char **text, size_t *length, int has_general)
{
    struct text_buffer output = {0};
    const char *newline = has_crlf(*text, *length) ? "\r\n" : "\n";
    size_t newline_length = strlen(newline);

    if (has_general) {
        const char *cursor = *text;
        const char *end = *text + *length;
        while (cursor < end) {
            struct line_info info =
                line_lengths(cursor, (size_t)(end - cursor));
            int general = 0;

            if (section_kind(cursor, info.content, &general) && general) {
                size_t header_length = info.content + info.newline;
                size_t prefix_length = (size_t)(cursor - *text) + header_length;

                if (buffer_append(&output, *text, prefix_length) != 0) goto fail;
                if (info.newline == 0 &&
                    buffer_append(&output, newline, newline_length) != 0)
                    goto fail;
                if (buffer_append(&output, RASTER_KEY "=" RASTER_VALUE,
                                  strlen(RASTER_KEY "=" RASTER_VALUE)) != 0)
                    goto fail;
                if (buffer_append(&output, newline, newline_length) != 0)
                    goto fail;
                if (buffer_append(&output, *text + prefix_length,
                                  *length - prefix_length) != 0)
                    goto fail;
                free(*text);
                *text = output.data;
                *length = output.length;
                return 0;
            }
            cursor += info.content + info.newline;
        }
    }

    if (buffer_append(&output, *text, *length) != 0) goto fail;
    if (*length && (*text)[*length - 1] != '\n' &&
        buffer_append(&output, newline, newline_length) != 0)
        goto fail;
    if (buffer_append(&output, "[General]", 9) != 0 ||
        buffer_append(&output, newline, newline_length) != 0 ||
        buffer_append(&output, RASTER_KEY "=" RASTER_VALUE,
                      strlen(RASTER_KEY "=" RASTER_VALUE)) != 0 ||
        buffer_append(&output, newline, newline_length) != 0)
        goto fail;
    free(*text);
    *text = output.data;
    *length = output.length;
    return 0;

fail:
    buffer_release(&output);
    return -1;
}

static int transform_text(const char *text, size_t length, char **result,
                          size_t *result_length, int *changed)
{
    struct text_buffer output = {0};
    const char *cursor = text;
    const char *end = text + length;
    int has_general = 0;
    int has_general_key = 0;

    analyze_general(text, length, &has_general, &has_general_key);
    while (cursor < end) {
        struct line_info info = line_lengths(cursor, (size_t)(end - cursor));
        int general = 0;
        int is_section = section_kind(cursor, info.content, &general);

        if (!is_section && line_has_key(cursor, info.content, RASTER_KEY)) {
            if (buffer_append(&output, RASTER_KEY "=" RASTER_VALUE,
                              strlen(RASTER_KEY "=" RASTER_VALUE)) != 0 ||
                buffer_append(&output, cursor + info.content, info.newline) != 0)
                goto fail;
        } else if (!is_section &&
                   line_has_key(cursor, info.content, LEGACY_KEY)) {
            if (buffer_append(&output, LEGACY_KEY "=" LEGACY_VALUE,
                              strlen(LEGACY_KEY "=" LEGACY_VALUE)) != 0 ||
                buffer_append(&output, cursor + info.content, info.newline) != 0)
                goto fail;
        } else if (buffer_append(&output, cursor,
                                 info.content + info.newline) != 0) {
            goto fail;
        }
        cursor += info.content + info.newline;
    }

    if (!has_general_key) {
        char *data = output.data;
        size_t length_out = output.length;
        output.data = NULL;
        output.length = 0;
        output.capacity = 0;
        if (insert_general_key(&data, &length_out, has_general) != 0) {
            free(data);
            return -1;
        }
        output.data = data;
        output.length = length_out;
        output.capacity = length_out + 1;
    }

    *changed = !(output.length == length &&
                 memcmp(output.data ? output.data : "", text, length) == 0);
    *result = output.data;
    *result_length = output.length;
    return 0;

fail:
    buffer_release(&output);
    return -1;
}

static int read_file(const char *path, char **data, size_t *length,
                     int *exists, struct stat *metadata)
{
    int descriptor;
    int saved_errno;
    char *buffer = NULL;
    size_t capacity = 0;
    size_t used = 0;

    *data = NULL;
    *length = 0;
    *exists = 0;
    descriptor = open(path, O_RDONLY);
    if (descriptor < 0) {
        if (errno == ENOENT) return 0;
        printf("linux-krita: raster-config open %s failed: %s\n", path,
               strerror(errno));
        return -1;
    }
    if (fstat(descriptor, metadata) != 0) {
        saved_errno = errno;
        close(descriptor);
        printf("linux-krita: raster-config stat %s failed: %s\n", path,
               strerror(saved_errno));
        return -1;
    }
    if (!S_ISREG(metadata->st_mode)) {
        close(descriptor);
        printf("linux-krita: raster-config %s is not a regular file\n", path);
        return -1;
    }
    capacity = metadata->st_size > 0 ? (size_t)metadata->st_size + 1 : 64;
    buffer = malloc(capacity);
    if (!buffer) {
        close(descriptor);
        printf("linux-krita: raster-config out of memory for %s\n", path);
        return -1;
    }
    for (;;) {
        ssize_t count;
        if (used + 1 >= capacity) {
            size_t next_capacity = capacity * 2;
            char *next;
            if (next_capacity < capacity) {
                free(buffer);
                close(descriptor);
                printf("linux-krita: raster-config size overflow for %s\n",
                       path);
                return -1;
            }
            next = realloc(buffer, next_capacity);
            if (!next) {
                free(buffer);
                close(descriptor);
                printf("linux-krita: raster-config out of memory for %s\n",
                       path);
                return -1;
            }
            buffer = next;
            capacity = next_capacity;
        }
        count = read(descriptor, buffer + used, capacity - used - 1);
        if (count < 0) {
            if (errno == EINTR) continue;
            saved_errno = errno;
            free(buffer);
            close(descriptor);
            printf("linux-krita: raster-config read %s failed: %s\n", path,
                   strerror(saved_errno));
            return -1;
        }
        if (count == 0) break;
        used += (size_t)count;
    }
    close(descriptor);
    buffer[used] = '\0';
    *data = buffer;
    *length = used;
    *exists = 1;
    return 0;
}

static int write_atomic(const char *path, const char *data, size_t length,
                        mode_t mode, uid_t uid, gid_t gid)
{
    char temporary[PATH_BUFFER];
    int descriptor;
    size_t offset = 0;
    int result = -1;
    int saved_errno = 0;

    if (snprintf(temporary, sizeof(temporary), "%s.os-raster-tmp.%ld", path,
                 (long)getpid()) >= (int)sizeof(temporary)) {
        printf("linux-krita: raster-config path too long: %s\n", path);
        return -1;
    }
    descriptor = open(temporary, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (descriptor < 0) {
        printf("linux-krita: raster-config create %s failed: %s\n", temporary,
               strerror(errno));
        return -1;
    }
    while (offset < length) {
        ssize_t count = write(descriptor, data + offset, length - offset);
        if (count < 0) {
            if (errno == EINTR) continue;
            saved_errno = errno;
            goto done;
        }
        offset += (size_t)count;
    }
    if (fsync(descriptor) != 0) {
        saved_errno = errno;
        goto done;
    }
    if (fchmod(descriptor, mode) != 0) {
        saved_errno = errno;
        goto done;
    }
    if (fchown(descriptor, uid, gid) != 0 && errno != EPERM) {
        saved_errno = errno;
        goto done;
    }
    if (close(descriptor) != 0) {
        descriptor = -1;
        saved_errno = errno;
        goto done;
    }
    descriptor = -1;
    if (rename(temporary, path) != 0) {
        saved_errno = errno;
        goto done;
    }
    result = 0;

done:
    if (descriptor >= 0) close(descriptor);
    if (result != 0) {
        unlink(temporary);
        if (saved_errno)
            printf("linux-krita: raster-config write %s failed: %s\n", path,
                   strerror(saved_errno));
    }
    return result;
}

static int make_backup(const char *path, const char *data, size_t length,
                       mode_t mode)
{
    char backup[PATH_BUFFER];
    int descriptor;
    size_t offset = 0;

    if (snprintf(backup, sizeof(backup), "%s" BACKUP_SUFFIX, path) >=
        (int)sizeof(backup)) {
        printf("linux-krita: raster-config backup path too long: %s\n", path);
        return -1;
    }
    if (access(backup, F_OK) == 0) return 0;
    descriptor = open(backup, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (descriptor < 0) {
        printf("linux-krita: raster-config backup %s failed: %s\n", backup,
               strerror(errno));
        return -1;
    }
    while (offset < length) {
        ssize_t count = write(descriptor, data + offset, length - offset);
        if (count < 0) {
            if (errno == EINTR) continue;
            printf("linux-krita: raster-config backup write %s failed: %s\n",
                   backup, strerror(errno));
            close(descriptor);
            return -1;
        }
        offset += (size_t)count;
    }
    {
        int failed = 0;
        if (fsync(descriptor) != 0) failed = 1;
        if (fchmod(descriptor, mode) != 0) failed = 1;
        if (close(descriptor) != 0) failed = 1;
        if (failed) {
            printf("linux-krita: raster-config backup finalize %s failed: %s\n",
                   backup, strerror(errno));
            return -1;
        }
    }
    printf("linux-krita: raster-config backup=%s\n", backup);
    return 0;
}

static int ensure_file(const char *directory, const char *name)
{
    char path[PATH_BUFFER];
    char *text = NULL;
    char *updated = NULL;
    size_t length = 0;
    size_t updated_length = 0;
    struct stat metadata;
    int exists = 0;
    int changed = 0;
    int result = -1;

    if (snprintf(path, sizeof(path), "%s/%s", directory, name) >=
        (int)sizeof(path)) {
        printf("linux-krita: raster-config path too long for %s\n", name);
        return -1;
    }
    if (read_file(path, &text, &length, &exists, &metadata) != 0) return -1;
    if (!exists) {
        static const char initial[] = "[General]\n" "OpenGLRenderer=none\n";
        if (write_atomic(path, initial, sizeof(initial) - 1, 0644, getuid(),
                         getgid()) != 0)
            return -1;
        printf("linux-krita: raster-config %s created\n", name);
        return 0;
    }
    if (transform_text(text, length, &updated, &updated_length, &changed) != 0) {
        free(text);
        printf("linux-krita: raster-config %s transform failed\n", name);
        return -1;
    }
    if (!changed) {
        printf("linux-krita: raster-config %s unchanged\n", name);
        result = 0;
        goto done;
    }
    if (make_backup(path, text, length, metadata.st_mode & 07777) != 0)
        goto done;
    if (write_atomic(path, updated, updated_length, metadata.st_mode & 07777,
                     metadata.st_uid, metadata.st_gid) != 0)
        goto done;
    printf("linux-krita: raster-config %s changed to OpenGLRenderer=%s\n", name,
           RASTER_VALUE);
    result = 0;

done:
    free(text);
    free(updated);
    return result;
}

int krita_ensure_raster_config(const char *config_dir)
{
    if (!config_dir || !config_dir[0]) return -1;
    if (ensure_file(config_dir, "kritadisplayrc") != 0) return -1;
    if (ensure_file(config_dir, "kritarc") != 0) return -1;
    return 0;
}
