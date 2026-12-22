#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver_compat_elf64_loader.h"

enum {
    FILE_SIZE = 1400,
    SECTION_OFFSET = 128,
    SECTION_COUNT = 7,
    TEXT_OFFSET = 640,
    RELA_OFFSET = 656,
    SYMTAB_OFFSET = 688,
    STRTAB_OFFSET = 760,
    MODINFO_OFFSET = 800,
    SHSTRTAB_OFFSET = 832,
};

static uint8_t image[FILE_SIZE];

#ifndef TEST_REAL_DBT
/* The non-instance loader exercised below does not call these DBT lifecycle
 * entry points. They satisfy linkers that retain the adjacent wrapper code. */
int driver_compat_x64_init_protected(
    driver_compat_x64_instance_t *instance, const uint8_t *code,
    uint32_t code_size, const uint8_t *data, uint32_t data_size,
    uint32_t readonly_data_size, const uint32_t *hostcall_ids,
    uint32_t hostcall_count) {
    (void)instance;
    (void)code;
    (void)code_size;
    (void)data;
    (void)data_size;
    (void)readonly_data_size;
    (void)hostcall_ids;
    (void)hostcall_count;
    return -1;
}

int driver_compat_x64_init_protected_with_hostcall_start(
    driver_compat_x64_instance_t *instance, const uint8_t *code,
    uint32_t code_size, const uint8_t *data, uint32_t data_size,
    uint32_t readonly_data_size, const uint32_t *hostcall_ids,
    uint32_t hostcall_count, uint32_t hostcall_thunk_start) {
    (void)instance;
    (void)code;
    (void)code_size;
    (void)data;
    (void)data_size;
    (void)readonly_data_size;
    (void)hostcall_ids;
    (void)hostcall_count;
    (void)hostcall_thunk_start;
    return -1;
}

int driver_compat_x64_set_segment_bases(
    driver_compat_x64_instance_t *instance, uint64_t fs_base,
    uint64_t gs_base, uint64_t kernel_gs_base) {
    (void)instance;
    (void)fs_base;
    (void)gs_base;
    (void)kernel_gs_base;
    return -1;
}

void driver_compat_x64_destroy(driver_compat_x64_instance_t *instance) {
    (void)instance;
}
#endif

static void put16(uint8_t *p, uint16_t value) {
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8U);
}

static void put32(uint8_t *p, uint32_t value) {
    for (uint32_t i = 0; i < 4U; ++i) p[i] = (uint8_t)(value >> (i * 8U));
}

static void put64(uint8_t *p, uint64_t value) {
    for (uint32_t i = 0; i < 8U; ++i) p[i] = (uint8_t)(value >> (i * 8U));
}

static void section(uint32_t index, uint32_t name, uint32_t type,
                    uint64_t flags, uint64_t offset, uint64_t size,
                    uint32_t link, uint32_t info, uint64_t alignment,
                    uint64_t entry_size) {
    uint8_t *p = &image[SECTION_OFFSET + (uint64_t)index * 64U];
    put32(p, name);
    put32(p + 4U, type);
    put64(p + 8U, flags);
    put64(p + 24U, offset);
    put64(p + 32U, size);
    put32(p + 40U, link);
    put32(p + 44U, info);
    put64(p + 48U, alignment);
    put64(p + 56U, entry_size);
}

static void make_image_named(const char *symbol_name,
                             uint8_t symbol_binding, uint8_t symbol_type,
                             uint32_t relocation_type,
                             uint64_t relocation_addend,
                             int relocation_present) {
    static const char modinfo[] = "license=GPL\0vermagic=test\0";
    static const char section_names[] =
        "\0.text\0.rela.text\0.symtab\0.strtab\0.modinfo\0.shstrtab\0";
    const uint32_t symbol_name_length = (uint32_t)strlen(symbol_name);
    const uint32_t init_name_offset = 1U + symbol_name_length + 1U;
    if (init_name_offset + sizeof("init_module") >
        MODINFO_OFFSET - STRTAB_OFFSET)
        return;
    memset(image, 0, sizeof(image));
    image[0] = 0x7fU;
    image[1] = 'E';
    image[2] = 'L';
    image[3] = 'F';
    image[4] = 2U;
    image[5] = 1U;
    image[6] = 1U;
    image[7] = 0U;
    put16(image + 16U, 1U);       /* ET_REL */
    put16(image + 18U, 62U);      /* EM_X86_64 */
    put32(image + 20U, 1U);
    put64(image + 40U, SECTION_OFFSET);
    put16(image + 52U, 64U);
    put16(image + 58U, 64U);
    put16(image + 60U, SECTION_COUNT);
    put16(image + 62U, 6U);

    uint64_t relocation_offset = 0U;
    if (relocation_type == 9U || relocation_type == 41U ||
        relocation_type == 42U) {
        memcpy(&image[TEXT_OFFSET],
               "\x48\x8b\x05\x00\x00\x00\x00\xc3", 8U);
        relocation_offset = 3U;
    } else {
        memcpy(&image[TEXT_OFFSET], "\x48\x31\xc0\xc3\x90\x90\x90\x90", 8U);
    }
    put64(&image[RELA_OFFSET], relocation_offset);
    put64(&image[RELA_OFFSET + 8U],
          (UINT64_C(1) << 32U) | relocation_type);
    put64(&image[RELA_OFFSET + 16U], relocation_addend);
    /* Symbol 1: the named imported symbol. */
    put32(&image[SYMTAB_OFFSET + 24U], 1U);
    image[SYMTAB_OFFSET + 24U + 4U] =
        (uint8_t)((symbol_binding << 4U) | symbol_type);
    put16(&image[SYMTAB_OFFSET + 24U + 6U], 0U);
    /* Symbol 2: init_module in .text. */
    put32(&image[SYMTAB_OFFSET + 48U], init_name_offset);
    image[SYMTAB_OFFSET + 48U + 4U] = 0x12U;
    put16(&image[SYMTAB_OFFSET + 48U + 6U], 1U);
    put64(&image[SYMTAB_OFFSET + 48U + 16U], 1U);
    image[STRTAB_OFFSET] = 0U;
    memcpy(&image[STRTAB_OFFSET + 1U], symbol_name,
           symbol_name_length + 1U);
    memcpy(&image[STRTAB_OFFSET + init_name_offset], "init_module",
           sizeof("init_module"));
    memcpy(&image[MODINFO_OFFSET], modinfo, sizeof(modinfo));
    memcpy(&image[SHSTRTAB_OFFSET], section_names, sizeof(section_names));

    section(0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U);
    section(1U, 1U, 1U, 6U, TEXT_OFFSET, 8U, 0U, 0U, 16U, 0U);
    section(2U, 7U, 4U, 0U, RELA_OFFSET,
            relocation_present ? 24U : 0U, 3U, 1U, 8U, 24U);
    section(3U, 18U, 2U, 0U, SYMTAB_OFFSET, 72U, 4U, 0U, 8U, 24U);
    section(4U, 26U, 3U, 0U, STRTAB_OFFSET,
            init_name_offset + sizeof("init_module"), 0U, 0U, 1U, 0U);
    section(5U, 34U, 1U, 0U, MODINFO_OFFSET, sizeof(modinfo), 0U, 0U, 1U, 0U);
    section(6U, 43U, 3U, 0U, SHSTRTAB_OFFSET, sizeof(section_names),
            0U, 0U, 1U, 0U);
}

static void make_image(uint8_t symbol_binding, uint8_t symbol_type,
                       uint32_t relocation_type, uint64_t relocation_addend,
                       int relocation_present) {
    make_image_named("optional_hook", symbol_binding, symbol_type,
                     relocation_type, relocation_addend, relocation_present);
}

typedef struct {
    int import_result;
    int kernel_data_result;
    uint32_t data_slot;
    uint64_t data_value;
} resolver_state_t;

static int resolve_test_import(
    void *context, const char *name, uint32_t length,
    const driver_compat_elf64_module_metadata_t *meta, uint32_t *shim_id) {
    const resolver_state_t *state = context;
    (void)name;
    (void)length;
    (void)meta;
    if (state->import_result == 0) *shim_id = 7U;
    return state->import_result;
}

static int resolve_test_kernel_data(
    void *context, const char *name, uint32_t length,
    const driver_compat_elf64_module_metadata_t *meta,
    uint32_t *slot_out, uint64_t *value_out) {
    const resolver_state_t *state = context;
    (void)name;
    (void)length;
    (void)meta;
    if (state->kernel_data_result == 0) {
        *slot_out = state->data_slot;
        *value_out = state->data_value;
    }
    return state->kernel_data_result;
}

static int resolve_test_percpu(
    void *context, const char *name, uint32_t length,
    const driver_compat_elf64_module_metadata_t *meta, uint32_t *offset) {
    const resolver_state_t *state = context;
    (void)name;
    (void)length;
    (void)meta;
    *offset = (uint32_t)state->data_value;
    return 0;
}

static int test_percpu_pc32(void) {
    static const struct {
        const char *name;
        uint8_t opcode[3];
        uint32_t addend;
        uint32_t field;
    } cases[] = {
        {"pcpu_hot", {0x65U, 0xffU, 0x05U}, 4U, 8U},
        {"pcpu_hot", {0x65U, 0xffU, 0x0dU}, 4U, 8U},
        {"pcpu_hot", {0x65U, 0x8bU, 0x1dU}, 8U, 12U},
        {"softnet_data", {0x65U, 0x8aU, 0x05U}, 0x76U, 0x7aU},
    };
    uint8_t code[256] = {0}, data[512];
    driver_compat_elf64_image_info_t info;
    resolver_state_t state = {
        .import_result = -1, .kernel_data_result = -1, .data_value = 16U,
    };
    for (uint32_t i = 0U; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        make_image_named(cases[i].name, 1U, 0U, 2U, cases[i].addend, 1);
        memcpy(&image[TEXT_OFFSET], cases[i].opcode, 3U);
        memset(&image[TEXT_OFFSET + 3U], 0, 4U);
        image[TEXT_OFFSET + 7U] = 0xc3U;
        put64(&image[RELA_OFFSET], 3U);
        int result = driver_compat_elf64_load_linux_x86_64_filtered(
            image, sizeof(image), "test", resolve_test_import,
            resolve_test_percpu, resolve_test_kernel_data, 256U, 0, 0, 0,
            &state, code, sizeof(code), data, sizeof(data), &info);
        uint32_t displacement = (uint32_t)code[3] |
            ((uint32_t)code[4] << 8U) | ((uint32_t)code[5] << 16U) |
            ((uint32_t)code[6] << 24U);
        if (result != 0 ||
            (uint32_t)(7U + displacement) != 16U + cases[i].field) {
            fprintf(stderr, "per-CPU PC32 case %u failed %d\n", i, result);
            return 1;
        }
        /* Reject a mismatched addend, an out-of-image field, and an
         * instruction that does not address GS-relative memory. */
        put64(&image[RELA_OFFSET + 16U], cases[i].addend + 1U);
        if (driver_compat_elf64_load_linux_x86_64_filtered(
                image, sizeof(image), "test", resolve_test_import,
                resolve_test_percpu, resolve_test_kernel_data, 256U,
                0, 0, 0, &state, code, sizeof(code), data, sizeof(data),
                &info) == 0)
            return 1;
        put64(&image[RELA_OFFSET + 16U], cases[i].addend);
        if (driver_compat_elf64_load_linux_x86_64_filtered(
                image, sizeof(image), "test", resolve_test_import,
                resolve_test_percpu, resolve_test_kernel_data,
                16U + cases[i].field, 0, 0, 0, &state, code, sizeof(code),
                data, sizeof(data), &info) == 0)
            return 1;
        image[TEXT_OFFSET] = 0x90U;
        if (driver_compat_elf64_load_linux_x86_64_filtered(
                image, sizeof(image), "test", resolve_test_import,
                resolve_test_percpu, resolve_test_kernel_data, 256U, 0, 0, 0,
                &state, code, sizeof(code), data, sizeof(data), &info) == 0)
            return 1;
    }
    return 0;
}

#ifdef TEST_REAL_DBT
static int test_hostcall_dependencies(void) {
    static const driver_compat_elf64_hostcall_dependency_t dependencies[] = {
        {7U, 8U}, {7U, 8U}, {99U, 9U},
    };
    static const driver_compat_elf64_hostcall_dependency_t invalid[] = {
        {7U, 7U}, {DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID, 8U},
        {7U, DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID},
    };
    uint8_t code[256], data[512];
    driver_compat_elf64_image_info_t info;
    driver_compat_x64_instance_t *guest = calloc(1U, sizeof(*guest));
    resolver_state_t state = {.import_result = 0, .kernel_data_result = -1};
    if (!guest) return 1;
    make_image(1U, 2U, 9U, UINT64_C(0xfffffffffffffffc), 1);
    for (uint32_t count = 0U; count <= 3U; ++count) {
        int result = driver_compat_elf64_load_linux_x86_64_instance_with_helpers(
            guest, image, sizeof(image), "test", resolve_test_import,
            0, 0, 0U, 0, 0, 0, &state, code, sizeof(code), data,
            sizeof(data), &info, dependencies, count);
        if (result != 0 || info.hostcall_count != (count ? 2U : 1U) ||
            info.hostcall_ids[0] != 7U ||
            (count && info.hostcall_ids[1] != 8U)) {
            fprintf(stderr, "hostcall dependency count %u failed\n", count);
            goto failed;
        }
        driver_compat_x64_destroy(guest);
    }
    if (driver_compat_elf64_load_linux_x86_64_instance_with_helpers(
            guest, image, sizeof(image), "test", resolve_test_import,
            0, 0, 0U, 0, 0, 0, &state, code, sizeof(code), data,
            sizeof(data), &info, &dependencies[2], 1U) != 0 ||
        info.hostcall_count != 1U || info.hostcall_ids[0] != 7U)
        goto failed;
    driver_compat_x64_destroy(guest);
    for (uint32_t i = 0U; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        if (driver_compat_elf64_load_linux_x86_64_instance_with_helpers(
                guest, image, sizeof(image), "test", resolve_test_import,
                0, 0, 0U, 0, 0, 0, &state, code, sizeof(code), data,
                sizeof(data), &info, &invalid[i], 1U) == 0)
            goto failed;
    }
    if (driver_compat_elf64_load_linux_x86_64_instance_with_helpers(
            guest, image, sizeof(image), "test", resolve_test_import,
            0, 0, 0U, 0, 0, 0, &state, code, sizeof(code), data,
            sizeof(data), &info, 0, 1U) == 0 ||
        driver_compat_elf64_load_linux_x86_64_instance_with_helpers(
            guest, image, sizeof(image), "test", resolve_test_import,
            0, 0, 0U, 0, 0, 0, &state, code, sizeof(code), data,
            sizeof(data), &info, dependencies, DRIVER_COMPAT_ELF64_IMPORT_MAX + 1U) == 0)
        goto failed;
    free(guest);
    return 0;
failed:
    fprintf(stderr, "hostcall dependency validation failed\n");
    driver_compat_x64_destroy(guest);
    free(guest);
    return 1;
}

static int test_percpu_execution(void) {
    static const struct {
        const char *name;
        uint8_t opcode[3];
        uint32_t addend, field, expected;
        uint32_t read_register;
    } cases[] = {
        {"pcpu_hot", {0x65U, 0xffU, 0x05U}, 4U, 8U, 42U, 0U},
        {"pcpu_hot", {0x65U, 0xffU, 0x0dU}, 4U, 8U, 40U, 0U},
        {"pcpu_hot", {0x65U, 0x8bU, 0x1dU}, 8U, 12U, 41U, 1U},
        {"softnet_data", {0x65U, 0x8aU, 0x05U}, 0x76U, 0x7aU, 41U, 2U},
    };
    uint8_t code[256], data[512];
    driver_compat_elf64_image_info_t info;
    driver_compat_x64_instance_t *guest = calloc(1U, sizeof(*guest));
    resolver_state_t state = {
        .import_result = -1, .kernel_data_result = -1, .data_value = 16U,
    };
    if (!guest) return 1;
    for (uint32_t i = 0U; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        uint32_t value = 41U;
        make_image_named(cases[i].name, 1U, 0U, 2U, cases[i].addend, 1);
        memcpy(&image[TEXT_OFFSET], cases[i].opcode, 3U);
        memset(&image[TEXT_OFFSET + 3U], 0, 4U);
        image[TEXT_OFFSET + 7U] = 0xc3U;
        put64(&image[RELA_OFFSET], 3U);
        put64(&image[SYMTAB_OFFSET + 48U + 16U], 0U);
        if (driver_compat_elf64_load_linux_x86_64_instance(
                guest, image, sizeof(image), "test", resolve_test_import,
                resolve_test_percpu, resolve_test_kernel_data, 256U, 0,
                &state, code, sizeof(code), data, sizeof(data), &info) != 0)
            goto failed;
        uint64_t address = guest->gs_base + 16U + cases[i].field;
        if (driver_compat_x64_guest_copy_to(guest, address, &value,
                                           sizeof(value)) != 0 ||
            driver_compat_x64_start(guest, info.init_offset, 64U) != 0)
            goto failed;
        driver_compat_x64_step_t step;
        do {
            step = driver_compat_x64_step(guest);
        } while (step == DRIVER_COMPAT_X64_STEP_BLOCK);
        if (step != DRIVER_COMPAT_X64_STEP_HALTED ||
            driver_compat_x64_guest_copy_from(guest, address, &value,
                                              sizeof(value)) != 0)
            goto failed;
        if (cases[i].read_register == 1U) value = (uint32_t)guest->gpr[3];
        if (cases[i].read_register == 2U) value = (uint8_t)guest->gpr[0];
        if (value != cases[i].expected) goto failed;
        driver_compat_x64_destroy(guest);
    }
    free(guest);
    return 0;
failed:
    fprintf(stderr, "per-CPU DBT execution failed, fault=%u\n", guest->fault);
    driver_compat_x64_destroy(guest);
    free(guest);
    return 1;
}
#endif

static int load_image(uint8_t symbol_binding, uint8_t symbol_type,
                      uint32_t relocation_type, uint64_t relocation_addend,
                      int relocation_present, resolver_state_t state,
                      uint8_t *code, uint8_t *data,
                      driver_compat_elf64_image_info_t *info) {
    make_image(symbol_binding, symbol_type, relocation_type,
               relocation_addend, relocation_present);
    return driver_compat_elf64_load_linux_x86_64_filtered(
        image, sizeof(image), "test", resolve_test_import, 0,
        resolve_test_kernel_data, 0U, 0, 0, 0, &state, code, 256U,
        data, 256U, info);
}

static int load_indirect_thunk_image(const char *symbol_name, uint8_t *code,
                                     uint8_t *data,
                                     driver_compat_elf64_image_info_t *info) {
    resolver_state_t state = {
        .import_result = DRIVER_COMPAT_ELF64_RESOLVE_ABSENT,
        .kernel_data_result = DRIVER_COMPAT_ELF64_RESOLVE_ABSENT,
    };
    make_image_named(symbol_name, 1U, 2U, 2U, 0U, 1);
    return driver_compat_elf64_load_linux_x86_64_filtered(
        image, sizeof(image), "test", resolve_test_import, 0,
        resolve_test_kernel_data, 0U, 0, 0, 0, &state, code, 256U,
        data, 256U, info);
}

static void make_param_metadata_image(const char *ops_name,
                                      uint64_t rodata_flags,
                                      uint32_t relocation_type,
                                      uint64_t relocation_addend) {
    char strings[64] = {0};
    static const char modinfo[] = "license=GPL\0vermagic=test\0";
    static const char section_names[] =
        "\0.text\0.rodata\0.rela.rodata\0.symtab\0.strtab\0.modinfo\0.shstrtab\0";
    uint32_t ops_name_offset = 1U;
    uint32_t init_name_offset = 1U + (uint32_t)strlen(ops_name) + 1U;
    memset(image, 0, sizeof(image));
    image[0] = 0x7fU;
    image[1] = 'E';
    image[2] = 'L';
    image[3] = 'F';
    image[4] = 2U;
    image[5] = 1U;
    image[6] = 1U;
    put16(image + 16U, 1U);
    put16(image + 18U, 62U);
    put32(image + 20U, 1U);
    put64(image + 40U, SECTION_OFFSET);
    put16(image + 52U, 64U);
    put16(image + 58U, 64U);
    put16(image + 60U, 8U);
    put16(image + 62U, 7U);
    memcpy(&image[TEXT_OFFSET], "\x48\x31\xc0\xc3\x90\x90\x90\x90", 8U);
    put64(&image[RELA_OFFSET], 0U);
    put64(&image[RELA_OFFSET + 8U], (UINT64_C(1) << 32U) | relocation_type);
    put64(&image[RELA_OFFSET + 16U], relocation_addend);
    put32(&image[SYMTAB_OFFSET + 24U], ops_name_offset);
    image[SYMTAB_OFFSET + 24U + 4U] = 0x10U; /* GLOBAL NOTYPE */
    put16(&image[SYMTAB_OFFSET + 24U + 6U], 0U);
    put32(&image[SYMTAB_OFFSET + 48U], init_name_offset);
    image[SYMTAB_OFFSET + 48U + 4U] = 0x12U;
    put16(&image[SYMTAB_OFFSET + 48U + 6U], 1U);
    put64(&image[SYMTAB_OFFSET + 48U + 16U], 1U);
    memcpy(&strings[ops_name_offset], ops_name, strlen(ops_name));
    memcpy(&strings[init_name_offset], "init_module",
           sizeof("init_module"));
    memcpy(&image[STRTAB_OFFSET], strings,
           (size_t)init_name_offset + sizeof("init_module"));
    memcpy(&image[MODINFO_OFFSET], modinfo, sizeof(modinfo));
    memcpy(&image[SHSTRTAB_OFFSET], section_names, sizeof(section_names));
    section(0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U);
    section(1U, 1U, 1U, 6U, TEXT_OFFSET, 8U, 0U, 0U, 16U, 0U);
    section(2U, 7U, 1U, rodata_flags, TEXT_OFFSET + 8U, 8U,
            0U, 0U, 8U, 0U);
    section(3U, 15U, 4U, 0U, RELA_OFFSET, 24U, 4U, 2U, 8U, 24U);
    section(4U, 28U, 2U, 0U, SYMTAB_OFFSET, 72U, 5U, 0U, 8U, 24U);
    section(5U, 36U, 3U, 0U, STRTAB_OFFSET,
            (uint64_t)init_name_offset + sizeof("init_module"),
            0U, 0U, 1U, 0U);
    section(6U, 44U, 1U, 0U, MODINFO_OFFSET, sizeof(modinfo),
            0U, 0U, 1U, 0U);
    section(7U, 53U, 3U, 0U, SHSTRTAB_OFFSET, sizeof(section_names),
            0U, 0U, 1U, 0U);
}

static int load_param_metadata(const char *ops_name, uint64_t rodata_flags,
                               uint32_t relocation_type,
                               uint64_t relocation_addend,
                               uint32_t slot, uint8_t *code, uint8_t *data,
                               driver_compat_elf64_image_info_t *info) {
    resolver_state_t state = {
        .import_result = -1,
        .kernel_data_result = 0,
        .data_slot = slot,
        .data_value = 0U,
    };
    make_param_metadata_image(ops_name, rodata_flags, relocation_type,
                              relocation_addend);
    return driver_compat_elf64_load_linux_x86_64_filtered(
        image, sizeof(image), "test", resolve_test_import, 0,
        resolve_test_kernel_data, 0U, 0, 0, 0, &state, code, 256U,
        data, 256U, info);
}

static int load_static_key_metadata(const char *key_name, uint32_t data_slot,
                                     const char *target_name,
                                     uint64_t target_flags,
                                     uint32_t relocation_type,
                                     uint64_t relocation_addend,
                                     uint8_t *code, uint8_t *data,
                                     driver_compat_elf64_image_info_t *info) {
    char strings[64] = {0};
    static const char modinfo[] = "license=GPL\0vermagic=test\0";
    static const char section_names[] =
        "\0.text\0__jump_table\0.jump_table\0.rela__jump_table\0"
        ".symtab\0.strtab\0.modinfo\0.shstrtab\0";
    uint32_t key_offset = 1U;
    uint32_t init_offset = key_offset + (uint32_t)strlen(key_name) + 1U;
    const uint32_t modinfo_offset = 864U;
    const uint32_t shstrtab_offset = 900U;
    resolver_state_t state = {
        .import_result = -1,
        .kernel_data_result = 0,
        .data_slot = data_slot,
        .data_value = 0U,
    };
    memset(image, 0, sizeof(image));
    image[0] = 0x7fU;
    image[1] = 'E'; image[2] = 'L'; image[3] = 'F';
    image[4] = 2U; image[5] = 1U; image[6] = 1U;
    put16(image + 16U, 1U); put16(image + 18U, 62U);
    put32(image + 20U, 1U); put64(image + 40U, SECTION_OFFSET);
    put16(image + 52U, 64U); put16(image + 58U, 64U);
    put16(image + 60U, 8U); put16(image + 62U, 7U);
    memcpy(&image[TEXT_OFFSET], "\x48\x31\xc0\xc3\x90\x90\x90\x90", 8U);
    put64(&image[RELA_OFFSET], 0U);
    put64(&image[RELA_OFFSET + 8U], (UINT64_C(1) << 32U) | relocation_type);
    put64(&image[RELA_OFFSET + 16U], relocation_addend);
    put32(&image[SYMTAB_OFFSET + 24U], key_offset);
    image[SYMTAB_OFFSET + 24U + 4U] = 0x10U;
    put16(&image[SYMTAB_OFFSET + 24U + 6U], 0U);
    put32(&image[SYMTAB_OFFSET + 48U], init_offset);
    image[SYMTAB_OFFSET + 48U + 4U] = 0x12U;
    put16(&image[SYMTAB_OFFSET + 48U + 6U], 1U);
    put64(&image[SYMTAB_OFFSET + 48U + 16U], 1U);
    memcpy(&strings[key_offset], key_name, strlen(key_name) + 1U);
    memcpy(&strings[init_offset], "init_module", sizeof("init_module"));
    memcpy(&image[STRTAB_OFFSET], strings,
           (size_t)init_offset + sizeof("init_module"));
    memcpy(&image[modinfo_offset], modinfo, sizeof(modinfo));
    memcpy(&image[shstrtab_offset], section_names, sizeof(section_names));
    section(0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U);
    section(1U, 1U, 1U, 6U, TEXT_OFFSET, 8U, 0U, 0U, 16U, 0U);
    section(2U, strcmp(target_name, "__jump_table") == 0 ? 7U : 20U,
            1U, target_flags, TEXT_OFFSET + 8U, 8U, 0U, 0U, 8U, 0U);
    section(3U, 32U, 4U, 0U, RELA_OFFSET, 24U, 4U, 2U, 8U, 24U);
    section(4U, 50U, 2U, 0U, SYMTAB_OFFSET, 72U, 5U, 0U, 8U, 24U);
    section(5U, 58U, 3U, 0U, STRTAB_OFFSET,
            (uint64_t)init_offset + sizeof("init_module"), 0U, 0U, 1U, 0U);
    section(6U, 66U, 1U, 0U, modinfo_offset, sizeof(modinfo),
            0U, 0U, 1U, 0U);
    section(7U, 75U, 3U, 0U, shstrtab_offset, sizeof(section_names),
            0U, 0U, 1U, 0U);
    return driver_compat_elf64_load_linux_x86_64_filtered(
        image, sizeof(image), "test", resolve_test_import, 0,
        resolve_test_kernel_data, 0U, 0, 0, 0, &state, code, 256U,
        data, 256U, info);
}

static int test_virtual_cpu_data(void) {
    static uint8_t code[256];
    static uint8_t data[2048];
    driver_compat_elf64_image_info_t info;
    const struct {
        const char *name;
        uint32_t slot;
        uint32_t size;
    } cases[] = {
        {"__cpu_online_mask", DRIVER_COMPAT_ELF64_KERNEL_DATA_CPU_ONLINE_MASK,
         DRIVER_COMPAT_ELF64_CPU_MASK_BYTES},
        {"nr_cpu_ids", DRIVER_COMPAT_ELF64_KERNEL_DATA_NR_CPU_IDS, 4U},
    };
    for (uint32_t i = 0U; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        resolver_state_t state = {
            .import_result = -1, .kernel_data_result = 0,
            .data_slot = cases[i].slot, .data_value = 1U,
        };
        make_image_named(cases[i].name, 1U, 0U, 1U, 0U, 1);
        memset(data, 0xa5, sizeof(data));
        int loaded = driver_compat_elf64_load_linux_x86_64_filtered(
                image, sizeof(image), "test", resolve_test_import, 0,
                resolve_test_kernel_data, 0U, 0, 0, 0, &state, code,
                sizeof(code), data, sizeof(data), &info);
        if (loaded != 0) {
            fprintf(stderr, "%s load failed %d\n", cases[i].name, loaded);
            return 1;
        }
        uint32_t offset = info.kernel_data_slot_offsets[cases[i].slot];
        if (offset == UINT32_MAX || offset > info.readonly_data_size ||
            cases[i].size > info.readonly_data_size - offset ||
            data[offset] != 1U) {
            fprintf(stderr, "%s offset=%u ro=%u first=%u size=%u\n", cases[i].name,
                    offset, info.readonly_data_size,
                    offset < sizeof(data) ? data[offset] : 0U, cases[i].size);
            return 1;
        }
        for (uint32_t byte = 1U; byte < cases[i].size; ++byte)
            if (data[offset + byte] != 0U) return 1;
        uint64_t address = 0U;
        for (uint32_t byte = 0U; byte < 8U; ++byte)
            address |= (uint64_t)code[byte] << (byte * 8U);
        if (address != (uint64_t)info.code_size + offset) {
            fprintf(stderr, "%s address=%llu expected=%llu\n", cases[i].name,
                    (unsigned long long)address,
                    (unsigned long long)((uint64_t)info.code_size + offset));
            return 1;
        }
        if (cases[i].size > 256U &&
            driver_compat_elf64_load_linux_x86_64_filtered(
                image, sizeof(image), "test", resolve_test_import, 0,
                resolve_test_kernel_data, 0U, 0, 0, 0, &state, code,
                sizeof(code), data, 256U, &info) == 0)
            return 1;
    }
    return 0;
}

