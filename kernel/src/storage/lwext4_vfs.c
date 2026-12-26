#include "lwext4_vfs.h"

#include "vfs.h"
#include "lwext4_blockdev.h"
#include "block.h"
#include "../mm/kmalloc.h"
#include "../sched/sched.h"
#include "../sched/thread.h"
#include "../string.h"
#include "../sync.h"
#include "../kprintf.h"
#include "../time/clock.h"

#include <ext4.h>
#include <ext4_inode.h>
#include <ext4_super.h>

#define LWEXT4_MOUNT_PATH_MAX 63U
#define LWEXT4_MOUNT_MAX 12U
#define LWEXT4_MAX_TRUNCATE_EXTEND (16ULL * 1024 * 1024)

extern uint64_t apic_ticks(void);

static uint32_t lwext4_now_seconds(void) {
    kernel_timespec64_t now;
    if (kernel_clock_get_realtime(apic_ticks(), &now) != 0 || now.tv_sec <= 0)
        return 0;
    return (uint32_t)now.tv_sec;
}

static const char *const lwext4_device_names[LWEXT4_MOUNT_MAX] = {
    "kernelblk0", "kernelblk1", "kernelblk2", "kernelblk3",
    "kernelblk4", "kernelblk5", "kernelblk6", "kernelblk7",
    "kernelblk8", "kernelblk9", "kernelblk10", "kernelblk11"
};

typedef struct {
    struct ext4_blockdev bdev;
    uint32_t device_id;
    char vfs_mount_path[LWEXT4_MOUNT_PATH_MAX + 1];
    char ext4_mount_path[LWEXT4_MOUNT_PATH_MAX + 2];
    uint8_t read_only;
    uint8_t active;
} lwext4_mount_state_t;

typedef struct {
    ext4_file file;
    lwext4_mount_state_t *mount;
    uint32_t mode;
    char *path;
    vfs_node_info_t node;
} lwext4_file_t;

typedef struct {
    ext4_dir dir;
    lwext4_mount_state_t *mount;
} lwext4_dir_t;

static lwext4_mount_state_t mounts[LWEXT4_MOUNT_MAX];
static thread_t *lwext4_lock_owner;
static thread_waiter_node_t *lwext4_lock_wait_head;
static thread_waiter_node_t *lwext4_lock_wait_tail;
static uint8_t lwext4_lock_poisoned;

static void lwext4_lock(void) {
    thread_t *self = sched_current();
    if (!self) kpanic("lwext4: lock without current thread");
    sched_lock();
    if (lwext4_lock_poisoned) {
        sched_unlock();
        /* A partial ext4 transaction is not safe to resume, but a damaged
         * volume must not turn a later caller into a whole-kernel panic. */
        thread_exit();
    }
    if (!lwext4_lock_owner) {
        lwext4_lock_owner = self;
        sched_unlock();
        return;
    }
    if (lwext4_lock_owner == self) {
        kprintf("lwext4: recursive lock thread=%s pc=%lx\n",
                self->name ? self->name : "?",
                (uint64_t)(uintptr_t)__builtin_return_address(0));
        kpanic("lwext4: recursive filesystem lock");
    }

    thread_waiter_node_t *waiter = &self->lwext4_waiter;
    if (waiter->queued || waiter->object)
        kpanic("lwext4: thread already queued for filesystem lock");
    waiter->thread = self;
    waiter->object = &lwext4_lock_owner;
    waiter->kind = 1;
    waiter->queued = 1;
    waiter->granted = 0;
    waiter->next = 0;
    if (lwext4_lock_wait_tail)
        lwext4_lock_wait_tail->next = waiter;
    else
        lwext4_lock_wait_head = waiter;
    lwext4_lock_wait_tail = waiter;
    self->state = THREAD_BLOCKED;
    schedule_locked();

    /* Unlock hands ownership directly to this waiter. */
    sched_lock();
    if (lwext4_lock_poisoned) {
        sched_unlock();
        thread_exit();
    }
    if (lwext4_lock_owner != self || !waiter->granted || waiter->queued)
        kpanic("lwext4: invalid filesystem lock handoff");
    memset(waiter, 0, sizeof(*waiter));
    sched_unlock();
}

static void lwext4_unlock(void) {
    thread_t *self = sched_current();
    if (!self) kpanic("lwext4: unlock without current thread");
    sched_lock();
    if (lwext4_lock_owner != self)
        kpanic("lwext4: unlock by non-owner");
    thread_waiter_node_t *waiter = lwext4_lock_wait_head;
    if (waiter) {
        lwext4_lock_wait_head = waiter->next;
        if (!lwext4_lock_wait_head) lwext4_lock_wait_tail = 0;
        waiter->next = 0;
        waiter->queued = 0;
        waiter->granted = 1;
        lwext4_lock_owner = waiter->thread;
        sched_wake_locked(waiter->thread);
    } else {
        lwext4_lock_owner = 0;
    }
    sched_unlock();
}

