#ifndef KERNEL_STORAGE_FATFS_SYNC_H
#define KERNEL_STORAGE_FATFS_SYNC_H

struct thread;

/* Scheduler teardown hook. Caller must hold the scheduler lock. */
void fatfs_mutex_thread_exit_locked(struct thread *thread);

#endif
