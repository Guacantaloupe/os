#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

/* Dynamic glibc probe for the bounded x86-64 /proc and /dev/null surface. */

static void write_line(const char *text, size_t length) {
    while (length) {
        ssize_t written = write(1, text, length);
        if (written <= 0) break;
        text += (size_t)written;
        length -= (size_t)written;
    }
}

static void marker_pause(void) {
    struct timespec pause = { .tv_sec = 0, .tv_nsec = 30000000L };
    (void)nanosleep(&pause, NULL);
}

static void marker(const char *text) {
    write_line(text, strlen(text));
    marker_pause();
}

static void fail_at(const char *where, long long value) {
    char line[256];
    int length = snprintf(line, sizeof(line),
                          "glibc proc probe: FAIL at %s value=%lld errno=%d\n",
                          where, value, errno);
    if (length > 0) write_line(line, (size_t)length);
    _exit(1);
}

typedef struct {
    unsigned long long pid;
    char state;
    unsigned long long threads;
    unsigned long long utime;
    unsigned long long stime;
    unsigned long long vsize;
    unsigned long long rss;
} proc_stat_fields_t;

static int parse_stat_line(char *line, proc_stat_fields_t *fields) {
    if (!line || !fields) return 0;
    char *end = NULL;
    errno = 0;
    unsigned long long pid = strtoull(line, &end, 10);
    if (errno || end == line || *end != ' ') return 0;
    char *close = strrchr(line, ')');
    if (!close) return 0;
    char state = 0;
    unsigned long long values[21] = {0};
    int got = sscanf(close + 1,
        " %c %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu "
        "%llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu",
        &state,
        &values[0], &values[1], &values[2], &values[3], &values[4],
        &values[5], &values[6], &values[7], &values[8], &values[9],
        &values[10], &values[11], &values[12], &values[13], &values[14],
        &values[15], &values[16], &values[17], &values[18], &values[19],
        &values[20]);
    if (got != 22) return 0;
    fields->pid = pid;
    fields->state = state;
    fields->threads = values[16];
    fields->utime = values[10];
    fields->stime = values[11];
    fields->vsize = values[19];
    fields->rss = values[20];
    return 1;
}

static int read_first_line(const char *path, char *line, size_t capacity) {
    FILE *file = fopen(path, "r");
    if (!file) return 0;
    int ok = fgets(line, (int)capacity, file) != NULL;
    fclose(file);
    return ok;
}

static int check_status_file(const char *path, unsigned long long expected_pid,
                             unsigned long long minimum_threads) {
    FILE *file = fopen(path, "r");
    if (!file) return 0;
    char line[256];
    int saw_pid = 0, saw_tgid = 0, saw_threads = 0;
    int saw_vmsize = 0, saw_vmrss = 0, saw_rssanon = 0;
    unsigned long long pid = 0, tgid = 0, threads = 0;
    unsigned long long vmsize = 0, vmrss = 0, rssanon = 0;
    while (fgets(line, sizeof(line), file)) {
        unsigned long long value = 0;
        if (sscanf(line, "Pid: %llu", &value) == 1) {
            pid = value; saw_pid = 1;
        } else if (sscanf(line, "Tgid: %llu", &value) == 1) {
            tgid = value; saw_tgid = 1;
        } else if (sscanf(line, "Threads: %llu", &value) == 1) {
            threads = value; saw_threads = 1;
        } else if (sscanf(line, "VmSize: %llu kB", &value) == 1) {
            vmsize = value; saw_vmsize = 1;
        } else if (sscanf(line, "VmRSS: %llu kB", &value) == 1) {
            vmrss = value; saw_vmrss = 1;
        } else if (sscanf(line, "RssAnon: %llu kB", &value) == 1) {
            rssanon = value; saw_rssanon = 1;
        }
    }
    fclose(file);
    if (!saw_pid || !saw_tgid || !saw_threads || !saw_vmsize ||
        !saw_vmrss || !saw_rssanon)
        return 0;
    if (pid != expected_pid || tgid != expected_pid) return 0;
    if (threads < minimum_threads || threads < 1) return 0;
    if (!vmsize || !vmrss || !rssanon) return 0;
    return 1;
}

