#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* Dynamic glibc probe for the G3 process slice: fork a separate address
 * space, wait for a direct exit status, exec the pinned Linux child image,
 * and verify getppid bookkeeping in a forked child. */
static const char fork_pass[] = "glibc fork probe: fork PASS\n";
static const char exit_pass[] =
    "glibc fork probe: wait exit status 42 PASS\n";
static const char exec_pass[] =
    "glibc fork probe: fork+exec+wait child PASS\n";
static const char ppid_pass[] = "glibc fork probe: child getppid PASS\n";
static const char final_pass[] = "glibc fork probe: PASS\n";
static const char fail_marker[] = "glibc fork probe: FAIL\n";

static void marker(const char *text) {
    size_t length = strlen(text);
    ssize_t ignored = write(1, text, length);
    (void)ignored;
}

static int fail_with(const char *what, int error) {
    char line[192];
    int length = snprintf(line, sizeof(line),
        "glibc fork probe: FAIL at %s errno=%d\n", what, error);
    if (length > 0) {
        ssize_t ignored = write(1, line, (size_t)length);
        (void)ignored;
    }
    marker(fail_marker);
    return 1;
}

int main(void) {
    marker("glibc fork probe: starting\n");

    /* 1. fork + raw exit status. */
    pid_t child = fork();
    if (child < 0) return fail_with("fork-exit", errno);
    if (child == 0) _exit(42);
    int status = 0;
    pid_t reaped = waitpid(child, &status, 0);
    if (reaped != child) return fail_with("wait-exit", errno);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 42)
        return fail_with("status-exit", status);
    marker(fork_pass);
    marker(exit_pass);

    /* 2. fork + execve of the existing static 64-bit Linux child image. */
    child = fork();
    if (child < 0) return fail_with("fork-exec", errno);
    if (child == 0) {
        static const char path[] = "/ext/linux-exec-child";
        static const char arg0[] = "/ext/linux-exec-child";
        static const char arg1[] = "argument-ok";
        static const char env0[] = "EXEC_TEST=present";
        const char *exec_argv[] = { arg0, arg1, NULL };
        const char *exec_envp[] = { env0, NULL };
        execve(path, (char *const *)exec_argv, (char *const *)exec_envp);
        _exit(127);
    }
    status = 0;
    reaped = waitpid(child, &status, 0);
    if (reaped != child) return fail_with("wait-exec", errno);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        return fail_with("status-exec", status);
    marker(exec_pass);

    /* 3. getppid in a forked child must report the parent's pid. */
    pid_t parent_pid = getpid();
    child = fork();
    if (child < 0) return fail_with("fork-ppid", errno);
    if (child == 0) _exit(getppid() == parent_pid ? 0 : 99);
    status = 0;
    reaped = waitpid(child, &status, 0);
    if (reaped != child) return fail_with("wait-ppid", errno);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        return fail_with("status-ppid", status);
    marker(ppid_pass);

    marker(final_pass);
    return 0;
}
