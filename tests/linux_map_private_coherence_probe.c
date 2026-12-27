/*
 * Linux guest probe for file-backed MAP_PRIVATE page-cache coherence.
 *
 * Wine's shared-session client maps a wineserver temp file read-only and
 * relies on Linux's read-only MAP_PRIVATE behavior: pages that have not been
 * written by the client continue to observe writes made to the file by
 * another process.  This probe exercises:
 *
 *   1. MAP_PRIVATE PROT_READ mapping sees a later write by another process.
 *   2. Wine's actual PROT_READ|PROT_WRITE mmap followed immediately by
 *      mprotect(PROT_READ) sees a later write by another process.
 *   3. A writable private mapping copies on first write, keeps that page
 *      private across mprotect and later file writes, while untouched pages
 *      continue to observe file updates.
 *   4. A kernel copy_to_user (read(2) into the mapping) performs the same
 *      copy-on-write and does not modify the file.
 *
 * The probe is a static x86-64 Linux ET_EXEC suitable for the linux:smoke
 * boot module.  It creates /tmp if necessary and uses fork/pipes only.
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
#include <sys/wait.h>
#include <unistd.h>

#define PAGE_SIZE 4096U
#define FILE_SIZE (2U * PAGE_SIZE)

static void write_all(int fd, const void *buffer, size_t length) {
    const uint8_t *bytes = buffer;
    while (length) {
        ssize_t done = write(fd, bytes, length);
        if (done <= 0) return;
        bytes += (size_t)done;
        length -= (size_t)done;
    }
}

static void marker(const char *text) {
    write_all(1, text, strlen(text));
}

static void child_fail(const char *test, const char *where, uint64_t expected,
                       uint64_t observed) {
    char line[320];
    int length = snprintf(line, sizeof(line),
                          "map-private-probe: FAIL test=%s at=%s "
                          "expected=0x%llx observed=0x%llx errno=%d\n",
                          test, where, (unsigned long long)expected,
                          (unsigned long long)observed, errno);
    if (length > 0) write_all(1, line, (size_t)length);
    _exit(1);
}

static int read_exact(int fd, void *buffer, size_t length) {
    uint8_t *bytes = buffer;
    while (length) {
        ssize_t received = read(fd, bytes, length);
        if (received < 0 && errno == EINTR) continue;
        if (received <= 0) return -1;
        bytes += (size_t)received;
        length -= (size_t)received;
    }
    return 0;
}

static int write_exact(int fd, const void *buffer, size_t length) {
    const uint8_t *bytes = buffer;
    while (length) {
        ssize_t written = write(fd, bytes, length);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) return -1;
        bytes += (size_t)written;
        length -= (size_t)written;
    }
    return 0;
}

static int signal_byte(int fd, char value) {
    return write_exact(fd, &value, 1);
}

static int wait_byte(int fd) {
    char value = 0;
    return read_exact(fd, &value, 1) == 0 ? value : -1;
}

static int pwrite_all(int fd, const void *buffer, size_t length, off_t offset) {
    const uint8_t *bytes = buffer;
    size_t done = 0;
    while (done < length) {
        ssize_t written = pwrite(fd, bytes + done, length - done,
                                 offset + (off_t)done);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) return -1;
        done += (size_t)written;
    }
    return 0;
}

static int pread_exact(int fd, void *buffer, size_t length, off_t offset) {
    uint8_t *bytes = buffer;
    size_t done = 0;
    while (done < length) {
        ssize_t received = pread(fd, bytes + done, length - done,
                                 offset + (off_t)done);
        if (received < 0 && errno == EINTR) continue;
        if (received <= 0) return -1;
        done += (size_t)received;
    }
    return 0;
}

static int create_file(const char *path, uint8_t value) {
    uint8_t contents[FILE_SIZE];
    memset(contents, value, sizeof(contents));
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    int rc = pwrite_all(fd, contents, sizeof(contents), 0);
    int saved = errno;
    if (close(fd) != 0) rc = -1;
    errno = saved;
    return rc;
}

static uint8_t child_read_value(const char *test, const char *where,
                                volatile uint8_t *address, uint8_t expected) {
    uint8_t observed = *address;
    if (observed != expected)
        child_fail(test, where, expected, observed);
    return observed;
}

static int wait_child(pid_t child) {
    int status = 0;
    while (waitpid(child, &status, 0) < 0) {
        if (errno == EINTR) continue;
        return -1;
    }
    return status;
}

static int report_test(const char *name, int status) {
    char line[192];
    int pass = WIFEXITED(status) && WEXITSTATUS(status) == 0;
    int length = snprintf(line, sizeof(line),
                          "map-private-probe: test=%s %s\n",
                          name, pass ? "PASS" : "FAIL");
    if (length > 0) write_all(1, line, (size_t)length);
    if (!pass && WIFEXITED(status) && WEXITSTATUS(status) != 0) {
        length = snprintf(line, sizeof(line),
                          "map-private-probe: test=%s child_exit=%d\n",
                          name, WEXITSTATUS(status));
        if (length > 0) write_all(1, line, (size_t)length);
    }
    return pass;
}

static int test_read_coherence(const char *directory) {
    static const char name[] = "read-coherence";
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", directory, name);
    if (create_file(path, 0x11) != 0) return 0;
    int ready[2], go[2];
    if (pipe(ready) != 0 || pipe(go) != 0) return 0;
    pid_t child = fork();
    if (child == 0) {
        close(ready[0]); close(go[1]);
        const char *test = name;
        int fd = open(path, O_RDONLY);
        if (fd < 0) child_fail(test, "open", 0, (uint64_t)errno);
        void *mapping = mmap(NULL, FILE_SIZE, PROT_READ, MAP_PRIVATE, fd, 0);
        if (mapping == MAP_FAILED) child_fail(test, "mmap", 0, (uint64_t)errno);
        volatile uint8_t *bytes = mapping;
        child_read_value(test, "initial-page0", &bytes[0], 0x11);
        child_read_value(test, "initial-page1", &bytes[PAGE_SIZE], 0x11);
        if (signal_byte(ready[1], 'R') != 0) _exit(2);
        if (wait_byte(go[0]) != 'W') _exit(2);
        child_read_value(test, "updated-page0", &bytes[0], 0x5a);
        child_read_value(test, "updated-page1", &bytes[PAGE_SIZE], 0x6b);
        munmap(mapping, FILE_SIZE);
        close(fd);
        _exit(0);
    }
    close(ready[1]); close(go[0]);
    if (child < 0) return 0;
    int status = 0;
    if (wait_byte(ready[0]) != 'R') {
        status = wait_child(child);
        close(ready[0]); close(go[1]);
        return 0;
    }
    int fd = open(path, O_RDWR);
    uint8_t values[2] = {0x5a, 0x6b};
    if (fd >= 0 && pwrite_all(fd, &values[0], 1, 0) == 0 &&
        pwrite_all(fd, &values[1], 1, PAGE_SIZE) == 0)
        (void)signal_byte(go[1], 'W');
    else
        status = 1;
    if (fd >= 0) close(fd);
    close(ready[0]); close(go[1]);
    if (!status) status = wait_child(child);
    int pass = report_test(name, status);
    unlink(path);
    return pass;
}

static int test_wine_mprotect_read(const char *directory) {
    static const char name[] = "wine-mprotect-read";
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", directory, name);
    if (create_file(path, 0x21) != 0) return 0;
    int ready[2], go[2];
    if (pipe(ready) != 0 || pipe(go) != 0) return 0;
    pid_t child = fork();
    if (child == 0) {
        close(ready[0]); close(go[1]);
        const char *test = name;
        int fd = open(path, O_RDONLY);
        if (fd < 0) child_fail(test, "open", 0, (uint64_t)errno);
        /* Wine's map_file_into_view passes PROT_READ|PROT_WRITE for a
         * PAGE_READONLY view and immediately calls mprotect(PROT_READ). */
        void *mapping = mmap(NULL, FILE_SIZE, PROT_READ | PROT_WRITE,
                             MAP_PRIVATE, fd, 0);
        if (mapping == MAP_FAILED) child_fail(test, "mmap", 0, (uint64_t)errno);
        if (mprotect(mapping, FILE_SIZE, PROT_READ) != 0)
            child_fail(test, "mprotect-read", 0, (uint64_t)errno);
        volatile uint8_t *bytes = mapping;
        child_read_value(test, "initial-page0", &bytes[0], 0x21);
        if (signal_byte(ready[1], 'R') != 0) _exit(2);
        if (wait_byte(go[0]) != 'W') _exit(2);
        child_read_value(test, "updated-page0", &bytes[0], 0x32);
        child_read_value(test, "updated-page1", &bytes[PAGE_SIZE], 0x43);
        munmap(mapping, FILE_SIZE);
        close(fd);
        _exit(0);
    }
    close(ready[1]); close(go[0]);
    if (child < 0) return 0;
    int status = 0;
    if (wait_byte(ready[0]) != 'R') {
        status = wait_child(child);
        close(ready[0]); close(go[1]);
        return 0;
    }
    int fd = open(path, O_RDWR);
    uint8_t values[2] = {0x32, 0x43};
    if (fd >= 0 && pwrite_all(fd, &values[0], 1, 0) == 0 &&
        pwrite_all(fd, &values[1], 1, PAGE_SIZE) == 0)
        (void)signal_byte(go[1], 'W');
    else
        status = 1;
    if (fd >= 0) close(fd);
    close(ready[0]); close(go[1]);
    if (!status) status = wait_child(child);
    int pass = report_test(name, status);
    unlink(path);
    return pass;
}

