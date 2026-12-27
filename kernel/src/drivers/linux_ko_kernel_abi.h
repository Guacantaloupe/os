#ifndef KERNEL_LINUX_KO_KERNEL_ABI_H
#define KERNEL_LINUX_KO_KERNEL_ABI_H

#include <stdint.h>

/* Stage-1 target identity for the kernel-mode loader test. The module is a
 * genuine Linux 6.8.0-31-generic ELF64 object; the OS supplies only the
 * explicitly listed ABI adapters, not a Linux kernel. */
#define LINUX_KO_KERNEL_ABI_VERSION 1U
#define LINUX_KO_KERNEL_MODULE_NAME "linux_ko_kernel_probe"
#define LINUX_KO_KERNEL_EXPECTED_VERMAGIC \
    "6.8.0-31-generic SMP preempt mod_unload modversions "

/* Matches linux_ko_kernel_symbol_resolver_t in linux_ko_kernel_loader.h. */
int linux_ko_kernel_abi_resolve(
    void *context, const char *name, uint32_t name_length,
    uint64_t *address_out, uint32_t *crc_out);

/* Clear per-stage adapter state (the opaque NLS registration table) after a
 * module has been fully unloaded. */
void linux_ko_kernel_abi_reset(void);

/* Number of currently registered opaque NLS tables; used by the stage-1
 * selftest to verify the stock nls_iso8859-1 init/exit shim path. */
uint32_t linux_ko_kernel_abi_nls_count(void);

#endif
