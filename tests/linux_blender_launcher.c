/*
 * Linux-side launcher for the B3 Blender GPU headless proof.
 *
 * This static glibc ELF is booted as the linux:smoke module. It runs the
 * unmodified official Blender 5.2.6 archive from /data/blender in background
 * mode and asks Blender's Python to report the GPU backend, renderer and
 * version. The Blender tree and the host-selected glibc runtime DSOs live on
 * the /data image; the base glibc loader/libc remain boot modules.
 *
 * This is a compatibility-gate harness, not a claim that the OS provides a
 * complete Blender runtime or a Blender window yet.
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

#define BLENDER_ROOT "/data/blender"
#define BLENDER_EXE BLENDER_ROOT "/blender"
#define BLENDER_LIB BLENDER_ROOT "/lib"
#define PROBE "/data/tests/blender_gpu_probe.py"
#define HOME_DIR "/data/users/blender"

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

static void set_env(const char *name, const char *value)
{
    if (setenv(name, value, 1) != 0) {
        printf("linux-blender: setenv %s failed: %s\n", name, strerror(errno));
        fflush(stdout);
    }
    printf("linux-blender: env %s=%s\n", name, value);
    fflush(stdout);
}

int main(int argc, char **argv)
{
    pid_t child;
    int status = 0;

    (void)argc;
    (void)argv;

    marker("linux-blender: launcher start\n");

    if (make_dir("/tmp", 0700) != 0 ||
        make_dir("/data/users", 0755) != 0 ||
        make_dir(HOME_DIR, 0755) != 0 ||
        make_dir(HOME_DIR "/config", 0700) != 0 ||
        make_dir(HOME_DIR "/cache", 0700) != 0 ||
        make_dir(HOME_DIR "/tmp", 0700) != 0) {
        printf("linux-blender: home setup failed: %s\n", strerror(errno));
        marker("linux-blender: FAILED home setup\n");
        return 2;
    }

    set_env("HOME", HOME_DIR);
    set_env("USER", "blender");
    set_env("TMPDIR", "/tmp");
    set_env("XDG_CONFIG_HOME", HOME_DIR "/config");
    set_env("XDG_CACHE_HOME", HOME_DIR "/cache");
    set_env("PYTHONUNBUFFERED", "1");
    set_env("EGL_PLATFORM", "surfaceless");
    set_env("MESA_LOADER_DRIVER_OVERRIDE", "virtio_gpu");
    set_env("LD_LIBRARY_PATH", BLENDER_LIB);
    set_env("LIBGL_DRIVERS_PATH", BLENDER_LIB "/dri");
    set_env("__EGL_VENDOR_LIBRARY_FILENAMES",
            BLENDER_ROOT "/egl_vendor.json");
    set_env("EGL_VENDOR_LIBRARY_FILENAMES",
            BLENDER_ROOT "/egl_vendor.json");
#ifdef BLENDER_FORCE_GL43
    /* Diagnostic bring-up only: the available WSL/QEMU host gives the guest
     * 13 vertex uniform blocks, while GL 4.3 requires 14. This override must
     * not be used for a conformance claim. */
    set_env("MESA_GL_VERSION_OVERRIDE", "4.3FC");
#endif
    unsetenv("DISPLAY");
    unsetenv("WAYLAND_DISPLAY");

    printf("linux-blender: launching %s\n", BLENDER_EXE);
    fflush(stdout);
    child = fork();
    if (child < 0) {
        printf("linux-blender: fork failed: %s\n", strerror(errno));
        marker("linux-blender: FAILED fork\n");
        return 3;
    }
    if (child == 0) {
        char *blender_argv[] = {
            (char *)"blender",
            (char *)"--background",
            (char *)"--factory-startup",
            (char *)"--debug",
            (char *)"--debug-gpu",
            (char *)"--gpu-backend", (char *)"opengl",
            (char *)"--python", (char *)PROBE,
            NULL
        };
        execv(BLENDER_EXE, blender_argv);
        printf("linux-blender: exec failed: %s\n", strerror(errno));
        fflush(stdout);
        _exit(127);
    }
    if (waitpid(child, &status, 0) != child) {
        printf("linux-blender: waitpid failed: %s\n", strerror(errno));
        marker("linux-blender: FAILED waitpid\n");
        return 4;
    }
    if (WIFEXITED(status)) {
        printf("linux-blender: Blender exit status %d\n", WEXITSTATUS(status));
        fflush(stdout);
        if (WEXITSTATUS(status) == 0)
            marker("linux-blender: blender-headless PASS\n");
        else
            marker("linux-blender: blender-headless FAILED\n");
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        printf("linux-blender: Blender killed by signal %d\n", WTERMSIG(status));
        fflush(stdout);
        marker("linux-blender: blender-headless FAILED\n");
        return 128 + WTERMSIG(status);
    }
    printf("linux-blender: raw status %d\n", status);
    marker("linux-blender: blender-headless FAILED\n");
    return 5;
}
