/*
 * Linux-side launcher for the Krita on Wayland/QEMU compatibility gate.
 *
 * This static glibc ELF is booted as the linux:smoke module.  It runs the
 * unmodified official Krita 6.0.5 AppImage tree from /data/krita and uses
 * Krita's own kritarunner to report the Krita version, create an OpenGL
 * offscreen context (the renderer should be the guest virtio/virgl stack) and
 * export a small PNG through Krita's batch API.
 *
 * The AppImage tree and its non-baseline DSOs live on the /data image; the
 * base glibc loader/libc remain boot modules.  The system libraries in
 * /data/blender/lib are shared with the existing Blender runtime image.
 *
 * GUI default (A2): software Qt Quick and OpenGLRenderer=none, with a
 * one-time backup of the original Krita config files.  Hardware GL is an
 * explicit opt-in via -HardwareGl at build time or KRITA_HARDWARE_GL=1 at
 * runtime.  Headless GPU probes remain hardware-GL unless -SoftwareBackend is
 * requested.
 */
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include "linux_krita_raster_config.h"

#define KRITA_ROOT "/data/krita"
#if defined(KRITA_GUI)
#define KRITA_EXE KRITA_ROOT "/usr/bin/krita"
#define RESULT_MARKER "linux-krita: krita-gui"
#elif defined(KRITA_VERSION_ONLY)
#define KRITA_EXE KRITA_ROOT "/usr/bin/krita"
#define RESULT_MARKER "linux-krita: krita-version"
#else
#define KRITA_EXE KRITA_ROOT "/usr/bin/kritarunner"
#define RESULT_MARKER "linux-krita: krita-probe"
#endif
#define KRITA_LIB KRITA_ROOT "/usr/lib"
#define SYSTEM_LIB "/data/blender/lib"
#define PROBE "/data/users/krita/krita_probe.png"
#define HOME_DIR "/data/users/krita"
#define WAYLAND_SOCKET "/os-wayland-0"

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
        printf("linux-krita: setenv %s failed: %s\n", name, strerror(errno));
        fflush(stdout);
    }
    printf("linux-krita: env %s=%s\n", name, value);
    fflush(stdout);
}

static int hardware_gl_opt_in(void)
{
#if defined(KRITA_HARDWARE_GL_DEFAULT)
    return 1;
#else
    const char *value = getenv("KRITA_HARDWARE_GL");
    return value != NULL && value[0] != '\0' && strcmp(value, "0") != 0;
#endif
}

static void plugin_mmap_probe(void)
{
    const char *path =
        "/data/krita/usr/lib/kritaplugins/krita_gmic_qt.so";
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        printf("linux-krita: plugin-mmap FAIL open %s errno=%s\n",
               path, strerror(errno));
        fflush(stdout);
        return;
    }
    struct stat info;
    if (fstat(fd, &info) != 0 || info.st_size <= 0) {
        printf("linux-krita: plugin-mmap FAIL stat errno=%s\n",
               strerror(errno));
        fflush(stdout);
        close(fd);
        return;
    }
    void *mapping = mmap(NULL, (size_t)info.st_size, PROT_READ,
                         MAP_SHARED, fd, 0);
    if (mapping == MAP_FAILED) {
        printf("linux-krita: plugin-mmap FAIL bytes=%lld errno=%s\n",
               (long long)info.st_size, strerror(errno));
    } else {
        printf("linux-krita: plugin-mmap PASS bytes=%lld\n",
               (long long)info.st_size);
        (void)munmap(mapping, (size_t)info.st_size);
    }
    fflush(stdout);
    close(fd);
}

