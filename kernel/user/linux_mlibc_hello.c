#define _GNU_SOURCE
#include <stdio.h>
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <pthread.h>
#include <sched.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdint.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/ioctl.h>
#include <sys/vfs.h>
#include <time.h>
#include <unistd.h>
#include "linux_signalfd_smoke.h"
#include "linux_futex_bitset_smoke.h"
#include "linux_eventfd_poll_smoke.h"
#include "linux_epoll_poll_smoke.h"
#include "linux_stack_limit_smoke.h"
#include "linux_nofollow_smoke.h"
#include "linux_rename_noreplace_smoke.h"
#include "linux_file_lock_smoke.h"
#include "linux_fat_inode_smoke.h"
#include "linux_munmap_range_smoke.h"
#include "linux_mmap_table_smoke.h"
#include "linux_fd_capacity_smoke.h"
#include "linux_scm_rights_smoke.h"
#include "linux_mmap_limit_smoke.h"
#include "linux_timerfd_realtime_smoke.h"

static _Thread_local unsigned int tls_counter = 7;
static pthread_mutex_t sync_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t sync_cond = PTHREAD_COND_INITIALIZER;
static int worker_ready;
static int listener_fd = -1;
static int server_result = -1;
static int client_stage;
static int client_errno;
static int server_stage;
static int server_errno;

#define LOOPBACK_PORT 43219

static int read_exact(int fd, char *buffer, unsigned long length) {
    unsigned long offset = 0;
    while (offset < length) {
        unsigned long first = length - offset;
        if (first > 2) first = 2;
        struct iovec vectors[2] = {
            { .iov_base = buffer + offset, .iov_len = first },
            { .iov_base = buffer + offset + first,
              .iov_len = length - offset - first },
        };
        long amount = readv(fd, vectors, 2);
        if (amount <= 0) return -1;
        offset += (unsigned long)amount;
    }
    return 0;
}

static int directory_pass(const char *path, const char *expected_name) {
    DIR *directory = opendir(path);
    if (!directory) return 1;

    struct stat directory_stat;
    int stat_error = fstat(dirfd(directory), &directory_stat);
    if (stat_error != 0 || !S_ISDIR(directory_stat.st_mode)) {
        (void)closedir(directory);
        return 5;
    }

    int found_readme = 0;
    errno = 0;
    struct dirent *entry;
    while ((entry = readdir(directory)) != 0) {
        if (strcmp(entry->d_name, expected_name) == 0) {
            found_readme = 1;
        }
        errno = 0;
    }
    int read_error = errno;
    int close_error = closedir(directory);
    if (read_error) return 3;
    if (close_error != 0) return 4;
    return found_readme ? 0 : 2;
}

static int relative_openat_pass(void) {
    static const char expected[] =
        "This file is served from the ext filesystem through lwext4 and VFS.\r\n";
    char actual[sizeof(expected)];
    int directory = open("/ext", O_RDONLY | O_DIRECTORY);
    if (directory < 0) return 1;
    int file = openat(directory, "README.TXT", O_RDONLY);
    int result = 0;
    if (file < 0) {
        result = 2;
    } else {
        struct stat file_stat;
        struct stat path_stat;
        if (fstat(file, &file_stat) != 0 || !S_ISREG(file_stat.st_mode) ||
            file_stat.st_size != (off_t)(sizeof(expected) - 1)) {
            result = 6;
        }
        if (stat("/ext/README.TXT", &path_stat) != 0 ||
            !S_ISREG(path_stat.st_mode) ||
            path_stat.st_size != (off_t)(sizeof(expected) - 1) ||
            access("/ext/README.TXT", R_OK) != 0) {
            result = 7;
        }
        ssize_t amount = read(file, actual, sizeof(expected) - 1);
        if (amount != (ssize_t)(sizeof(expected) - 1) ||
            memcmp(actual, expected, sizeof(expected) - 1) != 0)
            result = 3;
        if (close(file) != 0 && result == 0) result = 4;
    }
    if (close(directory) != 0 && result == 0) result = 5;
    return result;
}

static int working_directory_pass(void) {
    char original[256];
    char current[256];
    if (!getcwd(original, sizeof(original))) return 1;
    if (chdir("/ext") != 0) return 2;
    if (!getcwd(current, sizeof(current)) || strcmp(current, "/ext") != 0) {
        (void)chdir(original);
        return 3;
    }
    int root = open("/", O_RDONLY | O_DIRECTORY);
    if (root < 0) {
        (void)chdir(original);
        return 4;
    }
    if (fchdir(root) != 0 || !getcwd(current, sizeof(current)) ||
        strcmp(current, "/") != 0) {
        (void)close(root);
        (void)chdir(original);
        return 5;
    }
    int close_error = close(root);
    int restore_error = chdir(original);
    if (close_error != 0 || restore_error != 0) return 6;
    if (!getcwd(current, sizeof(current)) || strcmp(current, original) != 0)
        return 7;
    return 0;
}

static int file_mutation_pass(const char *directory_path) {
    static const char original_name[] = "data.tmp";
    static const char renamed_name[] = "data.bin";
    static const char payload[] = "mlibc filesystem write/sync/rename PASS\n";
    char readback[sizeof(payload)];
    int directory_created = 0;
    int file_created = 0;
    int renamed = 0;
    int dirfd = -1;
    int fd = -1;
    int result = 0;

    if (mkdir(directory_path, 0755) != 0) return 1;
    directory_created = 1;
    dirfd = open(directory_path, O_RDONLY | O_DIRECTORY);
    if (dirfd < 0) { result = 2; goto cleanup; }
    fd = openat(dirfd, original_name, O_CREAT | O_EXCL | O_RDWR, 0644);
    if (fd < 0) { result = 2; goto cleanup; }
    file_created = 1;
    if (write(fd, payload, sizeof(payload) - 1) !=
        (ssize_t)(sizeof(payload) - 1)) {
        result = 3;
        goto cleanup;
    }
    if (fsync(fd) != 0 || lseek(fd, 0, SEEK_SET) != 0) {
        result = 4;
        goto cleanup;
    }
    if (read(fd, readback, sizeof(payload) - 1) !=
            (ssize_t)(sizeof(payload) - 1) ||
        memcmp(readback, payload, sizeof(payload) - 1) != 0) {
        result = 5;
        goto cleanup;
    }
    struct stat info = {0};
    if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) ||
        info.st_size != (off_t)(sizeof(payload) - 1)) {
        printf("mlibc file fstat diagnostic: path=%s dirfd=%d fd=%d mode=%lx size=%ld err=%d\n",
               directory_path, dirfd, fd, (unsigned long)info.st_mode,
               (long)info.st_size, errno);
        result = 6;
        goto cleanup;
    }
    if (close(fd) != 0) { fd = -1; result = 7; goto cleanup; }
    fd = -1;
    if (renameat(dirfd, original_name, dirfd, renamed_name) != 0) {
        result = 8;
        goto cleanup;
    }
    renamed = 1;
    if (fstatat(dirfd, renamed_name, &info, 0) != 0 ||
        info.st_size != (off_t)(sizeof(payload) - 1)) {
        result = 9;
        goto cleanup;
    }