void lwext4_vfs_thread_exit_locked(struct thread *raw_thread) {
    thread_t *thread = raw_thread;
    if (!thread) return;
    thread_waiter_node_t *waiter = &thread->lwext4_waiter;
    if (waiter->queued && waiter->object == &lwext4_lock_owner) {
        thread_waiter_node_t **link = &lwext4_lock_wait_head;
        while (*link && *link != waiter) link = &(*link)->next;
        if (*link == waiter) {
            *link = waiter->next;
            if (lwext4_lock_wait_tail == waiter) {
                lwext4_lock_wait_tail = 0;
                for (thread_waiter_node_t *node = lwext4_lock_wait_head;
                     node; node = node->next)
                    lwext4_lock_wait_tail = node;
            }
        }
        memset(waiter, 0, sizeof(*waiter));
    }
    if (lwext4_lock_owner == thread) {
        /* The owner may be blocked in a VFS call waiting for a user-mode
         * block service. Its partially completed ext4 operation cannot be
         * rolled back safely when an external kill discards that stack. */
        lwext4_lock_poisoned = 1;
        lwext4_lock_owner = 0;
        while (lwext4_lock_wait_head) {
            thread_waiter_node_t *next = lwext4_lock_wait_head;
            thread_t *wake = next->thread;
            lwext4_lock_wait_head = next->next;
            memset(next, 0, sizeof(*next));
            if (wake) sched_wake_locked(wake);
        }
        lwext4_lock_wait_tail = 0;
    }
}

static const struct ext4_lock ext4_lock_ops = {
    .lock = lwext4_lock,
    .unlock = lwext4_unlock
};

static size_t lwext4_length(const char *text, size_t limit) {
    size_t length = 0;
    if (!text) return limit;
    while (length < limit && text[length]) ++length;
    return length;
}

static int lwext4_path(lwext4_mount_state_t *mount, const char *relative,
                       char output[4096]) {
    if (!mount || !relative || relative[0] != '/') return -1;
    size_t prefix = strlen(mount->ext4_mount_path);
    size_t relative_length = lwext4_length(relative, 4096);
    if (relative_length == 4096) return -1;
    size_t suffix = relative_length > 1 ? relative_length - 1 : 0;
    if (prefix + suffix >= 4096) return -1;
    memcpy(output, mount->ext4_mount_path, prefix);
    if (suffix) memcpy(output + prefix, relative + 1, suffix);
    output[prefix + suffix] = '\0';
    return 0;
}

static int lwext4_stat_path(lwext4_mount_state_t *mount, const char *relative,
                            vfs_node_info_t *info) {
    if (!mount || !mount->active || !info) return -1;
    /* Keep the path off the per-thread kernel stack while lwext4 traverses
     * extents and directories; Linux openat already has a nested VFS frame. */
    char *path = kmalloc(4096);
    if (!path) return -1;
    if (lwext4_path(mount, relative, path) != 0) {
        kfree(path);
        return -1;
    }
    uint32_t inode_number = 0;
    struct ext4_inode inode;
    if (ext4_raw_inode_fill(path, &inode_number, &inode) != 0) {
        kfree(path);
        return -1;
    }
    struct ext4_sblock *superblock = 0;
    if (ext4_get_sblock(mount->ext4_mount_path, &superblock) != 0 ||
        !superblock) {
        kfree(path);
        return -1;
    }
    uint32_t mode = ext4_inode_get_mode(superblock, &inode);
    info->size = ext4_inode_get_size(superblock, &inode);
    info->inode = inode_number;
    info->mode = mode;
    info->flags = (mode & EXT4_INODE_MODE_TYPE_MASK) ==
                          EXT4_INODE_MODE_DIRECTORY
                      ? VFS_NODE_DIRECTORY : 0;
    info->atime = ext4_inode_get_access_time(&inode);
    info->mtime = ext4_inode_get_modif_time(&inode);
    info->ctime = ext4_inode_get_change_inode_time(&inode);
    info->birthtime = ext4_inode_get_crtime(&inode);
    kfree(path);
    return 0;
}

static int lwext4_fstat(void *opaque, vfs_node_info_t *info);

