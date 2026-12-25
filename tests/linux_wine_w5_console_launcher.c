/*
 * Linux-side origin for the OS W5 32-bit Windows console smoke.
 *
 * Runs the unmodified wine-console-i386.exe through the new-WoW64 Wine 11.0
 * loader in a clean 64-bit prefix, redirects the console probe's stdout/stderr
 * to a small file, re-emits that output on the serial console, and requires the
 * exact "wine wow64 console test PASS" marker plus exit status 0 before printing
 * the W5 marker. This is a compatibility-gate harness, not a support claim.
 */
#define _GNU_SOURCE

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define WINE_ROOT "/data/system/wine/11.0"
#define WINE_LOADER WINE_ROOT "/bin/wine"
#define WINEBOOT WINE_ROOT "/bin/wineboot"
#define WINESERVER WINE_ROOT "/bin/wineserver"
#define PROBE "/data/tests/wine-console-i386.exe"
#define PREFIX "/data/users/w3/wineprefixes/w5console"
#define HOME_DIR "/data/users/w3"
#define WAYLAND_SOCKET "/os-wayland-0"
#define FONTCONFIG_CONF "/data/system/fontconfig/fonts.conf"
#define PROBE_LOG HOME_DIR "/w5-console-probe.log"
#define PROBE_BYTES 2560LL
#define EXPECTED_MARKER "wine wow64 console test PASS"

static void marker(const char *text)
{
    size_t length = strlen(text);
    if (write(1, text, length) != (ssize_t)length) {
        /* Nothing else is available if the serial fd is broken. */
    }
}

static int make_dir(const char *path, mode_t mode)
{
    if (mkdir(path, mode) == 0) return 0;
    if (errno == EEXIST) {
        struct stat info;
        if (stat(path, &info) == 0 && S_ISDIR(info.st_mode)) return 0;
        return -1;
    }
    return -1;
}

static int directory_is_empty(const char *path)
{
    DIR *directory = opendir(path);
    struct dirent *entry;
    int empty = 1;

    if (!directory) return -1;
    while ((entry = readdir(directory)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) continue;
        empty = 0;
        break;
    }
    closedir(directory);
    return empty;
}

static int check_probe(void)
{
    struct stat info;
    unsigned char magic[2] = {0, 0};
    int fd;

    if (stat(PROBE, &info) != 0) {
        printf("linux-wine-w5: probe %s stat=-1 errno=%d\n", PROBE, errno);
        fflush(stdout);
        return 0;
    }
    printf("linux-wine-w5: probe %s bytes=%lld expected_bytes=%lld\n",
           PROBE, (long long)info.st_size, (long long)PROBE_BYTES);
    fflush(stdout);
    if (info.st_size != PROBE_BYTES) return 0;
    fd = open(PROBE, O_RDONLY);
    if (fd < 0) return 0;
    if (read(fd, magic, sizeof(magic)) != (ssize_t)sizeof(magic)) {
        close(fd);
        return 0;
    }
    close(fd);
    printf("linux-wine-w5: probe mz=%d\n",
           magic[0] == 'M' && magic[1] == 'Z' ? 1 : 0);
    fflush(stdout);
    return magic[0] == 'M' && magic[1] == 'Z';
}

static int run_program(const char *label, const char *path, char *const argv[])
{
    pid_t child;
    int status = 0;

    printf("linux-wine-w5: running %s: %s\n", label, path);
    fflush(stdout);
    child = fork();
    if (child < 0) {
        printf("linux-wine-w5: fork failed for %s: %s\n", label, strerror(errno));
        fflush(stdout);
        return -1;
    }
    if (child == 0) {
        execv(path, argv);
        printf("linux-wine-w5: exec failed for %s: %s\n", path, strerror(errno));
        fflush(stdout);
        _exit(127);
    }
    if (waitpid(child, &status, 0) != child) {
        printf("linux-wine-w5: waitpid failed for %s: %s\n", label, strerror(errno));
        fflush(stdout);
        return -1;
    }
    if (WIFEXITED(status)) {
        printf("linux-wine-w5: %s exit status %d\n", label, WEXITSTATUS(status));
        fflush(stdout);
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        printf("linux-wine-w5: %s killed by signal %d\n", label, WTERMSIG(status));
        fflush(stdout);
        return 128 + WTERMSIG(status);
    }
    printf("linux-wine-w5: %s ended with raw status %d\n", label, status);
    fflush(stdout);
    return -1;
}

static int run_probe_and_verify(char *output, size_t capacity, int *marker_seen)
{
    pid_t child;
    int status = 0;
    int log_fd;

    *marker_seen = 0;
    if (output && capacity) output[0] = 0;
    printf("linux-wine-w5: running i386 console probe: %s\n", PROBE);
    fflush(stdout);
    child = fork();
    if (child < 0) {
        printf("linux-wine-w5: fork failed for probe: %s\n", strerror(errno));
        fflush(stdout);
        return -1;
    }
    if (child == 0) {
        int fd = open(PROBE_LOG, O_CREAT | O_WRONLY | O_TRUNC, 0600);
        if (fd >= 0) {
            (void)dup2(fd, 1);
            (void)dup2(fd, 2);
            if (fd > 2) close(fd);
        }
        {
            char *argv[] = { (char *)WINE_LOADER, (char *)PROBE, NULL };
            execv(WINE_LOADER, argv);
        }
        printf("linux-wine-w5: exec failed for %s: %s\n", WINE_LOADER, strerror(errno));
        _exit(127);
    }
    if (waitpid(child, &status, 0) != child) {
        printf("linux-wine-w5: waitpid failed for probe: %s\n", strerror(errno));
        fflush(stdout);
        return -1;
    }

    log_fd = open(PROBE_LOG, O_RDONLY);
    if (log_fd >= 0) {
        ssize_t length = read(log_fd, output, capacity - 1);
        close(log_fd);
        if (length < 0) length = 0;
        output[length] = 0;
        if (strstr(output, EXPECTED_MARKER)) *marker_seen = 1;
    }
    printf("linux-wine-w5: console-probe-output-begin\n");
    fflush(stdout);
    if (output && output[0]) {
        size_t length = strlen(output);
        (void)write(1, output, length);
    }
    printf("\nlinux-wine-w5: console-probe-output-end\n");
    printf("linux-wine-w5: expected-console-marker=\"%s\" marker=%d\n",
           EXPECTED_MARKER, *marker_seen);
    fflush(stdout);

    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return -1;
}

