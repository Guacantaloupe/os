/*
 * W3 Linux-side origin for the OS Wine console proof.
 *
 * The OS boots this static ELF as the linux:smoke module. It prepares a
 * per-user 64-bit Wine prefix on /data, starts wineboot, runs the unmodified
 * win32-console-x86_64 probe through the built Wine 11.0 loader, then asks
 * wineserver to exit. The launcher is intentionally small and prints every
 * step so a failing OS ABI interface is visible in the serial log.
 *
 * This is a compatibility-gate harness, not a Wine runtime claim. It does not
 * patch or unpack SteamSetup.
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

#if defined(W3_WINE_DEBUG_CHANNELS)
#define W3_STRINGIFY2(...) #__VA_ARGS__
#define W3_STRINGIFY(...) W3_STRINGIFY2(__VA_ARGS__)
#endif

#define WINE_ROOT "/data/system/wine/11.0"
#define WINE_LOADER WINE_ROOT "/bin/wine"
#define WINEBOOT WINE_ROOT "/bin/wineboot"
#define WINESERVER WINE_ROOT "/bin/wineserver"
#define PROBE "/data/tests/wine-console-x86_64.exe"
#define PREFIX "/data/users/w3/wineprefixes/w3"
#define HOME_DIR "/data/users/w3"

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

static int remove_tree(const char *path)
{
    struct stat info;
    if (lstat(path, &info) != 0)
        return errno == ENOENT ? 0 : -1;
    if (!S_ISDIR(info.st_mode))
        return unlink(path) == 0 || errno == ENOENT ? 0 : -1;
    DIR *directory = opendir(path);
    if (!directory) return -1;
    int result = 0;
    struct dirent *entry;
    while ((entry = readdir(directory)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) continue;
        char child[4096];
        int length = snprintf(child, sizeof(child), "%s/%s", path,
                              entry->d_name);
        if (length <= 0 || (size_t)length >= sizeof(child)) {
            result = -1;
            continue;
        }
        if (remove_tree(child) != 0) result = -1;
    }
    closedir(directory);
    if (rmdir(path) != 0 && errno != ENOENT) result = -1;
    return result;
}

/* Start each run from a fresh prefix so Wine performs its first-run setup and
 * creates dosdevices/c: and dosdevices/z: itself. The shared data disk would
 * otherwise retain an empty dosdevices directory from an earlier attempt, and
 * Wine's mkdir(EEXIST) path would never create the drive links. */
static int clean_directory(const char *path)
{
    DIR *directory = opendir(path);
    if (!directory) return -1;
    int result = 0;
    struct dirent *entry;
    while ((entry = readdir(directory)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) continue;
        char child[4096];
        int length = snprintf(child, sizeof(child), "%s/%s", path,
                              entry->d_name);
        if (length <= 0 || (size_t)length >= sizeof(child)) {
            result = -1;
            continue;
        }
        if (remove_tree(child) != 0) result = -1;
    }
    closedir(directory);
    return result;
}

static int run_program(const char *label, const char *path, char *const argv[])
{
    pid_t child;
    int status = 0;

    printf("linux-wine: running %s: %s\n", label, path);
    fflush(stdout);
    child = fork();
    if (child < 0) {
        printf("linux-wine: fork failed for %s: %s\n", label, strerror(errno));
        fflush(stdout);
        return -1;
    }
    if (child == 0) {
        execv(path, argv);
        printf("linux-wine: exec failed for %s: %s\n", path, strerror(errno));
        fflush(stdout);
        _exit(127);
    }
    if (waitpid(child, &status, 0) != child) {
        printf("linux-wine: waitpid failed for %s: %s\n", label, strerror(errno));
        fflush(stdout);
        return -1;
    }
    if (WIFEXITED(status)) {
        printf("linux-wine: %s exit status %d\n", label, WEXITSTATUS(status));
        fflush(stdout);
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        printf("linux-wine: %s killed by signal %d\n", label, WTERMSIG(status));
        fflush(stdout);
        return 128 + WTERMSIG(status);
    }
    printf("linux-wine: %s ended with raw status %d\n", label, status);
    fflush(stdout);
    return -1;
}

static void set_env(const char *name, const char *value)
{
    if (setenv(name, value, 1) != 0) {
        printf("linux-wine: setenv %s failed: %s\n", name, strerror(errno));
        fflush(stdout);
    }
}

#if defined(W3_STATE_DIAGNOSTIC) && W3_STATE_DIAGNOSTIC
static void diag_path(const char *when, const char *label, const char *path)
{
    struct stat info;
    if (lstat(path, &info) != 0) {
        printf("linux-wine: state %s %s (%s) lstat=-1 errno=%d\n",
               when, label, path, errno);
        fflush(stdout);
        return;
    }
    printf("linux-wine: state %s %s (%s) mode=%06o dev=%llu ino=%llu "
           "uid=%llu size=%lld\n",
           when, label, path, (unsigned int)(info.st_mode & 0177777U),
           (unsigned long long)info.st_dev,
           (unsigned long long)info.st_ino,
           (unsigned long long)info.st_uid,
           (long long)info.st_size);
    fflush(stdout);
}

static void diag_list(const char *when, const char *label, const char *path)
{
    DIR *dir = opendir(path);
    if (!dir) {
        printf("linux-wine: state %s %s list (%s) opendir=-1 errno=%d\n",
               when, label, path, errno);
        fflush(stdout);
        return;
    }
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) continue;
        printf("linux-wine: state %s %s entry=%s\n",
               when, label, entry->d_name);
        fflush(stdout);
    }
    closedir(dir);
}

