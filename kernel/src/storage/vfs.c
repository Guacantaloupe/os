#include "vfs.h"

#include "../obj/memobj.h"
#include "../mm/kmalloc.h"
#include "../mm/pmm.h"
#include "../string.h"
#include "../sync.h"

#define VFS_MOUNT_LIMIT 16

typedef struct {
    char path[64];
    const vfs_backend_t *backend;
    void *context;
} vfs_mount_t;

typedef struct vfs_shared_file vfs_shared_file_t;

struct vfs_file {
    const vfs_backend_t *backend;
    void *mount_context;
    void *private_file;
    uint32_t flags;
    uint32_t refs;
    uint8_t append;
    uint8_t nonblocking;
    uint64_t position;
    vfs_shared_file_t *shared;
    const void *lock_device;
    uint64_t lock_inode;
};

struct vfs_shared_file {
    const vfs_backend_t *backend;
    void *mount_context;
    uint64_t inode;
    uint64_t size;
    uint64_t pages;
    uint64_t *frames;
    uint32_t refs;
    vfs_shared_file_t *next;
};

/* VFS operations are serialized by the caller, including this cache. */
static vfs_shared_file_t *shared_files;

typedef struct {
    uint64_t *frames;
    uint64_t size;
    uint64_t capacity_pages;
    uint64_t position;
    uint64_t inode;
    uint32_t seals;
    uint8_t shared_mapped;
} vfs_memfd_t;

struct vfs_dir {
    const vfs_backend_t *backend;
    void *private_dir;
    char path[4096];
    uint64_t position;
    uint32_t refs;
    uint8_t has_pending;
    uint8_t nonblocking;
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
    if ((memfd->seals & (VFS_SEAL_WRITE | VFS_SEAL_FUTURE_WRITE)) ||
        ((memfd->seals & VFS_SEAL_GROW) && end > memfd->size)) return -1;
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
    if (!memfd || ((memfd->seals & VFS_SEAL_SHRINK) && size < memfd->size) ||
        ((memfd->seals & VFS_SEAL_GROW) && size > memfd->size) ||
        memfd_grow(memfd, size) != 0) return -1;
    if (size != memfd->size)
        memfd_zero_range(memfd, size < memfd->size ? size : memfd->size,
                         size < memfd->size ? memfd->size : size);
    memfd->size = size;
    return 0;
}

static int memfd_allocate(void *opaque, uint64_t offset, uint64_t length) {
    vfs_memfd_t *memfd = opaque;
    if (!memfd || !length || offset > VFS_MEMFD_MAX_SIZE ||
        length > VFS_MEMFD_MAX_SIZE - offset) return -1;
    uint64_t end = offset + length;
    return end > memfd->size ? memfd_truncate(memfd, end) : 0;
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
    .allocate = memfd_allocate,
};

typedef struct {
    vfs_file_t *backing;
    memobj_t *memobj;
    uint64_t offset, size, position, inode;
} vfs_dmabuf_t;

static int dmabuf_fstat(void *opaque, vfs_node_info_t *info) {
    vfs_dmabuf_t *buffer = opaque;
    if (!buffer || !info) return -1;
    *info = (vfs_node_info_t){.size = buffer->size, .inode = buffer->inode,
                              .mode = 0100600U};
    return 0;
}

static int dmabuf_seek(void *opaque, uint64_t offset) {
    vfs_dmabuf_t *buffer = opaque;
    if (!buffer || offset > buffer->size) return -1;
    buffer->position = offset;
    return 0;
}

static int dmabuf_copy(vfs_dmabuf_t *buffer, void *data, size_t length,
                       size_t *done, int write) {
    if (!buffer || !done || (!data && length) ||
        (!buffer->backing && !buffer->memobj)) return -1;
    vfs_memfd_t *memfd = buffer->backing
        ? buffer->backing->private_file : NULL;
    uint64_t available = buffer->size - buffer->position;
    size_t amount = available < length ? (size_t)available : length;
    size_t copied = 0;
    while (copied < amount) {
        uint64_t pos = buffer->offset + buffer->position + copied;
        uint64_t index = pos / PAGE_SIZE;
        size_t in_page = (size_t)(pos & (PAGE_SIZE - 1));
        size_t chunk = PAGE_SIZE - in_page;
        if (chunk > amount - copied) chunk = amount - copied;
        uint8_t *page = buffer->memobj
            ? (uint8_t *)pmm_phys_to_virt(buffer->memobj->phys +
                                          index * PAGE_SIZE) + in_page
            : (uint8_t *)pmm_phys_to_virt(memfd->frames[index]) + in_page;
        if (write) memcpy(page, (uint8_t *)data + copied, chunk);
        else memcpy((uint8_t *)data + copied, page, chunk);
        copied += chunk;
    }
    buffer->position += amount;
    *done = amount;
    return 0;
}

