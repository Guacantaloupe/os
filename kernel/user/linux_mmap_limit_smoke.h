#ifndef LINUX_MMAP_LIMIT_SMOKE_H
#define LINUX_MMAP_LIMIT_SMOKE_H

#include <errno.h>
#include <sys/mman.h>

/* Alternate protections so adjacent anonymous mappings cannot coalesce. */
static int linux_mmap_limit_smoke(void) {
    enum { COUNT = 1152, PAGE = 4096 };
    static void *mappings[COUNT];
    unsigned int count = 0;
    int ok = 1;
    for (; count < COUNT; ++count) {
        int prot = PROT_READ | ((count & 1U) ? PROT_WRITE : 0);
        void *p = mmap(0, PAGE, prot, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) {
            ok = count >= 512U && errno == ENOMEM;
            break;
        }
        mappings[count] = p;
    }
    for (unsigned int i = 0; i < count; ++i)
        if (munmap(mappings[i], PAGE) != 0) ok = 0;
    void *retry = mmap(0, PAGE, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (retry == MAP_FAILED || munmap(retry, PAGE) != 0) ok = 0;
    return ok;
}

#endif
