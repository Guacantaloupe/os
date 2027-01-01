#ifndef KERNEL_THREAD_H
#define KERNEL_THREAD_H

#include <stddef.h>
#include <stdint.h>

#include "../obj/cap.h"
#include "../sync.h"
#include "../../include/abi/ipc.h"
#if defined(__x86_64__)
#include "../arch/x86_64/gdt.h"
#include "../../include/abi/linux_signal_x86_64.h"
#endif

/* Scheduler pointer storage grows from this initial allocation; the limit is
 * a resource bound, not eagerly allocated thread or stack storage. */
#define THREAD_TABLE_INITIAL_CAPACITY 64U
#define THREAD_TABLE_LIMIT 4096U
#define THREAD_KERNEL_THREAD_RESERVE 16U
#define THREAD_USER_TABLE_LIMIT \
    (THREAD_TABLE_LIMIT - THREAD_KERNEL_THREAD_RESERVE)
#define THREAD_USER_GROUP_LIMIT 256U
#define THREAD_LINUX_MMAP_INITIAL_CAPACITY 64U
#define THREAD_LINUX_MMAP_LIMIT 32768U
#define THREAD_LINUX_LOCKED_PAGE_LIMIT 16U
#define THREAD_LINUX_MEMORY_PAGE_LIMIT 786432U /* 3 GiB per process */
#define THREAD_LINUX_FD_LIMIT 1024U
#define THREAD_LINUX_FD_PASS_LIMIT 253U /* Linux SCM_MAX_FD */
#define THREAD_LINUX_EPOLL_EVENT_LIMIT 32U
#define THREAD_LINUX_VFS_ROOT_MAX 256U
#define THREAD_LINUX_VFS_DATA_ROOT_COUNT 2U
#define THREAD_LINUX_VFS_SCOPED_ROOT_COUNT 8U

enum {
    THREAD_LINUX_VFS_READ = 1U << 0,
    THREAD_LINUX_VFS_WRITE = 1U << 1,
};

enum {
    THREAD_LINUX_WAYLAND_CONNECT = 1U << 0,
    THREAD_LINUX_WAYLAND_BIND = 1U << 1,
};

enum {
    THREAD_LINUX_NETWORK_CONNECT = 1U << 0,
    THREAD_LINUX_NETWORK_LISTEN = 1U << 1,
};

enum {
    THREAD_WINDOWS_VFS_READ = 1U << 0,
    THREAD_WINDOWS_VFS_WRITE = 1U << 1,
};

enum {
    THREAD_WINDOWS_DEVICE_NULL = 1U << 0,
};

#define THREAD_WINDOWS_FILE_LIMIT 16U
#define THREAD_WINDOWS_VFS_ROOT_MAX 256U

struct vfs_file;
struct vfs_dir;
struct lwip_sys_sem;
struct thread_linux_socket;

typedef struct thread_linux_fd_batch {
    struct thread_linux_fd_batch *next;
    uint64_t stream_offset;
    uint16_t count;
    uint16_t reserved;
    struct vfs_file *files[THREAD_LINUX_FD_PASS_LIMIT];
    struct vfs_dir *dirs[THREAD_LINUX_FD_PASS_LIMIT];
    struct thread_linux_socket *pipes[THREAD_LINUX_FD_PASS_LIMIT];
    uint32_t open_flags[THREAD_LINUX_FD_PASS_LIMIT];
} thread_linux_fd_batch_t;

