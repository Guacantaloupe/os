#include "process_metrics_selftest.h"

#include "sched.h"
#include "../kprintf.h"
#include "../mm/pmm.h"
#include "../mm/vmm.h"
#include "../string.h"

#if defined(__x86_64__)
/* User-mode worker: pause; jmp -4. */
static const uint8_t g_selftest_spin[] = {0xF3, 0x90, 0xEB, 0xFC};
#elif defined(__aarch64__)
/* User-mode worker: b . */
static const uint8_t g_selftest_spin[] = {0x00, 0x00, 0x00, 0x14};
#else
#error "process metrics selftest needs an architecture spin stub"
#endif

#define PROCESS_METRICS_SELFTEST_MIN_TICKS 5U
#define PROCESS_METRICS_SELFTEST_POLLS 400
/* Phase B polls less often so the polling thread does not wake every tick and
 * repeatedly become the scheduler's rotation origin; otherwise equal-vruntime
 * worker threads on a single CPU could starve each other's scan order. */
#define PROCESS_METRICS_SELFTEST_B_ROUND_TICKS 20U
#define PROCESS_METRICS_SELFTEST_B_POLLS 50

typedef struct {
    sched_user_group_metrics_t stats;
    uint64_t pages;
    uint32_t thread_total;
    uint64_t thread_ticks_sum;
    int thread_ticks_positive;
} selftest_snapshot_t;

/* Take one consistent snapshot under a single scheduler-lock hold so group
 * ticks, per-thread ticks and page-table state cannot advance between reads. */
static int selftest_snapshot(uint64_t group_id, selftest_snapshot_t *out,
                             sched_user_thread_metrics_t *threads,
                             uint32_t capacity) {
    sched_lock();
    int rc = sched_user_group_metrics_locked(group_id, &out->stats);
    out->pages = rc == 0 && out->stats.pml4
        ? vmm_user_mapped_pages(out->stats.pml4) : 0;
    out->thread_total = 0;
    out->thread_ticks_sum = 0;
    out->thread_ticks_positive = 1;
    if (rc == 0 && threads && capacity) {
        out->thread_total = sched_user_group_thread_metrics_locked(
            group_id, threads, capacity);
        for (uint32_t i = 0; i < out->thread_total && i < capacity; ++i) {
            out->thread_ticks_sum += threads[i].cpu_ticks;
            if (!threads[i].cpu_ticks) out->thread_ticks_positive = 0;
        }
    }
    sched_unlock();
    return rc;
}

static int selftest_set_linux_abi(thread_t *thread) {
#if defined(__x86_64__)
    return thread_set_linux_x86_64_abi(thread);
#else
    return thread_set_linux_aarch64_abi(thread);
#endif
}

static thread_t *selftest_create_clone(thread_t *first, uint64_t stack_top) {
#if defined(__x86_64__)
    thread_linux_clone_context_t context = {0};
    context.rip = 0x400000ULL;
    context.rsp = stack_top;
    context.rflags = 0x202ULL;
    sched_lock();
    thread_t *second = thread_create_linux_clone_locked(
        first, &context, stack_top, 0);
    sched_unlock();
    return second;
#else
    thread_linux_aarch64_clone_frame_t frame;
    memset(&frame, 0, sizeof(frame));
    frame.elr = 0x400000ULL;
    frame.spsr = 0;
    sched_lock();
    thread_t *second = thread_create_linux_aarch64_clone_locked(
        first, &frame, stack_top, 0);
    sched_unlock();
    return second;
#endif
}

