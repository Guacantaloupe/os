#include "../kernel/user/system_update.h"
#include "../kernel/user/driver_compat_sha256.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif
#include <unistd.h>

static void make_package(const char *path, uint32_t build, const char *release,
                         const char *payload, int corrupt_sha) {
    os_system_update_package_v1_t header;
    memset(&header, 0, sizeof(header));
    header.magic = OS_SYSTEM_UPDATE_PACKAGE_MAGIC;
    header.version = OS_SYSTEM_UPDATE_PACKAGE_VERSION;
    header.header_size = sizeof(header);
    header.trust_class = OS_SYSTEM_UPDATE_TRUST_LOCAL;
    header.total_size = sizeof(header) + strlen(payload);
    header.build_number = build;
    snprintf(header.release, sizeof(header.release), "%s", release);
    snprintf(header.source, sizeof(header.source), "local");
    assert(driver_compat_sha256_digest(payload, strlen(payload),
                                       header.payload_sha256) == 0);
    if (corrupt_sha) header.payload_sha256[0] ^= 0xff;
    FILE *file = fopen(path, "wb");
    assert(file);
    assert(fwrite(&header, 1, sizeof(header), file) == sizeof(header));
    assert(fwrite(payload, 1, strlen(payload), file) == strlen(payload));
    assert(fclose(file) == 0);
}

static void read_payload(const char *path, char *buffer, size_t capacity) {
    FILE *file = fopen(path, "rb");
    assert(file);
    size_t count = fread(buffer, 1, capacity - 1U, file);
    buffer[count] = '\0';
    assert(fclose(file) == 0);
}

int main(void) {
    char root[256];
    snprintf(root, sizeof(root), "build/tests/update-test-%ld", (long)getpid());
    char package[320], second[320], bad[320], manifest[320], payload[320];
    snprintf(package, sizeof(package), "%s/pkg8.bin", root);
    snprintf(second, sizeof(second), "%s/pkg9.bin", root);
    snprintf(bad, sizeof(bad), "%s/bad.bin", root);
    snprintf(manifest, sizeof(manifest), "%s/active/%s", root,
             OS_SYSTEM_UPDATE_MANIFEST);
    snprintf(payload, sizeof(payload), "%s/active/%s", root,
             OS_SYSTEM_UPDATE_PAYLOAD);
#ifdef _WIN32
    (void)_mkdir(root);
#else
    (void)mkdir(root, 0700);
#endif

    os_system_update_package_v1_t header;
    make_package(package, 8, "os-0.8", "version 8 payload", 0);
    make_package(second, 9, "os-0.9", "version 9 payload", 0);
    make_package(bad, 10, "os-0.10", "bad payload", 1);

    assert(os_update_validate_package(package, 0, &header) == OS_UPDATE_OK);
    assert(header.build_number == 8);
    assert(strcmp(header.release, "os-0.8") == 0);
    assert(strcmp(header.source, "local") == 0);
    assert(os_update_validate_package(package, 7, &header) == OS_UPDATE_OK);
    assert(os_update_validate_package(package, 8, &header) ==
           OS_UPDATE_BUILD_NOT_NEWER);
    assert(os_update_validate_package(bad, 0, &header) == OS_UPDATE_INVALID);
    assert(os_update_validate_package("/nonexistent/update.osbin", 0, &header) ==
           OS_UPDATE_NOT_FOUND);

    /* Stage does not touch active, and a bad package never stages. */
    assert(os_update_validate_package(bad, 0, &header) == OS_UPDATE_INVALID);
    assert(os_update_stage(bad, root, 0, &header) == OS_UPDATE_INVALID);
    assert(os_update_apply(root) == OS_UPDATE_NO_STAGED);
    assert(os_update_stage(package, root, 7, &header) == OS_UPDATE_OK);
    assert(header.build_number == 8);
    assert(os_update_apply(root) == OS_UPDATE_OK);
    char contents[64];
    read_payload(payload, contents, sizeof(contents));
    assert(strcmp(contents, "version 8 payload") == 0);
    assert(os_update_active_manifest(root, &header) == OS_UPDATE_OK);
    assert(header.build_number == 8);

    /* Upgrade: the old active becomes the rollback target. */
    assert(os_update_stage(second, root, 8, &header) == OS_UPDATE_OK);
    assert(os_update_apply(root) == OS_UPDATE_OK);
    assert(os_update_active_manifest(root, &header) == OS_UPDATE_OK);
    assert(header.build_number == 9);
    read_payload(payload, contents, sizeof(contents));
    assert(strcmp(contents, "version 9 payload") == 0);

    /* A failed verification rolls back to the previous version. */
    assert(os_update_rollback(root) == OS_UPDATE_OK);
    assert(os_update_active_manifest(root, &header) == OS_UPDATE_OK);
    assert(header.build_number == 8);
    read_payload(payload, contents, sizeof(contents));
    assert(strcmp(contents, "version 8 payload") == 0);
    assert(os_update_rollback(root) == OS_UPDATE_NO_PREVIOUS);

    /* A verified boot confirms the active slot and discards rollback data. */
    assert(os_update_stage(second, root, 8, &header) == OS_UPDATE_OK);
    assert(os_update_apply(root) == OS_UPDATE_OK);
    assert(os_update_confirm(root) == OS_UPDATE_OK);
    assert(os_update_rollback(root) == OS_UPDATE_NO_PREVIOUS);
    assert(os_update_active_manifest(root, &header) == OS_UPDATE_OK);
    assert(header.build_number == 9);

    /* Re-staging replaces an unapplied staged slot. */
    assert(os_update_stage(second, root, 0, &header) == OS_UPDATE_OK);
    assert(os_update_stage(package, root, 0, &header) == OS_UPDATE_OK);
    assert(os_update_apply(root) == OS_UPDATE_OK);
    assert(os_update_active_manifest(root, &header) == OS_UPDATE_OK);
    assert(header.build_number == 8);

    puts("System update package validation, staging and rollback PASS");
    return 0;
}
