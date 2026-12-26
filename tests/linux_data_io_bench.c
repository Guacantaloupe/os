/*
 * Data-disk write benchmark for the lwext4 per-bwrite flush fix.
 * Runs as linux:smoke with a data disk mounted at /data. Writes 560 KiB to
 * /ext and /data in 64 KiB calls, then ten 36 KiB files on /data. The serial
 * `io-bench:` markers are the comparison points; no timing assertion is made.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static double now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0.0;
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

static int write_chunks(const char *path, size_t total, size_t chunk) {
    static unsigned char data[65536];
    int fd;
    size_t done = 0;
    memset(data, 0x5a, sizeof(data));
    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) return -1;
    while (done < total) {
        size_t want = total - done;
        ssize_t n;
        if (want > chunk) want = chunk;
        n = write(fd, data, want);
        if (n <= 0) {
            close(fd);
            return -1;
        }
        done += (size_t)n;
    }
    close(fd);
    return 0;
}

static void one(const char *label, const char *path, size_t total, size_t chunk) {
    double a, b;
    int rc;
    a = now_ms();
    rc = write_chunks(path, total, chunk);
    b = now_ms();
    printf("io-bench: %s write path=%s bytes=%zu chunk=%zu rc=%d elapsed_ms=%.1f\n",
           label, path, total, chunk, rc, b - a);
    fflush(stdout);
    if (rc == 0) {
        int fd = open(path, O_RDONLY);
        unsigned char buf[65536];
        size_t got = 0;
        if (fd >= 0) {
            a = now_ms();
            for (;;) {
                ssize_t n = read(fd, buf, sizeof(buf));
                if (n <= 0) break;
                got += (size_t)n;
            }
            close(fd);
            b = now_ms();
            printf("io-bench: %s read bytes=%zu elapsed_ms=%.1f\n",
                   label, got, b - a);
            fflush(stdout);
        }
        unlink(path);
    }
}

int main(void) {
    int i;
    printf("io-bench: start\n");
    fflush(stdout);
    one("ext-large", "/ext/io-bench.tmp", 560 * 1024, 64 * 1024);
    one("data-large", "/data/io-bench.tmp", 560 * 1024, 64 * 1024);
    for (i = 0; i < 10; i++) {
        char path[128];
        snprintf(path, sizeof(path), "/data/io-bench-%d.tmp", i);
        one("data-files", path, 36 * 1024, 36 * 1024);
    }
    one("ext-files", "/ext/io-bench.tmp", 36 * 1024, 36 * 1024);
    printf("io-bench: RESULT DONE\n");
    fflush(stdout);
    return 0;
}