static int dmabuf_read(void *opaque, void *data, size_t length, size_t *done) {
    return dmabuf_copy(opaque, data, length, done, 0);
}

static int dmabuf_write(void *opaque, const void *data, size_t length,
                        size_t *done) {
    return dmabuf_copy(opaque, (void *)data, length, done, 1);
}

static int dmabuf_close(void *opaque) {
    vfs_dmabuf_t *buffer = opaque;
    if (!buffer) return -1;
    int rc = 0;
    if (buffer->memobj)
        memobj_release(buffer->memobj);
    else
        rc = vfs_close(buffer->backing);
    kfree(buffer);
    return rc;
}

static const vfs_backend_t dmabuf_backend = {
    .read = dmabuf_read, .write = dmabuf_write, .seek = dmabuf_seek,
    .close = dmabuf_close, .fstat = dmabuf_fstat,
};

int vfs_file_is_dmabuf(vfs_file_t *file) {
    return file && file->backend == &dmabuf_backend;
}

int vfs_create_dmabuf(vfs_file_t *memfd, uint64_t offset, uint64_t size,
                      vfs_file_t **out_file) {
    if (!out_file || !vfs_file_is_memfd(memfd) || !size ||
        ((offset | size) & (PAGE_SIZE - 1))) return -1;
    *out_file = NULL;
    vfs_memfd_t *source = memfd->private_file;
    if (!(source->seals & VFS_SEAL_SHRINK) ||
        (source->seals & (VFS_SEAL_WRITE | VFS_SEAL_FUTURE_WRITE)) ||
        offset > source->size || size > source->size - offset) return -1;
    vfs_dmabuf_t *buffer = kmalloc(sizeof(*buffer));
    vfs_file_t *file = kmalloc(sizeof(*file));
    if (!buffer || !file || vfs_file_retain(memfd) != 0) {
        if (buffer) kfree(buffer);
        if (file) kfree(file);
        return -1;
    }
    source->shared_mapped = 1;
    *buffer = (vfs_dmabuf_t){.backing = memfd, .offset = offset, .size = size,
        .inode = __atomic_add_fetch(&vfs_memfd_next_inode, 1, __ATOMIC_RELAXED)};
    *file = (vfs_file_t){.backend = &dmabuf_backend, .private_file = buffer,
        .flags = VFS_OPEN_READ | VFS_OPEN_WRITE, .refs = 1};
    *out_file = file;
    return 0;
}

int vfs_create_dmabuf_memobj(memobj_t *backing, uint64_t offset,
                             uint64_t size, vfs_file_t **out_file) {
    if (!out_file || !backing || !size ||
        ((offset | size) & (PAGE_SIZE - 1))) return -1;
    *out_file = NULL;
    uint64_t capacity = backing->pages * PAGE_SIZE;
    if (offset > capacity || size > capacity - offset) return -1;
    vfs_dmabuf_t *buffer = kmalloc(sizeof(*buffer));
    vfs_file_t *file = kmalloc(sizeof(*file));
    if (!buffer || !file) {
        if (buffer) kfree(buffer);
        if (file) kfree(file);
        return -1;
    }
    memobj_retain(backing);
    *buffer = (vfs_dmabuf_t){.memobj = backing, .offset = offset,
        .size = size,
        .inode = __atomic_add_fetch(&vfs_memfd_next_inode, 1,
                                    __ATOMIC_RELAXED)};
    *file = (vfs_file_t){.backend = &dmabuf_backend, .private_file = buffer,
        .flags = VFS_OPEN_READ | VFS_OPEN_WRITE, .refs = 1};
    *out_file = file;
    return 0;
}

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

/* Linux AF_UNIX pathname bind() needs a directory entry even though the
 * underlying FAT/ext4 backends cannot represent S_IFSOCK nodes. Keep a small
 * synthetic node table in the VFS layer so path stat, chmod and unlink agree
 * with the in-memory socket listener. The table is independent of the
 * mount serialization; the Linux socket layer creates/removes entries when a
 * listener binds or closes. */
#define VFS_SOCKET_NODE_LIMIT 32U
#define VFS_SOCKET_NODE_TYPE 0140000U

typedef struct {
    uint8_t used;
    uint32_t mode;
    uint64_t id;
    char *path;
} vfs_socket_node_t;

static vfs_socket_node_t vfs_socket_nodes[VFS_SOCKET_NODE_LIMIT];
static spinlock_t vfs_socket_node_lock = SPINLOCK_INIT;
static uint64_t vfs_socket_node_next_id = 0x534f434b00000001ULL;

