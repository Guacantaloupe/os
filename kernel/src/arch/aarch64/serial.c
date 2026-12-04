#include "../../serial.h"
#include "../../mm/vmm.h"
#include "../../mm/pmm.h"
#include "../../obj/mmio.h"
#include "../../kprintf.h"
#include "../../sync.h"
#include "fdt.h"

#include <stdint.h>

#define SERIAL_POLL_LIMIT 10000U
static volatile uint32_t *uart;
static volatile uint32_t *aux_uart;
static uint64_t uart_phys_base;
static uint64_t aux_uart_phys_base;
static spinlock_t serial_lock = SPINLOCK_INIT;
#define UART_DR (uart[0x00 / 4])
#define UART_FR (uart[0x18 / 4])
#define UART_IBRD (uart[0x24 / 4])
#define UART_FBRD (uart[0x28 / 4])
#define UART_LCRH (uart[0x2C / 4])
#define UART_CR (uart[0x30 / 4])
#define UART_IMSC (uart[0x38 / 4])

int serial_set_mmio_region(uint64_t phys, uint64_t size) {
    if (uart || uart_phys_base || !phys || (phys & 0xFFFU) ||
        size < 0x1000U || size > FDT_MMIO_REGION_MAX_SIZE ||
        phys > UINT64_MAX - size) return -1;
    uint64_t pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;
    if (!pmm_phys_range_is_device_mmio(phys, pages) ||
        mmio_protect_phys_range(phys, pages) != 0) return -1;
    uart_phys_base = phys;
    return 0;
}

int serial_set_aux_mmio_region(uint64_t phys, uint64_t size) {
    if (aux_uart || aux_uart_phys_base || !phys || (phys & 0xFFFU) ||
        size < 0x1000U || size > FDT_MMIO_REGION_MAX_SIZE ||
        phys > UINT64_MAX - size ||
        (uart_phys_base && phys < uart_phys_base + 0x1000U &&
         uart_phys_base < phys + 0x1000U)) return -1;
    uint64_t pages = (size + PAGE_SIZE - 1U) / PAGE_SIZE;
    if (!pmm_phys_range_is_device_mmio(phys, pages) ||
        mmio_protect_phys_range(phys, pages) != 0) return -1;
    aux_uart_phys_base = phys;
    return 0;
}

static void serial_program_uart(volatile uint32_t *device,
                                uint32_t control) {
    device[0x30 / 4] = 0;
    device[0x38 / 4] = 0;
    device[0x24 / 4] = 1;
    device[0x28 / 4] = 40;
    device[0x2C / 4] = (3U << 5) | (1U << 4); /* 8N1, FIFO */
    device[0x30 / 4] = control;
}

void serial_init(void) {
    if (!uart_phys_base)
        kpanic("aarch64 serial: refusing to map an unvalidated UART");
    uart = (volatile uint32_t *)vmm_map_mmio(uart_phys_base, 0x1000);
    if (!uart) kpanic("aarch64 serial: primary UART mapping failed");
    serial_program_uart(uart, (1U << 9) | (1U << 8) | 1U);
}

int serial_init_aux(void) {
    if (!aux_uart_phys_base || aux_uart) return -1;
    aux_uart = (volatile uint32_t *)vmm_map_mmio(
        aux_uart_phys_base, 0x1000);
    if (!aux_uart) return -1;
    serial_program_uart(aux_uart, (1U << 9) | 1U);
    return 0;
}

void serial_putc(char c) {
    uint64_t flags = spin_lock_irqsave(&serial_lock);
    if (!uart) goto out; /* Early boot failure before the MMIO mapping exists. */
    if (c == '\n') {
        uint32_t i;
        for (i = 0; i < SERIAL_POLL_LIMIT; ++i) {
            if (!(UART_FR & (1U << 5))) break;
            __asm__ volatile("yield");
        }
        if (i == SERIAL_POLL_LIMIT) goto out;
        UART_DR = '\r';
    }
    for (uint32_t i = 0; i < SERIAL_POLL_LIMIT; ++i) {
        if (!(UART_FR & (1U << 5))) {
            UART_DR = (uint8_t)c;
            goto out;
        }
        __asm__ volatile("yield");
    }
out:
    spin_unlock_irqrestore(&serial_lock, flags);
}

int serial_try_getc(char *out) {
    if (!out || !uart || (UART_FR & (1U << 4)))
        return 0;
    *out = (char)(UART_DR & 0xFFU);
    return 1;
}

int serial_aux_available(void) {
    return aux_uart != 0;
}

int serial_aux_try_getc(char *out) {
    if (!out || !aux_uart || (aux_uart[0x18 / 4] & (1U << 4)))
        return 0;
    *out = (char)(aux_uart[0x00 / 4] & 0xFFU);
    return 1;
}

void serial_write(const char *s) {
    while (*s) serial_putc(*s++);
}
