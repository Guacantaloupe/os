#ifndef KERNEL_LINUX_LAYOUT_SELFTEST_H
#define KERNEL_LINUX_LAYOUT_SELFTEST_H

/* Ring-3 Linux ABI test for Wine's x86-64 address-space requirements:
 * large lazy PROT_NONE/MAP_NORESERVE reservations, MAP_FIXED_NOREPLACE
 * collisions, MAP_FIXED commits inside lazy reservations, lazy mprotect and
 * lazy munmap. Panics on failure and logs PASS on success. */
void linux_layout_selftest(void);

#endif
