#include "tmpfs_vfs.h"

#include "vfs.h"

#include "../mm/kmalloc.h"
#include "../mm/pmm.h"
#include "../string.h"
#include "../time/clock.h"

extern uint64_t apic_ticks(void);

/* A minimal in-memory POSIX filesystem for /tmp.
 *
 * The root FAT backend cannot provide the two semantics Wine's server relies
 * on: unlink while an open descriptor still refers to the data, and shared
 * mappings whose page contents outlive the directory entry. FatFs frees the
 * cluster chain at unlink, so a multi-cluster open file becomes unreadable,
 * and its inode identity is a path hash that a newly created file can reuse.
 * This backend instead keeps each file's data in page frames owned by an
 * inode-like node. A directory entry and every open descriptor each hold a
 * reference; unlink drops only the directory reference, so the node (and its
 * frames) remains valid for the descriptor and for any shared mapping until
 * the last reference closes. */

#define TMPFS_MAX_FILE_SIZE VFS_MEMFD_MAX_SIZE
#define TMPFS_MODE_DIRECTORY 0040000U
#define TMPFS_MODE_FILE 0100000U
#define TMPFS_MODE_TYPE_MASK 0170000U
#define TMPFS_ROOT_MODE (TMPFS_MODE_DIRECTORY | 0755U)
#define TMPFS_DIRECTORY_MODE (TMPFS_MODE_DIRECTORY | 0755U)
#define TMPFS_FILE_MODE (TMPFS_MODE_FILE | 0644U)

typedef struct tmpfs_node tmpfs_node_t;

struct tmpfs_node {
    uint64_t inode;
    uint32_t mode;
    /* One reference for the link in the parent directory (or the mount root)
     * plus one per open file or directory handle. */
    uint32_t refs;
    uint64_t size;
    uint64_t capacity_pages;
    uint64_t *frames;
    tmpfs_node_t *parent;
    tmpfs_node_t *children;
    tmpfs_node_t *next;
    char *name;
    uint64_t atime;
    uint64_t mtime;
    uint64_t ctime;
    uint64_t birthtime;
};

typedef struct {
    tmpfs_node_t *root;
} tmpfs_mount_t;

typedef struct {
    tmpfs_node_t *node;
    uint64_t position;
} tmpfs_file_t;

typedef struct {
    tmpfs_node_t *node;
    uint64_t cursor;
} tmpfs_dir_t;

/* Keep tmpfs inode numbers out of the FNV-1a range the FAT path fallback can
 * produce, so identities from two mounts cannot be confused even though the
 * Linux ABI currently exposes st_dev as 0 for both. */
static uint64_t tmpfs_next_inode = 0x746d706673000000ULL;

static int tmpfs_is_directory(const tmpfs_node_t *node) {
    return node && (node->mode & TMPFS_MODE_TYPE_MASK) == TMPFS_MODE_DIRECTORY;
}

static uint64_t tmpfs_now(void) {
    kernel_timespec64_t now;
    if (kernel_clock_get_realtime(apic_ticks(), &now) != 0 ||
        now.tv_sec < 0)
        return 0;
    return (uint64_t)now.tv_sec;
}

static void tmpfs_node_free(tmpfs_node_t *node) {
    if (!node) return;
    for (uint64_t i = 0; i < node->capacity_pages; ++i)
        if (node->frames && node->frames[i])
            pmm_free_frames(node->frames[i], 1);
    if (node->frames) kfree(node->frames);
    if (node->name) kfree(node->name);
    kfree(node);
}

static void tmpfs_node_retain(tmpfs_node_t *node) {
    if (node) ++node->refs;
}

static void tmpfs_node_release(tmpfs_node_t *node) {
    if (!node || !node->refs) return;
    if (--node->refs == 0) tmpfs_node_free(node);
}

static tmpfs_node_t *tmpfs_child(tmpfs_node_t *directory, const char *name,
                                 size_t length) {
    if (!directory || !tmpfs_is_directory(directory) || !name || !length)
        return NULL;
    for (tmpfs_node_t *child = directory->children; child; child = child->next)
        if (child->name && strlen(child->name) == length &&
            memcmp(child->name, name, length) == 0)
            return child;
    return NULL;
}

