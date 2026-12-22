/* References use both PC-relative calls and absolute data relocations. */
.section .modinfo,"a"
.asciz "license=GPL"
.asciz "vermagic=test"

.section .text,"ax"
.globl init_module
.type init_module,@function
init_module:
    call broker_other
    call broker_probe
    mov $1, %edi
    call linked_add
    movabs $consumer_pointer, %rsi
    mov (%rsi), %rsi
    mov (%rsi), %rax
    movq %gs:consumer_local, %r8
    add %r8, %rax
    ret
.size init_module, .-init_module
.type linked_add,@function
.type linked_counter,@object
.type broker_probe,@function
.type broker_other,@function

.section .data,"aw"
.balign 8
.type consumer_pointer,@object
consumer_pointer:
    .quad linked_counter
.size consumer_pointer, .-consumer_pointer

.section .data..percpu,"aw"
.balign 8
.type consumer_local,@object
consumer_local:
    .quad 3
.size consumer_local, .-consumer_local
