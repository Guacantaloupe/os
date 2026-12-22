#include "apic.h"

#include "../../io.h"
#include "../../../include/abi/syscall.h"
#include "../../kprintf.h"
#include "../../mm/vmm.h"
#include "../../obj/mmio.h"
#include "../../obj/irq.h"
#include "../../sched/sched.h"
#include "../../sync.h"
#include "../../smp.h"
#include "../../input/keyboard.h"
#include "idt.h"

#define IA32_APIC_BASE_MSR 0x1B
#define APIC_GLOBAL_ENABLE (1ULL << 11)

/* LAPIC register offsets */
#define REG_SPURIOUS 0x0F0
#define REG_ID 0x020
#define REG_EOI 0x0B0
#define REG_TPR 0x0080
#define REG_LVT_TIMER 0x0320
#define REG_LVT_LINT0 0x0350
#define REG_LVT_LINT1 0x0360
#define REG_TIMER_ICR 0x0380
#define REG_TIMER_CCR 0x0390
#define REG_TIMER_DCR 0x03E0
#define REG_ICR_LOW 0x0300
#define REG_ICR_HIGH 0x0310
#define ICR_DELIVERY_PENDING (1U << 12)
#define ICR_DELIVERY_NMI (4U << 8)
#define APIC_IPI_POLL_LIMIT 1000000U
#define PIT_CALIBRATION_POLL_LIMIT 10000000U

#define LVT_MASKED (1U << 16)
#define LVT_TIMER_PERIODIC (1U << 17)

#define PIT_HZ 1193182U

static volatile uint8_t *lapic;
static volatile uint64_t ticks;
static uint64_t calibrated_tsc_hz;

static uint64_t read_tsc(void) {
    uint32_t lo, hi;
    __asm__ volatile("lfence\n\trdtsc" : "=a"(lo), "=d"(hi) :: "memory");
    return ((uint64_t)hi << 32) | lo;
}

static uint32_t lapic_read(uint32_t reg) {
    return *(volatile uint32_t *)(lapic + reg);
}

static void lapic_write(uint32_t reg, uint32_t value) {
    *(volatile uint32_t *)(lapic + reg) = value;
}

ISR void isr_reschedule_c(interrupt_frame_t *frame) {
    apic_eoi();
    sched_reschedule_ipi();
    idt_restore_user_gs(frame);
}

uint32_t apic_current_lapic_id(void) {
    if (!lapic) return UINT32_MAX;
    return lapic_read(REG_ID) >> 24;
}

uint64_t apic_ticks(void) {
    return ticks;
}

uint64_t apic_tsc_hz(void) {
    return calibrated_tsc_hz;
}

int apic_stall_microseconds(uint32_t microseconds) {
    if (microseconds > KERNEL_CLOCK_STALL_MAX_US) return -1;
    if (!microseconds) return 0;
    uint64_t frequency = calibrated_tsc_hz;
    if (!frequency || frequency >
            (UINT64_MAX - 999999ULL) / microseconds)
        return -1;
    uint64_t cycles =
        (frequency * microseconds + 999999ULL) / 1000000ULL;
    if (!cycles || cycles >= (1ULL << 63)) return -1;

    uint64_t flags = arch_irq_save();
    uint64_t start = read_tsc();
    while (read_tsc() - start < cycles) cpu_pause();
    arch_irq_restore(flags);
    return 0;
}

void apic_eoi(void) {
    if (lapic) lapic_write(REG_EOI, 0);
}

static void apic_send_ipi(uint32_t lapic_id, uint32_t vector) {
    if (lapic_id > 255) kpanic("apic: xAPIC destination id too large: %lu",
                                (uint64_t)lapic_id);
    /* The ICR destination and command form one per-CPU operation. A timer
     * interrupt must not interleave another IPI between the two writes. */
    uint64_t irq_flags = arch_irq_save();
    uint32_t polls;
    for (polls = 0; polls < APIC_IPI_POLL_LIMIT; ++polls) {
        if (!(lapic_read(REG_ICR_LOW) & ICR_DELIVERY_PENDING)) break;
        cpu_pause();
    }
    if (polls == APIC_IPI_POLL_LIMIT)
        kpanic("apic: timed out waiting for prior IPI delivery");
    lapic_write(REG_ICR_HIGH, lapic_id << 24);
    lapic_write(REG_ICR_LOW, vector);
    for (polls = 0; polls < APIC_IPI_POLL_LIMIT; ++polls) {
        if (!(lapic_read(REG_ICR_LOW) & ICR_DELIVERY_PENDING)) {
            arch_irq_restore(irq_flags);
            return;
        }
        cpu_pause();
    }
    kpanic("apic: timed out delivering vector %lx to LAPIC %lu",
           (uint64_t)vector, (uint64_t)lapic_id);
}

