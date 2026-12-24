/* Synthetic Ubuntu 6.8 ABI fixture for guest vmalloc/vzalloc/vfree. */
typedef unsigned long size_t;
extern void *vmalloc(size_t);
extern void *vzalloc(size_t);
extern void vfree(const void *);

#ifndef LINUX_VMALLOC_KO_TEST_PAGES
#define LINUX_VMALLOC_KO_TEST_PAGES 24U
#endif
#ifndef LINUX_VMALLOC_KO_ZERO_BYTES
#define LINUX_VMALLOC_KO_ZERO_BYTES 8193U
#endif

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
    {0xd6ee688fUL, "vmalloc"},
    {0x40a9b349UL, "vzalloc"},
    {0x999e8297UL, "vfree"},
};

static volatile unsigned char *first, *second, *zeroed;
static volatile unsigned char *pages[LINUX_VMALLOC_KO_TEST_PAGES];

static void release_pages(void) {
    for (size_t i = 0; i < LINUX_VMALLOC_KO_TEST_PAGES; ++i) {
        vfree((const void *)pages[i]);
        pages[i] = 0;
    }
}

int init_module(void) {
    if (vmalloc(0) || vzalloc(0)) return -1;
    first = vmalloc(120);
    second = vmalloc(120);
    zeroed = vzalloc(LINUX_VMALLOC_KO_ZERO_BYTES);
    if (!first || !second || !zeroed || first == second) goto fail;
    for (size_t i = 0; i < LINUX_VMALLOC_KO_ZERO_BYTES; ++i)
        if (zeroed[i] != 0) goto fail;
    first[0] = 0x12;
    first[119] = 0x34;
    second[0] = 0x56;
    second[119] = 0x78;
    zeroed[LINUX_VMALLOC_KO_ZERO_BYTES - 1U] = 0xa5;
    if (first[0] != 0x12 || first[119] != 0x34 ||
        second[0] != 0x56 || second[119] != 0x78 ||
        zeroed[LINUX_VMALLOC_KO_ZERO_BYTES - 1U] != 0xa5)
        goto fail;
    for (size_t i = 0; i < LINUX_VMALLOC_KO_TEST_PAGES; ++i) {
        volatile unsigned char *page = vzalloc(4096);
        if (!page) goto fail;
        for (size_t j = 0; j < i; ++j)
            if (page == pages[j]) goto fail;
        pages[i] = page;
        if (page[0] || page[4095]) goto fail;
        page[0] = (unsigned char)(i + 1);
        page[4095] = (unsigned char)(i + 33);
    }
    for (size_t i = 1; i < LINUX_VMALLOC_KO_TEST_PAGES; i += 2) {
        vfree((const void *)pages[i]);
        pages[i] = 0;
    }
    for (size_t i = 1; i < LINUX_VMALLOC_KO_TEST_PAGES; i += 2) {
        pages[i] = vzalloc(4096);
        if (!pages[i] || pages[i][0] || pages[i][4095]) goto fail;
        pages[i][0] = (unsigned char)(i + 1);
        pages[i][4095] = (unsigned char)(i + 33);
    }
    for (size_t i = 0; i < LINUX_VMALLOC_KO_TEST_PAGES; ++i)
        if (pages[i][0] != i + 1 || pages[i][4095] != i + 33) goto fail;
    vfree((const void *)0);
    return 0;
fail:
    release_pages();
    vfree((const void *)first);
    vfree((const void *)second);
    vfree((const void *)zeroed);
    return -1;
}

void cleanup_module(void) {
    release_pages();
    vfree((const void *)first);
    vfree((const void *)second);
    vfree((const void *)zeroed);
    first = second = zeroed = 0;
}
