/* SPDX-License-Identifier: BSD-3-Clause
 * Copyright(c) 2022 Red Hat, Inc.
 */

#include <errno.h>
#include <unistd.h>

#include <rte_debug.h>

#include "eal_private.h"

#ifdef RTE_EXEC_ENV_OS
#include <stdbool.h>
#include <pthread.h>

struct os_worker_sync {
	pthread_mutex_t mutex;
	pthread_cond_t condition;
	uint32_t submitted;
	uint32_t acknowledged;
	bool stopping;
};

static struct os_worker_sync os_worker_sync[RTE_MAX_LCORE];
static pthread_once_t os_worker_sync_once = PTHREAD_ONCE_INIT;
static int os_worker_sync_error;

static void
os_worker_sync_initialize(void)
{
	unsigned int i;

	for (i = 0; i < RTE_MAX_LCORE; i++) {
		int ret = pthread_mutex_init(&os_worker_sync[i].mutex, NULL);
		if (ret != 0) {
			os_worker_sync_error = ret;
			return;
		}
		ret = pthread_cond_init(&os_worker_sync[i].condition, NULL);
		if (ret != 0) {
			os_worker_sync_error = ret;
			return;
		}
	}
}

int
eal_os_worker_sync_init(void)
{
	int ret = pthread_once(&os_worker_sync_once,
			os_worker_sync_initialize);
	if (ret != 0)
		return -ret;
	return os_worker_sync_error == 0 ? 0 : -os_worker_sync_error;
}

int
eal_thread_wake_worker(unsigned int worker_id)
{
	struct os_worker_sync *sync;
	uint32_t ticket;
	int ret;

	if (worker_id >= RTE_MAX_LCORE || eal_os_worker_sync_init() != 0)
		return -EINVAL;
	sync = &os_worker_sync[worker_id];
	ret = pthread_mutex_lock(&sync->mutex);
	if (ret != 0)
		return -ret;
	ticket = ++sync->submitted;
	pthread_cond_broadcast(&sync->condition);
	while (sync->acknowledged != ticket) {
		ret = pthread_cond_wait(&sync->condition, &sync->mutex);
		if (ret != 0) {
			pthread_mutex_unlock(&sync->mutex);
			return -ret;
		}
	}
	pthread_mutex_unlock(&sync->mutex);
	return 0;
}

void
eal_thread_wait_command(void)
{
	unsigned int lcore_id = rte_lcore_id();
	struct os_worker_sync *sync;

	if (lcore_id >= RTE_MAX_LCORE || eal_os_worker_sync_init() != 0)
		rte_panic("invalid OS worker synchronization state\n");
	sync = &os_worker_sync[lcore_id];
	pthread_mutex_lock(&sync->mutex);
	while (sync->submitted == sync->acknowledged)
		pthread_cond_wait(&sync->condition, &sync->mutex);
	if (sync->stopping) {
		sync->acknowledged = sync->submitted;
		pthread_cond_broadcast(&sync->condition);
		pthread_mutex_unlock(&sync->mutex);
		pthread_exit(NULL);
	}
	pthread_mutex_unlock(&sync->mutex);
}

void
eal_thread_ack_command(void)
{
	unsigned int lcore_id = rte_lcore_id();
	struct os_worker_sync *sync;

	if (lcore_id >= RTE_MAX_LCORE)
		rte_panic("invalid OS worker lcore\n");
	sync = &os_worker_sync[lcore_id];
	pthread_mutex_lock(&sync->mutex);
	sync->acknowledged = sync->submitted;
	pthread_cond_broadcast(&sync->condition);
	pthread_mutex_unlock(&sync->mutex);
}

int
eal_os_worker_sync_start(unsigned int worker_id)
{
	struct os_worker_sync *sync;
	int ret;

	if (worker_id >= RTE_MAX_LCORE || eal_os_worker_sync_init() != 0)
		return -EINVAL;
	sync = &os_worker_sync[worker_id];
	ret = pthread_mutex_lock(&sync->mutex);
	if (ret != 0)
		return -ret;
	if (sync->submitted != sync->acknowledged) {
		pthread_mutex_unlock(&sync->mutex);
		return -EBUSY;
	}
	sync->stopping = false;
	sync->submitted = 0;
	sync->acknowledged = 0;
	pthread_mutex_unlock(&sync->mutex);
	return 0;
}

int
eal_os_worker_sync_stop(unsigned int worker_id)
{
	struct os_worker_sync *sync;
	uint32_t ticket;
	int ret;

	if (worker_id >= RTE_MAX_LCORE || eal_os_worker_sync_init() != 0)
		return -EINVAL;
	sync = &os_worker_sync[worker_id];
	ret = pthread_mutex_lock(&sync->mutex);
	if (ret != 0)
		return -ret;
	sync->stopping = true;
	ticket = ++sync->submitted;
	pthread_cond_broadcast(&sync->condition);
	while (sync->acknowledged != ticket) {
		ret = pthread_cond_wait(&sync->condition, &sync->mutex);
		if (ret != 0) {
			pthread_mutex_unlock(&sync->mutex);
			return -ret;
		}
	}
	pthread_mutex_unlock(&sync->mutex);
	return 0;
}

#else
int
eal_thread_wake_worker(unsigned int worker_id)
{
	int m2w = lcore_config[worker_id].pipe_main2worker[1];
	int w2m = lcore_config[worker_id].pipe_worker2main[0];
	char c = 0;
	int n;

	do {
		n = write(m2w, &c, 1);
	} while (n == 0 || (n < 0 && errno == EINTR));
	if (n < 0)
		return -EPIPE;

	do {
		n = read(w2m, &c, 1);
	} while (n < 0 && errno == EINTR);
	if (n <= 0)
		return -EPIPE;
	return 0;
}

void
eal_thread_wait_command(void)
{
	unsigned int lcore_id = rte_lcore_id();
	int m2w;
	char c;
	int n;

	m2w = lcore_config[lcore_id].pipe_main2worker[0];
	do {
		n = read(m2w, &c, 1);
	} while (n < 0 && errno == EINTR);
	if (n <= 0)
		rte_panic("cannot read on configuration pipe\n");
}

void
eal_thread_ack_command(void)
{
	unsigned int lcore_id = rte_lcore_id();
	char c = 0;
	int w2m;
	int n;

	w2m = lcore_config[lcore_id].pipe_worker2main[1];
	do {
		n = write(w2m, &c, 1);
	} while (n == 0 || (n < 0 && errno == EINTR));
	if (n < 0)
		rte_panic("cannot write on configuration pipe\n");
}
#endif
