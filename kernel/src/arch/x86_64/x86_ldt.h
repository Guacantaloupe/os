#ifndef KERNEL_X86_LDT_H
#define KERNEL_X86_LDT_H

#include <stdint.h>

#define X86_LDT_ENTRIES 8192U
#define X86_LDT_ENTRY_SIZE 8U
#define X86_LDT_BYTES (X86_LDT_ENTRIES * X86_LDT_ENTRY_SIZE)
#define X86_LDT_PAGES (X86_LDT_BYTES / 4096U)

struct thread;
struct thread_linux_process;

/* Linux modify_ldt(2): func 0 read, 1 legacy write, 2 read default LDT,
 * 0x11 write. Returns bytes read/written or a negative Linux errno. */
int64_t x86_modify_ldt(struct thread *thread, uint32_t func, uint64_t ptr,
                       uint64_t bytecount);

/* Per-process LDT lifecycle and per-CPU LDTR activation. */
void x86_ldt_activate_process(struct thread_linux_process *process);
int x86_ldt_copy_process(struct thread_linux_process *child,
                         struct thread_linux_process *parent);
void x86_ldt_free_process(struct thread_linux_process *process);

#endif
