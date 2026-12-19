/*
 * Compile-time Linux netdev ABI layout probe.
 *
 * Build with the exact target kernel headers/config and x86_64 Linux target,
 * then read each symbol's size with llvm-nm.  Each array is (value + 1)
 * bytes, so the reported symbol size minus one is the measured value.
 * This records layout only; it does not imply that a Linux netdev backend is
 * implemented or that an e1000 module can bind.
 */
#include <linux/stddef.h>
#define KBUILD_MODNAME "netdev_layout_probe"
#include <linux/netdevice.h>
#include <linux/workqueue.h>
#include <linux/etherdevice.h>
#include <linux/skbuff.h>
#include <linux/ethtool.h>
#include <linux/dynamic_queue_limits.h>
#include <net/netdev_rx_queue.h>
#include <net/sch_generic.h>

#define OS_LINUX_LAYOUT(name, value) \
    char os_linux_layout_##name[(value) + 1] __attribute__((used))

OS_LINUX_LAYOUT(net_device_size, sizeof(struct net_device));
OS_LINUX_LAYOUT(net_device_ops_size, sizeof(struct net_device_ops));
OS_LINUX_LAYOUT(net_device_netdev_ops, offsetof(struct net_device, netdev_ops));
OS_LINUX_LAYOUT(net_device_priv_flags, offsetof(struct net_device, priv_flags));
OS_LINUX_LAYOUT(net_device_flags, offsetof(struct net_device, flags));
OS_LINUX_LAYOUT(net_device_features, offsetof(struct net_device, features));
OS_LINUX_LAYOUT(net_device_hw_features,
                offsetof(struct net_device, hw_features));
OS_LINUX_LAYOUT(net_device_vlan_features,
                offsetof(struct net_device, vlan_features));
OS_LINUX_LAYOUT(net_device_ethtool_ops,
                offsetof(struct net_device, ethtool_ops));
OS_LINUX_LAYOUT(net_device_mtu, offsetof(struct net_device, mtu));
OS_LINUX_LAYOUT(net_device_min_mtu, offsetof(struct net_device, min_mtu));
OS_LINUX_LAYOUT(net_device_max_mtu, offsetof(struct net_device, max_mtu));
OS_LINUX_LAYOUT(net_device_name, offsetof(struct net_device, name));
OS_LINUX_LAYOUT(net_device_dev_addr, offsetof(struct net_device, dev_addr));
OS_LINUX_LAYOUT(net_device_broadcast,
                offsetof(struct net_device, broadcast));
OS_LINUX_LAYOUT(net_device_addr_len, offsetof(struct net_device, addr_len));
/* gro.c defines GRO_MAX_HEAD as (MAX_HEADER + 128).  Measure the
 * header-dependent component here against the exact kernel config. */
OS_LINUX_LAYOUT(gro_max_head, MAX_HEADER + 128);
OS_LINUX_LAYOUT(net_device_tx_queue_len,
                offsetof(struct net_device, tx_queue_len));
OS_LINUX_LAYOUT(net_device_watchdog_timeo,
                offsetof(struct net_device, watchdog_timeo));
OS_LINUX_LAYOUT(net_device_dev, offsetof(struct net_device, dev));
OS_LINUX_LAYOUT(net_device_phydev, offsetof(struct net_device, phydev));
OS_LINUX_LAYOUT(netdev_align, NETDEV_ALIGN);
OS_LINUX_LAYOUT(netdev_priv_offset,
                (sizeof(struct net_device) + NETDEV_ALIGN - 1) &
                    ~(NETDEV_ALIGN - 1));

OS_LINUX_LAYOUT(ops_ndo_init, offsetof(struct net_device_ops, ndo_init));
OS_LINUX_LAYOUT(ops_ndo_uninit, offsetof(struct net_device_ops, ndo_uninit));
OS_LINUX_LAYOUT(ops_ndo_open, offsetof(struct net_device_ops, ndo_open));
OS_LINUX_LAYOUT(ops_ndo_stop, offsetof(struct net_device_ops, ndo_stop));
OS_LINUX_LAYOUT(ops_ndo_start_xmit,
                offsetof(struct net_device_ops, ndo_start_xmit));
OS_LINUX_LAYOUT(ops_ndo_do_ioctl,
                offsetof(struct net_device_ops, ndo_do_ioctl));
OS_LINUX_LAYOUT(ops_ndo_features_check,
                offsetof(struct net_device_ops, ndo_features_check));
