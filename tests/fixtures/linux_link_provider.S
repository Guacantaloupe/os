/* Minimal relocatable Linux module used by the shared-image linker test. */
.section .modinfo,"a"
.asciz "license=GPL"
.asciz "vermagic=test"

.section .text,"ax"
.globl init_module
.type init_module,@function
init_module:
    xor %eax, %eax
    ret
.size init_module, .-init_module

.globl linked_add
.type linked_add,@function
linked_add:
    call broker_probe
    movabs $linked_counter, %rsi
    mov (%rsi), %rax
    add %rdi, %rax
    movq %gs:provider_local, %r8
    add %r8, %rax
    mov %rax, (%rsi)
    ret
.size linked_add, .-linked_add
.type broker_probe,@function

.section .data,"aw"
.balign 8
.globl linked_counter
.type linked_counter,@object
linked_counter:
    .quad 41
.size linked_counter, .-linked_counter

.section .data..percpu,"aw"
.balign 8
.globl provider_local
.type provider_local,@object
provider_local:
    .quad 7
.size provider_local, .-provider_local