void apic_send_reschedule(uint32_t lapic_id) {
    apic_send_ipi(lapic_id, APIC_RESCHED_VECTOR);
}

void apic_send_tlb_shootdown(uint32_t lapic_id) {
    if (lapic_id > 255)
        kpanic("apic: xAPIC NMI destination id too large: %lu",
               (uint64_t)lapic_id);
    uint64_t irq_flags = arch_irq_save();
    uint32_t polls;
    for (polls = 0; polls < APIC_IPI_POLL_LIMIT; ++polls) {
        if (!(lapic_read(REG_ICR_LOW) & ICR_DELIVERY_PENDING)) break;
        cpu_pause();
    }
    if (polls == APIC_IPI_POLL_LIMIT)
        kpanic("apic: timed out waiting for prior IPI delivery");
    lapic_write(REG_ICR_HIGH, lapic_id << 24);
    lapic_write(REG_ICR_LOW, ICR_DELIVERY_NMI);
    for (polls = 0; polls < APIC_IPI_POLL_LIMIT; ++polls) {
        if (!(lapic_read(REG_ICR_LOW) & ICR_DELIVERY_PENDING)) {
            arch_irq_restore(irq_flags);
            return;
        }
        cpu_pause();
    }
    kpanic("apic: timed out delivering NMI to LAPIC %lu",
           (uint64_t)lapic_id);
}

ISR void isr_timer_c(interrupt_frame_t *frame) {
    percpu_t *pc = percpu_self();
    pc->dbg_ticks++;
    if (pc->cpu_index == 0) {
        ticks++; /* global time base advances on the BSP only */
        keyboard_poll();
        irq_watchdog_tick(ticks);
    }
    apic_eoi();
    sched_tick(); /* may context-switch away and back */
    idt_restore_user_gs(frame);
}

ISR void isr_spurious_c(interrupt_frame_t *frame) {
    idt_restore_user_gs(frame);
}

static uint32_t timer_icr; /* calibrated initial count for APIC_TIMER_HZ */

static void calibrate_and_start_timer(void) {
    /* PIT channel 2, mode 0 (terminal count), ~10 ms. */
    uint16_t count = (uint16_t)(PIT_HZ / APIC_TIMER_HZ);
    uint8_t gate = inb(0x61);
    outb(0x61, (gate & ~0x02) | 0x01); /* gate high, speaker off */
    outb(0x43, 0xB0);
    outb(0x42, count & 0xFF);
    outb(0x42, count >> 8);

    lapic_write(REG_TIMER_DCR, 0x3); /* divide by 16 */
    lapic_write(REG_LVT_TIMER, APIC_TIMER_VECTOR | LVT_MASKED);
    lapic_write(REG_TIMER_ICR, 0xFFFFFFFF);

    uint64_t tsc_start = read_tsc();
    uint32_t polls;
    for (polls = 0; polls < PIT_CALIBRATION_POLL_LIMIT; ++polls) {
        if (inb(0x61) & 0x20) break;
        if (lapic_read(REG_TIMER_CCR) == 0) break;
        __asm__ volatile("pause");
    }
    if (polls == PIT_CALIBRATION_POLL_LIMIT ||
        (inb(0x61) & 0x20) == 0)
        kpanic("apic: PIT timer calibration timed out");

    uint64_t tsc_elapsed = read_tsc() - tsc_start;
    if (!tsc_elapsed || tsc_elapsed > UINT64_MAX / PIT_HZ)
        kpanic("apic: invalid TSC calibration interval");
    calibrated_tsc_hz = tsc_elapsed * PIT_HZ / count;
    if (!calibrated_tsc_hz) kpanic("apic: zero calibrated TSC frequency");

    uint32_t remaining = lapic_read(REG_TIMER_CCR);
    uint32_t per_10ms = 0xFFFFFFFF - remaining;
    uint64_t per_sec = (uint64_t)per_10ms * 100;
    timer_icr = (uint32_t)(per_sec / APIC_TIMER_HZ);
    kprintf("lapic timer: ~%lu ticks/s\n", per_sec);

    lapic_write(REG_LVT_TIMER, APIC_TIMER_VECTOR | LVT_TIMER_PERIODIC);
    lapic_write(REG_TIMER_ICR, timer_icr);
}

