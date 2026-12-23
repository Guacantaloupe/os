#include "driver_compat_linux_link_set.h"
#include "driver_compat_sha256.h"

typedef struct {
    const driver_compat_linux_link_policy_t *policy;
    const driver_compat_linux_link_module_t *modules;
    const driver_compat_linux_link_export_t *exports;
    uint32_t export_count;
    uint32_t current;
    driver_compat_linux_link_result_t *result;
} link_context_t;

static int equal_bytes(const void *a, const void *b, uint32_t size) {
    const uint8_t *x = a, *y = b;
    if (!size) return 1;
    if (!x || !y) return 0;
    for (uint32_t i = 0; i < size; ++i) if (x[i] != y[i]) return 0;
    return 1;
}

static void erase(void *memory, uint32_t size) {
    volatile uint8_t *bytes = memory;
    if (bytes) for (uint32_t i = 0; i < size; ++i) bytes[i] = 0;
}

static int overlaps(const void *a, uint64_t an, const void *b, uint64_t bn) {
    uintptr_t x = (uintptr_t)a, y = (uintptr_t)b;
    if (!an || !bn) return 0;
    if (!a || !b || an > UINTPTR_MAX - x || bn > UINTPTR_MAX - y) return 1;
    return x < y + (uintptr_t)bn && y < x + (uintptr_t)an;
}

static int valid_text(const char *text, uint32_t size, uint32_t limit) {
    if (size > limit || (size && !text)) return 0;
    for (uint32_t i = 0; i < size; ++i)
        if ((uint8_t)text[i] < 0x21U || (uint8_t)text[i] > 0x7EU) return 0;
    return 1;
}

static const driver_compat_linux_link_export_t *find_export(
    const link_context_t *context, const char *name, uint32_t size) {
    for (uint32_t i = 0; i < context->export_count; ++i) {
        const driver_compat_linux_link_export_t *entry = &context->exports[i];
        if (entry->name_length == size && equal_bytes(entry->name, name, size)) return entry;
    }
    return 0;
}

static int export_filter(void *opaque, const char *name, uint32_t size) {
    const link_context_t *context = opaque;
    const driver_compat_linux_link_export_t *entry = find_export(context, name, size);
    return entry && entry->provider == context->current;
}

static int namespace_allowed(const driver_compat_linux_link_export_t *entry,
                             const driver_compat_elf64_module_metadata_t *metadata) {
    if (!metadata || metadata->gpl_compatible > 1U ||
        metadata->imported_namespace_count > DRIVER_COMPAT_ELF64_IMPORT_NAMESPACE_MAX ||
        ((entry->flags & DRIVER_COMPAT_LINUX_LINK_GPL_ONLY) && !metadata->gpl_compatible))
        return 0;
    if (!entry->namespace_length) return 1;
    for (uint32_t i = 0; i < metadata->imported_namespace_count; ++i) {
        const driver_compat_elf64_string_view_t *ns = &metadata->imported_namespaces[i];
        if (ns->name_length == entry->namespace_length &&
            equal_bytes(ns->name, entry->name_space, ns->name_length)) return 1;
    }
    return 0;
}

static int resolve_link_symbol(void *opaque, const char *name, uint32_t size,
                               uint32_t type,
                               const driver_compat_elf64_module_metadata_t *metadata,
                               uint32_t *address) {
    const link_context_t *context = opaque;
    const driver_compat_linux_link_export_t *entry = find_export(context, name, size);
    if (!entry) return DRIVER_COMPAT_ELF64_RESOLVE_ABSENT;
    if (entry->provider >= context->current || !namespace_allowed(entry, metadata) ||
        (type && type != entry->type)) return -1;
    const driver_compat_elf64_image_info_t *info = &context->result->modules[entry->provider];
    for (uint32_t i = 0; i < info->export_count; ++i) {
        const driver_compat_elf64_export_t *symbol = &info->exports[i];
        if (symbol->name_length != size || !equal_bytes(symbol->name, name, size)) continue;
        uint64_t target = (uint64_t)context->modules[entry->provider].guest_base + symbol->guest_offset;
        if (symbol->symbol_type != entry->type || !target || target >= DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX)
            return -1;
        *address = (uint32_t)target;
        return 0;
    }
    return -1;
}

