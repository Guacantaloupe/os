/*
 * Freestanding static-PIE loader-layout probe.
 *
 * Wine's x86-64 wine-preloader is a static PIE. Linux places static PIEs well
 * outside Windows' low-address ranges; the OS loader now does the same so the
 * preloader can reserve 0x110000-0x68000000 for Windows/WoW64. This probe has
 * no interpreter or libc dependency: it verifies its own static-PIE image is
 * above 4 GiB and then performs the preloader's exact MAP_FIXED PROT_NONE
 * reservation for that low range.
 */
typedef unsigned long u64;

static long syscall1(long number, long a1) {
    long result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"(number), "D"(a1)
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

__attribute__((force_align_arg_pointer)) void _start(void) {
    int failed = 0;
    unsigned long self = (unsigned long)&_start;

    if (self > 0x100000000UL && self < 0x7ff000000000UL) {
        write_text("static pie layout probe: base high PASS\n");
    } else {
        write_text("static pie layout probe: base high FAIL\n");
        failed = 1;
    }

    /* Same flags/ranges as loader/preloader.c on x86-64:
     * wld_mmap(0x110000, 0x67ef0000, PROT_NONE,
     *          MAP_FIXED|MAP_PRIVATE|MAP_ANON|MAP_NORESERVE, -1, 0). */
    long result = syscall6(9, 0x110000L, 0x67ef0000L, 0,
                           0x10L | 0x02L | 0x20L | 0x4000L, -1, 0);
    if (result == 0x110000L) {
        write_text("static pie layout probe: wine low reservation PASS\n");
        if (syscall3(11, 0x110000L, 0x67ef0000L, 0) != 0) {
            write_text("static pie layout probe: wine low unmap FAIL\n");
            failed = 1;
        }
    } else {
        write_text("static pie layout probe: wine low reservation FAIL\n");
        failed = 1;
    }

    if (!failed) write_text("static pie layout probe: PASS\n");
    else write_text("static pie layout probe: FAIL\n");
    syscall1(60, failed ? 1 : 0);
    for (;;) {}
}