int vfs_socket_node_add(const char *path, uint32_t mode, uint64_t *id) {
    if (!path || !id) return -1;
    size_t length = bounded_length(path, 4096);
    if (length <= 1 || length >= 4096 ||
        !canonical_path(path, length)) return -1;
    char *copy = kmalloc(length + 1);
    if (!copy) return -1;
    memcpy(copy, path, length + 1);

    int result = 0;
    uint64_t flags = spin_lock_irqsave(&vfs_socket_node_lock);
    for (uint32_t i = 0; i < VFS_SOCKET_NODE_LIMIT; ++i) {
        if (vfs_socket_nodes[i].used &&
            strcmp(vfs_socket_nodes[i].path, path) == 0) {
            result = -1;
            break;
        }
    }
    if (!result) {
        uint32_t slot;
        for (slot = 0; slot < VFS_SOCKET_NODE_LIMIT; ++slot)
            if (!vfs_socket_nodes[slot].used) break;
        if (slot == VFS_SOCKET_NODE_LIMIT) {
            result = -1;
        } else {
            uint64_t node_id = vfs_socket_node_next_id++;
            if (!node_id) node_id = vfs_socket_node_next_id++;
            vfs_socket_nodes[slot].used = 1;
            vfs_socket_nodes[slot].mode = mode & 07777U;
            vfs_socket_nodes[slot].id = node_id;
            vfs_socket_nodes[slot].path = copy;
            *id = node_id;
            copy = NULL;
        }
    }
    spin_unlock_irqrestore(&vfs_socket_node_lock, flags);
    if (copy) kfree(copy);
    return result;
}

int vfs_socket_node_remove_id(uint64_t id) {
    char *removed = NULL;
    int result = -1;
    uint64_t flags = spin_lock_irqsave(&vfs_socket_node_lock);
    for (uint32_t i = 0; i < VFS_SOCKET_NODE_LIMIT; ++i) {
        if (vfs_socket_nodes[i].used && vfs_socket_nodes[i].id == id) {
            removed = vfs_socket_nodes[i].path;
            vfs_socket_nodes[i].used = 0;
            vfs_socket_nodes[i].mode = 0;
            vfs_socket_nodes[i].id = 0;
            vfs_socket_nodes[i].path = NULL;
            result = 0;
            break;
        }
    }
    spin_unlock_irqrestore(&vfs_socket_node_lock, flags);
    if (removed) kfree(removed);
    return result;
}

int vfs_socket_node_exists_id(uint64_t id) {
    int found = 0;
    uint64_t flags = spin_lock_irqsave(&vfs_socket_node_lock);
    for (uint32_t i = 0; i < VFS_SOCKET_NODE_LIMIT; ++i) {
        if (vfs_socket_nodes[i].used && vfs_socket_nodes[i].id == id) {
            found = 1;
            break;
        }
    }
    spin_unlock_irqrestore(&vfs_socket_node_lock, flags);
    return found;
}

int vfs_socket_node_exists(const char *path) {
    int found = 0;
    if (!path) return 0;
    uint64_t flags = spin_lock_irqsave(&vfs_socket_node_lock);
    for (uint32_t i = 0; i < VFS_SOCKET_NODE_LIMIT; ++i) {
        if (vfs_socket_nodes[i].used &&
            strcmp(vfs_socket_nodes[i].path, path) == 0) {
            found = 1;
            break;
        }
    }
    spin_unlock_irqrestore(&vfs_socket_node_lock, flags);
    return found;
}

static int vfs_socket_node_stat(const char *path, vfs_node_info_t *info) {
    int found = 0;
    if (!path || !info) return 0;
    uint64_t flags = spin_lock_irqsave(&vfs_socket_node_lock);
    for (uint32_t i = 0; i < VFS_SOCKET_NODE_LIMIT; ++i) {
        if (!vfs_socket_nodes[i].used ||
            strcmp(vfs_socket_nodes[i].path, path) != 0) continue;
        memset(info, 0, sizeof(*info));
        info->inode = vfs_socket_nodes[i].id;
        info->mode = VFS_SOCKET_NODE_TYPE | vfs_socket_nodes[i].mode;
        found = 1;
        break;
    }
    spin_unlock_irqrestore(&vfs_socket_node_lock, flags);
    return found;
}

static int vfs_socket_node_chmod(const char *path, uint32_t mode) {
    int found = 0;
    if (!path) return 0;
    uint64_t flags = spin_lock_irqsave(&vfs_socket_node_lock);
    for (uint32_t i = 0; i < VFS_SOCKET_NODE_LIMIT; ++i) {
        if (vfs_socket_nodes[i].used &&
            strcmp(vfs_socket_nodes[i].path, path) == 0) {
            vfs_socket_nodes[i].mode = mode & 07777U;
            found = 1;
            break;
        }
    }
    spin_unlock_irqrestore(&vfs_socket_node_lock, flags);
    return found;
}

