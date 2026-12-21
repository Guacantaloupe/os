#ifndef OS_LINUX_EVENTFD_POLL_SMOKE_H
#define OS_LINUX_EVENTFD_POLL_SMOKE_H

#include <poll.h>
#include <pthread.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    int fd;
    int ready;
    int result;
    short revents;
} linux_eventfd_poll_waiter_t;

static void *linux_eventfd_poll_wait(void *argument) {
    linux_eventfd_poll_waiter_t *waiter = argument;
    struct pollfd descriptor = {.fd = waiter->fd, .events = POLLIN};
    __atomic_store_n(&waiter->ready, 1, __ATOMIC_RELEASE);
    waiter->result = poll(&descriptor, 1, 500);
    waiter->revents = descriptor.revents;
    return NULL;
}

static int linux_eventfd_poll_close_smoke(void) {
    const struct timespec pause = {0, 1000000};
    const struct timespec enter_poll = {0, 30000000};
    int completed = 0;
    for (int attempt = 0; attempt < 8 && completed < 4; ++attempt) {
        int fd = (int)syscall(SYS_eventfd2, 0, 02000000);
        if (fd < 0) return 0;
        linux_eventfd_poll_waiter_t waiter = {.fd = fd};
        pthread_t thread;
        if (pthread_create(&thread, NULL, linux_eventfd_poll_wait, &waiter) != 0) {
            close(fd);
            return 0;
        }
        for (int i = 0; i < 1000 &&
             !__atomic_load_n(&waiter.ready, __ATOMIC_ACQUIRE); ++i)
            nanosleep(&pause, NULL);
        nanosleep(&enter_poll, NULL);
        int closed = close(fd);
        if (pthread_join(thread, NULL) != 0 || closed != 0) return 0;
        if (waiter.result == 0 && waiter.revents == 0) {
            ++completed;
            continue;
        }
        /* If close won the race before poll entered, retry the overlap. */
        if (waiter.result == 1 && waiter.revents == POLLNVAL) {
            continue;
        }
        return 0;
    }
    return completed == 4;
}

#endif
