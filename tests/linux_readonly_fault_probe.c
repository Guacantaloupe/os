/* Diagnostics-only probe: confirm that an mprotect(PROT_READ) page really
 * faults on a user write, and that a prior read establishes the translation. */
typedef unsigned long u64;

#define PROT_READ 1L
#define PROT_WRITE 2L
#define PROT_READ_WRITE (PROT_READ | PROT_WRITE)
#define MAP_PRIVATE 2L
#define MAP_FIXED 0x10L

static long syscall1(long n, long a1) {
    long r;
    __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a1)
                     : "rcx", "r11", "memory");
    return r;
}
static long syscall2(long n, long a1, long a2) {
    long r;
    __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a1), "S"(a2)
                     : "rcx", "r11", "memory");
    return r;
}
static long syscall3(long n, long a1, long a2, long a3) {
    long r;
    __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a1), "S"(a2), "d"(a3)
                     : "rcx", "r11", "memory");
    return r;
}
static long syscall6(long n, long a1, long a2, long a3, long a4, long a5,
                     long a6) {
    long r;
    register long r10 __asm__("r10") = a4;
    register long r8 __asm__("r8") = a5;
    register long r9 __asm__("r9") = a6;
    __asm__ volatile("syscall"
                     : "=a"(r)
                     : "a"(n), "D"(a1), "S"(a2), "d"(a3), "r"(r10),
                       "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return r;
}
static void say(const char *s) {
    long n = 0;
    while (s[n]) n++;
    syscall3(1, 1, (long)s, n);
}

__attribute__((force_align_arg_pointer, used)) void _start(void) {
    say("readonly fault probe: start\n");
    long fd = syscall2(319, (long)"readonly-probe", 0);
    if (fd < 0 || syscall3(77, fd, 0x1000, 0) != 0) {
        say("readonly fault probe: file setup FAIL\n");
        syscall1(231, 1);
    }
    long map = syscall6(9, 0x20000000, 0x1000, PROT_READ_WRITE,
                        MAP_FIXED | MAP_PRIVATE, fd, 0);
    if (map != 0x20000000 ||
        syscall3(10, 0x20000000, 0x1000, PROT_READ) != 0) {
        say("readonly fault probe: map/protect FAIL\n");
        syscall1(231, 1);
    }
    volatile unsigned char *page = (volatile unsigned char *)0x20000000;
    unsigned char value = page[0];
    __asm__ volatile("mfence" ::: "memory");
    if (value != 0) {
        say("readonly fault probe: unexpected page value\n");
        syscall1(231, 1);
    }
    say("readonly fault probe: read done, writing\n");
    page[0] = 0x5a; /* Expected to raise a user page fault. */
    say("readonly fault probe: UNEXPECTED WRITE SUCCEEDED\n");
    syscall1(231, 1);
    for (;;) {}
}
