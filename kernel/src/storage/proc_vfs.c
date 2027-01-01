#include "vfs.h"

#include "../sched/sched.h"
#include "../sched/thread.h"
#include "../mm/kmalloc.h"
#include "../string.h"
#include <stdint.h>

/* Minimal /proc directory tree for the Linux ABI.  proc files such as
 * /proc/self/status and /proc/self/maps remain implemented by the syscall
 * layer; this backend only supplies the directory operations that Chromium's
 * sandbox ProcUtil needs (notably /proc/self/fd). */

typedef enum {
    PROC_DIR_ROOT = 0,
    PROC_DIR_SELF,
    PROC_DIR_THREAD_SELF,
    PROC_DIR_SELF_FD,
    PROC_DIR_THREAD_SELF_FD,
} proc_dir_kind_t;

typedef struct {
    proc_dir_kind_t kind;
    uint64_t position;
} proc_dir_ctx_t;

static int proc_path_is(const char *path, const char *wanted) {
    if (!path || !wanted) return 0;
    size_t length = strlen(path);
    while (length > 1 && path[length - 1] == '/') --length;
    size_t wanted_length = strlen(wanted);
    return length == wanted_length && memcmp(path, wanted, length) == 0;
}

static int proc_parse_fd_path(const char *path, uint32_t *fd_out) {
    const char *prefix = "/self/fd/";
    size_t prefix_length = strlen(prefix);
    if (!path || strncmp(path, prefix, prefix_length) != 0) {
        prefix = "/thread-self/fd/";
        prefix_length = strlen(prefix);
        if (!path || strncmp(path, prefix, prefix_length) != 0) return 0;
    }
    const char *digits = path + prefix_length;
    if (!*digits) return 0;
    uint64_t value = 0;
    for (const char *cursor = digits; *cursor; ++cursor) {
        if (*cursor < '0' || *cursor > '9') return 0;
        value = value * 10U + (uint64_t)(*cursor - '0');
        if (value >= THREAD_LINUX_FD_LIMIT) return 0;
    }
    *fd_out = (uint32_t)value;
    return 1;
}

static int proc_fd_active(const thread_linux_process_t *process, uint32_t fd) {
    if (!process || fd >= THREAD_LINUX_FD_LIMIT) return 0;
    if (process->fds[fd] || process->dir_fds[fd] ||
        process->sockets[fd] || process->eventfds[fd] ||
        process->epolls[fd])
        return 1;
    return fd < 3 && (process->stdio_open_mask & (1U << fd)) != 0;
}

static int proc_fd_mode(const thread_linux_process_t *process, uint32_t fd,
                        vfs_node_info_t *info) {
    if (!info || !proc_fd_active(process, fd)) return -1;
    memset(info, 0, sizeof(*info));
    info->inode = 0x20000ULL + fd;
    if (process->dir_fds[fd]) {
        info->mode = 0040000U | 0555U;
        info->flags = VFS_NODE_DIRECTORY;
    } else {
        info->mode = 0100000U | 0444U;
    }
    return 0;
}

static int proc_fd_nth(const thread_linux_process_t *process, uint64_t index,
                       uint32_t *fd_out) {
    if (!process || !fd_out) return 0;
    uint64_t seen = 0;
    for (uint32_t fd = 0; fd < THREAD_LINUX_FD_LIMIT; ++fd) {
        if (!proc_fd_active(process, fd)) continue;
        if (seen == index) {
            *fd_out = fd;
            return 1;
        }
        ++seen;
    }
    return 0;
}

static int proc_stat(void *context, const char *path, vfs_node_info_t *info) {
    (void)context;
    if (!path || !info) return -1;
    memset(info, 0, sizeof(*info));
    if (proc_path_is(path, "/")) {
        info->inode = 0x20001;
        info->mode = 0040000U | 0555U;
        info->flags = VFS_NODE_DIRECTORY;
        return 0;
    }
    if (proc_path_is(path, "/self") || proc_path_is(path, "/thread-self") ||
        proc_path_is(path, "/self/fd") ||
        proc_path_is(path, "/thread-self/fd") ||
        proc_path_is(path, "/self/task") ||
        proc_path_is(path, "/thread-self/task")) {
        info->inode = 0x20002;
        info->mode = 0040000U | 0555U;
        info->flags = VFS_NODE_DIRECTORY;
        return 0;
    }
    uint32_t fd = 0;
    if (proc_parse_fd_path(path, &fd)) {
        thread_t *thread = sched_current();
        if (!thread || !thread->linux_process) return -1;
        return proc_fd_mode(thread->linux_process, fd, info);
    }
    return -1;
}

