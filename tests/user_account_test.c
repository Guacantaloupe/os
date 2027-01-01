#include "../kernel/src/storage/user_account.h"
#include "../kernel/src/storage/vfs.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Single-account store under a serialized fake /data/system.  The mock has
 * failures at every transaction boundary and an actual directory listing so a
 * damaged record can never silently look like "no account". */
typedef struct {
    const char *path;
    unsigned char bytes[512];
    size_t size;
    int exists;
} test_file_t;

struct vfs_file { test_file_t *file; };
struct vfs_dir { unsigned index; };

static test_file_t files[] = {
    {.path = OS_USER_ACCOUNT_PATH},
    {.path = OS_USER_ACCOUNT_PATH "-tmp"},
    {.path = OS_USER_ACCOUNT_PATH "-backup"},
};
static struct vfs_file handle;
static struct vfs_dir directory;
static int fail_sync, fail_rename_at, rename_count, fail_unlink_backup, mounted;

static test_file_t *lookup(const char *path) {
    for (unsigned i = 0; i < sizeof(files) / sizeof(files[0]); ++i)
        if (!strcmp(path, files[i].path)) return &files[i];
    return NULL;
}

int vfs_is_mount_point(const char *path) {
    return mounted && !strcmp(path, "/data");
}
int vfs_opendir(const char *path, vfs_dir_t **out) {
    if (!mounted || strcmp(path, "/data/system") != 0) return -1;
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

static os_user_account_v1_t sample(void) {
    os_user_account_v1_t account = {
        .magic = OS_USER_ACCOUNT_MAGIC,
        .version = OS_USER_ACCOUNT_VERSION,
        .record_size = sizeof(account),
        .user_id = OS_USER_ACCOUNT_USER_ID,
        .iterations = OS_USER_ACCOUNT_ITERATIONS,
        .flags = OS_USER_ACCOUNT_FLAG_AUTOLOGIN |
                 OS_USER_ACCOUNT_FLAG_PASSWORD_SET,
        .session_lock_seconds = OS_USER_ACCOUNT_LOCK_FIVE_MINUTES,
        .created_epoch = 1767225600U,
        .username = "user",
        .display_name = "Local user",
        .salt = {1, 2, 3},
        .digest = {4, 5, 6},
    };
    return account;
}

static void assert_loaded(const os_user_account_v1_t *expected) {
    os_user_account_v1_t actual;
    assert(user_account_load(&actual) == OS_USER_ACCOUNT_OK);
    assert(!memcmp(&actual, expected, sizeof(actual)));
}

static void test_validation_and_policy(void) {
    os_user_account_v1_t account = sample();
    assert(os_user_account_valid(&account));
    assert(os_user_account_valid(&account) == 1);
    int needs_password = -1;
    assert(os_user_account_login_policy(&account, 1, &needs_password) ==
           OS_USER_ACCOUNT_LOGIN_OK);
    assert(needs_password == 0);
    /* Autologin is a privilege, not a default: without it the password is
     * still required after a reboot. */
    assert(os_user_account_login_policy(&account, 0, &needs_password) ==
           OS_USER_ACCOUNT_LOGIN_NEED_PASSWORD);
    assert(needs_password == 1);
    account.flags &= ~OS_USER_ACCOUNT_FLAG_AUTOLOGIN;
    assert(os_user_account_login_policy(&account, 0, &needs_password) ==
           OS_USER_ACCOUNT_LOGIN_NEED_PASSWORD);
    assert(needs_password == 1);
    account.flags |= OS_USER_ACCOUNT_FLAG_AUTOLOGIN;
    account.flags |= OS_USER_ACCOUNT_FLAG_DISABLED;
    assert(os_user_account_login_policy(&account, 1, &needs_password) ==
           OS_USER_ACCOUNT_LOGIN_DISABLED);
    account.flags = OS_USER_ACCOUNT_FLAG_PASSWORD_SET;
    assert(os_user_account_login_policy(&account, 1, &needs_password) ==
           OS_USER_ACCOUNT_LOGIN_NEED_PASSWORD);
    account.flags = OS_USER_ACCOUNT_FLAG_LOCKED |
                    OS_USER_ACCOUNT_FLAG_PASSWORD_SET;
    assert(os_user_account_login_policy(&account, 1, &needs_password) ==
           OS_USER_ACCOUNT_LOGIN_LOCKED);
    /* No password means an optional-password account signs in directly. */
    account = sample();
    account.flags = 0;
    assert(os_user_account_login_policy(&account, 0, &needs_password) ==
           OS_USER_ACCOUNT_LOGIN_OK);

    /* Only the fixed local user ID is accepted; a second account is not a
     * supported record shape. */
    account = sample();
    account.user_id = 1001;
    assert(!os_user_account_valid(&account));
    account = sample();
    account.version = 2;
    assert(!os_user_account_valid(&account));
    account = sample();
    account.flags |= 1U << 30;
    assert(!os_user_account_valid(&account));
    account = sample();
    memset(account.digest, 0, sizeof(account.digest));
    assert(!os_user_account_valid(&account));
    account = sample();
    memset(account.display_name, 0, sizeof(account.display_name));
    assert(!os_user_account_valid(&account));
    account = sample();
    strcpy(account.username, "two words");
    assert(!os_user_account_valid(&account));
    /* A canonical record has no non-zero bytes after the terminator. */
    account = sample();
    account.username[8] = 'x';
    assert(!os_user_account_valid(&account));
}

static void test_store(void) {
    os_user_account_v1_t old = sample();
    os_user_account_v1_t next = old;
    next.display_name[0] = 'L';
    strcpy(next.display_name, "Renamed user");
    next.digest[0] = 9;
    reset();
    assert(user_account_create(&old) == OS_USER_ACCOUNT_OK);
    assert(user_account_create(&next) == OS_USER_ACCOUNT_EXISTS);
    assert_loaded(&old);
    assert(user_account_replace(&next) == OS_USER_ACCOUNT_OK);
    assert_loaded(&next);

    fail_sync = 1;
    assert(user_account_replace(&old) == OS_USER_ACCOUNT_ERROR);
    assert_loaded(&next);
    fail_sync = 0;
    for (int step = 1; step <= 2; ++step) {
        rename_count = 0;
        fail_rename_at = step;
        assert(user_account_replace(&old) == OS_USER_ACCOUNT_ERROR);
        assert_loaded(&next);
    }
    /* Interruption after the old record moved to backup must still load it. */
    fail_rename_at = rename_count = 0;
    assert(vfs_rename_noreplace(files[0].path, files[2].path) == 0);
    assert_loaded(&next);
    assert(user_account_create(&old) == OS_USER_ACCOUNT_EXISTS);
    assert(user_account_replace(&old) == OS_USER_ACCOUNT_OK);
    assert_loaded(&old);
    assert(!files[1].exists && !files[2].exists);

    /* A damaged primary is an error, not "no account": never silently revive
     * an older record or overwrite the user's account with defaults. */
    files[0].bytes[0] ^= 1;
    os_user_account_v1_t actual;
    assert(user_account_load(&actual) == OS_USER_ACCOUNT_ERROR);
    assert(user_account_replace(&next) == OS_USER_ACCOUNT_ERROR);
    assert(user_account_create(&next) == OS_USER_ACCOUNT_EXISTS);

    reset();
    mounted = 0;
    assert(user_account_load(&old) == OS_USER_ACCOUNT_NO_VOLUME);
    assert(user_account_create(&old) == OS_USER_ACCOUNT_NO_VOLUME);
}

int main(void) {
    test_validation_and_policy();
    test_store();
    puts("Single user account schema, policy and store PASS");
    return 0;
}
