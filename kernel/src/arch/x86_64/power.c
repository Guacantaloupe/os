#include "power.h"
#include "acpi.h"

#include "../../io.h"
#include "../../kprintf.h"
#include "../../string.h"
#include "../../storage/block.h"

/* ACPI FADT offsets (ACPI 6.x). */
#define FADT_PM1A_CNT_BLK 64U
#define FADT_PM1B_CNT_BLK 68U
#define FADT_PM1_CNT_LEN 89U
#define FADT_RESET_REG 116U
#define FADT_RESET_VALUE 128U

static uint32_t fadt_read_u32(const uint8_t *fadt, uint32_t offset) {
    uint32_t value;
    memcpy(&value, fadt + offset, 4);
    return value;
}

static void platform_storage_flush(void) {
    /* Every writable filesystem (ext4 /data, FAT, ...) sits on a registered
     * block device.  Flushing each one after the desktop has closed its files
     * is the persistence barrier before firmware power control. */
    for (uint32_t id = 1; id < BLOCK_DEVICE_MAX; ++id)
        (void)block_device_flush(id);
}

static int acpi_power_off(void) {
    uint32_t type_a = 0, type_b = 0;
    if (acpi_get_sleep_type(5U, &type_a, &type_b) != 0) return -1;
    const uint8_t *fadt = acpi_find_table("FACP", 0);
    if (!fadt) return -1;
    uint32_t length = fadt_read_u32(fadt, 4);
    if (length < 116U) return -1;
    uint32_t pm1a = fadt_read_u32(fadt, FADT_PM1A_CNT_BLK);
    uint32_t pm1b = fadt_read_u32(fadt, FADT_PM1B_CNT_BLK);
    uint8_t pm1_length = fadt[FADT_PM1_CNT_LEN];
    if (!pm1a || pm1a >= 0x10000U || (pm1_length != 2U && pm1_length != 4U))
        return -1;
    /* SLP_TYP is bits 10..12, SLP_EN is bit 13.  The firmware's _S5 values
     * are already the encoded SLP_TYP fields. */
    if (type_a > 7U) return -1;
    uint32_t value_a = (type_a << 10) | (1U << 13);
    if (pm1_length == 4U) outl((uint16_t)pm1a, value_a);
    else outw((uint16_t)pm1a, (uint16_t)value_a);
    if (pm1b && pm1b < 0x10000U && type_b <= 7U) {
        uint32_t value_b = (type_b << 10) | (1U << 13);
        if (pm1_length == 4U) outl((uint16_t)pm1b, value_b);
        else outw((uint16_t)pm1b, (uint16_t)value_b);
    }
    return 0;
}

static void qemu_power_fallbacks(void) {
    /* QEMU PIIX4/Q35 ACPI PM: _S5 SLP_TYP 0 on PM1a control at 0x604.  The
     * Bochs/QEMU legacy port covers images without an ACPI PM block. */
    outw(0x604, 0x2000);
    outw(0xb004, 0x2000);
}

static int acpi_reset(void) {
    const uint8_t *fadt = acpi_find_table("FACP", 0);
    if (!fadt) return -1;
    if (acpi_reset_system() == 0) return 0;
    uint32_t length = fadt_read_u32(fadt, 4);
    if (length < 132U) return -1;
    /* Generic Address Structure at 116: address space (1 = system I/O),
     * access width, address at +4, RESET_VALUE at 128. */
    if (fadt[FADT_RESET_REG] != 1U) return -1;
    uint64_t address;
    memcpy(&address, fadt + FADT_RESET_REG + 4, 8);
    uint32_t span = (fadt[FADT_RESET_REG + 1] + fadt[FADT_RESET_REG + 2] + 7) / 8;
    if (!address || address >= 0x10000U || !span || span > 4U) return -1;
    if (span == 4U) outl((uint16_t)address, fadt[FADT_RESET_VALUE]);
    else if (span == 2U) outw((uint16_t)address, fadt[FADT_RESET_VALUE]);
    else outb((uint16_t)address, fadt[FADT_RESET_VALUE]);
    return 0;
}

_Noreturn void arch_system_power_off(void) {
    platform_storage_flush();
    kprintf("power: power off requested (ACPI S5)\n");
    interrupts_disable();
    if (acpi_power_off() != 0) qemu_power_fallbacks();
    for (;;) cpu_halt();
}

_Noreturn void arch_system_restart(void) {
    platform_storage_flush();
    kprintf("power: restart requested (ACPI reset)\n");
    interrupts_disable();
    if (acpi_reset() != 0) {
        /* Keyboard-controller reset and the PCI reset control register. */
        outb(0x64, 0xfe);
        outb(0xcf9, 0x06);
        outb(0xcf9, 0x0e);
    }
    for (;;) cpu_halt();
}
