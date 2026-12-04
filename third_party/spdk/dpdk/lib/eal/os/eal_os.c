/* SPDX-License-Identifier: BSD-3-Clause */

#include <errno.h>
#include <stdbool.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <eal_export.h>
#include <rte_bus.h>
#include <rte_cycles.h>
#include <rte_eal.h>
#include <rte_errno.h>
#include <rte_lcore.h>
#include <rte_launch.h>
#include <rte_memory.h>
#include <rte_service_component.h>
#include <rte_thread.h>
#include <rte_string_fns.h>

#include "eal_internal_cfg.h"
#include "eal_private.h"
#include "eal_options.h"
#include "eal_thread.h"
#include "eal_lcore_var.h"
#include "eal_memcfg.h"
#include "malloc_heap.h"

#define OS_DEFAULT_MEMORY (64ULL * 1024ULL * 1024ULL)

void rte_eal_alarm_cleanup(void);

/* OS currently presents online CPUs as lcores on one NUMA node. */
struct lcore_config lcore_config[RTE_MAX_LCORE];
static bool os_worker_started[RTE_MAX_LCORE];

static pthread_mutex_t eal_init_lock = PTHREAD_MUTEX_INITIALIZER;
static bool eal_initialized;

int
eal_cpu_detected(unsigned int lcore_id)
{
	long online = sysconf(_SC_NPROCESSORS_ONLN);

	if (online < 1)
		online = 1;
	return lcore_id < (unsigned long)online && lcore_id < RTE_MAX_LCORE;
}

unsigned
eal_cpu_socket_id(unsigned int cpu_id __rte_unused)
{
	return 0;
}

unsigned
eal_cpu_core_id(unsigned int lcore_id)
{
	return lcore_id;
}

enum rte_proc_type_t
eal_proc_type_detect(void)
{
	/* OS has no cross-process shared EAL configuration yet. */
	return RTE_PROC_PRIMARY;
}

RTE_EXPORT_SYMBOL(rte_sys_gettid)
int
rte_sys_gettid(void)
{
	return (int)syscall(SYS_gettid);
}

RTE_EXPORT_SYMBOL(rte_thread_set_name)
void
rte_thread_set_name(rte_thread_t thread_id, const char *thread_name)
{
	char name[RTE_THREAD_NAME_SIZE];

	if (thread_name == NULL)
		return;
	if (rte_strscpy(name, thread_name, sizeof(name)) < 0)
		name[sizeof(name) - 1] = '\0';
	(void)pthread_setname_np((pthread_t)thread_id.opaque_id, name);
}

uint64_t
get_tsc_freq(uint64_t arch_hz)
{
	struct timespec before, after;
	uint64_t cycles_before, cycles_after, elapsed_ns;

	if (arch_hz != 0)
		return arch_hz;
	if (clock_gettime(CLOCK_MONOTONIC, &before) != 0)
		return 0;
	cycles_before = rte_rdtsc();
	/* Early user processes may not have a functioning sleep queue yet. Use
	 * the monotonic clock itself as the calibration interval instead of
	 * depending on nanosleep during EAL startup. */
	do {
		if (clock_gettime(CLOCK_MONOTONIC, &after) != 0 ||
		    after.tv_sec < before.tv_sec)
			return 0;
		elapsed_ns = (uint64_t)(after.tv_sec - before.tv_sec) * 1000000000ULL;
		if (after.tv_nsec >= before.tv_nsec)
			elapsed_ns += (uint64_t)(after.tv_nsec - before.tv_nsec);
		else
			elapsed_ns -= (uint64_t)(before.tv_nsec - after.tv_nsec);
	} while (elapsed_ns < 10000000ULL);
	cycles_after = rte_rdtsc();
	elapsed_ns = (uint64_t)(after.tv_sec - before.tv_sec) * 1000000000ULL;
	if (after.tv_nsec >= before.tv_nsec)
		elapsed_ns += (uint64_t)(after.tv_nsec - before.tv_nsec);
	else
		elapsed_ns -= (uint64_t)(before.tv_nsec - after.tv_nsec);
	if (elapsed_ns == 0 || cycles_after <= cycles_before)
		return 0;
	return (cycles_after - cycles_before) * 1000000000ULL / elapsed_ns;
}

uint64_t
eal_get_baseaddr(void)
{
	/* Let the kernel choose non-overlapping addresses for ordinary mappings. */
	return 0;
}

