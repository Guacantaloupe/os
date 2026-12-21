/* Exercise the Ubuntu 6.8 RSS key ABI through the isolated runner. */
typedef unsigned char u8;
extern void netdev_rss_key_fill(void *, unsigned long);

__attribute__((used, section(".modinfo"))) static const char license[] = "license=GPL";
__attribute__((used, section(".modinfo"))) static const char vermagic[] =
    "vermagic=6.8.0-31-generic SMP preempt mod_unload modversions ";
struct version_record { unsigned long crc; char name[56]; };
__attribute__((used, section("__versions"), aligned(8)))
static const struct version_record versions[] = {
    {0xba863f72UL, "module_layout"},
    {0x467df16dUL, "netdev_rss_key_fill"},
};

static u8 full[52], prefix[40];
int init_module(void) {
    unsigned int nonzero = 0;
    netdev_rss_key_fill(full, sizeof(full));
    netdev_rss_key_fill(prefix, sizeof(prefix));
    for (unsigned int i = 0; i < sizeof(full); ++i) nonzero |= full[i];
    for (unsigned int i = 0; i < sizeof(prefix); ++i)
        if (prefix[i] != full[i]) return -1;
    return nonzero ? 0 : -1;
}
void cleanup_module(void) {}
