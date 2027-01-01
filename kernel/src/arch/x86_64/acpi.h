#ifndef KERNEL_ACPI_H
#define KERNEL_ACPI_H

#include <stdint.h>

/* Minimal ACPI table parsing: RSDP -> XSDT -> MADT. */

typedef struct {
    uint64_t lapic_phys;
    int has_ioapic;
    uint64_t ioapic_phys;
    uint32_t ioapic_gsi_base;
    uint32_t cpu_count;
} madt_info_t;

/* `rsdp_virt` is the RSDP address as reported by Limine (already a
 * higher-half virtual address). Addresses inside ACPI tables are physical
 * and translated through the HHDM. */
int acpi_parse_madt(uint64_t rsdp_virt, uint64_t hhdm, madt_info_t *out);

/* Publish the firmware RSDP to ACPICA's OSL before subsystem initialization. */
void acpica_osl_set_rsdp(uint64_t rsdp_physical_address);
void acpica_osl_set_hhdm(uint64_t hhdm_offset);
void acpica_osl_set_sci_interrupt(uint32_t interrupt_number);
uint32_t acpica_init(void);
int acpica_is_loaded(void);

/* Firmware sleep/reset primitives used by the power service.  Sleep type
 * values come from _Sx via ACPICA; reset uses the FADT reset register. */
int acpi_get_sleep_type(uint8_t state, uint32_t *type_a, uint32_t *type_b);
int acpi_reset_system(void);

/* Translate an ISA IRQ line to its GSI and IOAPIC electrical mode using MADT
 * interrupt source overrides. Flags use IOAPIC_ROUTE_* from apic.h. */
int acpi_irq_route(uint32_t irq, uint32_t *gsi, uint8_t *route_flags);
int acpi_sci_route(uint32_t irq, uint32_t *gsi, uint8_t *route_flags);

/* Return 1 if an x86 I/O-port range overlaps a firmware-owned FADT register,
 * 0 if it does not, or -1 if the FADT cannot be safely interpreted. */
int acpi_io_range_reserved(uint16_t first, uint16_t count);

/* Find an ACPI table by 4-char signature in the XSDT.
 * Returns a higher-half virtual pointer or 0. */
const uint8_t *acpi_find_table(const char *sig, uint64_t hhdm);

#endif
