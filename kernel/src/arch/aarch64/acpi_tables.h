#ifndef KERNEL_AARCH64_ACPI_TABLES_H
#define KERNEL_AARCH64_ACPI_TABLES_H

#include <stdint.h>

typedef struct {
    uint64_t root_table_physical;
    uint32_t root_table_length;
    uint32_t entry_size;
} aarch64_acpi_root_t;

typedef struct {
    uint64_t distributor_base;
    uint64_t cpu_interface_base;
    uint8_t gic_version;
} aarch64_acpi_gic_t;

/* Validate a Limine-provided RSDP and its RSDT/XSDT before ACPICA maps it. */
int aarch64_acpi_validate_root(uint64_t rsdp_physical,
                               aarch64_acpi_root_t *root_out);

/* Find one checksummed table by its four-byte ACPI signature. */
int aarch64_acpi_find_table(const aarch64_acpi_root_t *root,
                            const char signature[4],
                            uint64_t *table_physical_out,
                            uint32_t *table_length_out);

/* Read the GICD and GICC records from a previously checksummed MADT. */
int aarch64_acpi_parse_madt_gic(uint64_t madt_physical,
                                aarch64_acpi_gic_t *gic_out);

#endif
