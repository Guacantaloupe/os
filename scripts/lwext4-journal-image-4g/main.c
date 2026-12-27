/* SPDX-License-Identifier: MIT */
#define _FILE_OFFSET_BITS 64
#include <ext4.h>
#include <ext4_mkfs.h>
#include <blockdev/file_dev.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <limits.h>
#ifndef _WIN32
#include <sys/types.h>
#endif
#ifdef _WIN32
#include <windows.h>
#include <winioctl.h>
#include <io.h>
#endif

#define IMAGE_BYTES (2ULL * 1024ULL * 1024ULL)
#define IMAGE_BYTES_MAX (4096ULL * 1024ULL * 1024ULL)
#define DEVICE_NAME "journal_demo"
#define MOUNT_PATH "/mp/"

static struct ext4_fs filesystem;

static void fail(const char *operation, int error) {
    fprintf(stderr, "%s failed: %d\n", operation, error);
    exit(EXIT_FAILURE);
}

static void create_image_file(const char *path, uint64_t image_bytes, bool sparse) {
    if (image_bytes < IMAGE_BYTES || image_bytes > IMAGE_BYTES_MAX) {
        fprintf(stderr, "image size must be 2..4096 MiB\n");
        exit(EXIT_FAILURE);
    }
    FILE *file = fopen(path, "wb");
    if (!file) {
        perror(path);
        exit(EXIT_FAILURE);
    }
#ifdef _WIN32
    if (sparse) {
        DWORD returned = 0;
        HANDLE handle = (HANDLE)_get_osfhandle(_fileno(file));
        if (!DeviceIoControl(handle, FSCTL_SET_SPARSE, NULL, 0, NULL, 0,
                             &returned, NULL)) {
            fprintf(stderr, "cannot mark %s sparse: Windows error %lu\n",
                    path, (unsigned long)GetLastError());
            fclose(file);
            exit(EXIT_FAILURE);
        }
    }
#else
    (void)sparse; /* Seeking beyond EOF creates a sparse file on POSIX. */
#endif
#ifdef _WIN32
    if (_fseeki64(file, (long long)(image_bytes - 1U), SEEK_SET) != 0 ||
#else
    if (fseeko(file, (off_t)(image_bytes - 1U), SEEK_SET) != 0 ||
#endif
        fputc(0, file) == EOF) {
        perror(path);
        fclose(file);
        exit(EXIT_FAILURE);
    }
    if (fclose(file) != 0) {
        perror(path);
        exit(EXIT_FAILURE);
    }
}

static void add_exec_child(const char *source_path) {
    FILE *source = fopen(source_path, "rb");
    if (!source) {
        perror(source_path);
        exit(EXIT_FAILURE);
    }
    ext4_file destination;
    int rc = ext4_fopen(&destination, MOUNT_PATH "linux-exec-child", "wb");
    if (rc != EOK) fail("exec child ext4_fopen", rc);

    unsigned char buffer[4096];
    for (;;) {
        size_t count = fread(buffer, 1, sizeof(buffer), source);
        if (count) {
            size_t written = 0;
            rc = ext4_fwrite(&destination, buffer, count, &written);
            if (rc != EOK || written != count)
                fail("exec child ext4_fwrite", rc == EOK ? -1 : rc);
        }
        if (count < sizeof(buffer)) {
            if (ferror(source)) fail("exec child source read", -1);
            break;
        }
    }
    if (fclose(source) != 0) fail("exec child source close", -1);
    rc = ext4_fclose(&destination);
    if (rc != EOK) fail("exec child ext4_fclose", rc);
    rc = ext4_mode_set(MOUNT_PATH "linux-exec-child", 0755);
    if (rc != EOK) fail("exec child ext4_mode_set", rc);
}

static void ensure_target_parents(char *target) {
    const size_t target_length = strlen(target);
    for (size_t index = 0; index < target_length; ++index) {
        if (target[index] != '/') continue;
        target[index] = '\0';
        if (target[0]) {
            char parent_path[4096];
            if (snprintf(parent_path, sizeof(parent_path), "%s%s",
                         MOUNT_PATH, target) >= (int)sizeof(parent_path))
                fail("manifest parent path", -1);
            int rc = ext4_dir_mk(parent_path);
            if (rc != EOK) fail("manifest parent ext4_dir_mk", rc);
            rc = ext4_mode_set(parent_path, 0755);
            if (rc != EOK) fail("manifest parent ext4_mode_set", rc);
        }
        target[index] = '/';
    }
}

static void copy_manifest_file(const char *source_path, const char *target_path,
                               uint32_t mode, uint32_t mtime) {
    FILE *source = fopen(source_path, "rb");
    if (!source) {
        perror(source_path);
        exit(EXIT_FAILURE);
    }
    char ext4_path[4096];
    if (snprintf(ext4_path, sizeof(ext4_path), "%s%s", MOUNT_PATH, target_path) >=
        (int)sizeof(ext4_path))
        fail("manifest target path", -1);
    ext4_file destination;
    int rc = ext4_fopen(&destination, ext4_path, "wb");
    if (rc != EOK) fail("manifest ext4_fopen", rc);
    unsigned char buffer[4096];
    for (;;) {
        size_t count = fread(buffer, 1, sizeof(buffer), source);
        if (count) {
            size_t written = 0;
            rc = ext4_fwrite(&destination, buffer, count, &written);
            if (rc != EOK || written != count)
                fail("manifest ext4_fwrite", rc == EOK ? -1 : rc);
        }
        if (count < sizeof(buffer)) {
            if (ferror(source)) fail("manifest source read", -1);
            break;
        }
    }
    if (fclose(source) != 0) fail("manifest source close", -1);
    rc = ext4_fclose(&destination);
    if (rc != EOK) fail("manifest ext4_fclose", rc);
    rc = ext4_mode_set(ext4_path, mode);
    if (rc != EOK) fail("manifest ext4_mode_set", rc);
    if (mtime) {
        rc = ext4_atime_set(ext4_path, mtime);
        if (rc != EOK) fail("manifest ext4_atime_set", rc);
        rc = ext4_mtime_set(ext4_path, mtime);
        if (rc != EOK) fail("manifest ext4_mtime_set", rc);
        rc = ext4_ctime_set(ext4_path, mtime);
        if (rc != EOK) fail("manifest ext4_ctime_set", rc);
    }
}

static void apply_manifest(const char *manifest_path) {
    FILE *manifest = fopen(manifest_path, "r");
    if (!manifest) {
        perror(manifest_path);
        exit(EXIT_FAILURE);
    }
    char line[8192];
    unsigned long line_number = 0;
    while (fgets(line, sizeof(line), manifest)) {
        ++line_number;
        size_t length = strlen(line);
        while (length && (line[length - 1] == '\n' || line[length - 1] == '\r'))
            line[--length] = '\0';
        if (!length || line[0] == '#') continue;
        char *fields[5] = {NULL, NULL, NULL, NULL, NULL};
        int field_count = 0;
        char *cursor = line;
        while (field_count < 5) {
            fields[field_count++] = cursor;
            char *separator = strchr(cursor, '|');
            if (!separator) break;
            *separator = '\0';
            cursor = separator + 1;
        }
        if (field_count < 3) {
            fprintf(stderr, "manifest line %lu has too few fields\n", line_number);
            exit(EXIT_FAILURE);
        }
        char *mode_end = NULL;
        unsigned long mode_value = strtoul(fields[1], &mode_end, 8);
        if (!mode_end || *mode_end || mode_value > 07777) {
            fprintf(stderr, "manifest line %lu has an invalid mode\n", line_number);
            exit(EXIT_FAILURE);
        }
        if (strcmp(fields[0], "D") == 0) {
            if (field_count != 3) {
                fprintf(stderr, "manifest line %lu has invalid directory fields\n",
                        line_number);
                exit(EXIT_FAILURE);
            }
            char ext4_path[4096];
            if (snprintf(ext4_path, sizeof(ext4_path), "%s%s", MOUNT_PATH,
                         fields[2]) >= (int)sizeof(ext4_path))
                fail("manifest directory path", -1);
            int rc = ext4_dir_mk(ext4_path);
            if (rc != EOK) fail("manifest ext4_dir_mk", rc);
            rc = ext4_mode_set(ext4_path, (uint32_t)mode_value);
            if (rc != EOK) fail("manifest ext4_mode_set", rc);
        } else if (strcmp(fields[0], "F") == 0) {
            if (field_count != 4 && field_count != 5) {
                fprintf(stderr, "manifest line %lu has invalid file fields\n",
                        line_number);
                exit(EXIT_FAILURE);
            }
            uint32_t mtime = 0;
            if (field_count == 5) {
                char *mtime_end = NULL;
                unsigned long long mtime_value =
                    strtoull(fields[4], &mtime_end, 10);
                if (!mtime_end || *mtime_end || mtime_value == 0 ||
                    mtime_value > UINT32_MAX) {
                    fprintf(stderr,
                            "manifest line %lu has an invalid mtime\n",
                            line_number);
                    exit(EXIT_FAILURE);
                }
                mtime = (uint32_t)mtime_value;
            }
            char target_path[4096];
            if (snprintf(target_path, sizeof(target_path), "%s", fields[3]) >=
                (int)sizeof(target_path))
                fail("manifest file target", -1);
            ensure_target_parents(target_path);
            copy_manifest_file(fields[2], target_path, (uint32_t)mode_value,
                               mtime);
        } else if (strcmp(fields[0], "L") == 0) {
            if (field_count != 4) {
                fprintf(stderr, "manifest line %lu has invalid symlink fields\n",
                        line_number);
                exit(EXIT_FAILURE);
            }
            char target_path[4096];
            if (snprintf(target_path, sizeof(target_path), "%s", fields[3]) >=
                (int)sizeof(target_path))
                fail("manifest symlink target", -1);
            ensure_target_parents(target_path);
            char ext4_path[4096];
            if (snprintf(ext4_path, sizeof(ext4_path), "%s%s", MOUNT_PATH,
                         target_path) >= (int)sizeof(ext4_path))
                fail("manifest symlink path", -1);
            int rc = ext4_fsymlink(fields[2], ext4_path);
            if (rc != EOK) fail("manifest ext4_fsymlink", rc);
            rc = ext4_mode_set(ext4_path, (uint32_t)mode_value);
            if (rc != EOK) fail("manifest symlink ext4_mode_set", rc);
        } else {
            fprintf(stderr, "manifest line %lu has an unknown entry type\n",
                    line_number);
            exit(EXIT_FAILURE);
        }
    }
    fclose(manifest);
}

int main(int argc, char **argv) {
    static const char readme[] =
        "This file is served from the ext filesystem through lwext4 and VFS.\r\n";
    const char *exec_child = NULL;
    const char *manifest_path = NULL;
    bool clean_unmount = false;
    bool skip_readme = false;
    bool nofollow_fixture = false;
    bool sparse = false;
    uint32_t block_size = 1024;
    uint64_t image_bytes = IMAGE_BYTES;
    for (int index = 2; index < argc; ++index) {
        if (strcmp(argv[index], "--size-mib") == 0) {
            if (index + 1 >= argc) {
                fprintf(stderr, "--size-mib requires an integer\n");
                return EXIT_FAILURE;
            }
            char *end = NULL;
            unsigned long long size_mib = strtoull(argv[++index], &end, 10);
            if (!end || *end || size_mib < 2U || size_mib > 4096U) {
                fprintf(stderr, "--size-mib must be in 2..4096\n");
                return EXIT_FAILURE;
            }
            image_bytes = (uint64_t)size_mib * 1024ULL * 1024ULL;
        } else if (strcmp(argv[index], "--manifest") == 0) {
            if (index + 1 >= argc) {
                fprintf(stderr, "--manifest requires a path\n");
                return EXIT_FAILURE;
            }
            manifest_path = argv[++index];
        } else if (strcmp(argv[index], "--clean") == 0) {
            clean_unmount = true;
        } else if (strcmp(argv[index], "--skip-readme") == 0) {
            skip_readme = true;
        } else if (strcmp(argv[index], "--nofollow-fixture") == 0) {
            nofollow_fixture = true;
        } else if (strcmp(argv[index], "--sparse") == 0) {
            sparse = true;
        } else if (strcmp(argv[index], "--block-size") == 0) {
            if (index + 1 >= argc) {
                fprintf(stderr, "--block-size requires an integer\n");
                return EXIT_FAILURE;
            }
            char *end = NULL;
            unsigned long value = strtoul(argv[++index], &end, 10);
            if (!end || *end || value < 1024U || value > 65536U ||
                (value & (value - 1U)) != 0) {
                fprintf(stderr, "--block-size must be a power of two in 1024..65536\n");
                return EXIT_FAILURE;
            }
            block_size = (uint32_t)value;
        } else if (!exec_child) {
            exec_child = argv[index];
        } else {
            fprintf(stderr, "unexpected argument: %s\n", argv[index]);
            return EXIT_FAILURE;
        }
    }
    if (argc < 2) {
        fprintf(stderr, "usage: %s <output-image> [exec-child-elf] "
                "[--size-mib N] [--manifest FILE] [--clean] [--skip-readme] "
                "[--block-size N] [--sparse] [--nofollow-fixture]\n",
                argv[0]);
        return EXIT_FAILURE;
    }

    create_image_file(argv[1], image_bytes, sparse);
    file_dev_name_set(argv[1]);
    struct ext4_blockdev *device = file_dev_get();
    if (!device) fail("file_dev_get", -1);

    struct ext4_mkfs_info info = {0};
    info.block_size = block_size;
    info.journal = true;
    info.label = "os-journal-demo";
    int rc = ext4_mkfs(&filesystem, device, &info, F_SET_EXT4);
    if (rc != EOK) fail("ext4_mkfs", rc);
    rc = ext4_device_register(device, DEVICE_NAME);
    if (rc != EOK) fail("ext4_device_register", rc);
    rc = ext4_mount(DEVICE_NAME, MOUNT_PATH, false);
    if (rc != EOK) fail("ext4_mount", rc);
    rc = ext4_recover(MOUNT_PATH);
    if (rc != EOK) fail("initial ext4_recover", rc);
    rc = ext4_journal_start(MOUNT_PATH);
    if (rc != EOK) fail("ext4_journal_start", rc);

    if (!skip_readme) {
        ext4_file file;
        rc = ext4_fopen(&file, MOUNT_PATH "README.TXT", "wb");
        if (rc != EOK) fail("ext4_fopen", rc);
        size_t written = 0;
        rc = ext4_fwrite(&file, readme, sizeof(readme) - 1, &written);
        if (rc != EOK || written != sizeof(readme) - 1)
            fail("ext4_fwrite", rc == EOK ? -1 : rc);
        rc = ext4_fclose(&file);
        if (rc != EOK) fail("ext4_fclose", rc);
    }
    if (exec_child) add_exec_child(exec_child);
    if (manifest_path) apply_manifest(manifest_path);
    if (nofollow_fixture) {
        rc = ext4_fsymlink("README.TXT", MOUNT_PATH "NOFOLLOW-LINK");
        if (rc != EOK) fail("nofollow fixture ext4_fsymlink", rc);
    }
    if (clean_unmount) {
        rc = ext4_journal_stop(MOUNT_PATH);
        if (rc != EOK) fail("ext4_journal_stop", rc);
        rc = ext4_umount(MOUNT_PATH);
        if (rc != EOK) fail("ext4_umount", rc);
        printf("created %s (%llu MiB) with clean ext4 journal unmount\n",
               argv[1], (unsigned long long)(image_bytes / (1024ULL * 1024ULL)));
    } else {
        /* Leave the journal enabled and the mount unclean. The kernel boot path
         * must replay/recover it before mounting this image for normal use. */
        printf("created %s (%llu MiB) with active ext4 journal; clean unmount omitted\n",
               argv[1], (unsigned long long)(image_bytes / (1024ULL * 1024ULL)));
    }
    return EXIT_SUCCESS;
}
