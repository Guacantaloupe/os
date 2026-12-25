/*
 * Freestanding static-PIE mprotect range probe.
 *
 * Simulates Wine's PE image layout: a PROT_NONE image view with file-backed
 * private sections mapped over it, then protects ranges that cross section,
 * view, lazy-reservation and committed-interval boundaries. It also checks
 * that ELF image pages and writable file-shared mappings still work.
 */
typedef unsigned long u64;

#define PROT_NONE 0L
#define PROT_READ 1L
#define PROT_WRITE 2L
#define PROT_READ_WRITE (PROT_READ | PROT_WRITE)
#define MAP_SHARED 1L
#define MAP_PRIVATE 2L
#define MAP_FIXED 0x10L
#define MAP_ANONYMOUS 0x20L
#define MAP_NORESERVE 0x4000L

#define VIEW_BASE 0x20000000UL
#define VIEW_SIZE 0x00200000UL
#define SEC_ADDR1 (VIEW_BASE + 0x00020000UL)
#define SEC_ADDR2 (VIEW_BASE + 0x00090000UL)
#define SEC_SIZE 0x00040000UL
#define LAZY_BASE1 0x21000000UL
#define LAZY_BASE2 0x21100000UL
#define SHARED_BASE 0x22000000UL
#define CROSS_BASE 0x22200000UL
#define TLB_BASE 0x6fffffce7000UL
#define ANON_TLB_BASE 0x6fffffbe7000UL

#define CLONE_VM 0x100L
#define CLONE_FS 0x200L
#define CLONE_FILES 0x400L
#define CLONE_SIGHAND 0x800L
#define CLONE_THREAD 0x10000L

static long syscall1(long number, long a1) {
    long result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"(number), "D"(a1)
                     : "rcx", "r11", "memory");
    return result;
}

static long syscall2(long number, long a1, long a2) {
    long result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"(number), "D"(a1), "S"(a2)
                     : "rcx", "r11", "memory");
    return result;
}

static long syscall3(long number, long a1, long a2, long a3) {
    long result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"(number), "D"(a1), "S"(a2), "d"(a3)
                     : "rcx", "r11", "memory");
    return result;
}

static long syscall6(long number, long a1, long a2, long a3, long a4,
                     long a5, long a6) {
    long result;
    register long r10 __asm__("r10") = a4;
    register long r8 __asm__("r8") = a5;
    register long r9 __asm__("r9") = a6;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"(number), "D"(a1), "S"(a2), "d"(a3), "r"(r10),
                       "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return result;
}

static void write_text(const char *text) {
    long length = 0;
    while (text[length]) length++;
    syscall3(1, 1, (long)text, length);
}

static const volatile unsigned char probe_elf_anchor[16384]
    __attribute__((aligned(4096), used)) = {1};

static int probe_mprotect(u64 address, u64 length, long prot) {
    return syscall3(10, (long)address, (long)length, prot) == 0;
}

static volatile int worker_ready;
static volatile int worker_go_read;
static volatile int worker_read_done;
static volatile int worker_go_write;
static volatile int worker_done;
static volatile int worker_error;
static volatile int worker_write_ok;
static unsigned char worker_stack[65536]
    __attribute__((aligned(4096), used));

static int pin_cpu(unsigned long cpu) {
    unsigned long mask = 1UL << cpu;
    return syscall3(203, 0, (long)sizeof(mask), (long)&mask) == 0;
}

static void spin_pause(void) {
    __asm__ volatile("pause" ::: "memory");
}

static int wait_flag(volatile int *flag, unsigned long limit) {
    for (unsigned long i = 0; i < limit; ++i) {
        if (__atomic_load_n(flag, __ATOMIC_ACQUIRE)) return 1;
        spin_pause();
    }
    return 0;
}

static int wait_flag_yield(volatile int *flag, unsigned long limit) {
    for (unsigned long i = 0; i < limit; ++i) {
        if (__atomic_load_n(flag, __ATOMIC_ACQUIRE)) return 1;
        syscall1(24, 0);
    }
    return 0;
}

/* Raw clone trampoline: the child resumes at the syscall's post-instruction
 * with RSP switched to worker_stack. The top child-stack slot holds the C
 * entry address so the child's ret lands in worker_main with SysV alignment. */
