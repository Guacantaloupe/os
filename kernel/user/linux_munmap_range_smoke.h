#ifndef OS_LINUX_MUNMAP_RANGE_SMOKE_H
#define OS_LINUX_MUNMAP_RANGE_SMOKE_H

#include <errno.h>
#include <stdint.h>
#include <sys/mman.h>
#include <unistd.h>

static int linux_munmap_range_smoke(void) {
    const size_t page = 4096;
    unsigned char *base = mmap(NULL, 7 * page, PROT_READ | PROT_WRITE,
                               MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (base == MAP_FAILED) return 0;
    int ok = 0;
    base[0] = 0x12;
    base[6 * page] = 0x67;
    if (mprotect(base + 2 * page, 2 * page, PROT_READ) != 0) goto done;
    if (munmap(base + page, 4 * page) != 0) goto done;
    /* An already-unmapped hole is valid in a munmap range. */
    if (munmap(base + page, 4 * page) != 0) goto done;
    if (base[0] != 0x12 || base[6 * page] != 0x67) goto done;
    void *replacement = mmap(base + 2 * page, page, PROT_READ | PROT_WRITE,
                             MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (replacement != base + 2 * page) goto done;
    *(volatile unsigned char *)replacement = 0x34;
    errno = 0;
    if (munmap(base + 1, page) != -1 || errno != EINVAL) goto done;
    ok = 1;
done:
    if (munmap(base, 7 * page) != 0) ok = 0;
    return ok;
}

#endif
