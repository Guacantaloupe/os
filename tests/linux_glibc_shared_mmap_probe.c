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
#include <time.h>
#include <unistd.h>

/* Deterministic Linux ABI probe for POSIX unlink-while-open plus file-backed
 * MAP_SHARED, matching Wine's wine server temp-file sequence:
 *
 *   open(server_dir/"tmpmap-...", O_RDWR|O_CREAT|O_EXCL, 0600)
 *   pwrite(one byte at offset size)          (Wine grow_file)
 *   ftruncate(size)
 *   unlink(name)
 *   mmap(NULL, size, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0)
 *
 * Wine's console-proxy anonymous section is 1,327,104 bytes (324 pages); the
 * shared-user-data (USD) mapping is one 4,096-byte page remapped with
 * MAP_SHARED|MAP_FIXED. Both mappings are made from descriptors whose
 * directory entry was already unlinked. */

#define PAGE_SIZE 4096U
#define BIG_SIZE 1327104U /* 324 * 4096, the Wine console-proxy section */
#define SMALL_SIZE 4096U
/* A free high user address; only the MAP_FIXED remap path is under test. */
#define FIXED_REMAP_ADDRESS ((void *)0x0000004000000000ULL)

static void write_line(const char *text, size_t length) {
    while (length) {
        ssize_t written = write(1, text, length);
        if (written <= 0) break;
        text += (size_t)written;
        length -= (size_t)written;
    }
}

static void marker(const char *text) {
    write_line(text, strlen(text));
    struct timespec pause = { .tv_sec = 0, .tv_nsec = 30000000L };
    (void)nanosleep(&pause, NULL);
}

static void fail_where(const char *where, int error) {
    char line[256];
    int length = snprintf(line, sizeof(line),
                          "glibc shared mmap probe: FAIL at %s errno=%d\n",
                          where, error);
    if (length > 0) write_line(line, (size_t)length);
    _exit(1);
}

static int make_dir(const char *path, mode_t mode) {
    if (mkdir(path, mode) == 0) return 0;
    if (errno != EEXIST) return -1;
    struct stat info;
    if (stat(path, &info) != 0 || !S_ISDIR(info.st_mode)) return -1;
    return 0;
}

static void fill_pattern(uint8_t *buffer, size_t length, uint8_t seed) {
    for (size_t i = 0; i < length; ++i)
        buffer[i] = (uint8_t)(seed + i);
}

static int write_at(int fd, const void *buffer, size_t length, off_t offset) {
    const uint8_t *bytes = buffer;
    size_t done = 0;
    while (done < length) {
        ssize_t written = pwrite(fd, bytes + done, length - done,
                                 offset + (off_t)done);
        if (written <= 0) return -1;
        done += (size_t)written;
    }
    return 0;
}

static int read_at(int fd, void *buffer, size_t length, off_t offset) {
    uint8_t *bytes = buffer;
    size_t done = 0;
    while (done < length) {
        ssize_t received = pread(fd, bytes + done, length - done,
                                 offset + (off_t)done);
        if (received <= 0) return -1;
        done += (size_t)received;
    }
    return 0;
}

static int create_server_dir(char *path, size_t capacity) {
    char base[128];
    pid_t pid = getpid();
    int length = snprintf(base, sizeof(base), "/tmp/shared-mmap-%d", (int)pid);
    if (length <= 0 || (size_t)length >= sizeof(base)) return -1;
    if (make_dir(base, 0700) != 0) return -1;
    length = snprintf(path, capacity, "%s/server-0-e23", base);
    if (length <= 0 || (size_t)length >= capacity) return -1;
    return make_dir(path, 0700);
}

/* One 4 KiB page, unlinked while open, mapped twice: first normally and then
 * with MAP_SHARED|MAP_FIXED to model virtual_map_user_shared_data(). */
