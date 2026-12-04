#ifndef KERNEL_SYNC_H
#define KERNEL_SYNC_H

#include <stdint.h>
#include "io.h"

/* irqsave spinlock: the SMP primitive for every shared kernel structure. */

typedef struct {
    volatile uint32_t locked;
} spinlock_t;

#define SPINLOCK_INIT { 0 }

static inline uint64_t spin_lock_irqsave(spinlock_t *l) {
    uint64_t flags = arch_irq_save();
    uint64_t spins = 0;
    while (__sync_lock_test_and_set(&l->locked, 1)) {
        while (l->locked) {
            cpu_pause();
            if (++spins == 2000000000ULL) {
                extern void spin_stuck(const void *lock);
                spin_stuck(l);
            }
        }
    }
    return flags;
}

static inline void spin_unlock_irqrestore(spinlock_t *l, uint64_t flags) {
    __sync_lock_release(&l->locked);
    arch_irq_restore(flags);
}

/* For the scheduler's lock-handoff across context_switch: the switched-in
 * thread releases a lock it did not acquire, always ending with IF=1. */
static inline void spin_unlock_irq_on(spinlock_t *l) {
    __sync_lock_release(&l->locked);
    interrupts_enable();
}

#endif
