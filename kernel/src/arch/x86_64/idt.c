#include "idt.h"

#include "../../string.h"
#include "../../kprintf.h"
#include "../../mm/pmm.h"
#include "../../mm/vmm.h"
#include "../../sched/sched.h"
#include "../../syscall/syscall.h"
#include "../../smp.h"
#include "apic.h"
#include "gdt.h"

#include "x86_compat.h"

#define IDT_ENTRIES 256
#define GATE_FLAGS 0x8E /* present, ring 0, interrupt gate */
#define GATE_FLAGS_DPL3 0xEE /* present, ring 3, interrupt gate */

typedef struct {
    uint16_t offset_lo;
    uint16_t selector;
    uint8_t ist;
    uint8_t flags;
    uint16_t offset_mid;
    uint32_t offset_hi;
    uint32_t zero;
} __attribute__((packed)) idt_entry_t;

static idt_entry_t idt[IDT_ENTRIES] __attribute__((aligned(16)));

void idt_restore_user_gs(interrupt_frame_t *frame) {
    /* Keep maskable IRQs disabled until IRETQ restores user RSP and RFLAGS. */
    __asm__ volatile("cli" ::: "memory");
    if (!frame || (frame->cs & 3) != 3) return;

    uint64_t irq_flags = sched_lock_irqsave();
    thread_t *t = sched_current();
    int is_dead = t && t->state == THREAD_DEAD;
    /* Wine's new WoW64 threads alternate between 32-bit compatibility mode
     * (CS=0x23) and 64-bit code (CS=0x33) in the same address space, so the
     * frame selector, not the thread's initial mode, decides the return mode.
     * Both are DPL3 user code selectors and SS must stay the 32-bit user data
     * selector. Compatibility frames must carry low-4GiB RIP/RSP. */
    int user64_cs = frame->cs == GDT_USER64_CODE_SELECTOR;
    int user32_cs = frame->cs == GDT_USER32_CODE_SELECTOR;
    int valid = t && !is_dead && t->user_rip &&
                (user64_cs || user32_cs) &&
                frame->ss == GDT_USER_DATA_SELECTOR &&
                frame->rip < 0x0000800000000000ULL &&
                (!user32_cs ||
                 ((frame->rip >> 32) == 0 && (frame->rsp >> 32) == 0)) &&
                vmm_user_exec_ok(t->pml4, frame->rip) && frame->rsp != 0 &&
                vmm_user_range_ok(t->pml4, frame->rsp - 1, 1, 1);
    sched_unlock_irqrestore(irq_flags);
    if (!valid) {
        if (is_dead) {
            sched_tick();
            kpanic("dead user thread returned through an interrupt");
        }
        thread_fault_exit();
    }

    __asm__ volatile("swapgs" ::: "memory");
}

static void idt_set_gate_flags(int vector, void *handler, uint8_t ist,
                               uint8_t flags) {
    uint64_t addr = (uint64_t)handler;
    idt_entry_t *e = &idt[vector];
    e->offset_lo = addr & 0xFFFF;
    e->selector = GDT_KERNEL_CODE_SELECTOR;
    e->ist = ist;
    e->flags = flags;
    e->offset_mid = (addr >> 16) & 0xFFFF;
    e->offset_hi = (uint32_t)(addr >> 32);
    e->zero = 0;
}

void idt_set_gate(int vector, void *handler, uint8_t ist) {
    idt_set_gate_flags(vector, handler, ist, GATE_FLAGS);
}

void idt_set_gate_user(int vector, void *handler, uint8_t ist) {
    idt_set_gate_flags(vector, handler, ist, GATE_FLAGS_DPL3);
}

static _Noreturn void dump_and_halt(const char *name, interrupt_frame_t *f) {
    thread_t *t = sched_current();
    kprintf("EXCEPTION %s on cpu%d in thread %s (id %lu)\n  rip=%lx cs=%lx rflags=%lx rsp=%lx ss=%lx\n",
            name, percpu_self()->cpu_index, t && t->name ? t->name : "?",
            t ? t->id : 0, f->rip, f->cs, f->rflags, f->rsp, f->ss);
    halt();
}

