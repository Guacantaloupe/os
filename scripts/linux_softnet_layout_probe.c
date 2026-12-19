/* Compile against the exact Ubuntu 6.8.0-31 generic headers/config. */
#include <linux/stddef.h>
#define KBUILD_MODNAME "softnet_layout_probe"
#include <linux/netdevice.h>

#define OS_LINUX_LAYOUT(name, value) \
    char os_linux_layout_##name[(value) + 1] __attribute__((used))

OS_LINUX_LAYOUT(softnet_data_size, sizeof(struct softnet_data));
OS_LINUX_LAYOUT(softnet_data_xmit, offsetof(struct softnet_data, xmit));
OS_LINUX_LAYOUT(softnet_data_xmit_more,
                __builtin_offsetof(struct softnet_data, xmit.more));
