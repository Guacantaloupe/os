#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver_compat_windows_pe.h"

#define TEST_FILE_SIZE 0x800U
#define TEST_HEADERS_SIZE 0x200U
#define TEST_RAW_TEXT 0x200U
#define TEST_RAW_DATA 0x400U
#define TEST_RAW_RELOC 0x600U
#define TEST_SECTION_SIZE 0x200U
#define TEST_LOAD_CONFIG_OFFSET 0x40U
#define TEST_SECURITY_COOKIE_OFFSET 0x100U
#define TEST_LOAD_CONFIG_SIZE 0x60U
#define TEST_DEFAULT_COOKIE 0x00002B992DDFA232ULL
#define TEST_COOKIE_MASK 0x0000FFFFFFFFFFFFULL

typedef struct {
    uint8_t file[TEST_FILE_SIZE];
    uint8_t *guest_storage;
    uint8_t *boundaries;
    driver_compat_x64_instance_t *instance;
    uint32_t image_size;
    uint32_t data_rva;
    uint32_t relocation_rva;
    uint32_t load_config_rva;
    uint32_t cookie_rva;
    uint64_t preferred_base;
} test_image_t;

static void put_u16(uint8_t *buffer, uint32_t offset, uint16_t value) {
    buffer[offset] = (uint8_t)value;
    buffer[offset + 1U] = (uint8_t)(value >> 8U);
}

static void put_u32(uint8_t *buffer, uint32_t offset, uint32_t value) {
    for (uint32_t i = 0; i < 4U; ++i)
        buffer[offset + i] = (uint8_t)(value >> (i * 8U));
}

static void put_u64(uint8_t *buffer, uint32_t offset, uint64_t value) {
    for (uint32_t i = 0; i < 8U; ++i)
        buffer[offset + i] = (uint8_t)(value >> (i * 8U));
}

static uint64_t get_u64(const uint8_t *buffer) {
    uint64_t value = 0;
    for (uint32_t i = 0; i < 8U; ++i)
        value |= (uint64_t)buffer[i] << (i * 8U);
    return value;
}

static void put_section(uint8_t *file, uint32_t offset, const char *name,
                        uint32_t rva, uint32_t raw_offset,
                        uint32_t characteristics) {
    for (uint32_t i = 0; i < 8U && name[i]; ++i)
        file[offset + i] = (uint8_t)name[i];
    put_u32(file, offset + 8U, TEST_SECTION_SIZE);
    put_u32(file, offset + 12U, rva);
    put_u32(file, offset + 16U, TEST_SECTION_SIZE);
    put_u32(file, offset + 20U, raw_offset);
    put_u32(file, offset + 36U, characteristics);
}