static int lwext4_open_file(void *context, const char *relative,
                            uint32_t flags, void **out) {
    lwext4_mount_state_t *mount = context;
    if (!mount || !mount->active || !relative || !out) return -1;
    if (mount->read_only &&
        (flags & (VFS_OPEN_WRITE | VFS_OPEN_CREATE | VFS_OPEN_TRUNCATE |
                  VFS_OPEN_APPEND)))
        return -1;
#if BLOCK_IO_DIAG
    uint64_t diag_start = apic_ticks();
    uint64_t diag_reads0 = 0, diag_hits0 = 0, diag_misses0 = 0;
    uint64_t diag_direct0 = 0, diag_fill0 = 0;
    int diag_stats = lwext4_blockdev_diag_read_stats(
        &diag_reads0, &diag_hits0, &diag_misses0, &diag_direct0,
        &diag_fill0);
    int diag_pre_stat = 0;
#endif
    char *path = kmalloc(4096);
    if (!path) return -1;
    if (lwext4_path(mount, relative, path) != 0) {
        kfree(path);
        return -1;
    }
    /* Only creation needs to know whether the entry existed (for crtime).
     * Read-only opens and opens of existing files go straight to lwext4;
     * its open result carries the open error and truncate behavior, so an
     * extra pre-open path walk is redundant. Permissions remain enforced by
     * the VFS/syscall layer, not by this pre-stat. */
    int existed = 0;
    if (flags & VFS_OPEN_CREATE) {
#if BLOCK_IO_DIAG
        diag_pre_stat = 1;
#endif
        vfs_node_info_t before;
        existed = lwext4_stat_path(mount, relative, &before) == 0;
    }
    /* Allocation may need to preserve existing bytes even for a write-only
     * VFS handle. The VFS wrapper still enforces the requested access mode. */
    int ext4_flags = (flags & VFS_OPEN_WRITE) ? O_RDWR : O_RDONLY;
    if (flags & VFS_OPEN_CREATE) ext4_flags |= O_CREAT;
    if (flags & VFS_OPEN_TRUNCATE) ext4_flags |= O_TRUNC;
    if (flags & VFS_OPEN_APPEND) ext4_flags |= O_APPEND;
    lwext4_file_t *file = kmalloc(sizeof(*file));
    if (!file) {
        kfree(path);
        return -1;
    }
    file->mount = mount;
    file->path = 0;
    file->node = (vfs_node_info_t){0};
    size_t relative_length = strlen(relative);
    char *relative_copy = kmalloc(relative_length + 1U);
    if (relative_copy) {
        memcpy(relative_copy, relative, relative_length + 1U);
        file->path = relative_copy;
    }
    int open_rc = ext4_fopen2(&file->file, path, ext4_flags);
    uint32_t current_time = 0;
    if (open_rc == 0 && !mount->read_only &&
        (flags & (VFS_OPEN_WRITE | VFS_OPEN_CREATE | VFS_OPEN_TRUNCATE |
                  VFS_OPEN_APPEND))) {
        current_time = lwext4_now_seconds();
        if (current_time) {
            (void)ext4_atime_set(path, current_time);
            (void)ext4_mtime_set(path, current_time);
            (void)ext4_ctime_set(path, current_time);
            if ((flags & VFS_OPEN_CREATE) && !existed)
                (void)ext4_crtime_set(path, current_time);
        }
    }
    kfree(path);
    if (open_rc != 0) {
        kfree(file->path);
        kfree(file);
        return -1;
    }
    vfs_node_info_t node;
    /* Metadata comes from the inode that was actually opened. A second path
     * walk could race with truncate/rename and was the dominant open cost. */
    if (lwext4_fstat(file, &node) != 0) {
        (void)ext4_fclose(&file->file);
        kfree(file->path);
        kfree(file);
        return -1;
    }
    if (current_time) {
        if (!node.atime) node.atime = current_time;
        if (!node.mtime) node.mtime = current_time;
        if (!node.ctime) node.ctime = current_time;
        if ((flags & VFS_OPEN_CREATE) && !existed && !node.birthtime)
            node.birthtime = current_time;
    }
    file->mode = node.mode;
    file->node = node;
#if BLOCK_IO_DIAG
    if (diag_stats == 0) {
        static uint32_t diag_open_logs;
        uint64_t diag_reads1 = 0, diag_hits1 = 0, diag_misses1 = 0;
        uint64_t diag_direct1 = 0, diag_fill1 = 0;
        if (lwext4_blockdev_diag_read_stats(
                &diag_reads1, &diag_hits1, &diag_misses1,
                &diag_direct1, &diag_fill1) == 0 &&
            diag_open_logs < 64) {
            diag_open_logs++;
            kprintf("IODIAG vfsopen flags=%lu pre_stat=%d post_inode=1 "
                    "elapsed=%lu reads=%lu hits=%lu misses=%lu direct=%lu "
                    "fill_sectors=%lu\n",
                    (unsigned long)flags, diag_pre_stat,
                    apic_ticks() - diag_start,
                    diag_reads1 - diag_reads0, diag_hits1 - diag_hits0,
                    diag_misses1 - diag_misses0,
                    diag_direct1 - diag_direct0,
                    diag_fill1 - diag_fill0);
        }
    }
#endif
    *out = file;
    return 0;
}

