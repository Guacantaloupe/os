#include "driver_compat_code_cache.h"

#include "../include/abi/syscall.h"

#define DRIVER_COMPAT_PAGE_SIZE 4096ULL

static int syscall_failed(uint64_t result) {
    return result == UINT64_MAX;
}

static void revoke_object(uint64_t object_cap, uint8_t rights) {
    (void)syscall2(SYS_CAP_REVOKE, object_cap, rights);
}

static int code_cache_publish(
    driver_compat_code_cache_t *cache, uint64_t broker_cap,
    uint64_t address_space_cap, uint64_t staging_address,
    uint64_t code_address, const uint8_t *native_code, uint32_t code_size,
    uint32_t mapping_kind) {
    uint64_t pages;
    uint64_t object_cap;
    uint64_t mapped;
    uint64_t mapped_bytes;
    uintptr_t source_start;
    uintptr_t source_end;
    uintptr_t staging_end;
    uint8_t *staging;

    if (!cache || cache->active || !native_code || !code_size ||
        code_size > DRIVER_COMPAT_CODE_CACHE_MAX_BYTES ||
        (mapping_kind != DRIVER_COMPAT_CODE_CACHE_MAP_CURRENT &&
         mapping_kind != DRIVER_COMPAT_CODE_CACHE_MAP_ADDRSPACE) ||
        (mapping_kind == DRIVER_COMPAT_CODE_CACHE_MAP_ADDRSPACE &&
         address_space_cap >= CAP_HANDLE_LIMIT) ||
        (staging_address & (DRIVER_COMPAT_PAGE_SIZE - 1ULL)) ||
        (code_address & (DRIVER_COMPAT_PAGE_SIZE - 1ULL)))
        return -1;

    pages = ((uint64_t)code_size + DRIVER_COMPAT_PAGE_SIZE - 1ULL) /
            DRIVER_COMPAT_PAGE_SIZE;
    mapped_bytes = pages * DRIVER_COMPAT_PAGE_SIZE;
    source_start = (uintptr_t)native_code;
    if (code_size > UINTPTR_MAX - source_start ||
        mapped_bytes > UINTPTR_MAX - (uintptr_t)staging_address)
        return -1;
    source_end = source_start + code_size;
    staging_end = (uintptr_t)staging_address + (uintptr_t)mapped_bytes;
    if (source_start < staging_end &&
        (uintptr_t)staging_address < source_end)
        return -1;

    object_cap = syscall2(SYS_MEMOBJ_CREATE, broker_cap, pages);
    if (syscall_failed(object_cap) || object_cap >= CAP_HANDLE_LIMIT)
        return -1;

    mapped = syscall3(SYS_MEMOBJ_MAP, object_cap, staging_address,
                      MEMOBJ_MAP_WRITE);
    if (syscall_failed(mapped) || mapped != 0) {
        revoke_object(object_cap, CAP_READ | CAP_WRITE | CAP_GRANT);
        return -1;
    }

    staging = (uint8_t *)(uintptr_t)staging_address;
    for (uint32_t i = 0; i < code_size; ++i) staging[i] = native_code[i];

    /* CAP_WRITE revocation also removes any writable aliases still tracked
     * against this capability, making failure cleanup fail closed. */
    mapped = syscall2(SYS_MEMOBJ_UNMAP, object_cap, staging_address);
    if (syscall_failed(mapped) || mapped != 0) {
        revoke_object(object_cap, CAP_WRITE | CAP_GRANT);
        revoke_object(object_cap, CAP_READ);
        return -1;
    }
    mapped = syscall2(SYS_CAP_REVOKE, object_cap, CAP_WRITE | CAP_GRANT);
    if (syscall_failed(mapped) || mapped != 0) {
        revoke_object(object_cap, CAP_READ);
        return -1;
    }

    mapped = mapping_kind == DRIVER_COMPAT_CODE_CACHE_MAP_CURRENT
        ? syscall3(SYS_MEMOBJ_MAP, object_cap, code_address, MEMOBJ_MAP_EXEC)
        : syscall4(SYS_ADDRSPACE_MAP, address_space_cap, object_cap,
                   code_address, ADDRSPACE_MAP_EXEC);
    if (syscall_failed(mapped) || mapped != 0) {
        revoke_object(object_cap, CAP_READ);
        return -1;
    }

    cache->memobj_cap = object_cap;
    cache->address_space_cap = mapping_kind ==
        DRIVER_COMPAT_CODE_CACHE_MAP_ADDRSPACE ? address_space_cap : 0;
    cache->virtual_address = code_address;
    cache->mapped_bytes = (uint32_t)mapped_bytes;
    cache->mapping_kind = mapping_kind;
    cache->active = 1;
    return 0;
}

