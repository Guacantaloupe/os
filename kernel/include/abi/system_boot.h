#ifndef OS_ABI_SYSTEM_BOOT_H
#define OS_ABI_SYSTEM_BOOT_H

/*
 * Persistent boot-health and update-verification state.
 *
 * The kernel increments boot_attempts before the desktop is launched and the
 * Desktop Session compositor clears it only after the login succeeds (or the
 * desktop becomes usable without a password).  A desktop that never reaches
 * that point changes nothing; after OS_SYSTEM_BOOT_MAX_ATTEMPTS consecutive
 * unfinished boots the next boot raises recovery_requested.  This is a real
 * boot-success protocol, not a UI simulation.
 *
 * An update slot is applied by the local update backend and recorded here as
 * APPLIED.  On the next boot it becomes VERIFYING; clearing the boot counter
 * (login succeeded) commits it, while repeated unfinished boots roll the
 * state back and request recovery.  Swapping the actual boot image is outside
 * this first version; see docs/targets/daily-lifecycle.md.
 */

#include <stdint.h>

#define OS_SYSTEM_BOOT_MAGIC 0x31545342U /* "BST1" */
#define OS_SYSTEM_BOOT_VERSION 1U
#define OS_SYSTEM_BOOT_PATH "/data/system/.os-boot-state-v1"
#define OS_SYSTEM_BOOT_MAX_ATTEMPTS 3U
#define OS_SYSTEM_UPDATE_MAX_ATTEMPTS 2U
#define OS_SYSTEM_BOOT_RELEASE_MAX 64U

/* Update slot state.  The backend owns the files; this state machine records
 * what the next boot must verify or roll back. */
enum {
    OS_SYSTEM_UPDATE_NONE = 0,
    OS_SYSTEM_UPDATE_APPLIED = 1,
    OS_SYSTEM_UPDATE_VERIFYING = 2,
    OS_SYSTEM_UPDATE_COMMITTED = 3,
    OS_SYSTEM_UPDATE_ROLLED_BACK = 4,
    OS_SYSTEM_UPDATE_FAILED = 5,
};

enum {
    OS_SYSTEM_BOOT_FLAG_RECOVERY_REQUESTED = 1U << 0,
    OS_SYSTEM_BOOT_FLAG_SAFE_MODE = 1U << 1,
    OS_SYSTEM_BOOT_FLAG_UPDATE_VERIFY_PENDING = 1U << 2,
    OS_SYSTEM_BOOT_FLAG_UPDATE_ROLLBACK_PENDING = 1U << 3,
    OS_SYSTEM_BOOT_FLAG_KNOWN = OS_SYSTEM_BOOT_FLAG_RECOVERY_REQUESTED |
        OS_SYSTEM_BOOT_FLAG_SAFE_MODE |
        OS_SYSTEM_BOOT_FLAG_UPDATE_VERIFY_PENDING |
        OS_SYSTEM_BOOT_FLAG_UPDATE_ROLLBACK_PENDING,
};

/* Syscall operations: LOAD fills the record, STORE replaces it after the
 * shared validation helper accepts it. */
enum {
    OS_SYSTEM_BOOT_OP_LOAD = 0,
    OS_SYSTEM_BOOT_OP_STORE = 1,
};

enum {
    OS_SYSTEM_BOOT_OK = 0,
    OS_SYSTEM_BOOT_NO_VOLUME = 1,
    OS_SYSTEM_BOOT_NOT_FOUND = 2,
    OS_SYSTEM_BOOT_ERROR = 3,
    OS_SYSTEM_BOOT_INVALID = 4,
};

enum {
    OS_SYSTEM_BOOT_RESULT_UNKNOWN = 0,
    OS_SYSTEM_BOOT_RESULT_SUCCESS = 1,
    OS_SYSTEM_BOOT_RESULT_RECOVERY = 2,
    OS_SYSTEM_BOOT_RESULT_FAILED = 3,
};

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t record_size;
    uint32_t boot_attempts;     /* consecutive boots without a successful login */
    uint32_t boot_successes;    /* successful logins recorded on this data set */
    uint32_t recovery_entries;
    uint32_t last_boot_result;
    uint32_t update_state;
    uint32_t update_attempts;   /* boots while update_state == VERIFYING */
    uint32_t update_build;
    uint32_t flags;
    char update_release[OS_SYSTEM_BOOT_RELEASE_MAX];
    uint8_t update_sha256[32];
    uint8_t previous_sha256[32];
    uint8_t reserved[24];
} os_system_boot_v1_t;

_Static_assert(sizeof(os_system_boot_v1_t) == 196,
               "system boot record layout changed");

static inline int os_system_boot_valid(const os_system_boot_v1_t *record) {
    if (!record || record->magic != OS_SYSTEM_BOOT_MAGIC ||
        record->version != OS_SYSTEM_BOOT_VERSION ||
        record->record_size != sizeof(*record) ||
        record->flags & ~OS_SYSTEM_BOOT_FLAG_KNOWN ||
        record->last_boot_result > OS_SYSTEM_BOOT_RESULT_FAILED ||
        record->update_state > OS_SYSTEM_UPDATE_FAILED)
        return 0;
    for (unsigned i = 0; i < sizeof(record->reserved); ++i)
        if (record->reserved[i]) return 0;
    unsigned release_length = 0;
    while (release_length < sizeof(record->update_release) &&
           record->update_release[release_length])
        ++release_length;
    if (release_length >= sizeof(record->update_release)) return 0;
    for (unsigned i = release_length; i < sizeof(record->update_release); ++i)
        if (record->update_release[i]) return 0;
    if (record->update_state == OS_SYSTEM_UPDATE_NONE &&
        record->update_attempts != 0)
        return 0;
    return 1;
}

