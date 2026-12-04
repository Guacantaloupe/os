#ifndef OS_LINUX_SIGNALFD_SMOKE_H
#define OS_LINUX_SIGNALFD_SMOKE_H

#include <poll.h>
#include <stdint.h>
#include <unistd.h>

#if defined(__x86_64__)
#define OS_LINUX_RT_SIGPROCMASK_NR 14
#define OS_LINUX_SIGNALFD4_NR 289
#define OS_LINUX_KILL_NR 62
#elif defined(__aarch64__)
#define OS_LINUX_RT_SIGPROCMASK_NR 135
#define OS_LINUX_SIGNALFD4_NR 74
#define OS_LINUX_KILL_NR 129
#else
#error Unsupported signal smoke architecture
#endif

static int linux_signalfd_blocked_signal_smoke(void) {
    const uint64_t sigusr1 = 1ULL << (10U - 1U);
    const uint32_t nonblock_cloexec = 04000U | 02000000U;
    struct {
        uint32_t signo;
        uint8_t reserved[124];
    } info = {0};
    struct pollfd descriptor = {0};
    uint64_t previous_mask = 0;
    int fd = -1;
    int result = 1;

    if (syscall(OS_LINUX_RT_SIGPROCMASK_NR, 0, &sigusr1,
                &previous_mask, sizeof(sigusr1)) != 0)
        return 1;
    fd = (int)syscall(OS_LINUX_SIGNALFD4_NR, -1, &sigusr1,
                      sizeof(sigusr1), nonblock_cloexec);
    if (fd < 0) goto restore_mask;
    if (syscall(OS_LINUX_KILL_NR, getpid(), 10) != 0) goto close_fd;

    descriptor.fd = fd;
    descriptor.events = POLLIN;
    if (poll(&descriptor, 1, 1000) != 1 ||
        !(descriptor.revents & POLLIN)) goto close_fd;
    if (read(fd, &info, sizeof(info)) != (long)sizeof(info) ||
        info.signo != 10) goto close_fd;
    result = 0;

close_fd:
    close(fd);
restore_mask:
    if (syscall(OS_LINUX_RT_SIGPROCMASK_NR, 2, &previous_mask, 0,
                sizeof(previous_mask)) != 0)
        result = 1;
    return result;
}

#endif
