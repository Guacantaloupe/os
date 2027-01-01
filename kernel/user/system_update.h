#ifndef OS_USER_SYSTEM_UPDATE_H
#define OS_USER_SYSTEM_UPDATE_H

#include "../include/abi/system_update.h"

enum {
    OS_UPDATE_OK = 0,
    OS_UPDATE_NOT_FOUND = 1,
    OS_UPDATE_INVALID = 2,
    OS_UPDATE_IO = 3,
    OS_UPDATE_BUILD_NOT_NEWER = 4,
    OS_UPDATE_NO_STAGED = 5,
    OS_UPDATE_NO_PREVIOUS = 6,
};

/* Validate a local package without staging it.  current_build == 0 skips the
 * "newer than the running system" check (used when displaying a package). */
int os_update_validate_package(const char *package_path, uint32_t current_build,
                               os_system_update_package_v1_t *header_out);

/* Validate, copy and publish a staged slot.  The active slot is untouched.
 * Returns OS_UPDATE_*; on failure no slot is changed. */
int os_update_stage(const char *package_path, const char *root,
                    uint32_t current_build,
                    os_system_update_package_v1_t *header_out);

/* Promote staged -> active, keeping the old active as previous.  A failure
 * restores the old active slot. */
int os_update_apply(const char *root);

/* Restore previous -> active after a failed verification. */
int os_update_rollback(const char *root);

/* A verified boot keeps active and discards previous. */
int os_update_confirm(const char *root);

/* Read the manifest of the active slot. */
int os_update_active_manifest(const char *root,
                              os_system_update_package_v1_t *header_out);

#endif