static void test_self_exe(void) {
    char link[4096];
    memset(link, 0, sizeof(link));
    ssize_t length = readlink("/proc/self/exe", link, sizeof(link) - 1);
    if (length <= 0 || length >= (ssize_t)sizeof(link))
        fail_at("readlink-self-exe", length);
    link[length] = '\0';
    if (link[0] != '/') fail_at("self-exe-not-absolute", 0);
    char at_link[4096];
    memset(at_link, 0, sizeof(at_link));
    ssize_t at_length = readlinkat(AT_FDCWD, "/proc/self/exe",
                                   at_link, sizeof(at_link) - 1);
    if (at_length != length ||
        strncmp(at_link, link, (size_t)length) != 0)
        fail_at("readlinkat-self-exe", at_length);
    struct stat st;
    if (lstat("/proc/self/exe", &st) != 0 || !S_ISLNK(st.st_mode))
        fail_at("lstat-self-exe", 0);
    if (stat("/proc/self/exe", &st) != 0 || !S_ISREG(st.st_mode))
        fail_at("stat-self-exe", 0);
    char *canonical = realpath("/proc/self/exe", NULL);
    if (!canonical) fail_at("realpath-self-exe", 0);
    if (strcmp(canonical, link) != 0) fail_at("self-exe-canonical-mismatch", 0);
    if (access(link, R_OK) != 0) fail_at("self-exe-target-access", 0);
    free(canonical);
    int fd = open("/proc/self/exe", O_RDONLY);
    if (fd < 0) fail_at("open-self-exe", 0);
    unsigned char magic[4] = {0};
    ssize_t got = read(fd, magic, sizeof(magic));
    close(fd);
    if (got != (ssize_t)sizeof(magic) || magic[0] != 0x7f ||
        magic[1] != 'E' || magic[2] != 'L' || magic[3] != 'F')
        fail_at("self-exe-elf-magic", got);
    marker("glibc proc probe: /proc/self/exe readlink/realpath/stat PASS\n");
}

static void test_maps(const char *path) {
    FILE *file = fopen(path, "r");
    if (!file) fail_at("open-maps", 0);
    char line[256];
    int found = 0;
    while (fgets(line, sizeof(line), file)) {
        unsigned long long start = 0, end = 0;
        char permissions[8] = {0};
        if (sscanf(line, "%llx-%llx %7s", &start, &end, permissions) == 3 &&
            start < end && strlen(permissions) >= 4) {
            found = 1;
            break;
        }
    }
    fclose(file);
    if (!found) fail_at("maps-line", 0);
}

static void test_self_stat(void) {
    char line[512];
    if (!read_first_line("/proc/self/stat", line, sizeof(line)))
        fail_at("open-self-stat", 0);
    proc_stat_fields_t fields;
    if (!parse_stat_line(line, &fields))
        fail_at("parse-self-stat", 0);
    if (fields.pid != (unsigned long long)getpid())
        fail_at("self-stat-pid", (long long)fields.pid);
    if (fields.state != 'R' && fields.state != 'S' && fields.state != 'Z' &&
        fields.state != 'D')
        fail_at("self-stat-state", fields.state);
    if (fields.threads < 1 || !fields.vsize || !fields.rss)
        fail_at("self-stat-fields", (long long)fields.threads);
    marker("glibc proc probe: /proc/self/stat PASS\n");
}

static void test_self_status(void) {
    if (!check_status_file("/proc/self/status",
                           (unsigned long long)getpid(), 1))
        fail_at("self-status", 0);
    marker("glibc proc probe: /proc/self/status PASS\n");
}

static void test_pid_status(void) {
    char path[128];
    snprintf(path, sizeof(path), "/proc/%d/status", (int)getpid());
    if (!check_status_file(path, (unsigned long long)getpid(), 1))
        fail_at("pid-status", 0);
    marker("glibc proc probe: /proc/<pid>/status PASS\n");
}

static void test_mounts(void) {
    FILE *file = fopen("/proc/mounts", "r");
    if (!file) fail_at("open-mounts", 0);
    char line[256];
    int saw_root = 0, saw_proc = 0;
    while (fgets(line, sizeof(line), file)) {
        if (!strncmp(line, "rootfs / ", 9) && strstr(line, " / "))
            saw_root = 1;
        if (strstr(line, " /proc proc "))
            saw_proc = 1;
    }
    fclose(file);
    if (!saw_root || !saw_proc) fail_at("mounts-content", 0);
    marker("glibc proc probe: /proc/mounts PASS\n");
}

