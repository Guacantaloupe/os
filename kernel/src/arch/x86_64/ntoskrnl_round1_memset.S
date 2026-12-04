/* Microsoft x64 memset ABI adapter for the freestanding OS kernel. */
    .intel_syntax noprefix
    .text
    .globl ntoskrnl_round1_memset
    .type ntoskrnl_round1_memset, @function
ntoskrnl_round1_memset:
    /* Microsoft x64 inputs: RCX=dest, EDX=value, R8=size. */
    push rsi
    push rdi
    sub rsp, 8
    mov rdi, rcx
    mov esi, edx
    mov rdx, r8
    call memset
    add rsp, 8
    pop rdi
    pop rsi
    ret
    .size ntoskrnl_round1_memset, .-ntoskrnl_round1_memset
