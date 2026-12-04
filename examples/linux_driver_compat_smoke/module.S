.section .text,"ax",@progbits
.p2align 4
.globl init_module
.type init_module,@function
init_module:
    pushq %rbx
    movl $64, %edi
    xorl %esi, %esi
    call kmalloc
    testq %rax, %rax
    jz .Lallocation_failed
    movq %rax, %rbx
    movq %rbx, %rdi
    call kfree
    xorl %eax, %eax
    popq %rbx
    ret
.Lallocation_failed:
    movl $-12, %eax
    popq %rbx
    ret
.size init_module, .-init_module

.globl cleanup_module
.type cleanup_module,@function
cleanup_module:
    ret
.size cleanup_module, .-cleanup_module

.section .modinfo,"a",@progbits
.asciz "license=GPL"
.asciz "vermagic=6.12.0-os-driver-compat-smoke SMP mod_unload modversions x86_64"

/* Linux struct modversion_info: 64-bit CRC followed by MODULE_NAME_LEN bytes. */
.section __versions,"a",@progbits
.balign 8
.quad 0x12345678
.asciz "module_layout"
.zero 42
.quad 0x23456789
.asciz "kmalloc"
.zero 48
.quad 0x3456789a
.asciz "kfree"
.zero 50
