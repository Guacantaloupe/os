#ifndef KERNEL_ABI_LINUX_SIGNAL_X86_64_H
#define KERNEL_ABI_LINUX_SIGNAL_X86_64_H

#include <stdint.h>

/* Linux x86-64 signal ABI structures shared by the syscall layer and the
 * per-thread signal state. The layouts below are the user-visible Linux
 * kernel layouts, not glibc's extended ucontext_t. */

#define LINUX_X86_64_NSIG 65U
#define LINUX_X86_64_SIGSET_BYTES 8U

#define LINUX_X86_64_SA_NOCLDSTOP 0x00000001U
#define LINUX_X86_64_SA_NOCLDWAIT 0x00000002U
#define LINUX_X86_64_SA_SIGINFO 0x00000004U
#define LINUX_X86_64_SA_RESTORER 0x04000000U
#define LINUX_X86_64_SA_ONSTACK 0x08000000U
#define LINUX_X86_64_SA_RESTART 0x10000000U
#define LINUX_X86_64_SA_NODEFER 0x40000000U
#define LINUX_X86_64_SA_RESETHAND 0x80000000U
#define LINUX_X86_64_SA_SUPPORTED \
    (LINUX_X86_64_SA_NOCLDSTOP | LINUX_X86_64_SA_NOCLDWAIT | \
     LINUX_X86_64_SA_SIGINFO | LINUX_X86_64_SA_RESTORER | \
     LINUX_X86_64_SA_ONSTACK | LINUX_X86_64_SA_RESTART | \
     LINUX_X86_64_SA_NODEFER | LINUX_X86_64_SA_RESETHAND)

#define LINUX_X86_64_SS_ONSTACK 1
#define LINUX_X86_64_SS_DISABLE 2
#define LINUX_X86_64_SS_AUTODISARM 0x80000000U

#define LINUX_X86_64_UC_FP_XSTATE 0x1
#define LINUX_X86_64_UC_SIGCONTEXT_SS 0x2
#define LINUX_X86_64_UC_STRICT_RESTORE_SS 0x4

#define LINUX_X86_64_RFLAGS_DF 0x0000000000000400ULL
#define LINUX_X86_64_RFLAGS_TF 0x0000000000000100ULL
#define LINUX_X86_64_RFLAGS_RF 0x0000000000010000ULL
#define LINUX_X86_64_USER_CS 0x33U
#define LINUX_X86_64_USER32_CS 0x23U
#define LINUX_X86_64_USER_SS 0x2BU

/* Linux si_code values used by the first x86-64 handler slice. */
#define LINUX_X86_64_SI_USER 0
#define LINUX_X86_64_SI_KERNEL 0x80
#define LINUX_X86_64_SI_TKILL (-6)
#define LINUX_X86_64_SEGV_MAPERR 1
#define LINUX_X86_64_SEGV_ACCERR 2
#define LINUX_X86_64_ILL_ILLOPC 1
#define LINUX_X86_64_ILL_ILLOPN 2
#define LINUX_X86_64_FPE_INTDIV 1
#define LINUX_X86_64_FPE_INTOVF 2
#define LINUX_X86_64_FPE_FLTDIV 3
#define LINUX_X86_64_FPE_FLTINV 7
#define LINUX_X86_64_BUS_ADRALN 1
#define LINUX_X86_64_BUS_ADRERR 2
#define LINUX_X86_64_TRAP_BRKPT 1
#define LINUX_X86_64_TRAP_TRACE 2
#define LINUX_X86_64_CLD_EXITED 1
#define LINUX_X86_64_CLD_KILLED 2
#define LINUX_X86_64_CLD_DUMPED 3

typedef struct {
    uint64_t handler;
    uint64_t flags;
    uint64_t restorer;
    uint64_t mask;
} linux_x86_64_sigaction_t;

typedef struct {
    uint64_t sp;
    int32_t flags;
    uint32_t reserved;
    uint64_t size;
} linux_x86_64_stack_t;
_Static_assert(sizeof(linux_x86_64_stack_t) == 24,
               "Linux x86-64 stack_t layout");

typedef struct {
    uint64_t r8, r9, r10, r11, r12, r13, r14, r15;
    uint64_t rdi, rsi, rbp, rbx, rdx, rax, rcx, rsp, rip, rflags;
    uint16_t cs, gs, fs, ss;
    uint64_t err, trapno, oldmask, cr2;
    uint64_t fpstate;
    uint64_t reserved1[8];
} linux_x86_64_sigcontext_t;
_Static_assert(sizeof(linux_x86_64_sigcontext_t) == 256,
               "Linux x86-64 sigcontext layout");

typedef struct {
    uint64_t flags;
    uint64_t link;
    linux_x86_64_stack_t stack;
    linux_x86_64_sigcontext_t mcontext;
    uint64_t sigmask;
} linux_x86_64_ucontext_t;
_Static_assert(sizeof(linux_x86_64_ucontext_t) == 304,
               "Linux x86-64 ucontext layout");

typedef struct {
    int32_t signo;
    int32_t errno_value;
    int32_t code;
    int32_t reserved0;
    union {
        struct {
            int32_t pid;
            uint32_t uid;
        } kill;
        struct {
            int32_t pid;
            uint32_t uid;
            int32_t status;
            int32_t reserved1;
            uint64_t utime;
            uint64_t stime;
        } child;
        struct {
            uint64_t address;
            uint32_t trapno;
            uint32_t reserved2;
        } fault;
        uint64_t raw[14];
    } fields;
} linux_x86_64_siginfo_t;
_Static_assert(sizeof(linux_x86_64_siginfo_t) == 128,
               "Linux x86-64 siginfo layout");

typedef struct {
    uint64_t pretcode;
    linux_x86_64_ucontext_t context;
    linux_x86_64_siginfo_t info;
} linux_x86_64_rt_sigframe_t;
_Static_assert(sizeof(linux_x86_64_rt_sigframe_t) == 440,
               "Linux x86-64 rt_sigframe layout");

/* Register context consumed by the x86-64 user-entry assembly helper. */
typedef struct {
    uint64_t rax, rbx, rcx, rdx, rsi, rdi, rbp;
    uint64_t r8, r9, r10, r11, r12, r13, r14, r15;
    uint64_t rsp, rip, rflags;
    /* Interrupted user selectors. The handler is entered with CS=0x33 and
     * SS/DS=0x2b; the rt_sigreturn path restores either 64-bit (0x33) or
     * compatibility-mode (0x23) CS and the FS/GS selectors. */
    uint64_t cs, ss, fs, gs;
} linux_x86_64_user_context_t;
_Static_assert(sizeof(linux_x86_64_user_context_t) == 176,
               "Linux x86-64 user context layout");

/* Stack image built by the x86-64 user-exception entry wrappers. */
typedef struct {
    uint64_t rax, rbx, rcx, rdx, rsi, rdi, rbp;
    uint64_t r8, r9, r10, r11, r12, r13, r14, r15;
    uint64_t vector;
    uint64_t error;
    uint64_t rip, cs, rflags, rsp, ss;
} linux_x86_64_exception_frame_t;
_Static_assert(sizeof(linux_x86_64_exception_frame_t) == 176,
               "x86-64 user exception frame assembly ABI");

#endif