RTE_EXPORT_SYMBOL(rte_mem_virt2iova)
rte_iova_t
rte_mem_virt2iova(const void *virt)
{
	const struct rte_memseg *ms;
	uintptr_t address = (uintptr_t)virt;

	if (virt == NULL)
		return RTE_BAD_IOVA;
	ms = rte_mem_virt2memseg(virt, NULL);
	if (ms == NULL || ms->iova == RTE_BAD_IOVA || address < (uintptr_t)ms->addr ||
	    address - (uintptr_t)ms->addr >= ms->len)
		return RTE_BAD_IOVA;
	return ms->iova + address - (uintptr_t)ms->addr;
}

RTE_EXPORT_SYMBOL(rte_eal_using_phys_addrs)
int
rte_eal_using_phys_addrs(void)
{
	return 0;
}

static void
rte_eal_init_alert(const char *message)
{
	EAL_LOG(ERR, "%s", message);
}

static uint32_t
os_worker_entry(void *arg)
{
	eal_thread_loop(arg);
	return 0;
}

static int
os_sync_worker(void *arg __rte_unused)
{
	return 0;
}

static int
os_workers_stop(void)
{
	unsigned int lcore_id;
	int first_error = 0;

	RTE_LCORE_FOREACH_WORKER(lcore_id) {
		int ret;

		if (!os_worker_started[lcore_id])
			continue;
		(void)rte_eal_wait_lcore(lcore_id);
		ret = eal_os_worker_sync_stop(lcore_id);
		if (ret == 0)
			ret = rte_thread_join(lcore_config[lcore_id].thread_id, NULL);
		if (ret != 0 && first_error == 0)
			first_error = ret;
		if (ret == 0)
			os_worker_started[lcore_id] = false;
	}
	return first_error;
}

static int
os_workers_start(void)
{
	unsigned int lcore_id;
	int ret;

	ret = eal_os_worker_sync_init();
	if (ret != 0) {
		rte_errno = -ret;
		return -1;
	}
	RTE_LCORE_FOREACH_WORKER(lcore_id) {
		rte_thread_attr_t attr;
		char thread_name[RTE_THREAD_NAME_SIZE];

		lcore_config[lcore_id].state = WAIT;
		lcore_config[lcore_id].f = NULL;
		lcore_config[lcore_id].arg = NULL;
		os_worker_started[lcore_id] = false;
		ret = eal_os_worker_sync_start(lcore_id);
		if (ret != 0) {
			rte_errno = -ret;
			(void)os_workers_stop();
			return -1;
		}
		ret = rte_thread_attr_init(&attr);
		if (ret == 0)
			ret = rte_thread_attr_set_affinity(&attr,
					&lcore_config[lcore_id].cpuset);
		if (ret == 0)
			ret = rte_thread_create(&lcore_config[lcore_id].thread_id,
					&attr, os_worker_entry,
					(void *)(uintptr_t)lcore_id);
		if (ret != 0) {
			rte_errno = ret;
			(void)os_workers_stop();
			return -1;
		}
		os_worker_started[lcore_id] = true;
		ret = snprintf(thread_name, sizeof(thread_name),
				"dpdk-worker%u", lcore_id);
		if (ret > 0)
			rte_thread_set_name(lcore_config[lcore_id].thread_id,
					thread_name);
	}
	if (rte_eal_mp_remote_launch(os_sync_worker, NULL, SKIP_MAIN) != 0)
		goto stop_workers;
	rte_eal_mp_wait_lcore();
	return 0;

stop_workers:
	(void)os_workers_stop();
	return -1;
}

int
rte_eal_timer_init(void)
{
	set_tsc_freq();
	return rte_get_tsc_hz() == 0 ? -1 : 0;
}