static int make_pe(test_image_t *image, uint64_t preferred_base) {
    const uint32_t nt = 0x80U;
    const uint32_t file_header = nt + 4U;
    const uint32_t optional = file_header + 20U;
    const uint32_t section_table = optional + 0xF0U;
    uint32_t text_rva = 0x1000U;
    uint32_t data_rva = 0x12000U;
    uint32_t reloc_rva = 0x13000U;
    uint32_t image_size = 0x14000U;
    uint32_t config_rva = data_rva + TEST_LOAD_CONFIG_OFFSET;
    uint32_t cookie_rva = data_rva + TEST_SECURITY_COOKIE_OFFSET;
    uint32_t config_file = TEST_RAW_DATA + TEST_LOAD_CONFIG_OFFSET;
    uint32_t cookie_pointer_file = config_file + 0x58U;
    uint32_t cookie_value_file =
        TEST_RAW_DATA + TEST_SECURITY_COOKIE_OFFSET;
    uint32_t reloc_file = TEST_RAW_RELOC;
    uint32_t directory_offset = optional + 112U;

    memset(image, 0, sizeof(*image));
    image->data_rva = data_rva;
    image->relocation_rva = reloc_rva;
    image->load_config_rva = config_rva;
    image->cookie_rva = cookie_rva;
    image->image_size = image_size;
    image->preferred_base = preferred_base;

    put_u16(image->file, 0U, 0x5A4DU);
    put_u32(image->file, 0x3CU, nt);
    put_u32(image->file, nt, 0x00004550U);
    put_u16(image->file, file_header, 0x8664U);
    put_u16(image->file, file_header + 2U, 3U);
    put_u16(image->file, file_header + 16U, 0xF0U);
    put_u16(image->file, file_header + 18U, 0x0002U);

    put_u16(image->file, optional, 0x020BU);
    put_u32(image->file, optional + 16U, text_rva);
    put_u64(image->file, optional + 24U, preferred_base);
    put_u32(image->file, optional + 32U, 0x1000U);
    put_u32(image->file, optional + 36U, 0x200U);
    put_u32(image->file, optional + 56U, image_size);
    put_u32(image->file, optional + 60U, TEST_HEADERS_SIZE);
    put_u16(image->file, optional + 68U, 1U); /* IMAGE_SUBSYSTEM_NATIVE */
    put_u32(image->file, optional + 108U, 16U);
    put_u32(image->file, directory_offset + 5U * 8U, reloc_rva);
    put_u32(image->file, directory_offset + 5U * 8U + 4U, 12U);
    put_u32(image->file, directory_offset + 10U * 8U, config_rva);
    put_u32(image->file, directory_offset + 10U * 8U + 4U,
            TEST_LOAD_CONFIG_SIZE);

    put_section(image->file, section_table, ".text", text_rva,
                TEST_RAW_TEXT, 0x60000020U);
    put_section(image->file, section_table + 40U, ".data", data_rva,
                TEST_RAW_DATA, 0xC0000040U);
    put_section(image->file, section_table + 80U, ".reloc", reloc_rva,
                TEST_RAW_RELOC, 0x40000040U);

    memset(image->file + TEST_RAW_TEXT, 0xC3, TEST_SECTION_SIZE);
    put_u32(image->file, config_file, TEST_LOAD_CONFIG_SIZE);
    put_u64(image->file, cookie_pointer_file,
            preferred_base + cookie_rva);
    put_u64(image->file, cookie_value_file, TEST_DEFAULT_COOKIE);

    put_u32(image->file, reloc_file, data_rva);
    put_u32(image->file, reloc_file + 4U, 12U);
    put_u16(image->file, reloc_file + 8U,
            (uint16_t)(0xA000U | (TEST_LOAD_CONFIG_OFFSET + 0x58U)));
    put_u16(image->file, reloc_file + 10U, 0U);
    return 0;
}

static int insert_writable_image_region(test_image_t *image,
                                        uint32_t guest_offset,
                                        uint32_t size) {
    uint32_t index = 0;
    uint64_t end = (uint64_t)guest_offset + size;
    if (!image || !size || end > image->image_size ||
        image->instance->memory_region_count >=
            DRIVER_COMPAT_X64_MEMORY_REGION_MAX)
        return -1;
    while (index < image->instance->memory_region_count &&
           image->instance->memory_regions[index].guest_offset <
               guest_offset)
        ++index;
    if ((index &&
         (uint64_t)image->instance->memory_regions[index - 1U].guest_offset +
                 image->instance->memory_regions[index - 1U].size >
             guest_offset) ||
        (index < image->instance->memory_region_count &&
         end > image->instance->memory_regions[index].guest_offset))
        return -1;
    for (uint32_t i = image->instance->memory_region_count; i > index; --i)
        image->instance->memory_regions[i] =
            image->instance->memory_regions[i - 1U];
    image->instance->memory_regions[index] =
        (driver_compat_x64_memory_region_t){
            .guest_offset = guest_offset,
            .size = size,
            .permissions = DRIVER_COMPAT_X64_MEMORY_READ |
                           DRIVER_COMPAT_X64_MEMORY_WRITE,
        };
    image->instance->memory_region_count++;
    return 0;
}

