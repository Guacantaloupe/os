#ifndef KERNEL_STORAGE_SYSFS_VFS_H
#define KERNEL_STORAGE_SYSFS_VFS_H

/* Mount a minimal synthetic sysfs view for the VirtIO-GPU render node. */
int sysfs_vfs_mount(const char *mount_point);

#endif
