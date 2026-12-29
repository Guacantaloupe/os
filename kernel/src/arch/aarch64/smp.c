#include "../../smp.h"

#include "../../io.h"
#include "../../kprintf.h"
#include "../../../limine.h"
#include "../../mm/vmm.h"
#include "../../string.h"
#include "../../sync.h"

#define SMP_AP_ONLINE_POLL_LIMIT 100000000U

static percpu_t cpus[MAX_CPUS];
static struct limine_mp_response *mp_resp;
static volatile int cpu_count = 1;
static int guarded_stacks_ready;

volatile int smp_owner_tracking;
void *smp_current_owner_token(void) {
    percpu_t *pc = percpu_self();
    return pc ? pc->current : 0;
}

#define EXCEPTION_STACK_SIZE (5 * 4096ULL)
_Static_assert(VMM_KERNEL_STACK_SLOT_COUNT >=
                   THREAD_TABLE_LIMIT + MAX_CPUS * 2,
               "kernel stack arena must cover all threads and AArch64 per-CPU stacks");
_Static_assert(IDLE_STACK_SIZE / 4096 <= VMM_KERNEL_STACK_MAX_PAGES &&
                   EXCEPTION_STACK_SIZE / 4096 <= VMM_KERNEL_STACK_MAX_PAGES,
               "per-CPU stacks must fit guarded kernel-stack slots");

static int percpu_enable_guarded_stacks(percpu_t *pc) {
    if (!pc) return -1;
    void *idle = vmm_kernel_stack_alloc(IDLE_STACK_SIZE);
    if (!idle) return -1;
    void *exception = vmm_kernel_stack_alloc(EXCEPTION_STACK_SIZE);
    if (!exception) {
        vmm_kernel_stack_free(idle, IDLE_STACK_SIZE);
        return -1;
    }
    pc->idle_stack_base = idle;
    pc->idle_stack_top = (uint64_t)idle + IDLE_STACK_SIZE;
    pc->exception_stack_base = exception;
    pc->exception_stack_top = (uint64_t)exception + EXCEPTION_STACK_SIZE;
    return 0;
}

void smp_enable_guarded_stacks(void) {
    if (guarded_stacks_ready) return;
    if (percpu_enable_guarded_stacks(&cpus[0]) != 0)
        kpanic("aarch64 smp: failed to allocate guarded BSP stacks");
    guarded_stacks_ready = 1;
}

LIMINE_USED LIMINE_SECTION(".requests")
static volatile struct limine_mp_request mp_req = LIMINE_MP_REQUEST;

extern void aarch64_platform_cpu_init(void);
extern void aarch64_platform_send_reschedule_ipi(void);
extern void aarch64_ap_entry(struct limine_mp_info *info);

percpu_t *percpu_self(void) {
    percpu_t *pc;
    __asm__ volatile("mrs %0, tpidr_el1" : "=r"(pc));
    return pc;
}

static void percpu_setup(percpu_t *pc, uint32_t index, uint32_t cpu_id) {
    memset(pc, 0, sizeof(*pc));
    pc->self = pc;
    pc->cpu_index = index;
    pc->lapic_id = cpu_id;
    pc->idle_stack_base = pc->idle_stack;
    pc->idle_stack_top = (uint64_t)pc->idle_stack_base + IDLE_STACK_SIZE;
    pc->exception_stack_base = pc->exception_stack_boot;
    pc->exception_stack_top = (uint64_t)pc->exception_stack_base +
                              sizeof(pc->exception_stack_boot);
    if (guarded_stacks_ready && percpu_enable_guarded_stacks(pc) != 0)
        kpanic("aarch64 smp: failed to allocate guarded AP stacks");
}

void smp_early_init(void) {
    mp_resp = mp_req.response;
    uint32_t bsp_id = 0;
    if (mp_resp && mp_resp->cpus) {
        for (uint64_t i = 0; i < mp_resp->cpu_count; ++i) {
            struct limine_mp_info *info = mp_resp->cpus[i];
            if (info && info->mpidr == mp_resp->bsp_mpidr) {
                bsp_id = info->processor_id;
                break;
            }
        }
    }
    percpu_setup(&cpus[0], 0, bsp_id);
    cpus[0].online = 1;
    __asm__ volatile("msr tpidr_el1, %0\n\tisb" :: "r"(&cpus[0]) : "memory");
}

