#ifndef OS_LINUX_STACK_LIMIT_SMOKE_H
#define OS_LINUX_STACK_LIMIT_SMOKE_H

#include <stdio.h>
#include <stdint.h>
#include <sys/resource.h>

static int linux_stack_limit_smoke(void) {
    struct rlimit limit;
    char marker;
    uintptr_t current = (uintptr_t)&marker;
    if (getrlimit(RLIMIT_STACK, &limit) || limit.rlim_cur != 512U * 1024U ||
        limit.rlim_max != limit.rlim_cur) return 0;
    FILE *maps = fopen("/proc/self/maps", "r");
    if (!maps) return 0;
    char line[256];
    int found = 0;
    while (fgets(line, sizeof(line), maps)) {
        unsigned long start, end;
        if (sscanf(line, "%lx-%lx", &start, &end) == 2 &&
            current >= start && current < end && end - start >= limit.rlim_cur) {
            found = 1;
            break;
        }
    }
    fclose(maps);
    return found;
}

#endif
