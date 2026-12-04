#include "pe.h"

#include "../../string.h"
#include "../../mm/kmalloc.h"
#include "../../mm/pmm.h"
#include "../../mm/vmm.h"

#define PE64_PAGE_SIZE 4096U
#define PE64_FILE_EXECUTABLE 0x0002U
#define PE64_SECTION_EXECUTE 0x20000000U
#define PE64_SECTION_WRITE 0x80000000U
#define PE64_IMPORT_DIRECTORY 1U
#define PE64_USER_TOP 0x0000800000000000ULL
typedef struct {
    uint64_t pml4;
    uint64_t base;
    uint64_t delta;
} pe64_reloc_context_t;

static int pe64_owned_read_write(uint64_t pml4, uint64_t address,
                                 uint64_t *value, int write_value) {
    uint8_t *bytes = (uint8_t *)value;
    uint64_t done = 0;
    while (done < sizeof(*value)) {
        uint64_t phys = 0;
        if (vmm_user_owned_phys(pml4, address + done, 1, &phys) != 0)
            return -1;
        uint64_t page_left = PE64_PAGE_SIZE - (phys & (PE64_PAGE_SIZE - 1U));
        uint64_t amount = sizeof(*value) - done;
        if (amount > page_left) amount = page_left;
        uint8_t *ptr = (uint8_t *)pmm_phys_to_virt(phys);
        if (write_value) memcpy(ptr, bytes + done, (size_t)amount);
        else memcpy(bytes + done, ptr, (size_t)amount);
        done += amount;
    }
    return 0;
}

static int pe64_apply_relocation(void *opaque, uint32_t target_rva,
                                 uint16_t type) {
    (void)type;
    pe64_reloc_context_t *ctx = opaque;
    uint64_t value = 0;
    if (pe64_owned_read_write(ctx->pml4, ctx->base + target_rva,
                              &value, 0) != 0) return -1;
    value += ctx->delta;
    return pe64_owned_read_write(ctx->pml4, ctx->base + target_rva,
                                 &value, 1);
}

typedef struct {
    uint64_t pml4;
    uint64_t base;
    pe64_import_resolver_t resolver;
    void *resolver_context;
} pe64_import_context_t;

static int pe64_resolve_import(void *opaque, const char *module,
                               const char *symbol, uint16_t ordinal,
                               uint32_t iat_rva) {
    pe64_import_context_t *ctx = opaque;
    uint64_t address = 0;
    if (!ctx->resolver ||
        ctx->resolver(ctx->resolver_context, module, symbol, ordinal,
                      &address) != 0 ||
        address < PE64_PAGE_SIZE || address >= PE64_USER_TOP ||
        !vmm_user_range_ok(ctx->pml4, address, 1U, 0)) return -1;
    return pe64_owned_read_write(ctx->pml4, ctx->base + iat_rva,
                                 &address, 1);
}

typedef struct { uint64_t address, pages; } pe64_mapped_range_t;

static int pe64_map_owned_range(uint64_t pml4, uint64_t address,
                                uint64_t pages, pe64_mapped_range_t *ranges,
                                uint32_t *range_count) {
    uint64_t mapped = 0;
    for (; mapped < pages; ++mapped) {
        uint64_t phys = pmm_alloc_user_frames(1);
        if (!phys) break;
        if (vmm_map_user_owned(pml4, address + mapped * PE64_PAGE_SIZE,
                               phys, 1) != 0) {
            pmm_free_user_owned_frame(phys);
            break;
        }
    }
    if (mapped != pages) {
        if (mapped) (void)vmm_unmap_user_owned_pages(pml4, address, mapped);
        return -1;
    }
    ranges[*range_count].address = address;
    ranges[*range_count].pages = pages;
    ++*range_count;
    return 0;
}

static void pe64_unmap_ranges(uint64_t pml4, pe64_mapped_range_t *ranges,
                              uint32_t count) {
    while (count) {
        --count;
        (void)vmm_unmap_user_owned_pages(pml4, ranges[count].address,
                                         ranges[count].pages);
    }
}

static int pe64_copy_into_owned(uint64_t pml4, uint64_t address,
                                const uint8_t *source, uint64_t length) {
    while (length) {
        uint64_t phys = 0;
        if (vmm_user_owned_phys(pml4, address, 1, &phys) != 0) return -1;
        uint64_t offset = address & (PE64_PAGE_SIZE - 1U);
        uint64_t amount = PE64_PAGE_SIZE - offset;
        if (amount > length) amount = length;
        memcpy((uint8_t *)pmm_phys_to_virt(phys), source, (size_t)amount);
        address += amount;
        source += amount;
        length -= amount;
    }
    return 0;
}

