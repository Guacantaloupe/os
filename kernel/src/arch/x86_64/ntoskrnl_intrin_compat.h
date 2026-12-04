/* MinGW's DDK emits this intrinsic even when the kernel target disables SSE. */
#define __builtin_ia32_sfence() __asm__ __volatile__("sfence" ::: "memory")
