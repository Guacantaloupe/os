#define _GNU_SOURCE
#include "desktop_file_transfer.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <unistd.h>

#define TRANSFER_PATH_MAX 1024U
#define TRANSFER_DEPTH_MAX 32U
#define TRANSFER_BUFFER_SIZE 16384U

static int transfer_failure(const char *operation, const char *path) {
    int error = errno;
    fprintf(stderr, "File transfer: %s failed path=%s errno=%d\n", operation, path, error);
    errno = error;
    return -1;
}

typedef struct transfer_created {
    struct transfer_created *next;
    dev_t device;
    ino_t inode;
    int directory;
    int identified;
    char path[TRANSFER_PATH_MAX];
} transfer_created_t;

static transfer_created_t *transfer_record_reserve(const char *path, int directory) {
    transfer_created_t *record = calloc(1, sizeof(*record));
    if (!record) { errno = ENOMEM; return NULL; }
    snprintf(record->path, sizeof(record->path), "%s", path);
    record->directory = directory;
    return record;
}

static int transfer_record_created(transfer_created_t **journal,
                                   transfer_created_t *record, int fd) {
    struct stat info;
    record->next = *journal;
    *journal = record;
    if ((fd >= 0 ? fstat(fd, &info) : lstat(record->path, &info)) != 0) return -1;
    record->device = info.st_dev;
    record->inode = info.st_ino;
    record->identified = 1;
    return 0;
}

/* Roll back only entries created by this operation, in reverse order. Never
 * traverse or remove unrelated entries that appeared in the staging tree. */
static int transfer_journal_finish(transfer_created_t *record, int rollback) {
    int failed = 0;
    while (record) {
        transfer_created_t *next = record->next;
        if (rollback) {
            struct stat info;
            if (!record->identified || lstat(record->path, &info) != 0 ||
                info.st_dev != record->device || info.st_ino != record->inode ||
                (record->directory ? !S_ISDIR(info.st_mode) : !S_ISREG(info.st_mode)) ||
                (record->directory ? rmdir(record->path) : unlink(record->path)) != 0)
                failed = 1;
        }
        free(record);
        record = next;
    }
    return failed;
}

static int transfer_path_valid(const char *path) {
    if (!path || path[0] != '/' || !path[1] || strlen(path) >= TRANSFER_PATH_MAX)
        return 0;
    const char *part = path + 1;
    for (const char *p = part;; ++p) {
        if (*p == '\\') return 0;
        if (*p && *p != '/') continue;
        size_t length = (size_t)(p - part);
        if (!length || (length == 1U && part[0] == '.') ||
            (length == 2U && part[0] == '.' && part[1] == '.')) return 0;
        if (!*p) return 1;
        part = p + 1;
    }
}

static int transfer_paths_valid(const char *source, const char *destination) {
    if (!transfer_path_valid(source) || !transfer_path_valid(destination)) {
        errno = EINVAL;
        return 0;
    }
    size_t n = strlen(source);
    if (strncmp(source, destination, n) == 0 &&
        (destination[n] == '\0' || destination[n] == '/')) {
        errno = EINVAL;
        return 0;
    }
    return 1;
}

static int transfer_join(char *out, const char *parent, const char *name) {
    if (!name || !*name || strcmp(name, ".") == 0 || strcmp(name, "..") == 0 ||
        strchr(name, '/') || strchr(name, '\\')) {
        errno = EINVAL;
        return -1;
    }
    int length = snprintf(out, TRANSFER_PATH_MAX, "%s/%s", parent, name);
    if (length < 0 || (unsigned)length >= TRANSFER_PATH_MAX) {
        errno = ENAMETOOLONG;
        return -1;
    }
    return 0;
}

static int transfer_cancelled(const int *cancel_requested) {
    if (cancel_requested &&
        __atomic_load_n(cancel_requested, __ATOMIC_ACQUIRE)) {
        errno = ECANCELED;
        return 1;
    }
    return 0;
}

/* Records are pushed before descending into a directory. Walking the list
 * therefore visits children before their parents during source cleanup. */
