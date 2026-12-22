#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "driver_compat_linux_link_set.h"
#include "driver_compat_sha256.h"

static uint8_t image[0x4000], code[2][4096], data[2][4096];
static const uint8_t kernel_percpu[16] = {0xA5, 0x5A};
static driver_compat_linux_link_result_t result;
static int collision;

static int matches(const char *a, uint32_t n, const char *b) {
    return strlen(b) == n && !memcmp(a, b, n);
}

static int kernel_has(void *context, const char *name, uint32_t size) {
    (void)context;
    return collision && matches(name, size, "linked_add");
}

static int import(void *context, const char *name, uint32_t size,
                  const driver_compat_elf64_module_metadata_t *metadata, uint32_t *id) {
    (void)context;
    if (!metadata->gpl_compatible) return -1;
    if (matches(name, size, "broker_probe")) { *id = 17; return 0; }
    if (matches(name, size, "broker_other")) { *id = 23; return 0; }
    return -1;
}

static uint8_t *read_file(const char *path, uint64_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END)) { fclose(f); return NULL; }
    long length = ftell(f);
    if (length <= 0 || fseek(f, 0, SEEK_SET)) { fclose(f); return NULL; }
    uint8_t *p = malloc((size_t)length);
    if (!p || fread(p, 1, (size_t)length, f) != (size_t)length) {
        free(p); fclose(f); return NULL;
    }
    fclose(f); *size = (uint64_t)length; return p;
}

int main(int argc, char **argv) {
    if (argc != 3) return 1;
    driver_compat_linux_link_module_t modules[2] = {0};
    driver_compat_linux_link_export_t exports[2] = {
        {"linked_add", 10, NULL, 0, 0, DRIVER_COMPAT_LINUX_LINK_FUNCTION, 0, 0, 0},
        {"linked_counter", 14, NULL, 0, 0, DRIVER_COMPAT_LINUX_LINK_OBJECT, 8, 0, 0},
    };
    driver_compat_linux_link_policy_t policy = {
        .vermagic = "test", .kernel_percpu_size = sizeof(kernel_percpu),
        .resolve_import = import, .kernel_has_symbol = kernel_has,
    };
    int status = 1;
    uint8_t *files[2] = {NULL, NULL};
    for (unsigned i = 0; i < 2; ++i) {
        files[i] = read_file(argv[i + 1], &modules[i].file_size);
        if (!files[i]) goto done;
        modules[i].file = files[i];
        modules[i].guest_base = i ? 0x2000 : 0x1000;
        modules[i].percpu_base = i ? 0x100 : 0x80;
        modules[i].code_scratch = code[i]; modules[i].code_capacity = sizeof(code[i]);
        modules[i].data_scratch = data[i]; modules[i].data_capacity = sizeof(data[i]);
        if (driver_compat_sha256_digest(files[i], (size_t)modules[i].file_size, modules[i].sha256)) goto done;
    }
#define LINK() driver_compat_linux_link_set(&policy, modules, 2, exports, 2, image, sizeof(image), \
    sizeof(image), 0x3000, 0x1000, kernel_percpu, &result)
    if (LINK() || result.image.code_range_count != 2 || result.image.hostcall_count != 2 ||
        result.modules[0].export_count != 2) goto done;
    for (unsigned i = 0; i < 2; ++i)
        for (unsigned j = 0; j < sizeof(code[i]); ++j)
            if (code[i][j] || data[i][j]) goto done;
    modules[1].sha256[0] ^= 1;
    if (LINK() == 0 || result.image.code_range_count) goto done;
    modules[1].sha256[0] ^= 1;
    collision = 1;
    if (LINK() == 0) goto done;
    collision = 0;
    exports[0].name_space = "MISSING"; exports[0].namespace_length = 7;
    if (LINK() == 0) goto done;
    exports[0].name_space = NULL; exports[0].namespace_length = 0;
    exports[0].provider = 1;
    if (LINK() == 0) goto done;
    exports[0].provider = 0;
    exports[1].object_size = 7;
    if (LINK() == 0) goto done;
    exports[1].object_size = 8;
    modules[1].code_scratch = modules[0].code_scratch;
    if (LINK() == 0) goto done;
    status = 0;
    puts("PASS link set: manifest, hashes, namespace, order, types and scratch isolation");
done:
    free(files[0]); free(files[1]);
    return status;
}
