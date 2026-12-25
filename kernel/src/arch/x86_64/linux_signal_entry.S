/*
 * x86-64 Linux user signal entry helpers.
 *
 * Exceptions from user mode are routed here by idt.c. Kernel-mode exceptions
 * jump to the original ISR-C entry points, preserving their existing
 * interrupt-frame ABI. User exceptions are expanded into a full register
 * image, dispatched to the signal layer, and only return through the fallback
 * path below if no user handler replaced the interrupted context.
 */

    .intel_syntax noprefix
    .text

/* void x86_64_linux_enter_user_context(thread_t *t, const context *ctx)
 * rdi = thread_t (fp_state at +48, fs_base at +40, gs_base at +560),
 * rsi = 176-byte context. The context register order, including the
 * interrupted selectors at +144..+168, is defined by
 * linux_x86_64_user_context_t.
 *
 * The signal handler itself is always entered with CS=0x33. An rt_sigreturn
 * frame may instead name CS=0x23; IRETQ then resumes compatibility mode with
 * the low 32 bits of RIP/RSP. FS/GS selectors are installed before their
 * bases (the MSR base is used for null/0x2b selectors; GDT/LDT descriptors
 * supply their own base). */
    .globl x86_64_linux_enter_user_context
x86_64_linux_enter_user_context:
    cli
    /* Capture the per-CPU pointer while kernel GS is still active. */
    mov r8, qword ptr gs:0
    mov ecx, 0xC0000102
    mov rax, r8
    mov rdx, rax
    shr rdx, 32
    wrmsr
    mov ax, 0x2B
    mov ds, ax
    mov es, ax
    /* Load the target FS/GS selectors before installing their bases. */
    mov cx, word ptr [rsi + 160]
    mov ax, cx
    mov fs, ax
    mov r9w, word ptr [rsi + 168]
    mov ax, r9w
    mov gs, ax
    /* FS_BASE is authoritative for null/0x2b; a TLS or LDT selector keeps
     * the base loaded from its descriptor. */
    cmp cx, 0
    je .Lfs_base
    cmp cx, 0x2B
    jne .Lfs_done
.Lfs_base:
    mov ecx, 0xC0000100
    mov rax, qword ptr [rdi + 40]
    mov rdx, rax
    shr rdx, 32
    wrmsr
.Lfs_done:
    cmp r9w, 0
    je .Lgs_base
    cmp r9w, 0x2B
    jne .Lgs_done
.Lgs_base:
    mov ecx, 0xC0000101
    mov rax, qword ptr [rdi + 560]
    mov rdx, rax
    shr rdx, 32
    wrmsr
.Lgs_done:
    fxrstor64 [rdi + 48]
    /* iret frame: SS, RSP, RFLAGS, CS, RIP. Compatibility-mode targets use
     * the low 32 bits of the saved RSP/RIP and a 64-bit frame slot. */
    mov rax, qword ptr [rsi + 120]
    mov rdx, qword ptr [rsi + 128]
    cmp word ptr [rsi + 144], 0x23
    jne .Lenter_iret
    mov eax, eax
    mov edx, edx
.Lenter_iret:
    push qword ptr [rsi + 152]
    push rax
    push qword ptr [rsi + 136]
    push qword ptr [rsi + 144]
    push rdx
    /* Use the context pointer as a base until the final RDI load. */
    mov rdi, rsi
    mov rax, qword ptr [rdi + 0]
    mov rbx, qword ptr [rdi + 8]
    mov rcx, qword ptr [rdi + 16]
    mov rdx, qword ptr [rdi + 24]
    mov rbp, qword ptr [rdi + 48]
    mov r8,  qword ptr [rdi + 56]
    mov r9,  qword ptr [rdi + 64]
    mov r10, qword ptr [rdi + 72]
    mov r11, qword ptr [rdi + 80]
    mov r12, qword ptr [rdi + 88]
    mov r13, qword ptr [rdi + 96]
    mov r14, qword ptr [rdi + 104]
    mov r15, qword ptr [rdi + 112]
    mov rsi, qword ptr [rdi + 32]
    mov rdi, qword ptr [rdi + 40]
    iretq

/* Shared in-wrapper half: call the C dispatcher with the stack image built by
 * the per-vector wrapper. RBX is scratch only while C is active; the saved
 * user RBX remains in the image. */
    .macro USER_SIGNAL_COMMON
    mov rbx, rsp
    and rsp, -16
    mov rdi, rbx
    call linux_x86_64_user_exception
    mov rsp, rbx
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
    add rsp, 16
    swapgs
    iretq
    .endm

    .macro USER_SIGNAL_ENTRY_NOERR user_name, old_name, vector
    .globl \user_name
\user_name:
    test byte ptr [rsp + 8], 3
    jz \old_name
    swapgs
    pushfq
    and qword ptr [rsp], -262145
    popfq
    cld
    push 0
    push \vector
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
    mov esi, \vector
    USER_SIGNAL_COMMON
    .endm

    .macro USER_SIGNAL_ENTRY_ERR user_name, old_name, vector
    .globl \user_name
\user_name:
    test byte ptr [rsp + 16], 3
    jz \old_name
    swapgs
    pushfq
    and qword ptr [rsp], -262145
    popfq
    cld
    push \vector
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
    mov esi, \vector
    USER_SIGNAL_COMMON
    .endm

    USER_SIGNAL_ENTRY_NOERR isr_divide_error_user_entry, isr_divide_error_entry, 0
    USER_SIGNAL_ENTRY_NOERR isr_debug_user_entry, isr_debug_entry, 1
    USER_SIGNAL_ENTRY_NOERR isr_breakpoint_user_entry, isr_breakpoint_entry, 3
    USER_SIGNAL_ENTRY_NOERR isr_overflow_user_entry, isr_overflow_entry, 4
    USER_SIGNAL_ENTRY_NOERR isr_bound_range_user_entry, isr_bound_range_entry, 5
    USER_SIGNAL_ENTRY_NOERR isr_invalid_opcode_user_entry, isr_invalid_opcode_entry, 6
    USER_SIGNAL_ENTRY_NOERR isr_device_not_available_user_entry, isr_device_not_available_entry, 7
    USER_SIGNAL_ENTRY_ERR isr_invalid_tss_user_entry, isr_invalid_tss_entry, 10
    USER_SIGNAL_ENTRY_ERR isr_segment_not_present_user_entry, isr_segment_not_present_entry, 11
    USER_SIGNAL_ENTRY_ERR isr_stack_segment_user_entry, isr_stack_segment_entry, 12
    USER_SIGNAL_ENTRY_ERR isr_general_protection_user_entry, isr_general_protection_entry, 13
    USER_SIGNAL_ENTRY_ERR isr_page_fault_user_entry, isr_page_fault_entry, 14
    USER_SIGNAL_ENTRY_NOERR isr_x87_user_entry, isr_x87_entry, 16
    USER_SIGNAL_ENTRY_ERR isr_alignment_check_user_entry, isr_alignment_check_entry, 17
    USER_SIGNAL_ENTRY_NOERR isr_simd_user_entry, isr_simd_entry, 19
    USER_SIGNAL_ENTRY_NOERR isr_virtualization_user_entry, isr_virtualization_entry, 20
    USER_SIGNAL_ENTRY_ERR isr_control_protection_user_entry, isr_control_protection_entry, 21
    USER_SIGNAL_ENTRY_ERR isr_vmm_communication_user_entry, isr_vmm_communication_entry, 29
    USER_SIGNAL_ENTRY_ERR isr_security_exception_user_entry, isr_security_exception_entry, 30
