#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

/*
 * Dynamic glibc probe for Linux thread-exit / process-exit separation.
 *
 * Regression target: SYS_exit (used by glibc for a single thread ending) must
 * stop only the calling thread. The process becomes a zombie, sends SIGCHLD,
 * and exposes its wait status only when the last live thread of the thread
 * group exits. SYS_exit_group continues to terminate the whole group at once.
 *
 * The three cases below are driven from a parent process that watches its
 * forked child:
 *
 *  A. A non-leader thread exits with raw SYS_exit while the leader is alive.
 *     The parent must not see SIGCHLD or a waitable exit; the leader later
 *     ends the process with exit_group(55), which must report status 55.
 *  B. The leader itself exits with raw SYS_exit(23) while a worker lives. The
 *     parent must not see SIGCHLD; the worker is then released and exits with
 *     raw SYS_exit(47) as the last thread. That status 47 is what waitpid must
 *     report. Threads demonstrate that the group is still alive after their
 *     leader dies.
 *  C. Several threads (including the leader) all call raw SYS_exit(77)
 *     concurrently. Exactly one of them is last and must record the process
 *     exit; the parent must reap status 77 rather than a signal/fallback.
 *
 * The raw SYS_exit calls deliberately bypass glibc's exit_group path so the
 * kernel's single-thread exit syscall is exercised directly. Kernel
 * clear_child_tid (set_tid_address) is used as a deterministic "that thread
 * has left" handshake; it is cleared by the kernel during thread teardown.
 */

static volatile sig_atomic_t sigchld_count;

static void sigchld_handler(int signo, siginfo_t *info, void *context) {
    (void)signo;
    (void)info;
    (void)context;
    sigchld_count++;
}

static void marker(const char *text) {
    size_t length = strlen(text);
    ssize_t ignored = write(1, text, length);
    (void)ignored;
}

/* Force a few syscall exits so a SIGCHLD already queued by the kernel is
 * delivered to the handler before a "nothing has been signalled yet" check. */
static void settle_signals(void) {
    for (int i = 0; i < 3; ++i) (void)syscall(SYS_getpid);
}

static int fail(const char *what) {
    char line[224];
    int length = snprintf(line, sizeof(line),
        "glibc thread-exit-wait probe: FAIL at %s errno=%d sigchld=%d\n",
        what, errno, (int)sigchld_count);
    if (length > 0) {
        ssize_t ignored = write(1, line, (size_t)length);
        (void)ignored;
    }
    marker("glibc thread-exit-wait probe: FAIL\n");
    return 1;
}

static void raw_thread_exit(int code) __attribute__((noreturn));
static void raw_thread_exit(int code) {
    syscall(SYS_exit, code);
    /* SYS_exit does not return. Stay out of glibc's thread-return path if the
     * kernel unexpectedly hands back an error instead of terminating us. */
    for (;;) sched_yield();
}

static void child_fail(int fd, char code, int exit_code) __attribute__((noreturn));
static void child_fail(int fd, char code, int exit_code) {
    ssize_t ignored = write(fd, &code, 1);
    (void)ignored;
    _exit(exit_code);
}

/* Poll a kernel-cleared TID word. Returns 0 once the word is zero, -1 on a
 * bounded timeout. Yielding lets the exiting thread run and keeps this usable
 * without relying on futex/join internals. */
static int wait_word_zero(const volatile uint32_t *word) {
    const unsigned long limit = 2000000UL;
    for (unsigned long i = 0; i < limit; ++i) {
        if (__atomic_load_n(word, __ATOMIC_ACQUIRE) == 0) return 0;
        sched_yield();
    }
    return -1;
}

/* -------------------------------------------------------------------------
 * Case A: a non-leader thread exits; the process and its wait status remain
 * pending until the leader calls exit_group.
 * ---------------------------------------------------------------------- */
static volatile uint32_t test_a_worker_word;