static tmpfs_node_t *tmpfs_new_node(uint32_t mode, const char *name,
                                    size_t name_length,
                                    tmpfs_node_t *parent) {
    if (!name || !name_length || name_length > VFS_NAME_MAX) return NULL;
    tmpfs_node_t *node = kmalloc(sizeof(*node));
    char *name_copy = kmalloc(name_length + 1U);
    if (!node || !name_copy) {
        if (name_copy) kfree(name_copy);
        if (node) kfree(node);
        return NULL;
    }
    memset(node, 0, sizeof(*node));
    memcpy(name_copy, name, name_length);
    name_copy[name_length] = '\0';
    node->inode = __atomic_add_fetch(&tmpfs_next_inode, 1, __ATOMIC_RELAXED);
    node->mode = mode;
    node->refs = 1;
    node->name = name_copy;
    node->parent = parent;
    uint64_t now = tmpfs_now();
    node->atime = now;
    node->mtime = now;
    node->ctime = now;
    node->birthtime = now;
    if (parent) {
        node->next = parent->children;
        parent->children = node;
        parent->mtime = now;
        parent->ctime = now;
    }
    return node;
}

/* Resolve every component but the last. On success *parent_out is the
 * containing directory and leaf receives the final component. The return
 * value is the existing child (NULL when the final component is absent). */
static tmpfs_node_t *tmpfs_lookup_parent(tmpfs_mount_t *mount, const char *path,
                                         tmpfs_node_t **parent_out,
                                         char *leaf, size_t leaf_capacity) {
    *parent_out = NULL;
    leaf[0] = '\0';
    if (!mount || !mount->root || !path || path[0] != '/' ||
        leaf_capacity < 2U) return NULL;
    tmpfs_node_t *node = mount->root;
    const char *cursor = path;
    while (*cursor == '/') ++cursor;
    if (!*cursor) return NULL; /* the mount root has no parent/leaf */
    while (*cursor) {
        const char *start = cursor;
        while (*cursor && *cursor != '/') ++cursor;
        size_t length = (size_t)(cursor - start);
        while (*cursor == '/') ++cursor;
        int last = *cursor == '\0';
        if (!length || length > VFS_NAME_MAX || length >= leaf_capacity)
            return NULL;
        if (last) {
            memcpy(leaf, start, length);
            leaf[length] = '\0';
            *parent_out = node;
            return tmpfs_child(node, start, length);
        }
        tmpfs_node_t *child = tmpfs_child(node, start, length);
        if (!child || !tmpfs_is_directory(child)) return NULL;
        node = child;
    }
    return NULL;
}

static tmpfs_node_t *tmpfs_lookup(tmpfs_mount_t *mount, const char *path) {
    if (!mount || !mount->root || !path || path[0] != '/') return NULL;
    const char *cursor = path;
    while (*cursor == '/') ++cursor;
    if (!*cursor) return mount->root;
    tmpfs_node_t *parent = NULL;
    char leaf[VFS_NAME_MAX + 1];
    return tmpfs_lookup_parent(mount, path, &parent, leaf, sizeof(leaf));
}

/* Allocate/zero frames for [from, to) and make sure a frame exists for every
 * page the range touches. Frames come from pmm_alloc_user_frames, which
 * returns zero-filled pages. */
static int tmpfs_zero_range(tmpfs_node_t *node, uint64_t from, uint64_t to) {
    if (!node || to <= from) return 0;
    if (to > TMPFS_MAX_FILE_SIZE) return -1;
    uint64_t required = (to + PAGE_SIZE - 1U) / PAGE_SIZE;
    if (required > TMPFS_MAX_FILE_SIZE / PAGE_SIZE) return -1;
    if (required > node->capacity_pages) {
        uint64_t capacity = node->capacity_pages ? node->capacity_pages : 1U;
        while (capacity < required) {
            if (capacity > (TMPFS_MAX_FILE_SIZE / PAGE_SIZE) / 2U) {
                capacity = TMPFS_MAX_FILE_SIZE / PAGE_SIZE;
                break;
            }
            capacity *= 2U;
        }
        uint64_t *frames = kmalloc((size_t)(capacity * sizeof(*frames)));
        if (!frames) return -1;
        if (node->capacity_pages)
            memcpy(frames, node->frames,
                   (size_t)(node->capacity_pages * sizeof(*frames)));
        for (uint64_t i = node->capacity_pages; i < capacity; ++i)
            frames[i] = 0;
        if (node->frames) kfree(node->frames);
        node->frames = frames;
        node->capacity_pages = capacity;
    }
    for (uint64_t i = 0; i < required; ++i) {
        if (node->frames[i]) continue;
        node->frames[i] = pmm_alloc_user_frames(1);
        if (!node->frames[i]) return -1;
    }
    uint64_t position = from;
    while (position < to) {
        uint64_t page = position / PAGE_SIZE;
        size_t offset = (size_t)(position % PAGE_SIZE);
        size_t amount = PAGE_SIZE - offset;
        if (amount > to - position) amount = (size_t)(to - position);
        memset((uint8_t *)pmm_phys_to_virt(node->frames[page]) + offset, 0,
               amount);
        position += amount;
    }
    return 0;
}

