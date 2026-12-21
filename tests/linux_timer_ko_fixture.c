/* Synthetic Ubuntu 6.8 timer ABI module for the isolated Ring 3 runner. */
struct timer_list {
    unsigned long next, pprev, expires;
    void (*function)(struct timer_list *);
    unsigned int flags, padding;
};

extern void init_timer_key(struct timer_list *, void (*)(struct timer_list *),
                           unsigned int);
extern int mod_timer(struct timer_list *, unsigned long);
extern int timer_delete_sync(struct timer_list *);

__attribute__((used, section(".modinfo"))) static const char license[] = "license=GPL";
__attribute__((used, section(".modinfo"))) static const char vermagic[] =
    "vermagic=6.8.0-31-generic SMP preempt mod_unload modversions ";

struct version_record { unsigned long crc; char name[56]; };
__attribute__((used, section("__versions"), aligned(8)))
static const struct version_record versions[] = {
    {0xba863f72UL, "module_layout"},
    {0xc6f46339UL, "init_timer_key"},
    {0xc38c83b8UL, "mod_timer"},
    {0x82ee90dcUL, "timer_delete_sync"},
};

static struct timer_list timer;
static volatile unsigned int calls, failed;

static void timer_callback(struct timer_list *current) {
    if (current != &timer || current->pprev) failed = 1;
    ++calls;
    if (calls == 1 && mod_timer(current, 0) != 0) failed = 1;
}

int init_module(void) {
    init_timer_key(&timer, timer_callback, 0);
    if (mod_timer(&timer, 0) != 0 || !timer.pprev ||
        mod_timer(&timer, 1) != 1 || timer_delete_sync(&timer) != 1 ||
        timer.pprev || timer_delete_sync(&timer) != 0 ||
        mod_timer(&timer, 0) != 0)
        return -1;
    return 0;
}

void cleanup_module(void) {
    if (calls != 2 || failed || timer_delete_sync(&timer) != 0)
        __builtin_trap();
}
