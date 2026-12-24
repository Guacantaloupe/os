#include "module_vfs.h"

#include "vfs.h"

#include "../boot.h"
#include "../mm/kmalloc.h"
#include "../string.h"

typedef struct {
    const uint8_t *bytes;
    uint64_t size;
    uint64_t position;
    uint64_t inode;
} module_file_t;

typedef struct {
    uint64_t cursor;
} module_dir_t;

static int module_tag_filename(const char *tag, const char **name_out,
                               size_t *length_out) {
    if (!tag || !name_out || !length_out || tag[0] != 'l' || tag[1] != 'i' ||
        tag[2] != 'b' || tag[3] != ':') return 0;
    const char *name = tag + 4;
    size_t length = 0;
    for (const char *cursor = name; *cursor; ++cursor) {
        char c = *cursor;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '_' ||
              c == '+' || c == '-'))
            return 0;
        if (++length > 123U) return 0;
    }
    if (!length || strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return 0;
    *name_out = name;
    *length_out = length;
    return 1;
}

/* Resolve only a single library filename beneath /lib. Boot-module names are
 * not paths, so rejecting separators and traversal components keeps this
 * adapter from turning a module tag into an arbitrary VFS lookup. */
static int module_lookup(const char *path, char *tag, uint64_t tag_capacity,
                         uint32_t *inode, const char **bytes,
                         uint64_t *size) {
    if (!path || !tag || tag_capacity < 5U || !inode || !bytes || !size ||
        path[0] != '/') return -1;

    const char *name = path + 1;
    if (!*name || strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return -1;
    uint64_t name_length = 0;
    for (const char *cursor = name; *cursor; ++cursor) {
        char c = *cursor;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '_' ||
              c == '+' || c == '-'))
            return -1;
        if (++name_length > tag_capacity - 5U) return -1;
    }

    tag[0] = 'l';
    tag[1] = 'i';
    tag[2] = 'b';
    tag[3] = ':';
    memcpy(tag + 4, name, (size_t)name_length + 1U);

    uint64_t count = 0;
    if (boot_module_list_count(&count) != 0) return -1;
    for (uint64_t index = 0; index < count; ++index) {
        char candidate[128];
        const char *candidate_bytes = 0;
        uint64_t candidate_size = 0;
        if (boot_module_get_info(index, candidate, sizeof(candidate),
                                 &candidate_bytes, &candidate_size) != 0 ||
            strcmp(candidate, tag) != 0)
            continue;
        if (index > UINT32_MAX - 2U) return -1;
        *inode = (uint32_t)index + 2U;
        *bytes = candidate_bytes;
        *size = candidate_size;
        return candidate_bytes && candidate_size ? 0 : -1;
    }
    return -1;
}

static int module_open(void *context, const char *path, uint32_t flags,
                       void **out) {
    (void)context;
    if (!path || !out || !(flags & VFS_OPEN_READ) ||
        (flags & (VFS_OPEN_WRITE | VFS_OPEN_CREATE | VFS_OPEN_TRUNCATE |
                  VFS_OPEN_APPEND))) return -1;
    *out = 0;
    char tag[128];
    uint32_t inode = 0;
    const char *bytes = 0;
    uint64_t size = 0;
    if (module_lookup(path, tag, sizeof(tag), &inode, &bytes, &size) != 0)
        return -1;
    module_file_t *file = kmalloc(sizeof(*file));
    if (!file) return -1;
    file->bytes = (const uint8_t *)bytes;
    file->size = size;
    file->position = 0;
    file->inode = inode;
    *out = file;
    return 0;
}

static int module_read(void *opaque, void *buffer, size_t length,
                       size_t *bytes_read) {
    module_file_t *file = opaque;
    if (!file || (!buffer && length) || !bytes_read) return -1;
    *bytes_read = 0;
    if (file->position >= file->size || !length) return 0;
    uint64_t available = file->size - file->position;
    size_t amount = length;
    if ((uint64_t)amount > available) amount = (size_t)available;
    memcpy(buffer, file->bytes + file->position, amount);
    file->position += amount;
    *bytes_read = amount;
    return 0;
}

static int module_write(void *opaque, const void *buffer, size_t length,
                        size_t *bytes_written) {
    (void)opaque;
    (void)buffer;
    (void)length;
    if (bytes_written) *bytes_written = 0;
    return -1;
}

static int module_seek(void *opaque, uint64_t offset) {
    module_file_t *file = opaque;
    if (!file || offset > file->size) return -1;
    file->position = offset;
    return 0;
}

static int module_close(void *opaque) {
    if (!opaque) return -1;
    kfree(opaque);
    return 0;
}

