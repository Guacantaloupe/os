#include "system_boot.h"
#include "vfs.h"
#include "../rng.h"
#include "../kprintf.h"
#include "../syscall/syscall.h"

#define BOOT_TEMP_PATH OS_SYSTEM_BOOT_PATH "-tmp"
#define BOOT_BACKUP_PATH OS_SYSTEM_BOOT_PATH "-backup"
#define BOOT_NAME ".os-boot-state-v1"
#define BOOT_BACKUP_NAME BOOT_NAME "-backup"

typedef struct {
    os_system_boot_v1_t record;
    uint8_t checksum[32];
} boot_disk_record_t;

static void clear_record(void *buffer, size_t size) {
    volatile uint8_t *bytes = buffer;
    while (size--) *bytes++ = 0;
}

static int boot_presence(const char *name) {
    if (!vfs_is_mount_point("/data")) return -1;
    vfs_dir_t *dir = NULL;
    if (vfs_opendir("/data/system", &dir) != 0) return -1;
    vfs_dirent_t entry;
    int result = 0;
    for (;;) {
        int rc = vfs_readdir(dir, &entry);
        if (rc < 0) { result = -1; break; }
        if (!rc) break;
        if (strcmp(entry.name, name) == 0) { result = 1; break; }
    }
    if (vfs_closedir(dir) != 0) return -1;
    return result;
}

static int boot_load_path(const char *path, os_system_boot_v1_t *record) {
    vfs_node_info_t info;
    vfs_file_t *file = NULL;
    boot_disk_record_t disk;
    uint8_t checksum[32];
    int result = -1;
    if (vfs_stat(path, &info) != 0 ||
        info.size != sizeof(disk) || (info.flags & VFS_NODE_DIRECTORY) ||
        vfs_open(path, VFS_OPEN_READ, &file) != 0)
        return result;
    size_t count = 0;
    int rc = vfs_read(file, &disk, sizeof(disk), &count);
    if (vfs_close(file) != 0) rc = -1;
    if (!rc && count == sizeof(disk) && os_system_boot_valid(&disk.record) &&
        kernel_sha256_digest(&disk.record, sizeof(disk.record), checksum) == 0 &&
        memcmp(checksum, disk.checksum, sizeof(checksum)) == 0) {
        *record = disk.record;
        result = 0;
    }
    clear_record(checksum, sizeof(checksum));
    clear_record(&disk, sizeof(disk));
    return result;
}

int system_boot_load(os_system_boot_v1_t *record) {
    if (!record) return -1;
    int presence = boot_presence(BOOT_NAME);
    if (presence < 0) return -1;
    if (presence > 0) return boot_load_path(OS_SYSTEM_BOOT_PATH, record);
    presence = boot_presence(BOOT_BACKUP_NAME);
    if (presence < 0) return -1;
    if (presence > 0) return boot_load_path(BOOT_BACKUP_PATH, record);
    return -2; /* absent */
}

static int boot_write_temp(const os_system_boot_v1_t *record) {
    if (!os_system_boot_valid(record)) return -1;
    boot_disk_record_t disk = {.record = *record};
    if (kernel_sha256_digest(record, sizeof(*record), disk.checksum) != 0) {
        clear_record(&disk, sizeof(disk));
        return -1;
    }
    vfs_file_t *file = NULL;
    int rc = vfs_open(BOOT_TEMP_PATH,
        VFS_OPEN_WRITE | VFS_OPEN_CREATE | VFS_OPEN_TRUNCATE, &file);
    if (!rc) {
        size_t count = 0;
        rc = vfs_write(file, &disk, sizeof(disk), &count);
        if (count != sizeof(disk)) rc = -1;
        if (!rc) rc = vfs_sync(file, 0);
        if (vfs_close(file) != 0) rc = -1;
        if (rc) (void)vfs_unlink(BOOT_TEMP_PATH);
    }
    clear_record(&disk, sizeof(disk));
    return rc ? -1 : 0;
}

int system_boot_create(const os_system_boot_v1_t *record) {
    if (!os_system_boot_valid(record)) return -1;
    int primary = boot_presence(BOOT_NAME);
    int backup = boot_presence(BOOT_BACKUP_NAME);
    if (primary < 0 || backup < 0) return -1;
    if (primary > 0 || backup > 0) return -1;
    if (boot_write_temp(record) != 0) return -1;
    if (vfs_rename_noreplace(BOOT_TEMP_PATH, OS_SYSTEM_BOOT_PATH) != 0) {
        (void)vfs_unlink(BOOT_TEMP_PATH);
        return -1;
    }
    return 0;
}

