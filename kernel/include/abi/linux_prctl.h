#ifndef KERNEL_ABI_LINUX_PRCTL_H
#define KERNEL_ABI_LINUX_PRCTL_H

/* Common Linux prctl(2) option numbers used by the OS compatibility slice. */
enum {
    LINUX_PR_GET_DUMPABLE = 3,
    LINUX_PR_SET_DUMPABLE = 4,
    LINUX_PR_SET_NAME = 15,
    LINUX_PR_GET_NAME = 16,
    LINUX_PR_GET_SECCOMP = 21,
    LINUX_PR_SET_SECCOMP = 22,
    LINUX_PR_SET_NO_NEW_PRIVS = 38,
    LINUX_PR_GET_NO_NEW_PRIVS = 39,
};

#endif
