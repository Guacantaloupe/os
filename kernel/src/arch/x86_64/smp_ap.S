/* AP entry from Limine: rdi = struct limine_mp_info *.
 * extra_argument (offset 24) carries our percpu pointer; switch to the
 * per-CPU idle stack immediately, then enter C. */

    .intel_syntax noprefix
    .text
    .globl ap_entry
ap_entry:
    mov rax, [rdi + 24]     /* extra_argument = percpu */
    mov rsp, [rax + 24]     /* percpu->idle_stack_top */
    mov rdi, rax
    call ap_main
    hlt
