#include "driver_compat_elf64_loader.h"

#ifndef OS_LINUX_DRIVER_MODULE_IMAGE_MAX
#define OS_LINUX_DRIVER_MODULE_IMAGE_MAX DRIVER_COMPAT_X64_CODE_MAX
#endif
#if OS_LINUX_DRIVER_MODULE_IMAGE_MAX < DRIVER_COMPAT_X64_CODE_MAX || \
    OS_LINUX_DRIVER_MODULE_IMAGE_MAX > \
        DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX
#error "Linux module image limit is outside the supported range"
#endif

#define ELF64_HEADER_SIZE 64U
#define ELF64_SECTION_SIZE 64U
#define ELF64_SYMBOL_SIZE 24U
#define ELF64_RELA_SIZE 24U
#define ELF64_BASIC_VERSION_NAME_SIZE 56U
#define ELF64_BASIC_VERSION_ENTRY_SIZE 64U

#define ELF_ET_REL 1U
#define ELF_EM_X86_64 62U
#define ELF_SHT_NULL 0U
#define ELF_SHT_PROGBITS 1U
#define ELF_SHT_SYMTAB 2U
#define ELF_SHT_STRTAB 3U
#define ELF_SHT_RELA 4U
#define ELF_SHT_NOTE 7U
#define ELF_SHT_NOBITS 8U
#define ELF_SHT_REL 9U
#define ELF_SHT_DYNSYM 11U
#define ELF_SHT_INIT_ARRAY 14U
#define ELF_SHT_FINI_ARRAY 15U
#define ELF_SHT_PREINIT_ARRAY 16U
#define ELF_SHF_WRITE 0x1ULL
#define ELF_SHF_ALLOC 0x2ULL
#define ELF_SHF_EXECINSTR 0x4ULL
#define ELF_SHF_GROUP 0x200ULL
#define ELF_SHF_TLS 0x400ULL
#define ELF_SHF_COMPRESSED 0x800ULL
#define ELF_SHF_EXCLUDE 0x80000000ULL
#define ELF_SHN_UNDEF 0U
#define ELF_SHN_ABS 0xFFF1U
#define ELF_STB_WEAK 2U
#define ELF_STB_GLOBAL 1U
#define ELF_STT_NOTYPE 0U
#define ELF_STT_OBJECT 1U
#define ELF_STT_FUNC 2U
#define ELF_STT_SECTION 3U
#define ELF_STT_TLS 6U
#define ELF_STT_GNU_IFUNC 10U
#define ELF_FTRACE_DISABLED 1U

#define ELF_HOSTCALL_THUNK_SIZE DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE
#define ELF_ALLOC_NOTE_MAX_SIZE 4096U
#define ELF_KMALLOC_CACHE_TABLE_BYTES \
    (DRIVER_COMPAT_ELF64_KMALLOC_CACHE_TYPES * \
     DRIVER_COMPAT_ELF64_KMALLOC_CACHE_BUCKETS * sizeof(uint64_t))
#define ELF_KMALLOC_CACHE_TOKEN_BYTES \
    (DRIVER_COMPAT_ELF64_KMALLOC_CACHE_TYPES * \
     DRIVER_COMPAT_ELF64_KMALLOC_CACHE_BUCKETS * \
     DRIVER_COMPAT_ELF64_KMALLOC_CACHE_TOKEN_SIZE)
#define ELF_KMALLOC_CACHE_DATA_BYTES \
    (ELF_KMALLOC_CACHE_TABLE_BYTES + ELF_KMALLOC_CACHE_TOKEN_BYTES)
#define LINUX_CTYPE_TABLE_BYTES 256U

/* Keep allocation and relocation bounds in agreement for each ABI object. */
static uint32_t kernel_data_slot_size(uint32_t slot) {
    switch (slot) {
    case DRIVER_COMPAT_ELF64_KERNEL_DATA_KMALLOC_CACHES:
        return ELF_KMALLOC_CACHE_DATA_BYTES;
    case DRIVER_COMPAT_ELF64_KERNEL_DATA_SYSTEM_STATE:
    case DRIVER_COMPAT_ELF64_KERNEL_DATA_NR_CPU_IDS:
        return sizeof(uint32_t);
    case DRIVER_COMPAT_ELF64_KERNEL_DATA_PARAM_OPS_INT:
    case DRIVER_COMPAT_ELF64_KERNEL_DATA_PARAM_OPS_UINT:
    case DRIVER_COMPAT_ELF64_KERNEL_DATA_PARAM_ARRAY_OPS:
        return 32U;
    case DRIVER_COMPAT_ELF64_KERNEL_DATA_HUGETLB_STATIC_KEY:
    case DRIVER_COMPAT_ELF64_KERNEL_DATA_DEVMAP_STATIC_KEY:
        return 16U;
    case DRIVER_COMPAT_ELF64_KERNEL_DATA_CTYPE:
        return LINUX_CTYPE_TABLE_BYTES;
    case DRIVER_COMPAT_ELF64_KERNEL_DATA_CPU_ONLINE_MASK:
        return DRIVER_COMPAT_ELF64_CPU_MASK_BYTES;
    default:
        return sizeof(uint64_t);
    }
}

/* The x86-64 retpoline thunk family covers all 16 general registers. Their
 * guest jmp *reg stubs are two bytes for rax..rdi and three bytes for r8..r15. */
#define ELF_GUEST_INDIRECT_THUNK_COUNT 16U
#define ELF_GUEST_INDIRECT_THUNK_BYTES (8U * 2U + 8U * 3U)

/* Linux 6.8 lib/ctype.c _ctype encoding (include/linux/ctype.h flag bits).
 * This is a Linux ABI read-only object, not the host C library's ctype
 * storage. */
static const uint8_t linux_kernel_ctype_table[LINUX_CTYPE_TABLE_BYTES] = {
    0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x28U, 0x28U, 0x28U, 0x28U, 0x28U, 0x08U, 0x08U,
    0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U, 0x08U,
    0xA0U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U,
    0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U,
    0x10U, 0x41U, 0x41U, 0x41U, 0x41U, 0x41U, 0x41U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U,
    0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U,
    0x10U, 0x42U, 0x42U, 0x42U, 0x42U, 0x42U, 0x42U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U,
    0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x10U, 0x10U, 0x10U, 0x10U, 0x08U,
    0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
    0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
    0xA0U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U,
    0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U,
    0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U,
    0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x10U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x01U, 0x02U,
    0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U,
    0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x10U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U, 0x02U
};

#define ELF_R_X86_64_64 1U
#define ELF_R_X86_64_PC32 2U
#define ELF_R_X86_64_PLT32 4U
#define ELF_R_X86_64_PC64 24U
#define ELF_R_X86_64_GOTPCREL 9U
#define ELF_R_X86_64_GOTPCRELX 41U
#define ELF_R_X86_64_REX_GOTPCRELX 42U
#define ELF_R_X86_64_32 10U
#define ELF_R_X86_64_32S 11U

enum {
    ELF_REGION_NONE = 0,
    ELF_REGION_CODE,
    ELF_REGION_READONLY,
    ELF_REGION_WRITABLE,
    ELF_REGION_PERCPU,
};

enum {
    ELF_IMPORT_UNRESOLVED = 0,
    ELF_IMPORT_HOSTCALL,
    ELF_IMPORT_PERCPU,
    ELF_IMPORT_KERNEL_DATA,
    ELF_IMPORT_SHARED_DATA,
    ELF_IMPORT_GUEST_RET,
    ELF_IMPORT_GUEST_INDIRECT,
    ELF_IMPORT_UNRESOLVED_WEAK,
};

typedef struct {
    uint32_t name;
    uint32_t type;
    uint64_t flags;
    uint64_t offset;
    uint64_t size;
    uint32_t link;
    uint32_t info;
    uint64_t alignment;
    uint64_t entry_size;
} elf64_section_t;

typedef struct {
    const char *name;
    uint32_t name_length;
    uint32_t crc;
} module_symbol_version_t;

static int ranges_overlap(const void *a, uint64_t a_size,
                          const void *b, uint64_t b_size);

static uint16_t read_u16_le(const uint8_t *p) {
    return (uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8);
}

static uint32_t read_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t read_u64_le(const uint8_t *p) {
    return (uint64_t)read_u32_le(p) |
           ((uint64_t)read_u32_le(p + 4) << 32);
}

static int file_range_ok(uint64_t file_size, uint64_t offset,
                         uint64_t length) {
    return offset <= file_size && length <= file_size - offset;
}

static int read_section(const uint8_t *file, uint64_t file_size,
                        uint64_t section_table_offset,
                        uint16_t section_count, uint16_t index,
                        elf64_section_t *section) {
    uint64_t offset;
    const uint8_t *p;
    if (!file || !section || index >= section_count ||
        index > (UINT64_MAX - section_table_offset) / ELF64_SECTION_SIZE)
        return -1;
    offset = section_table_offset +
             (uint64_t)index * ELF64_SECTION_SIZE;
    if (!file_range_ok(file_size, offset, ELF64_SECTION_SIZE)) return -1;
    p = &file[offset];
    section->name = read_u32_le(p);
    section->type = read_u32_le(p + 4);
    section->flags = read_u64_le(p + 8);
    section->offset = read_u64_le(p + 24);
    section->size = read_u64_le(p + 32);
    section->link = read_u32_le(p + 40);
    section->info = read_u32_le(p + 44);
    section->alignment = read_u64_le(p + 48);
    section->entry_size = read_u64_le(p + 56);
    if (section->type != ELF_SHT_NOBITS &&
        !file_range_ok(file_size, section->offset, section->size))
        return -1;
    if (section->alignment > 1 &&
        (section->alignment & (section->alignment - 1U)) != 0)
        return -1;
    return 0;
}

static int add_aligned(uint32_t base, uint32_t cursor, uint64_t alignment,
                       uint32_t limit, uint32_t *aligned_out) {
    uint64_t absolute;
    uint64_t aligned;
    if (!aligned_out || alignment > UINT32_MAX ||
        (alignment > 1 && (alignment & (alignment - 1U)) != 0))
        return -1;
    if (alignment <= 1) {
        *aligned_out = cursor;
        return cursor <= limit ? 0 : -1;
    }
    absolute = (uint64_t)base + cursor;
    if (absolute > UINT64_MAX - (alignment - 1U)) return -1;
    aligned = (absolute + alignment - 1U) & ~(alignment - 1U);
    if (aligned < base || aligned - base > limit) return -1;
    *aligned_out = (uint32_t)(aligned - base);
    return 0;
}

static int byte_string_length(const uint8_t *bytes, uint64_t size,
                              uint32_t offset, uint32_t *length_out) {
    uint64_t cursor;
    if (!bytes || !length_out || offset >= size) return -1;
    for (cursor = offset; cursor < size; ++cursor) {
        if (bytes[cursor] == 0) {
            if (cursor - offset > UINT32_MAX) return -1;
            *length_out = (uint32_t)(cursor - offset);
            return 0;
        }
    }
    return -1;
}

static int bytes_equal(const uint8_t *a, const char *b, uint32_t length);

/* softnet_data.xmit.more is a GS-relative byte load. For PC32, RIP
 * points past the displacement and addend 0x76 selects byte +0x7a. */
static int softnet_data_gs_byte_read_valid(
    const uint8_t *file, uint64_t file_size, uint64_t section_table_offset,
    uint16_t section_count, uint32_t symbol_table_index,
    uint32_t symbol_index, const elf64_section_t *target,
    uint64_t field_offset, uint32_t relocation_type, int64_t addend) {
    elf64_section_t symbols, strings;
    const uint8_t *symbol, *instruction;
    uint32_t name_offset, name_length;
    uint8_t symbol_type;
    if (!file || !target || relocation_type != ELF_R_X86_64_PC32 ||
        !(target->flags & ELF_SHF_EXECINSTR) ||
        target->type != ELF_SHT_PROGBITS ||
        addend != 0x76 || field_offset < 3U ||
        field_offset > target->size || 4U > target->size - field_offset ||
        read_section(file, file_size, section_table_offset, section_count,
                     (uint16_t)symbol_table_index, &symbols) != 0 ||
        (symbols.type != ELF_SHT_SYMTAB && symbols.type != ELF_SHT_DYNSYM) ||
        symbols.entry_size != ELF64_SYMBOL_SIZE ||
        symbols.size % ELF64_SYMBOL_SIZE != 0U ||
        symbol_index >= symbols.size / ELF64_SYMBOL_SIZE ||
        symbols.link >= section_count ||
        read_section(file, file_size, section_table_offset, section_count,
                     (uint16_t)symbols.link, &strings) != 0 ||
        strings.type != ELF_SHT_STRTAB)
        return 0;
    symbol = &file[symbols.offset +
                   (uint64_t)symbol_index * ELF64_SYMBOL_SIZE];
    name_offset = read_u32_le(symbol);
    symbol_type = (uint8_t)(symbol[4] & 0x0fU);
    if (symbol_type != ELF_STT_NOTYPE ||
        byte_string_length(&file[strings.offset], strings.size,
                           name_offset, &name_length) != 0 ||
        name_length != sizeof("softnet_data") - 1U ||
        !bytes_equal(&file[strings.offset + name_offset],
                     "softnet_data", name_length))
        return 0;
    instruction = &file[target->offset + field_offset - 3U];
    return instruction[0] == 0x65U && instruction[1] == 0x8aU &&
           instruction[2] == 0x05U &&
           read_u32_le(instruction + 3U) == 0U &&
           (uint64_t)(addend + 4) == 0x7aU;
}

/* Validate the pinned e1000 addl and the inc/dec and MOV forms used
 * by e1000e. PC32 addends include the distance to the end of the
 * instruction. Only preempt_count@8 and cpu_number@12 are supported. */
static int pcpu_hot_gs_relocation_valid(
    const uint8_t *file, uint64_t file_size, uint64_t section_table_offset,
    uint16_t section_count, uint32_t symbol_table_index,
    uint32_t symbol_index, const elf64_section_t *target,
    uint64_t field_offset, uint32_t relocation_type, int64_t addend,
    uint32_t *access_kind_out) {
    elf64_section_t symbols, strings;
    const uint8_t *symbol, *instruction;
    uint32_t name_offset, name_length;
    uint8_t symbol_type;
    uint32_t kind;
    if (!file || !target || !access_kind_out ||
        relocation_type != ELF_R_X86_64_PC32 ||
        !(target->flags & ELF_SHF_EXECINSTR) ||
        target->type != ELF_SHT_PROGBITS ||
        field_offset < 3U || field_offset > target->size ||
        4U > target->size - field_offset ||
        read_section(file, file_size, section_table_offset, section_count,
                     (uint16_t)symbol_table_index, &symbols) != 0 ||
        (symbols.type != ELF_SHT_SYMTAB && symbols.type != ELF_SHT_DYNSYM) ||
        symbols.entry_size != ELF64_SYMBOL_SIZE ||
        symbols.size % ELF64_SYMBOL_SIZE != 0U ||
        symbol_index >= symbols.size / ELF64_SYMBOL_SIZE ||
        symbols.link >= section_count ||
        read_section(file, file_size, section_table_offset, section_count,
                     (uint16_t)symbols.link, &strings) != 0 ||
        strings.type != ELF_SHT_STRTAB)
        return 0;
    symbol = &file[symbols.offset +
                   (uint64_t)symbol_index * ELF64_SYMBOL_SIZE];
    name_offset = read_u32_le(symbol);
    symbol_type = (uint8_t)(symbol[4] & 0x0fU);
    if (symbol_type != ELF_STT_NOTYPE ||
        byte_string_length(&file[strings.offset], strings.size,
                           name_offset, &name_length) != 0 ||
        name_length != sizeof("pcpu_hot") - 1U ||
        !bytes_equal(&file[strings.offset + name_offset],
                     "pcpu_hot", name_length))
        return 0;
    instruction = &file[target->offset + field_offset - 3U];
    if (field_offset == 0x7202U && addend == 0 &&
        8U <= target->size - field_offset &&
        instruction[0] == 0x65U && instruction[1] == 0x81U &&
        instruction[2] == 0x05U &&
        read_u32_le(instruction + 3U) == 0U &&
        read_u32_le(instruction + 7U) == 0x200U) {
        kind = 1U;
    } else if (addend == 4 && instruction[0] == 0x65U &&
               instruction[1] == 0xffU &&
               (instruction[2] == 0x05U || instruction[2] == 0x0dU) &&
               read_u32_le(instruction + 3U) == 0U) {
        kind = 3U;
    } else if (addend == 8 && instruction[0] == 0x65U &&
               instruction[1] == 0x8bU &&
               (instruction[2] & 0xc7U) == 0x05U &&
               read_u32_le(instruction + 3U) == 0U) {
        kind = 3U;
    } else {
        return 0;
    }
    *access_kind_out = kind;
    return 1;
}

static int section_name(const uint8_t *file, uint64_t file_size,
                        uint64_t table_offset, uint16_t section_count,
                        uint16_t string_index, uint16_t index,
                        const uint8_t **name_out, uint32_t *length_out) {
    elf64_section_t strings;
    elf64_section_t section;
    if (!name_out || !length_out ||
        read_section(file, file_size, table_offset, section_count,
                     string_index, &strings) != 0 ||
        strings.type != ELF_SHT_STRTAB ||
        read_section(file, file_size, table_offset, section_count,
                     index, &section) != 0 ||
        byte_string_length(&file[strings.offset], strings.size,
                           section.name, length_out) != 0)
        return -1;
    *name_out = &file[strings.offset + section.name];
    return 0;
}

static int bytes_equal(const uint8_t *a, const char *b, uint32_t length);

