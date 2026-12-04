#include "../../serial.h"
#include "../../io.h"
#include "../../sync.h"

#define COM1 0x3F8
#define SERIAL_POLL_LIMIT 10000U

static spinlock_t serial_lock = SPINLOCK_INIT;

static int serial_wait_tx_ready(void) {
    for (uint32_t i = 0; i < SERIAL_POLL_LIMIT; ++i) {
        if (inb(COM1 + 5) & 0x20) return 1;
        __asm__ volatile("pause");
    }
    return 0;
}

void serial_init(void) {
    outb(COM1 + 1, 0x00); /* disable interrupts */
    outb(COM1 + 3, 0x80); /* DLAB on */
    outb(COM1 + 0, 0x01); /* divisor low: 115200 baud */
    outb(COM1 + 1, 0x00); /* divisor high */
    outb(COM1 + 3, 0x03); /* 8N1, DLAB off */
    outb(COM1 + 2, 0xC7); /* FIFO on, clear, 14-byte threshold */
    outb(COM1 + 4, 0x0B); /* DTR + RTS + OUT2 */
}

int serial_try_putc(char c) {
    uint64_t flags = spin_lock_irqsave(&serial_lock);
    int written = 0;
    if (c == '\n') {
        if (!serial_wait_tx_ready()) goto out;
        outb(COM1, '\r');
    }
    if (!serial_wait_tx_ready()) goto out;
    outb(COM1, (uint8_t)c);
    written = 1;
out:
    spin_unlock_irqrestore(&serial_lock, flags);
    return written;
}

void serial_putc(char c) {
    (void)serial_try_putc(c);
}

void serial_write(const char *s) {
    while (*s) {
        serial_putc(*s++);
    }
}
