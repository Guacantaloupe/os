#include "../include/abi/linux_x86_64.h"
#include "../include/abi/linux_prctl.h"

typedef unsigned long u64;
typedef long s64;
typedef unsigned int u32;

static s64 linux_syscall3(u64 number, u64 a1, u64 a2, u64 a3) {
    s64 result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"(number), "D"(a1), "S"(a2), "d"(a3)
                     : "rcx", "r11", "memory");
    return result;
}

static s64 linux_syscall6(u64 number, u64 a1, u64 a2, u64 a3, u64 a4,
                          u64 a5, u64 a6) {
    s64 result;
    register u64 r10 __asm__("r10") = a4;
    register u64 r8 __asm__("r8") = a5;
    register u64 r9 __asm__("r9") = a6;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"(number), "D"(a1), "S"(a2), "d"(a3),
                       "r"(r10), "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return result;
}

static void linux_smoke_diagnostic(const char *message, u64 length) {
    (void)linux_syscall3(LINUX_X86_64_SYS_WRITE, 1, (u64)message, length);
}

#define LINUX_SMOKE_DIAGNOSTIC(message) \
    linux_smoke_diagnostic(message, sizeof(message) - 1)

static int linux_read_file_matches(const char *path, const char *expected,
                                   u64 length) {
    char content[128];
    if (length >= sizeof(content)) return 0;
    s64 fd = linux_syscall6(
        LINUX_X86_64_SYS_OPENAT,
        (u64)(s64)LINUX_X86_64_AT_FDCWD, (u64)path, 0, 0, 0, 0);
    if (fd < 0) return 0;
    s64 bytes = linux_syscall3(LINUX_X86_64_SYS_READ, (u64)fd,
                               (u64)content, length);
    int matches = bytes == (s64)length;
    if (matches) {
        for (u64 i = 0; i < length; ++i)
            if (content[i] != expected[i]) matches = 0;
    }
    return linux_syscall3(LINUX_X86_64_SYS_CLOSE, (u64)fd, 0, 0) == 0 &&
           matches;
}

static int linux_write_file_roundtrip(void) {
    static const char path[] = "/ext/.linux-smoke-write";
    static const char expected[] = "Linux write/fsync/readback verified\r\n";
    char actual[sizeof(expected)];
    s64 fd = linux_syscall6(
        LINUX_X86_64_SYS_OPENAT,
        (u64)(s64)LINUX_X86_64_AT_FDCWD, (u64)path,
        LINUX_X86_64_O_RDWR | LINUX_X86_64_O_CREAT |
            LINUX_X86_64_O_TRUNC,
        0600, 0, 0);
    if (fd < 0) return 0;

    s64 written = linux_syscall3(LINUX_X86_64_SYS_WRITE, (u64)fd,
                                 (u64)expected, sizeof(expected) - 1);
    int ok = written == (s64)(sizeof(expected) - 1) &&
             linux_syscall3(LINUX_X86_64_SYS_FSYNC, (u64)fd, 0, 0) == 0 &&
             linux_syscall3(LINUX_X86_64_SYS_LSEEK, (u64)fd, 0,
                            LINUX_X86_64_SEEK_SET) == 0;
    s64 read = ok ? linux_syscall3(LINUX_X86_64_SYS_READ, (u64)fd,
                                   (u64)actual, sizeof(expected) - 1) : -1;
    if (read != (s64)(sizeof(expected) - 1)) ok = 0;
    if (ok) {
        for (u64 i = 0; i < sizeof(expected) - 1; ++i)
            if (actual[i] != expected[i]) ok = 0;
    }
    if (linux_syscall3(LINUX_X86_64_SYS_CLOSE, (u64)fd, 0, 0) != 0)
        ok = 0;
    if (linux_syscall3(LINUX_X86_64_SYS_UNLINKAT,
                       (u64)(s64)LINUX_X86_64_AT_FDCWD, (u64)path, 0) != 0)
        ok = 0;
    return ok;
}

