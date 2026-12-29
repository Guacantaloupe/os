#ifndef KERNEL_SCHED_H
#define KERNEL_SCHED_H

#include "thread.h"
#include "../../include/abi/win64_process.h"

void sched_init(void);
thread_t *thread_create(const char *name, void (*entry)(void *), void *arg);
int thread_start(thread_t *t);
/* Stop a kernel service thread by stable ID and query safe switch-out. */
int sched_stop_kernel_thread(uint64_t id);
int sched_kernel_thread_quiesced_locked(uint64_t id);
/* Select the Linux x86-64 syscall-number ABI for a blocked user thread. */
int thread_set_linux_x86_64_abi(thread_t *t);
/* Select the initial Linux AArch64 syscall subset for a blocked user thread. */
int thread_set_linux_aarch64_abi(thread_t *t);
int thread_set_linux_aarch64_brk(thread_t *t, uint64_t base,
                                 uint64_t limit);
/* Kernel policy hooks for Linux VFS rights; set before the task starts. */
int thread_set_linux_aarch64_vfs_rights(thread_t *t, uint8_t rights);
/* Confine normalized VFS path operations to one canonical absolute root. */
int thread_set_linux_aarch64_vfs_path_root(thread_t *t, const char *root);
/* Grant the validated boot framebuffer to a Linux process before it starts. */
int thread_set_linux_display_access(thread_t *t, int allowed);
/* Grant raw physical input events to a trusted Linux process before start. */
int thread_set_linux_input_access(thread_t *t, int allowed);
/* Grant the boot compositor access to the protected session verifier store. */
int thread_set_linux_session_credential_access(thread_t *t, int allowed);
/* Grant bind/connect rights to the reserved Wayland socket before start. */
int thread_set_linux_wayland_socket_rights(thread_t *t, uint8_t rights);
int thread_set_linux_network_rights(thread_t *t, uint8_t rights);
/* Kernel policy hook: grant VFS authority before the Linux task starts. */
int thread_set_linux_x86_64_vfs_rights(thread_t *t, uint8_t rights);
/* Confine normalized VFS path operations to one canonical absolute root. */
int thread_set_linux_x86_64_vfs_path_root(thread_t *t, const char *root);
/* Set a bounded data path root before start; these roots never authorize exec. */
int thread_set_linux_vfs_data_root(thread_t *t, uint32_t slot,
                                   const char *root);
int thread_set_linux_x86_64_brk(thread_t *t, uint64_t base, uint64_t limit);
/* Record the canonical executable path exposed through /proc/self/exe. */
int thread_set_linux_exec_path(thread_t *t, const char *path);
/* Count live Linux threads in a process group; caller holds the scheduler lock. */
uint32_t sched_linux_group_thread_count_locked(uint64_t tgid);
/* Debug-only: print every live Krita thread, including blocked threads that
 * a per-CPU sampler cannot observe. Called from the trace launcher's syscall
 * 501; takes the scheduler lock for a consistent snapshot. */
void sched_debug_threads(void);

/* Read-only per-group user-thread accounting for the Task Manager. Caller
 * holds the scheduler lock. Counts user threads (user_rip != 0) whose group is
 * this process/thread-group ID; cpu_ticks is the shared group total
 * (group_vruntime), pml4 is a live member's address space (zero if only dead
 * members remain), and the state counts cover live members. */
typedef struct {
    uint64_t cpu_ticks;
    uint64_t pml4;
    uint32_t thread_count;
    uint32_t running_threads;
    uint32_t ready_threads;
    uint32_t blocked_threads;
} sched_user_group_metrics_t;
int sched_user_group_metrics_locked(uint64_t group_id,
                                    sched_user_group_metrics_t *out);

/* Caller holds the scheduler lock. Fills up to capacity live user-thread
 * records in scheduler-table order and returns the total number of live user
 * threads in the group (which may exceed capacity). */
#define SCHED_USER_THREAD_METRIC_LIMIT 64U
typedef struct {
    uint64_t thread_id;
    uint64_t cpu_ticks;
    uint32_t state;
} sched_user_thread_metrics_t;
uint32_t sched_user_group_thread_metrics_locked(
    uint64_t group_id, sched_user_thread_metrics_t *out, uint32_t capacity);

