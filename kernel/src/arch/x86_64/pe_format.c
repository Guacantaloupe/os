#include "pe.h"

#include "../../string.h"

#define PE64_PAGE_SIZE 4096U
#define PE64_MACHINE_AMD64 0x8664U
#define PE64_SIGNATURE 0x00004550U
#define PE64_OPTIONAL_MAGIC 0x020BU
#define PE64_FILE_EXECUTABLE 0x0002U
#define PE64_SECTION_EXECUTE 0x20000000U
#define PE64_SECTION_WRITE 0x80000000U
#define PE64_DIRECTORY_OFFSET 112U
#define PE64_IMPORT_DIRECTORY 1U
#define PE64_EXPORT_DIRECTORY 0U
#define PE64_SECURITY_DIRECTORY 4U
#define PE64_ORDINAL_FLAG (1ULL << 63)
#define PE64_IMPORT_DESCRIPTOR_SIZE 20U
#define PE64_IMPORT_MODULE_NAME_MAX 260U
#define PE64_RELOCATION_LIMIT (1U << 20)
#define PE64_USER_TOP 0x0000800000000000ULL

typedef struct {
    uint64_t start;
    uint64_t end;
} pe64_range_t;

static int pe64_range_inside(uint64_t offset, uint64_t length, uint64_t size) {
    return offset <= size && length <= size - offset;
}

static int pe64_power_of_two(uint32_t value) {
    return value && !(value & (value - 1U));
}

static uint16_t pe64_u16(const uint8_t *bytes, uint64_t offset) {
    uint16_t value;
    memcpy(&value, bytes + offset, sizeof(value));
    return value;
}

static uint32_t pe64_u32(const uint8_t *bytes, uint64_t offset) {
    uint32_t value;
    memcpy(&value, bytes + offset, sizeof(value));
    return value;
}

static uint64_t pe64_u64(const uint8_t *bytes, uint64_t offset) {
    uint64_t value;
    memcpy(&value, bytes + offset, sizeof(value));
    return value;
}

static int pe64_rva_backed_by_file(const pe64_image_info_t *info,
                                   uint32_t rva, uint32_t length) {
    if (!rva || !length) return 0;
    if (rva < info->headers_size &&
        length <= info->headers_size - rva) return 1;
    for (uint16_t i = 0; i < info->section_count; ++i) {
        const pe64_section_t *section = &info->sections[i];
        if (rva < section->virtual_address ||
            rva - section->virtual_address > section->raw_size) continue;
        uint32_t delta = rva - section->virtual_address;
        if (length <= section->raw_size - delta) return 1;
    }
    return 0;
}

static int pe64_rva_to_file(const pe64_image_info_t *info, uint32_t rva,
                            uint64_t length, uint64_t *offset_out,
                            uint64_t *available_out) {
    if (!info || !rva || !offset_out || !available_out ||
        info->section_count > PE64_SECTION_LIMIT ||
        info->headers_size > info->image_size) return -1;
    if (rva < info->headers_size) {
        *offset_out = rva;
        *available_out = info->headers_size - rva;
        return length <= *available_out ? 0 : -1;
    }
    for (uint16_t i = 0; i < info->section_count; ++i) {
        const pe64_section_t *section = &info->sections[i];
        if (rva < section->virtual_address ||
            rva - section->virtual_address >= section->raw_size) continue;
        uint64_t delta = rva - section->virtual_address;
        *offset_out = (uint64_t)section->raw_offset + delta;
        *available_out = section->raw_size - delta;
        return length <= *available_out ? 0 : -1;
    }
    return -1;
}

