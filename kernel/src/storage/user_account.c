#include "user_account.h"
#include "vfs.h"
#include "../rng.h"

#define ACCOUNT_TEMP_PATH OS_USER_ACCOUNT_PATH "-tmp"
#define ACCOUNT_BACKUP_PATH OS_USER_ACCOUNT_PATH "-backup"
#define ACCOUNT_NAME ".os-account-v1"
#define ACCOUNT_BACKUP_NAME ACCOUNT_NAME "-backup"

typedef struct {
    os_user_account_v1_t account;
    uint8_t checksum[32];
} account_disk_record_t;

static void clear_record(void *buffer, size_t size) {
    volatile uint8_t *bytes = buffer;
    while (size--) *bytes++ = 0;
}

/* A failed stat can mean either "absent" or an I/O error.  Enumerate the
 * persistent directory exactly like the session credential service does so a
 * damaged record is never mistaken for a missing one. */
static int account_presence(const char *name) {
    if (!vfs_is_mount_point("/data")) return OS_USER_ACCOUNT_NO_VOLUME;
    vfs_dir_t *dir = NULL;
    if (vfs_opendir("/data/system", &dir) != 0) return OS_USER_ACCOUNT_ERROR;
    vfs_dirent_t entry;
    int result = OS_USER_ACCOUNT_NOT_FOUND;
    for (;;) {
        int rc = vfs_readdir(dir, &entry);
        if (rc < 0) { result = OS_USER_ACCOUNT_ERROR; break; }
        if (!rc) break;
        if (strcmp(entry.name, name) == 0) {
            result = OS_USER_ACCOUNT_OK;
            break;
        }
    }
    if (vfs_closedir(dir) != 0) return OS_USER_ACCOUNT_ERROR;
    return result;
}

static int account_load_path(const char *path, os_user_account_v1_t *account) {
    vfs_node_info_t info;
    vfs_file_t *file = NULL;
    account_disk_record_t record;
    uint8_t checksum[32];
    int result = OS_USER_ACCOUNT_ERROR;
    if (vfs_stat(path, &info) != 0 ||
        info.size != sizeof(record) || (info.flags & VFS_NODE_DIRECTORY) ||
        vfs_open(path, VFS_OPEN_READ, &file) != 0)
        return result;
    size_t count = 0;
    int rc = vfs_read(file, &record, sizeof(record), &count);
    if (vfs_close(file) != 0) rc = -1;
    if (!rc && count == sizeof(record) &&
        os_user_account_valid(&record.account) &&
        kernel_sha256_digest(&record.account, sizeof(record.account),
                             checksum) == 0 &&
        memcmp(checksum, record.checksum, sizeof(checksum)) == 0) {
        *account = record.account;
        result = OS_USER_ACCOUNT_OK;
    }
    clear_record(checksum, sizeof(checksum));
    clear_record(&record, sizeof(record));
    return result;
}

int user_account_load(os_user_account_v1_t *account) {
    if (!account) return OS_USER_ACCOUNT_ERROR;
    int presence = account_presence(ACCOUNT_NAME);
    if (presence == OS_USER_ACCOUNT_OK)
        return account_load_path(OS_USER_ACCOUNT_PATH, account);
    if (presence != OS_USER_ACCOUNT_NOT_FOUND) return presence;
    /* A replacement interrupted between the two renames leaves the previous
     * record in the backup slot.  It is the only readable record then. */
    presence = account_presence(ACCOUNT_BACKUP_NAME);
    if (presence == OS_USER_ACCOUNT_OK)
        return account_load_path(ACCOUNT_BACKUP_PATH, account);
    return presence;
}