static int linux_null_device_contract(void) {
    static const char path[] = "/dev/null";
    static const char payload[] = "Null.sys sink contract";
    char byte = 0;
    s64 fd = linux_syscall6(
        LINUX_X86_64_SYS_OPENAT,
        (u64)(s64)LINUX_X86_64_AT_FDCWD, (u64)path,
        LINUX_X86_64_O_RDWR, 0, 0, 0);
    if (fd < 0) return 0;
    s64 written = linux_syscall3(LINUX_X86_64_SYS_WRITE, (u64)fd,
                                 (u64)payload, sizeof(payload) - 1);
    s64 read = linux_syscall3(LINUX_X86_64_SYS_READ, (u64)fd,
                              (u64)&byte, 1);
    s64 seek = linux_syscall3(LINUX_X86_64_SYS_LSEEK, (u64)fd, 0,
                              LINUX_X86_64_SEEK_SET);
    s64 closed = linux_syscall3(LINUX_X86_64_SYS_CLOSE, (u64)fd, 0, 0);
    return written == (s64)(sizeof(payload) - 1) && read == 0 &&
           seek == -29 && closed == 0;
}

static int linux_prctl_contract(void) {
    static const char requested[] = "linux-smoke-prc";
    char observed[16];
    for (u64 i = 0; i < sizeof(observed); ++i) observed[i] = 0;
    s64 rc = linux_syscall3(LINUX_X86_64_SYS_PRCTL, LINUX_PR_SET_NAME,
                             (u64)requested, 0);
    if (rc != 0) return 0;
    rc = linux_syscall3(LINUX_X86_64_SYS_PRCTL, LINUX_PR_GET_NAME,
                         (u64)observed, 0);
    if (rc != 0) return 0;
    for (u64 i = 0; i < sizeof(observed); ++i) {
        char expected = i + 1 < sizeof(requested) ? requested[i] : '\0';
        if (observed[i] != expected) return 0;
    }
    rc = linux_syscall3(LINUX_X86_64_SYS_PRCTL, LINUX_PR_GET_DUMPABLE, 0, 0);
    if (rc != 1) return 0;
    rc = linux_syscall3(LINUX_X86_64_SYS_PRCTL, LINUX_PR_SET_DUMPABLE, 0, 0);
    if (rc != 0) return 0;
    rc = linux_syscall3(LINUX_X86_64_SYS_PRCTL, LINUX_PR_GET_DUMPABLE, 0, 0);
    if (rc != 0) return 0;
    rc = linux_syscall3(LINUX_X86_64_SYS_PRCTL, LINUX_PR_SET_DUMPABLE, 1, 0);
    if (rc != 0) return 0;
    rc = linux_syscall3(LINUX_X86_64_SYS_PRCTL, LINUX_PR_GET_DUMPABLE, 0, 0);
    if (rc != 1) return 0;
    rc = linux_syscall3(LINUX_X86_64_SYS_PRCTL, LINUX_PR_GET_NO_NEW_PRIVS, 0, 0);
    if (rc != 0) return 0;
    rc = linux_syscall6(LINUX_X86_64_SYS_PRCTL, LINUX_PR_SET_NO_NEW_PRIVS,
                         1, 0, 0, 0, 0);
    if (rc != 0) return 0;
    rc = linux_syscall3(LINUX_X86_64_SYS_PRCTL, LINUX_PR_GET_NO_NEW_PRIVS, 0, 0);
    if (rc != 1) return 0;
    rc = linux_syscall3(LINUX_X86_64_SYS_PRCTL, LINUX_PR_GET_SECCOMP, 0, 0);
    if (rc != 0) return 0;
    rc = linux_syscall3(LINUX_X86_64_SYS_PRCTL, LINUX_PR_SET_DUMPABLE, 3, 0);
    return rc == -22;
}

