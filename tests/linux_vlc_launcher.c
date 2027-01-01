/*
 * Linux-side launcher for the VLC 3.0.20 on glibc/Wayland/QEMU compatibility
 * gate.
 *
 * This static glibc ELF is booted as the linux:smoke module.  It runs the
 * unmodified official Ubuntu 24.04 vlc 3.0.20 package tree from /data/vlc.
 * The VLC tree, its non-baseline DSO closure, the probe data and the uid shim
 * live on the /data image; the base glibc loader/libc remain boot modules.
 *
 * The OS currently has no uid identity model: getuid() is hardcoded to 0 and
 * there is no setuid syscall.  VLC's bin/vlc.c refuses euid 0 unless it was
 * built with ALLOW_RUN_AS_ROOT, which Ubuntu does not do.  The launcher
 * therefore preloads /data/vlc/libvlc-nonroot.so, a small DSO that reports
 * uid/euid 1000 to the otherwise unmodified VLC binary.  This is a bring-up
 * shim for the missing uid model, not an OS security boundary.
 *
 * Headless modes use VLC's dummy interface/audio/video outputs so that no
 * display server or audio device is needed.  The module probe lists VLC's
 * compiled modules and checks the GL, Wayland EGL/wl_shm, PulseAudio, ALSA,
 * FFmpeg and dummy markers.  Neither mode creates a GPU context; that remains
 * an OS QEMU acceptance step.
 */
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define VLC_ROOT "/data/vlc"
#define VLC_EXE VLC_ROOT "/usr/bin/vlc"
#define VLC_LIB VLC_ROOT "/usr/lib/x86_64-linux-gnu"
#define VLC_EXEC_LIB VLC_LIB "/vlc"
#define VLC_PULSE_LIB VLC_LIB "/pulseaudio"
#define VLC_PLUGIN_DIR VLC_LIB "/vlc/plugins"
#define VLC_DATA VLC_ROOT "/usr/share/vlc"
#define SYSTEM_LIB "/data/blender/lib"
#define HOME_DIR "/data/users/vlc"
#define PROBE_WAV HOME_DIR "/tmp/vlc-probe.wav"
#define PROBE_LOG HOME_DIR "/vlc-probe.log"
#define AOUT_DIAG_PATH HOME_DIR "/tmp/vlc-audiodiag-out.wav"
#define MODULE_LOG HOME_DIR "/vlc-modules.txt"
#define NONROOT_SHIM VLC_ROOT "/libvlc-nonroot.so"
#if defined(VLC_WAYLAND_GUI)
#define WAYLAND_SOCKET "/os-wayland-0"
#define GUI_LOG HOME_DIR "/vlc-gui.log"
#define QT_PLUGIN_DIR VLC_LIB "/qt5/plugins"
#define QT_PLATFORM_DIR QT_PLUGIN_DIR "/platforms"
#define QT_MIN_PLUGIN_DIR VLC_LIB "/qt5/plugins-min"
#define QT_MIN_PLATFORM_DIR QT_MIN_PLUGIN_DIR "/platforms"
#endif
#define PROBE_RATE 44100U
#define PROBE_SAMPLES 11025U
#define PROBE_DATA_BYTES (PROBE_SAMPLES * 2U)
#define PROBE_FILE_BYTES (44U + PROBE_DATA_BYTES)

#if defined(VLC_VERSION_ONLY)
#define RESULT_MARKER "linux-vlc: vlc-version"
#elif defined(VLC_WAYLAND_GUI)
#define RESULT_MARKER "linux-vlc: vlc-gui"
#elif defined(VLC_MODULE_PROBE)
#define RESULT_MARKER "linux-vlc: vlc-modules"
#elif defined(VLC_AUDIO_DIAG)
#define RESULT_MARKER "linux-vlc: vlc-audiodiag"
#elif defined(VLC_NO_AUDIO_DIAG)
#define RESULT_MARKER "linux-vlc: vlc-noaudio"
#else
#define RESULT_MARKER "linux-vlc: vlc-probe"
#endif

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

#if defined(VLC_WAYLAND_GUI)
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

static void set_env(const char *name, const char *value)
{
    if (setenv(name, value, 1) != 0) {
        printf("linux-vlc: setenv %s failed: %s\n", name, strerror(errno));
        fflush(stdout);
    }
    printf("linux-vlc: env %s=%s\n", name, value);
    fflush(stdout);
}

#if defined(VLC_WAYLAND_GUI)
static void set_gui_env(void)
{
    set_env("QT_PLUGIN_PATH", QT_MIN_PLUGIN_DIR);
    set_env("QT_QPA_PLATFORM_PLUGIN_PATH", QT_MIN_PLATFORM_DIR);
    set_env("QT_QPA_PLATFORM", "wayland");
    set_env("QT_XKB_CONFIG_ROOT", "/data/blender/share/xkb");
    set_env("WAYLAND_DISPLAY", WAYLAND_SOCKET);
    set_env("XDG_SESSION_TYPE", "wayland");
    set_env("EGL_PLATFORM", "wayland");
}
#endif

