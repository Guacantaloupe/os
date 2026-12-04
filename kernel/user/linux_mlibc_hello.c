#define _GNU_SOURCE
#include <stdio.h>
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <pthread.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdint.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>
#include "linux_signalfd_smoke.h"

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

int main(void) {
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
                int ready = poll(&readiness, 1, 1000);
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
    return signalfd_pass && pthread_pass && socket_pass && udp_pass && clock_pass && directory_passed &&
                   openat_passed && cwd_passed
                   && mutation_passed
        ? 0 : 1;
}
