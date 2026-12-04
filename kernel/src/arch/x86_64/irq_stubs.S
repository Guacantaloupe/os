/* Per-line IRQ stubs: push the line number, jump to the common tail.
 * The common tail saves caller-saved registers, calls irq_dispatch(line),
 * restores, and iretqs. Callee-saved registers are the C compiler's job. */

    .intel_syntax noprefix
    .text

    .globl irq_common
irq_common:
    test byte ptr [rsp + 16], 3 /* CS after line number and RIP */
    jz 1f
    swapgs
1:
    pushfq
    and qword ptr [rsp], -262145 /* do not inherit user AC */
    popfq
    cld                     /* hardware preserves the user DF in its frame */
    push rax
    push rcx
    push rdx
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push rbx                /* preserve a callee-saved scratch for stack align */
    mov rbx, rsp
    and rsp, -16
    mov rdi, [rbx + 10*8]  /* line number pushed by the stub */
    call irq_dispatch
    mov rsp, rbx

    /* The frame begins after saved rbx, nine caller-saved regs, and line. */
    lea rdi, [rsp + 11*8]  /* interrupt_frame_t starts at hardware RIP */
    mov rbx, rsp
    and rsp, -16
    call idt_restore_user_gs
    mov rsp, rbx
    pop rbx
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rax
    add rsp, 8             /* drop the line number */
    iretq

    .macro IRQ_STUB n
    .globl irq_stub_\n
irq_stub_\n:
    push \n
    jmp irq_common
    .endm

    IRQ_STUB 0
    IRQ_STUB 1
    IRQ_STUB 2
    IRQ_STUB 3
    IRQ_STUB 4
    IRQ_STUB 5
    IRQ_STUB 6
    IRQ_STUB 7
    IRQ_STUB 8
    IRQ_STUB 9
    IRQ_STUB 10
    IRQ_STUB 11
    IRQ_STUB 12
    IRQ_STUB 13
    IRQ_STUB 14
    IRQ_STUB 15
    IRQ_STUB 16
    IRQ_STUB 17
    IRQ_STUB 18
    IRQ_STUB 19
    IRQ_STUB 20
    IRQ_STUB 21
    IRQ_STUB 22
    IRQ_STUB 23
    IRQ_STUB 24
    IRQ_STUB 25
    IRQ_STUB 26
    IRQ_STUB 27
    IRQ_STUB 28
    IRQ_STUB 29
    IRQ_STUB 30
    IRQ_STUB 31

    .section .rodata
    .globl irq_stub_table
irq_stub_table:
    .quad irq_stub_0
    .quad irq_stub_1
    .quad irq_stub_2
    .quad irq_stub_3
    .quad irq_stub_4
    .quad irq_stub_5
    .quad irq_stub_6
    .quad irq_stub_7
    .quad irq_stub_8
    .quad irq_stub_9
    .quad irq_stub_10
    .quad irq_stub_11
    .quad irq_stub_12
    .quad irq_stub_13
    .quad irq_stub_14
    .quad irq_stub_15
    .quad irq_stub_16
    .quad irq_stub_17
    .quad irq_stub_18
    .quad irq_stub_19
    .quad irq_stub_20
    .quad irq_stub_21
    .quad irq_stub_22
    .quad irq_stub_23
    .quad irq_stub_24
    .quad irq_stub_25
    .quad irq_stub_26
    .quad irq_stub_27
    .quad irq_stub_28
    .quad irq_stub_29
    .quad irq_stub_30
    .quad irq_stub_31
