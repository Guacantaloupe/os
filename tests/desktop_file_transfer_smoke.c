#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int cancel_after_read;
static int cancel_requested;
static int force_cross_device;
static const char *mutate_on_eof;
static const char *mutate_after_publish;

static void transfer_test_mutate(const char *path) {
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd >= 0) { (void)write(fd, "X", 1); (void)close(fd); }
}

/* Exercise cancellation after a real staging file has received data. */
static ssize_t transfer_test_read(int fd, void *buffer, size_t size) {
    ssize_t count = read(fd, buffer, size);
    if (count > 0 && cancel_after_read)
        __atomic_store_n(&cancel_requested, 1, __ATOMIC_RELEASE);
    if (!count && mutate_on_eof) {
        const char *path = mutate_on_eof;
        mutate_on_eof = NULL;
        transfer_test_mutate(path);
    }
    return count;
}

static int transfer_test_renameat2(int oldfd, const char *oldpath, int newfd,
                                  const char *newpath, unsigned flags) {
    if (force_cross_device) {
        force_cross_device = 0;
        errno = EXDEV;
        return -1;
    }
    int result = renameat2(oldfd, oldpath, newfd, newpath, flags);
    if (!result && mutate_after_publish && strstr(oldpath, "/.os-copy-")) {
        const char *path = mutate_after_publish;
        mutate_after_publish = NULL;
        transfer_test_mutate(path);
    }
    return result;
}

#define read transfer_test_read
#define renameat2 transfer_test_renameat2
#include "../kernel/user/desktop_file_transfer.c"
#undef read
#undef renameat2

static int no_staging_files(const char *directory) {
    DIR *dir = opendir(directory);
    if (!dir) return 0;
    int clean = 1;
    struct dirent *entry;
    while ((entry = readdir(dir)))
        if (!strncmp(entry->d_name, ".os-copy-", 9U)) clean = 0;
    return closedir(dir) == 0 && clean;
}

static int test_write_file(const char *path, const char *text) {
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    size_t size = strlen(text);
    int result = write(fd, text, size) == (ssize_t)size ? 0 : -1;
    if (close(fd) != 0) result = -1;
    return result;
}

static int test_cross_volume(const char *root) {
    char source[256], dest[256], child[256], dest_child[256];
    snprintf(source, sizeof(source), "%s/cross-source", root);
    snprintf(dest, sizeof(dest), "%s/cross-dest", root);
    snprintf(child, sizeof(child), "%s/cross-source/item", root);
    snprintf(dest_child, sizeof(dest_child), "%s/cross-dest/item", root);
    if (mkdir(source, 0700) || test_write_file(child, "original") || chmod(child, 0640)) return -1;
    int cleanup = 0, partial = 0;
    force_cross_device = 1;
    if (os_file_transfer_move_cancelable(source, dest, &cleanup, &partial, NULL) ||
        cleanup || partial || access(source, F_OK) == 0 || access(dest_child, F_OK) ||
        !no_staging_files(root)) return -1;
    struct stat mode;
    if (stat(dest_child, &mode) || (mode.st_mode & 0777U) != 0640U) return -1;
    if (unlink(dest_child) || rmdir(dest)) return -1;

    if (test_write_file(source, "original")) return -1;
    if (test_write_file(dest, "existing")) return -1;
    force_cross_device = 1;
    errno = 0;
    if (os_file_transfer_move_cancelable(source, dest, &cleanup, &partial, NULL) != -1 ||
        errno != EEXIST || cleanup || partial || access(source, F_OK) ||
        access(dest, F_OK) || !no_staging_files(root)) return -1;
    if (unlink(dest)) return -1;
    force_cross_device = 1;
    cancel_after_read = 1;
    __atomic_store_n(&cancel_requested, 0, __ATOMIC_RELEASE);
    errno = 0;
    if (os_file_transfer_move_cancelable(source, dest, &cleanup, &partial,
                                        &cancel_requested) != -1 ||
        errno != ECANCELED || cleanup || partial || access(source, F_OK) ||
        access(dest, F_OK) == 0 || !no_staging_files(root)) return -1;
    cancel_after_read = 0;
    __atomic_store_n(&cancel_requested, 0, __ATOMIC_RELEASE);
    force_cross_device = 1;
    mutate_on_eof = source;
    errno = 0;
    if (os_file_transfer_move_cancelable(source, dest, &cleanup, &partial, NULL) != -1 ||
        errno != EBUSY || cleanup || partial || access(source, F_OK) ||
        access(dest, F_OK) == 0 || !no_staging_files(root)) return -1;

    force_cross_device = 1;
    mutate_after_publish = source;
    /* Change the source to a different byte than the next mutation writes. */
    int fd = open(source, O_WRONLY | O_CLOEXEC);
    if (fd < 0 || write(fd, "Y", 1) != 1 || close(fd)) return -1;
    errno = 0;
    if (os_file_transfer_move_cancelable(source, dest, &cleanup, &partial, NULL) != -1 ||
        errno != EBUSY || cleanup || !partial || access(source, F_OK) ||
        access(dest, F_OK) || !no_staging_files(root)) return -1;
    if (unlink(source) || unlink(dest)) return -1;
    return 0;
}