int main(int argc, char **argv)
{
    pid_t child;
    int status = 0;

    (void)argc;
    (void)argv;

    marker("linux-krita: launcher start\n");
    plugin_mmap_probe();

    if (make_dir("/tmp", 0700) != 0 ||
        make_dir("/data/users", 0755) != 0 ||
        make_dir(HOME_DIR, 0755) != 0 ||
        make_dir(HOME_DIR "/config", 0700) != 0 ||
        make_dir(HOME_DIR "/cache", 0700) != 0 ||
        make_dir(HOME_DIR "/share", 0700) != 0 ||
        make_dir(HOME_DIR "/run", 0700) != 0 ||
        make_dir(HOME_DIR "/tmp", 0700) != 0) {
        printf("linux-krita: home setup failed: %s\n", strerror(errno));
        marker("linux-krita: FAILED home setup\n");
        return 2;
    }
    (void)chmod(HOME_DIR "/run", 0700);

#ifdef KRITA_GUI
    /*
     * The A2 default: a visible Krita window requires both Krita's raster
     * renderer and Qt's software Quick/RHI window path.  The launcher enforces
     * this on every GUI launch, including a freshly created or restarted data
     * image; the original files are backed up once next to the config.
     */
    if (hardware_gl_opt_in()) {
        marker("linux-krita: raster-config skipped (hardware GL opt-in)\n");
    } else if (krita_ensure_raster_config(HOME_DIR "/config") != 0) {
        marker("linux-krita: raster-config FAIL\n");
    } else {
        marker("linux-krita: raster-config ensured\n");
    }
#endif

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
    set_env("PYTHONPATH", KRITA_ROOT "/probes");
    set_env("PYTHONUNBUFFERED", "1");
#ifdef KRITA_GUI
    set_env("KRITA_GUI_PROBE", "1");
#endif
    set_env("LD_LIBRARY_PATH",
            KRITA_LIB ":" KRITA_LIB "/x86_64-linux-gnu:" SYSTEM_LIB);
    set_env("LIBGL_DRIVERS_PATH", SYSTEM_LIB "/dri");
    set_env("GBM_BACKENDS_PATH", SYSTEM_LIB "/gbm");
    set_env("MESA_LOADER_DRIVER_OVERRIDE", "virtio_gpu");
#ifdef KRITA_GUEST_LLVMPIPE
    set_env("LIBGL_ALWAYS_SOFTWARE", "1");
    unsetenv("MESA_LOADER_DRIVER_OVERRIDE");
#endif
    set_env("QT_OPENGL", "desktop");
    set_env("__EGL_VENDOR_LIBRARY_FILENAMES",
            "/data/blender/egl_vendor.json");
    set_env("EGL_VENDOR_LIBRARY_FILENAMES",
            "/data/blender/egl_vendor.json");
    unsetenv("DISPLAY");
    set_env("QT_QPA_PLATFORM", "wayland");
    set_env("EGL_PLATFORM", "wayland");
    set_env("WAYLAND_DISPLAY", WAYLAND_SOCKET);
    {
        int software_quick = 0;
#if defined(KRITA_GUI) || defined(KRITA_SOFTWARE_BACKEND)
        software_quick = 1;
#endif
        if (hardware_gl_opt_in()) software_quick = 0;
        if (software_quick) {
            set_env("QSG_RHI_BACKEND", "software");
            set_env("QT_QUICK_BACKEND", "software");
        } else if (hardware_gl_opt_in()) {
            unsetenv("QSG_RHI_BACKEND");
            unsetenv("QT_QUICK_BACKEND");
            marker("linux-krita: hardware GL opt-in (software Quick disabled)\n");
        }
    }
    set_env("XKB_CONFIG_ROOT", "/data/blender/share/xkb");
    set_env("XKB_DEFAULT_LAYOUT", "us");
    set_env("FONTCONFIG_FILE", "/data/fonts/fonts.conf");
    set_env("FONTCONFIG_PATH", "/data/fonts");
    set_env("KRITA_DISABLE_DESKTOP_UNAWARE_PROBING_WORKAROUND", "1");
    set_env("KRITA_DISABLE_TEMPORARY_APP_EVENTS_PROCESSING_WORKAROUND", "1");
    set_env("KRITA_NO_COMPATIBILITY_PROFILE_WORKAROUND", "1");
#ifdef KRITA_DIAGNOSTICS
    /* The startup QT_LOGGING_RULES environment parser uses semicolons;
     * QLoggingCategory::setFilterRules() in the probe uses newlines. */
    set_env("QT_LOGGING_RULES",
            "qt.qpa.*=true;"
            "qt.rhi.*=true;"
            "krita.opengl=true");
#endif

    printf("linux-krita: waiting for %s\n", WAYLAND_SOCKET);
    fflush(stdout);
    if (wait_for_path(WAYLAND_SOCKET, 240) != 0) {
        marker("linux-krita: FAILED wayland socket\n");
        return 6;
    }

    printf("linux-krita: launching %s\n", KRITA_EXE);
    fflush(stdout);
    child = fork();
    if (child < 0) {
        printf("linux-krita: fork failed: %s\n", strerror(errno));
        marker("linux-krita: FAILED fork\n");
        return 3;
    }
    if (child == 0) {
#if defined(KRITA_GUI)
        char *krita_argv[] = {
            (char *)"krita",
            (char *)"--nosplash",
            (char *)"--new-image", (char *)"RGBA,U8,800,600",
            NULL
        };
#elif defined(KRITA_VERSION_ONLY)
        char *krita_argv[] = {
            (char *)"krita",
            (char *)"--version",
            NULL
        };
#else
        char *krita_argv[] = {
            (char *)"kritarunner",
            (char *)"-s", (char *)"krita_probe",
            (char *)"-f", (char *)"__main__",
            (char *)"--",
            (char *)"--gl",
            (char *)"--export", (char *)PROBE,
            NULL
        };
#endif
        if (chdir(HOME_DIR) != 0) {
            printf("linux-krita: chdir home failed: %s\n", strerror(errno));
            fflush(stdout);
            _exit(126);
        }
        execv(KRITA_EXE, krita_argv);
        printf("linux-krita: exec failed: %s\n", strerror(errno));
        fflush(stdout);
        _exit(127);
    }
#ifdef KRITA_GUI_TRACE
    pid_t waited;
    unsigned int trace_samples = 0;
    for (;;) {
        waited = waitpid(child, &status, WNOHANG);
        if (waited == child) break;
        if (waited < 0) {
            if (errno == EINTR) continue;
            break;
        }
        sleep(15);
        marker("linux-krita: trace sample\n");
        (void)syscall(500);
        /* The per-CPU/TLB sample stays at 15s. The full thread-table dump is
         * heavier on the serial console; keep it quarterly (60s) so the
         * diagnostic run is not throttled by its own logging. */
        if ((++trace_samples % 4U) == 0U)
            (void)syscall(501);
    }
#else
    pid_t waited = waitpid(child, &status, 0);
#endif
    if (waited != child) {
        printf("linux-krita: waitpid failed: %s\n", strerror(errno));
        marker("linux-krita: FAILED waitpid\n");
        return 4;
    }
    if (WIFEXITED(status)) {
#if defined(KRITA_GUI)
        printf("linux-krita: krita GUI exit status %d\n",
               WEXITSTATUS(status));
#elif defined(KRITA_VERSION_ONLY)
        printf("linux-krita: krita exit status %d\n", WEXITSTATUS(status));
#else
        printf("linux-krita: kritarunner exit status %d\n",
               WEXITSTATUS(status));
#endif
        fflush(stdout);
        if (WEXITSTATUS(status) == 0) {
#if !defined(KRITA_VERSION_ONLY) && !defined(KRITA_GUI)
            struct stat probe_info;
            if (stat(PROBE, &probe_info) == 0)
                printf("linux-krita: probe PNG bytes=%llu\n",
                       (unsigned long long)probe_info.st_size);
            else
                printf("linux-krita: probe PNG missing: %s\n",
                       strerror(errno));
            fflush(stdout);
#endif
            marker(RESULT_MARKER " PASS\n");
        } else {
            marker(RESULT_MARKER " FAILED\n");
        }
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
#if defined(KRITA_GUI)
        printf("linux-krita: krita GUI killed by signal %d\n",
               WTERMSIG(status));
#elif defined(KRITA_VERSION_ONLY)
        printf("linux-krita: krita killed by signal %d\n", WTERMSIG(status));
#else
        printf("linux-krita: kritarunner killed by signal %d\n",
               WTERMSIG(status));
#endif
        fflush(stdout);
        marker(RESULT_MARKER " FAILED\n");
        return 128 + WTERMSIG(status);
    }
    printf("linux-krita: raw status %d\n", status);
    marker(RESULT_MARKER " FAILED\n");
    return 5;
}
