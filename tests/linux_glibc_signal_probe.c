#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <ucontext.h>
#include <unistd.h>

/* Dynamic glibc probe for x86-64 Linux signal frames. It exercises syscall
 * return, alternate stacks, ucontext register restoration, synchronous
 * faults, cross-thread tgkill, cross-process signals and SIGCHLD. */

static void marker_pause(void) {
    struct timespec pause = { .tv_sec = 0, .tv_nsec = 30000000L };
    (void)syscall(SYS_nanosleep, &pause, NULL);
}

static void write_line(const char *text, size_t length) {
    while (length) {
        ssize_t written = write(1, text, length);
        if (written <= 0) break;
        text += (size_t)written;
        length -= (size_t)written;
    }
}

#define MARKER(text) do { \
    write_line((text), strlen(text)); \
    marker_pause(); \
} while (0)

static const char final_pass[] = "glibc signal probe: PASS\n";

static void fail_now(const char *where, int error) {
    char line[256];
    int length = snprintf(line, sizeof(line),
                          "glibc signal probe: FAIL at %s errno=%d\n",
                          where, error);
    if (length > 0) write_line(line, (size_t)length);
    _exit(1);
}

static volatile sig_atomic_t usr1_seen;
static volatile sig_atomic_t usr2_seen;
static volatile sig_atomic_t int_seen;
static volatile sig_atomic_t chld_seen;
static volatile sig_atomic_t fault_seen;
static volatile sig_atomic_t altstack_local;
static volatile sig_atomic_t altstack_onstack;
static volatile sig_atomic_t mask_blocked;
static volatile sig_atomic_t r12_mode;
static volatile sig_atomic_t uc_valid;
static volatile int usr1_code;
static volatile int usr1_signo;
static volatile int chld_code;
static volatile int chld_status;
static volatile int chld_pid;
static volatile int fault_code;
static volatile int fault_signal;
static volatile uint64_t fault_address;
static volatile uint64_t usr1_rip;
static volatile uint64_t usr1_r12;
static volatile uint64_t r12_sentinel = 0x0000123456789abcULL;
static volatile uint64_t r12_marker = 0x0000112233445566ULL;
static volatile int r12_observed_ok;
static volatile int r12_restored_ok;
static volatile uint64_t altstack_base;
static volatile uint64_t altstack_len;
static volatile uint64_t resume_rip;
static volatile sig_atomic_t resume_seen;
static volatile sig_atomic_t resume_ok;
static sigjmp_buf fault_jump;

static void usr1_handler(int signo, siginfo_t *info, void *context) {
    ucontext_t *uc = (ucontext_t *)context;
    usr1_seen = 1;
    usr1_signo = signo;
    usr1_code = info ? info->si_code : -999;
    uc_valid = uc && uc->uc_mcontext.gregs[REG_RIP] != 0 ? 1 : 0;
    if (uc) {
        usr1_rip = (uint64_t)uc->uc_mcontext.gregs[REG_RIP];
        usr1_r12 = (uint64_t)uc->uc_mcontext.gregs[REG_R12];
        if (r12_mode) {
            if (usr1_r12 == r12_sentinel) r12_observed_ok = 1;
            uc->uc_mcontext.gregs[REG_R12] = (greg_t)r12_marker;
        }
    }
    sigset_t current;
    if (sigprocmask(SIG_BLOCK, NULL, &current) == 0 && sigismember(&current, signo))
        mask_blocked = 1;
}

static void usr2_handler(int signo, siginfo_t *info, void *context) {
    ucontext_t *uc = (ucontext_t *)context;
    (void)info;
    (void)signo;
    usr2_seen = 1;
    int marker = 0;
    uint64_t address = (uint64_t)(uintptr_t)&marker;
    if (altstack_base && altstack_len &&
        address >= altstack_base && address < altstack_base + altstack_len)
        altstack_local = 1;
    stack_t current;
    if (sigaltstack(NULL, &current) == 0 &&
        (current.ss_flags & SS_ONSTACK))
        altstack_onstack = 1;
    if (uc) {
        if (uc->uc_stack.ss_sp &&
            (uint64_t)(uintptr_t)uc->uc_stack.ss_sp == altstack_base &&
            uc->uc_stack.ss_size == altstack_len)
            uc_valid = 1;
    }
}