static void put_le16(unsigned char *out, unsigned value)
{
    out[0] = (unsigned char)(value & 0xff);
    out[1] = (unsigned char)((value >> 8) & 0xff);
}

static void put_le32(unsigned char *out, unsigned value)
{
    out[0] = (unsigned char)(value & 0xff);
    out[1] = (unsigned char)((value >> 8) & 0xff);
    out[2] = (unsigned char)((value >> 16) & 0xff);
    out[3] = (unsigned char)((value >> 24) & 0xff);
}

/* Write a short 44.1 kHz mono 16-bit PCM square-wave WAV.  Generating the
 * fixture in the launcher keeps the /data probe independent of any external
 * media file; the dummy audio output still runs the real WAV demuxer and PCM
 * decoder path. */
static int write_probe_wav(const char *path)
{
    unsigned char header[44];
    unsigned char data[PROBE_DATA_BYTES];
    int fd;
    size_t offset = 0;

    for (unsigned i = 0; i < PROBE_SAMPLES; ++i) {
        int positive = ((i / 50) & 1) == 0;
        put_le16(&data[i * 2], positive ? 12000U : (unsigned)(-12000));
    }
    memcpy(header, "RIFF", 4);
    put_le32(header + 4, 36U + PROBE_DATA_BYTES);
    memcpy(header + 8, "WAVE", 4);
    memcpy(header + 12, "fmt ", 4);
    put_le32(header + 16, 16);
    put_le16(header + 20, 1);
    put_le16(header + 22, 1);
    put_le32(header + 24, PROBE_RATE);
    put_le32(header + 28, PROBE_RATE * 2U);
    put_le16(header + 32, 2);
    put_le16(header + 34, 16);
    memcpy(header + 36, "data", 4);
    put_le32(header + 40, PROBE_DATA_BYTES);

    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        printf("linux-vlc: cannot create %s: %s\n", path, strerror(errno));
        fflush(stdout);
        return -1;
    }
    while (offset < sizeof(header)) {
        ssize_t written = write(fd, header + offset, sizeof(header) - offset);
        if (written < 0) {
            if (errno == EINTR) continue;
            printf("linux-vlc: write header failed: %s\n", strerror(errno));
            fflush(stdout);
            close(fd);
            return -1;
        }
        offset += (size_t)written;
    }
    offset = 0;
    while (offset < sizeof(data)) {
        ssize_t written = write(fd, data + offset, sizeof(data) - offset);
        if (written < 0) {
            if (errno == EINTR) continue;
            printf("linux-vlc: write samples failed: %s\n", strerror(errno));
            fflush(stdout);
            close(fd);
            return -1;
        }
        offset += (size_t)written;
    }
    /* The launcher writes the fixture and another process (VLC) reads it
     * immediately.  Force the data out of any per-process write cache. */
    if (fsync(fd) != 0) {
        printf("linux-vlc: probe WAV fsync failed: %s\n", strerror(errno));
        fflush(stdout);
    }
    close(fd);
    return 0;
}

/* Run VLC and return its exit status, or -1 for a launcher-side error.  When
 * capture is non-NULL the child's stdout and stderr are redirected there. */