/* Create a user thread with an optional x86 port-I/O range grant. IOPL stays 0. */
thread_t *thread_create_user(const char *name, uint64_t user_rip,
                             uint64_t user_rsp, uint64_t pml4,
                             uint16_t io_port_base, uint16_t io_port_count);
/* x86-64: enter ring 3 in 32-bit compatibility mode (CS=0x23, SS=0x2b).
 * Both addresses must be below 4 GiB; the entry API is shared with the
 * eventual 32-bit Windows PE/WoW64 personality. */
thread_t *thread_create_user_compat32(const char *name, uint64_t user_rip,
                                      uint64_t user_rsp, uint64_t pml4,
                                      uint16_t io_port_base,
                                      uint16_t io_port_count);
/* Create a Win64 entry context (RSP is 8 mod 16 with caller shadow space). */
thread_t *thread_create_windows_x64_user(const char *name, uint64_t user_rip,
                                         uint64_t user_rsp, uint64_t pml4,
                                         uint64_t image_base,
                                         const char *image_path,
                                         const win64_loaded_image_t *modules,
                                         uint32_t module_count,
                                         const win64_tls_callback_t *tls_callbacks,
                                         uint32_t tls_callback_count);
int thread_set_windows_x64_vfs_rights(thread_t *t, uint8_t rights);
int thread_set_windows_x64_vfs_scope(thread_t *t, const char *read_root,
                                     const char *write_root);
int thread_set_windows_x64_device_rights(thread_t *t, uint8_t rights);
/* Caller holds scheduler lock. Creates a blocked Linux peer sharing process state. */
thread_t *thread_create_linux_clone_locked(
    thread_t *parent, const thread_linux_clone_context_t *context,
    uint64_t user_stack, uint64_t fs_base);
#if defined(__aarch64__)
thread_t *thread_create_linux_aarch64_clone_locked(
    thread_t *parent, const thread_linux_aarch64_clone_frame_t *frame,
    uint64_t user_stack, uint64_t tls_base);
#endif
/* Caller holds the scheduler lock. New thread starts blocked and shares the
 * managed address space; only explicitly transferred capabilities are given. */
thread_t *thread_create_user_in_addrspace_locked(
    thread_t *parent, struct addrspace *as, uint64_t user_rip,
    uint64_t user_rsp);
int sched_start_child_locked(thread_t *parent, uint64_t child_id);
int sched_stop_child_locked(thread_t *parent, uint64_t child_id);
/* Grant/clear a direct child's x86 I/O port subset before its first start. */
int sched_grant_child_io_locked(thread_t *parent, uint64_t child_id,
                                uint16_t first_port, uint16_t port_count);
thread_t *sched_find_child_locked(thread_t *parent, uint64_t child_id);
/* Resolve a live member of caller's failure/resource group. */
thread_t *sched_find_group_member_locked(thread_t *caller, uint64_t thread_id);
#if defined(__x86_64__)
/* Caller holds scheduler_lock. Resolve a live Linux user thread by thread
 * group and, when nonzero, TID. Used for cross-thread signal delivery. */
thread_t *sched_linux_find_thread_locked(uint64_t tgid, uint64_t tid);
/* Caller holds scheduler_lock. Wake one blocked member of tgid that does not
 * block signal_bit. SIGKILL callers pass ignore_mask=1. */
thread_t *sched_linux_wake_signal_target_locked(uint64_t tgid,
                                                uint64_t signal_bit,
                                                int ignore_mask);
#endif

thread_t *sched_current(void);
uint16_t sched_user_process_count(void);
/* Linux task-affinity operations; return zero or a negative Linux errno. */
int sched_linux_get_affinity(thread_t *caller, int32_t pid,
                             uint64_t *mask_out);
int sched_linux_set_affinity(thread_t *caller, int32_t pid,
                             uint64_t requested_mask);

