/*
 * Linux-side origin for the OS Wine Wayland GUI proof (W4 track).
 *
 * This static glibc ELF is booted as the linux:smoke module. It prepares a
 * per-user 64-bit Wine prefix on /data, points Wine at the OS compositor's
 * /os-wayland-0 socket, runs the unmodified win32-gui-x86_64.exe probe through
 * the GUI-capable Wine 11.0 loader, verifies the probe's marker file, and asks
 * wineserver to exit. Every step prints a stable marker to the serial console.
 *
 * This is a compatibility-gate harness, not a Wine runtime or SteamSetup claim.
 * It does not patch or unpack SteamSetup.
 */
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define WINE_ROOT "/data/system/wine/11.0"
#define WINE_LOADER WINE_ROOT "/bin/wine"
#define WINEBOOT WINE_ROOT "/bin/wineboot"
#define WINESERVER WINE_ROOT "/bin/wineserver"
#define PROBE "/data/tests/wine-gui-x86_64.exe"
#define PREFIX "/data/users/w3/wineprefixes/w4gui"
#define HOME_DIR "/data/users/w3"
#define WAYLAND_SOCKET "/os-wayland-0"
#define FONTCONFIG_CONF "/data/system/fontconfig/fonts.conf"
#define GUI_MARKER HOME_DIR "/wine-gui-test.marker"
#define GUI_MARKER_TEXT "wine wow64 gui test PASS"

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

static int run_program(const char *label, const char *path, char *const argv[])
{
    pid_t child;
    int status = 0;

    printf("linux-wine-gui: running %s: %s\n", label, path);
    fflush(stdout);
    child = fork();
    if (child < 0) {
        printf("linux-wine-gui: fork failed for %s: %s\n", label, strerror(errno));
        fflush(stdout);
        return -1;
    }
    if (child == 0) {
        execv(path, argv);
        printf("linux-wine-gui: exec failed for %s: %s\n", path, strerror(errno));
        fflush(stdout);
        _exit(127);
    }
    if (waitpid(child, &status, 0) != child) {
        printf("linux-wine-gui: waitpid failed for %s: %s\n", label, strerror(errno));
        fflush(stdout);
        return -1;
    }
    if (WIFEXITED(status)) {
        printf("linux-wine-gui: %s exit status %d\n", label, WEXITSTATUS(status));
        fflush(stdout);
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        printf("linux-wine-gui: %s killed by signal %d\n", label, WTERMSIG(status));
        fflush(stdout);
        return 128 + WTERMSIG(status);
    }
    printf("linux-wine-gui: %s ended with raw status %d\n", label, status);
    fflush(stdout);
    return -1;
}

static void set_env(const char *name, const char *value)
{
    if (setenv(name, value, 1) != 0) {
        printf("linux-wine-gui: setenv %s failed: %s\n", name, strerror(errno));
        fflush(stdout);
    }
}

static void report_wayland_socket(void)
{
    struct stat info;
    if (lstat(WAYLAND_SOCKET, &info) != 0) {
        printf("linux-wine-gui: wayland-socket %s lstat=-1 errno=%d\n",
               WAYLAND_SOCKET, errno);
    } else {
        printf("linux-wine-gui: wayland-socket %s mode=%06o is_socket=%d\n",
               WAYLAND_SOCKET, (unsigned int)(info.st_mode & 0177777U),
               S_ISSOCK(info.st_mode) ? 1 : 0);
    }
    fflush(stdout);
}

/* The kernel can start linux:smoke just before the Wayland server binds the
 * display socket. Wait briefly for the pathname node, but never treat one
 * lstat failure as a gate: older kernels keep AF_UNIX names in memory only
 * and connect() still works. */
static void wait_for_wayland_socket(void)
{
    int attempt;
    for (attempt = 0; attempt < 100; ++attempt) {
        struct stat info;
        if (lstat(WAYLAND_SOCKET, &info) == 0 && S_ISSOCK(info.st_mode)) {
            if (attempt > 0) {
                printf("linux-wine-gui: wayland-socket ready after %d ms\n",
                       attempt * 100);
                fflush(stdout);
            }
            report_wayland_socket();
            return;
        }
        usleep(100000U);
    }
    marker("linux-wine-gui: wayland-socket not visible after 10000 ms; continuing\n");
    report_wayland_socket();
}

