/*
 * Minimal Limine boot protocol definitions (base revision 6).
 * Hand-written from the protocol as implemented by Limine 12.x;
 * only the requests this kernel uses are declared.
 */
#ifndef LIMINE_H
#define LIMINE_H

#include <stddef.h>
#include <stdint.h>

#define LIMINE_USED __attribute__((used))
#define LIMINE_SECTION(name) __attribute__((section(name)))

/* ---- base revision ---- */

#define LIMINE_BASE_REVISION 6

struct limine_base_revision {
    uint64_t magic[3];
};

#define LIMINE_BASE_REVISION_INIT \
    { 0xf9562b2d5c95a6c8, 0x6a7b384944536bdc, LIMINE_BASE_REVISION }

/* Bootloader zeroes magic[2] if the requested revision is supported. */
static inline int limine_base_revision_supported(const struct limine_base_revision *rev) {
    return rev->magic[2] == 0;
}

/* ---- request markers ---- */

#define LIMINE_REQUESTS_START_MARKER \
    { 0xf6b8f4b39de7d1ae, 0xfab91a6940fcb9cf, 0x785c6ed015d3e316, 0x181e920a7852b9d9 }

#define LIMINE_REQUESTS_END_MARKER \
    { 0xadc0e0531bb10d03, 0x9572709f31764c62 }

#define LIMINE_COMMON_MAGIC 0xc7b1dd30df4c8b88, 0x0a82e883a194f07b

/* ---- entropy ---- */

struct limine_entropy_response {
    uint64_t revision;
    uint64_t value_count;
    uint64_t *values;
};

struct limine_entropy_request {
    uint64_t magic[2];
    uint64_t id[2];
    uint64_t revision;
    struct limine_entropy_response *response;
    uint64_t value_count;
};

#define LIMINE_ENTROPY_REQUEST(count) \
    { LIMINE_COMMON_MAGIC, 0x65ea80255d5682c5, 0x9117240723f493eb, \
      0, NULL, count }

/* ---- bootloader info ---- */

struct limine_bootloader_info_response {
    uint64_t revision;
    char *name;
    char *version;
};

struct limine_bootloader_info_request {
    uint64_t magic[2];
    uint64_t id[2];
    uint64_t revision;
    struct limine_bootloader_info_response *response;
};

#define LIMINE_BOOTLOADER_INFO_REQUEST \
    { LIMINE_COMMON_MAGIC, 0xf55038d8e2a1202f, 0x279426fcf5f59740, 0, NULL }

/* ---- stack size ---- */

struct limine_stack_size_request {
    uint64_t magic[2];
    uint64_t id[2];
    uint64_t revision;
    void *response;
    uint64_t stack_size;
};

#define LIMINE_STACK_SIZE_REQUEST(size) \
    { LIMINE_COMMON_MAGIC, 0x224ef0460a8e8926, 0xe1cb0fc25f46ea3d, 0, NULL, size }

/* ---- HHDM ---- */

struct limine_hhdm_response {
    uint64_t revision;
    uint64_t offset;
};

struct limine_hhdm_request {
    uint64_t magic[2];
    uint64_t id[2];
    uint64_t revision;
    struct limine_hhdm_response *response;
};

#define LIMINE_HHDM_REQUEST \
    { LIMINE_COMMON_MAGIC, 0x48dcf1cb8ad2b852, 0x63984e959a98244b, 0, NULL }

/* ---- memory map ---- */

#define LIMINE_MEMMAP_USABLE 0
#define LIMINE_MEMMAP_RESERVED 1
#define LIMINE_MEMMAP_ACPI_RECLAIMABLE 2
#define LIMINE_MEMMAP_ACPI_NVS 3
#define LIMINE_MEMMAP_BAD_MEMORY 4
#define LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE 5
#define LIMINE_MEMMAP_EXECUTABLE_AND_MODULES 6
#define LIMINE_MEMMAP_FRAMEBUFFER 7
#define LIMINE_MEMMAP_MAPPED_RESERVED 8

/* ---- framebuffer ---- */

#define LIMINE_FRAMEBUFFER_RGB 1

struct limine_framebuffer {
    void *address;
    uint64_t width;
    uint64_t height;
    uint64_t pitch;
    uint16_t bpp;
    uint8_t memory_model;
    uint8_t red_mask_size;
    uint8_t red_mask_shift;
    uint8_t green_mask_size;
    uint8_t green_mask_shift;
    uint8_t blue_mask_size;
    uint8_t blue_mask_shift;
    uint8_t unused[7];
    uint64_t edid_size;
    void *edid;
};

struct limine_framebuffer_response {
    uint64_t revision;
    uint64_t framebuffer_count;
    struct limine_framebuffer **framebuffers;
};

