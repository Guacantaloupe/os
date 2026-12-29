/*
 * Linux-side OS launcher for the Windows Blender / Wine OpenGL gate.
 *
 * Booted as the OS linux:smoke module. It uses a self-contained /data volume:
 *   /data/system/wine/11.0                 pinned Wine 11.0 + GL overlay
 *   /data/wine-runtime/gl                  OS-source glibc Mesa + virgl
 *   /data/wine-runtime/lib                 Wine Wayland/font closure DSOs
 *   /data/tests/wine-gl-x86_64.exe         WGL/OpenGL PE probe
 *   /data/users/w3/wineprefixes/wblender   prefix (optionally prewarmed)
 *
 * It sets the EGL/virgl environment used by the Linux Blender launcher, runs
 * Wine's wineboot only if the prefix has no system.reg, then runs the WGL
 * probe and reads /data/users/w3/wine-gl-test.marker. It prints the marker and
 * whether the probe got a core-profile 4.3 context. Exit 0 means the WGL probe
 * reported PASS; a legacy context still exits 0 and prints GL43=0.
 *
 * This is a test/staging harness, not a Windows Blender, W3/W4 or SteamSetup
 * acceptance result.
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
#include <unistd.h>

#define WINE_ROOT "/data/system/wine/11.0"
#define WINE_LOADER WINE_ROOT "/bin/wine"
#define WINEBOOT WINE_ROOT "/bin/wineboot"
#define WINESERVER WINE_ROOT "/bin/wineserver"
#define GL_PROBE "/data/tests/wine-gl-x86_64.exe"
#define HOME_DIR "/data/users/w3"
#define PREFIX HOME_DIR "/wineprefixes/wblender"
#define WAYLAND_SOCKET "/os-wayland-0"
#define WINE_RUNTIME "/data/wine-runtime"
#define RUNTIME_GL WINE_RUNTIME "/gl"
#define RUNTIME_LIB WINE_RUNTIME "/lib"
#define EGL_VENDOR WINE_RUNTIME "/egl_vendor.json"
#define FONTCONFIG_CONF "/data/system/fontconfig/fonts.conf"
#define GL_MARKER HOME_DIR "/wine-gl-test.marker"
#define GL_FAILED HOME_DIR "/wine-gl-test.failed"
#define GL_MARKER_TEXT "wine opengl test PASS"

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

    printf("linux-wine-gl: running %s: %s\n", label, path);
    fflush(stdout);
    child = fork();
    if (child < 0) {
        printf("linux-wine-gl: fork failed for %s: %s\n", label, strerror(errno));
        fflush(stdout);
        return -1;
    }
    if (child == 0) {
        execv(path, argv);
        printf("linux-wine-gl: exec failed for %s: %s\n", path, strerror(errno));
        fflush(stdout);
        _exit(127);
    }
    if (waitpid(child, &status, 0) != child) {
        printf("linux-wine-gl: waitpid failed for %s: %s\n", label, strerror(errno));
        fflush(stdout);
        return -1;
    }
    if (WIFEXITED(status)) {
        printf("linux-wine-gl: %s exit status %d\n", label, WEXITSTATUS(status));
        fflush(stdout);
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        printf("linux-wine-gl: %s killed by signal %d\n", label, WTERMSIG(status));
        fflush(stdout);
        return 128 + WTERMSIG(status);
    }
    printf("linux-wine-gl: %s ended with raw status %d\n", label, status);
    fflush(stdout);
    return -1;
}

static void set_env(const char *name, const char *value)
{
    if (setenv(name, value, 1) != 0) {
        printf("linux-wine-gl: setenv %s failed: %s\n", name, strerror(errno));
        fflush(stdout);
    }
}

static void wait_for_wayland_socket(void)
{
    int attempt;
    for (attempt = 0; attempt < 100; ++attempt) {
        struct stat info;
        if (lstat(WAYLAND_SOCKET, &info) == 0 && S_ISSOCK(info.st_mode)) {
            printf("linux-wine-gl: wayland-socket ready after %d ms\n", attempt * 100);
            fflush(stdout);
            return;
        }
        usleep(100000U);
    }
    marker("linux-wine-gl: wayland-socket not visible after 10000 ms; continuing\n");
}

static int read_text(const char *path, char *text, size_t capacity)
{
    int fd;
    ssize_t length;

    if (text && capacity) text[0] = 0;
    fd = open(path, O_RDONLY);
    if (fd < 0) {
        printf("linux-wine-gl: %s open=-1 errno=%d\n", path, errno);
        fflush(stdout);
        return 0;
    }
    length = read(fd, text, capacity - 1U);
    close(fd);
    if (length < 0) {
        printf("linux-wine-gl: %s read=-1 errno=%d\n", path, errno);
        fflush(stdout);
        return 0;
    }
    text[length] = 0;
    return 1;
}

int main(int argc, char **argv)
{
    char marker_text[2048];
    char *boot_argv[] = { (char *)WINEBOOT, "--init", NULL };
    char *probe_argv[] = { (char *)WINE_LOADER, (char *)GL_PROBE, NULL };
    char *server_argv[] = { (char *)WINESERVER, "-k", NULL };
    struct stat prefix_info;
    int boot_needed;
    int boot_status = 0;
    int probe_status;
    int marker_ok = 0;
    int gl43 = 0;

    (void)argc;
    (void)argv;

    marker("linux-wine-gl: launcher start\n");

    wait_for_wayland_socket();
    if (make_dir("/tmp", 0700) != 0 ||
        make_dir("/data/users", 0755) != 0 ||
        make_dir(HOME_DIR, 0755) != 0 ||
        make_dir(HOME_DIR "/wineprefixes", 0755) != 0 ||
        make_dir(PREFIX, 0700) != 0 ||
        make_dir(HOME_DIR "/tmp", 0700) != 0 ||
        make_dir(HOME_DIR "/run", 0700) != 0 ||
        make_dir(HOME_DIR "/fontcache", 0700) != 0) {
        printf("linux-wine-gl: prefix setup failed: %s\n", strerror(errno));
        fflush(stdout);
        marker("linux-wine-gl: WINE_GL_PROBE FAILED stage=setup\n");
        return 2;
    }

    set_env("HOME", HOME_DIR);
    set_env("USER", "w3");
    set_env("PATH", WINE_ROOT "/bin:/bin");
    set_env("WINEARCH", "wow64");
    set_env("WINEPREFIX", PREFIX);
    set_env("WINESERVER", WINESERVER);
    set_env("WINEDLLPATH", WINE_ROOT "/lib/wine");
    set_env("WINEDEBUG", "-all");
    set_env("WINEDLLOVERRIDES", "mscoree,mshtml=");
    set_env("TMPDIR", HOME_DIR "/tmp");
    set_env("TMP", HOME_DIR "/tmp");
    set_env("TEMP", HOME_DIR "/tmp");
    set_env("XDG_RUNTIME_DIR", HOME_DIR "/run");
    set_env("WAYLAND_DISPLAY", WAYLAND_SOCKET);
    set_env("FONTCONFIG_FILE", FONTCONFIG_CONF);
    set_env("LD_LIBRARY_PATH", RUNTIME_GL ":" RUNTIME_LIB);
    set_env("LIBGL_DRIVERS_PATH", RUNTIME_GL "/dri");
    set_env("GBM_BACKENDS_PATH", RUNTIME_GL "/gbm");
    if (!getenv("MESA_LOADER_DRIVER_OVERRIDE") &&
        !getenv("WINE_HOST_TEST_NO_MESA_OVERRIDE"))
        set_env("MESA_LOADER_DRIVER_OVERRIDE", "virtio_gpu");
    set_env("EGL_PLATFORM", "wayland");
    set_env("__EGL_VENDOR_LIBRARY_FILENAMES", EGL_VENDOR);
    set_env("EGL_VENDOR_LIBRARY_FILENAMES", EGL_VENDOR);
    (void)unsetenv("DISPLAY");
    printf("linux-wine-gl: env WAYLAND_DISPLAY=%s LD_LIBRARY_PATH=%s:%s "
           "__EGL_VENDOR_LIBRARY_FILENAMES=%s MESA_LOADER_DRIVER_OVERRIDE=%s\n",
           WAYLAND_SOCKET, RUNTIME_GL, RUNTIME_LIB, EGL_VENDOR,
           getenv("MESA_LOADER_DRIVER_OVERRIDE") ? getenv("MESA_LOADER_DRIVER_OVERRIDE") : "");
    fflush(stdout);

    boot_needed = (stat(PREFIX "/system.reg", &prefix_info) != 0);
    if (boot_needed) {
        printf("linux-wine-gl: prefix has no system.reg; running wineboot --init\n");
        fflush(stdout);
        boot_status = run_program("wineboot --init", WINEBOOT, boot_argv);
    } else {
        printf("linux-wine-gl: prefix system.reg exists; skipping wineboot --init\n");
        fflush(stdout);
    }
    printf("linux-wine-gl: wineboot status %d (needed=%d)\n", boot_status, boot_needed);
    fflush(stdout);

    (void)chdir(HOME_DIR);
    (void)unlink(GL_MARKER);
    (void)unlink(GL_FAILED);
    probe_status = run_program("x86_64 WGL/OpenGL probe", WINE_LOADER, probe_argv);
    printf("linux-wine-gl: x86_64 WGL/OpenGL probe exit status %d\n", probe_status);
    fflush(stdout);

    if (read_text(GL_MARKER, marker_text, sizeof(marker_text))) {
        printf("linux-wine-gl: marker-begin\n%s\nlinux-wine-gl: marker-end\n", marker_text);
        marker_ok = (strncmp(marker_text, GL_MARKER_TEXT, strlen(GL_MARKER_TEXT)) == 0);
        gl43 = (strstr(marker_text, "CONTEXT=core43") != NULL);
        fflush(stdout);
    } else if (read_text(GL_FAILED, marker_text, sizeof(marker_text))) {
        printf("linux-wine-gl: failed-marker-begin\n%s\nlinux-wine-gl: failed-marker-end\n",
               marker_text);
        fflush(stdout);
    }

    (void)run_program("wineserver -k", WINESERVER, server_argv);

    if (probe_status == 0 && marker_ok) {
        printf("linux-wine-gl: GL43=%d\n", gl43);
        marker("linux-wine-gl: WINE_GL_PROBE PASS\n");
        return 0;
    }
    printf("linux-wine-gl: WINE_GL_PROBE FAILED status=%d marker=%d\n",
           probe_status, marker_ok);
    fflush(stdout);
    marker("linux-wine-gl: WINE_GL_PROBE FAILED\n");
    return 1;
}
