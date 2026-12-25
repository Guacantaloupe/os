/*
 * Deterministic Linux open/openat semantics probe for the syscall open
 * fast-path policy. Uses /ext (ext4) so symlinks and directories are
 * available, and checks the read-only, missing, directory, symlink, O_EXCL,
 * O_DIRECTORY, openat-dirfd, /dev and /proc cases.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

struct linux_dirent64 {
    uint64_t d_ino;
    int64_t d_off;
    unsigned short d_reclen;
    unsigned char d_type;
    char d_name[];
};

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
                          "glibc open fastpath probe: FAIL at %s errno=%d\n",
                          where, error);
    if (length > 0) {
        ssize_t ignored = write(1, line, (size_t)length);
        (void)ignored;
    }
    _exit(1);
}

static int raw_openat(int dirfd, const char *path, int flags, mode_t mode) {
    return (int)syscall(SYS_openat, dirfd, path, flags, mode);
}

static int raw_open(const char *path, int flags, mode_t mode) {
    return raw_openat(AT_FDCWD, path, flags, mode);
}

static int directory_has_entry(int fd, const char *name) {
    char buffer[4096];
    long n = syscall(SYS_getdents64, fd, buffer, sizeof(buffer));
    if (n < 0) return -1;
    long offset = 0;
    while (offset < n) {
        struct linux_dirent64 *entry =
            (struct linux_dirent64 *)(void *)(buffer + offset);
        if (!entry->d_reclen) return -1;
        if (strcmp(entry->d_name, name) == 0) return 1;
        offset += entry->d_reclen;
    }
    return 0;
}

static void expect_contents(int fd, const char *expected, const char *where) {
    char buffer[64];
    ssize_t n = read(fd, buffer, sizeof(buffer));
    if (n != (ssize_t)strlen(expected) ||
        memcmp(buffer, expected, (size_t)n) != 0) {
        int error = errno;
        close(fd);
        fail_where(where, error);
    }
}

static void write_file(const char *path, const char *contents) {
    int fd = raw_open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) fail_where("create file", errno);
    size_t length = strlen(contents);
    if (write(fd, contents, length) != (ssize_t)length) {
        int error = errno;
        close(fd);
        fail_where("write file", error);
    }
    if (close(fd) != 0) fail_where("close file", errno);
}

static void expect_open_failure(const char *where, const char *path, int flags,
                                mode_t mode, int expected_errno) {
    errno = 0;
    int fd = raw_open(path, flags, mode);
    if (fd >= 0) {
        close(fd);
        fail_where(where, 0);
    }
    if (errno != expected_errno) fail_where(where, errno);
}

int main(void) {
    char base[256], file_path[320], child_path[320], subdir_path[320];
    char link_path[320], linkdir_path[320], missing_path[320];
    char missing_child_path[400];
    marker("glibc open fastpath probe: start\n");

    int base_length = snprintf(base, sizeof(base), "/ext/open-fastpath-probe-%d",
                               (int)getpid());
    if (base_length <= 0 || (size_t)base_length >= sizeof(base))
        fail_where("format base", 0);
    snprintf(file_path, sizeof(file_path), "%s/file", base);
    snprintf(child_path, sizeof(child_path), "%s/subdir/child", base);
    snprintf(subdir_path, sizeof(subdir_path), "%s/subdir", base);
    snprintf(link_path, sizeof(link_path), "%s/link", base);
    snprintf(linkdir_path, sizeof(linkdir_path), "%s/linkdir", base);
    snprintf(missing_path, sizeof(missing_path), "%s/missing", base);
    snprintf(missing_child_path, sizeof(missing_child_path),
             "%s/missing/child", base);

    if (mkdir(base, 0755) != 0) fail_where("mkdir base", errno);
    if (mkdir(subdir_path, 0755) != 0) fail_where("mkdir subdir", errno);
    write_file(file_path, "hello");
    write_file(child_path, "child");

    int fd = raw_open(file_path, O_RDONLY, 0);
    if (fd < 0) fail_where("read-only file open", errno);
    expect_contents(fd, "hello", "read-only file contents");
    close(fd);
    marker("glibc open fastpath probe: regular O_RDONLY open PASS\n");

    int fast_flags = O_RDONLY | O_CLOEXEC | O_NONBLOCK;
#ifdef O_LARGEFILE
    fast_flags |= O_LARGEFILE;
#endif
    fd = raw_open(file_path, fast_flags, 0);
    if (fd < 0) fail_where("read-only flags subset open", errno);
    expect_contents(fd, "hello", "read-only flags subset contents");
    close(fd);
    marker("glibc open fastpath probe: O_RDONLY flags subset PASS\n");

    fd = raw_open(subdir_path, O_RDONLY, 0);
    if (fd < 0) fail_where("directory read-only open", errno);
    if (directory_has_entry(fd, "child") != 1) {
        close(fd);
        fail_where("directory read-only getdents", errno);
    }
    close(fd);
    if (symlink("subdir", linkdir_path) != 0)
        fail_where("symlink directory", errno);
    fd = raw_open(linkdir_path, O_RDONLY, 0);
    if (fd < 0) fail_where("directory symlink read-only open", errno);
    if (directory_has_entry(fd, "child") != 1) {
        close(fd);
        fail_where("directory symlink getdents", errno);
    }
    close(fd);
    marker("glibc open fastpath probe: directory O_RDONLY open PASS\n");

    expect_open_failure("O_DIRECTORY on file", file_path,
                        O_RDONLY | O_DIRECTORY, 0, ENOTDIR);
    fd = raw_open(subdir_path, O_RDONLY | O_DIRECTORY, 0);
    if (fd < 0) fail_where("O_DIRECTORY directory", errno);
    if (directory_has_entry(fd, "child") != 1) {
        close(fd);
        fail_where("O_DIRECTORY getdents", errno);
    }
    close(fd);
    expect_open_failure("write directory", subdir_path, O_WRONLY, 0, EISDIR);
    marker("glibc open fastpath probe: directory errors PASS\n");

    expect_open_failure("missing file", missing_path, O_RDONLY, 0, ENOENT);
    expect_open_failure("missing prefix", missing_child_path, O_RDONLY, 0,
                        ENOENT);
    marker("glibc open fastpath probe: missing ENOENT controls PASS\n");

    if (symlink("file", link_path) != 0) fail_where("symlink file", errno);
    fd = raw_open(link_path, O_RDONLY, 0);
    if (fd < 0) fail_where("follow symlink open", errno);
    expect_contents(fd, "hello", "follow symlink contents");
    close(fd);
    expect_open_failure("O_NOFOLLOW symlink", link_path,
                        O_RDONLY | O_NOFOLLOW, 0, ELOOP);
    fd = raw_open(file_path, O_RDONLY | O_NOFOLLOW, 0);
    if (fd < 0) fail_where("O_NOFOLLOW regular file", errno);
    close(fd);
    marker("glibc open fastpath probe: symlink follow/NOFOLLOW PASS\n");

    expect_open_failure("O_CREAT|O_EXCL existing", file_path,
                        O_RDONLY | O_CREAT | O_EXCL, 0600, EEXIST);
    fd = raw_open(file_path, O_RDONLY | O_CREAT, 0600);
    if (fd < 0) fail_where("O_RDONLY|O_CREAT existing", errno);
    close(fd);
    marker("glibc open fastpath probe: O_CREAT/O_EXCL PASS\n");

    fd = raw_open("/dev/null", O_RDONLY, 0);
    if (fd < 0) fail_where("open /dev/null", errno);
    {
        char byte;
        ssize_t n = read(fd, &byte, 1);
        if (n != 0) {
            close(fd);
            fail_where("/dev/null read", errno);
        }
    }
    close(fd);
    fd = raw_open("/proc/self/maps", O_RDONLY, 0);
    if (fd < 0) fail_where("open /proc/self/maps", errno);
    {
        char buffer[512];
        ssize_t n = read(fd, buffer, sizeof(buffer));
        if (n <= 0) {
            close(fd);
            fail_where("/proc/self/maps read", errno);
        }
    }
    close(fd);
    expect_open_failure("/proc missing", "/proc/self/does-not-exist", O_RDONLY,
                        0, ENOENT);
    expect_open_failure("/dev missing", "/dev/does-not-exist", O_RDONLY, 0,
                        ENOENT);
    expect_open_failure("/proc maps write", "/proc/self/maps", O_WRONLY, 0,
                        EACCES);
    marker("glibc open fastpath probe: /dev and /proc specials PASS\n");

    int dirfd = raw_open(subdir_path, O_RDONLY | O_DIRECTORY, 0);
    if (dirfd < 0) fail_where("openat directory fd", errno);
    fd = raw_openat(dirfd, "child", O_RDONLY, 0);
    if (fd < 0) fail_where("openat dirfd child", errno);
    expect_contents(fd, "child", "openat dirfd contents");
    close(fd);
    close(dirfd);
    marker("glibc open fastpath probe: openat dirfd PASS\n");

    (void)unlink(link_path);
    (void)unlink(linkdir_path);
    (void)unlink(file_path);
    (void)unlink(child_path);
    (void)rmdir(subdir_path);
    (void)rmdir(base);
    marker("glibc open fastpath probe: PASS\n");
    return 0;
}
