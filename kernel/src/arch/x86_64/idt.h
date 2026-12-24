#ifndef KERNEL_IDT_H
#define KERNEL_IDT_H

#include <stdint.h>

typedef struct {
    uint64_t rip, cs, rflags, rsp, ss;
} interrupt_frame_t;

/* clang's interrupt attribute: the compiler emits the IRETQ epilogue.
 * Handlers for exceptions with an error code take a second uint64_t
 * parameter which the compiler pops automatically. */
#define ISR __attribute__((interrupt))

void idt_init(void);
void idt_load(void); /* lidt with the shared table (for APs) */
void idt_set_gate(int vector, void *handler, uint8_t ist);
/* Interrupt gate callable from ring 3 (DPL=3). Only for deliberate user
 * entry points such as the x86 compatibility int 0x80 syscall gate. */
void idt_set_gate_user(int vector, void *handler, uint8_t ist);
/* Return-path helper for handlers that may resume user mode. */
void idt_restore_user_gs(interrupt_frame_t *frame);

#endif
