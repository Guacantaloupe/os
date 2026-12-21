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

/* Exercise every online CPU and the shared atomic path independently of
 * the unpinned preemption test. Workers use static storage through shutdown. */
void smp_progress_selftest(void) {
    int count = smp_cpu_count();
    if (count < 2) return;
    if (count > MAX_CPUS) kpanic("smp progress: invalid CPU count");
    thread_t *workers[MAX_CPUS] = {0};
    uint64_t first[MAX_CPUS] = {0};
    for (int i = 0; i < count; ++i) {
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
    __atomic_store_n(&smp_progress_stop, 1U, __ATOMIC_RELEASE);
    uint64_t total = 0;
    for (int i = 0; i < count; ++i) {
        while (!__atomic_load_n(&smp_progress_workers[i].done, __ATOMIC_ACQUIRE)) {
            if (apic_ticks() - start >= 1200U)
                kpanic("smp progress: worker %d failed to stop", i);
            cpu_halt();
        }
        if (__atomic_load_n(&smp_progress_workers[i].wrong_cpu, __ATOMIC_RELAXED))
            kpanic("smp progress: worker %d violated affinity", i);
        total += __atomic_load_n(&smp_progress_workers[i].progress, __ATOMIC_ACQUIRE);
    }
    if (!progressed || total != __atomic_load_n(&smp_progress_total, __ATOMIC_ACQUIRE))
        kpanic("smp progress: incomplete or inconsistent counters");
    kprintf("smp pinned progress PASS: %d CPUs, shared increments=%lu\n",
            count, total);
}
