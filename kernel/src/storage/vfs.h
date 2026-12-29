#ifndef KERNEL_STORAGE_VFS_H
#define KERNEL_STORAGE_VFS_H

#include <stddef.h>
#include <stdint.h>

/* Kernel-internal VFS contract. Paths are absolute, canonical, slash-separated UTF-8
 * byte strings. A backend owns each private_file until close succeeds.
 * Mount registration is boot-only and enforced after vfs_seal_mounts().
 * Backends and open-file cursor operations still require external
 * serialization; the Linux syscall layer currently provides this with one
 * scheduler-backed sleepable lock. Native callers must serialize VFS operations. */
typedef struct vfs_file vfs_file_t;
typedef struct vfs_dir vfs_dir_t;
struct memobj;

#define VFS_NAME_MAX 255U
/* Krita's gmic plugin is a 94 MiB shared-mapped object; the previous 64 MiB
 * cap rejected the mmap with EINVAL before the plugin could load. */
#define VFS_MEMFD_MAX_SIZE (256U * 1024U * 1024U)

enum {
    VFS_SEAL_SEAL = 0x01,
    VFS_SEAL_SHRINK = 0x02,
    VFS_SEAL_GROW = 0x04,
    VFS_SEAL_WRITE = 0x08,
    VFS_SEAL_FUTURE_WRITE = 0x10,
};

typedef struct {
    uint64_t size;
    uint64_t inode;
    uint32_t mode;
    uint32_t flags;
    uint64_t atime;
    uint64_t mtime;
    uint64_t ctime;
    uint64_t birthtime;
    /* Encoded Linux dev_t for character devices (major << 8 | minor). */
    uint64_t rdev;
} vfs_node_info_t;

typedef struct {
    char name[VFS_NAME_MAX + 1];
    vfs_node_info_t node;
} vfs_dirent_t;

typedef struct {
    uint64_t type;
    uint64_t block_size;
    uint64_t blocks;
    uint64_t free_blocks;
    uint64_t available_blocks;
    uint64_t files;
    uint64_t free_files;
    int32_t fsid[2];
    uint64_t name_max;
    uint64_t flags;
} vfs_fs_info_t;

enum {
    VFS_NODE_DIRECTORY = 1u << 0,
    VFS_NODE_CHARACTER = 1u << 1
};

typedef struct vfs_backend {
    int (*open)(void *mount_context, const char *path, uint32_t flags,
                void **private_file);
    int (*read)(void *private_file, void *buffer, size_t length,
                size_t *bytes_read);
    int (*write)(void *private_file, const void *buffer, size_t length,
                 size_t *bytes_written);
    int (*seek)(void *private_file, uint64_t offset);
    int (*close)(void *private_file);
    int (*stat)(void *mount_context, const char *path,
                vfs_node_info_t *info);
    int (*opendir)(void *mount_context, const char *path,
                   void **private_dir);
    /* Return 1 for an entry, 0 at end, and -1 for an error. */
    int (*readdir)(void *private_dir, vfs_dirent_t *entry);
    int (*closedir)(void *private_dir);
    int (*mkdir)(void *mount_context, const char *path);
    int (*chmod)(void *mount_context, const char *path, uint32_t mode);
    int (*set_times)(void *mount_context, const char *path,
                     const vfs_node_info_t *times);
    int (*unlink)(void *mount_context, const char *path);
    /* Create a symbolic link at path with the raw target string. */
    int (*symlink)(void *mount_context, const char *target, const char *path);
    /* Read a symbolic link without following its final component. */
    int (*readlink)(void *mount_context, const char *path, char *buffer,
                    size_t capacity, size_t *length);
    /* Return VFS_RENAME_EXISTS when no_replace encounters a destination. */
    int (*rename)(void *mount_context, const char *old_path,
                  const char *new_path, int no_replace);
    int (*fstat)(void *private_file, vfs_node_info_t *info);
    int (*statfs)(void *mount_context, vfs_fs_info_t *info);
    int (*sync)(void *private_file, int data_only);
    int (*truncate)(void *private_file, uint64_t size);
    /* Allocate backing storage without changing existing bytes. */
    int (*allocate)(void *private_file, uint64_t offset, uint64_t length);
    /* Optional device-specific ioctl; `context` is the calling thread. */
    int (*ioctl)(void *private_file, void *context, uint64_t request,
                 uint64_t argument);
    /* Optional shared mapping pages for offset-addressable device files. */
    int (*shared_pages)(void *private_file, uint64_t offset, uint64_t pages,
                        uint64_t *physical_pages);
} vfs_backend_t;

enum {
    VFS_OPEN_READ = 1u << 0,
    VFS_OPEN_WRITE = 1u << 1,
    VFS_OPEN_CREATE = 1u << 2,
    VFS_OPEN_TRUNCATE = 1u << 3,
    VFS_OPEN_APPEND = 1u << 4
};

/* Mounts may only be added during boot before user services start. Mount
 * points must be absolute and component-terminated ("/" or "/name"). */
int vfs_mount(const char *mount_point, const vfs_backend_t *backend,
              void *mount_context);
/* Permanently reject new mounts after boot-time device discovery completes. */
void vfs_seal_mounts(void);
/* True only for an exact registered mount point. */
int vfs_is_mount_point(const char *path);
int vfs_open(const char *path, uint32_t flags, vfs_file_t **out_file);
/* Create an anonymous, reference-counted in-memory regular file. */
int vfs_create_memfd(uint32_t flags, vfs_file_t **out_file);
/* Distinguish anonymous memory files from mounted filesystem files when
 * enforcing path-write policy at Linux syscall boundaries. */
