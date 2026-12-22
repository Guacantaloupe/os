#define _GNU_SOURCE

#include "desktop_zip.h"
#include "zlib.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CREATE_ENTRIES_MAX 256U
#define CREATE_NAME_MAX 255U
#define CREATE_DEPTH_MAX 32U
#define CREATE_PATH_MAX 1024U
#define CREATE_FILE_MAX (64U * 1024U * 1024U)
#define CREATE_TOTAL_MAX (128U * 1024U * 1024U)
#define CREATE_CHUNK 16384U
#define CREATE_UTF8_FLAG 0x0800U

typedef struct {
    char name[CREATE_NAME_MAX + 1U];
    uint32_t crc, compressed, expanded, offset;
    uint16_t method, length;
    int directory;
} create_entry_t;

typedef struct {
    int output;
    const int *cancel;
    uint32_t count, total, offset;
    create_entry_t entries[CREATE_ENTRIES_MAX];
    unsigned char input[CREATE_CHUNK], output_buffer[CREATE_CHUNK];
} create_state_t;

static void put16(unsigned char *p, uint16_t value) {
    p[0] = (unsigned char)value;
    p[1] = (unsigned char)(value >> 8);
}

static void put32(unsigned char *p, uint32_t value) {
    put16(p, (uint16_t)value);
    put16(p + 2, (uint16_t)(value >> 16));
}

static int create_cancelled(const create_state_t *state) {
    if (!state->cancel || !__atomic_load_n(state->cancel, __ATOMIC_ACQUIRE))
        return 0;
    errno = ECANCELED;
    return 1;
}

static int create_write(int fd, const void *data, size_t length) {
    const unsigned char *p = data;
    while (length) {
        ssize_t n = write(fd, p, length);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { if (!n) errno = EIO; return -1; }
        p += n;
        length -= (size_t)n;
    }
    return 0;
}

static int create_append(create_state_t *state, const void *data, size_t length) {
    if (length > UINT32_MAX - state->offset) { errno = EFBIG; return -1; }
    if (create_write(state->output, data, length) != 0) return -1;
    state->offset += (uint32_t)length;
    return 0;
}

/* Reject malformed UTF-8 before setting the ZIP UTF-8 flag. */
static int create_name_valid(const char *name) {
    size_t length = strlen(name);
    if (!os_zip_member_path_valid((const unsigned char *)name, length)) return 0;
    const unsigned char *p = (const unsigned char *)name;
    for (size_t i = 0; i < length;) {
        unsigned char a = p[i++];
        if (a < 0x80U) continue;
        unsigned count;
        uint32_t value, minimum;
        if (a >= 0xc2U && a <= 0xdfU) { count = 1; value = a & 31U; minimum = 0x80U; }
        else if (a >= 0xe0U && a <= 0xefU) { count = 2; value = a & 15U; minimum = 0x800U; }
        else if (a >= 0xf0U && a <= 0xf4U) { count = 3; value = a & 7U; minimum = 0x10000U; }
        else return 0;
        if (count > length - i) return 0;
        while (count--) {
            unsigned char b = p[i++];
            if ((b & 0xc0U) != 0x80U) return 0;
            value = (value << 6) | (b & 63U);
        }
        if (value < minimum || value > 0x10ffffU ||
            (value >= 0xd800U && value <= 0xdfffU)) return 0;
    }
    return 1;
}

/* Walk from an authorized home directory without following parent symlinks. */
static int create_open_parent(const char *source, char leaf[CREATE_NAME_MAX + 1U]) {
    if (!source || source[0] != '/' || !source[1] ||
        strlen(source) >= CREATE_PATH_MAX || strstr(source, "//")) {
        errno = EINVAL; return -1;
    }
    const char *roots[] = {"/data/home", "/ext/home"};
    const char *root = NULL;
    for (size_t i = 0; i < sizeof(roots) / sizeof(roots[0]); ++i) {
        size_t n = strlen(roots[i]);
        if (!strncmp(source, roots[i], n) && source[n] == '/') {
            root = roots[i];
            break;
        }
    }
    if (!root) { errno = EACCES; return -1; }
    const char *relative = source + strlen(root) + 1U;
    if (!strncmp(relative, ".os-trash", 9U) &&
        (!relative[9] || relative[9] == '/')) { errno = EACCES; return -1; }
    char path[CREATE_PATH_MAX];
    memcpy(path, relative, strlen(relative) + 1U);
    char *last = strrchr(path, '/');
    char *name = last ? last + 1 : path;
    if (!*name || strlen(name) > CREATE_NAME_MAX || !create_name_valid(name) ||
        !strcmp(name, ".os-trash")) { errno = EINVAL; return -1; }
    memcpy(leaf, name, strlen(name) + 1U);
    int fd = open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0 || !last) return fd;
    *last = '\0';
    char *part = path;
    while (*part) {
        char *slash = strchr(part, '/');
        if (slash) *slash = '\0';
        if (!create_name_valid(part)) { close(fd); errno = EINVAL; return -1; }
        int next = openat(fd, part, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        int error = errno;
        close(fd);
        if (next < 0) { errno = error; return -1; }
        fd = next;
        if (!slash) break;
        part = slash + 1;
    }
    return fd;
}

