#include "linux_ko_kernel_abi.h"
#include "linux_ko_kernel_loader.h"

#include "../kprintf.h"

#include <stdarg.h>
#include <stdint.h>

/* Minimal Linux-6.8-name kernel ABI shims for the stage-1 test module. The
 * CRCs are the pinned Ubuntu 6.8.0-31-generic Module.symvers values and are
 * checked against the module's __versions records by the loader. These are
 * OS adapters for the two imports used by this test, not a Linux kernel API
 * implementation. */

static int linux_ko_kernel_printk(const char *format, ...) {
    va_list arguments;
    const char *text = format;
    if (!text) return -1;
    /* Linux pr_info() prefixes KERN_INFO ("\0016"). The OS console has no
     * Linux log-level channel; strip the same two-byte prefix the Ring 3
     * compatibility printk shim strips. */
    if (text[0] == '\001' && text[1] &&
        ((text[1] >= '0' && text[1] <= '7') || text[1] == 'c'))
        text += 2;
    va_start(arguments, format);
    kvprintf(text, arguments);
    va_end(arguments);
    return 0;
}

__attribute__((naked, no_stack_protector))
static void linux_ko_kernel_return_thunk(void) {
    __asm__ volatile("ret");
}

/* NLS front-end conversion is not modeled. This is the same bounded opaque
 * registration registry as the Ring 3 runner: the module's nls_table pointer
 * is stored without dereferencing it so nls_iso8859-1's init/exit lifecycle
 * can run. It is not a charset conversion service. */
#define LINUX_KO_KERNEL_NLS_MAX 32U
static uint64_t linux_ko_kernel_nls_tables[LINUX_KO_KERNEL_NLS_MAX];

static int linux_ko_kernel_register_nls(void *table, void *owner) {
    uint64_t value = (uint64_t)(uintptr_t)table;
    uint32_t empty = LINUX_KO_KERNEL_NLS_MAX;
    (void)owner;
    if (!value) return -22; /* -EINVAL */
    for (uint32_t i = 0; i < LINUX_KO_KERNEL_NLS_MAX; ++i) {
        if (linux_ko_kernel_nls_tables[i] == value) return -17; /* -EEXIST */
        if (!linux_ko_kernel_nls_tables[i] && empty == LINUX_KO_KERNEL_NLS_MAX)
            empty = i;
    }
    if (empty == LINUX_KO_KERNEL_NLS_MAX) return -28; /* -ENOSPC */
    linux_ko_kernel_nls_tables[empty] = value;
    return 0;
}

static void linux_ko_kernel_unregister_nls(void *table) {
    uint64_t value = (uint64_t)(uintptr_t)table;
    for (uint32_t i = 0; i < LINUX_KO_KERNEL_NLS_MAX; ++i) {
        if (linux_ko_kernel_nls_tables[i] == value) {
            linux_ko_kernel_nls_tables[i] = 0;
            break;
        }
    }
}

void linux_ko_kernel_abi_reset(void) {
    for (uint32_t i = 0; i < LINUX_KO_KERNEL_NLS_MAX; ++i)
        linux_ko_kernel_nls_tables[i] = 0;
}

uint32_t linux_ko_kernel_abi_nls_count(void) {
    uint32_t count = 0;
    for (uint32_t i = 0; i < LINUX_KO_KERNEL_NLS_MAX; ++i)
        if (linux_ko_kernel_nls_tables[i]) ++count;
    return count;
}

typedef struct {
    const char *name;
    uint64_t address;
    uint32_t crc;
} linux_ko_kernel_abi_symbol_t;

static const linux_ko_kernel_abi_symbol_t linux_ko_kernel_abi_symbols[] = {
    {
        "__x86_return_thunk",
        (uint64_t)(uintptr_t)&linux_ko_kernel_return_thunk,
        UINT32_C(0x5b8239ca)
    },
    {
        "__fentry__",
        (uint64_t)(uintptr_t)&linux_ko_kernel_return_thunk,
        UINT32_C(0xbdfb6dbb)
    },
    {
        "__register_nls",
        (uint64_t)(uintptr_t)&linux_ko_kernel_register_nls,
        UINT32_C(0x8ca5626b)
    },
    {
        "unregister_nls",
        (uint64_t)(uintptr_t)&linux_ko_kernel_unregister_nls,
        UINT32_C(0x4913f103)
    },
    {
        "_printk",
        (uint64_t)(uintptr_t)&linux_ko_kernel_printk,
        UINT32_C(0x122c3a7e)
    },
    {
        "module_layout",
        0U,
        UINT32_C(0xba863f72)
    },
};

static int linux_ko_kernel_name_equal(const char *name, uint32_t length,
                                      const char *literal) {
    for (uint32_t i = 0; i < length; ++i)
        if ((uint8_t)name[i] != (uint8_t)literal[i] || !literal[i]) return 0;
    return length && literal[length] == 0;
}

int linux_ko_kernel_abi_resolve(
        void *context, const char *name, uint32_t name_length,
        uint64_t *address_out, uint32_t *crc_out) {
    (void)context;
    if (!name || !name_length || !address_out || !crc_out) return -1;
    for (uint32_t i = 0;
         i < sizeof(linux_ko_kernel_abi_symbols) /
                 sizeof(linux_ko_kernel_abi_symbols[0]); ++i) {
        const linux_ko_kernel_abi_symbol_t *symbol =
            &linux_ko_kernel_abi_symbols[i];
        if (!linux_ko_kernel_name_equal(name, name_length, symbol->name))
            continue;
        *address_out = symbol->address;
        *crc_out = symbol->crc;
        return 0;
    }
    return -1;
}
