#include "driver_compat_windows_pe.h"

#include <stddef.h>

#include "../src/arch/x86_64/pe.h"
#include "../src/string.h"

#define WINDOWS_PE_SECTION_READ 0x40000000U
#define WINDOWS_PE_SECTION_WRITE 0x80000000U
#define WINDOWS_PE_SECTION_EXECUTE 0x20000000U
#define WINDOWS_PE_FILE_EXECUTABLE 0x0002U
#define WINDOWS_PE_RELOC_DIR64 10U
#define WINDOWS_PE_LOAD_CONFIG_DIRECTORY 10U
#define WINDOWS_PE_LOAD_CONFIG_SECURITY_COOKIE_OFFSET 0x58U
#define WINDOWS_PE_LOAD_CONFIG_SECURITY_COOKIE_END 0x60U
#define WINDOWS_PE_LOAD_CONFIG_SIZE_FIELD_END 4U
#define WINDOWS_PE_SECURITY_COOKIE_DEFAULT 0x00002B992DDFA232ULL
#define WINDOWS_PE_SECURITY_COOKIE_MASK 0x0000FFFFFFFFFFFFULL
#define WINDOWS_PE_DRIVER_OBJECT_TYPE 4U
#define WINDOWS_PE_DRIVER_OBJECT_SIZE 0x150U
#define WINDOWS_PE_DRIVER_EXTENSION_PREFIX_SIZE 0x10U
#define WINDOWS_PE_DRIVER_EXTENSION_STORAGE_SIZE 0x100U
#define WINDOWS_PE_UNICODE_STRING_SIZE 0x10U
#define WINDOWS_PE_SERVICE_NAME_MAX_CHARS 255U
#define WINDOWS_PE_ENTRY_BOOTSTRAP_MAX 2048U
#define WINDOWS_PE_IRP_MJ_MAXIMUM_FUNCTION 0x1BU

enum {
    WINDOWS_PE_DRIVER_OBJECT_DEVICE_OBJECT_OFFSET = 8,
    WINDOWS_PE_DRIVER_OBJECT_FLAGS_OFFSET = 16,
    WINDOWS_PE_DRIVER_OBJECT_START_OFFSET = 24,
    WINDOWS_PE_DRIVER_OBJECT_SIZE_OFFSET = 32,
    WINDOWS_PE_DRIVER_OBJECT_SECTION_OFFSET = 40,
    WINDOWS_PE_DRIVER_OBJECT_EXTENSION_OFFSET = 48,
    WINDOWS_PE_DRIVER_OBJECT_NAME_OFFSET = 56,
    WINDOWS_PE_DRIVER_OBJECT_HARDWARE_DATABASE_OFFSET = 72,
    WINDOWS_PE_DRIVER_OBJECT_FAST_IO_OFFSET = 80,
    WINDOWS_PE_DRIVER_OBJECT_INIT_OFFSET = 88,
    WINDOWS_PE_DRIVER_OBJECT_START_IO_OFFSET = 96,
    WINDOWS_PE_DRIVER_OBJECT_UNLOAD_OFFSET = 104,
    WINDOWS_PE_DRIVER_OBJECT_MAJOR_FUNCTION_OFFSET = 112,
    WINDOWS_PE_DRIVER_EXTENSION_OBJECT_OFFSET = 0,
    WINDOWS_PE_DRIVER_EXTENSION_ADD_DEVICE_OFFSET = 8,
};

_Static_assert(WINDOWS_PE_DRIVER_OBJECT_MAJOR_FUNCTION_OFFSET +
                   (WINDOWS_PE_IRP_MJ_MAXIMUM_FUNCTION + 1U) * 8U ==
               WINDOWS_PE_DRIVER_OBJECT_SIZE,
               "Windows x64 DRIVER_OBJECT layout mismatch");
_Static_assert(WINDOWS_PE_DRIVER_EXTENSION_ADD_DEVICE_OFFSET + 8U ==
                   WINDOWS_PE_DRIVER_EXTENSION_PREFIX_SIZE,
               "Windows x64 DRIVER_EXTENSION prefix mismatch");

typedef struct {
    uint8_t *mapped_image;
    uint32_t image_size;
    uint64_t preferred_base;
} windows_pe_relocation_context_t;

typedef struct {
    uint8_t *mapped_image;
    uint32_t image_size;
    uint32_t *hostcall_ids;
    uint32_t hostcall_capacity;
    uint32_t hostcall_count;
    driver_compat_windows_import_resolver_t resolver;
    void *resolver_context;
} windows_pe_import_context_t;

static int windows_pe_span_overlap(const void *a, uint64_t a_size,
                                   const void *b, uint64_t b_size) {
    uintptr_t a_start = (uintptr_t)a;
    uintptr_t b_start = (uintptr_t)b;
    if (!a_size || !b_size) return 0;
    if (!a || !b || a_size > UINTPTR_MAX - a_start ||
        b_size > UINTPTR_MAX - b_start) return 1;
    return a_start < b_start + b_size && b_start < a_start + a_size;
}

static int windows_pe_outputs_disjoint(
    const void *file_image, uint64_t file_size,
    const void *mapped_image, uint32_t mapped_size,
    const void *code_ranges, uint64_t code_ranges_size,
    const void *memory_regions, uint64_t memory_regions_size,
    const void *hostcall_ids, uint64_t hostcall_ids_size,
    const uint32_t *code_count, const uint32_t *memory_count,
    const uint32_t *hostcall_count, const uint32_t *entry_rva) {
    const void *outputs[] = {
        code_count, memory_count, hostcall_count, entry_rva,
    };
    const void *buffers[] = {
        file_image, mapped_image, code_ranges, memory_regions, hostcall_ids,
    };
    const uint64_t buffer_sizes[] = {
        file_size, mapped_size, code_ranges_size, memory_regions_size,
        hostcall_ids_size,
    };
    for (uint32_t i = 0; i < 4U; ++i) {
        for (uint32_t j = 0; j < 5U; ++j)
            if (windows_pe_span_overlap(outputs[i], sizeof(uint32_t),
                                        buffers[j], buffer_sizes[j]))
                return 0;
        for (uint32_t j = i + 1U; j < 4U; ++j)
            if (windows_pe_span_overlap(outputs[i], sizeof(uint32_t),
                                        outputs[j], sizeof(uint32_t)))
                return 0;
    }
    return 1;
}

static uint64_t windows_pe_read_u64(const uint8_t *bytes) {
    uint64_t value = 0;
    for (uint32_t i = 0; i < 8U; ++i)
        value |= (uint64_t)bytes[i] << (i * 8U);
    return value;
}

static uint32_t windows_pe_read_u32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8U) |
        ((uint32_t)bytes[2] << 16U) | ((uint32_t)bytes[3] << 24U);
}

static uint16_t windows_pe_read_u16(const uint8_t *bytes) {
    return (uint16_t)bytes[0] | (uint16_t)((uint16_t)bytes[1] << 8U);
}

static void windows_pe_wipe(uint8_t *bytes, uint32_t size);

static void windows_pe_write_u64(uint8_t *bytes, uint64_t value) {
    for (uint32_t i = 0; i < 8U; ++i)
        bytes[i] = (uint8_t)(value >> (i * 8U));
}

static void windows_pe_write_u16(uint8_t *bytes, uint16_t value) {
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8U);
}

static void windows_pe_write_u32(uint8_t *bytes, uint32_t value) {
    for (uint32_t i = 0; i < 4U; ++i)
        bytes[i] = (uint8_t)(value >> (i * 8U));
}

static void windows_pe_write_unicode_string(
    uint8_t *bytes, uint32_t descriptor_offset, uint64_t buffer_guest_offset,
    uint32_t character_count) {
    uint32_t length_bytes = character_count * 2U;
    windows_pe_write_u16(bytes + descriptor_offset,
                         (uint16_t)length_bytes);
    windows_pe_write_u16(bytes + descriptor_offset + 2U,
                         (uint16_t)(length_bytes + 2U));
    windows_pe_write_u64(bytes + descriptor_offset + 8U,
                         buffer_guest_offset);
}

static uint32_t windows_pe_ascii_length(const char *string) {
    uint32_t length = 0;
    if (!string) return 0;
    while (string[length]) length++;
    return length;
}

static void windows_pe_copy_ascii_as_utf16(uint8_t *destination,
                                            const char *source,
                                            uint32_t character_count) {
    for (uint32_t i = 0; i < character_count; ++i)
        windows_pe_write_u16(destination + i * 2U,
                             (uint16_t)(uint8_t)source[i]);
}

static void windows_pe_copy_utf16(uint8_t *destination,
                                  const uint16_t *source,
                                  uint32_t character_count) {
    for (uint32_t i = 0; i < character_count; ++i)
        windows_pe_write_u16(destination + i * 2U, source[i]);
}

static int windows_pe_service_name_valid(const uint16_t *service_name,
                                         uint32_t character_count) {
    if (!service_name || !character_count ||
        character_count > WINDOWS_PE_SERVICE_NAME_MAX_CHARS)
        return 0;
    for (uint32_t i = 0; i < character_count; ++i) {
        uint16_t character = service_name[i];
        if (!character || character == '\\' || character == '/' ||
            character < 0x20U)
            return 0;
        if (character >= 0xD800U && character <= 0xDBFFU) {
            if (++i >= character_count || service_name[i] < 0xDC00U ||
                service_name[i] > 0xDFFFU)
                return 0;
        } else if (character >= 0xDC00U && character <= 0xDFFFU) {
            return 0;
        }
    }
    return 1;
}

static int windows_pe_guest_unicode_valid(
    const driver_compat_x64_instance_t *instance,
    const uint8_t descriptor[WINDOWS_PE_UNICODE_STRING_SIZE]) {
    uint8_t buffer[1024] = {0};
    uint16_t length = windows_pe_read_u16(descriptor);
    uint16_t maximum_length = windows_pe_read_u16(descriptor + 2U);
    uint64_t buffer_guest_offset = windows_pe_read_u64(descriptor + 8U);
    int valid = 0;
    if (!length || (length & 1U) || maximum_length < length ||
        maximum_length > sizeof(buffer) || !buffer_guest_offset)
        goto cleanup;
    if (driver_compat_x64_guest_copy_from(
            instance, buffer_guest_offset, buffer, maximum_length) == 0)
        valid = 1;

cleanup:
    windows_pe_wipe(buffer, sizeof(buffer));
    return valid;
}

static int windows_pe_callback_valid(
    const driver_compat_x64_instance_t *instance, uint64_t callback) {
    return callback == 0U ||
           driver_compat_x64_is_verified_entry(instance, callback);
}

static void windows_pe_wipe(uint8_t *bytes, uint32_t size) {
    if (!bytes) return;
    volatile uint8_t *wipe = bytes;
    for (uint32_t i = 0; i < size; ++i) wipe[i] = 0;
}

static int windows_pe_apply_relocation(void *opaque, uint32_t target_rva,
                                       uint16_t type) {
    windows_pe_relocation_context_t *context = opaque;
    uint64_t value;
    if (!context || type != WINDOWS_PE_RELOC_DIR64 ||
        target_rva > context->image_size ||
        sizeof(uint64_t) > context->image_size - target_rva)
        return -1;
    value = windows_pe_read_u64(context->mapped_image + target_rva);
    if (value < context->preferred_base) return -1;
    value -= context->preferred_base;
    /* Guest pointers are RVAs. Refuse absolute kernel/firmware pointers. */
    if (value > context->image_size) return -1;
    windows_pe_write_u64(context->mapped_image + target_rva, value);
    return 0;
}

static int windows_pe_resolve_import(void *opaque, const char *module_name,
                                     const char *symbol_name,
                                     uint16_t ordinal, uint32_t iat_rva) {
    windows_pe_import_context_t *context = opaque;
    uint32_t shim_id = DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID;
    uint32_t thunk_index;
    uint64_t guest_thunk;
    if (!context || !context->resolver || !module_name ||
        iat_rva > context->image_size ||
        sizeof(uint64_t) > context->image_size - iat_rva ||
        context->resolver(context->resolver_context, module_name,
                          symbol_name, ordinal, symbol_name == NULL,
                          &shim_id) != 0 ||
        shim_id == DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID)
        return -1;

    if (shim_id & DRIVER_COMPAT_WINDOWS_IMPORT_DATA_FLAG) {
        uint32_t data_index =
            shim_id & DRIVER_COMPAT_WINDOWS_IMPORT_DATA_INDEX_MASK;
        uint64_t data_address;
        if (data_index >= DRIVER_COMPAT_WINDOWS_DATA_IMPORT_MAX)
            return -1;
        data_address = DRIVER_COMPAT_WINDOWS_DATA_GUEST_BASE +
            (uint64_t)data_index * DRIVER_COMPAT_WINDOWS_DATA_GUEST_STRIDE;
        windows_pe_write_u64(context->mapped_image + iat_rva, data_address);
        return 0;
    }

    for (thunk_index = 0; thunk_index < context->hostcall_count;
         ++thunk_index)
        if (context->hostcall_ids[thunk_index] == shim_id) break;
    if (thunk_index == context->hostcall_count) {
        if (context->hostcall_count >= context->hostcall_capacity)
            return -1;
        context->hostcall_ids[context->hostcall_count++] = shim_id;
    }
    guest_thunk = (uint64_t)context->image_size +
        (uint64_t)thunk_index * DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
    if (guest_thunk > UINT32_MAX) return -1;
    windows_pe_write_u64(context->mapped_image + iat_rva, guest_thunk);
    return 0;
}