static int test_cow_mprotect(const char *directory) {
    static const char name[] = "cow-mprotect";
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", directory, name);
    if (create_file(path, 0x55) != 0) return 0;
    int ready[2], go[2];
    if (pipe(ready) != 0 || pipe(go) != 0) return 0;
    pid_t child = fork();
    if (child == 0) {
        close(ready[0]); close(go[1]);
        const char *test = name;
        int fd = open(path, O_RDWR);
        if (fd < 0) child_fail(test, "open", 0, (uint64_t)errno);
        void *mapping = mmap(NULL, FILE_SIZE, PROT_READ | PROT_WRITE,
                             MAP_PRIVATE, fd, 0);
        if (mapping == MAP_FAILED) child_fail(test, "mmap", 0, (uint64_t)errno);
        volatile uint8_t *bytes = mapping;
        child_read_value(test, "initial-page0", &bytes[0], 0x55);
        bytes[0] = 0x99;
        child_read_value(test, "private-page0", &bytes[0], 0x99);
        if (mprotect(mapping, FILE_SIZE, PROT_READ) != 0)
            child_fail(test, "mprotect-read", 0, (uint64_t)errno);
        if (signal_byte(ready[1], 'R') != 0) _exit(2);
        if (wait_byte(go[0]) != 'W') _exit(2);
        child_read_value(test, "private-page0-after-file-write", &bytes[0], 0x99);
        child_read_value(test, "untouched-page1-after-file-write",
                         &bytes[PAGE_SIZE], 0xbb);
        munmap(mapping, FILE_SIZE);
        close(fd);
        _exit(0);
    }
    close(ready[1]); close(go[0]);
    if (child < 0) return 0;
    int status = 0;
    if (wait_byte(ready[0]) != 'R') {
        status = wait_child(child);
        close(ready[0]); close(go[1]);
        return 0;
    }
    int fd = open(path, O_RDWR);
    uint8_t file_byte = 0;
    if (fd >= 0 && pread_exact(fd, &file_byte, 1, 0) == 0 &&
        file_byte == 0x55) {
        uint8_t values[2] = {0xaa, 0xbb};
        if (pwrite_all(fd, &values[0], 1, 0) == 0 &&
            pwrite_all(fd, &values[1], 1, PAGE_SIZE) == 0)
            (void)signal_byte(go[1], 'W');
        else
            status = 1;
    } else {
        status = 1;
    }
    if (fd >= 0) close(fd);
    close(ready[0]); close(go[1]);
    if (!status) status = wait_child(child);
    int pass = report_test(name, status);
    unlink(path);
    return pass;
}

