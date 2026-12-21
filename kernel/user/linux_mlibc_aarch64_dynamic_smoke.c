#define _GNU_SOURCE
#include <unistd.h>
#include <pthread.h>
#include <stdint.h>
#include "linux_signalfd_smoke.h"
#include "linux_mmap_limit_smoke.h"

static _Thread_local unsigned int tls_probe = 0xA64D1A6U;

static void *pthread_worker(void *argument) {
    static const char worker_entered[] = "AArch64 pthread child entered\n";
    (void)write(STDOUT_FILENO, worker_entered, sizeof(worker_entered) - 1);
    if (tls_probe != 0xA64D1A6U) return (void *)(uintptr_t)1;
    tls_probe = 0xA64BEEFU;
    return argument;
}

int main(void) {
    static const char entered[] = "AArch64 dynamic mlibc main entered\n";
    static const char signalfd_passed[] = "AArch64 mlibc signalfd blocked SIGUSR1 poll/read PASS\n";
    static const char signalfd_failed[] = "AArch64 mlibc signalfd blocked SIGUSR1 poll/read FAIL\n";
    static const char passed[] = "AArch64 mlibc pthread + per-thread TLS PASS\n";
    static const char failed[] = "AArch64 mlibc pthread + per-thread TLS FAIL\n";
    if (write(STDOUT_FILENO, entered, sizeof(entered) - 1) < 0) return 1;
    int mmap_ok = linux_mmap_limit_smoke();
    static const char mmap_passed[] = "AArch64 mlibc mmap capacity and recovery PASS\n";
    static const char mmap_failed[] = "AArch64 mlibc mmap capacity and recovery FAIL\n";
    if (write(STDOUT_FILENO, mmap_ok ? mmap_passed : mmap_failed,
              mmap_ok ? sizeof(mmap_passed) - 1 : sizeof(mmap_failed) - 1) < 0 ||
        !mmap_ok) return 1;
    int signal_ok = linux_signalfd_blocked_signal_smoke() == 0;
    const char *signal_message = signal_ok ? signalfd_passed : signalfd_failed;
    size_t signal_length = signal_ok ? sizeof(signalfd_passed) - 1
                                     : sizeof(signalfd_failed) - 1;
    if (write(STDOUT_FILENO, signal_message, signal_length) !=
        (ssize_t)signal_length) return 1;
    pthread_t worker;
    void *result = 0;
    void *expected_result = (void *)(uintptr_t)0xA64BEEF0U;
    int create_error = pthread_create(&worker, 0, pthread_worker,
                                      expected_result);
    if (create_error) {
        static const char create_failed[] = "AArch64 pthread_create FAIL\n";
        (void)write(STDOUT_FILENO, create_failed, sizeof(create_failed) - 1);
        return 1;
    }
    int join_error = pthread_join(worker, &result);
    if (join_error) {
        static const char join_failed[] = "AArch64 pthread_join FAIL\n";
        (void)write(STDOUT_FILENO, join_failed, sizeof(join_failed) - 1);
        return 1;
    }
    if (tls_probe != 0xA64D1A6U || result != expected_result) {
        static const char tls_failed[] = "AArch64 pthread TLS check FAIL\n";
        (void)write(STDOUT_FILENO, tls_failed, sizeof(tls_failed) - 1);
        return 1;
    }
    int ok = 1;
    const char *message = ok ? passed : failed;
    size_t length = ok ? sizeof(passed) - 1 : sizeof(failed) - 1;
    return write(STDOUT_FILENO, message, length) == (ssize_t)length &&
           ok && signal_ok
        ? 0 : 1;
}