static int check_marker(char *text, size_t capacity)
{
    int fd;
    ssize_t length;

    if (text && capacity) text[0] = 0;
    fd = open(GUI_MARKER, O_RDONLY);
    if (fd < 0) {
        printf("linux-wine-gui: marker %s open=-1 errno=%d\n",
               GUI_MARKER, errno);
        fflush(stdout);
        return 0;
    }
    length = read(fd, text, capacity - 1U);
    close(fd);
    if (length < 0) {
        printf("linux-wine-gui: marker read=-1 errno=%d\n", errno);
        fflush(stdout);
        return 0;
    }
    text[length] = 0;
    while (length > 0 && (text[length - 1] == '\n' || text[length - 1] == '\r'))
        text[--length] = 0;
    printf("linux-wine-gui: marker %s text=\"%s\"\n", GUI_MARKER, text);
    fflush(stdout);
    return strcmp(text, GUI_MARKER_TEXT) == 0;
}

int main(int argc, char **argv)
{
    int boot_status;
    int probe_status;
    int marker_ok;
    int chdir_result;
    char marker_text[128];
    char *boot_argv[] = { (char *)WINEBOOT, "--init", NULL };
    char *probe_argv[] = { (char *)WINE_LOADER, (char *)PROBE, NULL };
    char *server_argv[] = { (char *)WINESERVER, "-k", NULL };

    (void)argc;
    (void)argv;

    marker("linux-wine-gui: launcher start\n");

    wait_for_wayland_socket();
    if (make_dir("/tmp", 0700) != 0 ||
        make_dir("/data/users", 0755) != 0 ||
        make_dir(HOME_DIR, 0755) != 0 ||
        make_dir(HOME_DIR "/wineprefixes", 0755) != 0 ||
        make_dir(PREFIX, 0700) != 0 ||
        make_dir(HOME_DIR "/tmp", 0700) != 0 ||
        make_dir(HOME_DIR "/run", 0700) != 0 ||
        make_dir(HOME_DIR "/fontcache", 0700) != 0) {
        printf("linux-wine-gui: prefix setup failed: %s\n", strerror(errno));
        fflush(stdout);
        marker("linux-wine-gui: W4 GUI probe FAILED\n");
        return 2;
    }
    marker("linux-wine-gui: prefix directories ready\n");

    set_env("HOME", HOME_DIR);
    set_env("USER", "w3");
    set_env("PATH", WINE_ROOT "/bin:/bin");
    set_env("WINEARCH", "wow64");
    set_env("WINEPREFIX", PREFIX);
    set_env("WINESERVER", WINESERVER);
    set_env("WINEDLLPATH", WINE_ROOT "/lib/wine");
#if defined(W4_WINE_DEBUG_LEVEL) && W4_WINE_DEBUG_LEVEL
    /* Diagnostic build: leave WINEDEBUG at Wine's default so the Wayland
     * driver and loader diagnostics reach the serial log. */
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

    boot_status = run_program("wineboot --init", WINEBOOT, boot_argv);
    printf("linux-wine-gui: wineboot --init exit status %d\n", boot_status);
    fflush(stdout);

    chdir_result = chdir(HOME_DIR);
    printf("linux-wine-gui: chdir %s result=%d errno=%d\n",
           HOME_DIR, chdir_result, chdir_result ? errno : 0);
    fflush(stdout);

    probe_status = run_program("x86_64 GUI probe", WINE_LOADER, probe_argv);
    printf("linux-wine-gui: x86_64 GUI probe exit status %d\n", probe_status);
    fflush(stdout);

    marker_ok = check_marker(marker_text, sizeof(marker_text));
    (void)run_program("wineserver -k", WINESERVER, server_argv);

    if (probe_status == 0 && marker_ok) {
        marker("linux-wine-gui: W4 GUI probe exit 0\n");
        return 0;
    }
    printf("linux-wine-gui: W4 GUI probe FAILED status=%d marker=%d\n",
           probe_status, marker_ok);
    fflush(stdout);
    return 1;
}
