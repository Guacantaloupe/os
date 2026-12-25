#ifndef OS_ABI_APP_MANAGER_H
#define OS_ABI_APP_MANAGER_H

#include <stddef.h>
#include <stdint.h>
#include "ipc.h"
#include "os_app_catalog.h"

#define OS_APP_MANAGER_REQUEST_LABEL 0x4F53415050513121ULL /* OSAPPQ1! */
#define OS_APP_MANAGER_REPLY_LABEL   0x4F53415050523121ULL /* OSAPPR1! */

enum {
    OS_APP_MANAGER_OP_LAUNCH = 1,
    OS_APP_MANAGER_OP_LOOKUP_INSTANCE = 2,
    OS_APP_MANAGER_OP_TERMINATE_INSTANCE = 3,
    OS_APP_MANAGER_OP_LOOKUP_INSTANCE_APP = 4,
    OS_APP_MANAGER_OP_QUERY_EXIT_STATUS = 5,
    OS_APP_MANAGER_OP_TERMINATE_APP_INSTANCES = 6,
    OS_APP_MANAGER_OP_LAUNCH_DATA_HANDLER = 7,
    /* User-approved, publisher-unverified native ELF sideload. */
    OS_APP_MANAGER_OP_INSTALL_PACKAGE = 8,
    /* Remove an installed sideload by stable app entry ID. */
    OS_APP_MANAGER_OP_UNINSTALL_PACKAGE = 9,
    /* Query a stable entry ID without granting any process authority. */
    OS_APP_MANAGER_OP_QUERY_INSTALLED = 10,
    /* Read-only installed-app directory snapshot for the kernel-designated
     * Desktop Session compositor group. */
    OS_APP_MANAGER_OP_ENUMERATE_INSTALLED = 11,
};

enum {
    OS_APP_MANAGER_STATUS_OK = 0,
    OS_APP_MANAGER_STATUS_INVALID = 1,
    OS_APP_MANAGER_STATUS_NOT_FOUND = 2,
    OS_APP_MANAGER_STATUS_UNAVAILABLE = 3,
    OS_APP_MANAGER_STATUS_RUNNING = 4,
    OS_APP_MANAGER_STATUS_EXITED = 5,
    /* The named instance exists but this caller/operation may not control it
     * (for example the Task Manager metrics path refusing a system service). */
    OS_APP_MANAGER_STATUS_NOT_AUTHORIZED = 6,
};

#define OS_APP_MANAGER_SIDELOAD_MAGIC 0x314544495341534FULL /* OSASIDE1 */
#define OS_APP_MANAGER_INSTALL_USER_CONFIRMED 0x554e434f4e464952ULL
#define OS_APP_MANAGER_INSTALL_MAX_CAPSULE_BYTES (16ULL * 1024ULL * 1024ULL)
#define OS_APP_MANAGER_INSTALL_MAX_PAGES 4096U
#define OS_APP_MANAGER_INSTALLED_ENTRY_BASE 0x4000000000000000ULL
#define OS_APP_MANAGER_INSTALLED_LIMIT 32U
#define OS_APP_MANAGER_INSTALLED_SNAPSHOT_MAGIC 0x314C5341U /* ASL1 */
#define OS_APP_MANAGER_INSTALLED_SNAPSHOT_PAGES 3U

/* Stable across installs and boots. Callers validate the application ID first. */
static inline uint64_t os_app_manager_installed_entry_id(const char *id,
                                                        size_t length) {
    uint64_t hash = 14695981039346656037ULL;
    if (!id || !length) return 0;
    for (size_t i = 0; i < length; ++i) {
        hash ^= (uint8_t)id[i];
        hash *= 1099511628211ULL;
    }
    hash &= 0x3fffffffffffffffULL;
    return OS_APP_MANAGER_INSTALLED_ENTRY_BASE | (hash ? hash : 1U);
}

/* Read-only bulk metadata returned by ENUMERATE_INSTALLED. It deliberately
 * contains no capability declarations, executable bytes, or launch rights.
 * String offsets are bounded by total_size and lengths exclude terminators. */
#pragma pack(push, 1)
typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t header_size;
    uint32_t total_size;
    uint32_t record_count;
    uint64_t generation;
    uint32_t records_offset;
    uint32_t strings_offset;
    uint32_t strings_size;
    uint32_t reserved;
} os_app_manager_installed_snapshot_v1_t;

typedef struct {
    uint64_t entry_id;
    uint32_t application_id_offset;
    uint32_t application_id_length;
    uint32_t display_name_offset;
    uint32_t display_name_length;
} os_app_manager_installed_record_v1_t;
#pragma pack(pop)

_Static_assert(sizeof(os_app_manager_installed_snapshot_v1_t) == 40,
               "installed app snapshot header layout changed");
_Static_assert(sizeof(os_app_manager_installed_record_v1_t) == 24,
               "installed app snapshot record layout changed");

/* Fixed-format developer sideload capsule. Bytes immediately following this
 * header are the ELF image. The Settings flow must display the app ID/name,
 * state that publisher authenticity is unverified, and obtain a separate
 * local confirmation before requesting installation. The kernel recomputes
 * elf_sha256, validates the ELF for the running ISA, persists a receipt, and
 * launches without optional app capability grants. This is not an .osapp.zip
 * or publisher signature verification format. */