typedef struct thread_linux_socket {
    int lwip_fd;
    uint32_t refs;
    uint8_t backend;
    uint8_t local_nonblocking;
    uint8_t local_closed;
    /* 0: socket, 1: read-only pipe endpoint, 2: write-only endpoint. */
    uint8_t local_pipe_end;
    uint8_t local_shutdown_read;
    uint8_t local_shutdown_write;
    uint8_t local_passcred;
    int32_t local_sender_pid;
    int32_t local_creator_pid;
    int32_t local_peer_pid;
    struct thread_linux_socket *local_peer;
    uint8_t *local_buffer;
    struct lwip_sys_sem *local_rx_sem;
    struct lwip_sys_sem *local_space_sem;
    struct lwip_sys_sem *local_accept_sem;
    uint32_t local_head;
    uint32_t local_used;
    uint64_t local_readable_generation;
    uint64_t local_writable_generation;
    uint64_t local_hangup_generation;
    uint64_t local_error_generation;
    uint64_t local_read_bytes;
    uint64_t local_write_bytes;
    thread_linux_fd_batch_t *local_rights_head;
    thread_linux_fd_batch_t *local_rights_tail;
    uint8_t local_listening;
    uint8_t local_bound;
    uint16_t local_accept_count;
    char local_name[108];
    /* Synthetic VFS pathname-socket node owned by this listener. */
    uint64_t local_node_id;
    char *local_node_path;
    struct thread_linux_socket *local_accept_head;
    struct thread_linux_socket *local_accept_tail;
    struct thread_linux_socket *local_accept_next;
    struct thread_linux_socket *close_next;
} thread_linux_socket_t;

typedef struct thread_linux_eventfd {
    uint32_t refs;
    uint32_t flags;
    uint64_t counter;
    uint64_t readable_generation;
    uint64_t writable_generation;
    uint64_t deadline_ticks;
    uint64_t interval_ticks;
    uint64_t signal_mask;
    uint8_t is_signalfd;
    uint8_t is_timerfd;
    uint8_t timerfd_clock_realtime;
    uint8_t timerfd_deadline_realtime;
} thread_linux_eventfd_t;

typedef struct {
    uint32_t fd;
    uint32_t events;
    uint32_t ready_events;
    uint32_t last_ready_events;
    uint32_t generation;
    uint64_t data;
    uint64_t eventfd_readable_generation;
    uint64_t eventfd_writable_generation;
    uint64_t socket_readable_generation;
    uint64_t socket_writable_generation;
    uint64_t socket_hangup_generation;
    uint64_t socket_error_generation;
    uint64_t lwip_readable_generation;
    uint64_t lwip_writable_generation;
    uint64_t lwip_error_generation;
    thread_linux_socket_t *socket;
    thread_linux_eventfd_t *eventfd;
    uint8_t disabled;
} thread_linux_epoll_watch_t;

typedef struct thread_linux_epoll {
    uint32_t refs;
    uint32_t count;
    uint32_t watch_generation;
    thread_linux_epoll_watch_t watches[THREAD_LINUX_EPOLL_EVENT_LIMIT];
} thread_linux_epoll_t;

typedef struct {
    uint64_t address;
    uint64_t pages;
    struct vfs_file *backing_file;
    uint64_t file_offset;
    uint32_t prot;
    uint32_t flags;
} thread_linux_mmap_region_t;

#define THREAD_LINUX_MMAP_ANONYMOUS 0x00000001U
#define THREAD_LINUX_MMAP_SHARED 0x00000002U
#define THREAD_LINUX_MMAP_FILE_SHARED 0x00000004U
/* A file-backed MAP_PRIVATE mapping whose file-covered pages retain the
 * file's page-cache frames. Writes are handled by copy-on-write. */
#define THREAD_LINUX_MMAP_FILE_PRIVATE 0x00000010U
/* A PROT_NONE|MAP_NORESERVE private reservation. No frames or page tables are
 * installed until a MAP_FIXED mapping commits a subrange or mprotect makes it
 * accessible; mmap_pages counts backed pages only. */
#define THREAD_LINUX_MMAP_LAZY 0x00000008U

/* Linux threads share process resources through this reference-counted
 * object. Per-thread TLS, futex wait, and clear-child-TID state stays in
 * thread_t. The process object owns the user page table until its last thread
 * is reaped. */