static int bounded_alloc_note_metadata(
    const uint8_t *file, uint64_t file_size, uint64_t table_offset,
    uint16_t section_count, uint16_t names_index, uint16_t index) {
    static const char note_prefix[] = ".note.";
    elf64_section_t section;
    const uint8_t *name;
    uint32_t name_length;
    const uint8_t *payload;
    uint64_t cursor = 0;
    uint32_t records = 0;
    if (read_section(file, file_size, table_offset, section_count,
                     index, &section) != 0 ||
        section.type != ELF_SHT_NOTE || section.flags != ELF_SHF_ALLOC ||
        section.alignment != 4U || section.size < 16U ||
        section.size > ELF_ALLOC_NOTE_MAX_SIZE ||
        section_name(file, file_size, table_offset, section_count,
                     names_index, index, &name, &name_length) != 0 ||
        name_length <= sizeof(note_prefix) - 1U ||
        !bytes_equal(name, note_prefix, sizeof(note_prefix) - 1U))
        return -1;
    payload = &file[section.offset];
    while (cursor < section.size) {
        uint32_t namesz;
        uint32_t descsz;
        uint64_t name_end;
        uint64_t desc_start;
        uint64_t desc_end;
        uint64_t note_end;
        if (section.size - cursor < 12U || records >= 64U) return -1;
        namesz = read_u32_le(payload + cursor);
        descsz = read_u32_le(payload + cursor + 4U);
        name_end = cursor + 12U + namesz;
        desc_start = (name_end + 3U) & ~3ULL;
        desc_end = desc_start + descsz;
        note_end = (desc_end + 3U) & ~3ULL;
        if (namesz < 2U || namesz > 64U || descsz > 1024U ||
            name_end > section.size || desc_start > section.size ||
            desc_end > section.size || note_end > section.size ||
            payload[name_end - 1U] != 0)
            return -1;
        for (uint64_t i = cursor + 12U; i + 1U < name_end; ++i)
            if (payload[i] < 0x21U || payload[i] > 0x7EU) return -1;
        for (uint64_t i = name_end; i < desc_start; ++i)
            if (payload[i] != 0) return -1;
        for (uint64_t i = desc_end; i < note_end; ++i)
            if (payload[i] != 0) return -1;
        cursor = note_end;
        ++records;
    }
    return records != 0U && cursor == section.size ? 0 : -1;
}

/* Allocated note metadata may be dropped only when neither a relocation
 * target nor an ELF symbol refers to it. It is never copied into guest memory. */
static int validate_unreferenced_alloc_notes(
    const uint8_t *file, uint64_t file_size, uint64_t table_offset,
    uint16_t section_count, uint16_t names_index) {
    for (uint16_t i = 0; i < section_count; ++i) {
        elf64_section_t section;
        if (read_section(file, file_size, table_offset, section_count,
                         i, &section) != 0)
            return -1;
        if ((section.flags & ELF_SHF_ALLOC) &&
            section.type == ELF_SHT_NOTE &&
            bounded_alloc_note_metadata(
                file, file_size, table_offset, section_count,
                names_index, i) != 0)
            return -1;
        if (section.type == ELF_SHT_REL || section.type == ELF_SHT_RELA) {
            elf64_section_t target;
            if (section.info >= section_count ||
                read_section(file, file_size, table_offset, section_count,
                             (uint16_t)section.info, &target) != 0)
                return -1;
            if ((target.flags & ELF_SHF_ALLOC) &&
                target.type == ELF_SHT_NOTE)
                return -1;
            if (section.type == ELF_SHT_RELA &&
                (target.flags & ELF_SHF_ALLOC)) {
                elf64_section_t symbols;
                uint64_t symbol_count;
                if (section.entry_size != ELF64_RELA_SIZE ||
                    section.size % ELF64_RELA_SIZE != 0 ||
                    section.link >= section_count ||
                    read_section(file, file_size, table_offset,
                                 section_count, (uint16_t)section.link,
                                 &symbols) != 0 ||
                    (symbols.type != ELF_SHT_SYMTAB &&
                     symbols.type != ELF_SHT_DYNSYM) ||
                    symbols.entry_size != ELF64_SYMBOL_SIZE ||
                    symbols.size % ELF64_SYMBOL_SIZE != 0)
                    return -1;
                symbol_count = symbols.size / ELF64_SYMBOL_SIZE;
                /* A symbol-table definition alone is not a reference. Only
                 * symbols selected by an active relocation are considered;
                 * this permits unreferenced STT_SECTION symbols in notes. */
                for (uint64_t offset = 0; offset < section.size;
                     offset += ELF64_RELA_SIZE) {
                    uint32_t symbol_index = (uint32_t)(
                        read_u64_le(&file[section.offset + offset + 8U]) >> 32);
                    uint16_t symbol_section;
                    elf64_section_t referenced;
                    if (symbol_index >= symbol_count) return -1;
                    symbol_section = read_u16_le(
                        &file[symbols.offset +
                              (uint64_t)symbol_index * ELF64_SYMBOL_SIZE + 6U]);
                    if (symbol_section == ELF_SHN_UNDEF ||
                        symbol_section >= section_count ||
                        read_section(file, file_size, table_offset,
                                     section_count, symbol_section,
                                     &referenced) != 0)
                        continue;
                    if ((referenced.flags & ELF_SHF_ALLOC) &&
                        referenced.type == ELF_SHT_NOTE)
                        return -1;
                }
            }
        }
    }
    return 0;
}

static int bytes_equal(const uint8_t *a, const char *b, uint32_t length) {
    for (uint32_t i = 0; i < length; ++i)
        if (a[i] != (uint8_t)b[i]) return 0;
    return 1;
}

static int is_ftrace_consumer_symbol(const uint8_t *name, uint32_t length) {
    return (length >= sizeof("ftrace_") - 1U &&
            bytes_equal(name, "ftrace_", sizeof("ftrace_") - 1U)) ||
           (length >= sizeof("register_ftrace") - 1U &&
            bytes_equal(name, "register_ftrace",
                        sizeof("register_ftrace") - 1U)) ||
           (length >= sizeof("unregister_ftrace") - 1U &&
            bytes_equal(name, "unregister_ftrace",
                        sizeof("unregister_ftrace") - 1U));
}

static int expected_vermagic_length(const char *vermagic,
                                   uint32_t *length_out) {
    uint32_t length = 0;
    if (!vermagic || !length_out) return -1;
    while (length < DRIVER_COMPAT_ELF64_VERMAGIC_MAX && vermagic[length])
        ++length;
    if (length == 0 || length >= DRIVER_COMPAT_ELF64_VERMAGIC_MAX)
        return -1;
    *length_out = length;
    return 0;
}

static int module_license_is_gpl_compatible(const uint8_t *license,
                                            uint32_t license_length) {
    static const char *const gpl_licenses[] = {
        "GPL",
        "GPL v2",
        "GPL and additional rights",
        "Dual BSD/GPL",
        "Dual MIT/GPL",
        "Dual MPL/GPL",
    };
    for (uint32_t i = 0;
         i < sizeof(gpl_licenses) / sizeof(gpl_licenses[0]); ++i) {
        uint32_t length = 0;
        while (gpl_licenses[i][length]) ++length;
        if (length == license_length &&
            bytes_equal(license, gpl_licenses[i], length))
            return 1;
    }
    return 0;
}

static int parse_module_metadata(const uint8_t *file, uint64_t file_size,
                                 uint64_t section_table_offset,
                                 uint16_t section_count,
                                 uint16_t section_names_index,
                                 const char *expected,
                                 uint32_t expected_length,
                                 driver_compat_elf64_module_metadata_t
                                     *metadata) {
    static const char modinfo_name[] = ".modinfo";
    static const char vermagic_key[] = "vermagic=";
    static const char license_key[] = "license=";
    static const char version_key[] = "version=";
    static const char import_ns_key[] = "import_ns=";
    static const char module_ns_prefix[] = "module:";
    int found_vermagic = 0;
    int found_license = 0;
    int found_version = 0;
    int gpl_compatible = 1;
    if (!metadata) return -1;
    metadata->gpl_compatible = 0;
    metadata->imported_namespace_count = 0;
    metadata->module_version = 0;
    metadata->module_version_length = 0;
    metadata->has_module_version = 0;
    metadata->reserved = 0;
    for (uint16_t i = 0; i < section_count; ++i) {
        elf64_section_t section;
        const uint8_t *name;
        const uint8_t *contents;
        uint32_t name_length;
        uint64_t cursor = 0;
        if (read_section(file, file_size, section_table_offset,
                         section_count, i, &section) != 0 ||
            section_name(file, file_size, section_table_offset,
                         section_count, section_names_index, i,
                         &name, &name_length) != 0)
            return -1;
        if (name_length != sizeof(modinfo_name) - 1U ||
            !bytes_equal(name, modinfo_name, name_length))
            continue;
        if (section.type != ELF_SHT_PROGBITS)
            return -1;
        contents = &file[section.offset];
        while (cursor < section.size) {
            uint64_t end = cursor;
            uint64_t field_length;
            while (end < section.size && contents[end] != 0) ++end;
            if (end == section.size) return -1;
            if (end == cursor) {
                ++cursor;
                continue;
            }
            field_length = end - cursor;
            if (field_length >= sizeof(vermagic_key) - 1U &&
                bytes_equal(&contents[cursor], vermagic_key,
                            sizeof(vermagic_key) - 1U)) {
                uint64_t value_length = field_length -
                    (sizeof(vermagic_key) - 1U);
                if (value_length != expected_length ||
                    !bytes_equal(&contents[cursor + sizeof(vermagic_key) - 1U],
                                 expected, expected_length) || found_vermagic)
                    return -1;
                found_vermagic = 1;
            } else if (field_length >= sizeof(license_key) - 1U &&
                       bytes_equal(&contents[cursor], license_key,
                                   sizeof(license_key) - 1U)) {
                uint64_t value_length = field_length -
                    (sizeof(license_key) - 1U);
                const uint8_t *value =
                    &contents[cursor + sizeof(license_key) - 1U];
                if (value_length == 0 || value_length > UINT32_MAX)
                    return -1;
                for (uint64_t j = 0; j < value_length; ++j)
                    if (value[j] < 0x20U || value[j] > 0x7EU)
                        return -1;
                if (!module_license_is_gpl_compatible(
                        value, (uint32_t)value_length))
                    gpl_compatible = 0;
                found_license = 1;
            } else if (field_length >= sizeof(version_key) - 1U &&
                       bytes_equal(&contents[cursor], version_key,
                                   sizeof(version_key) - 1U)) {
                uint64_t value_length = field_length -
                    (sizeof(version_key) - 1U);
                const uint8_t *value =
                    &contents[cursor + sizeof(version_key) - 1U];
                if (found_version || value_length == 0 ||
                    value_length >= DRIVER_COMPAT_ELF64_MODULE_VERSION_MAX ||
                    value_length > UINT32_MAX)
                    return -1;
                for (uint64_t j = 0; j < value_length; ++j)
                    if (value[j] < 0x20U || value[j] > 0x7EU)
                        return -1;
                metadata->module_version = (const char *)value;
                metadata->module_version_length = (uint32_t)value_length;
                metadata->has_module_version = 1U;
                found_version = 1;
            } else if (field_length >= sizeof(import_ns_key) - 1U &&
                       bytes_equal(&contents[cursor], import_ns_key,
                                   sizeof(import_ns_key) - 1U)) {
                uint64_t value_length = field_length -
                    (sizeof(import_ns_key) - 1U);
                const uint8_t *value =
                    &contents[cursor + sizeof(import_ns_key) - 1U];
                uint32_t namespace_count =
                    metadata->imported_namespace_count;
                if (value_length == 0 ||
                    value_length >= DRIVER_COMPAT_ELF64_NAMESPACE_NAME_MAX ||
                    value_length > UINT32_MAX ||
                    (value_length >= sizeof(module_ns_prefix) - 1U &&
                     bytes_equal(value, module_ns_prefix,
                                 sizeof(module_ns_prefix) - 1U)) ||
                    namespace_count >=
                        DRIVER_COMPAT_ELF64_IMPORT_NAMESPACE_MAX)
                    return -1;
                for (uint64_t j = 0; j < value_length; ++j)
                    if (value[j] < 0x21U || value[j] > 0x7EU)
                        return -1;
                for (uint32_t j = 0; j < namespace_count; ++j) {
                    const driver_compat_elf64_string_view_t *previous =
                        &metadata->imported_namespaces[j];
                    if (previous->name_length == value_length &&
                        bytes_equal(value, previous->name,
                                    previous->name_length))
                        return -1;
                }
                metadata->imported_namespaces[namespace_count].name =
                    (const char *)value;
                metadata->imported_namespaces[namespace_count].name_length =
                    (uint32_t)value_length;
                metadata->imported_namespace_count = namespace_count + 1U;
            }
            cursor = end + 1U;
        }
    }
    if (!found_vermagic || !found_license) return -1;
    metadata->gpl_compatible = (uint32_t)gpl_compatible;
    return 0;
}

static int vermagic_has_token(const char *vermagic, uint32_t length,
                              const char *token, uint32_t token_length) {
    uint32_t cursor = 0;
    if (!vermagic || !token || !token_length) return 0;
    while (cursor < length) {
        uint32_t start;
        while (cursor < length && vermagic[cursor] == ' ') ++cursor;
        start = cursor;
        while (cursor < length && vermagic[cursor] != ' ') ++cursor;
        if (cursor - start == token_length) {
            uint32_t i;
            for (i = 0; i < token_length; ++i)
                if (vermagic[start + i] != token[i]) break;
            if (i == token_length) return 1;
        }
    }
    return 0;
}

static int compare_version_names(const char *left, uint32_t left_length,
                                 const char *right, uint32_t right_length) {
    uint32_t common = left_length < right_length ? left_length : right_length;
    for (uint32_t i = 0; i < common; ++i) {
        uint8_t a = (uint8_t)left[i];
        uint8_t b = (uint8_t)right[i];
        if (a < b) return -1;
        if (a > b) return 1;
    }
    if (left_length < right_length) return -1;
    if (left_length > right_length) return 1;
    return 0;
}

static int append_module_symbol_version(
    module_symbol_version_t *versions, uint32_t *count,
    const char *name, uint32_t name_length, uint32_t crc) {
    if (!versions || !count || !name || !name_length ||
        name_length >= DRIVER_COMPAT_ELF64_SYMBOL_NAME_MAX ||
        *count >= DRIVER_COMPAT_ELF64_VERSION_MAX)
        return -1;
    for (uint32_t i = 0; i < name_length; ++i)
        if (name[i] == '\0') return -1;
    for (uint32_t i = 0; i < *count; ++i)
        if (compare_version_names(versions[i].name,
                                  versions[i].name_length,
                                  name, name_length) == 0)
            return -1;
    versions[*count].name = name;
    versions[*count].name_length = name_length;
    versions[*count].crc = crc;
    ++*count;
    return 0;
}

static int find_module_symbol_crc(const module_symbol_version_t *versions,
                                  uint32_t version_count, const char *name,
                                  uint32_t name_length, uint32_t *crc_out) {
    uint32_t low = 0;
    uint32_t high = version_count;
    if ((!versions && version_count) || !name || !name_length || !crc_out)
        return -1;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2U;
        int comparison = compare_version_names(
            name, name_length, versions[middle].name,
            versions[middle].name_length);
        if (comparison == 0) {
            *crc_out = versions[middle].crc;
            return 0;
        }
        if (comparison < 0) high = middle;
        else low = middle + 1U;
    }
    return -1;
}

static int validate_versioned_symbol_crc(
    driver_compat_elf64_symbol_crc_validator_t validate_symbol_crc,
    void *resolver_context, const module_symbol_version_t *versions,
    uint32_t version_count, const char *name, uint32_t name_length) {
    uint32_t module_crc;
    if (!validate_symbol_crc ||
        find_module_symbol_crc(versions, version_count, name, name_length,
                               &module_crc) != 0)
        return -1;
    return validate_symbol_crc(resolver_context, name, name_length,
                               module_crc);
}

static int collect_asm_module_symbol_versions(
    const uint8_t *file, const elf64_section_t *section,
    module_symbol_version_t *versions, uint32_t *version_count) {
    uint64_t cursor = 0;
    uint32_t initial_count;
    if (!file || !section || !versions || !version_count ||
        section->type != ELF_SHT_PROGBITS || section->size == 0 ||
        section->alignment > 32U)
        return -1;
    initial_count = *version_count;
    while (cursor < section->size) {
        uint32_t record_size;
        uint32_t crc;
        uint32_t name_length;
        uint64_t name_start;
        uint64_t name_end;
        uint64_t record_end;
        if (section->size - cursor < section->alignment &&
            section->size - cursor != 0U) {
            int zero_padding = 1;
            for (uint64_t i = cursor; i < section->size; ++i)
                if (file[section->offset + i] != 0) zero_padding = 0;
            if (zero_padding) {
                cursor = section->size;
                break;
            }
        }
        if (section->size - cursor < 12U ||
            *version_count >= DRIVER_COMPAT_ELF64_VERSION_MAX)
            return -1;
        record_size = read_u32_le(&file[section->offset + cursor]);
        crc = read_u32_le(&file[section->offset + cursor + 4U]);
        record_end = cursor + record_size;
        name_start = cursor + 8U;
        if (record_size < 12U || (record_size & 3U) != 0U ||
            record_end > section->size ||
            byte_string_length(&file[section->offset], record_end,
                               (uint32_t)name_start, &name_length) != 0 ||
            name_length == 0U ||
            name_length >= DRIVER_COMPAT_ELF64_SYMBOL_NAME_MAX)
            return -1;
        name_end = name_start + name_length + 1U;
        if (((name_end + 3U) & ~3ULL) != record_end) return -1;
        for (uint64_t i = name_end; i < record_end; ++i)
            if (file[section->offset + i] != 0) return -1;
        if (append_module_symbol_version(
                versions, version_count,
                (const char *)&file[section->offset + name_start],
                name_length, crc) != 0)
            return -1;
        cursor = record_end;
    }
    return cursor == section->size && *version_count > initial_count ? 0 : -1;
}

static int collect_module_symbol_versions(
    const uint8_t *file, uint64_t file_size,
    uint64_t section_table_offset, uint16_t section_count,
    uint16_t section_names_index,
    const char *expected_vermagic,
    module_symbol_version_t *versions, uint32_t *version_count_out) {
    static const char modversions_token[] = "modversions";
    static const char basic_name[] = "__versions";
    static const char extended_names_name[] = "__version_ext_names";
    static const char extended_crcs_name[] = "__version_ext_crcs";
    elf64_section_t basic = {0};
    elf64_section_t extended_names = {0};
    elf64_section_t extended_crcs = {0};
    uint32_t expected_length;
    uint32_t version_count = 0;
    int has_basic = 0;
    int has_extended_names = 0;
    int has_extended_crcs = 0;
    if (!file || !expected_vermagic || !versions ||
        !version_count_out ||
        expected_vermagic_length(expected_vermagic, &expected_length) != 0)
        return -1;

    for (uint16_t i = 0; i < section_count; ++i) {
        elf64_section_t section;
        const uint8_t *name;
        uint32_t name_length;
        if (read_section(file, file_size, section_table_offset,
                         section_count, i, &section) != 0 ||
            section_name(file, file_size, section_table_offset,
                         section_count, section_names_index, i,
                         &name, &name_length) != 0)
            return -1;
        if (name_length == sizeof(basic_name) - 1U &&
            bytes_equal(name, basic_name, name_length)) {
            if (has_basic) return -1;
            basic = section;
            has_basic = 1;
        } else if (name_length == sizeof(extended_names_name) - 1U &&
                   bytes_equal(name, extended_names_name, name_length)) {
            if (has_extended_names) return -1;
            extended_names = section;
            has_extended_names = 1;
        } else if (name_length == sizeof(extended_crcs_name) - 1U &&
                   bytes_equal(name, extended_crcs_name, name_length)) {
            if (has_extended_crcs) return -1;
            extended_crcs = section;
            has_extended_crcs = 1;
        }
    }

    int requires_versions = vermagic_has_token(
        expected_vermagic, expected_length, modversions_token,
        sizeof(modversions_token) - 1U);
    if (!requires_versions) {
        if (has_basic || has_extended_names || has_extended_crcs) return -1;
        *version_count_out = 0;
        return 0;
    }
    if ((has_basic && (has_extended_names || has_extended_crcs)) ||
        (!has_basic && (!has_extended_names || !has_extended_crcs)))
        return -1;

    if (has_basic) {
        int basic_valid = basic.type == ELF_SHT_PROGBITS &&
            basic.size % ELF64_BASIC_VERSION_ENTRY_SIZE == 0;
        uint32_t basic_count = basic_valid
            ? (uint32_t)(basic.size / ELF64_BASIC_VERSION_ENTRY_SIZE) : 0U;
        if (basic_count == 0U ||
            basic_count > DRIVER_COMPAT_ELF64_VERSION_MAX)
            basic_valid = 0;
        if (basic_valid) {
            module_symbol_version_t basic_versions[
                DRIVER_COMPAT_ELF64_VERSION_MAX];
            uint32_t parsed_count = 0U;
            for (uint32_t i = 0; i < basic_count; ++i) {
                uint64_t offset = basic.offset +
                    (uint64_t)i * ELF64_BASIC_VERSION_ENTRY_SIZE;
                uint64_t wide_crc = read_u64_le(&file[offset]);
                const uint8_t *name = &file[offset + 8U];
                uint32_t name_length;
                if (wide_crc > UINT32_MAX ||
                    byte_string_length(name, ELF64_BASIC_VERSION_NAME_SIZE,
                                       0, &name_length) != 0 ||
                    name_length == 0U) {
                    basic_valid = 0;
                    break;
                }
                for (uint32_t padding = name_length + 1U;
                     padding < ELF64_BASIC_VERSION_NAME_SIZE; ++padding)
                    if (name[padding] != 0) basic_valid = 0;
                if (!basic_valid || append_module_symbol_version(
                        basic_versions, &parsed_count, (const char *)name,
                        name_length, (uint32_t)wide_crc) != 0) {
                    basic_valid = 0;
                    break;
                }
            }
            if (basic_valid) {
                for (uint32_t i = 0; i < parsed_count; ++i)
                    versions[version_count++] = basic_versions[i];
            }
        }
        if (!basic_valid && collect_asm_module_symbol_versions(
                file, &basic, versions, &version_count) != 0)
            return -1;
    } else {
        uint64_t crc_count;
        uint64_t name_cursor = 0;
        if (extended_names.type != ELF_SHT_PROGBITS ||
            extended_crcs.type != ELF_SHT_PROGBITS ||
            extended_crcs.size % sizeof(uint32_t) != 0)
            return -1;
        crc_count = extended_crcs.size / sizeof(uint32_t);
        if (crc_count == 0 ||
            crc_count > DRIVER_COMPAT_ELF64_VERSION_MAX)
            return -1;
        for (uint32_t i = 0; i < (uint32_t)crc_count; ++i) {
            uint32_t name_length;
            const uint8_t *name;
            if (name_cursor >= extended_names.size ||
                byte_string_length(&file[extended_names.offset],
                                   extended_names.size,
                                   (uint32_t)name_cursor,
                                   &name_length) != 0 ||
                name_length == 0 ||
                name_length >= DRIVER_COMPAT_ELF64_SYMBOL_NAME_MAX)
                return -1;
            name = &file[extended_names.offset + name_cursor];
            if (append_module_symbol_version(
                    versions, &version_count, (const char *)name,
                    name_length,
                    read_u32_le(&file[extended_crcs.offset +
                                      (uint64_t)i * sizeof(uint32_t)])) != 0)
                return -1;
            name_cursor += (uint64_t)name_length + 1U;
        }
        if (name_cursor != extended_names.size) return -1;
    }

    /* Version records are bounded and unique; sort them for import lookup. */
    for (uint32_t i = 1; i < version_count; ++i) {
        module_symbol_version_t value = versions[i];
        uint32_t j = i;
        while (j && compare_version_names(
                        versions[j - 1U].name,
                        versions[j - 1U].name_length,
                        value.name, value.name_length) > 0) {
            versions[j] = versions[j - 1U];
            --j;
        }
        versions[j] = value;
    }
    *version_count_out = version_count;
    return 0;
}

static int is_data_section_type(uint32_t type) {
    return type == ELF_SHT_PROGBITS || type == ELF_SHT_NOBITS;
}

static int is_relro_section_name(const uint8_t *name, uint32_t length) {
    static const char relro[] = ".data.rel.ro";
    uint32_t prefix = (uint32_t)(sizeof(relro) - 1U);
    return length >= prefix && bytes_equal(name, relro, prefix) &&
           (length == prefix || name[prefix] == '.');
}

/* Linux module percpu sections are addressed relative to the guest GS base.
 * The module ABI defines one allocated .data..percpu section; similarly
 * prefixed vendor sections have no verified layout here and remain rejected. */
static int linux_percpu_section_name_kind(const uint8_t *name,
                                          uint32_t length) {
    static const uint8_t prefix[] = ".data..percpu";
    const uint32_t prefix_length = sizeof(prefix) - 1U;
    if (!name || length < prefix_length) return 0;
    for (uint32_t i = 0; i < prefix_length; ++i)
        if (name[i] != prefix[i]) return 0;
    if (length == prefix_length) return 1;
    return name[prefix_length] == '.' ? -1 : 0;
}

static uint32_t section_guest_base(uint8_t region, uint32_t section_offset,
                                   uint32_t code_size,
                                   uint32_t percpu_base_offset) {
    if (region == ELF_REGION_PERCPU)
        return section_offset - percpu_base_offset;
    return region == ELF_REGION_CODE ? section_offset
                                     : code_size + section_offset;
}

static int add_signed(uint64_t value, int64_t addend, int64_t *result_out) {
    uint64_t magnitude;
    if (!result_out || value > INT64_MAX) return -1;
    if (addend >= 0) {
        if (value > (uint64_t)INT64_MAX - (uint64_t)addend) return -1;
        *result_out = (int64_t)(value + (uint64_t)addend);
        return 0;
    }
    magnitude = (uint64_t)(-(addend + 1)) + 1U;
    if (value >= magnitude) {
        *result_out = (int64_t)(value - magnitude);
        return 0;
    }
    magnitude -= value;
    if (magnitude > (1ULL << 63)) return -1;
    *result_out = magnitude == (1ULL << 63)
        ? INT64_MIN : -(int64_t)magnitude;
    return 0;
}

static int64_t signed_u64(uint64_t value) {
    if ((value >> 63) == 0) return (int64_t)value;
    return -1 - (int64_t)(~value);
}

/* Linux's retpoline indirect-call thunks are compiler ABI intrinsics for each
 * x86-64 general register. The loader supplies the matching guest jmp *reg
 * stub and lets the DBT validate the actual indirect target. */
static int x86_indirect_thunk_register(const uint8_t *name, uint32_t length) {
    static const char *const suffixes[ELF_GUEST_INDIRECT_THUNK_COUNT] = {
        "rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
        "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15",
    };
    const uint32_t prefix_length =
        (uint32_t)(sizeof("__x86_indirect_thunk_") - 1U);
    if (!name || length <= prefix_length ||
        !bytes_equal(name, "__x86_indirect_thunk_", prefix_length))
        return -1;
    for (uint32_t i = 0; i < ELF_GUEST_INDIRECT_THUNK_COUNT; ++i) {
        const char *suffix = suffixes[i];
        uint32_t suffix_length = 0U;
        while (suffix[suffix_length]) ++suffix_length;
        if (length == prefix_length + suffix_length &&
            bytes_equal(name + prefix_length, suffix, suffix_length))
            return (int)i;
    }
    return -1;
}

static int resolve_undefined_symbol(
    const uint8_t *file, uint64_t file_size, uint64_t section_table_offset,
    uint16_t section_count, uint16_t symbol_table_index,
    uint32_t symbol_index,
    driver_compat_elf64_import_resolver_t resolver,
    driver_compat_elf64_symbol_crc_validator_t validate_symbol_crc,
    void *resolver_context, const module_symbol_version_t *module_versions,
    uint32_t module_version_count, int requires_module_versions,
    const driver_compat_elf64_module_metadata_t *module_metadata,
    driver_compat_elf64_percpu_resolver_t resolve_percpu,
    driver_compat_elf64_kernel_data_resolver_t resolve_kernel_data,
    const driver_compat_elf64_link_options_t *link,
    uint32_t *shim_id_out, uint32_t *percpu_offset_out,
    uint32_t *kernel_data_slot_out, uint64_t *kernel_data_value_out,
    uint32_t *resolution_kind_out) {
    elf64_section_t symbol_table;
    elf64_section_t strings;
    uint64_t symbol_count;
    uint64_t symbol_offset;
    const uint8_t *symbol;
    uint32_t name_offset;
    uint32_t name_length;
    uint16_t section_index;
    uint8_t binding;
    uint8_t type;
    uint32_t shim_id = DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID;
    int resolver_result = -1;
    int resolver_denied = 0;
    if (!shim_id_out || !percpu_offset_out || !kernel_data_slot_out ||
        !kernel_data_value_out || !resolution_kind_out ||
        !module_metadata ||
        read_section(file, file_size, section_table_offset, section_count,
                     symbol_table_index, &symbol_table) != 0 ||
        (symbol_table.type != ELF_SHT_SYMTAB &&
         symbol_table.type != ELF_SHT_DYNSYM) ||
        symbol_table.entry_size != ELF64_SYMBOL_SIZE ||
        symbol_table.size % ELF64_SYMBOL_SIZE != 0 ||
        symbol_table.link >= section_count ||
        read_section(file, file_size, section_table_offset, section_count,
                     (uint16_t)symbol_table.link, &strings) != 0 ||
        strings.type != ELF_SHT_STRTAB)
        return -1;
    symbol_count = symbol_table.size / ELF64_SYMBOL_SIZE;
    if (symbol_index >= symbol_count ||
        symbol_index > (UINT64_MAX - symbol_table.offset) /
                           ELF64_SYMBOL_SIZE)
        return -1;
    symbol_offset = symbol_table.offset +
                    (uint64_t)symbol_index * ELF64_SYMBOL_SIZE;
    if (!file_range_ok(file_size, symbol_offset, ELF64_SYMBOL_SIZE))
        return -1;
    symbol = &file[symbol_offset];
    section_index = read_u16_le(symbol + 6);
    *shim_id_out = DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID;
    *percpu_offset_out = 0U;
    *kernel_data_slot_out = UINT32_MAX;
    *kernel_data_value_out = 0U;
    *resolution_kind_out = ELF_IMPORT_UNRESOLVED;
    if (symbol_index == 0 || section_index != ELF_SHN_UNDEF) return 0;

    /* Undefined ELF symbols are resolved from the kernel/shim export surface.
     * Hidden, protected, and internal visibility cannot bind to an external
     * provider; resolving one by name would silently change ELF semantics. */
    if ((symbol[5] & 0x03U) != 0U) return -1;

    type = (uint8_t)(symbol[4] & 0x0FU);
    binding = (uint8_t)(symbol[4] >> 4);
    if (binding != ELF_STB_GLOBAL && binding != ELF_STB_WEAK) return -1;
    if (type != ELF_STT_NOTYPE && type != ELF_STT_FUNC &&
        type != ELF_STT_OBJECT)
        return -1;
    name_offset = read_u32_le(symbol);
    if (byte_string_length(&file[strings.offset], strings.size,
                           name_offset, &name_length) != 0)
        return -1;
    if (!name_length) return -1;
    if (type == ELF_STT_FUNC || type == ELF_STT_NOTYPE) {
        const uint8_t *import_name = &file[strings.offset + name_offset];
        int thunk_register =
            x86_indirect_thunk_register(import_name, name_length);
        if (thunk_register >= 0) {
            if (requires_module_versions && validate_versioned_symbol_crc(
                    validate_symbol_crc, resolver_context, module_versions,
                    module_version_count, (const char *)import_name,
                    name_length) != 0)
                return -1;
            *shim_id_out = (uint32_t)thunk_register;
            *resolution_kind_out = ELF_IMPORT_GUEST_INDIRECT;
            return 0;
        }
    }
    /* This OS has no ftrace callback service. Never let a future Module.symvers
     * allowlist turn tracer registration into an ordinary guest hostcall. */
    if (is_ftrace_consumer_symbol(&file[strings.offset + name_offset],
                                  name_length))
        return -1;
    if ((type == ELF_STT_FUNC || type == ELF_STT_NOTYPE) &&
        ((name_length == sizeof("__x86_return_thunk") - 1U &&
          bytes_equal(&file[strings.offset + name_offset],
                      "__x86_return_thunk", name_length)) ||
         (name_length == sizeof("__fentry__") - 1U &&
          bytes_equal(&file[strings.offset + name_offset],
                      "__fentry__", name_length)))) {
        int is_fentry = name_length == sizeof("__fentry__") - 1U;
        /* Linux's x86 return thunk is a compiler ABI intrinsic. For a
         * explicit no-consumer runner profile, __fentry__ also maps to this
         * guest RET: no tracing callback exists in this OS, and synthetic
         * guest CPUID does not expose X86_FEATURE_CALL_DEPTH. The profile is
         * opt-in at build time, and both imports still require the exact
         * Module.symvers CRC. */
#if !defined(OS_LINUX_DRIVER_FENTRY_NO_CONSUMER) || \
    OS_LINUX_DRIVER_FENTRY_NO_CONSUMER != ELF_FTRACE_DISABLED
        if (is_fentry) return -1;
#endif
        if (is_fentry && !requires_module_versions) return -1;
        if (requires_module_versions && validate_versioned_symbol_crc(
                validate_symbol_crc, resolver_context, module_versions,
                module_version_count,
                (const char *)&file[strings.offset + name_offset],
                name_length) != 0)
            return -1;
        *resolution_kind_out = ELF_IMPORT_GUEST_RET;
        return 0;
    }
    if (link && link->resolve_symbol) {
        uint32_t address = 0;
        int result = link->resolve_symbol(
            link->context, (const char *)&file[strings.offset + name_offset],
            name_length, type, module_metadata, &address);
        if (result < 0 || result > DRIVER_COMPAT_ELF64_RESOLVE_ABSENT)
            return -1;
        if (result == 0) {
            if (!address || address >= DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX)
                return -1;
            *kernel_data_value_out = address;
            *resolution_kind_out = ELF_IMPORT_SHARED_DATA;
            goto resolved;
        }
    }
    if (type != ELF_STT_OBJECT && resolver) {
        resolver_result = resolver(
            resolver_context,
            (const char *)&file[strings.offset + name_offset],
            name_length, module_metadata, &shim_id);
        if (resolver_result == 0) {
            if (shim_id == DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID) return -1;
            *resolution_kind_out = ELF_IMPORT_HOSTCALL;
        } else if (resolver_result == DRIVER_COMPAT_ELF64_RESOLVE_ABSENT) {
            if (binding != ELF_STB_WEAK) return -1;
            *resolution_kind_out = ELF_IMPORT_UNRESOLVED_WEAK;
            return 0;
        } else if (resolver_result > 0) {
            return -1;
        } else {
            resolver_denied = 1;
        }
    }
    if (*resolution_kind_out == ELF_IMPORT_UNRESOLVED &&
        type != ELF_STT_FUNC && resolve_percpu) {
        int percpu_result = resolve_percpu(
            resolver_context,
            (const char *)&file[strings.offset + name_offset],
            name_length, module_metadata, percpu_offset_out);
        if (percpu_result == 0) {
            *resolution_kind_out = ELF_IMPORT_PERCPU;
        } else if (percpu_result == DRIVER_COMPAT_ELF64_RESOLVE_ABSENT) {
            if (binding != ELF_STB_WEAK || resolver_denied) return -1;
            *resolution_kind_out = ELF_IMPORT_UNRESOLVED_WEAK;
            return 0;
        } else if (percpu_result > 0) {
            return -1;
        } else {
            resolver_denied = 1;
        }
    }
    if (*resolution_kind_out == ELF_IMPORT_UNRESOLVED &&
        (type == ELF_STT_OBJECT || type == ELF_STT_NOTYPE) &&
        resolve_kernel_data) {
        int data_result = resolve_kernel_data(
            resolver_context,
            (const char *)&file[strings.offset + name_offset],
            name_length, module_metadata, kernel_data_slot_out,
            kernel_data_value_out);
        if (data_result == DRIVER_COMPAT_ELF64_RESOLVE_ABSENT) {
            if (binding != ELF_STB_WEAK || resolver_denied) return -1;
            *resolution_kind_out = ELF_IMPORT_UNRESOLVED_WEAK;
            return 0;
        }
        if (data_result != 0) {
            if (data_result > 0) return -1;
            resolver_denied = 1;
        } else {
            if (*kernel_data_slot_out ==
                DRIVER_COMPAT_ELF64_KERNEL_DATA_SHARED_ADDRESS &&
                type == ELF_STT_OBJECT && *kernel_data_value_out != 0U)
                *resolution_kind_out = ELF_IMPORT_SHARED_DATA;
            else if (*kernel_data_slot_out <
                     DRIVER_COMPAT_ELF64_KERNEL_DATA_SLOT_COUNT)
                *resolution_kind_out = ELF_IMPORT_KERNEL_DATA;
            else
                return -1;
        }
    }
    if (*resolution_kind_out == ELF_IMPORT_UNRESOLVED) {
        return -1;
    }
resolved:
    if (requires_module_versions && validate_versioned_symbol_crc(
            validate_symbol_crc, resolver_context, module_versions,
            module_version_count,
            (const char *)&file[strings.offset + name_offset],
            name_length) != 0)
        return -1;
    *shim_id_out = shim_id;
    return 0;
}

static int append_hostcall_id(uint32_t *ids, uint32_t *count,
                              uint32_t shim_id) {
    if (!ids || !count || shim_id == DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID)
        return -1;
    for (uint32_t i = 0; i < *count; ++i)
        if (ids[i] == shim_id) return 0;
    if (*count >= DRIVER_COMPAT_ELF64_IMPORT_MAX) return -1;
    ids[(*count)++] = shim_id;
    return 0;
}

static int kernel_param_ops_symbol(
    const uint8_t *file, uint64_t file_size, uint64_t section_table_offset,
    uint16_t section_count, uint16_t symbol_table_index,
    uint32_t symbol_index) {
    elf64_section_t symbols, strings;
    uint64_t count, offset;
    uint32_t name_index, name_length;
    const uint8_t *name;
    static const char int_name[] = "param_ops_int";
    static const char uint_name[] = "param_ops_uint";
    static const char array_name[] = "param_array_ops";
    if (read_section(file, file_size, section_table_offset, section_count,
                     symbol_table_index, &symbols) != 0 ||
        (symbols.type != ELF_SHT_SYMTAB && symbols.type != ELF_SHT_DYNSYM) ||
        symbols.entry_size != ELF64_SYMBOL_SIZE ||
        symbols.size % ELF64_SYMBOL_SIZE != 0 ||
        symbols.link >= section_count ||
        read_section(file, file_size, section_table_offset, section_count,
                     (uint16_t)symbols.link, &strings) != 0 ||
        strings.type != ELF_SHT_STRTAB)
        return -1;
    count = symbols.size / ELF64_SYMBOL_SIZE;
    if (symbol_index >= count ||
        symbol_index > (UINT64_MAX - symbols.offset) / ELF64_SYMBOL_SIZE)
        return -1;
    offset = symbols.offset + (uint64_t)symbol_index * ELF64_SYMBOL_SIZE;
    if (!file_range_ok(file_size, offset, ELF64_SYMBOL_SIZE)) return -1;
    name_index = read_u32_le(&file[offset]);
    if (byte_string_length(&file[strings.offset], strings.size,
                           name_index, &name_length) != 0)
        return -1;
    name = &file[strings.offset + name_index];
    return (name_length == sizeof(int_name) - 1U &&
            bytes_equal(name, int_name, name_length)) ||
           (name_length == sizeof(uint_name) - 1U &&
            bytes_equal(name, uint_name, name_length)) ||
           (name_length == sizeof(array_name) - 1U &&
            bytes_equal(name, array_name, name_length));
}

static int kernel_static_key_symbol(
    const uint8_t *file, uint64_t file_size, uint64_t section_table_offset,
    uint16_t section_count, uint16_t symbol_table_index,
    uint32_t symbol_index) {
    elf64_section_t symbols, strings;
    uint64_t count, offset;
    uint32_t name_index, name_length;
    const uint8_t *name;
    static const char hugetlb_name[] = "hugetlb_optimize_vmemmap_key";
    static const char devmap_name[] = "devmap_managed_key";
    if (read_section(file, file_size, section_table_offset, section_count,
                     symbol_table_index, &symbols) != 0 ||
        (symbols.type != ELF_SHT_SYMTAB && symbols.type != ELF_SHT_DYNSYM) ||
        symbols.entry_size != ELF64_SYMBOL_SIZE ||
        symbols.size % ELF64_SYMBOL_SIZE != 0 ||
        symbols.link >= section_count ||
        read_section(file, file_size, section_table_offset, section_count,
                     (uint16_t)symbols.link, &strings) != 0 ||
        strings.type != ELF_SHT_STRTAB)
        return -1;
    count = symbols.size / ELF64_SYMBOL_SIZE;
    if (symbol_index >= count ||
        symbol_index > (UINT64_MAX - symbols.offset) / ELF64_SYMBOL_SIZE)
        return -1;
    offset = symbols.offset + (uint64_t)symbol_index * ELF64_SYMBOL_SIZE;
    if (!file_range_ok(file_size, offset, ELF64_SYMBOL_SIZE)) return -1;
    name_index = read_u32_le(&file[offset]);
    if (byte_string_length(&file[strings.offset], strings.size,
                           name_index, &name_length) != 0)
        return -1;
    name = &file[strings.offset + name_index];
    return (name_length == sizeof(hugetlb_name) - 1U &&
            bytes_equal(name, hugetlb_name, name_length)) ||
           (name_length == sizeof(devmap_name) - 1U &&
            bytes_equal(name, devmap_name, name_length));
}

static int target_is_jump_table(
    const uint8_t *file, uint64_t file_size, uint64_t section_table_offset,
    uint16_t section_count, uint16_t section_index) {
    const uint8_t *name;
    uint32_t name_length;
    static const char expected_name[] = "__jump_table";
    if (file_size < 64U ||
        section_name(file, file_size, section_table_offset, section_count,
                     read_u16_le(file + 62U), section_index,
                     &name, &name_length) != 0)
        return -1;
    return name_length == sizeof(expected_name) - 1U &&
           bytes_equal(name, expected_name, name_length);
}

static int collect_hostcall_ids(
    const uint8_t *file, uint64_t file_size, uint64_t section_table_offset,
    uint16_t section_count, driver_compat_elf64_import_resolver_t resolver,
    driver_compat_elf64_symbol_crc_validator_t validate_symbol_crc,
    void *resolver_context, const module_symbol_version_t *module_versions,
    uint32_t module_version_count, int requires_module_versions,
    const driver_compat_elf64_module_metadata_t *module_metadata,
    driver_compat_elf64_percpu_resolver_t resolve_percpu,
    driver_compat_elf64_kernel_data_resolver_t resolve_kernel_data,
    const driver_compat_elf64_link_options_t *link,
    uint32_t kernel_percpu_size,
    uint32_t *hostcall_ids,
    uint32_t *hostcall_count_out, uint64_t *relocation_count_out,
    uint32_t *got_relocation_count_out, uint32_t *kernel_data_mask_out,
    uint32_t *return_thunk_required_out,
    uint64_t kernel_data_values_out[
        DRIVER_COMPAT_ELF64_KERNEL_DATA_SLOT_COUNT]) {
    uint32_t hostcall_count = 0;
    uint32_t got_relocation_count = 0;
    uint64_t relocation_count = 0;
    uint32_t kernel_data_mask = 0U;
    uint32_t return_thunk_required = 0U;
    uint64_t kernel_data_values[DRIVER_COMPAT_ELF64_KERNEL_DATA_SLOT_COUNT] =
        {0};
    for (uint16_t i = 0; i < section_count; ++i) {
        elf64_section_t relocations;
        elf64_section_t target;
        if (read_section(file, file_size, section_table_offset,
                         section_count, i, &relocations) != 0)
            return -1;
        if (relocations.type == ELF_SHT_REL) {
            if (relocations.info >= section_count ||
                (read_section(file, file_size, section_table_offset,
                              section_count, (uint16_t)relocations.info,
                              &target) != 0))
                return -1;
            if (target.flags & ELF_SHF_ALLOC) return -1;
            continue;
        }
        if (relocations.type != ELF_SHT_RELA) continue;
        if (relocations.info >= section_count ||
            relocations.link >= section_count ||
            read_section(file, file_size, section_table_offset, section_count,
                         (uint16_t)relocations.info, &target) != 0)
            return -1;
        if (!(target.flags & ELF_SHF_ALLOC)) continue;
        if (relocations.entry_size != ELF64_RELA_SIZE ||
            relocations.size % ELF64_RELA_SIZE != 0 ||
            relocations.size / ELF64_RELA_SIZE >
                DRIVER_COMPAT_ELF64_RELOCATION_MAX - relocation_count)
            return -1;
        relocation_count += relocations.size / ELF64_RELA_SIZE;
        for (uint64_t offset = 0; offset < relocations.size;
             offset += ELF64_RELA_SIZE) {
            const uint8_t *rela = &file[relocations.offset + offset];
            uint64_t relocation_info = read_u64_le(rela + 8);
            uint32_t symbol_index = (uint32_t)(relocation_info >> 32);
            uint32_t type = (uint32_t)relocation_info;
            uint64_t field_offset = read_u64_le(rela);
            int64_t addend = signed_u64(read_u64_le(rela + 16));
            uint32_t width;
            uint32_t shim_id;
            uint32_t percpu_offset;
            uint32_t kernel_data_slot;
            uint64_t kernel_data_value;
            uint32_t resolution_kind;
            int is_param_ops;
            int is_static_key;
            if (type == 0) continue;
            if (type == ELF_R_X86_64_64 ||
                type == ELF_R_X86_64_PC64)
                width = 8;
            else if (type == ELF_R_X86_64_PC32 ||
                     type == ELF_R_X86_64_PLT32 ||
                     type == ELF_R_X86_64_GOTPCREL ||
                     type == ELF_R_X86_64_GOTPCRELX ||
                     type == ELF_R_X86_64_REX_GOTPCRELX ||
                     type == ELF_R_X86_64_32 ||
                     type == ELF_R_X86_64_32S)
                width = 4;
            else
                return -1;
            if (type == ELF_R_X86_64_GOTPCREL ||
                type == ELF_R_X86_64_GOTPCRELX ||
                type == ELF_R_X86_64_REX_GOTPCRELX) {
                if (got_relocation_count == UINT32_MAX) return -1;
                ++got_relocation_count;
            }
            if (field_offset > target.size ||
                width > target.size - field_offset ||
                resolve_undefined_symbol(
                    file, file_size, section_table_offset, section_count,
                    (uint16_t)relocations.link, symbol_index, resolver,
                    validate_symbol_crc, resolver_context, module_versions,
                    module_version_count, requires_module_versions,
                    module_metadata, resolve_percpu, resolve_kernel_data, link,
                    &shim_id, &percpu_offset, &kernel_data_slot,
                    &kernel_data_value, &resolution_kind) != 0)
                return -1;
            is_param_ops = kernel_param_ops_symbol(
                file, file_size, section_table_offset, section_count,
                (uint16_t)relocations.link, symbol_index);
            if (is_param_ops < 0) return -1;
            if (is_param_ops &&
                (resolution_kind != ELF_IMPORT_KERNEL_DATA ||
                 type != ELF_R_X86_64_64 || addend != 0 ||
                 !(target.flags & ELF_SHF_ALLOC) ||
                 (target.flags & (ELF_SHF_WRITE | ELF_SHF_EXECINSTR))))
                return -1;
            is_static_key = kernel_static_key_symbol(
                file, file_size, section_table_offset, section_count,
                (uint16_t)relocations.link, symbol_index);
            if (is_static_key < 0) return -1;
            if (is_static_key &&
                (resolution_kind != ELF_IMPORT_KERNEL_DATA ||
                 type != ELF_R_X86_64_PC64 || addend != 2 ||
                 target.flags != (ELF_SHF_ALLOC | ELF_SHF_WRITE) ||
                 target_is_jump_table(file, file_size,
                                      section_table_offset, section_count,
                                      (uint16_t)relocations.info) != 1)) {
                return -1;
            }
            /* An absolute weak symbol has S=0. These PC-relative forms need
             * the final nonzero guest base in P, but this offline image
             * layout has only image-relative addresses. GOT-relative forms
             * remain valid because both the GOT slot and P share that base,
             * and the slot itself contains the null value. */
            if (resolution_kind == ELF_IMPORT_UNRESOLVED_WEAK &&
                (type == ELF_R_X86_64_PC32 ||
                 type == ELF_R_X86_64_PLT32 ||
                 type == ELF_R_X86_64_PC64))
                return -1;
            if (resolution_kind == ELF_IMPORT_PERCPU) {
                if (type == ELF_R_X86_64_32S &&
                    (target.flags & ELF_SHF_EXECINSTR)) {
                    /* Absolute GS-relative per-CPU references. */
                } else if (softnet_data_gs_byte_read_valid(
                               file, file_size, section_table_offset,
                               section_count, relocations.link, symbol_index,
                               &target, field_offset, type, addend)) {
                    if (percpu_offset >= kernel_percpu_size ||
                        0x7aU >= kernel_percpu_size - percpu_offset)
                        return -1;
                } else {
                    uint32_t access_kind = 0U;
                    if (!pcpu_hot_gs_relocation_valid(
                            file, file_size, section_table_offset,
                            section_count, relocations.link, symbol_index,
                            &target, field_offset, type, addend,
                            &access_kind))
                        return -1;
                    if (access_kind != 1U && access_kind != 3U) return -1;
                    uint32_t field = (access_kind == 1U || addend == 4)
                        ? 8U : 12U;
                    if (percpu_offset > kernel_percpu_size ||
                        field + 4U > kernel_percpu_size - percpu_offset)
                        return -1;
                }
            }
            if (resolution_kind == ELF_IMPORT_HOSTCALL &&
                append_hostcall_id(hostcall_ids, &hostcall_count,
                                   shim_id) != 0)
                return -1;
            if (resolution_kind == ELF_IMPORT_GUEST_INDIRECT &&
                (!(target.flags & ELF_SHF_EXECINSTR) ||
                 (type != ELF_R_X86_64_PC32 &&
                  type != ELF_R_X86_64_PLT32)))
                return -1;
            if (resolution_kind == ELF_IMPORT_GUEST_RET)
                return_thunk_required = 1U;
            if (resolution_kind == ELF_IMPORT_KERNEL_DATA) {
                uint32_t bit = 1U << kernel_data_slot;
                if ((kernel_data_mask & bit) &&
                    kernel_data_values[kernel_data_slot] !=
                        kernel_data_value)
                    return -1;
                kernel_data_mask |= bit;
                kernel_data_values[kernel_data_slot] = kernel_data_value;
            }
        }
    }
    *hostcall_count_out = hostcall_count;
    *relocation_count_out = relocation_count;
    *got_relocation_count_out = got_relocation_count;
    *kernel_data_mask_out = kernel_data_mask;
    *return_thunk_required_out = return_thunk_required;
    for (uint32_t i = 0;
         i < DRIVER_COMPAT_ELF64_KERNEL_DATA_SLOT_COUNT; ++i)
        kernel_data_values_out[i] = kernel_data_values[i];
    return 0;
}

