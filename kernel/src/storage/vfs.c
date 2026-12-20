#include "vfs.h"

#include "../mm/kmalloc.h"
#include "../mm/pmm.h"
#include "../string.h"
#include "../sync.h"

#define VFS_MOUNT_LIMIT 12

typedef struct {
    char path[64];
    const vfs_backend_t *backend;
    void *context;
} vfs_mount_t;

struct vfs_file {
    const vfs_backend_t *backend;
    void *mount_context;
    void *private_file;
    uint32_t flags;
    uint32_t refs;
    uint8_t append;
    uint64_t position;
};

typedef struct {
    uint64_t *frames;
    uint64_t size;
    uint64_t capacity_pages;
    uint64_t position;
    uint64_t inode;
} vfs_memfd_t;

struct vfs_dir {
    const vfs_backend_t *backend;
    void *private_dir;
    char path[4096];
    uint64_t position;
    uint32_t refs;
    uint8_t has_pending;
    vfs_dirent_t pending;
};

static vfs_mount_t mounts[VFS_MOUNT_LIMIT];
static uint32_t mount_count;
static uint8_t mounts_sealed;
static spinlock_t vfs_mount_lock = SPINLOCK_INIT;
static uint64_t vfs_memfd_next_inode = 1;

static int memfd_open(void *context, const char *path, uint32_t flags,
                      void **private_file) {
    (void)context; (void)path; (void)flags; (void)private_file;
    return -1;
}

static int memfd_read(void *opaque, void *buffer, size_t length,
                      size_t *bytes_read) {
    vfs_memfd_t *memfd = opaque;
    if (!memfd || (!buffer && length) || !bytes_read) return -1;
    uint64_t available = memfd->position < memfd->size
        ? memfd->size - memfd->position : 0;
    size_t amount = available < length ? (size_t)available : length;
    size_t copied = 0;
    while (copied < amount) {
        uint64_t cursor = memfd->position + copied;
        uint64_t page = cursor / PAGE_SIZE;
        size_t in_page = (size_t)(cursor & (PAGE_SIZE - 1));
        size_t chunk = PAGE_SIZE - in_page;
        if (chunk > amount - copied) chunk = amount - copied;
        memcpy((uint8_t *)buffer + copied,
               (uint8_t *)pmm_phys_to_virt(memfd->frames[page]) + in_page,
               chunk);
        copied += chunk;
    }
    memfd->position += amount;
    *bytes_read = amount;
    return 0;
}

static int memfd_grow(vfs_memfd_t *memfd, uint64_t requested) {
    if (requested > VFS_MEMFD_MAX_SIZE) return -1;
    uint64_t required_pages = requested / PAGE_SIZE +
                              (requested % PAGE_SIZE != 0);
    if (required_pages <= memfd->capacity_pages) return 0;
    uint64_t capacity_pages = memfd->capacity_pages
        ? memfd->capacity_pages : 1;
    while (capacity_pages < required_pages) {
        if (capacity_pages > (VFS_MEMFD_MAX_SIZE / PAGE_SIZE) / 2) {
            capacity_pages = VFS_MEMFD_MAX_SIZE / PAGE_SIZE;
            break;
        }
        capacity_pages *= 2;
    }
    uint64_t *frames = kmalloc((size_t)(capacity_pages * sizeof(*frames)));
    if (!frames) return -1;
    if (memfd->capacity_pages)
        memcpy(frames, memfd->frames,
               (size_t)(memfd->capacity_pages * sizeof(*frames)));
    uint64_t allocated = memfd->capacity_pages;
    for (; allocated < capacity_pages; ++allocated) {
        frames[allocated] = pmm_alloc_user_frames(1);
        if (!frames[allocated]) break;
        memset((void *)pmm_phys_to_virt(frames[allocated]), 0, PAGE_SIZE);
    }
    if (allocated != capacity_pages) {
        while (allocated > memfd->capacity_pages)
            pmm_free_frames(frames[--allocated], 1);
        kfree(frames);
        return -1;
    }
    if (memfd->frames) kfree(memfd->frames);
    memfd->frames = frames;
    memfd->capacity_pages = capacity_pages;
    return 0;
}

