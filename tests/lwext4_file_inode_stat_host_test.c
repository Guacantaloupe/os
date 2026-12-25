/* Host coverage for lwext4 inode-number metadata refresh and open-path
 * metadata.
 *
 * The kernel's VFS used to resolve the file path before an open, then resolved
 * it twice more inside lwext4_open_file (pre-stat and post-open stat). The
 * read path likewise called lwext4_fstat() before every chunk, which walked
 * the path again. This test builds a deep path, measures path-lookup versus
 * inode-number metadata traffic, and exercises the metadata the new open path
 * relies on: truncate/create semantics, timestamp visibility, and external
 * (concurrent-handle) size changes while another handle remains open.
 */
#include <ext4.h>
#include <ext4_blockdev.h>
#include <ext4_errno.h>
#include <ext4_fs.h>
#include <ext4_inode.h>
#include <ext4_mkfs.h>
#include <ext4_super.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define IMAGE_BYTES (16U * 1024U * 1024U)
#define PATH_DEPTH 24
#define SAMPLE_COUNT 16
#define OPEN_SAMPLE_COUNT 8

static uint8_t image[IMAGE_BYTES];
static unsigned bread_count;
static unsigned mount_lock_count, mount_unlock_count;

static int mem_open(struct ext4_blockdev *bdev) {
    return bdev ? EOK : EIO;
}

static int mem_close(struct ext4_blockdev *bdev) {
    return bdev ? EOK : EIO;
}

static int mem_bread(struct ext4_blockdev *bdev, void *buf, uint64_t block,
                     uint32_t count) {
    if (!bdev || !bdev->bdif || !buf || !count || block > bdev->bdif->ph_bcnt ||
        count > bdev->bdif->ph_bcnt - block) return EIO;
    size_t offset = (size_t)block * bdev->bdif->ph_bsize;
    size_t length = (size_t)count * bdev->bdif->ph_bsize;
    memcpy(buf, image + offset, length);
    bread_count++;
    return EOK;
}

static int mem_bwrite(struct ext4_blockdev *bdev, const void *buf,
                      uint64_t block, uint32_t count) {
    if (!bdev || !bdev->bdif || !buf || !count || block > bdev->bdif->ph_bcnt ||
        count > bdev->bdif->ph_bcnt - block) return EIO;
    size_t offset = (size_t)block * bdev->bdif->ph_bsize;
    size_t length = (size_t)count * bdev->bdif->ph_bsize;
    memcpy(image + offset, buf, length);
    return EOK;
}

static void test_mount_lock(void) { mount_lock_count++; }
static void test_mount_unlock(void) { mount_unlock_count++; }

EXT4_BLOCKDEV_STATIC_INSTANCE(mem_dev, 512U, IMAGE_BYTES / 512U, mem_open,
                              mem_bread, mem_bwrite, mem_close, 0, 0);

static int make_deep_path(char *path, size_t capacity) {
    int written = snprintf(path, capacity, "/mp");
    if (written < 0 || (size_t)written >= capacity) return -1;
    size_t used = (size_t)written;
    for (int i = 0; i < PATH_DEPTH; ++i) {
        written = snprintf(path + used, capacity - used, "/d%02d", i);
        if (written < 0 || (size_t)written >= capacity - used) return -1;
        used += (size_t)written;
        if (ext4_dir_mk(path) != EOK) return -1;
    }
    written = snprintf(path + used, capacity - used, "/file.bin");
    return written > 0 && (size_t)written < capacity - used ? 0 : -1;
}

