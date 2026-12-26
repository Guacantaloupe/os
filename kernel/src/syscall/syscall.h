#ifndef KERNEL_SYSCALL_H
#define KERNEL_SYSCALL_H

#include <stdint.h>

#include "../../include/abi/syscall.h"

struct thread;
struct thread_x86_64_syscall_frame;

void syscall_init(void);
void syscall_init_cpu(void); /* per-CPU architecture entry setup */

/* x86-64 entry uses this per-CPU kernel stack pointer. */
void syscall_set_kstack(uint64_t top);

uint64_t syscall_dispatch(uint64_t num, uint64_t a1, uint64_t a2, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6);
/* x86-64 entry variant also receives the saved user register block for clone. */
uint64_t syscall_dispatch_x86_64(uint64_t num, uint64_t a1, uint64_t a2,
                                 uint64_t a3, uint64_t a4, uint64_t a5,
                                 uint64_t a6,
                                 struct thread_x86_64_syscall_frame *saved_regs);
/* Returns 0 without process state, 1 for a non-last process thread, or 2 for
 * the last process thread whose PML4 must be released by the scheduler. */
/* First phase runs under the scheduler lock; VFS phase runs on the reaper. */
int syscall_cleanup_thread_resources_locked(struct thread *thread);
/* Returns 1 when complete, 0 when the VFS lock is busy, or -1 if poisoned. */
int syscall_cleanup_thread_vfs_resources(struct thread *thread);
/* Reclaim non-VFS resources when the poisoned VFS cannot be touched safely. */
void syscall_abandon_thread_vfs_resources(struct thread *thread);
/* Sleepable serialization for trusted kernel services that access the VFS.
 * Returns -1 if a prior interrupted filesystem operation poisoned the lock. */
int syscall_vfs_lock_acquire_kernel(void);
void syscall_vfs_lock_release_kernel(void);
/* Starts the worker that closes lwIP sockets during process teardown. */
int syscall_lwip_socket_service_start(void);
/* Resolve a write fault on a file-backed MAP_PRIVATE page by copy-on-write.
 * Returns 1 when the fault was handled, 0 when it is not an eligible COW
 * page. Safe to call from the page-fault exception path. */
int syscall_linux_mmap_cow_page_fault(struct thread *thread, uint64_t address);
/* Scheduler timeout hook; caller holds the scheduler lock. */
void syscall_futex_timeout_locked(struct thread *thread);
/* Called before a user thread is marked dead; caller holds scheduler lock. */
void syscall_thread_exit_locked(struct thread *thread);
/* Release VFS ownership once the terminated thread has stopped running. */
void syscall_vfs_thread_exit_locked(struct thread *thread);

#endif