static int tmpfs_set_size(tmpfs_node_t *node, uint64_t size) {
    if (!node || tmpfs_is_directory(node) || size > TMPFS_MAX_FILE_SIZE)
        return -1;
    uint64_t old_size = node->size;
    if (size > old_size) {
        if (tmpfs_zero_range(node, old_size, size) != 0) return -1;
    } else if (size < old_size) {
        if (tmpfs_zero_range(node, size, old_size) != 0) return -1;
        uint64_t keep_pages = (size + PAGE_SIZE - 1U) / PAGE_SIZE;
        for (uint64_t i = keep_pages; i < node->capacity_pages; ++i) {
            if (!node->frames[i]) continue;
            pmm_free_frames(node->frames[i], 1);
            node->frames[i] = 0;
        }
    }
    node->size = size;
    node->mtime = tmpfs_now();
    node->ctime = node->mtime;
    return 0;
}

static void tmpfs_fill_info(const tmpfs_node_t *node, vfs_node_info_t *info) {
    memset(info, 0, sizeof(*info));
    info->size = tmpfs_is_directory(node) ? 0 : node->size;
    info->inode = node->inode;
    info->mode = node->mode;
    info->flags = tmpfs_is_directory(node) ? VFS_NODE_DIRECTORY : 0;
    info->atime = node->atime;
    info->mtime = node->mtime;
    info->ctime = node->ctime;
    info->birthtime = node->birthtime;
}

static int tmpfs_open(void *context, const char *path, uint32_t flags,
                      void **out) {
    tmpfs_mount_t *mount = context;
    if (!mount || !path || !out) return -1;
    *out = NULL;
    tmpfs_file_t *file = kmalloc(sizeof(*file));
    if (!file) return -1;
    tmpfs_node_t *parent = NULL;
    char leaf[VFS_NAME_MAX + 1];
    tmpfs_node_t *node = tmpfs_lookup_parent(mount, path, &parent, leaf,
                                             sizeof(leaf));
    if (!node) {
        if (!(flags & VFS_OPEN_CREATE) || !parent ||
            !tmpfs_is_directory(parent)) {
            kfree(file);
            return -1;
        }
        node = tmpfs_new_node(TMPFS_FILE_MODE, leaf, strlen(leaf), parent);
        if (!node) {
            kfree(file);
            return -1;
        }
    } else {
        if (!tmpfs_is_directory(node)) {
            if ((flags & VFS_OPEN_TRUNCATE) &&
                tmpfs_set_size(node, 0) != 0) {
                kfree(file);
                return -1;
            }
        } else {
            kfree(file);
            return -1;
        }
    }
    tmpfs_node_retain(node);
    file->node = node;
    file->position = 0;
    *out = file;
    return 0;
}