OS_LINUX_LAYOUT(ops_ndo_select_queue,
                offsetof(struct net_device_ops, ndo_select_queue));
OS_LINUX_LAYOUT(ops_ndo_set_rx_mode,
                offsetof(struct net_device_ops, ndo_set_rx_mode));
OS_LINUX_LAYOUT(ops_ndo_set_mac_address,
                offsetof(struct net_device_ops, ndo_set_mac_address));
OS_LINUX_LAYOUT(ops_ndo_validate_addr,
                offsetof(struct net_device_ops, ndo_validate_addr));
OS_LINUX_LAYOUT(ops_ndo_change_mtu,
                offsetof(struct net_device_ops, ndo_change_mtu));
OS_LINUX_LAYOUT(ops_ndo_tx_timeout,
                offsetof(struct net_device_ops, ndo_tx_timeout));
OS_LINUX_LAYOUT(ops_ndo_get_stats,
                offsetof(struct net_device_ops, ndo_get_stats));
OS_LINUX_LAYOUT(ops_ndo_set_features,
                offsetof(struct net_device_ops, ndo_set_features));
OS_LINUX_LAYOUT(ops_ndo_fix_features,
                offsetof(struct net_device_ops, ndo_fix_features));
OS_LINUX_LAYOUT(ops_ndo_poll_controller,
                offsetof(struct net_device_ops, ndo_poll_controller));
OS_LINUX_LAYOUT(ops_ndo_vlan_rx_add_vid,
                offsetof(struct net_device_ops, ndo_vlan_rx_add_vid));
OS_LINUX_LAYOUT(ops_ndo_vlan_rx_kill_vid,
                offsetof(struct net_device_ops, ndo_vlan_rx_kill_vid));

/* NAPI/RX path objects used by the e1000 driver and netdev core. */
OS_LINUX_LAYOUT(napi_struct_size, sizeof(struct napi_struct));
OS_LINUX_LAYOUT(napi_poll_list, offsetof(struct napi_struct, poll_list));
OS_LINUX_LAYOUT(napi_state, offsetof(struct napi_struct, state));
OS_LINUX_LAYOUT(napi_weight, offsetof(struct napi_struct, weight));
OS_LINUX_LAYOUT(napi_defer_hard_irqs_count,
                offsetof(struct napi_struct, defer_hard_irqs_count));
OS_LINUX_LAYOUT(napi_gro_bitmask,
                offsetof(struct napi_struct, gro_bitmask));
OS_LINUX_LAYOUT(napi_poll, offsetof(struct napi_struct, poll));
OS_LINUX_LAYOUT(napi_list_owner,
                offsetof(struct napi_struct, list_owner));
OS_LINUX_LAYOUT(napi_dev, offsetof(struct napi_struct, dev));
OS_LINUX_LAYOUT(napi_gro_hash, offsetof(struct napi_struct, gro_hash));
OS_LINUX_LAYOUT(napi_skb, offsetof(struct napi_struct, skb));
OS_LINUX_LAYOUT(napi_rx_list, offsetof(struct napi_struct, rx_list));
OS_LINUX_LAYOUT(napi_rx_count, offsetof(struct napi_struct, rx_count));
OS_LINUX_LAYOUT(napi_napi_id, offsetof(struct napi_struct, napi_id));
OS_LINUX_LAYOUT(napi_thread, offsetof(struct napi_struct, thread));
OS_LINUX_LAYOUT(napi_dev_list, offsetof(struct napi_struct, dev_list));
OS_LINUX_LAYOUT(napi_irq, offsetof(struct napi_struct, irq));

OS_LINUX_LAYOUT(sk_buff_size, sizeof(struct sk_buff));
OS_LINUX_LAYOUT(sk_buff_next, offsetof(struct sk_buff, next));
OS_LINUX_LAYOUT(sk_buff_dev, offsetof(struct sk_buff, dev));
OS_LINUX_LAYOUT(sk_buff_sk, offsetof(struct sk_buff, sk));
OS_LINUX_LAYOUT(sk_buff_protocol, offsetof(struct sk_buff, protocol));
OS_LINUX_LAYOUT(sk_buff_mac_header,
                offsetof(struct sk_buff, mac_header));
