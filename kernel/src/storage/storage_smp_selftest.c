#include <stdint.h>
#include <stddef.h>

#include "../mm/kmalloc.h"
#include "../sched/sched.h"
#include "../string.h"
#include "vfs.h"

#define SMP_FS_CHECK_BYTES 4096U
#define SMP_FS_CHECK_TIMEOUT_TICKS 500U

typedef struct {
    const char *path;
    uint8_t pattern;
    volatile int result;
} storage_smp_job_t;

static storage_smp_job_t jobs[2];
static volatile uint32_t workers_ready;
static volatile uint32_t workers_go;
static volatile uint32_t workers_done;

static void storage_smp_worker(void *opaque) {
    storage_smp_job_t *job = opaque;
    uint8_t *expected = kmalloc(SMP_FS_CHECK_BYTES);
    uint8_t *actual = kmalloc(SMP_FS_CHECK_BYTES);
    int ok = expected && actual;
    if (ok) {
        for (size_t i = 0; i < SMP_FS_CHECK_BYTES; ++i)
            expected[i] = (uint8_t)(job->pattern + (uint8_t)(i * 17U));
    }

    __atomic_add_fetch(&workers_ready, 1, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&workers_go, __ATOMIC_ACQUIRE)) sched_yield();

    vfs_file_t *file = 0;
    if (ok && vfs_open(job->path, VFS_OPEN_WRITE | VFS_OPEN_CREATE |
                                     VFS_OPEN_TRUNCATE, &file) == 0) {
        size_t written = 0;
        ok = vfs_write(file, expected, SMP_FS_CHECK_BYTES, &written) == 0 &&
             written == SMP_FS_CHECK_BYTES && vfs_sync(file, 0) == 0;
        if (vfs_close(file) != 0) ok = 0;
    } else {
        ok = 0;
    }

    file = 0;
    if (ok && vfs_open(job->path, VFS_OPEN_READ, &file) == 0) {
        size_t read = 0;
        ok = vfs_read(file, actual, SMP_FS_CHECK_BYTES, &read) == 0 &&
             read == SMP_FS_CHECK_BYTES &&
             memcmp(expected, actual, SMP_FS_CHECK_BYTES) == 0;
        if (vfs_close(file) != 0) ok = 0;
    } else {
        ok = 0;
    }
    if (vfs_unlink(job->path) != 0) ok = 0;
    if (expected) kfree(expected);
    if (actual) kfree(actual);
    __atomic_store_n(&job->result, ok ? 0 : -1, __ATOMIC_RELEASE);
    __atomic_add_fetch(&workers_done, 1, __ATOMIC_RELEASE);
}

int storage_smp_selftest(void) {
    vfs_node_info_t node;
    if (vfs_stat("/ext/README.TXT", &node) != 0) return 1;

    __atomic_store_n(&workers_ready, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&workers_go, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&workers_done, 0, __ATOMIC_RELAXED);
    jobs[0] = (storage_smp_job_t){
        .path = "/ext/.lwext4-smp-a", .pattern = 0x35, .result = -1,
    };
    jobs[1] = (storage_smp_job_t){
        .path = "/ext/.lwext4-smp-b", .pattern = 0xA7, .result = -1,
    };

    thread_t *first = thread_create("ext4-smp-a", storage_smp_worker,
                                    &jobs[0]);
    thread_t *second = thread_create("ext4-smp-b", storage_smp_worker,
                                     &jobs[1]);
    if (!first || !second) return -1;
    if (thread_start(first) != 0 || thread_start(second) != 0) return -1;

    extern uint64_t apic_ticks(void);
    uint64_t start = apic_ticks();
    while (__atomic_load_n(&workers_ready, __ATOMIC_ACQUIRE) != 2) {
        if (apic_ticks() - start >= SMP_FS_CHECK_TIMEOUT_TICKS) return -1;
        sched_yield();
    }
    __atomic_store_n(&workers_go, 1, __ATOMIC_RELEASE);
    while (__atomic_load_n(&workers_done, __ATOMIC_ACQUIRE) != 2) {
        if (apic_ticks() - start >= SMP_FS_CHECK_TIMEOUT_TICKS) return -1;
        sched_yield();
    }
    return jobs[0].result == 0 && jobs[1].result == 0 ? 0 : -1;
}
