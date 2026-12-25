#include "vfs.h"
#include "fatfs_mount.h"

#include "../../../third_party/fatfs/include/ff.h"
#include "../mm/kmalloc.h"
#include "../string.h"
#include "../time/clock.h"

extern uint64_t apic_ticks(void);

#define FATFS_PATH_LIMIT 4096U

typedef struct {
    uint8_t drive;
    uint8_t read_only;
} fatfs_mount_context_t;

/* Keep the access mode immutable per registered mount. Re-registering the
 * same drive at another path must not turn an existing read-only mount into
 * a writable one through shared context state. */
static fatfs_mount_context_t mount_contexts[FF_VOLUMES][2];

/* VFS backends receive paths relative to the mount point (without the leading
 * slash except for the mount root). Normalize them to a FatFs root path. */
static char *fatfs_path(void *context, const char *path) {
    fatfs_mount_context_t *mount = context;
    if (!mount || mount->drive >= FF_VOLUMES || !path)
        return 0;
    while (*path == '/') ++path;
    size_t length = 0;
    while (length < FATFS_PATH_LIMIT && path[length]) ++length;
    if (length == FATFS_PATH_LIMIT) return 0;
    char *result = kmalloc(length + 4);
    if (!result) return 0;
    result[0] = (char)('0' + mount->drive);
    result[1] = ':';
    result[2] = '/';
    memcpy(result + 3, path, length + 1);
    return result;
}

typedef struct {
    FIL file;
    uint64_t inode;
    uint64_t timestamp;
    char *drive_path;
    uint8_t read_only;
} fatfs_file_t;

