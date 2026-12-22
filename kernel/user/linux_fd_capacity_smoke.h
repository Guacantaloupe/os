#ifndef OS_LINUX_FD_CAPACITY_SMOKE_H
#define OS_LINUX_FD_CAPACITY_SMOKE_H

#include <stdint.h>
#include <sys/eventfd.h>
#include <sys/resource.h>
#include <sys/select.h>
#include <unistd.h>

static int linux_fd_capacity_smoke(void) {
    enum { count = 300 };
    static int descriptors[count];
    struct rlimit limit;
    if (getrlimit(RLIMIT_NOFILE, &limit) != 0 || limit.rlim_cur <= count)
        return 0;
    int opened = 0, ok = 0;
    for (; opened < count; ++opened) {
        descriptors[opened] = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        if (descriptors[opened] < 0) break;
    }
    if (opened == count && descriptors[count - 1] < FD_SETSIZE) {
        int fd = descriptors[count - 1];
        uint64_t one = 1, value = 0;
        fd_set read_set;
        FD_ZERO(&read_set);
        FD_SET(fd, &read_set);
        struct timeval timeout = {0, 0};
        if (fd > 255 && write(fd, &one, sizeof(one)) == sizeof(one) &&
            select(fd + 1, &read_set, 0, 0, &timeout) == 1 &&
            FD_ISSET(fd, &read_set) && read(fd, &value, sizeof(value)) == sizeof(value) &&
            value == 1)
            ok = 1;
    }
    while (opened) if (close(descriptors[--opened]) != 0) ok = 0;
    return ok;
}

#endif