__attribute__((noreturn, force_align_arg_pointer, noinline, used))
static void cross_cpu_worker(void) {
    if (!pin_cpu(1))
        __atomic_store_n(&worker_error, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&worker_ready, 1, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&worker_go_read, __ATOMIC_ACQUIRE))
        spin_pause();
    {
        volatile unsigned char *page = (volatile unsigned char *)CROSS_BASE;
        unsigned char before = page[0];
        /* Force the load (and its TLB fill) to complete before signalling the
         * parent or reading the protect flag again. */
        __asm__ volatile("mfence" ::: "memory");
        if (before == 0xed) {
            __atomic_store_n(&worker_error, 1, __ATOMIC_RELEASE);
        }
    }
    __atomic_store_n(&worker_read_done, 1, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&worker_go_write, __ATOMIC_ACQUIRE))
        spin_pause();
    {
        volatile unsigned char *page = (volatile unsigned char *)CROSS_BASE;
        page[0] = 0x77;
        if (page[0] == 0x77)
            __atomic_store_n(&worker_write_ok, 1, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&worker_done, 1, __ATOMIC_RELEASE);
    syscall1(60, 0);
    for (;;) spin_pause();
}

__attribute__((noinline, used)) static long start_worker_thread(void) {
    u64 stack_top = ((u64)worker_stack + sizeof(worker_stack)) & ~15UL;
    *(u64 *)(stack_top - 16) = (u64)(void *)&cross_cpu_worker;
    register long rax __asm__("rax") = 56;
    register long rdi __asm__("rdi") = CLONE_VM | CLONE_FS | CLONE_FILES |
                                        CLONE_SIGHAND | CLONE_THREAD;
    register long rsi __asm__("rsi") = (long)(stack_top - 16);
    register long rdx __asm__("rdx") = 0;
    register long r10 __asm__("r10") = 0;
    register long r8 __asm__("r8") = 0;
    __asm__ volatile(
        "syscall\n\t"
        "test %%rax, %%rax\n\t"
        "jnz 1f\n\t"
        "ret\n\t"
        "1:\n\t"
        : "+a"(rax)
        : "D"(rdi), "S"(rsi), "d"(rdx), "r"(r10), "r"(r8)
        : "rcx", "r11", "memory");
    return rax;
}

