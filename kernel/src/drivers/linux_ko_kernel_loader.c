#include "linux_ko_kernel_loader.h"

#include "../string.h"

/* Bounded ELF64 relocatable loader for the kernel-mode stage-1 test contract.
 * The image is trusted kernel-side data; the parser still rejects malformed
 * headers, out-of-file sections, unknown relocations/imports, and unsupported
 * section kinds so a bad test image fails instead of corrupting unrelated
 * memory. There is no instruction validation and no fault containment. */

#define ELF64_HEADER_SIZE 64U
#define ELF64_SECTION_SIZE 64U
#define ELF64_SYMBOL_SIZE 24U
#define ELF64_RELA_SIZE 24U
#define ELF64_SHT_PROGBITS 1U
#define ELF64_SHT_SYMTAB 2U
#define ELF64_SHT_STRTAB 3U
#define ELF64_SHT_RELA 4U
#define ELF64_SHT_NOTE 7U
#define ELF64_SHT_NOBITS 8U
#define ELF64_SHT_REL 9U
#define ELF64_SHF_WRITE 0x1ULL
#define ELF64_SHF_ALLOC 0x2ULL
#define ELF64_SHF_EXECINSTR 0x4ULL
#define ELF64_SHF_GROUP 0x200ULL
#define ELF64_SHF_TLS 0x400ULL
#define ELF64_SHF_COMPRESSED 0x800ULL
#define ELF64_SHF_EXCLUDE 0x80000000ULL
#define ELF64_SHN_UNDEF 0U
#define ELF64_SHN_ABS 0xfff1U
#define ELF64_SHN_COMMON 0xfff2U
#define ELF64_STB_GLOBAL 1U
#define ELF64_STB_WEAK 2U
#define ELF64_STT_NOTYPE 0U
#define ELF64_STT_OBJECT 1U
#define ELF64_STT_FUNC 2U
#define ELF64_R_X86_64_NONE 0U
#define ELF64_R_X86_64_64 1U
#define ELF64_R_X86_64_PC32 2U
#define ELF64_R_X86_64_PLT32 4U
#define ELF64_R_X86_64_32 10U
#define ELF64_R_X86_64_32S 11U
#define ELF64_SECTION_NONE 0U
#define ELF64_SECTION_CODE 1U
#define ELF64_SECTION_RODATA 2U
#define ELF64_SECTION_DATA 3U

typedef struct {
    const char *name;
    uint32_t name_length;
    uint32_t type;
    uint64_t flags;
    uint64_t offset;
    uint64_t size;
    uint64_t addralign;
    uint32_t link;
    uint32_t info;
    uint32_t kind;
    uint64_t region_offset;
    uint64_t address;
} ko_section_t;

typedef struct {
    const char *name;
    uint32_t name_length;
    uint32_t crc;
} ko_version_t;

typedef struct {
    const uint8_t *file;
    uint64_t file_size;
    ko_section_t *sections;
    uint32_t section_count;
    uint64_t symtab_offset;
    uint64_t symtab_size;
    uint64_t strtab_offset;
    uint64_t strtab_size;
    const ko_version_t *versions;
    uint32_t version_count;
    linux_ko_kernel_symbol_resolver_t resolve;
    void *resolve_context;
} ko_elf_t;

typedef struct {
    uint64_t code_size;
    uint64_t rodata_size;
    uint64_t data_size;
    uint32_t code_pages;
    uint32_t rodata_pages;
    uint32_t data_pages;
} ko_layout_t;

static uint16_t ko_read_u16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t ko_read_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t ko_read_u64(const uint8_t *p) {
    return (uint64_t)ko_read_u32(p) | ((uint64_t)ko_read_u32(p + 4) << 32);
}