static int lwext4_read_file(void *opaque, void *buffer, size_t length,
                            size_t *done) {
    lwext4_file_t *file = opaque;
#if BLOCK_IO_DIAG
    uint64_t diag_start = apic_ticks();
    uint64_t diag_reads0 = 0, diag_hits0 = 0, diag_misses0 = 0;
    uint64_t diag_direct0 = 0, diag_fill0 = 0;
    int diag_stats = lwext4_blockdev_diag_read_stats(
        &diag_reads0, &diag_hits0, &diag_misses0, &diag_direct0,
        &diag_fill0);
#endif
    int result = file && done && (!length || buffer) &&
                         ext4_fread(&file->file, buffer, length, done) == 0
                     ? 0 : -1;
#if BLOCK_IO_DIAG
    if (diag_stats == 0 && length >= 32768) {
        static uint32_t diag_vfs_read_logs;
        uint64_t diag_reads1 = 0, diag_hits1 = 0, diag_misses1 = 0;
        uint64_t diag_direct1 = 0, diag_fill1 = 0;
        if (lwext4_blockdev_diag_read_stats(
                &diag_reads1, &diag_hits1, &diag_misses1,
                &diag_direct1, &diag_fill1) == 0 &&
            diag_vfs_read_logs < 32) {
            uint64_t elapsed = apic_ticks() - diag_start;
            diag_vfs_read_logs++;
            kprintf("IODIAG vfsread len=%lu elapsed=%lu reads=%lu "
                    "hits=%lu misses=%lu direct=%lu fill_sectors=%lu\n",
                    (unsigned long)length, elapsed,
                    diag_reads1 - diag_reads0, diag_hits1 - diag_hits0,
                    diag_misses1 - diag_misses0,
                    diag_direct1 - diag_direct0,
                    diag_fill1 - diag_fill0);
        }
    }
#endif
    return result;
}

static int lwext4_write_file(void *opaque, const void *buffer, size_t length,
                             size_t *done) {
    lwext4_file_t *file = opaque;
    if (done) *done = 0;
    return file && file->mount && !file->mount->read_only && done &&
                   (!length || buffer) &&
                   ext4_fwrite(&file->file, buffer, length, done) == 0
               ? 0 : -1;
}

static int lwext4_seek_file(void *opaque, uint64_t offset) {
    lwext4_file_t *file = opaque;
    if (!file || offset > INT64_MAX) return -1;
    return ext4_fseek(&file->file, (int64_t)offset, SEEK_SET) == 0 ? 0 : -1;
}

static int lwext4_close_file(void *opaque) {
    lwext4_file_t *file = opaque;
    if (!file) return -1;
    lwext4_mount_state_t *mount = file->mount;
    /* ext4_fclose clears the handle flags. Capture them first so read-only
     * closes do not trigger a filesystem-wide cache/device flush. */
    uint32_t handle_flags = file->file.flags;
    int rc = ext4_fclose(&file->file);
    if (rc == 0 && mount && mount->active && !mount->read_only &&
        (handle_flags & (O_WRONLY | O_RDWR)) != 0) {
        if (ext4_cache_flush(mount->ext4_mount_path) != 0 ||
            block_device_flush(mount->device_id) != 0)
            rc = -1;
    }
    kfree(file->path);
    kfree(file);
    return rc == 0 ? 0 : -1;
}

static int lwext4_stat(void *context, const char *relative,
                       vfs_node_info_t *info) {
    return lwext4_stat_path(context, relative, info);
}

static int lwext4_fstat(void *opaque, vfs_node_info_t *info) {
    lwext4_file_t *file = opaque;
    if (!file || !info || !file->mount || !file->mount->active) return -1;
    /* Refresh by inode number rather than by path. The generic VFS calls
     * fstat before each read chunk; a full lwext4_stat_path traversal there
     * walks every directory and thrashes the metadata caches. The inode is
     * stable for the open handle and reflects external truncate/extend. */
    struct ext4_inode inode;
    if (ext4_file_inode_fill(&file->file, &inode) != 0) return -1;
    struct ext4_sblock *superblock = 0;
    if (ext4_get_sblock(file->mount->ext4_mount_path, &superblock) != 0 ||
        !superblock)
        return -1;
    uint32_t mode = ext4_inode_get_mode(superblock, &inode);
    vfs_node_info_t fresh;
    memset(&fresh, 0, sizeof(fresh));
    fresh.size = ext4_inode_get_size(superblock, &inode);
    fresh.inode = file->file.inode;
    fresh.mode = mode;
    fresh.flags = (mode & EXT4_INODE_MODE_TYPE_MASK) ==
                          EXT4_INODE_MODE_DIRECTORY
                      ? VFS_NODE_DIRECTORY : 0;
    fresh.atime = ext4_inode_get_access_time(&inode);
    fresh.mtime = ext4_inode_get_modif_time(&inode);
    fresh.ctime = ext4_inode_get_change_inode_time(&inode);
    fresh.birthtime = ext4_inode_get_crtime(&inode);
    file->node = fresh;
    file->mode = mode;
    file->file.fsize = fresh.size;
    *info = fresh;
    return 0;
}

