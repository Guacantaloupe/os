/* Linux 6.8 x86-64 ABI fixture. Exercises nested algorithm callbacks in DBT. */
typedef unsigned int u32;
typedef unsigned long u64;
struct ts_ops;
struct ts_state {
    u32 offset;
    unsigned char cb[48];
};
struct ts_config;
typedef u32 (*next_block_fn)(u32, const unsigned char **,
                             struct ts_config *, struct ts_state *);
struct ts_config {
    struct ts_ops *ops;
    int flags;
    int pad;
    next_block_fn get_next_block;
    void (*finish)(struct ts_config *, struct ts_state *);
};
struct ts_ops {
    const char *name;
    struct ts_config *(*init)(const void *, u32, u32, int);
    u32 (*find)(struct ts_config *, struct ts_state *);
    void (*destroy)(struct ts_config *);
    void *(*get_pattern)(struct ts_config *);
    u32 (*get_pattern_len)(struct ts_config *);
    void *owner;
    void *next;
    void *prev;
};
extern void *__kmalloc(u64, u32);
extern int textsearch_register(struct ts_ops *);
extern int textsearch_unregister(struct ts_ops *);
extern struct ts_config *textsearch_prepare(const char *, const void *, u32, u32, int);
extern void textsearch_destroy(struct ts_config *);
extern u32 textsearch_find_continuous(struct ts_config *, struct ts_state *,
                                     const void *, u32);

__attribute__((used, section(".modinfo"))) static const char license[] = "license=GPL";
__attribute__((used, section(".modinfo"))) static const char vermagic[] =
    "vermagic=6.8.0-31-generic SMP preempt mod_unload modversions ";
struct version_record { unsigned long crc; char name[56]; };
__attribute__((used, section("__versions"), aligned(8)))
static const struct version_record versions[] = {
    {0xba863f72UL, "module_layout"}, {0xeb233a45UL, "__kmalloc"},
    {0xf0006b07UL, "textsearch_register"}, {0x8d1e8363UL, "textsearch_unregister"},
    {0x93626b32UL, "textsearch_prepare"}, {0x5731e104UL, "textsearch_destroy"},
    {0x7f31e85cUL, "textsearch_find_continuous"},
};

static volatile u32 destroyed, finished;
static const char pattern[] = "abc";
static const char input[] = "abc-abc-abc";
static struct ts_ops ops;
static void algorithm_finish(struct ts_config *conf, struct ts_state *state) {
    if (conf && state) ++finished;
}
static struct ts_config *algorithm_init(const void *p, u32 len, u32 gfp, int flags) {
    if (!p || len != 3 || gfp != 0xcc0 || flags != 2 ||
        ((const char *)p)[0] != 'a' || ((const char *)p)[2] != 'c')
        return (struct ts_config *)-22L;
    if (textsearch_unregister(&ops) != -16)
        return (struct ts_config *)-16L;
    struct ts_config *conf = __kmalloc(sizeof(*conf), gfp);
    if (!conf) return (struct ts_config *)-12L;
    conf->ops = 0;
    conf->flags = flags;
    conf->pad = 0;
    conf->get_next_block = 0;
    conf->finish = algorithm_finish;
    return conf;
}
static u32 algorithm_find(struct ts_config *conf, struct ts_state *state) {
    u32 consumed = state->offset;
    for (;;) {
        const unsigned char *block = 0;
        u32 len = conf->get_next_block(consumed, &block, conf, state);
        if (!len) return ~0U;
        for (u32 i = 0; i + 2 < len; ++i) {
            if (block[i] == 'a' && block[i + 1] == 'b' && block[i + 2] == 'c') {
                state->offset = consumed + i + 3;
                return consumed + i;
            }
        }
        consumed += len;
    }
}
static void algorithm_destroy(struct ts_config *c) {
    if (c && c->flags == 2) ++destroyed;
}
static void *algorithm_pattern(struct ts_config *c) { return c; }
static u32 algorithm_length(struct ts_config *c) { (void)c; return 3; }
static struct ts_ops ops = {
    "os-test", algorithm_init, algorithm_find, algorithm_destroy,
    algorithm_pattern, algorithm_length, 0, 0, 0
};

int init_module(void) {
    struct ts_config *conf;
    struct ts_state state;
    if (textsearch_register(&ops) || textsearch_register(&ops) != -17) return -1;
    if ((long)textsearch_prepare("missing", pattern, 3, 0xcc0, 2) != -2 ||
        (long)textsearch_prepare("os-test", pattern, 0, 0xcc0, 2) != -22 ||
        (long)textsearch_prepare("os-test", pattern, 2, 0xcc0, 2) != -22)
        return -1;
    conf = textsearch_prepare("os-test", pattern, 3, 0xcc0, 2);
    if ((unsigned long)conf >= (unsigned long)-4095L || !conf ||
        conf->ops != &ops || conf->flags != 2 ||
        textsearch_unregister(&ops) != -16) return -1;
    if (textsearch_find_continuous(conf, &state, input, sizeof(input) - 1) != 0 ||
        state.offset != 3 || finished != 1)
        return -1;
    u32 match = conf->ops->find(conf, &state);
    conf->finish(conf, &state);
    if (match != 4 || state.offset != 7 || finished != 2) return -1;
    match = conf->ops->find(conf, &state);
    conf->finish(conf, &state);
    if (match != 8 || state.offset != 11 || finished != 3) return -1;
    match = conf->ops->find(conf, &state);
    conf->finish(conf, &state);
    if (match != ~0U || finished != 4 ||
        textsearch_find_continuous(conf, &state, 0, 0) != ~0U || finished != 5)
        return -1;
    textsearch_destroy(conf);
    if (destroyed != 1 || textsearch_unregister(&ops)) return -1;
    if (textsearch_register(&ops)) return -1;
    conf = textsearch_prepare("os-test", pattern, 3, 0xcc0, 2);
    if ((unsigned long)conf >= (unsigned long)-4095L || !conf) return -1;
    /* Leave the last configuration for the runner's halted-state cleanup. */
    return 0;
}
void cleanup_module(void) {
    if (textsearch_unregister(&ops) != -16) destroyed = 0;
}
