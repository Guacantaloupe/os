#define _GNU_SOURCE
#include "../kernel/user/desktop_file_trash.h"

#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void join(char *out, size_t capacity, const char *parent, const char *name) {
    int n = snprintf(out, capacity, "%s/%s", parent, name);
    assert(n > 0 && (size_t)n < capacity);
}

static void write_file(const char *path, const char *text) {
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0);
    assert(write(fd, text, strlen(text)) == (ssize_t)strlen(text));
    assert(close(fd) == 0);
}

static void find_entry(const char *home, const char *origin, char entry[48]) {
    char path[1024], actual[1024];
    join(path, sizeof(path), home, ".os-trash");
    DIR *dir = opendir(path);
    assert(dir);
    entry[0] = 0;
    struct dirent *item;
    while ((item = readdir(dir))) {
        if (os_file_trash_origin(home, item->d_name, actual, sizeof(actual)) == 0 &&
            !strcmp(actual, origin)) {
            assert(strlen(item->d_name) < 48);
            strcpy(entry, item->d_name);
            break;
        }
    }
    assert(closedir(dir) == 0 && entry[0]);
}

int main(void) {
    char base[] = "/tmp/os-trash-test-XXXXXX";
    assert(mkdtemp(base));
    char home[1024], file[1024], folder[1024], nested[1024], child[1024];
    char outside[1024], link[1024], trash[1024], entry[48], origin[1024];
    join(home, sizeof(home), base, "home");
    join(outside, sizeof(outside), base, "outside");
    assert(mkdir(home, 0700) == 0);
    write_file(outside, "outside");
    join(file, sizeof(file), home, "sample.txt");
    write_file(file, "original");
    assert(os_file_trash_move(home, outside) == -1 && errno == EINVAL);
    assert(os_file_trash_move(home, "/tmp/../outside") == -1 && errno == EINVAL);
    assert(os_file_trash_move(home, file) == 0 && access(file, F_OK) != 0);
    find_entry(home, file, entry);
    assert(os_file_trash_origin(home, entry, origin, sizeof(origin)) == 0);
    assert(!strcmp(origin, file));
    write_file(file, "collision");
    assert(os_file_trash_restore(home, entry) == -1 && errno == EEXIST);
    assert(unlink(file) == 0);
    assert(os_file_trash_restore(home, entry) == 0);
    assert(access(file, F_OK) == 0);
    assert(os_file_trash_restore(home, "../outside") == -1 && errno == EINVAL);

    join(folder, sizeof(folder), home, "folder");
    join(nested, sizeof(nested), folder, "nested");
    join(child, sizeof(child), nested, "child");
    join(link, sizeof(link), folder, "link");
    assert(mkdir(folder, 0700) == 0 && mkdir(nested, 0700) == 0);
    write_file(child, "child");
    assert(symlink(outside, link) == 0);
    assert(os_file_trash_move(home, link) == -1);
    assert(os_file_trash_move(home, folder) == 0);
    find_entry(home, folder, entry);
    assert(os_file_trash_purge(home, entry) == 0);
    assert(access(outside, F_OK) == 0 && access(folder, F_OK) != 0);
    assert(os_file_trash_move(home, file) == 0);
    find_entry(home, file, entry);
    assert(os_file_trash_purge(home, entry) == 0);
    join(trash, sizeof(trash), home, ".os-trash");
    assert(os_file_trash_move(home, trash) == -1 && errno == EINVAL);
    assert(rmdir(trash) == 0 && rmdir(home) == 0 && unlink(outside) == 0);
    assert(rmdir(base) == 0);
    puts("Desktop trash move, restore, collision, purge and path checks PASS");
    return 0;
}
