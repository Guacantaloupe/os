#ifndef OS_LINUX_FILE_LOCK_SMOKE_H
#define OS_LINUX_FILE_LOCK_SMOKE_H

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* Returns -1 when no writable /ext volume is mounted. */
static int linux_file_lock_smoke(void) {
    char path[96];
    int length = snprintf(path, sizeof(path), "/ext/.record-lock-smoke-%ld", (long)getpid());
    if (length <= 0 || (size_t)length >= sizeof(path)) return 0;
    int fd = open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd < 0) return errno == ENOENT || errno == EACCES ? -1 : 0;
    int reader = -1, ok = 0;
    struct flock lock;
    memset(&lock, 0, sizeof(lock));
    lock.l_type = F_WRLCK;
    lock.l_whence = SEEK_SET;
    lock.l_start = 10;
    lock.l_len = 80;
    if (fcntl(fd, F_SETLK, &lock) != 0) goto done;
    lock.l_type = F_RDLCK;
    if (fcntl(fd, F_GETLK, &lock) != 0 || lock.l_type != F_UNLCK) goto done;
    lock.l_type = F_UNLCK;
    lock.l_start = 20;
    lock.l_len = 10;
    if (fcntl(fd, F_SETLK, &lock) != 0) goto done;
    lock.l_type = F_RDLCK;
    lock.l_start = 50;
    lock.l_len = -10;
    if (fcntl(fd, F_SETLKW, &lock) != 0) goto done;
    reader = open(path, O_RDONLY);
    if (reader < 0) goto done;
    lock.l_type = F_WRLCK;
    lock.l_start = 0;
    lock.l_len = 0;
    errno = 0;
    if (fcntl(reader, F_SETLK, &lock) != -1 || errno != EBADF) goto done;
    lock.l_type = F_UNLCK;
    if (fcntl(fd, F_SETLK, &lock) != 0) goto done;
    ok = 1;
done:
    if (reader >= 0) close(reader);
    if (close(fd) != 0) ok = 0;
    if (unlink(path) != 0) ok = 0;
    return ok;
}

#endif