static int pe64_copy_ascii_rva(const uint8_t *image,
                               const pe64_image_info_t *info, uint32_t rva,
                               char *output, uint32_t capacity) {
    uint64_t file_offset = 0, available = 0;
    if (!output || capacity < 2 ||
        pe64_rva_to_file(info, rva, 1, &file_offset, &available) != 0)
        return -1;
    if (available > capacity) available = capacity;
    for (uint64_t i = 0; i < available; ++i) {
        uint8_t c = image[file_offset + i];
        if (c == 0) {
            if (!i) return -1;
            output[i] = '\0';
            return 0;
        }
        if (c > 0x7FU || c < 0x20U) return -1;
        output[i] = (char)c;
    }
    return -1;
}

static int pe64_rva_mapped(const pe64_image_info_t *info, uint32_t rva) {
    if (rva < info->headers_size) return 1;
    for (uint16_t i = 0; i < info->section_count; ++i) {
        const pe64_section_t *section = &info->sections[i];
        uint32_t span = section->virtual_size > section->raw_size
            ? section->virtual_size : section->raw_size;
        if (rva >= section->virtual_address &&
            rva - section->virtual_address < span) return 1;
    }
    return 0;
}

static int pe64_rva_range_mapped(const pe64_image_info_t *info,
                                 uint32_t rva, uint32_t length) {
    if (!length || rva > info->image_size ||
        length > info->image_size - rva) return 0;
    if (rva < info->headers_size && length <= info->headers_size - rva)
        return 1;
    for (uint16_t i = 0; i < info->section_count; ++i) {
        const pe64_section_t *section = &info->sections[i];
        uint32_t span = section->virtual_size > section->raw_size
            ? section->virtual_size : section->raw_size;
        if (rva < section->virtual_address ||
            rva - section->virtual_address > span) continue;
        uint32_t delta = rva - section->virtual_address;
        if (length <= span - delta) return 1;
    }
    return 0;
}

int pe64_inspect_image(const void *image, uint64_t image_size,
                       pe64_image_info_t *info) {
    if (!image || !info || image_size < 64) return -1;
    const uint8_t *bytes = image;
    if (pe64_u16(bytes, 0) != 0x5A4DU) return -1; /* MZ */
    uint32_t nt_offset = pe64_u32(bytes, 0x3CU);
    if (!pe64_range_inside(nt_offset, 4U + 20U, image_size) ||
        pe64_u32(bytes, nt_offset) != PE64_SIGNATURE) return -1;

    uint64_t file_header = (uint64_t)nt_offset + 4U;
    uint16_t machine = pe64_u16(bytes, file_header);
    uint16_t section_count = pe64_u16(bytes, file_header + 2U);
    uint16_t optional_size = pe64_u16(bytes, file_header + 16U);
    uint16_t characteristics = pe64_u16(bytes, file_header + 18U);
    uint64_t optional = file_header + 20U;
    if (machine != PE64_MACHINE_AMD64 || !section_count ||
        section_count > PE64_SECTION_LIMIT ||
        !(characteristics & PE64_FILE_EXECUTABLE) || optional_size < 112U ||
        !pe64_range_inside(optional, optional_size, image_size) ||
        pe64_u16(bytes, optional) != PE64_OPTIONAL_MAGIC) return -1;

    memset(info, 0, sizeof(*info));
    info->characteristics = characteristics;
    info->section_count = section_count;
    info->entry_rva = pe64_u32(bytes, optional + 16U);
    info->preferred_base = pe64_u64(bytes, optional + 24U);
    info->section_alignment = pe64_u32(bytes, optional + 32U);
    info->file_alignment = pe64_u32(bytes, optional + 36U);
    info->image_size = pe64_u32(bytes, optional + 56U);
    info->headers_size = pe64_u32(bytes, optional + 60U);
    info->subsystem = pe64_u16(bytes, optional + 68U);
    uint32_t directory_count = pe64_u32(bytes, optional + 108U);
    if (!pe64_power_of_two(info->section_alignment) ||
        info->section_alignment < PE64_PAGE_SIZE ||
        !pe64_power_of_two(info->file_alignment) ||
        info->file_alignment < 512U ||
        info->file_alignment > info->section_alignment ||
        info->image_size == 0 ||
        (info->image_size & (info->section_alignment - 1U)) ||
        !info->headers_size ||
        (info->headers_size & (info->file_alignment - 1U)) ||
        info->headers_size > image_size ||
        info->headers_size > info->image_size ||
        info->preferred_base < 0x10000U ||
        (info->preferred_base & (PE64_PAGE_SIZE - 1U)) ||
        directory_count > PE64_DIRECTORY_COUNT ||
        PE64_DIRECTORY_OFFSET + (uint64_t)directory_count * 8U > optional_size)
        return -1;

    for (uint32_t i = 0; i < directory_count; ++i) {
        uint64_t offset = optional + PE64_DIRECTORY_OFFSET + (uint64_t)i * 8U;
        info->directories[i].rva = pe64_u32(bytes, offset);
        info->directories[i].size = pe64_u32(bytes, offset + 4U);
        if ((!info->directories[i].rva) != (!info->directories[i].size))
            return -1;
        if (info->directories[i].rva) {
            /* IMAGE_DIRECTORY_ENTRY_SECURITY is a file offset, unlike the
             * other PE data directories which contain an RVA. Authenticode
             * bytes are metadata and are not mapped into the guest image. */
            if (i == PE64_SECURITY_DIRECTORY) {
                if ((info->directories[i].rva & 7U) ||
                    !pe64_range_inside(info->directories[i].rva,
                                       info->directories[i].size,
                                       image_size))
                    return -1;
            } else if (!pe64_range_inside(info->directories[i].rva,
                                          info->directories[i].size,
                                          info->image_size)) {
                return -1;
            }
        }
    }

    uint64_t section_table = optional + optional_size;
    uint64_t section_table_size = (uint64_t)section_count * 40U;
    if (!pe64_range_inside(section_table, section_table_size, image_size) ||
        section_table + section_table_size > info->headers_size) return -1;
    pe64_range_t virtual_ranges[PE64_SECTION_LIMIT];
    pe64_range_t raw_ranges[PE64_SECTION_LIMIT];
    int entry_executable = 0;
    for (uint16_t i = 0; i < section_count; ++i) {
        uint64_t offset = section_table + (uint64_t)i * 40U;
        pe64_section_t *section = &info->sections[i];
        section->virtual_size = pe64_u32(bytes, offset + 8U);
        section->virtual_address = pe64_u32(bytes, offset + 12U);
        section->raw_size = pe64_u32(bytes, offset + 16U);
        section->raw_offset = pe64_u32(bytes, offset + 20U);
        section->characteristics = pe64_u32(bytes, offset + 36U);
        uint32_t mapped_size = section->virtual_size > section->raw_size
            ? section->virtual_size : section->raw_size;
        if (!mapped_size ||
            (section->virtual_address & (info->section_alignment - 1U)) ||
            section->virtual_address < info->headers_size ||
            !pe64_range_inside(section->virtual_address, mapped_size,
                               info->image_size) ||
            (section->raw_size &&
             ((section->raw_offset & (info->file_alignment - 1U)) ||
              (section->raw_size & (info->file_alignment - 1U)) ||
              section->raw_offset < info->headers_size ||
              !pe64_range_inside(section->raw_offset, section->raw_size,
                                 image_size))) ||
            ((section->characteristics &
              (PE64_SECTION_EXECUTE | PE64_SECTION_WRITE)) ==
             (PE64_SECTION_EXECUTE | PE64_SECTION_WRITE))) return -1;
        uint64_t segment_end = (uint64_t)section->virtual_address + mapped_size;
        uint64_t aligned_end =
            (segment_end + info->section_alignment - 1U) &
            ~((uint64_t)info->section_alignment - 1U);
        if (aligned_end > info->image_size) return -1;
        virtual_ranges[i].start = section->virtual_address;
        virtual_ranges[i].end = aligned_end;
        raw_ranges[i].start = section->raw_offset;
        raw_ranges[i].end = (uint64_t)section->raw_offset + section->raw_size;
        if ((section->characteristics & PE64_SECTION_EXECUTE) &&
            info->entry_rva >= section->virtual_address &&
            (uint64_t)info->entry_rva < segment_end)
            entry_executable = 1;
        for (uint16_t j = 0; j < i; ++j) {
            if (virtual_ranges[i].start < virtual_ranges[j].end &&
                virtual_ranges[j].start < virtual_ranges[i].end) return -1;
            if (section->raw_size && info->sections[j].raw_size &&
                raw_ranges[i].start < raw_ranges[j].end &&
                raw_ranges[j].start < raw_ranges[i].end) return -1;
        }
    }
    if (!entry_executable &&
        !(info->entry_rva == 0 && (characteristics & PE64_FILE_DLL)))
        return -1;
    for (uint32_t i = 0; i < directory_count; ++i) {
        pe64_directory_t *directory = &info->directories[i];
        if (i == 4U && directory->rva) {
            /* IMAGE_DIRECTORY_ENTRY_SECURITY stores a file offset, not an
             * RVA, and its certificate table is not mapped into the image. */
            if (!pe64_range_inside(directory->rva, directory->size,
                                   image_size)) return -1;
        } else if (directory->rva &&
            !pe64_rva_backed_by_file(info, directory->rva, directory->size))
            return -1;
    }
    return 0;
}