static int tmpfs_read(void *opaque, void *buffer, size_t length,
                      size_t *bytes_read) {
    tmpfs_file_t *file = opaque;
    if (!file || !file->node || (!buffer && length) || !bytes_read) return -1;
    *bytes_read = 0;
    tmpfs_node_t *node = file->node;
    if (tmpfs_is_directory(node)) return -1;
    if (file->position >= node->size || !length) return 0;
    uint64_t available = node->size - file->position;
    size_t amount = length;
    if ((uint64_t)amount > available) amount = (size_t)available;
    size_t copied = 0;
    while (copied < amount) {
        uint64_t position = file->position + copied;
        uint64_t page = position / PAGE_SIZE;
        size_t offset = (size_t)(position % PAGE_SIZE);
        size_t chunk = PAGE_SIZE - offset;
        if (chunk > amount - copied) chunk = amount - copied;
        if (!node->frames || page >= node->capacity_pages ||
            !node->frames[page]) {
            memset((uint8_t *)buffer + copied, 0, chunk);
        } else {
            memcpy((uint8_t *)buffer + copied,
                   (uint8_t *)pmm_phys_to_virt(node->frames[page]) + offset,
                   chunk);
        }
        copied += chunk;
    }
    file->position += amount;
    *bytes_read = amount;
    return 0;
}

static int tmpfs_write(void *opaque, const void *buffer, size_t length,
                       size_t *bytes_written) {
    tmpfs_file_t *file = opaque;
    if (!file || !file->node || (!buffer && length) || !bytes_written)
        return -1;
    *bytes_written = 0;
    tmpfs_node_t *node = file->node;
    if (tmpfs_is_directory(node)) return -1;
    if (!length) return 0;
    if (file->position > TMPFS_MAX_FILE_SIZE - length) return -1;
    uint64_t end = file->position + length;
    if (end > node->size && tmpfs_zero_range(node, node->size, end) != 0)
        return -1;
    if (end > node->size) node->size = end;
    size_t copied = 0;
    while (copied < length) {
        uint64_t position = file->position + copied;
        uint64_t page = position / PAGE_SIZE;
        size_t offset = (size_t)(position % PAGE_SIZE);
        size_t chunk = PAGE_SIZE - offset;
        if (chunk > length - copied) chunk = length - copied;
        if (!node->frames || page >= node->capacity_pages ||
            !node->frames[page]) {
            /* Should be allocated by tmpfs_zero_range above. */
            return -1;
        }
        memcpy((uint8_t *)pmm_phys_to_virt(node->frames[page]) + offset,
               (const uint8_t *)buffer + copied, chunk);
        copied += chunk;
    }
    file->position = end;
    node->mtime = tmpfs_now();
    node->ctime = node->mtime;
    *bytes_written = length;
    return 0;
}

static int tmpfs_seek(void *opaque, uint64_t offset) {
    tmpfs_file_t *file = opaque;
    if (!file || offset > TMPFS_MAX_FILE_SIZE) return -1;
    file->position = offset;
    return 0;
}

static int tmpfs_close(void *opaque) {
    tmpfs_file_t *file = opaque;
    if (!file) return -1;
    tmpfs_node_release(file->node);
    kfree(file);
    return 0;
}

static int tmpfs_stat(void *context, const char *path, vfs_node_info_t *info) {
    tmpfs_mount_t *mount = context;
    if (!mount || !path || !info) return -1;
    tmpfs_node_t *node = tmpfs_lookup(mount, path);
    if (!node) return -1;
    tmpfs_fill_info(node, info);
    return 0;
}

static int tmpfs_fstat(void *opaque, vfs_node_info_t *info) {
    tmpfs_file_t *file = opaque;
    if (!file || !file->node || !info) return -1;
    tmpfs_fill_info(file->node, info);
    return 0;
}

static int tmpfs_truncate(void *opaque, uint64_t size) {
    tmpfs_file_t *file = opaque;
    if (!file || !file->node) return -1;
    return tmpfs_set_size(file->node, size);
}

static int tmpfs_allocate(void *opaque, uint64_t offset, uint64_t length) {
    tmpfs_file_t *file = opaque;
    if (!file || !file->node || !length ||
        offset > TMPFS_MAX_FILE_SIZE ||
        length > TMPFS_MAX_FILE_SIZE - offset) return -1;
    uint64_t end = offset + length;
    if (end <= file->node->size) return 0;
    return tmpfs_set_size(file->node, end);
}

static int tmpfs_sync(void *opaque, int data_only) {
    (void)data_only;
    return opaque ? 0 : -1;
}

