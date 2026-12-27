// SPDX-License-Identifier: GPL-2.0
/*
 * Out-of-tree Linux module source for the kernel-mode loader stage-1 test.
 * Built against the explicit Ubuntu 6.8.0-31-generic headers by
 * scripts/build-linux-header-ko.ps1 with -NoStackProtector. The proof object
 * remains a genuine Linux ELF64 kernel module (real module_init/exit,
 * .modinfo, __versions and vermagic), but its two imports are served by
 * explicit OS kernel ABI adapters.
 */
#include <linux/module.h>
#include <linux/init.h>
#include <linux/kernel.h>

#define PROBE_MARKER "linux-ko-kernel"

static int __init linux_ko_kernel_probe_init(void)
{
    pr_info(PROBE_MARKER ": init marker\n");
    return 0;
}

static void __exit linux_ko_kernel_probe_exit(void)
{
    pr_info(PROBE_MARKER ": exit marker\n");
}

module_init(linux_ko_kernel_probe_init);
module_exit(linux_ko_kernel_probe_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("OS kernel compatibility stage-1");
MODULE_DESCRIPTION("Kernel-mode Linux module loader stage-1 probe");
MODULE_VERSION("1.0");