int pe64_visit_imports(const void *image, uint64_t image_size,
                       const pe64_image_info_t *info,
                       pe64_import_visitor_t visitor, void *context) {
    if (!image || !info || !visitor) return -1;
    const uint8_t *bytes = image;
    if (info->directories[PE64_IMPORT_DIRECTORY].rva == 0 &&
        info->directories[PE64_IMPORT_DIRECTORY].size == 0) return 0;
    const pe64_directory_t *directory =
        &info->directories[PE64_IMPORT_DIRECTORY];
    if (!info->section_count || info->section_count > PE64_SECTION_LIMIT ||
        info->headers_size > info->image_size || !directory->rva ||
        directory->size < PE64_IMPORT_DESCRIPTOR_SIZE ||
        directory->size % PE64_IMPORT_DESCRIPTOR_SIZE ||
        !pe64_range_inside(directory->rva, directory->size,
                           info->image_size)) return -1;

    uint32_t module_count = 0;
    uint64_t descriptor_count =
        directory->size / PE64_IMPORT_DESCRIPTOR_SIZE;
    for (uint64_t d = 0; d < descriptor_count; ++d) {
        uint64_t desc_rva64 = (uint64_t)directory->rva +
                              d * PE64_IMPORT_DESCRIPTOR_SIZE;
        if (desc_rva64 > UINT32_MAX) return -1;
        uint64_t desc_offset = 0, desc_available = 0;
        if (pe64_rva_to_file(info, (uint32_t)desc_rva64,
                             PE64_IMPORT_DESCRIPTOR_SIZE, &desc_offset,
                             &desc_available) != 0 ||
            !pe64_range_inside(desc_offset, PE64_IMPORT_DESCRIPTOR_SIZE,
                               image_size)) return -1;
        (void)desc_available;
        uint32_t original_thunk = pe64_u32(bytes, desc_offset);
        uint32_t timestamp = pe64_u32(bytes, desc_offset + 4U);
        uint32_t forwarder_chain = pe64_u32(bytes, desc_offset + 8U);
        uint32_t name_rva = pe64_u32(bytes, desc_offset + 12U);
        uint32_t first_thunk = pe64_u32(bytes, desc_offset + 16U);
        if (!original_thunk && !timestamp && !forwarder_chain && !name_rva &&
            !first_thunk) return 0;
        if (!name_rva || !first_thunk ||
            ++module_count > PE64_IMPORT_MODULE_MAX) return -1;

        char module_name[PE64_IMPORT_MODULE_NAME_MAX];
        if (pe64_copy_ascii_rva(bytes, info, name_rva, module_name,
                                sizeof(module_name)) != 0) return -1;
        uint32_t lookup_rva = original_thunk ? original_thunk : first_thunk;
        int thunk_terminated = 0;
        for (uint32_t n = 0; n < PE64_IMPORTS_PER_MODULE_MAX; ++n) {
            uint64_t delta = (uint64_t)n * sizeof(uint64_t);
            uint64_t lookup_rva64 = (uint64_t)lookup_rva + delta;
            uint64_t iat_rva64 = (uint64_t)first_thunk + delta;
            if (lookup_rva64 > UINT32_MAX || iat_rva64 > UINT32_MAX)
                return -1;
            uint64_t lookup_offset = 0, lookup_available = 0;
            uint64_t iat_offset = 0, iat_available = 0;
            if (pe64_rva_to_file(info, (uint32_t)lookup_rva64,
                                 sizeof(uint64_t), &lookup_offset,
                                 &lookup_available) != 0 ||
                pe64_rva_to_file(info, (uint32_t)iat_rva64,
                                 sizeof(uint64_t), &iat_offset,
                                 &iat_available) != 0 ||
                !pe64_range_inside(lookup_offset, sizeof(uint64_t),
                                   image_size) ||
                !pe64_range_inside(iat_offset, sizeof(uint64_t), image_size))
                return -1;
            (void)lookup_available;
            (void)iat_available;
            uint64_t thunk = pe64_u64(bytes, lookup_offset);
            if (!thunk) {
                thunk_terminated = 1;
                break;
            }
            const char *symbol_name = 0;
            uint16_t ordinal = 0;
            char symbol_buffer[PE64_IMPORT_NAME_MAX];
            if (thunk & PE64_ORDINAL_FLAG) {
                if (thunk & ~(PE64_ORDINAL_FLAG | 0xFFFFULL)) return -1;
                ordinal = (uint16_t)thunk;
            } else {
                if (thunk > UINT32_MAX || thunk > UINT32_MAX - 2U)
                    return -1;
                uint64_t hint_offset = 0, hint_available = 0;
                if (pe64_rva_to_file(info, (uint32_t)thunk, 2,
                                     &hint_offset, &hint_available) != 0 ||
                    !pe64_range_inside(hint_offset, 2, image_size)) return -1;
                uint64_t name_rva64 = thunk + 2U;
                if (name_rva64 > UINT32_MAX ||
                    pe64_copy_ascii_rva(bytes, info, (uint32_t)name_rva64,
                                        symbol_buffer,
                                        sizeof(symbol_buffer)) != 0)
                    return -1;
                symbol_name = symbol_buffer;
            }
            int visit_rc = visitor(context, module_name, symbol_name,
                                   ordinal, (uint32_t)iat_rva64);
            if (visit_rc != 0) return visit_rc;
        }
        if (!thunk_terminated) return -1;
    }
    /* A valid import directory ends with an all-zero descriptor. */
    return -1;
}

