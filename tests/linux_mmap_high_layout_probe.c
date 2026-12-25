/*
 * Freestanding static-PIE high-address mmap layout probe.
 *
 * Recreates Wine's x86-64 preloader high reservation
 *   0x7ffffe000000-0x7fffffff0000
 * and commits/merges subranges there with MAP_FIXED. It also checks that
 * fixed mappings above the 47-bit user top and over unmapped-by-mmap kernel
 * mappings (ELF image / stack) are rejected, without replacing them.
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
#define MAP_FIXED_NOREPLACE 0x100000L
#define ERR_EINVAL 22L
#define ERR_EEXIST 17L
#define ERR_ENOMEM 12L

#define HIGH_BASE 0x7ffffe000000UL
#define HIGH_SIZE 0x01ff0000UL
#define HIGH_COMMIT 0x7ffffe7f0000UL
#define HIGH_MPROTECT 0x7ffffe400000UL
#define HIGH_FILE 0x7ffffe200000UL
#define USER_MAP_TOP 0x800000000000UL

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

static long probe_mmap(u64 address, u64 length, long prot, long flags) {
    return syscall6(9, (long)address, (long)length, prot, flags, -1, 0);
}

static void probe_munmap(u64 address, u64 length) {
    (void)syscall3(11, (long)address, (long)length, 0);
}

static const volatile unsigned char probe_elf_anchor[16384]
    __attribute__((aligned(4096), used)) = {1};

__attribute__((force_align_arg_pointer)) void _start(void) {
    int failed = 0;
    volatile unsigned char probe_stack_anchor[65536];

    /* Keep the stack anchor live and use a middle page so an erroneous fixed
     * mapping over it cannot corrupt the active frame. */
    probe_stack_anchor[0] = 1;
    probe_stack_anchor[32768] = 2;
    u64 stack_page = ((u64)&probe_stack_anchor[32768]) & ~0xfffUL;
    u64 elf_page = ((u64)&probe_elf_anchor[0]) & ~0xfffUL;

    write_text("mmap high layout probe: starting\n");

    /* Wine preloader's exact high reservation. */
    long high = probe_mmap(HIGH_BASE, HIGH_SIZE, PROT_NONE,
                           MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS |
                               MAP_NORESERVE);
    if (high == (long)HIGH_BASE) {
        write_text("mmap high layout probe: high reservation PASS\n");
    } else {
        write_text("mmap high layout probe: high reservation FAIL\n");
        failed = 1;
    }

    /* A high MAP_FIXED_NOREPLACE inside the tracked reservation must report
     * EEXIST even though lazy reservations have no page tables. */
    long high_noreplace = probe_mmap(HIGH_COMMIT, 4096, PROT_READ_WRITE,
                                     MAP_PRIVATE | MAP_ANONYMOUS |
                                         MAP_FIXED_NOREPLACE);
    if (high_noreplace == -ERR_EEXIST) {
        write_text("mmap high layout probe: high noreplace EEXIST PASS\n");
    } else {
        write_text("mmap high layout probe: high noreplace EEXIST FAIL\n");
        failed = 1;
    }

    /* mprotect must materialize a subrange of a high lazy reservation and
     * leave the rest of it tracked. */
    long mprot = syscall3(10, (long)HIGH_MPROTECT, 8192, PROT_READ_WRITE);
    if (mprot == 0) {
        volatile unsigned char *mp =
            (volatile unsigned char *)HIGH_MPROTECT;
        mp[0] = 0x5a;
        mp[4096] = 0xa5;
        if (mp[0] == 0x5a && mp[4096] == 0xa5) {
            write_text("mmap high layout probe: high mprotect PASS\n");
        } else {
            write_text("mmap high layout probe: high mprotect FAIL\n");
            failed = 1;
        }
    } else {
        write_text("mmap high layout probe: high mprotect FAIL\n");
        failed = 1;
    }

    /* File-backed shared regions inside the high reservation must behave like
     * ordinary tracked mappings: MAP_FIXED may replace/split them, preserving
     * the backing file and offsets for the remaining fragments. */
    long memfd = syscall2(319, (long)"mmap-layout", 0);
    int file_ok = memfd >= 0;
    if (file_ok && syscall3(77, memfd, 3 * 4096, 0) != 0) file_ok = 0;
    volatile unsigned char *fp = (volatile unsigned char *)HIGH_FILE;
    if (file_ok &&
        syscall6(9, (long)HIGH_FILE, 3 * 4096, PROT_READ_WRITE,
                 MAP_SHARED | MAP_FIXED, memfd, 0) != (long)HIGH_FILE)
        file_ok = 0;
    if (file_ok) {
        fp[0] = 0x11;
        fp[4096] = 0x22;
        fp[8192] = 0x33;
        if (fp[0] != 0x11 || fp[4096] != 0x22 || fp[8192] != 0x33)
            file_ok = 0;
    }
    if (file_ok) {
        write_text("mmap high layout probe: file-shared high map PASS\n");
    } else {
        write_text("mmap high layout probe: file-shared high map FAIL\n");
        failed = 1;
    }
    long mid = file_ok
        ? probe_mmap(HIGH_FILE + 4096, 4096, PROT_READ_WRITE,
                     MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS)
        : -1;
    if (file_ok && mid == (long)(HIGH_FILE + 4096)) {
        fp[4096] = 0x44;
        if (fp[0] == 0x11 && fp[4096] == 0x44 && fp[8192] == 0x33) {
            write_text("mmap high layout probe: file-shared split retain PASS\n");
        } else {
            write_text("mmap high layout probe: file-shared split retain FAIL\n");
            failed = 1;
        }
    } else {
        write_text("mmap high layout probe: file-shared split retain FAIL\n");
        failed = 1;
    }
    long mr1 = file_ok
        ? probe_mmap(HIGH_FILE, 8192, PROT_READ_WRITE,
                     MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS)
        : -1;
    if (file_ok && mr1 == (long)HIGH_FILE) {
        write_text("mmap high layout probe: file-shared multi-region A PASS\n");
    } else {
        write_text("mmap high layout probe: file-shared multi-region A FAIL\n");
        failed = 1;
    }
    long mr2 = file_ok
        ? probe_mmap(HIGH_FILE + 4096, 8192, PROT_READ_WRITE,
                     MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS)
        : -1;
    if (file_ok && mr2 == (long)(HIGH_FILE + 4096)) {
        write_text("mmap high layout probe: file-shared multi-region B PASS\n");
    } else {
        write_text("mmap high layout probe: file-shared multi-region B FAIL\n");
        failed = 1;
    }
    if (memfd >= 0) syscall1(3, memfd);

    /* First commit a 4 KiB lazy subrange inside the reservation. */
    long lazy = probe_mmap(HIGH_COMMIT, 4096, PROT_NONE,
                           MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS |
                               MAP_NORESERVE);
    if (lazy == (long)HIGH_COMMIT) {
        write_text("mmap high layout probe: 4k lazy subrange PASS\n");
    } else {
        write_text("mmap high layout probe: 4k lazy subrange FAIL\n");
        failed = 1;
    }

    /* Commit a larger private mapping over the 4 KiB subrange and the
     * adjacent reservation (multi-region MAP_FIXED replacement). */
    long commit = probe_mmap(HIGH_COMMIT, 0x144000UL, PROT_READ_WRITE,
                             MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS);
    if (commit == (long)HIGH_COMMIT) {
        write_text("mmap high layout probe: 1327104 commit-over-split PASS\n");
    } else {
        write_text("mmap high layout probe: 1327104 commit-over-split FAIL\n");
        failed = 1;
    }

    /* Same address, larger size: overlaps the committed region and the
     * remaining lazy reservation. */
    long grow = probe_mmap(HIGH_COMMIT, 0x180000UL, PROT_READ_WRITE,
                           MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS);
    if (grow == (long)HIGH_COMMIT) {
        write_text("mmap high layout probe: 1572864 multi-region PASS\n");
    } else {
        write_text("mmap high layout probe: 1572864 multi-region FAIL\n");
        failed = 1;
    }

    /* The last page below the 47-bit user top is a legitimate fixed mapping. */
    long top_page = probe_mmap(USER_MAP_TOP - 4096UL, 4096, PROT_READ_WRITE,
                               MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS);
    if (top_page == (long)(USER_MAP_TOP - 4096UL)) {
        write_text("mmap high layout probe: top page fixed PASS\n");
    } else {
        write_text("mmap high layout probe: top page fixed FAIL\n");
        failed = 1;
    }

    /* At/above the 47-bit top must be rejected. */
    long above = probe_mmap(USER_MAP_TOP, 4096, PROT_READ_WRITE,
                            MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS);
    if (above == -ERR_EINVAL || above == -ERR_ENOMEM) {
        write_text("mmap high layout probe: above-top rejection PASS\n");
    } else {
        write_text("mmap high layout probe: above-top rejection FAIL\n");
        failed = 1;
    }

    /* ELF-image page: MAP_FIXED_NOREPLACE must report EEXIST, and a lazy
     * MAP_FIXED reservation must be rejected rather than covering the image. */
    long elf_noreplace = probe_mmap(elf_page, 4096, PROT_READ_WRITE,
                                    MAP_PRIVATE | MAP_ANONYMOUS |
                                        MAP_FIXED_NOREPLACE);
    if (elf_noreplace == -ERR_EEXIST) {
        write_text("mmap high layout probe: ELF noreplace EEXIST PASS\n");
    } else {
        write_text("mmap high layout probe: ELF noreplace EEXIST FAIL\n");
        failed = 1;
    }
    long elf_lazy = probe_mmap(elf_page, 4096, PROT_NONE,
                               MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS |
                                   MAP_NORESERVE);
    if (elf_lazy == -ERR_EINVAL) {
        write_text("mmap high layout probe: ELF lazy-cover rejection PASS\n");
    } else {
        write_text("mmap high layout probe: ELF lazy-cover rejection FAIL\n");
        failed = 1;
    }
    long elf_fixed = probe_mmap(elf_page, 4096, PROT_READ_WRITE,
                                MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS);
    if (elf_fixed < 0) {
        write_text("mmap high layout probe: ELF fixed-cover rejection PASS\n");
    } else {
        write_text("mmap high layout probe: ELF fixed-cover rejection FAIL\n");
        failed = 1;
    }

    /* Stack page: same expectations for an unmanaged VMM mapping. */
    long stack_noreplace = probe_mmap(stack_page, 4096, PROT_READ_WRITE,
                                      MAP_PRIVATE | MAP_ANONYMOUS |
                                          MAP_FIXED_NOREPLACE);
    if (stack_noreplace == -ERR_EEXIST) {
        write_text("mmap high layout probe: stack noreplace EEXIST PASS\n");
    } else {
        write_text("mmap high layout probe: stack noreplace EEXIST FAIL\n");
        failed = 1;
    }
    long stack_lazy = probe_mmap(stack_page, 4096, PROT_NONE,
                                 MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS |
                                     MAP_NORESERVE);
    if (stack_lazy == -ERR_EINVAL) {
        write_text("mmap high layout probe: stack lazy-cover rejection PASS\n");
    } else {
        write_text("mmap high layout probe: stack lazy-cover rejection FAIL\n");
        failed = 1;
    }

    /* Clean up the high mappings we created. */
    probe_munmap(HIGH_BASE, HIGH_SIZE);
    probe_munmap(USER_MAP_TOP - 4096UL, 4096);

    if (!failed) write_text("mmap high layout probe: PASS\n");
    else write_text("mmap high layout probe: FAIL\n");
    syscall1(60, failed ? 1 : 0);
    for (;;) {}
}
