#include "smp.h"

#include "../limine.h"
#include "arch/x86_64/apic.h"
#include "arch/x86_64/idt.h"
#include "io.h"
#include "kprintf.h"
#include "mm/vmm.h"
#include "string.h"
#include "sync.h"

#define TLB_SHOOTDOWN_ACK_POLL_LIMIT 100000000U
#define TLB_SHOOTDOWN_RETRY_INTERVAL 10000000U
#define SMP_AP_ONLINE_POLL_LIMIT 100000000U
#include "syscall/syscall.h"

#define IA32_FS_BASE 0xC0000100
#define IA32_GS_BASE 0xC0000101
#define IA32_KERNEL_GS_BASE 0xC0000102

static percpu_t cpus[MAX_CPUS];
static struct limine_mp_response *mp_resp;
static int cpu_count = 1;
static int guarded_stacks_ready;
static volatile uint64_t tlb_next_seq;
static spinlock_t tlb_shootdown_lock = SPINLOCK_INIT;

volatile int smp_owner_tracking;
void *smp_current_owner_token(void) {
    percpu_t *pc = percpu_self();
    return pc ? pc->current : 0;
}

#define IST_STACK_SIZE (5 * 4096ULL)
_Static_assert(VMM_KERNEL_STACK_SLOT_COUNT >=
                   THREAD_TABLE_LIMIT + MAX_CPUS * 4,
               "kernel stack arena must cover all threads and x86 per-CPU stacks");
_Static_assert(IDLE_STACK_SIZE / 4096 <= VMM_KERNEL_STACK_MAX_PAGES &&
                   IST_STACK_SIZE / 4096 <= VMM_KERNEL_STACK_MAX_PAGES,
               "per-CPU stacks must fit guarded kernel-stack slots");

static int percpu_enable_guarded_stacks(percpu_t *pc) {
    if (!pc) return -1;
    void *idle = vmm_kernel_stack_alloc(IDLE_STACK_SIZE);
    if (!idle) return -1;
    void *df = vmm_kernel_stack_alloc(IST_STACK_SIZE);
    void *nmi = vmm_kernel_stack_alloc(IST_STACK_SIZE);
    void *pf = vmm_kernel_stack_alloc(IST_STACK_SIZE);
    if (!df || !nmi || !pf) {
        if (pf) vmm_kernel_stack_free(pf, IST_STACK_SIZE);
        if (nmi) vmm_kernel_stack_free(nmi, IST_STACK_SIZE);
        if (df) vmm_kernel_stack_free(df, IST_STACK_SIZE);
        vmm_kernel_stack_free(idle, IDLE_STACK_SIZE);
        return -1;
    }
    pc->idle_stack_base = idle;
    pc->idle_stack_top = (uint64_t)idle + IDLE_STACK_SIZE;
    pc->df_stack_base = df;
    pc->nmi_stack_base = nmi;
    pc->page_fault_stack_base = pf;
    pc->tss.ist[DOUBLE_FAULT_IST - 1] = (uint64_t)df + IST_STACK_SIZE;
    pc->tss.ist[NMI_IST - 1] = (uint64_t)nmi + IST_STACK_SIZE;
    pc->tss.ist[PAGE_FAULT_IST - 1] = (uint64_t)pf + IST_STACK_SIZE;
    return 0;
}

void smp_enable_guarded_stacks(void) {
    if (guarded_stacks_ready) return;
    if (percpu_enable_guarded_stacks(&cpus[0]) != 0)
        kpanic("smp: failed to allocate guarded BSP stacks");
    guarded_stacks_ready = 1;
}

LIMINE_USED LIMINE_SECTION(".requests")
static volatile struct limine_mp_request mp_req = LIMINE_MP_REQUEST;

percpu_t *percpu_self(void) {
    percpu_t *p;
    __asm__("movq %%gs:0, %0" : "=r"(p));
    return p;
}

int smp_cpu_count(void) {
    return cpu_count;
}

void spin_stuck(const void *lock) {
    percpu_t *pc = percpu_self();
    spinlock_t *spin = (spinlock_t *)lock;
    thread_t *owner = spin ? (thread_t *)spin->owner_task : 0;
    kprintf("SPIN-STUCK cpu%d lock=%p caller=%p cur=%s owner=%s owner_pc=%p\n",
            pc ? (int)pc->cpu_index : -1, lock,
            __builtin_return_address(0),
            pc && pc->current && pc->current->name ? pc->current->name : "?",
            owner && owner->name ? owner->name : "?",
            spin ? spin->owner_pc : 0);
    for (;;) {
        __asm__ volatile("hlt");
    }
}

