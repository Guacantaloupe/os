/*
 * Linux-side origin for the OS W6 32-bit Windows GUI smoke.
 *
 * Runs the unmodified wine-gui-i386.exe through the new-WoW64 Wine 11.0 loader
 * and the known-good Wayland GUI closure. The probe creates the same titled
 * window as the W4 x64 probe, so the existing compositor title marker applies;
 * this launcher's own markers identify the i386 probe and W6. The prefix is
 * clean and separate from W4. This is a gate harness, not a support claim.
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
#define PROBE "/data/tests/wine-gui-i386.exe"
#define PREFIX "/data/users/w3/wineprefixes/w6gui"
#define HOME_DIR "/data/users/w3"
#define WAYLAND_SOCKET "/os-wayland-0"
#define FONTCONFIG_CONF "/data/system/fontconfig/fonts.conf"
#define GUI_MARKER HOME_DIR "/wine-gui-test.marker"
#define GUI_MARKER_TEXT "wine wow64 gui test PASS"
#define PROBE_BYTES 3072LL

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

static int run_program(const char *label, const char *path, char *const argv[])
{
    pid_t child;
    int status = 0;

    printf("linux-wine-w6: running %s: %s\n", label, path);
    fflush(stdout);
    child = fork();
    if (child < 0) {
        printf("linux-wine-w6: fork failed for %s: %s\n", label, strerror(errno));
        fflush(stdout);
        return -1;
    }
    if (child == 0) {
        execv(path, argv);
        printf("linux-wine-w6: exec failed for %s: %s\n", path, strerror(errno));
        fflush(stdout);
        _exit(127);
    }
    if (waitpid(child, &status, 0) != child) {
        printf("linux-wine-w6: waitpid failed for %s: %s\n", label, strerror(errno));
        fflush(stdout);
        return -1;
    }
    if (WIFEXITED(status)) {
        printf("linux-wine-w6: %s exit status %d\n", label, WEXITSTATUS(status));
        fflush(stdout);
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        printf("linux-wine-w6: %s killed by signal %d\n", label, WTERMSIG(status));
        fflush(stdout);
        return 128 + WTERMSIG(status);
    }
    printf("linux-wine-w6: %s ended with raw status %d\n", label, status);
    fflush(stdout);
    return -1;
}

static int check_probe(void)
{
    struct stat info;
    unsigned char magic[2] = {0, 0};
    int fd;

    if (stat(PROBE, &info) != 0) {
        printf("linux-wine-w6: probe %s stat=-1 errno=%d\n", PROBE, errno);
        fflush(stdout);
        return 0;
    }
    printf("linux-wine-w6: probe %s bytes=%lld expected_bytes=%lld\n",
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
    printf("linux-wine-w6: probe mz=%d\n",
           magic[0] == 'M' && magic[1] == 'Z' ? 1 : 0);
    fflush(stdout);
    return magic[0] == 'M' && magic[1] == 'Z';
}

static int check_marker(void)
{
    int fd;
    ssize_t length;
    char text[128];

    fd = open(GUI_MARKER, O_RDONLY);
    if (fd < 0) {
        printf("linux-wine-w6: marker %s open=-1 errno=%d\n",
               GUI_MARKER, errno);
        fflush(stdout);
        return 0;
    }
    length = read(fd, text, sizeof(text) - 1U);
    close(fd);
    if (length < 0) {
        printf("linux-wine-w6: marker read=-1 errno=%d\n", errno);
        fflush(stdout);
        return 0;
    }
    text[length] = 0;
    while (length > 0 && (text[length - 1] == '\n' || text[length - 1] == '\r'))
        text[--length] = 0;
    printf("linux-wine-w6: marker %s text=\"%s\"\n", GUI_MARKER, text);
    fflush(stdout);
    return strcmp(text, GUI_MARKER_TEXT) == 0;
}

static void set_env(const char *name, const char *value)
{
    if (setenv(name, value, 1) != 0) {
        printf("linux-wine-w6: setenv %s failed: %s\n", name, strerror(errno));
        fflush(stdout);
    }
}

static void wait_for_wayland_socket(void)
{
    int attempt;
    for (attempt = 0; attempt < 100; ++attempt) {
        struct stat info;
        if (lstat(WAYLAND_SOCKET, &info) == 0 && S_ISSOCK(info.st_mode)) {
            printf("linux-wine-w6: wayland-socket ready after %d ms mode=%06o\n",
                   attempt * 100, (unsigned int)(info.st_mode & 0177777U));
            fflush(stdout);
            return;
        }
        usleep(100000U);
    }
    marker("linux-wine-w6: wayland-socket not visible after 10000 ms; continuing\n");
}

int main(int argc, char **argv)
{
    int status;
    int clean;
    int marker_ok;
    int chdir_result;
    char *boot_argv[] = { (char *)WINEBOOT, "--init", NULL };
    char *probe_argv[] = { (char *)WINE_LOADER, (char *)PROBE, NULL };
    char *server_argv[] = { (char *)WINESERVER, "-k", NULL };

    (void)argc;
    (void)argv;

    marker("linux-wine-w6: launcher start mode=i386-gui prefix=" PREFIX "\n");
    wait_for_wayland_socket();
    if (make_dir("/tmp", 0700) != 0 ||
        make_dir("/data/users", 0755) != 0 ||
        make_dir(HOME_DIR, 0755) != 0 ||
        make_dir(HOME_DIR "/wineprefixes", 0755) != 0 ||
        make_dir(PREFIX, 0700) != 0 ||
        make_dir(HOME_DIR "/tmp", 0700) != 0 ||
        make_dir(HOME_DIR "/run", 0700) != 0 ||
        make_dir(HOME_DIR "/fontcache", 0700) != 0) {
        printf("linux-wine-w6: prefix setup failed: %s\n", strerror(errno));
        fflush(stdout);
        marker("linux-wine-w6: FAILED stage=setup\n");
        return 2;
    }
    clean = directory_is_empty(PREFIX);
    printf("linux-wine-w6: prefix-clean=%d\n", clean);
    fflush(stdout);
    if (clean != 1) {
        marker("linux-wine-w6: FAILED stage=prefix-not-clean\n");
        return 3;
    }
    if (!check_probe()) {
        marker("linux-wine-w6: FAILED stage=probe-check\n");
        return 4;
    }

    set_env("HOME", HOME_DIR);
    set_env("USER", "w3");
    set_env("PATH", WINE_ROOT "/bin:/bin");
    set_env("WINEARCH", "wow64");
    set_env("WINEPREFIX", PREFIX);
    set_env("WINESERVER", WINESERVER);
    set_env("WINEDLLPATH", WINE_ROOT "/lib/wine");
#if defined(W6_WINE_DEBUG_LEVEL) && W6_WINE_DEBUG_LEVEL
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
    printf("linux-wine-w6: wineboot --init exit status %d\n", status);
    fflush(stdout);
    if (status != 0) {
        marker("linux-wine-w6: FAILED stage=wineboot\n");
        return 5;
    }

    chdir_result = chdir(HOME_DIR);
    printf("linux-wine-w6: chdir %s result=%d errno=%d\n",
           HOME_DIR, chdir_result, chdir_result ? errno : 0);
    fflush(stdout);

    status = run_program("i386 GUI probe", WINE_LOADER, probe_argv);
    printf("linux-wine-w6: i386 GUI probe exit status %d\n", status);
    fflush(stdout);
    marker_ok = check_marker();
    (void)run_program("wineserver -k", WINESERVER, server_argv);

    if (status == 0 && marker_ok)
        marker("linux-wine-w6: W6 GUI probe PASS marker=1\n");
    else {
        printf("linux-wine-w6: W6 GUI probe FAILED status=%d marker=%d\n",
               status, marker_ok);
        fflush(stdout);
    }
    return status == 0 && marker_ok ? 0 : 1;
}
