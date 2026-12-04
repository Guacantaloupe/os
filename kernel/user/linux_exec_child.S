.section .text
.global _start
.type _start,@function
_start:
    mov %rsp, %r12
    cmpq $2, (%r12)
    jne .Lfail_argc

    mov 16(%r12), %rsi
    lea .Largument(%rip), %rdi
    mov $12, %ecx
    cld
    repe cmpsb
    jne .Lfail_argv

    mov 32(%r12), %rsi
    lea .Lenvironment(%rip), %rdi
    mov $18, %ecx
    repe cmpsb
    jne .Lfail_envp

    mov $1, %eax
    mov $1, %edi
    lea .Lpass(%rip), %rsi
    mov $.Lpass_end-.Lpass, %edx
    syscall
    xor %edi, %edi
    jmp .Lexit

.Lfail_argc:
    mov $1, %eax
    mov $1, %edi
    lea .Largc_failure(%rip), %rsi
    mov $.Largc_failure_end-.Largc_failure, %edx
    syscall
    jmp .Lexit_failure
.Lfail_argv:
    mov $1, %eax
    mov $1, %edi
    lea .Largv_failure(%rip), %rsi
    mov $.Largv_failure_end-.Largv_failure, %edx
    syscall
    jmp .Lexit_failure
.Lfail_envp:
    mov $1, %eax
    mov $1, %edi
    lea .Lenvp_failure(%rip), %rsi
    mov $.Lenvp_failure_end-.Lenvp_failure, %edx
    syscall
.Lexit_failure:
    mov $1, %edi
    mov $60, %eax
    syscall
    ud2
.Lexit:
    mov $60, %eax
    syscall
    ud2

.section .rodata
.Largument:
    .asciz "argument-ok"
.Lenvironment:
    .asciz "EXEC_TEST=present"
.Lpass:
    .ascii "Linux execve argv/envp: PASS\n"
.Lpass_end:
.Largc_failure:
    .ascii "Linux execve argc: FAIL\n"
.Largc_failure_end:
.Largv_failure:
    .ascii "Linux execve argv: FAIL\n"
.Largv_failure_end:
.Lenvp_failure:
    .ascii "Linux execve envp: FAIL\n"
.Lenvp_failure_end:
