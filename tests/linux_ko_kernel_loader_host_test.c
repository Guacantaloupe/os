/*
 * Host regression for the kernel-mode Linux .ko stage-1 loader core.
 *
 * This is not Ring 0 evidence. It executes the same bounded loader source used
 * by the kernel, maps the genuine Linux 6.8 test module with VirtualAlloc, and
 * calls its init/exit through explicit SysV ABI function pointers so the ELF
 * relocations, symbol CRCs, lifecycle, W^X protection, and teardown can be
 * checked without booting QEMU.
 */
#include <wchar.h>
#include <windows.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "drivers/linux_ko_kernel_loader.h"

#define HOST_MODULE_NAME "linux_ko_kernel_probe"
#define HOST_STOCK_NLS_NAME "nls_iso8859_1"
#define HOST_VERMAGIC \
    "6.8.0-31-generic SMP preempt mod_unload modversions "
#define HOST_SYNTHETIC_INIT_OUTPUT "linux-ko-kernel: init marker\n"
#define HOST_SYNTHETIC_EXIT_OUTPUT \
    "linux-ko-kernel: init marker\nlinux-ko-kernel: exit marker\n"

#define HOST_ABI __attribute__((sysv_abi))

static char host_output[4096];
static size_t host_output_length;

static void host_append(const char *text) {
    while (text && *text && host_output_length + 1 < sizeof(host_output))
        host_output[host_output_length++] = *text++;
    host_output[host_output_length] = 0;
}

/* _printk in the Linux test module is SysV-ABI variadic. The module only
 * uses constant format strings here, so the stub strips the Linux log-level
 * prefix and does not consume the unused variable arguments. */
static HOST_ABI int host_printk(const char *format, ...) {
    if (!format) return -1;
    if (format[0] == '\001' && format[1] &&
        ((format[1] >= '0' && format[1] <= '7') || format[1] == 'c'))
        format += 2;
    host_append(format);
    return 0;
}

static HOST_ABI void host_return_thunk(void) {
}

#define HOST_NLS_MAX 32U
static void *host_nls_tables[HOST_NLS_MAX];
static unsigned int host_nls_count;

static HOST_ABI int host_nls_register(void *table, void *owner) {
    (void)owner;
    if (!table) return -22;
    for (uint32_t i = 0; i < HOST_NLS_MAX; ++i) {
        if (host_nls_tables[i] == table) return -17;
        if (!host_nls_tables[i]) {
            host_nls_tables[i] = table;
            ++host_nls_count;
            return 0;
        }
    }
    return -28;
}

static HOST_ABI void host_nls_unregister(void *table) {
    for (uint32_t i = 0; i < HOST_NLS_MAX; ++i) {
        if (host_nls_tables[i] == table) {
            host_nls_tables[i] = 0;
            if (host_nls_count) --host_nls_count;
            return;
        }
    }
}

static void host_nls_reset(void) {
    memset(host_nls_tables, 0, sizeof(host_nls_tables));
    host_nls_count = 0;
}

typedef struct {
    const char *name;
    uint64_t address;
    uint32_t crc;
} host_symbol_t;

static const host_symbol_t host_symbols[] = {
    {
        "__x86_return_thunk",
        (uint64_t)(uintptr_t)&host_return_thunk,
        UINT32_C(0x5b8239ca)
    },
    {
        "__fentry__",
        (uint64_t)(uintptr_t)&host_return_thunk,
        UINT32_C(0xbdfb6dbb)
    },
    {
        "__register_nls",
        (uint64_t)(uintptr_t)&host_nls_register,
        UINT32_C(0x8ca5626b)
    },
    {
        "unregister_nls",
        (uint64_t)(uintptr_t)&host_nls_unregister,
        UINT32_C(0x4913f103)
    },
    {
        "_printk",
        (uint64_t)(uintptr_t)&host_printk,
        UINT32_C(0x122c3a7e)
    },
    {
        "module_layout",
        0U,
        UINT32_C(0xba863f72)
    },
};

static int host_resolve(void *context, const char *name, uint32_t name_length,
                        uint64_t *address_out, uint32_t *crc_out) {
    (void)context;
    if (!name || !name_length || !address_out || !crc_out) return -1;
    for (size_t i = 0; i < sizeof(host_symbols) / sizeof(host_symbols[0]); ++i) {
        const host_symbol_t *symbol = &host_symbols[i];
        if (strlen(symbol->name) != name_length ||
            memcmp(symbol->name, name, name_length) != 0)
            continue;
        *address_out = symbol->address;
        *crc_out = symbol->crc;
        return 0;
    }
    return -1;
}

typedef struct {
    uint64_t offset;
    uint64_t pages;
    int writable;
    int executable;
} host_protect_call_t;

typedef struct {
    void *base;
    uint64_t pages;
    int active;
    unsigned int protect_count;
    host_protect_call_t protects[8];
} host_memory_context_t;

static uintptr_t host_abs_distance(uint64_t a, uint64_t b) {
    return a > b ? (uintptr_t)(a - b) : (uintptr_t)(b - a);
}

static int host_reserve(uint64_t pages, uint64_t *base_out, void *context) {
    host_memory_context_t *state = (host_memory_context_t *)context;
    static const uint64_t candidates[] = {
        0x20000000ULL, 0x30000000ULL, 0x40000000ULL, 0x50000000ULL,
    };
    uintptr_t code_address = (uintptr_t)&host_printk;
    uintptr_t data_address = (uintptr_t)&host_return_thunk;
    if (!state || !base_out || !pages ||
        pages > LINUX_KO_KERNEL_MAX_PAGES || state->active)
        return -1;
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); ++i) {
        uint64_t candidate = candidates[i];
        void *base = VirtualAlloc((void *)(uintptr_t)candidate,
                                  (SIZE_T)(pages * LINUX_KO_KERNEL_PAGE_SIZE),
                                  MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!base) continue;
        /* PC32/PLT32 imports must be in signed 32-bit range of every module
         * page; low host image base keeps this true on Windows as well. */
        if (host_abs_distance((uint64_t)(uintptr_t)base, code_address) >
                0x60000000ULL ||
            host_abs_distance((uint64_t)(uintptr_t)base, data_address) >
                0x60000000ULL) {
            VirtualFree(base, 0, MEM_RELEASE);
            continue;
        }
        memset(base, 0, (size_t)(pages * LINUX_KO_KERNEL_PAGE_SIZE));
        state->base = base;
        state->pages = pages;
        state->active = 1;
        state->protect_count = 0;
        *base_out = (uint64_t)(uintptr_t)base;
        return 0;
    }
    return -1;
}

static int host_protect(uint64_t base, uint64_t page_offset, uint64_t pages,
                        int writable, int executable, void *context) {
    host_memory_context_t *state = (host_memory_context_t *)context;
    DWORD old_protect = 0;
    DWORD protection;
    if (!state || !state->active || !pages || base != (uint64_t)(uintptr_t)state->base ||
        page_offset > state->pages || pages > state->pages - page_offset ||
        (writable && executable) ||
        state->protect_count >=
            sizeof(state->protects) / sizeof(state->protects[0]))
        return -1;
    protection = executable ? PAGE_EXECUTE_READ :
                 (writable ? PAGE_READWRITE : PAGE_READONLY);
    if (!VirtualProtect((void *)(uintptr_t)(base +
                                           page_offset *
                                               LINUX_KO_KERNEL_PAGE_SIZE),
                        (SIZE_T)(pages * LINUX_KO_KERNEL_PAGE_SIZE),
                        protection, &old_protect))
        return -1;
    state->protects[state->protect_count].offset = page_offset;
    state->protects[state->protect_count].pages = pages;
    state->protects[state->protect_count].writable = writable;
    state->protects[state->protect_count].executable = executable;
    state->protect_count++;
    return 0;
}