typedef struct transfer_source {
    struct transfer_source *next;
    struct stat info;
    dev_t destination_device;
    ino_t destination_inode;
    int destination_identified;
    size_t children;
    char path[TRANSFER_PATH_MAX];
} transfer_source_t;

static transfer_source_t *transfer_source_record(transfer_source_t **head,
                                                 const char *path,
                                                 const struct stat *info) {
    /* Ownership and special mode bits cannot be transferred by this desktop
     * personality. Refuse the move rather than silently changing them. */
    if (info->st_mode & 07000U) { errno = ENOTSUP; return NULL; }
    transfer_source_t *record = calloc(1, sizeof(*record));
    if (!record) { errno = ENOMEM; return NULL; }
    record->info = *info;
    memcpy(record->path, path, strlen(path) + 1U);
    record->next = *head;
    *head = record;
    return record;
}

static void transfer_source_free(transfer_source_t *record) {
    while (record) {
        transfer_source_t *next = record->next;
        free(record);
        record = next;
    }
}

static int transfer_same_source(const struct stat *a, const struct stat *b) {
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino &&
           (a->st_mode & (S_IFMT | 07777U)) == (b->st_mode & (S_IFMT | 07777U)) &&
           (S_ISDIR(a->st_mode) || a->st_size == b->st_size);
}

static int transfer_source_path(const transfer_source_t *record,
                                const char *source_root, const char *destination_root,
                                char destination[TRANSFER_PATH_MAX]) {
    size_t root_length = strlen(source_root);
    if (strncmp(record->path, source_root, root_length) ||
        (record->path[root_length] && record->path[root_length] != '/')) {
        errno = EINVAL; return -1;
    }
    int length = snprintf(destination, TRANSFER_PATH_MAX, "%s%s", destination_root,
                          record->path + root_length);
    if (length < 0 || (unsigned)length >= TRANSFER_PATH_MAX) {
        errno = ENAMETOOLONG; return -1;
    }
    return 0;
}

static ssize_t transfer_read_chunk(int fd, uint8_t *buffer, size_t capacity) {
    size_t offset = 0;
    while (offset < capacity) {
        ssize_t count = read(fd, buffer + offset, capacity - offset);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) return -1;
        if (!count) break;
        offset += (size_t)count;
    }
    return (ssize_t)offset;
}

/* Compare the actual bytes because the OS may not expose file timestamps.
 * A changed source or destination is retained for the user to inspect. */
static int transfer_source_verify(const transfer_source_t *record,
                                  const char *source_root, const char *destination_root,
                                  int check_children, const int *cancel_requested) {
    char destination[TRANSFER_PATH_MAX];
    struct stat info;
    if (transfer_source_path(record, source_root, destination_root, destination) != 0)
        return -1;
    if (transfer_cancelled(cancel_requested)) return -1;
    if (lstat(record->path, &info) != 0) return -1;
    if (!transfer_same_source(&record->info, &info)) { errno = EBUSY; return -1; }
    int input = open(record->path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW |
                     (S_ISDIR(info.st_mode) ? O_DIRECTORY : 0));
    if (input < 0) return -1;
    int output = -1, result = -1;
    if (fstat(input, &info) != 0) goto done;
    if (!transfer_same_source(&record->info, &info)) { errno = EBUSY; goto done; }
    output = open(destination, O_RDONLY | O_CLOEXEC | O_NOFOLLOW |
                  (S_ISDIR(info.st_mode) ? O_DIRECTORY : 0));
    if (output < 0) goto done;
    struct stat destination_info;
    if (fstat(output, &destination_info) != 0) goto done;
    if (!record->destination_identified ||
        destination_info.st_dev != record->destination_device ||
        destination_info.st_ino != record->destination_inode ||
        (info.st_mode & S_IFMT) != (destination_info.st_mode & S_IFMT)) {
        errno = EBUSY; goto done;
    }
    if (!check_children &&
        (destination_info.st_mode & 0777U) != (record->info.st_mode & 0777U)) {
        errno = EBUSY; goto done;
    }
    if (S_ISDIR(info.st_mode)) {
        if (check_children) {
            DIR *directory = fdopendir(input);
            if (!directory) goto done;
            input = -1;
            size_t count = 0;
            errno = 0;
            for (;;) {
                struct dirent *entry = readdir(directory);
                if (!entry) break;
                if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..")) ++count;
                errno = 0;
            }
            int error = errno;
            if (closedir(directory) != 0 && !error) error = errno;
            if (error) { errno = error; goto done; }
            if (count != record->children) { errno = EBUSY; goto done; }
        }
    } else {
        uint8_t *buffers = malloc(2U * TRANSFER_BUFFER_SIZE);
        if (!buffers) { errno = ENOMEM; goto done; }
        int equal = 1;
        for (;;) {
            if (transfer_cancelled(cancel_requested)) { equal = 0; break; }
            ssize_t a = transfer_read_chunk(input, buffers, TRANSFER_BUFFER_SIZE);
            ssize_t b = transfer_read_chunk(output, buffers + TRANSFER_BUFFER_SIZE,
                                            TRANSFER_BUFFER_SIZE);
            if (a < 0 || b < 0) { equal = 0; break; }
            if (a != b || memcmp(buffers, buffers + TRANSFER_BUFFER_SIZE, (size_t)a)) {
                errno = EBUSY; equal = 0; break;
            }
            if (!a) break;
        }
        free(buffers);
        if (!equal) goto done;
        if (fstat(input, &info) != 0) goto done;
        if (!transfer_same_source(&record->info, &info)) { errno = EBUSY; goto done; }
    }
    result = 0;
done:;
    int error = errno;
    if (output >= 0) (void)close(output);
    if (input >= 0) (void)close(input);
    errno = error;
    return result;
}