static int symbol_guest_address(
    const uint8_t *file, uint64_t file_size, uint64_t section_table_offset,
    uint16_t section_count, const uint32_t *section_offsets,
    const uint8_t *section_regions, uint32_t code_size, uint32_t data_size,
    uint32_t percpu_base_offset,
    uint32_t hostcall_thunk_start, const uint32_t *hostcall_ids,
    uint32_t hostcall_count, uint32_t return_thunk_offset,
    uint32_t return_thunk_required,
    uint16_t symbol_table_index, uint32_t symbol_index,
    driver_compat_elf64_import_resolver_t resolver,
    driver_compat_elf64_percpu_resolver_t resolve_percpu,
    driver_compat_elf64_kernel_data_resolver_t resolve_kernel_data,
    const driver_compat_elf64_link_options_t *link,
    const uint32_t kernel_data_slot_offsets[
        DRIVER_COMPAT_ELF64_KERNEL_DATA_SLOT_COUNT],
    uint32_t kernel_percpu_size,
    driver_compat_elf64_symbol_crc_validator_t validate_symbol_crc,
    void *resolver_context,
    const module_symbol_version_t *module_versions,
    uint32_t module_version_count, int requires_module_versions,
    const driver_compat_elf64_module_metadata_t *module_metadata,
    uint8_t *shared_data_address_out, uint64_t *address_out) {
    elf64_section_t symbol_table;
    elf64_section_t strings;
    uint64_t symbol_count;
    uint64_t symbol_offset;
    const uint8_t *symbol;
    uint16_t section_index;
    uint8_t symbol_type;
    int is_shared = 0;
    uint64_t value;
    if (!address_out ||
        read_section(file, file_size, section_table_offset, section_count,
                     symbol_table_index, &symbol_table) != 0 ||
        (symbol_table.type != ELF_SHT_SYMTAB &&
         symbol_table.type != ELF_SHT_DYNSYM) ||
        symbol_table.entry_size != ELF64_SYMBOL_SIZE ||
        symbol_table.size % ELF64_SYMBOL_SIZE != 0 ||
        symbol_table.link >= section_count ||
        read_section(file, file_size, section_table_offset, section_count,
                     (uint16_t)symbol_table.link, &strings) != 0 ||
        strings.type != ELF_SHT_STRTAB)
        return -1;
    if (shared_data_address_out) *shared_data_address_out = 0U;
    symbol_count = symbol_table.size / ELF64_SYMBOL_SIZE;
    if (symbol_index >= symbol_count ||
        symbol_index > (UINT64_MAX - symbol_table.offset) /
                           ELF64_SYMBOL_SIZE)
        return -1;
    symbol_offset = symbol_table.offset +
                    (uint64_t)symbol_index * ELF64_SYMBOL_SIZE;
    if (!file_range_ok(file_size, symbol_offset, ELF64_SYMBOL_SIZE))
        return -1;
    symbol = &file[symbol_offset];
    symbol_type = (uint8_t)(symbol[4] & 0x0FU);
    section_index = read_u16_le(symbol + 6);
    value = read_u64_le(symbol + 8);
    /* Relocation semantics are implemented only for ordinary symbols and
     * section-base symbols. In particular, do not reinterpret TLS or IFUNC
     * symbols as a plain address in the backing section. */
    if (symbol_type != ELF_STT_NOTYPE && symbol_type != ELF_STT_OBJECT &&
        symbol_type != ELF_STT_FUNC && symbol_type != ELF_STT_SECTION)
        return -1;
    if (symbol_index == 0) {
        *address_out = 0;
        return 0;
    }
    if (section_index == ELF_SHN_UNDEF) {
        uint32_t shim_id;
        uint32_t percpu_offset;
        uint32_t kernel_data_slot;
        uint64_t kernel_data_value;
        uint32_t resolution_kind;
        if (resolve_undefined_symbol(
                file, file_size, section_table_offset, section_count,
                symbol_table_index, symbol_index, resolver,
                validate_symbol_crc, resolver_context,
                module_versions, module_version_count,
                requires_module_versions, module_metadata, resolve_percpu,
                resolve_kernel_data, link, &shim_id, &percpu_offset,
                &kernel_data_slot, &kernel_data_value,
                &resolution_kind) != 0)
            return -1;
        if (resolution_kind == ELF_IMPORT_PERCPU) {
            if (percpu_offset >= kernel_percpu_size) return -1;
            *address_out = percpu_offset;
            return 0;
        }
        if (resolution_kind == ELF_IMPORT_UNRESOLVED_WEAK) {
            *address_out = 0U;
            return 0;
        }
        if (resolution_kind == ELF_IMPORT_KERNEL_DATA) {
            uint32_t slot_offset;
            if (kernel_data_slot >=
                    DRIVER_COMPAT_ELF64_KERNEL_DATA_SLOT_COUNT ||
                !kernel_data_slot_offsets ||
                (slot_offset = kernel_data_slot_offsets[
                     kernel_data_slot]) == UINT32_MAX ||
                (uint64_t)slot_offset + kernel_data_slot_size(kernel_data_slot) >
                    data_size) {
                return -1;
            }
            *address_out = (uint64_t)(link ? link->guest_base : 0U) +
                           code_size + slot_offset;
            return 0;
        }
        if (resolution_kind == ELF_IMPORT_SHARED_DATA) {
            if (kernel_data_value == 0U ||
                kernel_data_value > UINT32_MAX)
                return -1;
            if (shared_data_address_out) *shared_data_address_out = 1U;
            *address_out = kernel_data_value;
            return 0;
        }
        if (resolution_kind == ELF_IMPORT_GUEST_RET) {
            if (!return_thunk_required || return_thunk_offset >= code_size)
                return -1;
            *address_out = (uint64_t)(link ? link->guest_base : 0U) +
                           return_thunk_offset;
            return 0;
        }
        if (resolution_kind == ELF_IMPORT_GUEST_INDIRECT) {
            uint32_t register_index;
            uint32_t thunk_offset;
            uint64_t thunk_address;
            if (shim_id >= ELF_GUEST_INDIRECT_THUNK_COUNT) return -1;
            register_index = shim_id;
            thunk_offset = register_index < 8U
                ? register_index * 2U
                : 16U + (register_index - 8U) * 3U;
            thunk_address = (uint64_t)hostcall_thunk_start +
                (uint64_t)hostcall_count * ELF_HOSTCALL_THUNK_SIZE +
                (uint64_t)thunk_offset;
            if (thunk_address >= code_size) return -1;
            *address_out = (link ? link->guest_base : 0U) + thunk_address;
            return 0;
        }
        if (resolution_kind != ELF_IMPORT_HOSTCALL) return -1;
        for (uint32_t i = 0; i < hostcall_count; ++i) {
            if (hostcall_ids[i] != shim_id) continue;
            uint64_t thunk_offset = (uint64_t)hostcall_thunk_start +
                                    (uint64_t)i * ELF_HOSTCALL_THUNK_SIZE;
            if (thunk_offset >= code_size) return -1;
            *address_out = (link ? link->guest_base : 0U) + thunk_offset;
            return 0;
        }
        return -1;
    }
    if (section_index == ELF_SHN_ABS) {
        /* Kernel virtual addresses in an ET_REL image are never guest
         * addresses. Keep only small absolute constants representable in the
         * bounded guest address space. */
        if (value >= (uint64_t)code_size + data_size ||
            (symbol_type == ELF_STT_FUNC && value >= code_size))
            return -1;
        *address_out = value;
        return 0;
    }
    if (section_index >= section_count ||
        section_regions[section_index] == ELF_REGION_NONE)
        return -1;
    elf64_section_t target_section;
    if (read_section(file, file_size, section_table_offset, section_count,
                     section_index, &target_section) != 0 ||
        value > target_section.size ||
        (symbol_type == ELF_STT_FUNC && value == target_section.size))
        return -1;
    *address_out = section_regions[section_index] == ELF_REGION_PERCPU
        ? (uint64_t)(link ? link->percpu_base : 0U) +
              section_offsets[section_index] - percpu_base_offset + value
        : (uint64_t)section_guest_base(
              section_regions[section_index], section_offsets[section_index],
              code_size, percpu_base_offset) + value;
    if (!link && symbol_type == ELF_STT_OBJECT && resolve_kernel_data) {
        uint32_t name_length;
        uint32_t name_offset = read_u32_le(symbol);
        uint32_t data_slot = UINT32_MAX;
        uint64_t shared_address = 0;
        if (byte_string_length(&file[strings.offset], strings.size,
                               name_offset, &name_length) == 0 &&
            resolve_kernel_data(
                resolver_context,
                (const char *)&file[strings.offset + name_offset],
                name_length, module_metadata, &data_slot,
                &shared_address) == 0 &&
            data_slot == DRIVER_COMPAT_ELF64_KERNEL_DATA_SHARED_ADDRESS) {
            if (!shared_address || shared_address > UINT32_MAX) return -1;
            is_shared = 1;
            if (shared_data_address_out) *shared_data_address_out = 1U;
            *address_out = shared_address;
        }
    }
    if (*address_out >= (uint64_t)code_size + data_size &&
        symbol_type == ELF_STT_FUNC)
        return -1;
    if (link && !is_shared && section_regions[section_index] != ELF_REGION_PERCPU)
        *address_out += link->guest_base;
    return 0;
}

static int is_x86_legacy_prefix(uint8_t byte) {
    switch (byte) {
    case 0x26: case 0x2E: case 0x36: case 0x3E:
    case 0x64: case 0x65: case 0x66: case 0x67:
    case 0xF0: case 0xF2: case 0xF3:
        return 1;
    default:
        return 0;
    }
}

static int validate_gotpcrel_mov(const uint8_t *target,
                                 uint32_t target_size,
                                 uint32_t relocation_offset, uint32_t type) {
    uint32_t opcode_offset;
    uint8_t rex_form = 0;
    if (!target || relocation_offset > target_size ||
        relocation_offset > UINT32_MAX - 4U ||
        4U > target_size - relocation_offset)
        return -1;
    if (relocation_offset >= 3U &&
        target[relocation_offset - 3U] >= 0x40U &&
        target[relocation_offset - 3U] <= 0x4FU &&
        target[relocation_offset - 2U] == 0x8BU &&
        (target[relocation_offset - 1U] & 0xC7U) == 0x05U) {
        opcode_offset = relocation_offset - 2U;
        rex_form = 1U;
        if (opcode_offset >= 2U &&
            (is_x86_legacy_prefix(target[opcode_offset - 2U]) ||
             (target[opcode_offset - 2U] >= 0x40U &&
              target[opcode_offset - 2U] <= 0x4FU)))
            return -1;
    } else if (type != ELF_R_X86_64_REX_GOTPCRELX &&
               relocation_offset >= 2U &&
               target[relocation_offset - 2U] == 0x8BU &&
               (target[relocation_offset - 1U] & 0xC7U) == 0x05U) {
        opcode_offset = relocation_offset - 2U;
        if (opcode_offset != 0U &&
            (is_x86_legacy_prefix(target[opcode_offset - 1U]) ||
             (target[opcode_offset - 1U] >= 0x40U &&
              target[opcode_offset - 1U] <= 0x4FU)))
            return -1;
    } else {
        return -1;
    }
    if (type == ELF_R_X86_64_REX_GOTPCRELX && !rex_form) return -1;
    (void)opcode_offset;
    return 0;
}

static int patch_relocation(
    uint8_t *target, uint32_t target_size, uint32_t target_offset,
    uint32_t type, uint64_t symbol_value, int64_t addend,
    uint64_t place, uint64_t guest_size, int shared_data_symbol) {
    uint32_t width;
    int64_t value;
    int64_t relocated;
    if (type == 0) return 0;
    if (type == ELF_R_X86_64_64 || type == ELF_R_X86_64_PC64) width = 8;
    else if (type == ELF_R_X86_64_PC32 || type == ELF_R_X86_64_PLT32 ||
             type == ELF_R_X86_64_32 || type == ELF_R_X86_64_32S)
        width = 4;
    else
        return -1;
    if (!target || target_offset > target_size ||
        width > target_size - target_offset ||
        add_signed(symbol_value, addend, &value) != 0)
        return -1;
    if (type == ELF_R_X86_64_PC32 || type == ELF_R_X86_64_PLT32) {
        if (place > INT64_MAX || value < INT64_MIN + (int64_t)place)
            return -1;
        relocated = value - (int64_t)place;
        if (relocated < INT32_MIN || relocated > INT32_MAX) return -1;
        for (uint32_t i = 0; i < 4; ++i)
            target[target_offset + i] =
                (uint8_t)((uint32_t)(int32_t)relocated >> (i * 8U));
        return 0;
    }
    if (type == ELF_R_X86_64_PC64) {
        if (place > INT64_MAX || value < INT64_MIN + (int64_t)place)
            return -1;
        relocated = value - (int64_t)place;
        uint64_t encoded = (uint64_t)relocated;
        for (uint32_t i = 0; i < 8; ++i)
            target[target_offset + i] = (uint8_t)(encoded >> (i * 8U));
        return 0;
    }
    if (type == ELF_R_X86_64_64) {
        if (value < 0 ||
            (shared_data_symbol
                 ? ((uint64_t)value == 0U || (uint64_t)value > UINT32_MAX)
                 : ((uint64_t)value > guest_size)))
            return -1;
        for (uint32_t i = 0; i < 8; ++i)
            target[target_offset + i] = (uint8_t)((uint64_t)value >> (i * 8U));
        return 0;
    }
    if (type == ELF_R_X86_64_32) {
        if (value < 0 || (uint64_t)value > UINT32_MAX) return -1;
        uint32_t encoded = (uint32_t)value;
        for (uint32_t i = 0; i < 4; ++i)
            target[target_offset + i] = (uint8_t)(encoded >> (i * 8U));
        return 0;
    }
    if (value < INT32_MIN || value > INT32_MAX) return -1;
    uint32_t encoded = (uint32_t)(int32_t)value;
    for (uint32_t i = 0; i < 4; ++i)
        target[target_offset + i] = (uint8_t)(encoded >> (i * 8U));
    return 0;
}

static int find_entry_symbols(
    const uint8_t *file, uint64_t file_size, uint64_t section_table_offset,
    uint16_t section_count, const uint32_t *section_offsets,
    const uint8_t *section_regions, uint32_t code_size,
    uint32_t *init_offset_out, uint32_t *exit_offset_out) {
    static const char init_name[] = "init_module";
    static const char exit_name[] = "cleanup_module";
    static const char module_descriptor_name[] = "__this_module";
    int init_found = 0;
    int exit_found = 0;
    int module_descriptor_found = 0;
    for (uint16_t table_index = 0; table_index < section_count; ++table_index) {
        elf64_section_t table;
        elf64_section_t strings;
        uint64_t symbol_count;
        if (read_section(file, file_size, section_table_offset,
                         section_count, table_index, &table) != 0)
            return -1;
        if (table.type != ELF_SHT_SYMTAB && table.type != ELF_SHT_DYNSYM)
            continue;
        if (table.entry_size != ELF64_SYMBOL_SIZE ||
            table.size % ELF64_SYMBOL_SIZE != 0 ||
            table.link >= section_count ||
            read_section(file, file_size, section_table_offset,
                         section_count, (uint16_t)table.link, &strings) != 0 ||
            strings.type != ELF_SHT_STRTAB)
            return -1;
        symbol_count = table.size / ELF64_SYMBOL_SIZE;
        for (uint64_t i = 1; i < symbol_count; ++i) {
            uint64_t symbol_offset = table.offset + i * ELF64_SYMBOL_SIZE;
            const uint8_t *symbol = &file[symbol_offset];
            uint32_t name_length;
            uint32_t name_index = read_u32_le(symbol);
            uint16_t target_index = read_u16_le(symbol + 6);
            uint8_t symbol_type = (uint8_t)(symbol[4] & 0x0FU);
            const uint8_t *name;
            uint32_t *entry_out = 0;
            int *found_out = 0;
            if (byte_string_length(&file[strings.offset], strings.size,
                                   name_index, &name_length) != 0)
                return -1;
            name = &file[strings.offset + name_index];
            if (name_length == sizeof(module_descriptor_name) - 1U &&
                bytes_equal(name, module_descriptor_name, name_length)) {
                elf64_section_t descriptor_section;
                uint64_t value = read_u64_le(symbol + 8U);
                uint64_t size = read_u64_le(symbol + 16U);
                if (symbol_type != ELF_STT_OBJECT ||
                    target_index >= section_count ||
                    section_regions[target_index] != ELF_REGION_WRITABLE ||
                    read_section(file, file_size, section_table_offset,
                                 section_count, target_index,
                                 &descriptor_section) != 0 ||
                    !(descriptor_section.flags & ELF_SHF_ALLOC) ||
                    !(descriptor_section.flags & ELF_SHF_WRITE) ||
                    (descriptor_section.flags & ELF_SHF_EXECINSTR) ||
                    value >= descriptor_section.size || size == 0U)
                    return -1;
                module_descriptor_found = 1;
                continue;
            }
            if (name_length == sizeof(init_name) - 1U &&
                bytes_equal(name, init_name, name_length)) {
                entry_out = init_offset_out;
                found_out = &init_found;
            } else if (name_length == sizeof(exit_name) - 1U &&
                       bytes_equal(name, exit_name, name_length)) {
                entry_out = exit_offset_out;
                found_out = &exit_found;
            } else {
                continue;
            }
            if (target_index >= section_count ||
                section_regions[target_index] != ELF_REGION_CODE ||
                symbol_type != ELF_STT_FUNC)
                return -1;
            elf64_section_t target_section;
            uint64_t value = read_u64_le(symbol + 8);
            if (read_section(file, file_size, section_table_offset,
                             section_count, target_index,
                             &target_section) != 0 ||
                value >= target_section.size ||
                (uint64_t)section_offsets[target_index] + value >= code_size)
                return -1;
            uint32_t guest_entry = section_offsets[target_index] +
                                   (uint32_t)value;
            if (*found_out && *entry_out != guest_entry) return -1;
            *entry_out = guest_entry;
            *found_out = 1;
        }
    }
    return (init_found || module_descriptor_found) ? 0 : -1;
}

static int ranges_overlap(const void *a, uint64_t a_size,
                          const void *b, uint64_t b_size) {
    uintptr_t a_start = (uintptr_t)a;
    uintptr_t b_start = (uintptr_t)b;
    if (!a_size || !b_size) return 0;
    if (a_size > UINTPTR_MAX - a_start || b_size > UINTPTR_MAX - b_start)
        return 1;
    return a_start < b_start + (uintptr_t)b_size &&
           b_start < a_start + (uintptr_t)a_size;
}

static int collect_defined_exports(
    const uint8_t *file, uint64_t file_size, uint64_t section_table_offset,
    uint16_t section_count, const uint32_t *section_offsets,
    const uint8_t *section_regions, uint32_t code_size, uint32_t data_size,
    uint32_t percpu_base_offset,
    driver_compat_elf64_export_filter_t export_filter,
    void *export_filter_context, int reject_percpu_exports,
    driver_compat_elf64_image_info_t *image_info) {
    uint32_t export_count = 0;
    if (!file || !section_offsets || !section_regions || !image_info)
        return -1;
    for (uint16_t table_index = 0; table_index < section_count; ++table_index) {
        elf64_section_t table;
        elf64_section_t strings;
        uint64_t symbol_count;
        if (read_section(file, file_size, section_table_offset,
                         section_count, table_index, &table) != 0)
            return -1;
        if (table.type != ELF_SHT_SYMTAB && table.type != ELF_SHT_DYNSYM)
            continue;
        if (table.entry_size != ELF64_SYMBOL_SIZE ||
            table.size % ELF64_SYMBOL_SIZE != 0 ||
            table.link >= section_count ||
            read_section(file, file_size, section_table_offset,
                         section_count, (uint16_t)table.link, &strings) != 0 ||
            strings.type != ELF_SHT_STRTAB)
            return -1;
        symbol_count = table.size / ELF64_SYMBOL_SIZE;
        for (uint64_t i = 1; i < symbol_count; ++i) {
            uint64_t symbol_offset = table.offset + i * ELF64_SYMBOL_SIZE;
            const uint8_t *symbol;
            uint32_t name_offset;
            uint32_t name_length;
            uint16_t target_index;
            uint8_t binding;
            uint8_t symbol_type;
            uint64_t symbol_size;
            uint64_t address;
            uint32_t filtered;
            if (symbol_offset > file_size ||
                ELF64_SYMBOL_SIZE > file_size - symbol_offset)
                return -1;
            symbol = &file[symbol_offset];
            binding = (uint8_t)(symbol[4] >> 4);
            symbol_type = (uint8_t)(symbol[4] & 0x0FU);
            target_index = read_u16_le(symbol + 6);
            if (binding != ELF_STB_GLOBAL && binding != ELF_STB_WEAK)
                continue;
            if (symbol_type != ELF_STT_FUNC && symbol_type != ELF_STT_OBJECT)
                continue;
            if (target_index == ELF_SHN_UNDEF || target_index == ELF_SHN_ABS ||
                target_index >= section_count ||
                section_regions[target_index] == ELF_REGION_NONE)
                continue;
            name_offset = read_u32_le(symbol);
            if (byte_string_length(&file[strings.offset], strings.size,
                                   name_offset, &name_length) != 0 ||
                name_length == 0 ||
                name_length >= DRIVER_COMPAT_ELF64_SYMBOL_NAME_MAX)
                return -1;
            if (!export_filter) continue;
            filtered = (uint32_t)export_filter(
                export_filter_context,
                (const char *)&file[strings.offset + name_offset],
                name_length);
            if (filtered > 1U) return -1;
            if (!filtered) continue;
            if (reject_percpu_exports && section_regions[target_index] == ELF_REGION_PERCPU)
                return -1;
            if (symbol_guest_address(
                    file, file_size, section_table_offset, section_count,
                    section_offsets, section_regions, code_size, data_size,
                    percpu_base_offset, 0U, 0, 0U, 0U, 0U,
                    (uint16_t)table_index,
                    (uint32_t)i, 0, 0, 0, 0, 0, 0U, 0, 0, 0, 0, 0,
                    0, 0, &address) != 0 ||
                address > UINT32_MAX)
                return -1;
            symbol_size = read_u64_le(symbol + 16);
            if (symbol_size > UINT32_MAX) return -1;
            for (uint32_t j = 0; j < export_count; ++j) {
                driver_compat_elf64_export_t *previous =
                    &image_info->exports[j];
                if (previous->name_length == name_length &&
                    bytes_equal((const uint8_t *)previous->name,
                                (const char *)&file[strings.offset +
                                                   name_offset],
                                name_length)) {
                    if (previous->symbol_type != symbol_type ||
                        previous->guest_offset != (uint32_t)address)
                        return -1;
                    filtered = 0U;
                    break;
                }
            }
            if (!filtered) continue;
            if (export_count >= DRIVER_COMPAT_ELF64_EXPORT_MAX) return -1;
            image_info->exports[export_count] =
                (driver_compat_elf64_export_t){
                    .name = (const char *)&file[strings.offset + name_offset],
                    .name_length = name_length,
                    .symbol_type = symbol_type,
                    .guest_offset = (uint32_t)address,
                    .symbol_size = (uint32_t)symbol_size,
                };
            ++export_count;
        }
    }
    image_info->export_count = export_count;
    return 0;
}

