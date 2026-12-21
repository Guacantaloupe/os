#ifndef KERNEL_SMP_PROGRESS_SELFTEST_H
#define KERNEL_SMP_PROGRESS_SELFTEST_H

/* Verify pinned progress and shared atomics on all online CPUs. */
void smp_progress_selftest(void);
#if defined(OS_SMP_STRESS_TEST)
void smp_stability_selftest(void);
#endif

#endif