static void host_release(uint64_t base, uint64_t pages, void *context) {
    host_memory_context_t *state = (host_memory_context_t *)context;
    if (!state || !state->active || base != (uint64_t)(uintptr_t)state->base ||
        pages != state->pages)
        return;
    VirtualFree((void *)(uintptr_t)base, 0, MEM_RELEASE);
    state->base = 0;
    state->pages = 0;
    state->active = 0;
    state->protect_count = 0;
}

static int host_has_protect(const host_memory_context_t *state,
                            uint64_t offset, uint64_t pages,
                            int writable, int executable) {
    for (unsigned int i = 0; i < state->protect_count; ++i) {
        const host_protect_call_t *call = &state->protects[i];
        if (call->offset == offset && call->pages == pages &&
            call->writable == writable && call->executable == executable)
            return 1;
    }
    return 0;
}

static int host_read_image(const char *path, uint8_t **image_out,
                           uint64_t *size_out) {
    FILE *file;
    long size;
    uint8_t *image;
    if (!path || !image_out || !size_out) return -1;
    file = fopen(path, "rb");
    if (!file) return -1;
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return -1;
    }
    size = ftell(file);
    if (size <= 0 || (uint64_t)size > LINUX_KO_KERNEL_MAX_IMAGE_BYTES ||
        fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return -1;
    }
    image = (uint8_t *)malloc((size_t)size);
    if (!image) {
        fclose(file);
        return -1;
    }
    if (fread(image, 1, (size_t)size, file) != (size_t)size) {
        free(image);
        fclose(file);
        return -1;
    }
    fclose(file);
    *image_out = image;
    *size_out = (uint64_t)size;
    return 0;
}

