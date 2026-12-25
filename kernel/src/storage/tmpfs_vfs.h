#ifndef KERNEL_STORAGE_TMPFS_VFS_H
#define KERNEL_STORAGE_TMPFS_VFS_H

/* Mount a minimal in-memory POSIX filesystem at mount_point. File data is
 * held in page frames and a node stays alive while any descriptor or mapping
 * still references it, including after unlink(). */
int tmpfs_vfs_mount(const char *mount_point);

#endif
