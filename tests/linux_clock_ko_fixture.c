/* Synthetic Ubuntu 6.8.0-31 ABI module for exercising the clock shims
 * through the Ring 3 runner and the OS clock syscall. */
typedef long long s64;

struct timespec64 {
    s64 tv_sec;
    s64 tv_nsec;
};

extern void ktime_get_real_ts64(struct timespec64 *);
extern s64 ktime_get_with_offset(int);

__attribute__((used, section(".modinfo")))
static const char license[] = "license=GPL";
__attribute__((used, section(".modinfo")))
static const char vermagic[] =
    "vermagic=6.8.0-31-generic SMP preempt mod_unload modversions ";

struct version_record {
    unsigned long crc;
    char name[56];
};

__attribute__((used, section("__versions"), aligned(8)))
static const struct version_record versions[] = {
    {0xba863f72UL, "module_layout"},
    {0x9ec6ca96UL, "ktime_get_real_ts64"},
    {0xc4f0da12UL, "ktime_get_with_offset"},
};

int init_module(void) {
    struct timespec64 now;
    ktime_get_real_ts64(&now);
    s64 real_ns = ktime_get_with_offset(0);
    s64 boot_ns = ktime_get_with_offset(1);
    if (now.tv_sec <= 0 || now.tv_nsec < 0 || now.tv_nsec >= 1000000000LL ||
        real_ns / 1000000000LL < now.tv_sec ||
        real_ns / 1000000000LL > now.tv_sec + 1 || boot_ns <= 0)
        return -1;
    return 0;
}

void cleanup_module(void) {}