static int run_lifecycle(const uint8_t *image, uint64_t image_size,
                         host_memory_context_t *context,
                         const char *expected_name,
                         const char *expected_init_output,
                         const char *expected_exit_output,
                         int expect_nls) {
    linux_ko_kernel_memory_t memory = {
        .reserve = host_reserve,
        .protect = host_protect,
        .release = host_release,
        .context = context,
    };
    linux_ko_kernel_module_t module;
    memset(&module, 0, sizeof(module));
    host_output[0] = 0;
    host_output_length = 0;
    if (linux_ko_kernel_module_load(
            &module, image, image_size, expected_name, HOST_VERMAGIC,
            host_resolve, 0, &memory) != 0) {
        fputs("FAIL loader load\n", stderr);
        return 1;
    }
    if (module.state != LINUX_KO_KERNEL_MODULE_LOADED || !module.base ||
        !context->active || !module.code_pages || !module.rodata_pages ||
        !module.data_pages) {
        fputs("FAIL loader did not produce a loaded module\n", stderr);
        return 2;
    }
    if (!host_has_protect(context, 0, module.code_pages, 0, 1) ||
        !host_has_protect(context, module.code_pages, module.rodata_pages,
                          0, 0) ||
        !host_has_protect(context, (uint64_t)module.code_pages +
                                       module.rodata_pages,
                          module.data_pages, 1, 0)) {
        fputs("FAIL loader did not apply RX/R/RW protections\n", stderr);
        return 3;
    }
    if (host_output_length != 0) {
        fputs("FAIL module code ran before start\n", stderr);
        return 4;
    }
    if (host_nls_count != 0) {
        fputs("FAIL NLS registration existed before start\n", stderr);
        return 4;
    }
    if (linux_ko_kernel_module_start(&module) != 0 ||
        module.state != LINUX_KO_KERNEL_MODULE_ACTIVE ||
        strcmp(host_output, expected_init_output) != 0 ||
        ((host_nls_count != 0) != (expect_nls != 0))) {
        fputs("FAIL module init was not executed correctly\n", stderr);
        return 5;
    }
    if (linux_ko_kernel_module_unload(&module) == 0) {
        fputs("FAIL active module unload was accepted\n", stderr);
        return 6;
    }
    linux_ko_kernel_module_stop(&module);
    if (module.state != LINUX_KO_KERNEL_MODULE_STOPPED ||
        strcmp(host_output, expected_exit_output) != 0 ||
        host_nls_count != 0) {
        fputs("FAIL module exit was not executed correctly\n", stderr);
        return 7;
    }
    if (linux_ko_kernel_module_unload(&module) != 0 || context->active ||
        module.state != LINUX_KO_KERNEL_MODULE_EMPTY || module.base) {
        fputs("FAIL module unload did not release the mapping\n", stderr);
        return 8;
    }
    return 0;
}

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] :
        "build/linux-ko-kernel-stage1/linux_ko_kernel_probe.ko";
    const char *stock_path = argc > 2 ? argv[2] :
        "build/linux-ko-kernel-stage1-stock/nls_iso8859-1.ko";
    uint8_t *image = 0;
    uint8_t *stock_image = 0;
    uint64_t image_size = 0;
    uint64_t stock_size = 0;
    host_memory_context_t context;
    linux_ko_kernel_module_t module;
    linux_ko_kernel_memory_t memory = {
        .reserve = host_reserve,
        .protect = host_protect,
        .release = host_release,
        .context = &context,
    };
    memset(&context, 0, sizeof(context));
    host_nls_reset();
    if (host_read_image(path, &image, &image_size) != 0) {
        fprintf(stderr, "FAIL cannot read module image %s\n", path);
        return 1;
    }
    if (host_read_image(stock_path, &stock_image, &stock_size) != 0) {
        fprintf(stderr, "FAIL cannot read stock module image %s\n", stock_path);
        free(image);
        return 1;
    }
    if (run_lifecycle(image, image_size, &context, HOST_MODULE_NAME,
                      HOST_SYNTHETIC_INIT_OUTPUT,
                      HOST_SYNTHETIC_EXIT_OUTPUT, 0) != 0) {
        free(image);
        free(stock_image);
        return 1;
    }
    puts("PASS stage-1 loader relocated and ran real Linux .ko init/exit");
    puts("PASS stage-1 loader enforced code RX, rodata R, data RW and teardown");
    /* Reload after unload proves the single-slot mapping was released. */
    if (run_lifecycle(image, image_size, &context, HOST_MODULE_NAME,
                      HOST_SYNTHETIC_INIT_OUTPUT,
                      HOST_SYNTHETIC_EXIT_OUTPUT, 0) != 0) {
        free(image);
        free(stock_image);
        return 1;
    }
    puts("PASS stage-1 loader reload after teardown");
    memset(&module, 0, sizeof(module));
    if (linux_ko_kernel_module_load(
            &module, image, image_size, "wrong_module_name", HOST_VERMAGIC,
            host_resolve, 0, &memory) == 0) {
        fputs("FAIL wrong module name was accepted\n", stderr);
        free(image);
        free(stock_image);
        return 1;
    }
    puts("PASS stage-1 loader rejects a mismatched module name");
    /* The stock Ubuntu nls_iso8859-1.ko uses __fentry__ and the NLS
     * registration symbols; it prints no markers, so verify its registry
     * transition instead. */
    if (run_lifecycle(stock_image, stock_size, &context, HOST_STOCK_NLS_NAME,
                      "", "", 1) != 0) {
        free(image);
        free(stock_image);
        return 1;
    }
    puts("PASS stock nls_iso8859-1.ko relocated and ran init/exit in host harness");
    puts("PASS stock NLS registry registered on init, unregistered on exit, and mapping released");
    if (run_lifecycle(stock_image, stock_size, &context, HOST_STOCK_NLS_NAME,
                      "", "", 1) != 0) {
        free(image);
        free(stock_image);
        return 1;
    }
    puts("PASS stock nls_iso8859-1.ko reload after teardown");
    free(image);
    free(stock_image);
    return 0;
}