static int create_local_header(create_state_t *state, create_entry_t *entry) {
    unsigned char header[30] = {0};
    put32(header, 0x04034b50U);
    put16(header + 4, 20U);
    put16(header + 6, CREATE_UTF8_FLAG);
    put16(header + 8, entry->method);
    put16(header + 12, 0x21U);
    put16(header + 26, entry->length);
    return create_append(state, header, sizeof(header)) ||
        create_append(state, entry->name, entry->length) ? -1 : 0;
}

static int create_patch_header(create_state_t *state, const create_entry_t *entry) {
    unsigned char fields[12];
    put32(fields, entry->crc);
    put32(fields + 4, entry->compressed);
    put32(fields + 8, entry->expanded);
    if (lseek(state->output, (off_t)entry->offset + 14, SEEK_SET) < 0 ||
        create_write(state->output, fields, sizeof(fields)) != 0 ||
        lseek(state->output, (off_t)state->offset, SEEK_SET) < 0) return -1;
    return 0;
}

static int create_file_data(create_state_t *state, create_entry_t *entry,
                            int fd, const struct stat *before) {
    if (before->st_size < 0 || (uint64_t)before->st_size > CREATE_FILE_MAX ||
        (uint64_t)before->st_size > CREATE_TOTAL_MAX - state->total) {
        errno = EFBIG; return -1;
    }
    z_stream stream;
    memset(&stream, 0, sizeof(stream));
    if (deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS,
                     8, Z_DEFAULT_STRATEGY) != Z_OK) { errno = ENOMEM; return -1; }
    uint32_t start = state->offset;
    uLong checksum = crc32(0L, Z_NULL, 0);
    int result = -1;
    for (;;) {
        if (create_cancelled(state)) break;
        ssize_t n = read(fd, state->input, sizeof(state->input));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) break;
        if ((uint64_t)n > CREATE_FILE_MAX - entry->expanded ||
            (uint64_t)n > CREATE_TOTAL_MAX - state->total) {
            errno = EFBIG; break;
        }
        entry->expanded += (uint32_t)n;
        state->total += (uint32_t)n;
        checksum = crc32(checksum, state->input, (uInt)n);
        stream.next_in = state->input;
        stream.avail_in = (uInt)n;
        int flush = n ? Z_NO_FLUSH : Z_FINISH, status;
        do {
            if (create_cancelled(state)) goto finished;
            stream.next_out = state->output_buffer;
            stream.avail_out = sizeof(state->output_buffer);
            status = deflate(&stream, flush);
            if (status != Z_OK && status != Z_STREAM_END) {
                errno = EIO; goto finished;
            }
            size_t produced = sizeof(state->output_buffer) - stream.avail_out;
            if (create_append(state, state->output_buffer, produced) != 0) goto finished;
        } while (stream.avail_in || (flush == Z_FINISH && status != Z_STREAM_END));
        if (!n) {
            struct stat after;
            if (entry->expanded != (uint64_t)before->st_size || fstat(fd, &after) != 0 ||
                after.st_size != before->st_size || after.st_mtime != before->st_mtime) {
                errno = ESTALE; break;
            }
            entry->crc = (uint32_t)checksum;
            entry->compressed = state->offset - start;
            result = 0;
            break;
        }
    }
finished:
    {
        int error = errno;
        (void)deflateEnd(&stream);
        errno = error;
    }
    return result;
}

