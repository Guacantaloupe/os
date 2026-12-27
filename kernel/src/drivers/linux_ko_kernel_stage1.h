#ifndef KERNEL_LINUX_KO_KERNEL_STAGE1_H
#define KERNEL_LINUX_KO_KERNEL_STAGE1_H

/* Stage-1 kernel-mode Linux module loader self-test. It loads the ELF64 .ko
 * boot module tagged "linux-ko:kernel-stage1", runs init_module and
 * cleanup_module in the current kernel context, and unmaps it. Returns 0 when
 * the module is absent/skipped or the whole lifecycle passed; returns -1 on a
 * loader or lifecycle failure. Test-only; see
 * docs/targets/linux-ko-kernel-stage1.md. */
int linux_ko_kernel_stage1_selftest(void);

#endif