static void memfd_zero_range(vfs_memfd_t *memfd, uint64_t start,
                             uint64_t end) {
    while (start < end) {
        uint64_t page = start / PAGE_SIZE;
        size_t in_page = (size_t)(start & (PAGE_SIZE - 1));
        size_t chunk = PAGE_SIZE - in_page;
        if (chunk > end - start) chunk = (size_t)(end - start);
        memset((uint8_t *)pmm_phys_to_virt(memfd->frames[page]) + in_page,
               0, chunk);
        start += chunk;
    }
}

static int memfd_write(void *opaque, const void *buffer, size_t length,
                       size_t *bytes_written) {
    vfs_memfd_t *memfd = opaque;
    if (!memfd || (!buffer && length) || !bytes_written ||
        memfd->position > VFS_MEMFD_MAX_SIZE ||
        length > VFS_MEMFD_MAX_SIZE - memfd->position)
        return -1;
    uint64_t end = memfd->position + length;
    if (memfd_grow(memfd, end) != 0) return -1;
    if (memfd->position > memfd->size)
        memfd_zero_range(memfd, memfd->size, memfd->position);
    size_t copied = 0;
    while (copied < length) {
        uint64_t cursor = memfd->position + copied;
        uint64_t page = cursor / PAGE_SIZE;
        size_t in_page = (size_t)(cursor & (PAGE_SIZE - 1));
        size_t chunk = PAGE_SIZE - in_page;
        if (chunk > length - copied) chunk = length - copied;
        memcpy((uint8_t *)pmm_phys_to_virt(memfd->frames[page]) + in_page,
               (const uint8_t *)buffer + copied, chunk);
        copied += chunk;
    }
    memfd->position = end;
    if (end > memfd->size) memfd->size = end;
    *bytes_written = length;
    return 0;
}

static int memfd_seek(void *opaque, uint64_t offset) {
    vfs_memfd_t *memfd = opaque;
    if (!memfd || offset > VFS_MEMFD_MAX_SIZE) return -1;
    memfd->position = offset;
    return 0;
}

static int memfd_close(void *opaque) {
    vfs_memfd_t *memfd = opaque;
    if (!memfd) return -1;
    for (uint64_t i = 0; i < memfd->capacity_pages; ++i)
        pmm_free_frames(memfd->frames[i], 1);
    if (memfd->frames) kfree(memfd->frames);
    kfree(memfd);
    return 0;
}

static int memfd_stat(void *context, const char *path,
                      vfs_node_info_t *info) {
    (void)context; (void)path; (void)info;
    return -1;
}

static int memfd_fstat(void *opaque, vfs_node_info_t *info) {
    vfs_memfd_t *memfd = opaque;
    if (!memfd || !info) return -1;
    *info = (vfs_node_info_t){
        .size = memfd->size,
        .inode = memfd->inode,
        .mode = 0100600U,
        .flags = 0,
    };
    return 0;
}

static int memfd_truncate(void *opaque, uint64_t size) {
    vfs_memfd_t *memfd = opaque;
    if (!memfd || memfd_grow(memfd, size) != 0) return -1;
    if (size != memfd->size)
        memfd_zero_range(memfd, size < memfd->size ? size : memfd->size,
                         size < memfd->size ? memfd->size : size);
    memfd->size = size;
    return 0;
}

static const vfs_backend_t memfd_backend = {
    .open = memfd_open,
    .read = memfd_read,
    .write = memfd_write,
    .seek = memfd_seek,
    .close = memfd_close,
    .stat = memfd_stat,
    .fstat = memfd_fstat,
    .truncate = memfd_truncate,
};

static int retain_reference(uint32_t *references) {
    uint32_t current = __atomic_load_n(references, __ATOMIC_ACQUIRE);
    while (current && current != UINT32_MAX) {
        if (__atomic_compare_exchange_n(references, &current, current + 1,
                                       0, __ATOMIC_ACQ_REL,
                                       __ATOMIC_ACQUIRE)) return 0;
    }
    return -1;
}

/* Drop one already-owned reference. The caller that observes the transition
 * from one to zero becomes the sole owner of backend close and object freeing. */