static int test_mprotect_write_upgrade(const char *directory) {
    static const char name[] = "mprotect-write-upgrade";
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", directory, name);
    if (create_file(path, 0x71) != 0) return 0;
    int ready[2], go[2];
    if (pipe(ready) != 0 || pipe(go) != 0) return 0;
    pid_t child = fork();
    if (child == 0) {
        close(ready[0]); close(go[1]);
        const char *test = name;
        int fd = open(path, O_RDONLY);
        if (fd < 0) child_fail(test, "open", 0, (uint64_t)errno);
        void *mapping = mmap(NULL, FILE_SIZE, PROT_READ, MAP_PRIVATE, fd, 0);
        if (mapping == MAP_FAILED) child_fail(test, "mmap", 0, (uint64_t)errno);
        volatile uint8_t *bytes = mapping;
        child_read_value(test, "initial-page0", &bytes[0], 0x71);
        if (mprotect(mapping, FILE_SIZE, PROT_READ | PROT_WRITE) != 0)
            child_fail(test, "mprotect-write", 0, (uint64_t)errno);
        bytes[0] = 0x92;
        child_read_value(test, "private-page0", &bytes[0], 0x92);
        if (mprotect(mapping, FILE_SIZE, PROT_READ) != 0)
            child_fail(test, "mprotect-read", 0, (uint64_t)errno);
        if (signal_byte(ready[1], 'R') != 0) _exit(2);
        if (wait_byte(go[0]) != 'W') _exit(2);
        child_read_value(test, "private-page0-after-file-write", &bytes[0], 0x92);
        child_read_value(test, "untouched-page1-after-file-write",
                         &bytes[PAGE_SIZE], 0xb2);
        munmap(mapping, FILE_SIZE);
        close(fd);
        _exit(0);
    }
    close(ready[1]); close(go[0]);
    if (child < 0) return 0;
    int status = 0;
    if (wait_byte(ready[0]) != 'R') {
        status = wait_child(child);
        close(ready[0]); close(go[1]);
        return 0;
    }
    int fd = open(path, O_RDWR);
    uint8_t file_byte = 0;
    if (fd >= 0 && pread_exact(fd, &file_byte, 1, 0) == 0 &&
        file_byte == 0x71) {
        uint8_t values[2] = {0xa2, 0xb2};
        if (pwrite_all(fd, &values[0], 1, 0) == 0 &&
            pwrite_all(fd, &values[1], 1, PAGE_SIZE) == 0)
            (void)signal_byte(go[1], 'W');
        else
            status = 1;
    } else {
        status = 1;
    }
    if (fd >= 0) close(fd);
    close(ready[0]); close(go[1]);
    if (!status) status = wait_child(child);
    int pass = report_test(name, status);
    unlink(path);
    return pass;
}