int driver_compat_code_cache_publish(
    driver_compat_code_cache_t *cache, uint64_t broker_cap,
    uint64_t address_space_cap, uint64_t staging_address,
    uint64_t code_address, const uint8_t *native_code, uint32_t code_size) {
    return code_cache_publish(cache, broker_cap, address_space_cap,
                               staging_address, code_address, native_code,
                               code_size,
                               DRIVER_COMPAT_CODE_CACHE_MAP_ADDRSPACE);
}

int driver_compat_code_cache_publish_current(
    driver_compat_code_cache_t *cache, uint64_t broker_cap,
    uint64_t staging_address, uint64_t code_address,
    const uint8_t *native_code, uint32_t code_size) {
    return code_cache_publish(cache, broker_cap, 0, staging_address,
                               code_address, native_code, code_size,
                               DRIVER_COMPAT_CODE_CACHE_MAP_CURRENT);
}

int driver_compat_x64_cache_current_block(
    driver_compat_code_cache_t *cache,
    const driver_compat_x64_instance_t *instance,
    uint8_t *generated_buffer, uint32_t buffer_capacity,
    uint64_t broker_cap, uint64_t address_space_cap,
    uint64_t staging_address, uint64_t code_address) {
    uint32_t generated_size = 0;
    if (!cache || cache->active || !instance || !generated_buffer ||
        driver_compat_x64_compile_block(instance, generated_buffer,
                                        buffer_capacity,
                                        &generated_size) != 0 ||
        generated_size == 0)
        return -1;
    if (driver_compat_code_cache_publish(
            cache, broker_cap, address_space_cap, staging_address,
            code_address, generated_buffer, generated_size) != 0)
        return -1;
    cache->guest_instance = (uintptr_t)instance;
    cache->guest_generation = instance->image_generation;
    cache->guest_entry_offset = instance->rip;
    return 0;
}

int driver_compat_x64_cache_current_block_here(
    driver_compat_code_cache_t *cache,
    const driver_compat_x64_instance_t *instance,
    uint8_t *generated_buffer, uint32_t buffer_capacity,
    uint64_t broker_cap, uint64_t staging_address, uint64_t code_address) {
    uint32_t generated_size = 0;
    if (!cache || cache->active || !instance || !generated_buffer ||
        driver_compat_x64_compile_block(instance, generated_buffer,
                                        buffer_capacity,
                                        &generated_size) != 0 ||
        generated_size == 0)
        return -1;
    if (driver_compat_code_cache_publish_current(
            cache, broker_cap, staging_address, code_address,
            generated_buffer, generated_size) != 0)
        return -1;
    cache->guest_instance = (uintptr_t)instance;
    cache->guest_generation = instance->image_generation;
    cache->guest_entry_offset = instance->rip;
    return 0;
}

static driver_compat_x64_step_t run_native_block(
    driver_compat_x64_instance_t *instance,
    const driver_compat_code_cache_t *cache) {
#if defined(__x86_64__)
    typedef uint64_t (__attribute__((sysv_abi)) *native_block_fn)(
        driver_compat_x64_instance_t *);
    native_block_fn block;
    uint64_t raw_result;
    driver_compat_x64_step_t result;

    if (!instance || !cache || !cache->active ||
        cache->mapping_kind != DRIVER_COMPAT_CODE_CACHE_MAP_CURRENT ||
        cache->guest_instance != (uintptr_t)instance ||
        cache->guest_generation != instance->image_generation ||
        instance->state != DRIVER_COMPAT_X64_RUNNING ||
        instance->rip != cache->guest_entry_offset)
        return DRIVER_COMPAT_X64_STEP_BAD_STATE;
    block = (native_block_fn)(uintptr_t)cache->virtual_address;
    raw_result = block(instance);
    if (raw_result > DRIVER_COMPAT_X64_STEP_BAD_STATE) {
        instance->fault = DRIVER_COMPAT_X64_FAULT_BAD_STATE;
        instance->state = DRIVER_COMPAT_X64_FAULTED;
        return DRIVER_COMPAT_X64_STEP_FAULTED;
    }
    result = (driver_compat_x64_step_t)raw_result;
    if (result == DRIVER_COMPAT_X64_STEP_BAD_STATE)
        return driver_compat_x64_step(instance);
    if ((result == DRIVER_COMPAT_X64_STEP_BLOCK &&
         instance->state != DRIVER_COMPAT_X64_RUNNING) ||
        (result == DRIVER_COMPAT_X64_STEP_HALTED &&
         instance->state != DRIVER_COMPAT_X64_HALTED) ||
        (result == DRIVER_COMPAT_X64_STEP_HOSTCALL &&
         instance->state != DRIVER_COMPAT_X64_WAITING_HOSTCALL) ||
        (result == DRIVER_COMPAT_X64_STEP_FAULTED &&
         instance->state != DRIVER_COMPAT_X64_FAULTED) ||
        instance->rip > instance->code_size) {
        instance->fault = DRIVER_COMPAT_X64_FAULT_BAD_STATE;
        instance->state = DRIVER_COMPAT_X64_FAULTED;
        return DRIVER_COMPAT_X64_STEP_FAULTED;
    }
    if (instance->rip < instance->code_size &&
        instance->state != DRIVER_COMPAT_X64_FAULTED &&
        !driver_compat_x64_is_verified_entry(instance, instance->rip)) {
        instance->fault = DRIVER_COMPAT_X64_FAULT_BAD_BRANCH;
        instance->state = DRIVER_COMPAT_X64_FAULTED;
        return DRIVER_COMPAT_X64_STEP_FAULTED;
    }
    return result;
#else
    (void)cache;
    return driver_compat_x64_step(instance);
#endif
}

