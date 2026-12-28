#include "sysfs_vfs.h"
#include "vfs.h"
#include "../mm/kmalloc.h"
#include "../string.h"

typedef enum {
    SYSFS_ENTRY_DIRECTORY,
    SYSFS_ENTRY_FILE,
    SYSFS_ENTRY_SYMLINK
} sysfs_entry_kind_t;

typedef struct {
    const char *path;
    sysfs_entry_kind_t kind;
    const char *content;
    const char *target;
} sysfs_entry_t;

/* The OS does not have a dynamic device tree yet. libdrm's DRM enumeration
 * only needs the char-device link and the PCI uevent/vendor metadata for the
 * unique VirtIO-GPU function exposed by this machine. */
static const sysfs_entry_t sysfs_entries[] = {
    { "/", SYSFS_ENTRY_DIRECTORY, 0, 0 },
    { "/dev", SYSFS_ENTRY_DIRECTORY, 0, 0 },
    { "/dev/char", SYSFS_ENTRY_DIRECTORY, 0, 0 },
    { "/dev/char/226:128", SYSFS_ENTRY_DIRECTORY, 0, 0 },
    { "/dev/char/226:128/uevent", SYSFS_ENTRY_FILE,
      "DEVNAME=dri/renderD128\n", 0 },
    { "/dev/char/226:128/device", SYSFS_ENTRY_DIRECTORY, 0, 0 },
    { "/dev/char/226:128/device/drm", SYSFS_ENTRY_DIRECTORY, 0, 0 },
    { "/dev/char/226:128/device/drm/renderD128", SYSFS_ENTRY_FILE, "", 0 },
    { "/dev/char/226:128/device/uevent", SYSFS_ENTRY_FILE,
      "DRIVER=virtio-pci\nPCI_SLOT_NAME=0000:00:04.0\n", 0 },
    { "/dev/char/226:128/device/vendor", SYSFS_ENTRY_FILE, "0x1af4\n", 0 },
    { "/dev/char/226:128/device/device", SYSFS_ENTRY_FILE, "0x1050\n", 0 },
    { "/dev/char/226:128/device/subsystem_vendor", SYSFS_ENTRY_FILE,
      "0x1af4\n", 0 },
    { "/dev/char/226:128/device/subsystem_device", SYSFS_ENTRY_FILE,
      "0x1100\n", 0 },
    { "/dev/char/226:128/device/revision", SYSFS_ENTRY_FILE, "0x01\n", 0 },
    { "/dev/char/226:128/device/class", SYSFS_ENTRY_FILE, "0x030000\n", 0 },
    { "/dev/char/226:128/device/subsystem", SYSFS_ENTRY_SYMLINK, 0,
      "/sys/bus/pci" },
    { "/bus", SYSFS_ENTRY_DIRECTORY, 0, 0 },
    { "/bus/pci", SYSFS_ENTRY_DIRECTORY, 0, 0 }
};

#define SYSFS_ENTRY_COUNT \
    ((uint32_t)(sizeof(sysfs_entries) / sizeof(sysfs_entries[0])))

typedef struct {
    const sysfs_entry_t *entry;
    uint64_t offset;
} sysfs_file_t;

typedef struct {
    const sysfs_entry_t *entry;
    uint32_t cursor;
} sysfs_dir_t;

static const sysfs_entry_t *sysfs_lookup(const char *path) {
    if (!path) return 0;
    for (uint32_t i = 0; i < SYSFS_ENTRY_COUNT; ++i)
        if (strcmp(sysfs_entries[i].path, path) == 0)
            return &sysfs_entries[i];
    return 0;
}

static uint64_t sysfs_size(const sysfs_entry_t *entry) {
    return entry && entry->kind == SYSFS_ENTRY_FILE
        ? (uint64_t)strlen(entry->content) : 0U;
}

static void sysfs_fill_info(const sysfs_entry_t *entry, vfs_node_info_t *info) {
    memset(info, 0, sizeof(*info));
    info->inode = (uint64_t)(entry - sysfs_entries) + 1U;
    info->size = sysfs_size(entry);
    if (entry->kind == SYSFS_ENTRY_DIRECTORY) {
        info->mode = 0040000U | 0755U;
        info->flags = VFS_NODE_DIRECTORY;
    } else if (entry->kind == SYSFS_ENTRY_SYMLINK) {
        info->mode = 0120000U | 0777U;
    } else {
        info->mode = 0100000U | 0444U;
    }
}

static int sysfs_is_child(const char *directory, const char *candidate,
                          const char **name_out) {
    if (!directory || !candidate || !name_out) return 0;
    if (directory[0] == '/' && directory[1] == '\0') {
        if (candidate[0] != '/' || !candidate[1]) return 0;
        const char *name = candidate + 1;
        if (strchr(name, '/')) return 0;
        *name_out = name;
        return 1;
    }
    size_t length = strlen(directory);
    if (strncmp(candidate, directory, length) != 0 ||
        candidate[length] != '/')
        return 0;
    const char *name = candidate + length + 1;
    if (!*name || strchr(name, '/')) return 0;
    *name_out = name;
    return 1;
}

