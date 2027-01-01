#ifndef KERNEL_ABI_LINUX_AARCH64_H
#define KERNEL_ABI_LINUX_AARCH64_H

#include "linux_statx.h"

/* Linux AArch64 64-bit iovec and msghdr syscall layouts. */
typedef struct {
    uint64_t base;
    uint64_t length;
} linux_aarch64_iovec_t;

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
} linux_aarch64_msghdr_t;

_Static_assert(sizeof(linux_aarch64_iovec_t) == 16,
               "Linux AArch64 iovec layout must be 16 bytes");
_Static_assert(sizeof(linux_aarch64_msghdr_t) == 56,
               "Linux AArch64 msghdr layout must be 56 bytes");

/* Linux AArch64 syscall numbers used by the initial native personality. */
enum {
    LINUX_AARCH64_SYS_WRITE = 64,
    LINUX_AARCH64_SYS_SET_ROBUST_LIST = 99,
    LINUX_AARCH64_SYS_GET_ROBUST_LIST = 100,
    LINUX_AARCH64_SYS_NANOSLEEP = 101,
    LINUX_AARCH64_SYS_GETCPU = 168,
    LINUX_AARCH64_SYS_GETTIMEOFDAY = 169,
    LINUX_AARCH64_SYS_MLOCK = 228,
    LINUX_AARCH64_SYS_MUNLOCK = 229,
    LINUX_AARCH64_SYS_CLOCK_GETTIME = 113,
    LINUX_AARCH64_SYS_CLOCK_GETRES = 114,
    LINUX_AARCH64_SYS_CLOCK_NANOSLEEP = 115,
    LINUX_AARCH64_SYS_SCHED_SETAFFINITY = 122,
    LINUX_AARCH64_SYS_SCHED_GETAFFINITY = 123,
    LINUX_AARCH64_SYS_SCHED_YIELD = 124,
    LINUX_AARCH64_SYS_UNAME = 160,
    LINUX_AARCH64_SYS_GETRLIMIT = 163,
    LINUX_AARCH64_SYS_PRCTL = 167,
    LINUX_AARCH64_SYS_PRLIMIT64 = 261,
    LINUX_AARCH64_SYS_WAIT4 = 260,
    LINUX_AARCH64_SYS_OPENAT = 56,
    LINUX_AARCH64_SYS_CLOSE = 57,
    LINUX_AARCH64_SYS_CLOSE_RANGE = 436,
    LINUX_AARCH64_SYS_PIPE2 = 59,
    LINUX_AARCH64_SYS_FUTEX = 98,
    LINUX_AARCH64_SYS_UNLINKAT = 35,
    LINUX_AARCH64_SYS_STATFS = 43,
    LINUX_AARCH64_SYS_FSTATFS = 44,
    LINUX_AARCH64_SYS_LSEEK = 62,
    LINUX_AARCH64_SYS_READ = 63,
    LINUX_AARCH64_SYS_READV = 65,
    LINUX_AARCH64_SYS_WRITEV = 66,
    LINUX_AARCH64_SYS_PREAD64 = 67,
    LINUX_AARCH64_SYS_PWRITE64 = 68,
    LINUX_AARCH64_SYS_FSYNC = 82,
    LINUX_AARCH64_SYS_FDATASYNC = 83,
    LINUX_AARCH64_SYS_BRK = 214,
    LINUX_AARCH64_SYS_MUNMAP = 215,
    LINUX_AARCH64_SYS_MREMAP = 216,
    LINUX_AARCH64_SYS_MSYNC = 227,
    LINUX_AARCH64_SYS_MADVISE = 233,
    LINUX_AARCH64_SYS_CLONE = 220,
    LINUX_AARCH64_SYS_MMAP = 222,
    LINUX_AARCH64_SYS_MPROTECT = 226,
    LINUX_AARCH64_SYS_EXIT = 93,
    LINUX_AARCH64_SYS_EXIT_GROUP = 94,
    LINUX_AARCH64_SYS_WAITID = 95,
    LINUX_AARCH64_SYS_SET_TID_ADDRESS = 96,
    LINUX_AARCH64_SYS_GETPID = 172,
    LINUX_AARCH64_SYS_GETPPID = 173,
    LINUX_AARCH64_SYS_GETUID = 174,
    LINUX_AARCH64_SYS_GETEUID = 175,
    LINUX_AARCH64_SYS_GETGID = 176,
    LINUX_AARCH64_SYS_GETEGID = 177,
    LINUX_AARCH64_SYS_GETTID = 178,
    LINUX_AARCH64_SYS_SYSINFO = 179,
    LINUX_AARCH64_SYS_GETRANDOM = 278,
    LINUX_AARCH64_SYS_MEMFD_CREATE = 279,
    LINUX_AARCH64_SYS_FALLOCATE = 47,
    LINUX_AARCH64_SYS_SOCKET = 198,
    LINUX_AARCH64_SYS_SOCKETPAIR = 199,
    LINUX_AARCH64_SYS_BIND = 200,
    LINUX_AARCH64_SYS_LISTEN = 201,
    LINUX_AARCH64_SYS_ACCEPT = 202,
    LINUX_AARCH64_SYS_CONNECT = 203,
    LINUX_AARCH64_SYS_GETSOCKNAME = 204,
    LINUX_AARCH64_SYS_SENDTO = 206,
    LINUX_AARCH64_SYS_RECVFROM = 207,
    LINUX_AARCH64_SYS_GETPEERNAME = 205,
    LINUX_AARCH64_SYS_SHUTDOWN = 210,
    LINUX_AARCH64_SYS_SENDMSG = 211,
    LINUX_AARCH64_SYS_RECVMSG = 212,
    LINUX_AARCH64_SYS_FCNTL = 25,
    LINUX_AARCH64_SYS_FLOCK = 32,
    LINUX_AARCH64_SYS_IOCTL = 29,
    LINUX_AARCH64_SYS_DUP = 23,
    LINUX_AARCH64_SYS_DUP3 = 24,
    LINUX_AARCH64_SYS_ACCEPT4 = 242,
    LINUX_AARCH64_SYS_PSELECT6 = 72,
    LINUX_AARCH64_SYS_PPOLL = 73,
    LINUX_AARCH64_SYS_SIGNALFD4 = 74,
    LINUX_AARCH64_SYS_EPOLL_CREATE1 = 20,
    LINUX_AARCH64_SYS_EPOLL_CTL = 21,
    LINUX_AARCH64_SYS_EPOLL_PWAIT = 22,
    LINUX_AARCH64_SYS_EVENTFD2 = 19,
    LINUX_AARCH64_SYS_KILL = 129,
    LINUX_AARCH64_SYS_TGKILL = 131,
    LINUX_AARCH64_SYS_RT_SIGPROCMASK = 135,
    LINUX_AARCH64_SYS_TIMERFD_CREATE = 85,
    LINUX_AARCH64_SYS_TIMERFD_SETTIME = 86,
    LINUX_AARCH64_SYS_TIMERFD_GETTIME = 87,
    LINUX_AARCH64_SYS_SETSOCKOPT = 208,
    LINUX_AARCH64_SYS_GETSOCKOPT = 209,
    LINUX_AARCH64_SYS_GETDENTS64 = 61,
    LINUX_AARCH64_SYS_MKDIRAT = 34,
    LINUX_AARCH64_SYS_FCHMOD = 52,
    LINUX_AARCH64_SYS_FCHMODAT = 53,
    LINUX_AARCH64_SYS_RENAMEAT = 38,
    LINUX_AARCH64_SYS_RENAMEAT2 = 276,
    LINUX_AARCH64_SYS_NEWFSTATAT = 79,
    LINUX_AARCH64_SYS_STATX = 291,
    LINUX_AARCH64_SYS_FSTAT = 80,
    LINUX_AARCH64_SYS_GETCWD = 17,
    LINUX_AARCH64_SYS_FACCESSAT = 48,
    LINUX_AARCH64_SYS_FACCESSAT2 = 439,
    LINUX_AARCH64_SYS_FTRUNCATE = 46,
    LINUX_AARCH64_SYS_TRUNCATE = 45,
    LINUX_AARCH64_SYS_EXECVE = 221,
    LINUX_AARCH64_SYS_CHDIR = 49,
    LINUX_AARCH64_SYS_FCHDIR = 50,
};