cleanup:
    if (fd >= 0 && close(fd) != 0 && result == 0) result = 10;
    if (file_created && unlinkat(dirfd,
            renamed ? renamed_name : original_name, 0) != 0 && result == 0)
        result = 11;
    if (dirfd >= 0 && close(dirfd) != 0 && result == 0) result = 12;
    if (directory_created && rmdir(directory_path) != 0 && result == 0)
        result = 13;
    return result;
}

static int socket_fstat_pass(int fd) {
    struct stat info;
    return fstat(fd, &info) == 0 && S_ISSOCK(info.st_mode);
}

static int vfs_poll_stop;
static unsigned int vfs_poll_iterations;
static int vfs_poll_error;
static void *vfs_poll_worker(void *unused) {
    (void)unused;
    struct pollfd descriptor = { .fd = -1, .events = POLLIN };
    while (!__atomic_load_n(&vfs_poll_stop, __ATOMIC_ACQUIRE)) {
        if (poll(&descriptor, 1, 0) != 0) {
            vfs_poll_error = errno;
            return (void *)1;
        }
        __atomic_add_fetch(&vfs_poll_iterations, 1, __ATOMIC_RELAXED);
    }
    return NULL;
}

/* Exercise descriptor operations that can wait for filesystem I/O while
 * another thread polls the same process. */
static int linux_fd_contention_pass(void) {
    char path[96];
    static const char payload[] = "descriptor concurrency";
    char readback[sizeof(payload)] = {0};
    int fd = -1;
    int alias = -1;
    int result = 0;
    int created = 0;
    int length = snprintf(path, sizeof(path), "/ext/os-fd-lock-%ld",
                          (long)getpid());
    if (length <= 0 || (size_t)length >= sizeof(path)) return 1;
    fd = open(path, O_CREAT | O_EXCL | O_RDWR, 0600);
    if (fd < 0) return 2;
    created = 1;
    for (unsigned int i = 0; i < 8; ++i) {
        if (pwrite(fd, payload, sizeof(payload), 0) != sizeof(payload)) {
            result = 3;
            break;
        }
        alias = fcntl(fd, F_DUPFD_CLOEXEC, 3);
        if (alias < 0 || fcntl(alias, F_GETFD) != FD_CLOEXEC) {
            result = 4;
            break;
        }
        if (pread(alias, readback, sizeof(readback), 0) != sizeof(readback) ||
            memcmp(readback, payload, sizeof(payload)) != 0) {
            result = 5;
            break;
        }
        if (ftruncate(alias, sizeof(payload)) != 0 || fsync(fd) != 0 ||
            lseek(alias, 0, SEEK_SET) != 0) {
            result = 6;
            break;
        }
        if (close(alias) != 0) { alias = -1; result = 7; break; }
        alias = -1;
    }
    if (alias >= 0 && close(alias) != 0 && !result) result = 8;
    if (close(fd) != 0 && !result) result = 9;
    if (created && unlink(path) != 0 && !result) result = 10;
    if (result) printf("VFS descriptor diagnostic: stage=%d errno=%d\n",
                       result, errno);
    return result;
}

/* Relative access checks may wait for filesystem I/O while a sibling polls. */
static int linux_vfs_poll_contention(void) {
    int directory = open("/ext", O_RDONLY | O_DIRECTORY);
    if (directory < 0) return 0;
    pthread_t worker;
    __atomic_store_n(&vfs_poll_stop, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&vfs_poll_iterations, 0, __ATOMIC_RELAXED);
    if (pthread_create(&worker, NULL, vfs_poll_worker, NULL) != 0) {
        close(directory);
        return 0;
    }
    int ok = 1;
    int access_error = 0;
    for (unsigned int i = 0; i < 1000 &&
         !__atomic_load_n(&vfs_poll_iterations, __ATOMIC_RELAXED); ++i)
        (void)sched_yield();
    for (unsigned int i = 0; i < 64; ++i)
        if (faccessat(directory, "README.TXT", R_OK, 0) != 0) {
            access_error = errno;
            ok = 0;
            break;
        }
    for (unsigned int i = 0; ok && i < 4; ++i)
        if (directory_pass("/ext", "README.TXT") != 0) ok = 0;
    if (ok && linux_fd_contention_pass() != 0) ok = 0;
    if (ok && (faccessat(directory, "", R_OK, AT_EMPTY_PATH) != 0 ||
               faccessat(directory, "README.TXT", R_OK,
                         AT_EACCESS | AT_SYMLINK_NOFOLLOW) != 0)) {
        access_error = errno;
        ok = 0;
    }
    if (ok) {
        errno = 0;
        if (faccessat(directory, "", R_OK, 0) != -1 || errno != ENOENT) {
            access_error = errno;
            ok = 0;
        }
    }
    if (ok) {
        errno = 0;
        if (faccessat(directory, "README.TXT", R_OK, 0x40000000) != -1 ||
            errno != EINVAL) {
            access_error = errno;
            ok = 0;
        }
    }
    __atomic_store_n(&vfs_poll_stop, 1, __ATOMIC_RELEASE);
    void *result = NULL;
    int join_result = pthread_join(worker, &result);
    if (join_result != 0 || result ||
        !__atomic_load_n(&vfs_poll_iterations, __ATOMIC_RELAXED)) ok = 0;
    if (close(directory) != 0) ok = 0;
    if (!ok) printf("VFS poll diagnostic: access=%d poll=%d join=%d iterations=%u\n",
                    access_error, vfs_poll_error, join_result, vfs_poll_iterations);
    return ok;
}