static int sysfs_open(void *context, const char *path, uint32_t flags,
                      void **private_file) {
    (void)context;
    if (!path || !private_file ||
        (flags & (VFS_OPEN_WRITE | VFS_OPEN_CREATE | VFS_OPEN_TRUNCATE |
                  VFS_OPEN_APPEND)))
        return -1;
    const sysfs_entry_t *entry = sysfs_lookup(path);
    if (!entry || entry->kind != SYSFS_ENTRY_FILE) return -1;
    sysfs_file_t *file = kmalloc(sizeof(*file));
    if (!file) return -1;
    file->entry = entry;
    file->offset = 0U;
    *private_file = file;
    return 0;
}

static int sysfs_read(void *private_file, void *buffer, size_t length,
                      size_t *bytes_read) {
    sysfs_file_t *file = private_file;
    if (!file || !file->entry || !bytes_read || (!buffer && length))
        return -1;
    *bytes_read = 0U;
    uint64_t size = sysfs_size(file->entry);
    if (file->offset >= size || !length) return 0;
    uint64_t available = size - file->offset;
    size_t amount = length;
    if ((uint64_t)amount > available) amount = (size_t)available;
    memcpy(buffer, file->entry->content + file->offset, amount);
    file->offset += amount;
    *bytes_read = amount;
    return 0;
}

static int sysfs_write(void *private_file, const void *buffer, size_t length,
                       size_t *bytes_written) {
    (void)private_file;
    (void)buffer;
    (void)length;
    if (bytes_written) *bytes_written = 0U;
    return -1;
}

static int sysfs_seek(void *private_file, uint64_t offset) {
    sysfs_file_t *file = private_file;
    if (!file || !file->entry || offset > sysfs_size(file->entry)) return -1;
    file->offset = offset;
    return 0;
}

static int sysfs_close(void *private_file) {
    if (!private_file) return -1;
    kfree(private_file);
    return 0;
}

static int sysfs_stat(void *context, const char *path, vfs_node_info_t *info) {
    (void)context;
    if (!path || !info) return -1;
    const sysfs_entry_t *entry = sysfs_lookup(path);
    if (!entry) return -1;
    sysfs_fill_info(entry, info);
    return 0;
}

static int sysfs_fstat(void *private_file, vfs_node_info_t *info) {
    sysfs_file_t *file = private_file;
    if (!file || !file->entry || !info) return -1;
    sysfs_fill_info(file->entry, info);
    return 0;
}

static int sysfs_opendir(void *context, const char *path, void **private_dir) {
    (void)context;
    if (!path || !private_dir) return -1;
    const sysfs_entry_t *entry = sysfs_lookup(path);
    if (!entry || entry->kind != SYSFS_ENTRY_DIRECTORY) return -1;
    sysfs_dir_t *directory = kmalloc(sizeof(*directory));
    if (!directory) return -1;
    directory->entry = entry;
    directory->cursor = 0U;
    *private_dir = directory;
    return 0;
}

static int sysfs_readdir(void *private_dir, vfs_dirent_t *entry) {
    sysfs_dir_t *directory = private_dir;
    if (!directory || !directory->entry || !entry) return -1;
    while (directory->cursor < SYSFS_ENTRY_COUNT) {
        const sysfs_entry_t *candidate =
            &sysfs_entries[directory->cursor++];
        const char *name = 0;
        if (!sysfs_is_child(directory->entry->path, candidate->path, &name))
            continue;
        memset(entry, 0, sizeof(*entry));
        size_t length = strlen(name);
        if (length > VFS_NAME_MAX) return -1;
        memcpy(entry->name, name, length + 1U);
        sysfs_fill_info(candidate, &entry->node);
        return 1;
    }
    return 0;
}

static int sysfs_closedir(void *private_dir) {
    if (!private_dir) return -1;
    kfree(private_dir);
    return 0;
}

static int sysfs_readlink(void *context, const char *path, char *buffer,
                          size_t capacity, size_t *length) {
    (void)context;
    if (!path || !buffer || !capacity || !length) return -1;
    const sysfs_entry_t *entry = sysfs_lookup(path);
    if (!entry || entry->kind != SYSFS_ENTRY_SYMLINK || !entry->target)
        return -1;
    size_t target_length = strlen(entry->target);
    if (target_length >= capacity) return -1;
    memcpy(buffer, entry->target, target_length + 1U);
    *length = target_length;
    return 0;
}

static const vfs_backend_t sysfs_backend = {
    .open = sysfs_open,
    .read = sysfs_read,
    .write = sysfs_write,
    .seek = sysfs_seek,
    .close = sysfs_close,
    .stat = sysfs_stat,
    .opendir = sysfs_opendir,
    .readdir = sysfs_readdir,
    .closedir = sysfs_closedir,
    .fstat = sysfs_fstat,
    .readlink = sysfs_readlink
};

int sysfs_vfs_mount(const char *mount_point) {
    if (!mount_point) return -1;
    return vfs_mount(mount_point, &sysfs_backend, 0);
}
