#ifndef OS_LINUX_TIMERFD_REALTIME_SMOKE_H
#define OS_LINUX_TIMERFD_REALTIME_SMOKE_H

#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>

/* Exercise the realtime absolute and cancel-on-set flags used by desktop. */
static int linux_timerfd_realtime_smoke(void) {
    int fd = timerfd_create(CLOCK_REALTIME, TFD_CLOEXEC | TFD_NONBLOCK);
    if (fd < 0) return 0;
    struct timespec now;
    struct itimerspec spec = {0}, old = {0};
    struct pollfd descriptor = { .fd = fd, .events = POLLIN };
    uint64_t count = 0;
    int ok = 0;
    if (clock_gettime(CLOCK_REALTIME, &now) != 0) goto done;
    spec.it_value = now;
    spec.it_value.tv_sec += 5;
    if (timerfd_settime(fd, TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET,
                        &spec, 0) != 0 ||
        timerfd_gettime(fd, &old) != 0 ||
        (old.it_value.tv_sec == 0 && old.it_value.tv_nsec == 0) ||
        poll(&descriptor, 1, 0) != 0 ||
        read(fd, &count, sizeof(count)) != -1 || errno != EAGAIN)
        goto done;
    spec.it_value = now;
    spec.it_value.tv_nsec += 200000000L;
    if (spec.it_value.tv_nsec >= 1000000000L) {
        ++spec.it_value.tv_sec;
        spec.it_value.tv_nsec -= 1000000000L;
    }
    if (timerfd_settime(fd, TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET,
                        &spec, 0) != 0 ||
        poll(&descriptor, 1, 3000) != 1 ||
        read(fd, &count, sizeof(count)) != sizeof(count) || count != 1)
        goto done;
    spec.it_value.tv_sec = 1;
    spec.it_value.tv_nsec = 0;
    if (timerfd_settime(fd, TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET,
                        &spec, &old) != 0 ||
        poll(&descriptor, 1, 2000) != 1 || !(descriptor.revents & POLLIN) ||
        read(fd, &count, sizeof(count)) != sizeof(count) || count != 1)
        goto done;
    spec.it_interval.tv_sec = 1;
    if (timerfd_settime(fd, TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET,
                        &spec, 0) != 0 ||
        poll(&descriptor, 1, 2000) != 1 ||
        read(fd, &count, sizeof(count)) != sizeof(count) || !count)
        goto done;
    spec = (struct itimerspec){0};
    if (timerfd_settime(fd, TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET,
                        &spec, 0) != 0 ||
        timerfd_gettime(fd, &old) != 0 || old.it_value.tv_sec ||
        old.it_value.tv_nsec || poll(&descriptor, 1, 0) != 0)
        goto done;
    ok = 1;
done:
    (void)close(fd);
    return ok;
}

#endif