static int load_linux_x86_64_filtered_with_helpers(
    const uint8_t *file, uint64_t file_size, const char *expected_vermagic,
    driver_compat_elf64_import_resolver_t resolve_import,
    driver_compat_elf64_percpu_resolver_t resolve_percpu,
    driver_compat_elf64_kernel_data_resolver_t resolve_kernel_data,
    uint32_t kernel_percpu_size,
    driver_compat_elf64_symbol_crc_validator_t validate_symbol_crc,
    driver_compat_elf64_export_filter_t export_filter,
    void *export_filter_context,
    void *resolver_context, uint8_t *code_output, uint32_t code_capacity,
    uint8_t *data_output, uint32_t data_capacity,
    driver_compat_elf64_image_info_t *image_info,
    const driver_compat_elf64_hostcall_dependency_t *dependencies,
    uint32_t dependency_count,
    const driver_compat_elf64_link_options_t *link) {
    uint32_t section_offsets[DRIVER_COMPAT_ELF64_MAX_SECTIONS] = {0};
    uint8_t section_regions[DRIVER_COMPAT_ELF64_MAX_SECTIONS] = {0};
    uint64_t section_table_offset;
    uint16_t section_count;
    uint16_t section_names_index;
    uint16_t percpu_section_index = 0U;
    uint32_t expected_length;
    uint32_t code_size = 0;
    uint32_t module_code_size = 0;
    uint32_t indirect_thunk_start = 0U;
    uint32_t data_size = 0;
    uint32_t readonly_data_size = 0;
    uint32_t percpu_offset = 0;
    uint32_t percpu_size = 0;
    uint32_t module_percpu_offset = 0;
    uint32_t module_percpu_alignment = 0;
    uint32_t return_thunk_required = 0U;
    uint32_t return_thunk_offset = 0U;
    uint32_t got_relocation_count = 0;
    uint32_t got_slot_base = 0;
    uint32_t got_slot_cursor = 0;
    uint32_t kernel_data_mask = 0U;
    uint32_t kernel_data_slot_offsets[
        DRIVER_COMPAT_ELF64_KERNEL_DATA_SLOT_COUNT];
    uint64_t kernel_data_values[
        DRIVER_COMPAT_ELF64_KERNEL_DATA_SLOT_COUNT] = {0};
    uint32_t hostcall_thunk_start = 0;
    uint32_t hostcall_count = 0;
    uint32_t hostcall_ids[DRIVER_COMPAT_ELF64_IMPORT_MAX] = {0};
    module_symbol_version_t module_versions[
        DRIVER_COMPAT_ELF64_VERSION_MAX] = {{0}};
    driver_compat_elf64_module_metadata_t module_metadata = {0};
    uint32_t module_version_count = 0;
    uint64_t total_symbol_count = 0;
    uint64_t total_relocation_count = 0;
    uint32_t init_offset = DRIVER_COMPAT_ELF64_ENTRY_ABSENT;
    uint32_t exit_offset = DRIVER_COMPAT_ELF64_ENTRY_ABSENT;
    int requires_module_versions = 0;
    int result = -1;

    for (uint32_t i = 0; i < DRIVER_COMPAT_ELF64_KERNEL_DATA_SLOT_COUNT; ++i)
        kernel_data_slot_offsets[i] = UINT32_MAX;

    if (!image_info || file_size > UINTPTR_MAX ||
        ranges_overlap(image_info, sizeof(*image_info), file, file_size) ||
        ranges_overlap(image_info, sizeof(*image_info), code_output,
                       code_capacity) ||
        ranges_overlap(image_info, sizeof(*image_info), data_output,
                       data_capacity))
        return -1;
    image_info->code_size = 0;
    image_info->readonly_data_size = 0;
    image_info->data_size = 0;
    image_info->init_offset = DRIVER_COMPAT_ELF64_ENTRY_ABSENT;
    image_info->exit_offset = DRIVER_COMPAT_ELF64_ENTRY_ABSENT;
    image_info->hostcall_thunk_start = 0;
    image_info->hostcall_count = 0;
    image_info->percpu_offset = 0;
    image_info->percpu_size = 0;
    image_info->module_percpu_offset = 0;
    image_info->module_percpu_size = 0;
    image_info->module_percpu_alignment = 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_ELF64_KERNEL_DATA_SLOT_COUNT; ++i)
        image_info->kernel_data_slot_offsets[i] = UINT32_MAX;
    image_info->module_version_length = 0;
    image_info->export_count = 0;
    image_info->reserved = 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_ELF64_MODULE_VERSION_MAX; ++i)
        image_info->module_version[i] = 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_ELF64_EXPORT_MAX; ++i)
        image_info->exports[i] = (driver_compat_elf64_export_t){0};
    for (uint32_t i = 0; i < DRIVER_COMPAT_ELF64_IMPORT_MAX; ++i)
        image_info->hostcall_ids[i] = 0;
    if (!file || !code_output ||
        kernel_percpu_size > DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX ||
        (kernel_percpu_size && !resolve_percpu) ||
        file_size < ELF64_HEADER_SIZE ||
        file_size > DRIVER_COMPAT_ELF64_FILE_MAX ||
        (data_capacity && !data_output) ||
        file_size > UINTPTR_MAX ||
        code_capacity > DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX ||
        data_capacity > DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX ||
        expected_vermagic_length(expected_vermagic, &expected_length) != 0 ||
        ranges_overlap(file, file_size, code_output, code_capacity) ||
        ranges_overlap(file, file_size, data_output, data_capacity) ||
        ranges_overlap(code_output, code_capacity, data_output, data_capacity))
        return -1;

    if (file[0] != 0x7FU || file[1] != 'E' || file[2] != 'L' ||
        file[3] != 'F' || file[4] != 2U || file[5] != 1U ||
        file[6] != 1U || (file[7] != 0U && file[7] != 3U) ||
        file[8] != 0U || read_u16_le(file + 16) != ELF_ET_REL ||
        read_u16_le(file + 18) != ELF_EM_X86_64 ||
        read_u32_le(file + 20) != 1U ||
        read_u64_le(file + 32) != 0U ||
        read_u16_le(file + 52) != ELF64_HEADER_SIZE ||
        read_u16_le(file + 54) != 0U ||
        read_u16_le(file + 56) != 0U ||
        read_u16_le(file + 58) != ELF64_SECTION_SIZE)
        goto cleanup;

    section_table_offset = read_u64_le(file + 40);
    section_count = read_u16_le(file + 60);
    section_names_index = read_u16_le(file + 62);
    if (section_count == 0 ||
        section_count > DRIVER_COMPAT_ELF64_MAX_SECTIONS ||
        section_names_index >= section_count ||
        section_count > (UINT64_MAX - section_table_offset) /
                            ELF64_SECTION_SIZE ||
        !file_range_ok(file_size, section_table_offset,
                       (uint64_t)section_count * ELF64_SECTION_SIZE))
        goto cleanup;

    elf64_section_t null_section;
    elf64_section_t section_names;
    if (read_section(file, file_size, section_table_offset, section_count,
                     0, &null_section) != 0 ||
        null_section.type != ELF_SHT_NULL ||
        read_section(file, file_size, section_table_offset, section_count,
                     section_names_index, &section_names) != 0 ||
        section_names.type != ELF_SHT_STRTAB)
        goto cleanup;
    if (validate_unreferenced_alloc_notes(
            file, file_size, section_table_offset, section_count,
            section_names_index) != 0)
        goto cleanup;

    if (parse_module_metadata(file, file_size, section_table_offset,
                              section_count, section_names_index,
                              expected_vermagic, expected_length,
                              &module_metadata) != 0)
        goto cleanup;
    requires_module_versions = vermagic_has_token(
        expected_vermagic, expected_length, "modversions",
        sizeof("modversions") - 1U);
    if (collect_module_symbol_versions(
            file, file_size, section_table_offset, section_count,
            section_names_index, expected_vermagic, module_versions,
            &module_version_count) != 0)
        goto cleanup;
    if (requires_module_versions) {
        static const char module_layout_name[] = "module_layout";
        if (validate_versioned_symbol_crc(
                validate_symbol_crc, resolver_context, module_versions,
                module_version_count, module_layout_name,
                (uint32_t)(sizeof(module_layout_name) - 1U)) != 0)
            goto cleanup;
    }

    for (uint16_t i = 0; i < section_count; ++i) {
        elf64_section_t table;
        elf64_section_t strings;
        uint64_t count;
        if (read_section(file, file_size, section_table_offset,
                         section_count, i, &table) != 0)
            goto cleanup;
        if (table.type != ELF_SHT_SYMTAB && table.type != ELF_SHT_DYNSYM)
            continue;
        if (table.entry_size != ELF64_SYMBOL_SIZE ||
            table.size % ELF64_SYMBOL_SIZE != 0 ||
            table.link >= section_count ||
            read_section(file, file_size, section_table_offset,
                         section_count, (uint16_t)table.link, &strings) != 0 ||
            strings.type != ELF_SHT_STRTAB)
            goto cleanup;
        count = table.size / ELF64_SYMBOL_SIZE;
        if (count > DRIVER_COMPAT_ELF64_SYMBOL_MAX - total_symbol_count)
            goto cleanup;
        total_symbol_count += count;
    }

    /* Lay executable sections first; every alignment gap is a real NOP so
     * the DBT boundary map never interprets uninitialized padding. */
    for (uint16_t i = 0; i < section_count; ++i) {
        elf64_section_t section;
        const uint8_t *name;
        uint32_t name_length;
        uint32_t aligned;
        if (read_section(file, file_size, section_table_offset,
                         section_count, i, &section) != 0)
            goto cleanup;
        if (!(section.flags & ELF_SHF_ALLOC)) continue;
        if (section_name(file, file_size, section_table_offset,
                         section_count, section_names_index, i,
                         &name, &name_length) != 0)
            goto cleanup;
        if (section.type == ELF_SHT_NOTE) continue;
        int percpu_kind = linux_percpu_section_name_kind(name, name_length);
        if (percpu_kind < 0) goto cleanup;
        if (percpu_kind > 0) {
            if (percpu_section_index ||
                !(section.flags & ELF_SHF_WRITE) ||
                (section.flags & (ELF_SHF_EXECINSTR | ELF_SHF_TLS |
                                  ELF_SHF_GROUP | ELF_SHF_COMPRESSED |
                                  ELF_SHF_EXCLUDE)) ||
                !is_data_section_type(section.type) ||
                section.size > UINT32_MAX)
                goto cleanup;
            percpu_section_index = i;
            continue;
        }
        if (section.flags & (ELF_SHF_TLS | ELF_SHF_GROUP |
                             ELF_SHF_COMPRESSED | ELF_SHF_EXCLUDE))
            goto cleanup;
        if (!(section.flags & ELF_SHF_EXECINSTR)) continue;
        if (section.type != ELF_SHT_PROGBITS || section.size > UINT32_MAX ||
            add_aligned(0, code_size, section.alignment,
                        DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX,
                        &aligned) != 0 ||
            section.size > DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX - aligned)
            goto cleanup;
        section_offsets[i] = aligned;
        section_regions[i] = ELF_REGION_CODE;
        code_size = aligned + (uint32_t)section.size;
    }
    if (code_size == 0) goto cleanup;
    module_code_size = code_size;
    hostcall_thunk_start = module_code_size;
    if (collect_hostcall_ids(file, file_size, section_table_offset,
                             section_count, resolve_import,
                             validate_symbol_crc, resolver_context,
                             module_versions,
                             module_version_count,
                             requires_module_versions, &module_metadata,
                             resolve_percpu, resolve_kernel_data,
                             link,
                             kernel_percpu_size,
                             hostcall_ids,
                             &hostcall_count,
                             &total_relocation_count,
                             &got_relocation_count,
                             &kernel_data_mask, &return_thunk_required,
                             kernel_data_values) != 0)
        goto cleanup;
    if (dependency_count > DRIVER_COMPAT_ELF64_IMPORT_MAX ||
        (dependency_count && !dependencies))
        goto cleanup;
    for (uint32_t i = 0; i < dependency_count; ++i) {
        int imported = 0;
        if (dependencies[i].imported_id == DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID ||
            dependencies[i].helper_id == DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID ||
            dependencies[i].imported_id == dependencies[i].helper_id)
            goto cleanup;
        for (uint32_t j = 0; j < hostcall_count; ++j)
            if (hostcall_ids[j] == dependencies[i].imported_id) imported = 1;
        if (imported && append_hostcall_id(hostcall_ids, &hostcall_count,
                                           dependencies[i].helper_id) != 0)
            goto cleanup;
    }
    if (module_code_size > DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX -
            ELF_GUEST_INDIRECT_THUNK_BYTES ||
        hostcall_count >
            (DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX - module_code_size -
             ELF_GUEST_INDIRECT_THUNK_BYTES) / ELF_HOSTCALL_THUNK_SIZE)
    {
        goto cleanup;
    }
    code_size = module_code_size +
                hostcall_count * ELF_HOSTCALL_THUNK_SIZE;
    indirect_thunk_start = code_size;
    code_size += ELF_GUEST_INDIRECT_THUNK_BYTES;
    return_thunk_offset = code_size;
    if (return_thunk_required) {
        if (code_size >= DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX)
            goto cleanup;
        ++code_size;
    }

    /* Place immutable data and generated GOT slots before writable state.
     * .data.rel.ro and the GOT are sealed after relocation. */
    for (uint8_t pass = 0; pass < 2; ++pass) {
        for (uint16_t i = 0; i < section_count; ++i) {
            elf64_section_t section;
            const uint8_t *name;
            uint32_t name_length;
            uint8_t is_readonly;
            uint32_t aligned;
            if (read_section(file, file_size, section_table_offset,
                             section_count, i, &section) != 0)
                goto cleanup;
            if (!(section.flags & ELF_SHF_ALLOC) ||
                (section.flags & ELF_SHF_EXECINSTR))
                continue;
            if (section.type == ELF_SHT_NOTE) continue;
            if (i == percpu_section_index) continue;
            if (section.flags & (ELF_SHF_TLS | ELF_SHF_GROUP |
                                 ELF_SHF_COMPRESSED | ELF_SHF_EXCLUDE))
                goto cleanup;
            if (!is_data_section_type(section.type) ||
                section.size > UINT32_MAX ||
                section_name(file, file_size, section_table_offset,
                             section_count, section_names_index, i,
                             &name, &name_length) != 0)
                goto cleanup;
            is_readonly = !(section.flags & ELF_SHF_WRITE) ||
                          is_relro_section_name(name, name_length);
            if ((pass == 0) != (is_readonly != 0)) continue;
            if (add_aligned(code_size, data_size, section.alignment,
                            DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX,
                            &aligned) != 0 ||
                section.size >
                    DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX - aligned)
                goto cleanup;
            section_offsets[i] = aligned;
            section_regions[i] = is_readonly ? ELF_REGION_READONLY
                                             : ELF_REGION_WRITABLE;
            data_size = aligned + (uint32_t)section.size;
        }
        if (pass == 0) {
            if (got_relocation_count != 0) {
                uint32_t aligned;
                uint64_t got_size = (uint64_t)got_relocation_count * 8U;
                if (add_aligned(0, data_size, 8U,
                                DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX,
                                &aligned) != 0 ||
                    got_size >
                        DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX - aligned)
                    goto cleanup;
                got_slot_base = aligned;
                data_size = aligned + (uint32_t)got_size;
            }
            for (uint32_t slot = 0;
                 slot < DRIVER_COMPAT_ELF64_KERNEL_DATA_SLOT_COUNT; ++slot) {
                uint32_t aligned;
                uint32_t slot_bytes;
                if (!(kernel_data_mask & (1U << slot))) continue;
                slot_bytes = kernel_data_slot_size(slot);
                if (add_aligned(0, data_size, 8U,
                                DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX,
                                &aligned) != 0 ||
                    slot_bytes >
                        DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX - aligned)
                    goto cleanup;
                kernel_data_slot_offsets[slot] = aligned;
                data_size = aligned + slot_bytes;
            }
            readonly_data_size = data_size;
        }
    }
    if (percpu_section_index || kernel_percpu_size) {
        elf64_section_t section;
        uint32_t module_alignment = 1U;
        uint32_t base_alignment;
        uint32_t aligned;
        if (percpu_section_index) {
            if (read_section(file, file_size, section_table_offset,
                             section_count, percpu_section_index,
                             &section) != 0)
                goto cleanup;
            if (link && section.alignment > 4096U) goto cleanup;
            module_percpu_alignment = section.alignment <= 1U ? 1U :
                section.alignment <= 4096U ? (uint32_t)section.alignment : 0U;
            module_alignment = section.alignment > 4096U
                ? 4096U : (uint32_t)section.alignment;
        } else {
            section.size = 0;
        }
        base_alignment = module_alignment > 4096U
            ? 4096U : module_alignment;
        if (add_aligned(0, data_size, base_alignment,
                        DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX,
                        &aligned) != 0 ||
            kernel_percpu_size >
                DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX - aligned)
            goto cleanup;
        percpu_offset = aligned;
        /* The kernel per-CPU image occupies the first kernel_percpu_size
         * bytes at percpu_offset; any module-owned per-CPU section follows
         * it. add_aligned() returns an offset relative to its base, so pass
         * base 0 here to keep module_percpu_offset a data-relative offset. */
        if (add_aligned(0, percpu_offset + kernel_percpu_size,
                        module_alignment,
                        DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX,
                        &module_percpu_offset) != 0 ||
            section.size > DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX -
                               module_percpu_offset)
            goto cleanup;
        if (percpu_section_index) {
            section_offsets[percpu_section_index] = module_percpu_offset;
            section_regions[percpu_section_index] = ELF_REGION_PERCPU;
        }
        data_size = module_percpu_offset + (uint32_t)section.size;
        percpu_size = data_size - percpu_offset;
    }
    if (code_capacity < code_size || data_capacity < data_size ||
        (uint64_t)code_size + data_size >
            OS_LINUX_DRIVER_MODULE_IMAGE_MAX ||
        (data_size && !data_output))
        goto cleanup;
    if (link) {
        if ((uint64_t)link->guest_base + code_size + data_size >
                DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX ||
            (uint64_t)link->percpu_base + percpu_size > INT32_MAX)
            goto cleanup;
        for (uint16_t i = 0; i < section_count; ++i) {
            elf64_section_t section;
            if (section_regions[i] == ELF_REGION_NONE) continue;
            if (read_section(file, file_size, section_table_offset,
                             section_count, i, &section) != 0 ||
                (section.alignment > 1U &&
                 (section_regions[i] == ELF_REGION_PERCPU
                     ? link->percpu_base : link->guest_base) % section.alignment != 0U))
                goto cleanup;
        }
    }
    for (uint32_t i = 0; i < code_size; ++i) code_output[i] = 0x90U;
    for (uint32_t i = 0; i < data_size; ++i) data_output[i] = 0;
    for (uint32_t slot = 0;
         slot < DRIVER_COMPAT_ELF64_KERNEL_DATA_SLOT_COUNT; ++slot) {
        uint32_t offset = kernel_data_slot_offsets[slot];
        if (offset == UINT32_MAX) continue;
        if (slot == DRIVER_COMPAT_ELF64_KERNEL_DATA_KMALLOC_CACHES ||
            slot == DRIVER_COMPAT_ELF64_KERNEL_DATA_PARAM_OPS_INT ||
            slot == DRIVER_COMPAT_ELF64_KERNEL_DATA_PARAM_OPS_UINT ||
            slot == DRIVER_COMPAT_ELF64_KERNEL_DATA_PARAM_ARRAY_OPS ||
            slot ==
                DRIVER_COMPAT_ELF64_KERNEL_DATA_HUGETLB_STATIC_KEY ||
            slot ==
                DRIVER_COMPAT_ELF64_KERNEL_DATA_DEVMAP_STATIC_KEY ||
            slot == DRIVER_COMPAT_ELF64_KERNEL_DATA_CTYPE)
            continue;
        uint32_t slot_bytes = kernel_data_slot_size(slot);
        if ((uint64_t)offset + slot_bytes > data_size) goto cleanup;
        /* The image was zeroed above. CPU masks contain the low 64-bit
         * initializer followed by zero words for the remaining CPUs. */
        for (uint32_t byte = 0;
             byte < slot_bytes && byte < sizeof(uint64_t); ++byte)
            data_output[offset + byte] =
                (uint8_t)(kernel_data_values[slot] >> (byte * 8U));
    }
    for (uint16_t i = 0; i < section_count; ++i) {
        elf64_section_t section;
        uint8_t *destination;
        if (section_regions[i] == ELF_REGION_NONE) continue;
        if (read_section(file, file_size, section_table_offset,
                         section_count, i, &section) != 0)
            goto cleanup;
        if (section.type == ELF_SHT_NOBITS || section.size == 0) continue;
        if (section_regions[i] == ELF_REGION_CODE)
            destination = &code_output[section_offsets[i]];
        else
            destination = &data_output[section_offsets[i]];
        for (uint64_t j = 0; j < section.size; ++j)
            destination[j] = file[section.offset + j];
    }

    if (kernel_data_slot_offsets[DRIVER_COMPAT_ELF64_KERNEL_DATA_CTYPE] !=
        UINT32_MAX) {
        uint32_t base = kernel_data_slot_offsets[
            DRIVER_COMPAT_ELF64_KERNEL_DATA_CTYPE];
        if ((uint64_t)base + LINUX_CTYPE_TABLE_BYTES > data_size)
            goto cleanup;
        for (uint32_t i = 0; i < LINUX_CTYPE_TABLE_BYTES; ++i)
            data_output[base + i] = linux_kernel_ctype_table[i];
    }

    /* Keep the pinned kmalloc cache pointer table and opaque cache tokens in
     * immutable guest read-only data. Tokens are guest addresses, never host
     * pointers, and only the profile-gated kmalloc_trace shim may consume
     * them. */
    if (kernel_data_slot_offsets[
            DRIVER_COMPAT_ELF64_KERNEL_DATA_KMALLOC_CACHES] != UINT32_MAX) {
        uint32_t base = kernel_data_slot_offsets[
            DRIVER_COMPAT_ELF64_KERNEL_DATA_KMALLOC_CACHES];
        uint64_t guest_tokens = (uint64_t)code_size + base +
                                ELF_KMALLOC_CACHE_TABLE_BYTES;
        if ((uint64_t)base + ELF_KMALLOC_CACHE_DATA_BYTES > data_size ||
            guest_tokens > UINT32_MAX)
            goto cleanup;
        for (uint32_t type = 0;
             type < DRIVER_COMPAT_ELF64_KMALLOC_CACHE_TYPES; ++type) {
            for (uint32_t bucket = 0;
                 bucket < DRIVER_COMPAT_ELF64_KMALLOC_CACHE_BUCKETS;
                 ++bucket) {
                uint32_t index = type *
                    DRIVER_COMPAT_ELF64_KMALLOC_CACHE_BUCKETS + bucket;
                uint64_t token = guest_tokens +
                    (uint64_t)index *
                        DRIVER_COMPAT_ELF64_KMALLOC_CACHE_TOKEN_SIZE;
                uint32_t table_offset = base + index * sizeof(uint64_t);
                uint32_t token_offset = base +
                    (uint32_t)ELF_KMALLOC_CACHE_TABLE_BYTES +
                    index * DRIVER_COMPAT_ELF64_KMALLOC_CACHE_TOKEN_SIZE;
                for (uint32_t byte = 0; byte < sizeof(uint64_t); ++byte)
                    data_output[table_offset + byte] =
                        (uint8_t)(token >> (byte * 8U));
                data_output[token_offset] = 0x4BU;
                data_output[token_offset + 1U] = 0x4DU;
                data_output[token_offset + 2U] = 0x43U;
                data_output[token_offset + 3U] = 0x48U;
                for (uint32_t byte = 0; byte < sizeof(uint32_t); ++byte)
                    data_output[token_offset + 8U + byte] =
                        (uint8_t)(index >> (byte * 8U));
            }
        }
    }

    /* Imported functions resolve only to these guest thunks. The DBT
     * recognizes UD2 + shim ID as a broker trap and resumes at the RET. */
    for (uint32_t i = 0; i < hostcall_count; ++i) {
        uint32_t offset = hostcall_thunk_start +
                          i * ELF_HOSTCALL_THUNK_SIZE;
        code_output[offset] = 0x0FU;
        code_output[offset + 1U] = 0x0BU;
        for (uint32_t byte = 0; byte < 4; ++byte)
            code_output[offset + 2U + byte] =
                (uint8_t)(hostcall_ids[i] >> (byte * 8U));
        code_output[offset + 6U] = 0xC3U;
    }
    /* Generate the complete retpoline thunk family. Imported thunk symbols
     * resolve to the matching jmp *reg stub; the DBT validates the indirect
     * target against guest code boundaries. */
    {
        uint32_t cursor = indirect_thunk_start;
        for (uint32_t register_index = 0U;
             register_index < ELF_GUEST_INDIRECT_THUNK_COUNT;
             ++register_index) {
            uint8_t opcode;
            if (register_index >= 8U) code_output[cursor++] = 0x41U;
            opcode = (uint8_t)(0xE0U + (register_index & 7U));
            code_output[cursor++] = 0xFFU;
            code_output[cursor++] = opcode;
        }
    }
    if (return_thunk_required)
        code_output[return_thunk_offset] = 0xC3U;

    /* Apply only bounded x86-64 module relocations. GOT references use
     * per-relocation immutable guest slots; TLS and unknown forms fail. */
    for (uint16_t i = 0; i < section_count; ++i) {
        elf64_section_t relocation_section;
        elf64_section_t target_section;
        if (read_section(file, file_size, section_table_offset,
                         section_count, i, &relocation_section) != 0)
            goto cleanup;
        if (relocation_section.type == ELF_SHT_REL) {
            if (relocation_section.info >= section_count) goto cleanup;
            if (section_regions[relocation_section.info] != ELF_REGION_NONE)
                goto cleanup;
            continue;
        }
        if (relocation_section.type != ELF_SHT_RELA) continue;
        if (relocation_section.info >= section_count ||
            relocation_section.link >= section_count)
            goto cleanup;
        if (section_regions[relocation_section.info] == ELF_REGION_NONE)
            continue;
        if (
            relocation_section.entry_size != ELF64_RELA_SIZE ||
            relocation_section.size % ELF64_RELA_SIZE != 0 ||
            read_section(file, file_size, section_table_offset,
                         section_count,
                         (uint16_t)relocation_section.info,
                         &target_section) != 0)
            goto cleanup;
        for (uint64_t j = 0; j < relocation_section.size;
             j += ELF64_RELA_SIZE) {
            const uint8_t *rela = &file[relocation_section.offset + j];
            uint64_t relocation_offset = read_u64_le(rela);
            uint64_t relocation_info = read_u64_le(rela + 8);
            uint32_t symbol_index = (uint32_t)(relocation_info >> 32);
            uint32_t relocation_type = (uint32_t)relocation_info;
            int64_t addend = signed_u64(read_u64_le(rela + 16));
            uint64_t symbol_value;
            uint64_t relocation_symbol_value;
            uint32_t effective_relocation_type;
            uint32_t relocation_width;
            uint32_t target_output_size;
            uint32_t target_base;
            uint8_t *target;
            uint8_t shared_data_symbol = 0U;
            if (relocation_type == 0) continue;
            if (relocation_type == ELF_R_X86_64_64 ||
                relocation_type == ELF_R_X86_64_PC64)
                relocation_width = 8;
            else if (relocation_type == ELF_R_X86_64_PC32 ||
                     relocation_type == ELF_R_X86_64_PLT32 ||
                     relocation_type == ELF_R_X86_64_GOTPCREL ||
                     relocation_type == ELF_R_X86_64_32 ||
                     relocation_type == ELF_R_X86_64_32S)
                relocation_width = 4;
            else if ((relocation_type == ELF_R_X86_64_GOTPCRELX ||
                      relocation_type == ELF_R_X86_64_REX_GOTPCRELX) &&
                     section_regions[relocation_section.info] !=
                         ELF_REGION_NONE)
                relocation_width = 4;
            else
                goto cleanup;
            target_base = section_guest_base(
                section_regions[relocation_section.info],
                section_offsets[relocation_section.info], code_size,
                percpu_offset);
            if (section_regions[relocation_section.info] == ELF_REGION_CODE) {
                target = code_output;
                target_output_size = code_size;
            } else {
                target = data_output;
                target_output_size = data_size;
            }
            if (relocation_offset > target_section.size ||
                relocation_width > target_section.size - relocation_offset ||
                relocation_offset > UINT32_MAX ||
                target_base > UINT32_MAX - (uint32_t)relocation_offset ||
                section_offsets[relocation_section.info] >
                    UINT32_MAX - (uint32_t)relocation_offset ||
                section_offsets[relocation_section.info] +
                    (uint32_t)relocation_offset > target_output_size ||
                relocation_width > target_output_size -
                    (section_offsets[relocation_section.info] +
                     (uint32_t)relocation_offset))
                goto cleanup;
            effective_relocation_type = relocation_type;
            if (relocation_type == ELF_R_X86_64_GOTPCREL ||
                relocation_type == ELF_R_X86_64_GOTPCRELX ||
                relocation_type == ELF_R_X86_64_REX_GOTPCRELX) {
                uint32_t got_offset;
                uint64_t got_guest_address;
                uint32_t validation_type =
                    relocation_type == ELF_R_X86_64_REX_GOTPCRELX
                        ? ELF_R_X86_64_REX_GOTPCRELX
                        : ELF_R_X86_64_GOTPCRELX;
                if (section_regions[relocation_section.info] !=
                        ELF_REGION_CODE || addend != -4 ||
                    validate_gotpcrel_mov(
                        &target[section_offsets[relocation_section.info]],
                        (uint32_t)target_section.size,
                        (uint32_t)relocation_offset,
                        validation_type) != 0 ||
                    got_slot_cursor >= got_relocation_count ||
                    got_slot_cursor >
                        (UINT32_MAX - got_slot_base) / 8U ||
                    symbol_guest_address(
                        file, file_size, section_table_offset, section_count,
                        section_offsets, section_regions, code_size, data_size,
                        percpu_offset,
                        hostcall_thunk_start, hostcall_ids, hostcall_count,
                        return_thunk_offset, return_thunk_required,
                        (uint16_t)relocation_section.link, symbol_index,
                        resolve_import, resolve_percpu, resolve_kernel_data, link,
                        kernel_data_slot_offsets, kernel_percpu_size,
                        validate_symbol_crc, resolver_context,
                        module_versions, module_version_count,
                        requires_module_versions, &module_metadata,
                        &shared_data_symbol,
                        &symbol_value) != 0 || symbol_value > UINT32_MAX)
                    goto cleanup;
                got_offset = got_slot_base + got_slot_cursor * 8U;
                ++got_slot_cursor;
                got_guest_address = (uint64_t)(link ? link->guest_base : 0U) +
                                    code_size + got_offset;
                if (got_guest_address > UINT32_MAX ||
                    got_offset > data_size || 8U > data_size - got_offset)
                    goto cleanup;
                for (uint32_t byte = 0; byte < 8U; ++byte)
                    data_output[got_offset + byte] =
                        (uint8_t)(symbol_value >> (byte * 8U));
                relocation_symbol_value = got_guest_address;
                effective_relocation_type = ELF_R_X86_64_PC32;
            } else {
                if (symbol_guest_address(
                        file, file_size, section_table_offset, section_count,
                        section_offsets, section_regions, code_size, data_size,
                        percpu_offset,
                        hostcall_thunk_start, hostcall_ids, hostcall_count,
                        return_thunk_offset, return_thunk_required,
                        (uint16_t)relocation_section.link, symbol_index,
                        resolve_import, resolve_percpu, resolve_kernel_data, link,
                        kernel_data_slot_offsets, kernel_percpu_size,
                        validate_symbol_crc, resolver_context,
                        module_versions, module_version_count,
                        requires_module_versions, &module_metadata,
                        &shared_data_symbol,
                        &symbol_value) != 0) {
                    goto cleanup;
                }
                relocation_symbol_value = symbol_value;
            }
            if (patch_relocation(
                    target, target_output_size,
                    section_offsets[relocation_section.info] +
                        (uint32_t)relocation_offset,
                    effective_relocation_type, relocation_symbol_value,
                    addend,
                    (uint64_t)target_base + relocation_offset +
                        (link ? (section_regions[relocation_section.info] ==
                                      ELF_REGION_PERCPU ? link->percpu_base :
                                                          link->guest_base) : 0U),
                    (uint64_t)(link ? link->guest_base : 0U) + code_size + data_size >
                            (uint64_t)(link ? link->percpu_base : 0U) + percpu_size
                        ? (uint64_t)(link ? link->guest_base : 0U) + code_size + data_size
                        : (uint64_t)(link ? link->percpu_base : 0U) + percpu_size,
                    shared_data_symbol) != 0) {
                goto cleanup;
            }
        }
    }
    if (got_slot_cursor != got_relocation_count) goto cleanup;

    if (find_entry_symbols(file, file_size, section_table_offset,
                           section_count, section_offsets, section_regions,
                           code_size, &init_offset, &exit_offset) != 0) {
        goto cleanup;
    }
    if ((init_offset != DRIVER_COMPAT_ELF64_ENTRY_ABSENT &&
         init_offset >= code_size) ||
        (exit_offset != DRIVER_COMPAT_ELF64_ENTRY_ABSENT &&
         exit_offset >= code_size))
        goto cleanup;
    if (collect_defined_exports(
            file, file_size, section_table_offset, section_count,
            section_offsets, section_regions, code_size, data_size,
            percpu_offset, export_filter, export_filter_context, link != 0,
            image_info) != 0) {
        goto cleanup;
    }
    if (module_metadata.has_module_version) {
        if (!module_metadata.module_version ||
            module_metadata.module_version_length == 0 ||
            module_metadata.module_version_length >=
                DRIVER_COMPAT_ELF64_MODULE_VERSION_MAX)
            goto cleanup;
        for (uint32_t i = 0; i < module_metadata.module_version_length; ++i)
            image_info->module_version[i] =
                module_metadata.module_version[i];
        image_info->module_version[
            module_metadata.module_version_length] = '\0';
        image_info->module_version_length =
            module_metadata.module_version_length;
    } else {
        image_info->module_version_length = 0;
    }

    image_info->code_size = code_size;
    image_info->readonly_data_size = readonly_data_size;
    image_info->data_size = data_size;
    image_info->init_offset = init_offset;
    image_info->exit_offset = exit_offset;
    image_info->hostcall_thunk_start = hostcall_thunk_start;
    image_info->hostcall_count = hostcall_count;
    image_info->percpu_offset = percpu_offset;
    image_info->percpu_size = percpu_size;
    image_info->module_percpu_offset = percpu_section_index ? module_percpu_offset : 0U;
    image_info->module_percpu_size = percpu_section_index
        ? percpu_size - (module_percpu_offset - percpu_offset) : 0U;
    image_info->module_percpu_alignment = module_percpu_alignment;
    for (uint32_t i = 0; i < DRIVER_COMPAT_ELF64_KERNEL_DATA_SLOT_COUNT; ++i)
        image_info->kernel_data_slot_offsets[i] =
            kernel_data_slot_offsets[i];
    for (uint32_t i = 0; i < hostcall_count; ++i)
        image_info->hostcall_ids[i] = hostcall_ids[i];
    result = 0;

