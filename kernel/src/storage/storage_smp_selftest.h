#ifndef KERNEL_STORAGE_SMP_SELFTEST_H
#define KERNEL_STORAGE_SMP_SELFTEST_H

/* 0 = verified, 1 = no ext volume to test, -1 = a test operation failed. */
int storage_smp_selftest(void);

#endif
