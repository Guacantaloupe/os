/*
 * Guest-side I/O microbenchmark for the W3 startup-performance investigation.
 *
 * Runs as the OS Linux smoke module on a fresh baseline data disk. It is
 * read-only with respect to /data; the only writes are /tmp files (tmpfs) plus
 * the /tmp copy of an existing Wine file used for the comparison.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define WINE_X64 "/data/system/wine/11.0/lib/wine/x86_64-windows"
#define KERNEL32_DATA WINE_X64 "/kernel32.dll"
#define SHELL32_DATA WINE_X64 "/shell32.dll"
#define BENCH_TMP_DIR "/tmp/guest-io-bench"
#define KERNEL32_TMP BENCH_TMP_DIR "/kernel32.dll"
#define BENCH_TMP_64K BENCH_TMP_DIR "/bench-64k.bin"
#define BENCH_TMP_1M BENCH_TMP_DIR "/bench-1m.bin"
#define MISSING_PREFIX_DATA \
    "/data/users/w3/wineprefixes/w3/drive_c/windows/system32/kernel32.dll"
#define MISSING_PREFIX_TMP \
    BENCH_TMP_DIR "/wineprefix/drive_c/windows/system32/kernel32.dll"
#define MISSING_FILE_DATA WINE_X64 "/no-such-bench-file.dll"
#define MISSING_FILE_TMP BENCH_TMP_DIR "/no-such-bench-file.dll"

#define CHUNK (64u * 1024u)
#define ITER_FILE 2
#define ITER_MISSING 5
#define ITER_RTT 500

static unsigned char g_buf[1024u * 1024u];

static uint64_t now_ns(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        printf("BENCH clock_gettime_failed errno=%d\n", errno);
        fflush(stdout);
        return 0;
    }
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static double to_us(uint64_t ns)
{
    return (double)ns / 1000.0;
}

static int write_full(int fd, const void *buffer, size_t length)
{
    const unsigned char *p = buffer;
    size_t done = 0;

    while (done < length) {
        ssize_t n = write(fd, p + done, length - done);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (n == 0)
            return -1;
        done += (size_t)n;
    }
    return 0;
}

static ssize_t read_full(int fd, void *buffer, size_t length)
{
    unsigned char *p = buffer;
    size_t done = 0;

    while (done < length) {
        ssize_t n = read(fd, p + done, length - done);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (n == 0)
            break;
        done += (size_t)n;
    }
    return (ssize_t)done;
}

static void stats(const char *label, const char *metric, const uint64_t *values,
                  int count)
{
    uint64_t minimum, maximum, sum = 0;
    int i;

    if (count <= 0) {
        printf("BENCH STAT label=%s metric=%s n=0\n", label, metric);
        fflush(stdout);
        return;
    }
    minimum = maximum = values[0];
    for (i = 0; i < count; i++) {
        if (values[i] < minimum)
            minimum = values[i];
        if (values[i] > maximum)
            maximum = values[i];
        sum += values[i];
    }
    printf("BENCH STAT label=%s metric=%s n=%d min_us=%.3f avg_us=%.3f "
           "max_us=%.3f\n",
           label, metric, count, to_us(minimum),
           to_us(sum / (uint64_t)count), to_us(maximum));
    fflush(stdout);
}

static void measure_full_file(const char *label, const char *path)
{
    uint64_t open_values[ITER_FILE], read_values[ITER_FILE],
        total_values[ITER_FILE];
    int count = 0, iter;

    for (iter = 0; iter < ITER_FILE; iter++) {
        uint64_t t0, t1, t2;
        int fd, read_error = 0;
        size_t bytes = 0;
        ssize_t n;

        t0 = now_ns();
        fd = open(path, O_RDONLY);
        t1 = now_ns();
        if (fd < 0) {
            printf("BENCH ITER label=%s iter=%d path=%s open_us=%.3f "
                   "read_us=-1 total_us=%.3f bytes=0 rc=-1 errno=%d\n",
                   label, iter + 1, path, to_us(t1 - t0), to_us(t1 - t0),
                   errno);
            fflush(stdout);
            continue;
        }
        do {
            n = read(fd, g_buf, CHUNK);
            if (n < 0) {
                if (errno == EINTR)
                    continue;
                read_error = errno;
                break;
            }
            if (n == 0)
                break;
            bytes += (size_t)n;
        } while (1);
        t2 = now_ns();
        close(fd);
        printf("BENCH ITER label=%s iter=%d path=%s open_us=%.3f "
               "read_us=%.3f total_us=%.3f bytes=%zu rc=%d errno=%d\n",
               label, iter + 1, path, to_us(t1 - t0), to_us(t2 - t1),
               to_us(t2 - t0), bytes, read_error ? -1 : 0, read_error);
        fflush(stdout);
        if (!read_error) {
            open_values[count] = t1 - t0;
            read_values[count] = t2 - t1;
            total_values[count] = t2 - t0;
            count++;
        }
    }
    stats(label, "open", open_values, count);
    stats(label, "read", read_values, count);
    stats(label, "total", total_values, count);
}

static void measure_single_read(const char *label, const char *path,
                                size_t request)
{
    uint64_t open_values[ITER_FILE], read_values[ITER_FILE],
        total_values[ITER_FILE];
    int count = 0, iter;

    for (iter = 0; iter < ITER_FILE; iter++) {
        uint64_t t0, t1, t2;
        int fd;
        ssize_t n;

        t0 = now_ns();
        fd = open(path, O_RDONLY);
        t1 = now_ns();
        if (fd < 0) {
            printf("BENCH ITER label=%s iter=%d path=%s request=%zu "
                   "open_us=%.3f read_us=-1 total_us=%.3f bytes_read=-1 "
                   "rc=-1 errno=%d\n",
                   label, iter + 1, path, request, to_us(t1 - t0),
                   to_us(t1 - t0), errno);
            fflush(stdout);
            continue;
        }
        n = read(fd, g_buf, request);
        t2 = now_ns();
        printf("BENCH ITER label=%s iter=%d path=%s request=%zu "
               "open_us=%.3f read_us=%.3f total_us=%.3f bytes_read=%zd "
               "rc=%d errno=%d\n",
               label, iter + 1, path, request, to_us(t1 - t0),
               to_us(t2 - t1), to_us(t2 - t0), n, n < 0 ? -1 : 0,
               n < 0 ? errno : 0);
        fflush(stdout);
        close(fd);
        if (n > 0) {
            open_values[count] = t1 - t0;
            read_values[count] = t2 - t1;
            total_values[count] = t2 - t0;
            count++;
        }
    }
    stats(label, "open", open_values, count);
    stats(label, "read", read_values, count);
    stats(label, "total", total_values, count);
}

static void measure_chunked_read(const char *label, const char *path,
                                 size_t total_request, size_t chunk_request)
{
    uint64_t open_values[ITER_FILE], read_values[ITER_FILE],
        total_values[ITER_FILE];
    int count = 0, iter;

    for (iter = 0; iter < ITER_FILE; iter++) {
        uint64_t t0, t1, t2;
        int fd, read_error = 0;
        size_t done = 0;
        ssize_t n;

        t0 = now_ns();
        fd = open(path, O_RDONLY);
        t1 = now_ns();
        if (fd < 0) {
            printf("BENCH ITER label=%s iter=%d path=%s request=%zu "
                   "chunk=%zu open_us=%.3f read_us=-1 total_us=%.3f "
                   "bytes=%zu rc=-1 errno=%d\n",
                   label, iter + 1, path, total_request, chunk_request,
                   to_us(t1 - t0), to_us(t1 - t0), done, errno);
            fflush(stdout);
            continue;
        }
        while (done < total_request) {
            size_t want = total_request - done;
            if (want > chunk_request)
                want = chunk_request;
            n = read(fd, g_buf, want);
            if (n < 0) {
                if (errno == EINTR)
                    continue;
                read_error = errno;
                break;
            }
            if (n == 0)
                break;
            done += (size_t)n;
        }
        t2 = now_ns();
        close(fd);
        printf("BENCH ITER label=%s iter=%d path=%s request=%zu chunk=%zu "
               "open_us=%.3f read_us=%.3f total_us=%.3f bytes=%zu rc=%d "
               "errno=%d\n",
               label, iter + 1, path, total_request, chunk_request,
               to_us(t1 - t0), to_us(t2 - t1), to_us(t2 - t0), done,
               read_error ? -1 : 0, read_error);
        fflush(stdout);
        if (!read_error) {
            open_values[count] = t1 - t0;
            read_values[count] = t2 - t1;
            total_values[count] = t2 - t0;
            count++;
        }
    }
    stats(label, "open", open_values, count);
    stats(label, "read", read_values, count);
    stats(label, "total", total_values, count);
}

static void measure_missing_open(const char *label, const char *path)
{
    uint64_t open_values[ITER_MISSING];
    int count = 0, opened = 0, iter;

    for (iter = 0; iter < ITER_MISSING; iter++) {
        uint64_t t0, t1;
        int fd, error;

        t0 = now_ns();
        fd = open(path, O_RDONLY);
        t1 = now_ns();
        error = errno;
        if (fd >= 0) {
            close(fd);
            opened++;
        }
        printf("BENCH ITER label=%s iter=%d path=%s open_us=%.3f "
               "opened=%d errno=%d\n",
               label, iter + 1, path, to_us(t1 - t0), fd >= 0 ? 1 : 0,
               error);
        fflush(stdout);
        if (fd < 0) {
            open_values[count] = t1 - t0;
            count++;
        }
    }
    printf("BENCH OPEN result label=%s opened=%d missing=%d\n", label, opened,
           ITER_MISSING - opened);
    fflush(stdout);
    stats(label, "open", open_values, count);
}

static int copy_file(const char *source, const char *destination)
{
    uint64_t t0, t1;
    int in, out, error = 0;
    size_t bytes = 0;
    ssize_t n;

    t0 = now_ns();
    in = open(source, O_RDONLY);
    if (in < 0) {
        printf("BENCH COPY source=%s destination=%s rc=-1 errno=%d\n", source,
               destination, errno);
        fflush(stdout);
        return -1;
    }
    out = open(destination, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out < 0) {
        error = errno;
        close(in);
        printf("BENCH COPY source=%s destination=%s rc=-1 errno=%d\n", source,
               destination, error);
        fflush(stdout);
        return -1;
    }
    do {
        n = read(in, g_buf, CHUNK);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            error = errno;
            break;
        }
        if (n == 0)
            break;
        if (write_full(out, g_buf, (size_t)n) != 0) {
            error = errno;
            break;
        }
        bytes += (size_t)n;
    } while (1);
    t1 = now_ns();
    close(in);
    close(out);
    printf("BENCH COPY source=%s destination=%s bytes=%zu total_us=%.3f "
           "rc=%d errno=%d\n",
           source, destination, bytes, to_us(t1 - t0), error ? -1 : 0, error);
    fflush(stdout);
    return error ? -1 : 0;
}

static int create_test_file(const char *path, size_t size)
{
    uint64_t t0, t1;
    int fd, error = 0;
    size_t done = 0;

    memset(g_buf, 0x5a, CHUNK);
    t0 = now_ns();
    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        printf("BENCH CREATE path=%s size=%zu rc=-1 errno=%d\n", path, size,
               errno);
        fflush(stdout);
        return -1;
    }
    while (done < size) {
        size_t want = size - done;
        if (want > CHUNK)
            want = CHUNK;
        if (write_full(fd, g_buf, want) != 0) {
            error = errno;
            break;
        }
        done += want;
    }
    t1 = now_ns();
    close(fd);
    printf("BENCH CREATE path=%s size=%zu total_us=%.3f rc=%d errno=%d\n",
           path, size, to_us(t1 - t0), error ? -1 : 0, error);
    fflush(stdout);
    return error ? -1 : 0;
}

static void pipe_roundtrip(int iterations)
{
    int incoming[2], outgoing[2];
    uint64_t t0, t1;
    int iter, ok = 1;
    pid_t pid;

    if (pipe(incoming) != 0 || pipe(outgoing) != 0) {
        printf("BENCH RTT kind=pipe iters=%d rc=-1 errno=%d stage=pipe\n",
               iterations, errno);
        fflush(stdout);
        return;
    }
    fflush(stdout);
    pid = fork();
    if (pid < 0) {
        printf("BENCH RTT kind=pipe iters=%d rc=-1 errno=%d stage=fork\n",
               iterations, errno);
        fflush(stdout);
        close(incoming[0]);
        close(incoming[1]);
        close(outgoing[0]);
        close(outgoing[1]);
        return;
    }
    if (pid == 0) {
        char byte;
        close(incoming[1]);
        close(outgoing[0]);
        for (iter = 0; iter < iterations; iter++) {
            if (read_full(incoming[0], &byte, 1) != 1)
                _exit(2);
            if (write_full(outgoing[1], &byte, 1) != 0)
                _exit(3);
        }
        _exit(0);
    }
    close(incoming[0]);
    close(outgoing[1]);
    t0 = now_ns();
    for (iter = 0; iter < iterations; iter++) {
        char byte = 'I';
        if (write_full(incoming[1], &byte, 1) != 0) {
            ok = 0;
            break;
        }
        if (read_full(outgoing[0], &byte, 1) != 1) {
            ok = 0;
            break;
        }
    }
    t1 = now_ns();
    close(incoming[1]);
    close(outgoing[0]);
    {
        int status = 0;
        waitpid(pid, &status, 0);
        printf("BENCH RTT kind=pipe iters=%d completed=%d total_us=%.3f "
               "avg_us=%.3f child_status=0x%x\n",
               iterations, ok ? iterations : 0, to_us(t1 - t0),
               to_us(t1 - t0) / (double)iterations, status);
        fflush(stdout);
    }
}

static void socket_roundtrip(int iterations)
{
    int pair[2];
    uint64_t t0, t1;
    int iter, ok = 1;
    pid_t pid;

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0) {
        printf("BENCH RTT kind=socketpair iters=%d rc=-1 errno=%d "
               "stage=socketpair\n",
               iterations, errno);
        fflush(stdout);
        return;
    }
    fflush(stdout);
    pid = fork();
    if (pid < 0) {
        printf("BENCH RTT kind=socketpair iters=%d rc=-1 errno=%d "
               "stage=fork\n",
               iterations, errno);
        fflush(stdout);
        close(pair[0]);
        close(pair[1]);
        return;
    }
    if (pid == 0) {
        char byte;
        close(pair[0]);
        for (iter = 0; iter < iterations; iter++) {
            if (read_full(pair[1], &byte, 1) != 1)
                _exit(2);
            if (write_full(pair[1], &byte, 1) != 0)
                _exit(3);
        }
        _exit(0);
    }
    close(pair[1]);
    t0 = now_ns();
    for (iter = 0; iter < iterations; iter++) {
        char byte = 'S';
        if (write_full(pair[0], &byte, 1) != 0) {
            ok = 0;
            break;
        }
        if (read_full(pair[0], &byte, 1) != 1) {
            ok = 0;
            break;
        }
    }
    t1 = now_ns();
    close(pair[0]);
    {
        int status = 0;
        waitpid(pid, &status, 0);
        printf("BENCH RTT kind=socketpair iters=%d completed=%d "
               "total_us=%.3f avg_us=%.3f child_status=0x%x\n",
               iterations, ok ? iterations : 0, to_us(t1 - t0),
               to_us(t1 - t0) / (double)iterations, status);
        fflush(stdout);
    }
}

int main(void)
{
    struct timespec resolution;

    setvbuf(stdout, NULL, _IONBF, 0);
    signal(SIGPIPE, SIG_IGN);

    printf("GUEST-IO-BENCH: begin\n");
    if (clock_getres(CLOCK_MONOTONIC, &resolution) == 0)
        printf("BENCH clock_res_ns=%ld\n",
               (long)resolution.tv_sec * 1000000000L + (long)resolution.tv_nsec);
    else
        printf("BENCH clock_res unavailable errno=%d\n", errno);
    printf("BENCH config file_iterations=%d missing_iterations=%d "
           "rtt_iterations=%d\n",
           ITER_FILE, ITER_MISSING, ITER_RTT);
    fflush(stdout);

    if (mkdir(BENCH_TMP_DIR, 0755) != 0 && errno != EEXIST) {
        printf("BENCH mkdir path=%s rc=-1 errno=%d\n", BENCH_TMP_DIR, errno);
        fflush(stdout);
    }

    copy_file(KERNEL32_DATA, KERNEL32_TMP);
    create_test_file(BENCH_TMP_64K, 64u * 1024u);
    create_test_file(BENCH_TMP_1M, 1024u * 1024u);

    measure_full_file("kernel32-full-data", KERNEL32_DATA);
    measure_full_file("kernel32-full-tmp", KERNEL32_TMP);

    measure_single_read("read64k-data", SHELL32_DATA, 64u * 1024u);
    measure_single_read("read64k-tmp", BENCH_TMP_64K, 64u * 1024u);
    measure_single_read("read1m-data", SHELL32_DATA, 1024u * 1024u);
    measure_single_read("read1m-tmp", BENCH_TMP_1M, 1024u * 1024u);

    measure_chunked_read("chunk64k1m-data", SHELL32_DATA, 1024u * 1024u,
                         64u * 1024u);
    measure_chunked_read("chunk64k1m-tmp", BENCH_TMP_1M, 1024u * 1024u,
                         64u * 1024u);

    measure_missing_open("missing-prefix-data", MISSING_PREFIX_DATA);
    measure_missing_open("missing-prefix-tmp", MISSING_PREFIX_TMP);
    measure_missing_open("missing-file-data", MISSING_FILE_DATA);
    measure_missing_open("missing-file-tmp", MISSING_FILE_TMP);

    pipe_roundtrip(ITER_RTT);
    socket_roundtrip(ITER_RTT);

    printf("GUEST-IO-BENCH: done\n");
    fflush(stdout);
    return 0;
}