static void windows_pe_sort_code_ranges(
    driver_compat_x64_code_range_t *ranges, uint32_t count) {
    for (uint32_t i = 1; i < count; ++i) {
        driver_compat_x64_code_range_t value = ranges[i];
        uint32_t j = i;
        while (j && ranges[j - 1U].guest_offset > value.guest_offset) {
            ranges[j] = ranges[j - 1U];
            --j;
        }
        ranges[j] = value;
    }
}

static void windows_pe_sort_memory_regions(
    driver_compat_x64_memory_region_t *regions, uint32_t count) {
    for (uint32_t i = 1; i < count; ++i) {
        driver_compat_x64_memory_region_t value = regions[i];
        uint32_t j = i;
        while (j && regions[j - 1U].guest_offset > value.guest_offset) {
            regions[j] = regions[j - 1U];
            --j;
        }
        regions[j] = value;
    }
}

int driver_compat_windows_pe_prepare(
    const void *file_image, uint64_t file_size,
    uint8_t *mapped_image, uint32_t mapped_image_capacity,
    driver_compat_x64_code_range_t *code_ranges,
    uint32_t code_range_capacity, uint32_t *code_range_count_out,
    driver_compat_x64_memory_region_t *memory_regions,
    uint32_t memory_region_capacity, uint32_t *memory_region_count_out,
    uint32_t *hostcall_ids, uint32_t hostcall_capacity,
    uint32_t *hostcall_count_out, uint32_t *entry_rva_out,
    driver_compat_windows_import_resolver_t import_resolver,
    void *resolver_context) {
    pe64_image_info_t info;
    uint32_t code_count = 0;
    uint32_t memory_count = 0;
    windows_pe_relocation_context_t relocations;
    windows_pe_import_context_t imports;
    uint64_t mapped_bytes;
    if (!file_image || !file_size || !mapped_image || !code_ranges ||
        !code_range_count_out || !memory_regions ||
        !memory_region_count_out || !hostcall_ids || !hostcall_count_out ||
        !entry_rva_out || !code_range_capacity ||
        code_range_capacity > DRIVER_COMPAT_X64_CODE_RANGE_MAX ||
        memory_region_capacity == 0 ||
        memory_region_capacity > DRIVER_COMPAT_X64_MEMORY_REGION_MAX ||
        hostcall_capacity == 0 ||
        hostcall_capacity > DRIVER_COMPAT_X64_HOSTCALL_MAX ||
        mapped_image_capacity > DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX +
                                    DRIVER_COMPAT_X64_HEAP_SIZE +
                                    DRIVER_COMPAT_X64_STACK_SIZE + 32U ||
        windows_pe_span_overlap(file_image, file_size, mapped_image,
                                mapped_image_capacity) ||
        windows_pe_span_overlap(file_image, file_size, code_ranges,
                                (uint64_t)code_range_capacity *
                                    sizeof(*code_ranges)) ||
        windows_pe_span_overlap(file_image, file_size, memory_regions,
                                (uint64_t)memory_region_capacity *
                                    sizeof(*memory_regions)) ||
        windows_pe_span_overlap(file_image, file_size, hostcall_ids,
                                (uint64_t)hostcall_capacity *
                                    sizeof(*hostcall_ids)) ||
        windows_pe_span_overlap(mapped_image, mapped_image_capacity,
                                code_ranges,
                                (uint64_t)code_range_capacity *
                                    sizeof(*code_ranges)) ||
        windows_pe_span_overlap(mapped_image, mapped_image_capacity,
                                memory_regions,
                                (uint64_t)memory_region_capacity *
                                    sizeof(*memory_regions)) ||
        windows_pe_span_overlap(mapped_image, mapped_image_capacity,
                                hostcall_ids,
                                (uint64_t)hostcall_capacity *
                                    sizeof(*hostcall_ids)) ||
        windows_pe_span_overlap(code_ranges,
                                (uint64_t)code_range_capacity *
                                    sizeof(*code_ranges),
                                memory_regions,
                                (uint64_t)memory_region_capacity *
                                    sizeof(*memory_regions)) ||
        windows_pe_span_overlap(code_ranges,
                                (uint64_t)code_range_capacity *
                                    sizeof(*code_ranges),
                                hostcall_ids,
                                (uint64_t)hostcall_capacity *
                                    sizeof(*hostcall_ids)) ||
        windows_pe_span_overlap(memory_regions,
                                (uint64_t)memory_region_capacity *
                                    sizeof(*memory_regions),
                                hostcall_ids,
                                (uint64_t)hostcall_capacity *
                                    sizeof(*hostcall_ids)) ||
        !windows_pe_outputs_disjoint(
            file_image, file_size, mapped_image, mapped_image_capacity,
            code_ranges,
            (uint64_t)code_range_capacity * sizeof(*code_ranges),
            memory_regions,
            (uint64_t)memory_region_capacity * sizeof(*memory_regions),
            hostcall_ids,
            (uint64_t)hostcall_capacity * sizeof(*hostcall_ids),
            code_range_count_out, memory_region_count_out,
            hostcall_count_out, entry_rva_out))
        return -1;

    *code_range_count_out = 0;
    *memory_region_count_out = 0;
    *hostcall_count_out = 0;
    *entry_rva_out = 0;
    memset(code_ranges, 0,
           (size_t)code_range_capacity * sizeof(*code_ranges));
    memset(memory_regions, 0,
           (size_t)memory_region_capacity * sizeof(*memory_regions));
    memset(hostcall_ids, 0,
           (size_t)hostcall_capacity * sizeof(*hostcall_ids));

    memset(&info, 0, sizeof(info));
    if (pe64_inspect_image(file_image, file_size, &info) != 0 ||
        info.subsystem != PE64_SUBSYSTEM_NATIVE ||
        !(info.characteristics & WINDOWS_PE_FILE_EXECUTABLE) ||
        !info.entry_rva ||
        info.image_size > DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX ||
        info.preferred_base > UINT64_MAX - info.image_size ||
        info.image_size > mapped_image_capacity ||
        info.section_count > code_range_capacity ||
        info.section_count + 1U > memory_region_capacity ||
        (!info.directories[5].rva || !info.directories[5].size))
        return -1;

    mapped_bytes = info.image_size;
    memset(mapped_image, 0, (size_t)mapped_bytes);
    memcpy(mapped_image, file_image, info.headers_size);
    memory_regions[memory_count++] = (driver_compat_x64_memory_region_t){
        .guest_offset = 0,
        .size = info.headers_size,
        .permissions = DRIVER_COMPAT_X64_MEMORY_READ,
    };

    for (uint32_t i = 0; i < info.section_count; ++i) {
        const pe64_section_t *section = &info.sections[i];
        uint32_t section_size = section->virtual_size > section->raw_size
            ? section->virtual_size : section->raw_size;
        uint8_t permissions = 0;
        if (section->characteristics & WINDOWS_PE_SECTION_READ)
            permissions |= DRIVER_COMPAT_X64_MEMORY_READ;
        if (section->characteristics & WINDOWS_PE_SECTION_WRITE)
            permissions |= DRIVER_COMPAT_X64_MEMORY_WRITE;
        if (section->characteristics & WINDOWS_PE_SECTION_EXECUTE)
            permissions |= DRIVER_COMPAT_X64_MEMORY_EXECUTE;
        if (section->raw_size)
            memcpy(mapped_image + section->virtual_address,
                   (const uint8_t *)file_image + section->raw_offset,
                   section->raw_size);
        if (permissions) {
            if (memory_count >= memory_region_capacity) goto fail;
            memory_regions[memory_count++] =
                (driver_compat_x64_memory_region_t){
                    .guest_offset = section->virtual_address,
                    .size = section_size,
                    .permissions = permissions,
                };
        }
        if (permissions & DRIVER_COMPAT_X64_MEMORY_EXECUTE) {
            uint32_t executable_size = section->virtual_size
                ? section->virtual_size : section->raw_size;
            if (code_count >= code_range_capacity) goto fail;
            code_ranges[code_count++] = (driver_compat_x64_code_range_t){
                .guest_offset = section->virtual_address,
                .size = executable_size,
            };
        }
    }

    relocations = (windows_pe_relocation_context_t){
        .mapped_image = mapped_image,
        .image_size = info.image_size,
        .preferred_base = info.preferred_base,
    };
    if (pe64_visit_relocations(file_image, file_size, &info,
                               windows_pe_apply_relocation,
                               &relocations) != 0)
        goto fail;

    imports = (windows_pe_import_context_t){
        .mapped_image = mapped_image,
        .image_size = info.image_size,
        .hostcall_ids = hostcall_ids,
        .hostcall_capacity = hostcall_capacity,
        .hostcall_count = 0,
        .resolver = import_resolver,
        .resolver_context = resolver_context,
    };
    if (pe64_visit_imports(file_image, file_size, &info,
                           windows_pe_resolve_import, &imports) != 0 ||
        (uint64_t)info.image_size +
                (uint64_t)imports.hostcall_count *
                    DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE >
            DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX)
        goto fail;

    windows_pe_sort_code_ranges(code_ranges, code_count);
    windows_pe_sort_memory_regions(memory_regions, memory_count);
    *code_range_count_out = code_count;
    *memory_region_count_out = memory_count;
    *hostcall_count_out = imports.hostcall_count;
    *entry_rva_out = info.entry_rva;
    return 0;

fail:
    memset(mapped_image, 0, (size_t)mapped_bytes);
    *code_range_count_out = 0;
    *memory_region_count_out = 0;
    *hostcall_count_out = 0;
    *entry_rva_out = 0;
    return -1;
}

