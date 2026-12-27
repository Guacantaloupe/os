#include "linux_ko_kernel_stage1.h"

#include "linux_ko_kernel_abi.h"
#include "linux_ko_kernel_loader.h"
#include "linux_ko_kernel_platform.h"

#include "../boot.h"
#include "../kprintf.h"
#include "../smp.h"

#include <stdint.h>

#define LINUX_KO_KERNEL_STAGE1_BOOT_TAG "linux-ko:kernel-stage1"
#define LINUX_KO_KERNEL_STOCK_NLS_BOOT_TAG "linux-ko:stock-nls-iso8859-1"
#define LINUX_KO_KERNEL_STOCK_NLS_NAME "nls_iso8859_1"

static int linux_ko_kernel_stage1_run(const char *tag, const char *module_name,
                                      const char *label, int expect_nls) {
    const char *image = 0;
    uint64_t image_size = 0;
    linux_ko_kernel_module_t module;
    linux_ko_kernel_memory_t memory;
    int result;
    if (boot_module_find(tag, &image, &image_size) != 0) return 0;
    if (linux_ko_kernel_platform_memory(&memory) != 0) {
        kprintf("linux-ko-kernel: %s platform setup FAILED\n", label);
        return -1;
    }
    linux_ko_kernel_abi_reset();
    result = linux_ko_kernel_module_load(
        &module, (const uint8_t *)image, image_size, module_name,
        LINUX_KO_KERNEL_EXPECTED_VERMAGIC, linux_ko_kernel_abi_resolve, 0,
        &memory);
    if (result != 0) {
        kprintf("linux-ko-kernel: %s load FAILED\n", label);
        return -1;
    }
    kprintf("linux-ko-kernel: %s load PASS (elf64 relocatable, %lu bytes)\n",
            label, image_size);
    result = linux_ko_kernel_module_start(&module);
    if (result != 0) {
        kprintf("linux-ko-kernel: %s init FAILED\n", label);
        (void)linux_ko_kernel_module_unload(&module);
        linux_ko_kernel_abi_reset();
        return -1;
    }
    if ((linux_ko_kernel_abi_nls_count() != 0) != (expect_nls != 0)) {
        kprintf("linux-ko-kernel: %s init FAILED (NLS registration state)\n",
                label);
        /* init returned success, so the module is ACTIVE; run its exit path
         * before unload so the failed check does not retain the mapping. */
        linux_ko_kernel_module_stop(&module);
        (void)linux_ko_kernel_module_unload(&module);
        linux_ko_kernel_abi_reset();
        return -1;
    }
    kprintf("linux-ko-kernel: %s init PASS\n", label);
    if (expect_nls)
        kprintf("linux-ko-kernel: %s NLS registration PASS\n", label);
    linux_ko_kernel_module_stop(&module);
    if (linux_ko_kernel_abi_nls_count() != 0) {
        kprintf("linux-ko-kernel: %s exit FAILED (NLS still registered)\n",
                label);
        (void)linux_ko_kernel_module_unload(&module);
        linux_ko_kernel_abi_reset();
        return -1;
    }
    kprintf("linux-ko-kernel: %s exit PASS\n", label);
    if (expect_nls)
        kprintf("linux-ko-kernel: %s NLS unregistration PASS\n", label);
    if (linux_ko_kernel_module_unload(&module) != 0) {
        kprintf("linux-ko-kernel: %s unload FAILED\n", label);
        return -1;
    }
    linux_ko_kernel_abi_reset();
    kprintf("linux-ko-kernel: %s unload PASS\n", label);
    kprintf("linux-ko-kernel: %s PASS\n", label);
    return 1;
}

int linux_ko_kernel_stage1_selftest(void) {
    int synthetic, stock, ran = 0;
    if (smp_cpu_count() != 1) {
        kprintf("linux-ko-kernel: stage1 skipped (stage 1 requires one CPU)\n");
        return 0;
    }
    synthetic = linux_ko_kernel_stage1_run(
        LINUX_KO_KERNEL_STAGE1_BOOT_TAG, LINUX_KO_KERNEL_MODULE_NAME,
        "stage1", 0);
    if (synthetic < 0) return -1;
    ran += synthetic;
    stock = linux_ko_kernel_stage1_run(
        LINUX_KO_KERNEL_STOCK_NLS_BOOT_TAG,
        LINUX_KO_KERNEL_STOCK_NLS_NAME, "stock-nls", 1);
    if (stock < 0) return -1;
    ran += stock;
    if (!ran) {
        kprintf("linux-ko-kernel: stage1 skipped (no Linux .ko boot module)\n");
    }
    return 0;
}