int vfs_file_is_memfd(vfs_file_t *file);
/* Stable, immutable identity for advisory locks. The device token is unique
 * per mount or anonymous-file backend and remains valid after mount sealing. */
int vfs_file_lock_identity(vfs_file_t *file, const void **device,
                           uint64_t *inode);
/* Seal operations must be serialized with writes and mappings. */
int vfs_memfd_enable_sealing(vfs_file_t *file);
int vfs_memfd_get_seals(vfs_file_t *file);
/* Returns -1 for invalid bits, -2 for a locked seal set, -3 for busy. */
int vfs_memfd_add_seals(vfs_file_t *file, uint32_t seals);
int vfs_file_allows_shared_write(vfs_file_t *file);
/* Export a sealed memfd range as a separately owned buffer. */
int vfs_create_dmabuf(vfs_file_t *memfd, uint64_t offset, uint64_t size,
                      vfs_file_t **out_file);
/* Export a page-aligned MemoryObject range as a separately owned dmabuf. */
int vfs_create_dmabuf_memobj(struct memobj *backing, uint64_t offset,
                             uint64_t size, vfs_file_t **out_file);
int vfs_file_is_dmabuf(vfs_file_t *file);
/* Return physical page frames for a page-aligned memfd range. Caller must
 * serialize this with file writes/truncation and retain the file while mapped. */
int vfs_memfd_get_pages(vfs_file_t *file, uint64_t offset, uint64_t pages,
                        uint64_t *physical_pages);
/* Obtain coherent shared pages for a memfd or supported mounted file. The
 * caller retains the file for as long as any returned page is mapped. */
int vfs_shared_get_pages(vfs_file_t *file, uint64_t offset, uint64_t pages,
                         uint64_t *physical_pages);
int vfs_file_writable(vfs_file_t *file);
/* File and directory references may be retained/released concurrently. Each
 * caller must already own a reference before using or retaining the object. */
int vfs_file_retain(vfs_file_t *file);
int vfs_file_get_append(vfs_file_t *file);
int vfs_file_set_append(vfs_file_t *file, int enabled);
int vfs_file_get_nonblocking(vfs_file_t *file);
void vfs_file_set_nonblocking(vfs_file_t *file, int enabled);
int vfs_read(vfs_file_t *file, void *buffer, size_t length,
             size_t *bytes_read);
int vfs_write(vfs_file_t *file, const void *buffer, size_t length,
              size_t *bytes_written);
uint64_t vfs_tell(vfs_file_t *file);
int vfs_seek(vfs_file_t *file, uint64_t offset);
int vfs_close(vfs_file_t *file);
int vfs_fstat(vfs_file_t *file, vfs_node_info_t *info);
int vfs_fstatfs(vfs_file_t *file, vfs_fs_info_t *info);
/* Optional backend ioctl. Returns -1 when the file has no ioctl handler. */
int vfs_file_ioctl(vfs_file_t *file, void *context, uint64_t request,
                   uint64_t argument);
int vfs_sync(vfs_file_t *file, int data_only);
int vfs_truncate(vfs_file_t *file, uint64_t size);
int vfs_allocate(vfs_file_t *file, uint64_t offset, uint64_t length);
int vfs_stat(const char *path, vfs_node_info_t *info);
/* Create/read a symbolic link. readlink returns the link target up to
 * capacity bytes; it fails when the path is not a symbolic link. */
int vfs_symlink(const char *target, const char *path);
int vfs_readlink(const char *path, char *buffer, size_t capacity,
                 size_t *length);
/* Resolve symbolic links in a canonical absolute path. follow_final == 0
 * leaves the final component unresolved (lstat/readlink/unlink semantics).
 * Returns 0 on success, -1 for an invalid/overlong path, and -2 for a loop. */
int vfs_resolve_path(const char *path, int follow_final, char output[4096]);
/* Linux AF_UNIX pathname socket nodes. bind() creates an S_IFSOCK VFS view;
 * vfs_stat/vfs_chmod/vfs_unlink consult it. Node lifetime is owned by the
 * Linux socket bind/close path; nodes are not directory-listed. */
int vfs_socket_node_add(const char *path, uint32_t mode, uint64_t *id);
int vfs_socket_node_remove_id(uint64_t id);
int vfs_socket_node_exists(const char *path);
int vfs_socket_node_exists_id(uint64_t id);
int vfs_chmod(const char *path, uint32_t mode);
int vfs_set_times(const char *path, const vfs_node_info_t *times);
int vfs_statfs(const char *path, vfs_fs_info_t *info);
int vfs_opendir(const char *path, vfs_dir_t **out_dir);
int vfs_dir_retain(vfs_dir_t *dir);
int vfs_dir_get_nonblocking(vfs_dir_t *dir);
void vfs_dir_set_nonblocking(vfs_dir_t *dir, int enabled);
/* Copy the canonical path attached to an open directory descriptor. */
int vfs_dir_path(vfs_dir_t *dir, char *buffer, size_t capacity);
uint64_t vfs_dir_position(vfs_dir_t *dir);
int vfs_dir_advance(vfs_dir_t *dir);
int vfs_readdir(vfs_dir_t *dir, vfs_dirent_t *entry);
/* Return one just-read entry to the same directory stream. */
int vfs_unread_dirent(vfs_dir_t *dir, const vfs_dirent_t *entry);
int vfs_closedir(vfs_dir_t *dir);
int vfs_mkdir(const char *path);
int vfs_unlink(const char *path);
#define VFS_RENAME_CROSS_DEVICE (-2)
#define VFS_RENAME_EXISTS (-3)
int vfs_rename(const char *old_path, const char *new_path);
int vfs_rename_noreplace(const char *old_path, const char *new_path);

#endif
