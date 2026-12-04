#ifndef KERNEL_X86_64_PE_H
#define KERNEL_X86_64_PE_H

#include <stdint.h>

#define PE64_DIRECTORY_COUNT 16U
#define PE64_SECTION_LIMIT 96U
#define PE64_IMPORT_NAME_MAX 512U
#define PE64_IMPORT_MODULE_MAX 128U
#define PE64_IMPORTS_PER_MODULE_MAX 4096U
#define PE64_MODULE_NAME_MAX 260U
#define PE64_LOADED_MODULE_LIMIT 64U
#define PE64_MODULE_LOAD_DEPTH_MAX 8U
#define PE64_FILE_DLL 0x2000U

enum {
    PE64_SUBSYSTEM_NATIVE = 1,
    PE64_SUBSYSTEM_WINDOWS_GUI = 2,
    PE64_SUBSYSTEM_WINDOWS_CUI = 3,
};

typedef struct {
    char module_name[PE64_IMPORT_MODULE_MAX];
    char symbol_name[PE64_IMPORT_NAME_MAX];
    uint16_t ordinal;
    uint8_t by_ordinal;
} pe64_forwarder_t;

typedef struct {
    uint32_t rva;
    uint32_t size;
} pe64_directory_t;

typedef struct {
    uint32_t virtual_address;
    uint32_t virtual_size;
    uint32_t raw_offset;
    uint32_t raw_size;
    uint32_t characteristics;
} pe64_section_t;

typedef struct {
    uint64_t preferred_base;
    uint32_t entry_rva;
    uint32_t image_size;
    uint32_t headers_size;
    uint32_t section_alignment;
    uint32_t file_alignment;
    uint16_t characteristics;
    uint16_t subsystem;
    uint16_t section_count;
    pe64_directory_t directories[PE64_DIRECTORY_COUNT];
    pe64_section_t sections[PE64_SECTION_LIMIT];
} pe64_image_info_t;

typedef struct {
    const void *image;
    uint64_t image_size;
    const pe64_image_info_t *info;
    uint64_t load_base;
} pe64_module_image_t;

/* Validate PE32+ x86-64 image structure and all file/RVA ranges. This only
 * inspects an image; it does not map or execute it. */
int pe64_inspect_image(const void *image, uint64_t image_size,
                       pe64_image_info_t *info);

typedef int (*pe64_import_visitor_t)(void *context, const char *module_name,
                                     const char *symbol_name,
                                     uint16_t ordinal, uint32_t iat_rva);

/* Walk a validated image's import table. `symbol_name` is null for ordinal
 * imports; strings are temporary and valid only during the callback. */
int pe64_visit_imports(const void *image, uint64_t image_size,
                       const pe64_image_info_t *info,
                       pe64_import_visitor_t visitor, void *context);

enum {
    PE64_EXPORT_NOT_FOUND = -1,
    PE64_EXPORT_ADDRESS = 0,
    PE64_EXPORT_FORWARDER = 1,
};

/* Resolve one named or ordinal export. Forwarded exports return the bounded
 * forwarder string instead of an image RVA. */
int pe64_lookup_export(const void *image, uint64_t image_size,
                       const pe64_image_info_t *info, const char *name,
                       uint32_t ordinal, int by_ordinal,
                       uint32_t *rva_out, char *forwarder_out,
                       uint32_t forwarder_capacity);

/* Parse the bounded `MODULE.symbol` / `MODULE.#ordinal` grammar used by PE
 * forwarded exports. Module lookup and recursive dependency policy belong to
 * the caller. `capacity` includes the required trailing NUL byte. */
int pe64_parse_forwarder(const char *forwarder, uint32_t capacity,
                         pe64_forwarder_t *result);

#define PE64_FORWARDER_DEPTH_MAX 16U
typedef int (*pe64_forwarded_module_resolver_t)(
    void *context, const char *module_name, pe64_module_image_t *image_out);

/* Resolve an export through already mapped modules, following at most
 * PE64_FORWARDER_DEPTH_MAX forwarded exports. The resolver owns module search,
 * loading, and module lifetime; image_out must remain valid for this call. */
int pe64_resolve_export(const pe64_module_image_t *module,
                        const char *symbol_name, uint32_t ordinal,
                        int by_ordinal,
                        pe64_forwarded_module_resolver_t resolver,
                        void *resolver_context, uint64_t *address_out);

typedef int (*pe64_relocation_visitor_t)(void *context, uint32_t target_rva,
                                         uint16_t type);

/* Visit supported x86-64 base relocations after validating each block and
 * target. DIR64 entries are reported; ABSOLUTE padding entries are skipped. */
int pe64_visit_relocations(const void *image, uint64_t image_size,
                           const pe64_image_info_t *info,
                           pe64_relocation_visitor_t visitor,
                           void *context);

/* Resolve a PE import to an address in the target process (normally an
 * export from an already mapped DLL). Return zero on success. */
typedef int (*pe64_import_resolver_t)(void *context, const char *module_name,
                                      const char *symbol_name,
                                      uint16_t ordinal, uint64_t *address_out);

typedef int (*pe64_module_source_resolver_t)(
    void *context, const char *module_name, const void **image_out,
    uint64_t *image_size_out);
typedef int (*pe64_module_base_allocator_t)(
    void *context, const char *module_name,
    const pe64_image_info_t *info, uint64_t *load_base_out);

enum {
    PE64_MODULE_MAPPING = 1,
    PE64_MODULE_MAPPED = 2,
    PE64_MODULE_FAILED = 3,
};

typedef struct {
    char module_name[PE64_MODULE_NAME_MAX];
    pe64_image_info_t info;
    pe64_module_image_t image;
    uint64_t entry;
    uint32_t initialization_order;
    uint8_t state;
} pe64_loaded_module_t;

/* Map a validated PE32+ image into an x86-64 user address space. `load_base`
 * may be zero to request the preferred base. The caller owns dependency/DLL
 * policy and must destroy/clean the address space if a later process setup
 * step fails. */
int pe64_map_image(uint64_t pml4, const void *image, uint64_t image_size,
                   const pe64_image_info_t *info, uint64_t load_base,
                   pe64_import_resolver_t resolver, void *resolver_context,
                   uint64_t *entry_out);

/* Map a Windows GUI/CUI user executable and recursively load imported DLLs
 * into one address space. Native-subsystem images (including NT driver entry
 * points) are not user applications and are rejected here. The source
 * resolver controls DLL search policy; the base allocator must return a free
 * user range for each dependency. `modules` is caller-owned stable storage
 * (up to PE64_LOADED_MODULE_LIMIT records). If loading fails, destroy the
 * address space to reclaim the root and any dependencies already mapped. */
int pe64_load_executable(uint64_t pml4, const char *root_name,
                         const void *root_image, uint64_t root_image_size,
                         uint64_t root_load_base,
                         pe64_module_source_resolver_t source_resolver,
                         pe64_module_base_allocator_t base_allocator,
                         void *resolver_context,
                         pe64_loaded_module_t *modules,
                         uint32_t module_capacity, uint32_t *module_count_out,
                         uint64_t *entry_out);

#endif
