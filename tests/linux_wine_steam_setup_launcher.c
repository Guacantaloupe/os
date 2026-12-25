/*
 * Linux-side origin for the OS SteamSetup S2 staging attempt.
 *
 * Compiled twice: normal (no installer arguments, first-window mode) and
 * silent (/S). The launcher runs under linux:smoke, uses the Wine 11.0
 * Wayland GUI runtime, starts from a clean per-mode prefix, and runs the exact
 * original SteamSetup.exe from its Windows-visible Z: path. It never unpacks,
 * rewrites or substitutes the installer.
 *
 * This is a test harness, not an S2 pass. Normal mode leaves the installer open
 * for external QMP screenshot/control-text evidence. Silent mode records the
 * installer exit status and a file-side-effect check; registry, shortcuts and
 * the SteamService.child result still need separate S2 acceptance checks.
 */
#define _GNU_SOURCE

#include <dirent.h>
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
#define HOME_DIR "/data/users/w3"
#define WAYLAND_SOCKET "/os-wayland-0"
#define FONTCONFIG_CONF "/data/system/fontconfig/fonts.conf"
#define STEAM_EXE_UNIX "/data/tests/SteamSetup.exe"
#define STEAM_EXE_WINDOWS "Z:\\data\\tests\\SteamSetup.exe"
#define STEAM_EXE_BYTES 2380800LL

#if defined(W7_STEAM_SILENT) && W7_STEAM_SILENT
#define STEAM_MODE "silent"
#define STEAM_PREFIX HOME_DIR "/wineprefixes/w7steam-silent"
#else
#define STEAM_MODE "normal"
#define STEAM_PREFIX HOME_DIR "/wineprefixes/w7steam-normal"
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

static int directory_is_empty(const char *path)
{
    DIR *directory = opendir(path);
    struct dirent *entry;
    int empty = 1;

    if (!directory) return -1;
    while ((entry = readdir(directory)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) continue;
        empty = 0;
        break;
    }
    closedir(directory);
    return empty;
}

static int count_public_texts(const char *install_dir)
{
    char path[512];
    DIR *directory;
    struct dirent *entry;
    int count = 0;

    if (snprintf(path, sizeof(path), "%s/public", install_dir) >=
        (int)sizeof(path)) return -1;
    directory = opendir(path);
    if (!directory) return 0;
    while ((entry = readdir(directory)) != NULL) {
        size_t length = strlen(entry->d_name);
        if (length > 5 &&
            strncmp(entry->d_name, "steambootstrapper_", 18) == 0 &&
            strcmp(entry->d_name + length - 4, ".txt") == 0)
            ++count;
    }
    closedir(directory);
    return count;
}

static void report_install_dir(const char *path)
{
    struct stat info;
    int present = 0;
    int steam = 0;
    int uninstall = 0;
    int service = 0;
    int public_texts;
    char child[512];

    if (stat(path, &info) == 0 && S_ISDIR(info.st_mode)) present = 1;
    if (snprintf(child, sizeof(child), "%s/Steam.exe", path) <
        (int)sizeof(child)) {
        if (stat(child, &info) == 0 && S_ISREG(info.st_mode)) steam = 1;
    }
    if (snprintf(child, sizeof(child), "%s/uninstall.exe", path) <
        (int)sizeof(child)) {
        if (stat(child, &info) == 0 && S_ISREG(info.st_mode)) uninstall = 1;
    }
    if (snprintf(child, sizeof(child), "%s/bin/SteamService.exe", path) <
        (int)sizeof(child)) {
        if (stat(child, &info) == 0 && S_ISREG(info.st_mode)) service = 1;
    }
    public_texts = count_public_texts(path);
    printf("linux-wine-steam: silent-install-dir=%s present=%d Steam.exe=%d "
           "uninstall.exe=%d bin/SteamService.exe=%d public_texts=%d\n",
           path, present, steam, uninstall, service, public_texts);
    fflush(stdout);
}

