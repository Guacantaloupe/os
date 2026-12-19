/*
 * Compile-time layout probe for Linux net_device allocation/registration.
 *
 * This is a separate probe from the skb/NAPI profile probe so allocation
 * fields can be extended without changing that profile's pinned symbol set.
 * Build against the exact kernel headers and generated config. It records
 * layout only; it does not initialize Linux networking core objects.
 */
#include <linux/stddef.h>
#define KBUILD_MODNAME "netdev_alloc_layout_probe"
#include <linux/device.h>
#include <linux/kobject.h>
#include <linux/netdevice.h>
#include <linux/mm_types.h>
#include <linux/workqueue.h>
#include <net/netdev_rx_queue.h>

#define OS_LINUX_LAYOUT(name, value) \
    char os_linux_alloc_layout_##name[(value) + 1] __attribute__((used))

/* Core object identity, registration state, and allocator-owned arrays. */
OS_LINUX_LAYOUT(net_device_size, sizeof(struct net_device));
OS_LINUX_LAYOUT(net_device_align, __alignof__(struct net_device));
OS_LINUX_LAYOUT(net_device_priv_flags, offsetof(struct net_device, priv_flags));
OS_LINUX_LAYOUT(net_device_ops, offsetof(struct net_device, netdev_ops));
OS_LINUX_LAYOUT(net_device_tx_array, offsetof(struct net_device, _tx));
OS_LINUX_LAYOUT(net_device_real_tx_queues,
                offsetof(struct net_device, real_num_tx_queues));
OS_LINUX_LAYOUT(net_device_rx_array, offsetof(struct net_device, _rx));
OS_LINUX_LAYOUT(net_device_ifindex, offsetof(struct net_device, ifindex));
OS_LINUX_LAYOUT(net_device_real_rx_queues,
                offsetof(struct net_device, real_num_rx_queues));
OS_LINUX_LAYOUT(net_device_name, offsetof(struct net_device, name));
OS_LINUX_LAYOUT(net_device_gro_flush_timeout,
                offsetof(struct net_device, gro_flush_timeout));
OS_LINUX_LAYOUT(net_device_napi_defer_hard_irqs,
                offsetof(struct net_device, napi_defer_hard_irqs));
OS_LINUX_LAYOUT(net_device_state, offsetof(struct net_device, state));
OS_LINUX_LAYOUT(net_device_carrier_up_count,
                offsetof(struct net_device, carrier_up_count));
OS_LINUX_LAYOUT(net_device_carrier_down_count,
                offsetof(struct net_device, carrier_down_count));
OS_LINUX_LAYOUT(net_device_device_list,
                offsetof(struct net_device, dev_list));
OS_LINUX_LAYOUT(net_device_napi_list,
                offsetof(struct net_device, napi_list));
OS_LINUX_LAYOUT(net_device_ethtool_ops,
                offsetof(struct net_device, ethtool_ops));
OS_LINUX_LAYOUT(net_device_perm_addr,
                offsetof(struct net_device, perm_addr));
OS_LINUX_LAYOUT(net_device_addr_assign_type,
                offsetof(struct net_device, addr_assign_type));
OS_LINUX_LAYOUT(net_device_addr_len,
                offsetof(struct net_device, addr_len));
OS_LINUX_LAYOUT(net_device_dev_addr,
                offsetof(struct net_device, dev_addr));
OS_LINUX_LAYOUT(net_device_dev_addr_shadow,
                offsetof(struct net_device, dev_addr_shadow));
OS_LINUX_LAYOUT(net_device_dev_addrs,
                offsetof(struct net_device, dev_addrs));
OS_LINUX_LAYOUT(net_device_num_rx_queues,
                offsetof(struct net_device, num_rx_queues));
OS_LINUX_LAYOUT(net_device_ingress_queue,
                offsetof(struct net_device, ingress_queue));
OS_LINUX_LAYOUT(net_device_num_tx_queues,
                offsetof(struct net_device, num_tx_queues));
OS_LINUX_LAYOUT(net_device_tx_queue_len,
                offsetof(struct net_device, tx_queue_len));
OS_LINUX_LAYOUT(net_device_pcpu_refcnt,
                offsetof(struct net_device, pcpu_refcnt));
OS_LINUX_LAYOUT(net_device_refcnt_tracker,
                offsetof(struct net_device, refcnt_tracker));
OS_LINUX_LAYOUT(net_device_needs_free,
                offsetof(struct net_device, needs_free_netdev));
OS_LINUX_LAYOUT(net_device_priv_destructor,
                offsetof(struct net_device, priv_destructor));
OS_LINUX_LAYOUT(net_device_ml_priv,
                offsetof(struct net_device, ml_priv));
OS_LINUX_LAYOUT(net_device_embedded_device,
                offsetof(struct net_device, dev));

/* The embedded device/kobject are initialized by Linux's real allocator. */
OS_LINUX_LAYOUT(device_size, sizeof(struct device));
OS_LINUX_LAYOUT(device_align, __alignof__(struct device));
OS_LINUX_LAYOUT(device_kobj, offsetof(struct device, kobj));
OS_LINUX_LAYOUT(device_parent, offsetof(struct device, parent));
OS_LINUX_LAYOUT(device_bus, offsetof(struct device, bus));
OS_LINUX_LAYOUT(device_class, offsetof(struct device, class));
OS_LINUX_LAYOUT(device_type, offsetof(struct device, type));
OS_LINUX_LAYOUT(device_groups, offsetof(struct device, groups));
OS_LINUX_LAYOUT(device_release, offsetof(struct device, release));
OS_LINUX_LAYOUT(device_devt, offsetof(struct device, devt));
OS_LINUX_LAYOUT(kobject_size, sizeof(struct kobject));
OS_LINUX_LAYOUT(kobject_align, __alignof__(struct kobject));
OS_LINUX_LAYOUT(kobject_name, offsetof(struct kobject, name));
OS_LINUX_LAYOUT(kobject_parent, offsetof(struct kobject, parent));
OS_LINUX_LAYOUT(kobject_sd, offsetof(struct kobject, sd));

