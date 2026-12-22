#ifndef OS_LINUX_FUTEX_BITSET_SMOKE_H
#define OS_LINUX_FUTEX_BITSET_SMOKE_H

#include <errno.h>
#include <linux/futex.h>
#include <pthread.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    int *word;
    unsigned int mask;
    int ready;
    int done;
    long result;
    int error;
} linux_futex_bitset_waiter_t;

static void *linux_futex_bitset_waiter(void *argument) {
    linux_futex_bitset_waiter_t *waiter = argument;
    struct timespec deadline;
    if (clock_gettime(CLOCK_MONOTONIC, &deadline) != 0) {
        waiter->result = -1;
        waiter->error = errno;
    } else {
        deadline.tv_sec += 10;
        __atomic_store_n(&waiter->ready, 1, __ATOMIC_RELEASE);
        errno = 0;
        waiter->result = syscall(SYS_futex, waiter->word,
            FUTEX_WAIT_BITSET | FUTEX_PRIVATE_FLAG, 0, &deadline, NULL,
            waiter->mask);
        waiter->error = errno;
    }
    __atomic_store_n(&waiter->done, 1, __ATOMIC_RELEASE);
    return NULL;
}

/* The ready flag precedes the syscall, so retry until the waiter is queued. */
static int linux_futex_bitset_wake(int *word, unsigned int mask,
                                  linux_futex_bitset_waiter_t *waiter) {
    const struct timespec pause = {0, 1000000};
    for (unsigned int i = 0; i < 5000; ++i) {
        long result = syscall(SYS_futex, word,
            FUTEX_WAKE_BITSET | FUTEX_PRIVATE_FLAG, 1, NULL, NULL, mask);
        if (result == 1) return 1;
        if (result != 0 || __atomic_load_n(&waiter->done, __ATOMIC_ACQUIRE))
            return 0;
        nanosleep(&pause, NULL);
    }
    return 0;
}

static int linux_futex_bitset_smoke(void) {
    int word = 0;
    pthread_t threads[2];
    linux_futex_bitset_waiter_t waiters[2] = {
        {.word = &word, .mask = 1}, {.word = &word, .mask = 2},
    };
    struct timespec past = {0, 0};
    errno = 0;
    if (syscall(SYS_futex, &word, FUTEX_WAKE_BITSET | FUTEX_PRIVATE_FLAG,
                1, NULL, NULL, 0) != -1 || errno != EINVAL) return 0;
    errno = 0;
    if (syscall(SYS_futex, &word, FUTEX_WAIT_BITSET | FUTEX_PRIVATE_FLAG,
                1, NULL, NULL, 1) != -1 || errno != EAGAIN) return 0;
    errno = 0;
    if (syscall(SYS_futex, &word, FUTEX_WAIT_BITSET | FUTEX_PRIVATE_FLAG,
                0, &past, NULL, 1) != -1 || errno != ETIMEDOUT) return 0;
    int created = 0;
    for (; created < 2; ++created)
        if (pthread_create(&threads[created], NULL,
                           linux_futex_bitset_waiter, &waiters[created]) != 0)
            break;
    int ok = created == 2;
    if (ok) {
        const struct timespec pause = {0, 1000000};
        unsigned int attempts = 0;
        while ((!__atomic_load_n(&waiters[0].ready, __ATOMIC_ACQUIRE) ||
                !__atomic_load_n(&waiters[1].ready, __ATOMIC_ACQUIRE)) &&
               attempts++ < 1000)
            nanosleep(&pause, NULL);
        if (!__atomic_load_n(&waiters[0].ready, __ATOMIC_ACQUIRE) ||
            !__atomic_load_n(&waiters[1].ready, __ATOMIC_ACQUIRE)) ok = 0;
        /* Let both ready threads enter the kernel before testing masks. */
        if (ok) nanosleep(&pause, NULL);
    }
    if (ok) {
        long unrelated = syscall(SYS_futex, &word,
            FUTEX_WAKE_BITSET | FUTEX_PRIVATE_FLAG, 2, NULL, NULL, 4);
        ok = unrelated == 0 && linux_futex_bitset_wake(&word, 1, &waiters[0]);
        if (__atomic_load_n(&waiters[1].done, __ATOMIC_ACQUIRE)) ok = 0;
        if (ok) ok = linux_futex_bitset_wake(&word, 2, &waiters[1]);
    }
    if (!ok) {
        /* A failed test must also release any waiter already enqueued. */
        (void)syscall(SYS_futex, &word, FUTEX_WAKE | FUTEX_PRIVATE_FLAG,
                      2, NULL, NULL, 0);
    }
    for (int i = 0; i < created; ++i) {
        if (pthread_join(threads[i], NULL) != 0 || waiters[i].result != 0 ||
            waiters[i].error != 0) ok = 0;
    }
    return ok;
}

#endif
