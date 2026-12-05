#ifndef KERNEL_STACK_GUARD_H
#define KERNEL_STACK_GUARD_H

#include <stddef.h>
#include <stdint.h>

/* Installs a random stack canary after the kernel RNG is initialized. */
int stack_guard_init(void);

#endif
