/* SPDX-License-Identifier: BSD-3-Clause */

#include <errno.h>

#include <eal_export.h>
#include <rte_epoll.h>
#include <rte_interrupts.h>

RTE_EXPORT_INTERNAL_SYMBOL(rte_intr_rx_ctl)
int
rte_intr_rx_ctl(struct rte_intr_handle *intr_handle __rte_unused,
		int epfd __rte_unused, int op __rte_unused,
		unsigned int vec __rte_unused, void *data __rte_unused)
{
	return -ENOTSUP;
}

RTE_EXPORT_INTERNAL_SYMBOL(rte_intr_cap_multiple)
int
rte_intr_cap_multiple(struct rte_intr_handle *intr_handle __rte_unused)
{
	return 0;
}

RTE_EXPORT_SYMBOL(rte_epoll_wait)
int
rte_epoll_wait(int epfd __rte_unused,
		struct rte_epoll_event *events __rte_unused,
		int maxevents __rte_unused, int timeout __rte_unused)
{
	return -ENOTSUP;
}

RTE_EXPORT_SYMBOL(rte_epoll_wait_interruptible)
int
rte_epoll_wait_interruptible(int epfd __rte_unused,
		struct rte_epoll_event *events __rte_unused,
		int maxevents __rte_unused, int timeout __rte_unused)
{
	return -ENOTSUP;
}

RTE_EXPORT_SYMBOL(rte_epoll_ctl)
int
rte_epoll_ctl(int epfd __rte_unused, int op __rte_unused,
		int fd __rte_unused, struct rte_epoll_event *event __rte_unused)
{
	return -ENOTSUP;
}
