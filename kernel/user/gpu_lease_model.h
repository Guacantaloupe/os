#ifndef OS_GPU_LEASE_MODEL_H
#define OS_GPU_LEASE_MODEL_H

/*
 * Reference policy for the first process-level GPU isolation boundary.
 *
 * The GPU 3D ABI already scopes opaque context/resource references to the
 * sender process group and carries a generation in every reference. This file
 * states the same rules as a small, host-tested model and adds the two pieces
 * the first phase needs to make explicit:
 *
 *   - a lease is an explicit grant (owner, rights, device epoch, generation);
 *   - a device reset invalidates every lease and every object of the old
 *     epoch, so a client cannot keep using a reference across reset.
 *
 * The VirtIO-GPU provider enforces owner and generation checks for contexts
 * and resources today. The reset/epoch invalidation here is the policy the
 * provider and future native drivers must apply when a reset path exists; it
 * is not a substitute for the provider-side checks.
 */

#include <stdint.h>

enum {
    OS_GPU_LEASE_RIGHT_SUBMIT = 1U << 0,   /* submit execbuffer to a context */
    OS_GPU_LEASE_RIGHT_TRANSFER = 1U << 1, /* transfer resource contents */
    OS_GPU_LEASE_RIGHT_SHARE = 1U << 2,    /* attach/share backing memory */
    OS_GPU_LEASE_RIGHT_ADMIN = 1U << 3,    /* reset/destroy policy owner */
};

enum {
    OS_GPU_LEASE_OK = 0,
    OS_GPU_LEASE_INVALID = -1,
    OS_GPU_LEASE_DENIED = -2,
    OS_GPU_LEASE_FOREIGN = -3,
    OS_GPU_LEASE_STALE = -4,
    OS_GPU_LEASE_REVOKED = -5,
    OS_GPU_LEASE_LIMIT = -6,
    OS_GPU_LEASE_NOT_FOUND = -7,
};

typedef struct {
    uint32_t used;
    uint32_t revoked;
    uint32_t rights;
    uint32_t generation;
    uint64_t owner_group;
    uint64_t device_epoch;
} os_gpu_lease_t;

static inline int os_gpu_lease_rights_valid(uint32_t rights) {
    return rights &&
           !(rights & ~(OS_GPU_LEASE_RIGHT_SUBMIT |
                        OS_GPU_LEASE_RIGHT_TRANSFER |
                        OS_GPU_LEASE_RIGHT_SHARE |
                        OS_GPU_LEASE_RIGHT_ADMIN));
}

static inline int os_gpu_lease_grant(os_gpu_lease_t *lease,
                                     uint64_t owner_group, uint32_t rights,
                                     uint64_t device_epoch) {
    if (!lease || !owner_group || !device_epoch ||
        !os_gpu_lease_rights_valid(rights))
        return OS_GPU_LEASE_INVALID;
    lease->used = 1U;
    lease->revoked = 0U;
    lease->rights = rights;
    lease->generation = 1U;
    lease->owner_group = owner_group;
    lease->device_epoch = device_epoch;
    return OS_GPU_LEASE_OK;
}

static inline int os_gpu_lease_revoke(os_gpu_lease_t *lease) {
    if (!lease || !lease->used) return OS_GPU_LEASE_INVALID;
    lease->revoked = 1U;
    lease->generation++;
    if (!lease->generation) lease->generation = 1U;
    return OS_GPU_LEASE_OK;
}

/* Validate a caller operation against a lease. The order is deliberate:
 * ownership, revocation, epoch, then rights. A foreign group is never told
 * whether the object was revoked, stale, or simply under-privileged. */
static inline int os_gpu_lease_validate(const os_gpu_lease_t *lease,
                                        uint64_t caller_group,
                                        uint64_t device_epoch,
                                        uint32_t required_rights) {
    if (!lease || !lease->used || !caller_group || !device_epoch ||
        !os_gpu_lease_rights_valid(required_rights))
        return OS_GPU_LEASE_INVALID;
    if (lease->owner_group != caller_group) return OS_GPU_LEASE_FOREIGN;
    if (lease->revoked) return OS_GPU_LEASE_REVOKED;
    if (lease->device_epoch != device_epoch) return OS_GPU_LEASE_STALE;
    if ((lease->rights & required_rights) != required_rights)
        return OS_GPU_LEASE_DENIED;
    return OS_GPU_LEASE_OK;
}

/* A reset advances the device epoch and revokes every existing lease. */
static inline void os_gpu_leases_reset(os_gpu_lease_t *leases, uint32_t count) {
    if (!leases) return;
    for (uint32_t i = 0; i < count; ++i) {
        if (!leases[i].used) continue;
        leases[i].revoked = 1U;
        leases[i].generation++;
        if (!leases[i].generation) leases[i].generation = 1U;
    }
}

#define OS_GPU_OBJECT_TABLE_MAX 128U

enum {
    OS_GPU_OBJECT_KIND_CONTEXT = 1,
    OS_GPU_OBJECT_KIND_RESOURCE = 2,
};

typedef struct {
    uint32_t used;
    uint32_t kind;
    uint32_t generation;
    uint32_t reserved;
    uint64_t owner_group;
    uint64_t device_epoch;
    uint64_t lease_generation;
} os_gpu_object_t;

typedef struct {
    uint32_t capacity;
    uint32_t used;
    uint32_t total_created;
    uint32_t reserved;
    os_gpu_object_t entries[OS_GPU_OBJECT_TABLE_MAX];
} os_gpu_object_table_t;