static int release_reference(uint32_t *references, int *last_reference) {
    uint32_t current = __atomic_load_n(references, __ATOMIC_ACQUIRE);
    while (current) {
        uint32_t next = current - 1;
        if (__atomic_compare_exchange_n(references, &current, next, 0,
                                        __ATOMIC_ACQ_REL,
                                        __ATOMIC_ACQUIRE)) {
            *last_reference = (next == 0);
            return 0;
        }
    }
    return -1;
}

static size_t bounded_length(const char *s, size_t limit) {
    size_t n = 0;
    if (!s) return limit;
    while (n < limit && s[n]) ++n;
    return n;
}

/* Keep path traversal out of every backend. Canonicalization belongs in the
 * future process-facing VFS service; this internal API rejects ambiguous
 * separators and dot components until that resolver exists. */
static int canonical_path(const char *path, size_t length) {
    if (!path || !length || path[0] != '/' || path[length - 1] == '/')
        return length == 1 && path && path[0] == '/';
    size_t component = 1;
    for (size_t i = 1; i <= length; ++i) {
        if (i < length && path[i] != '/') continue;
        size_t n = i - component;
        if (!n || (n == 1 && path[component] == '.') ||
            (n == 2 && path[component] == '.' && path[component + 1] == '.'))
            return 0;
        component = i + 1;
    }
    return 1;
}

int vfs_mount(const char *path, const vfs_backend_t *backend, void *context) {
    size_t n = bounded_length(path, sizeof(mounts[0].path));
    if (!backend || !backend->open || !backend->read || !backend->write ||
        !backend->seek || !backend->close || !backend->stat || n == 0 ||
        n >= sizeof(mounts[0].path) ||
        !canonical_path(path, n)) return -1;
    uint64_t flags = spin_lock_irqsave(&vfs_mount_lock);
    if (__atomic_load_n(&mounts_sealed, __ATOMIC_ACQUIRE)) {
        spin_unlock_irqrestore(&vfs_mount_lock, flags);
        return -1;
    }
    for (uint32_t i = 0; i < mount_count; ++i)
        if (strlen(mounts[i].path) == n &&
            memcmp(mounts[i].path, path, n) == 0) {
            spin_unlock_irqrestore(&vfs_mount_lock, flags);
            return -1;
        }
    if (mount_count == VFS_MOUNT_LIMIT) {
        spin_unlock_irqrestore(&vfs_mount_lock, flags);
        return -1;
    }
    memcpy(mounts[mount_count].path, path, n + 1);
    mounts[mount_count].backend = backend;
    mounts[mount_count].context = context;
    ++mount_count;
    spin_unlock_irqrestore(&vfs_mount_lock, flags);
    return 0;
}

void vfs_seal_mounts(void) {
    uint64_t flags = spin_lock_irqsave(&vfs_mount_lock);
    __atomic_store_n(&mounts_sealed, 1, __ATOMIC_RELEASE);
    spin_unlock_irqrestore(&vfs_mount_lock, flags);
}

static vfs_mount_t *find_mount(const char *path) {
    /* Pair with the boot-time seal so every CPU sees the finalized table. */
    (void)__atomic_load_n(&mounts_sealed, __ATOMIC_ACQUIRE);
    size_t path_len = bounded_length(path, 4096);
    if (!path || path_len == 0 || path_len >= 4096 ||
        !canonical_path(path, path_len)) return 0;
    uint64_t flags = spin_lock_irqsave(&vfs_mount_lock);
    vfs_mount_t *best = 0;
    size_t best_len = 0;
    for (uint32_t i = 0; i < mount_count; ++i) {
        size_t n = strlen(mounts[i].path);
        if (n > path_len || n < best_len ||
            memcmp(path, mounts[i].path, n) != 0) continue;
        if (n != 1 && path[n] && path[n] != '/') continue;
        best = &mounts[i];
        best_len = n;
    }
    spin_unlock_irqrestore(&vfs_mount_lock, flags);
    return best;
}

