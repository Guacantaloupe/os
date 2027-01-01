#ifndef KERNEL_SYSTEM_PATHS_H
#define KERNEL_SYSTEM_PATHS_H

/* Paths holding session credentials and boot-health records are reachable
 * only through their kernel-gated syscalls.  Every VFS permission check uses
 * this one predicate so a new caller cannot accidentally expose them. */
#include "session_credential.h"
#include "user_account.h"
#include "system_boot.h"

static inline int os_system_path_reserved(const char *path) {
    return session_credential_path_reserved(path) ||
           user_account_path_reserved(path) ||
           system_boot_path_reserved(path);
}

#endif
