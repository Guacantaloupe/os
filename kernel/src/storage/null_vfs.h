#ifndef KERNEL_STORAGE_NULL_VFS_H
#define KERNEL_STORAGE_NULL_VFS_H

/* Mount the bounded Null.sys-compatible sink/read-EOF device at /dev/null. */
int null_vfs_mount(void);

#endif
