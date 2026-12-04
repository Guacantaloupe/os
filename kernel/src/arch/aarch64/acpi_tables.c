#include "acpi_tables.h"

#include "../../mm/pmm.h"
#include "../../string.h"

#define ACPI_HEADER_BYTES 36U
#define ACPI_RSDP_V2_BYTES 36U
#define ACPI_TABLE_MAX_BYTES (1024U * 1024U)
#define ACPI_ROOT_ENTRY_LIMIT 16384U

static uint8_t acpi_checksum(const uint8_t *bytes, uint32_t length) {
    uint8_t sum = 0;
    for (uint32_t i = 0; i < length; ++i) sum = (uint8_t)(sum + bytes[i]);
    return sum;
}

static int acpi_firmware_range(uint64_t physical, uint64_t length) {
    if (!length || physical > UINT64_MAX - length) return 0;
    uint64_t first = physical & ~(PAGE_SIZE - 1U);
    uint64_t end = physical + length;
    if (end > UINT64_MAX - (PAGE_SIZE - 1U)) return 0;
    uint64_t rounded_end = (end + PAGE_SIZE - 1U) & ~(PAGE_SIZE - 1U);
    if (rounded_end <= first) return 0;
    return pmm_phys_range_is_firmware(first,
                                      (rounded_end - first) / PAGE_SIZE);
}

static int acpi_read_table(uint64_t physical, const char **table_out,
                           uint32_t *length_out) {
    if (!table_out || !length_out || !acpi_firmware_range(
            physical, ACPI_HEADER_BYTES)) return -1;
    const uint8_t *table = (const uint8_t *)(uintptr_t)
        pmm_phys_to_virt(physical);
    if (!table) return -1;
    uint32_t length;
    memcpy(&length, table + 4U, sizeof(length));
    if (length < ACPI_HEADER_BYTES || length > ACPI_TABLE_MAX_BYTES ||
        !acpi_firmware_range(physical, length) ||
        acpi_checksum(table, length) != 0) return -1;
    *table_out = (const char *)table;
    *length_out = length;
    return 0;
}

int aarch64_acpi_validate_root(uint64_t rsdp_physical,
                               aarch64_acpi_root_t *root_out) {
    if (!root_out || !acpi_firmware_range(rsdp_physical, 20U)) return -1;
    const uint8_t *rsdp = (const uint8_t *)(uintptr_t)
        pmm_phys_to_virt(rsdp_physical);
    if (!rsdp || memcmp(rsdp, "RSD PTR ", 8) != 0 ||
        acpi_checksum(rsdp, 20U) != 0) return -1;

    uint64_t root_physical;
    uint32_t entry_size;
    if (rsdp[15] >= 2U) {
        if (!acpi_firmware_range(rsdp_physical, ACPI_RSDP_V2_BYTES)) return -1;
        uint32_t rsdp_length;
        memcpy(&rsdp_length, rsdp + 20U, sizeof(rsdp_length));
        if (rsdp_length < ACPI_RSDP_V2_BYTES || rsdp_length > 4096U ||
            !acpi_firmware_range(rsdp_physical, rsdp_length) ||
            acpi_checksum(rsdp, rsdp_length) != 0) return -1;
        memcpy(&root_physical, rsdp + 24U, sizeof(root_physical));
        entry_size = 8U;
    } else {
        uint32_t rsdt_physical;
        memcpy(&rsdt_physical, rsdp + 16U, sizeof(rsdt_physical));
        root_physical = rsdt_physical;
        entry_size = 4U;
    }

    if (!root_physical || !acpi_firmware_range(root_physical,
                                               ACPI_HEADER_BYTES)) return -1;
    const uint8_t *root = (const uint8_t *)(uintptr_t)
        pmm_phys_to_virt(root_physical);
    if (!root) return -1;
    if ((entry_size == 8U && memcmp(root, "XSDT", 4U) != 0) ||
        (entry_size == 4U && memcmp(root, "RSDT", 4U) != 0)) return -1;
    uint32_t table_length;
    memcpy(&table_length, root + 4U, sizeof(table_length));
    if (table_length < ACPI_HEADER_BYTES ||
        table_length > ACPI_TABLE_MAX_BYTES ||
        (table_length - ACPI_HEADER_BYTES) % entry_size ||
        !acpi_firmware_range(root_physical, table_length) ||
        acpi_checksum(root, table_length) != 0) return -1;

    *root_out = (aarch64_acpi_root_t){
        .root_table_physical = root_physical,
        .root_table_length = table_length,
        .entry_size = entry_size,
    };
    return 0;
}

