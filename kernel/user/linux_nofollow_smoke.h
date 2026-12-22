#ifndef OS_LINUX_NOFOLLOW_SMOKE_H
#define OS_LINUX_NOFOLLOW_SMOKE_H

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

/* A fixture is optional for general boot images. The focused QEMU test
 * requires the PASS marker, which also exercises the actual symlink inode. */
static int linux_nofollow_smoke(void) {
    const char *link = "/ext/NOFOLLOW-LINK";
    struct stat info;
    if (lstat(link, &info) != 0) return errno == ENOENT ? -1 : 0;
    if (!S_ISLNK(info.st_mode)) return 0;
    int fd = open("/ext/README.TXT", O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return 0;
    if (close(fd) != 0) return 0;
    errno = 0;
    fd = open(link, O_RDONLY | O_NOFOLLOW);
    if (fd >= 0) { close(fd); return 0; }
    if (errno != ELOOP) return 0;
    errno = 0;
    fd = open(link, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd >= 0) { close(fd); return 0; }
    return errno == EEXIST;
}

#endif