static void int_handler(int signo, siginfo_t *info, void *context) {
    (void)signo; (void)info; (void)context;
    int_seen = 1;
}

static void fault_handler(int signo, siginfo_t *info, void *context) {
    (void)context;
    fault_signal = signo;
    fault_seen = 1;
    fault_code = info ? info->si_code : -999;
    fault_address = info ? (uint64_t)(uintptr_t)info->si_addr : 0;
    siglongjmp(fault_jump, 1);
}

static void resume_handler(int signo, siginfo_t *info, void *context) {
    (void)signo;
    (void)info;
    resume_seen = 1;
    ucontext_t *uc = (ucontext_t *)context;
    if (uc) uc->uc_mcontext.gregs[REG_RIP] = (greg_t)resume_rip;
}

__attribute__((noinline)) static void trigger_resume_after_sigsegv(void) {
    resume_rip = (uint64_t)(uintptr_t)&&resumed;
    __asm__ volatile("xor %%eax, %%eax\n\t"
                     "movq (%%rax), %%rax\n\t"
                     : : : "rax", "memory");
resumed:
    resume_ok = 1;
}

static void chld_handler(int signo, siginfo_t *info, void *context) {
    (void)signo; (void)context;
    chld_seen = 1;
    if (info) {
        chld_code = info->si_code;
        chld_status = info->si_status;
        chld_pid = info->si_pid;
    }
}

/* Raw syscall that sets a known R12 value. A signal delivered at the syscall
 * exit must let the handler change ucontext.REG_R12 and have rt_sigreturn
 * restore it before this function returns R12 in RAX. */
extern uint64_t probe_tgkill_r12(uint64_t tgid, uint64_t tid, uint64_t sig,
                                 uint64_t sentinel);
__asm__(
    ".text\n"
    ".globl probe_tgkill_r12\n"
    "probe_tgkill_r12:\n"
    "  pushq %r12\n"
    "  movq %rcx, %r12\n"
    "  movl $234, %eax\n"
    "  syscall\n"
    "  movq %r12, %rax\n"
    "  popq %r12\n"
    "  ret\n");

static void install(int signo, void (*handler)(int, siginfo_t *, void *),
                    int flags) {
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_sigaction = handler;
    action.sa_flags = flags;
    sigemptyset(&action.sa_mask);
    if (sigaction(signo, &action, NULL) != 0)
        fail_now("sigaction", errno);
}

static void trigger_segv(void) {
    volatile uint64_t *null_pointer = (volatile uint64_t *)(uintptr_t)0;
    *null_pointer = 1;
}

static void trigger_ill(void) {
    __asm__ volatile("ud2");
}

static void trigger_fpe(void) {
    __asm__ volatile("xor %%edx, %%edx\n\t"
                     "movl $1, %%eax\n\t"
                     "xor %%ecx, %%ecx\n\t"
                     "divl %%ecx\n\t"
                     : : : "eax", "ecx", "edx", "memory");
}

static void trigger_trap(void) {
    __asm__ volatile("int3");
}

static void trigger_bus(void) {
    (void)raise(SIGBUS);
}

static void run_fault_test(int signo, void (*trigger)(void),
                           const char *marker) {
    fault_seen = 0;
    fault_signal = 0;
    fault_code = 0;
    fault_address = 0;
    if (sigsetjmp(fault_jump, 1) == 0) {
        trigger();
        fail_now("fault did not fire", 0);
    }
    if (fault_signal != signo)
        fail_now("fault signal mismatch", fault_signal);
    if (fault_seen != 1)
        fail_now("fault handler not entered", 0);
    MARKER(marker);
}

