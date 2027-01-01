#define _GNU_SOURCE
#include "system_update.h"
#include "driver_compat_sha256.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
#ifdef _WIN32
#include <io.h>
#define update_fsync _commit
#else
#define update_fsync fsync
#endif

#define UPDATE_PATH_MAX 512U

static int update_mkdir(const char *path) {
#ifdef _WIN32
    return mkdir(path);
#else
    return mkdir(path, 0700);
#endif
}

static int update_join(char *output, size_t capacity, const char *root,
                       const char *leaf) {
    int length = snprintf(output, capacity, "%s/%s", root, leaf);
    return length > 0 && (size_t)length < capacity ? 0 : -1;
}

static int update_slot_exists(const char *root, const char *leaf) {
    char path[UPDATE_PATH_MAX];
    struct stat info;
    if (update_join(path, sizeof(path), root, leaf) != 0) return 0;
    return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

static int update_read_file(const char *path, uint64_t maximum,
                            uint8_t **data_out, size_t *size_out) {
    *data_out = NULL;
    *size_out = 0;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return errno == ENOENT ? -2 : -1;
    struct stat info;
    if (fstat(fd, &info) != 0 || info.st_size < 0 ||
        (uint64_t)info.st_size > maximum) {
        (void)close(fd);
        return -1;
    }
    size_t size = (size_t)info.st_size;
    uint8_t *buffer = malloc(size ? size : 1U);
    if (!buffer) {
        (void)close(fd);
        return -1;
    }
    size_t done = 0;
    while (done < size) {
        ssize_t count = read(fd, buffer + done, size - done);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            free(buffer);
            (void)close(fd);
            return -1;
        }
        done += (size_t)count;
    }
    if (close(fd) != 0) {
        free(buffer);
        return -1;
    }
    *data_out = buffer;
    *size_out = size;
    return 0;
}

static int update_write_file(const char *path, const void *data, size_t size) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    const uint8_t *bytes = data;
    size_t done = 0;
    while (done < size) {
        ssize_t count = write(fd, bytes + done, size - done);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            (void)close(fd);
            (void)unlink(path);
            return -1;
        }
        done += (size_t)count;
    }
    int result = update_fsync(fd) == 0 ? 0 : -1;
    if (close(fd) != 0) result = -1;
    if (result != 0) (void)unlink(path);
    return result;
}

static void update_remove_slot(const char *root, const char *leaf) {
    char directory[UPDATE_PATH_MAX], manifest[UPDATE_PATH_MAX],
         payload[UPDATE_PATH_MAX];
    if (update_join(directory, sizeof(directory), root, leaf) != 0) return;
    if (update_join(manifest, sizeof(manifest), directory,
                    OS_SYSTEM_UPDATE_MANIFEST) == 0)
        (void)unlink(manifest);
    if (update_join(payload, sizeof(payload), directory,
                    OS_SYSTEM_UPDATE_PAYLOAD) == 0)
        (void)unlink(payload);
    (void)rmdir(directory);
}

/* Load and fully validate a package.  The caller owns *data_out. */
static int update_load_package(const char *package_path,
                               uint32_t current_build,
                               os_system_update_package_v1_t *header_out,
                               uint8_t **data_out, size_t *size_out) {
    if (!package_path || !header_out || !data_out || !size_out)
        return OS_UPDATE_INVALID;
    *data_out = NULL;
    *size_out = 0;
    uint8_t *data = NULL;
    size_t size = 0;
    int read_result = update_read_file(package_path,
        sizeof(os_system_update_package_v1_t) + OS_SYSTEM_UPDATE_MAX_PAYLOAD,
        &data, &size);
    if (read_result == -2) return OS_UPDATE_NOT_FOUND;
    if (read_result != 0) return OS_UPDATE_IO;
    os_system_update_package_v1_t header;
    if (size < sizeof(header)) {
        free(data);
        return OS_UPDATE_INVALID;
    }
    memcpy(&header, data, sizeof(header));
    if (!os_system_update_header_valid(&header, (uint64_t)size)) {
        free(data);
        return OS_UPDATE_INVALID;
    }
    uint8_t digest[32];
    if (driver_compat_sha256_digest(data + sizeof(header),
                                    size - sizeof(header), digest) != 0 ||
        memcmp(digest, header.payload_sha256, sizeof(digest)) != 0) {
        free(data);
        return OS_UPDATE_INVALID;
    }
    if (current_build && header.build_number <= current_build) {
        free(data);
        return OS_UPDATE_BUILD_NOT_NEWER;
    }
    *header_out = header;
    *data_out = data;
    *size_out = size;
    return OS_UPDATE_OK;
}

