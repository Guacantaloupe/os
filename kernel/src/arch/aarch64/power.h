#ifndef KERNEL_AARCH64_POWER_H
#define KERNEL_AARCH64_POWER_H

/* Flush persistent block devices, then request PSCI SYSTEM_OFF/RESET.
 * Both calls do not return on success. */
_Noreturn void arch_system_power_off(void);
_Noreturn void arch_system_restart(void);

#endif
