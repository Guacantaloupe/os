#include "../../io.h"
#include "../../../include/abi/syscall.h"
#include "../../kprintf.h"
#include "../../sched/sched.h"
#include "../../smp.h"
#include "../../string.h"
#include "../../mm/pmm.h"
#include "../../mm/vmm.h"
#include "../../obj/cap.h"
#include "../../obj/device.h"
#include "../../obj/endpoint.h"
#include "../../obj/irq.h"
#include "../../obj/mmio.h"
#include "fdt.h"
#include "platform_irq.h"

#define GICD_CTLR 0x000
#define GICD_TYPER 0x004
#define GICD_ISENABLER 0x100
#define GICD_ICENABLER 0x180
#define GICD_ICPENDR 0x280
#define GICD_IPRIORITYR 0x400
#define GICD_ITARGETSR 0x800
#define GICD_ICFGR 0xC00
#define GICD_SGIR 0xF00
#define GICC_CTLR 0x000
#define GICC_PMR 0x004
#define GICC_IAR 0x00C
#define GICC_EOIR 0x010
#define GICD_CTLR_RWP (1U << 31)
#define TIMER_IRQ 30
#define RESCHEDULE_SGI 1
#define GIC_RWP_TIMEOUT 1000000U

static volatile uint32_t *gicd;
static volatile uint32_t *gicc;
static volatile uint64_t timer_ticks;
static uint64_t timer_interval;
static uint32_t gic_irq_limit = 32;
static uint32_t gic_cpu_count = 1;
static uint8_t gic_boot_cpu_target_mask;
static uint64_t gicd_phys_base;
static uint64_t gicc_phys_base;
static irq_obj_t irq_table[1020];
static uint8_t authorized_spi[1020];
typedef struct {
    aarch64_kernel_irq_handler_t handler;
    void *context;
    uint32_t active;
    uint8_t retiring;
} kernel_irq_handler_t;
static kernel_irq_handler_t kernel_irq_handlers[1020];
static spinlock_t kernel_irq_handler_lock = SPINLOCK_INIT;
static endpoint_t *supervisor_endpoint;

static int gic_irq_set_enabled(uint32_t id, int enabled);
static void gic_irq_mask_or_panic(uint32_t id);

int aarch64_platform_authorize_spi(uint32_t line) {
    if (line < 32U || line >= 1020U || gicd) return -1;
    if (authorized_spi[line]) return 0;
    authorized_spi[line] = 1;
    return 0;
}

int aarch64_platform_spi_supported(uint32_t line) {
    if (!gicd || line < 32U || line >= gic_irq_limit || line >= 1020U)
        return 0;
    uint64_t flags = spin_lock_irqsave(&kernel_irq_handler_lock);
    int supported = !kernel_irq_handlers[line].handler &&
                    !kernel_irq_handlers[line].retiring;
    spin_unlock_irqrestore(&kernel_irq_handler_lock, flags);
    return supported;
}

int aarch64_platform_irq_handler_install(
    uint32_t line, aarch64_kernel_irq_handler_t handler, void *context) {
    return aarch64_platform_irq_handler_install_ex(line, handler, context, 0);
}

int aarch64_platform_irq_handler_install_ex(
    uint32_t line, aarch64_kernel_irq_handler_t handler, void *context,
    int edge_triggered) {
    sched_lock();
    if (!handler || !gicd || line < 32U || line >= gic_irq_limit ||
        line >= 1020U || line == TIMER_IRQ || irq_table[line].in_use ||
        irq_table[line].quarantined ||
        (edge_triggered != 0 && edge_triggered != 1)) {
        sched_unlock();
        return -1;
    }
    uint64_t flags = spin_lock_irqsave(&kernel_irq_handler_lock);
    kernel_irq_handler_t *slot = &kernel_irq_handlers[line];
    if (slot->handler || slot->retiring || slot->active) {
        spin_unlock_irqrestore(&kernel_irq_handler_lock, flags);
        sched_unlock();
        return -1;
    }
    slot->context = context;
    slot->handler = handler;
    __asm__ volatile("dsb sy" ::: "memory");
    spin_unlock_irqrestore(&kernel_irq_handler_lock, flags);

    uint32_t config_index = line / 16U;
    uint32_t config_shift = (line % 16U) * 2U;
    uint32_t config = gicd[GICD_ICFGR / 4U + config_index];
    config &= ~(2U << config_shift);
    if (edge_triggered) config |= 2U << config_shift;
    gicd[GICD_ICFGR / 4U + config_index] = config;
    gicd[GICD_ICPENDR / 4U + line / 32U] = 1U << (line % 32U);
    ((volatile uint8_t *)gicd)[GICD_IPRIORITYR + line] = 0x80U;
    if (gic_cpu_count > 1U)
        ((volatile uint8_t *)gicd)[GICD_ITARGETSR + line] =
            gic_boot_cpu_target_mask;
    __asm__ volatile("dsb sy" ::: "memory");
    if (gic_irq_set_enabled(line, 1) != 0) {
        sched_unlock();
        (void)aarch64_platform_irq_handler_remove(line, handler);
        return -1;
    }
    sched_unlock();
    return 0;
}

int aarch64_platform_irq_handler_remove(
    uint32_t line, aarch64_kernel_irq_handler_t handler) {
    if (!gicd || line < 32U || line >= gic_irq_limit || line >= 1020U ||
        !handler) return -1;
    gic_irq_mask_or_panic(line);
    uint64_t flags = spin_lock_irqsave(&kernel_irq_handler_lock);
    kernel_irq_handler_t *slot = &kernel_irq_handlers[line];
    if (slot->handler != handler || slot->retiring) {
        spin_unlock_irqrestore(&kernel_irq_handler_lock, flags);
        return -1;
    }
    slot->retiring = 1;
    slot->handler = 0;
    slot->context = 0;
    spin_unlock_irqrestore(&kernel_irq_handler_lock, flags);
    for (;;) {
        flags = spin_lock_irqsave(&kernel_irq_handler_lock);
        uint32_t active = slot->active;
        if (!active) *slot = (kernel_irq_handler_t){0};
        spin_unlock_irqrestore(&kernel_irq_handler_lock, flags);
        if (!active) break;
        if (sched_current()) sched_yield();
        else cpu_halt();
    }
    return 0;
}