static int account_write_temp(const os_user_account_v1_t *account) {
    if (!os_user_account_valid(account)) return OS_USER_ACCOUNT_INVALID;
    account_disk_record_t record = {.account = *account};
    if (kernel_sha256_digest(account, sizeof(*account), record.checksum) != 0) {
        clear_record(&record, sizeof(record));
        return OS_USER_ACCOUNT_ERROR;
    }
    vfs_file_t *file = NULL;
    int rc = vfs_open(ACCOUNT_TEMP_PATH,
        VFS_OPEN_WRITE | VFS_OPEN_CREATE | VFS_OPEN_TRUNCATE, &file);
    if (!rc) {
        size_t count = 0;
        rc = vfs_write(file, &record, sizeof(record), &count);
        if (count != sizeof(record)) rc = -1;
        if (!rc) rc = vfs_sync(file, 0);
        if (vfs_close(file) != 0) rc = -1;
        if (rc) (void)vfs_unlink(ACCOUNT_TEMP_PATH);
    }
    clear_record(&record, sizeof(record));
    return rc ? OS_USER_ACCOUNT_ERROR : OS_USER_ACCOUNT_OK;
}

int user_account_create(const os_user_account_v1_t *account) {
    if (!os_user_account_valid(account)) return OS_USER_ACCOUNT_INVALID;
    int presence = account_presence(ACCOUNT_NAME);
    if (presence == OS_USER_ACCOUNT_OK) return OS_USER_ACCOUNT_EXISTS;
    if (presence != OS_USER_ACCOUNT_NOT_FOUND) return presence;
    presence = account_presence(ACCOUNT_BACKUP_NAME);
    if (presence == OS_USER_ACCOUNT_OK) return OS_USER_ACCOUNT_EXISTS;
    if (presence != OS_USER_ACCOUNT_NOT_FOUND) return presence;
    int rc = account_write_temp(account);
    if (rc != OS_USER_ACCOUNT_OK) return rc;
    rc = vfs_rename_noreplace(ACCOUNT_TEMP_PATH, OS_USER_ACCOUNT_PATH);
    if (rc) (void)vfs_unlink(ACCOUNT_TEMP_PATH);
    return rc ? OS_USER_ACCOUNT_ERROR : OS_USER_ACCOUNT_OK;
}

int user_account_replace(const os_user_account_v1_t *account) {
    os_user_account_v1_t old = {0};
    if (!os_user_account_valid(account)) return OS_USER_ACCOUNT_INVALID;
    int rc = user_account_load(&old);
    clear_record(&old, sizeof(old));
    if (rc != OS_USER_ACCOUNT_OK) return rc;

    /* Recover an interrupted replacement before starting another and never
     * overwrite an existing file with a replace-rename. */
    int primary = account_presence(ACCOUNT_NAME);
    int backup = account_presence(ACCOUNT_BACKUP_NAME);
    if (primary == OS_USER_ACCOUNT_NOT_FOUND &&
        backup == OS_USER_ACCOUNT_OK) {
        if (vfs_rename_noreplace(ACCOUNT_BACKUP_PATH,
                                 OS_USER_ACCOUNT_PATH) != 0)
            return OS_USER_ACCOUNT_ERROR;
    } else if (primary == OS_USER_ACCOUNT_OK) {
        if (backup == OS_USER_ACCOUNT_OK &&
            vfs_unlink(ACCOUNT_BACKUP_PATH) != 0)
            return OS_USER_ACCOUNT_ERROR;
        if (backup != OS_USER_ACCOUNT_OK &&
            backup != OS_USER_ACCOUNT_NOT_FOUND)
            return backup;
    } else return OS_USER_ACCOUNT_ERROR;

    rc = account_write_temp(account);
    if (rc != OS_USER_ACCOUNT_OK) return rc;
    rc = vfs_rename_noreplace(OS_USER_ACCOUNT_PATH, ACCOUNT_BACKUP_PATH);
    if (rc) {
        (void)vfs_unlink(ACCOUNT_TEMP_PATH);
        return OS_USER_ACCOUNT_ERROR;
    }
    rc = vfs_rename_noreplace(ACCOUNT_TEMP_PATH, OS_USER_ACCOUNT_PATH);
    if (rc) {
        (void)vfs_rename_noreplace(ACCOUNT_BACKUP_PATH,
                                   OS_USER_ACCOUNT_PATH);
        (void)vfs_unlink(ACCOUNT_TEMP_PATH);
        return OS_USER_ACCOUNT_ERROR;
    }
    (void)vfs_unlink(ACCOUNT_BACKUP_PATH);
    return OS_USER_ACCOUNT_OK;
}