/* Restore directory access from the root down if applying source modes failed.
 * Only directories identified by the creation journal may be changed. */
static void transfer_restore_staging_directories(transfer_created_t **journal) {
    transfer_created_t *reversed = NULL, *item = *journal;
    while (item) {
        transfer_created_t *next = item->next;
        item->next = reversed;
        reversed = item;
        item = next;
    }
    while (reversed) {
        transfer_created_t *next = reversed->next;
        struct stat info;
        if (reversed->directory && reversed->identified &&
            lstat(reversed->path, &info) == 0 && S_ISDIR(info.st_mode) &&
            info.st_dev == reversed->device && info.st_ino == reversed->inode)
            (void)chmod(reversed->path, 0700);
        reversed->next = item;
        item = reversed;
        reversed = next;
    }
    *journal = item;
}

static int transfer_apply_source_modes(const transfer_source_t *sources,
                                       const char *source, const char *stage,
                                       const int *cancel_requested) {
    for (const transfer_source_t *record = sources; record; record = record->next) {
        char path[TRANSFER_PATH_MAX];
        struct stat info;
        if (transfer_cancelled(cancel_requested) ||
            transfer_source_path(record, source, stage, path) != 0 ||
            lstat(path, &info) != 0) return -1;
        if (!record->destination_identified || info.st_dev != record->destination_device ||
            info.st_ino != record->destination_inode ||
            (info.st_mode & S_IFMT) != (record->info.st_mode & S_IFMT)) {
            errno = EBUSY; return -1;
        }
        if (chmod(path, record->info.st_mode & 0777U) != 0 || lstat(path, &info) != 0)
            return -1;
        if ((info.st_mode & 0777U) != (record->info.st_mode & 0777U)) {
            errno = ENOTSUP; return -1;
        }
    }
    return 0;
}