enum {
    LINUX_AARCH64_MS_ASYNC = 1,
    LINUX_AARCH64_MS_INVALIDATE = 2,
    LINUX_AARCH64_MS_SYNC = 4,
};

enum {
    LINUX_AARCH64_MADV_NORMAL = 0,
    LINUX_AARCH64_MADV_RANDOM = 1,
    LINUX_AARCH64_MADV_SEQUENTIAL = 2,
    LINUX_AARCH64_MADV_WILLNEED = 3,
    LINUX_AARCH64_MADV_DONTNEED = 4,
};

enum {
    LINUX_AARCH64_SOCK_NONBLOCK = 0x800,
    LINUX_AARCH64_SOCK_CLOEXEC = 0x80000,
    LINUX_AARCH64_SOCK_SEQPACKET = 5,
    LINUX_AARCH64_F_GETFD = 1,
    LINUX_AARCH64_F_SETFD = 2,
    LINUX_AARCH64_F_GETFL = 3,
    LINUX_AARCH64_F_SETFL = 4,
    LINUX_AARCH64_F_DUPFD = 0,
    LINUX_AARCH64_F_DUPFD_CLOEXEC = 1030,
    LINUX_AARCH64_FD_CLOEXEC = 1,
    LINUX_AARCH64_LOCK_SH = 1,
    LINUX_AARCH64_LOCK_EX = 2,
    LINUX_AARCH64_LOCK_NB = 4,
    LINUX_AARCH64_LOCK_UN = 8,
    LINUX_AARCH64_O_NONBLOCK = 0x800,
};

