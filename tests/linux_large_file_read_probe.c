/*
 * Deterministic Linux regular-file large read/pread probe.
 *
 * The same static ELF can be run on a Linux host (with a writable argv[1]
 * directory, or /tmp) and as the OS linux:smoke module (default /tmp). It
 * creates a known pattern file, exercises 64KiB+1 and 1MiB read/pread, EOF
 * short reads, and invalid guest destinations.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define REQUEST_SIZE (1024u * 1024u)
#define FILE_SIZE (REQUEST_SIZE + 4096u)
#define BOUNDARY_SIZE (64u * 1024u + 1u)
#define WRITE_CHUNK (64u * 1024u)

static unsigned char read_buffer[REQUEST_SIZE];
static unsigned char write_buffer[WRITE_CHUNK];

static unsigned char pattern_byte(size_t offset) {
    return (unsigned char)((offset * 131u + 17u) & 0xffu);
}

static void write_all(int fd, const char *text) {
    size_t length = strlen(text);
    size_t done = 0;
    while (done < length) {
        ssize_t n = write(fd, text + done, length - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        done += (size_t)n;
    }
}

static void marker(const char *text) {
    write_all(1, text);
}

static void fail_where(const char *where, int error) {
    char line[256];
    int length = snprintf(line, sizeof(line),
                          "glibc large file read probe: FAIL at %s errno=%d\n",
                          where, error);
    if (length > 0) write_all(1, line);
    _exit(1);
}

static int fill_file(const char *path) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    size_t offset = 0;
    while (offset < FILE_SIZE) {
        size_t amount = FILE_SIZE - offset;
        if (amount > sizeof(write_buffer)) amount = sizeof(write_buffer);
        for (size_t i = 0; i < amount; ++i)
            write_buffer[i] = pattern_byte(offset + i);
        size_t done = 0;
        while (done < amount) {
            ssize_t n = write(fd, write_buffer + done, amount - done);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) {
                close(fd);
                return -1;
            }
            done += (size_t)n;
        }
        offset += amount;
    }
    if (close(fd) != 0) return -1;
    return 0;
}

static int verify(size_t start, size_t length) {
    for (size_t i = 0; i < length; ++i) {
        if (read_buffer[i] != pattern_byte(start + i)) return 0;
    }
    return 1;
}

static int test_large_reads(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) fail_where("open probe file", errno);

    if (lseek(fd, 0, SEEK_SET) != 0) fail_where("lseek start", errno);
    errno = 0;
    ssize_t n = read(fd, read_buffer, BOUNDARY_SIZE);
    if (n != (ssize_t)BOUNDARY_SIZE) {
        int error = errno;
        close(fd);
        fail_where("64 KiB + 1 read", error);
    }
    if (!verify(0, BOUNDARY_SIZE)) {
        close(fd);
        fail_where("64 KiB + 1 read data", 0);
    }
    marker("glibc large file read probe: 64 KiB + 1 read PASS\n");

    if (lseek(fd, 0, SEEK_SET) != 0) fail_where("lseek start", errno);
    errno = 0;
    n = read(fd, read_buffer, REQUEST_SIZE);
    if (n != (ssize_t)REQUEST_SIZE) {
        int error = errno;
        close(fd);
        fail_where("1 MiB read", error);
    }
    if (!verify(0, REQUEST_SIZE)) {
        close(fd);
        fail_where("1 MiB read data", 0);
    }
    if (lseek(fd, 0, SEEK_CUR) != (off_t)REQUEST_SIZE) {
        int error = errno;
        close(fd);
        fail_where("1 MiB read file offset", error);
    }
    marker("glibc large file read probe: 1 MiB read PASS\n");

    off_t before = lseek(fd, 0, SEEK_CUR);
    errno = 0;
    n = pread(fd, read_buffer, REQUEST_SIZE, 4096);
    if (n != (ssize_t)REQUEST_SIZE) {
        int error = errno;
        close(fd);
        fail_where("1 MiB pread", error);
    }
    if (!verify(4096, REQUEST_SIZE)) {
        close(fd);
        fail_where("1 MiB pread data", 0);
    }
    if (lseek(fd, 0, SEEK_CUR) != before) {
        close(fd);
        fail_where("pread file offset changed", 0);
    }
    marker("glibc large file read probe: 1 MiB pread PASS\n");

    if (lseek(fd, (off_t)(FILE_SIZE - 100), SEEK_SET) < 0)
        fail_where("lseek EOF window", errno);
    errno = 0;
    n = read(fd, read_buffer, REQUEST_SIZE);
    if (n != 100) {
        int error = errno;
        close(fd);
        fail_where("EOF short read", error);
    }
    if (!verify(FILE_SIZE - 100, 100)) {
        close(fd);
        fail_where("EOF short read data", 0);
    }
    errno = 0;
    n = read(fd, read_buffer, REQUEST_SIZE);
    if (n != 0) {
        int error = errno;
        close(fd);
        fail_where("EOF zero read", error);
    }
    marker("glibc large file read probe: EOF short and zero read PASS\n");

    errno = 0;
    n = pread(fd, read_buffer, REQUEST_SIZE, (off_t)(FILE_SIZE - 100));
    if (n != 100) {
        int error = errno;
        close(fd);
        fail_where("EOF short pread", error);
    }
    if (!verify(FILE_SIZE - 100, 100)) {
        close(fd);
        fail_where("EOF short pread data", 0);
    }
    marker("glibc large file read probe: EOF short pread PASS\n");

    void *bad = mmap(NULL, 4096, PROT_NONE,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (bad == MAP_FAILED) {
        close(fd);
        fail_where("mmap PROT_NONE guard", errno);
    }
    if (lseek(fd, 0, SEEK_SET) != 0) fail_where("lseek before EFAULT", errno);
    errno = 0;
    n = read(fd, bad, REQUEST_SIZE);
    if (n != -1 || errno != EFAULT) {
        int error = errno;
        (void)munmap(bad, 4096);
        close(fd);
        fail_where("invalid-buffer read", error);
    }
    errno = 0;
    n = pread(fd, bad, REQUEST_SIZE, 0);
    if (n != -1 || errno != EFAULT) {
        int error = errno;
        (void)munmap(bad, 4096);
        close(fd);
        fail_where("invalid-buffer pread", error);
    }
    (void)munmap(bad, 4096);

    errno = 0;
    n = read(fd, (void *)(uintptr_t)(UINT64_MAX - 15), 32);
    if (n != -1 || errno != EFAULT) {
        int error = errno;
        close(fd);
        fail_where("wrapped-buffer read", error);
    }
    marker("glibc large file read probe: guest-buffer EFAULT PASS\n");

    close(fd);
    return 0;
}

int main(int argc, char **argv) {
    const char *directory = argc > 1 ? argv[1] : "/tmp";
    char path[512];

    marker("glibc large file read probe: start\n");
    if (mkdir(directory, 0700) != 0 && errno != EEXIST)
        fail_where("mkdir base directory", errno);
    int length = snprintf(path, sizeof(path), "%s/large-file-read-probe-%d.bin",
                          directory, (int)getpid());
    if (length <= 0 || (size_t)length >= sizeof(path))
        fail_where("probe path", 0);
    if (fill_file(path) != 0) fail_where("create probe file", errno);
    (void)test_large_reads(path);
    (void)unlink(path);
    marker("glibc large file read probe: PASS\n");
    return 0;
}