OS_LINUX_LAYOUT(sk_buff_pkt_type, PKT_TYPE_OFFSET);
OS_LINUX_LAYOUT(sk_buff_len, offsetof(struct sk_buff, len));
OS_LINUX_LAYOUT(sk_buff_data_len, offsetof(struct sk_buff, data_len));
OS_LINUX_LAYOUT(sk_buff_queue_mapping,
                offsetof(struct sk_buff, queue_mapping));
OS_LINUX_LAYOUT(sk_buff_truesize, offsetof(struct sk_buff, truesize));
OS_LINUX_LAYOUT(sk_buff_tail, offsetof(struct sk_buff, tail));
OS_LINUX_LAYOUT(sk_buff_end, offsetof(struct sk_buff, end));
OS_LINUX_LAYOUT(sk_buff_head, offsetof(struct sk_buff, head));
OS_LINUX_LAYOUT(sk_buff_data, offsetof(struct sk_buff, data));
OS_LINUX_LAYOUT(sk_buff_users, offsetof(struct sk_buff, users));
OS_LINUX_LAYOUT(sk_buff_destructor,
                offsetof(struct sk_buff, destructor));
OS_LINUX_LAYOUT(sk_buff_refdst, offsetof(struct sk_buff, _skb_refdst));
OS_LINUX_LAYOUT(sk_buff_nfct, offsetof(struct sk_buff, _nfct));
OS_LINUX_LAYOUT(sk_buff_active_extensions,
                offsetof(struct sk_buff, active_extensions));
OS_LINUX_LAYOUT(sk_buff_cloned_flags,
                offsetof(struct sk_buff, __cloned_offset));
OS_LINUX_LAYOUT(sk_buff_napi_id, offsetof(struct sk_buff, napi_id));

OS_LINUX_LAYOUT(skb_shared_info_size, sizeof(struct skb_shared_info));
OS_LINUX_LAYOUT(skb_shared_info_flags,
                offsetof(struct skb_shared_info, flags));
OS_LINUX_LAYOUT(skb_shared_info_nr_frags,
                offsetof(struct skb_shared_info, nr_frags));
OS_LINUX_LAYOUT(skb_shared_info_gso_size,
                offsetof(struct skb_shared_info, gso_size));
OS_LINUX_LAYOUT(skb_shared_info_gso_segs,
                offsetof(struct skb_shared_info, gso_segs));
OS_LINUX_LAYOUT(skb_shared_info_frag_list,
                offsetof(struct skb_shared_info, frag_list));
OS_LINUX_LAYOUT(skb_shared_info_dataref,
                offsetof(struct skb_shared_info, dataref));
OS_LINUX_LAYOUT(skb_shared_info_destructor_arg,
                offsetof(struct skb_shared_info, destructor_arg));
OS_LINUX_LAYOUT(skb_shared_info_frags,
                offsetof(struct skb_shared_info, frags));
OS_LINUX_LAYOUT(skb_frag_size, sizeof(skb_frag_t));
OS_LINUX_LAYOUT(skb_frag_page, offsetof(skb_frag_t, bv_page));
OS_LINUX_LAYOUT(skb_frag_len, offsetof(skb_frag_t, bv_len));
OS_LINUX_LAYOUT(skb_frag_offset, offsetof(skb_frag_t, bv_offset));
OS_LINUX_LAYOUT(max_skb_frags, MAX_SKB_FRAGS);

OS_LINUX_LAYOUT(netdev_queue_size, sizeof(struct netdev_queue));
OS_LINUX_LAYOUT(netdev_queue_dev, offsetof(struct netdev_queue, dev));
OS_LINUX_LAYOUT(netdev_queue_qdisc, offsetof(struct netdev_queue, qdisc));
OS_LINUX_LAYOUT(netdev_queue_tx_maxrate,
                offsetof(struct netdev_queue, tx_maxrate));
OS_LINUX_LAYOUT(netdev_queue_napi, offsetof(struct netdev_queue, napi));
OS_LINUX_LAYOUT(netdev_queue_xmit_lock,
                offsetof(struct netdev_queue, _xmit_lock));
OS_LINUX_LAYOUT(netdev_queue_trans_start,
                offsetof(struct netdev_queue, trans_start));
OS_LINUX_LAYOUT(netdev_queue_state, offsetof(struct netdev_queue, state));
OS_LINUX_LAYOUT(netdev_rx_queue_size, sizeof(struct netdev_rx_queue));
OS_LINUX_LAYOUT(netdev_rx_queue_dev, offsetof(struct netdev_rx_queue, dev));
OS_LINUX_LAYOUT(netdev_rx_queue_napi,
                offsetof(struct netdev_rx_queue, napi));

