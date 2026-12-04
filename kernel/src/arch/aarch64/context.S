/* AAPCS64 callee-saved context switch. thread->rsp is at offset 0. */
    .text
    .globl context_switch
context_switch:
    /* TPIDR_EL0 is the user thread pointer; unlike x86 FS it is not
     * implicitly switched by hardware when the scheduler changes threads. */
    mrs x2, tpidr_el0
    str x2, [x0, #576]
    /* thread_t.fp_state is a fixed 528-byte slot at offset 48: Q0-Q31,
     * followed by FPCR/FPSR. Kernel C is built with general registers only,
     * so saving here is sufficient for user and kernel thread isolation. */
    stp q0, q1, [x0, #48]
    stp q2, q3, [x0, #80]
    stp q4, q5, [x0, #112]
    stp q6, q7, [x0, #144]
    stp q8, q9, [x0, #176]
    stp q10, q11, [x0, #208]
    stp q12, q13, [x0, #240]
    stp q14, q15, [x0, #272]
    stp q16, q17, [x0, #304]
    stp q18, q19, [x0, #336]
    stp q20, q21, [x0, #368]
    stp q22, q23, [x0, #400]
    stp q24, q25, [x0, #432]
    stp q26, q27, [x0, #464]
    stp q28, q29, [x0, #496]
    stp q30, q31, [x0, #528]
    mrs x2, fpcr
    mrs x3, fpsr
    add x4, x0, #560
    stp x2, x3, [x4]

    ldp q0, q1, [x1, #48]
    ldp q2, q3, [x1, #80]
    ldp q4, q5, [x1, #112]
    ldp q6, q7, [x1, #144]
    ldp q8, q9, [x1, #176]
    ldp q10, q11, [x1, #208]
    ldp q12, q13, [x1, #240]
    ldp q14, q15, [x1, #272]
    ldp q16, q17, [x1, #304]
    ldp q18, q19, [x1, #336]
    ldp q20, q21, [x1, #368]
    ldp q22, q23, [x1, #400]
    ldp q24, q25, [x1, #432]
    ldp q26, q27, [x1, #464]
    ldp q28, q29, [x1, #496]
    ldp q30, q31, [x1, #528]
    add x4, x1, #560
    ldp x2, x3, [x4]
    msr fpcr, x2
    msr fpsr, x3
    ldr x2, [x1, #576]
    msr tpidr_el0, x2
    isb

    stp x19, x20, [sp, #-16]!
    stp x21, x22, [sp, #-16]!
    stp x23, x24, [sp, #-16]!
    stp x25, x26, [sp, #-16]!
    stp x27, x28, [sp, #-16]!
    stp x29, x30, [sp, #-16]!
    mov x2, sp
    str x2, [x0]
    ldr x2, [x1]
    mov sp, x2
    ldp x29, x30, [sp], #16
    ldp x27, x28, [sp], #16
    ldp x25, x26, [sp], #16
    ldp x23, x24, [sp], #16
    ldp x21, x22, [sp], #16
    ldp x19, x20, [sp], #16
    ret

/* Enter a new EL0 thread. user_rip/user_rsp are offsets 8/16. */
    .globl usermode_enter
usermode_enter:
    ldr x1, [x0, #8]
    ldr x2, [x0, #16]
    msr elr_el1, x1
    msr sp_el0, x2
    msr spsr_el1, xzr
    /* The new EL0 context starts with no inherited kernel register state.
     * ELR_EL1 and SP_EL0 now hold the only entry state that must survive. */
    mov x0, xzr
    mov x1, xzr
    mov x2, xzr
    mov x3, xzr
    mov x4, xzr
    mov x5, xzr
    mov x6, xzr
    mov x7, xzr
    mov x8, xzr
    mov x9, xzr
    mov x10, xzr
    mov x11, xzr
    mov x12, xzr
    mov x13, xzr
    mov x14, xzr
    mov x15, xzr
    mov x16, xzr
    mov x17, xzr
    mov x18, xzr
    mov x19, xzr
    mov x20, xzr
    mov x21, xzr
    mov x22, xzr
    mov x23, xzr
    mov x24, xzr
    mov x25, xzr
    mov x26, xzr
    mov x27, xzr
    mov x28, xzr
    mov x29, xzr
    mov x30, xzr
    isb
    eret

    .globl aarch64_usermode_enter_on_stack
aarch64_usermode_enter_on_stack:
    /* Abandon the fresh thread_trampoline frame: EL1 exceptions always start
     * at the top of this thread's guarded kernel stack. */
    mov sp, x1
    b usermode_enter

/* Resume an AArch64 Linux CLONE_THREAD child after the parent's SVC. x0 is
 * the child's privileged stack top, x1 its copied exception frame, and x2
 * its requested user stack. */
    .globl aarch64_usermode_enter_linux_clone
aarch64_usermode_enter_linux_clone:
    /* Do not let an IRQ preempt a partially restored register frame. ERET
     * installs the target PSTATE, including its interrupt mask. */
    msr daifset, #0xf
    mov sp, x0
    /* x18 is reserved by the AArch64 platform ABI. Keep the frame pointer in
     * x9 and restore the child’s x9 value only after every other frame load. */
    mov x9, x1
    msr sp_el0, x2
    ldr x2, [x9, #248]
    msr elr_el1, x2
    ldr x2, [x9, #256]
    msr spsr_el1, x2
    isb
    ldp x0, x1, [x9, #0]
    ldp x2, x3, [x9, #16]
    ldp x4, x5, [x9, #32]
    ldp x6, x7, [x9, #48]
    ldr x8, [x9, #64]
    ldp x10, x11, [x9, #80]
    ldp x12, x13, [x9, #96]
    ldp x14, x15, [x9, #112]
    ldp x16, x17, [x9, #128]
    ldp x18, x19, [x9, #144]
    ldp x20, x21, [x9, #160]
    ldp x22, x23, [x9, #176]
    ldp x24, x25, [x9, #192]
    ldp x26, x27, [x9, #208]
    ldp x28, x29, [x9, #224]
    ldr x30, [x9, #240]
    ldr x9, [x9, #72]
    eret

    .balign 2048
    .globl exception_vectors
exception_vectors:
    /* Current EL using SP0: synchronous, IRQ, FIQ, SError */
    .balign 128; b aarch64_sync_entry
    .balign 128; b aarch64_bad_exception
    .balign 128; b aarch64_bad_exception
    .balign 128; b aarch64_bad_exception
    /* Current EL using SPx */
    .balign 128; b aarch64_sync_entry
    .balign 128; b aarch64_irq_entry
    .balign 128; b aarch64_bad_exception
    .balign 128; b aarch64_bad_exception
    /* Lower EL AArch64 */
    .balign 128; b aarch64_sync_entry
    .balign 128; b aarch64_irq_entry
    .balign 128; b aarch64_bad_exception
    .balign 128; b aarch64_bad_exception
    /* Lower EL AArch32 */
    .balign 128; b aarch64_bad_exception
    .balign 128; b aarch64_bad_exception
    .balign 128; b aarch64_bad_exception
    .balign 128; b aarch64_bad_exception

/* x0-x30, ELR, SPSR; 272 bytes keeps SP 16-byte aligned. */
    .macro SAVE_FRAME
    sub sp, sp, #272
    stp x0, x1, [sp, #0]
    stp x2, x3, [sp, #16]
    stp x4, x5, [sp, #32]
    stp x6, x7, [sp, #48]
    stp x8, x9, [sp, #64]
    stp x10, x11, [sp, #80]
    stp x12, x13, [sp, #96]
    stp x14, x15, [sp, #112]
    stp x16, x17, [sp, #128]
    stp x18, x19, [sp, #144]
    stp x20, x21, [sp, #160]
    stp x22, x23, [sp, #176]
    stp x24, x25, [sp, #192]
    stp x26, x27, [sp, #208]
    stp x28, x29, [sp, #224]
    str x30, [sp, #240]
    mrs x9, elr_el1
    str x9, [sp, #248]
    mrs x9, spsr_el1
    str x9, [sp, #256]
    .endm

    .globl aarch64_sync_entry
aarch64_sync_entry:
    /* EL1 synchronous faults may arrive while the current thread stack is
     * exhausted. They never resume the faulting context, so switch to the
     * per-CPU emergency stack before making any stack accesses. */
    mrs x16, spsr_el1
    and x16, x16, #0xf
    cbz x16, 1f
    mrs x16, tpidr_el1
    cbz x16, .Lsync_fault_without_percpu
    ldr x17, [x16, #32]       /* percpu.exception_stack_top */
    mov x0, sp                /* preserve fault-time EL1 stack pointer */
    mov sp, x17
    bl aarch64_kernel_sync_dispatch
    brk #0                     /* dispatcher must terminate or panic */
1:
    SAVE_FRAME
    mov x0, sp
    bl aarch64_sync_dispatch
    b aarch64_restore_frame

.Lsync_fault_without_percpu:
    /* Before per-CPU setup there is no safe emergency stack to switch to. */
    wfe
    b .Lsync_fault_without_percpu

    .globl aarch64_irq_entry
aarch64_irq_entry:
    SAVE_FRAME
    mov x0, sp
    bl aarch64_irq_dispatch

aarch64_restore_frame:
    /* IRQ dispatch may have restored an unmasked EL1 PSTATE. Keep
     * asynchronous exceptions masked until ERET consumes the saved SPSR;
     * a nested IRQ would overwrite SPSR_EL1 during this restore window. */
    msr daifset, #0xf
    isb
    ldr x9, [sp, #248]
    msr elr_el1, x9
    ldr x9, [sp, #256]
    msr spsr_el1, x9
    ldp x0, x1, [sp, #0]
    ldp x2, x3, [sp, #16]
    ldp x4, x5, [sp, #32]
    ldp x6, x7, [sp, #48]
    ldp x8, x9, [sp, #64]
    ldp x10, x11, [sp, #80]
    ldp x12, x13, [sp, #96]
    ldp x14, x15, [sp, #112]
    ldp x16, x17, [sp, #128]
    ldp x18, x19, [sp, #144]
    ldp x20, x21, [sp, #160]
    ldp x22, x23, [sp, #176]
    ldp x24, x25, [sp, #192]
    ldp x26, x27, [sp, #208]
    ldp x28, x29, [sp, #224]
    ldr x30, [sp, #240]
    add sp, sp, #272
    eret

    .globl aarch64_vectors_install
aarch64_vectors_install:
    adrp x0, exception_vectors
    add x0, x0, :lo12:exception_vectors
    msr vbar_el1, x0
    isb
    ret

    .globl aarch64_entry
aarch64_entry:
    /* Limine enters with PSTATE.SP=0 on EL1. Switch the boot stack to
     * SP_EL1 so user exceptions and kernel IRQs have a privileged stack. */
    mov x0, sp
    msr spsel, #1
    mov sp, x0
    b kmain

    .globl aarch64_start_first_thread
aarch64_start_first_thread:
    mov x19, x0
    bl usermode_enter
    brk #0

    .globl aarch64_idle_loop
aarch64_idle_loop:
    wfi
    b aarch64_idle_loop

    .globl aarch64_bad_exception
aarch64_bad_exception:
    SAVE_FRAME
    mov x0, sp
    bl aarch64_bad_exception_dispatch
    brk #0