void sched_yield(void);
void sched_block_current(void);
/* Block the current thread until at least `ticks` global timer ticks elapse. */
void sched_sleep_ticks(uint64_t ticks);
uint64_t sched_deadline_after(uint64_t ticks);
void sched_wake(thread_t *t);
/* Caller holds the scheduler lock; used by IRQ watchdog policy. */
int sched_kill_user_thread_locked(uint64_t id);
/* Caller holds the scheduler lock; terminate every live user thread in a
 * shared resource/failure group, independent of parent-child relationships. */
int sched_kill_user_group_locked(uint64_t group_id);
/* Caller holds the scheduler lock; terminate every group member except keep. */
int sched_kill_user_group_except_locked(uint64_t group_id, thread_t *keep);
#if defined(__x86_64__)
struct thread_linux_process;
/* Caller holds the scheduler lock and owns child_process (refs == 1). */
thread_t *thread_create_linux_fork_locked(
    thread_t *parent, const thread_linux_clone_context_t *context,
    uint64_t fs_base, struct thread_linux_process *child_process);
#endif
void lwip_sys_thread_exit_locked(thread_t *thread);
void cherryusb_osal_thread_exit_locked(thread_t *thread);
void acpica_os_thread_exit_locked(thread_t *thread);
/* Caller holds the scheduler lock. True when the thread is DEAD or reaped. */
int sched_user_thread_dead_locked(uint64_t id);
/* True after a direct child has stopped using its user/kernel stacks. */
int sched_user_child_quiesced_locked(thread_t *parent, uint64_t child_id);
/* Release one process's ownership of a Linux address space. A vfork/CLONE_VM
 * child shares its parent's pmL4, so only the final owner destroys it. */
void linux_mm_release_pml4(uint64_t pml4);
/* Caller holds the scheduler lock. True only when the user thread group
 * identified by `id` has no live or switching-out threads on any CPU. */
int sched_user_thread_quiesced_locked(uint64_t id);
/* App Manager process completion status. These helpers require scheduler lock.
 * Only explicitly tracked groups consume a slot, and their state is retained
 * until the owner clears it after reaping. */
int sched_track_user_group_exit_status_locked(uint64_t group_id);
void sched_mark_user_group_exited_locked(uint64_t group_id);
void sched_record_user_group_exit_status_locked(uint64_t group_id,
                                                int32_t exit_status);
int sched_user_group_exit_status_locked(uint64_t group_id,
                                        int *exited_out,
                                        int32_t *exit_status_out);
void sched_clear_user_group_exit_status_locked(uint64_t group_id);
void sched_reschedule_ipi(void);

/* Blocking call with bounded scheduling donation: the woken `next` thread
 * gets prompt service without allowing repeated RPCs to starve round-robin. */
void sched_block_handoff(thread_t *next);

/* Non-blocking, bounded donation: `next` may run at the next reschedule point. */
void sched_donate(thread_t *next);

_Noreturn void thread_exit(void);
_Noreturn void thread_exit_linux(void);
_Noreturn void thread_exit_user_self(void);
_Noreturn void thread_exit_group(void);
_Noreturn void thread_exit_group_with_status(int32_t exit_status);
/* A synchronous user-mode fault terminates every thread in the caller's
 * failure domain, including peers sharing its address space and devices. */
_Noreturn void thread_fault_exit(void);

/* Called by the timer interrupt on every CPU (preemption). */
void sched_tick(void);

/* The scheduler lock also guards IPC wait queues: blocking and waking
 * must be atomic with respect to each other (SMP). Callers take the lock,
 * manipulate queues and thread states, then either release it or block
 * via schedule_locked(). */
void sched_lock(void);
void sched_unlock(void);
/* Interrupt handlers must preserve the entry interrupt state instead of
 * using sched_unlock(), which intentionally enables interrupts. */
uint64_t sched_lock_irqsave(void);
void sched_unlock_irqrestore(uint64_t flags);
void schedule_locked(void); /* must hold the scheduler lock */
void sched_wake_locked(thread_t *t);
void sched_donate_locked(thread_t *next);
void handoff_block_locked(thread_t *next); /* block + donate, lock held */

#endif