void apic_init(uint64_t lapic_phys) {
    /* The legacy 8259 PIC must stay silent: IOAPIC owns all ISA IRQs. */
    outb(0x21, 0xFF);
    outb(0xA1, 0xFF);

    wrmsr(IA32_APIC_BASE_MSR, rdmsr(IA32_APIC_BASE_MSR) | APIC_GLOBAL_ENABLE);

    if (mmio_protect_phys_range(lapic_phys, 1) != 0)
        kpanic("cannot protect LAPIC MMIO from user drivers");
    lapic = (volatile uint8_t *)vmm_map_mmio(lapic_phys, 0x1000);
    extern void isr_reschedule_entry(void);
    extern void isr_timer_entry(void), isr_spurious_entry(void);
    idt_set_gate(APIC_RESCHED_VECTOR, isr_reschedule_entry, 0);

    lapic_write(REG_SPURIOUS, APIC_SPURIOUS_VECTOR | 0x100); /* + SW enable */
    lapic_write(REG_TPR, 0);
    lapic_write(REG_LVT_LINT0, LVT_MASKED);
    lapic_write(REG_LVT_LINT1, LVT_MASKED);

    idt_set_gate(APIC_TIMER_VECTOR, isr_timer_entry, 0);
    idt_set_gate(APIC_SPURIOUS_VECTOR, isr_spurious_entry, 0);

    calibrate_and_start_timer();
}

/* AP bring-up: same LAPIC physical address (each CPU sees its own), timer
 * programmed with the BSP-calibrated count. */
void apic_init_cpu(void) {
    wrmsr(IA32_APIC_BASE_MSR, rdmsr(IA32_APIC_BASE_MSR) | APIC_GLOBAL_ENABLE);

    lapic_write(REG_SPURIOUS, APIC_SPURIOUS_VECTOR | 0x100);
    lapic_write(REG_TPR, 0);
    lapic_write(REG_LVT_LINT0, LVT_MASKED);
    lapic_write(REG_LVT_LINT1, LVT_MASKED);

    lapic_write(REG_TIMER_DCR, 0x3);
    lapic_write(REG_LVT_TIMER, APIC_TIMER_VECTOR | LVT_TIMER_PERIODIC);
    lapic_write(REG_TIMER_ICR, timer_icr);
}

static volatile uint32_t *io_regsel;
static volatile uint32_t *io_iowin;
static spinlock_t ioapic_register_lock = SPINLOCK_INIT;
static uint32_t io_max_redir;
static uint32_t io_gsi_base;
static uint32_t bsp_apic_id;