driver_compat_x64_step_t driver_compat_x64_step_native(
    driver_compat_x64_instance_t *instance,
    driver_compat_code_cache_t *cache, uint8_t *generated_buffer,
    uint32_t buffer_capacity, uint64_t broker_cap,
    uint64_t staging_address, uint64_t code_address) {
    if (!instance || instance->state != DRIVER_COMPAT_X64_RUNNING)
        return driver_compat_x64_step(instance);
    if (instance->mmio_ever_mapped ||
        instance->external_memory_ever_mapped) {
        if (cache && cache->active)
            (void)driver_compat_code_cache_destroy(cache);
        return driver_compat_x64_step(instance);
    }
    if (!cache || !generated_buffer || !buffer_capacity)
        return driver_compat_x64_step(instance);

    if (cache->active &&
        cache->mapping_kind == DRIVER_COMPAT_CODE_CACHE_MAP_CURRENT &&
        cache->guest_instance == (uintptr_t)instance &&
        cache->guest_generation == instance->image_generation &&
        cache->guest_entry_offset == instance->rip)
        return run_native_block(instance, cache);

    if (cache->active) {
        (void)driver_compat_code_cache_destroy(cache);
        if (cache->active) return driver_compat_x64_step(instance);
    }

#if defined(__x86_64__)
    if (driver_compat_x64_cache_current_block_here(
            cache, instance, generated_buffer, buffer_capacity,
            broker_cap, staging_address, code_address) == 0)
        return run_native_block(instance, cache);
#else
    (void)broker_cap;
    (void)staging_address;
    (void)code_address;
#endif
    return driver_compat_x64_step(instance);
}

int driver_compat_code_cache_destroy(driver_compat_code_cache_t *cache) {
    uint64_t revoked;

    if (!cache || !cache->active ||
        cache->memobj_cap >= CAP_HANDLE_LIMIT ||
        cache->address_space_cap >= CAP_HANDLE_LIMIT)
        return -1;

    if (cache->mapping_kind == DRIVER_COMPAT_CODE_CACHE_MAP_CURRENT) {
        (void)syscall2(SYS_MEMOBJ_UNMAP, cache->memobj_cap,
                       cache->virtual_address);
    } else if (cache->mapping_kind ==
               DRIVER_COMPAT_CODE_CACHE_MAP_ADDRSPACE &&
               cache->address_space_cap < CAP_HANDLE_LIMIT) {
        (void)syscall3(SYS_ADDRSPACE_UNMAP, cache->address_space_cap,
                       cache->memobj_cap, cache->virtual_address);
    } else {
        return -1;
    }
    /* Read revocation also tears down any remaining executable mapping owned
     * by this MemoryObject capability if explicit unmap could not complete.
     * The kernel completes those unmaps synchronously before reporting revoke
     * success, so that result is the cleanup guarantee we rely on. */
    revoked = syscall2(SYS_CAP_REVOKE, cache->memobj_cap, CAP_READ);
    if (syscall_failed(revoked) || revoked != 0) return -1;

    cache->memobj_cap = 0;
    cache->address_space_cap = 0;
    cache->virtual_address = 0;
    cache->guest_instance = 0;
    cache->guest_generation = 0;
    cache->guest_entry_offset = 0;
    cache->mapped_bytes = 0;
    cache->active = 0;
    cache->mapping_kind = DRIVER_COMPAT_CODE_CACHE_MAP_NONE;
    return 0;
}
