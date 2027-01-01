#ifndef KERNEL_ABI_LINUX_X86_64_H
#define KERNEL_ABI_LINUX_X86_64_H

#include <stddef.h>
#include <stdint.h>
#include "linux_statx.h"

/* Linux x86-64 syscall numbers implemented by the initial native persona.
 * These are deliberately separate from the kernel's capability ABI. */
enum {
    LINUX_X86_64_SYS_READ = 0,
    LINUX_X86_64_SYS_WRITE = 1,
    LINUX_X86_64_SYS_IOCTL = 16,
    LINUX_X86_64_SYS_MLOCK = 149,
    LINUX_X86_64_SYS_MUNLOCK = 150,
    LINUX_X86_64_SYS_MODIFY_LDT = 154,
    LINUX_X86_64_SYS_POLL = 7,
    LINUX_X86_64_SYS_PPOLL = 271,
    LINUX_X86_64_SYS_EPOLL_PWAIT = 281,
    LINUX_X86_64_SYS_EPOLL_CTL = 233,
    LINUX_X86_64_SYS_EPOLL_CREATE1 = 291,
    LINUX_X86_64_SYS_EVENTFD2 = 290,
    LINUX_X86_64_SYS_SIGNALFD4 = 289,
    LINUX_X86_64_SYS_PIPE2 = 293,
    LINUX_X86_64_SYS_TIMERFD_CREATE = 283,
    LINUX_X86_64_SYS_TIMERFD_SETTIME = 286,
    LINUX_X86_64_SYS_TIMERFD_GETTIME = 287,
    LINUX_X86_64_SYS_PSELECT6 = 270,
    LINUX_X86_64_SYS_STATX = 332,
    LINUX_X86_64_SYS_PREAD64 = 17,
    LINUX_X86_64_SYS_PWRITE64 = 18,
    LINUX_X86_64_SYS_READV = 19,
    LINUX_X86_64_SYS_WRITEV = 20,
    LINUX_X86_64_SYS_OPEN = 2,
    LINUX_X86_64_SYS_CLOSE = 3,
    LINUX_X86_64_SYS_SYMLINK = 88,
    LINUX_X86_64_SYS_SYMLINKAT = 266,
    LINUX_X86_64_SYS_READLINK = 89,
    LINUX_X86_64_SYS_READLINKAT = 267,
    LINUX_X86_64_SYS_CLOSE_RANGE = 436,
    LINUX_X86_64_SYS_DUP = 32,
    LINUX_X86_64_SYS_DUP2 = 33,
    LINUX_X86_64_SYS_DUP3 = 292,
    LINUX_X86_64_SYS_FSYNC = 74,
    LINUX_X86_64_SYS_FDATASYNC = 75,
    LINUX_X86_64_SYS_FTRUNCATE = 77,
    LINUX_X86_64_SYS_TRUNCATE = 76,
    LINUX_X86_64_SYS_FCNTL = 72,
    LINUX_X86_64_SYS_FLOCK = 73,
    LINUX_X86_64_SYS_STAT = 4,
    LINUX_X86_64_SYS_FSTAT = 5,
    LINUX_X86_64_SYS_GETDENTS64 = 217,
    LINUX_X86_64_SYS_RENAME = 82,
    LINUX_X86_64_SYS_MKDIR = 83,
    LINUX_X86_64_SYS_RMDIR = 84,
    LINUX_X86_64_SYS_UNLINK = 87,
    LINUX_X86_64_SYS_GETCWD = 79,
    LINUX_X86_64_SYS_CHDIR = 80,
    LINUX_X86_64_SYS_FCHDIR = 81,
    LINUX_X86_64_SYS_ACCESS = 21,
    LINUX_X86_64_SYS_PIPE = 22,
    LINUX_X86_64_SYS_FACCESSAT = 269,
    LINUX_X86_64_SYS_FACCESSAT2 = 439,
    LINUX_X86_64_SYS_LSEEK = 8,
    LINUX_X86_64_SYS_BRK = 12,
    LINUX_X86_64_SYS_NANOSLEEP = 35,
    LINUX_X86_64_SYS_MMAP = 9,
    LINUX_X86_64_SYS_MPROTECT = 10,
    LINUX_X86_64_SYS_MUNMAP = 11,
    LINUX_X86_64_SYS_MSYNC = 26,
    LINUX_X86_64_SYS_MADVISE = 28,
    LINUX_X86_64_SYS_MREMAP = 25,
    LINUX_X86_64_SYS_SCHED_YIELD = 24,
    LINUX_X86_64_SYS_SCHED_SETAFFINITY = 203,
    LINUX_X86_64_SYS_SCHED_GETAFFINITY = 204,
    LINUX_X86_64_SYS_GETPID = 39,
    LINUX_X86_64_SYS_GETPPID = 110,
    LINUX_X86_64_SYS_SYSINFO = 99,
    LINUX_X86_64_SYS_GETRLIMIT = 97,
    LINUX_X86_64_SYS_GETTIMEOFDAY = 96,
    LINUX_X86_64_SYS_STATFS = 137,
    LINUX_X86_64_SYS_FSTATFS = 138,
    LINUX_X86_64_SYS_PRLIMIT64 = 302,
    LINUX_X86_64_SYS_UNAME = 63,
    LINUX_X86_64_SYS_CLOCK_GETTIME = 228,
    LINUX_X86_64_SYS_CLOCK_GETRES = 229,
    LINUX_X86_64_SYS_CLOCK_NANOSLEEP = 230,
    LINUX_X86_64_SYS_EXIT = 60,
    LINUX_X86_64_SYS_WAIT4 = 61,
    LINUX_X86_64_SYS_WAITID = 247,
    LINUX_X86_64_SYS_EXECVE = 59,
    LINUX_X86_64_SYS_GETTID = 186,
    LINUX_X86_64_SYS_FUTEX = 202,
    LINUX_X86_64_SYS_GETRANDOM = 318,
    LINUX_X86_64_SYS_SET_ROBUST_LIST = 273,
    LINUX_X86_64_SYS_GET_ROBUST_LIST = 274,
    LINUX_X86_64_SYS_GETCPU = 309,
    LINUX_X86_64_SYS_SET_TID_ADDRESS = 218,
    LINUX_X86_64_SYS_RT_SIGACTION = 13,
    LINUX_X86_64_SYS_RT_SIGPROCMASK = 14,
    LINUX_X86_64_SYS_RT_SIGRETURN = 15,
    LINUX_X86_64_SYS_RT_SIGTIMEDWAIT = 128,
    LINUX_X86_64_SYS_KILL = 62,
    LINUX_X86_64_SYS_TGKILL = 234,
    LINUX_X86_64_SYS_SIGALTSTACK = 131,
    LINUX_X86_64_SYS_PRCTL = 157,
    LINUX_X86_64_SYS_ARCH_PRCTL = 158,
    LINUX_X86_64_SYS_OPENAT = 257,
    LINUX_X86_64_SYS_MKDIRAT = 258,
    LINUX_X86_64_SYS_NEWFSTATAT = 262,
    LINUX_X86_64_SYS_UNLINKAT = 263,
    LINUX_X86_64_SYS_CHMOD = 90,
    LINUX_X86_64_SYS_FCHMOD = 91,
    LINUX_X86_64_SYS_RENAMEAT = 264,
    LINUX_X86_64_SYS_FCHMODAT = 268,
    LINUX_X86_64_SYS_RENAMEAT2 = 316,
    LINUX_X86_64_SYS_EXIT_GROUP = 231,
    LINUX_X86_64_SYS_GETUID = 102,
    LINUX_X86_64_SYS_GETGID = 104,
    LINUX_X86_64_SYS_GETEUID = 107,
    LINUX_X86_64_SYS_GETEGID = 108,
    LINUX_X86_64_SYS_CLONE = 56,
    LINUX_X86_64_SYS_FORK = 57,
    LINUX_X86_64_SYS_VFORK = 58,
    LINUX_X86_64_SYS_CLONE3 = 435,
    LINUX_X86_64_SYS_SOCKET = 41,
    LINUX_X86_64_SYS_SOCKETPAIR = 53,
    LINUX_X86_64_SYS_CONNECT = 42,
    LINUX_X86_64_SYS_ACCEPT = 43,
    LINUX_X86_64_SYS_SENDTO = 44,
    LINUX_X86_64_SYS_RECVFROM = 45,
    LINUX_X86_64_SYS_SHUTDOWN = 48,
    LINUX_X86_64_SYS_BIND = 49,
    LINUX_X86_64_SYS_LISTEN = 50,
    LINUX_X86_64_SYS_GETSOCKNAME = 51,
    LINUX_X86_64_SYS_GETPEERNAME = 52,
    LINUX_X86_64_SYS_GETSOCKOPT = 55,
    LINUX_X86_64_SYS_SETSOCKOPT = 54,
    LINUX_X86_64_SYS_ACCEPT4 = 288,
    LINUX_X86_64_SYS_SENDMSG = 46,
    LINUX_X86_64_SYS_RECVMSG = 47,
    LINUX_X86_64_SYS_MEMFD_CREATE = 319,
    LINUX_X86_64_SYS_FALLOCATE = 285,
};