int aarch64_platform_irq_handler_set_enabled(
    uint32_t line, aarch64_kernel_irq_handler_t handler, int enabled) {
    if (!gicd || line < 32U || line >= gic_irq_limit || line >= 1020U ||
        !handler || (enabled != 0 && enabled != 1)) return -1;
    uint64_t flags = spin_lock_irqsave(&kernel_irq_handler_lock);
    kernel_irq_handler_t *slot = &kernel_irq_handlers[line];
    if (slot->handler != handler || slot->retiring) {
        spin_unlock_irqrestore(&kernel_irq_handler_lock, flags);
        return -1;
    }
    int rc = gic_irq_set_enabled(line, enabled);
    spin_unlock_irqrestore(&kernel_irq_handler_lock, flags);
    return rc;
}

int aarch64_platform_set_gic_regs(uint64_t distributor_base,
                                  uint64_t distributor_size,
                                  uint64_t cpu_interface_base,
                                  uint64_t cpu_interface_size) {
    uint64_t distributor_pages =
        (distributor_size + PAGE_SIZE - 1) / PAGE_SIZE;
    uint64_t cpu_interface_pages =
        (cpu_interface_size + PAGE_SIZE - 1) / PAGE_SIZE;
    if (gicd || gicc || !distributor_base || !cpu_interface_base ||
        (distributor_base & 0xFFFU) || (cpu_interface_base & 0xFFFU) ||
        distributor_size < 0x1000U || cpu_interface_size < 0x1000U ||
        distributor_size > FDT_MMIO_REGION_MAX_SIZE ||
        cpu_interface_size > FDT_MMIO_REGION_MAX_SIZE ||
        distributor_base > UINT64_MAX - 0x1000U ||
        cpu_interface_base > UINT64_MAX - 0x1000U ||
        !pmm_phys_range_is_device_mmio(distributor_base, distributor_pages) ||
        !pmm_phys_range_is_device_mmio(cpu_interface_base, cpu_interface_pages))
        return -1;
    /* These pages control interrupt routing and CPU interrupt delivery.
     * Keep them unavailable to any user MMIO capability, including future
     * architecture-neutral driver paths. */
    if (mmio_protect_phys_range(distributor_base, distributor_pages) != 0 ||
        mmio_protect_phys_range(cpu_interface_base, cpu_interface_pages) != 0)
        return -1;
    gicd_phys_base = distributor_base;
    gicc_phys_base = cpu_interface_base;
    return 0;
}

static void gic_wait_rwp(const char *operation) {
    for (uint32_t i = 0; i < GIC_RWP_TIMEOUT; ++i) {
        if (!(gicd[GICD_CTLR / 4] & GICD_CTLR_RWP)) return;
        cpu_pause();
    }
    kpanic("aarch64: GIC distributor RWP timeout during %s", operation);
}

static int gic_irq_set_enabled(uint32_t id, int enabled) {
    if (id >= gic_irq_limit || id >= 1020U) return -1;
    uint32_t word = id / 32U;
    uint32_t bit = 1U << (id % 32U);
    gicd[(enabled ? GICD_ISENABLER : GICD_ICENABLER) / 4 + word] = bit;
    __asm__ volatile("dsb sy" ::: "memory");
    int actual = (gicd[GICD_ISENABLER / 4 + word] & bit) != 0;
    return actual == (enabled != 0) ? 0 : -1;
}

static void gic_irq_mask_or_panic(uint32_t id) {
    if (gic_irq_set_enabled(id, 0) != 0)
        kpanic("aarch64: GIC failed to mask IRQ %lu", (uint64_t)id);
}

static inline uint64_t cntfrq(void) {
    uint64_t v; __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(v)); return v;
}
static inline uint64_t cntpct(void) {
    uint64_t v; __asm__ volatile("mrs %0, cntpct_el0" : "=r"(v)); return v;
}

int aarch64_platform_stall_microseconds(uint32_t microseconds) {
    if (microseconds > KERNEL_CLOCK_STALL_MAX_US) return -1;
    if (!microseconds) return 0;
    uint64_t frequency = cntfrq();
    if (frequency < 1000000ULL ||
        frequency > (UINT64_MAX - 999999ULL) / microseconds)
        return -1;
    uint64_t counter_ticks =
        (frequency * microseconds + 999999ULL) / 1000000ULL;
    if (!counter_ticks || counter_ticks >= (1ULL << 63)) return -1;

    uint64_t flags = arch_irq_save();
    uint64_t start = cntpct();
    while (cntpct() - start < counter_ticks) cpu_pause();
    arch_irq_restore(flags);
    return 0;
}

uint64_t apic_ticks(void) { return timer_ticks; }
void apic_eoi(void) { /* EOI is issued by the common IRQ wrapper. */ }

void aarch64_platform_early_init(void) {
    extern void aarch64_vectors_install(void);
    aarch64_vectors_install();
    uint64_t mair;
    __asm__ volatile("mrs %0, mair_el1" : "=r"(mair));
    mair &= ~(0xffULL << 8);
    __asm__ volatile("msr mair_el1, %0\n\tisb" :: "r"(mair) : "memory");
}

