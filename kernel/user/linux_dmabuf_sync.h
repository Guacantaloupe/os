#ifndef LINUX_DMABUF_SYNC_H
#define LINUX_DMABUF_SYNC_H

#include <errno.h>
#include <stdint.h>

#define OS_DMA_BUF_IOCTL_SYNC 0x40086200UL
#define OS_DMA_SYNC_READ 1ULL
#define OS_DMA_SYNC_END 4ULL

#ifndef OS_DMABUF_IOCTL
#include <sys/ioctl.h>
#define OS_DMABUF_IOCTL ioctl
#endif

/* DMA-BUF CPU access ioctls must be restarted after EINTR or EAGAIN. */
static inline int os_dmabuf_sync(int fd, uint64_t flags) {
    int result;
    do {
        result = OS_DMABUF_IOCTL(fd, OS_DMA_BUF_IOCTL_SYNC, &flags);
    } while (result < 0 && (errno == EINTR || errno == EAGAIN));
    return result;
}

#endif