static void test_cpuinfo(void) {
    FILE *file = fopen("/proc/cpuinfo", "r");
    if (!file) fail_at("open-cpuinfo", 0);
    char line[512];
    int saw_processor = 0, saw_vendor = 0, saw_model = 0, saw_flags = 0;
    int saw_mhz = 0, processors = 0;
    while (fgets(line, sizeof(line), file)) {
        if (!strncmp(line, "processor", 9)) {
            saw_processor = 1;
            ++processors;
        } else if (!strncmp(line, "vendor_id", 9)) {
            saw_vendor = 1;
        } else if (!strncmp(line, "model name", 10)) {
            saw_model = 1;
        } else if (!strncmp(line, "flags", 5)) {
            saw_flags = 1;
        } else if (!strncmp(line, "cpu MHz", 7)) {
            char *colon = strchr(line, ':');
            double mhz = 0;
            if (colon && sscanf(colon + 1, "%lf", &mhz) == 1 && mhz > 0)
                saw_mhz = 1;
        }
    }
    fclose(file);
    if (!saw_processor || !saw_vendor || !saw_model || !saw_flags ||
        !saw_mhz || processors < 1)
        fail_at("cpuinfo-fields", processors);
    marker("glibc proc probe: /proc/cpuinfo PASS\n");
}

static void test_proc_stat(void) {
    FILE *file = fopen("/proc/stat", "r");
    if (!file) fail_at("open-proc-stat", 0);
    char line[256];
    int saw_combined = 0, saw_percpu = 0, saw_btime = 0;
    while (fgets(line, sizeof(line), file)) {
        if (!strncmp(line, "cpu ", 4)) {
            unsigned long long user = 0, nice = 0, system = 0, idle = 0;
            if (sscanf(line, "cpu %llu %llu %llu %llu",
                       &user, &nice, &system, &idle) == 4)
                saw_combined = 1;
        } else if (!strncmp(line, "cpu", 3) &&
                   line[3] >= '0' && line[3] <= '9') {
            saw_percpu = 1;
        } else if (!strncmp(line, "btime ", 6)) {
            saw_btime = 1;
        }
    }
    fclose(file);
    if (!saw_combined || !saw_percpu || !saw_btime)
        fail_at("proc-stat-content", 0);
    marker("glibc proc probe: /proc/stat PASS\n");
}

static void test_uptime(void) {
    FILE *file = fopen("/proc/uptime", "r");
    if (!file) fail_at("open-uptime", 0);
    double uptime = -1, idle = -1;
    int got = fscanf(file, "%lf %lf", &uptime, &idle);
    fclose(file);
    if (got != 2 || uptime < 0 || idle < 0 || uptime <= 0)
        fail_at("uptime-fields", got);
    marker("glibc proc probe: /proc/uptime PASS\n");
}

static void test_meminfo(void) {
    FILE *file = fopen("/proc/meminfo", "r");
    if (!file) fail_at("open-meminfo", 0);
    char line[256];
    unsigned long long total = 0, free_kb = 0, available = 0;
    int saw_total = 0, saw_free = 0, saw_available = 0;
    while (fgets(line, sizeof(line), file)) {
        unsigned long long value = 0;
        if (sscanf(line, "MemTotal: %llu kB", &value) == 1) {
            total = value; saw_total = 1;
        } else if (sscanf(line, "MemFree: %llu kB", &value) == 1) {
            free_kb = value; saw_free = 1;
        } else if (sscanf(line, "MemAvailable: %llu kB", &value) == 1) {
            available = value; saw_available = 1;
        }
    }
    fclose(file);
    if (!saw_total || !saw_free || !saw_available ||
        !total || !available || free_kb > total)
        fail_at("meminfo-fields", 0);
    marker("glibc proc probe: /proc/meminfo PASS\n");
}

static void test_pid_stat(void) {
    char path[128];
    snprintf(path, sizeof(path), "/proc/%d/stat", (int)getpid());
    char line[512];
    if (!read_first_line(path, line, sizeof(line)))
        fail_at("open-pid-stat", 0);
    proc_stat_fields_t fields;
    if (!parse_stat_line(line, &fields))
        fail_at("parse-pid-stat", 0);
    if (fields.pid != (unsigned long long)getpid() || !fields.vsize ||
        !fields.rss)
        fail_at("pid-stat-fields", (long long)fields.pid);
    marker("glibc proc probe: /proc/<pid>/stat PASS\n");
}