typedef struct thread_linux_process {
    spinlock_t lock; /* serializes shared Linux process resources/syscalls */
    uint64_t pml4;
    uint32_t refs;
    uint32_t mmap_count;
    uint64_t mmap_pages;
    uint64_t mmap_next_address;
    /* mmap_lock protects the interval table and brk accounting. mmap_busy
     * serializes VM changes while pages are allocated or VFS snapshots run,
     * so the spinlock is never held across a blocking operation. */
    spinlock_t mmap_lock;
    uint64_t mmap_generation;
    uint8_t mmap_busy;
    /* Grow the interval table on demand. Indices remain stable when it grows. */
    thread_linux_mmap_region_t *mmaps;
    uint32_t mmap_capacity;
    struct vfs_file *fds[THREAD_LINUX_FD_LIMIT];
    struct vfs_dir *dir_fds[THREAD_LINUX_FD_LIMIT];
    thread_linux_socket_t *sockets[THREAD_LINUX_FD_LIMIT];
    thread_linux_epoll_t *epolls[THREAD_LINUX_FD_LIMIT];
    thread_linux_eventfd_t *eventfds[THREAD_LINUX_FD_LIMIT];
    uint32_t fd_open_flags[THREAD_LINUX_FD_LIMIT];
    uint8_t fd_flags[THREAD_LINUX_FD_LIMIT];
    /* Standard process-directed signals coalesce into one pending bit each. */
    uint64_t linux_pending_signal_mask;
    uint32_t linux_pending_signal_sender[65];
#if defined(__x86_64__)
    /* Process-shared Linux x86-64 signal actions and per-signal si_code /
     * si_status metadata. Signal masks and alternate stacks remain per-thread. */
    linux_x86_64_sigaction_t linux_sigactions[LINUX_X86_64_NSIG];
    int32_t linux_pending_signal_code[LINUX_X86_64_NSIG];
    int32_t linux_pending_signal_status[LINUX_X86_64_NSIG];
    /* Per-mm Linux LDT, allocated as a contiguous 64 KiB table on the first
     * modify_ldt(2) call. CLONE_THREAD siblings share this record; fork and
     * vfork snapshot it into an independent process object. */
    uint64_t ldt_phys;
    uint32_t ldt_pages;
#endif
    char cwd[4096];
    /* Canonical path of the image reported by /proc/self/exe. */
    char exec_path[4096];
    /* Empty means unrestricted VFS path access for explicitly trusted boot
     * tasks. App Manager launches are confined to /lib plus optional
     * catalogued data roots. Extra roots never authorize execve. */
    char vfs_path_root[THREAD_LINUX_VFS_ROOT_MAX];
    char vfs_path_data_roots[THREAD_LINUX_VFS_DATA_ROOT_COUNT]
                            [THREAD_LINUX_VFS_ROOT_MAX];
    /* When enabled, these three root lists replace the legacy path-root
     * policy above. Exec and write roots are constrained to read roots. */
    char vfs_read_roots[THREAD_LINUX_VFS_SCOPED_ROOT_COUNT]
                       [THREAD_LINUX_VFS_ROOT_MAX];
    char vfs_exec_roots[THREAD_LINUX_VFS_SCOPED_ROOT_COUNT]
                       [THREAD_LINUX_VFS_ROOT_MAX];
    char vfs_write_roots[THREAD_LINUX_VFS_SCOPED_ROOT_COUNT]
                        [THREAD_LINUX_VFS_ROOT_MAX];
    uint8_t vfs_read_root_count;
    uint8_t vfs_exec_root_count;
    uint8_t vfs_write_root_count;
    uint8_t vfs_scoped_roots_enabled;
    uint8_t stdio_open_mask;
    uint8_t vfs_rights;
    uint8_t network_rights;
    uint8_t display_allowed;
    uint8_t input_allowed;
    uint8_t session_credential_allowed;
    uint8_t wayland_socket_rights;
    uint8_t display_mapped;
    uint64_t display_mapping_base;
    uint64_t brk_base;
    uint64_t brk_current;
    uint64_t brk_limit;
    uint64_t brk_pages;
    uint8_t wayland_socket_trace;
    /* All user pages are resident; track mlock ownership and its limit. */
    uint64_t locked_pages[THREAD_LINUX_LOCKED_PAGE_LIMIT];
    uint32_t locked_page_count;
} thread_linux_process_t;