static void ko_write_u32(uint8_t *p, uint32_t value) {
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static void ko_write_u64(uint8_t *p, uint64_t value) {
    ko_write_u32(p, (uint32_t)value);
    ko_write_u32(p + 4, (uint32_t)(value >> 32));
}

static int ko_range_ok(uint64_t total, uint64_t offset, uint64_t length) {
    return offset <= total && length <= total - offset;
}

static int ko_add_ok(uint64_t a, uint64_t b, uint64_t *result) {
    if (b > UINT64_MAX - a) return -1;
    *result = a + b;
    return 0;
}

static int ko_align_up(uint64_t value, uint64_t alignment, uint64_t *result) {
    uint64_t addend;
    if (!alignment || (alignment & (alignment - 1U)) != 0U) return -1;
    addend = (alignment - (value & (alignment - 1U))) & (alignment - 1U);
    return ko_add_ok(value, addend, result);
}

static int ko_bytes_equal(const char *left, const char *right,
                          uint32_t length) {
    for (uint32_t i = 0; i < length; ++i)
        if ((uint8_t)left[i] != (uint8_t)right[i]) return 0;
    return 1;
}

static uint32_t ko_cstring_length(const char *text) {
    uint32_t length = 0;
    if (!text) return 0;
    while (length < LINUX_KO_KERNEL_MAX_NAME_BYTES && text[length]) ++length;
    return length;
}

/* Find a NUL-terminated name inside a bounded string table. */
static int ko_string_at(const uint8_t *file, uint64_t file_size,
                        uint64_t table_offset, uint64_t table_size,
                        uint32_t name_offset, const char **name_out,
                        uint32_t *length_out) {
    uint64_t available;
    if (!file || !name_out || !length_out || name_offset >= table_size ||
        !ko_range_ok(file_size, table_offset, table_size))
        return -1;
    available = table_size - name_offset;
    for (uint32_t i = 0; i < LINUX_KO_KERNEL_MAX_NAME_BYTES; ++i) {
        if ((uint64_t)i >= available) return -1;
        if (file[table_offset + name_offset + i] == 0U) {
            *name_out = (const char *)&file[table_offset + name_offset];
            *length_out = i;
            return 0;
        }
    }
    return -1;
}

static int ko_modinfo_has(const uint8_t *data, uint64_t size,
                          const char *prefix, const char *value) {
    uint32_t prefix_length = ko_cstring_length(prefix);
    uint32_t value_length = ko_cstring_length(value);
    uint32_t total = prefix_length + value_length;
    uint64_t cursor = 0;
    if (!data || !prefix || !value || !prefix_length || !value_length)
        return 0;
    while (cursor < size) {
        uint64_t end = cursor;
        while (end < size && data[end] != 0U) ++end;
        if (end == size) return 0;
        if (end - cursor == total &&
            ko_bytes_equal((const char *)&data[cursor], prefix,
                           prefix_length) &&
            ko_bytes_equal((const char *)&data[cursor + prefix_length],
                           value, value_length))
            return 1;
        cursor = end + 1U;
    }
    return 0;
}

static const ko_version_t *ko_find_version(
        const ko_version_t *versions, uint32_t count,
        const char *name, uint32_t length) {
    for (uint32_t i = 0; i < count; ++i)
        if (versions[i].name_length == length &&
            ko_bytes_equal(versions[i].name, name, length))
            return &versions[i];
    return 0;
}

/* Parse Linux 6.8 packed __versions records: u32 record_size, u32 crc,
 * NUL-terminated name, zero padding to a four-byte boundary. */
static int ko_parse_versions(const ko_elf_t *elf, const ko_section_t *section,
                             ko_version_t *versions, uint32_t *count_out) {
    uint64_t cursor = 0;
    uint32_t count = 0;
    if (!elf || !section || !versions || !count_out ||
        section->type != ELF64_SHT_PROGBITS || section->size < 12U ||
        !ko_range_ok(elf->file_size, section->offset, section->size))
        return -1;
    while (cursor < section->size) {
        uint64_t record_end;
        uint32_t record_size;
        uint32_t crc;
        const uint8_t *record;
        const uint8_t *name;
        uint32_t name_length = 0;
        uint64_t name_end;
        int trailing_zero = 1;
        /* A real Ubuntu module's __versions section is aligned (for example
         * to 32 bytes), so zero padding may follow the final record. Records
         * always begin with a nonzero record_size; an all-zero tail is
         * padding, not another record. */
        for (uint64_t i = cursor; i < section->size; ++i)
            if (elf->file[section->offset + i] != 0U) {
                trailing_zero = 0;
                break;
            }
        if (trailing_zero) break;
        if (section->size - cursor < 12U ||
            count >= LINUX_KO_KERNEL_MAX_VERSIONS)
            return -1;
        record = &elf->file[section->offset + cursor];
        record_size = ko_read_u32(record);
        crc = ko_read_u32(record + 4U);
        if (record_size < 12U || (record_size & 3U) != 0U ||
            (uint64_t)record_size > section->size - cursor)
            return -1;
        record_end = cursor + record_size;
        name = record + 8U;
        while (name_length < record_size - 8U && name[name_length] != 0U)
            ++name_length;
        if (name_length == 0U ||
            name_length >= LINUX_KO_KERNEL_MAX_NAME_BYTES ||
            name_length == record_size - 8U)
            return -1;
        name_end = cursor + 8U + name_length + 1U;
        for (uint64_t i = name_end; i < record_end; ++i)
            if (elf->file[section->offset + i] != 0U) return -1;
        for (uint32_t i = 0; i < count; ++i)
            if (versions[i].name_length == name_length &&
                ko_bytes_equal(versions[i].name, (const char *)name,
                               name_length))
                return -1;
        versions[count].name = (const char *)name;
        versions[count].name_length = name_length;
        versions[count].crc = crc;
        ++count;
        cursor = record_end;
    }
    if (!count) return -1;
    *count_out = count;
    return 0;
}

static int ko_validate_module_layout(const ko_elf_t *elf) {
    const ko_version_t *version =
        ko_find_version(elf->versions, elf->version_count,
                        "module_layout", 13U);
    uint64_t address = 0;
    uint32_t crc = 0;
    if (!version) return -1;
    if (elf->resolve(elf->resolve_context, "module_layout", 13U,
                     &address, &crc) != 0)
        return -1;
    return crc == version->crc ? 0 : -1;
}

/* Resolve one ELF symbol to its final kernel virtual address. Undefined
 * imports must be present in the module's __versions table, have the same
 * CRC as the target ABI contract, and be known to the caller's resolver. */
static int ko_resolve_symbol(const ko_elf_t *elf, uint32_t symbol_index,
                             uint64_t *value_out) {
    const uint8_t *symbol;
    const char *name;
    uint32_t name_length;
    uint8_t info, type, binding;
    uint16_t section_index;
    uint64_t value, size;
    if (!elf || !value_out || !symbol_index ||
        !ko_range_ok(elf->symtab_size,
                     (uint64_t)symbol_index * ELF64_SYMBOL_SIZE,
                     ELF64_SYMBOL_SIZE))
        return -1;
    symbol = &elf->file[elf->symtab_offset +
                        (uint64_t)symbol_index * ELF64_SYMBOL_SIZE];
    if (ko_string_at(elf->file, elf->file_size, elf->strtab_offset,
                     elf->strtab_size, ko_read_u32(symbol), &name,
                     &name_length) != 0)
        return -1;
    info = symbol[4];
    type = (uint8_t)(info & 0x0FU);
    binding = (uint8_t)(info >> 4);
    section_index = ko_read_u16(symbol + 6U);
    value = ko_read_u64(symbol + 8U);
    size = ko_read_u64(symbol + 16U);

    if (section_index == ELF64_SHN_UNDEF) {
        const ko_version_t *version;
        uint64_t address = 0;
        uint32_t crc = 0;
        if (binding != ELF64_STB_GLOBAL && binding != ELF64_STB_WEAK) return -1;
        if (type != ELF64_STT_NOTYPE && type != ELF64_STT_OBJECT &&
            type != ELF64_STT_FUNC)
            return -1;
        if (!name_length) return -1;
        version = ko_find_version(elf->versions, elf->version_count,
                                  name, name_length);
        if (!version) return -1;
        if (elf->resolve(elf->resolve_context, name, name_length,
                         &address, &crc) != 0 || !address || crc != version->crc)
            return -1;
        *value_out = address;
        return 0;
    }
    if (section_index == ELF64_SHN_ABS || section_index == ELF64_SHN_COMMON ||
        section_index >= elf->section_count)
        return -1;
    {
        const ko_section_t *section = &elf->sections[section_index];
        if (section->kind == ELF64_SECTION_NONE || value > section->size ||
            size > section->size - value)
            return -1;
        *value_out = section->address + value;
    }
    return 0;
}

static int ko_apply_relocations(const ko_elf_t *elf, uint32_t symtab_index) {
    for (uint32_t i = 0; i < elf->section_count; ++i) {
        const ko_section_t *relocations = &elf->sections[i];
        const ko_section_t *target;
        uint32_t target_index;
        if (relocations->type == ELF64_SHT_REL) {
            if (relocations->info >= elf->section_count ||
                elf->sections[relocations->info].kind != ELF64_SECTION_NONE)
                return -1;
            continue;
        }
        if (relocations->type != ELF64_SHT_RELA) continue;
        target_index = relocations->info;
        if (target_index >= elf->section_count) return -1;
        target = &elf->sections[target_index];
        if (target->kind == ELF64_SECTION_NONE) continue;
        if (relocations->link != symtab_index ||
            relocations->size % ELF64_RELA_SIZE != 0U ||
            !ko_range_ok(elf->file_size, relocations->offset,
                         relocations->size))
            return -1;
        for (uint64_t offset = 0; offset < relocations->size;
             offset += ELF64_RELA_SIZE) {
            const uint8_t *record =
                &elf->file[relocations->offset + offset];
            uint64_t relocation_offset = ko_read_u64(record);
            uint64_t info = ko_read_u64(record + 8U);
            int64_t addend = (int64_t)ko_read_u64(record + 16U);
            uint32_t symbol_index = (uint32_t)(info >> 32);
            uint32_t type = (uint32_t)info;
            uint64_t symbol_value = 0;
            uint64_t place;
            uint32_t width;
            if (type == ELF64_R_X86_64_NONE) continue;
            if (type == ELF64_R_X86_64_64) width = 8U;
            else if (type == ELF64_R_X86_64_PC32 ||
                     type == ELF64_R_X86_64_PLT32 ||
                     type == ELF64_R_X86_64_32 ||
                     type == ELF64_R_X86_64_32S)
                width = 4U;
            else
                return -1;
            if (!ko_range_ok(target->size, relocation_offset, width) ||
                ko_resolve_symbol(elf, symbol_index, &symbol_value) != 0)
                return -1;
            place = target->address + relocation_offset;
            if (type == ELF64_R_X86_64_64) {
                uint64_t result = symbol_value + (uint64_t)addend;
                ko_write_u64((uint8_t *)(uintptr_t)place, result);
            } else if (type == ELF64_R_X86_64_32) {
                uint64_t result = symbol_value + (uint64_t)addend;
                if (result > UINT32_MAX) return -1;
                ko_write_u32((uint8_t *)(uintptr_t)place, (uint32_t)result);
            } else if (type == ELF64_R_X86_64_32S) {
                int64_t signed_result = (int64_t)symbol_value + addend;
                if (signed_result < INT32_MIN ||
                    signed_result > INT32_MAX)
                    return -1;
                ko_write_u32((uint8_t *)(uintptr_t)place,
                             (uint32_t)(int32_t)signed_result);
            } else {
                int64_t signed_result =
                    (int64_t)symbol_value + addend - (int64_t)place;
                if (signed_result < INT32_MIN ||
                    signed_result > INT32_MAX)
                    return -1;
                ko_write_u32((uint8_t *)(uintptr_t)place,
                             (uint32_t)(int32_t)signed_result);
            }
        }
    }
    return 0;
}

static int ko_find_entries(const ko_elf_t *elf,
                           uint64_t *init_out, uint64_t *exit_out,
                           int *has_exit_out) {
    uint64_t init_address = 0, exit_address = 0;
    int has_init = 0, has_exit = 0;
    uint64_t symbol_count = elf->symtab_size / ELF64_SYMBOL_SIZE;
    for (uint64_t index = 1; index < symbol_count; ++index) {
        const uint8_t *symbol =
            &elf->file[elf->symtab_offset + index * ELF64_SYMBOL_SIZE];
        const char *name;
        uint32_t name_length;
        uint8_t info = symbol[4];
        uint8_t type = (uint8_t)(info & 0x0FU);
        uint8_t binding = (uint8_t)(info >> 4);
        uint16_t section_index = ko_read_u16(symbol + 6U);
        uint64_t value = ko_read_u64(symbol + 8U);
        uint64_t size = ko_read_u64(symbol + 16U);
        int is_init, is_exit;
        if (ko_string_at(elf->file, elf->file_size, elf->strtab_offset,
                         elf->strtab_size, ko_read_u32(symbol), &name,
                         &name_length) != 0)
            return -1;
        is_init = name_length == 11U &&
                  ko_bytes_equal(name, "init_module", 11U);
        is_exit = name_length == 14U &&
                  ko_bytes_equal(name, "cleanup_module", 14U);
        if (!is_init && !is_exit) continue;
        if (binding != ELF64_STB_GLOBAL && binding != ELF64_STB_WEAK)
            continue;
        if (type != ELF64_STT_FUNC || section_index >= elf->section_count ||
            elf->sections[section_index].kind != ELF64_SECTION_CODE ||
            value > elf->sections[section_index].size ||
            size > elf->sections[section_index].size - value)
            return -1;
        if (is_init) {
            if (has_init) return -1;
            init_address = elf->sections[section_index].address + value;
            has_init = 1;
        } else {
            if (has_exit) return -1;
            exit_address = elf->sections[section_index].address + value;
            has_exit = 1;
        }
    }
    if (!has_init) return -1;
    *init_out = init_address;
    *exit_out = exit_address;
    *has_exit_out = has_exit;
    return 0;
}

typedef int (LINUX_KO_KERNEL_CALL_ABI *ko_init_fn_t)(void);
typedef void (LINUX_KO_KERNEL_CALL_ABI *ko_exit_fn_t)(void);

int linux_ko_kernel_module_load(
        linux_ko_kernel_module_t *module,
        const uint8_t *image, uint64_t image_size,
        const char *expected_name, const char *expected_vermagic,
        linux_ko_kernel_symbol_resolver_t resolve_symbol, void *resolve_context,
        const linux_ko_kernel_memory_t *memory) {
    ko_section_t sections[LINUX_KO_KERNEL_MAX_SECTIONS];
    ko_version_t versions[LINUX_KO_KERNEL_MAX_VERSIONS];
    ko_layout_t layout;
    ko_elf_t elf;
    uint16_t section_count, shstr_index;
    uint64_t section_table_offset;
    uint64_t section_names_offset = 0, section_names_size = 0;
    uint32_t symtab_index = UINT32_MAX;
    uint32_t modinfo_count = 0, versions_count = 0;
    uint64_t reserved_base = 0, reserved_pages = 0;
    uint64_t init_address = 0, exit_address = 0;
    int has_exit = 0;
    uint64_t region_bytes;
    if (!module || !image || !expected_name || !expected_vermagic ||
        !resolve_symbol || !memory || !memory->reserve || !memory->protect ||
        !memory->release || image_size < ELF64_HEADER_SIZE ||
        image_size > LINUX_KO_KERNEL_MAX_IMAGE_BYTES)
        return -1;
    memset(module, 0, sizeof(*module));
    memset(sections, 0, sizeof(sections));
    memset(versions, 0, sizeof(versions));
    memset(&elf, 0, sizeof(elf));
    memset(&layout, 0, sizeof(layout));

    if (image[0] != 0x7fU || image[1] != 'E' || image[2] != 'L' ||
        image[3] != 'F' || image[4] != 2U || image[5] != 1U ||
        image[6] != 1U || ko_read_u16(image + 16U) != 1U ||
        ko_read_u16(image + 18U) != 62U || ko_read_u32(image + 20U) != 1U ||
        ko_read_u16(image + 52U) != ELF64_HEADER_SIZE ||
        ko_read_u16(image + 58U) != ELF64_SECTION_SIZE)
        return -1;
    section_count = ko_read_u16(image + 60U);
    shstr_index = ko_read_u16(image + 62U);
    section_table_offset = ko_read_u64(image + 40U);
    if (!section_count || section_count > LINUX_KO_KERNEL_MAX_SECTIONS ||
        shstr_index >= section_count ||
        !ko_range_ok(image_size, section_table_offset,
                     (uint64_t)section_count * ELF64_SECTION_SIZE))
        return -1;
    for (uint32_t i = 0; i < section_count; ++i) {
        const uint8_t *header =
            &image[section_table_offset + (uint64_t)i * ELF64_SECTION_SIZE];
        sections[i].type = ko_read_u32(header + 4U);
        sections[i].flags = ko_read_u64(header + 8U);
        sections[i].offset = ko_read_u64(header + 24U);
        sections[i].size = ko_read_u64(header + 32U);
        sections[i].link = ko_read_u32(header + 40U);
        sections[i].info = ko_read_u32(header + 44U);
        sections[i].addralign = ko_read_u64(header + 48U);
        sections[i].kind = ELF64_SECTION_NONE;
        if (sections[i].type == ELF64_SHT_NOBITS) {
            if (sections[i].offset > image_size) return -1;
        } else if (!ko_range_ok(image_size, sections[i].offset,
                                sections[i].size)) {
            return -1;
        }
    }
    if (sections[shstr_index].type != ELF64_SHT_STRTAB) return -1;
    section_names_offset = sections[shstr_index].offset;
    section_names_size = sections[shstr_index].size;
    for (uint32_t i = 0; i < section_count; ++i) {
        const uint8_t *header =
            &image[section_table_offset + (uint64_t)i * ELF64_SECTION_SIZE];
        if (ko_string_at(image, image_size, section_names_offset,
                         section_names_size, ko_read_u32(header),
                         &sections[i].name, &sections[i].name_length) != 0)
            return -1;
    }
    for (uint32_t i = 0; i < section_count; ++i) {
        if (sections[i].type == ELF64_SHT_SYMTAB) {
            const ko_section_t *strings;
            if (symtab_index != UINT32_MAX) return -1;
            if (sections[i].link >= section_count ||
                sections[i].link == i ||
                sections[i].size % ELF64_SYMBOL_SIZE != 0U)
                return -1;
            strings = &sections[sections[i].link];
            if (strings->type != ELF64_SHT_STRTAB) return -1;
            symtab_index = i;
        }
    }
    if (symtab_index == UINT32_MAX) return -1;
    elf.file = image;
    elf.file_size = image_size;
    elf.sections = sections;
    elf.section_count = section_count;
    elf.symtab_offset = sections[symtab_index].offset;
    elf.symtab_size = sections[symtab_index].size;
    elf.strtab_offset = sections[sections[symtab_index].link].offset;
    elf.strtab_size = sections[sections[symtab_index].link].size;
    elf.resolve = resolve_symbol;
    elf.resolve_context = resolve_context;

    for (uint32_t i = 0; i < section_count; ++i) {
        if (sections[i].name_length == 8U &&
            ko_bytes_equal(sections[i].name, ".modinfo", 8U)) {
            if (++modinfo_count != 1U ||
                sections[i].type != ELF64_SHT_PROGBITS ||
                !ko_range_ok(image_size, sections[i].offset,
                             sections[i].size))
                return -1;
            /* Stage 1 accepts only the two known GPL-compatible licenses of
             * its two supported images: the synthetic probe and Ubuntu's
             * nls_iso8859-1 module. */
            if ((!ko_modinfo_has(&image[sections[i].offset],
                                 sections[i].size, "license=", "GPL") &&
                 !ko_modinfo_has(&image[sections[i].offset],
                                 sections[i].size, "license=",
                                 "Dual BSD/GPL")) ||
                !ko_modinfo_has(&image[sections[i].offset], sections[i].size,
                                "name=", expected_name) ||
                !ko_modinfo_has(&image[sections[i].offset], sections[i].size,
                                "vermagic=", expected_vermagic))
                return -1;
        } else if (sections[i].name_length == 10U &&
                   ko_bytes_equal(sections[i].name, "__versions", 10U)) {
            if (++versions_count != 1U ||
                ko_parse_versions(&elf, &sections[i], versions,
                                  &elf.version_count) != 0)
                return -1;
        }
    }
    if (modinfo_count != 1U || versions_count != 1U) return -1;
    elf.versions = versions;
    if (ko_validate_module_layout(&elf) != 0) return -1;

    /* Classify and place every SHF_ALLOC section into code, read-only data,
     * or writable data. Executable writable sections are rejected. */
    for (uint32_t i = 0; i < section_count; ++i) {
        ko_section_t *section = &sections[i];
        uint64_t alignment, aligned;
        if (!(section->flags & ELF64_SHF_ALLOC)) continue;
        if (section->flags & (ELF64_SHF_GROUP | ELF64_SHF_TLS |
                              ELF64_SHF_COMPRESSED | ELF64_SHF_EXCLUDE))
            return -1;
        if (section->type != ELF64_SHT_PROGBITS &&
            section->type != ELF64_SHT_NOBITS &&
            section->type != ELF64_SHT_NOTE)
            return -1;
        if ((section->flags & ELF64_SHF_EXECINSTR) &&
            (section->flags & ELF64_SHF_WRITE))
            return -1;
        if (section->flags & ELF64_SHF_EXECINSTR)
            section->kind = ELF64_SECTION_CODE;
        else if (section->flags & ELF64_SHF_WRITE)
            section->kind = ELF64_SECTION_DATA;
        else
            section->kind = ELF64_SECTION_RODATA;
        alignment = section->addralign ? section->addralign : 1U;
        if (alignment > LINUX_KO_KERNEL_PAGE_SIZE ||
            (alignment & (alignment - 1U)) != 0U)
            return -1;
        if (section->kind == ELF64_SECTION_CODE) {
            if (ko_align_up(layout.code_size, alignment, &aligned) ||
                ko_add_ok(aligned, section->size, &layout.code_size))
                return -1;
        } else if (section->kind == ELF64_SECTION_RODATA) {
            if (ko_align_up(layout.rodata_size, alignment, &aligned) ||
                ko_add_ok(aligned, section->size, &layout.rodata_size))
                return -1;
        } else {
            if (ko_align_up(layout.data_size, alignment, &aligned) ||
                ko_add_ok(aligned, section->size, &layout.data_size))
                return -1;
        }
        section->region_offset = aligned;
        if (layout.code_size > LINUX_KO_KERNEL_MAX_PAGES *
                LINUX_KO_KERNEL_PAGE_SIZE ||
            layout.rodata_size > LINUX_KO_KERNEL_MAX_PAGES *
                LINUX_KO_KERNEL_PAGE_SIZE ||
            layout.data_size > LINUX_KO_KERNEL_MAX_PAGES *
                LINUX_KO_KERNEL_PAGE_SIZE)
            return -1;
    }
    if (ko_align_up(layout.code_size, LINUX_KO_KERNEL_PAGE_SIZE,
                    &layout.code_size) != 0 ||
        ko_align_up(layout.rodata_size, LINUX_KO_KERNEL_PAGE_SIZE,
                    &layout.rodata_size) != 0 ||
        ko_align_up(layout.data_size, LINUX_KO_KERNEL_PAGE_SIZE,
                    &layout.data_size) != 0)
        return -1;
    layout.code_pages = (uint32_t)(layout.code_size /
                                   LINUX_KO_KERNEL_PAGE_SIZE);
    layout.rodata_pages = (uint32_t)(layout.rodata_size /
                                     LINUX_KO_KERNEL_PAGE_SIZE);
    layout.data_pages = (uint32_t)(layout.data_size /
                                   LINUX_KO_KERNEL_PAGE_SIZE);
    if (!layout.code_pages && !layout.rodata_pages && !layout.data_pages)
        return -1;
    if ((uint64_t)layout.code_pages + layout.rodata_pages +
            layout.data_pages > LINUX_KO_KERNEL_MAX_PAGES)
        return -1;
    region_bytes = (uint64_t)layout.code_pages * LINUX_KO_KERNEL_PAGE_SIZE +
                   (uint64_t)layout.rodata_pages * LINUX_KO_KERNEL_PAGE_SIZE +
                   (uint64_t)layout.data_pages * LINUX_KO_KERNEL_PAGE_SIZE;
    reserved_pages = layout.code_pages + layout.rodata_pages +
                     layout.data_pages;
    if (memory->reserve(reserved_pages, &reserved_base,
                        memory->context) != 0)
        return -1;
    if (!reserved_base ||
        (reserved_base & (LINUX_KO_KERNEL_PAGE_SIZE - 1U)) != 0U ||
        reserved_base > UINT64_MAX - region_bytes) {
        memory->release(reserved_base, reserved_pages, memory->context);
        return -1;
    }
    memset((void *)(uintptr_t)reserved_base, 0, region_bytes);
    {
        uint64_t code_base = reserved_base;
        uint64_t rodata_base = reserved_base +
            (uint64_t)layout.code_pages * LINUX_KO_KERNEL_PAGE_SIZE;
        uint64_t data_base = rodata_base +
            (uint64_t)layout.rodata_pages * LINUX_KO_KERNEL_PAGE_SIZE;
        for (uint32_t i = 0; i < section_count; ++i) {
            ko_section_t *section = &sections[i];
            if (section->kind == ELF64_SECTION_CODE)
                section->address = code_base + section->region_offset;
            else if (section->kind == ELF64_SECTION_RODATA)
                section->address = rodata_base + section->region_offset;
            else if (section->kind == ELF64_SECTION_DATA)
                section->address = data_base + section->region_offset;
        }
        for (uint32_t i = 0; i < section_count; ++i) {
            ko_section_t *section = &sections[i];
            if (section->kind == ELF64_SECTION_NONE ||
                section->type == ELF64_SHT_NOBITS)
                continue;
            if (section->address < reserved_base ||
                !ko_range_ok(region_bytes, section->address - reserved_base,
                             section->size) ||
                !ko_range_ok(image_size, section->offset, section->size)) {
                memory->release(reserved_base, reserved_pages,
                                memory->context);
                return -1;
            }
            memcpy((void *)(uintptr_t)section->address,
                   &image[section->offset], section->size);
        }
    }
    if (ko_apply_relocations(&elf, symtab_index) != 0) goto fail;
    if (ko_find_entries(&elf, &init_address, &exit_address, &has_exit) != 0)
        goto fail;
    if (layout.code_pages &&
        memory->protect(reserved_base, 0, layout.code_pages, 0, 1,
                        memory->context) != 0)
        goto fail;
    if (layout.rodata_pages &&
        memory->protect(reserved_base, layout.code_pages,
                        layout.rodata_pages, 0, 0, memory->context) != 0)
        goto fail;
    if (layout.data_pages &&
        memory->protect(reserved_base,
                        (uint64_t)layout.code_pages + layout.rodata_pages,
                        layout.data_pages, 1, 0, memory->context) != 0)
        goto fail;
    module->base = reserved_base;
    module->pages = reserved_pages;
    module->init_address = init_address;
    module->exit_address = exit_address;
    module->code_pages = layout.code_pages;
    module->rodata_pages = layout.rodata_pages;
    module->data_pages = layout.data_pages;
    module->has_exit = has_exit ? 1U : 0U;
    module->state = LINUX_KO_KERNEL_MODULE_LOADED;
    module->memory = *memory;
    return 0;

fail:
    memory->release(reserved_base, reserved_pages, memory->context);
    memset(module, 0, sizeof(*module));
    return -1;
}

int linux_ko_kernel_module_start(linux_ko_kernel_module_t *module) {
    ko_init_fn_t init;
    int result;
    if (!module || module->state != LINUX_KO_KERNEL_MODULE_LOADED ||
        !module->init_address)
        return -1;
    init = (ko_init_fn_t)(uintptr_t)module->init_address;
    result = init();
    if (result != 0) {
        module->state = LINUX_KO_KERNEL_MODULE_FAILED;
        return -1;
    }
    module->state = LINUX_KO_KERNEL_MODULE_ACTIVE;
    return 0;
}

void linux_ko_kernel_module_stop(linux_ko_kernel_module_t *module) {
    if (!module || module->state != LINUX_KO_KERNEL_MODULE_ACTIVE) return;
    if (module->has_exit && module->exit_address) {
        ko_exit_fn_t exit_fn =
            (ko_exit_fn_t)(uintptr_t)module->exit_address;
        exit_fn();
    }
    module->state = LINUX_KO_KERNEL_MODULE_STOPPED;
}

int linux_ko_kernel_module_unload(linux_ko_kernel_module_t *module) {
    if (!module || module->state == LINUX_KO_KERNEL_MODULE_EMPTY ||
        module->state == LINUX_KO_KERNEL_MODULE_ACTIVE || !module->base ||
        !module->pages || !module->memory.release)
        return -1;
    module->memory.release(module->base, module->pages,
                           module->memory.context);
    memset(module, 0, sizeof(*module));
    return 0;
}