void aarch64_platform_cpu_init(void) {
    if (!gicd || !gicc) kpanic("aarch64: GIC interfaces are not mapped");
    extern void aarch64_vectors_install(void);
    aarch64_vectors_install();
    uint64_t mair;
    __asm__ volatile("mrs %0, mair_el1" : "=r"(mair));
    mair &= ~(0xffULL << 8);
    __asm__ volatile("msr mair_el1, %0\n\tisb" :: "r"(mair) : "memory");
    /* Advanced SIMD/FP state is saved per thread by context_switch. Allow
     * EL0 and EL1 FP/NEON access; keep SVE/SME trapped until their scalable
     * vector/matrix state is included in that context. */
    uint64_t cpacr;
    __asm__ volatile("mrs %0, cpacr_el1" : "=r"(cpacr));
    cpacr = (cpacr & ~((3ULL << 20) | (3ULL << 16) | (3ULL << 24))) |
            (3ULL << 20);
    __asm__ volatile("msr cpacr_el1, %0\n\tisb" :: "r"(cpacr) : "memory");

    /* WXN prevents EL1 from executing writable mappings. PAN blocks EL1 data
     * accesses to EL0 pages. SPAN=0 makes exception entry re-enable PAN,
     * including interrupts during a user-copy window. */
    percpu_t *pc = percpu_self();
    pc->pan_enabled = 0;
    uint64_t sctlr;
    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
    sctlr |= 1ULL << 19; /* SCTLR_EL1.WXN */
    uint64_t mmfr1;
    __asm__ volatile("mrs %0, id_aa64mmfr1_el1" : "=r"(mmfr1));
    if (((mmfr1 >> 20) & 0xF) != 0) {
        sctlr &= ~(1ULL << 23); /* SCTLR_EL1.SPAN = set PAN on EL1 entry */
    }
    __asm__ volatile("msr sctlr_el1, %0\n\tisb"
                     :: "r"(sctlr) : "memory");
    if (((mmfr1 >> 20) & 0xF) != 0) {
        __asm__ volatile(".arch_extension pan\n\tmsr pan, #1\n\tisb"
                         ::: "memory");
        pc->pan_enabled = 1;
    }
    /* PPI state is banked per CPU. Remove firmware leftovers before enabling
     * only the kernel's timer PPI; SGIs are architecturally always enabled. */
    gicd[GICD_ICENABLER / 4] = 0xFFFF0000U;
    gicd[GICD_ICPENDR / 4] = 0xFFFF0000U;
    __asm__ volatile("dsb sy" ::: "memory");
    gic_wait_rwp("per-CPU PPI quiesce");
    if (gicd[GICD_ISENABLER / 4] & 0xFFFF0000U)
        kpanic("aarch64: firmware PPI remained enabled on cpu%lu",
               (uint64_t)pc->cpu_index);
    gicc[GICC_PMR / 4] = 0xFF;
    if (gicc[GICC_PMR / 4] != 0xFFU)
        kpanic("aarch64: GIC priority mask readback failed on cpu%lu",
               (uint64_t)pc->cpu_index);
    gicc[GICC_CTLR / 4] = 1;
    __asm__ volatile("dsb sy\n\tisb" ::: "memory");
    if ((gicc[GICC_CTLR / 4] & 1U) == 0)
        kpanic("aarch64: GIC CPU interface failed to enable on cpu%lu",
               (uint64_t)pc->cpu_index);
    gicd[GICD_ISENABLER / 4] = 1U << RESCHEDULE_SGI;
    ((volatile uint8_t *)gicd)[GICD_IPRIORITYR + TIMER_IRQ] = 0x80;
    gicd[GICD_ISENABLER / 4 + TIMER_IRQ / 32] = 1U << (TIMER_IRQ % 32);
    __asm__ volatile("dsb sy" ::: "memory");
    if (!(gicd[GICD_ISENABLER / 4] & (1U << RESCHEDULE_SGI)))
        kpanic("aarch64: reschedule SGI unavailable on cpu%lu",
               (uint64_t)pc->cpu_index);
    if (((volatile uint8_t *)gicd)[GICD_IPRIORITYR + TIMER_IRQ] != 0x80U)
        kpanic("aarch64: timer PPI priority readback failed on cpu%lu",
               (uint64_t)pc->cpu_index);
    if (!(gicd[GICD_ISENABLER / 4 + TIMER_IRQ / 32] &
          (1U << (TIMER_IRQ % 32))))
        kpanic("aarch64: timer PPI failed to enable on cpu%lu",
               (uint64_t)pc->cpu_index);
    timer_interval = cntfrq() / KERNEL_CLOCK_TICK_HZ;
    uint64_t deadline = cntpct() + timer_interval;
    __asm__ volatile("msr cntp_cval_el0, %0\n\tmsr cntp_ctl_el0, %1\n\tisb"
                     :: "r"(deadline), "r"(1ULL) : "memory");
}

void aarch64_platform_send_reschedule_ipi(void) {
    /* Target-list filter 01: every CPU except the sender. */
    __asm__ volatile("dsb ish" ::: "memory");
    gicd[GICD_SGIR / 4] = (1U << 24) | RESCHEDULE_SGI;
    __asm__ volatile("dsb sy" ::: "memory");
}