int os_update_validate_package(const char *package_path, uint32_t current_build,
                               os_system_update_package_v1_t *header_out) {
    uint8_t *data = NULL;
    size_t size = 0;
    os_system_update_package_v1_t header;
    int result = update_load_package(package_path, current_build, &header,
                                     &data, &size);
    free(data);
    if (result == OS_UPDATE_OK && header_out) *header_out = header;
    return result;
}

int os_update_stage(const char *package_path, const char *root,
                    uint32_t current_build,
                    os_system_update_package_v1_t *header_out) {
    if (!root) return OS_UPDATE_INVALID;
    os_system_update_package_v1_t header;
    uint8_t *data = NULL;
    size_t size = 0;
    int result = update_load_package(package_path, current_build, &header,
                                     &data, &size);
    if (result != OS_UPDATE_OK) return result;
    if (update_mkdir(root) != 0 && errno != EEXIST) {
        free(data);
        return OS_UPDATE_IO;
    }
    update_remove_slot(root, "staged.new");
    char staging[UPDATE_PATH_MAX], manifest[UPDATE_PATH_MAX],
         payload[UPDATE_PATH_MAX];
    if (update_join(staging, sizeof(staging), root, "staged.new") != 0 ||
        update_mkdir(staging) != 0) {
        free(data);
        return OS_UPDATE_IO;
    }
    size_t payload_size = size - sizeof(header);
    int failed = update_join(manifest, sizeof(manifest), staging,
                             OS_SYSTEM_UPDATE_MANIFEST) != 0 ||
        update_join(payload, sizeof(payload), staging,
                    OS_SYSTEM_UPDATE_PAYLOAD) != 0 ||
        update_write_file(manifest, &header, sizeof(header)) != 0 ||
        update_write_file(payload, data + sizeof(header), payload_size) != 0;
    free(data);
    if (failed) {
        update_remove_slot(root, "staged.new");
        return OS_UPDATE_IO;
    }
    /* Publish the staged slot last so a crash never exposes a partial one. */
    update_remove_slot(root, "staged");
    char old_staging[UPDATE_PATH_MAX], staged[UPDATE_PATH_MAX];
    if (update_join(old_staging, sizeof(old_staging), root, "staged.new") != 0 ||
        update_join(staged, sizeof(staged), root, "staged") != 0 ||
        rename(old_staging, staged) != 0) {
        update_remove_slot(root, "staged.new");
        return OS_UPDATE_IO;
    }
    if (header_out) *header_out = header;
    return OS_UPDATE_OK;
}

/* Verify the staged slot's own files before promoting it. */
static int update_staged_valid(const char *root,
                               os_system_update_package_v1_t *header_out) {
    char directory[UPDATE_PATH_MAX], manifest[UPDATE_PATH_MAX],
         payload[UPDATE_PATH_MAX];
    if (update_join(directory, sizeof(directory), root, "staged") != 0 ||
        update_join(manifest, sizeof(manifest), directory,
                    OS_SYSTEM_UPDATE_MANIFEST) != 0 ||
        update_join(payload, sizeof(payload), directory,
                    OS_SYSTEM_UPDATE_PAYLOAD) != 0)
        return OS_UPDATE_INVALID;
    uint8_t *manifest_data = NULL, *payload_data = NULL;
    size_t manifest_size = 0, payload_size = 0;
    int result = update_read_file(manifest, sizeof(os_system_update_package_v1_t),
                                  &manifest_data, &manifest_size);
    if (result != 0) return OS_UPDATE_NO_STAGED;
    result = update_read_file(payload, OS_SYSTEM_UPDATE_MAX_PAYLOAD,
                              &payload_data, &payload_size);
    if (result != 0) {
        free(manifest_data);
        return result == -2 ? OS_UPDATE_NO_STAGED : OS_UPDATE_IO;
    }
    os_system_update_package_v1_t header;
    int valid = manifest_size == sizeof(header);
    if (valid) {
        memcpy(&header, manifest_data, sizeof(header));
        uint8_t digest[32];
        valid = os_system_update_header_valid(
                    &header, sizeof(header) + (uint64_t)payload_size) &&
            header.total_size == sizeof(header) + payload_size &&
            driver_compat_sha256_digest(payload_data, payload_size,
                                        digest) == 0 &&
            memcmp(digest, header.payload_sha256, sizeof(digest)) == 0;
    }
    free(manifest_data);
    free(payload_data);
    if (!valid) return OS_UPDATE_INVALID;
    if (header_out) *header_out = header;
    return OS_UPDATE_OK;
}