static int vfs_socket_node_unlink(const char *path) {
    char *removed = NULL;
    int found = 0;
    if (!path) return 0;
    uint64_t flags = spin_lock_irqsave(&vfs_socket_node_lock);
    for (uint32_t i = 0; i < VFS_SOCKET_NODE_LIMIT; ++i) {
        if (vfs_socket_nodes[i].used &&
            strcmp(vfs_socket_nodes[i].path, path) == 0) {
            removed = vfs_socket_nodes[i].path;
            vfs_socket_nodes[i].used = 0;
            vfs_socket_nodes[i].mode = 0;
            vfs_socket_nodes[i].id = 0;
            vfs_socket_nodes[i].path = NULL;
            found = 1;
            break;
        }
    }
    spin_unlock_irqrestore(&vfs_socket_node_lock, flags);
    if (removed) kfree(removed);
    return found;
}

int vfs_is_mount_point(const char *path) {
    vfs_mount_t *mount = find_mount(path);
    return mount && strcmp(mount->path, path) == 0;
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
    if ((flags & VFS_OPEN_TRUNCATE) && shared_files) {
        vfs_node_info_t info;
        if (mount->backend->stat(mount->context, relative, &info) == 0) {
            for (vfs_shared_file_t *s = shared_files; s; s = s->next)
                if (s->backend == mount->backend && s->mount_context == mount->context &&
                    s->inode == info.inode) return -1;
        }
    }
    vfs_file_t *file = kmalloc(sizeof(*file));
    if (!file) return -1;
    file->backend = mount->backend;
    file->mount_context = mount->context;
    file->private_file = 0;
    file->flags = flags;
    file->refs = 1;
    file->append = (flags & VFS_OPEN_APPEND) != 0;
    file->nonblocking = 0;
    file->position = 0;
    file->shared = NULL;
    file->lock_device = NULL;
    file->lock_inode = 0;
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
    vfs_node_info_t lock_info;
    if (file->backend->fstat &&
        file->backend->fstat(file->private_file, &lock_info) == 0) {
        file->lock_device = mount;
        file->lock_inode = lock_info.inode;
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
    memfd->seals = VFS_SEAL_SEAL;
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
        .lock_device = &memfd_backend,
        .lock_inode = memfd->inode,
    };
    *out_file = file;
    return 0;
}

int vfs_file_is_memfd(vfs_file_t *file) {
    return file && file->backend == &memfd_backend;
}

int vfs_file_lock_identity(vfs_file_t *file, const void **device,
                           uint64_t *inode) {
    if (!file || !file->lock_device || !file->lock_inode || !device || !inode)
        return -1;
    *device = file->lock_device;
    *inode = file->lock_inode;
    return 0;
}

int vfs_memfd_enable_sealing(vfs_file_t *file) {
    if (!vfs_file_is_memfd(file)) return -1;
    ((vfs_memfd_t *)file->private_file)->seals = 0;
    return 0;
}

int vfs_memfd_get_seals(vfs_file_t *file) {
    if (!vfs_file_is_memfd(file)) return -1;
    return (int)((vfs_memfd_t *)file->private_file)->seals;
}

int vfs_memfd_add_seals(vfs_file_t *file, uint32_t seals) {
    const uint32_t valid = VFS_SEAL_SEAL | VFS_SEAL_SHRINK | VFS_SEAL_GROW |
                           VFS_SEAL_WRITE | VFS_SEAL_FUTURE_WRITE;
    if (!vfs_file_is_memfd(file) || (seals & ~valid)) return -1;
    vfs_memfd_t *memfd = file->private_file;
    if (memfd->seals & VFS_SEAL_SEAL) return -2;
    /* Until mapping references are tracked individually, reject WRITE after
     * any shared mapping rather than allow a writable alias to bypass it. */
    if ((seals & VFS_SEAL_WRITE) && memfd->shared_mapped) return -3;
    __atomic_fetch_or(&memfd->seals, seals, __ATOMIC_RELEASE);
    return 0;
}

int vfs_file_allows_shared_write(vfs_file_t *file) {
    if (!file || !(file->flags & VFS_OPEN_WRITE)) return 0;
    if (!vfs_file_is_memfd(file)) return 1;
    return !(__atomic_load_n(&((vfs_memfd_t *)file->private_file)->seals,
                             __ATOMIC_ACQUIRE) &
             (VFS_SEAL_WRITE | VFS_SEAL_FUTURE_WRITE));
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
    memfd->shared_mapped = 1;
    uint64_t first = offset / PAGE_SIZE;
    for (uint64_t i = 0; i < pages; ++i)
        physical_pages[i] = memfd->frames[first + i];
    return 0;
}

int vfs_file_writable(vfs_file_t *file) {
    return file && (file->flags & VFS_OPEN_WRITE) != 0;
}

static vfs_shared_file_t *shared_file_find(vfs_file_t *file,
                                           const vfs_node_info_t *info) {
    if (!file || !info || !info->inode || !file->mount_context) return NULL;
    for (vfs_shared_file_t *s = shared_files; s; s = s->next)
        if (s->backend == file->backend && s->mount_context == file->mount_context &&
            s->inode == info->inode) return s;
    return NULL;
}