static int module_info_path(const char *path, vfs_node_info_t *info) {
    if (!path || !info) return -1;
    if (strcmp(path, "/") == 0) {
        info->size = 0;
        info->inode = 1;
        info->mode = 0040555U;
        info->flags = VFS_NODE_DIRECTORY;
        info->atime = 0;
        info->mtime = 0;
        info->ctime = 0;
        info->birthtime = 0;
        return 0;
    }
    char tag[128];
    uint32_t inode = 0;
    const char *bytes = 0;
    uint64_t size = 0;
    if (module_lookup(path, tag, sizeof(tag), &inode, &bytes, &size) != 0)
        return -1;
    info->size = size;
    info->inode = inode;
    info->mode = 0100444U;
    info->flags = 0;
    info->atime = 0;
    info->mtime = 0;
    info->ctime = 0;
    info->birthtime = 0;
    return 0;
}

static int module_stat(void *context, const char *path,
                       vfs_node_info_t *info) {
    (void)context;
    return module_info_path(path, info);
}

static int module_fstat(void *opaque, vfs_node_info_t *info) {
    module_file_t *file = opaque;
    if (!file || !info) return -1;
    info->size = file->size;
    info->inode = file->inode;
    info->mode = 0100444U;
    info->flags = 0;
    info->atime = 0;
    info->mtime = 0;
    info->ctime = 0;
    info->birthtime = 0;
    return 0;
}

static int module_opendir(void *context, const char *path, void **out) {
    (void)context;
    if (!path || !out || strcmp(path, "/") != 0) return -1;
    *out = 0;
    module_dir_t *directory = kmalloc(sizeof(*directory));
    if (!directory) return -1;
    directory->cursor = 0;
    *out = directory;
    return 0;
}

static int module_readdir(void *opaque, vfs_dirent_t *entry) {
    module_dir_t *directory = opaque;
    if (!directory || !entry) return -1;
    uint64_t count = 0;
    if (boot_module_list_count(&count) != 0) return -1;
    while (directory->cursor < count) {
        uint64_t index = directory->cursor++;
        char tag[128];
        const char *bytes = 0;
        uint64_t size = 0;
        const char *name = 0;
        size_t length = 0;
        if (boot_module_get_info(index, tag, sizeof(tag), &bytes, &size) != 0 ||
            !module_tag_filename(tag, &name, &length) || !bytes || !size)
            continue;
        if (length > VFS_NAME_MAX || index > UINT32_MAX - 2U)
            continue;
        memset(entry, 0, sizeof(*entry));
        memcpy(entry->name, name, length + 1U);
        entry->node.size = size;
        entry->node.inode = (uint32_t)index + 2U;
        entry->node.mode = 0100444U;
        return 1;
    }
    return 0;
}

static int module_closedir(void *opaque) {
    if (!opaque) return -1;
    kfree(opaque);
    return 0;
}

static int module_statfs(void *context, vfs_fs_info_t *info) {
    (void)context;
    if (!info) return -1;
    uint64_t count = 0, file_count = 0, total_bytes = 0;
    if (boot_module_list_count(&count) != 0) return -1;
    for (uint64_t index = 0; index < count; ++index) {
        char tag[128];
        const char *bytes = 0;
        uint64_t size = 0;
        const char *name = 0;
        size_t name_length = 0;
        if (boot_module_get_info(index, tag, sizeof(tag), &bytes, &size) != 0 ||
            !module_tag_filename(tag, &name, &name_length) || !bytes || !size)
            continue;
        (void)name;
        (void)name_length;
        if (total_bytes > UINT64_MAX - size) return -1;
        total_bytes += size;
        ++file_count;
    }
    if (!file_count) return -1;
    memset(info, 0, sizeof(*info));
    info->type = 0x434F4445U; /* OS immutable boot-module filesystem. */
    info->block_size = 4096;
    info->blocks = total_bytes / info->block_size +
                   (total_bytes % info->block_size != 0);
    info->files = file_count;
    info->fsid[0] = 0x434F4445;
    info->fsid[1] = 0x4C4942;
    info->name_max = 123;
    info->flags = 1U; /* ST_RDONLY */
    return 0;
}

static const vfs_backend_t module_backend = {
    .open = module_open,
    .read = module_read,
    .write = module_write,
    .seek = module_seek,
    .close = module_close,
    .stat = module_stat,
    .opendir = module_opendir,
    .readdir = module_readdir,
    .closedir = module_closedir,
    .fstat = module_fstat,
    .statfs = module_statfs,
};

int module_vfs_mount(void) {
    if (vfs_mount("/lib", &module_backend, 0) != 0) return -1;
    /* glibc's x86-64 PT_INTERP names /lib64/ld-linux-x86-64.so.2. Expose the
     * same immutable module namespace there instead of rewriting interpreter
     * paths in real binaries. Library names that differ from the mlibc
     * runtime (for example libc.so.6 vs libc.so) coexist as distinct tags. */
    return vfs_mount("/lib64", &module_backend, 0);
}