static int lwext4_sync_file(void *opaque, int data_only) {
    (void)data_only;
    lwext4_file_t *file = opaque;
    if (!file || !file->mount || !file->mount->active) return -1;
    if (file->mount->read_only) return 0;
    if (ext4_cache_flush(file->mount->ext4_mount_path) != 0) return -1;
    return block_device_flush(file->mount->device_id) == 0 ? 0 : -1;
}

static int lwext4_truncate_file(void *opaque, uint64_t size) {
    lwext4_file_t *file = opaque;
    if (!file || !file->mount || !file->mount->active ||
        file->mount->read_only || size > INT64_MAX)
        return -1;
    uint64_t current = ext4_fsize(&file->file);
    if (size <= current)
        return ext4_ftruncate(&file->file, size) == 0 ? 0 : -1;
    if (size - current > LWEXT4_MAX_TRUNCATE_EXTEND)
        return -1;
    int seek_result = ext4_fseek(&file->file, (int64_t)current, SEEK_SET);
    if (seek_result != 0) {
        kprintf("lwext4 extend seek failed: offset=%lu rc=%d\n", current, seek_result);
        return -1;
    }
    const size_t zero_size = 16384;
    uint8_t *zeroes = kmalloc(zero_size);
    if (!zeroes) return -1;
    memset(zeroes, 0, zero_size);
    int result = 0;
    while (current < size) {
        size_t amount = (size - current) < zero_size
                            ? (size_t)(size - current) : zero_size;
        size_t written = 0;
        int write_result = ext4_fwrite(&file->file, zeroes, amount, &written);
        if (write_result != 0 || written != amount) {
            kprintf("lwext4 extend write failed: offset=%lu size=%lu wrote=%lu rc=%d\n",
                    current, (uint64_t)amount, (uint64_t)written, write_result);
            result = -1;
            break;
        }
        current += written;
    }
    kfree(zeroes);
    return result;
}

static int lwext4_allocate_file(void *opaque, uint64_t offset, uint64_t length) {
    lwext4_file_t *file = opaque;
    if (!file || !file->mount || !file->mount->active || file->mount->read_only ||
        !length || offset > INT64_MAX || length > (uint64_t)INT64_MAX - offset)
        return -1;
    uint64_t old_size = ext4_fsize(&file->file);
    uint64_t end = offset + length;
    /* fallocate may exceed the per-truncate extension limit, including for
     * a large application cache. Allocate in bounded extensions. */
    uint64_t current = old_size;
    while (current < end) {
        uint64_t extension = end - current;
        if (extension > LWEXT4_MAX_TRUNCATE_EXTEND)
            extension = LWEXT4_MAX_TRUNCATE_EXTEND;
        current += extension;
        if (lwext4_truncate_file(file, current) != 0) return -1;
    }
    /* Writing the existing bytes back also allocates any holes in an imported
     * sparse file. New bytes were allocated by the extension above. */
    uint64_t stop = end < old_size ? end : old_size;
    if (offset >= stop) return 0;
    uint8_t *buffer = kmalloc(4096);
    if (!buffer) return -1;
    int rc = 0;
    while (offset < stop) {
        size_t amount = stop - offset < 4096 ? (size_t)(stop - offset) : 4096;
        size_t read = 0, written = 0;
        if (ext4_fseek(&file->file, (int64_t)offset, SEEK_SET) != 0 ||
            ext4_fread(&file->file, buffer, amount, &read) != 0 || read != amount ||
            ext4_fseek(&file->file, (int64_t)offset, SEEK_SET) != 0 ||
            ext4_fwrite(&file->file, buffer, amount, &written) != 0 ||
            written != amount) { rc = -1; break; }
        offset += amount;
    }
    kfree(buffer);
    return rc;
}

static int lwext4_open_dir(void *context, const char *relative, void **out) {
    lwext4_mount_state_t *mount = context;
    if (!mount || !mount->active || !relative || !out) return -1;
    char *path = kmalloc(4096);
    if (!path) return -1;
    if (lwext4_path(mount, relative, path) != 0) {
        kfree(path);
        return -1;
    }
    lwext4_dir_t *dir = kmalloc(sizeof(*dir));
    if (!dir) {
        kfree(path);
        return -1;
    }
    dir->mount = mount;
    int open_rc = ext4_dir_open(&dir->dir, path);
    kfree(path);
    if (open_rc != 0) {
        kfree(dir);
        return -1;
    }
    *out = dir;
    return 0;
}