int aarch64_acpi_find_table(const aarch64_acpi_root_t *root,
                            const char signature[4],
                            uint64_t *table_physical_out,
                            uint32_t *table_length_out) {
    if (!root || !signature || !table_physical_out || !table_length_out ||
        (root->entry_size != 4U && root->entry_size != 8U) ||
        root->root_table_length < ACPI_HEADER_BYTES ||
        (root->root_table_length - ACPI_HEADER_BYTES) % root->entry_size)
        return -1;
    const char *root_bytes = 0;
    uint32_t actual_root_length = 0;
    if (acpi_read_table(root->root_table_physical, &root_bytes,
                        &actual_root_length) != 0 ||
        actual_root_length != root->root_table_length ||
        (root->entry_size == 8U && memcmp(root_bytes, "XSDT", 4U) != 0) ||
        (root->entry_size == 4U && memcmp(root_bytes, "RSDT", 4U) != 0))
        return -1;
    uint32_t count = (root->root_table_length - ACPI_HEADER_BYTES) /
                     root->entry_size;
    if (count > ACPI_ROOT_ENTRY_LIMIT) return -1;
    const uint8_t *entries = (const uint8_t *)root_bytes + ACPI_HEADER_BYTES;
    for (uint32_t i = 0; i < count; ++i) {
        uint64_t physical = 0;
        if (root->entry_size == 8U) {
            memcpy(&physical, entries + (uint64_t)i * 8U, sizeof(physical));
        } else {
            uint32_t physical32;
            memcpy(&physical32, entries + (uint64_t)i * 4U,
                   sizeof(physical32));
            physical = physical32;
        }
        const char *table = 0;
        uint32_t length = 0;
        if (acpi_read_table(physical, &table, &length) != 0) return -1;
        if (memcmp(table, signature, 4U) == 0) {
            *table_physical_out = physical;
            *table_length_out = length;
            return 0;
        }
    }
    return 1;
}

int aarch64_acpi_parse_madt_gic(uint64_t madt_physical,
                                aarch64_acpi_gic_t *gic_out) {
    if (!gic_out) return -1;
    const char *madt_chars = 0;
    uint32_t madt_length = 0;
    if (acpi_read_table(madt_physical, &madt_chars, &madt_length) != 0 ||
        memcmp(madt_chars, "APIC", 4U) != 0 || madt_length < 44U)
        return -1;

    const uint8_t *madt = (const uint8_t *)madt_chars;
    aarch64_acpi_gic_t parsed = {0};
    int found_distributor = 0;
    for (uint32_t offset = 44U; offset < madt_length;) {
        if (madt_length - offset < 2U) return -1;
        uint8_t type = madt[offset];
        uint8_t length = madt[offset + 1U];
        if (length < 2U || length > madt_length - offset) return -1;
        if (type == 0x0CU) { /* Generic Interrupt Distributor (GICD). */
            if (length < 24U) return -1;
            uint64_t base;
            memcpy(&base, madt + offset + 8U, sizeof(base));
            uint8_t version = madt[offset + 20U];
            if (!base || (base & (PAGE_SIZE - 1U)) || !version ||
                version > 5U ||
                (found_distributor &&
                 (parsed.distributor_base != base ||
                  parsed.gic_version != version))) return -1;
            parsed.distributor_base = base;
            parsed.gic_version = version;
            found_distributor = 1;
        } else if (type == 0x0BU) { /* Generic Interrupt Controller (GICC). */
            if (length < 40U) return -1;
            uint64_t base;
            memcpy(&base, madt + offset + 32U, sizeof(base));
            if (base && parsed.cpu_interface_base &&
                parsed.cpu_interface_base != base) return -1;
            if (base) parsed.cpu_interface_base = base;
        }
        offset += length;
    }
    if (!found_distributor) return 1;
    *gic_out = parsed;
    return 0;
}
