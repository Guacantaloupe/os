    .section .text.entry,"ax",@progbits
    .globl _start
    .type _start,@function
_start:
    jmp cherryusb_host_main
    .size _start, .-_start