int main(void) {
    uint8_t code[256];
    uint8_t data[256];
    driver_compat_elf64_image_info_t info;
    resolver_state_t absent = {
        .import_result = DRIVER_COMPAT_ELF64_RESOLVE_ABSENT,
        .kernel_data_result = DRIVER_COMPAT_ELF64_RESOLVE_ABSENT,
    };
    resolver_state_t denied = {.import_result = -1, .kernel_data_result = -1};
    resolver_state_t resolved = {.import_result = 0, .kernel_data_result = -1};

#ifdef TEST_REAL_DBT
    if (test_hostcall_dependencies() != 0) return 1;
    puts("PASS conditional hostcall helpers and dependency validation");
    if (test_percpu_execution() != 0) return 1;
    puts("PASS GS-relative per-CPU instructions execute in DBT");
#endif
    if (test_percpu_pc32() != 0) {
        fputs("per-CPU PC32 relocation validation failed\n", stderr);
        return 1;
    }
    puts("PASS bounded GS-relative per-CPU PC32 relocations");

    if (test_virtual_cpu_data() != 0) {
        fputs("virtual CPU data slot validation failed\n", stderr);
        return 1;
    }
    puts("PASS virtual CPU mask and count read-only data slots");

    /* Existing no-relocation module case still exercises every slot sentinel. */
    memset(code, 0xa5, sizeof(code));
    int result = load_image(2U, 0U, 1U, 0U, 0, absent,
                            code, data, &info);
    if (result != 0 || info.hostcall_count != 0U ||
        info.init_offset == DRIVER_COMPAT_ELF64_ENTRY_ABSENT) {
        fprintf(stderr, "module without kernel-data relocations failed: %d\n",
                result);
        return 1;
    }

    /* Every x86-64 retpoline indirect-call thunk is a compiler ABI intrinsic.
     * Each import resolves to its corresponding guest jmp *reg stub and does
     * not allocate a hostcall thunk. */
    {
        static const struct {
            const char *name;
            uint32_t register_index;
        } thunk_cases[] = {
            {"__x86_indirect_thunk_rax", 0U},
            {"__x86_indirect_thunk_rcx", 1U},
            {"__x86_indirect_thunk_rdx", 2U},
            {"__x86_indirect_thunk_rbx", 3U},
            {"__x86_indirect_thunk_rsp", 4U},
            {"__x86_indirect_thunk_rbp", 5U},
            {"__x86_indirect_thunk_rsi", 6U},
            {"__x86_indirect_thunk_rdi", 7U},
            {"__x86_indirect_thunk_r8", 8U},
            {"__x86_indirect_thunk_r9", 9U},
            {"__x86_indirect_thunk_r10", 10U},
            {"__x86_indirect_thunk_r11", 11U},
            {"__x86_indirect_thunk_r12", 12U},
            {"__x86_indirect_thunk_r13", 13U},
            {"__x86_indirect_thunk_r14", 14U},
            {"__x86_indirect_thunk_r15", 15U},
        };
        for (uint32_t i = 0U;
             i < sizeof(thunk_cases) / sizeof(thunk_cases[0]); ++i) {
            uint32_t register_index = thunk_cases[i].register_index;
            uint32_t stub_offset = register_index < 8U
                ? register_index * 2U
                : 16U + (register_index - 8U) * 3U;
            uint32_t relocation_value;
            uint32_t expected_stub;
            memset(code, 0xa5, sizeof(code));
            memset(data, 0xa5, sizeof(data));
            result = load_indirect_thunk_image(thunk_cases[i].name,
                                               code, data, &info);
            relocation_value = (uint32_t)code[0] |
                ((uint32_t)code[1] << 8U) |
                ((uint32_t)code[2] << 16U) |
                ((uint32_t)code[3] << 24U);
            expected_stub = info.hostcall_thunk_start + stub_offset;
            if (result != 0 || info.hostcall_count != 0U ||
                expected_stub + 3U > info.code_size ||
                relocation_value != expected_stub) {
                fprintf(stderr,
                        "thunk %s failed: result=%d hostcalls=%u start=%u "
                        "size=%u target=%u expected=%u\n",
                        thunk_cases[i].name, result, info.hostcall_count,
                        info.hostcall_thunk_start, info.code_size,
                        relocation_value, expected_stub);
                return 1;
            }
            if (register_index < 8U) {
                if (code[expected_stub] != 0xFFU ||
                    code[expected_stub + 1U] !=
                        (uint8_t)(0xE0U + register_index)) {
                    fprintf(stderr, "bad low-register thunk stub for %s\n",
                            thunk_cases[i].name);
                    return 1;
                }
            } else {
                if (code[expected_stub] != 0x41U ||
                    code[expected_stub + 1U] != 0xFFU ||
                    code[expected_stub + 2U] !=
                        (uint8_t)(0xE0U + (register_index - 8U))) {
                    fprintf(stderr, "bad high-register thunk stub for %s\n",
                            thunk_cases[i].name);
                    return 1;
                }
            }
        }
        if (load_indirect_thunk_image("__x86_indirect_thunk_foo",
                                      code, data, &info) == 0 ||
            load_indirect_thunk_image("__x86_indirect_thunk_r16",
                                      code, data, &info) == 0) {
            fputs("invalid retpoline thunk name was accepted\n", stderr);
            return 1;
        }
    }
    puts("PASS complete x86-64 retpoline indirect-thunk mapping");

    /* e1000 module_param ops are relocation-only metadata for this runner:
     * the runner accepts no module arguments and never invokes these null
     * callbacks. The loader must reserve independent immutable 32-byte
     * objects and permit only absolute, zero-addend references from rodata. */
    const struct {
        const char *name;
        uint32_t slot;
    } param_ops_cases[] = {
        {"param_ops_int", DRIVER_COMPAT_ELF64_KERNEL_DATA_PARAM_OPS_INT},
        {"param_array_ops", DRIVER_COMPAT_ELF64_KERNEL_DATA_PARAM_ARRAY_OPS},
    };
    for (uint32_t i = 0U;
         i < sizeof(param_ops_cases) / sizeof(param_ops_cases[0]); ++i) {
        memset(code, 0xa5, sizeof(code));
        memset(data, 0xa5, sizeof(data));
        result = load_param_metadata(param_ops_cases[i].name, 2U, 1U, 0U,
                                     param_ops_cases[i].slot,
                                     code, data, &info);
        uint32_t ops_offset = info.kernel_data_slot_offsets[
            param_ops_cases[i].slot];
        uint64_t expected_address =
            (uint64_t)info.code_size + ops_offset;
        int imported_address_found = 0;
        for (uint32_t start = 0U; start + 8U <= info.data_size; ++start) {
            uint64_t candidate = 0U;
            for (uint32_t byte = 0U; byte < 8U; ++byte)
                candidate |= (uint64_t)data[start + byte] << (byte * 8U);
            if (candidate == expected_address)
                imported_address_found = 1;
        }
        if (result != 0 || ops_offset == UINT32_MAX ||
            ops_offset + 32U > info.readonly_data_size ||
            !imported_address_found) {
            fprintf(stderr, "param metadata slot %s failed: %d offset=%u readonly=%u data=%u\\n",
                    param_ops_cases[i].name, result, ops_offset,
                    info.readonly_data_size, info.data_size);
            return 1;
        }
        for (uint32_t byte = 0U; byte < 32U; ++byte)
            if (data[ops_offset + byte] != 0U) {
                fputs("param metadata slot was not zero-initialized\\n", stderr);
                return 1;
            }
    }
    if (load_param_metadata("param_ops_int", 3U, 1U, 0U,
                            DRIVER_COMPAT_ELF64_KERNEL_DATA_PARAM_OPS_INT,
                            code, data, &info) == 0 ||
        load_param_metadata("param_ops_int", 6U, 1U, 0U,
                            DRIVER_COMPAT_ELF64_KERNEL_DATA_PARAM_OPS_INT,
                            code, data, &info) == 0 ||
        load_param_metadata("param_ops_int", 2U, 2U, 0U,
                            DRIVER_COMPAT_ELF64_KERNEL_DATA_PARAM_OPS_INT,
                            code, data, &info) == 0 ||
        load_param_metadata("param_ops_int", 2U, 1U, 1U,
                            DRIVER_COMPAT_ELF64_KERNEL_DATA_PARAM_OPS_INT,
                            code, data, &info) == 0) {
        fputs("param metadata accepted unsafe target/type/addend\\n", stderr);
        return 1;
    }
    puts("PASS metadata-only int/array ops slots and relocation fail-closed gates");
    memset(code, 0xa5, sizeof(code));
    memset(data, 0xa5, sizeof(data));
    result = load_static_key_metadata("hugetlb_optimize_vmemmap_key",
                                       DRIVER_COMPAT_ELF64_KERNEL_DATA_HUGETLB_STATIC_KEY,
                                       "__jump_table", 3U, 24U, 2U,
                                       code, data, &info);
    uint32_t key_offset = info.kernel_data_slot_offsets[
        DRIVER_COMPAT_ELF64_KERNEL_DATA_HUGETLB_STATIC_KEY];
    if (result != 0 || key_offset == UINT32_MAX ||
        key_offset + 16U > info.readonly_data_size) {
        fprintf(stderr, "false hugetlb key metadata slot failed: %d off=%u ro=%u data=%u\\n",
                result, key_offset, info.readonly_data_size, info.data_size);
        return 1;
    }
    for (uint32_t byte = 0U; byte < 16U; ++byte)
        if (data[key_offset + byte] != 0U) {
            fputs("false hugetlb key metadata was not zeroed\\n", stderr);
            return 1;
        }
    if (load_static_key_metadata("hugetlb_optimize_vmemmap_key",
                                 DRIVER_COMPAT_ELF64_KERNEL_DATA_HUGETLB_STATIC_KEY,
                                 ".jump_table", 3U, 24U, 2U,
                                  code, data, &info) == 0 ||
        load_static_key_metadata("hugetlb_optimize_vmemmap_key",
                                 DRIVER_COMPAT_ELF64_KERNEL_DATA_HUGETLB_STATIC_KEY,
                                 "__jump_table", 2U, 24U, 2U,
                                  code, data, &info) == 0 ||
        load_static_key_metadata("hugetlb_optimize_vmemmap_key",
                                 DRIVER_COMPAT_ELF64_KERNEL_DATA_HUGETLB_STATIC_KEY,
                                 "__jump_table", 3U, 1U, 2U,
                                  code, data, &info) == 0 ||
        load_static_key_metadata("hugetlb_optimize_vmemmap_key",
                                 DRIVER_COMPAT_ELF64_KERNEL_DATA_HUGETLB_STATIC_KEY,
                                 "__jump_table", 3U, 24U, 0U,
                                  code, data, &info) == 0) {
        fputs("hugetlb key accepted an unsafe metadata relocation\\n", stderr);
        return 1;
    }
    puts("PASS default-false hugetlb __jump_table key constraints");

    memset(code, 0xa5, sizeof(code));
    memset(data, 0xa5, sizeof(data));
    result = load_static_key_metadata("devmap_managed_key",
                                       DRIVER_COMPAT_ELF64_KERNEL_DATA_DEVMAP_STATIC_KEY,
                                       "__jump_table", 3U, 24U, 2U,
                                       code, data, &info);
    key_offset = info.kernel_data_slot_offsets[
        DRIVER_COMPAT_ELF64_KERNEL_DATA_DEVMAP_STATIC_KEY];
    if (result != 0 || key_offset == UINT32_MAX ||
        key_offset + 16U > info.readonly_data_size) {
        fprintf(stderr, "false devmap key metadata slot failed: %d off=%u ro=%u data=%u\n",
                result, key_offset, info.readonly_data_size, info.data_size);
        return 1;
    }
    for (uint32_t byte = 0U; byte < 16U; ++byte)
        if (data[key_offset + byte] != 0U) {
            fputs("false devmap key metadata was not zeroed\n", stderr);
            return 1;
        }
    if (load_static_key_metadata("devmap_managed_key",
                                 DRIVER_COMPAT_ELF64_KERNEL_DATA_DEVMAP_STATIC_KEY,
                                 ".jump_table", 3U, 24U, 2U,
                                 code, data, &info) == 0 ||
        load_static_key_metadata("devmap_managed_key",
                                 DRIVER_COMPAT_ELF64_KERNEL_DATA_DEVMAP_STATIC_KEY,
                                 "__jump_table", 2U, 24U, 2U,
                                 code, data, &info) == 0 ||
        load_static_key_metadata("devmap_managed_key",
                                 DRIVER_COMPAT_ELF64_KERNEL_DATA_DEVMAP_STATIC_KEY,
                                 "__jump_table", 3U, 1U, 2U,
                                 code, data, &info) == 0 ||
        load_static_key_metadata("devmap_managed_key",
                                 DRIVER_COMPAT_ELF64_KERNEL_DATA_DEVMAP_STATIC_KEY,
                                 "__jump_table", 3U, 24U, 0U,
                                 code, data, &info) == 0) {
        fputs("devmap key accepted an unsafe metadata relocation\n", stderr);
        return 1;
    }
    puts("PASS default-false devmap __jump_table key constraints");

    /* Weak undefined absolute relocations use S=0 and then apply A. */
    const uint32_t absolute_types[] = {1U, 10U, 11U};
    for (uint32_t i = 0; i < sizeof(absolute_types) / sizeof(absolute_types[0]);
         ++i) {
        memset(code, 0xa5, sizeof(code));
        memset(data, 0xa5, sizeof(data));
        result = load_image(2U, 0U, absolute_types[i], 7U, 1, absent,
                            code, data, &info);
        uint64_t actual = absolute_types[i] == 1U
            ? (uint64_t)code[0] | ((uint64_t)code[1] << 8U) |
                ((uint64_t)code[2] << 16U) | ((uint64_t)code[3] << 24U) |
                ((uint64_t)code[4] << 32U) | ((uint64_t)code[5] << 40U) |
                ((uint64_t)code[6] << 48U) | ((uint64_t)code[7] << 56U)
            : (uint64_t)code[0] | ((uint64_t)code[1] << 8U) |
                ((uint64_t)code[2] << 16U) | ((uint64_t)code[3] << 24U);
        if (result != 0 || info.hostcall_count != 0U || actual != 7U) {
            fprintf(stderr, "weak absolute relocation %u failed: %d value=%llu\n",
                    absolute_types[i], result,
                    (unsigned long long)actual);
            return 1;
        }
    }

    /* GOT relocations address an in-image slot; the slot contains NULL. */
    const uint32_t got_types[] = {9U, 41U, 42U};
    for (uint32_t i = 0; i < sizeof(got_types) / sizeof(got_types[0]); ++i) {
        memset(code, 0xa5, sizeof(code));
        memset(data, 0xa5, sizeof(data));
        result = load_image(2U, 0U, got_types[i], UINT64_C(0xFFFFFFFFFFFFFFFC),
                            1, absent, code, data, &info);
        uint64_t got_value = (uint64_t)data[0] | ((uint64_t)data[1] << 8U) |
            ((uint64_t)data[2] << 16U) | ((uint64_t)data[3] << 24U) |
            ((uint64_t)data[4] << 32U) | ((uint64_t)data[5] << 40U) |
            ((uint64_t)data[6] << 48U) | ((uint64_t)data[7] << 56U);
        if (result != 0 || info.hostcall_count != 0U ||
            info.data_size < 8U || got_value != 0U) {
            fprintf(stderr, "weak GOT relocation %u failed: %d got=%llu\n",
                    got_types[i], result, (unsigned long long)got_value);
            return 1;
        }
    }

    /* The loader's offline P is image-relative; absolute-zero PC relocations
     * cannot be encoded correctly before the nonzero guest base is known. */
    const uint32_t pc_types[] = {2U, 4U, 24U};
    for (uint32_t i = 0; i < sizeof(pc_types) / sizeof(pc_types[0]); ++i) {
        memset(code, 0xa5, sizeof(code));
        result = load_image(2U, 0U, pc_types[i], 0U, 1, absent,
                            code, data, &info);
        if (result == 0 || info.code_size != 0U) {
            fprintf(stderr, "weak PC-relative relocation %u was accepted\n",
                    pc_types[i]);
            return 1;
        }
    }

    /* An object weak import uses the kernel-data provider's absent result. */
    memset(code, 0xa5, sizeof(code));
    result = load_image(2U, 1U, 1U, 0U, 1, absent, code, data, &info);
    if (result != 0 || info.hostcall_count != 0U || code[0] != 0U) {
        fputs("weak object absence was not resolved to zero\n", stderr);
        return 1;
    }

    /* A resolved weak import still binds to its provider. */
    memset(code, 0xa5, sizeof(code));
    result = load_image(2U, 2U, 1U, 0U, 1, resolved, code, data, &info);
    uint64_t resolved_value = 0U;
    for (uint32_t i = 0; i < 8U; ++i)
        resolved_value |= (uint64_t)code[i] << (8U * i);
    if (result != 0 || info.hostcall_count != 1U ||
        resolved_value != info.hostcall_thunk_start) {
        fputs("resolved weak import did not bind to its hostcall thunk\n", stderr);
        return 1;
    }

    /* ABSENT never means DENIED and never weakens a strong import. */
    memset(code, 0xa5, sizeof(code));
    if (load_image(1U, 0U, 1U, 0U, 1, absent, code, data, &info) == 0 ||
        code[0] != 0U || info.code_size != 0U) {
        fputs("absent strong import was not rejected and erased\n", stderr);
        return 1;
    }
    memset(code, 0xa5, sizeof(code));
    if (load_image(2U, 2U, 1U, 0U, 1, denied, code, data, &info) == 0 ||
        code[0] != 0U ||
        info.code_size != 0U) {
        fputs("denied weak import was incorrectly resolved as absent\n", stderr);
        return 1;
    }
    puts("PASS weak ABSENT/resolved/denied semantics and supported relocation forms");
    return 0;
}