enum {
    LINUX_X86_64_MADV_NORMAL = 0,
    LINUX_X86_64_MADV_RANDOM = 1,
    LINUX_X86_64_MADV_SEQUENTIAL = 2,
    LINUX_X86_64_MADV_WILLNEED = 3,
    LINUX_X86_64_MADV_DONTNEED = 4,
};

enum {
    LINUX_X86_64_MS_ASYNC = 1,
    LINUX_X86_64_MS_INVALIDATE = 2,
    LINUX_X86_64_MS_SYNC = 4,
};

/* Linux x86-64 msghdr and iovec layouts used by sendmsg/recvmsg. */
typedef struct {
    uint64_t base;
    uint64_t length;
} linux_x86_64_iovec_t;

typedef struct {
    uint64_t name;
    uint32_t name_length;
    uint32_t pad0;
    uint64_t iov;
    uint64_t iov_length;
    uint64_t control;
    uint64_t control_length;
    int32_t flags;
    uint32_t pad1;
} linux_x86_64_msghdr_t;

_Static_assert(sizeof(linux_x86_64_iovec_t) == 16,
               "Linux x86-64 iovec layout must be 16 bytes");
_Static_assert(sizeof(linux_x86_64_msghdr_t) == 56,
               "Linux x86-64 msghdr layout must be 56 bytes");

