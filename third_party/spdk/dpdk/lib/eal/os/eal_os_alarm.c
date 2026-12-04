/* SPDX-License-Identifier: BSD-3-Clause */

#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

#include <eal_export.h>
#include <eal_trace_internal.h>
#include <rte_alarm.h>
#include <rte_errno.h>

struct os_alarm {
	struct os_alarm *next;
	struct timespec deadline;
	rte_eal_alarm_callback callback;
	void *argument;
	bool executing;
	pthread_t executing_thread;
};

static pthread_mutex_t alarm_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t alarm_cond;
static pthread_once_t alarm_cond_once = PTHREAD_ONCE_INIT;
static int alarm_cond_error;
static struct os_alarm *alarms;
static struct os_alarm *active_alarms;
static pthread_t alarm_thread;
static bool alarm_thread_started;
static bool alarm_thread_stopping;

static void
alarm_cond_init(void)
{
	pthread_condattr_t attr;
	int ret = pthread_condattr_init(&attr);
	if (ret == 0) {
		ret = pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
		if (ret == 0)
			ret = pthread_cond_init(&alarm_cond, &attr);
		pthread_condattr_destroy(&attr);
	}
	if (ret != 0)
		alarm_cond_error = ret;
}

static int
compare_time(const struct timespec *a, const struct timespec *b)
{
	if (a->tv_sec != b->tv_sec)
		return a->tv_sec < b->tv_sec ? -1 : 1;
	if (a->tv_nsec != b->tv_nsec)
		return a->tv_nsec < b->tv_nsec ? -1 : 1;
	return 0;
}

static void *
alarm_worker(void *unused)
{
	(void)unused;
	pthread_mutex_lock(&alarm_mutex);
	while (!alarm_thread_stopping) {
		struct os_alarm *entry;
		struct timespec now;

		if (alarms == NULL) {
			pthread_cond_wait(&alarm_cond, &alarm_mutex);
			continue;
		}
		clock_gettime(CLOCK_MONOTONIC, &now);
		if (compare_time(&now, &alarms->deadline) < 0) {
			pthread_cond_timedwait(&alarm_cond, &alarm_mutex,
					&alarms->deadline);
			continue;
		}

		entry = alarms;
		alarms = entry->next;
		entry->executing = true;
		entry->executing_thread = pthread_self();
		entry->next = active_alarms;
		active_alarms = entry;
		pthread_mutex_unlock(&alarm_mutex);
		entry->callback(entry->argument);
		pthread_mutex_lock(&alarm_mutex);
		{
			struct os_alarm **cursor;
			for (cursor = &active_alarms; *cursor != NULL;
			     cursor = &(*cursor)->next) {
				if (*cursor == entry) {
					*cursor = entry->next;
					break;
				}
			}
		}
		free(entry);
		pthread_cond_broadcast(&alarm_cond);
	}
	pthread_mutex_unlock(&alarm_mutex);
	return NULL;
}

static int
alarm_worker_start(void)
{
	int ret;

	if (alarm_thread_started)
		return 0;
	ret = pthread_once(&alarm_cond_once, alarm_cond_init);
	if (ret != 0 || alarm_cond_error != 0) {
		if (ret == 0)
			ret = alarm_cond_error;
		goto error;
	}
	ret = pthread_create(&alarm_thread, NULL, alarm_worker, NULL);
	if (ret != 0)
		goto error;
	alarm_thread_started = true;
	return 0;
error:
	rte_errno = ret;
	return -1;
}

