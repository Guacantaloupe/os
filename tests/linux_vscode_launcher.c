/*
 * Linux-side launcher for Visual Studio Code 1.151.1 on the OS Wayland stack.
 *
 * This static glibc ELF is booted as the linux:smoke module by the OS.  It runs
 * the unmodified official VSCode-linux-x64 tree from /data/vscode/app.  The
 * data image is independent of the Krita/Blender/VLC data image and also
 * carries an Ubuntu 24.04 system DSO closure under /data/linux-runtime.
 *
 * Two variants are built:
 *   VSCODE_VERSION_ONLY  ELECTRON_RUN_AS_NODE=1 code <cli.js> --version
 *   VSCODE_GUI           code --no-sandbox --ozone-platform=wayland ...
 *
 * The GUI default is software compositing (--disable-gpu).  VSCODE_GPU=1
 * omits --disable-gpu; it uses the bundled ANGLE/Mesa paths and is a separate
 * hardware check.  VSCODE_OPEN_FILE overrides the file passed to VS Code;
 * VSCODE_NO_FILE=1 launches without a file.
 *
 * The OS has no seccomp, user namespaces, setuid semantics or UID model, so
 * --no-sandbox is mandatory and the chrome-sandbox helper is never used.
 */
#define _GNU_SOURCE

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define VSCODE_ROOT "/data/vscode"
#define VSCODE_APP VSCODE_ROOT "/app"
#define VSCODE_EXE VSCODE_APP "/code"
#define VSCODE_CLI VSCODE_APP "/resources/app/out/cli.js"
#define RUNTIME "/data/linux-runtime"
#define HOME_DIR "/data/users/vscode"
#define DEFAULT_OPEN_FILE HOME_DIR "/work/hello.txt"
#define WAYLAND_SOCKET "/os-wayland-0"

static const char *wayland_socket_path(void)
{
    const char *override = getenv("VSCODE_WAYLAND_SOCKET");
    return (override != NULL && override[0] != '\0') ? override
                                                     : WAYLAND_SOCKET;
}