#pragma pack(push, 1)
typedef struct {
    uint64_t magic;
    uint32_t version;
    uint32_t header_size;
    uint64_t total_size;
    uint64_t elf_size;
    char application_id[129];
    char display_name[129];
    uint8_t elf_sha256[32];
} os_app_manager_sideload_v1_t;
#pragma pack(pop)

_Static_assert(sizeof(os_app_manager_sideload_v1_t) == 322,
               "sideload capsule header layout changed");
#define OS_APP_MANAGER_INSTALL_MAX_ELF_BYTES \
    (OS_APP_MANAGER_INSTALL_MAX_CAPSULE_BYTES - \
     sizeof(os_app_manager_sideload_v1_t))

/* LAUNCH request: data[1]=registered application entry ID,
 *                  data[2]=user-approved requested network capability mask.
 * LOOKUP_INSTANCE request: data[1]=kernel-reported local-socket peer PID,
 *                          data[2]=0.
 * LOOKUP_INSTANCE_APP request: data[1]=kernel-reported local-socket peer PID,
 *                              data[2]=0.
 * QUERY_EXIT_STATUS request: data[1]=opaque App Manager instance ID,
 *                            data[2]=0.
 * TERMINATE_INSTANCE request: data[1]=opaque App Manager instance ID,
 *                              data[2]=0. The manager terminates only a
 *                              process group it launched and still tracks.
 *                              STATUS_OK means termination was accepted;
 *                              thread cleanup may still be in progress.
 * TERMINATE_APP_INSTANCES request: data[1]=registered application entry ID,
 *                                  data[2]=0. Terminates every live instance
 *                                  of that app so revoked runtime rights take
 *                                  effect immediately; NOT_FOUND means none
 *                                  were live.
 * LAUNCH_DATA_HANDLER request: data[1]=registered handler entry ID,
 *                              data[2]=(data type index << 32) | byte length
 *                                (bounded by the declared data type),
 *                              cap_handle=readable MemoryObject capability
 *                              with CAP_GRANT, transferred with MOVE. The
 *                              handler must declare the "open" action and
 *                              the exact data type at that index. App Manager
 *                              strips grant/write rights and moves a read-only
 *                              capability to the launched process; the
 *                              handler keeps its normal VFS path root.
 * INSTALL_PACKAGE request: data[1]=exact sideload capsule byte length,
 *                          data[2]=OS_APP_MANAGER_INSTALL_USER_CONFIRMED,
 *                          cap_handle=readable MemoryObject capability with
 *                          CAP_GRANT, transferred with MOVE. Only the
 *                          trusted Settings process may call this operation.
 *                          The capsule format is
 *                          os_app_manager_sideload_v1_t followed by ELF bytes.
 *                          The returned entry ID is in reply.data[1].
 * UNINSTALL_PACKAGE request: data[1]=stable application entry ID,
 *                            data[2]=0, no capability. This operation is
 *                            restricted to the trusted Settings process.
 *                          It stops live instances, unregisters the app with
 *                          an atomic rename, and removes its files.
 * QUERY_INSTALLED request: data[1]=stable application entry ID, data[2]=0,
 *                          no capability. It returns OK with entry ID and
 *                          ELF size for a registered sideload, NOT_FOUND when
 *                          absent, and no process control authority.
 * ENUMERATE_INSTALLED request: data[1]=data[2]=0, no capability. Restricted
 *                          to the kernel-designated Desktop Session
 *                          compositor process group. It returns an immutable
 *                          read-only MemoryObject snapshot; the capability
 *                          grants metadata access only, not app authority.
 *                          Snapshot rows contain stable entry IDs, app IDs,
 *                          and display names, with no declared capabilities.
 *                          Reply data[1]=registry generation, data[2]=row
 *                          count; the header and row offsets are defined by
 *                          os_app_manager_installed_snapshot_v1_t and
 *                          os_app_manager_installed_record_v1_t.
 * Reply: data[0]=status. Successful LAUNCH replies return the opaque
 * process-instance ID in data[1] and its kernel process-group PID in data[2].
 * Successful LOOKUP_INSTANCE replies return the matching instance ID in
 * data[1] and echo the PID in data[2]. The lookup is for desktop metadata;
 * successful LOOKUP_INSTANCE_APP replies return the matching instance ID in
 * data[1] and its immutable boot-catalog entry ID in data[2]. This identity
 * lookup is for trusted desktop metadata; it does not grant application
 * capabilities.
 * QUERY_EXIT_STATUS returns RUNNING while the tracked group is live, OK when
 * it exited through SYS_THREAD_EXIT_GROUP (data[1]=sign-extended int32 status,
 * data[2]=catalog entry ID), EXITED when the group ended without a normal
 * status, and NOT_FOUND after the bounded 64-instance completion history has
 * evicted the record. This metadata query grants no process control.
 * app IDs, PIDs, and instance IDs are not authority grants. The endpoint
 * capability is the authority to launch from the registered app set, resolve
 * manager-tracked instances, and request termination of those instances. */

#endif