void smp_debug_dump(void) {
    for (int i = 0; i < cpu_count; i++) {
        percpu_t *pc = &cpus[i];
        thread_t *cur = pc->current;
        kprintf(" cpu%d[cur=%s rip=%lx state=%d sf=%s sw=%lu sc=%lu t=%lu",
                i,
                cur && cur->name ? cur->name : "?",
                cur ? cur->user_rip : 0,
                cur ? (int)cur->state : -1,
                pc->switching_from && pc->switching_from->name
                    ? pc->switching_from->name
                    : "-",
                pc->dbg_sw, pc->dbg_sc, pc->dbg_ticks);
        /* user_rip is only refreshed on exec/signal, so it cannot say whether
         * a thread is inside a syscall. Report the in-flight Linux syscall
         * (number and ticks spent in it) explicitly. */
        if (cur && cur->debug_in_syscall)
            kprintf(" sys=%u sysage=%lu", cur->debug_syscall_number,
                    apic_ticks() - cur->debug_syscall_tick);
        else
            kprintf(" sys=user");
        kprintf("]");
    }
    /* Lockless TLB-shootdown visibility: a request update published by
     * smp_tlb_shootdown_user_range() is complete only after every target has
     * acknowledged its NMI. If a target never acknowledges, the initiator
     * spins with interrupts disabled and the whole guest can stop. Report
     * the outstanding targets without taking the shootdown or scheduler
     * locks so the sampler still works in that state. */
    uint64_t tlb_seq = __atomic_load_n(&tlb_next_seq, __ATOMIC_ACQUIRE);
    uint32_t tlb_unacked = 0;
    uint64_t tlb_age = 0;
    for (int i = 0; i < cpu_count; i++) {
        percpu_t *pc = &cpus[i];
        if (!pc->online) continue;
        uint64_t request = __atomic_load_n(&pc->tlb_request_seq,
                                           __ATOMIC_ACQUIRE);
        uint64_t ack = __atomic_load_n(&pc->tlb_ack_seq, __ATOMIC_ACQUIRE);
        if (tlb_seq && request == tlb_seq && ack != tlb_seq) {
            tlb_unacked |= 1U << i;
            uint64_t tick = pc->tlb_request_tick;
            if (tick && apic_ticks() - tick > tlb_age)
                tlb_age = apic_ticks() - tick;
        }
    }
    if (tlb_seq && tlb_unacked &&
        tlb_seq == __atomic_load_n(&tlb_next_seq, __ATOMIC_ACQUIRE))
        kprintf(" tlb-pending seq=%lu unacked=%08x age=%lu",
                tlb_seq, tlb_unacked, tlb_age);
    kprintf("\n");
}

static void percpu_setup(percpu_t *pc, uint32_t index, uint32_t lapic_id) {
    memset(pc, 0, sizeof(*pc));
    pc->self = pc;
    pc->cpu_index = index;
    pc->lapic_id = lapic_id;
    pc->idle_stack_base = pc->idle_stack;
    pc->idle_stack_top = (uint64_t)pc->idle_stack_base + IDLE_STACK_SIZE;
    pc->df_stack_base = pc->df_stack;
    pc->nmi_stack_base = pc->nmi_stack;
    pc->page_fault_stack_base = pc->page_fault_stack;
    gdt_build(pc->gdt, &pc->tss,
              (uint64_t)pc->df_stack_base + sizeof(pc->df_stack),
              (uint64_t)pc->nmi_stack_base + sizeof(pc->nmi_stack),
              (uint64_t)pc->page_fault_stack_base +
                  sizeof(pc->page_fault_stack));
    if (guarded_stacks_ready && percpu_enable_guarded_stacks(pc) != 0)
        kpanic("smp: failed to allocate guarded AP stacks");
}