static int test_real_volumes(const char *root) {
    char source[256], child[256], destination[256], moved_child[256];
    char returned[256], returned_child[256];
    snprintf(source, sizeof(source), "%s/real-source", root);
    snprintf(child, sizeof(child), "%s/item", source);
    snprintf(destination, sizeof(destination), "/data/home/.transfer-test-%u", (unsigned)getpid());
    snprintf(moved_child, sizeof(moved_child), "%s/item", destination);
    snprintf(returned, sizeof(returned), "%s/real-returned", root);
    snprintf(returned_child, sizeof(returned_child), "%s/item", returned);
    if (mkdir(source, 0700) || test_write_file(child, "cross-volume")) return -1;
    int cleanup = 0, partial = 0;
    if (os_file_transfer_move_cancelable(source, destination, &cleanup, &partial, NULL) ||
        cleanup || partial || access(source, F_OK) == 0 || access(moved_child, F_OK)) return -1;
    if (os_file_transfer_move_cancelable(destination, returned, &cleanup, &partial, NULL) ||
        cleanup || partial || access(destination, F_OK) == 0 || access(returned_child, F_OK)) return -1;
    int fd = open(returned_child, O_RDONLY | O_CLOEXEC);
    char data[16] = {0};
    if (fd < 0) return -1;
    ssize_t length = read(fd, data, sizeof(data));
    if (close(fd) || length != 12 || memcmp(data, "cross-volume", 12)) return -1;
    return unlink(returned_child) || rmdir(returned) ? -1 : 0;
}

int main(void) {
    char root[128], source[160], destination[160], moved[160];
    snprintf(root, sizeof(root), "/ext/.transfer-test-%u", (unsigned)getpid());
    snprintf(source, sizeof(source), "%s/source", root);
    snprintf(destination, sizeof(destination), "%s/destination", root);
    snprintf(moved, sizeof(moved), "%s/moved", root);
    if (mkdir(root, 0700) != 0) goto failed;
    int fd = open(source, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) goto failed;
    char block[1024];
    memset(block, 0x5a, sizeof(block));
    int written = 1;
    for (unsigned i = 0; i < 32U; ++i)
        if (write(fd, block, sizeof(block)) != (ssize_t)sizeof(block)) written = 0;
    if (close(fd) != 0 || !written) goto failed;

    int cleanup_failed = 0;
    struct stat info;
    cancel_after_read = 1;
    errno = 0;
    if (os_file_transfer_copy_cancelable(source, destination, &cleanup_failed,
                                         &cancel_requested) != -1 ||
        errno != ECANCELED || cleanup_failed ||
        stat(destination, &info) == 0 || errno != ENOENT ||
        stat(source, &info) != 0 || info.st_size != 32768 ||
        !no_staging_files(root)) goto failed;

    cancel_after_read = 0;
    __atomic_store_n(&cancel_requested, 0, __ATOMIC_RELEASE);
    if (os_file_transfer_copy_cancelable(source, destination, &cleanup_failed,
                                         &cancel_requested) != 0 ||
        stat(destination, &info) != 0 || info.st_size != 32768) goto failed;
    errno = 0;
    if (os_file_transfer_copy(source, destination, &cleanup_failed) != -1 ||
        errno != EEXIST || cleanup_failed || !no_staging_files(root)) goto failed;
    if (os_file_transfer_move(destination, moved) != 0 ||
        stat(moved, &info) != 0 || info.st_size != 32768) goto failed;
    if (test_cross_volume(root) != 0 || test_real_volumes(root) != 0) goto failed;
    (void)unlink(source);
    (void)unlink(moved);
    (void)rmdir(root);
    puts("Desktop file transfer cancellation PASS");
    puts("Desktop cross-volume move verification PASS");
    return 0;
failed:
    printf("Desktop file transfer cancellation FAIL errno=%d\n", errno);
    return 1;
}