static int fixture_load(test_image_t *image, uint64_t preferred_base) {
    uint64_t storage_capacity;
    uint32_t boundary_capacity;
    uint32_t entry_rva = 0;
    if (make_pe(image, preferred_base) != 0) return -1;
    storage_capacity = (uint64_t)image->image_size +
        DRIVER_COMPAT_X64_HEAP_SIZE + DRIVER_COMPAT_X64_STACK_SIZE + 32U;
    boundary_capacity = (image->image_size + 7U) / 8U;
    image->guest_storage = calloc(1U, (size_t)storage_capacity);
    image->boundaries = calloc(1U, boundary_capacity);
    image->instance = calloc(1U, sizeof(*image->instance));
    if (!image->guest_storage || !image->boundaries || !image->instance)
        return -1;
    return driver_compat_windows_pe_load(
        image->instance, image->guest_storage, (uint32_t)storage_capacity,
        image->boundaries, boundary_capacity,
        image->file, sizeof(image->file), 0U, NULL, NULL,
        &entry_rva);
}

static void fixture_destroy(test_image_t *image) {
    if (!image) return;
    if (image->instance) {
        driver_compat_x64_destroy(image->instance);
        free(image->instance);
    }
    free(image->guest_storage);
    free(image->boundaries);
    image->instance = NULL;
    image->guest_storage = NULL;
    image->boundaries = NULL;
}

static int guest_read_u64(const test_image_t *image, uint32_t rva,
                          uint64_t *value_out) {
    uint8_t bytes[8] = {0};
    if (!value_out || driver_compat_x64_guest_copy_from(
            image->instance, rva, bytes, sizeof(bytes)) != 0)
        return -1;
    *value_out = get_u64(bytes);
    return 0;
}

static int guest_write_u64(test_image_t *image, uint32_t rva,
                           uint64_t value) {
    uint8_t bytes[8];
    put_u64(bytes, 0U, value);
    return driver_compat_x64_guest_copy_to(
        image->instance, rva, bytes, sizeof(bytes));
}

static int guest_write_u32(test_image_t *image, uint32_t rva,
                           uint32_t value) {
    uint8_t bytes[4];
    put_u32(bytes, 0U, value);
    return driver_compat_x64_guest_copy_to(
        image->instance, rva, bytes, sizeof(bytes));
}

static int expect_result(test_image_t *image, const char *name,
                         uint64_t cookie, int expected_result) {
    int result = driver_compat_windows_pe_initialize_security_cookie(
        image->instance, image->file, sizeof(image->file), cookie);
    if (result != expected_result) {
        fprintf(stderr, "FAIL %s: got result %d, expected %d\n",
                name, result, expected_result);
        return -1;
    }
    return 0;
}

static int test_cookie_masking_and_rejection(void) {
    const char *name = "cookie-mask-and-invalid-values";
    test_image_t image;
    uint64_t stored = 0;
    if (fixture_load(&image, 0x0000000140000000ULL) != 0)
        return -1;
    if (guest_read_u64(&image, image.load_config_rva + 0x58U, &stored) != 0 ||
        stored != image.cookie_rva) {
        fixture_destroy(&image);
        fprintf(stderr, "FAIL %s: loader did not rebase cookie pointer to RVA\n",
                name);
        return -1;
    }
    if (expect_result(&image, name, 0xABCD123456789ABCULL, 1) != 0 ||
        guest_read_u64(&image, image.cookie_rva, &stored) != 0 ||
        stored != 0x0000123456789ABCULL) {
        fixture_destroy(&image);
        fprintf(stderr, "FAIL %s: cookie was not stored with high word clear\n",
                name);
        return -1;
    }
    if (guest_write_u64(&image, image.load_config_rva + 0x58U,
                        image.preferred_base + image.cookie_rva) != 0 ||
        expect_result(&image, name, 0xFFFF9876543210FEULL, 1) != 0 ||
        guest_read_u64(&image, image.cookie_rva, &stored) != 0 ||
        stored != 0x00009876543210FEULL) {
        fixture_destroy(&image);
        fprintf(stderr, "FAIL %s: absolute VA pointer fallback failed\n", name);
        return -1;
    }
    if (expect_result(&image, name, 0xFFFF2B992DDFA232ULL, -1) != 0 ||
        expect_result(&image, name, 0xABCD000000000000ULL, -1) != 0 ||
        expect_result(&image, name, 0U, -1) != 0) {
        fixture_destroy(&image);
        return -1;
    }
    if (guest_read_u64(&image, image.cookie_rva, &stored) != 0 ||
        stored != 0x00009876543210FEULL) {
        fixture_destroy(&image);
        fprintf(stderr, "FAIL %s: rejected cookie input changed guest state\n",
                name);
        return -1;
    }
    fixture_destroy(&image);
    puts("PASS cookie-mask-and-invalid-values");
    return 0;
}

