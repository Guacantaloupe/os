/*
 * Minimal Qt surface probe launcher for the OS Krita runtime.
 *
 * Booted as linux:smoke in an independent diagnostic ESP.  It writes the
 * embedded PyQt6 probe to /tmp and runs it through the staged Krita runtime's
 * kritarunner.  It does not touch Krita's renderer configuration and does not
 * modify the A2 default launcher.
 *
 * The probe explicitly opts into hardware Qt Quick/RHI with
 * QSG_RHI_BACKEND=opengl.  The plain QWidget, QQuickView and QOpenGLWidget
 * windows are separate top-level Wayland surfaces with distinct titles so the
 * compositor raw-dmabuf diagnostics can attribute each surface.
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

#include "krita_qt_surface_probe_py.h"

#define KRITA_ROOT "/data/krita"
#define KRITA_RUNNER KRITA_ROOT "/usr/bin/kritarunner"
#define KRITA_LIB KRITA_ROOT "/usr/lib"
#define SYSTEM_LIB "/data/blender/lib"
#define HOME_DIR "/data/users/krita"
#define WAYLAND_SOCKET "/os-wayland-0"
#define PROBE_DIR "/tmp/krita_qt_probe"
#define PROBE_SCRIPT PROBE_DIR "/krita_qt_surface_probe.py"
#define PROBE_HOLD_MS "60000"

static void marker(const char *text)
{
    size_t length = strlen(text);
    if (write(1, text, length) != (ssize_t)length) {
        /* Serial may be unavailable; nothing else to do. */
    }
}

static int make_dir(const char *path, mode_t mode)
{
    if (mkdir(path, mode) == 0) return 0;
    if (errno == EEXIST) {
        struct stat info;
        if (stat(path, &info) == 0 && S_ISDIR(info.st_mode)) return 0;
    }
    return -1;
}

static int wait_for_path(const char *path, unsigned attempts)
{
    for (unsigned i = 0; i < attempts; ++i) {
        struct stat info;
        if (stat(path, &info) == 0) return 0;
        usleep(250000);
    }
    return -1;
}

static void set_env(const char *name, const char *value)
{
    if (setenv(name, value, 1) != 0) {
        printf("linux-krita-qt-probe: setenv %s failed: %s\n", name,
               strerror(errno));
        fflush(stdout);
    }
    printf("linux-krita-qt-probe: env %s=%s\n", name, value);
    fflush(stdout);
}