static void test_small_shared_page(void) {
    char directory[192];
    if (create_server_dir(directory, sizeof(directory)) != 0)
        fail_where("small mkdir server dir", errno);
    if (chdir(directory) != 0) fail_where("small chdir server dir", errno);

    static const char name[] = "tmpmap-small";
    int fd = open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd < 0) fail_where("small open O_EXCL temp file", errno);
    uint8_t pattern[32];
    fill_pattern(pattern, sizeof(pattern), 0x20);
    if (write_at(fd, pattern, sizeof(pattern), 0) != 0)
        fail_where("small pwrite pattern", errno);
    uint8_t extend = 0x5a;
    if (write_at(fd, &extend, 1, SMALL_SIZE) != 0)
        fail_where("small grow past page", errno);
    if (ftruncate(fd, SMALL_SIZE) != 0)
        fail_where("small ftruncate", errno);
    struct stat info;
    if (fstat(fd, &info) != 0 || info.st_size != (off_t)SMALL_SIZE)
        fail_where("small fstat size", errno);
    /* Persist the directory entry before unlink. FatFs keeps an open file's
     * start cluster and size only in the FIL until f_sync; without this some
     * immediate unlink+mmap sequences pass only because the chain was leaked
     * rather than freed. A POSIX filesystem must keep the data valid either
     * way. */
    if (fsync(fd) != 0) fail_where("small fsync before unlink", errno);
    marker("glibc shared mmap probe: small create/pwrite/ftruncate PASS\n");
    if (unlink(name) != 0) fail_where("small unlink while open", errno);
    if (stat(name, &info) == 0 || errno != ENOENT)
        fail_where("small path gone after unlink", errno);
    marker("glibc shared mmap probe: small unlink-while-open PASS\n");

    void *first = mmap(NULL, SMALL_SIZE, PROT_READ | PROT_WRITE,
                       MAP_SHARED, fd, 0);
    if (first == MAP_FAILED) fail_where("small MAP_SHARED map", errno);
    if (memcmp(first, pattern, sizeof(pattern)) != 0)
        fail_where("small mapped pattern", 0);
    marker("glibc shared mmap probe: small unlinked MAP_SHARED PASS\n");

    void *fixed = mmap(FIXED_REMAP_ADDRESS, SMALL_SIZE, PROT_READ | PROT_WRITE,
                       MAP_SHARED | MAP_FIXED, fd, 0);
    if (fixed != FIXED_REMAP_ADDRESS)
        fail_where("small MAP_SHARED|MAP_FIXED remap", errno);
    if (memcmp(fixed, pattern, sizeof(pattern)) != 0)
        fail_where("small fixed remap pattern", 0);
    ((uint8_t *)fixed)[sizeof(pattern)] = 0x91;
    if (((uint8_t *)first)[sizeof(pattern)] != 0x91)
        fail_where("small fixed remap coherence", 0);
    uint8_t observed = 0;
    if (read_at(fd, &observed, 1, (off_t)sizeof(pattern)) != 0 ||
        observed != 0x91)
        fail_where("small fixed remap pread coherence", errno);
    marker("glibc shared mmap probe: small USD-like remap coherent PASS\n");

    if (munmap(fixed, SMALL_SIZE) != 0) fail_where("small munmap remap", errno);
    if (munmap(first, SMALL_SIZE) != 0) fail_where("small munmap first", errno);
    close(fd);
    if (chdir("/") != 0) fail_where("small chdir root", errno);
}

/* The Wine console-proxy temp file: 324 pages, written, grown, truncated,
 * unlinked, mapped MAP_SHARED, then shared across fork. */