static inline os_system_boot_v1_t os_system_boot_default(void) {
    os_system_boot_v1_t record;
    for (unsigned i = 0; i < sizeof(record); ++i)
        ((uint8_t *)&record)[i] = 0;
    record.magic = OS_SYSTEM_BOOT_MAGIC;
    record.version = OS_SYSTEM_BOOT_VERSION;
    record.record_size = sizeof(record);
    record.last_boot_result = OS_SYSTEM_BOOT_RESULT_UNKNOWN;
    record.update_state = OS_SYSTEM_UPDATE_NONE;
    return record;
}

/* Shared transition helpers.  The kernel boot path and the kernel-gated
 * compositor syscall both use these so a host test exercises the same logic.
 * Returns 1 when the record changed and must be persisted. */
static inline int os_system_boot_note_start(os_system_boot_v1_t *record) {
    if (!record || !os_system_boot_valid(record)) return 0;
    if (record->update_state == OS_SYSTEM_UPDATE_APPLIED) {
        record->update_state = OS_SYSTEM_UPDATE_VERIFYING;
        record->update_attempts = 1;
        record->flags |= OS_SYSTEM_BOOT_FLAG_UPDATE_VERIFY_PENDING;
    } else if (record->update_state == OS_SYSTEM_UPDATE_VERIFYING) {
        if (record->update_attempts != 0xffffffffU)
            ++record->update_attempts;
    }
    if (record->update_state == OS_SYSTEM_UPDATE_VERIFYING &&
        record->update_attempts >= OS_SYSTEM_UPDATE_MAX_ATTEMPTS) {
        /* The update never reached a usable desktop.  Mark it rolled back
         * before the next login so the recovery menu can show what happened.
         * The update backend moves the files on request. */
        record->update_state = OS_SYSTEM_UPDATE_ROLLED_BACK;
        record->flags &= ~OS_SYSTEM_BOOT_FLAG_UPDATE_VERIFY_PENDING;
        record->flags |= OS_SYSTEM_BOOT_FLAG_UPDATE_ROLLBACK_PENDING;
        record->flags |= OS_SYSTEM_BOOT_FLAG_RECOVERY_REQUESTED;
    }
    if (record->boot_attempts != 0xffffffffU) ++record->boot_attempts;
    if (record->boot_attempts >= OS_SYSTEM_BOOT_MAX_ATTEMPTS) {
        record->flags |= OS_SYSTEM_BOOT_FLAG_RECOVERY_REQUESTED;
        record->last_boot_result = OS_SYSTEM_BOOT_RESULT_FAILED;
    }
    if (record->flags & OS_SYSTEM_BOOT_FLAG_RECOVERY_REQUESTED)
        ++record->recovery_entries;
    return 1;
}

/* Login/desktop success: clear the boot counter and verify a pending update. */
static inline int os_system_boot_mark_ready(os_system_boot_v1_t *record) {
    if (!record || !os_system_boot_valid(record)) return 0;
    record->boot_attempts = 0;
    if (record->boot_successes != 0xffffffffU) ++record->boot_successes;
    record->last_boot_result = (record->flags &
        OS_SYSTEM_BOOT_FLAG_RECOVERY_REQUESTED)
        ? OS_SYSTEM_BOOT_RESULT_RECOVERY : OS_SYSTEM_BOOT_RESULT_SUCCESS;
    record->flags &= ~(OS_SYSTEM_BOOT_FLAG_RECOVERY_REQUESTED |
                       OS_SYSTEM_BOOT_FLAG_SAFE_MODE |
                       OS_SYSTEM_BOOT_FLAG_UPDATE_VERIFY_PENDING |
                       OS_SYSTEM_BOOT_FLAG_UPDATE_ROLLBACK_PENDING);
    if (record->update_state == OS_SYSTEM_UPDATE_VERIFYING ||
        record->update_state == OS_SYSTEM_UPDATE_APPLIED) {
        record->update_state = OS_SYSTEM_UPDATE_COMMITTED;
        record->update_attempts = 0;
    }
    return 1;
}

static inline int os_system_boot_request_safe_mode(
    os_system_boot_v1_t *record) {
    if (!record || !os_system_boot_valid(record)) return 0;
    record->flags |= OS_SYSTEM_BOOT_FLAG_SAFE_MODE;
    record->flags &= ~OS_SYSTEM_BOOT_FLAG_RECOVERY_REQUESTED;
    /* The user explicitly chose a supported boot path, so the failure streak
     * starts over.  The next boot still records one attempt as usual. */
    record->boot_attempts = 0;
    return 1;
}

static inline int os_system_boot_record_rollback(
    os_system_boot_v1_t *record) {
    if (!record || !os_system_boot_valid(record)) return 0;
    if (record->update_state == OS_SYSTEM_UPDATE_NONE) return 0;
    record->update_state = OS_SYSTEM_UPDATE_ROLLED_BACK;
    record->update_attempts = 0;
    record->flags &= ~(OS_SYSTEM_BOOT_FLAG_UPDATE_VERIFY_PENDING |
                       OS_SYSTEM_BOOT_FLAG_UPDATE_ROLLBACK_PENDING |
                       OS_SYSTEM_BOOT_FLAG_RECOVERY_REQUESTED);
    return 1;
}

#endif