static int check_steam_exe(void)
{
    struct stat info;
    unsigned char magic[2] = {0, 0};
    int fd;

    if (stat(STEAM_EXE_UNIX, &info) != 0) {
        printf("linux-wine-steam: exe %s stat=-1 errno=%d\n",
               STEAM_EXE_UNIX, errno);
        fflush(stdout);
        return 0;
    }
    printf("linux-wine-steam: exe %s bytes=%lld expected_bytes=%lld "
           "windows_path=%s\n",
           STEAM_EXE_UNIX, (long long)info.st_size,
           (long long)STEAM_EXE_BYTES, STEAM_EXE_WINDOWS);
    fflush(stdout);
    if (info.st_size != STEAM_EXE_BYTES) return 0;
    fd = open(STEAM_EXE_UNIX, O_RDONLY);
    if (fd < 0) {
        printf("linux-wine-steam: exe open=-1 errno=%d\n", errno);
        fflush(stdout);
        return 0;
    }
    if (read(fd, magic, sizeof(magic)) != (ssize_t)sizeof(magic)) {
        close(fd);
        printf("linux-wine-steam: exe magic read failed\n");
        fflush(stdout);
        return 0;
    }
    close(fd);
    printf("linux-wine-steam: exe mz=%d\n",
           magic[0] == 'M' && magic[1] == 'Z' ? 1 : 0);
    fflush(stdout);
    return magic[0] == 'M' && magic[1] == 'Z';
}

static int run_program(const char *label, const char *path, char *const argv[])
{
    pid_t child;
    int status = 0;

    printf("linux-wine-steam: running %s: %s\n", label, path);
    fflush(stdout);
    child = fork();
    if (child < 0) {
        printf("linux-wine-steam: fork failed for %s: %s\n", label, strerror(errno));
        fflush(stdout);
        return -1;
    }
    if (child == 0) {
        execv(path, argv);
        printf("linux-wine-steam: exec failed for %s: %s\n", path, strerror(errno));
        fflush(stdout);
        _exit(127);
    }
    if (waitpid(child, &status, 0) != child) {
        printf("linux-wine-steam: waitpid failed for %s: %s\n", label, strerror(errno));
        fflush(stdout);
        return -1;
    }
    if (WIFEXITED(status)) {
        printf("linux-wine-steam: %s exit status %d\n", label, WEXITSTATUS(status));
        fflush(stdout);
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        printf("linux-wine-steam: %s killed by signal %d\n", label, WTERMSIG(status));
        fflush(stdout);
        return 128 + WTERMSIG(status);
    }
    printf("linux-wine-steam: %s ended with raw status %d\n", label, status);
    fflush(stdout);
    return -1;
}

static void set_env(const char *name, const char *value)
{
    if (setenv(name, value, 1) != 0) {
        printf("linux-wine-steam: setenv %s failed: %s\n", name, strerror(errno));
        fflush(stdout);
    }
}

static void wait_for_wayland_socket(void)
{
    int attempt;
    for (attempt = 0; attempt < 100; ++attempt) {
        struct stat info;
        if (lstat(WAYLAND_SOCKET, &info) == 0 && S_ISSOCK(info.st_mode)) {
            printf("linux-wine-steam: wayland-socket ready after %d ms mode=%06o\n",
                   attempt * 100, (unsigned int)(info.st_mode & 0177777U));
            fflush(stdout);
            return;
        }
        usleep(100000U);
    }
    marker("linux-wine-steam: wayland-socket not visible after 10000 ms\n");
}