int driver_compat_windows_pe_initialize_security_cookie(
    driver_compat_x64_instance_t *instance, const void *file_image,
    uint64_t file_size, uint64_t cookie) {
    pe64_image_info_t info;
    uint8_t load_config[WINDOWS_PE_LOAD_CONFIG_SECURITY_COOKIE_END] = {0};
    uint8_t cookie_bytes[sizeof(cookie)] = {0};
    uint32_t directory_rva;
    uint32_t directory_size;
    uint32_t load_config_size;
    uint64_t cookie_va;
    uint64_t cookie_rva;
    int result = -1;

    if (!instance || instance->state != DRIVER_COMPAT_X64_READY ||
        !instance->mapped_memory_layout || !file_image || !file_size)
        return -1;
    /* MSVC x64 /GS reserves the high word as zero. Besides matching the
     * runtime's check, this preserves its protection against NUL-terminated
     * string overruns. The kernel CSPRNG still supplies 48 bits of entropy. */
    cookie &= WINDOWS_PE_SECURITY_COOKIE_MASK;
    if (!cookie || cookie == WINDOWS_PE_SECURITY_COOKIE_DEFAULT) return -1;
    if (pe64_inspect_image(file_image, file_size, &info) != 0) return -2;

    directory_rva = info.directories[WINDOWS_PE_LOAD_CONFIG_DIRECTORY].rva;
    directory_size = info.directories[WINDOWS_PE_LOAD_CONFIG_DIRECTORY].size;
    if (!directory_rva && !directory_size) return 0;
    if (!directory_rva) {
        result = -3;
        goto done;
    }
    if (directory_rva > info.image_size ||
        directory_size < WINDOWS_PE_LOAD_CONFIG_SIZE_FIELD_END ||
        WINDOWS_PE_LOAD_CONFIG_SIZE_FIELD_END >
            info.image_size - directory_rva) {
        result = -3;
        goto done;
    }
    if (driver_compat_x64_guest_copy_from(
            instance, directory_rva, load_config,
            WINDOWS_PE_LOAD_CONFIG_SIZE_FIELD_END) != 0) {
        result = -4;
        goto done;
    }

    load_config_size = windows_pe_read_u32(load_config);
    if (load_config_size < WINDOWS_PE_LOAD_CONFIG_SIZE_FIELD_END ||
        load_config_size > directory_size) {
        result = -5;
        goto done;
    }
    /* Size is a versioned prefix. Older AMD64 load-config structures which
     * stop before SecurityCookie are valid and have no cookie to seed. */
    if (load_config_size < WINDOWS_PE_LOAD_CONFIG_SECURITY_COOKIE_END) {
        result = 0;
        goto done;
    }
    if (directory_size < sizeof(load_config) ||
        sizeof(load_config) > info.image_size - directory_rva) {
        result = -3;
        goto done;
    }
    if (driver_compat_x64_guest_copy_from(
            instance, directory_rva, load_config,
            sizeof(load_config)) != 0) {
        result = -4;
        goto done;
    }

    cookie_va = windows_pe_read_u64(
        load_config + WINDOWS_PE_LOAD_CONFIG_SECURITY_COOKIE_OFFSET);
    if (!cookie_va) {
        result = 0;
        goto done;
    }
    /* driver_compat_windows_pe_load rebases DIR64 image pointers to RVAs.
     * Prefer that in-image form first: with a low ImageBase, a valid RVA may
     * also compare greater than ImageBase and must not be subtracted again. */
    if (cookie_va < info.image_size) {
        cookie_rva = cookie_va;
    } else if (cookie_va >= info.preferred_base &&
               cookie_va - info.preferred_base < info.image_size) {
        cookie_rva = cookie_va - info.preferred_base;
    } else {
        result = -6;
        goto done;
    }
    if ((cookie_rva & (sizeof(cookie) - 1U)) != 0U ||
        cookie_rva > info.image_size ||
        sizeof(cookie) > info.image_size - cookie_rva) {
        result = -6;
        goto done;
    }
    if (cookie_rva < (uint64_t)directory_rva + directory_size &&
        directory_rva < cookie_rva + sizeof(cookie)) {
        /* A cookie pointer must not alias its own load-config metadata. */
        result = -6;
        goto done;
    }
    if (driver_compat_x64_guest_range_accessible(
            instance, cookie_rva, sizeof(cookie),
            DRIVER_COMPAT_X64_MEMORY_WRITE) == 0) {
        result = -7;
        goto done;
    }

    windows_pe_write_u64(cookie_bytes, cookie);
    if (driver_compat_x64_guest_copy_to(
            instance, cookie_rva, cookie_bytes,
            sizeof(cookie_bytes)) != 0) {
        result = -8;
        goto done;
    }
    result = 1;

done:
    windows_pe_wipe(load_config, sizeof(load_config));
    windows_pe_wipe(cookie_bytes, sizeof(cookie_bytes));
    return result;
}

