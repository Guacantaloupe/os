#define _GNU_SOURCE
#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* Dynamic glibc probe for clone3 + CLONE_VM|CLONE_VFORK process creation.
 * glibc posix_spawn uses clone3(CLONE_VM|CLONE_VFORK|CLONE_CLEAR_SIGHAND) and
 * glibc vfork uses SYS_vfork; both must suspend the parent until the child
 * execs or exits, while sharing the parent's address space. */
static char child_path[] = "/ext/linux-exec-child";
static char child_arg1[] = "argument-ok";
static char child_env0[] = "EXEC_TEST=present";
static char *child_argv[] = { child_path, child_arg1, NULL };
static char *child_envp[] = { child_env0, NULL };

static const char start_marker[] = "glibc spawn probe: starting\n";
static const char spawn_pass[] = "glibc spawn probe: posix_spawn PASS\n";
static const char spawn_wait_pass[] =
    "glibc spawn probe: posix_spawn wait PASS\n";
static const char vfork_pass[] = "glibc spawn probe: vfork PASS\n";
static const char vfork_wait_pass[] =
    "glibc spawn probe: vfork wait PASS\n";
static const char final_pass[] = "glibc spawn probe: PASS\n";
static const char fail_marker[] = "glibc spawn probe: FAIL\n";

static void marker(const char *text) {
    ssize_t ignored = write(1, text, strlen(text));
    (void)ignored;
}

static int fail_with(const char *what, int error) {
    char line[192];
    int length = snprintf(line, sizeof(line),
        "glibc spawn probe: FAIL at %s value=%d\n", what, error);
    if (length > 0) {
        ssize_t ignored = write(1, line, (size_t)length);
        (void)ignored;
    }
    marker(fail_marker);
    return 1;
}

static int wait_child(pid_t child, const char *what) {
    int status = 0;
    pid_t reaped = waitpid(child, &status, 0);
    if (reaped != child) return fail_with(what, errno);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        return fail_with(what, status);
    return 0;
}

int main(void) {
    marker(start_marker);

    /* 1. glibc posix_spawn: clone3 with CLONE_VM|CLONE_VFORK and a separate
     * child stack. The child must exec /ext/linux-exec-child successfully. */
    pid_t child = -1;
    int spawn_result = posix_spawn(&child, child_path, NULL, NULL,
                                   child_argv, child_envp);
    if (spawn_result != 0) return fail_with("posix_spawn", spawn_result);
    marker(spawn_pass);
    if (wait_child(child, "posix_spawn wait") != 0) return 1;
    marker(spawn_wait_pass);

    /* 2. glibc vfork (SYS_vfork): shares the parent stack/address space and
     * blocks the parent until the child's execve replaces its image. */
    child = vfork();
    if (child < 0) return fail_with("vfork", errno);
    if (child == 0) {
        execve(child_path, child_argv, child_envp);
        _exit(127);
    }
    marker(vfork_pass);
    if (wait_child(child, "vfork wait") != 0) return 1;
    marker(vfork_wait_pass);

    marker(final_pass);
    return 0;
}