void aarch64_platform_init(void) {
    if (!gicd_phys_base || !gicc_phys_base)
        kpanic("aarch64: GIC register windows were not discovered from DTB");
    gicd = (volatile uint32_t *)vmm_map_mmio(gicd_phys_base, 0x1000);
    gicc = (volatile uint32_t *)vmm_map_mmio(gicc_phys_base, 0x1000);
    if (!gicd || !gicc) kpanic("aarch64: failed to map GIC distributor/CPU interface");
    /* Do not inherit firmware-enabled shared SPIs or stale pending state. */
    gicd[GICD_CTLR / 4] = 0;
    __asm__ volatile("dsb sy" ::: "memory");
    uint32_t register_count = (gicd[GICD_TYPER / 4] & 0x1FU) + 1U;
    gic_cpu_count = ((gicd[GICD_TYPER / 4] >> 5) & 7U) + 1U;
    gic_irq_limit = register_count * 32U;
    if (gic_irq_limit > 1020U) gic_irq_limit = 1020U;
    if (gic_irq_limit < 32U)
        kpanic("aarch64: invalid GIC interrupt count");
    volatile uint8_t *gicd_bytes = (volatile uint8_t *)gicd;
    for (uint32_t id = 0; id < 32U; ++id)
        gic_boot_cpu_target_mask |= gicd_bytes[GICD_ITARGETSR + id];
    if (gic_cpu_count > 1U && !gic_boot_cpu_target_mask)
        kpanic("aarch64: GIC has multiple CPUs but no boot CPU target mask");
    for (uint32_t reg = 1; reg < register_count; ++reg) {
        gicd[GICD_ICENABLER / 4 + reg] = UINT32_MAX;
        gicd[GICD_ICPENDR / 4 + reg] = UINT32_MAX;
    }
    /* The Device API currently authorizes only level-high SPIs. Normalize
     * every shared SPI trigger field to level-sensitive before enabling the
     * distributor, rather than inheriting firmware edge configuration. */
    for (uint32_t reg = 2; reg < register_count * 2U; ++reg)
        gicd[GICD_ICFGR / 4 + reg] = 0;
    __asm__ volatile("dsb sy\n\tisb" ::: "memory");
    gic_wait_rwp("shared SPI quiesce");
    gicd[GICD_CTLR / 4] = 1;
    aarch64_platform_cpu_init();
    kprintf("aarch64: GICv2 + EL1 physical timer at %lu Hz\n", cntfrq());
}

void aarch64_irq_dispatch(void *frame) {
    struct exception_frame { uint64_t x[31]; uint64_t elr, spsr; };
    struct exception_frame *f = frame;
    int from_user = f && ((f->spsr & 0xFU) == 0);
    thread_t *interrupted = from_user ? sched_current() : 0;
    if (interrupted) {
        uint64_t user_sp;
        __asm__ volatile("mrs %0, sp_el0" : "=r"(user_sp));
        interrupted->user_rsp = user_sp;
    }
    uint32_t iar = gicc[GICC_IAR / 4];
    uint32_t id = iar & 0x3ff;
    if (id == RESCHEDULE_SGI) {
        gicc[GICC_EOIR / 4] = iar;
        sched_reschedule_ipi();
        if (interrupted && sched_current() == interrupted)
            __asm__ volatile("msr sp_el0, %0" :: "r"(interrupted->user_rsp)
                             : "memory");
        return;
    }
    if (id == TIMER_IRQ) {
        percpu_t *pc = percpu_self();
        pc->dbg_ticks++;
        if (pc->cpu_index == 0) timer_ticks++;
        uint64_t deadline = cntpct() + timer_interval;
        __asm__ volatile("msr cntp_cval_el0, %0\n\tmsr cntp_ctl_el0, %1\n\tisb"
                         :: "r"(deadline), "r"(1ULL) : "memory");
        gicc[GICC_EOIR / 4] = iar;
        if (pc->cpu_index == 0) irq_watchdog_tick(timer_ticks);
        sched_tick();
        if (interrupted && sched_current() == interrupted)
            __asm__ volatile("msr sp_el0, %0" :: "r"(interrupted->user_rsp)
                             : "memory");
        return;
    }
    if (id < 1020) {
        aarch64_kernel_irq_handler_t kernel_handler = 0;
        void *kernel_context = 0;
        uint64_t handler_flags = spin_lock_irqsave(&kernel_irq_handler_lock);
        kernel_irq_handler_t *kernel_slot = &kernel_irq_handlers[id];
        if (kernel_slot->handler && !kernel_slot->retiring) {
            if (kernel_slot->active == UINT32_MAX)
                kpanic("aarch64: kernel IRQ active count overflow");
            kernel_slot->active++;
            kernel_handler = kernel_slot->handler;
            kernel_context = kernel_slot->context;
        }
        spin_unlock_irqrestore(&kernel_irq_handler_lock, handler_flags);
        if (kernel_handler) {
            (void)kernel_handler(kernel_context);
            handler_flags = spin_lock_irqsave(&kernel_irq_handler_lock);
            if (!kernel_irq_handlers[id].active)
                kpanic("aarch64: kernel IRQ active count underflow");
            kernel_irq_handlers[id].active--;
            spin_unlock_irqrestore(&kernel_irq_handler_lock, handler_flags);
            gicc[GICC_EOIR / 4] = iar;
            if (interrupted && sched_current() == interrupted)
                __asm__ volatile("msr sp_el0, %0" :: "r"(interrupted->user_rsp)
                                 : "memory");
            return;
        }
        irq_obj_t *irq = &irq_table[id];
        uint64_t irq_flags = sched_lock_irqsave();
        if (irq->in_use && irq->ep &&
            irq_note_event_locked(irq, timer_ticks)) {
            uint64_t owner_id = irq->owner_id;
            irq->storm_report_pending = 1;
            irq_cap_revoke(OBJ_IRQ, irq, CAP_WRITE);
            (void)sched_kill_user_group_locked(owner_id);
            int killed_current = sched_current() &&
                                 sched_current()->state == THREAD_DEAD;
            gicc[GICC_EOIR / 4] = iar;
            sched_unlock_irqrestore(irq_flags);
            if (killed_current) sched_tick();
            if (interrupted && sched_current() == interrupted)
                __asm__ volatile("msr sp_el0, %0"
                                 :: "r"(interrupted->user_rsp) : "memory");
            return;
        }
        if (irq->in_use && irq->ep && !irq->pending) {
            ipc_msg_t msg = { .label = id,
                              .data = {0, 0, IRQ_MSG_EVENT_TAG},
                              .cap_handle = -1 };
            irq->pending = 1;
            irq->pending_since = timer_ticks;
            irq->delivered = 0;
            irq->timeout_notified = 0;
            if (!irq->backpressure_masked) {
                gic_irq_mask_or_panic(id);
                irq->backpressure_masked = 1;
            }
            if (endpoint_try_deliver_locked(irq->ep, &msg))
                irq->delivered = 1;
        } else if (!irq->in_use || !irq->ep) {
            /* Never let an unexpected level-triggered PPI/SPI retrigger
             * indefinitely after its EOI. SGIs are architecturally always
             * enabled and cannot be masked through GICD. */
            if (id >= 16) {
                gic_irq_mask_or_panic(id);
            }
        }
        sched_unlock_irqrestore(irq_flags);
        gicc[GICC_EOIR / 4] = iar;
    }
    if (interrupted && sched_current() == interrupted)
        __asm__ volatile("msr sp_el0, %0" :: "r"(interrupted->user_rsp)
                         : "memory");
}