struct thread;

/* Install a bounded, canonical Linux VFS scope before the process is made
 * runnable. Empty lists are valid and deny path access in that category. */
int thread_set_linux_vfs_scoped_roots(
    struct thread *t, const char *const *read_roots, uint32_t read_count,
    const char *const *exec_roots, uint32_t exec_count,
    const char *const *write_roots, uint32_t write_count);

struct windows_vfs_open_path;

typedef struct {
    uint64_t rbx, rbp, r12, r13, r14, r15;
    uint64_t rdi, rsi, rdx, r10, r8, r9;
    uint64_t rip, rsp, rflags;
} thread_linux_clone_context_t;
_Static_assert(offsetof(thread_linux_clone_context_t, rbx) == 0 &&
                   offsetof(thread_linux_clone_context_t, rdi) == 48 &&
                   offsetof(thread_linux_clone_context_t, rsi) == 56 &&
                   offsetof(thread_linux_clone_context_t, rip) == 96 &&
                   offsetof(thread_linux_clone_context_t, rsp) == 104 &&
                   offsetof(thread_linux_clone_context_t, rflags) == 112 &&
                   sizeof(thread_linux_clone_context_t) == 120,
               "Linux clone restore frame is an x86-64 assembly ABI");

typedef struct {
    uint64_t x[31];
    uint64_t elr;
    uint64_t spsr;
} thread_linux_aarch64_clone_frame_t;

/* lwIP wait links live in the thread object, never on a kernel stack, so an
 * externally terminated waiter can be unlinked before its stack is reaped. */
typedef struct thread_waiter_node {
    struct thread *thread;
    struct thread_waiter_node *next;
    void *object;
    uint8_t kind;
    uint8_t granted;
    uint8_t queued;
} thread_waiter_node_t;
_Static_assert(sizeof(thread_linux_aarch64_clone_frame_t) == 264,
               "AArch64 exception frame is a clone restore ABI");

typedef struct thread_x86_64_syscall_frame {
    uint64_t r15, r14, r13, r12, rbp, rbx;
    uint64_t r9, r8, r10, rdx, rsi, rdi, r11, rcx;
} thread_x86_64_syscall_frame_t;
_Static_assert(offsetof(thread_x86_64_syscall_frame_t, r15) == 0 &&
                   offsetof(thread_x86_64_syscall_frame_t, r9) == 48 &&
                   offsetof(thread_x86_64_syscall_frame_t, r11) == 96 &&
                   offsetof(thread_x86_64_syscall_frame_t, rcx) == 104 &&
                   sizeof(thread_x86_64_syscall_frame_t) == 112,
               "syscall_entry.S saved-register stack is an x86-64 ABI");

typedef enum {
    THREAD_READY,
    THREAD_RUNNING,
    THREAD_BLOCKED,
    THREAD_DEAD,
} thread_state_t;

typedef enum {
    THREAD_SYSCALL_NATIVE = 0,
    THREAD_SYSCALL_LINUX_X86_64 = 1,
    THREAD_SYSCALL_LINUX_AARCH64 = 2,
    THREAD_SYSCALL_WINDOWS_X64 = 3,
} thread_syscall_personality_t;

#define THREAD_MEMOBJ_MAP_LIMIT 64
#define THREAD_MEMOBJ_PAGE_LIMIT 32768U
#define THREAD_MMIO_MAP_LIMIT 64
#define THREAD_MMIO_PAGE_LIMIT 4096U
#define THREAD_IO_PORT_LIMIT 256U
struct memobj;
struct memobj_mapping;
struct mmio_mapping;
struct addrspace;
struct fatfs_allocation;

