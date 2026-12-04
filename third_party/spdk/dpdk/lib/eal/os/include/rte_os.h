/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef _RTE_OS_H_
#define _RTE_OS_H_

#include <alloca.h>
#include <sched.h>
#include <sys/queue.h>

#define RTE_TAILQ_HEAD(name, type) TAILQ_HEAD(name, type)
#define RTE_TAILQ_ENTRY(type) TAILQ_ENTRY(type)
#define RTE_TAILQ_FOREACH(var, head, field) TAILQ_FOREACH(var, head, field)
#define RTE_TAILQ_FIRST(head) TAILQ_FIRST(head)
#define RTE_TAILQ_NEXT(elem, field) TAILQ_NEXT(elem, field)
#define RTE_STAILQ_HEAD(name, type) STAILQ_HEAD(name, type)
#define RTE_STAILQ_ENTRY(type) STAILQ_ENTRY(type)

#ifdef CPU_SETSIZE
typedef cpu_set_t rte_cpuset_t;
#define RTE_HAS_CPUSET

static inline void
rte_os_cpuset_and(rte_cpuset_t *dst, const rte_cpuset_t *a,
		       const rte_cpuset_t *b)
{
	rte_cpuset_t tmp;
	CPU_ZERO(&tmp);
	for (unsigned int i = 0; i < CPU_SETSIZE; ++i)
		if (CPU_ISSET(i, a) && CPU_ISSET(i, b)) CPU_SET(i, &tmp);
	*dst = tmp;
}

static inline void
rte_os_cpuset_or(rte_cpuset_t *dst, const rte_cpuset_t *a,
		      const rte_cpuset_t *b)
{
	rte_cpuset_t tmp;
	CPU_ZERO(&tmp);
	for (unsigned int i = 0; i < CPU_SETSIZE; ++i)
		if (CPU_ISSET(i, a) || CPU_ISSET(i, b)) CPU_SET(i, &tmp);
	*dst = tmp;
}

static inline void
rte_os_cpuset_xor(rte_cpuset_t *dst, const rte_cpuset_t *a,
		       const rte_cpuset_t *b)
{
	rte_cpuset_t tmp;
	CPU_ZERO(&tmp);
	for (unsigned int i = 0; i < CPU_SETSIZE; ++i)
		if (CPU_ISSET(i, a) != CPU_ISSET(i, b)) CPU_SET(i, &tmp);
	*dst = tmp;
}

#define RTE_CPU_AND(dst, a, b) rte_os_cpuset_and((dst), (a), (b))
#define RTE_CPU_OR(dst, a, b) rte_os_cpuset_or((dst), (a), (b))
#define RTE_CPU_NOT(dst, src) rte_os_cpuset_xor((dst), (dst), (src))
#define RTE_CPU_FILL(set) do { \
	CPU_ZERO(set); \
	for (unsigned int rte_cpu_i = 0; rte_cpu_i < CPU_SETSIZE; ++rte_cpu_i) \
		CPU_SET(rte_cpu_i, (set)); \
} while (0)
#endif

#endif /* _RTE_OS_H_ */