void ioapic_mask_all(uint64_t ioapic_phys, uint32_t gsi_base) {
    if (mmio_protect_phys_range(ioapic_phys, 1) != 0)
        kpanic("cannot protect IOAPIC MMIO from user drivers");
    io_regsel = (volatile uint32_t *)vmm_map_mmio(ioapic_phys, 0x1000);
    if (!io_regsel) kpanic("ioapic: failed to map controller");
    io_iowin = (volatile uint32_t *)((uint8_t *)io_regsel + 0x10);

    *io_regsel = 0x01;
    uint32_t version = *io_iowin;
    io_max_redir = (version >> 16) & 0xFF;
    if (io_max_redir > 119 ||
        gsi_base > UINT32_MAX - io_max_redir)
        kpanic("ioapic: unsupported redirection range base=%lu max=%lu",
               (uint64_t)gsi_base, (uint64_t)io_max_redir);
    io_gsi_base = gsi_base;
    bsp_apic_id = lapic_read(0x20) >> 24;
    kprintf("ioapic at %lx: version %lx, %lu redirection entries (all masked)\n",
            ioapic_phys, version & 0xFF, (uint64_t)io_max_redir + 1);

    for (uint32_t i = 0; i <= io_max_redir; i++) {
        *io_regsel = 0x10 + 2 * i;
        *io_iowin = 1U << 16;
        *io_regsel = 0x10 + 2 * i;
        if (!(*io_iowin & (1U << 16)))
            kpanic("ioapic: failed to mask redirection entry %lu",
                   (uint64_t)i);
        *io_regsel = 0x11 + 2 * i;
        *io_iowin = 0;
    }
}

int ioapic_redirect(uint32_t gsi, uint32_t vector, int masked,
                    uint8_t route_flags) {
    if (!io_regsel || !io_iowin || gsi < io_gsi_base ||
        gsi - io_gsi_base > io_max_redir ||
        vector < 32 || vector > 255 || (masked != 0 && masked != 1) ||
        (route_flags & ~(IOAPIC_ROUTE_ACTIVE_LOW | IOAPIC_ROUTE_LEVEL)))
        return -1;
    uint64_t lock_flags = spin_lock_irqsave(&ioapic_register_lock);
    uint32_t index = gsi - io_gsi_base;
    /* Physical destination, fixed delivery; preserve MADT line semantics. */
    *io_regsel = 0x10 + 2 * index;
    uint32_t low = *io_iowin;
    const uint32_t mask_bit = 1U << 16;
    *io_iowin = low | mask_bit; /* mask while changing destination */
    *io_regsel = 0x10 + 2 * index;
    if (!(*io_iowin & mask_bit))
        kpanic("ioapic: cannot mask GSI %lu before route update",
               (uint64_t)gsi);
    *io_regsel = 0x11 + 2 * index;
    *io_iowin = bsp_apic_id << 24;
    *io_regsel = 0x10 + 2 * index;
    uint32_t low_entry = vector;
    if (route_flags & IOAPIC_ROUTE_ACTIVE_LOW) low_entry |= 1U << 13;
    if (route_flags & IOAPIC_ROUTE_LEVEL) low_entry |= 1U << 15;
    uint32_t masked_entry = low_entry | mask_bit;
    *io_iowin = masked_entry;

    /* Validate the full route while still masked. Remote IRR and delivery-
     * status bits are hardware-owned and intentionally excluded. */
    *io_regsel = 0x11 + 2 * index;
    uint32_t actual_high = *io_iowin;
    *io_regsel = 0x10 + 2 * index;
    uint32_t actual_low = *io_iowin;
    const uint32_t low_check = 0xFFU | (1U << 13) | (1U << 15) |
                               (1U << 16);
    if ((actual_low & low_check) != (masked_entry & low_check) ||
        (actual_high & 0xFF000000U) != (bsp_apic_id << 24)) {
        goto quarantine_failed_route;
    }

    /* Expose the route only after its destination and trigger semantics have
     * been read back successfully. A failed unmask is returned still masked. */
    if (!masked) {
        *io_regsel = 0x10 + 2 * index;
        *io_iowin = low_entry;
        *io_regsel = 0x10 + 2 * index;
        actual_low = *io_iowin;
        if ((actual_low & low_check) != (low_entry & low_check))
            goto quarantine_failed_route;
    }
    spin_unlock_irqrestore(&ioapic_register_lock, lock_flags);
    return 0;

quarantine_failed_route:
    /* A failed route update must never leave an unowned IRQ enabled. */
    *io_regsel = 0x10 + 2 * index;
    actual_low = *io_iowin;
    *io_iowin = actual_low | mask_bit;
    *io_regsel = 0x10 + 2 * index;
    if (!(*io_iowin & mask_bit))
        kpanic("ioapic: cannot quarantine failed GSI %lu route",
               (uint64_t)gsi);
    spin_unlock_irqrestore(&ioapic_register_lock, lock_flags);
    return -1;
}
