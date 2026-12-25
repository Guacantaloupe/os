#ifndef KERNEL_SCHED_PROCESS_METRICS_SELFTEST_H
#define KERNEL_SCHED_PROCESS_METRICS_SELFTEST_H

/* Deterministic scheduler/process-metrics self-test. Runs a real user-mode
 * spin thread (and a Linux clone peer) and checks group CPU ticks, per-thread
 * CPU ticks, live thread count, and page-table-backed mapped page counts.
 * Prints "process metrics selftest: PASS" when both phases succeed. */
void sched_process_metrics_selftest(void);

#endif
