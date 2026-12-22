#define _GNU_SOURCE
#include "desktop_zip.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "zlib.h"

#define ZIP_ENTRIES_MAX 256U
#define ZIP_DIRECTORY_MAX (1024U * 1024U)
#define ZIP_FILE_MAX (64U * 1024U * 1024U)
#define ZIP_TOTAL_MAX (128U * 1024U * 1024U)
#define ZIP_ARCHIVE_MAX (512ULL * 1024U * 1024U)
#define ZIP_NAME_MAX 255U
#define ZIP_DEPTH_MAX 32U
#define ZIP_CHUNK 16384U

static int zip_cancelled(const int *cancel_requested) {
    if (!cancel_requested || !__atomic_load_n(cancel_requested, __ATOMIC_ACQUIRE))
        return 0;
    errno = ECANCELED;
    return 1;
}

static uint16_t zip_u16(const unsigned char *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t zip_u32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
        ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int os_zip_member_path_valid(const unsigned char *name, size_t length) {
    size_t component = 0, depth = 0;
    if (!name || !length || length > ZIP_NAME_MAX || name[0] == '/') return 0;
    for (size_t i = 0; i <= length; ++i) {
        unsigned char ch = i < length ? name[i] : '/';
        if (i < length && (ch < 32U || ch == 127U || ch == '\\' || ch == ':'))
            return 0;
        if (ch != '/') continue;
        size_t n = i - component;
        if (!n) return i == length && i > 0 && name[i - 1U] == '/';
        if ((n == 1U && name[component] == '.') ||
            (n == 2U && name[component] == '.' && name[component + 1U] == '.') ||
            ++depth > ZIP_DEPTH_MAX) return 0;
        component = i + 1U;
    }
    return 1;
}

static int zip_leaf_valid(const char *name) {
    return name && !strchr(name, '/') && strlen(name) <= ZIP_NAME_MAX &&
        os_zip_member_path_valid((const unsigned char *)name, strlen(name)) &&
        strcmp(name, ".os-trash") != 0;
}

static int zip_read_at(int fd, uint64_t offset, void *buffer, size_t length) {
    if (offset > INT64_MAX || lseek(fd, (off_t)offset, SEEK_SET) != (off_t)offset)
        return -1;
    unsigned char *p = buffer;
    while (length) {
        ssize_t n = read(fd, p, length);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { if (!n) errno = EINVAL; return -1; }
        p += n;
        length -= (size_t)n;
    }
    return 0;
}

static int zip_write(int fd, const unsigned char *p, size_t length) {
    while (length) {
        ssize_t n = write(fd, p, length);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { if (!n) errno = EIO; return -1; }
        p += n;
        length -= (size_t)n;
    }
    return 0;
}

/* All components are walked through directory descriptors without following
 * symlinks. The final component is returned separately. */
static int zip_parent(int root, char *name, char **leaf) {
    int fd = openat(root, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return -1;
    char *part = name, *slash;
    while ((slash = strchr(part, '/')) != NULL) {
        *slash = '\0';
        if (mkdirat(fd, part, 0700) != 0 && errno != EEXIST) {
            int error = errno; close(fd); errno = error; return -1;
        }
        int next = openat(fd, part, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        int error = errno;
        close(fd);
        if (next < 0) { errno = error; return -1; }
        fd = next;
        part = slash + 1;
    }
    *leaf = part;
    return fd;
}

static int zip_remove_contents(int fd, unsigned depth);

static int zip_remove_tree(int parent, const char *name, unsigned depth) {
    if (depth > ZIP_DEPTH_MAX + 1U) { errno = ELOOP; return -1; }
    int fd = openat(parent, name, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        if (errno == ENOTDIR || errno == ELOOP) return unlinkat(parent, name, 0);
        return -1;
    }
    int result = zip_remove_contents(fd, depth);
    int error = errno;
    close(fd);
    if (!result) { result = unlinkat(parent, name, AT_REMOVEDIR); error = errno; }
    errno = error;
    return result;
}

static int zip_remove_contents(int fd, unsigned depth) {
    int scan = openat(fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (scan < 0) return -1;
    DIR *dir = fdopendir(scan);
    if (!dir) { int error = errno; close(scan); errno = error; return -1; }
    int result = 0;
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) { if (errno) result = -1; break; }
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        if (zip_remove_tree(fd, entry->d_name, depth + 1U) != 0) {
            result = -1; break;
        }
    }
    int error = errno;
    if (closedir(dir) != 0 && !result) { result = -1; error = errno; }
    errno = error;
    return result;
}

static int zip_payload(int input, uint64_t offset, uint32_t compressed,
                       uint32_t expanded, uint16_t method, uint32_t expected_crc,
                       int output, const int *cancel_requested) {
    unsigned char in[ZIP_CHUNK], out[ZIP_CHUNK];
    uint32_t remaining = compressed, produced = 0;
    uLong checksum = crc32(0L, Z_NULL, 0);
    z_stream stream;
    memset(&stream, 0, sizeof(stream));
    int initialized = 0, result = -1;
    if (method == 8U) {
        if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) { errno = ENOMEM; return -1; }
        initialized = 1;
    }
    while (remaining || (initialized && stream.avail_in)) {
        if (zip_cancelled(cancel_requested)) goto done;
        size_t count;
        if (!initialized || !stream.avail_in) {
            uint32_t take = remaining < ZIP_CHUNK ? remaining : ZIP_CHUNK;
            if (!take || zip_read_at(input, offset, in, take) != 0) goto done;
            offset += take;
            remaining -= take;
            if (initialized) { stream.next_in = in; stream.avail_in = take; }
            else {
                count = take;
                if (count > expanded - produced) { errno = EINVAL; goto done; }
                checksum = crc32(checksum, in, (uInt)count);
                if (output >= 0 && zip_write(output, in, count) != 0) goto done;
                produced += (uint32_t)count;
                continue;
            }
        }
        stream.next_out = out;
        stream.avail_out = sizeof(out);
        int status = inflate(&stream, Z_NO_FLUSH);
        count = sizeof(out) - stream.avail_out;
        if (count > expanded - produced) { errno = EINVAL; goto done; }
        checksum = crc32(checksum, out, (uInt)count);
        if (output >= 0 && zip_write(output, out, count) != 0) goto done;
        produced += (uint32_t)count;
        if (status == Z_STREAM_END) {
            if (remaining || stream.avail_in) { errno = EINVAL; goto done; }
            goto verify;
        }
        if (status != Z_OK || (!count && !stream.avail_in && !remaining)) {
            errno = EINVAL; goto done;
        }
        /* A full output buffer can leave pending output even after all input
         * has been consumed. Feed the inflater again before declaring EOF. */
        while (!stream.avail_in && !remaining && !stream.avail_out) {
            if (zip_cancelled(cancel_requested)) goto done;
            stream.next_out = out;
            stream.avail_out = sizeof(out);
            status = inflate(&stream, Z_NO_FLUSH);
            count = sizeof(out) - stream.avail_out;
            if (count > expanded - produced) { errno = EINVAL; goto done; }
            checksum = crc32(checksum, out, (uInt)count);
            if (output >= 0 && zip_write(output, out, count) != 0) goto done;
            produced += (uint32_t)count;
            if (status == Z_STREAM_END) goto verify;
            if (status != Z_OK) { errno = EINVAL; goto done; }
        }
    }
    if (initialized) { errno = EINVAL; goto done; }
verify:
    if (produced != expanded || (uint32_t)checksum != expected_crc) {
        errno = EINVAL; goto done;
    }
    result = 0;
done:
    if (initialized) (void)inflateEnd(&stream);
    return result;
}

static int zip_extract_entry(int input, int root, uint64_t central,
                             const unsigned char header[46], const char *original,
                             uint64_t *total, const int *cancel_requested) {
    uint16_t flags = zip_u16(header + 8), method = zip_u16(header + 10);
    uint32_t crc = zip_u32(header + 16), compressed = zip_u32(header + 20);
    uint32_t expanded = zip_u32(header + 24), local = zip_u32(header + 42);
    uint32_t attrs = zip_u32(header + 38);
    size_t length = strlen(original);
    int directory = original[length - 1U] == '/';
    uint16_t type = (uint16_t)((attrs >> 16) & 0170000U);
    uint16_t allowed = (uint16_t)(0x0808U | (method == 8U ? 0x0006U : 0U));
    if ((flags & ~allowed) || (method != 0U && method != 8U) ||
        zip_u16(header + 34) || expanded > ZIP_FILE_MAX ||
        *total + expanded > ZIP_TOTAL_MAX ||
        ((zip_u16(header + 4) >> 8) == 3U && type &&
         type != (directory ? 0040000U : 0100000U)) ||
        (directory && (expanded || crc))) {
        errno = EINVAL; return -1;
    }
    unsigned char local_header[30], local_name[ZIP_NAME_MAX];
    if ((uint64_t)local + sizeof(local_header) > central ||
        zip_read_at(input, local, local_header, sizeof(local_header)) != 0 ||
        zip_u32(local_header) != 0x04034b50U ||
        zip_u16(local_header + 6) != flags || zip_u16(local_header + 8) != method ||
        zip_u16(local_header + 26) != length ||
        (!(flags & 8U) && (zip_u32(local_header + 14) != crc ||
          zip_u32(local_header + 18) != compressed ||
          zip_u32(local_header + 22) != expanded))) {
        errno = EINVAL; return -1;
    }
    uint64_t name_offset = (uint64_t)local + sizeof(local_header);
    uint64_t data_offset = name_offset + length + zip_u16(local_header + 28);
    if (data_offset > central || compressed > central - data_offset ||
        zip_read_at(input, name_offset, local_name, length) != 0 ||
        memcmp(local_name, original, length)) { errno = EINVAL; return -1; }
    char name[ZIP_NAME_MAX + 1U];
    memcpy(name, original, length + 1U);
    if (directory) name[--length] = '\0';
    char *leaf;
    int parent = zip_parent(root, name, &leaf), output = -1, result = -1;
    if (parent < 0) return -1;
    if (directory) {
        if (mkdirat(parent, leaf, 0700) != 0 && errno != EEXIST) goto done;
        int fd = openat(parent, leaf, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0) goto done;
        close(fd);
    } else {
        output = openat(parent, leaf,
            O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (output < 0) goto done;
    }
    if (zip_payload(input, data_offset, compressed, expanded, method, crc, output,
                    cancel_requested) != 0 ||
        (output >= 0 && fsync(output) != 0)) goto done;
    result = 0;
    *total += expanded;
done:
    {
        int error = errno;
        if (output >= 0 && close(output) != 0 && !result) { result = -1; error = errno; }
        close(parent);
        errno = error;
    }
    return result;
}

int os_zip_extract_archive(const char *archive, const char *parent_path,
                           const char *destination, const int *cancel_requested,
                           int *cleanup_failed) {
    int input = -1, parent = -1, stage = -1, result = -1, created = 0;
    int stage_identified = 0, stage_verified = 0;
    unsigned char *tail = NULL;
    char stage_name[64] = {0};
    struct stat st, stage_stat;
    uint64_t total = 0;
    if (cleanup_failed) *cleanup_failed = 0;
    if (!archive || !parent_path || !zip_leaf_valid(destination)) {
        errno = EINVAL; return -1;
    }
    if (zip_cancelled(cancel_requested)) return -1;
    input = open(archive, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (input < 0) goto done;
    if (fstat(input, &st) != 0) goto done;
    if (!S_ISREG(st.st_mode) || st.st_size < 22 ||
        (uint64_t)st.st_size > ZIP_ARCHIVE_MAX) { errno = EINVAL; goto done; }
    size_t tail_size = (uint64_t)st.st_size < 65557U ? (size_t)st.st_size : 65557U;
    tail = malloc(tail_size);
    if (!tail) { errno = ENOMEM; goto done; }
    if (zip_read_at(input, (uint64_t)st.st_size - tail_size, tail, tail_size) != 0)
        goto done;
    size_t end = tail_size - 22U;
    while (zip_u32(tail + end) != 0x06054b50U ||
           end + 22U + zip_u16(tail + end + 20) != tail_size) {
        if (!end) { errno = EINVAL; goto done; }
        --end;
    }
    const unsigned char *eocd = tail + end;
    uint16_t entries = zip_u16(eocd + 10);
    uint32_t directory_size = zip_u32(eocd + 12), directory = zip_u32(eocd + 16);
    uint64_t eocd_offset = (uint64_t)st.st_size - tail_size + end;
    if (zip_u16(eocd + 4) || zip_u16(eocd + 6) || zip_u16(eocd + 8) != entries ||
        entries > ZIP_ENTRIES_MAX || directory_size > ZIP_DIRECTORY_MAX ||
        (uint64_t)directory + directory_size != eocd_offset) {
        errno = EINVAL; goto done;
    }
    parent = open(parent_path, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (parent < 0) goto done;
    struct stat existing;
    if (fstatat(parent, destination, &existing, AT_SYMLINK_NOFOLLOW) == 0) {
        errno = EEXIST; goto done;
    }
    if (errno != ENOENT) goto done;
    for (unsigned i = 0; i < 64U; ++i) {
        snprintf(stage_name, sizeof(stage_name), ".os-zip-%ld-%u", (long)getpid(), i);
        if (mkdirat(parent, stage_name, 0700) == 0) { created = 1; break; }
        if (errno != EEXIST) goto done;
    }
    if (!created) { errno = EEXIST; goto done; }
    if (fstatat(parent, stage_name, &stage_stat, AT_SYMLINK_NOFOLLOW) != 0 ||
        !S_ISDIR(stage_stat.st_mode)) goto done;
    stage_identified = 1;
    stage = openat(parent, stage_name, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    struct stat opened;
    if (stage < 0 || fstat(stage, &opened) != 0 ||
        opened.st_dev != stage_stat.st_dev || opened.st_ino != stage_stat.st_ino) {
        errno = ESTALE; goto done;
    }
    stage_verified = 1;
    uint64_t cursor = directory, limit = (uint64_t)directory + directory_size;
    for (unsigned i = 0; i < entries; ++i) {
        if (zip_cancelled(cancel_requested)) goto done;
        unsigned char header[46], name[ZIP_NAME_MAX + 1U];
        if (cursor + sizeof(header) > limit ||
            zip_read_at(input, cursor, header, sizeof(header)) != 0 ||
            zip_u32(header) != 0x02014b50U) { errno = EINVAL; goto done; }
        uint16_t length = zip_u16(header + 28);
        uint64_t size = sizeof(header) + (uint64_t)length +
            zip_u16(header + 30) + zip_u16(header + 32);
        if (size > limit - cursor || !length || length > ZIP_NAME_MAX ||
            zip_read_at(input, cursor + sizeof(header), name, length) != 0 ||
            !os_zip_member_path_valid(name, length)) { errno = EINVAL; goto done; }
        name[length] = '\0';
        if (zip_extract_entry(input, stage, directory, header, (char *)name, &total,
                              cancel_requested) != 0)
            goto done;
        cursor += size;
    }
    if (cursor != limit) { errno = EINVAL; goto done; }
    struct stat current;
    if (fstatat(parent, stage_name, &current, AT_SYMLINK_NOFOLLOW) != 0 ||
        current.st_dev != stage_stat.st_dev || current.st_ino != stage_stat.st_ino) {
        errno = ESTALE; goto done;
    }
    if (zip_cancelled(cancel_requested)) goto done;
    result = renameat2(parent, stage_name, parent, destination, 1U);
    if (!result) created = 0;
done:
    {
        int error = errno;
        if (created && parent >= 0) {
            struct stat current;
            int same = stage_identified &&
                fstatat(parent, stage_name, &current, AT_SYMLINK_NOFOLLOW) == 0 &&
                S_ISDIR(current.st_mode) && current.st_dev == stage_stat.st_dev &&
                current.st_ino == stage_stat.st_ino;
            int cleanup = -1;
            if (same && stage_verified) {
                cleanup = zip_remove_contents(stage, 0U);
                if (!cleanup) {
                    struct stat after;
                    if (fstatat(parent, stage_name, &after, AT_SYMLINK_NOFOLLOW) != 0 ||
                        after.st_dev != stage_stat.st_dev || after.st_ino != stage_stat.st_ino)
                        cleanup = -1;
                    else cleanup = unlinkat(parent, stage_name, AT_REMOVEDIR);
                }
            } else if (same) cleanup = unlinkat(parent, stage_name, AT_REMOVEDIR);
            if (cleanup != 0 && cleanup_failed) *cleanup_failed = 1;
        }
        if (stage >= 0) close(stage);
        if (parent >= 0) close(parent);
        if (input >= 0) close(input);
        free(tail);
        errno = error;
    }
    return result;
}