static void shared_file_copy(vfs_shared_file_t *shared, uint64_t offset,
                             void *buffer, size_t length, int to_pages) {
    size_t copied = 0;
    while (copied < length) {
        uint64_t pos = offset + copied;
        size_t in_page = (size_t)(pos & (PAGE_SIZE - 1));
        size_t amount = PAGE_SIZE - in_page;
        if (amount > length - copied) amount = length - copied;
        uint8_t *page = (uint8_t *)pmm_phys_to_virt(
            shared->frames[pos / PAGE_SIZE]) + in_page;
        if (to_pages) memcpy(page, (uint8_t *)buffer + copied, amount);
        else memcpy((uint8_t *)buffer + copied, page, amount);
        copied += amount;
    }
}

static void shared_file_destroy(vfs_shared_file_t *shared) {
    for (uint64_t i = 0; i < shared->pages; ++i)
        if (shared->frames[i]) pmm_free_frames(shared->frames[i], 1);
    kfree(shared->frames);
    kfree(shared);
}

static int shared_file_flush(vfs_file_t *file, vfs_shared_file_t *shared) {
    if (!vfs_file_writable(file)) return 0;
    for (uint64_t i = 0; i < shared->pages; ++i) {
        uint64_t offset = i * PAGE_SIZE;
        size_t amount = shared->size - offset < PAGE_SIZE
            ? (size_t)(shared->size - offset) : PAGE_SIZE;
        size_t written = 0;
        if (file->backend->seek(file->private_file, offset) != 0 ||
            file->backend->write(file->private_file,
                (void *)pmm_phys_to_virt(shared->frames[i]), amount,
                &written) != 0 || written != amount) return -1;
    }
    return 0;
}

