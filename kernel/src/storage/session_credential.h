#ifndef KERNEL_SESSION_CREDENTIAL_H
#define KERNEL_SESSION_CREDENTIAL_H

#include "../../include/abi/session_credential.h"
#include "../string.h"

/* This prefix is reserved from all user-space filesystem operations. */
static inline int session_credential_path_reserved(const char *path) {
    static const char prefix[] = "/data/.os-session-credential-";
    return path && strlen(path) >= sizeof(prefix) - 1U &&
           memcmp(path, prefix, sizeof(prefix) - 1U) == 0;
}

/* The caller holds the kernel VFS serializer for the entire operation. */
int session_credential_load(os_session_credential_v1_t *credential);
int session_credential_create(const os_session_credential_v1_t *credential);
int session_credential_replace(const os_session_credential_v1_t *credential);

#endif
