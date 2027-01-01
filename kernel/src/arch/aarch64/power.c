#include "power.h"

#include "../../kprintf.h"
#include "../../storage/block.h"

/* PSCI 0.2 function IDs.  QEMU's virt machine (and firmware with an EL3
 * monitor) implements these through SMC; the conduit is selected by the
 * firmware device tree, which this first version does not parse. */
#define PSCI_FN_SYSTEM_OFF 0x84000008UL
#define PSCI_FN_SYSTEM_RESET 0x84000009UL

static long psci_smc(unsigned long function, unsigned long argument) {
    register unsigned long x0 __asm__("x0") = function;
    register unsigned long x1 __asm__("x1") = argument;
    __asm__ volatile("smc #0"
                     : "+r"(x0)
                     : "r"(x1)
                     : "x2", "x3", "x4", "x5", "x6", "x7", "memory");
    return (long)x0;
}

static void platform_storage_flush(void) {
    for (uint32_t id = 1; id < BLOCK_DEVICE_MAX; ++id)
        (void)block_device_flush(id);
}

_Noreturn void arch_system_power_off(void) {
    platform_storage_flush();
    kprintf("power: power off requested (PSCI SYSTEM_OFF)\n");
    __asm__ volatile("msr daifset, #2" ::: "memory");
    (void)psci_smc(PSCI_FN_SYSTEM_OFF, 0);
    for (;;) __asm__ volatile("wfi" ::: "memory");
}

_Noreturn void arch_system_restart(void) {
    platform_storage_flush();
    kprintf("power: restart requested (PSCI SYSTEM_RESET)\n");
    __asm__ volatile("msr daifset, #2" ::: "memory");
    (void)psci_smc(PSCI_FN_SYSTEM_RESET, 0);
    for (;;) __asm__ volatile("wfi" ::: "memory");
}