static int lwext4_read_dir(void *opaque, vfs_dirent_t *entry) {
    lwext4_dir_t *dir = opaque;
    if (!dir || !entry) {
        kprintf("lwext4_read_dir: invalid dir or entry\n");
        return -1;
    }
    const ext4_direntry *source = ext4_dir_entry_next(&dir->dir);
    if (!source) return 0;
    size_t length = source->name_length;
    if (length > VFS_NAME_MAX) {
        kprintf("lwext4_read_dir: overlong name len=%lu inode=%u\n",
                (unsigned long)length, source->inode);
        return -1;
    }
    memcpy(entry->name, source->name, length);
    entry->name[length] = '\0';
    entry->node.inode = source->inode;
    entry->node.size = 0;
    entry->node.mode = source->inode_type == EXT4_DE_DIR
                           ? EXT4_INODE_MODE_DIRECTORY | 0755U
                           : EXT4_INODE_MODE_FILE | 0644U;
    entry->node.flags = source->inode_type == EXT4_DE_DIR
                            ? VFS_NODE_DIRECTORY : 0;
    entry->node.atime = 0;
    entry->node.mtime = 0;
    entry->node.ctime = 0;
    entry->node.birthtime = 0;
    return 1;
}

static int lwext4_close_dir(void *opaque) {
    lwext4_dir_t *dir = opaque;
    if (!dir) return -1;
    int rc = ext4_dir_close(&dir->dir);
    kfree(dir);
    return rc == 0 ? 0 : -1;
}

static int lwext4_mkdir(void *context, const char *relative) {
    lwext4_mount_state_t *mount = context;
    if (!mount || !mount->active || mount->read_only) return -1;
    char *path = kmalloc(4096);
    if (!path) return -1;
    if (lwext4_path(context, relative, path) != 0) {
        kfree(path);
        return -1;
    }
    int rc = ext4_dir_mk(path);
    kfree(path);
    return rc == 0 ? 0 : -1;
}

static int lwext4_chmod(void *context, const char *relative, uint32_t mode) {
    lwext4_mount_state_t *mount = context;
    if (!mount || !mount->active || mount->read_only) return -1;
    char *path = kmalloc(4096);
    if (!path) return -1;
    if (lwext4_path(context, relative, path) != 0) {
        kfree(path);
        return -1;
    }
    /* ext4_mode_set() takes the mount's EXT4_MP_LOCK itself. */
    int rc = ext4_mode_set(path, mode & 07777U);
    kfree(path);
    return rc == 0 ? 0 : -1;
}

static int lwext4_set_times(void *context, const char *relative,
                            const vfs_node_info_t *times) {
    lwext4_mount_state_t *mount = context;
    if (!mount || !mount->active || mount->read_only || !times ||
        times->atime > UINT32_MAX || times->mtime > UINT32_MAX ||
        times->ctime > UINT32_MAX || times->birthtime > UINT32_MAX)
        return -1;
    char *path = kmalloc(4096);
    if (!path) return -1;
    if (lwext4_path(context, relative, path) != 0) {
        kfree(path);
        return -1;
    }
    int rc = 0;
    if (ext4_atime_set(path, (uint32_t)times->atime) != 0) rc = -1;
    if (ext4_mtime_set(path, (uint32_t)times->mtime) != 0) rc = -1;
    if (ext4_ctime_set(path, (uint32_t)times->ctime) != 0) rc = -1;
    /* ext2-style inodes have no crtime; GetFileTime then reads ctime. */
    (void)ext4_crtime_set(path, (uint32_t)times->birthtime);
    kfree(path);
    return rc;
}

static int lwext4_unlink(void *context, const char *relative) {
    lwext4_mount_state_t *mount = context;
    if (!mount || !mount->active || mount->read_only) return -1;
    char *path = kmalloc(4096);
    if (!path) return -1;
    vfs_node_info_t info;
    if (lwext4_path(mount, relative, path) != 0 ||
        lwext4_stat_path(mount, relative, &info) != 0) {
        kfree(path);
        return -1;
    }
    if (info.flags & VFS_NODE_DIRECTORY) {
        lwext4_dir_t directory;
        memset(&directory, 0, sizeof(directory));
        if (ext4_dir_open(&directory.dir, path) != 0) {
            kfree(path);
            return -1;
        }
        const ext4_direntry *entry;
        int empty = 1;
        while ((entry = ext4_dir_entry_next(&directory.dir)) != 0) {
            if ((entry->name_length == 1 && entry->name[0] == '.') ||
                (entry->name_length == 2 && entry->name[0] == '.' &&
                 entry->name[1] == '.')) continue;
            empty = 0;
            break;
        }
        if (ext4_dir_close(&directory.dir) != 0 || !empty) {
            kfree(path);
            return -1;
        }
        int rc = ext4_dir_rm(path);
        kfree(path);
        return rc == 0 ? 0 : -1;
    }
    int rc = ext4_fremove(path);
    kfree(path);
    return rc == 0 ? 0 : -1;
}