void aarch64_sync_dispatch(void *raw) {
    thread_linux_aarch64_clone_frame_t *f = raw;
    uint64_t esr;
    __asm__ volatile("mrs %0, esr_el1" : "=r"(esr));
    uint64_t previous_mode = f->spsr & 0xFU;
    if (((esr >> 26) & 0x3f) == 0x15 && previous_mode == 0) {
        extern uint64_t syscall_dispatch(uint64_t, uint64_t, uint64_t, uint64_t,
                                         uint64_t, uint64_t, uint64_t);
        thread_t *t = sched_current();
        uint64_t user_sp = 0;
        __asm__ volatile("mrs %0, sp_el0" : "=r"(user_sp));
        if (!t || !user_sp) thread_fault_exit();
        t->user_rsp = user_sp;
        if (t->linux_process)
            t->linux_aarch64_clone_frame = *f;
        uint64_t result = syscall_dispatch(f->x[8], f->x[0], f->x[1], f->x[2],
                                           f->x[3], f->x[4], f->x[5]);
        int exec_resume = t->linux_aarch64_exec_resume;
        if (exec_resume) {
            t->linux_aarch64_exec_resume = 0;
            f->elr = t->user_rip;
            user_sp = t->user_rsp;
            memset(f->x, 0, sizeof(f->x));
            f->x[0] = 0;
            arch_set_address_space(t->pml4);
            __asm__ volatile("msr tpidr_el0, xzr\n\tisb" ::: "memory");
        }
        sched_lock();
        int valid_return = t && t->user_rip && t->state != THREAD_DEAD &&
                           f->elr < (1ULL << 48) &&
                           vmm_user_exec_ok(t->pml4, f->elr) && user_sp &&
                           vmm_user_range_ok(t->pml4, user_sp - 1, 1, 1);
        sched_unlock();
        if (!valid_return) thread_fault_exit();
        __asm__ volatile("msr sp_el0, %0" :: "r"(t->user_rsp) : "memory");
        f->x[0] = result;
        return;
    }
    uint64_t far;
    __asm__ volatile("mrs %0, far_el1" : "=r"(far));
    if (previous_mode == 0) {
        thread_t *t = sched_current();
        uint64_t user_sp;
        __asm__ volatile("mrs %0, sp_el0" : "=r"(user_sp));
        kprintf("AArch64 EL0 fault ESR=%lx ELR=%lx FAR=%lx SPSR=%lx USP=%lx x0=%lx x1=%lx x8=%lx x19=%lx x30=%lx user_rip=%lx saved_sp=%lx: terminating group %lu after %s (id %lu)\n",
                esr, f->elr, far, f->spsr, user_sp, f->x[0], f->x[1],
                f->x[8], f->x[19], f->x[30], t ? t->user_rip : 0,
                t ? t->rsp : 0,
                t ? (t->group_id ? t->group_id : t->id) : 0,
                t && t->name ? t->name : "?", t ? t->id : 0);
        thread_fault_exit();
    }
    kpanic("AArch64 sync exception ESR=%lx ELR=%lx FAR=%lx", esr, f->elr, far);
}

_Noreturn void aarch64_kernel_sync_dispatch(uint64_t fault_sp) {
    uint64_t esr, far, elr;
    __asm__ volatile("mrs %0, esr_el1\n\tmrs %1, far_el1\n\tmrs %2, elr_el1"
                     : "=r"(esr), "=r"(far), "=r"(elr));
    uint64_t ec = (esr >> 26) & 0x3f;
    uint64_t fsc = esr & 0x3f;
    thread_t *t = sched_current();
    if (ec == 0x25 && !(esr & (1ULL << 10)) && fsc >= 0x04 && fsc <= 0x07 &&
        t && t->user_rip &&
        vmm_kernel_stack_guard_fault(t->stack_base, t->stack_size, far)) {
        kpanic("AArch64 driver kernel stack overflow FAR=%lx ELR=%lx group=%lu (%s)",
                far, elr, t->group_id, t->name ? t->name : "?");
    }
    uint64_t sp;
    __asm__ volatile("mov %0, sp" : "=r"(sp));
    kpanic("AArch64 EL1 sync exception ESR=%lx ELR=%lx FAR=%lx current=%s id=%lu stack=%lx..%lx fault_sp=%lx saved_sp=%lx emergency_sp=%lx",
           esr, elr, far, t && t->name ? t->name : "?", t ? t->id : 0,
           t ? (uint64_t)t->stack_base : 0,
           t ? (uint64_t)t->stack_base + t->stack_size : 0,
           fault_sp, t ? t->rsp : 0, sp);
}

