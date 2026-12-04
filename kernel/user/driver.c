/* First userspace driver: COM2 UART in loopback, interrupt-driven.
 * Runs in ring 3 with only COM2 port access granted by the TSS bitmap and an
 * Irq capability: the hardware interrupt arrives as an IPC message.
 * No kernel code touches the device. */

#include "../include/abi/syscall.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned long u64;

static inline void outb(u16 port, u8 v) {
    __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(port));
}

static inline u8 inb(u16 port) {
    u8 v;
    __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

#define COM2 0x2F8

#define UART_RBR 0 /* receive buffer */
#define UART_THR 0 /* transmit holding */
#define UART_IER 1 /* interrupt enable */
#define UART_FCR 2 /* FIFO control */
#define UART_LCR 3 /* line control */
#define UART_MCR 4 /* modem control */
#define UART_LSR 5 /* line status */

void _start(void) {
    syscall1(SYS_DEBUG_LOG, (u64) "uart driver: starting (ring 3)");

    /* UART init: 115200 8N1, FIFO on, loopback, OUT2 (gates IRQ to bus) */
    outb(COM2 + UART_IER, 0x00);
    outb(COM2 + UART_LCR, 0x80); /* DLAB */
    outb(COM2 + UART_RBR, 0x01); /* divisor lo */
    outb(COM2 + UART_IER, 0x00); /* divisor hi */
    outb(COM2 + UART_LCR, 0x03); /* 8N1, DLAB off */
    outb(COM2 + UART_FCR, 0x07); /* FIFO on, clear queues, 1-byte trigger */
    outb(COM2 + UART_MCR, 0x18); /* loopback | OUT2 */

    /* bind IRQ3 to our endpoint (cap handle 0) */
    u64 rc = syscall2(SYS_IRQ_BIND, 2, 0);
    syscall2(SYS_DEBUG_U64, (u64) "uart driver: irq bind rc", rc);

    outb(COM2 + UART_IER, 0x01); /* RX data available interrupt */

    /* send one byte into the loopback; the RX interrupt should follow */
    outb(COM2 + UART_THR, 0x5A);
    syscall2(SYS_DEBUG_U64, (u64) "uart driver: lsr after tx", inb(COM2 + UART_LSR));

    ipc_msg_t m = {0};
    syscall2(SYS_EP_RECV, 0, (u64)&m);
    syscall2(SYS_DEBUG_U64, (u64) "uart driver: irq message, line", m.label);

    u8 lsr = inb(COM2 + UART_LSR);
    u8 byte = inb(COM2 + UART_RBR);
    syscall2(SYS_DEBUG_U64, (u64) "uart driver: lsr", lsr);
    syscall2(SYS_DEBUG_U64, (u64) "uart driver: received byte", byte);
    u64 ack_rc = syscall2(SYS_IRQ_ACK, 2, 0);
    syscall2(SYS_DEBUG_U64, (u64) "uart driver: irq ack rc", ack_rc);

    if (byte != 0x5A) {
        syscall1(SYS_DEBUG_LOG, (u64) "uart driver: LOOPBACK MISMATCH");
    }

    /* report success to the kernel service (echo ep is cap handle 1) */
    m.label = 88;
    syscall2(SYS_EP_SEND, 1, (u64)&m);

    syscall1(SYS_THREAD_EXIT, 0);
    for (;;) {
    }
}