static inline void os_gpu_object_table_init(os_gpu_object_table_t *table,
                                            uint32_t capacity) {
    if (!table) return;
    table->capacity = capacity > OS_GPU_OBJECT_TABLE_MAX
                          ? OS_GPU_OBJECT_TABLE_MAX
                          : capacity;
    table->used = 0U;
    table->total_created = 0U;
    for (uint32_t i = 0; i < OS_GPU_OBJECT_TABLE_MAX; ++i) {
        table->entries[i].used = 0U;
        table->entries[i].kind = 0U;
        table->entries[i].generation = 1U;
        table->entries[i].reserved = 0U;
        table->entries[i].owner_group = 0U;
        table->entries[i].device_epoch = 0U;
        table->entries[i].lease_generation = 0U;
    }
}

/* Handles are slot+1 and generations are per slot. Releasing an object
 * advances its generation, so an old reference is STALE on every later use. */
static inline int os_gpu_object_create(os_gpu_object_table_t *table,
                                       uint64_t owner_group, uint32_t kind,
                                       uint64_t lease_generation,
                                       uint64_t device_epoch,
                                       uint32_t *out_handle,
                                       uint32_t *out_generation) {
    if (!table || !owner_group || !out_handle || !out_generation ||
        !lease_generation || !device_epoch ||
        (kind != OS_GPU_OBJECT_KIND_CONTEXT &&
         kind != OS_GPU_OBJECT_KIND_RESOURCE))
        return OS_GPU_LEASE_INVALID;
    if (table->used >= table->capacity) return OS_GPU_LEASE_LIMIT;
    for (uint32_t i = 0; i < OS_GPU_OBJECT_TABLE_MAX; ++i) {
        os_gpu_object_t *entry = &table->entries[i];
        if (entry->used) continue;
        if (entry->generation == 0U) entry->generation = 1U;
        entry->used = 1U;
        entry->kind = kind;
        entry->owner_group = owner_group;
        entry->device_epoch = device_epoch;
        entry->lease_generation = lease_generation;
        table->used++;
        table->total_created++;
        *out_handle = i + 1U;
        *out_generation = entry->generation;
        return OS_GPU_LEASE_OK;
    }
    return OS_GPU_LEASE_LIMIT;
}

static inline int os_gpu_object_validate(const os_gpu_object_table_t *table,
                                         uint64_t owner_group, uint32_t handle,
                                         uint32_t generation,
                                         uint64_t device_epoch) {
    if (!table || !owner_group || !handle ||
        handle > OS_GPU_OBJECT_TABLE_MAX)
        return OS_GPU_LEASE_INVALID;
    const os_gpu_object_t *entry = &table->entries[handle - 1U];
    if (!entry->used) return OS_GPU_LEASE_NOT_FOUND;
    if (entry->owner_group != owner_group) return OS_GPU_LEASE_FOREIGN;
    if (entry->generation != generation) return OS_GPU_LEASE_STALE;
    if (entry->device_epoch != device_epoch) return OS_GPU_LEASE_STALE;
    return OS_GPU_LEASE_OK;
}

static inline int os_gpu_object_release(os_gpu_object_table_t *table,
                                        uint64_t owner_group, uint32_t handle,
                                        uint32_t generation) {
    if (!table || !owner_group || !handle ||
        handle > OS_GPU_OBJECT_TABLE_MAX)
        return OS_GPU_LEASE_INVALID;
    os_gpu_object_t *entry = &table->entries[handle - 1U];
    if (!entry->used) return OS_GPU_LEASE_NOT_FOUND;
    if (entry->owner_group != owner_group) return OS_GPU_LEASE_FOREIGN;
    if (entry->generation != generation) return OS_GPU_LEASE_STALE;
    entry->used = 0U;
    entry->generation++;
    if (!entry->generation) entry->generation = 1U;
    entry->owner_group = 0U;
    entry->device_epoch = 0U;
    entry->lease_generation = 0U;
    table->used--;
    return OS_GPU_LEASE_OK;
}

/* SESSION_CLOSE: release only the caller's objects and return the count. */
static inline uint32_t os_gpu_object_session_close(os_gpu_object_table_t *table,
                                                   uint64_t owner_group) {
    uint32_t released = 0U;
    if (!table || !owner_group) return 0U;
    for (uint32_t i = 0; i < OS_GPU_OBJECT_TABLE_MAX; ++i) {
        os_gpu_object_t *entry = &table->entries[i];
        if (!entry->used || entry->owner_group != owner_group) continue;
        entry->used = 0U;
        entry->generation++;
        if (!entry->generation) entry->generation = 1U;
        entry->owner_group = 0U;
        entry->device_epoch = 0U;
        entry->lease_generation = 0U;
        table->used--;
        released++;
    }
    return released;
}

/* RESET: invalidate every object of every owner. Old handles/generations are
 * gone; a client must re-enumerate instead of reusing them. */
static inline uint32_t os_gpu_object_table_reset(os_gpu_object_table_t *table) {
    uint32_t invalidated = 0U;
    if (!table) return 0U;
    for (uint32_t i = 0; i < OS_GPU_OBJECT_TABLE_MAX; ++i) {
        os_gpu_object_t *entry = &table->entries[i];
        if (!entry->used) continue;
        entry->used = 0U;
        entry->generation++;
        if (!entry->generation) entry->generation = 1U;
        entry->owner_group = 0U;
        entry->device_epoch = 0U;
        entry->lease_generation = 0U;
        table->used--;
        invalidated++;
    }
    return invalidated;
}

#endif
