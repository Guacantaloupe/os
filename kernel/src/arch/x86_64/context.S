/* void context_switch(thread_t *from, thread_t *to)
 * Saves callee-saved registers on the current stack, stores the stack
 * pointer into from->rsp (offset 0), loads to->rsp, restores, returns.
 * Runs with a System V AMD64 frame: only callee-saved state is preserved;
 * callers treat it like any other function call. */

    .intel_syntax noprefix
    .text
    .globl context_switch
context_switch:
    /* Kernel C is general-register-only; preserve user x87, XMM, and MXCSR
     * state before another thread can run on this CPU. */
    fxsave64 [rdi + 48]
    fxrstor64 [rsi + 48]
    push rbp
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov [rdi], rsp
    mov rsp, [rsi]
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret

/* void usermode_enter(thread_t *t)
 * Builds an iret frame on the current (kernel) stack and drops to ring 3.
 * Thread layout: user_rip at +8, user_rsp at +16, user_rflags at +24. */
    .globl usermode_enter
usermode_enter:
    cli                    /* no kernel IRQ may arrive during the GS switch */
    /* Install both bases explicitly. User GS is the thread's Windows TEB
     * pointer; syscall/IRQ entry swaps the per-CPU pointer from
     * KERNEL_GS_BASE into GS_BASE. */
    mov r8, qword ptr gs:0  /* percpu_t.self */
    mov ecx, 0xC0000102     /* IA32_KERNEL_GS_BASE */
    mov rax, r8
    mov rdx, rax
    shr rdx, 32
    wrmsr
    mov ax, 0x1B            /* user data selector, base zero */
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    /* Loading GS selector may refresh its descriptor base, so install the
     * thread TEB base after the user data selectors. */
    mov ecx, 0xC0000101     /* IA32_GS_BASE */
    mov rax, [rdi + 560]    /* thread_t.gs_base */
    mov rdx, rax
    shr rdx, 32
    wrmsr
    /* Loading the user FS selector may refresh the hidden segment cache.
     * Restore the thread's 64-bit TLS base after installing user selectors. */
    mov ecx, 0xC0000100     /* IA32_FS_BASE */
    mov rax, [rdi + 40]     /* thread_t.fs_base */
    mov rdx, rax
    shr rdx, 32
    wrmsr
    push 0x1B              /* user SS */
    push [rdi + 16]        /* user rsp */
    push [rdi + 24]        /* user rflags */
    push 0x23              /* user CS */
    push [rdi + 8]         /* user rip */
    /* A new user context must not inherit values from the kernel thread
     * that happened to create it. The user stack and entry point are already
     * committed to the iret frame, so clear every general-purpose register
     * except RSP before crossing privilege levels. */
    xor eax, eax
    xor ecx, ecx
    xor edx, edx
    xor ebx, ebx
    xor ebp, ebp
    xor esi, esi
    xor edi, edi
    xor r8d, r8d
    xor r9d, r9d
    xor r10d, r10d
    xor r11d, r11d
    xor r12d, r12d
    xor r13d, r13d
    xor r14d, r14d
    xor r15d, r15d
    iretq

/* void usermode_enter_linux_clone(thread_t *, clone_context *)
 * Restores the user register state saved at the parent syscall boundary and
 * returns to the post-syscall RIP with RAX=0, as Linux clone requires. */
    .globl usermode_enter_linux_clone
usermode_enter_linux_clone:
    cli
    mov r8, qword ptr gs:0
    mov ecx, 0xC0000102
    mov rax, r8
    mov rdx, rax
    shr rdx, 32
    wrmsr
    mov ecx, 0xC0000101
    xor eax, eax
    xor edx, edx
    wrmsr
    mov ax, 0x1B
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ecx, 0xC0000100
    mov rax, [rdi + 40]
    mov rdx, rax
    shr rdx, 32
    wrmsr
    push 0x1B
    push [rsi + 104]       /* child RSP */
    push [rsi + 112]       /* child RFLAGS */
    push 0x23
    push [rsi + 96]        /* post-syscall RIP */
    mov rcx, [rsi + 96]
    mov r11, [rsi + 112]
    mov rbx, [rsi + 0]
    mov rbp, [rsi + 8]
    mov r12, [rsi + 16]
    mov r13, [rsi + 24]
    mov r14, [rsi + 32]
    mov r15, [rsi + 40]
    mov rdi, [rsi + 48]
    mov rdx, [rsi + 64]
    mov r10, [rsi + 72]
    mov r8,  [rsi + 80]
    mov r9,  [rsi + 88]
    mov rsi, [rsi + 56]
    xor eax, eax
    iretq
