/*
 * Diagnostic Linux-side OS launcher for the Windows Blender / Wine GL gate.
 *
 * Same /data volume and GL environment as linux_wine_gl_launcher.c, but:
 *   - reads WINEDEBUG, WINEPREFIX, SAMPLE_SECONDS and SAMPLE_WINEBOOT from
 *     /data/tests/wine-gl-diag.conf (so host-side switching needs no rebuild);
 *   - while waiting for wineboot/probe children, periodically invokes debug
 *     syscall 500 (smp_debug_dump) so the serial log gets per-CPU current
 *     thread names, user RIPs and in-flight Linux syscall numbers;
 *   - keeps the final "linux-wine-gl: WINE_GL_PROBE PASS/FAILED" markers so
 *     the existing QEMU supervisor can stop at the result.
 *
 * Debug syscall 501 (sched_debug_threads) is currently hard-coded to
 * /data/krita/ exec paths and cannot list Wine threads; this launcher uses 500
 * only. A future Wine-specific 501/502 variant would be needed to see blocked
 * Wine threads that are never the current task on a CPU.
 */
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define WINE_ROOT "/data/system/wine/11.0"
#define WINE_LOADER WINE_ROOT "/bin/wine"
#define WINEBOOT WINE_ROOT "/bin/wineboot"
#define WINESERVER WINE_ROOT "/bin/wineserver"
#define GL_PROBE "/data/tests/wine-gl-x86_64.exe"
#define HOME_DIR "/data/users/w3"
#define DEFAULT_PREFIX HOME_DIR "/wineprefixes/wblender"
#define DIAG_CONFIG "/data/tests/wine-gl-diag.conf"
#define WAYLAND_SOCKET "/os-wayland-0"
#define WINE_RUNTIME "/data/wine-runtime"
#define RUNTIME_GL WINE_RUNTIME "/gl"
#define RUNTIME_LIB WINE_RUNTIME "/lib"
#define EGL_VENDOR WINE_RUNTIME "/egl_vendor.json"
#define FONTCONFIG_CONF "/data/system/fontconfig/fonts.conf"
#define GL_MARKER HOME_DIR "/wine-gl-test.marker"
#define GL_FAILED HOME_DIR "/wine-gl-test.failed"
#define GL_MARKER_TEXT "wine opengl test PASS"

static char win_debug[512] = "+loaddll,+wayland,+driver,err+all";
static char prefix_path[256] = DEFAULT_PREFIX;
static int sample_seconds = 15;
static int sample_wineboot = 1;
static char diag_label[64] = "default";
static char dll_overrides[512] = "mscoree,mshtml=";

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

static void set_env(const char *name, const char *value)
{
    if (setenv(name, value, 1) != 0) {
        printf("linux-wine-gl-diag: setenv %s failed: %s\n", name, strerror(errno));
        fflush(stdout);
    }
}

static void print_exit_status(const char *label, int status)
{
    if (WIFEXITED(status)) {
        printf("linux-wine-gl-diag: %s exit status %d\n", label, WEXITSTATUS(status));
        fflush(stdout);
    } else if (WIFSIGNALED(status)) {
        printf("linux-wine-gl-diag: %s killed by signal %d\n", label, WTERMSIG(status));
        fflush(stdout);
    } else {
        printf("linux-wine-gl-diag: %s raw status %d\n", label, status);
        fflush(stdout);
    }
}

static int run_program(const char *label, const char *path, char *const argv[])
{
    pid_t child;
    int status = 0;

    printf("linux-wine-gl-diag: running %s: %s\n", label, path);
    fflush(stdout);
    child = fork();
    if (child < 0) {
        printf("linux-wine-gl-diag: fork failed for %s: %s\n", label, strerror(errno));
        fflush(stdout);
        return -1;
    }
    if (child == 0) {
        execv(path, argv);
        printf("linux-wine-gl-diag: exec failed for %s: %s\n", path, strerror(errno));
        fflush(stdout);
        _exit(127);
    }
    if (waitpid(child, &status, 0) != child) {
        printf("linux-wine-gl-diag: waitpid failed for %s: %s\n", label, strerror(errno));
        fflush(stdout);
        return -1;
    }
    print_exit_status(label, status);
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return -1;
}