void smp_early_init(void) {
    struct limine_mp_response *mp = mp_req.response;
    mp_resp = mp;
    uint32_t bsp_id = mp ? mp->bsp_lapic_id : 0;
    percpu_setup(&cpus[0], 0, bsp_id);
    cpus[0].online = 1;
    wrmsr(IA32_FS_BASE, 0);
    if (rdmsr(IA32_FS_BASE) != 0)
        kpanic("smp: failed to clear BSP FS base");
    wrmsr(IA32_GS_BASE, (uint64_t)&cpus[0]);
    wrmsr(IA32_KERNEL_GS_BASE, 0);
    gdt_load_cpu(cpus[0].gdt, &cpus[0].tss);
    smp_owner_tracking = 1;
}

void smp_reschedule_thread(thread_t *t) {
    if (!t || !t->on_cpu) return;
    percpu_t *self = percpu_self();
    for (int i = 0; i < cpu_count; ++i) {
        percpu_t *pc = &cpus[i];
        if (!pc->online || pc == self) continue;
        if (pc->current == t || pc->switching_from == t)
            apic_send_reschedule(pc->lapic_id);
    }
}

int smp_thread_running_on_remote_cpu(const thread_t *t,
                                     uint32_t *cpu_index) {
    if (!t || !cpu_index) return 0;
    percpu_t *self = percpu_self();
    for (int i = 0; i < cpu_count; ++i) {
        percpu_t *pc = &cpus[i];
        if (pc->online && pc != self && pc->current == t) {
            *cpu_index = pc->cpu_index;
            return 1;
        }
    }
    return 0;
}

uint64_t smp_reschedule_ipi_handled_count(uint32_t cpu_index) {
    if (cpu_index >= (uint32_t)cpu_count) return 0;
    return __atomic_load_n(&cpus[cpu_index].reschedule_ipi_handled_count,
                           __ATOMIC_ACQUIRE);
}

void smp_revoke_user_io(thread_t *t) {
    if (!t || !t->user_rip) return;
    for (int i = 0; i < cpu_count; ++i) {
        percpu_t *pc = &cpus[i];
        if (!pc->online || pc->current != t) continue;
        tss_clear_io_range(&pc->tss, &pc->io_port_base,
                           &pc->io_port_count);
    }
}

void smp_tlb_shootdown_user_range(uint64_t root, uint64_t start,
                                 uint64_t pages) {
    if (!root || !pages) return;
    uint64_t flags = spin_lock_irqsave(&tlb_shootdown_lock);
    uint64_t seq = __atomic_add_fetch(&tlb_next_seq, 1, __ATOMIC_RELAXED);
    if (seq == 0) kpanic("smp: TLB shootdown sequence wrapped");

    /* The remote loop below skips the requesting CPU, so flush our own
     * translation before returning. Callers update leaf PTEs under VMM
     * locking; without this invalidate, a subsequent user access on this CPU
     * can still use the pre-update translation (mprotect write faults,
     * stale read-only entries, and huge-page remaps). */
    vmm_tlb_invalidate_local(root, start, pages);

    percpu_t *self = percpu_self();
    uint64_t request_tick = apic_ticks();
    for (int i = 0; i < cpu_count; ++i) {
        percpu_t *pc = &cpus[i];
        if (!pc->online || pc == self) continue;
        pc->tlb_request_root = root;
        pc->tlb_request_start = start;
        pc->tlb_request_pages = pages;
        pc->tlb_request_tick = request_tick;
        __atomic_store_n(&pc->tlb_request_seq, seq, __ATOMIC_RELEASE);
        apic_send_tlb_shootdown(pc->lapic_id);
    }
    for (int i = 0; i < cpu_count; ++i) {
        percpu_t *pc = &cpus[i];
        if (!pc->online || pc == self) continue;
        uint32_t polls;
        for (polls = 0; polls < TLB_SHOOTDOWN_ACK_POLL_LIMIT; ++polls) {
            if (__atomic_load_n(&pc->tlb_ack_seq, __ATOMIC_ACQUIRE) == seq)
                break;
            /* An NMI can be coalesced with an earlier pending NMI on some
             * virtual APICs. Retry delivery to this CPU while keeping the
             * request and its sequence unchanged. Never free pages until
             * every target has acknowledged the invalidation. */
            if (polls && polls % TLB_SHOOTDOWN_RETRY_INTERVAL == 0)
                apic_send_tlb_shootdown(pc->lapic_id);
            cpu_pause();
        }
        if (polls == TLB_SHOOTDOWN_ACK_POLL_LIMIT)
            kpanic("smp: cpu %lu failed to acknowledge TLB shootdown %lu",
                   (uint64_t)pc->cpu_index, seq);
    }
    spin_unlock_irqrestore(&tlb_shootdown_lock, flags);
}

