// SPDX-License-Identifier: GPL-2.0
/*
 * Out-of-tree Linux module source built against the explicit Ubuntu
 * 6.8.0-31-generic kernel headers by scripts/build-linux-header-ko.ps1.
 * It is not a kbuild/modpost product; the build script generates the
 * modpost-style __this_module and __versions metadata.
 */
#include <linux/module.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/ktime.h>
#include <linux/slab.h>
#include <linux/string.h>

#define PROBE_MARKER "linux-header-ko"

static int __init linux_header_ko_init(void)
{
    struct timespec64 now;
    char *buffer;

    ktime_get_real_ts64(&now);
    if (now.tv_sec <= 0)
        return -EINVAL;

    buffer = kstrdup(PROBE_MARKER, GFP_KERNEL);
    if (!buffer)
        return -ENOMEM;
    if (strcmp(buffer, PROBE_MARKER) != 0) {
        kfree(buffer);
        return -EINVAL;
    }
    pr_info(PROBE_MARKER ": init marker\n");
    pr_info(PROBE_MARKER ": heap marker %s\n", buffer);
    kfree(buffer);
    return 0;
}

static void __exit linux_header_ko_exit(void)
{
    pr_info(PROBE_MARKER ": exit marker\n");
}

module_init(linux_header_ko_init);
module_exit(linux_header_ko_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("OS driver compatibility");
MODULE_DESCRIPTION("Linux kernel-header .ko compatibility probe");
MODULE_VERSION("1.0");
