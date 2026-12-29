#ifndef KERNEL_SYSCALL_LINUX_FD_H
#define KERNEL_SYSCALL_LINUX_FD_H

struct thread;
struct vfs_file;

/* Install a newly-owned VFS file into a Linux fd table. Consumes the file
 * reference on both success and failure. open_flags is the Linux access mode
 * (O_RDONLY/O_WRONLY/O_RDWR); cloexec is the CLOEXEC bit. */
int linux_install_vfs_file(struct thread *thread, struct vfs_file *file,
                           int open_flags, int cloexec);
/* Remove and close an fd previously installed by linux_install_vfs_file. */
int linux_uninstall_vfs_file(struct thread *thread, int fd);

#endif