static int linux_getcpu_robust_contract(void) {
    uint32_t cpu = 0xFFFFFFFFU;
    uint32_t node = 0xFFFFFFFFU;
    if (linux_syscall3(LINUX_X86_64_SYS_GETCPU, (u64)&cpu, (u64)&node, 0) != 0 ||
        cpu >= 1024U || node != 0)
        return 0;
    if (linux_syscall3(LINUX_X86_64_SYS_GETCPU, 0, 0, 0) != 0)
        return 0;
    u64 robust_head[3] = {0, 0, 0};
    u64 observed_head = 0;
    u64 observed_length = 0;
    if (linux_syscall3(LINUX_X86_64_SYS_SET_ROBUST_LIST,
                       (u64)robust_head, 24, 0) != 0)
        return 0;
    if (linux_syscall3(LINUX_X86_64_SYS_SET_ROBUST_LIST, 0, 23, 0) != -22)
        return 0;
    if (linux_syscall3(LINUX_X86_64_SYS_GET_ROBUST_LIST, 0,
                       (u64)&observed_head, (u64)&observed_length) != 0)
        return 0;
    if (observed_head != (u64)robust_head || observed_length != 24)
        return 0;
    s64 tid = linux_syscall3(LINUX_X86_64_SYS_GETTID, 0, 0, 0);
    int result = tid > 0 &&
           linux_syscall3(LINUX_X86_64_SYS_GET_ROBUST_LIST, (u64)tid,
                          (u64)&observed_head, (u64)&observed_length) == 0 &&
           observed_head == (u64)robust_head && observed_length == 24;
    if (linux_syscall3(LINUX_X86_64_SYS_SET_ROBUST_LIST, 0, 24, 0) != 0)
        result = 0;
    return result;
}

#define LINUX_SMOKE_FUTEX_WAIT_PRIVATE 128U
#define LINUX_SMOKE_FUTEX_TID_MASK 0x3FFFFFFFU
#define LINUX_SMOKE_FUTEX_OWNER_DIED 0x40000000U

struct linux_smoke_robust_lock {
    u64 next;
    u32 futex;
    u32 padding;
};

static unsigned char linux_smoke_robust_stack[16384]
    __attribute__((aligned(16)));
static u64 linux_smoke_robust_head[3] __attribute__((aligned(16)));
static struct linux_smoke_robust_lock linux_smoke_robust_locks[2]
    __attribute__((aligned(16)));
static volatile u32 linux_smoke_robust_child_ready;
static volatile u32 linux_smoke_robust_child_failed;
static volatile u32 linux_smoke_robust_parent_waiting;
static volatile u64 linux_smoke_robust_child_tid;
static volatile u32 linux_smoke_robust_child_tid_word
    __attribute__((aligned(4)));

extern s64 linux_smoke_clone_thread(u64 flags, u64 child_stack,
                                    void (*fn)(void), u64 child_tid);
__asm__(
    ".text\n"
    ".p2align 4\n"
    ".globl linux_smoke_clone_thread\n"
    ".type linux_smoke_clone_thread, @function\n"
    "linux_smoke_clone_thread:\n"
    "    pushq %r12\n"
    "    movq %rdx, %r12\n"
    "    movq %rcx, %r10\n"
    "    xorq %rdx, %rdx\n"
    "    xorq %r8, %r8\n"
    "    movq $56, %rax\n"
    "    syscall\n"
    "    testq %rax, %rax\n"
    "    jnz 1f\n"
    "    callq *%r12\n"
    "    movq $60, %rax\n"
    "    xorq %rdi, %rdi\n"
    "    syscall\n"
    "1:\n"
    "    popq %r12\n"
    "    retq\n"
    ".size linux_smoke_clone_thread, .-linux_smoke_clone_thread\n"
);

static int linux_smoke_wait_child_tid_clear(void) {
    linux_x86_64_timespec_t slice = {0, 1000000};
    for (u32 i = 0; i < 2000U; ++i) {
        if (__atomic_load_n(&linux_smoke_robust_child_tid_word,
                            __ATOMIC_ACQUIRE) == 0)
            return 1;
        (void)linux_syscall3(LINUX_X86_64_SYS_NANOSLEEP, (u64)&slice, 0, 0);
    }
    return 0;
}

static int linux_smoke_robust_abort_child(void) {
    __atomic_store_n(&linux_smoke_robust_parent_waiting, 1U, __ATOMIC_RELEASE);
    (void)linux_smoke_wait_child_tid_clear();
    return 0;
}