cleanup:
    if (result != 0) {
        if (code_output &&
            code_capacity <= DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX)
            for (uint32_t i = 0; i < code_capacity; ++i)
                code_output[i] = 0;
        if (data_output &&
            data_capacity <= DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX)
            for (uint32_t i = 0; i < data_capacity; ++i)
                data_output[i] = 0;
        image_info->code_size = 0;
        image_info->readonly_data_size = 0;
        image_info->data_size = 0;
        image_info->init_offset = DRIVER_COMPAT_ELF64_ENTRY_ABSENT;
        image_info->exit_offset = DRIVER_COMPAT_ELF64_ENTRY_ABSENT;
        image_info->hostcall_thunk_start = 0;
        image_info->hostcall_count = 0;
        image_info->percpu_offset = 0;
        image_info->percpu_size = 0;
        image_info->module_percpu_offset = 0;
        image_info->module_percpu_size = 0;
        image_info->module_percpu_alignment = 0;
        for (uint32_t i = 0;
             i < DRIVER_COMPAT_ELF64_KERNEL_DATA_SLOT_COUNT; ++i)
            image_info->kernel_data_slot_offsets[i] = UINT32_MAX;
        image_info->module_version_length = 0;
        image_info->export_count = 0;
        for (uint32_t i = 0; i < DRIVER_COMPAT_ELF64_MODULE_VERSION_MAX; ++i)
            image_info->module_version[i] = 0;
        for (uint32_t i = 0; i < DRIVER_COMPAT_ELF64_EXPORT_MAX; ++i)
            image_info->exports[i] = (driver_compat_elf64_export_t){0};
        for (uint32_t i = 0; i < DRIVER_COMPAT_ELF64_IMPORT_MAX; ++i)
            image_info->hostcall_ids[i] = 0;
    }
    return result;
}

