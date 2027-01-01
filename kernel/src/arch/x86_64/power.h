#ifndef KERNEL_X86_64_POWER_H
#define KERNEL_X86_64_POWER_H

/* Flush persistent block devices, then enter ACPI S5 (power off) or reset the
 * machine.  Both calls do not return on success. */
_Noreturn void arch_system_power_off(void);
_Noreturn void arch_system_restart(void);

#endif