static int pe64_ascii_equal(const char *a, const char *b) {
    if (!a || !b) return 0;
    for (uint32_t i = 0; i < PE64_IMPORT_NAME_MAX; ++i) {
        if (a[i] != b[i]) return 0;
        if (!a[i]) return 1;
    }
    return 0;
}

int pe64_lookup_export(const void *image, uint64_t image_size,
                       const pe64_image_info_t *info, const char *name,
                       uint32_t ordinal, int by_ordinal,
                       uint32_t *rva_out, char *forwarder_out,
                       uint32_t forwarder_capacity) {
    if (!image || !info || !rva_out || (by_ordinal != 0 && by_ordinal != 1) ||
        (by_ordinal && name) || (!by_ordinal && (!name || !*name)))
        return PE64_EXPORT_NOT_FOUND;
    *rva_out = 0;
    if (!by_ordinal) {
        uint32_t name_length = 0;
        while (name_length < PE64_IMPORT_NAME_MAX && name[name_length])
            ++name_length;
        if (!name_length || name_length == PE64_IMPORT_NAME_MAX)
            return PE64_EXPORT_NOT_FOUND;
    }

    const pe64_directory_t *directory =
        &info->directories[PE64_EXPORT_DIRECTORY];
    if (!directory->rva || directory->size < 40U ||
        !pe64_range_inside(directory->rva, directory->size,
                           info->image_size)) return PE64_EXPORT_NOT_FOUND;
    uint64_t export_offset = 0, available = 0;
    if (pe64_rva_to_file(info, directory->rva, 40U, &export_offset,
                         &available) != 0 ||
        !pe64_range_inside(export_offset, 40U, image_size))
        return PE64_EXPORT_NOT_FOUND;
    (void)available;
    const uint8_t *bytes = image;
    uint32_t ordinal_base = pe64_u32(bytes, export_offset + 16U);
    uint32_t function_count = pe64_u32(bytes, export_offset + 20U);
    uint32_t name_count = pe64_u32(bytes, export_offset + 24U);
    uint32_t functions_rva = pe64_u32(bytes, export_offset + 28U);
    uint32_t names_rva = pe64_u32(bytes, export_offset + 32U);
    uint32_t ordinals_rva = pe64_u32(bytes, export_offset + 36U);
    if (!function_count || function_count > 65536U ||
        name_count > function_count || name_count > 65536U ||
        !functions_rva || (name_count && (!names_rva || !ordinals_rva)))
        return PE64_EXPORT_NOT_FOUND;
    uint64_t functions_bytes = (uint64_t)function_count * 4U;
    uint64_t names_bytes = (uint64_t)name_count * 4U;
    uint64_t ordinals_bytes = (uint64_t)name_count * 2U;
    uint64_t functions_offset = 0, functions_available = 0;
    uint64_t names_offset = 0, names_available = 0;
    uint64_t ordinals_offset = 0, ordinals_available = 0;
    if (pe64_rva_to_file(info, functions_rva, functions_bytes,
                         &functions_offset, &functions_available) != 0 ||
        !pe64_range_inside(functions_offset, functions_bytes, image_size) ||
        (name_count &&
         (pe64_rva_to_file(info, names_rva, names_bytes, &names_offset,
                           &names_available) != 0 ||
          pe64_rva_to_file(info, ordinals_rva, ordinals_bytes,
                           &ordinals_offset, &ordinals_available) != 0 ||
          !pe64_range_inside(names_offset, names_bytes, image_size) ||
          !pe64_range_inside(ordinals_offset, ordinals_bytes, image_size))))
        return PE64_EXPORT_NOT_FOUND;
    (void)functions_available;
    (void)names_available;
    (void)ordinals_available;

    uint32_t function_index = UINT32_MAX;
    if (by_ordinal) {
        if (ordinal < ordinal_base || ordinal - ordinal_base >= function_count)
            return PE64_EXPORT_NOT_FOUND;
        function_index = ordinal - ordinal_base;
    } else {
        for (uint32_t i = 0; i < name_count; ++i) {
            uint32_t name_rva = pe64_u32(bytes, names_offset + (uint64_t)i * 4U);
            char export_name[PE64_IMPORT_NAME_MAX];
            if (pe64_copy_ascii_rva(bytes, info, name_rva, export_name,
                                    sizeof(export_name)) != 0)
                return PE64_EXPORT_NOT_FOUND;
            if (!pe64_ascii_equal(name, export_name)) continue;
            uint16_t name_ordinal =
                pe64_u16(bytes, ordinals_offset + (uint64_t)i * 2U);
            if (name_ordinal >= function_count)
                return PE64_EXPORT_NOT_FOUND;
            function_index = name_ordinal;
            break;
        }
        if (function_index == UINT32_MAX) return PE64_EXPORT_NOT_FOUND;
    }

    uint32_t function_rva = pe64_u32(
        bytes, functions_offset + (uint64_t)function_index * 4U);
    if (!function_rva || function_rva >= info->image_size)
        return PE64_EXPORT_NOT_FOUND;
    uint64_t export_end = (uint64_t)directory->rva + directory->size;
    if (function_rva >= directory->rva && function_rva < export_end) {
        uint64_t forwarder_bytes = export_end - function_rva;
        uint32_t copy_capacity = forwarder_capacity;
        if (forwarder_bytes < copy_capacity)
            copy_capacity = (uint32_t)forwarder_bytes;
        if (!forwarder_out || copy_capacity < 2U ||
            pe64_copy_ascii_rva(bytes, info, function_rva, forwarder_out,
                                copy_capacity) != 0)
            return PE64_EXPORT_NOT_FOUND;
        return PE64_EXPORT_FORWARDER;
    }
    if (!pe64_rva_mapped(info, function_rva))
        return PE64_EXPORT_NOT_FOUND;
    *rva_out = function_rva;
    return PE64_EXPORT_ADDRESS;
}

