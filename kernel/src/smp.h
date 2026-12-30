#ifndef KERNEL_SMP_H
#define KERNEL_SMP_H

#include <stdint.h>
#include <stddef.h>

#if defined(__x86_64__)
#include "arch/x86_64/gdt.h"
#endif
#include "sched/thread.h"

#define MAX_CPUS 8
#define IDLE_STACK_SIZE (16 * 1024)

/* Per-CPU data. Offsets 0/8/16/24 are read from assembly (syscall entry,
 * AP entry) and must not move. Access via GS base (percpu_self()). */
typedef struct percpu {
    struct percpu *self;      /* offset 0: gs:0 */
    uint64_t user_rsp_scratch; /* offset 8: gs:8 (syscall entry) */
    uint64_t kstack;          /* offset 16: gs:16 (syscall entry) */
    uint64_t idle_stack_top;  /* offset 24: read by ap_entry */
    uint64_t exception_stack_top; /* offset 32: AArch64 EL1 sync-fault stack */
    void *idle_stack_base;
    void *exception_stack_base;

    thread_t *current;
    thread_t *switching_from; /* outgoing thread of the in-flight switch */
    volatile uint64_t tlb_request_seq;
    volatile uint64_t tlb_ack_seq;
    uint64_t tlb_request_root;
    uint64_t tlb_request_start;
    uint64_t tlb_request_pages;
    uint64_t tlb_request_tick; /* debug: apic_ticks when the request was sent */
    thread_t idle_thread;
    uint64_t idle_stack[IDLE_STACK_SIZE / 8];
#if defined(__aarch64__)
    uint64_t exception_stack_boot[5 * 4096 / 8] __attribute__((aligned(16)));
#endif

    uint32_t cpu_index;
    uint32_t lapic_id;
    volatile uint32_t online;
    uint16_t io_port_base;
    uint16_t io_port_count;
    uint8_t smap_enabled; /* per-CPU user access protection state */
    uint8_t pan_enabled;  /* AArch64 Privileged Access Never state */

    volatile uint64_t dbg_sw; /* switching_from assignments */
    volatile uint64_t dbg_sc; /* switch_complete runs */
    volatile uint64_t dbg_ticks;
    volatile uint64_t reschedule_ipi_handled_count;

#if defined(__x86_64__)
    void *df_stack_base;
    void *nmi_stack_base;
    void *page_fault_stack_base;
    uint64_t gdt[GDT_ENTRY_COUNT];
    tss_t tss;
    uint8_t df_stack[5 * 4096] __attribute__((aligned(16)));
    uint8_t nmi_stack[5 * 4096] __attribute__((aligned(16)));
    uint8_t page_fault_stack[5 * 4096] __attribute__((aligned(16)));
#endif
} percpu_t;

/* Offsets consumed by syscall_entry.S and smp_ap.S. */
_Static_assert(offsetof(percpu_t, self) == 0 &&
                   offsetof(percpu_t, user_rsp_scratch) == 8 &&
                   offsetof(percpu_t, kstack) == 16 &&
                   offsetof(percpu_t, idle_stack_top) == 24 &&
                   offsetof(percpu_t, exception_stack_top) == 32,
               "per-CPU assembly prefix must remain stable");

/* BSP: parse the MP response, set up percpu[0] and the GS base.
 * Must run before sched_init(). */
void smp_early_init(void);
/* Replace per-CPU bootstrap stacks with guarded VMM mappings after vmm_init. */
void smp_enable_guarded_stacks(void);

/* Start all APs and wait until every CPU is online. */
void smp_start_aps(void);

percpu_t *percpu_self(void);
int smp_cpu_count(void);
void smp_debug_dump(void);
/* Nudge the CPU currently running `t` to reschedule after termination. */
void smp_reschedule_thread(thread_t *t);
/* Caller holds the scheduler lock. True only if a different online CPU is
 * currently executing `t` (not merely switching it out). */
int smp_thread_running_on_remote_cpu(const thread_t *t, uint32_t *cpu_index);
uint64_t smp_reschedule_ipi_handled_count(uint32_t cpu_index);
/* Remove live x86 port-I/O permission from any CPU currently running t.
 * Caller holds the scheduler lock. */
void smp_revoke_user_io(thread_t *t);
/* Flush user mappings from `root` on every online CPU before reuse. */
void smp_tlb_shootdown_user_range(uint64_t root, uint64_t start,
                                 uint64_t pages);
/* Called by the lock-free x86 TLB shootdown NMI; must not use GS or locks. */
void smp_tlb_shootdown_nmi(void);

#endif