static int run_program_sampled(const char *label, const char *path,
                               char *const argv[])
{
    pid_t child;
    int status = 0;
    int samples = 0;
    int sample_ticks = 0;

    printf("linux-wine-gl-diag: running %s: %s\n", label, path);
    fflush(stdout);
    child = fork();
    if (child < 0) {
        printf("linux-wine-gl-diag: fork failed for %s: %s\n", label, strerror(errno));
        fflush(stdout);
        return -1;
    }
    if (child == 0) {
        execv(path, argv);
        printf("linux-wine-gl-diag: exec failed for %s: %s\n", path, strerror(errno));
        fflush(stdout);
        _exit(127);
    }
    for (;;) {
        pid_t waited = waitpid(child, &status, WNOHANG);
        if (waited == child) break;
        if (waited < 0) {
            if (errno == EINTR) continue;
            printf("linux-wine-gl-diag: waitpid failed for %s: %s\n", label, strerror(errno));
            fflush(stdout);
            return -1;
        }
        if (sample_seconds > 0 && ++sample_ticks >= sample_seconds) {
            printf("linux-wine-gl-diag: sample-begin label=%s pid=%d elapsed=%d sample=%d\n",
                   label, (int)child, samples * sample_seconds, ++samples);
            fflush(stdout);
            (void)syscall(500);
            printf("linux-wine-gl-diag: sample-end label=%s pid=%d\n",
                   label, (int)child);
            fflush(stdout);
            sample_ticks = 0;
        }
        usleep(1000000U);
    }
    print_exit_status(label, status);
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return -1;
}

static void wait_for_wayland_socket(void)
{
    int attempt;
    for (attempt = 0; attempt < 100; ++attempt) {
        struct stat info;
        if (lstat(WAYLAND_SOCKET, &info) == 0 && S_ISSOCK(info.st_mode)) {
            printf("linux-wine-gl-diag: wayland-socket ready after %d ms\n", attempt * 100);
            fflush(stdout);
            return;
        }
        usleep(100000U);
    }
    marker("linux-wine-gl-diag: wayland-socket not visible after 10000 ms; continuing\n");
}

static int read_text(const char *path, char *text, size_t capacity)
{
    int fd;
    ssize_t length;

    if (text && capacity) text[0] = 0;
    fd = open(path, O_RDONLY);
    if (fd < 0) {
        printf("linux-wine-gl-diag: %s open=-1 errno=%d\n", path, errno);
        fflush(stdout);
        return 0;
    }
    length = read(fd, text, capacity - 1U);
    close(fd);
    if (length < 0) {
        printf("linux-wine-gl-diag: %s read=-1 errno=%d\n", path, errno);
        fflush(stdout);
        return 0;
    }
    text[length] = 0;
    return 1;
}

static void read_config(void)
{
    FILE *file = fopen(DIAG_CONFIG, "r");
    char line[512];

    if (!file) {
        printf("linux-wine-gl-diag: config %s not found; using defaults\n", DIAG_CONFIG);
        fflush(stdout);
        return;
    }
    while (fgets(line, sizeof(line), file)) {
        char *end = strpbrk(line, "\r\n");
        if (end) *end = 0;
        if (!line[0] || line[0] == '#') continue;
        if (strncmp(line, "WINEDEBUG=", 10) == 0) {
            snprintf(win_debug, sizeof(win_debug), "%s", line + 10);
        } else if (strncmp(line, "WINEDLLOVERRIDES=", 17) == 0) {
            snprintf(dll_overrides, sizeof(dll_overrides), "%s", line + 17);
        } else if (strncmp(line, "PREFIX=", 7) == 0) {
            snprintf(prefix_path, sizeof(prefix_path), "%s", line + 7);
        } else if (strncmp(line, "SAMPLE_SECONDS=", 15) == 0) {
            sample_seconds = atoi(line + 15);
            if (sample_seconds < 0) sample_seconds = 0;
            if (sample_seconds > 600) sample_seconds = 600;
        } else if (strncmp(line, "SAMPLE_WINEBOOT=", 16) == 0) {
            sample_wineboot = atoi(line + 16) ? 1 : 0;
        } else if (strncmp(line, "LABEL=", 6) == 0) {
            snprintf(diag_label, sizeof(diag_label), "%s", line + 6);
        } else {
            printf("linux-wine-gl-diag: ignoring config line: %s\n", line);
            fflush(stdout);
        }
    }
    fclose(file);
    if (!prefix_path[0]) snprintf(prefix_path, sizeof(prefix_path), "%s", DEFAULT_PREFIX);
    printf("linux-wine-gl-diag: config label=%s prefix=%s WINEDEBUG=%s "
           "WINEDLLOVERRIDES=%s SAMPLE_SECONDS=%d SAMPLE_WINEBOOT=%d\n",
           diag_label, prefix_path, win_debug, dll_overrides,
           sample_seconds, sample_wineboot);
    fflush(stdout);
}