__attribute__((noinline, used))
static void linux_smoke_robust_child_main(void) {
    s64 tid = linux_syscall3(LINUX_X86_64_SYS_GETTID, 0, 0, 0);
    if (tid <= 0 || (u64)tid > 0xFFFFFFFFULL) {
        __atomic_store_n(&linux_smoke_robust_child_failed, 1U,
                         __ATOMIC_RELEASE);
        __atomic_store_n(&linux_smoke_robust_child_ready, 1U,
                         __ATOMIC_RELEASE);
        return;
    }
    __atomic_store_n(&linux_smoke_robust_child_tid, (u64)tid,
                     __ATOMIC_RELEASE);
    linux_smoke_robust_locks[0].next =
        (u64)&linux_smoke_robust_head[0];
    linux_smoke_robust_locks[1].next = 0;
    __atomic_store_n(&linux_smoke_robust_locks[0].futex, (u32)tid,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&linux_smoke_robust_locks[1].futex, (u32)tid,
                     __ATOMIC_RELEASE);
    linux_smoke_robust_head[0] = (u64)&linux_smoke_robust_locks[0];
    linux_smoke_robust_head[1] = 8;
    linux_smoke_robust_head[2] = (u64)&linux_smoke_robust_locks[1];
    if (linux_syscall3(LINUX_X86_64_SYS_SET_ROBUST_LIST,
                       (u64)&linux_smoke_robust_head[0], 24, 0) != 0) {
        __atomic_store_n(&linux_smoke_robust_child_failed, 1U,
                         __ATOMIC_RELEASE);
        __atomic_store_n(&linux_smoke_robust_child_ready, 1U,
                         __ATOMIC_RELEASE);
        return;
    }
    __atomic_store_n(&linux_smoke_robust_child_ready, 1U, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&linux_smoke_robust_parent_waiting,
                            __ATOMIC_ACQUIRE))
        (void)linux_syscall3(LINUX_X86_64_SYS_SCHED_YIELD, 0, 0, 0);
    linux_x86_64_timespec_t delay = {0, 500000000};
    (void)linux_syscall3(LINUX_X86_64_SYS_NANOSLEEP, (u64)&delay, 0, 0);
}

