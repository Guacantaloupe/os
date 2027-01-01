#ifndef KERNEL_USER_ACCOUNT_H
#define KERNEL_USER_ACCOUNT_H

#include "../../include/abi/user_account.h"
#include "../string.h"

/* The prefix is reserved from every user-space VFS operation. */
static inline int user_account_path_reserved(const char *path) {
    static const char prefix[] = "/data/system/.os-account-";
    return path && strlen(path) >= sizeof(prefix) - 1U &&
           memcmp(path, prefix, sizeof(prefix) - 1U) == 0;
}

/* Caller holds the kernel VFS serializer for the whole operation. */
int user_account_load(os_user_account_v1_t *account);
int user_account_create(const os_user_account_v1_t *account);
int user_account_replace(const os_user_account_v1_t *account);

#endif