void aarch64_bad_exception_dispatch(void *raw) {
    struct exception_frame { uint64_t x[31]; uint64_t elr, spsr; };
    struct exception_frame *f = raw;
    uint64_t esr, far;
    __asm__ volatile("mrs %0, esr_el1\n\tmrs %1, far_el1"
                     : "=r"(esr), "=r"(far));
    if ((f->spsr & 0xFU) == 0) {
        thread_t *t = sched_current();
        kprintf("AArch64 EL0 unclassified exception ESR=%lx ELR=%lx FAR=%lx: terminating group %lu after %s (id %lu)\n",
                esr, f->elr, far,
                t ? (t->group_id ? t->group_id : t->id) : 0,
                t && t->name ? t->name : "?", t ? t->id : 0);
        thread_fault_exit();
    }
    kpanic("AArch64 EL1 unclassified exception ESR=%lx ELR=%lx FAR=%lx",
           esr, f->elr, far);
}

int irq_cap_install(struct thread *t, uint32_t line, uint8_t rights) {
    uint64_t group_id = t && t->group_id ? t->group_id : (t ? t->id : 0);
    /* IRQ owner IDs double as stable group IDs in watchdog and restart
     * bookkeeping, so only the group root may receive this capability. */
    if (!t || group_id != t->id || line < 32 || line >= gic_irq_limit ||
        !authorized_spi[line] ||
        (rights & CAP_WRITE) == 0) return -1;
    sched_lock();
    irq_obj_t *irq = &irq_table[line];
    if (irq->in_use || irq->cap_refs) {
        sched_unlock();
        return -1;
    }
    irq->line = line;
    irq->gsi = line;
    irq->vector = line;
    irq->device_irq_source = 0;
    int was_quarantined = irq->quarantined;
    int handle = cap_install(t, OBJ_IRQ, irq, rights);
    if (handle >= 0) {
        irq->cap_refs++;
        irq->owner_id = t->id;
        irq->restart_pending = was_quarantined;
        irq->start_pending = 0;
        irq->quarantined = 0;
        if (!irq->timeout_report_pending) irq->timeout_notified = 0;
        irq->storm_count = 0;
        irq->storm_window_tick = timer_ticks;
    }
    sched_unlock();
    return handle;
}

int irq_cap_install_for_device(struct thread *t, int device_handle,
                               uint32_t line, uint8_t rights) {
    uint64_t group_id = t && t->group_id ? t->group_id : (t ? t->id : 0);
    void *device_irq_source = 0;
    if (!t || group_id != t->id || line < 32U ||
        line >= gic_irq_limit || !authorized_spi[line] ||
        (rights & CAP_WRITE) == 0 ||
        device_irq_source_authorized(t, device_handle, line,
                                     &device_irq_source) != 0) return -1;
    sched_lock();
    irq_obj_t *irq = &irq_table[line];
    if (irq->in_use || irq->cap_refs) {
        sched_unlock();
        return -1;
    }
    irq->line = line;
    irq->gsi = line;
    irq->vector = line;
    irq->device_irq_source = 0;
    int was_quarantined = irq->quarantined;
    int handle = cap_install_derived(
        t, device_handle, OBJ_IRQ, irq, rights, OBJ_DEVICE,
        CAP_READ | CAP_WRITE);
    if (handle >= 0) {
        irq->device_irq_source = device_irq_source;
        irq->cap_refs++;
        irq->owner_id = t->id;
        irq->restart_pending = was_quarantined;
        irq->start_pending = 0;
        irq->quarantined = 0;
        if (!irq->timeout_report_pending) irq->timeout_notified = 0;
        irq->storm_count = 0;
        irq->storm_window_tick = timer_ticks;
    }
    sched_unlock();
    return handle;
}

int irq_driver_starting(struct thread *t, int irq_handle) {
    if (!t) return -1;
    sched_lock();
    irq_obj_t *irq = cap_resolve_rights(t, irq_handle, OBJ_IRQ, CAP_WRITE);
    if (!irq || irq->owner_id != t->id || irq->in_use || irq->quarantined) {
        sched_unlock();
        return -1;
    }
    irq->start_deadline = timer_ticks + IRQ_START_DEADLINE_TICKS;
    irq->start_pending = 1;
    sched_unlock();
    return 0;
}

void irq_driver_start_cancel(struct thread *t, int irq_handle) {
    if (!t || irq_handle < 0 ||
        (uint32_t)irq_handle >= CAP_TABLE_SIZE) return;
    sched_lock();
    irq_obj_t *irq = cap_resolve_rights(t, irq_handle, OBJ_IRQ, CAP_WRITE);
    if (irq && irq->owner_id == t->id && !irq->in_use)
        irq->start_pending = 0;
    sched_unlock();
}

void irq_set_supervisor(struct endpoint *ep) {
    sched_lock();
    supervisor_endpoint = ep;
    sched_unlock();
}