int driver_compat_windows_pe_load_ex(
    driver_compat_x64_instance_t *instance,
    uint8_t *guest_storage, uint32_t guest_storage_capacity,
    uint8_t *boundary_storage, uint32_t boundary_storage_capacity,
    const void *file_image, uint64_t file_size,
    uint64_t hostcall_profile_id,
    driver_compat_windows_import_resolver_t import_resolver,
    void *resolver_context, uint32_t *entry_rva_out,
    const uint32_t *prealloc_shim_ids, uint32_t prealloc_shim_count) {
    driver_compat_x64_code_range_t code_ranges[
        DRIVER_COMPAT_X64_CODE_RANGE_MAX];
    driver_compat_x64_memory_region_t memory_regions[
        DRIVER_COMPAT_X64_MEMORY_REGION_MAX];
    uint32_t hostcall_ids[DRIVER_COMPAT_X64_HOSTCALL_MAX];
    uint32_t code_count = 0;
    uint32_t memory_count = 0;
    uint32_t hostcall_count = 0;
    uint32_t entry_rva = 0;
    uint64_t maximum_guest_capacity =
        (uint64_t)DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX +
        DRIVER_COMPAT_X64_HEAP_SIZE + DRIVER_COMPAT_X64_STACK_SIZE + 32U;
    uint64_t maximum_boundary_capacity =
        (DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX + 7U) / 8U;
    if (!instance || !guest_storage || !boundary_storage || !file_image ||
        !file_size || !entry_rva_out ||
        guest_storage_capacity > maximum_guest_capacity ||
        boundary_storage_capacity > maximum_boundary_capacity ||
        (instance->state != DRIVER_COMPAT_X64_EMPTY &&
         instance->state != DRIVER_COMPAT_X64_READY &&
         instance->state != DRIVER_COMPAT_X64_HALTED &&
         instance->state != DRIVER_COMPAT_X64_FAULTED) ||
        windows_pe_span_overlap(instance, sizeof(*instance), guest_storage,
                                guest_storage_capacity) ||
        windows_pe_span_overlap(instance, sizeof(*instance), boundary_storage,
                                boundary_storage_capacity) ||
        windows_pe_span_overlap(guest_storage, guest_storage_capacity,
                                boundary_storage,
                                boundary_storage_capacity) ||
        windows_pe_span_overlap(file_image, file_size, instance,
                                sizeof(*instance)) ||
        windows_pe_span_overlap(file_image, file_size, guest_storage,
                                guest_storage_capacity) ||
        windows_pe_span_overlap(file_image, file_size, boundary_storage,
                                boundary_storage_capacity) ||
        windows_pe_span_overlap(entry_rva_out, sizeof(*entry_rva_out),
                                instance, sizeof(*instance)) ||
        windows_pe_span_overlap(entry_rva_out, sizeof(*entry_rva_out),
                                file_image, file_size) ||
        windows_pe_span_overlap(entry_rva_out, sizeof(*entry_rva_out),
                                guest_storage, guest_storage_capacity) ||
        windows_pe_span_overlap(entry_rva_out, sizeof(*entry_rva_out),
                                boundary_storage,
                                boundary_storage_capacity))
        return -1;

    /* The local metadata must not alias the caller's boundary bitmap. */
    if (windows_pe_span_overlap(boundary_storage,
                                boundary_storage_capacity, code_ranges,
                                sizeof(code_ranges)) ||
        windows_pe_span_overlap(boundary_storage,
                                boundary_storage_capacity, memory_regions,
                                sizeof(memory_regions)) ||
        windows_pe_span_overlap(boundary_storage,
                                boundary_storage_capacity, hostcall_ids,
                                sizeof(hostcall_ids)))
        return -1;

    *entry_rva_out = 0;
    driver_compat_x64_destroy(instance);
    if (driver_compat_windows_pe_prepare(
            file_image, file_size, guest_storage, guest_storage_capacity,
            code_ranges, DRIVER_COMPAT_X64_CODE_RANGE_MAX, &code_count,
            memory_regions, DRIVER_COMPAT_X64_MEMORY_REGION_MAX,
            &memory_count, hostcall_ids, DRIVER_COMPAT_X64_HOSTCALL_MAX,
            &hostcall_count, &entry_rva, import_resolver,
            resolver_context) != 0) {
        windows_pe_wipe(guest_storage, guest_storage_capacity);
        windows_pe_wipe(boundary_storage, boundary_storage_capacity);
        return -1;
    }
    /* The loader receives the validated image length from the PE header. */
    pe64_image_info_t info;
    if (pe64_inspect_image(file_image, file_size, &info) != 0 ||
        (prealloc_shim_count &&
         (!prealloc_shim_ids ||
          prealloc_shim_count > DRIVER_COMPAT_X64_HOSTCALL_MAX)))
        goto load_fail;
    for (uint32_t e = 0; e < prealloc_shim_count; ++e) {
        uint32_t sid = prealloc_shim_ids[e];
        if (!sid || sid == DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID)
            goto load_fail;
        int present = 0;
        for (uint32_t k = 0; k < hostcall_count; ++k)
            if (hostcall_ids[k] == sid) {
                present = 1;
                break;
            }
        if (present) continue;
        if (hostcall_count >= DRIVER_COMPAT_X64_HOSTCALL_MAX ||
            (uint64_t)info.image_size +
                ((uint64_t)hostcall_count + 1ULL) *
                    DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE >
                DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX)
            goto load_fail;
        hostcall_ids[hostcall_count++] = sid;
    }
    if (driver_compat_x64_init_mapped_with_storage(
            instance, guest_storage, guest_storage_capacity,
            boundary_storage, boundary_storage_capacity, guest_storage,
            info.image_size, code_ranges, code_count, memory_regions,
            memory_count, hostcall_ids, hostcall_count) != 0) {
load_fail:
        driver_compat_x64_destroy(instance);
        windows_pe_wipe(guest_storage, guest_storage_capacity);
        windows_pe_wipe(boundary_storage, boundary_storage_capacity);
        return -1;
    }
    instance->hostcall_profile_id = hostcall_profile_id;
    *entry_rva_out = entry_rva;
    return 0;
}

