    .section .text
    .global _start
_start:
    /* The Linux ELF entry ABI starts with argc, argv[], NULL, envp[]. */
    mov x19, sp
    ldr x0, [x19]
    cmp x0, #2
    b.ne fail_argc
    ldr x1, [x19, #16]
    adr x2, expected_argument
    bl strcmp
    cbnz x0, fail_argv

    /* With argc == 2, envp[0] follows argv[0], argv[1], and NULL. */
    ldr x3, [x19, #32]
    adr x2, expected_environment
    mov x1, x3
    bl strcmp
    cbnz x0, fail_envp

    mov x0, #1
    adr x1, passed
    mov x2, #passed_length
    mov x8, #64
    svc #0
    mov x0, #0
    mov x8, #93
    svc #0
    brk #0

strcmp:
    mov x4, #0
1:
    ldrb w5, [x1, x4]
    ldrb w6, [x2, x4]
    cmp w5, w6
    b.ne 2f
    cbz w5, 3f
    add x4, x4, #1
    b 1b
2:
    mov x0, #1
    ret
3:
    mov x0, #0
    ret

fail_argc:
    adr x1, argc_failed
    mov x2, #argc_failed_length
    b report_failure
fail_argv:
    adr x1, argv_failed
    mov x2, #argv_failed_length
    b report_failure
fail_envp:
    adr x1, envp_failed
    mov x2, #envp_failed_length
report_failure:
    mov x0, #1
    mov x8, #64
    svc #0
    mov x0, #1
    mov x8, #93
    svc #0
    brk #0

    .section .rodata
expected_argument:
    .asciz "argument-ok"
expected_environment:
    .asciz "EXEC_TEST=present"
passed:
    .ascii "AArch64 Linux execve argv/envp: PASS\n"
.set passed_length, . - passed
argc_failed:
    .ascii "AArch64 Linux execve argc: FAIL\n"
.set argc_failed_length, . - argc_failed
argv_failed:
    .ascii "AArch64 Linux execve argv: FAIL\n"
.set argv_failed_length, . - argv_failed
envp_failed:
    .ascii "AArch64 Linux execve envp: FAIL\n"
.set envp_failed_length, . - envp_failed