int os_update_apply(const char *root) {
    if (!root) return OS_UPDATE_INVALID;
    os_system_update_package_v1_t header;
    int result = update_staged_valid(root, &header);
    if (result != OS_UPDATE_OK) return result;
    int had_active = update_slot_exists(root, "active");
    update_remove_slot(root, "previous");
    char active[UPDATE_PATH_MAX], previous[UPDATE_PATH_MAX],
         staged[UPDATE_PATH_MAX];
    if (update_join(active, sizeof(active), root, "active") != 0 ||
        update_join(previous, sizeof(previous), root, "previous") != 0 ||
        update_join(staged, sizeof(staged), root, "staged") != 0)
        return OS_UPDATE_IO;
    if (had_active) {
        if (rename(active, previous) != 0) return OS_UPDATE_IO;
        if (rename(staged, active) != 0) {
            (void)rename(previous, active);
            return OS_UPDATE_IO;
        }
    } else if (rename(staged, active) != 0) {
        return OS_UPDATE_IO;
    }
    return OS_UPDATE_OK;
}

int os_update_rollback(const char *root) {
    if (!root) return OS_UPDATE_INVALID;
    if (!update_slot_exists(root, "previous")) return OS_UPDATE_NO_PREVIOUS;
    char active[UPDATE_PATH_MAX], previous[UPDATE_PATH_MAX],
         failed[UPDATE_PATH_MAX];
    if (update_join(active, sizeof(active), root, "active") != 0 ||
        update_join(previous, sizeof(previous), root, "previous") != 0 ||
        update_join(failed, sizeof(failed), root, "rollback.failed") != 0)
        return OS_UPDATE_IO;
    update_remove_slot(root, "rollback.failed");
    int had_active = update_slot_exists(root, "active");
    if (had_active && rename(active, failed) != 0) return OS_UPDATE_IO;
    if (rename(previous, active) != 0) {
        if (had_active) (void)rename(failed, active);
        return OS_UPDATE_IO;
    }
    update_remove_slot(root, "rollback.failed");
    return OS_UPDATE_OK;
}

int os_update_confirm(const char *root) {
    if (!root) return OS_UPDATE_INVALID;
    update_remove_slot(root, "previous");
    update_remove_slot(root, "rollback.failed");
    update_remove_slot(root, "apply.failed");
    return OS_UPDATE_OK;
}

int os_update_active_manifest(const char *root,
                              os_system_update_package_v1_t *header_out) {
    if (!root || !header_out) return OS_UPDATE_INVALID;
    char directory[UPDATE_PATH_MAX], manifest[UPDATE_PATH_MAX],
         payload[UPDATE_PATH_MAX];
    if (update_join(directory, sizeof(directory), root, "active") != 0 ||
        update_join(manifest, sizeof(manifest), directory,
                    OS_SYSTEM_UPDATE_MANIFEST) != 0 ||
        update_join(payload, sizeof(payload), directory,
                    OS_SYSTEM_UPDATE_PAYLOAD) != 0)
        return OS_UPDATE_INVALID;
    uint8_t *manifest_data = NULL;
    size_t manifest_size = 0;
    int result = update_read_file(manifest, sizeof(os_system_update_package_v1_t),
                                  &manifest_data, &manifest_size);
    if (result == -2) return OS_UPDATE_NOT_FOUND;
    if (result != 0) return OS_UPDATE_IO;
    struct stat info;
    if (manifest_size != sizeof(*header_out) ||
        stat(payload, &info) != 0 || info.st_size < 0 ||
        (uint64_t)info.st_size > OS_SYSTEM_UPDATE_MAX_PAYLOAD) {
        free(manifest_data);
        return OS_UPDATE_INVALID;
    }
    os_system_update_package_v1_t header;
    memcpy(&header, manifest_data, sizeof(header));
    free(manifest_data);
    if (!os_system_update_header_valid(
            &header, sizeof(header) + (uint64_t)info.st_size))
        return OS_UPDATE_INVALID;
    *header_out = header;
    return OS_UPDATE_OK;
}