void irq_watchdog_tick(uint64_t now) {
    if (!sched_current()) return;
    uint64_t irq_flags = sched_lock_irqsave();
    for (uint32_t i = 32; i < gic_irq_limit; ++i) {
        irq_obj_t *irq = &irq_table[i];
        if (irq->route_failed_kill_pending) {
            irq->route_failed_kill_pending = 0;
            (void)sched_kill_user_group_locked(irq->owner_id);
        }
        if (irq->start_pending && !irq->in_use &&
            now >= irq->start_deadline) {
            irq->start_pending = 0;
            irq->timeout_age = now - irq->start_deadline;
            irq->timeout_owner_id = irq->owner_id;
            irq->timeout_report_pending = 1;
            irq->timeout_was_startup = 1;
            irq->timeout_notified = 0;
            irq->quarantined = 1;
            (void)sched_kill_user_group_locked(irq->timeout_owner_id);
        }
        if (irq->in_use && irq->pending && !irq->quarantined &&
            now >= irq->pending_since &&
            now - irq->pending_since >= IRQ_ACK_DEADLINE_TICKS) {
            irq->timeout_age = now - irq->pending_since;
            irq->timeout_owner_id = irq->owner_id;
            irq->timeout_report_pending = 1;
            irq->timeout_was_startup = 0;
            irq->timeout_notified = 0;
            irq->quarantined = 1;
            irq_cap_revoke(OBJ_IRQ, irq, CAP_WRITE);
            (void)sched_kill_user_group_locked(irq->timeout_owner_id);
        }
        if (irq->timeout_report_pending && !irq->timeout_notified &&
            supervisor_endpoint &&
            sched_user_thread_quiesced_locked(irq->timeout_owner_id)) {
            ipc_msg_t msg = { .label = irq->timeout_was_startup
                                        ? IRQ_MSG_START_TIMEOUT
                                        : IRQ_MSG_TIMEOUT,
                              .data = { irq->line, irq->timeout_owner_id,
                                        irq->timeout_age },
                              .cap_handle = -1 };
            if (endpoint_notify_locked(supervisor_endpoint, &msg) == 0) {
                irq->timeout_notified = 1;
                irq->timeout_report_pending = 0;
                irq->timeout_was_startup = 0;
            }
        }
        if (irq->exit_report_pending && supervisor_endpoint &&
            sched_user_thread_quiesced_locked(irq->exit_owner_id)) {
            ipc_msg_t msg = { .label = IRQ_MSG_DRIVER_EXIT,
                              .data = { irq->line, irq->exit_owner_id, 0 },
                              .cap_handle = -1 };
            if (endpoint_notify_locked(supervisor_endpoint, &msg) == 0)
                irq->exit_report_pending = 0;
        }
        if (irq->storm_report_pending && supervisor_endpoint &&
            sched_user_thread_quiesced_locked(irq->owner_id)) {
            ipc_msg_t msg = { .label = IRQ_MSG_STORM,
                              .data = { irq->line, irq->owner_id,
                                        irq->storm_count },
                              .cap_handle = -1 };
            if (endpoint_notify_locked(supervisor_endpoint, &msg) == 0)
                irq->storm_report_pending = 0;
        }
    }
    sched_unlock_irqrestore(irq_flags);
}

int irq_bind(struct thread *t, int irq_handle, int ep_handle) {
    /* GIC IDs 0..31 are SGI/PPI; keep the private timer PPI reserved. */
    sched_lock();
    irq_obj_t *irq = cap_resolve_rights(t, irq_handle, OBJ_IRQ, CAP_WRITE);
    if (!irq || irq->line < 32 || irq->line >= gic_irq_limit ||
        irq->line == TIMER_IRQ || irq->in_use || irq->quarantined ||
        kernel_irq_handlers[irq->line].handler ||
        kernel_irq_handlers[irq->line].retiring ||
        irq->owner_id != t->id) {
        kprintf("aarch64: irq_bind rejected IRQ cap=%d resolved=%u line=%u owner=%lu caller=%lu limit=%u in_use=%u quarantined=%u\n",
                irq_handle, irq != 0, irq ? irq->line : 0,
                irq ? irq->owner_id : 0, t ? t->id : 0, gic_irq_limit,
                irq ? irq->in_use : 0, irq ? irq->quarantined : 0);
        sched_unlock();
        return -1;
    }
    endpoint_t *ep = cap_resolve_rights(t, ep_handle, OBJ_ENDPOINT, CAP_WRITE);
    if (!ep || ep->irq) {
        kprintf("aarch64: irq_bind rejected endpoint cap=%d resolved=%u attached=%u\n",
                ep_handle, ep != 0, ep ? ep->irq != 0 : 0);
        sched_unlock();
        return -1;
    }
    uint32_t line = irq->line;
    endpoint_hold(ep);
    irq->line = line;
    irq->vector = line;
    irq->ep = ep;
    irq->pending = 0;
    irq->pending_since = 0;
    irq->owner_id = t->id;
    irq->delivered = 0;
        if (!irq->timeout_report_pending) {
            irq->timeout_notified = 0;
            irq->timeout_was_startup = 0;
        }
    irq->backpressure_masked = 0;
    irq->storm_count = 0;
    irq->storm_window_tick = timer_ticks;
    irq->in_use = 1;
    irq->restart_pending = 0;
    irq->start_pending = 0;
    ep->irq = irq;
    volatile uint8_t *gicd_bytes = (volatile uint8_t *)gicd;
    /* GICv2 permits ITARGETSR to be RAZ/WI on a uniprocessor
     * implementation; its only possible destination is the boot CPU. For
     * SMP, use the CPU-interface mask read from the banked private IDs. */
    if (gic_cpu_count > 1U)
        gicd_bytes[GICD_ITARGETSR + line] = gic_boot_cpu_target_mask;
    gicd_bytes[GICD_IPRIORITYR + line] = 0x80;
    __asm__ volatile("dsb sy" ::: "memory");
    if ((gic_cpu_count > 1U &&
         gicd_bytes[GICD_ITARGETSR + line] != gic_boot_cpu_target_mask) ||
        gicd_bytes[GICD_IPRIORITYR + line] != 0x80) {
        kprintf("aarch64: irq_bind GIC route/priority readback failed line=%u target=%u expected=%u priority=%u\n",
                line, gicd_bytes[GICD_ITARGETSR + line],
                gic_boot_cpu_target_mask,
                gicd_bytes[GICD_IPRIORITYR + line]);
        gic_irq_mask_or_panic(line);
        irq->ep = 0;
        irq->in_use = 0;
        ep->irq = 0;
        endpoint_release(ep);
        sched_unlock();
        return -1;
    }
    if (gic_irq_set_enabled(line, 1) != 0) {
        kprintf("aarch64: irq_bind GIC enable readback failed line=%u\n", line);
        gic_irq_mask_or_panic(line);
        irq->ep = 0;
        irq->in_use = 0;
        ep->irq = 0;
        endpoint_release(ep);
        sched_unlock();
        return -1;
    }
    if (irq->device_irq_source &&
        device_irq_source_set_masked(irq->device_irq_source, 0) != 0) {
        gic_irq_mask_or_panic(line);
        irq->ep = 0;
        irq->in_use = 0;
        ep->irq = 0;
        endpoint_release(ep);
        sched_unlock();
        return -1;
    }
    sched_unlock();
    return 0;
}