/* Consumes fd on every path. */
static int create_node(create_state_t *state, int fd, const char *name, unsigned depth) {
    struct stat info;
    int result = -1;
    if (create_cancelled(state)) goto done;
    if (depth > CREATE_DEPTH_MAX || state->count >= CREATE_ENTRIES_MAX) {
        errno = E2BIG; goto done;
    }
    if (fstat(fd, &info) != 0) goto done;
    if (!S_ISREG(info.st_mode) && !S_ISDIR(info.st_mode)) {
        errno = ENOTSUP; goto done;
    }
    size_t length = strlen(name);
    int directory = S_ISDIR(info.st_mode);
    if (length + (unsigned)directory > CREATE_NAME_MAX || !create_name_valid(name)) {
        errno = EINVAL; goto done;
    }
    create_entry_t *entry = &state->entries[state->count++];
    memcpy(entry->name, name, length);
    if (directory) entry->name[length++] = '/';
    entry->name[length] = '\0';
    entry->length = (uint16_t)length;
    entry->directory = directory;
    entry->method = directory ? 0U : 8U;
    entry->offset = state->offset;
    if (create_local_header(state, entry) != 0) goto done;
    if (!directory) {
        if (create_file_data(state, entry, fd, &info) != 0 ||
            create_patch_header(state, entry) != 0) goto done;
        result = 0;
    } else {
        DIR *dir = fdopendir(fd);
        if (!dir) goto done;
        fd = -1;
        result = 0;
        for (;;) {
            if (create_cancelled(state)) { result = -1; break; }
            errno = 0;
            struct dirent *child = readdir(dir);
            if (!child) { if (errno) result = -1; break; }
            if (!strcmp(child->d_name, ".") || !strcmp(child->d_name, "..")) continue;
            char nested[CREATE_NAME_MAX + 1U];
            int n = snprintf(nested, sizeof(nested), "%s/%s", name, child->d_name);
            if (n < 0 || (size_t)n >= sizeof(nested) || !create_name_valid(nested)) {
                errno = EINVAL; result = -1; break;
            }
            int child_fd = openat(dirfd(dir), child->d_name,
                O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
            if (child_fd < 0 || create_node(state, child_fd, nested, depth + 1U) != 0) {
                result = -1; break;
            }
        }
        int error = errno;
        if (closedir(dir) != 0 && !result) { result = -1; error = errno; }
        errno = error;
    }
done:
    {
        int error = errno;
        if (fd >= 0 && close(fd) != 0 && !result) { result = -1; error = errno; }
        errno = error;
    }
    return result;
}

static int create_directory(create_state_t *state) {
    uint32_t start = state->offset;
    for (uint32_t i = 0; i < state->count; ++i) {
        if (create_cancelled(state)) return -1;
        const create_entry_t *entry = &state->entries[i];
        unsigned char header[46] = {0};
        put32(header, 0x02014b50U);
        put16(header + 4, 20U);
        put16(header + 6, 20U);
        put16(header + 8, CREATE_UTF8_FLAG);
        put16(header + 10, entry->method);
        put16(header + 14, 0x21U);
        put32(header + 16, entry->crc);
        put32(header + 20, entry->compressed);
        put32(header + 24, entry->expanded);
        put16(header + 28, entry->length);
        if (entry->directory) put32(header + 38, 0x10U);
        put32(header + 42, entry->offset);
        if (create_append(state, header, sizeof(header)) != 0 ||
            create_append(state, entry->name, entry->length) != 0) return -1;
    }
    unsigned char end[22] = {0};
    put32(end, 0x06054b50U);
    put16(end + 8, (uint16_t)state->count);
    put16(end + 10, (uint16_t)state->count);
    put32(end + 12, state->offset - start);
    put32(end + 16, start);
    return create_append(state, end, sizeof(end));
}

int os_zip_create_archive(const char *source, const char *destination,
                          const int *cancel_requested, int *cleanup_failed) {
    char leaf[CREATE_NAME_MAX + 1U], stage[64] = {0};
    struct stat identity, current;
    int parent = -1, output = -1, created = 0, identified = 0, result = -1;
    create_state_t *state = NULL;
    if (cleanup_failed) *cleanup_failed = 0;
    if (!destination || strchr(destination, '/') || strlen(destination) > CREATE_NAME_MAX ||
        !create_name_valid(destination) || !strcmp(destination, ".os-trash")) {
        errno = EINVAL; return -1;
    }
    parent = create_open_parent(source, leaf);
    if (parent < 0) goto done;
    if (!strcmp(leaf, destination)) { errno = EINVAL; goto done; }
    if (fstatat(parent, destination, &current, AT_SYMLINK_NOFOLLOW) == 0) {
        errno = EEXIST; goto done;
    }
    if (errno != ENOENT) goto done;
    state = calloc(1, sizeof(*state));
    if (!state) { errno = ENOMEM; goto done; }
    state->cancel = cancel_requested;
    if (create_cancelled(state)) goto done;
    for (unsigned i = 0; i < 64U; ++i) {
        snprintf(stage, sizeof(stage), ".os-zip-create-%u-%u", (unsigned)getpid(), i);
        if (!strcmp(stage, destination)) continue;
        output = openat(parent, stage,
            O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (output >= 0) { created = 1; break; }
        if (errno != EEXIST) goto done;
    }
    if (output < 0) goto done;
    if (fstat(output, &identity) != 0) goto done;
    identified = 1;
    state->output = output;
    int input = openat(parent, leaf, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (input < 0 || create_node(state, input, leaf, 0U) != 0 ||
        create_directory(state) != 0 || fsync(output) != 0) goto done;
    if (fstatat(parent, stage, &current, AT_SYMLINK_NOFOLLOW) != 0 ||
        current.st_dev != identity.st_dev || current.st_ino != identity.st_ino ||
        !S_ISREG(current.st_mode)) { errno = ESTALE; goto done; }
    if (create_cancelled(state)) goto done;
    result = renameat2(parent, stage, parent, destination, 1U);
    if (!result) created = 0;
done:
    {
        int error = errno;
        if (created) {
            int clean = identified &&
                fstatat(parent, stage, &current, AT_SYMLINK_NOFOLLOW) == 0 &&
                current.st_dev == identity.st_dev && current.st_ino == identity.st_ino &&
                S_ISREG(current.st_mode) && unlinkat(parent, stage, 0) == 0;
            if (!clean && cleanup_failed) *cleanup_failed = 1;
        }
        if (output >= 0) close(output);
        if (parent >= 0) close(parent);
        free(state);
        errno = error;
    }
    return result;
}
