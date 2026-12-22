#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver_compat_linux_shared_image.h"

enum { PROVIDER_BASE = 0x1000, CONSUMER_BASE = 0x2000,
       PERCPU_BASE = 0x3000, IMAGE_SIZE = 0x4000 };
static uint8_t image[IMAGE_SIZE];
static uint8_t code[4096], data[4096];
static uint8_t module_code[2][4096], module_data[2][4096];
static driver_compat_elf64_image_info_t provider, consumer;
static driver_compat_linux_image_module_t modules[2];
static const uint8_t kernel_percpu[16] = {0xA5, 0x5A};
static int deny_imports;
static int export_percpu;

static int name_is(const char *name, uint32_t length, const char *expected) {
    return strlen(expected) == length && !memcmp(name, expected, length);
}

static int export_filter(void *context, const char *name, uint32_t length) {
    (void)context;
    return name_is(name, length, "linked_add") || name_is(name, length, "linked_counter") ||
        (export_percpu && name_is(name, length, "provider_local"));
}

static int resolve_symbol(void *context, const char *name, uint32_t length,
                          uint32_t type,
                          const driver_compat_elf64_module_metadata_t *metadata,
                          uint32_t *address) {
    (void)context;
    if (deny_imports) return -1;
    if (!metadata->gpl_compatible) return -1;
    for (uint32_t i = 0; i < provider.export_count; ++i) {
        const driver_compat_elf64_export_t *entry = &provider.exports[i];
        if (entry->name_length != length || memcmp(entry->name, name, length)) continue;
        if (type && type != entry->symbol_type) return -1;
        *address = PROVIDER_BASE + entry->guest_offset;
        return 0;
    }
    return DRIVER_COMPAT_ELF64_RESOLVE_ABSENT;
}

static int resolve_hostcall(void *context, const char *name, uint32_t length,
                            const driver_compat_elf64_module_metadata_t *metadata,
                            uint32_t *id) {
    (void)context;
    if (!metadata->gpl_compatible) return -1;
    if (name_is(name, length, "broker_probe")) { *id = 17U; return 0; }
    if (name_is(name, length, "broker_other")) { *id = 23U; return 0; }
    return DRIVER_COMPAT_ELF64_RESOLVE_ABSENT;
}

static int resolve_percpu(void *context, const char *name, uint32_t length,
                          const driver_compat_elf64_module_metadata_t *metadata,
                          uint32_t *offset) {
    (void)context; (void)name; (void)length; (void)metadata; (void)offset;
    return DRIVER_COMPAT_ELF64_RESOLVE_ABSENT;
}

static int dispatch_hostcall(void *context, uint32_t id,
                              const driver_compat_x64_instance_t *guest, uint64_t *value) {
    (void)guest;
    unsigned *counts = context;
    if (id == 17U) ++counts[0];
    else if (id == 23U) ++counts[1];
    else return -1;
    *value = 0;
    return 0;
}

static uint8_t *read_file(const char *path, uint64_t *size) {
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    if (fseek(file, 0, SEEK_END)) { fclose(file); return NULL; }
    long length = ftell(file);
    if (length <= 0 || fseek(file, 0, SEEK_SET)) { fclose(file); return NULL; }
    uint8_t *bytes = malloc((size_t)length);
    if (!bytes || fread(bytes, 1, (size_t)length, file) != (size_t)length) {
        free(bytes); fclose(file); return NULL;
    }
    fclose(file);
    *size = (uint64_t)length;
    return bytes;
}

static int link_module(const uint8_t *file, uint64_t size, uint32_t base,
                       driver_compat_elf64_image_info_t *info) {
    driver_compat_elf64_link_options_t link = {
        .guest_base = base, .percpu_base = base == PROVIDER_BASE ? 0x80U : 0x100U,
        .resolve_symbol = resolve_symbol,
    };
    return driver_compat_elf64_link_linux_x86_64(
        file, size, "test", resolve_hostcall, resolve_percpu, NULL, sizeof(kernel_percpu), NULL,
        export_filter, NULL,
        NULL, &link, code, sizeof(code), data, sizeof(data), info);
}