static void *test_a_worker(void *arg) {
    (void)arg;
    uint32_t tid = (uint32_t)syscall(SYS_set_tid_address,
                                     (uint32_t *)&test_a_worker_word);
    __atomic_store_n(&test_a_worker_word, tid, __ATOMIC_RELEASE);
    raw_thread_exit(11);
}

static int test_non_leader_exit(void) {
    int ready[2], release_pipe[2];
    if (pipe(ready) != 0 || pipe(release_pipe) != 0)
        return fail("pipe-A");
    sigchld_count = 0;
    pid_t child = fork();
    if (child < 0) return fail("fork-A");
    if (child == 0) {
        close(ready[0]);
        close(release_pipe[1]);
        test_a_worker_word = UINT32_MAX;
        pthread_t worker;
        if (pthread_create(&worker, NULL, test_a_worker, NULL) != 0)
            child_fail(ready[1], 'E', 90);
        if (wait_word_zero(&test_a_worker_word) != 0)
            child_fail(ready[1], 'T', 91);
        char byte = 'A';
        if (write(ready[1], &byte, 1) != 1)
            _exit(92);
        if (read(release_pipe[0], &byte, 1) != 1)
            _exit(93);
        _exit(55); /* glibc _exit: SYS_exit_group for the whole group. */
    }
    close(ready[1]);
    close(release_pipe[0]);
    char byte = 0;
    if (read(ready[0], &byte, 1) != 1)
        return fail("ready-A");
    if (byte != 'A') return fail(byte == 'E' ? "create-A" : "handshake-A");
    /* The worker's exit (if it had wrongly marked the whole process exited)
     * queued SIGCHLD before the leader wrote 'A'; make sure any queued signal
     * is delivered before asserting that nothing was signalled. */
    settle_signals();
    if (sigchld_count != 0)
        return fail("non-leader-exit-sent-SIGCHLD");
    int status = 0;
    if (waitpid(child, &status, WNOHANG) != 0)
        return fail("non-leader-exit-ended-process");
    byte = 'R';
    if (write(release_pipe[1], &byte, 1) != 1)
        return fail("release-A");
    pid_t reaped = waitpid(child, &status, 0);
    if (reaped != child) return fail("wait-A");
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 55)
        return fail("status-A");
    if (sigchld_count != 1) return fail("sigchld-count-A");
    marker("glibc thread-exit-wait probe: non-leader exit did not signal PASS\n");
    return 0;
}

/* -------------------------------------------------------------------------
 * Case B: the leader exits first without ending the process; the last worker
 * supplies the process exit status.
 * ---------------------------------------------------------------------- */
static volatile uint32_t test_b_leader_word;
static volatile int test_b_leader_go;
static volatile int test_b_ready_fd = -1;
static volatile int test_b_release_fd = -1;

static void *test_b_worker(void *arg) {
    (void)arg;
    while (!__atomic_load_n(&test_b_leader_go, __ATOMIC_ACQUIRE))
        sched_yield();
    if (wait_word_zero(&test_b_leader_word) != 0)
        child_fail(test_b_ready_fd, 'T', 94);
    char byte = 'L';
    if (write(test_b_ready_fd, &byte, 1) != 1)
        raw_thread_exit(95);
    if (read(test_b_release_fd, &byte, 1) != 1)
        raw_thread_exit(96);
    raw_thread_exit(47);
}

