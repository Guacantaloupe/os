#include "syscall.h"
#include "linux_fd.h"
#include "linux_file_read.h"
#include "linux_file_write.h"
#include "linux_user_copy.h"

#include "../boot.h"
#include "../kprintf.h"
#include "../time/clock.h"
#if defined(__x86_64__)
#include "../arch/x86_64/gdt.h"
#include "../arch/x86_64/x86_ldt.h"
#include "../arch/x86_64/x86_compat.h"
#include "../arch/x86_64/power.h"
#else
#include "../arch/aarch64/power.h"
#endif
#include "../../include/abi/syscall.h"
#include "../../include/abi/win32_memory.h"
#include "../../include/abi/win32_find.h"
#include "../../include/abi/win32_disk.h"
#include "../../include/abi/linux_stack.h"
#include "../../include/abi/linux_signal_x86_64.h"
#include "../../include/abi/driver_manager_service.h"

#define LINUX_ERRNO_EACCES 13
#define LINUX_ERRNO_EXDEV 18
#define LINUX_EACCES 13

#define LINUX_ENOPROTOOPT 92
#define LINUX_EOPNOTSUPP 95
#define LINUX_ENOTSOCK 88
#define LINUX_EOVERFLOW 75
#define LINUX_EADDRINUSE 98
#define LINUX_ENOSPC 28
#define LINUX_ELOOP 40
#ifndef LINUX_ENODEV
#define LINUX_ENODEV 19
#endif
#ifndef LINUX_ENAMETOOLONG
#define LINUX_ENAMETOOLONG 36
#endif
/* The VFS reports POSIX inode modes, including the final link type. */
#define LINUX_MODE_TYPE_MASK 0xf000U
#define LINUX_MODE_SYMLINK 0xa000U
#define LINUX_EISCONN 106
#define LINUX_ENOTCONN 107
#define LINUX_ECONNREFUSED 111
#ifndef LINUX_EBADF
#define LINUX_EBADF 9
#define LINUX_EIO 5
#endif
#ifndef LINUX_EPERM
#define LINUX_EPERM 1
#endif
#ifndef LINUX_ESRCH
#define LINUX_ESRCH 3
#endif
#ifndef LINUX_EFAULT
#define LINUX_EFAULT 14
#endif
#ifndef LINUX_EINVAL
#define LINUX_EINVAL 22
#endif
#ifndef LINUX_ENOMEM
#define LINUX_ENOMEM 12
#endif
#ifndef LINUX_EMFILE
#define LINUX_EMFILE 24
#endif
#ifndef LINUX_EEXIST
#define LINUX_EEXIST 17
#endif
#ifndef LINUX_ENOENT
#define LINUX_ENOENT 2
#endif
#define LINUX_EXEC_ARG_COUNT 64U
#define LINUX_EXEC_ARG_BYTES (128U * 1024U)
#define LINUX_EXEC_IMAGE_BYTES (16U * 1024U * 1024U)
#define LINUX_LOCAL_SOCKET_BACKEND 1U
#define LINUX_EPOLL_CTL_ADD 1
#define LINUX_EPOLL_CTL_DEL 2
#define LINUX_EPOLL_CTL_MOD 3
#define LINUX_EPOLLIN 0x001U
#define LINUX_EPOLLPRI 0x002U
#define LINUX_EPOLLOUT 0x004U
#define LINUX_EPOLLERR 0x008U
#define LINUX_EPOLLHUP 0x010U
#define LINUX_EPOLLRDHUP 0x2000U
#define LINUX_EPOLLET (1U << 31)
#define LINUX_EPOLLONESHOT (1U << 30)
#define LINUX_CLOSE_RANGE_UNSHARE (1U << 1)
#define LINUX_CLOSE_RANGE_CLOEXEC (1U << 2)
#define LINUX_CLOSE_RANGE_FLAGS \
    (LINUX_CLOSE_RANGE_UNSHARE | LINUX_CLOSE_RANGE_CLOEXEC)
#define LINUX_EPOLL_CLOEXEC 02000000U
#define LINUX_EFD_SEMAPHORE 1U
#define LINUX_EFD_NONBLOCK 04000U
#define LINUX_EFD_CLOEXEC 02000000U
#define LINUX_EVENTFD_FLAGS \
    (LINUX_EFD_SEMAPHORE | LINUX_EFD_NONBLOCK | LINUX_EFD_CLOEXEC)
#define LINUX_SIGNALFD_NONBLOCK 04000U
#define LINUX_SIGNALFD_CLOEXEC 02000000U
#define LINUX_SIGNALFD_FLAGS \
    (LINUX_SIGNALFD_NONBLOCK | LINUX_SIGNALFD_CLOEXEC)
#define LINUX_SIGNAL_SET_BYTES sizeof(uint64_t)
#define LINUX_SIGNAL_MAX 64U
#define LINUX_SIGNAL_STANDARD_MAX 31U
/* glibc reserves the first two real-time signals for thread cancellation and
 * setxid internal handshakes.  The kernel must deliver them like any other
 * signal once the x86-64 signal-frame path is available. */
#define LINUX_SIGCANCEL 32U
#define LINUX_SIGSETXID 33U
#define LINUX_SIGKILL 9U
#define LINUX_SIGSTOP 19U
#define LINUX_SIGINT 2U
#define LINUX_SIGABRT 6U
#define LINUX_SIGTERM 15U
#define LINUX_SIGILL 4U
#define LINUX_SIGTRAP 5U
#define LINUX_SIGBUS 7U
#define LINUX_SIGFPE 8U
#define LINUX_SIGUSR1 10U
#define LINUX_SIGSEGV 11U
#define LINUX_SIGUSR2 12U
#define LINUX_SIGCHLD 17U
#define LINUX_SIGCONT 18U
#define LINUX_SIGURG 23U
#define LINUX_SIGWINCH 28U
#define LINUX_TFD_NONBLOCK 04000U
#define LINUX_TFD_CLOEXEC 02000000U
#define LINUX_TFD_TIMER_ABSTIME 1U
#define LINUX_TFD_TIMER_CANCEL_ON_SET 2U
#define LINUX_TFD_FLAGS (LINUX_TFD_NONBLOCK | LINUX_TFD_CLOEXEC)
#ifndef LINUX_EAGAIN
#define LINUX_EAGAIN 11
#endif
#define LINUX_LOCAL_SOCKET_BUFFER_SIZE (16U * 1024U)
#define LINUX_MSG_DONTWAIT 0x00000040U
#define LINUX_MSG_CTRUNC 0x00000008U
#define LINUX_MSG_NOSIGNAL 0x00004000U
#define LINUX_MSG_CMSG_CLOEXEC 0x40000000U
#define LINUX_MSG_IOV_MAX 32U
#define LINUX_MFD_CLOEXEC 0x0001U
#define LINUX_MFD_ALLOW_SEALING 0x0002U
#define LINUX_F_ADD_SEALS 1033
#define LINUX_F_GET_SEALS 1034
#define LINUX_F_SEAL_SEAL 0x0001U
#define LINUX_F_SEAL_SHRINK 0x0002U
#define LINUX_F_SEAL_GROW 0x0004U
#define LINUX_F_SEAL_WRITE 0x0008U
#define LINUX_F_SEAL_FUTURE_WRITE 0x0010U
#define LINUX_UDMABUF_CREATE 0x40187542U
#define LINUX_UDMABUF_FLAGS_CLOEXEC 0x0001U
#define LINUX_UDMABUF_RDEV ((uint64_t)((10U << 8) | 200U))
#define LINUX_SOL_SOCKET 1
#define LINUX_SO_PASSCRED 16
#define LINUX_SCM_RIGHTS 1
#define LINUX_SCM_CREDENTIALS 2
#define LINUX_CMSG_HEADER_SIZE 16U
#define LINUX_CMSG_ALIGNMENT 8U
#define LINUX_SCM_MAX_FD THREAD_LINUX_FD_PASS_LIMIT
#define LINUX_FILE_IO_MAX 65536ULL
/* Regular-file read/pread and write/pwrite staging. Small transfers use a
 * page-sized stack buffer; larger requests get a bounded heap buffer so a
 * 64 KiB operation is one VFS call instead of 256 tiny calls. Regular-file
 * read/write requests may be up to MAX_RW_COUNT; the 64 KiB request cap stays
 * for sockets, console writes, readv/writev and getdents. */
#define LINUX_FILE_READ_STACK_CHUNK 4096U
#define LINUX_FILE_READ_LARGE_CHUNK (64U * 1024U)
#define LINUX_FILE_WRITE_STACK_CHUNK 4096U
#define LINUX_FILE_WRITE_LARGE_CHUNK (64U * 1024U)
#define LINUX_FD_LIMIT THREAD_LINUX_FD_LIMIT
#define LINUX_CMSG_ALIGN(value) \
    (((value) + (LINUX_CMSG_ALIGNMENT - 1U)) & ~(LINUX_CMSG_ALIGNMENT - 1U))

typedef struct {
    uint64_t length;
    int32_t level;
    int32_t type;
} linux_cmsghdr_t;

typedef struct {
    uint32_t events;
    uint64_t data;
}
#if defined(__x86_64__)
__attribute__((packed))
#endif
linux_epoll_event_t;

/* Linux poll(2) event bits, which differ from lwIP's internal POLL* bits. */
#define LINUX_POLLIN 0x0001U
#define LINUX_POLLPRI 0x0002U
#define LINUX_POLLOUT 0x0004U
#define LINUX_POLLERR 0x0008U
#define LINUX_POLLHUP 0x0010U
#define LINUX_POLLNVAL 0x0020U
#define LINUX_POLLRDNORM 0x0040U
#define LINUX_POLLRDBAND 0x0080U
#define LINUX_POLLWRNORM 0x0100U
#define LINUX_POLLWRBAND 0x0200U
#define LINUX_POLLRDHUP 0x2000U

typedef struct { int64_t tv_sec; int64_t tv_nsec; } linux_timespec64_t;
typedef struct { linux_timespec64_t it_interval; linux_timespec64_t it_value; }
    linux_itimerspec64_t;

typedef struct {
    uint32_t signo;
    int32_t error;
    int32_t code;
    uint32_t sender_pid;
    uint32_t sender_uid;
    int32_t fd;
    uint32_t tid;
    uint32_t band;
    uint32_t overrun;
    uint32_t trapno;
    int32_t status;
    int32_t integer;
    uint64_t pointer;
    uint64_t user_time;
    uint64_t system_time;
    uint64_t address;
    uint16_t address_lsb;
    uint16_t pad2;
    int32_t syscall_number;
    uint64_t call_address;
    uint32_t architecture;
    uint8_t pad[28];
} linux_signalfd_siginfo_t;

_Static_assert(sizeof(linux_signalfd_siginfo_t) == 128,
               "Linux signalfd_siginfo ABI size");



#include "../io.h"
#include "../mm/kmalloc.h"
#include "../mm/pmm.h"
#include "../mm/vmm.h"
#include "../obj/cap.h"
#include "../obj/device.h"
#include "../net/netdev_endpoint.h"
#include "../drivers/manager.h"
#if defined(__aarch64__)
#include "../drivers/manager_aarch64.h"
#endif
#include "../obj/endpoint.h"
#include "../obj/irq.h"
#include "../obj/memobj.h"
#include "../obj/addrspace.h"
#include "../display/framebuffer.h"
#include "../input/keyboard.h"
#include "../obj/mmio.h"
#include "../sched/sched.h"
#include "../serial.h"
#include "../smp.h"
#include "../storage/vfs.h"
#include "../storage/session_credential.h"
#include "../storage/user_account.h"
#include "../storage/system_boot.h"
#include "../storage/system_paths.h"
#include "linux_record_locks.h"
#include "../storage/block.h"
#include "../rng.h"
#include "../string.h"
#include "../sync.h"

#define LINUX_S_IFCHR 0020000U
#define LINUX_S_IFDIR 0040000U
#define LINUX_S_IFREG 0100000U
#define LINUX_S_IFSOCK 0140000U
#define LINUX_S_IFLNK 0120000U

#if defined(__x86_64__)
#include "../arch/x86_64/apic.h"
#endif
#include "../../include/abi/linux_x86_64.h"
#include "../../include/abi/linux_display.h"
#include "../../include/abi/linux_ipc.h"
#include "../../include/abi/linux_prctl.h"
#if defined(__aarch64__)
#include "../../include/abi/linux_aarch64.h"
#endif

#if defined(__x86_64__)
extern __attribute__((noreturn)) void x86_64_linux_enter_user_context(
    thread_t *thread, const linux_x86_64_user_context_t *context);
/* Assembly user-exception wrappers call this non-static entry point. */
void linux_x86_64_user_exception(linux_x86_64_exception_frame_t *frame,
                                 uint32_t vector);
static void linux_x86_64_signal_notify_sigchld(uint64_t parent_tgid,
                                               uint64_t child_pid,
                                               int wait_status);
/* Scheduler-lock-held variant used from the thread exit hook. */
static void linux_x86_64_signal_notify_sigchld_locked(uint64_t parent_tgid,
                                                      uint64_t child_pid,
                                                      int wait_status);
/* Complete a Linux SYS_exit: record a process exit only if this thread is the
 * last live member of its group. Called with the scheduler lock held. */
static void linux_x86_64_thread_exit_complete_locked(thread_t *thread);
static void linux_x86_64_signal_complete_syscall(
    thread_t *thread, uint64_t number,
    struct thread_x86_64_syscall_frame *saved_regs, uint64_t result);
#endif

#if defined(__x86_64__)
/* A CLONE_VM (vfork/CLONE_VFORK) child has a separate process identity but
 * shares its parent's address space. Track the number of process objects that
 * own each shared PML4 so exec/exit in the child never destroys the parent's
 * mappings. Address spaces never shared keep the existing direct-destroy path. */
#define LINUX_MM_TRACK_LIMIT 64U
typedef struct {
    uint64_t pml4;
    uint32_t refs;
} linux_mm_record_t;
static linux_mm_record_t linux_mm_records[LINUX_MM_TRACK_LIMIT];
static spinlock_t linux_mm_lock = SPINLOCK_INIT;

/* Account one additional owner of pml4. A first share records both the
 * existing owner and the new child (refs = 2). */
static int linux_mm_share(uint64_t pml4) {
    if (!pml4) return -1;
    uint64_t flags = spin_lock_irqsave(&linux_mm_lock);
    for (uint32_t i = 0; i < LINUX_MM_TRACK_LIMIT; ++i) {
        if (linux_mm_records[i].pml4 != pml4) continue;
        if (linux_mm_records[i].refs == UINT32_MAX) {
            spin_unlock_irqrestore(&linux_mm_lock, flags);
            return -1;
        }
        linux_mm_records[i].refs++;
        spin_unlock_irqrestore(&linux_mm_lock, flags);
        return 0;
    }
    for (uint32_t i = 0; i < LINUX_MM_TRACK_LIMIT; ++i) {
        if (linux_mm_records[i].pml4) continue;
        linux_mm_records[i].pml4 = pml4;
        linux_mm_records[i].refs = 2;
        spin_unlock_irqrestore(&linux_mm_lock, flags);
        return 0;
    }
    spin_unlock_irqrestore(&linux_mm_lock, flags);
    return -1;
}

/* Undo a share when no child thread was ever created. The parent's ownership
 * remains represented by the entry (or is absent if the table was full). */
static void linux_mm_undo_share(uint64_t pml4) {
    if (!pml4) return;
    uint64_t flags = spin_lock_irqsave(&linux_mm_lock);
    for (uint32_t i = 0; i < LINUX_MM_TRACK_LIMIT; ++i) {
        if (linux_mm_records[i].pml4 != pml4 || !linux_mm_records[i].refs)
            continue;
        linux_mm_records[i].refs--;
        break;
    }
    spin_unlock_irqrestore(&linux_mm_lock, flags);
}

void linux_mm_release_pml4(uint64_t pml4) {
    if (!pml4) return;
    uint64_t flags = spin_lock_irqsave(&linux_mm_lock);
    for (uint32_t i = 0; i < LINUX_MM_TRACK_LIMIT; ++i) {
        if (linux_mm_records[i].pml4 != pml4) continue;
        if (linux_mm_records[i].refs > 1) {
            linux_mm_records[i].refs--;
            spin_unlock_irqrestore(&linux_mm_lock, flags);
            return;
        }
        linux_mm_records[i].pml4 = 0;
        linux_mm_records[i].refs = 0;
        spin_unlock_irqrestore(&linux_mm_lock, flags);
        vmm_destroy_addrspace(pml4);
        return;
    }
    spin_unlock_irqrestore(&linux_mm_lock, flags);
    vmm_destroy_addrspace(pml4);
}
#else
void linux_mm_release_pml4(uint64_t pml4) {
    vmm_destroy_addrspace(pml4);
}
#endif

static int linux_system_info_snapshot(os_linux_system_info_t *info) {
    if (!info) return -1;
    uint64_t used_pages = 0;
    uint64_t total_pages = 0;
    pmm_stats(&used_pages, &total_pages);
    int cpu_count = smp_cpu_count();
    if (cpu_count <= 0 || total_pages > UINT64_MAX / PAGE_SIZE)
        return -1;
    uint64_t available_pages = total_pages > used_pages
        ? total_pages - used_pages : 0;
    *info = (os_linux_system_info_t){
        .size = sizeof(*info),
        .version = OS_LINUX_SYSTEM_INFO_VERSION,
        .kernel_abi_major = KERNEL_ABI_MAJOR,
        .kernel_abi_minor = KERNEL_ABI_MINOR,
#if defined(__x86_64__)
        .architecture = OS_LINUX_SYSTEM_ARCH_X86_64,
#elif defined(__aarch64__)
        .architecture = OS_LINUX_SYSTEM_ARCH_AARCH64,
#else
#error Unsupported Linux system information architecture
#endif
        .online_cpu_count = (uint32_t)cpu_count,
        .total_ram_bytes = total_pages * PAGE_SIZE,
        .available_ram_bytes = available_pages * PAGE_SIZE,
    };
    return 0;
}

static int linux_vfs_path_matches_root(const char *root, const char *path) {
    if (!root || !path) return 0;
    size_t root_length = 0;
    while (root_length < THREAD_LINUX_VFS_ROOT_MAX && root[root_length])
        ++root_length;
    if (!root_length) return 0;
    if (root_length >= THREAD_LINUX_VFS_ROOT_MAX ||
        strlen(path) < root_length ||
        memcmp(path, root, root_length) != 0)
        return 0;
    return path[root_length] == '\0' || path[root_length] == '/';
}

static int linux_vfs_path_scope_empty(
    const thread_linux_process_t *process) {
    if (process && process->vfs_scoped_roots_enabled) return 0;
    if (!process || process->vfs_path_root[0]) return 0;
    for (uint32_t i = 0; i < THREAD_LINUX_VFS_DATA_ROOT_COUNT; ++i)
        if (process->vfs_path_data_roots[i][0]) return 0;
    return 1;
}

static int linux_vfs_path_allowed(const thread_linux_process_t *process,
                                  const char *path) {
    if (!process || !path || os_system_path_reserved(path)) return 0;
    if (process->vfs_scoped_roots_enabled) {
        for (uint32_t i = 0; i < process->vfs_read_root_count; ++i)
            if (linux_vfs_path_matches_root(process->vfs_read_roots[i],
                                            path))
                return 1;
        return 0;
    }
    if (linux_vfs_path_scope_empty(process)) return 1;
    if (linux_vfs_path_matches_root(process->vfs_path_root, path))
        return 1;
    for (uint32_t i = 0; i < THREAD_LINUX_VFS_DATA_ROOT_COUNT; ++i)
        if (linux_vfs_path_matches_root(process->vfs_path_data_roots[i], path))
            return 1;
    return 0;
}

/* Extra roots are data-browse grants; they do not authorize code loading. */
static int linux_vfs_exec_path_allowed(
    const thread_linux_process_t *process, const char *path) {
    if (!process || !path || os_system_path_reserved(path)) return 0;
    if (process->vfs_scoped_roots_enabled) {
        for (uint32_t i = 0; i < process->vfs_exec_root_count; ++i)
            if (linux_vfs_path_matches_root(process->vfs_exec_roots[i],
                                            path))
                return 1;
        return 0;
    }
    if (linux_vfs_path_scope_empty(process)) return 1;
    return linux_vfs_path_matches_root(process->vfs_path_root, path);
}

static int linux_vfs_write_path_allowed(
    const thread_linux_process_t *process, const char *path) {
    if (!process || !path ||
        os_system_path_reserved(path) || strcmp(path, "/data") == 0 ||
        !(process->vfs_rights & THREAD_LINUX_VFS_WRITE))
        return 0;
    if (!process->vfs_scoped_roots_enabled)
        return linux_vfs_path_allowed(process, path);
    for (uint32_t i = 0; i < process->vfs_write_root_count; ++i)
        if (linux_vfs_path_matches_root(process->vfs_write_roots[i], path))
            return 1;
    return 0;
}

static int copy_to_user(thread_t *t, uint64_t dest, const void *source,
                        uint64_t len);
static int copy_from_user(thread_t *t, uint64_t source, void *dest,
                          uint64_t len);
static int user_range(thread_t *t, uint64_t addr, uint64_t len,
                      int need_write);

int os_linux_copy_to_user(struct thread *t, uint64_t dest,
                          const void *source, uint64_t len) {
    return copy_to_user(t, dest, source, len);
}

int os_linux_copy_from_user(struct thread *t, uint64_t source,
                            void *dest, uint64_t len) {
    return copy_from_user(t, source, dest, len);
}

static uint64_t linux_prctl_common(
    thread_t *t, uint64_t option, uint64_t arg2, uint64_t arg3,
    uint64_t arg4, uint64_t arg5,
    int (*copy_from_user_fn)(thread_t *, uint64_t, void *, uint64_t),
    int (*copy_to_user_fn)(thread_t *, uint64_t, const void *, uint64_t)) {
    if (!t) return (uint64_t)(int64_t)-LINUX_EINVAL;
    switch (option) {
    case LINUX_PR_SET_NAME: {
        char name[16];
        memset(name, 0, sizeof(name));
        for (uint32_t i = 0; i < sizeof(name); ++i) {
            if (copy_from_user_fn(t, arg2 + i, &name[i], 1) != 0)
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            if (!name[i]) break;
        }
        name[15] = '\0';
        memcpy(t->linux_prctl_name, name, sizeof(name));
        t->linux_prctl_name_set = 1;
        return 0;
    }
    case LINUX_PR_GET_NAME: {
        char name[16];
        memset(name, 0, sizeof(name));
        if (t->linux_prctl_name_set) {
            memcpy(name, t->linux_prctl_name, sizeof(name));
        } else if (t->name) {
            size_t len = strlen(t->name);
            if (len >= sizeof(name)) len = sizeof(name) - 1;
            memcpy(name, t->name, len);
        }
        if (copy_to_user_fn(t, arg2, name, sizeof(name)) != 0)
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        return 0;
    }
    case LINUX_PR_GET_DUMPABLE:
        return t->linux_prctl_dumpable ? 1U : 0U;
    case LINUX_PR_SET_DUMPABLE:
        if (arg2 > 2U) return (uint64_t)(int64_t)-LINUX_EINVAL;
        t->linux_prctl_dumpable = (uint8_t)arg2;
        return 0;
    case LINUX_PR_GET_NO_NEW_PRIVS:
        return t->linux_prctl_no_new_privs ? 1U : 0U;
    case LINUX_PR_SET_NO_NEW_PRIVS:
        if (arg2 != 1U || arg3 != 0U || arg4 != 0U || arg5 != 0U)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        t->linux_prctl_no_new_privs = 1;
        return 0;
    case LINUX_PR_GET_SECCOMP:
        return 0;
    default:
        return (uint64_t)(int64_t)-LINUX_EINVAL;
    }
}

static int linux_epoll_pwait(thread_t *thread, uint32_t epfd,
                             uint64_t user_events, int max_events,
                             int timeout, uint64_t user_sigmask,
                             uint64_t sigset_size,
                             thread_linux_epoll_t *peek_epoll);
extern uint64_t apic_ticks(void);
static uint64_t linux_vfs_lock_acquire(void);
static void linux_vfs_lock_release(uint64_t flags);
static int linux_socket_reference_add(thread_linux_socket_t *socket);
static int linux_socket_reference_drop(thread_linux_socket_t *socket);
#if defined(__aarch64__)
static void linux_aarch64_socket_close_deferred(thread_linux_socket_t *socket);
#else
static void linux_socket_close_deferred(thread_linux_socket_t *socket);
#endif

/* Linux's 64-bit struct flock layout is shared by x86-64 and AArch64. */
typedef struct {
    int16_t type, whence;
    uint32_t padding;
    int64_t start, length;
    int32_t pid;
    uint32_t trailing_padding;
} linux_flock64_t;
_Static_assert(sizeof(linux_flock64_t) == 32, "Linux flock layout");

static linux_record_lock_t linux_record_locks[LINUX_RECORD_LOCK_CAPACITY];
static spinlock_t linux_record_lock_guard = SPINLOCK_INIT;

/* Call while the descriptor table is locked when closing or replacing an fd. */
static void linux_record_close(thread_linux_process_t *process, vfs_file_t *file) {
    const void *device;
    uint64_t inode;
    if (!process || vfs_file_lock_identity(file, &device, &inode) != 0) return;
    uint64_t flags = spin_lock_irqsave(&linux_record_lock_guard);
    linux_record_drop(linux_record_locks, process, device, inode);
    spin_unlock_irqrestore(&linux_record_lock_guard, flags);
}

static void linux_record_close_all(thread_linux_process_t *process) {
    uint64_t flags = spin_lock_irqsave(&linux_record_lock_guard);
    linux_record_drop(linux_record_locks, process, NULL, 0);
    spin_unlock_irqrestore(&linux_record_lock_guard, flags);
}

static void linux_record_exec(thread_linux_process_t *old_process,
                              thread_linux_process_t *new_process) {
    uint64_t flags = spin_lock_irqsave(&linux_record_lock_guard);
    for (unsigned int i = 0; i < LINUX_RECORD_LOCK_CAPACITY; ++i)
        if (linux_record_locks[i].owner == old_process)
            linux_record_locks[i].owner = new_process;
    spin_unlock_irqrestore(&linux_record_lock_guard, flags);
}

static int linux_record_fcntl(thread_t *thread, uint64_t fd, uint64_t command,
                              uint64_t address) {
    linux_flock64_t lock;
    if (!thread || !thread->linux_process || fd >= THREAD_LINUX_FD_LIMIT)
        return -LINUX_EBADF;
    if (copy_from_user(thread, address, &lock, sizeof(lock)) != 0)
        return -LINUX_EFAULT;
    if (lock.type < LINUX_RECORD_READ || lock.type > LINUX_RECORD_UNLOCK ||
        (command == 5 && lock.type == LINUX_RECORD_UNLOCK) ||
        lock.whence < 0 || lock.whence > 2) return -LINUX_EINVAL;

    thread_linux_process_t *process = thread->linux_process;
    uint64_t flags = spin_lock_irqsave(&process->lock);
    vfs_file_t *file = process->fds[fd];
    uint32_t access = process->fd_open_flags[fd] & 3U;
    int retained = file && vfs_file_retain(file) == 0;
    spin_unlock_irqrestore(&process->lock, flags);
    if (!retained) return -LINUX_EBADF;

    int result = 0;
    int64_t base = 0;
    if (lock.whence != 0) {
        uint64_t vfs_flags = linux_vfs_lock_acquire();
        vfs_node_info_t info;
        uint64_t value = lock.whence == 1 ? vfs_tell(file) :
            vfs_fstat(file, &info) == 0 ? info.size : UINT64_MAX;
        linux_vfs_lock_release(vfs_flags);
        if (value > INT64_MAX) result = -LINUX_EINVAL;
        else base = (int64_t)value;
    }
    int64_t first = 0, last = INT64_MAX;
    if (!result && (__builtin_add_overflow(base, lock.start, &first) || first < 0))
        result = -LINUX_EINVAL;
    if (!result && lock.length > 0 &&
        __builtin_add_overflow(first, lock.length - 1, &last)) result = -LINUX_EINVAL;
    if (!result && lock.length < 0) {
        int64_t lower;
        if (__builtin_add_overflow(first, lock.length, &lower) || lower < 0)
            result = -LINUX_EINVAL;
        else { last = first - 1; first = lower; }
    }
    if (!result && command != 5 &&
        ((lock.type == LINUX_RECORD_READ && access == 1) ||
         (lock.type == LINUX_RECORD_WRITE && access == 0))) result = -LINUX_EBADF;
    const void *device = NULL;
    uint64_t inode = 0;
    if (!result && vfs_file_lock_identity(file, &device, &inode) != 0)
        result = -LINUX_EINVAL;
    uint64_t id = thread->group_id ? thread->group_id : thread->id;
    linux_record_lock_t request = { device, process, inode, first, last,
        id <= INT32_MAX ? (int32_t)id : 0, lock.type };
    while (!result) {
        flags = spin_lock_irqsave(&process->lock);
        if (process->fds[fd] != file) {
            spin_unlock_irqrestore(&process->lock, flags);
            result = -LINUX_EBADF;
            break;
        }
        uint64_t guard = spin_lock_irqsave(&linux_record_lock_guard);
        if (command == 5) {
            linux_record_lock_t conflict;
            if (linux_record_conflict(linux_record_locks, &request, &conflict)) {
                lock.type = conflict.type;
                lock.whence = 0;
                lock.start = conflict.first;
                lock.length = conflict.last == INT64_MAX ? 0 :
                    conflict.last - conflict.first + 1;
                lock.pid = conflict.pid;
            } else lock.type = LINUX_RECORD_UNLOCK;
        } else {
            int rc = linux_record_set(linux_record_locks, &request);
            result = rc == -1 ? -LINUX_EAGAIN : rc == -2 ? -37 : 0;
        }
        spin_unlock_irqrestore(&linux_record_lock_guard, guard);
        spin_unlock_irqrestore(&process->lock, flags);
        if (result != -LINUX_EAGAIN || command != 7) break;
        uint64_t pending = __atomic_load_n(&thread->linux_pending_signal_mask,
                                           __ATOMIC_ACQUIRE) |
            __atomic_load_n(&process->linux_pending_signal_mask, __ATOMIC_ACQUIRE);
        if (pending & ~thread->linux_signal_mask) { result = -4; break; }
        sched_sleep_ticks(1);
        result = 0;
    }
    if (!result && command == 5 &&
        copy_to_user(thread, address, &lock, sizeof(lock)) != 0) result = -LINUX_EFAULT;
    uint64_t vfs_flags = linux_vfs_lock_acquire();
    (void)vfs_close(file);
    linux_vfs_lock_release(vfs_flags);
    return result;
}
#if defined(__aarch64__)
extern int aarch64_platform_stall_microseconds(uint32_t microseconds);
#endif

static int linux_fd_in_use(thread_linux_process_t *process, uint32_t fd) {
    return process && fd < THREAD_LINUX_FD_LIMIT &&
        (process->fds[fd] || process->dir_fds[fd] || process->sockets[fd] ||
         process->epolls[fd] || process->eventfds[fd]);
}

/* Return with the process VM lock held. Operations that drop the spinlock
 * while owning mmap_busy must finish before a sibling changes its mappings. */
static uint64_t linux_mmap_lock_idle(thread_linux_process_t *process) {
    for (;;) {
        uint64_t flags = spin_lock_irqsave(&process->mmap_lock);
        if (!process->mmap_busy) return flags;
        spin_unlock_irqrestore(&process->mmap_lock, flags);
        sched_sleep_ticks(1);
    }
}

/* Called with mmap_lock held and no pointers into mmaps retained by the
 * caller. Keep indices stable across growth, including during VMA splits. */
static int linux_mmap_reserve_slots(thread_linux_process_t *process,
                                    uint32_t required) {
    if (required > THREAD_LINUX_MMAP_LIMIT - process->mmap_count) return -1;
    uint32_t needed = process->mmap_count + required;
    if (needed <= process->mmap_capacity) return 0;
    uint32_t capacity = process->mmap_capacity
        ? process->mmap_capacity : THREAD_LINUX_MMAP_INITIAL_CAPACITY;
    while (capacity < needed) {
        if (capacity >= THREAD_LINUX_MMAP_LIMIT / 2U) {
            capacity = THREAD_LINUX_MMAP_LIMIT;
            break;
        }
        capacity *= 2U;
    }
    thread_linux_mmap_region_t *entries = kmalloc((size_t)capacity * sizeof(*entries));
    if (!entries) return -1;
    memset(entries, 0, (size_t)capacity * sizeof(*entries));
    if (process->mmap_capacity)
        memcpy(entries, process->mmaps,
               (size_t)process->mmap_capacity * sizeof(*entries));
    kfree(process->mmaps);
    process->mmaps = entries;
    process->mmap_capacity = capacity;
    return 0;
}

static uint64_t linux_msync_shared(thread_t *thread, uint64_t start,
                                    uint64_t end) {
    thread_linux_process_t *process = thread->linux_process;
    uint64_t flags = linux_mmap_lock_idle(process);
    process->mmap_busy = 1;
    spin_unlock_irqrestore(&process->mmap_lock, flags);
    uint64_t cursor = start;
    int error = 0;
    while (cursor < end) {
        thread_linux_mmap_region_t *region = NULL;
        for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
            thread_linux_mmap_region_t *candidate = &process->mmaps[i];
            if (candidate->pages && cursor >= candidate->address &&
                cursor < candidate->address + candidate->pages * PAGE_SIZE) {
                region = candidate;
                break;
            }
        }
        if (!region) { error = -LINUX_ENOMEM; break; }
        cursor = region->address + region->pages * PAGE_SIZE;
    }
    if (!error) {
        cursor = start;
        while (cursor < end) {
            thread_linux_mmap_region_t *region = NULL;
            for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
                thread_linux_mmap_region_t *candidate = &process->mmaps[i];
                if (candidate->pages && cursor >= candidate->address &&
                    cursor < candidate->address + candidate->pages * PAGE_SIZE) {
                    region = candidate;
                    break;
                }
            }
            if (!region) { error = -LINUX_ENOMEM; break; }
            if ((region->flags & THREAD_LINUX_MMAP_FILE_SHARED) &&
                region->backing_file) {
                flags = linux_vfs_lock_acquire();
                int rc = vfs_sync(region->backing_file, 1);
                linux_vfs_lock_release(flags);
                if (rc) { error = -5; break; }
            }
            cursor = region->address + region->pages * PAGE_SIZE;
        }
    }
    flags = spin_lock_irqsave(&process->mmap_lock);
    process->mmap_busy = 0;
    spin_unlock_irqrestore(&process->mmap_lock, flags);
    return (uint64_t)(int64_t)error;
}

static int linux_fd_is_console(thread_linux_process_t *process, uint32_t fd) {
    if (!process || fd >= 3) return 0;
    uint64_t flags = spin_lock_irqsave(&process->lock);
    int is_console = (process->stdio_open_mask & (1U << fd)) &&
                     !linux_fd_in_use(process, fd);
    spin_unlock_irqrestore(&process->lock, flags);
    return is_console;
}

static int linux_eventfd_retain(thread_linux_eventfd_t *eventfd) {
    if (!eventfd || eventfd->refs == UINT32_MAX) return -1;
    ++eventfd->refs;
    return 0;
}

static int linux_eventfd_drop(thread_linux_eventfd_t *eventfd) {
    if (!eventfd || !eventfd->refs)
        kpanic("Linux eventfd reference underflow");
    return --eventfd->refs == 0;
}

static void linux_readiness_advance_generation(uint64_t *generation) {
    if (!generation) return;
    if (++*generation == 0) ++*generation;
}

/* Caller holds the process lock. A newly queued signal must leave an edge on
 * matching signalfd watches even if userspace drains it before epoll_wait. */
static void linux_signalfd_advance_generation_locked(
    thread_linux_process_t *process, uint64_t signal_bit) {
    if (!process || !signal_bit) return;
    for (uint32_t fd = 0; fd < THREAD_LINUX_FD_LIMIT; ++fd) {
        thread_linux_eventfd_t *signalfd = process->eventfds[fd];
        if (signalfd && signalfd->is_signalfd &&
            (signalfd->signal_mask & signal_bit))
            linux_readiness_advance_generation(
                &signalfd->readable_generation);
    }
}

/* Caller holds the process lock. A mask change can expose a signal that was
 * already pending, which is a new readable transition for matching signalfds. */
static void linux_signalfd_mask_changed_locked(
    thread_t *thread, uint64_t previous_mask, uint64_t new_mask) {
    if (!thread || !thread->linux_process) return;
    uint64_t newly_blocked = new_mask & ~previous_mask;
    if (!newly_blocked) return;
    uint64_t pending = __atomic_load_n(&thread->linux_pending_signal_mask,
                                       __ATOMIC_ACQUIRE) |
        __atomic_load_n(&thread->linux_process->linux_pending_signal_mask,
                        __ATOMIC_ACQUIRE);
    linux_signalfd_advance_generation_locked(
        thread->linux_process, newly_blocked & pending);
}

/* Caller holds the owning process lock. Generations let EPOLLET retain a
 * ready transition even if the descriptor becomes unready before epoll_wait. */
static void linux_eventfd_refresh_generations_locked(
    thread_linux_eventfd_t *eventfd, uint64_t previous_counter) {
    if (!eventfd || eventfd->is_signalfd) return;
    if (!previous_counter && eventfd->counter)
        linux_readiness_advance_generation(&eventfd->readable_generation);
    int was_writable = !eventfd->is_timerfd &&
        previous_counter < UINT64_MAX - 1U;
    int is_writable = !eventfd->is_timerfd &&
        eventfd->counter < UINT64_MAX - 1U;
    if (!was_writable && is_writable)
        linux_readiness_advance_generation(&eventfd->writable_generation);
}

static int linux_eventfd_create(thread_t *thread, uint32_t initial,
                                uint32_t flags) {
    if (!thread || !thread->linux_process) return -LINUX_EBADF;
    if (flags & ~LINUX_EVENTFD_FLAGS) return -LINUX_EINVAL;
    thread_linux_eventfd_t *eventfd = kmalloc(sizeof(*eventfd));
    if (!eventfd) return -LINUX_ENOMEM;
    memset(eventfd, 0, sizeof(*eventfd));
    eventfd->refs = 1;
    eventfd->flags = flags;
    eventfd->counter = initial;
    eventfd->readable_generation = initial ? 1U : 0U;
    eventfd->writable_generation = 1U;
    thread_linux_process_t *process = thread->linux_process;
    uint64_t lock_flags = spin_lock_irqsave(&process->lock);
    uint32_t fd = 3;
    while (fd < THREAD_LINUX_FD_LIMIT && linux_fd_in_use(process, fd)) ++fd;
    if (fd < THREAD_LINUX_FD_LIMIT) {
        process->eventfds[fd] = eventfd;
        process->fd_flags[fd] =
            (flags & LINUX_EFD_CLOEXEC) ? 1U : 0U;
    }
    spin_unlock_irqrestore(&process->lock, lock_flags);
    if (fd == THREAD_LINUX_FD_LIMIT) {
        kfree(eventfd);
        return -LINUX_EMFILE;
    }
    return (int)fd;
}

static int linux_signalfd4(thread_t *thread, uint64_t fd_argument,
                           uint64_t user_mask, uint64_t mask_size,
                           uint32_t flags) {
    if (!thread || !thread->linux_process) return -LINUX_EBADF;
    if (mask_size != LINUX_SIGNAL_SET_BYTES ||
        (flags & ~LINUX_SIGNALFD_FLAGS)) return -LINUX_EINVAL;
    if (!user_mask || !user_range(thread, user_mask,
                                  LINUX_SIGNAL_SET_BYTES, 0))
        return -LINUX_EFAULT;
    uint64_t signal_mask = 0;
    if (copy_from_user(thread, user_mask, &signal_mask,
                       LINUX_SIGNAL_SET_BYTES) != 0)
        return -LINUX_EFAULT;
#if !defined(__x86_64__)
    /* AArch64 has no rt_sigaction/sigreturn handler-frame path; keep its
     * signalfd ABI limited to the standard-signal subset. */
    uint64_t realtime_mask = UINT64_MAX << LINUX_SIGNAL_STANDARD_MAX;
    if (signal_mask & realtime_mask) return -LINUX_EOPNOTSUPP;
#endif
    signal_mask &= ~((1ULL << (LINUX_SIGKILL - 1U)) |
                     (1ULL << (LINUX_SIGSTOP - 1U)));

    /* The signalfd(2) ABI takes an int fd.  glibc's x86-64 wrapper places a
     * 32-bit -1 in edi (upper bits zero), so the syscall receives
     * 0x00000000ffffffff rather than a sign-extended -1.  Interpret the
     * argument as int32 exactly as Linux does; a 64-bit signed cast would
     * misclassify the create-fd form as an invalid existing descriptor
     * (EBADF). */
    int32_t signed_fd = (int32_t)(uint32_t)fd_argument;
    if (signed_fd < -1) return -LINUX_EINVAL;
    thread_linux_process_t *process = thread->linux_process;
    if (signed_fd >= 0) {
        if ((uint64_t)signed_fd >= THREAD_LINUX_FD_LIMIT)
            return -LINUX_EBADF;
        uint64_t lock_flags = spin_lock_irqsave(&process->lock);
        thread_linux_eventfd_t *signalfd = process->eventfds[signed_fd];
        if (!signalfd || !signalfd->is_signalfd) {
            spin_unlock_irqrestore(&process->lock, lock_flags);
            return -LINUX_EBADF;
        }
        uint64_t pending_mask = __atomic_load_n(
            &thread->linux_pending_signal_mask, __ATOMIC_ACQUIRE) |
            __atomic_load_n(&process->linux_pending_signal_mask,
                            __ATOMIC_ACQUIRE);
        uint64_t eligible_mask = pending_mask & thread->linux_signal_mask;
        int was_readable = !!(signalfd->signal_mask & eligible_mask);
        int is_readable = !!(signal_mask & eligible_mask);
        signalfd->signal_mask = signal_mask;
        signalfd->flags = flags & LINUX_SIGNALFD_NONBLOCK;
        if (!was_readable && is_readable)
            linux_readiness_advance_generation(
                &signalfd->readable_generation);
        process->fd_flags[signed_fd] =
            (flags & LINUX_SIGNALFD_CLOEXEC) ? 1U : 0U;
        spin_unlock_irqrestore(&process->lock, lock_flags);
        return (int)signed_fd;
    }

    thread_linux_eventfd_t *signalfd = kmalloc(sizeof(*signalfd));
    if (!signalfd) return -LINUX_ENOMEM;
    memset(signalfd, 0, sizeof(*signalfd));
    signalfd->refs = 1;
    signalfd->flags = flags & LINUX_SIGNALFD_NONBLOCK;
    signalfd->signal_mask = signal_mask;
    signalfd->is_signalfd = 1;

    uint64_t lock_flags = spin_lock_irqsave(&process->lock);
    uint32_t fd = 3;
    while (fd < THREAD_LINUX_FD_LIMIT && linux_fd_in_use(process, fd)) ++fd;
    if (fd < THREAD_LINUX_FD_LIMIT) {
        uint64_t pending_mask = __atomic_load_n(
            &thread->linux_pending_signal_mask, __ATOMIC_ACQUIRE) |
            __atomic_load_n(&process->linux_pending_signal_mask,
                            __ATOMIC_ACQUIRE);
        if (signal_mask & thread->linux_signal_mask & pending_mask)
            signalfd->readable_generation = 1;
        process->eventfds[fd] = signalfd;
        process->fd_flags[fd] =
            (flags & LINUX_SIGNALFD_CLOEXEC) ? 1U : 0U;
    }
    spin_unlock_irqrestore(&process->lock, lock_flags);
    if (fd == THREAD_LINUX_FD_LIMIT) {
        kfree(signalfd);
        return -LINUX_EMFILE;
    }
    return (int)fd;
}

#if defined(__x86_64__)
static void linux_x86_64_mark_signal_exit(thread_t *thread,
                                          uint32_t signal_number);
static void linux_child_mark_vfork_done(uint64_t pid);
#else
static void linux_x86_64_mark_signal_exit(thread_t *thread,
                                          uint32_t signal_number) {
    (void)thread;
    (void)signal_number;
}
#endif

#if defined(__aarch64__)
static int linux_signal_queue(thread_t *thread, int64_t pid,
                              uint32_t signal_number, int thread_directed) {
    if (!thread || !thread->linux_process) return -LINUX_ESRCH;
    uint64_t tgid = thread->group_id ? thread->group_id : thread->id;
    if (pid < 0) return -LINUX_EINVAL;
    if (pid != 0 && (uint64_t)pid != tgid) return -LINUX_EPERM;
    if (signal_number > LINUX_SIGNAL_MAX) return -LINUX_EINVAL;
    if (!signal_number) return 0;
    /* AArch64 has no rt_sigaction/rt_sigreturn handler-frame path yet, so
     * real-time signals remain a safe EOPNOTSUPP rather than an unhandled
     * delivery.  The x86-64 path implements the real-time 32-64 range and
     * the existing non-job-control standard signals. */
    if (signal_number > LINUX_SIGNAL_STANDARD_MAX)
        return -LINUX_EOPNOTSUPP;

    /* The Linux ABI currently supports blocked standard signals through
     * signalfd, but not rt_sigaction handler frames. For the common fatal
     * signals below, apply their default action when they are unblocked.
     * Exit statuses use the shell convention 128 + signal. SIGKILL is
     * unmaskable even if state was inherited or otherwise corrupted. */
    if (signal_number == LINUX_SIGKILL) {
        linux_x86_64_mark_signal_exit(thread, signal_number);
        thread_exit_group_with_status((int32_t)(128U + signal_number));
    }

    uint64_t bit = 1ULL << (signal_number - 1U);
    if (!(thread->linux_signal_mask & bit)) {
        if (signal_number == LINUX_SIGINT ||
            signal_number == LINUX_SIGABRT ||
            signal_number == LINUX_SIGTERM) {
            linux_x86_64_mark_signal_exit(thread, signal_number);
            thread_exit_group_with_status(
                (int32_t)(128U + signal_number));
        }
        return -LINUX_EOPNOTSUPP;
    }

    uint32_t sender = (uint32_t)tgid;
    thread_linux_process_t *process = thread->linux_process;
    uint64_t lock_flags = spin_lock_irqsave(&process->lock);
    if (thread_directed) {
        __atomic_store_n(&thread->linux_pending_signal_sender[signal_number],
                         sender, __ATOMIC_RELAXED);
        uint64_t previous = __atomic_fetch_or(
            &thread->linux_pending_signal_mask, bit, __ATOMIC_RELEASE);
        if (!(previous & bit))
            linux_signalfd_advance_generation_locked(process, bit);
    } else {
        __atomic_store_n(&process->linux_pending_signal_sender[signal_number],
                         sender, __ATOMIC_RELAXED);
        uint64_t previous = __atomic_fetch_or(
            &process->linux_pending_signal_mask, bit, __ATOMIC_RELEASE);
        if (!(previous & bit))
            linux_signalfd_advance_generation_locked(process, bit);
    }
    spin_unlock_irqrestore(&process->lock, lock_flags);
    return 0;
}

static int linux_tgkill_self(thread_t *thread, int64_t tgid, int64_t tid,
                             uint32_t signal_number) {
    uint64_t self_tgid = thread && thread->group_id
        ? thread->group_id : (thread ? thread->id : 0);
    if (!thread || tgid <= 0 || (uint64_t)tgid != self_tgid ||
        tid <= 0 || (uint64_t)tid != thread->id)
        return -LINUX_EPERM;
    return linux_signal_queue(thread, (int64_t)self_tgid,
                              signal_number, 1);
}
#endif /* __aarch64__ */

static int linux_rt_sigprocmask(thread_t *thread, uint64_t how,
                                uint64_t user_set, uint64_t user_oldset,
                                uint64_t set_size) {
    if (!thread || set_size != LINUX_SIGNAL_SET_BYTES)
        return -LINUX_EINVAL;
    if (user_set && !user_range(thread, user_set,
                                LINUX_SIGNAL_SET_BYTES, 0))
        return -LINUX_EFAULT;
    if (user_oldset && !user_range(thread, user_oldset,
                                   LINUX_SIGNAL_SET_BYTES, 1))
        return -LINUX_EFAULT;
    if (user_set && how > 2) return -LINUX_EINVAL;
    uint64_t requested = 0;
    if (user_set && copy_from_user(thread, user_set, &requested,
                                   LINUX_SIGNAL_SET_BYTES) != 0)
        return -LINUX_EFAULT;
    uint64_t previous = thread->linux_signal_mask;
    if (user_oldset && copy_to_user(thread, user_oldset, &previous,
                                    LINUX_SIGNAL_SET_BYTES) != 0)
        return -LINUX_EFAULT;
    if (user_set) {
        requested &= ~((1ULL << (LINUX_SIGKILL - 1U)) |
                       (1ULL << (LINUX_SIGSTOP - 1U)));
        thread_linux_process_t *process = thread->linux_process;
        uint64_t lock_flags = process
            ? spin_lock_irqsave(&process->lock) : 0;
        uint64_t current = thread->linux_signal_mask;
        uint64_t updated = current;
        if (how == 0) updated |= requested;
        else if (how == 1) updated &= ~requested;
        else updated = requested;
        thread->linux_signal_mask = updated;
        if (process) {
            linux_signalfd_mask_changed_locked(thread, current, updated);
            spin_unlock_irqrestore(&process->lock, lock_flags);
        }
    }
    return 0;
}

static uint64_t linux_signalfd_pending(thread_t *thread,
                                      thread_linux_eventfd_t *signalfd) {
    if (!thread || !thread->linux_process || !signalfd ||
        !signalfd->is_signalfd) return 0;
    uint64_t eligible = signalfd->signal_mask & thread->linux_signal_mask;
    if (!eligible) return 0;
    uint64_t thread_pending = __atomic_load_n(
        &thread->linux_pending_signal_mask, __ATOMIC_ACQUIRE);
    uint64_t process_pending = __atomic_load_n(
        &thread->linux_process->linux_pending_signal_mask, __ATOMIC_ACQUIRE);
    return (thread_pending | process_pending) & eligible;
}

static int64_t linux_signalfd_read(thread_t *thread,
                                   thread_linux_eventfd_t *signalfd,
                                   uint64_t user_buffer, uint64_t length) {
    if (length < sizeof(linux_signalfd_siginfo_t)) return -LINUX_EINVAL;
    if (!user_buffer || !user_range(thread, user_buffer, length, 1))
        return -LINUX_EFAULT;

    uint64_t record_limit = length / sizeof(linux_signalfd_siginfo_t);
    if (record_limit > LINUX_SIGNAL_MAX)
        record_limit = LINUX_SIGNAL_MAX;
    uint64_t byte_limit = record_limit * sizeof(linux_signalfd_siginfo_t);
    thread_linux_process_t *process = thread->linux_process;
    uint64_t lock_flags = spin_lock_irqsave(&process->lock);
    uint64_t descriptor_mask = signalfd->signal_mask;
    int nonblocking = !!(signalfd->flags & LINUX_SIGNALFD_NONBLOCK);
    spin_unlock_irqrestore(&process->lock, lock_flags);
    uint64_t completed = 0;
    for (;;) {
        /* completed is a byte count and record_limit is a record count; do
         * not compare them directly.  glibc signalfd reads may request
         * several records, and Linux returns all available records up to
         * that limit in one call. */
        while (completed < byte_limit) {
            uint64_t eligible = descriptor_mask & thread->linux_signal_mask;
            if (!eligible) break;
            uint64_t thread_pending = __atomic_load_n(
                &thread->linux_pending_signal_mask, __ATOMIC_ACQUIRE);
            uint64_t process_pending = __atomic_load_n(
                &process->linux_pending_signal_mask, __ATOMIC_ACQUIRE);
            uint64_t pending = (thread_pending | process_pending) & eligible;
            if (!pending) break;
            uint32_t signal_number =
                (uint32_t)__builtin_ctzll(pending) + 1U;
            uint64_t bit = 1ULL << (signal_number - 1U);
            linux_signalfd_siginfo_t info = {0};
            int consumed = 0;
            int consumed_thread_signal = 0;
            uint64_t previous = __atomic_fetch_and(
                &thread->linux_pending_signal_mask, ~bit, __ATOMIC_ACQ_REL);
            if (previous & bit) {
                info.sender_pid = __atomic_load_n(
                    &thread->linux_pending_signal_sender[signal_number],
                    __ATOMIC_RELAXED);
                consumed = 1;
                consumed_thread_signal = 1;
            } else {
                previous = __atomic_fetch_and(
                    &process->linux_pending_signal_mask, ~bit,
                    __ATOMIC_ACQ_REL);
                if (previous & bit) {
                    info.sender_pid = __atomic_load_n(
                        &process->linux_pending_signal_sender[signal_number],
                        __ATOMIC_RELAXED);
                    consumed = 1;
                }
            }
            if (!consumed) continue;
            info.signo = signal_number;
#if defined(__x86_64__)
            if (consumed_thread_signal) {
                info.code = __atomic_load_n(
                    &thread->linux_pending_signal_code[signal_number],
                    __ATOMIC_RELAXED);
                info.status = __atomic_load_n(
                    &thread->linux_pending_signal_status[signal_number],
                    __ATOMIC_RELAXED);
            } else {
                info.code = __atomic_load_n(
                    &process->linux_pending_signal_code[signal_number],
                    __ATOMIC_RELAXED);
                info.status = __atomic_load_n(
                    &process->linux_pending_signal_status[signal_number],
                    __ATOMIC_RELAXED);
            }
#else
            info.code = 0; /* SI_USER */
#endif
            uint64_t destination = user_buffer + completed;
            if (copy_to_user(thread, destination, &info, sizeof(info)) != 0) {
                if (consumed_thread_signal) {
                    __atomic_store_n(
                        &thread->linux_pending_signal_sender[signal_number],
                        info.sender_pid, __ATOMIC_RELAXED);
                    __atomic_fetch_or(&thread->linux_pending_signal_mask, bit,
                                      __ATOMIC_RELEASE);
                } else {
                    __atomic_store_n(
                        &process->linux_pending_signal_sender[signal_number],
                        info.sender_pid, __ATOMIC_RELAXED);
                    __atomic_fetch_or(&process->linux_pending_signal_mask,
                                      bit, __ATOMIC_RELEASE);
                }
                return completed ? (int64_t)completed : -LINUX_EFAULT;
            }
            completed += sizeof(info);
        }
        if (completed) return (int64_t)completed;
        if (nonblocking) return -LINUX_EAGAIN;
        sched_sleep_ticks(1);
    }
}

static uint64_t linux_timerfd_ticks(const linux_timespec64_t *ts) {
    if (ts->tv_sec < 0 || ts->tv_nsec < 0 || ts->tv_nsec >= 1000000000LL)
        return UINT64_MAX;
    if ((uint64_t)ts->tv_sec > UINT64_MAX / KERNEL_CLOCK_TICK_HZ)
        return UINT64_MAX;
    uint64_t ticks = (uint64_t)ts->tv_sec * KERNEL_CLOCK_TICK_HZ;
    uint64_t fraction =
        ((uint64_t)ts->tv_nsec + KERNEL_CLOCK_TICK_INCREMENT_NS - 1U) /
        KERNEL_CLOCK_TICK_INCREMENT_NS;
    return ticks > UINT64_MAX - fraction ? UINT64_MAX : ticks + fraction;
}

/* Absolute realtime timers use epoch ticks. Relative timers use monotonic
 * ticks so changes to the wall clock cannot alter their duration. */
static uint64_t linux_timerfd_now(int realtime, uint64_t monotonic) {
    if (!realtime) return monotonic;
    kernel_timespec64_t ts;
    if (kernel_clock_get_realtime(monotonic, &ts) != 0 || ts.tv_sec < 0 ||
        (uint64_t)ts.tv_sec > UINT64_MAX / KERNEL_CLOCK_TICK_HZ)
        return UINT64_MAX;
    uint64_t ticks = (uint64_t)ts.tv_sec * KERNEL_CLOCK_TICK_HZ;
    uint64_t fraction = (uint64_t)ts.tv_nsec / KERNEL_CLOCK_TICK_INCREMENT_NS;
    return ticks > UINT64_MAX - fraction ? UINT64_MAX : ticks + fraction;
}

static void linux_timerfd_update_locked(thread_linux_eventfd_t *timerfd,
                                         uint64_t now) {
    if (timerfd && timerfd->timerfd_deadline_realtime)
        now = linux_timerfd_now(1, now);
    if (now == UINT64_MAX) return;
    if (!timerfd || !timerfd->is_timerfd || !timerfd->deadline_ticks ||
        now < timerfd->deadline_ticks) return;
    uint64_t previous_counter = timerfd->counter;
    if (!timerfd->interval_ticks) {
        if (timerfd->counter != UINT64_MAX) ++timerfd->counter;
        timerfd->deadline_ticks = 0;
        linux_eventfd_refresh_generations_locked(timerfd, previous_counter);
        return;
    }
    uint64_t expirations = (now - timerfd->deadline_ticks) /
                           timerfd->interval_ticks + 1U;
    timerfd->counter = expirations > UINT64_MAX - timerfd->counter
        ? UINT64_MAX : timerfd->counter + expirations;
    if (expirations > (UINT64_MAX - timerfd->deadline_ticks) /
                      timerfd->interval_ticks)
        timerfd->deadline_ticks = UINT64_MAX;
    else timerfd->deadline_ticks += expirations * timerfd->interval_ticks;
    linux_eventfd_refresh_generations_locked(timerfd, previous_counter);
}

static int linux_timerfd_create(thread_t *thread, int clockid, uint32_t flags) {
    if (!thread || !thread->linux_process) return -LINUX_EBADF;
    if ((clockid != 0 && clockid != 1) || (flags & ~LINUX_TFD_FLAGS))
        return -LINUX_EINVAL;
    if (clockid == 0 && linux_timerfd_now(1, apic_ticks()) == UINT64_MAX)
        return -LINUX_EIO;
    thread_linux_eventfd_t *timerfd = kmalloc(sizeof(*timerfd));
    if (!timerfd) return -LINUX_ENOMEM;
    memset(timerfd, 0, sizeof(*timerfd));
    timerfd->refs = 1;
    timerfd->flags = flags;
    timerfd->is_timerfd = 1;
    timerfd->timerfd_clock_realtime = clockid == 0;
    thread_linux_process_t *process = thread->linux_process;
    uint64_t lock_flags = spin_lock_irqsave(&process->lock);
    uint32_t fd = 3;
    while (fd < THREAD_LINUX_FD_LIMIT && linux_fd_in_use(process, fd)) ++fd;
    if (fd < THREAD_LINUX_FD_LIMIT) {
        process->eventfds[fd] = timerfd;
        process->fd_flags[fd] = (flags & LINUX_TFD_CLOEXEC) ? 1U : 0U;
    }
    spin_unlock_irqrestore(&process->lock, lock_flags);
    if (fd == THREAD_LINUX_FD_LIMIT) { kfree(timerfd); return -LINUX_EMFILE; }
    return (int)fd;
}

static int64_t linux_timerfd_settime(thread_t *thread, uint64_t fd,
                                     uint32_t flags, uint64_t new_ptr,
                                     uint64_t old_ptr) {
    if (!thread || !thread->linux_process || fd >= THREAD_LINUX_FD_LIMIT)
        return -LINUX_EBADF;
    if (flags & ~(LINUX_TFD_TIMER_ABSTIME | LINUX_TFD_TIMER_CANCEL_ON_SET))
        return -LINUX_EINVAL;
    linux_itimerspec64_t value, old = {0};
    if (!new_ptr || !user_range(thread, new_ptr, sizeof(value), 0) ||
        copy_from_user(thread, new_ptr, &value, sizeof(value)) != 0)
        return -LINUX_EFAULT;
    uint64_t interval = linux_timerfd_ticks(&value.it_interval);
    uint64_t initial = linux_timerfd_ticks(&value.it_value);
    if (interval == UINT64_MAX || initial == UINT64_MAX) return -LINUX_EINVAL;
    thread_linux_process_t *process = thread->linux_process;
    uint64_t lock_flags = spin_lock_irqsave(&process->lock);
    thread_linux_eventfd_t *timerfd = process->eventfds[fd];
    if (!timerfd || !timerfd->is_timerfd || linux_eventfd_retain(timerfd)) {
        spin_unlock_irqrestore(&process->lock, lock_flags); return -LINUX_EBADF;
    }
    uint64_t monotonic = apic_ticks();
    int realtime_deadline = timerfd->timerfd_clock_realtime &&
                            (flags & LINUX_TFD_TIMER_ABSTIME);
    uint64_t now = linux_timerfd_now(realtime_deadline, monotonic);
    if (now == UINT64_MAX) {
        int free_timerfd = linux_eventfd_drop(timerfd);
        spin_unlock_irqrestore(&process->lock, lock_flags);
        if (free_timerfd) kfree(timerfd);
        return -LINUX_EIO;
    }
    linux_timerfd_update_locked(timerfd, monotonic);
    uint64_t old_now = linux_timerfd_now(timerfd->timerfd_deadline_realtime,
                                         monotonic);
    old.it_interval.tv_sec = (int64_t)(timerfd->interval_ticks /
                                        KERNEL_CLOCK_TICK_HZ);
    old.it_interval.tv_nsec =
        (int64_t)(timerfd->interval_ticks % KERNEL_CLOCK_TICK_HZ) *
        KERNEL_CLOCK_TICK_INCREMENT_NS;
    uint64_t remaining = old_now != UINT64_MAX && timerfd->deadline_ticks > old_now
        ? timerfd->deadline_ticks - old_now : 0;
    old.it_value.tv_sec = (int64_t)(remaining / KERNEL_CLOCK_TICK_HZ);
    old.it_value.tv_nsec =
        (int64_t)(remaining % KERNEL_CLOCK_TICK_HZ) *
        KERNEL_CLOCK_TICK_INCREMENT_NS;
    timerfd->interval_ticks = interval;
    timerfd->timerfd_deadline_realtime = realtime_deadline;
    timerfd->deadline_ticks = !initial ? 0 :
        ((flags & LINUX_TFD_TIMER_ABSTIME) ? initial :
         (initial > UINT64_MAX - now ? UINT64_MAX : now + initial));
    uint64_t previous_counter = timerfd->counter;
    timerfd->counter = 0;
    linux_eventfd_refresh_generations_locked(timerfd, previous_counter);
    spin_unlock_irqrestore(&process->lock, lock_flags);
    int rc = old_ptr && (!user_range(thread, old_ptr, sizeof(old), 1) ||
        copy_to_user(thread, old_ptr, &old, sizeof(old)) != 0) ? -LINUX_EFAULT : 0;
    lock_flags = spin_lock_irqsave(&process->lock);
    int free_timerfd = linux_eventfd_drop(timerfd);
    spin_unlock_irqrestore(&process->lock, lock_flags);
    if (free_timerfd) kfree(timerfd);
    return rc;
}

static int64_t linux_timerfd_gettime(thread_t *thread, uint64_t fd,
                                     uint64_t value_ptr) {
    if (!thread || !thread->linux_process || fd >= THREAD_LINUX_FD_LIMIT)
        return -LINUX_EBADF;
    if (!value_ptr || !user_range(thread, value_ptr, sizeof(linux_itimerspec64_t), 1))
        return -LINUX_EFAULT;
    thread_linux_process_t *process = thread->linux_process;
    uint64_t lock_flags = spin_lock_irqsave(&process->lock);
    thread_linux_eventfd_t *timerfd = process->eventfds[fd];
    if (!timerfd || !timerfd->is_timerfd || linux_eventfd_retain(timerfd)) {
        spin_unlock_irqrestore(&process->lock, lock_flags); return -LINUX_EBADF;
    }
    uint64_t monotonic = apic_ticks();
    linux_timerfd_update_locked(timerfd, monotonic);
    uint64_t now = linux_timerfd_now(timerfd->timerfd_deadline_realtime,
                                    monotonic);
    if (now == UINT64_MAX) {
        spin_unlock_irqrestore(&process->lock, lock_flags); return -LINUX_EIO;
    }
    linux_itimerspec64_t value = {0};
    value.it_interval.tv_sec = (int64_t)(timerfd->interval_ticks /
                                          KERNEL_CLOCK_TICK_HZ);
    value.it_interval.tv_nsec =
        (int64_t)(timerfd->interval_ticks % KERNEL_CLOCK_TICK_HZ) *
        KERNEL_CLOCK_TICK_INCREMENT_NS;
    uint64_t remaining = timerfd->deadline_ticks > now ? timerfd->deadline_ticks - now : 0;
    value.it_value.tv_sec = (int64_t)(remaining / KERNEL_CLOCK_TICK_HZ);
    value.it_value.tv_nsec =
        (int64_t)(remaining % KERNEL_CLOCK_TICK_HZ) *
        KERNEL_CLOCK_TICK_INCREMENT_NS;
    spin_unlock_irqrestore(&process->lock, lock_flags);
    int rc = copy_to_user(thread, value_ptr, &value, sizeof(value)) == 0 ? 0 : -LINUX_EFAULT;
    lock_flags = spin_lock_irqsave(&process->lock);
    int free_timerfd = linux_eventfd_drop(timerfd);
    spin_unlock_irqrestore(&process->lock, lock_flags);
    if (free_timerfd) kfree(timerfd);
    return rc;
}

static int64_t linux_eventfd_io(thread_t *thread, uint64_t fd,
                                uint64_t user_buffer, uint64_t length,
                                int is_write) {
    if (!thread || !thread->linux_process ||
        fd >= THREAD_LINUX_FD_LIMIT)
        return INT64_MIN;
    uint32_t index = (uint32_t)fd;
    thread_linux_process_t *process = thread->linux_process;
    uint64_t lock_flags = spin_lock_irqsave(&process->lock);
    thread_linux_eventfd_t *eventfd = process->eventfds[index];
    if (!eventfd || linux_eventfd_retain(eventfd) != 0) {
        spin_unlock_irqrestore(&process->lock, lock_flags);
        return INT64_MIN;
    }
    int is_timerfd = eventfd->is_timerfd;
    int is_signalfd = eventfd->is_signalfd;
    spin_unlock_irqrestore(&process->lock, lock_flags);

    if (is_signalfd) {
        int64_t result = is_write ? -LINUX_EBADF :
            linux_signalfd_read(thread, eventfd, user_buffer, length);
        lock_flags = spin_lock_irqsave(&process->lock);
        int free_signalfd = linux_eventfd_drop(eventfd);
        spin_unlock_irqrestore(&process->lock, lock_flags);
        if (free_signalfd) kfree(eventfd);
        return result;
    }

    if (is_timerfd && is_write) {
        lock_flags = spin_lock_irqsave(&process->lock);
        int free_timerfd = linux_eventfd_drop(eventfd);
        spin_unlock_irqrestore(&process->lock, lock_flags);
        if (free_timerfd) kfree(eventfd);
        return -LINUX_EBADF;
    }

    int64_t validation_error = 0;
    /* Linux eventfd/timerfd reads accept a buffer of at least 8 bytes and
     * return 8; libuv's uv__async_io reads an eventfd with a 1024-byte
     * buffer. Writes still require exactly 8 bytes. */
    if ((is_write && length != sizeof(uint64_t)) ||
        (!is_write && length < sizeof(uint64_t)))
        validation_error = -LINUX_EINVAL;
    else if (!user_buffer ||
             !user_range(thread, user_buffer, sizeof(uint64_t),
                         is_write ? 0 : 1))
        validation_error = -LINUX_EFAULT;
    uint64_t value = 0;
    if (!validation_error && is_write &&
        copy_from_user(thread, user_buffer, &value, sizeof(value)) != 0)
        validation_error = -LINUX_EFAULT;
    if (!validation_error && is_write && value == UINT64_MAX)
        validation_error = -LINUX_EINVAL;

    int64_t result = validation_error;
    if (validation_error) goto release_eventfd;
    for (;;) {
        lock_flags = spin_lock_irqsave(&process->lock);
        if (eventfd->is_timerfd) linux_timerfd_update_locked(eventfd, apic_ticks());
        if (is_write) {
            if (value <= UINT64_MAX - 1U - eventfd->counter) {
                uint64_t previous_counter = eventfd->counter;
                eventfd->counter += value;
                linux_eventfd_refresh_generations_locked(
                    eventfd, previous_counter);
                spin_unlock_irqrestore(&process->lock, lock_flags);
                result = (int64_t)sizeof(value);
                break;
            }
        } else if (eventfd->counter) {
            value = (!eventfd->is_timerfd &&
                     (eventfd->flags & LINUX_EFD_SEMAPHORE))
                ? 1U : eventfd->counter;
            uint64_t previous_counter = eventfd->counter;
            eventfd->counter -= value;
            linux_eventfd_refresh_generations_locked(
                eventfd, previous_counter);
            spin_unlock_irqrestore(&process->lock, lock_flags);
            result = copy_to_user(thread, user_buffer, &value,
                                  sizeof(value)) == 0
                ? (int64_t)sizeof(value) : -LINUX_EFAULT;
            break;
        }
        int nonblocking = !!(eventfd->flags & LINUX_EFD_NONBLOCK);
        spin_unlock_irqrestore(&process->lock, lock_flags);
        if (nonblocking) {
            result = -LINUX_EAGAIN;
            break;
        }
        sched_sleep_ticks(1);
    }

release_eventfd:
    lock_flags = spin_lock_irqsave(&process->lock);
    int free_eventfd = linux_eventfd_drop(eventfd);
    spin_unlock_irqrestore(&process->lock, lock_flags);
    if (free_eventfd) kfree(eventfd);
    return result;
}

static int linux_epoll_retain(thread_linux_epoll_t *epoll) {
    if (!epoll || epoll->refs == UINT32_MAX) return -1;
    ++epoll->refs;
    return 0;
}

static int linux_epoll_drop(thread_linux_epoll_t *epoll) {
    if (!epoll || !epoll->refs) kpanic("Linux epoll reference underflow");
    if (--epoll->refs) return 0;
    for (uint32_t i = 0; i < epoll->count; ++i) {
        thread_linux_eventfd_t *eventfd = epoll->watches[i].eventfd;
        if (eventfd && linux_eventfd_drop(eventfd)) kfree(eventfd);
    }
    return 1;
}

static void linux_epoll_forget_socket_locked(
    thread_linux_process_t *process, uint32_t fd,
    thread_linux_socket_t *socket) {
    if (!process || !socket) return;
    uint32_t alias = THREAD_LINUX_FD_LIMIT;
    for (uint32_t i = 3; i < THREAD_LINUX_FD_LIMIT; ++i) {
        if (i != fd && process->sockets[i] == socket) {
            alias = i;
            break;
        }
    }
    for (uint32_t slot = 3; slot < THREAD_LINUX_FD_LIMIT; ++slot) {
        thread_linux_epoll_t *epoll = process->epolls[slot];
        if (!epoll) continue;
        for (uint32_t i = 0; i < epoll->count;) {
            thread_linux_epoll_watch_t *watch = &epoll->watches[i];
            if (watch->socket != socket) {
                ++i;
                continue;
            }
            if (alias < THREAD_LINUX_FD_LIMIT) {
                watch->fd = alias;
                ++i;
            } else {
                epoll->watches[i] = epoll->watches[--epoll->count];
            }
        }
    }
}

static void linux_epoll_forget_eventfd_locked(
    thread_linux_process_t *process, uint32_t fd,
    thread_linux_eventfd_t *eventfd) {
    if (!process || !eventfd) return;
    uint32_t alias = THREAD_LINUX_FD_LIMIT;
    for (uint32_t i = 3; i < THREAD_LINUX_FD_LIMIT; ++i) {
        if (i != fd && process->eventfds[i] == eventfd) {
            alias = i;
            break;
        }
    }
    for (uint32_t slot = 3; slot < THREAD_LINUX_FD_LIMIT; ++slot) {
        thread_linux_epoll_t *epoll = process->epolls[slot];
        if (!epoll) continue;
        for (uint32_t i = 0; i < epoll->count;) {
            thread_linux_epoll_watch_t *watch = &epoll->watches[i];
            if (watch->eventfd != eventfd) {
                ++i;
                continue;
            }
            if (alias < THREAD_LINUX_FD_LIMIT) {
                watch->fd = alias;
                ++i;
            } else {
                epoll->watches[i] = epoll->watches[--epoll->count];
                if (linux_eventfd_drop(eventfd)) kfree(eventfd);
            }
        }
    }
}



static int linux_socket_reference_add(thread_linux_socket_t *socket) {
    uint32_t refs = __atomic_load_n(&socket->refs, __ATOMIC_RELAXED);
    for (;;) {
        if (refs == UINT32_MAX) return -1;
        if (__atomic_compare_exchange_n(&socket->refs, &refs, refs + 1,
                                        0, __ATOMIC_ACQ_REL,
                                        __ATOMIC_RELAXED)) return 0;
    }
}

static int linux_socket_reference_drop(thread_linux_socket_t *socket) {
    uint32_t refs = __atomic_load_n(&socket->refs, __ATOMIC_RELAXED);
    for (;;) {
        if (!refs) kpanic("Linux socket reference underflow");
        if (__atomic_compare_exchange_n(&socket->refs, &refs, refs - 1,
                                        0, __ATOMIC_ACQ_REL,
                                        __ATOMIC_RELAXED)) return refs == 1;
    }
}

static void linux_local_socket_track(thread_t *thread,
                                     thread_linux_socket_t *socket) {
    if (!thread || !socket || socket->backend != LINUX_LOCAL_SOCKET_BACKEND)
        return;
    uint8_t expected = 0;
    if (!__atomic_compare_exchange_n(&thread->linux_local_socket_ref_state,
                                    &expected, 2, 0, __ATOMIC_ACQ_REL,
                                    __ATOMIC_ACQUIRE))
        kpanic("nested Linux local-socket operation reference");
    __atomic_store_n(&thread->linux_local_socket_wait_ref, socket,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&thread->linux_local_socket_ref_state, 1,
                     __ATOMIC_RELEASE);
}

/* Returns true when the normal syscall path still owns its socket reference.
 * State 3 means the scheduler's thread-exit callback already released it. */
static int linux_local_socket_track_release(thread_t *thread,
                                            thread_linux_socket_t *socket) {
    if (!thread || !socket || socket->backend != LINUX_LOCAL_SOCKET_BACKEND)
        return 1;
    for (;;) {
        uint8_t state = __atomic_load_n(
            &thread->linux_local_socket_ref_state, __ATOMIC_ACQUIRE);
        if (state == 2) continue;
        if (state == 3) return 0;
        if (state == 0) return 1; /* poll holds an untracked reference */
        uint8_t expected = 1;
        if (!__atomic_compare_exchange_n(
                &thread->linux_local_socket_ref_state, &expected, 0, 0,
                __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) continue;
        thread_linux_socket_t *tracked = __atomic_exchange_n(
            &thread->linux_local_socket_wait_ref, NULL, __ATOMIC_ACQ_REL);
        if (tracked != socket)
            kpanic("Linux local-socket operation reference mismatch");
        return 1;
    }
}

static thread_linux_socket_t *linux_local_socket_reclaim_thread_ref(
    thread_t *thread) {
    if (!thread) return NULL;
    for (;;) {
        uint8_t state = __atomic_load_n(
            &thread->linux_local_socket_ref_state, __ATOMIC_ACQUIRE);
        if (state == 2) continue;
        if (state != 1) return NULL;
        uint8_t expected = 1;
        if (!__atomic_compare_exchange_n(
                &thread->linux_local_socket_ref_state, &expected, 3, 0,
                __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) continue;
        thread_linux_socket_t *socket = __atomic_exchange_n(
            &thread->linux_local_socket_wait_ref, NULL, __ATOMIC_ACQ_REL);
        if (!socket) kpanic("Linux local-socket reference disappeared");
        return socket;
    }
}

static int linux_statx_from_info(const vfs_node_info_t *info, uint64_t inode,
                                 linux_statx_t *statx) {
    if (!info || !statx || info->size > INT64_MAX)
        return -LINUX_EOVERFLOW;
    memset(statx, 0, sizeof(*statx));
    statx->mask = 0x71FU;
    if (info->atime) statx->mask |= 0x20U; /* STATX_ATIME */
    if (info->mtime) statx->mask |= 0x40U; /* STATX_MTIME */
    if (info->ctime) statx->mask |= 0x80U; /* STATX_CTIME */
    if (info->birthtime) statx->mask |= 0x800U; /* STATX_BTIME */
    statx->atime.tv_sec = (int64_t)info->atime;
    statx->btime.tv_sec = (int64_t)info->birthtime;
    statx->ctime.tv_sec = (int64_t)info->ctime;
    statx->mtime.tv_sec = (int64_t)info->mtime;
    statx->blksize = PAGE_SIZE;
    statx->nlink = (info->flags & VFS_NODE_DIRECTORY) ? 2U : 1U;
    statx->mode = (uint16_t)(info->mode ? info->mode
        : (info->flags & VFS_NODE_DIRECTORY)
            ? 0040000U | 0755U : 0100000U | 0644U);
    statx->inode = info->inode ? info->inode : inode;
    if (info->rdev) {
        statx->rdev_major = (uint32_t)((info->rdev >> 8) & 0xfffU);
        statx->rdev_minor = (uint32_t)(info->rdev & 0xffU);
    } else if ((info->flags & VFS_NODE_CHARACTER) && info->inode == 3) {
        statx->rdev_major = 10;
        statx->rdev_minor = 200;
    }
    statx->size = info->size;
    statx->blocks = (info->size + 511U) / 512U;
    return 0;
}

static void linux_pipe_stat_info(uint64_t fd, vfs_node_info_t *info) {
    memset(info, 0, sizeof(*info));
    info->inode = fd + 1U;
    info->mode = 0010000U | 0600U; /* private FIFO */
}

/* Linux 64-bit statfs layout shared by x86-64 and AArch64. */
typedef struct {
    uint64_t type;
    uint64_t block_size;
    uint64_t blocks;
    uint64_t free_blocks;
    uint64_t available_blocks;
    uint64_t files;
    uint64_t free_files;
    int32_t fsid[2];
    uint64_t name_max;
    uint64_t fragment_size;
    uint64_t flags;
    uint64_t spare[4];
} linux_statfs_t;

_Static_assert(sizeof(linux_statfs_t) == 120,
               "Linux 64-bit statfs ABI size");

static void linux_statfs_from_vfs(const vfs_fs_info_t *source,
                                  linux_statfs_t *destination) {
    memset(destination, 0, sizeof(*destination));
    destination->type = source->type;
    destination->block_size = source->block_size;
    destination->blocks = source->blocks;
    destination->free_blocks = source->free_blocks;
    destination->available_blocks = source->available_blocks;
    destination->files = source->files;
    destination->free_files = source->free_files;
    destination->fsid[0] = source->fsid[0];
    destination->fsid[1] = source->fsid[1];
    destination->name_max = source->name_max;
    destination->fragment_size = source->block_size;
    destination->flags = source->flags;
}
#if defined(__x86_64__)
typedef struct windows_vfs_open_path {
    struct windows_vfs_open_path *next;
    char path[];
} windows_vfs_open_path_t;

static windows_vfs_open_path_t *windows_vfs_open_paths;

/* The caller holds linux_vfs_lock. Windows handles currently request
 * exclusive sharing, so every Win32 open path blocks conflicting opens,
 * deletes, and moves across threads until the handle closes. */
static int windows_vfs_path_open_locked(const char *path) {
    for (windows_vfs_open_path_t *entry = windows_vfs_open_paths;
         entry; entry = entry->next) {
        if (strcmp(entry->path, path) == 0) return 1;
    }
    return 0;
}

static void windows_vfs_path_register_locked(
    thread_t *owner, uint32_t slot, windows_vfs_open_path_t *entry) {
    if (!owner || slot >= THREAD_WINDOWS_FILE_LIMIT || !entry ||
        owner->windows_vfs_file_paths[slot])
        kpanic("Win32 VFS path registration invariant");
    entry->next = windows_vfs_open_paths;
    windows_vfs_open_paths = entry;
    owner->windows_vfs_file_paths[slot] = entry;
}

static void windows_vfs_path_release_locked(thread_t *owner, uint32_t slot) {
    if (!owner || slot >= THREAD_WINDOWS_FILE_LIMIT) return;
    windows_vfs_open_path_t *entry = owner->windows_vfs_file_paths[slot];
    if (!entry) return;
    windows_vfs_open_path_t **link = &windows_vfs_open_paths;
    while (*link && *link != entry) link = &(*link)->next;
    if (!*link) kpanic("Win32 VFS path registry lost an open handle");
    *link = entry->next;
    owner->windows_vfs_file_paths[slot] = 0;
    kfree(entry);
}
#endif
#if defined(__x86_64__)
#include <lwip/sockets.h>
#include <lwip/inet.h>
#include <lwip/errno.h>
#define LINUX_EBADF 9
#define LINUX_E2BIG 7
#define LINUX_ENOEXEC 8
#define LINUX_EACCES 13
#define LINUX_EFAULT 14
#define LINUX_EINVAL 22
#define LINUX_ECHILD 10
#define LINUX_EAFNOSUPPORT 97
#define LINUX_ENOMEM 12
#define LINUX_EMFILE 24
#define LINUX_ENOSYS 38
#define LINUX_ENOTTY 25
#define LINUX_EAGAIN 11
#define LINUX_ESPIPE 29
#endif
#include <lwip/sys.h>
#include <lwip/priv/sockets_priv.h>
#if defined(__aarch64__)
#include <lwip/sockets.h>
#include <lwip/errno.h>
#define LINUX_A64_ENOENT 2
#define LINUX_A64_EISDIR 21
#endif

/* An epoll descriptor is readable while it has a deliverable event. Polling
 * it must leave edge-triggered and one-shot events untouched. */
static short linux_epoll_poll_ready(thread_t *thread,
                                    thread_linux_epoll_t *epoll, short events) {
    if (!(events & POLLIN)) return 0;
    int ready = linux_epoll_pwait(thread, 0, 0, 1, 0, 0, 0, epoll);
    return ready < 0 ? POLLERR : ready ? POLLIN : 0;
}

static short linux_poll_events_to_kernel(short events) {
    unsigned int input = (unsigned short)events;
    short result = 0;
    if (input & LINUX_POLLIN) result |= POLLIN;
    if (input & LINUX_POLLPRI) result |= POLLPRI;
    if (input & LINUX_POLLOUT) result |= POLLOUT;
    if (input & LINUX_POLLERR) result |= POLLERR;
    if (input & LINUX_POLLHUP) result |= POLLHUP;
    if (input & LINUX_POLLNVAL) result |= POLLNVAL;
    if (input & LINUX_POLLRDNORM) result |= POLLIN;
    if (input & LINUX_POLLRDBAND) result |= POLLPRI;
    if (input & LINUX_POLLWRNORM) result |= POLLOUT;
    if (input & LINUX_POLLWRBAND) result |= POLLOUT;
    if (input & LINUX_POLLRDHUP) result |= POLLHUP;
    return result;
}

static short linux_poll_revents_to_user(short kernel_revents,
                                        short user_events) {
    unsigned int input = (unsigned short)kernel_revents;
    unsigned int requested = (unsigned short)user_events;
    short result = 0;
    if (input & POLLIN) {
        result |= (short)LINUX_POLLIN;
        if (requested & LINUX_POLLRDNORM) result |= (short)LINUX_POLLRDNORM;
        if (requested & LINUX_POLLRDBAND) result |= (short)LINUX_POLLRDBAND;
    }
    if (input & POLLPRI) {
        result |= (short)LINUX_POLLPRI;
        if (requested & LINUX_POLLRDBAND) result |= (short)LINUX_POLLRDBAND;
    }
    if (input & POLLOUT) {
        result |= (short)LINUX_POLLOUT;
        if (requested & LINUX_POLLWRNORM) result |= (short)LINUX_POLLWRNORM;
        if (requested & LINUX_POLLWRBAND) result |= (short)LINUX_POLLWRBAND;
    }
    if (input & POLLERR) result |= (short)LINUX_POLLERR;
    if (input & POLLHUP) {
        result |= (short)LINUX_POLLHUP;
        if (requested & LINUX_POLLRDHUP) result |= (short)LINUX_POLLRDHUP;
    }
    if (input & POLLNVAL) result |= (short)LINUX_POLLNVAL;
    return result;
}

static short linux_eventfd_poll_ready_locked(
    thread_t *thread, thread_linux_eventfd_t *eventfd, short requested) {
    if (!eventfd) return POLLNVAL;
    if (eventfd->is_signalfd)
        return linux_signalfd_pending(thread, eventfd)
            ? requested & POLLIN : 0;
    if (eventfd->is_timerfd) linux_timerfd_update_locked(eventfd, apic_ticks());
    short ready = 0;
    if (eventfd->counter) ready |= requested & POLLIN;
    if (!eventfd->is_timerfd && eventfd->counter < UINT64_MAX - 1U)
        ready |= requested & POLLOUT;
    return ready;
}

static uint64_t linux_display_process_lock(thread_linux_process_t *process) {
#if defined(__aarch64__)
    return spin_lock_irqsave(&process->lock);
#else
    (void)process; /* x86-64 syscall dispatch already holds this lock. */
    return 0;
#endif
}

static void linux_display_process_unlock(thread_linux_process_t *process,
                                        uint64_t flags) {
#if defined(__aarch64__)
    spin_unlock_irqrestore(&process->lock, flags);
#else
    (void)process;
    (void)flags;
#endif
}

static int linux_display_process_cleanup(thread_linux_process_t *process) {
    if (!process) return 1;
    sched_lock();
    if (!__atomic_load_n(&process->display_mapped, __ATOMIC_ACQUIRE)) {
        sched_unlock();
        return 1;
    }
    memobj_t *mo = framebuffer_get_memobj();
    uint64_t virt = __atomic_load_n(&process->display_mapping_base,
                                    __ATOMIC_ACQUIRE);
    if (!mo || memobj_unmap_framebuffer_user(process->pml4, mo, virt) != 0) {
        /* Keep the process, mapping record, and page table alive for retry. */
        sched_unlock();
        return 0;
    }
    __atomic_store_n(&process->display_mapped, 0U, __ATOMIC_RELEASE);
    __atomic_store_n(&process->display_mapping_base, 0U, __ATOMIC_RELEASE);
    sched_unlock();
    return 1;
}

/* Architecture syscall wrappers retry old address-space cleanup until the
 * framebuffer mapping is gone. Keeping these fields set on failure retains
 * the process record and page table instead of losing the retry handle. */
static void linux_retry_exec_reap(thread_t *thread) {
    if (!thread || !thread->linux_exec_reap_process) return;
    thread_linux_process_t *retired = thread->linux_exec_reap_process;
    uint64_t retired_pml4 = thread->linux_exec_reap_pml4;
    if (!linux_display_process_cleanup(retired)) {
        kprintf("display: retaining retired Linux process page table for retry after framebuffer unmap failure\n");
        return;
    }
    sched_lock();
    thread->linux_exec_reap_process = 0;
    thread->linux_exec_reap_pml4 = 0;
    linux_mm_release_pml4(retired_pml4);
    sched_unlock();
#if defined(__x86_64__)
    x86_ldt_free_process(retired);
#endif
    kfree(retired->mmaps);
    kfree(retired);
}

/* Linux and lwIP intentionally use different SOL_SOCKET and SO_* numbers.
 * Keep the Linux ABI at the syscall boundary and translate only options that
 * this lwIP configuration implements. */
static int linux_socket_option_translate(int level, int option,
                                         int *lwip_level,
                                         int *lwip_option) {
    if (!lwip_level || !lwip_option) return 0;
    if (level == 1) { /* Linux SOL_SOCKET */
        *lwip_level = SOL_SOCKET;
        switch (option) {
        case 2: *lwip_option = SO_REUSEADDR; return 1;
        case 3: *lwip_option = SO_TYPE; return 1;
        case 4: *lwip_option = SO_ERROR; return 1;
        case 6: *lwip_option = SO_BROADCAST; return 1;
        case 7: *lwip_option = SO_SNDBUF; return 1;
        case 8: *lwip_option = SO_RCVBUF; return 1;
        case 9: *lwip_option = SO_KEEPALIVE; return 1;
        case 13: *lwip_option = SO_LINGER; return 1;
        case 20: *lwip_option = SO_RCVTIMEO; return 1;
        case 21: *lwip_option = SO_SNDTIMEO; return 1;
        case 30: *lwip_option = SO_ACCEPTCONN; return 1;
        default: return 0;
        }
    }
    if (level == IPPROTO_IP) {
        *lwip_level = IPPROTO_IP;
        if (option == IP_TOS || option == IP_TTL || option == IP_PKTINFO) {
            *lwip_option = option;
            return 1;
        }
        return 0;
    }
    if (level == IPPROTO_TCP) {
        *lwip_level = IPPROTO_TCP;
        switch (option) {
        case 1: *lwip_option = TCP_NODELAY; return 1;
        case 4: *lwip_option = TCP_KEEPIDLE; return 1;
        case 5: *lwip_option = TCP_KEEPINTVL; return 1;
        case 6: *lwip_option = TCP_KEEPCNT; return 1;
        default: return 0;
        }
    }
    return 0;
}

extern uint64_t apic_ticks(void);

/* Linux mmap/brk page accounting is process-wide and shared by sibling
 * threads. Apply the same ceiling on both host ISAs, including tentative
 * growth that has not yet been committed to the VMA counters. */
static int linux_process_memory_budget_ok(uint64_t mmap_pages,
                                         uint64_t brk_pages,
                                         uint64_t additional_pages) {
    if (mmap_pages > THREAD_LINUX_MEMORY_PAGE_LIMIT ||
        brk_pages > THREAD_LINUX_MEMORY_PAGE_LIMIT - mmap_pages)
        return 0;
    return additional_pages <= THREAD_LINUX_MEMORY_PAGE_LIMIT -
                               mmap_pages - brk_pages;
}

static uint64_t linux_fallocate(thread_t *thread, uint64_t fd, uint64_t mode,
                                uint64_t offset, uint64_t length) {
    if (!thread || !thread->linux_process || fd >= THREAD_LINUX_FD_LIMIT)
        return (uint64_t)(int64_t)-LINUX_EBADF;
    if (mode) return (uint64_t)(int64_t)-LINUX_EOPNOTSUPP;
    if ((int64_t)offset < 0 || (int64_t)length <= 0 ||
        length > (uint64_t)INT64_MAX - offset)
        return (uint64_t)(int64_t)-LINUX_EINVAL;
    thread_linux_process_t *process = thread->linux_process;
    uint64_t flags = spin_lock_irqsave(&process->lock);
    vfs_file_t *file = process->fds[fd];
    int writable = (process->fd_open_flags[fd] & 3U) != 0;
    int retained = file && writable && vfs_file_retain(file) == 0;
    spin_unlock_irqrestore(&process->lock, flags);
    if (!retained) return (uint64_t)(int64_t)-LINUX_EBADF;
    if (!(process->vfs_rights & THREAD_LINUX_VFS_WRITE) &&
        !vfs_file_is_memfd(file)) {
        flags = linux_vfs_lock_acquire();
        (void)vfs_close(file);
        linux_vfs_lock_release(flags);
        return (uint64_t)(int64_t)-LINUX_EACCES;
    }
    flags = linux_vfs_lock_acquire();
    int rc = vfs_allocate(file, offset, length);
    (void)vfs_close(file);
    linux_vfs_lock_release(flags);
    return rc == 0 ? 0 : (uint64_t)(int64_t)(rc == -2
        ? -LINUX_EOPNOTSUPP : -LINUX_ENOSPC);
}

static int linux_memfd_fcntl(vfs_file_t *file, uint64_t command, uint64_t value) {
    if (!file || !vfs_file_is_memfd(file)) return -LINUX_EINVAL;
    uint64_t flags = linux_vfs_lock_acquire();
    int result;
    if (command == LINUX_F_GET_SEALS) {
        result = vfs_memfd_get_seals(file);
    } else if (value > UINT32_MAX) {
        result = -LINUX_EINVAL;
    } else if (!vfs_file_writable(file)) {
        result = -LINUX_EPERM;
    } else {
        int rc = vfs_memfd_add_seals(file, (uint32_t)value);
        result = rc == -1 ? -LINUX_EINVAL : rc == -2 ? -LINUX_EPERM :
                 rc == -3 ? -16 /* EBUSY */ : 0;
    }
    linux_vfs_lock_release(flags);
    return result;
}

static void linux_vfs_drop_file(vfs_file_t *file) {
    if (!file) return;
    uint64_t flags = linux_vfs_lock_acquire();
    (void)vfs_close(file);
    linux_vfs_lock_release(flags);
}

static int linux_memfd_fcntl_fd(thread_t *thread, uint64_t fd,
                                uint64_t command, uint64_t value) {
    if (!thread || !thread->linux_process || fd >= THREAD_LINUX_FD_LIMIT)
        return -LINUX_EBADF;
    thread_linux_process_t *process = thread->linux_process;
    uint64_t flags = spin_lock_irqsave(&process->lock);
    vfs_file_t *file = process->fds[fd];
    if (file && vfs_file_retain(file) != 0) file = NULL;
    spin_unlock_irqrestore(&process->lock, flags);
    if (!file) return -LINUX_EINVAL;
    int result = linux_memfd_fcntl(file, command, value);
    linux_vfs_drop_file(file);
    return result;
}

/* The software exporter retains the source pages and applies the requested
 * offset. It supplies CPU coherent mappings; hardware DMA needs a device
 * attachment implementation. */
static int linux_contains(const char *haystack, const char *needle);

static int linux_device_ioctl(thread_t *thread, uint64_t fd, uint64_t request,
                              uint64_t argument) {
    if (!thread || !thread->linux_process || fd >= THREAD_LINUX_FD_LIMIT)
        return -LINUX_EBADF;
    thread_linux_process_t *process = thread->linux_process;
    uint64_t flags = spin_lock_irqsave(&process->lock);
    int valid = fd < 3 && !linux_fd_in_use(process, (uint32_t)fd)
        ? (process->stdio_open_mask & (1U << fd)) != 0
        : linux_fd_in_use(process, (uint32_t)fd);
    vfs_file_t *file = process->fds[fd];
    if (file && vfs_file_retain(file) != 0) file = NULL;
    spin_unlock_irqrestore(&process->lock, flags);
    if (!valid) return -LINUX_EBADF;
    if (!file) return -25; /* ENOTTY */
    if (thread->linux_process &&
        linux_contains(thread->linux_process->exec_path, "/data/vscode/"))
        kprintf("linux-vscode: ioctl fd=%lu request=%lx\n", fd, request);
    flags = linux_vfs_lock_acquire();
    vfs_node_info_t info;
    int is_device = vfs_fstat(file, &info) == 0 && info.inode == 3 &&
                    (info.mode & 0170000U) == 0020000U;
    int is_buffer = vfs_file_is_dmabuf(file);
    linux_vfs_lock_release(flags);
    int result = -25; /* ENOTTY */
    if (is_buffer && request == 0x40086200U) { /* DMA_BUF_IOCTL_SYNC */
        uint64_t sync_flags;
        if (copy_from_user(thread, argument, &sync_flags, sizeof(sync_flags)) != 0)
            result = -LINUX_EFAULT;
        else if ((sync_flags & ~7ULL) || !(sync_flags & 3ULL))
            result = -LINUX_EINVAL;
        else {
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
            result = 0;
        }
    } else if (is_device && request == LINUX_UDMABUF_CREATE) {
        struct { uint32_t memfd, flags; uint64_t offset, size; } create;
        if (copy_from_user(thread, argument, &create, sizeof(create)) != 0) {
            result = -LINUX_EFAULT;
        } else if ((create.flags & ~LINUX_UDMABUF_FLAGS_CLOEXEC) ||
                   create.memfd >= THREAD_LINUX_FD_LIMIT) {
            result = -LINUX_EINVAL;
        } else {
            flags = spin_lock_irqsave(&process->lock);
            vfs_file_t *source = process->fds[create.memfd];
            if (source && vfs_file_retain(source) != 0) source = NULL;
            spin_unlock_irqrestore(&process->lock, flags);
            if (!source) {
                result = -LINUX_EBADF;
            } else {
                vfs_file_t *buffer = NULL;
                flags = linux_vfs_lock_acquire();
                int rc = vfs_create_dmabuf(source, create.offset, create.size, &buffer);
                (void)vfs_close(source);
                linux_vfs_lock_release(flags);
                if (rc != 0) {
                    result = -LINUX_EINVAL;
                } else {
                    flags = spin_lock_irqsave(&process->lock);
                    uint32_t out = 3;
                    while (out < THREAD_LINUX_FD_LIMIT && linux_fd_in_use(process, out))
                        ++out;
                    if (out < THREAD_LINUX_FD_LIMIT) {
                        process->fds[out] = buffer;
                        process->fd_open_flags[out] = 2;
                        process->fd_flags[out] = (create.flags & 1U) ? 1U : 0U;
                    }
                    spin_unlock_irqrestore(&process->lock, flags);
                    if (out == THREAD_LINUX_FD_LIMIT) {
                        linux_vfs_drop_file(buffer);
                        result = -LINUX_EMFILE;
                    } else result = (int)out;
                }
            }
        }
    } else {
        int ioctl_result = vfs_file_ioctl(file, thread, request, argument);
        if (ioctl_result != -1) result = ioctl_result;
    }
    linux_vfs_drop_file(file);
    return result;
}

static char *linux_maps_hex(char *out, uint64_t value, unsigned int width) {
    static const char digits[] = "0123456789abcdef";
    char reversed[16];
    unsigned int count = 0;
    do { reversed[count++] = digits[value & 15U]; value >>= 4; }
    while (value && count < sizeof(reversed));
    while (count < width && count < sizeof(reversed)) reversed[count++] = '0';
    while (count) *out++ = reversed[--count];
    return out;
}

/* Take a consistent snapshot of the page tables for /proc/self/maps. The
 * returned file is private to this open; later mappings appear on reopen. */
static int linux_proc_maps_open(thread_t *thread, vfs_file_t **out) {
    if (!thread || !thread->linux_process || !out) return -LINUX_EINVAL;
    thread_linux_process_t *process = thread->linux_process;
    uint64_t flags = linux_mmap_lock_idle(process);
    process->mmap_busy = 1;
    spin_unlock_irqrestore(&process->mmap_lock, flags);
    uint64_t vfs_flags = linux_vfs_lock_acquire();
    vfs_file_t *file = NULL;
    int rc = vfs_create_memfd(VFS_OPEN_READ | VFS_OPEN_WRITE, &file);
    uint64_t cursor = 0, start, end;
    unsigned int prot;
    while (!rc && vmm_next_user_region(thread->pml4, cursor, &start, &end,
                                        &prot)) {
        /* Split equal-permission leaves at mmap boundaries to retain the
         * private/shared distinction from the process VMA table. */
        uint64_t part = start;
        while (part < end) {
            uint64_t limit = end;
            int shared = 0;
            for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
                const thread_linux_mmap_region_t *region = &process->mmaps[i];
                if (!region->pages) continue;
                uint64_t region_end = region->address + region->pages * PAGE_SIZE;
                if (part >= region->address && part < region_end) {
                    if (region_end < limit) limit = region_end;
                    shared = (region->flags & THREAD_LINUX_MMAP_SHARED) != 0;
                    break;
                }
                if (region->address > part && region->address < limit)
                    limit = region->address;
            }
            char line[96], *p = line;
            p = linux_maps_hex(p, part, 1); *p++ = '-';
            p = linux_maps_hex(p, limit, 1); *p++ = ' ';
            *p++ = (prot & 1U) ? 'r' : '-';
            *p++ = (prot & 2U) ? 'w' : '-';
            *p++ = (prot & 4U) ? 'x' : '-';
            *p++ = shared ? 's' : 'p';
            const char suffix[] = " 00000000 00:00 0\n";
            memcpy(p, suffix, sizeof(suffix) - 1); p += sizeof(suffix) - 1;
            size_t written = 0;
            if (vfs_write(file, line, (size_t)(p - line), &written) != 0 ||
                written != (size_t)(p - line)) { rc = -1; break; }
            part = limit;
        }
        cursor = end;
    }
    if (!rc && vfs_seek(file, 0) != 0) rc = -1;
    if (rc && file) { (void)vfs_close(file); file = NULL; }
    linux_vfs_lock_release(vfs_flags);
    flags = spin_lock_irqsave(&process->mmap_lock);
    process->mmap_busy = 0;
    spin_unlock_irqrestore(&process->mmap_lock, flags);
    if (rc) return -LINUX_ENOMEM;
    *out = file;
    return 0;
}

#define USER_LOG_WINDOW_TICKS 100ULL
#define USER_LOG_GLOBAL_LIMIT 256
#define USER_LOG_THREAD_LIMIT 256

static spinlock_t user_log_lock = SPINLOCK_INIT;
static thread_t *linux_vfs_lock_owner;
static thread_waiter_node_t *linux_vfs_wait_head;
static thread_waiter_node_t *linux_vfs_wait_tail;
static uint8_t linux_vfs_lock_poisoned;
#if defined(__x86_64__)
static spinlock_t linux_socket_close_lock = SPINLOCK_INIT;
static thread_linux_socket_t *linux_socket_close_head;
static thread_linux_socket_t *linux_socket_close_tail;
static int linux_socket_close_worker_started;
#endif
static uint64_t user_log_window_start;

/* A killed owner may have left a filesystem or socket operation half-applied.
 * Keep the shared backend fail-closed, but contain that degradation to the
 * Linux process that next tries to use it instead of panicking the kernel. */
static _Noreturn void linux_vfs_lock_poisoned_exit(void) {
    sched_unlock();
    thread_exit_group();
}

/* Linux VFS operations can wait for a user-mode block service. Serialize them
 * with scheduler handoff instead of holding an IRQ-disabling spinlock. */
static uint64_t linux_vfs_lock_acquire_common(int exit_on_poison) {
    thread_t *self = sched_current();
    if (!self) kpanic("Linux VFS lock without current thread");
    sched_lock();
    if (linux_vfs_lock_poisoned) {
        if (exit_on_poison) linux_vfs_lock_poisoned_exit();
        sched_unlock();
        return UINT64_MAX;
    }
    if (!linux_vfs_lock_owner) {
        linux_vfs_lock_owner = self;
        sched_unlock();
        return 0;
    }
    if (linux_vfs_lock_owner == self)
        kpanic("recursive Linux VFS lock");

    thread_waiter_node_t *waiter = &self->linux_vfs_waiter;
    if (waiter->queued || waiter->object)
        kpanic("thread already queued for Linux VFS lock");
    waiter->thread = self;
    waiter->object = &linux_vfs_lock_owner;
    waiter->kind = 1;
    waiter->queued = 1;
    waiter->granted = 0;
    waiter->next = NULL;
    if (linux_vfs_wait_tail) linux_vfs_wait_tail->next = waiter;
    else linux_vfs_wait_head = waiter;
    linux_vfs_wait_tail = waiter;
    self->state = THREAD_BLOCKED;
    schedule_locked();

    sched_lock();
    if (linux_vfs_lock_poisoned) {
        if (exit_on_poison) linux_vfs_lock_poisoned_exit();
        sched_unlock();
        return UINT64_MAX;
    }
    if (linux_vfs_lock_owner != self || !waiter->granted || waiter->queued)
        kpanic("invalid Linux VFS lock handoff");
    memset(waiter, 0, sizeof(*waiter));
    sched_unlock();
    return 0;
}

static int linux_contains(const char *haystack, const char *needle) {
    if (!haystack || !needle || !*needle) return 0;
    for (; *haystack; ++haystack) {
        const char *a = haystack, *b = needle;
        while (*a && *b && *a == *b) { ++a; ++b; }
        if (!*b) return 1;
    }
    return 0;
}

static int linux_debug_krita(thread_t *t) {
    return t && t->linux_process &&
        linux_contains(t->linux_process->exec_path, "/data/krita/");
}

static uint64_t linux_vfs_lock_acquire(void) {
    return linux_vfs_lock_acquire_common(1);
}

static void linux_vfs_lock_release(uint64_t ignored_flags) {
    (void)ignored_flags;
    thread_t *self = sched_current();
    if (!self) kpanic("Linux VFS unlock without current thread");
    sched_lock();
    if (linux_vfs_lock_owner != self)
        kpanic("Linux VFS unlock by non-owner");
    thread_waiter_node_t *waiter = linux_vfs_wait_head;
    if (waiter) {
        linux_vfs_wait_head = waiter->next;
        if (!linux_vfs_wait_head) linux_vfs_wait_tail = NULL;
        waiter->next = NULL;
        waiter->queued = 0;
        waiter->granted = 1;
        linux_vfs_lock_owner = waiter->thread;
        sched_wake_locked(waiter->thread);
    } else {
        linux_vfs_lock_owner = NULL;
    }
    sched_unlock();
}

int syscall_vfs_lock_acquire_kernel(void) {
    return linux_vfs_lock_acquire_common(0) == UINT64_MAX ? -1 : 0;
}

void syscall_vfs_lock_release_kernel(void) {
    linux_vfs_lock_release(0);
}

int linux_install_vfs_file(thread_t *thread, vfs_file_t *file,
                           int open_flags, int cloexec) {
    if (!thread || !thread->linux_process || !file ||
        (open_flags & ~3)) return -LINUX_EINVAL;
    thread_linux_process_t *process = thread->linux_process;
    uint64_t flags = spin_lock_irqsave(&process->lock);
    uint32_t fd = 3;
    while (fd < THREAD_LINUX_FD_LIMIT && linux_fd_in_use(process, fd)) ++fd;
    if (fd >= THREAD_LINUX_FD_LIMIT) {
        spin_unlock_irqrestore(&process->lock, flags);
        uint64_t vfs_flags = linux_vfs_lock_acquire();
        (void)vfs_close(file);
        linux_vfs_lock_release(vfs_flags);
        return -LINUX_EMFILE;
    }
    process->fds[fd] = file;
    process->fd_open_flags[fd] = (uint32_t)open_flags;
    process->fd_flags[fd] = cloexec ? 1U : 0U;
    spin_unlock_irqrestore(&process->lock, flags);
    return (int)fd;
}

int linux_uninstall_vfs_file(thread_t *thread, int fd) {
    if (!thread || !thread->linux_process || fd < 0 ||
        fd >= (int)THREAD_LINUX_FD_LIMIT) return -LINUX_EBADF;
    thread_linux_process_t *process = thread->linux_process;
    uint64_t flags = spin_lock_irqsave(&process->lock);
    vfs_file_t *file = process->fds[fd];
    if (!file) {
        spin_unlock_irqrestore(&process->lock, flags);
        return -LINUX_EBADF;
    }
    process->fds[fd] = NULL;
    process->fd_open_flags[fd] = 0;
    process->fd_flags[fd] = 0;
    spin_unlock_irqrestore(&process->lock, flags);
    uint64_t vfs_flags = linux_vfs_lock_acquire();
    (void)vfs_close(file);
    linux_vfs_lock_release(vfs_flags);
    return 0;
}

static uint64_t linux_session_credential_syscall(thread_t *thread,
    uint64_t operation, uint64_t address, uint64_t size) {
    if (!thread || !thread->linux_process ||
        !thread->linux_process->session_credential_allowed)
        return (uint64_t)(int64_t)-LINUX_EPERM;
    if (size != sizeof(os_session_credential_v1_t) || !address ||
        (operation != OS_SESSION_CREDENTIAL_LOAD &&
         operation != OS_SESSION_CREDENTIAL_CREATE &&
         operation != OS_SESSION_CREDENTIAL_REPLACE))
        return (uint64_t)(int64_t)-LINUX_EINVAL;
    os_session_credential_v1_t credential = {0};
    int result;
    if (operation != OS_SESSION_CREDENTIAL_LOAD &&
        copy_from_user(thread, address, &credential, sizeof(credential)) != 0) {
        result = -LINUX_EFAULT;
    } else {
        uint64_t flags = linux_vfs_lock_acquire();
        result = operation == OS_SESSION_CREDENTIAL_LOAD
            ? session_credential_load(&credential)
            : operation == OS_SESSION_CREDENTIAL_CREATE
                ? session_credential_create(&credential)
                : session_credential_replace(&credential);
        linux_vfs_lock_release(flags);
    }
    if (result == OS_SESSION_CREDENTIAL_OK && operation == OS_SESSION_CREDENTIAL_LOAD &&
        copy_to_user(thread, address, &credential, sizeof(credential)) != 0)
        result = -LINUX_EFAULT;
    volatile uint8_t *bytes = (volatile uint8_t *)&credential;
    for (size_t i = 0; i < sizeof(credential); ++i) bytes[i] = 0;
    return (uint64_t)(int64_t)result;
}

/* Single local user account.  Only the kernel-designated Desktop Session
 * compositor holds session_credential_allowed, which gates this family too. */
static uint64_t linux_user_account_syscall(thread_t *thread,
    uint64_t operation, uint64_t address, uint64_t size) {
    if (!thread || !thread->linux_process ||
        !thread->linux_process->session_credential_allowed)
        return (uint64_t)(int64_t)-LINUX_EPERM;
    if (size != sizeof(os_user_account_v1_t) || !address ||
        (operation != OS_USER_ACCOUNT_OP_LOAD &&
         operation != OS_USER_ACCOUNT_OP_CREATE &&
         operation != OS_USER_ACCOUNT_OP_REPLACE))
        return (uint64_t)(int64_t)-LINUX_EINVAL;
    os_user_account_v1_t account = {0};
    int result;
    if (operation != OS_USER_ACCOUNT_OP_LOAD &&
        copy_from_user(thread, address, &account, sizeof(account)) != 0) {
        result = -LINUX_EFAULT;
    } else {
        uint64_t flags = linux_vfs_lock_acquire();
        result = operation == OS_USER_ACCOUNT_OP_LOAD
            ? user_account_load(&account)
            : operation == OS_USER_ACCOUNT_OP_CREATE
                ? user_account_create(&account)
                : user_account_replace(&account);
        linux_vfs_lock_release(flags);
    }
    if (result == OS_USER_ACCOUNT_OK &&
        operation == OS_USER_ACCOUNT_OP_LOAD &&
        copy_to_user(thread, address, &account, sizeof(account)) != 0)
        result = -LINUX_EFAULT;
    volatile uint8_t *bytes = (volatile uint8_t *)&account;
    for (size_t i = 0; i < sizeof(account); ++i) bytes[i] = 0;
    return (uint64_t)(int64_t)result;
}

static uint64_t linux_system_boot_syscall(thread_t *thread,
    uint64_t operation, uint64_t address, uint64_t size) {
    if (!thread || !thread->linux_process ||
        !thread->linux_process->session_credential_allowed)
        return (uint64_t)(int64_t)-LINUX_EPERM;
    if (size != sizeof(os_system_boot_v1_t) || !address ||
        (operation != OS_SYSTEM_BOOT_OP_LOAD &&
         operation != OS_SYSTEM_BOOT_OP_STORE))
        return (uint64_t)(int64_t)-LINUX_EINVAL;
    os_system_boot_v1_t record = {0};
    int result;
    if (operation == OS_SYSTEM_BOOT_OP_STORE) {
        if (copy_from_user(thread, address, &record, sizeof(record)) != 0) {
            result = -LINUX_EFAULT;
        } else if (!os_system_boot_valid(&record)) {
            result = OS_SYSTEM_BOOT_INVALID;
        } else {
            uint64_t flags = linux_vfs_lock_acquire();
            result = system_boot_replace(&record) == 0 ? OS_SYSTEM_BOOT_OK
                : system_boot_create(&record) == 0 ? OS_SYSTEM_BOOT_OK
                : OS_SYSTEM_BOOT_ERROR;
            linux_vfs_lock_release(flags);
        }
    } else {
        uint64_t flags = linux_vfs_lock_acquire();
        int loaded = system_boot_load(&record);
        linux_vfs_lock_release(flags);
        result = loaded == 0 ? OS_SYSTEM_BOOT_OK
            : loaded == -2 ? OS_SYSTEM_BOOT_NOT_FOUND
            : vfs_is_mount_point("/data") ? OS_SYSTEM_BOOT_ERROR
            : OS_SYSTEM_BOOT_NO_VOLUME;
        if (result == OS_SYSTEM_BOOT_OK &&
            copy_to_user(thread, address, &record, sizeof(record)) != 0)
            result = -LINUX_EFAULT;
    }
    volatile uint8_t *bytes = (volatile uint8_t *)&record;
    for (size_t i = 0; i < sizeof(record); ++i) bytes[i] = 0;
    return (uint64_t)(int64_t)result;
}

static uint64_t linux_system_power_syscall(thread_t *thread,
    uint64_t action, uint64_t reserved1, uint64_t reserved2) {
    if (!thread || !thread->linux_process ||
        !thread->linux_process->session_credential_allowed)
        return (uint64_t)(int64_t)-LINUX_EPERM;
    if (reserved1 || reserved2) return (uint64_t)(int64_t)-LINUX_EINVAL;
    if (action == OS_LINUX_SYSTEM_POWER_OFF) arch_system_power_off();
    if (action == OS_LINUX_SYSTEM_POWER_RESTART) arch_system_restart();
    return (uint64_t)(int64_t)-LINUX_EINVAL;
}


static void linux_pipe_reference_release(thread_linux_socket_t *pipe) {
    if (!pipe || !linux_socket_reference_drop(pipe)) return;
#if defined(__aarch64__)
    linux_aarch64_socket_close_deferred(pipe);
#else
    linux_socket_close_deferred(pipe);
#endif
}

/* References queued in AF_UNIX ancillary data remain owned by the
 * message until recvmsg installs them in a process descriptor table. */
static void linux_local_fd_batches_release(thread_linux_fd_batch_t *batch) {
    while (batch) {
        thread_linux_fd_batch_t *next = batch->next;
        for (uint16_t i = 0; i < batch->count; ++i) {
            if (batch->files[i]) (void)vfs_close(batch->files[i]);
            if (batch->dirs[i]) (void)vfs_closedir(batch->dirs[i]);
            if (batch->pipes[i]) linux_pipe_reference_release(batch->pipes[i]);
        }
        kfree(batch);
        batch = next;
    }
}

/* Caller holds linux_local_socket_lock. Rights are attached to the first
 * stream byte at stream_offset, so consuming that byte delivers the batch. */
static thread_linux_fd_batch_t *linux_local_socket_take_rights_locked(
    thread_linux_socket_t *socket, uint64_t consumed_to) {
    thread_linux_fd_batch_t *head = NULL;
    thread_linux_fd_batch_t *tail = NULL;
    while (socket->local_rights_head &&
           socket->local_rights_head->stream_offset < consumed_to) {
        thread_linux_fd_batch_t *batch = socket->local_rights_head;
        socket->local_rights_head = batch->next;
        if (!socket->local_rights_head) socket->local_rights_tail = NULL;
        batch->next = NULL;
        if (tail) tail->next = batch;
        else head = batch;
        tail = batch;
    }
    return head;
}

/* Caller holds the scheduler lock. */
void syscall_vfs_thread_exit_locked(thread_t *thread) {
    if (!thread) return;
    thread_waiter_node_t *waiter = &thread->linux_vfs_waiter;
    if (waiter->queued && waiter->object == &linux_vfs_lock_owner) {
        thread_waiter_node_t **link = &linux_vfs_wait_head;
        while (*link && *link != waiter) link = &(*link)->next;
        if (*link == waiter) {
            *link = waiter->next;
            if (linux_vfs_wait_tail == waiter) {
                linux_vfs_wait_tail = NULL;
                for (thread_waiter_node_t *node = linux_vfs_wait_head;
                     node; node = node->next)
                    linux_vfs_wait_tail = node;
            }
        }
        memset(waiter, 0, sizeof(*waiter));
    }
    if (linux_vfs_lock_owner == thread) {
        /* An interrupted filesystem operation cannot be rolled back safely.
         * Fail closed rather than let a waiter run over a partially-mutated
         * backend. This mirrors the lwext4 VFS lock's owner-exit policy. */
        linux_vfs_lock_poisoned = 1;
        linux_vfs_lock_owner = NULL;
        while (linux_vfs_wait_head) {
            thread_waiter_node_t *next = linux_vfs_wait_head;
            thread_t *wake = next->thread;
            linux_vfs_wait_head = next->next;
            memset(next, 0, sizeof(*next));
            if (wake) sched_wake_locked(wake);
        }
        linux_vfs_wait_tail = NULL;
    }
}
static unsigned user_log_count;

#define LINUX_FUTEX_WAIT 0U
#define LINUX_FUTEX_WAKE 1U
#define LINUX_FUTEX_WAIT_BITSET 9U
#define LINUX_FUTEX_WAKE_BITSET 10U
#define LINUX_FUTEX_PRIVATE_FLAG 128U
#define LINUX_FUTEX_CLOCK_REALTIME 256U
#define LINUX_FUTEX_CMD_MASK 127U
#define LINUX_FUTEX_BITSET_MATCH_ANY 0xFFFFFFFFU
#define LINUX_FUTEX_BUCKETS 64U
enum {
    LINUX_FUTEX_EAGAIN = 11,
    LINUX_FUTEX_EFAULT = 14,
    LINUX_FUTEX_EINVAL = 22,
    LINUX_FUTEX_ENOSYS = 38,
    LINUX_FUTEX_ETIMEDOUT = 110,
};
static thread_t *linux_futex_queues[LINUX_FUTEX_BUCKETS];
static uint32_t linux_futex_bucket(uint64_t pml4, uint64_t address);
static void linux_futex_remove_locked(thread_t *thread);
static void linux_futex_wake_one_locked(uint64_t pml4, uint64_t address);
static uint64_t linux_futex_syscall(thread_t *thread, uint64_t user_address,
                                    uint64_t operation, uint64_t value,
                                    uint64_t timeout_ptr, uint64_t bitset);

static int user_log_admit_locked(thread_t *thread, uint64_t now) {
    if (!thread) return 0;
    if (now < user_log_window_start ||
        now - user_log_window_start >= USER_LOG_WINDOW_TICKS) {
        user_log_window_start = now;
        user_log_count = 0;
    }
    if (now < thread->user_log_window_start ||
        now - thread->user_log_window_start >= USER_LOG_WINDOW_TICKS) {
        thread->user_log_window_start = now;
        thread->user_log_count = 0;
    }
    if (user_log_count >= USER_LOG_GLOBAL_LIMIT ||
        thread->user_log_count >= USER_LOG_THREAD_LIMIT) return 0;
    user_log_count++;
    thread->user_log_count++;
    return 1;
}

#define LINUX_LOCAL_SOCKET_NAME_MAX 108U
#define LINUX_LOCAL_SOCKET_NAMESPACE_LIMIT 32U
#define LINUX_LOCAL_SOCKET_BACKLOG_MAX 16U
#define LINUX_LOCAL_EINVAL 22
#define LINUX_LOCAL_EACCES 13
#define LINUX_LOCAL_EAFNOSUPPORT 97
#define LINUX_LOCAL_ENOMEM 12
#define LINUX_LOCAL_EAGAIN 11
static spinlock_t linux_local_socket_lock = SPINLOCK_INIT;
static thread_linux_socket_t *linux_local_socket_namespace[
    LINUX_LOCAL_SOCKET_NAMESPACE_LIMIT];
static void linux_local_socket_close(thread_linux_socket_t *socket);

static int linux_local_socket_parse_name(const uint8_t *address,
                                        size_t length,
                                        char name[LINUX_LOCAL_SOCKET_NAME_MAX]) {
    if (!address || length < 3 || length > 2 + LINUX_LOCAL_SOCKET_NAME_MAX)
        return -LINUX_LOCAL_EINVAL;
    uint16_t family;
    memcpy(&family, address, sizeof(family));
    if (family != 1) return -LINUX_LOCAL_EAFNOSUPPORT;
    size_t path_length = length - sizeof(family);
    const uint8_t *path = address + sizeof(family);
    if (!path_length || path[0] == 0) return -LINUX_LOCAL_EINVAL;
    size_t actual = 0;
    while (actual < path_length && path[actual]) actual++;
    /* Linux accepts pathname sockaddrs both with and without the trailing
     * NUL inside addrlen. D-Bus binds "unix:path=" addresses without it. */
    if (!actual || actual >= LINUX_LOCAL_SOCKET_NAME_MAX)
        return -LINUX_LOCAL_EINVAL;
    memset(name, 0, LINUX_LOCAL_SOCKET_NAME_MAX);
    memcpy(name, path, actual);
    return 0;
}

static int32_t linux_local_process_id(const thread_t *thread) {
    uint64_t id = thread
        ? (thread->group_id ? thread->group_id : thread->id) : 0;
    return id <= INT32_MAX ? (int32_t)id : 0;
}

/* VFS socket nodes are pathname nodes: canonicalize the relative/absolute
 * sockaddr name against the caller's cwd before creating or looking up a node.
 * This helper is shared by x86-64 and AArch64 (the x86-only syscall path
 * helpers below are not available to the common local-socket code). */
static int linux_local_socket_normalize_path(char path[4096]) {
    size_t read = 0;
    size_t written = 1;
    path[0] = '/';
    while (path[read]) {
        while (path[read] == '/') ++read;
        if (!path[read]) break;
        size_t start = read;
        while (path[read] && path[read] != '/') ++read;
        size_t length = read - start;
        if (length == 1 && path[start] == '.') continue;
        if (length == 2 && path[start] == '.' && path[start + 1] == '.') {
            if (written > 1) {
                while (written > 1 && path[written - 1] != '/') --written;
                if (written > 1) --written;
            }
            continue;
        }
        size_t separator = written > 1 ? 1 : 0;
        if (written + separator >= 4096 ||
            length > 4095 - written - separator)
            return -LINUX_EINVAL;
        if (separator) path[written++] = '/';
        memmove(path + written, path + start, length);
        written += length;
    }
    path[written] = '\0';
    return 0;
}

static int linux_local_socket_node_path(thread_t *thread, const char *name,
                                        char output[4096]) {
    if (!thread || !thread->linux_process || !name || !output)
        return -LINUX_EINVAL;
    size_t name_length = strlen(name);
    if (!name_length || name_length >= 4096U) return -LINUX_EINVAL;
    if (name[0] == '/') {
        memcpy(output, name, name_length + 1);
    } else {
        uint64_t flags = linux_vfs_lock_acquire();
        const char *cwd = thread->linux_process->cwd;
        size_t cwd_length = cwd ? strlen(cwd) : 0;
        if (!cwd_length || cwd_length + 1U + name_length >= 4096U) {
            linux_vfs_lock_release(flags);
            return -LINUX_EINVAL;
        }
        memcpy(output, cwd, cwd_length);
        output[cwd_length] = '/';
        memcpy(output + cwd_length + 1, name, name_length + 1);
        linux_vfs_lock_release(flags);
    }
    if (linux_local_socket_normalize_path(output) != 0)
        return -LINUX_EINVAL;
    if (strcmp(output, "/") == 0) return -LINUX_EINVAL;
    return 0;
}

enum {
    LINUX_LOCAL_READY_READ = 1U << 0,
    LINUX_LOCAL_READY_WRITE = 1U << 1,
    LINUX_LOCAL_READY_HANGUP = 1U << 2,
    LINUX_LOCAL_READY_ERROR = 1U << 3,
};

/* Caller holds linux_local_socket_lock. Keep generations for every local
 * readiness transition that EPOLLET can report, including peer shutdown. */
static uint8_t linux_local_socket_ready_state_locked(
    const thread_linux_socket_t *socket) {
    if (!socket || socket->backend != LINUX_LOCAL_SOCKET_BACKEND) return 0;
    const thread_linux_socket_t *peer = socket->local_peer;
    int peer_closed = !peer || peer->local_closed;
    uint8_t state = 0;
    if (socket->local_pipe_end == 1) {
        if (socket->local_used || peer_closed)
            state |= LINUX_LOCAL_READY_READ;
        if (peer_closed) state |= LINUX_LOCAL_READY_HANGUP;
        return state;
    }
    if (socket->local_pipe_end == 2) {
        if (peer && !peer->local_closed &&
            peer->local_used < LINUX_LOCAL_SOCKET_BUFFER_SIZE)
            state |= LINUX_LOCAL_READY_WRITE;
        if (peer_closed) state |= LINUX_LOCAL_READY_ERROR;
        return state;
    }
    int peer_write_shutdown = !peer || peer->local_closed ||
                              peer->local_shutdown_write;
    if (socket->local_used ||
        (socket->local_listening && socket->local_accept_head) ||
        (!socket->local_listening &&
         (peer_write_shutdown || socket->local_shutdown_read)))
        state |= LINUX_LOCAL_READY_READ;
    if (peer && !peer->local_closed && !peer->local_shutdown_read &&
        !socket->local_shutdown_write &&
        peer->local_used < LINUX_LOCAL_SOCKET_BUFFER_SIZE)
        state |= LINUX_LOCAL_READY_WRITE;
    if (!socket->local_listening && peer_write_shutdown)
        state |= LINUX_LOCAL_READY_HANGUP;
    return state;
}

static void linux_local_socket_refresh_generations_locked(
    thread_linux_socket_t *socket, uint8_t previous_state) {
    uint8_t state = linux_local_socket_ready_state_locked(socket);
    if (!(previous_state & LINUX_LOCAL_READY_READ) &&
        (state & LINUX_LOCAL_READY_READ))
        linux_readiness_advance_generation(&socket->local_readable_generation);
    if (!(previous_state & LINUX_LOCAL_READY_WRITE) &&
        (state & LINUX_LOCAL_READY_WRITE))
        linux_readiness_advance_generation(&socket->local_writable_generation);
    if (!(previous_state & LINUX_LOCAL_READY_HANGUP) &&
        (state & LINUX_LOCAL_READY_HANGUP))
        linux_readiness_advance_generation(&socket->local_hangup_generation);
    if (!(previous_state & LINUX_LOCAL_READY_ERROR) &&
        (state & LINUX_LOCAL_READY_ERROR))
        linux_readiness_advance_generation(&socket->local_error_generation);
}

static thread_linux_socket_t *linux_local_socket_create(thread_t *creator,
                                                          int nonblocking) {
    thread_linux_socket_t *socket = kmalloc(sizeof(*socket));
    if (!socket) return NULL;
    memset(socket, 0, sizeof(*socket));
    socket->local_buffer = kmalloc(LINUX_LOCAL_SOCKET_BUFFER_SIZE);
    if (!socket->local_buffer ||
        sys_sem_new(&socket->local_rx_sem, 0) != 0 ||
        sys_sem_new(&socket->local_space_sem, 0) != 0) {
        if (socket->local_rx_sem) sys_sem_free(&socket->local_rx_sem);
        if (socket->local_space_sem) sys_sem_free(&socket->local_space_sem);
        if (socket->local_buffer) kfree(socket->local_buffer);
        kfree(socket);
        return NULL;
    }
    socket->lwip_fd = -1;
    socket->refs = 1;
    socket->backend = LINUX_LOCAL_SOCKET_BACKEND;
    socket->local_nonblocking = nonblocking != 0;
    socket->local_creator_pid = linux_local_process_id(creator);
    return socket;
}

static int linux_local_socket_bind_name(thread_linux_socket_t *socket,
                                        thread_t *thread,
                                        const uint8_t *address,
                                        size_t length) {
    if (!socket || socket->backend != LINUX_LOCAL_SOCKET_BACKEND)
        return -LINUX_LOCAL_EINVAL;
    char name[LINUX_LOCAL_SOCKET_NAME_MAX];
    int rc = linux_local_socket_parse_name(address, length, name);
    if (rc) return rc;
    if (!strcmp(name, "/os-wayland-0") &&
        (!thread || !thread->linux_process ||
         !(thread->linux_process->wayland_socket_rights &
           THREAD_LINUX_WAYLAND_BIND)))
        return -LINUX_LOCAL_EACCES;
    char *node_path = kmalloc(4096);
    if (!node_path) return -LINUX_LOCAL_ENOMEM;
    rc = linux_local_socket_node_path(thread, name, node_path);
    if (rc) {
        kfree(node_path);
        return rc;
    }
    /* A pathname bind creates the directory node before the listener becomes
     * visible to connect(). Keep the node id tied to this socket object so
     * close/unlink can invalidate the right entry. */
    uint64_t node_id = 0;
    if (vfs_socket_node_add(node_path, 0777U, &node_id) != 0) {
        kfree(node_path);
        return -LINUX_EADDRINUSE;
    }
    uint64_t flags = spin_lock_irqsave(&linux_local_socket_lock);
    if (socket->local_bound || socket->local_closed) rc = -LINUX_LOCAL_EINVAL;
    if (!rc) {
        /* If a previous listener unlinked this pathname but is still open,
         * its in-memory namespace entry is stale. Drop the entry so a new bind
         * can reuse the pathname; the old listener keeps any accepted peers. */
        for (uint32_t i = 0; i < LINUX_LOCAL_SOCKET_NAMESPACE_LIMIT; ++i) {
            thread_linux_socket_t *entry = linux_local_socket_namespace[i];
            if (!entry || !entry->local_node_path) continue;
            if (!strcmp(entry->local_node_path, node_path) &&
                !vfs_socket_node_exists_id(entry->local_node_id))
                linux_local_socket_namespace[i] = NULL;
        }
        uint32_t slot;
        for (slot = 0; slot < LINUX_LOCAL_SOCKET_NAMESPACE_LIMIT; ++slot)
            if (!linux_local_socket_namespace[slot]) break;
        if (slot == LINUX_LOCAL_SOCKET_NAMESPACE_LIMIT) rc = -LINUX_ENOSPC;
        else {
            memcpy(socket->local_name, name, sizeof(name));
            socket->local_node_id = node_id;
            socket->local_node_path = node_path;
            socket->local_bound = 1;
            linux_local_socket_namespace[slot] = socket;
            node_path = NULL;
        }
    }
    spin_unlock_irqrestore(&linux_local_socket_lock, flags);
    if (rc != 0) {
        vfs_socket_node_remove_id(node_id);
        kfree(node_path);
    }
    if (rc == 0 && thread && thread->linux_process &&
        thread->linux_process->wayland_socket_trace) {
        kprintf("wayland socket: bound local socket %s\n", name);
    }
    return rc;
}

static int linux_local_socket_listen(thread_linux_socket_t *socket,
                                     int backlog) {
    if (!socket || socket->backend != LINUX_LOCAL_SOCKET_BACKEND ||
        backlog < 0) return -LINUX_LOCAL_EINVAL;
    struct lwip_sys_sem *accept_sem = NULL;
    if (sys_sem_new(&accept_sem, 0) != 0) return -LINUX_LOCAL_ENOMEM;
    uint64_t flags = spin_lock_irqsave(&linux_local_socket_lock);
    uint8_t readiness_before = linux_local_socket_ready_state_locked(socket);
    int rc = 0;
    if (!socket->local_bound || socket->local_closed) rc = -LINUX_LOCAL_EINVAL;
    else if (socket->local_listening) rc = -LINUX_LOCAL_EINVAL;
    else {
        socket->local_accept_sem = accept_sem;
        accept_sem = NULL;
        socket->local_listening = 1;
        socket->local_accept_count = (uint16_t)(backlog < 1 ? 1 :
            backlog > (int)LINUX_LOCAL_SOCKET_BACKLOG_MAX
                ? LINUX_LOCAL_SOCKET_BACKLOG_MAX : backlog);
    }
    linux_local_socket_refresh_generations_locked(socket, readiness_before);
    spin_unlock_irqrestore(&linux_local_socket_lock, flags);
    if (accept_sem) sys_sem_free(&accept_sem);
    return rc;
}

static int linux_local_socket_connect(thread_t *thread,
                                      thread_linux_socket_t *client,
                                      const uint8_t *address, size_t length) {
    if (!client || client->backend != LINUX_LOCAL_SOCKET_BACKEND)
        return -LINUX_LOCAL_EINVAL;
    char name[LINUX_LOCAL_SOCKET_NAME_MAX];
    int rc = linux_local_socket_parse_name(address, length, name);
    if (rc) return rc;
    if (!strcmp(name, "/os-wayland-0") &&
        (!thread || !thread->linux_process ||
         !(thread->linux_process->wayland_socket_rights &
           THREAD_LINUX_WAYLAND_CONNECT)))
        return -LINUX_LOCAL_EACCES;
    char *node_path = kmalloc(4096);
    if (!node_path) return -LINUX_LOCAL_ENOMEM;
    rc = linux_local_socket_node_path(thread, name, node_path);
    if (rc) {
        kfree(node_path);
        return rc;
    }
    /* A pathname socket is connectable only while its VFS node exists.
     * unlink() removes the node while an open listener may remain in the
     * in-memory namespace, so check the node before matching the listener. */
    if (!vfs_socket_node_exists(node_path)) {
        kfree(node_path);
        return -LINUX_ECONNREFUSED;
    }
    thread_linux_socket_t *server = linux_local_socket_create(NULL, 0);
    if (!server) {
        kfree(node_path);
        return -LINUX_LOCAL_ENOMEM;
    }
    uint64_t flags = spin_lock_irqsave(&linux_local_socket_lock);
    thread_linux_socket_t *listener = NULL;
    for (uint32_t i = 0; i < LINUX_LOCAL_SOCKET_NAMESPACE_LIMIT; ++i) {
        thread_linux_socket_t *entry = linux_local_socket_namespace[i];
        if (!entry || !entry->local_listening) continue;
        int path_match = entry->local_node_path &&
            strcmp(entry->local_node_path, node_path) == 0;
        int legacy_match = !entry->local_node_path &&
            !memcmp(entry->local_name, name, sizeof(name));
        if (path_match || legacy_match) {
            listener = entry;
            break;
        }
    }
    if (!listener || listener->local_closed) rc = -LINUX_ECONNREFUSED;
    else if (client->local_peer || client->local_closed) rc = -LINUX_EISCONN;
    else if (listener->local_accept_count == 0) rc = -LINUX_LOCAL_EAGAIN;
    else {
        uint8_t listener_state =
            linux_local_socket_ready_state_locked(listener);
        uint8_t client_state = linux_local_socket_ready_state_locked(client);
        uint8_t server_state = linux_local_socket_ready_state_locked(server);
        server->local_creator_pid = listener->local_creator_pid;
        server->local_peer_pid = linux_local_process_id(thread);
        client->local_peer_pid = listener->local_creator_pid;
        server->local_peer = client;
        client->local_peer = server;
        server->local_accept_next = NULL;
        if (listener->local_accept_tail)
            listener->local_accept_tail->local_accept_next = server;
        else listener->local_accept_head = server;
        listener->local_accept_tail = server;
        listener->local_accept_count--;
        linux_local_socket_refresh_generations_locked(
            listener, listener_state);
        linux_local_socket_refresh_generations_locked(client, client_state);
        linux_local_socket_refresh_generations_locked(server, server_state);
        sys_sem_signal(&listener->local_accept_sem);
        server = NULL;
    }
    spin_unlock_irqrestore(&linux_local_socket_lock, flags);
    kfree(node_path);
    if (rc == 0 && thread && thread->linux_process &&
        thread->linux_process->wayland_socket_trace)
        kprintf("wayland socket: connected to %s (thread %s)\n",
                name, thread->name ? thread->name : "unknown");
    if (server) linux_local_socket_close(server);
    return rc;
}

static thread_linux_socket_t *linux_local_socket_accept(
    thread_linux_socket_t *listener) {
    if (!listener || listener->backend != LINUX_LOCAL_SOCKET_BACKEND)
        return NULL;
    for (;;) {
        uint64_t flags = spin_lock_irqsave(&linux_local_socket_lock);
        thread_linux_socket_t *accepted = listener->local_accept_head;
        if (accepted) {
            uint8_t readiness_before =
                linux_local_socket_ready_state_locked(listener);
            listener->local_accept_head = accepted->local_accept_next;
            if (!listener->local_accept_head)
                listener->local_accept_tail = NULL;
            accepted->local_accept_next = NULL;
            listener->local_accept_count++;
            linux_local_socket_refresh_generations_locked(
                listener, readiness_before);
            spin_unlock_irqrestore(&linux_local_socket_lock, flags);
            return accepted;
        }
        int closed = listener->local_closed || !listener->local_listening;
        int nonblocking = listener->local_nonblocking;
        spin_unlock_irqrestore(&linux_local_socket_lock, flags);
        if (closed || nonblocking) return NULL;
        (void)sys_arch_sem_wait(&listener->local_accept_sem, 0);
    }
}

static int linux_local_socket_getname(thread_linux_socket_t *socket,
                                      int peer_name, uint8_t address[110],
                                      uint32_t *length) {
    if (!socket || socket->backend != LINUX_LOCAL_SOCKET_BACKEND ||
        !address || !length) return -9;
    memset(address, 0, 110);
    uint16_t family = 1;
    memcpy(address, &family, sizeof(family));
    uint64_t flags = spin_lock_irqsave(&linux_local_socket_lock);
    thread_linux_socket_t *named = peer_name ? socket->local_peer : socket;
    if (peer_name && (!socket->local_peer || socket->local_closed)) {
        spin_unlock_irqrestore(&linux_local_socket_lock, flags);
        return -107; /* ENOTCONN */
    }
    uint32_t result = sizeof(family);
    if (named && named->local_bound) {
        size_t path_length = strlen(named->local_name);
        if (path_length + sizeof(family) + 1 > 110) {
            spin_unlock_irqrestore(&linux_local_socket_lock, flags);
            return -LINUX_LOCAL_EINVAL;
        }
        memcpy(address + sizeof(family), named->local_name, path_length);
        result += (uint32_t)path_length + 1;
    }
    *length = result;
    spin_unlock_irqrestore(&linux_local_socket_lock, flags);
    return 0;
}

#if defined(__x86_64__)
/* Local stream sockets use bounded per-endpoint receive rings. The scheduler
 * lock is never held while copying or sleeping; the local lock protects only
 * ring indices, peer links and the close state. */
static void linux_local_socket_close(thread_linux_socket_t *socket) {
    if (!socket) return;
    uint64_t flags = spin_lock_irqsave(&linux_local_socket_lock);
    thread_linux_socket_t *peer = socket->local_peer;
    uint8_t socket_state = linux_local_socket_ready_state_locked(socket);
    uint8_t peer_state = peer
        ? linux_local_socket_ready_state_locked(peer) : 0;
    thread_linux_socket_t *pending = socket->local_accept_head;
    thread_linux_fd_batch_t *rights = socket->local_rights_head;
    socket->local_rights_head = socket->local_rights_tail = NULL;
    socket->local_accept_head = socket->local_accept_tail = NULL;
    socket->local_accept_count = 0;
    for (uint32_t i = 0; i < LINUX_LOCAL_SOCKET_NAMESPACE_LIMIT; ++i)
        if (linux_local_socket_namespace[i] == socket)
            linux_local_socket_namespace[i] = NULL;
    socket->local_bound = 0;
    socket->local_listening = 0;
    socket->local_closed = 1;
    socket->local_peer = NULL;
    uint64_t node_id = socket->local_node_id;
    char *node_path = socket->local_node_path;
    socket->local_node_id = 0;
    socket->local_node_path = NULL;
    if (socket->local_accept_sem) sys_sem_signal(&socket->local_accept_sem);
    if (peer && peer->local_peer == socket) {
        peer->local_peer = NULL;
        sys_sem_signal(&peer->local_rx_sem);
        sys_sem_signal(&peer->local_space_sem);
    }
    linux_local_socket_refresh_generations_locked(socket, socket_state);
    if (peer) linux_local_socket_refresh_generations_locked(peer, peer_state);
    spin_unlock_irqrestore(&linux_local_socket_lock, flags);
    if (node_id) (void)vfs_socket_node_remove_id(node_id);
    if (node_path) kfree(node_path);
    linux_local_fd_batches_release(rights);
    while (pending) {
        thread_linux_socket_t *next = pending->local_accept_next;
        pending->local_accept_next = NULL;
        linux_local_socket_close(pending);
        pending = next;
    }
    if (socket->local_rx_sem) sys_sem_free(&socket->local_rx_sem);
    if (socket->local_space_sem) sys_sem_free(&socket->local_space_sem);
    if (socket->local_accept_sem) sys_sem_free(&socket->local_accept_sem);
    if (socket->local_buffer) kfree(socket->local_buffer);
    kfree(socket);
}

static int64_t linux_local_socket_read_flags(thread_linux_socket_t *socket,
                                            void *buffer, size_t length,
                                            int dontwait,
                                            thread_linux_fd_batch_t **received) {
    if (!socket || socket->backend != LINUX_LOCAL_SOCKET_BACKEND)
        return -LINUX_EBADF;
    if (!length) return 0;
    for (;;) {
        uint64_t flags = spin_lock_irqsave(&linux_local_socket_lock);
        if (socket->local_used) {
            uint8_t socket_state =
                linux_local_socket_ready_state_locked(socket);
            thread_linux_socket_t *peer = socket->local_peer;
            uint8_t peer_state = peer
                ? linux_local_socket_ready_state_locked(peer) : 0;
            size_t amount = length < socket->local_used
                ? length : socket->local_used;
            size_t first = LINUX_LOCAL_SOCKET_BUFFER_SIZE -
                           socket->local_head;
            if (first > amount) first = amount;
            memcpy(buffer, socket->local_buffer + socket->local_head, first);
            if (amount > first)
                memcpy((uint8_t *)buffer + first, socket->local_buffer,
                       amount - first);
            socket->local_head = (socket->local_head + (uint32_t)amount) %
                                 LINUX_LOCAL_SOCKET_BUFFER_SIZE;
            socket->local_used -= (uint32_t)amount;
            socket->local_read_bytes += amount;
            thread_linux_fd_batch_t *rights =
                linux_local_socket_take_rights_locked(
                    socket, socket->local_read_bytes);
            linux_local_socket_refresh_generations_locked(socket, socket_state);
            if (peer)
                linux_local_socket_refresh_generations_locked(peer, peer_state);
            sys_sem_signal(&socket->local_space_sem);
            spin_unlock_irqrestore(&linux_local_socket_lock, flags);
            if (received) *received = rights;
            else linux_local_fd_batches_release(rights);
            return (int64_t)amount;
        }
        int eof = !socket->local_peer || socket->local_peer->local_closed ||
                  socket->local_peer->local_shutdown_write ||
                  socket->local_shutdown_read;
        int nonblocking = socket->local_nonblocking;
        spin_unlock_irqrestore(&linux_local_socket_lock, flags);
        if (eof) return 0;
        if (nonblocking || dontwait) return -LINUX_EAGAIN;
        (void)sys_arch_sem_wait(&socket->local_rx_sem, 0);
    }
}

static int64_t linux_local_socket_read(thread_linux_socket_t *socket,
                                       void *buffer, size_t length) {
    return linux_local_socket_read_flags(socket, buffer, length, 0, NULL);
}

static int64_t linux_local_socket_write_flags(thread_linux_socket_t *socket,
                                              const void *buffer,
                                              size_t length, int dontwait) {
    if (!socket || socket->backend != LINUX_LOCAL_SOCKET_BACKEND)
        return -LINUX_EBADF;
    if (!length) return 0;
    size_t sent = 0;
    while (sent < length) {
        uint64_t flags = spin_lock_irqsave(&linux_local_socket_lock);
        thread_linux_socket_t *peer = socket->local_peer;
        if (peer)
            peer->local_sender_pid =
                linux_local_process_id(sched_current());
        if (!peer || peer->local_closed || peer->local_shutdown_read ||
            socket->local_shutdown_write) {
            spin_unlock_irqrestore(&linux_local_socket_lock, flags);
            return sent ? (int64_t)sent : -32; /* EPIPE */
        }
        uint32_t available = LINUX_LOCAL_SOCKET_BUFFER_SIZE - peer->local_used;
        if (available) {
            uint8_t socket_state =
                linux_local_socket_ready_state_locked(socket);
            uint8_t peer_state = linux_local_socket_ready_state_locked(peer);
            size_t amount = length - sent;
            if (amount > available) amount = available;
            uint32_t tail = (peer->local_head + peer->local_used) %
                            LINUX_LOCAL_SOCKET_BUFFER_SIZE;
            size_t first = LINUX_LOCAL_SOCKET_BUFFER_SIZE - tail;
            if (first > amount) first = amount;
            memcpy(peer->local_buffer + tail,
                   (const uint8_t *)buffer + sent, first);
            if (amount > first)
                memcpy(peer->local_buffer,
                       (const uint8_t *)buffer + sent + first,
                       amount - first);
            peer->local_used += (uint32_t)amount;
            peer->local_write_bytes += amount;
            sent += amount;
            linux_local_socket_refresh_generations_locked(socket, socket_state);
            linux_local_socket_refresh_generations_locked(peer, peer_state);
            sys_sem_signal(&peer->local_rx_sem);
            spin_unlock_irqrestore(&linux_local_socket_lock, flags);
            continue;
        }
        int nonblocking = socket->local_nonblocking;
        spin_unlock_irqrestore(&linux_local_socket_lock, flags);
        if (nonblocking || dontwait)
            return sent ? (int64_t)sent : -LINUX_EAGAIN;
        (void)sys_arch_sem_wait(&socket->local_space_sem, 0);
    }
    return (int64_t)sent;
}

static int64_t linux_local_socket_write(thread_linux_socket_t *socket,
                                        const void *buffer, size_t length) {
    return linux_local_socket_write_flags(socket, buffer, length, 0);
}

static short linux_local_socket_poll_ready(thread_linux_socket_t *socket,
                                           short requested) {
    uint64_t flags = spin_lock_irqsave(&linux_local_socket_lock);
    thread_linux_socket_t *peer = socket->local_peer;
    short ready = 0;
    if (socket->local_pipe_end == 1) {
        if ((requested & (POLLIN | POLLPRI)) &&
            (socket->local_used || !peer || peer->local_closed))
            ready |= requested & (POLLIN | POLLPRI);
        if (!peer || peer->local_closed) ready |= POLLHUP;
        spin_unlock_irqrestore(&linux_local_socket_lock, flags);
        return ready;
    }
    if (socket->local_pipe_end == 2) {
        if ((requested & POLLOUT) && peer && !peer->local_closed &&
            peer->local_used < LINUX_LOCAL_SOCKET_BUFFER_SIZE)
            ready |= POLLOUT;
        if (!peer || peer->local_closed) ready |= POLLERR;
        spin_unlock_irqrestore(&linux_local_socket_lock, flags);
        return ready;
    }
    if ((requested & (POLLIN | POLLPRI)) &&
        (socket->local_used ||
         (socket->local_listening && socket->local_accept_head) ||
         (!socket->local_listening &&
          (!peer || peer->local_closed || peer->local_shutdown_write ||
           socket->local_shutdown_read))))
        ready |= requested & (POLLIN | POLLPRI);
    if ((requested & POLLOUT) && peer && !peer->local_closed &&
        !peer->local_shutdown_read && !socket->local_shutdown_write &&
        peer->local_used < LINUX_LOCAL_SOCKET_BUFFER_SIZE)
        ready |= POLLOUT;
    if (!socket->local_listening &&
        (!peer || peer->local_closed || peer->local_shutdown_write))
        ready |= POLLHUP;
    spin_unlock_irqrestore(&linux_local_socket_lock, flags);
    return ready;
}

static void linux_socket_close_worker(void *opaque) {
    (void)opaque;
    for (;;) {
        thread_linux_socket_t *socket = NULL;
        uint64_t flags = spin_lock_irqsave(&linux_socket_close_lock);
        if (linux_socket_close_head) {
            socket = linux_socket_close_head;
            linux_socket_close_head = socket->close_next;
            if (!linux_socket_close_head) linux_socket_close_tail = NULL;
            socket->close_next = NULL;
        }
        spin_unlock_irqrestore(&linux_socket_close_lock, flags);
        if (socket) {
            if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND)
                linux_local_socket_close(socket);
            else {
                (void)lwip_close(socket->lwip_fd);
                kfree(socket);
            }
        }
        else
            sched_sleep_ticks(1);
    }
}

int syscall_lwip_socket_service_start(void) {
    if (linux_socket_close_worker_started) return 0;
    thread_t *worker = thread_create("lwip-sock-close",
                                    linux_socket_close_worker, NULL);
    if (!worker || thread_start(worker) != 0) return -1;
    linux_socket_close_worker_started = 1;
    return 0;
}

static void linux_socket_close_deferred(thread_linux_socket_t *socket) {
    if (!socket) return;
    uint64_t flags = spin_lock_irqsave(&linux_socket_close_lock);
    socket->close_next = NULL;
    if (linux_socket_close_tail)
        linux_socket_close_tail->close_next = socket;
    else
        linux_socket_close_head = socket;
    linux_socket_close_tail = socket;
    spin_unlock_irqrestore(&linux_socket_close_lock, flags);
}

/* Return the socket for closing when its final reference is dropped. */
static thread_linux_socket_t *linux_socket_drop_locked(
    thread_linux_socket_t *socket) {
    return socket && linux_socket_reference_drop(socket) ? socket : NULL;
}

/* Caller holds the process descriptor lock. */
static thread_linux_socket_t *linux_socket_acquire_locked(thread_t *thread,
                                                          uint64_t fd) {
    if (!thread || !thread->linux_process ||
        fd >= THREAD_LINUX_FD_LIMIT) return NULL;
    thread_linux_socket_t *socket = thread->linux_process->sockets[fd];
    if (socket) {
        if (linux_socket_reference_add(socket) != 0)
            kpanic("Linux socket reference overflow");
    }
    return socket;
}

static thread_linux_socket_t *linux_socket_acquire(thread_t *thread,
                                                   uint64_t fd) {
    if (!thread || !thread->linux_process) return NULL;
    uint64_t flags = spin_lock_irqsave(&thread->linux_process->lock);
    thread_linux_socket_t *socket =
        linux_socket_acquire_locked(thread, fd);
    spin_unlock_irqrestore(&thread->linux_process->lock, flags);
    linux_local_socket_track(thread, socket);
    return socket;
}

static void linux_socket_release(thread_linux_socket_t *socket,
                                 int defer_close) {
    if (!socket) return;
    if (!linux_local_socket_track_release(sched_current(), socket)) return;
    thread_linux_socket_t *retired = linux_socket_drop_locked(socket);
    if (retired) {
        if (defer_close) linux_socket_close_deferred(retired);
        else if (retired->backend == LINUX_LOCAL_SOCKET_BACKEND)
            linux_local_socket_close(retired);
        else {
            (void)lwip_close(retired->lwip_fd);
            kfree(retired);
        }
    }
}

static int linux_socket_errno(void) {
    int error = *lwip_errno_location();
    return error > 0 ? error : LINUX_EIO;
}

/* Linux IPv4 sockaddr_in has a 16-bit family at offset 0. lwIP's internal
 * sockaddr_in prepends an 8-bit sin_len, so never pass a Linux user structure
 * directly to lwIP's socket API. */
typedef struct linux_sockaddr_in {
    uint16_t family;
    uint16_t port;
    uint32_t address;
    uint8_t zero[8];
} linux_sockaddr_in_t;

static int linux_sockaddr_to_lwip(const uint8_t *input, socklen_t length,
                                  struct sockaddr_in *output) {
    if (!input || !output || length < sizeof(linux_sockaddr_in_t))
        return -LINUX_EINVAL;
    uint16_t family;
    memcpy(&family, input, sizeof(family));
    if (family != AF_INET) return -LINUX_EAFNOSUPPORT;
    memset(output, 0, sizeof(*output));
    output->sin_len = sizeof(*output);
    output->sin_family = AF_INET;
    memcpy(&output->sin_port, input + 2, sizeof(output->sin_port));
    memcpy(&output->sin_addr, input + 4, sizeof(output->sin_addr));
    return 0;
}

static int lwip_sockaddr_to_linux(const struct sockaddr_storage *input,
                                 socklen_t input_length,
                                 linux_sockaddr_in_t *output) {
    if (!input || !output || input_length < sizeof(struct sockaddr_in))
        return -LINUX_EIO;
    const struct sockaddr_in *ipv4 =
        (const struct sockaddr_in *)(const void *)input;
    if (ipv4->sin_family != AF_INET) return -LINUX_EAFNOSUPPORT;
    memset(output, 0, sizeof(*output));
    output->family = AF_INET;
    memcpy(&output->port, &ipv4->sin_port, sizeof(output->port));
    memcpy(&output->address, &ipv4->sin_addr, sizeof(output->address));
    return 0;
}

static int linux_socket_install(thread_t *thread, int lwip_fd,
                                uint8_t descriptor_flags) {
    if (lwip_fd < 0) return -LINUX_EIO;
    thread_linux_socket_t *socket = kmalloc(sizeof(*socket));
    if (!socket) {
        (void)lwip_close(lwip_fd);
        return -LINUX_ENOMEM;
    }
    memset(socket, 0, sizeof(*socket));
    socket->lwip_fd = lwip_fd;
    socket->refs = 1;
    socket->close_next = NULL;
    uint64_t flags = spin_lock_irqsave(&thread->linux_process->lock);
    uint32_t fd;
    for (fd = 3; fd < THREAD_LINUX_FD_LIMIT; ++fd) {
        if (!linux_fd_in_use(thread->linux_process, fd)) break;
    }
    if (fd < THREAD_LINUX_FD_LIMIT) {
        thread->linux_process->sockets[fd] = socket;
        thread->linux_process->fd_open_flags[fd] = 0;
        thread->linux_process->fd_flags[fd] = descriptor_flags;
    }
    spin_unlock_irqrestore(&thread->linux_process->lock, flags);
    if (fd == THREAD_LINUX_FD_LIMIT) {
        (void)lwip_close(lwip_fd);
        kfree(socket);
        return -LINUX_EMFILE;
    }
    return (int)fd;
}

static int linux_local_socket_install(thread_t *thread,
                                      thread_linux_socket_t *socket,
                                      uint8_t descriptor_flags) {
    if (!thread || !thread->linux_process || !socket) return -LINUX_EBADF;
    uint64_t flags = spin_lock_irqsave(&thread->linux_process->lock);
    uint32_t fd;
    for (fd = 3; fd < THREAD_LINUX_FD_LIMIT; ++fd)
        if (!linux_fd_in_use(thread->linux_process, fd)) break;
    if (fd < THREAD_LINUX_FD_LIMIT) {
        thread->linux_process->sockets[fd] = socket;
        thread->linux_process->fd_open_flags[fd] = 0;
        thread->linux_process->fd_flags[fd] = descriptor_flags;
    }
    spin_unlock_irqrestore(&thread->linux_process->lock, flags);
    return fd < THREAD_LINUX_FD_LIMIT ? (int)fd : -LINUX_EMFILE;
}

static int linux_local_socketpair_install(thread_t *thread,
                                          uint32_t type,
                                          uint64_t user_fds,
                                          int pipe_mode) {
    if (!thread || !thread->linux_process) return -LINUX_EBADF;
    thread_linux_socket_t *ends[2] = {0};
    for (uint32_t i = 0; i < 2; ++i) {
        ends[i] = kmalloc(sizeof(*ends[i]));
        if (!ends[i]) {
            if (i && ends[0]) {
                kfree(ends[0]->local_buffer);
                kfree(ends[0]);
            }
            return -LINUX_ENOMEM;
        }
        memset(ends[i], 0, sizeof(*ends[i]));
        ends[i]->local_buffer = kmalloc(LINUX_LOCAL_SOCKET_BUFFER_SIZE);
        if (!ends[i]->local_buffer) {
            kfree(ends[i]);
            if (i && ends[0]) {
                kfree(ends[0]->local_buffer);
                kfree(ends[0]);
            }
            return -LINUX_ENOMEM;
        }
        if (sys_sem_new(&ends[i]->local_rx_sem, 0) != 0 ||
            sys_sem_new(&ends[i]->local_space_sem, 0) != 0) {
            linux_local_socket_close(ends[i]);
            if (i) linux_local_socket_close(ends[0]);
            return -LINUX_ENOMEM;
        }
        ends[i]->lwip_fd = -1;
        ends[i]->refs = 1;
        ends[i]->backend = LINUX_LOCAL_SOCKET_BACKEND;
        ends[i]->local_pipe_end = pipe_mode ? (uint8_t)(i + 1U) : 0;
        ends[i]->local_nonblocking =
            (type & LINUX_X86_64_SOCK_NONBLOCK) != 0;
    }
    uint64_t local_flags = spin_lock_irqsave(&linux_local_socket_lock);
    int32_t peer_pid = linux_local_process_id(thread);
    ends[0]->local_creator_pid = peer_pid;
    ends[1]->local_creator_pid = peer_pid;
    ends[0]->local_peer_pid = peer_pid;
    ends[1]->local_peer_pid = peer_pid;
    ends[0]->local_peer = ends[1];
    ends[1]->local_peer = ends[0];
    spin_unlock_irqrestore(&linux_local_socket_lock, local_flags);

    uint32_t descriptors[2] = {0};
    uint64_t fd_flags = spin_lock_irqsave(&thread->linux_process->lock);
    for (uint32_t fd = 3; fd < THREAD_LINUX_FD_LIMIT; ++fd) {
        if (linux_fd_in_use(thread->linux_process, fd)) continue;
        if (!descriptors[0]) descriptors[0] = fd;
        else { descriptors[1] = fd; break; }
    }
    if (descriptors[1]) {
        for (uint32_t i = 0; i < 2; ++i) {
            uint32_t fd = descriptors[i];
            thread->linux_process->sockets[fd] = ends[i];
            thread->linux_process->fd_open_flags[fd] = 0;
            thread->linux_process->fd_flags[fd] =
                (type & LINUX_X86_64_SOCK_CLOEXEC)
                    ? LINUX_X86_64_FD_CLOEXEC : 0;
        }
    }
    spin_unlock_irqrestore(&thread->linux_process->lock, fd_flags);
    if (!descriptors[1]) {
        linux_local_socket_close(ends[0]);
        linux_local_socket_close(ends[1]);
        return -LINUX_EMFILE;
    }
    if (copy_to_user(thread, user_fds, descriptors, sizeof(descriptors)) != 0) {
        thread_linux_socket_t *retired[2] = {0};
        fd_flags = spin_lock_irqsave(&thread->linux_process->lock);
        for (uint32_t i = 0; i < 2; ++i) {
            uint32_t fd = descriptors[i];
            if (thread->linux_process->sockets[fd] == ends[i]) {
                thread->linux_process->sockets[fd] = NULL;
                thread->linux_process->fd_flags[fd] = 0;
                retired[i] = linux_socket_drop_locked(ends[i]);
            }
        }
        spin_unlock_irqrestore(&thread->linux_process->lock, fd_flags);
        for (uint32_t i = 0; i < 2; ++i)
            if (retired[i]) linux_socket_close_deferred(retired[i]);
        return -LINUX_EFAULT;
    }
    return 0;
}
#else
static void linux_local_socket_close(thread_linux_socket_t *socket) {
    if (!socket) return;
    uint64_t flags = spin_lock_irqsave(&linux_local_socket_lock);
    thread_linux_socket_t *peer = socket->local_peer;
    uint8_t socket_state = linux_local_socket_ready_state_locked(socket);
    uint8_t peer_state = peer
        ? linux_local_socket_ready_state_locked(peer) : 0;
    thread_linux_socket_t *pending = socket->local_accept_head;
    thread_linux_fd_batch_t *rights = socket->local_rights_head;
    socket->local_rights_head = socket->local_rights_tail = NULL;
    socket->local_accept_head = socket->local_accept_tail = NULL;
    socket->local_accept_count = 0;
    for (uint32_t i = 0; i < LINUX_LOCAL_SOCKET_NAMESPACE_LIMIT; ++i)
        if (linux_local_socket_namespace[i] == socket)
            linux_local_socket_namespace[i] = NULL;
    socket->local_bound = 0;
    socket->local_listening = 0;
    socket->local_closed = 1;
    socket->local_peer = NULL;
    uint64_t node_id = socket->local_node_id;
    char *node_path = socket->local_node_path;
    socket->local_node_id = 0;
    socket->local_node_path = NULL;
    if (socket->local_accept_sem) sys_sem_signal(&socket->local_accept_sem);
    if (peer && peer->local_peer == socket) {
        peer->local_peer = NULL;
        sys_sem_signal(&peer->local_rx_sem);
        sys_sem_signal(&peer->local_space_sem);
    }
    linux_local_socket_refresh_generations_locked(socket, socket_state);
    if (peer) linux_local_socket_refresh_generations_locked(peer, peer_state);
    spin_unlock_irqrestore(&linux_local_socket_lock, flags);
    if (node_id) (void)vfs_socket_node_remove_id(node_id);
    if (node_path) kfree(node_path);
    linux_local_fd_batches_release(rights);
    while (pending) {
        thread_linux_socket_t *next = pending->local_accept_next;
        pending->local_accept_next = NULL;
        linux_local_socket_close(pending);
        pending = next;
    }
    if (socket->local_rx_sem) sys_sem_free(&socket->local_rx_sem);
    if (socket->local_space_sem) sys_sem_free(&socket->local_space_sem);
    if (socket->local_accept_sem) sys_sem_free(&socket->local_accept_sem);
    if (socket->local_buffer) kfree(socket->local_buffer);
    kfree(socket);
}

static int64_t linux_local_socket_read_flags(thread_linux_socket_t *socket,
                                            void *buffer, size_t length,
                                            int dontwait,
                                            thread_linux_fd_batch_t **received) {
    if (!socket || socket->backend != LINUX_LOCAL_SOCKET_BACKEND)
        return -9;
    if (!length) return 0;
    for (;;) {
        uint64_t flags = spin_lock_irqsave(&linux_local_socket_lock);
        if (socket->local_used) {
            uint8_t socket_state =
                linux_local_socket_ready_state_locked(socket);
            thread_linux_socket_t *peer = socket->local_peer;
            uint8_t peer_state = peer
                ? linux_local_socket_ready_state_locked(peer) : 0;
            size_t amount = length < socket->local_used
                ? length : socket->local_used;
            size_t first = LINUX_LOCAL_SOCKET_BUFFER_SIZE -
                           socket->local_head;
            if (first > amount) first = amount;
            memcpy(buffer, socket->local_buffer + socket->local_head, first);
            if (amount > first)
                memcpy((uint8_t *)buffer + first, socket->local_buffer,
                       amount - first);
            socket->local_head = (socket->local_head + (uint32_t)amount) %
                                 LINUX_LOCAL_SOCKET_BUFFER_SIZE;
            socket->local_used -= (uint32_t)amount;
            socket->local_read_bytes += amount;
            thread_linux_fd_batch_t *rights =
                linux_local_socket_take_rights_locked(
                    socket, socket->local_read_bytes);
            linux_local_socket_refresh_generations_locked(socket, socket_state);
            if (peer)
                linux_local_socket_refresh_generations_locked(peer, peer_state);
            sys_sem_signal(&socket->local_space_sem);
            spin_unlock_irqrestore(&linux_local_socket_lock, flags);
            if (received) *received = rights;
            else linux_local_fd_batches_release(rights);
            return (int64_t)amount;
        }
        int eof = !socket->local_peer || socket->local_peer->local_closed ||
                  socket->local_peer->local_shutdown_write ||
                  socket->local_shutdown_read;
        int nonblocking = socket->local_nonblocking;
        spin_unlock_irqrestore(&linux_local_socket_lock, flags);
        if (eof) return 0;
        if (nonblocking || dontwait) return -11;
        (void)sys_arch_sem_wait(&socket->local_rx_sem, 0);
    }
}

static int64_t linux_local_socket_read(thread_linux_socket_t *socket,
                                       void *buffer, size_t length) {
    return linux_local_socket_read_flags(socket, buffer, length, 0, NULL);
}

static int64_t linux_local_socket_write_flags(thread_linux_socket_t *socket,
                                              const void *buffer,
                                              size_t length, int dontwait) {
    if (!socket || socket->backend != LINUX_LOCAL_SOCKET_BACKEND) return -9;
    if (!length) return 0;
    size_t sent = 0;
    while (sent < length) {
        uint64_t flags = spin_lock_irqsave(&linux_local_socket_lock);
        thread_linux_socket_t *peer = socket->local_peer;
        if (!peer || peer->local_closed) {
            spin_unlock_irqrestore(&linux_local_socket_lock, flags);
            return sent ? (int64_t)sent : -32;
        }
        uint32_t available = LINUX_LOCAL_SOCKET_BUFFER_SIZE - peer->local_used;
        if (available) {
            uint8_t socket_state =
                linux_local_socket_ready_state_locked(socket);
            uint8_t peer_state = linux_local_socket_ready_state_locked(peer);
            size_t amount = length - sent;
            if (amount > available) amount = available;
            uint32_t tail = (peer->local_head + peer->local_used) %
                            LINUX_LOCAL_SOCKET_BUFFER_SIZE;
            size_t first = LINUX_LOCAL_SOCKET_BUFFER_SIZE - tail;
            if (first > amount) first = amount;
            memcpy(peer->local_buffer + tail,
                   (const uint8_t *)buffer + sent, first);
            if (amount > first)
                memcpy(peer->local_buffer,
                       (const uint8_t *)buffer + sent + first,
                       amount - first);
            peer->local_used += (uint32_t)amount;
            peer->local_write_bytes += amount;
            sent += amount;
            linux_local_socket_refresh_generations_locked(socket, socket_state);
            linux_local_socket_refresh_generations_locked(peer, peer_state);
            sys_sem_signal(&peer->local_rx_sem);
            spin_unlock_irqrestore(&linux_local_socket_lock, flags);
            continue;
        }
        int nonblocking = socket->local_nonblocking;
        spin_unlock_irqrestore(&linux_local_socket_lock, flags);
        if (nonblocking || dontwait) return sent ? (int64_t)sent : -11;
        (void)sys_arch_sem_wait(&socket->local_space_sem, 0);
    }
    return (int64_t)sent;
}

static int64_t linux_local_socket_write(thread_linux_socket_t *socket,
                                        const void *buffer, size_t length) {
    return linux_local_socket_write_flags(socket, buffer, length, 0);
}

static short linux_local_socket_poll_ready(thread_linux_socket_t *socket,
                                           short requested) {
    uint64_t flags = spin_lock_irqsave(&linux_local_socket_lock);
    thread_linux_socket_t *peer = socket->local_peer;
    short ready = 0;
    if (socket->local_pipe_end == 1) {
        if ((requested & (POLLIN | POLLPRI)) &&
            (socket->local_used || !peer || peer->local_closed))
            ready |= requested & (POLLIN | POLLPRI);
        if (!peer || peer->local_closed) ready |= POLLHUP;
        spin_unlock_irqrestore(&linux_local_socket_lock, flags);
        return ready;
    }
    if (socket->local_pipe_end == 2) {
        if ((requested & POLLOUT) && peer && !peer->local_closed &&
            peer->local_used < LINUX_LOCAL_SOCKET_BUFFER_SIZE)
            ready |= POLLOUT;
        if (!peer || peer->local_closed) ready |= POLLERR;
        spin_unlock_irqrestore(&linux_local_socket_lock, flags);
        return ready;
    }
    if ((requested & (POLLIN | POLLPRI)) &&
        (socket->local_used ||
         (socket->local_listening && socket->local_accept_head) ||
         (!socket->local_listening &&
          (!peer || peer->local_closed || peer->local_shutdown_write ||
           socket->local_shutdown_read))))
        ready |= requested & (POLLIN | POLLPRI);
    if ((requested & POLLOUT) && peer && !peer->local_closed &&
        !peer->local_shutdown_read && !socket->local_shutdown_write &&
        peer->local_used < LINUX_LOCAL_SOCKET_BUFFER_SIZE)
        ready |= POLLOUT;
    if (!socket->local_listening &&
        (!peer || peer->local_closed || peer->local_shutdown_write))
        ready |= POLLHUP;
    spin_unlock_irqrestore(&linux_local_socket_lock, flags);
    return ready;
}

static int linux_epoll_create1(thread_t *thread, uint32_t flags) {
    if (!thread || !thread->linux_process) return -LINUX_EBADF;
    if (flags & ~LINUX_EPOLL_CLOEXEC) return -LINUX_EINVAL;
    thread_linux_epoll_t *epoll = kmalloc(sizeof(*epoll));
    if (!epoll) return -LINUX_ENOMEM;
    memset(epoll, 0, sizeof(*epoll));
    epoll->refs = 1;
    thread_linux_process_t *process = thread->linux_process;
    uint64_t lock_flags = spin_lock_irqsave(&process->lock);
    uint32_t fd = 3;
    while (fd < THREAD_LINUX_FD_LIMIT && linux_fd_in_use(process, fd)) ++fd;
    if (fd < THREAD_LINUX_FD_LIMIT) {
        process->epolls[fd] = epoll;
        process->fd_flags[fd] = flags & LINUX_EPOLL_CLOEXEC ? 1U : 0U;
    }
    spin_unlock_irqrestore(&process->lock, lock_flags);
    if (fd == THREAD_LINUX_FD_LIMIT) {
        kfree(epoll);
        return -LINUX_EMFILE;
    }
    return (int)fd;
}

static int linux_epoll_ctl(thread_t *thread, uint32_t epfd, int operation,
                           uint32_t fd, uint64_t user_event) {
    if (!thread || !thread->linux_process || epfd < 3 ||
        epfd >= THREAD_LINUX_FD_LIMIT ||
        (fd < 3 && !linux_fd_in_use(thread->linux_process, fd)) ||
        fd >= THREAD_LINUX_FD_LIMIT)
        return -LINUX_EBADF;
    if (epfd == fd) return -LINUX_EINVAL;
    linux_epoll_event_t event = {0};
    if (operation != LINUX_EPOLL_CTL_DEL) {
        const uint32_t supported = LINUX_EPOLLIN | LINUX_EPOLLPRI |
            LINUX_EPOLLOUT | LINUX_EPOLLERR | LINUX_EPOLLHUP |
            LINUX_EPOLLRDHUP | LINUX_EPOLLET | LINUX_EPOLLONESHOT;
        if (operation != LINUX_EPOLL_CTL_ADD &&
            operation != LINUX_EPOLL_CTL_MOD)
            return -LINUX_EINVAL;
        if (!user_event ||
            !user_range(thread, user_event, sizeof(event), 0) ||
            copy_from_user(thread, user_event, &event, sizeof(event)) != 0)
            return -LINUX_EFAULT;
        if (event.events & ~supported) return -LINUX_EINVAL;
    } else if (operation != LINUX_EPOLL_CTL_DEL) {
        return -LINUX_EINVAL;
    }

    thread_linux_process_t *process = thread->linux_process;
    uint64_t lock_flags = spin_lock_irqsave(&process->lock);
    thread_linux_epoll_t *epoll = process->epolls[epfd];
    thread_linux_socket_t *socket = process->sockets[fd];
    thread_linux_eventfd_t *eventfd = process->eventfds[fd];
    if (!epoll || !linux_fd_in_use(process, fd)) {
        spin_unlock_irqrestore(&process->lock, lock_flags);
        return -LINUX_EBADF;
    }
    /* Regular files are not pollable by Linux epoll. Other kernel event
     * descriptor types will be admitted when their implementations land. */
    if ((!socket && !eventfd) || process->epolls[fd]) {
        spin_unlock_irqrestore(&process->lock, lock_flags);
        return -1; /* EPERM: regular files are not epoll-pollable. */
    }
    uint64_t lwip_readable_generation = 0;
    uint64_t lwip_writable_generation = 0;
    uint64_t lwip_error_generation = 0;
    if (operation != LINUX_EPOLL_CTL_DEL && socket &&
        socket->backend != LINUX_LOCAL_SOCKET_BACKEND &&
        lwip_socket_readiness_generations(
            socket->lwip_fd, &lwip_readable_generation,
            &lwip_writable_generation, &lwip_error_generation) != 0) {
        spin_unlock_irqrestore(&process->lock, lock_flags);
        return -LINUX_EBADF;
    }
    uint64_t eventfd_readable_generation = eventfd
        ? eventfd->readable_generation : 0;
    if (operation != LINUX_EPOLL_CTL_DEL && eventfd &&
        eventfd->is_signalfd && linux_signalfd_pending(thread, eventfd))
        --eventfd_readable_generation;
    uint32_t index;
    for (index = 0; index < epoll->count; ++index)
        if ((socket && epoll->watches[index].socket == socket) ||
            (eventfd && epoll->watches[index].eventfd == eventfd)) break;
    if (operation == LINUX_EPOLL_CTL_ADD) {
        if (index != epoll->count) {
            spin_unlock_irqrestore(&process->lock, lock_flags);
            return -LINUX_EEXIST;
        }
        if (epoll->count == THREAD_LINUX_EPOLL_EVENT_LIMIT) {
            spin_unlock_irqrestore(&process->lock, lock_flags);
            return -LINUX_ENOSPC;
        }
        if (eventfd && linux_eventfd_retain(eventfd) != 0) {
            spin_unlock_irqrestore(&process->lock, lock_flags);
            return -LINUX_EOVERFLOW;
        }
        index = epoll->count++;
    } else if (index == epoll->count) {
        spin_unlock_irqrestore(&process->lock, lock_flags);
        return -LINUX_ENOENT;
    } else if (operation == LINUX_EPOLL_CTL_DEL) {
        thread_linux_eventfd_t *removed = epoll->watches[index].eventfd;
        epoll->watches[index] = epoll->watches[--epoll->count];
        if (removed && linux_eventfd_drop(removed)) kfree(removed);
        spin_unlock_irqrestore(&process->lock, lock_flags);
        return 0;
    }
    uint32_t generation = ++epoll->watch_generation;
    if (!generation) generation = ++epoll->watch_generation;
    epoll->watches[index] = (thread_linux_epoll_watch_t) {
        .fd = fd,
        .events = event.events,
        .generation = generation,
        .data = event.data,
        .eventfd_readable_generation = eventfd_readable_generation,
        .eventfd_writable_generation = eventfd
            ? eventfd->writable_generation : 0,
        .socket_readable_generation = socket &&
            socket->backend == LINUX_LOCAL_SOCKET_BACKEND
                ? socket->local_readable_generation : 0,
        .socket_writable_generation = socket &&
            socket->backend == LINUX_LOCAL_SOCKET_BACKEND
                ? socket->local_writable_generation : 0,
        .socket_hangup_generation = socket &&
            socket->backend == LINUX_LOCAL_SOCKET_BACKEND
                ? socket->local_hangup_generation : 0,
        .socket_error_generation = socket &&
            socket->backend == LINUX_LOCAL_SOCKET_BACKEND
                ? socket->local_error_generation : 0,
        .lwip_readable_generation = lwip_readable_generation,
        .lwip_writable_generation = lwip_writable_generation,
        .lwip_error_generation = lwip_error_generation,
        .socket = socket,
        .eventfd = eventfd,
    };
    spin_unlock_irqrestore(&process->lock, lock_flags);
    return 0;
}

static spinlock_t linux_aarch64_socket_close_lock = SPINLOCK_INIT;
static thread_linux_socket_t *linux_aarch64_socket_close_head;
static thread_linux_socket_t *linux_aarch64_socket_close_tail;
static int linux_aarch64_socket_close_worker_started;

static void linux_aarch64_socket_close_worker(void *opaque) {
    (void)opaque;
    for (;;) {
        thread_linux_socket_t *socket = NULL;
        uint64_t flags = spin_lock_irqsave(
            &linux_aarch64_socket_close_lock);
        if (linux_aarch64_socket_close_head) {
            socket = linux_aarch64_socket_close_head;
            linux_aarch64_socket_close_head = socket->close_next;
            if (!linux_aarch64_socket_close_head)
                linux_aarch64_socket_close_tail = NULL;
            socket->close_next = NULL;
        }
        spin_unlock_irqrestore(&linux_aarch64_socket_close_lock, flags);
        if (socket) {
            if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND)
                linux_local_socket_close(socket);
            else {
                (void)lwip_close(socket->lwip_fd);
                kfree(socket);
            }
        } else {
            sched_sleep_ticks(1);
        }
    }
}

int syscall_lwip_socket_service_start(void) {
    if (linux_aarch64_socket_close_worker_started) return 0;
    thread_t *worker = thread_create("a64-lwip-close",
                                    linux_aarch64_socket_close_worker, NULL);
    if (!worker || thread_start(worker) != 0) return -1;
    linux_aarch64_socket_close_worker_started = 1;
    return 0;
}

static void linux_aarch64_socket_close_deferred(
    thread_linux_socket_t *socket) {
    if (!socket) return;
    uint64_t flags = spin_lock_irqsave(&linux_aarch64_socket_close_lock);
    socket->close_next = NULL;
    if (linux_aarch64_socket_close_tail)
        linux_aarch64_socket_close_tail->close_next = socket;
    else
        linux_aarch64_socket_close_head = socket;
    linux_aarch64_socket_close_tail = socket;
    spin_unlock_irqrestore(&linux_aarch64_socket_close_lock, flags);
}
#endif

/* A control message and its data prefix must enter the stream atomically so
 * another reader cannot consume the byte before the rights marker is queued. */
static int64_t linux_local_socket_write_rights(
    thread_linux_socket_t *socket, const void *buffer, size_t length,
    int dontwait, thread_linux_fd_batch_t *batch) {
    if (!socket || socket->backend != LINUX_LOCAL_SOCKET_BACKEND || !batch ||
        !length || length > LINUX_LOCAL_SOCKET_BUFFER_SIZE)
        return -LINUX_LOCAL_EINVAL;
    for (;;) {
        uint64_t flags = spin_lock_irqsave(&linux_local_socket_lock);
        thread_linux_socket_t *peer = socket->local_peer;
        if (!peer || peer->local_closed || peer->local_shutdown_read ||
            socket->local_shutdown_write) {
            spin_unlock_irqrestore(&linux_local_socket_lock, flags);
            return -32;
        }
        peer->local_sender_pid = linux_local_process_id(sched_current());
        uint32_t available = LINUX_LOCAL_SOCKET_BUFFER_SIZE - peer->local_used;
        size_t amount = length < available ? length : available;
        if (amount && peer->local_write_bytes <= UINT64_MAX - amount) {
            uint8_t socket_state =
                linux_local_socket_ready_state_locked(socket);
            uint8_t peer_state = linux_local_socket_ready_state_locked(peer);
            uint32_t tail = (peer->local_head + peer->local_used) %
                            LINUX_LOCAL_SOCKET_BUFFER_SIZE;
            size_t first = LINUX_LOCAL_SOCKET_BUFFER_SIZE - tail;
            if (first > amount) first = amount;
            memcpy(peer->local_buffer + tail, buffer, first);
            if (amount > first)
                memcpy(peer->local_buffer,
                       (const uint8_t *)buffer + first, amount - first);
            batch->stream_offset = peer->local_write_bytes;
            batch->next = NULL;
            peer->local_write_bytes += amount;
            peer->local_used += (uint32_t)amount;
            if (peer->local_rights_tail)
                peer->local_rights_tail->next = batch;
            else
                peer->local_rights_head = batch;
            peer->local_rights_tail = batch;
            linux_local_socket_refresh_generations_locked(socket, socket_state);
            linux_local_socket_refresh_generations_locked(peer, peer_state);
            sys_sem_signal(&peer->local_rx_sem);
            spin_unlock_irqrestore(&linux_local_socket_lock, flags);
            return (int64_t)amount;
        }
        int nonblocking = socket->local_nonblocking || dontwait;
        spin_unlock_irqrestore(&linux_local_socket_lock, flags);
        if (nonblocking) return -LINUX_LOCAL_EAGAIN;
        (void)sys_arch_sem_wait(&socket->local_space_sem, 0);
    }
}

/* User pointers are validated while the scheduler lock prevents concurrent
 * unmap/revoke. SMAP is enabled per CPU where supported; access is opened only
 * for a short, non-blocking copy window. */

static int user_range(thread_t *t, uint64_t addr, uint64_t len,
                      int need_write) {
    return vmm_user_range_ok(t->pml4, addr, len, need_write);
}

/* Pages are allocated eagerly and cannot be paged out. Keep Linux's lock
 * accounting per address space so overlapping locks and unmaps behave correctly. */
static void linux_locked_range_update(thread_linux_process_t *process,
                                      uint64_t start, uint64_t end,
                                      uint64_t destination) {
    uint32_t i = 0;
    while (i < process->locked_page_count) {
        uint64_t page = process->locked_pages[i];
        if (page < start || page >= end) { ++i; continue; }
        if (destination) {
            process->locked_pages[i++] = destination + (page - start);
        } else {
            process->locked_pages[i] =
                process->locked_pages[--process->locked_page_count];
        }
    }
}

/* Adjacent private anonymous mappings with identical permissions can share
 * one interval record. Their physical pages need not be contiguous. */
static thread_linux_mmap_region_t *linux_mmap_private_tail(
    thread_linux_process_t *process, uint64_t address, uint64_t pages,
    uint32_t prot) {
    thread_linux_mmap_region_t *tail = NULL;
    uint64_t end = address + pages * PAGE_SIZE;
    for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
        thread_linux_mmap_region_t *region = &process->mmaps[i];
        if (!region->pages) continue;
        uint64_t region_end = region->address + region->pages * PAGE_SIZE;
        if (address < region_end && region->address < end) return NULL;
        if (region->flags != THREAD_LINUX_MMAP_ANONYMOUS ||
            region->backing_file || region->prot != prot ||
            region_end != address)
            continue;
        tail = region;
    }
    return tail;
}

static int linux_mmap_merge_private_tail(thread_linux_process_t *process,
                                          uint64_t address, uint64_t pages,
                                          uint32_t prot) {
    thread_linux_mmap_region_t *region = linux_mmap_private_tail(
        process, address, pages, prot);
    if (!region) return 0;
    region->pages += pages;
    return 1;
}

/* A private interval may contain several original mmap calls. Split its
 * metadata before mremap operates on a subrange. Call with mmap_lock held. */
static int linux_mmap_isolate_private(thread_linux_process_t *process,
                                       uint64_t address, uint64_t pages) {
    if (!pages || pages > (UINT64_MAX - address) / PAGE_SIZE) return -LINUX_EINVAL;
    uint64_t end = address + pages * PAGE_SIZE;
    for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
        thread_linux_mmap_region_t *region = &process->mmaps[i];
        if (!region->pages ||
            (region->flags & ~THREAD_LINUX_MMAP_LAZY) !=
                THREAD_LINUX_MMAP_ANONYMOUS ||
            region->backing_file || address < region->address ||
            end > region->address + region->pages * PAGE_SIZE)
            continue;
        uint64_t region_end = region->address + region->pages * PAGE_SIZE;
        uint32_t needed = (address != region->address) + (end != region_end);
        uint32_t slots[2], count = 0;
        if (!needed) return 0;
        if (linux_mmap_reserve_slots(process, needed) != 0) return -LINUX_ENOMEM;
        region = &process->mmaps[i];
        for (uint32_t j = 0; j < process->mmap_capacity && count < needed; ++j)
            if (!process->mmaps[j].pages) slots[count++] = j;
        if (count != needed) return -LINUX_ENOMEM;
        uint32_t next = 0;
        if (address != region->address) {
            thread_linux_mmap_region_t right = *region;
            region->pages = (address - region->address) / PAGE_SIZE;
            right.address = address;
            right.pages = (region_end - address) / PAGE_SIZE;
            process->mmaps[slots[next]] = right;
            region = &process->mmaps[slots[next++]];
            ++process->mmap_count;
        }
        if (end != region_end) {
            thread_linux_mmap_region_t right = *region;
            region->pages = (end - region->address) / PAGE_SIZE;
            right.address = end;
            right.pages = (region_end - end) / PAGE_SIZE;
            process->mmaps[slots[next]] = right;
            ++process->mmap_count;
        }
        ++process->mmap_generation;
        return 0;
    }
    return 0;
}

#if defined(__x86_64__)
static int linux_mmap_is_private_anonymous(
    const thread_linux_mmap_region_t *region) {
    return region && region->pages && !region->backing_file &&
           (region->flags & ~THREAD_LINUX_MMAP_LAZY) ==
               THREAD_LINUX_MMAP_ANONYMOUS;
}

/* True when address is strictly inside a private-anonymous interval. */
static int linux_mmap_private_boundary(thread_linux_process_t *process,
                                       uint64_t address) {
    if (!process || (address & (PAGE_SIZE - 1))) return 0;
    for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
        thread_linux_mmap_region_t *region = &process->mmaps[i];
        if (!linux_mmap_is_private_anonymous(region)) continue;
        uint64_t region_end = region->address + region->pages * PAGE_SIZE;
        if (address > region->address && address < region_end) return 1;
    }
    return 0;
}

/* Split a private-anonymous interval at address so mprotect can keep the
 * per-VMA protection state accurate. Caller holds mmap_lock and has reserved
 * enough region slots. Lazy and committed private intervals both split. */
static int linux_mmap_split_private_at(thread_linux_process_t *process,
                                       uint64_t address) {
    if (!process || (address & (PAGE_SIZE - 1))) return -LINUX_EINVAL;
    for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
        thread_linux_mmap_region_t *region = &process->mmaps[i];
        if (!linux_mmap_is_private_anonymous(region)) continue;
        uint64_t region_end = region->address + region->pages * PAGE_SIZE;
        if (address <= region->address || address >= region_end) continue;
        uint32_t slot = THREAD_LINUX_MMAP_LIMIT;
        for (uint32_t j = 0; j < process->mmap_capacity; ++j) {
            if (!process->mmaps[j].pages) {
                slot = j;
                break;
            }
        }
        if (slot == THREAD_LINUX_MMAP_LIMIT) return -LINUX_ENOMEM;
        thread_linux_mmap_region_t right = *region;
        region->pages = (address - region->address) / PAGE_SIZE;
        right.address = address;
        right.pages = (region_end - address) / PAGE_SIZE;
        process->mmaps[slot] = right;
        process->mmap_count++;
        process->mmap_generation++;
        return 0;
    }
    return 0;
}

/* Roll back pages materialized for a lazy interval. Lazy intervals have no
 * pre-existing page tables, so attempting to unmap each target page and
 * ignoring already-unmapped pages is safe and avoids a frame list. */
static void linux_mmap_unmap_lazy_pages(thread_t *thread, uint64_t address,
                                        uint64_t end) {
    thread_linux_process_t *process = thread->linux_process;
    for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
        thread_linux_mmap_region_t *region = &process->mmaps[i];
        if (!region->pages || !(region->flags & THREAD_LINUX_MMAP_LAZY))
            continue;
        uint64_t region_end = region->address + region->pages * PAGE_SIZE;
        if (region->address < address || region_end > end) continue;
        for (uint64_t page = region->address; page < region_end;
             page += PAGE_SIZE)
            (void)vmm_unmap_user_owned_pages(thread->pml4, page, 1);
    }
}
#endif /* __x86_64__ */

/* Restore a single interval when mprotect makes adjacent private pages equal. */
static void linux_mmap_join_private(thread_linux_process_t *process,
                                    thread_linux_mmap_region_t *region) {
    if (region->flags != THREAD_LINUX_MMAP_ANONYMOUS || region->backing_file ||
        region->prot == UINT32_MAX) return;
    for (;;) {
        int joined = 0;
        for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
            thread_linux_mmap_region_t *other = &process->mmaps[i];
            if (other == region || !other->pages ||
                other->flags != THREAD_LINUX_MMAP_ANONYMOUS || other->backing_file ||
                other->prot != region->prot) continue;
            if (region->address + region->pages * PAGE_SIZE == other->address) {
                region->pages += other->pages;
            } else if (other->address + other->pages * PAGE_SIZE == region->address) {
                region->address = other->address;
                region->pages += other->pages;
            } else continue;
            *other = (thread_linux_mmap_region_t){0};
            if (!process->mmap_count) kpanic("linux mmap count underflow");
            --process->mmap_count;
            joined = 1;
            break;
        }
        if (!joined) return;
    }
}

/* Return 1 when a private subrange was removed, 0 when the caller should
 * handle another mapping type, or a negative Linux errno. Call with the VM
 * lock held. Chunk the page-table operation at the VMM's range limit. */
static int linux_mmap_unmap_private(thread_t *thread, uint64_t address,
                                     uint64_t pages) {
    thread_linux_process_t *process = thread->linux_process;
    if (!pages || pages > (UINT64_MAX - address) / PAGE_SIZE) return -LINUX_EINVAL;
    uint64_t end = address + pages * PAGE_SIZE;
    for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
        thread_linux_mmap_region_t *region = &process->mmaps[i];
        if (!region->pages || region->flags != THREAD_LINUX_MMAP_ANONYMOUS ||
            region->backing_file || address < region->address ||
            end > region->address + region->pages * PAGE_SIZE)
            continue;
        uint64_t region_end = region->address + region->pages * PAGE_SIZE;
        uint64_t left = (address - region->address) / PAGE_SIZE;
        uint64_t right = (region_end - end) / PAGE_SIZE;
        uint32_t split = THREAD_LINUX_MMAP_LIMIT;
        if (left && right) {
            for (uint32_t j = 0; j < process->mmap_capacity; ++j)
                if (!process->mmaps[j].pages) { split = j; break; }
            if (split == THREAD_LINUX_MMAP_LIMIT) return -LINUX_ENOMEM;
        }
        for (uint64_t done = 0; done < pages;) {
            uint64_t chunk = pages - done;
            if (chunk > 32768U) chunk = 32768U;
            if (vmm_unmap_user_owned_pages(thread->pml4,
                    address + done * PAGE_SIZE, chunk) != 0) {
                if (done) kpanic("linux munmap: lost tracked private pages");
                return -LINUX_EINVAL;
            }
            done += chunk;
        }
        if (left && right) {
            thread_linux_mmap_region_t tail = *region;
            region->pages = left;
            tail.address = end;
            tail.pages = right;
            process->mmaps[split] = tail;
            ++process->mmap_count;
        } else if (left) {
            region->pages = left;
        } else if (right) {
            region->address = end;
            region->pages = right;
        } else {
            *region = (thread_linux_mmap_region_t){0};
            if (!process->mmap_count) kpanic("linux mmap count underflow");
            --process->mmap_count;
        }
        if (process->mmap_pages < pages) kpanic("linux mmap pages underflow");
        process->mmap_pages -= pages;
        linux_locked_range_update(process, address, end, 0);
        ++process->mmap_generation;
        return 1;
    }
    return 0;
}

/* Linux munmap accepts subranges, multiple VMAs and holes. Keep the tracked
 * intervals and shared-file references in sync with the page tables. */
static int linux_mmap_unmap_range(thread_t *thread, uint64_t address,
                                   uint64_t pages) {
    thread_linux_process_t *process = thread->linux_process;
#if defined(__aarch64__)
    const uint64_t user_top = 1ULL << 48;
#else
    const uint64_t user_top = 1ULL << 47;
#endif
    if (!process || !pages || (address & (PAGE_SIZE - 1)) ||
        address >= user_top || pages > (user_top - address) / PAGE_SIZE)
        return -LINUX_EINVAL;
    uint64_t end = address + pages * PAGE_SIZE;
    uint64_t flags = linux_mmap_lock_idle(process);
    uint32_t split = THREAD_LINUX_MMAP_LIMIT;
    uint32_t split_owner = THREAD_LINUX_MMAP_LIMIT;
    for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
        thread_linux_mmap_region_t *region = &process->mmaps[i];
        if (!region->pages) {
            if (split == THREAD_LINUX_MMAP_LIMIT) split = i;
            continue;
        }
        uint64_t region_end = region->address + region->pages * PAGE_SIZE;
        if (region->address < address && end < region_end)
            split_owner = i;
    }
    if (split_owner != THREAD_LINUX_MMAP_LIMIT) {
        if (split == THREAD_LINUX_MMAP_LIMIT &&
            linux_mmap_reserve_slots(process, 1) == 0) {
            for (uint32_t i = 0; i < process->mmap_capacity; ++i)
                if (!process->mmaps[i].pages) { split = i; break; }
        }
        if (split == THREAD_LINUX_MMAP_LIMIT ||
            (process->mmaps[split_owner].backing_file &&
             vfs_file_retain(process->mmaps[split_owner].backing_file) != 0)) {
            spin_unlock_irqrestore(&process->mmap_lock, flags);
            return -LINUX_ENOMEM;
        }
    }
    process->mmap_busy = 1;
    for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
        thread_linux_mmap_region_t *region = &process->mmaps[i];
        if (!region->pages) continue;
        uint64_t region_end = region->address + region->pages * PAGE_SIZE;
        uint64_t start = address > region->address ? address : region->address;
        uint64_t stop = end < region_end ? end : region_end;
        if (start >= stop) continue;
        uint64_t count = (stop - start) / PAGE_SIZE;
        int lazy_region = (region->flags & THREAD_LINUX_MMAP_LAZY) != 0;
        if (!lazy_region) {
            for (uint64_t done = 0; done < count;) {
                uint64_t chunk = count - done;
                if (chunk > 32768U) chunk = 32768U;
                int rc;
                if (region->flags & THREAD_LINUX_MMAP_FILE_SHARED)
                    rc = vmm_unmap_user_range(thread->pml4,
                                              start + done * PAGE_SIZE, chunk);
#if defined(__x86_64__)
                else if (region->flags & THREAD_LINUX_MMAP_FILE_PRIVATE)
                    rc = vmm_unmap_user_file_private_pages(
                        thread->pml4, start + done * PAGE_SIZE, chunk);
#endif
                else
                    rc = vmm_unmap_user_owned_pages(
                        thread->pml4, start + done * PAGE_SIZE, chunk);
                if (rc != 0) kpanic("linux munmap: tracked pages missing");
                done += chunk;
            }
        }
        uint64_t left = (start - region->address) / PAGE_SIZE;
        uint64_t right = (region_end - stop) / PAGE_SIZE;
        vfs_file_t *release = NULL;
        if (left && right) {
            thread_linux_mmap_region_t tail = *region;
            tail.address = stop;
            tail.pages = right;
            if (tail.backing_file) tail.file_offset += stop - region->address;
            region->pages = left;
            process->mmaps[split] = tail;
            ++process->mmap_count;
        } else if (left) {
            region->pages = left;
        } else if (right) {
            if (region->backing_file) region->file_offset += stop - region->address;
            region->address = stop;
            region->pages = right;
        } else {
            release = region->backing_file;
            *region = (thread_linux_mmap_region_t){0};
            if (!process->mmap_count) kpanic("linux munmap count underflow");
            --process->mmap_count;
        }
        if (!lazy_region) {
            if (process->mmap_pages < count)
                kpanic("linux munmap pages underflow");
            process->mmap_pages -= count;
        }
        if (release) {
            spin_unlock_irqrestore(&process->mmap_lock, flags);
            uint64_t vfs_flags = linux_vfs_lock_acquire();
            (void)vfs_close(release);
            linux_vfs_lock_release(vfs_flags);
            flags = spin_lock_irqsave(&process->mmap_lock);
        }
    }
    linux_locked_range_update(process, address, end, 0);
    ++process->mmap_generation;
    process->mmap_busy = 0;
    spin_unlock_irqrestore(&process->mmap_lock, flags);
    return 0;
}

static int linux_memory_lock(thread_t *thread, uint64_t address,
                              uint64_t length, int unlock) {
    if (!thread || !thread->linux_process) return -LINUX_EINVAL;
    if (!length) return 0;
    if (address > UINT64_MAX - length ||
        address + length > UINT64_MAX - (PAGE_SIZE - 1)) return -LINUX_EINVAL;
    uint64_t start = address & ~(PAGE_SIZE - 1);
    uint64_t end = (address + length + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    if (!unlock && (end - start) / PAGE_SIZE > THREAD_LINUX_LOCKED_PAGE_LIMIT)
        return -LINUX_ENOMEM;
    thread_linux_process_t *process = thread->linux_process;
    uint64_t flags = linux_mmap_lock_idle(process);
    process->mmap_busy = 1;
    spin_unlock_irqrestore(&process->mmap_lock, flags);
    int result = 0;
    if (!user_range(thread, start, end - start, 0)) {
        result = -LINUX_ENOMEM;
    } else {
        flags = spin_lock_irqsave(&process->mmap_lock);
        if (unlock) {
            linux_locked_range_update(process, start, end, 0);
        } else {
            uint64_t additions[THREAD_LINUX_LOCKED_PAGE_LIMIT];
            uint32_t count = 0;
            for (uint64_t page = start; page < end; page += PAGE_SIZE) {
                uint32_t i = 0;
                while (i < process->locked_page_count && process->locked_pages[i] != page)
                    ++i;
                if (i == process->locked_page_count) additions[count++] = page;
            }
            if (count > THREAD_LINUX_LOCKED_PAGE_LIMIT - process->locked_page_count) {
                result = -LINUX_ENOMEM;
            } else {
                for (uint32_t i = 0; i < count; ++i)
                    process->locked_pages[process->locked_page_count++] = additions[i];
            }
        }
        spin_unlock_irqrestore(&process->mmap_lock, flags);
    }
    flags = spin_lock_irqsave(&process->mmap_lock);
    process->mmap_busy = 0;
    spin_unlock_irqrestore(&process->mmap_lock, flags);
    return result;
}

static int linux_os_ipc_syscall(thread_t *t, uint64_t number,
                                uint64_t a1, uint64_t a2, uint64_t a3,
                                uint64_t *result) {
    enum {
        LINUX_OS_IPC_EPERM = 1,
        LINUX_OS_IPC_EBADF = 9,
        LINUX_OS_IPC_EFAULT = 14,
        LINUX_OS_IPC_EINVAL = 22,
        LINUX_OS_IPC_EAGAIN = 11,
        LINUX_OS_IPC_ENOMEM = 12,
        LINUX_OS_IPC_ETIMEDOUT = 110,
    };
    if (!result) return 0;

    if (number == OS_LINUX_SYS_ENDPOINT_CREATE) {
        if (!t || !t->linux_process) {
            *result = (uint64_t)(int64_t)-LINUX_OS_IPC_EPERM;
            return 1;
        }
        endpoint_t *endpoint = endpoint_create();
        if (!endpoint) {
            *result = (uint64_t)(int64_t)-LINUX_OS_IPC_ENOMEM;
            return 1;
        }
        sched_lock();
        int handle = t->state == THREAD_DEAD ? -1 :
            cap_install(t, OBJ_ENDPOINT, endpoint,
                        CAP_READ | CAP_WRITE | CAP_GRANT);
        sched_unlock();
        endpoint_release(endpoint);
        *result = handle < 0
            ? (uint64_t)(int64_t)-LINUX_OS_IPC_ENOMEM
            : (uint64_t)handle;
        return 1;
    }

    if (number == OS_LINUX_SYS_MEMOBJ_CREATE) {
        if (!t || !t->linux_process || a1 >= CAP_TABLE_SIZE ||
            !a2 || a2 > MEMOBJ_MAX_OBJECT_PAGES) {
            *result = (uint64_t)(int64_t)-LINUX_OS_IPC_EINVAL;
            return 1;
        }
        sched_lock();
        struct memobj_quota *quota = cap_resolve_rights(
            t, (int)a1, OBJ_MEM_BROKER, CAP_WRITE);
        memobj_t *object = quota ? memobj_create_from_broker(quota, a2) : 0;
        int handle = object
            ? cap_install(t, OBJ_MEMOBJ, object,
                          CAP_READ | CAP_WRITE | CAP_GRANT)
            : -1;
        if (object) memobj_release(object);
        sched_unlock();
        *result = handle < 0
            ? (uint64_t)(int64_t)-LINUX_OS_IPC_ENOMEM
            : (uint64_t)handle;
        return 1;
    }

    if (number == OS_LINUX_SYS_MEMOBJ_GET_PAGES) {
        if (!t || !t->linux_process || a1 >= CAP_TABLE_SIZE) {
            *result = (uint64_t)(int64_t)-LINUX_OS_IPC_EINVAL;
            return 1;
        }
        sched_lock();
        memobj_t *object = cap_resolve_rights(
            t, (int)a1, OBJ_MEMOBJ, CAP_READ);
        uint64_t pages = object ? object->pages : 0;
        sched_unlock();
        *result = pages
            ? pages : (uint64_t)(int64_t)-LINUX_OS_IPC_EBADF;
        return 1;
    }

    if (number == OS_LINUX_SYS_MEMOBJ_MAP ||
        number == OS_LINUX_SYS_MEMOBJ_UNMAP) {
        if (!t || !t->linux_process || a1 >= CAP_TABLE_SIZE ||
            a2 != OS_LINUX_MEMOBJ_MAP_BASE ||
            (number == OS_LINUX_SYS_MEMOBJ_MAP &&
             (a3 & ~MEMOBJ_MAP_WRITE)) ||
            (number == OS_LINUX_SYS_MEMOBJ_UNMAP && a3 != 0)) {
            *result = (uint64_t)(int64_t)-LINUX_OS_IPC_EINVAL;
            return 1;
        }
        sched_lock();
        uint8_t required = CAP_READ |
            ((number == OS_LINUX_SYS_MEMOBJ_MAP &&
              (a3 & MEMOBJ_MAP_WRITE)) ? CAP_WRITE : 0);
        memobj_t *object = cap_resolve_rights(
            t, (int)a1, OBJ_MEMOBJ, required);
        int rc = object
            ? (number == OS_LINUX_SYS_MEMOBJ_MAP
                   ? memobj_map_into(t, object, a2, (uint32_t)a3,
                                     &t->caps[(int)a1])
                   : memobj_unmap_from(t, object, a2,
                                       &t->caps[(int)a1]))
            : -1;
        sched_unlock();
        *result = rc == 0 ? 0
            : (uint64_t)(int64_t)-LINUX_OS_IPC_EBADF;
        return 1;
    }

    if (number == OS_LINUX_SYS_CAP_REVOKE) {
        if (!t || !t->linux_process || a1 >= CAP_TABLE_SIZE ||
            a2 > UINT8_MAX) {
            *result = (uint64_t)(int64_t)-LINUX_OS_IPC_EINVAL;
            return 1;
        }
        sched_lock();
        int rc = cap_revoke(t, (int)a1, (uint8_t)a2);
        sched_unlock();
        *result = rc == 0 ? 0
            : (uint64_t)(int64_t)-LINUX_OS_IPC_EBADF;
        return 1;
    }

    uint64_t endpoint_handle = a1;
    uint64_t user_message = a2;
    int receiving = number == OS_LINUX_SYS_ENDPOINT_RECV ||
                    number == OS_LINUX_SYS_ENDPOINT_TRY_RECV;
    int sending = number == OS_LINUX_SYS_ENDPOINT_SEND ||
                  number == OS_LINUX_SYS_ENDPOINT_CALL ||
                  number == OS_LINUX_SYS_ENDPOINT_CALL_TIMEOUT ||
                  number == OS_LINUX_SYS_ENDPOINT_CALL_WRITE ||
                  number == OS_LINUX_SYS_ENDPOINT_REPLY;
    int timed_call = number == OS_LINUX_SYS_ENDPOINT_CALL_TIMEOUT;
    if (!receiving && !sending) return 0;
    if (!t || !t->linux_process) {
        *result = (uint64_t)(int64_t)-LINUX_OS_IPC_EPERM;
        return 1;
    }
    if (endpoint_handle >= CAP_TABLE_SIZE) {
        *result = (uint64_t)(int64_t)-LINUX_OS_IPC_EBADF;
        return 1;
    }
    if (!user_message ||
        !user_range(t, user_message, sizeof(ipc_msg_t), 0) ||
        ((receiving || number == OS_LINUX_SYS_ENDPOINT_CALL || timed_call ||
          number == OS_LINUX_SYS_ENDPOINT_CALL_WRITE) &&
         !user_range(t, user_message, sizeof(ipc_msg_t), 1))) {
        *result = (uint64_t)(int64_t)-LINUX_OS_IPC_EFAULT;
        return 1;
    }

    ipc_msg_t message;
    if (sending && copy_from_user(t, user_message, &message,
                                  sizeof(message)) != 0) {
        *result = (uint64_t)(int64_t)-LINUX_OS_IPC_EFAULT;
        return 1;
    }
    if (sending && message.reserved != 0) {
        *result = (uint64_t)(int64_t)-LINUX_OS_IPC_EINVAL;
        return 1;
    }
    if (timed_call &&
        (!a3 || a3 > OS_LINUX_ENDPOINT_CALL_TIMEOUT_MAX_TICKS)) {
        *result = (uint64_t)(int64_t)-LINUX_OS_IPC_EINVAL;
        return 1;
    }
    if (sending &&
        ((message.cap_flags & ~(IPC_CAP_PRESENT | IPC_CAP_MOVE)) != 0 ||
         ((message.cap_flags & IPC_CAP_MOVE) != 0 &&
          (message.cap_flags & IPC_CAP_PRESENT) == 0) ||
         (timed_call && (message.cap_flags & IPC_CAP_MOVE) != 0) ||
         ((message.cap_flags & IPC_CAP_PRESENT) != 0 &&
          message.cap_handle < 0))) {
        *result = (uint64_t)(int64_t)-LINUX_OS_IPC_EINVAL;
        return 1;
    }

    int rc;
    if (number == OS_LINUX_SYS_ENDPOINT_SEND) {
        rc = endpoint_send(t, (int)endpoint_handle, &message);
    } else if (number == OS_LINUX_SYS_ENDPOINT_RECV) {
        rc = endpoint_recv(t, (int)endpoint_handle, &message);
    } else if (number == OS_LINUX_SYS_ENDPOINT_TRY_RECV) {
        rc = endpoint_try_recv(t, (int)endpoint_handle, &message);
    } else if (number == OS_LINUX_SYS_ENDPOINT_CALL) {
        rc = endpoint_call(t, (int)endpoint_handle, &message);
    } else if (timed_call) {
        rc = endpoint_call_timeout(t, (int)endpoint_handle, &message, a3);
    } else if (number == OS_LINUX_SYS_ENDPOINT_CALL_WRITE) {
        rc = endpoint_call_write(t, (int)endpoint_handle, &message);
    } else {
        rc = endpoint_reply(t, (int)endpoint_handle, &message);
    }

    if (rc == -2 && number == OS_LINUX_SYS_ENDPOINT_TRY_RECV) {
        *result = (uint64_t)(int64_t)-LINUX_OS_IPC_EAGAIN;
        return 1;
    }
    if (rc == -2 && timed_call) {
        *result = (uint64_t)(int64_t)-LINUX_OS_IPC_ETIMEDOUT;
        return 1;
    }
    if (rc != 0) {
        *result = (uint64_t)(int64_t)-LINUX_OS_IPC_EBADF;
        return 1;
    }
    if (receiving || number == OS_LINUX_SYS_ENDPOINT_CALL || timed_call ||
        number == OS_LINUX_SYS_ENDPOINT_CALL_WRITE) {
        if (copy_to_user(t, user_message, &message, sizeof(message)) != 0) {
            *result = (uint64_t)(int64_t)-LINUX_OS_IPC_EFAULT;
            return 1;
        }
    }
    *result = 0;
    return 1;
}

static void user_access_begin(void) {
#if defined(__x86_64__)
    if (percpu_self()->smap_enabled)
        __asm__ volatile("stac" ::: "memory");
#elif defined(__aarch64__)
    if (percpu_self()->pan_enabled)
        __asm__ volatile(".arch_extension pan\n\tmsr pan, #0\n\tisb"
                         ::: "memory");
#endif
}

static void user_access_end(void) {
#if defined(__x86_64__)
    if (percpu_self()->smap_enabled)
        __asm__ volatile("clac" ::: "memory");
#elif defined(__aarch64__)
    if (percpu_self()->pan_enabled)
        __asm__ volatile(".arch_extension pan\n\tmsr pan, #1\n\tisb"
                         ::: "memory");
#endif
}

static int copy_from_user(thread_t *t, uint64_t source, void *dest,
                          uint64_t len) {
    if (!dest) return -1;
    sched_lock();
    if (!user_range(t, source, len, 0)) {
        sched_unlock();
        return -1;
    }
    user_access_begin();
    memcpy(dest, (const void *)source, (size_t)len);
    user_access_end();
    sched_unlock();
    return 0;
}

/* Copy an SDL-owned software surface into the kernel-owned boot framebuffer.
 * The per-row staging buffer keeps unclassified padding in a partial physical
 * page inaccessible to Linux processes. Returns a Linux errno value. */
static int linux_display_present_user(thread_t *t, uint64_t source,
                                      uint64_t source_pitch, uint64_t width,
                                      uint64_t height) {
    enum { DISPLAY_EFAULT = 14, DISPLAY_EINVAL = 22,
           DISPLAY_ENOMEM = 12, DISPLAY_MAX_SOURCE_PITCH = 256 * 1024 * 1024 };
    if (framebuffer_writer_enter() != 0) return 16; /* EBUSY */
    int result = 0;
    uint32_t *row = 0;
    const framebuffer_surface_t *surface = framebuffer_get_surface();
    if (!surface || !surface->pixels) {
        result = 19; /* ENODEV */
        goto done;
    }
    if (!source || !width || !height || width > surface->width ||
        height > surface->height || width > UINT64_MAX / sizeof(uint32_t)) {
        result = DISPLAY_EINVAL;
        goto done;
    }
    uint64_t row_bytes = width * sizeof(uint32_t);
    if (source_pitch < row_bytes ||
        source_pitch > DISPLAY_MAX_SOURCE_PITCH) {
        result = DISPLAY_EINVAL;
        goto done;
    }
    row = kmalloc((size_t)row_bytes);
    if (!row) {
        result = DISPLAY_ENOMEM;
        goto done;
    }
    for (uint64_t y = 0; y < height; ++y) {
        if (y && source_pitch > (UINT64_MAX - source) / y) {
            result = DISPLAY_EFAULT;
            break;
        }
        if (copy_from_user(t, source + y * source_pitch, row, row_bytes)) {
            result = DISPLAY_EFAULT;
            break;
        }
        if (framebuffer_present_row_held(y, row, width)) {
            result = DISPLAY_EINVAL;
            break;
        }
    }
done:
    if (row) kfree(row);
    framebuffer_writer_leave();
    return result;
}

/* Copy only the damaged rectangle. The source points at its first pixel and
 * source_pitch is the byte distance between consecutive source rows. */
static int linux_display_present_rect_user(thread_t *t, uint64_t source,
        uint64_t source_pitch, uint64_t x, uint64_t y,
        uint64_t width, uint64_t height) {
    const framebuffer_surface_t *surface = framebuffer_get_surface();
    if (!surface || !source || !width || !height || x >= surface->width ||
        y >= surface->height || width > surface->width - x ||
        height > surface->height - y || width > UINT64_MAX / sizeof(uint32_t))
        return LINUX_EINVAL;
    uint64_t row_bytes = width * sizeof(uint32_t);
    if (source_pitch < row_bytes || source_pitch > 256U * 1024U * 1024U ||
        (height - 1U) > (UINT64_MAX - source) / source_pitch)
        return LINUX_EINVAL;
    if (framebuffer_writer_enter() != 0) return 16; /* EBUSY */
    uint32_t *row = kmalloc((size_t)row_bytes);
    int result = row ? 0 : LINUX_ENOMEM;
    for (uint64_t i = 0; row && i < height; ++i) {
        if (copy_from_user(t, source + i * source_pitch, row, row_bytes) != 0) {
            result = LINUX_EFAULT;
            break;
        }
        if (framebuffer_present_span_held(x, y + i, row, width) != 0) {
            result = LINUX_EINVAL;
            break;
        }
    }
    if (row) kfree(row);
    framebuffer_writer_leave();
    return result;
}

#if defined(__aarch64__)
extern uint64_t apic_ticks(void);
static int copy_to_user(thread_t *t, uint64_t dest, const void *source,
                        uint64_t len);
#if defined(__aarch64__)
static int copy_to_user_sched_locked(thread_t *t, uint64_t dest,
                                     const void *source, uint64_t len);
#endif
static int copy_user_string(thread_t *t, uint64_t source, char *dest,
                            uint64_t max_len);

typedef struct {
    uint16_t family;
    uint16_t port;
    uint32_t address;
    uint8_t zero[8];
} linux_aarch64_sockaddr_in_t;

static thread_linux_socket_t *linux_aarch64_socket_acquire(
    thread_t *thread, uint64_t fd) {
    if (!thread || !thread->linux_process ||
        fd >= THREAD_LINUX_FD_LIMIT) return NULL;
    thread_linux_process_t *process = thread->linux_process;
    uint64_t flags = spin_lock_irqsave(&process->lock);
    thread_linux_socket_t *socket = process->sockets[fd];
    if (socket) {
        if (linux_socket_reference_add(socket) != 0)
            kpanic("AArch64 Linux socket reference overflow");
    }
    spin_unlock_irqrestore(&process->lock, flags);
    linux_local_socket_track(thread, socket);
    return socket;
}

static void linux_aarch64_socket_release(thread_linux_process_t *process,
                                         thread_linux_socket_t *socket) {
    if (!process || !socket) return;
    if (!linux_local_socket_track_release(sched_current(), socket)) return;
    uint64_t flags = spin_lock_irqsave(&process->lock);
    int retired = linux_socket_reference_drop(socket);
    spin_unlock_irqrestore(&process->lock, flags);
    if (retired) {
        if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND)
            linux_local_socket_close(socket);
        else {
            (void)lwip_close(socket->lwip_fd);
            kfree(socket);
        }
    }
}

static int linux_aarch64_poll_core(thread_t *thread,
                                   struct pollfd *descriptors,
                                   uint64_t count, int timeout, int poll_epolls) {
    size_t bytes = (size_t)count *
        (2 * sizeof(struct pollfd) + sizeof(thread_linux_socket_t *) +
         sizeof(thread_linux_eventfd_t *) + sizeof(thread_linux_epoll_t *));
    void *storage = count ? kmalloc(bytes) : NULL;
    if (count && !storage) return -12;
    struct pollfd *socket_descriptors = storage;
    thread_linux_socket_t **held = storage
        ? (thread_linux_socket_t **)(socket_descriptors + count) : NULL;
    thread_linux_eventfd_t **held_eventfds = held
        ? (thread_linux_eventfd_t **)(held + count) : NULL;
    thread_linux_epoll_t **held_epolls = held_eventfds
        ? (thread_linux_epoll_t **)(held_eventfds + count) : NULL;
    if (count) memset(held, 0, count * sizeof(*held));
    if (count) memset(held_eventfds, 0, count * sizeof(*held_eventfds));
    if (count) memset(held_epolls, 0, count * sizeof(*held_epolls));

    thread_linux_process_t *process = thread->linux_process;
    uint64_t flags = spin_lock_irqsave(&process->lock);
    for (uint64_t i = 0; i < count; ++i) {
        int fd = descriptors[i].fd;
        short requested = descriptors[i].events;
        descriptors[i].revents = 0;
        socket_descriptors[i].fd = -1;
        socket_descriptors[i].events = requested;
        socket_descriptors[i].revents = 0;
        if (fd < 0) continue;
        if ((uint32_t)fd >= THREAD_LINUX_FD_LIMIT) {
            descriptors[i].revents = POLLNVAL;
        } else if (fd < 3 && !linux_fd_in_use(process, (uint32_t)fd)) {
            if (!(process->stdio_open_mask & (1U << fd)))
                descriptors[i].revents = POLLNVAL;
            else if (fd == 0)
                descriptors[i].revents = requested & POLLIN;
            else
                descriptors[i].revents = requested & POLLOUT;
        } else if (process->fds[fd]) {
            uint32_t access = process->fd_open_flags[fd] & 3U;
            if (access != LINUX_AARCH64_O_WRONLY)
                descriptors[i].revents |= requested & POLLIN;
            if (access == LINUX_AARCH64_O_WRONLY ||
                access == LINUX_AARCH64_O_RDWR)
                descriptors[i].revents |= requested & POLLOUT;
        } else if (process->dir_fds[fd]) {
            descriptors[i].revents = requested & POLLIN;
        } else if (process->eventfds[fd]) {
            thread_linux_eventfd_t *eventfd = process->eventfds[fd];
            if (linux_eventfd_retain(eventfd) != 0)
                descriptors[i].revents = POLLNVAL;
            else {
                held_eventfds[i] = eventfd;
                descriptors[i].revents =
                    linux_eventfd_poll_ready_locked(thread, eventfd, requested);
            }
        } else if (poll_epolls && process->epolls[fd]) {
            if (linux_epoll_retain(process->epolls[fd]) != 0)
                descriptors[i].revents = POLLNVAL;
            else
                held_epolls[i] = process->epolls[fd];
        } else if (process->sockets[fd]) {
            thread_linux_socket_t *socket = process->sockets[fd];
            if (linux_socket_reference_add(socket) != 0)
                kpanic("AArch64 Linux socket reference overflow");
            held[i] = socket;
            socket_descriptors[i].fd =
                socket->backend == LINUX_LOCAL_SOCKET_BACKEND
                    ? -1 : socket->lwip_fd;
        } else {
            descriptors[i].revents = POLLNVAL;
        }
    }
    spin_unlock_irqrestore(&process->lock, flags);

    int local_present = 0;
    int network_present = 0;
    for (uint64_t i = 0; i < count; ++i)
        if (held_eventfds[i] || held_epolls[i]) local_present = 1;
    for (uint64_t i = 0; i < count; ++i) {
        if (held_epolls[i])
            descriptors[i].revents = linux_epoll_poll_ready(
                thread, held_epolls[i], descriptors[i].events);
        if (!held[i] || held[i]->backend != LINUX_LOCAL_SOCKET_BACKEND)
            continue;
        local_present = 1;
        descriptors[i].revents = linux_local_socket_poll_ready(
            held[i], descriptors[i].events);
    }
    for (uint64_t i = 0; i < count; ++i)
        if (held[i] && held[i]->backend != LINUX_LOCAL_SOCKET_BACKEND)
            network_present = 1;
    uint64_t deadline = timeout > 0
        ? apic_ticks() + ((uint64_t)timeout + 9U) / 10U : apic_ticks();
    int polled = 0;
    int error = 0;
    for (;;) {
        int immediate = 0;
        for (uint64_t i = 0; i < count; ++i)
            if (descriptors[i].revents) ++immediate;
        int wait_ms = immediate || timeout == 0 ? 0 : timeout;
        if (local_present && !immediate && timeout != 0) {
            uint64_t now = apic_ticks();
            if (timeout > 0 && now >= deadline) break;
            wait_ms = 10;
            if (timeout > 0) {
                uint64_t remain = deadline - now;
                if (remain == 1 && (uint64_t)timeout % 10U)
                    wait_ms = (int)((uint64_t)timeout % 10U);
            }
        }
        if (local_present && !network_present && wait_ms > 0) {
            sched_sleep_ticks(1);
            polled = 0;
        } else {
            polled = lwip_poll(count ? socket_descriptors : NULL,
                               (nfds_t)count, wait_ms);
        }
        if (polled < 0) {
            error = *lwip_errno_location();
            break;
        }
        for (uint64_t i = 0; i < count; ++i) {
            if (held_epolls[i])
                descriptors[i].revents = linux_epoll_poll_ready(
                    thread, held_epolls[i], descriptors[i].events);
            if (!held[i]) continue;
            if (held[i]->backend == LINUX_LOCAL_SOCKET_BACKEND)
                descriptors[i].revents = linux_local_socket_poll_ready(
                    held[i], descriptors[i].events);
            else
                descriptors[i].revents = socket_descriptors[i].revents;
        }
        uint64_t event_flags = spin_lock_irqsave(&process->lock);
        for (uint64_t i = 0; i < count; ++i)
            if (held_eventfds[i])
                descriptors[i].revents =
                    linux_eventfd_poll_ready_locked(
                        thread, held_eventfds[i], descriptors[i].events);
        spin_unlock_irqrestore(&process->lock, event_flags);
        int ready_now = 0;
        for (uint64_t i = 0; i < count; ++i)
            if (descriptors[i].revents) ++ready_now;
        if (ready_now || timeout == 0 || !local_present) {
            polled = ready_now;
            break;
        }
        if (timeout > 0 && apic_ticks() >= deadline) {
            polled = 0;
            break;
        }
    }
    for (uint64_t i = 0; i < count; ++i) {
        if (!held[i]) continue;
        linux_aarch64_socket_release(process, held[i]);
    }
    uint64_t event_flags = spin_lock_irqsave(&process->lock);
    /* A concurrent close can leave poll holding the last reference. */
    for (uint64_t i = 0; i < count; ++i)
        if (held_eventfds[i] && linux_eventfd_drop(held_eventfds[i]))
            kfree(held_eventfds[i]);
    for (uint64_t i = 0; i < count; ++i)
        if (held_epolls[i] && linux_epoll_drop(held_epolls[i]))
            kfree(held_epolls[i]);
    spin_unlock_irqrestore(&process->lock, event_flags);
    kfree(storage);
    if (polled < 0) return -(error > 0 ? error : 5);
    int ready = 0;
    for (uint64_t i = 0; i < count; ++i)
        if (descriptors[i].revents) ++ready;
    return ready;
}

static int linux_aarch64_sockaddr_to_lwip(
    const uint8_t *input, uint32_t length, struct sockaddr_in *output) {
    if (!input || !output || length < sizeof(linux_aarch64_sockaddr_in_t))
        return -22;
    uint16_t family;
    memcpy(&family, input, sizeof(family));
    if (family != AF_INET) return -97;
    memset(output, 0, sizeof(*output));
    output->sin_len = sizeof(*output);
    output->sin_family = AF_INET;
    memcpy(&output->sin_port, input + 2, sizeof(output->sin_port));
    memcpy(&output->sin_addr, input + 4, sizeof(output->sin_addr));
    return 0;
}

static int linux_aarch64_normalize_absolute(char path[4096]) {
    if (!path || path[0] != '/') return -22;
    size_t read = 1, written = 1;
    while (path[read]) {
        while (path[read] == '/') ++read;
        if (!path[read]) break;
        size_t start = read;
        while (path[read] && path[read] != '/') ++read;
        size_t length = read - start;
        if (length == 1 && path[start] == '.') continue;
        if (length == 2 && path[start] == '.' && path[start + 1] == '.') {
            if (written > 1) {
                while (written > 1 && path[written - 1] != '/') --written;
                if (written > 1) --written;
            }
            continue;
        }
        size_t separator = written > 1 ? 1 : 0;
        if (written + separator >= 4096 ||
            length > 4095 - written - separator) return -36;
        if (separator) path[written++] = '/';
        memmove(path + written, path + start, length);
        written += length;
    }
    path[written] = '\0';
    return 0;
}

static int linux_aarch64_append_relative(const char *relative,
                                         char output[4096]) {
    size_t read = 0, written = strlen(output);
    while (relative[read]) {
        while (relative[read] == '/') ++read;
        if (!relative[read]) break;
        size_t start = read;
        while (relative[read] && relative[read] != '/') ++read;
        size_t length = read - start;
        if (length == 1 && relative[start] == '.') continue;
        if (length == 2 && relative[start] == '.' &&
            relative[start + 1] == '.') {
            if (written > 1) {
                while (written > 1 && output[written - 1] != '/') --written;
                if (written > 1) --written;
            }
            continue;
        }
        size_t separator = written > 1 ? 1 : 0;
        if (written + separator >= 4096 ||
            length > 4095 - written - separator) return -36;
        if (separator) output[written++] = '/';
        memcpy(output + written, relative + start, length);
        written += length;
    }
    output[written] = '\0';
    return 0;
}

static int linux_aarch64_copy_path_at(thread_t *thread, uint64_t dirfd,
                                      uint64_t user_path,
                                      char output[4096]) {
    char *relative = kmalloc(4096);
    if (!relative) return -12;
    int result = 0;
    if (copy_user_string(thread, user_path, relative, 4096) != 0) {
        result = -14;
        goto done;
    }
    if (!relative[0]) {
        result = -2;
        goto done;
    }
    if (relative[0] == '/') {
        memcpy(output, relative, strlen(relative) + 1);
        result = linux_aarch64_normalize_absolute(output);
        if (result == 0 &&
            !linux_vfs_path_allowed(thread->linux_process, output))
            result = -LINUX_ERRNO_EACCES;
        goto done;
    }

    if (dirfd == LINUX_AARCH64_AT_FDCWD) {
        if (!thread || !thread->linux_process) {
            result = -9;
            goto done;
        }
        uint64_t vfs_flags = linux_vfs_lock_acquire();
        memcpy(output, thread->linux_process->cwd, 4096);
        linux_vfs_lock_release(vfs_flags);
    } else {
        if (!thread || !thread->linux_process ||
            dirfd >= THREAD_LINUX_FD_LIMIT) {
            result = -9;
            goto done;
        }
        thread_linux_process_t *process = thread->linux_process;
        uint64_t process_flags = spin_lock_irqsave(&process->lock);
        if (!process->dir_fds[dirfd]) {
            int is_file_or_socket = process->fds[dirfd] ||
                                    process->sockets[dirfd];
            spin_unlock_irqrestore(&process->lock, process_flags);
            result = is_file_or_socket ? -20 : -9;
            goto done;
        }
        int rc = vfs_dir_path(process->dir_fds[dirfd], output, 4096);
        spin_unlock_irqrestore(&process->lock, process_flags);
        if (rc != 0) {
            result = -9;
            goto done;
        }
        size_t path_length = 0;
        while (path_length < 4096 && output[path_length]) ++path_length;
        if (path_length == 4096) {
            result = -5;
            goto done;
        }
        rc = linux_aarch64_normalize_absolute(output);
        if (rc != 0) {
            result = rc;
            goto done;
        }
    }
    result = linux_aarch64_append_relative(relative, output);
    if (result == 0 &&
        !linux_vfs_path_allowed(thread->linux_process, output))
        result = -LINUX_ERRNO_EACCES;
done:
    kfree(relative);
    return result;
}

static int linux_aarch64_copy_exec_vector(thread_t *thread,
                                          uint64_t user_vector,
                                          const char **items,
                                          uint64_t *count, char *arena,
                                          uint64_t *arena_used) {
    if (!items || !count || !arena || !arena_used) return -22;
    if (!user_vector) {
        *count = 0;
        return 0;
    }
    for (uint64_t index = 0; index <= LINUX_EXEC_ARG_COUNT; ++index) {
        uint64_t offset = index * sizeof(uint64_t);
        if (user_vector > UINT64_MAX - offset) return -14;
        uint64_t string_address = 0;
        if (copy_from_user(thread, user_vector + offset, &string_address,
                           sizeof(string_address)) != 0)
            return -14;
        if (!string_address) {
            *count = index;
            return 0;
        }
        if (index == LINUX_EXEC_ARG_COUNT ||
            *arena_used >= LINUX_EXEC_ARG_BYTES) return -7;
        uint64_t remaining = LINUX_EXEC_ARG_BYTES - *arena_used;
        char *destination = arena + *arena_used;
        if (copy_user_string(thread, string_address, destination,
                             remaining) != 0)
            return -14;
        uint64_t length = strlen(destination) + 1U;
        if (length > remaining) return -7;
        items[index] = destination;
        *arena_used += length;
    }
    return -7;
}

typedef struct {
    thread_linux_socket_t *sockets[THREAD_LINUX_FD_LIMIT];
    thread_linux_epoll_t *epolls[THREAD_LINUX_FD_LIMIT];
    thread_linux_eventfd_t *eventfds[THREAD_LINUX_FD_LIMIT];
    uint8_t free_epolls[THREAD_LINUX_FD_LIMIT];
    uint8_t free_eventfds[THREAD_LINUX_FD_LIMIT];
    vfs_file_t *files[THREAD_LINUX_FD_LIMIT];
    vfs_dir_t *dirs[THREAD_LINUX_FD_LIMIT];
} linux_retired_fds_t;

static uint64_t linux_aarch64_execve(thread_t *thread, uint64_t user_path,
                                     uint64_t user_argv,
                                     uint64_t user_envp) {
    enum { EXEC_ENOENT = 2, EXEC_EACCES = 13, EXEC_EIO = 5,
           EXEC_ENOMEM = 12, EXEC_EFAULT = 14, EXEC_EINVAL = 22,
           EXEC_E2BIG = 7, EXEC_ENOEXEC = 8, EXEC_EAGAIN = 11 };
    if (!thread || !thread->linux_process)
        return (uint64_t)(int64_t)-EXEC_EINVAL;
    /* Do not overwrite the sole retained old-root handle if an earlier
     * framebuffer unmap failed. Retry it first, then fail this exec while the
     * old process and page table still need safe reclamation. */
    if (thread->linux_exec_reap_process) {
        linux_retry_exec_reap(thread);
        if (thread->linux_exec_reap_process)
            return (uint64_t)(int64_t)-EXEC_EAGAIN;
    }
    thread_linux_process_t *old_process = thread->linux_process;
    if (!(old_process->vfs_rights & THREAD_LINUX_VFS_READ))
        return (uint64_t)(int64_t)-EXEC_EACCES;

    char *path = kmalloc(4096);
    char *argument_arena = kmalloc(LINUX_EXEC_ARG_BYTES);
    const char **argv = kmalloc(LINUX_EXEC_ARG_COUNT * sizeof(*argv));
    const char **envp = kmalloc(LINUX_EXEC_ARG_COUNT * sizeof(*envp));
    if (!path || !argument_arena || !argv || !envp) {
        if (path) kfree(path);
        if (argument_arena) kfree(argument_arena);
        if (argv) kfree((void *)argv);
        if (envp) kfree((void *)envp);
        return (uint64_t)(int64_t)-EXEC_ENOMEM;
    }
    memset(argv, 0, LINUX_EXEC_ARG_COUNT * sizeof(*argv));
    memset(envp, 0, LINUX_EXEC_ARG_COUNT * sizeof(*envp));

    uint64_t result = 0;
    int path_rc = linux_aarch64_copy_path_at(
        thread, LINUX_AARCH64_AT_FDCWD, user_path, path);
    if (path_rc != 0) {
        result = (uint64_t)(int64_t)path_rc;
        goto cleanup;
    }
    if (!linux_vfs_exec_path_allowed(old_process, path)) {
        result = (uint64_t)(int64_t)-EXEC_EACCES;
        goto cleanup;
    }
    uint64_t argc = 0, envc = 0, argument_bytes = 0;
    int vector_rc = linux_aarch64_copy_exec_vector(
        thread, user_argv, argv, &argc, argument_arena, &argument_bytes);
    if (vector_rc == 0)
        vector_rc = linux_aarch64_copy_exec_vector(
            thread, user_envp, envp, &envc, argument_arena,
            &argument_bytes);
    if (vector_rc != 0) {
        result = (uint64_t)(int64_t)vector_rc;
        goto cleanup;
    }
    uint64_t execfn_bytes = strlen(path) + 1U;
    if (execfn_bytes > 32768U ||
        argument_bytes > 32768U - execfn_bytes) {
        result = (uint64_t)(int64_t)-EXEC_E2BIG;
        goto cleanup;
    }

    void *image = NULL;
    uint64_t image_size = 0, new_pml4 = 0, entry = 0, stack = 0;
    uint64_t brk_base = 0, brk_limit = 0;
    uint64_t vfs_flags = linux_vfs_lock_acquire();
    vfs_file_t *file = NULL;
    if (vfs_open(path, VFS_OPEN_READ, &file) != 0) {
        result = (uint64_t)(int64_t)-EXEC_ENOENT;
    } else {
        vfs_node_info_t info;
        if (vfs_fstat(file, &info) != 0) {
            result = (uint64_t)(int64_t)-EXEC_EIO;
        } else if ((info.flags & VFS_NODE_DIRECTORY) ||
                   !(info.mode & 0111U)) {
            result = (uint64_t)(int64_t)-EXEC_EACCES;
        } else if (!info.size || info.size > LINUX_EXEC_IMAGE_BYTES) {
            result = (uint64_t)(int64_t)-EXEC_E2BIG;
        } else {
            image_size = info.size;
            image = kmalloc((size_t)image_size);
            if (!image) {
                result = (uint64_t)(int64_t)-EXEC_ENOMEM;
            } else {
                uint64_t offset = 0;
                while (offset < image_size) {
                    size_t amount = (size_t)(image_size - offset);
                    if (amount > 4096U) amount = 4096U;
                    size_t received = 0;
                    if (vfs_read(file, (uint8_t *)image + offset,
                                 amount, &received) != 0 ||
                        received != amount) {
                        result = (uint64_t)(int64_t)-EXEC_EIO;
                        break;
                    }
                    offset += received;
                }
            }
        }
        if (vfs_close(file) != 0 && result == 0)
            result = (uint64_t)(int64_t)-EXEC_EIO;
    }
    linux_vfs_lock_release(vfs_flags);

    if (result == 0) {
        new_pml4 = load_elf64_aarch64_image_args(
            image, image_size, path, argv, argc, envp, envc,
            AARCH64_ELF_LOAD_LINUX_PROCESS,
            &entry, &stack, &brk_base, &brk_limit);
        if (!new_pml4) result = (uint64_t)(int64_t)-EXEC_ENOEXEC;
    }
    if (image) kfree(image);
    if (result != 0) {
        if (new_pml4) vmm_destroy_addrspace(new_pml4);
        goto cleanup;
    }

    thread_linux_process_t *new_process = kmalloc(sizeof(*new_process));
    if (!new_process) {
        vmm_destroy_addrspace(new_pml4);
        result = (uint64_t)(int64_t)-EXEC_ENOMEM;
        goto cleanup;
    }
    memset(new_process, 0, sizeof(*new_process));
    new_process->pml4 = new_pml4;
    new_process->refs = 1;
    new_process->mmap_next_address = 0x0000000100000000ULL;
    if (!brk_base || brk_base >= brk_limit) {
        vmm_destroy_addrspace(new_pml4);
        kfree(new_process);
        result = (uint64_t)(int64_t)-EXEC_ENOEXEC;
        goto cleanup;
    }
    new_process->brk_base = brk_base;
    new_process->brk_current = brk_base;
    new_process->brk_limit = brk_limit;
    size_t exec_path_length = strlen(path);
    if (exec_path_length >= sizeof(new_process->exec_path)) {
        vmm_destroy_addrspace(new_pml4);
        kfree(new_process);
        result = (uint64_t)(int64_t)-EXEC_EINVAL;
        goto cleanup;
    }
    memcpy(new_process->exec_path, path, exec_path_length + 1U);

    linux_retired_fds_t *retired_storage = kmalloc(sizeof(*retired_storage));
    if (!retired_storage) {
        vmm_destroy_addrspace(new_pml4);
        kfree(new_process);
        result = (uint64_t)(int64_t)-EXEC_ENOMEM;
        goto cleanup;
    }
    memset(retired_storage, 0, sizeof(*retired_storage));
    sched_lock();
    if (sched_current() != thread || thread->state == THREAD_DEAD ||
        thread->linux_process != old_process || !old_process->refs) {
        sched_unlock();
        vmm_destroy_addrspace(new_pml4);
        kfree(retired_storage);
        kfree(new_process);
        result = (uint64_t)(int64_t)-EXEC_EAGAIN;
        goto cleanup;
    }
    (void)sched_kill_user_group_except_locked(
        thread->group_id ? thread->group_id : thread->id, thread);
    sched_unlock();

    thread_linux_socket_t **retired = retired_storage->sockets;
    thread_linux_epoll_t **retired_epolls = retired_storage->epolls;
    thread_linux_eventfd_t **retired_eventfds = retired_storage->eventfds;
    uint8_t *free_retired_epolls = retired_storage->free_epolls;
    uint8_t *free_retired_eventfds = retired_storage->free_eventfds;
    vfs_file_t **retired_files = retired_storage->files;
    vfs_dir_t **retired_dirs = retired_storage->dirs;
    uint64_t process_flags = spin_lock_irqsave(&old_process->lock);
    memcpy(new_process->cwd, old_process->cwd, sizeof(new_process->cwd));
    memcpy(new_process->vfs_path_root, old_process->vfs_path_root,
           sizeof(new_process->vfs_path_root));
    memcpy(new_process->vfs_path_data_roots,
           old_process->vfs_path_data_roots,
           sizeof(new_process->vfs_path_data_roots));
    memcpy(new_process->vfs_read_roots, old_process->vfs_read_roots,
           sizeof(new_process->vfs_read_roots));
    memcpy(new_process->vfs_exec_roots, old_process->vfs_exec_roots,
           sizeof(new_process->vfs_exec_roots));
    memcpy(new_process->vfs_write_roots, old_process->vfs_write_roots,
           sizeof(new_process->vfs_write_roots));
    new_process->vfs_read_root_count = old_process->vfs_read_root_count;
    new_process->vfs_exec_root_count = old_process->vfs_exec_root_count;
    new_process->vfs_write_root_count = old_process->vfs_write_root_count;
    new_process->vfs_scoped_roots_enabled =
        old_process->vfs_scoped_roots_enabled;
    new_process->vfs_rights = old_process->vfs_rights;
    new_process->network_rights = old_process->network_rights;
    new_process->stdio_open_mask = old_process->stdio_open_mask;
    new_process->display_allowed = old_process->display_allowed;
    new_process->input_allowed = 0; /* Raw input authority is not exec-inherited. */
    /* Preserve the client-connect right across exec; server bind authority is
     * not exec-inherited. */
    new_process->wayland_socket_rights =
        old_process->wayland_socket_rights & THREAD_LINUX_WAYLAND_CONNECT;
    for (uint32_t fd = 0; fd < THREAD_LINUX_FD_LIMIT; ++fd) {
        if (old_process->fd_flags[fd] & LINUX_AARCH64_FD_CLOEXEC) {
            if (fd < 3) {
                old_process->stdio_open_mask &= (uint8_t)~(1U << fd);
                new_process->stdio_open_mask &= (uint8_t)~(1U << fd);
            }
            retired_files[fd] = old_process->fds[fd];
            if (retired_files[fd]) linux_record_close(old_process, retired_files[fd]);
            retired_dirs[fd] = old_process->dir_fds[fd];
            if (old_process->sockets[fd]) {
                thread_linux_socket_t *socket = old_process->sockets[fd];
                linux_epoll_forget_socket_locked(old_process, fd, socket);
                if (linux_socket_reference_drop(socket))
                    retired[fd] = socket;
            }
            if (old_process->epolls[fd]) {
                thread_linux_epoll_t *epoll = old_process->epolls[fd];
                old_process->epolls[fd] = NULL;
                if (linux_epoll_drop(epoll)) {
                    retired_epolls[fd] = epoll;
                    free_retired_epolls[fd] = 1;
                }
            }
            if (old_process->eventfds[fd]) {
                thread_linux_eventfd_t *eventfd =
                    old_process->eventfds[fd];
                linux_epoll_forget_eventfd_locked(old_process, fd, eventfd);
                old_process->eventfds[fd] = NULL;
                if (linux_eventfd_drop(eventfd)) {
                    retired_eventfds[fd] = eventfd;
                    free_retired_eventfds[fd] = 1;
                }
            }
            old_process->fds[fd] = NULL;
            old_process->dir_fds[fd] = NULL;
            old_process->sockets[fd] = NULL;
            old_process->epolls[fd] = NULL;
            old_process->eventfds[fd] = NULL;
            old_process->fd_open_flags[fd] = 0;
            old_process->fd_flags[fd] = 0;
            continue;
        }
        new_process->fds[fd] = old_process->fds[fd];
        new_process->dir_fds[fd] = old_process->dir_fds[fd];
        new_process->sockets[fd] = old_process->sockets[fd];
        new_process->epolls[fd] = old_process->epolls[fd];
        new_process->eventfds[fd] = old_process->eventfds[fd];
        new_process->fd_open_flags[fd] = old_process->fd_open_flags[fd];
        new_process->fd_flags[fd] = old_process->fd_flags[fd];
        old_process->fds[fd] = NULL;
        old_process->dir_fds[fd] = NULL;
        old_process->sockets[fd] = NULL;
        old_process->epolls[fd] = NULL;
        old_process->eventfds[fd] = NULL;
        old_process->fd_open_flags[fd] = 0;
        old_process->fd_flags[fd] = 0;
    }
    linux_record_exec(old_process, new_process);
    spin_unlock_irqrestore(&old_process->lock, process_flags);

    vfs_flags = linux_vfs_lock_acquire();
    for (uint32_t slot = 0; slot < old_process->mmap_capacity; ++slot) {
        vfs_file_t *backing = old_process->mmaps[slot].backing_file;
        old_process->mmaps[slot].backing_file = NULL;
        if (backing) (void)vfs_close(backing);
    }
    for (uint32_t fd = 0; fd < THREAD_LINUX_FD_LIMIT; ++fd) {
        if (retired_files[fd]) (void)vfs_close(retired_files[fd]);
        if (retired_dirs[fd]) (void)vfs_closedir(retired_dirs[fd]);
        if (free_retired_epolls[fd]) kfree(retired_epolls[fd]);
        if (free_retired_eventfds[fd]) kfree(retired_eventfds[fd]);
    }
    linux_vfs_lock_release(vfs_flags);

    sched_lock();
    if (sched_current() != thread || thread->linux_process != old_process ||
        !old_process->refs)
        kpanic("AArch64 execve process changed while installing image");
    memobj_release_thread_mappings(thread);
    --old_process->refs;
    thread->linux_process = new_process;
    thread->pml4 = new_pml4;
    thread->user_rip = entry;
    thread->user_rsp = stack;
    thread->tpidr_el0 = 0;
    thread->linux_clear_tid_address = 0;
    thread->linux_robust_list_head = 0;
    thread->linux_robust_list_length = 0;
    thread->linux_aarch64_clone_resume = 0;
    thread->linux_aarch64_exec_resume = 1;
    memset(thread->fp_state, 0, sizeof(thread->fp_state));
    arch_set_address_space(new_pml4);
    if (old_process->refs == 0) {
        thread->linux_exec_reap_process = old_process;
        thread->linux_exec_reap_pml4 = old_process->pml4;
    }
    sched_unlock();
    for (uint32_t fd = 0; fd < THREAD_LINUX_FD_LIMIT; ++fd)
        if (retired[fd]) linux_aarch64_socket_close_deferred(retired[fd]);
    kfree(retired_storage);
    result = 0;

cleanup:
    kfree(path);
    kfree(argument_arena);
    kfree((void *)argv);
    kfree((void *)envp);
    return result;
}

static int linux_aarch64_file_acquire(thread_t *thread, uint64_t fd,
                                      vfs_file_t **out_file,
                                      uint32_t *out_open_flags) {
    if (!out_file || !thread || !thread->linux_process ||
        fd >= THREAD_LINUX_FD_LIMIT) return -9;
    *out_file = NULL;
    if (out_open_flags) *out_open_flags = 0;
    thread_linux_process_t *process = thread->linux_process;
    uint64_t process_flags = spin_lock_irqsave(&process->lock);
    vfs_file_t *file = process->fds[fd];
    int rc = -9;
    if (file) {
        if (vfs_file_retain(file) == 0) {
            *out_file = file;
            if (out_open_flags)
                *out_open_flags = process->fd_open_flags[fd];
            rc = 0;
        } else {
            rc = -5;
        }
    }
    spin_unlock_irqrestore(&process->lock, process_flags);
    return rc;
}

static void linux_aarch64_file_release(vfs_file_t *file) {
    if (!file) return;
    uint64_t flags = linux_vfs_lock_acquire();
    (void)vfs_close(file);
    linux_vfs_lock_release(flags);
}

static uint64_t linux_aarch64_pread_write(thread_t *t, uint64_t fd,
                                           uint64_t user_buffer,
                                           uint64_t length, uint64_t offset,
                                           int is_write) {
    enum { IO_MAX = 64 * 1024, CHUNK = 256, ERR_EBADF = 9,
           ERR_EFAULT = 14, ERR_EACCES = 13, ERR_EIO = 5,
           ERR_EISDIR = 21, ERR_EINVAL = 22, ERR_ESPIPE = 29 };
    if (!t || !t->linux_process)
        return (uint64_t)(int64_t)-ERR_EBADF;
    if (length > IO_MAX || user_buffer > UINT64_MAX - length ||
        offset > (uint64_t)INT64_MAX - length)
        return (uint64_t)(int64_t)-ERR_EINVAL;
    if (length && !user_range(t, user_buffer, length, is_write ? 0 : 1))
        return (uint64_t)(int64_t)-ERR_EFAULT;
    if (!(t->linux_process->vfs_rights &
          (is_write ? THREAD_LINUX_VFS_WRITE : THREAD_LINUX_VFS_READ)))
        return (uint64_t)(int64_t)-ERR_EACCES;

    thread_linux_process_t *process = t->linux_process;
    uint64_t process_flags = spin_lock_irqsave(&process->lock);
    int is_directory = fd < THREAD_LINUX_FD_LIMIT &&
                       process->dir_fds[fd] != NULL;
    spin_unlock_irqrestore(&process->lock, process_flags);
    if (is_directory) return (uint64_t)(int64_t)-ERR_EISDIR;
    thread_linux_socket_t *socket = linux_aarch64_socket_acquire(t, fd);
    if (socket) {
        linux_aarch64_socket_release(process, socket);
        return (uint64_t)(int64_t)-ERR_ESPIPE;
    }

    vfs_file_t *file = NULL;
    uint32_t open_flags = 0;
    int acquire_rc = linux_aarch64_file_acquire(t, fd, &file, &open_flags);
    if (acquire_rc) return (uint64_t)(int64_t)acquire_rc;
    if ((is_write && !(open_flags & 3U)) ||
        (!is_write && (open_flags & 3U) == LINUX_AARCH64_O_WRONLY)) {
        linux_aarch64_file_release(file);
        return (uint64_t)(int64_t)-ERR_EBADF;
    }

    uint8_t buffer[CHUNK];
    uint64_t total = 0;
    while (total < length) {
        size_t amount = (size_t)(length - total);
        if (amount > sizeof(buffer)) amount = sizeof(buffer);
        if (is_write && copy_from_user(t, user_buffer + total, buffer,
                                       amount) != 0) {
            linux_aarch64_file_release(file);
            return total ? total : (uint64_t)(int64_t)-ERR_EFAULT;
        }

        size_t transferred = 0;
        uint64_t vfs_flags = linux_vfs_lock_acquire();
        uint64_t saved_position = vfs_tell(file);
        int saved_append = is_write ? vfs_file_get_append(file) : 0;
        int io_rc = saved_position == UINT64_MAX || saved_append < 0
            ? -1 : vfs_seek(file, offset + total);
        if (io_rc == 0 && is_write)
            io_rc = vfs_file_set_append(file, 0);
        if (io_rc == 0) {
            io_rc = is_write
                ? vfs_write(file, buffer, amount, &transferred)
                : vfs_read(file, buffer, amount, &transferred);
        }
        if (is_write && saved_append >= 0 &&
            vfs_file_set_append(file, saved_append) != 0) io_rc = -1;
        if (saved_position != UINT64_MAX &&
            vfs_seek(file, saved_position) != 0) io_rc = -1;
        linux_vfs_lock_release(vfs_flags);
        if (io_rc != 0 || transferred > amount) {
            linux_aarch64_file_release(file);
            return total ? total : (uint64_t)(int64_t)-ERR_EIO;
        }

        if (!is_write && transferred &&
            copy_to_user(t, user_buffer + total, buffer, transferred) != 0) {
            linux_aarch64_file_release(file);
            return total ? total : (uint64_t)(int64_t)-ERR_EFAULT;
        }
        total += transferred;
        if (!transferred || transferred < amount) break;
    }
    linux_aarch64_file_release(file);
    return total;
}

static int linux_aarch64_stat_fd(thread_t *thread, uint64_t fd,
                                 vfs_node_info_t *info) {
    if (!thread || !thread->linux_process || !info ||
        fd >= THREAD_LINUX_FD_LIMIT) return -9;
    thread_linux_process_t *process = thread->linux_process;
    if (linux_fd_is_console(process, (uint32_t)fd)) {
        memset(info, 0, sizeof(*info));
        info->inode = fd + 1U;
        info->mode = 0020000U | 0620U;
        return 0;
    }
    uint64_t process_flags = spin_lock_irqsave(&process->lock);
    vfs_file_t *file = process->fds[fd];
    vfs_dir_t *directory = process->dir_fds[fd];
    thread_linux_socket_t *socket = process->sockets[fd];
    if (file) {
        int retain_rc = vfs_file_retain(file);
        spin_unlock_irqrestore(&process->lock, process_flags);
        if (retain_rc != 0) return -5;
        uint64_t vfs_flags = linux_vfs_lock_acquire();
        int rc = vfs_fstat(file, info);
        (void)vfs_close(file);
        linux_vfs_lock_release(vfs_flags);
        return rc == 0 ? 0 : -5;
    }
    if (directory) {
        char path[4096];
        int retain_rc = vfs_dir_retain(directory);
        int rc = retain_rc == 0
            ? vfs_dir_path(directory, path, sizeof(path)) : -1;
        spin_unlock_irqrestore(&process->lock, process_flags);
        if (rc == 0) {
            uint64_t vfs_flags =
                linux_vfs_lock_acquire();
            rc = vfs_stat(path, info);
            linux_vfs_lock_release(vfs_flags);
        }
        if (retain_rc == 0) {
            uint64_t vfs_flags =
                linux_vfs_lock_acquire();
            (void)vfs_closedir(directory);
            linux_vfs_lock_release(vfs_flags);
        }
        return rc == 0 ? 0 : -5;
    }
    if (socket) {
        memset(info, 0, sizeof(*info));
        info->inode = fd + 1U;
        if (socket->local_pipe_end)
            linux_pipe_stat_info(fd, info);
        else
            info->mode = 0140000U | 0777U;
        spin_unlock_irqrestore(&process->lock, process_flags);
        return 0;
    }
    spin_unlock_irqrestore(&process->lock, process_flags);
    return -9;
}

static int linux_aarch64_stat_from_info(const vfs_node_info_t *info,
                                        linux_aarch64_stat_t *stat) {
    if (!info || !stat || info->size > INT64_MAX) return -75;
    memset(stat, 0, sizeof(*stat));
    stat->st_ino = info->inode;
    stat->st_nlink = (info->flags & VFS_NODE_DIRECTORY) ? 2U : 1U;
    stat->st_mode = info->mode ? info->mode
        : (info->flags & VFS_NODE_DIRECTORY) ? 0040000U | 0755U
                                             : 0100000U | 0644U;
    if (info->rdev)
        stat->st_rdev = info->rdev;
    else if ((info->flags & VFS_NODE_CHARACTER) && info->inode == 3)
        stat->st_rdev = LINUX_UDMABUF_RDEV;
    stat->st_size = (int64_t)info->size;
    stat->st_blksize = PAGE_SIZE;
    stat->st_blocks = (int64_t)((info->size + 511U) / 512U);
    stat->st_atime.tv_sec = (int64_t)info->atime;
    stat->st_mtime.tv_sec = (int64_t)info->mtime;
    stat->st_ctime.tv_sec = (int64_t)info->ctime;
    return 0;
}

/* MAP_PRIVATE receives a point-in-time copy in owned user frames. The process
 * lock protects the fd while the shared file cursor is moved and restored. */
static int linux_aarch64_mmap_snapshot(thread_linux_process_t *process,
                                       uint64_t fd, uint64_t offset,
                                       uint64_t length,
                                       const uint64_t *frames,
                                       uint64_t page_count) {
    if (!process || fd >= THREAD_LINUX_FD_LIMIT ||
        !(process->vfs_rights & THREAD_LINUX_VFS_READ)) return -13;
    uint64_t process_flags = spin_lock_irqsave(&process->lock);
    vfs_file_t *file = process->fds[fd];
    if (!file) {
        spin_unlock_irqrestore(&process->lock, process_flags);
        return -9;
    }
    if ((process->fd_open_flags[fd] & 3U) == LINUX_AARCH64_O_WRONLY) {
        spin_unlock_irqrestore(&process->lock, process_flags);
        return -9;
    }
    if (vfs_file_retain(file) != 0) {
        spin_unlock_irqrestore(&process->lock, process_flags);
        return -5;
    }
    spin_unlock_irqrestore(&process->lock, process_flags);

    uint64_t vfs_flags = linux_vfs_lock_acquire();
    vfs_node_info_t info;
    uint64_t saved_position = vfs_tell(file);
    int rc = 0;
    if (saved_position == UINT64_MAX || vfs_fstat(file, &info) != 0 ||
        offset > info.size || vfs_seek(file, offset) != 0) {
        rc = -22;
    } else {
        uint64_t remaining = info.size - offset;
        if (remaining > length) remaining = length;
        uint64_t copied = 0;
        for (uint64_t i = 0; i < page_count; ++i) {
            uint8_t *page = (uint8_t *)pmm_phys_to_virt(frames[i]);
            memset(page, 0, PAGE_SIZE);
            size_t wanted = remaining - copied > PAGE_SIZE
                ? PAGE_SIZE : (size_t)(remaining - copied);
            size_t received = 0;
            if (wanted && (vfs_read(file, page, wanted, &received) != 0 ||
                           received != wanted)) {
                rc = -5;
                break;
            }
            copied += received;
        }
    }
    if (saved_position != UINT64_MAX && vfs_seek(file, saved_position) != 0)
        rc = -5;
    linux_vfs_lock_release(vfs_flags);
    linux_aarch64_file_release(file);
    return rc;
}

static int linux_aarch64_mmap_busy_begin(
    thread_linux_process_t *process) {
    if (!process) return -1;
    for (;;) {
        uint64_t flags = spin_lock_irqsave(&process->mmap_lock);
        if (!process->mmap_busy) {
            process->mmap_busy = 1;
            spin_unlock_irqrestore(&process->mmap_lock, flags);
            return 0;
        }
        spin_unlock_irqrestore(&process->mmap_lock, flags);
        /* mmap/brk are process-wide Linux operations. A sibling thread doing
         * VFS-backed mapping work must not turn ordinary allocator contention
         * into EAGAIN (mlibc treats failed anonymous allocation as fatal). */
        sched_sleep_ticks(1);
    }
}

static void linux_mmap_busy_clear(thread_linux_process_t *process) {
    uint64_t flags = spin_lock_irqsave(&process->mmap_lock);
    process->mmap_busy = 0;
    spin_unlock_irqrestore(&process->mmap_lock, flags);
}

/* A relocation can fail while another mapping operation owns mmap_busy. The
 * temporary destination is disjoint and already present in the interval
 * table, so discard only that exact mapping under the table lock instead of
 * routing cleanup through munmap, which would reject the active lease. */
static int linux_aarch64_mmap_discard(thread_t *thread, uint64_t address,
                                      uint64_t pages) {
    if (!thread || !thread->linux_process || !pages) return -1;
    thread_linux_process_t *process = thread->linux_process;
    uint64_t flags = spin_lock_irqsave(&process->mmap_lock);
    int private_unmap = linux_mmap_unmap_private(thread, address, pages);
    if (private_unmap) {
        spin_unlock_irqrestore(&process->mmap_lock, flags);
        return private_unmap > 0 ? 0 : -1;
    }
    for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
        thread_linux_mmap_region_t *region = &process->mmaps[i];
        if (region->address != address || region->pages != pages) continue;
        if (vmm_unmap_user_owned_pages(thread->pml4, address, pages) != 0)
            kpanic("AArch64 temporary mmap discard lost page-table range");
        if (!process->mmap_count || process->mmap_pages < pages)
            kpanic("AArch64 temporary mmap discard accounting underflow");
        memset(region, 0, sizeof(*region));
        --process->mmap_count;
        process->mmap_pages -= pages;
        ++process->mmap_generation;
        spin_unlock_irqrestore(&process->mmap_lock, flags);
        return 0;
    }
    spin_unlock_irqrestore(&process->mmap_lock, flags);
    return -1;
}

static int linux_aarch64_duplicate_fd(thread_t *thread, uint32_t source,
                                      uint32_t target, int exact,
                                      int close_on_exec) {
    if (!thread || !thread->linux_process ||
        source >= THREAD_LINUX_FD_LIMIT) return -9;
    thread_linux_process_t *process = thread->linux_process;
    uint64_t flags = spin_lock_irqsave(&process->lock);
    if (!linux_fd_in_use(process, source)) {
        spin_unlock_irqrestore(&process->lock, flags);
        return -9;
    }
    if (exact) {
        if (target >= THREAD_LINUX_FD_LIMIT) {
            spin_unlock_irqrestore(&process->lock, flags);
            return -9;
        }
        if (target == source) {
            spin_unlock_irqrestore(&process->lock, flags);
            return (int)target;
        }
    } else {
        if (target < 3) target = 3;
        while (target < THREAD_LINUX_FD_LIMIT &&
               linux_fd_in_use(process, target)) ++target;
        if (target == THREAD_LINUX_FD_LIMIT) {
            spin_unlock_irqrestore(&process->lock, flags);
            return -24;
        }
    }

    int retain_rc = 0;
    if (process->fds[source] || process->dir_fds[source]) {
        if (process->fds[source])
            retain_rc = vfs_file_retain(process->fds[source]);
        else
            retain_rc = vfs_dir_retain(process->dir_fds[source]);
    } else if (process->sockets[source]) {
        retain_rc = linux_socket_reference_add(process->sockets[source]);
    } else if (process->eventfds[source]) {
        retain_rc = linux_eventfd_retain(process->eventfds[source]);
    } else {
        retain_rc = linux_epoll_retain(process->epolls[source]);
    }
    if (retain_rc != 0) {
        spin_unlock_irqrestore(&process->lock, flags);
        return -5;
    }

    vfs_file_t *old_file = NULL;
    vfs_dir_t *old_dir = NULL;
    thread_linux_socket_t *old_socket = NULL;
    thread_linux_epoll_t *old_epoll = NULL;
    thread_linux_eventfd_t *old_eventfd = NULL;
    int close_old_socket = 0;
    int free_old_epoll = 0;
    int free_old_eventfd = 0;
    if (exact) {
        old_file = process->fds[target];
        old_dir = process->dir_fds[target];
        old_socket = process->sockets[target];
        old_epoll = process->epolls[target];
        old_eventfd = process->eventfds[target];
        if (old_socket) {
            linux_epoll_forget_socket_locked(process, target, old_socket);
            close_old_socket = linux_socket_reference_drop(old_socket);
        }
        if (old_epoll) free_old_epoll = linux_epoll_drop(old_epoll);
        if (old_eventfd) {
            linux_epoll_forget_eventfd_locked(process, target, old_eventfd);
            free_old_eventfd = linux_eventfd_drop(old_eventfd);
        }
    }
    if (old_file) linux_record_close(process, old_file);
    process->fds[target] = process->fds[source];
    process->dir_fds[target] = process->dir_fds[source];
    process->sockets[target] = process->sockets[source];
    process->epolls[target] = process->epolls[source];
    process->eventfds[target] = process->eventfds[source];
    process->fd_open_flags[target] = process->fd_open_flags[source];
    process->fd_flags[target] = close_on_exec
        ? LINUX_AARCH64_FD_CLOEXEC : 0;
    if (target < 3)
        process->stdio_open_mask |= (uint8_t)(1U << target);
    spin_unlock_irqrestore(&process->lock, flags);

    if (old_file || old_dir) {
        uint64_t vfs_flags = linux_vfs_lock_acquire();
        if (old_file) (void)vfs_close(old_file);
        else (void)vfs_closedir(old_dir);
        linux_vfs_lock_release(vfs_flags);
    }
    if (old_socket && close_old_socket) {
        if (old_socket->backend == LINUX_LOCAL_SOCKET_BACKEND)
            linux_local_socket_close(old_socket);
        else {
            (void)lwip_close(old_socket->lwip_fd);
            kfree(old_socket);
        }
    }
    if (old_epoll && free_old_epoll) kfree(old_epoll);
    if (old_eventfd && free_old_eventfd) kfree(old_eventfd);
    return (int)target;
}

static int linux_aarch64_local_socket_install(thread_t *thread,
                                               thread_linux_socket_t *socket,
                                               uint8_t descriptor_flags) {
    if (!thread || !thread->linux_process || !socket) return -9;
    thread_linux_process_t *process = thread->linux_process;
    uint64_t flags = spin_lock_irqsave(&process->lock);
    uint32_t fd = 3;
    while (fd < THREAD_LINUX_FD_LIMIT && linux_fd_in_use(process, fd)) ++fd;
    if (fd < THREAD_LINUX_FD_LIMIT) {
        process->sockets[fd] = socket;
        process->fd_open_flags[fd] = 0;
        process->fd_flags[fd] = descriptor_flags;
    }
    spin_unlock_irqrestore(&process->lock, flags);
    return fd < THREAD_LINUX_FD_LIMIT ? (int)fd : -24;
}

static int linux_aarch64_local_socketpair_install(thread_t *thread,
                                                  uint32_t type,
                                                  uint64_t user_fds,
                                                  int pipe_mode) {
    if (!thread || !thread->linux_process) return -9;
    thread_linux_socket_t *ends[2] = {0};
    for (uint32_t i = 0; i < 2; ++i) {
        ends[i] = kmalloc(sizeof(*ends[i]));
        if (!ends[i]) {
            if (i) {
                kfree(ends[0]->local_buffer);
                kfree(ends[0]);
            }
            return -12;
        }
        memset(ends[i], 0, sizeof(*ends[i]));
        ends[i]->local_buffer = kmalloc(LINUX_LOCAL_SOCKET_BUFFER_SIZE);
        if (!ends[i]->local_buffer) {
            kfree(ends[i]);
            if (i) {
                kfree(ends[0]->local_buffer);
                kfree(ends[0]);
            }
            return -12;
        }
        if (sys_sem_new(&ends[i]->local_rx_sem, 0) != 0 ||
            sys_sem_new(&ends[i]->local_space_sem, 0) != 0) {
            linux_local_socket_close(ends[i]);
            if (i) linux_local_socket_close(ends[0]);
            return -12;
        }
        ends[i]->lwip_fd = -1;
        ends[i]->refs = 1;
        ends[i]->backend = LINUX_LOCAL_SOCKET_BACKEND;
        ends[i]->local_pipe_end = pipe_mode ? (uint8_t)(i + 1U) : 0;
        ends[i]->local_nonblocking =
            (type & LINUX_AARCH64_SOCK_NONBLOCK) != 0;
    }
    uint64_t local_flags = spin_lock_irqsave(&linux_local_socket_lock);
    int32_t peer_pid = linux_local_process_id(thread);
    ends[0]->local_creator_pid = peer_pid;
    ends[1]->local_creator_pid = peer_pid;
    ends[0]->local_peer_pid = peer_pid;
    ends[1]->local_peer_pid = peer_pid;
    ends[0]->local_peer = ends[1];
    ends[1]->local_peer = ends[0];
    spin_unlock_irqrestore(&linux_local_socket_lock, local_flags);

    uint32_t descriptors[2] = {0};
    thread_linux_process_t *process = thread->linux_process;
    uint64_t flags = spin_lock_irqsave(&process->lock);
    for (uint32_t fd = 3; fd < THREAD_LINUX_FD_LIMIT; ++fd) {
        if (linux_fd_in_use(process, fd)) continue;
        if (!descriptors[0]) descriptors[0] = fd;
        else { descriptors[1] = fd; break; }
    }
    if (descriptors[1]) {
        for (uint32_t i = 0; i < 2; ++i) {
            process->sockets[descriptors[i]] = ends[i];
            process->fd_open_flags[descriptors[i]] = 0;
            process->fd_flags[descriptors[i]] =
                (type & LINUX_AARCH64_SOCK_CLOEXEC)
                    ? LINUX_AARCH64_FD_CLOEXEC : 0;
        }
    }
    spin_unlock_irqrestore(&process->lock, flags);
    if (!descriptors[1]) {
        linux_local_socket_close(ends[0]);
        linux_local_socket_close(ends[1]);
        return -24;
    }
    if (copy_to_user(thread, user_fds, descriptors, sizeof(descriptors))) {
        flags = spin_lock_irqsave(&process->lock);
        for (uint32_t i = 0; i < 2; ++i) {
            uint32_t fd = descriptors[i];
            if (process->sockets[fd] == ends[i]) {
                process->sockets[fd] = NULL;
                process->fd_flags[fd] = 0;
            }
        }
        spin_unlock_irqrestore(&process->lock, flags);
        linux_local_socket_close(ends[0]);
        linux_local_socket_close(ends[1]);
        return -14;
    }
    return 0;
}

/* Linux 64-bit msghdr and iovec layouts are shared by x86-64 and AArch64. */
static uint64_t linux_socket_message(thread_t *t, uint64_t fd,
                                     uint64_t user_header,
                                     uint64_t message_flags,
                                     int receiving);

static uint64_t linux_socket_message_traced(thread_t *t, uint64_t fd,
                                            uint64_t header, uint64_t flags,
                                            int receiving);

static uint64_t linux_aarch64_syscall_dispatch(thread_t *t, uint64_t number,
                                               uint64_t a1, uint64_t a2,
                                               uint64_t a3, uint64_t a4,
                                               uint64_t a5, uint64_t a6) {
    enum { LINUX_A64_EPERM = 1, LINUX_A64_ESRCH = 3,
           LINUX_A64_EBADF = 9, LINUX_A64_EFAULT = 14,
           LINUX_A64_EACCES = 13, LINUX_A64_EIO = 5,
           LINUX_A64_ENOTTY = 25, LINUX_A64_ENOTSOCK = 88,
           LINUX_A64_ESPIPE = 29,
           LINUX_A64_EINVAL = 22, LINUX_A64_ECHILD = 10,
           LINUX_A64_ENOSYS = 38,
           LINUX_A64_EAGAIN = 11,
           LINUX_A64_ENOMEM = 12,
           LINUX_A64_IOV_MAX = 32,
           LINUX_A64_FILE_IO_MAX = 64 * 1024,
           LINUX_A64_WRITE_MAX = 64 * 1024, LINUX_A64_COPY_CHUNK = 256 };
    uint64_t ipc_result;
    if (linux_os_ipc_syscall(t, number, a1, a2, a3, &ipc_result))
        return ipc_result;
    switch (number) {
    case OS_LINUX_SYS_SESSION_CREDENTIAL:
        return linux_session_credential_syscall(t, a1, a2, a3);
    case OS_LINUX_SYS_USER_ACCOUNT:
        return linux_user_account_syscall(t, a1, a2, a3);
    case OS_LINUX_SYS_SYSTEM_BOOT:
        return linux_system_boot_syscall(t, a1, a2, a3);
    case OS_LINUX_SYS_SYSTEM_POWER:
        return linux_system_power_syscall(t, a1, a2, a3);
    case LINUX_AARCH64_SYS_PRCTL:
        return linux_prctl_common(t, a1, a2, a3, a4, a5,
                                  copy_from_user, copy_to_user);
    case LINUX_AARCH64_SYS_PIPE2: {
        uint32_t allowed = LINUX_AARCH64_O_NONBLOCK |
                           LINUX_AARCH64_O_CLOEXEC;
        if (a2 > UINT32_MAX || (a2 & ~allowed))
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        if (!a1 || !user_range(t, a1, 2U * sizeof(uint32_t), 1))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        return (uint64_t)(int64_t)linux_aarch64_local_socketpair_install(
            t, (uint32_t)a2, a1, 1);
    }
    case LINUX_AARCH64_SYS_EVENTFD2:
        return (uint64_t)(int64_t)linux_eventfd_create(
            t, (uint32_t)a1, (uint32_t)a2);
    case LINUX_AARCH64_SYS_SIGNALFD4:
        if (a4 > UINT32_MAX)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        return (uint64_t)(int64_t)linux_signalfd4(
            t, a1, a2, a3, (uint32_t)a4);
    case LINUX_AARCH64_SYS_KILL:
        if (a2 > LINUX_SIGNAL_MAX)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        return (uint64_t)(int64_t)linux_signal_queue(
            t, (int64_t)a1, (uint32_t)a2, 0);
    case LINUX_AARCH64_SYS_TGKILL:
        if (a3 > LINUX_SIGNAL_MAX)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        return (uint64_t)(int64_t)linux_tgkill_self(
            t, (int64_t)a1, (int64_t)a2, (uint32_t)a3);
    case LINUX_AARCH64_SYS_RT_SIGPROCMASK:
        return (uint64_t)(int64_t)linux_rt_sigprocmask(
            t, a1, a2, a3, a4);
    case LINUX_AARCH64_SYS_TIMERFD_CREATE:
        return (uint64_t)(int64_t)linux_timerfd_create(
            t, (int32_t)a1, (uint32_t)a2);
    case LINUX_AARCH64_SYS_TIMERFD_SETTIME:
        return (uint64_t)linux_timerfd_settime(t, a1, (uint32_t)a2, a3, a4);
    case LINUX_AARCH64_SYS_TIMERFD_GETTIME:
        return (uint64_t)linux_timerfd_gettime(t, a1, a2);
    case LINUX_AARCH64_SYS_WAIT4: {
        int64_t pid = (int64_t)a1;
        const uint32_t supported = 1U | 2U | 8U | 0x20000000U |
                                   0x40000000U | 0x80000000U;
        if (pid < INT32_MIN || pid > INT32_MAX || (a3 & ~supported))
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        /* This personality can create pthreads, but has no child-process
         * model yet, so every valid wait request has no eligible child. */
        return (uint64_t)(int64_t)-LINUX_A64_ECHILD;
    }
    case LINUX_AARCH64_SYS_WAITID: {
        const uint32_t supported = 1U | 2U | 4U | 8U | 0x01000000U;
        if (a1 > 2 || (a4 & ~supported) || !(a4 & (2U | 4U | 8U)))
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        return (uint64_t)(int64_t)-LINUX_A64_ECHILD;
    }
    case OS_LINUX_SYS_SYSTEM_INFO: {
        if (!t || !t->linux_process)
            return (uint64_t)(int64_t)-LINUX_A64_EPERM;
        if (a2 < sizeof(uint32_t) * 2U)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        os_linux_system_info_t info;
        if (linux_system_info_snapshot(&info) != 0)
            return (uint64_t)(int64_t)-LINUX_EOVERFLOW;
        size_t bytes = a2 < sizeof(info) ? (size_t)a2 : sizeof(info);
        return copy_to_user(t, a1, &info, bytes) == 0
            ? sizeof(info) : (uint64_t)(int64_t)-LINUX_A64_EFAULT;
    }
    case OS_LINUX_SYS_INPUT_READ: {
        if (!t || !t->linux_process)
            return (uint64_t)(int64_t)-LINUX_A64_EPERM;
        thread_linux_process_t *process = t->linux_process;
        uint64_t flags = linux_display_process_lock(process);
        int allowed = process->input_allowed;
        linux_display_process_unlock(process, flags);
        if (!allowed)
            return (uint64_t)(int64_t)-LINUX_A64_EPERM;
        if (!a1 || a2 > 32U)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        os_linux_input_event_t events[32];
        size_t count = keyboard_read_events(events, (size_t)a2);
        if (count && copy_to_user(t, a1, events,
                                  count * sizeof(events[0])) != 0)
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        return count;
    }
    case OS_LINUX_SYS_DISPLAY_INFO:
    case OS_LINUX_SYS_DISPLAY_MAP:
    case OS_LINUX_SYS_DISPLAY_UNMAP:
    case OS_LINUX_SYS_DISPLAY_PRESENT_RECT:
    case OS_LINUX_SYS_DISPLAY_PRESENT: {
        if (!t || !t->linux_process)
            return (uint64_t)(int64_t)-1; /* EPERM */
        thread_linux_process_t *process = t->linux_process;
        uint64_t flags = linux_display_process_lock(process);
        if (!process->display_allowed) {
            linux_display_process_unlock(process, flags);
            return (uint64_t)(int64_t)-1; /* EPERM */
        }
        const framebuffer_surface_t *surface = framebuffer_get_surface();
        memobj_t *mo = framebuffer_get_memobj();
        if (!surface) {
            linux_display_process_unlock(process, flags);
            return (uint64_t)(int64_t)-19;
        }
        if (number == OS_LINUX_SYS_DISPLAY_PRESENT ||
            number == OS_LINUX_SYS_DISPLAY_PRESENT_RECT) {
            linux_display_process_unlock(process, flags);
            int error = number == OS_LINUX_SYS_DISPLAY_PRESENT_RECT
                ? linux_display_present_rect_user(t, a1, a2, a3, a4, a5, a6)
                : linux_display_present_user(t, a1, a2, a3, a4);
            return error ? (uint64_t)(int64_t)-error : 0;
        }
        if (number == OS_LINUX_SYS_DISPLAY_INFO) {
            os_linux_display_info_t info = {
                .size = sizeof(info), .width = surface->width,
                .height = surface->height,
                .pitch_bytes = surface->pitch_pixels * sizeof(uint32_t),
                .mapping_pages = mo ? surface->mapping_pages : 0,
                .mapping_offset = mo ? surface->mapping_offset : 0,
                .mapping_base = OS_LINUX_DISPLAY_MAP_BASE,
                .red_mask = surface->red_mask,
                .green_mask = surface->green_mask,
                .blue_mask = surface->blue_mask,
            };
            int copied = copy_to_user(t, a1, &info, sizeof(info));
            linux_display_process_unlock(process, flags);
            return copied == 0 ? 0 : (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        }
        if (number == OS_LINUX_SYS_DISPLAY_MAP) {
            if (!mo) {
                linux_display_process_unlock(process, flags);
                return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
            }
            if (__atomic_load_n(&process->display_mapped,
                                __ATOMIC_ACQUIRE)) {
                linux_display_process_unlock(process, flags);
                return (uint64_t)(int64_t)-16;
            }
            sched_lock();
            int rc = memobj_map_framebuffer_user(
                process->pml4, mo, OS_LINUX_DISPLAY_MAP_BASE, process);
            if (rc == 0) {
                __atomic_store_n(&process->display_mapped, 1U,
                                 __ATOMIC_RELEASE);
                __atomic_store_n(&process->display_mapping_base,
                                 OS_LINUX_DISPLAY_MAP_BASE,
                                 __ATOMIC_RELEASE);
            }
            sched_unlock();
            linux_display_process_unlock(process, flags);
            return rc == 0 ? 0 : (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        }
        if (!__atomic_load_n(&process->display_mapped, __ATOMIC_ACQUIRE)) {
            linux_display_process_unlock(process, flags);
            return 0;
        }
        uint64_t display_base = __atomic_load_n(
            &process->display_mapping_base, __ATOMIC_ACQUIRE);
        if (!mo || display_base != OS_LINUX_DISPLAY_MAP_BASE) {
            linux_display_process_unlock(process, flags);
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        }
        sched_lock();
        int rc = memobj_unmap_framebuffer_user(
            process->pml4, mo, display_base);
        if (rc == 0) {
            __atomic_store_n(&process->display_mapped, 0U,
                             __ATOMIC_RELEASE);
            __atomic_store_n(&process->display_mapping_base, 0U,
                             __ATOMIC_RELEASE);
        }
        sched_unlock();
        linux_display_process_unlock(process, flags);
        return rc == 0 ? 0 : (uint64_t)(int64_t)-LINUX_A64_EINVAL;
    }
    case LINUX_AARCH64_SYS_EXECVE:
        return linux_aarch64_execve(t, a1, a2, a3);
    case LINUX_AARCH64_SYS_IOCTL:
        return (uint64_t)(int64_t)linux_device_ioctl(t, a1, a2, a3);
    case LINUX_AARCH64_SYS_MLOCK:
    case LINUX_AARCH64_SYS_MUNLOCK:
        return (uint64_t)(int64_t)linux_memory_lock(
            t, a1, a2, number == LINUX_AARCH64_SYS_MUNLOCK);
    case LINUX_AARCH64_SYS_SOCKETPAIR: {
        if (a1 != 1) return (uint64_t)(int64_t)-97; /* EAFNOSUPPORT */
        uint32_t type = (uint32_t)a2;
        uint32_t allowed = SOCK_STREAM | LINUX_AARCH64_SOCK_NONBLOCK |
                           LINUX_AARCH64_SOCK_CLOEXEC;
        if (a2 > UINT32_MAX || a3 || (type & ~allowed) ||
            (type & ~(LINUX_AARCH64_SOCK_NONBLOCK |
                      LINUX_AARCH64_SOCK_CLOEXEC)) != SOCK_STREAM)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        if (!a4 || !user_range(t, a4, 2U * sizeof(uint32_t), 1))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        return (uint64_t)(int64_t)linux_aarch64_local_socketpair_install(
            t, type, a4, 0);
    }
    case LINUX_AARCH64_SYS_SOCKET: {
        /* IPv4 stream/datagram sockets with standard TCP/UDP protocol IDs and
         * Linux close-on-exec/nonblocking type flags. */
        if (!t || !t->linux_process)
            return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        if (a1 == 1) {
            uint32_t local_type = (uint32_t)a2;
            uint32_t local_flags = local_type &
                (LINUX_AARCH64_SOCK_CLOEXEC | LINUX_AARCH64_SOCK_NONBLOCK);
            local_type &= ~(LINUX_AARCH64_SOCK_CLOEXEC |
                            LINUX_AARCH64_SOCK_NONBLOCK);
            if (a2 > UINT32_MAX || a3 || local_type != SOCK_STREAM)
                return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
            thread_linux_socket_t *local = linux_local_socket_create(
                t,
                (local_flags & LINUX_AARCH64_SOCK_NONBLOCK) != 0);
            if (!local) return (uint64_t)(int64_t)-LINUX_A64_ENOMEM;
            int fd = linux_aarch64_local_socket_install(
                t, local, (local_flags & LINUX_AARCH64_SOCK_CLOEXEC)
                    ? LINUX_AARCH64_FD_CLOEXEC : 0);
            if (fd < 0) linux_local_socket_close(local);
            return (uint64_t)(int64_t)fd;
        }
        if (a1 != AF_INET)
            return (uint64_t)(int64_t)-97; /* EAFNOSUPPORT */
        if (!(t->linux_process->network_rights &
              (THREAD_LINUX_NETWORK_CONNECT |
               THREAD_LINUX_NETWORK_LISTEN)))
            return (uint64_t)(int64_t)-LINUX_ERRNO_EACCES;
        if (a2 > UINT32_MAX || a3 > INT32_MAX)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        uint32_t type = (uint32_t)a2;
        uint32_t socket_flags = type & (LINUX_AARCH64_SOCK_CLOEXEC |
                                         LINUX_AARCH64_SOCK_NONBLOCK);
        type &= ~(LINUX_AARCH64_SOCK_CLOEXEC |
                  LINUX_AARCH64_SOCK_NONBLOCK);
        if (type != SOCK_STREAM && type != SOCK_DGRAM)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        if (a3 != 0 &&
            !((type == SOCK_STREAM && a3 == IPPROTO_TCP) ||
              (type == SOCK_DGRAM && a3 == IPPROTO_UDP)))
            return (uint64_t)(int64_t)-93; /* EPROTONOSUPPORT */
        int lwip_fd = lwip_socket((int)a1, (int)type, (int)a3);
        if (lwip_fd < 0) {
            int error = *lwip_errno_location();
            return (uint64_t)(int64_t)-(error > 0 ? error : LINUX_A64_EIO);
        }
        if ((socket_flags & LINUX_AARCH64_SOCK_NONBLOCK) &&
            lwip_fcntl(lwip_fd, F_SETFL, O_NONBLOCK) != 0) {
            int error = *lwip_errno_location();
            (void)lwip_close(lwip_fd);
            return (uint64_t)(int64_t)-(error > 0 ? error : LINUX_A64_EIO);
        }
        thread_linux_socket_t *socket = kmalloc(sizeof(*socket));
        if (!socket) {
            (void)lwip_close(lwip_fd);
            return (uint64_t)(int64_t)-LINUX_A64_ENOMEM;
        }
        memset(socket, 0, sizeof(*socket));
        socket->lwip_fd = lwip_fd;
        socket->refs = 1;
        socket->close_next = NULL;
        thread_linux_process_t *process = t->linux_process;
        uint64_t lock_flags = spin_lock_irqsave(&process->lock);
        uint32_t fd = 3;
        while (fd < THREAD_LINUX_FD_LIMIT && linux_fd_in_use(process, fd))
            ++fd;
        if (fd < THREAD_LINUX_FD_LIMIT) {
            process->sockets[fd] = socket;
            process->fd_open_flags[fd] = 0;
            process->fd_flags[fd] =
                (socket_flags & LINUX_AARCH64_SOCK_CLOEXEC)
                    ? LINUX_AARCH64_FD_CLOEXEC : 0;
        }
        spin_unlock_irqrestore(&process->lock, lock_flags);
        if (fd == THREAD_LINUX_FD_LIMIT) {
            (void)lwip_close(lwip_fd);
            kfree(socket);
            return (uint64_t)(int64_t)-24;
        }
        return fd;
    }
    case LINUX_AARCH64_SYS_BIND:
    case LINUX_AARCH64_SYS_CONNECT: {
        if (a3 < sizeof(uint16_t) || a3 > 128 ||
            !user_range(t, a2, a3, 0))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        uint8_t raw_address[128];
        if (copy_from_user(t, a2, raw_address, a3) != 0)
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        uint16_t family;
        memcpy(&family, raw_address, sizeof(family));
        thread_linux_socket_t *socket =
            linux_aarch64_socket_acquire(t, a1);
        if (!socket) return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        if (socket->local_pipe_end) {
            linux_aarch64_socket_release(t->linux_process, socket);
            return (uint64_t)(int64_t)-LINUX_A64_ENOTSOCK;
        }
        if (family == 1) {
            int rc = number == LINUX_AARCH64_SYS_BIND
                ? linux_local_socket_bind_name(socket, t, raw_address, a3)
                : linux_local_socket_connect(t, socket, raw_address, a3);
            linux_aarch64_socket_release(t->linux_process, socket);
            return (uint64_t)(int64_t)rc;
        }
        if (family != AF_INET) {
            linux_aarch64_socket_release(t->linux_process, socket);
            return (uint64_t)(int64_t)-97;
        }
        if (number == LINUX_AARCH64_SYS_CONNECT &&
            !(t->linux_process->network_rights &
              THREAD_LINUX_NETWORK_CONNECT)) {
            linux_aarch64_socket_release(t->linux_process, socket);
            return (uint64_t)(int64_t)-LINUX_ERRNO_EACCES;
        }
        if (number == LINUX_AARCH64_SYS_BIND &&
            !(t->linux_process->network_rights &
              (THREAD_LINUX_NETWORK_CONNECT |
               THREAD_LINUX_NETWORK_LISTEN))) {
            linux_aarch64_socket_release(t->linux_process, socket);
            return (uint64_t)(int64_t)-LINUX_ERRNO_EACCES;
        }
        struct sockaddr_in address;
        int address_rc = linux_aarch64_sockaddr_to_lwip(
            raw_address, (uint32_t)a3, &address);
        if (address_rc) {
            linux_aarch64_socket_release(t->linux_process, socket);
            return (uint64_t)(int64_t)address_rc;
        }
        if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND) {
            linux_aarch64_socket_release(t->linux_process, socket);
            return (uint64_t)(int64_t)-97;
        }
        int rc = number == LINUX_AARCH64_SYS_BIND
            ? lwip_bind(socket->lwip_fd, (struct sockaddr *)&address,
                        sizeof(address))
            : lwip_connect(socket->lwip_fd, (struct sockaddr *)&address,
                           sizeof(address));
        int error = rc < 0 ? *lwip_errno_location() : 0;
        linux_aarch64_socket_release(t->linux_process, socket);
        return (uint64_t)(int64_t)(rc < 0 ? -(error > 0 ? error : 5) : 0);
    }
    case LINUX_AARCH64_SYS_LISTEN: {
        if (a2 > INT32_MAX)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        thread_linux_socket_t *socket =
            linux_aarch64_socket_acquire(t, a1);
        if (!socket) return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        if (socket->local_pipe_end) {
            linux_aarch64_socket_release(t->linux_process, socket);
            return (uint64_t)(int64_t)-LINUX_A64_ENOTSOCK;
        }
        if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND) {
            int rc = linux_local_socket_listen(socket, (int)a2);
            linux_aarch64_socket_release(t->linux_process, socket);
            return (uint64_t)(int64_t)rc;
        }
        if (!(t->linux_process->network_rights &
              THREAD_LINUX_NETWORK_LISTEN)) {
            linux_aarch64_socket_release(t->linux_process, socket);
            return (uint64_t)(int64_t)-LINUX_ERRNO_EACCES;
        }
        int rc = lwip_listen(socket->lwip_fd, (int)a2);
        int error = rc < 0 ? *lwip_errno_location() : 0;
        linux_aarch64_socket_release(t->linux_process, socket);
        return (uint64_t)(int64_t)(rc < 0 ? -(error > 0 ? error : 5) : 0);
    }
    case LINUX_AARCH64_SYS_GETSOCKNAME:
    case LINUX_AARCH64_SYS_GETPEERNAME: {
        if (!a2 || !a3 || !user_range(t, a3, sizeof(uint32_t), 1))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        uint32_t capacity = 0;
        if (copy_from_user(t, a3, &capacity, sizeof(capacity)) ||
            capacity > 128 || (capacity && !user_range(t, a2, capacity, 1)))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        struct sockaddr_storage address;
        memset(&address, 0, sizeof(address));
        socklen_t length = sizeof(address);
        thread_linux_socket_t *socket =
            linux_aarch64_socket_acquire(t, a1);
        if (!socket) return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        if (socket->local_pipe_end) {
            linux_aarch64_socket_release(t->linux_process, socket);
            return (uint64_t)(int64_t)-LINUX_A64_ENOTSOCK;
        }
        if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND) {
            uint8_t local_address[110];
            uint32_t local_length = 0;
            int local_rc = linux_local_socket_getname(
                socket, number == LINUX_AARCH64_SYS_GETPEERNAME,
                local_address, &local_length);
            linux_aarch64_socket_release(t->linux_process, socket);
            if (local_rc) return (uint64_t)(int64_t)local_rc;
            uint32_t copied = capacity < local_length
                ? capacity : local_length;
            if ((copied && copy_to_user(t, a2, local_address, copied)) ||
                copy_to_user(t, a3, &local_length, sizeof(local_length)))
                return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
            return 0;
        }
        int rc = number == LINUX_AARCH64_SYS_GETSOCKNAME
            ? lwip_getsockname(socket->lwip_fd, (struct sockaddr *)&address,
                               &length)
            : lwip_getpeername(socket->lwip_fd, (struct sockaddr *)&address,
                               &length);
        int error = rc < 0 ? *lwip_errno_location() : 0;
        linux_aarch64_socket_release(t->linux_process, socket);
        if (rc < 0)
            return (uint64_t)(int64_t)-(error > 0 ? error : LINUX_A64_EIO);
        struct sockaddr_in *ipv4 = (struct sockaddr_in *)&address;
        if (length < sizeof(*ipv4) || ipv4->sin_family != AF_INET)
            return (uint64_t)(int64_t)-97;
        linux_aarch64_sockaddr_in_t linux_address;
        memset(&linux_address, 0, sizeof(linux_address));
        linux_address.family = AF_INET;
        memcpy(&linux_address.port, &ipv4->sin_port,
               sizeof(linux_address.port));
        memcpy(&linux_address.address, &ipv4->sin_addr,
               sizeof(linux_address.address));
        uint32_t copy_length = capacity < sizeof(linux_address)
            ? capacity : (uint32_t)sizeof(linux_address);
        uint32_t result_length = sizeof(linux_address);
        if ((copy_length && copy_to_user(t, a2, &linux_address, copy_length)) ||
            copy_to_user(t, a3, &result_length, sizeof(result_length)))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        return 0;
    }
    case LINUX_AARCH64_SYS_SHUTDOWN: {
        if (a2 > 2) return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        thread_linux_socket_t *socket =
            linux_aarch64_socket_acquire(t, a1);
        if (!socket) return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        if (socket->local_pipe_end) {
            linux_aarch64_socket_release(t->linux_process, socket);
            return (uint64_t)(int64_t)-LINUX_A64_ENOTSOCK;
        }
        int rc = lwip_shutdown(socket->lwip_fd, (int)a2);
        int error = rc < 0 ? *lwip_errno_location() : 0;
        linux_aarch64_socket_release(t->linux_process, socket);
        return (uint64_t)(int64_t)(rc < 0 ? -(error > 0 ? error : 5) : 0);
    }
    case LINUX_AARCH64_SYS_SETSOCKOPT: {
        if (a5 > 128 || (a5 && (!a4 || !user_range(t, a4, a5, 0))))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        uint8_t value[128];
        if (a5 && copy_from_user(t, a4, value, a5))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        int lwip_level, lwip_option;
        if (!linux_socket_option_translate((int)a2, (int)a3,
                                            &lwip_level, &lwip_option))
            return (uint64_t)(int64_t)-LINUX_ENOPROTOOPT;
        thread_linux_socket_t *socket =
            linux_aarch64_socket_acquire(t, a1);
        if (!socket) return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        if (socket->local_pipe_end) {
            linux_aarch64_socket_release(t->linux_process, socket);
            return (uint64_t)(int64_t)-LINUX_A64_ENOTSOCK;
        }
        int rc = lwip_setsockopt(socket->lwip_fd, lwip_level, lwip_option,
                                 a5 ? value : NULL, (socklen_t)a5);
        int error = rc < 0 ? *lwip_errno_location() : 0;
        linux_aarch64_socket_release(t->linux_process, socket);
        return (uint64_t)(int64_t)(rc < 0
            ? -(error > 0 ? error : LINUX_A64_EIO) : 0);
    }
    case LINUX_AARCH64_SYS_GETSOCKOPT: {
        if (!a5 || !user_range(t, a5, sizeof(uint32_t), 1))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        uint32_t capacity = 0;
        if (copy_from_user(t, a5, &capacity, sizeof(capacity)) ||
            capacity > 128 || (capacity &&
                (!a4 || !user_range(t, a4, capacity, 1))))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        uint8_t value[128];
        socklen_t length = capacity;
        thread_linux_socket_t *socket =
            linux_aarch64_socket_acquire(t, a1);
        if (!socket) return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        if (socket->local_pipe_end) {
            linux_aarch64_socket_release(t->linux_process, socket);
            return (uint64_t)(int64_t)-LINUX_A64_ENOTSOCK;
        }
        if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND && a2 == 1 &&
            a3 == 17) { /* SOL_SOCKET/SO_PEERCRED */
            int32_t peer_pid = socket->local_peer_pid;
            linux_aarch64_socket_release(t->linux_process, socket);
            if (peer_pid <= 0)
                return (uint64_t)(int64_t)-LINUX_ENOTCONN;
            struct { int32_t pid; uint32_t uid; uint32_t gid; } credentials = {
                .pid = peer_pid,
                .uid = 0, .gid = 0,
            };
            uint32_t copied = capacity < sizeof(credentials)
                ? capacity : (uint32_t)sizeof(credentials);
            uint32_t result_length = sizeof(credentials);
            if ((copied && copy_to_user(t, a4, &credentials, copied)) ||
                copy_to_user(t, a5, &result_length, sizeof(result_length)))
                return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
            return 0;
        }
        int lwip_level, lwip_option;
        if (!linux_socket_option_translate((int)a2, (int)a3,
                                            &lwip_level, &lwip_option)) {
            linux_aarch64_socket_release(t->linux_process, socket);
            return (uint64_t)(int64_t)-LINUX_ENOPROTOOPT;
        }
        int rc = lwip_getsockopt(socket->lwip_fd, lwip_level, lwip_option,
                                 value, &length);
        int error = rc < 0 ? *lwip_errno_location() : 0;
        linux_aarch64_socket_release(t->linux_process, socket);
        if (rc < 0)
            return (uint64_t)(int64_t)-(error > 0 ? error : LINUX_A64_EIO);
        if (length > sizeof(value))
            return (uint64_t)(int64_t)-75; /* EOVERFLOW */
        uint32_t copied = length < capacity ? length : capacity;
        uint32_t result_length = length;
        if ((copied && copy_to_user(t, a4, value, copied)) ||
            copy_to_user(t, a5, &result_length, sizeof(result_length)))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        return 0;
    }
    case LINUX_AARCH64_SYS_SENDTO:
    case LINUX_AARCH64_SYS_RECVFROM: {
        if (a3 > 64U * 1024U || a2 > UINT64_MAX - a3 ||
            a4 > UINT32_MAX || (a4 & ~LINUX_MSG_NOSIGNAL) != 0)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        int receiving = number == LINUX_AARCH64_SYS_RECVFROM;
        if (a3 && !user_range(t, a2, a3, receiving))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        uint8_t *buffer = a3 ? kmalloc((size_t)a3) : NULL;
        if (a3 && !buffer)
            return (uint64_t)(int64_t)-LINUX_A64_ENOMEM;
        if (!receiving && a3 && copy_from_user(t, a2, buffer, a3) != 0) {
            kfree(buffer);
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        }
        struct sockaddr_in address;
        struct sockaddr_storage received_address;
        memset(&received_address, 0, sizeof(received_address));
        struct sockaddr *address_pointer = NULL;
        socklen_t address_length = 0;
        uint32_t address_capacity = 0;
        if (a5) {
            if (receiving) {
                if (!a6 || !user_range(t, a6, sizeof(uint32_t), 1) ||
                    copy_from_user(t, a6, &address_capacity,
                                   sizeof(address_capacity)) != 0 ||
                    address_capacity > 128 ||
                    (address_capacity &&
                     !user_range(t, a5, address_capacity, 1))) {
                    kfree(buffer);
                    return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
                }
                address_length = sizeof(struct sockaddr_storage);
                address_pointer = (struct sockaddr *)&received_address;
            } else {
                if (a6 > 128 || !user_range(t, a5, a6, 0)) {
                    kfree(buffer);
                    return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
                }
                uint8_t raw_address[128];
                if (copy_from_user(t, a5, raw_address, a6) != 0) {
                    kfree(buffer);
                    return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
                }
                int address_rc = linux_aarch64_sockaddr_to_lwip(
                    raw_address, (uint32_t)a6, &address);
                if (address_rc) {
                    kfree(buffer);
                    return (uint64_t)(int64_t)address_rc;
                }
                address_pointer = (struct sockaddr *)&address;
                address_length = sizeof(address);
            }
        } else if (a6) {
            kfree(buffer);
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        }
        thread_linux_socket_t *socket =
            linux_aarch64_socket_acquire(t, a1);
        if (!socket) {
            kfree(buffer);
            return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        }
        if (socket->local_pipe_end) {
            linux_aarch64_socket_release(t->linux_process, socket);
            kfree(buffer);
            return (uint64_t)(int64_t)-LINUX_A64_ENOTSOCK;
        }
        int local_socket =
            socket->backend == LINUX_LOCAL_SOCKET_BACKEND;
        if (!receiving && !local_socket && a5 &&
            !(t->linux_process->network_rights &
              THREAD_LINUX_NETWORK_CONNECT)) {
            linux_aarch64_socket_release(t->linux_process, socket);
            kfree(buffer);
            return (uint64_t)(int64_t)-LINUX_ERRNO_EACCES;
        }
        int result;
        int error = 0;
        if (local_socket) {
            if (!receiving && address_pointer) {
                result = -106; /* EISCONN */
            } else {
                int64_t local = receiving
                    ? linux_local_socket_read(socket, buffer, (size_t)a3)
                    : linux_local_socket_write(socket, buffer, (size_t)a3);
                result = local < INT32_MIN || local > INT32_MAX
                    ? -LINUX_A64_EIO : (int)local;
                if (result < 0) error = -result;
            }
            if (result < 0 && !error) error = -result;
        } else {
            result = receiving
                ? lwip_recvfrom(socket->lwip_fd, buffer, (size_t)a3,
                                (int)a4, address_pointer,
                                a5 ? &address_length : NULL)
                : lwip_sendto(socket->lwip_fd, buffer, (size_t)a3,
                              (int)a4, address_pointer, address_length);
            if (result < 0) error = *lwip_errno_location();
        }
        linux_aarch64_socket_release(t->linux_process, socket);
        if (result >= 0 && receiving &&
            copy_to_user(t, a2, buffer, (uint32_t)result) != 0)
            result = -LINUX_A64_EFAULT;
        if (result >= 0 && receiving && a5) {
            linux_aarch64_sockaddr_in_t linux_address;
            memset(&linux_address, 0, sizeof(linux_address));
            if (local_socket) {
                uint16_t family = 1; /* unnamed AF_UNIX peer */
                if ((address_capacity && copy_to_user(
                        t, a5, &family,
                        address_capacity < sizeof(family)
                            ? address_capacity : sizeof(family))) ||
                    copy_to_user(t, a6, &(uint32_t){sizeof(family)},
                                 sizeof(uint32_t)))
                    result = -LINUX_A64_EFAULT;
            } else if (address_length < sizeof(struct sockaddr_in) ||
                ((struct sockaddr_in *)&received_address)->sin_family != AF_INET) {
                result = -97;
            } else {
                linux_address.family = AF_INET;
                memcpy(&linux_address.port,
                       &((struct sockaddr_in *)&received_address)->sin_port,
                       sizeof(linux_address.port));
                memcpy(&linux_address.address,
                       &((struct sockaddr_in *)&received_address)->sin_addr,
                       sizeof(linux_address.address));
                if ((address_capacity && copy_to_user(t, a5, &linux_address,
                       address_capacity < sizeof(linux_address)
                           ? address_capacity :
                       (uint32_t)sizeof(linux_address))) ||
                    copy_to_user(t, a6, &(uint32_t){sizeof(linux_address)},
                                 sizeof(uint32_t)))
                    result = -LINUX_A64_EFAULT;
            }
        }
        if (buffer) kfree(buffer);
        return (uint64_t)(int64_t)(result < 0
            ? (result == -LINUX_A64_EFAULT ? result
                 : -(error > 0 ? error : 5))
            : result);
    }
    case LINUX_AARCH64_SYS_SENDMSG:
        return linux_socket_message_traced(t, a1, a2, a3, 0);
    case LINUX_AARCH64_SYS_RECVMSG:
        return linux_socket_message_traced(t, a1, a2, a3, 1);
    case LINUX_AARCH64_SYS_ACCEPT:
    case LINUX_AARCH64_SYS_ACCEPT4: {
        if (number == LINUX_AARCH64_SYS_ACCEPT && a4)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        if (number == LINUX_AARCH64_SYS_ACCEPT4 &&
            (a4 & ~(uint64_t)(LINUX_AARCH64_SOCK_CLOEXEC |
                              LINUX_AARCH64_SOCK_NONBLOCK)))
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        struct sockaddr_storage peer;
        socklen_t peer_length = sizeof(peer);
        struct sockaddr *peer_pointer = NULL;
        socklen_t *peer_length_pointer = NULL;
        uint32_t peer_capacity = 0;
        if (a2) {
            if (!a3 || !user_range(t, a3, sizeof(uint32_t), 1))
                return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
            if (copy_from_user(t, a3, &peer_capacity, sizeof(peer_capacity)) ||
                peer_capacity > 128 ||
                (peer_capacity && !user_range(t, a2, peer_capacity, 1)))
                return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
            peer_pointer = (struct sockaddr *)&peer;
            peer_length_pointer = &peer_length;
        }
        thread_linux_socket_t *socket =
            linux_aarch64_socket_acquire(t, a1);
        if (!socket) return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        if (socket->local_pipe_end) {
            linux_aarch64_socket_release(t->linux_process, socket);
            return (uint64_t)(int64_t)-LINUX_A64_ENOTSOCK;
        }
        if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND) {
            thread_linux_socket_t *accepted =
                linux_local_socket_accept(socket);
            linux_aarch64_socket_release(t->linux_process, socket);
            if (!accepted)
                return (uint64_t)(int64_t)-LINUX_A64_EAGAIN;
            accepted->local_nonblocking =
                (a4 & LINUX_AARCH64_SOCK_NONBLOCK) != 0;
            if (peer_pointer) {
                uint16_t family = 1;
                uint32_t copied = peer_capacity < sizeof(family)
                    ? peer_capacity : (uint32_t)sizeof(family);
                peer_length = sizeof(family);
                if ((copied && copy_to_user(t, a2, &family, copied)) ||
                    copy_to_user(t, a3, &peer_length, sizeof(peer_length))) {
                    linux_local_socket_close(accepted);
                    return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
                }
            }
            int fd = linux_aarch64_local_socket_install(
                t, accepted, (a4 & LINUX_AARCH64_SOCK_CLOEXEC)
                    ? LINUX_AARCH64_FD_CLOEXEC : 0);
            if (fd < 0) linux_local_socket_close(accepted);
            return (uint64_t)(int64_t)fd;
        }
        if (!(t->linux_process->network_rights &
              THREAD_LINUX_NETWORK_LISTEN)) {
            linux_aarch64_socket_release(t->linux_process, socket);
            return (uint64_t)(int64_t)-LINUX_ERRNO_EACCES;
        }
        int accepted = lwip_accept(socket->lwip_fd, peer_pointer,
                                   peer_length_pointer);
        int error = accepted < 0 ? *lwip_errno_location() : 0;
        linux_aarch64_socket_release(t->linux_process, socket);
        if (accepted < 0)
            return (uint64_t)(int64_t)-(error > 0 ? error : 5);
        if ((a4 & LINUX_AARCH64_SOCK_NONBLOCK) &&
            lwip_fcntl(accepted, F_SETFL, O_NONBLOCK) != 0) {
            error = *lwip_errno_location();
            (void)lwip_close(accepted);
            return (uint64_t)(int64_t)-(error > 0 ? error : LINUX_A64_EIO);
        }
        if (peer_pointer) {
            linux_aarch64_sockaddr_in_t linux_peer;
            memset(&linux_peer, 0, sizeof(linux_peer));
            if (peer_length < sizeof(struct sockaddr_in) ||
                ((struct sockaddr_in *)&peer)->sin_family != AF_INET) {
                (void)lwip_close(accepted);
                return (uint64_t)(int64_t)-97;
            }
            linux_peer.family = AF_INET;
            memcpy(&linux_peer.port, &((struct sockaddr_in *)&peer)->sin_port,
                   sizeof(linux_peer.port));
            memcpy(&linux_peer.address,
                   &((struct sockaddr_in *)&peer)->sin_addr,
                   sizeof(linux_peer.address));
            uint32_t copy_length = peer_capacity < sizeof(linux_peer)
                ? peer_capacity : (uint32_t)sizeof(linux_peer);
            peer_length = sizeof(linux_peer);
            if ((copy_length && copy_to_user(t, a2, &linux_peer, copy_length)) ||
                copy_to_user(t, a3, &peer_length, sizeof(peer_length))) {
                (void)lwip_close(accepted);
                return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
            }
        }
        thread_linux_socket_t *accepted_socket = kmalloc(sizeof(*accepted_socket));
        if (!accepted_socket) {
            (void)lwip_close(accepted);
            return (uint64_t)(int64_t)-LINUX_A64_ENOMEM;
        }
        memset(accepted_socket, 0, sizeof(*accepted_socket));
        accepted_socket->lwip_fd = accepted;
        accepted_socket->refs = 1;
        accepted_socket->close_next = NULL;
        thread_linux_process_t *process = t->linux_process;
        uint64_t flags = spin_lock_irqsave(&process->lock);
        uint32_t fd = 3;
        while (fd < THREAD_LINUX_FD_LIMIT && linux_fd_in_use(process, fd))
            ++fd;
        if (fd < THREAD_LINUX_FD_LIMIT) {
            process->sockets[fd] = accepted_socket;
            process->fd_open_flags[fd] = 0;
            process->fd_flags[fd] =
                (a4 & LINUX_AARCH64_SOCK_CLOEXEC)
                    ? LINUX_AARCH64_FD_CLOEXEC : 0;
        }
        spin_unlock_irqrestore(&process->lock, flags);
        if (fd == THREAD_LINUX_FD_LIMIT) {
            (void)lwip_close(accepted);
            kfree(accepted_socket);
            return (uint64_t)(int64_t)-24;
        }
        return fd;
    }
    case LINUX_AARCH64_SYS_PSELECT6: {
        enum { LINUX_A64_SELECT_LIMIT = 1024, LINUX_A64_FDSET_BYTES = 128 };
        if ((int64_t)a1 < 0 || a1 > LINUX_A64_SELECT_LIMIT)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        uint64_t set_bytes = ((a1 + 63U) / 64U) * sizeof(uint64_t);
        uint8_t read_set[LINUX_A64_FDSET_BYTES];
        uint8_t write_set[LINUX_A64_FDSET_BYTES];
        uint8_t except_set[LINUX_A64_FDSET_BYTES];
        memset(read_set, 0, sizeof(read_set));
        memset(write_set, 0, sizeof(write_set));
        memset(except_set, 0, sizeof(except_set));
        if ((set_bytes && a2 && !user_range(t, a2, set_bytes, 1)) ||
            (set_bytes && a3 && !user_range(t, a3, set_bytes, 1)) ||
            (set_bytes && a4 && !user_range(t, a4, set_bytes, 1)))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        if ((set_bytes && a2 && copy_from_user(t, a2, read_set, set_bytes)) ||
            (set_bytes && a3 && copy_from_user(t, a3, write_set, set_bytes)) ||
            (set_bytes && a4 && copy_from_user(t, a4, except_set, set_bytes)))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        linux_aarch64_timespec_t duration = {0};
        if (a5 && copy_from_user(t, a5, &duration, sizeof(duration)))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        if (a5 && (duration.tv_sec < 0 || duration.tv_nsec < 0 ||
                   duration.tv_nsec >= 1000000000LL))
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        if (a6) {
            struct { uint64_t mask; uint64_t size; } sigmask;
            if (copy_from_user(t, a6, &sigmask, sizeof(sigmask)))
                return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
            if (sigmask.mask || sigmask.size != sizeof(uint64_t))
                return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        }
        int timeout = -1;
        if (a5) {
            if ((uint64_t)duration.tv_sec > (uint64_t)INT32_MAX / 1000U) {
                timeout = INT32_MAX;
            } else {
                uint64_t millis = (uint64_t)duration.tv_sec * 1000U;
                uint64_t fraction =
                    ((uint64_t)duration.tv_nsec + 999999U) / 1000000U;
                timeout = fraction > (uint64_t)INT32_MAX - millis
                    ? INT32_MAX : (int)(millis + fraction);
            }
        }
        struct pollfd *descriptors = a1
            ? kmalloc((size_t)a1 * sizeof(struct pollfd)) : NULL;
        if (a1 && !descriptors)
            return (uint64_t)(int64_t)-LINUX_A64_ENOMEM;
        for (uint64_t fd = 0; fd < a1; ++fd) {
            uint8_t bit = (uint8_t)(1U << (fd & 7U));
            uint64_t byte = fd >> 3;
            short events = 0;
            if (a2 && (read_set[byte] & bit)) events |= POLLIN;
            if (a3 && (write_set[byte] & bit)) events |= POLLOUT;
            if (a4 && (except_set[byte] & bit)) events |= POLLPRI;
            descriptors[fd].fd = events ? (int)fd : -1;
            descriptors[fd].events = events;
            descriptors[fd].revents = 0;
        }
        int polled = linux_aarch64_poll_core(t, descriptors, a1, timeout, 1);
        if (polled < 0) {
            kfree(descriptors);
            return (uint64_t)(int64_t)polled;
        }
        int ready = 0;
        for (uint64_t fd = 0; fd < a1; ++fd) {
            short revents = descriptors[fd].revents;
            if (revents & POLLNVAL) {
                kfree(descriptors);
                return (uint64_t)(int64_t)-LINUX_A64_EBADF;
            }
            uint8_t bit = (uint8_t)(1U << (fd & 7U));
            uint64_t byte = fd >> 3;
            if (a2) {
                if (revents & (POLLIN | POLLHUP | POLLERR))
                    read_set[byte] |= bit;
                else read_set[byte] &= (uint8_t)~bit;
                if (read_set[byte] & bit) ++ready;
            }
            if (a3) {
                if (revents & (POLLOUT | POLLERR))
                    write_set[byte] |= bit;
                else write_set[byte] &= (uint8_t)~bit;
                if (write_set[byte] & bit) ++ready;
            }
            if (a4) {
                if (revents & POLLPRI)
                    except_set[byte] |= bit;
                else except_set[byte] &= (uint8_t)~bit;
                if (except_set[byte] & bit) ++ready;
            }
        }
        kfree(descriptors);
        if ((set_bytes && a2 && copy_to_user(t, a2, read_set, set_bytes)) ||
            (set_bytes && a3 && copy_to_user(t, a3, write_set, set_bytes)) ||
            (set_bytes && a4 && copy_to_user(t, a4, except_set, set_bytes)))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        return (uint64_t)ready;
    }
    case LINUX_AARCH64_SYS_PPOLL: {
        enum { LINUX_A64_POLL_LIMIT = 128 };
        if (a2 > LINUX_A64_POLL_LIMIT)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        if (a2 && (!a1 || a2 > UINT64_MAX / sizeof(struct pollfd) ||
                   !user_range(t, a1, a2 * sizeof(struct pollfd), 1)))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        /* ppoll temporary signal masks and asynchronous delivery are not
         * implemented; mlibc currently passes a null temporary mask. */
        if (a4 || (a5 && a5 != sizeof(uint64_t)))
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        int timeout = -1;
        if (a3) {
            linux_aarch64_timespec_t duration;
            if (copy_from_user(t, a3, &duration, sizeof(duration)))
                return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
            if (duration.tv_sec < 0 || duration.tv_nsec < 0 ||
                duration.tv_nsec >= 1000000000LL)
                return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
            if ((uint64_t)duration.tv_sec > (uint64_t)INT32_MAX / 1000U) {
                timeout = INT32_MAX;
            } else {
                uint64_t millis = (uint64_t)duration.tv_sec * 1000U;
                uint64_t fraction =
                    ((uint64_t)duration.tv_nsec + 999999U) / 1000000U;
                timeout = fraction > (uint64_t)INT32_MAX - millis
                    ? INT32_MAX : (int)(millis + fraction);
            }
        }
        size_t poll_bytes = (size_t)a2 * sizeof(struct pollfd);
        size_t event_bytes = (size_t)a2 * sizeof(uint16_t);
        uint8_t *poll_storage = a2
            ? kmalloc(poll_bytes + event_bytes) : NULL;
        struct pollfd *descriptors = poll_storage
            ? (struct pollfd *)poll_storage : NULL;
        uint16_t *saved_events = poll_storage
            ? (uint16_t *)(poll_storage + poll_bytes) : NULL;
        if (a2 && !poll_storage)
            return (uint64_t)(int64_t)-LINUX_A64_ENOMEM;
        if (a2) {
            if (copy_from_user(t, a1, descriptors, poll_bytes)) {
                kfree(poll_storage);
                return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
            }
            for (uint64_t i = 0; i < a2; ++i) {
                saved_events[i] = (uint16_t)descriptors[i].events;
                descriptors[i].events =
                    linux_poll_events_to_kernel(descriptors[i].events);
            }
        }
        int ready = linux_aarch64_poll_core(t, descriptors, a2, timeout, 1);
        if (ready < 0) {
            kfree(poll_storage);
            return (uint64_t)(int64_t)ready;
        }
        if (a2) {
            for (uint64_t i = 0; i < a2; ++i) {
                short user_events = (short)saved_events[i];
                descriptors[i].events = user_events;
                descriptors[i].revents = linux_poll_revents_to_user(
                    descriptors[i].revents, user_events);
            }
            if (copy_to_user(t, a1, descriptors, poll_bytes)) {
                kfree(poll_storage);
                return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
            }
        }
        kfree(poll_storage);
        return (uint64_t)ready;
    }
    case LINUX_AARCH64_SYS_EPOLL_CREATE1:
        return (uint64_t)(int64_t)linux_epoll_create1(
            t, a1 > UINT32_MAX ? UINT32_MAX : (uint32_t)a1);
    case LINUX_AARCH64_SYS_EPOLL_CTL:
        if (a1 > INT32_MAX || a3 > INT32_MAX)
            return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        return (uint64_t)(int64_t)linux_epoll_ctl(
            t, (uint32_t)a1, (int)a2, (uint32_t)a3, a4);
    case LINUX_AARCH64_SYS_EPOLL_PWAIT:
        return (uint64_t)(int64_t)linux_epoll_pwait(
            t, (uint32_t)a1, a2, (int32_t)a3, (int32_t)a4, a5, a6, NULL);
    case LINUX_AARCH64_SYS_CLONE: {
        const uint64_t required = LINUX_AARCH64_CLONE_VM |
            LINUX_AARCH64_CLONE_FS | LINUX_AARCH64_CLONE_FILES |
            LINUX_AARCH64_CLONE_SIGHAND | LINUX_AARCH64_CLONE_THREAD;
        const uint64_t optional = LINUX_AARCH64_CLONE_SYSVSEM |
            LINUX_AARCH64_CLONE_SETTLS |
            LINUX_AARCH64_CLONE_PARENT_SETTID |
            LINUX_AARCH64_CLONE_CHILD_CLEARTID |
            LINUX_AARCH64_CLONE_CHILD_SETTID;
        if (!t || !t->linux_process || (a1 & required) != required ||
            (a1 & ~(required | optional)) || !a2 || (a2 & 15U))
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        if ((a1 & LINUX_AARCH64_CLONE_PARENT_SETTID) &&
            ((a3 & 3U) || !user_range(t, a3, sizeof(uint32_t), 1)))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        if ((a1 & (LINUX_AARCH64_CLONE_CHILD_CLEARTID |
                   LINUX_AARCH64_CLONE_CHILD_SETTID)) &&
            ((a5 & 3U) || !user_range(t, a5, sizeof(uint32_t), 1)))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        if (!user_range(t, a2 - 1, 1, 1) ||
            ((a1 & LINUX_AARCH64_CLONE_SETTLS) &&
             (!a4 || !user_range(t, a4, 1, 1))))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;

        sched_lock();
        thread_t *child = thread_create_linux_aarch64_clone_locked(
            t, &t->linux_aarch64_clone_frame, a2,
            (a1 & LINUX_AARCH64_CLONE_SETTLS) ? a4 : 0);
        if (!child) {
            sched_unlock();
            return (uint64_t)(int64_t)-11; /* EAGAIN */
        }
        uint32_t tid = (uint32_t)child->id;
        int copy_failed =
            ((a1 & LINUX_AARCH64_CLONE_PARENT_SETTID) &&
             copy_to_user_sched_locked(t, a3, &tid, sizeof(tid)) != 0) ||
            ((a1 & LINUX_AARCH64_CLONE_CHILD_SETTID) &&
             copy_to_user_sched_locked(t, a5, &tid, sizeof(tid)) != 0);
        if (copy_failed) {
            (void)sched_kill_user_thread_locked(child->id);
            sched_unlock();
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        }
        if (a1 & LINUX_AARCH64_CLONE_CHILD_CLEARTID)
            child->linux_clear_tid_address = a5;
        child->state = THREAD_READY;
        sched_unlock();
        return tid;
    }
    case LINUX_AARCH64_SYS_FUTEX: {
        return linux_futex_syscall(t, a1, a2, a3, a4, a6);
    }
    case LINUX_AARCH64_SYS_GETCWD: {
        if (!t->linux_process || !a2)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        char cwd[4096];
        uint64_t vfs_flags = linux_vfs_lock_acquire();
        memcpy(cwd, t->linux_process->cwd, sizeof(cwd));
        linux_vfs_lock_release(vfs_flags);
        size_t length = strlen(cwd) + 1;
        if (length > a2) return (uint64_t)(int64_t)-34; /* ERANGE */
        return copy_to_user(t, a1, cwd, length) == 0
                   ? length : (uint64_t)(int64_t)-LINUX_A64_EFAULT;
    }
    case LINUX_AARCH64_SYS_CHDIR: {
        if (!t->linux_process)
            return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_READ))
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        char path[4096];
        int path_rc = linux_aarch64_copy_path_at(
            t, LINUX_AARCH64_AT_FDCWD, a1, path);
        if (path_rc) return (uint64_t)(int64_t)path_rc;
        vfs_node_info_t info;
        uint64_t vfs_flags = linux_vfs_lock_acquire();
        int rc = vfs_stat(path, &info);
        if (rc == 0 && (info.flags & VFS_NODE_DIRECTORY))
            memcpy(t->linux_process->cwd, path, strlen(path) + 1);
        linux_vfs_lock_release(vfs_flags);
        if (rc != 0) return (uint64_t)(int64_t)-LINUX_A64_ENOENT;
        if (!(info.flags & VFS_NODE_DIRECTORY))
            return (uint64_t)(int64_t)-20;
        return 0;
    }
    case LINUX_AARCH64_SYS_FCHDIR: {
        if (!t->linux_process || a1 >= THREAD_LINUX_FD_LIMIT ||
            (a1 < 3 &&
             !linux_fd_in_use(t->linux_process, (uint32_t)a1)))
            return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_READ))
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        thread_linux_process_t *process = t->linux_process;
        uint64_t process_flags = spin_lock_irqsave(&process->lock);
        vfs_dir_t *directory = process->dir_fds[a1];
        if (!directory) {
            int fd_exists = process->fds[a1] || process->sockets[a1];
            spin_unlock_irqrestore(&process->lock, process_flags);
            return (uint64_t)(int64_t)(fd_exists ? -20 : -LINUX_A64_EBADF);
        }
        char path[4096];
        vfs_node_info_t info;
        int retain_rc = vfs_dir_retain(directory);
        int rc = retain_rc == 0
            ? vfs_dir_path(directory, path, sizeof(path)) : -1;
        spin_unlock_irqrestore(&process->lock, process_flags);
        if (rc == 0) {
            uint64_t vfs_flags =
                linux_vfs_lock_acquire();
            rc = vfs_stat(path, &info);
            linux_vfs_lock_release(vfs_flags);
        }
        if (retain_rc == 0) {
            uint64_t vfs_flags =
                linux_vfs_lock_acquire();
            (void)vfs_closedir(directory);
            linux_vfs_lock_release(vfs_flags);
        }
        if (rc == 0 && (info.flags & VFS_NODE_DIRECTORY)) {
            uint64_t vfs_flags = linux_vfs_lock_acquire();
            memcpy(process->cwd, path, strlen(path) + 1);
            linux_vfs_lock_release(vfs_flags);
        }
        if (rc != 0) return (uint64_t)(int64_t)-LINUX_A64_EIO;
        return (info.flags & VFS_NODE_DIRECTORY)
                   ? 0 : (uint64_t)(int64_t)-20;
    }
    case LINUX_AARCH64_SYS_FACCESSAT:
    case LINUX_AARCH64_SYS_FACCESSAT2: {
        uint64_t flags = number == LINUX_AARCH64_SYS_FACCESSAT2 ? a4 : 0;
        if (!t->linux_process || a3 > 7 ||
            (flags & ~(uint64_t)(LINUX_AARCH64_AT_EACCESS |
                LINUX_AARCH64_AT_SYMLINK_NOFOLLOW | LINUX_AARCH64_AT_EMPTY_PATH)))
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_READ))
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        char path[4096];
        int empty = 0;
        if (flags & LINUX_AARCH64_AT_EMPTY_PATH) {
            if (copy_user_string(t, a2, path, sizeof(path)) != 0)
                return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
            empty = !path[0];
        }
        vfs_node_info_t info;
        int rc;
        if (empty && a1 != LINUX_AARCH64_AT_FDCWD) {
            rc = linux_aarch64_stat_fd(t, a1, &info);
            if (rc) return (uint64_t)(int64_t)rc;
        } else {
            if (empty) {
                uint64_t lock = linux_vfs_lock_acquire();
                memcpy(path, t->linux_process->cwd, sizeof(path));
                linux_vfs_lock_release(lock);
                if (!linux_vfs_path_allowed(t->linux_process, path))
                    return (uint64_t)(int64_t)-LINUX_A64_EACCES;
            } else {
                rc = linux_aarch64_copy_path_at(t, a1, a2, path);
                if (rc) return (uint64_t)(int64_t)rc;
            }
            if (!strcmp(path, "/proc/self/maps") ||
                !strcmp(path, "/proc/thread-self/maps"))
                return (a3 & 3U) ? (uint64_t)(int64_t)-LINUX_A64_EACCES : 0;
            uint64_t lock = linux_vfs_lock_acquire();
            rc = vfs_stat(path, &info);
            linux_vfs_lock_release(lock);
            if (rc) return (uint64_t)(int64_t)-LINUX_A64_ENOENT;
        }
        if ((a3 & 2U) &&
            !(t->linux_process->vfs_rights & THREAD_LINUX_VFS_WRITE))
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        if ((a3 & 1U) && !(info.mode & 0111U))
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        return 0;
    }
    case LINUX_AARCH64_SYS_FCHMOD: {
        if (a1 >= LINUX_FD_LIMIT ||
            (!t->linux_process->fds[a1] && !t->linux_process->dir_fds[a1]))
            return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        /* Mode bits are informational in the capability-based write model. */
        return 0;
    }
    case LINUX_AARCH64_SYS_FCHMODAT: {
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_WRITE))
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        /* Legacy fchmodat carries no flags; flag-aware callers use fchmodat2. */
        char path[4096];
        int path_rc = linux_aarch64_copy_path_at(t, a1, a2, path);
        if (path_rc != 0) return (uint64_t)(int64_t)path_rc;
        if (!linux_vfs_write_path_allowed(t->linux_process, path))
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        uint64_t lock_flags = linux_vfs_lock_acquire();
        int rc = vfs_chmod(path, (uint32_t)a3 & 07777U);
        linux_vfs_lock_release(lock_flags);
        return rc == 0 ? 0 : (uint64_t)(int64_t)-LINUX_A64_EIO;
    }
    case LINUX_AARCH64_SYS_MEMFD_CREATE: {
        char name[250];
        if (a2 & ~(LINUX_MFD_CLOEXEC | LINUX_MFD_ALLOW_SEALING))
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        if (copy_user_string(t, a1, name, sizeof(name)) != 0)
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        vfs_file_t *file = NULL;
        if (vfs_create_memfd(VFS_OPEN_READ | VFS_OPEN_WRITE, &file) != 0)
            return (uint64_t)(int64_t)-LINUX_A64_ENOMEM;
        if (a2 & LINUX_MFD_ALLOW_SEALING) (void)vfs_memfd_enable_sealing(file);
        thread_linux_process_t *process = t->linux_process;
        uint64_t process_flags = spin_lock_irqsave(&process->lock);
        uint32_t fd = 3;
        while (fd < THREAD_LINUX_FD_LIMIT && linux_fd_in_use(process, fd))
            ++fd;
        if (fd < THREAD_LINUX_FD_LIMIT) {
            process->fds[fd] = file;
            process->fd_open_flags[fd] = LINUX_AARCH64_O_RDWR;
            process->fd_flags[fd] = (a2 & LINUX_MFD_CLOEXEC) ? 1U : 0U;
        }
        spin_unlock_irqrestore(&process->lock, process_flags);
        if (fd == THREAD_LINUX_FD_LIMIT) {
            uint64_t vfs_flags = linux_vfs_lock_acquire();
            (void)vfs_close(file);
            linux_vfs_lock_release(vfs_flags);
            return (uint64_t)(int64_t)-LINUX_A64_ENOMEM;
        }
        return fd;
    }
    case LINUX_AARCH64_SYS_OPENAT: {
        if (!t->linux_process)
            return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        const uint64_t supported = 3ULL | LINUX_AARCH64_O_CREAT |
            LINUX_AARCH64_O_EXCL | LINUX_AARCH64_O_TRUNC |
            LINUX_AARCH64_O_APPEND | LINUX_AARCH64_O_CLOEXEC |
            LINUX_AARCH64_O_LARGEFILE | LINUX_AARCH64_O_DIRECTORY |
            LINUX_AARCH64_O_NOFOLLOW | LINUX_AARCH64_O_NONBLOCK;
        uint64_t access = a3 & 3ULL;
        if ((a3 & ~supported) || access == 3 ||
            ((a3 & (LINUX_AARCH64_O_TRUNC | LINUX_AARCH64_O_APPEND)) &&
             access == 0) ||
            ((a3 & LINUX_AARCH64_O_DIRECTORY) && access != 0))
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        uint8_t required = 0;
        if (access != LINUX_AARCH64_O_WRONLY)
            required |= THREAD_LINUX_VFS_READ;
        if (access != 0 || (a3 & (LINUX_AARCH64_O_CREAT |
                                  LINUX_AARCH64_O_TRUNC |
                                  LINUX_AARCH64_O_APPEND)))
            required |= THREAD_LINUX_VFS_WRITE;
        if ((t->linux_process->vfs_rights & required) != required)
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        char path[4096];
        int path_rc = linux_aarch64_copy_path_at(t, a1, a2, path);
        if (path_rc) return (uint64_t)(int64_t)path_rc;
        int proc_maps = strcmp(path, "/proc/self/maps") == 0 ||
                        strcmp(path, "/proc/thread-self/maps") == 0;
        if (proc_maps && (access || (a3 & (LINUX_AARCH64_O_CREAT |
                LINUX_AARCH64_O_TRUNC | LINUX_AARCH64_O_APPEND |
                LINUX_AARCH64_O_DIRECTORY))))
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        if ((required & THREAD_LINUX_VFS_WRITE) &&
            !linux_vfs_write_path_allowed(t->linux_process, path))
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        vfs_file_t *file = NULL;
        vfs_dir_t *directory = NULL;
        int directory_open = (a3 & LINUX_AARCH64_O_DIRECTORY) != 0;
        uint32_t open_flags = 0;
        if (access != LINUX_AARCH64_O_WRONLY) open_flags |= VFS_OPEN_READ;
        if (access != 0) open_flags |= VFS_OPEN_WRITE;
        if (a3 & LINUX_AARCH64_O_CREAT) open_flags |= VFS_OPEN_CREATE;
        if (a3 & LINUX_AARCH64_O_TRUNC) open_flags |= VFS_OPEN_TRUNCATE;
        if (a3 & LINUX_AARCH64_O_APPEND) open_flags |= VFS_OPEN_APPEND;
        uint64_t vfs_flags = proc_maps ? 0 : linux_vfs_lock_acquire();
        vfs_node_info_t existing;
        int stat_rc = proc_maps ? -1 : vfs_stat(path, &existing);
        int exclusive_exists =
            (a3 & (LINUX_AARCH64_O_CREAT | LINUX_AARCH64_O_EXCL)) ==
                (LINUX_AARCH64_O_CREAT | LINUX_AARCH64_O_EXCL) &&
            stat_rc == 0;
        int nofollow_link = (a3 & LINUX_AARCH64_O_NOFOLLOW) && stat_rc == 0 &&
            (existing.mode & LINUX_MODE_TYPE_MASK) == LINUX_MODE_SYMLINK;
        int open_rc = proc_maps ? linux_proc_maps_open(t, &file) :
            (exclusive_exists || nofollow_link) ? -1 : directory_open
            ? vfs_opendir(path, &directory) : vfs_open(path, open_flags, &file);
        if (open_rc == 0 && (a3 & LINUX_AARCH64_O_NONBLOCK)) {
            vfs_file_set_nonblocking(file, 1);
            vfs_dir_set_nonblocking(directory, 1);
        }
        if (!proc_maps) linux_vfs_lock_release(vfs_flags);
        if (exclusive_exists)
            return (uint64_t)(int64_t)-17; /* EEXIST */
        if (nofollow_link) return (uint64_t)(int64_t)-LINUX_ELOOP;
        if (proc_maps && open_rc) return (uint64_t)(int64_t)open_rc;
        if (directory_open && stat_rc != 0)
            return (uint64_t)(int64_t)-2;
        if (directory_open && !(existing.flags & VFS_NODE_DIRECTORY))
            return (uint64_t)(int64_t)-20;
        if (open_rc != 0 || (directory_open ? !directory : !file))
            return (uint64_t)(int64_t)-2;
        thread_linux_process_t *process = t->linux_process;
        uint64_t process_flags = spin_lock_irqsave(&process->lock);
        uint32_t fd = 3;
        while (fd < THREAD_LINUX_FD_LIMIT && linux_fd_in_use(process, fd))
            ++fd;
        if (fd < THREAD_LINUX_FD_LIMIT) {
            if (directory_open) process->dir_fds[fd] = directory;
            else process->fds[fd] = file;
            process->fd_open_flags[fd] = (uint32_t)(a3 &
                (3ULL | LINUX_AARCH64_O_NONBLOCK | LINUX_AARCH64_O_APPEND));
            process->fd_flags[fd] = (a3 & LINUX_AARCH64_O_CLOEXEC) ? 1U : 0U;
        }
        spin_unlock_irqrestore(&process->lock, process_flags);
        if (fd == THREAD_LINUX_FD_LIMIT) {
            if (directory_open) {
                uint64_t lock_flags =
                    linux_vfs_lock_acquire();
                (void)vfs_closedir(directory);
                linux_vfs_lock_release(lock_flags);
            } else {
                linux_aarch64_file_release(file);
            }
            return (uint64_t)(int64_t)-24; /* EMFILE */
        }
        return fd;
    }
    case LINUX_AARCH64_SYS_GETDENTS64: {
        typedef struct __attribute__((packed)) {
            uint64_t inode;
            int64_t offset;
            uint16_t record_length;
            uint8_t type;
            char name[];
        } linux_aarch64_dirent64_t;
        if (!t->linux_process || a1 >= THREAD_LINUX_FD_LIMIT ||
            (a1 < 3 &&
             !linux_fd_in_use(t->linux_process, (uint32_t)a1)))
            return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        if (a3 > 64U * 1024U)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        if (a2 > UINT64_MAX - a3)
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        if (a3 && !user_range(t, a2, a3, 1))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        thread_linux_process_t *process = t->linux_process;
        uint64_t process_flags = spin_lock_irqsave(&process->lock);
        vfs_dir_t *directory = process->dir_fds[a1];
        if (!directory) {
            int wrong_type = process->fds[a1] || process->sockets[a1];
            spin_unlock_irqrestore(&process->lock, process_flags);
            return (uint64_t)(int64_t)(wrong_type ? -20 : -LINUX_A64_EBADF);
        }
        int retain_rc = vfs_dir_retain(directory);
        spin_unlock_irqrestore(&process->lock, process_flags);
        if (retain_rc != 0)
            return (uint64_t)(int64_t)-LINUX_A64_EIO;
        uint64_t vfs_flags;
        if (!a3) {
            vfs_flags = linux_vfs_lock_acquire();
            (void)vfs_closedir(directory);
            linux_vfs_lock_release(vfs_flags);
            return 0;
        }
        uint8_t *buffer = kmalloc((size_t)a3);
        if (!buffer) {
            vfs_flags = linux_vfs_lock_acquire();
            (void)vfs_closedir(directory);
            linux_vfs_lock_release(vfs_flags);
            return (uint64_t)(int64_t)-LINUX_A64_ENOMEM;
        }
        uint64_t total = 0;
        int failed = 0;
        vfs_flags = linux_vfs_lock_acquire();
        for (;;) {
            vfs_dirent_t entry;
            int read_rc = vfs_readdir(directory, &entry);
            if (read_rc == 0) break;
            if (read_rc < 0) { failed = 1; break; }
            size_t name_length = 0;
            while (name_length <= VFS_NAME_MAX && entry.name[name_length])
                ++name_length;
            if (name_length > VFS_NAME_MAX) { failed = 1; break; }
            uint64_t position = vfs_dir_position(directory);
            if (position == UINT64_MAX) { failed = 2; break; }
            size_t record_length =
                (offsetof(linux_aarch64_dirent64_t, name) + name_length + 1U +
                 7U) & ~(size_t)7U;
            if (record_length > UINT16_MAX ||
                record_length > a3 - total) {
                if (vfs_unread_dirent(directory, &entry) != 0) failed = 1;
                else if (!total) failed = 3;
                break;
            }
            linux_aarch64_dirent64_t *out =
                (linux_aarch64_dirent64_t *)(void *)(buffer + total);
            out->inode = entry.node.inode;
            out->offset = (int64_t)(position + 1U);
            out->record_length = (uint16_t)record_length;
            out->type = (entry.node.flags & VFS_NODE_DIRECTORY) ? 4U : 8U;
            memcpy(out->name, entry.name, name_length + 1U);
            memset((uint8_t *)out + offsetof(linux_aarch64_dirent64_t, name) +
                       name_length + 1U, 0,
                   record_length - offsetof(linux_aarch64_dirent64_t, name) -
                       name_length - 1U);
            if (vfs_dir_advance(directory) != 0) { failed = 2; break; }
            total += record_length;
        }
        linux_vfs_lock_release(vfs_flags);
        vfs_flags = linux_vfs_lock_acquire();
        (void)vfs_closedir(directory);
        linux_vfs_lock_release(vfs_flags);
        if (failed && !total) {
            kfree(buffer);
            return (uint64_t)(int64_t)(failed == 2 ? -75 :
                failed == 3 ? -LINUX_A64_EINVAL :
                -LINUX_A64_EIO);
        }
        if (total && copy_to_user(t, a2, buffer, total) != 0) {
            kfree(buffer);
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        }
        kfree(buffer);
        return total;
    }
    case LINUX_AARCH64_SYS_CLOSE: {
        if (!t->linux_process || a1 >= THREAD_LINUX_FD_LIMIT)
            return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        thread_linux_process_t *process = t->linux_process;
        uint64_t process_flags = spin_lock_irqsave(&process->lock);
        int stdio_open = a1 < 3 &&
            (process->stdio_open_mask & (1U << a1));
        vfs_file_t *file = process->fds[a1];
        vfs_dir_t *directory = process->dir_fds[a1];
        thread_linux_socket_t *socket = process->sockets[a1];
        thread_linux_epoll_t *epoll = process->epolls[a1];
        thread_linux_eventfd_t *eventfd = process->eventfds[a1];
        if (!file && !directory && !socket && !epoll && !eventfd &&
            !stdio_open) {
            spin_unlock_irqrestore(&process->lock, process_flags);
            return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        }
        int close_socket = 0;
        int free_epoll = 0;
        int free_eventfd = 0;
        if (file) linux_record_close(process, file);
        if (socket) {
            linux_epoll_forget_socket_locked(process, (uint32_t)a1, socket);
            close_socket = linux_socket_reference_drop(socket);
        }
        if (epoll) free_epoll = linux_epoll_drop(epoll);
        if (eventfd)
            linux_epoll_forget_eventfd_locked(process, (uint32_t)a1,
                                              eventfd);
        if (eventfd) free_eventfd = linux_eventfd_drop(eventfd);
        process->fds[a1] = NULL;
        process->dir_fds[a1] = NULL;
        process->sockets[a1] = NULL;
        process->epolls[a1] = NULL;
        process->eventfds[a1] = NULL;
        process->fd_open_flags[a1] = 0;
        process->fd_flags[a1] = 0;
        if (a1 < 3)
            process->stdio_open_mask &= (uint8_t)~(1U << a1);
        spin_unlock_irqrestore(&process->lock, process_flags);
        if (socket) {
            if (close_socket) {
                if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND)
                    linux_local_socket_close(socket);
                else {
                    (void)lwip_close(socket->lwip_fd);
                    kfree(socket);
                }
            }
            return 0;
        }
        if (epoll) {
            if (free_epoll) kfree(epoll);
            return 0;
        }
        if (eventfd) {
            if (free_eventfd) kfree(eventfd);
            return 0;
        }
        if (!file && !directory)
            return stdio_open ? 0 :
                (uint64_t)(int64_t)-LINUX_A64_EBADF;
        uint64_t vfs_flags = linux_vfs_lock_acquire();
        int close_rc = file ? vfs_close(file) : vfs_closedir(directory);
        linux_vfs_lock_release(vfs_flags);
        return close_rc == 0 ? 0 : (uint64_t)(int64_t)-LINUX_A64_EIO;
    }
    case LINUX_AARCH64_SYS_CLOSE_RANGE: {
        if (!t || !t->linux_process)
            return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        uint32_t first = (uint32_t)a1;
        uint32_t last = (uint32_t)a2;
        uint32_t flags = (uint32_t)a3;
        if (first > last || (flags & ~LINUX_CLOSE_RANGE_FLAGS))
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        /* The process descriptor table is shared by all Linux threads. There
         * is no private fd-table object to unshare yet, so fail explicitly. */
        if (flags & LINUX_CLOSE_RANGE_UNSHARE)
            return (uint64_t)(int64_t)-95; /* EOPNOTSUPP */
        if (first >= THREAD_LINUX_FD_LIMIT) return 0;
        if (last >= THREAD_LINUX_FD_LIMIT)
            last = THREAD_LINUX_FD_LIMIT - 1U;

        thread_linux_process_t *process = t->linux_process;
        if (flags & LINUX_CLOSE_RANGE_CLOEXEC) {
            uint64_t process_flags = spin_lock_irqsave(&process->lock);
            for (uint32_t fd = first; fd <= last; ++fd) {
                int open = linux_fd_in_use(process, fd) ||
                    (fd < 3 &&
                     (process->stdio_open_mask & (1U << fd)));
                if (open) process->fd_flags[fd] |=
                    LINUX_AARCH64_FD_CLOEXEC;
            }
            spin_unlock_irqrestore(&process->lock, process_flags);
            return 0;
        }

        int64_t first_error = 0;
        for (uint32_t fd = first; fd <= last; ++fd) {
            uint64_t process_flags = spin_lock_irqsave(&process->lock);
            int open = linux_fd_in_use(process, fd) ||
                (fd < 3 && (process->stdio_open_mask & (1U << fd)));
            spin_unlock_irqrestore(&process->lock, process_flags);
            if (!open) continue;
            uint64_t close_result = linux_aarch64_syscall_dispatch(
                t, LINUX_AARCH64_SYS_CLOSE, fd, 0, 0, 0, 0, 0);
            if ((int64_t)close_result < 0 && !first_error)
                first_error = (int64_t)close_result;
        }
        return (uint64_t)first_error;
    }
    case LINUX_AARCH64_SYS_DUP:
    case LINUX_AARCH64_SYS_DUP3: {
        if (a1 > UINT32_MAX ||
            (number == LINUX_AARCH64_SYS_DUP3 &&
             (a2 > UINT32_MAX ||
              (a3 & ~LINUX_AARCH64_O_CLOEXEC) || a1 == a2)))
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        int result = linux_aarch64_duplicate_fd(
            t, (uint32_t)a1,
            number == LINUX_AARCH64_SYS_DUP3 ? (uint32_t)a2 : 3,
            number == LINUX_AARCH64_SYS_DUP3,
            number == LINUX_AARCH64_SYS_DUP3 &&
                (a3 & LINUX_AARCH64_O_CLOEXEC));
        return (uint64_t)(int64_t)result;
    }
    case LINUX_AARCH64_SYS_FLOCK: {
        if (!t->linux_process || a1 >= THREAD_LINUX_FD_LIMIT ||
            (a1 < 3 && !linux_fd_in_use(t->linux_process, (uint32_t)a1) &&
             !linux_fd_is_console(t->linux_process, (uint32_t)a1)))
            return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        int operation = (int)a2;
        if (operation & ~(LINUX_AARCH64_LOCK_SH | LINUX_AARCH64_LOCK_EX |
                          LINUX_AARCH64_LOCK_NB | LINUX_AARCH64_LOCK_UN))
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        int command = operation & ~LINUX_AARCH64_LOCK_NB;
        if (command != LINUX_AARCH64_LOCK_SH &&
            command != LINUX_AARCH64_LOCK_EX &&
            command != LINUX_AARCH64_LOCK_UN)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        /* Wayland clients and applications may call flock().
         * This shim checks the descriptor and operation; shared conflict
         * tracking is still a future compatibility item. */
        return 0;
    }
    case LINUX_AARCH64_SYS_FCNTL: {
        if (a2 == 5 || a2 == 6 || a2 == 7)
            return (uint64_t)(int64_t)linux_record_fcntl(t, a1, a2, a3);
        if (a2 == LINUX_F_ADD_SEALS || a2 == LINUX_F_GET_SEALS)
            return (uint64_t)(int64_t)linux_memfd_fcntl_fd(t, a1, a2, a3);
        if (!t->linux_process || a1 >= THREAD_LINUX_FD_LIMIT ||
            (a1 < 3 && !linux_fd_in_use(t->linux_process, (uint32_t)a1) &&
             !linux_fd_is_console(t->linux_process, (uint32_t)a1)))
            return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        thread_linux_process_t *process = t->linux_process;
        uint64_t flags = spin_lock_irqsave(&process->lock);
        thread_linux_eventfd_t *eventfd = process->eventfds[a1];
        if (eventfd) {
            if (a2 == LINUX_AARCH64_F_DUPFD ||
                a2 == LINUX_AARCH64_F_DUPFD_CLOEXEC) {
                spin_unlock_irqrestore(&process->lock, flags);
                if (a3 > UINT32_MAX)
                    return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
                int result = linux_aarch64_duplicate_fd(
                    t, (uint32_t)a1, (uint32_t)a3, 0,
                    a2 == LINUX_AARCH64_F_DUPFD_CLOEXEC);
                return (uint64_t)(int64_t)result;
            }
            if (a2 == LINUX_AARCH64_F_GETFD) {
                uint8_t result = process->fd_flags[a1];
                spin_unlock_irqrestore(&process->lock, flags);
                return result & LINUX_AARCH64_FD_CLOEXEC;
            }
            if (a2 == LINUX_AARCH64_F_SETFD) {
                if (a3 & ~LINUX_AARCH64_FD_CLOEXEC) {
                    spin_unlock_irqrestore(&process->lock, flags);
                    return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
                }
                process->fd_flags[a1] = (uint8_t)a3;
                spin_unlock_irqrestore(&process->lock, flags);
                return 0;
            }
            if (a2 == LINUX_AARCH64_F_GETFL) {
                uint32_t eventfd_flags = eventfd->flags;
                int is_timerfd = eventfd->is_timerfd;
                spin_unlock_irqrestore(&process->lock, flags);
                return (is_timerfd ? 0U : 2U) |
                    ((eventfd_flags & LINUX_EFD_NONBLOCK)
                    ? LINUX_AARCH64_O_NONBLOCK : 0U);
            }
            if (a2 == LINUX_AARCH64_F_SETFL) {
                if (a3 & ~(3ULL | LINUX_AARCH64_O_NONBLOCK | LINUX_AARCH64_O_LARGEFILE)) {
                    spin_unlock_irqrestore(&process->lock, flags);
                    return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
                }
                eventfd->flags = (eventfd->flags & ~LINUX_EFD_NONBLOCK) |
                    ((a3 & LINUX_AARCH64_O_NONBLOCK)
                        ? LINUX_EFD_NONBLOCK : 0U);
                spin_unlock_irqrestore(&process->lock, flags);
                return 0;
            }
            spin_unlock_irqrestore(&process->lock, flags);
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        }
        int valid = process->fds[a1] || process->dir_fds[a1] ||
                    process->sockets[a1] || process->epolls[a1] ||
                    process->eventfds[a1];
        uint8_t descriptor_flags = process->fd_flags[a1];
        spin_unlock_irqrestore(&process->lock, flags);
        if (!valid) return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        if (a2 == LINUX_AARCH64_F_DUPFD ||
            a2 == LINUX_AARCH64_F_DUPFD_CLOEXEC) {
            if (a3 > UINT32_MAX)
                return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
            int result = linux_aarch64_duplicate_fd(
                t, (uint32_t)a1, (uint32_t)a3, 0,
                a2 == LINUX_AARCH64_F_DUPFD_CLOEXEC);
            return (uint64_t)(int64_t)result;
        }
        if (a2 == LINUX_AARCH64_F_GETFD)
            return descriptor_flags & LINUX_AARCH64_FD_CLOEXEC;
        if (a2 == LINUX_AARCH64_F_SETFD) {
            if (a3 & ~LINUX_AARCH64_FD_CLOEXEC)
                return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
            flags = spin_lock_irqsave(&process->lock);
            if (!(process->fds[a1] || process->dir_fds[a1] ||
                  process->sockets[a1] || process->epolls[a1] ||
                  process->eventfds[a1])) {
                spin_unlock_irqrestore(&process->lock, flags);
                return (uint64_t)(int64_t)-LINUX_A64_EBADF;
            }
            process->fd_flags[a1] = (uint8_t)a3;
            spin_unlock_irqrestore(&process->lock, flags);
            return 0;
        }
        thread_linux_socket_t *socket =
            linux_aarch64_socket_acquire(t, a1);
        if (!socket) {
            if (a2 == LINUX_AARCH64_F_GETFL ||
                a2 == LINUX_AARCH64_F_SETFL) {
                if (a2 == LINUX_AARCH64_F_SETFL &&
                    (a3 & ~(3ULL | LINUX_AARCH64_O_APPEND | LINUX_AARCH64_O_LARGEFILE |
                            LINUX_AARCH64_O_NONBLOCK)))
                    return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
                vfs_file_t *file = NULL;
                uint32_t access = 0;
                int acquire_rc = linux_aarch64_file_acquire(
                    t, a1, &file, &access);
                if (acquire_rc == 0) {
                    uint64_t vfs_flags =
                        linux_vfs_lock_acquire();
                    int rc;
                    if (a2 == LINUX_AARCH64_F_GETFL) {
                        rc = vfs_file_get_append(file);
                        uint64_t result = (access & 3U) |
                            (vfs_file_get_nonblocking(file) ? LINUX_AARCH64_O_NONBLOCK : 0U) |
                            (rc > 0 ? LINUX_AARCH64_O_APPEND : 0U);
                        linux_vfs_lock_release(
                                               vfs_flags);
                        linux_aarch64_file_release(file);
                        return result;
                    }
                    rc = vfs_file_set_append(
                        file, (a3 & LINUX_AARCH64_O_APPEND) != 0);
                    if (rc == 0) vfs_file_set_nonblocking(file,
                        (a3 & LINUX_AARCH64_O_NONBLOCK) != 0);
                    linux_vfs_lock_release(
                                           vfs_flags);
                    linux_aarch64_file_release(file);
                    return rc == 0 ? 0 :
                        (uint64_t)(int64_t)-LINUX_A64_EIO;
                }
                flags = spin_lock_irqsave(&process->lock);
                int is_directory = process->dir_fds[a1] != NULL;
                uint32_t status = process->fd_open_flags[a1];
                int nonblocking = vfs_dir_get_nonblocking(process->dir_fds[a1]);
                if (is_directory && a2 == LINUX_AARCH64_F_SETFL)
                    vfs_dir_set_nonblocking(process->dir_fds[a1],
                        (a3 & LINUX_AARCH64_O_NONBLOCK) != 0);
                spin_unlock_irqrestore(&process->lock, flags);
                if (is_directory && a2 == LINUX_AARCH64_F_GETFL)
                    return (status & 3U) | (nonblocking ? LINUX_AARCH64_O_NONBLOCK : 0U);
                if (is_directory) return 0;
                return (uint64_t)(int64_t)-LINUX_A64_EBADF;
            }
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        }
        if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND) {
            if (a2 == LINUX_AARCH64_F_GETFL) {
                uint64_t local_flags = spin_lock_irqsave(
                    &linux_local_socket_lock);
                int nonblocking = socket->local_nonblocking;
                spin_unlock_irqrestore(&linux_local_socket_lock,
                                       local_flags);
                uint32_t access = socket->local_pipe_end == 1 ? 0U
                    : socket->local_pipe_end == 2
                        ? LINUX_AARCH64_O_WRONLY : 2U;
                linux_aarch64_socket_release(process, socket);
                return access | (nonblocking
                    ? LINUX_AARCH64_O_NONBLOCK : 0U);
            }
            if (a2 != LINUX_AARCH64_F_SETFL ||
                (a3 & ~(3ULL | LINUX_AARCH64_O_NONBLOCK | LINUX_AARCH64_O_LARGEFILE))) {
                linux_aarch64_socket_release(process, socket);
                return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
            }
            uint64_t local_flags = spin_lock_irqsave(
                &linux_local_socket_lock);
            socket->local_nonblocking =
                (a3 & LINUX_AARCH64_O_NONBLOCK) != 0;
            spin_unlock_irqrestore(&linux_local_socket_lock, local_flags);
            linux_aarch64_socket_release(process, socket);
            return 0;
        }
        int rc;
        if (a2 == LINUX_AARCH64_F_GETFL) {
            rc = lwip_fcntl(socket->lwip_fd, F_GETFL, 0);
            int error = rc < 0 ? *lwip_errno_location() : 0;
            uint64_t result = (uint64_t)(int64_t)(rc < 0
                ? -(error > 0 ? error : LINUX_A64_EIO)
                : (2U | ((rc & O_NONBLOCK)
                    ? LINUX_AARCH64_O_NONBLOCK : 0U)));
            linux_aarch64_socket_release(process, socket);
            return result;
        }
        if (a2 != LINUX_AARCH64_F_SETFL ||
            (a3 & ~(3ULL | LINUX_AARCH64_O_NONBLOCK | LINUX_AARCH64_O_LARGEFILE))) {
            linux_aarch64_socket_release(process, socket);
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        }
        rc = lwip_fcntl(socket->lwip_fd, F_SETFL,
            (a3 & LINUX_AARCH64_O_NONBLOCK) ? O_NONBLOCK : 0);
        int error = rc < 0 ? *lwip_errno_location() : 0;
        linux_aarch64_socket_release(process, socket);
        return (uint64_t)(int64_t)(rc < 0
            ? -(error > 0 ? error : LINUX_A64_EIO) : 0);
    }
    case LINUX_AARCH64_SYS_READV:
    case LINUX_AARCH64_SYS_WRITEV: {
        if (a3 > LINUX_A64_IOV_MAX)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        if (!a3) return 0;
        struct linux_aarch64_iovec { uint64_t base, length; } vectors[
            LINUX_A64_IOV_MAX];
        uint64_t vector_bytes = a3 * sizeof(vectors[0]);
        if (a2 > UINT64_MAX - vector_bytes ||
            copy_from_user(t, a2, vectors, vector_bytes) != 0)
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        int is_read = number == LINUX_AARCH64_SYS_READV;
        uint64_t total_length = 0;
        for (uint64_t i = 0; i < a3; ++i) {
            uint64_t length = vectors[i].length;
            if (vectors[i].base > UINT64_MAX - length)
                return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
            if (length > LINUX_A64_FILE_IO_MAX - total_length)
                return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
            if (length && !user_range(t, vectors[i].base, length, is_read))
                return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
            total_length += length;
        }
        if (!total_length) return 0;
        uint8_t *buffer = kmalloc((size_t)total_length);
        if (!buffer) return (uint64_t)(int64_t)-LINUX_A64_ENOMEM;
        if (!is_read) {
            uint64_t offset = 0;
            for (uint64_t i = 0; i < a3; ++i) {
                if (vectors[i].length &&
                    copy_from_user(t, vectors[i].base, buffer + offset,
                                   vectors[i].length) != 0) {
                    kfree(buffer);
                    return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
                }
                offset += vectors[i].length;
            }
        }

        uint64_t result;
        thread_linux_socket_t *socket =
            linux_aarch64_socket_acquire(t, a1);
        if (socket) {
            int transferred;
            int error = 0;
            if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND) {
                if ((is_read && socket->local_pipe_end == 2) ||
                    (!is_read && socket->local_pipe_end == 1)) {
                    transferred = -LINUX_A64_EBADF;
                    error = LINUX_A64_EBADF;
                } else {
                    int64_t local = is_read
                        ? linux_local_socket_read(socket, buffer,
                                                  (size_t)total_length)
                        : linux_local_socket_write(socket, buffer,
                                                   (size_t)total_length);
                    transferred = local < INT32_MIN || local > INT32_MAX
                        ? -LINUX_A64_EIO : (int)local;
                    if (transferred < 0) error = -transferred;
                }
            } else {
                transferred = is_read
                    ? lwip_recv(socket->lwip_fd, buffer,
                                (size_t)total_length, 0)
                    : lwip_send(socket->lwip_fd, buffer,
                                (size_t)total_length, 0);
                if (transferred < 0) error = *lwip_errno_location();
            }
            linux_aarch64_socket_release(t->linux_process, socket);
            result = (uint64_t)(int64_t)(transferred < 0
                ? -(error > 0 ? error : LINUX_A64_EIO) : transferred);
        } else if (!is_read && (a1 == 1 || a1 == 2) &&
                   linux_fd_is_console(t->linux_process, (uint32_t)a1)) {
            kconsole_write(buffer, (size_t)total_length);
            result = total_length;
        } else {
            vfs_file_t *file = NULL;
            uint32_t open_flags = 0;
            int acquire_rc = linux_aarch64_file_acquire(
                t, a1, &file, &open_flags);
            if (acquire_rc) {
                result = (uint64_t)(int64_t)acquire_rc;
            } else if (!(t->linux_process->vfs_rights &
                         (is_read ? THREAD_LINUX_VFS_READ
                                  : THREAD_LINUX_VFS_WRITE)) ||
                       (is_read &&
                        (open_flags & 3U) == LINUX_AARCH64_O_WRONLY) ||
                       (!is_read && !(open_flags & 3U))) {
                linux_aarch64_file_release(file);
                result = (uint64_t)(int64_t)-LINUX_A64_EACCES;
            } else {
                size_t transferred = 0;
                uint64_t vfs_flags =
                    linux_vfs_lock_acquire();
                int rc = is_read
                    ? vfs_read(file, buffer, (size_t)total_length,
                               &transferred)
                    : vfs_write(file, buffer, (size_t)total_length,
                                &transferred);
                linux_vfs_lock_release(vfs_flags);
                linux_aarch64_file_release(file);
                result = (uint64_t)(int64_t)(rc == 0
                    ? (int64_t)transferred : -LINUX_A64_EIO);
            }
        }

        if (is_read && (int64_t)result >= 0) {
            uint64_t remaining = result;
            uint64_t offset = 0;
            for (uint64_t i = 0; i < a3 && remaining; ++i) {
                uint64_t amount = vectors[i].length;
                if (amount > remaining) amount = remaining;
                if (amount && copy_to_user(t, vectors[i].base,
                                           buffer + offset, amount) != 0) {
                    result = offset ? offset
                                    : (uint64_t)(int64_t)-LINUX_A64_EFAULT;
                    break;
                }
                offset += vectors[i].length;
                remaining -= amount;
            }
        }
        kfree(buffer);
        return result;
    }
    case LINUX_AARCH64_SYS_PREAD64:
        return linux_aarch64_pread_write(t, a1, a2, a3, a4, 0);
    case LINUX_AARCH64_SYS_PWRITE64:
        return linux_aarch64_pread_write(t, a1, a2, a3, a4, 1);
    case LINUX_AARCH64_SYS_READ: {
        int64_t eventfd_result = linux_eventfd_io(
            t, a1, a2, a3, 0);
        if (eventfd_result != INT64_MIN)
            return (uint64_t)eventfd_result;
        if (!t->linux_process)
            return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        if (a3 > 64U * 1024U || a2 > UINT64_MAX - a3)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        if (a3 && !user_range(t, a2, a3, 1))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        thread_linux_socket_t *socket =
            linux_aarch64_socket_acquire(t, a1);
        if (socket) {
            if (socket->local_pipe_end == 2) {
                linux_aarch64_socket_release(t->linux_process, socket);
                return (uint64_t)(int64_t)-LINUX_A64_EBADF;
            }
            uint8_t *buffer = a3 ? kmalloc((size_t)a3) : NULL;
            if (a3 && !buffer) {
                linux_aarch64_socket_release(t->linux_process, socket);
                return (uint64_t)(int64_t)-LINUX_A64_ENOMEM;
            }
            int received;
            int error = 0;
            if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND) {
                int64_t local = linux_local_socket_read(
                    socket, buffer, (size_t)a3);
                received = local < INT32_MIN || local > INT32_MAX
                    ? -LINUX_A64_EIO : (int)local;
                if (received < 0) error = -received;
            } else {
                received = lwip_recv(socket->lwip_fd, buffer,
                                     (size_t)a3, 0);
                if (received < 0) error = *lwip_errno_location();
            }
            linux_aarch64_socket_release(t->linux_process, socket);
            if (received >= 0 &&
                copy_to_user(t, a2, buffer, (uint32_t)received) != 0)
                received = -LINUX_A64_EFAULT;
            if (buffer) kfree(buffer);
            return (uint64_t)(int64_t)(received < 0
                ? (received == -LINUX_A64_EFAULT ? received
                   : -(error > 0 ? error : LINUX_A64_EIO))
                : received);
        }
        if (!t->linux_process ||
            !(t->linux_process->vfs_rights & THREAD_LINUX_VFS_READ))
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        vfs_file_t *file = NULL;
        uint32_t open_flags = 0;
        int acquire_rc = linux_aarch64_file_acquire(t, a1, &file,
                                                     &open_flags);
        if (acquire_rc) return (uint64_t)(int64_t)acquire_rc;
        if ((open_flags & 3U) == LINUX_AARCH64_O_WRONLY) {
            linux_aarch64_file_release(file);
            return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        }
        uint8_t buffer[256];
        uint64_t total = 0;
        while (total < a3) {
            size_t amount = (size_t)(a3 - total);
            if (amount > sizeof(buffer)) amount = sizeof(buffer);
            size_t received = 0;
            uint64_t vfs_flags =
                linux_vfs_lock_acquire();
            int read_rc = vfs_read(file, buffer, amount, &received);
            linux_vfs_lock_release(vfs_flags);
            if (read_rc != 0) {
                linux_aarch64_file_release(file);
                return total ? total : (uint64_t)(int64_t)-LINUX_A64_EIO;
            }
            if (!received) break;
            if (copy_to_user(t, a2 + total, buffer, received) != 0) {
                linux_aarch64_file_release(file);
                return total ? total :
                    (uint64_t)(int64_t)-LINUX_A64_EFAULT;
            }
            total += received;
            if (received < amount) break;
        }
        linux_aarch64_file_release(file);
        return total;
    }
    case LINUX_AARCH64_SYS_LSEEK: {
        if (!t || !t->linux_process)
            return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        if (a1 < 3 &&
            linux_fd_is_console(t->linux_process, (uint32_t)a1)) {
            thread_linux_process_t *process = t->linux_process;
            uint64_t flags = spin_lock_irqsave(&process->lock);
            int valid = (process->stdio_open_mask & (1U << a1)) != 0;
            spin_unlock_irqrestore(&process->lock, flags);
            return valid ? (uint64_t)(int64_t)-LINUX_A64_ESPIPE
                         : (uint64_t)(int64_t)-LINUX_A64_EBADF;
        }
        thread_linux_socket_t *socket =
            linux_aarch64_socket_acquire(t, a1);
        if (socket) {
            linux_aarch64_socket_release(t->linux_process, socket);
            return (uint64_t)(int64_t)-LINUX_A64_ESPIPE;
        }
        vfs_file_t *file = NULL;
        int acquire_rc = linux_aarch64_file_acquire(t, a1, &file, NULL);
        if (acquire_rc) return (uint64_t)(int64_t)acquire_rc;
        uint64_t vfs_flags = linux_vfs_lock_acquire();
        vfs_node_info_t file_info;
        if (vfs_fstat(file, &file_info) != 0) {
            linux_vfs_lock_release(vfs_flags);
            linux_aarch64_file_release(file);
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        }
        if (file_info.flags & VFS_NODE_CHARACTER) {
            linux_vfs_lock_release(vfs_flags);
            linux_aarch64_file_release(file);
            return (uint64_t)(int64_t)-LINUX_A64_ESPIPE;
        }
        uint64_t base = 0;
        int rc = 0;
        if (a3 == LINUX_AARCH64_SEEK_CUR) {
            base = vfs_tell(file);
            if (base == UINT64_MAX || base > INT64_MAX) rc = -1;
        } else if (a3 == LINUX_AARCH64_SEEK_END) {
            vfs_node_info_t info;
            if (vfs_fstat(file, &info) != 0 || info.size > INT64_MAX)
                rc = -1;
            else
                base = info.size;
        } else if (a3 != LINUX_AARCH64_SEEK_SET) {
            rc = -1;
        }
        int64_t displacement = (int64_t)a2;
        uint64_t target = base;
        if (rc == 0) {
            if (displacement < 0) {
                uint64_t magnitude = (uint64_t)(-(displacement + 1)) + 1;
                if (magnitude > base) rc = -1;
                else target = base - magnitude;
            } else if ((uint64_t)displacement >
                       (uint64_t)INT64_MAX - base) {
                rc = -1;
            } else {
                target = base + (uint64_t)displacement;
            }
        }
        if (rc == 0 && vfs_seek(file, target) != 0) rc = -1;
        linux_vfs_lock_release(vfs_flags);
        linux_aarch64_file_release(file);
        return rc == 0 ? target : (uint64_t)(int64_t)-LINUX_A64_EINVAL;
    }
    case LINUX_AARCH64_SYS_UNLINKAT: {
        const uint64_t at_removedir = 0x200U;
        if (!t->linux_process || (a3 & ~at_removedir))
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_WRITE))
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        char path[4096];
        int path_rc = linux_aarch64_copy_path_at(t, a1, a2, path);
        if (path_rc) return (uint64_t)(int64_t)path_rc;
        if (!linux_vfs_write_path_allowed(t->linux_process, path))
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        uint64_t vfs_flags = linux_vfs_lock_acquire();
        vfs_node_info_t info;
        int rc = vfs_stat(path, &info);
        if (rc != 0) {
            linux_vfs_lock_release(vfs_flags);
            return (uint64_t)(int64_t)-2;
        }
        int is_directory = (info.flags & VFS_NODE_DIRECTORY) != 0;
        if (is_directory != ((a3 & at_removedir) != 0)) {
            linux_vfs_lock_release(vfs_flags);
            return (uint64_t)(int64_t)-(is_directory ? 21 : 20);
        }
        rc = vfs_unlink(path);
        linux_vfs_lock_release(vfs_flags);
        return rc == 0 ? 0 : (uint64_t)(int64_t)-LINUX_A64_EIO;
    }
    case LINUX_AARCH64_SYS_STATFS: {
        if (!t->linux_process ||
            !(t->linux_process->vfs_rights & THREAD_LINUX_VFS_READ))
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        if (!user_range(t, a2, sizeof(linux_statfs_t), 1))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        char path[4096];
        int path_rc = linux_aarch64_copy_path_at(
            t, LINUX_AARCH64_AT_FDCWD, a1, path);
        if (path_rc) return (uint64_t)(int64_t)path_rc;
        vfs_fs_info_t info;
        uint64_t lock_flags = linux_vfs_lock_acquire();
        int rc = vfs_statfs(path, &info);
        linux_vfs_lock_release(lock_flags);
        if (rc != 0) return (uint64_t)(int64_t)-LINUX_A64_ENOENT;
        linux_statfs_t result;
        linux_statfs_from_vfs(&info, &result);
        return copy_to_user(t, a2, &result, sizeof(result)) == 0
                   ? 0 : (uint64_t)(int64_t)-LINUX_A64_EFAULT;
    }
    case LINUX_AARCH64_SYS_FSTATFS: {
        if (!t->linux_process ||
            !(t->linux_process->vfs_rights & THREAD_LINUX_VFS_READ))
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        if (!user_range(t, a2, sizeof(linux_statfs_t), 1))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        if (a1 >= THREAD_LINUX_FD_LIMIT ||
            (a1 < 3 && !linux_fd_in_use(t->linux_process, (uint32_t)a1)))
            return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        thread_linux_process_t *process = t->linux_process;
        uint64_t process_flags = spin_lock_irqsave(&process->lock);
        vfs_file_t *file = process->fds[a1];
        vfs_dir_t *directory = process->dir_fds[a1];
        if (file && vfs_file_retain(file) != 0) file = 0;
        if (!file && directory && vfs_dir_retain(directory) != 0)
            directory = 0;
        int socket_fd = process->sockets[a1] != 0;
        spin_unlock_irqrestore(&process->lock, process_flags);
        if (socket_fd) return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        vfs_fs_info_t info;
        int rc = -1;
        uint64_t lock_flags = linux_vfs_lock_acquire();
        if (file) {
            rc = vfs_fstatfs(file, &info);
            (void)vfs_close(file);
        } else if (directory) {
            char path[4096];
            rc = vfs_dir_path(directory, path, sizeof(path));
            if (rc == 0) rc = vfs_statfs(path, &info);
            (void)vfs_closedir(directory);
        }
        linux_vfs_lock_release(lock_flags);
        if (rc != 0) return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        linux_statfs_t result;
        linux_statfs_from_vfs(&info, &result);
        return copy_to_user(t, a2, &result, sizeof(result)) == 0
                   ? 0 : (uint64_t)(int64_t)-LINUX_A64_EFAULT;
    }
    case LINUX_AARCH64_SYS_STATX: {
        const uint64_t allowed_flags =
            LINUX_AARCH64_AT_SYMLINK_NOFOLLOW |
            LINUX_AARCH64_AT_NO_AUTOMOUNT |
            LINUX_AARCH64_AT_EMPTY_PATH |
            LINUX_AARCH64_AT_STATX_SYNC_TYPE;
        if (!t || !t->linux_process || (a3 & ~allowed_flags) ||
            (a3 & LINUX_AARCH64_AT_STATX_SYNC_TYPE) ==
                LINUX_AARCH64_AT_STATX_SYNC_TYPE)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_READ))
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;

        char relative[4096];
        if (copy_user_string(t, a2, relative, sizeof(relative)) != 0)
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        vfs_node_info_t info = {0};
        int rc;
        if (!relative[0]) {
            if (!(a3 & LINUX_AARCH64_AT_EMPTY_PATH))
                return (uint64_t)(int64_t)-LINUX_A64_ENOENT;
            if (a1 == LINUX_AARCH64_AT_FDCWD) {
                uint64_t lock_flags = linux_vfs_lock_acquire();
                memcpy(relative, t->linux_process->cwd, sizeof(relative));
                if (!linux_vfs_path_allowed(t->linux_process, relative)) {
                    linux_vfs_lock_release(lock_flags);
                    return (uint64_t)(int64_t)-LINUX_A64_EACCES;
                }
                rc = vfs_stat(relative, &info);
                linux_vfs_lock_release(lock_flags);
                if (rc != 0) rc = -LINUX_A64_ENOENT;
            } else {
                rc = linux_aarch64_stat_fd(t, a1, &info);
            }
        } else {
            char path[4096];
            int path_rc = linux_aarch64_copy_path_at(t, a1, a2, path);
            if (path_rc != 0)
                return (uint64_t)(int64_t)path_rc;
            uint64_t lock_flags = linux_vfs_lock_acquire();
            rc = vfs_stat(path, &info);
            linux_vfs_lock_release(lock_flags);
            if (rc != 0) rc = -LINUX_A64_ENOENT;
        }
        if (rc != 0)
            return (uint64_t)(int64_t)(rc < -1 ? rc : -LINUX_A64_ENOENT);
        linux_statx_t result;
        rc = linux_statx_from_info(&info, 1, &result);
        if (rc != 0) return (uint64_t)(int64_t)rc;
        return copy_to_user(t, a5, &result, sizeof(result)) == 0
                   ? 0 : (uint64_t)(int64_t)-LINUX_A64_EFAULT;
    }
    case LINUX_AARCH64_SYS_NEWFSTATAT: {
        const uint64_t allowed_flags = LINUX_AARCH64_AT_NO_AUTOMOUNT |
                                       LINUX_AARCH64_AT_EMPTY_PATH |
                                       LINUX_AARCH64_AT_SYMLINK_NOFOLLOW;
        if (!t->linux_process || (a4 & ~allowed_flags))
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_READ))
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        if (!user_range(t, a3, sizeof(linux_aarch64_stat_t), 1))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        char path[4096];
        vfs_node_info_t info;
        char relative[4096];
        int path_rc = copy_user_string(t, a2, relative, sizeof(relative));
        if (path_rc != 0)
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        int rc;
        if (!relative[0] && (a4 & LINUX_AARCH64_AT_EMPTY_PATH)) {
            if (a1 == LINUX_AARCH64_AT_FDCWD) {
                uint64_t cwd_flags =
                    linux_vfs_lock_acquire();
                memcpy(path, t->linux_process->cwd, sizeof(path));
                if (!linux_vfs_path_allowed(t->linux_process, path)) {
                    linux_vfs_lock_release(cwd_flags);
                    return (uint64_t)(int64_t)-LINUX_A64_EACCES;
                }
                rc = vfs_stat(path, &info);
                linux_vfs_lock_release(cwd_flags);
                if (rc != 0) rc = -LINUX_A64_ENOENT;
            } else {
                rc = linux_aarch64_stat_fd(t, a1, &info);
            }
        } else if (!relative[0]) {
            return (uint64_t)(int64_t)-LINUX_A64_ENOENT;
        } else {
            path_rc = linux_aarch64_copy_path_at(t, a1, a2, path);
            if (path_rc) return (uint64_t)(int64_t)path_rc;
            uint64_t vfs_flags =
                linux_vfs_lock_acquire();
            rc = vfs_stat(path, &info);
            linux_vfs_lock_release(vfs_flags);
            if (rc != 0) rc = -LINUX_A64_ENOENT;
        }
        if (rc != 0)
            return (uint64_t)(int64_t)(rc < -1 ? rc : -LINUX_A64_ENOENT);
        linux_aarch64_stat_t result;
        rc = linux_aarch64_stat_from_info(&info, &result);
        if (rc != 0) return (uint64_t)(int64_t)rc;
        return copy_to_user(t, a3, &result, sizeof(result)) == 0
                   ? 0 : (uint64_t)(int64_t)-LINUX_A64_EFAULT;
    }
    case LINUX_AARCH64_SYS_FSTAT: {
        if (!t->linux_process)
            return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_READ))
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        if (!user_range(t, a2, sizeof(linux_aarch64_stat_t), 1))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        vfs_node_info_t info;
        int rc = linux_aarch64_stat_fd(t, a1, &info);
        if (rc != 0) return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        linux_aarch64_stat_t result;
        rc = linux_aarch64_stat_from_info(&info, &result);
        if (rc != 0) return (uint64_t)(int64_t)rc;
        return copy_to_user(t, a2, &result, sizeof(result)) == 0
                   ? 0 : (uint64_t)(int64_t)-LINUX_A64_EFAULT;
    }
    case LINUX_AARCH64_SYS_MKDIRAT: {
        if (!t->linux_process)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_WRITE))
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        char path[4096];
        int path_rc = linux_aarch64_copy_path_at(t, a1, a2, path);
        if (path_rc) return (uint64_t)(int64_t)path_rc;
        if (!linux_vfs_write_path_allowed(t->linux_process, path))
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        uint64_t vfs_flags = linux_vfs_lock_acquire();
        vfs_node_info_t existing;
        if (vfs_stat(path, &existing) == 0) {
            linux_vfs_lock_release(vfs_flags);
            return (uint64_t)(int64_t)-LINUX_EEXIST;
        }
        int rc = vfs_mkdir(path);
        linux_vfs_lock_release(vfs_flags);
        return rc == 0 ? 0 : (uint64_t)(int64_t)-LINUX_A64_EIO;
    }
    case LINUX_AARCH64_SYS_RENAMEAT:
    case LINUX_AARCH64_SYS_RENAMEAT2: {
        if (number == LINUX_AARCH64_SYS_RENAMEAT2 && a5 > 1U)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        if (!t->linux_process)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_WRITE))
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        char *paths = kmalloc(8192);
        if (!paths) return (uint64_t)(int64_t)-LINUX_A64_ENOMEM;
        char *old_path = paths;
        char *new_path = paths + 4096;
        int old_rc = linux_aarch64_copy_path_at(t, a1, a2, old_path);
        if (old_rc) {
            kfree(paths);
            return (uint64_t)(int64_t)old_rc;
        }
        int new_rc = linux_aarch64_copy_path_at(t, a3, a4, new_path);
        if (new_rc) {
            kfree(paths);
            return (uint64_t)(int64_t)new_rc;
        }
        if (!linux_vfs_write_path_allowed(t->linux_process, old_path) ||
            !linux_vfs_write_path_allowed(t->linux_process, new_path)) {
            kfree(paths);
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        }
        uint64_t vfs_flags = linux_vfs_lock_acquire();
        int rc = number == LINUX_AARCH64_SYS_RENAMEAT2 && (a5 & 1U)
            ? vfs_rename_noreplace(old_path, new_path)
            : vfs_rename(old_path, new_path);
        linux_vfs_lock_release(vfs_flags);
        kfree(paths);
        return rc == 0 ? 0 : (uint64_t)(int64_t)-
            (rc == VFS_RENAME_EXISTS ? LINUX_EEXIST :
             rc == VFS_RENAME_CROSS_DEVICE ? LINUX_ERRNO_EXDEV : LINUX_A64_EIO);
    }
    case LINUX_AARCH64_SYS_FSYNC:
    case LINUX_AARCH64_SYS_FDATASYNC: {
        vfs_file_t *file = NULL;
        uint32_t open_flags = 0;
        int acquire_rc = linux_aarch64_file_acquire(t, a1, &file,
                                                     &open_flags);
        if (acquire_rc) return (uint64_t)(int64_t)acquire_rc;
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_WRITE) ||
            !(open_flags & 3U)) {
            linux_aarch64_file_release(file);
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        }
        uint64_t vfs_flags = linux_vfs_lock_acquire();
        int rc = vfs_sync(file,
                          number == LINUX_AARCH64_SYS_FDATASYNC);
        linux_vfs_lock_release(vfs_flags);
        linux_aarch64_file_release(file);
        return rc == 0 ? 0 : (uint64_t)(int64_t)-LINUX_A64_EIO;
    }
    case LINUX_AARCH64_SYS_FALLOCATE:
        return linux_fallocate(t, a1, a2, a3, a4);
    case LINUX_AARCH64_SYS_FTRUNCATE: {
        if (!t->linux_process)
            return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        if ((int64_t)a2 < 0)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        uint64_t process_flags = spin_lock_irqsave(&t->linux_process->lock);
        int is_directory = a1 >= 3 && a1 < THREAD_LINUX_FD_LIMIT &&
                           t->linux_process->dir_fds[a1] != NULL;
        spin_unlock_irqrestore(&t->linux_process->lock, process_flags);
        if (is_directory)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        vfs_file_t *file = NULL;
        uint32_t open_flags = 0;
        int acquire_rc = linux_aarch64_file_acquire(t, a1, &file,
                                                   &open_flags);
        if (acquire_rc) return (uint64_t)(int64_t)acquire_rc;
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_WRITE) &&
            !vfs_file_is_memfd(file)) {
            linux_aarch64_file_release(file);
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        }
        if (!(open_flags & 3U)) {
            linux_aarch64_file_release(file);
            return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        }
        uint64_t vfs_flags = linux_vfs_lock_acquire();
        int rc = vfs_truncate(file, a2);
        linux_vfs_lock_release(vfs_flags);
        linux_aarch64_file_release(file);
        return rc == 0 ? 0 : (uint64_t)(int64_t)-LINUX_A64_EIO;
    }
    case LINUX_AARCH64_SYS_TRUNCATE: {
        if (!t->linux_process)
            return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        if ((int64_t)a2 < 0)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_WRITE))
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        char path[4096];
        int path_rc = linux_aarch64_copy_path_at(
            t, LINUX_AARCH64_AT_FDCWD, a1, path);
        if (path_rc) return (uint64_t)(int64_t)path_rc;
        if (!linux_vfs_write_path_allowed(t->linux_process, path))
            return (uint64_t)(int64_t)-LINUX_A64_EACCES;
        vfs_file_t *file = NULL;
        uint64_t vfs_flags = linux_vfs_lock_acquire();
        vfs_node_info_t info;
        int rc = vfs_stat(path, &info);
        if (rc != 0) {
            linux_vfs_lock_release(vfs_flags);
            return (uint64_t)(int64_t)-LINUX_A64_ENOENT;
        }
        if (rc == 0 && (info.flags & VFS_NODE_DIRECTORY)) {
            linux_vfs_lock_release(vfs_flags);
            return (uint64_t)(int64_t)-LINUX_A64_EISDIR;
        }
        rc = vfs_open(path, VFS_OPEN_WRITE, &file);
        if (rc == 0) rc = vfs_truncate(file, a2);
        if (file && vfs_close(file) != 0) rc = -1;
        linux_vfs_lock_release(vfs_flags);
        if (rc == 0) return 0;
        return (uint64_t)(int64_t)-LINUX_A64_EIO;
    }
    case LINUX_AARCH64_SYS_SCHED_YIELD:
        sched_sleep_ticks(1);
        return 0;
    case LINUX_AARCH64_SYS_SCHED_GETAFFINITY: {
        int64_t pid = (int64_t)a1;
        /* See the x86-64 case: Linux accepts oversized CPU-mask buffers and
         * returns cpumask_size() bytes.  libnuma probes with 512-byte masks. */
        if (pid < INT32_MIN || pid > INT32_MAX || a2 < sizeof(uint64_t) || !a3)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        uint64_t mask = 0;
        int rc = sched_linux_get_affinity(t, (int32_t)pid, &mask);
        if (rc != 0) return (uint64_t)(int64_t)rc;
        if (copy_to_user(t, a3, &mask, sizeof(mask)) != 0)
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        return sizeof(mask);
    }
    case LINUX_AARCH64_SYS_SCHED_SETAFFINITY: {
        int64_t pid = (int64_t)a1;
        if (pid < INT32_MIN || pid > INT32_MAX || a2 < sizeof(uint64_t) || !a3)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        uint64_t requested = 0;
        if (copy_from_user(t, a3, &requested, sizeof(requested)) != 0)
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        int rc = sched_linux_set_affinity(t, (int32_t)pid, requested);
        return rc == 0 ? 0 : (uint64_t)(int64_t)rc;
    }
    case LINUX_AARCH64_SYS_UNAME: {
        const linux_aarch64_utsname_t name = {
            .sysname = "Linux",
            .nodename = "localhost",
            .release = "0.1.0",
            .version = "OS",
            .machine = "aarch64",
            .domainname = "localdomain",
        };
        return copy_to_user(t, a1, &name, sizeof(name)) == 0
                   ? 0 : (uint64_t)(int64_t)-LINUX_A64_EFAULT;
    }
    case LINUX_AARCH64_SYS_SYSINFO: {
        uint64_t used_pages = 0, total_pages = 0;
        pmm_stats(&used_pages, &total_pages);
        linux_aarch64_sysinfo_t info = {0};
        info.uptime = (int64_t)(apic_ticks() / KERNEL_CLOCK_TICK_HZ);
        info.totalram = total_pages;
        info.freeram = total_pages > used_pages
                           ? total_pages - used_pages : 0;
        info.procs = sched_user_process_count();
        info.mem_unit = PAGE_SIZE;
        return copy_to_user(t, a1, &info, sizeof(info)) == 0
                   ? 0 : (uint64_t)(int64_t)-LINUX_A64_EFAULT;
    }
    case LINUX_AARCH64_SYS_GETRLIMIT:
    case LINUX_AARCH64_SYS_PRLIMIT64: {
        uint64_t resource = number == LINUX_AARCH64_SYS_GETRLIMIT ? a1 : a2;
        uint64_t old_limit = number == LINUX_AARCH64_SYS_GETRLIMIT ? a2 : a4;
        if (number == LINUX_AARCH64_SYS_PRLIMIT64) {
            if (a1 != 0 && a1 != (t->group_id ? t->group_id : t->id))
                return (uint64_t)(int64_t)-LINUX_A64_ESRCH;
            if (a3) return (uint64_t)(int64_t)-LINUX_A64_EPERM;
            if (!old_limit) return 0;
        }
        if (resource > 15)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        uint64_t limit = UINT64_MAX;
        switch (resource) {
        case 2: limit = 16ULL * 1024 * 1024; break; /* RLIMIT_DATA */
        case 3: limit = LINUX_USER_STACK_PAGES * PAGE_SIZE; break; /* RLIMIT_STACK */
        case 4: limit = 0; break; /* RLIMIT_CORE */
        case 7: limit = THREAD_LINUX_FD_LIMIT; break; /* RLIMIT_NOFILE */
        case 8: limit = THREAD_LINUX_LOCKED_PAGE_LIMIT * PAGE_SIZE; break;
        default: break;
        }
        linux_aarch64_rlimit_t value = {limit, limit};
        return copy_to_user(t, old_limit, &value, sizeof(value)) == 0
                   ? 0 : (uint64_t)(int64_t)-LINUX_A64_EFAULT;
    }
    case LINUX_AARCH64_SYS_BRK: {
        thread_linux_process_t *process = t->linux_process;
        if (!process)
            return 0;
        uint64_t map_flags = linux_mmap_lock_idle(process);
        if (!process->brk_base || process->brk_base >= process->brk_limit) {
            spin_unlock_irqrestore(&process->mmap_lock, map_flags);
            return 0;
        }
        if (!a1) {
            uint64_t current = process->brk_current;
            spin_unlock_irqrestore(&process->mmap_lock, map_flags);
            return current;
        }
        if (a1 < process->brk_base || a1 > process->brk_limit) {
            uint64_t current = process->brk_current;
            spin_unlock_irqrestore(&process->mmap_lock, map_flags);
            return current;
        }
        uint64_t new_pages = (a1 - process->brk_base) / PAGE_SIZE +
            (((a1 - process->brk_base) % PAGE_SIZE) != 0);
        uint64_t old_pages = process->brk_pages;
        uint64_t old_break = process->brk_current;
        if (!linux_process_memory_budget_ok(process->mmap_pages,
                                           new_pages, 0)) {
            spin_unlock_irqrestore(&process->mmap_lock, map_flags);
            return old_break;
        }
        process->mmap_busy = 1;
        spin_unlock_irqrestore(&process->mmap_lock, map_flags);
        if (new_pages > old_pages) {
            uint64_t mapped = 0;
            while (old_pages + mapped < new_pages) {
                uint64_t address = process->brk_base +
                    (old_pages + mapped) * PAGE_SIZE;
                uint64_t frame = pmm_alloc_user_frames(1);
                if (!frame) break;
                if (vmm_map_user_owned(t->pml4, address, frame, 1) != 0) {
                    pmm_free_frames(frame, 1);
                    break;
                }
                ++mapped;
            }
            if (old_pages + mapped != new_pages) {
                while (mapped) {
                    --mapped;
                    uint64_t address = process->brk_base +
                        (old_pages + mapped) * PAGE_SIZE;
                    if (vmm_unmap_user_owned_range(t->pml4, address, 1) != 0)
                        kpanic("AArch64 linux brk rollback failed");
                }
                linux_mmap_busy_clear(process);
                return old_break;
            }
        } else {
            for (uint64_t page = old_pages; page > new_pages; --page) {
                uint64_t address = process->brk_base + (page - 1) * PAGE_SIZE;
                if (vmm_unmap_user_owned_range(t->pml4, address, 1) != 0) {
                    linux_mmap_busy_clear(process);
                    kpanic("AArch64 linux brk lost owned page while shrinking");
                }
            }
        }
        map_flags = spin_lock_irqsave(&process->mmap_lock);
        process->brk_pages = new_pages;
        process->brk_current = a1;
        ++process->mmap_generation;
        process->mmap_busy = 0;
        spin_unlock_irqrestore(&process->mmap_lock, map_flags);
        return a1;
    }
    case LINUX_AARCH64_SYS_MMAP: {
        thread_linux_process_t *process = t->linux_process;
        const uint64_t supported_flags = LINUX_AARCH64_MAP_SHARED |
                                         LINUX_AARCH64_MAP_PRIVATE |
                                         LINUX_AARCH64_MAP_ANONYMOUS |
                                         LINUX_AARCH64_MAP_FIXED;
        uint64_t sharing_flags = a4 & (LINUX_AARCH64_MAP_PRIVATE |
                                       LINUX_AARCH64_MAP_SHARED);
        if (!process)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        if (a2 > 64ULL * 1024 * 1024) {
            kprintf("AArch64 mmap request exceeds per-call cap: bytes=%lu cap=%lu\n",
                    a2, 64ULL * 1024 * 1024);
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        }
        if (!a2 ||
            a2 > UINT64_MAX - (PAGE_SIZE - 1) ||
            (a3 & ~(LINUX_AARCH64_PROT_READ | LINUX_AARCH64_PROT_WRITE |
                    LINUX_AARCH64_PROT_EXEC)))
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        if ((a4 & ~supported_flags) ||
            !sharing_flags ||
            sharing_flags == (LINUX_AARCH64_MAP_PRIVATE |
                              LINUX_AARCH64_MAP_SHARED) ||
            (!(a4 & LINUX_AARCH64_MAP_ANONYMOUS) &&
             (a5 < 3 || a5 >= THREAD_LINUX_FD_LIMIT ||
              (a6 & (PAGE_SIZE - 1)))))
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        int file_shared = !(a4 & LINUX_AARCH64_MAP_ANONYMOUS) &&
                          sharing_flags == LINUX_AARCH64_MAP_SHARED;
        uint64_t pages = (a2 + PAGE_SIZE - 1) / PAGE_SIZE;
        uint64_t bytes = pages * PAGE_SIZE;
        uint64_t map_flags = linux_mmap_lock_idle(process);
        if (linux_mmap_reserve_slots(process, 2) != 0) {
            spin_unlock_irqrestore(&process->mmap_lock, map_flags);
            return (uint64_t)(int64_t)-LINUX_A64_ENOMEM;
        }
        process->mmap_busy = 1;
        uint32_t slot = THREAD_LINUX_MMAP_LIMIT;
        for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
            if (!process->mmaps[i].pages) { slot = i; break; }
        }
        const uint64_t map_base = 0x0000000100000000ULL;
        const uint64_t map_top = 0x0000700000000000ULL;
        int fixed = (a4 & LINUX_AARCH64_MAP_FIXED) != 0;
        uint64_t candidate = fixed ? a1 :
            (a1 ? (a1 & ~(PAGE_SIZE - 1)) : process->mmap_next_address);
        if (fixed && ((candidate & (PAGE_SIZE - 1)) || candidate < map_base ||
                      candidate > map_top - bytes)) {
            process->mmap_busy = 0;
            spin_unlock_irqrestore(&process->mmap_lock, map_flags);
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        }
        if (!fixed && (candidate < map_base || candidate > map_top - bytes))
            candidate = map_base;

        int merge_private = !fixed && !a1 &&
            (a4 & LINUX_AARCH64_MAP_ANONYMOUS) &&
            sharing_flags == LINUX_AARCH64_MAP_PRIVATE;
        /* MAP_FIXED may replace only mappings owned by this Linux mmap
         * tracker (such as an mlibc DSO reservation). Never let it replace
         * the ELF image, stack, or kernel-managed mappings. */
        uint32_t replace_slot = THREAD_LINUX_MMAP_LIMIT;
        uint32_t split_slot = THREAD_LINUX_MMAP_LIMIT;
        if (fixed) {
            uint64_t requested_end = candidate + bytes;
            for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
                thread_linux_mmap_region_t *region = &process->mmaps[i];
                if (!region->pages) continue;
                uint64_t region_end = region->address + region->pages * PAGE_SIZE;
                if (candidate >= region_end || region->address >= requested_end)
                    continue;
                if (region->flags & THREAD_LINUX_MMAP_FILE_SHARED) {
                    process->mmap_busy = 0;
                    spin_unlock_irqrestore(&process->mmap_lock, map_flags);
                    return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
                }
                if (replace_slot != THREAD_LINUX_MMAP_LIMIT ||
                    candidate < region->address || requested_end > region_end) {
                    process->mmap_busy = 0;
                    spin_unlock_irqrestore(&process->mmap_lock, map_flags);
                    return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
                }
                replace_slot = i;
            }
            if (replace_slot != THREAD_LINUX_MMAP_LIMIT) {
                thread_linux_mmap_region_t *region = &process->mmaps[replace_slot];
                uint64_t region_end = region->address + region->pages * PAGE_SIZE;
                uint64_t left_pages = (candidate - region->address) / PAGE_SIZE;
                uint64_t right_pages = (region_end - requested_end) / PAGE_SIZE;
                if (left_pages && right_pages) {
                    for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
                        if (!process->mmaps[i].pages && i != slot) {
                            split_slot = i;
                            break;
                        }
                    }
                    if (split_slot == THREAD_LINUX_MMAP_LIMIT) {
                        process->mmap_busy = 0;
                        spin_unlock_irqrestore(&process->mmap_lock, map_flags);
                        return (uint64_t)(int64_t)-LINUX_A64_ENOMEM;
                    }
                }
            }
        }
        if (slot == THREAD_LINUX_MMAP_LIMIT &&
            replace_slot != THREAD_LINUX_MMAP_LIMIT &&
            process->mmaps[replace_slot].address == candidate &&
            process->mmaps[replace_slot].pages == pages)
            slot = replace_slot;
        if (slot == THREAD_LINUX_MMAP_LIMIT &&
            (!merge_private || !linux_mmap_private_tail(
                 process, candidate, pages, (uint32_t)a3))) {
            process->mmap_busy = 0;
            spin_unlock_irqrestore(&process->mmap_lock, map_flags);
            return (uint64_t)(int64_t)-LINUX_A64_ENOMEM;
        }
        uint64_t replaced_pages = replace_slot != THREAD_LINUX_MMAP_LIMIT
            ? pages : 0;
        uint64_t accounted_mmaps = process->mmap_pages - replaced_pages;
        if (process->mmap_pages < replaced_pages ||
            !linux_process_memory_budget_ok(accounted_mmaps,
                                            process->brk_pages, pages)) {
            kprintf("AArch64 mmap process limit: request=%lu current=%lu brk=%lu limit=%u\n",
                    pages, accounted_mmaps, process->brk_pages,
                    THREAD_LINUX_MEMORY_PAGE_LIMIT);
            process->mmap_busy = 0;
            spin_unlock_irqrestore(&process->mmap_lock, map_flags);
            return (uint64_t)(int64_t)-LINUX_A64_ENOMEM;
        }
        uint64_t map_generation = process->mmap_generation;
        spin_unlock_irqrestore(&process->mmap_lock, map_flags);

        vfs_file_t *shared_file = NULL;
        if (file_shared) {
            uint64_t fd_flags = spin_lock_irqsave(&process->lock);
            shared_file = process->fds[a5];
            uint32_t access = process->fd_open_flags[a5] & 3U;
            int fd_exists = shared_file != NULL;
            int can_read = access != LINUX_AARCH64_O_WRONLY;
            int can_write = access != 0;
            if (!shared_file || !can_read ||
                ((a3 & LINUX_AARCH64_PROT_WRITE) && !can_write) ||
                vfs_file_retain(shared_file) != 0)
                shared_file = NULL;
            spin_unlock_irqrestore(&process->lock, fd_flags);
            if (!shared_file) {
                linux_mmap_busy_clear(process);
                return (uint64_t)(int64_t)(fd_exists && (!can_read ||
                    ((a3 & LINUX_AARCH64_PROT_WRITE) && !can_write))
                    ? -LINUX_A64_EACCES : -LINUX_A64_EBADF);
            }
        }

        uint64_t *phys_pages = kmalloc((size_t)pages * sizeof(*phys_pages));
        if (!phys_pages) {
            linux_aarch64_file_release(shared_file);
            linux_mmap_busy_clear(process);
            return (uint64_t)(int64_t)-LINUX_A64_ENOMEM;
        }
        if (file_shared) {
            uint64_t vfs_flags = linux_vfs_lock_acquire();
            int pages_rc = (a3 & LINUX_AARCH64_PROT_WRITE) &&
                           !vfs_file_allows_shared_write(shared_file)
                ? -2 : vfs_shared_get_pages(shared_file, a6, pages, phys_pages);
            linux_vfs_lock_release(vfs_flags);
            if (pages_rc != 0) {
                kfree(phys_pages);
                linux_aarch64_file_release(shared_file);
                linux_mmap_busy_clear(process);
                return (uint64_t)(int64_t)(pages_rc == -2
                    ? -LINUX_EACCES : -LINUX_A64_EINVAL);
            }
        }
        if (!file_shared) {
            uint64_t allocated_pages = 0;
            while (allocated_pages < pages) {
                uint64_t frame = pmm_alloc_user_frames(1);
                if (!frame) break;
                phys_pages[allocated_pages++] = frame;
            }
            if (allocated_pages != pages) {
                while (allocated_pages)
                    pmm_free_frames(phys_pages[--allocated_pages], 1);
                kfree(phys_pages);
                linux_aarch64_file_release(shared_file);
                linux_mmap_busy_clear(process);
                return (uint64_t)(int64_t)-LINUX_A64_ENOMEM;
            }
            if (a4 & LINUX_AARCH64_MAP_ANONYMOUS) {
                for (uint64_t i = 0; i < pages; ++i)
                    memset((void *)pmm_phys_to_virt(phys_pages[i]), 0,
                           PAGE_SIZE);
            } else {
                int snapshot_rc = linux_aarch64_mmap_snapshot(
                    process, a5, a6, bytes, phys_pages, pages);
                if (snapshot_rc != 0) {
                    for (uint64_t i = 0; i < pages; ++i)
                        pmm_free_frames(phys_pages[i], 1);
                    kfree(phys_pages);
                    linux_aarch64_file_release(shared_file);
                    linux_mmap_busy_clear(process);
                    return (uint64_t)(int64_t)snapshot_rc;
                }
            }
        }
        map_flags = spin_lock_irqsave(&process->mmap_lock);
        if (process->mmap_generation != map_generation) {
            process->mmap_busy = 0;
            spin_unlock_irqrestore(&process->mmap_lock, map_flags);
            for (uint64_t i = 0; i < pages; ++i)
                if (!file_shared) pmm_free_frames(phys_pages[i], 1);
            kfree(phys_pages);
            linux_aarch64_file_release(shared_file);
            return (uint64_t)(int64_t)-LINUX_A64_EAGAIN;
        }
        int mapped = -1;
        if (fixed) {
            if (replace_slot != THREAD_LINUX_MMAP_LIMIT) {
                thread_linux_mmap_region_t *old = &process->mmaps[replace_slot];
                uint64_t old_end = old->address + old->pages * PAGE_SIZE;
                uint64_t requested_end = candidate + bytes;
                uint64_t left_pages = (candidate - old->address) / PAGE_SIZE;
                uint64_t right_pages = (old_end - requested_end) / PAGE_SIZE;
                if (vmm_unmap_user_owned_pages(t->pml4, candidate, pages) != 0) {
                    process->mmap_busy = 0;
                    spin_unlock_irqrestore(&process->mmap_lock, map_flags);
                    for (uint64_t i = 0; i < pages; ++i)
                        if (!file_shared) pmm_free_frames(phys_pages[i], 1);
                    kfree(phys_pages);
                    linux_aarch64_file_release(shared_file);
                    return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
                }
                if (left_pages && right_pages) {
                    thread_linux_mmap_region_t right = *old;
                    old->pages = left_pages;
                    right.address = requested_end;
                    right.pages = right_pages;
                    process->mmaps[split_slot] = right;
                    ++process->mmap_count;
                } else if (left_pages) {
                    old->pages = left_pages;
                } else if (right_pages) {
                    old->address = requested_end;
                    old->pages = right_pages;
                } else {
                    *old = (thread_linux_mmap_region_t){0};
                    if (!process->mmap_count)
                        kpanic("AArch64 MAP_FIXED mmap count underflow");
                    --process->mmap_count;
                }
                process->mmap_pages = accounted_mmaps;
                ++process->mmap_generation;
            }
            mapped = file_shared
                ? vmm_map_user_pages(t->pml4, candidate, phys_pages, pages,
                    (a3 & LINUX_AARCH64_PROT_WRITE) != 0,
                    (a3 & LINUX_AARCH64_PROT_EXEC) != 0 &&
                    !(a3 & LINUX_AARCH64_PROT_WRITE))
                : vmm_map_user_owned_pages(t->pml4, candidate, phys_pages,
                    pages, (a3 & LINUX_AARCH64_PROT_WRITE) != 0,
                    (a3 & LINUX_AARCH64_PROT_EXEC) != 0 &&
                    !(a3 & LINUX_AARCH64_PROT_WRITE));
        } else for (uint32_t attempt = 0; attempt < 256U; ++attempt) {
            int overlap = 0;
            uint64_t end = candidate + bytes;
            for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
                thread_linux_mmap_region_t *region = &process->mmaps[i];
                if (!region->pages) continue;
                uint64_t region_end = region->address + region->pages * PAGE_SIZE;
                if (candidate < region_end && region->address < end) {
                    candidate = region_end + PAGE_SIZE;
                    overlap = 1;
                    break;
                }
            }
            if (overlap) {
                if (candidate > map_top - bytes) break;
                continue;
            }
            mapped = file_shared
                ? vmm_map_user_pages(t->pml4, candidate, phys_pages, pages,
                    (a3 & LINUX_AARCH64_PROT_WRITE) != 0,
                    (a3 & LINUX_AARCH64_PROT_EXEC) != 0 &&
                    !(a3 & LINUX_AARCH64_PROT_WRITE))
                : vmm_map_user_owned_pages(t->pml4, candidate, phys_pages,
                    pages, (a3 & LINUX_AARCH64_PROT_WRITE) != 0,
                    (a3 & LINUX_AARCH64_PROT_EXEC) != 0 &&
                    !(a3 & LINUX_AARCH64_PROT_WRITE));
            if (mapped == 0) break;
            candidate += bytes + PAGE_SIZE;
            if (candidate > map_top - bytes) break;
        }
        if (mapped != 0) {
            process->mmap_busy = 0;
            spin_unlock_irqrestore(&process->mmap_lock, map_flags);
            for (uint64_t i = 0; i < pages; ++i)
                if (!file_shared) pmm_free_frames(phys_pages[i], 1);
            kfree(phys_pages);
            linux_aarch64_file_release(shared_file);
            return (uint64_t)(int64_t)-LINUX_A64_ENOMEM;
        }
        kfree(phys_pages);
        if ((!a3 || ((a3 & LINUX_AARCH64_PROT_WRITE) &&
                     (a3 & LINUX_AARCH64_PROT_EXEC))) &&
            vmm_protect_linux_user_range(t->pml4, candidate, pages,
                (a3 & LINUX_AARCH64_PROT_WRITE) != 0,
                (a3 & LINUX_AARCH64_PROT_EXEC) != 0, a3 != 0) != 0) {
            if ((file_shared
                    ? vmm_unmap_user_range(t->pml4, candidate, pages)
                    : vmm_unmap_user_owned_pages(t->pml4, candidate, pages)) != 0)
                kpanic("AArch64 linux mmap protection rollback failed");
            ++process->mmap_generation;
            process->mmap_busy = 0;
            spin_unlock_irqrestore(&process->mmap_lock, map_flags);
            linux_aarch64_file_release(shared_file);
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        }
        if (!merge_private || !linux_mmap_merge_private_tail(
                                  process, candidate, pages, (uint32_t)a3)) {
            process->mmaps[slot].address = candidate;
            process->mmaps[slot].pages = pages;
            process->mmaps[slot].prot = (uint32_t)a3;
            process->mmaps[slot].flags =
                ((a4 & LINUX_AARCH64_MAP_ANONYMOUS)
                    ? THREAD_LINUX_MMAP_ANONYMOUS : 0) |
                ((sharing_flags == LINUX_AARCH64_MAP_SHARED)
                    ? THREAD_LINUX_MMAP_SHARED : 0);
            if (file_shared) {
                process->mmaps[slot].backing_file = shared_file;
                process->mmaps[slot].file_offset = a6;
                process->mmaps[slot].flags |= THREAD_LINUX_MMAP_FILE_SHARED;
                shared_file = NULL;
            }
            ++process->mmap_count;
        }
        process->mmap_pages = accounted_mmaps + pages;
        ++process->mmap_generation;
        if (!fixed) {
            process->mmap_next_address = candidate + bytes +
                (merge_private ? 0 : PAGE_SIZE);
            if (process->mmap_next_address > map_top - PAGE_SIZE)
                process->mmap_next_address = map_base;
        }
        process->mmap_busy = 0;
        spin_unlock_irqrestore(&process->mmap_lock, map_flags);
        return candidate;
    }
    case LINUX_AARCH64_SYS_MUNMAP: {
        if (!a2 || (a1 & (PAGE_SIZE - 1)) ||
            a2 > UINT64_MAX - (PAGE_SIZE - 1))
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        uint64_t pages = (a2 + PAGE_SIZE - 1) / PAGE_SIZE;
        return (uint64_t)(int64_t)linux_mmap_unmap_range(t, a1, pages);
    }
    case LINUX_AARCH64_SYS_MREMAP: {
        enum { LINUX_A64_MMAP_MAX_PAGES = 4096 };
        if (!a2 || !a3 || (a1 & (PAGE_SIZE - 1)) ||
            a2 > LINUX_A64_MMAP_MAX_PAGES * PAGE_SIZE ||
            a3 > LINUX_A64_MMAP_MAX_PAGES * PAGE_SIZE ||
            a2 > UINT64_MAX - (PAGE_SIZE - 1) ||
            a3 > UINT64_MAX - (PAGE_SIZE - 1) ||
            (a4 & ~LINUX_AARCH64_MREMAP_MAYMOVE))
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;

        uint64_t old_pages = (a2 + PAGE_SIZE - 1) / PAGE_SIZE;
        uint64_t new_pages = (a3 + PAGE_SIZE - 1) / PAGE_SIZE;
        thread_linux_process_t *process = t->linux_process;
        uint64_t flags = linux_mmap_lock_idle(process);
        int isolate = linux_mmap_isolate_private(process, a1, old_pages);
        if (isolate < 0) {
            spin_unlock_irqrestore(&process->mmap_lock, flags);
            return (uint64_t)(int64_t)isolate;
        }
        uint64_t original_generation = process->mmap_generation;
        uint32_t slot = THREAD_LINUX_MMAP_LIMIT;
        for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
            if (process->mmaps[i].address == a1 &&
                process->mmaps[i].pages == old_pages) {
                slot = i;
                break;
            }
        }
        if (slot == THREAD_LINUX_MMAP_LIMIT) {
            spin_unlock_irqrestore(&process->mmap_lock, flags);
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        }
        thread_linux_mmap_region_t *region = &process->mmaps[slot];
        if (region->flags & THREAD_LINUX_MMAP_FILE_SHARED) {
            spin_unlock_irqrestore(&process->mmap_lock, flags);
            return (uint64_t)(int64_t)-LINUX_A64_ENOSYS;
        }
        uint64_t old_bytes = old_pages * PAGE_SIZE;
        uint64_t new_bytes = new_pages * PAGE_SIZE;
        if (new_pages == old_pages) {
            spin_unlock_irqrestore(&process->mmap_lock, flags);
            return a1;
        }
        if (new_pages < old_pages) {
            uint64_t tail = a1 + new_bytes;
            uint64_t tail_pages = old_pages - new_pages;
            if (vmm_unmap_user_owned_pages(t->pml4, tail, tail_pages) != 0) {
                spin_unlock_irqrestore(&process->mmap_lock, flags);
                return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
            }
            if (process->mmap_pages < tail_pages)
                kpanic("AArch64 linux mremap page accounting underflow");
            linux_locked_range_update(process, tail, tail + tail_pages * PAGE_SIZE, 0);
            region->pages = new_pages;
            process->mmap_pages -= tail_pages;
            ++process->mmap_generation;
            spin_unlock_irqrestore(&process->mmap_lock, flags);
            return a1;
        }

        uint32_t original_prot = region->prot;
        uint32_t original_flags = region->flags;
        if (!(original_flags & THREAD_LINUX_MMAP_ANONYMOUS) ||
            original_prot == UINT32_MAX) {
            spin_unlock_irqrestore(&process->mmap_lock, flags);
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        }
        uint64_t old_end = a1 + old_bytes;
        uint64_t new_end = a1 + new_bytes;
        const uint64_t map_top = 0x0000700000000000ULL;
        int can_grow_in_place = new_end >= old_end && new_end <= map_top;
        for (uint32_t i = 0; can_grow_in_place &&
             i < process->mmap_capacity; ++i) {
            if (i == slot || !process->mmaps[i].pages) continue;
            thread_linux_mmap_region_t *other = &process->mmaps[i];
            uint64_t other_end = other->address + other->pages * PAGE_SIZE;
            if (a1 < other_end && other->address < new_end)
                can_grow_in_place = 0;
        }
        if (can_grow_in_place &&
            !linux_process_memory_budget_ok(
                process->mmap_pages, process->brk_pages,
                new_pages - old_pages)) {
            spin_unlock_irqrestore(&process->mmap_lock, flags);
            return (uint64_t)(int64_t)-LINUX_A64_ENOMEM;
        }
        int writable = (original_prot & LINUX_AARCH64_PROT_WRITE) != 0;
        int executable = (original_prot & LINUX_AARCH64_PROT_EXEC) != 0;
        if (can_grow_in_place) {
            process->mmap_busy = 1;
            spin_unlock_irqrestore(&process->mmap_lock, flags);
            uint64_t added = 0;
            while (added < new_pages - old_pages) {
                uint64_t frame = pmm_alloc_user_frames(1);
                if (!frame) break;
                uint64_t address = old_end + added * PAGE_SIZE;
                int rc = executable
                    ? vmm_map_user_owned_code(t->pml4, address, frame)
                    : vmm_map_user_owned(t->pml4, address, frame, writable);
                if (rc != 0) {
                    pmm_free_frames(frame, 1);
                    break;
                }
                ++added;
            }
            if (added == new_pages - old_pages &&
                vmm_protect_linux_user_range(
                    t->pml4, old_end, added, writable, executable,
                    original_prot != 0) == 0) {
                flags = spin_lock_irqsave(&process->mmap_lock);
                if (!process->mmap_busy ||
                    process->mmaps[slot].address != a1 ||
                    process->mmaps[slot].pages != old_pages)
                    kpanic("AArch64 mremap: lost in-place mapping lease");
                region->pages = new_pages;
                process->mmap_pages += added;
                ++process->mmap_generation;
                process->mmap_busy = 0;
                spin_unlock_irqrestore(&process->mmap_lock, flags);
                return a1;
            }
            if (added &&
                vmm_unmap_user_owned_pages(t->pml4, old_end, added) != 0)
                kpanic("AArch64 mremap: in-place growth rollback failed");
            linux_mmap_busy_clear(process);
        } else {
            spin_unlock_irqrestore(&process->mmap_lock, flags);
        }
        if (!(a4 & LINUX_AARCH64_MREMAP_MAYMOVE))
            return (uint64_t)(int64_t)-LINUX_A64_ENOMEM;

        uint64_t moved = linux_aarch64_syscall_dispatch(
            t, LINUX_AARCH64_SYS_MMAP, 0, new_bytes, original_prot,
            ((original_flags & THREAD_LINUX_MMAP_SHARED)
                ? LINUX_AARCH64_MAP_SHARED : LINUX_AARCH64_MAP_PRIVATE) |
                LINUX_AARCH64_MAP_ANONYMOUS,
            UINT64_MAX, 0);
        if ((int64_t)moved < 0) return moved;
        if (linux_aarch64_mmap_busy_begin(process) != 0) {
            (void)linux_aarch64_mmap_discard(t, moved, new_pages);
            return (uint64_t)(int64_t)-LINUX_A64_EAGAIN;
        }
        flags = spin_lock_irqsave(&process->mmap_lock);
        slot = THREAD_LINUX_MMAP_LIMIT;
        for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
            if (process->mmaps[i].address == a1 &&
                process->mmaps[i].pages == old_pages &&
                process->mmaps[i].prot == original_prot &&
                process->mmaps[i].flags == original_flags) {
                slot = i;
                break;
            }
        }
        if (slot == THREAD_LINUX_MMAP_LIMIT ||
            process->mmap_generation - original_generation != 1) {
            process->mmap_busy = 0;
            spin_unlock_irqrestore(&process->mmap_lock, flags);
            (void)linux_aarch64_mmap_discard(t, moved, new_pages);
            return (uint64_t)(int64_t)-LINUX_A64_EAGAIN;
        }
        spin_unlock_irqrestore(&process->mmap_lock, flags);

        if (vmm_copy_user_owned_bytes(t->pml4, moved, a1, old_bytes) != 0) {
            linux_mmap_busy_clear(process);
            (void)linux_aarch64_mmap_discard(t, moved, new_pages);
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        }
        if (vmm_unmap_user_owned_pages(t->pml4, a1, old_pages) != 0) {
            linux_mmap_busy_clear(process);
            (void)linux_aarch64_mmap_discard(t, moved, new_pages);
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        }
        flags = spin_lock_irqsave(&process->mmap_lock);
        linux_locked_range_update(process, a1, a1 + old_pages * PAGE_SIZE, moved);
        memset(&process->mmaps[slot], 0, sizeof(process->mmaps[slot]));
        if (!process->mmap_count || process->mmap_pages < old_pages)
            kpanic("AArch64 mremap mapping accounting underflow");
        --process->mmap_count;
        process->mmap_pages -= old_pages;
        ++process->mmap_generation;
        process->mmap_busy = 0;
        spin_unlock_irqrestore(&process->mmap_lock, flags);
        return moved;
    }
    case LINUX_AARCH64_SYS_MADVISE: {
        thread_linux_process_t *process = t->linux_process;
        if (!process || !a2 || (a1 & (PAGE_SIZE - 1)) ||
            a2 > UINT64_MAX - (PAGE_SIZE - 1) ||
            a3 > LINUX_AARCH64_MADV_DONTNEED)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        uint64_t bytes = (a2 + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
        if (a1 > UINT64_MAX - bytes)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        if (a3 != LINUX_AARCH64_MADV_DONTNEED) {
            if (!user_range(t, a1, bytes, 0))
                return (uint64_t)(int64_t)-LINUX_A64_ENOMEM;
            return 0;
        }

        uint64_t end = a1 + bytes;
        uint64_t map_flags = linux_mmap_lock_idle(process);
        thread_linux_mmap_region_t *region = 0;
        for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
            thread_linux_mmap_region_t *candidate = &process->mmaps[i];
            if (!candidate->pages) continue;
            uint64_t region_end = candidate->address +
                                  candidate->pages * PAGE_SIZE;
            if (a1 >= candidate->address && end <= region_end) {
                region = candidate;
                break;
            }
        }
        if (!region) {
            spin_unlock_irqrestore(&process->mmap_lock, map_flags);
            return (uint64_t)(int64_t)-LINUX_A64_ENOMEM;
        }
        if (!(region->flags & THREAD_LINUX_MMAP_ANONYMOUS)) {
            spin_unlock_irqrestore(&process->mmap_lock, map_flags);
            return (uint64_t)(int64_t)-LINUX_A64_ENOSYS;
        }
        if (region->flags & THREAD_LINUX_MMAP_SHARED) {
            spin_unlock_irqrestore(&process->mmap_lock, map_flags);
            return 0;
        }
        process->mmap_busy = 1;
        spin_unlock_irqrestore(&process->mmap_lock, map_flags);

        for (uint64_t page = a1; page < end; page += PAGE_SIZE) {
            uint64_t phys = 0;
            if (vmm_user_owned_phys(t->pml4, page, 0, &phys) != 0) {
                linux_mmap_busy_clear(process);
                return (uint64_t)(int64_t)-LINUX_A64_ENOMEM;
            }
        }
        for (uint64_t page = a1; page < end; page += PAGE_SIZE) {
            uint64_t phys = 0;
            if (vmm_user_owned_phys(t->pml4, page, 0, &phys) != 0)
                kpanic("AArch64 linux madvise: validated page lost backing");
            memset((void *)pmm_phys_to_virt(phys), 0, PAGE_SIZE);
        }
        linux_mmap_busy_clear(process);
        return 0;
    }
    case LINUX_AARCH64_SYS_MSYNC: {
        thread_linux_process_t *process = t->linux_process;
        const uint64_t supported = LINUX_AARCH64_MS_ASYNC |
                                   LINUX_AARCH64_MS_INVALIDATE |
                                   LINUX_AARCH64_MS_SYNC;
        if (!process || !a2 || (a1 & (PAGE_SIZE - 1)) ||
            a2 > UINT64_MAX - (PAGE_SIZE - 1) || (a3 & ~supported) ||
            !(a3 & (LINUX_AARCH64_MS_ASYNC | LINUX_AARCH64_MS_SYNC)) ||
            (a3 & (LINUX_AARCH64_MS_ASYNC | LINUX_AARCH64_MS_SYNC)) ==
                (LINUX_AARCH64_MS_ASYNC | LINUX_AARCH64_MS_SYNC))
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        uint64_t pages = (a2 + PAGE_SIZE - 1) / PAGE_SIZE;
        if (pages > UINT64_MAX / PAGE_SIZE)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        uint64_t end = a1 + pages * PAGE_SIZE;
        if (end < a1) return (uint64_t)(int64_t)-LINUX_A64_EINVAL;

        return linux_msync_shared(t, a1, end);
    }
    case LINUX_AARCH64_SYS_MPROTECT: {
        thread_linux_process_t *process = t->linux_process;
        if (!process || !a2 || (a1 & (PAGE_SIZE - 1)) ||
            a2 > UINT64_MAX - (PAGE_SIZE - 1) ||
            (a3 & ~(LINUX_AARCH64_PROT_READ | LINUX_AARCH64_PROT_WRITE |
                    LINUX_AARCH64_PROT_EXEC)))
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        uint64_t pages = (a2 + PAGE_SIZE - 1) / PAGE_SIZE;
        if (pages > UINT64_MAX / PAGE_SIZE)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        uint64_t range_end = a1 + pages * PAGE_SIZE;
        if (range_end < a1)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        uint64_t map_flags = linux_mmap_lock_idle(process);
        int isolate = linux_mmap_isolate_private(process, a1, pages);
        if (isolate < 0) {
            spin_unlock_irqrestore(&process->mmap_lock, map_flags);
            return (uint64_t)(int64_t)isolate;
        }
        int inside_mapping = 0;
        int overlaps_mapping = 0;
        uint32_t mapping_slot = THREAD_LINUX_MMAP_LIMIT;
        for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
            thread_linux_mmap_region_t *region = &process->mmaps[i];
            if (!region->pages) continue;
            uint64_t region_end = region->address + region->pages * PAGE_SIZE;
            if (a1 < region_end && range_end > region->address)
                overlaps_mapping = 1;
            if (a1 >= region->address && range_end <= region_end) {
                inside_mapping = 1;
                mapping_slot = i;
                break;
            }
        }
        if (inside_mapping && (a3 & LINUX_AARCH64_PROT_WRITE) &&
            (process->mmaps[mapping_slot].flags & THREAD_LINUX_MMAP_FILE_SHARED) &&
            !vfs_file_allows_shared_write(
                process->mmaps[mapping_slot].backing_file)) {
            spin_unlock_irqrestore(&process->mmap_lock, map_flags);
            return (uint64_t)(int64_t)-LINUX_EACCES;
        }
        if (!inside_mapping && overlaps_mapping) {
            spin_unlock_irqrestore(&process->mmap_lock, map_flags);
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        }
        int accessible = a3 != 0;
        if (vmm_protect_linux_user_range(
                t->pml4, a1, pages,
                (a3 & LINUX_AARCH64_PROT_WRITE) != 0,
                (a3 & LINUX_AARCH64_PROT_EXEC) != 0,
                accessible) != 0) {
            spin_unlock_irqrestore(&process->mmap_lock, map_flags);
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        }
        if (inside_mapping) {
            thread_linux_mmap_region_t *region =
                &process->mmaps[mapping_slot];
            uint64_t region_end = region->address +
                region->pages * PAGE_SIZE;
            region->prot = (a1 == region->address && range_end == region_end)
                ? (uint32_t)a3 : UINT32_MAX;
            linux_mmap_join_private(process, region);
            ++process->mmap_generation;
        }
        spin_unlock_irqrestore(&process->mmap_lock, map_flags);
        return 0;
    }
    case LINUX_AARCH64_SYS_WRITE: {
        int64_t eventfd_result = linux_eventfd_io(
            t, a1, a2, a3, 1);
        if (eventfd_result != INT64_MIN)
            return (uint64_t)eventfd_result;
        if (!t->linux_process ||
            (a1 == 0 && !linux_fd_in_use(t->linux_process, 0)))
            return (uint64_t)(int64_t)-LINUX_A64_EBADF;
        if (a3 > LINUX_A64_WRITE_MAX)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        if (a3 && a2 > UINT64_MAX - a3)
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        if (a3 && !user_range(t, a2, a3, 0))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        thread_linux_socket_t *socket =
            linux_aarch64_socket_acquire(t, a1);
        if (socket) {
            if (socket->local_pipe_end == 1) {
                linux_aarch64_socket_release(t->linux_process, socket);
                return (uint64_t)(int64_t)-LINUX_A64_EBADF;
            }
            uint8_t buffer[LINUX_A64_COPY_CHUNK];
            uint64_t sent = 0;
            while (sent < a3) {
                uint64_t amount = a3 - sent;
                if (amount > sizeof(buffer)) amount = sizeof(buffer);
                if (copy_from_user(t, a2 + sent, buffer, amount) != 0) {
                    linux_aarch64_socket_release(t->linux_process, socket);
                    return sent ? sent :
                        (uint64_t)(int64_t)-LINUX_A64_EFAULT;
                }
                int result;
                if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND) {
                    int64_t local = linux_local_socket_write(
                        socket, buffer, (size_t)amount);
                    result = local < INT32_MIN || local > INT32_MAX
                        ? -LINUX_A64_EIO : (int)local;
                } else {
                    result = lwip_send(socket->lwip_fd, buffer,
                                       (size_t)amount, 0);
                }
                if (result < 0) {
                    int error = socket->backend ==
                        LINUX_LOCAL_SOCKET_BACKEND ? -result
                                                   : *lwip_errno_location();
                    linux_aarch64_socket_release(t->linux_process, socket);
                    return sent ? sent : (uint64_t)(int64_t)-
                        (error > 0 ? error : LINUX_A64_EIO);
                }
                if (!result) break;
                sent += (uint64_t)result;
                if ((uint64_t)result < amount) break;
            }
            linux_aarch64_socket_release(t->linux_process, socket);
            return sent;
        }
        vfs_file_t *file = NULL;
        int console = (a1 == 1 || a1 == 2) &&
            linux_fd_is_console(t->linux_process, (uint32_t)a1);
        if (!console) {
            uint32_t open_flags = 0;
            int acquire_rc = linux_aarch64_file_acquire(t, a1, &file,
                                                         &open_flags);
            if (acquire_rc) return (uint64_t)(int64_t)acquire_rc;
            if (!(open_flags & 3U)) {
                linux_aarch64_file_release(file);
                return (uint64_t)(int64_t)-LINUX_A64_EACCES;
            }
            /* Anonymous memfd access is governed by the descriptor's open
             * mode; it does not grant persistent filesystem write access. */
            if (!vfs_file_is_memfd(file) &&
                !(t->linux_process->vfs_rights & THREAD_LINUX_VFS_WRITE)) {
                linux_aarch64_file_release(file);
                return (uint64_t)(int64_t)-LINUX_A64_EACCES;
            }
        }
        uint8_t buffer[LINUX_A64_COPY_CHUNK];
        uint64_t written = 0;
        while (written < a3) {
            uint64_t amount = a3 - written;
            if (amount > sizeof(buffer)) amount = sizeof(buffer);
            if (copy_from_user(t, a2 + written, buffer, amount) != 0) {
                if (file) linux_aarch64_file_release(file);
                return written ? written :
                    (uint64_t)(int64_t)-LINUX_A64_EFAULT;
            }
            if (console) {
                kconsole_write(buffer, (size_t)amount);
                written += amount;
            } else {
                size_t completed = 0;
                uint64_t vfs_flags =
                    linux_vfs_lock_acquire();
                int rc = vfs_write(file, buffer, (size_t)amount, &completed);
                linux_vfs_lock_release(vfs_flags);
                if (rc != 0 || !completed) {
                    linux_aarch64_file_release(file);
                    return written ? written :
                        (uint64_t)(int64_t)-LINUX_A64_EIO;
                }
                written += completed;
                if (completed < amount) break;
            }
        }
        if (file) linux_aarch64_file_release(file);
        return written;
    }
    case LINUX_AARCH64_SYS_GETPID:
        return t->group_id ? t->group_id : t->id;
    case LINUX_AARCH64_SYS_GETPPID:
        /* Boot-launched Linux tasks have the kernel as their parent. */
        return 0;
    case LINUX_AARCH64_SYS_GETTID:
        return t->id;
    case LINUX_AARCH64_SYS_SET_ROBUST_LIST:
        if (a2 != 3U * sizeof(uint64_t))
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        t->linux_robust_list_head = a1;
        t->linux_robust_list_length = a2;
        return 0;
    case LINUX_AARCH64_SYS_GET_ROBUST_LIST: {
        uint64_t head;
        uint64_t length;
        if (a1 != 0 && a1 != t->id) {
            sched_lock();
            thread_t *target = sched_find_group_member_locked(t, a1);
            if (!target) {
                sched_unlock();
                return (uint64_t)(int64_t)-LINUX_A64_ESRCH;
            }
            if (!a2 || !a3) {
                sched_unlock();
                return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
            }
            head = target->linux_robust_list_head;
            length = target->linux_robust_list_length;
            sched_unlock();
        } else {
            if (!a2 || !a3) return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
            head = t->linux_robust_list_head;
            length = t->linux_robust_list_length;
        }
        if (copy_to_user(t, a2, &head, sizeof(head)) != 0 ||
            copy_to_user(t, a3, &length, sizeof(length)) != 0)
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        return 0;
    }
    case LINUX_AARCH64_SYS_GETCPU: {
        int count = smp_cpu_count();
        percpu_t *cpu = percpu_self();
        if (count <= 0 || !cpu || cpu->cpu_index >= (uint32_t)count)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        uint32_t cpu_index = cpu->cpu_index;
        uint32_t node = 0;
        if (a1 && copy_to_user(t, a1, &cpu_index, sizeof(cpu_index)) != 0)
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        if (a2 && copy_to_user(t, a2, &node, sizeof(node)) != 0)
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        return 0;
    }
    case LINUX_AARCH64_SYS_SET_TID_ADDRESS:
        if (a1 && ((a1 & 3U) ||
                   !user_range(t, a1, sizeof(uint32_t), 1)))
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        sched_lock();
        if (a1 && !user_range(t, a1, sizeof(uint32_t), 1)) {
            sched_unlock();
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        }
        t->linux_clear_tid_address = a1;
        sched_unlock();
        return t->id;
    case LINUX_AARCH64_SYS_GETUID:
    case LINUX_AARCH64_SYS_GETEUID:
    case LINUX_AARCH64_SYS_GETGID:
    case LINUX_AARCH64_SYS_GETEGID:
        return 0;
    case LINUX_AARCH64_SYS_CLOCK_GETTIME:
    case LINUX_AARCH64_SYS_CLOCK_GETRES: {
        int realtime_clock = a1 == 0; /* CLOCK_REALTIME */
        if (!realtime_clock && a1 != 1 && a1 != 6)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        if (number == LINUX_AARCH64_SYS_CLOCK_GETRES) {
            if (!a2) return 0;
            const linux_aarch64_timespec_t resolution = {
                .tv_sec = 0,
                .tv_nsec = 10000000,
            };
            return copy_to_user(t, a2, &resolution, sizeof(resolution)) == 0
                       ? 0 : (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        }
        linux_aarch64_timespec_t value;
        if (realtime_clock) {
            kernel_timespec64_t realtime;
            if (kernel_clock_get_realtime(apic_ticks(), &realtime) != 0)
                return (uint64_t)(int64_t)-LINUX_A64_EIO;
            value.tv_sec = realtime.tv_sec;
            value.tv_nsec = realtime.tv_nsec;
        } else {
            uint64_t ticks = apic_ticks();
            value.tv_sec = (int64_t)(ticks / KERNEL_CLOCK_TICK_HZ);
            value.tv_nsec =
                (int64_t)(ticks % KERNEL_CLOCK_TICK_HZ) *
                KERNEL_CLOCK_TICK_INCREMENT_NS;
        }
        return copy_to_user(t, a2, &value, sizeof(value)) == 0
                   ? 0 : (uint64_t)(int64_t)-LINUX_A64_EFAULT;
    }
    case LINUX_AARCH64_SYS_GETTIMEOFDAY: {
        kernel_timespec64_t realtime;
        struct {
            int64_t tv_sec;
            int64_t tv_usec;
        } value;
        if (kernel_clock_get_realtime(apic_ticks(), &realtime) != 0)
            return (uint64_t)(int64_t)-LINUX_A64_EIO;
        value.tv_sec = realtime.tv_sec;
        value.tv_usec = realtime.tv_nsec / 1000;
        if (a1 && copy_to_user(t, a1, &value, sizeof(value)) != 0)
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        if (a2) {
            const uint32_t timezone[2] = {0, 0};
            if (copy_to_user(t, a2, timezone, sizeof(timezone)) != 0)
                return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        }
        return 0;
    }
    case LINUX_AARCH64_SYS_GETRANDOM: {
        if (a3 & ~(1ULL | 2ULL | 4ULL))
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        uint64_t amount = a2 < 4096U ? a2 : 4096U;
        uint8_t buffer[256];
        uint64_t total = 0;
        while (total < amount) {
            size_t chunk = (size_t)(amount - total);
            if (chunk > sizeof(buffer)) chunk = sizeof(buffer);
            if (kernel_rng_bytes(buffer, chunk) != 0)
                return total ? total : (uint64_t)(int64_t)-5;
            if (a1 > UINT64_MAX - total ||
                copy_to_user(t, a1 + total, buffer, chunk) != 0)
                return total ? total :
                    (uint64_t)(int64_t)-LINUX_A64_EFAULT;
            total += chunk;
        }
        return total;
    }
    case LINUX_AARCH64_SYS_NANOSLEEP: {
        linux_aarch64_timespec_t request;
        if (copy_from_user(t, a1, &request, sizeof(request)) != 0)
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        if (request.tv_sec < 0 || request.tv_nsec < 0 ||
            request.tv_nsec >= 1000000000)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        uint64_t seconds = (uint64_t)request.tv_sec;
        if (seconds > UINT64_MAX / KERNEL_CLOCK_TICK_HZ)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        uint64_t ticks = seconds * KERNEL_CLOCK_TICK_HZ;
        uint64_t fraction =
            ((uint64_t)request.tv_nsec * KERNEL_CLOCK_TICK_HZ +
             999999999U) / 1000000000U;
        if (ticks > UINT64_MAX - fraction)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        ticks += fraction;
        if (ticks) sched_sleep_ticks(ticks);
        (void)a2; /* No signal delivery, so an interrupted remainder is unused. */
        return 0;
    }
    case LINUX_AARCH64_SYS_CLOCK_NANOSLEEP: {
        int realtime_clock = a1 == 0; /* CLOCK_REALTIME */
        if ((!realtime_clock && a1 != 1 && a1 != 6) || (a2 & ~1ULL))
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        linux_aarch64_timespec_t request;
        if (copy_from_user(t, a3, &request, sizeof(request)) != 0)
            return (uint64_t)(int64_t)-LINUX_A64_EFAULT;
        if (request.tv_sec < 0 || request.tv_nsec < 0 ||
            request.tv_nsec >= 1000000000LL ||
            (uint64_t)request.tv_sec > UINT64_MAX / KERNEL_CLOCK_TICK_HZ)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        uint64_t seconds = (uint64_t)request.tv_sec;
        uint64_t nanoseconds = (uint64_t)request.tv_nsec;
        if ((a2 & 1U) && realtime_clock) {
            kernel_timespec64_t now;
            if (kernel_clock_get_realtime(apic_ticks(), &now) != 0)
                return (uint64_t)(int64_t)-LINUX_A64_EIO;
            if (request.tv_sec < now.tv_sec ||
                (request.tv_sec == now.tv_sec &&
                 request.tv_nsec <= now.tv_nsec)) {
                seconds = 0;
                nanoseconds = 0;
            } else {
                int64_t delta_seconds = request.tv_sec - now.tv_sec;
                int64_t delta_nanoseconds = request.tv_nsec - now.tv_nsec;
                if (delta_nanoseconds < 0) {
                    --delta_seconds;
                    delta_nanoseconds += 1000000000LL;
                }
                seconds = (uint64_t)delta_seconds;
                nanoseconds = (uint64_t)delta_nanoseconds;
            }
        }
        uint64_t ticks = seconds *
                         KERNEL_CLOCK_TICK_HZ;
        uint64_t fractional =
            (nanoseconds * KERNEL_CLOCK_TICK_HZ +
             999999999U) / 1000000000U;
        if (ticks > UINT64_MAX - fractional)
            return (uint64_t)(int64_t)-LINUX_A64_EINVAL;
        ticks += fractional;
        if ((a2 & 1U) && !realtime_clock) {
            uint64_t now = apic_ticks();
            ticks = ticks > now ? ticks - now : 0;
        }
        if (ticks) sched_sleep_ticks(ticks);
        return 0;
    }
    case LINUX_AARCH64_SYS_EXIT:
        thread_exit_user_self();
    case LINUX_AARCH64_SYS_EXIT_GROUP:
        if (t->name && strcmp(t->name, "linux-mesa-egl-framebuffer") == 0)
            kprintf("AArch64 Mesa process requested exit_group status=%lu\n",
                    a1);
        if (t->name && strcmp(t->name, "linux-sdl3-framebuffer") == 0)
            kprintf("AArch64 SDL3 framebuffer demo exited with status %lu\n",
                    a1);
        thread_exit_group_with_status((int32_t)(uint32_t)a1);
    default:
        return (uint64_t)(int64_t)-LINUX_A64_ENOSYS;
    }
}
#endif

static int copy_to_user(thread_t *t, uint64_t dest, const void *source,
                        uint64_t len) {
    if (!source) return -1;
    sched_lock();
    if (!user_range(t, dest, len, 1)) {
        sched_unlock();
        return -1;
    }
    user_access_begin();
    memcpy((void *)dest, source, (size_t)len);
    user_access_end();
    sched_unlock();
    return 0;
}

/* Variant for scheduler-critical sections such as clone publication. The
 * caller must already hold the scheduler lock; calling copy_to_user() there
 * would recursively acquire that non-recursive lock and deadlock. */
#if defined(__x86_64__) || defined(__aarch64__)
static int copy_to_user_sched_locked(thread_t *t, uint64_t dest,
                                     const void *source, uint64_t len) {
    if (!source || !user_range(t, dest, len, 1)) return -1;
    user_access_begin();
    memcpy((void *)dest, source, (size_t)len);
    user_access_end();
    return 0;
}
#endif

static int copy_user_string(thread_t *t, uint64_t source, char *dest,
                            uint64_t max_len) {
    if (!dest || !max_len) return -1;
    sched_lock();
    user_access_begin();
    for (uint64_t i = 0; i < max_len; ++i) {
        /* Check before addition: a hostile pointer near UINT64_MAX must not
         * wrap into a mapped low user page during the bounded scan. */
        if (source > UINT64_MAX - i ||
            !user_range(t, source + i, 1, 0)) {
            user_access_end();
            sched_unlock();
            return -1;
        }
        dest[i] = ((const char *)source)[i];
        if (dest[i] == '\0') {
            user_access_end();
            sched_unlock();
            return 0;
        }
    }
    user_access_end();
    sched_unlock();
    return -1; /* no terminator in the bounded string */
}

#if defined(__x86_64__)
#define LINUX_EISDIR 21
#define LINUX_ENOTDIR 20
#define LINUX_ENOENT 2
#define LINUX_EEXIST 17
#define LINUX_EXDEV 18
#define LINUX_ERANGE 34
#define LINUX_ETIMEDOUT 110
#define LINUX_WRITE_MAX 256
#define LINUX_IA32_FS_BASE 0xC0000100U
/* During a syscall GS_BASE holds the per-CPU pointer and KERNEL_GS_BASE holds
 * the user GS base (swapgs in syscall_entry.S); update the inactive base. */
#define LINUX_IA32_KERNEL_GS_BASE 0xC0000102U
#define LINUX_MMAP_BASE 0x0000000100000000ULL
#define LINUX_MMAP_TOP 0x0000700000000000ULL
#define LINUX_MMAP_MAX_PAGES 131072ULL
#define LINUX_USER_MAP_TOP 0x0000800000000000ULL

/* Classify [address, address + bytes) against the VMM's user mappings. Returns
 * 1 for a wholly free gap, 0 when any VMM mapping overlaps, and -1 on invalid
 * address-space state. Used for MAP_FIXED_NOREPLACE and for lazy reservations,
 * which never install page tables and therefore must not silently cover ELF or
 * stack mappings outside the Linux mmap interval table. */
static int linux_x86_64_user_gap_state(uint64_t pml4, uint64_t address,
                                       uint64_t bytes) {
    uint64_t base = 0, size = 0;
    unsigned int protection = 0;
    int mapped = 0;
    if (vmm_query_user_region(pml4, address, &base, &size, &protection,
                              &mapped) != 0)
        return -1;
    return (!mapped && size >= bytes) ? 1 : 0;
}

/* Validate a MAP_FIXED target before allocating or unmapping anything.
 * VMM-mapped pages in the target must belong to non-lazy tracked regions that
 * this mmap will replace. Free gaps and tracked lazy reservations are fine.
 * ELF images, stacks and other kernel-managed mappings outside the Linux mmap
 * table are not, so a high fixed mapping cannot silently cover them. */
static int linux_x86_64_fixed_target_safe(thread_linux_process_t *process,
                                          uint64_t pml4, uint64_t address,
                                          uint64_t bytes,
                                          uint64_t *bad_page_out) {
    if (!process || !pml4 || !bytes || address > UINT64_MAX - bytes)
        return -1;
    uint64_t end = address + bytes;
    uint64_t cursor = address;
    if (bad_page_out) *bad_page_out = 0;
    while (cursor < end) {
        uint64_t base = 0, size = 0;
        unsigned int protection = 0;
        int mapped = 0;
        if (vmm_query_user_region(pml4, cursor, &base, &size, &protection,
                                  &mapped) != 0)
            return -1;
        uint64_t next = base + size;
        if (next <= cursor) return -1;
        if (!mapped) {
            cursor = next < end ? next : end;
            continue;
        }
        uint64_t mapped_end = next < end ? next : end;
        for (uint64_t page = cursor; page < mapped_end; page += PAGE_SIZE) {
            int covered = 0;
            for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
                thread_linux_mmap_region_t *region = &process->mmaps[i];
                if (!region->pages ||
                    (region->flags & THREAD_LINUX_MMAP_LAZY))
                    continue;
                uint64_t region_end =
                    region->address + region->pages * PAGE_SIZE;
                if (page >= region->address && page < region_end) {
                    covered = 1;
                    break;
                }
            }
            if (!covered) {
                if (bad_page_out) *bad_page_out = page;
                return 0;
            }
        }
        cursor = mapped_end;
    }
    return 1;
}

static int linux_mmap_busy_begin(thread_linux_process_t *process) {
    if (!process) return -1;
    for (;;) {
        uint64_t flags = spin_lock_irqsave(&process->mmap_lock);
        if (!process->mmap_busy) {
            process->mmap_busy = 1;
            spin_unlock_irqrestore(&process->mmap_lock, flags);
            return 0;
        }
        spin_unlock_irqrestore(&process->mmap_lock, flags);
        /* Serialize sibling-thread VM syscalls without exposing transient
         * EAGAIN failures to normal malloc/mmap callers. */
        sched_sleep_ticks(1);
    }
}

static void linux_mmap_busy_clear(thread_linux_process_t *process) {
    uint64_t flags = spin_lock_irqsave(&process->mmap_lock);
    process->mmap_busy = 0;
    spin_unlock_irqrestore(&process->mmap_lock, flags);
}

/* Discard only an exact temporary mremap destination. Ordinary munmap
 * rejects mmap_busy, but rollback must still retire its own disjoint region
 * when a sibling mapping operation currently owns that lease. */
static int linux_x86_64_mmap_discard(thread_t *thread, uint64_t address,
                                     uint64_t pages) {
    if (!thread || !thread->linux_process || !pages) return -1;
    thread_linux_process_t *process = thread->linux_process;
    uint64_t flags = spin_lock_irqsave(&process->mmap_lock);
    int private_unmap = linux_mmap_unmap_private(thread, address, pages);
    if (private_unmap) {
        spin_unlock_irqrestore(&process->mmap_lock, flags);
        return private_unmap > 0 ? 0 : -1;
    }
    for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
        thread_linux_mmap_region_t *region = &process->mmaps[i];
        if (region->address != address || region->pages != pages) continue;
        if (vmm_unmap_user_owned_pages(thread->pml4, address, pages) != 0)
            kpanic("x86-64 temporary mmap discard lost page-table range");
        if (!process->mmap_count || process->mmap_pages < pages)
            kpanic("x86-64 temporary mmap discard accounting underflow");
        memset(region, 0, sizeof(*region));
        --process->mmap_count;
        process->mmap_pages -= pages;
        ++process->mmap_generation;
        spin_unlock_irqrestore(&process->mmap_lock, flags);
        return 0;
    }
    spin_unlock_irqrestore(&process->mmap_lock, flags);
    return -1;
}

/* Blocking Linux I/O runs without linux_process->lock. Take a VFS reference
 * while that lock protects the descriptor table, so a sibling close cannot
 * release the file between descriptor lookup and I/O. */
static int linux_file_acquire(thread_t *thread, uint64_t fd,
                              vfs_file_t **out_file,
                              uint32_t *out_open_flags) {
    if (!out_file) return -LINUX_EINVAL;
    *out_file = NULL;
    if (out_open_flags) *out_open_flags = 0;
    if (!thread || !thread->linux_process ||
        fd >= LINUX_FD_LIMIT) return -LINUX_EBADF;
    uint64_t process_flags =
        spin_lock_irqsave(&thread->linux_process->lock);
    int rc = -LINUX_EBADF;
    if (thread->linux_process->dir_fds[fd]) {
        rc = -LINUX_EISDIR;
    } else if (thread->linux_process->fds[fd]) {
        if (vfs_file_retain(thread->linux_process->fds[fd]) == 0) {
            *out_file = thread->linux_process->fds[fd];
            if (out_open_flags)
                *out_open_flags =
                    thread->linux_process->fd_open_flags[fd];
            rc = 0;
        } else {
            rc = -LINUX_EIO;
        }
    }
    spin_unlock_irqrestore(&thread->linux_process->lock, process_flags);
    return rc;
}

static void linux_file_release(vfs_file_t *file) {
    if (!file) return;
    uint64_t flags = linux_vfs_lock_acquire();
    (void)vfs_close(file);
    linux_vfs_lock_release(flags);
}

static void linux_tmp_directory_mode_override(const char *path,
                                              vfs_node_info_t *info);

/* Snapshot a descriptor under the process lock, then perform filesystem work
 * after releasing it. Filesystem operations may block on a user-mode driver. */
static int linux_stat_fd(thread_t *thread, uint64_t fd, vfs_node_info_t *info) {
    if (!thread || !thread->linux_process || !info || fd >= LINUX_FD_LIMIT)
        return -LINUX_EBADF;
    thread_linux_process_t *process = thread->linux_process;
    vfs_file_t *file = NULL;
    vfs_dir_t *directory = NULL;
    int result = 0;
    memset(info, 0, sizeof(*info));
    uint64_t flags = spin_lock_irqsave(&process->lock);
    if (process->fds[fd]) {
        file = process->fds[fd];
        if (vfs_file_retain(file) != 0) { file = NULL; result = -LINUX_EBADF; }
    } else if (process->dir_fds[fd]) {
        directory = process->dir_fds[fd];
        if (vfs_dir_retain(directory) != 0) {
            directory = NULL; result = -LINUX_EBADF;
        }
    } else if (process->sockets[fd]) {
        info->inode = fd + 1;
        if (process->sockets[fd]->local_pipe_end) linux_pipe_stat_info(fd, info);
        else info->mode = LINUX_S_IFSOCK | 0777U;
    } else if (fd < 3 && (process->stdio_open_mask & (1U << fd))) {
        info->inode = fd + 1;
        info->mode = LINUX_S_IFCHR | 0620U;
    } else result = -LINUX_EBADF;
    spin_unlock_irqrestore(&process->lock, flags);
    if (result || (!file && !directory)) return result;

    flags = linux_vfs_lock_acquire();
    int rc;
    if (file) {
        rc = vfs_fstat(file, info);
        (void)vfs_close(file);
    } else {
        char path[4096];
        rc = vfs_dir_path(directory, path, sizeof(path));
        if (!rc && !linux_vfs_path_allowed(process, path)) {
            (void)vfs_closedir(directory);
            linux_vfs_lock_release(flags);
            return -LINUX_EACCES;
        }
        if (!rc) {
            rc = vfs_stat(path, info);
            if (!rc) linux_tmp_directory_mode_override(path, info);
        }
        (void)vfs_closedir(directory);
    }
    linux_vfs_lock_release(flags);
    return rc ? -LINUX_EIO : 0;
}

/* `descriptors` lives in kernel memory and contains Linux poll semantics. This
 * shared readiness core is also used by pselect6 after translating fd_sets. */
static int linux_x86_64_poll_core(thread_t *thread,
                                  struct pollfd *descriptors,
                                  uint64_t count, int timeout, int poll_epolls) {
    size_t storage_bytes = (size_t)count *
        (sizeof(struct pollfd) + sizeof(thread_linux_socket_t *) +
         sizeof(thread_linux_eventfd_t *) + sizeof(thread_linux_epoll_t *));
    void *storage = count ? kmalloc(storage_bytes) : NULL;
    if (count && !storage) return -LINUX_ENOMEM;
    struct pollfd *socket_descriptors = storage;
    thread_linux_socket_t **held = storage
        ? (thread_linux_socket_t **)(socket_descriptors + count) : NULL;
    thread_linux_eventfd_t **held_eventfds = held
        ? (thread_linux_eventfd_t **)(held + count) : NULL;
    thread_linux_epoll_t **held_epolls = held_eventfds
        ? (thread_linux_epoll_t **)(held_eventfds + count) : NULL;
    if (count) memset(held, 0, count * sizeof(*held));
    if (count) memset(held_eventfds, 0, count * sizeof(*held_eventfds));
    if (count) memset(held_epolls, 0, count * sizeof(*held_epolls));

    /* The descriptor table and its retained socket/eventfd objects are
     * protected by the process lock. Do not take the global VFS lock here:
     * descriptor syscalls may already hold the process lock while waiting
     * for VFS, so reversing that order in poll can deadlock sibling threads. */
    uint64_t process_flags = spin_lock_irqsave(&thread->linux_process->lock);
    for (uint64_t i = 0; i < count; ++i) {
        int fd = descriptors[i].fd;
        short requested = descriptors[i].events;
        descriptors[i].revents = 0;
        socket_descriptors[i].fd = -1;
        socket_descriptors[i].events = requested;
        socket_descriptors[i].revents = 0;
        if (fd < 0) continue;
        if (fd < 3 &&
            !linux_fd_in_use(thread->linux_process, (uint32_t)fd)) {
            if (!(thread->linux_process->stdio_open_mask & (1U << fd))) {
                descriptors[i].revents = POLLNVAL;
            } else if (fd == 0) {
                descriptors[i].revents = requested & POLLIN;
            } else {
                descriptors[i].revents = requested & POLLOUT;
            }
            continue;
        }
        if ((uint32_t)fd >= THREAD_LINUX_FD_LIMIT) {
            descriptors[i].revents = POLLNVAL;
            continue;
        }
        if (thread->linux_process->fds[fd]) {
            uint32_t access = thread->linux_process->fd_open_flags[fd] & 3U;
            if (access != LINUX_X86_64_O_WRONLY)
                descriptors[i].revents |= requested & POLLIN;
            if (access == LINUX_X86_64_O_WRONLY ||
                access == LINUX_X86_64_O_RDWR)
                descriptors[i].revents |= requested & POLLOUT;
            continue;
        }
        if (thread->linux_process->dir_fds[fd]) {
            descriptors[i].revents = requested & POLLIN;
            continue;
        }
        if (thread->linux_process->eventfds[fd]) {
            thread_linux_eventfd_t *eventfd =
                thread->linux_process->eventfds[fd];
            if (linux_eventfd_retain(eventfd) != 0)
                descriptors[i].revents = POLLNVAL;
            else {
                held_eventfds[i] = eventfd;
                descriptors[i].revents =
                    linux_eventfd_poll_ready_locked(thread, eventfd, requested);
            }
            continue;
        }
        if (poll_epolls && thread->linux_process->epolls[fd]) {
            thread_linux_epoll_t *epoll = thread->linux_process->epolls[fd];
            if (linux_epoll_retain(epoll) != 0)
                descriptors[i].revents = POLLNVAL;
            else
                held_epolls[i] = epoll;
            continue;
        }
        held[i] = linux_socket_acquire_locked(thread, (uint64_t)fd);
        if (held[i])
            socket_descriptors[i].fd =
                held[i]->backend == LINUX_LOCAL_SOCKET_BACKEND
                    ? -1 : held[i]->lwip_fd;
        else descriptors[i].revents = POLLNVAL;
    }
    spin_unlock_irqrestore(&thread->linux_process->lock, process_flags);

    int local_present = 0;
    int network_present = 0;
    for (uint64_t i = 0; i < count; ++i)
        if (held_eventfds[i] || held_epolls[i]) local_present = 1;
    for (uint64_t i = 0; i < count; ++i) {
        if (held_epolls[i])
            descriptors[i].revents = linux_epoll_poll_ready(
                thread, held_epolls[i], descriptors[i].events);
        if (!held[i] || held[i]->backend != LINUX_LOCAL_SOCKET_BACKEND)
            continue;
        local_present = 1;
        descriptors[i].revents = linux_local_socket_poll_ready(
            held[i], descriptors[i].events);
    }
    for (uint64_t i = 0; i < count; ++i)
        if (held[i] && held[i]->backend != LINUX_LOCAL_SOCKET_BACKEND)
            network_present = 1;
    uint64_t deadline = timeout > 0
        ? apic_ticks() + ((uint64_t)timeout + 9U) / 10U : apic_ticks();
    int socket_ready = 0;
    int socket_error = 0;
    for (;;) {
        int immediate = 0;
        for (uint64_t i = 0; i < count; ++i)
            if (descriptors[i].revents) ++immediate;
        int wait_ms = immediate || timeout == 0 ? 0 : timeout;
        if (local_present && !immediate && timeout != 0) {
            uint64_t now = apic_ticks();
            if (timeout > 0 && now >= deadline) break;
            wait_ms = 10;
            if (timeout > 0) {
                uint64_t remain = deadline - now;
                if (remain == 1 && (uint64_t)timeout % 10U)
                    wait_ms = (int)((uint64_t)timeout % 10U);
            }
        }
        if (local_present && !network_present && wait_ms > 0) {
            sched_sleep_ticks(1);
            socket_ready = 0;
        } else {
            socket_ready = lwip_poll(count ? socket_descriptors : NULL,
                                     (nfds_t)count, wait_ms);
        }
        if (socket_ready < 0) {
            socket_error = linux_socket_errno();
            break;
        }
        for (uint64_t i = 0; i < count; ++i) {
            if (held_epolls[i])
                descriptors[i].revents = linux_epoll_poll_ready(
                    thread, held_epolls[i], descriptors[i].events);
            if (!held[i]) continue;
            if (held[i]->backend == LINUX_LOCAL_SOCKET_BACKEND)
                descriptors[i].revents = linux_local_socket_poll_ready(
                    held[i], descriptors[i].events);
            else
                descriptors[i].revents = socket_descriptors[i].revents;
        }
        uint64_t event_flags =
            spin_lock_irqsave(&thread->linux_process->lock);
        for (uint64_t i = 0; i < count; ++i)
            if (held_eventfds[i])
                descriptors[i].revents =
                    linux_eventfd_poll_ready_locked(
                        thread, held_eventfds[i], descriptors[i].events);
        spin_unlock_irqrestore(&thread->linux_process->lock, event_flags);
        int ready_now = 0;
        for (uint64_t i = 0; i < count; ++i)
            if (descriptors[i].revents) ++ready_now;
        if (ready_now || timeout == 0 || !local_present) {
            socket_ready = ready_now;
            break;
        }
        if (timeout > 0 && apic_ticks() >= deadline) {
            socket_ready = 0;
            break;
        }
    }
    for (uint64_t i = 0; i < count; ++i) {
        if (!held[i]) continue;
        linux_socket_release(held[i], 1);
    }
    uint64_t event_flags =
        spin_lock_irqsave(&thread->linux_process->lock);
    /* A concurrent close can leave poll holding the last reference. */
    for (uint64_t i = 0; i < count; ++i)
        if (held_eventfds[i] && linux_eventfd_drop(held_eventfds[i]))
            kfree(held_eventfds[i]);
    for (uint64_t i = 0; i < count; ++i)
        if (held_epolls[i] && linux_epoll_drop(held_epolls[i]))
            kfree(held_epolls[i]);
    spin_unlock_irqrestore(&thread->linux_process->lock, event_flags);
    kfree(storage);
    if (socket_ready < 0) return -socket_error;
    int ready = 0;
    for (uint64_t i = 0; i < count; ++i)
        if (descriptors[i].revents) ++ready;
    return ready;
}

static int linux_epoll_create1(thread_t *thread, uint32_t flags) {
    if (!thread || !thread->linux_process) return -LINUX_EBADF;
    if (flags & ~LINUX_EPOLL_CLOEXEC) return -LINUX_EINVAL;
    thread_linux_epoll_t *epoll = kmalloc(sizeof(*epoll));
    if (!epoll) return -LINUX_ENOMEM;
    memset(epoll, 0, sizeof(*epoll));
    epoll->refs = 1;
    thread_linux_process_t *process = thread->linux_process;
    uint64_t lock_flags = spin_lock_irqsave(&process->lock);
    uint32_t fd = 3;
    while (fd < THREAD_LINUX_FD_LIMIT && linux_fd_in_use(process, fd)) ++fd;
    if (fd < THREAD_LINUX_FD_LIMIT) {
        process->epolls[fd] = epoll;
        process->fd_flags[fd] = flags & LINUX_EPOLL_CLOEXEC ? 1U : 0U;
    }
    spin_unlock_irqrestore(&process->lock, lock_flags);
    if (fd == THREAD_LINUX_FD_LIMIT) {
        kfree(epoll);
        return -LINUX_EMFILE;
    }
    return (int)fd;
}

static int linux_epoll_ctl(thread_t *thread, uint32_t epfd, int operation,
                           uint32_t fd, uint64_t user_event) {
    if (!thread || !thread->linux_process || epfd < 3 ||
        epfd >= THREAD_LINUX_FD_LIMIT ||
        (fd < 3 && !linux_fd_in_use(thread->linux_process, fd)) ||
        fd >= THREAD_LINUX_FD_LIMIT)
        return -LINUX_EBADF;
    if (epfd == fd) return -LINUX_EINVAL;
    linux_epoll_event_t event = {0};
    if (operation != LINUX_EPOLL_CTL_DEL) {
        const uint32_t supported = LINUX_EPOLLIN | LINUX_EPOLLPRI |
            LINUX_EPOLLOUT | LINUX_EPOLLERR | LINUX_EPOLLHUP |
            LINUX_EPOLLRDHUP | LINUX_EPOLLET | LINUX_EPOLLONESHOT;
        if (operation != LINUX_EPOLL_CTL_ADD &&
            operation != LINUX_EPOLL_CTL_MOD)
            return -LINUX_EINVAL;
        if (!user_event ||
            !user_range(thread, user_event, sizeof(event), 0) ||
            copy_from_user(thread, user_event, &event, sizeof(event)) != 0)
            return -LINUX_EFAULT;
        if (event.events & ~supported) return -LINUX_EINVAL;
    }
    thread_linux_process_t *process = thread->linux_process;
    uint64_t lock_flags = spin_lock_irqsave(&process->lock);
    thread_linux_epoll_t *epoll = process->epolls[epfd];
    thread_linux_socket_t *socket = process->sockets[fd];
    thread_linux_eventfd_t *eventfd = process->eventfds[fd];
    if (!epoll || !linux_fd_in_use(process, fd)) {
        spin_unlock_irqrestore(&process->lock, lock_flags);
        return -LINUX_EBADF;
    }
    if ((!socket && !eventfd) || process->epolls[fd]) {
        spin_unlock_irqrestore(&process->lock, lock_flags);
        return -1;
    }
    uint64_t lwip_readable_generation = 0;
    uint64_t lwip_writable_generation = 0;
    uint64_t lwip_error_generation = 0;
    if (operation != LINUX_EPOLL_CTL_DEL && socket &&
        socket->backend != LINUX_LOCAL_SOCKET_BACKEND &&
        lwip_socket_readiness_generations(
            socket->lwip_fd, &lwip_readable_generation,
            &lwip_writable_generation, &lwip_error_generation) != 0) {
        spin_unlock_irqrestore(&process->lock, lock_flags);
        return -LINUX_EBADF;
    }
    uint64_t eventfd_readable_generation = eventfd
        ? eventfd->readable_generation : 0;
    if (operation != LINUX_EPOLL_CTL_DEL && eventfd &&
        eventfd->is_signalfd && linux_signalfd_pending(thread, eventfd))
        --eventfd_readable_generation;
    uint32_t index;
    for (index = 0; index < epoll->count; ++index)
        if ((socket && epoll->watches[index].socket == socket) ||
            (eventfd && epoll->watches[index].eventfd == eventfd)) break;
    if (operation == LINUX_EPOLL_CTL_ADD) {
        if (index != epoll->count) {
            spin_unlock_irqrestore(&process->lock, lock_flags);
            return -LINUX_EEXIST;
        }
        if (epoll->count == THREAD_LINUX_EPOLL_EVENT_LIMIT) {
            spin_unlock_irqrestore(&process->lock, lock_flags);
            return -LINUX_ENOSPC;
        }
        if (eventfd && linux_eventfd_retain(eventfd) != 0) {
            spin_unlock_irqrestore(&process->lock, lock_flags);
            return -LINUX_EOVERFLOW;
        }
        index = epoll->count++;
    } else if (index == epoll->count) {
        spin_unlock_irqrestore(&process->lock, lock_flags);
        return -LINUX_ENOENT;
    } else if (operation == LINUX_EPOLL_CTL_DEL) {
        thread_linux_eventfd_t *removed = epoll->watches[index].eventfd;
        epoll->watches[index] = epoll->watches[--epoll->count];
        if (removed && linux_eventfd_drop(removed)) kfree(removed);
        spin_unlock_irqrestore(&process->lock, lock_flags);
        return 0;
    }
    uint32_t generation = ++epoll->watch_generation;
    if (!generation) generation = ++epoll->watch_generation;
    epoll->watches[index] = (thread_linux_epoll_watch_t) {
        .fd = fd,
        .events = event.events,
        .generation = generation,
        .data = event.data,
        .eventfd_readable_generation = eventfd_readable_generation,
        .eventfd_writable_generation = eventfd
            ? eventfd->writable_generation : 0,
        .socket_readable_generation = socket &&
            socket->backend == LINUX_LOCAL_SOCKET_BACKEND
                ? socket->local_readable_generation : 0,
        .socket_writable_generation = socket &&
            socket->backend == LINUX_LOCAL_SOCKET_BACKEND
                ? socket->local_writable_generation : 0,
        .socket_hangup_generation = socket &&
            socket->backend == LINUX_LOCAL_SOCKET_BACKEND
                ? socket->local_hangup_generation : 0,
        .socket_error_generation = socket &&
            socket->backend == LINUX_LOCAL_SOCKET_BACKEND
                ? socket->local_error_generation : 0,
        .lwip_readable_generation = lwip_readable_generation,
        .lwip_writable_generation = lwip_writable_generation,
        .lwip_error_generation = lwip_error_generation,
        .socket = socket,
        .eventfd = eventfd,
    };
    spin_unlock_irqrestore(&process->lock, lock_flags);
    return 0;
}

#endif /* __x86_64__ */

static int linux_epoll_pwait(thread_t *thread, uint32_t epfd,
                             uint64_t user_events, int max_events,
                             int timeout, uint64_t user_sigmask,
                             uint64_t sigset_size,
                             thread_linux_epoll_t *peek_epoll) {
    if (!thread || !thread->linux_process ||
        (!peek_epoll && (epfd < 3 || epfd >= THREAD_LINUX_FD_LIMIT)))
        return -LINUX_EBADF;
    /* Linux permits maxevents to exceed the number of watched fds; the
     * internal watch capacity bounds how many events can actually be returned.
     * D-Bus asks for 64 events even when its loop has fewer watches. */
    if (max_events < 1 || timeout < -1)
        return -LINUX_EINVAL;
    if (!peek_epoll && (!user_events ||
        !user_range(thread, user_events,
                    (uint64_t)max_events * sizeof(linux_epoll_event_t), 1)))
        return -LINUX_EFAULT;
    /* Signal delivery is not implemented; accept the null mask form mlibc
     * uses and reject attempts to replace the signal mask. */
    if (user_sigmask || (sigset_size && sigset_size != sizeof(uint64_t)))
        return -LINUX_EINVAL;

    int remaining_timeout = timeout;
retry_epoll_wait: ;
    thread_linux_process_t *process = thread->linux_process;
    uint64_t lock_flags = spin_lock_irqsave(&process->lock);
    thread_linux_epoll_t *epoll = peek_epoll ? peek_epoll : process->epolls[epfd];
    if (!epoll) {
        spin_unlock_irqrestore(&process->lock, lock_flags);
        return -LINUX_EBADF;
    }
    if (epoll->refs == UINT32_MAX) {
        spin_unlock_irqrestore(&process->lock, lock_flags);
        return -LINUX_EOVERFLOW;
    }
    ++epoll->refs;
    uint32_t count = epoll->count;
    thread_linux_epoll_watch_t watches[THREAD_LINUX_EPOLL_EVENT_LIMIT];
    memcpy(watches, epoll->watches, count * sizeof(watches[0]));
    int has_pending_edge = 0;
    int has_enabled_watch = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (watches[i].ready_events) has_pending_edge = 1;
        if (!watches[i].disabled) has_enabled_watch = 1;
    }
    uint32_t retained_eventfds = 0;
    for (; retained_eventfds < count; ++retained_eventfds) {
        if (watches[retained_eventfds].eventfd &&
            linux_eventfd_retain(watches[retained_eventfds].eventfd) != 0)
            break;
    }
    if (retained_eventfds != count) {
        while (retained_eventfds) {
            thread_linux_eventfd_t *held =
                watches[--retained_eventfds].eventfd;
            if (held && linux_eventfd_drop(held)) kfree(held);
        }
        int free_epoll = linux_epoll_drop(epoll);
        spin_unlock_irqrestore(&process->lock, lock_flags);
        if (free_epoll) kfree(epoll);
        return -LINUX_EOVERFLOW;
    }
    spin_unlock_irqrestore(&process->lock, lock_flags);

    struct pollfd descriptors[THREAD_LINUX_EPOLL_EVENT_LIMIT];
    for (uint32_t i = 0; i < count; ++i) {
        descriptors[i].fd = watches[i].disabled
            ? -1 : (int)watches[i].fd;
        descriptors[i].events = 0;
        if (watches[i].events & LINUX_EPOLLIN)
            descriptors[i].events |= POLLIN;
        if (watches[i].events & LINUX_EPOLLPRI)
            descriptors[i].events |= POLLPRI;
        if (watches[i].events & LINUX_EPOLLOUT)
            descriptors[i].events |= POLLOUT;
        if (watches[i].events & LINUX_EPOLLRDHUP)
            descriptors[i].events |= POLLHUP;
        descriptors[i].revents = 0;
    }
    int poll_result;
    int poll_timeout = has_pending_edge ? 0 : remaining_timeout;
    if (!has_enabled_watch && !has_pending_edge && remaining_timeout != 0) {
        /* Poll with a bounded interval so another thread can rearm a disabled
         * one-shot watch without leaving this waiter asleep indefinitely. */
        poll_timeout = remaining_timeout < 0 || remaining_timeout > 10
            ? 10 : remaining_timeout;
    }
#if defined(__aarch64__)
    poll_result = linux_aarch64_poll_core(thread, descriptors, count,
                                          poll_timeout, 0);
#else
    poll_result = linux_x86_64_poll_core(thread, descriptors, count,
                                         poll_timeout, 0);
#endif
    if (poll_result < 0) {
        lock_flags = spin_lock_irqsave(&process->lock);
        for (uint32_t i = 0; i < count; ++i)
            if (watches[i].eventfd &&
                linux_eventfd_drop(watches[i].eventfd))
                kfree(watches[i].eventfd);
        int free_epoll = linux_epoll_drop(epoll);
        spin_unlock_irqrestore(&process->lock, lock_flags);
        if (free_epoll) kfree(epoll);
        return poll_result;
    }

    linux_epoll_event_t ready[THREAD_LINUX_EPOLL_EVENT_LIMIT];
    int ready_count = 0;
    lock_flags = spin_lock_irqsave(&process->lock);
    for (uint32_t i = 0; i < count; ++i) {
        short revents = descriptors[i].revents;
        uint32_t live_fd = THREAD_LINUX_FD_LIMIT;
        for (uint32_t fd = 0; fd < THREAD_LINUX_FD_LIMIT; ++fd)
            if ((watches[i].socket &&
                 process->sockets[fd] == watches[i].socket) ||
                (watches[i].eventfd &&
                 process->eventfds[fd] == watches[i].eventfd)) {
                live_fd = fd;
                break;
            }
        uint32_t watch_index;
        for (watch_index = 0; watch_index < epoll->count; ++watch_index)
            if ((watches[i].socket &&
                 epoll->watches[watch_index].socket == watches[i].socket) ||
                (watches[i].eventfd &&
                 epoll->watches[watch_index].eventfd == watches[i].eventfd))
                break;
        if (watch_index == epoll->count) continue;
        thread_linux_epoll_watch_t *watch = &epoll->watches[watch_index];
        if (watch->generation != watches[i].generation) continue;
        /* A concurrent close may recycle the snapshotted numeric fd while
         * another duplicate still keeps the watched socket alive. Ignore a
         * readiness result from that recycled fd and use the alias next time. */
        int original_fd_live = watches[i].fd < THREAD_LINUX_FD_LIMIT &&
            (watches[i].socket
                ? process->sockets[watches[i].fd] == watches[i].socket
                : process->eventfds[watches[i].fd] == watches[i].eventfd);
        if (!original_fd_live) {
            if (peek_epoll) continue;
            if (live_fd < THREAD_LINUX_FD_LIMIT)
                epoll->watches[watch_index].fd = live_fd;
            else {
                thread_linux_eventfd_t *removed =
                    epoll->watches[watch_index].eventfd;
                epoll->watches[watch_index] =
                    epoll->watches[--epoll->count];
                if (removed && linux_eventfd_drop(removed)) kfree(removed);
            }
            continue;
        }
        if (live_fd == THREAD_LINUX_FD_LIMIT) {
            if (peek_epoll) continue;
            epoll->watches[watch_index] = epoll->watches[--epoll->count];
            continue;
        }
        if (!peek_epoll) epoll->watches[watch_index].fd = live_fd;
        thread_linux_epoll_watch_t shadow = *watch;
        if (peek_epoll) watch = &shadow;
        if (watch->disabled) continue;
        uint32_t occurred = 0;
        if (revents & (POLLIN | POLLHUP)) occurred |= LINUX_EPOLLIN;
        if (revents & POLLPRI) occurred |= LINUX_EPOLLPRI;
        if (revents & POLLOUT) occurred |= LINUX_EPOLLOUT;
        if (revents & POLLERR) occurred |= LINUX_EPOLLERR;
        if (revents & POLLHUP) occurred |= LINUX_EPOLLHUP | LINUX_EPOLLRDHUP;
        occurred &= watch->events | LINUX_EPOLLERR | LINUX_EPOLLHUP;
        if (watch->events & LINUX_EPOLLET) {
            uint32_t edge = occurred & ~watch->last_ready_events;
            if (watch->eventfd) {
                if ((watch->events & LINUX_EPOLLIN) &&
                    watch->eventfd_readable_generation !=
                        watch->eventfd->readable_generation)
                    edge |= LINUX_EPOLLIN;
                if ((watch->events & LINUX_EPOLLOUT) &&
                    watch->eventfd_writable_generation !=
                        watch->eventfd->writable_generation)
                    edge |= LINUX_EPOLLOUT;
                watch->eventfd_readable_generation =
                    watch->eventfd->readable_generation;
                watch->eventfd_writable_generation =
                    watch->eventfd->writable_generation;
            }
            if (watch->socket &&
                watch->socket->backend == LINUX_LOCAL_SOCKET_BACKEND) {
                if (watch->socket_readable_generation !=
                    watch->socket->local_readable_generation)
                    edge |= watch->events &
                        (LINUX_EPOLLIN | LINUX_EPOLLPRI);
                if (watch->socket_writable_generation !=
                    watch->socket->local_writable_generation)
                    edge |= watch->events & LINUX_EPOLLOUT;
                if (watch->socket_hangup_generation !=
                    watch->socket->local_hangup_generation)
                    edge |= LINUX_EPOLLHUP |
                        (watch->events & LINUX_EPOLLRDHUP);
                if (watch->socket_error_generation !=
                    watch->socket->local_error_generation)
                    edge |= LINUX_EPOLLERR;
                watch->socket_readable_generation =
                    watch->socket->local_readable_generation;
                watch->socket_writable_generation =
                    watch->socket->local_writable_generation;
                watch->socket_hangup_generation =
                    watch->socket->local_hangup_generation;
                watch->socket_error_generation =
                    watch->socket->local_error_generation;
            }
            if (watch->socket &&
                watch->socket->backend != LINUX_LOCAL_SOCKET_BACKEND) {
                uint64_t readable_generation = 0;
                uint64_t writable_generation = 0;
                uint64_t error_generation = 0;
                if (lwip_socket_readiness_generations(
                        watch->socket->lwip_fd, &readable_generation,
                        &writable_generation, &error_generation) == 0) {
                    if (watch->lwip_readable_generation !=
                        readable_generation)
                        edge |= watch->events &
                            (LINUX_EPOLLIN | LINUX_EPOLLPRI);
                    if (watch->lwip_writable_generation !=
                        writable_generation)
                        edge |= watch->events & LINUX_EPOLLOUT;
                    if (watch->lwip_error_generation != error_generation)
                        edge |= LINUX_EPOLLERR;
                    watch->lwip_readable_generation =
                        readable_generation;
                    watch->lwip_writable_generation =
                        writable_generation;
                    watch->lwip_error_generation = error_generation;
                }
            }
            watch->last_ready_events = occurred;
            watch->ready_events |= edge;
            occurred = watch->ready_events;
        }
        if (!occurred || ready_count >= max_events) continue;
        ready[ready_count].events = occurred;
        ready[ready_count].data = watch->data;
        ++ready_count;
        if (watch->events & LINUX_EPOLLET)
            watch->ready_events &= ~occurred;
        if (watch->events & LINUX_EPOLLONESHOT)
            watch->disabled = 1;
    }
    for (uint32_t i = 0; i < count; ++i)
        if (watches[i].eventfd && linux_eventfd_drop(watches[i].eventfd))
            kfree(watches[i].eventfd);
    int free_epoll = linux_epoll_drop(epoll);
    spin_unlock_irqrestore(&process->lock, lock_flags);
    if (free_epoll) kfree(epoll);
    if (!ready_count && !has_enabled_watch && !has_pending_edge &&
        remaining_timeout != 0) {
        if (remaining_timeout > 0) {
            remaining_timeout -= poll_timeout;
            if (remaining_timeout <= 0) return 0;
        }
        goto retry_epoll_wait;
    }
    if (!peek_epoll && ready_count &&
        copy_to_user(thread, user_events, ready,
                     (uint64_t)ready_count * sizeof(ready[0])) != 0)
        return -LINUX_EFAULT;
    return ready_count;
}

/* Only private futexes are supported until the kernel has shared mappings. */

static uint32_t linux_futex_bucket(uint64_t pml4, uint64_t address) {
    uint64_t key = (address >> 2) ^ (pml4 >> 12) ^ (address >> 17);
    key ^= key >> 29;
    return (uint32_t)key & (LINUX_FUTEX_BUCKETS - 1U);
}

/* Caller holds the scheduler lock. */
static void linux_futex_remove_locked(thread_t *thread) {
    if (!thread || !thread->linux_futex_waiting) return;
    uint32_t bucket = linux_futex_bucket(thread->linux_futex_pml4,
                                         thread->linux_futex_address);
    thread_t **link = &linux_futex_queues[bucket];
    while (*link && *link != thread) link = &(*link)->linux_futex_next;
    if (*link == thread) *link = thread->linux_futex_next;
    thread->linux_futex_next = 0;
    thread->linux_futex_bitset = 0U;
    thread->linux_futex_waiting = 0;
}

/* Caller holds the scheduler lock. `bitset` is nonzero for WAIT_BITSET
 * waiters, and `maximum` is the Linux futex wake count. */
static uint32_t linux_futex_wake_locked(uint64_t pml4, uint64_t address,
                                        uint32_t maximum, uint32_t bitset) {
    uint32_t bucket = linux_futex_bucket(pml4, address);
    thread_t **link = &linux_futex_queues[bucket];
    uint32_t woken = 0U;
    while (*link && woken < maximum) {
        thread_t *waiter = *link;
        if (waiter->linux_futex_pml4 != pml4 ||
            waiter->linux_futex_address != address ||
            !(waiter->linux_futex_bitset & bitset)) {
            link = &waiter->linux_futex_next;
            continue;
        }
        *link = waiter->linux_futex_next;
        waiter->linux_futex_next = 0;
        waiter->linux_futex_bitset = 0U;
        waiter->linux_futex_waiting = 0;
        if (waiter->state == THREAD_BLOCKED) {
            sched_wake_locked(waiter);
            ++woken;
        }
    }
    return woken;
}

static void linux_futex_wake_one_locked(uint64_t pml4, uint64_t address) {
    (void)linux_futex_wake_locked(pml4, address, 1U,
                                  LINUX_FUTEX_BITSET_MATCH_ANY);
}

static int linux_futex_timespec_to_ticks(const linux_timespec64_t *timeout,
                                         uint64_t *ticks_out) {
    if (!timeout || !ticks_out || timeout->tv_sec < 0 ||
        timeout->tv_nsec < 0 || timeout->tv_nsec >= 1000000000LL ||
        (uint64_t)timeout->tv_sec > UINT64_MAX / KERNEL_CLOCK_TICK_HZ)
        return -LINUX_FUTEX_EINVAL;
    uint64_t ticks = (uint64_t)timeout->tv_sec * KERNEL_CLOCK_TICK_HZ;
    uint64_t fractional =
        ((uint64_t)timeout->tv_nsec * KERNEL_CLOCK_TICK_HZ + 999999999ULL) /
        1000000000ULL;
    if (ticks > UINT64_MAX - fractional)
        return -LINUX_FUTEX_EINVAL;
    *ticks_out = ticks + fractional;
    return 0;
}

static int linux_futex_wait_deadline(
    thread_t *thread, uint32_t command, int clock_realtime,
    uint64_t timeout_ptr, uint64_t *deadline_out, int *immediate_timeout) {
    *deadline_out = 0U;
    *immediate_timeout = 0;
    if (!timeout_ptr) return 0;

    linux_timespec64_t timeout;
    if (copy_from_user(thread, timeout_ptr, &timeout, sizeof(timeout)) != 0)
        return -LINUX_FUTEX_EFAULT;
    uint64_t ticks = 0U;
    if (linux_futex_timespec_to_ticks(&timeout, &ticks) != 0)
        return -LINUX_FUTEX_EINVAL;

    uint64_t now = apic_ticks();
    if (command == LINUX_FUTEX_WAIT) {
        if (!ticks) {
            *immediate_timeout = 1;
            return 0;
        }
        *deadline_out = ticks > UINT64_MAX - now ? UINT64_MAX : now + ticks;
        return 0;
    }

    /* WAIT_BITSET uses an absolute deadline. CLOCK_REALTIME converts that
     * deadline to a monotonic scheduler tick; the kernel timer queue itself
     * never depends on wall-clock changes. */
    if (clock_realtime) {
        kernel_timespec64_t realtime_now;
        if (kernel_clock_get_realtime(now, &realtime_now) != 0)
            return -LINUX_FUTEX_EINVAL;
        if (timeout.tv_sec < realtime_now.tv_sec ||
            (timeout.tv_sec == realtime_now.tv_sec &&
             timeout.tv_nsec <= realtime_now.tv_nsec)) {
            *immediate_timeout = 1;
            return 0;
        }

        linux_timespec64_t remaining = {0};
        remaining.tv_sec = timeout.tv_sec - realtime_now.tv_sec;
        remaining.tv_nsec = timeout.tv_nsec - realtime_now.tv_nsec;
        if (remaining.tv_nsec < 0) {
            --remaining.tv_sec;
            remaining.tv_nsec += 1000000000LL;
        }
        if (linux_futex_timespec_to_ticks(&remaining, &ticks) != 0)
            return -LINUX_FUTEX_EINVAL;
        *deadline_out = ticks > UINT64_MAX - now ? UINT64_MAX : now + ticks;
        return 0;
    }

    /* CLOCK_MONOTONIC is expressed in the same tick epoch returned by the
     * Linux monotonic clock ABI. */
    if (ticks <= now) {
        *immediate_timeout = 1;
        return 0;
    }
    *deadline_out = ticks;
    return 0;
}

static uint64_t linux_futex_syscall(thread_t *thread, uint64_t user_address,
                                    uint64_t operation, uint64_t value,
                                    uint64_t timeout_ptr, uint64_t bitset_arg) {
    uint32_t op = (uint32_t)operation;
    uint32_t command = op & LINUX_FUTEX_CMD_MASK;
    uint32_t operation_flags = op & ~LINUX_FUTEX_CMD_MASK;
    int is_wait = command == LINUX_FUTEX_WAIT ||
                  command == LINUX_FUTEX_WAIT_BITSET;
    int is_bitset = command == LINUX_FUTEX_WAIT_BITSET ||
                    command == LINUX_FUTEX_WAKE_BITSET;
    int clock_realtime =
        (operation_flags & LINUX_FUTEX_CLOCK_REALTIME) != 0U;
    uint32_t bitset = is_bitset ? (uint32_t)bitset_arg
                                : LINUX_FUTEX_BITSET_MATCH_ANY;

    /* Shared-key futexes are not implemented; unflagged calls retain the
     * current private address-space key. CLOCK_REALTIME is valid only for
     * the absolute WAIT_BITSET operation in this supported subset. */
    if (!thread ||
        (operation_flags & ~(LINUX_FUTEX_PRIVATE_FLAG |
                             LINUX_FUTEX_CLOCK_REALTIME)) ||
        (command != LINUX_FUTEX_WAIT && command != LINUX_FUTEX_WAKE &&
         command != LINUX_FUTEX_WAIT_BITSET &&
         command != LINUX_FUTEX_WAKE_BITSET) ||
        (clock_realtime && command != LINUX_FUTEX_WAIT_BITSET))
        return (uint64_t)(int64_t)-LINUX_FUTEX_ENOSYS;
    if ((is_bitset && !bitset) || (user_address & 3U))
        return (uint64_t)(int64_t)-LINUX_FUTEX_EINVAL;
    if (!user_range(thread, user_address, sizeof(uint32_t), 0))
        return (uint64_t)(int64_t)-LINUX_FUTEX_EFAULT;

    if (is_wait) {
        uint64_t wait_deadline = 0U;
        int immediate_timeout = 0;
        int deadline_rc = linux_futex_wait_deadline(
            thread, command, clock_realtime, timeout_ptr, &wait_deadline,
            &immediate_timeout);
        if (deadline_rc != 0)
            return (uint64_t)(int64_t)deadline_rc;

        sched_lock();
        if (!user_range(thread, user_address, sizeof(uint32_t), 0)) {
            sched_unlock();
            return (uint64_t)(int64_t)-LINUX_FUTEX_EFAULT;
        }
        user_access_begin();
        uint32_t observed = __atomic_load_n(
            (const uint32_t *)user_address, __ATOMIC_SEQ_CST);
        user_access_end();
        if (observed != (uint32_t)value) {
            sched_unlock();
            return (uint64_t)(int64_t)-LINUX_FUTEX_EAGAIN;
        }
        if (immediate_timeout) {
            sched_unlock();
            return (uint64_t)(int64_t)-LINUX_FUTEX_ETIMEDOUT;
        }
        if (thread->linux_futex_waiting) {
            sched_unlock();
            return (uint64_t)(int64_t)-LINUX_FUTEX_EINVAL;
        }

        uint32_t bucket = linux_futex_bucket(thread->pml4, user_address);
        thread->linux_futex_address = user_address;
        thread->linux_futex_pml4 = thread->pml4;
        thread->linux_futex_bitset = bitset;
        thread->linux_futex_next = linux_futex_queues[bucket];
        thread->linux_futex_waiting = 1U;
        thread->linux_futex_timed_out = 0U;
        linux_futex_queues[bucket] = thread;
        thread->wake_deadline_tick = wait_deadline;
        thread->state = THREAD_BLOCKED;
        schedule_locked();
        sched_lock();
        linux_futex_remove_locked(thread);
        int timed_out = thread->linux_futex_timed_out;
        thread->linux_futex_timed_out = 0U;
        sched_unlock();
        return timed_out
            ? (uint64_t)(int64_t)-LINUX_FUTEX_ETIMEDOUT : 0U;
    }

    if (value > INT32_MAX)
        return (uint64_t)(int64_t)-LINUX_FUTEX_EINVAL;
    sched_lock();
    if (!user_range(thread, user_address, sizeof(uint32_t), 0)) {
        sched_unlock();
        return (uint64_t)(int64_t)-LINUX_FUTEX_EFAULT;
    }
    uint32_t woken = linux_futex_wake_locked(
        thread->pml4, user_address, (uint32_t)value, bitset);
    sched_unlock();
    return woken;
}

void syscall_futex_timeout_locked(struct thread *opaque_thread) {
    thread_t *thread = (thread_t *)opaque_thread;
    if (!thread || !thread->linux_futex_waiting) return;
    linux_futex_remove_locked(thread);
    thread->linux_futex_timed_out = 1;
}

#define LINUX_ROBUST_LIST_LIMIT 2048U
#define LINUX_ROBUST_FUTEX_TID_MASK 0x3FFFFFFFU
#define LINUX_ROBUST_FUTEX_WAITERS 0x80000000U
#define LINUX_ROBUST_FUTEX_OWNER_DIED 0x40000000U

/* Mark one robust futex owned by the exiting thread and wake one waiter.
 * Runs with the scheduler lock held, like the existing clear-child-TID wake. */
static void linux_robust_futex_wake_locked(thread_t *thread, uint64_t entry,
                                            int64_t futex_offset) {
    if (!thread || !entry) return;
    uint64_t address;
    if (futex_offset >= 0) {
        if (entry > UINT64_MAX - (uint64_t)futex_offset) return;
        address = entry + (uint64_t)futex_offset;
    } else {
        uint64_t magnitude = (uint64_t)(-(futex_offset + 1)) + 1U;
        if (entry < magnitude) return;
        address = entry - magnitude;
    }
    if ((address & 3U) ||
        !user_range(thread, address, sizeof(uint32_t), 1))
        return;
    uint32_t owner_tid = (uint32_t)thread->id & LINUX_ROBUST_FUTEX_TID_MASK;
    for (uint32_t attempt = 0U; attempt < 4U; ++attempt) {
        uint32_t value;
        user_access_begin();
        value = __atomic_load_n((const uint32_t *)(uintptr_t)address,
                                __ATOMIC_SEQ_CST);
        user_access_end();
        if ((value & LINUX_ROBUST_FUTEX_TID_MASK) != owner_tid) return;
        uint32_t desired = (value & LINUX_ROBUST_FUTEX_WAITERS) |
                           LINUX_ROBUST_FUTEX_OWNER_DIED;
        user_access_begin();
        int swapped = __atomic_compare_exchange_n(
            (uint32_t *)(uintptr_t)address, &value, desired, 0,
            __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
        user_access_end();
        if (swapped) {
            linux_futex_wake_one_locked(thread->pml4, address);
            return;
        }
    }
}

/* Walk the registered robust list before the exiting thread's user mappings
 * disappear. Pointers with the PI low-bit encoding are intentionally refused
 * because PI futex operations are not supported by this kernel. */
static void linux_robust_list_exit_locked(thread_t *thread, uint64_t head) {
    if (!thread || !head || (head & 7U) ||
        !user_range(thread, head, 3U * sizeof(uint64_t), 0))
        return;
    uint64_t entry;
    uint64_t futex_offset_raw;
    uint64_t pending;
    user_access_begin();
    entry = __atomic_load_n((const uint64_t *)(uintptr_t)head,
                            __ATOMIC_SEQ_CST);
    futex_offset_raw = __atomic_load_n(
        (const uint64_t *)(uintptr_t)(head + 8U), __ATOMIC_SEQ_CST);
    pending = __atomic_load_n((const uint64_t *)(uintptr_t)(head + 16U),
                              __ATOMIC_SEQ_CST);
    user_access_end();
    int64_t futex_offset = (int64_t)futex_offset_raw;
    int completed = 0;
    for (uint32_t traversed = 0U; traversed < LINUX_ROBUST_LIST_LIMIT;
         ++traversed) {
        if (entry == head) {
            completed = 1;
            break;
        }
        if (!entry || (entry & 7U) ||
            !user_range(thread, entry, sizeof(uint64_t), 0))
            return;
        uint64_t next;
        user_access_begin();
        next = __atomic_load_n((const uint64_t *)(uintptr_t)entry,
                               __ATOMIC_SEQ_CST);
        user_access_end();
        if (entry != pending)
            linux_robust_futex_wake_locked(thread, entry, futex_offset);
        entry = next;
    }
    if (completed && pending && !(pending & 7U))
        linux_robust_futex_wake_locked(thread, pending, futex_offset);
}

void syscall_thread_exit_locked(struct thread *opaque_thread) {
    thread_t *thread = (thread_t *)opaque_thread;
    if (!thread) return;
    /* A killed or otherwise exited waiter must never remain linked in a
     * futex bucket for reuse of this thread structure to wake later. */
    linux_futex_remove_locked(thread);
    thread->linux_futex_bitset = 0U;
    thread->linux_futex_timed_out = 0U;
    thread->wake_deadline_tick = 0U;
    if (!thread->exit_cleanup_deferred)
        syscall_vfs_thread_exit_locked(thread);
#if defined(__x86_64__)
    thread_linux_socket_t *local_socket =
        linux_local_socket_reclaim_thread_ref(thread);
    if (local_socket && linux_socket_reference_drop(local_socket))
        linux_socket_close_deferred(local_socket);
#elif defined(__aarch64__)
    thread_linux_socket_t *local_socket =
        linux_local_socket_reclaim_thread_ref(thread);
    if (local_socket && linux_socket_reference_drop(local_socket))
        linux_aarch64_socket_close_deferred(local_socket);
#endif
    if (thread->syscall_personality != THREAD_SYSCALL_LINUX_X86_64 &&
        thread->syscall_personality != THREAD_SYSCALL_LINUX_AARCH64)
        return;
#if defined(__x86_64__)
    /* SYS_exit ends only the calling thread; the thread group becomes a zombie
     * only when its last member exits. This hook is reached for every Linux
     * thread death with the scheduler lock held and with this thread still
     * counted live. Deciding "last member" here makes that decision atomic
     * with the caller's transition to THREAD_DEAD: concurrent exits are
     * serialized by the scheduler lock, so exactly one thread observes count
     * 1 and records the process exit. A thread that is not last leaves wait
     * status and SIGCHLD untouched. */
    linux_x86_64_thread_exit_complete_locked(thread);
#endif
    thread_t *current = sched_current();
    /* User memory is directly accessible only in the active address space.
     * External supervisor kills must not dereference it; robust cleanup then
     * remains a documented limitation for those exits. */
    if (!current || current->pml4 != thread->pml4) return;

    uint64_t robust_head = thread->linux_robust_list_head;
    uint64_t robust_length = thread->linux_robust_list_length;
    thread->linux_robust_list_head = 0;
    thread->linux_robust_list_length = 0;
    if (robust_head && robust_length == 3U * sizeof(uint64_t))
        linux_robust_list_exit_locked(thread, robust_head);

    uint64_t address = thread->linux_clear_tid_address;
    thread->linux_clear_tid_address = 0;
    if (!address) return;
    if (!user_range(thread, address, sizeof(uint32_t), 1)) return;
    user_access_begin();
    __atomic_store_n((uint32_t *)address, 0, __ATOMIC_SEQ_CST);
    user_access_end();
    linux_futex_wake_one_locked(thread->pml4, address);
}

#if defined(__x86_64__)
#define LINUX_RANDOM_MAX 4096U
#define LINUX_IOV_MAX 32U

#define LINUX_DT_UNKNOWN 0U
#define LINUX_DT_DIR 4U
#define LINUX_DT_REG 8U
#define LINUX_DT_LNK 10U

static char *linux_thread_cwd(thread_t *t) {
    return t->linux_process->cwd;
}

static int linux_stat_from_info(const vfs_node_info_t *info, uint64_t inode,
                                linux_x86_64_stat_t *stat) {
    if (!info || !stat || info->size > INT64_MAX)
        return -LINUX_EOVERFLOW;
    memset(stat, 0, sizeof(*stat));
    stat->st_ino = info->inode ? info->inode : inode;
    stat->st_nlink = (info->flags & VFS_NODE_DIRECTORY) ? 2 : 1;
    stat->st_mode = info->mode ? info->mode
                       : (info->flags & VFS_NODE_DIRECTORY)
                             ? LINUX_S_IFDIR | 0755U
                             : LINUX_S_IFREG | 0644U;
    if (info->rdev)
        stat->st_rdev = info->rdev;
    else if ((info->flags & VFS_NODE_CHARACTER) && info->inode == 3)
        stat->st_rdev = LINUX_UDMABUF_RDEV;
    stat->st_size = (int64_t)info->size;
    stat->st_blksize = PAGE_SIZE;
    stat->st_blocks = (int64_t)((info->size + 511U) / 512U);
    stat->st_atime = (int64_t)info->atime;
    stat->st_mtime = (int64_t)info->mtime;
    stat->st_ctime = (int64_t)info->ctime;
    return 0;
}

/* The root filesystem is FAT and does not store Unix permission bits. Linux
 * Wine requires its private /tmp/.wine-<uid> directory to be 0700 and rejects
 * a FAT-reported 0755 before the wine server can start. There is no UID or
 * multi-user isolation in this OS, so expose directories beneath /tmp as a
 * private 0700 namespace. A real tmpfs remains the cleaner long-term home for
 * this policy. */
static void linux_tmp_directory_mode_override(const char *path,
                                              vfs_node_info_t *info) {
    if (!path || !info || !(info->flags & VFS_NODE_DIRECTORY))
        return;
    if (strncmp(path, "/tmp/", 5) == 0)
        info->mode = LINUX_S_IFDIR | 0700U;
}

/* Collapse dot components in place before a path reaches a filesystem
 * backend. This uses the caller's output buffer to keep syscall stack use
 * bounded. */
static int linux_normalize_path(char path[4096]) {
    size_t read = 0;
    size_t written = 1;
    path[0] = '/';
    while (path[read]) {
        while (path[read] == '/') ++read;
        if (!path[read]) break;
        size_t start = read;
        while (path[read] && path[read] != '/') ++read;
        size_t length = read - start;
        if (length == 1 && path[start] == '.') continue;
        if (length == 2 && path[start] == '.' && path[start + 1] == '.') {
            if (written > 1) {
                while (written > 1 && path[written - 1] != '/') --written;
                if (written > 1) --written;
            }
            continue;
        }
        size_t separator = written > 1 ? 1 : 0;
        if (written + separator >= 4096 ||
            length > 4095 - written - separator)
            return -LINUX_EINVAL;
        if (separator) path[written++] = '/';
        memmove(path + written, path + start, length);
        written += length;
    }
    path[written] = '\0';
    return 0;
}

static int linux_append_relative_path(const char *relative,
                                      char output[4096]) {
    size_t written = strlen(output);
    size_t read = 0;
    while (relative[read]) {
        while (relative[read] == '/') ++read;
        if (!relative[read]) break;
        size_t start = read;
        while (relative[read] && relative[read] != '/') ++read;
        size_t length = read - start;
        if (length == 1 && relative[start] == '.') continue;
        if (length == 2 && relative[start] == '.' &&
            relative[start + 1] == '.') {
            if (written > 1) {
                while (written > 1 && output[written - 1] != '/') --written;
                if (written > 1) --written;
            }
            continue;
        }
        size_t separator = written > 1 ? 1 : 0;
        if (written + separator >= 4096 ||
            length > 4095 - written - separator)
            return -LINUX_EINVAL;
        if (separator) output[written++] = '/';
        memcpy(output + written, relative + start, length);
        written += length;
    }
    output[written] = '\0';
    return 0;
}

/* Resolve symbolic links after the pathname has been copied and normalized.
 * The caller must not hold the Linux VFS lock. The post-resolution path is
 * checked against the process's read roots again so a symlink cannot escape
 * the sandbox. */
static int linux_resolve_copied_path(thread_t *t, char output[4096],
                                     int follow_final) {
    char *resolved = kmalloc(4096);
    if (!resolved) return -LINUX_ENOMEM;
    uint64_t flags = linux_vfs_lock_acquire();
    int rc = vfs_resolve_path(output, follow_final, resolved);
    linux_vfs_lock_release(flags);
    if (rc == -2) {
        kfree(resolved);
        return -LINUX_ELOOP;
    }
    if (rc != 0) {
        kfree(resolved);
        return -LINUX_ENAMETOOLONG;
    }
    memcpy(output, resolved, strlen(resolved) + 1);
    kfree(resolved);
    return linux_vfs_path_allowed(t->linux_process, output)
        ? 0 : -LINUX_ERRNO_EACCES;
}

static int linux_copy_path_at_flags(thread_t *t, uint64_t dirfd,
                                    uint64_t path_address, int follow_final,
                                    char output[4096]) {
    char relative[4096];
    if (copy_user_string(t, path_address, relative, sizeof(relative)) != 0)
        return -LINUX_EFAULT;
    if (!relative[0]) return -LINUX_ENOENT;
    if (relative[0] == '/') {
        memcpy(output, relative, strlen(relative) + 1);
        int rc = linux_normalize_path(output);
        if (rc != 0) return rc;
        return linux_resolve_copied_path(t, output, follow_final);
    }

    /* Linux dirfd arguments are 32-bit ints. The x86-64 glibc wrappers for
     * some *at syscalls pass a zero-extended 32-bit value, so comparing the
     * raw 64-bit register with sign-extended AT_FDCWD rejects a valid call as
     * EBADF. Normalize the low 32 bits before the AT_FDCWD/fd checks. */
    int32_t dirfd_value = (int32_t)dirfd;
    if ((int64_t)dirfd_value == (int64_t)LINUX_X86_64_AT_FDCWD) {
        uint64_t flags = linux_vfs_lock_acquire();
        memcpy(output, linux_thread_cwd(t), 4096);
        linux_vfs_lock_release(flags);
    } else {
        if (dirfd_value < 0 || (uint64_t)dirfd_value >= LINUX_FD_LIMIT)
            return -LINUX_EBADF;
        uint64_t flags = spin_lock_irqsave(&t->linux_process->lock);
        int rc = t->linux_process->dir_fds[dirfd_value]
            ? vfs_dir_path(t->linux_process->dir_fds[dirfd_value], output, 4096) : -1;
        spin_unlock_irqrestore(&t->linux_process->lock, flags);
        if (rc != 0) return -LINUX_EBADF;
    }
    int rc = linux_normalize_path(output);
    if (rc != 0) return rc;
    rc = linux_append_relative_path(relative, output);
    if (rc != 0) return rc;
    return linux_resolve_copied_path(t, output, follow_final);
}

/* Default Linux pathname semantics follow the final symlink. Callers that
 * implement lstat/readlink/unlink/mkdir/rename use the _flags variant with
 * follow_final == 0. */
static int linux_copy_path_at(thread_t *t, uint64_t dirfd,
                              uint64_t path_address, char output[4096]) {
    return linux_copy_path_at_flags(t, dirfd, path_address, 1, output);
}

/* linux_vfs_lock must be held by callers. */
static int linux_close_fd_locked(thread_t *t, uint32_t fd) {
    vfs_file_t *file = t->linux_process->fds[fd];
    vfs_dir_t *directory = t->linux_process->dir_fds[fd];
    thread_linux_socket_t *socket = t->linux_process->sockets[fd];
    thread_linux_epoll_t *epoll = t->linux_process->epolls[fd];
    thread_linux_eventfd_t *eventfd = t->linux_process->eventfds[fd];
    int stdio_open = fd < 3 &&
        (t->linux_process->stdio_open_mask & (1U << fd));
    if (!file && !directory && !socket && !epoll && !eventfd && !stdio_open)
        return -1;
    if (file) linux_record_close(t->linux_process, file);
    if (socket)
        linux_epoll_forget_socket_locked(t->linux_process, fd, socket);
    if (eventfd)
        linux_epoll_forget_eventfd_locked(t->linux_process, fd, eventfd);
    t->linux_process->fds[fd] = 0;
    t->linux_process->dir_fds[fd] = 0;
    t->linux_process->sockets[fd] = 0;
    t->linux_process->epolls[fd] = 0;
    t->linux_process->eventfds[fd] = 0;
    t->linux_process->fd_open_flags[fd] = 0;
    t->linux_process->fd_flags[fd] = 0;
    if (fd < 3)
        t->linux_process->stdio_open_mask &= (uint8_t)~(1U << fd);
    if (socket) {
        thread_linux_socket_t *retired = linux_socket_drop_locked(socket);
        if (retired) linux_socket_close_deferred(retired);
        return 0;
    }
    if (epoll) {
        if (linux_epoll_drop(epoll)) kfree(epoll);
        return 0;
    }
    if (eventfd) {
        if (linux_eventfd_drop(eventfd)) kfree(eventfd);
        return 0;
    }
    if (stdio_open && !file && !directory) return 0;
    return file ? vfs_close(file) : vfs_closedir(directory);
}

#define LINUX_EXEC_ARG_COUNT 64U
#define LINUX_EXEC_ARG_BYTES (128U * 1024U)
#define LINUX_EXEC_IMAGE_BYTES (256U * 1024U * 1024U)

static int linux_copy_exec_vector(thread_t *t, uint64_t user_vector,
                                  const char **items, uint64_t *count,
                                  char *arena, uint64_t *arena_used) {
    if (!items || !count || !arena || !arena_used) return -LINUX_EINVAL;
    if (!user_vector) {
        *count = 0;
        return 0;
    }
    for (uint64_t index = 0; index <= LINUX_EXEC_ARG_COUNT; ++index) {
        if (user_vector > UINT64_MAX - index * sizeof(uint64_t))
            return -LINUX_EFAULT;
        uint64_t string_address = 0;
        if (copy_from_user(t, user_vector + index * sizeof(uint64_t),
                           &string_address, sizeof(string_address)) != 0)
            return -LINUX_EFAULT;
        if (!string_address) {
            *count = index;
            return 0;
        }
        if (index == LINUX_EXEC_ARG_COUNT) return -LINUX_E2BIG;
        if (*arena_used >= LINUX_EXEC_ARG_BYTES) return -LINUX_E2BIG;
        uint64_t remaining = LINUX_EXEC_ARG_BYTES - *arena_used;
        char *destination = arena + *arena_used;
        if (copy_user_string(t, string_address, destination, remaining) != 0)
            return -LINUX_EFAULT;
        size_t length = strlen(destination) + 1U;
        if (length > remaining) return -LINUX_E2BIG;
        items[index] = destination;
        *arena_used += length;
    }
    return -LINUX_E2BIG;
}

static uint64_t linux_x86_64_execve(
    thread_t *t, thread_x86_64_syscall_frame_t *saved_regs,
    uint64_t user_path, uint64_t user_argv, uint64_t user_envp) {
    if (!t || !t->linux_process || !saved_regs)
        return (uint64_t)(int64_t)-LINUX_EINVAL;
    /* Preserve the only pending retired-root handle across repeated execve. */
    if (t->linux_exec_reap_process) {
        linux_retry_exec_reap(t);
        if (t->linux_exec_reap_process)
            return (uint64_t)(int64_t)-LINUX_EAGAIN;
    }
    thread_linux_process_t *old_process = t->linux_process;
    if (!(old_process->vfs_rights & THREAD_LINUX_VFS_READ))
        return (uint64_t)(int64_t)-LINUX_EACCES;

    char *path = kmalloc(4096);
    char *argument_arena = kmalloc(LINUX_EXEC_ARG_BYTES);
    const char **argv = kmalloc(LINUX_EXEC_ARG_COUNT * sizeof(*argv));
    const char **envp = kmalloc(LINUX_EXEC_ARG_COUNT * sizeof(*envp));
    if (!path || !argument_arena || !argv || !envp) {
        if (path) kfree(path);
        if (argument_arena) kfree(argument_arena);
        if (argv) kfree((void *)argv);
        if (envp) kfree((void *)envp);
        return (uint64_t)(int64_t)-LINUX_ENOMEM;
    }
    memset(argv, 0, LINUX_EXEC_ARG_COUNT * sizeof(*argv));
    memset(envp, 0, LINUX_EXEC_ARG_COUNT * sizeof(*envp));

    uint64_t result = 0;
    int path_rc = linux_copy_path_at(
        t, (uint64_t)(int64_t)LINUX_X86_64_AT_FDCWD, user_path, path);
    if (path_rc != 0) {
        result = (uint64_t)(int64_t)path_rc;
        goto cleanup_arguments;
    }
    if (!linux_vfs_exec_path_allowed(old_process, path)) {
        result = (uint64_t)(int64_t)-LINUX_EACCES;
        goto cleanup_arguments;
    }
    uint64_t argc = 0, envc = 0, argument_bytes = 0;
    int vector_rc = linux_copy_exec_vector(
        t, user_argv, argv, &argc, argument_arena, &argument_bytes);
    if (vector_rc == 0)
        vector_rc = linux_copy_exec_vector(
            t, user_envp, envp, &envc, argument_arena, &argument_bytes);
    if (vector_rc != 0) {
        result = (uint64_t)(int64_t)vector_rc;
        goto cleanup_arguments;
    }

    void *image = 0;
    uint64_t image_size = 0;
    uint64_t image_pages = 0;
    uint64_t image_phys = 0;
    uint64_t new_pml4 = 0;
    uint64_t entry = 0, stack = 0, brk_base = 0, brk_limit = 0;
    uint64_t vfs_flags = linux_vfs_lock_acquire();
    vfs_file_t *file = 0;
    if (vfs_open(path, VFS_OPEN_READ, &file) != 0) {
        result = (uint64_t)(int64_t)-LINUX_ENOENT;
    } else {
        vfs_node_info_t info;
        if (vfs_fstat(file, &info) != 0) {
            result = (uint64_t)(int64_t)-LINUX_EIO;
        } else if ((info.flags & VFS_NODE_DIRECTORY) ||
                   !(info.mode & 0111U)) {
            result = (uint64_t)(int64_t)-LINUX_EACCES;
        } else if (!info.size || info.size > LINUX_EXEC_IMAGE_BYTES) {
            result = (uint64_t)(int64_t)-LINUX_E2BIG;
        } else {
            image_size = info.size;
            if (image_size > 8U * 1024U * 1024U) {
                image_pages = (image_size + PAGE_SIZE - 1U) / PAGE_SIZE;
                image_phys = pmm_alloc_frames(image_pages);
                if (image_phys) image = (void *)(uintptr_t)pmm_phys_to_virt(
                                                  image_phys);
                if (!image)
                    result = (uint64_t)(int64_t)-LINUX_ENOMEM;
            } else {
                image = kmalloc((size_t)image_size);
            }
            if (!image) {
                result = (uint64_t)(int64_t)-LINUX_ENOMEM;
            } else {
                uint64_t offset = 0;
                while (offset < image_size) {
                    size_t amount = (size_t)(image_size - offset);
                    if (amount > 256U * 1024U) amount = 256U * 1024U;
                    size_t received = 0;
                    if (vfs_read(file, (uint8_t *)image + offset,
                                 amount, &received) != 0 ||
                        received != amount) {
                        result = (uint64_t)(int64_t)-LINUX_EIO;
                        break;
                    }
                    offset += received;
                }
                if (result == 0) {
                    /* PT_INTERP is read through VFS by the ELF loader too;
                     * keep this non-reentrant VFS backend serialized. */
                    uint64_t loaded = load_elf64_user_image_args(
                        image, image_size, path, argv, argc, envp, envc,
                        &entry, &stack, &brk_base, &brk_limit);
                    if (!loaded) {
                        result = (uint64_t)(int64_t)-LINUX_ENOEXEC;
                    } else {
                        new_pml4 = loaded;
                    }
                }
            }
        }
        if (vfs_close(file) != 0 && result == 0)
            result = (uint64_t)(int64_t)-LINUX_EIO;
    }
    linux_vfs_lock_release(vfs_flags);
    if (image) {
        if (image_phys)
            pmm_free_frames(image_phys, image_pages);
        else
            kfree(image);
        image = 0;
    }

    if (result != 0) {
        if (new_pml4) vmm_destroy_addrspace(new_pml4);
        goto cleanup_arguments;
    }

    thread_linux_process_t *new_process = kmalloc(sizeof(*new_process));
    if (!new_process) {
        vmm_destroy_addrspace(new_pml4);
        result = (uint64_t)(int64_t)-LINUX_ENOMEM;
        goto cleanup_arguments;
    }
    memset(new_process, 0, sizeof(*new_process));
    new_process->pml4 = new_pml4;
    new_process->refs = 1;
    new_process->mmap_next_address = 0x0000000100000000ULL;
    new_process->brk_base = brk_base;
    new_process->brk_current = brk_base;
    new_process->brk_limit = brk_limit;
    size_t exec_path_length = strlen(path);
    if (exec_path_length >= sizeof(new_process->exec_path)) {
        vmm_destroy_addrspace(new_pml4);
        kfree(new_process);
        result = (uint64_t)(int64_t)-LINUX_EINVAL;
        goto cleanup_arguments;
    }
    memcpy(new_process->exec_path, path, exec_path_length + 1U);

    /* Execve runs with linux_process->lock held by the x86-64 wrapper. Preserve
     * that caller's IRQ state across the scheduler lock: sched_unlock()
     * intentionally enables interrupts and would otherwise allow a timer to
     * preempt this thread while it still owns the process lock. */
    uint64_t exec_sched_flags = sched_lock_irqsave();
    if (sched_current() != t || t->state == THREAD_DEAD ||
        t->linux_process != old_process || !old_process->refs ||
        t->address_space) {
        sched_unlock_irqrestore(exec_sched_flags);
        vmm_destroy_addrspace(new_pml4);
        kfree(new_process);
        result = (uint64_t)(int64_t)-LINUX_EAGAIN;
        goto cleanup_arguments;
    }
    /* User wait-queue nodes are unlinked by thread exit before the scheduler
     * can reap sibling stacks. */
    (void)sched_kill_user_group_except_locked(
        t->group_id ? t->group_id : t->id, t);
    sched_unlock_irqrestore(exec_sched_flags);

    vfs_flags = linux_vfs_lock_acquire();
    for (uint32_t slot = 0; slot < old_process->mmap_capacity; ++slot) {
        vfs_file_t *backing = old_process->mmaps[slot].backing_file;
        old_process->mmaps[slot].backing_file = NULL;
        if (backing) (void)vfs_close(backing);
    }
    memcpy(new_process->cwd, old_process->cwd, sizeof(new_process->cwd));
    memcpy(new_process->vfs_path_root, old_process->vfs_path_root,
           sizeof(new_process->vfs_path_root));
    memcpy(new_process->vfs_path_data_roots,
           old_process->vfs_path_data_roots,
           sizeof(new_process->vfs_path_data_roots));
    memcpy(new_process->vfs_read_roots, old_process->vfs_read_roots,
           sizeof(new_process->vfs_read_roots));
    memcpy(new_process->vfs_exec_roots, old_process->vfs_exec_roots,
           sizeof(new_process->vfs_exec_roots));
    memcpy(new_process->vfs_write_roots, old_process->vfs_write_roots,
           sizeof(new_process->vfs_write_roots));
    new_process->vfs_read_root_count = old_process->vfs_read_root_count;
    new_process->vfs_exec_root_count = old_process->vfs_exec_root_count;
    new_process->vfs_write_root_count = old_process->vfs_write_root_count;
    new_process->vfs_scoped_roots_enabled =
        old_process->vfs_scoped_roots_enabled;
    new_process->vfs_rights = old_process->vfs_rights;
    new_process->network_rights = old_process->network_rights;
    new_process->stdio_open_mask = old_process->stdio_open_mask;
    new_process->display_allowed = old_process->display_allowed;
    new_process->input_allowed = 0; /* Raw input authority is not exec-inherited. */
    /* The Wayland client-connect right follows a trusted launcher and its
     * fork/exec'd Wine children. Server bind authority is not exec-inherited. */
    new_process->wayland_socket_rights =
        old_process->wayland_socket_rights & THREAD_LINUX_WAYLAND_CONNECT;
    for (uint32_t fd = 0; fd < THREAD_LINUX_FD_LIMIT; ++fd) {
        if (old_process->fd_flags[fd] & LINUX_X86_64_FD_CLOEXEC) {
            if (old_process->fds[fd] || old_process->dir_fds[fd] ||
                old_process->sockets[fd] || old_process->epolls[fd] ||
                old_process->eventfds[fd])
                (void)linux_close_fd_locked(t, fd);
            if (fd < 3) {
                old_process->stdio_open_mask &= (uint8_t)~(1U << fd);
                new_process->stdio_open_mask &= (uint8_t)~(1U << fd);
            }
            continue;
        }
        new_process->fds[fd] = old_process->fds[fd];
        new_process->dir_fds[fd] = old_process->dir_fds[fd];
        new_process->sockets[fd] = old_process->sockets[fd];
        new_process->epolls[fd] = old_process->epolls[fd];
        new_process->eventfds[fd] = old_process->eventfds[fd];
        new_process->fd_open_flags[fd] = old_process->fd_open_flags[fd];
        new_process->fd_flags[fd] = old_process->fd_flags[fd];
        old_process->fds[fd] = 0;
        old_process->dir_fds[fd] = 0;
        old_process->sockets[fd] = 0;
        old_process->epolls[fd] = 0;
        old_process->eventfds[fd] = 0;
        old_process->fd_open_flags[fd] = 0;
        old_process->fd_flags[fd] = 0;
    }
    linux_record_exec(old_process, new_process);
    linux_vfs_lock_release(vfs_flags);

    exec_sched_flags = sched_lock_irqsave();
    if (sched_current() != t || t->linux_process != old_process ||
        !old_process->refs)
        kpanic("Linux exec process changed during image replacement");
    memobj_release_thread_mappings(t);
    old_process->refs--;
    t->linux_process = new_process;
    t->pml4 = new_pml4;
    t->user_rip = entry;
    t->user_rsp = stack;
    t->user_rflags = 0x202U;
    t->syscall_rsp = stack;
    t->fs_base = 0;
    /* The new image must not inherit a set_thread_area FS selector/base. */
    t->x86_fs_selector = 0;
    uint16_t fs_null = 0;
    __asm__ volatile("movw %0, %%fs" : : "r"(fs_null) : "memory");
#if defined(__x86_64__)
    /* The new image starts without an LDT; do not leave this CPU's LDTR
     * pointing at the retired address space's table. */
    x86_ldt_activate_process(0);
#endif
    t->linux_clear_tid_address = 0;
    t->linux_robust_list_head = 0;
    t->linux_robust_list_length = 0;
    t->linux_clone_resume = 0;
    t->lwip_errno = 0;
#if defined(__x86_64__)
    /* execve resets every caught signal to SIG_DFL (the new process object is
     * zeroed) and disables the alternate signal stack. */
    t->linux_altstack_sp = 0;
    t->linux_altstack_size = 0;
    t->linux_altstack_flags = LINUX_X86_64_SS_DISABLE;
    t->linux_altstack_on = 0;
#endif
    t->fp_state[0] = 0x7F;
    t->fp_state[1] = 0x03;
    t->fp_state[24] = 0x80;
    t->fp_state[25] = 0x1F;
    wrmsr(LINUX_IA32_FS_BASE, 0);
    arch_set_address_space(new_pml4);

    if (old_process->refs == 0) {
        t->linux_exec_reap_process = old_process;
        t->linux_exec_reap_pml4 = old_process->pml4;
    }
    memset(saved_regs, 0, sizeof(*saved_regs));
    saved_regs->rcx = entry;
    saved_regs->r11 = 0x202U;
    sched_unlock_irqrestore(exec_sched_flags);
    result = 0;
    linux_child_mark_vfork_done(t->group_id ? t->group_id : t->id);

cleanup_arguments:
    kfree(path);
    kfree(argument_arena);
    kfree((void *)argv);
    kfree((void *)envp);
    return result;
}

static int linux_duplicate_fd(thread_t *thread, uint32_t source,
                                      uint32_t target, int exact,
                                      int close_on_exec) {
    if (!thread || !thread->linux_process ||
        source >= THREAD_LINUX_FD_LIMIT) return -9;
    thread_linux_process_t *process = thread->linux_process;
    uint64_t flags = spin_lock_irqsave(&process->lock);
    if (!linux_fd_in_use(process, source)) {
        spin_unlock_irqrestore(&process->lock, flags);
        return -9;
    }
    if (exact) {
        if (target >= THREAD_LINUX_FD_LIMIT) {
            spin_unlock_irqrestore(&process->lock, flags);
            return -9;
        }
        if (target == source) {
            spin_unlock_irqrestore(&process->lock, flags);
            return (int)target;
        }
    } else {
        if (target < 3) target = 3;
        while (target < THREAD_LINUX_FD_LIMIT &&
               linux_fd_in_use(process, target)) ++target;
        if (target == THREAD_LINUX_FD_LIMIT) {
            spin_unlock_irqrestore(&process->lock, flags);
            return -24;
        }
    }

    int retain_rc = 0;
    if (process->fds[source] || process->dir_fds[source]) {
        if (process->fds[source])
            retain_rc = vfs_file_retain(process->fds[source]);
        else
            retain_rc = vfs_dir_retain(process->dir_fds[source]);
    } else if (process->sockets[source]) {
        retain_rc = linux_socket_reference_add(process->sockets[source]);
    } else if (process->eventfds[source]) {
        retain_rc = linux_eventfd_retain(process->eventfds[source]);
    } else {
        retain_rc = linux_epoll_retain(process->epolls[source]);
    }
    if (retain_rc != 0) {
        spin_unlock_irqrestore(&process->lock, flags);
        return -5;
    }

    vfs_file_t *old_file = NULL;
    vfs_dir_t *old_dir = NULL;
    thread_linux_socket_t *old_socket = NULL;
    thread_linux_epoll_t *old_epoll = NULL;
    thread_linux_eventfd_t *old_eventfd = NULL;
    int close_old_socket = 0;
    int free_old_epoll = 0;
    int free_old_eventfd = 0;
    if (exact) {
        old_file = process->fds[target];
        old_dir = process->dir_fds[target];
        old_socket = process->sockets[target];
        old_epoll = process->epolls[target];
        old_eventfd = process->eventfds[target];
        if (old_socket) {
            linux_epoll_forget_socket_locked(process, target, old_socket);
            close_old_socket = linux_socket_reference_drop(old_socket);
        }
        if (old_epoll) free_old_epoll = linux_epoll_drop(old_epoll);
        if (old_eventfd) {
            linux_epoll_forget_eventfd_locked(process, target, old_eventfd);
            free_old_eventfd = linux_eventfd_drop(old_eventfd);
        }
    }
    if (old_file) linux_record_close(process, old_file);
    process->fds[target] = process->fds[source];
    process->dir_fds[target] = process->dir_fds[source];
    process->sockets[target] = process->sockets[source];
    process->epolls[target] = process->epolls[source];
    process->eventfds[target] = process->eventfds[source];
    process->fd_open_flags[target] = process->fd_open_flags[source];
    process->fd_flags[target] = close_on_exec
        ? LINUX_X86_64_FD_CLOEXEC : 0;
    if (target < 3)
        process->stdio_open_mask |= (uint8_t)(1U << target);
    spin_unlock_irqrestore(&process->lock, flags);

    if (old_file || old_dir) {
        uint64_t vfs_flags = linux_vfs_lock_acquire();
        if (old_file) (void)vfs_close(old_file);
        else (void)vfs_closedir(old_dir);
        linux_vfs_lock_release(vfs_flags);
    }
    if (old_socket && close_old_socket) {
        if (old_socket->backend == LINUX_LOCAL_SOCKET_BACKEND)
            linux_local_socket_close(old_socket);
        else {
            (void)lwip_close(old_socket->lwip_fd);
            kfree(old_socket);
        }
    }
    if (old_epoll && free_old_epoll) kfree(old_epoll);
    if (old_eventfd && free_old_eventfd) kfree(old_eventfd);
    return (int)target;
}

typedef struct {
    thread_t *thread;
    vfs_file_t *file;
    uint64_t base_offset;
    int use_base_offset;
} linux_x86_file_read_context_t;

static int linux_x86_file_read_stage(void *opaque, uint64_t consumed,
                                     void *staging, size_t length,
                                     size_t *received) {
    linux_x86_file_read_context_t *context = opaque;
    if (!context || !context->file || !staging || !received || !length) {
        if (received) *received = 0;
        return LINUX_FILE_READ_EIO;
    }
    *received = 0;
    uint64_t lock_flags = linux_vfs_lock_acquire();
    int rc;
    if (context->use_base_offset) {
        if (context->base_offset > UINT64_MAX - consumed) {
            rc = -1;
        } else {
            uint64_t saved_position = vfs_tell(context->file);
            rc = saved_position == UINT64_MAX ? -1
                : vfs_seek(context->file, context->base_offset + consumed);
            if (rc == 0)
                rc = vfs_read(context->file, staging, length, received);
            if (saved_position != UINT64_MAX &&
                vfs_seek(context->file, saved_position) != 0)
                rc = -1;
        }
    } else {
        rc = vfs_read(context->file, staging, length, received);
    }
    linux_vfs_lock_release(lock_flags);
    if (rc != 0) return LINUX_FILE_READ_EIO;
    if (*received > length) {
        *received = 0;
        return LINUX_FILE_READ_EIO;
    }
    return 0;
}

static int linux_x86_file_read_copy(void *opaque, uint64_t destination,
                                    const void *staging, size_t length) {
    linux_x86_file_read_context_t *context = opaque;
    if (!context || !context->thread) return LINUX_FILE_READ_EFAULT;
    return copy_to_user(context->thread, destination, staging, length) != 0
        ? LINUX_FILE_READ_EFAULT : 0;
}

static const linux_file_read_ops_t linux_x86_file_read_ops = {
    .read = linux_x86_file_read_stage,
    .copy = linux_x86_file_read_copy,
};

/* Choose the bounded staging buffer without making the kernel stack large.
 * Requests up to 4 KiB use the caller's stack buffer. Larger requests use a
 * page-rounded heap buffer capped at 64 KiB; if the allocation fails the
 * caller falls back to the 4 KiB stack buffer and remains correct. */
static uint8_t *linux_x86_file_read_staging(uint64_t length,
                                            uint8_t *stack_buffer,
                                            size_t stack_size,
                                            size_t *chunk_size) {
    *chunk_size = stack_size;
    if (length > stack_size) {
        uint64_t rounded = (length + (LINUX_FILE_READ_STACK_CHUNK - 1U)) &
                           ~(uint64_t)(LINUX_FILE_READ_STACK_CHUNK - 1U);
        size_t wanted = rounded > LINUX_FILE_READ_LARGE_CHUNK
            ? LINUX_FILE_READ_LARGE_CHUNK : (size_t)rounded;
        uint8_t *buffer = kmalloc(wanted);
        if (buffer) {
            *chunk_size = wanted;
            return buffer;
        }
    }
    return stack_buffer;
}

typedef struct {
    thread_t *thread;
    vfs_file_t *file;
    uint64_t base_offset;
    int use_base_offset;
    int console;
} linux_x86_file_write_context_t;

static int linux_x86_file_write_copy(void *opaque, uint64_t source,
                                     void *staging, size_t length) {
    linux_x86_file_write_context_t *context = opaque;
    if (!context || !context->thread || !staging || !length)
        return LINUX_FILE_WRITE_EFAULT;
    return copy_from_user(context->thread, source, staging, length) != 0
        ? LINUX_FILE_WRITE_EFAULT : 0;
}

static int linux_x86_file_write_stage(void *opaque, uint64_t consumed,
                                      const void *staging, size_t length,
                                      size_t *written) {
    linux_x86_file_write_context_t *context = opaque;
    if (written) *written = 0;
    if (!context || !staging || !written || !length)
        return LINUX_FILE_WRITE_EIO;
    if (context->console) {
        *written = kconsole_try_write(staging, length);
        if (*written > length) {
            *written = 0;
            return LINUX_FILE_WRITE_EIO;
        }
        return 0;
    }
    if (!context->file) return LINUX_FILE_WRITE_EIO;
    uint64_t lock_flags = linux_vfs_lock_acquire();
    int rc;
    if (context->use_base_offset) {
        uint64_t saved_position = vfs_tell(context->file);
        int saved_append = vfs_file_get_append(context->file);
        rc = context->base_offset > UINT64_MAX - consumed ||
             saved_position == UINT64_MAX || saved_append < 0
            ? -1 : vfs_seek(context->file, context->base_offset + consumed);
        if (rc == 0) rc = vfs_file_set_append(context->file, 0);
        if (rc == 0)
            rc = vfs_write(context->file, staging, length, written);
        if (saved_append >= 0 &&
            vfs_file_set_append(context->file, saved_append) != 0) rc = -1;
        if (saved_position != UINT64_MAX &&
            vfs_seek(context->file, saved_position) != 0) rc = -1;
    } else {
        rc = vfs_write(context->file, staging, length, written);
    }
    linux_vfs_lock_release(lock_flags);
    if (rc != 0 || *written > length) {
        *written = 0;
        return LINUX_FILE_WRITE_EIO;
    }
    return 0;
}

static const linux_file_write_ops_t linux_x86_file_write_ops = {
    .copy = linux_x86_file_write_copy,
    .write = linux_x86_file_write_stage,
};

/* The write side uses the same bounded staging policy as reads: a 4 KiB stack
 * buffer for small requests and a page-rounded heap buffer capped at 64 KiB
 * for larger requests, with the stack buffer as the allocation-failure
 * fallback. */
static uint8_t *linux_x86_file_write_staging(uint64_t length,
                                             uint8_t *stack_buffer,
                                             size_t stack_size,
                                             size_t *chunk_size) {
    *chunk_size = stack_size;
    if (length > stack_size) {
        uint64_t rounded = (length + (LINUX_FILE_WRITE_STACK_CHUNK - 1U)) &
                           ~(uint64_t)(LINUX_FILE_WRITE_STACK_CHUNK - 1U);
        size_t wanted = rounded > LINUX_FILE_WRITE_LARGE_CHUNK
            ? LINUX_FILE_WRITE_LARGE_CHUNK : (size_t)rounded;
        uint8_t *buffer = kmalloc(wanted);
        if (buffer) {
            *chunk_size = wanted;
            return buffer;
        }
    }
    return stack_buffer;
}

static uint64_t linux_x86_64_pread_write(thread_t *t, uint64_t fd,
                                           uint64_t user_buffer,
                                           uint64_t length, uint64_t offset,
                                           int is_write) {
    enum { IO_MAX = 64 * 1024, ERR_EBADF = 9,
           ERR_EFAULT = 14, ERR_EACCES = 13, ERR_EIO = 5,
           ERR_EISDIR = 21, ERR_EINVAL = 22, ERR_ESPIPE = 29 };
    if (!t || !t->linux_process)
        return (uint64_t)(int64_t)-ERR_EBADF;
    uint64_t max_length = is_write ? LINUX_FILE_WRITE_MAX : LINUX_FILE_READ_MAX;
    if (length > max_length || user_buffer > UINT64_MAX - length ||
        offset > (uint64_t)INT64_MAX - length)
        return (uint64_t)(int64_t)-ERR_EINVAL;
    /* Reads are validated by copy_to_user for the bytes actually received, so
     * an EOF short read only needs as much of the guest buffer as it returns.
     * Pwrite keeps its existing whole-buffer validation; both directions use
     * the bounded staging loops below with the MAX_RW_COUNT request cap. */
    if (is_write && length && !user_range(t, user_buffer, length, 0))
        return (uint64_t)(int64_t)-ERR_EFAULT;
    if (!(t->linux_process->vfs_rights &
          (is_write ? THREAD_LINUX_VFS_WRITE : THREAD_LINUX_VFS_READ)))
        return (uint64_t)(int64_t)-ERR_EACCES;

    thread_linux_process_t *process = t->linux_process;
    uint64_t process_flags = spin_lock_irqsave(&process->lock);
    int is_directory = fd < THREAD_LINUX_FD_LIMIT &&
                       process->dir_fds[fd] != NULL;
    spin_unlock_irqrestore(&process->lock, process_flags);
    if (is_directory) {
        if (is_write && length > IO_MAX)
            return (uint64_t)(int64_t)-ERR_EINVAL;
        return (uint64_t)(int64_t)-ERR_EISDIR;
    }
    thread_linux_socket_t *socket = linux_socket_acquire(t, fd);
    if (socket) {
        linux_socket_release(socket, 1);
        if (is_write && length > IO_MAX)
            return (uint64_t)(int64_t)-ERR_EINVAL;
        return (uint64_t)(int64_t)-ERR_ESPIPE;
    }

    vfs_file_t *file = NULL;
    uint32_t open_flags = 0;
    int acquire_rc = linux_file_acquire(t, fd, &file, &open_flags);
    if (acquire_rc) return (uint64_t)(int64_t)acquire_rc;
    if ((is_write && !(open_flags & 3U)) ||
        (!is_write && (open_flags & 3U) == LINUX_X86_64_O_WRONLY)) {
        linux_file_release(file);
        return (uint64_t)(int64_t)-ERR_EBADF;
    }

    if (!is_write) {
        uint8_t stack_buffer[LINUX_FILE_READ_STACK_CHUNK];
        size_t chunk_size = 0;
        uint8_t *read_buffer = linux_x86_file_read_staging(
            length, stack_buffer, sizeof(stack_buffer), &chunk_size);
        linux_x86_file_read_context_t read_context = {
            .thread = t,
            .file = file,
            .base_offset = offset,
            .use_base_offset = 1,
        };
        int read_error = 0;
        uint64_t total = linux_file_read_chunks(
            &linux_x86_file_read_ops, &read_context, user_buffer, length,
            read_buffer, chunk_size, &read_error);
        if (read_buffer != stack_buffer) kfree(read_buffer);
        linux_file_release(file);
        if (read_error && !total)
            return (uint64_t)(int64_t)-read_error;
        return total;
    }
    uint8_t stack_buffer[LINUX_FILE_WRITE_STACK_CHUNK];
    size_t chunk_size = 0;
    uint8_t *write_buffer = linux_x86_file_write_staging(
        length, stack_buffer, sizeof(stack_buffer), &chunk_size);
    linux_x86_file_write_context_t write_context = {
        .thread = t,
        .file = file,
        .base_offset = offset,
        .use_base_offset = 1,
    };
    int write_error = 0;
    uint64_t total = linux_file_write_chunks(
        &linux_x86_file_write_ops, &write_context, user_buffer, length,
        write_buffer, chunk_size, &write_error);
    if (write_buffer != stack_buffer) kfree(write_buffer);
    linux_file_release(file);
    if (write_error && !total)
        return (uint64_t)(int64_t)-write_error;
    return total;
}

/* Retain the directory before dropping the descriptor-table lock. Directory
 * cursors and pending entries are serialized by the blocking VFS lock. */
static uint64_t linux_x86_64_getdents(thread_t *t, uint64_t fd,
                                      uint64_t destination, uint64_t size) {
    thread_linux_process_t *process = t->linux_process;
    if (!(process->vfs_rights & THREAD_LINUX_VFS_READ))
        return (uint64_t)(int64_t)-LINUX_EACCES;
    if (fd >= LINUX_FD_LIMIT) return (uint64_t)(int64_t)-LINUX_EBADF;
    uint64_t flags = spin_lock_irqsave(&process->lock);
    vfs_dir_t *directory = process->dir_fds[fd];
    int is_file = process->fds[fd] != NULL;
    if (directory && vfs_dir_retain(directory) != 0) directory = NULL;
    spin_unlock_irqrestore(&process->lock, flags);
    if (!directory) return (uint64_t)(int64_t)-(is_file ? LINUX_ENOTDIR : LINUX_EBADF);
    if (size > LINUX_FILE_IO_MAX || destination > UINT64_MAX - size) {
        flags = linux_vfs_lock_acquire();
        (void)vfs_closedir(directory);
        linux_vfs_lock_release(flags);
        return (uint64_t)(int64_t)-(size > LINUX_FILE_IO_MAX ? LINUX_EINVAL : LINUX_EFAULT);
    }

    const size_t name_offset = offsetof(linux_x86_64_dirent64_t, d_name);
    uint8_t record[offsetof(linux_x86_64_dirent64_t, d_name) + VFS_NAME_MAX + 8];
    uint64_t total = 0;
    int error = 0;
    flags = linux_vfs_lock_acquire();
    while (total < size) {
        vfs_dirent_t entry;
        int rc = vfs_readdir(directory, &entry);
        if (rc < 0) { error = -LINUX_EIO; break; }
        if (!rc) break;
        uint64_t position = vfs_dir_position(directory);
        size_t length = 0;
        while (length <= VFS_NAME_MAX && entry.name[length]) ++length;
        if (length > VFS_NAME_MAX) { error = -LINUX_EIO; break; }
        size_t record_length = (name_offset + length + 1 + 7) & ~(size_t)7;
        if (record_length > size - total) {
            (void)vfs_unread_dirent(directory, &entry);
            error = -LINUX_EINVAL;
            break;
        }
        memset(record, 0, record_length);
        linux_x86_64_dirent64_t *out = (void *)record;
        out->d_ino = entry.node.inode ? entry.node.inode : position + 1;
        out->d_off = (int64_t)(position + 1);
        out->d_reclen = (uint16_t)record_length;
        uint32_t type = entry.node.mode & 0170000U;
        out->d_type = type == LINUX_S_IFDIR ? LINUX_DT_DIR :
                      type == LINUX_S_IFREG ? LINUX_DT_REG :
                      type == LINUX_S_IFLNK ? LINUX_DT_LNK : LINUX_DT_UNKNOWN;
        memcpy(out->d_name, entry.name, length + 1);
        if (copy_to_user(t, destination + total, record, record_length) != 0) {
            (void)vfs_unread_dirent(directory, &entry);
            error = -LINUX_EFAULT;
            break;
        }
        if (vfs_dir_advance(directory) != 0) { error = -LINUX_EOVERFLOW; break; }
        total += record_length;
    }
    (void)vfs_closedir(directory);
    linux_vfs_lock_release(flags);
    return total ? total : (uint64_t)(int64_t)error;
}

static uint64_t linux_x86_64_syscall_dispatch(thread_t *t, uint64_t number,
                                              uint64_t a1, uint64_t a2,
                                              uint64_t a3, uint64_t a4,
                                              uint64_t a5, uint64_t a6,
                                              thread_x86_64_syscall_frame_t *saved_regs);

/* Minimal Linux fork/wait bookkeeping. Records live forked children from fork
 * until their parent reaps them. The scheduler remains the authority for
 * thread liveness; this table only remembers parentage and exit status. */
#define LINUX_CHILD_TRACK_LIMIT 128U
#define LINUX_WAIT_RUSAGE_BYTES 144U
#define LINUX_WAIT_WNOHANG 0x00000001U

typedef struct {
    uint64_t pid;
    uint64_t ppid;
    uint32_t wait_status;
    uint8_t used;
    uint8_t exited;
    uint8_t vfork_done;
} linux_child_record_t;

static linux_child_record_t linux_child_records[LINUX_CHILD_TRACK_LIMIT];
static spinlock_t linux_child_lock = SPINLOCK_INIT;

static uint64_t linux_x86_64_tgid(const thread_t *thread) {
    return thread && thread->group_id ? thread->group_id : (thread ? thread->id : 0);
}

static int linux_wait_exit_status(uint64_t code) {
    return (int)((code & 0xffULL) << 8);
}

static int linux_wait_signal_status(uint64_t signal_number) {
    return (int)(signal_number & 0x7fULL);
}

static int linux_child_has_free_slot(void) {
    uint64_t flags = spin_lock_irqsave(&linux_child_lock);
    int found = 0;
    for (uint32_t i = 0; i < LINUX_CHILD_TRACK_LIMIT; ++i) {
        if (!linux_child_records[i].used) {
            found = 1;
            break;
        }
    }
    spin_unlock_irqrestore(&linux_child_lock, flags);
    return found;
}

static int linux_child_register(uint64_t pid, uint64_t ppid) {
    uint64_t flags = spin_lock_irqsave(&linux_child_lock);
    for (uint32_t i = 0; i < LINUX_CHILD_TRACK_LIMIT; ++i) {
        if (linux_child_records[i].used) continue;
        linux_child_records[i].pid = pid;
        linux_child_records[i].ppid = ppid;
        linux_child_records[i].wait_status = 0;
        linux_child_records[i].used = 1;
        linux_child_records[i].exited = 0;
        linux_child_records[i].vfork_done = 0;
        spin_unlock_irqrestore(&linux_child_lock, flags);
        return 0;
    }
    spin_unlock_irqrestore(&linux_child_lock, flags);
    return -1;
}

static void linux_child_remove(uint64_t pid) {
    uint64_t flags = spin_lock_irqsave(&linux_child_lock);
    for (uint32_t i = 0; i < LINUX_CHILD_TRACK_LIMIT; ++i) {
        if (linux_child_records[i].used &&
            linux_child_records[i].pid == pid)
            linux_child_records[i].used = 0;
    }
    spin_unlock_irqrestore(&linux_child_lock, flags);
}

static int linux_group_alive(uint64_t group_id) {
    if (!group_id) return 0;
    sched_lock();
    int quiesced = sched_user_thread_quiesced_locked(group_id);
    sched_unlock();
    return !quiesced;
}

/* Orphaned children have no waitable parent in this OS (there is no pid 1).
 * Their zombies are reaped lazily here; live orphans simply lose their ppid. */
static void linux_child_orphan_dead_parents(void) {
    for (uint32_t i = 0; i < LINUX_CHILD_TRACK_LIMIT; ++i) {
        uint64_t pid = 0, ppid = 0;
        int used = 0;
        uint64_t flags = spin_lock_irqsave(&linux_child_lock);
        if (linux_child_records[i].used) {
            pid = linux_child_records[i].pid;
            ppid = linux_child_records[i].ppid;
            used = 1;
        }
        spin_unlock_irqrestore(&linux_child_lock, flags);
        if (!used || !ppid || linux_group_alive(ppid)) continue;
        flags = spin_lock_irqsave(&linux_child_lock);
        linux_child_record_t *record = &linux_child_records[i];
        if (record->used && record->pid == pid && record->ppid == ppid) {
            if (record->exited) record->used = 0;
            else record->ppid = 0;
        }
        spin_unlock_irqrestore(&linux_child_lock, flags);
    }
}

static void linux_child_detach_children(uint64_t ppid) {
    if (!ppid) return;
    uint64_t flags = spin_lock_irqsave(&linux_child_lock);
    for (uint32_t i = 0; i < LINUX_CHILD_TRACK_LIMIT; ++i) {
        linux_child_record_t *record = &linux_child_records[i];
        if (!record->used || record->ppid != ppid) continue;
        if (record->exited) record->used = 0;
        else record->ppid = 0;
    }
    spin_unlock_irqrestore(&linux_child_lock, flags);
}

/* Mark a whole process as exited. Callers are exit_group(), fatal-signal
 * exits, and the wait4 fallback for groups that died without recording an
 * exit. A plain SYS_exit must not call this: it ends only the calling thread.
 * The last-thread path below records the process exit atomically with the
 * final thread's death instead. */
static void linux_child_mark_exited(uint64_t pid, int wait_status) {
    uint64_t parent = 0;
    int first_exit = 0;
    uint64_t flags = spin_lock_irqsave(&linux_child_lock);
    for (uint32_t i = 0; i < LINUX_CHILD_TRACK_LIMIT; ++i) {
        linux_child_record_t *record = &linux_child_records[i];
        if (!record->used || record->pid != pid) continue;
        first_exit = !record->exited;
        parent = record->ppid;
        record->wait_status = (uint32_t)wait_status;
        record->exited = 1;
        record->vfork_done = 1;
        break;
    }
    spin_unlock_irqrestore(&linux_child_lock, flags);
    linux_child_orphan_dead_parents();
#if defined(__x86_64__)
    if (first_exit && parent)
        linux_x86_64_signal_notify_sigchld(parent, pid, wait_status);
#endif
}

#if defined(__x86_64__)
/* SYS_exit ends only the calling thread, but the process becomes a zombie
 * (with a wait status and one SIGCHLD) only when the last live member of the
 * thread group exits. The status is transported from the syscall into
 * syscall_thread_exit_locked(), which the scheduler calls under sched_lock()
 * with the dying thread still counted live. Everything that decides "last
 * thread" and records the exit therefore runs in that same scheduler critical
 * section: concurrent exits are serialized by the scheduler lock, so two
 * threads cannot both observe a count > 1 and both skip the notification.
 *
 * The pending table is needed because exit_group() and fatal-signal exits do
 * not pass a normal-exit status here; only SYS_exit records one. Capacity is
 * the thread-table limit: an entry belongs to a thread that has called
 * SYS_exit but has not yet reached syscall_thread_exit_locked(), so at most
 * one entry per live thread exists, and the exit hook removes every entry when
 * that thread dies. */
typedef struct {
    uint64_t tid;
    int32_t wait_status;
    uint8_t valid;
} linux_thread_exit_pending_t;

static linux_thread_exit_pending_t
    linux_thread_exit_pending[THREAD_TABLE_LIMIT];
static uint32_t linux_thread_exit_pending_count;
static spinlock_t linux_thread_exit_pending_lock = SPINLOCK_INIT;

static int linux_thread_exit_pending_set(uint64_t tid, int wait_status) {
    if (!tid) return -1;
    uint64_t flags = spin_lock_irqsave(&linux_thread_exit_pending_lock);
    uint32_t free_slot = THREAD_TABLE_LIMIT;
    for (uint32_t i = 0; i < THREAD_TABLE_LIMIT; ++i) {
        linux_thread_exit_pending_t *entry = &linux_thread_exit_pending[i];
        if (entry->valid) {
            if (entry->tid == tid) {
                entry->wait_status = wait_status;
                spin_unlock_irqrestore(&linux_thread_exit_pending_lock, flags);
                return 0;
            }
            continue;
        }
        if (free_slot == THREAD_TABLE_LIMIT) free_slot = i;
    }
    if (free_slot == THREAD_TABLE_LIMIT) {
        spin_unlock_irqrestore(&linux_thread_exit_pending_lock, flags);
        return -1;
    }
    linux_thread_exit_pending[free_slot].tid = tid;
    linux_thread_exit_pending[free_slot].wait_status = wait_status;
    linux_thread_exit_pending[free_slot].valid = 1;
    ++linux_thread_exit_pending_count;
    spin_unlock_irqrestore(&linux_thread_exit_pending_lock, flags);
    return 0;
}

static int linux_thread_exit_pending_take(uint64_t tid, int *wait_status) {
    if (!tid || !wait_status) return 0;
    uint64_t flags = spin_lock_irqsave(&linux_thread_exit_pending_lock);
    if (!linux_thread_exit_pending_count) {
        spin_unlock_irqrestore(&linux_thread_exit_pending_lock, flags);
        return 0;
    }
    for (uint32_t i = 0; i < THREAD_TABLE_LIMIT; ++i) {
        linux_thread_exit_pending_t *entry = &linux_thread_exit_pending[i];
        if (!entry->valid || entry->tid != tid) continue;
        *wait_status = entry->wait_status;
        entry->valid = 0;
        entry->tid = 0;
        --linux_thread_exit_pending_count;
        spin_unlock_irqrestore(&linux_thread_exit_pending_lock, flags);
        return 1;
    }
    spin_unlock_irqrestore(&linux_thread_exit_pending_lock, flags);
    return 0;
}

/* Scheduler-lock-held counterpart of linux_child_orphan_dead_parents(). The
 * unsuffixed version calls linux_group_alive(), which re-acquires sched_lock;
 * that would deadlock here because this hook already holds it. */
static void linux_child_orphan_dead_parents_locked(void) {
    for (uint32_t i = 0; i < LINUX_CHILD_TRACK_LIMIT; ++i) {
        uint64_t pid = 0, ppid = 0;
        int used = 0;
        uint64_t flags = spin_lock_irqsave(&linux_child_lock);
        if (linux_child_records[i].used) {
            pid = linux_child_records[i].pid;
            ppid = linux_child_records[i].ppid;
            used = 1;
        }
        spin_unlock_irqrestore(&linux_child_lock, flags);
        if (!used || !ppid || !sched_user_thread_quiesced_locked(ppid))
            continue;
        flags = spin_lock_irqsave(&linux_child_lock);
        linux_child_record_t *record = &linux_child_records[i];
        if (record->used && record->pid == pid && record->ppid == ppid) {
            if (record->exited) record->used = 0;
            else record->ppid = 0;
        }
        spin_unlock_irqrestore(&linux_child_lock, flags);
    }
}

/* Record the process exit for the last live thread of tgid. Caller holds
 * sched_lock. An exit already recorded by exit_group() or a fatal signal wins:
 * this function never overwrites its wait status nor sends a second SIGCHLD.
 * Mirroring the exit_group path, children of the exiting process are detached
 * (there is no pid 1 in this OS). */
static void linux_x86_64_process_exit_record_locked(uint64_t tgid,
                                                    int wait_status) {
    uint64_t parent = 0;
    int first_exit = 0;
    uint64_t flags = spin_lock_irqsave(&linux_child_lock);
    for (uint32_t i = 0; i < LINUX_CHILD_TRACK_LIMIT; ++i) {
        linux_child_record_t *record = &linux_child_records[i];
        if (!record->used || record->pid != tgid) continue;
        parent = record->ppid;
        if (!record->exited) {
            record->wait_status = (uint32_t)wait_status;
            record->exited = 1;
            record->vfork_done = 1;
            first_exit = 1;
        }
        break;
    }
    spin_unlock_irqrestore(&linux_child_lock, flags);
    linux_child_orphan_dead_parents_locked();
    if (first_exit && parent)
        linux_x86_64_signal_notify_sigchld_locked(parent, tgid, wait_status);
    linux_child_detach_children(tgid);
}

/* Called from syscall_thread_exit_locked() with the scheduler lock held for
 * every Linux x86-64 thread death. The dying thread is still counted live
 * here, so count == 1 is exactly "this is the last live member". */
static void linux_x86_64_thread_exit_complete_locked(thread_t *thread) {
    int wait_status = 0;
    if (!thread || !thread->linux_process) return;
    if (!linux_thread_exit_pending_take(thread->id, &wait_status)) return;
    uint64_t tgid = linux_x86_64_tgid(thread);
    if (sched_linux_group_thread_count_locked(tgid) != 1) return;
    linux_x86_64_process_exit_record_locked(tgid, wait_status);
}
#endif /* __x86_64__ */

static void linux_child_mark_vfork_done(uint64_t pid) {
    uint64_t flags = spin_lock_irqsave(&linux_child_lock);
    for (uint32_t i = 0; i < LINUX_CHILD_TRACK_LIMIT; ++i) {
        linux_child_record_t *record = &linux_child_records[i];
        if (!record->used || record->pid != pid) continue;
        record->vfork_done = 1;
        break;
    }
    spin_unlock_irqrestore(&linux_child_lock, flags);
}

static int linux_child_vfork_complete(uint64_t pid) {
    uint64_t flags = spin_lock_irqsave(&linux_child_lock);
    int done = 1;
    for (uint32_t i = 0; i < LINUX_CHILD_TRACK_LIMIT; ++i) {
        linux_child_record_t *record = &linux_child_records[i];
        if (!record->used || record->pid != pid) continue;
        done = record->vfork_done || record->exited;
        break;
    }
    spin_unlock_irqrestore(&linux_child_lock, flags);
    return done;
}

static void linux_x86_64_mark_signal_exit(thread_t *thread,
                                          uint32_t signal_number) {
    if (!thread) return;
    uint64_t tgid = linux_x86_64_tgid(thread);
    linux_child_mark_exited(tgid, linux_wait_signal_status(signal_number));
    linux_child_detach_children(tgid);
}

#if defined(__x86_64__)
#define LINUX_X86_64_SIG_BIT(sig) (1ULL << ((sig) - 1U))
#define LINUX_X86_64_SIG_UNBLOCKABLE \
    (LINUX_X86_64_SIG_BIT(LINUX_SIGKILL) | LINUX_X86_64_SIG_BIT(LINUX_SIGSTOP))

static int linux_x86_64_signal_supported(uint32_t signal_number) {
    if (signal_number > LINUX_SIGNAL_MAX) return 0;
    if (signal_number == LINUX_SIGSTOP || signal_number == 20U ||
        signal_number == 21U || signal_number == 22U)
        return 0;
    return 1;
}

static int linux_x86_64_signal_default_ignored(uint32_t signal_number) {
    return signal_number == LINUX_SIGCHLD || signal_number == LINUX_SIGCONT ||
           signal_number == LINUX_SIGURG || signal_number == LINUX_SIGWINCH;
}

static _Noreturn void linux_x86_64_signal_exit(thread_t *thread,
                                               uint32_t signal_number) {
    linux_x86_64_mark_signal_exit(thread, signal_number);
    thread_exit_group_with_status((int32_t)(128U + signal_number));
}

static int linux_x86_64_signal_queue_local(thread_t *thread,
                                           uint32_t signal_number,
                                           int thread_directed,
                                           uint32_t sender, int32_t code,
                                           int32_t status) {
    if (!thread || !thread->linux_process) return -LINUX_ESRCH;
    if (!signal_number) return 0;
    if (!linux_x86_64_signal_supported(signal_number))
        return -LINUX_EOPNOTSUPP;
    uint64_t bit = LINUX_X86_64_SIG_BIT(signal_number);
    thread_linux_process_t *process = thread->linux_process;
    uint64_t flags = spin_lock_irqsave(&process->lock);
    if (thread_directed) {
        __atomic_store_n(&thread->linux_pending_signal_sender[signal_number],
                         sender, __ATOMIC_RELAXED);
        __atomic_store_n(&thread->linux_pending_signal_code[signal_number],
                         code, __ATOMIC_RELAXED);
        __atomic_store_n(&thread->linux_pending_signal_status[signal_number],
                         status, __ATOMIC_RELAXED);
        uint64_t previous = __atomic_fetch_or(
            &thread->linux_pending_signal_mask, bit, __ATOMIC_RELEASE);
        if (!(previous & bit))
            linux_signalfd_advance_generation_locked(process, bit);
    } else {
        __atomic_store_n(&process->linux_pending_signal_sender[signal_number],
                         sender, __ATOMIC_RELAXED);
        __atomic_store_n(&process->linux_pending_signal_code[signal_number],
                         code, __ATOMIC_RELAXED);
        __atomic_store_n(&process->linux_pending_signal_status[signal_number],
                         status, __ATOMIC_RELAXED);
        uint64_t previous = __atomic_fetch_or(
            &process->linux_pending_signal_mask, bit, __ATOMIC_RELEASE);
        if (!(previous & bit))
            linux_signalfd_advance_generation_locked(process, bit);
    }
    spin_unlock_irqrestore(&process->lock, flags);
    return 0;
}

/* Queue a process-directed signal. The *_locked form requires sched_lock; the
 * exit hook already holds it, while ordinary signal senders call the wrapper. */
static int linux_x86_64_signal_queue_remote_process_locked(
    uint64_t tgid, uint32_t signal_number, uint32_t sender,
    int32_t code, int32_t status) {
    if (!tgid || !signal_number) return -LINUX_ESRCH;
    uint64_t bit = LINUX_X86_64_SIG_BIT(signal_number);
    thread_t *target = sched_linux_find_thread_locked(tgid, 0);
    if (!target || !target->linux_process) return -LINUX_ESRCH;
    thread_linux_process_t *process = target->linux_process;
    __atomic_store_n(&process->linux_pending_signal_sender[signal_number],
                     sender, __ATOMIC_RELAXED);
    __atomic_store_n(&process->linux_pending_signal_code[signal_number],
                     code, __ATOMIC_RELAXED);
    __atomic_store_n(&process->linux_pending_signal_status[signal_number],
                     status, __ATOMIC_RELAXED);
    __atomic_fetch_or(&process->linux_pending_signal_mask, bit,
                      __ATOMIC_RELEASE);
    (void)sched_linux_wake_signal_target_locked(
        tgid, bit, signal_number == LINUX_SIGKILL);
    return 0;
}

static int linux_x86_64_signal_queue_remote_process(uint64_t tgid,
                                                    uint32_t signal_number,
                                                    uint32_t sender,
                                                    int32_t code,
                                                    int32_t status) {
    if (!tgid || !signal_number) return -LINUX_ESRCH;
    sched_lock();
    int result = linux_x86_64_signal_queue_remote_process_locked(
        tgid, signal_number, sender, code, status);
    sched_unlock();
    return result;
}

static int linux_x86_64_signal_queue_remote_thread(uint64_t tgid,
                                                   uint64_t tid,
                                                   uint32_t signal_number,
                                                   uint32_t sender,
                                                   int32_t code) {
    if (!tgid || !tid || !signal_number) return -LINUX_ESRCH;
    uint64_t bit = LINUX_X86_64_SIG_BIT(signal_number);
    sched_lock();
    thread_t *target = sched_linux_find_thread_locked(tgid, tid);
    if (!target) {
        sched_unlock();
        return -LINUX_ESRCH;
    }
    __atomic_store_n(&target->linux_pending_signal_sender[signal_number],
                     sender, __ATOMIC_RELAXED);
    __atomic_store_n(&target->linux_pending_signal_code[signal_number],
                     code, __ATOMIC_RELAXED);
    __atomic_store_n(&target->linux_pending_signal_status[signal_number], 0,
                     __ATOMIC_RELAXED);
    __atomic_fetch_or(&target->linux_pending_signal_mask, bit,
                      __ATOMIC_RELEASE);
    if (target->state == THREAD_BLOCKED &&
        (signal_number == LINUX_SIGKILL ||
         !(target->linux_signal_mask & bit)))
        sched_wake_locked(target);
    sched_unlock();
    return 0;
}

static void linux_x86_64_sigchld_signal_info(int wait_status, int32_t *code,
                                             int32_t *status) {
    int signal_number = wait_status & 0x7f;
    if (!signal_number) {
        *code = LINUX_X86_64_CLD_EXITED;
        *status = (wait_status >> 8) & 0xff;
    } else if (wait_status & 0x80) {
        *code = LINUX_X86_64_CLD_DUMPED;
        *status = signal_number;
    } else {
        *code = LINUX_X86_64_CLD_KILLED;
        *status = signal_number;
    }
}

/* Scheduler-lock-held variant for the last-thread exit hook. */
static void linux_x86_64_signal_notify_sigchld_locked(uint64_t parent_tgid,
                                                      uint64_t child_pid,
                                                      int wait_status) {
    if (!parent_tgid || !child_pid) return;
    int32_t code;
    int32_t status;
    linux_x86_64_sigchld_signal_info(wait_status, &code, &status);
    (void)linux_x86_64_signal_queue_remote_process_locked(
        parent_tgid, LINUX_SIGCHLD, (uint32_t)child_pid, code, status);
}

static void linux_x86_64_signal_notify_sigchld(uint64_t parent_tgid,
                                               uint64_t child_pid,
                                               int wait_status) {
    if (!parent_tgid || !child_pid) return;
    int32_t code;
    int32_t status;
    linux_x86_64_sigchld_signal_info(wait_status, &code, &status);
    (void)linux_x86_64_signal_queue_remote_process(
        parent_tgid, LINUX_SIGCHLD, (uint32_t)child_pid, code, status);
}

static int linux_x86_64_signal_group_exists(uint64_t tgid) {
    if (!tgid) return 0;
    sched_lock();
    thread_t *target = sched_linux_find_thread_locked(tgid, 0);
    sched_unlock();
    return target != 0;
}

/* There is no user/uid identity model here. Permit cross-process signals only
 * between a direct parent and child; same-group signals need no check. This
 * keeps the arbitrary cross-application signaling surface closed for now. */
static int linux_x86_64_signal_permission(thread_t *caller,
                                          uint64_t target_tgid) {
    if (!caller) return -LINUX_EPERM;
    uint64_t self_tgid = linux_x86_64_tgid(caller);
    if (target_tgid == self_tgid) return 0;
    int allowed = 0;
    uint64_t flags = spin_lock_irqsave(&linux_child_lock);
    for (uint32_t i = 0; i < LINUX_CHILD_TRACK_LIMIT; ++i) {
        linux_child_record_t *record = &linux_child_records[i];
        if (!record->used) continue;
        if ((record->pid == target_tgid && record->ppid == self_tgid) ||
            (record->pid == self_tgid && record->ppid == target_tgid)) {
            allowed = 1;
            break;
        }
    }
    spin_unlock_irqrestore(&linux_child_lock, flags);
    return allowed ? 0 : -LINUX_EPERM;
}

static int linux_x86_64_signal_check_sender(thread_t *caller, uint64_t tgid) {
    if (!linux_x86_64_signal_group_exists(tgid)) return -LINUX_ESRCH;
    return linux_x86_64_signal_permission(caller, tgid);
}

static int linux_x86_64_signal_validate_number(uint32_t signal_number) {
    if (signal_number > LINUX_SIGNAL_MAX) return -LINUX_EINVAL;
    if (!signal_number) return 0;
    if (!linux_x86_64_signal_supported(signal_number))
        return -LINUX_EOPNOTSUPP;
    return 0;
}

static uint64_t linux_x86_64_kill(thread_t *t, int64_t pid,
                                  uint32_t signal_number) {
    if (!t || !t->linux_process) return (uint64_t)(int64_t)-LINUX_ESRCH;
    if (pid < 0) return (uint64_t)(int64_t)-LINUX_EINVAL;
    int check = linux_x86_64_signal_validate_number(signal_number);
    if (check) return (uint64_t)(int64_t)check;
    uint64_t self_tgid = linux_x86_64_tgid(t);
    uint64_t target = pid ? (uint64_t)pid : self_tgid;
    if (target != self_tgid) {
        if ((uint64_t)pid > UINT32_MAX)
            return (uint64_t)(int64_t)-LINUX_ESRCH;
        check = linux_x86_64_signal_check_sender(t, target);
        if (check) return (uint64_t)(int64_t)check;
    }
    if (!signal_number) return 0;
    if (target == self_tgid)
        return (uint64_t)(int64_t)linux_x86_64_signal_queue_local(
            t, signal_number, 0, (uint32_t)self_tgid, LINUX_X86_64_SI_USER, 0);
    return (uint64_t)(int64_t)linux_x86_64_signal_queue_remote_process(
        target, signal_number, (uint32_t)self_tgid, LINUX_X86_64_SI_USER, 0);
}

static uint64_t linux_x86_64_tgkill(thread_t *t, int64_t tgid, int64_t tid,
                                    uint32_t signal_number) {
    if (!t || !t->linux_process || tgid <= 0 || tid <= 0)
        return (uint64_t)(int64_t)-LINUX_EINVAL;
    int check = linux_x86_64_signal_validate_number(signal_number);
    if (check) return (uint64_t)(int64_t)check;
    uint64_t self_tgid = linux_x86_64_tgid(t);
    uint64_t target_tgid = (uint64_t)tgid;
    if (target_tgid != self_tgid) {
        check = linux_x86_64_signal_check_sender(t, target_tgid);
        if (check) return (uint64_t)(int64_t)check;
    }
    if (!signal_number) {
        sched_lock();
        thread_t *target = sched_linux_find_thread_locked(target_tgid,
                                                          (uint64_t)tid);
        sched_unlock();
        return target ? 0 : (uint64_t)(int64_t)-LINUX_ESRCH;
    }
    if (target_tgid == self_tgid && (uint64_t)tid == t->id)
        return (uint64_t)(int64_t)linux_x86_64_signal_queue_local(
            t, signal_number, 1, (uint32_t)self_tgid,
            LINUX_X86_64_SI_TKILL, 0);
    return (uint64_t)(int64_t)linux_x86_64_signal_queue_remote_thread(
        target_tgid, (uint64_t)tid, signal_number, (uint32_t)self_tgid,
        LINUX_X86_64_SI_TKILL);
}

typedef struct {
    linux_x86_64_sigaction_t action;
    uint32_t signal_number;
    uint32_t sender;
    int32_t code;
    int32_t status;
    uint64_t oldmask;
} linux_x86_64_pending_signal_t;

static int linux_x86_64_rt_sigaction(thread_t *thread, uint64_t signal_number,
                                     uint64_t user_action,
                                     uint64_t user_old_action,
                                     uint64_t set_size) {
    if (!thread || !thread->linux_process ||
        set_size != LINUX_X86_64_SIGSET_BYTES)
        return -LINUX_EINVAL;
    if (!signal_number || signal_number > LINUX_SIGNAL_MAX)
        return -LINUX_EINVAL;
    if (user_action &&
        !user_range(thread, user_action, sizeof(linux_x86_64_sigaction_t), 0))
        return -LINUX_EFAULT;
    if (user_old_action &&
        !user_range(thread, user_old_action, sizeof(linux_x86_64_sigaction_t), 1))
        return -LINUX_EFAULT;
    linux_x86_64_sigaction_t replacement;
    if (user_action) {
        if (copy_from_user(thread, user_action, &replacement,
                           sizeof(replacement)) != 0)
            return -LINUX_EFAULT;
        if (signal_number == LINUX_SIGKILL ||
            signal_number == LINUX_SIGSTOP)
            return -LINUX_EINVAL;
        if (replacement.mask & LINUX_X86_64_SIG_UNBLOCKABLE)
            replacement.mask &= ~LINUX_X86_64_SIG_UNBLOCKABLE;
    }
    thread_linux_process_t *process = thread->linux_process;
    if (user_old_action) {
        linux_x86_64_sigaction_t previous =
            process->linux_sigactions[signal_number];
        if (copy_to_user(thread, user_old_action, &previous,
                         sizeof(previous)) != 0)
            return -LINUX_EFAULT;
    }
    if (user_action)
        process->linux_sigactions[signal_number] = replacement;
    return 0;
}

static int linux_x86_64_sigaltstack(thread_t *thread, uint64_t new_stack,
                                    uint64_t old_stack) {
    if (!thread) return -LINUX_EINVAL;
    if (new_stack &&
        !user_range(thread, new_stack, sizeof(linux_x86_64_stack_t), 0))
        return -LINUX_EFAULT;
    if (old_stack &&
        !user_range(thread, old_stack, sizeof(linux_x86_64_stack_t), 1))
        return -LINUX_EFAULT;

    linux_x86_64_stack_t current;
    memset(&current, 0, sizeof(current));
    if ((thread->linux_altstack_flags & LINUX_X86_64_SS_DISABLE) ||
        !thread->linux_altstack_size) {
        current.flags = LINUX_X86_64_SS_DISABLE;
    } else {
        current.sp = thread->linux_altstack_sp;
        current.size = thread->linux_altstack_size;
        current.flags = (int32_t)thread->linux_altstack_flags;
        if (thread->linux_altstack_on)
            current.flags |= LINUX_X86_64_SS_ONSTACK;
    }
    if (old_stack && copy_to_user(thread, old_stack, &current,
                                  sizeof(current)) != 0)
        return -LINUX_EFAULT;
    if (!new_stack) return 0;

    linux_x86_64_stack_t replacement;
    if (copy_from_user(thread, new_stack, &replacement,
                       sizeof(replacement)) != 0)
        return -LINUX_EFAULT;
    if (replacement.flags & ~(LINUX_X86_64_SS_DISABLE |
                              LINUX_X86_64_SS_ONSTACK |
                              LINUX_X86_64_SS_AUTODISARM))
        return -LINUX_EINVAL;
    if (replacement.flags & LINUX_X86_64_SS_ONSTACK)
        return -LINUX_EINVAL;
    if ((replacement.flags & LINUX_X86_64_SS_DISABLE) &&
        (replacement.flags & ~LINUX_X86_64_SS_DISABLE))
        return -LINUX_EINVAL;
    if (thread->linux_altstack_on &&
        !(replacement.flags & LINUX_X86_64_SS_DISABLE))
        return -LINUX_EPERM;
    if (replacement.flags & LINUX_X86_64_SS_DISABLE) {
        thread->linux_altstack_sp = 0;
        thread->linux_altstack_size = 0;
        thread->linux_altstack_flags = LINUX_X86_64_SS_DISABLE;
        thread->linux_altstack_on = 0;
        return 0;
    }
    if (!replacement.size || replacement.size < 2048U ||
        replacement.sp > UINT64_MAX - replacement.size ||
        !user_range(thread, replacement.sp, replacement.size, 1))
        return -LINUX_ENOMEM;
    thread->linux_altstack_sp = replacement.sp;
    thread->linux_altstack_size = replacement.size;
    thread->linux_altstack_flags =
        (uint32_t)(replacement.flags & LINUX_X86_64_SS_AUTODISARM);
    thread->linux_altstack_on = 0;
    return 0;
}

static void linux_x86_64_fxsave_state(void *buffer) {
    __asm__ volatile("fxsave64 (%0)" : : "r"(buffer) : "memory");
}

static void linux_x86_64_fxrstor_state(const void *buffer) {
    __asm__ volatile("fxrstor64 (%0)" : : "r"(buffer) : "memory");
}

static void linux_x86_64_reset_fp_state(thread_t *thread) {
    memset(thread->fp_state, 0, sizeof(thread->fp_state));
    thread->fp_state[0] = 0x7F;
    thread->fp_state[1] = 0x03;
    thread->fp_state[24] = 0x80;
    thread->fp_state[25] = 0x1F;
}

static int linux_x86_64_signal_dequeue(thread_t *thread,
                                       linux_x86_64_pending_signal_t *out) {
    thread_linux_process_t *process = thread->linux_process;
    uint64_t flags = spin_lock_irqsave(&process->lock);
    uint64_t pending = __atomic_load_n(&thread->linux_pending_signal_mask,
                                       __ATOMIC_ACQUIRE) |
                       __atomic_load_n(&process->linux_pending_signal_mask,
                                       __ATOMIC_ACQUIRE);
    uint64_t eligible = pending & ~thread->linux_signal_mask;
    uint64_t kill_bit = LINUX_X86_64_SIG_BIT(LINUX_SIGKILL);
    if (pending & kill_bit) eligible |= kill_bit;
    /* Linux orders pending signals by number: standard signals 1-31 first,
     * then real-time signals 32-64 in ascending order.  The 64-bit pending
     * masks and per-signal metadata arrays cover the whole range. */
    for (uint32_t signal_number = 1;
         signal_number <= LINUX_SIGNAL_MAX; ++signal_number) {
        uint64_t bit = LINUX_X86_64_SIG_BIT(signal_number);
        if (!(eligible & bit)) continue;
        uint64_t thread_pending = __atomic_load_n(
            &thread->linux_pending_signal_mask, __ATOMIC_ACQUIRE);
        if (thread_pending & bit) {
            (void)__atomic_fetch_and(&thread->linux_pending_signal_mask,
                                     ~bit, __ATOMIC_ACQ_REL);
            out->sender = __atomic_load_n(
                &thread->linux_pending_signal_sender[signal_number],
                __ATOMIC_RELAXED);
            out->code = __atomic_load_n(
                &thread->linux_pending_signal_code[signal_number],
                __ATOMIC_RELAXED);
            out->status = __atomic_load_n(
                &thread->linux_pending_signal_status[signal_number],
                __ATOMIC_RELAXED);
        } else {
            (void)__atomic_fetch_and(&process->linux_pending_signal_mask,
                                     ~bit, __ATOMIC_ACQ_REL);
            out->sender = __atomic_load_n(
                &process->linux_pending_signal_sender[signal_number],
                __ATOMIC_RELAXED);
            out->code = __atomic_load_n(
                &process->linux_pending_signal_code[signal_number],
                __ATOMIC_RELAXED);
            out->status = __atomic_load_n(
                &process->linux_pending_signal_status[signal_number],
                __ATOMIC_RELAXED);
        }
        out->signal_number = signal_number;
        out->oldmask = thread->linux_signal_mask;
        out->action = process->linux_sigactions[signal_number];
        if (out->action.handler > 1 &&
            (out->action.flags & LINUX_X86_64_SA_RESETHAND))
            process->linux_sigactions[signal_number].handler = 0;
        spin_unlock_irqrestore(&process->lock, flags);
        return 1;
    }
    spin_unlock_irqrestore(&process->lock, flags);
    return 0;
}

static void linux_x86_64_signal_action_for_exception(
    thread_t *thread, uint32_t signal_number,
    linux_x86_64_sigaction_t *action) {
    thread_linux_process_t *process = thread->linux_process;
    uint64_t flags = spin_lock_irqsave(&process->lock);
    *action = process->linux_sigactions[signal_number];
    if (action->handler > 1 &&
        (action->flags & LINUX_X86_64_SA_RESETHAND))
        process->linux_sigactions[signal_number].handler = 0;
    spin_unlock_irqrestore(&process->lock, flags);
}

static void linux_x86_64_signal_set_mask(thread_t *thread,
                                         uint64_t new_mask) {
    new_mask &= ~LINUX_X86_64_SIG_UNBLOCKABLE;
    uint64_t old_mask = thread->linux_signal_mask;
    if (old_mask == new_mask) return;
    thread->linux_signal_mask = new_mask;
    thread_linux_process_t *process = thread->linux_process;
    if (!process) return;
    uint64_t flags = spin_lock_irqsave(&process->lock);
    linux_signalfd_mask_changed_locked(thread, old_mask, new_mask);
    spin_unlock_irqrestore(&process->lock, flags);
}

static int linux_x86_64_altstack_state(thread_t *thread,
                                       linux_x86_64_stack_t *out) {
    memset(out, 0, sizeof(*out));
    if ((thread->linux_altstack_flags & LINUX_X86_64_SS_DISABLE) ||
        !thread->linux_altstack_size) {
        out->flags = LINUX_X86_64_SS_DISABLE;
        return 0;
    }
    out->sp = thread->linux_altstack_sp;
    out->size = thread->linux_altstack_size;
    out->flags = (int32_t)(thread->linux_altstack_flags &
                           LINUX_X86_64_SS_AUTODISARM);
    if (thread->linux_altstack_on)
        out->flags |= LINUX_X86_64_SS_ONSTACK;
    return 0;
}

static uint16_t linux_x86_64_user_fs_selector(void) {
    uint16_t selector = 0;
    __asm__ volatile("mov %%fs, %0" : "=r"(selector));
    return selector;
}

static uint16_t linux_x86_64_user_gs_selector(void) {
    uint16_t selector = 0;
    __asm__ volatile("mov %%gs, %0" : "=r"(selector));
    return selector;
}

/* Build a Linux x86-64 rt_sigframe below the interrupted user stack (or the
 * registered alternate stack). FPU state is captured before the handler runs;
 * the handler starts with the architectural default FPU state, as Linux does.
 * A compatibility-mode interrupted context keeps its EIP/ESP/CS/SS and FS/GS
 * selectors in this 64-bit frame; the handler itself is entered in 64-bit
 * mode and rt_sigreturn may restore either CS=0x33 or CS=0x23. */
static int linux_x86_64_build_signal_frame(
    thread_t *thread, const linux_x86_64_sigaction_t *action,
    uint32_t signal_number, const linux_x86_64_siginfo_t *info,
    const linux_x86_64_user_context_t *interrupted, uint64_t oldmask,
    uint64_t trapno, uint64_t error_code, uint64_t cr2,
    linux_x86_64_user_context_t *handler) {
    if (!thread || !action || !info || !interrupted || !handler ||
        action->handler <= 1)
        return -1;
    if (((interrupted->cs & 0xFFFFU) != LINUX_X86_64_USER_CS &&
         (interrupted->cs & 0xFFFFU) != LINUX_X86_64_USER32_CS) ||
        (interrupted->ss & 0xFFFFU) != LINUX_X86_64_USER_SS)
        return -1;
    if ((interrupted->cs & 0xFFFFU) == LINUX_X86_64_USER32_CS &&
        (interrupted->rip > UINT32_MAX || interrupted->rsp > UINT32_MAX))
        return -1;
    if (!(action->flags & LINUX_X86_64_SA_RESTORER) ||
        !action->restorer ||
        action->restorer >= 0x0000800000000000ULL ||
        action->handler >= 0x0000800000000000ULL ||
        !vmm_user_exec_ok(thread->pml4, action->handler) ||
        !vmm_user_exec_ok(thread->pml4, action->restorer))
        return -1;

    int alt_enabled = !(thread->linux_altstack_flags &
                        LINUX_X86_64_SS_DISABLE) &&
                      thread->linux_altstack_size != 0;
    int use_altstack = (action->flags & LINUX_X86_64_SA_ONSTACK) &&
                       alt_enabled && !thread->linux_altstack_on;
    uint64_t stack_top = interrupted->rsp;
    if (use_altstack) {
        if (thread->linux_altstack_sp >
            UINT64_MAX - thread->linux_altstack_size)
            return -1;
        stack_top = thread->linux_altstack_sp + thread->linux_altstack_size;
    }
    const uint64_t frame_size = sizeof(linux_x86_64_rt_sigframe_t);
    if (stack_top < 128U + 512U + frame_size + 16U) return -1;
    uint64_t fp_address = (stack_top - 128U - 512U) & ~63ULL;
    if (fp_address < frame_size + 16U) return -1;
    uint64_t frame_address = ((fp_address - frame_size) & ~15ULL) - 8U;
    if (frame_address >= 0x0000800000000000ULL ||
        fp_address >= 0x0000800000000000ULL ||
        (use_altstack &&
         frame_address < thread->linux_altstack_sp) ||
        !user_range(thread, frame_address, frame_size, 1) ||
        !user_range(thread, fp_address, 512U, 1))
        return -1;

    uint8_t fpu_state[512] __attribute__((aligned(16)));
    linux_x86_64_fxsave_state(fpu_state);

    linux_x86_64_rt_sigframe_t frame;
    memset(&frame, 0, sizeof(frame));
    frame.pretcode = action->restorer;
    frame.context.flags = LINUX_X86_64_UC_SIGCONTEXT_SS |
                          LINUX_X86_64_UC_STRICT_RESTORE_SS;
    frame.context.link = 0;
    (void)linux_x86_64_altstack_state(thread, &frame.context.stack);
    linux_x86_64_sigcontext_t *sc = &frame.context.mcontext;
    sc->r8 = interrupted->r8;
    sc->r9 = interrupted->r9;
    sc->r10 = interrupted->r10;
    sc->r11 = interrupted->r11;
    sc->r12 = interrupted->r12;
    sc->r13 = interrupted->r13;
    sc->r14 = interrupted->r14;
    sc->r15 = interrupted->r15;
    sc->rdi = interrupted->rdi;
    sc->rsi = interrupted->rsi;
    sc->rbp = interrupted->rbp;
    sc->rbx = interrupted->rbx;
    sc->rdx = interrupted->rdx;
    sc->rax = interrupted->rax;
    sc->rcx = interrupted->rcx;
    sc->rsp = interrupted->rsp;
    sc->rip = interrupted->rip;
    sc->rflags = interrupted->rflags;
    sc->cs = (uint16_t)interrupted->cs;
    sc->ss = (uint16_t)interrupted->ss;
    sc->gs = (uint16_t)interrupted->gs;
    sc->fs = (uint16_t)interrupted->fs;
    sc->err = error_code;
    sc->trapno = trapno;
    sc->oldmask = oldmask;
    sc->cr2 = cr2;
    sc->fpstate = fp_address;
    frame.context.sigmask = oldmask;
    frame.info = *info;

    if (copy_to_user(thread, frame_address, &frame, sizeof(frame)) != 0 ||
        copy_to_user(thread, fp_address, fpu_state, sizeof(fpu_state)) != 0)
        return -1;

    if (use_altstack) thread->linux_altstack_on = 1;

    *handler = *interrupted;
    /* The registered Wine handler is a 64-bit function even when the
     * interrupted code used CS=0x23. Its own FS/GS use the flat selectors and
     * per-thread MSR bases; the interrupted selectors live in the frame. */
    handler->cs = LINUX_X86_64_USER_CS;
    handler->ss = LINUX_X86_64_USER_SS;
    handler->fs = LINUX_X86_64_USER_SS;
    handler->gs = LINUX_X86_64_USER_SS;
    handler->rax = 0;
    handler->rdi = signal_number;
    handler->rsi = frame_address + 8U + sizeof(linux_x86_64_ucontext_t);
    handler->rdx = frame_address + 8U;
    handler->rsp = frame_address;
    handler->rip = action->handler;
    handler->rflags = (interrupted->rflags &
                       ~(LINUX_X86_64_RFLAGS_DF |
                         LINUX_X86_64_RFLAGS_TF |
                         LINUX_X86_64_RFLAGS_RF)) | 2U;
    /* The default FPU state is active in the handler. The interrupted state
     * lives in the signal frame and is restored by rt_sigreturn. */
    linux_x86_64_reset_fp_state(thread);
    return 0;
}

static _Noreturn void linux_x86_64_signal_bad_frame(thread_t *thread) {
    linux_x86_64_signal_exit(thread, LINUX_SIGSEGV);
}

static _Noreturn void linux_x86_64_signal_enter_handler(
    thread_t *thread, const linux_x86_64_sigaction_t *action,
    uint32_t signal_number, const linux_x86_64_siginfo_t *info,
    const linux_x86_64_user_context_t *interrupted, uint64_t oldmask,
    uint64_t trapno, uint64_t error_code, uint64_t cr2) {
    linux_x86_64_user_context_t handler;
    if (linux_x86_64_build_signal_frame(
            thread, action, signal_number, info, interrupted, oldmask,
            trapno, error_code, cr2, &handler) != 0)
        linux_x86_64_signal_bad_frame(thread);
    uint64_t new_mask = oldmask | action->mask;
    if (!(action->flags & LINUX_X86_64_SA_NODEFER))
        new_mask |= LINUX_X86_64_SIG_BIT(signal_number);
    linux_x86_64_signal_set_mask(thread, new_mask);
    thread->user_rip = handler.rip;
    thread->user_rsp = handler.rsp;
    thread->user_rflags = handler.rflags;
    thread->syscall_rsp = handler.rsp;
    x86_64_linux_enter_user_context(thread, &handler);
}

static int linux_x86_64_restore_altstack(thread_t *thread,
                                         const linux_x86_64_stack_t *stack,
                                         uint64_t return_rsp) {
    uint32_t flags = (uint32_t)stack->flags;
    if (flags & ~(LINUX_X86_64_SS_DISABLE | LINUX_X86_64_SS_ONSTACK |
                  LINUX_X86_64_SS_AUTODISARM))
        return -1;
    if (flags & LINUX_X86_64_SS_DISABLE) {
        if (flags & ~LINUX_X86_64_SS_DISABLE) return -1;
        thread->linux_altstack_sp = 0;
        thread->linux_altstack_size = 0;
        thread->linux_altstack_flags = LINUX_X86_64_SS_DISABLE;
        thread->linux_altstack_on = 0;
        return 0;
    }
    if (!stack->size || stack->size < 2048U ||
        stack->sp > UINT64_MAX - stack->size ||
        !user_range(thread, stack->sp, stack->size, 1))
        return -1;
    int on_altstack = (flags & LINUX_X86_64_SS_ONSTACK) != 0;
    if (on_altstack &&
        (return_rsp < stack->sp ||
         return_rsp >= stack->sp + stack->size))
        return -1;
    thread->linux_altstack_sp = stack->sp;
    thread->linux_altstack_size = stack->size;
    thread->linux_altstack_flags =
        flags & LINUX_X86_64_SS_AUTODISARM;
    thread->linux_altstack_on = (uint8_t)on_altstack;
    return 0;
}

static int linux_x86_64_user_selector_valid(thread_t *thread,
                                             uint16_t selector) {
    if (selector == 0 || selector == LINUX_X86_64_USER_SS) return 1;
    if ((selector & 3U) != 3U) return 0; /* user RPL only */
    uint32_t index = selector >> 3;
    if ((selector & 4U) == 0U) {
        if (index < GDT_TLS_FIRST_ENTRY ||
            index >= GDT_TLS_FIRST_ENTRY + GDT_TLS_ENTRY_COUNT)
            return 0;
        uint64_t descriptor =
            thread->x86_tls_descriptors[index - GDT_TLS_FIRST_ENTRY];
        return (descriptor & (1ULL << 47)) != 0; /* descriptor present */
    }
    thread_linux_process_t *process = thread->linux_process;
    if (!process || !process->ldt_phys || index >= X86_LDT_ENTRIES)
        return 0;
    uint64_t flags = spin_lock_irqsave(&process->lock);
    uint64_t descriptor =
        ((const uint64_t *)pmm_phys_to_virt(process->ldt_phys))[index];
    spin_unlock_irqrestore(&process->lock, flags);
    return (descriptor & (1ULL << 47)) != 0;
}

static int linux_x86_64_signal_rt_sigreturn_restore(
    thread_t *thread, linux_x86_64_user_context_t *context) {
    if (!thread || !thread->linux_process || !context) return -1;
    uint64_t return_rsp = thread->syscall_rsp;
    if (return_rsp < sizeof(uint64_t)) return -1;
    uint64_t frame_address = return_rsp - sizeof(uint64_t);
    if (!user_range(thread, frame_address,
                    sizeof(linux_x86_64_rt_sigframe_t), 0))
        return -1;
    linux_x86_64_rt_sigframe_t frame;
    if (copy_from_user(thread, frame_address, &frame, sizeof(frame)) != 0)
        return -1;
    linux_x86_64_sigcontext_t *sc = &frame.context.mcontext;
    uint16_t user_cs = (uint16_t)sc->cs;
    if ((user_cs != LINUX_X86_64_USER_CS &&
         user_cs != LINUX_X86_64_USER32_CS) ||
        (sc->ss & 0xffffU) != LINUX_X86_64_USER_SS)
        return -1;
    if (!sc->rip || !vmm_user_exec_ok(thread->pml4, sc->rip) ||
        !sc->rsp || !user_range(thread, sc->rsp - 1, 1, 1))
        return -1;
    if (user_cs == LINUX_X86_64_USER32_CS &&
        (sc->rip > UINT32_MAX || sc->rsp > UINT32_MAX))
        return -1;
    if (!linux_x86_64_user_selector_valid(thread, sc->fs) ||
        !linux_x86_64_user_selector_valid(thread, sc->gs))
        return -1;

    uint8_t fpu_state[512] __attribute__((aligned(16)));
    int has_fpu = sc->fpstate != 0;
    if (has_fpu) {
        if (sc->fpstate >= 0x0000800000000000ULL ||
            !user_range(thread, sc->fpstate, sizeof(fpu_state), 0) ||
            copy_from_user(thread, sc->fpstate, fpu_state,
                           sizeof(fpu_state)) != 0)
            return -1;
    }

    /* Restore the full 64-signal mask, including real-time signals 32-64. */
    uint64_t new_mask = frame.context.sigmask;
    new_mask &= ~LINUX_X86_64_SIG_UNBLOCKABLE;
    if (linux_x86_64_restore_altstack(
            thread, &frame.context.stack, sc->rsp) != 0)
        return -1;

    memset(context, 0, sizeof(*context));
    context->rax = sc->rax;
    context->rbx = sc->rbx;
    context->rcx = sc->rcx;
    context->rdx = sc->rdx;
    context->rsi = sc->rsi;
    context->rdi = sc->rdi;
    context->rbp = sc->rbp;
    context->r8 = sc->r8;
    context->r9 = sc->r9;
    context->r10 = sc->r10;
    context->r11 = sc->r11;
    context->r12 = sc->r12;
    context->r13 = sc->r13;
    context->r14 = sc->r14;
    context->r15 = sc->r15;
    context->rsp = sc->rsp;
    context->rip = sc->rip;
    context->cs = user_cs;
    context->ss = (uint16_t)sc->ss;
    context->fs = (uint16_t)sc->fs;
    context->gs = (uint16_t)sc->gs;
    /* Keep only user-settable flags: IOPL, NT, VM and RF must not be restored
     * from an unprivileged frame. IF remains enabled after a signal return. */
    context->rflags = (sc->rflags & 0x0000000000240FD5ULL) | 0x202U;

    if (has_fpu)
        memcpy(thread->fp_state, fpu_state, sizeof(fpu_state));
    else
        linux_x86_64_reset_fp_state(thread);
    linux_x86_64_signal_set_mask(thread, new_mask);
    linux_x86_64_fxrstor_state(thread->fp_state);
    thread->user_rip = context->rip;
    thread->user_rsp = context->rsp;
    thread->user_rflags = context->rflags;
    thread->syscall_rsp = context->rsp;
    thread->x86_fs_selector = (uint16_t)context->fs;
    return 0;
}

static void linux_x86_64_signal_info_from_pending(
    const linux_x86_64_pending_signal_t *pending,
    linux_x86_64_siginfo_t *info) {
    memset(info, 0, sizeof(*info));
    info->signo = (int32_t)pending->signal_number;
    info->code = pending->code;
    if (pending->signal_number == LINUX_SIGCHLD &&
        pending->code >= LINUX_X86_64_CLD_EXITED &&
        pending->code <= LINUX_X86_64_CLD_DUMPED) {
        info->fields.child.pid = (int32_t)pending->sender;
        info->fields.child.uid = 0;
        info->fields.child.status = pending->status;
    } else {
        info->fields.kill.pid = (int32_t)pending->sender;
        info->fields.kill.uid = 0;
    }
}

/* Linux rt_sigtimedwait.  This is the syscall behind glibc sigwait(),
 * sigwaitinfo() and sigtimedwait().  VLC's main thread uses sigwait() to block
 * until the playlist exit handler pthread_kill()s SIGTERM at playback end.  If
 * this syscall is missing, sigwait() returns immediately and VLC releases the
 * playlist while the input thread is still starting. */
static int linux_x86_64_rt_sigtimedwait(thread_t *thread, uint64_t user_set,
                                        uint64_t user_info,
                                        uint64_t user_timeout,
                                        uint64_t set_size) {
    if (!thread || !thread->linux_process ||
        set_size != LINUX_SIGNAL_SET_BYTES)
        return -LINUX_EINVAL;
    if (!user_set || !user_range(thread, user_set, LINUX_SIGNAL_SET_BYTES, 0))
        return -LINUX_EFAULT;
    if (user_info &&
        !user_range(thread, user_info, sizeof(linux_x86_64_siginfo_t), 1))
        return -LINUX_EFAULT;
    uint64_t requested = 0;
    if (copy_from_user(thread, user_set, &requested,
                       LINUX_SIGNAL_SET_BYTES) != 0)
        return -LINUX_EFAULT;
    requested &= ~((1ULL << (LINUX_SIGKILL - 1U)) |
                   (1ULL << (LINUX_SIGSTOP - 1U)));
    if (!requested) return -LINUX_EINVAL;

    int has_timeout = 0;
    uint64_t start = 0;
    uint64_t duration_ticks = 0;
    if (user_timeout) {
        linux_x86_64_timespec_t timeout;
        if (!user_range(thread, user_timeout, sizeof(timeout), 0) ||
            copy_from_user(thread, user_timeout, &timeout,
                           sizeof(timeout)) != 0)
            return -LINUX_EFAULT;
        if (timeout.tv_sec < 0 || timeout.tv_nsec < 0 ||
            timeout.tv_nsec >= 1000000000LL)
            return -LINUX_EINVAL;
        has_timeout = 1;
        start = apic_ticks();
        if (timeout.tv_sec != 0 || timeout.tv_nsec != 0) {
            uint64_t seconds = (uint64_t)timeout.tv_sec;
            uint64_t millis;
            if (seconds > (UINT64_MAX - 1000U) / 1000U)
                millis = UINT64_MAX - 1000U;
            else
                millis = seconds * 1000U +
                    ((uint64_t)timeout.tv_nsec + 999999U) / 1000000U;
            duration_ticks = millis > UINT64_MAX - 9U
                ? (UINT64_MAX / 10U) : (millis + 9U) / 10U;
            if (!duration_ticks) duration_ticks = 1;
        }
    }

    for (;;) {
        uint64_t lock_flags =
            spin_lock_irqsave(&thread->linux_process->lock);
        uint64_t thread_pending = __atomic_load_n(
            &thread->linux_pending_signal_mask, __ATOMIC_ACQUIRE);
        uint64_t process_pending = __atomic_load_n(
            &thread->linux_process->linux_pending_signal_mask,
            __ATOMIC_ACQUIRE);
        uint64_t pending = (thread_pending | process_pending) & requested;
        if (pending) {
            uint32_t signal_number = (uint32_t)__builtin_ctzll(pending) + 1U;
            uint64_t bit = 1ULL << (signal_number - 1U);
            linux_x86_64_pending_signal_t info;
            memset(&info, 0, sizeof(info));
            info.signal_number = signal_number;
            if (thread_pending & bit) {
                (void)__atomic_fetch_and(&thread->linux_pending_signal_mask,
                                         ~bit, __ATOMIC_ACQ_REL);
                info.sender = __atomic_load_n(
                    &thread->linux_pending_signal_sender[signal_number],
                    __ATOMIC_RELAXED);
                info.code = __atomic_load_n(
                    &thread->linux_pending_signal_code[signal_number],
                    __ATOMIC_RELAXED);
                info.status = __atomic_load_n(
                    &thread->linux_pending_signal_status[signal_number],
                    __ATOMIC_RELAXED);
            } else {
                (void)__atomic_fetch_and(
                    &thread->linux_process->linux_pending_signal_mask,
                    ~bit, __ATOMIC_ACQ_REL);
                info.sender = __atomic_load_n(
                    &thread->linux_process->linux_pending_signal_sender[
                        signal_number], __ATOMIC_RELAXED);
                info.code = __atomic_load_n(
                    &thread->linux_process->linux_pending_signal_code[
                        signal_number], __ATOMIC_RELAXED);
                info.status = __atomic_load_n(
                    &thread->linux_process->linux_pending_signal_status[
                        signal_number], __ATOMIC_RELAXED);
            }
            spin_unlock_irqrestore(&thread->linux_process->lock, lock_flags);
            if (user_info) {
                linux_x86_64_siginfo_t siginfo;
                linux_x86_64_signal_info_from_pending(&info, &siginfo);
                if (copy_to_user(thread, user_info, &siginfo,
                                 sizeof(siginfo)) != 0)
                    return -LINUX_EFAULT;
            }
            return (int)signal_number;
        }
        spin_unlock_irqrestore(&thread->linux_process->lock, lock_flags);
        if (has_timeout &&
            apic_ticks() - start >= duration_ticks)
            return -LINUX_EAGAIN;
        sched_sleep_ticks(1);
    }
}

static void linux_x86_64_signal_context_from_syscall(
    thread_t *thread, const struct thread_x86_64_syscall_frame *saved,
    uint64_t result, linux_x86_64_user_context_t *context) {
    memset(context, 0, sizeof(*context));
    context->r8 = saved->r8;
    context->r9 = saved->r9;
    context->r10 = saved->r10;
    context->r11 = saved->r11;
    context->r12 = saved->r12;
    context->r13 = saved->r13;
    context->r14 = saved->r14;
    context->r15 = saved->r15;
    context->rdi = saved->rdi;
    context->rsi = saved->rsi;
    context->rbp = saved->rbp;
    context->rbx = saved->rbx;
    context->rdx = saved->rdx;
    context->rax = result;
    context->rcx = saved->rcx;
    context->rsp = thread->syscall_rsp;
    context->rip = saved->rcx;
    context->rflags = saved->r11;
    context->cs = LINUX_X86_64_USER_CS;
    context->ss = LINUX_X86_64_USER_SS;
    context->fs = linux_x86_64_user_fs_selector();
    context->gs = linux_x86_64_user_gs_selector();
}

/* Deliver queued standard signals before returning to the interrupted user
 * context. A handler entry or fatal default never returns. */
static void linux_x86_64_signal_deliver_pending(
    thread_t *thread, const linux_x86_64_user_context_t *context) {
    for (;;) {
        linux_x86_64_pending_signal_t pending;
        if (!linux_x86_64_signal_dequeue(thread, &pending)) break;
        if (pending.signal_number == LINUX_SIGKILL)
            linux_x86_64_signal_exit(thread, pending.signal_number);
        if (pending.action.handler == 1) continue;
        if (pending.action.handler == 0) {
            if (linux_x86_64_signal_default_ignored(pending.signal_number))
                continue;
            linux_x86_64_signal_exit(thread, pending.signal_number);
        }
        linux_x86_64_siginfo_t info;
        linux_x86_64_signal_info_from_pending(&pending, &info);
        linux_x86_64_signal_enter_handler(
            thread, &pending.action, pending.signal_number, &info, context,
            pending.oldmask, 0, 0, 0);
    }
}

static void linux_x86_64_signal_complete_syscall(
    thread_t *thread, uint64_t number,
    struct thread_x86_64_syscall_frame *saved_regs, uint64_t result) {
    if (!thread || !thread->linux_process || !saved_regs ||
        thread->syscall_personality != THREAD_SYSCALL_LINUX_X86_64)
        return;

    __asm__ volatile("cli" ::: "memory");
    linux_x86_64_user_context_t context;
    int restored_context = 0;
    if (number == LINUX_X86_64_SYS_RT_SIGRETURN) {
        if (linux_x86_64_signal_rt_sigreturn_restore(thread, &context) != 0)
            linux_x86_64_signal_bad_frame(thread);
        restored_context = 1;
    } else {
        linux_x86_64_signal_context_from_syscall(thread, saved_regs, result,
                                                 &context);
    }

    linux_x86_64_signal_deliver_pending(thread, &context);

    if (restored_context) {
        thread->user_rip = context.rip;
        thread->user_rsp = context.rsp;
        thread->user_rflags = context.rflags;
        thread->syscall_rsp = context.rsp;
        x86_64_linux_enter_user_context(thread, &context);
    }
}

/* int 0x80 returns to the interrupted context directly through the assembly
 * wrapper. Check for a queued signal here too, so a signal pending on a
 * 32-bit compat caller is delivered with CS=0x23 in the frame rather than
 * waiting for some later exception. The handler path never returns. */
void linux_x86_64_compat_int80_complete(struct thread *opaque_thread,
                                        x86_compat_syscall_frame_t *frame) {
    if (!opaque_thread || !frame) return;
    thread_t *thread = (thread_t *)opaque_thread;
    if (!thread->linux_process ||
        thread->syscall_personality != THREAD_SYSCALL_LINUX_X86_64)
        return;
    uint16_t user_cs = (uint16_t)frame->cs;
    if ((user_cs != LINUX_X86_64_USER_CS &&
         user_cs != LINUX_X86_64_USER32_CS) ||
        (frame->ss & 0xffffU) != LINUX_X86_64_USER_SS)
        return;
    if (user_cs == LINUX_X86_64_USER32_CS &&
        (frame->rip > UINT32_MAX || frame->rsp > UINT32_MAX))
        return;
    __asm__ volatile("cli" ::: "memory");
    linux_x86_64_user_context_t context;
    memset(&context, 0, sizeof(context));
    context.rax = frame->rax;
    context.rbx = frame->rbx;
    context.rcx = frame->rcx;
    context.rdx = frame->rdx;
    context.rsi = frame->rsi;
    context.rdi = frame->rdi;
    context.rbp = frame->rbp;
    context.r8 = frame->r8;
    context.r9 = frame->r9;
    context.r10 = frame->r10;
    context.r11 = frame->r11;
    context.r12 = frame->r12;
    context.r13 = frame->r13;
    context.r14 = frame->r14;
    context.r15 = frame->r15;
    context.rsp = frame->rsp;
    context.rip = frame->rip;
    context.rflags = frame->rflags;
    context.cs = user_cs;
    context.ss = (uint16_t)frame->ss;
    context.fs = linux_x86_64_user_fs_selector();
    context.gs = linux_x86_64_user_gs_selector();
    linux_x86_64_signal_deliver_pending(thread, &context);
}

static int linux_x86_64_exception_signal(uint32_t vector, uint32_t *signal,
                                         int32_t *code, uint64_t *address,
                                         uint64_t cr2, uint64_t rip) {
    *signal = LINUX_SIGSEGV;
    *code = LINUX_X86_64_SEGV_MAPERR;
    *address = rip;
    switch (vector) {
    case 0:
        *signal = LINUX_SIGFPE;
        *code = LINUX_X86_64_FPE_INTDIV;
        break;
    case 1:
        *signal = LINUX_SIGTRAP;
        *code = LINUX_X86_64_TRAP_TRACE;
        break;
    case 3:
        *signal = LINUX_SIGTRAP;
        *code = LINUX_X86_64_TRAP_BRKPT;
        break;
    case 4:
    case 5:
        *signal = LINUX_SIGSEGV;
        *code = LINUX_X86_64_SEGV_MAPERR;
        break;
    case 6:
        *signal = LINUX_SIGILL;
        *code = LINUX_X86_64_ILL_ILLOPC;
        break;
    case 7:
        *signal = LINUX_SIGFPE;
        *code = LINUX_X86_64_FPE_FLTINV;
        break;
    case 10:
    case 11:
    case 12:
    case 13:
    case 20:
    case 21:
    case 29:
    case 30:
        *signal = LINUX_SIGSEGV;
        *code = LINUX_X86_64_SEGV_MAPERR;
        break;
    case 14:
        *signal = LINUX_SIGSEGV;
        *code = LINUX_X86_64_SEGV_MAPERR;
        *address = cr2;
        break;
    case 16:
    case 19:
        *signal = LINUX_SIGFPE;
        *code = LINUX_X86_64_FPE_FLTINV;
        break;
    case 17:
        *signal = LINUX_SIGBUS;
        *code = LINUX_X86_64_BUS_ADRALN;
        *address = rip;
        break;
    default:
        return -1;
    }
    return 0;
}

static const char *linux_x86_64_exception_name(uint32_t vector) {
    switch (vector) {
    case 0: return "divide error";
    case 1: return "debug";
    case 3: return "breakpoint";
    case 4: return "overflow";
    case 5: return "bound range exceeded";
    case 6: return "invalid opcode";
    case 7: return "device not available";
    case 10: return "invalid TSS";
    case 11: return "segment not present";
    case 12: return "stack segment";
    case 13: return "general protection";
    case 14: return "page fault";
    case 16: return "x87 floating point";
    case 17: return "alignment check";
    case 19: return "simd floating point";
    case 20: return "virtualization exception";
    case 21: return "control protection";
    case 29: return "virtualization communication";
    case 30: return "security exception";
    default: return "exception";
    }
}

/* Native user tasks and unhandled Linux faults keep the diagnostic format
 * used by the existing driver/fault QEMU gates: a USER FAULT line carrying
 * the thread name and RIP, followed by group termination. */
static void linux_x86_64_report_user_fault(
    thread_t *thread, const linux_x86_64_exception_frame_t *frame,
    uint32_t vector) {
    const char *name = linux_x86_64_exception_name(vector);
    uint64_t group = thread ? (thread->group_id ? thread->group_id : thread->id)
                            : 0;
    if (vector == 14) {
        uint64_t cr2;
        __asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
        kprintf("USER FAULT page fault at %lx error=%lx: terminating group %lu after %s (id %lu) rip=%lx\n",
                cr2, frame->error, group,
                thread && thread->name ? thread->name : "?",
                thread ? thread->id : 0, frame->rip);
    } else {
        kprintf("USER FAULT %s error=%lx: terminating group %lu after %s (id %lu) rip=%lx\n",
                name, frame->error, group,
                thread && thread->name ? thread->name : "?",
                thread ? thread->id : 0, frame->rip);
    }
}

void linux_x86_64_user_exception(linux_x86_64_exception_frame_t *frame,
                                 uint32_t vector) {
    if (!frame) return;
    thread_t *thread = sched_current();
    if (!thread || !thread->linux_process || !thread->user_rip) {
        linux_x86_64_report_user_fault(thread, frame, vector);
        thread_fault_exit();
    }
    /* A WoW64 process runs 32-bit Windows PE code with CS=0x23 inside a
     * 64-bit Linux process. Linux delivers that exception to the registered
     * 64-bit handler using a 64-bit rt_sigframe that records the interrupted
     * EIP/ESP/CS/SS and FS/GS; rt_sigreturn can then resume compatibility
     * mode. Reject only genuinely malformed frames here. */
    uint16_t user_cs = (uint16_t)frame->cs;
    if ((user_cs != LINUX_X86_64_USER_CS &&
         user_cs != LINUX_X86_64_USER32_CS) ||
        (frame->ss & 0xffffU) != LINUX_X86_64_USER_SS ||
        thread->syscall_personality != THREAD_SYSCALL_LINUX_X86_64) {
        linux_x86_64_report_user_fault(thread, frame, vector);
        thread_fault_exit();
    }
    if (user_cs == LINUX_X86_64_USER32_CS &&
        (frame->rip > UINT32_MAX || frame->rsp > UINT32_MAX)) {
        linux_x86_64_report_user_fault(thread, frame, vector);
        thread_fault_exit();
    }
    uint64_t cr2 = 0;
    if (vector == 14) __asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
    /* User-mode write faults arrive here through the Linux signal-entry
     * wrappers, not through isr_page_fault_c. Resolve a file-private COW
     * fault before converting it into a signal; the wrapper's iret path
     * retries the faulting instruction when this returns. */
    if (vector == 14 && (frame->error & 3U) == 3U &&
        syscall_linux_mmap_cow_page_fault(thread, cr2) != 0)
        return;
    uint32_t signal_number;
    int32_t code;
    uint64_t address;
    if (linux_x86_64_exception_signal(vector, &signal_number, &code, &address,
                                      cr2, frame->rip) != 0) {
        linux_x86_64_report_user_fault(thread, frame, vector);
        thread_fault_exit();
    }
    linux_x86_64_sigaction_t action;
    linux_x86_64_signal_action_for_exception(thread, signal_number, &action);
    if (action.handler == 0 || action.handler == 1) {
        linux_x86_64_report_user_fault(thread, frame, vector);
        linux_x86_64_signal_exit(thread, signal_number);
    }
    linux_x86_64_siginfo_t info;
    memset(&info, 0, sizeof(info));
    info.signo = (int32_t)signal_number;
    info.code = code;
    info.fields.fault.address = address;
    info.fields.fault.trapno = vector;
    linux_x86_64_user_context_t interrupted;
    memset(&interrupted, 0, sizeof(interrupted));
    interrupted.rax = frame->rax;
    interrupted.rbx = frame->rbx;
    interrupted.rcx = frame->rcx;
    interrupted.rdx = frame->rdx;
    interrupted.rsi = frame->rsi;
    interrupted.rdi = frame->rdi;
    interrupted.rbp = frame->rbp;
    interrupted.r8 = frame->r8;
    interrupted.r9 = frame->r9;
    interrupted.r10 = frame->r10;
    interrupted.r11 = frame->r11;
    interrupted.r12 = frame->r12;
    interrupted.r13 = frame->r13;
    interrupted.r14 = frame->r14;
    interrupted.r15 = frame->r15;
    interrupted.rsp = frame->rsp;
    interrupted.rip = frame->rip;
    interrupted.rflags = frame->rflags;
    interrupted.cs = user_cs;
    interrupted.ss = (uint16_t)frame->ss;
    interrupted.fs = linux_x86_64_user_fs_selector();
    interrupted.gs = linux_x86_64_user_gs_selector();
    linux_x86_64_signal_enter_handler(
        thread, &action, signal_number, &info, &interrupted,
        thread->linux_signal_mask, vector, frame->error, cr2);
}
#endif /* __x86_64__ */

/* Release a partially or fully populated fork process that never became a
 * thread. The scheduler owns this cleanup once the child is published. */
static void linux_fork_process_abandon(thread_linux_process_t *child) {
    if (!child) return;
    uint64_t vfs_flags = linux_vfs_lock_acquire();
    for (uint32_t fd = 0; fd < THREAD_LINUX_FD_LIMIT; ++fd) {
        if (child->fds[fd]) {
            (void)vfs_close(child->fds[fd]);
            child->fds[fd] = 0;
        }
        if (child->dir_fds[fd]) {
            (void)vfs_closedir(child->dir_fds[fd]);
            child->dir_fds[fd] = 0;
        }
        if (child->sockets[fd]) {
            thread_linux_socket_t *retired =
                linux_socket_drop_locked(child->sockets[fd]);
            child->sockets[fd] = 0;
            if (retired) linux_socket_close_deferred(retired);
        }
        if (child->epolls[fd]) {
            thread_linux_epoll_t *epoll = child->epolls[fd];
            child->epolls[fd] = 0;
            if (linux_epoll_drop(epoll)) kfree(epoll);
        }
        if (child->eventfds[fd]) {
            thread_linux_eventfd_t *eventfd = child->eventfds[fd];
            child->eventfds[fd] = 0;
            if (linux_eventfd_drop(eventfd)) kfree(eventfd);
        }
    }
    if (child->mmaps) {
        for (uint32_t slot = 0; slot < child->mmap_capacity; ++slot) {
            if (!child->mmaps[slot].backing_file) continue;
            (void)vfs_close(child->mmaps[slot].backing_file);
            child->mmaps[slot].backing_file = 0;
        }
    }
    linux_vfs_lock_release(vfs_flags);
#if defined(__x86_64__)
    x86_ldt_free_process(child);
#endif
    kfree(child->mmaps);
    kfree(child);
}

/* Snapshot the parent's Linux process resources into an independent process
 * object. The caller holds the new (empty) address space and has frozen the
 * parent's VM modifications with linux_mmap_busy_begin(). The child gets its
 * own open-file table (with retained references), its own mmap metadata and a
 * fresh brk accounting, matching fork semantics. */
static thread_linux_process_t *linux_fork_process(
    thread_linux_process_t *parent, uint64_t child_pml4) {
    if (!parent || !child_pml4) return 0;
    thread_linux_process_t *child = kmalloc(sizeof(*child));
    if (!child) return 0;
    memset(child, 0, sizeof(*child));
    child->pml4 = child_pml4;
    child->refs = 1;

    memcpy(child->cwd, parent->cwd, sizeof(child->cwd));
    memcpy(child->exec_path, parent->exec_path, sizeof(child->exec_path));
    memcpy(child->vfs_path_root, parent->vfs_path_root,
           sizeof(child->vfs_path_root));
    memcpy(child->vfs_path_data_roots, parent->vfs_path_data_roots,
           sizeof(child->vfs_path_data_roots));
    memcpy(child->vfs_read_roots, parent->vfs_read_roots,
           sizeof(child->vfs_read_roots));
    memcpy(child->vfs_exec_roots, parent->vfs_exec_roots,
           sizeof(child->vfs_exec_roots));
    memcpy(child->vfs_write_roots, parent->vfs_write_roots,
           sizeof(child->vfs_write_roots));
    child->vfs_read_root_count = parent->vfs_read_root_count;
    child->vfs_exec_root_count = parent->vfs_exec_root_count;
    child->vfs_write_root_count = parent->vfs_write_root_count;
    child->vfs_scoped_roots_enabled = parent->vfs_scoped_roots_enabled;
    child->stdio_open_mask = parent->stdio_open_mask;
    child->vfs_rights = parent->vfs_rights;
    child->network_rights = parent->network_rights;
    child->display_allowed = parent->display_allowed;
    child->input_allowed = parent->input_allowed;
    child->session_credential_allowed = parent->session_credential_allowed;
    child->wayland_socket_rights = parent->wayland_socket_rights;
    child->display_mapped = 0;
    child->display_mapping_base = 0;
    child->brk_base = parent->brk_base;
    child->brk_current = parent->brk_current;
    child->brk_limit = parent->brk_limit;
    child->brk_pages = parent->brk_pages;
    child->wayland_socket_trace = parent->wayland_socket_trace;
    child->locked_page_count = parent->locked_page_count;
    memcpy(child->locked_pages, parent->locked_pages,
           sizeof(child->locked_pages));
#if defined(__x86_64__)
    /* Signal dispositions are process-wide and inherited across fork.
     * Pending signals and per-thread alternate stacks are not process state. */
    uint64_t signal_flags = spin_lock_irqsave(&parent->lock);
    memcpy(child->linux_sigactions, parent->linux_sigactions,
           sizeof(child->linux_sigactions));
    spin_unlock_irqrestore(&parent->lock, signal_flags);
#endif
    /* Pending signals are not inherited across fork. */

    uint64_t mmap_flags = spin_lock_irqsave(&parent->mmap_lock);
    uint32_t capacity = parent->mmap_capacity;
    child->mmap_count = parent->mmap_count;
    child->mmap_pages = parent->mmap_pages;
    child->mmap_next_address = parent->mmap_next_address;
    child->mmap_generation = parent->mmap_generation;
    spin_unlock_irqrestore(&parent->mmap_lock, mmap_flags);
    if (capacity) {
        child->mmaps = kmalloc((size_t)capacity * sizeof(*child->mmaps));
        if (!child->mmaps) {
            kfree(child);
            return 0;
        }
        memset(child->mmaps, 0, (size_t)capacity * sizeof(*child->mmaps));
        child->mmap_capacity = capacity;
        mmap_flags = spin_lock_irqsave(&parent->mmap_lock);
        int mmap_failed = parent->mmap_capacity != capacity;
        for (uint32_t i = 0; !mmap_failed && i < capacity; ++i) {
            child->mmaps[i] = parent->mmaps[i];
            if (child->mmaps[i].backing_file &&
                vfs_file_retain(child->mmaps[i].backing_file) != 0) {
                child->mmaps[i].backing_file = 0;
                mmap_failed = 1;
            }
        }
        spin_unlock_irqrestore(&parent->mmap_lock, mmap_flags);
        if (mmap_failed) {
            linux_fork_process_abandon(child);
            return 0;
        }
    }
    uint64_t fd_flags = spin_lock_irqsave(&parent->lock);
    int fd_failed = 0;
    for (uint32_t fd = 0; fd < THREAD_LINUX_FD_LIMIT; ++fd) {
        child->fd_open_flags[fd] = parent->fd_open_flags[fd];
        child->fd_flags[fd] = parent->fd_flags[fd];
        if (parent->fds[fd]) {
            if (vfs_file_retain(parent->fds[fd]) != 0) {
                fd_failed = 1;
                break;
            }
            child->fds[fd] = parent->fds[fd];
        } else if (parent->dir_fds[fd]) {
            if (vfs_dir_retain(parent->dir_fds[fd]) != 0) {
                fd_failed = 1;
                break;
            }
            child->dir_fds[fd] = parent->dir_fds[fd];
        } else if (parent->sockets[fd]) {
            if (linux_socket_reference_add(parent->sockets[fd]) != 0) {
                fd_failed = 1;
                break;
            }
            child->sockets[fd] = parent->sockets[fd];
        } else if (parent->epolls[fd]) {
            if (linux_epoll_retain(parent->epolls[fd]) != 0) {
                fd_failed = 1;
                break;
            }
            child->epolls[fd] = parent->epolls[fd];
        } else if (parent->eventfds[fd]) {
            if (linux_eventfd_retain(parent->eventfds[fd]) != 0) {
                fd_failed = 1;
                break;
            }
            child->eventfds[fd] = parent->eventfds[fd];
        }
    }
    spin_unlock_irqrestore(&parent->lock, fd_flags);
    if (fd_failed) {
        linux_fork_process_abandon(child);
        return 0;
    }
#if defined(__x86_64__)
    {
        uint64_t ldt_flags = spin_lock_irqsave(&parent->lock);
        int ldt_failed = x86_ldt_copy_process(child, parent) != 0;
        spin_unlock_irqrestore(&parent->lock, ldt_flags);
        if (ldt_failed) {
            linux_fork_process_abandon(child);
            return 0;
        }
    }
#endif
    return child;
}

static uint64_t linux_x86_64_fork(thread_t *t, uint64_t flags,
                                  uint64_t child_stack, uint64_t parent_tid,
                                  uint64_t child_tid, uint64_t tls,
                                  const thread_x86_64_syscall_frame_t *raw) {
    if (!t || !raw || !t->linux_process || t->address_space ||
        t->user_compat32 ||
        t->syscall_personality != THREAD_SYSCALL_LINUX_X86_64)
        return (uint64_t)(int64_t)-LINUX_EINVAL;
    thread_linux_process_t *parent = t->linux_process;
    /* Keep clone's supported fork flags; sharing selections (CLONE_VM/FS/
     * FILES/SIGHAND/THREAD/PARENT/VFORK) are not fork and remain unsupported
     * until their semantics are implemented. */
    const uint64_t allowed = LINUX_X86_64_CLONE_CHILD_SETTID |
        LINUX_X86_64_CLONE_CHILD_CLEARTID |
        LINUX_X86_64_CLONE_PARENT_SETTID |
        LINUX_X86_64_CLONE_SETTLS;
    uint64_t signal_number = flags & 0xffULL;
    if ((flags & ~allowed & ~0xffULL) != 0 || signal_number > 64)
        return (uint64_t)(int64_t)-LINUX_EINVAL;
    if (t->linux_exec_reap_process) {
        linux_retry_exec_reap(t);
        if (t->linux_exec_reap_process)
            return (uint64_t)(int64_t)-LINUX_EAGAIN;
    }
    if ((flags & LINUX_X86_64_CLONE_PARENT_SETTID) &&
        ((parent_tid & 3U) ||
         !user_range(t, parent_tid, sizeof(uint32_t), 1)))
        return (uint64_t)(int64_t)-LINUX_EFAULT;
    if ((flags & (LINUX_X86_64_CLONE_CHILD_SETTID |
                  LINUX_X86_64_CLONE_CHILD_CLEARTID)) &&
        ((child_tid & 3U) ||
         !user_range(t, child_tid, sizeof(uint32_t), 1)))
        return (uint64_t)(int64_t)-LINUX_EFAULT;
    if ((flags & LINUX_X86_64_CLONE_SETTLS) &&
        tls >= 0x0000800000000000ULL)
        return (uint64_t)(int64_t)-LINUX_EINVAL;
    if (parent->display_mapped)
        return (uint64_t)(int64_t)-LINUX_EOPNOTSUPP;
    if (child_stack &&
        ((child_stack & 15U) != 0 || child_stack >= 0x0000800000000000ULL ||
         !user_range(t, child_stack - 1, 1, 1)))
        return (uint64_t)(int64_t)-LINUX_EFAULT;

    thread_linux_clone_context_t context = {
        .rbx = raw->rbx, .rbp = raw->rbp,
        .r12 = raw->r12, .r13 = raw->r13,
        .r14 = raw->r14, .r15 = raw->r15,
        .rdi = raw->rdi, .rsi = raw->rsi, .rdx = raw->rdx,
        .r10 = raw->r10, .r8 = raw->r8, .r9 = raw->r9,
        .rip = raw->rcx,
        .rsp = child_stack ? child_stack : t->syscall_rsp,
        .rflags = raw->r11,
    };
    if (!context.rip || context.rsp < PAGE_SIZE ||
        context.rsp >= 0x0000800000000000ULL ||
        !vmm_user_exec_ok(parent->pml4, context.rip) ||
        !vmm_user_range_ok(parent->pml4, context.rsp - 1, 1, 1))
        return (uint64_t)(int64_t)-LINUX_EFAULT;
    if (!linux_child_has_free_slot())
        return (uint64_t)(int64_t)-LINUX_EAGAIN;

    if (linux_mmap_busy_begin(parent) != 0)
        return (uint64_t)(int64_t)-LINUX_EAGAIN;
    uint64_t child_pml4 = 0;
    if (vmm_clone_user_addrspace(parent->pml4, &child_pml4) != 0) {
        linux_mmap_busy_clear(parent);
        return (uint64_t)(int64_t)-LINUX_ENOMEM;
    }
    thread_linux_process_t *child_process =
        linux_fork_process(parent, child_pml4);
    linux_mmap_busy_clear(parent);
    if (!child_process) {
        vmm_destroy_addrspace(child_pml4);
        return (uint64_t)(int64_t)-LINUX_ENOMEM;
    }

    uint64_t fs_base = (flags & LINUX_X86_64_CLONE_SETTLS)
        ? tls : t->fs_base;
    sched_lock();
    thread_t *child = thread_create_linux_fork_locked(
        t, &context, fs_base, child_process);
    if (!child) {
        sched_unlock();
        linux_fork_process_abandon(child_process);
        vmm_destroy_addrspace(child_pml4);
        return (uint64_t)(int64_t)-LINUX_EAGAIN;
    }
    if (linux_child_register(child->id, linux_x86_64_tgid(t)) != 0) {
        (void)sched_kill_user_thread_locked(child->id);
        sched_unlock();
        return (uint64_t)(int64_t)-LINUX_EAGAIN;
    }
    uint32_t tid = (uint32_t)child->id;
    int tid_failed = 0;
    if ((flags & LINUX_X86_64_CLONE_PARENT_SETTID) &&
        copy_to_user_sched_locked(t, parent_tid, &tid, sizeof(tid)) != 0)
        tid_failed = 1;
    if (!tid_failed && (flags & LINUX_X86_64_CLONE_CHILD_SETTID)) {
        /* The active CR3 is still the parent's. Owned child pages were copied
         * during fork, so a generic copy_to_user would corrupt the parent's
         * copy. Address the child frame through the direct map; an unowned
         * shared mapping keeps the same physical frame in both spaces. */
        uint64_t child_phys = 0;
        if (vmm_user_owned_phys(child->pml4, child_tid, 1, &child_phys) == 0) {
            uint32_t value = tid;
            memcpy((void *)pmm_phys_to_virt(child_phys), &value, sizeof(value));
        } else if (copy_to_user_sched_locked(t, child_tid, &tid,
                                             sizeof(tid)) != 0) {
            tid_failed = 1;
        }
    }
    if (tid_failed) {
        linux_child_remove(child->id);
        (void)sched_kill_user_thread_locked(child->id);
        sched_unlock();
        return (uint64_t)(int64_t)-LINUX_EFAULT;
    }
    if (flags & LINUX_X86_64_CLONE_CHILD_CLEARTID)
        child->linux_clear_tid_address = child_tid;
    child->linux_signal_mask = t->linux_signal_mask;
    child->state = THREAD_READY;
    sched_unlock();
    return tid;
}

/* vfork/CLONE_VM|CLONE_VFORK: create a child process that shares the parent's
 * address space, then keep the calling thread blocked until the child execs or
 * exits. The child has its own pid/tgid and process object, but the PML4 is
 * retained through the shared-mm reference table. */
static uint64_t linux_x86_64_vfork(thread_t *t, uint64_t flags,
                                   uint64_t child_stack, uint64_t parent_tid,
                                   uint64_t child_tid, uint64_t tls,
                                   const thread_x86_64_syscall_frame_t *raw) {
    if (!t || !raw || !t->linux_process || t->address_space ||
        t->user_compat32 ||
        t->syscall_personality != THREAD_SYSCALL_LINUX_X86_64)
        return (uint64_t)(int64_t)-LINUX_EINVAL;
    thread_linux_process_t *parent = t->linux_process;
    const uint64_t required = LINUX_X86_64_CLONE_VM |
                              LINUX_X86_64_CLONE_VFORK;
    const uint64_t allowed = required |
        LINUX_X86_64_CLONE_CHILD_SETTID |
        LINUX_X86_64_CLONE_CHILD_CLEARTID |
        LINUX_X86_64_CLONE_PARENT_SETTID |
        LINUX_X86_64_CLONE_SETTLS |
        LINUX_X86_64_CLONE_CLEAR_SIGHAND;
    uint64_t signal_number = flags & 0xffULL;
    if ((flags & required) != required ||
        (flags & ~allowed & ~0xffULL) != 0 || signal_number > 64)
        return (uint64_t)(int64_t)-LINUX_EINVAL;
    if (t->linux_exec_reap_process) {
        linux_retry_exec_reap(t);
        if (t->linux_exec_reap_process)
            return (uint64_t)(int64_t)-LINUX_EAGAIN;
    }
    if ((flags & LINUX_X86_64_CLONE_PARENT_SETTID) &&
        ((parent_tid & 3U) ||
         !user_range(t, parent_tid, sizeof(uint32_t), 1)))
        return (uint64_t)(int64_t)-LINUX_EFAULT;
    if ((flags & (LINUX_X86_64_CLONE_CHILD_SETTID |
                  LINUX_X86_64_CLONE_CHILD_CLEARTID)) &&
        ((child_tid & 3U) ||
         !user_range(t, child_tid, sizeof(uint32_t), 1)))
        return (uint64_t)(int64_t)-LINUX_EFAULT;
    if ((flags & LINUX_X86_64_CLONE_SETTLS) &&
        tls >= 0x0000800000000000ULL)
        return (uint64_t)(int64_t)-LINUX_EINVAL;
    if (parent->display_mapped)
        return (uint64_t)(int64_t)-LINUX_EOPNOTSUPP;
    if (child_stack &&
        ((child_stack & 15U) != 0 || child_stack >= 0x0000800000000000ULL ||
         !user_range(t, child_stack - 1, 1, 1)))
        return (uint64_t)(int64_t)-LINUX_EFAULT;

    thread_linux_clone_context_t context = {
        .rbx = raw->rbx, .rbp = raw->rbp,
        .r12 = raw->r12, .r13 = raw->r13,
        .r14 = raw->r14, .r15 = raw->r15,
        .rdi = raw->rdi, .rsi = raw->rsi, .rdx = raw->rdx,
        .r10 = raw->r10, .r8 = raw->r8, .r9 = raw->r9,
        .rip = raw->rcx,
        .rsp = child_stack ? child_stack : t->syscall_rsp,
        .rflags = raw->r11,
    };
    if (!context.rip || context.rsp < PAGE_SIZE ||
        context.rsp >= 0x0000800000000000ULL ||
        !vmm_user_exec_ok(parent->pml4, context.rip) ||
        !vmm_user_range_ok(parent->pml4, context.rsp - 1, 1, 1))
        return (uint64_t)(int64_t)-LINUX_EFAULT;
    if (!linux_child_has_free_slot()) return (uint64_t)(int64_t)-LINUX_EAGAIN;
    if (linux_mm_share(parent->pml4) != 0)
        return (uint64_t)(int64_t)-LINUX_EAGAIN;
    if (linux_mmap_busy_begin(parent) != 0) {
        linux_mm_undo_share(parent->pml4);
        return (uint64_t)(int64_t)-LINUX_EAGAIN;
    }
    thread_linux_process_t *child_process =
        linux_fork_process(parent, parent->pml4);
    linux_mmap_busy_clear(parent);
    if (!child_process) {
        linux_mm_undo_share(parent->pml4);
        return (uint64_t)(int64_t)-LINUX_ENOMEM;
    }

    uint64_t fs_base = (flags & LINUX_X86_64_CLONE_SETTLS)
        ? tls : t->fs_base;
    sched_lock();
    thread_t *child = thread_create_linux_fork_locked(
        t, &context, fs_base, child_process);
    if (!child) {
        sched_unlock();
        linux_fork_process_abandon(child_process);
        linux_mm_undo_share(parent->pml4);
        return (uint64_t)(int64_t)-LINUX_EAGAIN;
    }
    if (linux_child_register(child->id, linux_x86_64_tgid(t)) != 0) {
        (void)sched_kill_user_thread_locked(child->id);
        sched_unlock();
        return (uint64_t)(int64_t)-LINUX_EAGAIN;
    }
    uint32_t tid = (uint32_t)child->id;
    int tid_failed = 0;
    /* The address space is shared, so the active parent CR3 already maps the
     * child's child_tid/TLS memory. */
    if ((flags & LINUX_X86_64_CLONE_PARENT_SETTID) &&
        copy_to_user_sched_locked(t, parent_tid, &tid, sizeof(tid)) != 0)
        tid_failed = 1;
    if (!tid_failed && (flags & LINUX_X86_64_CLONE_CHILD_SETTID) &&
        copy_to_user_sched_locked(t, child_tid, &tid, sizeof(tid)) != 0)
        tid_failed = 1;
    if (tid_failed) {
        linux_child_remove(child->id);
        (void)sched_kill_user_thread_locked(child->id);
        sched_unlock();
        return (uint64_t)(int64_t)-LINUX_EFAULT;
    }
    if (flags & LINUX_X86_64_CLONE_CHILD_CLEARTID)
        child->linux_clear_tid_address = child_tid;
    child->linux_signal_mask = t->linux_signal_mask;
    child->state = THREAD_READY;
    uint64_t child_pid = child->id;
    sched_unlock();

    /* Linux CLONE_VFORK blocks the parent until the child execs or exits. The
     * child may be reaped while we poll, so only use the stable pid. */
    while (!linux_child_vfork_complete(child_pid) &&
           linux_group_alive(child_pid))
        sched_sleep_ticks(1);
    return child_pid;
}

static uint64_t linux_x86_64_getppid(thread_t *t) {
    if (!t || !t->linux_process) return 0;
    uint64_t ppid = 0;
    uint64_t flags = spin_lock_irqsave(&linux_child_lock);
    for (uint32_t i = 0; i < LINUX_CHILD_TRACK_LIMIT; ++i) {
        linux_child_record_t *record = &linux_child_records[i];
        if (record->used && record->pid == linux_x86_64_tgid(t)) {
            ppid = record->ppid;
            break;
        }
    }
    spin_unlock_irqrestore(&linux_child_lock, flags);
    if (ppid && !linux_group_alive(ppid)) return 0;
    return ppid;
}

/* -------------------------------------------------------------------------
 * Minimal x86-64 procfs.  A proc file is snapshotted into a private memfd at
 * open time (the same model the existing /proc/self/maps path uses).  The
 * existing maps helper and the VFS /dev/null device remain the authoritative
 * implementations for those two surfaces.
 * ---------------------------------------------------------------------- */
#define LINUX_PROC_BUFFER_BYTES (32U * 1024U)
#define LINUX_PROC_STACK_TOP 0x0000000080000000ULL

typedef enum {
    LINUX_PROC_NONE = 0,
    LINUX_PROC_DIR_PROC,
    LINUX_PROC_DIR_SELF,
    LINUX_PROC_DIR_THREAD_SELF,
    LINUX_PROC_DIR_PID,
    LINUX_PROC_DIR_TASK,
    LINUX_PROC_DIR_THREAD,
    LINUX_PROC_MAPS,
    LINUX_PROC_EXE,
    LINUX_PROC_STAT,
    LINUX_PROC_STATUS,
    LINUX_PROC_MOUNTS,
    LINUX_PROC_CPUINFO,
    LINUX_PROC_SYS_STAT,
    LINUX_PROC_UPTIME,
    LINUX_PROC_MEMINFO,
} linux_proc_kind_t;

typedef struct {
    linux_proc_kind_t kind;
    uint64_t tgid;
    uint64_t tid;
    uint8_t thread_scoped;
    uint8_t self;
    uint8_t thread_self;
} linux_proc_path_t;

typedef struct {
    uint64_t tgid;
    uint64_t tid;
    uint64_t ppid;
    uint64_t utime_ticks;
    uint64_t mmap_pages;
    uint64_t brk_pages;
    uint64_t brk_base;
    uint64_t vm_pages;
    uint64_t cpu_mask;
    uint64_t signal_mask;
    uint64_t pending_mask;
    uint32_t thread_count;
    uint8_t state;
    char comm[16];
} linux_proc_snapshot_t;

typedef struct {
    char *data;
    size_t capacity;
    size_t length;
    int overflow;
} linux_proc_builder_t;

static void linux_proc_putc(linux_proc_builder_t *builder, char value) {
    if (!builder) return;
    if (builder->length < builder->capacity)
        builder->data[builder->length++] = value;
    else
        builder->overflow = 1;
}

static void linux_proc_puts(linux_proc_builder_t *builder, const char *value) {
    if (!builder || !value) return;
    while (*value) linux_proc_putc(builder, *value++);
}

static void linux_proc_put_uint_padded(linux_proc_builder_t *builder,
                                       uint64_t value, unsigned int width,
                                       char padding) {
    char digits[24];
    unsigned int count = 0;
    do {
        digits[count++] = (char)('0' + (value % 10U));
        value /= 10U;
    } while (value && count < sizeof(digits));
    while (count < width && count < sizeof(digits))
        digits[count++] = padding;
    while (count) linux_proc_putc(builder, digits[--count]);
}

static void linux_proc_put_uint(linux_proc_builder_t *builder, uint64_t value) {
    linux_proc_put_uint_padded(builder, value, 0, '0');
}

static void linux_proc_put_hex(linux_proc_builder_t *builder, uint64_t value,
                               unsigned int width) {
    static const char digits[] = "0123456789abcdef";
    char output[16];
    unsigned int count = 0;
    do {
        output[count++] = digits[value & 15U];
        value >>= 4;
    } while (value && count < sizeof(output));
    while (count < width && count < sizeof(output)) output[count++] = '0';
    while (count) linux_proc_putc(builder, output[--count]);
}

static void linux_proc_put_comm(linux_proc_builder_t *builder,
                                const char comm[16], int for_stat) {
    if (!builder || !comm) return;
    for (unsigned int i = 0; i < 15U && comm[i]; ++i) {
        char value = comm[i];
        if (value == '\n' || value == '\r' || value == '\t') value = ' ';
        if (for_stat && value == ')') value = '_';
        linux_proc_putc(builder, value);
    }
}

static int linux_proc_parse_id(const char *text, size_t length,
                               uint64_t *value_out) {
    if (!text || !length || !value_out || length > 20U) return 0;
    uint64_t value = 0;
    for (size_t i = 0; i < length; ++i) {
        if (text[i] < '0' || text[i] > '9') return 0;
        uint64_t digit = (uint64_t)(text[i] - '0');
        if (value > (UINT64_MAX - digit) / 10U) return 0;
        value = value * 10U + digit;
    }
    if (!value) return 0;
    *value_out = value;
    return 1;
}

static const char *linux_proc_after_prefix(const char *path,
                                           const char *prefix) {
    if (!path || !prefix) return 0;
    size_t length = strlen(prefix);
    if (strncmp(path, prefix, length) != 0) return 0;
    if (path[length] != '\0' && path[length] != '/') return 0;
    return path + length;
}

static int linux_proc_parse_path(thread_t *thread, const char *path,
                                 linux_proc_path_t *result) {
    if (!thread || !thread->linux_process || !path || !result) return 0;
    memset(result, 0, sizeof(*result));
    uint64_t current_tgid = linux_x86_64_tgid(thread);
    uint64_t current_tid = thread->id;

    if (strcmp(path, "/proc") == 0) {
        result->kind = LINUX_PROC_DIR_PROC;
        return 1;
    }
    if (strcmp(path, "/proc/mounts") == 0) {
        result->kind = LINUX_PROC_MOUNTS;
        return 1;
    }
    if (strcmp(path, "/proc/cpuinfo") == 0) {
        result->kind = LINUX_PROC_CPUINFO;
        return 1;
    }
    if (strcmp(path, "/proc/stat") == 0) {
        result->kind = LINUX_PROC_SYS_STAT;
        return 1;
    }
    if (strcmp(path, "/proc/uptime") == 0) {
        result->kind = LINUX_PROC_UPTIME;
        return 1;
    }
    if (strcmp(path, "/proc/meminfo") == 0) {
        result->kind = LINUX_PROC_MEMINFO;
        return 1;
    }

    const char *suffix = linux_proc_after_prefix(path, "/proc/self");
    if (suffix) {
        result->tgid = current_tgid;
        result->self = 1;
        if (!*suffix) {
            result->kind = LINUX_PROC_DIR_SELF;
            return 1;
        }
        if (strcmp(suffix, "/maps") == 0) {
            result->kind = LINUX_PROC_MAPS;
            return 1;
        }
        if (strcmp(suffix, "/exe") == 0) {
            result->kind = LINUX_PROC_EXE;
            return 1;
        }
        if (strcmp(suffix, "/stat") == 0) {
            result->kind = LINUX_PROC_STAT;
            return 1;
        }
        if (strcmp(suffix, "/status") == 0) {
            result->kind = LINUX_PROC_STATUS;
            return 1;
        }
        if (strcmp(suffix, "/task") == 0) {
            result->kind = LINUX_PROC_DIR_TASK;
            return 1;
        }
        if (strncmp(suffix, "/task/", 6U) == 0) {
            const char *id = suffix + 6;
            const char *slash = strchr(id, '/');
            size_t length = slash ? (size_t)(slash - id) : strlen(id);
            uint64_t tid = 0;
            if (!linux_proc_parse_id(id, length, &tid)) return 0;
            if (!slash) {
                result->kind = LINUX_PROC_DIR_THREAD;
                result->tid = tid;
                result->thread_scoped = 1;
                return 1;
            }
            if (strcmp(slash, "/stat") == 0) {
                result->kind = LINUX_PROC_STAT;
                result->tid = tid;
                result->thread_scoped = 1;
                return 1;
            }
        }
        return 0;
    }

    suffix = linux_proc_after_prefix(path, "/proc/thread-self");
    if (suffix) {
        result->tgid = current_tgid;
        result->thread_self = 1;
        if (!*suffix) {
            result->kind = LINUX_PROC_DIR_THREAD_SELF;
            result->tid = current_tid;
            result->thread_scoped = 1;
            return 1;
        }
        if (strcmp(suffix, "/maps") == 0) {
            result->kind = LINUX_PROC_MAPS;
            return 1;
        }
        if (strcmp(suffix, "/exe") == 0) {
            result->kind = LINUX_PROC_EXE;
            return 1;
        }
        if (strcmp(suffix, "/stat") == 0) {
            result->kind = LINUX_PROC_STAT;
            result->tid = current_tid;
            result->thread_scoped = 1;
            return 1;
        }
        return 0;
    }

    if (strncmp(path, "/proc/", 6U) == 0) {
        const char *component = path + 6;
        const char *slash = strchr(component, '/');
        size_t component_length = slash
            ? (size_t)(slash - component) : strlen(component);
        uint64_t pid = 0;
        if (!linux_proc_parse_id(component, component_length, &pid)) return 0;
        result->tgid = pid;
        const char *rest = slash ? slash : "";
        if (!*rest) {
            result->kind = LINUX_PROC_DIR_PID;
            return 1;
        }
        if (strcmp(rest, "/stat") == 0) {
            result->kind = LINUX_PROC_STAT;
            return 1;
        }
        if (strcmp(rest, "/status") == 0) {
            result->kind = LINUX_PROC_STATUS;
            return 1;
        }
        if (strcmp(rest, "/exe") == 0) {
            result->kind = LINUX_PROC_EXE;
            return 1;
        }
        if (strcmp(rest, "/task") == 0) {
            result->kind = LINUX_PROC_DIR_TASK;
            return 1;
        }
        if (strncmp(rest, "/task/", 6U) == 0) {
            const char *id = rest + 6;
            const char *next = strchr(id, '/');
            size_t length = next ? (size_t)(next - id) : strlen(id);
            uint64_t tid = 0;
            if (!linux_proc_parse_id(id, length, &tid)) return 0;
            if (!next) {
                result->kind = LINUX_PROC_DIR_THREAD;
                result->tid = tid;
                result->thread_scoped = 1;
                return 1;
            }
            if (strcmp(next, "/stat") == 0) {
                result->kind = LINUX_PROC_STAT;
                result->tid = tid;
                result->thread_scoped = 1;
                return 1;
            }
        }
    }
    return 0;
}

static void linux_proc_copy_comm_locked(thread_t *thread, char output[16]) {
    if (!output) return;
    memset(output, 0, 16U);
    if (!thread) return;
    if (thread->linux_prctl_name_set) {
        memcpy(output, thread->linux_prctl_name, 15U);
        output[15] = '\0';
        return;
    }
    const char *source = thread->name;
    if (thread->linux_process && thread->linux_process->exec_path[0]) {
        source = thread->linux_process->exec_path;
        for (const char *cursor = source; *cursor; ++cursor)
            if (*cursor == '/') source = cursor + 1;
    }
    if (!source) return;
    size_t length = strlen(source);
    if (length > 15U) length = 15U;
    memcpy(output, source, length);
    output[length] = '\0';
}

static uint64_t linux_proc_group_ppid(uint64_t tgid) {
    if (!tgid) return 0;
    uint64_t ppid = 0;
    uint64_t flags = spin_lock_irqsave(&linux_child_lock);
    for (uint32_t i = 0; i < LINUX_CHILD_TRACK_LIMIT; ++i) {
        linux_child_record_t *record = &linux_child_records[i];
        if (record->used && record->pid == tgid) {
            ppid = record->ppid;
            break;
        }
    }
    spin_unlock_irqrestore(&linux_child_lock, flags);
    if (ppid && !linux_group_alive(ppid)) return 0;
    return ppid;
}

static char linux_proc_state_char(thread_state_t state) {
    switch (state) {
    case THREAD_READY:
    case THREAD_RUNNING:
        return 'R';
    case THREAD_BLOCKED:
        return 'S';
    case THREAD_DEAD:
        return 'Z';
    default:
        return '?';
    }
}

static int linux_proc_snapshot_target(thread_t *self,
                                      const linux_proc_path_t *path,
                                      linux_proc_snapshot_t *out) {
    if (!self || !self->linux_process || !path || !out || !path->tgid)
        return -LINUX_ESRCH;
    memset(out, 0, sizeof(*out));
    sched_lock();
    thread_t *target = NULL;
    if (path->thread_scoped) {
        uint64_t tid = path->tid ? path->tid : self->id;
        target = sched_linux_find_thread_locked(path->tgid, tid);
    } else {
        target = sched_linux_find_thread_locked(path->tgid, path->tgid);
        if (!target)
            target = sched_linux_find_thread_locked(path->tgid, 0);
    }
    if (!target || !target->linux_process) {
        sched_unlock();
        return -LINUX_ESRCH;
    }
    out->tgid = path->tgid;
    out->tid = target->id;
    out->thread_count = sched_linux_group_thread_count_locked(path->tgid);
    out->utime_ticks = target->group_vruntime;
    out->mmap_pages = target->linux_process->mmap_pages;
    out->brk_pages = target->linux_process->brk_pages;
    out->brk_base = target->linux_process->brk_base;
    uint64_t pages = out->mmap_pages;
    if (pages > UINT64_MAX - out->brk_pages) pages = UINT64_MAX;
    else pages += out->brk_pages;
    if (pages > UINT64_MAX - (uint64_t)LINUX_USER_STACK_PAGES)
        pages = UINT64_MAX;
    else
        pages += (uint64_t)LINUX_USER_STACK_PAGES;
    out->vm_pages = pages;
    out->cpu_mask = target->cpu_affinity_mask;
    out->signal_mask = target->linux_signal_mask;
    out->pending_mask = target->linux_pending_signal_mask |
        target->linux_process->linux_pending_signal_mask;
    out->state = (uint8_t)linux_proc_state_char(target->state);
    linux_proc_copy_comm_locked(target, out->comm);
    sched_unlock();
    out->ppid = linux_proc_group_ppid(path->tgid);
    return 0;
}

static int linux_proc_copy_exec_path(thread_t *self,
                                     const linux_proc_path_t *path,
                                     char output[4096]) {
    if (!self || !self->linux_process || !path || !output) return -LINUX_EINVAL;
    sched_lock();
    thread_t *target = NULL;
    if (path->thread_scoped)
        target = sched_linux_find_thread_locked(path->tgid, path->tid);
    else
        target = sched_linux_find_thread_locked(path->tgid, 0);
    if (!target || !target->linux_process) {
        sched_unlock();
        return -LINUX_ENOENT;
    }
    size_t length = strlen(target->linux_process->exec_path);
    if (!length || length >= 4096U) {
        sched_unlock();
        return -LINUX_ENOENT;
    }
    memcpy(output, target->linux_process->exec_path, length + 1U);
    sched_unlock();
    return 0;
}

static int linux_proc_kind_is_global(linux_proc_kind_t kind) {
    return kind == LINUX_PROC_DIR_PROC || kind == LINUX_PROC_MOUNTS ||
           kind == LINUX_PROC_CPUINFO || kind == LINUX_PROC_SYS_STAT ||
           kind == LINUX_PROC_UPTIME || kind == LINUX_PROC_MEMINFO;
}

static int linux_proc_kind_is_directory(linux_proc_kind_t kind) {
    return kind == LINUX_PROC_DIR_PROC || kind == LINUX_PROC_DIR_SELF ||
           kind == LINUX_PROC_DIR_THREAD_SELF || kind == LINUX_PROC_DIR_PID ||
           kind == LINUX_PROC_DIR_TASK || kind == LINUX_PROC_DIR_THREAD;
}

static int linux_proc_kind_needs_target(linux_proc_kind_t kind) {
    if (linux_proc_kind_is_global(kind)) return 0;
    if (kind == LINUX_PROC_DIR_SELF || kind == LINUX_PROC_DIR_THREAD_SELF ||
        kind == LINUX_PROC_MAPS)
        return 0;
    return 1;
}

static void linux_proc_fill_node_info(const linux_proc_path_t *path,
                                      int symlink, uint64_t symlink_size,
                                      vfs_node_info_t *info) {
    memset(info, 0, sizeof(*info));
    info->inode = 0x1000ULL + (uint64_t)path->kind;
    if (linux_proc_kind_is_directory(path->kind)) {
        info->mode = LINUX_S_IFDIR | 0555U;
        info->flags = VFS_NODE_DIRECTORY;
    } else if (path->kind == LINUX_PROC_EXE && symlink) {
        info->mode = LINUX_S_IFLNK | 0777U;
        info->size = symlink_size;
    } else {
        info->mode = LINUX_S_IFREG | 0444U;
    }
}

static void linux_proc_put_stat_number(linux_proc_builder_t *builder,
                                       uint64_t value) {
    linux_proc_putc(builder, ' ');
    linux_proc_put_uint(builder, value);
}

static void linux_proc_format_stat(linux_proc_builder_t *builder,
                                   const linux_proc_snapshot_t *snapshot,
                                   int thread_scoped) {
    if (!builder || !snapshot) return;
    uint64_t pid = thread_scoped ? snapshot->tid : snapshot->tgid;
    uint64_t vsize = snapshot->vm_pages > UINT64_MAX / PAGE_SIZE
        ? UINT64_MAX : snapshot->vm_pages * PAGE_SIZE;
    uint64_t startstack = LINUX_PROC_STACK_TOP -
        (uint64_t)LINUX_USER_STACK_PAGES * PAGE_SIZE;
    linux_proc_put_uint(builder, pid);
    linux_proc_puts(builder, " (");
    linux_proc_put_comm(builder, snapshot->comm, 1);
    linux_proc_puts(builder, ") ");
    linux_proc_putc(builder, (char)snapshot->state);
    /* Fields 4..52. */
    linux_proc_put_stat_number(builder, snapshot->ppid);
    linux_proc_put_stat_number(builder, snapshot->tgid);
    linux_proc_put_stat_number(builder, snapshot->tgid);
    linux_proc_put_stat_number(builder, 0); /* tty_nr */
    linux_proc_put_stat_number(builder, 0); /* tpgid */
    linux_proc_put_stat_number(builder, 0); /* flags */
    linux_proc_put_stat_number(builder, 0); /* minflt */
    linux_proc_put_stat_number(builder, 0); /* cminflt */
    linux_proc_put_stat_number(builder, 0); /* majflt */
    linux_proc_put_stat_number(builder, 0); /* cmajflt */
    linux_proc_put_stat_number(builder, snapshot->utime_ticks);
    linux_proc_put_stat_number(builder, 0); /* stime */
    linux_proc_put_stat_number(builder, 0); /* cutime */
    linux_proc_put_stat_number(builder, 0); /* cstime */
    linux_proc_put_stat_number(builder, 20); /* priority */
    linux_proc_put_stat_number(builder, 0); /* nice */
    linux_proc_put_stat_number(builder, snapshot->thread_count);
    linux_proc_put_stat_number(builder, 0); /* itrealvalue */
    linux_proc_put_stat_number(builder, 0); /* starttime */
    linux_proc_put_stat_number(builder, vsize);
    linux_proc_put_stat_number(builder, snapshot->vm_pages);
    linux_proc_put_stat_number(builder, UINT64_MAX); /* rsslim */
    linux_proc_put_stat_number(builder, 0); /* startcode */
    linux_proc_put_stat_number(builder, 0); /* endcode */
    linux_proc_put_stat_number(builder, startstack);
    linux_proc_put_stat_number(builder, 0); /* kstkesp */
    linux_proc_put_stat_number(builder, 0); /* kstkeip */
    linux_proc_put_stat_number(builder, 0); /* signal */
    linux_proc_put_stat_number(builder, 0); /* blocked */
    linux_proc_put_stat_number(builder, 0); /* sigignore */
    linux_proc_put_stat_number(builder, 0); /* sigcatch */
    linux_proc_put_stat_number(builder, 0); /* wchan */
    linux_proc_put_stat_number(builder, 0); /* nswap */
    linux_proc_put_stat_number(builder, 0); /* cnswap */
    linux_proc_put_stat_number(builder, 17); /* exit_signal */
    linux_proc_put_stat_number(builder, 0); /* processor */
    linux_proc_put_stat_number(builder, 0); /* rt_priority */
    linux_proc_put_stat_number(builder, 0); /* policy */
    linux_proc_put_stat_number(builder, 0); /* delayacct_blkio_ticks */
    linux_proc_put_stat_number(builder, 0); /* guest_time */
    linux_proc_put_stat_number(builder, 0); /* cguest_time */
    linux_proc_put_stat_number(builder, 0); /* start_data */
    linux_proc_put_stat_number(builder, 0); /* end_data */
    linux_proc_put_stat_number(builder, snapshot->brk_base);
    linux_proc_put_stat_number(builder, 0); /* arg_start */
    linux_proc_put_stat_number(builder, 0); /* arg_end */
    linux_proc_put_stat_number(builder, 0); /* env_start */
    linux_proc_put_stat_number(builder, 0); /* env_end */
    linux_proc_put_stat_number(builder, 0); /* exit_code */
    linux_proc_putc(builder, '\n');
}

static void linux_proc_format_status(linux_proc_builder_t *builder,
                                     const linux_proc_snapshot_t *snapshot) {
    if (!builder || !snapshot) return;
    uint64_t kb_per_page = PAGE_SIZE / 1024U;
    uint64_t vm_kb = snapshot->vm_pages > UINT64_MAX / kb_per_page
        ? UINT64_MAX : snapshot->vm_pages * kb_per_page;
    uint64_t data_pages = snapshot->mmap_pages;
    if (data_pages > UINT64_MAX - snapshot->brk_pages) data_pages = UINT64_MAX;
    else data_pages += snapshot->brk_pages;
    uint64_t data_kb = data_pages > UINT64_MAX / kb_per_page
        ? UINT64_MAX : data_pages * kb_per_page;
    uint64_t stack_kb = (uint64_t)LINUX_USER_STACK_PAGES * kb_per_page;
    uint32_t cpus = (uint32_t)smp_cpu_count();
    if (!cpus) cpus = 1;

    linux_proc_puts(builder, "Name:\t");
    linux_proc_put_comm(builder, snapshot->comm, 0);
    linux_proc_putc(builder, '\n');
    linux_proc_puts(builder, "Umask:\t0022\n");
    linux_proc_puts(builder, "State:\t");
    if (snapshot->state == 'R') linux_proc_puts(builder, "R (running)");
    else if (snapshot->state == 'S') linux_proc_puts(builder, "S (sleeping)");
    else if (snapshot->state == 'Z') linux_proc_puts(builder, "Z (zombie)");
    else linux_proc_puts(builder, "? (unknown)");
    linux_proc_putc(builder, '\n');
    linux_proc_puts(builder, "Tgid:\t");
    linux_proc_put_uint(builder, snapshot->tgid);
    linux_proc_puts(builder, "\nNgid:\t0\nPid:\t");
    linux_proc_put_uint(builder, snapshot->tgid);
    linux_proc_puts(builder, "\nPPid:\t");
    linux_proc_put_uint(builder, snapshot->ppid);
    linux_proc_puts(builder, "\nTracerPid:\t0\nUid:\t0\t0\t0\t0\n");
    linux_proc_puts(builder, "Gid:\t0\t0\t0\t0\nFDSize:\t");
    linux_proc_put_uint(builder, THREAD_LINUX_FD_LIMIT);
    linux_proc_puts(builder, "\nGroups:\t0\nNStgid:\t");
    linux_proc_put_uint(builder, snapshot->tgid);
    linux_proc_puts(builder, "\nNSpid:\t");
    linux_proc_put_uint(builder, snapshot->tgid);
    linux_proc_puts(builder, "\nNSpgid:\t");
    linux_proc_put_uint(builder, snapshot->tgid);
    linux_proc_puts(builder, "\nNSsid:\t");
    linux_proc_put_uint(builder, snapshot->tgid);
    linux_proc_puts(builder, "\nVmPeak:\t");
    linux_proc_put_uint(builder, vm_kb);
    linux_proc_puts(builder, " kB\nVmSize:\t");
    linux_proc_put_uint(builder, vm_kb);
    linux_proc_puts(builder, " kB\nVmLck:\t0 kB\nVmPin:\t0 kB\nVmHWM:\t");
    linux_proc_put_uint(builder, vm_kb);
    linux_proc_puts(builder, " kB\nVmRSS:\t");
    linux_proc_put_uint(builder, vm_kb);
    linux_proc_puts(builder, " kB\nRssAnon:\t");
    linux_proc_put_uint(builder, vm_kb);
    linux_proc_puts(builder, " kB\nRssFile:\t0 kB\nRssShmem:\t0 kB\nVmData:\t");
    linux_proc_put_uint(builder, data_kb);
    linux_proc_puts(builder, " kB\nVmStk:\t");
    linux_proc_put_uint(builder, stack_kb);
    linux_proc_puts(builder, " kB\nVmExe:\t0 kB\nVmLib:\t0 kB\nVmPTE:\t0 kB\n");
    linux_proc_puts(builder, "VmSwap:\t0 kB\nHugetlbPages:\t0 kB\nCoreDumping:\t0\n");
    linux_proc_puts(builder, "Threads:\t");
    linux_proc_put_uint(builder, snapshot->thread_count);
    linux_proc_puts(builder, "\nSigQ:\t0/0\nSigPnd:\t");
    linux_proc_put_hex(builder, snapshot->pending_mask, 16);
    linux_proc_puts(builder, "\nShdPnd:\t");
    linux_proc_put_hex(builder, snapshot->pending_mask, 16);
    linux_proc_puts(builder, "\nSigBlk:\t");
    linux_proc_put_hex(builder, snapshot->signal_mask, 16);
    linux_proc_puts(builder, "\nSigIgn:\t0000000000000000\nSigCgt:\t0000000000000000\n");
    linux_proc_puts(builder, "CapInh:\t0000000000000000\nCapPrm:\t0000000000000000\n");
    linux_proc_puts(builder, "CapEff:\t0000000000000000\nCapBnd:\t0000000000000000\n");
    linux_proc_puts(builder, "CapAmb:\t0000000000000000\nNoNewPrivs:\t0\nSeccomp:\t0\n");
    linux_proc_puts(builder, "Cpus_allowed:\t");
    linux_proc_put_hex(builder, snapshot->cpu_mask, 16);
    linux_proc_puts(builder, "\nCpus_allowed_list:\t0");
    if (cpus > 1U) {
        linux_proc_putc(builder, '-');
        linux_proc_put_uint(builder, (uint64_t)cpus - 1U);
    }
    linux_proc_puts(builder, "\nMems_allowed:\t1\nMems_allowed_list:\t0\n");
    linux_proc_puts(builder, "voluntary_ctxt_switches:\t0\n");
    linux_proc_puts(builder, "nonvoluntary_ctxt_switches:\t0\n");
}

static void linux_proc_put_time_hundredths(linux_proc_builder_t *builder,
                                           uint64_t ticks) {
    uint64_t seconds = ticks / APIC_TIMER_HZ;
    uint64_t hundredths = (ticks % APIC_TIMER_HZ) * 100U / APIC_TIMER_HZ;
    linux_proc_put_uint(builder, seconds);
    linux_proc_putc(builder, '.');
    linux_proc_put_uint_padded(builder, hundredths, 2, '0');
}

static void linux_proc_format_uptime(linux_proc_builder_t *builder) {
    uint64_t ticks = apic_ticks();
    linux_proc_put_time_hundredths(builder, ticks);
    linux_proc_putc(builder, ' ');
    linux_proc_put_time_hundredths(builder, ticks);
    linux_proc_putc(builder, '\n');
}

static void linux_proc_format_meminfo(linux_proc_builder_t *builder) {
    uint64_t used = 0, total = 0;
    pmm_stats(&used, &total);
    uint64_t free_pages = total > used ? total - used : 0;
    uint64_t kb_per_page = PAGE_SIZE / 1024U;
    uint64_t total_kb = total * kb_per_page;
    uint64_t free_kb = free_pages * kb_per_page;
    linux_proc_puts(builder, "MemTotal:\t");
    linux_proc_put_uint(builder, total_kb);
    linux_proc_puts(builder, " kB\nMemFree:\t");
    linux_proc_put_uint(builder, free_kb);
    linux_proc_puts(builder, " kB\nMemAvailable:\t");
    linux_proc_put_uint(builder, free_kb);
    linux_proc_puts(builder, " kB\nBuffers:\t0 kB\nCached:\t0 kB\n");
    linux_proc_puts(builder, "SwapCached:\t0 kB\nSwapTotal:\t0 kB\nSwapFree:\t0 kB\n");
}

static void linux_proc_format_sys_stat(linux_proc_builder_t *builder) {
    uint32_t cpus = (uint32_t)smp_cpu_count();
    if (!cpus) cpus = 1;
    uint64_t ticks = apic_ticks();
    uint64_t total_idle = ticks > UINT64_MAX / cpus
        ? UINT64_MAX : ticks * cpus;
    linux_proc_puts(builder, "cpu 0 0 0 ");
    linux_proc_put_uint(builder, total_idle);
    linux_proc_puts(builder, " 0 0 0 0 0 0\n");
    for (uint32_t i = 0; i < cpus; ++i) {
        linux_proc_puts(builder, "cpu");
        linux_proc_put_uint(builder, i);
        linux_proc_puts(builder, " 0 0 0 ");
        linux_proc_put_uint(builder, ticks);
        linux_proc_puts(builder, " 0 0 0 0 0 0\n");
    }
    uint64_t uptime_seconds = ticks / APIC_TIMER_HZ;
    uint64_t btime = 0;
    kernel_timespec64_t now;
    if (kernel_clock_get_realtime(ticks, &now) == 0 && now.tv_sec >= 0 &&
        (uint64_t)now.tv_sec >= uptime_seconds)
        btime = (uint64_t)now.tv_sec - uptime_seconds;
    linux_proc_puts(builder, "btime ");
    linux_proc_put_uint(builder, btime);
    linux_proc_puts(builder, "\nprocesses ");
    linux_proc_put_uint(builder, sched_user_process_count());
    linux_proc_puts(builder, "\nprocs_running 1\nprocs_blocked 0\n");
}

static void linux_proc_put_flag(linux_proc_builder_t *builder, int present,
                                const char *name) {
    if (!present || !builder || !name) return;
    if (builder->length) linux_proc_putc(builder, ' ');
    linux_proc_puts(builder, name);
}

static void linux_proc_cpuid(uint32_t leaf, uint32_t subleaf, uint32_t out[4]) {
    uint32_t a = 0, b = 0, c = 0, d = 0;
    __asm__ volatile("cpuid"
                     : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
                     : "a"(leaf), "c"(subleaf)
                     : "memory");
    out[0] = a; out[1] = b; out[2] = c; out[3] = d;
}

static void linux_proc_format_cpuinfo(linux_proc_builder_t *builder) {
    uint32_t leaf0[4] = {0, 0, 0, 0};
    uint32_t leaf1[4] = {0, 0, 0, 0};
    uint32_t ext0[4] = {0, 0, 0, 0};
    uint32_t ext1[4] = {0, 0, 0, 0};
    linux_proc_cpuid(0, 0, leaf0);
    if (leaf0[0] >= 1U) linux_proc_cpuid(1, 0, leaf1);
    linux_proc_cpuid(0x80000000U, 0, ext0);
    if (ext0[0] >= 0x80000001U) linux_proc_cpuid(0x80000001U, 0, ext1);

    char vendor[13];
    memcpy(vendor, &leaf0[1], 4U);
    memcpy(vendor + 4, &leaf0[3], 4U);
    memcpy(vendor + 8, &leaf0[2], 4U);
    vendor[12] = '\0';

    char model_name[64];
    model_name[0] = '\0';
    if (ext0[0] >= 0x80000004U) {
        char raw[49];
        for (uint32_t i = 0; i < 3U; ++i) {
            uint32_t part[4];
            linux_proc_cpuid(0x80000002U + i, 0, part);
            memcpy(raw + i * 16U, part, 16U);
        }
        raw[48] = '\0';
        size_t begin = 0;
        while (raw[begin] == ' ') ++begin;
        size_t end = strlen(raw);
        while (end > begin && (raw[end - 1] == ' ' || raw[end - 1] == '\t'))
            raw[--end] = '\0';
        size_t length = end - begin;
        if (length >= sizeof(model_name)) length = sizeof(model_name) - 1U;
        if (length) memcpy(model_name, raw + begin, length);
        model_name[length] = '\0';
    }
    if (!model_name[0]) {
        memcpy(model_name, vendor, sizeof(vendor));
    }

    uint32_t family = 0, model = 0, stepping = 0;
    if (leaf0[0] >= 1U) {
        uint32_t eax = leaf1[0];
        stepping = eax & 0xFU;
        model = (eax >> 4) & 0xFU;
        family = (eax >> 8) & 0xFU;
        uint32_t ext_model = (eax >> 16) & 0xFU;
        uint32_t ext_family = (eax >> 20) & 0xFFU;
        if (family == 0xFU) family += ext_family;
        if (family == 0x6U || family == 0xFU) model += (ext_model << 4);
    }

    uint32_t edx = leaf1[3], ecx = leaf1[2], ext_edx = ext1[3];
    char features[1024];
    linux_proc_builder_t feature_builder = {
        .data = features,
        .capacity = sizeof(features) - 1U,
        .length = 0,
        .overflow = 0,
    };
    if (leaf0[0] >= 1U) {
        linux_proc_put_flag(&feature_builder, edx & (1U << 0), "fpu");
        linux_proc_put_flag(&feature_builder, edx & (1U << 1), "vme");
        linux_proc_put_flag(&feature_builder, edx & (1U << 2), "de");
        linux_proc_put_flag(&feature_builder, edx & (1U << 3), "pse");
        linux_proc_put_flag(&feature_builder, edx & (1U << 4), "tsc");
        linux_proc_put_flag(&feature_builder, edx & (1U << 5), "msr");
        linux_proc_put_flag(&feature_builder, edx & (1U << 6), "pae");
        linux_proc_put_flag(&feature_builder, edx & (1U << 7), "mce");
        linux_proc_put_flag(&feature_builder, edx & (1U << 8), "cx8");
        linux_proc_put_flag(&feature_builder, edx & (1U << 9), "apic");
        linux_proc_put_flag(&feature_builder, edx & (1U << 11), "sep");
        linux_proc_put_flag(&feature_builder, edx & (1U << 12), "mtrr");
        linux_proc_put_flag(&feature_builder, edx & (1U << 13), "pge");
        linux_proc_put_flag(&feature_builder, edx & (1U << 14), "mca");
        linux_proc_put_flag(&feature_builder, edx & (1U << 15), "cmov");
        linux_proc_put_flag(&feature_builder, edx & (1U << 16), "pat");
        linux_proc_put_flag(&feature_builder, edx & (1U << 17), "pse36");
        linux_proc_put_flag(&feature_builder, edx & (1U << 19), "clflush");
        linux_proc_put_flag(&feature_builder, edx & (1U << 23), "mmx");
        linux_proc_put_flag(&feature_builder, edx & (1U << 24), "fxsr");
        linux_proc_put_flag(&feature_builder, edx & (1U << 25), "sse");
        linux_proc_put_flag(&feature_builder, edx & (1U << 26), "sse2");
        linux_proc_put_flag(&feature_builder, ecx & (1U << 0), "sse3");
        linux_proc_put_flag(&feature_builder, ecx & (1U << 1), "pclmulqdq");
        linux_proc_put_flag(&feature_builder, ecx & (1U << 9), "ssse3");
        linux_proc_put_flag(&feature_builder, ecx & (1U << 13), "cx16");
        linux_proc_put_flag(&feature_builder, ecx & (1U << 19), "sse4_1");
        linux_proc_put_flag(&feature_builder, ecx & (1U << 20), "sse4_2");
        linux_proc_put_flag(&feature_builder, ecx & (1U << 22), "movbe");
        linux_proc_put_flag(&feature_builder, ecx & (1U << 23), "popcnt");
        linux_proc_put_flag(&feature_builder, ecx & (1U << 25), "aes");
        linux_proc_put_flag(&feature_builder, ecx & (1U << 31), "hypervisor");
    }
    if (ext0[0] >= 0x80000001U) {
        linux_proc_put_flag(&feature_builder, ext_edx & (1U << 0), "lahf_lm");
        linux_proc_put_flag(&feature_builder, ext_edx & (1U << 11), "syscall");
        linux_proc_put_flag(&feature_builder, ext_edx & (1U << 20), "nx");
        linux_proc_put_flag(&feature_builder, ext_edx & (1U << 27), "rdtscp");
        linux_proc_put_flag(&feature_builder, ext_edx & (1U << 29), "lm");
    }
    features[feature_builder.length] = '\0';

    uint64_t tsc_hz = apic_tsc_hz();
    uint64_t mhz = tsc_hz / 1000000U;
    uint64_t mhz_fraction = (tsc_hz / 1000U) % 1000U;
    uint32_t cpus = (uint32_t)smp_cpu_count();
    if (!cpus) cpus = 1;

    for (uint32_t cpu = 0; cpu < cpus; ++cpu) {
        linux_proc_puts(builder, "processor\t: ");
        linux_proc_put_uint(builder, cpu);
        linux_proc_puts(builder, "\nvendor_id\t: ");
        linux_proc_puts(builder, vendor);
        linux_proc_puts(builder, "\ncpu family\t: ");
        linux_proc_put_uint(builder, family);
        linux_proc_puts(builder, "\nmodel\t\t: ");
        linux_proc_put_uint(builder, model);
        linux_proc_puts(builder, "\nmodel name\t: ");
        linux_proc_puts(builder, model_name);
        linux_proc_puts(builder, "\nstepping\t: ");
        linux_proc_put_uint(builder, stepping);
        linux_proc_puts(builder, "\ncpu MHz\t\t: ");
        linux_proc_put_uint(builder, mhz);
        linux_proc_putc(builder, '.');
        linux_proc_put_uint_padded(builder, mhz_fraction, 3, '0');
        linux_proc_puts(builder, "\nphysical id\t: 0\nsiblings\t: ");
        linux_proc_put_uint(builder, cpus);
        linux_proc_puts(builder, "\ncore id\t\t: ");
        linux_proc_put_uint(builder, cpu);
        linux_proc_puts(builder, "\ncpu cores\t: ");
        linux_proc_put_uint(builder, cpus);
        linux_proc_puts(builder, "\nflags\t\t: ");
        linux_proc_puts(builder, features);
        linux_proc_puts(builder, "\n\n");
    }
}

static void linux_proc_format_mounts(linux_proc_builder_t *builder) {
    static const struct {
        const char *path;
        const char *device;
        const char *type;
        const char *options;
    } known_mounts[] = {
        { "/dev", "devtmpfs", "devtmpfs", "rw,nosuid,relatime" },
        { "/lib", "modules", "modules", "rw,relatime" },
        { "/lib64", "modules", "modules", "rw,relatime" },
        { "/ext", "/dev/ext", "ext4", "rw,relatime" },
        { "/data", "/dev/data", "ext4", "rw,relatime" },
        { "/sata", "/dev/sata", "ext4", "ro,relatime" },
        { "/tmp", "tmpfs", "tmpfs", "rw,nosuid,nodev,relatime" },
        { "/sys", "sysfs", "sysfs", "rw,nosuid,nodev,noexec,relatime" },
    };
    linux_proc_puts(builder, "rootfs / vfat rw,relatime 0 0\n");
    linux_proc_puts(builder, "proc /proc proc rw,nosuid,nodev,noexec,relatime 0 0\n");
    for (uint32_t i = 0;
         i < (uint32_t)(sizeof(known_mounts) / sizeof(known_mounts[0]));
         ++i) {
        if (!vfs_is_mount_point(known_mounts[i].path)) continue;
        linux_proc_puts(builder, known_mounts[i].device);
        linux_proc_putc(builder, ' ');
        linux_proc_puts(builder, known_mounts[i].path);
        linux_proc_putc(builder, ' ');
        linux_proc_puts(builder, known_mounts[i].type);
        linux_proc_putc(builder, ' ');
        linux_proc_puts(builder, known_mounts[i].options);
        linux_proc_puts(builder, " 0 0\n");
    }
}

static int linux_proc_create_text_file(const char *data, size_t length,
                                       vfs_file_t **out_file) {
    if (!out_file) return -LINUX_EINVAL;
    *out_file = 0;
    uint64_t vfs_flags = linux_vfs_lock_acquire();
    vfs_file_t *file = 0;
    int rc = vfs_create_memfd(VFS_OPEN_READ | VFS_OPEN_WRITE, &file);
    if (rc != 0) {
        rc = -LINUX_ENOMEM;
    } else {
        size_t written = 0;
        if (vfs_write(file, data, length, &written) != 0 ||
            written != length)
            rc = -LINUX_ENOMEM;
    }
    if (rc == 0 && vfs_seek(file, 0) != 0) rc = -LINUX_ENOMEM;
    if (rc != 0 && file) {
        (void)vfs_close(file);
        file = 0;
    }
    linux_vfs_lock_release(vfs_flags);
    if (rc != 0) return rc;
    *out_file = file;
    return 0;
}

static int linux_proc_open_exec(thread_t *thread,
                                const linux_proc_path_t *path,
                                vfs_file_t **out_file) {
    char exec_path[4096];
    int rc = linux_proc_copy_exec_path(thread, path, exec_path);
    if (rc != 0) return rc;
    if (!linux_vfs_path_allowed(thread->linux_process, exec_path))
        return -LINUX_EACCES;
    uint64_t vfs_flags = linux_vfs_lock_acquire();
    vfs_file_t *file = 0;
    rc = vfs_open(exec_path, VFS_OPEN_READ, &file);
    linux_vfs_lock_release(vfs_flags);
    if (rc != 0 || !file) return -LINUX_ENOENT;
    *out_file = file;
    return 0;
}

static int linux_proc_stat_path(thread_t *thread, const char *path,
                                int follow, vfs_node_info_t *info) {
    linux_proc_path_t proc;
    if (!thread || !thread->linux_process || !path || !info) return 0;
    if (!linux_proc_parse_path(thread, path, &proc)) return 0;
    if (proc.kind == LINUX_PROC_EXE) {
        char exec_path[4096];
        int rc = linux_proc_copy_exec_path(thread, &proc, exec_path);
        if (rc != 0) return rc;
        if (!follow) {
            linux_proc_fill_node_info(&proc, 1, strlen(exec_path), info);
            return 1;
        }
        if (!linux_vfs_path_allowed(thread->linux_process, exec_path))
            return -LINUX_EACCES;
        uint64_t vfs_flags = linux_vfs_lock_acquire();
        rc = vfs_stat(exec_path, info);
        linux_vfs_lock_release(vfs_flags);
        return rc == 0 ? 1 : -LINUX_ENOENT;
    }
    if (linux_proc_kind_needs_target(proc.kind)) {
        linux_proc_snapshot_t snapshot;
        int rc = linux_proc_snapshot_target(thread, &proc, &snapshot);
        if (rc != 0) return -LINUX_ENOENT;
    }
    linux_proc_fill_node_info(&proc, 0, 0, info);
    return 1;
}

static int linux_proc_access_path(thread_t *thread, const char *path,
                                  uint64_t mode) {
    if (!thread || !thread->linux_process || !path) return 0;
    if ((mode & 2U) &&
        !(thread->linux_process->vfs_rights & THREAD_LINUX_VFS_WRITE))
        return -LINUX_EACCES;
    vfs_node_info_t info;
    int rc = linux_proc_stat_path(thread, path, 1, &info);
    if (rc == 0) return 0;
    if (rc < 0) return rc;
    if ((mode & 2U) && !(info.mode & 0222U)) return -LINUX_EACCES;
    if ((mode & 1U) && !(info.mode & 0111U)) return -LINUX_EACCES;
    return 1;
}

static int linux_proc_open_path(thread_t *thread, const linux_proc_path_t *path,
                                uint64_t flags, vfs_file_t **out_file) {
    if (!thread || !thread->linux_process || !path || !out_file)
        return -LINUX_EINVAL;
    *out_file = 0;
    if (path->kind == LINUX_PROC_EXE) {
        if (flags & LINUX_X86_64_O_NOFOLLOW) return -LINUX_ELOOP;
        return linux_proc_open_exec(thread, path, out_file);
    }
    if (linux_proc_kind_is_directory(path->kind)) return -LINUX_EACCES;
    if (path->kind == LINUX_PROC_MAPS)
        return linux_proc_maps_open(thread, out_file);

    char *text = kmalloc(LINUX_PROC_BUFFER_BYTES);
    if (!text) return -LINUX_ENOMEM;
    linux_proc_builder_t builder = {
        .data = text,
        .capacity = LINUX_PROC_BUFFER_BYTES,
        .length = 0,
        .overflow = 0,
    };
    linux_proc_snapshot_t snapshot;
    int rc = 0;
    switch (path->kind) {
    case LINUX_PROC_STAT:
        rc = linux_proc_snapshot_target(thread, path, &snapshot);
        if (rc == 0)
            linux_proc_format_stat(&builder, &snapshot, path->thread_scoped);
        break;
    case LINUX_PROC_STATUS:
        rc = linux_proc_snapshot_target(thread, path, &snapshot);
        if (rc == 0)
            linux_proc_format_status(&builder, &snapshot);
        break;
    case LINUX_PROC_MOUNTS:
        linux_proc_format_mounts(&builder);
        break;
    case LINUX_PROC_CPUINFO:
        linux_proc_format_cpuinfo(&builder);
        break;
    case LINUX_PROC_SYS_STAT:
        linux_proc_format_sys_stat(&builder);
        break;
    case LINUX_PROC_UPTIME:
        linux_proc_format_uptime(&builder);
        break;
    case LINUX_PROC_MEMINFO:
        linux_proc_format_meminfo(&builder);
        break;
    default:
        rc = -LINUX_EINVAL;
        break;
    }
    if (rc == -LINUX_ESRCH) rc = -LINUX_ENOENT;
    if (rc == 0 && builder.overflow) rc = -LINUX_ENOMEM;
    if (rc == 0)
        rc = linux_proc_create_text_file(builder.data, builder.length, out_file);
    kfree(text);
    return rc;
}

static uint64_t linux_x86_64_readlink(thread_t *thread, uint64_t dirfd,
                                      uint64_t path_address,
                                      uint64_t buffer_address, uint64_t size) {
    if (!thread || !thread->linux_process) return (uint64_t)(int64_t)-LINUX_EINVAL;
    if (!size) return (uint64_t)(int64_t)-LINUX_EINVAL;
    if (!(thread->linux_process->vfs_rights & THREAD_LINUX_VFS_READ))
        return (uint64_t)(int64_t)-LINUX_EACCES;
    char path[4096];
    int rc = linux_copy_path_at_flags(thread, dirfd, path_address, 0, path);
    if (rc != 0) return (uint64_t)(int64_t)rc;
    linux_proc_path_t proc;
    if (linux_proc_parse_path(thread, path, &proc)) {
        if (proc.kind == LINUX_PROC_EXE) {
            char target[4096];
            rc = linux_proc_copy_exec_path(thread, &proc, target);
            if (rc != 0) return (uint64_t)(int64_t)rc;
            size_t length = strlen(target);
            size_t copy = length < (size_t)size ? length : (size_t)size;
            if (copy && !user_range(thread, buffer_address, copy, 1))
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            if (copy && copy_to_user(thread, buffer_address, target, copy) != 0)
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            return (uint64_t)copy;
        }
        if (linux_proc_kind_needs_target(proc.kind)) {
            linux_proc_snapshot_t snapshot;
            rc = linux_proc_snapshot_target(thread, &proc, &snapshot);
            if (rc != 0) return (uint64_t)(int64_t)-LINUX_ENOENT;
        }
        return (uint64_t)(int64_t)-LINUX_EINVAL;
    }
    char *target = kmalloc(4096);
    if (!target) return (uint64_t)(int64_t)-LINUX_ENOMEM;
    size_t length = 0;
    uint64_t vfs_flags = linux_vfs_lock_acquire();
    int read_rc = vfs_readlink(path, target, 4096, &length);
    linux_vfs_lock_release(vfs_flags);
    if (read_rc != 0) {
        vfs_node_info_t info;
        vfs_flags = linux_vfs_lock_acquire();
        int stat_rc = vfs_stat(path, &info);
        linux_vfs_lock_release(vfs_flags);
        kfree(target);
        return (uint64_t)(int64_t)(stat_rc == 0
                                       ? -LINUX_EINVAL : -LINUX_ENOENT);
    }
    size_t copy = length < (size_t)size ? length : (size_t)size;
    int copy_rc = 0;
    if (copy && !user_range(thread, buffer_address, copy, 1))
        copy_rc = -LINUX_EFAULT;
    else if (copy && copy_to_user(thread, buffer_address, target, copy) != 0)
        copy_rc = -LINUX_EFAULT;
    kfree(target);
    return copy_rc != 0 ? (uint64_t)(int64_t)copy_rc : (uint64_t)copy;
}

static int linux_wait_requested_pid(int64_t requested, uint64_t child_pid) {
    /* Process-group waits are approximated as "any child" until setpgid /
     * process groups exist; pid > 0 and -1 are exact. */
    if (requested > 0) return (uint64_t)requested == child_pid;
    return requested == -1 || requested == 0 || requested < -1;
}

static uint64_t linux_x86_64_wait4(thread_t *t, uint64_t a1, uint64_t a2,
                                   uint64_t a3, uint64_t a4) {
    if (!t || !t->linux_process) return (uint64_t)(int64_t)-LINUX_EINVAL;
    int64_t requested = (int64_t)a1;
    const uint64_t supported = 1U | 2U | 8U | 0x20000000U |
                               0x40000000U | 0x80000000U;
    if (requested < INT32_MIN || requested > INT32_MAX ||
        (a3 & ~supported))
        return (uint64_t)(int64_t)-LINUX_EINVAL;
    if (a2 && !user_range(t, a2, sizeof(int32_t), 1))
        return (uint64_t)(int64_t)-LINUX_EFAULT;
    if (a4 && !user_range(t, a4, LINUX_WAIT_RUSAGE_BYTES, 1))
        return (uint64_t)(int64_t)-LINUX_EFAULT;
    int nohang = (a3 & LINUX_WAIT_WNOHANG) != 0;
    uint64_t parent_tgid = linux_x86_64_tgid(t);
    for (;;) {
        linux_child_orphan_dead_parents();
        uint64_t child_pid = 0;
        uint32_t wait_status = 0;
        int exited = 0, found = 0;
        uint64_t flags = spin_lock_irqsave(&linux_child_lock);
        for (uint32_t i = 0; i < LINUX_CHILD_TRACK_LIMIT; ++i) {
            linux_child_record_t *record = &linux_child_records[i];
            if (!record->used || record->ppid != parent_tgid ||
                !linux_wait_requested_pid(requested, record->pid))
                continue;
            child_pid = record->pid;
            wait_status = record->wait_status;
            exited = record->exited != 0;
            found = 1;
            break;
        }
        spin_unlock_irqrestore(&linux_child_lock, flags);
        if (!found) return (uint64_t)(int64_t)-LINUX_ECHILD;
        if (!exited && linux_group_alive(child_pid)) {
            if (nohang) return 0;
            sched_sleep_ticks(1);
            continue;
        }
        if (!exited) {
            /* The group died without a recorded exit syscall (for example a
             * user fault): report SIGSEGV rather than hanging the parent. */
            wait_status = (uint32_t)linux_wait_signal_status(11);
            linux_child_mark_exited(child_pid, (int)wait_status);
            linux_child_detach_children(child_pid);
        } else if (linux_group_alive(child_pid)) {
            /* exit_group has been requested but a CPU is still switching the
             * last threads out; do not report the child as reaped yet. */
            if (nohang) return 0;
            sched_sleep_ticks(1);
            continue;
        }
        int32_t status = (int32_t)wait_status;
        if (a2 && copy_to_user(t, a2, &status, sizeof(status)) != 0)
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        if (a4) {
            uint8_t zero_rusage[LINUX_WAIT_RUSAGE_BYTES] = {0};
            if (copy_to_user(t, a4, zero_rusage, sizeof(zero_rusage)) != 0)
                return (uint64_t)(int64_t)-LINUX_EFAULT;
        }
        linux_child_detach_children(child_pid);
        linux_child_remove(child_pid);
        return child_pid;
    }
}

static uint64_t linux_x86_64_clone(thread_t *t, uint64_t flags,
                                  uint64_t child_stack, uint64_t parent_tid,
                                  uint64_t child_tid, uint64_t tls,
                                  const thread_x86_64_syscall_frame_t *raw) {
    if (!(flags & LINUX_X86_64_CLONE_THREAD)) {
        if (flags & (LINUX_X86_64_CLONE_VM | LINUX_X86_64_CLONE_VFORK))
            return linux_x86_64_vfork(t, flags, child_stack, parent_tid,
                                      child_tid, tls, raw);
        return linux_x86_64_fork(t, flags, child_stack, parent_tid,
                                 child_tid, tls, raw);
    }
    const uint64_t required = LINUX_X86_64_CLONE_VM |
        LINUX_X86_64_CLONE_FS | LINUX_X86_64_CLONE_FILES |
        LINUX_X86_64_CLONE_SIGHAND | LINUX_X86_64_CLONE_THREAD;
    const uint64_t optional = LINUX_X86_64_CLONE_SYSVSEM |
        LINUX_X86_64_CLONE_SETTLS | LINUX_X86_64_CLONE_PARENT_SETTID |
        LINUX_X86_64_CLONE_CHILD_CLEARTID |
        LINUX_X86_64_CLONE_CHILD_SETTID;
    const uint64_t allowed = required | optional;
    if (!raw || (flags & required) != required || (flags & ~allowed) ||
        !child_stack || (child_stack & 15U) != 0 ||
        child_stack >= 0x0000800000000000ULL ||
        ((flags & (LINUX_X86_64_CLONE_CHILD_CLEARTID |
                   LINUX_X86_64_CLONE_CHILD_SETTID)) && !child_tid) ||
        ((flags & LINUX_X86_64_CLONE_SETTLS) &&
         tls >= 0x0000800000000000ULL))
        return (uint64_t)(int64_t)-LINUX_EINVAL;
    if ((flags & LINUX_X86_64_CLONE_PARENT_SETTID) &&
        ((parent_tid & 3U) || !user_range(t, parent_tid, sizeof(uint32_t), 1)))
        return (uint64_t)(int64_t)-LINUX_EFAULT;
    if ((flags & (LINUX_X86_64_CLONE_CHILD_CLEARTID |
                  LINUX_X86_64_CLONE_CHILD_SETTID)) &&
        ((child_tid & 3U) || !user_range(t, child_tid, sizeof(uint32_t), 1)))
        return (uint64_t)(int64_t)-LINUX_EFAULT;
    if (!user_range(t, child_stack - 1, 1, 1))
        return (uint64_t)(int64_t)-LINUX_EFAULT;

    /* syscall_entry.S saves this fixed frame before calling C. */
    thread_linux_clone_context_t context = {
        .rbx = raw->rbx, .rbp = raw->rbp,
        .r12 = raw->r12, .r13 = raw->r13,
        .r14 = raw->r14, .r15 = raw->r15,
        .rdi = raw->rdi, .rsi = raw->rsi, .rdx = raw->rdx,
        .r10 = raw->r10, .r8 = raw->r8, .r9 = raw->r9,
        .rip = raw->rcx, .rsp = child_stack, .rflags = raw->r11,
    };
    uint64_t new_fs_base = (flags & LINUX_X86_64_CLONE_SETTLS)
        ? tls : t->fs_base;
    /* CLONE_THREAD is called with linux_process->lock held (the x86-64
     * wrapper holds it for clone(2), and clone3 takes it explicitly). The
     * scheduler lock must preserve that caller's IRQ state: sched_unlock()
     * intentionally enables interrupts and would otherwise let a timer
     * preempt this thread while it still owns the process lock. */
    uint64_t sched_flags = sched_lock_irqsave();
    thread_t *child = thread_create_linux_clone_locked(
        t, &context, child_stack, new_fs_base);
    if (!child) {
        sched_unlock_irqrestore(sched_flags);
        return (uint64_t)(int64_t)-LINUX_EAGAIN;
    }
    uint32_t tid = (uint32_t)child->id;
    int tid_copy_failed = 0;
    if ((flags & LINUX_X86_64_CLONE_PARENT_SETTID) &&
        copy_to_user_sched_locked(t, parent_tid, &tid, sizeof(tid)) != 0)
        tid_copy_failed = 1;
    if (!tid_copy_failed && (flags & LINUX_X86_64_CLONE_CHILD_SETTID) &&
        copy_to_user_sched_locked(t, child_tid, &tid, sizeof(tid)) != 0)
        tid_copy_failed = 1;
    if (tid_copy_failed) {
        (void)sched_kill_user_thread_locked(child->id);
        sched_unlock_irqrestore(sched_flags);
        return (uint64_t)(int64_t)-LINUX_EFAULT;
    }
    if (flags & LINUX_X86_64_CLONE_CHILD_CLEARTID)
        child->linux_clear_tid_address = child_tid;
    child->linux_signal_mask = t->linux_signal_mask;
    child->state = THREAD_READY;
    sched_unlock_irqrestore(sched_flags);
    return tid;
}

/* Linux clone3 argument layout (Linux 6.8 x86-64, size 88). */
typedef struct {
    uint64_t flags;
    uint64_t pidfd;
    uint64_t child_tid;
    uint64_t parent_tid;
    uint64_t exit_signal;
    uint64_t stack;
    uint64_t stack_size;
    uint64_t tls;
    uint64_t set_tid;
    uint64_t set_tid_size;
    uint64_t cgroup;
} linux_x86_64_clone_args_t;
_Static_assert(sizeof(linux_x86_64_clone_args_t) == 88,
               "Linux x86-64 clone_args layout must be 88 bytes");

/* Diagnostic-only clone3 tracing for the stalled Krita GUI.  The sampler
 * cannot use user_rip to decide whether a thread is inside clone3: user_rip
 * is only refreshed on exec/signal, so every clone3-created child keeps the
 * post-syscall RIP it was created with.  These entry/exit records (and the
 * per-thread debug_in_syscall fields filled by the syscall wrapper) instead
 * show whether clone3 returns and how long it took.  Logging is rate limited
 * so a user-space retry loop cannot flood the serial console. */
static volatile uint64_t linux_krita_clone3_calls;

static uint64_t linux_krita_clone3_trace_begin(
    thread_t *t, uint64_t flags, uint64_t stack, uint64_t stack_size,
    uint64_t parent_tid, uint64_t child_tid, uint64_t tls,
    const thread_x86_64_syscall_frame_t *raw) {
    if (!linux_debug_krita(t)) return 0;
    uint64_t seq = __atomic_add_fetch(&linux_krita_clone3_calls, 1U,
                                      __ATOMIC_RELAXED);
    /* Log the first 1024 calls in full, then one call in 512. */
    if (seq > 1024U && (seq & 511U) != 0U) return 0;
    uint64_t caller_return = 0;
    if (t->syscall_rsp)
        (void)copy_from_user(t, t->syscall_rsp, &caller_return,
                             sizeof(caller_return));
    kprintf("KRITA-CLONE3 enter seq=%lu tid=%lu flags=%lx stack=%lx "
            "size=%lx ptid=%lx ctid=%lx tls=%lx rip=%lx rsp=%lx ret=%lx "
            "comm=%s ticks=%lu\n",
            seq, t->id, flags, stack, stack_size, parent_tid, child_tid, tls,
            raw ? raw->rcx : 0, t->syscall_rsp, caller_return,
            t->linux_prctl_name_set ? t->linux_prctl_name : t->name,
            apic_ticks());
    return seq;
}

static void linux_krita_clone3_trace_end(thread_t *t, uint64_t seq,
                                         uint64_t result) {
    if (!seq || !linux_debug_krita(t)) return;
    int64_t signed_result = (int64_t)result;
    kprintf("KRITA-CLONE3 exit seq=%lu tid=%lu result=%ld errno=%ld "
            "ticks=%lu\n",
            seq, t->id, signed_result,
            signed_result < 0 ? -signed_result : 0, apic_ticks());
}

static uint64_t linux_x86_64_clone3(
    thread_t *t, uint64_t user_args, uint64_t size,
    const thread_x86_64_syscall_frame_t *raw) {
    if (!t || !raw || !t->linux_process || t->address_space ||
        t->user_compat32 ||
        t->syscall_personality != THREAD_SYSCALL_LINUX_X86_64)
        return (uint64_t)(int64_t)-LINUX_EINVAL;
    if (size < 64 || size > sizeof(linux_x86_64_clone_args_t) || !user_args)
        return (uint64_t)(int64_t)(user_args ? -LINUX_EINVAL : -LINUX_EFAULT);
    linux_x86_64_clone_args_t args;
    memset(&args, 0, sizeof(args));
    if (copy_from_user(t, user_args, &args, (size_t)size) != 0)
        return (uint64_t)(int64_t)-LINUX_EFAULT;
    uint64_t flags = args.flags;
    if (args.set_tid || args.set_tid_size ||
        (flags & (LINUX_X86_64_CLONE_PIDFD | LINUX_X86_64_CLONE_PARENT)))
        return (uint64_t)(int64_t)-LINUX_EINVAL;
    if ((flags & LINUX_X86_64_CLONE_INTO_CGROUP) || args.cgroup)
        return (uint64_t)(int64_t)-LINUX_EOPNOTSUPP;
    if (args.exit_signal > 64)
        return (uint64_t)(int64_t)-LINUX_EINVAL;
    uint64_t child_stack = 0;
    if (args.stack) {
        if (!args.stack_size || args.stack > UINT64_MAX - args.stack_size)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        child_stack = args.stack + args.stack_size;
        if (child_stack >= 0x0000800000000000ULL)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
    } else if (args.stack_size) {
        return (uint64_t)(int64_t)-LINUX_EINVAL;
    }

    uint64_t trace_seq = linux_krita_clone3_trace_begin(
        t, flags, args.stack, args.stack_size, args.parent_tid, args.child_tid,
        args.tls, raw);
    uint64_t result;
    if (flags & LINUX_X86_64_CLONE_THREAD) {
        if (args.exit_signal) {
            result = (uint64_t)(int64_t)-LINUX_EINVAL;
            goto done;
        }
        uint64_t thread_flags = flags & ~LINUX_X86_64_CLONE_CLEAR_SIGHAND;
        if (t->linux_exec_reap_process) {
            linux_retry_exec_reap(t);
            if (t->linux_exec_reap_process) {
                result = (uint64_t)(int64_t)-LINUX_EAGAIN;
                goto done;
            }
        }
        /* clone(2) with CLONE_THREAD runs under the outer process lock. The
         * clone3 syscall is excluded from that outer lock so vfork/fork can
         * block and take locks itself; restore the same protection here. */
        uint64_t lock_flags = spin_lock_irqsave(&t->linux_process->lock);
        result = linux_x86_64_clone(
            t, thread_flags, child_stack, args.parent_tid, args.child_tid,
            args.tls, raw);
        spin_unlock_irqrestore(&t->linux_process->lock, lock_flags);
    } else if (flags & LINUX_X86_64_CLONE_VM) {
        if (!(flags & LINUX_X86_64_CLONE_VFORK)) {
            result = (uint64_t)(int64_t)-LINUX_EINVAL;
            goto done;
        }
        uint64_t vfork_flags = (flags & ~LINUX_X86_64_CLONE_CLEAR_SIGHAND) |
                               (args.exit_signal & 0xffULL);
        result = linux_x86_64_vfork(t, vfork_flags, child_stack,
                                    args.parent_tid, args.child_tid, args.tls,
                                    raw);
    } else if (flags & LINUX_X86_64_CLONE_VFORK) {
        result = (uint64_t)(int64_t)-LINUX_EINVAL;
    } else {
        uint64_t fork_flags = (flags & ~LINUX_X86_64_CLONE_CLEAR_SIGHAND) |
                              (args.exit_signal & 0xffULL);
        result = linux_x86_64_fork(t, fork_flags, child_stack, args.parent_tid,
                                   args.child_tid, args.tls, raw);
    }
done:
    linux_krita_clone3_trace_end(t, trace_seq, result);
    return result;
}

#endif /* x86-only Linux syscall implementation */

#if defined(__aarch64__)
#define LINUX_EBADF 9
#define LINUX_EFAULT 14
#define LINUX_EINVAL 22
#define LINUX_ENOMEM 12
#define LINUX_ENOSYS 38
#endif

static uint64_t linux_socket_fd_table_lock(thread_linux_process_t *process) {
    return spin_lock_irqsave(&process->lock);
}

static void linux_socket_fd_table_unlock(thread_linux_process_t *process,
                                         uint64_t flags) {
    spin_unlock_irqrestore(&process->lock, flags);
}

/* Linux stdio fds 0/1/2 are represented by stdio_open_mask rather than a
 * vfs_file_t. SCM_RIGHTS still has to transfer them (Wine passes its initial
 * stdin/stdout/stderr to wineserver). Open the /dev/console character node so
 * the receiver gets a real, writable console file description. */
static vfs_file_t *linux_socket_console_file(uint32_t fd) {
    uint32_t flags = fd == 0 ? VFS_OPEN_READ : VFS_OPEN_WRITE;
    vfs_file_t *file = NULL;
    uint64_t lock_flags = linux_vfs_lock_acquire();
    int rc = vfs_open("/dev/console", flags, &file);
    linux_vfs_lock_release(lock_flags);
    return rc == 0 ? file : NULL;
}

static int linux_local_socket_rights_from_control(
    thread_t *thread, const uint8_t *control, size_t control_length,
    thread_linux_fd_batch_t **out_batch) {
    int32_t descriptor_numbers[THREAD_LINUX_FD_PASS_LIMIT];
    uint16_t descriptor_count = 0;
    size_t offset = 0;
    if (!thread || !thread->linux_process || !control || !control_length ||
        !out_batch)
        return -LINUX_EINVAL;
    *out_batch = NULL;

    while (offset < control_length) {
        size_t remaining = control_length - offset;
        if (remaining < sizeof(linux_cmsghdr_t)) {
            for (size_t i = 0; i < remaining; ++i)
                if (control[offset + i]) return -LINUX_EINVAL;
            break;
        }
        linux_cmsghdr_t header;
        memcpy(&header, control + offset, sizeof(header));
        if (!header.length) {
            int trailing_zero = 1;
            for (size_t i = offset; i < control_length; ++i)
                if (control[i]) { trailing_zero = 0; break; }
            if (trailing_zero) break;
            return -LINUX_EINVAL;
        }
        if (header.length < LINUX_CMSG_HEADER_SIZE ||
            header.length > remaining)
            return -LINUX_EINVAL;
        if (header.level != LINUX_SOL_SOCKET ||
            header.type != LINUX_SCM_RIGHTS) {
            kprintf("linux SCM_RIGHTS send: unsupported cmsg level=%u type=%u\n",
                    (unsigned)header.level, (unsigned)header.type);
            return -LINUX_EOPNOTSUPP;
        }
        size_t payload_length = (size_t)header.length -
                                LINUX_CMSG_HEADER_SIZE;
        if (!payload_length || payload_length % sizeof(int32_t))
            return -LINUX_EINVAL;
        size_t count = payload_length / sizeof(int32_t);
        if (count > THREAD_LINUX_FD_PASS_LIMIT - descriptor_count)
            return -LINUX_EINVAL;
        memcpy(descriptor_numbers + descriptor_count,
               control + offset + LINUX_CMSG_HEADER_SIZE, payload_length);
        descriptor_count = (uint16_t)(descriptor_count + count);

        size_t next = LINUX_CMSG_ALIGN((size_t)header.length);
        if (next > remaining) {
            if ((size_t)header.length != remaining) return -LINUX_EINVAL;
            offset = control_length;
        } else {
            offset += next;
        }
    }
    if (!descriptor_count) return -LINUX_EINVAL;

    thread_linux_fd_batch_t *batch = kmalloc(sizeof(*batch));
    if (!batch) return -LINUX_ENOMEM;
    memset(batch, 0, sizeof(*batch));
    uint8_t console_needed[THREAD_LINUX_FD_PASS_LIMIT];
    memset(console_needed, 0, sizeof(console_needed));
    uint64_t lock_flags = linux_socket_fd_table_lock(thread->linux_process);
    int error = 0;
    int error_fd = -1;
    int error_kind = 0;
    int error_socket_backend = -1;
    int error_socket_pipe_end = -1;
    for (uint16_t i = 0; i < descriptor_count; ++i) {
        int32_t fd = descriptor_numbers[i];
        /* Console-only stdio has no vfs_file_t yet. Mark it and open
         * /dev/console after releasing the descriptor-table lock. */
        if (fd >= 0 && fd < 3 &&
            !linux_fd_in_use(thread->linux_process, (uint32_t)fd) &&
            (thread->linux_process->stdio_open_mask & (1U << fd))) {
            console_needed[batch->count] = 1;
            batch->open_flags[batch->count] = fd == 0 ? 0U : 1U;
            batch->count++;
            continue;
        }
        if (fd < 0 || fd >= (int32_t)LINUX_FD_LIMIT ||
            !linux_fd_in_use(thread->linux_process, (uint32_t)fd)) {
            error = -LINUX_EBADF;
            break;
        }
        vfs_file_t *file = thread->linux_process->fds[fd];
        vfs_dir_t *directory = thread->linux_process->dir_fds[fd];
        if (file) {
            if (vfs_file_retain(file) != 0) {
                error = -LINUX_EIO;
                break;
            }
            batch->files[batch->count] = file;
        } else if (directory) {
            /* Wine's process startup forwards a directory fd alongside
             * stdio and socketpair ends. Directory descriptors are
             * reference-counted vfs_dir handles just like files. */
            if (vfs_dir_retain(directory) != 0) {
                error = -LINUX_EIO;
                break;
            }
            batch->dirs[batch->count] = directory;
        } else {
            thread_linux_socket_t *pipe = thread->linux_process->sockets[fd];
            /* Local AF_UNIX sockets (including pipes and the connected
             * socketpair end Wine passes when creating a process) are
             * transferable file descriptions. lwIP sockets, epoll and
             * eventfd objects are not part of this slice. */
            if (!pipe || pipe->backend != LINUX_LOCAL_SOCKET_BACKEND) {
                error_fd = fd;
                error_kind = pipe ? 2 :
                             thread->linux_process->epolls[fd] ? 3 :
                             thread->linux_process->eventfds[fd] ? 4 : 5;
                error_socket_backend = pipe ? (int)pipe->backend : -1;
                error_socket_pipe_end = pipe ? (int)pipe->local_pipe_end : -1;
                error = -LINUX_EOPNOTSUPP;
                break;
            }
            if (linux_socket_reference_add(pipe) != 0) {
                error = -LINUX_EIO;
                break;
            }
            batch->pipes[batch->count] = pipe;
        }
        batch->open_flags[batch->count] =
            thread->linux_process->fd_open_flags[fd];
        batch->count++;
    }
    linux_socket_fd_table_unlock(thread->linux_process, lock_flags);
    if (error == -LINUX_EOPNOTSUPP && error_fd >= 0)
        kprintf("linux SCM_RIGHTS send: unsupported fd=%d kind=%d "
                "socket_backend=%d pipe_end=%d\n",
                error_fd, error_kind, error_socket_backend,
                error_socket_pipe_end);
    if (!error) {
        for (uint16_t i = 0; i < batch->count; ++i) {
            if (!console_needed[i]) continue;
            vfs_file_t *console = linux_socket_console_file(
                (uint32_t)descriptor_numbers[i]);
            if (!console) {
                error = -LINUX_ENODEV;
                break;
            }
            batch->files[i] = console;
        }
    }
    if (error) {
        linux_local_fd_batches_release(batch);
        return error;
    }
    *out_batch = batch;
    return 0;
}

static void linux_socket_rights_close_installed(
    thread_t *thread, const uint32_t *fds, vfs_file_t *const *files,
    vfs_dir_t *const *dirs, thread_linux_socket_t *const *pipes,
    uint32_t count) {
    uint32_t close_count = 0;
    vfs_file_t *close_files[LINUX_SCM_MAX_FD];
    vfs_dir_t *close_dirs[LINUX_SCM_MAX_FD];
    thread_linux_socket_t *close_pipes[LINUX_SCM_MAX_FD];
    if (count > LINUX_SCM_MAX_FD) kpanic("Linux SCM_RIGHTS count overflow");
    uint64_t lock_flags = linux_socket_fd_table_lock(thread->linux_process);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t fd = fds[i];
        if (fd >= 3 && fd < LINUX_FD_LIMIT &&
            ((files[i] && thread->linux_process->fds[fd] == files[i]) ||
             (dirs[i] && thread->linux_process->dir_fds[fd] == dirs[i]) ||
             (pipes[i] && thread->linux_process->sockets[fd] == pipes[i]))) {
            thread->linux_process->fds[fd] = NULL;
            thread->linux_process->dir_fds[fd] = NULL;
            thread->linux_process->sockets[fd] = NULL;
            thread->linux_process->fd_open_flags[fd] = 0;
            thread->linux_process->fd_flags[fd] = 0;
            close_files[close_count] = files[i];
            close_dirs[close_count] = dirs[i];
            close_pipes[close_count++] = pipes[i];
        }
    }
    linux_socket_fd_table_unlock(thread->linux_process, lock_flags);
    for (uint32_t i = 0; i < close_count; ++i) {
        if (close_pipes[i]) {
            linux_pipe_reference_release(close_pipes[i]);
            continue;
        }
        uint64_t vfs_flags = linux_vfs_lock_acquire();
        if (close_files[i]) (void)vfs_close(close_files[i]);
        if (close_dirs[i]) (void)vfs_closedir(close_dirs[i]);
        linux_vfs_lock_release(vfs_flags);
    }
}

/* Linux and lwIP use different sockaddr_in layouts: lwIP has an SA_LEN byte
 * before the family. Message-name buffers must also be sized for the Linux
 * ABI, not lwIP's 16-byte sockaddr_storage (IPv6 is disabled here). */
typedef struct {
    uint16_t family;
    uint16_t port;
    uint32_t address;
    uint8_t zero[8];
} linux_socket_sockaddr_in_t;

static int linux_socket_name_to_lwip(const uint8_t *input, uint32_t length,
                                     struct sockaddr_in *output) {
    if (!input || !output || length < sizeof(linux_socket_sockaddr_in_t))
        return -LINUX_EINVAL;
    uint16_t family;
    memcpy(&family, input, sizeof(family));
    if (family != AF_INET) return -97;
    memset(output, 0, sizeof(*output));
    output->sin_len = sizeof(*output);
    output->sin_family = AF_INET;
    memcpy(&output->sin_port, input + 2, sizeof(output->sin_port));
    memcpy(&output->sin_addr, input + 4, sizeof(output->sin_addr));
    return 0;
}

static int linux_socket_name_from_lwip(const struct sockaddr_storage *input,
                                       socklen_t length,
                                       linux_socket_sockaddr_in_t *output) {
    if (!input || !output || length < sizeof(struct sockaddr_in))
        return -LINUX_EIO;
    const struct sockaddr_in *ipv4 =
        (const struct sockaddr_in *)(const void *)input;
    if (ipv4->sin_family != AF_INET)
        return -97;
    memset(output, 0, sizeof(*output));
    output->family = AF_INET;
    memcpy(&output->port, &ipv4->sin_port, sizeof(output->port));
    memcpy(&output->address, &ipv4->sin_addr, sizeof(output->address));
    return 0;
}

static uint64_t linux_socket_message(thread_t *t, uint64_t fd,
                                     uint64_t user_header,
                                     uint64_t message_flags,
                                     int receiving) {
#if defined(__aarch64__)
    linux_aarch64_msghdr_t header;
    linux_aarch64_iovec_t vectors[LINUX_MSG_IOV_MAX];
#else
    linux_x86_64_msghdr_t header;
    linux_x86_64_iovec_t vectors[LINUX_MSG_IOV_MAX];
#endif
    uint64_t supported_flags = LINUX_MSG_DONTWAIT | LINUX_MSG_NOSIGNAL;
    if (receiving) supported_flags |= LINUX_MSG_CMSG_CLOEXEC;
    if (message_flags & ~supported_flags)
        return (uint64_t)(int64_t)-LINUX_ENOSYS;
    if (copy_from_user(t, user_header, &header, sizeof(header)) != 0)
        return (uint64_t)(int64_t)-LINUX_EFAULT;
    if (header.control_length > 4096)
        return (uint64_t)(int64_t)-LINUX_EINVAL;
    if (header.control_length &&
        (!header.control ||
         !user_range(t, header.control, header.control_length, receiving)))
        return (uint64_t)(int64_t)-LINUX_EFAULT;
    if (header.iov_length > LINUX_MSG_IOV_MAX ||
        header.iov_length > UINT64_MAX / sizeof(vectors[0]))
        return (uint64_t)(int64_t)-LINUX_EINVAL;
    uint64_t vector_bytes = header.iov_length * sizeof(vectors[0]);
    if ((vector_bytes &&
         (header.iov > UINT64_MAX - vector_bytes ||
          !user_range(t, header.iov, vector_bytes, 0) ||
          copy_from_user(t, header.iov, vectors, vector_bytes) != 0)) ||
        header.name_length > 128 ||
        (header.name && header.name_length < sizeof(struct sockaddr)))
        return (uint64_t)(int64_t)-LINUX_EFAULT;
    uint64_t total_length = 0;
    for (uint64_t i = 0; i < header.iov_length; ++i) {
        if (vectors[i].base > UINT64_MAX - vectors[i].length ||
            vectors[i].length > LINUX_FILE_IO_MAX - total_length ||
            (vectors[i].length &&
             !user_range(t, vectors[i].base, vectors[i].length, receiving)))
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        total_length += vectors[i].length;
    }
    if (header.name &&
        !user_range(t, header.name, header.name_length, receiving))
        return (uint64_t)(int64_t)-LINUX_EFAULT;
    uint8_t *send_control = NULL;
    thread_linux_fd_batch_t *send_rights = NULL;
    thread_linux_fd_batch_t *received_rights = NULL;
    if (!receiving && header.control_length) {
        send_control = kmalloc((size_t)header.control_length);
        if (!send_control)
            return (uint64_t)(int64_t)-LINUX_ENOMEM;
        if (copy_from_user(t, header.control, send_control,
                           header.control_length) != 0) {
            kfree(send_control);
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        }
    }
    uint8_t *buffer = total_length ? kmalloc((size_t)total_length) : NULL;
    if (total_length && !buffer) {
        if (send_control) kfree(send_control);
        return (uint64_t)(int64_t)-LINUX_ENOMEM;
    }
    if (!receiving) {
        uint64_t offset = 0;
        for (uint64_t i = 0; i < header.iov_length; ++i) {
            if (vectors[i].length &&
                copy_from_user(t, vectors[i].base, buffer + offset,
                               vectors[i].length) != 0) {
                kfree(buffer);
                if (send_control) kfree(send_control);
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            }
            offset += vectors[i].length;
        }
    }
    struct sockaddr_storage address;
    struct sockaddr_in destination;
    uint8_t raw_name[128];
    socklen_t address_length = 0;
    struct sockaddr *address_pointer = NULL;
    memset(&address, 0, sizeof(address));
    if (header.name && header.name_length) {
        if (!receiving) {
            if (header.name_length > sizeof(raw_name) ||
                copy_from_user(t, header.name, raw_name,
                               header.name_length) != 0) {
                kfree(buffer);
                if (send_control) kfree(send_control);
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            }
            int address_rc = linux_socket_name_to_lwip(
                raw_name, (uint32_t)header.name_length, &destination);
            if (address_rc != 0) {
                kfree(buffer);
                if (send_control) kfree(send_control);
                return (uint64_t)(int64_t)address_rc;
            }
            address_pointer = (struct sockaddr *)&destination;
            address_length = sizeof(destination);
        } else {
            address_pointer = (struct sockaddr *)&address;
            address_length = sizeof(address);
        }
    }
#if defined(__aarch64__)
    thread_linux_socket_t *socket = linux_aarch64_socket_acquire(t, fd);
#else
    thread_linux_socket_t *socket = linux_socket_acquire(t, fd);
#endif
    if (!socket) {
        kfree(buffer);
        if (send_control) kfree(send_control);
        return (uint64_t)(int64_t)-LINUX_EBADF;
    }
    if (socket->local_pipe_end) {
#if defined(__aarch64__)
        linux_aarch64_socket_release(t->linux_process, socket);
#else
        linux_socket_release(socket, 1);
#endif
        kfree(buffer);
        if (send_control) kfree(send_control);
        return (uint64_t)(int64_t)-LINUX_ENOTSOCK;
    }
    ssize_t result;
    int error = 0;
    if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND) {
        if (address_pointer) {
            result = -LINUX_EOPNOTSUPP;
        } else if (!receiving && header.control_length) {
            int rc = linux_local_socket_rights_from_control(
                t, send_control, (size_t)header.control_length, &send_rights);
            if (rc != 0) {
                result = rc;
            } else if (!total_length) {
                result = -LINUX_EINVAL;
            } else {
                result = linux_local_socket_write_rights(
                    socket, buffer, (size_t)total_length,
                    (message_flags & LINUX_MSG_DONTWAIT) != 0,
                    send_rights);
                if (result >= 0) send_rights = NULL;
            }
        } else {
            if (receiving) {
                result = (ssize_t)linux_local_socket_read_flags(
                    socket, buffer, (size_t)total_length,
                    (message_flags & LINUX_MSG_DONTWAIT) != 0,
                    &received_rights);
            } else {
                result = (ssize_t)linux_local_socket_write_flags(
                    socket, buffer, (size_t)total_length,
                    (message_flags & LINUX_MSG_DONTWAIT) != 0);
            }
        }
        if (result < 0) error = (int)-result;
    } else if (!receiving && header.name &&
               !(t->linux_process->network_rights &
                 THREAD_LINUX_NETWORK_CONNECT)) {
        result = -LINUX_ERRNO_EACCES;
        error = LINUX_ERRNO_EACCES;
    } else if (header.control_length) {
        result = -LINUX_EOPNOTSUPP;
        error = LINUX_EOPNOTSUPP;
    } else {
        result = receiving
            ? lwip_recvfrom(socket->lwip_fd, buffer, (size_t)total_length, 0,
                            address_pointer,
                            address_pointer ? &address_length : NULL)
            : lwip_sendto(socket->lwip_fd, buffer, (size_t)total_length, 0,
                          address_pointer,
                          address_pointer ? address_length : 0);
        if (result < 0) {
#if defined(__aarch64__)
            error = *lwip_errno_location();
            if (error <= 0) error = LINUX_EIO;
#else
            error = linux_socket_errno();
#endif
        }
    }
#if defined(__aarch64__)
    linux_aarch64_socket_release(t->linux_process, socket);
#else
    linux_socket_release(socket, 1);
#endif
    if (result < 0) {
        if (send_rights) linux_local_fd_batches_release(send_rights);
        if (received_rights) linux_local_fd_batches_release(received_rights);
        if (send_control) kfree(send_control);
        kfree(buffer);
        return (uint64_t)(int64_t)-error;
    }
    if (send_rights) linux_local_fd_batches_release(send_rights);
    if (send_control) kfree(send_control);
    if (receiving) {
        uint64_t remaining = (uint64_t)result;
        uint64_t offset = 0;
        for (uint64_t i = 0; i < header.iov_length && remaining; ++i) {
            uint64_t amount = vectors[i].length < remaining
                ? vectors[i].length : remaining;
            if (amount && copy_to_user(t, vectors[i].base, buffer + offset,
                                       amount) != 0) {
                if (received_rights)
                    linux_local_fd_batches_release(received_rights);
                kfree(buffer);
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            }
            offset += amount;
            remaining -= amount;
        }
        if (header.name && address_pointer) {
            linux_socket_sockaddr_in_t linux_address;
            int address_rc = linux_socket_name_from_lwip(
                &address, address_length, &linux_address);
            if (address_rc != 0) {
                if (received_rights)
                    linux_local_fd_batches_release(received_rights);
                kfree(buffer);
                return (uint64_t)(int64_t)address_rc;
            }
            uint32_t copy_length = header.name_length < sizeof(linux_address)
                ? (uint32_t)header.name_length
                : (uint32_t)sizeof(linux_address);
            if (copy_length &&
                copy_to_user(t, header.name, &linux_address,
                             copy_length) != 0) {
                if (received_rights)
                    linux_local_fd_batches_release(received_rights);
                kfree(buffer);
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            }
            header.name_length = sizeof(linux_address);
        }
        uint32_t received_fds[LINUX_SCM_MAX_FD];
        vfs_file_t *received_files[LINUX_SCM_MAX_FD];
        vfs_dir_t *received_dirs[LINUX_SCM_MAX_FD];
        thread_linux_socket_t *received_pipes[LINUX_SCM_MAX_FD];
        uint32_t received_count = 0;
        uint64_t control_capacity = header.control_length;
        uint8_t control_out[LINUX_CMSG_ALIGN(
            LINUX_CMSG_HEADER_SIZE +
            LINUX_SCM_MAX_FD * sizeof(int32_t)) +
            LINUX_CMSG_ALIGN(LINUX_CMSG_HEADER_SIZE + 12U)];
        memset(control_out, 0, sizeof(control_out));
        uint32_t max_control_fds = 0;
        while (max_control_fds < LINUX_SCM_MAX_FD &&
               LINUX_CMSG_HEADER_SIZE +
                   (max_control_fds + 1U) * sizeof(int32_t) <=
                   control_capacity)
            max_control_fds++;
        int control_truncated = 0;
        if (received_rights) {
            uint64_t lock_flags =
                linux_socket_fd_table_lock(t->linux_process);
            for (thread_linux_fd_batch_t *batch = received_rights;
                 batch; batch = batch->next) {
                for (uint16_t i = 0; i < batch->count; ++i) {
                    vfs_file_t *file = batch->files[i];
                    vfs_dir_t *directory = batch->dirs[i];
                    thread_linux_socket_t *pipe = batch->pipes[i];
                    if (!file && !directory && !pipe) continue;
                    uint32_t target;
                    for (target = 3; target < LINUX_FD_LIMIT; ++target)
                        if (!linux_fd_in_use(t->linux_process, target))
                            break;
                    if (target == LINUX_FD_LIMIT ||
                        received_count >= max_control_fds) {
                        control_truncated = 1;
                        continue;
                    }
                    t->linux_process->fds[target] = file;
                    t->linux_process->dir_fds[target] = directory;
                    t->linux_process->sockets[target] = pipe;
                    t->linux_process->fd_open_flags[target] =
                        batch->open_flags[i];
                    t->linux_process->fd_flags[target] =
                        (message_flags & LINUX_MSG_CMSG_CLOEXEC)
                            ? 1U : 0;
                    received_fds[received_count] = target;
                    received_files[received_count] = file;
                    received_dirs[received_count] = directory;
                    received_pipes[received_count] = pipe;
                    received_count++;
                    batch->files[i] = NULL;
                    batch->dirs[i] = NULL;
                    batch->pipes[i] = NULL;
                }
            }
            linux_socket_fd_table_unlock(t->linux_process, lock_flags);
            linux_local_fd_batches_release(received_rights);
            received_rights = NULL;
        }
        uint64_t control_output_length = 0;
        if (received_count) {
            linux_cmsghdr_t control_header = {
                .length = LINUX_CMSG_HEADER_SIZE +
                          received_count * sizeof(int32_t),
                .level = LINUX_SOL_SOCKET,
                .type = LINUX_SCM_RIGHTS,
            };
            memcpy(control_out, &control_header, sizeof(control_header));
            for (uint32_t i = 0; i < received_count; ++i) {
                int32_t passed_fd = (int32_t)received_fds[i];
                memcpy(control_out + LINUX_CMSG_HEADER_SIZE +
                       i * sizeof(passed_fd), &passed_fd, sizeof(passed_fd));
            }
            control_output_length = LINUX_CMSG_ALIGN(control_header.length);
            if (control_output_length > control_capacity)
                control_output_length = control_header.length;
            if (copy_to_user(t, header.control, control_out,
                             control_output_length) != 0) {
                linux_socket_rights_close_installed(
                    t, received_fds, received_files, received_dirs,
                    received_pipes, received_count);
                kfree(buffer);
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            }
        }
        int credentials_added = 0;
        if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND &&
            socket->local_passcred) {
            uint32_t credential_length = LINUX_CMSG_HEADER_SIZE + 12U;
            uint32_t credential_space = LINUX_CMSG_ALIGN(credential_length);
            if (control_output_length + credential_space <= control_capacity) {
                linux_cmsghdr_t credential_header = {
                    .length = credential_length,
                    .level = LINUX_SOL_SOCKET,
                    .type = LINUX_SCM_CREDENTIALS,
                };
                int32_t sender_pid = socket->local_sender_pid > 0
                    ? socket->local_sender_pid : socket->local_peer_pid;
                struct {
                    int32_t pid;
                    uint32_t uid;
                    uint32_t gid;
                } credentials = { sender_pid, 0U, 0U };
                memcpy(control_out + control_output_length,
                       &credential_header, sizeof(credential_header));
                memcpy(control_out + control_output_length +
                       LINUX_CMSG_HEADER_SIZE, &credentials,
                       sizeof(credentials));
                control_output_length += credential_space;
                credentials_added = 1;
            } else {
                control_truncated = 1;
            }
        }
        if (credentials_added &&
            copy_to_user(t, header.control, control_out,
                         control_output_length) != 0) {
            if (received_count)
                linux_socket_rights_close_installed(
                    t, received_fds, received_files, received_dirs,
                    received_pipes, received_count);
            kfree(buffer);
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        }
        header.control_length = control_output_length;
        header.flags = control_truncated ? LINUX_MSG_CTRUNC : 0;
        if (copy_to_user(t, user_header, &header, sizeof(header)) != 0) {
            if (received_count)
                linux_socket_rights_close_installed(
                    t, received_fds, received_files, received_dirs,
                    received_pipes, received_count);
            kfree(buffer);
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        }
    }
    kfree(buffer);
    return (uint64_t)result;
}

static uint64_t linux_socket_message_traced(thread_t *t, uint64_t fd,
                                            uint64_t header, uint64_t flags,
                                            int receiving) {
    uint64_t result = linux_socket_message(t, fd, header, flags, receiving);
    int64_t status = (int64_t)result;
    if (t && t->linux_process && t->linux_process->wayland_socket_trace &&
        status < 0 && status != -LINUX_EAGAIN && status != -4 /* EINTR */)
        kprintf("wayland socket: %s fd=%lu flags=%lx error=%ld thread=%s\n",
                receiving ? "recvmsg" : "sendmsg", fd, flags, status,
                t->name ? t->name : "unknown");
    return result;
}

#if defined(__x86_64__)
int syscall_linux_mmap_cow_page_fault(struct thread *opaque_thread,
                                       uint64_t address) {
    thread_t *thread = (thread_t *)opaque_thread;
    if (!thread || !thread->linux_process || !thread->pml4) return 0;
    return vmm_user_cow_page(thread->pml4, address & ~(PAGE_SIZE - 1));
}

static uint64_t linux_x86_64_syscall_dispatch(thread_t *t, uint64_t number,
                                              uint64_t a1, uint64_t a2,
                                              uint64_t a3, uint64_t a4,
                                              uint64_t a5, uint64_t a6,
                                              thread_x86_64_syscall_frame_t *saved_regs) {
    uint64_t ipc_result;
    if (linux_os_ipc_syscall(t, number, a1, a2, a3, &ipc_result))
        return ipc_result;
    switch (number) {
    case OS_LINUX_SYS_SESSION_CREDENTIAL:
        return linux_session_credential_syscall(t, a1, a2, a3);
    case OS_LINUX_SYS_USER_ACCOUNT:
        return linux_user_account_syscall(t, a1, a2, a3);
    case OS_LINUX_SYS_SYSTEM_BOOT:
        return linux_system_boot_syscall(t, a1, a2, a3);
    case OS_LINUX_SYS_SYSTEM_POWER:
        return linux_system_power_syscall(t, a1, a2, a3);
    case LINUX_X86_64_SYS_PRCTL:
        return linux_prctl_common(t, a1, a2, a3, a4, a5,
                                  copy_from_user, copy_to_user);
    case LINUX_X86_64_SYS_EVENTFD2:
        return (uint64_t)(int64_t)linux_eventfd_create(
            t, (uint32_t)a1, (uint32_t)a2);
    case LINUX_X86_64_SYS_SIGNALFD4:
        if (a4 > UINT32_MAX)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        return (uint64_t)(int64_t)linux_signalfd4(
            t, a1, a2, a3, (uint32_t)a4);
    case LINUX_X86_64_SYS_RT_SIGACTION:
        return (uint64_t)(int64_t)linux_x86_64_rt_sigaction(
            t, a1, a2, a3, a4);
    case LINUX_X86_64_SYS_RT_SIGRETURN:
        /* The return context is restored after the syscall wrapper has
         * released the process lock and before returning to user mode. */
        (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
        return 0;
    case LINUX_X86_64_SYS_KILL:
        return linux_x86_64_kill(t, (int64_t)a1, (uint32_t)a2);
    case LINUX_X86_64_SYS_TGKILL:
        return linux_x86_64_tgkill(
            t, (int64_t)a1, (int64_t)a2, (uint32_t)a3);
    case LINUX_X86_64_SYS_SIGALTSTACK:
        return (uint64_t)(int64_t)linux_x86_64_sigaltstack(
            t, a1, a2);
    case LINUX_X86_64_SYS_RT_SIGTIMEDWAIT:
        return (uint64_t)(int64_t)linux_x86_64_rt_sigtimedwait(
            t, a1, a2, a3, a4);
    case LINUX_X86_64_SYS_RT_SIGPROCMASK:
        return (uint64_t)(int64_t)linux_rt_sigprocmask(
            t, a1, a2, a3, a4);
    case LINUX_X86_64_SYS_TIMERFD_CREATE:
        return (uint64_t)(int64_t)linux_timerfd_create(
            t, (int32_t)a1, (uint32_t)a2);
    case LINUX_X86_64_SYS_TIMERFD_SETTIME:
        return (uint64_t)linux_timerfd_settime(t, a1, (uint32_t)a2, a3, a4);
    case LINUX_X86_64_SYS_TIMERFD_GETTIME:
        return (uint64_t)linux_timerfd_gettime(t, a1, a2);
    case OS_LINUX_SYS_SYSTEM_INFO: {
        if (!t || !t->linux_process)
            return (uint64_t)(int64_t)-LINUX_EPERM;
        if (a2 < sizeof(uint32_t) * 2U)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        os_linux_system_info_t info;
        if (linux_system_info_snapshot(&info) != 0)
            return (uint64_t)(int64_t)-LINUX_EOVERFLOW;
        size_t bytes = a2 < sizeof(info) ? (size_t)a2 : sizeof(info);
        return copy_to_user(t, a1, &info, bytes) == 0
            ? sizeof(info) : (uint64_t)(int64_t)-LINUX_EFAULT;
    }
    case OS_LINUX_SYS_INPUT_READ: {
        if (!t || !t->linux_process)
            return (uint64_t)(int64_t)-LINUX_EPERM;
        thread_linux_process_t *process = t->linux_process;
        uint64_t flags = linux_display_process_lock(process);
        int allowed = process->input_allowed;
        linux_display_process_unlock(process, flags);
        if (!allowed)
            return (uint64_t)(int64_t)-LINUX_EPERM;
        if (!a1 || a2 > 32U)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        os_linux_input_event_t events[32];
        size_t count = keyboard_read_events(events, (size_t)a2);
        if (count && copy_to_user(t, a1, events,
                                  count * sizeof(events[0])) != 0)
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        return count;
    }
    case OS_LINUX_SYS_DISPLAY_INFO:
    case OS_LINUX_SYS_DISPLAY_MAP:
    case OS_LINUX_SYS_DISPLAY_UNMAP:
    case OS_LINUX_SYS_DISPLAY_PRESENT_RECT:
    case OS_LINUX_SYS_DISPLAY_PRESENT: {
        if (!t || !t->linux_process)
            return (uint64_t)(int64_t)-LINUX_EPERM;
        thread_linux_process_t *process = t->linux_process;
#if defined(__x86_64__)
        if (number == OS_LINUX_SYS_DISPLAY_PRESENT ||
            number == OS_LINUX_SYS_DISPLAY_PRESENT_RECT) {
            uint64_t auth_flags = spin_lock_irqsave(&process->lock);
            int allowed = process->display_allowed;
            spin_unlock_irqrestore(&process->lock, auth_flags);
            if (!allowed) return (uint64_t)(int64_t)-LINUX_EPERM;
            if (!framebuffer_get_surface())
                return (uint64_t)(int64_t)-LINUX_EINVAL;
            int error = number == OS_LINUX_SYS_DISPLAY_PRESENT_RECT
                ? linux_display_present_rect_user(t, a1, a2, a3, a4, a5, a6)
                : linux_display_present_user(t, a1, a2, a3, a4);
            return error ? (uint64_t)(int64_t)-error : 0;
        }
#endif
        uint64_t flags = linux_display_process_lock(process);
        if (!process->display_allowed) {
            linux_display_process_unlock(process, flags);
            return (uint64_t)(int64_t)-LINUX_EPERM;
        }
        const framebuffer_surface_t *surface = framebuffer_get_surface();
        memobj_t *mo = framebuffer_get_memobj();
        if (!surface) {
            linux_display_process_unlock(process, flags);
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        }
        if (number == OS_LINUX_SYS_DISPLAY_INFO) {
            os_linux_display_info_t info = {
                .size = sizeof(info), .width = surface->width,
                .height = surface->height,
                .pitch_bytes = surface->pitch_pixels * sizeof(uint32_t),
                .mapping_pages = mo ? surface->mapping_pages : 0,
                .mapping_offset = mo ? surface->mapping_offset : 0,
                .mapping_base = OS_LINUX_DISPLAY_MAP_BASE,
                .red_mask = surface->red_mask,
                .green_mask = surface->green_mask,
                .blue_mask = surface->blue_mask,
            };
            int copied = copy_to_user(t, a1, &info, sizeof(info));
            linux_display_process_unlock(process, flags);
            return copied == 0 ? 0 : (uint64_t)(int64_t)-LINUX_EFAULT;
        }
        if (number == OS_LINUX_SYS_DISPLAY_MAP) {
            if (!mo) {
                linux_display_process_unlock(process, flags);
                return (uint64_t)(int64_t)-LINUX_EINVAL;
            }
            if (__atomic_load_n(&process->display_mapped,
                                __ATOMIC_ACQUIRE)) {
                linux_display_process_unlock(process, flags);
                return (uint64_t)(int64_t)-LINUX_EAGAIN;
            }
            sched_lock();
            int rc = memobj_map_framebuffer_user(
                process->pml4, mo, OS_LINUX_DISPLAY_MAP_BASE, process);
            if (rc == 0) {
                __atomic_store_n(&process->display_mapped, 1U,
                                 __ATOMIC_RELEASE);
                __atomic_store_n(&process->display_mapping_base,
                                 OS_LINUX_DISPLAY_MAP_BASE,
                                 __ATOMIC_RELEASE);
            }
            sched_unlock();
            linux_display_process_unlock(process, flags);
            return rc == 0 ? 0 : (uint64_t)(int64_t)-LINUX_EINVAL;
        }
        if (!__atomic_load_n(&process->display_mapped, __ATOMIC_ACQUIRE)) {
            linux_display_process_unlock(process, flags);
            return 0;
        }
        uint64_t display_base = __atomic_load_n(
            &process->display_mapping_base, __ATOMIC_ACQUIRE);
        if (!mo || display_base != OS_LINUX_DISPLAY_MAP_BASE) {
            linux_display_process_unlock(process, flags);
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        }
        sched_lock();
        int rc = memobj_unmap_framebuffer_user(
            process->pml4, mo, display_base);
        if (rc == 0) {
            __atomic_store_n(&process->display_mapped, 0U,
                             __ATOMIC_RELEASE);
            __atomic_store_n(&process->display_mapping_base, 0U,
                             __ATOMIC_RELEASE);
        }
        sched_unlock();
        linux_display_process_unlock(process, flags);
        return rc == 0 ? 0 : (uint64_t)(int64_t)-LINUX_EINVAL;
    }
    case LINUX_X86_64_SYS_EXECVE:
        return linux_x86_64_execve(t, saved_regs, a1, a2, a3);
    case LINUX_X86_64_SYS_PSELECT6: {
        enum { LINUX_FDSET_LIMIT = 1024, LINUX_FDSET_BYTES = 128 };
        if ((int64_t)a1 < 0 || a1 > LINUX_FDSET_LIMIT)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        uint64_t words = (a1 + 63U) / 64U;
        uint64_t set_bytes = words * sizeof(uint64_t);
        uint8_t read_set[LINUX_FDSET_BYTES];
        uint8_t write_set[LINUX_FDSET_BYTES];
        uint8_t except_set[LINUX_FDSET_BYTES];
        memset(read_set, 0, sizeof(read_set));
        memset(write_set, 0, sizeof(write_set));
        memset(except_set, 0, sizeof(except_set));
        if ((set_bytes && a2 && !user_range(t, a2, set_bytes, 1)) ||
            (set_bytes && a3 && !user_range(t, a3, set_bytes, 1)) ||
            (set_bytes && a4 && !user_range(t, a4, set_bytes, 1)))
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        if ((set_bytes && a2 &&
             copy_from_user(t, a2, read_set, set_bytes) != 0) ||
            (set_bytes && a3 &&
             copy_from_user(t, a3, write_set, set_bytes) != 0) ||
            (set_bytes && a4 &&
             copy_from_user(t, a4, except_set, set_bytes) != 0))
            return (uint64_t)(int64_t)-LINUX_EFAULT;

        linux_x86_64_timespec_t timeout_value = {0};
        if (a5) {
            if (copy_from_user(t, a5, &timeout_value,
                               sizeof(timeout_value)) != 0)
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            if (timeout_value.tv_sec < 0 || timeout_value.tv_nsec < 0 ||
                timeout_value.tv_nsec >= 1000000000LL)
                return (uint64_t)(int64_t)-LINUX_EINVAL;
        }
        if (a6) {
            struct linux_pselect_sigmask {
                uint64_t mask;
                uint64_t size;
            } sigmask;
            if (copy_from_user(t, a6, &sigmask, sizeof(sigmask)) != 0)
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            if (sigmask.mask || sigmask.size != sizeof(uint64_t))
                return (uint64_t)(int64_t)-LINUX_EINVAL;
        }

        int timeout = -1;
        if (a5) {
            if ((uint64_t)timeout_value.tv_sec >
                (uint64_t)INT32_MAX / 1000U) {
                timeout = INT32_MAX;
            } else {
                uint64_t millis = (uint64_t)timeout_value.tv_sec * 1000U;
                uint64_t fractional =
                    ((uint64_t)timeout_value.tv_nsec + 999999U) / 1000000U;
                timeout = fractional > (uint64_t)INT32_MAX - millis
                    ? INT32_MAX : (int)(millis + fractional);
            }
        }

        struct pollfd *descriptors = a1
            ? kmalloc((size_t)a1 * sizeof(struct pollfd)) : NULL;
        if (a1 && !descriptors)
            return (uint64_t)(int64_t)-LINUX_ENOMEM;
        for (uint64_t fd = 0; fd < a1; ++fd) {
            short events = 0;
            uint8_t bit = (uint8_t)(1U << (fd & 7U));
            uint64_t byte = fd >> 3;
            if (a2 && (read_set[byte] & bit)) events |= POLLIN;
            if (a3 && (write_set[byte] & bit)) events |= POLLOUT;
            if (a4 && (except_set[byte] & bit)) events |= POLLPRI;
            descriptors[fd].fd = events ? (int)fd : -1;
            descriptors[fd].events = events;
            descriptors[fd].revents = 0;
        }

        int poll_result = linux_x86_64_poll_core(
            t, descriptors, a1, timeout, 1);
        if (poll_result < 0) {
            kfree(descriptors);
            return (uint64_t)(int64_t)poll_result;
        }
        int ready = 0;
        for (uint64_t fd = 0; fd < a1; ++fd) {
            short revents = descriptors[fd].revents;
            if (revents & POLLNVAL) {
                kfree(descriptors);
                return (uint64_t)(int64_t)-LINUX_EBADF;
            }
            uint8_t bit = (uint8_t)(1U << (fd & 7U));
            uint64_t byte = fd >> 3;
            if (a2) {
                if (revents & (POLLIN | POLLHUP | POLLERR))
                    read_set[byte] |= bit;
                else
                    read_set[byte] &= (uint8_t)~bit;
                if (read_set[byte] & bit) ++ready;
            }
            if (a3) {
                if (revents & (POLLOUT | POLLERR))
                    write_set[byte] |= bit;
                else
                    write_set[byte] &= (uint8_t)~bit;
                if (write_set[byte] & bit) ++ready;
            }
            if (a4) {
                if (revents & POLLPRI)
                    except_set[byte] |= bit;
                else
                    except_set[byte] &= (uint8_t)~bit;
                if (except_set[byte] & bit) ++ready;
            }
        }
        kfree(descriptors);
        if ((set_bytes && a2 &&
             copy_to_user(t, a2, read_set, set_bytes) != 0) ||
            (set_bytes && a3 &&
             copy_to_user(t, a3, write_set, set_bytes) != 0) ||
            (set_bytes && a4 &&
             copy_to_user(t, a4, except_set, set_bytes) != 0))
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        return (uint64_t)ready;
    }
    case LINUX_X86_64_SYS_POLL:
    case LINUX_X86_64_SYS_PPOLL: {
        enum { LINUX_POLL_LIMIT = 128 };
        if (a1 && (a2 > LINUX_POLL_LIMIT ||
                   a2 > UINT64_MAX / sizeof(struct pollfd) ||
                   !user_range(t, a1, a2 * sizeof(struct pollfd), 1)))
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        if (!a1 && a2)
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        int timeout;
        if (number == LINUX_X86_64_SYS_POLL) {
            timeout = (int32_t)a3;
            if (timeout < -1)
                return (uint64_t)(int64_t)-LINUX_EINVAL;
        } else {
            /* ppoll temporary signal masks are not implemented. mlibc passes
             * a null mask while still supplying Linux's 8-byte sigset size. */
            if (a4 || (a5 && a5 != sizeof(uint64_t)))
                return (uint64_t)(int64_t)-LINUX_EINVAL;
            if (!a3) {
                timeout = -1;
            } else {
                linux_x86_64_timespec_t duration;
                if (copy_from_user(t, a3, &duration, sizeof(duration)) != 0)
                    return (uint64_t)(int64_t)-LINUX_EFAULT;
                if (duration.tv_sec < 0 || duration.tv_nsec < 0 ||
                    duration.tv_nsec >= 1000000000LL)
                    return (uint64_t)(int64_t)-LINUX_EINVAL;
                if ((uint64_t)duration.tv_sec >
                    (uint64_t)INT32_MAX / 1000U) {
                    timeout = INT32_MAX;
                } else {
                    uint64_t millis =
                        (uint64_t)duration.tv_sec * 1000U;
                    uint64_t fractional =
                        ((uint64_t)duration.tv_nsec + 999999U) / 1000000U;
                    timeout = fractional > (uint64_t)INT32_MAX - millis
                        ? INT32_MAX : (int)(millis + fractional);
                }
            }
        }

        size_t poll_bytes = (size_t)a2 * sizeof(struct pollfd);
        size_t event_bytes = (size_t)a2 * sizeof(uint16_t);
        uint8_t *poll_storage = a2
            ? kmalloc(poll_bytes + event_bytes) : NULL;
        struct pollfd *descriptors = poll_storage
            ? (struct pollfd *)poll_storage : NULL;
        uint16_t *saved_events = poll_storage
            ? (uint16_t *)(poll_storage + poll_bytes) : NULL;
        if (a2 && !poll_storage)
            return (uint64_t)(int64_t)-LINUX_ENOMEM;
        if (a2) {
            if (copy_from_user(t, a1, descriptors,
                               poll_bytes) != 0) {
                kfree(poll_storage);
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            }
            for (uint64_t i = 0; i < a2; ++i) {
                saved_events[i] = (uint16_t)descriptors[i].events;
                descriptors[i].events =
                    linux_poll_events_to_kernel(descriptors[i].events);
            }
        }
        int ready = linux_x86_64_poll_core(
            t, descriptors, a2, timeout, 1);
        if (ready < 0) {
            kfree(poll_storage);
            return (uint64_t)(int64_t)ready;
        }
        if (a2) {
            for (uint64_t i = 0; i < a2; ++i) {
                short user_events = (short)saved_events[i];
                descriptors[i].events = user_events;
                descriptors[i].revents = linux_poll_revents_to_user(
                    descriptors[i].revents, user_events);
            }
            if (copy_to_user(t, a1, descriptors, poll_bytes) != 0) {
                kfree(poll_storage);
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            }
        }
        kfree(poll_storage);
        return (uint64_t)ready;
    }
    case LINUX_X86_64_SYS_SENDMSG:
        return linux_socket_message_traced(t, a1, a2, a3, 0);
    case LINUX_X86_64_SYS_RECVMSG:
        return linux_socket_message_traced(t, a1, a2, a3, 1);
    case LINUX_X86_64_SYS_SOCKETPAIR: {
        if (a1 != 1) return (uint64_t)(int64_t)-97; /* EAFNOSUPPORT */
        uint32_t type = (uint32_t)a2;
        uint32_t allowed = SOCK_STREAM | LINUX_X86_64_SOCK_SEQPACKET |
                           LINUX_X86_64_SOCK_NONBLOCK |
                           LINUX_X86_64_SOCK_CLOEXEC;
        if (a2 > UINT32_MAX || a3 || (type & ~allowed) ||
            ((type & ~(LINUX_X86_64_SOCK_NONBLOCK |
                       LINUX_X86_64_SOCK_CLOEXEC)) != SOCK_STREAM &&
             (type & ~(LINUX_X86_64_SOCK_NONBLOCK |
                       LINUX_X86_64_SOCK_CLOEXEC)) !=
                 LINUX_X86_64_SOCK_SEQPACKET))
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        if (!a4 || !user_range(t, a4, 2U * sizeof(uint32_t), 1))
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        return (uint64_t)(int64_t)linux_local_socketpair_install(
            t, type, a4, 0);
    }
    case LINUX_X86_64_SYS_PIPE:
    case LINUX_X86_64_SYS_PIPE2: {
        uint32_t flags = number == LINUX_X86_64_SYS_PIPE2
            ? (uint32_t)a2 : 0;
        uint32_t allowed = LINUX_X86_64_O_NONBLOCK |
                           LINUX_X86_64_O_CLOEXEC;
        if (number == LINUX_X86_64_SYS_PIPE2 &&
            (a2 > UINT32_MAX || (flags & ~allowed)))
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        if (!a1 || !user_range(t, a1, 2U * sizeof(uint32_t), 1))
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        return (uint64_t)(int64_t)linux_local_socketpair_install(
            t, flags, a1, 1);
    }
    case LINUX_X86_64_SYS_SOCKET: {
        if (a2 > UINT32_MAX || a3 > INT32_MAX)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        uint32_t type = (uint32_t)a2;
        uint32_t flags = type & (LINUX_X86_64_SOCK_CLOEXEC |
                                 LINUX_X86_64_SOCK_NONBLOCK);
        type &= ~(LINUX_X86_64_SOCK_CLOEXEC |
                  LINUX_X86_64_SOCK_NONBLOCK);
        if (a1 == 1) {
            if (a3 || (type != SOCK_STREAM &&
                       type != LINUX_X86_64_SOCK_SEQPACKET))
                return (uint64_t)(int64_t)-LINUX_EINVAL;
            thread_linux_socket_t *local = linux_local_socket_create(
                t,
                (flags & LINUX_X86_64_SOCK_NONBLOCK) != 0);
            if (!local) return (uint64_t)(int64_t)-LINUX_ENOMEM;
            int fd = linux_local_socket_install(
                t, local, (flags & LINUX_X86_64_SOCK_CLOEXEC)
                    ? LINUX_X86_64_FD_CLOEXEC : 0);
            if (fd < 0) linux_local_socket_close(local);
            return (uint64_t)(int64_t)fd;
        }
        if (a1 != AF_INET) return (uint64_t)(int64_t)-LINUX_EAFNOSUPPORT;
        if (!t->linux_process ||
            !(t->linux_process->network_rights &
              (THREAD_LINUX_NETWORK_CONNECT |
               THREAD_LINUX_NETWORK_LISTEN)))
            return (uint64_t)(int64_t)-LINUX_EACCES;
        if (type != SOCK_STREAM && type != SOCK_DGRAM)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        int lwfd = lwip_socket((int)a1, (int)type, (int)a3);
        if (lwfd < 0)
            return (uint64_t)(int64_t)-linux_socket_errno();
        if ((flags & LINUX_X86_64_SOCK_NONBLOCK) &&
            lwip_fcntl(lwfd, F_SETFL, O_NONBLOCK) != 0) {
            int error = linux_socket_errno();
            (void)lwip_close(lwfd);
            return (uint64_t)(int64_t)-error;
        }
        int fd = linux_socket_install(
            t, lwfd, (flags & LINUX_X86_64_SOCK_CLOEXEC)
                         ? LINUX_X86_64_FD_CLOEXEC : 0);
        return (uint64_t)(int64_t)fd;
    }
    case LINUX_X86_64_SYS_BIND:
    case LINUX_X86_64_SYS_CONNECT: {
        if (a3 < sizeof(uint16_t) || a3 > 128 ||
            !user_range(t, a2, a3, 0))
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        uint8_t address[128];
        if (copy_from_user(t, a2, address, a3) != 0)
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        uint16_t family;
        memcpy(&family, address, sizeof(family));
        thread_linux_socket_t *socket = linux_socket_acquire(t, a1);
        if (!socket) return (uint64_t)(int64_t)-LINUX_EBADF;
        if (socket->local_pipe_end) {
            linux_socket_release(socket, 1);
            return (uint64_t)(int64_t)-LINUX_ENOTSOCK;
        }
        if (family == 1) {
            int rc = number == LINUX_X86_64_SYS_BIND
                ? linux_local_socket_bind_name(socket, t, address, (size_t)a3)
                : linux_local_socket_connect(t, socket, address, (size_t)a3);
            linux_socket_release(socket, 1);
            return (uint64_t)(int64_t)rc;
        }
        if (family != AF_INET) {
            linux_socket_release(socket, 1);
            return (uint64_t)(int64_t)-LINUX_EAFNOSUPPORT;
        }
        if (number == LINUX_X86_64_SYS_CONNECT &&
            !(t->linux_process->network_rights &
              THREAD_LINUX_NETWORK_CONNECT)) {
            linux_socket_release(socket, 1);
            return (uint64_t)(int64_t)-LINUX_EACCES;
        }
        if (number == LINUX_X86_64_SYS_BIND &&
            !(t->linux_process->network_rights &
              (THREAD_LINUX_NETWORK_CONNECT |
               THREAD_LINUX_NETWORK_LISTEN))) {
            linux_socket_release(socket, 1);
            return (uint64_t)(int64_t)-LINUX_EACCES;
        }
        struct sockaddr_in lwip_address;
        int address_rc = linux_sockaddr_to_lwip(
            address, (socklen_t)a3, &lwip_address);
        if (address_rc != 0) {
            linux_socket_release(socket, 1);
            return (uint64_t)(int64_t)address_rc;
        }
        if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND) {
            linux_socket_release(socket, 1);
            return (uint64_t)(int64_t)-LINUX_EAFNOSUPPORT;
        }
        int rc = number == LINUX_X86_64_SYS_BIND
            ? lwip_bind(socket->lwip_fd,
                        (const struct sockaddr *)&lwip_address,
                        sizeof(lwip_address))
            : lwip_connect(socket->lwip_fd,
                           (const struct sockaddr *)&lwip_address,
                           sizeof(lwip_address));
        int error = rc < 0 ? linux_socket_errno() : 0;
        linux_socket_release(socket, 1);
        return (uint64_t)(int64_t)(rc < 0 ? -error : 0);
    }
    case LINUX_X86_64_SYS_LISTEN: {
        thread_linux_socket_t *socket = linux_socket_acquire(t, a1);
        if (!socket) return (uint64_t)(int64_t)-LINUX_EBADF;
        if (socket->local_pipe_end) {
            linux_socket_release(socket, 1);
            return (uint64_t)(int64_t)-LINUX_ENOTSOCK;
        }
        if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND) {
            int rc = linux_local_socket_listen(socket, (int)a2);
            linux_socket_release(socket, 1);
            return (uint64_t)(int64_t)rc;
        }
        if (!(t->linux_process->network_rights &
              THREAD_LINUX_NETWORK_LISTEN)) {
            linux_socket_release(socket, 1);
            return (uint64_t)(int64_t)-LINUX_EACCES;
        }
        int rc = lwip_listen(socket->lwip_fd, (int)a2);
        int error = rc < 0 ? linux_socket_errno() : 0;
        linux_socket_release(socket, 1);
        return (uint64_t)(int64_t)(rc < 0 ? -error : 0);
    }
    case LINUX_X86_64_SYS_GETSOCKNAME:
    case LINUX_X86_64_SYS_GETPEERNAME: {
        if (!a2 || !a3 || !user_range(t, a3, sizeof(uint32_t), 1))
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        socklen_t address_length = 0;
        if (copy_from_user(t, a3, &address_length, sizeof(uint32_t)) != 0 ||
            address_length > 128 ||
            (address_length && !user_range(t, a2, address_length, 1)))
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        socklen_t address_capacity = address_length;
        struct sockaddr_storage address;
        memset(&address, 0, sizeof(address));
        address_length = sizeof(address);
        thread_linux_socket_t *socket = linux_socket_acquire(t, a1);
        if (!socket) return (uint64_t)(int64_t)-LINUX_EBADF;
        if (socket->local_pipe_end) {
            linux_socket_release(socket, 1);
            return (uint64_t)(int64_t)-LINUX_ENOTSOCK;
        }
        if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND) {
            uint8_t local_address[110];
            uint32_t local_length = 0;
            int local_rc = linux_local_socket_getname(
                socket, number == LINUX_X86_64_SYS_GETPEERNAME,
                local_address, &local_length);
            linux_socket_release(socket, 1);
            if (local_rc) return (uint64_t)(int64_t)local_rc;
            uint32_t copied = address_capacity < local_length
                ? address_capacity : local_length;
            if ((copied && copy_to_user(t, a2, local_address, copied)) ||
                copy_to_user(t, a3, &local_length, sizeof(local_length)))
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            return 0;
        }
        int rc = number == LINUX_X86_64_SYS_GETSOCKNAME
            ? lwip_getsockname(socket->lwip_fd, (struct sockaddr *)&address,
                               &address_length)
            : lwip_getpeername(socket->lwip_fd, (struct sockaddr *)&address,
                               &address_length);
        int error = rc < 0 ? linux_socket_errno() : 0;
        linux_socket_release(socket, 1);
        if (rc < 0) return (uint64_t)(int64_t)-error;
        linux_sockaddr_in_t linux_address;
        int address_rc = lwip_sockaddr_to_linux(&address, address_length,
                                                &linux_address);
        if (address_rc != 0) return (uint64_t)(int64_t)address_rc;
        address_length = sizeof(linux_address);
        uint32_t copy_length = address_length < address_capacity
            ? address_length : address_capacity;
        if ((copy_length && copy_to_user(t, a2, &linux_address,
                                         copy_length) != 0) ||
            copy_to_user(t, a3, &address_length, sizeof(uint32_t)) != 0)
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        return 0;
    }
    case LINUX_X86_64_SYS_GETSOCKOPT: {
        if (!a5 || !user_range(t, a5, sizeof(uint32_t), 1))
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        socklen_t value_length = 0;
        if (copy_from_user(t, a5, &value_length, sizeof(uint32_t)) != 0 ||
            value_length > 128 || (value_length && !a4))
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        socklen_t value_capacity = value_length;
        if (value_capacity && !user_range(t, a4, value_capacity, 1))
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        uint8_t value[128];
        thread_linux_socket_t *socket = linux_socket_acquire(t, a1);
        if (!socket) return (uint64_t)(int64_t)-LINUX_EBADF;
        if (socket->local_pipe_end) {
            linux_socket_release(socket, 1);
            return (uint64_t)(int64_t)-LINUX_ENOTSOCK;
        }
        if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND && a2 == 1 &&
            a3 == 17) { /* SOL_SOCKET/SO_PEERCRED */
            int32_t peer_pid = socket->local_peer_pid;
            linux_socket_release(socket, 1);
            if (peer_pid <= 0)
                return (uint64_t)(int64_t)-LINUX_ENOTCONN;
            struct { int32_t pid; uint32_t uid; uint32_t gid; } credentials = {
                .pid = peer_pid,
                .uid = 0, .gid = 0,
            };
            uint32_t copy_length = value_capacity < sizeof(credentials)
                ? value_capacity : (uint32_t)sizeof(credentials);
            uint32_t credentials_length = sizeof(credentials);
            if ((copy_length && copy_to_user(t, a4, &credentials,
                                             copy_length) != 0) ||
                copy_to_user(t, a5, &credentials_length,
                             sizeof(credentials_length)) != 0)
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            return 0;
        }
        int lwip_level, lwip_option;
        if (!linux_socket_option_translate((int)a2, (int)a3,
                                            &lwip_level, &lwip_option)) {
            linux_socket_release(socket, 1);
            return (uint64_t)(int64_t)-LINUX_ENOPROTOOPT;
        }
        int rc = lwip_getsockopt(socket->lwip_fd, lwip_level, lwip_option,
                                 value, &value_length);
        int error = rc < 0 ? linux_socket_errno() : 0;
        linux_socket_release(socket, 1);
        if (rc < 0) return (uint64_t)(int64_t)-error;
        if (value_length > 128)
            return (uint64_t)(int64_t)-LINUX_EOVERFLOW;
        uint32_t copy_length = value_length < value_capacity
            ? value_length : value_capacity;
        if ((copy_length && copy_to_user(t, a4, value, copy_length) != 0) ||
            copy_to_user(t, a5, &value_length, sizeof(uint32_t)) != 0)
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        return 0;
    }
    case LINUX_X86_64_SYS_SETSOCKOPT: {
        if (a5 > 128 || (a5 && !a4) ||
            (a5 && !user_range(t, a4, a5, 0)))
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        uint8_t value[128];
        if (a5 && copy_from_user(t, a4, value, a5) != 0)
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        thread_linux_socket_t *socket = linux_socket_acquire(t, a1);
        if (!socket) return (uint64_t)(int64_t)-LINUX_EBADF;
        if (socket->local_pipe_end) {
            linux_socket_release(socket, 1);
            return (uint64_t)(int64_t)-LINUX_ENOTSOCK;
        }
        if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND &&
            a2 == LINUX_SOL_SOCKET && a3 == LINUX_SO_PASSCRED) {
            if (a5 < sizeof(int32_t)) {
                linux_socket_release(socket, 1);
                return (uint64_t)(int64_t)-LINUX_EINVAL;
            }
            int32_t enable = 0;
            memcpy(&enable, value, sizeof(enable));
            uint64_t local_flags =
                spin_lock_irqsave(&linux_local_socket_lock);
            socket->local_passcred = enable != 0;
            spin_unlock_irqrestore(&linux_local_socket_lock, local_flags);
            linux_socket_release(socket, 1);
            return 0;
        }
        int lwip_level, lwip_option;
        if (!linux_socket_option_translate((int)a2, (int)a3,
                                            &lwip_level, &lwip_option)) {
            linux_socket_release(socket, 1);
            return (uint64_t)(int64_t)-LINUX_ENOPROTOOPT;
        }
        int rc = lwip_setsockopt(socket->lwip_fd, lwip_level, lwip_option,
                                 a5 ? value : NULL, (socklen_t)a5);
        int error = rc < 0 ? linux_socket_errno() : 0;
        linux_socket_release(socket, 1);
        return (uint64_t)(int64_t)(rc < 0 ? -error : 0);
    }
    case LINUX_X86_64_SYS_ACCEPT:
    case LINUX_X86_64_SYS_ACCEPT4: {
        uint32_t fd_flags = 0;
        if (number == LINUX_X86_64_SYS_ACCEPT4) {
            if (a4 & ~((uint64_t)LINUX_X86_64_SOCK_CLOEXEC |
                       LINUX_X86_64_SOCK_NONBLOCK))
                return (uint64_t)(int64_t)-LINUX_EINVAL;
            if (a4 & LINUX_X86_64_SOCK_CLOEXEC)
                fd_flags = LINUX_X86_64_FD_CLOEXEC;
        }
        struct sockaddr_storage peer;
        socklen_t peer_length = sizeof(peer);
        socklen_t peer_capacity = sizeof(peer);
        struct sockaddr *peer_pointer = NULL;
        socklen_t *peer_length_pointer = NULL;
        if (a2) {
            if (!a3 || !user_range(t, a3, sizeof(uint32_t), 1) ||
                copy_from_user(t, a3, &peer_length, sizeof(uint32_t)) != 0 ||
            peer_length > 128)
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            peer_capacity = peer_length;
            peer_length = sizeof(peer);
            peer_pointer = (struct sockaddr *)&peer;
            peer_length_pointer = &peer_length;
        }
        thread_linux_socket_t *socket = linux_socket_acquire(t, a1);
        if (!socket) return (uint64_t)(int64_t)-LINUX_EBADF;
        if (socket->local_pipe_end) {
            linux_socket_release(socket, 1);
            return (uint64_t)(int64_t)-LINUX_ENOTSOCK;
        }
        if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND) {
            thread_linux_socket_t *accepted =
                linux_local_socket_accept(socket);
            linux_socket_release(socket, 1);
            if (!accepted) return (uint64_t)(int64_t)-LINUX_EAGAIN;
            accepted->local_nonblocking =
                (a4 & LINUX_X86_64_SOCK_NONBLOCK) != 0;
            if (peer_pointer) {
                uint16_t family = 1;
                uint32_t copied = peer_capacity < sizeof(family)
                    ? peer_capacity : (uint32_t)sizeof(family);
                peer_length = sizeof(family);
                if ((copied && copy_to_user(t, a2, &family, copied)) ||
                    copy_to_user(t, a3, &peer_length, sizeof(uint32_t))) {
                    linux_local_socket_close(accepted);
                    return (uint64_t)(int64_t)-LINUX_EFAULT;
                }
            }
            int fd = linux_local_socket_install(
                t, accepted, (a4 & LINUX_X86_64_SOCK_CLOEXEC)
                    ? LINUX_X86_64_FD_CLOEXEC : 0);
            if (fd < 0) linux_local_socket_close(accepted);
            return (uint64_t)(int64_t)fd;
        }
        if (!(t->linux_process->network_rights &
              THREAD_LINUX_NETWORK_LISTEN)) {
            linux_socket_release(socket, 1);
            return (uint64_t)(int64_t)-LINUX_EACCES;
        }
        int accepted = lwip_accept(socket->lwip_fd, peer_pointer,
                                   peer_length_pointer);
        int error = accepted < 0 ? linux_socket_errno() : 0;
        linux_socket_release(socket, 1);
        if (accepted < 0) return (uint64_t)(int64_t)-error;
        if ((a4 & LINUX_X86_64_SOCK_NONBLOCK) &&
            lwip_fcntl(accepted, F_SETFL, O_NONBLOCK) != 0) {
            error = linux_socket_errno();
            (void)lwip_close(accepted);
            return (uint64_t)(int64_t)-error;
        }
        if (peer_pointer) {
            linux_sockaddr_in_t linux_peer;
            int peer_rc = lwip_sockaddr_to_linux(&peer, peer_length,
                                                 &linux_peer);
            if (peer_rc != 0 ||
                copy_to_user(t, a2, &linux_peer,
                             peer_capacity < sizeof(linux_peer)
                                 ? peer_capacity : sizeof(linux_peer)) != 0) {
                (void)lwip_close(accepted);
                return (uint64_t)(int64_t)(peer_rc != 0 ? peer_rc
                                                        : -LINUX_EFAULT);
            }
            peer_length = sizeof(linux_peer);
            if (copy_to_user(t, a3, &peer_length, sizeof(uint32_t)) != 0) {
                (void)lwip_close(accepted);
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            }
        }
        return (uint64_t)(int64_t)linux_socket_install(t, accepted,
                                                        (uint8_t)fd_flags);
    }
    case LINUX_X86_64_SYS_SHUTDOWN: {
        if (a2 > 2) return (uint64_t)(int64_t)-LINUX_EINVAL;
        thread_linux_socket_t *socket = linux_socket_acquire(t, a1);
        if (!socket) return (uint64_t)(int64_t)-LINUX_EBADF;
        if (socket->local_pipe_end) {
            linux_socket_release(socket, 1);
            return (uint64_t)(int64_t)-LINUX_ENOTSOCK;
        }
        if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND) {
            uint64_t local_flags = spin_lock_irqsave(&linux_local_socket_lock);
            thread_linux_socket_t *peer = socket->local_peer;
            uint8_t socket_state =
                linux_local_socket_ready_state_locked(socket);
            uint8_t peer_state = peer
                ? linux_local_socket_ready_state_locked(peer) : 0;
            if (a2 == 0 || a2 == 2) socket->local_shutdown_read = 1;
            if (a2 == 1 || a2 == 2) socket->local_shutdown_write = 1;
            linux_local_socket_refresh_generations_locked(socket,
                                                           socket_state);
            if (peer)
                linux_local_socket_refresh_generations_locked(peer,
                                                              peer_state);
            sys_sem_signal(&socket->local_rx_sem);
            sys_sem_signal(&socket->local_space_sem);
            if (peer) {
                sys_sem_signal(&peer->local_rx_sem);
                sys_sem_signal(&peer->local_space_sem);
            }
            spin_unlock_irqrestore(&linux_local_socket_lock, local_flags);
            linux_socket_release(socket, 1);
            return 0;
        }
        int rc = lwip_shutdown(socket->lwip_fd, (int)a2);
        int error = rc < 0 ? linux_socket_errno() : 0;
        linux_socket_release(socket, 1);
        return (uint64_t)(int64_t)(rc < 0 ? -error : 0);
    }
    case LINUX_X86_64_SYS_SENDTO:
    case LINUX_X86_64_SYS_RECVFROM: {
        /* Linux sendto/recvfrom accept MSG_NOSIGNAL; this OS has no SIGPIPE
         * delivery, so accepting and ignoring it matches application intent. */
        if (a4 > UINT32_MAX || (a4 & ~LINUX_MSG_NOSIGNAL) != 0 ||
            a3 > LINUX_FILE_IO_MAX || a2 > UINT64_MAX - a3)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        int receiving = number == LINUX_X86_64_SYS_RECVFROM;
        if (a3 && !user_range(t, a2, a3, receiving))
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        uint8_t *buffer = a3 ? kmalloc((size_t)a3) : NULL;
        if (a3 && !buffer)
            return (uint64_t)(int64_t)-LINUX_ENOMEM;
        if (!receiving && a3 && copy_from_user(t, a2, buffer, a3) != 0) {
            kfree(buffer);
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        }
        struct sockaddr_storage address;
        struct sockaddr_in destination;
        socklen_t address_length = sizeof(address);
        socklen_t address_capacity = 0;
        struct sockaddr *address_pointer = NULL;
        socklen_t *address_length_pointer = NULL;
        if (receiving && a5) {
            if (!a6 || !user_range(t, a6, sizeof(uint32_t), 1) ||
                copy_from_user(t, a6, &address_length, sizeof(uint32_t)) != 0 ||
                address_length > sizeof(address)) {
                kfree(buffer);
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            }
            address_capacity = address_length;
            if (address_capacity && !user_range(t, a5, address_capacity, 1)) {
                kfree(buffer);
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            }
            address_pointer = (struct sockaddr *)&address;
            address_length_pointer = &address_length;
        } else if (!receiving && a5) {
            uint8_t raw_address[128];
            if (a6 < sizeof(linux_sockaddr_in_t) || sizeof(raw_address) < a6 ||
                !user_range(t, a5, a6, 0) ||
                copy_from_user(t, a5, raw_address, a6) != 0) {
                kfree(buffer);
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            }
            int address_rc = linux_sockaddr_to_lwip(
                raw_address, (socklen_t)a6, &destination);
            if (address_rc != 0) {
                kfree(buffer);
                return (uint64_t)(int64_t)address_rc;
            }
            address_pointer = (struct sockaddr *)&destination;
            address_length = sizeof(destination);
        }
        thread_linux_socket_t *socket = linux_socket_acquire(t, a1);
        if (!socket) {
            kfree(buffer);
            return (uint64_t)(int64_t)-LINUX_EBADF;
        }
        if (socket->local_pipe_end) {
            linux_socket_release(socket, 1);
            kfree(buffer);
            return (uint64_t)(int64_t)-LINUX_ENOTSOCK;
        }
        int local_socket =
            socket->backend == LINUX_LOCAL_SOCKET_BACKEND;
        if (!receiving && !local_socket && a5 &&
            !(t->linux_process->network_rights &
              THREAD_LINUX_NETWORK_CONNECT)) {
            linux_socket_release(socket, 1);
            kfree(buffer);
            return (uint64_t)(int64_t)-LINUX_EACCES;
        }
        ssize_t result;
        int error = 0;
        if (local_socket) {
            if (!receiving && address_pointer) {
                result = -106; /* EISCONN */
            } else {
                result = receiving
                    ? (ssize_t)linux_local_socket_read(
                          socket, buffer, (size_t)a3)
                    : (ssize_t)linux_local_socket_write(
                          socket, buffer, (size_t)a3);
                if (result < 0) error = (int)-result;
            }
            if (result < 0 && !error) error = (int)-result;
        } else {
            result = receiving
                ? lwip_recvfrom(socket->lwip_fd, buffer, (size_t)a3, 0,
                                address_pointer, address_length_pointer)
                : lwip_sendto(socket->lwip_fd, buffer, (size_t)a3, 0,
                              address_pointer,
                              a5 ? address_length : 0);
            if (result < 0) error = linux_socket_errno();
        }
        linux_socket_release(socket, 1);
        if (result >= 0 && receiving) {
            if ((uint64_t)result > a3 ||
                (result && copy_to_user(t, a2, buffer, (size_t)result) != 0)) {
                result = -LINUX_EFAULT;
            } else if (address_pointer && local_socket) {
                uint16_t family = 1; /* unnamed AF_UNIX peer */
                uint32_t family_length = sizeof(family);
                uint32_t copy_length = address_capacity < sizeof(family)
                    ? (uint32_t)address_capacity : (uint32_t)sizeof(family);
                if ((copy_length && copy_to_user(t, a5, &family,
                                                  copy_length) != 0) ||
                    copy_to_user(t, a6, &family_length,
                                 sizeof(family_length)) != 0)
                    result = -LINUX_EFAULT;
            } else if (address_pointer) {
                linux_sockaddr_in_t linux_peer;
                int peer_rc = lwip_sockaddr_to_linux(
                    &address, address_length, &linux_peer);
                if (peer_rc != 0) {
                    result = peer_rc;
                    error = -peer_rc;
                } else {
                    socklen_t linux_peer_length = sizeof(linux_peer);
                    uint32_t copy_length = address_capacity <
                            sizeof(linux_peer)
                        ? (uint32_t)address_capacity
                        : (uint32_t)sizeof(linux_peer);
                    if ((copy_length && copy_to_user(
                            t, a5, &linux_peer, copy_length) != 0) ||
                        copy_to_user(t, a6, &linux_peer_length,
                                     sizeof(uint32_t)) != 0)
                        result = -LINUX_EFAULT;
                }
            }
        }
        kfree(buffer);
        return (uint64_t)(int64_t)(result < 0
            ? (result == -LINUX_EFAULT ? result
                 : -(error > 0 ? error : LINUX_EIO)) : result);
    }
    case LINUX_X86_64_SYS_EPOLL_CREATE1:
        return (uint64_t)(int64_t)linux_epoll_create1(
            t, a1 > UINT32_MAX ? UINT32_MAX : (uint32_t)a1);
    case LINUX_X86_64_SYS_EPOLL_CTL:
        if (a1 > INT32_MAX || a3 > INT32_MAX)
            return (uint64_t)(int64_t)-LINUX_EBADF;
        return (uint64_t)(int64_t)linux_epoll_ctl(
            t, (uint32_t)a1, (int)a2, (uint32_t)a3, a4);
    case LINUX_X86_64_SYS_EPOLL_PWAIT:
        return (uint64_t)(int64_t)linux_epoll_pwait(
            t, (uint32_t)a1, a2, (int32_t)a3, (int32_t)a4, a5, a6, NULL);
    case LINUX_X86_64_SYS_CLONE:
        return linux_x86_64_clone(t, a1, a2, a3, a4, a5, saved_regs);
    case LINUX_X86_64_SYS_FORK:
        return linux_x86_64_fork(t, 17U, 0, 0, 0, 0, saved_regs);
    case LINUX_X86_64_SYS_VFORK:
        return linux_x86_64_vfork(t, LINUX_X86_64_CLONE_VM |
                                      LINUX_X86_64_CLONE_VFORK | 17U,
                                  0, 0, 0, 0, saved_regs);
    case LINUX_X86_64_SYS_CLONE3:
        return linux_x86_64_clone3(t, a1, a2, saved_regs);
    case LINUX_X86_64_SYS_GETUID:
    case LINUX_X86_64_SYS_GETEUID:
    case LINUX_X86_64_SYS_GETGID:
    case LINUX_X86_64_SYS_GETEGID:
        /* Initial Linux personality has one credential inside its VFS
         * sandbox. Device and filesystem authority remains capability-gated. */
        return 0;
    case LINUX_X86_64_SYS_ACCESS:
    case LINUX_X86_64_SYS_FACCESSAT:
    case LINUX_X86_64_SYS_FACCESSAT2: {
        uint64_t dirfd = number == LINUX_X86_64_SYS_ACCESS
            ? (uint64_t)(int64_t)LINUX_X86_64_AT_FDCWD : a1;
        uint64_t path_address = number == LINUX_X86_64_SYS_ACCESS ? a1 : a2;
        uint64_t mode = number == LINUX_X86_64_SYS_ACCESS ? a2 : a3;
        uint64_t flags = number == LINUX_X86_64_SYS_FACCESSAT2 ? a4 : 0;
        if ((mode & ~7ULL) ||
            (flags & ~(uint64_t)(LINUX_X86_64_AT_EACCESS |
                 LINUX_X86_64_AT_SYMLINK_NOFOLLOW | LINUX_X86_64_AT_EMPTY_PATH)))
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_READ))
            return (uint64_t)(int64_t)-LINUX_EACCES;
        char path[4096];
        int empty = 0;
        if (flags & LINUX_X86_64_AT_EMPTY_PATH) {
            if (copy_user_string(t, path_address, path, sizeof(path)) != 0)
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            empty = !path[0];
        }
        vfs_node_info_t info;
        int rc;
        if (empty && dirfd != (uint64_t)(int64_t)LINUX_X86_64_AT_FDCWD) {
            rc = linux_stat_fd(t, dirfd, &info);
            if (rc) return (uint64_t)(int64_t)rc;
        } else {
            if (empty) {
                uint64_t lock = linux_vfs_lock_acquire();
                memcpy(path, linux_thread_cwd(t), sizeof(path));
                linux_vfs_lock_release(lock);
                if (!linux_vfs_path_allowed(t->linux_process, path))
                    return (uint64_t)(int64_t)-LINUX_EACCES;
            } else {
                rc = linux_copy_path_at_flags(
                    t, dirfd, path_address,
                    (flags & LINUX_X86_64_AT_SYMLINK_NOFOLLOW) ? 0 : 1, path);
                if (rc) return (uint64_t)(int64_t)rc;
            }
            if (!strcmp(path, "/proc/self/maps") ||
                !strcmp(path, "/proc/thread-self/maps"))
                return (mode & 3U) ? (uint64_t)(int64_t)-LINUX_EACCES : 0;
            int proc_access = linux_proc_access_path(t, path, mode);
            if (proc_access < 0)
                return (uint64_t)(int64_t)proc_access;
            if (proc_access > 0) return 0;
            uint64_t lock = linux_vfs_lock_acquire();
            rc = vfs_stat(path, &info);
            linux_vfs_lock_release(lock);
            if (rc) return (uint64_t)(int64_t)-LINUX_ENOENT;
        }
        if ((mode & 2U) &&
            !(t->linux_process->vfs_rights & THREAD_LINUX_VFS_WRITE))
            return (uint64_t)(int64_t)-LINUX_EACCES;
        if ((mode & 1U) && !(info.mode & 0111U))
            return (uint64_t)(int64_t)-LINUX_EACCES;
        return 0;
    }
    case LINUX_X86_64_SYS_CHMOD: {
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_WRITE))
            return (uint64_t)(int64_t)-LINUX_EACCES;
        char path[4096];
        int path_rc = linux_copy_path_at(
            t, (uint64_t)(int64_t)LINUX_X86_64_AT_FDCWD, a1, path);
        if (path_rc != 0) return (uint64_t)(int64_t)path_rc;
        if (!linux_vfs_write_path_allowed(t->linux_process, path))
            return (uint64_t)(int64_t)-LINUX_EACCES;
        uint64_t lock_flags = linux_vfs_lock_acquire();
        int rc = vfs_chmod(path, (uint32_t)a2 & 07777U);
        linux_vfs_lock_release(lock_flags);
        return rc == 0 ? 0 : (uint64_t)(int64_t)-LINUX_EIO;
    }
    case LINUX_X86_64_SYS_FCHMOD: {
        if (a1 >= LINUX_FD_LIMIT ||
            (!t->linux_process->fds[a1] && !t->linux_process->dir_fds[a1]))
            return (uint64_t)(int64_t)-LINUX_EBADF;
        /* File modes are informational in this single-credential personality.
         * Path-based chmod updates the final lwext4 inode. */
        return 0;
    }
    case LINUX_X86_64_SYS_FCHMODAT: {
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_WRITE))
            return (uint64_t)(int64_t)-LINUX_EACCES;
        /* The legacy fchmodat syscall has no flags argument on x86-64; mlibc
         * passes only three arguments and leaves a4 undefined. */
        char path[4096];
        int path_rc = linux_copy_path_at(t, a1, a2, path);
        if (path_rc != 0) return (uint64_t)(int64_t)path_rc;
        if (!linux_vfs_write_path_allowed(t->linux_process, path))
            return (uint64_t)(int64_t)-LINUX_EACCES;
        uint64_t lock_flags = linux_vfs_lock_acquire();
        int rc = vfs_chmod(path, (uint32_t)a3 & 07777U);
        linux_vfs_lock_release(lock_flags);
        return rc == 0 ? 0 : (uint64_t)(int64_t)-LINUX_EIO;
    }
    case LINUX_X86_64_SYS_GETCWD: {
        if (!a2) return (uint64_t)(int64_t)-LINUX_EINVAL;
        char cwd[4096];
        uint64_t flags = linux_vfs_lock_acquire();
        memcpy(cwd, linux_thread_cwd(t), sizeof(cwd));
        linux_vfs_lock_release(flags);
        size_t length = strlen(cwd) + 1;
        if (length > a2) return (uint64_t)(int64_t)-LINUX_ERANGE;
        /* The Linux getcwd syscall returns the buffer length including the
         * NUL, not the user pointer. glibc's wrapper rejects a pointer return
         * whose low 32 bits look negative on a high stack. */
        return copy_to_user(t, a1, cwd, length) == 0
                   ? (uint64_t)length
                   : (uint64_t)(int64_t)-LINUX_EFAULT;
    }
    case LINUX_X86_64_SYS_CHDIR: {
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_READ))
            return (uint64_t)(int64_t)-LINUX_EACCES;
        char path[4096];
        int path_rc = linux_copy_path_at(
            t, (uint64_t)(int64_t)LINUX_X86_64_AT_FDCWD, a1, path);
        if (path_rc != 0) return (uint64_t)(int64_t)path_rc;
        vfs_node_info_t info;
        uint64_t flags = linux_vfs_lock_acquire();
        int rc = vfs_stat(path, &info);
        if (rc == 0 && (info.flags & VFS_NODE_DIRECTORY))
            memcpy(linux_thread_cwd(t), path, strlen(path) + 1);
        linux_vfs_lock_release(flags);
        if (rc != 0) return (uint64_t)(int64_t)-LINUX_ENOENT;
        if (!(info.flags & VFS_NODE_DIRECTORY))
            return (uint64_t)(int64_t)-LINUX_ENOTDIR;
        return 0;
    }
    case LINUX_X86_64_SYS_FCHDIR: {
        if (!t->linux_process || a1 >= THREAD_LINUX_FD_LIMIT ||
            (a1 < 3 &&
             !linux_fd_in_use(t->linux_process, (uint32_t)a1)))
            return (uint64_t)(int64_t)-LINUX_EBADF;
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_READ))
            return (uint64_t)(int64_t)-LINUX_EACCES;
        thread_linux_process_t *process = t->linux_process;
        uint64_t process_flags = spin_lock_irqsave(&process->lock);
        vfs_dir_t *directory = process->dir_fds[a1];
        if (!directory) {
            int fd_exists = process->fds[a1] || process->sockets[a1];
            spin_unlock_irqrestore(&process->lock, process_flags);
            return (uint64_t)(int64_t)(fd_exists ? -20 : -LINUX_EBADF);
        }
        char path[4096];
        vfs_node_info_t info;
        int retain_rc = vfs_dir_retain(directory);
        int rc = retain_rc == 0
            ? vfs_dir_path(directory, path, sizeof(path)) : -1;
        spin_unlock_irqrestore(&process->lock, process_flags);
        if (rc == 0) {
            uint64_t vfs_flags =
                linux_vfs_lock_acquire();
            rc = vfs_stat(path, &info);
            linux_vfs_lock_release(vfs_flags);
        }
        if (retain_rc == 0) {
            uint64_t vfs_flags =
                linux_vfs_lock_acquire();
            (void)vfs_closedir(directory);
            linux_vfs_lock_release(vfs_flags);
        }
        if (rc == 0 && (info.flags & VFS_NODE_DIRECTORY)) {
            process_flags = spin_lock_irqsave(&process->lock);
            memcpy(process->cwd, path, strlen(path) + 1);
            spin_unlock_irqrestore(&process->lock, process_flags);
        }
        if (rc != 0) return (uint64_t)(int64_t)-LINUX_EIO;
        return (info.flags & VFS_NODE_DIRECTORY)
                   ? 0 : (uint64_t)(int64_t)-20;
    }
    case LINUX_X86_64_SYS_ARCH_PRCTL:
        if (a1 == LINUX_X86_64_ARCH_SET_FS) {
            if (a2 >= 0x0000800000000000ULL ||
                (a2 && !user_range(t, a2, 1, 0)))
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            t->fs_base = a2;
            /* Mirror Linux: a forced FS-base update clears the selector so a
             * later context switch restores the base from IA32_FS_BASE rather
             * than from a stale GDT/LDT descriptor. */
            t->x86_fs_selector = 0;
            uint16_t fs_null = 0;
            __asm__ volatile("movw %0, %%fs" : : "r"(fs_null) : "memory");
            wrmsr(LINUX_IA32_FS_BASE, a2);
            return 0;
        }
        if (a1 == LINUX_X86_64_ARCH_GET_FS)
            return copy_to_user(t, a2, &t->fs_base, sizeof(t->fs_base)) == 0
                       ? 0 : (uint64_t)(int64_t)-LINUX_EFAULT;
        if (a1 == LINUX_X86_64_ARCH_SET_GS) {
            /* Wine's new WoW64 keeps the 64-bit TEB in the user GS base and
             * switches it per thread with arch_prctl(ARCH_SET_GS). */
            if (a2 >= 0x0000800000000000ULL ||
                (a2 && !user_range(t, a2, 1, 0)))
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            t->gs_base = a2;
            wrmsr(LINUX_IA32_KERNEL_GS_BASE, a2);
            return 0;
        }
        if (a1 == LINUX_X86_64_ARCH_GET_GS)
            return copy_to_user(t, a2, &t->gs_base, sizeof(t->gs_base)) == 0
                       ? 0 : (uint64_t)(int64_t)-LINUX_EFAULT;
        return (uint64_t)(int64_t)-LINUX_EINVAL;
    case LINUX_X86_64_SYS_MODIFY_LDT:
        return (uint64_t)x86_modify_ldt(t, (uint32_t)a1, a2, a3);
    case LINUX_X86_64_SYS_MKDIR:
    case LINUX_X86_64_SYS_MKDIRAT: {
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_WRITE))
            return (uint64_t)(int64_t)-LINUX_EACCES;
        uint64_t dirfd = number == LINUX_X86_64_SYS_MKDIR
                             ? (uint64_t)(int64_t)LINUX_X86_64_AT_FDCWD
                             : a1;
        uint64_t path_address = number == LINUX_X86_64_SYS_MKDIR ? a1 : a2;
        char path[4096];
        int path_rc = linux_copy_path_at_flags(t, dirfd, path_address, 0, path);
        if (path_rc != 0) return (uint64_t)(int64_t)path_rc;
        if (!linux_vfs_write_path_allowed(t->linux_process, path))
            return (uint64_t)(int64_t)-LINUX_EACCES;
        uint64_t lock_flags = linux_vfs_lock_acquire();
        vfs_node_info_t existing;
        if (vfs_stat(path, &existing) == 0) {
            linux_vfs_lock_release(lock_flags);
            return (uint64_t)(int64_t)-LINUX_EEXIST;
        }
        int rc = vfs_mkdir(path);
        linux_vfs_lock_release(lock_flags);
        return rc == 0 ? 0 : (uint64_t)(int64_t)-LINUX_ENOENT;
    }
    case LINUX_X86_64_SYS_UNLINK:
    case LINUX_X86_64_SYS_RMDIR:
    case LINUX_X86_64_SYS_UNLINKAT: {
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_WRITE))
            return (uint64_t)(int64_t)-LINUX_EACCES;
        uint64_t dirfd, path_address;
        uint64_t flags = 0;
        if (number == LINUX_X86_64_SYS_UNLINKAT) {
            dirfd = a1;
            path_address = a2;
            flags = a3;
        } else {
            dirfd = (uint64_t)(int64_t)LINUX_X86_64_AT_FDCWD;
            path_address = a1;
            if (number == LINUX_X86_64_SYS_RMDIR)
                flags = LINUX_X86_64_AT_REMOVEDIR;
        }
        if (flags & ~LINUX_X86_64_AT_REMOVEDIR)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        char path[4096];
        int path_rc = linux_copy_path_at_flags(t, dirfd, path_address, 0, path);
        if (path_rc != 0) return (uint64_t)(int64_t)path_rc;
        if (!linux_vfs_write_path_allowed(t->linux_process, path))
            return (uint64_t)(int64_t)-LINUX_EACCES;
        vfs_node_info_t info;
        uint64_t lock_flags = linux_vfs_lock_acquire();
        int stat_rc = vfs_stat(path, &info);
        if (stat_rc != 0) {
            linux_vfs_lock_release(lock_flags);
            return (uint64_t)(int64_t)-LINUX_ENOENT;
        }
        int is_directory = (info.flags & VFS_NODE_DIRECTORY) != 0;
        if (is_directory != ((flags & LINUX_X86_64_AT_REMOVEDIR) != 0)) {
            linux_vfs_lock_release(lock_flags);
            return (uint64_t)(int64_t)-(is_directory ? LINUX_EISDIR
                                                    : LINUX_ENOTDIR);
        }
        int rc = vfs_unlink(path);
        linux_vfs_lock_release(lock_flags);
        return rc == 0 ? 0 : (uint64_t)(int64_t)-LINUX_EIO;
    }
    case LINUX_X86_64_SYS_RENAME:
    case LINUX_X86_64_SYS_RENAMEAT:
    case LINUX_X86_64_SYS_RENAMEAT2: {
        if (number == LINUX_X86_64_SYS_RENAMEAT2 && a5 > 1U)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_WRITE))
            return (uint64_t)(int64_t)-LINUX_EACCES;
        uint64_t old_dirfd, old_address, new_dirfd, new_address;
        if (number == LINUX_X86_64_SYS_RENAME) {
            old_dirfd = new_dirfd =
                (uint64_t)(int64_t)LINUX_X86_64_AT_FDCWD;
            old_address = a1;
            new_address = a2;
        } else {
            old_dirfd = a1;
            old_address = a2;
            new_dirfd = a3;
            new_address = a4;
        }
        char *paths = kmalloc(8192);
        if (!paths) return (uint64_t)(int64_t)-LINUX_ENOMEM;
        char *old_path = paths;
        char *new_path = paths + 4096;
        int old_rc = linux_copy_path_at_flags(
            t, old_dirfd, old_address, 0, old_path);
        if (old_rc != 0) {
            kfree(paths);
            return (uint64_t)(int64_t)old_rc;
        }
        int new_rc = linux_copy_path_at_flags(
            t, new_dirfd, new_address, 0, new_path);
        if (new_rc != 0) {
            kfree(paths);
            return (uint64_t)(int64_t)new_rc;
        }
        if (!linux_vfs_write_path_allowed(t->linux_process, old_path) ||
            !linux_vfs_write_path_allowed(t->linux_process, new_path)) {
            kfree(paths);
            return (uint64_t)(int64_t)-LINUX_EACCES;
        }
        uint64_t lock_flags = linux_vfs_lock_acquire();
        int rc = number == LINUX_X86_64_SYS_RENAMEAT2 && (a5 & 1U)
            ? vfs_rename_noreplace(old_path, new_path)
            : vfs_rename(old_path, new_path);
        linux_vfs_lock_release(lock_flags);
        kfree(paths);
        return rc == 0 ? 0 : (uint64_t)(int64_t)-
            (rc == VFS_RENAME_EXISTS ? LINUX_EEXIST :
             rc == VFS_RENAME_CROSS_DEVICE ? LINUX_EXDEV : LINUX_ENOENT);
    }
    case LINUX_X86_64_SYS_STATFS: {
        if (!t->linux_process ||
            !(t->linux_process->vfs_rights & THREAD_LINUX_VFS_READ))
            return (uint64_t)(int64_t)-LINUX_EACCES;
        if (!user_range(t, a2, sizeof(linux_statfs_t), 1))
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        char path[4096];
        int path_rc = linux_copy_path_at(
            t, (uint64_t)(int64_t)LINUX_X86_64_AT_FDCWD, a1, path);
        if (path_rc) return (uint64_t)(int64_t)path_rc;
        vfs_fs_info_t info;
        uint64_t lock_flags = linux_vfs_lock_acquire();
        int rc = vfs_statfs(path, &info);
        linux_vfs_lock_release(lock_flags);
        if (rc != 0) return (uint64_t)(int64_t)-LINUX_ENOENT;
        linux_statfs_t result;
        linux_statfs_from_vfs(&info, &result);
        return copy_to_user(t, a2, &result, sizeof(result)) == 0
                   ? 0 : (uint64_t)(int64_t)-LINUX_EFAULT;
    }
    case LINUX_X86_64_SYS_FSTATFS: {
        if (!t->linux_process ||
            !(t->linux_process->vfs_rights & THREAD_LINUX_VFS_READ))
            return (uint64_t)(int64_t)-LINUX_EACCES;
        if (!user_range(t, a2, sizeof(linux_statfs_t), 1))
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        if (a1 >= THREAD_LINUX_FD_LIMIT ||
            (a1 < 3 && !linux_fd_in_use(t->linux_process, (uint32_t)a1)))
            return (uint64_t)(int64_t)-LINUX_EBADF;
        thread_linux_process_t *process = t->linux_process;
        uint64_t process_flags = spin_lock_irqsave(&process->lock);
        vfs_file_t *file = process->fds[a1];
        vfs_dir_t *directory = process->dir_fds[a1];
        if (file && vfs_file_retain(file) != 0) file = 0;
        if (!file && directory && vfs_dir_retain(directory) != 0)
            directory = 0;
        int socket_fd = process->sockets[a1] != 0;
        spin_unlock_irqrestore(&process->lock, process_flags);
        if (socket_fd) return (uint64_t)(int64_t)-LINUX_EINVAL;
        vfs_fs_info_t info;
        int rc = -1;
        uint64_t lock_flags = linux_vfs_lock_acquire();
        if (file) {
            rc = vfs_fstatfs(file, &info);
            (void)vfs_close(file);
        } else if (directory) {
            char path[4096];
            rc = vfs_dir_path(directory, path, sizeof(path));
            if (rc == 0) rc = vfs_statfs(path, &info);
            (void)vfs_closedir(directory);
        }
        linux_vfs_lock_release(lock_flags);
        if (rc != 0) return (uint64_t)(int64_t)-LINUX_EBADF;
        linux_statfs_t result;
        linux_statfs_from_vfs(&info, &result);
        return copy_to_user(t, a2, &result, sizeof(result)) == 0
                   ? 0 : (uint64_t)(int64_t)-LINUX_EFAULT;
    }
    case LINUX_X86_64_SYS_STATX: {
        const uint64_t allowed_flags = LINUX_X86_64_AT_SYMLINK_NOFOLLOW |
            LINUX_X86_64_AT_NO_AUTOMOUNT | LINUX_X86_64_AT_EMPTY_PATH |
            LINUX_X86_64_AT_STATX_SYNC_TYPE;
        if ((a3 & ~allowed_flags) ||
            (a3 & LINUX_X86_64_AT_STATX_SYNC_TYPE) ==
                LINUX_X86_64_AT_STATX_SYNC_TYPE)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_READ))
            return (uint64_t)(int64_t)-LINUX_EACCES;

        char supplied_path[4096];
        if (copy_user_string(t, a2, supplied_path,
                             sizeof(supplied_path)) != 0)
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        vfs_node_info_t info = {0};
        int rc = 0;
        int error = LINUX_ENOENT;
        if (!supplied_path[0]) {
            if (!(a3 & LINUX_X86_64_AT_EMPTY_PATH))
                return (uint64_t)(int64_t)-LINUX_ENOENT;
            if (a1 == (uint64_t)(int64_t)LINUX_X86_64_AT_FDCWD) {
                uint64_t flags = linux_vfs_lock_acquire();
                memcpy(supplied_path, linux_thread_cwd(t), sizeof(supplied_path));
                if (!linux_vfs_path_allowed(t->linux_process, supplied_path)) {
                    linux_vfs_lock_release(flags);
                    return (uint64_t)(int64_t)-LINUX_EACCES;
                }
                rc = vfs_stat(supplied_path, &info);
                linux_vfs_lock_release(flags);
            } else {
                rc = linux_stat_fd(t, a1, &info);
                if (rc < 0) return (uint64_t)(int64_t)rc;
            }
        } else {
            int path_rc = linux_copy_path_at_flags(
                t, a1, a2,
                (a3 & LINUX_X86_64_AT_SYMLINK_NOFOLLOW) ? 0 : 1,
                supplied_path);
            if (path_rc != 0) return (uint64_t)(int64_t)path_rc;
            int proc_rc = linux_proc_stat_path(
                t, supplied_path,
                (a3 & LINUX_X86_64_AT_SYMLINK_NOFOLLOW) ? 0 : 1, &info);
            if (proc_rc > 0) {
                rc = 0;
            } else if (proc_rc < 0) {
                return (uint64_t)(int64_t)proc_rc;
            } else {
                uint64_t lock_flags = linux_vfs_lock_acquire();
                rc = vfs_stat(supplied_path, &info);
                linux_vfs_lock_release(lock_flags);
            }
        }
        if (rc != 0) return (uint64_t)(int64_t)-error;
        linux_tmp_directory_mode_override(supplied_path, &info);
        linux_statx_t result;
        rc = linux_statx_from_info(&info, 1, &result);
        if (rc != 0) return (uint64_t)(int64_t)rc;
        return copy_to_user(t, a5, &result, sizeof(result)) == 0
            ? 0 : (uint64_t)(int64_t)-LINUX_EFAULT;
    }
    case LINUX_X86_64_SYS_STAT:
    case LINUX_X86_64_SYS_NEWFSTATAT: {
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_READ))
            return (uint64_t)(int64_t)-LINUX_EACCES;
        uint64_t path_address, output_address, flags, dirfd;
        if (number == LINUX_X86_64_SYS_STAT) {
            dirfd = (uint64_t)(int64_t)LINUX_X86_64_AT_FDCWD;
            path_address = a1;
            output_address = a2;
            flags = 0;
        } else {
            dirfd = a1;
            path_address = a2;
            output_address = a3;
            flags = a4;
        }
        const uint64_t allowed_flags =
            LINUX_X86_64_AT_SYMLINK_NOFOLLOW |
            LINUX_X86_64_AT_NO_AUTOMOUNT | LINUX_X86_64_AT_EMPTY_PATH;
        if (flags & ~allowed_flags)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        char path[4096];
        int empty_path = 0;
        if (number == LINUX_X86_64_SYS_NEWFSTATAT) {
            if (copy_user_string(t, path_address, path, sizeof(path)) != 0)
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            empty_path = path[0] == '\0';
        }
        vfs_node_info_t info = {0};
        int rc = 0;
        int error = LINUX_ENOENT;
        if (empty_path) {
            if (!(flags & LINUX_X86_64_AT_EMPTY_PATH))
                return (uint64_t)(int64_t)-LINUX_ENOENT;
            if (dirfd == (uint64_t)(int64_t)LINUX_X86_64_AT_FDCWD) {
                uint64_t lock_flags = linux_vfs_lock_acquire();
                memcpy(path, linux_thread_cwd(t), sizeof(path));
                if (!linux_vfs_path_allowed(t->linux_process, path)) {
                    linux_vfs_lock_release(lock_flags);
                    return (uint64_t)(int64_t)-LINUX_EACCES;
                }
                rc = vfs_stat(path, &info);
                linux_vfs_lock_release(lock_flags);
            } else {
                rc = linux_stat_fd(t, dirfd, &info);
                if (rc < 0) return (uint64_t)(int64_t)rc;
            }
        } else {
            int path_rc = linux_copy_path_at_flags(
                t, dirfd, path_address,
                (flags & LINUX_X86_64_AT_SYMLINK_NOFOLLOW) ? 0 : 1, path);
            if (path_rc != 0) return (uint64_t)(int64_t)path_rc;
            int proc_rc = linux_proc_stat_path(
                t, path,
                (flags & LINUX_X86_64_AT_SYMLINK_NOFOLLOW) ? 0 : 1, &info);
            if (proc_rc > 0) {
                rc = 0;
            } else if (proc_rc < 0) {
                return (uint64_t)(int64_t)proc_rc;
            } else {
                uint64_t lock_flags = linux_vfs_lock_acquire();
                rc = vfs_stat(path, &info);
                linux_vfs_lock_release(lock_flags);
            }
        }
        if (rc != 0) return (uint64_t)(int64_t)-error;
        if (!empty_path) linux_tmp_directory_mode_override(path, &info);
        linux_x86_64_stat_t stat;
        rc = linux_stat_from_info(&info, 1, &stat);
        if (rc != 0) return (uint64_t)(int64_t)rc;
        return copy_to_user(t, output_address, &stat, sizeof(stat)) == 0
                   ? 0 : (uint64_t)(int64_t)-LINUX_EFAULT;
    }
    case LINUX_X86_64_SYS_FSTAT: {
        vfs_node_info_t info;
        int rc = linux_stat_fd(t, a1, &info);
        if (rc) return (uint64_t)(int64_t)rc;
        linux_x86_64_stat_t stat;
        /* Backends that have no inode (FAT) must use the same stable fallback
         * for path stat and descriptor fstat; otherwise Wine's server-dir
         * identity check compares inode 1 against the fd number. */
        rc = linux_stat_from_info(&info, 1, &stat);
        if (rc) return (uint64_t)(int64_t)rc;
        if ((info.mode & 0170000U) == LINUX_S_IFCHR && a1 < 3) {
            stat.st_dev = 1;
            stat.st_rdev = (5U << 8) | (a1 == 0 ? 0U : 1U);
        }
        return copy_to_user(t, a2, &stat, sizeof(stat)) == 0
            ? 0 : (uint64_t)(int64_t)-LINUX_EFAULT;
    }
    case LINUX_X86_64_SYS_IOCTL:
        return (uint64_t)(int64_t)linux_device_ioctl(t, a1, a2, a3);
    case LINUX_X86_64_SYS_MLOCK:
    case LINUX_X86_64_SYS_MUNLOCK:
        return (uint64_t)(int64_t)linux_memory_lock(
            t, a1, a2, number == LINUX_X86_64_SYS_MUNLOCK);
    case LINUX_X86_64_SYS_MEMFD_CREATE: {
        char name[250];
        if (a2 & ~(LINUX_MFD_CLOEXEC | LINUX_MFD_ALLOW_SEALING))
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        if (copy_user_string(t, a1, name, sizeof(name)) != 0)
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        vfs_file_t *file = NULL;
        if (vfs_create_memfd(VFS_OPEN_READ | VFS_OPEN_WRITE, &file) != 0)
            return (uint64_t)(int64_t)-LINUX_ENOMEM;
        if (a2 & LINUX_MFD_ALLOW_SEALING) (void)vfs_memfd_enable_sealing(file);
        thread_linux_process_t *process = t->linux_process;
        uint64_t process_flags = spin_lock_irqsave(&process->lock);
        uint32_t fd = 3;
        while (fd < THREAD_LINUX_FD_LIMIT && linux_fd_in_use(process, fd))
            ++fd;
        if (fd < THREAD_LINUX_FD_LIMIT) {
            process->fds[fd] = file;
            process->fd_open_flags[fd] = LINUX_X86_64_O_RDWR;
            process->fd_flags[fd] = (a2 & LINUX_MFD_CLOEXEC) ? 1U : 0U;
        }
        spin_unlock_irqrestore(&process->lock, process_flags);
        if (fd == THREAD_LINUX_FD_LIMIT) {
            uint64_t vfs_flags = linux_vfs_lock_acquire();
            (void)vfs_close(file);
            linux_vfs_lock_release(vfs_flags);
            return (uint64_t)(int64_t)-LINUX_ENOMEM;
        }
        return fd;
    }
    case LINUX_X86_64_SYS_READLINK:
    case LINUX_X86_64_SYS_READLINKAT: {
        uint64_t dirfd, path_address, buffer_address, size;
        if (number == LINUX_X86_64_SYS_READLINK) {
            dirfd = (uint64_t)(int64_t)LINUX_X86_64_AT_FDCWD;
            path_address = a1;
            buffer_address = a2;
            size = a3;
        } else {
            dirfd = a1;
            path_address = a2;
            buffer_address = a3;
            size = a4;
        }
        return linux_x86_64_readlink(t, dirfd, path_address,
                                     buffer_address, size);
    }
    case LINUX_X86_64_SYS_SYMLINK:
    case LINUX_X86_64_SYS_SYMLINKAT: {
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_WRITE))
            return (uint64_t)(int64_t)-LINUX_EACCES;
        uint64_t dirfd, target_address, link_address;
        if (number == LINUX_X86_64_SYS_SYMLINK) {
            dirfd = (uint64_t)(int64_t)LINUX_X86_64_AT_FDCWD;
            target_address = a1;
            link_address = a2;
        } else {
            target_address = a1;
            dirfd = a2;
            link_address = a3;
        }
        char *target = kmalloc(4096);
        char *path = kmalloc(4096);
        if (!target || !path) {
            if (target) kfree(target);
            if (path) kfree(path);
            return (uint64_t)(int64_t)-LINUX_ENOMEM;
        }
        if (copy_user_string(t, target_address, target, 4096) != 0) {
            kfree(target);
            kfree(path);
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        }
        if (!target[0]) {
            kfree(target);
            kfree(path);
            return (uint64_t)(int64_t)-LINUX_ENOENT;
        }
        int path_rc = linux_copy_path_at_flags(t, dirfd, link_address, 0, path);
        if (path_rc != 0) {
            kfree(target);
            kfree(path);
            return (uint64_t)(int64_t)path_rc;
        }
        if (!linux_vfs_write_path_allowed(t->linux_process, path)) {
            kfree(target);
            kfree(path);
            return (uint64_t)(int64_t)-LINUX_EACCES;
        }
        uint64_t lock_flags = linux_vfs_lock_acquire();
        vfs_node_info_t existing;
        int result = 0;
        if (vfs_stat(path, &existing) == 0) {
            result = -LINUX_EEXIST;
        } else {
            char *parent = kmalloc(4096);
            if (!parent) result = -LINUX_ENOMEM;
            else {
                size_t path_length = strlen(path);
                memcpy(parent, path, path_length + 1);
                char *slash = 0;
                for (char *cursor = parent + path_length; cursor > parent;
                     --cursor) {
                    if (cursor[-1] == '/') {
                        slash = cursor - 1;
                        break;
                    }
                }
                if (!slash) {
                    result = -LINUX_EINVAL;
                } else {
                    *slash = '\0';
                    if (!parent[0]) {
                        parent[0] = '/';
                        parent[1] = '\0';
                    }
                    if (vfs_stat(parent, &existing) != 0)
                        result = -LINUX_ENOENT;
                    else if (!(existing.flags & VFS_NODE_DIRECTORY))
                        result = -LINUX_ENOTDIR;
                    else
                        result = vfs_symlink(target, path) == 0
                                     ? 0 : -LINUX_EIO;
                }
                kfree(parent);
            }
        }
        linux_vfs_lock_release(lock_flags);
        kfree(target);
        kfree(path);
        return (uint64_t)(int64_t)result;
    }
    case LINUX_X86_64_SYS_OPEN:
    case LINUX_X86_64_SYS_OPENAT: {
        uint64_t path_address, flags, dirfd;
        if (number == LINUX_X86_64_SYS_OPEN) {
            path_address = a1;
            flags = a2;
            dirfd = (uint64_t)(int64_t)LINUX_X86_64_AT_FDCWD;
        } else {
            dirfd = a1;
            path_address = a2;
            flags = a3;
        }
        const uint64_t allowed = 3ULL | LINUX_X86_64_O_CREAT |
                                 LINUX_X86_64_O_EXCL |
                                 LINUX_X86_64_O_TRUNC |
                                 LINUX_X86_64_O_APPEND |
                                 LINUX_X86_64_O_CLOEXEC |
                                 LINUX_X86_64_O_LARGEFILE |
                                 LINUX_X86_64_O_DIRECTORY |
                                 LINUX_X86_64_O_NOFOLLOW |
                                 LINUX_X86_64_O_NONBLOCK;
        if ((flags & ~allowed) || (flags & 3ULL) == 3ULL ||
            ((flags & (LINUX_X86_64_O_TRUNC | LINUX_X86_64_O_APPEND)) &&
             !(flags & 3ULL)))
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        uint32_t vflags = 0;
        if ((flags & 3ULL) != LINUX_X86_64_O_WRONLY)
            vflags |= VFS_OPEN_READ;
        if (flags & 3ULL) vflags |= VFS_OPEN_WRITE;
        if (flags & LINUX_X86_64_O_CREAT) vflags |= VFS_OPEN_CREATE;
        if (flags & LINUX_X86_64_O_TRUNC) vflags |= VFS_OPEN_TRUNCATE;
        if (flags & LINUX_X86_64_O_APPEND) vflags |= VFS_OPEN_APPEND;
        uint8_t required_rights = 0;
        if (vflags & VFS_OPEN_READ) required_rights |= THREAD_LINUX_VFS_READ;
        if (vflags & VFS_OPEN_WRITE) required_rights |= THREAD_LINUX_VFS_WRITE;
        /* O_CREAT mutates the namespace even when the returned descriptor is
         * opened O_RDONLY, so creation still needs explicit write authority. */
        if (flags & LINUX_X86_64_O_CREAT)
            required_rights |= THREAD_LINUX_VFS_WRITE;
        if ((t->linux_process->vfs_rights & required_rights) != required_rights)
            return (uint64_t)(int64_t)-LINUX_EACCES;
        /* Keep the full Linux pathname bound off the small per-thread kernel
         * stack: filesystem backends may need their own path and metadata
         * frames while openat is on the syscall stack. */
        char *path = kmalloc(4096);
        if (!path) return (uint64_t)(int64_t)-LINUX_ENOMEM;
        int path_rc = linux_copy_path_at_flags(
            t, dirfd, path_address,
            (flags & LINUX_X86_64_O_NOFOLLOW) ? 0 : 1, path);
        if (path_rc != 0) {
            kfree(path);
            return (uint64_t)(int64_t)path_rc;
        }
        int proc_maps = strcmp(path, "/proc/self/maps") == 0 ||
                        strcmp(path, "/proc/thread-self/maps") == 0;
        if (proc_maps && (flags & (3ULL | LINUX_X86_64_O_CREAT |
                LINUX_X86_64_O_TRUNC | LINUX_X86_64_O_APPEND |
                LINUX_X86_64_O_DIRECTORY))) {
            kfree(path);
            return (uint64_t)(int64_t)-LINUX_EACCES;
        }

        linux_proc_path_t proc_path;
        int proc_special = proc_maps ? 0 :
            linux_proc_parse_path(t, path, &proc_path);
        if (proc_special && linux_proc_kind_is_directory(proc_path.kind) &&
            (flags & 3ULL) == 0 &&
            !(flags & (LINUX_X86_64_O_CREAT | LINUX_X86_64_O_TRUNC |
                       LINUX_X86_64_O_APPEND))) {
            /* Directory opens are served by the synthetic /proc VFS mount;
             * the procfile special case only handles read-only files. */
            proc_special = 0;
        }
        if (proc_special && (flags & (3ULL | LINUX_X86_64_O_CREAT |
                LINUX_X86_64_O_TRUNC | LINUX_X86_64_O_APPEND |
                LINUX_X86_64_O_DIRECTORY))) {
            kfree(path);
            return (uint64_t)(int64_t)-LINUX_EACCES;
        }
        if (proc_special && proc_path.kind == LINUX_PROC_EXE &&
            (flags & LINUX_X86_64_O_NOFOLLOW)) {
            kfree(path);
            return (uint64_t)(int64_t)-LINUX_ELOOP;
        }
        if (proc_special && linux_proc_kind_is_directory(proc_path.kind)) {
            kfree(path);
            return (uint64_t)(int64_t)-LINUX_EACCES;
        }
        if (strcmp(path, "/dev/udmabuf") == 0)
            kprintf("linux /dev/udmabuf open: thread=%s\n",
                    t && t->name ? t->name : "?");
        int drm_node_open = strcmp(path, "/dev/dri/renderD128") == 0;
        if ((required_rights & THREAD_LINUX_VFS_WRITE) &&
            strcmp(path, "/dev/udmabuf") != 0 && !drm_node_open &&
            !linux_vfs_write_path_allowed(t->linux_process, path)) {
            kfree(path);
            return (uint64_t)(int64_t)-LINUX_EACCES;
        }
        vfs_file_t *file = 0;
        vfs_dir_t *directory = 0;
        uint64_t lock_flags = (proc_maps || proc_special) ? 0
                                                          : linux_vfs_lock_acquire();
        vfs_node_info_t node;
        int stat_result = -1;
        int is_directory = 0;
        int open_result;
        /* Ordinary read-only opens of existing files do not need the
         * pre-open vfs_stat. vfs_open's own path walk is authoritative for
         * regular files, and a failed open falls back to opendir for the
         * read-only-directory case. Only an exact O_RDONLY access mode with
         * O_CLOEXEC/O_LARGEFILE/O_NONBLOCK may take this path; O_CREAT,
         * O_EXCL, O_NOFOLLOW, O_DIRECTORY, O_TRUNC/O_APPEND, write modes and
         * proc/proc_special keep the full pre-stat validation path. */
        uint64_t fast_read_flags = LINUX_X86_64_O_CLOEXEC |
                                   LINUX_X86_64_O_LARGEFILE |
                                   LINUX_X86_64_O_NONBLOCK;
        int fast_read_open = !proc_maps && !proc_special &&
            (flags & 3ULL) == 0 && (flags & ~fast_read_flags) == 0;
        uint64_t drm_node_rejected_flags = LINUX_X86_64_O_CREAT |
            LINUX_X86_64_O_EXCL | LINUX_X86_64_O_TRUNC |
            LINUX_X86_64_O_APPEND | LINUX_X86_64_O_DIRECTORY |
            LINUX_X86_64_O_NOFOLLOW;
        if (drm_node_open && (flags & drm_node_rejected_flags) == 0) {
            /* The render node is not discoverable through VFS yet, but the
             * Linux open path recognizes its exact path while the DRM ABI is
             * being brought up. VFS open still resolves the node mount. */
            open_result = vfs_open(path, vflags, &file);
        } else if (proc_maps) {
            open_result = linux_proc_maps_open(t, &file);
        } else if (proc_special) {
            open_result = linux_proc_open_path(t, &proc_path, flags, &file);
        } else if (fast_read_open) {
            open_result = vfs_open(path, vflags, &file);
            if (open_result != 0) {
                /* A read-only open of a directory returns a directory fd.
                 * The VFS backends reject directories through vfs_open, so
                 * try opendir only after that failure; no extra pre-stat. */
                open_result = vfs_opendir(path, &directory);
            }
        } else {
            stat_result = vfs_stat(path, &node);
            is_directory = stat_result == 0 &&
                           (node.flags & VFS_NODE_DIRECTORY);
            if ((flags & (LINUX_X86_64_O_CREAT | LINUX_X86_64_O_EXCL)) ==
                    (LINUX_X86_64_O_CREAT | LINUX_X86_64_O_EXCL) &&
                stat_result == 0) {
                open_result = -2;
            } else if ((flags & LINUX_X86_64_O_NOFOLLOW) && stat_result == 0 &&
                       (node.mode & LINUX_MODE_TYPE_MASK) ==
                           LINUX_MODE_SYMLINK) {
                open_result = -3;
            } else if (is_directory) {
                if ((flags & 3ULL) != 0 ||
                    (flags & (LINUX_X86_64_O_CREAT | LINUX_X86_64_O_TRUNC |
                              LINUX_X86_64_O_APPEND))) {
                    open_result = -1;
                } else {
                    open_result = vfs_opendir(path, &directory);
                }
            } else if ((flags & LINUX_X86_64_O_DIRECTORY) ||
                       (stat_result != 0 &&
                        !(flags & LINUX_X86_64_O_CREAT))) {
                open_result = -1;
            } else {
                open_result = vfs_open(path, vflags, &file);
            }
        }
        if (open_result == 0 && (flags & LINUX_X86_64_O_NONBLOCK)) {
            vfs_file_set_nonblocking(file, 1);
            vfs_dir_set_nonblocking(directory, 1);
        }
        if (!proc_maps && !proc_special)
            linux_vfs_lock_release(lock_flags);
        if (open_result != 0) {
            kfree(path);
            if (proc_maps || proc_special)
                return (uint64_t)(int64_t)open_result;
            if (open_result == -2)
                return (uint64_t)(int64_t)-LINUX_EEXIST;
            if (open_result == -3)
                return (uint64_t)(int64_t)-LINUX_ELOOP;
            if (is_directory && (flags & 3ULL))
                return (uint64_t)(int64_t)-LINUX_EISDIR;
            if ((flags & LINUX_X86_64_O_DIRECTORY) && !is_directory &&
                stat_result == 0)
                return (uint64_t)(int64_t)-LINUX_ENOTDIR;
            return (uint64_t)(int64_t)-LINUX_ENOENT;
        }
        uint64_t fd_flags = spin_lock_irqsave(&t->linux_process->lock);
        for (uint32_t fd = 3; fd < LINUX_FD_LIMIT; ++fd) {
            if (linux_fd_in_use(t->linux_process, fd)) continue;
            t->linux_process->fds[fd] = file;
            t->linux_process->dir_fds[fd] = directory;
            t->linux_process->fd_open_flags[fd] = (uint32_t)flags;
            t->linux_process->fd_flags[fd] =
                (flags & LINUX_X86_64_O_CLOEXEC)
                    ? LINUX_X86_64_FD_CLOEXEC : 0;
            spin_unlock_irqrestore(&t->linux_process->lock, fd_flags);
            if (linux_debug_krita(t) &&
                (linux_contains(path, ".so") ||
                 linux_contains(path, "/data/krita/")))
                kprintf("KRITA-OPEN fd=%u path=%s\n", fd, path);
            kfree(path);
            return fd;
        }
        spin_unlock_irqrestore(&t->linux_process->lock, fd_flags);
        lock_flags = linux_vfs_lock_acquire();
        if (file) (void)vfs_close(file);
        if (directory) (void)vfs_closedir(directory);
        linux_vfs_lock_release(lock_flags);
        kfree(path);
        return (uint64_t)(int64_t)-LINUX_ENOMEM;
    }
    case LINUX_X86_64_SYS_DUP:
    case LINUX_X86_64_SYS_DUP2:
    case LINUX_X86_64_SYS_DUP3: {
        if (a1 > UINT32_MAX ||
            ((number == LINUX_X86_64_SYS_DUP2 ||
              number == LINUX_X86_64_SYS_DUP3) && a2 > UINT32_MAX))
            return (uint64_t)(int64_t)-LINUX_EBADF;
        if (number == LINUX_X86_64_SYS_DUP3 &&
            ((a3 & ~LINUX_X86_64_O_CLOEXEC) || a1 == a2))
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        int result = linux_duplicate_fd(
            t, (uint32_t)a1,
            number == LINUX_X86_64_SYS_DUP ? 3 : (uint32_t)a2,
            number != LINUX_X86_64_SYS_DUP,
            number == LINUX_X86_64_SYS_DUP3 &&
                (a3 & LINUX_X86_64_O_CLOEXEC));
        return (uint64_t)(int64_t)result;
    }
    case LINUX_X86_64_SYS_FLOCK: {
        if (!t->linux_process || a1 >= LINUX_FD_LIMIT ||
            !linux_fd_in_use(t->linux_process, (uint32_t)a1))
            return (uint64_t)(int64_t)-LINUX_EBADF;
        int operation = (int)a2;
        if (operation & ~(LINUX_X86_64_LOCK_SH | LINUX_X86_64_LOCK_EX |
                          LINUX_X86_64_LOCK_NB | LINUX_X86_64_LOCK_UN))
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        int command = operation & ~LINUX_X86_64_LOCK_NB;
        if (command != LINUX_X86_64_LOCK_SH &&
            command != LINUX_X86_64_LOCK_EX &&
            command != LINUX_X86_64_LOCK_UN)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        /* Wayland clients and applications may call flock().
         * This shim checks the descriptor and operation; shared conflict
         * tracking is still a future compatibility item. */
        return 0;
    }
    case LINUX_X86_64_SYS_FCNTL: {
        if (a2 == 5 || a2 == 6 || a2 == 7)
            return (uint64_t)(int64_t)linux_record_fcntl(t, a1, a2, a3);
        if (a1 < 3 &&
            linux_fd_is_console(t->linux_process, (uint32_t)a1)) {
            if (a1 > 2 || !(t->linux_process->stdio_open_mask & (1U << a1)))
                return (uint64_t)(int64_t)-LINUX_EBADF;
            if (a2 == LINUX_X86_64_F_GETFD)
                return t->linux_process->fd_flags[a1];
            if (a2 == LINUX_X86_64_F_SETFD) {
                if (a3 & ~LINUX_X86_64_FD_CLOEXEC)
                    return (uint64_t)(int64_t)-LINUX_EINVAL;
                t->linux_process->fd_flags[a1] = (uint8_t)a3;
                return 0;
            }
            if (a2 == LINUX_X86_64_F_GETFL)
                return a1 == 0 ? 0 : LINUX_X86_64_O_WRONLY;
            return (uint64_t)(int64_t)-LINUX_ENOSYS;
        }
        if (!t->linux_process || a1 >= LINUX_FD_LIMIT)
            return (uint64_t)(int64_t)-LINUX_EBADF;
        if (a2 == LINUX_F_ADD_SEALS || a2 == LINUX_F_GET_SEALS)
            return (uint64_t)(int64_t)linux_memfd_fcntl_fd(t, a1, a2, a3);
        thread_linux_process_t *process = t->linux_process;
        uint64_t flags = spin_lock_irqsave(&process->lock);
        thread_linux_eventfd_t *eventfd = process->eventfds[a1];
        if (eventfd) {
            if (a2 == LINUX_X86_64_F_DUPFD ||
                a2 == LINUX_X86_64_F_DUPFD_CLOEXEC) {
                spin_unlock_irqrestore(&process->lock, flags);
                if (a3 > UINT32_MAX)
                    return (uint64_t)(int64_t)-LINUX_EINVAL;
                int result = linux_duplicate_fd(
                    t, (uint32_t)a1, (uint32_t)a3, 0,
                    a2 == LINUX_X86_64_F_DUPFD_CLOEXEC);
                return (uint64_t)(int64_t)result;
            }
            if (a2 == LINUX_X86_64_F_GETFD) {
                uint8_t result = process->fd_flags[a1];
                spin_unlock_irqrestore(&process->lock, flags);
                return result & LINUX_X86_64_FD_CLOEXEC;
            }
            if (a2 == LINUX_X86_64_F_SETFD) {
                if (a3 & ~LINUX_X86_64_FD_CLOEXEC) {
                    spin_unlock_irqrestore(&process->lock, flags);
                    return (uint64_t)(int64_t)-LINUX_EINVAL;
                }
                process->fd_flags[a1] = (uint8_t)a3;
                spin_unlock_irqrestore(&process->lock, flags);
                return 0;
            }
            if (a2 == LINUX_X86_64_F_GETFL) {
                uint32_t eventfd_flags = eventfd->flags;
                int is_timerfd = eventfd->is_timerfd;
                spin_unlock_irqrestore(&process->lock, flags);
                return (is_timerfd ? 0U : 2U) |
                    ((eventfd_flags & LINUX_EFD_NONBLOCK)
                    ? LINUX_X86_64_O_NONBLOCK : 0U);
            }
            if (a2 == LINUX_X86_64_F_SETFL) {
                if (a3 & ~(3ULL | LINUX_X86_64_O_NONBLOCK | LINUX_X86_64_O_LARGEFILE)) {
                    spin_unlock_irqrestore(&process->lock, flags);
                    return (uint64_t)(int64_t)-LINUX_EINVAL;
                }
                eventfd->flags = (eventfd->flags & ~LINUX_EFD_NONBLOCK) |
                    ((a3 & LINUX_X86_64_O_NONBLOCK)
                        ? LINUX_EFD_NONBLOCK : 0U);
                spin_unlock_irqrestore(&process->lock, flags);
                return 0;
            }
            spin_unlock_irqrestore(&process->lock, flags);
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        }
        int valid = process->fds[a1] || process->dir_fds[a1] ||
                    process->sockets[a1] || process->epolls[a1] ||
                    process->eventfds[a1];
        uint8_t descriptor_flags = process->fd_flags[a1];
        spin_unlock_irqrestore(&process->lock, flags);
        if (!valid) return (uint64_t)(int64_t)-LINUX_EBADF;
        if (a2 == LINUX_X86_64_F_DUPFD ||
            a2 == LINUX_X86_64_F_DUPFD_CLOEXEC) {
            if (a3 > UINT32_MAX)
                return (uint64_t)(int64_t)-LINUX_EINVAL;
            int result = linux_duplicate_fd(
                t, (uint32_t)a1, (uint32_t)a3, 0,
                a2 == LINUX_X86_64_F_DUPFD_CLOEXEC);
            return (uint64_t)(int64_t)result;
        }
        if (a2 == LINUX_X86_64_F_GETFD)
            return descriptor_flags & LINUX_X86_64_FD_CLOEXEC;
        if (a2 == LINUX_X86_64_F_SETFD) {
            if (a3 & ~LINUX_X86_64_FD_CLOEXEC)
                return (uint64_t)(int64_t)-LINUX_EINVAL;
            flags = spin_lock_irqsave(&process->lock);
            if (!(process->fds[a1] || process->dir_fds[a1] ||
                  process->sockets[a1] || process->epolls[a1] ||
                  process->eventfds[a1])) {
                spin_unlock_irqrestore(&process->lock, flags);
                return (uint64_t)(int64_t)-LINUX_EBADF;
            }
            process->fd_flags[a1] = (uint8_t)a3;
            spin_unlock_irqrestore(&process->lock, flags);
            return 0;
        }
        thread_linux_socket_t *socket =
            linux_socket_acquire(t, a1);
        if (!socket) {
            if (a2 == LINUX_X86_64_F_GETFL ||
                a2 == LINUX_X86_64_F_SETFL) {
                if (a2 == LINUX_X86_64_F_SETFL &&
                    (a3 & ~(3ULL | LINUX_X86_64_O_APPEND | LINUX_X86_64_O_LARGEFILE |
                            LINUX_X86_64_O_NONBLOCK)))
                    return (uint64_t)(int64_t)-LINUX_EINVAL;
                vfs_file_t *file = NULL;
                uint32_t access = 0;
                int acquire_rc = linux_file_acquire(
                    t, a1, &file, &access);
                if (acquire_rc == 0) {
                    uint64_t vfs_flags =
                        linux_vfs_lock_acquire();
                    int rc;
                    if (a2 == LINUX_X86_64_F_GETFL) {
                        rc = vfs_file_get_append(file);
                        uint64_t result = (access & 3U) |
                            (vfs_file_get_nonblocking(file) ? LINUX_X86_64_O_NONBLOCK : 0U) |
                            (rc > 0 ? LINUX_X86_64_O_APPEND : 0U);
                        linux_vfs_lock_release(
                                               vfs_flags);
                        linux_file_release(file);
                        return result;
                    }
                    rc = vfs_file_set_append(
                        file, (a3 & LINUX_X86_64_O_APPEND) != 0);
                    if (rc == 0) vfs_file_set_nonblocking(file,
                        (a3 & LINUX_X86_64_O_NONBLOCK) != 0);
                    linux_vfs_lock_release(
                                           vfs_flags);
                    linux_file_release(file);
                    return rc == 0 ? 0 :
                        (uint64_t)(int64_t)-LINUX_EIO;
                }
                flags = spin_lock_irqsave(&process->lock);
                int is_directory = process->dir_fds[a1] != NULL;
                uint32_t status = process->fd_open_flags[a1];
                int nonblocking = vfs_dir_get_nonblocking(process->dir_fds[a1]);
                if (is_directory && a2 == LINUX_X86_64_F_SETFL)
                    vfs_dir_set_nonblocking(process->dir_fds[a1],
                        (a3 & LINUX_X86_64_O_NONBLOCK) != 0);
                spin_unlock_irqrestore(&process->lock, flags);
                if (is_directory && a2 == LINUX_X86_64_F_GETFL)
                    return (status & 3U) | (nonblocking ? LINUX_X86_64_O_NONBLOCK : 0U);
                if (is_directory) return 0;
                return (uint64_t)(int64_t)-LINUX_EBADF;
            }
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        }
        if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND) {
            if (a2 == LINUX_X86_64_F_GETFL) {
                uint64_t local_flags = spin_lock_irqsave(
                    &linux_local_socket_lock);
                int nonblocking = socket->local_nonblocking;
                spin_unlock_irqrestore(&linux_local_socket_lock,
                                       local_flags);
                uint32_t access = socket->local_pipe_end == 1 ? 0U
                    : socket->local_pipe_end == 2
                        ? LINUX_X86_64_O_WRONLY : 2U;
                linux_socket_release(socket, 1);
                return access | (nonblocking
                    ? LINUX_X86_64_O_NONBLOCK : 0U);
            }
            if (a2 != LINUX_X86_64_F_SETFL ||
                (a3 & ~(3ULL | LINUX_X86_64_O_NONBLOCK | LINUX_X86_64_O_LARGEFILE))) {
                linux_socket_release(socket, 1);
                return (uint64_t)(int64_t)-LINUX_EINVAL;
            }
            uint64_t local_flags = spin_lock_irqsave(
                &linux_local_socket_lock);
            socket->local_nonblocking =
                (a3 & LINUX_X86_64_O_NONBLOCK) != 0;
            spin_unlock_irqrestore(&linux_local_socket_lock, local_flags);
            linux_socket_release(socket, 1);
            return 0;
        }
        int rc;
        if (a2 == LINUX_X86_64_F_GETFL) {
            rc = lwip_fcntl(socket->lwip_fd, F_GETFL, 0);
            int error = rc < 0 ? *lwip_errno_location() : 0;
            uint64_t result = (uint64_t)(int64_t)(rc < 0
                ? -(error > 0 ? error : LINUX_EIO)
                : (2U | ((rc & O_NONBLOCK)
                    ? LINUX_X86_64_O_NONBLOCK : 0U)));
            linux_socket_release(socket, 1);
            return result;
        }
        if (a2 != LINUX_X86_64_F_SETFL ||
            (a3 & ~(3ULL | LINUX_X86_64_O_NONBLOCK | LINUX_X86_64_O_LARGEFILE))) {
            linux_socket_release(socket, 1);
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        }
        rc = lwip_fcntl(socket->lwip_fd, F_SETFL,
            (a3 & LINUX_X86_64_O_NONBLOCK) ? O_NONBLOCK : 0);
        int error = rc < 0 ? *lwip_errno_location() : 0;
        linux_socket_release(socket, 1);
        return (uint64_t)(int64_t)(rc < 0
            ? -(error > 0 ? error : LINUX_EIO) : 0);
    }
    case LINUX_X86_64_SYS_CLOSE: {
        if (!t->linux_process || a1 >= THREAD_LINUX_FD_LIMIT)
            return (uint64_t)(int64_t)-LINUX_EBADF;
        thread_linux_process_t *process = t->linux_process;
        uint64_t process_flags = spin_lock_irqsave(&process->lock);
        int stdio_open = a1 < 3 &&
            (process->stdio_open_mask & (1U << a1));
        vfs_file_t *file = process->fds[a1];
        vfs_dir_t *directory = process->dir_fds[a1];
        thread_linux_socket_t *socket = process->sockets[a1];
        thread_linux_epoll_t *epoll = process->epolls[a1];
        thread_linux_eventfd_t *eventfd = process->eventfds[a1];
        if (!file && !directory && !socket && !epoll && !eventfd &&
            !stdio_open) {
            spin_unlock_irqrestore(&process->lock, process_flags);
            return (uint64_t)(int64_t)-LINUX_EBADF;
        }
        int close_socket = 0;
        int free_epoll = 0;
        int free_eventfd = 0;
        if (file) linux_record_close(process, file);
        if (socket) {
            linux_epoll_forget_socket_locked(process, (uint32_t)a1, socket);
            close_socket = linux_socket_reference_drop(socket);
        }
        if (epoll) free_epoll = linux_epoll_drop(epoll);
        if (eventfd)
            linux_epoll_forget_eventfd_locked(process, (uint32_t)a1,
                                              eventfd);
        if (eventfd) free_eventfd = linux_eventfd_drop(eventfd);
        process->fds[a1] = NULL;
        process->dir_fds[a1] = NULL;
        process->sockets[a1] = NULL;
        process->epolls[a1] = NULL;
        process->eventfds[a1] = NULL;
        process->fd_open_flags[a1] = 0;
        process->fd_flags[a1] = 0;
        if (a1 < 3)
            process->stdio_open_mask &= (uint8_t)~(1U << a1);
        spin_unlock_irqrestore(&process->lock, process_flags);
        if (socket) {
            if (close_socket) {
                if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND)
                    linux_local_socket_close(socket);
                else {
                    (void)lwip_close(socket->lwip_fd);
                    kfree(socket);
                }
            }
            return 0;
        }
        if (epoll) {
            if (free_epoll) kfree(epoll);
            return 0;
        }
        if (eventfd) {
            if (free_eventfd) kfree(eventfd);
            return 0;
        }
        if (!file && !directory)
            return stdio_open ? 0 :
                (uint64_t)(int64_t)-LINUX_EBADF;
        uint64_t vfs_flags = linux_vfs_lock_acquire();
        int close_rc = file ? vfs_close(file) : vfs_closedir(directory);
        linux_vfs_lock_release(vfs_flags);
        return close_rc == 0 ? 0 : (uint64_t)(int64_t)-LINUX_EIO;
    }
    case LINUX_X86_64_SYS_CLOSE_RANGE: {
        if (!t || !t->linux_process)
            return (uint64_t)(int64_t)-LINUX_EBADF;
        uint32_t first = (uint32_t)a1;
        uint32_t last = (uint32_t)a2;
        uint32_t flags = (uint32_t)a3;
        if (first > last || (flags & ~LINUX_CLOSE_RANGE_FLAGS))
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        /* The process descriptor table is shared by all Linux threads. There
         * is no private fd-table object to unshare yet, so fail explicitly. */
        if (flags & LINUX_CLOSE_RANGE_UNSHARE)
            return (uint64_t)(int64_t)-95; /* EOPNOTSUPP */
        if (first >= THREAD_LINUX_FD_LIMIT) return 0;
        if (last >= THREAD_LINUX_FD_LIMIT)
            last = THREAD_LINUX_FD_LIMIT - 1U;

        thread_linux_process_t *process = t->linux_process;
        if (flags & LINUX_CLOSE_RANGE_CLOEXEC) {
            uint64_t process_flags = spin_lock_irqsave(&process->lock);
            for (uint32_t fd = first; fd <= last; ++fd) {
                int open = linux_fd_in_use(process, fd) ||
                    (fd < 3 &&
                     (process->stdio_open_mask & (1U << fd)));
                if (open) process->fd_flags[fd] |=
                    LINUX_X86_64_FD_CLOEXEC;
            }
            spin_unlock_irqrestore(&process->lock, process_flags);
            return 0;
        }

        int64_t first_error = 0;
        for (uint32_t fd = first; fd <= last; ++fd) {
            uint64_t process_flags = spin_lock_irqsave(&process->lock);
            int open = linux_fd_in_use(process, fd) ||
                (fd < 3 && (process->stdio_open_mask & (1U << fd)));
            spin_unlock_irqrestore(&process->lock, process_flags);
            if (!open) continue;
            uint64_t close_result = linux_x86_64_syscall_dispatch(
                t, LINUX_X86_64_SYS_CLOSE, fd, 0, 0, 0, 0, 0, NULL);
            if ((int64_t)close_result < 0 && !first_error)
                first_error = (int64_t)close_result;
        }
        return (uint64_t)first_error;
    }
    case LINUX_X86_64_SYS_FSYNC:
    case LINUX_X86_64_SYS_FDATASYNC: {
        if (a1 < 3 && linux_fd_is_console(t->linux_process, (uint32_t)a1))
            return 0;
        vfs_file_t *file = NULL;
        int rc = linux_file_acquire(t, a1, &file, NULL);
        if (rc) return (uint64_t)(int64_t)rc;
        uint64_t flags = linux_vfs_lock_acquire();
        rc = vfs_sync(file, number == LINUX_X86_64_SYS_FDATASYNC);
        linux_vfs_lock_release(flags);
        linux_file_release(file);
        return rc == 0 ? 0 : (uint64_t)(int64_t)-LINUX_EIO;
    }
    case LINUX_X86_64_SYS_FALLOCATE:
        return linux_fallocate(t, a1, a2, a3, a4);
    case LINUX_X86_64_SYS_FTRUNCATE: {
        if (!t->linux_process)
            return (uint64_t)(int64_t)-LINUX_EBADF;
        if ((int64_t)a2 < 0)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        uint64_t process_flags = spin_lock_irqsave(&t->linux_process->lock);
        int is_directory = a1 >= 3 && a1 < THREAD_LINUX_FD_LIMIT &&
                           t->linux_process->dir_fds[a1] != NULL;
        spin_unlock_irqrestore(&t->linux_process->lock, process_flags);
        if (is_directory)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        vfs_file_t *file = NULL;
        uint32_t open_flags = 0;
        int acquire_rc = linux_file_acquire(t, a1, &file,
                                                   &open_flags);
        if (acquire_rc) return (uint64_t)(int64_t)acquire_rc;
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_WRITE) &&
            !vfs_file_is_memfd(file)) {
            linux_file_release(file);
            return (uint64_t)(int64_t)-LINUX_EACCES;
        }
        if (!(open_flags & 3U)) {
            linux_file_release(file);
            return (uint64_t)(int64_t)-LINUX_EBADF;
        }
        uint64_t vfs_flags = linux_vfs_lock_acquire();
        int rc = vfs_truncate(file, a2);
        linux_vfs_lock_release(vfs_flags);
        linux_file_release(file);
        return rc == 0 ? 0 : (uint64_t)(int64_t)-LINUX_EIO;
    }
    case LINUX_X86_64_SYS_TRUNCATE: {
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_WRITE))
            return (uint64_t)(int64_t)-LINUX_EACCES;
        if ((int64_t)a2 < 0)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        char path[4096];
        int path_rc = linux_copy_path_at(
            t, (uint64_t)(int64_t)LINUX_X86_64_AT_FDCWD, a1, path);
        if (path_rc != 0) return (uint64_t)(int64_t)path_rc;
        if (!linux_vfs_write_path_allowed(t->linux_process, path))
            return (uint64_t)(int64_t)-LINUX_EACCES;
        uint64_t lock_flags = linux_vfs_lock_acquire();
        vfs_node_info_t node;
        int rc = vfs_stat(path, &node);
        if (rc != 0) {
            linux_vfs_lock_release(lock_flags);
            return (uint64_t)(int64_t)-LINUX_ENOENT;
        }
        if (node.flags & VFS_NODE_DIRECTORY) {
            linux_vfs_lock_release(lock_flags);
            return (uint64_t)(int64_t)-LINUX_EISDIR;
        }
        vfs_file_t *file = 0;
        rc = vfs_open(path, VFS_OPEN_WRITE, &file);
        if (rc == 0) {
            rc = vfs_truncate(file, a2);
            int close_rc = vfs_close(file);
            if (rc == 0 && close_rc != 0) rc = close_rc;
        }
        linux_vfs_lock_release(lock_flags);
        return rc == 0 ? 0 : (uint64_t)(int64_t)-LINUX_EIO;
    }
    case LINUX_X86_64_SYS_GETDENTS64: {
        return linux_x86_64_getdents(t, a1, a2, a3);
    }
    case LINUX_X86_64_SYS_LSEEK: {
        if (!t || !t->linux_process)
            return (uint64_t)(int64_t)-LINUX_EBADF;
        if (a1 < 3 &&
            linux_fd_is_console(t->linux_process, (uint32_t)a1)) {
            thread_linux_process_t *process = t->linux_process;
            uint64_t flags = spin_lock_irqsave(&process->lock);
            int valid = (process->stdio_open_mask & (1U << a1)) != 0;
            spin_unlock_irqrestore(&process->lock, flags);
            return valid ? (uint64_t)(int64_t)-LINUX_ESPIPE
                         : (uint64_t)(int64_t)-LINUX_EBADF;
        }
        thread_linux_socket_t *socket =
            linux_socket_acquire(t, a1);
        if (socket) {
            linux_socket_release(socket, 1);
            return (uint64_t)(int64_t)-LINUX_ESPIPE;
        }
        vfs_file_t *file = NULL;
        int acquire_rc = linux_file_acquire(t, a1, &file, NULL);
        if (acquire_rc) return (uint64_t)(int64_t)acquire_rc;
        uint64_t vfs_flags = linux_vfs_lock_acquire();
        vfs_node_info_t file_info;
        if (vfs_fstat(file, &file_info) != 0) {
            linux_vfs_lock_release(vfs_flags);
            linux_file_release(file);
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        }
        if (file_info.flags & VFS_NODE_CHARACTER) {
            linux_vfs_lock_release(vfs_flags);
            linux_file_release(file);
            return (uint64_t)(int64_t)-LINUX_ESPIPE;
        }
        uint64_t base = 0;
        int rc = 0;
        if (a3 == LINUX_X86_64_SEEK_CUR) {
            base = vfs_tell(file);
            if (base == UINT64_MAX || base > INT64_MAX) rc = -1;
        } else if (a3 == LINUX_X86_64_SEEK_END) {
            vfs_node_info_t info;
            if (vfs_fstat(file, &info) != 0 || info.size > INT64_MAX)
                rc = -1;
            else
                base = info.size;
        } else if (a3 != LINUX_X86_64_SEEK_SET) {
            rc = -1;
        }
        int64_t displacement = (int64_t)a2;
        uint64_t target = base;
        if (rc == 0) {
            if (displacement < 0) {
                uint64_t magnitude = (uint64_t)(-(displacement + 1)) + 1;
                if (magnitude > base) rc = -1;
                else target = base - magnitude;
            } else if ((uint64_t)displacement >
                       (uint64_t)INT64_MAX - base) {
                rc = -1;
            } else {
                target = base + (uint64_t)displacement;
            }
        }
        if (rc == 0 && vfs_seek(file, target) != 0) rc = -1;
        linux_vfs_lock_release(vfs_flags);
        linux_file_release(file);
        return rc == 0 ? target : (uint64_t)(int64_t)-LINUX_EINVAL;
    }
    case LINUX_X86_64_SYS_READV:
    case LINUX_X86_64_SYS_WRITEV: {
        if (a3 > LINUX_IOV_MAX)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        if (!a3) return 0;
        struct linux_iovec { uint64_t base, length; } vectors[LINUX_IOV_MAX];
        uint64_t vector_bytes = a3 * sizeof(vectors[0]);
        if (a2 > UINT64_MAX - vector_bytes ||
            copy_from_user(t, a2, vectors, vector_bytes) != 0)
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        uint64_t total_length = 0;
        int is_read = number == LINUX_X86_64_SYS_READV;
        for (uint64_t i = 0; i < a3; ++i) {
            uint64_t length = vectors[i].length;
            if (vectors[i].base > UINT64_MAX - length)
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            if (length > LINUX_FILE_IO_MAX - total_length)
                return (uint64_t)(int64_t)-LINUX_EINVAL;
            if (length && !user_range(t, vectors[i].base, length, is_read))
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            total_length += length;
        }
        uint64_t total = 0;
        for (uint64_t i = 0; i < a3; ++i) {
            uint64_t length = vectors[i].length;
            if (!length) continue;
            uint64_t result = linux_x86_64_syscall_dispatch(
                t, is_read ? LINUX_X86_64_SYS_READ : LINUX_X86_64_SYS_WRITE,
                a1, vectors[i].base, length, 0, 0, 0, 0);
            if ((int64_t)result < 0)
                return total ? total : result;
            total += result;
            if (result < length) break;
        }
        return total;
    }
    case LINUX_X86_64_SYS_READ: {
        int64_t eventfd_result = linux_eventfd_io(
            t, a1, a2, a3, 0);
        if (eventfd_result != INT64_MIN)
            return (uint64_t)eventfd_result;
        thread_linux_socket_t *socket = linux_socket_acquire(t, a1);
        if (socket) {
            if (socket->local_pipe_end == 2) {
                linux_socket_release(socket, 1);
                return (uint64_t)(int64_t)-LINUX_EBADF;
            }
            if (a3 > LINUX_FILE_IO_MAX || a2 > UINT64_MAX - a3) {
                linux_socket_release(socket, 1);
                return (uint64_t)(int64_t)-LINUX_EINVAL;
            }
            if (a3 && !user_range(t, a2, a3, 1)) {
                linux_socket_release(socket, 1);
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            }
            if (!a3) {
                linux_socket_release(socket, 1);
                return 0;
            }
            uint8_t *buffer = kmalloc((size_t)a3);
            if (!buffer) {
                linux_socket_release(socket, 1);
                return (uint64_t)(int64_t)-LINUX_ENOMEM;
            }
            ssize_t received;
            int error = 0;
            if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND) {
                received = (ssize_t)linux_local_socket_read(
                    socket, buffer, (size_t)a3);
                if (received < 0) error = (int)-received;
            } else {
                received = lwip_recv(socket->lwip_fd, buffer,
                                     (size_t)a3, 0);
                if (received < 0) error = linux_socket_errno();
            }
            linux_socket_release(socket, 1);
            if (received > 0 &&
                copy_to_user(t, a2, buffer, (size_t)received) != 0)
                received = -LINUX_EFAULT;
            kfree(buffer);
            return (uint64_t)(int64_t)(received < 0
                ? (received == -LINUX_EFAULT ? received : -error) : received);
        }
        if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_READ))
            return (uint64_t)(int64_t)-LINUX_EACCES;
        vfs_file_t *file = NULL;
        int acquire_rc = linux_file_acquire(t, a1, &file, NULL);
        if (acquire_rc != 0) return (uint64_t)(int64_t)acquire_rc;
        if (a3 > LINUX_FILE_READ_MAX) {
            linux_file_release(file);
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        }
        if (a2 > UINT64_MAX - a3) {
            linux_file_release(file);
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        }
        uint8_t stack_buffer[LINUX_FILE_READ_STACK_CHUNK];
        size_t chunk_size = 0;
        uint8_t *read_buffer = linux_x86_file_read_staging(
            a3, stack_buffer, sizeof(stack_buffer), &chunk_size);
        linux_x86_file_read_context_t read_context = {
            .thread = t,
            .file = file,
            .base_offset = 0,
            .use_base_offset = 0,
        };
        int read_error = 0;
        uint64_t total = linux_file_read_chunks(
            &linux_x86_file_read_ops, &read_context, a2, a3, read_buffer,
            chunk_size, &read_error);
        if (read_buffer != stack_buffer) kfree(read_buffer);
        linux_file_release(file);
        if (read_error && !total)
            return (uint64_t)(int64_t)-read_error;
        return total;
    }
    case LINUX_X86_64_SYS_PREAD64:
    case LINUX_X86_64_SYS_PWRITE64:
        if ((int64_t)a4 < 0)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        return linux_x86_64_pread_write(
            t, a1, a2, a3, a4,
            number == LINUX_X86_64_SYS_PWRITE64);
    case LINUX_X86_64_SYS_MSYNC: {
        thread_linux_process_t *process = t->linux_process;
        const uint64_t supported = LINUX_X86_64_MS_ASYNC |
                                   LINUX_X86_64_MS_INVALIDATE |
                                   LINUX_X86_64_MS_SYNC;
        if (!process || !a2 || (a1 & (PAGE_SIZE - 1)) ||
            a2 > UINT64_MAX - (PAGE_SIZE - 1) || (a3 & ~supported) ||
            !(a3 & (LINUX_X86_64_MS_ASYNC | LINUX_X86_64_MS_SYNC)) ||
            (a3 & (LINUX_X86_64_MS_ASYNC | LINUX_X86_64_MS_SYNC)) ==
                (LINUX_X86_64_MS_ASYNC | LINUX_X86_64_MS_SYNC))
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        uint64_t pages = (a2 + PAGE_SIZE - 1) / PAGE_SIZE;
        if (pages > UINT64_MAX / PAGE_SIZE)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        uint64_t end = a1 + pages * PAGE_SIZE;
        if (end < a1) return (uint64_t)(int64_t)-LINUX_EINVAL;

        return linux_msync_shared(t, a1, end);
    }
    case LINUX_X86_64_SYS_MADVISE: {
        /* Advisory policy hints (NORMAL/RANDOM/SEQUENTIAL/WILLNEED), fork/dump
         * hints (DONTFORK/DONTDUMP/DODUMP) and KSM hints have no policy in this
         * kernel; accept them after basic range validation. */
        switch (a3) {
        case 0: case 1: case 2: case 3: case 4: case 8: case 9:
        case 10: case 11: case 12: case 13: case 14: case 15: case 16: case 17:
            break;
        default:
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        }
        if (!a2 || (a1 & (PAGE_SIZE - 1)) ||
            a2 > UINT64_MAX - (PAGE_SIZE - 1))
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        uint64_t bytes = (a2 + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
        if (a1 > UINT64_MAX - bytes)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        if (a3 != LINUX_X86_64_MADV_DONTNEED)
            return 0;

        thread_linux_process_t *process = t->linux_process;
        if (!process || linux_mmap_busy_begin(process) != 0)
            return (uint64_t)(int64_t)-LINUX_EAGAIN;

        uint64_t end = a1 + bytes;
        /* Linux MADV_DONTNEED succeeds on ranges that span several VMAs and
         * on untouched/PROT_NONE pages. V8 calls it with 512 MiB ranges and
         * expects success even when most pages have no frames. Walk every
         * overlapping region, skip pages without owned frames, and zero the
         * pages that do have them. Shared pages are preserved because one
         * page-table view is shared by CLONE_VM threads. */
        for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
            thread_linux_mmap_region_t *region = &process->mmaps[i];
            if (!region->pages) continue;
            uint64_t region_start = region->address;
            uint64_t region_end = region_start + region->pages * PAGE_SIZE;
            uint64_t start = a1 > region_start ? a1 : region_start;
            uint64_t stop = end < region_end ? end : region_end;
            if (start >= stop) continue;
            if (!(region->flags & THREAD_LINUX_MMAP_ANONYMOUS)) continue;
            if (region->flags & THREAD_LINUX_MMAP_SHARED) continue;
            for (uint64_t page = start; page < stop; page += PAGE_SIZE) {
                uint64_t phys = 0;
                if (vmm_user_owned_phys(t->pml4, page, 0, &phys) == 0)
                    memset((void *)pmm_phys_to_virt(phys), 0, PAGE_SIZE);
            }
        }
        linux_mmap_busy_clear(process);
        return 0;
    }
    case LINUX_X86_64_SYS_MMAP: {
        const uint64_t allowed_flags = LINUX_X86_64_MAP_SHARED |
                                       LINUX_X86_64_MAP_PRIVATE |
                                       LINUX_X86_64_MAP_ANONYMOUS |
                                       LINUX_X86_64_MAP_STACK |
                                       LINUX_X86_64_MAP_FIXED |
                                       LINUX_X86_64_MAP_DENYWRITE |
                                       LINUX_X86_64_MAP_EXECUTABLE |
                                       LINUX_X86_64_MAP_NORESERVE |
                                       LINUX_X86_64_MAP_POPULATE |
                                       LINUX_X86_64_MAP_FIXED_NOREPLACE;
        uint64_t sharing_flags = a4 & (LINUX_X86_64_MAP_PRIVATE |
                                       LINUX_X86_64_MAP_SHARED);
        int no_replace = (a4 & LINUX_X86_64_MAP_FIXED_NOREPLACE) != 0;
        int anonymous = (a4 & LINUX_X86_64_MAP_ANONYMOUS) != 0;
        int private_anonymous = anonymous &&
            sharing_flags == LINUX_X86_64_MAP_PRIVATE;
        /* Linux does not provision private anonymous PROT_NONE mappings.
         * Wine's preloader reserves huge Windows ranges with MAP_NORESERVE,
         * and V8/Chromium reserve multi-GiB pointer-compression, cppgc and
         * sandbox address space with PROT_NONE but without MAP_NORESERVE.
         * Both commit only subranges later with MAP_FIXED or mprotect; until
         * then do not charge frames or build page tables. Rejecting the
         * larger no-NORESERVE reservations makes Node/V8 abort in
         * CagedHeap initialization despite having no committed memory. */
        int lazy_mapping = private_anonymous && a3 == 0;
        if (!a2 ||
            (!lazy_mapping && a2 > LINUX_MMAP_MAX_PAGES * PAGE_SIZE) ||
            a2 > UINT64_MAX - (PAGE_SIZE - 1) ||
            (no_replace && (a4 & LINUX_X86_64_MAP_FIXED)) ||
            (a3 & ~(LINUX_X86_64_PROT_READ | LINUX_X86_64_PROT_WRITE |
                    LINUX_X86_64_PROT_EXEC)) ||
            !sharing_flags ||
            sharing_flags == (LINUX_X86_64_MAP_PRIVATE |
                              LINUX_X86_64_MAP_SHARED) ||
            (a4 & ~allowed_flags))
            return (uint64_t)(int64_t)-LINUX_EINVAL;

        int file_shared = !anonymous &&
                          sharing_flags == LINUX_X86_64_MAP_SHARED;
        int file_private = !anonymous &&
                           sharing_flags == LINUX_X86_64_MAP_PRIVATE;
        vfs_file_t *map_file = 0;
        /* Linux ignores fd and offset for MAP_ANONYMOUS mappings, including
         * guard-page reservations with an irrelevant fd value. */
        if (!anonymous) {
            if (!(t->linux_process->vfs_rights & THREAD_LINUX_VFS_READ))
                return (uint64_t)(int64_t)-LINUX_EACCES;
            if (a5 < 3 || a5 >= LINUX_FD_LIMIT)
                return (uint64_t)(int64_t)-LINUX_EBADF;
            if ((int64_t)a6 < 0 || (a6 & (PAGE_SIZE - 1)) ||
                a6 > UINT64_MAX - a2)
                return (uint64_t)(int64_t)-LINUX_EINVAL;
            uint64_t fd_flags = spin_lock_irqsave(&t->linux_process->lock);
            map_file = t->linux_process->fds[a5];
            int fd_exists = map_file != NULL;
            int fd_readable =
                (t->linux_process->fd_open_flags[a5] & 3U) !=
                LINUX_X86_64_O_WRONLY;
            int fd_writable =
                (t->linux_process->fd_open_flags[a5] & 3U) != 0;
            if (!map_file || !fd_readable ||
                (file_shared && (a3 & LINUX_X86_64_PROT_WRITE) &&
                 !fd_writable) || vfs_file_retain(map_file) != 0)
                map_file = NULL;
            spin_unlock_irqrestore(&t->linux_process->lock, fd_flags);
            if (!map_file)
                return (uint64_t)(int64_t)(fd_exists &&
                    (!fd_readable || (file_shared &&
                     (a3 & LINUX_X86_64_PROT_WRITE) && !fd_writable))
                    ? -LINUX_EACCES : -LINUX_EBADF);
        }

        thread_linux_process_t *process = t->linux_process;
        if (linux_mmap_busy_begin(process) != 0) {
            linux_file_release(map_file);
            return (uint64_t)(int64_t)-LINUX_EAGAIN;
        }
        uint64_t table_flags = spin_lock_irqsave(&process->mmap_lock);
        int table_rc = linux_mmap_reserve_slots(process, 2);
        spin_unlock_irqrestore(&process->mmap_lock, table_flags);
        if (table_rc != 0) {
            linux_file_release(map_file);
            linux_mmap_busy_clear(process);
            return (uint64_t)(int64_t)-LINUX_ENOMEM;
        }
        const char *mmap_stage = "regions";
#define X86_MMAP_RETURN(value) do { \
            uint64_t mmap_result = (value); \
            if ((int64_t)mmap_result >= 0 && map_file && \
                linux_debug_krita(t)) \
                kprintf("KRITA-MMAP fd=%lu addr=%lx pages=%lu off=%lx\n", \
                        a5, mmap_result, pages, a6); \
            if ((int64_t)mmap_result < 0) { \
                uint64_t used_pages = 0, total_pages = 0; \
                const char *mmap_status = \
                    (a4 & LINUX_X86_64_MAP_FIXED_NOREPLACE) \
                        ? "noreplace miss" : "failed"; \
                pmm_stats(&used_pages, &total_pages); \
                kprintf("linux mmap %s: stage=%s fd=%lu file=%s bytes=%lu hint=%lx flags=%lx prot=%lx off=%lx pages=%lu regions=%u mapped_pages=%lu brk_pages=%lu global_pages=%lu pmm_used=%lu pmm_total=%lu errno=%ld\n", \
                        mmap_status, mmap_stage, a5, \
                        !map_file ? "anon" : \
                        vfs_file_is_memfd(map_file) ? "memfd" : \
                        vfs_file_is_dmabuf(map_file) ? "dmabuf" : "vfs", \
                        a2, a1, a4, a3, a6, pages, process->mmap_count, \
                        process->mmap_pages, process->brk_pages, \
                        vmm_user_owned_page_count(), used_pages, total_pages, \
                        -(int64_t)mmap_result); \
            } \
            linux_file_release(map_file); \
            linux_mmap_busy_clear(process); \
            return mmap_result; \
        } while (0)
        uint64_t pages = (a2 + PAGE_SIZE - 1) / PAGE_SIZE;
        uint32_t slot = THREAD_LINUX_MMAP_LIMIT;
        for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
            if (!t->linux_process->mmaps[i].pages) { slot = i; break; }
        }

        mmap_stage = "address";
        uint64_t bytes = pages * PAGE_SIZE;
        if (bytes > LINUX_USER_MAP_TOP - PAGE_SIZE)
            X86_MMAP_RETURN((uint64_t)(int64_t)-LINUX_ENOMEM);
        int fixed = (a4 & (LINUX_X86_64_MAP_FIXED |
                           LINUX_X86_64_MAP_FIXED_NOREPLACE)) != 0;
        if (!fixed && bytes > LINUX_MMAP_TOP - LINUX_MMAP_BASE)
            X86_MMAP_RETURN((uint64_t)(int64_t)-LINUX_ENOMEM);
        uint64_t hint = a1 & ~(PAGE_SIZE - 1);
        uint64_t candidate = fixed ? a1 :
            (hint >= LINUX_MMAP_BASE && hint <= LINUX_MMAP_TOP - bytes
                 ? hint : t->linux_process->mmap_next_address);
        if (fixed && ((candidate & (PAGE_SIZE - 1)) ||
                      candidate < PAGE_SIZE ||
                      candidate > LINUX_USER_MAP_TOP - bytes))
            X86_MMAP_RETURN((uint64_t)(int64_t)-LINUX_EINVAL);
        if (!fixed && (candidate < LINUX_MMAP_BASE ||
                       candidate > LINUX_MMAP_TOP - bytes))
            candidate = LINUX_MMAP_BASE;
        uint32_t split_slot = THREAD_LINUX_MMAP_LIMIT;
        uint64_t fixed_replaced_backed_pages = 0;
        if (no_replace) {
            /* MAP_FIXED_NOREPLACE: never replace anything, and return EEXIST
             * for both tracked mmap regions and kernel-managed ELF/stack
             * mappings when the requested interval is occupied. */
            uint64_t requested_end = candidate + bytes;
            for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
                thread_linux_mmap_region_t *region =
                    &t->linux_process->mmaps[i];
                if (!region->pages) continue;
                uint64_t region_end =
                    region->address + region->pages * PAGE_SIZE;
                if (candidate < region_end && region->address < requested_end)
                    X86_MMAP_RETURN((uint64_t)(int64_t)-LINUX_EEXIST);
            }
            int gap = linux_x86_64_user_gap_state(t->pml4, candidate, bytes);
            if (gap < 0) X86_MMAP_RETURN((uint64_t)(int64_t)-LINUX_EINVAL);
            if (!gap) X86_MMAP_RETURN((uint64_t)(int64_t)-LINUX_EEXIST);
        } else if (fixed) {
            uint64_t requested_end = candidate + bytes;
            int inside_split = 0;
            for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
                thread_linux_mmap_region_t *region = &t->linux_process->mmaps[i];
                if (!region->pages) continue;
                uint64_t region_end = region->address + region->pages * PAGE_SIZE;
                if (candidate >= region_end || region->address >= requested_end)
                    continue;
                uint64_t overlap_start =
                    candidate > region->address ? candidate : region->address;
                uint64_t overlap_end =
                    requested_end < region_end ? requested_end : region_end;
                if (overlap_end <= overlap_start) continue;
                if (!(region->flags & THREAD_LINUX_MMAP_LAZY)) {
                    uint64_t overlap_pages =
                        (overlap_end - overlap_start) / PAGE_SIZE;
                    if (fixed_replaced_backed_pages >
                        UINT64_MAX - overlap_pages)
                        X86_MMAP_RETURN((uint64_t)(int64_t)-LINUX_ENOMEM);
                    fixed_replaced_backed_pages += overlap_pages;
                }
                /* A target strictly inside one region needs a slot for the
                 * right fragment. A target spanning region boundaries has at
                 * most a left and a right fragment and no both-sided split. */
                if (candidate > region->address && requested_end < region_end)
                    inside_split = 1;
            }
            uint64_t bad_page = 0;
            int target_safe = linux_x86_64_fixed_target_safe(
                process, t->pml4, candidate, bytes, &bad_page);
            if (target_safe != 1) {
                kprintf("linux mmap fixed reject: hint=%lx bytes=%lu flags=%lx reason=%s bad=%lx\n",
                        candidate, bytes, a4,
                        target_safe < 0 ? "vmm-query" : "unmanaged-vmm",
                        bad_page);
                X86_MMAP_RETURN((uint64_t)(int64_t)-LINUX_EINVAL);
            }
            if (inside_split) {
                for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
                    if (!t->linux_process->mmaps[i].pages && i != slot) {
                        split_slot = i;
                        break;
                    }
                }
                if (split_slot == THREAD_LINUX_MMAP_LIMIT)
                    X86_MMAP_RETURN((uint64_t)(int64_t)-LINUX_ENOMEM);
            }
        } else {
            int found = 0;
            for (uint32_t attempt = 0;
                 attempt <= process->mmap_capacity && !found; ++attempt) {
                int collision = 0;
                for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
                    thread_linux_mmap_region_t *region =
                        &t->linux_process->mmaps[i];
                    if (!region->pages) continue;
                    uint64_t region_end =
                        region->address + region->pages * PAGE_SIZE;
                    if (candidate < region_end &&
                        region->address < candidate + bytes) {
                        candidate = region_end + PAGE_SIZE;
                        if (candidate > LINUX_MMAP_TOP - bytes)
                            candidate = LINUX_MMAP_BASE;
                        collision = 1;
                        break;
                    }
                }
                if (!collision) found = 1;
            }
            if (!found) {
                X86_MMAP_RETURN((uint64_t)(int64_t)-LINUX_ENOMEM);
            }
        }

        int can_merge_private = !lazy_mapping && !fixed && !a1 && anonymous &&
            sharing_flags == LINUX_X86_64_MAP_PRIVATE;
        mmap_stage = "regions";
        if (slot == THREAD_LINUX_MMAP_LIMIT &&
            (!can_merge_private || !linux_mmap_private_tail(
                 process, candidate, pages, (uint32_t)a3)))
            X86_MMAP_RETURN((uint64_t)(int64_t)-LINUX_ENOMEM);

        /* mmap_pages tracks backed pages only. Lazy PROT_NONE reservations do
         * not consume the per-process committed-page budget. */
        uint64_t replaced_backed_pages = fixed_replaced_backed_pages;
        mmap_stage = "budget";
        if (process->mmap_pages < replaced_backed_pages ||
            (!lazy_mapping &&
             !linux_process_memory_budget_ok(
                 process->mmap_pages - replaced_backed_pages,
                 process->brk_pages, pages)))
            X86_MMAP_RETURN((uint64_t)(int64_t)-LINUX_ENOMEM);

        uint64_t phys = 0;
        uint64_t *scatter_phys = NULL;
        uint64_t *shared_phys = NULL;
        int file_private_ok = 0;
        if (!lazy_mapping) {
        mmap_stage = "backing";
        if (file_shared || file_private) {
            shared_phys = kmalloc((size_t)pages * sizeof(*shared_phys));
            if (!shared_phys)
                X86_MMAP_RETURN((uint64_t)(int64_t)-LINUX_ENOMEM);
            uint64_t lock_flags = linux_vfs_lock_acquire();
            int page_rc = (file_shared &&
                           (a3 & LINUX_X86_64_PROT_WRITE) &&
                           !vfs_file_allows_shared_write(map_file))
                ? -2 : vfs_shared_get_pages(map_file, a6, pages, shared_phys);
            linux_vfs_lock_release(lock_flags);
            if (page_rc != 0) {
                kfree(shared_phys);
                shared_phys = NULL;
                if (file_shared)
                    X86_MMAP_RETURN((uint64_t)(int64_t)(page_rc == -2
                        ? -LINUX_EACCES : -LINUX_EINVAL));
                /* Unsupported file/backend or a mapping past EOF: preserve the
                 * legacy eager-copy fallback below. */
            } else if (file_private) {
                file_private_ok = 1;
            }
        }
        if (!file_shared && !file_private_ok) {
            phys = pmm_alloc_user_frames(pages);
            if (!phys) {
                if (pages > SIZE_MAX / sizeof(*scatter_phys))
                    X86_MMAP_RETURN((uint64_t)(int64_t)-LINUX_ENOMEM);
                scatter_phys = kmalloc((size_t)pages * sizeof(*scatter_phys));
                if (!scatter_phys) {
                    X86_MMAP_RETURN((uint64_t)(int64_t)-LINUX_ENOMEM);
                }
                uint64_t allocated = 0;
                while (allocated < pages) {
                    scatter_phys[allocated] = pmm_alloc_user_frames(1);
                    if (!scatter_phys[allocated]) break;
                    allocated++;
                }
                if (allocated != pages) {
                    while (allocated)
                        pmm_free_frames(scatter_phys[--allocated], 1);
                    kfree(scatter_phys);
                    X86_MMAP_RETURN((uint64_t)(int64_t)-LINUX_ENOMEM);
                }
            }
        }
        if (map_file && !file_shared && !file_private_ok) {
            const size_t map_io_chunk = 64U * 1024U;
            uint8_t *map_io_buffer = kmalloc(map_io_chunk);
            if (!map_io_buffer) {
                if (scatter_phys) {
                    for (uint64_t i = 0; i < pages; ++i)
                        pmm_free_frames(scatter_phys[i], 1);
                    kfree(scatter_phys);
                } else {
                    pmm_free_frames(phys, pages);
                }
                X86_MMAP_RETURN((uint64_t)(int64_t)-LINUX_ENOMEM);
            }
            uint64_t lock_flags = linux_vfs_lock_acquire();
            uint64_t old_position = vfs_tell(map_file);
            int io_error = old_position == UINT64_MAX ||
                           vfs_seek(map_file, a6) != 0;
            uint64_t copied = 0;
            while (!io_error && copied < a2) {
                size_t amount = (size_t)(a2 - copied);
                if (amount > map_io_chunk) amount = map_io_chunk;
                size_t received = 0;
                if (vfs_read(map_file, map_io_buffer, amount, &received) != 0 ||
                    received > amount) {
                    io_error = 1;
                    break;
                }
                if (!received) break;
                if (scatter_phys) {
                    size_t consumed = 0;
                    while (consumed < received) {
                        uint64_t offset = copied + consumed;
                        uint64_t page_index = offset / PAGE_SIZE;
                        size_t page_offset = (size_t)(offset % PAGE_SIZE);
                        size_t chunk = PAGE_SIZE - page_offset;
                        if (chunk > received - consumed)
                            chunk = received - consumed;
                        memcpy((void *)(pmm_phys_to_virt(
                                   scatter_phys[page_index]) + page_offset),
                               map_io_buffer + consumed, chunk);
                        consumed += chunk;
                    }
                } else {
                    memcpy((void *)pmm_phys_to_virt(phys + copied),
                           map_io_buffer, received);
                }
                copied += received;
            }
            if (old_position != UINT64_MAX &&
                vfs_seek(map_file, old_position) != 0)
                io_error = 1;
            linux_vfs_lock_release(lock_flags);
            kfree(map_io_buffer);
            if (io_error) {
                if (scatter_phys) {
                    for (uint64_t i = 0; i < pages; ++i)
                        pmm_free_frames(scatter_phys[i], 1);
                    kfree(scatter_phys);
                } else {
                    pmm_free_frames(phys, pages);
                }
                X86_MMAP_RETURN((uint64_t)(int64_t)-LINUX_EIO);
            }
            linux_file_release(map_file);
            map_file = NULL;
        }
        }
        if (fixed) {
            uint64_t requested_end = candidate + bytes;
            for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
                thread_linux_mmap_region_t *old =
                    &t->linux_process->mmaps[i];
                if (!old->pages) continue;
                uint64_t old_end = old->address + old->pages * PAGE_SIZE;
                if (candidate >= old_end || old->address >= requested_end)
                    continue;
                uint64_t overlap_start =
                    candidate > old->address ? candidate : old->address;
                uint64_t overlap_end =
                    requested_end < old_end ? requested_end : old_end;
                uint64_t overlap_pages =
                    (overlap_end - overlap_start) / PAGE_SIZE;
                uint64_t left_pages = candidate > old->address
                    ? (candidate - old->address) / PAGE_SIZE : 0;
                uint64_t right_pages = requested_end < old_end
                    ? (old_end - requested_end) / PAGE_SIZE : 0;
                int old_lazy =
                    (old->flags & THREAD_LINUX_MMAP_LAZY) != 0;
                int old_file_shared =
                    (old->flags & THREAD_LINUX_MMAP_FILE_SHARED) != 0;
                int old_file_private =
                    (old->flags & THREAD_LINUX_MMAP_FILE_PRIVATE) != 0;
                vfs_file_t *split_backing = NULL;
                if (left_pages && right_pages && old->backing_file) {
                    if (vfs_file_retain(old->backing_file) != 0) {
                        if (phys) pmm_free_frames(phys, pages);
                        if (shared_phys) kfree(shared_phys);
                        if (scatter_phys) {
                            for (uint64_t j = 0; j < pages; ++j)
                                pmm_free_frames(scatter_phys[j], 1);
                            kfree(scatter_phys);
                        }
                        X86_MMAP_RETURN((uint64_t)(int64_t)-LINUX_ENOMEM);
                    }
                    split_backing = old->backing_file;
                }
                if (!old_lazy) {
                    int unmap_rc;
                    if (old_file_shared)
                        unmap_rc = vmm_unmap_user_range(
                            t->pml4, overlap_start, overlap_pages);
                    else if (old_file_private)
                        unmap_rc = vmm_unmap_user_file_private_pages(
                            t->pml4, overlap_start, overlap_pages);
                    else
                        unmap_rc = vmm_unmap_user_owned_pages(
                            t->pml4, overlap_start, overlap_pages);
                    if (unmap_rc != 0) {
                        if (split_backing) linux_file_release(split_backing);
                        if (phys) pmm_free_frames(phys, pages);
                        if (shared_phys) kfree(shared_phys);
                        if (scatter_phys) {
                            for (uint64_t j = 0; j < pages; ++j)
                                pmm_free_frames(scatter_phys[j], 1);
                            kfree(scatter_phys);
                        }
                        X86_MMAP_RETURN((uint64_t)(int64_t)-LINUX_EINVAL);
                    }
                    if (t->linux_process->mmap_pages < overlap_pages)
                        kpanic("x86-64 MAP_FIXED mmap page accounting underflow");
                    t->linux_process->mmap_pages -= overlap_pages;
                }
                if (left_pages && right_pages) {
                    if (split_slot == THREAD_LINUX_MMAP_LIMIT) {
                        if (split_backing) linux_file_release(split_backing);
                        if (phys) pmm_free_frames(phys, pages);
                        if (shared_phys) kfree(shared_phys);
                        if (scatter_phys) {
                            for (uint64_t j = 0; j < pages; ++j)
                                pmm_free_frames(scatter_phys[j], 1);
                            kfree(scatter_phys);
                        }
                        X86_MMAP_RETURN((uint64_t)(int64_t)-LINUX_ENOMEM);
                    }
                    thread_linux_mmap_region_t right = *old;
                    right.backing_file = split_backing;
                    if (right.backing_file)
                        right.file_offset += requested_end - old->address;
                    old->pages = left_pages;
                    right.address = requested_end;
                    right.pages = right_pages;
                    t->linux_process->mmaps[split_slot] = right;
                    t->linux_process->mmap_count++;
                } else if (left_pages) {
                    old->pages = left_pages;
                } else if (right_pages) {
                    if (old->backing_file)
                        old->file_offset += requested_end - old->address;
                    old->address = requested_end;
                    old->pages = right_pages;
                } else {
                    vfs_file_t *release = old->backing_file;
                    memset(old, 0, sizeof(*old));
                    t->linux_process->mmap_count--;
                    if (release) linux_file_release(release);
                }
            }
        }
        if (!lazy_mapping) {
        int writable = (a3 & LINUX_X86_64_PROT_WRITE) != 0;
        int executable = (a3 & LINUX_X86_64_PROT_EXEC) != 0;
        int initial_executable = executable && !writable;
        int map_rc;
        mmap_stage = "page-tables";
        uint64_t scatter_mapped = 0;
        if (file_shared) {
            map_rc = vmm_map_user_pages(t->pml4, candidate, shared_phys,
                                        pages, writable, initial_executable);
        } else if (file_private_ok) {
            map_rc = vmm_map_user_cow_pages(t->pml4, candidate, shared_phys,
                                            pages, writable, executable);
        } else if (scatter_phys) {
            for (; scatter_mapped < pages; ++scatter_mapped) {
                int rc = initial_executable
                    ? vmm_map_user_owned_code(t->pml4,
                          candidate + scatter_mapped * PAGE_SIZE,
                          scatter_phys[scatter_mapped])
                    : vmm_map_user_owned(t->pml4,
                          candidate + scatter_mapped * PAGE_SIZE,
                          scatter_phys[scatter_mapped], writable);
                if (rc != 0) break;
            }
            map_rc = scatter_mapped == pages ? 0 : -1;
            if (map_rc != 0) {
                if (scatter_mapped && vmm_unmap_user_owned_pages(
                        t->pml4, candidate, scatter_mapped) != 0)
                    kpanic("linux mmap: scatter mapping rollback failed");
                for (uint64_t i = scatter_mapped; i < pages; ++i)
                    pmm_free_frames(scatter_phys[i], 1);
            }
        } else {
            map_rc = vmm_map_user_owned_range(t->pml4, candidate, phys, pages,
                                               writable, initial_executable);
        }
        if (map_rc != 0) {
            if (phys) pmm_free_frames(phys, pages);
            if (shared_phys) kfree(shared_phys);
            if (scatter_phys) kfree(scatter_phys);
            X86_MMAP_RETURN((uint64_t)(int64_t)-LINUX_ENOMEM);
        }
        if (scatter_phys) kfree(scatter_phys);
        mmap_stage = "protection";
        if ((!a3 || (writable && executable)) &&
            vmm_protect_linux_user_range(t->pml4, candidate, pages,
                                         writable, executable, a3 != 0) != 0) {
            if (file_shared || file_private_ok)
                (void)vmm_unmap_user_range(t->pml4, candidate, pages);
            else
                (void)vmm_unmap_user_owned_pages(t->pml4, candidate, pages);
            if (shared_phys) kfree(shared_phys);
            X86_MMAP_RETURN((uint64_t)(int64_t)-LINUX_ENOMEM);
        }
        if (shared_phys) kfree(shared_phys);
        }
        int merge_private = !lazy_mapping && !fixed && !a1 && anonymous &&
            sharing_flags == LINUX_X86_64_MAP_PRIVATE;
        if (!merge_private || !linux_mmap_merge_private_tail(
                                  process, candidate, pages, (uint32_t)a3)) {
            process->mmaps[slot].address = candidate;
            process->mmaps[slot].pages = pages;
            process->mmaps[slot].prot = (uint32_t)a3;
            process->mmaps[slot].flags = anonymous
                ? THREAD_LINUX_MMAP_ANONYMOUS |
                    (sharing_flags == LINUX_X86_64_MAP_SHARED
                        ? THREAD_LINUX_MMAP_SHARED : 0)
                : 0;
            if (lazy_mapping)
                process->mmaps[slot].flags |= THREAD_LINUX_MMAP_LAZY;
            if (file_shared) {
                process->mmaps[slot].backing_file = map_file;
                process->mmaps[slot].file_offset = a6;
                process->mmaps[slot].flags |=
                    THREAD_LINUX_MMAP_FILE_SHARED | THREAD_LINUX_MMAP_SHARED;
                map_file = NULL;
            } else if (file_private_ok) {
                process->mmaps[slot].backing_file = map_file;
                process->mmaps[slot].file_offset = a6;
                process->mmaps[slot].flags |= THREAD_LINUX_MMAP_FILE_PRIVATE;
                map_file = NULL;
            }
            process->mmap_count++;
        }
        if (!lazy_mapping) {
            if (t->linux_process->mmap_pages > UINT64_MAX - pages)
                kpanic("x86-64 mmap page accounting overflow");
            t->linux_process->mmap_pages += pages;
        }
        if (candidate < 0x00100000ULL)
            kprintf("linux mmap low: address=%lx bytes=%lx hint=%lx flags=%lx\n",
                    candidate, bytes, a1, a4);
        process->mmap_next_address = candidate + bytes +
            (merge_private ? 0 : PAGE_SIZE);
        if (t->linux_process->mmap_next_address > LINUX_MMAP_TOP - PAGE_SIZE)
            t->linux_process->mmap_next_address = LINUX_MMAP_BASE;
        uint64_t map_flags = spin_lock_irqsave(&process->mmap_lock);
        process->mmap_generation++;
        process->mmap_busy = 0;
        spin_unlock_irqrestore(&process->mmap_lock, map_flags);
        if (!anonymous && linux_debug_krita(t))
            kprintf("KRITA-MMAP fd=%lu addr=%lx pages=%lu off=%lx\n",
                    a5, candidate, pages, a6);
#undef X86_MMAP_RETURN
        return candidate;
    }
    case LINUX_X86_64_SYS_BRK: {
        thread_linux_process_t *process = t->linux_process;
        if (linux_mmap_busy_begin(process) != 0)
            return process->brk_current;
#define X86_BRK_RETURN(value) do { \
            linux_mmap_busy_clear(process); \
            return (value); \
        } while (0)
        if (!t->linux_process->brk_base || t->linux_process->brk_base >= t->linux_process->brk_limit)
            X86_BRK_RETURN(0);
        if (!a1) X86_BRK_RETURN(t->linux_process->brk_current);
        if (a1 < t->linux_process->brk_base || a1 > t->linux_process->brk_limit)
            X86_BRK_RETURN(t->linux_process->brk_current);
        uint64_t new_bytes = a1 - t->linux_process->brk_base;
        uint64_t new_pages = new_bytes / PAGE_SIZE +
                             (new_bytes % PAGE_SIZE != 0);
        uint64_t old_pages = t->linux_process->brk_pages;
        uint64_t old_break = t->linux_process->brk_current;
        if (new_pages > LINUX_MMAP_MAX_PAGES) X86_BRK_RETURN(old_break);
        if (!linux_process_memory_budget_ok(
                t->linux_process->mmap_pages, new_pages, 0))
            X86_BRK_RETURN(old_break);
        if (new_pages > old_pages) {
            uint64_t mapped = 0;
            while (old_pages + mapped < new_pages) {
                uint64_t page = t->linux_process->brk_base +
                                (old_pages + mapped) * PAGE_SIZE;
                uint64_t frame = pmm_alloc_user_frames(1);
                if (!frame) break;
                if (vmm_map_user_owned(t->pml4, page, frame, 1) != 0) {
                    pmm_free_frames(frame, 1);
                    break;
                }
                ++mapped;
            }
            if (old_pages + mapped != new_pages) {
                while (mapped) {
                    --mapped;
                    uint64_t page = t->linux_process->brk_base +
                                    (old_pages + mapped) * PAGE_SIZE;
                    if (vmm_unmap_user_owned_range(t->pml4, page, 1) != 0)
                        kpanic("linux brk: failed to roll back heap growth");
                }
                X86_BRK_RETURN(old_break);
            }
        } else {
            for (uint64_t page_index = old_pages; page_index > new_pages;
                 --page_index) {
                uint64_t page = t->linux_process->brk_base +
                                (page_index - 1) * PAGE_SIZE;
                if (vmm_unmap_user_owned_range(t->pml4, page, 1) != 0)
                    kpanic("linux brk: failed to release heap page");
            }
        }
        t->linux_process->brk_pages = new_pages;
        t->linux_process->brk_current = a1;
        uint64_t brk_flags = spin_lock_irqsave(&process->mmap_lock);
        process->mmap_generation++;
        process->mmap_busy = 0;
        spin_unlock_irqrestore(&process->mmap_lock, brk_flags);
#undef X86_BRK_RETURN
        return a1;
    }
    case LINUX_X86_64_SYS_MUNMAP: {
        if (!a2 || (a1 & (PAGE_SIZE - 1)) ||
            a2 > UINT64_MAX - (PAGE_SIZE - 1))
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        uint64_t pages = (a2 + PAGE_SIZE - 1) / PAGE_SIZE;
        return (uint64_t)(int64_t)linux_mmap_unmap_range(t, a1, pages);
    }
    case LINUX_X86_64_SYS_MREMAP: {
        if (!a2 || !a3 || (a1 & (PAGE_SIZE - 1)) ||
            a2 > LINUX_MMAP_MAX_PAGES * PAGE_SIZE ||
            a3 > LINUX_MMAP_MAX_PAGES * PAGE_SIZE ||
            a2 > UINT64_MAX - (PAGE_SIZE - 1) ||
            a3 > UINT64_MAX - (PAGE_SIZE - 1) ||
            (a4 & ~LINUX_X86_64_MREMAP_MAYMOVE))
            return (uint64_t)(int64_t)-LINUX_EINVAL;

        uint64_t old_pages = (a2 + PAGE_SIZE - 1) / PAGE_SIZE;
        uint64_t new_pages = (a3 + PAGE_SIZE - 1) / PAGE_SIZE;
        thread_linux_process_t *process = t->linux_process;
        uint64_t mmap_flags = linux_mmap_lock_idle(process);
        int isolate = linux_mmap_isolate_private(process, a1, old_pages);
        if (isolate < 0) {
            spin_unlock_irqrestore(&process->mmap_lock, mmap_flags);
            return (uint64_t)(int64_t)isolate;
        }
        uint64_t original_generation = process->mmap_generation;
        uint32_t slot = THREAD_LINUX_MMAP_LIMIT;
        for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
            if (process->mmaps[i].address == a1 &&
                process->mmaps[i].pages == old_pages) {
                slot = i;
                break;
            }
        }
        if (slot == THREAD_LINUX_MMAP_LIMIT) {
            spin_unlock_irqrestore(&process->mmap_lock, mmap_flags);
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        }
        thread_linux_mmap_region_t *region = &process->mmaps[slot];
        if (region->flags & (THREAD_LINUX_MMAP_FILE_SHARED |
                             THREAD_LINUX_MMAP_FILE_PRIVATE)) {
            spin_unlock_irqrestore(&process->mmap_lock, mmap_flags);
            return (uint64_t)(int64_t)-LINUX_ENOSYS;
        }
        /* Lazy PROT_NONE reservations have no backing pages to move. Wine
         * commits subranges with MAP_FIXED instead of mremap. */
        if (region->flags & THREAD_LINUX_MMAP_LAZY) {
            spin_unlock_irqrestore(&process->mmap_lock, mmap_flags);
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        }
        uint64_t old_bytes = old_pages * PAGE_SIZE;
        uint64_t new_bytes = new_pages * PAGE_SIZE;
        if (new_pages == old_pages) {
            spin_unlock_irqrestore(&process->mmap_lock, mmap_flags);
            return a1;
        }

        if (new_pages < old_pages) {
            uint64_t tail = a1 + new_bytes;
            uint64_t tail_pages = old_pages - new_pages;
            if (vmm_unmap_user_owned_pages(t->pml4, tail, tail_pages) != 0) {
                spin_unlock_irqrestore(&process->mmap_lock, mmap_flags);
                return (uint64_t)(int64_t)-LINUX_EINVAL;
            }
            if (process->mmap_pages < tail_pages)
                kpanic("x86-64 mremap shrink page accounting underflow");
            linux_locked_range_update(process, tail, tail + tail_pages * PAGE_SIZE, 0);
            region->pages = new_pages;
            process->mmap_pages -= tail_pages;
            process->mmap_generation++;
            spin_unlock_irqrestore(&process->mmap_lock, mmap_flags);
            return a1;
        }

        /* File mappings are currently eager snapshots. Growing one as an
         * anonymous mapping would silently change the backing semantics. */
        uint32_t original_prot = region->prot;
        uint32_t original_flags = region->flags;
        if (!(original_flags & THREAD_LINUX_MMAP_ANONYMOUS)) {
            spin_unlock_irqrestore(&process->mmap_lock, mmap_flags);
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        }

        /* A partial mprotect can leave mixed permissions. Do not grow or
         * move such a range until permissions are tracked per page. */
        if (original_prot == UINT32_MAX) {
            spin_unlock_irqrestore(&process->mmap_lock, mmap_flags);
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        }

        uint64_t old_end = a1 + old_bytes;
        uint64_t new_end = a1 + new_bytes;
        int can_grow_in_place = new_end >= old_end &&
                                new_end <= LINUX_MMAP_TOP;
        for (uint32_t i = 0; can_grow_in_place &&
             i < process->mmap_capacity; ++i) {
            if (i == slot || !t->linux_process->mmaps[i].pages) continue;
            thread_linux_mmap_region_t *other =
                &t->linux_process->mmaps[i];
            uint64_t other_end = other->address + other->pages * PAGE_SIZE;
            if (a1 < other_end && other->address < new_end)
                can_grow_in_place = 0;
        }
        if (can_grow_in_place &&
            !linux_process_memory_budget_ok(
                process->mmap_pages, process->brk_pages,
                new_pages - old_pages)) {
            spin_unlock_irqrestore(&process->mmap_lock, mmap_flags);
            return (uint64_t)(int64_t)-LINUX_ENOMEM;
        }
        int writable = (original_prot & LINUX_X86_64_PROT_WRITE) != 0;
        int executable = (original_prot & LINUX_X86_64_PROT_EXEC) != 0;
        if (can_grow_in_place) {
            process->mmap_busy = 1;
            spin_unlock_irqrestore(&process->mmap_lock, mmap_flags);
            uint64_t added = 0;
            while (added < new_pages - old_pages) {
                uint64_t frame = pmm_alloc_user_frames(1);
                if (!frame) break;
                uint64_t address = old_end + added * PAGE_SIZE;
                int rc = executable
                    ? vmm_map_user_owned_code(t->pml4, address, frame)
                    : vmm_map_user_owned(t->pml4, address, frame, writable);
                if (rc != 0) {
                    pmm_free_frames(frame, 1);
                    break;
                }
                ++added;
            }
            if (added == new_pages - old_pages) {
                if (vmm_protect_linux_user_range(
                        t->pml4, old_end, added, writable, executable,
                        original_prot != 0) == 0) {
                    mmap_flags = spin_lock_irqsave(&process->mmap_lock);
                    if (!process->mmap_busy ||
                        process->mmaps[slot].address != a1 ||
                        process->mmaps[slot].pages != old_pages)
                        kpanic("linux mremap: lost in-place mapping lease");
                    if (process->mmap_pages > UINT64_MAX - added)
                        kpanic("x86-64 mremap page accounting overflow");
                    region->pages = new_pages;
                    process->mmap_pages += added;
                    process->mmap_generation++;
                    process->mmap_busy = 0;
                    spin_unlock_irqrestore(&process->mmap_lock, mmap_flags);
                    return a1;
                }
            }
            if (added &&
                vmm_unmap_user_owned_pages(t->pml4, old_end, added) != 0)
                kpanic("linux mremap: in-place growth rollback failed");
            linux_mmap_busy_clear(process);
        } else {
            spin_unlock_irqrestore(&process->mmap_lock, mmap_flags);
        }
        if (!(a4 & LINUX_X86_64_MREMAP_MAYMOVE))
            return (uint64_t)(int64_t)-LINUX_ENOMEM;

        uint64_t moved = linux_x86_64_syscall_dispatch(
            t, LINUX_X86_64_SYS_MMAP, 0, new_bytes, original_prot,
            ((original_flags & THREAD_LINUX_MMAP_SHARED)
                 ? LINUX_X86_64_MAP_SHARED : LINUX_X86_64_MAP_PRIVATE) |
                LINUX_X86_64_MAP_ANONYMOUS,
            UINT64_MAX, 0, 0);
        if ((int64_t)moved < 0) return moved;

        if (linux_mmap_busy_begin(process) != 0) {
            (void)linux_x86_64_mmap_discard(t, moved, new_pages);
            return (uint64_t)(int64_t)-LINUX_EAGAIN;
        }
        mmap_flags = spin_lock_irqsave(&process->mmap_lock);
        slot = THREAD_LINUX_MMAP_LIMIT;
        for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
            if (process->mmaps[i].address == a1 &&
                process->mmaps[i].pages == old_pages &&
                process->mmaps[i].prot == original_prot &&
                process->mmaps[i].flags == original_flags) {
                slot = i;
                break;
            }
        }
        if (slot == THREAD_LINUX_MMAP_LIMIT ||
            process->mmap_generation - original_generation != 1) {
            process->mmap_busy = 0;
            spin_unlock_irqrestore(&process->mmap_lock, mmap_flags);
            (void)linux_x86_64_mmap_discard(t, moved, new_pages);
            return (uint64_t)(int64_t)-LINUX_EAGAIN;
        }
        spin_unlock_irqrestore(&process->mmap_lock, mmap_flags);

        if (vmm_copy_user_owned_bytes(t->pml4, moved, a1, old_bytes) != 0) {
            linux_mmap_busy_clear(process);
            (void)linux_x86_64_mmap_discard(t, moved, new_pages);
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        }
        if (vmm_unmap_user_owned_pages(t->pml4, a1, old_pages) != 0) {
            linux_mmap_busy_clear(process);
            (void)linux_x86_64_mmap_discard(t, moved, new_pages);
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        }
        mmap_flags = spin_lock_irqsave(&process->mmap_lock);
        linux_locked_range_update(process, a1, a1 + old_pages * PAGE_SIZE, moved);
        memset(&process->mmaps[slot], 0, sizeof(process->mmaps[slot]));
        if (process->mmap_pages < old_pages)
            kpanic("x86-64 mremap move page accounting underflow");
        process->mmap_count--;
        process->mmap_pages -= old_pages;
        process->mmap_generation++;
        process->mmap_busy = 0;
        spin_unlock_irqrestore(&process->mmap_lock, mmap_flags);
        return moved;
    }
    case LINUX_X86_64_SYS_MPROTECT: {
        if (!a2 || (a1 & (PAGE_SIZE - 1)) ||
            a2 > UINT64_MAX - (PAGE_SIZE - 1) ||
            (a3 & ~(LINUX_X86_64_PROT_READ | LINUX_X86_64_PROT_WRITE |
                    LINUX_X86_64_PROT_EXEC)))
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        uint64_t pages = (a2 + PAGE_SIZE - 1) / PAGE_SIZE;
        uint64_t range_end = a1 + pages * PAGE_SIZE;
        if (range_end < a1) return (uint64_t)(int64_t)-LINUX_EINVAL;
        thread_linux_process_t *process = t->linux_process;
        uint64_t mmap_flags = linux_mmap_lock_idle(process);
        int writable = (a3 & LINUX_X86_64_PROT_WRITE) != 0;
        int executable = (a3 & LINUX_X86_64_PROT_EXEC) != 0;
        int materialize = a3 != 0;
        uint32_t overlap_count = 0;
        int image_like = 0;
        int file_shared_denied = 0;
        uint64_t lazy_pages = 0;
        for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
            thread_linux_mmap_region_t *region = &t->linux_process->mmaps[i];
            if (!region->pages) continue;
            uint64_t region_end = region->address + region->pages * PAGE_SIZE;
            if (a1 >= region_end || range_end <= region->address) continue;
            overlap_count++;
            if ((region->flags & (THREAD_LINUX_MMAP_FILE_SHARED |
                                  THREAD_LINUX_MMAP_LAZY)) ||
                !(region->flags & THREAD_LINUX_MMAP_ANONYMOUS))
                image_like = 1;
            if (writable &&
                (region->flags & THREAD_LINUX_MMAP_FILE_SHARED) &&
                !vfs_file_allows_shared_write(region->backing_file))
                file_shared_denied = 1;
            if (region->flags & THREAD_LINUX_MMAP_LAZY) {
                uint64_t start = a1 > region->address ? a1 : region->address;
                uint64_t stop = range_end < region_end ? range_end : region_end;
                if (stop > start) lazy_pages += (stop - start) / PAGE_SIZE;
            }
        }
#define X86_MPROTECT_RETURN(value, reason) do { \
            spin_unlock_irqrestore(&process->mmap_lock, mmap_flags); \
            kprintf("linux mprotect failed: address=%lx bytes=%lu prot=%lx regions=%u reason=%s errno=%ld\n", \
                    a1, pages * PAGE_SIZE, a3, overlap_count, reason, \
                    (long)(-(int64_t)(value))); \
            return (uint64_t)(int64_t)(value); \
        } while (0)
        if (file_shared_denied)
            X86_MPROTECT_RETURN((uint64_t)(int64_t)-LINUX_EACCES,
                                 "file-shared-write");
        if (materialize && lazy_pages &&
            !linux_process_memory_budget_ok(process->mmap_pages,
                                            process->brk_pages, lazy_pages))
            X86_MPROTECT_RETURN((uint64_t)(int64_t)-LINUX_ENOMEM, "budget");
        int needed = 0;
        if (linux_mmap_private_boundary(process, a1)) needed++;
        if (linux_mmap_private_boundary(process, range_end)) needed++;
        if (needed && linux_mmap_reserve_slots(process, (uint32_t)needed) != 0)
            X86_MPROTECT_RETURN((uint64_t)(int64_t)-LINUX_ENOMEM, "slots");
        if (linux_mmap_split_private_at(process, a1) < 0 ||
            linux_mmap_split_private_at(process, range_end) < 0)
            X86_MPROTECT_RETURN((uint64_t)(int64_t)-LINUX_ENOMEM, "split");
        uint64_t mapped_lazy = 0;
        if (materialize && lazy_pages) {
            for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
                thread_linux_mmap_region_t *region =
                    &t->linux_process->mmaps[i];
                if (!region->pages ||
                    !(region->flags & THREAD_LINUX_MMAP_LAZY))
                    continue;
                uint64_t region_end =
                    region->address + region->pages * PAGE_SIZE;
                if (region->address < a1 || region_end > range_end)
                    continue;
                for (uint64_t page = region->address; page < region_end;
                     page += PAGE_SIZE) {
                    if (mapped_lazy >= lazy_pages) break;
                    uint64_t frame = pmm_alloc_user_frames(1);
                    if (!frame) {
                        linux_mmap_unmap_lazy_pages(t, a1, range_end);
                        X86_MPROTECT_RETURN(
                            (uint64_t)(int64_t)-LINUX_ENOMEM,
                            "lazy-frame");
                    }
                    if (vmm_map_user_owned(t->pml4, page, frame,
                                           writable) != 0) {
                        pmm_free_frames(frame, 1);
                        linux_mmap_unmap_lazy_pages(t, a1, range_end);
                        X86_MPROTECT_RETURN(
                            (uint64_t)(int64_t)-LINUX_ENOMEM,
                            "lazy-map");
                    }
                    mapped_lazy++;
                }
            }
            if (mapped_lazy != lazy_pages) {
                linux_mmap_unmap_lazy_pages(t, a1, range_end);
                X86_MPROTECT_RETURN((uint64_t)(int64_t)-LINUX_EINVAL,
                                     "lazy-count");
            }
        }
        if (materialize) {
            if (vmm_protect_linux_user_range(t->pml4, a1, pages, writable,
                                             executable, 1) != 0) {
                if (lazy_pages)
                    linux_mmap_unmap_lazy_pages(t, a1, range_end);
                X86_MPROTECT_RETURN((uint64_t)(int64_t)-LINUX_EINVAL,
                                     "vmm-protect");
            }
        } else if (!lazy_pages) {
            if (vmm_protect_linux_user_range(t->pml4, a1, pages, 0, 0,
                                             0) != 0)
                X86_MPROTECT_RETURN((uint64_t)(int64_t)-LINUX_EINVAL,
                                     "vmm-protect");
        } else {
            uint64_t cursor = a1;
            int protect_ok = 1;
            while (cursor < range_end) {
                uint64_t next_lazy = UINT64_MAX;
                for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
                    thread_linux_mmap_region_t *region =
                        &t->linux_process->mmaps[i];
                    if (!region->pages ||
                        !(region->flags & THREAD_LINUX_MMAP_LAZY))
                        continue;
                    if (region->address >= cursor &&
                        region->address < range_end &&
                        region->address < next_lazy)
                        next_lazy = region->address;
                }
                if (next_lazy == UINT64_MAX) {
                    if (vmm_protect_linux_user_range(
                            t->pml4, cursor,
                            (range_end - cursor) / PAGE_SIZE, 0, 0,
                            0) != 0)
                        protect_ok = 0;
                    break;
                }
                if (next_lazy > cursor &&
                    vmm_protect_linux_user_range(
                        t->pml4, cursor,
                        (next_lazy - cursor) / PAGE_SIZE, 0, 0, 0) != 0) {
                    protect_ok = 0;
                    break;
                }
                uint64_t lazy_end = 0;
                for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
                    thread_linux_mmap_region_t *region =
                        &t->linux_process->mmaps[i];
                    if (!region->pages ||
                        !(region->flags & THREAD_LINUX_MMAP_LAZY))
                        continue;
                    if (region->address == next_lazy) {
                        lazy_end = region->address +
                                   region->pages * PAGE_SIZE;
                        break;
                    }
                }
                if (!lazy_end || lazy_end <= cursor) {
                    protect_ok = 0;
                    break;
                }
                cursor = lazy_end;
            }
            if (!protect_ok)
                X86_MPROTECT_RETURN((uint64_t)(int64_t)-LINUX_EINVAL,
                                     "vmm-protect");
        }
        if (materialize && lazy_pages) {
            if (process->mmap_pages > UINT64_MAX - lazy_pages)
                kpanic("x86-64 mprotect lazy accounting overflow");
            process->mmap_pages += lazy_pages;
        }
        for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
            thread_linux_mmap_region_t *region = &t->linux_process->mmaps[i];
            if (!region->pages) continue;
            uint64_t region_end = region->address + region->pages * PAGE_SIZE;
            if (a1 >= region_end || range_end <= region->address) continue;
            if (region->flags & THREAD_LINUX_MMAP_LAZY) {
                if (materialize) {
                    region->flags &= ~THREAD_LINUX_MMAP_LAZY;
                    region->prot = (uint32_t)a3;
                } else {
                    region->prot = 0;
                }
            } else if (a1 <= region->address &&
                       range_end >= region_end) {
                region->prot = (uint32_t)a3;
            } else {
                region->prot = UINT32_MAX;
            }
        }
        for (uint32_t i = 0; i < process->mmap_capacity; ++i) {
            thread_linux_mmap_region_t *region = &t->linux_process->mmaps[i];
            if (!linux_mmap_is_private_anonymous(region) ||
                (region->flags & THREAD_LINUX_MMAP_LAZY) ||
                region->prot == UINT32_MAX)
                continue;
            linux_mmap_join_private(process, region);
        }
        process->mmap_generation++;
        spin_unlock_irqrestore(&process->mmap_lock, mmap_flags);
        if (image_like || overlap_count > 1)
            kprintf("linux mprotect: address=%lx bytes=%lu prot=%lx regions=%u result=0\n",
                    a1, pages * PAGE_SIZE, a3, overlap_count);
#undef X86_MPROTECT_RETURN
        return 0;
    }
    case LINUX_X86_64_SYS_WRITE: {
        int64_t eventfd_result = linux_eventfd_io(
            t, a1, a2, a3, 1);
        if (eventfd_result != INT64_MIN)
            return (uint64_t)eventfd_result;
        thread_linux_socket_t *socket = linux_socket_acquire(t, a1);
        if (socket) {
            if (socket->local_pipe_end == 1) {
                linux_socket_release(socket, 1);
                return (uint64_t)(int64_t)-LINUX_EBADF;
            }
            if (a3 > LINUX_FILE_IO_MAX || a2 > UINT64_MAX - a3) {
                linux_socket_release(socket, 1);
                return (uint64_t)(int64_t)-LINUX_EINVAL;
            }
            if (a3 && !user_range(t, a2, a3, 0)) {
                linux_socket_release(socket, 1);
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            }
            if (!a3) {
                linux_socket_release(socket, 1);
                return 0;
            }
            uint8_t *buffer = kmalloc((size_t)a3);
            if (!buffer) {
                linux_socket_release(socket, 1);
                return (uint64_t)(int64_t)-LINUX_ENOMEM;
            }
            if (copy_from_user(t, a2, buffer, a3) != 0) {
                kfree(buffer);
                linux_socket_release(socket, 1);
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            }
            ssize_t sent;
            int error = 0;
            if (socket->backend == LINUX_LOCAL_SOCKET_BACKEND) {
                sent = (ssize_t)linux_local_socket_write(
                    socket, buffer, (size_t)a3);
                if (sent < 0) error = (int)-sent;
            } else {
                sent = lwip_send(socket->lwip_fd, buffer,
                                 (size_t)a3, 0);
                if (sent < 0) error = linux_socket_errno();
            }
            linux_socket_release(socket, 1);
            kfree(buffer);
            return (uint64_t)(int64_t)(sent < 0 ? -error : sent);
        }
        vfs_file_t *file = NULL;
        uint32_t open_flags = 0;
        int console = 0;
        if (a1 == 0 && !linux_fd_in_use(t->linux_process, 0))
            return (uint64_t)(int64_t)-LINUX_EBADF;
        if (a1 < 3 &&
            !linux_fd_in_use(t->linux_process, (uint32_t)a1)) {
            if (a1 > 2 || !(t->linux_process->stdio_open_mask & (1U << a1)))
                return (uint64_t)(int64_t)-LINUX_EBADF;
            console = 1;
        } else {
            int acquire_rc = linux_file_acquire(t, a1, &file,
                                                &open_flags);
            if (acquire_rc != 0)
                return (uint64_t)(int64_t)acquire_rc;
        }
        if (!console && !(open_flags & 3U)) {
            linux_file_release(file);
            return (uint64_t)(int64_t)-LINUX_EBADF;
        }
        /* memfd is anonymous, per-handle storage created for IPC and shared
         * memory. Requiring persistent-filesystem write authority here would
         * make a received writable memfd unusable as a Wayland transfer FD. */
        if (!console && !vfs_file_is_memfd(file) &&
            !(t->linux_process->vfs_rights & THREAD_LINUX_VFS_WRITE)) {
            linux_file_release(file);
            return (uint64_t)(int64_t)-LINUX_EACCES;
        }
        if (!a3) {
            linux_file_release(file);
            return 0;
        }
        if (console ? a3 > LINUX_FILE_IO_MAX
                    : a3 > LINUX_FILE_WRITE_MAX) {
            linux_file_release(file);
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        }
        if (a2 > UINT64_MAX - a3) {
            linux_file_release(file);
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        }
        uint8_t stack_buffer[LINUX_FILE_WRITE_STACK_CHUNK];
        uint8_t *write_buffer = stack_buffer;
        size_t chunk_size = 256U;
        if (!console) {
            write_buffer = linux_x86_file_write_staging(
                a3, stack_buffer, sizeof(stack_buffer), &chunk_size);
        }
        linux_x86_file_write_context_t write_context = {
            .thread = t,
            .file = file,
            .console = console,
        };
        int write_error = 0;
        uint64_t total = linux_file_write_chunks(
            &linux_x86_file_write_ops, &write_context, a2, a3,
            write_buffer, chunk_size, &write_error);
        if (write_buffer != stack_buffer) kfree(write_buffer);
        linux_file_release(file);
        if (write_error && !total)
            return (uint64_t)(int64_t)-write_error;
        if (!total && a3) return (uint64_t)(int64_t)-LINUX_EIO;
        return total;
    }
    case LINUX_X86_64_SYS_NANOSLEEP: {
        linux_x86_64_timespec_t request;
        if (copy_from_user(t, a1, &request, sizeof(request)) != 0)
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        if (request.tv_sec < 0 || request.tv_nsec < 0 ||
            request.tv_nsec >= 1000000000LL ||
            (uint64_t)request.tv_sec > UINT64_MAX / APIC_TIMER_HZ)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        uint64_t ticks = (uint64_t)request.tv_sec * APIC_TIMER_HZ;
        uint64_t fractional_ticks =
            ((uint64_t)request.tv_nsec * APIC_TIMER_HZ + 999999999ULL) /
            1000000000ULL;
        if (ticks > UINT64_MAX - fractional_ticks)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        sched_sleep_ticks(ticks + fractional_ticks);
        return 0;
    }
    case LINUX_X86_64_SYS_CLOCK_NANOSLEEP: {
        int realtime_clock = a1 == 0; /* CLOCK_REALTIME */
        if ((!realtime_clock &&
             a1 != LINUX_X86_64_CLOCK_MONOTONIC &&
             a1 != LINUX_X86_64_CLOCK_MONOTONIC_COARSE) || (a2 & ~1ULL))
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        linux_x86_64_timespec_t request;
        if (copy_from_user(t, a3, &request, sizeof(request)) != 0)
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        if (request.tv_sec < 0 || request.tv_nsec < 0 ||
            request.tv_nsec >= 1000000000LL ||
            (uint64_t)request.tv_sec > UINT64_MAX / APIC_TIMER_HZ)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        uint64_t seconds = (uint64_t)request.tv_sec;
        uint64_t nanoseconds = (uint64_t)request.tv_nsec;
        if ((a2 & 1U) && realtime_clock) {
            kernel_timespec64_t now;
            if (kernel_clock_get_realtime(apic_ticks(), &now) != 0)
                return (uint64_t)(int64_t)-LINUX_EIO;
            if (request.tv_sec < now.tv_sec ||
                (request.tv_sec == now.tv_sec &&
                 request.tv_nsec <= now.tv_nsec)) {
                seconds = 0;
                nanoseconds = 0;
            } else {
                int64_t delta_seconds = request.tv_sec - now.tv_sec;
                int64_t delta_nanoseconds = request.tv_nsec - now.tv_nsec;
                if (delta_nanoseconds < 0) {
                    --delta_seconds;
                    delta_nanoseconds += 1000000000LL;
                }
                seconds = (uint64_t)delta_seconds;
                nanoseconds = (uint64_t)delta_nanoseconds;
            }
        }
        uint64_t ticks = seconds * APIC_TIMER_HZ;
        uint64_t fractional_ticks =
            (nanoseconds * APIC_TIMER_HZ + 999999999ULL) /
            1000000000ULL;
        if (ticks > UINT64_MAX - fractional_ticks)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        ticks += fractional_ticks;
        if ((a2 & 1U) && !realtime_clock) {
            uint64_t now = apic_ticks();
            ticks = ticks > now ? ticks - now : 0;
        }
        if (ticks) sched_sleep_ticks(ticks);
        return 0;
    }
    case LINUX_X86_64_SYS_FUTEX: {
        return linux_futex_syscall(t, a1, a2, a3, a4, a6);
    }
    case LINUX_X86_64_SYS_GETRANDOM: {
        const uint64_t valid_flags = 1U | 2U | 4U; /* NONBLOCK/RANDOM/INSECURE */
        if (a3 & ~valid_flags)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        uint64_t amount = a2 < LINUX_RANDOM_MAX ? a2 : LINUX_RANDOM_MAX;
        uint8_t buffer[256];
        uint64_t total = 0;
        while (total < amount) {
            size_t chunk = (size_t)(amount - total);
            if (chunk > sizeof(buffer)) chunk = sizeof(buffer);
            if (kernel_rng_bytes(buffer, chunk) != 0)
                return total ? total : (uint64_t)(int64_t)-LINUX_EIO;
            if (a1 > UINT64_MAX - total ||
                copy_to_user(t, a1 + total, buffer, chunk) != 0)
                return total ? total : (uint64_t)(int64_t)-LINUX_EFAULT;
            total += chunk;
        }
        return total;
    }
    case LINUX_X86_64_SYS_SCHED_YIELD:
        sched_yield();
        return 0;
    case LINUX_X86_64_SYS_SCHED_GETAFFINITY: {
        int64_t pid = (int64_t)a1;
        /* Linux accepts a CPU-mask buffer larger than cpumask_t, writes
         * cpumask_size() bytes and returns that size.  libnuma probes with
         * 512-byte and larger masks; rejecting those lengths makes it derive
         * a negative CPU count and fail later with a bogus bitmask OOM. */
        if (pid < INT32_MIN || pid > INT32_MAX || a2 < sizeof(uint64_t) || !a3)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        uint64_t mask = 0;
        int rc = sched_linux_get_affinity(t, (int32_t)pid, &mask);
        if (rc != 0) return (uint64_t)(int64_t)rc;
        if (copy_to_user(t, a3, &mask, sizeof(mask)) != 0)
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        return sizeof(mask);
    }
    case LINUX_X86_64_SYS_SCHED_SETAFFINITY: {
        int64_t pid = (int64_t)a1;
        if (pid < INT32_MIN || pid > INT32_MAX || a2 < sizeof(uint64_t) || !a3)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        uint64_t requested = 0;
        if (copy_from_user(t, a3, &requested, sizeof(requested)) != 0)
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        int rc = sched_linux_set_affinity(t, (int32_t)pid, requested);
        return rc == 0 ? 0 : (uint64_t)(int64_t)rc;
    }
    case LINUX_X86_64_SYS_GETPID:
        return t->group_id ? t->group_id : t->id;
    case LINUX_X86_64_SYS_GETPPID:
        /* Boot-launched Linux tasks have the kernel as their parent. */
        return linux_x86_64_getppid(t);
    case LINUX_X86_64_SYS_GETTID:
        return t->id;
    case LINUX_X86_64_SYS_SET_ROBUST_LIST:
        if (a2 != 3U * sizeof(uint64_t))
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        t->linux_robust_list_head = a1;
        t->linux_robust_list_length = a2;
        return 0;
    case LINUX_X86_64_SYS_GET_ROBUST_LIST: {
        uint64_t head;
        uint64_t length;
        if (a1 != 0 && a1 != t->id) {
            sched_lock();
            thread_t *target = sched_find_group_member_locked(t, a1);
            if (!target) {
                sched_unlock();
                return (uint64_t)(int64_t)-LINUX_ESRCH;
            }
            if (!a2 || !a3) {
                sched_unlock();
                return (uint64_t)(int64_t)-LINUX_EFAULT;
            }
            head = target->linux_robust_list_head;
            length = target->linux_robust_list_length;
            sched_unlock();
        } else {
            if (!a2 || !a3) return (uint64_t)(int64_t)-LINUX_EFAULT;
            head = t->linux_robust_list_head;
            length = t->linux_robust_list_length;
        }
        if (copy_to_user(t, a2, &head, sizeof(head)) != 0 ||
            copy_to_user(t, a3, &length, sizeof(length)) != 0)
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        return 0;
    }
    case LINUX_X86_64_SYS_GETCPU: {
        int count = smp_cpu_count();
        percpu_t *cpu = percpu_self();
        if (count <= 0 || !cpu || cpu->cpu_index >= (uint32_t)count)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        uint32_t cpu_index = cpu->cpu_index;
        uint32_t node = 0;
        if (a1 && copy_to_user(t, a1, &cpu_index, sizeof(cpu_index)) != 0)
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        if (a2 && copy_to_user(t, a2, &node, sizeof(node)) != 0)
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        return 0;
    }
    case LINUX_X86_64_SYS_UNAME: {
        const linux_x86_64_utsname_t name = {
            .sysname = "Linux",
            .nodename = "localhost",
            .release = "0.1.0",
            .version = "OS",
            .machine = "x86_64",
            .domainname = "localdomain",
        };
        return copy_to_user(t, a1, &name, sizeof(name)) == 0
                   ? 0 : (uint64_t)(int64_t)-LINUX_EFAULT;
    }
    case LINUX_X86_64_SYS_SYSINFO: {
        uint64_t used_pages = 0, total_pages = 0;
        pmm_stats(&used_pages, &total_pages);
        linux_x86_64_sysinfo_t info = {0};
        info.uptime = (int64_t)(apic_ticks() / APIC_TIMER_HZ);
        info.totalram = total_pages;
        info.freeram = total_pages > used_pages
            ? total_pages - used_pages : 0;
        info.procs = sched_user_process_count();
        info.mem_unit = PAGE_SIZE;
        return copy_to_user(t, a1, &info, sizeof(info)) == 0
                   ? 0 : (uint64_t)(int64_t)-LINUX_EFAULT;
    }
    case LINUX_X86_64_SYS_GETRLIMIT:
    case LINUX_X86_64_SYS_PRLIMIT64: {
        uint64_t resource = number == LINUX_X86_64_SYS_GETRLIMIT ? a1 : a2;
        uint64_t old_limit = number == LINUX_X86_64_SYS_GETRLIMIT ? a2 : a4;
        if (number == LINUX_X86_64_SYS_PRLIMIT64) {
            if (a1 != 0 && a1 != (t->group_id ? t->group_id : t->id))
                return (uint64_t)(int64_t)-LINUX_ESRCH;
            if (a3) return (uint64_t)(int64_t)-LINUX_EPERM;
        }
        if (resource > 15)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        uint64_t limit = UINT64_MAX;
        switch (resource) {
        case 2: /* RLIMIT_DATA: linux brk is capped at 16 MiB. */
            limit = 16ULL * 1024 * 1024;
            break;
        case 3: /* The Linux ELF loader maps this usable stack capacity. */
            limit = LINUX_USER_STACK_PAGES * PAGE_SIZE;
            break;
        case 4: /* Core dumps are not implemented. */
            limit = 0;
            break;
        case 7: /* Fixed per-thread descriptor table. */
            limit = THREAD_LINUX_FD_LIMIT;
            break;
        case 8: /* RLIMIT_MEMLOCK */
            limit = THREAD_LINUX_LOCKED_PAGE_LIMIT * PAGE_SIZE;
            break;
        default:
            break;
        }
        const linux_x86_64_rlimit_t value = {
            .current = limit,
            .maximum = limit,
        };
        return copy_to_user(t, old_limit, &value, sizeof(value)) == 0
                   ? 0 : (uint64_t)(int64_t)-LINUX_EFAULT;
    }
    case LINUX_X86_64_SYS_SET_TID_ADDRESS:
        if (a1 && ((a1 & 3U) ||
                   !user_range(t, a1, sizeof(uint32_t), 1)))
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        sched_lock();
        if (a1 && !user_range(t, a1, sizeof(uint32_t), 1)) {
            sched_unlock();
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        }
        t->linux_clear_tid_address = a1;
        sched_unlock();
        return t->id;
    case LINUX_X86_64_SYS_CLOCK_GETTIME: {
        uint32_t clock_id = (uint32_t)a1;
        if (clock_id != LINUX_X86_64_CLOCK_REALTIME &&
            clock_id != LINUX_X86_64_CLOCK_MONOTONIC &&
            clock_id != LINUX_X86_64_CLOCK_PROCESS_CPUTIME_ID &&
            clock_id != LINUX_X86_64_CLOCK_THREAD_CPUTIME_ID &&
            clock_id != LINUX_X86_64_CLOCK_MONOTONIC_RAW &&
            clock_id != LINUX_X86_64_CLOCK_REALTIME_COARSE &&
            clock_id != LINUX_X86_64_CLOCK_MONOTONIC_COARSE &&
            clock_id != LINUX_X86_64_CLOCK_BOOTTIME &&
            clock_id != LINUX_X86_64_CLOCK_BOOTTIME_COARSE)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        linux_x86_64_timespec_t now;
        if (clock_id == LINUX_X86_64_CLOCK_PROCESS_CPUTIME_ID ||
            clock_id == LINUX_X86_64_CLOCK_THREAD_CPUTIME_ID) {
            sched_lock();
            uint64_t ticks = clock_id ==
                    LINUX_X86_64_CLOCK_PROCESS_CPUTIME_ID
                ? t->group_vruntime : t->cpu_ticks;
            sched_unlock();
            now.tv_sec = (int64_t)(ticks / APIC_TIMER_HZ);
            now.tv_nsec = (int64_t)((ticks % APIC_TIMER_HZ) *
                                    (1000000000ULL / APIC_TIMER_HZ));
        } else if (clock_id == LINUX_X86_64_CLOCK_REALTIME ||
                   clock_id == LINUX_X86_64_CLOCK_REALTIME_COARSE) {
            kernel_timespec64_t realtime;
            if (kernel_clock_get_realtime(apic_ticks(), &realtime) != 0)
                return (uint64_t)(int64_t)-LINUX_EIO;
            now.tv_sec = realtime.tv_sec;
            now.tv_nsec = realtime.tv_nsec;
        } else {
            uint64_t ticks = apic_ticks();
            now.tv_sec = (int64_t)(ticks / APIC_TIMER_HZ);
            now.tv_nsec = (int64_t)((ticks % APIC_TIMER_HZ) *
                                    (1000000000ULL / APIC_TIMER_HZ));
        }
        return copy_to_user(t, a2, &now, sizeof(now)) == 0
                   ? 0 : (uint64_t)(int64_t)-LINUX_EFAULT;
    }
    case LINUX_X86_64_SYS_CLOCK_GETRES: {
        if (a1 != 0 && a1 != LINUX_X86_64_CLOCK_MONOTONIC &&
            a1 != LINUX_X86_64_CLOCK_PROCESS_CPUTIME_ID &&
            a1 != LINUX_X86_64_CLOCK_THREAD_CPUTIME_ID &&
            a1 != LINUX_X86_64_CLOCK_MONOTONIC_RAW &&
            a1 != LINUX_X86_64_CLOCK_REALTIME_COARSE &&
            a1 != LINUX_X86_64_CLOCK_MONOTONIC_COARSE &&
            a1 != LINUX_X86_64_CLOCK_BOOTTIME &&
            a1 != LINUX_X86_64_CLOCK_BOOTTIME_COARSE)
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        if (!a2) return 0;
        const linux_x86_64_timespec_t resolution = {
            .tv_sec = 0,
            .tv_nsec = 1000000000 / APIC_TIMER_HZ,
        };
        return copy_to_user(t, a2, &resolution, sizeof(resolution)) == 0
                   ? 0 : (uint64_t)(int64_t)-LINUX_EFAULT;
    }
    case LINUX_X86_64_SYS_GETTIMEOFDAY: {
        kernel_timespec64_t realtime;
        struct {
            int64_t tv_sec;
            int64_t tv_usec;
        } value;
        if (kernel_clock_get_realtime(apic_ticks(), &realtime) != 0)
            return (uint64_t)(int64_t)-LINUX_EIO;
        value.tv_sec = realtime.tv_sec;
        value.tv_usec = realtime.tv_nsec / 1000;
        if (a1 && copy_to_user(t, a1, &value, sizeof(value)) != 0)
            return (uint64_t)(int64_t)-LINUX_EFAULT;
        if (a2) {
            const uint32_t timezone[2] = {0, 0};
            if (copy_to_user(t, a2, timezone, sizeof(timezone)) != 0)
                return (uint64_t)(int64_t)-LINUX_EFAULT;
        }
        return 0;
    }
    case LINUX_X86_64_SYS_EXIT: {
        int wait_status = linux_wait_exit_status(a1);
        /* SYS_exit terminates only the calling thread. The status is consumed
         * by syscall_thread_exit_locked() only if this thread is the last live
         * member of its thread group; a non-last exit records no wait status
         * and sends no SIGCHLD. */
        if (linux_thread_exit_pending_set(t->id, wait_status) != 0) {
            /* The table is sized to the thread table and every thread death
             * consumes its entry, so this cannot fail while that invariant
             * holds. Keep the single-live-thread case correct regardless. */
            sched_lock();
            if (sched_linux_group_thread_count_locked(
                    linux_x86_64_tgid(t)) == 1)
                linux_x86_64_process_exit_record_locked(
                    linux_x86_64_tgid(t), wait_status);
            sched_unlock();
        }
        thread_exit_linux();
    }
    case LINUX_X86_64_SYS_WAIT4:
        return linux_x86_64_wait4(t, a1, a2, a3, a4);
    case LINUX_X86_64_SYS_WAITID: {
        const uint32_t supported = 1U | 2U | 4U | 8U | 0x01000000U;
        if (a1 > 2 || (a4 & ~supported) || !(a4 & (2U | 4U | 8U)))
            return (uint64_t)(int64_t)-LINUX_EINVAL;
        return (uint64_t)(int64_t)-LINUX_ECHILD;
    }
    case LINUX_X86_64_SYS_EXIT_GROUP: {
        uint64_t tgid = linux_x86_64_tgid(t);
        linux_child_mark_exited(tgid, linux_wait_exit_status(a1));
        linux_child_detach_children(tgid);
        if (t->name && strcmp(t->name, "linux-mlibc") == 0)
            kprintf("mlibc: dynamic sample exited with status %lu\n", a1);
        if (t->name && strcmp(t->name, "linux-sdl3-framebuffer") == 0)
            kprintf("SDL3 framebuffer demo exited with status %lu\n", a1);
        if (t->name && strcmp(t->name, "linux-dbus-smoke") == 0)
            kprintf("dbus-smoke: exited with status %lu\n", a1);
        if (t->name && strcmp(t->name, "linux-dbus-send-smoke") == 0)
            kprintf("dbus-send-smoke: exited with status %lu\n", a1);
        thread_exit_group_with_status((int32_t)(uint32_t)a1);
    }
    case 500:
        /* Debug-only: dump per-CPU current Linux task names and user RIPs.
         * Used by the Krita trace launcher to sample a stalled GUI. */
        smp_debug_dump();
        return 0;
    case 501:
        /* Debug-only: list every live Krita thread, including threads that
         * are blocked and therefore invisible to the per-CPU sampler. */
        sched_debug_threads();
        return 0;
    default:
        return (uint64_t)(int64_t)-LINUX_ENOSYS;
    }
}
#endif

int syscall_cleanup_thread_resources_locked(struct thread *opaque_thread) {
#if defined(__x86_64__)
    thread_t *thread = (thread_t *)opaque_thread;
    if (!thread) return 0;
    linux_futex_remove_locked(thread);
    thread_linux_process_t *process = thread->linux_process;
    if (!process) return 0;
    if (!process->refs) kpanic("linux process reference underflow");
    thread->linux_process = 0;
    if (--process->refs) return 1;
    thread->reap_linux_process = process;
    return 2;
#elif defined(__aarch64__)
    thread_t *thread = (thread_t *)opaque_thread;
    if (!thread) return 0;
    linux_futex_remove_locked(thread);
    thread_linux_process_t *process = thread->linux_process;
    if (!process) return 0;
    thread->linux_process = 0;
    if (!process->refs) kpanic("linux AArch64 process reference underflow");
    if (--process->refs) return 1;
    thread->reap_linux_process = process;
    return 2;
#else
    (void)opaque_thread;
    return 0;
#endif
}

static int linux_vfs_lock_try_acquire_reaper(uint64_t *flags_out) {
    thread_t *self = sched_current();
    if (!self || !flags_out) return -1;
    sched_lock();
    if (linux_vfs_lock_poisoned) {
        sched_unlock();
        return -1;
    }
    if (linux_vfs_lock_owner) {
        sched_unlock();
        return 0;
    }
    linux_vfs_lock_owner = self;
    sched_unlock();
    *flags_out = 0;
    return 1;
}

int syscall_cleanup_thread_vfs_resources(struct thread *opaque_thread) {
    thread_t *thread = (thread_t *)opaque_thread;
    if (!thread) return 1;
    int has_windows_resources = 0;
#if defined(__x86_64__)
    if (thread->syscall_personality == THREAD_SYSCALL_WINDOWS_X64) {
        for (uint32_t slot = 0; slot < THREAD_WINDOWS_FILE_LIMIT; ++slot) {
            if (thread->windows_vfs_files[slot] ||
                thread->windows_vfs_file_paths[slot])
                has_windows_resources = 1;
        }
    }
#endif
    thread_linux_process_t *process = thread->reap_linux_process;
    if (!process && !has_windows_resources) {
        if (!thread->linux_exec_reap_process) return 1;
        linux_retry_exec_reap(thread);
        return thread->linux_exec_reap_process ? 0 : 1;
    }
    uint64_t flags = 0;
    int lock_result = linux_vfs_lock_try_acquire_reaper(&flags);
    if (lock_result <= 0) return lock_result;
#if defined(__x86_64__)
    if (has_windows_resources) {
        for (uint32_t slot = 0; slot < THREAD_WINDOWS_FILE_LIMIT; ++slot) {
            if (thread->windows_vfs_files[slot]) {
                (void)vfs_close(thread->windows_vfs_files[slot]);
                thread->windows_vfs_files[slot] = 0;
            }
            windows_vfs_path_release_locked(thread, slot);
            thread->windows_vfs_file_access[slot] = 0;
        }
    }
#endif
    if (process) {
        thread->reap_linux_process = 0;
        linux_record_close_all(process);
        for (uint32_t slot = 0; slot < process->mmap_capacity; ++slot) {
            vfs_file_t *backing = process->mmaps[slot].backing_file;
            if (backing) {
                (void)vfs_close(backing);
                process->mmaps[slot].backing_file = 0;
            }
        }
    }
    for (uint32_t fd = 0; fd < THREAD_LINUX_FD_LIMIT; ++fd) {
        if (process && process->fds[fd]) {
            (void)vfs_close(process->fds[fd]);
            process->fds[fd] = 0;
        }
        if (process && process->dir_fds[fd]) {
            (void)vfs_closedir(process->dir_fds[fd]);
            process->dir_fds[fd] = 0;
        }
        if (process && process->sockets[fd]) {
#if defined(__x86_64__)
            thread_linux_socket_t *retired =
                linux_socket_drop_locked(process->sockets[fd]);
            process->sockets[fd] = 0;
            if (retired) linux_socket_close_deferred(retired);
#else
            thread_linux_socket_t *socket = process->sockets[fd];
            process->sockets[fd] = 0;
            if (linux_socket_reference_drop(socket))
                linux_aarch64_socket_close_deferred(socket);
#endif
        }
        if (process && process->epolls[fd]) {
            thread_linux_epoll_t *epoll = process->epolls[fd];
            process->epolls[fd] = 0;
            if (linux_epoll_drop(epoll)) kfree(epoll);
        }
        if (process && process->eventfds[fd]) {
            thread_linux_eventfd_t *eventfd = process->eventfds[fd];
            process->eventfds[fd] = 0;
            if (linux_eventfd_drop(eventfd)) kfree(eventfd);
        }
    }
    if (process) process->stdio_open_mask = 0;
    linux_vfs_lock_release(flags);
    if (process) {
        if (!linux_display_process_cleanup(process)) {
            thread->reap_linux_process = process;
            return 0;
        }
#if defined(__x86_64__)
        x86_ldt_free_process(process);
#endif
        kfree(process->mmaps);
        kfree(process);
    }
    if (thread->linux_exec_reap_process) {
        linux_retry_exec_reap(thread);
        if (thread->linux_exec_reap_process) return 0;
    }
    return 1;
}

void syscall_abandon_thread_vfs_resources(struct thread *opaque_thread) {
    thread_t *thread = (thread_t *)opaque_thread;
    if (!thread) return;
    thread_linux_process_t *process = thread->reap_linux_process;
    if (!process) {
        linux_retry_exec_reap(thread);
        return;
    }
    thread->reap_linux_process = 0;
    linux_record_close_all(process);
    for (uint32_t fd = 0; fd < THREAD_LINUX_FD_LIMIT; ++fd) {
        /* Do not call VFS close on a backend whose operation may be partial. */
        process->fds[fd] = 0;
        process->dir_fds[fd] = 0;
        if (process->sockets[fd]) {
            thread_linux_socket_t *socket = process->sockets[fd];
            process->sockets[fd] = 0;
#if defined(__x86_64__)
            thread_linux_socket_t *retired = linux_socket_drop_locked(socket);
            if (retired) linux_socket_close_deferred(retired);
#elif defined(__aarch64__)
            if (linux_socket_reference_drop(socket))
                linux_aarch64_socket_close_deferred(socket);
#endif
        }
        if (process->epolls[fd]) {
            thread_linux_epoll_t *epoll = process->epolls[fd];
            process->epolls[fd] = 0;
            if (linux_epoll_drop(epoll)) kfree(epoll);
        }
        if (process->eventfds[fd]) {
            thread_linux_eventfd_t *eventfd = process->eventfds[fd];
            process->eventfds[fd] = 0;
            if (linux_eventfd_drop(eventfd)) kfree(eventfd);
        }
    }
    process->stdio_open_mask = 0;
    if (!linux_display_process_cleanup(process)) {
        thread->reap_linux_process = process;
        return;
    }
#if defined(__x86_64__)
    x86_ldt_free_process(process);
#endif
    kfree(process->mmaps);
    kfree(process);
    linux_retry_exec_reap(thread);
}

#if defined(__x86_64__)
#define IA32_EFER 0xC0000080
#define IA32_STAR 0xC0000081
#define IA32_LSTAR 0xC0000082
#define IA32_SFMASK 0xC0000084

#define EFER_SCE (1ULL << 0)

/* GDT layout (gdt.c): 0x08 kcode, 0x10 kdata, 0x23 ucode32, 0x2b udata,
 * 0x33 ucode64, 0x38 TSS.
 * SYSCALL:  CS <- STAR[47:32], SS <- +8          (kernel)
 * SYSRET:   CS <- STAR[63:48]+16, SS <- +8 (user, |3)
 * User base 0x20 therefore yields SYSRET CS=0x33 and SS=0x2b. */
#define STAR_KERNEL_CS 0x08
#define STAR_USER_BASE 0x20

/* Entry stack-switch scratch is per-CPU (percpu.kstack at gs:16). */
void syscall_set_kstack(uint64_t top) {
    percpu_self()->kstack = top;
}

extern void syscall_entry(void);

/* Syscall MSRs are per-CPU: every core needs them. */
void syscall_init_cpu(void) {
    wrmsr(IA32_EFER, rdmsr(IA32_EFER) | EFER_SCE);
    wrmsr(IA32_STAR, ((uint64_t)STAR_USER_BASE << 48) |
                         ((uint64_t)STAR_KERNEL_CS << 32));
    wrmsr(IA32_LSTAR, (uint64_t)syscall_entry);
    wrmsr(IA32_SFMASK, 0x40700); /* mask IF + TF + DF + AC during entry */
}

void syscall_init(void) {
    syscall_init_cpu();
}

#if defined(__x86_64__)
#define WINDOWS_FILE_HANDLE_BASE 0x100U
#define WINDOWS_PATH_MAX 512U

/* The initial Win32 VFS bridge deliberately accepts only bounded ASCII
 * absolute paths. This avoids silently misinterpreting UTF-16 or DOS drive
 * prefixes until the runtime has a real Windows namespace mapping. */
static int windows_copy_vfs_path(thread_t *t, uint64_t user_path,
                                 char path[WINDOWS_PATH_MAX]) {
    if (!t || !user_path || !path) return -1;
    size_t length = 0;
    int terminated = 0;
    for (size_t i = 0; i < WINDOWS_PATH_MAX; ++i) {
        uint16_t wc = 0;
        if (user_path > UINT64_MAX - (uint64_t)(i * 2U) ||
            copy_from_user(t, user_path + (uint64_t)(i * 2U), &wc,
                           sizeof(wc)) != 0)
            return -1;
        if (wc == 0) {
            terminated = 1;
            break;
        }
        if (wc < 0x20U || wc > 0x7fU || i + 1U >= WINDOWS_PATH_MAX)
            return -1;
        path[length++] = wc == '\\' ? '/' : (char)wc;
    }
    if (terminated && length == 7U && path[0] == '/' && path[1] == '/' &&
        path[2] == '.' && path[3] == '/' &&
        (path[4] == 'N' || path[4] == 'n') &&
        (path[5] == 'U' || path[5] == 'u') &&
        (path[6] == 'L' || path[6] == 'l')) {
        memcpy(path, "/dev/null", sizeof("/dev/null"));
        length = sizeof("/dev/null") - 1U;
    }
    if (!terminated || !length || path[0] != '/') return -1;
    path[length] = '\0';
    if (length > 1) {
        size_t component_start = 1;
        for (size_t i = 1; i <= length; ++i) {
            if (i != length && path[i] != '/') continue;
            size_t component_length = i - component_start;
            if (!component_length ||
                (component_length == 1 && path[component_start] == '.') ||
                (component_length == 2 && path[component_start] == '.' &&
                 path[component_start + 1] == '.')) return -1;
            component_start = i + 1;
        }
    }
    return 0;
}

static int windows_vfs_path_in_root(const char *path, const char *root) {
    if (!path || !root || !root[0]) return 0;
    if (os_system_path_reserved(path)) return 0;
    size_t length = strlen(root);
    if (strlen(path) < length) return 0;
    if (length == 1 && root[0] == '/') return path[0] == '/';
    return memcmp(path, root, length) == 0 &&
           (path[length] == '\0' || path[length] == '/');
}

static int windows_vfs_write_path_in_root(const char *path, const char *root) {
    return path && strcmp(path, "/data") != 0 &&
           windows_vfs_path_in_root(path, root);
}

static int windows_file_slot(thread_t *t, uint64_t handle) {
    if (!t || handle < WINDOWS_FILE_HANDLE_BASE ||
        handle >= WINDOWS_FILE_HANDLE_BASE + THREAD_WINDOWS_FILE_LIMIT)
        return -1;
    uint32_t slot = (uint32_t)(handle - WINDOWS_FILE_HANDLE_BASE);
    return t->windows_vfs_files[slot] ? (int)slot : -1;
}

static void windows_set_last_error(thread_t *t, uint32_t error) {
    if (!t) return;
    t->windows_last_error = error;
    if (t->gs_base && t->gs_base <= UINT64_MAX - 0x68U)
        (void)copy_to_user(t, t->gs_base + 0x68U, &error, sizeof(error));
}

static win32_file_time_t windows_filetime_from_unix_seconds(uint64_t seconds) {
    win32_file_time_t value = {0, 0};
    if (!seconds) return value;
    uint64_t ticks = (seconds + 11644473600ULL) * 10000000ULL;
    value.dwLowDateTime = (uint32_t)ticks;
    value.dwHighDateTime = (uint32_t)(ticks >> 32);
    return value;
}

static int windows_unix_seconds_from_filetime(const win32_file_time_t *value,
                                               uint64_t *seconds) {
    uint64_t ticks = ((uint64_t)value->dwHighDateTime << 32) |
                     value->dwLowDateTime;
    if (!ticks) {
        *seconds = 0;
        return 0;
    }
    if (ticks < 116444736000000000ULL) return -1;
    *seconds = (ticks - 116444736000000000ULL) / 10000000ULL;
    return 0;
}

static uint32_t windows_page_protect_from_os(unsigned int protection) {
    if (!(protection & 1U)) return WIN32_PAGE_NOACCESS;
    int writable = (protection & 2U) != 0;
    int executable = (protection & 4U) != 0;
    if (writable && executable) return WIN32_PAGE_EXECUTE_READWRITE;
    if (writable) return WIN32_PAGE_READWRITE;
    if (executable) return WIN32_PAGE_EXECUTE_READ;
    return WIN32_PAGE_READONLY;
}

/* PAGE_EXECUTE and the copy-on-write protections are intentionally rejected:
 * this subset cannot represent execute-only pages or enforce copy-on-write. */
static int windows_os_protect_from_page(uint32_t protect,
                                        int *writable, int *executable,
                                        int *accessible) {
    if (!writable || !executable || !accessible) return -1;
    *writable = 0;
    *executable = 0;
    *accessible = 0;
    switch (protect) {
    case WIN32_PAGE_NOACCESS:
        return 0;
    case WIN32_PAGE_READONLY:
        *accessible = 1;
        return 0;
    case WIN32_PAGE_READWRITE:
        *accessible = 1;
        *writable = 1;
        return 0;
    case WIN32_PAGE_EXECUTE_READ:
        *accessible = 1;
        *executable = 1;
        return 0;
    case WIN32_PAGE_EXECUTE_READWRITE:
        *accessible = 1;
        *writable = 1;
        *executable = 1;
        return 0;
    default:
        return -1;
    }
}

static int windows_virtual_query_region(thread_t *t, uint64_t address,
                                        win32_memory_basic_information_t *info) {
    if (!t || !info) return -1;
    uint64_t base = 0, size = 0;
    unsigned int os_protect = 0;
    int mapped = 0;
    if (vmm_query_user_region(t->pml4, address, &base, &size,
                              &os_protect, &mapped) != 0 || !size)
        return -1;
    memset(info, 0, sizeof(*info));
    info->base_address = (void *)(uintptr_t)base;
    info->allocation_base = mapped ? (void *)(uintptr_t)base : NULL;
    info->allocation_protect = mapped
        ? windows_page_protect_from_os(os_protect) : 0U;
    info->region_size = size;
    info->state = mapped ? WIN32_MEM_COMMIT : WIN32_MEM_FREE;
    info->protect = mapped
        ? windows_page_protect_from_os(os_protect) : WIN32_PAGE_NOACCESS;
    info->type = mapped ? WIN32_MEM_PRIVATE : 0U;
    return 0;
}

/* Windows VirtualAlloc returns 64 KiB-aligned addresses. Start the free-range
 * probe at 4 GiB and cap one allocation at the VMM's 32768-page owned mapping
 * limit (128 MiB). */
#define WINDOWS_VIRTUAL_GRANULARITY 0x00010000ULL
#define WINDOWS_VIRTUAL_SEARCH_BASE 0x0000000100000000ULL
#define WINDOWS_VIRTUAL_MAX_PAGES 32768ULL

static int windows_virtual_find_base(thread_t *t, uint64_t hint,
                                     uint64_t bytes, uint64_t *base_out) {
    if (!t || !base_out || !bytes) return -1;
    uint64_t limit = vmm_user_space_top();
    if (hint) {
        uint64_t candidate =
            hint & ~(WINDOWS_VIRTUAL_GRANULARITY - 1U);
        if (candidate < WINDOWS_VIRTUAL_GRANULARITY ||
            candidate >= limit) return -1;
        uint64_t region_base = 0, region_size = 0;
        unsigned int protection = 0;
        int mapped = 0;
        if (vmm_query_user_region(t->pml4, candidate, &region_base,
                                  &region_size, &protection, &mapped) != 0 ||
            mapped || candidate < region_base)
            return -1;
        uint64_t offset = candidate - region_base;
        if (offset > region_size || bytes > region_size - offset)
            return -1;
        *base_out = candidate;
        return 0;
    }
    uint64_t cursor = WINDOWS_VIRTUAL_SEARCH_BASE;
    while (cursor < limit) {
        uint64_t region_base = 0, region_size = 0;
        unsigned int protection = 0;
        int mapped = 0;
        if (vmm_query_user_region(t->pml4, cursor, &region_base,
                                  &region_size, &protection, &mapped) != 0)
            return -1;
        if (region_size > UINT64_MAX - region_base) return -1;
        uint64_t region_end = region_base + region_size;
        if (mapped) {
            if (region_end <= cursor) return -1;
        } else {
            if (region_end <= cursor) return -1;
            if (cursor <= UINT64_MAX - (WINDOWS_VIRTUAL_GRANULARITY - 1U)) {
                uint64_t aligned =
                    (cursor + WINDOWS_VIRTUAL_GRANULARITY - 1U) &
                    ~(WINDOWS_VIRTUAL_GRANULARITY - 1U);
                if (aligned >= cursor && aligned < region_end &&
                    region_end - aligned >= bytes) {
                    *base_out = aligned;
                    return 0;
                }
            }
        }
        if (region_end > UINT64_MAX - (WINDOWS_VIRTUAL_GRANULARITY - 1U))
            return -1;
        cursor = (region_end + WINDOWS_VIRTUAL_GRANULARITY - 1U) &
                 ~(WINDOWS_VIRTUAL_GRANULARITY - 1U);
    }
    return -1;
}
#endif

/* SYSRET faults at CPL0 when RCX is non-canonical. Validate the user return
 * context before the assembly entry executes SYSRET, and fail closed by
 * terminating the calling thread. The next RIP and saved user RSP are
 * controlled by userspace; a syscall may also have unmapped either mapping. */
void syscall_validate_user_return(uint64_t user_rip) {
    thread_t *t = sched_current();
    if (!t) kpanic("syscall return without current thread");
    uint64_t flags = sched_lock_irqsave();
    int valid = t->state != THREAD_DEAD && t->user_rip &&
                user_rip < 0x0000800000000000ULL &&
                vmm_user_exec_ok(t->pml4, user_rip) &&
                t->syscall_rsp != 0 &&
                vmm_user_range_ok(t->pml4, t->syscall_rsp - 1, 1, 1);
    sched_unlock_irqrestore(flags);
    if (!valid) thread_fault_exit();
}
#else
void syscall_init_cpu(void) {}
void syscall_init(void) {}
#endif

uint64_t syscall_dispatch(uint64_t num, uint64_t a1, uint64_t a2, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3;
    (void)a5;
    (void)a6;
    thread_t *t = sched_current();
#if defined(__x86_64__)
    if (t && t->syscall_personality == THREAD_SYSCALL_LINUX_X86_64) {
        uint64_t result = linux_x86_64_syscall_dispatch(
            t, num, a1, a2, a3, a4, a5, a6, 0);
        linux_retry_exec_reap(t);
        return result;
    }
#elif defined(__aarch64__)
    if (t && t->syscall_personality == THREAD_SYSCALL_LINUX_AARCH64) {
        uint64_t result = linux_aarch64_syscall_dispatch(
            t, num, a1, a2, a3, a4, a5, a6);
        linux_retry_exec_reap(t);
        return result;
    }
#endif
#if defined(__x86_64__)
    if (t && t->syscall_personality == THREAD_SYSCALL_WINDOWS_X64 &&
        num != SYS_WIN32_GET_STD_HANDLE && num != SYS_WIN32_WRITE_FILE &&
        num != SYS_WIN32_EXIT_PROCESS &&
        num != SYS_WIN32_GET_FILE_ATTRIBUTES_W &&
        num != SYS_WIN32_SET_FILE_ATTRIBUTES_W &&
        num != SYS_WIN32_SET_FILE_TIME &&
        num != SYS_WIN32_DELETE_FILE_W &&
        num != SYS_WIN32_MOVE_FILE_W &&
        num != SYS_WIN32_CREATE_DIRECTORY_W &&
        num != SYS_WIN32_REMOVE_DIRECTORY_W &&
        num != SYS_WIN32_CREATE_FILE_W && num != SYS_WIN32_READ_FILE &&
        num != SYS_WIN32_CLOSE_HANDLE &&
        num != SYS_WIN32_GET_FILE_SIZE_EX &&
        num != SYS_WIN32_SET_FILE_POINTER_EX &&
        num != SYS_WIN32_GET_FILE_TYPE &&
        num != SYS_WIN32_GET_LAST_ERROR &&
        num != SYS_WIN32_SET_LAST_ERROR &&
        num != SYS_WIN32_GET_CURRENT_THREAD_ID &&
        num != SYS_WIN32_GET_CURRENT_PROCESS_ID &&
        num != SYS_WIN32_SLEEP && num != SYS_WIN32_GET_TICK_COUNT64 &&
        num != SYS_WIN32_GET_SYSTEM_TIME_AS_FILETIME &&
        num != SYS_WIN32_VIRTUAL_QUERY &&
        num != SYS_WIN32_VIRTUAL_PROTECT &&
        num != SYS_WIN32_VIRTUAL_ALLOC &&
        num != SYS_WIN32_VIRTUAL_FREE &&
        num != SYS_WIN32_ENUM_DIRECTORY_W &&
        num != SYS_WIN32_GET_DISK_SPACE_W &&
        num != SYS_WIN32_GET_FILE_INFORMATION &&
        num != SYS_WIN32_FLUSH_FILE &&
        num != SYS_WIN32_SET_END_OF_FILE &&
        num != SYS_WIN32_GET_FILE_PATH &&
        num != SYS_CPU_INFO &&
        num != SYS_THREAD_EXIT_SELF && num != SYS_YIELD)
        return UINT64_MAX;
#endif
    switch (num) {
    case SYS_DISPLAY_INFO: {
        memobj_t *mo = cap_resolve_rights(t, (int)a1, OBJ_MEMOBJ,
                                          CAP_READ | CAP_WRITE);
        const framebuffer_surface_t *surface = framebuffer_get_surface();
        if (!mo || !mo->external_pages || !surface || !a2) return UINT64_MAX;
        kernel_display_info_t info = {
            .size = sizeof(info),
            .width = surface->width,
            .height = surface->height,
            .pitch_bytes = surface->pitch_pixels * sizeof(uint32_t),
            .mapping_pages = mo->pages,
            .mapping_offset = surface->mapping_offset,
            .red_mask = surface->red_mask,
            .green_mask = surface->green_mask,
            .blue_mask = surface->blue_mask,
        };
        return copy_to_user(t, a2, &info, sizeof(info)) == 0 ? 0 : UINT64_MAX;
    }
    case SYS_DEBUG_LOG:
        {
        char message[80];
        if (copy_user_string(t, a1, message, sizeof(message)) != 0) {
            return (uint64_t)-1;
        }
        {
            uint64_t flags = spin_lock_irqsave(&user_log_lock);
            if (!user_log_admit_locked(t, apic_ticks())) {
                spin_unlock_irqrestore(&user_log_lock, flags);
                return (uint64_t)-1;
            }
            kprintf("[user:%s] %s\n", t->name, message);
            spin_unlock_irqrestore(&user_log_lock, flags);
        }
        return 0;
        }
    case SYS_WIN32_GET_STD_HANDLE:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64)
            return UINT64_MAX;
        if ((int32_t)a1 == -11 || (int32_t)a1 == -12)
            return (uint64_t)(int64_t)(int32_t)a1;
#endif
        return UINT64_MAX;
    case SYS_WIN32_GET_FILE_ATTRIBUTES_W:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64 ||
            !(t->windows_vfs_rights & THREAD_WINDOWS_VFS_READ) || !a1)
            return UINT32_MAX;
        {
            char path[WINDOWS_PATH_MAX];
            if (windows_copy_vfs_path(t, a1, path) != 0)
                return UINT32_MAX;
            if (!windows_vfs_path_in_root(path, t->windows_vfs_read_root)) {
                windows_set_last_error(t, 5U);
                return UINT32_MAX;
            }
            vfs_node_info_t info;
            uint64_t flags = linux_vfs_lock_acquire();
            int stat_result = vfs_stat(path, &info);
            linux_vfs_lock_release(flags);
            if (stat_result != 0) return UINT32_MAX;
            if (info.flags & VFS_NODE_DIRECTORY) return 0x10U;
            return (info.mode & 0222U) ? 0x20U : 0x1U;
        }
#else
        return UINT32_MAX;
#endif
    case SYS_WIN32_SET_FILE_ATTRIBUTES_W:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64 ||
            !(t->windows_vfs_rights & THREAD_WINDOWS_VFS_WRITE) || !a1) {
            if (t) windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
            return 0;
        }
        {
            char path[WINDOWS_PATH_MAX];
            if (windows_copy_vfs_path(t, a1, path) != 0) {
                windows_set_last_error(t, 87U); /* ERROR_INVALID_PARAMETER */
                return 0;
            }
            if (!windows_vfs_write_path_in_root(path, t->windows_vfs_write_root)) {
                windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
                return 0;
            }
            uint32_t attributes = (uint32_t)a2;
            uint64_t flags = linux_vfs_lock_acquire();
            vfs_node_info_t info;
            int stat_result = vfs_stat(path, &info);
            int chmod_result = -1;
            if (stat_result == 0) {
                uint32_t mode = info.mode;
                if (attributes & 1U) mode &= ~0222U;
                else mode |= 0200U;
                chmod_result = vfs_chmod(path, mode);
            }
            linux_vfs_lock_release(flags);
            if (stat_result != 0) {
                windows_set_last_error(t, 2U); /* ERROR_FILE_NOT_FOUND */
                return 0;
            }
            if (chmod_result != 0) {
                windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
                return 0;
            }
            windows_set_last_error(t, 0);
            return 1;
        }
#else
        return 0;
#endif
    case SYS_WIN32_SET_FILE_TIME:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64 ||
            !(t->windows_vfs_rights & THREAD_WINDOWS_VFS_WRITE) || !a1) {
            if (t) windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
            return 0;
        }
        {
            win32_file_time_t creation_time = {0, 0};
            win32_file_time_t access_time = {0, 0};
            win32_file_time_t write_time = {0, 0};
            int set_creation = a2 != 0U;
            int set_access = a3 != 0U;
            int set_write = a4 != 0U;
            if ((set_creation &&
                 copy_from_user(t, a2, &creation_time, sizeof(creation_time)) != 0) ||
                (set_access &&
                 copy_from_user(t, a3, &access_time, sizeof(access_time)) != 0) ||
                (set_write &&
                 copy_from_user(t, a4, &write_time, sizeof(write_time)) != 0)) {
                windows_set_last_error(t, 87U); /* ERROR_INVALID_PARAMETER */
                return 0;
            }
            uint64_t creation_seconds = 0;
            uint64_t access_seconds = 0;
            uint64_t write_seconds = 0;
            if ((set_creation &&
                 windows_unix_seconds_from_filetime(&creation_time,
                                                    &creation_seconds) != 0) ||
                (set_access &&
                 windows_unix_seconds_from_filetime(&access_time,
                                                    &access_seconds) != 0) ||
                (set_write &&
                 windows_unix_seconds_from_filetime(&write_time,
                                                   &write_seconds) != 0)) {
                windows_set_last_error(t, 87U); /* ERROR_INVALID_PARAMETER */
                return 0;
            }
            uint64_t flags = linux_vfs_lock_acquire();
            int slot = windows_file_slot(t, a1);
            int stat_result = -1;
            int set_result = -1;
            int denied = 0;
            if (slot >= 0 && t->windows_vfs_file_paths[slot]) {
                const char *path = t->windows_vfs_file_paths[slot]->path;
                if (!windows_vfs_write_path_in_root(path,
                                                    t->windows_vfs_write_root)) {
                    denied = 1;
                } else {
                    vfs_node_info_t times;
                    stat_result = vfs_stat(path, &times);
                    if (stat_result == 0) {
                        if (set_creation || set_access || set_write) {
                            if (set_creation) {
                                times.birthtime = creation_seconds;
                                /* Filesystems without crtime read creation from ctime. */
                                times.ctime = creation_seconds;
                            }
                            if (set_access) times.atime = access_seconds;
                            if (set_write) times.mtime = write_seconds;
                            set_result = vfs_set_times(path, &times);
                        } else {
                            set_result = 0;
                        }
                    }
                }
            }
            linux_vfs_lock_release(flags);
            if (slot < 0) {
                windows_set_last_error(t, 6U); /* ERROR_INVALID_HANDLE */
                return 0;
            }
            if (denied) {
                windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
                return 0;
            }
            if (stat_result != 0) {
                windows_set_last_error(t, 2U); /* ERROR_FILE_NOT_FOUND */
                return 0;
            }
            if (set_result != 0) {
                windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
                return 0;
            }
            windows_set_last_error(t, 0);
            return 1;
        }
#else
        return 0;
#endif
    case SYS_WIN32_DELETE_FILE_W:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64 ||
            !(t->windows_vfs_rights & THREAD_WINDOWS_VFS_WRITE) || !a1) {
            if (t) windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
            return 0;
        }
        {
            char path[WINDOWS_PATH_MAX];
            if (windows_copy_vfs_path(t, a1, path) != 0) {
                windows_set_last_error(t, 87U); /* ERROR_INVALID_PARAMETER */
                return 0;
            }
            if (!windows_vfs_write_path_in_root(path, t->windows_vfs_write_root)) {
                windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
                return 0;
            }
            uint64_t flags = linux_vfs_lock_acquire();
            if (windows_vfs_path_open_locked(path)) {
                linux_vfs_lock_release(flags);
                windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
                return 0;
            }
            vfs_node_info_t info;
            int stat_result = vfs_stat(path, &info);
            int unlink_result = stat_result == 0 &&
                                !(info.flags & VFS_NODE_DIRECTORY)
                ? vfs_unlink(path) : -1;
            linux_vfs_lock_release(flags);
            if (stat_result != 0) {
                windows_set_last_error(t, 2U); /* ERROR_FILE_NOT_FOUND */
                return 0;
            }
            if (info.flags & VFS_NODE_DIRECTORY) {
                windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
                return 0;
            }
            if (unlink_result != 0) {
                windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
                return 0;
            }
            windows_set_last_error(t, 0);
            return 1;
        }
#else
        return 0;
#endif
    case SYS_WIN32_MOVE_FILE_W:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64 ||
            !(t->windows_vfs_rights & THREAD_WINDOWS_VFS_WRITE) ||
            !a1 || !a2) {
            if (t) windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
            return 0;
        }
        {
            char old_path[WINDOWS_PATH_MAX];
            char new_path[WINDOWS_PATH_MAX];
            if (windows_copy_vfs_path(t, a1, old_path) != 0 ||
                windows_copy_vfs_path(t, a2, new_path) != 0) {
                windows_set_last_error(t, 87U); /* ERROR_INVALID_PARAMETER */
                return 0;
            }
            if (!windows_vfs_write_path_in_root(old_path,
                                          t->windows_vfs_write_root) ||
                !windows_vfs_write_path_in_root(new_path,
                                          t->windows_vfs_write_root)) {
                windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
                return 0;
            }
            uint64_t flags = linux_vfs_lock_acquire();
            if (windows_vfs_path_open_locked(old_path) ||
                windows_vfs_path_open_locked(new_path)) {
                linux_vfs_lock_release(flags);
                windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
                return 0;
            }
            vfs_node_info_t info;
            int source_result = vfs_stat(old_path, &info);
            int destination_result = vfs_stat(new_path, &info);
            int rename_result = -1;
            if (source_result == 0 && destination_result != 0)
                rename_result = vfs_rename(old_path, new_path);
            linux_vfs_lock_release(flags);

            if (source_result != 0) {
                windows_set_last_error(t, 2U); /* ERROR_FILE_NOT_FOUND */
                return 0;
            }
            if (destination_result == 0) {
                windows_set_last_error(t, 183U); /* ERROR_ALREADY_EXISTS */
                return 0;
            }
            if (rename_result == -2) {
                windows_set_last_error(t, 17U); /* ERROR_NOT_SAME_DEVICE */
                return 0;
            }
            if (rename_result != 0) {
                windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
                return 0;
            }
            windows_set_last_error(t, 0);
            return 1;
        }
#else
        return 0;
#endif
    case SYS_WIN32_CREATE_DIRECTORY_W:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64 ||
            !(t->windows_vfs_rights & THREAD_WINDOWS_VFS_WRITE) || !a1) {
            if (t) windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
            return 0;
        }
        {
            char path[WINDOWS_PATH_MAX];
            if (windows_copy_vfs_path(t, a1, path) != 0) {
                windows_set_last_error(t, 87U); /* ERROR_INVALID_PARAMETER */
                return 0;
            }
            if (!windows_vfs_write_path_in_root(path, t->windows_vfs_write_root)) {
                windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
                return 0;
            }
            uint64_t flags = linux_vfs_lock_acquire();
            vfs_node_info_t existing;
            int exists = vfs_stat(path, &existing) == 0;
            int mkdir_result = exists ? -1 : vfs_mkdir(path);
            linux_vfs_lock_release(flags);
            if (exists) {
                windows_set_last_error(t, 183U); /* ERROR_ALREADY_EXISTS */
                return 0;
            }
            if (mkdir_result != 0) {
                windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
                return 0;
            }
            windows_set_last_error(t, 0);
            return 1;
        }
#else
        return 0;
#endif
    case SYS_WIN32_REMOVE_DIRECTORY_W:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64 ||
            !(t->windows_vfs_rights & THREAD_WINDOWS_VFS_WRITE) || !a1) {
            if (t) windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
            return 0;
        }
        {
            char path[WINDOWS_PATH_MAX];
            if (windows_copy_vfs_path(t, a1, path) != 0) {
                windows_set_last_error(t, 87U); /* ERROR_INVALID_PARAMETER */
                return 0;
            }
            if (!windows_vfs_write_path_in_root(path, t->windows_vfs_write_root)) {
                windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
                return 0;
            }
            uint64_t flags = linux_vfs_lock_acquire();
            if (windows_vfs_path_open_locked(path)) {
                linux_vfs_lock_release(flags);
                windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
                return 0;
            }
            vfs_node_info_t info;
            int stat_result = vfs_stat(path, &info);
            int is_directory = stat_result == 0 &&
                               (info.flags & VFS_NODE_DIRECTORY) != 0;
            int unlink_result = is_directory ? vfs_unlink(path) : -1;
            linux_vfs_lock_release(flags);
            if (stat_result != 0) {
                windows_set_last_error(t, 2U); /* ERROR_FILE_NOT_FOUND */
                return 0;
            }
            if (!is_directory) {
                windows_set_last_error(t, 267U); /* ERROR_DIRECTORY */
                return 0;
            }
            if (unlink_result != 0) {
                windows_set_last_error(t, 145U); /* ERROR_DIR_NOT_EMPTY */
                return 0;
            }
            windows_set_last_error(t, 0);
            return 1;
        }
#else
        return 0;
#endif
    case SYS_WIN32_ENUM_DIRECTORY_W:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64)
            return UINT64_MAX;
        if (!(t->windows_vfs_rights & THREAD_WINDOWS_VFS_READ)) {
            windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
            return UINT64_MAX;
        }
        if (a4 < sizeof(win32_find_entry_t)) {
            windows_set_last_error(t, 122U); /* ERROR_INSUFFICIENT_BUFFER */
            return UINT64_MAX;
        }
        {
            char path[WINDOWS_PATH_MAX];
            if (windows_copy_vfs_path(t, a1, path) != 0) {
                windows_set_last_error(t, 87U); /* ERROR_INVALID_PARAMETER */
                return UINT64_MAX;
            }
            if (!windows_vfs_path_in_root(path, t->windows_vfs_read_root)) {
                windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
                return UINT64_MAX;
            }
            win32_find_entry_t record;
            int found = 0;
            int failed = 0;
            uint64_t vfs_flags = linux_vfs_lock_acquire();
            vfs_node_info_t directory_info;
            if (vfs_stat(path, &directory_info) != 0) {
                failed = -1;
            } else if (!(directory_info.flags & VFS_NODE_DIRECTORY)) {
                failed = -2;
            } else {
                vfs_dir_t *directory = 0;
                if (vfs_opendir(path, &directory) != 0) {
                    failed = -1;
                } else {
                    uint64_t remaining = a2;
                    for (;;) {
                        vfs_dirent_t entry;
                        int read_result = vfs_readdir(directory, &entry);
                        if (read_result < 0) {
                            failed = -1;
                            break;
                        }
                        if (read_result == 0) break;
                        if (strcmp(entry.name, ".") == 0 ||
                            strcmp(entry.name, "..") == 0)
                            continue;
                        if (remaining) {
                            --remaining;
                            continue;
                        }
                        size_t name_length = strlen(entry.name);
                        if (name_length >= sizeof(record.name))
                            name_length = sizeof(record.name) - 1U;
                        memset(&record, 0, sizeof(record));
                        record.name_length = (uint32_t)name_length;
                        memcpy(record.name, entry.name, name_length);
                        record.name[name_length] = '\0';
                        int is_directory =
                            (entry.node.flags & VFS_NODE_DIRECTORY) != 0;
                        record.size = is_directory ? 0 : entry.node.size;
                        char child[WINDOWS_PATH_MAX];
                        vfs_node_info_t child_info;
                        int have_child_info = 0;
                        size_t directory_length = strlen(path);
                        size_t needed = directory_length +
                                        (directory_length == 1U ? 0U : 1U) +
                                        name_length + 1U;
                        if (needed <= sizeof(child)) {
                            size_t offset = directory_length;
                            memcpy(child, path, directory_length);
                            if (directory_length != 1U) child[offset++] = '/';
                            memcpy(child + offset, entry.name,
                                   name_length + 1U);
                            if (vfs_stat(child, &child_info) == 0) {
                                have_child_info = 1;
                                is_directory =
                                    (child_info.flags & VFS_NODE_DIRECTORY) != 0;
                                record.size = is_directory
                                                  ? 0
                                                  : child_info.size;
                                record.ftCreationTime =
                                    windows_filetime_from_unix_seconds(
                                        child_info.birthtime
                                            ? child_info.birthtime
                                            : child_info.ctime);
                                record.ftLastAccessTime =
                                    windows_filetime_from_unix_seconds(
                                        child_info.atime);
                                record.ftLastWriteTime =
                                    windows_filetime_from_unix_seconds(
                                        child_info.mtime);
                            }
                        }
                        record.attributes = is_directory
                                                ? WIN32_FILE_ATTRIBUTE_DIRECTORY
                                                : WIN32_FILE_ATTRIBUTE_NORMAL;
                        if (have_child_info &&
                            (child_info.mode & 0222U) == 0)
                            record.attributes |= WIN32_FILE_ATTRIBUTE_READONLY;
                        found = 1;
                        break;
                    }
                    if (vfs_closedir(directory) != 0) failed = -1;
                }
            }
            linux_vfs_lock_release(vfs_flags);
            if (failed) {
                windows_set_last_error(t, failed == -2 ? 267U : 2U);
                return UINT64_MAX;
            }
            if (!found) {
                windows_set_last_error(t, 259U); /* ERROR_NO_MORE_FILES */
                return 0;
            }
            if (copy_to_user(t, a3, &record, sizeof(record)) != 0) {
                windows_set_last_error(t, 487U); /* ERROR_INVALID_ADDRESS */
                return UINT64_MAX;
            }
            return 1;
        }
#else
        return UINT64_MAX;
#endif
    case SYS_WIN32_GET_DISK_SPACE_W:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64)
            return UINT64_MAX;
        if (!(t->windows_vfs_rights & THREAD_WINDOWS_VFS_READ)) {
            windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
            return UINT64_MAX;
        }
        {
            char path[WINDOWS_PATH_MAX];
            if (windows_copy_vfs_path(t, a1, path) != 0) {
                windows_set_last_error(t, 87U); /* ERROR_INVALID_PARAMETER */
                return UINT64_MAX;
            }
            if (!windows_vfs_path_in_root(path, t->windows_vfs_read_root)) {
                windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
                return UINT64_MAX;
            }
            vfs_node_info_t node;
            vfs_fs_info_t info;
            uint64_t vfs_flags = linux_vfs_lock_acquire();
            int stat_result = vfs_stat(path, &node);
            int statfs_result = stat_result == 0 ? vfs_statfs(path, &info) : -1;
            linux_vfs_lock_release(vfs_flags);
            if (stat_result != 0 || statfs_result != 0 || info.block_size == 0) {
                windows_set_last_error(t, 2U); /* ERROR_FILE_NOT_FOUND */
                return UINT64_MAX;
            }
            uint64_t unit = info.block_size;
            uint64_t total = info.blocks > UINT64_MAX / unit
                                 ? UINT64_MAX
                                 : info.blocks * unit;
            uint64_t total_free = info.free_blocks > UINT64_MAX / unit
                                      ? UINT64_MAX
                                      : info.free_blocks * unit;
            uint64_t available = info.available_blocks > UINT64_MAX / unit
                                     ? UINT64_MAX
                                     : info.available_blocks * unit;
            if (total_free > total) total_free = total;
            if (available > total) available = total;
            win32_disk_space_info_t result = {
                .available_bytes = available,
                .total_bytes = total,
                .total_free_bytes = total_free,
            };
            if (copy_to_user(t, a2, &result, sizeof(result)) != 0) {
                windows_set_last_error(t, 487U); /* ERROR_INVALID_ADDRESS */
                return UINT64_MAX;
            }
            return 0;
        }
#else
        return UINT64_MAX;
#endif
    case SYS_WIN32_CREATE_FILE_W:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64 ||
            !(t->windows_vfs_rights & (THREAD_WINDOWS_VFS_READ |
                                       THREAD_WINDOWS_VFS_WRITE)))
            return UINT64_MAX;
        uint32_t desired_access = (uint32_t)a2;
        uint32_t disposition = (uint32_t)a5;
        if (!desired_access || (desired_access & ~0xC0000000U) ||
            a3 != 0 || a4 != 0 || disposition < 1U || disposition > 5U ||
            (a6 != 0 && a6 != 0x80U) ||
            ((desired_access & 0x80000000U) &&
             !(t->windows_vfs_rights & THREAD_WINDOWS_VFS_READ)) ||
            ((desired_access & 0x40000000U) &&
             !(t->windows_vfs_rights & THREAD_WINDOWS_VFS_WRITE)) ||
            ((disposition == 1U || disposition == 2U || disposition == 5U) &&
             !(desired_access & 0x40000000U))) {
            windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
            return UINT64_MAX;
        }
        {
            char path[WINDOWS_PATH_MAX];
            if (windows_copy_vfs_path(t, a1, path) != 0) {
                windows_set_last_error(t, 87U); /* ERROR_INVALID_PARAMETER */
                return UINT64_MAX;
            }
            int null_device = strcmp(path, "/dev/null") == 0;
            if (null_device &&
                (!(t->windows_device_rights & THREAD_WINDOWS_DEVICE_NULL) ||
                 disposition != 3U)) {
                windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
                return UINT64_MAX;
            }
            if (!null_device &&
                (((desired_access & 0x80000000U) &&
                 !windows_vfs_path_in_root(path, t->windows_vfs_read_root)) ||
                ((desired_access & 0x40000000U) &&
                 !windows_vfs_write_path_in_root(path, t->windows_vfs_write_root)))) {
                windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
                return UINT64_MAX;
            }
            uint32_t slot;
            for (slot = 0; slot < THREAD_WINDOWS_FILE_LIMIT; ++slot)
                if (!t->windows_vfs_files[slot]) break;
            if (slot == THREAD_WINDOWS_FILE_LIMIT) {
                windows_set_last_error(t, 4U); /* ERROR_TOO_MANY_OPEN_FILES */
                return UINT64_MAX;
            }
            size_t path_length = strlen(path);
            windows_vfs_open_path_t *open_path =
                kmalloc(sizeof(*open_path) + path_length + 1U);
            if (!open_path) {
                windows_set_last_error(t, 8U); /* ERROR_NOT_ENOUGH_MEMORY */
                return UINT64_MAX;
            }
            memcpy(open_path->path, path, path_length + 1U);
            uint32_t open_flags = 0;
            if (desired_access & 0x80000000U) open_flags |= VFS_OPEN_READ;
            if (desired_access & 0x40000000U) open_flags |= VFS_OPEN_WRITE;
            vfs_node_info_t existing;
            vfs_file_t *file = 0;
            uint64_t flags = linux_vfs_lock_acquire();
            int exists = vfs_stat(path, &existing) == 0;
            int open_result = -1;
            if ((disposition == 1U && exists) ||
                (exists && (existing.flags & VFS_NODE_DIRECTORY)) ||
                (disposition == 3U && !exists) ||
                (disposition == 5U && !exists) ||
                windows_vfs_path_open_locked(path)) {
                open_result = -1;
            } else {
                if (disposition == 1U || disposition == 2U ||
                    disposition == 4U) open_flags |= VFS_OPEN_CREATE;
                if (disposition == 2U || disposition == 5U)
                    open_flags |= VFS_OPEN_TRUNCATE;
                open_result = vfs_open(path, open_flags, &file);
            }
            if (open_result == 0 && file) {
                t->windows_vfs_files[slot] = file;
                windows_vfs_path_register_locked(t, slot, open_path);
                open_path = 0;
                t->windows_vfs_file_access[slot] =
                    (uint8_t)(((desired_access & 0x80000000U) ? 1U : 0U) |
                              ((desired_access & 0x40000000U) ? 2U : 0U));
            } else if (file) {
                (void)vfs_close(file);
            }
            linux_vfs_lock_release(flags);
            kfree(open_path);
            if (open_result != 0 || !file) {
                windows_set_last_error(t,
                    (disposition == 1U && exists) ? 80U :
                    (exists ? 5U : 2U));
                return UINT64_MAX;
            }
            windows_set_last_error(t,
                ((disposition == 2U || disposition == 4U) && exists)
                    ? 183U : 0U);
            return WINDOWS_FILE_HANDLE_BASE + slot;
        }
#else
        return UINT64_MAX;
#endif
    case SYS_WIN32_READ_FILE:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64 ||
            !(t->windows_vfs_rights & THREAD_WINDOWS_VFS_READ))
            return 0;
        if (a3 > 65536U || a5 != 0 || !a4 ||
            (a3 && (!a2 || !user_range(t, a2, a3, 1))) ||
            !user_range(t, a4, sizeof(uint32_t), 1)) {
            windows_set_last_error(t, 87U); /* ERROR_INVALID_PARAMETER */
            return 0;
        }
        {
            uint32_t bytes_read = 0;
            if (copy_to_user(t, a4, &bytes_read, sizeof(bytes_read)) != 0)
                return 0;
            if (a3 == 0) {
                uint64_t flags = linux_vfs_lock_acquire();
                int slot = windows_file_slot(t, a1);
                int can_read = slot >= 0 &&
                    (t->windows_vfs_file_access[slot] & 1U);
                linux_vfs_lock_release(flags);
                windows_set_last_error(t, can_read ? 0U : 6U);
                return can_read;
            }
            uint8_t *buffer = a3 ? kmalloc((size_t)a3) : 0;
            if (a3 && !buffer) {
                windows_set_last_error(t, 8U); /* ERROR_NOT_ENOUGH_MEMORY */
                return 0;
            }
            uint64_t flags = linux_vfs_lock_acquire();
            int slot = windows_file_slot(t, a1);
            if (slot >= 0 && !(t->windows_vfs_file_access[slot] & 1U))
                slot = -1;
            int null_device = slot >= 0 &&
                t->windows_vfs_file_paths[slot] &&
                strcmp(t->windows_vfs_file_paths[slot]->path,
                       "/dev/null") == 0;
            size_t done = 0;
            int read_result = slot >= 0
                ? vfs_read(t->windows_vfs_files[slot], buffer,
                           (size_t)a3, &done)
                : -1;
            linux_vfs_lock_release(flags);
            if (slot < 0 || read_result != 0 || done > a3 ||
                (done && copy_to_user(t, a2, buffer, done) != 0) ||
                copy_to_user(t, a4, &(uint32_t){(uint32_t)done},
                             sizeof(uint32_t)) != 0) {
                if (buffer) kfree(buffer);
                windows_set_last_error(t, slot < 0 ? 6U : 30U);
                return 0;
            }
            if (buffer) kfree(buffer);
            if (null_device && done == 0) {
                windows_set_last_error(t, 38U); /* ERROR_HANDLE_EOF */
                return 0;
            }
            windows_set_last_error(t, 0);
            return 1;
        }
#else
        return 0;
#endif
    case SYS_WIN32_CLOSE_HANDLE:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64)
            return 0;
        {
            uint64_t flags = linux_vfs_lock_acquire();
            int slot = windows_file_slot(t, a1);
            int close_result = slot >= 0
                ? vfs_close(t->windows_vfs_files[slot]) : -1;
            if (slot >= 0 && close_result == 0) {
                t->windows_vfs_files[slot] = 0;
                windows_vfs_path_release_locked(t, (uint32_t)slot);
                t->windows_vfs_file_access[slot] = 0;
            }
            linux_vfs_lock_release(flags);
            windows_set_last_error(t, close_result == 0 ? 0U : 6U);
            return close_result == 0;
        }
#else
        return 0;
#endif
    case SYS_WIN32_GET_FILE_TYPE:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64)
            return 0;
        if ((int32_t)a1 == -10 || (int32_t)a1 == -11 ||
            (int32_t)a1 == -12) return 2U; /* FILE_TYPE_CHAR */
        {
            uint64_t flags = linux_vfs_lock_acquire();
            int slot = windows_file_slot(t, a1);
            int null_device = slot >= 0 &&
                t->windows_vfs_file_paths[slot] &&
                strcmp(t->windows_vfs_file_paths[slot]->path,
                       "/dev/null") == 0;
            linux_vfs_lock_release(flags);
            if (slot >= 0) return null_device ? 2U : 1U;
            /* FILE_TYPE_CHAR / FILE_TYPE_DISK */
            windows_set_last_error(t, 6U); /* ERROR_INVALID_HANDLE */
            return 0;
        }
#else
        return 0;
#endif
    case SYS_WIN32_GET_FILE_SIZE_EX:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64 ||
            !(t->windows_vfs_rights & THREAD_WINDOWS_VFS_READ) || !a2 ||
            !user_range(t, a2, sizeof(uint64_t), 1)) {
            if (t) windows_set_last_error(t, 87U);
            return 0;
        }
        {
            vfs_node_info_t info;
            uint64_t flags = linux_vfs_lock_acquire();
            int slot = windows_file_slot(t, a1);
            int stat_result = slot >= 0
                ? vfs_fstat(t->windows_vfs_files[slot], &info) : -1;
            linux_vfs_lock_release(flags);
            if (slot < 0 || stat_result != 0 ||
                copy_to_user(t, a2, &info.size, sizeof(info.size)) != 0) {
                windows_set_last_error(t, slot < 0 ? 6U : 30U);
                return 0;
            }
            windows_set_last_error(t, 0);
            return 1;
        }
#else
        return 0;
#endif
    case SYS_WIN32_GET_FILE_INFORMATION:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64 ||
            !(t->windows_vfs_rights & THREAD_WINDOWS_VFS_READ) ||
            !a2 || !user_range(t, a2, sizeof(win32_file_information_t), 1)) {
            if (t) windows_set_last_error(t, 87U);
            return 0;
        }
        {
            vfs_node_info_t info;
            vfs_node_info_t times = {0};
            uint64_t flags = linux_vfs_lock_acquire();
            int slot = windows_file_slot(t, a1);
            int stat_result = slot >= 0
                ? vfs_fstat(t->windows_vfs_files[slot], &info) : -1;
            if (slot >= 0 && t->windows_vfs_file_paths[slot])
                (void)vfs_stat(t->windows_vfs_file_paths[slot]->path, &times);
            linux_vfs_lock_release(flags);
            if (slot < 0 || stat_result != 0) {
                windows_set_last_error(t, slot < 0 ? 6U : 30U);
                return 0;
            }
            win32_file_information_t result = {0};
            result.dwFileAttributes = (info.flags & VFS_NODE_DIRECTORY) ? 0x10U
                : (info.mode & 0222U) ? 0x20U : 0x1U;
            result.ftCreationTime = windows_filetime_from_unix_seconds(
                times.birthtime ? times.birthtime : times.ctime);
            result.ftLastAccessTime =
                windows_filetime_from_unix_seconds(times.atime);
            result.ftLastWriteTime =
                windows_filetime_from_unix_seconds(times.mtime);
            result.nFileSizeHigh = (uint32_t)(info.size >> 32);
            result.nFileSizeLow = (uint32_t)info.size;
            result.nNumberOfLinks = 1U;
            result.nFileIndexHigh = (uint32_t)(info.inode >> 32);
            result.nFileIndexLow = (uint32_t)info.inode;
            if (copy_to_user(t, a2, &result, sizeof(result)) != 0) {
                windows_set_last_error(t, 87U);
                return 0;
            }
            windows_set_last_error(t, 0);
            return 1;
        }
#else
        return 0;
#endif
    case SYS_WIN32_GET_FILE_PATH:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64)
            return UINT64_MAX;
        {
            char path[WINDOWS_PATH_MAX];
            size_t length = 0;
            int valid = 0;
            uint64_t flags = linux_vfs_lock_acquire();
            int slot = windows_file_slot(t, a1);
            if (slot >= 0 && t->windows_vfs_file_paths[slot]) {
                const char *source = t->windows_vfs_file_paths[slot]->path;
                while (length + 1U < sizeof(path) && source[length]) {
                    path[length] = source[length];
                    ++length;
                }
                if (source[length] == '\0') {
                    path[length] = '\0';
                    valid = 1;
                }
            }
            linux_vfs_lock_release(flags);
            if (slot < 0) {
                windows_set_last_error(t, 6U);
                return UINT64_MAX;
            }
            if (!valid) {
                windows_set_last_error(t, 206U);
                return UINT64_MAX;
            }
            if (a2 && a3 > length) {
                if (!user_range(t, a2, length + 1U, 1) ||
                    copy_to_user(t, a2, path, length + 1U) != 0) {
                    windows_set_last_error(t, 87U);
                    return UINT64_MAX;
                }
            }
            windows_set_last_error(t, 0);
            return length;
        }
#else
        return UINT64_MAX;
#endif
    case SYS_WIN32_FLUSH_FILE:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64)
            return 0;
        if (!(t->windows_vfs_rights & THREAD_WINDOWS_VFS_WRITE)) {
            windows_set_last_error(t, 5U);
            return 0;
        }
        {
            uint64_t flags = linux_vfs_lock_acquire();
            int slot = windows_file_slot(t, a1);
            int allowed = slot >= 0 &&
                (t->windows_vfs_file_access[slot] & 2U);
            int sync_result = allowed
                ? vfs_sync(t->windows_vfs_files[slot], 0) : -1;
            linux_vfs_lock_release(flags);
            if (slot < 0) windows_set_last_error(t, 6U);
            else if (!allowed) windows_set_last_error(t, 5U);
            else if (sync_result != 0) windows_set_last_error(t, 30U);
            else windows_set_last_error(t, 0);
            return slot >= 0 && allowed && sync_result == 0;
        }
#else
        return 0;
#endif
    case SYS_WIN32_SET_END_OF_FILE:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64)
            return 0;
        if (!(t->windows_vfs_rights & THREAD_WINDOWS_VFS_WRITE)) {
            windows_set_last_error(t, 5U);
            return 0;
        }
        {
            uint64_t flags = linux_vfs_lock_acquire();
            int slot = windows_file_slot(t, a1);
            int allowed = slot >= 0 &&
                (t->windows_vfs_file_access[slot] & 2U);
            uint64_t position = UINT64_MAX;
            int truncate_result = -1;
            if (allowed) {
                position = vfs_tell(t->windows_vfs_files[slot]);
                if (position != UINT64_MAX)
                    truncate_result = vfs_truncate(
                        t->windows_vfs_files[slot], position);
            }
            linux_vfs_lock_release(flags);
            if (slot < 0) windows_set_last_error(t, 6U);
            else if (!allowed) windows_set_last_error(t, 5U);
            else if (truncate_result != 0) windows_set_last_error(t, 30U);
            else windows_set_last_error(t, 0);
            return slot >= 0 && allowed && truncate_result == 0;
        }
#else
        return 0;
#endif
    case SYS_WIN32_SET_FILE_POINTER_EX:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64 ||
            a4 > 2 ||
            (a3 && !user_range(t, a3, sizeof(uint64_t), 1))) {
            if (t) windows_set_last_error(t, 87U);
            return 0;
        }
        {
            uint64_t flags = linux_vfs_lock_acquire();
            int slot = windows_file_slot(t, a1);
            if (slot < 0) {
                linux_vfs_lock_release(flags);
                windows_set_last_error(t, 6U); /* ERROR_INVALID_HANDLE */
                return 0;
            }
            if (!t->windows_vfs_file_access[slot]) {
                linux_vfs_lock_release(flags);
                windows_set_last_error(t, 5U); /* ERROR_ACCESS_DENIED */
                return 0;
            }
            vfs_node_info_t info;
            int stat_result = vfs_fstat(t->windows_vfs_files[slot], &info);
            uint64_t base = 0;
            int valid = stat_result == 0;
            if (valid) {
                if (a4 == 1) {
                    base = vfs_tell(t->windows_vfs_files[slot]);
                    if (base == UINT64_MAX) valid = 0;
                } else if (a4 == 2) {
                    base = info.size;
                }
            }

            int64_t distance = (int64_t)a2;
            uint64_t target = base;
            if (valid && distance >= 0) {
                uint64_t delta = (uint64_t)distance;
                if (delta > UINT64_MAX - base) valid = 0;
                else target = base + delta;
            } else if (valid) {
                /* Avoid negating INT64_MIN directly. */
                uint64_t delta = (uint64_t)(-(distance + 1)) + 1U;
                if (delta > base) valid = 0;
                else target = base - delta;
            }

            int seek_result = valid
                ? vfs_seek(t->windows_vfs_files[slot], target) : -1;
            linux_vfs_lock_release(flags);
            if (seek_result != 0 ||
                (a3 && copy_to_user(t, a3, &target, sizeof(target)) != 0)) {
                windows_set_last_error(t, 87U); /* ERROR_INVALID_PARAMETER */
                return 0;
            }
            windows_set_last_error(t, 0);
            return 1;
        }
#else
        return 0;
#endif
    case SYS_WIN32_WRITE_FILE:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64)
            return 0;
        if (a5 != 0 || a3 > 65536U || !a4 ||
            (a3 && (!a2 || !user_range(t, a2, a3, 0))) ||
            !user_range(t, a4, sizeof(uint32_t), 1)) {
            windows_set_last_error(t, 87U);
            return 0;
        }
        {
            uint8_t *buffer = a3 ? kmalloc((size_t)a3) : 0;
            uint32_t zero = 0;
            if (a3 && !buffer) {
                windows_set_last_error(t, 8U);
                return 0;
            }
            if ((a3 && copy_from_user(t, a2, buffer, (size_t)a3) != 0) ||
                copy_to_user(t, a4, &zero, sizeof(zero)) != 0) {
                if (buffer) kfree(buffer);
                windows_set_last_error(t, 87U);
                return 0;
            }
            uint32_t bytes_written = 0;
            if ((uint32_t)a1 == (uint32_t)-11 ||
                (uint32_t)a1 == (uint32_t)-12) {
                if (a3 > 255U) {
                    if (buffer) kfree(buffer);
                    windows_set_last_error(t, 87U);
                    return 0;
                }
                char text[256];
                if (a3) memcpy(text, buffer, (size_t)a3);
                text[a3] = '\0';
                for (uint32_t i = 0; i < a3; ++i) {
                    if (!text[i]) {
                        if (buffer) kfree(buffer);
                        windows_set_last_error(t, 87U);
                        return 0;
                    }
                }
                uint64_t flags = spin_lock_irqsave(&user_log_lock);
                if (!user_log_admit_locked(t, apic_ticks())) {
                    spin_unlock_irqrestore(&user_log_lock, flags);
                    if (buffer) kfree(buffer);
                    windows_set_last_error(t, 5U);
                    return 0;
                }
                kconsole_write(text, (size_t)a3);
                spin_unlock_irqrestore(&user_log_lock, flags);
                bytes_written = (uint32_t)a3;
            } else {
                if (!(t->windows_vfs_rights & THREAD_WINDOWS_VFS_WRITE)) {
                    if (buffer) kfree(buffer);
                    windows_set_last_error(t, 5U);
                    return 0;
                }
                uint64_t flags = linux_vfs_lock_acquire();
                int slot = windows_file_slot(t, a1);
                if (slot >= 0 &&
                    !(t->windows_vfs_file_access[slot] & 2U)) slot = -1;
                size_t done = 0;
                int write_result = slot >= 0
                    ? vfs_write(t->windows_vfs_files[slot], buffer,
                                (size_t)a3, &done) : -1;
                linux_vfs_lock_release(flags);
                if (slot < 0 || write_result != 0 || done > a3) {
                    if (buffer) kfree(buffer);
                    windows_set_last_error(t, slot < 0 ? 6U : 30U);
                    return 0;
                }
                bytes_written = (uint32_t)done;
            }
            if (buffer) kfree(buffer);
            if (copy_to_user(t, a4, &bytes_written,
                             sizeof(bytes_written)) != 0) return 0;
            windows_set_last_error(t, 0);
            return 1;
        }
#else
        return 0;
#endif
    case SYS_WIN32_EXIT_PROCESS:
#if defined(__x86_64__)
        if (t && t->syscall_personality == THREAD_SYSCALL_WINDOWS_X64)
            thread_exit_group();
#endif
        return UINT64_MAX;
    case SYS_WIN32_GET_LAST_ERROR:
#if defined(__x86_64__)
        if (t && t->syscall_personality == THREAD_SYSCALL_WINDOWS_X64 &&
            t->gs_base) {
            uint32_t error = 0;
            if (copy_from_user(t, t->gs_base + 0x68U, &error,
                               sizeof(error)) != 0) return UINT64_MAX;
            t->windows_last_error = error;
            return error;
        }
#endif
        return UINT64_MAX;
    case SYS_WIN32_SET_LAST_ERROR:
#if defined(__x86_64__)
        if (t && t->syscall_personality == THREAD_SYSCALL_WINDOWS_X64) {
            windows_set_last_error(t, (uint32_t)a1);
            return 0;
        }
#endif
        return UINT64_MAX;
    case SYS_WIN32_GET_CURRENT_THREAD_ID:
#if defined(__x86_64__)
        if (t && t->syscall_personality == THREAD_SYSCALL_WINDOWS_X64)
            return (uint32_t)t->id;
#endif
        return UINT64_MAX;
    case SYS_WIN32_GET_CURRENT_PROCESS_ID:
#if defined(__x86_64__)
        if (t && t->syscall_personality == THREAD_SYSCALL_WINDOWS_X64)
            return (uint32_t)t->group_id;
#endif
        return UINT64_MAX;
    case SYS_WIN32_SLEEP:
#if defined(__x86_64__)
        if (t && t->syscall_personality == THREAD_SYSCALL_WINDOWS_X64) {
            if (!a1) {
                sched_yield();
                return 0;
            }
            uint64_t ticks = a1 / 10U + ((a1 % 10U) != 0U);
            sched_sleep_ticks(ticks);
            return 0;
        }
#endif
        return UINT64_MAX;
    case SYS_WIN32_GET_TICK_COUNT64:
#if defined(__x86_64__)
        if (t && t->syscall_personality == THREAD_SYSCALL_WINDOWS_X64)
            return apic_ticks() * (1000U / APIC_TIMER_HZ);
#endif
        return UINT64_MAX;
    case SYS_WIN32_GET_SYSTEM_TIME_AS_FILETIME:
#if defined(__x86_64__)
        if (t && t->syscall_personality == THREAD_SYSCALL_WINDOWS_X64 && a1) {
            kernel_timespec64_t value;
            if (kernel_clock_get_realtime(apic_ticks(), &value) != 0 ||
                value.tv_sec < 0)
                return UINT64_MAX;
            uint64_t file_time =
                ((uint64_t)value.tv_sec + 11644473600ULL) * 10000000ULL +
                (uint64_t)value.tv_nsec / 100ULL;
            return copy_to_user(t, a1, &file_time, sizeof(file_time)) == 0
                       ? 0 : UINT64_MAX;
        }
#endif
        return UINT64_MAX;
    case SYS_WIN32_VIRTUAL_QUERY:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64)
            return 0;
        if (!a2 || a3 < sizeof(win32_memory_basic_information_t) ||
            !user_range(t, a2, sizeof(win32_memory_basic_information_t), 1)) {
            windows_set_last_error(t, 87U); /* ERROR_INVALID_PARAMETER */
            return 0;
        }
        {
            win32_memory_basic_information_t info;
            if (windows_virtual_query_region(t, a1, &info) != 0) {
                windows_set_last_error(t, 487U); /* ERROR_INVALID_ADDRESS */
                return 0;
            }
            if (copy_to_user(t, a2, &info, sizeof(info)) != 0) {
                windows_set_last_error(t, 998U); /* ERROR_NOACCESS */
                return 0;
            }
            return sizeof(info);
        }
#else
        return 0;
#endif
    case SYS_WIN32_VIRTUAL_PROTECT:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64)
            return 0;
        if (!a2 || !a4 || !user_range(t, a4, sizeof(uint32_t), 1)) {
            windows_set_last_error(t, 87U); /* ERROR_INVALID_PARAMETER */
            return 0;
        }
        {
            int writable = 0, executable = 0, accessible = 0;
            if (windows_os_protect_from_page(
                    (uint32_t)a3, &writable, &executable, &accessible) != 0) {
                windows_set_last_error(t, 87U); /* ERROR_INVALID_PARAMETER */
                return 0;
            }
            if (a1 > UINT64_MAX - a2) {
                windows_set_last_error(t, 87U);
                return 0;
            }
            uint64_t last = a1 + a2;
            if (last > UINT64_MAX - (PAGE_SIZE - 1U)) {
                windows_set_last_error(t, 87U);
                return 0;
            }
            uint64_t start = a1 & ~(PAGE_SIZE - 1U);
            uint64_t end = (last + PAGE_SIZE - 1U) & ~(PAGE_SIZE - 1U);
            if (end <= start) {
                windows_set_last_error(t, 87U);
                return 0;
            }
            uint64_t pages = (end - start) / PAGE_SIZE;
            uint64_t base = 0, size = 0;
            unsigned int os_protect = 0;
            int mapped = 0;
            if (vmm_query_user_region(t->pml4, start, &base, &size,
                                      &os_protect, &mapped) != 0 ||
                !mapped) {
                windows_set_last_error(t, 998U); /* ERROR_NOACCESS */
                return 0;
            }
            uint32_t old_protect = windows_page_protect_from_os(os_protect);
            if (vmm_protect_windows_user_range(
                    t->pml4, start, pages, writable, executable,
                    accessible) != 0) {
                windows_set_last_error(t, 998U);
                return 0;
            }
            if (copy_to_user(t, a4, &old_protect, sizeof(old_protect)) != 0) {
                windows_set_last_error(t, 998U);
                return 0;
            }
            return 1;
        }
#else
        return 0;
#endif
    case SYS_WIN32_VIRTUAL_ALLOC:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64)
            return 0;
        if (!a2 || a2 > UINT64_MAX - (PAGE_SIZE - 1U) ||
            a3 != (WIN32_MEM_RESERVE | WIN32_MEM_COMMIT)) {
            windows_set_last_error(t, 87U); /* ERROR_INVALID_PARAMETER */
            return 0;
        }
        {
            int writable = 0, executable = 0, accessible = 0;
            if (windows_os_protect_from_page(
                    (uint32_t)a4, &writable, &executable, &accessible) != 0) {
                windows_set_last_error(t, 87U);
                return 0;
            }
            uint64_t pages = (a2 + PAGE_SIZE - 1U) / PAGE_SIZE;
            if (!pages || pages > WINDOWS_VIRTUAL_MAX_PAGES) {
                windows_set_last_error(t, 8U); /* ERROR_NOT_ENOUGH_MEMORY */
                return 0;
            }
            uint64_t bytes = pages * PAGE_SIZE;
            uint64_t base = 0;
            if (windows_virtual_find_base(t, a1, bytes, &base) != 0) {
                windows_set_last_error(t, a1 ? 487U : 8U);
                return 0;
            }
            uint64_t phys = pmm_alloc_user_frames(pages);
            if (!phys) {
                windows_set_last_error(t, 8U);
                return 0;
            }
            if (vmm_map_user_owned_range(t->pml4, base, phys, pages,
                                         0, 0) != 0) {
                pmm_free_frames(phys, pages);
                windows_set_last_error(t, 8U);
                return 0;
            }
            if (vmm_protect_windows_user_range(t->pml4, base, pages,
                                               writable, executable,
                                               accessible) != 0) {
                (void)vmm_unmap_user_owned_pages(t->pml4, base, pages);
                windows_set_last_error(t, 8U);
                return 0;
            }
            return base;
        }
#else
        return 0;
#endif
    case SYS_WIN32_VIRTUAL_FREE:
#if defined(__x86_64__)
        if (!t || t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64)
            return 0;
        if (!a1 || !a2 || a3 != WIN32_MEM_RELEASE ||
            (a1 & (PAGE_SIZE - 1U)) != 0 || (a2 & (PAGE_SIZE - 1U)) != 0 ||
            a1 > UINT64_MAX - a2) {
            windows_set_last_error(t, 87U); /* ERROR_INVALID_PARAMETER */
            return 0;
        }
        {
            uint64_t pages = a2 / PAGE_SIZE;
            if (!pages || pages > WINDOWS_VIRTUAL_MAX_PAGES) {
                windows_set_last_error(t, 487U); /* ERROR_INVALID_ADDRESS */
                return 0;
            }
            /* PAGE_NOACCESS clears ENTRY_USER; make the pages accessible
             * before the owned unmap path can validate and free them. */
            if (vmm_protect_user_owned_range(t->pml4, a1, pages, 0, 0, 1) !=
                    0 ||
                vmm_unmap_user_owned_pages(t->pml4, a1, pages) != 0) {
                windows_set_last_error(t, 487U);
                return 0;
            }
            return 1;
        }
#else
        return 0;
#endif
    case SYS_YIELD:
        sched_yield();
        return 0;
    case SYS_EP_CREATE: {
        endpoint_t *endpoint = endpoint_create();
        if (!endpoint) return (uint64_t)-1;
        sched_lock();
        if (t->state == THREAD_DEAD) {
            sched_unlock();
            endpoint_release(endpoint);
            return (uint64_t)-1;
        }
        int handle = cap_install(t, OBJ_ENDPOINT, endpoint,
                                 CAP_READ | CAP_WRITE | CAP_GRANT);
        endpoint_release(endpoint); /* cap or failure now owns the lifetime */
        sched_unlock();
        return handle < 0 ? (uint64_t)-1 : (uint64_t)handle;
    }
    case SYS_EP_SEND:
        {
            if (a1 >= CAP_TABLE_SIZE) return (uint64_t)-1;
            ipc_msg_t msg;
            if (copy_from_user(t, a2, &msg, sizeof(msg)) != 0)
                return (uint64_t)-1;
            return (uint64_t)endpoint_send(t, (int)a1, &msg);
        }
    case SYS_EP_RECV:
        {
            if (a1 >= CAP_TABLE_SIZE) return (uint64_t)-1;
            ipc_msg_t msg;
            int rc = endpoint_recv(t, (int)a1, &msg);
            if (rc != 0) return (uint64_t)rc;
            return copy_to_user(t, a2, &msg, sizeof(msg)) == 0
                       ? 0 : (uint64_t)-1;
        }
    case SYS_EP_TRY_RECV:
        {
            if (a1 >= CAP_TABLE_SIZE) return (uint64_t)-1;
            ipc_msg_t msg;
            int rc = endpoint_try_recv(t, (int)a1, &msg);
            if (rc != 0) return (uint64_t)rc;
            return copy_to_user(t, a2, &msg, sizeof(msg)) == 0
                       ? 0 : (uint64_t)-1;
        }
    case SYS_EP_CALL:
        {
            if (a1 >= CAP_TABLE_SIZE) return (uint64_t)-1;
            ipc_msg_t msg;
            if (copy_from_user(t, a2, &msg, sizeof(msg)) != 0)
                return (uint64_t)-1;
            int rc = endpoint_call(t, (int)a1, &msg);
            if (rc != 0) return (uint64_t)rc;
            return copy_to_user(t, a2, &msg, sizeof(msg)) == 0
                       ? 0 : (uint64_t)-1;
        }
    case SYS_EP_CALL_WRITE:
        {
            if (a1 >= CAP_TABLE_SIZE || !a2 ||
                !user_range(t, a2, sizeof(ipc_msg_t), 1))
                return (uint64_t)-1;
            ipc_msg_t msg;
            if (copy_from_user(t, a2, &msg, sizeof(msg)) != 0)
                return (uint64_t)-1;
            int rc = endpoint_call_write(t, (int)a1, &msg);
            if (rc != 0) return (uint64_t)rc;
            return copy_to_user(t, a2, &msg, sizeof(msg)) == 0
                       ? 0 : (uint64_t)-1;
        }
    case SYS_EP_REPLY:
        {
            if (a1 >= CAP_TABLE_SIZE) return (uint64_t)-1;
            ipc_msg_t msg;
            if (copy_from_user(t, a2, &msg, sizeof(msg)) != 0)
                return (uint64_t)-1;
            return (uint64_t)endpoint_reply(t, (int)a1, &msg);
        }
    case SYS_DEBUG_U64:
        {
        char label[64];
        if (copy_user_string(t, a1, label, sizeof(label)) != 0) {
            return (uint64_t)-1;
        }
        {
            uint64_t flags = spin_lock_irqsave(&user_log_lock);
            if (!user_log_admit_locked(t, apic_ticks())) {
                spin_unlock_irqrestore(&user_log_lock, flags);
                return (uint64_t)-1;
            }
            kprintf("[user:%s] %s = %lu\n", t->name, label, a2);
            spin_unlock_irqrestore(&user_log_lock, flags);
        }
        return 0;
        }
    case SYS_THREAD_EXIT:
        thread_exit();
    case SYS_THREAD_EXIT_SELF:
        thread_exit_user_self();
    case SYS_THREAD_EXIT_GROUP:
        thread_exit_group_with_status((int32_t)(uint32_t)a1);
    case SYS_THREAD_WAIT_QUIESCED:
        for (;;) {
            sched_lock();
            int quiesced = sched_user_child_quiesced_locked(t, a1);
            sched_unlock();
            if (quiesced != 0)
                return quiesced > 0 ? 0 : (uint64_t)-1;
            sched_yield();
        }
    case SYS_CLOCK_TICKS:
        return apic_ticks();
    case SYS_SLEEP_TICKS:
        if (!t || t->syscall_personality != THREAD_SYSCALL_NATIVE ||
            a1 > KERNEL_SLEEP_TICKS_MAX)
            return UINT64_MAX;
        if (!a1) {
            sched_yield();
            return 0;
        }
        sched_sleep_ticks(a1);
        return 0;
    case SYS_CLOCK_GET_REALTIME: {
        if (!a1) return (uint64_t)-1;
        kernel_timespec64_t value;
        if (kernel_clock_get_realtime(apic_ticks(), &value) != 0)
            return (uint64_t)-1;
        return copy_to_user(t, a1, &value, sizeof(value)) == 0
                   ? 0 : (uint64_t)-1;
    }
    case SYS_RANDOM_BYTES: {
        uint8_t bytes[256];
        if (a2 > sizeof(bytes) || (a2 && !a1))
            return (uint64_t)-1;
        if (!a2) return 0;
        if (kernel_rng_bytes(bytes, (size_t)a2) != 0) {
            /* The DRBG may have filled a prefix before detecting an
             * exhausted/faulted state. Do not leave that partial output on
             * the kernel stack when the syscall fails. */
            volatile uint8_t *wipe = bytes;
            for (size_t i = 0; i < sizeof(bytes); ++i) wipe[i] = 0;
            return (uint64_t)-1;
        }
        int copy_result = copy_to_user(t, a1, bytes, (size_t)a2);
        volatile uint8_t *wipe = bytes;
        for (size_t i = 0; i < sizeof(bytes); ++i) wipe[i] = 0;
        return copy_result == 0 ? a2 : (uint64_t)-1;
    }
    case SYS_CLOCK_STALL_US:
        if (a1 > KERNEL_CLOCK_STALL_MAX_US) return (uint64_t)-1;
#if defined(__x86_64__)
        return (uint64_t)apic_stall_microseconds((uint32_t)a1);
#elif defined(__aarch64__)
        return (uint64_t)aarch64_platform_stall_microseconds((uint32_t)a1);
#else
        return (uint64_t)-1;
#endif
    case SYS_INPUT_INJECT: {
        if (!t || a1 >= CAP_TABLE_SIZE || !a2 || !a3 || a3 > 32U ||
            device_input_cap_authorized(t, (int)a1) != 0)
            return (uint64_t)-1;
        os_linux_input_event_t events[32];
        size_t count = (size_t)a3;
        if (copy_from_user(t, a2, events,
                           count * sizeof(events[0])) != 0 ||
            keyboard_inject_events(events, count) != 0)
            return (uint64_t)-1;
        return count;
    }
    case SYS_CAP_REVOKE:
        if (a1 >= CAP_TABLE_SIZE || a2 > UINT8_MAX)
            return (uint64_t)-1;
        sched_lock();
        {
            int rc = cap_revoke(t, (int)a1, (uint8_t)a2);
            sched_unlock();
            return (uint64_t)rc;
        }
    case SYS_MEMOBJ_CREATE: {
        if (a1 >= CAP_TABLE_SIZE) return (uint64_t)-1;
        sched_lock();
        struct memobj_quota *quota = cap_resolve_rights(
            t, (int)a1, OBJ_MEM_BROKER, CAP_WRITE);
        if (!quota) {
            sched_unlock();
            return (uint64_t)-1;
        }
        memobj_t *mo = memobj_create_from_broker(quota, a2);
        if (!mo) {
            sched_unlock();
            return (uint64_t)-1;
        }
        int h = cap_install(t, OBJ_MEMOBJ, mo,
                            CAP_READ | CAP_WRITE | CAP_GRANT);
        memobj_release(mo); /* drop the temporary creator reference */
        sched_unlock();
        return h < 0 ? (uint64_t)-1 : (uint64_t)h;
    }
    case SYS_MEMOBJ_CREATE_ALIGNED: {
        if (a1 >= CAP_TABLE_SIZE) return (uint64_t)-1;
        sched_lock();
        struct memobj_quota *quota = cap_resolve_rights(
            t, (int)a1, OBJ_MEM_BROKER, CAP_WRITE);
        if (!quota) {
            sched_unlock();
            return (uint64_t)-1;
        }
        memobj_t *mo = memobj_create_from_broker_aligned(quota, a2, a3);
        if (!mo) {
            sched_unlock();
            return (uint64_t)-1;
        }
        int h = cap_install(t, OBJ_MEMOBJ, mo,
                            CAP_READ | CAP_WRITE | CAP_GRANT);
        memobj_release(mo);
        sched_unlock();
        return h < 0 ? (uint64_t)-1 : (uint64_t)h;
    }
    case SYS_MEMOBJ_MAP: {
        if (a1 >= CAP_TABLE_SIZE ||
            (a3 & ~(MEMOBJ_MAP_WRITE | MEMOBJ_MAP_HUGE | MEMOBJ_MAP_EXEC)) ||
            (a3 & (MEMOBJ_MAP_WRITE | MEMOBJ_MAP_EXEC)) ==
                (MEMOBJ_MAP_WRITE | MEMOBJ_MAP_EXEC))
            return (uint64_t)-1;
        uint8_t required = CAP_READ |
            ((a3 & MEMOBJ_MAP_WRITE) ? CAP_WRITE : 0);
        sched_lock();
        memobj_t *mo = cap_resolve_rights(t, (int)a1, OBJ_MEMOBJ, required);
        if (!mo) {
            sched_unlock();
            return (uint64_t)-1;
        }
        int rc = memobj_map_into(t, mo, a2, a3,
                                 &t->caps[(int)a1]);
        sched_unlock();
        return (uint64_t)rc;
    }
    case SYS_MEMOBJ_UNMAP: {
        if (a1 >= CAP_TABLE_SIZE) return (uint64_t)-1;
        sched_lock();
        memobj_t *mo = cap_resolve_rights(t, (int)a1, OBJ_MEMOBJ, CAP_READ);
        int rc = mo ? memobj_unmap_from(t, mo, a2, &t->caps[(int)a1]) : -1;
        sched_unlock();
        return (uint64_t)rc;
    }
    case SYS_MEMOBJ_GET_PAGES: {
        if (a1 >= CAP_TABLE_SIZE) return (uint64_t)-1;
        sched_lock();
        memobj_t *mo = cap_resolve_rights(t, (int)a1, OBJ_MEMOBJ, CAP_READ);
        uint64_t pages = mo ? mo->pages : UINT64_MAX;
        sched_unlock();
        return pages;
    }
    case SYS_MEMOBJ_SEAL_WRITES: {
        if (a1 >= CAP_TABLE_SIZE) return (uint64_t)-1;
        sched_lock();
        memobj_t *mo = cap_resolve_rights(
            t, (int)a1, OBJ_MEMOBJ, CAP_READ | CAP_WRITE);
        uint64_t owner_group_id = t->group_id ? t->group_id : t->id;
        int rc = mo ? memobj_seal_writes(mo, owner_group_id) : -1;
        sched_unlock();
        return (uint64_t)rc;
    }
    case SYS_FIRMWARE_BLOB_INFO: {
        if (!t || a1 >= CAP_TABLE_SIZE || !a2 ||
            a3 < KERNEL_FIRMWARE_BLOB_INFO_V1_SIZE)
            return (uint64_t)-1;
        kernel_firmware_blob_info_t info = {0};
        int valid = 0;
        sched_lock();
        memobj_t *mo = cap_resolve_rights(t, (int)a1, OBJ_MEMOBJ, CAP_READ);
        if (mo && mo->firmware_metadata_valid == 1U && mo->pages &&
            mo->firmware_size_bytes > (mo->pages - 1U) * PAGE_SIZE &&
            mo->firmware_size_bytes <= mo->pages * PAGE_SIZE) {
            info.size = sizeof(info);
            info.version = 1U;
            info.firmware_id = mo->firmware_id;
            info.byte_size = mo->firmware_size_bytes;
            memcpy(info.sha256, mo->firmware_sha256, sizeof(info.sha256));
            valid = 1;
        }
        sched_unlock();
        uint64_t copied = a3 < sizeof(info) ? a3 : sizeof(info);
        info.size = (uint32_t)copied;
        if (!valid || copy_to_user(t, a2, &info, copied) != 0)
            return (uint64_t)-1;
        return copied;
    }
    case SYS_ADDRSPACE_CREATE: {
        sched_lock();
        uint64_t owner_group = t->group_id ? t->group_id : t->id;
        addrspace_t *as = addrspace_create(owner_group);
        if (!as) {
            sched_unlock();
            return (uint64_t)-1;
        }
        int handle = cap_install(t, OBJ_ADDRSPACE, as,
                                 CAP_READ | CAP_WRITE | CAP_GRANT);
        addrspace_cap_release(OBJ_ADDRSPACE, as);
        sched_unlock();
        return handle < 0 ? (uint64_t)-1 : (uint64_t)handle;
    }
    case SYS_ADDRSPACE_MAP: {
        if (a1 >= CAP_TABLE_SIZE || a2 >= CAP_TABLE_SIZE ||
            (a4 & ~(ADDRSPACE_MAP_WRITE | ADDRSPACE_MAP_EXEC |
                    ADDRSPACE_MAP_HUGE)) ||
            (a4 & (ADDRSPACE_MAP_WRITE | ADDRSPACE_MAP_EXEC)) ==
                (ADDRSPACE_MAP_WRITE | ADDRSPACE_MAP_EXEC))
            return (uint64_t)-1;
        uint8_t required = CAP_READ |
            ((a4 & ADDRSPACE_MAP_WRITE) ? CAP_WRITE : 0);
        sched_lock();
        addrspace_t *as = cap_resolve_rights(
            t, (int)a1, OBJ_ADDRSPACE, CAP_WRITE);
        uint64_t owner_group = t->group_id ? t->group_id : t->id;
        if (!addrspace_owned_by_group(as, owner_group)) as = 0;
        memobj_t *mo = cap_resolve_rights(t, (int)a2, OBJ_MEMOBJ, required);
        int rc = as && mo
            ? memobj_map_into_addrspace(as, &t->caps[(int)a1], mo,
                                        &t->caps[(int)a2], a3, (uint32_t)a4)
            : -1;
        sched_unlock();
        return (uint64_t)rc;
    }
    case SYS_ADDRSPACE_UNMAP: {
        if (a1 >= CAP_TABLE_SIZE || a2 >= CAP_TABLE_SIZE)
            return (uint64_t)-1;
        sched_lock();
        addrspace_t *as = cap_resolve_rights(
            t, (int)a1, OBJ_ADDRSPACE, CAP_WRITE);
        uint64_t owner_group = t->group_id ? t->group_id : t->id;
        if (!addrspace_owned_by_group(as, owner_group)) as = 0;
        memobj_t *mo = cap_resolve_rights(t, (int)a2, OBJ_MEMOBJ, CAP_READ);
        int rc = as && mo
            ? memobj_unmap_from_addrspace(as, &t->caps[(int)a1], mo,
                                          &t->caps[(int)a2], a3)
            : -1;
        sched_unlock();
        return (uint64_t)rc;
    }
    case SYS_THREAD_CREATE: {
        if (a1 >= CAP_TABLE_SIZE) return (uint64_t)-1;
        sched_lock();
        addrspace_t *as = cap_resolve_rights(
            t, (int)a1, OBJ_ADDRSPACE, CAP_WRITE);
        uint64_t owner_group = t->group_id ? t->group_id : t->id;
        if (!addrspace_owned_by_group(as, owner_group)) as = 0;
        thread_t *child = as ? thread_create_user_in_addrspace_locked(
                                   t, as, a2, a3) : 0;
        uint64_t id = child ? child->id : (uint64_t)-1;
        sched_unlock();
        return id;
    }
    case SYS_THREAD_CAP_TRANSFER: {
        if (a1 >= CAP_TABLE_SIZE || a3 > UINT8_MAX || a4 > 1)
            return (uint64_t)-1;
        sched_lock();
        thread_t *child = sched_find_child_locked(t, a2);
        int handle = child && child->user_startable
            ? cap_transfer(t, child, (int)a1, (uint8_t)a3, (int)a4) : -1;
        sched_unlock();
        return handle < 0 ? (uint64_t)-1 : (uint64_t)handle;
    }
    case SYS_THREAD_ID_SELF:
        return t && t->user_rip && t->state != THREAD_DEAD
                   ? t->id : (uint64_t)-1;
    case SYS_GROUP_MEMOBJ_REVOKE: {
        if (!t || a2 >= CAP_TABLE_SIZE || a3 > UINT8_MAX || !a3)
            return (uint64_t)-1;
        sched_lock();
        thread_t *owner = sched_find_group_member_locked(t, a1);
        int rc = -1;
        if (owner && owner->caps[(int)a2].type == OBJ_MEMOBJ)
            rc = cap_revoke(owner, (int)a2, (uint8_t)a3);
        sched_unlock();
        return (uint64_t)rc;
    }
    case SYS_THREAD_START:
        sched_lock();
        {
            int rc = sched_start_child_locked(t, a1);
            sched_unlock();
            return (uint64_t)rc;
        }
    case SYS_THREAD_STOP:
        sched_lock();
        {
            int rc = sched_stop_child_locked(t, a1);
            sched_unlock();
            return (uint64_t)rc;
        }
    case SYS_THREAD_IO_GRANT:
        if (a2 > UINT16_MAX || a3 > UINT16_MAX)
            return (uint64_t)-1;
        sched_lock();
        {
            int rc = sched_grant_child_io_locked(
                t, a1, (uint16_t)a2, (uint16_t)a3);
            sched_unlock();
            return (uint64_t)rc;
        }
    case SYS_CPU_INFO: {
        int count = smp_cpu_count();
        percpu_t *cpu = percpu_self();
        if (count <= 0 || !cpu || cpu->cpu_index >= (uint32_t)count)
            return UINT64_MAX;
        return ((uint64_t)(uint32_t)count << 32) | cpu->cpu_index;
    }
    case SYS_IRQ_MSI_INFO: {
#if defined(__x86_64__)
        os_irq_msi_info_t info;
        if (a1 >= CAP_TABLE_SIZE || a3 < sizeof(info) ||
            irq_msi_info(t, (int)a1, &info) != 0)
            return (uint64_t)-1;
        return copy_to_user(t, a2, &info, sizeof(info)) == 0 ? 0 : (uint64_t)-1;
#else
        return (uint64_t)-1;
#endif
    }
    case SYS_ABI_INFO: {
        if (a2 < 16) return (uint64_t)-1;
        kernel_abi_info_t info = {
            .size = sizeof(kernel_abi_info_t),
            .abi_major = KERNEL_ABI_MAJOR,
            .abi_minor = KERNEL_ABI_MINOR,
#if defined(__x86_64__)
            .architecture = KERNEL_ABI_ARCH_X86_64,
            .features = KERNEL_ABI_FEATURE_CAPABILITIES |
                        KERNEL_ABI_FEATURE_ADDRSPACES |
                        KERNEL_ABI_FEATURE_THREAD_GROUPS |
                        KERNEL_ABI_FEATURE_DRIVER_MANIFESTS |
                        KERNEL_ABI_FEATURE_INTERRUPT_ENDPOINTS |
                        KERNEL_ABI_FEATURE_X86_PORT_IO |
                        KERNEL_ABI_FEATURE_PCI_DEVICE_INFO |
                        KERNEL_ABI_FEATURE_PCI_DEVICE_SUBSYSTEM_IDS |
                        KERNEL_ABI_FEATURE_PCI_MSI |
                        KERNEL_ABI_FEATURE_ALIGNED_MEMOBJ |
                        KERNEL_ABI_FEATURE_X86_HUGE_MEMOBJ_MAP |
                        KERNEL_ABI_FEATURE_DMA_IOVA_ALLOCATOR |
                        KERNEL_ABI_FEATURE_DMA_IOVA_ALIGNMENT |
                        KERNEL_ABI_FEATURE_PCI_CONFIG_READ |
                        KERNEL_ABI_FEATURE_PCI_COMMAND_UPDATE |
                        KERNEL_ABI_FEATURE_PCI_MWI_UPDATE |
                        KERNEL_ABI_FEATURE_PCIX_MMRBC_UPDATE |
                        KERNEL_ABI_FEATURE_NETDEV_ENDPOINT_BINDING |
                        KERNEL_ABI_FEATURE_NETDEV_TX_QUEUE |
                        KERNEL_ABI_FEATURE_NETDEV_RX_SUBMIT |
                        KERNEL_ABI_FEATURE_BLOCK_MEMOBJ_SNAPSHOT |
                        KERNEL_ABI_FEATURE_BLOCK_ENDPOINT_SERVICE |
                        KERNEL_ABI_FEATURE_ENDPOINT_TRY_RECV |
                        KERNEL_ABI_FEATURE_WIN32_CONSOLE |
                        KERNEL_ABI_FEATURE_FRAMEBUFFER_MEMORYOBJECT |
                        KERNEL_ABI_FEATURE_WIN32_VFS_READ |
                        KERNEL_ABI_FEATURE_ENDPOINT_CREATE |
                        KERNEL_ABI_FEATURE_EXECUTABLE_MEMOBJ_MAP |
                        KERNEL_ABI_FEATURE_IPC_SENDER_GROUP |
                        KERNEL_ABI_FEATURE_MEMOBJ_GET_PAGES |
                        KERNEL_ABI_FEATURE_IRQ_UNBIND |
                        KERNEL_ABI_FEATURE_CLOCK_STALL_US |
                        KERNEL_ABI_FEATURE_CLOCK_REALTIME |
                        KERNEL_ABI_FEATURE_CAPABILITY_INPUT |
                        KERNEL_ABI_FEATURE_THREAD_ID_SELF |
                        KERNEL_ABI_FEATURE_GROUP_MEMOBJ_REVOKE |
                        KERNEL_ABI_FEATURE_GROUP_EXIT |
                        KERNEL_ABI_FEATURE_ENDPOINT_CALL_WRITE |
                        KERNEL_ABI_FEATURE_FIRMWARE_BLOB_METADATA |
                        KERNEL_ABI_FEATURE_MEMOBJ_WRITE_SEAL |
                        KERNEL_ABI_FEATURE_READ_ONLY_DEVICE_DMA |
                        KERNEL_ABI_FEATURE_I915_GUC_PLAN |
                        KERNEL_ABI_FEATURE_I915_GUC_HW_STATE |
                        KERNEL_ABI_FEATURE_I915_GUC_GGTT_SCAN_RESERVE |
                        KERNEL_ABI_FEATURE_I915_GUC_GGTT_PTE_UPDATE |
                        KERNEL_ABI_FEATURE_CSPRNG |
                        KERNEL_ABI_FEATURE_DEVICE_DMA_VERIFY |
                        KERNEL_ABI_FEATURE_AMD_PSP_MAILBOX_READ |
                        KERNEL_ABI_FEATURE_AMD_GART_GEOMETRY |
                        KERNEL_ABI_FEATURE_AMD_IP_DISCOVERY_TMR_READ |
                        KERNEL_ABI_FEATURE_SEC2_UCODE_FUSE_VERSION |
                        KERNEL_ABI_FEATURE_NVIDIA_WPR_HW_STATE |
                        KERNEL_ABI_FEATURE_CPU_INFO |
                        KERNEL_ABI_FEATURE_IRQ_MSI_INFO |
                        KERNEL_ABI_FEATURE_DMA_SHARED_MAPPING |
                        KERNEL_ABI_FEATURE_LARGER_CAP_TABLE,
#elif defined(__aarch64__)
            .architecture = KERNEL_ABI_ARCH_AARCH64,
            .features = KERNEL_ABI_FEATURE_CAPABILITIES |
                        KERNEL_ABI_FEATURE_ADDRSPACES |
                        KERNEL_ABI_FEATURE_THREAD_GROUPS |
                        KERNEL_ABI_FEATURE_DRIVER_MANIFESTS |
                        KERNEL_ABI_FEATURE_INTERRUPT_ENDPOINTS |
                        KERNEL_ABI_FEATURE_PCI_DEVICE_INFO |
                        KERNEL_ABI_FEATURE_PCI_DEVICE_SUBSYSTEM_IDS |
                        KERNEL_ABI_FEATURE_PCI_CONFIG_READ |
                        KERNEL_ABI_FEATURE_PCI_COMMAND_UPDATE |
                        KERNEL_ABI_FEATURE_DMA_IOVA_ALLOCATOR |
                        KERNEL_ABI_FEATURE_DMA_IOVA_ALIGNMENT |
                        KERNEL_ABI_FEATURE_ALIGNED_MEMOBJ |
                        KERNEL_ABI_FEATURE_BLOCK_ENDPOINT_SERVICE |
                        KERNEL_ABI_FEATURE_ENDPOINT_TRY_RECV |
                        KERNEL_ABI_FEATURE_FRAMEBUFFER_MEMORYOBJECT |
                        KERNEL_ABI_FEATURE_ENDPOINT_CREATE |
                        KERNEL_ABI_FEATURE_EXECUTABLE_MEMOBJ_MAP |
                        KERNEL_ABI_FEATURE_IPC_SENDER_GROUP |
                        KERNEL_ABI_FEATURE_MEMOBJ_GET_PAGES |
                        KERNEL_ABI_FEATURE_IRQ_UNBIND |
                        KERNEL_ABI_FEATURE_CLOCK_STALL_US |
                        KERNEL_ABI_FEATURE_CLOCK_REALTIME |
                        KERNEL_ABI_FEATURE_THREAD_ID_SELF |
                        KERNEL_ABI_FEATURE_GROUP_MEMOBJ_REVOKE |
                        KERNEL_ABI_FEATURE_GROUP_EXIT |
                        KERNEL_ABI_FEATURE_ENDPOINT_CALL_WRITE |
                        KERNEL_ABI_FEATURE_FIRMWARE_BLOB_METADATA |
                        KERNEL_ABI_FEATURE_MEMOBJ_WRITE_SEAL |
                        KERNEL_ABI_FEATURE_READ_ONLY_DEVICE_DMA |
                        KERNEL_ABI_FEATURE_CSPRNG |
                        KERNEL_ABI_FEATURE_PCI_MWI_UPDATE |
                        KERNEL_ABI_FEATURE_PCIX_MMRBC_UPDATE |
                        KERNEL_ABI_FEATURE_NETDEV_ENDPOINT_BINDING |
                        KERNEL_ABI_FEATURE_NETDEV_TX_QUEUE |
                        KERNEL_ABI_FEATURE_NETDEV_RX_SUBMIT |
                        KERNEL_ABI_FEATURE_CPU_INFO |
                        KERNEL_ABI_FEATURE_LARGER_CAP_TABLE,
#endif
            .reserved = 0,
        };
        uint64_t copied = a2 < sizeof(info) ? a2 : sizeof(info);
        return copy_to_user(t, a1, &info, copied) == 0
                   ? sizeof(info) : (uint64_t)-1;
    }
    case SYS_ADDRSPACE_SELF: {
        if (!t || !t->address_space) return (uint64_t)-1;
        for (uint32_t i = 0; i < CAP_TABLE_SIZE; ++i) {
            cap_t *cap = &t->caps[i];
            if (cap->type == OBJ_ADDRSPACE &&
                cap->obj == t->address_space &&
                (cap->rights & CAP_WRITE)) return i;
        }
        int handle = cap_install(t, OBJ_ADDRSPACE, t->address_space,
                                 CAP_READ | CAP_WRITE);
        return handle < 0 ? (uint64_t)-1 : (uint64_t)handle;
    }
    case SYS_DEVICE_INFO: {
        if (!t || a1 >= CAP_TABLE_SIZE) return (uint64_t)-1;
        if (!a2) return sizeof(kernel_device_info_t);
        kernel_device_info_t info;
        /* device_get_info owns the scheduler-lock boundary internally. A
         * syscall-side lock here would recursively acquire the non-recursive
         * scheduler spinlock and deadlock PCI driver discovery. */
        int rc = device_get_info(t, (int)a1, &info);
        if (rc != 0) return (uint64_t)-1;
        uint64_t copied = a3 < sizeof(info) ? a3 : sizeof(info);
        info.size = (uint32_t)copied;
        if (copied && copy_to_user(t, a2, &info, copied) != 0)
            return (uint64_t)-1;
        return copied;
    }
    case SYS_DEVICE_PCI_CONFIG_READ: {
#if defined(__x86_64__) || defined(__aarch64__)
        if (!t || a1 >= CAP_TABLE_SIZE || a2 > UINT16_MAX ||
            (a3 != 8 && a3 != 16 && a3 != 32) || !a4)
            return (uint64_t)-1;
        uint32_t value = 0;
        if (device_pci_config_read(t, (int)a1, (uint16_t)a2,
                                   (uint8_t)a3, &value) != 0 ||
            copy_to_user(t, a4, &value, sizeof(value)) != 0)
            return (uint64_t)-1;
        return 0;
#else
        return (uint64_t)-1;
#endif
    }
    case SYS_DEVICE_PCI_COMMAND_UPDATE: {
#if defined(__x86_64__) || defined(__aarch64__)
        if (!t || a1 >= CAP_TABLE_SIZE || a2 > UINT16_MAX ||
            a3 > UINT16_MAX)
            return (uint64_t)-1;
        return device_pci_command_update(t, (int)a1, (uint16_t)a2,
                                         (uint16_t)a3) == 0
            ? 0 : (uint64_t)-1;
#else
        return (uint64_t)-1;
#endif
    }
    case SYS_DEVICE_PCI_MWI_UPDATE: {
        if (!t || a1 >= CAP_TABLE_SIZE || a2 > 1U)
            return (uint64_t)-1;
        return (uint64_t)(int64_t)device_pci_mwi_update(
            t, (int)a1, (int)a2);
    }
    case SYS_DEVICE_PCIX_MMRBC_UPDATE: {
        if (!t || a1 >= CAP_TABLE_SIZE || a2 > UINT32_MAX)
            return (uint64_t)-1;
        return (uint64_t)(int64_t)device_pci_pcix_mmrbc_update(
            t, (int)a1, (uint32_t)a2);
    }
    case SYS_I915_FORCEWAKE_UPDATE: {
#if defined(__x86_64__)
        if (!t || a1 >= CAP_TABLE_SIZE || a2 > UINT32_MAX ||
            a3 > UINT32_MAX)
            return (uint64_t)-1;
        return device_i915_forcewake_update(
                   t, (int)a1, (uint32_t)a2, (uint32_t)a3) == 0
            ? 0 : (uint64_t)-1;
#else
        return (uint64_t)-1;
#endif
    }
    case SYS_I915_GUC_PLAN: {
#if defined(__x86_64__)
        if (!t || a1 >= CAP_TABLE_SIZE || a2 >= CAP_TABLE_SIZE || !a3 ||
            a4 < KERNEL_INTEL_I915_GUC_PLAN_V1_SIZE)
            return (uint64_t)-1;
        kernel_intel_i915_guc_plan_t plan = {0};
        if (device_i915_guc_plan(t, (int)a1, (int)a2, &plan) != 0)
            return (uint64_t)-1;
        uint64_t copied = a4 < sizeof(plan) ? a4 : sizeof(plan);
        plan.size = (uint32_t)copied;
        return copy_to_user(t, a3, &plan, copied) == 0
            ? copied : (uint64_t)-1;
#else
        return (uint64_t)-1;
#endif
    }
    case SYS_I915_GUC_HW_STATE: {
#if defined(__x86_64__)
        if (!t || a1 >= CAP_TABLE_SIZE || a2 >= CAP_TABLE_SIZE || !a3 ||
            a4 < KERNEL_INTEL_I915_GUC_HW_STATE_V1_SIZE)
            return (uint64_t)-1;
        kernel_intel_i915_guc_hw_state_v1_t state = {0};
        if (device_i915_guc_hw_state(t, (int)a1, (int)a2, &state) != 0)
            return (uint64_t)-1;
        uint64_t copied = a4 < sizeof(state) ? a4 : sizeof(state);
        state.size = (uint32_t)copied;
        return copy_to_user(t, a3, &state, copied) == 0
            ? copied : (uint64_t)-1;
#else
        return (uint64_t)-1;
#endif
    }
    case SYS_I915_GUC_GGTT_SCAN_RESERVE: {
#if defined(__x86_64__)
        if (!t || a1 >= CAP_TABLE_SIZE || a2 >= CAP_TABLE_SIZE || !a3 ||
            a4 < KERNEL_INTEL_I915_GUC_GGTT_SCAN_V1_SIZE)
            return (uint64_t)-1;
        kernel_intel_i915_guc_ggtt_scan_v1_t scan = {0};
        if (device_i915_guc_ggtt_scan_reserve(
                t, (int)a1, (int)a2, &scan) != 0)
            return (uint64_t)-1;
        uint64_t copied = a4 < sizeof(scan) ? a4 : sizeof(scan);
        scan.size = (uint32_t)copied;
        return copy_to_user(t, a3, &scan, copied) == 0
            ? copied : (uint64_t)-1;
#else
        return (uint64_t)-1;
#endif
    }
    case SYS_I915_GUC_GGTT_PTE_UPDATE: {
#if defined(__x86_64__)
        if (!t || a1 >= CAP_TABLE_SIZE || a2 >= CAP_TABLE_SIZE ||
            a4 > UINT32_MAX || !a5 ||
            a6 < KERNEL_INTEL_I915_GUC_GGTT_PTE_V1_SIZE ||
            (a4 != OS_INTEL_I915_GUC_GGTT_PTE_ACTION_INSTALL &&
             a4 != OS_INTEL_I915_GUC_GGTT_PTE_ACTION_REMOVE))
            return (uint64_t)-1;
        kernel_intel_i915_guc_ggtt_pte_v1_t pte = {0};
        if (device_i915_guc_ggtt_pte_update(
                t, (int)a1, (int)a2, a3, (uint32_t)a4, &pte) != 0)
            return (uint64_t)-1;
        uint64_t copied = a6 < sizeof(pte) ? a6 : sizeof(pte);
        pte.size = (uint32_t)copied;
        return copy_to_user(t, a5, &pte, copied) == 0
            ? copied : (uint64_t)-1;
#else
        return (uint64_t)-1;
#endif
    }
    case SYS_DEVICE_DMA_VERIFY: {
#if defined(__x86_64__)
        if (!t || a1 >= CAP_TABLE_SIZE || a2 >= CAP_TABLE_SIZE ||
            a5 > UINT8_MAX)
            return (uint64_t)-1;
        return device_dma_verify(t, (int)a1, (int)a2, a3, a4,
                                 (uint8_t)a5) == 0
            ? 0 : (uint64_t)-1;
#else
        return (uint64_t)-1;
#endif
    }
    case SYS_AMD_PSP_MAILBOX_READ: {
#if defined(__x86_64__)
        if (!t || a1 >= CAP_TABLE_SIZE || a2 > UINT32_MAX || !a3)
            return (uint64_t)-1;
        uint32_t value = 0;
        if (device_amd_navi31_psp_mailbox_read(
                t, (int)a1, (uint32_t)a2, &value) != 0)
            return (uint64_t)-1;
        return copy_to_user(t, a3, &value, sizeof(value)) == 0
            ? 0 : (uint64_t)-1;
#else
        return (uint64_t)-1;
#endif
    }
    case SYS_AMD_GART_GEOMETRY: {
#if defined(__x86_64__)
        if (!t || a1 >= CAP_TABLE_SIZE || a2 >= CAP_TABLE_SIZE || !a5 ||
            a6 < sizeof(kernel_amd_gart_geometry_v1_t))
            return (uint64_t)-1;
        kernel_amd_gart_geometry_v1_t query = {0};
        if (device_amd_gart_geometry_query(
                t, (int)a1, (int)a2, a3, a4, &query) != 0)
            return (uint64_t)-1;
        return copy_to_user(t, a5, &query, sizeof(query)) == 0
            ? sizeof(query) : (uint64_t)-1;
#else
        return (uint64_t)-1;
#endif
    }
    case SYS_AMD_IP_DISCOVERY_TMR_READ: {
#if defined(__x86_64__)
        if (!t || a1 >= CAP_TABLE_SIZE || a2 >= CAP_TABLE_SIZE || !a5 ||
            a6 < sizeof(kernel_amd_ip_discovery_tmr_v1_t))
            return (uint64_t)-1;
        kernel_amd_ip_discovery_tmr_v1_t *snapshot =
            kmalloc(sizeof(*snapshot));
        if (!snapshot) return (uint64_t)-1;
        int read_rc = device_amd_navi31_ip_discovery_tmr_read(
            t, (int)a1, (int)a2, a3, a4, snapshot);
        if (read_rc != 0) {
            kfree(snapshot);
            return (uint64_t)-1;
        }
        const uint64_t copied =
            snapshot->status == KERNEL_AMD_IP_DISCOVERY_TMR_RETRY
                ? KERNEL_AMD_IP_DISCOVERY_TMR_HEADER_SIZE
                : sizeof(*snapshot);
        const int copy_rc = copy_to_user(t, a5, snapshot, copied);
        kfree(snapshot);
        return copy_rc == 0 ? copied : (uint64_t)-1;
#else
        return (uint64_t)-1;
#endif
    }
    case SYS_DEVICE_SEC2_UCODE_FUSE_VERSION: {
#if defined(__x86_64__)
        if (!t || a1 >= CAP_TABLE_SIZE || a2 > UINT32_MAX || !a3)
            return (uint64_t)-1;
        uint32_t version = 0;
        if (device_sec2_ucode_fuse_version_read(
                t, (int)a1, (uint32_t)a2, &version) != 0)
            return (uint64_t)-1;
        return copy_to_user(t, a3, &version, sizeof(version)) == 0
            ? 0 : (uint64_t)-1;
#else
        return (uint64_t)-1;
#endif
    }
    case SYS_DEVICE_NVIDIA_WPR_HW_STATE: {
#if defined(__x86_64__)
        if (!t || a1 >= CAP_TABLE_SIZE || !a2 ||
            a3 < sizeof(kernel_nvidia_wpr_hw_state_v1_t))
            return (uint64_t)-1;
        kernel_nvidia_wpr_hw_state_v1_t state = {0};
        if (device_nvidia_wpr_hw_state_read(t, (int)a1, &state) != 0)
            return (uint64_t)-1;
        return copy_to_user(t, a2, &state, sizeof(state)) == 0
            ? sizeof(state) : (uint64_t)-1;
#else
        return (uint64_t)-1;
#endif
    }
    case SYS_BLOCK_REGISTER_MEMOBJ: {
        if (!t || a1 >= CAP_TABLE_SIZE || a2 >= CAP_TABLE_SIZE ||
            a3 > UINT32_MAX)
            return (uint64_t)-1;
        sched_lock();
        block_snapshot_authority_t *authority = cap_resolve_rights(
            t, (int)a1, OBJ_BLOCK_SNAPSHOT, CAP_WRITE);
        uint32_t device_id = authority ? authority->device_id : UINT32_MAX;
        sched_unlock();
        if (device_id == UINT32_MAX) return (uint64_t)-1;
        return (uint64_t)block_device_register_memobj_snapshot(
            t, (int)a2, device_id, (uint32_t)a3, a4);
    }
    case SYS_BLOCK_REGISTER_ENDPOINT:
        if (!t || a1 >= CAP_TABLE_SIZE || a2 >= CAP_TABLE_SIZE ||
            a3 > UINT32_MAX)
            return (uint64_t)-1;
        return (uint64_t)block_device_register_endpoint(
            t, (int)a1, (int)a2, (uint32_t)a3, a4);
    case SYS_NETDEV_REGISTER_ENDPOINT:
        if (!t || a1 >= CAP_TABLE_SIZE || a2 >= CAP_TABLE_SIZE || !a3)
            return (uint64_t)-1;
        {
            uint8_t mac[6];
            if (copy_from_user(t, a3, mac, sizeof(mac)) != 0)
                return (uint64_t)-14;
            return (uint64_t)(int64_t)netdev_endpoint_register(
                t, (int)a1, (int)a2, -1, 0U, mac);
        }
    case SYS_NETDEV_UNREGISTER_ENDPOINT:
        if (!t || a1 >= CAP_TABLE_SIZE) return (uint64_t)-1;
        return (uint64_t)netdev_endpoint_unregister(t, (int)a1);
    case SYS_NETDEV_TX_DEQUEUE:
        if (!t || a1 >= CAP_TABLE_SIZE || a2 >= CAP_TABLE_SIZE ||
            a4 > UINT32_MAX)
            return (uint64_t)-1;
        return (uint64_t)(int64_t)netdev_endpoint_tx_dequeue(
            t, (int)a1, (int)a2, a3, (uint32_t)a4, a5,
            copy_to_user_sched_locked);
    case SYS_NETDEV_TX_ACK:
        if (!t || a1 >= CAP_TABLE_SIZE || a2 >= CAP_TABLE_SIZE || !a3)
            return (uint64_t)-1;
        return (uint64_t)(int64_t)netdev_endpoint_tx_ack(
            t, (int)a1, (int)a2, a3);
    case SYS_NETDEV_RX_SUBMIT:
        if (!t || a1 >= CAP_TABLE_SIZE || a2 >= CAP_TABLE_SIZE ||
            a4 > UINT32_MAX)
            return (uint64_t)-1;
        return (uint64_t)(int64_t)netdev_endpoint_rx_submit(
            t, (int)a1, (int)a2, a3, (uint32_t)a4, copy_from_user);
    case SYS_NETDEV_SET_LINK_STATE:
        if (!t || a1 >= CAP_TABLE_SIZE || a2 >= CAP_TABLE_SIZE || a3 > 1U)
            return (uint64_t)-1;
        return (uint64_t)(int64_t)netdev_endpoint_set_link_state(
            t, (int)a1, (int)a2, (uint32_t)a3);
    case SYS_NETDEV_REGISTER_ENDPOINT_V2:
        if (!t || a1 >= CAP_TABLE_SIZE || a2 >= CAP_TABLE_SIZE ||
            a3 >= CAP_TABLE_SIZE || !a4 || !a5)
            return (uint64_t)-1;
        {
            uint8_t mac[6];
            if (copy_from_user(t, a5, mac, sizeof(mac)) != 0)
                return (uint64_t)-14;
            return (uint64_t)(int64_t)netdev_endpoint_register(
                t, (int)a1, (int)a2, (int)a3, a4, mac);
        }
    case SYS_MMIO_MAP: {
        if (a1 >= CAP_TABLE_SIZE || a5 > MMIO_MAP_WRITE)
            return (uint64_t)-1;
        uint8_t required = CAP_READ |
            ((a5 & MMIO_MAP_WRITE) ? CAP_WRITE : 0);
        sched_lock();
        void *object = cap_resolve_rights(t, (int)a1, OBJ_MMIO, required);
        int rc = object ? mmio_map_into(t, object, &t->caps[(int)a1], a2,
                                        a3, a4,
                                        (a5 & MMIO_MAP_WRITE) != 0) : -1;
        sched_unlock();
        return (uint64_t)rc;
    }
    case SYS_MMIO_UNMAP: {
        if (a1 >= CAP_TABLE_SIZE) return (uint64_t)-1;
        sched_lock();
        void *object = cap_resolve_rights(t, (int)a1, OBJ_MMIO, CAP_READ);
        int rc = object ? mmio_unmap_from(t, object, &t->caps[(int)a1], a2)
                        : -1;
        sched_unlock();
        return (uint64_t)rc;
    }
    case SYS_IRQ_BIND:
        if (a1 >= CAP_TABLE_SIZE || a2 >= CAP_TABLE_SIZE)
            return (uint64_t)-1;
        return (uint64_t)irq_bind(t, (int)a1, (int)a2);
    case SYS_IRQ_MSI:
#if defined(__x86_64__)
        if (a1 >= CAP_TABLE_SIZE || a2 > OS_IRQ_MSI_MODE_MSIX)
            return (uint64_t)-1;
        return (uint64_t)irq_msi_cap_install_for_device(
            t, (int)a1, CAP_READ | CAP_WRITE, (uint32_t)a2);
#else
        return (uint64_t)-1;
#endif
    case SYS_DMA_MAP:
        if (a1 >= CAP_TABLE_SIZE || a2 >= CAP_TABLE_SIZE ||
            a6 > UINT8_MAX) return (uint64_t)-1;
        return (uint64_t)device_dma_map(t, (int)a1, (int)a2, a3, a4, a5,
                                        (uint8_t)a6);
    case SYS_DMA_MAP_AUTO:
        if (a1 >= CAP_TABLE_SIZE || a2 >= CAP_TABLE_SIZE ||
            a5 > UINT8_MAX || a6 > UINT8_MAX) return UINT64_MAX;
        return device_dma_map_auto(t, (int)a1, (int)a2, a3, a4,
                                   (uint8_t)a5, (uint8_t)a6);
    case SYS_DMA_MAP_AUTO_ALIGNED: {
        uint8_t address_bits = (uint8_t)(a6 & 0xFFU);
        uint8_t alignment_log2 = (uint8_t)((a6 >> 8) & 0xFU);
        uint64_t alignment_pages = 1ULL << alignment_log2;
        if (a1 >= CAP_TABLE_SIZE || a2 >= CAP_TABLE_SIZE ||
            a5 > UINT8_MAX || (a6 >> 12) != 0 ||
            address_bits < 32U || address_bits > 48U ||
            alignment_log2 > 9U)
            return UINT64_MAX;
        return device_dma_map_auto_aligned(
            t, (int)a1, (int)a2, a3, a4, (uint8_t)a5, address_bits,
            alignment_pages);
    }
    case SYS_DMA_UNMAP:
        if (a1 >= CAP_TABLE_SIZE) return (uint64_t)-1;
        return (uint64_t)device_dma_unmap(t, (int)a1, a2, a3);
    case SYS_DMA_SYNC:
        if (a1 >= CAP_TABLE_SIZE || a5 > 1U) return (uint64_t)-1;
        return (uint64_t)device_dma_sync(
            t, (int)a1, a2, a3, a4, (int)a5);
    case SYS_DEVICE_BUS_MASTER:
        if (a1 >= CAP_TABLE_SIZE || a2 > 1) return (uint64_t)-1;
        return (uint64_t)device_set_bus_master(t, (int)a1, (int)a2);
    case SYS_DRIVER_ENUM: {
        if (a1 >= CAP_TABLE_SIZE || a2 > UINT32_MAX || !a3)
            return (uint64_t)-1;
        struct os_driver_manager_entry_info entry = {0};
#if defined(__x86_64__)
        int rc = driver_manager_query(t, (int)a1, (uint32_t)a2, &entry);
#elif defined(__aarch64__)
        int rc = driver_manager_query_aarch64(
            t, (int)a1, (uint32_t)a2, &entry);
#endif
        if (rc != 0) return (uint64_t)(int64_t)rc;
        return copy_to_user(t, a3, &entry, sizeof(entry)) == 0
                   ? 0 : (uint64_t)-1;
    }
#if defined(__x86_64__)
    case SYS_DRIVER_START:
        if (a1 >= CAP_TABLE_SIZE)
            return (uint64_t)-1;
        return (uint64_t)driver_manager_start_authorized(t, (int)a1, a2);
    case SYS_DRIVER_RESTART:
        if (a1 >= CAP_TABLE_SIZE) return (uint64_t)-1;
        return (uint64_t)driver_manager_restart(t, (int)a1, a2);
    case SYS_DRIVER_RESTART_IRQ:
        if (a1 >= CAP_TABLE_SIZE || a2 > UINT32_MAX)
            return (uint64_t)-1;
        return (uint64_t)driver_manager_restart_irq(t, (int)a1,
                                                     (uint32_t)a2);
    case SYS_DRIVER_STOP:
        if (a1 >= CAP_TABLE_SIZE)
            return (uint64_t)-1;
        return (uint64_t)driver_manager_request_stop(t, (int)a1, a2);
#elif defined(__aarch64__)
    case SYS_DRIVER_START:
        if (a1 >= CAP_TABLE_SIZE || !a2)
            return (uint64_t)-1;
        return (uint64_t)driver_manager_start_manifest_aarch64(
            t, (int)a1, a2);
    case SYS_DRIVER_STOP:
        if (a1 >= CAP_TABLE_SIZE || !a2)
            return (uint64_t)-1;
        return (uint64_t)driver_manager_request_stop_aarch64(
            t, (int)a1, a2);
    case SYS_DRIVER_RESTART_IRQ:
        if (a1 >= CAP_TABLE_SIZE || a2 > UINT32_MAX)
            return (uint64_t)-1;
        return (uint64_t)driver_manager_restart_irq_aarch64(
            t, (int)a1, (uint32_t)a2);
#endif
    case SYS_IRQ_ACK:
        if (a1 >= CAP_TABLE_SIZE) return (uint64_t)-1;
        return (uint64_t)irq_ack(t, (int)a1);
    case SYS_IRQ_UNBIND:
        if (a1 >= CAP_TABLE_SIZE) return (uint64_t)-1;
        return (uint64_t)irq_unbind(t, (int)a1);
    default:
        {
            uint64_t flags = spin_lock_irqsave(&user_log_lock);
            if (user_log_admit_locked(t, apic_ticks()))
                kprintf("syscall: unknown number %lu from %s\n", num,
                        t->name);
            spin_unlock_irqrestore(&user_log_lock, flags);
        }
        return (uint64_t)-1;
    }
}

uint64_t syscall_dispatch_x86_64(uint64_t num, uint64_t a1, uint64_t a2,
                                 uint64_t a3, uint64_t a4, uint64_t a5,
                                 uint64_t a6,
                                 struct thread_x86_64_syscall_frame *saved_regs) {
#if defined(__x86_64__)
    thread_t *thread = sched_current();
    if (thread && thread->syscall_personality == THREAD_SYSCALL_LINUX_X86_64) {
        thread->debug_syscall_number = (uint32_t)num;
        thread->debug_in_syscall = 1;
        thread->debug_syscall_tick = apic_ticks();
        int dispatch_without_process_lock = num == OS_LINUX_SYS_SESSION_CREDENTIAL ||
            num == OS_LINUX_SYS_USER_ACCOUNT ||
            num == OS_LINUX_SYS_SYSTEM_BOOT ||
            num == OS_LINUX_SYS_SYSTEM_POWER ||
            num == LINUX_X86_64_SYS_PRCTL ||
            /* modify_ldt serializes its per-mm LDT allocation/update with
             * linux_process->lock itself. */
            num == LINUX_X86_64_SYS_MODIFY_LDT ||
            num == LINUX_X86_64_SYS_SCHED_YIELD ||
            num == LINUX_X86_64_SYS_IOCTL ||
            /* These operations can wait for a sibling's VM or VFS work. */
            num == LINUX_X86_64_SYS_OPEN || num == LINUX_X86_64_SYS_OPENAT ||
            /* Access checks can wait for the VFS serializer while resolving
             * relative paths and must leave the process spinlock available. */
            num == LINUX_X86_64_SYS_ACCESS ||
            num == LINUX_X86_64_SYS_FACCESSAT || num == LINUX_X86_64_SYS_FACCESSAT2 ||
            num == LINUX_X86_64_SYS_READLINK || num == LINUX_X86_64_SYS_READLINKAT ||
            num == LINUX_X86_64_SYS_SYMLINK || num == LINUX_X86_64_SYS_SYMLINKAT ||
            num == LINUX_X86_64_SYS_STAT || num == LINUX_X86_64_SYS_STATFS ||
            /* These operations can wait for VFS or socket work. Their
             * descriptor snapshots and updates take the process lock locally. */
            num == LINUX_X86_64_SYS_FCHDIR || num == LINUX_X86_64_SYS_FSTATFS ||
            num == LINUX_X86_64_SYS_MEMFD_CREATE || num == LINUX_X86_64_SYS_DUP ||
            num == LINUX_X86_64_SYS_DUP2 || num == LINUX_X86_64_SYS_DUP3 ||
            num == LINUX_X86_64_SYS_FCNTL || num == LINUX_X86_64_SYS_CLOSE ||
            num == LINUX_X86_64_SYS_CLOSE_RANGE || num == LINUX_X86_64_SYS_FSYNC ||
            num == LINUX_X86_64_SYS_FDATASYNC || num == LINUX_X86_64_SYS_FTRUNCATE ||
            num == LINUX_X86_64_SYS_LSEEK || num == LINUX_X86_64_SYS_PREAD64 ||
            num == LINUX_X86_64_SYS_PWRITE64 ||
            num == LINUX_X86_64_SYS_STATX || num == LINUX_X86_64_SYS_NEWFSTATAT ||
            num == LINUX_X86_64_SYS_FSTAT || num == LINUX_X86_64_SYS_GETDENTS64 ||
            num == LINUX_X86_64_SYS_CHMOD || num == LINUX_X86_64_SYS_FCHMODAT ||
            num == LINUX_X86_64_SYS_GETCWD || num == LINUX_X86_64_SYS_CHDIR ||
            num == LINUX_X86_64_SYS_MKDIR || num == LINUX_X86_64_SYS_MKDIRAT ||
            num == LINUX_X86_64_SYS_UNLINK || num == LINUX_X86_64_SYS_RMDIR ||
            num == LINUX_X86_64_SYS_UNLINKAT || num == LINUX_X86_64_SYS_RENAME ||
            num == LINUX_X86_64_SYS_RENAMEAT || num == LINUX_X86_64_SYS_RENAMEAT2 ||
            num == LINUX_X86_64_SYS_TRUNCATE ||
            num == LINUX_X86_64_SYS_BRK || num == LINUX_X86_64_SYS_MUNMAP ||
            num == LINUX_X86_64_SYS_MREMAP || num == LINUX_X86_64_SYS_MPROTECT ||
            num == LINUX_X86_64_SYS_MADVISE ||
            num == LINUX_X86_64_SYS_MLOCK || num == LINUX_X86_64_SYS_MUNLOCK ||
            (num == LINUX_X86_64_SYS_FCNTL &&
             (a2 == LINUX_F_ADD_SEALS || a2 == LINUX_F_GET_SEALS)) ||
            num == LINUX_X86_64_SYS_FALLOCATE ||
            num == LINUX_X86_64_SYS_MSYNC ||
            num == LINUX_X86_64_SYS_SCHED_GETAFFINITY ||
            num == LINUX_X86_64_SYS_SCHED_SETAFFINITY ||
            num == LINUX_X86_64_SYS_NANOSLEEP ||
            num == LINUX_X86_64_SYS_POLL ||
            num == LINUX_X86_64_SYS_PPOLL ||
            num == LINUX_X86_64_SYS_EPOLL_CREATE1 ||
            num == LINUX_X86_64_SYS_EPOLL_CTL ||
            num == LINUX_X86_64_SYS_EPOLL_PWAIT ||
            num == LINUX_X86_64_SYS_KILL ||
            num == LINUX_X86_64_SYS_TGKILL ||
            num == LINUX_X86_64_SYS_RT_SIGPROCMASK ||
            num == LINUX_X86_64_SYS_RT_SIGTIMEDWAIT ||
            num == LINUX_X86_64_SYS_EVENTFD2 ||
            /* signalfd4 installs its descriptor under the process lock. */
            num == LINUX_X86_64_SYS_SIGNALFD4 ||
            num == LINUX_X86_64_SYS_TIMERFD_CREATE ||
            num == LINUX_X86_64_SYS_TIMERFD_SETTIME ||
            num == LINUX_X86_64_SYS_TIMERFD_GETTIME ||
            num == LINUX_X86_64_SYS_PSELECT6 ||
            num == LINUX_X86_64_SYS_CLOCK_NANOSLEEP ||
            num == LINUX_X86_64_SYS_EXIT ||
            num == LINUX_X86_64_SYS_EXIT_GROUP ||
            num == LINUX_X86_64_SYS_SOCKET ||
            num == LINUX_X86_64_SYS_SOCKETPAIR ||
            num == LINUX_X86_64_SYS_PIPE ||
            num == LINUX_X86_64_SYS_PIPE2 ||
            num == LINUX_X86_64_SYS_CONNECT ||
            num == LINUX_X86_64_SYS_BIND ||
            num == LINUX_X86_64_SYS_LISTEN ||
            num == LINUX_X86_64_SYS_SHUTDOWN ||
            num == LINUX_X86_64_SYS_GETSOCKNAME ||
            num == LINUX_X86_64_SYS_GETPEERNAME ||
            num == LINUX_X86_64_SYS_GETSOCKOPT ||
            num == LINUX_X86_64_SYS_SETSOCKOPT ||
            num == LINUX_X86_64_SYS_READV ||
            num == LINUX_X86_64_SYS_WRITEV ||
            /* User framebuffer presentation copies rows while validating the
             * process address space; do not hold the outer process lock. */
            num == OS_LINUX_SYS_DISPLAY_PRESENT ||
            num == OS_LINUX_SYS_DISPLAY_PRESENT_RECT ||
            /* mmap retains file descriptors under linux_process->lock and
             * serializes VM changes with mmap_lock itself. Holding the outer
             * process lock here would recursively deadlock file mappings. */
            num == LINUX_X86_64_SYS_MMAP ||
            num == LINUX_X86_64_SYS_ACCEPT ||
            num == LINUX_X86_64_SYS_ACCEPT4 ||
            num == LINUX_X86_64_SYS_SENDTO ||
            num == LINUX_X86_64_SYS_RECVFROM ||
            num == LINUX_X86_64_SYS_SENDMSG ||
            num == LINUX_X86_64_SYS_RECVMSG ||
            num == LINUX_X86_64_SYS_READ ||
            num == LINUX_X86_64_SYS_WRITE ||
            /* wait4 blocks until a child changes state and must not hold the
             * process lock across the sleep. */
            num == LINUX_X86_64_SYS_WAIT4 ||
            /* A fork clone builds a separate process/address space and takes
             * the parent's descriptor lock itself; CLONE_THREAD keeps the
             * outer process lock so thread-only clone behavior is unchanged. */
            (num == LINUX_X86_64_SYS_CLONE &&
             (a1 & LINUX_X86_64_CLONE_THREAD) == 0) ||
            /* clone3 may block the parent for CLONE_VFORK and must parse its
             * flags from user memory; its CLONE_THREAD branch takes the
             * parent process lock explicitly. */
            num == LINUX_X86_64_SYS_CLONE3 ||
            num == LINUX_X86_64_SYS_FORK ||
            num == LINUX_X86_64_SYS_VFORK ||
            /* These syscalls take sched_lock internally and release it with
             * sched_unlock(), which intentionally enables interrupts. The
             * syscall wrapper holds linux_process->lock with interrupts
             * disabled; if a timer preempts the thread after sched_unlock()
             * enables interrupts, the thread becomes READY while still owning
             * the process lock and siblings spin forever on that lock with
             * interrupts disabled. None of these syscalls need the outer
             * process lock, so keep that lock out of their sched_lock window.
             * FUTEX covers every command, including FUTEX_WAKE/WAKE_BITSET,
             * not just the blocking WAIT variants. */
            num == LINUX_X86_64_SYS_FUTEX ||
            num == LINUX_X86_64_SYS_CLOCK_GETTIME ||
            num == LINUX_X86_64_SYS_CLOCK_GETRES ||
            num == LINUX_X86_64_SYS_SET_TID_ADDRESS ||
            num == LINUX_X86_64_SYS_GET_ROBUST_LIST;
        if (dispatch_without_process_lock) {
            uint64_t result = linux_x86_64_syscall_dispatch(
                thread, num, a1, a2, a3, a4, a5, a6, saved_regs);
            linux_retry_exec_reap(thread);
            linux_x86_64_signal_complete_syscall(thread, num, saved_regs,
                                                 result);
            thread->debug_in_syscall = 0;
            return result;
        }
        thread_linux_process_t *locked_process = thread->linux_process;
        uint64_t lock_flags = spin_lock_irqsave(&locked_process->lock);
        uint64_t result = linux_x86_64_syscall_dispatch(
            thread, num, a1, a2, a3, a4, a5, a6, saved_regs);
        spin_unlock_irqrestore(&locked_process->lock, lock_flags);
        linux_retry_exec_reap(thread);
        linux_x86_64_signal_complete_syscall(thread, num, saved_regs, result);
        thread->debug_in_syscall = 0;
        return result;
    }
#else
    (void)saved_regs;
#endif
#if defined(__x86_64__)
    uint64_t result = syscall_dispatch(num, a1, a2, a3, a4, a5, a6);
    return result;
#else
    return syscall_dispatch(num, a1, a2, a3, a4, a5, a6);
#endif
}
