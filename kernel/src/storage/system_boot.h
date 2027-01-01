#ifndef KERNEL_SYSTEM_BOOT_H
#define KERNEL_SYSTEM_BOOT_H

#include "../../include/abi/system_boot.h"
#include "../string.h"

/* Reserved from every user-space VFS operation. */
static inline int system_boot_path_reserved(const char *path) {
    static const char prefix[] = "/data/system/.os-boot-state-";
    return path && strlen(path) >= sizeof(prefix) - 1U &&
           memcmp(path, prefix, sizeof(prefix) - 1U) == 0;
}

/* Caller holds the kernel VFS serializer. Return 0 on success, -1 on
 * storage error, -2 when no record exists yet. */
int system_boot_load(os_system_boot_v1_t *record);
int system_boot_create(const os_system_boot_v1_t *record);
int system_boot_replace(const os_system_boot_v1_t *record);

/* Boot hook: records one attempt and raises recovery after repeated failures.
 * Takes the VFS serializer itself and never blocks boot on storage errors. */
void system_boot_note_start(void);

#endif