int pe64_parse_forwarder(const char *forwarder, uint32_t capacity,
                         pe64_forwarder_t *result) {
    if (!forwarder || !result || capacity < 2U) return -1;

    uint32_t length = 0;
    while (length < capacity && forwarder[length]) ++length;
    if (!length || length == capacity) return -1;

    uint32_t separator = UINT32_MAX;
    for (uint32_t i = 0; i < length; ++i) {
        unsigned char ch = (unsigned char)forwarder[i];
        if (ch < 0x21U || ch > 0x7EU) return -1;
        if (ch == '.') separator = i;
    }
    if (separator == UINT32_MAX || separator == 0U ||
        separator + 1U >= length || separator >= PE64_IMPORT_MODULE_MAX ||
        length - separator - 1U >= PE64_IMPORT_NAME_MAX)
        return -1;

    pe64_forwarder_t parsed = {0};
    memcpy(parsed.module_name, forwarder, separator);
    const char *symbol = forwarder + separator + 1U;
    uint32_t symbol_length = length - separator - 1U;
    if (symbol[0] == '#') {
        if (symbol_length < 2U) return -1;
        uint32_t ordinal = 0;
        for (uint32_t i = 1; i < symbol_length; ++i) {
            unsigned char ch = (unsigned char)symbol[i];
            if (ch < '0' || ch > '9') return -1;
            uint32_t digit = ch - '0';
            if (ordinal > (UINT16_MAX - digit) / 10U) return -1;
            ordinal = ordinal * 10U + digit;
        }
        parsed.ordinal = (uint16_t)ordinal;
        parsed.by_ordinal = 1U;
    } else {
        memcpy(parsed.symbol_name, symbol, symbol_length);
    }
    *result = parsed;
    return 0;
}