static _Noreturn void terminate_user_or_halt(const char *name,
                                            interrupt_frame_t *f) {
    if ((f->cs & 3) == 3) {
        thread_t *t = sched_current();
        if (strcmp(name, "invalid opcode") == 0) {
            const volatile uint8_t *pc =
                (const volatile uint8_t *)(uintptr_t)f->rip;
            if ((f->rip & 0xFFFU) <= 0xFF8U) {
                uint64_t opcode = 0;
                for (unsigned int i = 0; i < 8; ++i)
                    opcode |= (uint64_t)pc[i] << (i * 8U);
                kprintf("USER FAULT opcode=%lx rsp=%lx\n", opcode, f->rsp);
                if (f->rsp < 0x0000000080000000ULL - 5 * sizeof(uint64_t)) {
                    const volatile uint64_t *stack =
                        (const volatile uint64_t *)(uintptr_t)f->rsp;
                    kprintf("USER FAULT stack=%lx %lx %lx %lx %lx\n",
                            stack[0], stack[1], stack[2], stack[3], stack[4]);
                }
            }
        }
        kprintf("USER FAULT %s: terminating group %lu after %s (id %lu) rip=%lx\n", name,
                t ? (t->group_id ? t->group_id : t->id) : 0,
                t && t->name ? t->name : "?", t ? t->id : 0, f->rip);
        thread_fault_exit();
    }
    dump_and_halt(name, f);
}