static volatile sig_atomic_t thread_ready;
static volatile sig_atomic_t thread_seen;
static volatile uint64_t thread_tid;
static volatile int thread_si_code;

static void thread_usr2_handler(int signo, siginfo_t *info, void *context) {
    usr2_handler(signo, info, context);
    thread_si_code = info ? info->si_code : -999;
    thread_seen = 1;
}

static void *thread_main(void *argument) {
    (void)argument;
    thread_tid = (uint64_t)syscall(SYS_gettid);
    __atomic_store_n(&thread_ready, 1, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&thread_seen, __ATOMIC_ACQUIRE))
        (void)syscall(SYS_getpid);
    return NULL;
}

int main(void) {
    MARKER("glibc signal probe: starting\n");

    pid_t child;
    int status;
    struct sigaction query;
    install(SIGUSR1, usr1_handler,
            SA_SIGINFO | SA_RESTART | SA_ONSTACK);
    memset(&query, 0, sizeof(query));
    if (sigaction(SIGUSR1, NULL, &query) != 0)
        fail_now("sigaction-query", errno);
    if (!(query.sa_flags & SA_SIGINFO) || !(query.sa_flags & SA_RESTART) ||
        !(query.sa_flags & SA_ONSTACK))
        fail_now("sigaction-flags", query.sa_flags);
    MARKER("glibc signal probe: sigaction roundtrip PASS\n");

    usr1_seen = 0;
    usr1_code = 0;
    usr1_signo = 0;
    uc_valid = 0;
    if (raise(SIGUSR1) != 0)
        fail_now("raise-SIGUSR1", errno);
    if (!usr1_seen || usr1_signo != SIGUSR1 || !uc_valid)
        fail_now("SIGUSR1 handler", 0);
    if (!mask_blocked)
        fail_now("SIGUSR1 handler mask", 0);
    MARKER("glibc signal probe: SIGUSR1 siginfo/ucontext/mask PASS\n");

    sigset_t blocked, previous_mask;
    sigemptyset(&blocked);
    sigaddset(&blocked, SIGUSR1);
    if (sigprocmask(SIG_BLOCK, &blocked, &previous_mask) != 0)
        fail_now("sigprocmask-block", errno);
    usr1_seen = 0;
    if (raise(SIGUSR1) != 0) fail_now("raise-blocked-SIGUSR1", errno);
    if (usr1_seen)
        fail_now("blocked SIGUSR1 was delivered", 0);
    if (sigprocmask(SIG_SETMASK, &previous_mask, NULL) != 0)
        fail_now("sigprocmask-unblock", errno);
    if (!usr1_seen)
        fail_now("pending SIGUSR1 not delivered on unblock", 0);
    MARKER("glibc signal probe: blocked pending SIGUSR1/unblock PASS\n");

    install(SIGUSR2, usr2_handler,
            SA_SIGINFO | SA_RESTART | SA_ONSTACK);
    void *alt = mmap(NULL, 64 * 1024, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (alt == MAP_FAILED) fail_now("mmap-altstack", errno);
    stack_t altstack;
    memset(&altstack, 0, sizeof(altstack));
    altstack.ss_sp = alt;
    altstack.ss_size = 64 * 1024;
    stack_t old_altstack;
    if (sigaltstack(&altstack, &old_altstack) != 0)
        fail_now("sigaltstack-set", errno);
    altstack_base = (uint64_t)(uintptr_t)alt;
    altstack_len = 64 * 1024;
    usr2_seen = 0;
    altstack_local = 0;
    altstack_onstack = 0;
    uc_valid = 0;
    if (raise(SIGUSR2) != 0) fail_now("raise-SIGUSR2", errno);
    if (!usr2_seen || !altstack_local || !altstack_onstack || !uc_valid)
        fail_now("altstack-handler", 0);
    if (sigaltstack(&old_altstack, NULL) != 0)
        fail_now("sigaltstack-restore", errno);
    altstack_base = 0;
    altstack_len = 0;
    (void)munmap(alt, 64 * 1024);
    MARKER("glibc signal probe: SIGUSR2 altstack handler PASS\n");

    r12_mode = 1;
    r12_observed_ok = 0;
    r12_restored_ok = 0;
    uint64_t returned = probe_tgkill_r12((uint64_t)getpid(),
                                         (uint64_t)syscall(SYS_gettid),
                                         (uint64_t)SIGUSR1, r12_sentinel);
    r12_mode = 0;
    if (!r12_observed_ok)
        fail_now("ucontext-read-R12", 0);
    if (returned != r12_marker)
        fail_now("ucontext-write-R12/rt_sigreturn", (int)returned);
    r12_restored_ok = 1;
    MARKER("glibc signal probe: ucontext R12/rt_sigreturn PASS\n");

    install(SIGINT, int_handler, SA_SIGINFO | SA_RESTART);
    int_seen = 0;
    if (raise(SIGINT) != 0) fail_now("raise-SIGINT", errno);
    if (!int_seen) fail_now("SIGINT-handler", 0);
    MARKER("glibc signal probe: SIGINT handler PASS\n");

    install(SIGSEGV, fault_handler, SA_SIGINFO | SA_RESTART);
    install(SIGILL, fault_handler, SA_SIGINFO | SA_RESTART);
    install(SIGFPE, fault_handler, SA_SIGINFO | SA_RESTART);
    install(SIGTRAP, fault_handler, SA_SIGINFO | SA_RESTART);
    install(SIGBUS, fault_handler, SA_SIGINFO | SA_RESTART);
    run_fault_test(SIGSEGV, trigger_segv,
                   "glibc signal probe: SIGSEGV handler PASS\n");
    if (fault_address != 0)
        fail_now("SIGSEGV si_addr", (int)fault_address);
    run_fault_test(SIGILL, trigger_ill,
                   "glibc signal probe: SIGILL handler PASS\n");
    run_fault_test(SIGFPE, trigger_fpe,
                   "glibc signal probe: SIGFPE handler PASS\n");
    run_fault_test(SIGTRAP, trigger_trap,
                   "glibc signal probe: SIGTRAP handler PASS\n");
    run_fault_test(SIGBUS, trigger_bus,
                   "glibc signal probe: SIGBUS handler PASS\n");

    install(SIGSEGV, resume_handler, SA_SIGINFO | SA_RESTART);
    resume_seen = 0;
    resume_ok = 0;
    trigger_resume_after_sigsegv();
    if (!resume_seen || !resume_ok)
        fail_now("SIGSEGV rt_sigreturn RIP resume", 0);
    MARKER("glibc signal probe: SIGSEGV rt_sigreturn RIP resume PASS\n");

    child = fork();
    if (child < 0) fail_now("fork-default-fatal", errno);
    if (child == 0) {
        struct sigaction defaults;
        memset(&defaults, 0, sizeof(defaults));
        defaults.sa_handler = SIG_DFL;
        if (sigaction(SIGUSR1, &defaults, NULL) != 0) _exit(98);
        (void)raise(SIGUSR1);
        _exit(99);
    }
    status = 0;
    if (waitpid(child, &status, 0) != child)
        fail_now("waitpid-default-fatal", errno);
    if (!WIFSIGNALED(status) || WTERMSIG(status) != SIGUSR1)
        fail_now("default-fatal-status", status);
    MARKER("glibc signal probe: default fatal SIGUSR1 PASS\n");

    child = fork();
    if (child < 0) fail_now("fork-default-fatal-unblock", errno);
    if (child == 0) {
        struct sigaction defaults;
        memset(&defaults, 0, sizeof(defaults));
        defaults.sa_handler = SIG_DFL;
        if (sigaction(SIGUSR1, &defaults, NULL) != 0) _exit(96);
        sigset_t blocked;
        sigemptyset(&blocked);
        sigaddset(&blocked, SIGUSR1);
        if (sigprocmask(SIG_BLOCK, &blocked, NULL) != 0) _exit(95);
        (void)raise(SIGUSR1);
        if (sigprocmask(SIG_UNBLOCK, &blocked, NULL) != 0) _exit(94);
        _exit(93);
    }
    status = 0;
    if (waitpid(child, &status, 0) != child)
        fail_now("waitpid-default-fatal-unblock", errno);
    if (!WIFSIGNALED(status) || WTERMSIG(status) != SIGUSR1)
        fail_now("default-fatal-unblock-status", status);
    MARKER("glibc signal probe: default fatal pending SIGUSR1 unblock PASS\n");

    install(SIGCHLD, chld_handler, SA_SIGINFO | SA_RESTART);
    chld_seen = 0;
    chld_code = 0;
    chld_status = 0;
    chld_pid = 0;
    child = fork();
    if (child < 0) fail_now("fork-SIGCHLD", errno);
    if (child == 0) _exit(7);
    status = 0;
    if (waitpid(child, &status, 0) != child)
        fail_now("waitpid-SIGCHLD", errno);
    (void)syscall(SYS_getpid);
    if (!chld_seen || chld_code != CLD_EXITED || chld_status != 7 ||
        chld_pid != child)
        fail_now("SIGCHLD-handler", chld_code * 100 + chld_status);
    MARKER("glibc signal probe: SIGCHLD handler PASS\n");

    install(SIGUSR1, usr1_handler, SA_SIGINFO | SA_RESTART);
    usr1_seen = 0;
    child = fork();
    if (child < 0) fail_now("fork-cross-process", errno);
    if (child == 0) {
        (void)kill(getppid(), SIGUSR1);
        _exit(0);
    }
    if (waitpid(child, &status, 0) != child)
        fail_now("waitpid-cross-process", errno);
    (void)syscall(SYS_getpid);
    if (!usr1_seen)
        fail_now("cross-process child-to-parent SIGUSR1", 0);
    MARKER("glibc signal probe: cross-process SIGUSR1 PASS\n");

    int fds[2];
    if (pipe(fds) != 0) fail_now("pipe-cross-process", errno);
    usr1_seen = 0;
    child = fork();
    if (child < 0) fail_now("fork-parent-to-child", errno);
    if (child == 0) {
        close(fds[0]);
        char byte = 'R';
        if (write(fds[1], &byte, 1) != 1) _exit(3);
        while (!usr1_seen) (void)syscall(SYS_getpid);
        _exit(0);
    }
    close(fds[1]);
    char byte = 0;
    if (read(fds[0], &byte, 1) != 1) fail_now("read-ready", errno);
    close(fds[0]);
    if (kill(child, SIGUSR1) != 0) fail_now("kill-parent-to-child", errno);
    if (waitpid(child, &status, 0) != child)
        fail_now("waitpid-parent-to-child", errno);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        fail_now("parent-to-child exit", status);
    MARKER("glibc signal probe: cross-process SIGUSR1 both directions PASS\n");

    install(SIGUSR2, thread_usr2_handler, SA_SIGINFO | SA_RESTART);
    thread_ready = 0;
    thread_seen = 0;
    thread_tid = 0;
    thread_si_code = 0;
    pthread_t thread;
    int pthread_error = pthread_create(&thread, NULL, thread_main, NULL);
    if (pthread_error != 0)
        fail_now("pthread_create", pthread_error);
    while (!__atomic_load_n(&thread_ready, __ATOMIC_ACQUIRE))
        (void)syscall(SYS_getpid);
    if (syscall(SYS_tgkill, getpid(), (pid_t)thread_tid, SIGUSR2) != 0)
        fail_now("tgkill-thread", errno);
    while (!__atomic_load_n(&thread_seen, __ATOMIC_ACQUIRE))
        (void)syscall(SYS_getpid);
    if (thread_si_code != SI_TKILL)
        fail_now("cross-thread si_code", thread_si_code);
    if (pthread_join(thread, NULL) != 0)
        fail_now("pthread_join", errno);
    MARKER("glibc signal probe: tgkill cross-thread PASS\n");

    MARKER(final_pass);
    return 0;
}