static int test_leader_exit_last_thread_status(void) {
    int ready[2], release_pipe[2];
    if (pipe(ready) != 0 || pipe(release_pipe) != 0)
        return fail("pipe-B");
    test_b_ready_fd = ready[1];
    test_b_release_fd = release_pipe[0];
    sigchld_count = 0;
    pid_t child = fork();
    if (child < 0) return fail("fork-B");
    if (child == 0) {
        close(ready[0]);
        close(release_pipe[1]);
        uint32_t tid = (uint32_t)syscall(SYS_set_tid_address,
                                         (uint32_t *)&test_b_leader_word);
        __atomic_store_n(&test_b_leader_word, tid, __ATOMIC_RELEASE);
        pthread_t worker;
        if (pthread_create(&worker, NULL, test_b_worker, NULL) != 0)
            child_fail(ready[1], 'E', 90);
        __atomic_store_n(&test_b_leader_go, 1, __ATOMIC_RELEASE);
        /* The leader is not the last live thread (the worker is still here),
         * so this must not make the process waitable or signal the parent. */
        raw_thread_exit(23);
    }
    close(ready[1]);
    close(release_pipe[0]);
    char byte = 0;
    if (read(ready[0], &byte, 1) != 1)
        return fail("ready-B");
    if (byte != 'L') return fail(byte == 'E' ? "create-B" : "handshake-B");
    /* 'L' is written only after the kernel cleared the leader's TID word, so
     * the leader's thread exit is complete here. Flush any queued SIGCHLD
     * before asserting that the non-last exit signalled nothing. */
    settle_signals();
    if (sigchld_count != 0)
        return fail("leader-exit-sent-SIGCHLD");
    int status = 0;
    if (waitpid(child, &status, WNOHANG) != 0)
        return fail("leader-exit-ended-process");
    byte = 'R';
    if (write(release_pipe[1], &byte, 1) != 1)
        return fail("release-B");
    pid_t reaped = waitpid(child, &status, 0);
    if (reaped != child) return fail("wait-B");
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 47)
        return fail("status-B");
    if (sigchld_count != 1) return fail("sigchld-count-B");
    marker("glibc thread-exit-wait probe: last thread exit status PASS\n");
    return 0;
}

/* -------------------------------------------------------------------------
 * Case C: all threads exit with concurrent raw SYS_exit calls. Exactly one is
 * last; that one must record the process exit once.
 * ---------------------------------------------------------------------- */
#define CONCURRENT_EXIT_THREADS 8U
static volatile int test_c_arrived;
static volatile int test_c_go;

static void *test_c_worker(void *arg) {
    (void)arg;
    __atomic_add_fetch(&test_c_arrived, 1, __ATOMIC_SEQ_CST);
    while (!__atomic_load_n(&test_c_go, __ATOMIC_ACQUIRE))
        sched_yield();
    raw_thread_exit(77);
}

static int test_concurrent_exit(void) {
    sigchld_count = 0;
    pid_t child = fork();
    if (child < 0) return fail("fork-C");
    if (child == 0) {
        test_c_arrived = 0;
        test_c_go = 0;
        for (unsigned i = 0; i < CONCURRENT_EXIT_THREADS; ++i) {
            pthread_t worker;
            if (pthread_create(&worker, NULL, test_c_worker, NULL) != 0)
                _exit(90);
        }
        __atomic_add_fetch(&test_c_arrived, 1, __ATOMIC_SEQ_CST);
        while (__atomic_load_n(&test_c_arrived, __ATOMIC_ACQUIRE) <
               (int)(CONCURRENT_EXIT_THREADS + 1U))
            sched_yield();
        __atomic_store_n(&test_c_go, 1, __ATOMIC_RELEASE);
        raw_thread_exit(77);
    }
    int status = 0;
    pid_t reaped = waitpid(child, &status, 0);
    if (reaped != child) return fail("wait-C");
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 77)
        return fail("status-C");
    if (sigchld_count != 1) return fail("sigchld-count-C");
    marker("glibc thread-exit-wait probe: concurrent last-thread exit PASS\n");
    return 0;
}

int main(void) {
    marker("glibc thread-exit-wait probe: starting\n");
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_sigaction = sigchld_handler;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_SIGINFO | SA_RESTART;
    if (sigaction(SIGCHLD, &action, NULL) != 0)
        return fail("sigaction-SIGCHLD");

    if (test_non_leader_exit() != 0) return 1;
    if (test_leader_exit_last_thread_status() != 0) return 1;
    if (test_concurrent_exit() != 0) return 1;

    marker("glibc thread-exit-wait probe: PASS\n");
    return 0;
}