static void set_env(const char *name, const char *value)
{
    if (setenv(name, value, 1) != 0) {
        printf("linux-wine-w5: setenv %s failed: %s\n", name, strerror(errno));
        fflush(stdout);
    }
}

static void wait_for_wayland_socket(void)
{
    int attempt;
    for (attempt = 0; attempt < 100; ++attempt) {
        struct stat info;
        if (lstat(WAYLAND_SOCKET, &info) == 0 && S_ISSOCK(info.st_mode)) {
            printf("linux-wine-w5: wayland-socket ready after %d ms mode=%06o\n",
                   attempt * 100, (unsigned int)(info.st_mode & 0177777U));
            fflush(stdout);
            return;
        }
        usleep(100000U);
    }
    marker("linux-wine-w5: wayland-socket not visible after 10000 ms; continuing\n");
}

int main(int argc, char **argv)
{
    int status;
    int clean;
    int marker_seen = 0;
    char probe_output[65536];
    char *boot_argv[] = { (char *)WINEBOOT, "--init", NULL };
    char *server_argv[] = { (char *)WINESERVER, "-k", NULL };

    (void)argc;
    (void)argv;

    marker("linux-wine-w5: launcher start mode=console prefix=" PREFIX "\n");
    wait_for_wayland_socket();
    if (make_dir("/tmp", 0700) != 0 ||
        make_dir("/data/users", 0755) != 0 ||
        make_dir(HOME_DIR, 0755) != 0 ||
        make_dir(HOME_DIR "/wineprefixes", 0755) != 0 ||
        make_dir(PREFIX, 0700) != 0 ||
        make_dir(HOME_DIR "/tmp", 0700) != 0 ||
        make_dir(HOME_DIR "/run", 0700) != 0 ||
        make_dir(HOME_DIR "/fontcache", 0700) != 0) {
        printf("linux-wine-w5: prefix setup failed: %s\n", strerror(errno));
        fflush(stdout);
        marker("linux-wine-w5: FAILED stage=setup\n");
        return 2;
    }
    clean = directory_is_empty(PREFIX);
    printf("linux-wine-w5: prefix-clean=%d\n", clean);
    fflush(stdout);
    if (clean != 1) {
        marker("linux-wine-w5: FAILED stage=prefix-not-clean\n");
        return 3;
    }
    if (!check_probe()) {
        marker("linux-wine-w5: FAILED stage=probe-check\n");
        return 4;
    }

    set_env("HOME", HOME_DIR);
    set_env("USER", "w3");
    set_env("PATH", WINE_ROOT "/bin:/bin");
    set_env("WINEARCH", "wow64");
    set_env("WINEPREFIX", PREFIX);
    set_env("WINESERVER", WINESERVER);
    set_env("WINEDLLPATH", WINE_ROOT "/lib/wine");
#if defined(W5_WINE_DEBUG_LEVEL) && W5_WINE_DEBUG_LEVEL
    /* Diagnostic build: keep Wine's default debug output. */
#else
    set_env("WINEDEBUG", "-all");
#endif
    set_env("WINEDLLOVERRIDES", "mscoree,mshtml=");
    set_env("TMPDIR", HOME_DIR "/tmp");
    set_env("TMP", HOME_DIR "/tmp");
    set_env("TEMP", HOME_DIR "/tmp");
    set_env("XDG_RUNTIME_DIR", HOME_DIR "/run");
    set_env("WAYLAND_DISPLAY", WAYLAND_SOCKET);
    set_env("FONTCONFIG_FILE", FONTCONFIG_CONF);
    (void)unsetenv("DISPLAY");

    status = run_program("wineboot --init", WINEBOOT, boot_argv);
    printf("linux-wine-w5: wineboot --init exit status %d\n", status);
    fflush(stdout);
    if (status != 0) {
        marker("linux-wine-w5: FAILED stage=wineboot\n");
        return 5;
    }

    status = run_probe_and_verify(probe_output, sizeof(probe_output), &marker_seen);
    printf("linux-wine-w5: i386 console probe exit status %d\n", status);
    fflush(stdout);
    (void)run_program("wineserver -k", WINESERVER, server_argv);
    if (status == 0 && marker_seen)
        marker("linux-wine-w5: W5 console probe PASS marker=1\n");
    else {
        printf("linux-wine-w5: W5 console probe FAILED status=%d marker=%d\n",
               status, marker_seen);
        fflush(stdout);
    }
    return status == 0 && marker_seen ? 0 : 1;
}