ISR void isr_divide_error_c(interrupt_frame_t *f) { terminate_user_or_halt("divide error", f); }
ISR void isr_debug_c(interrupt_frame_t *f) { terminate_user_or_halt("debug", f); }
ISR void isr_nmi_c(interrupt_frame_t *f) {
    (void)f;
    /* NMI may interrupt either side of SWAPGS. The shootdown path is lock-free
     * and locates its per-CPU request by LAPIC ID without consulting GS. */
    smp_tlb_shootdown_nmi();
}
ISR void isr_unexpected_interrupt_c(interrupt_frame_t *f) {
    apic_eoi();
    idt_restore_user_gs(f);
}
ISR void isr_breakpoint_c(interrupt_frame_t *f) {
    /* The kernel boot path uses INT3 as a trap-gate smoke check. Unlike a
     * faulting opcode, INT3 is one byte and resumes at the following byte. */
    if ((f->cs & 3) == 0) {
        thread_t *t = sched_current();
        kprintf("kernel breakpoint on cpu%u in thread %s (id %lu)\n",
                percpu_self()->cpu_index, t && t->name ? t->name : "?",
                t ? t->id : 0);
        f->rip++;
        return;
    }
    terminate_user_or_halt("breakpoint", f);
}
ISR void isr_overflow_c(interrupt_frame_t *f) { terminate_user_or_halt("overflow", f); }
ISR void isr_bound_range_c(interrupt_frame_t *f) {
    terminate_user_or_halt("bound range exceeded", f);
}
ISR void isr_invalid_opcode_c(interrupt_frame_t *f) { terminate_user_or_halt("invalid opcode", f); }
ISR void isr_device_not_available_c(interrupt_frame_t *f) { terminate_user_or_halt("device not available", f); }
ISR void isr_invalid_tss_c(interrupt_frame_t *f, uint64_t error) {
    (void)error;
    terminate_user_or_halt("invalid TSS", f);
}
ISR void isr_segment_not_present_c(interrupt_frame_t *f, uint64_t error) {
    (void)error;
    terminate_user_or_halt("segment not present", f);
}
ISR void isr_stack_segment_c(interrupt_frame_t *f, uint64_t error) {
    (void)error;
    terminate_user_or_halt("stack segment", f);
}
ISR void isr_double_fault_c(interrupt_frame_t *f, uint64_t error) {
    kprintf("EXCEPTION double fault, error %lx\n", error);
    dump_and_halt("double fault", f);
}
ISR void isr_machine_check_c(interrupt_frame_t *f) {
    dump_and_halt("machine check", f);
}
ISR void isr_general_protection_c(interrupt_frame_t *f, uint64_t error) {
    if ((f->cs & 3) == 3) {
        thread_t *t = sched_current();
        kprintf("USER FAULT general protection error=%lx: terminating group %lu after %s (id %lu) rip=%lx\n",
                error, t ? (t->group_id ? t->group_id : t->id) : 0,
                t && t->name ? t->name : "?", t ? t->id : 0, f->rip);
        thread_fault_exit();
    }
    kprintf("EXCEPTION general protection, error %lx\n", error);
    dump_and_halt("general protection", f);
}
ISR void isr_page_fault_c(interrupt_frame_t *f, uint64_t error) {
    uint64_t cr2;
    __asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
    thread_t *t = sched_current();
    /* A private file page is mapped read-only until its first write. Retry
     * the instruction after installing an owned private frame. This path also
     * covers kernel copy_to_user windows, where the fault has U=0 but the
     * logical mapping still carries the software write permission bit. */
    if (t && t->linux_process && (error & 3U) == 3U &&
        syscall_linux_mmap_cow_page_fault(t, cr2) != 0)
        return;
    if ((f->cs & 3) == 3) {
        uint32_t fs_low, fs_high;
        __asm__ volatile("rdmsr"
                         : "=a"(fs_low), "=d"(fs_high)
                         : "c"(0xC0000100U));
        uint64_t hardware_fs = ((uint64_t)fs_high << 32) | fs_low;
        kprintf("USER FAULT page fault at %lx error=%lx fs=%lx: terminating group %lu after %s (id %lu) rip=%lx\n",
                cr2, error, hardware_fs,
                t ? (t->group_id ? t->group_id : t->id) : 0,
                t && t->name ? t->name : "?", t ? t->id : 0, f->rip);
        if (t && t->linux_process) {
            thread_linux_process_t *process = t->linux_process;
            uint64_t fault_stack[6] = {0};
            for (uint64_t i = 0; i < 6; ++i) {
                uint64_t address = f->rsp + i * sizeof(uint64_t);
                uint64_t phys;
                if (address >= f->rsp &&
                    vmm_user_owned_phys(t->pml4, address, 0, &phys) == 0)
                    memcpy(&fault_stack[i],
                           (const void *)pmm_phys_to_virt(phys),
                           sizeof(fault_stack[i]));
            }
            kprintf("linux fault stack rsp=%lx: %lx %lx %lx %lx %lx %lx\n",
                    f->rsp, fault_stack[0], fault_stack[1], fault_stack[2],
                    fault_stack[3], fault_stack[4], fault_stack[5]);
            kprintf("linux fault state: fs=%lx brk=%lx..%lx current=%lx pages=%lu mmap_regions=%u mmap_pages=%lu\n",
                    t->fs_base, process->brk_base, process->brk_limit,
                    process->brk_current, process->brk_pages,
                    process->mmap_count, process->mmap_pages);
            uint64_t mmap_flags = spin_lock_irqsave(&process->mmap_lock);
            for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
                thread_linux_mmap_region_t *region = &process->mmaps[i];
                if (!region->pages || region->pages > UINT64_MAX / 4096U)
                    continue;
                uint64_t end = region->address + region->pages * 4096U;
                if (end < region->address) continue;
                if ((f->rip >= region->address && f->rip < end) ||
                    (cr2 >= region->address && cr2 < end))
                    kprintf("linux fault mapping: [%lx,%lx) pages=%lu prot=%x flags=%x\n",
                            region->address, end, region->pages,
                            region->prot, region->flags);
            }
            spin_unlock_irqrestore(&process->mmap_lock, mmap_flags);
        }
        thread_fault_exit();
    }
    if ((error & 5U) == 0) { /* non-present supervisor access */
        thread_t *t = sched_current();
        if (t && t->user_rip &&
            vmm_kernel_stack_guard_fault(t->stack_base, t->stack_size, cr2)) {
            kprintf("KERNEL STACK GUARD FAULT at %lx in driver group %lu (%s)\n",
                    cr2, t->group_id, t->name ? t->name : "?");
            dump_and_halt("driver kernel stack overflow", f);
        }
    }
    kprintf("EXCEPTION page fault at %lx, error %lx\n", cr2, error);
    dump_and_halt("page fault", f);
}
ISR void isr_x87_c(interrupt_frame_t *f) { terminate_user_or_halt("x87 floating point", f); }
ISR void isr_alignment_check_c(interrupt_frame_t *f, uint64_t error) {
    if ((f->cs & 3) == 3) {
        thread_t *t = sched_current();
        kprintf("USER FAULT alignment check error=%lx: terminating group %lu after %s (id %lu) rip=%lx\n",
                error, t ? (t->group_id ? t->group_id : t->id) : 0,
                t && t->name ? t->name : "?", t ? t->id : 0, f->rip);
        thread_fault_exit();
    }
    kprintf("EXCEPTION alignment check, error %lx\n", error);
    dump_and_halt("alignment check", f);
}
ISR void isr_simd_c(interrupt_frame_t *f) { terminate_user_or_halt("simd floating point", f); }
ISR void isr_control_protection_c(interrupt_frame_t *f, uint64_t error) {
    if ((f->cs & 3) == 3) {
        thread_t *t = sched_current();
        kprintf("USER FAULT control protection error=%lx: terminating group %lu after %s (id %lu) rip=%lx\n",
                error, t ? (t->group_id ? t->group_id : t->id) : 0,
                t && t->name ? t->name : "?", t ? t->id : 0, f->rip);
        thread_fault_exit();
    }
    kprintf("EXCEPTION control protection, error %lx\n", error);
    dump_and_halt("control protection", f);
}
ISR void isr_virtualization_c(interrupt_frame_t *f) {
    terminate_user_or_halt("virtualization exception", f);
}
ISR void isr_vmm_communication_c(interrupt_frame_t *f, uint64_t error) {
    (void)error;
    terminate_user_or_halt("virtualization communication", f);
}
ISR void isr_security_exception_c(interrupt_frame_t *f, uint64_t error) {
    (void)error;
    terminate_user_or_halt("security exception", f);
}

