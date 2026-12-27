#ifndef KERNEL_LINUX_KO_KERNEL_PLATFORM_H
#define KERNEL_LINUX_KO_KERNEL_PLATFORM_H

#include "linux_ko_kernel_loader.h"

/* Fill the x86-64 kernel mapping operations used by the stage-1 loader. The
 * implementation is single-CPU only and uses the fixed VMM module arena. */
int linux_ko_kernel_platform_memory(linux_ko_kernel_memory_t *memory_out);

#endif