enum {
    LINUX_X86_64_CLONE_VM = 0x00000100,
    LINUX_X86_64_CLONE_FS = 0x00000200,
    LINUX_X86_64_CLONE_FILES = 0x00000400,
    LINUX_X86_64_CLONE_SIGHAND = 0x00000800,
    LINUX_X86_64_CLONE_VFORK = 0x00004000,
    LINUX_X86_64_CLONE_THREAD = 0x00010000,
    LINUX_X86_64_CLONE_SYSVSEM = 0x00040000,
    LINUX_X86_64_CLONE_SETTLS = 0x00080000,
    LINUX_X86_64_CLONE_PARENT_SETTID = 0x00100000,
    LINUX_X86_64_CLONE_CHILD_CLEARTID = 0x00200000,
    LINUX_X86_64_CLONE_CHILD_SETTID = 0x01000000,
    LINUX_X86_64_CLONE_PIDFD = 0x00001000,
    LINUX_X86_64_CLONE_PARENT = 0x00008000,
    LINUX_X86_64_CLONE_CLEAR_SIGHAND = 0x100000000ULL,
    LINUX_X86_64_CLONE_INTO_CGROUP = 0x200000000ULL,
};

enum {
    LINUX_X86_64_ARCH_SET_GS = 0x1001,
    LINUX_X86_64_ARCH_SET_FS = 0x1002,
    LINUX_X86_64_ARCH_GET_FS = 0x1003,
    LINUX_X86_64_ARCH_GET_GS = 0x1004,
};

enum {
    LINUX_X86_64_AT_FDCWD = -100,
    LINUX_X86_64_O_WRONLY = 1,
    LINUX_X86_64_O_RDWR = 2,
    LINUX_X86_64_O_CREAT = 64,
    LINUX_X86_64_O_EXCL = 128,
    LINUX_X86_64_O_TRUNC = 512,
    LINUX_X86_64_O_APPEND = 1024,
    LINUX_X86_64_O_CLOEXEC = 0x80000,
    LINUX_X86_64_O_DIRECTORY = 0x10000,
    LINUX_X86_64_O_LARGEFILE = 0x8000,
    LINUX_X86_64_O_NONBLOCK = 0x800,
    LINUX_X86_64_O_NOFOLLOW = 0x20000,
    LINUX_X86_64_SOCK_CLOEXEC = 0x80000,
    LINUX_X86_64_SOCK_NONBLOCK = 0x800,
    LINUX_X86_64_SOCK_SEQPACKET = 5,
    LINUX_X86_64_SEEK_SET = 0,
    LINUX_X86_64_SEEK_CUR = 1,
    LINUX_X86_64_SEEK_END = 2,
    LINUX_X86_64_AT_SYMLINK_NOFOLLOW = 0x100,
    LINUX_X86_64_AT_EACCESS = 0x200,
    LINUX_X86_64_AT_NO_AUTOMOUNT = 0x800,
    LINUX_X86_64_AT_EMPTY_PATH = 0x1000,
    LINUX_X86_64_AT_STATX_SYNC_TYPE = 0x6000,
    LINUX_X86_64_AT_REMOVEDIR = 0x200,
    LINUX_X86_64_F_DUPFD = 0,
    LINUX_X86_64_F_GETFD = 1,
    LINUX_X86_64_F_SETFD = 2,
    LINUX_X86_64_F_GETFL = 3,
    LINUX_X86_64_F_SETFL = 4,
    LINUX_X86_64_F_DUPFD_CLOEXEC = 1030,
    LINUX_X86_64_FD_CLOEXEC = 1,
    LINUX_X86_64_LOCK_SH = 1,
    LINUX_X86_64_LOCK_EX = 2,
    LINUX_X86_64_LOCK_NB = 4,
    LINUX_X86_64_LOCK_UN = 8,
};

