#include "vfs.h"
#include "fatfs_mount.h"

#include "../../../third_party/fatfs/include/ff.h"
#include "../mm/kmalloc.h"
#include "../string.h"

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
    uint8_t read_only;
} fatfs_file_t;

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
    kfree(drive_path);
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
    kfree(file);
    return result == FR_OK ? 0 : -1;
}

static int fatfs_stat(void *context, const char *path, vfs_node_info_t *info) {
    if (!path || !info) return -1;
    /* FatFs f_stat() does not consistently return a FILINFO for the volume
     * root. The VFS mount root is always a directory, so report it directly. */
    if (path[0] == '/' && path[1] == '\0') {
        info->size = 0;
        info->flags = VFS_NODE_DIRECTORY;
        info->inode = 0;
        info->mode = 0040000U | 0755U;
        return 0;
    }
    char *drive_path = fatfs_path(context, path);
    FILINFO stat;
    if (!drive_path) return -1;
    FRESULT result = f_stat(drive_path, &stat);
    kfree(drive_path);
    if (result != FR_OK) return -1;
    info->size = stat.fsize;
    info->flags = (stat.fattrib & AM_DIR) ? VFS_NODE_DIRECTORY : 0;
    info->inode = 0;
    info->mode = (stat.fattrib & AM_DIR) ? 0040000U | 0755U
                                         : 0100000U | 0644U;
    return 0;
}

static int fatfs_fstat(void *opaque, vfs_node_info_t *info) {
    if (!opaque || !info) return -1;
    FIL *file = &((fatfs_file_t *)opaque)->file;
    info->size = file->obj.objsize;
    info->flags = (file->obj.attr & AM_DIR) ? VFS_NODE_DIRECTORY : 0;
    info->inode = ((fatfs_file_t *)opaque)->inode;
    info->mode = (file->obj.attr & AM_DIR) ? 0040000U | 0755U
                                           : 0100000U | 0644U;
    return 0;
}

static int fatfs_sync(void *opaque, int data_only) {
    (void)data_only;
    if (!opaque) return -1;
    return f_sync(&((fatfs_file_t *)opaque)->file) == FR_OK ? 0 : -1;
}

static int fatfs_truncate(void *opaque, uint64_t size) {
    if (!opaque || size > (uint64_t)((FSIZE_t)~(FSIZE_t)0)) return -1;
    fatfs_file_t *handle = opaque;
    if (handle->read_only) return -1;
    FIL *file = &handle->file;
    if (f_lseek(file, (FSIZE_t)size) != FR_OK) return -1;
    return f_truncate(file) == FR_OK ? 0 : -1;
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
    entry->node.mode = (info.fattrib & AM_DIR) ? 0040000U | 0755U
                                               : 0100000U | 0644U;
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
    .unlink = fatfs_unlink,
    .rename = fatfs_rename,
    .fstat = fatfs_fstat,
    .statfs = fatfs_statfs,
    .sync = fatfs_sync,
    .truncate = fatfs_truncate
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