typedef struct thread {
    /* MUST be first: context_switch saves the stack pointer at offset 0. */
    uint64_t rsp;

    /* User-mode entry parameters, read by usermode_enter (asm) at fixed
     * offsets 8/16/24. user_rip == 0 means a kernel thread. */
    uint64_t user_rip;
    uint64_t user_rsp;
    uint64_t user_rflags;

    /* User stack pointer saved at syscall entry (offset 32, read by
     * syscall_entry asm). Per-thread, so it survives CPU migration. */
    uint64_t syscall_rsp;
#if defined(__x86_64__)
    /* Linux TLS base; fills the existing alignment slot at offset 40. */
    uint64_t fs_base;
#endif

#if defined(__aarch64__)
    /* Advanced SIMD/FP state: Q0-Q31 plus FPCR/FPSR. The assembly context
     * switch uses this fixed, 16-byte-aligned ABI slot. */
    uint8_t fp_state[528] __attribute__((aligned(16)));
    /* EL0's thread pointer is per-CPU state and must follow the scheduled
     * thread across process switches (mlibc stores its TCB here). */
    uint64_t tpidr_el0;
#elif defined(__x86_64__)
    /* FXSAVE64 state: x87, XMM0-XMM15, and MXCSR. AVX/XSAVE remains off. */
    uint8_t fp_state[512] __attribute__((aligned(16)));
    /* User GS base is the Win64 TEB pointer; kernel GS remains per-CPU. */
    uint64_t gs_base;
#endif

    uint64_t id;
    const char *name;
    thread_state_t state;
    int quantum; /* timer ticks left before preemption */
    int ipc_result; /* result delivered when a blocked send/call wakes */

    /* SMP switch-out protocol: a thread is claimable by another CPU only
     * when its context is fully saved. While on_cpu is set, wakeups are
     * deferred via wake_pending. */
    volatile int on_cpu;
    volatile int wake_pending;
    struct thread *reap_next;
    thread_linux_process_t *reap_linux_process;
    uint8_t reap_prepared;
    uint8_t reap_linux_process_release;
    /* Termination is pending until the running context can release VFS state. */
    uint8_t exit_cleanup_deferred;

    uint64_t *stack_base;
    size_t stack_size;
    uint64_t kstack_top; /* for syscall entry stack switch */

    uint64_t pml4; /* address space; equals the kernel PML4 for kernel threads */
    struct addrspace *address_space; /* non-NULL when sharing a managed AS */
    uint64_t parent_id; /* creator; authorizes direct-child lifecycle syscalls */
    uint64_t group_id; /* shared failure/resource domain for user threads */
    uint64_t group_vruntime; /* accumulated CPU ticks shared by this group */
    /* CPU ticks charged only to this thread. Never inherited by clone/fork
     * children, so it is a real per-thread total even though group_vruntime is
     * the shared process/thread-group total. Protected by the scheduler lock. */
    uint64_t cpu_ticks;
    uint64_t wake_deadline_tick; /* nonzero for a timed scheduler sleep */
    /* Linux private-futex wait state; protected by the scheduler lock. */
    struct thread *linux_futex_next;
    uint64_t linux_futex_address;
    uint64_t linux_futex_pml4;
    uint32_t linux_futex_bitset;
    uint8_t linux_futex_waiting;
    uint8_t linux_futex_timed_out;
    uint64_t linux_clear_tid_address;
    /* Per-thread robust futex list head and its validated length. When the
     * exiting thread's address space is active, exit walks the list before
     * clear-child-TID to mark owned futexes and wake one waiter. External
     * supervisor kills in another address space skip user-memory cleanup;
     * PI robust futexes remain unsupported. */
    uint64_t linux_robust_list_head;
    uint64_t linux_robust_list_length;
    /* A blocking local-socket syscall pins its socket here so thread exit can
     * release the in-flight reference after unlinking the semaphore waiter. */
    struct thread_linux_socket *linux_local_socket_wait_ref;
    volatile uint8_t linux_local_socket_ref_state;
    thread_linux_process_t *linux_process;
    /* Deferred exec cleanup is consumed after the old process lock is released. */
    thread_linux_process_t *linux_exec_reap_process;
    uint64_t linux_exec_reap_pml4;
    thread_linux_clone_context_t linux_clone_context;
    uint8_t linux_clone_resume;
#if defined(__aarch64__)
    thread_linux_aarch64_clone_frame_t linux_aarch64_clone_frame;
    uint8_t linux_aarch64_clone_resume;
    uint8_t linux_aarch64_exec_resume;
#endif
    uint8_t user_startable; /* true only before the first explicit start */
    /* x86-64: initial user context enters 32-bit compatibility mode with
     * CS=0x23 and SS=0x2b. A thread may later far-return to 64-bit code, so
     * interrupt return validation checks the frame selectors, not this bit. */
    uint8_t user_compat32;
    thread_syscall_personality_t syscall_personality;
    uint32_t windows_last_error; /* Win32 thread-local GetLastError value */
    uint8_t windows_vfs_rights; /* kernel-granted Win32 VFS access */
    uint8_t windows_device_rights; /* explicit Win32 device handles */
    char windows_vfs_read_root[THREAD_WINDOWS_VFS_ROOT_MAX];
    char windows_vfs_write_root[THREAD_WINDOWS_VFS_ROOT_MAX];
    struct vfs_file *windows_vfs_files[THREAD_WINDOWS_FILE_LIMIT];
    struct windows_vfs_open_path
        *windows_vfs_file_paths[THREAD_WINDOWS_FILE_LIMIT];
    uint8_t windows_vfs_file_access[THREAD_WINDOWS_FILE_LIMIT];
    thread_waiter_node_t lwip_waiter;
    thread_waiter_node_t cherryusb_waiter;
    thread_waiter_node_t acpica_waiter;
    thread_waiter_node_t lwext4_waiter;
    thread_waiter_node_t fatfs_waiter;
    thread_waiter_node_t linux_vfs_waiter;
    uint16_t io_port_base;
    uint16_t io_port_count;

    void (*entry)(void *);
    void *arg;

    /* IPC state */
    struct thread *wait_next;
    struct endpoint *wait_endpoint;
    int32_t wait_cap_handle;
    uint8_t wait_kind;
    ipc_msg_t msg_buf;

    /* RPC (ep_call/ep_reply) state */
    struct thread *caller; /* receiver side: caller awaiting our reply */
    struct endpoint *caller_endpoint;
    int32_t caller_endpoint_cap_handle;
    struct thread *reply_server; /* caller side: receiver owing our reply */
    struct endpoint *reply_endpoint;
    int32_t reply_endpoint_cap_handle;
    int awaiting_reply;    /* sender side: blocked inside ep_call */
    /* A timed RPC may revoke its non-moved request cap if it times out. */
    int32_t reply_source_cap_handle;
    int32_t reply_received_cap_handle;

    /* MemoryObject mappings pin their backing frames until this address
     * space is destroyed. Bounded to prevent page-table and pinning abuse. */
    uint32_t memobj_map_count;
    uint32_t memobj_mapped_pages;
    struct memobj_mapping *memobj_maps[THREAD_MEMOBJ_MAP_LIMIT];
    /* Temporary block-RPC object kept here so external thread teardown can
     * revoke transferred mappings and release the creator reference. */
    struct memobj *block_rpc_object;
    int32_t block_rpc_cap_handle;
    /* FatFs LFN scratch allocations are reclaimed if a thread is killed in
     * the middle of a filesystem call. */
    struct fatfs_allocation *fatfs_allocations;

    uint32_t mmio_map_count;
    uint32_t mmio_mapped_pages;
    struct mmio_mapping *mmio_maps[THREAD_MMIO_MAP_LIMIT];

    /* Handle indices reserved for no-authority manifest slots. */
    uint64_t cap_reserved_mask[CAP_RESERVED_MASK_WORDS];
    cap_t caps[CAP_TABLE_SIZE];

    /* A user thread cannot consume another driver's entire debug-log quota. */
    uint64_t user_log_window_start;
    uint16_t user_log_count;

    /* lwIP's socket errno is per-thread, like the Linux ABI requires. */
    int lwip_errno;
    /* Linux signal state. Handler frames and alternate stacks are x86-64. */
    uint64_t linux_signal_mask;
    uint64_t linux_pending_signal_mask;
    uint32_t linux_pending_signal_sender[65];
#if defined(__x86_64__)
    int32_t linux_pending_signal_code[LINUX_X86_64_NSIG];
    int32_t linux_pending_signal_status[LINUX_X86_64_NSIG];
    uint64_t linux_altstack_sp;
    uint64_t linux_altstack_size;
    uint32_t linux_altstack_flags;
    uint8_t linux_altstack_on;
#endif
    /* Online logical CPUs on which this task may run; low MAX_CPUS bits used. */
    uint64_t cpu_affinity_mask;
    /* Linux per-thread comm and prctl state. These remain separate from the
     * kernel's internal role name in name so PR_SET_NAME cannot change the
     * role-based compatibility dispatch. */
    char linux_prctl_name[16];
    uint8_t linux_prctl_name_set;
    uint8_t linux_prctl_dumpable;
    uint8_t linux_prctl_no_new_privs;
#if defined(__x86_64__)
    /* Per-thread GDT TLS descriptors installed into entries 12..14 on context
     * switch. Zero means the slot is unused. x86_fs_selector preserves a
     * user FS selector that names a GDT/LDT descriptor (new WoW64 uses a
     * TLS selector for the 32-bit FS base); 0x2b or 0 means the FS base lives
     * in IA32_FS_BASE. */
    uint64_t x86_tls_descriptors[GDT_TLS_ENTRY_COUNT];
    uint16_t x86_fs_selector;
#endif
    /* Debug-only Linux syscall visibility for the Krita stall sampler. The
     * syscall wrapper sets these while a syscall is executing and clears
     * debug_in_syscall before returning to user mode, so a sampler can tell
     * a thread that is blocked inside the kernel from one whose stale
     * user_rip merely still points at an old syscall return address. */
    uint32_t debug_syscall_number;
    uint32_t debug_in_syscall;
    uint64_t debug_syscall_tick;
} thread_t;

