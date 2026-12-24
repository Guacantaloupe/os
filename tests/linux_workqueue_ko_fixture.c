/* Synthetic Ubuntu 6.8.0-31 ABI module for exercising the workqueue shims
 * through the isolated Ring 3 runner.  In the current build the callback is
 * the first .text function, so its guest code address is zero; the flush path
 * must accept that instead of treating it as an unset callback. */
struct work_struct {
    unsigned long data;
    struct work_struct *entry_next;
    struct work_struct *entry_prev;
    void (*func)(struct work_struct *);
};

struct workqueue_struct;

extern struct workqueue_struct *alloc_workqueue(
    const char *format, unsigned int flags, unsigned int max_active);
extern int queue_work_on(int cpu, struct workqueue_struct *queue,
                         struct work_struct *work);
extern void __flush_workqueue(struct workqueue_struct *queue);
extern void destroy_workqueue(struct workqueue_struct *queue);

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
    {0xc5b6f236UL, "queue_work_on"},
    {0x9166fc03UL, "__flush_workqueue"},
    {0x8c03d20cUL, "destroy_workqueue"},
};

static struct work_struct work_item;
static volatile unsigned int callback_count;
static volatile unsigned int callback_failed;

__attribute__((noinline, used))
static void work_callback(struct work_struct *item) {
    if (item != &work_item) callback_failed = 1U;
    callback_count++;
}

int init_module(void) {
    /* Flags 0 select a per-CPU queue and the shim supports only max_active=1.
     * 8192 is Linux's WORK_CPU_UNBOUND value used by inline queue_work(). */
    struct workqueue_struct *queue = alloc_workqueue("os-workqueue-test", 0U, 1U);
    if (!queue) return -1;
    work_item.func = work_callback;
    if (!queue_work_on(8192, queue, &work_item)) return -2;
    __flush_workqueue(queue);
    if (callback_count != 1U || callback_failed) return -3;
    destroy_workqueue(queue);
    return 0;
}

void cleanup_module(void) {
    if (callback_count != 1U || callback_failed) __builtin_trap();
}
