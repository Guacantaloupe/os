#ifndef KERNEL_AARCH64_ACPI_H
#define KERNEL_AARCH64_ACPI_H

#include <stdint.h>

/* Publish Limine's firmware root and HHDM before ACPICA OSL initialization. */
void acpica_osl_set_rsdp(uint64_t rsdp_physical_address);
void acpica_osl_set_hhdm(uint64_t hhdm_offset);
void acpica_osl_set_sci_interrupt(uint32_t interrupt_number);
/* Enable the fixed GED event register only for a validated QEMU virt DTB. */
void acpica_osl_set_qemu_ged_mmio(int enabled);

/* Initializes the supported ACPI table and namespace services. */
uint32_t acpica_init_aarch64(void);
int acpica_is_loaded_aarch64(void);
int acpica_is_namespace_initialized_aarch64(void);

#endif
