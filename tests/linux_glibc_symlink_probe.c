#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

/* Dynamic glibc probe for Linux symlink/symlinkat and readlink/readlinkat
 * pathname semantics on the ext4 /ext volume (Wine's dosdevices/c: and z:
 * links use ../drive_c and / targets). */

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
                          "glibc symlink probe: FAIL at %s errno=%d\n",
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

static void check_link_target(const char *label, const char *path,
                              const char *expected) {
    char buffer[256];
    ssize_t length = readlink(path, buffer, sizeof(buffer));
    if (length < 0) fail_where(label, errno);
    if ((size_t)length != strlen(expected) ||
        memcmp(buffer, expected, (size_t)length) != 0)
        fail_where(label, 0);
}

int main(void) {
    marker("glibc symlink probe: starting\n");
    char base[128];
    int base_length = snprintf(base, sizeof(base), "/ext/symlink-probe-%d",
                               (int)getpid());
    if (base_length <= 0 || (size_t)base_length >= sizeof(base))
        fail_where("format base", ENAMETOOLONG);
    if (make_dir(base, 0755) != 0) fail_where("mkdir base", errno);
    if (chdir(base) != 0) fail_where("chdir base", errno);
    if (mkdir("drive_c", 0755) != 0) fail_where("mkdir drive_c", errno);
    if (mkdir("dosdevices", 0755) != 0)
        fail_where("mkdir dosdevices", errno);

    if (symlink("../drive_c", "dosdevices/c:") != 0)
        fail_where("symlink dosdevices/c:", errno);
    if (symlink("/", "dosdevices/z:") != 0)
        fail_where("symlink dosdevices/z:", errno);
    marker("glibc symlink probe: symlink dosdevices c:/z: PASS\n");

    struct stat link_info;
    struct stat target_info;
    if (lstat("dosdevices/c:", &link_info) != 0)
        fail_where("lstat dosdevices/c:", errno);
    if (!S_ISLNK(link_info.st_mode))
        fail_where("lstat dosdevices/c: not a symlink", 0);
    struct stat direct_dir_info;
    if (stat("drive_c", &direct_dir_info) != 0)
        fail_where("stat drive_c", errno);
    if (stat("dosdevices/c:", &target_info) != 0)
        fail_where("stat dosdevices/c:", errno);
    if (!S_ISDIR(target_info.st_mode)) {
        char line[256];
        int length = snprintf(
            line, sizeof(line),
            "glibc symlink probe: debug c: mode=%06o link=%06o drive_c=%06o\n",
            (unsigned int)(target_info.st_mode & 0177777U),
            (unsigned int)(link_info.st_mode & 0177777U),
            (unsigned int)(direct_dir_info.st_mode & 0177777U));
        if (length > 0) write_line(line, (size_t)length);
        fail_where("stat dosdevices/c: not a directory", 0);
    }
    if (link_info.st_ino == target_info.st_ino)
        fail_where("lstat/stat symlink identity", 0);
    marker("glibc symlink probe: lstat S_IFLNK and stat follows PASS\n");

    /* Repeat follow and directory open immediately after the first follow,
     * before readlink calls, to isolate follow-state behavior. */
    int early_dir = open("dosdevices/c:", O_RDONLY | O_DIRECTORY);
    if (early_dir < 0) fail_where("open dir symlink early", errno);
    close(early_dir);
    marker("glibc symlink probe: early open dir symlink PASS\n");
    struct stat repeat_info;
    if (stat("dosdevices/c:", &repeat_info) != 0 ||
        !S_ISDIR(repeat_info.st_mode))
        fail_where("repeat stat follow", errno);
    marker("glibc symlink probe: repeat stat follows PASS\n");

    check_link_target("readlink c:", "dosdevices/c:", "../drive_c");
    check_link_target("readlink z:", "dosdevices/z:", "/");
    int dosdevices_fd = open("dosdevices", O_RDONLY | O_DIRECTORY);
    if (dosdevices_fd < 0) fail_where("open dosdevices", errno);
    char buffer[256];
    ssize_t length = readlinkat(dosdevices_fd, "c:", buffer, sizeof(buffer));
    if (length != (ssize_t)strlen("../drive_c") ||
        memcmp(buffer, "../drive_c", (size_t)length) != 0)
        fail_where("readlinkat c:", 0);
    close(dosdevices_fd);
    marker("glibc symlink probe: readlink/readlinkat PASS\n");

    int c_fd = open("dosdevices/c:", O_RDONLY | O_DIRECTORY);
    if (c_fd < 0) fail_where("open dir symlink", errno);
    int hello = openat(c_fd, "hello.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (hello < 0) fail_where("openat dir symlink", errno);
    if (write(hello, "hello", 5) != 5) fail_where("write hello", errno);
    close(hello);
    close(c_fd);
    int through = open("dosdevices/c:/through.txt",
                       O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (through < 0) fail_where("open through dir symlink", errno);
    if (write(through, "through", 7) != 7)
        fail_where("write through dir symlink", errno);
    close(through);
    struct stat hello_info;
    struct stat through_info;
    if (stat("drive_c/hello.txt", &hello_info) != 0)
        fail_where("stat direct hello", errno);
    if (stat("dosdevices/c:/hello.txt", &through_info) != 0)
        fail_where("stat through hello", errno);
    if (hello_info.st_ino != through_info.st_ino)
        fail_where("dir symlink inode identity", 0);
    marker("glibc symlink probe: open/stat through dir symlink PASS\n");

    if (lstat("dosdevices/z:", &link_info) != 0 ||
        !S_ISLNK(link_info.st_mode))
        fail_where("lstat dosdevices/z:", errno);
    if (stat("dosdevices/z:", &target_info) != 0)
        fail_where("stat absolute symlink target", errno);
    if (!S_ISDIR(target_info.st_mode))
        fail_where("stat absolute symlink target not directory", 0);
    marker("glibc symlink probe: absolute symlink target resolves VFS root PASS\n");

    char absolute_target[256];
    int target_length = snprintf(absolute_target, sizeof(absolute_target),
                                 "%s/drive_c/hello.txt", base);
    if (target_length <= 0 || (size_t)target_length >= sizeof(absolute_target))
        fail_where("format absolute target", ENAMETOOLONG);
    if (symlink(absolute_target, "absolute_link") != 0)
        fail_where("symlink absolute target", errno);
    if (stat("absolute_link", &through_info) != 0)
        fail_where("stat absolute link", errno);
    if (through_info.st_ino != hello_info.st_ino)
        fail_where("absolute symlink inode identity", 0);
    check_link_target("readlink absolute link", "absolute_link",
                      absolute_target);
    marker("glibc symlink probe: absolute target PASS\n");

    if (symlink("missing-target", "dangling") != 0)
        fail_where("symlink dangling", errno);
    if (lstat("dangling", &link_info) != 0 || !S_ISLNK(link_info.st_mode))
        fail_where("lstat dangling", errno);
    errno = 0;
    if (stat("dangling", &target_info) != -1 || errno != ENOENT)
        fail_where("stat dangling not ENOENT", errno);
    check_link_target("readlink dangling", "dangling", "missing-target");
    marker("glibc symlink probe: dangling symlink lstat/readlink/stat PASS\n");

    if (symlink("loop_b", "loop_a") != 0 ||
        symlink("loop_a", "loop_b") != 0)
        fail_where("symlink loop", errno);
    errno = 0;
    if (stat("loop_a", &target_info) != -1 || errno != ELOOP)
        fail_where("symlink loop not ELOOP", errno);
    marker("glibc symlink probe: symlink loop ELOOP PASS\n");

    errno = 0;
    if (symlink("x", "dosdevices/c:") != -1 || errno != EEXIST)
        fail_where("symlink existing path not EEXIST", errno);
    errno = 0;
    if (symlink("x", "missing-dir/link") != -1 || errno != ENOENT)
        fail_where("symlink missing parent not ENOENT", errno);
    marker("glibc symlink probe: EEXIST and ENOENT errors PASS\n");

    int base_fd = open(".", O_RDONLY | O_DIRECTORY);
    if (base_fd < 0) fail_where("open base dir", errno);
    if (symlinkat("drive_c/hello.txt", base_fd, "at_link") != 0)
        fail_where("symlinkat", errno);
    length = readlinkat(base_fd, "at_link", buffer, sizeof(buffer));
    if (length != (ssize_t)strlen("drive_c/hello.txt") ||
        memcmp(buffer, "drive_c/hello.txt", (size_t)length) != 0)
        fail_where("symlinkat readlinkat", 0);
    close(base_fd);
    marker("glibc symlink probe: symlinkat/readlinkat PASS\n");

    if (unlink("absolute_link") != 0)
        fail_where("unlink symlink", errno);
    errno = 0;
    if (lstat("absolute_link", &link_info) != -1 || errno != ENOENT)
        fail_where("lstat after unlink", errno);
    if (stat("drive_c/hello.txt", &hello_info) != 0)
        fail_where("target removed by unlink of symlink", errno);
    marker("glibc symlink probe: unlink removes link not target PASS\n");

    (void)unlink("at_link");
    (void)unlink("dangling");
    (void)unlink("loop_a");
    (void)unlink("loop_b");
    (void)unlink("dosdevices/c:");
    (void)unlink("dosdevices/z:");
    (void)unlink("drive_c/hello.txt");
    (void)unlink("drive_c/through.txt");
    (void)rmdir("dosdevices");
    (void)rmdir("drive_c");
    (void)chdir("/");
    (void)rmdir(base);
    marker("glibc symlink probe: PASS\n");
    return 0;
}