static int udp_loopback_pass(void) {
    static const char request[] = "udp ping";
    static const char response[] = "udp pong";
    int server = -1;
    int client = -1;
    int passed = 0;
    int failure_stage = 1;
    struct sockaddr_in server_address = {0};
    struct sockaddr_in client_address = {0};
    socklen_t address_length = sizeof(server_address);
    char buffer[sizeof(request)];
    struct pollfd readiness = { .fd = -1, .events = POLLIN };
    int reuse_address = 1;
    int socket_type = 0;
    socklen_t option_length = sizeof(socket_type);

    server = socket(AF_INET, SOCK_DGRAM, 0);
    client = socket(AF_INET, SOCK_DGRAM, 0);
    if (server < 0 || client < 0) goto done;
    failure_stage = 2;
    if (setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &reuse_address,
                   sizeof(reuse_address)) != 0) goto done;
    failure_stage = 31;
    if (getsockopt(server, SOL_SOCKET, SO_TYPE, &socket_type,
                   &option_length) != 0)
        goto done;
    failure_stage = 32;
    if (option_length != sizeof(socket_type) || socket_type != SOCK_DGRAM) {
        printf("UDP SO_TYPE diagnostic: type=%d len=%u expected=%d/%u\n",
               socket_type, (unsigned)option_length, SOCK_DGRAM,
               (unsigned)sizeof(socket_type));
        goto done;
    }
    server_address.sin_family = AF_INET;
    server_address.sin_port = htons(43220);
    server_address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    failure_stage = 33;
    if (bind(server, (const struct sockaddr *)&server_address,
             sizeof(server_address)) != 0)
        goto done;
    failure_stage = 34;
    if (getsockname(server, (struct sockaddr *)&server_address,
                    &address_length) != 0)
        goto done;
    failure_stage = 35;
    if (address_length != sizeof(server_address) ||
        server_address.sin_port != htons(43220) ||
        server_address.sin_addr.s_addr != htonl(INADDR_LOOPBACK))
        goto done;

    failure_stage = 36;
    readiness.fd = server;
    int initial_poll = poll(&readiness, 1, 0);
    if (initial_poll != 0 || readiness.revents != 0) {
        printf("UDP initial poll diagnostic: result=%d revents=%x\n",
               initial_poll, (unsigned short)readiness.revents);
        goto done;
    }
    failure_stage = 37;
    address_length = sizeof(client_address);
    if (sendto(client, request, sizeof(request) - 1, 0,
               (const struct sockaddr *)&server_address,
               sizeof(server_address)) != (ssize_t)(sizeof(request) - 1))
        goto done;
    failure_stage = 38;
    readiness.revents = 0;
    if (poll(&readiness, 1, 1000) != 1 ||
        !(readiness.revents & POLLIN))
        goto done;
    failure_stage = 39;
    if (
        recvfrom(server, buffer, sizeof(buffer), 0,
                 (struct sockaddr *)&client_address,
                 &address_length) != (ssize_t)(sizeof(request) - 1) ||
        memcmp(buffer, request, sizeof(request) - 1) != 0 ||
        address_length != sizeof(client_address) ||
        client_address.sin_family != AF_INET ||
        client_address.sin_port == 0 ||
        client_address.sin_addr.s_addr != htonl(INADDR_LOOPBACK))
        goto done;

    failure_stage = 40;
    address_length = sizeof(server_address);
    if (sendto(server, response, sizeof(response) - 1, 0,
               (const struct sockaddr *)&client_address,
               sizeof(client_address)) != (ssize_t)(sizeof(response) - 1))
        goto done;
    failure_stage = 41;
    readiness.fd = client;
    readiness.events = POLLIN;
    readiness.revents = 0;
    if (poll(&readiness, 1, 1000) != 1 ||
        !(readiness.revents & POLLIN))
        goto done;
    failure_stage = 42;
    if (
        recvfrom(client, buffer, sizeof(buffer), 0,
                 (struct sockaddr *)&server_address,
                 &address_length) != (ssize_t)(sizeof(response) - 1) ||
        memcmp(buffer, response, sizeof(response) - 1) != 0 ||
        address_length != sizeof(server_address) ||
        server_address.sin_port != htons(43220) ||
        server_address.sin_addr.s_addr != htonl(INADDR_LOOPBACK))
        goto done;
    failure_stage = 43;
    passed = 1;

done:
    if (client >= 0) close(client);
    if (server >= 0) close(server);
    return passed ? 0 : failure_stage;
}

static void *thread_main(void *unused) {
    (void)unused;
    ++tls_counter;

    listener_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listener_fd < 0) {
        server_stage = 1;
        server_errno = errno;
    }
    struct sockaddr_in address = {0};
    address.sin_family = AF_INET;
    address.sin_port = htons(LOOPBACK_PORT);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (listener_fd >= 0 && bind(listener_fd,
            (const struct sockaddr *)&address, sizeof(address)) != 0) {
        server_stage = 2;
        server_errno = errno;
    } else if (listener_fd >= 0 && !socket_fstat_pass(listener_fd)) {
        server_stage = 16;
        server_errno = errno;
    } else if (listener_fd >= 0 && listen(listener_fd, 1) != 0) {
        server_stage = 3;
        server_errno = errno;
    }
    if (listener_fd < 0 || server_stage) {
        if (listener_fd >= 0) close(listener_fd);
        listener_fd = -1;
        pthread_mutex_lock(&sync_lock);
        worker_ready = 1;
        server_result = -1;
        pthread_cond_signal(&sync_cond);
        pthread_mutex_unlock(&sync_lock);
        return (void *)(unsigned long)tls_counter;
    }

    pthread_mutex_lock(&sync_lock);
    worker_ready = 1;
    server_result = 0;
    pthread_cond_signal(&sync_cond);
    pthread_mutex_unlock(&sync_lock);

    struct sockaddr_in peer = {0};
    socklen_t peer_length = sizeof(peer);
    int client = accept(listener_fd, (struct sockaddr *)&peer, &peer_length);
    if (client < 0) {
        server_stage = 4;
        server_errno = errno;
    } else if (!socket_fstat_pass(client)) {
        server_stage = 17;
        server_errno = errno;
    }
    int peer_valid = client >= 0 && peer_length == sizeof(peer) &&
        peer.sin_family == AF_INET && peer.sin_port != 0 &&
        peer.sin_addr.s_addr == htonl(INADDR_LOOPBACK);
    if (client >= 0 && !peer_valid) server_stage = 12;
    char request[4];
    int read_result = client >= 0
        ? read_exact(client, request, sizeof(request)) : -1;
    if (client >= 0 && read_result != 0) {
        server_stage = 5;
        server_errno = errno;
    }
    int ok = server_stage == 0 && peer_valid && read_result == 0 &&
        request[0] == 'p' && request[1] == 'i' &&
        request[2] == 'n' && request[3] == 'g';
    if (ok && write(client, "pong", 4) != 4) {
        server_stage = 6;
        server_errno = errno;
        ok = 0;
    }
    if (client >= 0) close(client);
    close(listener_fd);
    listener_fd = -1;
    server_result = ok ? 1 : -1;
    return (void *)(unsigned long)tls_counter;
}

/* Keep both mappings live at once so the two threads exercise the same
 * address-space allocator. Every participant reaches each barrier on failure. */
typedef struct {
    unsigned int arrived, generation, failed;
    uintptr_t address[2];
    size_t length[2];
} syscall_stress_t;

typedef struct {
    syscall_stress_t *stress;
    unsigned int slot;
} syscall_stress_worker_t;

