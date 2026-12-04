#ifndef KERNEL_AARCH64_PLATFORM_IRQ_H
#define KERNEL_AARCH64_PLATFORM_IRQ_H

#include <stdint.h>

typedef uint32_t (*aarch64_kernel_irq_handler_t)(void *context);

/* Internal kernel-service routing; user IRQ capabilities cannot share a line. */
int aarch64_platform_irq_handler_install(
    uint32_t line, aarch64_kernel_irq_handler_t handler, void *context);
int aarch64_platform_irq_handler_install_ex(
    uint32_t line, aarch64_kernel_irq_handler_t handler, void *context,
    int edge_triggered);
int aarch64_platform_irq_handler_remove(
    uint32_t line, aarch64_kernel_irq_handler_t handler);
/* Mask/unmask an installed kernel handler while retaining exclusive ownership. */
int aarch64_platform_irq_handler_set_enabled(
    uint32_t line, aarch64_kernel_irq_handler_t handler, int enabled);

/* Busy-wait with local IRQs masked for at most KERNEL_CLOCK_STALL_MAX_US. */
int aarch64_platform_stall_microseconds(uint32_t microseconds);

#endif
