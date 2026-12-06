#ifndef KERNEL_STORAGE_LWEXT4_VFS_H
#define KERNEL_STORAGE_LWEXT4_VFS_H

#include <stdbool.h>
#include <stdint.h>

struct thread;

/* Attach an ext4 partition to the kernel VFS. Writable persistent data mounts
 * set require_journal so the mount fails closed without journal recovery and
 * startup. Up to eight mounts are retained for kernel lifetime and lwext4
 * operations share one scheduler-backed, sleepable SMP lock so a block-device
 * RPC need not sleep while spinning. */
int lwext4_vfs_mount(uint32_t device_id, uint64_t first_sector,
                     uint64_t sector_count, const char *mount_point,
                     bool read_only, bool require_journal);

/* Scheduler teardown hook. Caller must hold the scheduler lock. */
void lwext4_vfs_thread_exit_locked(struct thread *thread);

#endif
