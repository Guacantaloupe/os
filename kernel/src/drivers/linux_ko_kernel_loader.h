#ifndef KERNEL_LINUX_KO_KERNEL_LOADER_H
#define KERNEL_LINUX_KO_KERNEL_LOADER_H

#include <stdint.h>

/*
 * Kernel-mode Linux ELF64 relocatable-module loader, stage 1.
 *
 * This is a deliberately small, trusted-image loader for x86-64 test modules.
 * It is not a general Linux module loader, not a sandbox, and not a user
 * loading path. Module code runs in the current kernel context; a bad image
 * can corrupt or stop the OS. See docs/targets/linux-ko-kernel-stage1.md.
 */

#define LINUX_KO_KERNEL_MAX_IMAGE_BYTES (1024U * 1024U)
#define LINUX_KO_KERNEL_MAX_PAGES 128U
#define LINUX_KO_KERNEL_MAX_SECTIONS 64U
#define LINUX_KO_KERNEL_MAX_VERSIONS 32U
#define LINUX_KO_KERNEL_MAX_NAME_BYTES 256U
#define LINUX_KO_KERNEL_PAGE_SIZE 4096U

/* The module is compiled for the SysV x86-64 ABI. The host regression harness
 * runs on Windows x64, so only that build requests the explicit sysv_abi
 * calling convention for the module entry points. */
#if defined(LINUX_KO_KERNEL_HOST_TEST)
#define LINUX_KO_KERNEL_CALL_ABI __attribute__((sysv_abi))
#else
#define LINUX_KO_KERNEL_CALL_ABI
#endif

typedef struct {
    /* Reserve `pages` contiguous writable, non-executable pages and return
     * their load-time virtual base. The loader fills them, applies relocs,
     * then calls protect() for the code/rodata/data page ranges. */
    int (*reserve)(uint64_t pages, uint64_t *base_out, void *context);
    /* Change permissions for page_offset..page_offset+pages (page units). */
    int (*protect)(uint64_t base, uint64_t page_offset, uint64_t pages,
                   int writable, int executable, void *context);
    /* Unmap and release a region obtained from reserve(). */
    void (*release)(uint64_t base, uint64_t pages, void *context);
    void *context;
} linux_ko_kernel_memory_t;

/* Resolve one target-kernel ABI name to an address and the Linux 6.8
 * modversions CRC for that contract. The resolver is also called for the
 * "module_layout" marker (address is ignored). Unknown names or mismatched
 * CRCs must fail. */
typedef int (*linux_ko_kernel_symbol_resolver_t)(
    void *context, const char *name, uint32_t name_length,
    uint64_t *address_out, uint32_t *crc_out);

enum {
    LINUX_KO_KERNEL_MODULE_EMPTY = 0,
    LINUX_KO_KERNEL_MODULE_LOADED = 1,
    LINUX_KO_KERNEL_MODULE_ACTIVE = 2,
    LINUX_KO_KERNEL_MODULE_STOPPED = 3,
    LINUX_KO_KERNEL_MODULE_FAILED = 4
};

typedef struct {
    uint64_t base;
    uint64_t pages;
    uint64_t init_address;
    uint64_t exit_address;
    uint32_t code_pages;
    uint32_t rodata_pages;
    uint32_t data_pages;
    uint8_t has_exit;
    uint8_t state;
    uint8_t reserved[6];
    linux_ko_kernel_memory_t memory;
} linux_ko_kernel_module_t;

/* Parse, lay out, copy, and relocate one Linux x86-64 ELF64 ET_REL image into
 * reserved kernel pages. The expected module name, license, vermagic, and
 * modversions records must match. On success the module is LOADED and its
 * init/exit callbacks have not run. The caller owns the image bytes for the
 * duration of this call; they are not retained after return. */
int linux_ko_kernel_module_load(
    linux_ko_kernel_module_t *module,
    const uint8_t *image, uint64_t image_size,
    const char *expected_name, const char *expected_vermagic,
    linux_ko_kernel_symbol_resolver_t resolve_symbol, void *resolve_context,
    const linux_ko_kernel_memory_t *memory);

/* Call init_module in the current kernel context. Returns 0 only when the
 * module returned 0; a module that returns nonzero is marked FAILED. A
 * callback fault or hang is a kernel fault/hang; there is no isolation. */
int linux_ko_kernel_module_start(linux_ko_kernel_module_t *module);

/* Call cleanup_module if the module was active and exports one. */
void linux_ko_kernel_module_stop(linux_ko_kernel_module_t *module);

/* Unmap and release the module pages. A still-ACTIVE module is rejected so
 * the caller must stop it first. */
int linux_ko_kernel_module_unload(linux_ko_kernel_module_t *module);

#endif
