#include "session_credential.h"
#include "vfs.h"
#include "../rng.h"

#define CREDENTIAL_TEMP_PATH OS_SESSION_CREDENTIAL_PATH "-tmp"
#define CREDENTIAL_NAME ".os-session-credential-v1"
#define CREDENTIAL_BACKUP_PATH OS_SESSION_CREDENTIAL_PATH "-backup"
#define CREDENTIAL_BACKUP_NAME CREDENTIAL_NAME "-backup"

typedef struct {
    os_session_credential_v1_t credential;
    uint8_t checksum[32];
} credential_disk_record_t;

static void clear_record(void *buffer, size_t size) {
    volatile uint8_t *bytes = buffer;
    while (size--) *bytes++ = 0;
}

static int valid_credential(const os_session_credential_v1_t *record) {
    return record && record->magic == OS_SESSION_CREDENTIAL_MAGIC &&
        record->version == OS_SESSION_CREDENTIAL_VERSION &&
        record->iterations == OS_SESSION_CREDENTIAL_ITERATIONS &&
        record->reserved == 0;
}

/* A failed stat can also mean an I/O error. Enumerate the mounted root to
 * distinguish an absent record from an unreadable existing one. */
static int credential_presence(const char *name) {
    if (!vfs_is_mount_point("/data")) return OS_SESSION_CREDENTIAL_NO_VOLUME;
    vfs_dir_t *dir = NULL;
    if (vfs_opendir("/data", &dir) != 0) return OS_SESSION_CREDENTIAL_ERROR;
    vfs_dirent_t entry;
    int result = OS_SESSION_CREDENTIAL_NOT_FOUND;
    for (;;) {
        int rc = vfs_readdir(dir, &entry);
        if (rc < 0) { result = OS_SESSION_CREDENTIAL_ERROR; break; }
        if (!rc) break;
        if (strcmp(entry.name, name) == 0) {
            result = OS_SESSION_CREDENTIAL_OK;
            break;
        }
    }
    if (vfs_closedir(dir) != 0) return OS_SESSION_CREDENTIAL_ERROR;
    return result;
}

static int credential_load_path(const char *path,
                                os_session_credential_v1_t *credential) {
    vfs_node_info_t info;
    vfs_file_t *file = NULL;
    credential_disk_record_t record;
    uint8_t checksum[32];
    int result = OS_SESSION_CREDENTIAL_ERROR;
    if (vfs_stat(path, &info) != 0 ||
        info.size != sizeof(record) || (info.flags & VFS_NODE_DIRECTORY) ||
        vfs_open(path, VFS_OPEN_READ, &file) != 0)
        return result;
    size_t count = 0;
    int rc = vfs_read(file, &record, sizeof(record), &count);
    if (vfs_close(file) != 0) rc = -1;
    if (!rc && count == sizeof(record) && valid_credential(&record.credential) &&
        kernel_sha256_digest(&record.credential, sizeof(record.credential), checksum) == 0 &&
        memcmp(checksum, record.checksum, sizeof(checksum)) == 0) {
        *credential = record.credential;
        result = OS_SESSION_CREDENTIAL_OK;
    }
    clear_record(checksum, sizeof(checksum));
    clear_record(&record, sizeof(record));
    return result;
}

int session_credential_load(os_session_credential_v1_t *credential) {
    if (!credential) return OS_SESSION_CREDENTIAL_ERROR;
    int presence = credential_presence(CREDENTIAL_NAME);
    if (presence == OS_SESSION_CREDENTIAL_OK)
        return credential_load_path(OS_SESSION_CREDENTIAL_PATH, credential);
    if (presence != OS_SESSION_CREDENTIAL_NOT_FOUND) return presence;
    /* A replacement interrupted between renames leaves the old record here. */
    presence = credential_presence(CREDENTIAL_BACKUP_NAME);
    if (presence == OS_SESSION_CREDENTIAL_OK)
        return credential_load_path(CREDENTIAL_BACKUP_PATH, credential);
    return presence;
}

