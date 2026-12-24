/* Synthetic Ubuntu 6.8.0-31 ABI module for exercising delayed work through the
 * isolated Ring 3 runner. The module queues a long-delay delayed_work, cancels
 * it synchronously, requeues it, moves its deadline with mod_delayed_work_on,
 * then sets a one-jiffy deadline and lets the runner's timer service deliver
 * the work callback before orderly stop. */
struct work_struct {
    unsigned long data;
    struct work_struct *entry_next;
    struct work_struct *entry_prev;
    void (*func)(struct work_struct *);
};

struct hlist_node {
    struct hlist_node *next;
    struct hlist_node **pprev;
};

struct timer_list {
    struct hlist_node entry;
    unsigned long expires;
    void (*function)(struct timer_list *);
    unsigned int flags;
};

struct workqueue_struct;

struct delayed_work {
    struct work_struct work;
    struct timer_list timer;
    struct workqueue_struct *wq;
    int cpu;
};

_Static_assert(sizeof(struct work_struct) == 32, "work_struct ABI");
_Static_assert(sizeof(struct timer_list) == 40, "timer_list ABI");
_Static_assert(sizeof(struct delayed_work) == 88, "delayed_work ABI");
_Static_assert(__builtin_offsetof(struct delayed_work, timer) == 32,
               "delayed_work.timer ABI");
_Static_assert(__builtin_offsetof(struct delayed_work, wq) == 72,
               "delayed_work.wq ABI");
_Static_assert(__builtin_offsetof(struct delayed_work, cpu) == 80,
               "delayed_work.cpu ABI");

extern struct workqueue_struct *alloc_workqueue(
    const char *format, unsigned int flags, unsigned int max_active);
extern void destroy_workqueue(struct workqueue_struct *queue);
extern void init_timer_key(struct timer_list *timer,
                           void (*func)(struct timer_list *),
                           unsigned int flags, const char *name, void *key);
extern void delayed_work_timer_fn(struct timer_list *timer);
extern int queue_delayed_work_on(int cpu, struct workqueue_struct *queue,
                                 struct delayed_work *work,
                                 unsigned long delay);
extern int mod_delayed_work_on(int cpu, struct workqueue_struct *queue,
                               struct delayed_work *work,
                               unsigned long delay);
extern int cancel_delayed_work_sync(struct delayed_work *work);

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
    {0x49cd25edUL, "alloc_workqueue"},
    {0x8c03d20cUL, "destroy_workqueue"},
    {0xc6f46339UL, "init_timer_key"},
    {0xffeedf6aUL, "delayed_work_timer_fn"},
    {0xb2fcb56dUL, "queue_delayed_work_on"},
    {0xf74bb274UL, "mod_delayed_work_on"},
    {0x9fa7184aUL, "cancel_delayed_work_sync"},
};

static struct delayed_work delayed_item;
static struct workqueue_struct *test_queue;
static volatile unsigned int callback_count;
static volatile unsigned int callback_failed;

__attribute__((noinline, used))
static void delayed_work_callback(struct work_struct *item) {
    if (item != &delayed_item.work) callback_failed = 1U;
    callback_count++;
}

int init_module(void) {
    /* WORK_CPU_UNBOUND is 8192. A one-jiffy delay is delivered by the runner's
     * per-step timer service after init_module returns. */
    test_queue = alloc_workqueue("os-delayed-work-test", 0U, 1U);
    if (!test_queue) return -1;
    delayed_item.work.func = delayed_work_callback;
    init_timer_key(&delayed_item.timer, delayed_work_timer_fn,
                   0x00200000U, 0, 0);
    if (!queue_delayed_work_on(8192, test_queue, &delayed_item, 100000UL))
        return -2;
    if (!cancel_delayed_work_sync(&delayed_item)) return -3;
    if (callback_count != 0U || callback_failed) return -4;
    if (!queue_delayed_work_on(8192, test_queue, &delayed_item, 100000UL))
        return -5;
    if (!mod_delayed_work_on(8192, test_queue, &delayed_item, 200000UL))
        return -6;
    if (!mod_delayed_work_on(8192, test_queue, &delayed_item, 1UL))
        return -7;
    return 0;
}

void cleanup_module(void) {
    if (callback_count != 1U || callback_failed) __builtin_trap();
    if (test_queue) {
        destroy_workqueue(test_queue);
        test_queue = 0;
    }
}