static int transfer_copy_node(const char *source, const char *destination,
                              unsigned depth, int *created, transfer_created_t **journal,
                              transfer_source_t **sources,
                              const int *cancel_requested) {
    if (transfer_cancelled(cancel_requested)) return -1;
    if (depth > TRANSFER_DEPTH_MAX) { errno = ELOOP; return -1; }
    struct stat info;
    if (lstat(source, &info) != 0) return transfer_failure("lstat", source);
    if (S_ISREG(info.st_mode)) {
        int input = open(source, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
        if (input < 0) return transfer_failure("open source", source);
        if (fstat(input, &info) != 0 || !S_ISREG(info.st_mode)) {
            int error = errno ? errno : EINVAL;
            close(input); errno = error; return -1;
        }
        transfer_source_t *source_record = sources
            ? transfer_source_record(sources, source, &info) : NULL;
        if (sources && !source_record) {
            int error = errno; close(input); errno = error; return -1;
        }
        transfer_created_t *record = transfer_record_reserve(destination, 0);
        if (!record) { int error = errno; close(input); errno = error; return -1; }
        int output = open(destination, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC |
                          O_NOFOLLOW, 0600);
        if (output < 0) {
            int error = errno; free(record); close(input); errno = error; return -1;
        }
        *created = 1;
        if (transfer_record_created(journal, record, output) != 0) {
            int error = errno; close(output); close(input); errno = error; return -1;
        }
        if (source_record) {
            source_record->destination_device = record->device;
            source_record->destination_inode = record->inode;
            source_record->destination_identified = 1;
        }
        uint8_t *buffer = malloc(TRANSFER_BUFFER_SIZE);
        int result = buffer ? 0 : -1;
        if (!buffer) errno = ENOMEM;
        while (result == 0) {
            if (transfer_cancelled(cancel_requested)) { result = -1; break; }
            ssize_t count = read(input, buffer, TRANSFER_BUFFER_SIZE);
            if (count < 0 && errno == EINTR) continue;
            if (count < 0) { result = -1; break; }
            if (!count) break;
            for (ssize_t offset = 0; offset < count;) {
                ssize_t written = write(output, buffer + offset, (size_t)(count - offset));
                if (written < 0 && errno == EINTR) continue;
                if (written <= 0) { if (!written) errno = EIO; result = -1; break; }
                offset += written;
            }
        }
        free(buffer);
        if (result == 0 && fsync(output) != 0) result = -1;
        int error = errno;
        if (close(output) != 0 && result == 0) { result = -1; error = errno; }
        if (close(input) != 0 && result == 0) { result = -1; error = errno; }
        errno = error;
        return result;
    }
    if (!S_ISDIR(info.st_mode)) { errno = ENOTSUP; return -1; }
    int fd = open(source, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return transfer_failure("open directory", source);
    transfer_source_t *source_record = NULL;
    if (sources) {
        if (fstat(fd, &info) != 0 || !S_ISDIR(info.st_mode) ||
            !(source_record = transfer_source_record(sources, source, &info))) {
            int error = errno ? errno : EINVAL; close(fd); errno = error; return -1;
        }
    }
    DIR *directory = fdopendir(fd);
    if (!directory) {
        int error = errno; close(fd); errno = error;
        return transfer_failure("fdopendir", source);
    }
    transfer_created_t *record = transfer_record_reserve(destination, 1);
    if (!record) { int error = errno; closedir(directory); errno = error; return -1; }
    if (mkdir(destination, 0700) != 0) {
        int error = errno; free(record); closedir(directory); errno = error;
        return transfer_failure("mkdir", destination);
    }
    *created = 1;
    if (transfer_record_created(journal, record, -1) != 0) {
        int error = errno; closedir(directory); errno = error; return -1;
    }
    if (source_record) {
        source_record->destination_device = record->device;
        source_record->destination_inode = record->inode;
        source_record->destination_identified = 1;
    }
    int result = 0;
    for (;;) {
        if (transfer_cancelled(cancel_requested)) { result = -1; break; }
        errno = 0;
        struct dirent *entry = readdir(directory);
        if (!entry) { if (errno) result = -1; break; }
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        if (source_record) ++source_record->children;
        char from[TRANSFER_PATH_MAX], to[TRANSFER_PATH_MAX];
        int child_created = 0;
        if (transfer_join(from, source, entry->d_name) != 0 ||
            transfer_join(to, destination, entry->d_name) != 0 ||
            transfer_copy_node(from, to, depth + 1U, &child_created, journal, sources,
                               cancel_requested) != 0) {
            result = -1; break;
        }
    }
    int error = errno;
    if (closedir(directory) != 0 && result == 0) { result = -1; error = errno; }
    errno = error;
    return result;
}

static int transfer_copy(const char *source, const char *destination,
                         int *cleanup_failed, const int *cancel_requested,
                         transfer_source_t **sources) {
    static uint32_t sequence;
    if (cleanup_failed) *cleanup_failed = 0;
    if (!transfer_paths_valid(source, destination)) return -1;
    const char *slash = strrchr(destination, '/');
    if (!slash || slash == destination) { errno = EINVAL; return -1; }
    char stage[TRANSFER_PATH_MAX];
    int created = 0, result = -1;
    int applying_modes = 0;
    transfer_created_t *journal = NULL;
    for (unsigned attempt = 0; attempt < 128U; ++attempt) {
        int length = snprintf(stage, sizeof(stage), "%.*s/.os-copy-%u-%u",
            (int)(slash - destination), destination, (unsigned)getpid(), ++sequence);
        if (length < 0 || (unsigned)length >= sizeof(stage)) {
            errno = ENAMETOOLONG; return -1;
        }
        if (!strcmp(stage, source) || !strcmp(stage, destination)) continue;
        result = transfer_copy_node(source, stage, 0U, &created, &journal, sources,
                                    cancel_requested);
        if (result == 0 || created || errno != EEXIST) break;
        if (sources) { transfer_source_free(*sources); *sources = NULL; }
    }
    if (result == 0 && sources) {
        for (transfer_source_t *record = *sources; record; record = record->next) {
            if (transfer_source_verify(record, source, stage, 1, cancel_requested) != 0) {
                result = -1; break;
            }
        }
    }
    if (result == 0 && sources) {
        applying_modes = 1;
        result = transfer_apply_source_modes(*sources, source, stage, cancel_requested);
    }
    if (result == 0 && transfer_cancelled(cancel_requested)) result = -1;
    if (result == 0) result = renameat2(AT_FDCWD, stage, AT_FDCWD, destination, 1U);
    int error = errno;
    if (result != 0 && applying_modes) transfer_restore_staging_directories(&journal);
    int cleanup_error = transfer_journal_finish(journal, result != 0 && created);
    if (cleanup_error && cleanup_failed) *cleanup_failed = 1;
    errno = error;
    return result;
}

int os_file_transfer_copy_cancelable(const char *source, const char *destination,
                                     int *cleanup_failed,
                                     const int *cancel_requested) {
    return transfer_copy(source, destination, cleanup_failed, cancel_requested, NULL);
}

int os_file_transfer_copy(const char *source, const char *destination,
                          int *cleanup_failed) {
    return os_file_transfer_copy_cancelable(source, destination, cleanup_failed, NULL);
}

int os_file_transfer_move(const char *source, const char *destination) {
    return os_file_transfer_move_cancelable(source, destination, NULL, NULL, NULL);
}

int os_file_transfer_move_cancelable(const char *source, const char *destination,
                                     int *cleanup_failed, int *source_cleanup_failed,
                                     const int *cancel_requested) {
    if (cleanup_failed) *cleanup_failed = 0;
    if (source_cleanup_failed) *source_cleanup_failed = 0;
    if (!transfer_paths_valid(source, destination) ||
        transfer_cancelled(cancel_requested)) return -1;
    if (renameat2(AT_FDCWD, source, AT_FDCWD, destination, 1U) == 0) return 0;
    if (errno != EXDEV) return -1;

    transfer_source_t *sources = NULL;
    int result = transfer_copy(source, destination, cleanup_failed, cancel_requested,
                               &sources);
    if (result == 0) {
        /* Publication is the commit point. Stop on the first changed entry;
         * never recursively delete entries absent from the copied tree. */
        for (transfer_source_t *record = sources; record; record = record->next) {
            if (transfer_source_verify(record, source, destination, 0, NULL) != 0 ||
                (S_ISDIR(record->info.st_mode) ? rmdir(record->path)
                                               : unlink(record->path)) != 0) {
                if (source_cleanup_failed) *source_cleanup_failed = 1;
                result = -1;
                break;
            }
        }
    }
    int error = errno;
    transfer_source_free(sources);
    errno = error;
    return result;
}
