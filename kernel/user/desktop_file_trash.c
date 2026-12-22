#define _GNU_SOURCE
#include "desktop_file_trash.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define TRASH_PATH_MAX 1024U
#define TRASH_DEPTH_MAX 32U
#define TRASH_DIRECTORY ".os-trash"

static int canonical_path(const char *path) {
    if (!path || path[0] != '/' || !path[1] || strlen(path) >= TRASH_PATH_MAX)
        return 0;
    const char *part = path + 1;
    for (const char *p = part;; ++p) {
        unsigned char ch = (unsigned char)*p;
        if (ch == '\\' || (ch && (ch < 32U || ch == 127U))) return 0;
        if (ch && ch != '/') continue;
        size_t length = (size_t)(p - part);
        if (!length || (length == 1 && part[0] == '.') ||
            (length == 2 && part[0] == '.' && part[1] == '.')) return 0;
        if (!ch) return 1;
        part = p + 1;
    }
}

static int source_in_home(const char *home, const char *source) {
    if (!canonical_path(home) || !canonical_path(source)) return 0;
    size_t n = strlen(home);
    if (strncmp(home, source, n) || source[n] != '/') return 0;
    const char *relative = source + n + 1U;
    size_t trash_length = sizeof(TRASH_DIRECTORY) - 1U;
    return strncmp(relative, TRASH_DIRECTORY, trash_length) ||
        (relative[trash_length] && relative[trash_length] != '/');
}

static int valid_entry(const char *entry) {
    if (!entry || strncmp(entry, "entry-", 6)) return 0;
    const char *p = entry + 6;
    if (*p < '0' || *p > '9') return 0;
    while (*p >= '0' && *p <= '9') ++p;
    if (*p++ != '-') return 0;
    if (*p < '0' || *p > '9') return 0;
    while (*p >= '0' && *p <= '9') ++p;
    return !*p && strlen(entry) < 48U;
}