/* Linux x86-64 syscall ABI layout (144 bytes), independent of host libc. */
typedef struct {
    uint64_t st_dev;
    uint64_t st_ino;
    uint64_t st_nlink;
    uint32_t st_mode;
    uint32_t st_uid;
    uint32_t st_gid;
    int32_t __pad0;
    uint64_t st_rdev;
    int64_t st_size;
    int64_t st_blksize;
    int64_t st_blocks;
    int64_t st_atime;
    int64_t st_atime_nsec;
    int64_t st_mtime;
    int64_t st_mtime_nsec;
    int64_t st_ctime;
    int64_t st_ctime_nsec;
    int64_t __reserved[3];
} linux_x86_64_stat_t;

_Static_assert(sizeof(linux_x86_64_stat_t) == 144,
               "Linux x86-64 stat ABI layout must be 144 bytes");
_Static_assert(offsetof(linux_x86_64_stat_t, st_mode) == 24 &&
                   offsetof(linux_x86_64_stat_t, st_rdev) == 40 &&
                   offsetof(linux_x86_64_stat_t, st_size) == 48 &&
                   offsetof(linux_x86_64_stat_t, st_atime) == 72,
               "Linux x86-64 stat ABI field offsets changed");

enum {
    LINUX_X86_64_CLOCK_REALTIME = 0,
    LINUX_X86_64_CLOCK_MONOTONIC = 1,
    LINUX_X86_64_CLOCK_PROCESS_CPUTIME_ID = 2,
    LINUX_X86_64_CLOCK_THREAD_CPUTIME_ID = 3,
    LINUX_X86_64_CLOCK_MONOTONIC_RAW = 4,
    LINUX_X86_64_CLOCK_REALTIME_COARSE = 5,
    LINUX_X86_64_CLOCK_MONOTONIC_COARSE = 6,
    LINUX_X86_64_CLOCK_BOOTTIME = 7,
    LINUX_X86_64_CLOCK_BOOTTIME_COARSE = 10,
};

enum {
    LINUX_X86_64_PROT_READ = 1,
    LINUX_X86_64_PROT_WRITE = 2,
    LINUX_X86_64_PROT_EXEC = 4,
    LINUX_X86_64_MAP_SHARED = 1,
    LINUX_X86_64_MAP_PRIVATE = 2,
    LINUX_X86_64_MAP_FIXED = 0x10,
    LINUX_X86_64_MAP_ANONYMOUS = 0x20,
    LINUX_X86_64_MAP_DENYWRITE = 0x800,
    LINUX_X86_64_MAP_EXECUTABLE = 0x1000,
    LINUX_X86_64_MAP_NORESERVE = 0x4000,
    LINUX_X86_64_MAP_POPULATE = 0x8000,
    LINUX_X86_64_MAP_STACK = 0x20000,
    LINUX_X86_64_MAP_FIXED_NOREPLACE = 0x100000,
    LINUX_X86_64_MREMAP_MAYMOVE = 1,
};

typedef struct {
    int64_t tv_sec;
    int64_t tv_nsec;
} linux_x86_64_timespec_t;

typedef struct {
    char sysname[65];
    char nodename[65];
    char release[65];
    char version[65];
    char machine[65];
    char domainname[65];
} linux_x86_64_utsname_t;

_Static_assert(sizeof(linux_x86_64_utsname_t) == 390,
               "Linux x86-64 utsname ABI layout must be 390 bytes");

typedef struct {
    int64_t uptime;
    uint64_t loads[3];
    uint64_t totalram;
    uint64_t freeram;
    uint64_t sharedram;
    uint64_t bufferram;
    uint64_t totalswap;
    uint64_t freeswap;
    uint16_t procs;
    uint16_t pad;
    uint32_t alignment_padding;
    uint64_t totalhigh;
    uint64_t freehigh;
    uint32_t mem_unit;
    uint8_t reserved[4];
} linux_x86_64_sysinfo_t;

_Static_assert(sizeof(linux_x86_64_sysinfo_t) == 112 &&
                   offsetof(linux_x86_64_sysinfo_t, totalhigh) == 88 &&
                   offsetof(linux_x86_64_sysinfo_t, mem_unit) == 104,
               "Linux x86-64 sysinfo ABI layout changed");

typedef struct {
    uint64_t current;
    uint64_t maximum;
} linux_x86_64_rlimit_t;

_Static_assert(sizeof(linux_x86_64_rlimit_t) == 16,
               "Linux x86-64 rlimit ABI layout changed");

typedef struct __attribute__((packed)) {
    uint64_t d_ino;
    int64_t d_off;
    uint16_t d_reclen;
    uint8_t d_type;
    char d_name[1];
} linux_x86_64_dirent64_t;

_Static_assert(offsetof(linux_x86_64_dirent64_t, d_name) == 19,
               "Linux x86-64 dirent64 name offset changed");

#endif