static int run_vlc(char *const argv[], const char *capture)
{
    pid_t child = fork();
    int status = 0;

    if (child < 0) {
        printf("linux-vlc: fork failed: %s\n", strerror(errno));
        fflush(stdout);
        return -1;
    }
    if (child == 0) {
        if (capture != NULL) {
            int fd = open(capture, O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (fd < 0) {
                printf("linux-vlc: cannot open capture %s: %s\n", capture,
                       strerror(errno));
                fflush(stdout);
                _exit(125);
            }
            if (dup2(fd, STDOUT_FILENO) < 0 || dup2(fd, STDERR_FILENO) < 0) {
                printf("linux-vlc: dup2 failed: %s\n", strerror(errno));
                fflush(stdout);
                _exit(125);
            }
            close(fd);
        }
        if (chdir(HOME_DIR) != 0) {
            printf("linux-vlc: chdir home failed: %s\n", strerror(errno));
            fflush(stdout);
            _exit(126);
        }
        execv(VLC_EXE, argv);
        printf("linux-vlc: exec failed: %s\n", strerror(errno));
        fflush(stdout);
        _exit(127);
    }
    if (waitpid(child, &status, 0) != child) {
        printf("linux-vlc: waitpid failed: %s\n", strerror(errno));
        fflush(stdout);
        return -1;
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) {
        printf("linux-vlc: VLC killed by signal %d\n", WTERMSIG(status));
        fflush(stdout);
        return 128 + WTERMSIG(status);
    }
    printf("linux-vlc: raw child status %d\n", status);
    fflush(stdout);
    return -1;
}

static int preflight(void)
{
    const char *required[] = {
        VLC_EXE,
        VLC_LIB "/libvlc.so.5",
        VLC_LIB "/libvlccore.so.9",
        VLC_PLUGIN_DIR "/video_output/libgl_plugin.so",
        VLC_PLUGIN_DIR "/video_output/libegl_wl_plugin.so",
        VLC_PLUGIN_DIR "/video_output/libwl_shm_plugin.so",
        VLC_PLUGIN_DIR "/audio_output/libadummy_plugin.so",
        VLC_PLUGIN_DIR "/demux/libwav_plugin.so",
        VLC_PLUGIN_DIR "/codec/libavcodec_plugin.so",
        VLC_DATA "/lua",
        NONROOT_SHIM,
    };
    int failed = 0;

    for (size_t i = 0; i < sizeof(required) / sizeof(required[0]); ++i) {
        struct stat info;
        if (stat(required[i], &info) != 0) {
            printf("linux-vlc: preflight FAIL missing %s: %s\n", required[i],
                   strerror(errno));
            failed = 1;
        }
    }
#if defined(VLC_WAYLAND_GUI)
    const char *gui_required[] = {
        VLC_PLUGIN_DIR "/gui/libqt_plugin.so",
        VLC_LIB "/libQt5Core.so.5",
        VLC_LIB "/libQt5Gui.so.5",
        VLC_LIB "/libQt5Widgets.so.5",
        VLC_LIB "/libQt5DBus.so.5",
        VLC_LIB "/libQt5Svg.so.5",
        VLC_LIB "/libQt5X11Extras.so.5",
        VLC_LIB "/libQt5WaylandClient.so.5",
        QT_PLATFORM_DIR "/libqwayland-generic.so",
        QT_PLATFORM_DIR "/libqwayland-egl.so",
        QT_PLUGIN_DIR "/wayland-shell-integration/libxdg-shell.so",
        QT_PLUGIN_DIR "/wayland-decoration-client/libbradient.so",
        QT_PLUGIN_DIR "/wayland-graphics-integration-client/libqt-plugin-wayland-egl.so",
        QT_MIN_PLATFORM_DIR "/libqwayland-generic.so",
        QT_MIN_PLUGIN_DIR "/wayland-shell-integration/libxdg-shell.so",
        QT_MIN_PLUGIN_DIR "/wayland-decoration-client/libbradient.so",
    };
    for (size_t i = 0; i < sizeof(gui_required) / sizeof(gui_required[0]); ++i) {
        struct stat info;
        if (stat(gui_required[i], &info) != 0) {
            printf("linux-vlc: GUI preflight FAIL missing %s: %s\n",
                   gui_required[i], strerror(errno));
            failed = 1;
        }
    }
#endif
    if (!failed) {
        printf("linux-vlc: preflight PASS\n");
        fflush(stdout);
    }
    return failed ? -1 : 0;
}

#if !defined(VLC_VERSION_ONLY)
static char *read_whole_file(const char *path)
{
    FILE *handle = fopen(path, "rb");
    long length;
    char *text;

    if (handle == NULL) return NULL;
    if (fseek(handle, 0, SEEK_END) != 0) {
        fclose(handle);
        return NULL;
    }
    length = ftell(handle);
    if (length <= 0 || length > 4 * 1024 * 1024) {
        fclose(handle);
        return NULL;
    }
    if (fseek(handle, 0, SEEK_SET) != 0) {
        fclose(handle);
        return NULL;
    }
    text = malloc((size_t)length + 1);
    if (text == NULL) {
        fclose(handle);
        return NULL;
    }
    if (fread(text, 1, (size_t)length, handle) != (size_t)length) {
        free(text);
        fclose(handle);
        return NULL;
    }
    text[length] = '\0';
    fclose(handle);
    return text;
}
#endif

#if defined(VLC_WAYLAND_GUI)
/* Start VLC's Qt interface, wait for the log to prove the Wayland Qt
 * interface actually initialized, then remain blocked until the user closes
 * the window (normally through QMP input). */
#define GUI_LOG_LIMIT (4U * 1024U * 1024U)
static char gui_log_buffer[GUI_LOG_LIMIT + 1U];

static int run_vlc_gui(char *const argv[], const char *capture)
{
    int pipefd[2];
    pid_t child;
    int status = 0;
    int reaped = 0;
    int eof = 0;
    int window_seen = 0;
    size_t used = 0;

    if (pipe(pipefd) != 0) {
        printf("linux-vlc: pipe failed: %s\n", strerror(errno));
        fflush(stdout);
        return -1;
    }
    int pipe_flags = fcntl(pipefd[0], F_GETFL, 0);
    if (pipe_flags >= 0)
        (void)fcntl(pipefd[0], F_SETFL, pipe_flags | O_NONBLOCK);

    child = fork();
    if (child < 0) {
        printf("linux-vlc: fork failed: %s\n", strerror(errno));
        fflush(stdout);
        close(pipefd[0]);
        close(pipefd[1]);
        return -1;
    }
    if (child == 0) {
        close(pipefd[0]);
        if (dup2(pipefd[1], STDOUT_FILENO) < 0 ||
            dup2(pipefd[1], STDERR_FILENO) < 0) {
            printf("linux-vlc: dup2 failed: %s\n", strerror(errno));
            fflush(stdout);
            _exit(125);
        }
        if (pipefd[1] != STDOUT_FILENO && pipefd[1] != STDERR_FILENO)
            close(pipefd[1]);
        if (chdir(HOME_DIR) != 0) {
            printf("linux-vlc: chdir home failed: %s\n", strerror(errno));
            fflush(stdout);
            _exit(126);
        }
        execv(VLC_EXE, argv);
        printf("linux-vlc: exec failed: %s\n", strerror(errno));
        fflush(stdout);
        _exit(127);
    }
    close(pipefd[1]);
    gui_log_buffer[0] = '\0';

    while (!reaped || !eof) {
        char chunk[4096];
        ssize_t count;
        while ((count = read(pipefd[0], chunk, sizeof(chunk))) > 0) {
            size_t take = (size_t)count;
            if (take > GUI_LOG_LIMIT - used)
                take = GUI_LOG_LIMIT - used;
            if (take) {
                memcpy(gui_log_buffer + used, chunk, take);
                used += take;
                gui_log_buffer[used] = '\0';
            }
            if (!window_seen &&
                strstr(gui_log_buffer,
                       "using interface module \"qt\"") != NULL) {
                window_seen = 1;
                printf("linux-vlc: GUI window ready\n");
                fflush(stdout);
            }
        }
        if (count == 0) eof = 1;
        else if (errno != EAGAIN && errno != EINTR) {
            printf("linux-vlc: GUI pipe read failed: %s\n", strerror(errno));
            fflush(stdout);
            break;
        }
        if (!reaped) {
            pid_t polled = waitpid(child, &status, WNOHANG);
            if (polled == child) {
                reaped = 1;
            } else if (polled < 0) {
                printf("linux-vlc: waitpid poll failed: %s\n",
                       strerror(errno));
                fflush(stdout);
                break;
            }
        }
        if (!reaped || !eof) usleep(100000);
    }
    close(pipefd[0]);
    if (!reaped && waitpid(child, &status, 0) != child) {
        printf("linux-vlc: waitpid failed: %s\n", strerror(errno));
        fflush(stdout);
        return -1;
    }
    /* Do not touch the VFS while VLC is running: the launcher writes the
     * captured log only after the child has exited. */
    FILE *log_file = fopen(capture, "wb");
    if (log_file != NULL) {
        if (used) (void)fwrite(gui_log_buffer, 1, used, log_file);
        (void)fclose(log_file);
    }
    if (!window_seen) {
        printf("linux-vlc: GUI window marker missing\n");
        fflush(stdout);
    }

    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) {
        printf("linux-vlc: VLC killed by signal %d\n", WTERMSIG(status));
        fflush(stdout);
        return 128 + WTERMSIG(status);
    }
    printf("linux-vlc: raw child status %d\n", status);
    fflush(stdout);
    return -1;
}
#endif