static int linux_robust_list_cleanup_contract(void) {
    __atomic_store_n(&linux_smoke_robust_child_ready, 0U, __ATOMIC_RELEASE);
    __atomic_store_n(&linux_smoke_robust_child_failed, 0U, __ATOMIC_RELEASE);
    __atomic_store_n(&linux_smoke_robust_parent_waiting, 0U,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&linux_smoke_robust_child_tid_word, 0U,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&linux_smoke_robust_child_tid, 0U, __ATOMIC_RELEASE);
    __atomic_store_n(&linux_smoke_robust_locks[0].futex, 0U,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&linux_smoke_robust_locks[1].futex, 0U,
                     __ATOMIC_RELEASE);
    u64 flags = LINUX_X86_64_CLONE_VM | LINUX_X86_64_CLONE_FS |
                LINUX_X86_64_CLONE_FILES | LINUX_X86_64_CLONE_SIGHAND |
                LINUX_X86_64_CLONE_THREAD | LINUX_X86_64_CLONE_SYSVSEM |
                LINUX_X86_64_CLONE_CHILD_SETTID |
                LINUX_X86_64_CLONE_CHILD_CLEARTID;
    s64 child = linux_smoke_clone_thread(
        flags,
        (u64)(linux_smoke_robust_stack + sizeof(linux_smoke_robust_stack)),
        linux_smoke_robust_child_main,
        (u64)&linux_smoke_robust_child_tid_word);
    if (child <= 0) return 0;
    int ready = 0;
    for (u32 i = 0; i < 2000000U; ++i) {
        if (__atomic_load_n(&linux_smoke_robust_child_ready,
                            __ATOMIC_ACQUIRE)) {
            ready = 1;
            break;
        }
        (void)linux_syscall3(LINUX_X86_64_SYS_SCHED_YIELD, 0, 0, 0);
    }
    if (!ready) {
        __atomic_store_n(&linux_smoke_robust_parent_waiting, 1U,
                         __ATOMIC_RELEASE);
        return 0;
    }
    if (__atomic_load_n(&linux_smoke_robust_child_failed, __ATOMIC_ACQUIRE))
        return linux_smoke_robust_abort_child();
    u64 child_tid = __atomic_load_n(&linux_smoke_robust_child_tid,
                                    __ATOMIC_ACQUIRE);
    u32 expected = (u32)child_tid;
    if (child_tid == 0U || (u64)expected != child_tid ||
        __atomic_load_n(&linux_smoke_robust_child_tid_word,
                        __ATOMIC_ACQUIRE) != expected ||
        __atomic_load_n(&linux_smoke_robust_locks[0].futex,
                        __ATOMIC_ACQUIRE) != expected ||
        __atomic_load_n(&linux_smoke_robust_locks[1].futex,
                        __ATOMIC_ACQUIRE) != expected)
        return linux_smoke_robust_abort_child();
    u64 observed_head = 0;
    u64 observed_length = 0;
    if (linux_syscall3(LINUX_X86_64_SYS_GET_ROBUST_LIST, child_tid,
                       (u64)&observed_head, (u64)&observed_length) != 0 ||
        observed_head != (u64)&linux_smoke_robust_head[0] ||
        observed_length != 24U)
        return linux_smoke_robust_abort_child();
    __atomic_store_n(&linux_smoke_robust_parent_waiting, 1U,
                     __ATOMIC_RELEASE);
    linux_x86_64_timespec_t timeout = {2, 0};
    s64 wait_rc = linux_syscall6(
        LINUX_X86_64_SYS_FUTEX,
        (u64)&linux_smoke_robust_locks[0].futex,
        LINUX_SMOKE_FUTEX_WAIT_PRIVATE, expected, (u64)&timeout, 0, 0);
    int child_cleared = linux_smoke_wait_child_tid_clear();
    u32 value0 = __atomic_load_n(&linux_smoke_robust_locks[0].futex,
                                 __ATOMIC_ACQUIRE);
    u32 value1 = __atomic_load_n(&linux_smoke_robust_locks[1].futex,
                                 __ATOMIC_ACQUIRE);
    return wait_rc == 0 && child_cleared &&
           (value0 & LINUX_SMOKE_FUTEX_TID_MASK) == 0U &&
           (value0 & LINUX_SMOKE_FUTEX_OWNER_DIED) != 0U &&
           (value1 & LINUX_SMOKE_FUTEX_TID_MASK) == 0U &&
           (value1 & LINUX_SMOKE_FUTEX_OWNER_DIED) != 0U;
}