void sched_process_metrics_selftest(void) {
    uint64_t pml4 = vmm_create_addrspace();
    uint64_t code = pmm_alloc_user_frames(1);
    uint64_t stack1 = pmm_alloc_user_frames(1);
    if (!pml4 || !code || !stack1)
        kpanic("process metrics selftest allocation failed");
    memcpy((void *)pmm_phys_to_virt(code), g_selftest_spin,
           sizeof(g_selftest_spin));
    if (vmm_map_user_owned_code(pml4, 0x400000ULL, code) != 0 ||
        vmm_map_user_owned(pml4, 0x80000000ULL - PAGE_SIZE, stack1, 1) != 0)
        kpanic("process metrics selftest mapping failed");

    thread_t *first = thread_create_user("process-metrics-selftest",
                                          0x400000ULL, 0x80000000ULL,
                                          pml4, 0, 0);
    if (!first || selftest_set_linux_abi(first) != 0 ||
        thread_start(first) != 0)
        kpanic("process metrics selftest thread start failed");
    uint64_t group = first->group_id;

    selftest_snapshot_t snap;
    sched_user_thread_metrics_t threads[SCHED_USER_THREAD_METRIC_LIMIT];
    uint64_t phase_a_ticks = 0;
    int phase_a = 0;
    for (int attempt = 0; attempt < PROCESS_METRICS_SELFTEST_POLLS; ++attempt) {
        sched_sleep_ticks(1);
        if (selftest_snapshot(group, &snap, threads, 1) != 0) continue;
        if (snap.stats.thread_count == 1u && snap.stats.pml4 == pml4 &&
            snap.stats.cpu_ticks >= PROCESS_METRICS_SELFTEST_MIN_TICKS &&
            snap.pages == 2u && snap.thread_total == 1u &&
            snap.thread_ticks_sum == snap.stats.cpu_ticks) {
            phase_a_ticks = snap.stats.cpu_ticks;
            phase_a = 1;
            break;
        }
    }
    if (!phase_a)
        kpanic("process metrics selftest single-thread accounting failed");
    kprintf("process metrics selftest: single-thread PASS cpu_ticks=%lu pages=2\n",
            phase_a_ticks);

    uint64_t stack2 = pmm_alloc_user_frames(1);
    if (!stack2 ||
        vmm_map_user_owned(pml4, 0x7FFFD000ULL, stack2, 1) != 0)
        kpanic("process metrics selftest second stack failed");
    thread_t *second = selftest_create_clone(first, 0x7FFFE000ULL);
    if (!second || thread_start(second) != 0)
        kpanic("process metrics selftest clone start failed");

    int phase_b = 0;
    for (int attempt = 0; attempt < PROCESS_METRICS_SELFTEST_B_POLLS; ++attempt) {
        sched_sleep_ticks(PROCESS_METRICS_SELFTEST_B_ROUND_TICKS);
        if (selftest_snapshot(group, &snap, threads,
                              SCHED_USER_THREAD_METRIC_LIMIT) != 0)
            continue;
        if (snap.stats.thread_count == 2u && snap.stats.pml4 == pml4 &&
            snap.stats.cpu_ticks > phase_a_ticks && snap.pages == 3u &&
            snap.thread_total == 2u && snap.thread_ticks_positive &&
            snap.thread_ticks_sum == snap.stats.cpu_ticks) {
            phase_b = 1;
            break;
        }
    }
    if (!phase_b) {
        kprintf("process metrics selftest: phase B stats threads=%u "
                "cpu=%lu pml4_match=%d pages=%lu per_threads=%u "
                "per_sum=%lu positive=%d\n",
                snap.stats.thread_count, snap.stats.cpu_ticks,
                snap.stats.pml4 == pml4, snap.pages, snap.thread_total,
                snap.thread_ticks_sum, snap.thread_ticks_positive);
        kpanic("process metrics selftest thread accounting failed");
    }
    kprintf("process metrics selftest: thread accounting PASS cpu_ticks=%lu threads=2 pages=3\n",
            snap.stats.cpu_ticks);

    sched_lock();
    (void)sched_kill_user_group_locked(group);
    sched_unlock();
    int quiesced = 0;
    for (int attempt = 0; attempt < PROCESS_METRICS_SELFTEST_POLLS; ++attempt) {
        sched_sleep_ticks(1);
        sched_lock();
        quiesced = sched_user_thread_quiesced_locked(group);
        sched_unlock();
        if (quiesced) break;
    }
    if (!quiesced)
        kpanic("process metrics selftest cleanup failed");
    kprintf("process metrics selftest: PASS\n");
}