#if !defined(VLC_VERSION_ONLY) && !defined(VLC_MODULE_PROBE)
static int check_wav_file(const char *path)
{
    int fd = open(path, O_RDONLY);
    struct stat info;
    unsigned char header[12];
    size_t got = 0;

    if (fd < 0) return -1;
    if (fstat(fd, &info) != 0) {
        close(fd);
        return -1;
    }
    while (got < sizeof(header)) {
        ssize_t n = read(fd, header + got, sizeof(header) - got);
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        if (n == 0) break;
        got += (size_t)n;
    }
    close(fd);
    if (got != sizeof(header) || info.st_size != (off_t)PROBE_FILE_BYTES ||
        memcmp(header, "RIFF", 4) != 0 || memcmp(header + 8, "WAVE", 4) != 0)
        return -1;
    return 0;
}

/* Read the freshly written fixture from a separate process.  This catches a
 * VFS cache/visibility problem between the launcher and the app before VLC
 * itself is blamed. */
static int probe_wav_child_read(const char *path)
{
    pid_t child = fork();
    int status = 0;

    if (child < 0) return -1;
    if (child == 0) _exit(check_wav_file(path) == 0 ? 0 : 1);
    if (waitpid(child, &status, 0) != child) return -1;
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) return -1;
    return 0;
}