__attribute__((noreturn)) void _start(void) {
    static const char success[] =
        "Linux x86-64 syscall + FatFs/lwext4 + Null.sys contract: PASS\n";
    static const char failure[] = "Linux x86-64 syscall slice: FAIL\n";
    static const char fat_path[] = "/README.TXT";
    static const char fat_text[] =
        "This file is served from the boot FAT12 volume through FatFs and VFS.\r\n";
    static const char ext_path[] = "/ext/README.TXT";
    static const char ext_text[] =
        "This file is served from the ext filesystem through lwext4 and VFS.\r\n";
    int null_ok = linux_null_device_contract();
    static const char null_pass[] = "Linux /dev/null contract: PASS\n";
    static const char null_fail[] = "Linux /dev/null contract: FAIL\n";
    const char *null_message = null_ok ? null_pass : null_fail;
    (void)linux_syscall3(LINUX_X86_64_SYS_WRITE, 1,
                         (u64)null_message,
                         null_ok ? sizeof(null_pass) - 1
                                 : sizeof(null_fail) - 1);
    int fat_ok = linux_read_file_matches(fat_path, fat_text, sizeof(fat_text) - 1);
    int ext_ok = linux_read_file_matches(ext_path, ext_text, sizeof(ext_text) - 1);
    int write_ok = linux_write_file_roundtrip();
    int prctl_ok = linux_prctl_contract();
    static const char prctl_pass[] = "Linux x86-64 prctl compatibility: PASS\n";
    static const char prctl_fail[] = "Linux x86-64 prctl compatibility: FAIL\n";
    const char *prctl_message = prctl_ok ? prctl_pass : prctl_fail;
    (void)linux_syscall3(LINUX_X86_64_SYS_WRITE, 1, (u64)prctl_message,
                         prctl_ok ? sizeof(prctl_pass) - 1
                                  : sizeof(prctl_fail) - 1);
    int getcpu_robust_ok = linux_getcpu_robust_contract();
    static const char getcpu_robust_pass[] =
        "Linux x86-64 getcpu and robust-list compatibility: PASS\n";
    static const char getcpu_robust_fail[] =
        "Linux x86-64 getcpu and robust-list compatibility: FAIL\n";
    const char *getcpu_robust_message = getcpu_robust_ok ? getcpu_robust_pass
                                                        : getcpu_robust_fail;
    (void)linux_syscall3(LINUX_X86_64_SYS_WRITE, 1,
                         (u64)getcpu_robust_message,
                         getcpu_robust_ok ? sizeof(getcpu_robust_pass) - 1
                                          : sizeof(getcpu_robust_fail) - 1);
    int robust_cleanup_ok = linux_robust_list_cleanup_contract();
    static const char robust_cleanup_pass[] =
        "Linux x86-64 robust-list exit cleanup: PASS\n";
    static const char robust_cleanup_fail[] =
        "Linux x86-64 robust-list exit cleanup: FAIL\n";
    const char *robust_cleanup_message = robust_cleanup_ok
        ? robust_cleanup_pass : robust_cleanup_fail;
    (void)linux_syscall3(LINUX_X86_64_SYS_WRITE, 1,
                         (u64)robust_cleanup_message,
                         robust_cleanup_ok ? sizeof(robust_cleanup_pass) - 1
                                           : sizeof(robust_cleanup_fail) - 1);
    int filesystems_ok = fat_ok && ext_ok && write_ok && null_ok;
    if (!fat_ok) LINUX_SMOKE_DIAGNOSTIC("Linux smoke failure: FAT read\n");
    if (!ext_ok) LINUX_SMOKE_DIAGNOSTIC("Linux smoke failure: ext read\n");
    if (!write_ok) LINUX_SMOKE_DIAGNOSTIC("Linux smoke failure: ext write\n");
    if (!prctl_ok) LINUX_SMOKE_DIAGNOSTIC("Linux smoke failure: prctl\n");
    if (!getcpu_robust_ok)
        LINUX_SMOKE_DIAGNOSTIC("Linux smoke failure: getcpu or robust list\n");
    if (!robust_cleanup_ok)
        LINUX_SMOKE_DIAGNOSTIC("Linux smoke failure: robust-list exit cleanup\n");
    s64 pid = linux_syscall3(LINUX_X86_64_SYS_GETPID, 0, 0, 0);
    s64 tid = linux_syscall3(LINUX_X86_64_SYS_GETTID, 0, 0, 0);
    s64 yielded = linux_syscall3(LINUX_X86_64_SYS_SCHED_YIELD, 0, 0, 0);
    linux_x86_64_timespec_t now = {0, 0}, resolution = {0, 0};
    s64 clock_rc = linux_syscall3(LINUX_X86_64_SYS_CLOCK_GETTIME,
                                  LINUX_X86_64_CLOCK_MONOTONIC,
                                  (u64)&now, 0);
    s64 res_rc = linux_syscall3(LINUX_X86_64_SYS_CLOCK_GETRES,
                                LINUX_X86_64_CLOCK_MONOTONIC,
                                (u64)&resolution, 0);
    linux_x86_64_timespec_t sleep_request = {0, 10000000}, sleep_remaining;
    s64 sleep_rc = linux_syscall3(LINUX_X86_64_SYS_NANOSLEEP,
                                  (u64)&sleep_request,
                                  (u64)&sleep_remaining, 0);
    linux_x86_64_timespec_t after_sleep = {0, 0};
    s64 after_rc = linux_syscall3(LINUX_X86_64_SYS_CLOCK_GETTIME,
                                  LINUX_X86_64_CLOCK_MONOTONIC,
                                  (u64)&after_sleep, 0);
    s64 mapping = linux_syscall6(
        LINUX_X86_64_SYS_MMAP, 0, 4096,
        LINUX_X86_64_PROT_READ | LINUX_X86_64_PROT_WRITE,
        LINUX_X86_64_MAP_PRIVATE | LINUX_X86_64_MAP_ANONYMOUS,
        (u64)-1, 0);
    int mapping_ok = mapping > 0;
    if (mapping_ok) {
        volatile u64 *page = (volatile u64 *)(u64)mapping;
        mapping_ok = page[0] == 0;
        page[0] = 0x4D4D41504F4BULL;
        mapping_ok = mapping_ok && page[0] == 0x4D4D41504F4BULL;
        s64 readonly_rc = linux_syscall3(
            LINUX_X86_64_SYS_MPROTECT, (u64)mapping, 4096,
            LINUX_X86_64_PROT_READ);
        mapping_ok = mapping_ok && readonly_rc == 0 &&
                     page[0] == 0x4D4D41504F4BULL;
        s64 rwx_rc = linux_syscall3(
            LINUX_X86_64_SYS_MPROTECT, (u64)mapping, 4096,
            LINUX_X86_64_PROT_READ | LINUX_X86_64_PROT_WRITE |
                LINUX_X86_64_PROT_EXEC);
        mapping_ok = mapping_ok && rwx_rc == 0;
        if (rwx_rc == 0) page[0] = 0x4D4D41504F4BULL;
        s64 writable_rc = linux_syscall3(
            LINUX_X86_64_SYS_MPROTECT, (u64)mapping, 4096,
            LINUX_X86_64_PROT_READ | LINUX_X86_64_PROT_WRITE);
        mapping_ok = mapping_ok && writable_rc == 0;
        s64 unmap_rc = linux_syscall3(LINUX_X86_64_SYS_MUNMAP,
                                      (u64)mapping, 4096, 0);
        mapping_ok = mapping_ok && unmap_rc == 0;
    }
    int clock_ok = clock_rc == 0 && res_rc == 0 && now.tv_sec >= 0 &&
                   now.tv_nsec >= 0 && now.tv_nsec < 1000000000 &&
                   resolution.tv_sec == 0 && resolution.tv_nsec == 10000000 &&
                   sleep_rc == 0 && after_rc == 0 &&
                   (after_sleep.tv_sec > now.tv_sec ||
                    (after_sleep.tv_sec == now.tv_sec &&
                     after_sleep.tv_nsec >= now.tv_nsec + 10000000)) &&
                   mapping_ok;
    if (pid <= 0 || tid <= 0 || yielded != 0)
        LINUX_SMOKE_DIAGNOSTIC("Linux smoke failure: process or yield\n");
    if (!mapping_ok) LINUX_SMOKE_DIAGNOSTIC("Linux smoke failure: mmap\n");
    if (!clock_ok && mapping_ok)
        LINUX_SMOKE_DIAGNOSTIC("Linux smoke failure: clock or sleep\n");
    int core_passed = pid > 0 && tid > 0 && yielded == 0 && clock_ok &&
                      filesystems_ok && prctl_ok && getcpu_robust_ok &&
                      robust_cleanup_ok;
    const char *message = core_passed ? success : failure;
    u64 length = core_passed ? sizeof(success) - 1 : sizeof(failure) - 1;
    s64 written = linux_syscall3(LINUX_X86_64_SYS_WRITE, 1,
                                 (u64)message, length);
    int passed = core_passed && written == (s64)length;
    if (!passed && message != failure)
        linux_syscall3(LINUX_X86_64_SYS_WRITE, 2,
                       (u64)failure, sizeof(failure) - 1);
    if (passed) {
        static const char exec_path[] = "/ext/linux-exec-child";
        static const char arg0[] = "/ext/linux-exec-child";
        static const char arg1[] = "argument-ok";
        static const char env0[] = "EXEC_TEST=present";
        const char *exec_argv[] = {arg0, arg1, 0};
        const char *exec_envp[] = {env0, 0};
        (void)linux_syscall6(LINUX_X86_64_SYS_EXECVE, (u64)exec_path,
                             (u64)exec_argv, (u64)exec_envp, 0, 0, 0);
        linux_syscall3(LINUX_X86_64_SYS_WRITE, 2,
                       (u64)failure, sizeof(failure) - 1);
        linux_syscall3(LINUX_X86_64_SYS_EXIT, 1, 0, 0);
    }
    linux_syscall3(LINUX_X86_64_SYS_EXIT,
                   passed ? 0 : 1, 0, 0);
    for (;;) { }
}