enum {
    LINUX_AARCH64_CLONE_VM = 0x00000100,
    LINUX_AARCH64_CLONE_FS = 0x00000200,
    LINUX_AARCH64_CLONE_FILES = 0x00000400,
    LINUX_AARCH64_CLONE_SIGHAND = 0x00000800,
    LINUX_AARCH64_CLONE_THREAD = 0x00010000,
    LINUX_AARCH64_CLONE_SYSVSEM = 0x00040000,
    LINUX_AARCH64_CLONE_SETTLS = 0x00080000,
    LINUX_AARCH64_CLONE_PARENT_SETTID = 0x00100000,
    LINUX_AARCH64_CLONE_CHILD_CLEARTID = 0x00200000,
    LINUX_AARCH64_CLONE_CHILD_SETTID = 0x01000000,
};

enum {
    LINUX_AARCH64_O_WRONLY = 1,
    LINUX_AARCH64_O_RDWR = 2,
    LINUX_AARCH64_O_CREAT = 0x40,
    LINUX_AARCH64_O_EXCL = 0x80,
    LINUX_AARCH64_O_TRUNC = 0x200,
    LINUX_AARCH64_O_APPEND = 0x400,
    LINUX_AARCH64_O_CLOEXEC = 0x80000,
    LINUX_AARCH64_O_LARGEFILE = 0x20000,
    /* Linux's AArch64 ABI uses 040000 (octal), unlike x86-64's 0200000. */
    LINUX_AARCH64_O_DIRECTORY = 0x4000,
    LINUX_AARCH64_O_NOFOLLOW = 0x8000,
    LINUX_AARCH64_SEEK_SET = 0,
    LINUX_AARCH64_SEEK_CUR = 1,
    LINUX_AARCH64_SEEK_END = 2,
};
#define LINUX_AARCH64_AT_FDCWD ((uint64_t)(int64_t)-100)
#define LINUX_AARCH64_AT_NO_AUTOMOUNT 0x800U
#define LINUX_AARCH64_AT_EMPTY_PATH 0x1000U
#define LINUX_AARCH64_AT_SYMLINK_NOFOLLOW 0x100U
#define LINUX_AARCH64_AT_EACCESS 0x200U
#define LINUX_AARCH64_AT_STATX_SYNC_TYPE 0x6000U

typedef struct {
    char sysname[65];
    char nodename[65];
    char release[65];
    char version[65];
    char machine[65];
    char domainname[65];
} linux_aarch64_utsname_t;
_Static_assert(sizeof(linux_aarch64_utsname_t) == 390,
               "Linux AArch64 utsname ABI layout must be 390 bytes");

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
} linux_aarch64_sysinfo_t;
_Static_assert(sizeof(linux_aarch64_sysinfo_t) == 112 &&
                   offsetof(linux_aarch64_sysinfo_t, totalhigh) == 88 &&
                   offsetof(linux_aarch64_sysinfo_t, mem_unit) == 104,
               "Linux AArch64 sysinfo ABI layout changed");

typedef struct {
    uint64_t current;
    uint64_t maximum;
} linux_aarch64_rlimit_t;

enum {
    LINUX_AARCH64_PROT_READ = 1,
    LINUX_AARCH64_PROT_WRITE = 2,
    LINUX_AARCH64_PROT_EXEC = 4,
    LINUX_AARCH64_MAP_SHARED = 1,
    LINUX_AARCH64_MAP_PRIVATE = 2,
    LINUX_AARCH64_MAP_FIXED = 0x10,
    LINUX_AARCH64_MAP_ANONYMOUS = 0x20,
    LINUX_AARCH64_MREMAP_MAYMOVE = 1,
};

typedef struct {
    int64_t tv_sec;
    int64_t tv_nsec;
} linux_aarch64_timespec_t;

/* asm-generic/stat.h layout used by the Linux AArch64 syscall ABI. */
typedef struct {
    uint64_t st_dev;
    uint64_t st_ino;
    uint32_t st_mode;
    uint32_t st_nlink;
    uint32_t st_uid;
    uint32_t st_gid;
    uint64_t st_rdev;
    uint64_t __pad1;
    int64_t st_size;
    int32_t st_blksize;
    int32_t __pad2;
    int64_t st_blocks;
    linux_aarch64_timespec_t st_atime;
    linux_aarch64_timespec_t st_mtime;
    linux_aarch64_timespec_t st_ctime;
    uint32_t __unused[2];
} linux_aarch64_stat_t;

_Static_assert(sizeof(linux_aarch64_stat_t) == 128,
               "Linux AArch64 stat ABI size");
_Static_assert(offsetof(linux_aarch64_stat_t, st_mode) == 16 &&
                   offsetof(linux_aarch64_stat_t, st_size) == 48 &&
                   offsetof(linux_aarch64_stat_t, st_atime) == 72,
               "Linux AArch64 stat ABI offsets");

#endif