static int tmpfs_opendir(void *context, const char *path, void **out) {
    tmpfs_mount_t *mount = context;
    if (!mount || !path || !out) return -1;
    *out = NULL;
    tmpfs_node_t *node = tmpfs_lookup(mount, path);
    if (!node || !tmpfs_is_directory(node)) return -1;
    tmpfs_dir_t *directory = kmalloc(sizeof(*directory));
    if (!directory) return -1;
    tmpfs_node_retain(node);
    directory->node = node;
    directory->cursor = 0;
    *out = directory;
    return 0;
}

static int tmpfs_readdir(void *opaque, vfs_dirent_t *entry) {
    tmpfs_dir_t *directory = opaque;
    if (!directory || !directory->node || !entry) return -1;
    tmpfs_node_t *child = directory->node->children;
    for (uint64_t index = 0; index < directory->cursor && child;
         ++index)
        child = child->next;
    if (!child) return 0;
    ++directory->cursor;
    memset(entry, 0, sizeof(*entry));
    size_t length = strlen(child->name);
    if (length > VFS_NAME_MAX) return -1;
    memcpy(entry->name, child->name, length + 1U);
    tmpfs_fill_info(child, &entry->node);
    return 1;
}

static int tmpfs_closedir(void *opaque) {
    tmpfs_dir_t *directory = opaque;
    if (!directory) return -1;
    tmpfs_node_release(directory->node);
    kfree(directory);
    return 0;
}

static int tmpfs_mkdir(void *context, const char *path) {
    tmpfs_mount_t *mount = context;
    if (!mount || !path) return -1;
    tmpfs_node_t *parent = NULL;
    char leaf[VFS_NAME_MAX + 1];
    if (tmpfs_lookup_parent(mount, path, &parent, leaf, sizeof(leaf)))
        return -1;
    if (!parent || !tmpfs_is_directory(parent)) return -1;
    return tmpfs_new_node(TMPFS_DIRECTORY_MODE, leaf, strlen(leaf), parent)
        ? 0 : -1;
}

static void tmpfs_detach(tmpfs_node_t *parent, tmpfs_node_t *node) {
    if (!parent || !node) return;
    tmpfs_node_t **link = &parent->children;
    while (*link && *link != node) link = &(*link)->next;
    if (*link) *link = node->next;
    node->next = NULL;
    node->parent = NULL;
}

static int tmpfs_unlink(void *context, const char *path) {
    tmpfs_mount_t *mount = context;
    if (!mount || !path) return -1;
    tmpfs_node_t *parent = NULL;
    char leaf[VFS_NAME_MAX + 1];
    tmpfs_node_t *node = tmpfs_lookup_parent(mount, path, &parent, leaf,
                                             sizeof(leaf));
    if (!node || !parent) return -1;
    if (tmpfs_is_directory(node) && node->children) return -1;
    tmpfs_detach(parent, node);
    if (node->name) {
        kfree(node->name);
        node->name = NULL;
    }
    uint64_t now = tmpfs_now();
    parent->mtime = now;
    parent->ctime = now;
    /* Drop the directory-entry reference. Open handles and mappings still
     * hold their own references, so an unlinked file remains usable. */
    tmpfs_node_release(node);
    return 0;
}

static int tmpfs_rename(void *context, const char *old_path,
                        const char *new_path, int no_replace) {
    tmpfs_mount_t *mount = context;
    if (!mount || !old_path || !new_path) return -1;
    tmpfs_node_t *old_parent = NULL;
    tmpfs_node_t *new_parent = NULL;
    char old_leaf[VFS_NAME_MAX + 1];
    char new_leaf[VFS_NAME_MAX + 1];
    tmpfs_node_t *node = tmpfs_lookup_parent(mount, old_path, &old_parent,
                                             old_leaf, sizeof(old_leaf));
    tmpfs_node_t *existing = tmpfs_lookup_parent(mount, new_path, &new_parent,
                                                 new_leaf, sizeof(new_leaf));
    if (!node || !old_parent || !new_parent ||
        !tmpfs_is_directory(new_parent)) return -1;
    if (node == existing) return 0;
    if (tmpfs_is_directory(node)) {
        for (tmpfs_node_t *ancestor = new_parent; ancestor;
             ancestor = ancestor->parent)
            if (ancestor == node) return -1;
    }
    if (existing) {
        if (no_replace) return VFS_RENAME_EXISTS;
        if (tmpfs_is_directory(existing) != tmpfs_is_directory(node) ||
            (tmpfs_is_directory(existing) && existing->children))
            return -1;
    }
    /* Allocate the new name before removing any directory entry so a failed
     * allocation cannot leave the tree inconsistent. */
    char *name_copy = kmalloc(strlen(new_leaf) + 1U);
    if (!name_copy) return -1;
    memcpy(name_copy, new_leaf, strlen(new_leaf) + 1U);
    if (existing) {
        tmpfs_detach(new_parent, existing);
        if (existing->name) {
            kfree(existing->name);
            existing->name = NULL;
        }
        tmpfs_node_release(existing);
    }
    tmpfs_detach(old_parent, node);
    if (node->name) kfree(node->name);
    node->name = name_copy;
    node->parent = new_parent;
    node->next = new_parent->children;
    new_parent->children = node;
    uint64_t now = tmpfs_now();
    node->ctime = now;
    old_parent->mtime = now;
    new_parent->mtime = now;
    return 0;
}