int vfs_open(const char *path, uint32_t flags, vfs_file_t **out) {
    const uint32_t valid = VFS_OPEN_READ | VFS_OPEN_WRITE | VFS_OPEN_CREATE |
                           VFS_OPEN_TRUNCATE | VFS_OPEN_APPEND;
    if (!out || (flags & ~valid) || !(flags & (VFS_OPEN_READ | VFS_OPEN_WRITE)) ||
        ((flags & (VFS_OPEN_TRUNCATE | VFS_OPEN_APPEND)) &&
         !(flags & VFS_OPEN_WRITE))) return -1;
    *out = 0;
    vfs_mount_t *mount = find_mount(path);
    if (!mount) return -1;
    size_t n = strlen(mount->path);
    const char *relative = path + n;
    if (!*relative) relative = "/";
    vfs_file_t *file = kmalloc(sizeof(*file));
    if (!file) return -1;
    file->backend = mount->backend;
    file->mount_context = mount->context;
    file->private_file = 0;
    file->flags = flags;
    file->refs = 1;
    file->append = (flags & VFS_OPEN_APPEND) != 0;
    file->position = 0;
    /* Some filesystems require write access internally to create a new file.
     * Keep that authority inside the backend handle: the VFS wrapper retains
     * the caller's original flags and will reject writes on a read-only open. */
    /* Append behavior is enforced here on each write so F_SETFL can change it
     * consistently across filesystem backends. */
    uint32_t backend_flags = flags & ~VFS_OPEN_APPEND;
    if ((flags & VFS_OPEN_CREATE) && !(flags & VFS_OPEN_WRITE))
        backend_flags |= VFS_OPEN_WRITE;
    if (file->backend->open(mount->context, relative, backend_flags,
                            &file->private_file) != 0) {
        kfree(file);
        return -1;
    }
    *out = file;
    return 0;
}

int vfs_create_memfd(uint32_t flags, vfs_file_t **out_file) {
    const uint32_t valid = VFS_OPEN_READ | VFS_OPEN_WRITE;
    if (!out_file || (flags & ~valid) ||
        !(flags & (VFS_OPEN_READ | VFS_OPEN_WRITE)))
        return -1;
    *out_file = NULL;
    vfs_memfd_t *memfd = kmalloc(sizeof(*memfd));
    vfs_file_t *file = kmalloc(sizeof(*file));
    if (!memfd || !file) {
        if (memfd) kfree(memfd);
        if (file) kfree(file);
        return -1;
    }
    memset(memfd, 0, sizeof(*memfd));
    memfd->inode = __atomic_add_fetch(&vfs_memfd_next_inode, 1,
                                      __ATOMIC_RELAXED);
    *file = (vfs_file_t){
        .backend = &memfd_backend,
        .mount_context = NULL,
        .private_file = memfd,
        .flags = flags,
        .refs = 1,
        .append = 0,
        .position = 0,
    };
    *out_file = file;
    return 0;
}

int vfs_file_is_memfd(vfs_file_t *file) {
    return file && file->backend == &memfd_backend;
}

int vfs_memfd_get_pages(vfs_file_t *file, uint64_t offset, uint64_t pages,
                        uint64_t *physical_pages) {
    if (!file || file->backend != &memfd_backend || !pages ||
        !physical_pages || (offset & (PAGE_SIZE - 1)) ||
        pages > VFS_MEMFD_MAX_SIZE / PAGE_SIZE ||
        offset > VFS_MEMFD_MAX_SIZE - pages * PAGE_SIZE)
        return -1;
    vfs_memfd_t *memfd = file->private_file;
    uint64_t end = offset + pages * PAGE_SIZE;
    uint64_t file_pages = memfd->size / PAGE_SIZE +
                          (memfd->size % PAGE_SIZE != 0);
    if (end > file_pages * PAGE_SIZE) return -1;
    uint64_t first = offset / PAGE_SIZE;
    for (uint64_t i = 0; i < pages; ++i)
        physical_pages[i] = memfd->frames[first + i];
    return 0;
}

int vfs_file_retain(vfs_file_t *file) {
    return file ? retain_reference(&file->refs) : -1;
}

int vfs_file_get_append(vfs_file_t *file) {
    return file ? file->append != 0 : -1;
}

int vfs_file_set_append(vfs_file_t *file, int enabled) {
    if (!file || (enabled != 0 && enabled != 1)) return -1;
    file->append = (uint8_t)enabled;
    return 0;
}

