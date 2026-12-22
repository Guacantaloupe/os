#ifndef OS_LINUX_FAT_INODE_SMOKE_H
#define OS_LINUX_FAT_INODE_SMOKE_H

#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

static int linux_fat_inode_smoke(void) {
    char first[64], second[64];
    int a = -1, b = -1, c = -1, created_a = 0, created_b = 0, ok = 0;
    if (snprintf(first, sizeof(first), "/os-fat-a-%ld", (long)getpid()) <= 0 ||
        snprintf(second, sizeof(second), "/os-fat-b-%ld", (long)getpid()) <= 0)
        return 0;
    a = open(first, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (a < 0) goto done;
    created_a = 1;
    if (close(a) != 0) { a = -1; goto done; }
    a = -1;
    b = open(second, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (b < 0) goto done;
    created_b = 1;
    if (close(b) != 0) { b = -1; goto done; }
    b = -1;
    a = open(first, O_RDONLY);
    b = open(first, O_RDONLY);
    c = open(second, O_RDONLY);
    struct stat sa, sb, sc;
    if (a < 0 || b < 0 || c < 0 || fstat(a, &sa) || fstat(b, &sb) ||
        fstat(c, &sc)) goto done;
    ok = sa.st_ino != 0 && sa.st_ino == sb.st_ino && sa.st_ino != sc.st_ino;
done:
    if (a >= 0) close(a);
    if (b >= 0) close(b);
    if (c >= 0) close(c);
    if (created_a && unlink(first) != 0) ok = 0;
    if (created_b && unlink(second) != 0) ok = 0;
    return ok;
}

#endif
