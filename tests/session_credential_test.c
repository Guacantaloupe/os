#include "../kernel/src/storage/session_credential.h"
#include "../kernel/src/storage/vfs.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* A serialized VFS model with failures at the credential transaction boundaries. */
typedef struct {
    const char *path;
    unsigned char bytes[96];
    size_t size;
    int exists;
} test_file_t;
struct vfs_file { test_file_t *file; };
struct vfs_dir { unsigned index; };
static test_file_t files[] = {
    {.path = OS_SESSION_CREDENTIAL_PATH},
    {.path = OS_SESSION_CREDENTIAL_PATH "-tmp"},
    {.path = OS_SESSION_CREDENTIAL_PATH "-backup"},
};
static struct vfs_file handle;
static struct vfs_dir directory;
static int fail_sync, fail_rename_at, rename_count, fail_unlink_backup, mounted;

static test_file_t *lookup(const char *path) {
    for (unsigned i = 0; i < sizeof(files) / sizeof(files[0]); ++i)
        if (!strcmp(path, files[i].path)) return &files[i];
    return NULL;
}
int vfs_is_mount_point(const char *path) { return mounted && !strcmp(path, "/data"); }
int vfs_opendir(const char *path, vfs_dir_t **out) {
    if (!vfs_is_mount_point(path)) return -1;
    directory.index = 0;
    *out = &directory;
    return 0;
}
int vfs_readdir(vfs_dir_t *dir, vfs_dirent_t *entry) {
    while (dir->index < sizeof(files) / sizeof(files[0])) {
        test_file_t *file = &files[dir->index++];
        if (!file->exists) continue;
        memset(entry, 0, sizeof(*entry));
        strcpy(entry->name, strrchr(file->path, '/') + 1);
        return 1;
    }
    return 0;
}
int vfs_closedir(vfs_dir_t *dir) { (void)dir; return 0; }
int vfs_stat(const char *path, vfs_node_info_t *info) {
    test_file_t *file = lookup(path);
    if (!file || !file->exists) return -1;
    memset(info, 0, sizeof(*info));
    info->size = file->size;
    return 0;
}
int vfs_open(const char *path, uint32_t flags, vfs_file_t **out) {
    test_file_t *file = lookup(path);
    if (!file || (!file->exists && !(flags & VFS_OPEN_CREATE))) return -1;
    file->exists = 1;
    if (flags & VFS_OPEN_TRUNCATE) file->size = 0;
    handle.file = file;
    *out = &handle;
    return 0;
}
int vfs_read(vfs_file_t *file, void *buffer, size_t size, size_t *count) {
    if (size > file->file->size) size = file->file->size;
    memcpy(buffer, file->file->bytes, size);
    *count = size;
    return 0;
}
int vfs_write(vfs_file_t *file, const void *buffer, size_t size, size_t *count) {
    if (size > sizeof(file->file->bytes)) return -1;
    memcpy(file->file->bytes, buffer, size);
    file->file->size = *count = size;
    return 0;
}
int vfs_sync(vfs_file_t *file, int data_only) {
    (void)file; (void)data_only;
    return fail_sync ? -1 : 0;
}
int vfs_close(vfs_file_t *file) { (void)file; return 0; }
int vfs_unlink(const char *path) {
    test_file_t *file = lookup(path);
    if (!file || !file->exists || (file == &files[2] && fail_unlink_backup)) return -1;
    file->exists = 0;
    return 0;
}
int vfs_rename_noreplace(const char *from, const char *to) {
    test_file_t *source = lookup(from), *target = lookup(to);
    if (++rename_count == fail_rename_at || !source || !source->exists ||
        !target || target->exists) return -1;
    memcpy(target->bytes, source->bytes, sizeof(target->bytes));
    target->size = source->size;
    target->exists = 1;
    source->exists = 0;
    return 0;
}
/* The transaction tests need a deterministic checksum. Cryptographic vectors
 * are tested separately against the real SHA-256 implementation. */
int kernel_sha256_digest(const void *input, size_t length, uint8_t output[32]) {
    const uint8_t *bytes = input;
    memset(output, 0, 32);
    for (size_t i = 0; i < length; ++i) output[i % 32] ^= (uint8_t)(bytes[i] + i);
    return 0;
}
static void reset(void) {
    for (unsigned i = 0; i < sizeof(files) / sizeof(files[0]); ++i) {
        files[i].exists = 0;
        files[i].size = 0;
    }
    fail_sync = fail_rename_at = rename_count = fail_unlink_backup = 0;
    mounted = 1;
}
static void assert_loaded(const os_session_credential_v1_t *expected) {
    os_session_credential_v1_t actual;
    assert(session_credential_load(&actual) == OS_SESSION_CREDENTIAL_OK);
    assert(!memcmp(&actual, expected, sizeof(actual)));
}
int main(void) {
    os_session_credential_v1_t old = {
        .magic = OS_SESSION_CREDENTIAL_MAGIC, .version = OS_SESSION_CREDENTIAL_VERSION,
        .iterations = OS_SESSION_CREDENTIAL_ITERATIONS, .digest = {1},
    };
    os_session_credential_v1_t next = old;
    next.digest[0] = 2;
    reset();
    mounted = 0;
    assert(session_credential_create(&old) == OS_SESSION_CREDENTIAL_NO_VOLUME);
    mounted = 1;
    assert(session_credential_replace(&next) == OS_SESSION_CREDENTIAL_NOT_FOUND);
    assert(session_credential_create(&old) == OS_SESSION_CREDENTIAL_OK);
    assert(session_credential_create(&next) == OS_SESSION_CREDENTIAL_EXISTS);
    assert_loaded(&old);
    fail_sync = 1;
    assert(session_credential_replace(&next) == OS_SESSION_CREDENTIAL_ERROR);
    assert_loaded(&old);
    fail_sync = 0;
    for (int step = 1; step <= 2; ++step) {
        rename_count = 0;
        fail_rename_at = step;
        assert(session_credential_replace(&next) == OS_SESSION_CREDENTIAL_ERROR);
        assert_loaded(&old);
    }
    /* Simulate interruption after the old record was moved to the backup. */
    fail_rename_at = rename_count = 0;
    assert(vfs_rename_noreplace(files[0].path, files[2].path) == 0);
    assert_loaded(&old);
    assert(session_credential_create(&next) == OS_SESSION_CREDENTIAL_EXISTS);
    assert(session_credential_replace(&next) == OS_SESSION_CREDENTIAL_OK);
    assert_loaded(&next);
    assert(!files[1].exists && !files[2].exists);
    fail_unlink_backup = 1;
    assert(session_credential_replace(&old) == OS_SESSION_CREDENTIAL_OK);
    assert(files[2].exists);
    assert_loaded(&old);
    /* An unreadable primary must not silently revive an older verifier. */
    files[0].bytes[0] ^= 1;
    os_session_credential_v1_t actual;
    assert(session_credential_load(&actual) == OS_SESSION_CREDENTIAL_ERROR);
    assert(session_credential_replace(&next) == OS_SESSION_CREDENTIAL_ERROR);
    puts("Session credential transaction and recovery PASS");
    return 0;
}
