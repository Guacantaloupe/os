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
    /* The interval table is full. A matching private mapping adjacent to
     * the last interval needs no additional record. */
    if (count && count < COUNT) {
        int prot = PROT_READ | (((count - 1U) & 1U) ? PROT_WRITE : 0);
        void *extra = mmap(0, PAGE, prot, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (extra == MAP_FAILED) {
            ok = 0;
        } else {
            if (extra != (char *)mappings[count - 1U] + PAGE) ok = 0;
            if (munmap(extra, PAGE) != 0) ok = 0;
        }
    }
    /* Replacing an entire tracked interval also reuses its existing slot. */
    if (count > 1U && count < COUNT) {
        volatile unsigned char *old = mappings[1];
        *old = 0x5a;
        void *replacement = mmap(mappings[1], PAGE, PROT_READ | PROT_WRITE,
                                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        if (replacement != mappings[1]) {
            if (replacement != MAP_FAILED) (void)munmap(replacement, PAGE);
            ok = 0;
        } else {
            if (*old != 0) ok = 0;
            *old = 0xa5;
        }
    }
    for (unsigned int i = 0; i < count; ++i)
        if (munmap(mappings[i], PAGE) != 0) ok = 0;
    void *retry = mmap(0, PAGE, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (retry == MAP_FAILED || munmap(retry, PAGE) != 0) ok = 0;
    return ok;
}

#endif