int driver_compat_windows_pe_load(
    driver_compat_x64_instance_t *instance,
    uint8_t *guest_storage, uint32_t guest_storage_capacity,
    uint8_t *boundary_storage, uint32_t boundary_storage_capacity,
    const void *file_image, uint64_t file_size,
    uint64_t hostcall_profile_id,
    driver_compat_windows_import_resolver_t import_resolver,
    void *resolver_context, uint32_t *entry_rva_out) {
    return driver_compat_windows_pe_load_ex(
        instance, guest_storage, guest_storage_capacity, boundary_storage,
        boundary_storage_capacity, file_image, file_size, hostcall_profile_id,
        import_resolver, resolver_context, entry_rva_out, NULL, 0U);
}

int driver_compat_windows_pe_start_driver_entry(
    driver_compat_x64_instance_t *instance, uint32_t entry_rva,
    const uint16_t *service_name, uint32_t service_name_chars,
    uint64_t fuel, driver_compat_windows_entry_context_t *context_out) {
    static const char driver_name_prefix[] = "\\Driver\\";
    static const char registry_path_prefix[] =
        "\\Registry\\Machine\\System\\CurrentControlSet\\Services\\";
    static const char hardware_database_path[] =
        "\\Registry\\Machine\\Hardware";
    uint8_t bootstrap[WINDOWS_PE_ENTRY_BOOTSTRAP_MAX];
    uint32_t input_name_bytes;
    uint32_t driver_name_chars;
    uint32_t registry_path_chars;
    uint32_t hardware_path_chars;
    uint32_t registry_descriptor_offset;
    uint32_t hardware_descriptor_offset;
    uint32_t driver_name_buffer_offset;
    uint32_t registry_path_buffer_offset;
    uint32_t hardware_path_buffer_offset;
    uint32_t driver_name_buffer_bytes;
    uint32_t registry_path_buffer_bytes;
    uint32_t hardware_path_buffer_bytes;
    uint32_t bootstrap_size;
    uint64_t bootstrap_guest_offset = 0;
    driver_compat_windows_entry_context_t context;
    const uint32_t guest_pointer_offsets[] = {
        WINDOWS_PE_DRIVER_OBJECT_EXTENSION_OFFSET,
        WINDOWS_PE_DRIVER_OBJECT_NAME_OFFSET + 8U,
        WINDOWS_PE_DRIVER_OBJECT_HARDWARE_DATABASE_OFFSET,
        WINDOWS_PE_DRIVER_OBJECT_SIZE +
            WINDOWS_PE_DRIVER_EXTENSION_OBJECT_OFFSET,
        WINDOWS_PE_DRIVER_OBJECT_SIZE +
            WINDOWS_PE_DRIVER_EXTENSION_STORAGE_SIZE + 8U,
        WINDOWS_PE_DRIVER_OBJECT_SIZE +
            WINDOWS_PE_DRIVER_EXTENSION_STORAGE_SIZE +
            WINDOWS_PE_UNICODE_STRING_SIZE + 8U,
    };

    if (!instance || !context_out ||
        instance->state != DRIVER_COMPAT_X64_READY ||
        !instance->mapped_memory_layout || !instance->code_size ||
        entry_rva >= instance->code_size || !fuel ||
        fuel > DRIVER_COMPAT_X64_FUEL_MAX ||
        !windows_pe_service_name_valid(service_name,
                                       service_name_chars))
        return -1;

    input_name_bytes = service_name_chars * 2U;
    if (windows_pe_span_overlap(service_name, input_name_bytes, instance,
                                sizeof(*instance)) ||
        windows_pe_span_overlap(context_out, sizeof(*context_out), instance,
                                sizeof(*instance)) ||
        windows_pe_span_overlap(service_name, input_name_bytes, context_out,
                                sizeof(*context_out)) ||
        windows_pe_span_overlap(service_name, input_name_bytes,
                                instance->external_guest_memory,
                                instance->external_guest_memory_capacity) ||
        windows_pe_span_overlap(service_name, input_name_bytes,
                                instance->external_instruction_boundaries,
                                instance->external_instruction_boundary_capacity) ||
        windows_pe_span_overlap(context_out, sizeof(*context_out),
                                instance->external_guest_memory,
                                instance->external_guest_memory_capacity) ||
        windows_pe_span_overlap(context_out, sizeof(*context_out),
                                instance->external_instruction_boundaries,
                                instance->external_instruction_boundary_capacity))
        return -1;
    *context_out = (driver_compat_windows_entry_context_t){0};

    driver_name_chars = windows_pe_ascii_length(driver_name_prefix) +
                        service_name_chars;
    registry_path_chars = windows_pe_ascii_length(registry_path_prefix) +
                          service_name_chars;
    hardware_path_chars =
        windows_pe_ascii_length(hardware_database_path);
    registry_descriptor_offset = WINDOWS_PE_DRIVER_OBJECT_SIZE +
                                 WINDOWS_PE_DRIVER_EXTENSION_STORAGE_SIZE;
    hardware_descriptor_offset = registry_descriptor_offset +
                                 WINDOWS_PE_UNICODE_STRING_SIZE;
    driver_name_buffer_offset = hardware_descriptor_offset +
                                WINDOWS_PE_UNICODE_STRING_SIZE;
    driver_name_buffer_bytes = (driver_name_chars + 1U) * 2U;
    registry_path_buffer_offset = driver_name_buffer_offset +
                                  driver_name_buffer_bytes;
    registry_path_buffer_bytes = (registry_path_chars + 1U) * 2U;
    hardware_path_buffer_offset = registry_path_buffer_offset +
                                  registry_path_buffer_bytes;
    hardware_path_buffer_bytes = (hardware_path_chars + 1U) * 2U;
    bootstrap_size = hardware_path_buffer_offset +
                     hardware_path_buffer_bytes;
    if (bootstrap_size > sizeof(bootstrap) ||
        driver_name_chars * 2U > UINT16_MAX - 2U ||
        registry_path_chars * 2U > UINT16_MAX - 2U ||
        hardware_path_chars * 2U > UINT16_MAX - 2U)
        return -1;

    memset(bootstrap, 0, sizeof(bootstrap));
    windows_pe_write_u16(bootstrap, WINDOWS_PE_DRIVER_OBJECT_TYPE);
    windows_pe_write_u16(bootstrap + 2U,
                         WINDOWS_PE_DRIVER_OBJECT_SIZE);
    /* The remaining DRIVER_OBJECT fields start zeroed. Its mapped guest
     * image size and entry point are initialized before control enters it. */
    windows_pe_write_u64(
        bootstrap + WINDOWS_PE_DRIVER_OBJECT_EXTENSION_OFFSET,
        WINDOWS_PE_DRIVER_OBJECT_SIZE);
    windows_pe_write_u32(
        bootstrap + WINDOWS_PE_DRIVER_OBJECT_SIZE_OFFSET,
        instance->hostcall_thunk_start
            ? instance->hostcall_thunk_start
            : instance->code_size);
    windows_pe_write_u64(bootstrap + WINDOWS_PE_DRIVER_OBJECT_INIT_OFFSET,
                         entry_rva);
    windows_pe_write_u64(
        bootstrap + WINDOWS_PE_DRIVER_OBJECT_HARDWARE_DATABASE_OFFSET,
        WINDOWS_PE_DRIVER_OBJECT_SIZE +
            WINDOWS_PE_DRIVER_EXTENSION_STORAGE_SIZE +
            WINDOWS_PE_UNICODE_STRING_SIZE);

    /* Initialize the leading DriverObject/AddDevice slots used by this
     * profile. Reserve and zero additional guest space for opaque extension
     * fields without claiming to implement their NT semantics. */
    windows_pe_write_u64(
        bootstrap + WINDOWS_PE_DRIVER_OBJECT_SIZE +
            WINDOWS_PE_DRIVER_EXTENSION_OBJECT_OFFSET,
        0U);
    windows_pe_write_u64(
        bootstrap + WINDOWS_PE_DRIVER_OBJECT_SIZE +
            WINDOWS_PE_DRIVER_EXTENSION_ADD_DEVICE_OFFSET,
        0U);
    windows_pe_copy_ascii_as_utf16(
        bootstrap + driver_name_buffer_offset, driver_name_prefix,
        windows_pe_ascii_length(driver_name_prefix));
    windows_pe_copy_utf16(
        bootstrap + driver_name_buffer_offset +
            windows_pe_ascii_length(driver_name_prefix) * 2U,
        service_name, service_name_chars);
    windows_pe_copy_ascii_as_utf16(
        bootstrap + registry_path_buffer_offset, registry_path_prefix,
        windows_pe_ascii_length(registry_path_prefix));
    windows_pe_copy_utf16(
        bootstrap + registry_path_buffer_offset +
            windows_pe_ascii_length(registry_path_prefix) * 2U,
        service_name, service_name_chars);
    windows_pe_copy_ascii_as_utf16(
        bootstrap + hardware_path_buffer_offset, hardware_database_path,
        hardware_path_chars);

    /* These values are relative offsets until the guest heap location is
     * reserved; they are converted to guest addresses after allocation. */
    windows_pe_write_unicode_string(
        bootstrap, WINDOWS_PE_DRIVER_OBJECT_NAME_OFFSET,
        (uint64_t)WINDOWS_PE_DRIVER_OBJECT_SIZE +
            WINDOWS_PE_DRIVER_EXTENSION_STORAGE_SIZE +
            2U * WINDOWS_PE_UNICODE_STRING_SIZE,
        driver_name_chars);
    windows_pe_write_unicode_string(
        bootstrap, registry_descriptor_offset,
        (uint64_t)WINDOWS_PE_DRIVER_OBJECT_SIZE +
            WINDOWS_PE_DRIVER_EXTENSION_STORAGE_SIZE +
            2U * WINDOWS_PE_UNICODE_STRING_SIZE +
            driver_name_buffer_bytes,
        registry_path_chars);
    windows_pe_write_unicode_string(
        bootstrap, hardware_descriptor_offset,
        (uint64_t)WINDOWS_PE_DRIVER_OBJECT_SIZE +
            WINDOWS_PE_DRIVER_EXTENSION_STORAGE_SIZE +
            2U * WINDOWS_PE_UNICODE_STRING_SIZE +
            driver_name_buffer_bytes + registry_path_buffer_bytes,
        hardware_path_chars);
    if (driver_compat_x64_guest_heap_alloc_staged(
            instance, bootstrap_size, &bootstrap_guest_offset) != 0) {
        windows_pe_wipe(bootstrap, sizeof(bootstrap));
        return -1;
    }
    for (uint32_t i = 0;
         i < sizeof(guest_pointer_offsets) / sizeof(guest_pointer_offsets[0]);
         ++i) {
        uint32_t pointer_offset = guest_pointer_offsets[i];
        uint64_t pointer = windows_pe_read_u64(bootstrap + pointer_offset);
        if (pointer_offset == WINDOWS_PE_DRIVER_OBJECT_SIZE +
                                  WINDOWS_PE_DRIVER_EXTENSION_OBJECT_OFFSET ||
            pointer != 0U)
            windows_pe_write_u64(bootstrap + pointer_offset,
                                 bootstrap_guest_offset + pointer);
    }
    if (driver_compat_x64_guest_copy_to(
            instance, bootstrap_guest_offset, bootstrap,
            bootstrap_size) != 0) {
        (void)driver_compat_x64_guest_heap_free_staged(
            instance, bootstrap_guest_offset);
        windows_pe_wipe(bootstrap, sizeof(bootstrap));
        return -1;
    }
    windows_pe_wipe(bootstrap, sizeof(bootstrap));

    context = (driver_compat_windows_entry_context_t){
        .driver_object = bootstrap_guest_offset,
        .driver_extension = bootstrap_guest_offset +
                            WINDOWS_PE_DRIVER_OBJECT_SIZE,
        .registry_path = bootstrap_guest_offset + registry_descriptor_offset,
        .hardware_database = bootstrap_guest_offset +
                             hardware_descriptor_offset,
        .driver_entry = entry_rva,
    };
    if (driver_compat_x64_start_windows_abi(
            instance, entry_rva, context.driver_object,
            context.registry_path, 0U, 0U, fuel) != 0) {
        driver_compat_x64_destroy(instance);
        *context_out = (driver_compat_windows_entry_context_t){0};
        return -1;
    }
    *context_out = context;
    return 0;
}