int main(int argc, char **argv)
{
    int status;
    int clean;
    int side_effect_present = 0;
    char *boot_argv[] = { (char *)WINEBOOT, "--init", NULL };
#if defined(W7_STEAM_SILENT) && W7_STEAM_SILENT
    char *installer_argv[] = {
        (char *)WINE_LOADER, (char *)STEAM_EXE_WINDOWS, (char *)"/S", NULL
    };
#else
    char *installer_argv[] = {
        (char *)WINE_LOADER, (char *)STEAM_EXE_WINDOWS, NULL
    };
#endif
    char *server_argv[] = { (char *)WINESERVER, "-k", NULL };
    const char *install_dirs[] = {
        STEAM_PREFIX "/drive_c/Program Files (x86)/Steam",
        STEAM_PREFIX "/drive_c/Program Files/Steam",
        NULL
    };
    int i;

    (void)argc;
    (void)argv;

    printf("linux-wine-steam: launcher start mode=%s prefix=%s\n",
           STEAM_MODE, STEAM_PREFIX);
    fflush(stdout);

    wait_for_wayland_socket();
    if (make_dir("/tmp", 0700) != 0 ||
        make_dir("/data/users", 0755) != 0 ||
        make_dir(HOME_DIR, 0755) != 0 ||
        make_dir(HOME_DIR "/wineprefixes", 0755) != 0 ||
        make_dir(STEAM_PREFIX, 0700) != 0 ||
        make_dir(HOME_DIR "/tmp", 0700) != 0 ||
        make_dir(HOME_DIR "/run", 0700) != 0 ||
        make_dir(HOME_DIR "/fontcache", 0700) != 0) {
        printf("linux-wine-steam: prefix setup failed: %s\n", strerror(errno));
        fflush(stdout);
        marker("linux-wine-steam: FAILED stage=setup\n");
        return 2;
    }
    clean = directory_is_empty(STEAM_PREFIX);
    printf("linux-wine-steam: prefix-clean=%d\n", clean);
    fflush(stdout);
    if (clean != 1) {
        marker("linux-wine-steam: FAILED stage=prefix-not-clean\n");
        return 3;
    }
    if (!check_steam_exe()) {
        marker("linux-wine-steam: FAILED stage=exe-check\n");
        return 4;
    }

    set_env("HOME", HOME_DIR);
    set_env("USER", "w3");
    set_env("PATH", WINE_ROOT "/bin:/bin");
    set_env("WINEARCH", "wow64");
    set_env("WINEPREFIX", STEAM_PREFIX);
    set_env("WINESERVER", WINESERVER);
    set_env("WINEDLLPATH", WINE_ROOT "/lib/wine");
#if defined(W7_WINE_DEBUG_LEVEL) && W7_WINE_DEBUG_LEVEL
    /* Diagnostic build: keep Wine's default debug output. */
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

    status = run_program("wineboot --init", WINEBOOT, boot_argv);
    printf("linux-wine-steam: wineboot --init exit status %d\n", status);
    fflush(stdout);
    if (status != 0) {
        marker("linux-wine-steam: FAILED stage=wineboot\n");
        return 5;
    }

#if defined(W7_STEAM_SILENT) && W7_STEAM_SILENT
    status = run_program("SteamSetup /S", WINE_LOADER, installer_argv);
    printf("linux-wine-steam: silent installer exit status %d\n", status);
    fflush(stdout);
    for (i = 0; install_dirs[i]; ++i) {
        struct stat info;
        char child[512];
        report_install_dir(install_dirs[i]);
        if (snprintf(child, sizeof(child), "%s/Steam.exe", install_dirs[i]) <
            (int)sizeof(child) &&
            stat(child, &info) == 0 && S_ISREG(info.st_mode))
            side_effect_present = 1;
    }
    printf("linux-wine-steam: silent-install Steam.exe-present=%d\n",
           side_effect_present);
    fflush(stdout);
    (void)run_program("wineserver -k", WINESERVER, server_argv);
    if (status == 0 && side_effect_present)
        marker("linux-wine-steam: S2 silent attempt completed exit 0\n");
    else
        marker("linux-wine-steam: S2 silent attempt FAILED\n");
    return (status == 0 && side_effect_present) ? 0 : 1;
#else
    status = run_program("SteamSetup normal (first-window mode)", WINE_LOADER,
                         installer_argv);
    printf("linux-wine-steam: normal installer exit status %d\n", status);
    fflush(stdout);
    (void)run_program("wineserver -k", WINESERVER, server_argv);
    marker("linux-wine-steam: normal installer process exited\n");
    return status == 0 ? 0 : 1;
#endif
}