static void marker(const char *text)
{
    size_t length = strlen(text);
    if (write(1, text, length) != (ssize_t)length) {
        /* Serial output is the only diagnostic path if it is broken. */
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

#if defined(VSCODE_GUI)
static int wait_for_path(const char *path, unsigned attempts)
{
    for (unsigned i = 0; i < attempts; ++i) {
        struct stat info;
        if (stat(path, &info) == 0) return 0;
        usleep(250000);
    }
    return -1;
}
#endif

static int regular_file(const char *path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

static void set_env(const char *name, const char *value)
{
    if (setenv(name, value, 1) != 0) {
        printf("linux-vscode: setenv %s failed: %s\n", name, strerror(errno));
        fflush(stdout);
    }
    printf("linux-vscode: env %s=%s\n", name, value);
    fflush(stdout);
}

#if defined(VSCODE_GUI)
static int env_flag(const char *name)
{
    const char *value = getenv(name);
    return value != NULL && value[0] != '\0' && strcmp(value, "0") != 0;
}

/* VS Code creates <user-data-dir>/logs/<timestamp>/window1 for a real window.
 * Polling that tree provides a guest-side window-created marker before the
 * renderer has finished painting; the QMP wrapper still confirms the pixels. */
static int has_window_log(void)
{
    const char *logs_path = HOME_DIR "/data/logs";
    DIR *logs = opendir(logs_path);
    if (logs == NULL) return 0;
    struct dirent *entry;
    int found = 0;
    while ((entry = readdir(logs)) != NULL) {
        char run_path[512];
        if (entry->d_name[0] == '.') continue;
        if (snprintf(run_path, sizeof(run_path), "%s/%s",
                     logs_path, entry->d_name) >= (int)sizeof(run_path))
            continue;
        DIR *run = opendir(run_path);
        if (run == NULL) continue;
        struct dirent *child;
        while ((child = readdir(run)) != NULL) {
            if (strncmp(child->d_name, "window", 6) == 0) {
                found = 1;
                break;
            }
        }
        closedir(run);
        if (found) break;
    }
    closedir(logs);
    return found;
}
#endif

static int preflight(void)
{
    static const char *const required[] = {
        VSCODE_EXE,
        VSCODE_CLI,
        RUNTIME "/lib/libgtk-3.so.0",
        RUNTIME "/lib/libnss3.so",
        RUNTIME "/lib/libgdk_pixbuf-2.0.so.0",
        RUNTIME "/fonts/fonts.conf",
        RUNTIME "/share/xkb/rules/evdev",
        RUNTIME "/lib/gdk-pixbuf-2.0/2.10.0/loaders.cache",
    };
    int failed = 0;
    for (size_t i = 0; i < sizeof(required) / sizeof(required[0]); ++i) {
        if (!regular_file(required[i])) {
            printf("linux-vscode: preflight missing %s\n", required[i]);
            fflush(stdout);
            failed = 1;
        }
    }
    if (failed) {
        marker("linux-vscode: preflight FAILED\n");
        return -1;
    }
    marker("linux-vscode: preflight PASS\n");
    return 0;
}

static void set_common_environment(void)
{
    set_env("HOME", HOME_DIR);
    set_env("USER", "vscode");
    set_env("LOGNAME", "vscode");
    set_env("TMPDIR", HOME_DIR "/tmp");
    set_env("XDG_CONFIG_HOME", HOME_DIR "/config");
    set_env("XDG_CACHE_HOME", HOME_DIR "/cache");
    set_env("XDG_DATA_HOME", HOME_DIR "/share");
    set_env("XDG_RUNTIME_DIR", HOME_DIR "/run");
    set_env("XDG_DATA_DIRS", RUNTIME "/share:" VSCODE_APP);
    set_env("PATH", VSCODE_APP ":" VSCODE_APP "/bin:/usr/bin:/bin");
    set_env("LANG", "C.UTF-8");
    set_env("LC_ALL", "C.UTF-8");
    set_env("LOCPATH", RUNTIME "/locale");
    set_env("FONTCONFIG_FILE", RUNTIME "/fonts/fonts.conf");
    set_env("FONTCONFIG_PATH", RUNTIME "/fonts");
    set_env("XKB_CONFIG_ROOT", RUNTIME "/share/xkb");
    set_env("GDK_PIXBUF_MODULE_FILE",
            RUNTIME "/lib/gdk-pixbuf-2.0/2.10.0/loaders.cache");
    set_env("GTK_IM_MODULE_FILE",
            RUNTIME "/lib/gtk-3.0/3.0.0/immodules.cache");
    set_env("GIO_EXTRA_MODULES", RUNTIME "/lib/gio/modules");
    set_env("GSETTINGS_SCHEMA_DIR", RUNTIME "/share/glib-2.0/schemas");
    set_env("SSL_CERT_FILE", RUNTIME "/etc/ssl/certs/ca-certificates.crt");
    set_env("LD_LIBRARY_PATH",
            RUNTIME "/mesa:" RUNTIME "/lib:" RUNTIME "/lib/nss:" VSCODE_APP);
    set_env("EGL_PLATFORM", "wayland");
    set_env("__EGL_VENDOR_LIBRARY_FILENAMES",
            RUNTIME "/mesa/egl_vendor.json");
    set_env("EGL_VENDOR_LIBRARY_FILENAMES",
            RUNTIME "/mesa/egl_vendor.json");
    set_env("LIBGL_DRIVERS_PATH", RUNTIME "/mesa/dri");
    set_env("GBM_BACKENDS_PATH", RUNTIME "/mesa/gbm");
    set_env("MESA_LOADER_DRIVER_OVERRIDE", "virtio_gpu");
    set_env("GDK_BACKEND", "wayland");
    set_env("WAYLAND_DISPLAY", wayland_socket_path());
    set_env("ELECTRON_OZONE_PLATFORM_HINT", "wayland");
    unsetenv("DISPLAY");
    unsetenv("VSCODE_IPC_HOOK_CLI");
    unsetenv("ELECTRON_RUN_AS_NODE");
}

int main(int argc, char **argv)
{
    pid_t child;
    int status = 0;
    pid_t waited;

    (void)argc;
    (void)argv;

    marker("linux-vscode: launcher start\n");
#if defined(VSCODE_VERSION_ONLY)
    marker("linux-vscode: mode version\n");
#elif defined(VSCODE_GUI)
    marker("linux-vscode: mode gui\n");
#else
#error "build the launcher with VSCODE_VERSION_ONLY or VSCODE_GUI"
#endif

    if (make_dir("/tmp", 0700) != 0 ||
        make_dir("/data/users", 0755) != 0 ||
        make_dir(HOME_DIR, 0755) != 0 ||
        make_dir(HOME_DIR "/config", 0700) != 0 ||
        make_dir(HOME_DIR "/cache", 0700) != 0 ||
        make_dir(HOME_DIR "/share", 0700) != 0 ||
        make_dir(HOME_DIR "/data", 0700) != 0 ||
        make_dir(HOME_DIR "/extensions", 0700) != 0 ||
        make_dir(HOME_DIR "/run", 0700) != 0 ||
        make_dir(HOME_DIR "/tmp", 0700) != 0 ||
        make_dir(HOME_DIR "/work", 0700) != 0) {
        printf("linux-vscode: home setup failed: %s\n", strerror(errno));
        fflush(stdout);
        marker("linux-vscode: FAILED home setup\n");
        return 2;
    }
    (void)chmod(HOME_DIR "/run", 0700);

    set_common_environment();
    if (preflight() != 0) return 5;

#if defined(VSCODE_VERSION_ONLY)
    set_env("ELECTRON_RUN_AS_NODE", "1");
    set_env("ELECTRON_ENABLE_LOGGING", "1");
    set_env("ELECTRON_ENABLE_STACK_DUMPING", "1");
    /* The OS has no io_uring_setup/enter. libuv can run its epoll fallback,
     * but Node 24's bundled libuv still probes io_uring; make that explicit
     * for the first OS gate. */
    set_env("UV_USE_IO_URING", "0");
    set_env("LD_PRELOAD", RUNTIME "/lib/libabortprobe.so");
    printf("linux-vscode: launching %s %s --version\n",
           VSCODE_EXE, VSCODE_CLI);
    fflush(stdout);
    child = fork();
    if (child < 0) {
        printf("linux-vscode: fork failed: %s\n", strerror(errno));
        marker("linux-vscode: FAILED fork\n");
        return 3;
    }
    if (child == 0) {
        char *args[] = {
            (char *)"code",
            (char *)VSCODE_CLI,
            (char *)"--version",
            NULL,
        };
        /* The OS boot process may leave stderr unconnected on serial. */
        (void)dup2(STDOUT_FILENO, STDERR_FILENO);
        if (chdir(HOME_DIR) != 0) _exit(126);
        execv(VSCODE_EXE, args);
        printf("linux-vscode: exec failed: %s\n", strerror(errno));
        fflush(stdout);
        _exit(127);
    }
    waited = waitpid(child, &status, 0);
    if (waited != child) {
        printf("linux-vscode: waitpid failed: %s\n", strerror(errno));
        marker("linux-vscode: FAILED waitpid\n");
        return 4;
    }
    if (WIFEXITED(status)) {
        printf("linux-vscode: code --version exit status %d\n",
               WEXITSTATUS(status));
        fflush(stdout);
        if (WEXITSTATUS(status) == 0)
            marker("linux-vscode: code-version PASS\n");
        else
            marker("linux-vscode: code-version FAILED\n");
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        printf("linux-vscode: code --version killed by signal %d\n",
               WTERMSIG(status));
        fflush(stdout);
        marker("linux-vscode: code-version FAILED\n");
        return 128 + WTERMSIG(status);
    }
    marker("linux-vscode: code-version FAILED\n");
    return 5;
#else
    {
        /* The OS has no io_uring_setup/enter; use libuv's epoll fallback,
         * matching the successful version-gate configuration. */
        set_env("UV_USE_IO_URING", "0");
        /* Prefer the Electron-bundled EGL/GLES closure over the staged
         * system Mesa.  The staged virtio_gpu Mesa driver leads Chromium's
         * startup DRM probe into DRM_IOCTL_VIRTGPU_GET_CAPS, which waits on
         * the OS render endpoint; the host has no /dev/dri and falls back
         * before that ioctl.  Keep runtime libgbm available but do not force
         * Mesa's virtio_gpu DRI/EGL vendor. */
        set_env("LD_LIBRARY_PATH",
                VSCODE_APP ":" RUNTIME "/lib:" RUNTIME "/lib/nss:"
                RUNTIME "/mesa");
        unsetenv("EGL_PLATFORM");
        unsetenv("__EGL_VENDOR_LIBRARY_FILENAMES");
        unsetenv("EGL_VENDOR_LIBRARY_FILENAMES");
        unsetenv("MESA_LOADER_DRIVER_OVERRIDE");
        /* Keep LIBGL_DRIVERS_PATH/GBM_BACKENDS_PATH from the common
         * environment: the Electron/GBM startup path requires a usable GBM
         * backend (the host falls back through its system Mesa swrast). */
        set_env("ELECTRON_ENABLE_LOGGING", "1");
        set_env("ELECTRON_ENABLE_STACK_DUMPING", "1");
        set_env("LD_PRELOAD", RUNTIME "/lib/libabortprobe.so");
        int software = !env_flag("VSCODE_GPU");
        const char *open_file = getenv("VSCODE_OPEN_FILE");
        char *args[40];
        int n = 0;

        if (env_flag("VSCODE_NO_FILE")) open_file = NULL;
        if (open_file == NULL && !env_flag("VSCODE_NO_FILE"))
            open_file = DEFAULT_OPEN_FILE;

        printf("linux-vscode: GUI waiting for %s\n", wayland_socket_path());
        fflush(stdout);
        if (wait_for_path(wayland_socket_path(), 480) != 0) {
            marker("linux-vscode: FAILED wayland socket\n");
            return 6;
        }
        marker("linux-vscode: GUI wayland socket ready\n");
        if (software)
            marker("linux-vscode: GUI software GPU (--disable-gpu)\n");
        else
            marker("linux-vscode: GUI hardware GPU (VSCODE_GPU=1)\n");

        args[n++] = (char *)"code";
        args[n++] = (char *)"--enable-logging=stderr";
        args[n++] = (char *)"--no-sandbox";
        args[n++] = (char *)"--disable-dev-shm-usage";
        args[n++] = (char *)"--ozone-platform=wayland";
        args[n++] = (char *)"--password-store=basic";
        args[n++] = (char *)"--skip-welcome";
        args[n++] = (char *)"--skip-release-notes";
        args[n++] = (char *)"--disable-updates";
        args[n++] = (char *)"--disable-telemetry";
        args[n++] = (char *)"--disable-workspace-trust";
        args[n++] = (char *)"--new-window";
        args[n++] = (char *)"--user-data-dir=" HOME_DIR "/data";
        args[n++] = (char *)"--extensions-dir=" HOME_DIR "/extensions";
        if (software) args[n++] = (char *)"--disable-gpu";
        if (open_file) {
            args[n++] = (char *)open_file;
            printf("linux-vscode: GUI open file %s\n", open_file);
        } else {
            marker("linux-vscode: GUI no file argument\n");
        }
        args[n] = NULL;
        fflush(stdout);

        printf("linux-vscode: launching %s\n", VSCODE_EXE);
        fflush(stdout);
        child = fork();
        if (child < 0) {
            printf("linux-vscode: fork failed: %s\n", strerror(errno));
            marker("linux-vscode: FAILED fork\n");
            return 3;
        }
        if (child == 0) {
            (void)dup2(STDOUT_FILENO, STDERR_FILENO);
            if (chdir(HOME_DIR) != 0) {
                printf("linux-vscode: chdir home failed: %s\n",
                       strerror(errno));
                fflush(stdout);
                _exit(126);
            }
            execv(VSCODE_EXE, args);
            printf("linux-vscode: exec failed: %s\n", strerror(errno));
            fflush(stdout);
            _exit(127);
        }
        {
            int window_logged = 0;
            unsigned int trace_ticks = 0;
            for (;;) {
                waited = waitpid(child, &status, WNOHANG);
                if (waited == child) break;
                if (waited < 0) {
                    if (errno == EINTR) continue;
                    break;
                }
                if (!window_logged && has_window_log()) {
                    window_logged = 1;
                    marker("linux-vscode: GUI window log ready\n");
                }
                usleep(500000);
                ++trace_ticks;
                if (trace_ticks % 30U == 0U) {
                    marker("linux-vscode: per-cpu trace sample\n");
                    (void)syscall(500);
                }
                if (trace_ticks % 120U == 0U) {
                    marker("linux-vscode: all-thread trace sample\n");
                    (void)syscall(501);
                }
            }
        }
        if (waited != child) {
            printf("linux-vscode: waitpid failed: %s\n", strerror(errno));
            marker("linux-vscode: FAILED waitpid\n");
            return 4;
        }
        if (WIFEXITED(status)) {
            printf("linux-vscode: GUI exit status %d\n",
                   WEXITSTATUS(status));
            fflush(stdout);
            if (WEXITSTATUS(status) == 0)
                marker("linux-vscode: vs-code-gui-exit PASS\n");
            else
                marker("linux-vscode: vs-code-gui-exit FAILED\n");
            return WEXITSTATUS(status);
        }
        if (WIFSIGNALED(status)) {
            printf("linux-vscode: GUI killed by signal %d\n",
                   WTERMSIG(status));
            fflush(stdout);
            marker("linux-vscode: vs-code-gui-exit FAILED\n");
            return 128 + WTERMSIG(status);
        }
        marker("linux-vscode: vs-code-gui-exit FAILED\n");
        return 5;
    }
#endif
}
