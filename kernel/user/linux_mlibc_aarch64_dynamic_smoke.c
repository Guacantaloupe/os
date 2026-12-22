#define _GNU_SOURCE
#include <unistd.h>
#include <pthread.h>
#include <stdint.h>
#include "linux_signalfd_smoke.h"
#include "linux_mmap_limit_smoke.h"
#include "linux_epoll_poll_smoke.h"
#include "linux_stack_limit_smoke.h"
#include "linux_nofollow_smoke.h"
#include "linux_rename_noreplace_smoke.h"
#include "linux_file_lock_smoke.h"
#include "linux_fat_inode_smoke.h"
#include "linux_munmap_range_smoke.h"
#include "linux_mmap_table_smoke.h"
#include "linux_fd_capacity_smoke.h"
#include "linux_scm_rights_smoke.h"
#include "linux_timerfd_realtime_smoke.h"

static _Thread_local unsigned int tls_probe = 0xA64D1A6U;

static void *pthread_worker(void *argument) {
    static const char worker_entered[] = "AArch64 pthread child entered\n";
    (void)write(STDOUT_FILENO, worker_entered, sizeof(worker_entered) - 1);
    if (tls_probe != 0xA64D1A6U) return (void *)(uintptr_t)1;
    tls_probe = 0xA64BEEFU;
    return argument;
}

int main(void) {
    int noreplace_ok = linux_rename_noreplace_smoke();
    static const char noreplace_pass[] = "AArch64 mlibc renameat2 no-replace PASS\n";
    static const char noreplace_fail[] = "AArch64 mlibc renameat2 no-replace FAIL\n";
    (void)write(STDOUT_FILENO, noreplace_ok ? noreplace_pass : noreplace_fail,
                noreplace_ok ? sizeof(noreplace_pass) - 1 : sizeof(noreplace_fail) - 1);
    if (!noreplace_ok) return 1;

    if (!linux_scm_rights_smoke()) {
        static const char failed[] = "AArch64 mlibc SCM_RIGHTS batches FAIL\n";
        (void)write(STDOUT_FILENO, failed, sizeof(failed) - 1);
        return 1;
    }
    static const char scm_passed[] = "AArch64 mlibc SCM_RIGHTS batches PASS\n";
    (void)write(STDOUT_FILENO, scm_passed, sizeof(scm_passed) - 1);
    if (!linux_fd_capacity_smoke()) {
        static const char failed[] = "AArch64 mlibc file descriptor capacity FAIL\n";
        (void)write(STDOUT_FILENO, failed, sizeof(failed) - 1);
        return 1;
    }
    static const char fd_passed[] = "AArch64 mlibc file descriptor capacity PASS\n";
    (void)write(STDOUT_FILENO, fd_passed, sizeof(fd_passed) - 1);
    static const char timer_passed[] = "AArch64 mlibc realtime timerfd PASS\n";
    static const char timer_failed[] = "AArch64 mlibc realtime timerfd FAIL\n";
    int timer_ok = linux_timerfd_realtime_smoke();
    (void)write(STDOUT_FILENO, timer_ok ? timer_passed : timer_failed,
                timer_ok ? sizeof(timer_passed) - 1 : sizeof(timer_failed) - 1);
    if (!timer_ok) return 1;
    if (!linux_mmap_table_smoke()) {
        static const char failed[] = "AArch64 mlibc mmap table growth FAIL\n";
        (void)write(STDOUT_FILENO, failed, sizeof(failed) - 1);
        return 1;
    }
    static const char growth_passed[] = "AArch64 mlibc mmap table growth PASS\n";
    (void)write(STDOUT_FILENO, growth_passed, sizeof(growth_passed) - 1);
    if (!linux_fat_inode_smoke()) {
        static const char failed[] = "AArch64 mlibc FAT file identities FAIL\n";
        (void)write(STDOUT_FILENO, failed, sizeof(failed) - 1);
        return 1;
    }
    static const char fat_passed[] = "AArch64 mlibc FAT file identities PASS\n";
    (void)write(STDOUT_FILENO, fat_passed, sizeof(fat_passed) - 1);
    if (!linux_munmap_range_smoke()) {
        static const char failed[] = "AArch64 mlibc munmap multiple VMAs and holes FAIL\n";
        (void)write(STDOUT_FILENO, failed, sizeof(failed) - 1);
        return 1;
    }
    static const char unmap_passed[] = "AArch64 mlibc munmap multiple VMAs and holes PASS\n";
    (void)write(STDOUT_FILENO, unmap_passed, sizeof(unmap_passed) - 1);
    int record_locks = linux_file_lock_smoke();
    static const char locks_passed[] = "AArch64 mlibc POSIX record locks PASS\n";
    static const char locks_skipped[] = "AArch64 mlibc POSIX record locks SKIP\n";
    static const char locks_failed[] = "AArch64 mlibc POSIX record locks FAIL\n";
    if (record_locks > 0) (void)write(STDOUT_FILENO, locks_passed, sizeof(locks_passed) - 1);
    else if (record_locks < 0) (void)write(STDOUT_FILENO, locks_skipped, sizeof(locks_skipped) - 1);
    else {
        (void)write(STDOUT_FILENO, locks_failed, sizeof(locks_failed) - 1);
        return 1;
    }
    int nofollow_ok = linux_nofollow_smoke();
    static const char nofollow_passed[] = "AArch64 mlibc O_NOFOLLOW symlink PASS\n";
    static const char nofollow_skipped[] = "AArch64 mlibc O_NOFOLLOW symlink SKIP\n";
    static const char nofollow_failed[] = "AArch64 mlibc O_NOFOLLOW symlink FAIL\n";
    if (nofollow_ok > 0) (void)write(STDOUT_FILENO, nofollow_passed, sizeof(nofollow_passed) - 1);
    else if (nofollow_ok < 0) (void)write(STDOUT_FILENO, nofollow_skipped, sizeof(nofollow_skipped) - 1);
    else {
        (void)write(STDOUT_FILENO, nofollow_failed, sizeof(nofollow_failed) - 1);
        return 1;
    }
    static const char stack_passed[] = "AArch64 mlibc initial stack limit PASS\n";
    static const char stack_failed[] = "AArch64 mlibc initial stack limit FAIL\n";
    int stack_ok = linux_stack_limit_smoke();
    (void)write(STDOUT_FILENO, stack_ok ? stack_passed : stack_failed,
                stack_ok ? sizeof(stack_passed) - 1 : sizeof(stack_failed) - 1);
    if (!stack_ok) return 1;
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
    int epoll_ok = linux_epoll_poll_smoke();
    static const char epoll_passed[] = "AArch64 mlibc epoll descriptor poll and select PASS\n";
    static const char epoll_failed[] = "AArch64 mlibc epoll descriptor poll and select FAIL\n";
    (void)write(STDOUT_FILENO, epoll_ok ? epoll_passed : epoll_failed,
                epoll_ok ? sizeof(epoll_passed) - 1 : sizeof(epoll_failed) - 1);
    if (!epoll_ok) return 1;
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
