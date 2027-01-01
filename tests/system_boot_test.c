#include "../kernel/include/abi/system_boot.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static os_system_boot_v1_t fresh(void) {
    return os_system_boot_default();
}

int main(void) {
    os_system_boot_v1_t record = fresh();
    assert(record.magic == OS_SYSTEM_BOOT_MAGIC);
    assert(record.version == OS_SYSTEM_BOOT_VERSION);
    assert(record.record_size == sizeof(record));
    assert(os_system_boot_valid(&record));

    /* Normal boot: one attempt, login marks success, counters reset. */
    assert(os_system_boot_note_start(&record));
    assert(record.boot_attempts == 1);
    assert(record.flags == 0);
    assert(record.last_boot_result == OS_SYSTEM_BOOT_RESULT_UNKNOWN);
    assert(os_system_boot_mark_ready(&record));
    assert(record.boot_attempts == 0);
    assert(record.boot_successes == 1);
    assert(record.last_boot_result == OS_SYSTEM_BOOT_RESULT_SUCCESS);
    assert(os_system_boot_valid(&record));

    /* Repeated unfinished boots raise recovery on the third one, not before. */
    record = fresh();
    assert(os_system_boot_note_start(&record));
    assert(record.boot_attempts == 1 && record.flags == 0);
    assert(os_system_boot_note_start(&record));
    assert(record.boot_attempts == 2 && record.flags == 0);
    assert(os_system_boot_note_start(&record));
    assert(record.boot_attempts == 3);
    assert(record.flags & OS_SYSTEM_BOOT_FLAG_RECOVERY_REQUESTED);
    assert(record.recovery_entries == 1);
    uint32_t entries = record.recovery_entries;
    assert(os_system_boot_note_start(&record));
    assert(record.recovery_entries == entries + 1);
    /* Safe mode clears the recovery prompt but keeps the attempt history. */
    assert(os_system_boot_request_safe_mode(&record));
    assert(record.flags & OS_SYSTEM_BOOT_FLAG_SAFE_MODE);
    assert(!(record.flags & OS_SYSTEM_BOOT_FLAG_RECOVERY_REQUESTED));
    assert(record.boot_attempts == 0);
    assert(os_system_boot_valid(&record));
    assert(os_system_boot_mark_ready(&record));
    assert(record.boot_attempts == 0);
    /* Safe mode lasts one session: a confirmed login ends it. */
    assert(!(record.flags & OS_SYSTEM_BOOT_FLAG_SAFE_MODE));
    assert(record.last_boot_result == OS_SYSTEM_BOOT_RESULT_SUCCESS);

    /* Update lifecycle: APPLIED -> VERIFYING -> COMMITTED on login success. */
    record = fresh();
    record.update_state = OS_SYSTEM_UPDATE_APPLIED;
    record.update_build = 7;
    strcpy(record.update_release, "os-0.7");
    record.update_sha256[0] = 0xa5;
    assert(os_system_boot_valid(&record));
    assert(os_system_boot_note_start(&record));
    assert(record.update_state == OS_SYSTEM_UPDATE_VERIFYING);
    assert(record.update_attempts == 1);
    assert(record.flags & OS_SYSTEM_BOOT_FLAG_UPDATE_VERIFY_PENDING);
    assert(os_system_boot_mark_ready(&record));
    assert(record.update_state == OS_SYSTEM_UPDATE_COMMITTED);
    assert(record.update_attempts == 0);
    assert(!(record.flags & OS_SYSTEM_BOOT_FLAG_UPDATE_VERIFY_PENDING));
    assert(record.update_build == 7);
    assert(strcmp(record.update_release, "os-0.7") == 0);

    /* A new update that never reaches login rolls back after two boots. */
    record = fresh();
    record.update_state = OS_SYSTEM_UPDATE_APPLIED;
    record.update_build = 8;
    strcpy(record.update_release, "os-0.8");
    assert(os_system_boot_note_start(&record));
    assert(record.update_state == OS_SYSTEM_UPDATE_VERIFYING);
    assert(record.update_attempts == 1);
    assert(os_system_boot_note_start(&record));
    assert(record.update_attempts == 2);
    assert(record.update_state == OS_SYSTEM_UPDATE_ROLLED_BACK);
    assert(record.flags & OS_SYSTEM_BOOT_FLAG_UPDATE_ROLLBACK_PENDING);
    assert(record.flags & OS_SYSTEM_BOOT_FLAG_RECOVERY_REQUESTED);
    assert(os_system_boot_valid(&record));
    /* An explicit rollback clears the prompt but records the rollback. */
    assert(os_system_boot_record_rollback(&record));
    assert(record.update_state == OS_SYSTEM_UPDATE_ROLLED_BACK);
    assert(record.update_attempts == 0);
    assert(!(record.flags & OS_SYSTEM_BOOT_FLAG_RECOVERY_REQUESTED));
    assert(!(record.flags & OS_SYSTEM_BOOT_FLAG_UPDATE_ROLLBACK_PENDING));
    assert(os_system_boot_valid(&record));

    /* Already-committed updates do not re-verify. */
    record = fresh();
    record.update_state = OS_SYSTEM_UPDATE_COMMITTED;
    assert(os_system_boot_note_start(&record));
    assert(record.update_state == OS_SYSTEM_UPDATE_COMMITTED);
    assert(record.update_attempts == 0);
    assert(record.boot_attempts == 1);

    /* Reject malformed records; the boot service must not persist them. */
    record = fresh();
    record.magic = 0;
    assert(!os_system_boot_valid(&record));
    record = fresh();
    record.flags = 1U << 31;
    assert(!os_system_boot_valid(&record));
    record = fresh();
    record.update_state = 99;
    assert(!os_system_boot_valid(&record));
    record = fresh();
    record.update_attempts = 1; /* NONE must not carry verification attempts */
    assert(!os_system_boot_valid(&record));
    record = fresh();
    memset(record.update_release, 'x', sizeof(record.update_release));
    assert(!os_system_boot_valid(&record));

    puts("System boot health and update verification state machine PASS");
    return 0;
}