RTE_EXPORT_SYMBOL(rte_eal_alarm_set)
int
rte_eal_alarm_set(uint64_t us, rte_eal_alarm_callback callback, void *argument)
{
	struct os_alarm *entry, **cursor;
	uint64_t ns;
	int ret;

	if (us == 0 || us > (UINT64_MAX - UINT64_C(1000000)) || callback == NULL) {
		rte_errno = EINVAL;
		return -EINVAL;
	}
	entry = calloc(1, sizeof(*entry));
	if (entry == NULL) {
		rte_errno = ENOMEM;
		return -ENOMEM;
	}
	if (clock_gettime(CLOCK_MONOTONIC, &entry->deadline) != 0) {
		ret = errno;
		free(entry);
		rte_errno = ret;
		return -ret;
	}
	ns = us * 1000;
	entry->deadline.tv_sec += (time_t)(ns / 1000000000ULL);
	entry->deadline.tv_nsec += (long)(ns % 1000000000ULL);
	if (entry->deadline.tv_nsec >= 1000000000L) {
		entry->deadline.tv_sec++;
		entry->deadline.tv_nsec -= 1000000000L;
	}
	entry->callback = callback;
	entry->argument = argument;

	pthread_mutex_lock(&alarm_mutex);
	ret = alarm_worker_start();
	if (ret == 0) {
		for (cursor = &alarms; *cursor != NULL;
		     cursor = &(*cursor)->next) {
			if (compare_time(&entry->deadline,
					&(*cursor)->deadline) < 0)
				break;
		}
		entry->next = *cursor;
		*cursor = entry;
		pthread_cond_broadcast(&alarm_cond);
	}
	pthread_mutex_unlock(&alarm_mutex);
	if (ret != 0) {
		free(entry);
		return -1;
	}
	rte_eal_trace_alarm_set(us, callback, argument, 0);
	return 0;
}

RTE_EXPORT_SYMBOL(rte_eal_alarm_cancel)
int
rte_eal_alarm_cancel(rte_eal_alarm_callback callback, void *argument)
{
	struct os_alarm **cursor, *entry;
	int count = 0, executing = 0;
	bool self = false;

	if (callback == NULL) {
		rte_errno = EINVAL;
		return -EINVAL;
	}
	pthread_mutex_lock(&alarm_mutex);
	for (;;) {
		cursor = &alarms;
		while ((entry = *cursor) != NULL) {
			if (entry->callback != callback ||
			    (argument != (void *)-1 && entry->argument != argument)) {
				cursor = &entry->next;
				continue;
			}
			*cursor = entry->next;
			free(entry);
			count++;
		}
		for (entry = active_alarms; entry != NULL; entry = entry->next) {
			if (entry->callback != callback ||
			    (argument != (void *)-1 && entry->argument != argument))
				continue;
			if (pthread_equal(entry->executing_thread, pthread_self()))
				self = true;
			else
				executing++;
		}
		if (executing != 0 && !self) {
			pthread_cond_wait(&alarm_cond, &alarm_mutex);
			executing = 0;
			continue;
		}
		break;
	}
	pthread_cond_broadcast(&alarm_cond);
	pthread_mutex_unlock(&alarm_mutex);
	if (self)
		rte_errno = EINPROGRESS;
	else if (count == 0)
		rte_errno = ENOENT;
	rte_eal_trace_alarm_cancel(callback, argument, count);
	return count;
}

void rte_eal_alarm_cleanup(void);

void
rte_eal_alarm_cleanup(void)
{
	struct os_alarm *entry, *next;

	pthread_mutex_lock(&alarm_mutex);
	if (!alarm_thread_started) {
		pthread_mutex_unlock(&alarm_mutex);
		return;
	}
	alarm_thread_stopping = true;
	pthread_cond_broadcast(&alarm_cond);
	pthread_mutex_unlock(&alarm_mutex);
	pthread_join(alarm_thread, NULL);
	pthread_mutex_lock(&alarm_mutex);
	for (entry = alarms; entry != NULL; entry = next) {
		next = entry->next;
		free(entry);
	}
	alarms = NULL;
	while (active_alarms != NULL)
		pthread_cond_wait(&alarm_cond, &alarm_mutex);
	alarm_thread_started = false;
	alarm_thread_stopping = false;
	pthread_mutex_unlock(&alarm_mutex);
}