static int lwext4_rename(void *context, const char *old_relative,
                         const char *new_relative, int no_replace) {
    lwext4_mount_state_t *mount = context;
    if (!mount || !mount->active || mount->read_only) return -1;
    char *paths = kmalloc(8192);
    if (!paths) return -1;
    char *old_path = paths;
    char *new_path = paths + 4096;
    vfs_node_info_t info;
    vfs_node_info_t destination_info;
    if (lwext4_path(mount, old_relative, old_path) != 0 ||
        lwext4_path(mount, new_relative, new_path) != 0 ||
        lwext4_stat_path(mount, old_relative, &info) != 0) {
        kfree(paths);
        return -1;
    }
    int destination_exists =
        lwext4_stat_path(mount, new_relative, &destination_info) == 0;
    if (destination_exists) {
        if (no_replace) {
            kfree(paths);
            return VFS_RENAME_EXISTS;
        }
        if (strcmp(old_path, new_path) == 0 ||
            (info.inode && destination_info.inode &&
             info.inode == destination_info.inode)) {
            kfree(paths);
            return 0;
        }
        if (!(info.flags & VFS_NODE_DIRECTORY)) {
            if (destination_info.flags & VFS_NODE_DIRECTORY) {
                kfree(paths);
                return -1;
            }
            /* Linux rename replaces an existing non-directory target.
             * lwext4's ext4_frename rejects an existing destination, so remove
             * the old target first. The Linux VFS lock keeps this single
             * operation consistent for this OS, though it is not atomic across
             * a crash. */
            if (ext4_fremove(new_path) != 0) {
                kfree(paths);
                return -1;
            }
        }
    }
    int rc = (info.flags & VFS_NODE_DIRECTORY)
                 ? ext4_dir_mv(old_path, new_path)
                 : ext4_frename(old_path, new_path);
    kfree(paths);
    return rc == 0 ? 0 : -1;
}

static int lwext4_symlink(void *context, const char *target,
                          const char *relative) {
    lwext4_mount_state_t *mount = context;
    if (!mount || !mount->active || mount->read_only || !target || !relative)
        return -1;
    size_t target_length = strlen(target);
    if (!target_length || target_length >= 4096) return -1;
    char *path = kmalloc(4096);
    if (!path) return -1;
    if (lwext4_path(mount, relative, path) != 0) {
        kfree(path);
        return -1;
    }
    int rc = ext4_fsymlink(target, path);
    kfree(path);
    return rc == EOK ? 0 : -1;
}

static int lwext4_readlink(void *context, const char *relative, char *buffer,
                           size_t capacity, size_t *length) {
    lwext4_mount_state_t *mount = context;
    if (!mount || !mount->active || !relative || !buffer || !capacity ||
        !length)
        return -1;
    char *path = kmalloc(4096);
    if (!path) return -1;
    if (lwext4_path(mount, relative, path) != 0) {
        kfree(path);
        return -1;
    }
    size_t read = 0;
    int rc = ext4_readlink(path, buffer, capacity, &read);
    kfree(path);
    if (rc != EOK) return -1;
    *length = read;
    return 0;
}

static int lwext4_statfs(void *context, vfs_fs_info_t *info) {
    lwext4_mount_state_t *mount = context;
    if (!mount || !mount->active || !info) return -1;
    struct ext4_mount_stats stats;
    /* ext4_mount_point_stats() takes the mount's EXT4_MP_LOCK itself; taking
     * lwext4_lock() here recurses into the same lock and panics. */
    int rc = ext4_mount_point_stats(mount->ext4_mount_path, &stats);
    if (rc != 0 || !stats.block_size ||
        stats.free_blocks_count > stats.blocks_count ||
        stats.free_inodes_count > stats.inodes_count) return -1;
    memset(info, 0, sizeof(*info));
    info->type = 0xEF53U; /* EXT4_SUPER_MAGIC */
    info->block_size = stats.block_size;
    info->blocks = stats.blocks_count;
    info->free_blocks = stats.free_blocks_count;
    info->available_blocks = stats.free_blocks_count;
    info->files = stats.inodes_count;
    info->free_files = stats.free_inodes_count;
    info->fsid[0] = (int32_t)mount->device_id;
    info->name_max = 255;
    info->flags = mount->read_only ? 1U : 0U; /* ST_RDONLY */
    return 0;
}

static const vfs_backend_t lwext4_vfs_backend = {
    .open = lwext4_open_file,
    .read = lwext4_read_file,
    .write = lwext4_write_file,
    .seek = lwext4_seek_file,
    .close = lwext4_close_file,
    .stat = lwext4_stat,
    .opendir = lwext4_open_dir,
    .readdir = lwext4_read_dir,
    .closedir = lwext4_close_dir,
    .mkdir = lwext4_mkdir,
    .chmod = lwext4_chmod,
    .set_times = lwext4_set_times,
    .unlink = lwext4_unlink,
    .symlink = lwext4_symlink,
    .readlink = lwext4_readlink,
    .rename = lwext4_rename,
    .fstat = lwext4_fstat,
    .statfs = lwext4_statfs,
    .sync = lwext4_sync_file,
    .truncate = lwext4_truncate_file,
    .allocate = lwext4_allocate_file
};

