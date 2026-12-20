#include "acpi.h"
#include "apic.h"

#include "../../kprintf.h"
#include "../../string.h"

#define ACPI_TABLE_MIN_SIZE 36U
#define ACPI_TABLE_MAX_SIZE (1024U * 1024U)

static uint32_t read_u32(const uint8_t *p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

static uint64_t read_u64(const uint8_t *p) {
    uint64_t v;
    memcpy(&v, p, 8);
    return v;
}

static int checksum_valid(const uint8_t *data, uint32_t length) {
    uint8_t sum = 0;
    for (uint32_t i = 0; i < length; ++i) sum = (uint8_t)(sum + data[i]);
    return sum == 0;
}

static const uint8_t *hhdm_pointer(uint64_t hhdm, uint64_t phys,
                                  uint32_t length) {
    if (phys > UINT64_MAX - hhdm) return 0;
    uint64_t virt = hhdm + phys;
    if (virt > UINT64_MAX - length) return 0;
    return (const uint8_t *)virt;
}

typedef struct {
    uint32_t irq;
    uint32_t gsi;
    uint16_t flags;
} iso_entry_t;

static iso_entry_t iso_table[16];
static int iso_count;
static const uint8_t *xsdt_virt;
static uint64_t xsdt_hhdm;

const uint8_t *acpi_find_table(const char *sig, uint64_t hhdm) {
    if (!xsdt_virt) {
        return 0;
    }
    (void)hhdm;
    uint32_t length = read_u32(xsdt_virt + 4);
    if (length < ACPI_TABLE_MIN_SIZE || length > ACPI_TABLE_MAX_SIZE ||
        (length - ACPI_TABLE_MIN_SIZE) % 8 ||
        !checksum_valid(xsdt_virt, length)) return 0;
    uint64_t entries = (length - 36) / 8;
    for (uint64_t i = 0; i < entries; i++) {
        uint64_t table_phys = read_u64(xsdt_virt + 36 + i * 8);
        const uint8_t *table = hhdm_pointer(xsdt_hhdm, table_phys,
                                            ACPI_TABLE_MIN_SIZE);
        if (!table) continue;
        if (memcmp(table, sig, 4) == 0) {
            uint32_t table_length = read_u32(table + 4);
            if (table_length < ACPI_TABLE_MIN_SIZE ||
                table_length > ACPI_TABLE_MAX_SIZE ||
                !hhdm_pointer(xsdt_hhdm, table_phys, table_length) ||
                !checksum_valid(table, table_length)) continue;
            return table;
        }
    }
    return 0;
}

int acpi_irq_route(uint32_t irq, uint32_t *gsi, uint8_t *route_flags) {
    if (!gsi || !route_flags) return -1;
    *gsi = irq;
    *route_flags = 0;
    /* Q35 exposes PCIe root-port INTx through ACPI GSIA..GSIH (GSI 16..23),
     * declared level-triggered active-high in its _PRT _CRS. */
    if (irq >= 16U && irq < 24U) {
        *route_flags = IOAPIC_ROUTE_LEVEL;
        return 0;
    }
    for (int i = 0; i < iso_count; i++) {
        if (iso_table[i].irq == irq) {
            uint16_t flags = iso_table[i].flags;
            uint16_t polarity = flags & 3U;
            uint16_t trigger = (flags >> 2) & 3U;
            if (polarity == 3U) *route_flags |= IOAPIC_ROUTE_ACTIVE_LOW;
            if (trigger == 3U) *route_flags |= IOAPIC_ROUTE_LEVEL;
            *gsi = iso_table[i].gsi;
            return 0;
        }
    }
    return 0;
}

/* The SCI is level-triggered and active-low by default. A MADT source
 * override, when present, supplies the platform's explicit routing mode. */
int acpi_sci_route(uint32_t irq, uint32_t *gsi, uint8_t *route_flags) {
    if (acpi_irq_route(irq, gsi, route_flags) != 0) return -1;
    int has_override = 0;
    for (int i = 0; i < iso_count; ++i) {
        if (iso_table[i].irq == irq) {
            has_override = 1;
            break;
        }
    }
    if (!has_override) {
        *route_flags = IOAPIC_ROUTE_ACTIVE_LOW | IOAPIC_ROUTE_LEVEL;
    }
    return 0;
}

static int io_ranges_overlap(uint16_t first, uint16_t count,
                             uint64_t base, uint64_t span) {
    if (!count || !span) return 0;
    /* FADT System-I/O addresses must fit x86's 16-bit port namespace. Treat
     * an out-of-range firmware address as an invalid table, not as an
     * unrelated port range that a driver may safely claim. */
    if (base >= 0x10000ULL) return -1;
    uint64_t request_end = (uint64_t)first + count;
    uint64_t protected_end = base + span;
    if (protected_end < base) return -1;
    if (protected_end > 0x10000ULL) protected_end = 0x10000ULL;
    return (uint64_t)first < protected_end && base < request_end;
}

static int fadt_gas_io_overlap(uint16_t first, uint16_t count,
                               const uint8_t *gas, uint64_t span) {
    if (gas[0] != 1 || !span) return 0; /* Not System I/O or no block. */
    uint64_t address = read_u64(gas + 4);
    if (!address) return 0;
    if (address > UINT64_MAX - span) return -1;
    return io_ranges_overlap(first, count, address, span);
}

int acpi_io_range_reserved(uint16_t first, uint16_t count) {
    if (!count || (uint32_t)first + count > 0x10000U) return -1;
    const uint8_t *fadt = acpi_find_table("FACP", xsdt_hhdm);
    if (!fadt) return -1;
    uint32_t length = read_u32(fadt + 4);
    if (length < 116) return -1;

    /* SMI_CMD is a single firmware-owned command port. */
    uint32_t smi_cmd = read_u32(fadt + 48);
    int overlap = io_ranges_overlap(first, count, smi_cmd, smi_cmd ? 1 : 0);
    if (overlap != 0) return overlap;

    static const uint8_t legacy_base_offsets[] = {
        56, 60, 64, 68, 72, 76, 80, 84
    };
    static const uint8_t block_length_offsets[] = {
        88, 88, 89, 89, 90, 91, 92, 93
    };
    static const uint16_t extended_gas_offsets[] = {
        148, 160, 172, 184, 196, 208, 220, 232
    };

    if (length >= 94) {
        for (uint32_t i = 0; i < sizeof(legacy_base_offsets); ++i) {
            uint32_t base = read_u32(fadt + legacy_base_offsets[i]);
            uint8_t span = fadt[block_length_offsets[i]];
            overlap = io_ranges_overlap(first, count, base, span);
            if (overlap != 0) return overlap;
        }
    }

    /* FADT v2+ extended blocks use a 12-byte Generic Address Structure.
     * Protect both legacy and extended addresses if firmware supplied both. */
    for (uint32_t i = 0; i < sizeof(extended_gas_offsets) /
                            sizeof(extended_gas_offsets[0]); ++i) {
        uint16_t offset = extended_gas_offsets[i];
        if (length < (uint32_t)offset + 12) continue;
        uint64_t span = length >= 94
                            ? fadt[block_length_offsets[i] ] : 0;
        overlap = fadt_gas_io_overlap(first, count, fadt + offset, span);
        if (overlap != 0) return overlap;
    }

    /* ACPI reset and reduced-hardware sleep registers may also be System I/O. */
    if (length >= 128) {
        uint8_t width = fadt[117];
        uint8_t bit_offset = fadt[118];
        uint64_t span = ((uint64_t)width + bit_offset + 7) / 8;
        if (fadt[116] == 1 && read_u64(fadt + 120)) {
            if (!span || span > 8) return -1;
            overlap = fadt_gas_io_overlap(first, count, fadt + 116, span);
            if (overlap != 0) return overlap;
        }
    }
    if (length >= 268) {
        for (uint16_t offset = 244; offset <= 256; offset += 12) {
            const uint8_t *gas = fadt + offset;
            if (gas[0] != 1 || !read_u64(gas + 4)) continue;
            uint64_t span = ((uint64_t)gas[1] + gas[2] + 7) / 8;
            if (!span || span > 8) return -1;
            overlap = fadt_gas_io_overlap(first, count, gas, span);
            if (overlap != 0) return overlap;
        }
    }
    return 0;
}

int acpi_parse_madt(uint64_t rsdp_virt, uint64_t hhdm, madt_info_t *out) {
    const uint8_t *rsdp = (const uint8_t *)rsdp_virt;
    if (!out) return 0;
    memset(out, 0, sizeof(*out));
    xsdt_virt = 0;
    xsdt_hhdm = 0;
    iso_count = 0;
    if (!rsdp || memcmp(rsdp, "RSD PTR ", 8) != 0 ||
        rsdp[15] < 2 || !checksum_valid(rsdp, 20)) {
        return 0;
    }
    uint32_t rsdp_length = read_u32(rsdp + 20);
    if (rsdp_length < 36 || rsdp_length > 4096 ||
        !checksum_valid(rsdp, rsdp_length)) return 0;
    uint64_t xsdt_phys = read_u64(rsdp + 24);
    const uint8_t *xsdt = hhdm_pointer(hhdm, xsdt_phys,
                                       ACPI_TABLE_MIN_SIZE);
    if (!xsdt) return 0;
    uint32_t xsdt_length = read_u32(xsdt + 4);
    if (xsdt_length < ACPI_TABLE_MIN_SIZE ||
        xsdt_length > ACPI_TABLE_MAX_SIZE ||
        (xsdt_length - ACPI_TABLE_MIN_SIZE) % 8 ||
        !hhdm_pointer(hhdm, xsdt_phys, xsdt_length) ||
        !checksum_valid(xsdt, xsdt_length)) return 0;
    xsdt_virt = xsdt;
    xsdt_hhdm = hhdm;
    uint64_t entries = (xsdt_length - ACPI_TABLE_MIN_SIZE) / 8;

    for (uint64_t i = 0; i < entries; i++) {
        uint64_t table_phys = read_u64(xsdt + 36 + i * 8);
        const uint8_t *table = hhdm_pointer(hhdm, table_phys,
                                            ACPI_TABLE_MIN_SIZE);
        if (!table) continue;
        if (memcmp(table, "APIC", 4) != 0) {
            continue;
        }

        uint32_t madt_len = read_u32(table + 4);
        if (madt_len < 44 || madt_len > ACPI_TABLE_MAX_SIZE ||
            !hhdm_pointer(hhdm, table_phys, madt_len) ||
            !checksum_valid(table, madt_len)) return 0;
        memset(out, 0, sizeof(*out));
        out->lapic_phys = read_u32(table + 36);

        uint32_t off = 44;
        while (off < madt_len) {
            if (madt_len - off < 2) return 0;
            uint8_t type = table[off];
            uint8_t len = table[off + 1];
            if (len < 2 || len > madt_len - off) return 0;
            if (type == 0) { /* processor local APIC */
                if (len < 8) return 0;
                uint32_t flags = read_u32(table + off + 4);
                if (flags & 1) {
                    out->cpu_count++;
                }
            } else if (type == 1) { /* I/O APIC */
                if (len < 12 || out->has_ioapic) return 0;
                out->has_ioapic = 1;
                out->ioapic_phys = read_u32(table + off + 4);
                out->ioapic_gsi_base = read_u32(table + off + 8);
            } else if (type == 2) { /* interrupt source override */
                if (len < 10) return 0;
                uint8_t bus = table[off + 2];
                uint8_t source = table[off + 3];
                uint16_t flags = (uint16_t)table[off + 8] |
                                 ((uint16_t)table[off + 9] << 8);
                if (bus == 0) {
                    if (flags & ~0xFU) return 0;
                    if ((flags & 3U) == 2U || ((flags >> 2) & 3U) == 2U)
                        return 0;
                    if (source >= 16 || iso_count >= 16) return 0;
                    for (int i = 0; i < iso_count; ++i)
                        if (iso_table[i].irq == source) return 0;
                    iso_table[iso_count].irq = source;
                    iso_table[iso_count].gsi = read_u32(table + off + 4);
                    iso_table[iso_count].flags = flags;
                    iso_count++;
                }
                kprintf("madt iso: bus %lu irq %lu -> gsi %lu flags %lx\n",
                        (uint64_t)bus, (uint64_t)source,
                        (uint64_t)read_u32(table + off + 4),
                        (uint64_t)flags);
            } else if (type == 5) { /* local APIC address override */
                if (len < 12) return 0;
                uint64_t lapic_phys = read_u64(table + off + 4);
                if (!lapic_phys) return 0;
                out->lapic_phys = lapic_phys;
            }
            off += len;
        }
        return 1;
    }
    return 0;
}
