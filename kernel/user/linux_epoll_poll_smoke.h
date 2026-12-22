#ifndef OS_LINUX_EPOLL_POLL_SMOKE_H
#define OS_LINUX_EPOLL_POLL_SMOKE_H

#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

static void *linux_epoll_poll_writer(void *argument) {
    const struct timespec delay = {0, 30000000};
    uint64_t value = 1;
    nanosleep(&delay, NULL);
    return (void *)(uintptr_t)(write(*(int *)argument, &value, sizeof(value))
                               == sizeof(value));
}

/* Exercise polling an epoll descriptor used by a desktop event loop. */
static int linux_epoll_poll_local_socket_smoke(void) {
    int listener = -1, client = -1, accepted = -1, epoll = -1;
    int passed = 0;
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    const char path[] = "/epoll-poll-smoke";
    memcpy(address.sun_path, path, sizeof(path));
    socklen_t length = (socklen_t)(__builtin_offsetof(struct sockaddr_un, sun_path) +
                                  sizeof(path));
    listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    client = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    epoll = epoll_create1(EPOLL_CLOEXEC);
    if (listener < 0 || client < 0 || epoll < 0 ||
        bind(listener, (struct sockaddr *)&address, length) ||
        listen(listener, 1)) goto done;
    struct epoll_event watch = {.events = EPOLLIN, .data.u64 = 1}, result;
    struct pollfd descriptor = {.fd = epoll, .events = POLLIN};
    if (epoll_ctl(epoll, EPOLL_CTL_ADD, listener, &watch) ||
        poll(&descriptor, 1, 0) != 0 ||
        connect(client, (struct sockaddr *)&address, length) ||
        poll(&descriptor, 1, 1000) != 1 || descriptor.revents != POLLIN ||
        epoll_wait(epoll, &result, 1, 0) != 1 || result.data.u64 != 1)
        goto done;
    accepted = accept(listener, NULL, NULL);
    watch.data.u64 = 2;
    if (accepted < 0 || poll(&descriptor, 1, 0) != 0 ||
        epoll_ctl(epoll, EPOLL_CTL_ADD, accepted, &watch) ||
        write(client, "x", 1) != 1 || poll(&descriptor, 1, 1000) != 1 ||
        epoll_wait(epoll, &result, 1, 0) != 1 || result.data.u64 != 2)
        goto done;
    char byte = 0;
    if (read(accepted, &byte, 1) != 1 || byte != 'x' ||
        poll(&descriptor, 1, 0) != 0) goto done;
    passed = 1;
done:
    if (accepted >= 0) close(accepted);
    if (client >= 0) close(client);
    if (listener >= 0) close(listener);
    if (epoll >= 0) close(epoll);
    return passed;
}

static int linux_epoll_poll_smoke(void) {
    int event = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    int epoll = epoll_create1(EPOLL_CLOEXEC);
    int passed = 0;
    if (event < 0 || epoll < 0) goto done;
    struct epoll_event watch = {.events = EPOLLIN | EPOLLONESHOT, .data.u64 = 42};
    struct epoll_event result;
    struct pollfd descriptor = {.fd = epoll, .events = POLLIN | POLLOUT};
    if (epoll_ctl(epoll, EPOLL_CTL_ADD, event, &watch) != 0 ||
        poll(&descriptor, 1, 0) != 0) goto done;
    pthread_t writer;
    void *written = NULL;
    if (pthread_create(&writer, NULL, linux_epoll_poll_writer, &event) != 0)
        goto done;
    int ready = poll(&descriptor, 1, 1000);
    int joined = pthread_join(writer, &written);
    if (ready != 1 || descriptor.revents != POLLIN || joined || !written)
        goto done;
    /* Repeated poll and select must not consume the one-shot event. */
    descriptor.revents = 0;
    fd_set readfds;
    FD_ZERO(&readfds);
    FD_SET(epoll, &readfds);
    struct timeval timeout = {0, 0};
    if (poll(&descriptor, 1, 0) != 1 || descriptor.revents != POLLIN ||
        select(epoll + 1, &readfds, NULL, NULL, &timeout) != 1 ||
        !FD_ISSET(epoll, &readfds) || epoll_wait(epoll, &result, 1, 0) != 1 ||
        result.data.u64 != 42 || !(result.events & EPOLLIN)) goto done;
    if (poll(&descriptor, 1, 0) != 0 ||
        epoll_ctl(epoll, EPOLL_CTL_MOD, event, &watch) != 0 ||
        poll(&descriptor, 1, 0) != 1 || epoll_wait(epoll, &result, 1, 0) != 1)
        goto done;
    uint64_t value;
    if (read(event, &value, sizeof(value)) != sizeof(value) || value != 1 ||
        epoll_ctl(epoll, EPOLL_CTL_MOD, event, &watch) != 0 ||
        poll(&descriptor, 1, 0) != 0) goto done;
    passed = linux_epoll_poll_local_socket_smoke();
done:
    if (epoll >= 0) close(epoll);
    if (event >= 0) close(event);
    return passed;
}

#endif