static int open_home(const char *home) {
    if (!canonical_path(home)) { errno = EINVAL; return -1; }
    return open(home, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
}

static int open_trash(const char *home, int create) {
    int root = open_home(home);
    if (root < 0) return -1;
    if (create && mkdirat(root, TRASH_DIRECTORY, 0700) != 0 && errno != EEXIST) {
        int error = errno; close(root); errno = error; return -1;
    }
    int trash = openat(root, TRASH_DIRECTORY,
                       O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    int error = errno;
    close(root);
    errno = error;
    return trash;
}

/* Walk each parent through directory descriptors, rejecting symlinks. */
static int open_parent(const char *home, const char *path,
                       char leaf[TRASH_PATH_MAX]) {
    if (!source_in_home(home, path)) { errno = EINVAL; return -1; }
    const char *relative = path + strlen(home) + 1U;
    const char *last = strrchr(relative, '/');
    const char *name = last ? last + 1 : relative;
    memcpy(leaf, name, strlen(name) + 1U);
    int fd = open_home(home);
    if (fd < 0 || !last) return fd;
    const char *part = relative;
    while (part < last) {
        const char *end = strchr(part, '/');
        size_t length = (size_t)(end - part);
        char component[TRASH_PATH_MAX];
        memcpy(component, part, length);
        component[length] = '\0';
        int next = openat(fd, component,
            O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        int error = errno;
        close(fd);
        if (next < 0) { errno = error; return -1; }
        fd = next;
        part = end + 1;
    }
    return fd;
}

static int regular_or_directory(int parent, const char *name) {
    int fd = openat(parent, name, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0 && errno == ENOTDIR)
        fd = openat(parent, name, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return 0;
    struct stat info;
    int ok = fstat(fd, &info) == 0 && (S_ISREG(info.st_mode) || S_ISDIR(info.st_mode));
    close(fd);
    if (!ok) errno = ENOTSUP;
    return ok;
}

int os_file_trash_prepare(const char *home) {
    int fd = open_trash(home, 1);
    if (fd < 0) return -1;
    return close(fd);
}

int os_file_trash_move(const char *home, const char *source) {
    static unsigned sequence;
    char leaf[TRASH_PATH_MAX], entry[48];
    int parent = open_parent(home, source, leaf);
    if (parent < 0) return -1;
    if (!regular_or_directory(parent, leaf)) {
        int error = errno; close(parent); errno = error; return -1;
    }
    int trash = open_trash(home, 1);
    if (trash < 0) { int error = errno; close(parent); errno = error; return -1; }
    int created = 0;
    for (unsigned attempt = 0; attempt < 128U; ++attempt) {
        snprintf(entry, sizeof(entry), "entry-%u-%u", (unsigned)getpid(), ++sequence);
        if (mkdirat(trash, entry, 0700) == 0) { created = 1; break; }
        if (errno != EEXIST) break;
    }
    int directory = created ? openat(trash, entry,
        O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW) : -1;
    int result = -1;
    if (directory >= 0) {
        int metadata = openat(directory, "origin",
            O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (metadata >= 0) {
            size_t length = strlen(source), offset = 0;
            while (offset < length) {
                ssize_t count = write(metadata, source + offset, length - offset);
                if (count < 0 && errno == EINTR) continue;
                if (count <= 0) { if (!count) errno = EIO; break; }
                offset += (size_t)count;
            }
            int written = offset == length && fsync(metadata) == 0;
            int error = errno;
            if (close(metadata) != 0) { written = 0; error = errno; }
            errno = error;
            if (written) result = renameat2(parent, leaf, directory, "item", 1U);
        }
    }
    int error = errno;
    if (result != 0 && created) {
        if (directory >= 0) (void)unlinkat(directory, "origin", 0);
        (void)unlinkat(trash, entry, AT_REMOVEDIR);
    }
    if (directory >= 0) close(directory);
    close(trash); close(parent);
    errno = error;
    return result;
}

static int open_entry(const char *home, const char *entry, int *trash_out) {
    if (!valid_entry(entry)) { errno = EINVAL; return -1; }
    int trash = open_trash(home, 0);
    if (trash < 0) return -1;
    int directory = openat(trash, entry,
        O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (directory < 0) { int error = errno; close(trash); errno = error; return -1; }
    *trash_out = trash;
    return directory;
}

static int read_origin(int directory, const char *home, char *origin, size_t capacity) {
    if (!origin || capacity < 2U) { errno = EINVAL; return -1; }
    int fd = openat(directory, "origin", O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return -1;
    struct stat info;
    if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size < 0 ||
        (unsigned long long)info.st_size >= TRASH_PATH_MAX) {
        close(fd);
        errno = EINVAL;
        return -1;
    }
    size_t limit = capacity - 1U;
    if (limit >= TRASH_PATH_MAX) limit = TRASH_PATH_MAX - 1U;
    size_t length = 0;
    int result = -1;
    while (length < limit) {
        ssize_t count = read(fd, origin + length, limit - length);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) break;
        if (!count) {
            origin[length] = '\0';
            if (strlen(origin) == length && source_in_home(home, origin)) result = 0;
            else errno = EINVAL;
            break;
        }
        length += (size_t)count;
    }
    if (length == limit) {
        char extra;
        ssize_t count = read(fd, &extra, 1);
        origin[length] = '\0';
        if (!count && strlen(origin) == length && source_in_home(home, origin))
            result = 0;
        else errno = EINVAL;
    }
    int error = errno;
    close(fd);
    errno = error;
    return result;
}

int os_file_trash_origin(const char *home, const char *entry,
                         char *origin, size_t capacity) {
    int trash, directory = open_entry(home, entry, &trash);
    if (directory < 0) return -1;
    int result = read_origin(directory, home, origin, capacity);
    int error = errno;
    close(directory); close(trash);
    errno = error;
    return result;
}

int os_file_trash_restore(const char *home, const char *entry) {
    int trash, directory = open_entry(home, entry, &trash);
    if (directory < 0) return -1;
    char origin[TRASH_PATH_MAX], leaf[TRASH_PATH_MAX];
    int parent = -1, result = -1;
    if (read_origin(directory, home, origin, sizeof(origin)) == 0 &&
        regular_or_directory(directory, "item") &&
        (parent = open_parent(home, origin, leaf)) >= 0)
        result = renameat2(directory, "item", parent, leaf, 1U);
    int error = errno;
    if (result == 0) {
        (void)unlinkat(directory, "origin", 0);
        (void)unlinkat(trash, entry, AT_REMOVEDIR);
    }
    if (parent >= 0) close(parent);
    close(directory); close(trash);
    errno = error;
    return result;
}

static int purge_at(int parent, const char *name, unsigned depth) {
    if (depth > TRASH_DEPTH_MAX) { errno = ELOOP; return -1; }
    int fd = openat(parent, name, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        if (errno == ENOTDIR || errno == ELOOP) return unlinkat(parent, name, 0);
        return -1;
    }
    DIR *directory = fdopendir(fd);
    if (!directory) { int error = errno; close(fd); errno = error; return -1; }
    int result = 0;
    for (;;) {
        errno = 0;
        struct dirent *item = readdir(directory);
        if (!item) { if (errno) result = -1; break; }
        if (!strcmp(item->d_name, ".") || !strcmp(item->d_name, "..")) continue;
        if (purge_at(fd, item->d_name, depth + 1U) != 0) { result = -1; break; }
    }
    int error = errno;
    if (closedir(directory) != 0 && result == 0) { result = -1; error = errno; }
    if (result == 0) { result = unlinkat(parent, name, AT_REMOVEDIR); error = errno; }
    errno = error;
    return result;
}

int os_file_trash_purge(const char *home, const char *entry) {
    int trash, directory = open_entry(home, entry, &trash);
    if (directory < 0) return -1;
    int result = purge_at(directory, "item", 0U);
    if (result != 0 && errno == ENOENT) result = 0;
    if (result == 0 && unlinkat(directory, "origin", 0) != 0 && errno != ENOENT)
        result = -1;
    int error = errno;
    if (result == 0) { result = unlinkat(trash, entry, AT_REMOVEDIR); error = errno; }
    close(directory); close(trash);
    errno = error;
    return result;
}