static void diag_state(const char *when)
{
    diag_path(when, "tmp", "/tmp");
    diag_path(when, "base", "/tmp/.wine-0");
    struct stat prefix;
    if (stat(PREFIX, &prefix) == 0) {
        char server[256];
        char lock[288];
        char socket_path[288];
        snprintf(server, sizeof(server),
                 "/tmp/.wine-0/server-%llx-%llx",
                 (unsigned long long)prefix.st_dev,
                 (unsigned long long)prefix.st_ino);
        snprintf(lock, sizeof(lock), "%s/lock", server);
        snprintf(socket_path, sizeof(socket_path), "%s/socket", server);
        diag_path(when, "prefix-derived-server", server);
        diag_path(when, "prefix-derived-lock", lock);
        diag_path(when, "prefix-derived-socket", socket_path);
    } else {
        printf("linux-wine: state %s prefix (%s) stat=-1 errno=%d\n",
               when, PREFIX, errno);
        fflush(stdout);
    }
    diag_path(when, "server-0-e23", "/tmp/.wine-0/server-0-e23");
    diag_path(when, "lock-0-e23", "/tmp/.wine-0/server-0-e23/lock");
    diag_path(when, "socket-0-e23", "/tmp/.wine-0/server-0-e23/socket");
    diag_list(when, "base", "/tmp/.wine-0");
    diag_list(when, "server-0-e23", "/tmp/.wine-0/server-0-e23");
}
#endif

int main(int argc, char **argv)
{
    int status;
    char *boot_argv[] = { (char *)WINEBOOT, "--init", NULL };
    char *probe_argv[] = { (char *)WINE_LOADER, (char *)PROBE, NULL };
    char *server_argv[] = { (char *)WINESERVER, "-k", NULL };
    int tmp_result;

    (void)argc;
    (void)argv;

    marker("linux-wine: launcher start\n");

    /* Wine's Linux server directory is hardcoded to /tmp/.wine-uid/... .
     * The root FAT mount is the only root in this slice; create /tmp even if
     * its FAT mode check later rejects the server directory. */
    tmp_result = make_dir("/tmp", 0700);
    printf("linux-wine: /tmp mkdir result=%d errno=%d (%s)\n",
           tmp_result, tmp_result ? errno : 0,
           tmp_result ? strerror(errno) : "ok");
    fflush(stdout);

    if (make_dir("/data/users", 0755) != 0 ||
        make_dir(HOME_DIR, 0755) != 0 ||
        make_dir(HOME_DIR "/wineprefixes", 0755) != 0 ||
        make_dir(PREFIX, 0700) != 0 ||
        make_dir(HOME_DIR "/tmp", 0700) != 0 ||
        make_dir(HOME_DIR "/run", 0700) != 0) {
        printf("linux-wine: prefix setup failed: %s\n", strerror(errno));
        fflush(stdout);
        return 2;
    }
    marker("linux-wine: prefix directories ready\n");

    if (clean_directory(PREFIX) != 0) {
        printf("linux-wine: prefix cleanup failed: %s\n", strerror(errno));
        fflush(stdout);
        return 2;
    }
    marker("linux-wine: prefix cleaned for first-run initialization\n");

    set_env("HOME", HOME_DIR);
    set_env("USER", "w3");
    set_env("PATH", WINE_ROOT "/bin:/bin");
    set_env("WINEARCH", "wow64");
    set_env("WINEPREFIX", PREFIX);
    set_env("WINESERVER", WINESERVER);
    set_env("WINEDLLPATH", WINE_ROOT "/lib/wine");
#if defined(W3_WINE_DEBUG_CHANNELS)
    /* Diagnostic build: caller-supplied WINEDEBUG channel list.  The build
     * script passes tokens (e.g. +sync,+wineboot) and stringifies them here
     * to avoid Windows command-line quote stripping. */
    set_env("WINEDEBUG", W3_STRINGIFY(W3_WINE_DEBUG_CHANNELS));
#elif defined(W3_WINE_LOADER_DEBUG) && W3_WINE_LOADER_DEBUG
    /* Diagnostic build: trace module/DLL resolution and all error channels
     * so the kernel32/loader failure has an explicit dependency reason. */
    set_env("WINEDEBUG", "+loaddll,+module,err+all");
#elif defined(W3_WINE_DEBUG_LEVEL) && W3_WINE_DEBUG_LEVEL
    /* Diagnostic build: leave WINEDEBUG at Wine's default so fatal loader
     * errors and server diagnostics are visible on the serial log. */
#else
    set_env("WINEDEBUG", "-all");
#endif
    set_env("WINEDLLOVERRIDES", "mscoree,mshtml=");
    set_env("TMPDIR", HOME_DIR "/tmp");
    set_env("TMP", HOME_DIR "/tmp");
    set_env("TEMP", HOME_DIR "/tmp");
    set_env("XDG_RUNTIME_DIR", HOME_DIR "/run");

#if defined(W3_STATE_DIAGNOSTIC) && W3_STATE_DIAGNOSTIC
    diag_state("before wineboot");
#endif
    status = run_program("wineboot --init", WINEBOOT, boot_argv);
    printf("linux-wine: wineboot status=%d\n", status);
    fflush(stdout);
#if defined(W3_STATE_DIAGNOSTIC) && W3_STATE_DIAGNOSTIC
    diag_state("after wineboot");
#endif

    status = run_program("x86_64 console probe", WINE_LOADER, probe_argv);
    printf("linux-wine: console status=%d\n", status);
    fflush(stdout);
#if defined(W3_STATE_DIAGNOSTIC) && W3_STATE_DIAGNOSTIC
    diag_state("after console probe");
#endif

    (void)run_program("wineserver -k", WINESERVER, server_argv);

    if (status == 0) marker("linux-wine: W3 console probe exit 0\n");
    else marker("linux-wine: W3 console probe FAILED\n");
    return status == 0 ? 0 : 1;
}
