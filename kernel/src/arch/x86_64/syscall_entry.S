/* syscall entry: switch off the user stack, call the C dispatcher,
 * sysret back. RCX = user RIP, R11 = user RFLAGS (clobbered by syscall).
 * Args: rax=num, rdi/rsi/rdx/r10/r8/r9 = a1..a6.
 *
 * ABI contract: only rax (return value), rcx and r11 may differ after
 * sysret. All argument registers are saved and restored here.
 * SFMASK masks IF on entry; the dispatcher runs with interrupts off.
 *
 * The user stack pointer is saved in the CURRENT THREAD (offset 32), not
 * in per-CPU scratch: a thread that blocks and migrates to another CPU
 * inside a syscall must still sysret to its own stack. The kernel stack
 * comes from per-CPU scratch (gs:16), which the scheduler keeps current
 * for the running thread on this CPU. gs:8 is a scratch slot used to
 * preserve rax across the address computations (entry: the syscall
 * number; exit: the return value). */

    .intel_syntax noprefix
    .text
    .globl syscall_entry
syscall_entry:
    .att_syntax
    swapgs                  /* user GS may be null or user-controlled */
    movq %rax, %gs:8        /* stash syscall number */
    movq %gs:0, %rax        /* percpu */
    movq 56(%rax), %rax     /* percpu->current */
    movq %rsp, 32(%rax)     /* thread->syscall_rsp = user rsp */
    movq %gs:16, %rsp       /* switch to the thread's kernel stack */
    movq %gs:8, %rax        /* restore syscall number */
    .intel_syntax noprefix
    cld                     /* do not inherit user DF in kernel C code */

    push rcx            /* user rip */
    push r11            /* user rflags */
    push rdi
    push rsi
    push rdx
    push r10
    push r8
    push r9
    /* Preserve the callee-saved user registers for a possible Linux clone. */
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15

    /* The seventh C argument (a6) is stack-passed. Reserve 16 bytes to keep
     * the SysV call-site alignment and copy the user's r9 value there. */
    mov rax, [rsp + 48] /* saved user r9 */
    sub rsp, 16
    mov [rsp], rax
    lea rax, [rsp + 16] /* saved raw user register block */
    mov [rsp + 8], rax
    mov rax, qword ptr gs:[8] /* syscall number */

    /* shuffle into C calling convention:
     * dispatch(n=rdi, a1=rsi, a2=rdx, a3=rcx, a4=r8, a5=r9, a6=stack) */
    mov r9, r8          /* a5 */
    mov r8, r10         /* a4 */
    mov rcx, rdx        /* a3 */
    mov rdx, rsi        /* a2 */
    mov rsi, rdi        /* a1 */
    mov rdi, rax        /* n */
    call syscall_dispatch_x86_64
    /* A blocking syscall may have enabled interrupts. Keep its result on
     * this thread's kernel stack until the return path is non-preemptible. */
    cli
    mov [rsp], rax

    /* The saved RIP is above the 16-byte argument area. Validation must
     * preserve the interrupt state even when it takes the scheduler lock. */
    mov rdi, [rsp + 120]
    call syscall_validate_user_return
    mov rax, [rsp]
    add rsp, 16
    .att_syntax
    movq %rax, %gs:8        /* IRQs remain disabled until SYSRET */
    .intel_syntax noprefix

    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    pop r9
    pop r8
    pop r10
    pop rdx
    pop rsi
    pop rdi
    pop r11
    pop rcx

    .att_syntax
    movq %gs:0, %rax        /* percpu */
    movq 56(%rax), %rax     /* percpu->current (same thread, any CPU) */
    movq 32(%rax), %rsp     /* thread->syscall_rsp */
    movq %gs:8, %rax        /* restore return value */
    .intel_syntax noprefix
    swapgs                  /* restore user GS base immediately before SYSRET */
    sysretq

/* x86 compatibility-mode int 0x80 entry. An IDT interrupt gate is DPL3, so a
 * 32-bit user INT 0x80 selects this path with a 64-bit kernel frame and the
 * TSS RSP0 kernel stack. Save the full general-register set into the layout
 * declared by x86_compat_syscall_frame_t, call C, restore, and IRETQ. IRETQ
 * to CS=0x23 returns to 32-bit mode with the hardware-restored RFLAGS, so
 * user arithmetic flags survive the syscall.
 *
 * Entry RSP is kstack_top (16-byte aligned); the gate pushed five 64-bit
 * words (40 bytes). Fifteen pushes keep the stack 16-byte aligned at CALL. */
    .globl x86_compat_int80_entry
x86_compat_int80_entry:
    swapgs                  /* user GS may be an LDT/GDT TLS selector */
    push r15
    push r14
    push r13
    push r12
    push r11
    push r10
    push r9
    push r8
    push rbp
    push rdi
    push rsi
    push rdx
    push rcx
    push rbx
    push rax
    /* Clear AC for the C handler, matching the exception ISR entries. The
     * hardware frame retains the user's AC and IRETQ restores it. */
    pushfq
    and qword ptr [rsp], -262145
    popfq
    cld                     /* do not inherit user DF in kernel C code */
    mov rdi, rsp            /* x86_compat_syscall_frame_t * */
    call x86_compat_int80_dispatch
    pop rax
    pop rbx
    pop rcx
    pop rdx
    pop rsi
    pop rdi
    pop rbp
    pop r8
    pop r9
    pop r10
    pop r11
    pop r12
    pop r13
    pop r14
    pop r15
    swapgs                  /* restore user GS base before returning to ring 3 */
    iretq