int lwext4_vfs_mount(uint32_t device_id, uint64_t first_sector,
                     uint64_t sector_count, const char *mount_point,
                     bool read_only, bool require_journal) {
    if (!mount_point || (require_journal && read_only)) return -1;
    uint32_t slot = LWEXT4_MOUNT_MAX;
    for (uint32_t i = 0; i < LWEXT4_MOUNT_MAX; ++i) {
        if (!mounts[i].active) {
            slot = i;
            break;
        }
    }
    if (slot == LWEXT4_MOUNT_MAX) return -1;
    lwext4_mount_state_t *mount = &mounts[slot];
    size_t length = lwext4_length(mount_point,
                                  sizeof(mount->vfs_mount_path));
    if (!length || length >= sizeof(mount->vfs_mount_path) ||
        mount_point[0] != '/' ||
        (length > 1 && mount_point[length - 1] == '/')) return -1;
    memset(mount, 0, sizeof(*mount));
    mount->device_id = device_id;
    mount->read_only = read_only;
    memcpy(mount->vfs_mount_path, mount_point, length + 1);
    memcpy(mount->ext4_mount_path, mount_point, length);
    size_t ext4_length = length;
    if (mount_point[length - 1] != '/')
        mount->ext4_mount_path[ext4_length++] = '/';
    mount->ext4_mount_path[ext4_length] = '\0';

    const char *device_name = lwext4_device_names[slot];
    if (lwext4_blockdev_init(&mount->bdev, device_id, first_sector,
                             sector_count, read_only) != 0) {
        kprintf("lwext4: block device initialization failed\n");
        return -1;
    }
    if (ext4_device_register(&mount->bdev, device_name) != 0) {
        kprintf("lwext4: device registration failed\n");
        (void)lwext4_blockdev_fini(&mount->bdev);
        return -1;
    }
    int rc = ext4_mount(device_name, mount->ext4_mount_path, read_only);
    if (rc != 0) {
        kprintf("lwext4: mount failed (%d, read_only=%u)\n", rc,
                (uint64_t)read_only);
        (void)ext4_device_unregister(device_name);
        (void)lwext4_blockdev_fini(&mount->bdev);
        return -1;
    }
    bool has_journal = false;
    if (!read_only) {
        struct ext4_sblock *superblock = 0;
        if (ext4_get_sblock(mount->ext4_mount_path, &superblock) != 0 ||
            !superblock) {
            kprintf("lwext4: mounted volume has no readable superblock\n");
            (void)ext4_umount(mount->ext4_mount_path);
            (void)ext4_device_unregister(device_name);
            (void)lwext4_blockdev_fini(&mount->bdev);
            return -1;
        }
        has_journal = ext4_sb_feature_com(superblock, EXT4_FCOM_HAS_JOURNAL);
        if (require_journal && !has_journal) {
            kprintf("lwext4: refusing writable mount without ext4 journal\n");
            (void)ext4_umount(mount->ext4_mount_path);
            (void)ext4_device_unregister(device_name);
            (void)lwext4_blockdev_fini(&mount->bdev);
            return -1;
        }
        if (has_journal && ext4_recover(mount->ext4_mount_path) != 0) {
            kprintf("lwext4: journal recovery failed\n");
            (void)ext4_umount(mount->ext4_mount_path);
            (void)ext4_device_unregister(device_name);
            (void)lwext4_blockdev_fini(&mount->bdev);
            return -1;
        }
    }
    if (ext4_mount_setup_locks(mount->ext4_mount_path,
                               &ext4_lock_ops) != 0) {
        kprintf("lwext4: mount lock setup failed\n");
        (void)ext4_umount(mount->ext4_mount_path);
        (void)ext4_device_unregister(device_name);
        (void)lwext4_blockdev_fini(&mount->bdev);
        return -1;
    }
    if (has_journal && ext4_journal_start(mount->ext4_mount_path) != 0) {
        kprintf("lwext4: journal startup failed\n");
        (void)ext4_umount(mount->ext4_mount_path);
        (void)ext4_device_unregister(device_name);
        (void)lwext4_blockdev_fini(&mount->bdev);
        return -1;
    }
    if (has_journal)
        kprintf("lwext4: journal recovery and startup PASS\n");
    if (vfs_mount(mount->vfs_mount_path, &lwext4_vfs_backend, mount) != 0) {
        kprintf("lwext4: VFS registration failed\n");
        if (has_journal)
            (void)ext4_journal_stop(mount->ext4_mount_path);
        (void)ext4_umount(mount->ext4_mount_path);
        (void)ext4_device_unregister(device_name);
        (void)lwext4_blockdev_fini(&mount->bdev);
        return -1;
    }
    mount->active = 1;
    return 0;
}
