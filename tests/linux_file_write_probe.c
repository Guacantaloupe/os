/*
 * Deterministic Linux write/pwrite64 probe and 560 KiB copy benchmark.
 * Runs against the ext4 /ext volume so it exercises the lwext4 write path
 * without depending on any W3 data disk or shared prefix files.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define PROBE_CHUNK (64u * 1024u)
#define PROBE_WRITE_MAX 0x7ffff000ULL
#define PROBE_BYTES (560u * 1024u)

static void marker(const char *text) {
    size_t length = strlen(text);
    size_t done = 0;
    while (done < length) {
        ssize_t n = write(1, text + done, length - done);
        if (n <= 0) break;
        done += (size_t)n;
    }
}

static void fail_where(const char *where, int error) {
    char line[256];
    int length = snprintf(line, sizeof(line),
                          "glibc file write probe: FAIL at %s errno=%d\n",
                          where, error);
    if (length > 0) {
        ssize_t ignored = write(1, line, (size_t)length);
        (void)ignored;
    }
    _exit(1);
}

static void fill_pattern(uint8_t *data, size_t length) {
    for (size_t i = 0; i < length; ++i)
        data[i] = (uint8_t)((i * 131u + 29u) & 0xffu);
}

static uint64_t elapsed_ns(const struct timespec *start,
                           const struct timespec *end) {
    return (uint64_t)(end->tv_sec - start->tv_sec) * 1000000000ULL +
           (uint64_t)(end->tv_nsec - start->tv_nsec);
}

static uint64_t write_all(int fd, const uint8_t *data, size_t length,
                          size_t chunk, unsigned *calls) {
    struct timespec start, end;
    size_t total = 0;
    unsigned count = 0;
    if (clock_gettime(CLOCK_MONOTONIC, &start) != 0)
        fail_where("write clock start", errno);
    while (total < length) {
        size_t amount = length - total;
        if (amount > chunk) amount = chunk;
        ssize_t n = write(fd, data + total, amount);
        if (n < 0) fail_where("write", errno);
        if (!n) break;
        total += (size_t)n;
        count++;
    }
    if (clock_gettime(CLOCK_MONOTONIC, &end) != 0)
        fail_where("write clock end", errno);
    if (total != length) fail_where("short write", 0);
    *calls = count;
    return elapsed_ns(&start, &end);
}

static uint64_t pwrite_all(int fd, const uint8_t *data, size_t length,
                           size_t chunk, unsigned *calls) {
    struct timespec start, end;
    size_t total = 0;
    unsigned count = 0;
    if (clock_gettime(CLOCK_MONOTONIC, &start) != 0)
        fail_where("pwrite clock start", errno);
    while (total < length) {
        size_t amount = length - total;
        if (amount > chunk) amount = chunk;
        ssize_t n = pwrite(fd, data + total, amount, (off_t)total);
        if (n < 0) fail_where("pwrite", errno);
        if (!n) break;
        total += (size_t)n;
        count++;
    }
    if (clock_gettime(CLOCK_MONOTONIC, &end) != 0)
        fail_where("pwrite clock end", errno);
    if (total != length) fail_where("short pwrite", 0);
    *calls = count;
    return elapsed_ns(&start, &end);
}

static void verify_fd(int fd, const uint8_t *data, size_t length,
                      const char *where) {
    uint8_t buffer[PROBE_CHUNK];
    size_t total = 0;
    if (lseek(fd, 0, SEEK_SET) != 0) fail_where(where, errno);
    while (total < length) {
        size_t amount = length - total;
        if (amount > sizeof(buffer)) amount = sizeof(buffer);
        ssize_t n = read(fd, buffer, amount);
        if (n < 0) fail_where(where, errno);
        if (!n || memcmp(buffer, data + total, (size_t)n) != 0)
            fail_where(where, 0);
        total += (size_t)n;
    }
}

static void emit_bench(const char *label, const char *path, uint64_t ns,
                       unsigned calls, size_t bytes) {
    char line[256];
    int length = snprintf(line, sizeof(line),
                          "WRITE-BENCH label=%s path=%s elapsed_us=%llu "
                          "calls=%u bytes=%zu\n",
                          label, path, (unsigned long long)(ns / 1000ULL),
                          calls, bytes);
    if (length > 0) {
        ssize_t ignored = write(1, line, (size_t)length);
        (void)ignored;
    }
}

static void expect_cap_failure(int fd, const uint8_t *data, const char *where,
                               int use_pwrite) {
    errno = 0;
    ssize_t result = use_pwrite
        ? pwrite(fd, data, (size_t)PROBE_WRITE_MAX + 1u, 0)
        : write(fd, data, (size_t)PROBE_WRITE_MAX + 1u);
    if (result != -1 || errno != EINVAL)
        fail_where(where, errno);
}

static void single_request_case(const char *base, size_t size,
                                const uint8_t *data, int use_pwrite) {
    char path[320];
    char label[64];
    snprintf(path, sizeof(path), "%s/%s-%zu.bin", base,
             use_pwrite ? "single-pwrite" : "single-write", size);
    snprintf(label, sizeof(label), "%s-%zu",
             use_pwrite ? "single-pwrite" : "single-write", size);
    int flags = use_pwrite ? (O_RDWR | O_CREAT | O_EXCL)
                           : (O_WRONLY | O_CREAT | O_EXCL);
    int fd = open(path, flags, 0600);
    if (fd < 0) fail_where("create single file", errno);
    errno = 0;
    ssize_t result = use_pwrite
        ? pwrite(fd, data, size, 0)
        : write(fd, data, size);
    if (result != (ssize_t)size) {
        int error = errno;
        close(fd);
        fail_where(label, error);
    }
    if (use_pwrite) {
        off_t position = lseek(fd, 0, SEEK_CUR);
        if (position != 0) {
            close(fd);
            fail_where("single pwrite position", errno);
        }
    }
    if (close(fd) != 0) fail_where("close single file", errno);
    fd = open(path, O_RDONLY, 0);
    if (fd < 0) fail_where("reopen single file", errno);
    verify_fd(fd, data, size, label);
    close(fd);
    (void)unlink(path);
}

static void expect_socket_caps(const uint8_t *data) {
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0)
        fail_where("socketpair", errno);
    errno = 0;
    ssize_t result = write(pair[0], data, 65537);
    if (result != -1 || errno != EINVAL)
        fail_where("socket write large cap", errno);
    errno = 0;
    result = pwrite(pair[0], data, 65537, 0);
    if (result != -1 || errno != EINVAL)
        fail_where("socket pwrite large cap", errno);
    result = write(pair[0], data, 4096);
    if (result != 4096)
        fail_where("socket small write", errno);
    errno = 0;
    result = pwrite(pair[0], data, 4096, 0);
    if (result != -1 || errno != ESPIPE)
        fail_where("socket pwrite small", errno);
    close(pair[0]);
    close(pair[1]);
}

static void expect_fault(int fd, const char *where, int use_pwrite) {
    errno = 0;
    ssize_t result = use_pwrite
        ? pwrite(fd, (const void *)(uintptr_t)1, 4096, 0)
        : write(fd, (const void *)(uintptr_t)1, 4096);
    if (result != -1 || errno != EFAULT)
        fail_where(where, errno);
}

int main(void) {
    char base[256], write_path[320], pwrite_path[320], append_path[320];
    char cap_path[320], fault_path[320];
    uint8_t *data = malloc(PROBE_BYTES);
    unsigned calls = 0;
    uint64_t ns;
    marker("glibc file write probe: start\n");
    if (!data) fail_where("allocate pattern", ENOMEM);

    int base_length = snprintf(base, sizeof(base), "/ext/write-probe-%d",
                               (int)getpid());
    if (base_length <= 0 || (size_t)base_length >= sizeof(base))
        fail_where("format base", ENAMETOOLONG);
    if (mkdir(base, 0755) != 0) fail_where("mkdir base", errno);
    snprintf(write_path, sizeof(write_path), "%s/write.bin", base);
    snprintf(pwrite_path, sizeof(pwrite_path), "%s/pwrite.bin", base);
    snprintf(append_path, sizeof(append_path), "%s/append.bin", base);
    snprintf(cap_path, sizeof(cap_path), "%s/cap.bin", base);
    snprintf(fault_path, sizeof(fault_path), "%s/fault.bin", base);
    fill_pattern(data, PROBE_BYTES);

    {
        static const size_t single_sizes[] = {
            128u * 1024u, 256u * 1024u, 557u * 1024u
        };
        for (size_t i = 0; i < sizeof(single_sizes) / sizeof(single_sizes[0]); ++i) {
            single_request_case(base, single_sizes[i], data, 0);
            single_request_case(base, single_sizes[i], data, 1);
        }
    }
    marker("glibc file write probe: single-call 128/256/557 KiB write+pwrite PASS\n");
    expect_socket_caps(data);
    marker("glibc file write probe: socket caps PASS\n");

    int fd = open(write_path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) fail_where("create write file", errno);
    ns = write_all(fd, data, PROBE_BYTES, PROBE_CHUNK, &calls);
    if (close(fd) != 0) fail_where("close write file", errno);
    emit_bench("write560k", write_path, ns, calls, PROBE_BYTES);
    fd = open(write_path, O_RDONLY, 0);
    if (fd < 0) fail_where("reopen write file", errno);
    verify_fd(fd, data, PROBE_BYTES, "write560k contents");
    close(fd);
    (void)unlink(write_path);
    marker("glibc file write probe: 560 KiB write PASS\n");

    fd = open(pwrite_path, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd < 0) fail_where("create pwrite file", errno);
    off_t position = lseek(fd, 0, SEEK_CUR);
    if (position != 0) fail_where("pwrite initial position", errno);
    ns = pwrite_all(fd, data, PROBE_BYTES, PROBE_CHUNK, &calls);
    position = lseek(fd, 0, SEEK_CUR);
    if (position != 0) fail_where("pwrite restored position", errno);
    emit_bench("pwrite560k", pwrite_path, ns, calls, PROBE_BYTES);
    verify_fd(fd, data, PROBE_BYTES, "pwrite560k contents");
    if (close(fd) != 0) fail_where("close pwrite file", errno);
    (void)unlink(pwrite_path);
    marker("glibc file write probe: 560 KiB pwrite PASS\n");

    fd = open(append_path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) fail_where("create append file", errno);
    if (write(fd, "head", 4) != 4) fail_where("append prefix", errno);
    if (close(fd) != 0) fail_where("close append prefix", errno);
    fd = open(append_path, O_WRONLY | O_APPEND, 0);
    if (fd < 0) fail_where("open append file", errno);
    if (write(fd, data, 8192) != 8192) fail_where("append write", errno);
    if (close(fd) != 0) fail_where("close append file", errno);
    {
        uint8_t check[8196];
        fd = open(append_path, O_RDONLY, 0);
        if (fd < 0) fail_where("reopen append file", errno);
        if (read(fd, check, sizeof(check)) != (ssize_t)sizeof(check))
            fail_where("append readback", errno);
        if (memcmp(check, "head", 4) != 0 ||
            memcmp(check + 4, data, 8192) != 0)
            fail_where("append contents", 0);
        close(fd);
    }
    marker("glibc file write probe: O_APPEND write PASS\n");

    fd = open(cap_path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) fail_where("create cap file", errno);
    expect_cap_failure(fd, data, "write cap", 0);
    expect_cap_failure(fd, data, "pwrite cap", 1);
    if (close(fd) != 0) fail_where("close cap file", errno);
    marker("glibc file write probe: write/pwrite cap EINVAL PASS\n");

    fd = open(fault_path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) fail_where("create fault file", errno);
    expect_fault(fd, "write bad buffer", 0);
    expect_fault(fd, "pwrite bad buffer", 1);
    if (close(fd) != 0) fail_where("close fault file", errno);
    marker("glibc file write probe: bad-buffer EFAULT PASS\n");

    (void)unlink(append_path);
    (void)unlink(cap_path);
    (void)unlink(fault_path);
    (void)rmdir(base);
    free(data);
    marker("glibc file write probe: PASS\n");
    return 0;
}
