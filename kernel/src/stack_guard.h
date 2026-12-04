#ifndef KERNEL_STACK_GUARD_H
#define KERNEL_STACK_GUARD_H

#include <stddef.h>
#include <stdint.h>

void stack_guard_init(uint64_t boot_entropy);
/* Boot-time entropy expansion; returns -1 if no entropy source was seeded. */
int stack_guard_random_bytes(void *output, size_t length);

#endif