int pe64_map_image(uint64_t pml4, const void *image, uint64_t image_size,
                   const pe64_image_info_t *info, uint64_t load_base,
                   pe64_import_resolver_t resolver, void *resolver_context,
                   uint64_t *entry_out) {
    if (!pml4 || !image || !info || !entry_out ||
        info->section_count > PE64_SECTION_LIMIT) return -1;
    pe64_image_info_t *checked = kmalloc(sizeof(*checked));
    if (!checked) return -1;
    if (pe64_inspect_image(image, image_size, checked) != 0 ||
        checked->image_size != info->image_size ||
        checked->preferred_base != info->preferred_base ||
        checked->section_count != info->section_count) {
        kfree(checked);
        return -1;
    }
    if (!load_base) load_base = checked->preferred_base;
    if ((load_base & (PE64_PAGE_SIZE - 1U)) || load_base < PE64_PAGE_SIZE ||
        load_base >= PE64_USER_TOP ||
        checked->image_size > PE64_USER_TOP - load_base) {
        kfree(checked);
        return -1;
    }
    if (load_base != checked->preferred_base &&
        (!checked->directories[5].rva || !checked->directories[5].size)) {
        kfree(checked);
        return -1;
    }

    pe64_mapped_range_t *ranges = kmalloc(
        sizeof(*ranges) * (PE64_SECTION_LIMIT + 1U));
    if (!ranges) {
        kfree(checked);
        return -1;
    }
    uint32_t range_count = 0;
    uint64_t header_pages =
        ((uint64_t)checked->headers_size + PE64_PAGE_SIZE - 1U) /
        PE64_PAGE_SIZE;
    if (!header_pages || header_pages > 8192U ||
        pe64_map_owned_range(pml4, load_base, header_pages, ranges,
                             &range_count) != 0) {
        kfree(ranges);
        kfree(checked);
        return -1;
    }
    if (pe64_copy_into_owned(pml4, load_base, image,
                             checked->headers_size) != 0) goto fail;

    for (uint32_t i = 0; i < checked->section_count; ++i) {
        const pe64_section_t *s = &checked->sections[i];
        uint64_t span = s->virtual_size > s->raw_size
                            ? s->virtual_size : s->raw_size;
        if (!span) continue;
        uint64_t pages = (span + PE64_PAGE_SIZE - 1U) / PE64_PAGE_SIZE;
        uint64_t address = load_base + s->virtual_address;
        if (!pages || pages > 8192U || range_count >= PE64_SECTION_LIMIT + 1U ||
            pe64_map_owned_range(pml4, address, pages, ranges,
                                 &range_count) != 0) goto fail;
        if (s->raw_size && pe64_copy_into_owned(
                pml4, address, (const uint8_t *)image + s->raw_offset,
                s->raw_size) != 0) goto fail;
    }

    if (load_base != checked->preferred_base) {
        pe64_reloc_context_t reloc = {
            .pml4 = pml4, .base = load_base,
            .delta = load_base - checked->preferred_base,
        };
        if (pe64_visit_relocations(image, image_size, checked,
                                   pe64_apply_relocation, &reloc) != 0)
            goto fail;
    }
    if (checked->directories[PE64_IMPORT_DIRECTORY].rva ||
        checked->directories[PE64_IMPORT_DIRECTORY].size) {
        pe64_import_context_t imports = {
            .pml4 = pml4, .base = load_base, .resolver = resolver,
            .resolver_context = resolver_context,
        };
        if (pe64_visit_imports(image, image_size, checked,
                              pe64_resolve_import, &imports) != 0) goto fail;
    }

    if (vmm_protect_user_owned_range(pml4, load_base, header_pages,
                                     0, 0, 1) != 0) goto fail;
    for (uint32_t i = 0; i < checked->section_count; ++i) {
        const pe64_section_t *s = &checked->sections[i];
        uint64_t span = s->virtual_size > s->raw_size
                            ? s->virtual_size : s->raw_size;
        if (!span) continue;
        uint64_t pages = (span + PE64_PAGE_SIZE - 1U) / PE64_PAGE_SIZE;
        int writable = (s->characteristics & PE64_SECTION_WRITE) != 0;
        int executable = (s->characteristics & PE64_SECTION_EXECUTE) != 0;
        if (vmm_protect_user_owned_range(
                pml4, load_base + s->virtual_address, pages,
                writable, executable, 1) != 0) goto fail;
    }
    *entry_out = load_base + checked->entry_rva;
    kfree(ranges);
    kfree(checked);
    return 0;

fail:
    pe64_unmap_ranges(pml4, ranges, range_count);
    kfree(ranges);
    kfree(checked);
    return -1;
}

