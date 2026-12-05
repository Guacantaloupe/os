#include "kprintf.h"
#include "rng.h"
#include "stack_guard.h"

#include <stdint.h>

/* Set from the kernel DRBG before SMP or untrusted code starts. */
uintptr_t __stack_chk_guard;

__attribute__((no_stack_protector))
int stack_guard_init(void) {
    for (unsigned int attempt = 0; attempt < 4; ++attempt) {
        uintptr_t guard = 0;
        if (kernel_rng_bytes(&guard, sizeof(guard)) != 0) return -1;
        /* Preserve the terminator byte used by stack protector canaries. */
        guard &= ~(uintptr_t)0xffU;
        if (guard) {
            __stack_chk_guard = guard;
            return 0;
        }
    }
    return -1;
}

__attribute__((noreturn, no_stack_protector))
void __stack_chk_fail(void) {
    kpanic("stack protector detected kernel stack corruption");
}