static int resolve_import(void *opaque, const char *name, uint32_t size,
                          const driver_compat_elf64_module_metadata_t *metadata, uint32_t *id) {
    const link_context_t *context = opaque;
    return context->policy->resolve_import ? context->policy->resolve_import(
        context->policy->context, name, size, metadata, id) : -1;
}

static int resolve_percpu(void *opaque, const char *name, uint32_t size,
                          const driver_compat_elf64_module_metadata_t *metadata, uint32_t *offset) {
    const link_context_t *context = opaque;
    return context->policy->resolve_percpu ? context->policy->resolve_percpu(
        context->policy->context, name, size, metadata, offset) : -1;
}

static int resolve_kernel_data(void *opaque, const char *name, uint32_t size,
                               const driver_compat_elf64_module_metadata_t *metadata,
                               uint32_t *slot, uint64_t *value) {
    const link_context_t *context = opaque;
    return context->policy->resolve_kernel_data ? context->policy->resolve_kernel_data(
        context->policy->context, name, size, metadata, slot, value) : -1;
}

static int validate_crc(void *opaque, const char *name, uint32_t size, uint32_t crc) {
    const link_context_t *context = opaque;
    const driver_compat_linux_link_export_t *entry = find_export(context, name, size);
    if (entry) return entry->provider < context->current && entry->crc == crc ? 0 : -1;
    return context->policy->validate_crc ? context->policy->validate_crc(
        context->policy->context, name, size, crc) : -1;
}

static int exports_valid(const link_context_t *context) {
    const driver_compat_elf64_image_info_t *info = &context->result->modules[context->current];
    uint32_t expected = 0;
    for (uint32_t i = 0; i < context->export_count; ++i) {
        const driver_compat_linux_link_export_t *entry = &context->exports[i];
        if (entry->provider != context->current) continue;
        ++expected;
        uint32_t matches = 0;
        for (uint32_t j = 0; j < info->export_count; ++j) {
            const driver_compat_elf64_export_t *symbol = &info->exports[j];
            if (symbol->name_length != entry->name_length ||
                !equal_bytes(symbol->name, entry->name, entry->name_length)) continue;
            uint64_t end = (uint64_t)info->code_size + info->data_size;
            if (symbol->symbol_type != entry->type || symbol->guest_offset >= end ||
                (entry->type == DRIVER_COMPAT_LINUX_LINK_FUNCTION && symbol->guest_offset >= info->code_size) ||
                (entry->type == DRIVER_COMPAT_LINUX_LINK_OBJECT &&
                 (symbol->guest_offset < info->code_size || symbol->symbol_size != entry->object_size ||
                  symbol->symbol_size > end - symbol->guest_offset))) return 0;
            ++matches;
        }
        if (matches != 1U) return 0;
    }
    return info->export_count == expected;
}

