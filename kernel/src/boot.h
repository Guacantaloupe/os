#ifndef KERNEL_BOOT_H
#define KERNEL_BOOT_H

#include <stdint.h>

/* Validated, bounded view of Limine boot modules for the driver manager. */
int boot_module_find(const char *tag, const char **start, uint64_t *size);
int boot_module_list_count(uint64_t *count);
int boot_module_get_info(uint64_t index, char *tag, uint64_t tag_capacity,
                         const char **start, uint64_t *size);

/* Load a bounded boot-module image into an isolated user address space. */
uint64_t load_user_image(const char *blob_start, const char *blob_end);

/* x86-64 ELF loader for isolated manifest drivers. */
#if defined(__x86_64__)
uint64_t load_elf64_user_image(const void *image, uint64_t image_size,
                               const char *argv0, uint64_t *entry_out,
                               uint64_t *stack_out, uint64_t *brk_base_out,
                               uint64_t *brk_limit_out);
/* Linux process image loader with bounded kernel-owned argv/envp vectors. */
uint64_t load_elf64_user_image_args(
    const void *image, uint64_t image_size, const char *execfn,
    const char *const *argv, uint64_t argc,
    const char *const *envp, uint64_t envc,
    uint64_t *entry_out, uint64_t *stack_out,
    uint64_t *brk_base_out, uint64_t *brk_limit_out);
#elif defined(__aarch64__)
enum {
    AARCH64_ELF_LOAD_PROCESS_STACK = 1U << 0,
    AARCH64_ELF_LOAD_LINUX_ABI = 1U << 1,
    AARCH64_ELF_LOAD_LINUX_PROCESS = AARCH64_ELF_LOAD_PROCESS_STACK |
                                     AARCH64_ELF_LOAD_LINUX_ABI,
};
uint64_t load_elf64_aarch64_driver(const void *image, uint64_t image_size,
                                  const char *argv0,
                                  int linux_process_stack,
                                  uint64_t *entry_out,
                                  uint64_t *stack_out,
                                  uint64_t *brk_base_out,
                                  uint64_t *brk_limit_out);
/* AArch64 ELF process loader with independent process-stack and Linux ABI
 * flags. OS-native apps request only PROCESS_STACK; Linux programs request
 * LINUX_PROCESS. */
uint64_t load_elf64_aarch64_image_args(
    const void *image, uint64_t image_size, const char *execfn,
    const char *const *argv, uint64_t argc,
    const char *const *envp, uint64_t envc, uint32_t load_flags,
    uint64_t *entry_out, uint64_t *stack_out,
    uint64_t *brk_base_out, uint64_t *brk_limit_out);
#endif

#endif
