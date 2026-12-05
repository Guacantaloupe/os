#include <abi/syscall_numbers.h>

    .section .text.startup,"ax",%progbits
    .globl _os_app_start
    .type _os_app_start,%function
_os_app_start:
    /* Initial stack: argc, argv[0..argc-1], NULL, envp, NULL, auxv.
     * The loader guarantees 16-byte stack alignment. */
    ldr w0, [sp]
    add x1, sp, #8
    bl main

    /* x0 still holds main's status; terminate the complete process group. */
    mov x8, #OS_ABI_SYS_THREAD_EXIT_GROUP
    svc #0
    brk #0
    .size _os_app_start, .-_os_app_start

    /* Runtime-personality marker consumed by the local sideload gate. It is
     * descriptive metadata, not publisher authentication. */
    .section .rodata.os_app_abi,"a",%progbits
    .asciz "org.os.native.preview-1"