struct limine_framebuffer_request {
    uint64_t magic[2];
    uint64_t id[2];
    uint64_t revision;
    struct limine_framebuffer_response *response;
};

#define LIMINE_FRAMEBUFFER_REQUEST \
    { LIMINE_COMMON_MAGIC, 0x9d5827dcd881dd75, 0xa3148604f6fab11b, 0, NULL }

struct limine_memmap_entry {
    uint64_t base;
    uint64_t length;
    uint64_t type;
};

struct limine_memmap_response {
    uint64_t revision;
    uint64_t entry_count;
    struct limine_memmap_entry **entries;
};

struct limine_memmap_request {
    uint64_t magic[2];
    uint64_t id[2];
    uint64_t revision;
    struct limine_memmap_response *response;
};

#define LIMINE_MEMMAP_REQUEST \
    { LIMINE_COMMON_MAGIC, 0x67cf3d9d378a806f, 0xe304acdfc50c3c62, 0, NULL }

/* ---- modules ---- */

struct limine_file {
    uint64_t revision;
    void *address;
    uint64_t size;
    char *path;
    char *string;
};

struct limine_module_response {
    uint64_t revision;
    uint64_t module_count;
    struct limine_file **modules;
};

struct limine_module_request {
    uint64_t magic[2];
    uint64_t id[2];
    uint64_t revision;
    struct limine_module_response *response;
    uint64_t internal_module_count;
    void *internal_modules;
};

#define LIMINE_MODULE_REQUEST \
    { LIMINE_COMMON_MAGIC, 0x3e7e279702be32af, 0xca1c4f3bd1280cee, \
      0, NULL, 0, NULL }

/* ---- executable address ---- */

struct limine_executable_address_response {
    uint64_t revision;
    uint64_t physical_base;
    uint64_t virtual_base;
};

struct limine_executable_address_request {
    uint64_t magic[2];
    uint64_t id[2];
    uint64_t revision;
    struct limine_executable_address_response *response;
};

#define LIMINE_EXECUTABLE_ADDRESS_REQUEST \
    { LIMINE_COMMON_MAGIC, 0x71ba76863cc55f63, 0xb2644a48c516a487, 0, NULL }

/* ---- RSDP ---- */

struct limine_rsdp_response {
    uint64_t revision;
    void *address; /* already a higher-half virtual address */
};

struct limine_rsdp_request {
    uint64_t magic[2];
    uint64_t id[2];
    uint64_t revision;
    struct limine_rsdp_response *response;
};

#define LIMINE_RSDP_REQUEST \
    { LIMINE_COMMON_MAGIC, 0xc5e77b6b397e7b43, 0x27637845accdcf3c, 0, NULL }

/* ---- SMP (multi-processor) ---- */

#if defined(__aarch64__)
struct limine_mp_info {
    uint32_t processor_id;
    uint32_t reserved1;
    uint64_t mpidr;
    uint64_t reserved;
    /* Kernel writes this to start the AP at the given function. */
    void (*goto_address)(struct limine_mp_info *);
    uint64_t extra_argument;
};

struct limine_mp_response {
    uint64_t revision;
    uint64_t flags;
    uint64_t bsp_mpidr;
    uint64_t cpu_count;
    struct limine_mp_info **cpus;
};
#else
struct limine_mp_info {
    uint32_t processor_id;
    uint32_t lapic_id;
    uint64_t reserved;
    /* Kernel writes this to start the AP at the given function. */
    void (*goto_address)(struct limine_mp_info *);
    uint64_t extra_argument;
};

struct limine_mp_response {
    uint64_t revision;
    uint32_t flags;
    uint32_t bsp_lapic_id;
    uint64_t cpu_count;
    struct limine_mp_info **cpus;
};
#endif

struct limine_mp_request {
    uint64_t magic[2];
    uint64_t id[2];
    uint64_t revision;
    struct limine_mp_response *response;
    uint64_t flags;
};

#define LIMINE_MP_REQUEST \
    { LIMINE_COMMON_MAGIC, 0x95a67b819a1b857e, 0xa0b61b723b6a73e0, 0, NULL, 0 }

/* ---- Device Tree Blob ---- */

struct limine_dtb_response {
    uint64_t revision;
    void *dtb_ptr;
};

struct limine_dtb_request {
    uint64_t magic[2];
    uint64_t id[2];
    uint64_t revision;
    struct limine_dtb_response *response;
};

#define LIMINE_DTB_REQUEST \
    { LIMINE_COMMON_MAGIC, 0xb40ddb48fb54bac7, 0x545081493f81ffb7, 0, NULL }

#endif /* LIMINE_H */
