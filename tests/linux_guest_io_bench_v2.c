/*
 * Guest-side mmap+touch microbenchmark (v2) for the W3 startup-performance
 * investigation.
 *
 * Wine image sections are loaded via MAP_PRIVATE file mappings and page-fault
 * driven reads, not via a single large read(). This v2 measures that path on
 * the baseline /data files versus synthetic /tmp files of the same size. It is
 * read-only with respect to /data; only /tmp tmpfs files are created.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define WINE_X64 "/data/system/wine/11.0/lib/wine/x86_64-windows"
#define KERNEL32_DATA WINE_X64 "/kernel32.dll"
#define SHELL32_DATA WINE_X64 "/shell32.dll"
#define BENCH_TMP_DIR "/tmp/guest-io-bench-v2"
#define TMP_KERNEL32 BENCH_TMP_DIR "/kernel32-557k.bin"
#define TMP_1M BENCH_TMP_DIR "/one-mib.bin"

#define KERNEL32_LENGTH 557056u
#define MIB_LENGTH (1024u * 1024u)
#define PAGE_SIZE 4096u
#define ITER_MMAP 2

static unsigned char g_write_buf[64u * 1024u];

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

static void stats(const char *label, const char *metric,
                  const uint64_t *values, int count)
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

static int create_test_file(const char *path, size_t size)
{
    uint64_t t0, t1;
    int fd, error = 0;
    size_t done = 0;

    memset(g_write_buf, 0x5a, sizeof(g_write_buf));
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
        if (want > sizeof(g_write_buf))
            want = sizeof(g_write_buf);
        if (write_full(fd, g_write_buf, want) != 0) {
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

static void measure_mmap_touch(const char *label, const char *path,
                               size_t length)
{
    uint64_t open_values[ITER_MMAP], mmap_values[ITER_MMAP],
        touch_values[ITER_MMAP], total_values[ITER_MMAP];
    int count = 0, iter;

    printf("BENCH MMAP START label=%s path=%s length=%zu pages=%zu\n", label,
           path, length, (length + PAGE_SIZE - 1u) / PAGE_SIZE);
    fflush(stdout);

    for (iter = 0; iter < ITER_MMAP; iter++) {
        uint64_t t0, t1, t2, t3;
        int fd;
        void *map;
        const volatile unsigned char *p;
        unsigned char checksum = 0;
        size_t offset;

        printf("BENCH MMAP RUN label=%s iter=%d\n", label, iter + 1);
        fflush(stdout);

        t0 = now_ns();
        fd = open(path, O_RDONLY);
        t1 = now_ns();
        if (fd < 0) {
            printf("BENCH MMAP ITER label=%s iter=%d path=%s length=%zu "
                   "open_us=%.3f mmap_us=-1 touch_us=-1 total_us=%.3f "
                   "rc=-1 errno=%d\n",
                   label, iter + 1, path, length, to_us(t1 - t0),
                   to_us(t1 - t0), errno);
            fflush(stdout);
            continue;
        }
        map = mmap(NULL, length, PROT_READ, MAP_PRIVATE, fd, 0);
        t2 = now_ns();
        if (map == MAP_FAILED) {
            int error = errno;
            printf("BENCH MMAP ITER label=%s iter=%d path=%s length=%zu "
                   "open_us=%.3f mmap_us=-1 touch_us=-1 total_us=%.3f "
                   "rc=-1 errno=%d\n",
                   label, iter + 1, path, length, to_us(t1 - t0),
                   to_us(t2 - t0), error);
            fflush(stdout);
            close(fd);
            continue;
        }
        p = map;
        for (offset = 0; offset < length; offset += PAGE_SIZE)
            checksum ^= p[offset];
        t3 = now_ns();
        printf("BENCH MMAP ITER label=%s iter=%d path=%s length=%zu "
               "open_us=%.3f mmap_us=%.3f touch_us=%.3f total_us=%.3f "
               "pages=%zu checksum=%u rc=0\n",
               label, iter + 1, path, length, to_us(t1 - t0),
               to_us(t2 - t1), to_us(t3 - t2), to_us(t3 - t0),
               (length + PAGE_SIZE - 1u) / PAGE_SIZE, checksum);
        fflush(stdout);
        open_values[count] = t1 - t0;
        mmap_values[count] = t2 - t1;
        touch_values[count] = t3 - t2;
        total_values[count] = t3 - t0;
        count++;
        munmap(map, length);
        close(fd);
    }
    stats(label, "open", open_values, count);
    stats(label, "mmap", mmap_values, count);
    stats(label, "touch", touch_values, count);
    stats(label, "total", total_values, count);
}

int main(void)
{
    struct timespec resolution;

    setvbuf(stdout, NULL, _IONBF, 0);
    signal(SIGPIPE, SIG_IGN);

    printf("GUEST-IO-BENCH-V2: begin\n");
    if (clock_getres(CLOCK_MONOTONIC, &resolution) == 0)
        printf("BENCH clock_res_ns=%ld\n",
               (long)resolution.tv_sec * 1000000000L + (long)resolution.tv_nsec);
    else
        printf("BENCH clock_res unavailable errno=%d\n", errno);
    printf("BENCH config map_iterations=%d page_size=%u "
           "kernel32_length=%u mib_length=%u\n",
           ITER_MMAP, PAGE_SIZE, KERNEL32_LENGTH, MIB_LENGTH);
    fflush(stdout);

    if (mkdir(BENCH_TMP_DIR, 0755) != 0 && errno != EEXIST) {
        printf("BENCH mkdir path=%s rc=-1 errno=%d\n", BENCH_TMP_DIR, errno);
        fflush(stdout);
    }

    create_test_file(TMP_KERNEL32, KERNEL32_LENGTH);
    create_test_file(TMP_1M, MIB_LENGTH);

    measure_mmap_touch("mmap557k-data", KERNEL32_DATA, KERNEL32_LENGTH);
    measure_mmap_touch("mmap557k-tmp", TMP_KERNEL32, KERNEL32_LENGTH);
    measure_mmap_touch("mmap1m-data", SHELL32_DATA, MIB_LENGTH);
    measure_mmap_touch("mmap1m-tmp", TMP_1M, MIB_LENGTH);

    printf("GUEST-IO-BENCH-V2: done\n");
    fflush(stdout);
    return 0;
}