/* VLC's main thread uses glibc sigwait(), which is rt_sigtimedwait(2).  A
 * missing syscall makes sigwait() return immediately; VLC then starts
 * libvlc_release() before the input thread can read the file.  This probe
 * checks the same syscall with a short timeout and no pending signal: Linux
 * returns EAGAIN after the timeout, while an unimplemented syscall returns
 * ENOSYS immediately. */
static int signal_wait_probe(void)
{
    sigset_t set;
    sigset_t previous;
    struct timespec timeout = { .tv_sec = 0, .tv_nsec = 100000000L };
    int result;
    int saved_errno;

    sigemptyset(&set);
    sigaddset(&set, SIGUSR1);
    if (sigprocmask(SIG_BLOCK, &set, &previous) != 0) {
        printf("linux-vlc: sigtimedwait FAIL block errno=%d (%s)\n", errno,
               strerror(errno));
        fflush(stdout);
        return -1;
    }
    errno = 0;
    result = sigtimedwait(&set, NULL, &timeout);
    saved_errno = errno;
    (void)sigprocmask(SIG_SETMASK, &previous, NULL);
    if (result == -1 && saved_errno == EAGAIN) {
        printf("linux-vlc: sigtimedwait PASS\n");
        fflush(stdout);
        return 0;
    }
    printf("linux-vlc: sigtimedwait FAIL result=%d errno=%d (%s)\n", result,
           saved_errno, strerror(saved_errno));
    fflush(stdout);
    return -1;
}
#endif

#if defined(VLC_MODULE_PROBE)
static int module_probe(void)
{
    char *const argv[] = {
        (char *)"vlc", (char *)"--no-color", (char *)"--list", NULL
    };
    const struct {
        const char *name;
        const char *description;
    } required[] = {
        { "gl", "OpenGL video output" },
        { "egl_wl", "EGL extension for OpenGL" },
        { "wl_shm", "Wayland shared memory video output" },
        { "pulse", "Pulseaudio audio output" },
        { "alsa", "ALSA audio output" },
        { "avcodec", "FFmpeg audio/video decoder" },
        { "wav", "WAV demuxer" },
        { "dummy", "Dummy interface" },
    };
    char *text;
    int status = run_vlc(argv, MODULE_LOG);
    int failed = status != 0;

    printf("linux-vlc: module list exit status %d\n", status);
    fflush(stdout);
    if (failed) return status;
    text = read_whole_file(MODULE_LOG);
    if (text == NULL) {
        printf("linux-vlc: cannot read %s\n", MODULE_LOG);
        fflush(stdout);
        return -1;
    }
    for (size_t i = 0; i < sizeof(required) / sizeof(required[0]); ++i) {
        int present = strstr(text, required[i].description) != NULL;
        printf("linux-vlc: module %s %s\n", required[i].name,
               present ? "PASS" : "FAIL");
        fflush(stdout);
        if (!present) failed = 1;
    }
    free(text);
    return failed ? -1 : 0;
}
#endif