static bool resize_file(const char *path, const uint8_t *data,
                        size_t data_size, uint64_t target) {
    ext4_file changer;
    if (ext4_fopen2(&changer, path, O_RDWR) != EOK) return false;
    uint64_t current = ext4_fsize(&changer);
    bool ok = true;
    if (target < current) {
        ok = ext4_ftruncate(&changer, target) == EOK;
    } else if (target > current) {
        uint64_t remaining = target - current;
        if (remaining > data_size) {
            ok = false;
        } else {
            size_t offset = 0;
            while (ok && remaining) {
                size_t wrote = 0;
                if (ext4_fseek(&changer, 0, SEEK_END) != EOK ||
                    ext4_fwrite(&changer, data + offset, (size_t)remaining,
                                &wrote) != EOK ||
                    wrote == 0) {
                    ok = false;
                } else {
                    remaining -= wrote;
                    current += wrote;
                    offset += wrote;
                }
            }
        }
    }
    if (ok) ok = ext4_fclose(&changer) == EOK;
    else (void)ext4_fclose(&changer);
    return ok;
}

int main(void) {
    char path[512];
    static struct ext4_fs filesystem;
    struct ext4_mkfs_info info;
    memset(&info, 0, sizeof(info));
    info.block_size = 4096;
    info.journal = false;
    info.label = "inode-stat-host";
    if (ext4_mkfs(&filesystem, &mem_dev, &info, F_SET_EXT4) != EOK) {
        fputs("ext4_mkfs failed\n", stderr);
        return 1;
    }
    if (ext4_device_register(&mem_dev, "inode-stat-dev") != EOK ||
        ext4_mount("inode-stat-dev", "/mp/", false) != EOK) {
        fputs("ext4 mount failed\n", stderr);
        return 1;
    }
    struct ext4_lock locks = {test_mount_lock, test_mount_unlock};
    if (ext4_mount_setup_locks("/mp/", &locks) != EOK) {
        fputs("mount lock setup failed\n", stderr);
        return 1;
    }

    ext4_file missing;
    if (ext4_fopen2(&missing, "/mp/no-such-file.bin", O_RDONLY) != ENOENT) {
        fputs("missing open did not preserve ENOENT\n", stderr);
        return 1;
    }
    puts("PASS open_missing_enoent");

    if (make_deep_path(path, sizeof(path)) != 0) {
        fprintf(stderr, "deep path creation failed: %s\n", path);
        return 1;
    }

    static uint8_t data[64U * 1024U];
    for (size_t i = 0; i < sizeof(data); ++i)
        data[i] = (uint8_t)(i * 29U + 7U);
    ext4_file writer;
    if (ext4_fopen2(&writer, path, O_WRONLY | O_CREAT | O_TRUNC) != EOK) {
        fputs("file create failed\n", stderr);
        return 1;
    }
    size_t written = 0;
    if (ext4_fwrite(&writer, data, sizeof(data), &written) != EOK ||
        written != sizeof(data) || ext4_fclose(&writer) != EOK) {
        fputs("file write failed\n", stderr);
        return 1;
    }

    ext4_file reader;
    if (ext4_fopen2(&reader, path, O_RDONLY) != EOK) {
        fputs("file open failed\n", stderr);
        return 1;
    }
    uint32_t inode_number = 0;
    struct ext4_inode inode;
    mount_lock_count = mount_unlock_count = 0;
    if (ext4_file_inode_fill(&reader, &inode) != EOK ||
        mount_lock_count != 1 || mount_unlock_count != 1) {
        fputs("inode refresh did not take the mount lock exactly once\n",
              stderr);
        return 1;
    }
    puts("PASS inode_refresh_mount_lock calls=1/1");

    bread_count = 0;
    for (int i = 0; i < SAMPLE_COUNT; ++i) {
        if (ext4_raw_inode_fill(path, &inode_number, &inode) != EOK) {
            fputs("path inode fill failed\n", stderr);
            return 1;
        }
    }
    unsigned path_reads = bread_count;
    bread_count = 0;
    for (int i = 0; i < SAMPLE_COUNT; ++i) {
        if (ext4_file_inode_fill(&reader, &inode) != EOK) {
            fputs("file inode fill failed\n", stderr);
            return 1;
        }
    }
    unsigned file_reads = bread_count;
    printf("PASS metadata_refresh path_reads=%u inode_reads=%u samples=%u depth=%u\n",
           path_reads, file_reads, SAMPLE_COUNT, PATH_DEPTH);
    if (!(path_reads > file_reads)) {
        fputs("inode-based metadata refresh did not reduce block-device reads\n",
              stderr);
        return 1;
    }

    /* The old read-only open sequence did a pre-open path stat, the open
     * itself, and a post-open path stat. The new sequence skips the pre-stat
     * and uses inode-number metadata for the post-open refresh. */
    bread_count = 0;
    for (int i = 0; i < OPEN_SAMPLE_COUNT; ++i) {
        struct ext4_inode probe_inode;
        uint32_t probe_inode_number = 0;
        ext4_file probe;
        if (ext4_raw_inode_fill(path, &probe_inode_number, &probe_inode) != EOK ||
            ext4_fopen2(&probe, path, O_RDONLY) != EOK ||
            ext4_raw_inode_fill(path, &probe_inode_number, &probe_inode) != EOK ||
            ext4_fclose(&probe) != EOK) {
            fputs("old open metadata sequence failed\n", stderr);
            return 1;
        }
    }
    unsigned old_open_reads = bread_count;
    bread_count = 0;
    for (int i = 0; i < OPEN_SAMPLE_COUNT; ++i) {
        struct ext4_inode probe_inode;
        ext4_file probe;
        if (ext4_fopen2(&probe, path, O_RDONLY) != EOK ||
            ext4_file_inode_fill(&probe, &probe_inode) != EOK ||
            ext4_fclose(&probe) != EOK) {
            fputs("new open metadata sequence failed\n", stderr);
            return 1;
        }
    }
    unsigned new_open_reads = bread_count;
    printf("PASS open_path_reads old_sequence_reads=%u new_sequence_reads=%u "
           "samples=%u\n",
           old_open_reads, new_open_reads, OPEN_SAMPLE_COUNT);
    if (!(old_open_reads > new_open_reads)) {
        fputs("open-path metadata sequence did not reduce block-device reads\n",
              stderr);
        return 1;
    }

    struct ext4_sblock *superblock = 0;
    if (ext4_get_sblock("/mp/", &superblock) != EOK || !superblock ||
        ext4_inode_get_size(superblock, &inode) != sizeof(data) ||
        ext4_fsize(&reader) != sizeof(data)) {
        fputs("initial inode size mismatch\n", stderr);
        return 1;
    }

    ext4_file truncator;
    if (ext4_fopen2(&truncator, path, O_RDWR) != EOK) {
        fputs("truncate handle open failed\n", stderr);
        return 1;
    }
    if (ext4_ftruncate(&truncator, 8192U) != EOK ||
        ext4_fclose(&truncator) != EOK) {
        fputs("external truncate failed\n", stderr);
        return 1;
    }
    if (ext4_file_inode_fill(&reader, &inode) != EOK ||
        ext4_inode_get_size(superblock, &inode) != 8192U ||
        ext4_fsize(&reader) != 8192U) {
        fputs("cached inode did not observe external truncate\n", stderr);
        return 1;
    }

    if (ext4_fopen2(&writer, path, O_RDWR) != EOK ||
        ext4_fseek(&writer, 0, SEEK_END) != EOK) {
        fputs("extend handle setup failed\n", stderr);
        return 1;
    }
    size_t extended = 0;
    const uint8_t marker = 0x5a;
    if (ext4_fwrite(&writer, &marker, 1, &extended) != EOK ||
        extended != 1 || ext4_fclose(&writer) != EOK) {
        fputs("external extension failed\n", stderr);
        return 1;
    }
    if (ext4_file_inode_fill(&reader, &inode) != EOK ||
        ext4_inode_get_size(superblock, &inode) != 8193U ||
        ext4_fsize(&reader) != 8193U) {
        fputs("cached inode did not observe external extension\n", stderr);
        return 1;
    }

    if (ext4_fopen2(&writer, path, O_RDWR | O_CREAT) != EOK ||
        ext4_fsize(&writer) != 8193U || ext4_fclose(&writer) != EOK) {
        fputs("O_CREAT on existing file changed its size\n", stderr);
        return 1;
    }
    if (ext4_fopen2(&truncator, path, O_RDWR | O_TRUNC) != EOK ||
        ext4_fsize(&truncator) != 0) {
        fputs("O_TRUNC open did not expose a zero-length file\n", stderr);
        return 1;
    }
    if (ext4_file_inode_fill(&reader, &inode) != EOK ||
        ext4_inode_get_size(superblock, &inode) != 0 ||
        ext4_fsize(&reader) != 0) {
        fputs("open truncate was not visible through inode refresh\n", stderr);
        return 1;
    }
    (void)ext4_fclose(&truncator);
    puts("PASS open_create_truncate_metadata");

    if (ext4_fopen2(&writer, path, O_WRONLY | O_CREAT | O_TRUNC) != EOK) {
        fputs("recreate after truncate failed\n", stderr);
        return 1;
    }
    written = 0;
    if (ext4_fwrite(&writer, data, sizeof(data), &written) != EOK ||
        written != sizeof(data) || ext4_fclose(&writer) != EOK) {
        fputs("rewrite after truncate failed\n", stderr);
        return 1;
    }

    const uint32_t atime = 0x11111111U, mtime = 0x22222222U;
    const uint32_t ctime = 0x33333333U, crtime = 0x44444444U;
    if (ext4_atime_set(path, atime) != EOK ||
        ext4_mtime_set(path, mtime) != EOK ||
        ext4_ctime_set(path, ctime) != EOK ||
        ext4_crtime_set(path, crtime) != EOK ||
        ext4_file_inode_fill(&reader, &inode) != EOK ||
        ext4_inode_get_access_time(&inode) != atime ||
        ext4_inode_get_modif_time(&inode) != mtime ||
        ext4_inode_get_change_inode_time(&inode) != ctime ||
        ext4_inode_get_crtime(&inode) != crtime) {
        fputs("timestamp metadata was not preserved through open refresh\n",
              stderr);
        return 1;
    }
    puts("PASS timestamp_visibility");

    static const uint32_t sizes[] = {
        8192U, 32769U, 4096U, 65536U, 1U, 49152U,
    };
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        if (!resize_file(path, data, sizeof(data), sizes[i])) {
            fprintf(stderr, "external resize %lu failed\n",
                    (unsigned long)sizes[i]);
            return 1;
        }
        if (ext4_file_inode_fill(&reader, &inode) != EOK ||
            ext4_inode_get_size(superblock, &inode) != sizes[i] ||
            ext4_fsize(&reader) != sizes[i]) {
            fprintf(stderr, "open handle missed resize to %lu\n",
                    (unsigned long)sizes[i]);
            return 1;
        }
        ext4_file fresh;
        if (ext4_fopen2(&fresh, path, O_RDONLY) != EOK ||
            ext4_fsize(&fresh) != sizes[i] ||
            ext4_file_inode_fill(&fresh, &inode) != EOK ||
            ext4_inode_get_size(superblock, &inode) != sizes[i]) {
            fprintf(stderr, "fresh open missed resize to %lu\n",
                    (unsigned long)sizes[i]);
            return 1;
        }
        (void)ext4_fclose(&fresh);
    }
    puts("PASS concurrent_size_changes handles=open-reader+new-reader");

    ext4_fclose(&reader);
    if (ext4_umount("/mp/") != EOK) {
        fputs("ext4 unmount failed\n", stderr);
        return 1;
    }
    puts("PASS lwext4 inode metadata refresh, open-path, truncate/timestamp/concurrent visibility");
    return 0;
}