/* Allocator-owned queue arrays are indexed by these measured strides. */
OS_LINUX_LAYOUT(netdev_queue_size, sizeof(struct netdev_queue));
OS_LINUX_LAYOUT(netdev_queue_align, __alignof__(struct netdev_queue));
OS_LINUX_LAYOUT(netdev_queue_dev,
                offsetof(struct netdev_queue, dev));
OS_LINUX_LAYOUT(netdev_queue_qdisc,
                offsetof(struct netdev_queue, qdisc));
OS_LINUX_LAYOUT(netdev_queue_xmit_lock,
                offsetof(struct netdev_queue, _xmit_lock));
OS_LINUX_LAYOUT(netdev_queue_state,
                offsetof(struct netdev_queue, state));
OS_LINUX_LAYOUT(netdev_rx_queue_size, sizeof(struct netdev_rx_queue));
OS_LINUX_LAYOUT(netdev_rx_queue_align, __alignof__(struct netdev_rx_queue));
OS_LINUX_LAYOUT(netdev_rx_queue_dev,
                offsetof(struct netdev_rx_queue, dev));
OS_LINUX_LAYOUT(netdev_rx_queue_napi,
                offsetof(struct netdev_rx_queue, napi));

/* The initial Ethernet address is a netdev_hw_addr embedded address record.
 * dev_addr_mod() removes and reinserts its rb_node, and mirrors bytes into
 * net_device::dev_addr_shadow. Measure that singleton-list ABI explicitly. */
OS_LINUX_LAYOUT(netdev_hw_addr_size, sizeof(struct netdev_hw_addr));
OS_LINUX_LAYOUT(netdev_hw_addr_node,
                offsetof(struct netdev_hw_addr, node));
OS_LINUX_LAYOUT(netdev_hw_addr_list,
                offsetof(struct netdev_hw_addr, list));
OS_LINUX_LAYOUT(netdev_hw_addr_addr,
                offsetof(struct netdev_hw_addr, addr));
OS_LINUX_LAYOUT(netdev_hw_addr_addr_size,
                sizeof(((struct netdev_hw_addr *)0)->addr));
OS_LINUX_LAYOUT(netdev_hw_addr_type,
                offsetof(struct netdev_hw_addr, type));
OS_LINUX_LAYOUT(netdev_hw_addr_refcount,
                offsetof(struct netdev_hw_addr, refcount));
OS_LINUX_LAYOUT(netdev_hw_addr_global_use,
                offsetof(struct netdev_hw_addr, global_use));
OS_LINUX_LAYOUT(netdev_hw_addr_synced,
                offsetof(struct netdev_hw_addr, synced));
OS_LINUX_LAYOUT(netdev_hw_addr_sync_cnt,
                offsetof(struct netdev_hw_addr, sync_cnt));
OS_LINUX_LAYOUT(netdev_hw_addr_list_size,
                sizeof(struct netdev_hw_addr_list));
OS_LINUX_LAYOUT(netdev_hw_addr_list_list,
                offsetof(struct netdev_hw_addr_list, list));
OS_LINUX_LAYOUT(netdev_hw_addr_list_count,
                offsetof(struct netdev_hw_addr_list, count));
OS_LINUX_LAYOUT(netdev_hw_addr_list_tree,
                offsetof(struct netdev_hw_addr_list, tree));
OS_LINUX_LAYOUT(rb_node_size, sizeof(struct rb_node));
OS_LINUX_LAYOUT(rb_node_parent_color,
                offsetof(struct rb_node, __rb_parent_color));
OS_LINUX_LAYOUT(rb_node_right, offsetof(struct rb_node, rb_right));
OS_LINUX_LAYOUT(rb_node_left, offsetof(struct rb_node, rb_left));

/* NAPI linkage is initialized by netif_napi_add_weight(). */
OS_LINUX_LAYOUT(napi_size, sizeof(struct napi_struct));
OS_LINUX_LAYOUT(napi_align, __alignof__(struct napi_struct));
OS_LINUX_LAYOUT(napi_poll_list, offsetof(struct napi_struct, poll_list));
OS_LINUX_LAYOUT(napi_state, offsetof(struct napi_struct, state));
OS_LINUX_LAYOUT(napi_weight, offsetof(struct napi_struct, weight));
OS_LINUX_LAYOUT(napi_poll, offsetof(struct napi_struct, poll));
OS_LINUX_LAYOUT(napi_dev, offsetof(struct napi_struct, dev));
OS_LINUX_LAYOUT(napi_dev_list, offsetof(struct napi_struct, dev_list));
OS_LINUX_LAYOUT(napi_id, offsetof(struct napi_struct, napi_id));

/* Structures consumed by the exact e1000 DMA/workqueue profile. */
OS_LINUX_LAYOUT(work_struct_size, sizeof(struct work_struct));
OS_LINUX_LAYOUT(work_struct_data, offsetof(struct work_struct, data));
OS_LINUX_LAYOUT(work_struct_func, offsetof(struct work_struct, func));
OS_LINUX_LAYOUT(struct_page_size, sizeof(struct page));
OS_LINUX_LAYOUT(struct_page_flags, offsetof(struct page, flags));
OS_LINUX_LAYOUT(struct_page_mapcount, offsetof(struct page, _mapcount));
OS_LINUX_LAYOUT(struct_page_refcount, offsetof(struct page, _refcount));