static int credential_write_temp(const os_session_credential_v1_t *credential) {
    if (!valid_credential(credential)) return OS_SESSION_CREDENTIAL_ERROR;
    credential_disk_record_t record = {.credential = *credential};
    if (kernel_sha256_digest(credential, sizeof(*credential), record.checksum) != 0) {
        clear_record(&record, sizeof(record));
        return OS_SESSION_CREDENTIAL_ERROR;
    }
    vfs_file_t *file = NULL;
    int rc = vfs_open(CREDENTIAL_TEMP_PATH,
        VFS_OPEN_WRITE | VFS_OPEN_CREATE | VFS_OPEN_TRUNCATE, &file);
    if (!rc) {
        size_t count = 0;
        rc = vfs_write(file, &record, sizeof(record), &count);
        if (count != sizeof(record)) rc = -1;
        if (!rc) rc = vfs_sync(file, 0);
        if (vfs_close(file) != 0) rc = -1;
        if (rc) (void)vfs_unlink(CREDENTIAL_TEMP_PATH);
    }
    clear_record(&record, sizeof(record));
    return rc ? OS_SESSION_CREDENTIAL_ERROR : OS_SESSION_CREDENTIAL_OK;
}

int session_credential_create(const os_session_credential_v1_t *credential) {
    if (!valid_credential(credential)) return OS_SESSION_CREDENTIAL_ERROR;
    int presence = credential_presence(CREDENTIAL_NAME);
    if (presence == OS_SESSION_CREDENTIAL_OK) return OS_SESSION_CREDENTIAL_EXISTS;
    if (presence != OS_SESSION_CREDENTIAL_NOT_FOUND) return presence;
    presence = credential_presence(CREDENTIAL_BACKUP_NAME);
    if (presence == OS_SESSION_CREDENTIAL_OK) return OS_SESSION_CREDENTIAL_EXISTS;
    if (presence != OS_SESSION_CREDENTIAL_NOT_FOUND) return presence;
    int rc = credential_write_temp(credential);
    if (rc != OS_SESSION_CREDENTIAL_OK) return rc;
    rc = vfs_rename_noreplace(CREDENTIAL_TEMP_PATH, OS_SESSION_CREDENTIAL_PATH);
    if (rc) (void)vfs_unlink(CREDENTIAL_TEMP_PATH);
    return rc ? OS_SESSION_CREDENTIAL_ERROR : OS_SESSION_CREDENTIAL_OK;
}

int session_credential_replace(const os_session_credential_v1_t *credential) {
    os_session_credential_v1_t old = {0};
    if (!valid_credential(credential)) return OS_SESSION_CREDENTIAL_ERROR;
    int rc = session_credential_load(&old);
    clear_record(&old, sizeof(old));
    if (rc != OS_SESSION_CREDENTIAL_OK) return rc;

    /* Recover a previously interrupted replacement before starting another.
     * Never overwrite an existing file using the VFS replace-rename path. */
    int primary = credential_presence(CREDENTIAL_NAME);
    int backup = credential_presence(CREDENTIAL_BACKUP_NAME);
    if (primary == OS_SESSION_CREDENTIAL_NOT_FOUND &&
        backup == OS_SESSION_CREDENTIAL_OK) {
        if (vfs_rename_noreplace(CREDENTIAL_BACKUP_PATH,
                                 OS_SESSION_CREDENTIAL_PATH) != 0)
            return OS_SESSION_CREDENTIAL_ERROR;
    } else if (primary == OS_SESSION_CREDENTIAL_OK) {
        if (backup == OS_SESSION_CREDENTIAL_OK &&
            vfs_unlink(CREDENTIAL_BACKUP_PATH) != 0)
            return OS_SESSION_CREDENTIAL_ERROR;
        if (backup != OS_SESSION_CREDENTIAL_OK &&
            backup != OS_SESSION_CREDENTIAL_NOT_FOUND)
            return backup;
    } else return OS_SESSION_CREDENTIAL_ERROR;

    rc = credential_write_temp(credential);
    if (rc != OS_SESSION_CREDENTIAL_OK) return rc;
    rc = vfs_rename_noreplace(OS_SESSION_CREDENTIAL_PATH, CREDENTIAL_BACKUP_PATH);
    if (rc) {
        (void)vfs_unlink(CREDENTIAL_TEMP_PATH);
        return OS_SESSION_CREDENTIAL_ERROR;
    }
    rc = vfs_rename_noreplace(CREDENTIAL_TEMP_PATH, OS_SESSION_CREDENTIAL_PATH);
    if (rc) {
        (void)vfs_rename_noreplace(CREDENTIAL_BACKUP_PATH,
                                 OS_SESSION_CREDENTIAL_PATH);
        (void)vfs_unlink(CREDENTIAL_TEMP_PATH);
        return OS_SESSION_CREDENTIAL_ERROR;
    }
    (void)vfs_unlink(CREDENTIAL_BACKUP_PATH);
    return OS_SESSION_CREDENTIAL_OK;
}