int main(int argc, char **argv)
{
    int status;
    int exit_code;

    (void)argc;
    (void)argv;

    marker("linux-vlc: launcher start\n");

    if (make_dir("/tmp", 0700) != 0 ||
        make_dir("/data/users", 0755) != 0 ||
        make_dir(HOME_DIR, 0755) != 0 ||
        make_dir(HOME_DIR "/config", 0700) != 0 ||
        make_dir(HOME_DIR "/cache", 0700) != 0 ||
        make_dir(HOME_DIR "/share", 0700) != 0 ||
        make_dir(HOME_DIR "/run", 0700) != 0 ||
        make_dir(HOME_DIR "/tmp", 0700) != 0) {
        printf("linux-vlc: home setup failed: %s\n", strerror(errno));
        marker("linux-vlc: FAILED home setup\n");
        return 2;
    }

    set_env("HOME", HOME_DIR);
    set_env("USER", "vlc");
    set_env("LOGNAME", "vlc");
    set_env("TMPDIR", "/tmp");
    set_env("XDG_CONFIG_HOME", HOME_DIR "/config");
    set_env("XDG_CACHE_HOME", HOME_DIR "/cache");
    set_env("XDG_DATA_HOME", HOME_DIR "/share");
    set_env("XDG_RUNTIME_DIR", HOME_DIR "/run");
    set_env("XDG_DATA_DIRS", VLC_ROOT "/usr/share:/data/blender/share");
    set_env("PATH", VLC_ROOT "/usr/bin:/data/blender/bin:/usr/bin:/bin");
    set_env("LANG", "C.UTF-8");
    set_env("LC_ALL", "C.UTF-8");
    set_env("LOCPATH", "/data/locale");
    set_env("LD_LIBRARY_PATH",
            VLC_LIB ":" VLC_EXEC_LIB ":" VLC_PULSE_LIB ":" VLC_ROOT "/usr/lib:"
            SYSTEM_LIB);
    set_env("LD_PRELOAD", NONROOT_SHIM);
    set_env("VLC_PLUGIN_PATH", VLC_PLUGIN_DIR);
    set_env("VLC_DATA_PATH", VLC_DATA);
    set_env("MESA_LOADER_DRIVER_OVERRIDE", "virtio_gpu");
    set_env("LIBGL_DRIVERS_PATH", SYSTEM_LIB "/dri");
    set_env("GBM_BACKENDS_PATH", SYSTEM_LIB "/gbm");
    set_env("__EGL_VENDOR_LIBRARY_FILENAMES",
            "/data/blender/egl_vendor.json");
    set_env("EGL_VENDOR_LIBRARY_FILENAMES",
            "/data/blender/egl_vendor.json");
    set_env("FONTCONFIG_FILE", "/data/fonts/fonts.conf");
    set_env("FONTCONFIG_PATH", "/data/fonts");
    set_env("XKB_CONFIG_ROOT", "/data/blender/share/xkb");
    set_env("XKB_DEFAULT_LAYOUT", "us");
    unsetenv("DISPLAY");
    unsetenv("WAYLAND_DISPLAY");
#if defined(VLC_WAYLAND_GUI)
    /* Keep the version/preflight phase independent of Qt.  The Wayland QPA
     * environment is installed only after the launcher has verified the
     * compositor socket, immediately before starting the GUI. */
    unsetenv("QT_PLUGIN_PATH");
    unsetenv("QT_QPA_PLATFORM_PLUGIN_PATH");
    unsetenv("QT_QPA_PLATFORM");
    unsetenv("QT_XKB_CONFIG_ROOT");
    unsetenv("XDG_SESSION_TYPE");
    unsetenv("EGL_PLATFORM");
#endif

    if (preflight() != 0) {
        marker(RESULT_MARKER " FAILED\n");
        return 7;
    }

#if defined(VLC_VERSION_ONLY)
    {
        char *const version_argv[] = {
            (char *)"vlc", (char *)"--no-color", (char *)"--version", NULL
        };
        status = run_vlc(version_argv, NULL);
        printf("linux-vlc: vlc --version exit status %d\n", status);
        fflush(stdout);
        if (status != 0) {
            marker(RESULT_MARKER " FAILED\n");
            return status < 0 ? 3 : status;
        }
        marker(RESULT_MARKER " PASS\n");
        return 0;
    }
#elif defined(VLC_MODULE_PROBE)
    status = module_probe();
    if (status != 0) {
        marker(RESULT_MARKER " FAILED\n");
        return status < 0 ? 4 : status;
    }
    marker(RESULT_MARKER " PASS\n");
    return 0;
#elif defined(VLC_WAYLAND_GUI)
    {
        char *const version_argv[] = {
            (char *)"vlc",
            (char *)"--no-color",
            (char *)"--no-plugins-scan",
            (char *)"--intf", (char *)"dummy",
            (char *)"--no-dbus",
            (char *)"--version",
            NULL
        };
        char *const gui_argv[] = {
            (char *)"vlc",
            (char *)"--no-color",
            (char *)"--no-plugins-scan",
            (char *)"-vv",
            (char *)"--intf", (char *)"qt",
            (char *)"--no-dbus",
            (char *)"--no-video-title-show",
            (char *)"--no-media-library",
            (char *)"--aout", (char *)"dummy",
            (char *)"--no-qt-privacy-ask",
            (char *)"--no-qt-error-dialogs",
            (char *)"--loop",
            (char *)PROBE_WAV,
            NULL
        };
        const struct {
            const char *name;
            const char *text;
        } gui_checks[] = {
            { "interface-qt", "using interface module \"qt\"" },
            { "opened", "successfully opened" },
            { "demux", "using demux module \"wav\"" },
            { "decoder", "using audio decoder module" },
            { "audio-out-dummy", "using audio output module \"adummy\"" },
        };
        char *log_text;
        int playback_failed = 0;

        if (write_probe_wav(PROBE_WAV) != 0) {
            marker(RESULT_MARKER " FAILED\n");
            return 8;
        }
        if (check_wav_file(PROBE_WAV) == 0) {
            printf("linux-vlc: probe-wav PASS bytes=%u path=%s\n",
                   (unsigned)PROBE_FILE_BYTES, PROBE_WAV);
        } else {
            printf("linux-vlc: probe-wav FAIL path=%s\n", PROBE_WAV);
        }
        fflush(stdout);

        printf("linux-vlc: GUI waiting for %s\n", WAYLAND_SOCKET);
        fflush(stdout);
        if (wait_for_path(WAYLAND_SOCKET, 240) != 0) {
            printf("linux-vlc: GUI wayland socket not found\n");
            fflush(stdout);
            marker(RESULT_MARKER " FAILED\n");
            return 10;
        }
        printf("linux-vlc: GUI wayland socket ready\n");
        fflush(stdout);

        printf("linux-vlc: GUI version QT_QPA_PLATFORM=%s WAYLAND_DISPLAY=%s "
               "QT_PLUGIN_PATH=%s\n",
               getenv("QT_QPA_PLATFORM") ? getenv("QT_QPA_PLATFORM") : "(unset)",
               getenv("WAYLAND_DISPLAY") ? getenv("WAYLAND_DISPLAY") : "(unset)",
               getenv("QT_PLUGIN_PATH") ? getenv("QT_PLUGIN_PATH") : "(unset)");
        fflush(stdout);
        status = run_vlc(version_argv, NULL);
        printf("linux-vlc: vlc --version exit status %d\n", status);
        fflush(stdout);
        if (status != 0) {
            marker(RESULT_MARKER " FAILED\n");
            return status < 0 ? 3 : status;
        }
        set_gui_env();

        status = run_vlc_gui(gui_argv, GUI_LOG);
        exit_code = status;
        printf("linux-vlc: GUI exit status %d\n", status);
        fflush(stdout);
        if (status != 0) {
            marker(RESULT_MARKER " FAILED\n");
            return status < 0 ? 4 : status;
        }
        log_text = read_whole_file(GUI_LOG);
        if (log_text == NULL) {
            printf("linux-vlc: cannot read %s\n", GUI_LOG);
            fflush(stdout);
            marker(RESULT_MARKER " FAILED\n");
            return 9;
        }
        for (size_t i = 0;
             i < sizeof(gui_checks) / sizeof(gui_checks[0]); ++i) {
            int present = strstr(log_text, gui_checks[i].text) != NULL;
            printf("linux-vlc: GUI %s %s\n", gui_checks[i].name,
                   present ? "PASS" : "FAIL");
            fflush(stdout);
            if (!present) playback_failed = 1;
        }
        if (playback_failed) {
            size_t log_length = strlen(log_text);
            const char *log_start = log_text;

            printf("linux-vlc: GUI-log path=%s bytes=%zu\n", GUI_LOG,
                   log_length);
            if (log_length > 256U * 1024U)
                log_start = log_text + (log_length - 256U * 1024U);
            fflush(stdout);
            marker("linux-vlc: GUI-log-begin\n");
            (void)fwrite(log_start, 1, strlen(log_start), stdout);
            fflush(stdout);
            marker("linux-vlc: GUI-log-end\n");
        }
        free(log_text);
        if (playback_failed) {
            marker(RESULT_MARKER " FAILED\n");
            return 9;
        }
        marker(RESULT_MARKER " PASS\n");
        return exit_code;
    }
#else
    {
        char *const version_argv[] = {
            (char *)"vlc", (char *)"--no-color", (char *)"--version", NULL
        };
        char *const play_argv[] = {
            (char *)"vlc",
            (char *)"--no-color",
            (char *)"-vv",
            (char *)"--intf", (char *)"dummy",
            (char *)"--no-dbus",
            (char *)"--no-video-title-show",
#if defined(VLC_AUDIO_DIAG_AOUT_FILE)
            (char *)"--aout", (char *)"file",
            (char *)"--audiofile-file", (char *)AOUT_DIAG_PATH,
#else
            (char *)"--aout", (char *)"dummy",
#endif
            (char *)"--vout", (char *)"dummy",
#if defined(VLC_AUDIO_DIAG_AVCODEC)
            (char *)"--codec", (char *)"avcodec",
#elif defined(VLC_AUDIO_DIAG_NO_STRETCH)
            (char *)"--no-audio-time-stretch",
#elif defined(VLC_AUDIO_DIAG_RESAMPLER_UGLY)
            (char *)"--audio-resampler", (char *)"ugly",
#elif defined(VLC_AUDIO_DIAG_CLOCK_SYNC0)
            (char *)"--clock-synchro", (char *)"0",
#elif defined(VLC_NO_AUDIO_DIAG)
            (char *)"--no-audio",
#endif
            (char *)"--play-and-exit",
            (char *)"--no-media-library",
            (char *)PROBE_WAV,
            NULL
        };
#if defined(VLC_AUDIO_DIAG)
        const struct {
            const char *name;
            const char *text;
        } playback_checks[] = {
            { "opened", "successfully opened" },
            { "demux", "using demux module" },
            { "eof", "EOF reached" },
            { "playlist-end", "end of playlist, exiting" },
#if defined(VLC_AUDIO_DIAG_AVCODEC)
            { "decoder-avcodec", "using audio decoder module \"avcodec\"" },
#else
            { "decoder", "using audio decoder module" },
#endif
#if defined(VLC_AUDIO_DIAG_AOUT_FILE)
            { "audio-out-file", "using audio output module \"afile\"" },
#else
            { "audio-out-dummy", "using audio output module \"adummy\"" },
#endif
#if defined(VLC_AUDIO_DIAG_RESAMPLER_UGLY)
            { "audio-resampler-ugly", "using audio resampler module \"ugly\"" },
#endif
        };
#elif defined(VLC_NO_AUDIO_DIAG)
        const struct {
            const char *name;
            const char *text;
        } playback_checks[] = {
            { "opened", "successfully opened" },
            { "demux", "using demux module" },
            { "eof", "EOF reached" },
            { "playlist-end", "end of playlist, exiting" },
        };
#else
        const struct {
            const char *name;
            const char *text;
        } playback_checks[] = {
            { "opened", "successfully opened" },
            { "demux", "using demux module" },
            { "decoder", "using audio decoder module" },
            { "audio-out-dummy", "using audio output module \"adummy\"" },
        };
#endif
        char *log_text;
        int playback_failed = 0;

        (void)signal_wait_probe();

        /* Write the fixture before the version probe so any writeback has the
         * version run's duration to settle, and verify it both in this process
         * and from a freshly forked child. */
        if (write_probe_wav(PROBE_WAV) != 0) {
            marker(RESULT_MARKER " FAILED\n");
            return 8;
        }
        if (check_wav_file(PROBE_WAV) == 0) {
            printf("linux-vlc: probe-wav PASS bytes=%u path=%s\n",
                   (unsigned)PROBE_FILE_BYTES, PROBE_WAV);
        } else {
            printf("linux-vlc: probe-wav FAIL path=%s\n", PROBE_WAV);
        }
        fflush(stdout);

        status = run_vlc(version_argv, NULL);
        printf("linux-vlc: vlc --version exit status %d\n", status);
        fflush(stdout);
        if (status != 0) {
            marker(RESULT_MARKER " FAILED\n");
            return status < 0 ? 3 : status;
        }
        if (probe_wav_child_read(PROBE_WAV) == 0) {
            printf("linux-vlc: probe-wav-child PASS\n");
        } else {
            printf("linux-vlc: probe-wav-child FAIL\n");
        }
        fflush(stdout);

        status = run_vlc(play_argv, PROBE_LOG);
        exit_code = status;
        printf("linux-vlc: headless WAV playback exit status %d\n", status);
        fflush(stdout);
        if (status != 0) {
            marker(RESULT_MARKER " FAILED\n");
            return status < 0 ? 4 : status;
        }
        /* VLC exits 0 even when the input cannot be opened, and a failed or
         * empty input still initializes the dummy audio output.  Require the
         * verbose log to show the input open plus the selected demux/decoder
         * path (the normal probe also requires the dummy audio output; the
         * no-audio diagnostic checks the input/exit path instead). */
        log_text = read_whole_file(PROBE_LOG);
        if (log_text == NULL) {
            printf("linux-vlc: cannot read %s\n", PROBE_LOG);
            fflush(stdout);
            marker(RESULT_MARKER " FAILED\n");
            return 9;
        }
        for (size_t i = 0;
             i < sizeof(playback_checks) / sizeof(playback_checks[0]); ++i) {
            int present = strstr(log_text, playback_checks[i].text) != NULL;
            printf("linux-vlc: playback %s %s\n", playback_checks[i].name,
                   present ? "PASS" : "FAIL");
            fflush(stdout);
            if (!present) playback_failed = 1;
        }
#if defined(VLC_AUDIO_DIAG_NO_STRETCH)
        if (strstr(log_text, "using audio filter module \"scaletempo\"")) {
            printf("linux-vlc: audiodiag scaletempo-present yes\n");
            playback_failed = 1;
        } else {
            printf("linux-vlc: audiodiag scaletempo-present no\n");
        }
        fflush(stdout);
#endif
#if defined(VLC_NO_AUDIO_DIAG)
        printf("linux-vlc: noaudio decoder-present %s\n",
               strstr(log_text, "using audio decoder module") ? "yes" : "no");
        printf("linux-vlc: noaudio audio-out-dummy-present %s\n",
               strstr(log_text, "using audio output module \"adummy\"")
                   ? "yes" : "no");
        fflush(stdout);
#endif
        if (playback_failed) {
            size_t log_length = strlen(log_text);
            const char *log_start = log_text;

            printf("linux-vlc: playback-log path=%s bytes=%zu\n", PROBE_LOG,
                   log_length);
            if (log_length > 256U * 1024U)
                log_start = log_text + (log_length - 256U * 1024U);
            fflush(stdout);
            marker("linux-vlc: playback-log-begin\n");
            (void)fwrite(log_start, 1, strlen(log_start), stdout);
            fflush(stdout);
            marker("linux-vlc: playback-log-end\n");
        }
        free(log_text);
        if (playback_failed) {
            marker(RESULT_MARKER " FAILED\n");
            return 9;
        }
        marker(RESULT_MARKER " PASS\n");
        return exit_code;
    }
#endif
}