void smp_tlb_shootdown_nmi(void) {
    /* NMI delivery avoids deadlock when a target CPU has interrupts masked
     * while holding sched_lock. This path intentionally avoids GS and locks. */
    uint32_t lapic_id = apic_current_lapic_id();
    if (lapic_id == UINT32_MAX) return;
    percpu_t *pc = 0;
    for (uint32_t i = 0; i < MAX_CPUS; ++i) {
        if (cpus[i].lapic_id == lapic_id && cpus[i].online) {
            pc = &cpus[i];
            break;
        }
    }
    if (!pc) return;
    uint64_t seq = __atomic_load_n(&pc->tlb_request_seq, __ATOMIC_ACQUIRE);
    if (!seq || seq == __atomic_load_n(&pc->tlb_ack_seq, __ATOMIC_RELAXED))
        return;
    vmm_tlb_invalidate_local(pc->tlb_request_root, pc->tlb_request_start,
                             pc->tlb_request_pages);
    __atomic_store_n(&pc->tlb_ack_seq, seq, __ATOMIC_RELEASE);
}

extern void ap_entry(void); /* smp_ap.S */

/* AP C entry: rdi = percpu (loaded by ap_entry from extra_argument). */
void ap_main(percpu_t *pc) {
    wrmsr(IA32_FS_BASE, 0);
    if (rdmsr(IA32_FS_BASE) != 0)
        kpanic("smp: failed to clear AP FS base");
    wrmsr(IA32_GS_BASE, (uint64_t)pc);
    wrmsr(IA32_KERNEL_GS_BASE, 0);
    vmm_cpu_init(); /* NXE is per-CPU; shared user PTEs depend on it. */
    gdt_load_cpu(pc->gdt, &pc->tss);
    idt_load();
    apic_init_cpu();
    syscall_init_cpu();

    thread_t *idle = &pc->idle_thread;
    idle->name = "idle";
    idle->state = THREAD_RUNNING;
    idle->stack_base = pc->idle_stack_base;
    idle->stack_size = IDLE_STACK_SIZE;
    idle->kstack_top = pc->idle_stack_top;
    idle->pml4 = vmm_kernel_pml4();
    pc->current = idle;
    pc->kstack = pc->idle_stack_top;

    kprintf("[cpu%lu] online (lapic id %lu)\n", (uint64_t)pc->cpu_index,
            (uint64_t)pc->lapic_id);
    __sync_fetch_and_add(&cpu_count, 1);
    __atomic_store_n(&pc->online, 1, __ATOMIC_RELEASE);

    __asm__ volatile("sti");
    for (;;) {
        cpu_halt();
    }
}

void smp_start_aps(void) {
    if (!mp_resp) {
        kprintf("smp: no MP response, running single-CPU\n");
        return;
    }

    int want = 1;
    for (uint64_t i = 0; i < mp_resp->cpu_count && want < MAX_CPUS; i++) {
        struct limine_mp_info *info = mp_resp->cpus[i];
        if (info->lapic_id == mp_resp->bsp_lapic_id) {
            continue;
        }
        percpu_t *pc = &cpus[want];
        percpu_setup(pc, (uint32_t)want, info->lapic_id);
        info->extra_argument = (uint64_t)pc;
        __sync_synchronize();
        info->goto_address = (void (*)(struct limine_mp_info *))ap_entry;
        want++;
    }

    /* Wait until every started AP reports online. */
    for (int i = 1; i < want; i++) {
        uint32_t polls;
        for (polls = 0; polls < SMP_AP_ONLINE_POLL_LIMIT; ++polls) {
            if (__atomic_load_n(&cpus[i].online, __ATOMIC_ACQUIRE)) break;
            __asm__ volatile("pause");
        }
        if (polls == SMP_AP_ONLINE_POLL_LIMIT)
            kpanic("smp: cpu %lu failed to come online",
                   (uint64_t)cpus[i].cpu_index);
    }
    kprintf("smp: %d cpu(s) online\n", cpu_count);
}
