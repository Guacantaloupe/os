/*
 * HOST LOGIC HARNESS for kernel/src/arch/x86_64/windows_sys_kernel_stage1.c.
 *
 * This is NOT Ring 0 runtime evidence. It compiles the same stage-1 loader
 * source for the Windows host and substitutes host VirtualAlloc/VirtualProtect,
 * malloc/free and printf for the kernel VMM, heap and console. It verifies
 * that the loader's PE parse, W^X mapping, DIR64 relocation, ntoskrnl import
 * resolution, DriverEntry/DRIVER_OBJECT construction, CREATE/DEVICE_CONTROL/
 * CLOSE dispatch and DriverUnload cleanup all complete for the synthetic WDM
 * fixture. True Ring 0 execution still requires a boot test.
 */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "../kernel/src/arch/x86_64/windows_sys_kernel_stage1.h"

#ifndef STAGE1_HOST_DEFAULT_DRIVER
#define STAGE1_HOST_DEFAULT_DRIVER "build/windows-wdm-ioctl-fixture/wdm_ioctl.sys"
#endif

#define CHECK(e) do { if (!(e)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #e); return 1; \
} } while (0)

void *kmalloc(size_t size) {
    return calloc(1, size ? size : 1);
}

void kfree(void *ptr) {
    free(ptr);
}

void kprintf(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
}

int boot_module_find(const char *tag, const char **start, uint64_t *size) {
    (void)tag;
    if (start) *start = 0;
    if (size) *size = 0;
    return -1;
}

int kernel_rng_bytes(void *output, size_t length) {
    if (!output && length) return -1;
    uint8_t *bytes = output;
    for (size_t i = 0; i < length; ++i)
        bytes[i] = (uint8_t)(0xA5U ^ (uint8_t)(i * 37U));
    if (length >= 8U) {
        static const uint64_t cookie = 0x0000123456789ABCULL;
        memcpy(output, &cookie, sizeof(cookie));
    }
    return 0;
}

/*
 * Host stand-ins for the kernel's shared stage-1 module mapping arena. The
 * loader is compiled with STAGE1_KERNEL_IMAGE_BASE=0x20000000 so the host VMM
 * mock can reserve a user-mode executable range; the physics token is a dummy
 * because the mock's unmap owns the host allocation.
 */
uint64_t pmm_alloc_frames(uint64_t pages) {
    (void)pages;
    return 0x100000ULL;
}

void pmm_free_frames(uint64_t phys, uint64_t pages) {
    (void)phys;
    (void)pages;
}

int vmm_map_kernel_module_range(uint64_t virt, uint64_t phys, uint64_t pages) {
    (void)phys;
    if (!pages || pages > (SIZE_MAX / 4096U)) return -1;
    void *mapped = VirtualAlloc((void *)(uintptr_t)virt,
                                (SIZE_T)(pages * 4096U),
                                MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    return mapped == (void *)(uintptr_t)virt ? 0 : -1;
}

int vmm_protect_kernel_module_range(uint64_t virt, uint64_t pages,
                                    int writable, int executable) {
    if (!virt || !pages || (writable && executable)) return -1;
    DWORD protection = executable ? PAGE_EXECUTE_READ :
        (writable ? PAGE_READWRITE : PAGE_READONLY);
    DWORD old = 0;
    for (uint64_t i = 0; i < pages; ++i) {
        if (!VirtualProtect((uint8_t *)(uintptr_t)virt + i * 4096U, 4096U,
                            protection, &old))
            return -1;
    }
    return 0;
}

int vmm_unmap_kernel_module_range(uint64_t virt, uint64_t pages) {
    (void)pages;
    return virt && VirtualFree((void *)(uintptr_t)virt, 0, MEM_RELEASE) ? 0 : -1;
}

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : STAGE1_HOST_DEFAULT_DRIVER;
    FILE *file = fopen(path, "rb");
    if (!file) {
        fprintf(stderr, "cannot open fixture: %s\n", path);
        return 1;
    }
    if (fseek(file, 0, SEEK_END) != 0) { fclose(file); return 1; }
    long length = ftell(file);
    if (length <= 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return 1;
    }
    uint8_t *image = malloc((size_t)length);
    if (!image) { fclose(file); return 1; }
    if (fread(image, 1, (size_t)length, file) != (size_t)length) {
        fclose(file);
        free(image);
        return 1;
    }
    fclose(file);

    printf("windows-sys-kernel-stage1 host harness: driver image = %s\n", path);
    int rc = windows_sys_kernel_stage1_load(image, (uint64_t)length);
    printf("windows-sys-kernel-stage1 host harness: load result = %d\n", rc);
    if (rc != 0) {
        free(image);
        return 1;
    }
    puts("PASS windows-sys-kernel-stage1 host logic harness: PE map/W^X, "
         "DIR64 relocation, ntoskrnl import resolution, DriverEntry, "
         "driver-specific device path and DriverUnload completed");
    free(image);
    return 0;
}
