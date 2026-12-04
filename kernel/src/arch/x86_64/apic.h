#ifndef KERNEL_APIC_H
#define KERNEL_APIC_H

#include <stdint.h>
#include <abi/syscall.h>

#define APIC_TIMER_VECTOR 0xE0
#define APIC_RESCHED_VECTOR 0xF0
#define APIC_SPURIOUS_VECTOR 0xFF
#define APIC_TIMER_HZ KERNEL_CLOCK_TICK_HZ

#define IOAPIC_ROUTE_ACTIVE_LOW (1U << 0)
#define IOAPIC_ROUTE_LEVEL      (1U << 1)

void apic_init(uint64_t lapic_phys);
void apic_init_cpu(void); /* per-CPU LAPIC + timer (APs) */
void ioapic_mask_all(uint64_t ioapic_phys, uint32_t gsi_base);
uint64_t apic_ticks(void);
/* BSP TSC frequency measured against PIT channel 2 during APIC setup. */
uint64_t apic_tsc_hz(void);
int apic_stall_microseconds(uint32_t microseconds);
void apic_eoi(void);
void apic_send_reschedule(uint32_t lapic_id);
void apic_send_tlb_shootdown(uint32_t lapic_id);
/* Safe in an NMI handler; does not access GS-based per-CPU state. */
uint32_t apic_current_lapic_id(void);

/* Route GSI `gsi` to `vector` on the BSP. Returns -1 if the controller is not
 * mapped or the GSI is outside its redirection table. */
int ioapic_redirect(uint32_t gsi, uint32_t vector, int masked,
                    uint8_t route_flags);

#endif
