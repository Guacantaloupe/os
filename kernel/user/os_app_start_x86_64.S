#include <abi/syscall_numbers.h>

    .intel_syntax noprefix
    .section .text.startup,"ax",@progbits
    .globl _os_app_start
    .type _os_app_start,@function
_os_app_start:
    /* Initial stack: argc, argv[0..argc-1], NULL, envp, NULL, auxv.
     * The loader guarantees 16-byte stack alignment. */
    xor ebp, ebp
    mov edi, dword ptr [rsp]
    lea rsi, [rsp + 8]
    and rsp, -16
    call main

    /* Preserve main's status and terminate the complete process group. */
    mov edi, eax
    mov eax, OS_ABI_SYS_THREAD_EXIT_GROUP
    syscall
    ud2
    .size _os_app_start, .-_os_app_start

    .section .note.GNU-stack,"",@progbits

    /* Runtime-personality marker consumed by the local sideload gate. It is
     * descriptive metadata, not publisher authentication. */
    .section .rodata.os_app_abi,"a",@progbits
    .ascii "org.os.native.preview-1\0"
