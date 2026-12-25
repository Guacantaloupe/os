#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* Dynamic glibc probe for the Linux /tmp directory-mode and identity view. */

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
                          "glibc tmp probe: FAIL at %s errno=%d\n",
                          where, error);
    if (length > 0) write_line(line, (size_t)length);
    _exit(1);
}

static void info_stat(const char *label, const struct stat *info) {
    char line[256];
    int length = snprintf(line, sizeof(line),
                          "glibc tmp probe: %s st_dev=%llu st_ino=%llu "
                          "mode=%04llo uid=%llu\n",
                          label,
                          (unsigned long long)info->st_dev,
                          (unsigned long long)info->st_ino,
                          (unsigned long long)(info->st_mode & 07777U),
                          (unsigned long long)info->st_uid);
    if (length > 0) write_line(line, (size_t)length);
}

static int make_dir(const char *path, mode_t mode) {
    if (mkdir(path, mode) == 0) return 0;
    if (errno != EEXIST) return -1;
    struct stat info;
    if (stat(path, &info) != 0 || !S_ISDIR(info.st_mode)) return -1;
    return 0;
}

static int same_identity(const struct stat *a, const struct stat *b) {
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino;
}

static int same_directory_mode(const struct stat *info) {
    return S_ISDIR(info->st_mode) &&
           (info->st_mode & 0777) == 0700 &&
           info->st_uid == getuid();
}

