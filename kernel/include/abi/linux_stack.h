#ifndef OS_ABI_LINUX_STACK_H
#define OS_ABI_LINUX_STACK_H

/* The Linux ELF loader maps a fixed initial stack and leaves a guard page
 * below it. RLIMIT_STACK reports this same usable capacity. */
#define LINUX_USER_STACK_PAGES 128U

#endif