int irq_ack(struct thread *t, int irq_handle) {
    sched_lock();
    irq_obj_t *irq = cap_resolve_rights(t, irq_handle, OBJ_IRQ, CAP_WRITE);
    if (!irq || irq->owner_id != t->id || irq->quarantined ||
        !irq->in_use || !irq->pending ||
        !irq->delivered) {
        sched_unlock();
        return -1;
    }
    if (irq->backpressure_masked) {
        if (gic_irq_set_enabled(irq->line, 1) != 0) {
            sched_unlock();
            return -1;
        }
        irq->backpressure_masked = 0;
    }
    irq->pending = 0;
    irq->pending_since = 0;
    irq->delivered = 0;
    irq->timeout_notified = 0;
    sched_unlock();
    return 0;
}

int irq_unbind(struct thread *t, int irq_handle) {
    sched_lock();
    irq_obj_t *irq = cap_resolve_rights(t, irq_handle, OBJ_IRQ, CAP_WRITE);
    if (!irq || irq->owner_id != t->id || !irq->in_use || !irq->ep ||
        irq->quarantined || irq->pending || irq->delivered ||
        irq->timeout_report_pending || irq->storm_report_pending ||
        irq->device_quarantine_pending || irq->restart_pending ||
        irq->start_pending) {
        sched_unlock();
        return -1;
    }
    uint32_t line = irq->line;
    gic_irq_mask_or_panic(line);
    if (irq->device_irq_source &&
        device_irq_source_set_masked(irq->device_irq_source, 1) != 0) {
        uint64_t owner_id = irq->owner_id;
        irq_cap_revoke(OBJ_IRQ, irq, CAP_WRITE);
        (void)sched_kill_user_group_locked(owner_id);
        int killed_current = sched_current() &&
                             sched_current()->state == THREAD_DEAD;
        sched_unlock();
        if (killed_current) sched_tick();
        return -1;
    }
    irq->backpressure_masked = 1;
    endpoint_irq_unbind_locked(irq->ep, irq);
    irq->ep = 0;
    irq->pending = 0;
    irq->pending_since = 0;
    irq->delivered = 0;
    irq->timeout_notified = 0;
    irq->in_use = 0;
    sched_unlock();
    return 0;
}

void irq_cap_revoke(uint8_t type, void *object, uint8_t rights) {
    if (type != OBJ_IRQ || !(rights & CAP_WRITE) || !object) return;
    irq_obj_t *irq = object;
    if (!irq->in_use) {
        int owner_dead = sched_user_thread_dead_locked(irq->owner_id);
        int startup_exit = irq->start_pending && owner_dead;
        /* An IRQ resource dropped during pre-start cleanup remains available;
         * a started owner that exits before binding is instead isolated so
         * the supervisor's bounded restart check can accept it. */
        int notify_exit = irq->restart_pending ||
                          startup_exit;
        if (owner_dead) irq->start_pending = 0;
        if (irq->restart_pending || startup_exit) {
            irq->quarantined = 1;
            if (startup_exit) {
                gic_irq_mask_or_panic(irq->line);
                irq->backpressure_masked = 1;
            }
            irq->restart_pending = 0;
        }
        if (notify_exit && !irq->timeout_report_pending) {
            irq->exit_owner_id = irq->owner_id;
            irq->exit_report_pending = 1;
        }
        return;
    }
    int report_exit = !irq->timeout_report_pending &&
                      !irq->storm_report_pending;
    uint64_t owner_id = irq->owner_id;
    irq->restart_pending = 0;
    irq->quarantined = 1;
    uint32_t line = irq->line;
    if (irq->device_irq_source)
        (void)device_irq_source_set_masked(irq->device_irq_source, 1);
    gic_irq_mask_or_panic(line);
    endpoint_irq_unbind_locked(irq->ep, irq);
    irq->ep = 0;
    irq->pending = 0;
    if (!irq->timeout_report_pending) irq->pending_since = 0;
    irq->delivered = 0;
    if (!irq->timeout_report_pending) irq->timeout_notified = 0;
    irq->backpressure_masked = 1;
    irq->in_use = 0;
    if (report_exit) {
        irq->exit_owner_id = owner_id;
        irq->exit_report_pending = 1;
    }
}

void irq_cap_release(uint8_t type, void *object) {
    if (type != OBJ_IRQ || !object) return;
    irq_obj_t *irq = object;
    if (!irq->cap_refs) {
        kpanic("AArch64 IRQ capability reference underflow line=%u",
               irq->line);
    }
    irq->cap_refs--;
    if (!irq->cap_refs) irq->device_irq_source = 0;
}

int irq_restart_ready_locked(uint32_t line) {
    if (line < 32U || line >= gic_irq_limit || line >= 1020U) return 0;
    const irq_obj_t *irq = &irq_table[line];
    return irq->quarantined && !irq->in_use && !irq->ep &&
           sched_user_thread_quiesced_locked(irq->owner_id);
}

void irq_restart_failed_locked(uint32_t line) {
    if (line >= 1020) return;
    irq_obj_t *irq = &irq_table[line];
    if (!irq->quarantined || irq->in_use || irq->ep) return;
    irq->exit_owner_id = irq->owner_id;
    irq->exit_report_pending = 1;
}