int driver_compat_windows_pe_collect_driver_entry(
    const driver_compat_x64_instance_t *instance,
    const driver_compat_windows_entry_context_t *entry_context,
    driver_compat_windows_driver_entry_result_t *result_out) {
    uint8_t driver_object[WINDOWS_PE_DRIVER_OBJECT_SIZE];
    uint8_t driver_extension[WINDOWS_PE_DRIVER_EXTENSION_PREFIX_SIZE];
    uint8_t registry_path[WINDOWS_PE_UNICODE_STRING_SIZE];
    uint8_t hardware_database[WINDOWS_PE_UNICODE_STRING_SIZE];
    driver_compat_windows_driver_entry_result_t result = {0};
    uint64_t registry_offset = WINDOWS_PE_DRIVER_OBJECT_SIZE +
                               WINDOWS_PE_DRIVER_EXTENSION_STORAGE_SIZE;
    uint64_t hardware_offset = registry_offset +
                               WINDOWS_PE_UNICODE_STRING_SIZE;
    uint64_t hardware_end = hardware_offset +
                            WINDOWS_PE_UNICODE_STRING_SIZE;
    uint64_t add_device;
    uint64_t unload;
    int result_code = -1;

    if (!instance || !entry_context || !result_out ||
        instance->state != DRIVER_COMPAT_X64_HALTED ||
        !instance->mapped_memory_layout || !instance->code_size ||
        entry_context->driver_object > UINT32_MAX - hardware_end ||
        entry_context->driver_extension !=
            entry_context->driver_object + WINDOWS_PE_DRIVER_OBJECT_SIZE ||
        entry_context->registry_path !=
            entry_context->driver_object + registry_offset ||
        entry_context->hardware_database !=
            entry_context->driver_object + hardware_offset ||
        !driver_compat_x64_is_verified_entry(instance,
                                              entry_context->driver_entry) ||
        windows_pe_span_overlap(entry_context, sizeof(*entry_context),
                                result_out, sizeof(*result_out)) ||
        windows_pe_span_overlap(entry_context, sizeof(*entry_context),
                                instance, sizeof(*instance)) ||
        windows_pe_span_overlap(result_out, sizeof(*result_out), instance,
                                sizeof(*instance)) ||
        windows_pe_span_overlap(entry_context, sizeof(*entry_context),
                                instance->external_guest_memory,
                                instance->external_guest_memory_capacity) ||
        windows_pe_span_overlap(entry_context, sizeof(*entry_context),
                                instance->external_instruction_boundaries,
                                instance->external_instruction_boundary_capacity) ||
        windows_pe_span_overlap(result_out, sizeof(*result_out),
                                instance->external_guest_memory,
                                instance->external_guest_memory_capacity) ||
        windows_pe_span_overlap(result_out, sizeof(*result_out),
                                instance->external_instruction_boundaries,
                                instance->external_instruction_boundary_capacity))
        return -1;
    *result_out = (driver_compat_windows_driver_entry_result_t){0};
    memset(driver_object, 0, sizeof(driver_object));
    memset(driver_extension, 0, sizeof(driver_extension));
    memset(registry_path, 0, sizeof(registry_path));
    memset(hardware_database, 0, sizeof(hardware_database));

    if (driver_compat_x64_guest_copy_from(
            instance, entry_context->driver_object, driver_object,
            sizeof(driver_object)) != 0 ||
        driver_compat_x64_guest_copy_from(
            instance, entry_context->driver_extension, driver_extension,
            sizeof(driver_extension)) != 0 ||
        driver_compat_x64_guest_copy_from(
            instance, entry_context->registry_path, registry_path,
            sizeof(registry_path)) != 0 ||
        driver_compat_x64_guest_copy_from(
            instance, entry_context->hardware_database, hardware_database,
            sizeof(hardware_database)) != 0)
        goto cleanup;

    if (windows_pe_read_u16(driver_object) != WINDOWS_PE_DRIVER_OBJECT_TYPE ||
        windows_pe_read_u16(driver_object + 2U) !=
            WINDOWS_PE_DRIVER_OBJECT_SIZE ||
        windows_pe_read_u64(
            driver_object + WINDOWS_PE_DRIVER_OBJECT_EXTENSION_OFFSET) !=
            entry_context->driver_extension ||
        windows_pe_read_u64(
            driver_object + WINDOWS_PE_DRIVER_OBJECT_HARDWARE_DATABASE_OFFSET) !=
            entry_context->hardware_database ||
        windows_pe_read_u64(
            driver_object + WINDOWS_PE_DRIVER_OBJECT_INIT_OFFSET) !=
            entry_context->driver_entry ||
        windows_pe_read_u64(
            driver_extension + WINDOWS_PE_DRIVER_EXTENSION_OBJECT_OFFSET) !=
            entry_context->driver_object ||
        !windows_pe_guest_unicode_valid(
            instance, driver_object + WINDOWS_PE_DRIVER_OBJECT_NAME_OFFSET) ||
        !windows_pe_guest_unicode_valid(instance, registry_path) ||
        !windows_pe_guest_unicode_valid(instance, hardware_database))
        goto cleanup;

    add_device = windows_pe_read_u64(
        driver_extension + WINDOWS_PE_DRIVER_EXTENSION_ADD_DEVICE_OFFSET);
    unload = windows_pe_read_u64(
        driver_object + WINDOWS_PE_DRIVER_OBJECT_UNLOAD_OFFSET);
    if (!windows_pe_callback_valid(instance, add_device) ||
        !windows_pe_callback_valid(instance, unload))
        goto cleanup;

    result.ntstatus = (int32_t)(uint32_t)
        instance->gpr[DRIVER_COMPAT_X64_RAX];
    result.add_device = add_device;
    result.unload = unload;
    for (uint32_t i = 0;
         i < DRIVER_COMPAT_WINDOWS_MAJOR_FUNCTION_COUNT; ++i) {
        uint64_t callback = windows_pe_read_u64(
            driver_object + WINDOWS_PE_DRIVER_OBJECT_MAJOR_FUNCTION_OFFSET +
            i * sizeof(uint64_t));
        if (!windows_pe_callback_valid(instance, callback)) goto cleanup;
        result.major_function[i] = callback;
    }

    *result_out = result;
    result_code = 0;

cleanup:
    windows_pe_wipe(driver_object, sizeof(driver_object));
    windows_pe_wipe(driver_extension, sizeof(driver_extension));
    windows_pe_wipe(registry_path, sizeof(registry_path));
    windows_pe_wipe(hardware_database, sizeof(hardware_database));
    windows_pe_wipe((uint8_t *)&result, sizeof(result));
    return result_code;
}