static int tmpfs_chmod(void *context, const char *path, uint32_t mode) {
    tmpfs_mount_t *mount = context;
    if (!mount || !path) return -1;
    tmpfs_node_t *node = tmpfs_lookup(mount, path);
    if (!node) return -1;
    node->mode = (node->mode & TMPFS_MODE_TYPE_MASK) | (mode & 07777U);
    node->ctime = tmpfs_now();
    return 0;
}

static int tmpfs_set_times(void *context, const char *path,
                           const vfs_node_info_t *times) {
    tmpfs_mount_t *mount = context;
    if (!mount || !path || !times) return -1;
    tmpfs_node_t *node = tmpfs_lookup(mount, path);
    if (!node) return -1;
    if (times->atime) node->atime = times->atime;
    if (times->mtime) node->mtime = times->mtime;
    if (times->ctime) node->ctime = times->ctime;
    if (times->birthtime) node->birthtime = times->birthtime;
    return 0;
}

static int tmpfs_statfs(void *context, vfs_fs_info_t *info) {
    (void)context;
    if (!info) return -1;
    uint64_t used_pages = 0, total_pages = 0;
    pmm_stats(&used_pages, &total_pages);
    memset(info, 0, sizeof(*info));
    info->type = 0x01021994U; /* TMPFS_MAGIC */
    info->block_size = PAGE_SIZE;
    info->blocks = total_pages;
    info->free_blocks = total_pages > used_pages
        ? total_pages - used_pages : 0;
    info->available_blocks = info->free_blocks;
    info->name_max = VFS_NAME_MAX;
    info->fsid[0] = 0x544d5046;
    info->fsid[1] = 0x53000001;
    return 0;
}

static const vfs_backend_t tmpfs_backend = {
    .open = tmpfs_open,
    .read = tmpfs_read,
    .write = tmpfs_write,
    .seek = tmpfs_seek,
    .close = tmpfs_close,
    .stat = tmpfs_stat,
    .opendir = tmpfs_opendir,
    .readdir = tmpfs_readdir,
    .closedir = tmpfs_closedir,
    .mkdir = tmpfs_mkdir,
    .chmod = tmpfs_chmod,
    .set_times = tmpfs_set_times,
    .unlink = tmpfs_unlink,
    .rename = tmpfs_rename,
    .fstat = tmpfs_fstat,
    .statfs = tmpfs_statfs,
    .sync = tmpfs_sync,
    .truncate = tmpfs_truncate,
    .allocate = tmpfs_allocate,
};

int tmpfs_vfs_mount(const char *mount_point) {
    if (!mount_point) return -1;
    tmpfs_mount_t *mount = kmalloc(sizeof(*mount));
    if (!mount) return -1;
    memset(mount, 0, sizeof(*mount));
    mount->root = tmpfs_new_node(TMPFS_ROOT_MODE, "/", 1U, NULL);
    if (!mount->root) {
        kfree(mount);
        return -1;
    }
    /* The mount root's initial reference is owned by the mount itself and is
     * never dropped. */
    if (vfs_mount(mount_point, &tmpfs_backend, mount) != 0) {
        tmpfs_node_release(mount->root);
        kfree(mount);
        return -1;
    }
    return 0;
}