static int write_probe_script(void)
{
    int descriptor;
    size_t offset = 0;

    descriptor = open(PROBE_SCRIPT, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (descriptor < 0) {
        printf("linux-krita-qt-probe: open %s failed: %s\n", PROBE_SCRIPT,
               strerror(errno));
        return -1;
    }
    while (offset < krita_qt_surface_probe_py_len) {
        ssize_t count = write(descriptor, krita_qt_surface_probe_py + offset,
                              krita_qt_surface_probe_py_len - offset);
        if (count < 0) {
            if (errno == EINTR) continue;
            printf("linux-krita-qt-probe: write %s failed: %s\n", PROBE_SCRIPT,
                   strerror(errno));
            close(descriptor);
            return -1;
        }
        offset += (size_t)count;
    }
    if (fsync(descriptor) != 0 || close(descriptor) != 0) {
        printf("linux-krita-qt-probe: finalize %s failed: %s\n", PROBE_SCRIPT,
               strerror(errno));
        return -1;
    }
    return 0;
}

int main(void)
{
    pid_t child;
    int status = 0;

    marker("linux-krita-qt-probe: launcher start\n");
    if (make_dir("/tmp", 0700) != 0 ||
        make_dir("/data/users", 0755) != 0 ||
        make_dir(HOME_DIR, 0755) != 0 ||
        make_dir(HOME_DIR "/config", 0700) != 0 ||
        make_dir(HOME_DIR "/cache", 0700) != 0 ||
        make_dir(HOME_DIR "/share", 0700) != 0 ||
        make_dir(HOME_DIR "/run", 0700) != 0 ||
        make_dir(HOME_DIR "/tmp", 0700) != 0 ||
        make_dir(PROBE_DIR, 0755) != 0) {
        printf("linux-krita-qt-probe: directory setup failed: %s\n",
               strerror(errno));
        marker("linux-krita-qt-probe: FAILED directory setup\n");
        return 2;
    }
    (void)chmod(HOME_DIR "/run", 0700);
    if (write_probe_script() != 0) {
        marker("linux-krita-qt-probe: FAILED write probe script\n");
        return 2;
    }

    set_env("HOME", HOME_DIR);
    set_env("USER", "krita");
    set_env("LOGNAME", "krita");
    set_env("TMPDIR", "/tmp");
    set_env("XDG_CONFIG_HOME", HOME_DIR "/config");
    set_env("XDG_CACHE_HOME", HOME_DIR "/cache");
    set_env("XDG_DATA_HOME", HOME_DIR "/share");
    set_env("XDG_RUNTIME_DIR", HOME_DIR "/run");
    set_env("XDG_DATA_DIRS", KRITA_ROOT "/usr/share:/data/blender/share");
    set_env("PATH", KRITA_ROOT "/usr/bin:/data/blender/bin:/usr/bin:/bin");
    set_env("LANG", "C.UTF-8");
    set_env("LC_ALL", "C.UTF-8");
    set_env("LOCPATH", "/data/locale");
    set_env("PYTHONHOME", KRITA_ROOT "/usr");
    set_env("PYTHONPATH", PROBE_DIR);
    set_env("PYTHONUNBUFFERED", "1");
    set_env("PYTHONDONTWRITEBYTECODE", "1");
    set_env("LD_LIBRARY_PATH",
            KRITA_LIB ":" KRITA_LIB "/x86_64-linux-gnu:" SYSTEM_LIB);
    set_env("LIBGL_DRIVERS_PATH", SYSTEM_LIB "/dri");
    set_env("GBM_BACKENDS_PATH", SYSTEM_LIB "/gbm");
    set_env("MESA_LOADER_DRIVER_OVERRIDE", "virtio_gpu");
    set_env("QT_OPENGL", "desktop");
    set_env("__EGL_VENDOR_LIBRARY_FILENAMES",
            "/data/blender/egl_vendor.json");
    set_env("EGL_VENDOR_LIBRARY_FILENAMES",
            "/data/blender/egl_vendor.json");
    unsetenv("DISPLAY");
    set_env("QT_QPA_PLATFORM", "wayland");
    set_env("EGL_PLATFORM", "wayland");
    set_env("WAYLAND_DISPLAY", WAYLAND_SOCKET);
    /* Hardware Qt Quick/QRhi opt-in; never set the software Qt backend here. */
    set_env("QSG_RHI_BACKEND", "opengl");
    if (getenv("QT_QUICK_BACKEND") != NULL) {
        unsetenv("QT_QUICK_BACKEND");
        marker("linux-krita-qt-probe: unset QT_QUICK_BACKEND\n");
    }
    set_env("QML_IMPORT_PATH", KRITA_ROOT "/usr/qml");
    set_env("QML2_IMPORT_PATH", KRITA_ROOT "/usr/qml");
    set_env("QT_LOGGING_RULES", "qt.rhi.*=true;qt.qpa.wayland=true");
    set_env("XKB_CONFIG_ROOT", "/data/blender/share/xkb");
    set_env("XKB_DEFAULT_LAYOUT", "us");
    set_env("FONTCONFIG_FILE", "/data/fonts/fonts.conf");
    set_env("FONTCONFIG_PATH", "/data/fonts");

    printf("linux-krita-qt-probe: waiting for %s\n", WAYLAND_SOCKET);
    fflush(stdout);
    if (wait_for_path(WAYLAND_SOCKET, 240) != 0) {
        marker("linux-krita-qt-probe: FAILED wayland socket\n");
        return 6;
    }

    printf("linux-krita-qt-probe: launching %s\n", KRITA_RUNNER);
    fflush(stdout);
    child = fork();
    if (child < 0) {
        printf("linux-krita-qt-probe: fork failed: %s\n", strerror(errno));
        marker("linux-krita-qt-probe: FAILED fork\n");
        return 3;
    }
    if (child == 0) {
        char *argv[] = {
            (char *)"kritarunner",
            (char *)"-s", (char *)"krita_qt_surface_probe",
            (char *)"-f", (char *)"__main__",
            (char *)"--",
            (char *)"--mode", (char *)"all",
            (char *)"--hold-ms", (char *)PROBE_HOLD_MS,
            NULL
        };
        if (chdir(HOME_DIR) != 0) {
            printf("linux-krita-qt-probe: chdir failed: %s\n",
                   strerror(errno));
            _exit(126);
        }
        execv(KRITA_RUNNER, argv);
        printf("linux-krita-qt-probe: exec failed: %s\n", strerror(errno));
        _exit(127);
    }

    for (;;) {
        pid_t waited = waitpid(child, &status, WNOHANG);
        if (waited == child) break;
        if (waited < 0) {
            if (errno == EINTR) continue;
            printf("linux-krita-qt-probe: waitpid failed: %s\n",
                   strerror(errno));
            marker("linux-krita-qt-probe: FAILED waitpid\n");
            return 4;
        }
        sleep(30);
        marker("linux-krita-qt-probe: waiting\n");
    }

    if (WIFEXITED(status)) {
        printf("linux-krita-qt-probe: kritarunner exit status %d\n",
               WEXITSTATUS(status));
        fflush(stdout);
        if (WEXITSTATUS(status) == 0) {
            marker("linux-krita-qt-probe: completed\n");
        } else {
            marker("linux-krita-qt-probe: FAILED\n");
        }
        return WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        printf("linux-krita-qt-probe: kritarunner killed by signal %d\n",
               WTERMSIG(status));
        fflush(stdout);
        marker("linux-krita-qt-probe: FAILED\n");
        return 128 + WTERMSIG(status);
    }
    printf("linux-krita-qt-probe: raw status %d\n", status);
    marker("linux-krita-qt-probe: FAILED\n");
    return 5;
}
