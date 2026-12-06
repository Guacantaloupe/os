/* SPDX-License-Identifier: MIT */
#include <ext4.h>
#include <ext4_mkfs.h>
#include <blockdev/file_dev.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <limits.h>

#define IMAGE_BYTES (2ULL * 1024ULL * 1024ULL)
#define IMAGE_BYTES_MAX (1024ULL * 1024ULL * 1024ULL)
#define DEVICE_NAME "journal_demo"
#define MOUNT_PATH "/mp/"

static struct ext4_fs filesystem;

static void fail(const char *operation, int error) {
    fprintf(stderr, "%s failed: %d\n", operation, error);
    exit(EXIT_FAILURE);
}

static void create_image_file(const char *path, uint64_t image_bytes) {
    if (image_bytes < IMAGE_BYTES || image_bytes > IMAGE_BYTES_MAX ||
        image_bytes - 1U > LONG_MAX) {
        fprintf(stderr, "image size must be 2..1024 MiB and supported by fseek\n");
        exit(EXIT_FAILURE);
    }
    FILE *file = fopen(path, "wb");
    if (!file) {
        perror(path);
        exit(EXIT_FAILURE);
    }
    if (fseek(file, (long)(image_bytes - 1U), SEEK_SET) != 0 ||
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

int main(int argc, char **argv) {
    static const char readme[] =
        "This file is served from the ext filesystem through lwext4 and VFS.\r\n";
    const char *exec_child = NULL;
    uint64_t image_bytes = IMAGE_BYTES;
    for (int index = 2; index < argc; ++index) {
        if (strcmp(argv[index], "--size-mib") == 0) {
            if (index + 1 >= argc) {
                fprintf(stderr, "--size-mib requires an integer\n");
                return EXIT_FAILURE;
            }
            char *end = NULL;
            unsigned long long size_mib = strtoull(argv[++index], &end, 10);
            if (!end || *end || size_mib < 2U || size_mib > 1024U) {
                fprintf(stderr, "--size-mib must be in 2..1024\n");
                return EXIT_FAILURE;
            }
            image_bytes = (uint64_t)size_mib * 1024ULL * 1024ULL;
        } else if (!exec_child) {
            exec_child = argv[index];
        } else {
            fprintf(stderr, "unexpected argument: %s\n", argv[index]);
            return EXIT_FAILURE;
        }
    }
    if (argc < 2) {
        fprintf(stderr, "usage: %s <output-image> [exec-child-elf] [--size-mib N]\n",
                argv[0]);
        return EXIT_FAILURE;
    }

    create_image_file(argv[1], image_bytes);
    file_dev_name_set(argv[1]);
    struct ext4_blockdev *device = file_dev_get();
    if (!device) fail("file_dev_get", -1);

    struct ext4_mkfs_info info = {0};
    info.block_size = 1024;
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

    ext4_file file;
    rc = ext4_fopen(&file, MOUNT_PATH "README.TXT", "wb");
    if (rc != EOK) fail("ext4_fopen", rc);
    size_t written = 0;
    rc = ext4_fwrite(&file, readme, sizeof(readme) - 1, &written);
    if (rc != EOK || written != sizeof(readme) - 1)
        fail("ext4_fwrite", rc == EOK ? -1 : rc);
    rc = ext4_fclose(&file);
    if (rc != EOK) fail("ext4_fclose", rc);
    if (exec_child) add_exec_child(exec_child);

    /* Leave the journal enabled and the mount unclean. The kernel boot path
     * must replay/recover it before mounting this image for normal use. */
    printf("created %s (%llu MiB) with active ext4 journal; clean unmount omitted\n",
           argv[1], (unsigned long long)(image_bytes / (1024ULL * 1024ULL)));
    return EXIT_SUCCESS;
}
