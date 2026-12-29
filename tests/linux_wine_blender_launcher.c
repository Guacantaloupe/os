/*
 * Linux-side OS launcher for the minimal Windows Blender start under Wine 11.0.
 *
 * Companion to linux_wine_gl_launcher.c: same /data volume, same EGL/virgl
 * environment, but it runs the official Windows blender.exe with --version to
 * prove that the PE, Wine's PE loader and the bundled runtime start. It does
 * not create a Blender window or a GPU context; use the GL launcher for WGL.
 *
 * This is test/staging evidence, not Windows Blender acceptance.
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
#define BLENDER_EXE "/data/blender-win/blender.exe"
#define HOME_DIR "/data/users/w3"
#define PREFIX HOME_DIR "/wineprefixes/wblender"
#define WAYLAND_SOCKET "/os-wayland-0"
#define WINE_RUNTIME "/data/wine-runtime"
#define RUNTIME_GL WINE_RUNTIME "/gl"
#define RUNTIME_LIB WINE_RUNTIME "/lib"
#define EGL_VENDOR WINE_RUNTIME "/egl_vendor.json"
#define FONTCONFIG_CONF "/data/system/fontconfig/fonts.conf"

static void marker(const char *text)
{
    size_t length = strlen(text);
    if (write(1, text, length) != (ssize_t)length) {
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

    printf("linux-wine-blender: running %s: %s\n", label, path);
    fflush(stdout);
    child = fork();
    if (child < 0) {
        printf("linux-wine-blender: fork failed for %s: %s\n", label, strerror(errno));
        fflush(stdout);
        return -1;
    }
    if (child == 0) {
        execv(path, argv);
        printf("linux-wine-blender: exec failed for %s: %s\n", path, strerror(errno));
        fflush(stdout);
        _exit(127);
    }
    if (waitpid(child, &status, 0) != child) {
        printf("linux-wine-blender: waitpid failed for %s: %s\n", label, strerror(errno));
        fflush(stdout);
        return -1;
    }
    if (WIFEXITED(status)) {
        printf("linux-wine-blender: %s exit status %d\n", label, WEXITSTATUS(status));
        fflush(stdout);
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        printf("linux-wine-blender: %s killed by signal %d\n", label, WTERMSIG(status));
        fflush(stdout);
        return 128 + WTERMSIG(status);
    }
    printf("linux-wine-blender: %s raw status %d\n", label, status);
    fflush(stdout);
    return -1;
}

static void set_env(const char *name, const char *value)
{
    if (setenv(name, value, 1) != 0) {
        printf("linux-wine-blender: setenv %s failed: %s\n", name, strerror(errno));
        fflush(stdout);
    }
}

static void wait_for_wayland_socket(void)
{
    int attempt;
    for (attempt = 0; attempt < 100; ++attempt) {
        struct stat info;
        if (lstat(WAYLAND_SOCKET, &info) == 0 && S_ISSOCK(info.st_mode)) {
            printf("linux-wine-blender: wayland-socket ready after %d ms\n", attempt * 100);
            fflush(stdout);
            return;
        }
        usleep(100000U);
    }
    marker("linux-wine-blender: wayland-socket not visible after 10000 ms; continuing\n");
}

int main(int argc, char **argv)
{
    char *boot_argv[] = { (char *)WINEBOOT, "--init", NULL };
    char *blender_argv[] = { (char *)WINE_LOADER, (char *)BLENDER_EXE, "--version", NULL };
    char *server_argv[] = { (char *)WINESERVER, "-k", NULL };
    struct stat info;
    int boot_needed;
    int boot_status = 0;
    int status;

    (void)argc;
    (void)argv;

    marker("linux-wine-blender: launcher start\n");
    wait_for_wayland_socket();
    if (make_dir("/tmp", 0700) != 0 ||
        make_dir(HOME_DIR, 0755) != 0 ||
        make_dir(HOME_DIR "/wineprefixes", 0755) != 0 ||
        make_dir(PREFIX, 0700) != 0 ||
        make_dir(HOME_DIR "/tmp", 0700) != 0 ||
        make_dir(HOME_DIR "/run", 0700) != 0 ||
        make_dir(HOME_DIR "/fontcache", 0700) != 0) {
        printf("linux-wine-blender: prefix setup failed: %s\n", strerror(errno));
        fflush(stdout);
        marker("linux-wine-blender: WINE_BLENDER_MIN FAILED stage=setup\n");
        return 2;
    }
    if (stat(BLENDER_EXE, &info) != 0 || !S_ISREG(info.st_mode)) {
        printf("linux-wine-blender: missing %s errno=%d\n", BLENDER_EXE, errno);
        fflush(stdout);
        marker("linux-wine-blender: WINE_BLENDER_MIN FAILED stage=missing-exe\n");
        return 2;
    }
    printf("linux-wine-blender: blender.exe bytes=%lld\n", (long long)info.st_size);
    fflush(stdout);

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
    printf("linux-wine-blender: env WAYLAND_DISPLAY=%s LD_LIBRARY_PATH=%s:%s "
           "__EGL_VENDOR_LIBRARY_FILENAMES=%s MESA_LOADER_DRIVER_OVERRIDE=%s\n",
           WAYLAND_SOCKET, RUNTIME_GL, RUNTIME_LIB, EGL_VENDOR,
           getenv("MESA_LOADER_DRIVER_OVERRIDE") ? getenv("MESA_LOADER_DRIVER_OVERRIDE") : "");
    fflush(stdout);

    boot_needed = (stat(PREFIX "/system.reg", &info) != 0);
    if (boot_needed) {
        printf("linux-wine-blender: prefix has no system.reg; running wineboot --init\n");
        fflush(stdout);
        boot_status = run_program("wineboot --init", WINEBOOT, boot_argv);
    } else {
        printf("linux-wine-blender: prefix system.reg exists; skipping wineboot --init\n");
        fflush(stdout);
    }
    printf("linux-wine-blender: wineboot status %d (needed=%d)\n", boot_status, boot_needed);
    fflush(stdout);

    (void)chdir(HOME_DIR);
    status = run_program("Windows Blender --version", WINE_LOADER, blender_argv);
    printf("linux-wine-blender: blender --version exit status %d\n", status);
    fflush(stdout);
    (void)run_program("wineserver -k", WINESERVER, server_argv);

    if (status == 0) {
        marker("linux-wine-blender: WINE_BLENDER_MIN PASS\n");
        return 0;
    }
    printf("linux-wine-blender: WINE_BLENDER_MIN FAILED status=%d\n", status);
    fflush(stdout);
    marker("linux-wine-blender: WINE_BLENDER_MIN FAILED\n");
    return 1;
}
