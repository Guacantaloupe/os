#ifndef OS_USER_DRIVER_COMPAT_CODE_CACHE_H
#define OS_USER_DRIVER_COMPAT_CODE_CACHE_H

#include <stdint.h>
#include "driver_compat_dbt.h"

#define DRIVER_COMPAT_CODE_CACHE_MAX_BYTES (64U * 1024U)
#define DRIVER_COMPAT_CODE_CACHE_INIT {0}

enum {
    DRIVER_COMPAT_CODE_CACHE_MAP_NONE = 0,
    DRIVER_COMPAT_CODE_CACHE_MAP_CURRENT = 1,
    DRIVER_COMPAT_CODE_CACHE_MAP_ADDRSPACE = 2,
};

typedef struct {
    uint64_t memobj_cap;
    uint64_t address_space_cap;
    uint64_t virtual_address;
    uintptr_t guest_instance;
    uint64_t guest_generation;
    uint32_t guest_entry_offset;
    uint32_t mapped_bytes;
    uint32_t active;
    uint32_t mapping_kind;
} driver_compat_code_cache_t;

/* Initialize with DRIVER_COMPAT_CODE_CACHE_INIT, then publish
 * translator-generated host-ISA code into a dedicated address space.
 * `staging_address` must be a free, page-aligned range in the caller's address
 * space; `code_address` must be a free, page-aligned range in the target
 * address space. The function creates an RW MemoryObject mapping, copies the
 * code, removes the writable mapping and write/grant rights, then maps it RX.
 * This enforces W^X for the object; it does not validate or make arbitrary
 * machine code safe. */
int driver_compat_code_cache_publish(
    driver_compat_code_cache_t *cache, uint64_t broker_cap,
    uint64_t address_space_cap, uint64_t staging_address,
    uint64_t code_address, const uint8_t *native_code, uint32_t code_size);

/* Publish into the calling thread's own address space. */
int driver_compat_code_cache_publish_current(
    driver_compat_code_cache_t *cache, uint64_t broker_cap,
    uint64_t staging_address, uint64_t code_address,
    const uint8_t *native_code, uint32_t code_size);

/* Compile the current guest block and publish it through the W^X path.
 * `generated_buffer` is caller-owned scratch memory. At execution time the
 * guest instance pointer passed to the generated block must be valid in the
 * target address space. */
int driver_compat_x64_cache_current_block(
    driver_compat_code_cache_t *cache,
    const driver_compat_x64_instance_t *instance,
    uint8_t *generated_buffer, uint32_t buffer_capacity,
    uint64_t broker_cap, uint64_t address_space_cap,
    uint64_t staging_address, uint64_t code_address);
int driver_compat_x64_cache_current_block_here(
    driver_compat_code_cache_t *cache,
    const driver_compat_x64_instance_t *instance,
    uint8_t *generated_buffer, uint32_t buffer_capacity,
    uint64_t broker_cap, uint64_t staging_address, uint64_t code_address);

/* Compile, publish, and execute one block in the calling process. A one-entry
 * cache is replaced when RIP changes. Unsupported native blocks fall back to
 * the checked interpreter. The caller must reserve staging/code VAs, invoke
 * this from the same user thread for the cache lifetime, and keep the
 * instance alive while cached code can run. Destroy/invalidate the cache
 * before destroying or reinitializing that instance. */
driver_compat_x64_step_t driver_compat_x64_step_native(
    driver_compat_x64_instance_t *instance,
    driver_compat_code_cache_t *cache, uint8_t *generated_buffer,
    uint32_t buffer_capacity, uint64_t broker_cap,
    uint64_t staging_address, uint64_t code_address);

/* The caller must stop and quiesce every thread that can execute this cache
 * before destroying it. */
int driver_compat_code_cache_destroy(driver_compat_code_cache_t *cache);

#endif
