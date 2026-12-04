/*   SPDX-License-Identifier: BSD-3-Clause
 *   OS-specific SPDK environment configuration.
 */

#ifndef SPDK_ENV_OS_H
#define SPDK_ENV_OS_H

#include "spdk/env.h"

#define SPDK_ENV_OS_CONTEXT_MAGIC 0x434F4458U
#define SPDK_ENV_OS_CONTEXT_VERSION 2U

/* One SPDK process owns one device capability. This lets spdk_vtophys() map
 * only buffers allocated by the device-scoped DMA arena. */
struct spdk_env_os_context {
	uint32_t magic;
	uint32_t version;
	uint32_t size;
	uint32_t reserved;
	uint64_t memory_broker_cap;
	uint64_t device_cap;
	uint64_t dma_virtual_base;
	uint64_t dma_virtual_size;
	uint8_t dma_address_bits;
	uint8_t reserved2[7];
	/* Capability handles are supplied by the launch manifest. */
	uint64_t bar_caps[6];
	uint64_t mmio_virtual_base;
	uint64_t mmio_virtual_size;
};

static inline void spdk_env_os_context_init(
	struct spdk_env_os_context *context) {
	if (!context) return;
	*context = (struct spdk_env_os_context){
		.magic = SPDK_ENV_OS_CONTEXT_MAGIC,
		.version = SPDK_ENV_OS_CONTEXT_VERSION,
		.size = sizeof(*context),
		.memory_broker_cap = UINT64_MAX,
		.device_cap = UINT64_MAX,
		.dma_address_bits = 48,
	};
	for (uint32_t i = 0; i < 6; ++i) context->bar_caps[i] = UINT64_MAX;
}

#endif