static int fatfs_is_leap_year(int year) {
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

static int fatfs_days_in_month(int year, int month) {
    static const int days[12] = {
        31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
    };
    if (month < 1 || month > 12) return 0;
    return days[month - 1] + (month == 2 && fatfs_is_leap_year(year) ? 1 : 0);
}

static uint64_t fatfs_datetime_to_unix(uint16_t date, uint16_t time) {
    int year = 1980 + ((date >> 9) & 0x7FU);
    int month = (date >> 5) & 0x0FU;
    int day = date & 0x1FU;
    int hour = (time >> 11) & 0x1FU;
    int minute = (time >> 5) & 0x3FU;
    int second = (time & 0x1FU) * 2;
    if (!date || month < 1 || month > 12 || day < 1 ||
        day > fatfs_days_in_month(year, month) || hour > 23 ||
        minute > 59 || second > 59)
        return 0;
    uint64_t days = 0;
    for (int y = 1970; y < year; ++y)
        days += 365U + (fatfs_is_leap_year(y) ? 1U : 0U);
    for (int m = 1; m < month; ++m)
        days += (uint64_t)fatfs_days_in_month(year, m);
    days += (uint64_t)(day - 1);
    return ((days * 24U + (uint64_t)hour) * 60U + (uint64_t)minute) * 60U +
           (uint64_t)second;
}

static int fatfs_unix_to_datetime(uint64_t seconds, uint16_t *date,
                                  uint16_t *time) {
    if (!date || !time || seconds < 315532800ULL) return -1;
    uint64_t days = seconds / 86400U;
    uint64_t remainder = seconds % 86400U;
    int year = 1970;
    while (year <= 2107) {
        uint64_t year_days = 365U + (fatfs_is_leap_year(year) ? 1U : 0U);
        if (days < year_days) break;
        days -= year_days;
        ++year;
    }
    if (year < 1980 || year > 2107) return -1;
    int month = 1;
    while (month <= 12) {
        uint64_t month_days =
            (uint64_t)fatfs_days_in_month(year, month);
        if (days < month_days) break;
        days -= month_days;
        ++month;
    }
    if (month > 12) return -1;
    int day = (int)days + 1;
    int hour = (int)(remainder / 3600U);
    remainder %= 3600U;
    int minute = (int)(remainder / 60U);
    int second = (int)(remainder % 60U);
    *date = (uint16_t)(((year - 1980) << 9) | (month << 5) | day);
    *time = (uint16_t)((hour << 11) | (minute << 5) | (second / 2));
    return 0;
}

DWORD get_fattime(void) {
    kernel_timespec64_t now;
    if (kernel_clock_get_realtime(apic_ticks(), &now) != 0 ||
        now.tv_sec < 315532800)
        return 0;
    uint16_t date = 0;
    uint16_t time = 0;
    if (fatfs_unix_to_datetime((uint64_t)now.tv_sec, &date, &time) != 0)
        return 0;
    uint32_t year = 1980U + ((date >> 9) & 0x7FU);
    uint32_t month = (date >> 5) & 0x0FU;
    uint32_t day = date & 0x1FU;
    uint32_t hour = (time >> 11) & 0x1FU;
    uint32_t minute = (time >> 5) & 0x3FU;
    uint32_t second_pair = time & 0x1FU;
    return ((year - 1980U) << 25) | (month << 21) | (day << 16) |
           (hour << 11) | (minute << 5) | second_pair;
}

static uint32_t fatfs_mode_from_attrs(uint8_t attributes) {
    int is_directory = (attributes & AM_DIR) != 0;
    int read_only = (attributes & AM_RDO) != 0;
    uint32_t type = is_directory ? 0040000U : 0100000U;
    uint32_t permissions = is_directory
        ? (read_only ? 0555U : 0755U)
        : (read_only ? 0444U : 0644U);
    return type | permissions;
}

static void fatfs_set_node_times(vfs_node_info_t *info, uint16_t date,
                                 uint16_t time) {
    uint64_t stamp = fatfs_datetime_to_unix(date, time);
    info->atime = stamp;
    info->mtime = stamp;
    info->ctime = stamp;
    info->birthtime = 0;
}

/* FAT has no inode numbers. The short directory entry's sector and offset
 * identify an open file. FatFs rejects renaming or deleting open files when
 * FF_FS_LOCK is enabled. Capture the location before its window is reused. */
static uint64_t fatfs_file_inode(const FIL *file) {
    if (!file || !file->obj.fs || !file->dir_ptr) return 0;
    uintptr_t first = (uintptr_t)file->obj.fs->win;
    uintptr_t entry = (uintptr_t)file->dir_ptr;
    if (entry < first || entry - first > FF_MAX_SS - 32U ||
        ((entry - first) & 31U)) return 0;
    uint64_t slot = (entry - first) / 32U;
    if ((uint64_t)file->dir_sect > (UINT64_MAX - slot - 1U) / (FF_MAX_SS / 32U))
        return 0;
    return (uint64_t)file->dir_sect * (FF_MAX_SS / 32U) + slot + 1U;
}

/* FAT does not expose an inode, but Linux stat/fstat and advisory-lock
 * identity both need a nonzero, stable number. Use the canonical FatFs drive
 * path (for example "0:/tmp/.wine-0/server/lock") as a deterministic fallback.
 * It matches path stat and open-file fstat while the path is unchanged; a
 * rename while open is a documented FAT limitation. */
static uint64_t fatfs_path_inode(const char *drive_path) {
    if (!drive_path) return 1;
    uint64_t hash = 1469598103934665603ULL;
    for (const unsigned char *cursor = (const unsigned char *)drive_path;
         *cursor; ++cursor) {
        hash ^= *cursor;
        hash *= 1099511628211ULL;
    }
    return hash ? hash : 1;
}

typedef struct {
    DIR dir;
} fatfs_dir_t;

static int fatfs_open(void *context, const char *path, uint32_t flags,
                      void **out) {
    fatfs_mount_context_t *mount = context;
    if (!mount || mount->drive >= FF_VOLUMES || !path || !out) return -1;
    if (mount->read_only &&
        (flags & (VFS_OPEN_WRITE | VFS_OPEN_APPEND | VFS_OPEN_CREATE |
                  VFS_OPEN_TRUNCATE)))
        return -1;
    BYTE mode = 0;
    if (flags & VFS_OPEN_READ) mode |= FA_READ;
    if (flags & VFS_OPEN_WRITE) mode |= FA_WRITE;
    if ((flags & VFS_OPEN_APPEND) && (flags & VFS_OPEN_TRUNCATE)) return -1;
    if (flags & VFS_OPEN_TRUNCATE) mode |= FA_CREATE_ALWAYS;
    else if (flags & VFS_OPEN_APPEND) mode |= FA_OPEN_APPEND;
    else if (flags & VFS_OPEN_CREATE) mode |= FA_OPEN_ALWAYS;
    fatfs_file_t *file = kmalloc(sizeof(*file));
    if (!file) return -1;
    memset(file, 0, sizeof(*file));
    file->read_only = mount->read_only;
    char *drive_path = fatfs_path(context, path);
    if (!drive_path || f_open(&file->file, drive_path, mode) != FR_OK) {
        kfree(drive_path);
        kfree(file);
        return -1;
    }
    FILINFO stat;
    memset(&stat, 0, sizeof(stat));
    if (f_stat(drive_path, &stat) == FR_OK)
        file->timestamp = fatfs_datetime_to_unix(stat.fdate, stat.ftime);
    file->drive_path = drive_path;
    file->inode = fatfs_file_inode(&file->file);
    *out = file;
    return 0;
}

static int fatfs_read(void *opaque, void *buffer, size_t length, size_t *done) {
    if (!opaque || (!buffer && length) || !done || length > UINT32_MAX)
        return -1;
    *done = 0;
    UINT count = 0;
    FRESULT result = f_read(&((fatfs_file_t *)opaque)->file, buffer,
                            (UINT)length, &count);
    *done = count;
    return result == FR_OK ? 0 : -1;
}

static int fatfs_write(void *opaque, const void *buffer, size_t length,
                       size_t *done) {
    if (!opaque || (!buffer && length) || !done || length > UINT32_MAX)
        return -1;
    *done = 0;
    fatfs_file_t *handle = opaque;
    if (handle->read_only) return -1;
    UINT count = 0;
    FRESULT result = f_write(&handle->file, buffer, (UINT)length, &count);
    *done = count;
    return result == FR_OK ? 0 : -1;
}

static int fatfs_seek(void *opaque, uint64_t offset) {
    if (!opaque || offset > (uint64_t)((FSIZE_t)~(FSIZE_t)0)) return -1;
    return f_lseek(&((fatfs_file_t *)opaque)->file, (FSIZE_t)offset) == FR_OK
               ? 0 : -1;
}

static int fatfs_close(void *opaque) {
    if (!opaque) return -1;
    fatfs_file_t *file = opaque;
    FRESULT result = f_close(&file->file);
    kfree(file->drive_path);
    kfree(file);
    return result == FR_OK ? 0 : -1;
}

static int fatfs_stat(void *context, const char *path, vfs_node_info_t *info) {
    if (!path || !info) return -1;
    /* FatFs f_stat() does not consistently return a FILINFO for the volume
     * root. The VFS mount root is always a directory, so report it directly. */
    if (path[0] == '/' && path[1] == '\0') {
        char root_path[4] = { '0', ':', '/', '\0' };
        if (context) {
            fatfs_mount_context_t *mount = context;
            root_path[0] = (char)('0' + (mount->drive < FF_VOLUMES
                                             ? mount->drive : 0));
        }
        info->size = 0;
        info->flags = VFS_NODE_DIRECTORY;
        info->inode = fatfs_path_inode(root_path);
        info->mode = 0040000U | 0755U;
        info->atime = 0;
        info->mtime = 0;
        info->ctime = 0;
        info->birthtime = 0;
        return 0;
    }
    char *drive_path = fatfs_path(context, path);
    FILINFO stat;
    if (!drive_path) return -1;
    uint64_t inode = fatfs_path_inode(drive_path);
    FRESULT result = f_stat(drive_path, &stat);
    kfree(drive_path);
    if (result != FR_OK) return -1;
    info->size = stat.fsize;
    info->flags = (stat.fattrib & AM_DIR) ? VFS_NODE_DIRECTORY : 0;
    info->inode = inode;
    info->mode = fatfs_mode_from_attrs(stat.fattrib);
    fatfs_set_node_times(info, stat.fdate, stat.ftime);
    return 0;
}

static int fatfs_fstat(void *opaque, vfs_node_info_t *info) {
    if (!opaque || !info) return -1;
    fatfs_file_t *handle = opaque;
    FIL *file = &handle->file;
    uint8_t attributes = file->obj.attr;
    if (handle->drive_path) {
        FILINFO stat;
        if (f_stat(handle->drive_path, &stat) == FR_OK) {
            attributes = stat.fattrib;
            uint64_t stamp = fatfs_datetime_to_unix(stat.fdate, stat.ftime);
            if (stamp) handle->timestamp = stamp;
        }
    }
    info->size = file->obj.objsize;
    info->flags = (attributes & AM_DIR) ? VFS_NODE_DIRECTORY : 0;
    info->inode = handle->drive_path
        ? fatfs_path_inode(handle->drive_path)
        : (handle->inode ? handle->inode : 1);
    info->mode = fatfs_mode_from_attrs(attributes);
    info->atime = handle->timestamp;
    info->mtime = handle->timestamp;
    info->ctime = handle->timestamp;
    info->birthtime = 0;
    return 0;
}

static int fatfs_sync(void *opaque, int data_only) {
    (void)data_only;
    if (!opaque) return -1;
    return f_sync(&((fatfs_file_t *)opaque)->file) == FR_OK ? 0 : -1;
}

static int fatfs_chmod(void *context, const char *path, uint32_t mode) {
    fatfs_mount_context_t *mount = context;
    if (!mount || mount->read_only || !path) return -1;
    char *drive_path = fatfs_path(context, path);
    if (!drive_path) return -1;
    BYTE attributes = (mode & 0222U) ? 0 : AM_RDO;
    FRESULT result = f_chmod(drive_path, attributes, AM_RDO);
    kfree(drive_path);
    return result == FR_OK ? 0 : -1;
}

static int fatfs_set_times(void *context, const char *path,
                           const vfs_node_info_t *times) {
    fatfs_mount_context_t *mount = context;
    if (!mount || mount->read_only || !path || !times) return -1;
    uint16_t date = 0;
    uint16_t time = 0;
    if (fatfs_unix_to_datetime(times->mtime, &date, &time) != 0)
        return -1;
    char *drive_path = fatfs_path(context, path);
    if (!drive_path) return -1;
    FILINFO info;
    memset(&info, 0, sizeof(info));
    info.fdate = date;
    info.ftime = time;
    FRESULT result = f_utime(drive_path, &info);
    kfree(drive_path);
    return result == FR_OK ? 0 : -1;
}

static int fatfs_truncate(void *opaque, uint64_t size) {
    if (!opaque || size > (uint64_t)((FSIZE_t)~(FSIZE_t)0)) return -1;
    fatfs_file_t *handle = opaque;
    if (handle->read_only) return -1;
    FIL *file = &handle->file;
    if (f_lseek(file, (FSIZE_t)size) != FR_OK) return -1;
    return f_truncate(file) == FR_OK ? 0 : -1;
}

/* MAP_SHARED of a regular FAT file (for example Wine's anonymous section
 * temp file) requires the backend to grow the file plus vfs_shared_get_pages.
 * FAT grows through ftruncate; extend to cover the requested range. */
static int fatfs_allocate(void *opaque, uint64_t offset, uint64_t length) {
    if (!opaque || !length || offset > (uint64_t)((FSIZE_t)~(FSIZE_t)0) ||
        length > (uint64_t)((FSIZE_t)~(FSIZE_t)0) - offset) return -1;
    fatfs_file_t *handle = opaque;
    if (handle->read_only) return -1;
    uint64_t end = offset + length;
    if (end <= handle->file.obj.objsize) return 0;
    return fatfs_truncate(opaque, end);
}

static int fatfs_opendir(void *context, const char *path, void **out) {
    if (!path || !out) return -1;
    fatfs_dir_t *dir = kmalloc(sizeof(*dir));
    if (!dir) return -1;
    memset(dir, 0, sizeof(*dir));
    char *drive_path = fatfs_path(context, path);
    if (!drive_path || f_opendir(&dir->dir, drive_path) != FR_OK) {
        kfree(drive_path);
        kfree(dir);
        return -1;
    }
    kfree(drive_path);
    *out = dir;
    return 0;
}

static int fatfs_readdir(void *opaque, vfs_dirent_t *entry) {
    if (!opaque || !entry) return -1;
    FILINFO info;
    if (f_readdir(&((fatfs_dir_t *)opaque)->dir, &info) != FR_OK) return -1;
    if (!info.fname[0]) return 0;
    size_t i = 0;
    while (i < sizeof(info.fname) && info.fname[i]) {
        if (i == VFS_NAME_MAX) return -1;
        entry->name[i] = info.fname[i];
        ++i;
    }
    if (i == sizeof(info.fname)) return -1;
    entry->name[i] = '\0';
    entry->node.size = info.fsize;
    entry->node.flags = (info.fattrib & AM_DIR) ? VFS_NODE_DIRECTORY : 0;
    entry->node.inode = 0;
    entry->node.mode = fatfs_mode_from_attrs(info.fattrib);
    fatfs_set_node_times(&entry->node, info.fdate, info.ftime);
    return 1;
}

static int fatfs_closedir(void *opaque) {
    if (!opaque) return -1;
    fatfs_dir_t *dir = opaque;
    FRESULT result = f_closedir(&dir->dir);
    kfree(dir);
    return result == FR_OK ? 0 : -1;
}

static int fatfs_mkdir(void *context, const char *path) {
    fatfs_mount_context_t *mount = context;
    if (!mount || mount->read_only) return -1;
    char *drive_path = fatfs_path(context, path);
    if (!drive_path) return -1;
    FRESULT result = f_mkdir(drive_path);
    kfree(drive_path);
    return result == FR_OK ? 0 : -1;
}

static int fatfs_unlink(void *context, const char *path) {
    fatfs_mount_context_t *mount = context;
    if (!mount || mount->read_only) return -1;
    char *drive_path = fatfs_path(context, path);
    if (!drive_path) return -1;
    FRESULT result = f_unlink(drive_path);
    kfree(drive_path);
    return result == FR_OK ? 0 : -1;
}

static int fatfs_rename(void *context, const char *old_path,
                        const char *new_path, int no_replace) {
    fatfs_mount_context_t *mount = context;
    if (!mount || mount->read_only) return -1;
    char *old_drive_path = fatfs_path(context, old_path);
    char *new_drive_path = fatfs_path(context, new_path);
    if (!old_drive_path || !new_drive_path) {
        kfree(old_drive_path);
        kfree(new_drive_path);
        return -1;
    }
    FRESULT result = f_rename(old_drive_path, new_drive_path);
    kfree(old_drive_path);
    kfree(new_drive_path);
    if (no_replace && result == FR_EXIST) return VFS_RENAME_EXISTS;
    return result == FR_OK ? 0 : -1;
}

static int fatfs_statfs(void *context, vfs_fs_info_t *info) {
    fatfs_mount_context_t *mount = context;
    if (!mount || mount->drive >= FF_VOLUMES || !info) return -1;
    char drive_path[] = { (char)('0' + mount->drive), ':', '/', '\0' };
    DWORD free_clusters = 0;
    FATFS *filesystem = 0;
    if (f_getfree(drive_path, &free_clusters, &filesystem) != FR_OK ||
        !filesystem || filesystem->n_fatent < 2 || !filesystem->csize)
        return -1;
    memset(info, 0, sizeof(*info));
    info->type = 0x4D44U; /* MSDOS_SUPER_MAGIC */
    info->block_size = (uint64_t)filesystem->csize * FF_MIN_SS;
    info->blocks = filesystem->n_fatent - 2U;
    info->free_blocks = free_clusters;
    info->available_blocks = free_clusters;
    info->fsid[0] = mount->drive;
    info->name_max = 255;
    info->flags = mount->read_only ? 1U : 0U; /* ST_RDONLY */
    return 0;
}

static const vfs_backend_t fatfs_backend = {
    .open = fatfs_open,
    .read = fatfs_read,
    .write = fatfs_write,
    .seek = fatfs_seek,
    .close = fatfs_close,
    .stat = fatfs_stat,
    .opendir = fatfs_opendir,
    .readdir = fatfs_readdir,
    .closedir = fatfs_closedir,
    .mkdir = fatfs_mkdir,
    .chmod = fatfs_chmod,
    .set_times = fatfs_set_times,
    .unlink = fatfs_unlink,
    .rename = fatfs_rename,
    .fstat = fatfs_fstat,
    .statfs = fatfs_statfs,
    .sync = fatfs_sync,
    .truncate = fatfs_truncate,
    .allocate = fatfs_allocate
};

int fatfs_vfs_register_root(void) {
    return fatfs_vfs_register_drive(0, "/");
}

int fatfs_vfs_register_drive(uint8_t drive, const char *mount_point) {
    if (drive >= FF_VOLUMES || !mount_point) return -1;
    fatfs_mount_context_t *mount = &mount_contexts[drive][0];
    mount->drive = drive;
    mount->read_only = 0;
    return vfs_mount(mount_point, &fatfs_backend, mount);
}

int fatfs_vfs_register_drive_readonly(uint8_t drive,
                                      const char *mount_point) {
    if (drive >= FF_VOLUMES || !mount_point) return -1;
    fatfs_mount_context_t *mount = &mount_contexts[drive][1];
    mount->drive = drive;
    mount->read_only = 1;
    return vfs_mount(mount_point, &fatfs_backend, mount);
}