static void syscall_stress_barrier(syscall_stress_t *s) {
    unsigned int generation = __atomic_load_n(&s->generation, __ATOMIC_ACQUIRE);
    if (__atomic_add_fetch(&s->arrived, 1U, __ATOMIC_ACQ_REL) == 2U) {
        __atomic_store_n(&s->arrived, 0U, __ATOMIC_RELAXED);
        __atomic_add_fetch(&s->generation, 1U, __ATOMIC_RELEASE);
    } else {
        while (__atomic_load_n(&s->generation, __ATOMIC_ACQUIRE) == generation)
            sched_yield();
    }
}

static int syscall_return_stress(syscall_stress_t *s, unsigned int slot) {
    for (unsigned int i = 0; i < 128U; ++i) {
        size_t length = 4096U * (1U + ((i + slot) & 3U));
        void *p = mmap(NULL, length, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        int valid = p != MAP_FAILED && (uintptr_t)p >= 0x100000U &&
            !((uintptr_t)p & 4095U) && (uintptr_t)p <= UINTPTR_MAX - length;
        s->address[slot] = valid ? (uintptr_t)p : 0;
        s->length[slot] = length;
        if (valid) {
            volatile unsigned char *bytes = p;
            bytes[0] = (unsigned char)(i + slot);
            bytes[length - 1U] = (unsigned char)(i ^ (slot + 0x5aU));
        } else {
            __atomic_store_n(&s->failed, 1U, __ATOMIC_RELEASE);
        }
        syscall_stress_barrier(s);
        uintptr_t a = s->address[0], b = s->address[1];
        if (!a || !b || (a < b + s->length[1] && b < a + s->length[0]) ||
            (valid && (((volatile unsigned char *)p)[0] != (unsigned char)(i + slot) ||
             ((volatile unsigned char *)p)[length - 1U] !=
                 (unsigned char)(i ^ (slot + 0x5aU)) || getpid() <= 0)))
            __atomic_store_n(&s->failed, 1U, __ATOMIC_RELEASE);
        syscall_stress_barrier(s);
        if (valid && munmap(p, length) != 0)
            __atomic_store_n(&s->failed, 1U, __ATOMIC_RELEASE);
        syscall_stress_barrier(s);
    }
    return !__atomic_load_n(&s->failed, __ATOMIC_ACQUIRE);
}

static void *syscall_return_worker(void *argument) {
    syscall_stress_worker_t *worker = argument;
    return (void *)(uintptr_t)syscall_return_stress(worker->stress, worker->slot);
}

static int linux_vm_compatibility(void) {
    unsigned char *page = mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC,
                               MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (page == MAP_FAILED) return 0;
    page[0] = 0x5a;
    int ok = mprotect(page, 4096, PROT_READ | PROT_EXEC) == 0 &&
             mprotect(page, 4096, PROT_READ | PROT_WRITE | PROT_EXEC) == 0 &&
             page[0] == 0x5a;
    FILE *maps = fopen("/proc/self/maps", "r");
    int found = 0;
    if (maps) {
        char line[128], permissions[5];
        unsigned long long start, end;
        while (fgets(line, sizeof(line), maps)) {
            if (sscanf(line, "%llx-%llx %4s", &start, &end, permissions) == 3 &&
                (uintptr_t)page >= start && (uintptr_t)page < end) {
                found = strcmp(permissions, "rwxp") == 0;
                break;
            }
        }
        fclose(maps);
    }
    ok &= found;
    ok &= munmap(page, 4096) == 0;
    int fd = memfd_create("vm-allocation-smoke", 0);
    if (fd < 0) return 0;
    char value = 'Q', result = 0;
    struct stat st;
    ok &= write(fd, &value, 1) == 1 &&
          posix_fallocate(fd, 0, 8192) == 0 &&
          fstat(fd, &st) == 0 && st.st_size == 8192 &&
          lseek(fd, 0, SEEK_SET) == 0 && read(fd, &result, 1) == 1 &&
          result == value;
    close(fd);
    return ok;
}

/* Graphical applications can keep more than 1024 small anonymous mappings live. Exercise
 * adjacent intervals, partial munmap, and mremap of an interior page. */
static int linux_many_mappings(void) {
    enum { COUNT = 1152, PAGE = 4096, HOLE = 100, HOLE_PAGES = 10, MOVE = 512 };
    unsigned char *base = NULL;
    unsigned int count = 0;
    int ok = 1;
    for (; count < COUNT; ++count) {
        unsigned char *p = mmap(NULL, PAGE, PROT_READ | PROT_WRITE,
                                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) { ok = 0; break; }
        if (!count) base = p;
        if (p != base + (size_t)count * PAGE) {
            (void)munmap(p, PAGE);
            ok = 0;
            break;
        }
        p[0] = (unsigned char)count;
    }
    if (!ok) {
        for (unsigned int i = 0; i < count; ++i) (void)munmap(base + i * PAGE, PAGE);
        return 0;
    }
    if (mprotect(base + 30 * PAGE, PAGE, PROT_READ) != 0 ||
        mprotect(base + 30 * PAGE, PAGE, PROT_READ | PROT_WRITE) != 0 ||
        base[30 * PAGE] != 30) {
        (void)munmap(base, COUNT * PAGE);
        return 0;
    }
    unsigned char *moved = mremap(base + MOVE * PAGE, PAGE, 2 * PAGE,
                                  MREMAP_MAYMOVE);
    if (moved == MAP_FAILED) {
        (void)munmap(base, COUNT * PAGE);
        return 0;
    }
    if (moved[0] != (unsigned char)MOVE) ok = 0;
    if (munmap(base + HOLE * PAGE, HOLE_PAGES * PAGE) != 0) ok = 0;
    if (munmap(base, HOLE * PAGE) != 0 ||
        munmap(base + (HOLE + HOLE_PAGES) * PAGE,
               (MOVE - HOLE - HOLE_PAGES) * PAGE) != 0 ||
        munmap(base + (MOVE + 1) * PAGE, (COUNT - MOVE - 1) * PAGE) != 0 ||
        munmap(moved, 2 * PAGE) != 0)
        ok = 0;
    return ok;
}

static int linux_shared_file_mapping(void) {
    const size_t file_size = 64U * 1024U + 4096U + 17U;
    const size_t tail_offset = 64U * 1024U + 4096U;
    char path[96];
    if (snprintf(path, sizeof(path), "/ext/os-vm-map-%ld", (long)getpid()) <= 0)
        return 0;
    int fd = open(path, O_CREAT | O_EXCL | O_RDWR, 0600);
    if (fd < 0) return 0;
    int reader = -1, ok = 0;
    unsigned char *writer_map = MAP_FAILED, *reader_map = MAP_FAILED;
    unsigned char *tail_map = MAP_FAILED;
    unsigned char tail_value = 0x47;
    if (posix_fallocate(fd, 0, file_size) != 0 ||
        lseek(fd, (off_t)(file_size - 1U), SEEK_SET) != (off_t)(file_size - 1U) ||
        write(fd, &tail_value, 1) != 1) goto done;
    reader = open(path, O_RDONLY);
    if (reader < 0) goto done;
    writer_map = mmap(NULL, 12288, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    reader_map = mmap(NULL, 8192, PROT_READ, MAP_SHARED, reader, 0);
    tail_map = mmap(NULL, 4096, PROT_READ, MAP_SHARED, reader, (off_t)tail_offset);
    if (writer_map == MAP_FAILED || reader_map == MAP_FAILED ||
        tail_map == MAP_FAILED || tail_map[16] != tail_value) goto done;
    writer_map[4097] = 0x6d;
    if (reader_map[4097] != 0x6d) goto done;
    errno = 0;
    if (mprotect(reader_map, 8192, PROT_READ | PROT_WRITE) == 0 ||
        errno != EACCES || msync(writer_map, 8192, MS_SYNC) != 0) goto done;
    /* Splitting a shared mapping retains its file and advances the tail offset. */
    if (munmap(writer_map + 4096, 4096) != 0) goto done;
    writer_map[8192] = 0x39;
    if (msync(writer_map + 8192, 4096, MS_SYNC) != 0) goto done;
    ok = 1;
done:
    if (tail_map != MAP_FAILED && munmap(tail_map, 4096) != 0) ok = 0;
    if (writer_map != MAP_FAILED && munmap(writer_map, 12288) != 0) ok = 0;
    if (reader_map != MAP_FAILED && munmap(reader_map, 8192) != 0) ok = 0;
    if (reader >= 0 && close(reader) != 0) ok = 0;
    if (close(fd) != 0) ok = 0;
    fd = open(path, O_RDONLY);
    if (fd < 0) ok = 0;
    else {
        unsigned char value = 0;
        if (lseek(fd, 4097, SEEK_SET) != 4097 || read(fd, &value, 1) != 1 ||
            value != 0x6d) ok = 0;
        if (lseek(fd, 8192, SEEK_SET) != 8192 || read(fd, &value, 1) != 1 ||
            value != 0x39) ok = 0;
        close(fd);
    }
    if (unlink(path) != 0) ok = 0;
    return ok;
}

static int linux_memory_lock_smoke(void) {
    const size_t page = 4096, length = 17 * page;
    char *p = mmap(NULL, length, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return 0;
    int ok = mlock(p + 1, 16 * page - 1) == 0 && mlock(p, page) == 0;
    errno = 0;
    ok &= mlock(p + 16 * page, page) == -1 && errno == ENOMEM;
    ok &= munlock(p, page) == 0 && mlock(p + 16 * page, page) == 0;
    ok &= munmap(p, length) == 0;
    p = mmap(NULL, 16 * page, PROT_READ | PROT_WRITE,
             MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return 0;
    ok &= mlock(p, 16 * page) == 0;
    ok &= munmap(p, 16 * page) == 0;
    return ok;
}

/* large file reserves its complete file before mapping it. */
static int linux_cache_allocation(off_t size) {
    char path[96];
    if (snprintf(path, sizeof(path), "/ext/os-cache-alloc-%ld", (long)getpid()) <= 0)
        return 0;
    int fd = open(path, O_CREAT | O_EXCL | O_RDWR, 0600);
    if (fd < 0) return 0;
    struct stat st;
    int rc = posix_fallocate(fd, 0, size);
    int ok = rc == 0 && fstat(fd, &st) == 0 && st.st_size >= size;
    if (!ok) printf("mlibc cache allocation error: %d\n", rc);
    if (close(fd) != 0) ok = 0;
    if (unlink(path) != 0) ok = 0;
    return ok;
}

/* Exercise the actual udmabuf ioctl, page offset and backing lifetime. */
static int linux_dmabuf_export(void) {
    struct { uint32_t memfd, flags; uint64_t offset, size; } create;
    const unsigned long create_ioctl = 0x40187542UL;
    const unsigned long sync_ioctl = 0x40086200UL;
    int device = -1, source = -1, buffer = -1, ok = 0;
    unsigned char *mapping = MAP_FAILED;
    unsigned char value = 0x53, readback = 0;
    uint64_t sync = 3;
    device = open("/dev/udmabuf", O_RDWR | O_CLOEXEC);
    source = memfd_create("dmabuf-smoke", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (device < 0 || source < 0 || posix_fallocate(source, 0, 12288) != 0)
        goto done;
    create.memfd = (uint32_t)source;
    create.flags = 1;
    create.offset = 4096;
    create.size = 4096;
    if (ioctl(device, create_ioctl, &create) >= 0) goto done;
    if (lseek(source, 4096, SEEK_SET) != 4096 || write(source, &value, 1) != 1 ||
        fcntl(source, F_ADD_SEALS, F_SEAL_SHRINK) != 0 ||
        !(fcntl(source, F_GET_SEALS) & F_SEAL_SHRINK)) goto done;
    buffer = ioctl(device, create_ioctl, &create);
    if (buffer < 0 || ioctl(buffer, sync_ioctl, &sync) != 0) goto done;
    mapping = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, buffer, 0);
    if (mapping == MAP_FAILED || mapping[0] != value) goto done;
    mapping[1] = 0x75;
    sync = 7;
    if (ioctl(buffer, sync_ioctl, &sync) != 0 ||
        lseek(source, 4097, SEEK_SET) != 4097 || read(source, &readback, 1) != 1 ||
        readback != 0x75) goto done;
    close(source); source = -1;
    close(device); device = -1;
    close(buffer); buffer = -1;
    ok = mapping[0] == value && mapping[1] == 0x75;
done:
    if (mapping != MAP_FAILED && munmap(mapping, 4096) != 0) ok = 0;
    if (buffer >= 0) close(buffer);
    if (source >= 0) close(source);
    if (device >= 0) close(device);
    return ok;
}

int main(void) {
    int noreplace_ok = linux_rename_noreplace_smoke();
    static const char noreplace_pass[] = "mlibc renameat2 no-replace PASS\n";
    static const char noreplace_fail[] = "mlibc renameat2 no-replace FAIL\n";
    (void)write(STDOUT_FILENO, noreplace_ok ? noreplace_pass : noreplace_fail,
                noreplace_ok ? sizeof(noreplace_pass) - 1 : sizeof(noreplace_fail) - 1);

    if (!linux_fd_capacity_smoke()) {
        puts("mlibc file descriptor capacity FAIL");
        return 1;
    }
    puts("mlibc file descriptor capacity PASS");
    if (!linux_timerfd_realtime_smoke()) {
        puts("mlibc realtime timerfd FAIL");
        return 1;
    }
    puts("mlibc realtime timerfd PASS");
    if (!linux_mmap_table_smoke()) {
        puts("mlibc mmap table growth FAIL");
        return 1;
    }
    puts("mlibc mmap table growth PASS");
    if (!linux_fat_inode_smoke()) {
        puts("mlibc FAT file identities FAIL");
        return 1;
    }
    puts("mlibc FAT file identities PASS");
    if (!linux_munmap_range_smoke()) {
        puts("mlibc munmap multiple VMAs and holes FAIL");
        return 1;
    }
    puts("mlibc munmap multiple VMAs and holes PASS");
    int record_locks_pass = linux_file_lock_smoke();
    puts(record_locks_pass > 0 ? "mlibc POSIX record locks PASS" :
         record_locks_pass < 0 ? "mlibc POSIX record locks SKIP" :
                                 "mlibc POSIX record locks FAIL");
    int nofollow_pass = linux_nofollow_smoke();
    puts(nofollow_pass > 0 ? "mlibc O_NOFOLLOW symlink PASS" :
         nofollow_pass < 0 ? "mlibc O_NOFOLLOW symlink SKIP" :
                             "mlibc O_NOFOLLOW symlink FAIL");
    if (!linux_stack_limit_smoke()) {
        puts("mlibc initial stack limit FAIL");
        return 1;
    }
    puts("mlibc initial stack limit PASS");
    int mmap_limit_pass = linux_mmap_limit_smoke();
    static const char mmap_limit_ok[] = "mlibc mmap capacity and recovery PASS\n";
    static const char mmap_limit_fail[] = "mlibc mmap capacity and recovery FAIL\n";
    (void)write(STDOUT_FILENO, mmap_limit_pass ? mmap_limit_ok : mmap_limit_fail,
                mmap_limit_pass ? sizeof(mmap_limit_ok) - 1 : sizeof(mmap_limit_fail) - 1);
    if (!linux_scm_rights_smoke()) {
        puts("mlibc SCM_RIGHTS batches FAIL");
        return 1;
    }
    puts("mlibc SCM_RIGHTS batches PASS");
    int eventfd_poll_pass = linux_eventfd_poll_close_smoke();
    int epoll_poll_pass = linux_epoll_poll_smoke();
    static const char epoll_poll_ok[] = "mlibc epoll descriptor poll and select PASS\n";
    static const char epoll_poll_fail[] = "mlibc epoll descriptor poll and select FAIL\n";
    (void)write(STDOUT_FILENO, epoll_poll_pass ? epoll_poll_ok : epoll_poll_fail,
                epoll_poll_pass ? sizeof(epoll_poll_ok) - 1 : sizeof(epoll_poll_fail) - 1);
    static const char eventfd_poll_ok[] = "mlibc concurrent eventfd poll close PASS\n";
    static const char eventfd_poll_fail[] = "mlibc concurrent eventfd poll close FAIL\n";
    (void)write(STDOUT_FILENO, eventfd_poll_pass ? eventfd_poll_ok : eventfd_poll_fail,
                eventfd_poll_pass ? sizeof(eventfd_poll_ok) - 1 : sizeof(eventfd_poll_fail) - 1);
    int futex_pass = linux_futex_bitset_smoke();
    static const char futex_ok[] = "mlibc concurrent futex bitsets PASS\n";
    static const char futex_fail[] = "mlibc concurrent futex bitsets FAIL\n";
    (void)write(STDOUT_FILENO, futex_pass ? futex_ok : futex_fail,
                futex_pass ? sizeof(futex_ok) - 1 : sizeof(futex_fail) - 1);
    int vm_pass = linux_vm_compatibility();
    int many_pass = linux_many_mappings();
    int vfs_poll_pass = linux_vfs_poll_contention();
    static const char vfs_poll_ok[] = "mlibc concurrent VFS and poll PASS\n";
    static const char vfs_poll_fail[] = "mlibc concurrent VFS and poll FAIL\n";
    (void)write(STDOUT_FILENO, vfs_poll_pass ? vfs_poll_ok : vfs_poll_fail,
                vfs_poll_pass ? sizeof(vfs_poll_ok) - 1 : sizeof(vfs_poll_fail) - 1);
    static const char many_ok[] = "mlibc 1152 adjacent mmap intervals PASS\n";
    static const char many_fail[] = "mlibc 1152 adjacent mmap intervals FAIL\n";
    (void)write(STDOUT_FILENO, many_pass ? many_ok : many_fail,
                many_pass ? sizeof(many_ok) - 1 : sizeof(many_fail) - 1);
    int shared_pass = linux_shared_file_mapping();
    int lock_pass = linux_memory_lock_smoke();
    static const char lock_ok[] = "mlibc memory locking PASS\n";
    static const char lock_fail[] = "mlibc memory locking FAIL\n";
    (void)write(STDOUT_FILENO, lock_pass ? lock_ok : lock_fail,
                lock_pass ? sizeof(lock_ok) - 1 : sizeof(lock_fail) - 1);
    int dmabuf_pass = linux_dmabuf_export();
    static const char dma_ok[] = "mlibc udmabuf export PASS\n";
    static const char dma_fail[] = "mlibc udmabuf export FAIL\n";
    (void)write(STDOUT_FILENO, dmabuf_pass ? dma_ok : dma_fail,
                dmabuf_pass ? sizeof(dma_ok) - 1 : sizeof(dma_fail) - 1);
    int cache_pass = linux_cache_allocation(5488736);
    static const char cache_ok[] = "mlibc file allocation PASS\n";
    static const char cache_fail[] = "mlibc file allocation FAIL\n";
    (void)write(STDOUT_FILENO, cache_pass ? cache_ok : cache_fail,
                cache_pass ? sizeof(cache_ok) - 1 : sizeof(cache_fail) - 1);
    struct statfs cache_fs;
    int large_cache_pass = -1;
    if (statfs("/ext", &cache_fs) == 0 && cache_fs.f_bsize &&
        cache_fs.f_bavail >= (24U * 1024U * 1024U) / cache_fs.f_bsize)
        large_cache_pass = linux_cache_allocation(16875616);
    puts(large_cache_pass < 0 ? "mlibc large file allocation SKIP" :
         large_cache_pass ? "mlibc large file allocation PASS" :
                            "mlibc large file allocation FAIL");
    static const char vm_ok[] = "mlibc Linux VM compatibility PASS\n";
    static const char vm_fail[] = "mlibc Linux VM compatibility FAIL\n";
    (void)write(STDOUT_FILENO, vm_pass ? vm_ok : vm_fail,
                vm_pass ? sizeof(vm_ok) - 1 : sizeof(vm_fail) - 1);
    static const char shared_ok[] = "mlibc shared file mmap PASS\n";
    static const char shared_fail[] = "mlibc shared file mmap FAIL\n";
    (void)write(STDOUT_FILENO, shared_pass ? shared_ok : shared_fail,
                shared_pass ? sizeof(shared_ok) - 1 : sizeof(shared_fail) - 1);
    pthread_t return_worker;
    void *return_result = NULL;
    syscall_stress_t return_stress = {0};
    syscall_stress_worker_t return_args = {&return_stress, 1U};
    int return_pass = pthread_create(&return_worker, NULL, syscall_return_worker,
                                     &return_args) == 0;
    if (return_pass) {
        return_pass = syscall_return_stress(&return_stress, 0U);
        if (pthread_join(return_worker, &return_result) != 0 || !return_result)
            return_pass = 0;
    }
    static const char return_ok[] = "mlibc concurrent mmap syscall returns PASS\n";
    static const char return_fail[] = "mlibc concurrent mmap syscall returns FAIL\n";
    (void)write(STDOUT_FILENO, return_pass ? return_ok : return_fail,
                return_pass ? sizeof(return_ok) - 1 : sizeof(return_fail) - 1);
    static const char entered[] = "mlibc dynamic Linux main entered\n";
    static const char signalfd_ok[] = "mlibc signalfd blocked SIGUSR1 poll/read PASS\n";
    static const char signalfd_fail[] = "mlibc signalfd blocked SIGUSR1 poll/read FAIL\n";
    static const char tls_ok[] = "mlibc dynamic TLS PASS\n";
    static const char tls_fail[] = "mlibc dynamic TLS FAIL\n";
    static const char pthread_ok[] = "mlibc pthread + per-thread TLS PASS\n";
    static const char pthread_fail[] = "mlibc pthread + per-thread TLS FAIL\n";
    static const char socket_ok[] = "mlibc Linux socket + lwIP loopback PASS\n";
    static const char socket_fail[] = "mlibc Linux socket + lwIP loopback FAIL\n";
    static const char udp_ok[] = "mlibc UDP sendto/recvfrom loopback PASS\n";
    static const char udp_fail[] = "mlibc UDP sendto/recvfrom loopback FAIL\n";
    static const char stdio_ok[] = "mlibc stdio API PASS\n";
    static const char stdio_fail[] = "mlibc stdio API FAIL\n";
    static const char printf_ok[] = "mlibc printf API PASS\n";
    static const char printf_fail[] = "mlibc printf API FAIL\n";
    static const char fflush_ok[] = "mlibc fflush API PASS\n";
    static const char fflush_fail[] = "mlibc fflush API FAIL\n";
    static const char clock_ok[] = "mlibc clock_nanosleep PASS\n";
    static const char clock_fail[] = "mlibc clock_nanosleep FAIL\n";
    static const char nanosleep_ok[] =
        "mlibc nanosleep CLOCK_REALTIME relative PASS\n";
    static const char nanosleep_fail[] =
        "mlibc nanosleep CLOCK_REALTIME relative FAIL\n";
    static const char directory_fail[] =
        "mlibc getdents64 + filesystem directory FAIL\n";
    static const char directory_ok[] =
        "mlibc getdents64 + FatFs/lwext4 directories and fstat PASS\n";
    static const char openat_ok[] =
        "mlibc relative openat + lwext4 read PASS\n";
    static const char openat_fail[] =
        "mlibc relative openat + lwext4 read FAIL\n";
    static const char cwd_ok[] =
        "mlibc getcwd/chdir/fchdir PASS\n";
    static const char cwd_fail[] =
        "mlibc getcwd/chdir/fchdir FAIL\n";
    static const char mutation_ok[] =
        "mlibc FatFs/lwext4 create/write/fsync/read/rename/unlink PASS\n";
    static const char mutation_fail[] =
        "mlibc FatFs/lwext4 file mutation FAIL\n";
    static const char after_printf[] = "mlibc printf/fflush returned\n";
    (void)write(STDOUT_FILENO, entered, sizeof(entered) - 1);
    int signalfd_pass = linux_signalfd_blocked_signal_smoke() == 0;
    (void)write(STDOUT_FILENO, signalfd_pass ? signalfd_ok : signalfd_fail,
                signalfd_pass ? sizeof(signalfd_ok) - 1
                              : sizeof(signalfd_fail) - 1);
    struct timespec deadline;
    int clock_pass = clock_gettime(CLOCK_MONOTONIC, &deadline) == 0;
    if (clock_pass) {
        deadline.tv_nsec += 1000000;
        if (deadline.tv_nsec >= 1000000000) {
            ++deadline.tv_sec;
            deadline.tv_nsec -= 1000000000;
        }
        clock_pass = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME,
                                     &deadline, 0) == 0;
    }
    (void)write(STDOUT_FILENO, clock_pass ? clock_ok : clock_fail,
                clock_pass ? sizeof(clock_ok) - 1 : sizeof(clock_fail) - 1);
    struct timespec sleep_before;
    struct timespec sleep_after;
    struct timespec sleep_request = { .tv_sec = 0, .tv_nsec = 30000000L };
    int nanosleep_pass = clock_gettime(CLOCK_MONOTONIC, &sleep_before) == 0 &&
                         nanosleep(&sleep_request, 0) == 0 &&
                         clock_gettime(CLOCK_MONOTONIC, &sleep_after) == 0;
    if (nanosleep_pass) {
        int64_t elapsed_ns =
            (int64_t)(sleep_after.tv_sec - sleep_before.tv_sec) *
                1000000000LL +
            (int64_t)sleep_after.tv_nsec - (int64_t)sleep_before.tv_nsec;
        nanosleep_pass = elapsed_ns >= 20000000LL;
    }
    (void)write(STDOUT_FILENO,
                nanosleep_pass ? nanosleep_ok : nanosleep_fail,
                nanosleep_pass ? sizeof(nanosleep_ok) - 1
                               : sizeof(nanosleep_fail) - 1);
    int fat_directory_status = directory_pass("/", "README.TXT");
    int ext_directory_status = directory_pass("/ext", "README.TXT");
    int directory_passed = fat_directory_status == 0 &&
                           ext_directory_status == 0;
    if (!directory_passed)
        printf("mlibc directory diagnostic: fat=%d ext=%d errno=%d\n",
               fat_directory_status, ext_directory_status, errno);
    if (directory_passed) {
        (void)write(STDOUT_FILENO, directory_ok, sizeof(directory_ok) - 1);
    } else {
        (void)write(STDOUT_FILENO, directory_fail,
                    sizeof(directory_fail) - 1);
    }
    int openat_status = relative_openat_pass();
    int openat_passed = openat_status == 0;
    if (!openat_passed)
        printf("mlibc relative openat diagnostic: status=%d errno=%d\n",
               openat_status, errno);
    (void)write(STDOUT_FILENO, openat_passed ? openat_ok : openat_fail,
                openat_passed ? sizeof(openat_ok) - 1
                              : sizeof(openat_fail) - 1);
    int cwd_status = working_directory_pass();
    int cwd_passed = cwd_status == 0;
    if (!cwd_passed)
        printf("mlibc working-directory diagnostic: status=%d errno=%d\n",
               cwd_status, errno);
    (void)write(STDOUT_FILENO, cwd_passed ? cwd_ok : cwd_fail,
                cwd_passed ? sizeof(cwd_ok) - 1 : sizeof(cwd_fail) - 1);
    int fat_mutation_status = file_mutation_pass("/mlibc");
    int ext_mutation_status = file_mutation_pass("/ext/mlibc-dir");
    int mutation_passed = fat_mutation_status == 0 &&
                          ext_mutation_status == 0;
    if (!mutation_passed)
        printf("mlibc file-mutation diagnostic: fat=%d ext=%d errno=%d\n",
               fat_mutation_status, ext_mutation_status, errno);
    (void)write(STDOUT_FILENO, mutation_passed ? mutation_ok : mutation_fail,
                mutation_passed ? sizeof(mutation_ok) - 1
                                : sizeof(mutation_fail) - 1);
    ++tls_counter;
    if (tls_counter == 8)
        (void)write(STDOUT_FILENO, tls_ok, sizeof(tls_ok) - 1);
    else
        (void)write(STDOUT_FILENO, tls_fail, sizeof(tls_fail) - 1);
    pthread_t worker;
    void *worker_result = 0;
    int create_result = pthread_create(&worker, 0, thread_main, 0);
    int sync_result = create_result;
    if (create_result == 0) {
        pthread_mutex_lock(&sync_lock);
        while (!worker_ready) {
            int wait_result = pthread_cond_wait(&sync_cond, &sync_lock);
            if (wait_result != 0) {
                sync_result = wait_result;
                break;
            }
        }
        pthread_mutex_unlock(&sync_lock);
    }
    int socket_pass = 0;
    if (create_result == 0 && worker_ready && server_result == 0) {
        int client = socket(AF_INET, SOCK_STREAM, 0);
        struct sockaddr_in address = {0};
        address.sin_family = AF_INET;
        address.sin_port = htons(LOOPBACK_PORT);
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        struct sockaddr_in local = {0};
        socklen_t local_length = sizeof(local);
        char response[4];
        if (client < 0) {
            client_stage = 7;
            client_errno = errno;
        } else if (!socket_fstat_pass(client)) {
            client_stage = 16;
            client_errno = errno;
        } else if (connect(client, (const struct sockaddr *)&address,
                           sizeof(address)) != 0) {
            client_stage = 8;
            client_errno = errno;
        } else if (getsockname(client, (struct sockaddr *)&local,
                               &local_length) != 0 ||
                   local_length != sizeof(local) ||
                   local.sin_family != AF_INET || local.sin_port == 0 ||
                   local.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) {
            client_stage = 13;
            client_errno = errno;
        } else {
            struct pollfd readiness = {0};
            readiness.fd = client;
            readiness.events = POLLIN;
            int empty_poll = poll(&readiness, 1, 0);
            if (empty_poll != 0 || readiness.revents != 0) {
                client_stage = 14;
                client_errno = errno;
            } else {
                struct iovec request[2] = {
                    { .iov_base = (void *)"pi", .iov_len = 2 },
                    { .iov_base = (void *)"ng", .iov_len = 2 },
                };
                if (writev(client, request, 2) != 4) {
                client_stage = 9;
                client_errno = errno;
                } else {
                readiness.revents = 0;
                int ready = poll(&readiness, 1, 10000);
                if (ready != 1 || !(readiness.revents & POLLIN)) {
                    client_stage = 15;
                    client_errno = errno;
                } else if (read_exact(client, response, sizeof(response)) != 0) {
                    client_stage = 10;
                    client_errno = errno;
                } else if (response[0] == 'p' && response[1] == 'o' &&
                           response[2] == 'n' && response[3] == 'g') {
                    socket_pass = 1;
                } else {
                    client_stage = 11;
                }
                }
            }
        }
        if (client >= 0) close(client);
    }
    int join_result = create_result == 0
        ? pthread_join(worker, &worker_result) : -1;
    int pthread_pass = create_result == 0 && sync_result == 0 &&
        worker_ready && join_result == 0 &&
        (unsigned long)worker_result == 8 && tls_counter == 8;
    if (join_result == 0 && server_result != 1) socket_pass = 0;
    if (!socket_pass)
        printf("socket diagnostic: client=%d/%d server=%d/%d result=%d\n",
               client_stage, client_errno, server_stage, server_errno,
               server_result);
    (void)write(STDOUT_FILENO,
                socket_pass ? socket_ok : socket_fail,
                socket_pass ? sizeof(socket_ok) - 1
                            : sizeof(socket_fail) - 1);
    (void)write(STDOUT_FILENO,
                pthread_pass ? pthread_ok : pthread_fail,
                pthread_pass ? sizeof(pthread_ok) - 1
                             : sizeof(pthread_fail) - 1);
    int udp_status = udp_loopback_pass();
    int udp_pass = udp_status == 0;
    if (!udp_pass)
        printf("UDP socket diagnostic: stage=%d errno=%d\n",
               udp_status, errno);
    (void)write(STDOUT_FILENO, udp_pass ? udp_ok : udp_fail,
                udp_pass ? sizeof(udp_ok) - 1 : sizeof(udp_fail) - 1);
    int print_result = printf(
        "mlibc dynamic Linux program started, pid=%ld tls=%u\n",
        (long)getpid(), tls_counter);
    int flush_result = fflush(stdout);
    (void)write(STDOUT_FILENO,
                print_result > 0 ? printf_ok : printf_fail,
                print_result > 0 ? sizeof(printf_ok) - 1
                                 : sizeof(printf_fail) - 1);
    (void)write(STDOUT_FILENO,
                flush_result == 0 ? fflush_ok : fflush_fail,
                flush_result == 0 ? sizeof(fflush_ok) - 1
                                  : sizeof(fflush_fail) - 1);
    (void)write(STDOUT_FILENO,
                print_result > 0 && flush_result == 0 ? stdio_ok : stdio_fail,
                print_result > 0 && flush_result == 0
                    ? sizeof(stdio_ok) - 1 : sizeof(stdio_fail) - 1);
    (void)write(STDOUT_FILENO, after_printf, sizeof(after_printf) - 1);
    return large_cache_pass != 0 && record_locks_pass != 0 && nofollow_pass != 0 && epoll_poll_pass && eventfd_poll_pass && mmap_limit_pass && vfs_poll_pass && many_pass && vm_pass && shared_pass && cache_pass && lock_pass && dmabuf_pass &&
                   return_pass && signalfd_pass && pthread_pass && socket_pass && udp_pass && clock_pass && directory_passed &&
                   openat_passed && cwd_passed
                   && mutation_passed && noreplace_ok
        ? 0 : 1;
}