extern void isr_divide_error_entry(void), isr_debug_entry(void);
extern void isr_nmi_entry(void);
extern void isr_unexpected_interrupt_entry(void);
extern void isr_breakpoint_entry(void), isr_overflow_entry(void);
extern void isr_bound_range_entry(void), isr_machine_check_entry(void);
extern void isr_invalid_opcode_entry(void), isr_device_not_available_entry(void);
extern void isr_double_fault_entry(void), isr_general_protection_entry(void);
extern void isr_page_fault_entry(void), isr_x87_entry(void);
extern void isr_alignment_check_entry(void), isr_simd_entry(void);
extern void isr_invalid_tss_entry(void), isr_segment_not_present_entry(void);
extern void isr_stack_segment_entry(void), isr_control_protection_entry(void);
extern void isr_virtualization_entry(void), isr_vmm_communication_entry(void);
extern void isr_security_exception_entry(void);

/* User exceptions use full-register wrappers that deliver Linux signal
 * frames. Kernel-mode exceptions continue through the original ISR entries. */
extern void isr_divide_error_user_entry(void), isr_debug_user_entry(void);
extern void isr_breakpoint_user_entry(void), isr_overflow_user_entry(void);
extern void isr_bound_range_user_entry(void);
extern void isr_invalid_opcode_user_entry(void);
extern void isr_device_not_available_user_entry(void);
extern void isr_invalid_tss_user_entry(void);
extern void isr_segment_not_present_user_entry(void);
extern void isr_stack_segment_user_entry(void);
extern void isr_general_protection_user_entry(void);
extern void isr_page_fault_user_entry(void), isr_x87_user_entry(void);
extern void isr_alignment_check_user_entry(void), isr_simd_user_entry(void);
extern void isr_virtualization_user_entry(void);
extern void isr_control_protection_user_entry(void);
extern void isr_vmm_communication_user_entry(void);
extern void isr_security_exception_user_entry(void);

void idt_init(void) {
    idt_set_gate(0, isr_divide_error_user_entry, 0);
    idt_set_gate(1, isr_debug_user_entry, 0);
    idt_set_gate(2, isr_nmi_entry, NMI_IST);
    idt_set_gate_user(3, isr_breakpoint_user_entry, 0);
    idt_set_gate(4, isr_overflow_user_entry, 0);
    idt_set_gate(5, isr_bound_range_user_entry, 0);
    idt_set_gate(6, isr_invalid_opcode_user_entry, 0);
    idt_set_gate(7, isr_device_not_available_user_entry, 0);
    idt_set_gate(8, isr_double_fault_entry, DOUBLE_FAULT_IST);
    idt_set_gate(10, isr_invalid_tss_user_entry, 0);
    idt_set_gate(11, isr_segment_not_present_user_entry, 0);
    idt_set_gate(12, isr_stack_segment_user_entry, 0);
    idt_set_gate(13, isr_general_protection_user_entry, 0);
    idt_set_gate(14, isr_page_fault_user_entry, PAGE_FAULT_IST);
    idt_set_gate(16, isr_x87_user_entry, 0);
    idt_set_gate(17, isr_alignment_check_user_entry, 0);
    idt_set_gate(18, isr_machine_check_entry, 0);
    idt_set_gate(19, isr_simd_user_entry, 0);
    idt_set_gate(20, isr_virtualization_user_entry, 0);
    idt_set_gate(21, isr_control_protection_user_entry, 0);
    idt_set_gate(29, isr_vmm_communication_user_entry, 0);
    idt_set_gate(30, isr_security_exception_user_entry, 0);
    for (int vector = 32; vector < IDT_ENTRIES; ++vector)
        idt_set_gate(vector, isr_unexpected_interrupt_entry, 0);

    /* i386 compatibility syscall gate. The entry runs in 64-bit mode, saves
     * the 32-bit register set, and IRETQs back to CS=0x23. Placed after the
     * default vector loop so it replaces the unexpected-interrupt stub. */
    extern void x86_compat_int80_entry(void);
    idt_set_gate_user(0x80, x86_compat_int80_entry, 0);

    idt_load();
}

void idt_load(void) {
    struct {
        uint16_t limit;
        uint64_t base;
    } __attribute__((packed)) idtr = { sizeof(idt) - 1, (uint64_t)idt };
    __asm__ volatile("lidt %0" : : "m"(idtr));
}
