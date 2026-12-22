#ifndef OS_LINUX_RENAME_NOREPLACE_SMOKE_H
#define OS_LINUX_RENAME_NOREPLACE_SMOKE_H

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int linux_nonblock_file_flags(int directory) {
    int fd = openat(directory, "source", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return 0;
    int copy = dup(fd);
    if (copy < 0) { close(fd); return 0; }
    int flags = fcntl(fd, F_GETFL);
    int ok = flags >= 0 && (flags & O_NONBLOCK) &&
        fcntl(copy, F_SETFL, flags & ~O_NONBLOCK) == 0 &&
        !(fcntl(fd, F_GETFL) & O_NONBLOCK) &&
        fcntl(fd, F_SETFL, flags) == 0 && (fcntl(fd, F_GETFL) & O_NONBLOCK);
    if (!(fcntl(copy, F_GETFL) & O_NONBLOCK)) ok = 0;
    if (close(copy) != 0) ok = 0;
    if (close(fd) != 0) ok = 0;
    copy = dup(directory);
    if (copy < 0) return 0;
    flags = fcntl(directory, F_GETFL);
    if (flags < 0 || fcntl(copy, F_SETFL, flags | O_NONBLOCK) != 0 ||
        !(fcntl(directory, F_GETFL) & O_NONBLOCK) ||
        fcntl(directory, F_SETFL, flags) != 0) ok = 0;
    if (close(copy) != 0) ok = 0;
    return ok;
}

/* Use a private directory and remove only entries created by this test. */
static int linux_rename_noreplace_smoke(void) {
    char path[96];
    int n = snprintf(path, sizeof(path), "/ext/os-noreplace-%ld", (long)getpid());
    if (n <= 0 || (size_t)n >= sizeof(path) || mkdir(path, 0700) != 0) {
        fprintf(stderr, "renameat2 smoke: mkdir failed errno=%d\n", errno);
        return 0;
    }
    int dir = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    int source = 0, target = 0, ok = 0, stage = 1;
    if (dir < 0) goto cleanup;
    stage = 2;
    int fd = openat(dir, "source", O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) goto cleanup;
    source = 1;
    int written = write(fd, "source", 6) == 6;
    if (close(fd) != 0 || !written) goto cleanup;
    stage = 10;
    if (!linux_nonblock_file_flags(dir)) goto cleanup;
    stage = 3;
    fd = openat(dir, "target", O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) goto cleanup;
    target = 1;
    written = write(fd, "target", 6) == 6;
    if (close(fd) != 0 || !written) goto cleanup;
    stage = 4;
    errno = 0;
    if (renameat2(dir, "source", dir, "target", 1U) != -1 ||
        errno != EEXIST) goto cleanup;
    stage = 5;
    fd = openat(dir, "target", O_RDONLY);
    if (fd < 0) goto cleanup;
    char data[6];
    int unchanged = read(fd, data, sizeof(data)) == 6 &&
                    memcmp(data, "target", 6) == 0;
    if (close(fd) != 0 || !unchanged) goto cleanup;
    stage = 6;
    errno = 0;
    if (renameat2(dir, "source", dir, "target", 2U) != -1 ||
        errno != EINVAL) goto cleanup;
    stage = 7;
    if (unlinkat(dir, "target", 0) != 0) goto cleanup;
    target = 0;
    stage = 8;
    if (renameat2(dir, "source", dir, "target", 1U) != 0) goto cleanup;
    source = 0;
    target = 1;
    stage = 9;
    fd = openat(dir, "target", O_RDONLY);
    if (fd < 0) goto cleanup;
    int moved = read(fd, data, sizeof(data)) == 6 &&
                memcmp(data, "source", 6) == 0;
    if (close(fd) != 0 || !moved) goto cleanup;
    ok = 1;
cleanup:
    if (!ok)
        fprintf(stderr, "renameat2 smoke: stage=%d errno=%d\n", stage, errno);
    if (dir >= 0) {
        if (source && unlinkat(dir, "source", 0) != 0) ok = 0;
        if (target && unlinkat(dir, "target", 0) != 0) ok = 0;
        if (close(dir) != 0) ok = 0;
    }
    if (rmdir(path) != 0) ok = 0;
    return ok;
}

#endif
