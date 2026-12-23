#ifndef OS_DRIVER_COMPAT_LINUX_LINK_SET_H
#define OS_DRIVER_COMPAT_LINUX_LINK_SET_H

#include "driver_compat_linux_shared_image.h"

#define DRIVER_COMPAT_LINUX_LINK_EXPORT_MAX 64U
#define DRIVER_COMPAT_LINUX_LINK_NAMESPACE_MAX 128U
#define DRIVER_COMPAT_LINUX_LINK_GPL_ONLY 1U
#define DRIVER_COMPAT_LINUX_LINK_OBJECT 1U
#define DRIVER_COMPAT_LINUX_LINK_FUNCTION 2U

/* Manifest entries come from the exact target Module.symvers and are bound
 * to the SHA-256 of each input module. Strings are length-delimited. */
typedef struct {
    const char *name;
    uint32_t name_length;
    const char *name_space;
    uint32_t namespace_length;
    uint32_t provider;
    uint32_t type;
    uint32_t object_size;
    uint32_t crc;
    uint32_t flags;
} driver_compat_linux_link_export_t;

typedef struct {
    const uint8_t *file;
    uint64_t file_size;
    uint8_t sha256[32];
    const char *version;
    uint32_t version_length;
    uint32_t guest_base;
    uint32_t percpu_base;
    uint8_t *code_scratch;
    uint32_t code_capacity;
    uint8_t *data_scratch;
    uint32_t data_capacity;
} driver_compat_linux_link_module_t;

typedef struct {
    const char *vermagic;
    uint32_t kernel_percpu_size;
    void *context;
    driver_compat_elf64_import_resolver_t resolve_import;
    driver_compat_elf64_percpu_resolver_t resolve_percpu;
    driver_compat_elf64_kernel_data_resolver_t resolve_kernel_data;
    driver_compat_elf64_symbol_crc_validator_t validate_crc;
    /* Return 1 for a target-kernel export, 0 for absent, negative for error. */
    int (*kernel_has_symbol)(void *context, const char *name, uint32_t length);
    const driver_compat_elf64_hostcall_dependency_t *helpers;
    uint32_t helper_count;
    /* Optional additional ABI-specific checks on the verified input bytes. */
    int (*validate_module)(void *context, const uint8_t *file, uint64_t size,
                           const uint8_t sha256[32]);
} driver_compat_linux_link_policy_t;

typedef struct {
    driver_compat_elf64_image_info_t modules[DRIVER_COMPAT_LINUX_IMAGE_MODULE_MAX];
    driver_compat_linux_shared_image_t image;
} driver_compat_linux_link_result_t;

/* Stage a provider-first set into one non-executable buffer. All inputs,
 * manifest strings, and output/scratch buffers must have independent lifetimes.
 * The result and image are published only on success. No guest is started and
 * no hardware authority is granted. The caller must retain the ELF inputs
 * while result export names are used. Scratch is erased on return. */
int driver_compat_linux_link_set(
    const driver_compat_linux_link_policy_t *policy,
    const driver_compat_linux_link_module_t *modules, uint32_t module_count,
    const driver_compat_linux_link_export_t *exports, uint32_t export_count,
    uint8_t *image, uint32_t image_capacity, uint32_t image_size,
    uint32_t percpu_guest_base, uint32_t percpu_size,
    const uint8_t *kernel_percpu_initial,
    driver_compat_linux_link_result_t *result);

#endif