static int test_short_and_malformed_load_config(void) {
    const char *name = "versioned-and-malformed-load-config";
    test_image_t image;
    uint64_t stored_before = 0;
    uint64_t stored_after = 0;
    if (fixture_load(&image, 0x0000000140000000ULL) != 0)
        return -1;
    if (guest_read_u64(&image, image.cookie_rva, &stored_before) != 0 ||
        guest_write_u32(&image, image.load_config_rva, 0x58U) != 0 ||
        expect_result(&image, name, 0x123456789ABCULL, 0) != 0 ||
        guest_read_u64(&image, image.cookie_rva, &stored_after) != 0 ||
        stored_after != stored_before) {
        fixture_destroy(&image);
        fprintf(stderr, "FAIL %s: short versioned prefix was not ignored safely\n",
                name);
        return -1;
    }
    if (guest_write_u32(&image, image.load_config_rva, 0x61U) != 0 ||
        expect_result(&image, name, 0x123456789ABCULL, -5) != 0) {
        fixture_destroy(&image);
        fprintf(stderr, "FAIL %s: oversized Size was not rejected\n", name);
        return -1;
    }
    fixture_destroy(&image);

    if (fixture_load(&image, 0x0000000140000000ULL) != 0) return -1;
    put_u32(image.file, 0x98U + 112U + 10U * 8U + 4U, 0x58U);
    if (expect_result(&image, name, 0x123456789ABCULL, -5) != 0) {
        fixture_destroy(&image);
        fprintf(stderr, "FAIL %s: truncated data directory was accepted\n",
                name);
        return -1;
    }
    fixture_destroy(&image);
    puts("PASS versioned-and-malformed-load-config");
    return 0;
}

static int test_cookie_range_permission_and_alias(void) {
    const char *name = "cookie-range-permission-and-alias";
    test_image_t image;
    if (fixture_load(&image, 0x0000000140000000ULL) != 0)
        return -1;
    if (guest_write_u64(&image, image.load_config_rva + 0x58U,
                        image.load_config_rva) != 0 ||
        expect_result(&image, name, 0x123456789ABCULL, -6) != 0) {
        fixture_destroy(&image);
        fprintf(stderr, "FAIL %s: cookie target aliased load config\n", name);
        return -1;
    }
    if (guest_write_u64(&image, image.load_config_rva + 0x58U,
                        0x1000U) != 0 ||
        expect_result(&image, name, 0x123456789ABCULL, -7) != 0) {
        fixture_destroy(&image);
        fprintf(stderr, "FAIL %s: read-only executable target was accepted\n",
                name);
        return -1;
    }
    if (guest_write_u64(&image, image.load_config_rva + 0x58U,
                        image.image_size + 0x1000ULL) != 0 ||
        expect_result(&image, name, 0x123456789ABCULL, -6) != 0) {
        fixture_destroy(&image);
        fprintf(stderr, "FAIL %s: out-of-image target was accepted\n", name);
        return -1;
    }
    if (guest_write_u64(&image, image.load_config_rva + 0x58U,
                        image.cookie_rva + 1U) != 0 ||
        expect_result(&image, name, 0x123456789ABCULL, -6) != 0) {
        fixture_destroy(&image);
        fprintf(stderr, "FAIL %s: unaligned cookie target was accepted\n",
                name);
        return -1;
    }
    fixture_destroy(&image);
    puts("PASS cookie-range-permission-and-alias");
    return 0;
}