typedef struct {
    uint64_t pml4;
    pe64_module_source_resolver_t source_resolver;
    pe64_module_base_allocator_t base_allocator;
    void *resolver_context;
    pe64_loaded_module_t *modules;
    uint32_t count;
    uint32_t capacity;
    uint32_t load_depth;
    uint32_t next_initialization_order;
} pe64_module_loader_t;

static int pe64_module_name_length(const char *name, uint32_t *length_out) {
    if (!name || !length_out) return -1;
    uint32_t length = 0;
    while (length < PE64_MODULE_NAME_MAX && name[length]) {
        unsigned char ch = (unsigned char)name[length];
        if (ch < 0x21U || ch > 0x7EU) return -1;
        ++length;
    }
    if (!length || length == PE64_MODULE_NAME_MAX) return -1;
    *length_out = length;
    return 0;
}

static int pe64_module_name_equal(const char *a, const char *b) {
    if (!a || !b) return 0;
    for (uint32_t i = 0; i < PE64_MODULE_NAME_MAX; ++i) {
        char ac = a[i], bc = b[i];
        if (ac >= 'A' && ac <= 'Z') ac = (char)(ac + ('a' - 'A'));
        if (bc >= 'A' && bc <= 'Z') bc = (char)(bc + ('a' - 'A'));
        if (ac != bc) return 0;
        if (!ac) return 1;
    }
    return 0;
}

static pe64_loaded_module_t *pe64_module_find(pe64_module_loader_t *loader,
                                             const char *name) {
    for (uint32_t i = 0; i < loader->count; ++i) {
        if (pe64_module_name_equal(loader->modules[i].module_name, name))
            return &loader->modules[i];
    }
    return NULL;
}

static int pe64_loader_import(void *opaque, const char *module_name,
                              const char *symbol_name, uint16_t ordinal,
                              uint64_t *address_out);

static int pe64_loader_map_record(pe64_module_loader_t *loader,
                                  const char *module_name,
                                  const void *image, uint64_t image_size,
                                  const pe64_image_info_t *info,
                                  uint64_t load_base, int require_dll,
                                  pe64_loaded_module_t **record_out) {
    uint32_t name_length = 0;
    if (!loader || !loader->modules || !image || !image_size || !info ||
        pe64_module_name_length(module_name, &name_length) != 0 ||
        loader->count >= loader->capacity)
        return -1;
    int is_dll = (info->characteristics & PE64_FILE_DLL) != 0;
    if ((require_dll && !is_dll) || (!require_dll && is_dll) ||
        !(info->characteristics & PE64_FILE_EXECUTABLE))
        return -1;
    if (!load_base) load_base = info->preferred_base;

    pe64_loaded_module_t *record = &loader->modules[loader->count++];
    memset(record, 0, sizeof(*record));
    memcpy(record->module_name, module_name, name_length);
    record->info = *info;
    record->image = (pe64_module_image_t){
        .image = image,
        .image_size = image_size,
        .info = &record->info,
        .load_base = load_base,
    };
    record->state = PE64_MODULE_MAPPING;
    if (pe64_map_image(loader->pml4, image, image_size, &record->info,
                       load_base, pe64_loader_import, loader,
                       &record->entry) != 0) {
        record->state = PE64_MODULE_FAILED;
        return -1;
    }
    record->state = PE64_MODULE_MAPPED;
    if (loader->next_initialization_order == UINT32_MAX) return -1;
    record->initialization_order = loader->next_initialization_order++;
    if (record_out) *record_out = record;
    return 0;
}