static int proc_opendir(void *context, const char *path, void **private_dir) {
    (void)context;
    if (!private_dir) return -1;
    proc_dir_ctx_t *dir = kmalloc(sizeof(*dir));
    if (!dir) return -1;
    memset(dir, 0, sizeof(*dir));
    if (proc_path_is(path, "/")) dir->kind = PROC_DIR_ROOT;
    else if (proc_path_is(path, "/self")) dir->kind = PROC_DIR_SELF;
    else if (proc_path_is(path, "/thread-self"))
        dir->kind = PROC_DIR_THREAD_SELF;
    else if (proc_path_is(path, "/self/fd"))
        dir->kind = PROC_DIR_SELF_FD;
    else if (proc_path_is(path, "/thread-self/fd"))
        dir->kind = PROC_DIR_THREAD_SELF_FD;
    else {
        kfree(dir);
        return -1;
    }
    *private_dir = dir;
    return 0;
}

static void proc_emit(vfs_dirent_t *entry, const char *name, int directory) {
    memset(entry, 0, sizeof(*entry));
    size_t length = strlen(name);
    if (length > VFS_NAME_MAX) length = VFS_NAME_MAX;
    memcpy(entry->name, name, length);
    entry->name[length] = 0;
    entry->node.inode = directory ? 0x20003 : 0x20004;
    entry->node.mode = directory ? (0040000U | 0555U) : (0100000U | 0444U);
    entry->node.flags = directory ? VFS_NODE_DIRECTORY : 0;
}

static int proc_readdir(void *private_dir, vfs_dirent_t *entry) {
    proc_dir_ctx_t *dir = private_dir;
    if (!dir || !entry) return -1;
    if (dir->position == 0) {
        proc_emit(entry, ".", 1);
        ++dir->position;
        return 1;
    }
    if (dir->position == 1) {
        proc_emit(entry, "..", 1);
        ++dir->position;
        return 1;
    }
    if (dir->kind == PROC_DIR_ROOT) {
        static const char *const names[] = { "self", "thread-self" };
        uint64_t index = dir->position - 2;
        if (index >= sizeof(names) / sizeof(names[0])) {
            ++dir->position;
            return 0;
        }
        proc_emit(entry, names[index], 1);
        ++dir->position;
        return 1;
    }
    if (dir->kind == PROC_DIR_SELF || dir->kind == PROC_DIR_THREAD_SELF) {
        if (dir->position == 2) {
            proc_emit(entry, "fd", 1);
            ++dir->position;
            return 1;
        }
        ++dir->position;
        return 0;
    }
    thread_t *thread = sched_current();
    uint32_t fd = 0;
    if (!thread || !thread->linux_process ||
        !proc_fd_nth(thread->linux_process, dir->position - 2, &fd)) {
        ++dir->position;
        return 0;
    }
    char name[16];
    unsigned int length = 0;
    char digits[16];
    unsigned int digit_count = 0;
    uint32_t value = fd;
    do {
        digits[digit_count++] = (char)('0' + value % 10U);
        value /= 10U;
    } while (value);
    while (digit_count) name[length++] = digits[--digit_count];
    name[length] = 0;
    proc_emit(entry, name, 0);
    ++dir->position;
    return 1;
}

static int proc_closedir(void *private_dir) {
    if (!private_dir) return -1;
    kfree(private_dir);
    return 0;
}

static const vfs_backend_t proc_vfs_backend = {
    .stat = proc_stat,
    .opendir = proc_opendir,
    .readdir = proc_readdir,
    .closedir = proc_closedir,
};

int proc_vfs_mount(void) {
    return vfs_mount("/proc", &proc_vfs_backend, 0);
}
