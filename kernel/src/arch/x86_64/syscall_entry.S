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