int main(int argc, char **argv)
{
    char marker_text[2048];
    char system_reg[512];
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

    marker("linux-wine-gl-diag: launcher start\n");
    read_config();

    wait_for_wayland_socket();
    if (make_dir("/tmp", 0700) != 0 ||
        make_dir("/data/users", 0755) != 0 ||
        make_dir(HOME_DIR, 0755) != 0 ||
        make_dir(HOME_DIR "/wineprefixes", 0755) != 0 ||
        make_dir(prefix_path, 0700) != 0 ||
        make_dir(HOME_DIR "/tmp", 0700) != 0 ||
        make_dir(HOME_DIR "/run", 0700) != 0 ||
        make_dir(HOME_DIR "/fontcache", 0700) != 0) {
        printf("linux-wine-gl-diag: prefix setup failed: %s\n", strerror(errno));
        fflush(stdout);
        marker("linux-wine-gl: WINE_GL_PROBE FAILED\n");
        return 2;
    }

    set_env("HOME", HOME_DIR);
    set_env("USER", "w3");
    set_env("PATH", WINE_ROOT "/bin:/bin");
    set_env("WINEARCH", "wow64");
    set_env("WINEPREFIX", prefix_path);
    set_env("WINESERVER", WINESERVER);
    set_env("WINEDLLPATH", WINE_ROOT "/lib/wine");
    set_env("WINEDEBUG", win_debug);
    set_env("WINEDLLOVERRIDES", dll_overrides);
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

    snprintf(system_reg, sizeof(system_reg), "%s/system.reg", prefix_path);
    boot_needed = (stat(system_reg, &prefix_info) != 0);
    if (boot_needed) {
        printf("linux-wine-gl-diag: prefix has no system.reg; running wineboot --init\n");
        fflush(stdout);
        if (sample_wineboot)
            boot_status = run_program_sampled("wineboot --init", WINEBOOT, boot_argv);
        else
            boot_status = run_program("wineboot --init", WINEBOOT, boot_argv);
    } else {
        printf("linux-wine-gl-diag: prefix system.reg exists; skipping wineboot --init\n");
        fflush(stdout);
    }
    printf("linux-wine-gl-diag: wineboot status %d (needed=%d)\n", boot_status, boot_needed);
    fflush(stdout);

    (void)chdir(HOME_DIR);
    (void)unlink(GL_MARKER);
    (void)unlink(GL_FAILED);
    probe_status = run_program_sampled("x86_64 WGL/OpenGL probe", WINE_LOADER, probe_argv);
    printf("linux-wine-gl-diag: x86_64 WGL/OpenGL probe exit status %d\n", probe_status);
    fflush(stdout);

    if (read_text(GL_MARKER, marker_text, sizeof(marker_text))) {
        printf("linux-wine-gl-diag: marker-begin\n%s\nlinux-wine-gl-diag: marker-end\n", marker_text);
        marker_ok = (strncmp(marker_text, GL_MARKER_TEXT, strlen(GL_MARKER_TEXT)) == 0);
        gl43 = (strstr(marker_text, "CONTEXT=core43") != NULL);
        fflush(stdout);
    } else if (read_text(GL_FAILED, marker_text, sizeof(marker_text))) {
        printf("linux-wine-gl-diag: failed-marker-begin\n%s\nlinux-wine-gl-diag: failed-marker-end\n",
               marker_text);
        fflush(stdout);
    }

    (void)run_program("wineserver -k", WINESERVER, server_argv);

    if (probe_status == 0 && marker_ok) {
        printf("linux-wine-gl: GL43=%d\n", gl43);
        marker("linux-wine-gl: WINE_GL_PROBE PASS\n");
        return 0;
    }
    printf("linux-wine-gl-diag: WINE_GL_PROBE FAILED status=%d marker=%d\n",
           probe_status, marker_ok);
    fflush(stdout);
    marker("linux-wine-gl: WINE_GL_PROBE FAILED\n");
    return 1;
}