int driver_compat_linux_link_set(
    const driver_compat_linux_link_policy_t *policy,
    const driver_compat_linux_link_module_t *modules, uint32_t module_count,
    const driver_compat_linux_link_export_t *exports, uint32_t export_count,
    uint8_t *image, uint32_t image_capacity, uint32_t image_size,
    uint32_t percpu_guest_base, uint32_t percpu_size,
    const uint8_t *kernel_percpu_initial, driver_compat_linux_link_result_t *result) {
    driver_compat_linux_image_module_t views[DRIVER_COMPAT_LINUX_IMAGE_MODULE_MAX];
    if (!policy || !policy->vermagic || !policy->kernel_has_symbol || !modules || !result ||
        !image || !image_size || image_size > image_capacity || image_size > DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX ||
        !module_count || module_count > DRIVER_COMPAT_LINUX_IMAGE_MODULE_MAX ||
        export_count > DRIVER_COMPAT_LINUX_LINK_EXPORT_MAX || (export_count && !exports) ||
        (policy->helper_count && !policy->helpers) || policy->helper_count > DRIVER_COMPAT_ELF64_IMPORT_MAX ||
        policy->kernel_percpu_size > percpu_size || (policy->kernel_percpu_size && !kernel_percpu_initial)) return -1;
    /* Reject aliases before writing or erasing any caller memory. */
    const void *inputs[7] = {policy, modules, exports, policy->helpers, kernel_percpu_initial, result, image};
    uint64_t sizes[7] = {sizeof(*policy), (uint64_t)module_count * sizeof(*modules),
        (uint64_t)export_count * sizeof(*exports), (uint64_t)policy->helper_count * sizeof(*policy->helpers),
        policy->kernel_percpu_size, sizeof(*result), image_size};
    if (overlaps(result, sizeof(*result), image, image_size)) return -1;
    for (uint32_t i = 0; i < 5U; ++i)
        if (overlaps(result, sizeof(*result), inputs[i], sizes[i]) ||
            overlaps(image, image_size, inputs[i], sizes[i])) return -1;
    for (uint32_t i = 0; i < module_count; ++i) {
        const driver_compat_linux_link_module_t *m = &modules[i];
        if (!m->file || !m->file_size || m->file_size > DRIVER_COMPAT_ELF64_FILE_MAX ||
            !m->code_scratch || !m->data_scratch || !m->code_capacity || !m->data_capacity ||
            m->code_capacity > DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX ||
            m->data_capacity > DRIVER_COMPAT_X64_LINUX_MODULE_IMAGE_MAX ||
            m->version_length >= DRIVER_COMPAT_ELF64_MODULE_VERSION_MAX ||
            (m->version_length && !m->version)) return -1;
        const void *w[2] = {m->code_scratch, m->data_scratch};
        uint32_t n[2] = {m->code_capacity, m->data_capacity};
        for (uint32_t k = 0; k < 2U; ++k) {
            if (overlaps(w[k], n[k], result, sizeof(*result)) || overlaps(w[k], n[k], image, image_size) ||
                overlaps(w[k], n[k], m->file, m->file_size) || overlaps(w[k], n[k], m->version, m->version_length)) return -1;
            for (uint32_t j = 0; j < 5U; ++j)
                if (overlaps(w[k], n[k], inputs[j], sizes[j])) return -1;
            for (uint32_t j = 0; j <= i; ++j) {
                const driver_compat_linux_link_module_t *p = &modules[j];
                if (overlaps(w[k], n[k], p->file, p->file_size) ||
                    overlaps(w[k], n[k], p->version, p->version_length) ||
                    (j < i && (overlaps(w[k], n[k], p->code_scratch, p->code_capacity) ||
                               overlaps(w[k], n[k], p->data_scratch, p->data_capacity))) ||
                    (j == i && k == 1U && overlaps(w[k], n[k], m->code_scratch, m->code_capacity))) return -1;
            }
        }
        if (overlaps(result, sizeof(*result), m->file, m->file_size) || overlaps(image, image_size, m->file, m->file_size) ||
            overlaps(result, sizeof(*result), m->version, m->version_length) || overlaps(image, image_size, m->version, m->version_length)) return -1;
    }
    link_context_t context = {policy, modules, exports, export_count, 0, result};
    for (uint32_t i = 0; i < export_count; ++i) {
        const driver_compat_linux_link_export_t *e = &exports[i];
        if (!e->name_length || e->name_length >= DRIVER_COMPAT_ELF64_SYMBOL_NAME_MAX ||
            !valid_text(e->name, e->name_length, DRIVER_COMPAT_ELF64_SYMBOL_NAME_MAX - 1U) ||
            !valid_text(e->name_space, e->namespace_length, DRIVER_COMPAT_LINUX_LINK_NAMESPACE_MAX) ||
            e->provider >= module_count || (e->type != DRIVER_COMPAT_LINUX_LINK_FUNCTION && e->type != DRIVER_COMPAT_LINUX_LINK_OBJECT) ||
            (e->type == DRIVER_COMPAT_LINUX_LINK_OBJECT ? !e->object_size : e->object_size != 0U) ||
            (e->flags & ~DRIVER_COMPAT_LINUX_LINK_GPL_ONLY) ||
            (e->name_length == 13U && equal_bytes(e->name, "module_layout", 13U)) ||
            (e->name_length == 11U && equal_bytes(e->name, "init_module", 11U)) ||
            (e->name_length == 14U && equal_bytes(e->name, "cleanup_module", 14U)) ||
            policy->kernel_has_symbol(policy->context, e->name, e->name_length) != 0) return -1;
        for (uint32_t j = 0; j < i; ++j)
            if (exports[j].name_length == e->name_length && equal_bytes(exports[j].name, e->name, e->name_length)) return -1;
        for (uint32_t j = 0; j < module_count; ++j)
            if (overlaps(modules[j].code_scratch, modules[j].code_capacity, e->name, e->name_length) ||
                overlaps(modules[j].data_scratch, modules[j].data_capacity, e->name, e->name_length) ||
                overlaps(modules[j].code_scratch, modules[j].code_capacity, e->name_space, e->namespace_length) ||
                overlaps(modules[j].data_scratch, modules[j].data_capacity, e->name_space, e->namespace_length)) return -1;
        if (overlaps(result, sizeof(*result), e->name, e->name_length) || overlaps(image, image_size, e->name, e->name_length) ||
            overlaps(result, sizeof(*result), e->name_space, e->namespace_length) || overlaps(image, image_size, e->name_space, e->namespace_length)) return -1;
    }
    erase(result, sizeof(*result));
    for (uint32_t i = 0; i < module_count; ++i) {
        const driver_compat_linux_link_module_t *m = &modules[i];
        driver_compat_elf64_link_options_t link = {m->guest_base, m->percpu_base, resolve_link_symbol, &context};
        uint8_t digest[32];
        context.current = i;
        if (driver_compat_sha256_digest(m->file, (size_t)m->file_size, digest) || !equal_bytes(digest, m->sha256, 32U) ||
            (policy->validate_module && policy->validate_module(policy->context, m->file, m->file_size, digest)) ||
            driver_compat_elf64_link_linux_x86_64_with_helpers(m->file, m->file_size, policy->vermagic,
                resolve_import, resolve_percpu, resolve_kernel_data, policy->kernel_percpu_size, validate_crc,
                export_filter, &context, &context, &link, policy->helpers, policy->helper_count,
                m->code_scratch, m->code_capacity, m->data_scratch, m->data_capacity, &result->modules[i]) ||
            result->modules[i].module_version_length != m->version_length ||
            !equal_bytes(result->modules[i].module_version, m->version, m->version_length) || !exports_valid(&context)) goto fail;
        views[i] = (driver_compat_linux_image_module_t){m->guest_base, m->percpu_base, m->code_scratch,
            m->code_capacity, m->data_scratch, m->data_capacity, &result->modules[i]};
    }
    if (driver_compat_linux_shared_image_build(image, image_capacity, image_size, percpu_guest_base, percpu_size,
            kernel_percpu_initial, policy->kernel_percpu_size, views, module_count, &result->image)) goto fail;
    for (uint32_t i = 0; i < module_count; ++i) {
        erase(modules[i].code_scratch, modules[i].code_capacity);
        erase(modules[i].data_scratch, modules[i].data_capacity);
    }
    return 0;
fail:
    for (uint32_t i = 0; i < module_count; ++i) {
        erase(modules[i].code_scratch, modules[i].code_capacity);
        erase(modules[i].data_scratch, modules[i].data_capacity);
    }
    erase(image, image_size);
    erase(result, sizeof(*result));
    return -1;
}
