/* Raw 64-bit Linux syscall payload for linux_layout_selftest.c. It exercises
 * large lazy PROT_NONE/MAP_NORESERVE reservations, MAP_FIXED_NOREPLACE
 * collisions, MAP_FIXED commits inside a lazy reservation, lazy mprotect and
 * munmap. Results are written to the fixed data page at 0x500000. */
    .section .rodata
    .code64
    .globl linux_mmap_payload_blob
linux_mmap_payload_blob:
    /* 1: 1.6GiB PROT_NONE|MAP_NORESERVE reservation at 0x1000000000 */
    movabs $0x1000000000, %rdi
    movabs $0x67ef0000, %rsi
    xorl %edx, %edx
    movl $0x4032, %r10d
    movq $-1, %r8
    xorl %r9d, %r9d
    movl $9, %eax
    syscall
    movq %rax, 0x500000

    /* 2: MAP_FIXED_NOREPLACE over that reservation must return EEXIST */
    movabs $0x1000000000, %rdi
    movl $0x1000, %esi
    movl $3, %edx
    movl $0x100022, %r10d
    movq $-1, %r8
    xorl %r9d, %r9d
    movl $9, %eax
    syscall
    movq %rax, 0x500008

    /* 3: MAP_FIXED commit of one page inside the reservation */
    movabs $0x1000000000, %rdi
    movl $0x1000, %esi
    movl $3, %edx
    movl $0x32, %r10d
    movq $-1, %r8
    xorl %r9d, %r9d
    movl $9, %eax
    syscall
    movq %rax, 0x500010

    movabs $0x1122334455667788, %rax
    movabs $0x1000000000, %rdi
    movq %rax, (%rdi)
    movq (%rdi), %rax
    movq %rax, 0x500018

    /* 4: mprotect a two-page subrange of the lazy reservation */
    movabs $0x1000002000, %rdi
    movl $0x2000, %esi
    movl $3, %edx
    movl $10, %eax
    syscall
    movq %rax, 0x500020

    movabs $0xaabbccddeeff0011, %rax
    movabs $0x1000002000, %rdi
    movq %rax, (%rdi)
    movq (%rdi), %rax
    movq %rax, 0x500028

    /* 5: MAP_FIXED_NOREPLACE at a free address succeeds */
    movabs $0x2000000000, %rdi
    movl $0x1000, %esi
    movl $3, %edx
    movl $0x100022, %r10d
    movq $-1, %r8
    xorl %r9d, %r9d
    movl $9, %eax
    syscall
    movq %rax, 0x500030

    /* 6: MAP_FIXED_NOREPLACE over that new mapping returns EEXIST */
    movabs $0x2000000000, %rdi
    movl $0x1000, %esi
    movl $3, %edx
    movl $0x100022, %r10d
    movq $-1, %r8
    xorl %r9d, %r9d
    movl $9, %eax
    syscall
    movq %rax, 0x500038

    /* 7: munmap the one-page lazy piece before the mprotected range */
    movabs $0x1000001000, %rdi
    movl $0x1000, %esi
    movl $11, %eax
    syscall
    movq %rax, 0x500040

    /* 8: MAP_FIXED_NOREPLACE over the loader's code page returns EEXIST */
    movl $0x400000, %edi
    movl $0x1000, %esi
    movl $3, %edx
    movl $0x100022, %r10d
    movq $-1, %r8
    xorl %r9d, %r9d
    movl $9, %eax
    syscall
    movq %rax, 0x500048

    movl $60, %eax
    xorl %edi, %edi
    syscall
    ud2
    .globl linux_mmap_payload_blob_end
linux_mmap_payload_blob_end:
