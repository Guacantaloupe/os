    .text
    .globl aarch64_ap_entry
    .type aarch64_ap_entry, %function
aarch64_ap_entry:
    /* Limine enters with x0 = limine_mp_info*. */
    msr spsel, #1
    ldr x19, [x0, #32]          /* AArch64 extra_argument = percpu_t* */
    ldr x1, [x19, #24]          /* percpu.idle_stack_top */
    mov sp, x1
    mov x0, x19
    bl aarch64_ap_main
1:
    wfi
    b 1b
