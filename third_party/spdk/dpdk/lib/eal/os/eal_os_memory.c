/* SPDX-License-Identifier: BSD-3-Clause */

#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <rte_errno.h>
#include <rte_eal.h>
#include <rte_eal_paging.h>
#include <rte_memory.h>

#include "eal_internal_cfg.h"
#include "eal_memalloc.h"
#include "eal_memcfg.h"
#include "eal_private.h"

#define OS_DEFAULT_MEMORY (64ULL * 1024ULL * 1024ULL)

int
rte_eal_memseg_init(void)
{
	struct rte_mem_config *mcfg = rte_eal_get_configuration()->mem_config;
	struct internal_config *internal = eal_get_internal_configuration();
	struct rte_memseg_list *msl;
	size_t page_size = rte_mem_page_size();
	size_t memory_size;
	size_t n_segments;

	if (rte_eal_process_type() != RTE_PROC_PRIMARY) {
		rte_errno = ENOTSUP;
		return -1;
	}
	if (page_size != RTE_PGSIZE_4K || mcfg == NULL) {
		rte_errno = ENOTSUP;
		return -1;
	}

	/* OS starts with one fixed legacy heap; dynamic segments are not
	 * admitted until their mapping and allocator lifecycle is implemented. */
	internal->legacy_mem = 1;
	if (internal->memory == 0)
		internal->memory = OS_DEFAULT_MEMORY;
	if (internal->memory > SIZE_MAX) {
		rte_errno = EOVERFLOW;
		return -1;
	}
	memory_size = RTE_ALIGN_CEIL((size_t)internal->memory, page_size);
	n_segments = memory_size / page_size;
	if (n_segments == 0 || n_segments > INT_MAX) {
		rte_errno = EINVAL;
		return -1;
	}

	msl = &mcfg->memsegs[0];
	if (eal_memseg_list_init_named(msl, "os-legacy", page_size,
			(int)n_segments, 0, true) != 0)
		return -1;
	return 0;
}

int
rte_eal_hugepage_init(void)
{
	struct rte_mem_config *mcfg = rte_eal_get_configuration()->mem_config;
	struct rte_memseg_list *msl = &mcfg->memsegs[0];
	struct internal_config *internal = eal_get_internal_configuration();
	void *address;

	if (!internal->no_hugetlbfs || !internal->legacy_mem ||
	    msl->page_sz != RTE_PGSIZE_4K || msl->len != 0) {
		rte_errno = ENOTSUP;
		return -1;
	}
	address = rte_mem_map(NULL, msl->memseg_arr.len * msl->page_sz,
			RTE_PROT_READ | RTE_PROT_WRITE,
			RTE_MAP_PRIVATE | RTE_MAP_ANONYMOUS, -1, 0);
	if (address == NULL)
		return -1;

	msl->base_va = address;
	msl->len = msl->memseg_arr.len * msl->page_sz;
	eal_memseg_list_populate(msl, address, msl->memseg_arr.len);
	return 0;
}

int
rte_eal_hugepage_attach(void)
{
	rte_errno = ENOTSUP;
	return -1;
}

int
eal_memalloc_get_seg_fd(int list_idx __rte_unused,
		int seg_idx __rte_unused)
{
	rte_errno = ENOTSUP;
	return -ENOTSUP;
}

int
eal_memalloc_get_seg_fd_offset(int list_idx __rte_unused,
		int seg_idx __rte_unused, size_t *offset __rte_unused)
{
	rte_errno = ENOTSUP;
	return -ENOTSUP;
}

int
eal_memalloc_set_seg_fd(int list_idx __rte_unused,
		int seg_idx __rte_unused, int fd __rte_unused)
{
	rte_errno = ENOTSUP;
	return -ENOTSUP;
}

int
eal_memalloc_set_seg_list_fd(int list_idx __rte_unused, int fd __rte_unused)
{
	rte_errno = ENOTSUP;
	return -ENOTSUP;
}

int
eal_memalloc_alloc_seg_bulk(struct rte_memseg **ms __rte_unused,
		int n_segs __rte_unused, size_t page_sz __rte_unused,
		int socket __rte_unused, bool exact __rte_unused)
{
	rte_errno = ENOTSUP;
	return -ENOTSUP;
}

struct rte_memseg *
eal_memalloc_alloc_seg(size_t page_sz __rte_unused,
		int socket __rte_unused)
{
	rte_errno = ENOTSUP;
	return NULL;
}

int
eal_memalloc_free_seg_bulk(struct rte_memseg **ms __rte_unused,
		int n_segs __rte_unused)
{
	rte_errno = ENOTSUP;
	return -ENOTSUP;
}

int
eal_memalloc_free_seg(struct rte_memseg *ms __rte_unused)
{
	rte_errno = ENOTSUP;
	return -ENOTSUP;
}

int
eal_memalloc_sync_with_primary(void)
{
	rte_errno = ENOTSUP;
	return -ENOTSUP;
}

int
eal_memalloc_init(void)
{
	return 0;
}

int
eal_memalloc_cleanup(void)
{
	return 0;
}