static void test_big_shared_file(void) {
    char directory[192];
    if (create_server_dir(directory, sizeof(directory)) != 0)
        fail_where("big mkdir server dir", errno);
    if (chdir(directory) != 0) fail_where("big chdir server dir", errno);

    static const char name[] = "tmpmap-big";
    int fd = open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd < 0) fail_where("big open O_EXCL temp file", errno);
    uint8_t head[32], middle[32], tail[32];
    fill_pattern(head, sizeof(head), 0x30);
    fill_pattern(middle, sizeof(middle), 0x60);
    fill_pattern(tail, sizeof(tail), 0x90);
    if (write_at(fd, head, sizeof(head), 0) != 0 ||
        write_at(fd, middle, sizeof(middle), PAGE_SIZE) != 0 ||
        write_at(fd, tail, sizeof(tail), (off_t)(BIG_SIZE - sizeof(tail))) != 0)
        fail_where("big pwrite patterns", errno);
    uint8_t extend = 0x7e;
    if (write_at(fd, &extend, 1, (off_t)BIG_SIZE) != 0)
        fail_where("big grow past requested size", errno);
    if (ftruncate(fd, BIG_SIZE) != 0)
        fail_where("big ftruncate", errno);
    struct stat info;
    if (fstat(fd, &info) != 0 || info.st_size != (off_t)BIG_SIZE)
        fail_where("big fstat size", errno);
    if (fsync(fd) != 0) fail_where("big fsync before unlink", errno);
    marker("glibc shared mmap probe: big create/pwrite/ftruncate PASS\n");

    if (unlink(name) != 0) fail_where("big unlink while open", errno);
    if (stat(name, &info) == 0 || errno != ENOENT)
        fail_where("big path gone after unlink", errno);
    if (fstat(fd, &info) != 0 || info.st_size != (off_t)BIG_SIZE)
        fail_where("big fstat after unlink", errno);
    marker("glibc shared mmap probe: big unlink-while-open PASS\n");

    void *mapping = mmap(NULL, BIG_SIZE, PROT_READ | PROT_WRITE,
                         MAP_SHARED, fd, 0);
    if (mapping == MAP_FAILED)
        fail_where("big MAP_SHARED of unlinked 1327104-byte file", errno);
    marker("glibc shared mmap probe: big unlinked MAP_SHARED PASS\n");

    if (memcmp(mapping, head, sizeof(head)) != 0 ||
        memcmp((uint8_t *)mapping + PAGE_SIZE, middle, sizeof(middle)) != 0 ||
        memcmp((uint8_t *)mapping + BIG_SIZE - sizeof(tail), tail,
               sizeof(tail)) != 0 ||
        ((uint8_t *)mapping)[PAGE_SIZE * 5] != 0)
        fail_where("big mapped contents after unlink", 0);
    marker("glibc shared mmap probe: big mapped data survives unlink PASS\n");

    ((uint8_t *)mapping)[PAGE_SIZE * 3] = 0x5a;
    ((uint8_t *)mapping)[BIG_SIZE - 1] = 0x6b;
    uint8_t observed = 0;
    if (read_at(fd, &observed, 1, PAGE_SIZE * 3) != 0 || observed != 0x5a ||
        read_at(fd, &observed, 1, BIG_SIZE - 1) != 0 || observed != 0x6b)
        fail_where("big mapping write visible to pread", errno);
    marker("glibc shared mmap probe: big mapping-to-fd coherence PASS\n");

    pid_t child = fork();
    if (child < 0) fail_where("big fork", errno);
    if (child == 0) {
        void *child_map = mmap(NULL, BIG_SIZE, PROT_READ | PROT_WRITE,
                               MAP_SHARED, fd, 0);
        if (child_map == MAP_FAILED) _exit(10);
        if (((uint8_t *)child_map)[PAGE_SIZE * 3] != 0x5a) _exit(11);
        if (((uint8_t *)child_map)[BIG_SIZE - 1] != 0x6b) _exit(12);
        ((uint8_t *)child_map)[PAGE_SIZE * 4] = 0x77;
        munmap(child_map, BIG_SIZE);
        _exit(0);
    }
    int status = 0;
    if (waitpid(child, &status, 0) != child)
        fail_where("big waitpid", errno);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        fail_where("big fork child shared mapping", status);
    if (read_at(fd, &observed, 1, PAGE_SIZE * 4) != 0 || observed != 0x77)
        fail_where("big fork child write visibility", errno);
    marker("glibc shared mmap probe: big fork shared mapping coherence PASS\n");

    void *fixed = mmap(FIXED_REMAP_ADDRESS, SMALL_SIZE, PROT_READ | PROT_WRITE,
                       MAP_SHARED | MAP_FIXED, fd, 0);
    if (fixed != FIXED_REMAP_ADDRESS)
        fail_where("big MAP_SHARED|MAP_FIXED remap", errno);
    if (memcmp(fixed, head, sizeof(head)) != 0)
        fail_where("big fixed remap contents", 0);
    ((uint8_t *)fixed)[0] = 0x99;
    if (((uint8_t *)mapping)[0] != 0x99)
        fail_where("big fixed remap coherence", 0);
    if (read_at(fd, &observed, 1, 0) != 0 || observed != 0x99)
        fail_where("big fixed remap pread coherence", errno);
    marker("glibc shared mmap probe: big MAP_SHARED|MAP_FIXED remap PASS\n");

    if (munmap(fixed, SMALL_SIZE) != 0) fail_where("big munmap remap", errno);
    if (munmap(mapping, BIG_SIZE) != 0) fail_where("big munmap first", errno);
    close(fd);
    if (stat(name, &info) == 0 || errno != ENOENT)
        fail_where("big unlinked name stays absent", errno);
    marker("glibc shared mmap probe: big munmap/close cleanup PASS\n");
    if (chdir("/") != 0) fail_where("big chdir root", errno);
}

int main(void) {
    marker("glibc shared mmap probe: starting\n");
    (void)make_dir("/tmp", 0700);
    test_small_shared_page();
    test_big_shared_file();
    marker("glibc shared mmap probe: PASS\n");
    return 0;
}