static int test_kernel_write_cow(const char *directory) {
    static const char name[] = "kernel-write-cow";
    char target_path[256], source_path[256];
    snprintf(target_path, sizeof(target_path), "%s/%s-target", directory, name);
    snprintf(source_path, sizeof(source_path), "%s/%s-source", directory, name);
    if (create_file(target_path, 0x61) != 0) return 0;
    int source = open(source_path, O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (source < 0) return 0;
    uint8_t value = 0x77;
    if (pwrite_all(source, &value, 1, 0) != 0) {
        close(source);
        return 0;
    }
    close(source);
    int ready[2];
    if (pipe(ready) != 0) return 0;
    pid_t child = fork();
    if (child == 0) {
        close(ready[0]);
        const char *test = name;
        int target = open(target_path, O_RDWR);
        int input = open(source_path, O_RDONLY);
        if (target < 0 || input < 0)
            child_fail(test, "open", 0, (uint64_t)errno);
        void *mapping = mmap(NULL, FILE_SIZE, PROT_READ | PROT_WRITE,
                             MAP_PRIVATE, target, 0);
        if (mapping == MAP_FAILED) child_fail(test, "mmap", 0, (uint64_t)errno);
        volatile uint8_t *bytes = mapping;
        child_read_value(test, "initial-page0", &bytes[0], 0x61);
        ssize_t read_result = read(input, mapping, 1);
        if (read_result != 1)
            child_fail(test, "kernel-copy-to-user-read", 1,
                       (uint64_t)(int64_t)read_result);
        child_read_value(test, "kernel-write-page0", &bytes[0], 0x77);
        child_read_value(test, "kernel-write-untouched-page1",
                         &bytes[PAGE_SIZE], 0x61);
        if (signal_byte(ready[1], 'R') != 0) _exit(2);
        munmap(mapping, FILE_SIZE);
        close(input);
        close(target);
        _exit(0);
    }
    close(ready[1]);
    if (child < 0) return 0;
    int status = 0;
    if (wait_byte(ready[0]) != 'R') {
        status = wait_child(child);
        close(ready[0]);
        return 0;
    }
    status = wait_child(child);
    close(ready[0]);
    int pass = report_test(name, status);
    int fd = open(target_path, O_RDONLY);
    uint8_t file_byte = 0;
    if (pass && (fd < 0 || pread_exact(fd, &file_byte, 1, 0) != 0 ||
                 file_byte != 0x61)) {
        marker("map-private-probe: test=kernel-write-cow FAIL file_mutated\n");
        pass = 0;
    }
    if (fd >= 0) close(fd);
    unlink(target_path);
    unlink(source_path);
    return pass;
}

int main(int argc, char **argv) {
    char directory[160];
    (void)argc;
    (void)argv;
    marker("map-private-probe: start\n");
    if (mkdir("/tmp", 0700) != 0 && errno != EEXIST) {
        char line[160];
        int length = snprintf(line, sizeof(line),
                              "map-private-probe: mkdir /tmp failed errno=%d\n",
                              errno);
        if (length > 0) write_all(1, line, (size_t)length);
        return 2;
    }
    snprintf(directory, sizeof(directory), "/tmp/map-private-probe-%d",
             (int)getpid());
    if (mkdir(directory, 0700) != 0) {
        char line[160];
        int length = snprintf(line, sizeof(line),
                              "map-private-probe: mkdir workdir failed errno=%d\n",
                              errno);
        if (length > 0) write_all(1, line, (size_t)length);
        return 2;
    }
    int pass = 0;
    pass += test_read_coherence(directory);
    pass += test_wine_mprotect_read(directory);
    pass += test_cow_mprotect(directory);
    pass += test_mprotect_write_upgrade(directory);
    pass += test_kernel_write_cow(directory);
    rmdir(directory);
    char line[128];
    int length = snprintf(line, sizeof(line),
                          "map-private-probe: RESULT %s tests_passed=%d/5\n",
                          pass == 5 ? "PASS" : "FAIL", pass);
    if (length > 0) write_all(1, line, (size_t)length);
    return pass == 5 ? 0 : 1;
}