int vfs_shared_get_pages(vfs_file_t *file, uint64_t offset, uint64_t pages,
                         uint64_t *physical_pages) {
    if (vfs_file_is_memfd(file))
        return vfs_memfd_get_pages(file, offset, pages, physical_pages);
    if (vfs_file_is_dmabuf(file)) {
        vfs_dmabuf_t *buffer = file->private_file;
        if (!pages || pages > buffer->size / PAGE_SIZE ||
            (offset & (PAGE_SIZE - 1)) ||
            offset > buffer->size - pages * PAGE_SIZE) return -1;
        if (buffer->memobj) {
            for (uint64_t i = 0; i < pages; ++i)
                physical_pages[i] = buffer->memobj->phys +
                    buffer->offset + offset + i * PAGE_SIZE;
            return 0;
        }
        return vfs_memfd_get_pages(buffer->backing, buffer->offset + offset,
                                   pages, physical_pages);
    }
    if (file && file->backend && file->backend->shared_pages)
        return file->backend->shared_pages(file->private_file, offset, pages,
                                           physical_pages);
    if (!file || !physical_pages || !pages || (offset & (PAGE_SIZE - 1)) ||
        !file->backend->allocate || !file->backend->read || !file->backend->seek)
        return -1;
    vfs_node_info_t info;
    if (file->backend->fstat(file->private_file, &info) != 0 ||
        !info.size || info.size > VFS_MEMFD_MAX_SIZE || !info.inode ||
        info.flags || pages > (info.size + PAGE_SIZE - 1) / PAGE_SIZE ||
        offset / PAGE_SIZE > (info.size + PAGE_SIZE - 1) / PAGE_SIZE - pages)
        return -1;
    vfs_shared_file_t *shared = shared_file_find(file, &info);
    if (!shared) {
        shared = kmalloc(sizeof(*shared));
        if (!shared) return -1;
        memset(shared, 0, sizeof(*shared));
        shared->pages = (info.size + PAGE_SIZE - 1) / PAGE_SIZE;
        shared->frames = kmalloc((size_t)shared->pages * sizeof(uint64_t));
        if (!shared->frames) { kfree(shared); return -1; }
        memset(shared->frames, 0, (size_t)shared->pages * sizeof(uint64_t));
        /* Read contiguous runs together so block-backed files can use larger
         * I/O requests. Frames remain individually allocated and zeroed. */
        const size_t chunk_limit = 64U * 1024U;
        size_t chunk_size = info.size < chunk_limit ? (size_t)info.size : chunk_limit;
        uint8_t *chunk = kmalloc(chunk_size);
        int failed = !chunk || file->backend->seek(file->private_file, 0) != 0;
        for (uint64_t pos = 0; !failed && pos < info.size;) {
            size_t amount = info.size - pos < chunk_size
                ? (size_t)(info.size - pos) : chunk_size;
            size_t received = 0;
            if (file->backend->read(file->private_file, chunk, amount, &received) != 0 ||
                received != amount) {
                failed = 1;
                break;
            }
            for (size_t copied = 0; copied < amount; copied += PAGE_SIZE) {
                uint64_t index = (pos + copied) / PAGE_SIZE;
                size_t bytes = amount - copied < PAGE_SIZE
                    ? amount - copied : PAGE_SIZE;
                shared->frames[index] = pmm_alloc_user_frames(1);
                if (!shared->frames[index]) {
                    failed = 1;
                    break;
                }
                memcpy((void *)pmm_phys_to_virt(shared->frames[index]),
                       chunk + copied, bytes);
            }
            pos += amount;
        }
        kfree(chunk);
        if (failed) {
            shared_file_destroy(shared);
            return -1;
        }
        shared->backend = file->backend;
        shared->mount_context = file->mount_context;
        shared->inode = info.inode;
        shared->size = info.size;
        shared->next = shared_files;
        shared_files = shared;
    }
    if (!file->shared) {
        if (shared->refs == UINT32_MAX) return -1;
        file->shared = shared;
        ++shared->refs;
    }
    for (uint64_t i = 0; i < pages; ++i)
        physical_pages[i] = shared->frames[offset / PAGE_SIZE + i];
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

int vfs_file_get_nonblocking(vfs_file_t *file) {
    return file ? __atomic_load_n(&file->nonblocking, __ATOMIC_RELAXED) : 0;
}

void vfs_file_set_nonblocking(vfs_file_t *file, int enabled) {
    if (file) __atomic_store_n(&file->nonblocking, enabled != 0, __ATOMIC_RELAXED);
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
    vfs_shared_file_t *shared = shared_file_find(file, &info);
    if (shared) info.size = shared->size;
    int character = (info.flags & VFS_NODE_CHARACTER) != 0;
    if (!character && file->position >= info.size) return 0;
    if (shared) {
        size_t amount = info.size - file->position < length
            ? (size_t)(info.size - file->position) : length;
        shared_file_copy(shared, file->position, buffer, amount, 0);
        file->position += amount;
        *done = amount;
        return 0;
    }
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
    if (vfs_file_is_memfd(file) &&
        (((vfs_memfd_t *)file->private_file)->seals &
         (VFS_SEAL_WRITE | VFS_SEAL_FUTURE_WRITE))) return -1;
    vfs_node_info_t info;
    if (!file->backend->fstat ||
        file->backend->fstat(file->private_file, &info) != 0)
        return -1;
    if (info.flags & VFS_NODE_CHARACTER) {
        int rc = file->backend->write(file->private_file, buffer, length, done);
        return rc == 0 && *done <= length ? 0 : -1;
    }
    vfs_shared_file_t *shared = shared_file_find(file, &info);
    if (shared && (file->append || file->position > shared->size ||
                   length > shared->size - file->position)) return -1;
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
    uint64_t position = file->position;
    int rc = file->backend->write(file->private_file, buffer, length, done);
    if (rc != 0 || *done > length) return -1;
    if (shared && *done) shared_file_copy(shared, position, (void *)buffer, *done, 1);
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
    int result = 0;
    if (file->shared) {
        vfs_shared_file_t *shared = file->shared;
        if (shared_file_flush(file, shared) != 0) result = -1;
        if (!shared->refs) return -1;
        if (!--shared->refs) {
            vfs_shared_file_t **link = &shared_files;
            while (*link && *link != shared) link = &(*link)->next;
            if (*link) *link = shared->next;
            shared_file_destroy(shared);
        }
    }
    if (file->backend->close(file->private_file) != 0) result = -1;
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

int vfs_file_ioctl(vfs_file_t *file, void *context, uint64_t request,
                   uint64_t argument) {
    if (!file || !file->backend || !file->backend->ioctl) return -1;
    return file->backend->ioctl(file->private_file, context, request,
                                argument);
}

int vfs_sync(vfs_file_t *file, int data_only) {
    if (!file || (data_only != 0 && data_only != 1)) return -1;
    if (vfs_file_is_memfd(file)) return 0;
    vfs_node_info_t info;
    if (file->backend->fstat(file->private_file, &info) != 0) return -1;
    vfs_shared_file_t *shared = shared_file_find(file, &info);
    if (shared && shared_file_flush(file, shared) != 0) return -1;
    if (!file->backend->sync) return -1;
    return file->backend->sync(file->private_file, data_only);
}

int vfs_truncate(vfs_file_t *file, uint64_t size) {
    if (!file || !(file->flags & VFS_OPEN_WRITE) ||
        !file->backend->truncate) return -1;
    vfs_node_info_t info;
    if (file->backend->fstat(file->private_file, &info) == 0 &&
        shared_file_find(file, &info) && size != info.size) return -1;
    return file->backend->truncate(file->private_file, size);
}

int vfs_allocate(vfs_file_t *file, uint64_t offset, uint64_t length) {
    if (!file || !(file->flags & VFS_OPEN_WRITE) || !length ||
        offset > UINT64_MAX - length) return -1;
    if (!file->backend->allocate) return -2;
    vfs_node_info_t info;
    if (file->backend->fstat(file->private_file, &info) == 0 &&
        shared_file_find(file, &info) && offset + length > info.size) return -1;
    return file->backend->allocate(file->private_file, offset, length);
}

int vfs_stat(const char *path, vfs_node_info_t *info) {
    if (!info) return -1;
    if (vfs_socket_node_stat(path, info)) return 0;
    vfs_mount_t *mount = find_mount(path);
    if (!mount) return -1;
    size_t n = strlen(mount->path);
    const char *relative = path + n;
    if (!*relative) relative = "/";
    return mount->backend->stat(mount->context, relative, info);
}

int vfs_chmod(const char *path, uint32_t mode) {
    if (vfs_socket_node_chmod(path, mode)) return 0;
    vfs_mount_t *mount = find_mount(path);
    if (!mount || !mount->backend->chmod) return -1;
    size_t n = strlen(mount->path);
    const char *relative = path + n;
    if (!*relative) relative = "/";
    return mount->backend->chmod(mount->context, relative, mode);
}

int vfs_set_times(const char *path, const vfs_node_info_t *times) {
    if (!times) return -1;
    vfs_mount_t *mount = find_mount(path);
    if (!mount || !mount->backend->set_times) return -1;
    size_t n = strlen(mount->path);
    const char *relative = path + n;
    if (!*relative) relative = "/";
    return mount->backend->set_times(mount->context, relative, times);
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
    dir->nonblocking = 0;
    /* kmalloc returns uninitialized storage. Without clearing this flag, a
     * stale heap byte makes vfs_readdir() return the (also uninitialized)
     * pending entry instead of reading the directory. compositor font/plugin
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

int vfs_dir_get_nonblocking(vfs_dir_t *dir) {
    return dir ? __atomic_load_n(&dir->nonblocking, __ATOMIC_RELAXED) : 0;
}

void vfs_dir_set_nonblocking(vfs_dir_t *dir, int enabled) {
    if (dir) __atomic_store_n(&dir->nonblocking, enabled != 0, __ATOMIC_RELAXED);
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
    if (vfs_socket_node_unlink(path)) return 0;
    vfs_mount_t *mount = find_mount(path);
    if (!mount || !mount->backend->unlink) return -1;
    size_t n = strlen(mount->path);
    const char *relative = path + n;
    if (!*relative) return -1; /* never remove a mount root */
    return mount->backend->unlink(mount->context, relative);
}

/* Split a canonical absolute path into its parent directory and final
 * component. "/" has no parent. */
static int vfs_parent_path(const char *path, char parent[4096],
                           const char **base) {
    if (!path || !parent || path[0] != '/') return -1;
    size_t length = strlen(path);
    if (!length || length >= 4096) return -1;
    if (length == 1) {
        parent[0] = '/';
        parent[1] = '\0';
        if (base) *base = path + 1;
        return 0;
    }
    size_t slash = length;
    while (slash > 1 && path[slash - 1] != '/') --slash;
    /* For "/foo" the separator is at index 0: slash == 1. */
    size_t parent_length = slash == 1 ? 1 : slash - 1;
    if (parent_length >= 4096) return -1;
    memcpy(parent, path, parent_length);
    parent[parent_length] = '\0';
    if (base) *base = path + slash;
    return 0;
}

int vfs_symlink(const char *target, const char *path) {
    if (!target || !target[0] || !path) return -1;
    char parent[4096];
    if (vfs_parent_path(path, parent, NULL) != 0) return -1;
    vfs_node_info_t existing;
    /* POSIX symlink() fails with EEXIST when the final name already exists,
     * including a dangling symlink. */
    if (vfs_stat(path, &existing) == 0) return -1;
    /* Refuse to let the ext4 open helper create missing parent directories. */
    if (vfs_stat(parent, &existing) != 0 ||
        !(existing.flags & VFS_NODE_DIRECTORY))
        return -1;
    vfs_mount_t *mount = find_mount(path);
    if (!mount || !mount->backend->symlink) return -1;
    size_t n = strlen(mount->path);
    const char *relative = path + n;
    if (!*relative) return -1;
    return mount->backend->symlink(mount->context, target, relative);
}

int vfs_readlink(const char *path, char *buffer, size_t capacity,
                 size_t *length) {
    if (!path || !buffer || !capacity || !length) return -1;
    vfs_mount_t *mount = find_mount(path);
    if (!mount || !mount->backend->readlink) return -1;
    size_t n = strlen(mount->path);
    const char *relative = path + n;
    if (!*relative) return -1;
    return mount->backend->readlink(mount->context, relative, buffer,
                                    capacity, length);
}

/* Resolve symlinks in an already canonical absolute path. The caller holds
 * the VFS serialization lock. Returns -2 for a resolution loop. */
static int vfs_resolve_full(const char *path, char output[4096]) {
    char *pending = kmalloc(4096);
    char *result = kmalloc(4096);
    char *candidate = kmalloc(4096);
    char *target = kmalloc(4096);
    int rc = -1;
    if (!pending || !result || !candidate || !target) goto done;
    size_t length = strlen(path);
    if (!length || length >= 4096 || path[0] != '/') goto done;
    memcpy(pending, path, length + 1);
    result[0] = '/';
    result[1] = '\0';
    size_t result_length = 1;
    uint32_t follows = 0;
    for (;;) {
        char *cursor = pending;
        while (*cursor == '/') ++cursor;
        if (!*cursor) break;
        char *component = cursor;
        while (*cursor && *cursor != '/') ++cursor;
        size_t component_length = (size_t)(cursor - component);
        char *rest = cursor;
        if (component_length == 1 && component[0] == '.') {
            memmove(pending, rest, strlen(rest) + 1);
            continue;
        }
        if (component_length == 2 && component[0] == '.' &&
            component[1] == '.') {
            if (result_length > 1) {
                while (result_length > 1 && result[result_length - 1] != '/')
                    --result_length;
                if (result_length > 1) --result_length;
                result[result_length] = '\0';
            }
            memmove(pending, rest, strlen(rest) + 1);
            continue;
        }
        size_t candidate_length = result_length;
        /* candidate is a separate scratch buffer: start from the resolved
         * prefix so the leading '/' and previous components are present. */
        memcpy(candidate, result, result_length);
        if (candidate_length > 1) candidate[candidate_length++] = '/';
        if (candidate_length + component_length >= 4096) goto done;
        memcpy(candidate + candidate_length, component, component_length);
        candidate_length += component_length;
        candidate[candidate_length] = '\0';
        vfs_node_info_t info;
        int stat_rc = vfs_stat(candidate, &info);
        if (stat_rc == 0 &&
            (info.mode & 0170000U) == 0120000U) {
            if (++follows > 40) {
                rc = -2;
                goto done;
            }
            size_t target_length = 0;
            if (vfs_readlink(candidate, target, 4096, &target_length) != 0 ||
                !target_length || target_length >= 4096) goto done;
            target[target_length] = '\0';
            int absolute = target[0] == '/';
            size_t rest_length = strlen(rest);
            if (target_length + rest_length >= 4096) goto done;
            /* Reuse candidate as the splice buffer: target + remaining
             * components. Absolute targets restart at the VFS root. */
            memcpy(candidate, target, target_length);
            memcpy(candidate + target_length, rest, rest_length + 1);
            memcpy(pending, candidate, target_length + rest_length + 1);
            if (absolute) {
                result[0] = '/';
                result[1] = '\0';
                result_length = 1;
            }
            continue;
        }
        /* Component is not a symlink (or does not exist yet): append it. */
        if (result_length > 1) {
            if (result_length + 1 >= 4096) goto done;
            result[result_length++] = '/';
        }
        if (result_length + component_length >= 4096) goto done;
        memcpy(result + result_length, component, component_length);
        result_length += component_length;
        result[result_length] = '\0';
        memmove(pending, rest, strlen(rest) + 1);
    }
    memcpy(output, result, result_length + 1);
    rc = 0;
done:
    if (pending) kfree(pending);
    if (result) kfree(result);
    if (candidate) kfree(candidate);
    if (target) kfree(target);
    return rc;
}

int vfs_resolve_path(const char *path, int follow_final, char output[4096]) {
    if (!path || !output || (follow_final != 0 && follow_final != 1))
        return -1;
    size_t length = strlen(path);
    if (!length || length >= 4096 || path[0] != '/') return -1;
    if (follow_final) return vfs_resolve_full(path, output);
    if (length == 1) {
        output[0] = '/';
        output[1] = '\0';
        return 0;
    }
    char *input = kmalloc(4096);
    if (!input) return -1;
    memcpy(input, path, length + 1);
    char *slash = 0;
    for (char *cursor = input + length; cursor > input; --cursor) {
        if (cursor[-1] == '/') {
            slash = cursor - 1;
            break;
        }
    }
    if (!slash) {
        kfree(input);
        return -1;
    }
    *slash = '\0';
    const char *base = slash + 1;
    const char *parent = input[0] ? input : "/";
    int rc = vfs_resolve_full(parent, output);
    if (rc == 0) {
        size_t output_length = strlen(output);
        size_t base_length = strlen(base);
        if (output_length > 1) {
            if (output_length + 1 + base_length >= 4096) rc = -1;
            else output[output_length++] = '/';
        }
        if (rc == 0) {
            if (output_length + base_length >= 4096) rc = -1;
            else memcpy(output + output_length, base, base_length + 1);
        }
    }
    kfree(input);
    return rc;
}

static int vfs_rename_flags(const char *old_path, const char *new_path,
                            int no_replace) {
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
                                      new_relative, no_replace);
}

int vfs_rename(const char *old_path, const char *new_path) {
    return vfs_rename_flags(old_path, new_path, 0);
}

int vfs_rename_noreplace(const char *old_path, const char *new_path) {
    return vfs_rename_flags(old_path, new_path, 1);
}
