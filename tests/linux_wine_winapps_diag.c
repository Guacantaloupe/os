/*
 * Diagnostic Linux-side OS launcher for the real Windows Blender start.
 *
 * Independent of linux_wine_gl_launcher_diag.c (the WGL probe launcher and its
 * ESP remain unchanged). It:
 *   - reads the same /data/tests/wine-gl-diag.conf profile;
 *   - selects BLENDER_MODE=version|background|gui (default: version);
 *   - optionally PRESTART=explorer|wineboot before Blender (default: none);
 *   - sets XKB_CONFIG_ROOT from the profile (default /data/system/X11/xkb);
 *   - samples the running Blender child with debug syscall 500;
 *   - prints WINE_BLENDER_MIN/BG/GUI PASS|FAILED markers for the new runner.
 *
 * This is still diagnostic-staging code: no Blender acceptance claim is made
 * until the OS run proves the selected mode.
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
#define BLENDER_EXE "/data/blender-win/blender.exe"
#define BLENDER_BG_PROBE "/data/tests/blender_bg_probe.py"
#define BLENDER_GUI_PROBE "/data/tests/blender_gui_probe.py"
#define HOME_DIR "/data/users/w3"
#define DEFAULT_PREFIX HOME_DIR "/wineprefixes/wblender"
#define DIAG_CONFIG "/data/tests/wine-gl-diag.conf"
#define WAYLAND_SOCKET "/os-wayland-0"
#define WINE_RUNTIME "/data/wine-runtime"
#define RUNTIME_GL WINE_RUNTIME "/gl"
#define RUNTIME_LIB WINE_RUNTIME "/lib"
#define EGL_VENDOR WINE_RUNTIME "/egl_vendor.json"
#define FONTCONFIG_CONF "/data/system/fontconfig/fonts.conf"
#define DEFAULT_XKB_ROOT "/data/system/X11/xkb"

static char win_debug[512] = "+loaddll,+threadpool,+server,+sync,err+all";
static char prefix_path[256] = DEFAULT_PREFIX;
static int sample_seconds = 15;
static int sample_wineboot = 1;
static char diag_label[64] = "default";
static char dll_overrides[512] = "mscoree,mshtml=;winemenubuilder.exe=d;winedevice.exe=d";
static char blender_mode[32] = "version";
static char prestart[32] = "none";
static char winapp_action[16] = "install";
static char winapp_exe[512] = "";
static char winapp_args[512] = "";
static char winapp_label[64] = "Windows app";
static char xkb_root[256] = DEFAULT_XKB_ROOT;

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
        printf("linux-wine-blender: setenv %s failed: %s\n", name, strerror(errno));
        fflush(stdout);
    }
}

static void print_exit_status(const char *label, int status)
{
    if (WIFEXITED(status)) {
        printf("linux-wine-blender: %s exit status %d\n", label, WEXITSTATUS(status));
        fflush(stdout);
    } else if (WIFSIGNALED(status)) {
        printf("linux-wine-blender: %s killed by signal %d\n", label, WTERMSIG(status));
        fflush(stdout);
    } else {
        printf("linux-wine-blender: %s raw status %d\n", label, status);
        fflush(stdout);
    }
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
    print_exit_status(label, status);
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return -1;
}

static pid_t start_program(const char *label, const char *path,
                           char *const argv[])
{
    pid_t child;

    printf("linux-wine-blender: starting prestart %s: %s\n", label, path);
    fflush(stdout);
    child = fork();
    if (child < 0) {
        printf("linux-wine-blender: fork failed for prestart %s: %s\n",
               label, strerror(errno));
        fflush(stdout);
        return -1;
    }
    if (child == 0) {
        execv(path, argv);
        printf("linux-wine-blender: exec failed for prestart %s: %s\n",
               path, strerror(errno));
        fflush(stdout);
        _exit(127);
    }
    return child;
}

static int run_program_sampled(const char *label, const char *path,
                               char *const argv[])
{
    pid_t child;
    int status = 0;
    int samples = 0;
    int sample_ticks = 0;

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
    for (;;) {
        pid_t waited = waitpid(child, &status, WNOHANG);
        if (waited == child) break;
        if (waited < 0) {
            if (errno == EINTR) continue;
            printf("linux-wine-blender: waitpid failed for %s: %s\n", label, strerror(errno));
            fflush(stdout);
            return -1;
        }
        if (sample_seconds > 0 && ++sample_ticks >= sample_seconds) {
            printf("linux-wine-blender: sample-begin label=%s pid=%d elapsed=%d sample=%d\n",
                   label, (int)child, samples * sample_seconds, ++samples);
            fflush(stdout);
            (void)syscall(500);
            printf("linux-wine-blender: sample-end label=%s pid=%d\n",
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
            printf("linux-wine-blender: wayland-socket ready after %d ms\n", attempt * 100);
            fflush(stdout);
            return;
        }
        usleep(100000U);
    }
    marker("linux-wine-blender: wayland-socket not visible after 10000 ms; continuing\n");
}

static void read_config(void)
{
    FILE *file = fopen(DIAG_CONFIG, "r");
    char line[512];

    if (!file) {
        printf("linux-wine-blender: config %s not found; using defaults\n", DIAG_CONFIG);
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
        } else if (strncmp(line, "BLENDER_MODE=", 13) == 0) {
            snprintf(blender_mode, sizeof(blender_mode), "%s", line + 13);
        } else if (strncmp(line, "PRESTART=", 9) == 0) {
            snprintf(prestart, sizeof(prestart), "%s", line + 9);
        } else if (strncmp(line, "WINAPP_ACTION=", 14) == 0) {
            snprintf(winapp_action, sizeof(winapp_action), "%s", line + 14);
        } else if (strncmp(line, "WINAPP_EXE=", 11) == 0) {
            snprintf(winapp_exe, sizeof(winapp_exe), "%s", line + 11);
        } else if (strncmp(line, "WINAPP_ARGS=", 12) == 0) {
            snprintf(winapp_args, sizeof(winapp_args), "%s", line + 12);
        } else if (strncmp(line, "WINAPP_LABEL=", 13) == 0) {
            snprintf(winapp_label, sizeof(winapp_label), "%s", line + 13);
        } else if (strncmp(line, "XKB_CONFIG_ROOT=", 16) == 0) {
            snprintf(xkb_root, sizeof(xkb_root), "%s", line + 16);
        } else {
            printf("linux-wine-blender: ignoring config line: %s\n", line);
            fflush(stdout);
        }
    }
    fclose(file);
    if (!prefix_path[0]) snprintf(prefix_path, sizeof(prefix_path), "%s", DEFAULT_PREFIX);
    printf("linux-wine-blender: config label=%s mode=%s prestart=%s prefix=%s WINEDEBUG=%s "
           "WINEDLLOVERRIDES=%s XKB_CONFIG_ROOT=%s SAMPLE_SECONDS=%d "
           "SAMPLE_WINEBOOT=%d WINAPP_ACTION=%s WINAPP_EXE=%s WINAPP_ARGS=%s\n",
           diag_label, blender_mode, prestart, prefix_path, win_debug,
           dll_overrides, xkb_root, sample_seconds, sample_wineboot,
           winapp_action, winapp_exe, winapp_args);
    fflush(stdout);
}

int main(int argc, char **argv)
{
    char system_reg[512];
    char *boot_argv[] = { (char *)WINEBOOT, "--init", NULL };
    char *version_argv[] = {
        (char *)WINE_LOADER, (char *)BLENDER_EXE, "--version", NULL
    };
    char *background_argv[] = {
        (char *)WINE_LOADER, (char *)BLENDER_EXE, "--background",
        "--factory-startup", "--python", (char *)BLENDER_BG_PROBE, NULL
    };
    char *gui_argv[] = {
        (char *)WINE_LOADER, (char *)BLENDER_EXE, "--factory-startup",
        "--python", (char *)BLENDER_GUI_PROBE, NULL
    };
    char *server_argv[] = { (char *)WINESERVER, "-k", NULL };
    char **blender_argv;
    const char *blender_label;
    const char *pass_marker;
    const char *fail_marker;
    const char *probe_path = NULL;
    struct stat prefix_info;
    struct stat blender_info;
    int boot_needed;
    int boot_status = 0;
    int blender_status;

    (void)argc;
    (void)argv;

    marker("linux-wine-blender: launcher start\n");
    read_config();

    if (strcmp(blender_mode, "version") == 0) {
        blender_argv = version_argv;
        blender_label = "Windows Blender --version";
        pass_marker = "WINE_BLENDER_MIN PASS";
        fail_marker = "WINE_BLENDER_MIN FAILED";
    } else if (strcmp(blender_mode, "background") == 0) {
        blender_argv = background_argv;
        blender_label = "Windows Blender background";
        pass_marker = "WINE_BLENDER_BG PASS";
        fail_marker = "WINE_BLENDER_BG FAILED";
        probe_path = BLENDER_BG_PROBE;
    } else if (strcmp(blender_mode, "gui") == 0) {
        blender_argv = gui_argv;
        blender_label = "Windows Blender GUI";
        pass_marker = "WINE_BLENDER_GUI PASS";
        fail_marker = "WINE_BLENDER_GUI FAILED";
        probe_path = BLENDER_GUI_PROBE;
    } else {
        printf("linux-wine-blender: invalid BLENDER_MODE=%s\n", blender_mode);
        fflush(stdout);
        marker("linux-wine-blender: WINE_BLENDER_MODE INVALID\n");
        return 2;
    }

    wait_for_wayland_socket();
    if (make_dir("/tmp", 0700) != 0 ||
        make_dir("/data/users", 0755) != 0 ||
        make_dir(HOME_DIR, 0755) != 0 ||
        make_dir(HOME_DIR "/wineprefixes", 0755) != 0 ||
        make_dir(prefix_path, 0700) != 0 ||
        make_dir(HOME_DIR "/tmp", 0700) != 0 ||
        make_dir(HOME_DIR "/run", 0700) != 0 ||
        make_dir(HOME_DIR "/fontcache", 0700) != 0 ||
        make_dir(HOME_DIR "/cache", 0700) != 0) {
        printf("linux-wine-blender: prefix setup failed: %s\n", strerror(errno));
        printf("linux-wine-blender: %s\n", fail_marker);
        fflush(stdout);
        return 2;
    }

    if (stat(BLENDER_EXE, &blender_info) != 0 || !S_ISREG(blender_info.st_mode)) {
        printf("linux-wine-blender: missing %s errno=%d\n", BLENDER_EXE, errno);
        printf("linux-wine-blender: %s stage=missing-exe\n", fail_marker);
        fflush(stdout);
        return 2;
    }
    printf("linux-wine-blender: blender.exe bytes=%lld\n",
           (long long)blender_info.st_size);
    fflush(stdout);
    if (probe_path) {
        struct stat probe_info;
        if (stat(probe_path, &probe_info) != 0 || !S_ISREG(probe_info.st_mode)) {
            printf("linux-wine-blender: missing %s errno=%d\n", probe_path, errno);
            printf("linux-wine-blender: %s stage=missing-probe\n", fail_marker);
            fflush(stdout);
            return 2;
        }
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
    set_env("XDG_CACHE_HOME", HOME_DIR "/cache");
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
    if (xkb_root[0]) set_env("XKB_CONFIG_ROOT", xkb_root);
    (void)unsetenv("DISPLAY");

    snprintf(system_reg, sizeof(system_reg), "%s/system.reg", prefix_path);
    boot_needed = (stat(system_reg, &prefix_info) != 0);
    if (boot_needed) {
        printf("linux-wine-blender: prefix has no system.reg; running wineboot --init\n");
        fflush(stdout);
        if (sample_wineboot)
            boot_status = run_program_sampled("wineboot --init", WINEBOOT, boot_argv);
        else
            boot_status = run_program("wineboot --init", WINEBOOT, boot_argv);
    } else {
        printf("linux-wine-blender: prefix system.reg exists; skipping wineboot --init\n");
        fflush(stdout);
    }
    printf("linux-wine-blender: wineboot status %d (needed=%d)\n", boot_status, boot_needed);
    fflush(stdout);

    (void)chdir(HOME_DIR);
    if (strcmp(prestart, "explorer") == 0) {
        char *explorer_argv[] = {
            (char *)WINE_LOADER, (char *)"explorer.exe", (char *)"/desktop", NULL
        };
        pid_t explorer_pid = start_program("explorer.exe /desktop", WINE_LOADER,
                                           explorer_argv);
        if (explorer_pid > 0) {
            printf("linux-wine-blender: prestart explorer pid=%d; waiting 8 s\n",
                   (int)explorer_pid);
            fflush(stdout);
            sleep(8);
        }
    } else if (strcmp(prestart, "wineboot") == 0) {
        boot_status = run_program_sampled("prestart wineboot --init", WINEBOOT,
                                          boot_argv);
        printf("linux-wine-blender: prestart wineboot status %d\n", boot_status);
        fflush(stdout);
    } else if (strcmp(prestart, "none") != 0) {
        printf("linux-wine-blender: invalid PRESTART=%s\n", prestart);
        printf("linux-wine-blender: %s stage=invalid-prestart\n", fail_marker);
        fflush(stdout);
        return 2;
    }
    if (winapp_exe[0]) {
        char args_copy[512];
        char *saveptr = NULL;
        char *token;
        char *proc_argv[80];
        int proc_argc = 0;
        const char *winapp_pass;
        const char *winapp_fail;
        int winapp_status;
        struct stat winapp_info;

        if (strcmp(winapp_action, "install") == 0) {
            winapp_pass = "WINAPP_INSTALL PASS";
            winapp_fail = "WINAPP_INSTALL FAILED";
        } else if (strcmp(winapp_action, "run") == 0) {
            winapp_pass = "WINAPP_RUN PASS";
            winapp_fail = "WINAPP_RUN FAILED";
        } else {
            printf("linux-wine-blender: invalid WINAPP_ACTION=%s\n", winapp_action);
            printf("linux-wine-blender: WINAPP_ACTION INVALID stage=invalid-action\n");
            fflush(stdout);
            return 2;
        }
        printf("linux-wine-blender: winapp action=%s label=%s exe=%s args=%s\n",
               winapp_action, winapp_label, winapp_exe, winapp_args);
        fflush(stdout);
        if (strcmp(winapp_action, "install") == 0 && winapp_exe[0] == '/' &&
            (stat(winapp_exe, &winapp_info) != 0 || !S_ISREG(winapp_info.st_mode))) {
            printf("linux-wine-blender: missing installer %s errno=%d\n", winapp_exe, errno);
            printf("linux-wine-blender: %s stage=missing-exe\n", winapp_fail);
            fflush(stdout);
            return 2;
        }
        proc_argv[proc_argc++] = (char *)WINE_LOADER;
        proc_argv[proc_argc++] = winapp_exe;
        snprintf(args_copy, sizeof(args_copy), "%s", winapp_args);
        for (token = strtok_r(args_copy, " \t", &saveptr);
             token && proc_argc < 78;
             token = strtok_r(NULL, " \t", &saveptr)) {
            proc_argv[proc_argc++] = token;
        }
        proc_argv[proc_argc] = NULL;
        winapp_status = run_program_sampled(winapp_label, WINE_LOADER, proc_argv);
        printf("linux-wine-blender: winapp %s exit status %d\n", winapp_action, winapp_status);
        fflush(stdout);
        (void)run_program("wineserver -k", WINESERVER, server_argv);
        if (winapp_status == 0) {
            printf("linux-wine-blender: %s\n", winapp_pass);
            fflush(stdout);
            return 0;
        }
        printf("linux-wine-blender: %s status=%d\n", winapp_fail, winapp_status);
        fflush(stdout);
        return 1;
    }
    blender_status = run_program_sampled(blender_label, WINE_LOADER, blender_argv);
    printf("linux-wine-blender: %s exit status %d\n", blender_mode, blender_status);
    fflush(stdout);
    (void)run_program("wineserver -k", WINESERVER, server_argv);

    if (blender_status == 0) {
        printf("linux-wine-blender: %s\n", pass_marker);
        fflush(stdout);
        return 0;
    }
    printf("linux-wine-blender: %s status=%d\n", fail_marker, blender_status);
    fflush(stdout);
    return 1;
}