/* Offsets consumed directly by context.S and syscall_entry.S. */
_Static_assert(offsetof(thread_t, rsp) == 0,
               "thread rsp must remain the context-switch prefix");
_Static_assert(offsetof(thread_t, user_rip) == 8 &&
                   offsetof(thread_t, user_rsp) == 16 &&
                   offsetof(thread_t, user_rflags) == 24 &&
                   offsetof(thread_t, syscall_rsp) == 32,
               "thread user-entry fields are assembly ABI");
#if defined(__aarch64__)
_Static_assert(offsetof(thread_t, fp_state) == 48 &&
                   sizeof(((thread_t *)0)->fp_state) == 528,
               "AArch64 FP context layout is an assembly ABI");
_Static_assert(offsetof(thread_t, tpidr_el0) == 576,
               "AArch64 TPIDR_EL0 offset is consumed by context.S");
#elif defined(__x86_64__)
_Static_assert(offsetof(thread_t, fp_state) == 48 &&
                   sizeof(((thread_t *)0)->fp_state) == 512,
               "x86-64 FP context layout is an assembly ABI");
_Static_assert(offsetof(thread_t, fs_base) == 40,
               "x86-64 FS base offset is consumed by context entry");
_Static_assert(offsetof(thread_t, gs_base) == 560,
               "x86-64 user GS base offset is consumed by usermode entry");
#endif

#endif
