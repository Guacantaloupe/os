#include <stdint.h>

#include "smp_progress_selftest.h"
#include "../io.h"
#include "../kprintf.h"
#include "../smp.h"
#include "sched.h"

extern uint64_t apic_ticks(void);

typedef struct {
    _Alignas(64) uint64_t progress;
    uint32_t cpu;
    uint32_t wrong_cpu;
    uint32_t done;
} smp_progress_worker_t;

static smp_progress_worker_t smp_progress_workers[MAX_CPUS];
static uint32_t smp_progress_stop;
static uint64_t smp_progress_total;

static void smp_progress_worker(void *arg) {
    smp_progress_worker_t *worker = arg;
    uint64_t progress = 0;
    while (!__atomic_load_n(&smp_progress_stop, __ATOMIC_ACQUIRE)) {
        if (percpu_self()->cpu_index != worker->cpu)
            __atomic_store_n(&worker->wrong_cpu, 1U, __ATOMIC_RELAXED);
        __atomic_add_fetch(&smp_progress_total, 1U, __ATOMIC_RELAXED);
        __atomic_store_n(&worker->progress, ++progress, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&worker->done, 1U, __ATOMIC_RELEASE);
}

typedef struct {
    uint32_t cpu_count;
    uint32_t migrations;
    uint32_t failed;
    uint32_t done;
} smp_migration_test_t;

static smp_migration_test_t smp_migration_test;

static void smp_migration_worker(void *arg) {
    smp_migration_test_t *test = arg;
    for (uint32_t i = 0; i < test->cpu_count * 2U; ++i) {
        uint32_t current = percpu_self()->cpu_index;
        uint32_t target = (current + 1U) % test->cpu_count;
        sched_lock();
        sched_current()->cpu_affinity_mask = 1ULL << target;
        schedule_locked();
        if (percpu_self()->cpu_index != target) {
            test->failed = 1;
            break;
        }
        ++test->migrations;
    }
    __atomic_store_n(&test->done, 1U, __ATOMIC_RELEASE);
}

static void smp_migration_selftest(int count) {
    smp_migration_test = (smp_migration_test_t){0};
    smp_migration_test.cpu_count = (uint32_t)count;
    thread_t *worker = thread_create("smp-migration", smp_migration_worker,
                                     &smp_migration_test);
    if (!worker || thread_start(worker) != 0)
        kpanic("smp migration: worker start failed");
    uint64_t start = apic_ticks();
    while (!__atomic_load_n(&smp_migration_test.done, __ATOMIC_ACQUIRE)) {
        if (apic_ticks() - start >= 1000U) {
            smp_debug_dump();
            kpanic("smp migration: worker timed out");
        }
        cpu_halt();
    }
    if (smp_migration_test.failed ||
        smp_migration_test.migrations != (uint32_t)count * 2U)
        kpanic("smp migration: affinity or switch completion failed");
    kprintf("smp migration PASS: %u switches\n", smp_migration_test.migrations);
}

/* Exercise every online CPU and the shared atomic path independently of
 * the unpinned preemption test. Workers use static storage through shutdown. */
static void smp_progress_round(int sustained) {
    int count = smp_cpu_count();
    if (count < 2) return;
    if (count > MAX_CPUS) kpanic("smp progress: invalid CPU count");
    thread_t *workers[MAX_CPUS] = {0};
    uint64_t first[MAX_CPUS] = {0};
    __atomic_store_n(&smp_progress_stop, 0U, __ATOMIC_RELEASE);
    __atomic_store_n(&smp_progress_total, 0U, __ATOMIC_RELEASE);
    for (int i = 0; i < count; ++i) {
        __atomic_store_n(&smp_progress_workers[i].progress, 0U, __ATOMIC_RELAXED);
        __atomic_store_n(&smp_progress_workers[i].wrong_cpu, 0U, __ATOMIC_RELAXED);
        __atomic_store_n(&smp_progress_workers[i].done, 0U, __ATOMIC_RELAXED);
        smp_progress_workers[i].cpu = (uint32_t)i;
        workers[i] = thread_create("smp-progress", smp_progress_worker,
                                   &smp_progress_workers[i]);
        if (!workers[i]) kpanic("smp progress: worker creation failed");
        /* A newly created thread is blocked until thread_start. */
        sched_lock();
        workers[i]->cpu_affinity_mask = 1ULL << i;
        sched_unlock();
    }
    for (int i = 0; i < count; ++i)
        if (thread_start(workers[i]) != 0)
            kpanic("smp progress: worker start failed");

    uint64_t start = apic_ticks();
    int progressed = 0;
    while (apic_ticks() - start < 1000U) {
        progressed = 1;
        for (int i = 0; i < count; ++i) {
            uint64_t value = __atomic_load_n(&smp_progress_workers[i].progress,
                                             __ATOMIC_ACQUIRE);
            if (!first[i]) first[i] = value;
            if (!first[i] || value <= first[i]) progressed = 0;
        }
        if (progressed) break;
        cpu_halt();
    }
    if (sustained && progressed) {
        /* Sample each pinned worker over several timer intervals. The next
         * sample must advance on every CPU while the shared atomic is busy. */
        for (int i = 0; i < count; ++i)
            first[i] = __atomic_load_n(&smp_progress_workers[i].progress,
                                       __ATOMIC_ACQUIRE);
        for (unsigned sample = 0; sample < 5U; ++sample) {
            uint64_t sample_start = apic_ticks();
            while (apic_ticks() - sample_start < 20U) cpu_halt();
            for (int i = 0; i < count; ++i) {
                uint64_t value = __atomic_load_n(
                    &smp_progress_workers[i].progress, __ATOMIC_ACQUIRE);
                if (value <= first[i]) progressed = 0;
                first[i] = value;
            }
        }
    }
    __atomic_store_n(&smp_progress_stop, 1U, __ATOMIC_RELEASE);
    /* Give workers a separate shutdown budget after the progress phase. */
    uint64_t stop_started = apic_ticks();
    uint64_t total = 0;
    for (int i = 0; i < count; ++i) {
        while (!__atomic_load_n(&smp_progress_workers[i].done, __ATOMIC_ACQUIRE)) {
            if (apic_ticks() - stop_started >= 500U) {
                for (int j = 0; j < count; ++j)
                    kprintf("smp progress worker %d: first=%lu progress=%lu done=%u\n",
                            j, first[j],
                            __atomic_load_n(&smp_progress_workers[j].progress, __ATOMIC_ACQUIRE),
                            __atomic_load_n(&smp_progress_workers[j].done, __ATOMIC_ACQUIRE));
                smp_debug_dump();
                kpanic("smp progress: worker %d failed to stop", i);
            }
            cpu_halt();
        }
        if (__atomic_load_n(&smp_progress_workers[i].wrong_cpu, __ATOMIC_RELAXED))
            kpanic("smp progress: worker %d violated affinity", i);
        total += __atomic_load_n(&smp_progress_workers[i].progress, __ATOMIC_ACQUIRE);
    }
    if (!progressed || total != __atomic_load_n(&smp_progress_total, __ATOMIC_ACQUIRE))
        kpanic("smp progress: incomplete or inconsistent counters");
    smp_migration_selftest(count);
    kprintf("smp pinned progress PASS: %d CPUs, shared increments=%lu\n",
            count, total);
}

void smp_progress_selftest(void) {
    smp_progress_round(0);
}

#if defined(OS_SMP_STRESS_TEST)
void smp_stability_selftest(void) {
    if (smp_cpu_count() < 2) kpanic("smp stability: at least two CPUs required");
    for (unsigned round = 0; round < 3U; ++round)
        smp_progress_round(1);
    kprintf("smp sustained progress PASS: %d CPUs, 3 rounds, 5 samples per round\n",
            smp_cpu_count());
}
#endif