int smp_cpu_count(void) { return cpu_count; }

void smp_reschedule_thread(thread_t *t) {
    if (!t || !t->on_cpu) return;
    percpu_t *self = percpu_self();
    for (int i = 0; i < cpu_count; ++i) {
        percpu_t *pc = &cpus[i];
        if (!pc->online || pc == self) continue;
        if (pc->current == t || pc->switching_from == t) {
            /* GICv2 SGI filter 1 broadcasts to all other online CPUs. */
            aarch64_platform_send_reschedule_ipi();
            return;
        }
    }
}

void smp_debug_dump(void) {
    int count = cpu_count;
    for (int i = 0; i < count; ++i) {
        percpu_t *pc = &cpus[i];
        kprintf(" cpu%d[cur=%s sf=%s sw=%lu sc=%lu t=%lu]", i,
                pc->current && pc->current->name ? pc->current->name : "?",
                pc->switching_from && pc->switching_from->name
                    ? pc->switching_from->name
                    : "-",
                pc->dbg_sw, pc->dbg_sc, pc->dbg_ticks);
    }
    kprintf("\n");
}

void aarch64_ap_main(percpu_t *pc) {
    __asm__ volatile("msr tpidr_el1, %0\n\tisb" :: "r"(pc) : "memory");
    aarch64_platform_cpu_init();

    thread_t *idle = &pc->idle_thread;
    memset(idle, 0, sizeof(*idle));
    idle->name = "idle";
    idle->state = THREAD_RUNNING;
    idle->stack_base = pc->idle_stack_base;
    idle->stack_size = IDLE_STACK_SIZE;
    idle->kstack_top = pc->idle_stack_top;
    idle->pml4 = vmm_kernel_pml4();
    pc->current = idle;

    __sync_fetch_and_add(&cpu_count, 1);
    __sync_synchronize();
    __atomic_store_n(&pc->online, 1, __ATOMIC_RELEASE);
    kprintf("[cpu%lu] online\n", (uint64_t)pc->cpu_index);

    interrupts_enable();
    for (;;) cpu_halt();
}

void smp_start_aps(void) {
    if (!mp_resp || !mp_resp->cpus) {
        kprintf("smp: no Limine MP response, running single-CPU\n");
        return;
    }

    int want = 1;
    for (uint64_t i = 0; i < mp_resp->cpu_count && want < MAX_CPUS; ++i) {
        struct limine_mp_info *info = mp_resp->cpus[i];
        if (!info || info->mpidr == mp_resp->bsp_mpidr) continue;

        percpu_t *pc = &cpus[want];
        percpu_setup(pc, (uint32_t)want, info->processor_id);
        info->extra_argument = (uint64_t)pc;
        __sync_synchronize();
        info->goto_address = aarch64_ap_entry;
        ++want;
    }

    for (int i = 1; i < want; ++i) {
        uint32_t polls;
        for (polls = 0; polls < SMP_AP_ONLINE_POLL_LIMIT; ++polls) {
            if (__atomic_load_n(&cpus[i].online, __ATOMIC_ACQUIRE)) break;
            cpu_pause();
        }
        if (polls == SMP_AP_ONLINE_POLL_LIMIT)
            kpanic("smp: AArch64 cpu %lu failed to come online",
                   (uint64_t)cpus[i].cpu_index);
    }
    __sync_synchronize();
    kprintf("smp: %d AArch64 CPU(s) online\n", cpu_count);
}

void spin_stuck(const void *lock) {
    percpu_t *pc = percpu_self();
    kprintf("SPIN-STUCK cpu%d lock=%p caller=%p cur=%s\n",
            pc ? (int)pc->cpu_index : -1, lock,
            __builtin_return_address(0),
            pc && pc->current && pc->current->name ? pc->current->name : "?");
    interrupts_disable();
    for (;;) cpu_halt();
}