int main(void) {
    marker("glibc tmp probe: starting\n");

    if (make_dir("/tmp", 0700) != 0)
        fail_where("mkdir /tmp", errno);
    struct stat tmp_info;
    if (stat("/tmp", &tmp_info) != 0 || !S_ISDIR(tmp_info.st_mode))
        fail_where("stat /tmp", errno);
    marker("glibc tmp probe: /tmp directory ready PASS\n");

    char base[128];
    char server[192];
    int base_length = snprintf(base, sizeof(base),
                               "/tmp/tmp-identity-%d", (int)getpid());
    if (base_length <= 0 || (size_t)base_length >= sizeof(base))
        fail_where("format base", ENAMETOOLONG);
    int server_length = snprintf(server, sizeof(server),
                                 "%s/server-0-e23", base);
    if (server_length <= 0 || (size_t)server_length >= sizeof(server))
        fail_where("format server", ENAMETOOLONG);
    if (make_dir(base, 0700) != 0)
        fail_where("mkdir base", errno);
    if (make_dir(server, 0700) != 0)
        fail_where("mkdir server", errno);
    marker("glibc tmp probe: mkdir 0700 PASS\n");

    struct stat link_info;
    struct stat path_info;
    if (lstat(server, &link_info) != 0)
        fail_where("lstat server", errno);
    if (stat(server, &path_info) != 0)
        fail_where("stat server", errno);
    info_stat("lstat", &link_info);
    info_stat("stat", &path_info);
    if (!same_identity(&link_info, &path_info))
        fail_where("lstat/stat identity", 0);
    marker("glibc tmp probe: stat/lstat inode identity PASS\n");

    if (!same_directory_mode(&link_info) || !same_directory_mode(&path_info))
        fail_where("stat/lstat directory mode", 0);
    marker("glibc tmp probe: stat/lstat mode 0700 PASS\n");

    if (access(server, R_OK | W_OK | X_OK) != 0)
        fail_where("access R/W/X", errno);
    if (access(server, F_OK) != 0)
        fail_where("access F_OK", errno);
    marker("glibc tmp probe: access R/W/X PASS\n");

    if (chdir(server) != 0)
        fail_where("chdir server", errno);
    char cwd[4096];
    if (!getcwd(cwd, sizeof(cwd)))
        fail_where("getcwd server", errno);
    if (strcmp(cwd, server) != 0)
        fail_where("cwd mismatch", 0);
    marker("glibc tmp probe: getcwd matches PASS\n");

    int dot_fd = open(".", O_RDONLY);
    if (dot_fd < 0)
        fail_where("open dot", errno);
    struct stat dot_info;
    if (fstat(dot_fd, &dot_info) != 0)
        fail_where("fstat dot", errno);
    info_stat("open-dot fstat", &dot_info);
    close(dot_fd);
    if (!same_identity(&link_info, &dot_info))
        fail_where("lstat/chdir-fstat identity", 0);
    if (!same_directory_mode(&dot_info))
        fail_where("chdir fstat mode", 0);
    marker("glibc tmp probe: chdir/open-dot/fstat PASS\n");

    int directory_fd = open(server, O_RDONLY | O_DIRECTORY);
    if (directory_fd < 0)
        fail_where("open server directory", errno);
    struct stat path_fd_info;
    if (fstat(directory_fd, &path_fd_info) != 0)
        fail_where("fstat server directory", errno);
    info_stat("path-open fstat", &path_fd_info);
    if (!same_identity(&link_info, &path_fd_info))
        fail_where("path stat/path-open fstat identity", 0);
    if (!same_directory_mode(&path_fd_info))
        fail_where("path-open fstat mode", 0);
    close(directory_fd);

    static const char lock_name[] = "lock";
    int lock_fd = open(lock_name, O_CREAT | O_TRUNC | O_WRONLY, 0600);
    if (lock_fd < 0)
        fail_where("relative open create lock", errno);
    struct stat lock_path_info;
    struct stat lock_fd_info;
    if (lstat(lock_name, &lock_path_info) != 0)
        fail_where("lstat relative lock", errno);
    if (fstat(lock_fd, &lock_fd_info) != 0)
        fail_where("fstat lock", errno);
    info_stat("lock lstat", &lock_path_info);
    info_stat("lock fstat", &lock_fd_info);
    if (!same_identity(&lock_path_info, &lock_fd_info))
        fail_where("lock path/fstat identity", 0);
    marker("glibc tmp probe: relative open/create after chdir PASS\n");

    /* POSIX permits a second open of the same file, even for writing; Wine's
     * second wineserver relies on being able to open the lock file already
     * held open by the first server. FatFs FF_FS_LOCK rejects this. */
    int second_lock_fd = open(lock_name, O_WRONLY);
    if (second_lock_fd < 0)
        fail_where("concurrent writable lock open", errno);
    close(second_lock_fd);
    marker("glibc tmp probe: concurrent writable lock open PASS\n");

    struct flock lock_record;
    memset(&lock_record, 0, sizeof(lock_record));
    lock_record.l_type = F_WRLCK;
    lock_record.l_whence = SEEK_SET;
    lock_record.l_start = 0;
    lock_record.l_len = 1;
    if (fcntl(lock_fd, F_SETLK, &lock_record) != 0)
        fail_where("fcntl F_SETLK lock", errno);
    close(lock_fd);

    /* The wine server creates/chdirs its server directory and then forks;
     * the child opens the relative lock name. Verify cwd inheritance and a
     * second relative open in the child, matching that sequence. */
    pid_t child = fork();
    if (child < 0)
        fail_where("fork lock child", errno);
    if (child == 0) {
        int child_fd = open(lock_name, O_WRONLY);
        if (child_fd < 0)
            fail_where("child relative lock open", errno);
        struct flock child_lock;
        memset(&child_lock, 0, sizeof(child_lock));
        child_lock.l_type = F_WRLCK;
        child_lock.l_whence = SEEK_SET;
        child_lock.l_start = 0;
        child_lock.l_len = 1;
        if (fcntl(child_fd, F_SETLK, &child_lock) != 0)
            fail_where("child fcntl lock", errno);
        close(child_fd);
        _exit(0);
    }
    int child_status = 0;
    if (waitpid(child, &child_status, 0) != child)
        fail_where("waitpid lock child", errno);
    if (!WIFEXITED(child_status) || WEXITSTATUS(child_status) != 0)
        fail_where("fork child lock status", child_status);
    marker("glibc tmp probe: fork cwd relative lock PASS\n");

    if (unlink(lock_name) != 0)
        fail_where("unlink relative lock", errno);
    marker("glibc tmp probe: fcntl lock identity PASS\n");

    if (chdir("/") != 0)
        fail_where("chdir root", errno);
    (void)rmdir(server);
    (void)rmdir(base);

    marker("glibc tmp probe: PASS\n");
    return 0;
}
