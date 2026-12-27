#ifndef KERNEL_ARCH_X86_64_WINDOWS_SYS_KERNEL_STAGE1_H
#define KERNEL_ARCH_X86_64_WINDOWS_SYS_KERNEL_STAGE1_H

#include <stdint.h>

#if defined(__x86_64__)
/* Load and execute one validated PE32+ AMD64 Native-subsystem image in Ring 0
 * through the stage-1 Windows driver shim. `file_image` is a boot-module view
 * or any bounded kernel-readable image. Returns 0 on success and a negative
 * stage code on failure. It does not register a device in the OS namespace and
 * does not implement the general NT I/O manager. */
int windows_sys_kernel_stage1_load(const void *file_image, uint64_t file_size);

/* Boot hook: if a Limine module tagged windows-sys:wdm-ioctl is present, load
 * and run it; otherwise return without logging or changing boot state. */
void windows_sys_kernel_stage1_boot_selftest(void);
#endif

#endif