int driver_compat_elf64_load_linux_x86_64_filtered(
    const uint8_t *file, uint64_t file_size, const char *expected_vermagic,
    driver_compat_elf64_import_resolver_t resolve_import,
    driver_compat_elf64_percpu_resolver_t resolve_percpu,
    driver_compat_elf64_kernel_data_resolver_t resolve_kernel_data,
    uint32_t kernel_percpu_size,
    driver_compat_elf64_symbol_crc_validator_t validate_symbol_crc,
    driver_compat_elf64_export_filter_t export_filter,
    void *export_filter_context, void *resolver_context,
    uint8_t *code_output, uint32_t code_capacity,
    uint8_t *data_output, uint32_t data_capacity,
    driver_compat_elf64_image_info_t *image_info) {
    return load_linux_x86_64_filtered_with_helpers(
        file, file_size, expected_vermagic, resolve_import, resolve_percpu,
        resolve_kernel_data, kernel_percpu_size, validate_symbol_crc,
        export_filter, export_filter_context, resolver_context, code_output,
        code_capacity, data_output, data_capacity, image_info, 0, 0, 0);
}

int driver_compat_elf64_link_linux_x86_64(
    const uint8_t *file, uint64_t file_size, const char *expected_vermagic,
    driver_compat_elf64_import_resolver_t resolve_import,
    driver_compat_elf64_percpu_resolver_t resolve_percpu,
    driver_compat_elf64_kernel_data_resolver_t resolve_kernel_data,
    uint32_t kernel_percpu_size,
    driver_compat_elf64_symbol_crc_validator_t validate_symbol_crc,
    driver_compat_elf64_export_filter_t export_filter, void *export_filter_context,
    void *resolver_context, const driver_compat_elf64_link_options_t *link,
    uint8_t *code_output, uint32_t code_capacity,
    uint8_t *data_output, uint32_t data_capacity,
    driver_compat_elf64_image_info_t *image_info) {
    return driver_compat_elf64_link_linux_x86_64_with_helpers(
        file, file_size, expected_vermagic, resolve_import, resolve_percpu,
        resolve_kernel_data, kernel_percpu_size, validate_symbol_crc,
        export_filter, export_filter_context, resolver_context, link, 0, 0,
        code_output, code_capacity, data_output, data_capacity, image_info);
}

int driver_compat_elf64_link_linux_x86_64_with_helpers(
    const uint8_t *file, uint64_t file_size, const char *expected_vermagic,
    driver_compat_elf64_import_resolver_t resolve_import,
    driver_compat_elf64_percpu_resolver_t resolve_percpu,
    driver_compat_elf64_kernel_data_resolver_t resolve_kernel_data,
    uint32_t kernel_percpu_size,
    driver_compat_elf64_symbol_crc_validator_t validate_symbol_crc,
    driver_compat_elf64_export_filter_t export_filter, void *export_filter_context,
    void *resolver_context, const driver_compat_elf64_link_options_t *link,
    const driver_compat_elf64_hostcall_dependency_t *dependencies,
    uint32_t dependency_count, uint8_t *code_output, uint32_t code_capacity,
    uint8_t *data_output, uint32_t data_capacity,
    driver_compat_elf64_image_info_t *image_info) {
    if (!link || link->guest_base >= DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX ||
        (dependency_count && !dependencies)) return -1;
    driver_compat_elf64_link_options_t options = *link;
    return load_linux_x86_64_filtered_with_helpers(
        file, file_size, expected_vermagic, resolve_import, resolve_percpu,
        resolve_kernel_data, kernel_percpu_size, validate_symbol_crc,
        export_filter, export_filter_context, resolver_context, code_output,
        code_capacity, data_output, data_capacity, image_info, dependencies,
        dependency_count, &options);
}

int driver_compat_elf64_link_hostcall_thunks(
    uint8_t *code, uint32_t code_capacity, uint32_t module_guest_base,
    const driver_compat_elf64_image_info_t *info, uint32_t broker_guest_base,
    const uint32_t *broker_ids, uint32_t broker_count) {
    if (!code || !info || info->code_size > code_capacity ||
        info->hostcall_count > DRIVER_COMPAT_ELF64_IMPORT_MAX ||
        broker_count > DRIVER_COMPAT_X64_HOSTCALL_MAX ||
        (broker_count && !broker_ids) ||
        (uint64_t)module_guest_base + info->code_size > broker_guest_base ||
        (uint64_t)broker_guest_base + (uint64_t)broker_count * ELF_HOSTCALL_THUNK_SIZE >
            DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX ||
        info->hostcall_thunk_start > info->code_size ||
        info->hostcall_count > (info->code_size - info->hostcall_thunk_start) /
                                   ELF_HOSTCALL_THUNK_SIZE ||
        ranges_overlap(code, info->code_size, info, sizeof(*info)) ||
        ranges_overlap(code, info->code_size, broker_ids,
                       (uint64_t)broker_count * sizeof(*broker_ids)))
        return -1;
    for (uint32_t i = 0; i < broker_count; ++i) {
        if (broker_ids[i] == DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID) return -1;
        for (uint32_t j = 0; j < i; ++j)
            if (broker_ids[i] == broker_ids[j]) return -1;
    }
    for (uint32_t i = 0; i < info->hostcall_count; ++i) {
        uint32_t offset = info->hostcall_thunk_start + i * ELF_HOSTCALL_THUNK_SIZE;
        const uint8_t *thunk = code + offset;
        uint32_t index = 0;
        if (thunk[0] != 0x0FU || thunk[1] != 0x0BU || thunk[6] != 0xC3U ||
            read_u32_le(thunk + 2U) != info->hostcall_ids[i]) return -1;
        while (index < broker_count && broker_ids[index] != info->hostcall_ids[i]) ++index;
        if (index == broker_count) return -1;
        int64_t displacement = (int64_t)broker_guest_base +
            (int64_t)index * ELF_HOSTCALL_THUNK_SIZE -
            ((int64_t)module_guest_base + offset + 5);
        if (displacement < INT32_MIN || displacement > INT32_MAX) return -1;
    }
    for (uint32_t i = 0; i < info->hostcall_count; ++i) {
        uint32_t offset = info->hostcall_thunk_start + i * ELF_HOSTCALL_THUNK_SIZE;
        uint32_t index = 0;
        while (broker_ids[index] != info->hostcall_ids[i]) ++index;
        int64_t displacement = (int64_t)broker_guest_base +
            (int64_t)index * ELF_HOSTCALL_THUNK_SIZE -
            ((int64_t)module_guest_base + offset + 5);
        uint32_t encoded = (uint32_t)(int32_t)displacement;
        code[offset] = 0xE9U;
        for (uint32_t byte = 0; byte < 4U; ++byte)
            code[offset + 1U + byte] = (uint8_t)(encoded >> (byte * 8U));
        code[offset + 5U] = code[offset + 6U] = 0x90U;
    }
    return 0;
}

int driver_compat_elf64_load_linux_x86_64(
    const uint8_t *file, uint64_t file_size, const char *expected_vermagic,
    driver_compat_elf64_import_resolver_t resolve_import,
    driver_compat_elf64_percpu_resolver_t resolve_percpu,
    driver_compat_elf64_kernel_data_resolver_t resolve_kernel_data,
    uint32_t kernel_percpu_size,
    driver_compat_elf64_symbol_crc_validator_t validate_symbol_crc,
    void *resolver_context, uint8_t *code_output, uint32_t code_capacity,
    uint8_t *data_output, uint32_t data_capacity,
    driver_compat_elf64_image_info_t *image_info) {
    return driver_compat_elf64_load_linux_x86_64_filtered(
        file, file_size, expected_vermagic, resolve_import, resolve_percpu,
        resolve_kernel_data, kernel_percpu_size, validate_symbol_crc, 0, 0,
        resolver_context, code_output, code_capacity, data_output,
        data_capacity, image_info);
}

static void erase_bytes(uint8_t *bytes, uint32_t size) {
    volatile uint8_t *output = bytes;
    if (!bytes) return;
    for (uint32_t i = 0; i < size; ++i) output[i] = 0;
}

static void clear_image_info(driver_compat_elf64_image_info_t *image_info) {
    if (!image_info) return;
    image_info->code_size = 0;
    image_info->readonly_data_size = 0;
    image_info->data_size = 0;
    image_info->init_offset = DRIVER_COMPAT_ELF64_ENTRY_ABSENT;
    image_info->exit_offset = DRIVER_COMPAT_ELF64_ENTRY_ABSENT;
    image_info->hostcall_thunk_start = 0;
    image_info->hostcall_count = 0;
    image_info->percpu_offset = 0;
    image_info->percpu_size = 0;
    image_info->module_percpu_offset = 0;
    image_info->module_percpu_size = 0;
    image_info->module_percpu_alignment = 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_ELF64_KERNEL_DATA_SLOT_COUNT; ++i)
        image_info->kernel_data_slot_offsets[i] = UINT32_MAX;
    image_info->module_version_length = 0;
    image_info->export_count = 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_ELF64_MODULE_VERSION_MAX; ++i)
        image_info->module_version[i] = 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_ELF64_EXPORT_MAX; ++i)
        image_info->exports[i] = (driver_compat_elf64_export_t){0};
    for (uint32_t i = 0; i < DRIVER_COMPAT_ELF64_IMPORT_MAX; ++i)
        image_info->hostcall_ids[i] = 0;
}

static int guest_instruction_boundary(
    const driver_compat_x64_instance_t *instance, uint32_t offset) {
    const uint8_t *boundaries;
    uint32_t capacity;
    if (!instance || offset >= instance->code_size) return 0;
    boundaries = instance->external_instruction_boundaries
        ? instance->external_instruction_boundaries
        : instance->instruction_boundaries;
    capacity = instance->external_instruction_boundaries
        ? instance->external_instruction_boundary_capacity
        : DRIVER_COMPAT_X64_BOUNDARY_BYTES;
    if ((offset >> 3) >= capacity) return 0;
    return (boundaries[offset >> 3] &
            (uint8_t)(1U << (offset & 7U))) != 0;
}

int driver_compat_elf64_load_linux_x86_64_instance_with_helpers(
    driver_compat_x64_instance_t *instance, const uint8_t *file,
    uint64_t file_size, const char *expected_vermagic,
    driver_compat_elf64_import_resolver_t resolve_import,
    driver_compat_elf64_percpu_resolver_t resolve_percpu,
    driver_compat_elf64_kernel_data_resolver_t resolve_kernel_data,
    uint32_t kernel_percpu_size,
    driver_compat_elf64_symbol_crc_validator_t validate_symbol_crc,
    driver_compat_elf64_export_filter_t export_filter,
    void *export_filter_context,
    void *resolver_context, uint8_t *code_scratch, uint32_t code_capacity,
    uint8_t *data_scratch, uint32_t data_capacity,
    driver_compat_elf64_image_info_t *image_info,
    const driver_compat_elf64_hostcall_dependency_t *dependencies,
    uint32_t dependency_count) {
    uint64_t guest_gs_base;
    if (!instance || !image_info || !file || !code_scratch ||
        (data_capacity && !data_scratch) ||
        instance->state != DRIVER_COMPAT_X64_EMPTY ||
        code_capacity > DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX ||
        data_capacity > DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX ||
        ranges_overlap(image_info, sizeof(*image_info), instance,
                       sizeof(*instance)) ||
        ranges_overlap(image_info, sizeof(*image_info), file, file_size) ||
        ranges_overlap(image_info, sizeof(*image_info), code_scratch,
                       code_capacity) ||
        ranges_overlap(image_info, sizeof(*image_info), data_scratch,
                       data_capacity) ||
        ranges_overlap(instance, sizeof(*instance), file, file_size) ||
        ranges_overlap(instance, sizeof(*instance), code_scratch,
                       code_capacity) ||
        ranges_overlap(instance, sizeof(*instance), data_scratch,
                       data_capacity) ||
        ranges_overlap(file, file_size, code_scratch, code_capacity) ||
        ranges_overlap(file, file_size, data_scratch, data_capacity) ||
        ranges_overlap(code_scratch, code_capacity, data_scratch,
                       data_capacity))
        return -1;

    if (load_linux_x86_64_filtered_with_helpers(
            file, file_size, expected_vermagic, resolve_import,
            resolve_percpu, resolve_kernel_data, kernel_percpu_size,
            validate_symbol_crc, export_filter, export_filter_context,
            resolver_context, code_scratch, code_capacity,
            data_scratch, data_capacity, image_info, dependencies,
            dependency_count, 0) != 0) {
        erase_bytes(code_scratch, code_capacity);
        erase_bytes(data_scratch, data_capacity);
        return -1;
    }
    guest_gs_base = image_info->percpu_size
        ? (uint64_t)image_info->code_size + image_info->percpu_offset
        : 0U;

    if (driver_compat_x64_init_protected_with_hostcall_start(
            instance, code_scratch, image_info->code_size, data_scratch,
            image_info->data_size,
            image_info->readonly_data_size, image_info->hostcall_ids,
            image_info->hostcall_count,
            image_info->hostcall_thunk_start) != 0 ||
        driver_compat_x64_set_segment_bases(
            instance, 0U, guest_gs_base, 0U) != 0 ||
        (image_info->init_offset != DRIVER_COMPAT_ELF64_ENTRY_ABSENT &&
         !guest_instruction_boundary(instance, image_info->init_offset)) ||
        (image_info->exit_offset != DRIVER_COMPAT_ELF64_ENTRY_ABSENT &&
         !guest_instruction_boundary(instance, image_info->exit_offset))) {
        driver_compat_x64_destroy(instance);
        clear_image_info(image_info);
        erase_bytes(code_scratch, code_capacity);
        erase_bytes(data_scratch, data_capacity);
        return -1;
    }

    erase_bytes(code_scratch, code_capacity);
    erase_bytes(data_scratch, data_capacity);
    return 0;
}

int driver_compat_elf64_load_linux_x86_64_instance_filtered(
    driver_compat_x64_instance_t *instance, const uint8_t *file,
    uint64_t file_size, const char *expected_vermagic,
    driver_compat_elf64_import_resolver_t resolve_import,
    driver_compat_elf64_percpu_resolver_t resolve_percpu,
    driver_compat_elf64_kernel_data_resolver_t resolve_kernel_data,
    uint32_t kernel_percpu_size,
    driver_compat_elf64_symbol_crc_validator_t validate_symbol_crc,
    driver_compat_elf64_export_filter_t export_filter,
    void *export_filter_context, void *resolver_context,
    uint8_t *code_scratch, uint32_t code_capacity,
    uint8_t *data_scratch, uint32_t data_capacity,
    driver_compat_elf64_image_info_t *image_info) {
    return driver_compat_elf64_load_linux_x86_64_instance_with_helpers(
        instance, file, file_size, expected_vermagic, resolve_import,
        resolve_percpu, resolve_kernel_data, kernel_percpu_size,
        validate_symbol_crc, export_filter, export_filter_context,
        resolver_context, code_scratch, code_capacity, data_scratch,
        data_capacity, image_info, 0, 0);
}

int driver_compat_elf64_load_linux_x86_64_instance(
    driver_compat_x64_instance_t *instance, const uint8_t *file,
    uint64_t file_size, const char *expected_vermagic,
    driver_compat_elf64_import_resolver_t resolve_import,
    driver_compat_elf64_percpu_resolver_t resolve_percpu,
    driver_compat_elf64_kernel_data_resolver_t resolve_kernel_data,
    uint32_t kernel_percpu_size,
    driver_compat_elf64_symbol_crc_validator_t validate_symbol_crc,
    void *resolver_context, uint8_t *code_scratch, uint32_t code_capacity,
    uint8_t *data_scratch, uint32_t data_capacity,
    driver_compat_elf64_image_info_t *image_info) {
    return driver_compat_elf64_load_linux_x86_64_instance_filtered(
        instance, file, file_size, expected_vermagic, resolve_import,
        resolve_percpu, resolve_kernel_data, kernel_percpu_size,
        validate_symbol_crc, 0, 0, resolver_context, code_scratch,
        code_capacity, data_scratch, data_capacity, image_info);
}