RTE_EXPORT_SYMBOL(rte_eal_init)
int
rte_eal_init(int argc, char **argv)
{
	struct rte_config *config = rte_eal_get_configuration();
	struct internal_config *internal = eal_get_internal_configuration();
	int app_argc, ret;

	pthread_mutex_lock(&eal_init_lock);
	if (eal_initialized) {
		rte_errno = EALREADY;
		pthread_mutex_unlock(&eal_init_lock);
		return -1;
	}
	eal_initialized = true;
	pthread_mutex_unlock(&eal_init_lock);

	eal_reset_internal_config(internal);
	if (eal_save_args(argc, argv) < 0 || (app_argc = eal_collate_args(argc, argv)) < 0) {
		rte_eal_init_alert("Invalid command line arguments.");
		rte_errno = EINVAL;
		goto fail;
	}
	if (eal_parse_log_options() < 0 || rte_eal_cpu_init() < 0 ||
	    eal_parse_args() < 0 || eal_option_device_parse() < 0) {
		rte_eal_init_alert("EAL option or CPU initialization failed.");
		if (rte_errno == 0)
			rte_errno = EINVAL;
		goto fail;
	}
	if (internal->process_type != RTE_PROC_PRIMARY &&
	    internal->process_type != RTE_PROC_AUTO) {
		rte_eal_init_alert("OS EAL supports only a primary process.");
		rte_errno = ENOTSUP;
		goto fail;
	}
	if (internal->iova_mode != RTE_IOVA_DC) {
		rte_eal_init_alert("OS cannot provide global PA or VA IOVA mode.");
		rte_errno = ENOTSUP;
		goto fail;
	}
	if (config->lcore_count == 0 ||
	    !rte_lcore_is_enabled(config->main_lcore)) {
		rte_eal_init_alert("EAL main lcore is not enabled.");
		rte_errno = EINVAL;
		goto fail;
	}

	/* The EAL heap is ordinary process memory. Device DMA still requires the
	 * separately authorized OS DMA mapping path. */
	internal->process_type = RTE_PROC_PRIMARY;
	internal->no_hugetlbfs = 1;
	internal->legacy_mem = 1;
	internal->in_memory = 1;
	internal->no_shconf = 1;
	if (internal->memory == 0)
		internal->memory = OS_DEFAULT_MEMORY;
	config->process_type = RTE_PROC_PRIMARY;
	/* DMA IOVAs are allocated per device and are not equal to userspace VAs.
	 * Keep ordinary EAL memsegs at RTE_BAD_IOVA; the OS DMA arena exposes
	 * device-specific IOVAs only for its explicitly mapped buffers. */
	config->iova_mode = RTE_IOVA_DC;
	eal_mcfg_update_from_internal();

	if (rte_bus_scan() != 0) {
		rte_errno = ENODEV;
		goto fail;
	}
	if (rte_eal_memzone_init() < 0) {
		rte_eal_init_alert("EAL memzone initialization failed.");
		rte_errno = ENOMEM;
		goto fail;
	}
	rte_mcfg_mem_read_lock();
	if (rte_eal_memory_init() < 0) {
		rte_mcfg_mem_read_unlock();
		rte_eal_init_alert("EAL memory initialization failed.");
		rte_errno = ENOMEM;
		goto fail;
	}
	if (rte_eal_malloc_heap_init() < 0 || rte_eal_malloc_heap_populate() < 0) {
		rte_mcfg_mem_read_unlock();
		rte_eal_init_alert("EAL malloc heap initialization failed.");
		rte_errno = ENOMEM;
		goto fail;
	}
	rte_mcfg_mem_read_unlock();
	ret = rte_eal_tailqs_init();
	if (ret < 0) {
		rte_eal_init_alert("EAL tail queue initialization failed.");
		rte_errno = ENOMEM;
		goto fail;
	}
	ret = rte_eal_timer_init();
	if (ret < 0) {
		rte_eal_init_alert("EAL timer initialization failed.");
		rte_errno = ENOTSUP;
		goto fail;
	}
	eal_rand_init();
	ret = rte_thread_set_affinity_by_id(rte_thread_self(),
			&lcore_config[config->main_lcore].cpuset);
	if (ret != 0) {
		rte_eal_init_alert("Cannot set main lcore affinity.");
		rte_errno = ret;
		goto fail;
	}
	__rte_thread_init(config->main_lcore,
			&lcore_config[config->main_lcore].cpuset);
	if (os_workers_start() != 0) {
		rte_eal_init_alert("Cannot start EAL worker lcores.");
		if (rte_errno == 0)
			rte_errno = EAGAIN;
		goto fail;
	}
	ret = rte_service_init();
	if (ret != 0) {
		rte_errno = -ret;
		goto fail;
	}
	if (rte_bus_probe() != 0) {
		rte_eal_init_alert("EAL device probing failed.");
		rte_errno = ENOTSUP;
		goto fail;
	}
	eal_mcfg_complete();
	return app_argc;

fail:
	(void)os_workers_stop();
	eal_clean_saved_args();
	pthread_mutex_lock(&eal_init_lock);
	eal_initialized = false;
	pthread_mutex_unlock(&eal_init_lock);
	return -1;
}

RTE_EXPORT_SYMBOL(rte_eal_cleanup)
int
rte_eal_cleanup(void)
{
	struct internal_config *internal = eal_get_internal_configuration();

	(void)os_workers_stop();
	rte_eal_alarm_cleanup();
	eal_bus_cleanup();
	rte_eal_memory_detach();
	eal_cleanup_config(internal);
	eal_lcore_var_cleanup();
	return 0;
}