int system_boot_replace(const os_system_boot_v1_t *record) {
    os_system_boot_v1_t old = {0};
    if (!os_system_boot_valid(record)) return -1;
    if (system_boot_load(&old) != 0) {
        clear_record(&old, sizeof(old));
        return -1;
    }
    clear_record(&old, sizeof(old));
    int primary = boot_presence(BOOT_NAME);
    int backup = boot_presence(BOOT_BACKUP_NAME);
    if (primary < 0 || backup < 0) return -1;
    if (primary == 0 && backup > 0) {
        if (vfs_rename_noreplace(BOOT_BACKUP_PATH, OS_SYSTEM_BOOT_PATH) != 0)
            return -1;
    } else if (primary > 0) {
        if (backup > 0 && vfs_unlink(BOOT_BACKUP_PATH) != 0) return -1;
    } else return -1;
    if (boot_write_temp(record) != 0) return -1;
    if (vfs_rename_noreplace(OS_SYSTEM_BOOT_PATH, BOOT_BACKUP_PATH) != 0) {
        (void)vfs_unlink(BOOT_TEMP_PATH);
        return -1;
    }
    if (vfs_rename_noreplace(BOOT_TEMP_PATH, OS_SYSTEM_BOOT_PATH) != 0) {
        (void)vfs_rename_noreplace(BOOT_BACKUP_PATH, OS_SYSTEM_BOOT_PATH);
        (void)vfs_unlink(BOOT_TEMP_PATH);
        return -1;
    }
    (void)vfs_unlink(BOOT_BACKUP_PATH);
    return 0;
}

/* Discard a damaged boot record.  Boot health is not a credential: falling
 * back to a fresh record plus a recovery request is safer than refusing to
 * boot the only local account, and the recovery menu makes the loss visible.
 * Returns 1 when a damaged record was removed. */
static int boot_discard_damaged(void) {
    int removed = 0;
    if (boot_presence(BOOT_NAME) > 0) {
        if (vfs_unlink(OS_SYSTEM_BOOT_PATH) == 0) removed = 1;
    }
    if (boot_presence(BOOT_BACKUP_NAME) > 0) {
        if (vfs_unlink(BOOT_BACKUP_PATH) == 0) removed = 1;
    }
    if (boot_presence(BOOT_NAME "-tmp") > 0)
        (void)vfs_unlink(BOOT_TEMP_PATH);
    return removed;
}

/* Kernel boot hook.  Call after /data/system is available and before the
 * desktop starts.  It records one boot attempt and raises recovery after
 * OS_SYSTEM_BOOT_MAX_ATTEMPTS unfinished boots.  Never blocks boot on a
 * storage failure: without /data there is nothing to recover from. */
void system_boot_note_start(void) {
    if (syscall_vfs_lock_acquire_kernel() != 0) return;
    os_system_boot_v1_t record = os_system_boot_default();
    int loaded = system_boot_load(&record);
    int damaged = 0;
    if (loaded == -1) {
        damaged = boot_discard_damaged();
        record = os_system_boot_default();
        record.flags |= OS_SYSTEM_BOOT_FLAG_RECOVERY_REQUESTED;
    }
    if (loaded == -2) record = os_system_boot_default();
    (void)os_system_boot_note_start(&record);
    int saved;
    if (loaded == -2 || (loaded == -1 && damaged))
        saved = system_boot_create(&record);
    else if (system_boot_replace(&record) == 0) saved = 0;
    else saved = -1;
    if (saved != 0) {
        kprintf("system-boot: boot state unavailable (%s); recovery tracking disabled\n",
                loaded == -2 ? "no record" : "storage error");
    } else {
        kprintf("system-boot: attempt=%u success=%u recovery=%u update=%u%s\n",
                (uint64_t)record.boot_attempts, (uint64_t)record.boot_successes,
                (uint64_t)record.recovery_entries, (uint64_t)record.update_state,
                damaged ? " (damaged record reset)" : "");
    }
    syscall_vfs_lock_release_kernel();
}

