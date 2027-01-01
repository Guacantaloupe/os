#define _GNU_SOURCE
#include <errno.h>
#include <execinfo.h>
#include <fcntl.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

static void write_decimal(int fd, int value) {
    char digits[16];
    int count = 0;
    unsigned int magnitude = value < 0 ? 0U - (unsigned int)value
                                       : (unsigned int)value;
    do {
        digits[count++] = (char)('0' + magnitude % 10U);
        magnitude /= 10U;
    } while (magnitude);
    if (value < 0)
        (void)write(fd, "-", 1);
    while (count)
        (void)write(fd, &digits[--count], 1);
}

/* Diagnostic LD_PRELOAD for the VS Code OS gate.  Node's fatal paths call
 * abort() without consistently printing to stderr on this kernel; this
 * handler records a small backtrace and the process maps before the default
 * SIGABRT action terminates the thread group. */
static void on_abort(int signal_number) {
    static const char heading[] = "\nABORT_PROBE: SIGABRT errno=";
    int saved_errno = errno;
    (void)signal_number;
    (void)write(1, heading, sizeof(heading) - 1);
    write_decimal(1, saved_errno);
    (void)write(1, "\n", 1);
    void *frames[64];
    int count = backtrace(frames, 64);
    backtrace_symbols_fd(frames, count, 1);
    int fd = open("/proc/self/maps", O_RDONLY);
    if (fd >= 0) {
        static const char maps_heading[] = "ABORT_PROBE: MAPS\n";
        (void)write(1, maps_heading, sizeof(maps_heading) - 1);
        char buffer[4096];
        ssize_t got;
        while ((got = read(fd, buffer, sizeof(buffer))) > 0)
            (void)write(1, buffer, (size_t)got);
        close(fd);
    }
    _exit(134);
}

__attribute__((constructor)) static void install_abort_probe(void) {
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = on_abort;
    sigemptyset(&action.sa_mask);
    (void)sigaction(SIGABRT, &action, 0);
}
