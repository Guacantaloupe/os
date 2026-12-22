    .section .text.entry,"ax",@progbits
    .globl _start
    .type _start,@function
_start:
    /* Native user entry receives a 16-byte aligned stack. A C function expects
       the return address pushed by a SysV call. */
    andq $-16, %rsp
    call cherryusb_host_main
    ud2
    .size _start, .-_start