OS_LINUX_LAYOUT(ethtool_link_mode_mask_nbits,
                __ETHTOOL_LINK_MODE_MASK_NBITS);

/* Delayed work uses a profile-specific work_struct, timer_list, and hlist
 * layout. These are measured from the target headers, never inferred from
 * the host compiler or another Linux release. */
OS_LINUX_LAYOUT(work_struct_size, sizeof(struct work_struct));
OS_LINUX_LAYOUT(work_struct_data, offsetof(struct work_struct, data));
OS_LINUX_LAYOUT(work_struct_entry, offsetof(struct work_struct, entry));
OS_LINUX_LAYOUT(work_struct_func, offsetof(struct work_struct, func));
OS_LINUX_LAYOUT(delayed_work_size, sizeof(struct delayed_work));
OS_LINUX_LAYOUT(delayed_work_work, offsetof(struct delayed_work, work));
OS_LINUX_LAYOUT(delayed_work_timer, offsetof(struct delayed_work, timer));
OS_LINUX_LAYOUT(delayed_work_wq, offsetof(struct delayed_work, wq));
OS_LINUX_LAYOUT(delayed_work_cpu, offsetof(struct delayed_work, cpu));
OS_LINUX_LAYOUT(timer_list_size, sizeof(struct timer_list));
OS_LINUX_LAYOUT(timer_list_entry, offsetof(struct timer_list, entry));
OS_LINUX_LAYOUT(timer_list_expires, offsetof(struct timer_list, expires));
OS_LINUX_LAYOUT(timer_list_function, offsetof(struct timer_list, function));
OS_LINUX_LAYOUT(timer_list_flags, offsetof(struct timer_list, flags));
OS_LINUX_LAYOUT(hlist_node_size, sizeof(struct hlist_node));
OS_LINUX_LAYOUT(hlist_node_next, offsetof(struct hlist_node, next));
OS_LINUX_LAYOUT(hlist_node_pprev, offsetof(struct hlist_node, pprev));
OS_LINUX_LAYOUT(dql_size, sizeof(struct dql));
OS_LINUX_LAYOUT(dql_num_queued, offsetof(struct dql, num_queued));
OS_LINUX_LAYOUT(dql_adj_limit, offsetof(struct dql, adj_limit));
OS_LINUX_LAYOUT(dql_last_obj_cnt, offsetof(struct dql, last_obj_cnt));
OS_LINUX_LAYOUT(dql_limit, offsetof(struct dql, limit));
OS_LINUX_LAYOUT(dql_num_completed, offsetof(struct dql, num_completed));
OS_LINUX_LAYOUT(dql_prev_ovlimit, offsetof(struct dql, prev_ovlimit));
OS_LINUX_LAYOUT(dql_prev_num_queued, offsetof(struct dql, prev_num_queued));
OS_LINUX_LAYOUT(dql_prev_last_obj_cnt,
                offsetof(struct dql, prev_last_obj_cnt));
OS_LINUX_LAYOUT(dql_lowest_slack, offsetof(struct dql, lowest_slack));
OS_LINUX_LAYOUT(dql_slack_start_time,
                offsetof(struct dql, slack_start_time));
OS_LINUX_LAYOUT(dql_max_limit, offsetof(struct dql, max_limit));
OS_LINUX_LAYOUT(dql_min_limit, offsetof(struct dql, min_limit));
OS_LINUX_LAYOUT(dql_slack_hold_time,
                offsetof(struct dql, slack_hold_time));
OS_LINUX_LAYOUT(net_skb_pad,
                (32 > L1_CACHE_BYTES) ? 32 : L1_CACHE_BYTES);
OS_LINUX_LAYOUT(net_ip_align, NET_IP_ALIGN);
OS_LINUX_LAYOUT(l1_cache_bytes, L1_CACHE_BYTES);
OS_LINUX_LAYOUT(qdisc_size, sizeof(struct Qdisc));
OS_LINUX_LAYOUT(qdisc_state, offsetof(struct Qdisc, state));
OS_LINUX_LAYOUT(qdisc_next_sched, offsetof(struct Qdisc, next_sched));
OS_LINUX_LAYOUT(qdisc_dequeue, offsetof(struct Qdisc, dequeue));