static int pe64_resolve_export_recursive(
    const pe64_module_image_t *module, const char *symbol_name,
    uint32_t ordinal, int by_ordinal,
    pe64_forwarded_module_resolver_t resolver, void *resolver_context,
    uint32_t depth, uint64_t *address_out) {
    if (!module || !module->image || !module->image_size || !module->info ||
        !address_out || depth > PE64_FORWARDER_DEPTH_MAX)
        return -1;

    uint32_t rva = 0;
    char forwarder[PE64_IMPORT_NAME_MAX];
    int rc = pe64_lookup_export(module->image, module->image_size,
                                module->info, symbol_name, ordinal,
                                by_ordinal, &rva, forwarder,
                                sizeof(forwarder));
    if (rc == PE64_EXPORT_ADDRESS) {
        if (rva >= module->info->image_size ||
            rva > UINT64_MAX - module->load_base)
            return -1;
        *address_out = module->load_base + rva;
        return 0;
    }
    if (rc != PE64_EXPORT_FORWARDER ||
        depth == PE64_FORWARDER_DEPTH_MAX || !resolver)
        return -1;

    pe64_forwarder_t target;
    if (pe64_parse_forwarder(forwarder, sizeof(forwarder), &target) != 0)
        return -1;
    pe64_module_image_t target_module = {0};
    if (resolver(resolver_context, target.module_name, &target_module) != 0)
        return -1;
    return pe64_resolve_export_recursive(
        &target_module, target.by_ordinal ? NULL : target.symbol_name,
        target.ordinal, target.by_ordinal, resolver, resolver_context,
        depth + 1U, address_out);
}

