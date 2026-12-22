#ifndef KERNEL_KPRINTF_H
#define KERNEL_KPRINTF_H

#include <stdarg.h>
#include <stddef.h>
#include "io.h"

/* Minimal freestanding printf: %c %s %d %i %u %x %X %p, l/ll/z lengths. */
void kprintf(const char *fmt, ...);
void kvprintf(const char *fmt, va_list args);
/* Write console bytes atomically with respect to kernel log records. */
void kconsole_write(const void *buffer, size_t length);
#if defined(__x86_64__)
/* Preserve short writes when the serial transmitter is unavailable. */
size_t kconsole_try_write(const void *buffer, size_t length);
#endif

/* Disable interrupts and halt forever. */
_Noreturn void halt(void);

#define kpanic(fmt, ...) \
    do { \
        kprintf("!!! KERNEL PANIC at %s:%d: " fmt "\n", __FILE__, __LINE__, ##__VA_ARGS__); \
        interrupts_disable(); \
        for (;;) { \
            cpu_halt(); \
        } \
    } while (0)

#endif
