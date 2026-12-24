    .section .text
    .global _start
_start:
    mov x28, #0
    /* write(1, message, message_length) */
    adr x1, message
    mov x0, #1
    mov x2, #message_length
    mov x8, #64
    svc #0
    cmp x0, x2
    b.ne fail

    /* Linux AArch64 getpid and gettid must return nonzero IDs. */
    mov x8, #172
    svc #0
    cbz x0, fail
    mov x8, #178
    svc #0
    cbz x0, fail

    /* uname, sysinfo, getrlimit(RLIMIT_DATA), and sched_yield. */
    sub sp, sp, #400
    mov x0, sp
    mov x8, #160
    svc #0
    cmp x0, #0
    b.ne fail
    ldrb w9, [sp, #260]
    cmp w9, #97 /* machine begins with 'a' in "aarch64" */
    b.ne fail
    mov x0, sp
    mov x8, #179
    svc #0
    cmp x0, #0
    b.ne fail
    ldr w9, [sp, #104]
    cmp w9, #4096
    b.ne fail
    mov x0, #2
    mov x1, sp
    mov x8, #163
    svc #0
    cmp x0, #0
    b.ne fail
    ldr x9, [sp]
    movz x10, #0x100
    lsl x10, x10, #16
    cmp x9, x10
    b.ne fail
    mov x8, #124
    svc #0
    cmp x0, #0
    b.ne fail
    add sp, sp, #400
    mov x28, #1

    /* clock_gettime(CLOCK_MONOTONIC, &ts) */
    sub sp, sp, #16
    mov x0, #1
    mov x1, sp
    mov x8, #113
    svc #0
    cmp x0, #0
    b.ne fail_stack
    ldr x9, [sp, #8]
    movz x10, #0xCA00
    movk x10, #0x3B9A, lsl #16
    cmp x9, x10
    b.hs fail_stack

    /* clock_getres(CLOCK_MONOTONIC, &ts) */
    mov x0, #1
    mov x1, sp
    mov x8, #114
    svc #0
    cmp x0, #0
    b.ne fail_stack
    ldr x9, [sp]
    cbnz x9, fail_stack
    ldr x9, [sp, #8]
    cbz x9, fail_stack
    movz x10, #0xCA00
    movk x10, #0x3B9A, lsl #16
    cmp x9, x10
    b.hs fail_stack

    /* nanosleep for 10 ms; timer granularity is one 100 Hz tick. */
    str xzr, [sp]
    movz x9, #0x9680
    movk x9, #0x0098, lsl #16
    str x9, [sp, #8]
    mov x0, sp
    mov x1, #0
    mov x8, #101
    svc #0
    cmp x0, #0
    b.ne fail_stack
    add sp, sp, #16
    mov x28, #2

    /* getrandom(buf, 16, 0) */
    sub sp, sp, #16
    mov x0, sp
    mov x1, #16
    mov x2, #0
    mov x8, #278
    svc #0
    cmp x0, #16
    b.ne fail_stack
    ldr x9, [sp]
    ldr x10, [sp, #8]
    orr x9, x9, x10
    cbz x9, fail_stack
    add sp, sp, #16

    /* Anonymous private mmap, mprotect and munmap. */
    mov x0, #0
    mov x1, #4096
    mov x2, #3
    mov x3, #0x22
    mov x4, #-1
    mov x5, #0
    mov x8, #222
    svc #0
    mov x19, x0
    cmp x19, #0
    b.lt fail
    str xzr, [x19]
    mov x0, x19
    mov x1, #4096
    mov x2, #1
    mov x8, #226
    svc #0
    cmp x0, #0
    b.ne fail
    mov x0, x19
    mov x1, #4096
    mov x2, #0
    mov x8, #226
    svc #0
    cmp x0, #0
    b.ne fail
    mov x0, x19
    mov x1, #4096
    mov x8, #215
    svc #0
    cmp x0, #0
    b.ne fail
    mov x28, #3

    /* Exercise anonymous mmap accounting and release without consuming a
     * large fraction of the physical-memory budget in this boot smoke. */
    mov x0, #0
    movz x1, #0x10, lsl #16
    mov x2, #3
    mov x3, #0x22
    mov x4, #-1
    mov x5, #0
    mov x8, #222
    svc #0
    cmp x0, #0
    b.lt memory_alloc_fail
    mov x20, x0
    mov x0, x20
    movz x1, #0x10, lsl #16
    mov x8, #215
    svc #0
    cbnz x0, memory_unmap_fail
    mov x28, #4

    /* brk growth followed by shrink to its original value. */
    mov x0, #0
    mov x8, #214
    svc #0
    mov x19, x0
    cbz x19, fail
    add x20, x19, #4096
    mov x0, x20
    mov x8, #214
    svc #0
    cmp x0, x20
    b.ne fail
    mov x0, x19
    mov x8, #214
    svc #0
    cmp x0, x19
    b.ne fail
    mov x28, #5

    /* Read the boot FAT12 file through Linux openat/read/close. */
    adr x1, fat_path
    mov x0, #-100
    mov x2, #0
    mov x8, #56
    svc #0
    cmp x0, #3
    b.lt fail
    mov x19, x0
    sub sp, sp, #16
    mov x0, x19
    mov x1, sp
    mov x2, #1
    mov x8, #63
    svc #0
    cmp x0, #1
    b.ne fail_stack
    ldrb w9, [sp]
    cmp w9, #84
    b.ne fail_stack
    mov x0, x19
    mov x1, #0
    mov x2, #1 /* SEEK_CUR */
    mov x8, #62
    svc #0
    cmp x0, #1
    b.ne fail_stack
    mov x0, x19
    mov x1, #0
    mov x2, #0 /* SEEK_SET */
    mov x8, #62
    svc #0
    cmp x0, #0
    b.ne fail_stack
    mov x0, x19
    mov x1, sp
    mov x2, #1
    mov x8, #63
    svc #0
    cmp x0, #1
    b.ne fail_stack
    ldrb w9, [sp]
    cmp w9, #84
    b.ne fail_stack
    add sp, sp, #16
    mov x0, x19
    mov x8, #57
    svc #0
    cmp x0, #0
    b.ne fail
    mov x28, #6

    /* Write, sync, reopen, compare, and unlink on the lwext4 RAM volume. */
    adr x1, ext_path
    mov x0, #-100
    mov x2, #577 /* O_WRONLY | O_CREAT | O_TRUNC */
    mov x3, #0
    mov x8, #56
    svc #0
    cmp x0, #3
    b.lt fail
    mov x20, x0
    adr x1, ext_data
    mov x2, #ext_data_length
    mov x0, x20
    mov x8, #64
    svc #0
    mov x9, #ext_data_length
    cmp x0, x9
    b.ne fail
    mov x0, x20
    mov x8, #82 /* fsync */
    svc #0
    cmp x0, #0
    b.ne fail
    mov x28, #7
    sub sp, sp, #128
    mov x0, x20
    mov x1, sp
    mov x8, #80 /* fstat */
    svc #0
    cmp x0, #0
    b.ne fail_fstat
    ldr x9, [sp, #72]
    ldr x10, [sp, #88]
    ldr x11, [sp, #104]
    cmp x9, #0
    b.le fail_fstat
    cmp x10, #0
    b.le fail_fstat
    cmp x11, #0
    b.le fail_fstat
    add sp, sp, #128
    adr x1, fstat_pass
    mov x0, #1
    mov x2, #fstat_pass_length
    mov x8, #64
    svc #0
    mov x0, x20
    mov x8, #57
    svc #0
    cmp x0, #0
    b.ne fail

    /* Verify Linux stat/statx expose the lwext4 timestamps. */
    sub sp, sp, #256
    mov x0, #-100
    adr x1, ext_path
    mov x2, sp
    mov x3, #0
    mov x8, #79 /* newfstatat */
    svc #0
    cmp x0, #0
    b.ne fail_stat
    ldr x9, [sp, #72]
    ldr x10, [sp, #88]
    ldr x11, [sp, #104]
    cmp x9, #0
    b.le fail_stat
    cmp x10, #0
    b.le fail_stat
    cmp x11, #0
    b.le fail_stat
    mov x0, #-100
    adr x1, ext_path
    mov x2, #0
    mov x3, #0x7ff
    mov x4, sp
    mov x8, #291 /* statx */
    svc #0
    cmp x0, #0
    b.ne fail_stat
    ldr w9, [sp]
    mov w10, #0xE0
    and w11, w9, w10
    cmp w11, w10
    b.ne fail_stat
    ldr x9, [sp, #64]
    ldr x10, [sp, #112]
    ldr x11, [sp, #96]
    cmp x9, #0
    b.le fail_stat
    cmp x10, #0
    b.le fail_stat
    cmp x11, #0
    b.le fail_stat
    add sp, sp, #256
    adr x1, stat_pass
    mov x0, #1
    mov x2, #stat_pass_length
    mov x8, #64
    svc #0

    adr x1, ext_path
    mov x0, #-100
    mov x2, #0
    mov x8, #56
    svc #0
    cmp x0, #3
    b.lt fail
    mov x20, x0
    sub sp, sp, #48
    mov x0, x20
    mov x1, sp
    mov x2, #ext_data_length
    mov x8, #63
    svc #0
    mov x9, #ext_data_length
    cmp x0, x9
    b.ne fail_io_stack
    adr x10, ext_data
    mov x11, #0
1:
    ldrb w12, [sp, x11]
    ldrb w13, [x10, x11]
    cmp w12, w13
    b.ne fail_io_stack
    add x11, x11, #1
    mov x9, #ext_data_length
    cmp x11, x9
    b.lo 1b
    add sp, sp, #48
    mov x0, x20
    mov x8, #57
    svc #0
    cmp x0, #0
    b.ne fail
    adr x1, ext_path
    mov x0, #-100
    mov x2, #0
    mov x3, #0
    mov x8, #35 /* unlinkat */
    svc #0
    cmp x0, #0
    b.ne fail

    /* Null.sys-compatible character device: consume writes, return EOF, and
     * reject seeking with ESPIPE. */
    mov x28, #9
    adr x1, null_path
    mov x0, #-100
    mov x2, #2 /* O_RDWR */
    mov x3, #0
    mov x8, #56 /* openat */
    svc #0
    cmp x0, #3
    b.lt fail
    mov x19, x0
    adr x1, null_data
    mov x2, #null_data_length
    mov x0, x19
    mov x8, #64 /* write */
    svc #0
    mov x9, #null_data_length
    cmp x0, x9
    b.ne fail
    sub sp, sp, #16
    mov x0, x19
    mov x1, sp
    mov x2, #1
    mov x8, #63 /* read */
    svc #0
    cmp x0, #0
    b.ne fail
    mov x0, x19
    mov x1, #0
    mov x2, #0 /* SEEK_SET */
    mov x8, #62 /* lseek */
    svc #0
    mov x9, #-29 /* -ESPIPE */
    cmp x0, x9
    b.ne fail
    mov x0, x19
    mov x8, #57 /* close */
    svc #0
    cmp x0, #0
    b.ne fail
    add sp, sp, #16

    /* Linux AArch64 getcpu and robust-list contract (99/100/168). */
    sub sp, sp, #64
    movn w9, #0
    str w9, [sp]
    str w9, [sp, #4]
    str xzr, [sp, #8]
    str xzr, [sp, #16]
    str xzr, [sp, #24]
    str xzr, [sp, #32]
    str xzr, [sp, #40]
    mov x0, sp
    add x1, sp, #4
    mov x2, #0
    mov x8, #168
    svc #0
    cbnz x0, fail_getcpu_robust_stack
    ldr w9, [sp]
    cmp w9, #1024
    b.hs fail_getcpu_robust_stack
    ldr w9, [sp, #4]
    cbnz w9, fail_getcpu_robust_stack
    mov x0, #0
    mov x1, #0
    mov x2, #0
    mov x8, #168
    svc #0
    cbnz x0, fail_getcpu_robust_stack
    add x0, sp, #8
    mov x1, #24
    mov x2, #0
    mov x8, #99
    svc #0
    cbnz x0, fail_getcpu_robust_stack
    mov x0, #0
    mov x1, #23
    mov x2, #0
    mov x8, #99
    svc #0
    cmn x0, #22
    b.ne fail_getcpu_robust_stack
    mov x0, #0
    add x1, sp, #32
    add x2, sp, #40
    mov x8, #100
    svc #0
    cbnz x0, fail_getcpu_robust_stack
    ldr x9, [sp, #32]
    add x10, sp, #8
    cmp x9, x10
    b.ne fail_getcpu_robust_stack
    ldr x9, [sp, #40]
    cmp x9, #24
    b.ne fail_getcpu_robust_stack
    mov x8, #178
    svc #0
    mov x19, x0
    cbz x19, fail_getcpu_robust_stack
    mov x0, x19
    add x1, sp, #32
    add x2, sp, #40
    mov x8, #100
    svc #0
    cbnz x0, fail_getcpu_robust_stack
    ldr x9, [sp, #32]
    add x10, sp, #8
    cmp x9, x10
    b.ne fail_getcpu_robust_stack
    ldr x9, [sp, #40]
    cmp x9, #24
    b.ne fail_getcpu_robust_stack
    mov x0, #0
    mov x1, #24
    mov x2, #0
    mov x8, #99
    svc #0
    cbnz x0, fail_getcpu_robust_stack
    add sp, sp, #64
    adr x1, getcpu_robust_pass
    mov x0, #1
    mov x2, #getcpu_robust_pass_length
    mov x8, #64
    svc #0
    b robust_cleanup_test

fail_getcpu_robust_stack:
    add sp, sp, #64
    adr x1, getcpu_robust_fail
    mov x0, #2
    mov x2, #getcpu_robust_fail_length
    mov x8, #64
    svc #0
    mov x0, #1
    mov x8, #94
    svc #0

robust_cleanup_test:
    adrp x9, robust_cleanup_head
    add x9, x9, :lo12:robust_cleanup_head
    adrp x10, robust_cleanup_node
    add x10, x10, :lo12:robust_cleanup_node
    adrp x11, robust_cleanup_node2
    add x11, x11, :lo12:robust_cleanup_node2
    adrp x12, robust_cleanup_pending
    add x12, x12, :lo12:robust_cleanup_pending
    str x10, [x9]
    mov x13, #8
    str x13, [x9, #8]
    str x12, [x9, #16]
    str x11, [x10]
    str x9, [x11]
    str wzr, [x10, #8]
    str wzr, [x11, #8]
    str wzr, [x12, #8]
    adrp x9, robust_cleanup_error_flag
    add x9, x9, :lo12:robust_cleanup_error_flag
    str wzr, [x9]
    adrp x1, robust_cleanup_stack
    add x1, x1, :lo12:robust_cleanup_stack
    mov x9, #16384
    add x1, x1, x9
    movz x0, #0x0F00
    movk x0, #0x0001, lsl #16
    mov x2, xzr
    mov x3, xzr
    mov x4, xzr
    mov x8, #220
    svc #0
    cmp x0, #0
    b.lt robust_cleanup_fail
    cbz x0, robust_cleanup_child
    mov x19, #0
    movz x20, #0x10, lsl #16
robust_cleanup_ready_poll:
    adrp x9, robust_cleanup_child_ready
    add x9, x9, :lo12:robust_cleanup_child_ready
    ldr w10, [x9]
    cbnz w10, robust_cleanup_parent_wait
    adrp x9, robust_cleanup_error_flag
    add x9, x9, :lo12:robust_cleanup_error_flag
    ldr w9, [x9]
    cbnz w9, robust_cleanup_fail
    add x19, x19, #1
    cmp x19, x20
    b.hs robust_cleanup_fail
    mov x8, #124
    svc #0
    b robust_cleanup_ready_poll
robust_cleanup_parent_wait:
    adrp x9, robust_cleanup_node
    add x9, x9, :lo12:robust_cleanup_node
    ldr w21, [x9, #8]
    adrp x9, robust_cleanup_parent_waiting
    add x9, x9, :lo12:robust_cleanup_parent_waiting
    mov w10, #1
    str w10, [x9]
    sub sp, sp, #32
    mov x9, #2
    str x9, [sp]
    str xzr, [sp, #8]
    adrp x0, robust_cleanup_node
    add x0, x0, :lo12:robust_cleanup_node
    add x0, x0, #8
    mov x1, #128
    mov w2, w21
    mov x3, sp
    mov x4, xzr
    mov x5, xzr
    mov x8, #98
    svc #0
    add sp, sp, #32
    cbnz x0, robust_cleanup_fail
    b robust_cleanup_success

robust_cleanup_child:
    mov x8, #178
    svc #0
    cmp x0, #0
    b.le robust_cleanup_child_error
    adrp x9, robust_cleanup_node
    add x9, x9, :lo12:robust_cleanup_node
    str w0, [x9, #8]
    adrp x10, robust_cleanup_node2
    add x10, x10, :lo12:robust_cleanup_node2
    str w0, [x10, #8]
    adrp x11, robust_cleanup_pending
    add x11, x11, :lo12:robust_cleanup_pending
    str w0, [x11, #8]
    adrp x12, robust_cleanup_head
    add x12, x12, :lo12:robust_cleanup_head
    mov x0, x12
    mov x1, #24
    mov x2, xzr
    mov x8, #99
    svc #0
    cbnz x0, robust_cleanup_child_error
    adrp x9, robust_cleanup_child_ready
    add x9, x9, :lo12:robust_cleanup_child_ready
    mov w10, #1
    str w10, [x9]
    mov x19, #0
    movz x20, #0x10, lsl #16
robust_cleanup_child_wait:
    adrp x9, robust_cleanup_parent_waiting
    add x9, x9, :lo12:robust_cleanup_parent_waiting
    ldr w10, [x9]
    cbnz w10, robust_cleanup_child_run
    add x19, x19, #1
    cmp x19, x20
    b.hs robust_cleanup_child_error
    mov x8, #124
    svc #0
    b robust_cleanup_child_wait
robust_cleanup_child_run:
    sub sp, sp, #32
    str xzr, [sp]
    movz x9, #0x6500
    movk x9, #0x1DCD, lsl #16
    str x9, [sp, #8]
    mov x0, sp
    mov x1, #0
    mov x8, #101
    svc #0
    add sp, sp, #32
    mov x0, #0
    mov x8, #93
    svc #0
    b robust_cleanup_child_error

robust_cleanup_child_error:
    adrp x9, robust_cleanup_error_flag
    add x9, x9, :lo12:robust_cleanup_error_flag
    mov w10, #1
    str w10, [x9]
    mov x0, #1
    mov x8, #93
    svc #0
    b robust_cleanup_fail

robust_cleanup_success:
    adrp x9, robust_cleanup_node
    add x9, x9, :lo12:robust_cleanup_node
    ldr w10, [x9, #8]
    tst w10, #0x40000000
    b.eq robust_cleanup_fail
    and w10, w10, #0x3FFFFFFF
    cbnz w10, robust_cleanup_fail
    adrp x9, robust_cleanup_node2
    add x9, x9, :lo12:robust_cleanup_node2
    ldr w10, [x9, #8]
    tst w10, #0x40000000
    b.eq robust_cleanup_fail
    and w10, w10, #0x3FFFFFFF
    cbnz w10, robust_cleanup_fail
    adrp x9, robust_cleanup_pending
    add x9, x9, :lo12:robust_cleanup_pending
    ldr w10, [x9, #8]
    tst w10, #0x40000000
    b.eq robust_cleanup_fail
    and w10, w10, #0x3FFFFFFF
    cbnz w10, robust_cleanup_fail
    adr x1, robust_cleanup_pass_text
    mov x0, #1
    mov x2, #robust_cleanup_pass_length
    mov x8, #64
    svc #0
    adr x1, robust_cleanup_pending_pass_text
    mov x0, #1
    mov x2, #robust_cleanup_pending_pass_length
    mov x8, #64
    svc #0
    adr x1, robust_cleanup_wake_pass_text
    mov x0, #1
    mov x2, #robust_cleanup_wake_pass_length
    mov x8, #64
    svc #0
    b after_getcpu_robust

robust_cleanup_fail:
    adr x1, robust_cleanup_fail_text
    mov x0, #2
    mov x2, #robust_cleanup_fail_length
    mov x8, #64
    svc #0
    mov x0, #1
    mov x8, #94
    svc #0
    b after_getcpu_robust

after_getcpu_robust:
    /* Linux AArch64 prctl compatibility (syscall 167). */
    sub sp, sp, #32
    adr x1, prctl_name
    mov x0, #15 /* PR_SET_NAME */
    mov x2, #0
    mov x3, #0
    mov x4, #0
    mov x8, #167
    svc #0
    cbnz x0, fail_prctl_stack
    mov x0, #16 /* PR_GET_NAME */
    mov x1, sp
    mov x2, #0
    mov x3, #0
    mov x4, #0
    mov x8, #167
    svc #0
    cbnz x0, fail_prctl_stack
    ldr x9, [sp]
    adr x10, prctl_name
    ldr x10, [x10]
    cmp x9, x10
    b.ne fail_prctl_stack
    ldr x9, [sp, #8]
    cbnz x9, fail_prctl_stack
    mov x0, #3 /* PR_GET_DUMPABLE */
    mov x1, #0
    mov x2, #0
    mov x3, #0
    mov x4, #0
    mov x8, #167
    svc #0
    cmp x0, #1
    b.ne fail_prctl_stack
    mov x0, #4 /* PR_SET_DUMPABLE */
    mov x1, #0
    mov x2, #0
    mov x3, #0
    mov x4, #0
    mov x8, #167
    svc #0
    cbnz x0, fail_prctl_stack
    mov x0, #3
    mov x1, #0
    mov x2, #0
    mov x3, #0
    mov x4, #0
    mov x8, #167
    svc #0
    cbnz x0, fail_prctl_stack
    mov x0, #4
    mov x1, #1
    mov x2, #0
    mov x3, #0
    mov x4, #0
    mov x8, #167
    svc #0
    cbnz x0, fail_prctl_stack
    mov x0, #3
    mov x1, #0
    mov x2, #0
    mov x3, #0
    mov x4, #0
    mov x8, #167
    svc #0
    cmp x0, #1
    b.ne fail_prctl_stack
    mov x0, #39 /* PR_GET_NO_NEW_PRIVS */
    mov x1, #0
    mov x2, #0
    mov x3, #0
    mov x4, #0
    mov x8, #167
    svc #0
    cbnz x0, fail_prctl_stack
    mov x0, #38 /* PR_SET_NO_NEW_PRIVS */
    mov x1, #1
    mov x2, #0
    mov x3, #0
    mov x4, #0
    mov x8, #167
    svc #0
    cbnz x0, fail_prctl_stack
    mov x0, #39
    mov x1, #0
    mov x2, #0
    mov x3, #0
    mov x4, #0
    mov x8, #167
    svc #0
    cmp x0, #1
    b.ne fail_prctl_stack
    mov x0, #21 /* PR_GET_SECCOMP */
    mov x1, #0
    mov x2, #0
    mov x3, #0
    mov x4, #0
    mov x8, #167
    svc #0
    cbnz x0, fail_prctl_stack
    mov x0, #4 /* invalid PR_SET_DUMPABLE value */
    mov x1, #3
    mov x2, #0
    mov x3, #0
    mov x4, #0
    mov x8, #167
    svc #0
    cmn x0, #22
    b.ne fail_prctl_stack
    mov x0, #0x1234 /* unsupported option */
    mov x1, #0
    mov x2, #0
    mov x3, #0
    mov x4, #0
    mov x8, #167
    svc #0
    cmn x0, #22
    b.ne fail_prctl_stack
    add sp, sp, #32
    adr x1, prctl_pass
    mov x0, #1
    mov x2, #prctl_pass_length
    mov x8, #64
    svc #0
    b after_prctl

fail_prctl_stack:
    add sp, sp, #32
    adr x1, prctl_fail
    mov x0, #2
    mov x2, #prctl_fail_length
    mov x8, #64
    svc #0
    mov x0, #1
    mov x8, #94
    svc #0

after_prctl:
    adr x1, passed
    mov x0, #1
    mov x2, #passed_length
    mov x8, #64
    svc #0

    /* Replace this image and verify the new Linux initial argv/envp stack. */
    mov x28, #8
    adr x0, exec_path
    adr x1, exec_argv
    adr x2, exec_envp
    mov x8, #221 /* execve */
    svc #0
    b fail

fail_stack:
    add sp, sp, #16
    b fail

fail_io_stack:
    add sp, sp, #48
    b fail

fail_fstat:
    add sp, sp, #128
    adr x1, fstat_fail
    mov x0, #2
    mov x2, #fstat_fail_length
    mov x8, #64
    svc #0
    mov x0, #1
    mov x8, #94
    svc #0

fail_stat:
    add sp, sp, #256
    adr x1, stat_fail
    mov x0, #2
    mov x2, #stat_fail_length
    mov x8, #64
    svc #0
    mov x0, #1
    mov x8, #94
    svc #0

memory_alloc_fail:
    adr x1, memory_alloc_failed
    mov x2, #memory_alloc_failed_length
    b memory_report_fail
memory_unmap_fail:
    adr x1, memory_unmap_failed
    mov x2, #memory_unmap_failed_length
memory_report_fail:
    mov x0, #2
    mov x8, #64
    svc #0
    b fail

fail:
    adr x1, failed
    mov x0, #2
    mov x2, #failed_length
    mov x8, #64
    svc #0
    adr x1, fail_stage_digits
    add x1, x1, x28
    mov x0, #2
    mov x2, #1
    mov x8, #64
    svc #0
    adr x1, fail_newline
    mov x0, #2
    mov x2, #1
    mov x8, #64
    svc #0
    mov x0, #1
    mov x8, #94
    svc #0

    .section .rodata
fat_path:
    .asciz "/README.TXT"
ext_path:
    .asciz "/ext/.linux-a64-write-check"
ext_data:
    .ascii "AArch64 Linux lwext4 write PASS\n"
.set ext_data_length, . - ext_data
stat_pass:
    .ascii "AArch64 Linux stat/statx timestamps: PASS\n"
.set stat_pass_length, . - stat_pass
stat_fail:
    .ascii "AArch64 Linux stat/statx timestamps: FAIL\n"
.set stat_fail_length, . - stat_fail
fstat_pass:
    .ascii "AArch64 Linux fstat timestamps: PASS\n"
.set fstat_pass_length, . - fstat_pass
fstat_fail:
    .ascii "AArch64 Linux fstat timestamps: FAIL\n"
.set fstat_fail_length, . - fstat_fail
message:
    .ascii "AArch64 Linux ABI smoke started\n"
.set message_length, . - message
getcpu_robust_pass:
    .ascii "AArch64 Linux getcpu and robust-list compatibility: PASS\n"
.set getcpu_robust_pass_length, . - getcpu_robust_pass
getcpu_robust_fail:
    .ascii "AArch64 Linux getcpu and robust-list compatibility: FAIL\n"
.set getcpu_robust_fail_length, . - getcpu_robust_fail
robust_cleanup_pass_text:
    .ascii "AArch64 Linux robust-list exit cleanup: PASS\n"
.set robust_cleanup_pass_length, . - robust_cleanup_pass_text
robust_cleanup_fail_text:
    .ascii "AArch64 Linux robust-list exit cleanup: FAIL\n"
.set robust_cleanup_fail_length, . - robust_cleanup_fail_text
robust_cleanup_pending_pass_text:
    .ascii "AArch64 Linux robust-list pending/multi-node: PASS\n"
.set robust_cleanup_pending_pass_length, . - robust_cleanup_pending_pass_text
robust_cleanup_wake_pass_text:
    .ascii "AArch64 Linux robust-list wake delivery: PASS\n"
.set robust_cleanup_wake_pass_length, . - robust_cleanup_wake_pass_text
prctl_name:
    .asciz "a64prctl"
prctl_pass:
    .ascii "AArch64 Linux prctl compatibility: PASS\n"
.set prctl_pass_length, . - prctl_pass
prctl_fail:
    .ascii "AArch64 Linux prctl compatibility: FAIL\n"
.set prctl_fail_length, . - prctl_fail
passed:
    .ascii "AArch64 Linux mmap + FatFs/lwext4 + Null.sys PASS\n"
.set passed_length, . - passed
null_path:
    .asciz "/dev/null"
null_data:
    .ascii "AArch64 Null.sys sink contract"
.set null_data_length, . - null_data
failed:
    .ascii "AArch64 Linux syscall subset FAIL stage="
.set failed_length, . - failed
fail_stage_digits:
    .ascii "0123456789"
fail_newline:
    .ascii "\n"
exec_path:
    .asciz "/ext/linux-exec-child"
exec_arg0:
    .asciz "/ext/linux-exec-child"
exec_arg1:
    .asciz "argument-ok"
exec_env0:
    .asciz "EXEC_TEST=present"
    .balign 8
exec_argv:
    .xword exec_arg0
    .xword exec_arg1
    .xword 0
exec_envp:
    .xword exec_env0
    .xword 0
memory_alloc_failed:
    .ascii "AArch64 mmap budget allocation failed\n"
.set memory_alloc_failed_length, . - memory_alloc_failed
memory_unmap_failed:
    .ascii "AArch64 mmap budget unmap failed\n"
.set memory_unmap_failed_length, . - memory_unmap_failed

    .section .bss
    .balign 16
robust_cleanup_head:
    .skip 24
    .balign 16
robust_cleanup_node:
    .skip 16
    .balign 16
robust_cleanup_node2:
    .skip 16
    .balign 16
robust_cleanup_pending:
    .skip 16
    .balign 16
robust_cleanup_stack:
    .skip 16384
    .balign 4
robust_cleanup_error_flag:
    .skip 4
    .balign 4
robust_cleanup_child_ready:
    .skip 4
    .balign 4
robust_cleanup_parent_waiting:
    .skip 4