__attribute__((force_align_arg_pointer)) void _start(void) {
    int failed = 0;
    write_text("mprotect ranges probe: starting\n");

    long file = syscall2(319, (long)"mprotect-ranges", 0);
    int file_ok = file >= 0 && syscall3(77, file, 0x40000, 0) == 0;

    /* Wine-like image view: a committed PROT_NONE anonymous interval with
     * file-backed private sections mapped over it. */
    long view = syscall6(9, VIEW_BASE, VIEW_SIZE, PROT_NONE,
                         MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (view == (long)VIEW_BASE) {
        write_text("mprotect ranges probe: image view map PASS\n");
    } else {
        write_text("mprotect ranges probe: image view map FAIL\n");
        failed = 1;
    }
    long section1 = file_ok
        ? syscall6(9, SEC_ADDR1, SEC_SIZE, PROT_READ,
                   MAP_FIXED | MAP_PRIVATE, file, 0)
        : -1;
    long section2 = file_ok
        ? syscall6(9, SEC_ADDR2, SEC_SIZE, PROT_READ,
                   MAP_FIXED | MAP_PRIVATE, file, 0)
        : -1;
    if (file_ok && section1 == (long)SEC_ADDR1 &&
        section2 == (long)SEC_ADDR2) {
        write_text("mprotect ranges probe: file sections over view PASS\n");
    } else {
        write_text("mprotect ranges probe: file sections over view FAIL\n");
        failed = 1;
    }

    /* A subrange wholly inside one file-backed private section. */
    if (probe_mprotect(SEC_ADDR1 + 0x10000, 0x2000, PROT_READ_WRITE)) {
        volatile unsigned char *p =
            (volatile unsigned char *)(SEC_ADDR1 + 0x10000);
        p[0] = 0x11;
        p[4096] = 0x22;
        if (p[0] == 0x11 && p[4096] == 0x22)
            write_text("mprotect ranges probe: file section subrange PASS\n");
        else {
            write_text("mprotect ranges probe: file section subrange FAIL\n");
            failed = 1;
        }
    } else {
        write_text("mprotect ranges probe: file section subrange FAIL\n");
        failed = 1;
    }

    /* A range spanning part of section 1, the anonymous view gap, and part
     * of section 2: multiple tracked mappings and an unmanaged gap. */
    u64 span_start = SEC_ADDR1 + 0x30000;
    u64 span_len = (SEC_ADDR2 + 0x10000) - span_start;
    if (probe_mprotect(span_start, span_len, PROT_READ_WRITE)) {
        volatile unsigned char *p = (volatile unsigned char *)span_start;
        volatile unsigned char *gap =
            (volatile unsigned char *)(VIEW_BASE + 0x70000);
        volatile unsigned char *s2 =
            (volatile unsigned char *)(SEC_ADDR2 + 0x8000);
        p[0] = 0x31;
        gap[0] = 0x32;
        s2[0] = 0x33;
        if (p[0] == 0x31 && gap[0] == 0x32 && s2[0] == 0x33)
            write_text("mprotect ranges probe: section/view/section span PASS\n");
        else {
            write_text("mprotect ranges probe: section/view/section span FAIL\n");
            failed = 1;
        }
    } else {
        write_text("mprotect ranges probe: section/view/section span FAIL\n");
        failed = 1;
    }

    /* Lazy reservation with a committed middle page; protect across both. */
    long lazy1 = syscall6(9, LAZY_BASE1, 0x40000, PROT_NONE,
                          MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE,
                          -1, 0);
    long committed1 = syscall6(9, LAZY_BASE1 + 0x10000, 0x2000,
                               PROT_READ_WRITE,
                               MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (lazy1 == (long)LAZY_BASE1 &&
        committed1 == (long)(LAZY_BASE1 + 0x10000)) {
        write_text("mprotect ranges probe: lazy reservation map PASS\n");
    } else {
        write_text("mprotect ranges probe: lazy reservation map FAIL\n");
        failed = 1;
    }
    if (probe_mprotect(LAZY_BASE1 + 0x8000, 0x18000, PROT_READ_WRITE)) {
        volatile unsigned char *p =
            (volatile unsigned char *)(LAZY_BASE1 + 0x9000);
        volatile unsigned char *c =
            (volatile unsigned char *)(LAZY_BASE1 + 0x11000);
        volatile unsigned char *q =
            (volatile unsigned char *)(LAZY_BASE1 + 0x19000);
        p[0] = 0x41;
        c[0] = 0x42;
        q[0] = 0x43;
        if (p[0] == 0x41 && c[0] == 0x42 && q[0] == 0x43)
            write_text("mprotect ranges probe: lazy+committed span PASS\n");
        else {
            write_text("mprotect ranges probe: lazy+committed span FAIL\n");
            failed = 1;
        }
    } else {
        write_text("mprotect ranges probe: lazy+committed span FAIL\n");
        failed = 1;
    }

    /* PROT_NONE over a range spanning an unmaterialized lazy reservation and
     * a committed page, then restore and write. */
    long lazy2 = syscall6(9, LAZY_BASE2, 0x20000, PROT_NONE,
                          MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE,
                          -1, 0);
    long committed2 = syscall6(9, LAZY_BASE2 + 0x10000, 0x1000,
                               PROT_READ_WRITE,
                               MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (lazy2 == (long)LAZY_BASE2 &&
        committed2 == (long)(LAZY_BASE2 + 0x10000) &&
        probe_mprotect(LAZY_BASE2 + 0x8000, 0x10000, PROT_NONE) &&
        probe_mprotect(LAZY_BASE2 + 0x8000, 0x10000, PROT_READ_WRITE)) {
        volatile unsigned char *p =
            (volatile unsigned char *)(LAZY_BASE2 + 0x9000);
        volatile unsigned char *c =
            (volatile unsigned char *)(LAZY_BASE2 + 0x11000);
        p[0] = 0x51;
        c[0] = 0x52;
        if (p[0] == 0x51 && c[0] == 0x52)
            write_text("mprotect ranges probe: lazy PROT_NONE span PASS\n");
        else {
            write_text("mprotect ranges probe: lazy PROT_NONE span FAIL\n");
            failed = 1;
        }
    } else {
        write_text("mprotect ranges probe: lazy PROT_NONE span FAIL\n");
        failed = 1;
    }

    /* A page in the unmanaged ELF image must remain protectable. */
    u64 anchor = ((u64)&probe_elf_anchor[0]) & ~0xfffUL;
    if (probe_mprotect(anchor, 4096, PROT_READ_WRITE)) {
        volatile unsigned char *p = (volatile unsigned char *)anchor;
        p[0] = 0x5a;
        if (p[0] == 0x5a) {
            write_text("mprotect ranges probe: ELF page protect PASS\n");
        } else {
            write_text("mprotect ranges probe: ELF page protect FAIL\n");
            failed = 1;
        }
        (void)syscall3(10, (long)anchor, 4096, PROT_READ);
    } else {
        write_text("mprotect ranges probe: ELF page protect FAIL\n");
        failed = 1;
    }

    /* A writable file-shared mapping must allow a write protection change. */
    long shared_fd = syscall2(319, (long)"mprotect-shared", 0);
    int shared_ok =
        shared_fd >= 0 && syscall3(77, shared_fd, 0x4000, 0) == 0;
    long shared_map = shared_ok
        ? syscall6(9, SHARED_BASE, 0x4000, PROT_READ,
                   MAP_SHARED | MAP_FIXED, shared_fd, 0)
        : -1;
    if (shared_ok && shared_map == (long)SHARED_BASE &&
        probe_mprotect(SHARED_BASE, 0x4000, PROT_READ_WRITE)) {
        volatile unsigned char *p = (volatile unsigned char *)SHARED_BASE;
        p[0] = 0x61;
        if (p[0] == 0x61)
            write_text("mprotect ranges probe: file-shared writable protect PASS\n");
        else {
            write_text("mprotect ranges probe: file-shared writable protect FAIL\n");
            failed = 1;
        }
    } else {
        write_text("mprotect ranges probe: file-shared writable protect FAIL\n");
        failed = 1;
    }

    /* Cross-CPU shootdown: a worker pinned to CPU1 reads CROSS_BASE while it
     * is read-only, the main thread on CPU0 changes it to read-write, then the
     * worker writes it. The read-only TLB entry on CPU1 must be shot down. */
    int main_pinned = pin_cpu(0);
    if (!main_pinned) {
        write_text("mprotect ranges probe: CPU0 affinity FAIL\n");
        failed = 1;
    }
    long cross_map = (file_ok && main_pinned)
        ? syscall6(9, CROSS_BASE, 0x1000, PROT_READ,
                   MAP_FIXED | MAP_PRIVATE, file, 0)
        : -1;
    if (file_ok && main_pinned && cross_map == (long)CROSS_BASE) {
        __atomic_store_n(&worker_ready, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&worker_go_read, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&worker_read_done, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&worker_go_write, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&worker_done, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&worker_error, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&worker_write_ok, 0, __ATOMIC_RELAXED);
        long worker = start_worker_thread();
        int ready = worker > 0;
        if (ready) ready = wait_flag_yield(&worker_ready, 1000000);
        if (ready) {
            __atomic_store_n(&worker_go_read, 1, __ATOMIC_RELEASE);
            ready = wait_flag(&worker_read_done, 500000000);
        }
        int protected = ready &&
            probe_mprotect(CROSS_BASE, 0x1000, PROT_READ_WRITE);
        if (protected) {
            __atomic_store_n(&worker_go_write, 1, __ATOMIC_RELEASE);
            int done = wait_flag(&worker_done, 500000000);
            if (done &&
                !__atomic_load_n(&worker_error, __ATOMIC_ACQUIRE) &&
                __atomic_load_n(&worker_write_ok, __ATOMIC_ACQUIRE) &&
                ((volatile unsigned char *)CROSS_BASE)[0] == 0x77) {
                write_text("mprotect ranges probe: cross-CPU shootdown PASS\n");
            } else {
                write_text("mprotect ranges probe: cross-CPU shootdown FAIL\n");
                failed = 1;
            }
        } else {
            /* Release a worker that may still be waiting for either phase. */
            __atomic_store_n(&worker_go_read, 1, __ATOMIC_RELEASE);
            __atomic_store_n(&worker_go_write, 1, __ATOMIC_RELEASE);
            write_text("mprotect ranges probe: cross-CPU shootdown FAIL\n");
            failed = 1;
        }
    } else {
        write_text("mprotect ranges probe: cross-CPU shootdown FAIL\n");
        failed = 1;
    }

    /* Same-CPU stale translation with a private-anonymous mapping. This path
     * does not emit the image/LAZY mprotect diagnostic logs, so it cannot be
     * masked by console-UART activity inside the protect syscall. */
    long anon_map = syscall6(9, ANON_TLB_BASE, 0x40000, PROT_READ_WRITE,
                             MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (anon_map == (long)ANON_TLB_BASE) {
        int anon_failed = 0;
        for (u64 offset = 0; offset < 0x40000; offset += 0x2000) {
            volatile unsigned char *page =
                (volatile unsigned char *)(ANON_TLB_BASE + offset);
            if (!probe_mprotect(ANON_TLB_BASE + offset, 0x2000, PROT_READ)) {
                anon_failed = 1;
                break;
            }
            unsigned char before = page[0];
            __asm__ volatile("mfence" ::: "memory");
            if (before == 0xed) anon_failed = 1;
            if (anon_failed ||
                !probe_mprotect(ANON_TLB_BASE + offset, 0x2000,
                                PROT_READ_WRITE)) {
                anon_failed = 1;
                break;
            }
            page[0] = 0x73;
            if (page[0] != 0x73) {
                anon_failed = 1;
                break;
            }
        }
        if (!anon_failed)
            write_text("mprotect ranges probe: local TLB anonymous PASS\n");
        else {
            write_text("mprotect ranges probe: local TLB anonymous FAIL\n");
            failed = 1;
        }
    } else {
        write_text("mprotect ranges probe: local TLB anonymous FAIL\n");
        failed = 1;
    }

    /* Same-CPU stale translation: repeatedly read a fresh read-only page,
     * mprotect it writable, and write immediately on the same thread/CPU.
     * Fresh pages keep a stale writable translation from an earlier iteration
     * from masking the read-only entry; 64 pages also tolerate an incidental
     * timer preemption that would reload CR3. */
    long tlb_map = file_ok
        ? syscall6(9, TLB_BASE, 0x40000, PROT_READ_WRITE,
                   MAP_FIXED | MAP_PRIVATE, file, 0)
        : -1;
    if (file_ok && tlb_map == (long)TLB_BASE) {
        int tlb_failed = 0;
        for (u64 offset = 0; offset < 0x40000; offset += 0x2000) {
            volatile unsigned char *page =
                (volatile unsigned char *)(TLB_BASE + offset);
            /* Mirror Wine's image path: map RW, protect RO, read the page,
             * then protect RW again and write. The page is untouched until
             * after the RO protect, so the read must establish a fresh RO
             * TLB entry even if the initial mmap protection were wrong.
             * Use the same 8 KiB protected span and high address shape as
             * Wine's kernel32 IAT protection. */
            if (!probe_mprotect(TLB_BASE + offset, 0x2000, PROT_READ)) {
                tlb_failed = 1;
                break;
            }
            unsigned char before = page[0];
            __asm__ volatile("mfence" ::: "memory");
            if (before == 0xed) tlb_failed = 1;
            if (tlb_failed ||
                !probe_mprotect(TLB_BASE + offset, 0x2000,
                                PROT_READ_WRITE)) {
                tlb_failed = 1;
                break;
            }
            page[0] = 0x73;
            if (page[0] != 0x73) {
                tlb_failed = 1;
                break;
            }
        }
        if (!tlb_failed)
            write_text("mprotect ranges probe: local TLB read/protect/write PASS\n");
        else {
            write_text("mprotect ranges probe: local TLB read/protect/write FAIL\n");
            failed = 1;
        }
    } else {
        write_text("mprotect ranges probe: local TLB read/protect/write FAIL\n");
        failed = 1;
    }

    if (file >= 0) syscall1(3, file);
    if (shared_fd >= 0) syscall1(3, shared_fd);
    if (!failed) write_text("mprotect ranges probe: PASS\n");
    else write_text("mprotect ranges probe: FAIL\n");
    syscall1(231, failed ? 1 : 0);
    for (;;) {}
}