int vfs_read(vfs_file_t *file, void *buffer, size_t length, size_t *done) {
    if (!file || !(file->flags & VFS_OPEN_READ) || (!buffer && length) ||
        !done) return -1;
    *done = 0;
    if (!length) return 0;
    if (file->position > UINT64_MAX - length) return -1;
    vfs_node_info_t info;
    if (!file->backend->fstat ||
        file->backend->fstat(file->private_file, &info) != 0) return -1;
    int character = (info.flags & VFS_NODE_CHARACTER) != 0;
    if (!character && file->position >= info.size) return 0;
    if (!character && file->backend->seek(file->private_file,
                                          file->position) != 0)
        return -1;
    int rc = file->backend->read(file->private_file, buffer, length, done);
    if (rc != 0 || *done > length) return -1;
    if (!character) file->position += *done;
    return 0;
}

int vfs_write(vfs_file_t *file, const void *buffer, size_t length,
              size_t *done) {
    if (!file || !(file->flags & VFS_OPEN_WRITE) || (!buffer && length) ||
        !done) return -1;
    *done = 0;
    if (!length) return 0;
    vfs_node_info_t info;
    if (!file->backend->fstat ||
        file->backend->fstat(file->private_file, &info) != 0)
        return -1;
    if (info.flags & VFS_NODE_CHARACTER) {
        int rc = file->backend->write(file->private_file, buffer, length, done);
        return rc == 0 && *done <= length ? 0 : -1;
    }
    if (file->append) {
        file->position = info.size;
    } else {
        if (file->position > info.size &&
            (!file->backend->truncate ||
             file->backend->truncate(file->private_file, file->position) != 0))
            return -1;
    }
    if (file->position > UINT64_MAX - length ||
        file->backend->seek(file->private_file, file->position) != 0)
        return -1;
    int rc = file->backend->write(file->private_file, buffer, length, done);
    if (rc != 0 || *done > length) return -1;
    file->position += *done;
    return 0;
}

int vfs_seek(vfs_file_t *file, uint64_t offset) {
    if (!file) return -1;
    vfs_node_info_t info;
    if (!file->backend->fstat ||
        file->backend->fstat(file->private_file, &info) != 0) return -1;
    if (info.flags & VFS_NODE_CHARACTER) return -1;
    if (offset <= info.size &&
        file->backend->seek(file->private_file, offset) != 0) return -1;
    file->position = offset;
    return 0;
}

uint64_t vfs_tell(vfs_file_t *file) {
    return file ? file->position : UINT64_MAX;
}

int vfs_close(vfs_file_t *file) {
    if (!file) return -1;
    int last_reference = 0;
    if (release_reference(&file->refs, &last_reference) != 0) return -1;
    if (!last_reference) return 0;
    int result = file->backend->close(file->private_file);
    kfree(file);
    return result;
}

int vfs_fstat(vfs_file_t *file, vfs_node_info_t *info) {
    if (!file || !info || !file->backend->fstat) return -1;
    return file->backend->fstat(file->private_file, info);
}

int vfs_fstatfs(vfs_file_t *file, vfs_fs_info_t *info) {
    if (!file || !info || !file->backend->statfs) return -1;
    return file->backend->statfs(file->mount_context, info);
}

int vfs_sync(vfs_file_t *file, int data_only) {
    if (!file || (data_only != 0 && data_only != 1) ||
        !file->backend->sync) return -1;
    return file->backend->sync(file->private_file, data_only);
}

int vfs_truncate(vfs_file_t *file, uint64_t size) {
    if (!file || !(file->flags & VFS_OPEN_WRITE) ||
        !file->backend->truncate) return -1;
    return file->backend->truncate(file->private_file, size);
}

int vfs_stat(const char *path, vfs_node_info_t *info) {
    if (!info) return -1;
    vfs_mount_t *mount = find_mount(path);
    if (!mount) return -1;
    size_t n = strlen(mount->path);
    const char *relative = path + n;
    if (!*relative) relative = "/";
    return mount->backend->stat(mount->context, relative, info);
}

int vfs_chmod(const char *path, uint32_t mode) {
    vfs_mount_t *mount = find_mount(path);
    if (!mount || !mount->backend->chmod) return -1;
    size_t n = strlen(mount->path);
    const char *relative = path + n;
    if (!*relative) relative = "/";
    return mount->backend->chmod(mount->context, relative, mode);
}

int vfs_statfs(const char *path, vfs_fs_info_t *info) {
    if (!info) return -1;
    vfs_mount_t *mount = find_mount(path);
    if (!mount || !mount->backend->statfs) return -1;
    return mount->backend->statfs(mount->context, info);
}