static int test_low_preferred_base_rva(void) {
    const char *name = "low-preferred-base-cookie-rva";
    test_image_t image;
    uint64_t stored = 0;
    if (fixture_load(&image, 0x0000000000010000ULL) != 0) {
        fprintf(stderr, "FAIL %s: PE fixture load failed\n", name);
        return -1;
    }
    if (insert_writable_image_region(&image, 0x2000U, TEST_SECTION_SIZE) != 0 ||
        guest_write_u64(&image, 0x2100U, 0xFEE1DEADBADC0FFEULL) != 0 ||
        guest_read_u64(&image, image.load_config_rva + 0x58U, &stored) != 0 ||
        stored != image.cookie_rva || stored < image.preferred_base ||
        expect_result(&image, name, 0x123456789ABCULL, 1) != 0 ||
        guest_read_u64(&image, image.cookie_rva, &stored) != 0 ||
        stored != 0x123456789ABCULL ||
        guest_read_u64(&image, 0x2100U, &stored) != 0 ||
        stored != 0xFEE1DEADBADC0FFEULL) {
        fixture_destroy(&image);
        fprintf(stderr, "FAIL %s: high RVA aliased a second writable region\n",
                name);
        return -1;
    }
    fixture_destroy(&image);
    puts("PASS low-preferred-base-cookie-rva");
    return 0;
}

static int test_executable_virtual_size_excludes_raw_padding(void) {
    const char *name = "executable-virtual-size-excludes-raw-padding";
    const uint32_t nt = 0x80U;
    const uint32_t section_table = nt + 4U + 20U + 0xF0U;
    test_image_t image;
    uint64_t storage_capacity;
    uint32_t boundary_capacity;
    uint32_t entry_rva = 0;
    memset(&image, 0, sizeof(image));
    if (make_pe(&image, 0x0000000140000000ULL) != 0) return -1;
    /* A one-byte virtual .text whose aligned raw tail contains an invalid
     * opcode. The loader must copy raw bytes but only decode the virtual byte. */
    put_u32(image.file, section_table + 8U, 1U);
    memset(image.file + TEST_RAW_TEXT + 1U, 0x0FU,
           TEST_SECTION_SIZE - 1U);
    storage_capacity = (uint64_t)image.image_size +
        DRIVER_COMPAT_X64_HEAP_SIZE + DRIVER_COMPAT_X64_STACK_SIZE + 32U;
    boundary_capacity = (image.image_size + 7U) / 8U;
    image.guest_storage = calloc(1U, (size_t)storage_capacity);
    image.boundaries = calloc(1U, boundary_capacity);
    image.instance = calloc(1U, sizeof(*image.instance));
    if (!image.guest_storage || !image.boundaries || !image.instance ||
        driver_compat_windows_pe_load(
            image.instance, image.guest_storage, (uint32_t)storage_capacity,
            image.boundaries, boundary_capacity,
            image.file, sizeof(image.file), 0U, NULL, NULL,
            &entry_rva) != 0 || entry_rva != 0x1000U ||
        !driver_compat_x64_is_verified_entry(image.instance, 0x1000U) ||
        driver_compat_x64_is_verified_entry(image.instance, 0x1001U)) {
        fixture_destroy(&image);
        fprintf(stderr, "FAIL %s: raw padding entered executable boundary map\n",
                name);
        return -1;
    }
    fixture_destroy(&image);
    puts("PASS executable-virtual-size-excludes-raw-padding");
    return 0;
}

int main(void) {
    if (test_cookie_masking_and_rejection() != 0 ||
        test_short_and_malformed_load_config() != 0 ||
        test_cookie_range_permission_and_alias() != 0 ||
        test_executable_virtual_size_excludes_raw_padding() != 0 ||
        test_low_preferred_base_rva() != 0)
        return 1;
    puts("PASS all Windows PE security-cookie host checks");
    return 0;
}
