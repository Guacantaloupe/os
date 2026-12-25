#ifndef KERNEL_X86_COMPAT_H
#define KERNEL_X86_COMPAT_H

#include <stdint.h>

/* Full register state captured by x86_compat_int80_entry in syscall_entry.S.
 * The entry runs in 64-bit mode, pushes general registers, and passes this
 * frame to x86_compat_int80_dispatch. Hardware frame fields (rip..ss) follow
 * the pushed general registers. */
typedef struct x86_compat_syscall_frame {
    uint64_t rax, rbx, rcx, rdx, rsi, rdi, rbp;
    uint64_t r8, r9, r10, r11, r12, r13, r14, r15;
    uint64_t rip, cs, rflags, rsp, ss;
} x86_compat_syscall_frame_t;

/* Handle int 0x80 from user mode (i386 Linux syscall ABI), for both 32-bit
 * callers (CS=0x23) and 64-bit callers that use a low 32-bit stack (CS=0x33,
 * as Wine's new WoW64 alloc_fs_sel does). The dispatcher updates frame->rax
 * with the result; the assembly entry restores every register and IRETQs to
 * the recorded frame. Implemented: getpid, exit, modify_ldt, set_thread_area
 * and get_thread_area (GDT TLS slots 12..14). */
void x86_compat_int80_dispatch(x86_compat_syscall_frame_t *frame);

struct thread;
/* Complete a queued signal after an int 0x80 syscall; enters a 64-bit handler
 * or terminates the group and therefore may not return. */
void linux_x86_64_compat_int80_complete(struct thread *thread,
                                         x86_compat_syscall_frame_t *frame);

/* Ring-3 compatibility tests. Phase 1 enters a low-address 32-bit code page
 * through iretq, executes 32-bit instructions, checks int 0x80/getpid round
 * trip, set_thread_area FS TLS and selector/flag preservation, and exits.
 * Phase 2 runs a 64-bit user thread exercising arch_prctl(ARCH_SET_GS/
 * ARCH_GET_GS) and SYSRET with the new selectors. Panics on failure and logs
 * PASS on success. */
void x86_compat_selftest(void);

#endif