int pe64_resolve_export(const pe64_module_image_t *module,
                        const char *symbol_name, uint32_t ordinal,
                        int by_ordinal,
                        pe64_forwarded_module_resolver_t resolver,
                        void *resolver_context, uint64_t *address_out) {
    if (!address_out) return -1;
    *address_out = 0;
    return pe64_resolve_export_recursive(module, symbol_name, ordinal,
                                         by_ordinal, resolver,
                                         resolver_context, 0,
                                         address_out);
}

int pe64_visit_relocations(const void *image, uint64_t image_size,
                           const pe64_image_info_t *info,
                           pe64_relocation_visitor_t visitor,
                           void *context) {
    if (!image || !info || info->section_count > PE64_SECTION_LIMIT)
        return -1;
    const pe64_directory_t *directory =
        &info->directories[5U]; /* IMAGE_DIRECTORY_ENTRY_BASERELOC */
    if (!directory->rva && !directory->size) return 0;
    if (!directory->rva || directory->size < 8U ||
        !pe64_range_inside(directory->rva, directory->size,
                           info->image_size)) return -1;

    const uint8_t *bytes = image;
    uint64_t consumed = 0;
    uint32_t relocation_count = 0;
    while (consumed < directory->size) {
        if (directory->size - consumed < 8U) return -1;
        uint64_t block_rva64 = (uint64_t)directory->rva + consumed;
        if (block_rva64 > UINT32_MAX) return -1;
        uint64_t block_offset = 0, block_available = 0;
        if (pe64_rva_to_file(info, (uint32_t)block_rva64, 8U,
                             &block_offset, &block_available) != 0 ||
            !pe64_range_inside(block_offset, 8U, image_size)) return -1;
        (void)block_available;
        uint32_t page_rva = pe64_u32(bytes, block_offset);
        uint32_t block_size = pe64_u32(bytes, block_offset + 4U);
        if ((page_rva & 0xFFFU) || page_rva >= info->image_size ||
            block_size < 8U || ((block_size - 8U) & 1U) ||
            block_size > directory->size - consumed ||
            !pe64_rva_range_mapped(info, page_rva, 1U)) return -1;
        uint64_t complete_block_offset = 0, complete_block_available = 0;
        if (pe64_rva_to_file(info, (uint32_t)block_rva64, block_size,
                             &complete_block_offset,
                             &complete_block_available) != 0 ||
            complete_block_offset != block_offset ||
            !pe64_range_inside(complete_block_offset, block_size, image_size))
            return -1;
        (void)complete_block_available;
        uint32_t entries = (block_size - 8U) / 2U;
        for (uint32_t i = 0; i < entries; ++i) {
            uint16_t relocation = pe64_u16(
                bytes, block_offset + 8U + (uint64_t)i * 2U);
            uint16_t type = relocation >> 12;
            uint32_t target_rva = page_rva + (relocation & 0x0FFFU);
            if (type == 0) continue; /* IMAGE_REL_BASED_ABSOLUTE padding. */
            if (type != 10U || ++relocation_count > PE64_RELOCATION_LIMIT ||
                target_rva > UINT32_MAX - 7U ||
                !pe64_rva_range_mapped(info, target_rva, sizeof(uint64_t)))
                return -1;
            if (visitor) {
                int rc = visitor(context, target_rva, type);
                if (rc != 0) return rc;
            }
        }
        consumed += block_size;
    }
    return 0;
}

