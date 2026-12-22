#ifndef OS_LINUX_MMAP_TABLE_SMOKE_H
#define OS_LINUX_MMAP_TABLE_SMOKE_H

#include <stdint.h>
#include <sys/mman.h>

/* Shared anonymous mappings remain distinct and exercise table growth. */
static int linux_mmap_table_smoke(void) {
    enum { count = 1152, page = 4096 };
    uintptr_t first = 0, last = 0;
    unsigned int mapped = 0;
    int ok = 0;
    for (; mapped < count; ++mapped) {
        void *p = mmap(0, page, PROT_READ | PROT_WRITE,
                       MAP_SHARED | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) break;
        if (!mapped) first = (uintptr_t)p;
        if (mapped && (uintptr_t)p <= last) {
            (void)munmap(p, page);
            break;
        }
        last = (uintptr_t)p;
        *(volatile unsigned char *)p = (unsigned char)mapped;
    }
    if (mapped == count &&
        mprotect((void *)last, page, PROT_READ) == 0 &&
        *(volatile unsigned char *)first == 0 &&
        *(volatile unsigned char *)last == (unsigned char)(count - 1))
        ok = 1;
    if (mapped && munmap((void *)first, last - first + page) != 0) ok = 0;
    return ok;
}

#endif