static pe64_loaded_module_t *pe64_loader_require_dll(
    pe64_module_loader_t *loader, const char *module_name) {
    uint32_t ignored_length = 0;
    if (!loader || pe64_module_name_length(module_name,
                                            &ignored_length) != 0)
        return NULL;
    pe64_loaded_module_t *existing = pe64_module_find(loader, module_name);
    if (existing)
        return existing->state == PE64_MODULE_FAILED ? NULL : existing;
    if (loader->count >= loader->capacity ||
        loader->load_depth >= PE64_MODULE_LOAD_DEPTH_MAX)
        return NULL;

    const void *image = NULL;
    uint64_t image_size = 0;
    if (!loader->source_resolver || !loader->base_allocator ||
        loader->source_resolver(loader->resolver_context, module_name,
                                &image, &image_size) != 0 ||
        !image || !image_size)
        return NULL;

    pe64_image_info_t *info = kmalloc(sizeof(*info));
    if (!info) return NULL;
    if (pe64_inspect_image(image, image_size, info) != 0 ||
        !(info->characteristics & PE64_FILE_DLL) ||
        !(info->characteristics & PE64_FILE_EXECUTABLE)) {
        kfree(info);
        return NULL;
    }
    uint64_t load_base = 0;
    if (loader->base_allocator(loader->resolver_context, module_name, info,
                               &load_base) != 0) {
        kfree(info);
        return NULL;
    }
    pe64_loaded_module_t *record = NULL;
    ++loader->load_depth;
    int map_rc = pe64_loader_map_record(loader, module_name, image,
                                        image_size, info, load_base, 1,
                                        &record);
    --loader->load_depth;
    kfree(info);
    if (map_rc != 0)
        return NULL;
    return record;
}

static int pe64_loader_resolve_forwarder(
    void *opaque, const char *module_name,
    pe64_module_image_t *image_out) {
    pe64_module_loader_t *loader = opaque;
    if (!image_out) return -1;
    pe64_loaded_module_t *record = pe64_loader_require_dll(loader,
                                                          module_name);
    if (!record) return -1;
    *image_out = record->image;
    return 0;
}

static int pe64_loader_import(void *opaque, const char *module_name,
                              const char *symbol_name, uint16_t ordinal,
                              uint64_t *address_out) {
    pe64_module_loader_t *loader = opaque;
    if (!address_out) return -1;
    pe64_loaded_module_t *record = pe64_loader_require_dll(loader,
                                                          module_name);
    if (!record) return -1;
    return pe64_resolve_export(&record->image, symbol_name, ordinal,
                               !symbol_name, pe64_loader_resolve_forwarder,
                               loader, address_out);
}

int pe64_load_executable(uint64_t pml4, const char *root_name,
                         const void *root_image, uint64_t root_image_size,
                         uint64_t root_load_base,
                         pe64_module_source_resolver_t source_resolver,
                         pe64_module_base_allocator_t base_allocator,
                         void *resolver_context,
                         pe64_loaded_module_t *modules,
                         uint32_t module_capacity, uint32_t *module_count_out,
                         uint64_t *entry_out) {
    if (module_count_out) *module_count_out = 0;
    if (entry_out) *entry_out = 0;
    uint32_t ignored_length = 0;
    if (!pml4 || !root_image || !root_image_size || !source_resolver ||
        !base_allocator || !modules || !module_capacity ||
        module_capacity > PE64_LOADED_MODULE_LIMIT || !module_count_out ||
        !entry_out || pe64_module_name_length(root_name, &ignored_length) != 0)
        return -1;

    pe64_image_info_t root_info;
    if (pe64_inspect_image(root_image, root_image_size, &root_info) != 0 ||
        !(root_info.characteristics & PE64_FILE_EXECUTABLE) ||
        (root_info.characteristics & PE64_FILE_DLL) ||
        (root_info.subsystem != PE64_SUBSYSTEM_WINDOWS_GUI &&
         root_info.subsystem != PE64_SUBSYSTEM_WINDOWS_CUI))
        return -1;
    memset(modules, 0, (size_t)module_capacity * sizeof(*modules));
    pe64_module_loader_t loader = {
        .pml4 = pml4,
        .source_resolver = source_resolver,
        .base_allocator = base_allocator,
        .resolver_context = resolver_context,
        .modules = modules,
        .capacity = module_capacity,
    };
    pe64_loaded_module_t *root = NULL;
    int rc = pe64_loader_map_record(&loader, root_name, root_image,
                                    root_image_size, &root_info,
                                    root_load_base, 0, &root);
    *module_count_out = loader.count;
    if (rc != 0 || !root) return -1;
    *entry_out = root->entry;
    return 0;
}