static int save_module(uint32_t base, const driver_compat_elf64_image_info_t *info,
                       uint32_t index) {
    if (!info->hostcall_count || info->readonly_data_size > info->data_size ||
        info->percpu_offset > info->data_size ||
        info->percpu_size > info->data_size - info->percpu_offset ||
        !info->percpu_size || info->percpu_size > 0x80U ||
        (uint64_t)base + info->code_size + info->data_size > IMAGE_SIZE ||
        info->code_size > sizeof(code) || info->data_size > sizeof(data)) return -1;
    uint8_t original[sizeof(code)];
    const uint32_t missing_id[] = {99U};
    memcpy(original, code, info->code_size);
    if (driver_compat_elf64_link_hostcall_thunks(code, sizeof(code), base, info,
            IMAGE_SIZE, missing_id, 1) == 0 || memcmp(original, code, info->code_size))
        return -1;
    memcpy(module_code[index], code, info->code_size);
    memcpy(module_data[index], data, info->data_size);
    modules[index] = (driver_compat_linux_image_module_t){
        .guest_base = base, .percpu_base = index ? 0x100U : 0x80U,
        .code = module_code[index], .code_capacity = sizeof(module_code[index]),
        .data = module_data[index], .data_capacity = sizeof(module_data[index]), .info = info,
    };
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 3) return 1;
    uint64_t provider_size, consumer_size;
    uint8_t *p = read_file(argv[1], &provider_size);
    uint8_t *c = read_file(argv[2], &consumer_size);
    driver_compat_x64_instance_t *instance = calloc(1, sizeof(*instance));
    driver_compat_linux_shared_image_t plan;
    uint32_t consumer_entry = 0, counter = 0;
    int result = 1, stage = 0;
    if (!p || !c || !instance) goto done;
    stage = 1;
    if (link_module(p, provider_size, PROVIDER_BASE, &provider) || provider.export_count != 2 ||
        save_module(PROVIDER_BASE, &provider, 0)) goto done;
    for (uint32_t i = 0; i < provider.export_count; ++i)
        if (name_is(provider.exports[i].name, provider.exports[i].name_length, "linked_counter"))
            counter = PROVIDER_BASE + provider.exports[i].guest_offset;
    if (!counter) goto done;
    stage = 2;
    export_percpu = 1;
    if (link_module(p, provider_size, PROVIDER_BASE, &consumer) == 0) goto done;
    export_percpu = 0;
    deny_imports = 1;
    if (link_module(c, consumer_size, CONSUMER_BASE, &consumer) == 0) goto done;
    deny_imports = 0;
    if (link_module(p, provider_size, PROVIDER_BASE + 1, &consumer) == 0 ||
        link_module(p, provider_size, DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX - 1, &consumer) == 0)
        goto done;
    stage = 3;
    if (link_module(c, consumer_size, CONSUMER_BASE, &consumer) ||
        save_module(CONSUMER_BASE, &consumer, 1)) goto done;
    modules[1].percpu_base = modules[0].percpu_base;
    if (driver_compat_linux_shared_image_build(image, sizeof(image), sizeof(image),
            PERCPU_BASE, IMAGE_SIZE - PERCPU_BASE, kernel_percpu, sizeof(kernel_percpu),
            modules, 2, &plan) == 0)
        goto done;
    stage = 4;
    modules[1].percpu_base = 0x100U;
    modules[1].guest_base = PROVIDER_BASE + 1U;
    if (driver_compat_linux_shared_image_build(image, sizeof(image), sizeof(image),
            PERCPU_BASE, IMAGE_SIZE - PERCPU_BASE, kernel_percpu, sizeof(kernel_percpu),
            modules, 2, &plan) == 0)
        goto done;
    modules[1].guest_base = CONSUMER_BASE;
    stage = 5;
    if (driver_compat_linux_shared_image_build(image, sizeof(image), sizeof(image),
            PERCPU_BASE + 1U, IMAGE_SIZE - PERCPU_BASE - 1U,
            kernel_percpu, sizeof(kernel_percpu), modules, 2, &plan) == 0) goto done;
    uint32_t thunk = consumer.hostcall_thunk_start;
    uint8_t original_opcode = module_code[1][thunk];
    module_code[1][thunk] = 0;
    memset(image, 0xAA, sizeof(image));
    if (driver_compat_linux_shared_image_build(image, sizeof(image), sizeof(image),
            PERCPU_BASE, IMAGE_SIZE - PERCPU_BASE, kernel_percpu, sizeof(kernel_percpu),
            modules, 2, &plan) == 0) goto done;
    for (uint32_t i = 0; i < sizeof(image); ++i) if (image[i]) goto done;
    module_code[1][thunk] = original_opcode;
    if (driver_compat_linux_shared_image_build(image, sizeof(image), sizeof(image),
            PERCPU_BASE, IMAGE_SIZE - PERCPU_BASE, kernel_percpu, sizeof(kernel_percpu),
            modules, 2, &plan) ||
        plan.code_range_count != 2 || plan.hostcall_count != 2) goto done;
    consumer_entry = CONSUMER_BASE + consumer.init_offset;
    stage = 6;
    if (driver_compat_x64_init_mapped(instance, image, plan.image_size,
            plan.code_ranges, plan.code_range_count, plan.memory_regions,
            plan.memory_region_count, plan.hostcall_ids, plan.hostcall_count) ||
        driver_compat_x64_set_segment_bases(instance, 0, plan.percpu_guest_base, 0) ||
        driver_compat_x64_start(instance, consumer_entry, 256)) goto done;
    unsigned calls[2] = {0};
    stage = 7;
    for (unsigned i = 0; i < 256; ++i) {
        driver_compat_x64_step_t step = driver_compat_x64_step(instance);
        if (step == DRIVER_COMPAT_X64_STEP_HALTED) break;
        if (step == DRIVER_COMPAT_X64_STEP_HOSTCALL) {
            if (driver_compat_x64_dispatch_hostcall(instance, dispatch_hostcall, calls)) goto done;
            continue;
        }
        if (step != DRIVER_COMPAT_X64_STEP_BLOCK) goto done;
    }
    uint64_t value = 0;
    uint8_t kernel_bytes[sizeof(kernel_percpu)];
    if (calls[0] != 2 || calls[1] != 1 || instance->state != DRIVER_COMPAT_X64_HALTED ||
        instance->gpr[DRIVER_COMPAT_X64_RAX] != 52 ||
        driver_compat_x64_guest_copy_from(instance, PERCPU_BASE, kernel_bytes,
                                          sizeof(kernel_bytes)) ||
        memcmp(kernel_bytes, kernel_percpu, sizeof(kernel_bytes)) ||
        driver_compat_x64_guest_copy_to(instance, PROVIDER_BASE, &value, 1) == 0 ||
        driver_compat_x64_guest_copy_from(instance, counter, &value, sizeof(value)) || value != 49)
        goto done;
    puts("PASS shared ELF image: cross-module calls, data, per-CPU slots, broker thunks and rejection");
    result = 0;
done:
    if (result) fprintf(stderr, "FAIL shared ELF image link test stage=%d state=%u fault=%u\n",
                        stage, instance ? instance->state : 0U, instance ? instance->fault : 0U);
    if (instance) { driver_compat_x64_destroy(instance); free(instance); }
    free(p); free(c);
    return result;
}