int vfs_opendir(const char *path, vfs_dir_t **out) {
    if (!out) return -1;
    *out = 0;
    vfs_mount_t *mount = find_mount(path);
    if (!mount || !mount->backend->opendir || !mount->backend->readdir ||
        !mount->backend->closedir) return -1;
    size_t n = strlen(mount->path);
    const char *relative = path + n;
    if (!*relative) relative = "/";
    vfs_dir_t *dir = kmalloc(sizeof(*dir));
    if (!dir) return -1;
    dir->backend = mount->backend;
    dir->private_dir = 0;
    dir->position = 0;
    dir->refs = 1;
    /* kmalloc returns uninitialized storage. Without clearing this flag, a
     * stale heap byte makes vfs_readdir() return the (also uninitialized)
     * pending entry instead of reading the directory. KWin's font/plugin
     * scans hit this as an overlong, unterminated dirent name. */
    dir->has_pending = 0;
    memset(&dir->pending, 0, sizeof(dir->pending));
    memcpy(dir->path, path, strlen(path) + 1);
    if (dir->backend->opendir(mount->context, relative,
                              &dir->private_dir) != 0) {
        kfree(dir);
        return -1;
    }
    *out = dir;
    return 0;
}

int vfs_dir_retain(vfs_dir_t *dir) {
    return dir ? retain_reference(&dir->refs) : -1;
}

int vfs_dir_path(vfs_dir_t *dir, char *buffer, size_t capacity) {
    if (!dir || !buffer || !capacity) return -1;
    size_t length = strlen(dir->path);
    if (length >= capacity) return -1;
    memcpy(buffer, dir->path, length + 1);
    return 0;
}

uint64_t vfs_dir_position(vfs_dir_t *dir) {
    return dir ? dir->position : 0;
}

int vfs_dir_advance(vfs_dir_t *dir) {
    if (!dir || dir->position == UINT64_MAX) return -1;
    ++dir->position;
    return 0;
}

int vfs_readdir(vfs_dir_t *dir, vfs_dirent_t *entry) {
    if (!dir || !entry) return -1;
    if (dir->has_pending) {
        *entry = dir->pending;
        dir->has_pending = 0;
        return 1;
    }
    return dir->backend->readdir(dir->private_dir, entry);
}

int vfs_unread_dirent(vfs_dir_t *dir, const vfs_dirent_t *entry) {
    if (!dir || !entry || dir->has_pending) return -1;
    dir->pending = *entry;
    dir->has_pending = 1;
    return 0;
}

int vfs_closedir(vfs_dir_t *dir) {
    if (!dir) return -1;
    int last_reference = 0;
    if (release_reference(&dir->refs, &last_reference) != 0) return -1;
    if (!last_reference) return 0;
    int result = dir->backend->closedir(dir->private_dir);
    kfree(dir);
    return result;
}

int vfs_mkdir(const char *path) {
    vfs_mount_t *mount = find_mount(path);
    if (!mount || !mount->backend->mkdir) return -1;
    size_t n = strlen(mount->path);
    const char *relative = path + n;
    if (!*relative) return -1; /* mounted root already exists */
    return mount->backend->mkdir(mount->context, relative);
}

int vfs_unlink(const char *path) {
    vfs_mount_t *mount = find_mount(path);
    if (!mount || !mount->backend->unlink) return -1;
    size_t n = strlen(mount->path);
    const char *relative = path + n;
    if (!*relative) return -1; /* never remove a mount root */
    return mount->backend->unlink(mount->context, relative);
}

int vfs_rename(const char *old_path, const char *new_path) {
    vfs_mount_t *old_mount = find_mount(old_path);
    vfs_mount_t *new_mount = find_mount(new_path);
    if (!old_mount || !new_mount) return -1;
    if (old_mount != new_mount) return -2;
    if (!old_mount->backend->rename) return -1;
    size_t n = strlen(old_mount->path);
    const char *old_relative = old_path + n;
    const char *new_relative = new_path + n;
    if (!*old_relative || !*new_relative) return -1;
    return old_mount->backend->rename(old_mount->context, old_relative,
                                      new_relative);
}