static volatile int worker_ready;
static volatile int worker_stop;
static volatile pid_t worker_tid;

static void *worker_main(void *argument) {
    (void)argument;
    worker_tid = (pid_t)syscall(SYS_gettid);
    __atomic_store_n(&worker_ready, 1, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&worker_stop, __ATOMIC_ACQUIRE))
        sched_yield();
    return NULL;
}

static void test_task_stat(void) {
    pthread_t worker;
    if (pthread_create(&worker, NULL, worker_main, NULL) != 0)
        fail_at("pthread-create", 0);
    while (!__atomic_load_n(&worker_ready, __ATOMIC_ACQUIRE))
        sched_yield();
    pid_t tid = worker_tid;
    char path[160];
    snprintf(path, sizeof(path), "/proc/%d/task/%d/stat",
             (int)getpid(), (int)tid);
    char line[512];
    if (!read_first_line(path, line, sizeof(line)))
        fail_at("open-task-stat", 0);
    proc_stat_fields_t fields;
    if (!parse_stat_line(line, &fields))
        fail_at("parse-task-stat", 0);
    if (fields.pid != (unsigned long long)tid || fields.threads < 2 ||
        !fields.vsize || !fields.rss)
        fail_at("task-stat-fields", (long long)fields.pid);
    if (!check_status_file("/proc/self/status",
                           (unsigned long long)getpid(), 2))
        fail_at("self-status-threads", 0);
    __atomic_store_n(&worker_stop, 1, __ATOMIC_RELEASE);
    if (pthread_join(worker, NULL) != 0)
        fail_at("pthread-join", 0);
    marker("glibc proc probe: /proc/<pid>/task/<tid>/stat PASS\n");
}

static void test_dev_null_contract(void) {
    static const char payload[] = "proc probe null sink";
    int fd = open("/dev/null", O_RDWR);
    if (fd < 0) fail_at("open-dev-null", 0);
    ssize_t written = write(fd, payload, sizeof(payload) - 1);
    char byte = 0;
    ssize_t read_count = read(fd, &byte, 1);
    errno = 0;
    off_t seek_result = lseek(fd, 0, SEEK_SET);
    int seek_errno = errno;
    struct stat st;
    int fstat_ok = fstat(fd, &st) == 0 && S_ISCHR(st.st_mode);
    close(fd);
    if (written != (ssize_t)(sizeof(payload) - 1) || read_count != 0 ||
        seek_result != (off_t)-1 || seek_errno != ESPIPE || !fstat_ok)
        fail_at("dev-null-contract", (long long)read_count);
    marker("glibc proc probe: /dev/null contract PASS\n");
}

static void test_graceful_unknown(void) {
    char buffer[128];
    int fd = open("/proc/self/does-not-exist", O_RDONLY);
    if (fd >= 0) {
        close(fd);
        fail_at("unknown-proc-open", 0);
    }
    fd = open("/proc/999999/stat", O_RDONLY);
    if (fd >= 0) {
        close(fd);
        fail_at("missing-pid-stat-open", 0);
    }
    fd = open("/proc/self/exe", O_RDONLY | O_NOFOLLOW);
    if (fd >= 0) {
        close(fd);
        fail_at("exe-nofollow-open", 0);
    }
    if (errno != ELOOP) fail_at("exe-nofollow-errno", errno);
    fd = open("/dev/does-not-exist", O_RDONLY);
    if (fd >= 0) {
        close(fd);
        fail_at("unknown-dev-open", 0);
    }
    ssize_t link = readlink("/proc/self/does-not-exist",
                            buffer, sizeof(buffer) - 1);
    if (link >= 0) fail_at("unknown-readlink", link);
    marker("glibc proc probe: unknown proc/dev graceful PASS\n");
}

int main(void) {
    marker("glibc proc probe: starting\n");

    test_self_exe();
    test_maps("/proc/self/maps");
    test_maps("/proc/thread-self/maps");
    marker("glibc proc probe: /proc/self/maps + /proc/thread-self/maps PASS\n");
    test_self_stat();
    test_self_status();
    test_pid_status();
    test_mounts();
    test_cpuinfo();
    test_proc_stat();
    test_uptime();
    test_meminfo();
    test_pid_stat();
    test_task_stat();
    test_dev_null_contract();
    test_graceful_unknown();

    marker("glibc proc probe: PASS\n");
    return 0;
}
